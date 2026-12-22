/* ysp/eye.h: the EyeLink backend against a fake libeyelink_core
 * (tests/adapt/eye_fake_eyelink.h), the lifecycle, the stream ring, the
 * newest slot under concurrent reads, the sink's events, marks, commands,
 * files, calibration and the loader's failures. Self-checking: exit 0 on
 * pass.
 *
 * With YEYE_TEST_FAKE (CMake sets it to the fake's shared library) the
 * header loads the fake through its real loader; without it (a single
 * source file, as tests/mutate builds it) the fake is compiled in and
 * reaches the header through desc.eyelink_fns.
 *
 * Real time, real threads: about 15 s. `test_eye --measure` adds the
 * numbers docs/eye.md quotes (reader CPU, newest and push costs, the map's
 * error), about 40 s more. */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
/* The newest slot's reader stalls here, before its clock read, and the
 * slot is written during its copy (v0.12.1; the header's test seams). */
static void newest_stall(void);
static void newest_copy(void);
#define YEYE__NEWEST_STALL() newest_stall()
#define YEYE__NEWEST_COPY() newest_copy()
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include "eye_fake_eyelink.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <pthread.h>
#include <dlfcn.h>
#include <errno.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#endif

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)
#define CHECKF(c, ...) do { if (!(c)) { printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); \
                                        printf("\n"); g_fail++; } } while (0)

static fake_el* F;                         /* the fake's state           */
static yeye_eyelink_fns g_fns;             /* the in-process table       */
static const char* g_lib = NULL;           /* the fake's path, or NULL   */

static yeye_tracker g_e;                   /* about 396 KB: static       */
static unsigned char g_ring_mem[YRT_RING_BYTES(16384)];
static yrt_ring g_ring;
static unsigned char g_stream_mem[YEYE_STREAM_BYTES(16384)];
static yeye_stream g_stream;

static int64_t host_now(void) { return yrt_now_ns(); }

static void sleep_ms(int ms) { (void)yrt_sleep_ns(YRT_MS(ms)); }

static int64_t g_probe_ns = 0;
static void base_desc(yeye_desc* d) {
    memset(d, 0, sizeof *d);
    d->probe_ns = g_probe_ns;
    d->backend = YEYE_BACKEND_EYELINK;
    d->device = 3;
    d->role = "eye";
    d->lib_path = g_lib;
    d->eyelink_fns = g_lib ? NULL : &g_fns;
    d->screen_w = 1920;
    d->screen_h = 1080;
    d->retry_ns = YRT_MS(100);
    d->no_elevate = true;
}

static void fake_el_reset_ext(void);
static void reset_all(void) {
    fake_el_reset_ext();
}

/* --- the sink ---------------------------------------------------------------- */

#define SINK_MAX 65536
static yin_event g_ev[SINK_MAX];
static volatile int g_nev = 0;
/* the reader thread's: the entry, then the count, which the test reads first */
static void sink(void* ctx, const yin_event* ev) {
    int n = g_nev;
    (void)ctx;
    if (n < SINK_MAX) g_ev[n] = *ev;
    FAKE_ST(&g_nev, n + 1);
}
static int nev(void) { return FAKE_LD(&g_nev); }

/* --- ring records -------------------------------------------------------------- */

static yrt_event g_rec[16384];
static int g_nrec = 0;
static void ring_open(void) {
    yrt_ring_desc rd;
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    CHECK(yrt_ring_open(&g_ring, &rd));
    g_nrec = 0;
}
static void ring_drain(void) {
    int n;
    while ((n = yrt_ring_drain(&g_ring, g_rec + g_nrec, 16384 - g_nrec)) > 0) g_nrec += n;
}
static int count_rec(uint16_t kind) {
    int i, n = 0;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == kind) n++;
    return n;
}
static const yrt_event* find_rec(uint16_t kind, int k) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == kind && k-- == 0) return &g_rec[i];
    return NULL;
}
static int find_text(const char* s) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == YEYE_REC_TEXT && strstr(g_rec[i].u.text, s)) return 1;
    return 0;
}

/* The TEXT records of one `what` joined, in order, without the prefix:
 * ysp/eye.h splits a text into records of 36 minus the what's length
 * characters (v0.11.0; an empty last record joins nothing). */
static void join_text(const char* what, char* out, size_t cap) {
    size_t w = strlen(what), n = 0;
    int i;
    out[0] = '\0';
    for (i = 0; i < g_nrec; i++) {
        const char* t = g_rec[i].u.text;
        size_t k;
        if (g_rec[i].source != YRT_SRC_EYE || g_rec[i].kind != YEYE_REC_TEXT) continue;
        if (strncmp(t, what, w) != 0 || t[w] != ' ') continue;
        k = strlen(t + w + 1);
        if (n + k >= cap) break;
        memcpy(out + n, t + w + 1, k + 1);
        n += k;
    }
}

/* The TEXT records as a reader joins them (v0.11.0): each string's NUL at
 * [37] at the latest; a text's records share its number, with indexes
 * 0, 1, 2 ... in ring order, each full (36 minus the what's length
 * characters) but the last; every text ends; texts numbered 0 to texts - 1
 * from the open (mod 256), each once. The returned count is the texts.
 * A text is open under its number and its what: when one writer is held
 * off between a text's records while another starts 256 texts, the
 * number comes again with the first text still open (test_text_numbers'
 * threads: 258 to 488 texts between a text's two records, 36 of 5,000
 * quiet loops). The documented wrap allows it; the threads' whats differ.
 * A reader that joins by number alone (player/devices.c) takes a number
 * that comes again with another what as a text 256 on and flags the open
 * one's end as lost: the test accepts the case only because its two
 * writers interleave on purpose. */
#define TEXT_SLOTS 4
static int check_texts(void) {
    int open_at[256][TEXT_SLOTS], count[256], i, j, texts = 0, bad = 0;
    char open_what[256][TEXT_SLOTS][16];
    for (i = 0; i < 256; i++) {
        count[i] = 0;
        for (j = 0; j < TEXT_SLOTS; j++) open_at[i][j] = -1;
    }
    for (i = 0; i < g_nrec; i++) {
        const yrt_event* r = &g_rec[i];
        const char* t = r->u.text;
        size_t n = 0, w = 0, room;
        unsigned no, idx;
        char what[16];
        int slot = -1;
        if (r->source != YRT_SRC_EYE || r->kind != YEYE_REC_TEXT) continue;
        while (n < YEYE_TEXT_NO && t[n]) n++;
        if (n >= YEYE_TEXT_NO) { bad++; continue; }   /* no NUL by [37] */
        while (w < n && t[w] != ' ') w++;
        if (strncmp(t, "no eye events", 13) == 0) w = 13;
        room = 36 - w;
        no = r->u.bytes[YEYE_TEXT_NO];
        idx = r->u.bytes[YEYE_TEXT_PIECE];
        snprintf(what, sizeof what, "%.*s", (int)w, t);
        for (j = 0; j < TEXT_SLOTS; j++)
            if (open_at[no][j] != -1 && strcmp(open_what[no][j], what) == 0) slot = j;
        if (idx == 0) {
            if (slot >= 0) bad++;   /* the text before of this number and what never ended */
            for (j = 0; slot < 0 && j < TEXT_SLOTS; j++)
                if (open_at[no][j] == -1) slot = j;
            if (slot < 0) { bad++; continue; }
            snprintf(open_what[no][slot], sizeof open_what[no][slot], "%s", what);
            count[no]++;
            texts++;
        } else if (slot < 0 || open_at[no][slot] != (int)idx) {
            bad++;
            if (slot < 0) continue;
        }
        open_at[no][slot] = n - w - 1 == room ? (int)idx + 1 : -1;
    }
    for (i = 0; i < 256; i++) {
        for (j = 0; j < TEXT_SLOTS; j++)
            if (open_at[i][j] != -1) bad++;
        if (count[i] != texts / 256 + (i < texts % 256)) bad++;
    }
    CHECKF(bad == 0, "%d TEXT records or numbers break the rule of %d texts", bad, texts);
    return texts;
}

static int wait_state(yeye_tracker* e, int s, int ms) {
    int64_t end = yrt_now_ns() + YRT_MS(ms);
    while (yrt_now_ns() < end) {
        if ((e->d.manual ? yeye_poll(e) : yeye_state(e)) == s) return 1;
        sleep_ms(1);
    }
    return 0;
}

/* Until the BRACKET fit takes a pair the SDK map stamps (TIME). A pair
 * wider than max_width_ns is refused, and a reader preempted inside its
 * spin makes one. Beside 8 busy threads on 4 CPUs, a recording started at
 * RUNNING had its first 11 to 29 samples SDK-stamped in 7 of 16 test_run
 * calls; after the restart in test_lifecycle, 25 or 26 of 200 samples in
 * 3 of 8 runs, 4.5 s early: the fake's estimate never decreases, so it
 * stays on the old clock's. So a check of BRACKET stamps waits for that
 * map; opens: the connection's, as a reconnect starts the fits again.
 * The callers allow 500 ms: the map came 0 to 43.5 ms after RUNNING under
 * that load (EYE_DEBUG prints it), and a first request 900 ms late must
 * fail (eye-119). */
static int wait_bracket(yeye_tracker* e, uint32_t opens, int ms) {
    int64_t t0 = yrt_now_ns(), end = t0 + YRT_MS(ms);
    yeye_stats st;
    for (;;) {
        int late = yrt_now_ns() >= end;   /* read before the look: a stall here is not a miss */
        yeye_stats_get(e, &st);
        if (st.opens == opens && st.bracket.ready) {
            if (getenv("EYE_DEBUG")) printf("  BRACKET map after %.1f ms\n", (double)(yrt_now_ns() - t0) / 1e6);
            return 1;
        }
        if (late) return 0;
        sleep_ms(1);
    }
}

/* --- the newest slot's readers -------------------------------------------------- */

typedef struct newest_reader {
    yeye_tracker* e;
    volatile int  stop;
    uint64_t      reads, torn, backwards, got;
} newest_reader;

/* A copy is whole when its fields agree with each other (the fake's gaze
 * is a function of the sample's time). */
static int sample_whole(const yeye_sample* s) {
    int64_t ms = s->dev_ns / 1000000;
    float x0 = (float)(ms % 1000), y0 = (float)((ms / 1000) % 1000);
    if (!(s->flags & YEYE_LEFT)) return 1;
    if (s->x[0] != x0 || s->y[0] != y0) return 0;
    if ((s->flags & YEYE_RIGHT) && (s->x[1] != x0 + 1.0f || s->y[1] != y0 + 2.0f)) return 0;
    if (s->pupil[0] != 800.0f + x0 / 10.0f) return 0;
    return 1;
}

#if defined(_WIN32)
static DWORD WINAPI newest_thread(LPVOID arg)
#else
static void* newest_thread(void* arg)
#endif
{
    newest_reader* r = (newest_reader*)arg;
    uint32_t last = 0;
    while (!FAKE_LD(&r->stop)) {
        yeye_sample s;
        memset(&s, 0, sizeof s);
        r->reads++;
        if (!yeye_newest(r->e, &s)) continue;
        r->got++;
        if (!sample_whole(&s)) r->torn++;
        if (s.seq < last) r->backwards++;
        last = s.seq;
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

typedef struct thr { unsigned char b[64]; } thr;
static void thr_start(thr* t, newest_reader* r) {
#if defined(_WIN32)
    HANDLE h = CreateThread(NULL, 0, newest_thread, r, 0, NULL);
    memcpy(t->b, &h, sizeof h);
#else
    pthread_t th;
    pthread_create(&th, NULL, newest_thread, r);
    memcpy(t->b, &th, sizeof th);
#endif
}
static void thr_join(thr* t) {
#if defined(_WIN32)
    HANDLE h;
    memcpy(&h, t->b, sizeof h);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
#else
    pthread_t th;
    memcpy(&th, t->b, sizeof th);
    pthread_join(th, NULL);
#endif
}

/* --- the fake's two homes ----------------------------------------------------------- */

#if defined(YEYE_TEST_FAKE)
typedef fake_el* (*get_state_fn)(void);
static void* g_fake_handle = NULL;
#endif

static fake_el* fake_attach(void) {
#if defined(YEYE_TEST_FAKE)
    get_state_fn g;
    void* p;
#if defined(_WIN32)
    /* LoadLibrary wants backslashes; CMake's path has forward ones */
    char path[MAX_PATH];
    HMODULE h;
    FARPROC fp;
    size_t k;
    snprintf(path, sizeof path, "%s", YEYE_TEST_FAKE);
    for (k = 0; path[k]; k++)
        if (path[k] == '/') path[k] = '\\';
    h = LoadLibraryA(path);
    fp = h ? GetProcAddress(h, "fake_el_get_state") : NULL;
    memcpy(&p, &fp, sizeof p);
    g_fake_handle = (void*)h;
#else
    g_fake_handle = dlopen(YEYE_TEST_FAKE, RTLD_NOW | RTLD_LOCAL);
    p = g_fake_handle ? dlsym(g_fake_handle, "fake_el_get_state") : NULL;
#endif
    if (!p) { printf("FAIL: cannot load the fake %s\n", YEYE_TEST_FAKE); exit(1); }
    memcpy(&g, &p, sizeof g);
    g_lib = YEYE_TEST_FAKE;
    return g();
#else
    fake_el_fill(&g_fns);
    fake_el_reset();
    return fake_el_get_state();
#endif
}

/* The fake's reset, wherever it lives: the shared library's copy has its
 * own fake_el_reset, which this file cannot call, so this repeats it. */
static void fake_el_reset_ext(void) {
    int64_t (*now)(void) = host_now;
    int64_t keep_overlap = F->overlap;
    /* every close closed the library: its thread is gone */
    CHECKF(!FAKE_LD(&F->lib_alive), "the fake's library thread runs after a close (%d opens, %d closes)",
           FAKE_LD(&F->open_calls), F->closes);
    memset(F, 0, sizeof *F);
    F->now = now;
    F->rate_hz = 1000;
    F->eyes = 2;
    F->offset_us = 123456789.0;
    F->origin = host_now();
    F->reply_min_us = 150;
    F->reply_jit_us = 300;
    F->events = 1;
    F->edf_bytes = 4096;
    F->cal_targets = 5;
    F->cmd_delay_ms = 1;
    F->cal_result = 1000;
    F->rng = 0x12345678u;
    F->overlap = (int)keep_overlap;
}

/* A variable's value in the fake, wherever it lives (its own lookup is
 * static in the shared library's copy) */
static void fake_el__var_get_ext(const char* name, char* out, size_t cap) {
    int k;
    for (k = 0; k < F->var_n; k++)
        if (strcmp(F->var_name[k], name) == 0) { snprintf(out, cap, "%s", F->var_val[k]); return; }
    snprintf(out, cap, "%s", "(default)");
}

/* the true ysp_rt time of a device time, from the fake's clock */
static int64_t truth_of(int64_t dev_ns) {
    double us = (double)dev_ns / 1000.0;
    return F->origin + (int64_t)llround((us - F->offset_us) / (1.0 + F->ppm * 1e-6) * 1000.0);
}

/* A message the fake got equals want, after the "<ms> " prefix of a mark
 * sent late (a mark due now may go out with "1 "); the prefix's ms in
 * *late_ms. */
static int msg_is(const char* got, const char* want, int* late_ms) {
    int ms = 0;
    const char* p = got;
    while (*p >= '0' && *p <= '9') ms = ms * 10 + (*p++ - '0');
    if (p != got && *p == ' ') got = p + 1;
    else ms = 0;
    if (late_ms) *late_ms = ms;
    return strcmp(got, want) == 0;
}

/* The fake's message count, read before its entries (the fake writes an
 * entry, then the count). */
static int nmsgs(void) { return FAKE_LD(&F->n_msgs); }

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

/* The delay prefix of a mark sent late_ns after its time, as the header
 * rounds it */
static int64_t prefix_ms(int64_t late_ns) { return late_ns > 0 ? (late_ns + 500000) / 1000000 : 0; }

/* A mark due when queued, message i: it went out at the reader's first
 * drain after its queuing ended at q1, with the delay it went out at, at
 * most MARK_IN_STEP_NS after the step's read (at most 2.6 ms in 90,000
 * marks beside 8 busy loops on 4 CPUs: the window is microseconds).
 * Its time is in [t_lo, t_hi], its queuing began at q0, and e0 is the
 * fake's empty-read count before it. Not a bound on the delay: beside 8
 * busy loops on 4 CPUs (the Linux desktop's PDS kernel) the reader,
 * SCHED_OTHER here, lost the CPU after each 2 ms of its time slice and
 * waited 6 to 13 ms in the run queue, and a 5 ms bound failed 1 of 23
 * runs. The fake's empty reads (one per step) tell such a wait from a
 * reader that skipped a drain (docs/eye.md, "Marks and commands"). */
#define MARK_IN_STEP_NS YRT_MS(5)
static void check_due_mark(int i, const char* want, int64_t t_lo, int64_t t_hi, int64_t q0, int64_t q1, int e0) {
    int late = -1, k, e1 = FAKE_LD(&F->n_empty), after = 0;
    int64_t h = F->msgs[i].host_ns, last = q0, lo, hi;
    CHECKF(msg_is(F->msgs[i].text, want, &late), "%s", F->msgs[i].text);
    CHECKF(e1 - e0 > 0 && e1 - e0 <= FAKE_EL_EMPTIES, "%d", e1 - e0);
    for (k = e0; k < e1 && e1 - e0 <= FAKE_EL_EMPTIES; k++) {
        int64_t t = F->empty_ns[k % FAKE_EL_EMPTIES];
        if (t >= q1 && t < h) after++;
        if (t < h && t > last) last = t;
    }
    /* the send's step read after the queuing began and before the fake took it */
    lo = prefix_ms(last - t_hi);
    hi = prefix_ms(h - t_lo);
    if (getenv("EYE_DEBUG"))
        printf("  %s: prefix %d ms (%lld to %lld), sent %.3f ms after its time, %d steps after its queuing, %.3f ms in its step\n",
               want, late, (long long)lo, (long long)hi, (double)(h - t_hi) / 1e6, after, (double)(h - last) / 1e6);
    CHECKF(after <= 1, "%s: %d steps after it was queued", want, after);
    /* the steps cannot see a wait inside the send's own step (a nap before
     * the send): the time from the step's read to the fake's receipt */
    CHECKF(h - last <= MARK_IN_STEP_NS, "%s: %.3f ms in its step", want, (double)(h - last) / 1e6);
    CHECKF(late >= lo && late <= hi, "%s: prefix %d ms, not %lld to %lld", want, late, (long long)lo, (long long)hi);
}

/* The reader's poll: the median gap between its steps from e0 on, which a
 * few steps the OS held off do not move */
static int64_t median_step_gap(int e0) {
    static int64_t gap[FAKE_EL_EMPTIES];
    int e1 = FAKE_LD(&F->n_empty), k, m = 0;
    if (e1 - e0 > FAKE_EL_EMPTIES) e0 = e1 - FAKE_EL_EMPTIES;
    for (k = e0 + 1; k < e1; k++)
        gap[m++] = F->empty_ns[k % FAKE_EL_EMPTIES] - F->empty_ns[(k - 1) % FAKE_EL_EMPTIES];
    if (m == 0) return INT64_MAX;
    qsort(gap, (size_t)m, sizeof gap[0], cmp_i64);
    return gap[m / 2];
}

/* ===================================================================== */

static void test_basics(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    CHECK(strcmp(yeye_version(), YEYE_VERSION_STRING) == 0);
    CHECK(strcmp(yeye_strerror(-8), "?") == 0);   /* unused */
    CHECK(strcmp(yeye_state_name(YEYE_LOST), "lost") == 0);
    CHECK(strcmp(yeye_backend_name(YEYE_BACKEND_PUPIL_CORE), "pupil_core") == 0);
    CHECK(sizeof(yeye_sample) == 64);

    CHECK(!yeye_open(e, NULL));
    CHECK(strstr(yeye_error(e), "NULL desc") != NULL);
    base_desc(&d);
    d.backend = 9;
    CHECK(!yeye_open(e, &d));
    base_desc(&d);
    d.device = 0;
    CHECK(!yeye_open(e, &d));
    CHECK(strstr(yeye_error(e), "device") != NULL);
    base_desc(&d);
    d.role = "a role name that is far too long for the buffer";
    CHECK(!yeye_open(e, &d));
    base_desc(&d);
    d.clock = 7;
    CHECK(!yeye_open(e, &d));
    base_desc(&d);
    d.msg_offset = 7;
    CHECK(!yeye_open(e, &d));
    /* v0.9.0: a field the backend does not read is refused. dummy on Neon
     * and Core connected to the device; a port on EyeLink, the mouse and
     * the webcam named nothing they open. */
    {
        static const int no_sim[4] = { YEYE_BACKEND_PUPIL_NEON, YEYE_BACKEND_PUPIL_CORE, YEYE_BACKEND_MOUSE,
                                       YEYE_BACKEND_WEBCAM };
        static const char* const hint[4] = { "tests/eye/mock_neon.py", "tests/eye/mock_pupil_core.py",
                                             "Leave dummy false", "yeye_cam_feed" };
        static const int no_port[3] = { YEYE_BACKEND_EYELINK, YEYE_BACKEND_MOUSE, YEYE_BACKEND_WEBCAM };
        int i;
        for (i = 0; i < 4; i++) {
            base_desc(&d);
            d.backend = no_sim[i];
            d.address = "127.0.0.1";
            d.port = 1;   /* nothing answers there, were the open to go on */
            d.screen_w = d.screen_h = 0;
            if (i >= 2) d.address = NULL, d.port = 0;
            d.dummy = true;
            CHECK(!yeye_open(e, &d));
            CHECKF(strstr(yeye_error(e), "desc.dummy: EyeLink's simulation; ") && strstr(yeye_error(e), hint[i]) &&
                       strstr(yeye_error(e), yeye_backend_name(no_sim[i])),
                   "%s", yeye_error(e));
            CHECK(yeye_state(e) == YEYE_CLOSED);
            yeye_close(e);
        }
        for (i = 0; i < 3; i++) {
            base_desc(&d);
            d.backend = no_port[i];
            d.screen_w = d.screen_h = 0;
            d.port = 8080;
            CHECK(!yeye_open(e, &d));
            CHECKF(strstr(yeye_error(e), "desc.port 8080: ") && strstr(yeye_error(e), yeye_backend_name(no_port[i])) &&
                       strstr(yeye_error(e), "takes no port"),
                   "%s", yeye_error(e));
            yeye_close(e);
        }
        /* only the backends that connect have an address to log */
        CHECK(yeye__has_address(YEYE_BACKEND_EYELINK) && yeye__has_address(YEYE_BACKEND_PUPIL_NEON) &&
              yeye__has_address(YEYE_BACKEND_PUPIL_CORE));
        CHECK(!yeye__has_address(YEYE_BACKEND_MOUSE) && !yeye__has_address(YEYE_BACKEND_WEBCAM));
    }

    /* the Pupil backends (tests/adapt/eye_pupil_test.c runs them): Neon
     * needs the phone's address; Core opens and retries while nothing
     * answers */
    base_desc(&d);
    d.backend = YEYE_BACKEND_PUPIL_NEON;
    CHECK(!yeye_open(e, &d));
    CHECKF(strstr(yeye_error(e), "desc.address") != NULL, "%s", yeye_error(e));
    CHECK(yeye_state(e) == YEYE_CLOSED);
    yeye_close(e);   /* after a failed open: nothing */
    d.backend = YEYE_BACKEND_PUPIL_CORE;
    d.address = "127.0.0.1";
    d.port = 1;
    d.retry_ns = YRT_MS(50);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_MS(300)) == YEYE_ERR_TIMEOUT && yeye_state(e) == YEYE_OPENING);
    {
        yeye_info info;
        yeye_info_get(e, &info);
        CHECK(info.backend == YEYE_BACKEND_PUPIL_CORE);
    }
    yeye_close(e);
    CHECK(yeye_state(e) == YEYE_CLOSED);

    /* the calls on a tracker that is not open */
    {
        yeye_sample s;
        memset(&s, 0, sizeof s);
        yeye_cal c;
        CHECK(!yeye_newest(e, &s));
        CHECK(yeye_mark(e, "x", 0) == YEYE_ERR_STATE);
        CHECK(yeye_record_start(e, 0) == YEYE_ERR_STATE);
        CHECK(yeye_cal_poll(e, &c) == YEYE_ERR_STATE);
        CHECK(yeye_wait_running(e, 0) == YEYE_ERR_STATE);
    }

    /* the stream ring's init */
    {
        yeye_stream s;
        static unsigned char small[200];
        CHECK(yeye_stream_init(&s, NULL, 100) == YEYE_ERR_ARG);
        CHECK(yeye_stream_init(&s, small, 100) == YEYE_ERR_ARG);
        CHECK(yeye_stream_init(&s, small, sizeof small) == 0);
        CHECK(yeye_stream_capacity(&s) == 2);
        CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
        CHECK(yeye_stream_capacity(&g_stream) == 16384);
        CHECK(((uintptr_t)g_stream.rec & 63u) == 0);
    }
}

/* The loader's failures: a missing library, a library without the
 * functions, a table with a hole, a second instance. */
static void test_loader(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    static yeye_tracker e2;
    yeye_eyelink_fns t;
    base_desc(&d);
    d.eyelink_fns = NULL;
    d.lib_path = "/nonexistent/libeyelink_core_nothere.so";
    CHECK(!yeye_open(e, &d));
    CHECKF(strstr(yeye_error(e), "not found") != NULL && strstr(yeye_error(e), "nothere") != NULL, "%s",
           yeye_error(e));
#if defined(_WIN32)
    d.lib_path = "kernel32.dll";
#elif defined(__APPLE__)
    d.lib_path = "/usr/lib/libSystem.B.dylib";
#else
    d.lib_path = "libm.so.6";
#endif
    CHECK(!yeye_open(e, &d));
    CHECKF(strstr(yeye_error(e), "has no open_eyelink_connection") != NULL, "%s", yeye_error(e));
    CHECK(strstr(yeye_error(e), "2.0") != NULL);

    /* a table with a hole names it */
    fake_el_fill(&t);
    t.eyelink_cal_message = NULL;
    base_desc(&d);
    d.lib_path = NULL;
    d.eyelink_fns = &t;
    CHECK(!yeye_open(e, &d));
    CHECKF(strstr(yeye_error(e), "eyelink_cal_message") != NULL, "%s", yeye_error(e));

    /* one instance per process; the claim goes with close and with a
     * failed open */
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    CHECK(!yeye_open(&e2, &d));
    CHECK(strstr(yeye_error(&e2), "another EyeLink instance") != NULL);
    yeye_close(e);
    CHECK(yeye_open(&e2, &d));
    yeye_close(&e2);
    CHECK(F->overlap == 0);
}

/* With g_map_retry set, a p99 of the map's error past its bound does not
 * fail test_run but sets g_map_again: test_run_map() runs it once more.
 * The other checks count in both runs. */
static int g_map_retry, g_map_again;

/* The main run: samples, the clock map, events, marks, commands, records,
 * and the newest slot under two readers. */
static void test_run(int rate, double ppm, int seconds, int newest_readers) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    static yeye_sample out[20000];
    static int64_t err[20000], over_unc[20000], under_unc[20000];
    int n = 0, i, nerr = 0, nund = 0, gaps = 0, bad_t = 0, torn = 0, n_sdk = 0;
    int64_t step = 1000000000 / rate;
    newest_reader rd[2];
    thr th[2];
    yeye_stats st;
    yeye_info info;
    char reply[256];
    int rc, mark_id;
    int64_t t_mark_future = 0, t_now0, t_now1, t_past, t_past1;
    int e0, e0r, e_fut = 0, fut_after = -1;
    int nfix_p = 0, nfix_r = 0, nsac_p = 0, nsac_r = 0, bad_ev = 0, n_past_unc = 0, past_unc_moments = 0;
    int64_t past_unc_dev = 0, worst_past_unc = 0, young_dev = 0;
    int n_young = 0, young_moments = 0;   /* events past 2 ms within their unc_us */

    reset_all();
    F->rate_hz = rate;
    F->ppm = ppm;
    ring_open();
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    g_nev = 0;
    base_desc(&d);
    d.ring = &g_ring;
    d.stream = &g_stream;
    d.sink = sink;
    /* desc.serial on a backend that reports none: refused at open, before
     * the library connects (v0.2.0) */
    d.serial = "SN-1";
    CHECK(!yeye_open(e, &d));
    CHECK(strstr(yeye_error(e), "desc.serial: eyelink reports no serial") != NULL && F->opens == 0);
    d.serial = NULL;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    yeye_info_get(e, &info);
    CHECK(info.kind == 3);
    CHECK(strcmp(info.model, "EYELINK CL 6.12") == 0);
    CHECK(info.serial[0] == '\0');   /* libeyelink_core reports no serial (v0.2.0) */
    CHECK(strcmp(info.lib, "2.0.0.fake") == 0);
    CHECK(info.units == YEYE_UNITS_SCREEN_PX);
    CHECK(info.pupil_unit == YEYE_PUPIL_ARBITRARY);
    CHECK(info.calibration);
    CHECK(strcmp(F->cmd_last, "screen_pixel_coords = 0 0 1919 1079") == 0);
    CHECK(nmsgs() >= 1 && strcmp(F->msgs[0].text, "DISPLAY_COORDS 0 0 1919 1079") == 0);
    {
        yin_source src = yeye_source(e);
        CHECK(src.tier == YIN_TIER_UNKNOWN && src.kind == YIN_KIND_EYE && src.device == 3);
    }

    CHECK(wait_bracket(e, 1, 500));
    rc = yeye_record_start(e, YRT_S(1));
    CHECKF(rc == YEYE_OK, "%d %s", rc, yeye_error(e));
    CHECK(yeye_record_state(e) == YEYE_RECORD_ON);
    CHECK(F->data_starts == 1);

    for (i = 0; i < newest_readers; i++) {
        memset(&rd[i], 0, sizeof rd[i]);
        rd[i].e = e;
        thr_start(&th[i], &rd[i]);
    }

    /* marks: now, 10 ms ago, 300 ms ahead */
    n = nmsgs();
    e0 = FAKE_LD(&F->n_empty);
    t_now0 = yrt_now_ns();
    mark_id = yeye_mark(e, "now mark", 0);
    t_now1 = yrt_now_ns();
    CHECK(mark_id > 0);
    t_past = yrt_now_ns() - YRT_MS(10);
    CHECK(yeye_mark(e, "past mark", t_past) > mark_id);
    t_past1 = yrt_now_ns();
    t_mark_future = yrt_now_ns() + YRT_MS(300);
    CHECK(yeye_mark(e, "future mark", t_mark_future) > 0);
    e_fut = FAKE_LD(&F->n_empty);
    CHECK(yeye_mark(e, "", 0) > 0);
    {
        char big[YEYE_TEXT_MAX + 1];
        memset(big, 'a', sizeof big);
        big[YEYE_TEXT_MAX] = '\0';
        CHECK(yeye_mark(e, big, 0) == YEYE_ERR_ARG);
        CHECK(yeye_mark(e, NULL, 0) == YEYE_ERR_ARG);
    }
    sleep_ms(50);
    CHECK(nmsgs() >= n + 2);
    check_due_mark(n, "now mark", t_now0, t_now1, t_now0, t_now1, e0);
    check_due_mark(n + 1, "past mark", t_past, t_past, t_past + YRT_MS(10), t_past1, e0);
    {
        /* the reader's poll: 0.5 ms here, coarser where the OS's timer is */
        int64_t g = median_step_gap(e0);
        if (getenv("EYE_DEBUG")) printf("  the reader's median step gap %.3f ms\n", (double)g / 1e6);
        CHECKF(g <= YRT_MS(5), "the median step gap %.3f ms", (double)g / 1e6);
    }

    /* commands */
    rc = yeye_command(e, "sample_rate = 1000", reply, sizeof reply, YRT_S(1));
    CHECKF(rc == YEYE_OK, "%d %s", rc, yeye_error(e));
    CHECK(strcmp(reply, "ok sample_rate = 1000") == 0);
    rc = yeye_command(e, "bad command", reply, sizeof reply, YRT_S(1));
    CHECK(rc == YEYE_ERR_TRACKER);
    CHECK(strstr(reply, "error") != NULL);
    CHECK(strstr(yeye_error(e), "error") != NULL);
    CHECK(yeye_command(e, "", NULL, 0, 0) == YEYE_ERR_ARG);

    /* the run, reading the stream as a consumer would */
    {
        int64_t end = yrt_now_ns() + YRT_S(seconds);
        n = 0;
        while (yrt_now_ns() < end) {
            int k = yeye_stream_read(&g_stream, out + n, 20000 - n > 512 ? 512 : 20000 - n);
            n += k;
            /* the future mark: the reader's steps after its time and before
             * the send, counted while the fake's ring of empty reads (one
             * a step) still holds them. A count of steps, not of ms: a
             * loaded runner holds the reader off for tens of ms */
            if (fut_after < 0) {
                int q, z, e1 = FAKE_LD(&F->n_empty);
                for (q = 0; q < nmsgs() && fut_after < 0; q++)
                    if (msg_is(F->msgs[q].text, "future mark", NULL)) {
                        int64_t h = F->msgs[q].host_ns;
                        fut_after = 0;
                        CHECKF(e1 - e_fut <= FAKE_EL_EMPTIES, "%d empty reads", e1 - e_fut);
                        for (z = e_fut; z < e1 && e1 - e_fut <= FAKE_EL_EMPTIES; z++) {
                            int64_t t = F->empty_ns[z % FAKE_EL_EMPTIES];
                            if (t >= t_mark_future && t < h) fut_after++;
                        }
                    }
            }
            if (n >= 20000) {
                /* keep the newest half for the checks */
                memmove(out, out + 10000, 10000 * sizeof out[0]);
                n = 10000;
            }
            sleep_ms(5);
        }
    }
    for (i = 0; i < newest_readers; i++) {
        FAKE_ST(&rd[i].stop, 1);
        thr_join(&th[i]);
    }
    n += yeye_stream_read(&g_stream, out + n, 20000 - n);

    /* the future mark went out at its time, not before */
    {
        int k, found = 0;
        for (k = 0; k < nmsgs(); k++)
            if (msg_is(F->msgs[k].text, "future mark", NULL)) {
                found = 1;
                CHECKF(F->msgs[k].host_ns >= t_mark_future, "sent %lld ns early",
                       (long long)(t_mark_future - F->msgs[k].host_ns));
                CHECKF(fut_after >= 0 && fut_after <= 1, "the future mark %d steps after its time, %.3f ms",
                       fut_after, (double)(F->msgs[k].host_ns - t_mark_future) / 1e6);
            }
        CHECK(found);
    }

    {
        /* due marks queued one at a time, each just after the last one went
         * out, so each falls in the step after a drain: a reader that drains
         * every other step sends it a step late each time, not by chance.
         * After the future mark, which holds the queue behind it */
        int r, m, j, q;
        for (r = 0; r < 5; r++) {
            int64_t a0, a1, wait_end = yrt_now_ns() + YRT_S(1), sent;
            m = nmsgs();
            e0r = FAKE_LD(&F->n_empty);
            a0 = yrt_now_ns();
            CHECK(yeye_mark(e, "step mark", 0) > 0);
            a1 = yrt_now_ns();
            for (j = -1; j < 0 && yrt_now_ns() < wait_end;)
                for (q = m; j < 0 && q < nmsgs(); q++)
                    if (msg_is(F->msgs[q].text, "step mark", NULL)) j = q;
            CHECKF(j >= 0, "step mark %d not sent", r);
            if (j < 0) break;
            check_due_mark(j, "step mark", a0, a1, a0, a1, e0r);
            /* past the drain that sent it, before the next step */
            sent = F->msgs[j].host_ns;
            while (yrt_now_ns() < sent + YRT_US(100)) {}
        }
    }

    yeye_stats_get(e, &st);
    yeye_info_get(e, &info);
    CHECK(info.rate_hz == rate);
    CHECK(info.eyes == 2);
    CHECKF(st.measured_hz > rate * 0.97 && st.measured_hz < rate * 1.03, "%.1f", st.measured_hz);
    CHECK(st.dropped == 0);
    CHECK(yeye_stream_dropped(&g_stream) == 0);
    CHECK(st.bracket.ready);
    CHECK(st.sdk.ready);
    /* the reply's whole ms reaches the BRACKET fit as its quantum (v0.6.5):
     * without it no slope fits between the bracket ends and starts. The
     * fit's own field: nothing public shows it */
    CHECKF(e->bracket.quantum == YRT_MS(1), "%lld", (long long)e->bracket.quantum);
    CHECK(st.probes > (uint64_t)seconds * 5);
    CHECK(st.link_gaps == 0);
    CHECK(st.marks == 4 + 5);   /* now, past, future, empty; 5 step marks */

    /* the stream: consecutive, a step apart, whole, mapped near the truth */
    CHECK(n > rate);
    for (i = 0; i < n; i++) {
        const yeye_sample* s = &out[i];
        if (!sample_whole(s)) torn++;
        if (i > 0 && (s->seq != out[i - 1].seq + 1 || s->dev_ns - out[i - 1].dev_ns != step)) gaps++;
        if (i > 0 && s->t < out[i - 1].t) bad_t++;
        if ((s->flags & (YEYE_LEFT | YEYE_RIGHT)) != (YEYE_LEFT | YEYE_RIGHT)) torn++;
        if (!(s->flags & YEYE_HOST_TIME) && nerr < 20000) {
            err[nerr] = s->t - truth_of(s->dev_ns);
            over_unc[nerr] = err[nerr] - (int64_t)s->unc_us * 1000;
            if (!(s->flags & YEYE_SDK_TIME)) under_unc[nund++] = err[nerr] + (int64_t)s->unc_us * 1000;
            nerr++;
        }
        if (s->flags & YEYE_SDK_TIME) n_sdk++;
    }
    CHECK(torn == 0);
    CHECKF(n_sdk == 0, "%d stamped by the SDK map", n_sdk);   /* the newest 10 s: BRACKET has a map */
    CHECKF(gaps == 0, "%d", gaps);
    CHECKF(bad_t == 0, "%d", bad_t);
    CHECK(nerr > rate);
    if (nerr > 0) {
        double mean = 0;
        int64_t p50, p01, p99, lo, hi, u99, u01;   /* u01: BRACKET-stamped samples */
        for (i = 0; i < nerr; i++) mean += (double)err[i];
        mean /= nerr;
        qsort(err, (size_t)nerr, sizeof err[0], cmp_i64);
        lo = err[0];
        hi = err[nerr - 1];
        p01 = err[nerr / 100];
        p50 = err[nerr / 2];
        p99 = err[nerr - 1 - nerr / 100];
        qsort(over_unc, (size_t)nerr, sizeof over_unc[0], cmp_i64);
        u99 = over_unc[nerr - 1 - nerr / 100];
        qsort(under_unc, (size_t)nund, sizeof under_unc[0], cmp_i64);
        u01 = nund > 0 ? under_unc[nund / 100] : 0;
        printf("  %d Hz, %+.0f ppm, %d s: map error (t - truth) over %d samples: mean %+.1f us, p1 %+.1f, "
               "median %+.1f, p99 %+.1f, min %+.1f, max %+.1f us; bracket width %.0f us, spread %.0f us; "
               "error past unc_us: p99 %+.1f us, early side p1 %+.1f us\n",
               rate, ppm, seconds, nerr, mean / 1000.0, (double)p01 / 1000.0, (double)p50 / 1000.0,
               (double)p99 / 1000.0, (double)lo / 1000.0, (double)hi / 1000.0, (double)st.bracket.width_ns / 1000.0,
               (double)st.bracket.spread_ns / 1000.0, (double)u99 / 1000.0,
               (double)u01 / 1000.0);
        if (getenv("EYE_DEBUG"))
            printf("  fit: anchor %+.1f us from the truth, ns per tick %.9f (truth %.9f), %u points, epoch %u, "
                   "rejected %u, slope %d\n",
                   (double)(st.bracket.t0_ns - truth_of((int64_t)st.bracket.ticks0)) / 1000.0, st.bracket.ns_per_tick,
                   1.0 / (1.0 + F->ppm * 1e-6), st.bracket.points, st.bracket.epoch, st.bracket.rejected,
                   (int)st.bracket.slope);
        /* Every BRACKET pair is late: the reply's whole ms and the
         * bracket's end only delay it. The fit's line lies under every
         * point, so it is late where the points are, and the median error
         * is checked late (pairs stamped at the bracket's start, eye-13,
         * put it 171 to 326 us early). Extrapolated from its hull edge the
         * line can be early: where it is, the newest points lie above it
         * by at least that much, which the fit's spread (the p99 distance
         * above the line, the largest under 100 points) and so each
         * sample's unc_us covers. So the early side of the BRACKET-stamped
         * samples is checked against unc_us, at p1. A fixed 100 us failed on ubuntu-latest (p1
         * -127.8 us, min -130.9 us; bracket width 212 us, spread 491 us)
         * and once under ASan (-109 us). On the Linux desktop, the test on
         * 4 CPUs beside 8 busy threads, 3 of 9 runs had early samples,
         * each from the moment the points spanned 5 s and the slope turned
         * on (5.1 to 5.2 s): at worst early by 76 us at once, then 4.5 us
         * more every 100 ms (a slope 45 ppm off, from points up to 1 ms
         * late), 111.6 us at the end, while unc_us was 982 us. No sample
         * was early past its unc_us; the least margin was 498 us. Without
         * the load (20 CPUs, or beside 40 busy threads) no sample was
         * early in 6 runs. The late side is checked against each
         * sample's own unc_us, which adds the reply's 1 ms quantum while
         * the map has fewer than 8 points: those first 200 ms are a tenth
         * of a 2 s run at 500 Hz, so the p99 of the error lands in them.
         * The error's p99 has a wide bound only, 1 ms or the fit's spread
         * when that is wider, for a map whose unc_us grew with its error.
         * A fixed 600 us or the spread failed on loaded windows-latest
         * runners: p99 702 and 724 us with spreads of 782 us and more, and
         * 733 us with a spread of 380 us. On the Linux desktop (20 CPUs)
         * beside 40 busy threads, in 6 runs, the p99 of the error past
         * unc_us was -1 us at worst; single samples passed their unc_us by
         * up to 427 us, so the check is on the p99, not on each sample.
         * Beside 50 busy loops on 20 CPUs, 12 test_eye at once, the p99
         * passed its bound once (2026-12-21); in 277 runs of each call
         * under that load and more, the largest p99 was 944 us (spread
         * 1213 us) at 1 kHz and 836 us (spread 663 us) at 500 Hz. So the
         * first of 2 runs that passes (test_run_map): a map late on every
         * run (eye-146, p99 30.2 ms) fails both */
        CHECKF(p50 > 0, "%lld", (long long)p50);
        CHECKF(u01 > 0, "%lld (p1 %lld)", (long long)u01, (long long)p01);
        {
            int64_t bound = st.bracket.spread_ns > YRT_MS(1) ? st.bracket.spread_ns : YRT_MS(1);
            if (p99 >= bound && g_map_retry) {
                printf("  the p99 %lld us is past its bound %lld us: the run once more\n", (long long)(p99 / 1000),
                       (long long)(bound / 1000));
                g_map_again = 1;
            } else {
                CHECKF(p99 < bound, "%lld (spread %lld)", (long long)p99, (long long)st.bracket.spread_ns);
            }
        }
        CHECKF(u99 < YRT_US(100), "%lld", (long long)u99);
    }

    /* the newest slot under two readers */
    for (i = 0; i < newest_readers; i++) {
        printf("  newest reader %d: %llu reads, %llu samples, %llu torn, %llu backwards\n", i,
               (unsigned long long)rd[i].reads, (unsigned long long)rd[i].got, (unsigned long long)rd[i].torn,
               (unsigned long long)rd[i].backwards);
        CHECK(rd[i].got > 1000);
        CHECK(rd[i].torn == 0);
        CHECK(rd[i].backwards == 0);
    }
    {
        yeye_sample s;
        memset(&s, 0, sizeof s);
        CHECK(yeye_newest(e, &s));
        CHECK(sample_whole(&s));
        CHECK(s.seq >= out[n - 1].seq);
        CHECK(s.ppd_x == 35.5f && s.ppd_y == 36.5f);
        CHECK(s.unc_us >= 1 && s.unc_us < 2000);
        CHECK(yeye_map_time(e, s.dev_ns) != 0);
        /* the map now against the one that stamped the newest sample: a
         * probe between its arrival and this read refits, and a thread
         * descheduled here sees several. Beside 8 busy threads on 4 CPUs
         * one moved it by 447 us (v0.9.0, a second without probes before
         * it). So the first of up to 20 tries, 2 ms apart, that agrees */
        {
            int k;
            int64_t moved = 0;
            for (k = 0; k < 20; k++) {
                if (k > 0) {
                    sleep_ms(2);
                    CHECK(yeye_newest(e, &s));
                }
                moved = llabs(yeye_map_time(e, s.dev_ns) - s.t);
                if (moved < YRT_US(300)) break;
            }
            CHECKF(moved < YRT_US(300), "%lld ns, %d tries", (long long)moved, k);
        }
    }

    /* events: fixations and saccades, mapped, on the sink */
    for (i = 0; i < nev() && i < SINK_MAX; i++) {
        const yin_event* v = &g_ev[i];
        if (v->kind != YIN_KIND_EYE || v->device != 3 || !(v->flags & YIN_DEVTICKS)) bad_ev++;
        if (v->control == YIN_EYE_FIXATION && v->type == YIN_PRESS) {
            nfix_p++;
            if (v->value != 900.0f) bad_ev++;
        }
        if (v->control == YIN_EYE_FIXATION && v->type == YIN_RELEASE) {
            nfix_r++;
            if (v->value != 901.0f) bad_ev++;
        }
        if (v->control == YIN_EYE_SACCADE && v->type == YIN_PRESS) nsac_p++;
        if (v->control == YIN_EYE_SACCADE && v->type == YIN_RELEASE) {
            nsac_r++;
            if (v->value != 300.0f) bad_ev++;
        }
        /* the fake's gaze is the event's own time: sttime for a start,
         * entime for an end; ticks must be that time */
        if ((v->control == YIN_EYE_FIXATION || v->control == YIN_EYE_SACCADE) &&
            (v->type == YIN_PRESS || v->type == YIN_RELEASE)) {
            int64_t ms = (int64_t)v->ticks / 1000;
            if (v->x != (float)(ms % 1000) || v->y != (float)((ms / 1000) % 1000)) {
                bad_ev++;
                if (getenv("EYE_DEBUG")) printf("  event %d: control %u type %u at %lld ms has x %.0f y %.0f\n", i,
                                                v->control, v->type, (long long)ms, v->x, v->y);
            }
        }
        if (v->type == YIN_SAMPLE) bad_ev++;   /* gaze_events off */
        if (v->type == YIN_PRESS || v->type == YIN_RELEASE) {
            /* the event's own time: sttime for a start, entime for an end */
            int64_t dev = (int64_t)v->ticks * 1000;
            int64_t off = llabs(v->t - truth_of(dev)), past = off - (int64_t)v->unc_us * 1000;
            /* stamped at the arrival, an event is 5 to 30 ms late. A young
             * map's unc_us can pass 2 ms (the widest pair, its spread and
             * the reply's 1 ms quantum): beside 8 busy threads on 4 CPUs
             * one event, the first of a run, passed 2 ms in 2 of 21 runs
             * (2.15 ms late, unc_us 2469). So past 2 ms and its unc_us,
             * past 2 ms with unc_us 4 ms or more, or past 2 ms at a second
             * moment (events within 1 ms are one, as below) */
            if (v->unc_us < 65535 && off > YRT_MS(2)) {
                if (!n_young || llabs(dev - young_dev) > YRT_MS(1)) young_moments++;
                young_dev = dev;
                n_young++;
                if (past > 0 || v->unc_us >= 4000 || young_moments > 1) bad_ev++;
            } else if (v->unc_us < 65535 && past > YRT_US(100)) {
                /* events within 1 ms of each other (the two eyes, an end
                 * and the next start) are one moment of the map */
                if (!n_past_unc || llabs(dev - past_unc_dev) > YRT_MS(1)) past_unc_moments++;
                past_unc_dev = dev;
                n_past_unc++;
                if (past > worst_past_unc) worst_past_unc = past;
            }
            if (getenv("EYE_DEBUG") && v->unc_us < 65535 && past > YRT_US(100))
                printf("  event %d: t - truth %lld ns, unc %u\n", i, (long long)(v->t - truth_of(dev)), v->unc_us);
        }
    }
    CHECKF(bad_ev == 0, "%d", bad_ev);
    /* unc_us is the fits' evidence, not an error bound (ysp/eye.h, TIME):
     * under load the map can be late past it for a moment. Beside 30 busy
     * threads on the Linux desktop (20 CPUs), 3 of 6 runs had one such
     * moment, 2 events (the two eyes) 570 to 860 us late with unc_us 297
     * to 360; macos-latest had 4 events. One moment passes; more fail, as
     * does any event past 2 ms (bad_ev above) */
    if (n_past_unc)
        printf("  events past unc_us + 100 us: %d at %d moment(s), the worst %.0f us past\n", n_past_unc,
               past_unc_moments, (double)worst_past_unc / 1000.0);
    CHECKF(past_unc_moments <= 1, "%d events at %d moments", n_past_unc, past_unc_moments);
    CHECK(nfix_p >= seconds * 3 && nfix_r >= seconds * 3 && nsac_p >= seconds * 3 && nsac_r >= seconds * 3);
    CHECK(st.no_sink == 0);

    rc = yeye_record_stop(e, YRT_S(1));
    CHECK(rc == YEYE_OK);
    CHECK(yeye_record_state(e) == YEYE_RECORD_OFF);
    yeye_close(e);
    CHECK(yeye_state(e) == YEYE_CLOSED);
    CHECK(F->closes == 1);
    CHECK(F->overlap == 0);

    /* the records */
    ring_drain();
    CHECK(count_rec(YEYE_REC_STATE) == 3);   /* opening, running, closed */
    {
        const yrt_event* r = find_rec(YEYE_REC_STATE, 1);
        CHECK(r && r->u.u32[1] == YEYE_RUNNING && r->u.u32[2] == YEYE_WHY_OPENED);
        CHECK(r && r->aux == 3);
        r = find_rec(YEYE_REC_IDENT, 0);
        CHECK(r && r->u.u32[0] == YEYE_BACKEND_EYELINK && r->u.u32[1] == 3);
        r = find_rec(YEYE_REC_MARK, 1);
        CHECK(r && (r->u.u16[18] & YEYE_MARK_PREFIX) && r->u.i32[8] >= 10);
        CHECK(r && r->u.i64[2] != 0);   /* the tracker's time of t */
        r = find_rec(YEYE_REC_COMMAND, 1);
        CHECK(r && r->u.i32[0] == YEYE_ERR_TRACKER);
    }
    CHECK(count_rec(YEYE_REC_RECORD) == 4);   /* starting, on, stopping, off */
    CHECK(count_rec(YEYE_REC_MARK) == 4 + 5);
    CHECK(count_rec(YEYE_REC_CLOCKS) >= seconds - 1);
    CHECK(find_text("model EYELINK CL 6.12"));
    CHECK(find_text("mark future mark"));
    CHECK(find_text("cmd sample_rate"));
    CHECK(find_text("role eye"));
    CHECK(find_text("address 100.1.1.1"));   /* the default, filled in */
    CHECK(check_texts() == (int)e->text_no && e->text_no > 10);
}

/* 2 kHz: the half-ms flag; eyes and track loss: PROXIMITY; the map; gaze
 * events; the SDK clock and its bias against BRACKET. */
static float g_scale = 2.0f;
static int g_map_calls = 0;
static void map2(void* ctx, int eye, float* x, float* y) {
    (void)ctx;
    (void)eye;
    *x = *x * g_scale + 1.0f;
    *y = *y * g_scale + 1.0f;
    g_map_calls++;
}

static void test_variants(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    static yeye_sample out[8192];
    int n, i, half = 0, odd = 0, prox_off = 0, prox_on = 0, gaze = 0, map_ok = 1;
    yeye_stats st;

    reset_all();
    F->rate_hz = 2000;
    F->loss_every = 10;
    F->sdk_bias_us = 300.0;
    F->sdk_jit_us = 20.0;
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    g_nev = 0;
    base_desc(&d);
    d.stream = &g_stream;
    d.sink = sink;
    d.map = map2;
    d.gaze_events = true;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(2500);
    n = yeye_stream_read(&g_stream, out, 8192);
    yeye_stats_get(e, &st);
    CHECK(n > 4000);
    for (i = 1; i < n; i++) {
        const yeye_sample* s = &out[i];
        int64_t ms = s->dev_ns / 1000000;
        if (s->dev_ns - out[i - 1].dev_ns != 500000) odd++;
        if (s->dev_ns % 1000000 == 500000) half++;
        CHECK(s->flags & YEYE_MAPPED);
        if (s->x[0] != (float)(ms % 1000) * 2.0f + 1.0f) map_ok = 0;
        if (!(s->flags & YEYE_RIGHT)) {
            if (s->x[1] == s->x[1]) map_ok = 0;   /* NaN when invalid */
        }
    }
    CHECK(odd == 0);
    CHECKF(half > n / 3, "%d of %d", half, n);
    CHECK(map_ok);
    for (i = 0; i < nev() && i < SINK_MAX; i++) {
        const yin_event* v = &g_ev[i];
        if (v->type == YIN_PROXIMITY) {
            CHECK(v->code == YIN_EYE_RIGHT);
            if (v->value == 0.0f) prox_off++;
            else prox_on++;
        }
        if (v->type == YIN_SAMPLE) {
            gaze++;
            if (v->control != YIN_EYE_GAZE || v->aux != 0.0f) map_ok = 0;
        }
    }
    CHECK(map_ok);
    CHECKF(prox_off > 100 && prox_on > 100 && abs(prox_off - prox_on) <= 1, "%d %d", prox_off, prox_on);
    CHECK(gaze > n);   /* both eyes, most samples */
    /* the SDK's estimate is 300 us ahead: its map puts a device time
     * earlier, so BRACKET minus SDK is about +300 us (BRACKET's own
     * lateness on top) */
    printf("  2 kHz: BRACKET minus SDK %+.1f us (SDK estimate biased +300 us), SDK spread %.1f us\n",
           (double)st.bracket_minus_sdk_ns / 1000.0, (double)st.sdk.spread_ns / 1000.0);
    CHECKF(st.bracket_minus_sdk_ns > YRT_US(200) && st.bracket_minus_sdk_ns < YRT_US(700), "%lld",
           (long long)st.bracket_minus_sdk_ns);
    yeye_close(e);

    /* desc.clock = SDK: t from the SDK fit, flagged */
    reset_all();
    F->rate_hz = 500;
    F->eyes = 0;
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    base_desc(&d);
    d.stream = &g_stream;
    d.clock = YEYE_CLOCK_SDK;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(1000);
    n = yeye_stream_read(&g_stream, out, 8192);
    CHECK(n > 400);
    {
        int sdk = 0, err_ok = 1;
        for (i = 1; i < n; i++) {
            const yeye_sample* s = &out[i];
            if (s->dev_ns - out[i - 1].dev_ns != 2000000) err_ok = 0;
            if (s->flags & YEYE_SDK_TIME) {
                sdk++;
                if (llabs(s->t - truth_of(s->dev_ns)) > YRT_US(50)) err_ok = 0;
            }
            if (s->flags & YEYE_RIGHT) err_ok = 0;
            if (!(s->flags & YEYE_LEFT)) err_ok = 0;
        }
        CHECK(sdk > n / 2);
        CHECK(err_ok);
    }
    {
        yin_source src = yeye_source(e);
        CHECK(strstr(src.note, "SDK") != NULL);
    }
    yeye_close(e);

    /* an SDK estimate that lags the tracker by 0 to 1 ms and never
     * decreases (eyelink.h): the LATE fit takes its least late pairs, so the
     * map stays near the truth, not 0.5 ms late (the mean lag) */
    reset_all();
    F->rate_hz = 500;
    F->sdk_jit_us = 1000.0;
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    base_desc(&d);
    d.stream = &g_stream;
    d.clock = YEYE_CLOCK_SDK;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(2000);
    n = yeye_stream_read(&g_stream, out, 8192);
    {
        double mean = 0.0;
        int m = 0;
        for (i = 0; i < n; i++) {
            if (!(out[i].flags & YEYE_SDK_TIME) || out[i].t < yrt_now_ns() - YRT_S(1)) continue;
            mean += (double)(out[i].t - truth_of(out[i].dev_ns));
            m++;
        }
        mean = m ? mean / m : 1e9;
        printf("  SDK estimate 0 to 1 ms behind: the SDK map %+.1f us from the truth on average (%d samples)\n",
               mean / 1000.0, m);
        CHECK(m > 300);
        CHECKF(fabs(mean) < 200000.0, "%.0f ns", mean);
    }
    yeye_close(e);
    CHECK(F->overlap == 0);
}

/* A map later than the arrival is clamped to it: an SDK estimate 500 ms
 * behind the tracker, stamping. And the tracker's 32-bit ms clock wrapping
 * (a Host PC up 49.7 days) during a run. */
static void test_clamp_and_wrap(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    static yeye_sample out[4096];
    static int64_t clamp_dt[4096];
    yeye_stats st;
    int n, i, late = 0, gaps = 0, wrapped = 0, off = 0, worst_i = -1;
    int64_t worst = INT64_MIN;
    reset_all();
    /* far past the reader's latency: a clamped sample is stamped at its
     * arrival, an unclamped one 500 ms late, and the bound below between
     * them leaves the reader stalls of a loaded runner out of the check
     * (a sanitizers runner stamped 1 of 600 more than 2 ms late, when the
     * bias was 3 ms and the bound 2 ms; 30 busy loops beside 12 runs on 20
     * CPUs, 2026-12-21, more than 25 ms late, when the bias was 50 ms) */
    F->sdk_bias_us = -500000.0;
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    base_desc(&d);
    d.stream = &g_stream;
    d.clock = YEYE_CLOCK_SDK;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(600);
    n = yeye_stream_read(&g_stream, out, 4096);
    yeye_stats_get(e, &st);
    CHECK(n > 300);
    CHECK(st.clamped > (uint64_t)n / 2);
    for (i = 0; i < n; i++) {
        int64_t d_t = out[i].t - truth_of(out[i].dev_ns);
        if (d_t > YRT_MS(250)) late++;
        if (d_t > worst) { worst = d_t; worst_i = i; }
        if (i < 4096) clamp_dt[i] = d_t;
    }
    qsort(clamp_dt, (size_t)(n < 4096 ? n : 4096), sizeof clamp_dt[0], cmp_i64);
    printf("  SDK map 500 ms late: %d clamped to the arrival, %d read, after the truth: median %.3f ms, p90 %.3f, "
           "the latest %.3f (sample %d)\n", (int)st.clamped, n, (double)clamp_dt[n / 2] / 1e6,
           (double)clamp_dt[n * 9 / 10] / 1e6, (double)worst / 1e6, worst_i);
    CHECKF(late == 0, "%d of %d samples stamped after they arrived", late, n);
    /* where the clamp lands: at the arrival, the reader's latency after
     * the truth. The median, which a loaded runner's stalls do not move
     * (the latest is 0.9 ms idle and 17.6 ms beside 40 busy loops) */
    CHECKF(n > 0 && clamp_dt[n / 2] < YRT_MS(5), "the median %.3f ms after the truth", (double)clamp_dt[n / 2] / 1e6);
    yeye_close(e);

    /* 2^32 ms less 0.7 s: the tracker's ms wraps about 0.6 s into the
     * recording */
    reset_all();
    F->rate_hz = 500;
    F->offset_us = (4294967296.0 - 700.0) * 1000.0;
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    base_desc(&d);
    d.stream = &g_stream;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(1500);
    n = yeye_stream_read(&g_stream, out, 4096);
    CHECK(n > 600);
    for (i = 1; i < n; i++) {
        if (out[i].dev_ns - out[i - 1].dev_ns != 2000000) gaps++;
        if (out[i].dev_ns >= (int64_t)4294967296 * 1000000) wrapped++;
        if (!(out[i].flags & YEYE_HOST_TIME) && llabs(out[i].t - truth_of(out[i].dev_ns)) > YRT_MS(1)) off++;
    }
    CHECKF(gaps == 0, "%d", gaps);
    CHECK(wrapped > 100);
    /* up to 1 %: one sample in 750 was 1 ms off on a windows-latest runner,
     * where a probe that waits on a preempted thread skews the map */
    CHECKF(off * 100 <= n, "%d of %d", off, n);
    CHECK(yeye_state(e) == YEYE_RUNNING);
    yeye_close(e);
    CHECK(F->overlap == 0);
}

/* LOST and the reconnect; SILENT; a refused link; the dummy mode. */
static void test_lifecycle(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    static yeye_sample out[4096];
    int n, i, bad = 0;
    reset_all();
    ring_open();
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    base_desc(&d);
    d.ring = &g_ring;
    d.stream = &g_stream;
    d.silent_ns = YRT_MS(200);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(300);
    FAKE_ST(&F->link_down, 1);
    CHECK(wait_state(e, YEYE_LOST, 500));
    CHECK(yeye_record_state(e) == YEYE_RECORD_OFF);
    CHECK(yeye_record_start(e, YRT_MS(200)) == YEYE_ERR_STATE);
    /* the Host PC restarted: its clock is 5 s behind the old one */
    F->offset_us -= 5e6;
    sleep_ms(300);
    CHECK(yeye_state(e) == YEYE_LOST);   /* retries fail while down */
    while (yeye_stream_read(&g_stream, out, 4096) > 0) {}
    FAKE_ST(&F->link_down, 0);
    CHECK(wait_state(e, YEYE_RUNNING, 1000));
    yeye_stats_get(e, &st);
    CHECK(st.opens == 2);
    CHECK(F->opens >= 2);
    CHECK(wait_bracket(e, 2, 500));
    /* the caller restarts the recording */
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(200);
    /* the new clock's samples map on the new clock from the first one */
    n = yeye_stream_read(&g_stream, out, 4096);
    CHECK(n > 100);
    for (i = 0; i < n; i++) {
        int64_t err = out[i].t - truth_of(out[i].dev_ns);
        if (err < -YRT_US(200) || err > YRT_MS(2)) bad++;
    }
    CHECKF(bad == 0, "%d of %d samples off the new clock", bad, n);
    /* recording, no samples: SILENT */
    FAKE_ST(&F->quiet, 1);
    CHECK(wait_state(e, YEYE_LOST, 1000));
    FAKE_ST(&F->quiet, 0);
    CHECK(wait_state(e, YEYE_RUNNING, 1000));
    yeye_close(e);
    ring_drain();
    {
        int lost_disc = 0, lost_silent = 0;
        for (i = 0; i < g_nrec; i++) {
            const yrt_event* r = &g_rec[i];
            if (r->source != YRT_SRC_EYE || r->kind != YEYE_REC_STATE || r->u.u32[1] != YEYE_LOST) continue;
            if (r->u.u32[2] == YEYE_WHY_DISCONNECTED) lost_disc++;
            if (r->u.u32[2] == YEYE_WHY_SILENT) lost_silent++;
        }
        CHECK(lost_disc == 1);
        CHECK(lost_silent == 1);
        CHECK(count_rec(YEYE_REC_GAP) == 2);
        CHECK(count_rec(YEYE_REC_IDENT) == 3);
        {
            const yrt_event* g = find_rec(YEYE_REC_GAP, 0);
            CHECK(g && g->u.i64[1] - g->u.i64[0] >= YRT_MS(250));
        }
        {
            const yrt_event* r = find_rec(YEYE_REC_RECORD, 2);   /* on -> off by the loss */
            CHECK(r && r->u.u32[1] == YEYE_RECORD_OFF && r->u.u32[2] == YEYE_WHY_LOST);
        }
    }

    /* the link version: FAILED, no retry */
    reset_all();
    F->wrong_link = 1;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(1)) == YEYE_ERR_STATE);
    CHECK(yeye_state(e) == YEYE_FAILED);
    CHECKF(strstr(yeye_error(e), "link version") != NULL, "%s", yeye_error(e));
    sleep_ms(250);
    CHECK(F->opens == 0);   /* the fake counts only successful opens */
    yeye_close(e);

    /* an open that times out: OPENING, retried */
    reset_all();
    FAKE_ST(&F->link_down, 1);
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_MS(250)) == YEYE_ERR_TIMEOUT);
    CHECK(yeye_state(e) == YEYE_OPENING);
    FAKE_ST(&F->link_down, 0);
    CHECK(yeye_wait_running(e, YRT_S(1)) == YEYE_RUNNING);
    yeye_close(e);

    /* a tracker that never answers a time request: a probe a second, the
     * SDK map stamps */
    reset_all();
    F->reply_never = 1;
    CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
    base_desc(&d);
    d.stream = &g_stream;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(1300);
    yeye_stats_get(e, &st);
    CHECKF(st.probe_timeouts >= 1 && st.probe_timeouts <= 3, "%llu", (unsigned long long)st.probe_timeouts);
    CHECK(!st.bracket.ready && st.sdk.ready);
    {
        static yeye_sample buf[2048];
        int k, m = yeye_stream_read(&g_stream, buf, 2048), sdk = 0;
        for (k = 0; k < m; k++)
            if (buf[k].flags & YEYE_SDK_TIME) sdk++;
        CHECKF(m > 1000 && sdk > m / 2, "%d samples, %d by the SDK map", m, sdk);
    }
    yeye_close(e);

    /* a reader preempted past the 5 ms spin while the reply came (the fake
     * stalls 6 ms in a read that finds no reply): no timeout, a probe each
     * probe_ns, each pair refused as too wide. Until v0.10.0 each such
     * probe was a timeout and stopped BRACKET probes for a second: beside 8
     * busy threads on 4 CPUs, up to 5 timeouts in a 6 s run, and the map's
     * checks above failed */
    reset_all();
    F->read_stall_ms = 6;
    F->reply_wide_pct = 100;   /* every reply 4 ms: a reader preempted past a
                                * 0.45 ms reply would get a narrow pair */
    F->reply_wide_us = 4000;
    ring_open();
    base_desc(&d);
    d.ring = &g_ring;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    {
        /* 20 refused pairs in a row, then the timeout's second of back-off
         * (v0.10.0): no 21st request within 400 ms after the 20th, where
         * an unbounded spin made one every 20 to 30 ms */
        int64_t end = yrt_now_ns() + YRT_S(3);
        do {
            sleep_ms(1);
            yeye_stats_get(e, &st);
        } while (st.probes < 20 && yrt_now_ns() < end);
        sleep_ms(400);
        yeye_stats_get(e, &st);
    }
    CHECKF(st.probe_timeouts == 0 && st.probes == 20 && st.probe_backoffs == 1,
           "%llu timeouts, %llu probes, %llu back-offs", (unsigned long long)st.probe_timeouts,
           (unsigned long long)st.probes, (unsigned long long)st.probe_backoffs);
    CHECKF(st.bracket.rejected == 20 && !st.bracket.ready, "%u rejected", st.bracket.rejected);
    yeye_close(e);
    ring_drain();
    CHECK(find_text("probe time replies wider than"));

    /* the TEXT record's numbers: replies 2.5 to 4.5 ms after the request,
     * all wider than the 2 ms default and inside the 5 ms spin. The
     * narrowest is the least of the fake's own widths of the 20 (request
     * to the read that took the reply), plus the probe's clock reads around
     * those calls: within 0.01 ms in 4 runs, quiet and loaded; 1 ms allows
     * a preemption in those reads at that one reply. Not a fixed bound:
     * beside 8 busy threads on 4 CPUs the reader was preempted in nearly
     * every spin, and the narrowest of 20 was 4.1 to 8.5 ms in 8 runs. The
     * widest (eye-124) is past it by the spread of the 20, about 2 ms; 1 ms
     * or less in about 4 in 10^5 */
    reset_all();
    F->reply_min_us = 2500;
    F->reply_jit_us = 2000;
    ring_open();
    base_desc(&d);
    d.ring = &g_ring;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    {
        int64_t end = yrt_now_ns() + YRT_S(3);
        char text[512];
        const char* p;
        double narrowest = -1.0, fake_min = 1e9;
        int k, ns;
        do {
            sleep_ms(1);
            yeye_stats_get(e, &st);
        } while (st.probe_backoffs < 1 && yrt_now_ns() < end);
        yeye_close(e);
        ring_drain();
        join_text("probe", text, sizeof text);
        CHECKF(st.probe_backoffs == 1 && st.probe_timeouts == 0, "%llu back-offs, %llu timeouts",
               (unsigned long long)st.probe_backoffs, (unsigned long long)st.probe_timeouts);
        CHECKF(strstr(text, "wider than desc.max_width_ns (2.00 ms) 20 in a row, the narrowest ") != NULL, "%s", text);
        p = strstr(text, "the narrowest ");
        if (p && sscanf(p + 14, "%lf ms", &narrowest) != 1) narrowest = -1.0;
        ns = FAKE_LD(&F->n_served);
        for (k = 0; k < ns && k < 20; k++)
            if ((double)F->served_ns[k] / 1e6 < fake_min) fake_min = (double)F->served_ns[k] / 1e6;
        if (getenv("EYE_DEBUG")) printf("  pause record: the narrowest %.2f ms, the fake's %.3f ms\n", narrowest, fake_min);
        CHECKF(ns >= 20 && p && strstr(p, " ms: the next request in 1 s") && narrowest >= 2.5 &&
                   narrowest >= fake_min - 0.006 && narrowest <= fake_min + 1.0,
               "%d served, the fake's narrowest %.3f ms; %s", ns, fake_min, text);
    }

    /* half the replies too wide: runs of 5 are common, so a back-off
     * after 5 kept 10 of 17 usable pairs a second (docs/eye.md); a run of
     * 20 in the 2 s here has a chance of about 4 in 10^5. A count that
     * a narrow pair does not end backs off after about 1 s (eye-122) */
    reset_all();
    F->reply_wide_pct = 50;
    F->reply_wide_us = 4000;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    sleep_ms(2000);
    yeye_stats_get(e, &st);
    CHECKF(st.probe_backoffs == 0 && st.bracket.pairs - st.bracket.rejected >= 10,
           "%llu back-offs, %u of %u pairs taken", (unsigned long long)st.probe_backoffs,
           st.bracket.pairs - st.bracket.rejected, st.bracket.pairs);
    yeye_close(e);

    /* the simulation: RUNNING, no time replies, no samples, never SILENT */
    reset_all();
    base_desc(&d);
    d.dummy = true;
    d.silent_ns = YRT_MS(100);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(1)) == YEYE_RUNNING);
    {
        yeye_info info;
        yeye_info_get(e, &info);
        CHECK(info.dummy);
        CHECK(strcmp(info.model, "simulation") == 0);
    }
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(400);
    CHECK(yeye_state(e) == YEYE_RUNNING);
    yeye_stats_get(e, &st);
    CHECK(st.samples == 0);
    CHECK(st.probes == 0);   /* no tracker clock to probe */
    CHECK(!st.bracket.ready);
    CHECK(yeye_mark(e, "dummy mark", 0) > 0);
    {
        /* sent at the reader's next step: a loaded runner can hold the
         * reader off past a fixed 20 ms */
        int64_t give_up = yrt_now_ns() + YRT_S(2);
        do {
            sleep_ms(1);
            yeye_stats_get(e, &st);
        } while (st.marks == 0 && yrt_now_ns() < give_up);
    }
    CHECK(st.marks == 1);
    yeye_close(e);
    CHECK(F->overlap == 0);
}

/* Close while recording with a file open; files; queued marks on close. */
static void test_close_and_files(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    char path[512];
    int64_t got;
    FILE* fp;
    reset_all();
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_file_open(e, "toolongname", YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_file_open(e, "_ab", YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_file_open(e, "ab.txt", YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_file_open(e, "s01_b2.edf", YRT_S(1)) == YEYE_OK);
    CHECK(strcmp(F->file_name, "s01_b2.edf") == 0);
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    sleep_ms(100);
    /* the file is open on the tracker: no receive */
    snprintf(path, sizeof path, "eye_test_%d.edf", (int)(yrt_now_ns() % 100000));
    CHECK(yeye_file_receive(e, "", path, 0) == YEYE_ERR_ARG);
    CHECK(yeye_file_receive(e, "", path, YRT_S(1)) == YEYE_ERR_TRACKER);
    /* a mark queued for later than close: dropped; one for now: sent */
    CHECK(yeye_mark(e, "last words", 0) > 0);
    CHECK(yeye_mark(e, "too late", yrt_now_ns() + YRT_S(10)) > 0);
    yeye_close(e);
    CHECK(F->data_stops == 1);
    CHECK(F->file_closes == 1);
    CHECK(F->closes == 1);
    CHECK(!F->connected);
    CHECK(nmsgs() >= 2 && msg_is(F->msgs[nmsgs() - 1].text, "last words", NULL));

    /* manual mode: close sends what the queue holds and is due */
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    {
        int before = nmsgs();
        CHECK(yeye_mark(e, "closing words", 0) > 0);
        yeye_close(e);
        CHECK(nmsgs() == before + 1 && msg_is(F->msgs[before].text, "closing words", NULL));
    }

    /* a ring of 64 the consumer does not read: the oldest 64 kept, the rest
     * refused and counted, one DROP record */
    {
        static unsigned char small_mem[YEYE_STREAM_BYTES(64)];
        static yeye_stream small;
        yeye_sample buf[128];
        yeye_stats st;
        int n, i, consecutive = 1;
        reset_all();
        ring_open();
        CHECK(yeye_stream_init(&small, small_mem, sizeof small_mem) == 0);
        CHECK(yeye_stream_capacity(&small) == 64);
        base_desc(&d);
        d.stream = &small;
        d.ring = &g_ring;
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
        CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
        sleep_ms(250);
        n = yeye_stream_read(&small, buf, 128);
        CHECK(n == 64);
        for (i = 1; i < n; i++)
            if (buf[i].seq != buf[i - 1].seq + 1) consecutive = 0;
        CHECK(consecutive);
        CHECK(n > 0 && buf[0].seq == 1);
        /* compared after close: the reader puts samples until it is joined,
         * so two counts taken while it runs can differ by one */
        yeye_close(e);
        yeye_stats_get(e, &st);
        CHECKF(st.dropped > 100 && st.dropped == yeye_stream_dropped(&small), "%llu", (unsigned long long)st.dropped);
        ring_drain();
        CHECK(count_rec(YEYE_REC_DROP) == 1);
    }

    /* receive after close_data_file */
    reset_all();
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_file_open(e, "s01", YRT_S(1)) == YEYE_OK);
    CHECK(yeye_file_close(e, YRT_S(1)) == YEYE_OK);
    got = yeye_file_receive(e, "", path, YRT_S(2));
    CHECKF(got == 4096, "%lld", (long long)got);
    fp = fopen(path, "rb");
    CHECK(fp != NULL);
    if (fp) {
        long sz;
        fseek(fp, 0, SEEK_END);
        sz = ftell(fp);
        fclose(fp);
        CHECK(sz == 4096);
        remove(path);
    }
    yeye_close(e);
    CHECK(F->file_closes == 1);   /* closed already: close does not again */
    CHECK(F->overlap == 0);
}

/* Calibration, validation and a drift check, the caller drawing and
 * accepting; the result kept or discarded; a stop; a busy request in manual
 * mode. */
static int cal_ended(int st) {
    return st == YEYE_CAL_RESULT || st == YEYE_CAL_DONE || st == YEYE_CAL_FAILED || st == YEYE_CAL_ABORTED;
}

/* v0.6.0: run_cal gives each target's onset (the poll's time) to
 * yeye_cal_shown() when set */
static int g_cal_shown;

static void run_cal(yeye_tracker* e, int what, float x, float y, int accept_all, yeye_cal* res, int* targets) {
    int64_t end = yrt_now_ns() + YRT_S(3);
    uint32_t seen = 0;
    *targets = 0;
    CHECK(yeye_cal_start(e, what, x, y) == YEYE_OK);
    for (;;) {
        yeye_cal c;
        CHECK(yeye_cal_poll(e, &c) == YEYE_OK);
        if (cal_ended(c.state)) {
            *res = c;
            return;
        }
        if (c.visible && c.target_seq != seen) {
            seen = c.target_seq;
            (*targets)++;
            res->x = c.x;
            res->y = c.y;
            if (g_cal_shown) CHECK(yeye_cal_shown(e, c.target_seq, yrt_now_ns()) == YEYE_OK);
            if (accept_all || *targets < 2) CHECK(yeye_cal_accept(e) == YEYE_OK);
            else {
                CHECK(yeye_cal_stop(e) == YEYE_OK);
            }
        }
        if (yrt_now_ns() > end) {
            *res = c;
            printf("  calibration timed out in state %d\n", c.state);
            return;
        }
        sleep_ms(2);
    }
}

/* The calibration's state once it is no longer `from`, within 1 s. */
static int cal_next(yeye_tracker* e, int from, yeye_cal* c) {
    int64_t end = yrt_now_ns() + YRT_S(1);
    for (;;) {
        CHECK(yeye_cal_poll(e, c) == YEYE_OK);
        if (c->state != from || yrt_now_ns() > end) return c->state;
        sleep_ms(1);
    }
}

static const yrt_event* find_cal(int what, int state) {
    int i;
    for (i = 0; i < g_nrec; i++) {
        const yrt_event* r = &g_rec[i];
        if (r->source == YRT_SRC_EYE && r->kind == YEYE_REC_CAL && r->u.i32[0] == what && r->u.i32[4] == state) return r;
    }
    return NULL;
}

static void test_cal(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_cal r, c;
    int targets = 0;
    reset_all();
    ring_open();
    base_desc(&d);
    d.ring = &g_ring;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_cal_start(e, 9, 0, 0) == YEYE_ERR_ARG);
    memset(&r, 0, sizeof r);
    /* the procedure's end is a RESULT, not yet in use: the caller keeps it.
     * The targets' onsets go to the record only (v0.6.0) */
    g_cal_shown = 1;
    run_cal(e, YEYE_CAL_CALIBRATE, 0, 0, 1, &r, &targets);
    g_cal_shown = 0;
    CHECKF(r.state == YEYE_CAL_RESULT, "%d", r.state);
    CHECK(r.result == 0);
    CHECK(targets == 5);
    CHECK(F->accepts == 5);
    CHECK(F->cal_applied == 0 && F->cal_discards == 0);
    CHECK(yeye_cal_accept(e) == YEYE_OK);
    CHECKF(cal_next(e, YEYE_CAL_RESULT, &c) == YEYE_CAL_DONE, "%d", c.state);
    CHECK(c.result == 0);
    CHECK(F->cal_applied == 1 && F->cal_discards == 0);
    /* a validation discarded: its numbers stay, the tracker got Escape */
    run_cal(e, YEYE_CAL_VALIDATE, 0, 0, 1, &r, &targets);
    CHECKF(r.state == YEYE_CAL_RESULT, "%d", r.state);
    CHECK(targets == 5);
    CHECKF(fabsf(r.err_mean - 0.35f) < 1e-6f && fabsf(r.err_max - 0.81f) < 1e-6f, "%f %f", r.err_mean, r.err_max);
    CHECK(yeye_cal_stop(e) == YEYE_OK);
    CHECKF(cal_next(e, YEYE_CAL_RESULT, &c) == YEYE_CAL_ABORTED, "%d", c.state);
    CHECK(c.result == 0 && fabsf(c.err_mean - 0.35f) < 1e-6f);
    CHECK(F->cal_applied == 1 && F->cal_discards == 1 && F->cal_left == 0);
    g_scale = 0.5f;
    yeye_close(e);
    /* the drift check, through a map: applied only when kept */
    base_desc(&d);
    d.ring = &g_ring;
    d.map = map2;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    run_cal(e, YEYE_CAL_DRIFT, 960, 540, 1, &r, &targets);
    CHECKF(r.state == YEYE_CAL_RESULT, "%d", r.state);
    CHECK(targets == 1);
    CHECK(r.x == 481.0f && r.y == 271.0f);
    CHECK(fabsf(r.err_mean - 0.11f) < 1e-6f);
    CHECK(F->applies == 0);
    CHECK(yeye_cal_accept(e) == YEYE_OK);
    CHECKF(cal_next(e, YEYE_CAL_RESULT, &c) == YEYE_CAL_DONE, "%d", c.state);
    CHECK(F->applies == 1);
    /* stopped at the second target */
    run_cal(e, YEYE_CAL_CALIBRATE, 0, 0, 0, &r, &targets);
    CHECK(r.state == YEYE_CAL_ABORTED);
    CHECK(r.result == 27);
    CHECK(targets == 2);
    CHECK(F->aborts >= 1);
    CHECK(yeye_cal_key(e, 0) == YEYE_ERR_ARG);
    CHECK(yeye_cal_key(e, 27) == YEYE_OK);
    yeye_close(e);
    g_scale = 2.0f;
    ring_drain();
    /* RESULT and DONE, RESULT and ABORTED, RESULT and DONE, ABORTED */
    CHECKF(count_rec(YEYE_REC_CAL) == 7, "%d", count_rec(YEYE_REC_CAL));
    {
        const yrt_event* v = find_cal(YEYE_CAL_VALIDATE, YEYE_CAL_RESULT);
        CHECK(v && v->u.i32[1] == 0 && fabsf(v->u.f32[2] - 0.35f) < 1e-6f);
        CHECK(find_cal(YEYE_CAL_VALIDATE, YEYE_CAL_ABORTED) != NULL);
        CHECK(find_cal(YEYE_CAL_CALIBRATE, YEYE_CAL_DONE) != NULL);
        CHECK(find_cal(YEYE_CAL_DRIFT, YEYE_CAL_DONE) != NULL);
    }
    /* v0.6.0: a CAL_TARGET record per target: 5, 5, the drift check's 1,
     * and 2 of the stopped calibration (the second cut); no window on
     * EyeLink, the onset where one was given, the drift target through
     * desc.map */
    CHECKF(count_rec(YEYE_REC_CAL_TARGET) == 13, "%d", count_rec(YEYE_REC_CAL_TARGET));
    {
        int i, k = 0;
        for (i = 0; i < g_nrec; i++) {
            const yrt_event* t = &g_rec[i];
            uint32_t fl, what;
            if (t->source != YRT_SRC_EYE || t->kind != YEYE_REC_CAL_TARGET) continue;
            fl = t->u.u16[19] & 0x0fffu;
            what = (uint32_t)t->u.u16[19] >> 12;
            CHECK(t->u.i64[1] == 0 && t->u.i64[2] == 0 && t->u.u16[18] == 0);
            if (k < 5) CHECK(what == YEYE_CAL_CALIBRATE && t->u.u32[8] == (uint32_t)k + 1 &&
                             fl == (YEYE_TGT_SHOWN | YEYE_TGT_ACCEPTED) && t->u.i64[0] > 0 && t->u.i64[0] <= t->t_ns);
            else if (k < 10) CHECK(what == YEYE_CAL_VALIDATE && t->u.u32[8] == (uint32_t)k - 4 && fl == YEYE_TGT_ACCEPTED &&
                                   t->u.i64[0] == 0);
            else if (k == 10) CHECK(what == YEYE_CAL_DRIFT && fl == YEYE_TGT_ACCEPTED && t->u.f32[6] == 481.0f &&
                                    t->u.f32[7] == 271.0f);
            else if (k == 11) CHECK(what == YEYE_CAL_CALIBRATE && t->u.u32[8] == 1u && fl == YEYE_TGT_ACCEPTED);
            else CHECK(what == YEYE_CAL_CALIBRATE && t->u.u32[8] == 2u && fl == YEYE_TGT_CUT);
            k++;
        }
    }
    CHECK(find_text("cal LEFT GOOD ERROR"));

    /* manual mode: one request at a time */
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_record_start(e, 0) == YEYE_OK);
    CHECK(yeye_command(e, "x = 1", NULL, 0, 0) == YEYE_ERR_BUSY);
    CHECK(wait_state(e, YEYE_RUNNING, 10));
    {
        int64_t end = yrt_now_ns() + YRT_S(1);
        while (yeye_record_state(e) != YEYE_RECORD_ON && yrt_now_ns() < end) { (void)yeye_poll(e); sleep_ms(1); }
    }
    CHECK(yeye_record_state(e) == YEYE_RECORD_ON);
    CHECK(yeye_command(e, "x = 1", NULL, 0, YRT_S(1)) == YEYE_OK);
    {
        yeye_stats st;
        int k;
        for (k = 0; k < 100; k++) { (void)yeye_poll(e); sleep_ms(1); }
        yeye_stats_get(e, &st);
        CHECK(st.samples > 50);
    }
    yeye_close(e);
    CHECK(F->overlap == 0);
}

/* yeye_cal_start() against the reader's publish: right after a start, a
 * poll shows that start (STARTING or later, its `what`), never the last
 * procedure's end. The reader's clock sleeps 200 us a read, so each of its
 * steps has a window of that width between its look at the request slot
 * and its publish; starts land in it at random. The clock steps 100 ns, as
 * Windows' does: two quick reads match, and a wait that took two equal
 * reads for a clock that does not move gave up at once (the open's wait
 * and a command's, before v0.4.3; MinGW and MSVC in CI). */
static volatile int g_slow_reader = 0;   /* the reader's sleep a read, us */
#if defined(_WIN32)
static DWORD g_main_tid;
static int on_main(void) { return GetCurrentThreadId() == g_main_tid; }
#else
static pthread_t g_main_th;
static int on_main(void) { return pthread_equal(pthread_self(), g_main_th); }
#endif
static int64_t slow_now(void* ctx) {
    (void)ctx;
    int us = FAKE_LD(&g_slow_reader);
    if (us && !on_main()) (void)yrt_sleep_ns(YRT_US(us));
    return yrt_now_ns() / 100 * 100;
}

/* A caller stalled in its clock read while the reader answers its
 * request: the answer, not a TIMEOUT. Until v0.10.0 the wait read the clock
 * after its look at the request slot, in the lock: stalled there, it held
 * the reader off the slot and reported a command the tracker did as a
 * TIMEOUT. desc.now sleeps 200 ms in the main thread's third read after
 * g_stall_reads is set (30 ms until 2026-12-21: beside 50 busy loops on
 * 20 CPUs the reader had not answered in it once in 12 runs): the first
 * sets the wait's end, the second comes before the first look, and the
 * third is the one the old order made after a look (eye-121). The wait
 * is 10 ms and the fake answers a command in 1 ms; a caller preempted for
 * that 1 ms sees the answer before the stall, so the command repeats until
 * the stall happens. */
static volatile int g_stall_reads = -1;   /* main-thread reads before the stall; -1 off */
static volatile int g_stall_ms = 200;
static int64_t stall_now(void* ctx) {
    (void)ctx;
    if (on_main() && g_stall_reads >= 0 && g_stall_reads-- == 0) sleep_ms(g_stall_ms);
    return yrt_now_ns();
}

static void test_wait_stall(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    char reply[128];
    int rc, it;
    reset_all();
    base_desc(&d);
    d.now = stall_now;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    for (it = 0; it < 5; it++) {
        g_stall_reads = 2;
        rc = yeye_command(e, "sample_rate = 500", reply, sizeof reply, YRT_MS(10));
        CHECKF(rc == YEYE_OK && strcmp(reply, "ok sample_rate = 500") == 0, "%d %s", rc, reply);
        if (rc != YEYE_OK || g_stall_reads == -1) break;
    }
    CHECKF(g_stall_reads == -1, "no stall in %d commands", it);
    g_stall_reads = -1;
    yeye_close(e);

    /* yeye_wait_running() the same way: the connect blocks 15 ms in the
     * open and ends in the caller's 300 ms stall, past the 10 ms wait:
     * RUNNING, not a TIMEOUT (eye-123). A caller preempted for those
     * 15 ms sees RUNNING before the stall, so the open repeats. The stall
     * is disarmed before the close, which reads desc.now too (its STATE
     * record) and would take it. */
    {
        int hit = 0;
        for (it = 0; it < 3 && !hit; it++) {
            reset_all();
            F->open_block_ms = 15;
            g_stall_ms = 300;
            CHECK(yeye_open(e, &d));
            g_stall_reads = 2;
            rc = yeye_wait_running(e, YRT_MS(10));
            hit = g_stall_reads == -1;
            g_stall_reads = -1;
            CHECKF(rc == YEYE_RUNNING, "%d: %s", rc, yeye_error(e));
            yeye_close(e);
            if (rc != YEYE_RUNNING) break;
        }
        CHECKF(hit || rc != YEYE_RUNNING, "no stall in %d opens", it);
    }
    g_stall_ms = 200;
}

/* v0.12.1: yeye_newest() reads its clock before its look at the slot.
 * Until v0.12.0 it looked, then read the clock, and gave up past 50 us: a
 * caller stalled between the two gave up on a write that ended in the
 * stall. The slot shows a write in progress (an odd count); the reader
 * stalls 1 ms before its second clock read, the one that finds the 50 us
 * gone, and the write ends in the stall (eye-143). A write that does not
 * end: false. */
static yeye_tracker* g_nn_e;
static int g_nn_calls, g_nn_finish;
static yeye_sample g_nn_new;
static void newest_stall(void) {
    if (!g_nn_e || ++g_nn_calls != 2) return;
    if (g_nn_finish) {
        uint64_t w[8];
        uint32_t s = yeye__ld(&g_nn_e->nseq);
        int i;
        memcpy(w, &g_nn_new, sizeof w);
        for (i = 0; i < 8; i++) yeye__st64r(&g_nn_e->nw[i], w[i]);
        yeye__st(&g_nn_e->nseq, s + 1u);
    }
    (void)yrt_real_sleep_until(yrt_real_ns() + YRT_MS(1), 0);
}

static int g_nc_copies = -1;
static void newest_copy(void) {
    if (!g_nn_e || g_nc_copies < 0 || g_nc_copies >= 10000) return;
    g_nc_copies++;
    yeye__st(&g_nn_e->nseq, yeye__ld(&g_nn_e->nseq) + 2u);
}

static void test_newest_stall(void) {
    static yeye_tracker t;
    yeye_sample a, out;
    bool ok;
    memset(&t, 0, sizeof t);
    memset(&a, 0, sizeof a);
    a.t = 111;
    yeye__newest_put(&t, &a);
    CHECK(yeye_newest(&t, &out) && out.t == 111);
    memset(&g_nn_new, 0, sizeof g_nn_new);
    g_nn_new.t = 222;
    yeye__st(&t.nseq, yeye__ld(&t.nseq) + 1u);   /* a write in progress */
    g_nn_calls = 0;
    g_nn_finish = 1;
    g_nn_e = &t;
    ok = yeye_newest(&t, &out);
    g_nn_e = NULL;
    CHECKF(g_nn_calls == 2 && ok && out.t == 222, "%d clock reads, %s, t %lld", g_nn_calls, ok ? "a sample" : "none",
           (long long)out.t);
    yeye__st(&t.nseq, yeye__ld(&t.nseq) + 1u);
    g_nn_calls = 0;
    g_nn_finish = 0;
    g_nn_e = &t;
    ok = yeye_newest(&t, &out);
    g_nn_e = NULL;
    CHECK(g_nn_calls == 2 && !ok);
    /* a whole write during each copy, the late copy too: the late look
     * decides, false. Past 10000 copies the writes stop, so a reader that
     * goes on after a late look returns the sample (eye-145) */
    yeye__st(&t.nseq, yeye__ld(&t.nseq) + 1u);   /* the write ends */
    g_nn_calls = 0;
    g_nn_finish = 0;
    g_nc_copies = 0;
    g_nn_e = &t;
    ok = yeye_newest(&t, &out);
    g_nn_e = NULL;
    CHECKF(g_nn_calls == 2 && !ok && g_nc_copies == 128, "%d clock reads, %s, %d copies", g_nn_calls,
           ok ? "a sample" : "none", g_nc_copies);
    g_nc_copies = -1;
    printf("  the newest slot: a write that ends in the clock read's stall is read: ok\n");
}

/* v0.12.1: SILENT from the clock read before the reader's read. Until
 * v0.12.0 the step read the clock after the read: a reader stalled between
 * an empty read and that clock read, while the tracker sent, made it LOST.
 * Manual mode; the fake records, then goes quiet. desc.now's first read
 * after the fake's next empty read (the reader's own, after its read) jumps
 * 500 ms, past silent_ns, and the fake sends again from then (eye-144). The
 * poll stays RUNNING, and the next one takes the samples; a fake that stays
 * quiet still ends LOST. */
static volatile int g_sj_arm;
static int g_sj_empty;
static int64_t g_sj_skew;
static int64_t silent_jump_now(void* ctx) {
    (void)ctx;
    if (g_sj_arm && FAKE_LD(&F->n_empty) != g_sj_empty) {
        g_sj_arm = 0;
        g_sj_skew += YRT_MS(500);
        FAKE_ST(&F->quiet, 0);
    }
    return yrt_now_ns() + g_sj_skew;
}

static void test_silent_stall(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st0, st1;
    int s, i;
    reset_all();
    base_desc(&d);
    d.manual = true;
    d.now = silent_jump_now;
    d.silent_ns = YRT_MS(200);
    g_sj_arm = 0;
    g_sj_skew = 0;
    CHECK(yeye_open(e, &d));
    CHECK(wait_state(e, YEYE_RUNNING, 2000));
    CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
    for (i = 0; i < 20; i++) { (void)yeye_poll(e); sleep_ms(1); }
    FAKE_ST(&F->quiet, 1);
    for (i = 0; i < 5; i++) { (void)yeye_poll(e); sleep_ms(1); }
    yeye_stats_get(e, &st0);
    g_sj_empty = FAKE_LD(&F->n_empty);
    g_sj_arm = 1;
    s = yeye_poll(e);
    CHECKF(!g_sj_arm && s == YEYE_RUNNING, "the stall %s, state %s", g_sj_arm ? "missed" : "taken", yeye_state_name(s));
    sleep_ms(3);
    s = yeye_poll(e);
    yeye_stats_get(e, &st1);
    CHECKF(s == YEYE_RUNNING && st1.samples > st0.samples, "state %s, %llu samples after %llu", yeye_state_name(s),
           (unsigned long long)st1.samples, (unsigned long long)st0.samples);
    FAKE_ST(&F->quiet, 1);
    CHECK(wait_state(e, YEYE_LOST, 1000));
    yeye_close(e);
    g_sj_arm = 0;
    printf("  SILENT from the clock before the read: a stall after an empty read is not LOST: ok\n");
}

/* v0.12.0: a wait that ends after a connect failed gives the connect's
 * reason, and no thread but the caller's writes yeye_error(). Until
 * v0.11.0 the connect helper wrote the reason into the caller's buffer,
 * and the reader published FAILED at the end of a later step. A
 * yeye_wait_running() that looked between the two (OPENING) and was late
 * wrote its TIMEOUT message over the reason; the next wait found FAILED
 * with a message there and kept it: "not running within the wait (state
 * opening)" for a wrong link version (ysp/device.h 0.9.2 and ysp/net.h
 * 0.4.2 had the same race, found in CI).
 *
 * A wrong link version; the fake's open blocks 100 ms. A wait(0) in that
 * open writes its TIMEOUT message while the helper runs: ThreadSanitizer
 * reported the reader's look at the text against it. Two gates on the
 * reader's clock reads. The first: its first read after the helper's done
 * flag, so the helper has its reason and the reader has not published
 * FAILED (v0.11.0 failed here). The second: its first read after it took
 * the reason, still before FAILED is published, so a TIMEOUT message
 * names the reason. A wait(0) at each gate sees OPENING. */
static volatile int g_fm;   /* 1 armed, 2 at the first gate, 3 the second
                             * armed, 4 at the second, 5 go on */
static void fm_hold(int at) {
    int64_t give_up = yrt_now_ns() + YRT_S(5);
    FAKE_ST(&g_fm, at);
    while (FAKE_LD(&g_fm) == at && yrt_now_ns() < give_up) sleep_ms(1);
}
static int64_t fm_now(void* ctx) {
    (void)ctx;
    if (!on_main()) {
        if (FAKE_LD(&g_fm) == 1 && yeye__ld(&g_e.conn_done)) fm_hold(2);
        /* the reader's own buffer, read on the reader */
        if (FAKE_LD(&g_fm) == 3 && g_e.why[0]) fm_hold(4);
    }
    return yrt_now_ns();
}

/* main's side of a gate: wait until the reader is at it */
static void fm_wait(int at) {
    int64_t give_up = yrt_now_ns() + YRT_S(5);
    while (FAKE_LD(&g_fm) != at && yrt_now_ns() < give_up) sleep_ms(1);
    CHECKF(FAKE_LD(&g_fm) == at, "gate %d: %d", at, FAKE_LD(&g_fm));
}

/* A second thread that reads the state, and the reason once FAILED,
 * through the whole test: the reason must reach a thread that made no
 * call. A state read that wrote the caller's text (0.12.0's first
 * version) would race the main thread's calls, but ThreadSanitizer did
 * not report that scratch mutant here: the main thread's locked calls
 * order the accesses (docs/eye.md, "Sanitizers") */
static volatile int g_fm_stop;
static volatile int g_fm_seen;
#if defined(_WIN32)
static DWORD WINAPI fm_poller(LPVOID arg)
#else
static void* fm_poller(void* arg)
#endif
{
    (void)arg;
    while (!FAKE_LD(&g_fm_stop)) {
        /* the reason is the reader's, fixed once FAILED is published: a
         * read on this thread does not touch the caller's text */
        if (yeye_state(&g_e) == YEYE_FAILED) {
            if (strstr(yeye_error(&g_e), "link version")) FAKE_ST(&g_fm_seen, FAKE_LD(&g_fm_seen) + 1);
        } else {
            (void)yrt_sleep_ns(YRT_US(50));
        }
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static void test_fail_message(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    char reply[64];
    int64_t t0, give_up;
    int rc, s = -1, f0 = g_fail;
    unsigned char th[16];
    /* the whole text: a TIMEOUT message names the reason too */
    const char* why = "ysp_eye: the tracker's link version does not match libeyelink_core's";
    reset_all();
    F->wrong_link = 1;
    F->open_block_ms = 100;
    ring_open();
    base_desc(&d);
    d.now = fm_now;
    d.ring = &g_ring;
    FAKE_ST(&g_fm, 1);
    CHECK(yeye_open(e, &d));
    FAKE_ST(&g_fm_stop, 0);
    FAKE_ST(&g_fm_seen, 0);
    {
#if defined(_WIN32)
        HANDLE h = CreateThread(NULL, 0, fm_poller, NULL, 0, NULL);
        CHECK(h != NULL);
        memcpy(th, &h, sizeof h);
#else
        pthread_t t;
        CHECK(pthread_create(&t, NULL, fm_poller, NULL) == 0);
        memcpy(th, &t, sizeof t);
#endif
    }
    CHECK(yeye_wait_running(e, 0) == YEYE_ERR_TIMEOUT);
    fm_wait(2);
    rc = yeye_wait_running(e, 0);
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d %s", rc, yeye_error(e));
    CHECKF(strstr(yeye_error(e), "not running within the wait (state opening)") != NULL, "%s", yeye_error(e));
    FAKE_ST(&g_fm, 3);
    fm_wait(4);
    rc = yeye_wait_running(e, 0);
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d %s", rc, yeye_error(e));
    CHECKF(strcmp(yeye_error(e), "ysp_eye: eye: not running within the wait (state opening): the tracker's link "
                                 "version does not match libeyelink_core's") == 0, "%s", yeye_error(e));
    FAKE_ST(&g_fm, 5);
    /* no wait: yeye_error() gives the reason once the state is FAILED (the
     * bindings' error and the webcam example read it so) */
    give_up = yrt_now_ns() + YRT_S(5);
    while ((s = yeye_state(e)) != YEYE_FAILED && yrt_now_ns() < give_up) sleep_ms(1);
    CHECK(s == YEYE_FAILED);
    CHECKF(strcmp(yeye_error(e), why) == 0, "%s", yeye_error(e));
    t0 = yrt_now_ns();
    rc = yeye_wait_running(e, YRT_S(1));
    CHECKF(rc == YEYE_ERR_STATE, "%d", rc);
    CHECK(yrt_now_ns() - t0 < YRT_MS(500));
    CHECKF(strcmp(yeye_error(e), why) == 0, "%s", yeye_error(e));
    /* a request the reader refuses, and a call refused at once: the
     * reason, not their own messages (v0.11.0: "not in a state for this
     * call", which the next wait kept) */
    CHECK(yeye_command(e, "x = 1", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_STATE);
    CHECKF(strcmp(yeye_error(e), why) == 0, "%s", yeye_error(e));
    CHECK(yeye_command(e, "", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECKF(strcmp(yeye_error(e), why) == 0, "%s", yeye_error(e));
    /* the poller has read the reason: a loaded runner can hold it off from
     * FAILED to here (6 of 12 runs beside 30 busy loops on 20 CPUs) */
    give_up = yrt_now_ns() + YRT_S(10);
    while (FAKE_LD(&g_fm_seen) == 0 && yrt_now_ns() < give_up) sleep_ms(1);
    /* the caller's text written outside the lock while the poller reads
     * the state as fast as it can */
    {
        int k, arg = 0;
        for (k = 0; k < 2000; k++) arg += yeye_command(e, "", reply, sizeof reply, 0) == YEYE_ERR_ARG;
        CHECK(arg == 2000);
    }
    /* the poller ends before the close, which frees the lock */
    FAKE_ST(&g_fm_stop, 1);
    {
#if defined(_WIN32)
        HANDLE h;
        memcpy(&h, th, sizeof h);
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
#else
        pthread_t t;
        memcpy(&t, th, sizeof t);
        pthread_join(t, NULL);
#endif
    }
    CHECKF(FAKE_LD(&g_fm_seen) > 0, "the poller never read the reason");
    /* the close keeps the reason, whatever call came last (here a refused
     * argument) */
    FAKE_ST(&g_fm, 0);
    yeye_close(e);
    CHECKF(strcmp(yeye_error(e), why) == 0, "%s", yeye_error(e));
    /* the data file's reason: v0.11.0 logged the text it kept, a wait's
     * TIMEOUT message too */
    {
        char failed[256];
        ring_drain();
        join_text("failed", failed, sizeof failed);
        CHECKF(strcmp(failed, why) == 0, "\"%s\"", failed);
    }
    /* no wait and no other call: the state polled to FAILED, the close,
     * then the error (v0.11.0 gave the reason here; 0.12.0's first version
     * gave "") */
    reset_all();
    F->wrong_link = 1;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    give_up = yrt_now_ns() + YRT_S(5);
    while ((s = yeye_state(e)) != YEYE_FAILED && yrt_now_ns() < give_up) sleep_ms(1);
    CHECK(s == YEYE_FAILED);
    yeye_close(e);
    CHECKF(strcmp(yeye_error(e), why) == 0, "\"%s\"", yeye_error(e));
    if (g_fail == f0) printf("  a wait across a failed connect gives the connect's reason: ok\n");
}

static void test_cal_race(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    int it, stale = 0, runs = 150;
    reset_all();
    base_desc(&d);
    d.now = slow_now;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_command(e, "x = 1", NULL, 0, YRT_S(1)) == YEYE_OK);
    FAKE_ST(&g_slow_reader, 200);
    for (it = 0; it < runs; it++) {
        int what = (it & 1) ? YEYE_CAL_VALIDATE : YEYE_CAL_CALIBRATE;
        int64_t end;
        yeye_cal c;
        /* a random 0 to 2 ms: the last poll saw the reader's publish, and a
         * start right after it would fall in the reader's sleep each time */
        end = yrt_now_ns() + (int64_t)((unsigned)(it * 2654435761u) % 2000000u);
        while (yrt_now_ns() < end) {}
        CHECK(yeye_cal_start(e, what, 0, 0) == YEYE_OK);
        end = yrt_now_ns() + YRT_MS(6);
        while (yrt_now_ns() < end) {
            CHECK(yeye_cal_poll(e, &c) == YEYE_OK);
            if (c.what != what || c.state == YEYE_CAL_ABORTED || c.state == YEYE_CAL_IDLE) {
                stale++;
                break;
            }
        }
        end = yrt_now_ns() + YRT_MS(500);
        while (yeye_cal_stop(e) == YEYE_ERR_BUSY && yrt_now_ns() < end) {}
        while (yrt_now_ns() < end) {
            CHECK(yeye_cal_poll(e, &c) == YEYE_OK);
            if (c.state == YEYE_CAL_ABORTED && c.what == what) break;
        }
    }
    FAKE_ST(&g_slow_reader, 0);
    CHECKF(stale == 0, "%d of %d starts showed the last procedure's end", stale, runs);
    yeye_close(e);
    CHECK(F->overlap == 0);
}

/* A request that returned: the state it changed shows at once (v0.6.1).
 * Before, the reader let the caller return, then read its clock, then
 * published, so a yeye_record_state() right after a start that returned
 * YEYE_OK could show STARTING (CI, Linux nothreads-cxx). Here the reader's
 * clock sleeps 1 ms a read, which keeps that window open at each request;
 * the caller spins (desc.now) and reads within microseconds. */
static void test_publish_race(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    int it, runs = 8, n_checks = 0, stale = 0;
    int64_t t0;
#define PUB_CHECK(c) do { n_checks++; if (!(c) && !stale++) printf("stale %s:%d: %s\n", __FILE__, __LINE__, #c); } while (0)
    reset_all();
    base_desc(&d);
    d.now = slow_now;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    FAKE_ST(&g_slow_reader, 1000);
    t0 = yrt_now_ns();
    for (it = 0; it < runs; it++) {
        CHECK(yeye_record_start(e, YRT_S(2)) == YEYE_OK);
        PUB_CHECK(yeye_record_state(e) == YEYE_RECORD_ON);
        yeye_stats_get(e, &st);
        PUB_CHECK(st.record == YEYE_RECORD_ON);
        /* a failed command between two that succeed: last_result changes at
         * each request */
        CHECK(yeye_command(e, "bad command", NULL, 0, YRT_S(2)) == YEYE_ERR_TRACKER);
        yeye_stats_get(e, &st);
        PUB_CHECK(st.last_result == YEYE_ERR_TRACKER);
        CHECK(yeye_record_stop(e, YRT_S(2)) == YEYE_OK);
        PUB_CHECK(yeye_record_state(e) == YEYE_RECORD_OFF);
        yeye_stats_get(e, &st);
        PUB_CHECK(st.record == YEYE_RECORD_OFF && st.last_result == YEYE_OK);
        CHECK(yeye_command(e, "bad command", NULL, 0, YRT_S(2)) == YEYE_ERR_TRACKER);
        CHECK(yeye_file_open(e, "pub.edf", YRT_S(2)) == YEYE_OK);
        yeye_stats_get(e, &st);
        PUB_CHECK(st.last_result == YEYE_OK);
        CHECK(yeye_command(e, "bad command", NULL, 0, YRT_S(2)) == YEYE_ERR_TRACKER);
        CHECK(yeye_file_close(e, YRT_S(2)) == YEYE_OK);
        yeye_stats_get(e, &st);
        PUB_CHECK(st.last_result == YEYE_OK);
    }
    FAKE_ST(&g_slow_reader, 0);
    printf("publish race: %d of %d reads stale, %.2f s\n", stale, n_checks, (double)(yrt_now_ns() - t0) / 1e9);
    CHECKF(stale == 0, "%d of %d reads right after a request showed the state from before it", stale, n_checks);
#undef PUB_CHECK
    yeye_close(e);
    CHECK(F->overlap == 0);
}

/* --- TEXT numbers (v0.11.0) ------------------------------------------------------- */

typedef struct text_writer {
    const char* what;
    int         n;
    volatile int* go;
} text_writer;

#if defined(_WIN32)
static DWORD WINAPI text_thread(LPVOID arg)
#else
static void* text_thread(void* arg)
#endif
{
    text_writer* w = (text_writer*)arg;
    char body[48];
    int k;
    while (!FAKE_LD(w->go)) {}
    for (k = 0; k < w->n; k++) {
        /* 40 characters: two records, 33 and 7 for a what of 3 */
        snprintf(body, sizeof body, "%s %06d 0123456789012345678901234567890", w->what, k);
        body[40] = '\0';
        yeye__text(&g_e, 1, w->what, body);
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

/* yeye__text() on an instance with only a ring: the numbers, the indexes,
 * the room of a what, the empty end record after a full last one, the
 * wrap, then two threads writing texts at once. */
static void test_text_numbers(void) {
    static const char full33[] = "012345678901234567890123456789012";
    static const char full23[] = "01234567890123456789012";
    char big[YEYE_TEXT_MAX];
    const yrt_event* r;
    int k;
    memset(&g_e, 0, sizeof g_e);
    ring_open();
    g_e.d.ring = &g_ring;
    g_e.d.device = 3;
    CHECK(strlen(full33) == 33 && strlen(full23) == 23);
    yeye__text(&g_e, 1, "cmd", "abc");
    yeye__text(&g_e, 2, "cmd", full33);          /* full: an empty end record */
    yeye__text(&g_e, 3, "reply", "0123456789012345678901234567890abcde");   /* 31 + 5 */
    yeye__text(&g_e, 4, "no eye events", full23);
    yeye__text(&g_e, 5, "cmd", "");
    for (k = 0; k < YEYE_TEXT_MAX - 1; k++) big[k] = (char)('a' + k % 26);
    big[YEYE_TEXT_MAX - 1] = '\0';
    yeye__text(&g_e, 6, "mark", big);            /* 240: 7 of 32, then 16 */
    ring_drain();
    CHECK(g_e.text_no == 6);
    CHECK(g_nrec == 1 + 2 + 2 + 2 + 1 + 8);
    CHECK(check_texts() == 6);
    if (g_nrec == 16) {
        CHECK(strcmp(g_rec[0].u.text, "cmd abc") == 0 && g_rec[0].u.bytes[YEYE_TEXT_NO] == 0 && g_rec[0].u.bytes[YEYE_TEXT_PIECE] == 0);
        CHECK(strcmp(g_rec[1].u.text, "cmd 012345678901234567890123456789012") == 0 && g_rec[1].u.bytes[YEYE_TEXT_NO] == 1);
        CHECK(strcmp(g_rec[2].u.text, "cmd ") == 0 && g_rec[2].u.bytes[YEYE_TEXT_NO] == 1 && g_rec[2].u.bytes[YEYE_TEXT_PIECE] == 1);
        CHECK(strcmp(g_rec[3].u.text, "reply 0123456789012345678901234567890") == 0 && strcmp(g_rec[4].u.text, "reply abcde") == 0);
        CHECK(g_rec[4].u.bytes[YEYE_TEXT_NO] == 2 && g_rec[4].u.bytes[YEYE_TEXT_PIECE] == 1 && g_rec[4].t_ns == 3);
        CHECK(strcmp(g_rec[5].u.text, "no eye events 01234567890123456789012") == 0 && strcmp(g_rec[6].u.text, "no eye events ") == 0);
        CHECK(strcmp(g_rec[7].u.text, "cmd ") == 0 && g_rec[7].u.bytes[YEYE_TEXT_NO] == 4 && g_rec[7].u.bytes[YEYE_TEXT_PIECE] == 0);
        CHECK(strlen(g_rec[8].u.text) == 37 && strlen(g_rec[15].u.text) == 5 + 16 && g_rec[15].u.bytes[YEYE_TEXT_PIECE] == 7);
        CHECK(g_rec[15].u.bytes[YEYE_TEXT_NO] == 5 && g_rec[8].aux == 3);
    }
    {
        /* a text past 256 records: cut so its 256th record, 32 of 33
         * characters, ends it; the index never wraps */
        static char huge[256 * 33 + 11];
        int last = -1, idx_ok = 1;
        memset(huge, 'h', sizeof huge - 1);
        huge[sizeof huge - 1] = '\0';
        g_nrec = 0;
        g_e.text_no = 0;
        yeye__text(&g_e, 9, "cmd", huge);
        yeye__text(&g_e, 10, "cmd", "after");
        ring_drain();
        CHECK(g_nrec == 257 && g_e.text_no == 2);
        for (k = 0; k < g_nrec && k < 256; k++) {
            if (g_rec[k].u.bytes[YEYE_TEXT_NO] != 0 || g_rec[k].u.bytes[YEYE_TEXT_PIECE] != (unsigned char)k) idx_ok = 0;
            last = k;
        }
        CHECK(idx_ok && last == 255);
        CHECK(g_nrec == 257 && strlen(g_rec[254].u.text) == 37 && strlen(g_rec[255].u.text) == 4 + 32);
        CHECK(g_nrec == 257 && strcmp(g_rec[256].u.text, "cmd after") == 0 && g_rec[256].u.bytes[YEYE_TEXT_NO] == 1);
        CHECK(check_texts() == 2);
    }
    /* the number wraps at 256 */
    g_nrec = 0;
    g_e.text_no = 255;
    yeye__text(&g_e, 7, "cmd", "x");
    yeye__text(&g_e, 8, "cmd", "y");
    ring_drain();
    r = find_rec(YEYE_REC_TEXT, 1);
    CHECK(g_nrec == 2 && g_rec[0].u.bytes[YEYE_TEXT_NO] == 255 && r && r->u.bytes[YEYE_TEXT_NO] == 0 && g_e.text_no == 257);
    {
        /* two threads, 3000 texts each, two records a text: each number
         * mod 256 as often as 6000 distinct numbers give it, and every
         * text's records in order */
        static volatile int go = 0;
        text_writer wa = { "tha", 3000, &go }, wb = { "thb", 3000, &go };
        unsigned char th[2][64];
        int i, ka = 0, kb = 0, pa = 0, pb = 0, bad = 0;
        unsigned na = 0, nb = 0;
        g_nrec = 0;
        g_e.text_no = 0;
        go = 0;
        for (i = 0; i < 2; i++) {
#if defined(_WIN32)
            HANDLE h = CreateThread(NULL, 0, text_thread, i ? &wb : &wa, 0, NULL);
            memcpy(th[i], &h, sizeof h);
#else
            pthread_t t;
            CHECK(pthread_create(&t, NULL, text_thread, i ? &wb : &wa) == 0);
            memcpy(th[i], &t, sizeof t);
#endif
        }
        FAKE_ST(&go, 1);
        for (i = 0; i < 2; i++) {
#if defined(_WIN32)
            HANDLE h;
            memcpy(&h, th[i], sizeof h);
            WaitForSingleObject(h, INFINITE);
            CloseHandle(h);
#else
            pthread_t t;
            memcpy(&t, th[i], sizeof t);
            pthread_join(t, NULL);
#endif
        }
        ring_drain();
        CHECK(g_e.text_no == 6000 && g_nrec == 12000 && g_ring.dropped == 0);
        CHECK(check_texts() == 6000);
        for (i = 0; i < g_nrec; i++) {
            const yrt_event* q = &g_rec[i];
            int a = strncmp(q->u.text, "tha ", 4) == 0;
            unsigned idx = q->u.bytes[YEYE_TEXT_PIECE], no = q->u.bytes[YEYE_TEXT_NO];
            char want[16];
            /* a thread's texts in its order, each record after its first */
            if (idx == 0) {
                snprintf(want, sizeof want, "%s %06d", a ? "tha" : "thb", a ? ka : kb);
                if (strncmp(q->u.text + 4, want, 10) != 0 || (a ? pa : pb) != 0) bad++;
                if (a) { na = no; pa = 1; ka++; } else { nb = no; pb = 1; kb++; }
            } else if (idx != 1 || no != (a ? na : nb) || (a ? pa : pb) != 1) {
                bad++;
            } else if (a) {
                pa = 0;
            } else {
                pb = 0;
            }
        }
        CHECK(ka == 3000 && kb == 3000 && bad == 0);
    }
    g_e.d.ring = NULL;
    printf("text numbers: 6 texts, 256 records at most, the wrap, 2 threads of 3000 texts\n");
}

/* Marks: a text that starts with a number gets a "0 " prefix (Data Viewer
 * would read its number as the delay); EyeLink takes 232 characters (243
 * less the longest prefix). The newest slot gives up on a write that never
 * ends. */
static void test_marks(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    char big[300];
    int n0, k;
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    n0 = nmsgs();
    CHECK(yeye_mark(e, "12 apples", 0) > 0);
    CHECK(yeye_mark(e, "-5 pears", 0) > 0);
    CHECK(yeye_mark(e, "plain", 0) > 0);
    memset(big, 'b', sizeof big);
    big[YEYE__EL_MARK_MAX + 1] = '\0';
    CHECK(yeye_mark(e, big, 0) == YEYE_ERR_ARG);
    big[YEYE__EL_MARK_MAX] = '\0';
    CHECK(yeye_mark(e, big, yrt_now_ns() - YRT_S(5)) > 0);   /* a 4-digit delay */
    for (k = 0; k < 20 && nmsgs() < n0 + 4; k++) { (void)yeye_poll(e); sleep_ms(1); }
    CHECK(nmsgs() == n0 + 4);
    if (nmsgs() == n0 + 4) {
        CHECKF(msg_is(F->msgs[n0].text, "12 apples", NULL), "%s", F->msgs[n0].text);
        CHECKF(msg_is(F->msgs[n0 + 1].text, "-5 pears", NULL), "%s", F->msgs[n0 + 1].text);
        CHECKF(strcmp(F->msgs[n0 + 2].text, "plain") == 0 || msg_is(F->msgs[n0 + 2].text, "plain", NULL), "%s",
               F->msgs[n0 + 2].text);
        CHECK(msg_is(F->msgs[n0 + 3].text, big, NULL));
        CHECK(strlen(F->msgs[n0 + 3].text) <= YEYE__EL_TEXT_MAX);
    }
    {
        /* a write that never ends: the reader stopped inside it. The
         * least of 3 calls: beside 8 busy threads on 4 CPUs one call took
         * 9.4 ms of wall time in 1 of 21 runs, a preemption, not the bound */
        yeye_sample s;
        int64_t t0 = INT64_MAX;
        int j;
        uint32_t keep = e->nseq;
        e->nseq = keep | 1u;
        for (j = 0; j < 3; j++) {
            int64_t a = yrt_now_ns();
            CHECK(!yeye_newest(e, &s));
            a = yrt_now_ns() - a;
            if (a < t0) t0 = a;
        }
        printf("  yeye_newest() on a write that never ends: false after %.2f us\n", (double)t0 / 1000.0);
        CHECKF(t0 < YRT_MS(5), "%lld ns", (long long)t0);
        e->nseq = keep;
    }
    yeye_close(e);
}

/* yeye_eyelink_read() (v0.7.0): a value and its records, an unknown name, the
 * argument checks, a read that timed out whose reply comes late (both of
 * the fake's library models), the simulation, and eyelink_mode. */
static int read_rec(const char* name, int k) {
    /* the k-th COMMAND record of a read, followed by its TEXT "read" name */
    int i;
    for (i = 0; i + 1 < g_nrec; i++) {
        const yrt_event* r = &g_rec[i];
        if (r->source != YRT_SRC_EYE || r->kind != YEYE_REC_COMMAND || r->u.u32[1] != YEYE_CMD_READ) continue;
        if (g_rec[i + 1].kind == YEYE_REC_TEXT && strstr(g_rec[i + 1].u.text, name) && k-- == 0) return i;
    }
    return -1;
}

static void test_read(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    char reply[256], small[8];
    char big[300];
    int i, k, naive;
    reset_all();
    ring_open();
    base_desc(&d);
    d.manual = true;
    d.ring = &g_ring;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    /* eye.h's own screen_pixel_coords at the connect, as the tracker
     * formats it */
    CHECK(yeye_eyelink_read(e, "screen_pixel_coords", reply, sizeof reply, YRT_S(1)) == YEYE_OK);
    CHECKF(strcmp(reply, "0.000000,0.000000,1919.000000,1079.000000") == 0, "%s", reply);
    CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_OK);
    CHECKF(strcmp(reply, "1000") == 0, "%s", reply);
    CHECK(strcmp(F->var_last, "sample_rate") == 0);
    /* a reply cut to cap */
    CHECK(yeye_eyelink_read(e, "screen_pixel_coords", small, sizeof small, YRT_S(1)) == YEYE_OK);
    CHECKF(strcmp(small, "0.00000") == 0, "%s", small);
    /* a name the tracker does not know: its reply, and TRACKER */
    CHECK(yeye_eyelink_read(e, "no_such_variable", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_TRACKER);
    CHECKF(strcmp(reply, "Unknown Variable Name") == 0, "%s", reply);
    CHECK(strstr(yeye_error(e), "Unknown Variable Name") != NULL);
    /* a Pupil Core notification: NA, no request (v0.7.0) */
    CHECK(yeye_pupil_core_notify(e, "ysp.x", NULL, 0, YRT_S(1)) == YEYE_ERR_NA);
    /* arguments: no request reaches the library */
    k = F->var_reads;
    CHECK(yeye_eyelink_read(e, "", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, NULL, reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, "sample_rate = 500", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, "a=b", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, "sample rate", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, "tab\there", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, "del\x7f", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    memset(big, 'v', sizeof big);
    big[YEYE_TEXT_MAX] = '\0';
    CHECK(yeye_eyelink_read(e, big, reply, sizeof reply, YRT_S(1)) == YEYE_ERR_ARG);
    big[YEYE_TEXT_MAX - 1] = '\0';   /* 240: sent; the fake does not know it */
    CHECK(yeye_eyelink_read(e, big, reply, sizeof reply, YRT_S(1)) == YEYE_ERR_TRACKER);
    CHECK(F->var_reads == k + 1);
    /* the records: COMMAND (READ) and TEXT "read", "reply" */
    ring_drain();
    i = read_rec("sample_rate", 0);
    CHECK(i >= 0);
    if (i >= 0) {
        CHECK(g_rec[i].u.i32[0] == YEYE_OK);
        CHECK(i + 2 < g_nrec && g_rec[i + 2].kind == YEYE_REC_TEXT && strstr(g_rec[i + 2].u.text, "reply") &&
              strstr(g_rec[i + 2].u.text, "1000"));
    }
    i = read_rec("no_such_variable", 0);
    CHECK(i >= 0 && g_rec[i].u.i32[0] == YEYE_ERR_TRACKER);
    /* a read that timed out, its reply late. naive 0: the library's own
     * model (a reply counts for its request only); 1: a library that
     * keeps a late reply until it is read, which only the read_reply()
     * before the next request takes away. The fake holds each late reply
     * until the read has timed out: a caller held off past the reply's
     * 60 ms took it in the look after its clock read, as it should (1 run
     * of 12 beside 50 busy loops, 2026-12-21). On an idle machine the hold
     * ends at 10 ms and changes nothing */
    for (naive = 0; naive < 2; naive++) {
        F->var_naive = naive;
        F->var_delay_ms = 60;
        CHECK(yeye_command(e, "sample_rate = 1000", NULL, 0, YRT_S(1)) == YEYE_OK);
        FAKE_ST(&F->var_hold, 1);
        CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_MS(10)) == YEYE_ERR_TIMEOUT);
        FAKE_ST(&F->var_hold, 0);
        /* the slot frees at the request's deadline */
        for (k = 0; k < 100 && yeye_eyelink_read(e, "x", NULL, 0, 0) == YEYE_ERR_BUSY; k++) { (void)yeye_poll(e); sleep_ms(1); }
        for (k = 0; k < 200 && yeye_command(e, "sample_rate = 500", NULL, 0, YRT_S(1)) == YEYE_ERR_BUSY; k++) {
            (void)yeye_poll(e);
            sleep_ms(1);
        }
        F->var_delay_ms = 1;
        if (naive) sleep_ms(120);   /* the late "1000" is in before the next read */
        CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_OK);
        CHECKF(strcmp(reply, "500") == 0, "naive %d: %s", naive, reply);
        /* a late reply that lands while the next read waits: the library's
         * serial number keeps it out (naive 0 only) */
        if (!naive) {
            F->var_delay_ms = 60;
            FAKE_ST(&F->var_hold, 1);
            CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_MS(10)) == YEYE_ERR_TIMEOUT);
            FAKE_ST(&F->var_hold, 0);
            for (k = 0; k < 200 && yeye_command(e, "sample_rate = 250", NULL, 0, YRT_S(1)) == YEYE_ERR_BUSY; k++) {
                (void)yeye_poll(e);
                sleep_ms(1);
            }
            F->var_delay_ms = 100;   /* this one comes after the late one */
            CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_OK);
            CHECKF(strcmp(reply, "250") == 0, "%s", reply);
        }
    }
    F->var_naive = 0;
    F->var_delay_ms = 0;
    /* timeout 0: queued; the reader logs the answer */
    CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, 0) == YEYE_OK);
    CHECK(reply[0] == '\0');
    for (k = 0; k < 50; k++) { (void)yeye_poll(e); sleep_ms(1); }
    ring_drain();
    CHECK(read_rec("sample_rate", 4) >= 0);
    /* eyelink_mode: the fake's mode bits */
    yeye_stats_get(e, &st);
    CHECKF(st.eyelink_mode == 1, "%d", st.eyelink_mode);
    CHECK(yeye_record_start(e, YRT_S(2)) == YEYE_OK);
    for (k = 0; k < 200; k++) {
        (void)yeye_poll(e);
        yeye_stats_get(e, &st);
        if (st.eyelink_mode & YEYE_EL_MODE_RECORD) break;
        sleep_ms(1);
    }
    CHECKF(st.eyelink_mode == YEYE_EL_MODE_RECORD, "%d", st.eyelink_mode);
    CHECK(yeye_record_stop(e, YRT_S(2)) == YEYE_OK);
    yeye_close(e);
    yeye_stats_get(e, &st);
    CHECK(st.eyelink_mode == -1);
    CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_STATE);
    /* the simulation never answers a read: NA at once, logged */
    reset_all();
    ring_open();
    base_desc(&d);
    d.manual = true;
    d.dummy = true;
    d.ring = &g_ring;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    k = F->var_reads;
    CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_ERR_NA);
    CHECK(F->var_reads == k);
    yeye_close(e);
    ring_drain();
    i = read_rec("sample_rate", 0);
    CHECK(i >= 0 && g_rec[i].u.i32[0] == YEYE_ERR_NA);
    /* threaded: the reader answers */
    reset_all();
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    F->var_delay_ms = 5;
    CHECK(yeye_eyelink_read(e, "sample_rate", reply, sizeof reply, YRT_S(1)) == YEYE_OK);
    CHECKF(strcmp(reply, "1000") == 0, "%s", reply);
    yeye_close(e);
}

/* desc.eyelink_restore (v0.7.0): read at the first connect before eye.h's own
 * screen_pixel_coords, kept across a reconnect, written back at the close
 * after the recording stopped; a name that cannot be read skipped; the
 * checks at the open; the simulation. */
static int cmd_index(const char* prefix, int from) {
    int k;
    for (k = from; k < FAKE_LD(&F->n_cmds); k++)
        if (strncmp(F->cmds[k], prefix, strlen(prefix)) == 0) return k;
    return -1;
}

static int count_cmd(const char* text) {
    int k, n = 0;
    for (k = 0; k < FAKE_LD(&F->n_cmds); k++)
        if (strcmp(F->cmds[k], text) == 0) n++;
    return n;
}

static int count_cmd_rec(uint32_t what, int rc) {
    int i, n = 0;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == YEYE_REC_COMMAND && g_rec[i].u.u32[1] == what &&
            g_rec[i].u.i32[0] == rc)
            n++;
    return n;
}

static void test_restore(void) {
    /* a name of 50 and a value of 199 make a command of 252, over the 240
     * a command takes; the last two, names of 63 and values of 174 and 175,
     * make 240 (written back whole) and 241 (refused, not cut) */
#define LONGNAME "v_23456789_123456789_123456789_123456789_123456789"
#define NAME240 "w_3456789_123456789_123456789_123456789_123456789_123456789_123"
#define NAME241 "u_3456789_123456789_123456789_123456789_123456789_123456789_123"
    /* one a line; the trailing newline is an empty line, skipped */
    static const char names[] =
        "screen_pixel_coords\nsample_rate\nno_such_variable\ncalibration_type\n" LONGNAME "\n" NAME240 "\n" NAME241 "\n";
    static const char names2[] = "screen_pixel_coords\nsample_rate";
    yeye_desc d;
    yeye_tracker* e = &g_e;
    char v[256], big[80], many[400];
    int k, n0, reads;
    reset_all();
    ring_open();
    /* the tracker's own setting before this session */
    strcpy(F->var_name[0], "calibration_type");
    strcpy(F->var_val[0], "LEFT,RIGHT,9");   /* a list of words: its commas stay */
    strcpy(F->var_name[1], LONGNAME);
    memset(F->var_val[1], 'x', 199);
    F->var_val[1][199] = '\0';
    strcpy(F->var_name[2], NAME240);
    memset(F->var_val[2], 'y', 174);
    F->var_val[2][174] = '\0';
    strcpy(F->var_name[3], NAME241);
    memset(F->var_val[3], 'z', 175);
    F->var_val[3][175] = '\0';
    F->var_n = 4;
    F->rate_rec_lock = 1;
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = names;
    d.manual = true;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_ERR_STATE);   /* not connected yet */
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    /* read before eye.h's command: the tracker's value, not 1919 x 1079 */
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_OK);
    CHECKF(strcmp(v, "0.000000,0.000000,1023.000000,767.000000") == 0, "%s", v);
    k = cmd_index("screen_pixel_coords", 0);
    CHECK(k >= 0);
    CHECK(yeye_eyelink_saved(e, 1, v, sizeof v) == YEYE_OK && strcmp(v, "1000") == 0);
    CHECK(yeye_eyelink_saved(e, 2, v, sizeof v) == YEYE_ERR_TRACKER && strcmp(v, "Unknown Variable Name") == 0);
    CHECK(yeye_eyelink_saved(e, 3, v, sizeof v) == YEYE_OK && strcmp(v, "LEFT,RIGHT,9") == 0);
    CHECK(yeye_eyelink_saved(e, 4, v, sizeof v) == YEYE_ERR_ARG && strlen(v) == 199);   /* too long to write back */
    CHECK(yeye_eyelink_saved(e, 5, v, sizeof v) == YEYE_OK && strlen(v) == 174);   /* a command of 240 */
    CHECK(yeye_eyelink_saved(e, 6, v, sizeof v) == YEYE_ERR_ARG && strlen(v) == 175);  /* 241 */
    CHECK(yeye_eyelink_saved(e, 7, v, sizeof v) == YEYE_ERR_ARG && yeye_eyelink_saved(e, -1, v, sizeof v) == YEYE_ERR_ARG);
    CHECK(yeye_eyelink_read(e, "screen_pixel_coords", v, sizeof v, YRT_S(1)) == YEYE_OK);
    CHECKF(strcmp(v, "0.000000,0.000000,1919.000000,1079.000000") == 0, "%s", v);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_SAVE, YEYE_OK) == 4 && count_cmd_rec(YEYE_CMD_SAVE, YEYE_ERR_TRACKER) == 1 &&
          count_cmd_rec(YEYE_CMD_SAVE, YEYE_ERR_ARG) == 2);
    /* the session changes them; a reconnect reads nothing again */
    CHECK(yeye_command(e, "sample_rate = 500", NULL, 0, YRT_S(1)) == YEYE_OK);
    CHECK(yeye_command(e, "calibration_type = HV5", NULL, 0, YRT_S(1)) == YEYE_OK);
    CHECK(yeye_command(e, NAME240 " = 1", NULL, 0, YRT_S(1)) == YEYE_OK);
    CHECK(yeye_command(e, NAME241 " = 1", NULL, 0, YRT_S(1)) == YEYE_OK);
    reads = F->var_reads;
    FAKE_ST(&F->link_down, 1);
    CHECK(wait_state(e, YEYE_LOST, 2000));
    FAKE_ST(&F->link_down, 0);
    CHECK(wait_state(e, YEYE_RUNNING, 3000));
    CHECK(F->var_reads == reads);
    CHECK(yeye_eyelink_saved(e, 1, v, sizeof v) == YEYE_OK && strcmp(v, "1000") == 0);
    /* the close: the recording stops first (the fake refuses a sample rate
     * while recording), then each value read goes back in order */
    CHECK(yeye_record_start(e, YRT_S(2)) == YEYE_OK);
    n0 = FAKE_LD(&F->n_cmds);
    yeye_close(e);
    CHECK(!F->recording);
    k = cmd_index("screen_pixel_coords = 0.000000 0.000000 1023.000000 767.000000", n0);
    CHECKF(k >= 0, "%d commands after %d", FAKE_LD(&F->n_cmds), n0);
    CHECK(cmd_index("sample_rate = 1000", n0) == k + 1);
    CHECK(cmd_index("calibration_type = LEFT,RIGHT,9", n0) == k + 2);
    CHECK(cmd_index(NAME240 " = yyy", n0) == k + 3);
    CHECK(cmd_index("no_such_variable", n0) < 0 && cmd_index(LONGNAME, n0) < 0 && cmd_index(NAME241, n0) < 0);
    fake_el__var_get_ext("sample_rate", v, sizeof v);
    CHECKF(strcmp(v, "1000") == 0, "%s", v);
    fake_el__var_get_ext("screen_pixel_coords", v, sizeof v);
    CHECKF(strcmp(v, "0.000000,0.000000,1023.000000,767.000000") == 0, "%s", v);
    fake_el__var_get_ext("calibration_type", v, sizeof v);
    CHECKF(strcmp(v, "LEFT,RIGHT,9") == 0, "%s", v);
    fake_el__var_get_ext(NAME240, v, sizeof v);
    CHECKF(strlen(v) == 174 && v[0] == 'y' && v[173] == 'y', "%s", v);
    fake_el__var_get_ext(NAME241, v, sizeof v);
    CHECKF(strcmp(v, "1") == 0, "%s", v);   /* the session's value stays */
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_RESTORE, YEYE_OK) == 4 && count_cmd_rec(YEYE_CMD_SAVE, YEYE_OK) == 4);
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_ERR_STATE);   /* closed */

    /* a read that times out at the connect: logged, skipped, RUNNING */
    reset_all();
    ring_open();
    F->var_delay_ms = 700;
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = names2;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(3)) == YEYE_RUNNING);
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_ERR_TIMEOUT);
    CHECK(yeye_eyelink_saved(e, 1, v, sizeof v) == YEYE_ERR_TIMEOUT);
    n0 = FAKE_LD(&F->n_cmds);
    yeye_close(e);
    CHECK(cmd_index("screen_pixel_coords", n0) < 0 && cmd_index("sample_rate", n0) < 0);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_SAVE, YEYE_ERR_TIMEOUT) == 2 && count_cmd_rec(YEYE_CMD_RESTORE, YEYE_OK) == 0);

    /* the link down at the close: nothing written, a TEXT record */
    reset_all();
    ring_open();
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = names2;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    FAKE_ST(&F->link_down, 1);
    CHECK(wait_state(e, YEYE_LOST, 2000));
    n0 = FAKE_LD(&F->n_cmds);
    yeye_close(e);
    CHECK(FAKE_LD(&F->n_cmds) == n0);
    ring_drain();
    CHECK(find_text("link down: not written"));

    /* the simulation reads nothing: NA, and nothing goes back */
    reset_all();
    base_desc(&d);
    d.dummy = true;
    d.eyelink_restore = names2;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_ERR_NA && yeye_eyelink_saved(e, 1, v, sizeof v) == YEYE_ERR_NA);
    n0 = FAKE_LD(&F->n_cmds);
    yeye_close(e);
    CHECK(cmd_index("sample_rate", n0) < 0);

    /* the open's checks */
    base_desc(&d);
    d.eyelink_restore = "sample rate";
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.eyelink_restore[0]"));
    d.eyelink_restore = "a\n\nb c";   /* the empty line skipped: the second name */
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.eyelink_restore[1]"));
    d.eyelink_restore = "sample_rate\r\n";   /* CRLF: the CR is part of the name */
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.eyelink_restore[0]"));
    memset(big, 'a', sizeof big);
    big[YEYE_EYELINK_VAR_NAME_MAX] = '\0';
    d.eyelink_restore = big;
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.eyelink_restore[0]"));
    big[YEYE_EYELINK_VAR_NAME_MAX - 1] = '\0';   /* 63: taken */
    CHECK(yeye_open(e, &d));
    yeye_close(e);
    /* no names: "" and empty lines, as NULL */
    d.eyelink_restore = "\n\n";
    CHECK(yeye_open(e, &d));
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_ERR_ARG);
    yeye_close(e);
    many[0] = '\0';
    for (k = 0; k <= YEYE_EYELINK_RESTORE_MAX; k++) snprintf(many + strlen(many), sizeof many - strlen(many), "v%d\n", k);
    d.eyelink_restore = many;   /* 17 */
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "at most 16"));
    d.eyelink_restore = names;
    d.backend = YEYE_BACKEND_PUPIL_CORE;
    d.eyelink_fns = NULL;
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "reads no variables"));
}

/* The retries' schedule on a clock the test moves (manual mode, desc.now
 * and the fake's clock the same), so no OS delay is in it. Each try's
 * open lasts 150 ms of that clock: the fake's open holds until the test
 * has moved the clock and released it. Until 2026-12-21 the schedule was
 * timed on the real clock with real threads, each gap within 90 ms of its
 * time and the least late under 40 ms. Beside 50 busy loops on 20 CPUs
 * (12 test_eye at once, 2026-12-21) the least late gap of a run was 49
 * to 63 ms in 7 runs of 60, and 3 runs in a row in one process gave the
 * same: as late as a delay of the code (eye-147, 60 ms). Here each gap is
 * its back-off to the ms. */
static volatile uint64_t g_rv;
static int64_t rv_now(void) { return (int64_t)yeye__ld64r(&g_rv); }
static int64_t rv_desc_now(void* ctx) { (void)ctx; return rv_now(); }

static void connect_schedule(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    int64_t v0;
    int k, n, step, released = 0;
    reset_all();
    v0 = YRT_S(1000);
    yeye__st64r(&g_rv, (uint64_t)v0);
    F->now = rv_now;
    FAKE_ST(&F->link_down, 1);
    FAKE_ST(&F->open_hold, 1);
    base_desc(&d);
    d.manual = true;
    d.now = rv_desc_now;
    d.retry_ns = YRT_MS(100);
    CHECK(yeye_open(e, &d));
    for (step = 0; step < 4000 && rv_now() < v0 + YRT_MS(1600); step++) {
        (void)yeye_poll(e);
        if (e->conn_busy) {   /* this thread is the reader: its own field */
            int w;
            for (w = 0; w < 10000 && FAKE_LD(&F->open_calls) <= released; w++) sleep_ms(1);
            CHECK(FAKE_LD(&F->open_calls) == released + 1);
            yeye__st64r(&g_rv, yeye__ld64r(&g_rv) + (uint64_t)YRT_MS(150));
            FAKE_ST(&F->open_release, ++released);
            for (w = 0; w < 10000 && !yeye__ld(&e->conn_done); w++) sleep_ms(1);
            CHECK(yeye__ld(&e->conn_done));
            continue;   /* the answer, taken at the open's end */
        }
        yeye__st64r(&g_rv, yeye__ld64r(&g_rv) + (uint64_t)YRT_MS(1));
    }
    yeye_close(e);
    n = FAKE_LD(&F->open_calls) < 32 ? FAKE_LD(&F->open_calls) : 32;
    /* tries at 0, 250, 600 and 1150 ms: 150 ms each, then 100, 200, 400 */
    CHECKF(n == 4, "%d tries", n);
    for (k = 0; k + 1 < n; k++) {
        int64_t gap = F->open_t0[k + 1] - F->open_t1[k];
        int64_t want = YRT_MS(100) << (k < 3 ? k : 3);
        CHECKF(F->open_t1[k] - F->open_t0[k] == YRT_MS(150), "try %d: %lld ns", k + 1,
               (long long)(F->open_t1[k] - F->open_t0[k]));
        CHECKF(gap >= want && gap < want + YRT_MS(1), "try %d: %lld us after the last ended, want %lld ms", k + 2,
               (long long)(gap / 1000), (long long)(want / 1000000));
    }
    FAKE_ST(&F->open_hold, 0);
    F->now = host_now;
}

/* The connect: every failed open is closed (the library's thread ends), a
 * refused one too; the next try waits retry_ns from the end of the last,
 * doubling (connect_schedule); yeye_poll() does not wait for an open;
 * close waits for one in progress and closes what it opened. */
static void test_connect(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    int k, n;
    /* real threads and the real clock: the failed opens closed and
     * counted. At least one retry: 4 to 6 tries in 1.6 s on time, 3 beside
     * 50 busy loops */
    reset_all();
    FAKE_ST(&F->link_down, 1);
    F->open_block_ms = 150;
    base_desc(&d);
    d.retry_ns = YRT_MS(100);
    CHECK(yeye_open(e, &d));
    sleep_ms(1600);
    k = FAKE_LD(&F->open_calls);
    yeye_stats_get(e, &st);
    yeye_close(e);
    n = FAKE_LD(&F->open_calls) < 32 ? FAKE_LD(&F->open_calls) : 32;
    CHECKF(n >= 2 && n <= 6, "%d tries", n);
    CHECKF(F->closes == FAKE_LD(&F->open_calls), "%d opens, %d closes", FAKE_LD(&F->open_calls), F->closes);
    CHECK(!FAKE_LD(&F->lib_alive));
    /* every finished try counted, by the tries begun when the stats were
     * read: a fixed 4 at 1.6 s assumed the fake's 150 ms blocks ran on
     * time, and a macOS runner's ran long (the 4th try had not ended) */
    CHECKF(st.open_fails + 1u >= (uint32_t)k && st.open_fails <= (uint32_t)k && st.opens == 0,
           "%u fails, %u opens, %d tries begun", (unsigned)st.open_fails, (unsigned)st.opens, k);
    connect_schedule();

    /* the link version: refused, closed */
    reset_all();
    F->wrong_link = 1;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(1)) == YEYE_ERR_STATE);
    yeye_close(e);
    CHECK(FAKE_LD(&F->open_calls) == 1 && F->closes == 1);

    /* manual mode: an open of 300 ms, no poll waits for it */
    reset_all();
    F->open_block_ms = 300;
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    /* a calibration started before RUNNING ends FAILED: STARTING going back
     * to IDLE would look like no procedure, and a caller waiting for its end
     * would wait forever */
    {
        yeye_cal c;
        CHECK(yeye_cal_start(e, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
        CHECK(yeye_cal_poll(e, &c) == YEYE_OK && c.state == YEYE_CAL_STARTING);
        CHECK(yeye_poll(e) == YEYE_OPENING);
        CHECK(yeye_cal_poll(e, &c) == YEYE_OK);
        CHECKF(c.state == YEYE_CAL_FAILED && c.what == YEYE_CAL_VALIDATE && c.result == -1, "%d %d %d", c.state,
               c.what, c.result);
    }
    {
        int64_t worst = 0, end = yrt_now_ns() + YRT_S(2);
        int s = YEYE_OPENING;
        while (s == YEYE_OPENING && yrt_now_ns() < end) {
            int64_t t0 = yrt_now_ns();
            s = yeye_poll(e);
            if (yrt_now_ns() - t0 > worst) worst = yrt_now_ns() - t0;
            sleep_ms(1);
        }
        printf("  manual mode, a 300 ms open: the longest yeye_poll() while OPENING %.3f ms\n", (double)worst / 1e6);
        CHECK(s == YEYE_RUNNING);
        CHECKF(worst < YRT_MS(10), "%lld ns", (long long)worst);
    }
    yeye_close(e);

    /* close during an open: it waits for the open, then closes the link */
    reset_all();
    F->open_block_ms = 300;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    /* in the open: a loaded runner can start the helper after a fixed
     * 50 ms, and the close then has no open to wait for */
    {
        int64_t give_up = yrt_now_ns() + YRT_S(5);
        while (FAKE_LD(&F->open_calls) == 0 && yrt_now_ns() < give_up) sleep_ms(1);
    }
    sleep_ms(50);
    {
        int64_t t0 = yrt_now_ns();
        yeye_close(e);
        CHECK(yrt_now_ns() - t0 > YRT_MS(150));
    }
    CHECK(FAKE_LD(&F->open_calls) == 1 && F->closes == 1 && !F->connected);
    CHECK(F->overlap == 0);
}

/* The in-process table, when the suite ran on the shared library. */
/* The library's scheduling. Its open runs on a helper thread with
 * reset-on-fork: a manual caller's policy stays as it was, the open's
 * SCHED_RR request fails even under an rtprio grant, so its thread runs
 * SCHED_OTHER, and the process's RLIMIT_RTPRIO is not touched; a real-time
 * thread the open started anyway (root) is set back to SCHED_OTHER. */
#ifndef SCHED_BATCH
#define SCHED_BATCH 3
#endif

#if defined(__linux__)
static int lib_policy0(void) {
    int64_t end = yrt_now_ns() + YRT_MS(200);
    int p;
    while ((p = FAKE_LD(&F->lib_policy0)) == -2 && yrt_now_ns() < end) sleep_ms(1);
    return p;
}

static volatile int g_rt_stop = 0, g_rt_up = 0;
static void* rt_thread(void* arg) {
    struct sched_param sp;
    (void)arg;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = 1;
    FAKE_ST(&g_rt_up, sched_setscheduler(0, SCHED_RR, &sp) == 0 ? 1 : -1);
    while (!FAKE_LD(&g_rt_stop)) sleep_ms(1);
    return NULL;
}
#endif

static void test_sched(void) {
#if defined(__linux__) && defined(RLIMIT_RTPRIO)
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    struct sched_param sp;
    struct rlimit old, r;
    memset(&sp, 0, sizeof sp);
    CHECK(sched_setscheduler(0, SCHED_BATCH, &sp) == 0);
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECKF(sched_getscheduler(0) == SCHED_BATCH, "%d", sched_getscheduler(0));
    CHECKF(F->open_policy == SCHED_OTHER, "%#x", F->open_policy);
    CHECKF(lib_policy0() == SCHED_OTHER, "%d", lib_policy0());
    yeye_stats_get(e, &st);
    CHECK(st.rt_filter);
    yeye_close(e);
    (void)sched_setscheduler(0, SCHED_OTHER, &sp);

    if (getrlimit(RLIMIT_RTPRIO, &old) != 0 || old.rlim_max == 0) {
        printf("sched: the grant's half SKIPPED (hard RLIMIT_RTPRIO 0)\n");
        return;
    }
    r = old;
    r.rlim_cur = old.rlim_max;
    CHECK(setrlimit(RLIMIT_RTPRIO, &r) == 0);
    reset_all();
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECKF(F->rtprio_seen == (long)old.rlim_max, "%ld", F->rtprio_seen);
    CHECKF(F->rt_errno == EPERM, "%d", F->rt_errno);
    CHECKF(lib_policy0() == SCHED_OTHER, "%d", lib_policy0());
    yeye_close(e);

    /* the library's thread asking for SCHED_RR itself: refused too */
    reset_all();
    F->lib_thread_rt = 1;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECKF(lib_policy0() == SCHED_OTHER, "%d", lib_policy0());
    yeye_stats_get(e, &st);
    CHECK(st.demoted == 0);
    yeye_close(e);

    /* the fallback (no filter): a new thread on SCHED_RR goes back to
     * SCHED_OTHER; one that was real-time before the connect keeps it */
    {
        static int32_t before[YEYE__TIDS];
        int nb, k;
        pthread_t old_th, th;
        FAKE_ST(&g_rt_stop, 0);
        FAKE_ST(&g_rt_up, 0);
        CHECK(pthread_create(&old_th, NULL, rt_thread, NULL) == 0);
        for (k = 0; k < 1000 && !FAKE_LD(&g_rt_up); k++) sleep_ms(1);
        CHECK(FAKE_LD(&g_rt_up) == 1);
        nb = yeye__tids(before, YEYE__TIDS);
        CHECK(nb >= 2);
        FAKE_ST(&g_rt_up, 0);
        CHECK(pthread_create(&th, NULL, rt_thread, NULL) == 0);
        for (k = 0; k < 1000 && !FAKE_LD(&g_rt_up); k++) sleep_ms(1);
        CHECK(FAKE_LD(&g_rt_up) == 1);
        CHECK(sched_setscheduler(0, SCHED_BATCH, &sp) == 0);
        CHECK(yeye__demote_new(before, nb) == 1);
        CHECK(sched_getscheduler(0) == SCHED_BATCH);
        {
            int pol = 0;
            struct sched_param op;
            CHECK(pthread_getschedparam(old_th, &pol, &op) == 0 && pol == SCHED_RR);
            CHECK(pthread_getschedparam(th, &pol, &op) == 0 && pol == SCHED_OTHER);
        }
        CHECK(yeye__demote_new(before, nb) == 0);
        FAKE_ST(&g_rt_stop, 1);
        pthread_join(th, NULL);
        pthread_join(old_th, NULL);
        (void)sched_setscheduler(0, SCHED_OTHER, &sp);
    }
    CHECK(getrlimit(RLIMIT_RTPRIO, &r) == 0 && r.rlim_cur == old.rlim_max);
    printf("sched: under an rtprio %ld grant the open's SCHED_RR gives EPERM, its thread is SCHED_OTHER, the limit "
           "untouched; the fallback sets a new SCHED_RR thread back\n", (long)old.rlim_max);
    (void)setrlimit(RLIMIT_RTPRIO, &old);
#endif
}

static void test_table_path(void) {
#if defined(YEYE_TEST_FAKE)
    yeye_desc d;
    yeye_tracker* e = &g_e;
    fake_el* lib_state = F;
    yeye_eyelink_fns t;
    fake_el_fill(&t);
    F = fake_el_get_state();   /* this file's own copy */
    fake_el_reset();
    F->now = host_now;
    base_desc(&d);
    d.lib_path = NULL;
    d.eyelink_fns = &t;
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    {
        yeye_info info;
        yeye_info_get(e, &info);
        CHECK(strcmp(info.lib_path, "(desc.eyelink_fns)") == 0);
    }
    yeye_close(e);
    CHECK(F->opens == 1 && F->closes == 1);
    F = lib_state;
#endif
}

/* --- the virtual clock ---------------------------------------------------------------- */

/* On ysp/rt.h's virtual clock a time stands still until the driver thread
 * waits, so a wait that gives up on yrt_now_ns() never gives up while the
 * driver itself waits there (v0.6.2), and a yrt sleep on another thread
 * waits for the driver: the header's own threads sleep on the real counter
 * (v0.6.3). A broken part hangs instead of failing: a watchdog on the real
 * clock ends the process. It sleeps with the OS, for the same reason. */
static volatile int g_wd_stop = 0;
static const char* const g_wd_parts[] = { "yeye_wait_running, a connect that never completes",
                                          "the connect's command, the probe, a request",
                                          "yeye_newest on a held slot",
                                          "threaded: yeye_wait_running, a connect that never completes",
                                          "threaded: open, record, close while the reader sleeps",
                                          "threaded: close during a connect",
                                          "manual without desc.now: open, a command, close",
                                          "manual without desc.now: close while the connect helper sleeps",
                                          "manual without desc.now: a probe and a command unanswered" };
static volatile int g_wd_part = 0;   /* an index into g_wd_parts */
static int64_t g_wd_end = 0;   /* set before the watchdog starts */

/* real time off the virtual clock, for the watchdog and for a driver that
 * lets the header's threads run */
static void os_sleep_ms(int ms) {
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

/* the fake on the real counter: a tracker that answers in real time */
static int64_t real_now(void) { return yrt_real_ns(); }

#if defined(_WIN32)
static DWORD WINAPI watchdog_thread(LPVOID arg)
#else
static void* watchdog_thread(void* arg)
#endif
{
    (void)arg;
    while (!FAKE_LD(&g_wd_stop)) {
        if (yrt_real_ns() > g_wd_end) {
            printf("FAIL %s:%d: the virtual clock's part \"%s\" still waits after 20 s of real time\n", __FILE__,
                   __LINE__, g_wd_parts[FAKE_LD(&g_wd_part)]);
            fflush(stdout);
#if defined(_WIN32)
            ExitProcess(1);
#else
            _exit(1);
#endif
        }
        os_sleep_ms(20);
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

/* desc.now on the virtual clock, as a --sim run passes it */
static int64_t virtual_now(void* ctx) { (void)ctx; return yrt_now_ns(); }

#define REAL_WITHIN(t0, lo, hi, what)                                                             \
    do {                                                                                          \
        int64_t dt_ = yrt_real_ns() - (t0);                                                       \
        printf("  virtual clock: %s, %.3f ms of real time\n", what, (double)dt_ / 1e6);          \
        CHECKF(dt_ >= (lo) && dt_ <= (hi), "%s: %.1f ms of real time", what, (double)dt_ / 1e6); \
    } while (0)

static void test_virtual_clock(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_sample s;
    yeye_stats st;
    int64_t t0, v0;
    int rc;
#if defined(_WIN32)
    HANDLE wd;
#else
    pthread_t wd;
#endif
    g_wd_end = yrt_real_ns() + YRT_S(20);
#if defined(_WIN32)
    wd = CreateThread(NULL, 0, watchdog_thread, NULL, 0, NULL);
#else
    pthread_create(&wd, NULL, watchdog_thread, NULL);
#endif
    CHECK(yrt_virtual_begin(0) == 0);

    /* a connect that never completes: the open's wait ends on the real clock */
    FAKE_ST(&g_wd_part, 0);
    reset_all();
    FAKE_ST(&F->link_down, 1);
    base_desc(&d);
    d.manual = true;
    d.now = virtual_now;
    CHECK(yeye_open(e, &d));
    v0 = yrt_now_ns();
    t0 = yrt_real_ns();
    rc = yeye_wait_running(e, YRT_MS(50));
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(50), YRT_S(2), "yeye_wait_running(50 ms)");
    CHECK(yrt_now_ns() == v0);   /* the wait did not move the clock */
    yeye_close(e);

    /* a tracker that answers no command and no time request, as the fake's
     * replies wait for its clock (the virtual one): the connect's command
     * (screen_pixel_coords, 500 ms, on the connect helper), the first time
     * probe (5 ms, in yeye_poll), a command and a recording's start */
    FAKE_ST(&g_wd_part, 1);
    reset_all();
    F->reply_never = 1;
    F->record_delay_ms = 50;
    base_desc(&d);
    d.manual = true;
    d.now = virtual_now;
    t0 = yrt_real_ns();   /* before the open: the connect may start in it */
    CHECK(yeye_open(e, &d));
    rc = yeye_wait_running(e, YRT_S(5));
    CHECKF(rc == YEYE_RUNNING, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(500), YRT_S(3), "the open, its command unanswered");
    t0 = yrt_real_ns();
    rc = yeye_command(e, "x = 1", NULL, 0, YRT_MS(100));
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(100), YRT_S(2), "yeye_command(100 ms)");
    /* the reader ends the request at its deadline on desc.now: a frame
     * loop's wait moves the clock there */
    (void)yrt_sleep_ns(YRT_S(1));
    (void)yeye_poll(e);
    t0 = yrt_real_ns();
    rc = yeye_record_start(e, YRT_MS(100));
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(100), YRT_S(2), "yeye_record_start(100 ms)");
    /* the steps' cost reads the real counter (v0.6.3): the first probe
     * alone spun 5 ms in a step, where the virtual clock stood still */
    yeye_stats_get(e, &st);
    printf("  virtual clock: busy_ns %.3f ms\n", (double)st.busy_ns / 1e6);
    CHECKF(st.busy_ns >= YRT_MS(5), "busy_ns %lld", (long long)st.busy_ns);
    yeye_close(e);

    /* a slot a writer holds: yeye_newest() gives up after 50 us of real time */
    FAKE_ST(&g_wd_part, 2);
    {
        uint32_t keep = e->nseq;
        e->nseq = keep | 1u;
        t0 = yrt_real_ns();
        CHECK(!yeye_newest(e, &s));
        REAL_WITHIN(t0, YRT_US(50), YRT_MS(500), "yeye_newest");
        e->nseq = keep;
    }

    /* v0.6.3: the reader and the connect helper sleep on the real counter,
     * and a wait's naps do not move the virtual clock. Until v0.6.2 their
     * sleeps waited for the driver to move the clock, so a yeye_close() on
     * the driver joined a thread that never woke, and a wait without
     * desc.now jumped the clock in its naps and ran its time out at once.
     * Threaded, a connect that never completes */
    FAKE_ST(&g_wd_part, 3);
    reset_all();
    FAKE_ST(&F->link_down, 1);
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    v0 = yrt_now_ns();
    t0 = yrt_real_ns();
    rc = yeye_wait_running(e, YRT_MS(50));
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(50), YRT_S(2), "threaded: yeye_wait_running(50 ms)");
    CHECK(yrt_now_ns() == v0);
    t0 = yrt_real_ns();
    yeye_close(e);
    REAL_WITHIN(t0, 0, YRT_S(1), "threaded: yeye_close, the reader between tries");

    /* threaded, a tracker that answers in real time: the reader runs on its
     * real 500 us sleeps while the clock stands still; samples are stamped
     * on the virtual clock. Then a close while the reader sleeps */
    FAKE_ST(&g_wd_part, 4);
    reset_all();
    F->now = real_now;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    v0 = yrt_now_ns();
    t0 = yrt_real_ns();
    rc = yeye_wait_running(e, YRT_S(5));
    CHECKF(rc == YEYE_RUNNING, "%d", rc);
    REAL_WITHIN(t0, 0, YRT_S(3), "threaded: open to RUNNING");
    rc = yeye_record_start(e, YRT_S(2));
    CHECKF(rc == YEYE_OK, "%d", rc);
    os_sleep_ms(100);
    yeye_stats_get(e, &st);
    printf("  virtual clock: threaded, %llu samples in 100 ms of real time, busy_ns %.3f ms\n",
           (unsigned long long)st.samples, (double)st.busy_ns / 1e6);
    CHECKF(st.samples >= 50, "%llu samples", (unsigned long long)st.samples);
    CHECK(st.busy_ns > 0);
    CHECK(yrt_now_ns() == v0);
    t0 = yrt_real_ns();
    yeye_close(e);
    REAL_WITHIN(t0, 0, YRT_S(1), "threaded: yeye_close, the reader asleep");

    /* threaded, a close while the connect is in the library: the reader
     * stops, and the close waits for the open's 300 ms */
    FAKE_ST(&g_wd_part, 5);
    reset_all();
    F->open_block_ms = 300;
    base_desc(&d);
    CHECK(yeye_open(e, &d));
    /* in the open (a loaded runner can start the helper late) */
    t0 = yrt_real_ns() + YRT_S(5);
    while (FAKE_LD(&F->open_calls) == 0 && yrt_real_ns() < t0) os_sleep_ms(1);
    os_sleep_ms(50);
    t0 = yrt_real_ns();
    yeye_close(e);
    REAL_WITHIN(t0, YRT_MS(100), YRT_S(2), "threaded: yeye_close during a connect");

    /* manual mode without desc.now: yrt_now_ns() is the clock, the
     * connect runs on the helper, and the waits nap in real time */
    FAKE_ST(&g_wd_part, 6);
    reset_all();
    F->now = real_now;
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    v0 = yrt_now_ns();
    t0 = yrt_real_ns();
    rc = yeye_wait_running(e, YRT_S(5));
    CHECKF(rc == YEYE_RUNNING, "%d", rc);
    REAL_WITHIN(t0, 0, YRT_S(3), "manual without desc.now: open to RUNNING");
    rc = yeye_command(e, "x = 1", NULL, 0, YRT_S(2));
    CHECKF(rc == YEYE_OK, "%d", rc);
    CHECK(yrt_now_ns() == v0);
    t0 = yrt_real_ns();
    yeye_close(e);
    REAL_WITHIN(t0, 0, YRT_S(1), "manual without desc.now: yeye_close");

    /* manual mode without desc.now, a close while the connect helper naps
     * in the connect's command (the fake answers on the virtual clock,
     * which stands still): the close waits for the command's 500 ms */
    FAKE_ST(&g_wd_part, 7);
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    (void)yeye_poll(e);   /* starts the connect */
    /* the helper in the connect's command (a loaded runner can start it
     * late) */
    t0 = yrt_real_ns() + YRT_S(5);
    while (FAKE_LD(&F->n_cmds) == 0 && yrt_real_ns() < t0) os_sleep_ms(1);
    os_sleep_ms(50);
    t0 = yrt_real_ns();
    yeye_close(e);
    REAL_WITHIN(t0, YRT_MS(200), YRT_S(2), "manual without desc.now: yeye_close, the helper asleep");

    /* manual mode without desc.now, a tracker that answers nothing (the
     * fake on the clock that stands still): the connect's command ends
     * after 500 ms, the first probe in a yeye_poll() after 5 ms, and a
     * command's wait after its 100 ms, each on the real counter */
    FAKE_ST(&g_wd_part, 8);
    reset_all();
    base_desc(&d);
    d.manual = true;
    CHECK(yeye_open(e, &d));
    t0 = yrt_real_ns();
    rc = yeye_wait_running(e, YRT_S(5));
    CHECKF(rc == YEYE_RUNNING, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(500), YRT_S(3), "manual without desc.now: the open, its command unanswered");
    t0 = yrt_real_ns();
    (void)yeye_poll(e);
    REAL_WITHIN(t0, YRT_MS(5), YRT_S(1), "manual without desc.now: yeye_poll, the first probe unanswered");
    t0 = yrt_real_ns();
    rc = yeye_command(e, "x = 1", NULL, 0, YRT_MS(100));
    CHECKF(rc == YEYE_ERR_TIMEOUT, "%d", rc);
    REAL_WITHIN(t0, YRT_MS(100), YRT_S(2), "manual without desc.now: yeye_command(100 ms)");
    yeye_close(e);

    yrt_virtual_end();
    FAKE_ST(&g_wd_stop, 1);
#if defined(_WIN32)
    WaitForSingleObject(wd, INFINITE);
    CloseHandle(wd);
#else
    pthread_join(wd, NULL);
#endif
    reset_all();
}

/* --- measurements ------------------------------------------------------------------- */

static int64_t cpu_ns(void) {
#if defined(_WIN32)
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    return (int64_t)((((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) +
                      ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) * 100u);
#else
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

static uint64_t g_pushes = 0;
static void count_sink(void* ctx, const yin_event* ev) { (void)ctx; (void)ev; g_pushes++; }

static void measure(const char* what) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    int k;
    int all = what == NULL;
    printf("measurements (one run each; the machine quiet):\n");
    if (all || strcmp(what, "cpu") == 0)
    /* the reader's CPU at 2 kHz with gaze events: the process's CPU time
     * while this thread sleeps, per poll interval */
    for (k = 0; k < 2; k++) {
        int64_t c0, c1, w0, w1, b0;
        yeye_stats st;
        int j;
        reset_all();
        F->rate_hz = 2000;
        CHECK(yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem) == 0);
        base_desc(&d);
        d.stream = &g_stream;
        d.sink = count_sink;
        d.gaze_events = true;
        d.poll_ns = k == 0 ? YRT_US(500) : YRT_MS(1);
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
        CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
        sleep_ms(1000);
        yeye_stats_get(e, &st);
        b0 = st.busy_ns;
        c0 = cpu_ns();
        w0 = yrt_now_ns();
        for (j = 0; j < 100; j++) {
            yeye_sample buf[256];
            while (yeye_stream_read(&g_stream, buf, 256) > 0) {}
            sleep_ms(100);
        }
        c1 = cpu_ns();
        w1 = yrt_now_ns();
        yeye_stats_get(e, &st);
        printf("  reader, 2 kHz fake, gaze events on, poll %lld us, 10 s: process CPU %.2f %% of one core, "
               "reader steps %.2f %%; latency max %.0f us; %.1f Hz; stream drops %u\n",
               (long long)(d.poll_ns / 1000), 100.0 * (double)(c1 - c0) / (double)(w1 - w0),
               100.0 * (double)(st.busy_ns - b0) / (double)(w1 - w0), (double)st.latency_max_ns / 1000.0,
               st.measured_hz, yeye_stream_dropped(&g_stream));
        yeye_close(e);
    }
    /* the reader's CPU while its time requests give no usable pair: the
     * replies on time, 4 ms late (wider than max_width_ns's 2 ms), 5.0 to
     * 5.3 ms late (past the spin), and a reader preempted in every spin
     * (the fake stalls 6 ms in a read that finds no reply); not recording */
    if (all || strcmp(what, "probe_cpu") == 0)
    for (k = 0; k < 7; k++) {
        static const char* const name[7] = { "replies in 0.15 to 0.45 ms", "replies in 4 ms",
                                             "replies in 5.0 to 5.3 ms", "reads stalled 6 ms",
                                             "50 % of replies in 4 ms", "80 % of replies in 4 ms",
                                             "90 % of replies in 4 ms" };
        static const int wide[7] = { 0, 0, 0, 0, 50, 80, 90 };
        int64_t c0, c1, w0, w1, b0;
        yeye_stats st, s0;
        reset_all();
        if (k == 1) F->reply_min_us = 4000, F->reply_jit_us = 0;
        if (k == 2) F->reply_min_us = 5000, F->reply_jit_us = 300;
        if (k == 3) F->read_stall_ms = 6;
        F->reply_wide_pct = wide[k];
        F->reply_wide_us = 4000;
        base_desc(&d);
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
        sleep_ms(500);
        yeye_stats_get(e, &s0);
        b0 = s0.busy_ns;
        c0 = cpu_ns();
        w0 = yrt_now_ns();
        sleep_ms(10000);
        c1 = cpu_ns();
        w1 = yrt_now_ns();
        yeye_stats_get(e, &st);
        printf("  reader, %s, 10 s: process CPU %.2f %% of one core, reader steps %.2f %%; %llu requests, "
               "%llu timeouts, %llu back-offs, %u pairs refused, %.1f taken a second\n",
               name[k], 100.0 * (double)(c1 - c0) / (double)(w1 - w0),
               100.0 * (double)(st.busy_ns - b0) / (double)(w1 - w0),
               (unsigned long long)(st.probes - s0.probes), (unsigned long long)(st.probe_timeouts - s0.probe_timeouts),
               (unsigned long long)(st.probe_backoffs - s0.probe_backoffs), st.bracket.rejected - s0.bracket.rejected,
               (double)((st.bracket.pairs - s0.bracket.pairs) - (st.bracket.rejected - s0.bracket.rejected)) /
                   ((double)(w1 - w0) / 1e9));
        yeye_close(e);
    }
    /* yeye_newest: alone, and with the reader writing at 2 kHz */
    if (all || strcmp(what, "newest") == 0)
    for (k = 0; k < 2; k++) {
        int64_t t0, t1;
        int j, n = 10000000;
        yeye_sample s;
        memset(&s, 0, sizeof s);
        uint64_t sum = 0;
        reset_all();
        F->rate_hz = 2000;
        base_desc(&d);
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
        CHECK(yeye_record_start(e, YRT_S(1)) == YEYE_OK);
        sleep_ms(100);
        if (k == 0) {
            CHECK(yeye_record_stop(e, YRT_S(1)) == YEYE_OK);
            sleep_ms(50);
        }
        t0 = yrt_now_ns();
        for (j = 0; j < n; j++) {
            if (yeye_newest(e, &s)) sum += s.seq;
        }
        t1 = yrt_now_ns();
        printf("  yeye_newest: %.1f ns per call, %s (%llu)\n", (double)(t1 - t0) / n,
               k == 0 ? "no writer" : "reader writing at 2 kHz", (unsigned long long)(sum & 1u));
        yeye_close(e);
    }
    /* the header's part of a sink push: the event built and the call made,
     * into a sink that only adds */
    if (all || strcmp(what, "push") == 0) {
        yeye__item it;
        yeye_sample last;
        int64_t t0, t1;
        int j, n = 2000000;
        reset_all();
        base_desc(&d);
        d.manual = true;
        d.sink = count_sink;
        d.gaze_events = true;
        CHECK(yeye_open(e, &d));
        memset(&it, 0, sizeof it);
        it.kind = YEYE__ITEM_SAMPLE;
        it.tracked = YEYE_LEFT | YEYE_RIGHT;
        it.s.flags = YEYE_LEFT | YEYE_RIGHT;
        it.s.x[0] = it.s.x[1] = 1.0f;
        g_pushes = 0;
        t0 = yrt_now_ns();
        for (j = 0; j < n; j++) {
            it.dev_ns = (int64_t)j * 1000000;
            yeye__emit_sample(e, &it, t0, &last);
        }
        t1 = yrt_now_ns();
        printf("  a sample with gaze events (2 pushes, no map, no stream): %.1f ns, %.1f ns per push\n",
               (double)(t1 - t0) / n, (double)(t1 - t0) / (double)(g_pushes ? g_pushes : 1));
        yeye_close(e);
    }
    /* the map's error over 30 s at 1 kHz, 50 ppm, by the probes' period */
    if (all || strcmp(what, "map") == 0) {
        static const int64_t periods[] = { YRT_MS(100), YRT_MS(20), YRT_MS(10) };
        for (k = 0; k < 3; k++) {
            g_probe_ns = periods[k];
            printf("  probes every %lld ms + 0 to 10 ms:\n", (long long)(g_probe_ns / 1000000));
            test_run(1000, 50.0, 30, 0);
        }
        g_probe_ns = 0;
    }
}

/* v0.8.1, from the review of v0.7.0: a close during a connect ends its
 * setup between steps and logs what it read and sent; a reconnect that
 * the close ended writes the values back without a "link down" text; the
 * restore stops a recording that the tracker has and eye.h does not know
 * of; a value that is empty, blank or has a control byte is not written
 * back. */
static void test_close_connect(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    char v[256];
    int k, n0;
    int64_t t0, dt;

    /* reads that time out (700 ms): the close after the first one starts
     * waits for that one only, not for 3 reads and 2 commands */
    reset_all();
    ring_open();
    F->var_delay_ms = 700;
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = "sample_rate\nscreen_pixel_coords\ncalibration_type";
    d.commands = "calibration_type = HV5\nsample_rate = 500";
    CHECK(yeye_open(e, &d));
    for (k = 0; k < 2000 && FAKE_LD(&F->var_reads) < 1; k++) sleep_ms(1);
    CHECK(FAKE_LD(&F->var_reads) == 1);
    t0 = yrt_real_ns();
    yeye_close(e);
    dt = yrt_real_ns() - t0;
    CHECKF(dt < YRT_MS(900), "%lld ns", (long long)dt);   /* one read's 500 ms, not three */
    CHECK(F->var_reads == 1 && cmd_index("calibration_type", 0) < 0 && cmd_index("sample_rate", 0) < 0);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_SAVE, YEYE_ERR_TIMEOUT) == 1 && count_cmd_rec(YEYE_CMD_SAVE, YEYE_ERR_STATE) == 2);
    CHECK(count_cmd_rec(YEYE_CMD_RESTORE, YEYE_OK) == 0 && !find_text("link down"));

    /* the first connect's reads done, the close during its first command
     * (300 ms each; the fake logs a command when it is sent): the SAVE and
     * CONNECT records, then the value written back */
    reset_all();
    ring_open();
    F->cmd_delay_ms = 300;
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = "sample_rate";
    d.commands = "sample_rate = 500\ncalibration_type = HV5\ncalibration_type = HV9";
    CHECK(yeye_open(e, &d));
    for (k = 0; k < 3000 && cmd_index("sample_rate = 500", 0) < 0; k++) sleep_ms(1);
    CHECK(cmd_index("sample_rate = 500", 0) >= 0);
    t0 = yrt_real_ns();
    yeye_close(e);
    dt = yrt_real_ns() - t0;
    CHECKF(dt < YRT_MS(1500), "%lld ns", (long long)dt);
    CHECK(cmd_index("calibration_type = HV5", 0) < 0 && cmd_index("calibration_type = HV9", 0) < 0);
    k = cmd_index("sample_rate = 1000", 0);
    CHECK(k >= 0);
    fake_el__var_get_ext("sample_rate", v, sizeof v);
    CHECKF(strcmp(v, "1000") == 0, "%s", v);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_SAVE, YEYE_OK) == 1 && count_cmd_rec(YEYE_CMD_RESTORE, YEYE_OK) == 1);
    CHECK(count_cmd_rec(YEYE_CMD_CONNECT, YEYE_OK) >= 1 && find_text("sample_rate = 500"));
    CHECK(!find_text("link down"));

    /* a reconnect that the close ends: written back, no "link down" text */
    reset_all();
    ring_open();
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = "sample_rate";
    d.commands = "sample_rate = 500\ncalibration_type = HV5";
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    FAKE_ST(&F->link_down, 1);
    CHECK(wait_state(e, YEYE_LOST, 2000));
    F->cmd_delay_ms = 300;
    n0 = FAKE_LD(&F->n_cmds);
    FAKE_ST(&F->link_down, 0);
    for (k = 0; k < 5000 && cmd_index("sample_rate = 500", n0) < 0; k++) sleep_ms(1);
    CHECK(cmd_index("sample_rate = 500", n0) >= 0);
    yeye_close(e);
    CHECK(cmd_index("sample_rate = 1000", n0) >= 0);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_RESTORE, YEYE_OK) == 1 && !find_text("link down"));

    /* a recording the Host PC's operator started: stopped before the
     * restore (the fake refuses a sample rate while it records) */
    reset_all();
    ring_open();
    F->rate_rec_lock = 1;
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = "sample_rate";
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_command(e, "sample_rate = 500", NULL, 0, YRT_S(1)) == YEYE_OK);
    FAKE_ST(&F->mode, 4);
    FAKE_ST(&F->recording, 1);
    sleep_ms(120);   /* the reader's mode polls see it; its record state stays OFF */
    CHECK(yeye_record_state(e) == YEYE_RECORD_OFF);
    yeye_close(e);
    CHECK(!F->recording);
    fake_el__var_get_ext("sample_rate", v, sizeof v);
    CHECKF(strcmp(v, "1000") == 0, "%s", v);

    /* values that are not one line: an empty one, one with a CR and a
     * blank one are refused at the save; a line end at the end is left
     * out of the command written back, not out of the saved value */
    reset_all();
    ring_open();
    strcpy(F->var_name[0], "v_empty");
    F->var_val[0][0] = '\0';
    strcpy(F->var_name[1], "v_cr");
    strcpy(F->var_val[1], "1\r2");
    strcpy(F->var_name[2], "v_nl");
    strcpy(F->var_val[2], "7\r\n");
    strcpy(F->var_name[3], "v_blank");
    strcpy(F->var_val[3], "   \r\n");
    F->var_n = 4;
    base_desc(&d);
    d.ring = &g_ring;
    d.eyelink_restore = "v_empty\nv_cr\nv_nl\nv_blank";
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_ERR_ARG && v[0] == '\0');
    CHECK(yeye_eyelink_saved(e, 1, v, sizeof v) == YEYE_ERR_ARG && strcmp(v, "1\r2") == 0);
    CHECK(yeye_eyelink_saved(e, 2, v, sizeof v) == YEYE_OK && strcmp(v, "7\r\n") == 0);
    CHECK(yeye_eyelink_saved(e, 3, v, sizeof v) == YEYE_ERR_ARG && strcmp(v, "   \r\n") == 0);
    n0 = FAKE_LD(&F->n_cmds);
    yeye_close(e);
    CHECK(cmd_index("v_empty", n0) < 0 && cmd_index("v_cr", n0) < 0 && cmd_index("v_blank", n0) < 0);
    k = cmd_index("v_nl", n0);
    CHECKF(k >= 0 && strcmp(F->cmds[k], "v_nl = 7") == 0, "%s", k >= 0 ? F->cmds[k] : "(none)");
}

/* test_run, and once more when the map's p99 passed its bound */
static void test_run_map(int rate, double ppm, int seconds, int newest_readers) {
    g_map_retry = 1;
    g_map_again = 0;
    test_run(rate, ppm, seconds, newest_readers);
    g_map_retry = 0;
    if (g_map_again) test_run(rate, ppm, seconds, newest_readers);
}

/* v0.12.3: the connect's command wait on the helper (yeye__wait_poll)
 * reads its clocks before it looks for the answer (v0.10.0); with the old
 * order, a look that found none, then a clock read past the end, a helper
 * stalled between the two gave up on an answer that came in the stall
 * (eye-148). Manual mode, so the helper is the only thread but this one
 * that reads desc.now; its second read after the command went out is the
 * stall: the clock jumps 1 s, past the 500 ms wait, and with g_cmw_answer
 * the answer comes. Without it the same stall gives TIMEOUT (at once on an
 * idle machine, not after the real clock's 500 ms: the time printed). */
static volatile uint32_t g_cmw_armed, g_cmw_jumps;
static int g_cmw_reads, g_cmw_answer;
static int64_t cmdwait_now(void* ctx) {
    (void)ctx;
    if (!on_main() && yeye__ld(&g_cmw_armed) && FAKE_LD(&F->n_cmds) > 0 && ++g_cmw_reads == 2) {
        if (g_cmw_answer) F->cmd_at = 0;   /* the helper's thread: the fake's caller */
        yeye__st(&g_cmw_jumps, yeye__ld(&g_cmw_jumps) + 1u);
        yeye__st(&g_cmw_armed, 0u);
    }
    return yrt_now_ns() + (int64_t)yeye__ld(&g_cmw_jumps) * YRT_S(1);
}

static void test_cmd_wait_order(void) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    int answer;
    for (answer = 1; answer >= 0; answer--) {
        int64_t t0, dt;
        reset_all();
        ring_open();
        F->cmd_delay_ms = 10000;   /* no answer but the stall's */
        base_desc(&d);
        d.manual = true;
        d.ring = &g_ring;
        d.now = cmdwait_now;
        d.screen_w = d.screen_h = 0;   /* no screen_pixel_coords: one command, the test's */
        d.commands = "calibration_type = HV5";
        g_cmw_reads = 0;
        g_cmw_answer = answer;
        yeye__st(&g_cmw_jumps, 0u);
        yeye__st(&g_cmw_armed, 1u);
        t0 = yrt_real_ns();
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(5)) == YEYE_RUNNING);
        dt = yrt_real_ns() - t0;
        CHECKF(!yeye__ld(&g_cmw_armed) && yeye__ld(&g_cmw_jumps) == 1u, "answer %d: no stall", answer);
        yeye_stats_get(e, &st);
        yeye_close(e);
        ring_drain();
        printf("  the connect's command, its answer %s the helper's stall: %d failed, %.1f ms\n",
               answer ? "in" : "not in", (int)st.commands_failed, (double)dt / 1e6);
        if (answer) {
            CHECKF(st.commands_failed == 0, "%u", (unsigned)st.commands_failed);
            CHECK(count_cmd_rec(YEYE_CMD_CONNECT, YEYE_OK) == 1 && count_cmd_rec(YEYE_CMD_CONNECT, YEYE_ERR_TIMEOUT) == 0);
        } else {
            CHECKF(st.commands_failed == 1, "%u", (unsigned)st.commands_failed);
            CHECK(count_cmd_rec(YEYE_CMD_CONNECT, YEYE_ERR_TIMEOUT) == 1);
        }
    }
    yeye__st(&g_cmw_armed, 0u);
}

/* desc.commands (v0.7.0): sent at each connect after eye.h's own, logged,
 * counted when refused; the connect goes on. */
static void test_commands(void) {
    static const char cmds[] = "calibration_type = HV5\nbad thing\n\nsample_rate = 500\n";
    yeye_desc d;
    yeye_stats st;
    yeye_tracker* e = &g_e;
    char v[256], big[300], many[400];
    int k, n0;
    reset_all();
    ring_open();
    base_desc(&d);
    d.ring = &g_ring;
    d.commands = cmds;
    d.eyelink_restore = "sample_rate";
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(3)) == YEYE_RUNNING);
    /* the order: the restore's read, eye.h's screen_pixel_coords, then the
     * caller's commands in their order */
    k = cmd_index("screen_pixel_coords", 0);
    CHECK(k >= 0 && cmd_index("calibration_type = HV5", 0) == k + 1 && cmd_index("bad thing", 0) == k + 2 &&
          cmd_index("sample_rate = 500", 0) == k + 3);
    CHECK(yeye_eyelink_saved(e, 0, v, sizeof v) == YEYE_OK && strcmp(v, "1000") == 0);   /* read before the command */
    CHECK(yeye_eyelink_read(e, "sample_rate", v, sizeof v, YRT_S(1)) == YEYE_OK && strcmp(v, "500") == 0);
    yeye_stats_get(e, &st);
    CHECK(st.commands_failed == 1);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_CONNECT, YEYE_OK) == 2 && count_cmd_rec(YEYE_CMD_CONNECT, YEYE_ERR_TRACKER) == 1);
    CHECK(find_text("bad thing"));
    /* a reconnect sends them again, after eye.h's command again */
    n0 = FAKE_LD(&F->n_cmds);
    FAKE_ST(&F->link_down, 1);
    CHECK(wait_state(e, YEYE_LOST, 2000));
    FAKE_ST(&F->link_down, 0);
    CHECK(wait_state(e, YEYE_RUNNING, 3000));
    k = cmd_index("screen_pixel_coords", n0);
    CHECK(k >= 0 && cmd_index("calibration_type = HV5", n0) == k + 1);
    CHECK(count_cmd("calibration_type = HV5") == 2 && count_cmd("sample_rate = 500") == 2);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_CONNECT, YEYE_OK) == 4 && count_cmd_rec(YEYE_CMD_CONNECT, YEYE_ERR_TRACKER) == 2);
    yeye_close(e);
    /* the close puts back what the first connect read, not the commands' */
    fake_el__var_get_ext("sample_rate", v, sizeof v);
    CHECKF(strcmp(v, "1000") == 0, "%s", v);

    /* commands the tracker does not answer: TIMEOUT each, RUNNING anyway */
    reset_all();
    ring_open();
    F->cmd_delay_ms = 700;
    base_desc(&d);
    d.ring = &g_ring;
    d.commands = "calibration_type = HV5";
    CHECK(yeye_open(e, &d));
    CHECK(yeye_wait_running(e, YRT_S(4)) == YEYE_RUNNING);
    yeye_stats_get(e, &st);
    CHECK(st.commands_failed == 1);
    ring_drain();
    CHECK(count_cmd_rec(YEYE_CMD_CONNECT, YEYE_ERR_TIMEOUT) == 1);
    yeye_close(e);

    /* the open's checks */
    base_desc(&d);
    d.commands = "ok\na\tb";
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.commands[1]"));
    d.commands = "a\x7f";
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.commands[0]"));
    d.commands = "sample_rate = 500\r\n";
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.commands[0]"));
    memset(big, 'a', sizeof big);
    big[YEYE_TEXT_MAX] = '\0';   /* 241 characters */
    d.commands = big;
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "desc.commands[0]"));
    big[YEYE_TEXT_MAX - 1] = '\0';   /* 240: taken */
    CHECK(yeye_open(e, &d));
    yeye_close(e);
    many[0] = '\0';
    for (k = 0; k <= YEYE_COMMANDS_MAX; k++) snprintf(many + strlen(many), sizeof many - strlen(many), "x = %d\n", k);
    d.commands = many;   /* 17 */
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "at most 16"));
    d.commands = "\n";   /* none */
    CHECK(yeye_open(e, &d));
    yeye_close(e);
    /* the backends that take no command */
    d.commands = cmds;
    d.eyelink_fns = NULL;
    d.lib_path = NULL;
    d.address = "127.0.0.1";
    d.backend = YEYE_BACKEND_PUPIL_NEON;
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "takes no commands"));
    d.backend = YEYE_BACKEND_WEBCAM;
    CHECK(!yeye_open(e, &d) && strstr(yeye_error(e), "takes no commands"));
}

int main(int argc, char** argv) {
    int do_measure = argc > 1 && strcmp(argv[1], "--measure") == 0;
    const char* what = argc > 2 ? argv[2] : NULL;
#if defined(_WIN32)
    g_main_tid = GetCurrentThreadId();
#else
    g_main_th = pthread_self();
#endif
    F = fake_attach();
    fake_el_reset_ext();
    if (do_measure && what) {
        measure(what);
        return g_fail ? 1 : 0;
    }
    printf("ysp/eye.h %s, fake libeyelink_core %s\n", yeye_version(), g_lib ? g_lib : "(compiled in)");
    test_basics();
    test_text_numbers();
    test_loader();
    test_run_map(1000, 50.0, 6, 2);
    test_run_map(500, -20.0, 2, 0);
    test_variants();
    test_clamp_and_wrap();
    test_lifecycle();
    test_close_and_files();
    test_cal();
    test_cal_race();
    test_wait_stall();
    test_fail_message();
    test_newest_stall();
    test_silent_stall();
    test_publish_race();
    test_marks();
    test_read();
    test_restore();
    test_commands();
    test_cmd_wait_order();
    test_close_connect();
    test_connect();
    test_sched();
    test_table_path();
    test_virtual_clock();
    if (do_measure) measure(what);
    CHECK(F->overlap == 0);
    if (g_fail) {
        printf("eye_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("eye_test: all passed\n");
    return 0;
}
