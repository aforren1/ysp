/* device_test.c - self-checking test for ysp/device.h. No framework: it
 * returns 0 when every check passed and 1 after printing each failure.
 *
 * A simulated board (a ysp line protocol board, a Cedrus XID box, a
 * photodiode frame board) sits behind a fake transport. Its clock runs at a
 * stated rate from a stated origin; it sends syncs and the edges the test
 * schedules, answers timer and identity queries, and hands its bytes to the
 * host after a delay drawn from a model of the USB path (a native-USB
 * microframe and a tail, or an FTDI latency timer). Most of the test runs
 * in manual mode on a virtual clock: a read that finds nothing advances the
 * clock by its timeout, so a minute of device time takes milliseconds and
 * every run is the same. One part runs the reader thread on the real
 * clock. The reference for each event is the true host time of its edge.
 * The outputs run against a fake trigger box that keeps every write and
 * its time; their timing part runs on the real clock and the worker.
 * ysp/screen.h comes first (its declarations only, no SDL) so the trigger
 * channel glue is built and called with a fake flip.
 *
 *     gcc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror -Iinclude \
 *         -o device_test tests/adapt/device_test.c -lsetupapi   (Windows)
 */
#if defined(__linux__)
    /* posix_openpt() and ptsname() are XSI (the v0.8.0 port tests);
     * _DEFAULT_SOURCE keeps what ysp/serial.h needs, as serial_test.c */
    #define _DEFAULT_SOURCE 1
    #define _XOPEN_SOURCE 700
#endif
#include "ysp/screen.h"
/* v0.8.0: the serial transport lists the test's ports when g_fake is set
 * (a test seam of ysp/device.h, not API) */
struct yser_port_info;
static int fake_list(struct yser_port_info* out, int max);
#define YDEV__LIST_PORTS(out, max) fake_list(out, max)
#define YSP_DEVICE_IMPLEMENTATION
#include "ysp/device.h"
/* after ysp/device.h: the response rule's glue (yrsp_rule_*) */
#define YSP_RESPONSE_IMPLEMENTATION
#include "ysp/response.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { g_checks++; if (!(cond)) { \
    fprintf(stderr, "device_test: FAIL at line %d: %s\n", __LINE__, #cond); g_failures++; } } while (0)
#define CHECK_I(got, want) do { long long g_ = (long long)(got), w_ = (long long)(want); g_checks++; \
    if (g_ != w_) { fprintf(stderr, "device_test: FAIL at line %d: %s (got %lld, want %lld)\n", \
                            __LINE__, #got, g_, w_); g_failures++; } } while (0)

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static double u01(void) {
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 7; g_rng ^= g_rng << 17;
    return ((double)(g_rng >> 11) + 1.0) / 9007199254740992.0;
}

/* --- the virtual clock ------------------------------------------------------ */

static int64_t g_now = 1000000000000LL;    /* the host clock reads 1000 s */
static bool    g_real;                     /* the thread test: the real clock */
static int64_t now_fn(void* ctx) { (void)ctx; return g_real ? yrt_now_ns() : g_now; }

/* --- the simulated board ---------------------------------------------------- */

#define QBYTES (1 << 16)

typedef struct board {
    int      family;
    /* its clock: ticks = (host - t0) / tick, from tick u0 */
    int64_t  t0;
    double   tick;            /* true ns per tick                         */
    uint64_t u0;
    /* the path to the host */
    double   frame_ns;        /* phase of a frame or latency timer        */
    double   tail_ns;         /* exponential tail                         */
    /* bytes to the host: when each becomes readable */
    uint8_t  q[QBYTES];
    int64_t  qt[QBYTES];
    uint32_t qh, qtail;
    /* what it sends */
    int64_t  next_sync;       /* LINE and PHOTO: every 100 ms             */
    int64_t  edges[4096];     /* host times of edges the test scheduled  */
    int      n_edges, next_edge;
    int      level;
    /* host to board */
    char     line[64];
    int      nline;
    /* faults */
    int64_t  gone_from, gone_until;   /* unplugged: open and read fail     */
    int      future_edge;             /* this edge is stamped 60 ms ahead  */
    int64_t  mute_from, mute_until;   /* plugged, but it sends nothing     */
    bool     no_identity;             /* never answers "i" or "_c1"       */
    int64_t  ident_delay_ns;          /* the identity answer comes this late */
    bool     ident_chatter;           /* a sync line right at "i", first   */
    int      ident_queries;           /* "i" lines heard                   */
    bool     reset_on_return;         /* its clock restarts after an unplug */
    bool     fail_next_read;          /* one read fails; the board stays    */
    bool     open;
    int      opens;
    int64_t  generated_until;
    /* LINE outputs: when the board set each code ("o") */
    int64_t  out_at[64];
    int      nout;
} board;

static board g_b;

static uint64_t b_ticks(const board* b, int64_t host) {
    return b->u0 + (uint64_t)((double)(host - b->t0) / b->tick);
}

static bool b_muted(const board* b, int64_t t) { return t >= b->mute_from && t < b->mute_until; }
static bool b_gone(const board* b, int64_t t) { return t >= b->gone_from && t < b->gone_until; }

/* Queue bytes made at host time t; they arrive after the path's delay, in
 * order (a later chunk never overtakes an earlier one). */
static void b_send(board* b, int64_t t, const void* bytes, int n) {
    int64_t at = t + (int64_t)(u01() * b->frame_ns + -b->tail_ns * log(u01()));
    int i;
    if (b->qtail != b->qh && at < b->qt[(b->qtail - 1) % QBYTES]) at = b->qt[(b->qtail - 1) % QBYTES];
    for (i = 0; i < n; i++) {
        b->q[b->qtail % QBYTES] = ((const uint8_t*)bytes)[i];
        b->qt[b->qtail % QBYTES] = at;
        b->qtail++;
    }
}

static void b_le32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void b_edge(board* b, int64_t t) {
    uint64_t u = b_ticks(b, t);
    if (b->future_edge && b->next_edge == b->future_edge) u += (uint64_t)(60e6 / b->tick);
    b->level ^= 1;
    if (b->family == YBOX_LINE) {
        char s[64];
        int n = snprintf(s, sizeof s, "E %lu 1 %d\n", (unsigned long)(uint32_t)u, b->level);
        b_send(b, t, s, n);
    } else if (b->family == YBOX_XID) {
        uint8_t f[6] = { 'k', 0, 0, 0, 0, 0 };
        f[1] = (uint8_t)((1u << 5) | (b->level ? 0x10u : 0u));    /* key 1, port 0 */
        b_le32(f + 2, (uint32_t)u);
        b_send(b, t, f, 6);
    } else {
        uint8_t f[6] = { 0xA5, 0, 0, 0, 0, 0 };
        f[1] = (uint8_t)b->level;
        b_le32(f + 2, (uint32_t)u);
        b_send(b, t, f, 6);
    }
}

static void b_sync(board* b, int64_t t) {
    uint64_t u = b_ticks(b, t);
    if (b->family == YBOX_LINE) {
        char s[40];
        int n = snprintf(s, sizeof s, "S %lu\n", (unsigned long)(uint32_t)u);
        b_send(b, t, s, n);
    } else if (b->family == YBOX_PHOTO) {
        uint8_t f[6] = { 0x5A, 0, 0, 0, 0, 0 };
        b_le32(f + 2, (uint32_t)u);
        b_send(b, t, f, 6);
    }
}

/* Everything the board makes up to host time t. */
static void b_run(board* b, int64_t t) {
    for (;;) {
        int64_t te = b->next_edge < b->n_edges ? b->edges[b->next_edge] : INT64_MAX;
        int64_t ts = b->family == YBOX_XID ? INT64_MAX : b->next_sync;
        int64_t tn = te < ts ? te : ts;
        if (tn > t) break;
        if (tn == te) {
            if (!b_muted(b, te) && !b_gone(b, te) && b->open) b_edge(b, te);
            b->next_edge++;
        } else {
            if (!b_muted(b, ts) && !b_gone(b, ts) && b->open) b_sync(b, ts);
            b->next_sync += 100000000;
        }
    }
    if (t > b->generated_until) b->generated_until = t;
}

/* A byte from the host, at host time t (it reaches the board 0.2 ms later). */
static void b_hear(board* b, uint8_t c, int64_t t) {
    int64_t at = t + 200000;
    if (b_muted(b, at)) return;
    if (b->family == YBOX_LINE) {
        if (c != '\n') { if (b->nline < 63) b->line[b->nline++] = (char)c; return; }
        b->line[b->nline] = '\0';
        b->nline = 0;
        if (b->line[0] == 'q') {
            char s[64];
            int n = snprintf(s, sizeof s, "Q %s %lu\n", b->line + 2, (unsigned long)(uint32_t)b_ticks(b, at));
            b_send(b, at, s, n);
        } else if (b->line[0] == 'i' && !b->no_identity) {
            b->ident_queries++;
            if (b->ident_chatter) b_send(b, at, "S 1\n", 4);
            b_send(b, at + b->ident_delay_ns, "I ysp-line 1 sim test\n", 22);
        } else if (b->line[0] == 'o' && b->line[1] == ' ') {
            char s[64];
            int n = snprintf(s, sizeof s, "O %lu %s\n", (unsigned long)(uint32_t)b_ticks(b, at), b->line + 2);
            if (b->nout < 64) b->out_at[b->nout++] = at;
            b_send(b, at, s, n);
        }
        return;
    }
    if (b->family == YBOX_XID) {
        if (b->nline < 63) b->line[b->nline++] = (char)c;
        b->line[b->nline] = '\0';
        if (b->nline < 3) return;
        if (memcmp(b->line, "_e5", 3) == 0) {
            uint8_t f[7] = { '_', 'e', '5', 0, 0, 0, 0 };
            b_le32(f + 3, (uint32_t)b_ticks(b, at));
            b_send(b, at, f, 7);
        } else if (memcmp(b->line, "_c1", 3) == 0 && !b->no_identity) {
            b_send(b, at, "_xid0", 5);
        } else if (memcmp(b->line, "_d2", 3) == 0) {
            b_send(b, at, "2", 1);
        } else if (memcmp(b->line, "_d3", 3) == 0) {
            b_send(b, at, "1", 1);
        } else if (memcmp(b->line, "_d4", 3) == 0) {
            b_send(b, at, "2", 1);
        }
        b->nline = 0;
    }
}

/* --- the fake transport ----------------------------------------------------- */

/* test_wait_stall's gate: the reader's open waits while it is set. */
static volatile long g_gate;
static long gate_get(void) {
#if defined(_WIN32)
    return InterlockedCompareExchange(&g_gate, 0, 0);
#else
    return __atomic_load_n(&g_gate, __ATOMIC_ACQUIRE);
#endif
}
static void gate_set(long v) {
#if defined(_WIN32)
    InterlockedExchange(&g_gate, v);
#else
    __atomic_store_n(&g_gate, v, __ATOMIC_RELEASE);
#endif
}

static void* t_open(void* user, const char* key, char* found, size_t cap) {
    board* b = (board*)user;
    int64_t t;
    if (g_real) {
        /* bounded: a wait that never opens the gate fails its own check */
        int64_t give_up = yrt_now_ns() + YRT_S(5);
        while (gate_get() && yrt_now_ns() < give_up) (void)yrt_sleep_ns(1000000);
    }
    t = now_fn(NULL);
    if (b_gone(b, t)) { snprintf(found, cap, "SIM1 is unplugged"); return NULL; }  /* v0.7.0: the reason */
    if (!ydev_key_match(key, "serial:16C0:0483:SIM1:1-1")) return NULL;
    if (b->opens > 0 && b->reset_on_return) { b->t0 = t; b->u0 = 0; }
    b->open = true;
    b->opens++;
    b->qh = b->qtail;                 /* a fresh port: nothing waiting */
    b->next_sync = t + 50000000;
    while (b->next_edge < b->n_edges && b->edges[b->next_edge] < t) b->next_edge++;
    snprintf(found, cap, "SIM1");
    return b;
}

/* t_read calls on the real clock: the reader thread's progress, which
 * bounds test_thread's wait instead of the wall clock. */
static volatile long g_tcalls;
static long tcalls(void) {
#if defined(_WIN32)
    return InterlockedCompareExchange(&g_tcalls, 0, 0);
#else
    return __atomic_load_n(&g_tcalls, __ATOMIC_ACQUIRE);
#endif
}

/* What the last read returned, for jump_now(): 1 nothing, 2 bytes. */
static int g_after_read;
static int t_read_(void* conn, uint8_t* buf, int cap, int64_t timeout_ns);
static int t_read(void* conn, uint8_t* buf, int cap, int64_t timeout_ns) {
    int n = t_read_(conn, buf, cap, timeout_ns);
    if (!g_real) g_after_read = n > 0 ? 2 : n == 0 ? 1 : 0;
    return n;
}

static int t_read_(void* conn, uint8_t* buf, int cap, int64_t timeout_ns) {
    board* b = (board*)conn;
    int64_t t = now_fn(NULL), end = t + timeout_ns;
    int n = 0;
#if defined(_WIN32)
    if (g_real) InterlockedIncrement(&g_tcalls);
#else
    if (g_real) __atomic_fetch_add(&g_tcalls, 1, __ATOMIC_RELEASE);
#endif
    if (b_gone(b, t) || b->fail_next_read) { b->fail_next_read = false; b->open = false; return -1; }
    b_run(b, g_real ? t : end);
    /* the first chunk readable by end: the clock jumps to it */
    if (b->qh != b->qtail && b->qt[b->qh % QBYTES] <= end) {
        int64_t at = b->qt[b->qh % QBYTES];
        if (b_gone(b, at)) { if (!g_real) g_now = b->gone_from; b->open = false; return -1; }
        if (!g_real && at > g_now) g_now = at;
        while (n < cap && b->qh != b->qtail && b->qt[b->qh % QBYTES] <= (g_real ? t : g_now))
            buf[n++] = b->q[b->qh++ % QBYTES];
        if (n > 0) return n;
    }
    if (!g_real) {
        if (b_gone(b, end)) { g_now = b->gone_from > g_now ? b->gone_from : g_now; b->open = false; return -1; }
        g_now = end;
    } else {
        (void)yrt_sleep_ns(1000000);
    }
    return 0;
}

static int t_write(void* conn, const uint8_t* buf, int n) {
    board* b = (board*)conn;
    int i;
    int64_t t = now_fn(NULL);
    if (b_gone(b, t)) return -1;
    b_run(b, t);
    for (i = 0; i < n; i++) b_hear(b, buf[i], t);
    return n;
}

static void t_close(void* conn) { ((board*)conn)->open = false; }

static ydev_transport fake(void) {
    ydev_transport tr;
    memset(&tr, 0, sizeof tr);
    tr.open = t_open;
    tr.read = t_read;
    tr.write = t_write;
    tr.close = t_close;
    tr.user = &g_b;
    return tr;
}

/* --- the sink and the log ------------------------------------------------------ */

static yin_event g_ev[8192];
static int       g_nev;
#if defined(__linux__)
#include <sched.h>
#include <sys/resource.h>
#include <sys/wait.h>
static volatile int g_sink_policy = -1;   /* the reader thread's, seen in the sink */
#endif
static void sink(void* ctx, const yin_event* e) {
    (void)ctx;
#if defined(__linux__)
    g_sink_policy = sched_getscheduler(0);
#endif
    if (g_nev < 8192) g_ev[g_nev++] = *e;
}

static unsigned char g_ring_mem[YRT_RING_BYTES(16384)];
static yrt_ring      g_ring;
static yrt_event     g_rec[16384];

static void ring_reset(void) {
    yrt_ring_desc rd;
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    memset(&g_ring, 0, sizeof g_ring);
    CHECK(yrt_ring_open(&g_ring, &rd));
}

static ydev_device g_dev;

static void board_init(int family, double ppm, double frame_ns, double tail_ns) {
    memset(&g_b, 0, sizeof g_b);
    g_b.family = family;
    g_b.tick = (family == YBOX_XID ? 1e6 : 1e3) * (1.0 + ppm * 1e-6);
    g_b.t0 = g_now - 123456789;
    g_b.u0 = family == YBOX_XID ? 77777 : 4294000000u;   /* LINE wraps soon */
    g_b.frame_ns = frame_ns;
    g_b.tail_ns = tail_ns;
    g_b.gone_from = g_b.gone_until = INT64_MAX;
    g_b.mute_from = g_b.mute_until = INT64_MAX;
}

static void schedule_edges(int64_t from, int64_t to, int64_t period, int64_t jitter) {
    int64_t t = from;
    while (t < to && g_b.n_edges < 4096) {
        g_b.edges[g_b.n_edges++] = t;
        t += period + (int64_t)(u01() * (double)jitter);
    }
}

static ydev_desc desc_for(int family) {
    ydev_desc d;
    memset(&d, 0, sizeof d);
    d.role = family == YBOX_XID ? "resp" : "photo";
    d.family = family;
    d.key = "serial:16C0:0483::";
    d.device = 3;
    d.kind = family == YBOX_XID ? 0 : YIN_KIND_SYNC;
    d.sink = sink;
    d.transport = fake();
    d.ring = &g_ring;
    d.manual = true;
    d.now = now_fn;
    return d;
}

/* The caller's loop: a poll every 20 ms. A poll that reads moves the
 * virtual clock itself; one that does not (no device) is the caller's
 * frame passing. */
static void run_until(int64_t t) {
    while (g_now < t) {
        int64_t before = g_now;
        (void)ydev_poll(&g_dev, YRT_MS(20));
        if (g_now == before) g_now += 20000000;
    }
}

/* Map each delivered event back to its edge: events come in edge order, so
 * the k-th event after the board opened is the k-th edge sent. Returns the
 * extremes of t minus truth for events after `from`. */
static void event_errors(int first_ev, int first_edge, int64_t from, double* lo, double* hi, int* n) {
    int i, k = first_edge;
    *lo = 1e300; *hi = -1e300; *n = 0;
    for (i = first_ev; i < g_nev && k < g_b.n_edges; i++, k++) {
        double e = (double)g_ev[i].t - (double)g_b.edges[k];
        if (g_b.edges[k] < from) continue;
        if (e < *lo) *lo = e;
        if (e > *hi) *hi = e;
        (*n)++;
    }
}

/* --- the cases ---------------------------------------------------------------------- */

/* A line-protocol photodiode: edges every 250 ms for 60 s, native USB (a
 * 125 us microframe and a 50 us tail), 30 ppm fast, a counter that wraps;
 * unplugged at 30 s for 3 s, its clock restarted when it comes back. */
static void test_line_unplug(void) {
    ydev_stats st;
    int64_t t_start = g_now, t_unplug, i, n_ev_before;
    double lo, hi;
    int n, k, recs, states[16], ns = 0, gaps = 0, texts = 0, fits = 0;
    int64_t gap_first = 0, gap_last = 0;
    ring_reset();
    g_nev = 0;
    board_init(YBOX_LINE, 30.0, 125000.0, 50000.0);
    schedule_edges(t_start + 100000000, t_start + 60000000000LL, 250000000, 20000000);
    t_unplug = t_start + 30000000000LL;
    g_b.gone_from = t_unplug;
    g_b.gone_until = t_unplug + 3000000000LL;
    g_b.reset_on_return = true;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    CHECK_I(ydev_poll(&g_dev, YRT_MS(20)), YDEV_RUNNING);
    ydev_get_stats(&g_dev, &st);
    CHECK(strcmp(st.ident, "ysp-line 1 sim test") == 0);
    CHECK(strcmp(st.found, "SIM1") == 0);
    run_until(t_unplug - 1);
    n_ev_before = g_nev;
    event_errors(0, 0, t_start + 10000000000LL, &lo, &hi, &n);
    printf("  line, 10 to 30 s: %d edges, event t minus edge %+.1f .. %+.1f us\n", n, lo / 1e3, hi / 1e3);
    CHECK(n > 70 && lo > -100e3 && hi < 300e3);
    run_until(t_unplug + 100000000);
    CHECK_I(ydev_state(&g_dev), YDEV_LOST);
    run_until(t_unplug + 5000000000LL);
    CHECK_I(ydev_state(&g_dev), YDEV_RUNNING);
    run_until(t_start + 60000000000LL);
    ydev_get_stats(&g_dev, &st);
    /* the events after the return map through the new fit */
    for (k = 0; k < g_b.n_edges && g_b.edges[k] < t_unplug + 3000000000LL; k++) { }
    {
        /* edges sent after reopening: the first edge at or after the reopen */
        int first_edge = 0;
        for (i = 0; i < g_b.n_edges; i++) if (g_b.edges[i] >= t_unplug + 3000000000LL) { first_edge = (int)i; break; }
        /* the reopen happened at the first retry after the board returned */
        while (first_edge < g_b.n_edges && g_ev[n_ev_before].ticks != 0 &&
               fabs((double)g_ev[n_ev_before].t - (double)g_b.edges[first_edge]) > 50e6) first_edge++;
        event_errors((int)n_ev_before, first_edge, t_unplug + 13000000000LL, &lo, &hi, &n);
        printf("  line after the unplug and a clock reset, 43 to 60 s: %d edges, %+.1f .. %+.1f us\n", n, lo / 1e3,
               hi / 1e3);
        CHECK(n > 50 && lo > -100e3 && hi < 300e3);
    }
    CHECK_I(st.opens, 2);
    CHECK(st.probes > 500 && st.answers > 0.95 * (double)st.probes);
    CHECK_I(st.clamped, 0);
    CHECK(st.fit.ready && st.fit.slope && fabs(st.fit.ppm - 30.0) < 3.0);
    CHECK(st.fit.width_ns > 0 && st.fit.width_ns <= 1300000);
    printf("  line: %llu probes, %llu answers, %llu pairs, refused %llu, fit %+.2f ppm, spread %.1f us, width %.1f us\n",
           (unsigned long long)st.probes, (unsigned long long)st.answers, (unsigned long long)st.pairs,
           (unsigned long long)st.refused, st.fit.ppm, (double)st.fit.spread_ns / 1e3, (double)st.fit.width_ns / 1e3);
    ydev_close(&g_dev);
    CHECK_I(ydev_state(&g_dev), YDEV_CLOSED);
    /* the log */
    recs = yrt_ring_drain(&g_ring, g_rec, 16384);
    for (i = 0; i < recs; i++) {
        const yrt_event* r = &g_rec[i];
        if (r->source == YRT_SRC_DEVICE) {
            CHECK_I(r->aux, 3);
            if (r->kind == YDEV_REC_STATE && ns < 16) states[ns++] = (int)r->u.u32[1];
            if (r->kind == YDEV_REC_GAP) { gaps++; gap_first = r->u.i64[0]; gap_last = r->u.i64[1]; }
            if (r->kind == YDEV_REC_TEXT) texts++;
        } else if (r->source == YRT_SRC_RT && r->kind == YRT_KIND_FIT) {
            CHECK_I(r->aux, 3);
            fits++;
        }
    }
    CHECK(ns == 5 && states[0] == YDEV_OPENING && states[1] == YDEV_RUNNING && states[2] == YDEV_LOST &&
          states[3] == YDEV_RUNNING && states[4] == YDEV_CLOSED);
    CHECK_I(gaps, 1);
    CHECK(gap_first <= t_unplug && gap_first > t_unplug - 200000000);
    CHECK(gap_last >= t_unplug + 3000000000LL && gap_last < t_unplug + 4100000000LL);
    CHECK(texts >= 5);    /* role, port and ident twice */
    CHECK(fits > 100);
    printf("  line: states opening, running, lost, running, closed; gap %.3f s; %d texts, %d fit records\n",
           (double)(gap_last - gap_first) / 1e9, texts, fits);
}

/* A Cedrus XID box: presses every 2 to 4 s behind a 16 ms FTDI latency
 * timer, 50 ppm slow, timer queries every 100 ms. */
static void test_xid(void) {
    ydev_stats st;
    int64_t t_start = g_now;
    double lo, hi, lo_early, hi_early;
    int n, n_early;
    ring_reset();
    g_nev = 0;
    board_init(YBOX_XID, -50.0, 16000000.0, 100000.0);
    schedule_edges(t_start + 500000000, t_start + 300000000000LL, 2000000000, 2000000000);
    {
        ydev_desc d = desc_for(YBOX_XID);
        CHECK(ydev_open(&g_dev, &d));
    }
    CHECK_I(ydev_poll(&g_dev, YRT_MS(20)), YDEV_RUNNING);
    run_until(t_start + 300000000000LL);
    ydev_get_stats(&g_dev, &st);
    CHECK(strcmp(st.ident, "xid product 2 model 1 firmware 2") == 0);
    event_errors(0, 0, t_start + 10000000000LL, &lo_early, &hi_early, &n_early);
    event_errors(0, 0, t_start + 120000000000LL, &lo, &hi, &n);
    printf("  xid, presses every 2 to 4 s, 16 ms latency timer: from 10 s %+.1f .. %+.1f us (%d), from 120 s "
           "%+.1f .. %+.1f us (%d)\n", lo_early / 1e3, hi_early / 1e3, n_early, lo / 1e3, hi / 1e3, n);
    printf("  xid: %llu probes, %llu answers, refused %llu, fit %+.2f ppm, spread %.1f us, width %.1f us\n",
           (unsigned long long)st.probes, (unsigned long long)st.answers, (unsigned long long)st.refused,
           st.fit.ppm, (double)st.fit.spread_ns / 1e3, (double)st.fit.width_ns / 1e3);
    /* the box's ms timer: an event is in [tick, tick + 1 ms) */
    CHECK(n > 30 && lo > -1500e3 && hi < 1500e3);
    /* unc_us: the 1 ms tick plus the bracket the map rests on, near the
     * measured error and far from the 15 ms spread of the answers */
    CHECK(g_nev > 0 && g_ev[g_nev - 1].unc_us >= 1000 && g_ev[g_nev - 1].unc_us <= 5000);   /* 1428 measured */
    printf("  xid: the last event's unc_us %u\n", (unsigned)g_ev[g_nev - 1].unc_us);
    CHECK(g_nev > 0 && g_ev[0].kind == YIN_KIND_BOX && g_ev[0].control == 1 && g_ev[0].device == 3);
    CHECK(st.answers > 2000);
    ydev_close(&g_dev);
}

/* The photodiode frame: no queries, syncs every 100 ms. */
static void test_photo(void) {
    ydev_stats st;
    int64_t t_start = g_now;
    double lo, hi;
    int n;
    ring_reset();
    g_nev = 0;
    board_init(YBOX_PHOTO, 10.0, 1000000.0, 100000.0);
    schedule_edges(t_start + 100000000, t_start + 60000000000LL, 100000000, 30000000);
    {
        ydev_desc d = desc_for(YBOX_PHOTO);
        d.kind = 0;   /* the family's: SYNC */
        CHECK(ydev_open(&g_dev, &d));
    }
    run_until(t_start + 60000000000LL);
    ydev_get_stats(&g_dev, &st);
    event_errors(0, 0, t_start + 10000000000LL, &lo, &hi, &n);
    printf("  photo frame, 1 ms USB frame: %d edges, %+.1f .. %+.1f us; %llu probes\n", n, lo / 1e3, hi / 1e3,
           (unsigned long long)st.probes);
    CHECK(n > 300 && lo > -150e3 && hi < 400e3);
    CHECK_I(st.probes, 0);
    CHECK(g_nev > 0 && g_ev[0].kind == YIN_KIND_SYNC && g_ev[0].unc_us > 0 && (g_ev[0].flags & YIN_DEVTICKS));
    ydev_close(&g_dev);
}

/* An edge stamped 60 ms past its arrival (a board bug): its pair is held
 * as an outlier and its map would pass the read time, so it is clamped to
 * the read time and counted. */
static void test_clamp(void) {
    int64_t t_start = g_now;
    ydev_stats st;
    int i, found = 0;
    ring_reset();
    g_nev = 0;
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    schedule_edges(t_start + 100000000, t_start + 20000000000LL, 250000000, 0);
    g_b.future_edge = 60;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    run_until(t_start + 20000000000LL);
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.clamped, 1);
    for (i = 0; i < g_nev; i++)
        if (g_ev[i].t > g_b.edges[60] + 30000000 && g_ev[i].t < g_b.edges[60] + 100000000) found++;
    CHECK_I(found, 0);   /* no event mapped into the future */
    ydev_close(&g_dev);
    printf("  an edge stamped 60 ms ahead: clamped to its read time, counted: ok\n");
}

/* Plugged in but silent for 3 s: LOST after 2 s, then found again. */
static void test_silence(void) {
    int64_t t_start = g_now;
    ydev_stats st;
    ring_reset();
    g_nev = 0;
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.mute_from = t_start + 10000000000LL;
    g_b.mute_until = t_start + 13000000000LL;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    run_until(t_start + 12500000000LL);
    CHECK_I(ydev_state(&g_dev), YDEV_LOST);
    run_until(t_start + 20000000000LL);
    CHECK_I(ydev_state(&g_dev), YDEV_RUNNING);
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.opens, 2);
    ydev_close(&g_dev);
    printf("  silence: lost after 2 s, running again: ok\n");
}

/* The port at the key answers nothing: FAILED, no retry. */
static void test_wrong_device(void) {
    int64_t t_start = g_now;
    ydev_stats st;
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.no_identity = true;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    CHECK_I(ydev_poll(&g_dev, YRT_MS(20)), YDEV_FAILED);
    CHECK(g_now - t_start >= 1500000000LL && g_now - t_start < 2000000000LL);
    run_until(g_now + 5000000000LL);
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.state, YDEV_FAILED);
    CHECK_I(g_b.opens, 1);
    CHECK(strstr(ydev_error(&g_dev), "did not answer") != NULL);
    /* a wait on a FAILED instance ends at once and keeps the reason */
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(1)), YDEV_ERR_STATE);
    CHECK(strstr(ydev_error(&g_dev), "did not answer") != NULL);
    ydev_close(&g_dev);
    printf("  wrong device: failed after 1.5 s, not retried: ok\n");
}

/* v0.9.3: a snapshot of FAILED has the stats of the try that failed.
 * v0.9.2 published only the state with the reader's message; the stats
 * stayed those of the last publish (before the try) until the step's end,
 * so a ydev_get_stats() between the two saw FAILED without the port the
 * message names. The test makes the reader's try itself, without its
 * step, and reads the snapshot before any publish (fsn-01). */
static void test_fail_snapshot(void) {
    ydev_stats st;
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.no_identity = true;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    ydev__try_open(&g_dev);
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.state, YDEV_FAILED);
    CHECK(st.found[0] != '\0' && strstr(ydev_error(&g_dev), st.found) != NULL);
    CHECK(strcmp(st.port_key, g_dev.st.port_key) == 0 && st.last_rx_ns == g_dev.st.last_rx_ns);
    ydev_close(&g_dev);
    printf("  a FAILED snapshot names the port that failed: ok\n");
}

/* The reader thread on the real clock for 1 s. */
static void test_thread(void) {
    ydev_stats st;
    int64_t t0;
    g_real = true;
    t0 = yrt_now_ns();
    ring_reset();
    g_nev = 0;
    board_init(YBOX_LINE, 20.0, 125000.0, 50000.0);
    g_b.t0 = t0 - 1000000000;
    schedule_edges(t0 + 100000000, t0 + 1100000000, 50000000, 0);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        d.manual = false;
        d.now = NULL;          /* the reader thread's own clock */
        d.no_elevate = true;   /* a test thread need not be elevated */
        CHECK(ydev_open(&g_dev, &d));
    }
    /* the reader thread opens and identifies; the wait polls ydev_state() */
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(3)), YDEV_RUNNING);
    (void)yrt_sleep_ns(1200000000);
    /* Then wait on the reader's progress, not the wall clock: with 128 busy
     * threads on 16 cores the reader had fewer than 15 events and 8 probes
     * after 1.2 s (2026-10-22). 5000 more reads are at least 5 s of the
     * reader's time, 50 probes. The wall-clock limit only stops a hang. */
    {
        long c0 = tcalls();
        int64_t t1 = yrt_now_ns();
        ydev_get_stats(&g_dev, &st);
        while (st.events < 15 || st.probes < 8) {
            /* not running: no read will come, so the checks below say it */
            if (st.state != YDEV_RUNNING) break;
            if (tcalls() - c0 > 5000 || yrt_now_ns() - t1 > YRT_S(300)) {
                fprintf(stderr, "device_test: FAIL at line %d: thread: %llu events and %llu probes after %ld more "
                        "reads\n", __LINE__, (unsigned long long)st.events, (unsigned long long)st.probes,
                        tcalls() - c0);
                g_failures++;
                break;
            }
            (void)yrt_sleep_ns(10000000);
            ydev_get_stats(&g_dev, &st);
        }
    }
    ydev_close(&g_dev);         /* joins: g_ev is ours again */
    ydev_get_stats(&g_dev, &st);
    printf("  thread: %d events, %llu probes, state %s after stop\n", g_nev,
           (unsigned long long)st.probes, ydev_state_name(st.state));
    CHECK(g_nev >= 15);
    CHECK(st.probes >= 8);
    CHECK_I(st.state, YDEV_CLOSED);
    g_real = false;
}

#if defined(__linux__)
/* The reader of a no_elevate device started by a SCHED_FIFO thread must run
 * SCHED_OTHER, not inherit FIFO. In a child, which takes FIFO 1 under its
 * RLIMIT_RTPRIO; skipped without an rtprio grant. */
static void test_thread_policy(void) {
    pid_t pid = fork();
    int status = 0, code;
    if (pid == 0) {
        struct sched_param sp;
        struct rlimit rl;
        if (getrlimit(RLIMIT_RTPRIO, &rl) != 0 || rl.rlim_cur == 0) _exit(5);
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = 1;
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) _exit(5);
        /* the child's own checks only: a failure the parent already counted
         * must not fail this check too, or a mutant's summary names it */
        g_failures = 0;
        g_sink_policy = -1;
        test_thread();
        _exit(g_failures ? 1 : g_sink_policy == SCHED_OTHER ? 0 : 2);
    }
    CHECK(pid > 0);
    if (pid <= 0) return;
    waitpid(pid, &status, 0);
    code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    CHECK(code == 0 || code == 5);
    printf("  thread policy: %s\n", code == 0 ? "a no_elevate reader started by a FIFO thread runs SCHED_OTHER"
                                    : code == 5 ? "skipped (no rtprio granted)" : "FAILED");
}
#endif

static void test_keys(void) {
    yser_port_info p;
    char k[160];
    memset(&p, 0, sizeof p);
    p.vid = 0x16C0; p.pid = 0x0483;
    snprintf(p.serial_number, sizeof p.serial_number, "1234560");
    snprintf(p.location, sizeof p.location, "Port_#0003.Hub_#0001");
    CHECK(ydev_port_key(&p, k, sizeof k) > 0 && strcmp(k, "serial:16C0:0483:1234560:Port_#0003.Hub_#0001") == 0);
    CHECK(ydev_port_key(&p, k, 10) < 0 && k[0] == '\0');
    CHECK(ydev_key_match("serial:16C0:0483::", "serial:16C0:0483:1234560:Port_#0003.Hub_#0001"));
    CHECK(ydev_key_match("serial:16c0", "serial:16C0:0483:1234560:x"));
    CHECK(ydev_key_match("serial:::1234560", "serial:16C0:0483:1234560:x"));
    CHECK(!ydev_key_match("serial:::1234561", "serial:16C0:0483:1234560:x"));
    CHECK(!ydev_key_match("serial:0403", "serial:16C0:0483:1234560:x"));
    CHECK(!ydev_key_match("serial:16C0:0483:1234560:Port_#0004", "serial:16C0:0483:1234560:Port_#0003"));
    CHECK(ydev_key_match("port:COM5", "port:COM5"));
    CHECK(!ydev_key_match("port:COM5", "port:COM50"));
    CHECK(!ydev_key_match("port:COM5", "serial:16C0:0483::"));
    CHECK(!ydev_key_match("usb:1", "usb:1"));
    CHECK(!ydev_key_match(NULL, "port:x"));
    printf("  match keys: ok\n");
}

/* The key of a port with these fields, into k (YDEV_PORT_KEY_MAX). */
static int key_of(char* k, size_t cap, unsigned vid, unsigned pid, const char* ser, const char* loc) {
    yser_port_info p;
    memset(&p, 0, sizeof p);
    p.vid = (uint16_t)vid; p.pid = (uint16_t)pid;
    snprintf(p.serial_number, sizeof p.serial_number, "%s", ser);
    snprintf(p.location, sizeof p.location, "%s", loc);
    return ydev_port_key(&p, k, cap);
}

/* v0.6.0: escapes in keys (MATCH KEYS). */
static void test_key_escapes(void) {
    char k[YDEV_PORT_KEY_MAX], k2[YDEV_PORT_KEY_MAX];
    yser_port_info p;
    int n, i;
    /* keys without escaped bytes are the v0.5.2 bytes */
    CHECK(key_of(k, sizeof k, 0x16C0, 0x0483, "123", "1-1.4:1.0") > 0 && strcmp(k, "serial:16C0:0483:123:1-1.4:1.0") == 0);
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "FT4ABC12", "A") > 0 && strcmp(k, "serial:0403:6001:FT4ABC12:A") == 0);
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "", "") == 18 && strcmp(k, "serial:0403:6001::") == 0);
    CHECK(key_of(k, sizeof k, 0x16C0, 0x0483, "", "1-2:1.0") > 0 && strcmp(k, "serial:16C0:0483::1-2:1.0") == 0);
    CHECK(ydev_key_match("serial:16C0:0483::", k) && ydev_key_match("serial:16C0:0483:", k));
    CHECK(!ydev_key_match("serial:16C0:0483:X:", k));
    CHECK(key_of(k, sizeof k, 0x2341, 0x0043, "A~!\"#$&'()*+,-./;<=>?@[\\]^_`{|}", "") > 0 &&
          strcmp(k, "serial:2341:0043:A~!\"#$&'()*+,-./;<=>?@[\\]^_`{|}:") == 0);

    /* ':' in a serial number */
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "AB:12", "") > 0 && strcmp(k, "serial:0403:6001:AB%3A12:") == 0);
    CHECK(ydev_key_match(k, k));
    CHECK(ydev_key_match("serial:0403:6001:AB%3A12:", k));
    CHECK(ydev_key_match("serial:0403:6001:ab%3a12", k));      /* hex digits in either case */
    CHECK(ydev_key_match("serial:::%41%42%3A%31%32", k));       /* any byte may be escaped */
    CHECK(!ydev_key_match("serial:0403:6001:AB", k));
    CHECK(!ydev_key_match("serial:0403:6001:AB:12", k));         /* the v0.5.2 key splits there */
    CHECK(!ydev_key_match("serial:0403:6001:AB%3A1", k));
    CHECK(!ydev_key_match("serial:0403:6001:AB%3A123", k));
    CHECK(key_of(k2, sizeof k2, 0x0403, 0x6001, "AB", "12") > 0 && !ydev_key_match(k, k2) && !ydev_key_match(k2, k));
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, ":::", "") > 0 && strcmp(k, "serial:0403:6001:%3A%3A%3A:") == 0);
    CHECK(ydev_key_match("serial:::%3a%3A%3a:", k) && !ydev_key_match("serial:::%3A%3A:", k));

    /* '%' in a serial number; a '%' without two hex digits is itself */
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "50%", "") > 0 && strcmp(k, "serial:0403:6001:50%25:") == 0);
    CHECK(ydev_key_match("serial:::50%25", k) && ydev_key_match("serial:::50%", k) && ydev_key_match(k, k));
    CHECK(!ydev_key_match("serial:::50", k) && !ydev_key_match("serial:::50%2", k));
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "%zz%4", "") > 0 && strcmp(k, "serial:0403:6001:%25zz%254:") == 0);
    CHECK(ydev_key_match("serial:::%zz%4", k) && ydev_key_match("serial:::%25zz%254", k));
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "%41", "") > 0 && strcmp(k, "serial:0403:6001:%2541:") == 0);
    CHECK(!ydev_key_match("serial:::%41", k));                    /* that is "A" */
    CHECK(ydev_key_match("serial:::%2541", k));

    /* a space, control bytes and bytes above 0x7E */
    CHECK(key_of(k, sizeof k, 0x0403, 0x6001, "A B\x01\x7F\xC3\xA9", " x") > 0 &&
          strcmp(k, "serial:0403:6001:A%20B%01%7F%C3%A9:%20x") == 0);
    CHECK(ydev_key_match(k, k) && ydev_key_match("serial:::a%20b%01%7f%c3%a9", k));
    CHECK(!ydev_key_match("serial:::a%20b%01%7f%c3%89", k));      /* 0x89 is not 0xA9: case folds ASCII only */
    CHECK(ydev_key_match("serial::::%20X", k) && !ydev_key_match("serial::::x", k));

    /* the location: the rest of the key; '%' escaped, ':' kept */
    CHECK(key_of(k, sizeof k, 0x16C0, 0x0483, "", "a%b:c") > 0 && strcmp(k, "serial:16C0:0483::a%25b:c") == 0);
    CHECK(ydev_key_match(k, k) && ydev_key_match("serial::::A%25B:C", k) && ydev_key_match("serial::::a%25b%3Ac", k));
    CHECK(ydev_key_match("serial::::a%25b", k) && !ydev_key_match("serial::::a%25b:d", k));
    CHECK(key_of(k, sizeof k, 0x16C0, 0x0483, "S1", "1-1.4:1.0") > 0);
    CHECK(key_of(k2, sizeof k2, 0x16C0, 0x0483, "S1", "1-1.4:1.1") > 0);
    CHECK(ydev_key_match("serial:16C0:0483:S1:1-1.4:1.0", k) && !ydev_key_match("serial:16C0:0483:S1:1-1.4:1.0", k2));
    CHECK(ydev_key_match("serial:16C0:0483::1-1.4%3A1.1", k2) && !ydev_key_match("serial:16C0:0483::1-1.4%3A1.1", k));
    CHECK(ydev_key_match("serial:16C0:0483::1-1.4", k) && ydev_key_match("serial:16C0:0483::1-1.4", k2));
    CHECK(!ydev_key_match("serial:16C0:0483::1-1", k) && !ydev_key_match("serial:16C0:0483::1-1.4:1", k));
    CHECK(!ydev_key_match("serial:16C0:0483::1-1.4:1.0:", k));
    CHECK(!ydev_key_match("serial:16C0:0483::1-1.4.1", k));
    CHECK(!ydev_key_match("serial:16C0:0483:S1:1-1.4:1.0", "serial:16C0:0483:S1:1-1.4"));

    /* the longest key: every serial and location byte escaped */
    memset(&p, 0, sizeof p);
    p.vid = 0xFFFF; p.pid = 0xFFFF;
    memset(p.serial_number, ':', sizeof p.serial_number - 1);
    memset(p.location, '%', sizeof p.location - 1);
    n = ydev_port_key(&p, k, YDEV_PORT_KEY_MAX);
    CHECK(n == YDEV_PORT_KEY_MAX - 1 && (int)strlen(k) == n && k[n] == '\0');
    CHECK(ydev_key_match(k, k) && ydev_key_match("serial:ffff:ffff::", k));
    CHECK(ydev_port_key(&p, k2, YDEV_PORT_KEY_MAX - 1) == -1 && k2[0] == '\0');   /* refused, not cut */
    CHECK(ydev_port_key(&p, k2, YDEV_KEY_MAX) == -1 && k2[0] == '\0');
    /* a field without its NUL: its first size - 1 bytes, as a C string in it */
    memset(&p, 0, sizeof p);
    p.vid = 0x16C0;           /* v0.8.0: without a vid and pid the key is port: */
    memset(p.serial_number, 'S', sizeof p.serial_number);
    memset(p.location, '%', sizeof p.location);
    n = ydev_port_key(&p, k, YDEV_PORT_KEY_MAX);
    CHECK(n == YDEV_PORT_KEY_MAX - 1 - 2 * 63 && k[17] == 'S' && k[17 + 62] == 'S' && k[17 + 63] == ':' && strcmp(k + n - 3, "%25") == 0);
    /* YDEV_KEY_MAX - 1 characters fit a desc.key's buffer; one more does not */
    {
        char ser[48], loc[2];
        memset(ser, ':', 47); ser[47] = '\0';                      /* 17 + 141 + 1 = 159 */
        CHECK(key_of(k, YDEV_KEY_MAX, 0x0403, 0x6001, ser, "") == YDEV_KEY_MAX - 1);
        CHECK(ydev_key_match(k, k));
        loc[0] = 'L'; loc[1] = '\0';
        CHECK(key_of(k, YDEV_KEY_MAX, 0x0403, 0x6001, ser, loc) == -1 && k[0] == '\0');
        CHECK(key_of(k, YDEV_KEY_MAX + 1, 0x0403, 0x6001, ser, loc) == YDEV_KEY_MAX);
        /* refused in the serial field and at its ':' too */
        CHECK(key_of(k, 19, 0x0403, 0x6001, "", "") == 18 && key_of(k, 18, 0x0403, 0x6001, "", "") == -1 &&
              key_of(k, 17, 0x0403, 0x6001, "", "") == -1 && key_of(k, 1, 0x0403, 0x6001, "", "") == -1 && k[0] == 0);
        CHECK(key_of(k, 20, 0x0403, 0x6001, ":", "") == -1 && k[0] == '\0');
        CHECK(key_of(k, 21, 0x0403, 0x6001, ":", "") == -1 && key_of(k, 22, 0x0403, 0x6001, ":", "") == 21);
        CHECK(key_of(k, 22, 0x0403, 0x6001, ":", "L") == -1 && key_of(k, 23, 0x0403, 0x6001, ":", "L") == 22);
        CHECK(key_of(k, 24, 0x0403, 0x6001, ":", "%") == -1 && key_of(k, 25, 0x0403, 0x6001, ":", "%") == 24);
    }

    /* every byte, alone in each field: the key matches itself and its
     * serial field alone, and no other byte */
    for (i = 1; i < 256; i++) {
        char s[2], pat[64];
        s[0] = (char)i; s[1] = '\0';
        CHECK(key_of(k, sizeof k, 1, 2, s, "") > 0);
        CHECK(ydev_key_match(k, k));
        CHECK(strchr(k + 17, ':') && strchr(k + 17, ':')[1] == '\0');   /* one separator left */
        snprintf(pat, sizeof pat, "serial:::%%%02x", (unsigned)i);
        CHECK(ydev_key_match(pat, k));
        snprintf(pat, sizeof pat, "serial:::%%%02X", (unsigned)(i ^ 0x01));
        CHECK(!ydev_key_match(pat, k));
        CHECK(key_of(k, sizeof k, 1, 2, "", s) > 0 && ydev_key_match(k, k));
    }
    printf("  match key escapes: ok\n");
}

static void test_desc(void) {
    ydev_desc d = desc_for(YBOX_LINE);
    ydev_desc e;
    e = d; e.role = NULL;      CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "role"));
    e = d; e.family = 9;       CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "family"));
    e = d; e.key = "";         CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "key"));
    e = d; e.device = 0;       CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "device"));
    e = d; e.kind = 16;        CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "kind"));
    e = d; e.transport.read = NULL; CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "transport"));
    e = d; memset(&e.transport, 0, sizeof e.transport); e.key = "usb:1";
    CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "serial:"));
    {
        /* key and role are copied into the handle: limits (v0.3.0) */
        char longkey[YDEV_KEY_MAX + 1], longrole[YDEV_ROLE_MAX + 1];
        memset(longkey, 'k', sizeof longkey);
        memcpy(longkey, "serial:", 7);
        longkey[YDEV_KEY_MAX] = '\0';          /* 160 characters: one too many */
        memset(longrole, 'r', sizeof longrole);
        longrole[YDEV_ROLE_MAX] = '\0';        /* 32 characters: one too many */
        e = d; e.key = longkey;  CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "YDEV_KEY_MAX"));
        e = d; e.role = longrole; CHECK(!ydev_open(&g_dev, &e) && strstr(ydev_error(&g_dev), "YDEV_ROLE_MAX"));
        longkey[YDEV_KEY_MAX - 1] = '\0';      /* 159: fits */
        longrole[YDEV_ROLE_MAX - 1] = '\0';    /* 31: fits */
        e = d; e.key = longkey; e.role = longrole;
        CHECK(ydev_open(&g_dev, &e));
        CHECK(g_dev.d.key != longkey && strcmp(g_dev.d.key, longkey) == 0);
        CHECK(g_dev.d.role != longrole && strcmp(g_dev.d.role, longrole) == 0);
        ydev_close(&g_dev);
    }
    ydev_close(&g_dev);         /* a close after a failed open is harmless */
    {
        yin_source s;
        board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
        CHECK(ydev_open(&g_dev, &d));
        s = ydev_source(&g_dev);
        CHECK(s.kind == YIN_KIND_SYNC && s.device == 3 && s.tier == YIN_TIER_UNKNOWN && s.note != NULL);
        ydev_close(&g_dev);
        ydev_close(&g_dev);     /* twice */
    }
    printf("  desc checks and the source entry: ok\n");
}

/* ydev_open() returns while OPENING; ydev_wait_running() waits for
 * RUNNING (v0.3.0). The v0.2 USAGE pulsed at once and lost that trigger. */
/* v0.7.0: the serial transport's reason for a failed open reaches the
 * wait's message. Before, it said only "did not run in time (state
 * opening)": a missing port, a refused one and a key that matched nothing
 * read the same. */
static bool wait_says(const char* key, const char* want) {
    ydev_desc d;
    bool ok;
    memset(&d, 0, sizeof d);
    d.role = "resp";
    d.family = YBOX_LINE;
    d.key = key;
    d.device = 1;
    d.manual = true;
    d.now = now_fn;
    if (!ydev_open(&g_dev, &d)) return false;
    ok = ydev_wait_running(&g_dev, YRT_S(1)) == YDEV_ERR_TIMEOUT &&
         strstr(ydev_error(&g_dev), "did not run in time (state opening): ") != NULL &&
         strstr(ydev_error(&g_dev), want) != NULL;
    if (!ok) fprintf(stderr, "device_test: %s: \"%s\"\n", key, ydev_error(&g_dev));
    ydev_close(&g_dev);
    return ok;
}

static void test_open_reasons(void) {
    CHECK(wait_says("port:ysp-device-test-no-such-port", "ysp-device-test-no-such-port"));
    CHECK(wait_says("port:", "names no port"));
    CHECK(wait_says("serial:FFFF:FFFE:ysp-device-test:", "no listed serial port matches the key"));
    /* the port opened, then failed while the board was asked who it is */
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.fail_next_read = true;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
        CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_ERR_TIMEOUT);
        CHECK(strstr(ydev_error(&g_dev), "(state opening): the port failed during identify") != NULL);
        ydev_close(&g_dev);
    }
    /* the longest reason and role still fit the message, the reason whole */
    {
        ydev_desc d = desc_for(YBOX_LINE);
        char role[YDEV_ROLE_MAX];
        memset(role, 'r', sizeof role - 1);
        role[sizeof role - 1] = '\0';
        d.role = role;
        CHECK(ydev_open(&g_dev, &d));
        memset(g_dev.open_err, 'w', sizeof g_dev.open_err - 1);
        g_dev.open_err[sizeof g_dev.open_err - 1] = '\0';
        g_dev.next_try = INT64_MAX;    /* no open to replace it */
        CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_ERR_TIMEOUT);
        CHECK_I((long long)strlen(ydev_error(&g_dev)),
                (long long)(strlen("ysp_device: : the device did not run in time (state opening): ") +
                            (sizeof role - 1) + (sizeof g_dev.open_err - 1)));
        ydev_close(&g_dev);
    }
    printf("  a failed open's reason in the wait's message: ok\n");
}

/* --- which port (v0.8.0) --------------------------------------------------- */

static yser_port_info g_ports[48];
static int            g_nports;
static bool           g_fake;
static int            g_list_err;     /* the listing's return instead, when < 0 */

static int fake_list(yser_port_info* out, int max) {
    int i;
    if (!g_fake) return yser_list_ports(out, max);
    if (g_list_err < 0) return g_list_err;
    for (i = 0; i < g_nports && i < max; i++) out[i] = g_ports[i];
    return g_nports;
}

static void test_port_keys(void) {
    yser_port_info p;
    char k[YDEV_PORT_KEY_MAX];
    /* a port without a USB vid and pid: its name, not "serial:0000:0000::",
     * which every such port had */
    memset(&p, 0, sizeof p);
    snprintf(p.name, sizeof p.name, "/dev/ttyS1");
    CHECK_I(ydev_port_key(&p, k, sizeof k), 15);
    CHECK(strcmp(k, "port:/dev/ttyS1") == 0);
    CHECK(ydev_key_match(k, k) && !ydev_key_match("serial:", k) && !ydev_key_match("serial:0000:0000::", k));
    CHECK(ydev_port_key(&p, k, 16) == 15 && ydev_port_key(&p, k, 15) == -1 && k[0] == '\0');
    p.name[0] = '\0';
    CHECK(ydev_port_key(&p, k, sizeof k) == -1 && k[0] == '\0');      /* nothing names it */
    memset(p.name, 'n', sizeof p.name);                                 /* no NUL: 127 bytes */
    CHECK_I(ydev_port_key(&p, k, sizeof k), 5 + 127);
    p.pid = 1;                                                          /* a vid or a pid: USB */
    CHECK(ydev_port_key(&p, k, sizeof k) > 0 && strcmp(k, "serial:0000:0001::") == 0);
    printf("  a port without USB identity: port:<name>: ok\n");
}

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>

static void port_set(int i, const char* name, unsigned vid, unsigned pid, const char* ser, const char* loc) {
    yser_port_info* p = &g_ports[i];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "%s", name);
    snprintf(p->serial_number, sizeof p->serial_number, "%s", ser);
    snprintf(p->location, sizeof p->location, "%s", loc);
    p->vid = (uint16_t)vid;
    p->pid = (uint16_t)pid;
    if (i >= g_nports) g_nports = i + 1;
}

static ydev_desc port_desc(const char* role, const char* key, uint32_t device) {
    ydev_desc d;
    memset(&d, 0, sizeof d);
    d.role = role;
    d.family = YBOX_PHOTO;          /* no identify: an open is RUNNING */
    d.key = key;
    d.device = device;
    d.manual = true;
    d.now = now_fn;
    d.silent_ns = -1;
    d.ring = &g_ring;
    return d;
}

/* One retry later: the virtual clock moves past retry_ns, one poll. */
static int retry(ydev_device* dev) {
    g_now += 1100000000LL;
    return ydev_poll(dev, 0);
}

/* The TEXT records of kind `what` joined, as a reader puts them together;
 * how many begin with `first`. g_ntext: how many records of the kind. */
static int g_ntext;
static int texts(const char* what, const char* first, char* out, size_t cap) {
    int n = yrt_ring_drain(&g_ring, g_rec, 16384), i, starts = 0;
    size_t w = strlen(what), at = 0;
    if (cap) out[0] = '\0';
    g_ntext = 0;
    for (i = 0; i < n; i++) {
        const char* t = g_rec[i].u.text;
        if (g_rec[i].source != YRT_SRC_DEVICE || g_rec[i].kind != YDEV_REC_TEXT) continue;
        if (strncmp(t, what, w) != 0 || t[w] != ' ') continue;
        g_ntext++;
        if (first && strncmp(t + w + 1, first, strlen(first)) == 0) starts++;
        if (at + strlen(t + w + 1) < cap) { strcpy(out + at, t + w + 1); at += strlen(t + w + 1); }
    }
    return starts;
}

/* The texts of kind `what` split as the header's RECORDS section tells a
 * reader: a record with fewer than 36 minus the word's length characters
 * ends a text. Returns how many texts ended. g_split_bad (v0.9.0): the
 * records whose numbers break the rule: the index counts from 0 in a
 * text, the text's number is the same in each of its records and one
 * more than the text before's (the texts are of one instance, in a row);
 * the string's NUL is at [37] at the latest. */
static int g_split_bad;
static int split_texts(const char* what, char out[][160], int max) {
    int n = yrt_ring_drain(&g_ring, g_rec, 16384), i, k = 0, piece = 0, no = -1;
    size_t w = strlen(what), room = 36 - w, at = 0;
    g_split_bad = 0;
    for (i = 0; i < n && k < max; i++) {
        const char* t = g_rec[i].u.text;
        const unsigned char* b = g_rec[i].u.bytes;
        size_t len;
        if (g_rec[i].source != YRT_SRC_DEVICE || g_rec[i].kind != YDEV_REC_TEXT) continue;
        if (strncmp(t, what, w) != 0 || t[w] != ' ') continue;
        if (b[37] != 0) g_split_bad++;
        if (b[YDEV_TEXT_PIECE] != piece) g_split_bad++;
        if (piece == 0 && no >= 0 && b[YDEV_TEXT_NO] != (unsigned char)(no + 1)) g_split_bad++;
        if (piece > 0 && b[YDEV_TEXT_NO] != (unsigned char)no) g_split_bad++;
        no = b[YDEV_TEXT_NO];
        piece++;
        len = strnlen(t + w + 1, 37 - w);
        if (at + len < 160) { memcpy(out[k] + at, t + w + 1, len); at += len; }
        out[k][at] = '\0';
        if (len < room) { k++; at = 0; piece = 0; }
    }
    return k;
}

/* A wrapper's own close, which leaves the held list alone. */
static void wrap_close(void* conn) { yser_close((yser_port*)conn); }

/* A pseudo-terminal: the master's descriptor and the slave's name. */
static int pty_open(char* name, size_t cap) {
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    const char* s;
    if (m < 0) return -1;
    if (grantpt(m) != 0 || unlockpt(m) != 0 || (s = ptsname(m)) == NULL || strlen(s) >= cap) {
        close(m);
        return -1;
    }
    snprintf(name, cap, "%s", s);
    return m;
}

static void test_which_port(void) {
    static ydev_device a, b;
    ydev_desc d;
    ydev_stats st;
    char pty1[64], pty2[64], pty3[64], buf[4096], want[600];
    int m1, m2, m3, i;
    m1 = pty_open(pty1, sizeof pty1);
    m2 = pty_open(pty2, sizeof pty2);
    CHECK(m1 >= 0 && m2 >= 0);
    if (m1 < 0 || m2 < 0) return;
    g_fake = true;
    ring_reset();

    /* 1. More ports than the open's stack list holds: v0.7.0 read past
     * its 32 entries (the listing returns the count, not what it wrote) */
    g_nports = 0;
    for (i = 0; i < 40; i++) {
        char nm[40], ser[16];
        snprintf(nm, sizeof nm, "/dev/ysp-device-test-%02d", i);
        snprintf(ser, sizeof ser, "N%02d", i);
        port_set(i, nm, 0x0403, 0x6001, ser, "");
    }
    port_set(40, pty1, 0x16C0, 0x0483, "FAR-AWAY-BOARD", "1-9:1.0");
    d = port_desc("photo", "serial:16C0:0483:FAR-AWAY-BOARD:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_get_stats(&a, &st);
    CHECK(strcmp(st.found, pty1) == 0);
    /* 6. the match kept: the full key, the serial number, the location */
    CHECK(strcmp(st.port_key, "serial:16C0:0483:FAR-AWAY-BOARD:1-9:1.0") == 0);
    CHECK(strcmp(st.serial_number, "FAR-AWAY-BOARD") == 0 && strcmp(st.location, "1-9:1.0") == 0);
    CHECK(strcmp(st.pin, "serial:16C0:0483:FAR-AWAY-BOARD:") == 0);
    ydev_close(&a);
    CHECK(texts("key", "serial:16C0:0483:", buf, sizeof buf) == 1);
    CHECK(strcmp(buf, "serial:16C0:0483:FAR-AWAY-BOARD:1-9:1.0") == 0);
    d = port_desc("photo", "serial:16C0:0483:NONE:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "no listed serial port matches the key (41 listed)") != NULL);
    ydev_close(&a);
    g_list_err = YSER_ERR_IO;
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "the serial port listing failed") != NULL);
    ydev_close(&a);
    g_list_err = 0;
    /* a text of exactly one full record gets an empty one after it: a
     * reader ends a text at a shorter record */
    g_nports = 0;
    port_set(0, pty1, 0x16C0, 0x0483, "ABCDEFGH", "1-9:1.0");
    d = port_desc("photo", "serial:16C0:0483:ABCDEFGH:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_close(&a);
    CHECK(texts("key", "serial:16C0:0483:ABCDEFGH:1-9:1.0", buf, sizeof buf) == 1);
    CHECK(g_ntext == 2 && strcmp(buf, "serial:16C0:0483:ABCDEFGH:1-9:1.0") == 0);
    /* texts of one word in a row come apart by the end rule alone: full
     * (29 for "refused"), two full, short, empty, a full one and a rest;
     * their numbers and indices as the rule says */
    {
        static const char* const texts5[] = {
            "01234567890123456789012345678",
            "abcdefghijabcdefghijabcdefghiABCDEFGHIJABCDEFGHIJABCDEFGHI",
            "short", "", "01234567890123456789012345678-and-more"
        };
        char got[8][160];
        int j;
        memset(got, 0, sizeof got);
        CHECK(ydev_open(&a, &d));
        ring_reset();
        for (j = 0; j < 5; j++) ydev__text(&a, "refused", texts5[j]);
        ydev_close(&a);
        CHECK_I(split_texts("refused", got, 8), 5);
        CHECK_I(g_split_bad, 0);
        for (j = 0; j < 5; j++) CHECK(strcmp(got[j], texts5[j]) == 0);
    }
    printf("  41 listed ports, the key's at the end: ok\n");

    /* 2. A key that matches two ports names neither: v0.7.0 took the first
     * in name order. The reason gives each one's full key. */
    ring_reset();
    g_nports = 0;
    port_set(0, "/dev/ysp-device-test-a", 0x16C0, 0x0483, "S1", "1-1:1.0");
    port_set(1, "/dev/ysp-device-test-b", 0x16C0, 0x0483, "S2", "1-2:1.0");
    port_set(2, "/dev/ysp-device-test-f", 0x0403, 0x6001, "FT1", "");
    d = port_desc("photo", "serial:16C0:0483::", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "the key matches 2 listed ports, give one of their keys: "
                                 "serial:16C0:0483:S1:1-1:1.0 (/dev/ysp-device-test-a), "
                                 "serial:16C0:0483:S2:1-2:1.0 (/dev/ysp-device-test-b)") != NULL);
    for (i = 0; i < 4; i++) CHECK_I(retry(&a), YDEV_OPENING);
    ydev_close(&a);
    /* logged once, not at every retry */
    CHECK_I(texts("refused", "the key matches 2 listed", buf, sizeof buf), 1);
    /* and again after another reason, logged or not */
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    g_list_err = YSER_ERR_IO;
    CHECK_I(retry(&a), YDEV_OPENING);
    g_list_err = 0;
    CHECK_I(retry(&a), YDEV_OPENING);
    CHECK_I(retry(&a), YDEV_OPENING);
    ydev_close(&a);
    CHECK_I(texts("refused", "the key matches 2 listed", buf, sizeof buf), 2);
    d = port_desc("photo", "serial:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "the key matches 3 listed ports") != NULL);
    ydev_close(&a);
    /* one field more names one: its open is tried (and fails here) */
    d = port_desc("photo", "serial:16C0:0483:S2:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "open(/dev/ysp-device-test-b)") != NULL);
    /* a failed open does not keep the port in the held list, for itself
     * or for another instance */
    CHECK_I(retry(&a), YDEV_OPENING);
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "open(/dev/ysp-device-test-b)") != NULL);
    d = port_desc("photo2", "serial:16C0:0483:S2:", 2);
    CHECK(ydev_open(&b, &d));
    CHECK_I(ydev_wait_running(&b, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&b), "open(/dev/ysp-device-test-b)") != NULL);
    ydev_close(&b);
    ydev_close(&a);
    /* many: each key whole, the rest counted. Each port is 90 characters
     * of the reason: 4 fit with room for the count, a fifth would not
     * leave it (wp-16) */
    g_nports = 0;
    for (i = 0; i < 40; i++) {
        char nm[40], ser[64];
        snprintf(nm, sizeof nm, "/dev/ysp-device-test-%02d", i);
        snprintf(ser, sizeof ser, "TEENSY-WITH-A-LONG-SERIAL-NO-%02d", i);
        port_set(i, nm, 0x16C0, 0x0483, ser, "1-1.4.4.4:1.0");
    }
    d = port_desc("photo", "serial:16C0:0483::", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    {
        const char* e = strstr(ydev_error(&a), "the key matches 40 listed ports");
        const char* more = strstr(ydev_error(&a), ", and ");
        int whole = 0;
        CHECK(e != NULL && more != NULL);
        for (i = 0; i < 40; i++) {
            snprintf(want, sizeof want, "serial:16C0:0483:TEENSY-WITH-A-LONG-SERIAL-NO-%02d:1-1.4.4.4:1.0 "
                                        "(/dev/ysp-device-test-%02d)", i, i);
            if (strstr(ydev_error(&a), want)) whole++;
        }
        snprintf(want, sizeof want, ", and %d more", 40 - whole);
        CHECK(whole == 4 && more && strcmp(more, want) == 0);
    }
    ydev_close(&a);
    printf("  an ambiguous key refused, its ports' keys in the reason: ok\n");

    /* 3. The first good open pins the device: after a loss, another board
     * that matches the key is not taken */
    ring_reset();
    g_nports = 0;
    port_set(0, pty1, 0x16C0, 0x0483, "S1", "1-1:1.0");
    d = port_desc("photo", "serial:16C0:0483::", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_get_stats(&a, &st);
    CHECK(strcmp(st.pin, "serial:16C0:0483:S1:") == 0);
    close(m1);                                         /* unplugged */
    m1 = -1;
    for (i = 0; i < 3 && ydev_poll(&a, 0) == YDEV_RUNNING; i++) {}
    CHECK_I(ydev_state(&a), YDEV_LOST);
    g_nports = 0;
    port_set(0, pty2, 0x16C0, 0x0483, "S2", "1-2:1.0");   /* another Teensy */
    CHECK_I(retry(&a), YDEV_LOST);
    CHECK_I(retry(&a), YDEV_LOST);
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    snprintf(want, sizeof want, "(state lost): the device that ran first (serial:16C0:0483:S1:) is not listed; "
                                "other ports match the key, not taken: serial:16C0:0483:S2:1-2:1.0 (%s)", pty2);
    CHECK(strstr(ydev_error(&a), want) != NULL);
    /* the board back, in another socket and under another name */
    m3 = pty_open(pty3, sizeof pty3);
    CHECK(m3 >= 0);
    port_set(1, pty3, 0x16C0, 0x0483, "S1", "1-4:1.0");
    CHECK_I(retry(&a), YDEV_RUNNING);
    ydev_get_stats(&a, &st);
    CHECK(strcmp(st.found, pty3) == 0 && st.opens == 2 && strcmp(st.location, "1-4:1.0") == 0);
    ydev_close(&a);
    CHECK_I(texts("refused", "the device that ran first", buf, sizeof buf), 1);
    /* two boards with the pinned serial number (a constant one): the
     * remedy is mid-session, not a new key */
    g_nports = 0;
    port_set(0, pty3, 0x16C0, 0x0483, "S1", "1-4:1.0");
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev__lose(&a, YDEV_WHY_DISCONNECTED);
    g_nports = 0;
    port_set(0, "/dev/ysp-device-test-c", 0x16C0, 0x0483, "S1", "1-5:1.0");
    port_set(1, "/dev/ysp-device-test-d", 0x16C0, 0x0483, "S1", "1-6:1.0");
    CHECK_I(retry(&a), YDEV_LOST);
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "the device that ran first (serial:16C0:0483:S1:) matches 2 listed ports: "
                                 "unplug the others, or close and open the instance: "
                                 "serial:16C0:0483:S1:1-5:1.0 (/dev/ysp-device-test-c)") != NULL);
    ydev_close(&a);
    /* without a serial number the location is the identity; two ports of
     * one serial number (an FT2232) need the location too */
    g_nports = 0;
    port_set(0, pty3, 0x16C0, 0x0483, "", "1-3:1.0");
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_get_stats(&a, &st);
    CHECK(strcmp(st.pin, "serial:16C0:0483::1-3:1.0") == 0);
    ydev_close(&a);
    g_nports = 0;
    port_set(0, pty3, 0x0403, 0x6010, "FTX", "1-4:1.0");
    port_set(1, "/dev/ysp-device-test-ftx-b", 0x0403, 0x6010, "FTX", "1-4:1.1");
    d = port_desc("photo", "serial:0403:6010:FTX:1-4:1.0", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_get_stats(&a, &st);
    CHECK(strcmp(st.pin, "serial:0403:6010:FTX:1-4:1.0") == 0);
    ydev_close(&a);
    CHECK(texts("pin", "serial:0403:6010:FTX:1-4:1.0", buf, sizeof buf) == 1);
    printf("  the first device pinned: another board refused, the same one taken again: ok\n");

    /* 4. Two instances, one port: the second is refused while the first
     * holds it; another handle is refused by the OS (TIOCEXCL) */
    ring_reset();
    g_nports = 0;
    port_set(0, pty2, 0x16C0, 0x0483, "S2", "1-2:1.0");
    d = port_desc("photo", "serial:16C0:0483::", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    d = port_desc("photo2", "serial:16C0:0483:S2:", 2);
    CHECK(ydev_open(&b, &d));
    CHECK_I(ydev_wait_running(&b, 0), YDEV_ERR_TIMEOUT);
    snprintf(want, sizeof want, "%s is held by role photo in this process", pty2);
    CHECK(strstr(ydev_error(&b), want) != NULL);
#if defined(__linux__)
    if (geteuid() != 0) {
        yser_port other;
        yser_desc sd;
        memset(&other, 0, sizeof other);
        memset(&sd, 0, sizeof sd);
        sd.device = pty2;
        CHECK(!yser_open(&other, &sd));
        CHECK(strstr(yser_error(&other), "busy") != NULL);
        yser_close(&other);
    }
#endif
    ydev_close(&a);
    CHECK_I(retry(&b), YDEV_RUNNING);
    /* a lost instance's port is closed, so another may take it */
    ydev__lose(&b, YDEV_WHY_DISCONNECTED);
    d = port_desc("photo", "serial:16C0:0483:S2:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_close(&a);
    ydev_close(&b);
#if defined(__linux__) || defined(__APPLE__)
    if (geteuid() != 0) {
        /* another program holds it exclusive: the OS refuses the open
         * (EBUSY; macOS's flock EWOULDBLOCK), and the reason says why */
        yser_port other;
        yser_desc sd;
        memset(&other, 0, sizeof other);
        memset(&sd, 0, sizeof sd);
        sd.device = pty2;
        sd.exclusive = true;
        CHECK(yser_open(&other, &sd));
        d = port_desc("photo", "serial:16C0:0483:S2:", 1);
        CHECK(ydev_open(&a, &d));
        CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
        CHECK(strstr(ydev_error(&a), "the port is held by another program (a serial monitor, an uploader) "
                                     "or handle: close it") != NULL);
        yser_close(&other);
        CHECK_I(retry(&a), YDEV_RUNNING);
        ydev_close(&a);
        CHECK_I(texts("refused", NULL, buf, sizeof buf), 0);
        CHECK(strstr(buf, "held by another program") != NULL);
    }
#endif
    printf("  one port, one instance: the second refused, then taken: ok\n");

    /* 6. A wrapped transport whose close calls yser_close() itself: after
     * a loss the instance must not find the port held by itself */
    {
        ydev_transport t = ydev_serial_transport(&a);
        t.close = wrap_close;
        g_nports = 0;
        port_set(0, pty2, 0x16C0, 0x0483, "S2", "1-2:1.0");
        d = port_desc("photo", "serial:16C0:0483:S2:", 1);
        d.transport = t;
        CHECK(ydev_open(&a, &d));
        CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
        ydev__lose(&a, YDEV_WHY_DISCONNECTED);
        CHECK_I(retry(&a), YDEV_RUNNING);
        ydev_get_stats(&a, &st);
        CHECK_I(st.opens, 2);
        ydev_close(&a);
        d = port_desc("photo2", "serial:16C0:0483:S2:", 2);
        CHECK(ydev_open(&b, &d));                       /* the close freed it */
        CHECK_I(ydev_wait_running(&b, 0), YDEV_RUNNING);
        ydev_close(&b);
    }
    printf("  a wrapped transport's own close, a loss and a reconnect: ok\n");

    /* 5. Ports without USB identity: "serial:" matches none of them, and
     * "port:" names one */
    g_nports = 0;
    port_set(0, "/dev/ysp-device-test-s0", 0, 0, "", "");
    port_set(1, pty2, 0, 0, "", "");
    d = port_desc("photo", "serial:", 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&a), "no listed serial port matches the key (2 listed)") != NULL);
    ydev_close(&a);
    snprintf(want, sizeof want, "port:%s", pty2);
    d = port_desc("photo", want, 1);
    CHECK(ydev_open(&a, &d));
    CHECK_I(ydev_wait_running(&a, 0), YDEV_RUNNING);
    ydev_get_stats(&a, &st);
    CHECK(strcmp(st.port_key, want) == 0 && st.pin[0] == '\0' && st.serial_number[0] == '\0');
    ydev_close(&a);

    g_fake = false;
    g_nports = 0;
    if (m1 >= 0) close(m1);
    close(m2);
    if (m3 >= 0) close(m3);
    printf("  ports without USB identity: ok\n");
}
#endif

/* v0.9.1: the waits read the clock before they look.
 *
 * ydev_wait_running() on the reader thread, the real clock: a caller
 * stalled between its look at the state and the clock read after it, while
 * the reader opens the device, gets RUNNING, not a TIMEOUT. The open waits
 * at a gate, so the first look sees OPENING; desc.now's third read in the
 * main thread (the first sets the wait's end, the second comes before the
 * first look, the third after it) opens the gate and holds the caller until
 * the reader reports RUNNING and the wait's end has passed (wst-01). The
 * stall is disarmed before the close, which reads desc.now too. */
#if defined(_WIN32)
static DWORD g_main_tid;
static int on_main(void) { return GetCurrentThreadId() == g_main_tid; }
#else
static pthread_t g_main_th;
static int on_main(void) { return pthread_equal(pthread_self(), g_main_th); }
#endif
static int g_stall_reads = -1;   /* main-thread reads before the stall; -1 off */
static int64_t g_stall_end;      /* past the wait's end: the stall lasts past it */
static int64_t g_stall_wait;
static int64_t stall_now(void* ctx) {
    int64_t t = yrt_now_ns();
    (void)ctx;
    if (on_main() && g_stall_reads >= 0) {
        int k = g_stall_reads--;
        /* from the value the wait's end is made of, 1 us past that end */
        if (k == 2) g_stall_end = t + g_stall_wait + YRT_US(1);
        if (k == 0) {
            int64_t give_up = yrt_now_ns() + YRT_S(5);
            gate_set(0);
            while ((ydev_state(&g_dev) != YDEV_RUNNING || yrt_now_ns() <= g_stall_end) && yrt_now_ns() < give_up)
                (void)yrt_sleep_ns(1000000);
            t = yrt_now_ns();
        }
    }
    return t;
}

/* The reader's own deadlines on the virtual clock, in manual mode: the
 * first desc.now read after a read of the kind g_jump_on (1 nothing, 2
 * bytes) moves the clock g_jump_ns, as a reader stalled there would see it. */
static int     g_jump_on, g_jumps;
static int64_t g_jump_ns;
static int64_t jump_now(void* ctx) {
    if (g_jumps > 0 && g_after_read && g_after_read == g_jump_on) {
        g_now += g_jump_ns;
        g_jumps--;
    }
    g_after_read = 0;
    return now_fn(ctx);
}

static void test_wait_stall(void) {
    ydev_stats st;
    int rc, hit;
    int64_t t0;
#if defined(_WIN32)
    g_main_tid = GetCurrentThreadId();
#else
    g_main_th = pthread_self();
#endif
    g_real = true;
    t0 = yrt_now_ns();
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.t0 = t0 - 1000000000;
    gate_set(1);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        d.manual = false;
        d.now = stall_now;
        d.no_elevate = true;
        CHECK(ydev_open(&g_dev, &d));
    }
    g_stall_wait = YRT_MS(200);
    g_stall_reads = 2;
    rc = ydev_wait_running(&g_dev, g_stall_wait);
    hit = g_stall_reads < 0;
    g_stall_reads = -1;
    gate_set(0);
    CHECK(hit);
    if (rc != YDEV_RUNNING) fprintf(stderr, "device_test: wait stall: %s\n", ydev_error(&g_dev));
    CHECK_I(rc, YDEV_RUNNING);
    ydev_close(&g_dev);
    g_real = false;

    /* identify: a reader stalled after an empty read past the try's end
     * looks once more and finds the answer that came in the stall; it
     * asked again before, and after three such stalls the device FAILED
     * as a wrong one (wst-02). The answer comes 30 ms after "i", so the
     * first 10 ms read is empty */
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.ident_delay_ns = YRT_MS(30);
    g_after_read = 0;
    g_jump_on = 1; g_jumps = 1; g_jump_ns = YRT_MS(600);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        d.now = jump_now;
        CHECK(ydev_open(&g_dev, &d));
    }
    CHECK_I(ydev_poll(&g_dev, YRT_MS(20)), YDEV_RUNNING);
    CHECK_I(g_jumps, 0);
    CHECK_I(g_b.ident_queries, 1);
    g_jumps = 0;
    ydev_close(&g_dev);

    /* the same after bytes that are not the answer: the try's end judged
     * by the clock before the gather (wst-03) */
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.ident_delay_ns = YRT_MS(30);
    g_b.ident_chatter = true;
    g_after_read = 0;
    g_jump_on = 2; g_jumps = 1; g_jump_ns = YRT_MS(600);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        d.now = jump_now;
        CHECK(ydev_open(&g_dev, &d));
    }
    CHECK_I(ydev_poll(&g_dev, YRT_MS(20)), YDEV_RUNNING);
    CHECK_I(g_jumps, 0);
    CHECK_I(g_b.ident_queries, 1);
    g_jumps = 0;
    ydev_close(&g_dev);

    /* silence: a reader stalled 2.5 s after an empty read while the board
     * sent its syncs is not SILENT (wst-04) */
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_jumps = 0;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        d.now = jump_now;
        CHECK(ydev_open(&g_dev, &d));
    }
    run_until(g_now + YRT_MS(500));
    CHECK_I(ydev_state(&g_dev), YDEV_RUNNING);
    g_after_read = 0;
    g_jump_on = 1; g_jumps = 1; g_jump_ns = YRT_MS(2500);
    {
        int i;
        for (i = 0; i < 50 && g_jumps > 0; i++) (void)ydev_poll(&g_dev, YRT_MS(20));
    }
    CHECK_I(g_jumps, 0);
    g_jumps = 0;
    run_until(g_now + YRT_MS(200));
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.state, YDEV_RUNNING);
    CHECK_I(st.opens, 1);
    ydev_close(&g_dev);
    printf("  waits read the clock first: a stalled wait, identify and silence: ok\n");
}

/* v0.9.2: a wait that ends after the reader made the device FAILED gives
 * the reader's message. The reader wrote it, then published FAILED; a
 * wait whose look came between the two wrote its TIMEOUT message over
 * it, and the next wait found FAILED and kept that message (CI, the
 * Python binding's 50 ms slices: "did not run in time (state opening)"
 * for a wrong device).
 *
 * Thread mode, the real clock. A LINE board that does not identify; the
 * reader's clock runs 100 ms ahead at each read while the port is open,
 * so identify gives up at once. The reader's first clock read after its
 * close (the FAILED state record) waits at a gate: there, the old order
 * had written the message and not yet published FAILED (fmg-01). A
 * wait(0) then sees OPENING and writes its TIMEOUT message. A second wait
 * looks (OPENING) and, at its clock read after the look, opens the gate
 * and holds until FAILED is published; it then returns the clock value of
 * its look, so the wait ends on its TIMEOUT path after FAILED (fmg-02). */
static volatile long g_fm;   /* 1 armed, 2 the reader waits, 3 go on */
static long fm_get(void) {
#if defined(_WIN32)
    return InterlockedCompareExchange(&g_fm, 0, 0);
#else
    return __atomic_load_n(&g_fm, __ATOMIC_ACQUIRE);
#endif
}
static void fm_set(long v) {
#if defined(_WIN32)
    InterlockedExchange(&g_fm, v);
#else
    __atomic_store_n(&g_fm, v, __ATOMIC_RELEASE);
#endif
}
static int64_t g_fm_skew;          /* the reader thread's */
static int     g_fm_reads = -1;    /* the main thread's reads before its stall */
static int64_t g_fm_look;
static int64_t fm_now(void* ctx) {
    int64_t t = yrt_now_ns(), give_up = t + YRT_S(5);
    (void)ctx;
    if (on_main()) {
        if (g_fm_reads >= 0) {
            int k = g_fm_reads--;
            if (k == 1) g_fm_look = t;
            if (k == 0) {
                fm_set(3);
                while (ydev_state(&g_dev) != YDEV_FAILED && yrt_now_ns() < give_up) (void)yrt_sleep_ns(1000000);
                return g_fm_look;
            }
        }
        return t;
    }
    if (g_b.opens == 1 && !g_b.open && fm_get() == 1) {
        fm_set(2);
        while (fm_get() != 3 && yrt_now_ns() < give_up) (void)yrt_sleep_ns(1000000);
    }
    if (g_b.open) g_fm_skew += YRT_MS(100);
    return t + g_fm_skew;
}

static void test_fail_message(void) {
    int64_t give_up;
    int rc, f0 = g_failures;
#if defined(_WIN32)
    g_main_tid = GetCurrentThreadId();
#else
    g_main_th = pthread_self();
#endif
    g_real = true;
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.t0 = yrt_now_ns() - 1000000000;
    g_b.no_identity = true;
    g_fm_skew = 0;
    fm_set(1);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        d.manual = false;
        d.now = fm_now;
        d.no_elevate = true;
        CHECK(ydev_open(&g_dev, &d));
    }
    give_up = yrt_now_ns() + YRT_S(5);
    while (fm_get() != 2 && yrt_now_ns() < give_up) (void)yrt_sleep_ns(1000000);
    CHECK_I(fm_get(), 2);
    CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&g_dev), "did not run in time") != NULL);
    g_fm_reads = 2;
    rc = ydev_wait_running(&g_dev, YRT_S(5));
    CHECK_I(g_fm_reads, -1);
    g_fm_reads = -1;
    fm_set(3);
    if (!strstr(ydev_error(&g_dev), "did not answer"))
        fprintf(stderr, "device_test: fail message: %s\n", ydev_error(&g_dev));
    CHECK_I(rc, YDEV_ERR_STATE);
    CHECK(strstr(ydev_error(&g_dev), "did not answer as a line device") != NULL);
    /* at once: a wait that waited out its timeout now ends with the
     * reader's reason too (dev-27) */
    give_up = yrt_now_ns();
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(1)), YDEV_ERR_STATE);
    CHECK(yrt_now_ns() - give_up < YRT_MS(500));
    CHECK(strstr(ydev_error(&g_dev), "did not answer as a line device") != NULL);
    CHECK_I(ydev_state(&g_dev), YDEV_FAILED);
    ydev_close(&g_dev);
    fm_set(0);
    g_real = false;
    if (g_failures == f0) printf("  a wait across the reader's FAILED gives the reader's message: ok\n");
}

static void test_wait_running(void) {
    char key[64];
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        snprintf(key, sizeof key, "%s", "serial:16C0:0483::");
        d.key = key;
        CHECK(ydev_open(&g_dev, &d));
    }
    key[0] = '\0';              /* the caller's buffer is gone: the handle has a copy */
    CHECK_I(ydev_state(&g_dev), YDEV_OPENING);
    /* the old USAGE: a pulse right after the open is refused */
    CHECK_I(ydev_out_pulse(&g_dev, 1, YRT_MS(2)), YDEV_ERR_STATE);
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(3)), YDEV_RUNNING);
    CHECK_I(ydev_out_pulse(&g_dev, 1, YRT_MS(2)), YDEV_OK);
    CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_RUNNING);   /* already: look once */
    /* unplugged: LOST, and found again by the copied key */
    g_b.gone_from = g_now;
    g_b.gone_until = g_now + 1500000000LL;
    run_until(g_now + 500000000LL);
    CHECK_I(ydev_state(&g_dev), YDEV_LOST);
    run_until(g_now + 1000000000LL);   /* v0.7.0: a reopen failed, and says why */
    CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&g_dev), "did not run in time (state lost): SIM1 is unplugged") != NULL);
    run_until(g_now + 2500000000LL);   /* the caller's clock passes the gap */
    CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_RUNNING);
    CHECK_I(g_b.opens, 2);
    /* lost again, before a reopen: the good open cleared the old reason */
    g_b.gone_from = g_now;
    g_b.gone_until = g_now + 1500000000LL;
    run_until(g_now + 500000000LL);
    CHECK_I(ydev_wait_running(&g_dev, 0), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&g_dev), "(state lost)") != NULL && strstr(ydev_error(&g_dev), "unplugged") == NULL);
    ydev_close(&g_dev);
    /* closed: the wait ends at once with a message */
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(1)), YDEV_ERR_STATE);
    CHECK(strstr(ydev_error(&g_dev), "not open") != NULL);
    /* no device at the key: the virtual clock stands still while the open
     * fails, so the wait gives up instead of spinning */
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.gone_from = 0;
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(1)), YDEV_ERR_TIMEOUT);
    CHECK(strstr(ydev_error(&g_dev), "did not run in time (state opening): SIM1 is unplugged") != NULL);
    ydev_close(&g_dev);
    test_open_reasons();
    CHECK(strcmp(ydev_strerror(YDEV_ERR_TIMEOUT), "the device did not run in time") == 0);
    CHECK(strcmp(ydev_strerror(0), "ok") == 0);
    printf("  wait for RUNNING, the copied key, a refused early pulse: ok\n");
}

/* --- outputs ---------------------------------------------------------------------- */

/* A trigger box behind a fake transport: it keeps every write (bytes and
 * time) and every change of the modem lines. On the virtual clock a read
 * that finds nothing moves the clock; on the real clock it sleeps 1 ms. */
typedef struct obox {
    uint8_t  bytes[65536];
    int      nbytes;
    int64_t  wt[16384];       /* each write: time, first byte, size        */
    int      wfirst[16384], wn[16384];
    int      nw;
    uint32_t lcode[256], lchanged[256];
    int      nl;
    bool     open, fail;
    int      opens;
    int64_t  wcost;           /* virtual clock: what a write or a line
                               * change takes, as a USB write does         */
} obox;

static obox g_o;
/* Called inside each write: the frame thread acting while a write runs. */
static void (*g_write_hook)(void);

static void* o_open(void* user, const char* key, char* found, size_t cap) {
    obox* o = (obox*)user;
    if (!ydev_key_match(key, "serial:0403:6001:TB1:A") && strcmp(key, "parallel:") != 0) return NULL;
    o->open = true;
    o->opens++;
    snprintf(found, cap, "TB1");
    return o;
}

static int o_read(void* conn, uint8_t* buf, int cap, int64_t timeout_ns) {
    (void)conn; (void)buf; (void)cap;
    if (g_real) (void)yrt_sleep_ns(1000000);
    else g_now += timeout_ns;
    return 0;
}

static int o_write(void* conn, const uint8_t* buf, int n) {
    obox* o = (obox*)conn;
    int64_t t = now_fn(NULL);
    if (o->fail) return -1;
    if (g_write_hook) g_write_hook();
    if (o->nw < 16384) { o->wt[o->nw] = t; o->wfirst[o->nw] = o->nbytes; o->wn[o->nw++] = n; }
    if (o->nbytes + n <= (int)sizeof o->bytes) { memcpy(o->bytes + o->nbytes, buf, (size_t)n); o->nbytes += n; }
    if (!g_real) g_now += o->wcost;
    return n;
}

static int o_lines(void* conn, uint32_t code, uint32_t changed) {
    obox* o = (obox*)conn;
    if (o->nl < 256) { o->lcode[o->nl] = code; o->lchanged[o->nl++] = changed; }
    if (!g_real) g_now += o->wcost;
    return 0;
}

static void o_close(void* conn) { ((obox*)conn)->open = false; }

static ydev_transport ofake(bool with_read) {
    ydev_transport tr;
    memset(&tr, 0, sizeof tr);
    tr.open = o_open;
    tr.read = with_read ? o_read : NULL;
    tr.write = o_write;
    tr.close = o_close;
    tr.lines = o_lines;
    tr.user = &g_o;
    return tr;
}

static ydev_desc odesc(int family) {
    ydev_desc d;
    memset(&d, 0, sizeof d);
    d.role = "trig";
    d.family = family;
    d.key = family == YBOX_PARALLEL ? "parallel:" : "serial:0403:6001:TB1:";
    d.device = 5;
    d.transport = ofake(family != YBOX_PARALLEL);
    d.ring = &g_ring;
    d.manual = true;
    d.now = now_fn;
    d.probe_ns = -1;
    d.no_identify = true;
    return d;
}

static ydev_device g_out;

/* Polls the output instance until virtual time t. */
static void orun_until(int64_t t) {
    while (g_now < t) {
        int64_t before = g_now;
        (void)ydev_poll(&g_out, YRT_MS(1));
        if (g_now == before) g_now += 1000000;
    }
}

static bool obytes_are(const uint8_t* want, int n) {
    int i;
    if (g_o.nbytes != n) {
        fprintf(stderr, "device_test: %d bytes written, want %d:", g_o.nbytes, n);
        for (i = 0; i < g_o.nbytes; i++) fprintf(stderr, " %02X", g_o.bytes[i]);
        fprintf(stderr, "\n");
        return false;
    }
    return memcmp(g_o.bytes, want, (size_t)n) == 0;
}

static void ostart(const ydev_desc* d) {
    memset(&g_o, 0, sizeof g_o);
    ring_reset();
    CHECK(ydev_open(&g_out, d));
    CHECK_I(ydev_poll(&g_out, YRT_MS(1)), YDEV_RUNNING);
}

/* The OUT records in the ring, in order. */
static int g_nout;
static yrt_event g_outrec[4096];
static int g_ntext;
static char g_text[16][40];
static void odrain(void) {
    int i, n = yrt_ring_drain(&g_ring, g_rec, 16384);
    g_nout = 0;
    g_ntext = 0;
    for (i = 0; i < n; i++) {
        if (g_rec[i].source != YRT_SRC_DEVICE) continue;
        if (g_rec[i].kind == YDEV_REC_OUT && g_nout < 4096) g_outrec[g_nout++] = g_rec[i];
        if (g_rec[i].kind == YDEV_REC_TEXT && strncmp(g_rec[i].u.text, "mark ", 5) == 0 && g_ntext < 16)
            memcpy(g_text[g_ntext++], g_rec[i].u.text, 40);
    }
}

/* The bytes of each byte family, from the open to the stop. */
static void test_out_bytes(void) {
    ydev_desc d;
    /* TriggerBox: a 0 after the open; a byte holds; a pulse's 0 from the
     * host; a set cancels a pending 0; 0 then 0xFF at the stop */
    {
        static const uint8_t want[] = { 0x00, 0x05, 0x07, 0x00, 0x09, 0x03, 0x00, 0xFF };
        int64_t t;
        d = odesc(YBOX_TRIGGERBOX);
        ostart(&d);
        CHECK_I(ydev_out_set(&g_out, 5), YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 7, 2000000), YDEV_OK);
        t = g_now;
        orun_until(t + 3000000);
        CHECK(g_o.nw == 4 && g_o.wt[3] - g_o.wt[2] >= 2000000 && g_o.wt[3] - g_o.wt[2] < 3000000);
        CHECK_I(ydev_out_pulse(&g_out, 9, 2000000), YDEV_OK);
        CHECK_I(ydev_out_set(&g_out, 3), YDEV_OK);
        orun_until(g_now + 5000000);
        CHECK_I(ydev_out_pulse(&g_out, 1, 0), YDEV_ERR_ARG);     /* no width: no pulse */
        CHECK_I(ydev_out_set(&g_out, 256), YDEV_ERR_ARG);
        ydev_close(&g_out);
        CHECK(obytes_are(want, (int)sizeof want));
    }
    /* BioSemi: every code is the box's 8 ms pulse; no 0 at the open or the
     * stop; a width other than 8 ms is refused, at the call and at start */
    {
        static const uint8_t want[] = { 0x05, 0x05, 0x05 };
        d = odesc(YBOX_BIOSEMI);
        ostart(&d);
        CHECK_I(ydev_out_set(&g_out, 5), YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 5, 2000000), YDEV_ERR_ARG);
        CHECK_I(ydev_out_pulse(&g_out, 5, 0), YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 5, 8500000), YDEV_OK);
        orun_until(g_now + 20000000);
        ydev_close(&g_out);
        CHECK(obytes_are(want, (int)sizeof want));
        d.pulse_ns = 2000000;
        CHECK(!ydev_open(&g_out, &d) && strstr(ydev_error(&g_out), "8 ms"));
    }
    /* MMBT-S at switch P is BioSemi's case; at switch S a byte holds */
    {
        static const uint8_t want_p[] = { 0x07 };
        static const uint8_t want_s[] = { 0x00, 0x07, 0x00 };
        d = odesc(YBOX_MMBTS);
        ostart(&d);
        CHECK_I(ydev_out_pulse(&g_out, 7, 2000000), YDEV_ERR_ARG);
        CHECK_I(ydev_out_pulse(&g_out, 7, 8000000), YDEV_OK);
        ydev_close(&g_out);
        CHECK(obytes_are(want_p, 1));
        d.latched = true;
        ostart(&d);
        CHECK_I(ydev_out_pulse(&g_out, 7, 2000000), YDEV_OK);
        orun_until(g_now + 4000000);
        ydev_close(&g_out);
        CHECK(obytes_are(want_s, 3));
    }
    /* The parallel port's family on a transport without read */
    {
        static const uint8_t want[] = { 0x00, 0x81, 0x00 };
        d = odesc(YBOX_PARALLEL);
        ostart(&d);
        CHECK_I(ydev_out_pulse(&g_out, 0x81, 1000000), YDEV_OK);
        orun_until(g_now + 2000000);
        ydev_close(&g_out);
        CHECK(obytes_are(want, 3));
        memset(&d.transport, 0, sizeof d.transport);
        CHECK(!ydev_open(&g_out, &d) && strstr(ydev_error(&g_out), "ydev_parallel_transport"));
    }
    /* DTR and RTS: both low at the open; only the lines that change */
    {
        d = odesc(YBOX_LINES);
        ostart(&d);
        CHECK_I(ydev_out_set(&g_out, 1), YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 2, 1000000), YDEV_OK);
        orun_until(g_now + 2000000);
        CHECK_I(ydev_out_set(&g_out, 4), YDEV_ERR_ARG);
        ydev_close(&g_out);
        CHECK_I(g_o.nl, 4);
        CHECK(g_o.lcode[0] == 0 && g_o.lchanged[0] == 3);
        CHECK(g_o.lcode[1] == 1 && g_o.lchanged[1] == 1);
        CHECK(g_o.lcode[2] == 2 && g_o.lchanged[2] == 3);
        CHECK(g_o.lcode[3] == 0 && g_o.lchanged[3] == 2);
        CHECK_I(g_o.nbytes, 0);
    }
    /* XID: mp (whole ms, sent when it changes) then mh, in one write */
    {
        static const uint8_t want[] = { 'm', 'p', 0, 0, 0, 0, 'm', 'h', 0x02, 0x01,
                                        'm', 'h', 0x03, 0x00,
                                        'm', 'p', 5, 0, 0, 0, 'm', 'h', 0x01, 0x00,
                                        'm', 'h', 0x02, 0x00,
                                        'm', 'p', 0, 0, 0, 0, 'm', 'h', 0x00, 0x00 };
        ydev_out_info oi;
        d = odesc(YBOX_XID);
        ostart(&d);
        CHECK_I(ydev_out_set(&g_out, 0x0102), YDEV_OK);
        CHECK_I(ydev_out_set(&g_out, 3), YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 1, 4800000), YDEV_OK);
        ydev_out_last(&g_out, &oi);
        CHECK(oi.width_ns == 5000000 && (oi.flags & YDEV_OUT_DEVICE_TIMED) && oi.result == YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 2, 5000000), YDEV_OK);
        CHECK_I(ydev_out_set(&g_out, 0), YDEV_OK);
        CHECK_I(ydev_out_set(&g_out, 0x10000), YDEV_ERR_ARG);
        ydev_close(&g_out);
        CHECK(obytes_are(want, (int)sizeof want));
        CHECK_I(g_o.nw, 5);
    }
    /* The line protocol: o and p */
    {
        static const char want[] = "o 5\np 1 2000\n";
        d = odesc(YBOX_LINE);
        ostart(&d);
        CHECK_I(ydev_out_set(&g_out, 5), YDEV_OK);
        CHECK_I(ydev_out_pulse(&g_out, 1, 2000000), YDEV_OK);
        ydev_close(&g_out);     /* the board ends p at 0: nothing held at the stop */
        CHECK(obytes_are((const uint8_t*)want, (int)sizeof want - 1));
    }
    /* No outputs: a photodiode */
    {
        d = odesc(YBOX_PHOTO);
        ostart(&d);
        CHECK_I(ydev_out_set(&g_out, 1), YDEV_ERR_FAMILY);
        ydev_close(&g_out);
    }
    printf("  output bytes: TriggerBox, BioSemi, MMBT-S (P and S), parallel, DTR and RTS, XID, line: ok\n");
}

/* The DEVICE_OUT records: contents, pulses and their trailing edges,
 * replaced and canceled edges, failures, marks, the trigger channel. */
static void test_out_records(void) {
    ydev_desc d = odesc(YBOX_TRIGGERBOX);
    const yrt_event* r;
    int64_t lead_t1;
    d.pulse_ns = 1000000;
    ostart(&d);
    odrain();                                   /* the open's 0 */
    CHECK_I(g_nout, 1);
    CHECK(g_nout == 1 && g_outrec[0].u.u32[8] == 0 && g_outrec[0].u.u16[18] == 0);
    /* a pulse and its trailing edge */
    CHECK_I(ydev_out_pulse(&g_out, 12, 2000000), YDEV_OK);
    orun_until(g_now + 3000000);
    odrain();
    CHECK_I(g_nout, 2);
    if (g_nout == 2) {
        r = &g_outrec[0];
        CHECK(r->aux == 5 && (int64_t)r->t_ns == r->u.i64[0] && r->u.i64[1] >= r->u.i64[0]);
        CHECK(r->u.i64[2] == 2000000 && r->u.i64[3] == 0 && r->u.u32[8] == 12);
        CHECK_I(r->u.u16[18], YDEV_OUT_PULSE);
        lead_t1 = r->u.i64[1];
        r = &g_outrec[1];
        CHECK_I(r->u.u16[18], YDEV_OUT_TRAILING);
        CHECK(r->u.u16[19] == g_outrec[0].u.u16[19] && r->u.u32[8] == 0);
        /* from the leading write's start (v0.3.1), at least 0.25 ms after
         * its end */
        CHECK(r->u.i64[0] >= g_outrec[0].u.i64[0] + 2000000 && r->u.i64[0] >= lead_t1 + 250000 &&
              r->u.i64[0] < g_outrec[0].u.i64[0] + 3000000);
        CHECK(r->u.i64[2] == r->u.i64[0] - g_outrec[0].u.i64[0]);       /* the host width */
    }
    /* a pulse that moves a pending edge; a set that cancels one */
    CHECK_I(ydev_out_pulse(&g_out, 1, 2000000), YDEV_OK);
    CHECK_I(ydev_out_pulse(&g_out, 2, 2000000), YDEV_OK);
    orun_until(g_now + 3000000);
    CHECK_I(ydev_out_pulse(&g_out, 3, 2000000), YDEV_OK);
    CHECK_I(ydev_out_set(&g_out, 4), YDEV_OK);
    orun_until(g_now + 3000000);
    odrain();
    CHECK_I(g_nout, 5);
    if (g_nout == 5) {
        CHECK(g_outrec[1].u.u16[18] == (YDEV_OUT_PULSE | YDEV_OUT_REPLACED));
        CHECK(g_outrec[2].u.u16[18] == YDEV_OUT_TRAILING && g_outrec[2].u.u16[19] == g_outrec[1].u.u16[19]);
        CHECK(g_outrec[3].u.u32[8] == 3 && g_outrec[4].u.u32[8] == 4 && g_outrec[4].u.u16[18] == 0);
    }
    /* failures are records too */
    CHECK_I(ydev_out_set(&g_out, 300), YDEV_ERR_ARG);
    g_o.fail = true;
    CHECK_I(ydev_out_set(&g_out, 1), YDEV_ERR_IO);
    g_o.fail = false;
    odrain();
    CHECK(g_nout == 2 && (g_outrec[0].u.u16[18] & YDEV_OUT_FAILED) && (g_outrec[1].u.u16[18] & YDEV_OUT_FAILED));
    /* a mark: desc.pulse_ns's pulse, then its text */
    CHECK_I(ydev_out_mark(&g_out, 6, "condition A, block 2, trial 17: the long label"), YDEV_OK);
    orun_until(g_now + 2000000);
    odrain();
    CHECK(g_nout == 2 && g_outrec[0].u.u16[18] == (YDEV_OUT_PULSE | YDEV_OUT_MARK) && g_outrec[0].u.i64[2] == 1000000);
    CHECK(g_ntext == 2 && strcmp(g_text[0], "mark condition A, block 2, trial 17: th") == 0 &&
          strcmp(g_text[1], "mark e long label") == 0);
    /* the trigger channel with a fake flip: the screen's worker would call
     * this at the planned vblank */
    {
        yscr_trigger_desc ch = ydev_trigger_channel(&g_out, 250000);
        yscr_trigger_info ti;
        memset(&ti, 0, sizeof ti);
        ti.deadline_ns = g_now - 20000;
        ti.fired_ns = g_now;
        ti.code = 33;
        CHECK(ch.fn == ydev_trigger_fn && ch.ctx == (void*)&g_out && ch.offset_ns == 250000 &&
              strcmp(ch.name, "trig") == 0);
        ch.fn(ch.ctx, &ti);
        ti.flags = YSCR_TRIG_FLUSHED;           /* the screen's close: nothing */
        ch.fn(ch.ctx, &ti);
        orun_until(g_now + 2000000);
        odrain();
        CHECK_I(g_nout, 2);
        CHECK(g_nout == 2 && g_outrec[0].u.u16[18] == (YDEV_OUT_PULSE | YDEV_OUT_FLIP) &&
              g_outrec[0].u.i64[3] == ti.deadline_ns && g_outrec[0].u.u32[8] == 33);
        CHECK(g_nout == 2 && g_outrec[1].u.u16[18] == YDEV_OUT_TRAILING);
    }
    /* a pending edge at the stop: written at once, flagged */
    CHECK_I(ydev_out_pulse(&g_out, 8, 50000000), YDEV_OK);
    ydev_close(&g_out);
    odrain();
    CHECK(g_nout >= 2 && g_outrec[1].u.u16[18] == (YDEV_OUT_TRAILING | YDEV_OUT_FLUSHED));
    /* not running: refused and recorded */
    d.key = "serial:0403:6001:NOPE:";
    memset(&g_o, 0, sizeof g_o);
    ring_reset();
    CHECK(ydev_open(&g_out, &d));
    CHECK_I(ydev_poll(&g_out, YRT_MS(1)), YDEV_OPENING);
    CHECK_I(ydev_out_pulse(&g_out, 1, 1000000), YDEV_ERR_STATE);
    odrain();
    CHECK(g_nout == 1 && (g_outrec[0].u.u16[18] & YDEV_OUT_FAILED));
    CHECK_I(g_o.nbytes, 0);
    {
        ydev_stats st;
        ydev_get_stats(&g_out, &st);
        CHECK(st.outs == 1 && st.out_errors == 1);
    }
    ydev_close(&g_out);
    CHECK_I(ydev_out_set(&g_out, 1), YDEV_ERR_STATE);   /* after the stop */
    printf("  output records: pulse and trailing edge, replaced, canceled, failed, mark, trigger channel: ok\n");
}

/* Polls in 10 us steps until virtual time t. */
static void orun_fine(int64_t t) {
    while (g_now < t) {
        int64_t before = g_now;
        (void)ydev_poll(&g_out, 10000);
        if (g_now == before) g_now += 10000;
    }
}

/* One pulse of width w whose writes each take 0.4 ms of virtual time:
 * true with the leading write's start and return and the trailing
 * write's start. */
static bool ohold_pulse(int64_t w, int64_t* t0, int64_t* t1, int64_t* off) {
    g_o.wcost = 400000;
    if (ydev_out_pulse(&g_out, 1, w) != YDEV_OK) return false;
    orun_fine(g_now + w + 2000000);
    g_o.wcost = 0;
    odrain();
    if (g_nout != 2 || g_outrec[1].u.u16[18] != YDEV_OUT_TRAILING) return false;
    *t0 = g_outrec[0].u.i64[0];
    *t1 = g_outrec[0].u.i64[1];
    *off = g_outrec[1].u.i64[0];
    return *t1 - *t0 == 400000;
}

/* Where a host-timed pulse ends (v0.3.1): at the later of the leading
 * write's start + width and its return + desc.min_hold_ns, within one
 * 10 us poll step. Until v0.3.0 it was the return + width. */
static void test_out_hold(void) {
    static const int fam[3] = { YBOX_TRIGGERBOX, YBOX_LINES, YBOX_PARALLEL };
    int f;
    int64_t t0, t1, off;
    ydev_desc d;
    for (f = 0; f < 3; f++) {
        int64_t hold = fam[f] == YBOX_PARALLEL ? 0 : 250000;   /* the defaults */
        d = odesc(fam[f]);
        ostart(&d);
        odrain();
        /* a width longer than the write: from the start */
        CHECK(ohold_pulse(1000000, &t0, &t1, &off));
        CHECK(off >= t0 + 1000000 && off < t0 + 1000000 + 20000);
        /* shorter: the hold after the return */
        CHECK(ohold_pulse(100000, &t0, &t1, &off));
        CHECK(off >= t1 + hold && off < t1 + hold + 20000);
        ydev_close(&g_out);
    }
    /* practically no hold */
    d = odesc(YBOX_TRIGGERBOX);
    d.min_hold_ns = 1;
    ostart(&d);
    odrain();
    CHECK(ohold_pulse(100000, &t0, &t1, &off));
    CHECK(off >= t1 + 1 && off < t1 + 20000);
    ydev_close(&g_out);
    /* a hold on the parallel port, when asked for */
    d = odesc(YBOX_PARALLEL);
    d.min_hold_ns = 300000;
    ostart(&d);
    odrain();
    CHECK(ohold_pulse(100000, &t0, &t1, &off));
    CHECK(off >= t1 + 300000 && off < t1 + 300000 + 20000);
    ydev_close(&g_out);
    d.min_hold_ns = -1;
    CHECK(!ydev_open(&g_out, &d) && strstr(ydev_error(&g_out), "min_hold_ns") != NULL);
    printf("  host-timed pulse end: from the leading write's start, the hold after its return: ok\n");
}

/* A line-protocol board's O reports: mapped through the fit. */
static void test_out_report(void) {
    int64_t t_start = g_now;
    int i, n = 0;
    ydev_stats st;
    ring_reset();
    g_nev = 0;
    board_init(YBOX_LINE, 15.0, 125000.0, 50000.0);
    {
        ydev_desc d = desc_for(YBOX_LINE);
        CHECK(ydev_open(&g_dev, &d));
    }
    run_until(t_start + 10000000000LL);
    g_b.nout = 0;
    for (i = 0; i < 20; i++) {
        CHECK_I(ydev_out_set(&g_dev, (uint32_t)(i & 1)), YDEV_OK);
        run_until(g_now + 100000000);
    }
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.reports, 20);
    odrain();
    for (i = 0; i < g_nout && n < 20; i++) {
        const yrt_event* r = &g_outrec[i];
        double err;
        if (!(r->u.u16[18] & YDEV_OUT_REPORTED)) continue;
        err = (double)(r->u.i64[0] - g_b.out_at[n]);
        CHECK(r->u.u32[8] == (uint32_t)(n & 1) && fabs(err) < 100e3);
        n++;
    }
    CHECK_I(n, 20);
    ydev_close(&g_dev);
    printf("  line O reports: 20 of 20, mapped within 100 us of the board's change: ok\n");
}

/* Roles: indexes by name, kept across a restart, one instance per role. */
/* v0.5.1: times near INT64_MAX. INT64_MAX is the bindings' "forever" (a
 * wait) and "never" (a desc time); now + it overflowed into the past, so
 * the wait timed out at once, a retry or a probe came every poll, and a
 * pulse's 0 came at once. */
static void test_forever(void) {
    static const int64_t forever[2] = { INT64_MAX, INT64_MAX - YRT_MS(1) };
    ydev_stats st;
    ydev_out_info oi;
    ydev_desc d;
    int i;
    /* the wait, on the real clock: the board comes 60 ms after the open,
     * so the first look sees OPENING */
    g_real = true;
    for (i = 0; i < 2; i++) {
        int64_t t0 = yrt_now_ns();
        ring_reset();
        board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
        g_b.t0 = t0 - 1000000000;
        g_b.gone_from = 0;
        g_b.gone_until = t0 + YRT_MS(60);
        d = desc_for(YBOX_LINE);
        d.manual = false;
        d.now = NULL;
        d.no_elevate = true;
        d.retry_ns = YRT_MS(10);
        CHECK(ydev_open(&g_dev, &d));
        CHECK_I(ydev_state(&g_dev), YDEV_OPENING);
        CHECK_I(ydev_wait_running(&g_dev, forever[i]), YDEV_RUNNING);
        CHECK(yrt_now_ns() - t0 >= YRT_MS(60));
        ydev_close(&g_dev);
    }
    g_real = false;
    /* retry_ns INT64_MAX: an open that failed is not tried again */
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    g_b.gone_from = 0;
    g_b.gone_until = g_now + YRT_MS(100);
    d = desc_for(YBOX_LINE);
    d.retry_ns = INT64_MAX;
    CHECK(ydev_open(&g_dev, &d));
    run_until(g_now + YRT_S(2));
    CHECK_I(ydev_state(&g_dev), YDEV_OPENING);
    CHECK_I(g_b.opens, 0);
    ydev_close(&g_dev);
    /* nor after a loss: the board is there again at once */
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    d = desc_for(YBOX_LINE);
    d.retry_ns = INT64_MAX;
    CHECK(ydev_open(&g_dev, &d));
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(3)), YDEV_RUNNING);
    g_b.fail_next_read = true;
    run_until(g_now + YRT_S(2));
    CHECK_I(ydev_state(&g_dev), YDEV_LOST);
    CHECK_I(g_b.opens, 1);
    ydev_close(&g_dev);
    /* probe_ns INT64_MAX: the first query, then none */
    ring_reset();
    board_init(YBOX_LINE, 0.0, 125000.0, 50000.0);
    d = desc_for(YBOX_LINE);
    d.probe_ns = INT64_MAX;
    CHECK(ydev_open(&g_dev, &d));
    CHECK_I(ydev_wait_running(&g_dev, YRT_S(3)), YDEV_RUNNING);
    run_until(g_now + YRT_S(2));
    ydev_get_stats(&g_dev, &st);
    CHECK_I(st.state, YDEV_RUNNING);
    CHECK_I(st.probes, 1);
    ydev_close(&g_dev);
    /* a host-timed pulse INT64_MAX wide: no 0 until the next output
     * (yser_pulse_off_at_ns(), ysp/serial.h v0.6.2) */
    for (i = 0; i < 2; i++) {
        int64_t t = YRT_S(1000);
        CHECK(yser_pulse_off_at_ns(t, t + YRT_MS(1), forever[i], YRT_MS(1)) == INT64_MAX);
        CHECK(yser_pulse_off_at_ns(t, t + YRT_MS(1), YRT_MS(2), forever[i]) == INT64_MAX);
    }
    CHECK(yser_pulse_off_at_ns(YRT_S(1000), YRT_S(1000) + 400000, YRT_MS(2), 500000) == YRT_S(1000) + YRT_MS(2));
    CHECK(yser_pulse_off_at_ns(YRT_S(1000), YRT_S(1000) + YRT_MS(2), YRT_MS(2), 500000) == YRT_S(1000) + 2500000);
    for (i = 0; i < 2; i++) {
        d = odesc(YBOX_TRIGGERBOX);
        ostart(&d);
        CHECK_I(ydev_out_pulse(&g_out, 7, forever[i]), YDEV_OK);
        orun_until(g_now + YRT_MS(50));
        CHECK_I(g_o.nw, 2);                     /* the open's 0, then 7 */
        CHECK(g_o.nbytes == 2 && g_o.bytes[1] == 7);
        CHECK_I(ydev_out_set(&g_out, 0), YDEV_OK);
        ydev_close(&g_out);
    }
    /* device-timed: XID's width stops at its 4294967 ms; the line
     * protocol refuses a width over 2^32 us and keeps it unrounded */
    d = odesc(YBOX_XID);
    ostart(&d);
    CHECK_I(ydev_out_pulse(&g_out, 1, INT64_MAX), YDEV_OK);
    ydev_out_last(&g_out, &oi);
    CHECK(oi.width_ns == (int64_t)4294967 * 1000000 && oi.result == YDEV_OK);
    ydev_close(&g_out);
    d = odesc(YBOX_LINE);
    ostart(&d);
    CHECK_I(ydev_out_pulse(&g_out, 1, INT64_MAX), YDEV_ERR_ARG);
    ydev_out_last(&g_out, &oi);
    CHECK(oi.width_ns == INT64_MAX && oi.result == YDEV_ERR_ARG);
    ydev_close(&g_out);
    printf("  times near INT64_MAX (forever, never): ok\n");
}

static void test_roles(void) {
    static ydev_device a, b;
    ydev_roles roles;
    ydev_desc d = odesc(YBOX_TRIGGERBOX), e;
    memset(&roles, 0, sizeof roles);
    memset(&g_o, 0, sizeof g_o);
    ring_reset();
    d.device = 0;
    d.roles = &roles;
    d.role = "trig";
    CHECK(ydev_open(&a, &d));
    e = d;
    e.role = "aux";
    CHECK(ydev_open(&b, &e));
    CHECK(a.d.device == 1 && b.d.device == 2);
    CHECK(ydev_role_index(&roles, "aux") == 2 && ydev_role_index(&roles, "eye") == 0);
    CHECK(ydev_role_device(&roles, 1) == &a && ydev_role_device(&roles, 2) == &b && ydev_role_device(&roles, 3) == NULL);
    CHECK(strcmp(ydev_role_name(&roles, 2), "aux") == 0 && ydev_role_name(&roles, 0) == NULL);
    (void)ydev_poll(&a, YRT_MS(1));
    (void)ydev_poll(&b, YRT_MS(1));
    CHECK_I(ydev_out_set(&b, 9), YDEV_OK);
    odrain();
    CHECK(g_nout >= 1 && g_outrec[g_nout - 1].aux == 2);
    /* a second running instance cannot take a role */
    {
        static ydev_device c;
        CHECK(!ydev_open(&c, &e) && strstr(ydev_error(&c), "bound"));
    }
    ydev_close(&a);
    CHECK(ydev_role_device(&roles, 1) == NULL);
    CHECK(ydev_open(&a, &d) && a.d.device == 1);        /* the same index again */
    e.device = 4;
    {
        static ydev_device c;
        CHECK(!ydev_open(&c, &e) && strstr(ydev_error(&c), "leave it 0"));
    }
    ydev_close(&a);
    ydev_close(&b);
    CHECK_I(roles.n, 2);
    printf("  roles: indexes 1 and 2, kept across a restart, one instance each: ok\n");
}

/* --- response rules (v0.5) ------------------------------------------------------ */

static yin_event press_at(int64_t t, int kind, uint32_t device, uint32_t control) {
    yin_event e;
    memset(&e, 0, sizeof e);
    e.t = t;
    e.kind = (uint8_t)kind;
    e.type = YIN_PRESS;
    e.device = device;
    e.control = control;
    return e;
}

/* The OUT records with the RULE flag since the last drain. */
static int rule_records(void) {
    int i, n = 0;
    for (i = 0; i < g_nout; i++)
        if (g_outrec[i].u.u16[18] & YDEV_OUT_RULE) n++;
    return n;
}

static ydev_rule g_hook_rule;
static void rearm_hook(void) { ydev_rule_arm(&g_hook_rule, 0, YDEV_RULE_NEVER); }

static void test_rule(void) {
    static ydev_rule r, r2;
    static ydev_device zero;
    ydev_rule_desc rd;
    ydev_rule_info ri;
    ydev_rule_choice ch[3];
    ydev_desc d = odesc(YBOX_TRIGGERBOX);
    yin_event e;
    int64_t T;
    d.pulse_ns = YRT_MS(2);
    ostart(&d);
    odrain();

    memset(ch, 0, sizeof ch);
    ch[0].kind = YIN_KIND_BOX; ch[0].control = 1; ch[0].code = 11;
    ch[1].kind = YIN_KIND_BOX; ch[1].device = 7; ch[1].control = 2; ch[1].code = 12;
    ch[2].kind = YIN_KIND_KEYBOARD; ch[2].code = 13;              /* any key */
    memset(&rd, 0, sizeof rd);
    rd.out = &g_out;
    rd.choices = ch;
    rd.n_choices = 3;

    /* refusals, each with a message; close is safe after any of them */
    CHECK(!ydev_rule_open(&r, NULL) && strstr(ydev_rule_error(&r), "NULL desc"));
    { ydev_rule_desc x = rd; x.out = NULL; CHECK(!ydev_rule_open(&r, &x) && strstr(ydev_rule_error(&r), "out is required")); }
    { ydev_rule_desc x = rd; x.out = &zero; CHECK(!ydev_rule_open(&r, &x) && strstr(ydev_rule_error(&r), "no outputs")); }
    { ydev_rule_desc x = rd; x.n_choices = 0; CHECK(!ydev_rule_open(&r, &x) && strstr(ydev_rule_error(&r), "choices")); }
    { ydev_rule_desc x = rd; x.n_choices = YDEV_RULE_CHOICES + 1; CHECK(!ydev_rule_open(&r, &x)); }
    { ydev_rule_desc x = rd; x.width_ns = -1; CHECK(!ydev_rule_open(&r, &x) && strstr(ydev_rule_error(&r), "width")); }
    {
        ydev_rule_choice big = ch[0];
        ydev_rule_desc x = rd;
        big.code = 256;                                            /* a TriggerBox code is a byte */
        x.choices = &big; x.n_choices = 1;
        CHECK(!ydev_rule_open(&r, &x) && strstr(ydev_rule_error(&r), "ybox_code_max"));
        big.code = 3; big.kind = 16;
        CHECK(!ydev_rule_open(&r, &x) && strstr(ydev_rule_error(&r), "yin_kind"));
    }
    ydev_rule_close(&r);
    ydev_rule_close(&r);
    e = press_at(g_now, YIN_KIND_BOX, 3, 1);
    CHECK_I(ydev_rule_input(&r, &e), 0);                           /* a closed rule fires nothing */

    CHECK(ydev_rule_open(&r, &rd));
    ch[0].code = 99;                                               /* copied at open */
    T = g_now + YRT_S(1);
    e = press_at(T, YIN_KIND_BOX, 3, 1);
    CHECK_I(ydev_rule_input(&r, &e), 0);                           /* not armed */
    ydev_rule_get(&r, &ri);
    CHECK(!ri.armed && ri.fired == 0 && ri.choice == -1);

    /* the window is [from, until) on the press's t; one fire per arm */
    ydev_rule_arm(&r, T, T + YRT_MS(500));
    e.t = T - 1;          CHECK_I(ydev_rule_input(&r, &e), 0);
    e.t = T + YRT_MS(500); CHECK_I(ydev_rule_input(&r, &e), 0);
    e.t = T;              CHECK_I(ydev_rule_input(&r, &e), 1);
    e.t = T + 5;          CHECK_I(ydev_rule_input(&r, &e), 0);    /* the arm's fire is spent */
    ydev_rule_get(&r, &ri);
    CHECK(ri.armed && ri.fired == 1 && ri.over == 1 && ri.result == YDEV_OK && ri.t_event == T);
    CHECK(ri.code == 11 && ri.control == 1 && ri.device == 3 && ri.choice == 0 && ri.t_after >= ri.t_before);
    odrain();
    CHECK_I(rule_records(), 1);
    CHECK_I(g_nout, 1);
    if (g_nout == 1) {
        const yrt_event* q = &g_outrec[0];
        CHECK(q->u.u32[8] == 11 && q->u.i64[3] == T && q->u.i64[2] == YRT_MS(2) && q->aux == 5);
        CHECK_I(q->u.u16[18], YDEV_OUT_RULE | YDEV_OUT_PULSE);
        CHECK(q->u.i64[0] == ri.t_before && q->u.u16[19] == (uint16_t)ri.seq);
    }
    CHECK(g_o.nbytes == 2 && g_o.bytes[1] == 11);                  /* the open's 0, then 11 */
    orun_until(g_now + YRT_MS(3));                                 /* its trailing 0 */
    odrain();
    CHECK(g_nout == 1 && (g_outrec[0].u.u16[18] & YDEV_OUT_TRAILING) && !(g_outrec[0].u.u16[18] & YDEV_OUT_RULE));

    /* a new arm: device, kind, type and repeats */
    ydev_rule_arm(&r, T, YDEV_RULE_NEVER);
    e = press_at(T + 1, YIN_KIND_BOX, 3, 2);  CHECK_I(ydev_rule_input(&r, &e), 0);   /* choice 1 is device 7 */
    e = press_at(T + 1, YIN_KIND_MOUSE, 3, 1); CHECK_I(ydev_rule_input(&r, &e), 0);
    e = press_at(T + 1, YIN_KIND_BOX, 3, 1); e.type = YIN_RELEASE; CHECK_I(ydev_rule_input(&r, &e), 0);
    e.type = YIN_SAMPLE;                      CHECK_I(ydev_rule_input(&r, &e), 0);
    e.type = YIN_PRESS; e.flags = YIN_REPEAT; CHECK_I(ydev_rule_input(&r, &e), 0);
    CHECK_I(ydev_rule_input(&r, NULL), 0);
    CHECK_I(ydev_rule_input(NULL, &e), 0);
    e = press_at(T + YRT_S(100), YIN_KIND_BOX, 7, 2); CHECK_I(ydev_rule_input(&r, &e), 1);   /* no end */
    ydev_rule_get(&r, &ri);
    CHECK(ri.fired == 1 && ri.over == 0 && ri.code == 12 && ri.choice == 1);

    /* any key; a closed window opened by window(), whose count stays */
    ydev_rule_arm(&r, YDEV_RULE_NEVER, YDEV_RULE_NEVER);
    e = press_at(T, YIN_KIND_KEYBOARD, 0, 77);
    CHECK_I(ydev_rule_input(&r, &e), 0);
    ydev_rule_window(&r, T - 10, T + 10);
    CHECK_I(ydev_rule_input(&r, &e), 1);
    ydev_rule_window(&r, T - 20, T + 20);
    CHECK_I(ydev_rule_input(&r, &e), 0);
    ydev_rule_get(&r, &ri);
    CHECK(ri.fired == 1 && ri.over == 1 && ri.code == 13 && ri.control == 77);

    /* disarm: nothing fires, the info stays; window() does not arm */
    ydev_rule_disarm(&r);
    ydev_rule_window(&r, T - 10, T + 10);
    CHECK_I(ydev_rule_input(&r, &e), 0);
    ydev_rule_get(&r, &ri);
    CHECK(!ri.armed && ri.fired == 1 && ri.code == 13);

    /* max_fires 2, no limit, a width of its own, and a set */
    {
        ydev_rule_desc x = rd;
        int k, fires = 0;
        x.max_fires = 2;
        x.width_ns = YRT_MS(3);
        CHECK(ydev_rule_open(&r2, &x));
        ydev_rule_arm(&r2, 0, YDEV_RULE_NEVER);
        for (k = 0; k < 3; k++) { e = press_at(T + k, YIN_KIND_BOX, 1, 1); fires += ydev_rule_input(&r2, &e) == 1; }
        ydev_rule_get(&r2, &ri);
        CHECK(fires == 2 && ri.fired == 2 && ri.over == 1 && ri.t_event == T + 1);
        odrain();
        CHECK(g_nout >= 1 && g_outrec[g_nout - 1].u.i64[2] == YRT_MS(3));
        ydev_rule_close(&r2);
        x.max_fires = -1;
        CHECK(ydev_rule_open(&r2, &x));
        ydev_rule_arm(&r2, 0, YDEV_RULE_NEVER);
        for (k = fires = 0; k < 5; k++) { e = press_at(T + k, YIN_KIND_BOX, 1, 1); fires += ydev_rule_input(&r2, &e) == 1; }
        CHECK_I(fires, 5);
        ydev_rule_close(&r2);
    }
    /* an arm while a fire's write runs: the new arm's info is not the old fire's */
    {
        ydev_rule_desc x = rd;
        x.n_choices = 1;
        CHECK(ydev_rule_open(&g_hook_rule, &x));
        ydev_rule_arm(&g_hook_rule, 0, YDEV_RULE_NEVER);
        g_write_hook = rearm_hook;
        e = press_at(T, YIN_KIND_BOX, 1, 1);
        CHECK_I(ydev_rule_input(&g_hook_rule, &e), 1);
        g_write_hook = NULL;
        ydev_rule_get(&g_hook_rule, &ri);
        CHECK(ri.armed && ri.fired == 0 && ri.choice == -1 && ri.t_event == 0);
        CHECK_I(ydev_rule_input(&g_hook_rule, &e), 1);                /* the new arm's own fire */
        ydev_rule_close(&g_hook_rule);
    }
    orun_until(g_now + YRT_MS(5));
    ydev_close(&g_out);
    d.pulse_ns = 0;                                                /* the output holds: a set */
    ostart(&d);
    odrain();
    {
        ydev_rule_desc x = rd;
        x.n_choices = 1;
        CHECK(ydev_rule_open(&r2, &x));
        ydev_rule_arm(&r2, 0, YDEV_RULE_NEVER);
        e = press_at(T, YIN_KIND_BOX, 1, 1);
        CHECK_I(ydev_rule_input(&r2, &e), 1);
        odrain();
        CHECK(g_nout == 1 && g_outrec[0].u.u16[18] == YDEV_OUT_RULE && g_outrec[0].u.i64[2] == 0);
        /* the output closed under it: a failed write, in the info */
        ydev_close(&g_out);
        ydev_rule_arm(&r2, 0, YDEV_RULE_NEVER);
        CHECK_I(ydev_rule_input(&r2, &e), YDEV_ERR_STATE);
        ydev_rule_get(&r2, &ri);
        CHECK(ri.fired == 1 && ri.result == YDEV_ERR_STATE);
        ydev_rule_close(&r2);
    }
    ydev_rule_close(&r);
    printf("  rule: window, one fire per arm, choices by kind, device and control, repeats and releases ignored: ok\n");
}

/* desc.rule on the reader: a line board's press fires before the sink sees
 * it, and the record has the press's mapped t. */
static void test_rule_reader(void) {
    static ydev_rule r;
    static ydev_device in;
    ydev_rule_desc rd;
    ydev_rule_choice ch;
    ydev_rule_info ri;
    ydev_desc d = odesc(YBOX_TRIGGERBOX), id;
    int64_t t_edge;
    int k, presses = 0;
    d.pulse_ns = YRT_MS(2);
    ostart(&d);
    odrain();
    memset(&ch, 0, sizeof ch);
    ch.kind = YIN_KIND_BOX;
    ch.control = 1;
    ch.code = 21;
    memset(&rd, 0, sizeof rd);
    rd.out = &g_out;
    rd.choices = &ch;
    rd.n_choices = 1;
    rd.max_fires = -1;
    CHECK(ydev_rule_open(&r, &rd));
    ydev_rule_arm(&r, 0, YDEV_RULE_NEVER);

    g_nev = 0;
    board_init(YBOX_LINE, 20.0, 125000.0, 50000.0);
    t_edge = g_now + YRT_S(3);
    schedule_edges(t_edge, t_edge + YRT_S(2), YRT_MS(100), 0);    /* 10 presses, 10 releases */
    id = desc_for(YBOX_LINE);
    id.kind = YIN_KIND_BOX;
    id.rule = &r;
    CHECK(ydev_open(&in, &id));
    while (g_now < t_edge + YRT_S(3)) {
        int64_t before = g_now;
        (void)ydev_poll(&in, YRT_MS(20));
        (void)ydev_poll(&g_out, 0);
        if (g_now == before) g_now += 20000000;
    }
    ydev_close(&in);
    odrain();
    for (k = 0; k < g_nev; k++) if (g_ev[k].type == YIN_PRESS) presses++;
    ydev_rule_get(&r, &ri);
    CHECK_I(presses, 10);
    CHECK_I(ri.fired, 10);
    CHECK_I(rule_records(), 10);
    {
        /* each RULE record carries its press's t, as the sink got it */
        int j = 0;
        for (k = 0; k < g_nout && j < g_nev; k++) {
            if (!(g_outrec[k].u.u16[18] & YDEV_OUT_RULE)) continue;
            while (j < g_nev && g_ev[j].type != YIN_PRESS) j++;
            if (j < g_nev) { CHECK(g_outrec[k].u.i64[3] == g_ev[j].t && g_outrec[k].u.u32[8] == 21); j++; }
        }
    }
    ydev_rule_close(&r);
    ydev_close(&g_out);
    printf("  rule on the reader: 10 presses, 10 writes, each with its press's t: ok\n");
}

/* The glue of ysp/response.h: the window follows the collector's onset,
 * and closes when the collector ended on a response, not at its deadline. */
static void test_rule_glue(void) {
    static ydev_rule r;
    static yrsp_collector c;
    ydev_rule_desc rd;
    ydev_rule_choice rc[4];
    yrsp_desc cd;
    yrsp_choice cc[2];
    yrsp_onset on;
    yin_event e;
    static const uint32_t codes[2] = { 21, 22 };
    ydev_desc d = odesc(YBOX_TRIGGERBOX);
    int64_t T = g_now + YRT_S(10), O = T + YRT_S(1);
    d.pulse_ns = YRT_MS(2);
    ostart(&d);
    memset(cc, 0, sizeof cc);
    cc[0].key = "f";
    cc[1].kind = YRSP_KIND_BOX; cc[1].control = 2;
    memset(&cd, 0, sizeof cd);
    cd.choices = cc;
    cd.n_choices = 2;
    cd.min_rt_ns = YRT_MS(100);
    cd.duration_ns = YRT_MS(1500);
    CHECK(yrsp_open(&c, &cd));
    CHECK_I(yrsp_rule_choices(&c, codes, rc, 1), -1);                        /* no room */
    CHECK_I(yrsp_rule_choices(&c, codes, rc, 4), 2);
    CHECK(rc[0].kind == YIN_KIND_KEYBOARD && rc[0].control == (uint32_t)yrsp_scancode("f") && rc[0].code == 21);
    CHECK(rc[1].kind == YIN_KIND_BOX && rc[1].control == 2 && rc[1].device == 0 && rc[1].code == 22);
    memset(&rd, 0, sizeof rd);
    rd.out = &g_out;
    rd.choices = rc;
    rd.n_choices = 2;
    rd.max_fires = -1;          /* so only the window can stop a fire */
    CHECK(ydev_rule_open(&r, &rd));

    /* armed with no onset: closed */
    yrsp_arm(&c, T);
    yrsp_rule_arm(&r, &c);
    e = press_at(O + YRT_MS(200), YIN_KIND_BOX, 1, 2);
    CHECK_I(ydev_rule_input(&r, &e), 0);
    /* the plan: [onset + min_rt, onset + duration) */
    memset(&on, 0, sizeof on);
    on.t_ns = O;
    on.frame = -1;
    on.src = YRSP_ONSET_PLAN;
    CHECK(yrsp_set_onset(&c, &on) >= 0);
    yrsp_rule_window(&r, &c);
    e.t = O + YRT_MS(100) - 1;  CHECK_I(ydev_rule_input(&r, &e), 0);   /* an anticipation */
    e.t = O + YRT_MS(1500);     CHECK_I(ydev_rule_input(&r, &e), 0);   /* late */
    e.t = O + YRT_MS(100);      CHECK_I(ydev_rule_input(&r, &e), 1);
    /* the final onset a frame later moves the window */
    on.t_ns = O + YRT_MS(17);
    on.final = 1;
    on.src = YRSP_ONSET_FLIP;
    CHECK(yrsp_set_onset(&c, &on) >= 0);
    yrsp_rule_window(&r, &c);
    e.t = O + YRT_MS(110);      CHECK_I(ydev_rule_input(&r, &e), 0);
    e.t = O + YRT_MS(117);      CHECK_I(ydev_rule_input(&r, &e), 1);
    /* the collector ends on that press: the window closes */
    CHECK_I(yrsp_feed(&c, &e), YRSP_ENDED);
    yrsp_rule_window(&r, &c);
    e.t = O + YRT_MS(200);      CHECK_I(ydev_rule_input(&r, &e), 0);
    /* ended at the deadline: a press stamped before it still fires */
    yrsp_arm(&c, T);
    CHECK(yrsp_set_onset(&c, &on) >= 0);
    yrsp_rule_arm(&r, &c);
    CHECK_I(yrsp_update(&c, O + YRT_S(2)), YRSP_ENDED);
    yrsp_rule_window(&r, &c);
    e.t = O + YRT_MS(17) + YRT_MS(1500) - 1;  CHECK_I(ydev_rule_input(&r, &e), 1);
    /* after finish(): closed */
    {
        yrsp_result res;
        (void)yrsp_finish(&c, &res);
    }
    yrsp_rule_window(&r, &c);
    CHECK_I(ydev_rule_input(&r, &e), 0);
    /* response.h 0.9.0: an onset near INT64_MAX: the window's end saturates
     * (no end), it does not wrap to a time before its start */
    {
        yrsp_onset big = on;
        yrsp_result res;
        yrsp_arm(&c, INT64_MAX - YRT_S(2));
        big.t_ns = INT64_MAX - YRT_S(1);
        CHECK(yrsp_set_onset(&c, &big) >= 0);
        yrsp_rule_arm(&r, &c);
        e.t = INT64_MAX - YRT_MS(500);
        CHECK_I(ydev_rule_input(&r, &e), 1);
        (void)yrsp_finish(&c, &res);
    }
    /* CODES SENT: the rule's fires against the final responses */
    {
        ydev_rule_fire fl[YDEV_RULE_FIRES];
        yrsp_result res;
        yrsp_onset plan = on;
        plan.t_ns = O;
        plan.final = 0;
        plan.src = YRSP_ONSET_PLAN;
        e.type = YIN_RELEASE;                               /* the earlier press ends */
        e.t = O + YRT_S(3);
        (void)yrsp_feed(&c, &e);
        /* agree: the code at 200 ms on the plan; the final onset a frame
         * later keeps it a response */
        yrsp_arm(&c, T);
        yrsp_rule_arm(&r, &c);
        CHECK(yrsp_set_onset(&c, &plan) >= 0);
        yrsp_rule_window(&r, &c);
        e = press_at(O + YRT_MS(200), YIN_KIND_BOX, 1, 2);
        CHECK_I(ydev_rule_input(&r, &e), 1);
        CHECK_I(ydev_rule_fires(&r, fl, YDEV_RULE_FIRES), 1);
        CHECK(fl[0].t == e.t && fl[0].choice == 1 && fl[0].code == 22 && fl[0].result == YDEV_OK);
        CHECK_I(yrsp_feed(&c, &e), YRSP_ENDED);
        CHECK(yrsp_set_onset(&c, &on) >= 0);              /* final: O + 17 ms */
        CHECK_I(yrsp_rule_sent(&r, &c), 0);
        (void)yrsp_finish(&c, &res);
        CHECK(!(res.flags & YRSP_R_SENT_MISMATCH) && res.n_sent == 1 && res.response == 1);
        e.type = YIN_RELEASE; e.t += YRT_MS(50); (void)yrsp_feed(&c, &e); e.type = YIN_PRESS;
        /* the same press at 110 ms on the plan: the final onset makes it
         * an anticipation (93 ms), and the code is already out */
        yrsp_arm(&c, T);
        yrsp_rule_arm(&r, &c);
        CHECK_I(ydev_rule_fires(&r, fl, YDEV_RULE_FIRES), 0);   /* an arm clears them */
        CHECK(yrsp_set_onset(&c, &plan) >= 0);
        yrsp_rule_window(&r, &c);
        e.t = O + YRT_MS(110);
        CHECK_I(ydev_rule_input(&r, &e), 1);
        (void)yrsp_feed(&c, &e);
        CHECK(yrsp_set_onset(&c, &on) >= 0);
        CHECK_I(yrsp_rule_sent(&r, &c), 0);
        (void)yrsp_update(&c, O + YRT_S(2));
        (void)yrsp_finish(&c, &res);
        CHECK((res.flags & YRSP_R_SENT_MISMATCH) && res.n_anticipations == 1 && res.n_sent == 1);
        e.type = YIN_RELEASE; e.t += YRT_MS(50); (void)yrsp_feed(&c, &e); e.type = YIN_PRESS;
        /* a fire whose write failed is no code sent */
        yrsp_arm(&c, T);
        yrsp_rule_arm(&r, &c);
        CHECK(yrsp_set_onset(&c, &on) >= 0);
        yrsp_rule_window(&r, &c);
        g_o.fail = true;
        e.t = O + YRT_MS(300);
        CHECK_I(ydev_rule_input(&r, &e), YDEV_ERR_IO);
        g_o.fail = false;
        (void)yrsp_feed(&c, &e);
        CHECK_I(yrsp_rule_sent(&r, &c), 0);
        (void)yrsp_finish(&c, &res);
        CHECK((res.flags & YRSP_R_SENT_MISMATCH) && res.n_sent == 0 && res.response == 1);
    }
    /* choices the rule cannot read */
    {
        static yrsp_collector c2;
        yrsp_desc x = cd;
        yrsp_choice k = cc[1];
        k.cross = YRSP_CROSS_RISING;
        k.level = 0.5f;
        x.choices = &k;
        x.n_choices = 1;
        CHECK(yrsp_open(&c2, &x));
        CHECK_I(yrsp_rule_choices(&c2, codes, rc, 4), -1);
        memset(&x, 0, sizeof x);                                             /* ALL mode */
        CHECK(yrsp_open(&c2, &x));
        CHECK_I(yrsp_rule_choices(&c2, codes, rc, 4), -1);
    }
    ydev_rule_close(&r);
    yrsp_close(&c);
    ydev_close(&g_out);
    printf("  rule glue: the window from the collector's plan and final onset, closed on a response: ok\n");
}

/* Races, on the real clock: producer threads press while the frame thread
 * arms, moves the window and pulses the same output itself. Each arm fires
 * at most max_fires; every fire is one RULE record; records are in write
 * order. ThreadSanitizer runs this on WSL2. */
#define RACE_THREADS 4
static ydev_rule g_race_rule;
static volatile int g_race_stop;
static int g_race_fires[RACE_THREADS];
#if defined(_WIN32)
static DWORD WINAPI race_main(LPVOID arg)
#else
static void* race_main(void* arg)
#endif
{
    int id = (int)(intptr_t)arg;
    for (;;) {
        yin_event e = press_at(yrt_now_ns(), YIN_KIND_BOX, (uint32_t)id + 1, 1);
#if defined(_WIN32)
        if (InterlockedCompareExchange((volatile LONG*)&g_race_stop, 0, 0)) break;
#else
        if (__atomic_load_n(&g_race_stop, __ATOMIC_ACQUIRE)) break;
#endif
        if (ydev_rule_input(&g_race_rule, &e) == 1) g_race_fires[id]++;
        (void)yrt_sleep_ns(50000);
    }
    return 0;
}

static void test_rule_race(void) {
    ydev_desc d = odesc(YBOX_TRIGGERBOX);
    ydev_rule_desc rd;
    ydev_rule_choice ch;
    ydev_rule_info ri;
    int arms = 0, k, total = 0, over_max = 0, nrule = 0, seq_bad = 0, own = 0;
    int64_t end;
#if defined(_WIN32)
    HANDLE th[RACE_THREADS];
#else
    pthread_t th[RACE_THREADS];
#endif
    g_real = true;
    d.manual = false;
    d.now = NULL;
    d.no_elevate = true;
    d.pulse_ns = YRT_MS(1);
    memset(&g_o, 0, sizeof g_o);
    ring_reset();
    CHECK(ydev_open(&g_out, &d));
    CHECK_I(ydev_wait_running(&g_out, YRT_S(2)), YDEV_RUNNING);
    odrain();
    memset(&ch, 0, sizeof ch);
    ch.kind = YIN_KIND_BOX;
    ch.code = 31;
    memset(&rd, 0, sizeof rd);
    rd.out = &g_out;
    rd.choices = &ch;
    rd.n_choices = 1;
    rd.max_fires = 2;
    CHECK(ydev_rule_open(&g_race_rule, &rd));
    g_race_stop = 0;
    memset(g_race_fires, 0, sizeof g_race_fires);
    for (k = 0; k < RACE_THREADS; k++) {
#if defined(_WIN32)
        th[k] = CreateThread(NULL, 0, race_main, (LPVOID)(intptr_t)k, 0, NULL);
#else
        pthread_create(&th[k], NULL, race_main, (void*)(intptr_t)k);
#endif
    }
    end = yrt_now_ns() + YRT_MS(600);
    while (yrt_now_ns() < end) {
        int64_t now = yrt_now_ns();
        ydev_rule_arm(&g_race_rule, now, YDEV_RULE_NEVER);
        arms++;
        (void)yrt_sleep_ns(500000);
        ydev_rule_window(&g_race_rule, now - YRT_MS(1), YDEV_RULE_NEVER);
        ydev_rule_get(&g_race_rule, &ri);
        if (ri.fired > 2) over_max++;
        if (arms % 4 == 0 && ydev_out_pulse(&g_out, 77, YRT_MS(1)) == YDEV_OK) own++;   /* the frame loop's own */
        (void)yrt_sleep_ns(500000);
    }
#if defined(_WIN32)
    InterlockedExchange((volatile LONG*)&g_race_stop, 1);
    for (k = 0; k < RACE_THREADS; k++) { WaitForSingleObject(th[k], INFINITE); CloseHandle(th[k]); }
#else
    __atomic_store_n(&g_race_stop, 1, __ATOMIC_RELEASE);
    for (k = 0; k < RACE_THREADS; k++) pthread_join(th[k], NULL);
#endif
    ydev_close(&g_out);
    ydev_rule_close(&g_race_rule);
    for (k = 0; k < RACE_THREADS; k++) total += g_race_fires[k];
    odrain();
    {
        uint16_t last = 0;
        int first = 1;
        for (k = 0; k < g_nout; k++) {
            const yrt_event* q = &g_outrec[k];
            if (q->u.u16[18] & YDEV_OUT_RULE) {
                nrule++;
                if (q->u.u32[8] != 31 || (q->u.u16[18] & YDEV_OUT_FAILED)) seq_bad++;
            }
            if (q->u.u16[18] & YDEV_OUT_TRAILING) continue;   /* shares its pulse's number */
            if (!first && q->u.u16[19] != (uint16_t)(last + 1)) seq_bad++;
            last = q->u.u16[19];
            first = 0;
        }
    }
    printf("  rule race: %d arms, %d fires from %d threads, %d own pulses, %d RULE records\n", arms, total,
           RACE_THREADS, own, nrule);
    CHECK(arms > 50);
    CHECK(total > 0 && total <= 2 * arms);
    CHECK_I(over_max, 0);
    CHECK_I(nrule, total);
    CHECK_I(seq_bad, 0);
    g_real = false;
}

/* v0.4: the parameter tables. kind_name() has no default, so -Wswitch
 * (CI's -Wall -Werror) stops the build when yin_kind gains a value, and the
 * value check then fails until the kind row lists it. */
static const char* kind_name(int v) {
    switch ((yin_kind)v) {
    case YIN_KIND_KEYBOARD: return "keyboard";
    case YIN_KIND_MOUSE: return "mouse";
    case YIN_KIND_TOUCH: return "touch";
    case YIN_KIND_PEN: return "pen";
    case YIN_KIND_GAMEPAD: return "gamepad";
    case YIN_KIND_BOX: return "box";
    case YIN_KIND_EYE: return "eye";
    case YIN_KIND_SYNC: return "sync";
    case YIN_KIND_USER: return "user";
    }
    return NULL;
}

/* An enum row's "name=value" list: values rising, each the C enum's name,
 * inside min..max, and every value of the enum but skip listed. */
static bool values_ok(const ydev_param* p, const char* (*name_of)(int), int skip) {
    const char* s = p->values;
    int prev = -1, seen[64], v;
    memset(seen, 0, sizeof seen);
    if (!s) return false;
    while (*s) {
        const char* eq = strchr(s, '=');
        const char* end = strchr(s, ',');
        char name[48];
        if (!end) end = s + strlen(s);
        if (!eq || eq > end || (size_t)(eq - s) >= sizeof name) return false;
        memcpy(name, s, (size_t)(eq - s));
        name[eq - s] = '\0';
        v = atoi(eq + 1);
        if (v <= prev || v >= 64 || v < p->min || v > p->max || !name_of(v) || strcmp(name_of(v), name)) return false;
        seen[v] = 1;
        prev = v;
        s = *end ? end + 1 : end;
    }
    for (v = 0; v < 64; v++)
        if (v != skip && name_of(v) && !seen[v]) return false;
    return true;
}

typedef struct dev_field { const char* name; size_t off, size; } dev_field;
#define DEV_F(f) { #f, offsetof(ydev_desc, f), sizeof(((ydev_desc*)0)->f) }
static const dev_field g_dev_fields[] = {
    DEV_F(role), DEV_F(key), DEV_F(kind), DEV_F(baud), DEV_F(probe_ns), DEV_F(retry_ns), DEV_F(silent_ns),
    DEV_F(max_width_ns), DEV_F(read_timeout_ns), DEV_F(no_identify), DEV_F(no_elevate), DEV_F(pulse_ns),
    DEV_F(latched), DEV_F(min_hold_ns),
};

/* Whether family reads the field, from its capabilities: the rows must
 * follow them. */
static bool dev_reads(int family, const char* name) {
    uint32_t c = ybox_caps(family);
    bool host = (c & YBOX_CAP_OUT) && !(c & YBOX_CAP_PULSE) && !(c & YBOX_CAP_FIXED);
    if (!strcmp(name, "kind") || !strcmp(name, "silent_ns")) return (c & YBOX_CAP_IN) != 0;
    if (!strcmp(name, "probe_ns") || !strcmp(name, "max_width_ns") || !strcmp(name, "no_identify"))
        return (c & YBOX_CAP_IDENT) != 0;
    if (!strcmp(name, "baud")) return family != YBOX_PARALLEL;
    if (!strcmp(name, "pulse_ns")) return (c & YBOX_CAP_OUT) != 0;
    if (!strcmp(name, "latched")) return family == YBOX_MMBTS;
    if (!strcmp(name, "min_hold_ns")) return host || family == YBOX_MMBTS;
    return true;
}

static void test_params(void) {
    static ydev_device dev;
    const int nf = (int)(sizeof g_dev_fields / sizeof g_dev_fields[0]);
    int f, i, j, k, n = -1, rows = 0;
    CHECK(ydev_params(YBOX_NONE, &n) == NULL && n == 0);
    CHECK(ydev_params(YBOX_FAMILY_LAST + 1, &n) == NULL && n == 0);
    CHECK(ydev_params(YBOX_XID, NULL) != NULL);
    /* every family has a table: a new family fails here until it has one */
    for (f = YBOX_XID; f <= YBOX_FAMILY_LAST; f++) {
        const ydev_param* p = ydev_params(f, &n);
        int seen[sizeof g_dev_fields / sizeof g_dev_fields[0]];
        ydev_desc d;
        memset(seen, 0, sizeof seen);
        CHECK(p != NULL && n > 0);
        if (!p) continue;
        /* zero fields: what open makes of them */
        memset(&d, 0, sizeof d);
        d.role = "p";
        d.family = f;
        d.key = "serial:0403:6001::";
        d.device = 7;
        d.transport = ofake(true);
        d.manual = true;
        d.now = now_fn;
        CHECK(ydev_open(&dev, &d));
        for (i = 0; i < n; i++) {
            const dev_field* fl = NULL;
            size_t want = 0;
            rows++;
            for (j = 0; j < nf; j++)
                if (!strcmp(p[i].name, g_dev_fields[j].name)) { fl = &g_dev_fields[j]; seen[j]++; }
            g_checks++;
            if (!fl) {
                fprintf(stderr, "device_test: FAIL: %s row %s names no field\n", ybox_family_name(f), p[i].name);
                g_failures++;
                continue;
            }
            CHECK(p[i].type && p[i].unit && p[i].doc && p[i].doc[0]);
            CHECK(p[i].min <= p[i].def && p[i].def <= p[i].max);
            for (k = 0; k < i; k++) CHECK(strcmp(p[i].name, p[k].name) != 0);
            CHECK((strcmp(p[i].unit, "ns") == 0) == (strstr(p[i].name, "_ns") != NULL));
            if (!strcmp(p[i].type, "bool")) want = sizeof(bool);
            else if (!strcmp(p[i].type, "u32") || !strcmp(p[i].type, "enum")) want = 4;
            else if (!strcmp(p[i].type, "i64")) want = 8;
            else if (!strcmp(p[i].type, "str")) want = sizeof(const char*);
            CHECK_I(fl->size, want);
            CHECK((p[i].values != NULL) == (strcmp(p[i].type, "enum") == 0));
            /* 0 is the family's kind, so keyboard cannot be chosen */
            if (!strcmp(p[i].name, "kind")) CHECK(values_ok(&p[i], kind_name, YIN_KIND_KEYBOARD));
            if (!strcmp(p[i].type, "str")) continue;
            {
                const unsigned char* b = (const unsigned char*)&dev.d + fl->off;
                double got;
                if (fl->size == 1) got = *b;
                else if (fl->size == 4 && !strcmp(p[i].type, "u32")) { uint32_t x; memcpy(&x, b, 4); got = x; }
                else if (fl->size == 4) { int32_t x; memcpy(&x, b, 4); got = x; }
                else { int64_t x; memcpy(&x, b, 8); got = (double)x; }
                g_checks++;
                if (got != p[i].def) {
                    fprintf(stderr, "device_test: FAIL: %s row %s: a zero field is %.17g, the table says %.17g\n",
                            ybox_family_name(f), p[i].name, got, p[i].def);
                    g_failures++;
                }
            }
        }
        for (j = 0; j < nf; j++) {
            g_checks++;
            if (seen[j] != (dev_reads(f, g_dev_fields[j].name) ? 1 : 0)) {
                fprintf(stderr, "device_test: FAIL: %s has %d rows of %s\n", ybox_family_name(f), seen[j],
                        g_dev_fields[j].name);
                g_failures++;
            }
        }
        ydev_close(&dev);
    }
    printf("  parameters: %d families, %d rows, each a field the family reads with its default: ok\n",
           YBOX_FAMILY_LAST, rows);
}

static int cmp_i64(const void* x, const void* y) {
    int64_t a = *(const int64_t*)x, b = *(const int64_t*)y;
    return a < b ? -1 : a > b;
}

static int64_t pct(const int64_t* v, int n, double p) {
    int k = (int)(p * (double)(n - 1) + 0.5);
    return n ? v[k < 0 ? 0 : k >= n ? n - 1 : k] : 0;
}

/* Host-timed pulses on the real clock: the worker writes the trailing 0.
 * Width error = the start of the trailing write minus the start of the
 * leading write minus the width (the records' times); the worker's
 * lateness = trailing write minus its deadline (yser_pulse_off_at_ns() of
 * the leading write). Run under the guard's time mode for the
 * numbers (docs/device.md). On a loaded machine the worker can be later
 * than the gap to the next pulse, which then moves the edge (REPLACED):
 * that is the contract, so the check is that every pulse has its
 * trailing edge or was replaced, never that none was. */
static void test_out_timing(void) {
    enum { N = 300 };
    static int64_t werr[N], late[N], call[N], wr[N];
    ydev_desc d = odesc(YBOX_TRIGGERBOX);
    int i, k, n = 0, nl = 0, short_ = 0, npulse = 0, ntrail = 0, nrepl = 0;
    const char* pol;
    g_real = true;
    d.manual = false;
    d.now = NULL;
    d.no_elevate = false;
    memset(&g_o, 0, sizeof g_o);
    ring_reset();
    CHECK(ydev_open(&g_out, &d));
    for (i = 0; i < 200 && ydev_state(&g_out) != YDEV_RUNNING; i++) (void)yrt_sleep_ns(1000000);
    CHECK_I(ydev_state(&g_out), YDEV_RUNNING);
    for (i = 0; i < N; i++) {
        ydev_out_info oi;
        int64_t c0 = yrt_now_ns(), c1;
        CHECK_I(ydev_out_pulse(&g_out, (uint32_t)(1 + (i % 200)), 2000000), YDEV_OK);
        c1 = yrt_now_ns();
        ydev_out_last(&g_out, &oi);
        call[i] = c1 - c0;
        wr[i] = oi.t_after - oi.t_before;
        (void)yrt_sleep_ns(3000000 + (int64_t)(u01() * 4000000.0));
    }
    pol = yrt_policy_name(yrt_worker_policy(&g_out.worker));
    ydev_close(&g_out);
    g_real = false;
    /* writes: the open's 0, then each code and, unless the next pulse moved
     * it, its 0; the close's 0xFF */
    for (k = 1; k + 1 < g_o.nw && n < N; k++)
        if (g_o.bytes[g_o.wfirst[k]] != 0 && g_o.bytes[g_o.wfirst[k + 1]] == 0) n++;
    odrain();
    for (k = 0; k < g_nout; k++) {
        uint32_t f = g_outrec[k].u.u16[18];
        if (f & YDEV_OUT_PULSE) npulse++;
        if (f & YDEV_OUT_REPLACED) nrepl++;
        if (f & YDEV_OUT_TRAILING) ntrail++;
        if ((f & YDEV_OUT_PULSE) && k + 1 < g_nout && (g_outrec[k + 1].u.u16[18] & YDEV_OUT_TRAILING) && nl < N) {
            /* the host width, start to start; the deadline as v0.3.1 sets it */
            werr[nl] = g_outrec[k + 1].u.i64[2] - 2000000;
            if (werr[nl] < 0) short_++;
            late[nl++] = g_outrec[k + 1].u.i64[0] -
                         yser_pulse_off_at_ns(g_outrec[k].u.i64[0], g_outrec[k].u.i64[1], 2000000, YSER_DEFAULT_MIN_HOLD_NS);
        }
    }
    CHECK_I(short_, 0);
    CHECK_I(npulse, N);
    CHECK_I(ntrail + nrepl, N);     /* every pulse ended, or moved by the next */
    CHECK_I(n, ntrail);
    CHECK(nl > 0 && n > 0);
    if (nl == 0 || n == 0) { g_real = false; return; }
    n = nl;
    qsort(werr, (size_t)n, sizeof werr[0], cmp_i64);
    qsort(late, (size_t)nl, sizeof late[0], cmp_i64);
    qsort(call, N, sizeof call[0], cmp_i64);
    qsort(wr, N, sizeof wr[0], cmp_i64);
    printf("  timing: %d pulses, %d ended by the worker, %d moved by the next pulse\n", npulse, ntrail, nrepl);
    printf("  timing, %d pulses of 2 ms on the worker (%s): width error p50 %+.1f us, p95 %+.1f, p99 %+.1f, max %+.1f\n",
           n, pol, (double)pct(werr, n, 0.5) / 1e3,
           (double)pct(werr, n, 0.95) / 1e3, (double)pct(werr, n, 0.99) / 1e3, (double)werr[n - 1] / 1e3);
    printf("  timing: trailing write minus deadline p50 %.1f us, p95 %.1f, p99 %.1f, max %.1f\n",
           (double)pct(late, nl, 0.5) / 1e3, (double)pct(late, nl, 0.95) / 1e3, (double)pct(late, nl, 0.99) / 1e3,
           (double)late[nl - 1] / 1e3);
    printf("  timing: ydev_out_pulse() call p50 %.2f us, p99 %.2f, max %.2f; bracket (t_after - t_before) p50 %.3f us, "
           "max %.3f\n", (double)pct(call, N, 0.5) / 1e3, (double)pct(call, N, 0.99) / 1e3, (double)call[N - 1] / 1e3,
           (double)pct(wr, N, 0.5) / 1e3, (double)wr[N - 1] / 1e3);
    /* loose enough for a loaded CI machine; the numbers are the guard's */
    CHECK(pct(werr, n, 0.5) < 1000000);
}

int main(void) {
    printf("device_test: ysp/device.h %s, %d-byte instance\n", ydev_version(), (int)sizeof(ydev_device));
    test_keys();
    test_key_escapes();
    test_desc();
    test_line_unplug();
    test_xid();
    test_photo();
    test_clamp();
    test_silence();
    test_wrong_device();
    test_fail_snapshot();
    test_wait_running();
    test_wait_stall();
    test_fail_message();
    test_port_keys();
#if !defined(_WIN32)
    test_which_port();
#endif
    test_thread();
#if defined(__linux__)
    test_thread_policy();
#endif
    test_out_bytes();
    test_out_records();
    test_out_hold();
    test_out_report();
    test_forever();
    test_roles();
    test_rule();
    test_rule_reader();
    test_rule_glue();
    test_rule_race();
    test_params();
    test_out_timing();
    if (g_failures) {
        fprintf(stderr, "device_test: %d of %d checks FAILED\n", g_failures, g_checks);
        return 1;
    }
    printf("device_test: all %d checks passed\n", g_checks);
    return 0;
}
