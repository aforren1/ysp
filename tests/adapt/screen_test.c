/* screen_test.c - self-checking test for ysp/screen.h's core: prediction,
 * the snap rule, drops versus late targets, depth learning, estimated
 * records, the ring record, phases, wait_flip, the group calls, the errors,
 * the mode picker and the parameter table. No framework: it returns 0 when
 * every check passed and 1 after printing each failure.
 *
 * It needs no SDL, no display and no GPU: YSCR_NO_SDL builds the core
 * alone, and a scripted presenter (the Presenter extension interface) plays
 * a display with the depth, drops, path changes and missing statistics each
 * case asks for.
 *
 * The core and the script run on a virtual clock that only the test moves:
 * the header's YSCR__NOW() and YSCR__SLEEP_UNTIL() seam points at it.
 * So the host's scheduling cannot change a result, and preemption is a
 * scripted input (the thread loses N ns at a chosen point), not an
 * accident of a busy CI runner. One smoke test runs the simulated backend
 * in real time, with bounds a loaded runner meets.
 *
 *     gcc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror -O2 -Iinclude \
 *         -o screen_test tests/adapt/screen_test.c -lm -pthread && ./screen_test
 *     cl /nologo /W4 /WX /Iinclude tests\adapt\screen_test.c
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
/* getenv() is C4996 under /W4 /WX, and _dupenv_s() is not portable. */
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef YSCR_NO_SDL
#define YSCR_NO_SDL
#endif
/* The virtual clock. Starts far from 0, so no grid arithmetic meets it.
 * long long, not int64_t: no system header may come before ysp/rt.h,
 * which sets the feature macros glibc reads once. */
static int g_virtual = 1;
static long long g_vt = 1000000000000LL;
static long long vnow(void);
static void vsleep_until(long long t);
/* The header's clock reads go through hnow(), so test_wait_stall can stall
 * the caller at one of them; the scripted display's own reads do not. */
static long long hnow(void);
#define YSCR__NOW() ((int64_t)hnow())
#define YSCR__SLEEP_UNTIL(t, spin) vsleep_until((long long)(t))
/* the phases too: scripted costs are on the same clock */
#define YSCR__COST_NOW() ((int64_t)vnow())
/* The trigger worker's wake-up: recorded here, and run by the clock as it
 * passes, through the same function the worker thread calls. */
struct yscr_screen;
static void varm(struct yscr_screen* s, long long t);
#define YSCR__ARM(s, t)       varm((s), (long long)(t))
#define YSCR__WORKER_START(s) (1)
#define YSCR__WORKER_STOP(s)  ((void)(s))
/* The input bridge's doorbells: recorded here in the order rung, refused
 * while g_bell_refuse is set (SDL's queue full). Threads ring them. */
static int g_bell_refuse;
/* v0.22.0: set, the doorbell closes this screen from inside the push, as
 * an SDL event watch that closes would (unsupported: refused) */
struct yscr_screen;
static struct yscr_screen* g_bell_close;
/* v0.22.0: SDL_FlushEvents() calls, on the seam */
static int g_flushes;
#define YSCR__IN_FLUSH() ((void)g_flushes++)
static volatile long g_nbells;
static int g_bells[16384];
static int test_bell(int seq);
#define YSCR__DOORBELL(seq) test_bell(seq)
/* Text input as SDL would report it for the window: -1 = what the header
 * set (no other library), else 0 or 1 as another library left it. */
static int g_ti = -1;
#define YSCR__TEXT_INPUT_ACTIVE(s) (g_ti >= 0 ? g_ti : (s)->text_input)
/* The sync guard's fires, over every case: only the forced-off ones may
 * fire, so main() checks the total against the fires they expect. */
static int g_unsynced_fires;
#define YSCR__ON_UNSYNCED(s) ((void)(s), g_unsynced_fires++)
/* YSP_SETTLE as the header reads it: "off" for every case but the
 * settling ones, which set it (NULL = unset), so a developer's own
 * variable changes nothing here. */
static const char* g_env = "off";
static int test_getenv(const char* name, char* out, int cap);
#define YSCR__GETENV(name, out, cap) test_getenv((name), (out), (int)(cap))
/* How the window got the foreground, as the OS would have answered:
 * -1 = the header's own answer (n/a without a window). */
static int g_fg = -1;
#define YSCR__FOREGROUND(s) (g_fg >= 0 ? (uint32_t)g_fg : yscr__foreground(s))
/* The system's last vblank time (DWM's on Windows), for the grid after a
 * gap: 0 none, 1 the scripted display's newest vblank, 2 one 2 ms before
 * it (too far off the grid). */
static int g_sysvb_mode, g_sysvb_asked;
static void* g_sysvb_script;
static int test_sys_vblank(void* t);
#define YSCR__SYS_VBLANK(s, t) ((void)(s), test_sys_vblank((void*)(t)))

#define YSP_SCREEN_IMPLEMENTATION
#include "ysp/screen.h"

static long long vnow(void) { return g_virtual ? g_vt : (long long)yrt_now_ns(); }

/* test_wait_stall: the header's first clock read at or after g_stall_at
 * runs g_stall_fn once, before the read returns, as a caller preempted at
 * that read would find the world after the stall. */
static long long g_stall_at;
static int (*g_stall_when)(void);   /* set: it, not g_stall_at, picks the read */
static void (*g_stall_fn)(void);
static int g_stall_hits;
static long long hnow(void) {
    if (g_stall_fn && (g_stall_when ? g_stall_when() : vnow() >= g_stall_at)) {
        void (*f)(void) = g_stall_fn;
        g_stall_fn = NULL;
        g_stall_hits++;
        f();
    }
    return vnow();
}

static int test_getenv(const char* name, char* out, int cap) {
    int i;
    (void)name;
    if (!g_env) { out[0] = 0; return 0; }
    for (i = 0; g_env[i] && i < cap - 1; i++) out[i] = g_env[i];
    out[i] = 0;
    return g_env[i] ? -1 : 1;
}

static struct { yscr_screen* s; long long t; } g_armed[4];
/* Wake-ups armed from the frame thread, not from the worker's own run:
 * each is a submit, the bulk of what arming a trigger costs. */
static int g_in_worker, g_frame_arms;
static void varm(struct yscr_screen* s, long long t) {
    int i, free_i = -1;
    if (!g_in_worker) g_frame_arms++;
    for (i = 0; i < 4; i++) {
        if (g_armed[i].s == s) { g_armed[i].t = t; return; }
        if (!g_armed[i].s && free_i < 0) free_i = i;
    }
    if (free_i >= 0) { g_armed[free_i].s = s; g_armed[free_i].t = t; }
}
/* Fire every wake-up due by `to`, each at its own time, in time order. */
static void vrun(long long to) {
    for (;;) {
        int i, best = -1;
        for (i = 0; i < 4; i++)
            if (g_armed[i].s && g_armed[i].t <= to && (best < 0 || g_armed[i].t < g_armed[best].t)) best = i;
        if (best < 0) break;
        {
            yscr_screen* s = g_armed[best].s;
            long long t = g_armed[best].t;
            g_armed[best].s = NULL;
            if (t > g_vt) g_vt = t;
            g_in_worker = 1;
            yscr__trig_run(s, (int64_t)g_vt, 0);
            g_in_worker = 0;
        }
    }
}
static void vforget(yscr_screen* s) {
    int i;
    for (i = 0; i < 4; i++) if (g_armed[i].s == s) g_armed[i].s = NULL;
}
static void vsleep_until(long long t) {
    if (!g_virtual) { yrt_sleep_until(t, YRT_DEFAULT_SPIN_NS); return; }
    vrun(t);
    if (t > g_vt) g_vt = t;
}
/* The thread loses ns: preemption, or a slow frame */
static void vlose(int64_t ns) { vrun(g_vt + ns); g_vt += ns; }

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* the waits of the v0.22.0 refused-push case: one core must not starve */
#if defined(_WIN32)
#define TEST_YIELD() ((void)SwitchToThread())
#else
#include <sched.h>
#define TEST_YIELD() ((void)sched_yield())
#endif

/* ---------------------------------------------------------------- harness */

static int g_failures = 0;

static void fail(int line, const char* what) {
    fprintf(stderr, "screen_test: FAIL at line %d: %s\n", line, what);
    g_failures++;
}
static void fail_i(int line, const char* what, long long got, long long want) {
    fprintf(stderr, "screen_test: FAIL at line %d: %s (got %lld, want %lld)\n", line, what, got, want);
    g_failures++;
}
#define CHECK(cond) do { if (!(cond)) fail(__LINE__, #cond); } while (0)
#define CHECK_I(got, want) do { long long g_ = (long long)(got), w_ = (long long)(want); \
    if (g_ != w_) fail_i(__LINE__, #got " == " #want, g_, w_); } while (0)

#define P_NS 4000000          /* the scripted display's period: 250 Hz */

/* ------------------------------------------------------ scripted presenter */

#define MAX_ID 4096

typedef struct flight {
    uint64_t id;
    int64_t  count;
    int64_t  t;                   /* the flip's own time; 0 = its vblank's  */
    uint8_t  path;
    int      used;
    int      dup;                 /* a stale second statistic (script.dup) */
} flight;

typedef struct script {
    int64_t  t0;
    int      native;              /* honors target_count, as GLX OML does   */
    int      depth;               /* vblanks from present to flip           */
    uint8_t  path;
    uint64_t change_id;           /* from this present on: depth2, path2    */
    int      depth2;
    uint8_t  path2;
    int      flap;                /* > 0: from change_id on, the path and
                                   * depth switch every flap presents     */
    int      free_at_flip;        /* the slot frees at the flip, as on
                                   * COMPOSITION, not depth - 1 before    */
    int      path_lag;            /* the new path is reported this many
                                   * presents after change_id, as DXGI's
                                   * did 5 flips late in a window        */
    int      dup;                 /* each present is reported a second
                                   * time at the next vblank, on dup_path
                                   * with ONSET_PLANNED, as COMPOSITION
                                   * did in a window (stale)             */
    uint8_t  dup_path;
    uint64_t abort_at;            /* this present calls yscr_request_abort() */
    unsigned char drop[MAX_ID];   /* one extra vblank for this present     */
    unsigned char missing[MAX_ID];/* no statistic for this present          */
    unsigned char act[MAX_ID];    /* 1 skipped, 2 canceled, 3 no time with
                                   * OCCLUDED, 4 an ONSET_PLANNED time      */
    int64_t  preempt_next;        /* ns the next present call loses, after
                                   * the header planned its flip            */
    int64_t  gpu_ns[MAX_ID];      /* GPU work after the present call        */
    int64_t  gpu_done_t[MAX_ID];  /* when that work finished                */
    int64_t  t_off[MAX_ID];       /* added to the reported time: a panel
                                   * that stretches frames, or DXGI's
                                   * off-grid times of held frames         */
    int64_t  count_off[MAX_ID];   /* taken from the reported count: the
                                   * vblanks DXGI's count has lost so far  */
    int64_t  vb_off[MAX_ID];      /* per vblank count, nondecreasing: the
                                   * vblanks themselves come later, as a
                                   * panel's stretched refreshes do        */
    int      vsync_off;           /* a driver that forces vsync off: the
                                   * slot is free at once and a present
                                   * flips at once, reported as
                                   * 1: in the refresh it was presented in,
                                   *    at that refresh's vblank time;
                                   * 2: with the next vblank's count and the
                                   *    flip's own time, which follows the
                                   *    call by 0 to 3/4 of a period, as
                                   *    the GPU finishes (torn);
                                   * 3: at the next vblank, several presents
                                   *    in one refresh, each reported;
                                   * 4: as 3, only the newest of a refresh
                                   *    reported (the others discarded) */
    uint64_t max_id;
    /* codes as a draws_patch presenter got them, per present id */
    uint32_t code_seen[MAX_ID][3];
    flight   fl[8];
    int64_t  last_shown;
    int      opened, closed, presents;
} script;

static int64_t now_ns(void) { return vnow(); }

/* The time of vblank k. */
static int64_t sc_vt(const script* c, int64_t k) {
    return c->t0 + k * P_NS + (k <= 0 ? 0 : c->vb_off[k < MAX_ID ? k : MAX_ID - 1]);
}

/* The last vblank at or before t. */
static int64_t sc_count(const script* c, int64_t t) {
    int64_t d = t - c->t0;
    int64_t k = d >= 0 ? d / P_NS : -((-d + P_NS - 1) / P_NS);
    while (k > 0 && sc_vt(c, k) > t) k--;
    return k;
}

static int sc_open(void* ctx, const yscr_presenter_open* in, yscr_caps* caps, char* err, size_t cap) {
    script* c = (script*)ctx;
    (void)in; (void)err; (void)cap;
    c->t0 = now_ns();
    c->last_shown = -1;
    caps->kind = YSCR_FIXED_GRID;
    caps->period_ns = P_NS;
    caps->native_target = c->native != 0;
    caps->hw_onset = true;
    caps->max_in_flight = 1;
    caps->mode.w = 640;
    caps->mode.h = 480;
    caps->mode.refresh_num = 250;
    caps->mode.refresh_den = 1;
    caps->mode.period_ns = P_NS;
    c->opened++;
    return YSCR_OK;
}

static void sc_close(void* ctx) { ((script*)ctx)->closed++; }

static int sc_second(const script* c, uint64_t id) {
    if (!c->change_id || id < c->change_id) return 0;
    return c->flap > 0 ? (int)(((id - c->change_id) / (uint64_t)c->flap) % 2 == 0) : 1;
}
static int sc_depth(const script* c, uint64_t id) {
    return sc_second(c, id) ? c->depth2 : c->depth;
}

/* The slot frees depth - 1 vblanks before the flip, as DXGI's waitable
 * object does on a composed path. */
static int sc_acquire(void* ctx, int64_t deadline_ns, yscr_vblank* newest) {
    script* c = (script*)ctx;
    int i;
    int64_t until = 0;
    (void)deadline_ns;
    if (c->vsync_off) { newest->t_ns = 0; return YSCR_OK; }
    for (i = 0; i < 8; i++) {
        if (!c->fl[i].used) continue;
        {
            int64_t free_at = sc_vt(c, c->fl[i].count - (c->free_at_flip ? 1 : sc_depth(c, c->fl[i].id)) + 1);
            if (free_at > until) until = free_at;
        }
    }
    if (until > now_ns()) vsleep_until(until);
    newest->t_ns = 0;
    return YSCR_OK;
}

static int sc_present(void* ctx, const yscr_present_req* req) {
    script* c = (script*)ctx;
    int i, depth = sc_depth(c, req->present_id);
    int64_t shown;
    if (c->preempt_next) { vlose(c->preempt_next); c->preempt_next = 0; }
    if (c->vsync_off) {
        int64_t k = sc_count(c, now_ns());
        shown = c->vsync_off == 1 ? k : k + 1;
        for (i = 0; i < 8; i++)
            if (c->vsync_off == 4 && c->fl[i].used && c->fl[i].count == shown && c->fl[i].id < MAX_ID)
                c->missing[c->fl[i].id] = 1;
        for (i = 0; i < 8; i++) {
            if (c->fl[i].used) continue;
            c->fl[i].used = 1;
            c->fl[i].id = req->present_id;
            c->fl[i].count = shown;
            c->fl[i].t = c->vsync_off == 2
                ? now_ns() + (int64_t)(((req->present_id * 2654435761u) >> 8) % (uint64_t)(3 * P_NS / 4)) : 0;
            c->fl[i].path = c->path;
            c->fl[i].dup = 0;
            break;
        }
        c->last_shown = shown;
        c->presents++;
        return YSCR_OK;
    }
    shown = sc_count(c, now_ns()) + depth;
    if (req->present_id < MAX_ID) {
        int64_t done = now_ns() + c->gpu_ns[req->present_id];
        c->gpu_done_t[req->present_id] = done;
        if (c->gpu_ns[req->present_id]) shown = sc_count(c, done) + depth;   /* the GPU decides */
        if (req->present_id > c->max_id) c->max_id = req->present_id;
        {
            int k;
            for (k = 0; k < req->n_codes && k < 3; k++)
                c->code_seen[req->present_id][k] = req->codes[k].px ? req->codes[k].px[0] : req->codes[k].value;
        }
    }
    if (c->native && req->target_count > shown) shown = req->target_count;
    if (shown <= c->last_shown) shown = c->last_shown + 1;
    if (req->present_id < MAX_ID && c->drop[req->present_id]) shown++;
    c->last_shown = shown;
    for (i = 0; i < 8; i++) {
        if (c->fl[i].used) continue;
        c->fl[i].used = 1;
        c->fl[i].id = req->present_id;
        c->fl[i].count = shown;
        c->fl[i].t = 0;
        c->fl[i].path = sc_second(c, req->present_id) ? c->path2 : c->path;
        if (c->path_lag && !c->flap && req->present_id >= c->change_id &&
            req->present_id < c->change_id + (uint64_t)c->path_lag)
            c->fl[i].path = c->path;
        c->fl[i].dup = 0;
        break;
    }
    for (i = 0; c->dup && i < 8; i++) {
        if (c->fl[i].used) continue;
        c->fl[i].used = 1;
        c->fl[i].id = req->present_id;
        c->fl[i].count = shown + 1;
        c->fl[i].t = 0;
        c->fl[i].path = c->dup_path;
        c->fl[i].dup = 1;
        break;
    }
    if (c->abort_at && req->present_id == c->abort_at) yscr_request_abort();
    c->presents++;
    return YSCR_OK;
}

/* When a flight flips: its vblank, or its own time, plus a stretch. */
static int64_t sc_flip_t(const script* c, const flight* f) {
    return (f->t ? f->t : sc_vt(c, f->count)) + (f->id < MAX_ID ? c->t_off[f->id] : 0);
}

static int sc_completions(void* ctx, yscr_vblank* out, int cap) {
    script* c = (script*)ctx;
    int n = 0;
    int64_t now = now_ns();
    for (;;) {   /* oldest first */
        int i, best = -1;
        for (i = 0; i < 8; i++)
            if (c->fl[i].used && sc_flip_t(c, &c->fl[i]) <= now &&
                (best < 0 || c->fl[i].id < c->fl[best].id ||
                 (c->fl[i].id == c->fl[best].id && sc_flip_t(c, &c->fl[i]) < sc_flip_t(c, &c->fl[best])))) best = i;
        if (best < 0 || n >= cap) break;
        c->fl[best].used = 0;
        if (c->fl[best].id < MAX_ID && c->missing[c->fl[best].id]) continue;
        out[n].present_id = c->fl[best].id;
        out[n].t_ns = sc_flip_t(c, &c->fl[best]);
        out[n].count = c->fl[best].count - (c->fl[best].id < MAX_ID ? c->count_off[c->fl[best].id] : 0);
        out[n].path = c->fl[best].path;
        out[n].flags = c->fl[best].dup ? YSCR_FLIP_ONSET_PLANNED : 0;
        if (c->fl[best].id < MAX_ID && !c->fl[best].dup) switch (c->act[c->fl[best].id]) {
        case 1: out[n].flags = YSCR_FLIP_SKIPPED; out[n].t_ns = 0; break;
        case 2: out[n].flags = YSCR_FLIP_CANCELED; out[n].t_ns = 0; break;
        case 3: out[n].flags = YSCR_FLIP_OCCLUDED; out[n].t_ns = 0; break;
        case 4: out[n].flags = YSCR_FLIP_ONSET_PLANNED; break;
        default: break;
        }
        out[n].tier = 0;
        out[n].reserved_ = 0;
        n++;
    }
    return n;
}

static int test_sys_vblank(void* t) {
    script* c = (script*)g_sysvb_script;
    g_sysvb_asked++;
    if (!c || !g_sysvb_mode) return 0;
    *(int64_t*)t = sc_vt(c, sc_count(c, now_ns())) - (g_sysvb_mode == 2 ? 2000000 : 0);
    return 1;
}

static uint64_t sc_gpu_done(void* ctx) {
    script* c = (script*)ctx;
    uint64_t id, best = 0;
    for (id = 1; id <= c->max_id && id < MAX_ID; id++) if (c->gpu_done_t[id] <= now_ns()) best = id; else break;
    return best;
}

static const yscr_presenter g_scripted = {
    YSCR_PRESENTER_VERSION, "scripted", false, false, false,
    sc_open, sc_close, sc_acquire, sc_present, sc_completions, NULL, NULL, NULL, sc_gpu_done
};
/* The same display, drawing the patch and the codes itself. */
static const yscr_presenter g_scripted_codes = {
    YSCR_PRESENTER_VERSION, "scripted", false, false, true,
    sc_open, sc_close, sc_acquire, sc_present, sc_completions, NULL, NULL, NULL, sc_gpu_done
};

/* ------------------------------------------------------------------ ring */

static unsigned char g_ring_mem[YRT_RING_BYTES(4096)];
static yrt_ring g_ring;
static yrt_event g_ev[4096];

static void ring_reset(void) {
    yrt_ring_desc d;
    d.memory = g_ring_mem;
    d.bytes = sizeof g_ring_mem;
    if (!yrt_ring_open(&g_ring, &d)) fail(__LINE__, "ring open");
}

static int ring_drain(void) {
    int n = yrt_ring_drain(&g_ring, g_ev, 4096);
    return n < 0 ? 0 : n;
}

/* desc.depth and desc.depth_learn for the next open_scripted() */
static int g_pin, g_learn;

static bool open_scripted(yscr_screen* s, script* c, double lead, uint32_t index) {
    yscr_desc d;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = c;
    d.ring = &g_ring;
    d.display_index = index;
    d.lead = lead;
    d.depth = g_pin;
    d.depth_learn = g_learn != 0;
    return yscr_open(s, &d);
}

/* The YSCR_EV_DEPTH records in g_ev[0..n): their count, and the last one. */
static int depth_events(int n, yrt_event* last) {
    int j, k = 0;
    for (j = 0; j < n; j++)
        if (g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_DEPTH) {
            k++;
            if (last) *last = g_ev[j];
        }
    return k;
}

static void busy_until(int64_t t) {
    if (g_virtual) { if (t > g_vt) g_vt = t; return; }
    while (now_ns() < t) { }
}

/* ------------------------------------------------------------- the cases */

/* Prediction is exact on a clean grid, and the ring carries the record. */
static void test_prediction_and_ring(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    int i, checked = 0, late = 0, n, flips = 0;
    int64_t pred[200];
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    ring_drain();
    for (i = 0; i < 200; i++) {
        yscr_record out;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(f.index, i);
        CHECK_I(f.period, P_NS);
        CHECK_I((f.onset - c.t0) % P_NS, 0);
        /* the first vblank a present now can make, not a later one */
        CHECK(f.onset - now_ns() <= (int64_t)c.depth * P_NS);
        pred[i] = f.onset;
        if (i > 1) CHECK(f.last != NULL);
        yscr_mark(&s, YSCR_PHASE_EVALUATE);
        CHECK_I(yscr_flip_at(&s, f.onset, &out), YSCR_OK);
        CHECK_I(out.index, i);
        CHECK_I(out.target, f.onset);
        CHECK(out.flags & YSCR_FLIP_PENDING);
        if (!(out.flags & YSCR_FLIP_LATE_TARGET)) CHECK_I(out.planned, f.onset);
    }
    yscr_close(&s);
    CHECK_I(c.closed, 1);
    n = ring_drain();
    for (i = 0; i < n; i++) {
        const yrt_event* e = &g_ev[i];
        uint32_t idx, flags;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        flips++;
        CHECK_I(e->aux, 3);
        idx = e->u.u32[9];
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        CHECK_I(YSCR_EV_PATH_OF(e->u.u16[5]), YSCR_PATH_OVERLAY);
        CHECK_I(YSCR_EV_TIER_OF(e->u.u16[5]), (flags & YSCR_FLIP_ESTIMATED) ? YSCR_TIER_3 : YSCR_TIER_1);
        if (idx >= 200) { fail(__LINE__, "record index out of range"); continue; }
        CHECK_I(e->u.i64[0], pred[idx]);
        CHECK(!(flags & YSCR_FLIP_PENDING));
        if (flags & YSCR_FLIP_LATE_TARGET) { late++; continue; }
        CHECK_I(e->u.u16[4], 0);                       /* dropped */
        CHECK_I((int64_t)e->t_ns, pred[idx]);          /* onset exactly predicted */
        checked++;
    }
    CHECK_I(flips, 200);
    CHECK(checked >= 150);
    if (late) printf("  prediction: %d of 200 frames late on this machine (skipped)\n", late);
}

/* An injected drop is a drop, a busy frame is a late target, and neither
 * moves the depth. */
static void test_drop_and_late(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    yscr_record rec[60];
    int i, j, n;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    /* warmup used ids 1..6; frame k has id 7 + k */
    c.drop[7 + 20] = 1;
    for (i = 0; i < 60; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i == 40) busy_until(f.onset + P_NS / 2);   /* past its vblank */
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    memset(rec, 0, sizeof rec);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        if (idx < 60) {
            rec[idx].dropped = e->u.u16[4];
            rec[idx].flags = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
            rec[idx].onset = (int64_t)e->t_ns;
            rec[idx].target = e->u.i64[0];
        }
    }
    if (!(rec[20].flags & YSCR_FLIP_LATE_TARGET)) {
        CHECK_I(rec[20].dropped, 1);
        CHECK_I(rec[20].onset - rec[20].target, P_NS);
    }
    CHECK(rec[40].flags & YSCR_FLIP_LATE_TARGET);
    CHECK_I(rec[40].dropped, 0);
    CHECK_I(rec[40].onset - rec[40].target, P_NS);
    /* One drop is not a new depth: the frames after it are on time, not
     * early, and the late frame is not either. */
    for (i = 21; i < 60; i++) {
        if (i == 40 || (rec[i].flags & YSCR_FLIP_LATE_TARGET)) continue;
        CHECK_I(rec[i].dropped, 0);
        CHECK(!(rec[i].flags & YSCR_FLIP_EARLY));
        CHECK_I(rec[i].onset, rec[i].target);
    }
}

/* A path change brings the new path's depth, at once (DEPTH). */
static void test_depth(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    int i, j, n, path_events = 0, after_ok = 0;
    uint32_t dropped[80];
    uint16_t flags[80];
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    c.change_id = 7 + 30;
    c.depth2 = 2;
    c.path2 = YSCR_PATH_COMPOSED;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 80; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    {
        char line[512];
        CHECK(yscr_describe(&s, line, sizeof line) > 0);
        CHECK(strstr(line, "depth=2(path,1 changes)") != NULL);
    }
    yscr_close(&s);
    memset(dropped, 0, sizeof dropped);
    memset(flags, 0, sizeof flags);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source == YRT_SRC_SCREEN && e->kind == YSCR_EV_PATH && e->u.u16[1] == YSCR_PATH_COMPOSED) path_events++;
        if (e->source == YRT_SRC_SCREEN && e->kind == YSCR_EV_FLIP && e->u.u32[9] < 80) {
            dropped[e->u.u32[9]] = e->u.u16[4];
            flags[e->u.u32[9]] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
        }
    }
    CHECK_I(path_events, 1);
    {   /* open, then the path: two records, the second from 1 to 2 */
        yrt_event last;
        memset(&last, 0, sizeof last);
        CHECK_I(depth_events(n, &last), 2);
        CHECK_I(last.u.u16[0], 1);
        CHECK_I(last.u.u16[1], 2);
        CHECK_I(last.u.u16[2], YSCR_DEPTH_PATH);
        CHECK_I(last.u.u16[3], YSCR_PATH_COMPOSED);
        CHECK_I(last.aux, 3);
        CHECK(last.u.i64[1] >= 28 && last.u.i64[1] <= 32);   /* the first flip on the new path */
    }
    if (getenv("YSCR_TEST_TRACE"))
        for (i = 26; i < 42; i++) printf("  depth case: frame %d dropped %u flags 0x%x\n", i, dropped[i], flags[i]);
    /* Frames 30 and 31 were predicted at depth 1 and drop. The change is
     * known from frame 30's statistic, and a new path is adopted on one
     * vote, so from frame 32 on all are on time. */
    if (!(flags[30] & YSCR_FLIP_LATE_TARGET)) CHECK_I(dropped[30], 1);
    for (i = 32; i < 80; i++)
        if (!(flags[i] & YSCR_FLIP_LATE_TARGET)) { CHECK_I(dropped[i], 0); after_ok++; }
    CHECK(after_ok >= 36);
    for (i = 5; i < 30; i++)
        if (!(flags[i] & YSCR_FLIP_LATE_TARGET)) CHECK_I(dropped[i], 0);
}

/* A backend that shows a frame at its target cannot show a smaller depth
 * by an on-time flip. Case 0: three misses. Case 1: the display really
 * needs 2 from the misses on, on the same path, and frees its slot at the
 * flip. Case 2: the same, but the slot frees a vblank early, as DXGI
 * composed does. A random wait of up to a quarter period before each flip
 * gives the slack a spread, as a real frame loop has.
 * The default (learn 0): misses are drops and never change the depth, so
 * case 0 costs nothing after the misses, and in cases 1 and 2 every frame
 * drops: such a display needs desc.depth = 2.
 * The learner (learn 1, desc.depth_learn): three misses raise the depth,
 * and the slack seen before them lowers it again within a few flips, with
 * no miss (COMPOSITION ran at half rate without this); in cases 1 and 2 the
 * old evidence may cost one miss, which clears it, and then no more. */
static void test_native_depth(int case_, int learn) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    enum { N = 400, K = 60 };
    static uint32_t dropped[N];
    static uint16_t flags[N];
    static int64_t onset[N];
    int i, j, n, late = 0, drops_after = 0, drops_end = 0, half = 0, steady = 0, behind = 0;
    int64_t prev_vb = 0;
    uint32_t rng = 99u + (uint32_t)case_;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    if (case_ == 0) {
        c.drop[7 + K] = c.drop[7 + K + 1] = c.drop[7 + K + 2] = 1;
    } else {
        c.change_id = 7 + K;
        c.depth2 = 2;
        c.path2 = YSCR_PATH_INDEPENDENT;   /* same path: no path event */
        c.free_at_flip = case_ == 1;
    }
    ring_reset();
    g_learn = learn;
    CHECK(open_scripted(&s, &c, 0, 3));
    g_learn = 0;
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        /* never a vblank a flip in flight already has */
        if (i && f.vblank <= prev_vb) behind++;
        prev_vb = f.vblank;
        rng = rng * 1664525u + 1013904223u;
        busy_until(now_ns() + (int64_t)((rng >> 8) % (P_NS / 4)));
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    CHECK_I(behind, 0);
    memset(dropped, 0, sizeof dropped);
    memset(flags, 0, sizeof flags);
    memset(onset, 0, sizeof onset);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source == YRT_SRC_SCREEN && e->kind == YSCR_EV_FLIP && e->u.u32[9] < N) {
            dropped[e->u.u32[9]] = e->u.u16[4];
            flags[e->u.u32[9]] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
            onset[e->u.u32[9]] = (int64_t)e->t_ns;
        }
    }
    /* frames before K are on time at depth 1; from K, case 1 and 2 miss
     * until three misses raise the depth */
    for (i = K + 3; i < N; i++) {
        if (flags[i] & YSCR_FLIP_LATE_TARGET) { late++; continue; }
        if (dropped[i]) { drops_after++; if (i >= N - 150) drops_end++; }
        /* a gap that ends on a LATE_TARGET frame is the caller's lateness */
        if (i + 1 < N && !(flags[i + 1] & YSCR_FLIP_LATE_TARGET) && onset[i + 1] - onset[i] == 2 * P_NS) half++;
    }
    for (i = N - 40; i < N - 1; i++) {
        int64_t want = case_ == 1 ? 2 * P_NS : P_NS;   /* one in flight, slot at the flip */
        if (!(flags[i + 1] & YSCR_FLIP_LATE_TARGET) && onset[i + 1] - onset[i] == want) steady++;
    }
    CHECK(steady >= 30);
    if (!learn) {
        CHECK_I(depth_events(n, NULL), 1);   /* open's */
        if (case_ == 0) {
            CHECK_I(drops_after, 0);
            CHECK_I(half, 0);
        } else {
            CHECK(drops_end >= 140);   /* misses stay misses */
        }
    } else if (case_ == 0) {
        CHECK_I(drops_after, 0);
        /* back to one frame per vblank within a few flips: 7 or 14 here, as
         * the streak of 4 can break on a slack with little evidence */
        CHECK(half <= 20);
    } else {
        CHECK(drops_after <= 1);   /* at most the miss that clears the evidence */
        CHECK_I(drops_end, 0);
    }
    if (late) printf("  native depth %d/%d: %d frames late on this machine\n", case_, learn, late);
    if (getenv("YSCR_TEST_TRACE"))
        printf("  native depth %d/%d: drops after the misses %d, half-rate gaps %d\n", case_, learn, drops_after, half);
}

/* v0.4.4: misses never change the depth by default (DEPTH). Episodes of 3
 * frames in a row with GPU work that ends 0.6 period after the vblank
 * they were planned for, the present on time: on DXGI_FLIP v0.4.3 took
 * depth 2 from them (three flips in a row at 2) and the next frames showed
 * early; on a backend that holds frames its learner raised the depth and
 * the loop ran slow until evidence lowered it. Now the heavy frames are
 * drops, every other frame is on time, the loop keeps one frame per
 * vblank, and the ring has one depth record: open's. With learn set
 * (desc.depth_learn) the depth rises, as v0.4.3's did. */
static void test_depth_misses(int native, int learn) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 240 };
    static int64_t onset[N], target[N];
    static uint32_t dropped[N];
    static uint16_t flags[N];
    static unsigned char heavy[N];
    int i, j, n, other_drops = 0, early = 0, gaps = 0, raised = 0;
    yrt_event last;
    memset(&c, 0, sizeof c);
    memset(heavy, 0, sizeof heavy);
    c.depth = 1;
    c.native = native;
    c.path = native ? YSCR_PATH_INDEPENDENT : YSCR_PATH_OVERLAY;
    c.free_at_flip = native;   /* COMPOSITION frees its slot at the flip */
    ring_reset();
    g_learn = learn;
    CHECK(open_scripted(&s, &c, 0, 2));
    g_learn = 0;
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i >= 40 && i % 60 >= 40 && i % 60 < 43) {
            /* the GPU ends 0.6 period after the vblank planned */
            c.gpu_ns[s.next_id + 1] = f.onset - now_ns() + 3 * P_NS / 5;
            heavy[i] = 1;
        }
        CHECK_I(yscr_flip(&s), YSCR_OK);
        if (s.depth != 1) raised = 1;
    }
    yscr_close(&s);
    memset(onset, 0, sizeof onset);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        if (idx >= N) continue;
        onset[idx] = (int64_t)e->t_ns;
        target[idx] = e->u.i64[0];
        dropped[idx] = e->u.u16[4];
        flags[idx] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
    }
    for (i = 30; i < N; i++) {
        if (flags[i] & YSCR_FLIP_EARLY) early++;
        if (heavy[i]) { CHECK(dropped[i] >= 1); continue; }
        if (dropped[i] || (flags[i] & YSCR_FLIP_LATE_TARGET)) other_drops++;
        /* a frame after a heavy one may wait for its slot */
        if (i + 1 < N && !heavy[i - 1] && !heavy[i + 1] && onset[i + 1] - onset[i] != P_NS) gaps++;
    }
    if (getenv("YSCR_TEST_TRACE"))
        printf("  depth misses %d/%d: depth raised %d, early %d, other frames dropped or late %d, gaps %d\n",
               native, learn, raised, early, other_drops, gaps);
    if (!learn) {
        CHECK_I(raised, 0);
        CHECK_I(early, 0);
        CHECK_I(other_drops, 0);
        CHECK_I(gaps, 0);
        memset(&last, 0, sizeof last);
        CHECK_I(depth_events(n, &last), 1);
        CHECK_I(last.u.u16[0], 0);
        CHECK_I(last.u.u16[1], 1);
        CHECK_I(last.u.u16[2], YSCR_DEPTH_OPEN);
        CHECK_I(last.u.i64[1], -1);
        CHECK_I(last.aux, 2);
    } else {
        CHECK_I(raised, 1);   /* the learner's rule, as before */
        CHECK(depth_events(n, NULL) >= 2);
        if (!native) CHECK(early >= 1);   /* v0.4.3's early flips after heavy frames */
    }
    (void)target;
}

/* The depth follows the path on a backend that holds frames, both ways:
 * independent flip 1, composed 2, back to 1 at once. v0.4.3 started at 1
 * and kept 2 on the fast path until slack evidence lowered it. */
static void test_depth_path_native(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 240 };
    static int64_t onset[N];
    static uint8_t path[N];
    int i, j, n, k = 0, slow = 0, fast_frames = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    c.change_id = 60;
    c.flap = 60;
    c.depth2 = 2;
    c.path2 = YSCR_PATH_COMPOSED;
    c.free_at_flip = 1;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    CHECK_I(s.depth, 1);
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    memset(onset, 0, sizeof onset);
    memset(path, 0, sizeof path);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN) continue;
        if (e->kind == YSCR_EV_DEPTH && k++ > 0) {
            /* every change after open's is the path's, 1 to 2 or 2 to 1 */
            CHECK_I(e->u.u16[2], YSCR_DEPTH_PATH);
            CHECK_I(e->u.u16[1], e->u.u16[3] == YSCR_PATH_COMPOSED ? 2 : 1);
            CHECK_I(e->u.u16[0] + e->u.u16[1], 3);
        }
        if (e->kind == YSCR_EV_FLIP && e->u.u32[9] < N) {
            onset[e->u.u32[9]] = (int64_t)e->t_ns;
            path[e->u.u32[9]] = (uint8_t)YSCR_EV_PATH_OF(e->u.u16[5]);
        }
    }
    CHECK(k >= 4);   /* open, and at least 3 path changes */
    /* on the fast path, once two frames in a row are on it: one frame
     * per vblank, not the half rate a stuck depth of 2 gives */
    for (i = 2; i + 1 < N; i++)
        if (path[i - 2] == YSCR_PATH_INDEPENDENT && path[i - 1] == YSCR_PATH_INDEPENDENT &&
            path[i] == YSCR_PATH_INDEPENDENT && path[i + 1] == YSCR_PATH_INDEPENDENT) {
            fast_frames++;
            if (onset[i + 1] - onset[i] != P_NS) slow++;
        }
    CHECK(fast_frames >= 100);
    CHECK_I(slow, 0);

    /* open on the composed path: its depth, 2, at once and on time; v0.4.3
     * started at 1 and dropped the first 3 frames */
    memset(&c, 0, sizeof c);
    c.depth = 2;
    c.native = 1;
    c.path = YSCR_PATH_COMPOSED;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    CHECK_I(s.depth, 2);
    for (i = 0; i < 20; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++)
        if (g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_FLIP)
            CHECK_I(g_ev[j].u.u16[4], 0);
}

/* A path's depth measured at open wins over the table: a DXGI-like path
 * reported as independent flip that shows at 2 (a display the table does
 * not describe) keeps 2 when the path comes back to it after a change. */
static void test_depth_measured(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 200 };
    static uint32_t dropped[N];
    static uint16_t flags[N];
    static uint8_t path[N];
    int i, j, n, bad = 0, back = 0;
    memset(&c, 0, sizeof c);
    c.depth = 2;
    c.path = YSCR_PATH_INDEPENDENT;
    c.change_id = 40;
    c.flap = 40;
    c.depth2 = 2;
    c.path2 = YSCR_PATH_COMPOSED;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    CHECK_I(s.depth, 2);
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    memset(dropped, 0, sizeof dropped);
    memset(flags, 0, sizeof flags);
    memset(path, 0, sizeof path);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP || e->u.u32[9] >= N) continue;
        dropped[e->u.u32[9]] = e->u.u16[4];
        flags[e->u.u32[9]] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
        path[e->u.u32[9]] = (uint8_t)YSCR_EV_PATH_OF(e->u.u16[5]);
    }
    for (i = 2; i < N; i++) {
        if (path[i] != YSCR_PATH_INDEPENDENT || path[i - 1] != YSCR_PATH_INDEPENDENT ||
            path[i - 2] != YSCR_PATH_INDEPENDENT) continue;
        if (i > 60) back++;
        if (dropped[i] || (flags[i] & YSCR_FLIP_EARLY)) bad++;
    }
    CHECK(back >= 50);
    CHECK_I(bad, 0);
}

/* v0.4.4: no OS time during open's black frames (a window covered at
 * open; COMPOSITION's first statistics came late after a session unlock).
 * open() guesses the grid; v0.4.3 kept the guess: every record tier 3, and
 * the sync guard fired on flips that were on time. Now the first OS time
 * replaces the guess: the records after it are tier 1, on their predicted
 * onset, and the guard sees nothing. */
static void test_late_statistics(int native) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 160 };
    static int64_t pred[N], onset[N];
    static uint16_t flags[N];
    static uint8_t tier[N];
    int i, j, n, exact = 0, worse = 0;
    yscr_sync_info si;
    uint64_t id;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = native;
    c.path = native ? YSCR_PATH_INDEPENDENT : YSCR_PATH_OVERLAY;
    for (id = 1; id <= 60; id++) c.missing[id] = 1;   /* open's frames and the first few */
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    CHECK(!s.caps.hw_onset);   /* a guess so far */
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        pred[i] = f.onset;
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    CHECK(s.caps.hw_onset);
    yscr_sync_check(&s, &si);
    CHECK(!si.untimed);
    CHECK_I(si.peak, 0);
    yscr_close(&s);
    memset(onset, 0, sizeof onset);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP || e->u.u32[9] >= N) continue;
        onset[e->u.u32[9]] = (int64_t)e->t_ns;
        flags[e->u.u32[9]] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
        tier[e->u.u32[9]] = (uint8_t)YSCR_EV_TIER_OF(e->u.u16[5]);
    }
    for (i = 80; i < N - 1; i++) {
        if (tier[i] != YSCR_TIER_1) worse++;
        if (onset[i] == pred[i] && !(flags[i] & (YSCR_FLIP_EARLY | YSCR_FLIP_ESTIMATED))) exact++;
    }
    if (getenv("YSCR_TEST_TRACE")) printf("  late statistics %d: exact %d, worse than tier 1 %d\n", native, exact, worse);
    CHECK_I(worse, 0);
    CHECK(exact >= N - 85);
}

/* DXGI_FLIP: a flip that was not held and showed early lowers the depth
 * to what it showed (the video worker's windowed runs, 2026-10-09).
 * Case 0: the window goes from composed (2) to overlay (1) 5 presents
 * before DXGI reports it; the path rule alone showed 5 early, now 1 or 2.
 * Case 1: open() saw every black frame at 3 (each waited behind the one
 * before), the display shows at 2: 1 or 2 early flips (one frame is in
 * flight when the first one's record comes), not one per frame.
 * Case 2: open()'s first frames showed at 2 and the rest at 3: open()
 * takes the smallest depth 2 of its flips showed, and no flip is early. */
static void test_depth_early(int case_) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 120 };
    int i, j, n, early = 0, recs = 0;
    uint64_t id;
    memset(&c, 0, sizeof c);
    c.depth = 2;
    c.path = YSCR_PATH_COMPOSED;
    if (case_ == 0) {
        c.change_id = 40;
        c.depth2 = 1;
        c.path2 = YSCR_PATH_OVERLAY;
        c.path_lag = 5;
    } else {
        for (id = case_ == 1 ? 1 : 5; id <= 40; id++) c.drop[id] = 1;
    }
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    CHECK_I(s.depth, case_ == 1 ? 3 : 2);
    if (case_ == 1) for (id = s.next_id + 1; id <= 40; id++) c.drop[id] = 0;
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    CHECK_I(s.depth, case_ == 0 ? 1 : 2);
    CHECK_I(s.depth_of[YSCR_PATH_COMPOSED], 2);
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN) continue;
        if (e->kind == YSCR_EV_FLIP && (YSCR_EV_FLAGS_OF(e->u.u16[5]) & YSCR_FLIP_EARLY)) early++;
        if (e->kind == YSCR_EV_DEPTH && e->u.u16[2] == YSCR_DEPTH_EARLY) {
            recs++;
            CHECK_I(e->u.u16[1], case_ == 0 ? 1 : 2);
        }
    }
    if (getenv("YSCR_TEST_TRACE")) printf("  depth early %d: early %d, records %d\n", case_, early, recs);
    /* the frame presented before the first early one's record is early too */
    if (case_ == 2) CHECK_I(early, 0);
    else CHECK(early >= 1 && early <= 2);
    CHECK_I(recs, case_ == 2 ? 0 : 1);
}

/* A single miss on a backend that holds frames to their target is a drop,
 * not a new depth. A DXGI-like path whose depth falls from 2 to 1 with the
 * path (composed to overlay) shows no flip early: the first flip on the
 * new path waits behind the one before it, and its record brings the new
 * depth (v0.4.3's vote took it a flip later, and that flip showed early).
 * A flip the display shows before its planned vblank carries EARLY, and
 * only such a flip does: one is made early by a time a period early. */
static void test_one_miss_and_early(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    int i, j, n, early = 0, wrong = 0, depth_moved = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (yscr_is_open(&s)) {
        for (i = 0; i < 60; i++) {
            CHECK_I(yscr_begin(&s, &f), YSCR_OK);
            if (i == 20) c.drop[s.next_id + 1] = 1;
            CHECK_I(yscr_flip(&s), YSCR_OK);
            if (i > 20 && s.depth != 1) depth_moved++;
        }
        yscr_close(&s);
    }
    CHECK_I(depth_moved, 0);

    memset(&c, 0, sizeof c);
    c.depth = 2;
    c.path = YSCR_PATH_COMPOSED;
    c.change_id = 40;
    c.depth2 = 1;
    c.path2 = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 60; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i == 50) c.t_off[s.next_id + 1] = -P_NS;
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        int is_early, flagged;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        is_early = (int64_t)e->t_ns < e->u.i64[0];
        flagged = (YSCR_EV_FLAGS_OF(e->u.u16[5]) & YSCR_FLIP_EARLY) != 0;
        if (flagged) early++;
        if (is_early != flagged) wrong++;
    }
    CHECK_I(early, 1);   /* the one made early */
    CHECK_I(wrong, 0);
}

/* A window that moves between the composed path (depth 2) and the
 * overlay (depth 1), as DXGI_FLIP did in a window (the video agent's
 * report). When the depth falls, the header learns it from the flips, so
 * a flip planned at the old depth shows a vblank early (EARLY). Then:
 *   - begin() never plans a frame for the vblank the frame before it was
 *     planned for: it did, for the flip after each early one (same onset);
 *   - one early flip per fall, not three: a flip that waited in the queue
 *     behind the one before it closed the path change's one-vote window;
 *   - a vblank no frame shows on comes only after an early flip (that
 *     flip shows twice) or before a late one. */
static void test_flap_prediction(int native) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 300 };
    static int64_t vb[N], pred[N], shown_t[N];
    int i, j, n, same = 0, back = 0, run = 0, max_run = 0, early = 0, unused = 0, unexplained = 0;
    uint32_t rng = 7u;
    memset(&c, 0, sizeof c);
    c.native = native;
    c.depth = 2;
    c.path = YSCR_PATH_COMPOSED;
    c.change_id = 30;
    c.flap = 9;
    c.depth2 = 1;
    /* COMPOSITION's fast path is the independent flip */
    c.path2 = native ? YSCR_PATH_INDEPENDENT : YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        vb[i] = f.vblank;
        pred[i] = f.onset;
        if (i && vb[i] == vb[i - 1]) same++;
        if (i && vb[i] < vb[i - 1]) back++;
        rng = rng * 1664525u + 1013904223u;
        busy_until(now_ns() + (int64_t)((rng >> 8) % (P_NS / 3)));
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    memset(shown_t, 0, sizeof shown_t);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source == YRT_SRC_SCREEN && e->kind == YSCR_EV_FLIP && e->u.u32[9] < N &&
            !(YSCR_EV_FLAGS_OF(e->u.u16[5]) & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED)))
            shown_t[e->u.u32[9]] = (int64_t)e->t_ns;
    }
    for (i = 0; i < N; i++) {
        int is_early = shown_t[i] && shown_t[i] < pred[i] - P_NS / 2;
        early += is_early;
        run = is_early ? run + 1 : 0;
        if (run > max_run) max_run = run;
        if (i && shown_t[i] && shown_t[i - 1] && shown_t[i] - shown_t[i - 1] > P_NS + P_NS / 2) {
            unused++;
            if (!(shown_t[i - 1] < pred[i - 1] - P_NS / 2) && !(shown_t[i] > pred[i] + P_NS / 2)) unexplained++;
        }
    }
    if (getenv("YSCR_TEST_TRACE"))
        printf("  flap %d: early %d (longest run %d), same vblank %d, back %d, unused vblanks %d (unexplained %d)\n",
               native, early, max_run, same, back, unused, unexplained);
    CHECK_I(same, 0);
    CHECK_I(back, 0);
    CHECK(max_run <= 1);
    /* The depth follows the path's reports, so a fall shows no flip early
     * here (16 with v0.4.3's vote), and every vblank no frame shows on
     * comes before a late flip, at a rise. On a backend that holds frames
     * the same holds now: v0.4.3 ran this at half rate on the fast path,
     * where its learner had not lowered the depth. */
    CHECK_I(early, 0);
    CHECK_I(unexplained, 0);

    /* flip_at() keeps the rule too: a target on the vblank the last frame
     * was planned for, after that frame completed (as an early one does),
     * goes one vblank on, flagged LATE_TARGET. */
    memset(&c, 0, sizeof c);
    c.native = native;
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    {
        yscr_record r;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        s.last_planned = f.vblank;   /* as if the frame before had it */
        CHECK_I(yscr_flip_at(&s, f.onset, &r), YSCR_OK);
        CHECK(r.planned > f.onset + f.period / 2);
        CHECK(r.flags & YSCR_FLIP_LATE_TARGET);
    }
    yscr_close(&s);
}

/* f.done carries every record completed since the begin() before, in
 * the ring's order, including those completed inside flip_at() while it
 * held a frame and those with no statistic (ESTIMATED); f.last is its
 * final one. And yscr_native() has nothing to give off Windows' swap
 * paths. */
static void test_done_and_native(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 120 };
    static int64_t got[4 * N];
    yscr_native_info nat;
    int i, j, n, n_got = 0, n_ring = 0, order_ok = 1, held = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    for (i = 0; i < MAX_ID; i += 17) c.missing[i] = 1;
    for (i = 5; i < MAX_ID; i += 23) c.drop[i] = 1;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (!yscr_is_open(&s)) return;
    CHECK_I(yscr_native(&s, &nat), YSCR_ERR_NOT_IMPLEMENTED);
    CHECK(nat.d3d11_device == NULL && nat.d3d11_context == NULL && nat.egl_display == NULL);
    CHECK(nat.luid_low == 0 && nat.luid_high == 0);
    CHECK_I(yscr_native(&s, NULL), YSCR_ERR_ARG);
    for (i = 0; i < N; i++) {
        int k;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK(f.n_done >= 0 && f.n_done <= YSCR_MAX_DONE);
        if (f.n_done > 0) {
            CHECK(f.last != NULL);
            if (f.last) CHECK_I(f.done[f.n_done - 1].index, f.last->index);
        }
        if (f.n_done > 1) held++;
        for (k = 0; k < f.n_done && n_got < 4 * N; k++) {
            CHECK(!(f.done[k].flags & YSCR_FLIP_PENDING));
            got[n_got++] = f.done[k].index;
        }
        /* every fourth frame 3 vblanks ahead: the hold reads statistics */
        CHECK_I(yscr_flip_at(&s, f.onset + (i % 4 == 0 ? 3 * f.period : 0), NULL), YSCR_OK);
    }
    yscr_close(&s);
    CHECK_I(f.done_lost, 0);
    CHECK_I(yscr_native(&s, &nat), YSCR_ERR_CLOSED);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        if (n_ring < n_got && (int64_t)e->u.u32[9] != got[n_ring]) order_ok = 0;
        n_ring++;
    }
    CHECK(n_got >= N - 3);           /* all but the last, which complete in close() */
    CHECK(n_ring >= n_got);
    CHECK(order_ok);
    CHECK(held > 0);                 /* some begin() delivered more than one */
}

/* Preemption, on purpose. Lateness of the calling thread makes a flip late,
 * never early: losing time between begin() and the flip is the caller's
 * (LATE_TARGET); losing it inside the present call, after the header
 * planned the flip, is a drop the header cannot see coming; and a flip
 * whose call lands within the margin before a vblank waits for that
 * vblank, because a DXGI-like display would otherwise show it a vblank
 * before the one the header planned (it did, with EARLY set, before the
 * fix). */
static void test_preemption(int native) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    enum { N = 120 };
    static int64_t planned[N], onset[N];
    static uint32_t dropped[N];
    static uint16_t flags[N];
    int i, j, n;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = native;
    c.path = native ? YSCR_PATH_INDEPENDENT : YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    memset(planned, 0, sizeof planned);
    for (i = 0; i < N; i++) {
        yscr_record out;
        int64_t vb;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        vlose(P_NS / 20);   /* a short draw */
        vb = c.t0 + (sc_count(&c, now_ns()) + 1) * P_NS;   /* the next vblank */
        switch (i % 20) {
        case 5: vlose(P_NS + P_NS / 2); break;            /* caller preempted */
        case 9: c.preempt_next = P_NS + P_NS / 2; break;  /* preempted in the call */
        case 13: busy_until(vb - P_NS / 16); break;       /* inside the margin */
        case 17: busy_until(vb - 1000); break;            /* 1 us before a vblank */
        default: break;
        }
        CHECK_I(yscr_flip_at(&s, f.onset, &out), YSCR_OK);
        planned[i] = out.planned;
    }
    yscr_close(&s);
    memset(onset, 0, sizeof onset);
    memset(dropped, 0, sizeof dropped);
    memset(flags, 0, sizeof flags);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        if (idx >= N) continue;
        onset[idx] = (int64_t)e->t_ns;
        dropped[idx] = e->u.u16[4];
        flags[idx] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
    }
    for (i = 0; i < N; i++) {
        int k = i % 20;
        CHECK(onset[i] != 0);
        CHECK(!(flags[i] & YSCR_FLIP_EARLY));
        CHECK(onset[i] >= planned[i]);
        if (k == 5) {
            CHECK(flags[i] & YSCR_FLIP_LATE_TARGET);
            CHECK_I(dropped[i], 0);
            CHECK_I(onset[i], planned[i]);
        } else if (k == 9) {
            CHECK(!(flags[i] & YSCR_FLIP_LATE_TARGET));
            CHECK(dropped[i] >= 1);
        } else if (k == 13 || k == 17) {
            CHECK_I(dropped[i], 0);
            CHECK_I(onset[i], planned[i]);
        } else if (k != 6 && k != 10) {   /* the frame after a lost one may be late */
            CHECK(!(flags[i] & YSCR_FLIP_LATE_TARGET));
            CHECK_I(dropped[i], 0);
            CHECK_I(onset[i], planned[i]);
        }
    }
}


/* -------------------------------------------------------- triggers, codes */

static struct { int n; yscr_trigger_info e[1024]; } g_tl;
static void tl_fn(void* ctx, const yscr_trigger_info* i) {
    (void)ctx;
    if (g_tl.n < 1024) g_tl.e[g_tl.n++] = *i;
}
static struct { int n; yscr_record r[512]; yscr_trigger_result t[512]; int nt[512]; } g_fl;
static void fl_fn(void* ctx, const yscr_record* r, const yscr_trigger_result* t, int n) {
    (void)ctx;
    if (g_fl.n < 512) {
        g_fl.r[g_fl.n] = *r;
        g_fl.nt[g_fl.n] = n;
        if (n > 0) g_fl.t[g_fl.n] = t[0];
        g_fl.n++;
    }
}

static bool open_trig(yscr_screen* s, script* c, int n_ch, const int64_t* offsets, bool fence) {
    static yscr_trigger_desc td[4];
    yscr_desc d;
    int i;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    for (i = 0; i < n_ch; i++) {
        memset(&td[i], 0, sizeof td[i]);
        td[i].fn = tl_fn;
        td[i].offset_ns = offsets ? offsets[i] : 0;
    }
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = c;
    d.ring = &g_ring;
    d.triggers = td;
    d.n_triggers = n_ch;
    d.trigger_fence = fence;
    d.depth = g_pin;
    g_tl.n = 0;
    g_fl.n = 0;
    if (!yscr_open(s, &d)) return false;
    yscr_on_flip(s, fl_fn, NULL);
    return true;
}

/* desc.depth pins the depth. Pinned above the path's (2 on a DXGI-like
 * path that shows at 1): every frame is held to its planned vblank, on
 * time, none early, 2 vblanks after begin(); a path change moves neither
 * the depth nor the ring. Pinned below it (1 on a path that shows at 2):
 * every frame is shown a vblank late and each record says so. On a
 * backend that holds frames, a pin above is on time too. Open rejects
 * a pin out of range and a pin with the learner. */
static void test_depth_pin(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 120 };
    static uint32_t dropped[N];
    static uint16_t flags[N];
    static int64_t onset[N], target[N];
    int i, j, n, pass, ahead_ok = 0;
    char line[512];
    yrt_event last;
    for (pass = 0; pass < 3; pass++) {
        memset(&c, 0, sizeof c);
        c.native = pass == 2;
        c.depth = pass == 1 ? 2 : 1;
        c.path = pass == 1 ? YSCR_PATH_COMPOSED : pass == 2 ? YSCR_PATH_INDEPENDENT : YSCR_PATH_OVERLAY;
        if (pass == 0) {   /* the path changes; the pin stays */
            c.change_id = 60;
            c.depth2 = 2;
            c.path2 = YSCR_PATH_COMPOSED;
        }
        ring_reset();
        g_pin = pass == 1 ? 1 : 2;
        CHECK(open_scripted(&s, &c, 0, 1));
        g_pin = 0;
        if (!yscr_is_open(&s)) return;
        for (i = 0; i < N; i++) {
            int64_t t0 = now_ns();
            CHECK_I(yscr_begin(&s, &f), YSCR_OK);
            CHECK_I(s.depth, pass == 1 ? 1 : 2);
            if (pass != 1 && f.onset - t0 > P_NS) ahead_ok++;
            CHECK_I(yscr_flip(&s), YSCR_OK);
        }
        CHECK(yscr_describe(&s, line, sizeof line) > 0);
        CHECK(strstr(line, pass == 1 ? "depth=1(pin,0 changes)" : "depth=2(pin,0 changes)") != NULL);
        yscr_close(&s);
        memset(dropped, 0, sizeof dropped);
        memset(flags, 0, sizeof flags);
        n = ring_drain();
        for (j = 0; j < n; j++) {
            const yrt_event* e = &g_ev[j];
            uint32_t idx;
            if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
            idx = e->u.u32[9];
            if (idx >= N) continue;
            onset[idx] = (int64_t)e->t_ns;
            target[idx] = e->u.i64[0];
            dropped[idx] = e->u.u16[4];
            flags[idx] = (uint16_t)YSCR_EV_FLAGS_OF(e->u.u16[5]);
        }
        memset(&last, 0, sizeof last);
        CHECK_I(depth_events(n, &last), 1);
        CHECK_I(last.u.u16[2], YSCR_DEPTH_PIN);
        CHECK_I(last.u.u16[1], pass == 1 ? 1 : 2);
        for (i = 2; i < N; i++) {
            if (pass == 0 && i >= 50 && i < 56) continue;   /* the path change */
            CHECK(!(flags[i] & YSCR_FLIP_EARLY));
            if (flags[i] & YSCR_FLIP_LATE_TARGET) continue;
            CHECK_I(dropped[i], pass == 1 ? 1 : 0);
            CHECK_I(onset[i] - target[i], pass == 1 ? P_NS : 0);
        }
    }
    CHECK(ahead_ok >= 2 * N - 10);
    /* A trigger with a pin above the path's depth: the present goes out at
     * the path's depth before the planned vblank, so the trigger is not
     * moved and fires on the onset. */
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    g_pin = 2;
    CHECK(open_trig(&s, &c, 1, NULL, false));
    g_pin = 0;
    if (yscr_is_open(&s)) {
        int moved = 0, off = 0;
        for (i = 0; i < 40; i++) {
            CHECK_I(yscr_begin(&s, &f), YSCR_OK);
            CHECK_I(yscr_trigger(&s, 0, (uint32_t)i), YSCR_OK);
            CHECK_I(yscr_flip(&s), YSCR_OK);
        }
        yscr_close(&s);
        vforget(&s);
        for (j = 0; j < g_fl.n; j++) {
            if (g_fl.nt[j] != 1 || g_fl.r[j].index < 2) continue;
            if (g_fl.t[j].flags & YSCR_TRIG_MOVED) moved++;
            if (g_fl.t[j].fired_ns != g_fl.r[j].onset) off++;
        }
        CHECK(g_fl.n >= 38);
        CHECK_I(moved, 0);
        CHECK_I(off, 0);
    }
    /* open's checks */
    memset(&c, 0, sizeof c);
    c.depth = 1;
    g_pin = 9;
    CHECK(!open_scripted(&s, &c, 0, 0));
    CHECK(strstr(yscr_error(&s), "desc.depth") != NULL);
    g_pin = -1;
    CHECK(!open_scripted(&s, &c, 0, 0));
    g_pin = 2;
    g_learn = 1;
    CHECK(!open_scripted(&s, &c, 0, 0));
    g_pin = 0;
    g_learn = 0;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 0));
    if (yscr_is_open(&s)) {
        CHECK(yscr_describe(&s, line, sizeof line) > 0);
        CHECK(strstr(line, "depth=1(path,0 changes)") != NULL);
        yscr_close(&s);
    }
}

/* A trigger fires at its flip's planned vblank. Lateness the header knows
 * before that vblank moves it; lateness it learns after is reported, once,
 * by the after-flip hook. Every case on purpose, on the virtual clock:
 *   i % 20 == 5   the caller loses 1.5 periods before flip_at (LATE_TARGET)
 *   i % 20 == 9   the present call loses 1.5 periods (MOVED, no mismatch)
 *   i % 20 == 13  the frame misses after a timely present (FIRED_EARLY) */
static void test_triggers(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    enum { N = 100 };
    int i, j, n, by_frame[N], seen = 0, recs = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_trig(&s, &c, 1, NULL, false));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_trigger(&s, 0, (uint32_t)i), YSCR_OK);
        vlose(P_NS / 20);
        if (i % 20 == 5) vlose(P_NS + P_NS / 2);
        if (i % 20 == 9) c.preempt_next = P_NS + P_NS / 2;
        if (i % 20 == 13) c.drop[s.next_id + 1] = 1;
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    }
    CHECK_I(yscr_trigger(&s, 0, 1), YSCR_ERR_ORDER);   /* outside a frame */
    yscr_close(&s);
    vforget(&s);
    for (i = 0; i < N; i++) by_frame[i] = -1;
    for (j = 0; j < g_tl.n; j++) if (g_tl.e[j].frame >= 0 && g_tl.e[j].frame < N) by_frame[g_tl.e[j].frame] = j;
    for (j = 0; j < g_fl.n; j++) {
        const yscr_record* r = &g_fl.r[j];
        const yscr_trigger_result* t = &g_fl.t[j];
        int k;
        if (r->index < 0 || r->index >= N) continue;
        recs++;
        CHECK_I(g_fl.nt[j], 1);
        if (g_fl.nt[j] != 1) continue;
        k = (int)(r->index % 20);
        CHECK(by_frame[r->index] >= 0);
        CHECK_I(t->code, r->index);
        CHECK(!(t->flags & YSCR_TRIG_FLUSHED));
        if (k == 13) {
            CHECK_I(r->dropped, 1);
            CHECK(t->flags & YSCR_TRIG_FIRED_EARLY);
            CHECK_I(t->mismatch, 1);
            CHECK_I(t->fired_ns, r->onset - P_NS);   /* on the planned vblank */
        } else {
            CHECK_I(t->mismatch, 0);
            CHECK_I(t->fired_ns, r->onset);           /* exactly on the onset */
            CHECK(!(t->flags & (YSCR_TRIG_FIRED_EARLY | YSCR_TRIG_FIRED_LATE)));
            if (k == 9) { CHECK(t->flags & YSCR_TRIG_MOVED); CHECK(r->dropped >= 1); }
            if (k == 5) { CHECK(r->flags & YSCR_FLIP_LATE_TARGET); CHECK(!(t->flags & YSCR_TRIG_MOVED)); }
            if (k != 9 && k != 13) CHECK_I(r->dropped, 0);
        }
        seen++;
    }
    CHECK(recs >= N - 1);
    CHECK_I(seen, recs);
    /* the ring has one TRIGGER record per trigger, with the same verdict */
    n = ring_drain();
    {
        int trig = 0, early = 0;
        for (j = 0; j < n; j++) {
            const yrt_event* e = &g_ev[j];
            if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_TRIGGER) continue;
            trig++;
            if (e->u.u16[13] & YSCR_TRIG_FIRED_EARLY) { early++; CHECK_I(e->u.i32[7], 1); }
            CHECK_I((int64_t)e->t_ns, e->u.i64[0]);   /* fired at its deadline */
        }
        CHECK_I(trig, N);
        CHECK_I(early, N / 20);
    }
}

/* The GPU check: a frame whose GPU work runs past its vblank is moved
 * before the trigger fires, so the trigger lands on the vblank shown. */
static void test_trigger_fence(int fence) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    int i, j, early = 0, gpu_moved = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_trig(&s, &c, 1, NULL, fence != 0));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 40; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_trigger(&s, 0, (uint32_t)i), YSCR_OK);
        if (i % 10 == 4) c.gpu_ns[s.next_id + 1] = P_NS + P_NS / 5;   /* finishes after its vblank */
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    }
    yscr_close(&s);
    vforget(&s);
    for (j = 0; j < g_fl.n; j++) {
        const yscr_trigger_result* t = &g_fl.t[j];
        if (g_fl.r[j].index < 0 || g_fl.nt[j] != 1) continue;
        if (t->flags & YSCR_TRIG_FIRED_EARLY) early++;
        if (t->flags & YSCR_TRIG_GPU_MOVED) { gpu_moved++; CHECK_I(t->mismatch, 0); CHECK_I(t->fired_ns, g_fl.r[j].onset); }
    }
    if (fence) { CHECK_I(early, 0); CHECK_I(gpu_moved, 4); }
    else { CHECK_I(early, 4); CHECK_I(gpu_moved, 0); }
}

/* Several channels with offsets fire in deadline order; trigger_at fires at
 * its time; a frame takes at most YSCR_MAX_JOBS; close flushes what is
 * still armed, flagged. */
static void test_trigger_channels(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    static const int64_t off[3] = { 0, 1000000, -500000 };
    int i, j, refused = 0;
    int64_t t_at;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_trig(&s, &c, 3, off, false));
    if (!yscr_is_open(&s)) return;
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    for (i = 0; i < 3; i++) CHECK_I(yscr_trigger(&s, i, 100u + (uint32_t)i), YSCR_OK);
    CHECK_I(yscr_trigger(&s, 3, 1), YSCR_ERR_ARG);
    for (i = 3; i < YSCR_MAX_JOBS + 1; i++) if (yscr_trigger(&s, 0, 0) == YSCR_ERR_REFUSED) refused++;
    CHECK_I(refused, 1);
    CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    for (i = 0; i < 3; i++) {   /* the frame's 16 jobs fire and free their slots */
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    }
    t_at = now_ns() + 7 * P_NS + 12345;
    CHECK_I(yscr_trigger_at(&s, 1, 777, t_at), YSCR_OK);
    CHECK_I(yscr_trigger_at(&s, 0, 888, now_ns() + 1000000000LL), YSCR_OK);   /* still armed at close */
    for (i = 0; i < 12; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    }
    yscr_close(&s);
    vforget(&s);
    /* the frame's 16 in deadline order: channel 2 (-0.5 ms), the 14 on
     * channel 0, channel 1 (+1 ms) */
    CHECK(g_tl.n >= YSCR_MAX_JOBS);
    if (g_tl.n >= YSCR_MAX_JOBS) {
        CHECK_I(g_tl.e[0].channel, 2);
        CHECK_I(g_tl.e[1].channel, 0);
        CHECK_I(g_tl.e[YSCR_MAX_JOBS - 1].channel, 1);
        CHECK_I(g_tl.e[0].fired_ns, g_tl.e[1].fired_ns - 500000);
        CHECK_I(g_tl.e[YSCR_MAX_JOBS - 1].fired_ns, g_tl.e[1].fired_ns + 1000000);
    }
    for (j = 0; j < g_tl.n; j++) {
        if (g_tl.e[j].code == 777) { CHECK_I(g_tl.e[j].fired_ns, t_at + 1000000); CHECK_I(g_tl.e[j].frame, -1); }
        if (g_tl.e[j].code == 888) CHECK(g_tl.e[j].flags & YSCR_TRIG_FLUSHED);
    }
    CHECK_I(g_tl.n, YSCR_MAX_JOBS + 2);
}

/* The race the lock settles: a trigger the worker has taken (FIRING) when
 * its flip turns out late is a mismatch, never moved and never fired twice.
 * The worker's choice is made by hand here, between the two calls the
 * real threads would make. */
static void test_trigger_race(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    yscr__pend fake;
    yscr__job* j = NULL;
    int i, fired_before;
    int64_t deadline;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_trig(&s, &c, 1, NULL, false));
    if (!yscr_is_open(&s)) return;
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I(yscr_trigger(&s, 0, 5), YSCR_OK);
    CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    for (i = 0; i < YSCR_MAX_JOBS; i++) if (s.job[i].state == YSCR__J_ARMED) j = &s.job[i];
    CHECK(j != NULL);
    if (j) {
        j->state = YSCR__J_FIRING;   /* the worker took it */
        deadline = j->deadline;
        fired_before = g_tl.n;
        memset(&fake, 0, sizeof fake);
        fake.id = j->pend_id;
        fake.rec.index = j->frame;
        fake.rec.onset = deadline + P_NS;
        yscr__trig_flip_done(&s, &fake, j->count + 1);   /* shown a vblank later */
        CHECK_I(j->state, YSCR__J_FIRING);
        CHECK_I(j->deadline, deadline);                    /* not moved */
        CHECK_I(j->mismatch, 1);
        CHECK(j->flags & YSCR_TRIG_FIRED_EARLY);
        yscr__trig_run(&s, deadline + 10 * P_NS, 0);    /* the worker runs again */
        CHECK_I(g_tl.n, fired_before);                     /* no second firing */
        j->state = YSCR__J_FIRED;                        /* the worker finishes */
        j->fired = deadline;
    }
    /* Not taken yet: the record moves it to the vblank shown, where it
     * fires once, with no mismatch. */
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I(yscr_trigger(&s, 0, 6), YSCR_OK);
    CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    j = NULL;
    for (i = 0; i < YSCR_MAX_JOBS; i++) if (s.job[i].state == YSCR__J_ARMED && s.job[i].code == 6) j = &s.job[i];
    CHECK(j != NULL);
    if (j) {
        deadline = j->deadline;
        fired_before = g_tl.n;
        memset(&fake, 0, sizeof fake);
        fake.id = j->pend_id;
        fake.rec.index = j->frame;
        fake.rec.onset = deadline + P_NS;
        yscr__trig_flip_done(&s, &fake, j->count + 1);
        CHECK_I(j->state, YSCR__J_ARMED);
        CHECK(j->deadline > deadline + P_NS / 2);          /* one vblank on */
        CHECK(j->flags & YSCR_TRIG_MOVED);
        CHECK_I(j->mismatch, 0);
        yscr__trig_run(&s, deadline, 0);                 /* the old deadline: nothing */
        CHECK_I(g_tl.n, fired_before);
        yscr__trig_run(&s, j->deadline, 0);
        CHECK_I(g_tl.n, fired_before + 1);
        yscr__trig_run(&s, j->deadline + P_NS, 0);
        CHECK_I(g_tl.n, fired_before + 1);
    }
    /* A worker late past two deadlines fires both in deadline order, not
     * in the order they were armed. */
    {
        int64_t t0 = now_ns() + 50 * P_NS;
        fired_before = g_tl.n;
        CHECK_I(yscr_trigger_at(&s, 0, 71, t0 + 1000), YSCR_OK);
        CHECK_I(yscr_trigger_at(&s, 0, 72, t0), YSCR_OK);
        yscr__trig_run(&s, t0 + 5000, 0);
        CHECK_I(g_tl.n, fired_before + 2);
        if (g_tl.n == fired_before + 2) {
            CHECK_I(g_tl.e[fired_before].code, 72);
            CHECK_I(g_tl.e[fired_before + 1].code, 71);
        }
    }
    yscr_close(&s);
    vforget(&s);
}

/* After a flip trigger fires, the worker arms itself for the next
 * vblank, so a trigger every frame costs the frame thread no submit; one
 * that skips frames, or comes after a late frame, still fires on its
 * onset. */
static void test_trigger_spec(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    enum { N = 60 };
    int i, j, steady = 0, fired = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_trig(&s, &c, 1, NULL, false));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < N; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i == 10) g_frame_arms = 0;
        if (i < 30 || i % 4 == 0) CHECK_I(yscr_trigger(&s, 0, (uint32_t)i), YSCR_OK);
        vlose(P_NS / 20);
        if (i == 41) vlose(P_NS + P_NS / 2);   /* a late frame: LATE_TARGET */
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
        if (i == 29) steady = g_frame_arms;
    }
    yscr_close(&s);
    vforget(&s);
    CHECK_I(steady, 0);   /* frames 10 to 29: a trigger each, no submit */
    for (j = 0; j < g_fl.n; j++) {
        if (g_fl.r[j].index < 0 || g_fl.nt[j] != 1) continue;
        CHECK_I(g_fl.t[j].fired_ns, g_fl.r[j].onset);
        CHECK_I(g_fl.t[j].mismatch, 0);
        fired++;
    }
    CHECK_I(fired, 30 + 7);
    CHECK_I(g_tl.n, 30 + 7);
}

/* Codes reach a presenter that draws them, per flip: one-flip, timed and
 * held values, a ROW, the rest value between them, the CODE ring record;
 * and slots that overlap each other or the patch are refused. */
static void test_codes(void) {
    static script c;
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;
    uint32_t pat[8];
    uint32_t want0[40], want1[40];
    uint64_t id[40];
    int i, j, n, codes_seen = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted_codes;
    d.presenter_ctx = &c;
    d.ring = &g_ring;
    d.codes[0] = yscr_slot_pixel_mode();
    d.codes[1] = yscr_slot_psync();
    d.codes[1].rest = 0x000001u;
    d.n_codes = 2;
    /* refused: a patch over the Pixel Mode pixel, then two slots that meet */
    d.patch.on = true;
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "patch") != NULL);
    d.patch.on = false;
    d.codes[1].x = 0;
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "overlap") != NULL);
    d.codes[1] = yscr_slot_psync();
    d.codes[1].rest = 0x000001u;
    ring_reset();
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) return;
    yscr_psync_pattern(pat, 42);
    CHECK_I(pat[0], 0x0000FFu);
    CHECK_I(pat[7], 42u << 8);
    for (i = 0; i < 40; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i == 3) yscr_code(&s, 0, 0x123456u);
        if (i == 5) yscr_code_frames(&s, 0, 0xABCDEFu, 3);
        if (i == 10) CHECK_I(yscr_code_row(&s, 1, pat, 8, 1), YSCR_OK);
        if (i == 12) yscr_code_frames(&s, 0, 0x010203u, YSCR_CODE_HOLD);
        if (i == 20) yscr_code_frames(&s, 0, 0, 0);   /* back to rest */
        want0[i] = (i == 3) ? 0x123456u : (i >= 5 && i < 8) ? 0xABCDEFu : (i >= 12 && i < 20) ? 0x010203u : 0u;
        want1[i] = (i == 10) ? 0x0000FFu : 0x000001u;
        id[i] = s.next_id + 1;
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    }
    CHECK_I(yscr_code_row(&s, 0, pat, 8, 1), YSCR_ERR_ARG);   /* slot 0 is SOLID */
    yscr_close(&s);
    for (i = 0; i < 40; i++) {
        CHECK_I(c.code_seen[id[i]][0], want0[i]);
        CHECK_I(c.code_seen[id[i]][1], want1[i]);
    }
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_CODE) continue;
        idx = e->u.u32[0];
        if (idx >= 40) continue;
        CHECK_I(e->u.u16[3], 2);
        CHECK_I(e->u.u32[2], want0[idx]);
        CHECK_I(e->u.u32[3], want1[idx]);
        CHECK(e->u.u16[2] & YSCR_CODE_RISK_UNVERIFIED);   /* no self test on a script */
        codes_seen++;
    }
    CHECK(codes_seen >= 39);
}

/* The present callback runs once per flip, before the present, and moves
 * the GL epoch; the generation is fixed from open to close. */
static int g_pres_calls;
static int64_t g_pres_index;
static void pres_fn(void* ctx, const yscr_present_info* i) { (void)ctx; g_pres_calls++; g_pres_index = i->index; }
static void test_present_hook(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    uint32_t e0, g0;
    int i;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    yscr_on_present(&s, pres_fn, NULL);
    e0 = yscr_gl_epoch(&s);
    g0 = yscr_gl_generation(&s);
    CHECK(g0 != 0);
    g_pres_calls = 0;
    for (i = 0; i < 5; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
        CHECK_I(g_pres_index, i);
    }
    CHECK_I(g_pres_calls, 5);
    CHECK_I(yscr_gl_epoch(&s) - e0, 5);
    CHECK_I(yscr_gl_generation(&s), g0);
    yscr_close(&s);
    CHECK_I(yscr_gl_generation(&s), 0);
}

/* Missing statistics give ESTIMATED records at the planned vblank. */
static void test_missing(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    int i, j, n, est = 0, est_ok = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    for (i = 10; i < 13; i++) c.missing[7 + i] = 1;
    c.missing[7 + 20] = 1;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 40; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx, flags;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        if (flags & YSCR_FLIP_ESTIMATED) {
            est++;
            if (idx == 10 || idx == 11 || idx == 12 || idx == 20) est_ok++;
            if (!(flags & YSCR_FLIP_LATE_TARGET)) CHECK_I((int64_t)e->t_ns, e->u.i64[0]);
        }
    }
    CHECK_I(est, 4);
    CHECK_I(est_ok, 4);
}

/* Text input (INPUT): off at open; a ring record per change, none for a
 * moved rectangle; the flag on the flips planned while it is on. The
 * scripted backend has no window, so no SDL call is made. */
static void test_text_input(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    yscr_record out;
    int i, j, n, recs = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    CHECK_I(yscr_text_input(NULL, true, 0, 0, 1, 1), YSCR_ERR_ARG);
    memset(&s, 0, sizeof s);
    CHECK_I(yscr_text_input(&s, true, 0, 0, 1, 1), YSCR_ERR_CLOSED);
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    CHECK_I(yscr_text_input(&s, true, 0, 0, -1, 1), YSCR_ERR_ARG);
    for (i = 0; i < 12; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i == 4) CHECK_I(yscr_text_input(&s, true, 10, 20, 300, 40), YSCR_OK);
        if (i == 6) CHECK_I(yscr_text_input(&s, true, 50, 20, 300, 40), YSCR_OK);   /* moved: no record */
        if (i == 8) CHECK_I(yscr_text_input(&s, false, 0, 0, 0, 0), YSCR_OK);
        if (i == 9) CHECK_I(yscr_text_input(&s, false, 0, 0, 0, 0), YSCR_OK);     /* no change */
        CHECK_I(yscr_flip_at(&s, f.onset, &out), YSCR_OK);
        CHECK_I((out.flags & YSCR_FLIP_TEXT_INPUT) != 0, i >= 4 && i < 8);
    }
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN) continue;
        if (e->kind == YSCR_EV_TEXT_INPUT) {
            CHECK_I(e->aux, 5);
            CHECK_I(e->u.u32[0], recs == 0 ? 1 : 0);
            CHECK_I(e->u.u32[5], 0);                 /* commanded, not observed */
            if (recs == 0) { CHECK_I(e->u.i32[1], 10); CHECK_I(e->u.i32[2], 20); CHECK_I(e->u.i32[3], 300); CHECK_I(e->u.i32[4], 40); }
            recs++;
        }
    }
    CHECK_I(recs, 2);
    /* v0.3.3: another library turns text input on (frame 3) and off
     * (frame 7) behind the header's back: the same records, external */
    ring_reset();
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 10; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i == 3) g_ti = 1;
        if (i == 7) g_ti = 0;
        CHECK_I(yscr_flip_at(&s, f.onset, &out), YSCR_OK);
        CHECK_I((out.flags & YSCR_FLIP_TEXT_INPUT) != 0, i >= 3 && i < 7);
    }
    g_ti = -1;
    yscr_close(&s);
    n = ring_drain();
    recs = 0;
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_TEXT_INPUT) continue;
        CHECK_I(e->u.u32[0], recs == 0 ? 1 : 0);
        CHECK_I(e->u.u32[5], 1);
        recs++;
    }
    CHECK_I(recs, 2);
}

/* v0.3.4: one YSCR_EV_DEVICE record per change of an input device. */
static void test_devices(void) {
    static script c;
    yscr_screen s;
    int i, j, n, recs = 0, added = 0;
    char longname[40];
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    memset(longname, 'k', sizeof longname);
    longname[30] = 0;
    yscr__device_log(&s, YSCR_DEV_KEYBOARD, YSCR_DEV_PRESENT, 0x1001, "Keyboard A");
    yscr__device_log(&s, YSCR_DEV_KEYBOARD, YSCR_DEV_ADDED, 0x1001, "Keyboard A");    /* SDL again */
    yscr__device_log(&s, YSCR_DEV_MOUSE, YSCR_DEV_PRESENT, 0x1001, "Mouse");           /* same id, other kind */
    yscr__device_log(&s, YSCR_DEV_KEYBOARD, YSCR_DEV_ADDED, 0x2002, longname);
    yscr__device_log(&s, YSCR_DEV_KEYBOARD, YSCR_DEV_REMOVED, 0x2002, NULL);
    yscr__device_log(&s, YSCR_DEV_KEYBOARD, YSCR_DEV_REMOVED, 0x2002, NULL);           /* gone already */
    yscr__device_log(&s, YSCR_DEV_TOUCH, YSCR_DEV_ADDED, 0x123456789ULL, NULL);
    for (i = 0; i < 40; i++)                                                                /* past the table */
        yscr__device_log(&s, YSCR_DEV_GAMEPAD, YSCR_DEV_ADDED, 100 + (uint64_t)i, "pad");
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_DEVICE) continue;
        CHECK_I(e->aux, 5);
        if (recs == 0) {
            CHECK_I(e->u.u32[0], YSCR_DEV_KEYBOARD);
            CHECK_I(e->u.u32[1], YSCR_DEV_PRESENT);
            CHECK_I(e->u.u64[1], 0x1001);
            CHECK(!strcmp(YSCR_DEV_NAME_OF(e), "Keyboard A"));
        }
        if (recs == 1) CHECK_I(e->u.u32[0], YSCR_DEV_MOUSE);
        if (recs == 2) { CHECK_I(strlen(YSCR_DEV_NAME_OF(e)), 23); CHECK_I(e->u.u64[1], 0x2002); }
        if (recs == 3) { CHECK_I(e->u.u32[1], YSCR_DEV_REMOVED); CHECK_I(YSCR_DEV_NAME_OF(e)[0], 0); }
        if (recs == 4) { CHECK_I(e->u.u32[0], YSCR_DEV_TOUCH); CHECK(e->u.u64[1] == 0x123456789ULL); }
        if (e->u.u32[0] == YSCR_DEV_GAMEPAD) added++;
        recs++;
    }
    CHECK_I(recs, 5 + 40);
    CHECK_I(added, 40);
}

static int test_bell(int seq) {
    long k;
    if (g_bell_close) {
        struct yscr_screen* s = g_bell_close;
        g_bell_close = NULL;
        yscr_close(s);
    }
    if (g_bell_refuse) return 0;
#if defined(_WIN32)
    k = InterlockedIncrement(&g_nbells) - 1;
#else
    k = __atomic_add_fetch(&g_nbells, 1, __ATOMIC_SEQ_CST) - 1;
#endif
    if (k < 16384) g_bells[k] = seq;
    return 1;
}

static void bridge_reset(void) {
    uint32_t type = yscr__in.type;
    int32_t up = yscr__in.up;
    memset(&yscr__in, 0, sizeof yscr__in);
    yscr__in.type = type;
    yscr__in.up = up;
    g_nbells = 0;
    g_bell_refuse = 0;
}

static yin_event box_event(int control) {
    yin_event e;
    memset(&e, 0, sizeof e);
    e.t = 1000 + control;
    e.kind = YIN_KIND_BOX;
    e.type = YIN_PRESS;
    e.control = (uint32_t)control;
    return e;
}

#define BRIDGE_THREADS 4
#define BRIDGE_EACH 1000
#if defined(_WIN32)
static DWORD WINAPI bridge_producer(LPVOID arg) {
#else
static void* bridge_producer(void* arg) {
#endif
    int id = (int)(intptr_t)arg, i;
    for (i = 0; i < BRIDGE_EACH; i++) {
        yin_event e = box_event(i);
        e.device = (uint32_t)id;
        yscr_push_input(&e);
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

/* v0.22.0: a reader that keeps pushing while no screen is up */
static volatile int32_t g_hammer_phase, g_hammer_ack, g_hammer_stop;
#if defined(_WIN32)
static DWORD WINAPI refused_hammer(LPVOID arg) {
#else
static void* refused_hammer(void* arg) {
#endif
    yin_event e = box_event(3);
    (void)arg;
    while (!yscr__a_load(&g_hammer_stop)) {
        if (yscr__a_load(&g_hammer_phase)) (void)yscr_push_input(&e);
        else {
            yscr__a_store(&g_hammer_ack, 1);
            TEST_YIELD();
        }
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

/* v0.22.0: a close from inside a push (an SDL event watch that closes;
 * unsupported) is refused at entry: the screen stays open and usable, and
 * the owner's later close completes. Needs a screen's SDL up (up > 0). */
static void test_close_refused(void) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    yscr_input_stats st;
    yscr_desc d;
    yin_event e = box_event(2);
    int i;
    uint32_t before;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    yscr_get_input_stats(&st);
    before = st.close_refused;
    g_bell_close = &s;
    CHECK_I(yscr_push_input(&e), YSCR_OK);
    CHECK(g_bell_close == NULL);
    CHECK_I(yscr__in_depth, 0);
    CHECK(yscr_is_open(&s));
    CHECK(strstr(yscr_error(&s), "close: refused") != NULL);
    yscr_get_input_stats(&st);
    CHECK_I(st.close_refused, before + 1);
    for (i = 0; i < 5; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    /* inside a push (the depth as a watch sees it): open refuses too, its
     * failure would close there */
    yscr__in_depth = 1;
    yscr_close(&s);
    CHECK(yscr_is_open(&s));
    {
        yscr_screen s2;
        memset(&s2, 0, sizeof s2);
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_SIM;
        CHECK(!yscr_open(&s2, &d));
        CHECK(strstr(yscr_error(&s2), "open: refused") != NULL);
    }
    yscr__in_depth = 0;
    yscr_get_input_stats(&st);
    CHECK_I(st.close_refused, before + 2);
    yscr_close(&s);
    CHECK(!yscr_is_open(&s));
    yscr_get_input_stats(&st);
    CHECK_I(st.close_refused, before + 2);
}

/* v0.22.0: the gate around SDL's quit. A failed open closes, and with it
 * SDL's video, while a device's reader thread may push (the player opens
 * its VPixx and box devices before the screen). */
static void test_bridge_gate(void) {
    yin_event e = box_event(1);
    yscr_input_stats st;
    int i, refused_bells = 0, live = 0;
    long long t0;
    int was_virtual = g_virtual;
    g_virtual = 1;
    CHECK_I(yscr__in.up, 1);
    /* a refused doorbell, then the last close: pushes return CLOSED, store
     * nothing and are counted */
    g_bell_refuse = 1;
    CHECK_I(yscr_push_input(&e), YSCR_OK);
    g_bell_refuse = 0;
    CHECK_I(yscr__in.pending, 1);
    t0 = g_vt;
    CHECK_I(yscr__in_close(), 1);
    CHECK(g_vt == t0);                                   /* nothing inside: no wait */
    CHECK_I(yscr__in.up, 0);
    CHECK_I(yscr_push_input(&e), YSCR_ERR_CLOSED);
    CHECK_I(yscr__in.next, 1);
    CHECK_I(yscr__in.busy, 0);
    yscr_get_input_stats(&st);
    CHECK_I(st.closed, 1);
    CHECK_I(st.sdl_kept, 0);
    /* the next open, with a push that read up before the close and is
     * being refused now (busy counts it): the old session's refused
     * doorbell is not rung in the new one, and its record does not count
     * as overwritten; no flush (SDL quit, its queue with it) */
    g_nbells = 0;
    g_flushes = 0;
    yscr__a_inc(&yscr__in.busy);                         /* a push that read up before the close */
    yscr__in_up();
    yscr__a_dec(&yscr__in.busy);
    CHECK_I(g_flushes, 0);
    CHECK_I(yscr__in.pending, 0);
    CHECK_I(yscr__in_rebell(), 0);
    CHECK_I(g_nbells, 0);
    for (i = 0; i < YSCR_INPUT_STORE; i++) {
        if (yscr__in.slot[i].bell) refused_bells++;
        if (yscr__in.slot[i].state == 1) live++;
    }
    CHECK_I(refused_bells, 0);
    CHECK_I(live, 0);
    CHECK_I(yscr_push_input(&e), YSCR_OK);
    CHECK_I(yscr__in.overwritten, 0);
    /* two screens up: the first close keeps the gate open */
    yscr__in_up();
    CHECK_I(yscr__in_close(), 1);
    CHECK_I(yscr_push_input(&e), YSCR_OK);
    /* the last close while another thread's push is inside SDL (busy held
     * here): the close waits the bound, then keeps SDL up and counts it */
    yscr__a_inc(&yscr__in.busy);
    t0 = g_vt;
    CHECK_I(yscr__in_close(), 0);
    CHECK(g_vt - t0 >= YSCR__IN_QUIET_NS);
    CHECK_I(yscr__in.keep, 1);
    yscr_get_input_stats(&st);
    CHECK_I(st.sdl_kept, 1);
    /* a push with no screen up stays out of busy: it cannot look like a
     * push still inside to the next open */
    CHECK_I(yscr__in.busy, 1);
    CHECK_I(yscr_push_input(&e), YSCR_ERR_CLOSED);
    CHECK_I(yscr__in.busy, 1);
    /* the next open with that push still inside: the store is not reset
     * under it, and its later close does not wait (SDL never quits now) */
    yscr__in.slot[5].bell = 1;
    yscr__in.pending = 1;
    g_flushes = 0;
    yscr__in_up();
    CHECK_I(yscr__in.slot[5].bell, 1);
    CHECK_I(yscr__in.pending, 1);
    CHECK_I(g_flushes, 1);                               /* the kept SDL's queue, once */
    t0 = g_vt;
    CHECK_I(yscr__in_close(), 1);
    CHECK(g_vt == t0);
    yscr__a_dec(&yscr__in.busy);
    /* the session after: the store resets (nothing inside), no flush */
    yscr__in.slot[5].bell = 1;
    yscr__in_up();
    CHECK_I(yscr__in.slot[5].bell, 0);
    CHECK_I(g_flushes, 1);
    CHECK_I(yscr__in_close(), 1);
    /* after a kept close, a reader's pushes being refused while the first
     * screen comes up: none is a push still inside, so the store resets
     * every time (2000 opens against a thread pushing all the while) */
    bridge_reset();
    yscr__in.keep = 1;
    yscr__in_up();
    {
        int k, skipped = 0;
#if defined(_WIN32)
        HANDLE th;
#else
        pthread_t th;
#endif
        yscr__a_store(&g_hammer_stop, 0);
        yscr__a_store(&g_hammer_phase, 0);
        yscr__a_store(&g_hammer_ack, 0);
#if defined(_WIN32)
        th = CreateThread(NULL, 0, refused_hammer, NULL, 0, NULL);
#else
        pthread_create(&th, NULL, refused_hammer, NULL);
#endif
        while (!yscr__a_load(&g_hammer_ack)) TEST_YIELD();
        for (k = 0; k < 2000; k++) {
            int spin;
            CHECK_I(yscr__in_close(), 1);
            yscr__a_store(&g_hammer_phase, 1);
            for (spin = 0; spin < 200; spin++) (void)yscr__a_load(&yscr__in.next);
            yscr__a_store(&yscr__in.pending, 1);
            yscr__in_up();
            if (yscr__a_load(&yscr__in.pending) != 0) skipped++;
            yscr__a_store(&g_hammer_phase, 0);
            yscr__a_store(&g_hammer_ack, 0);
            while (!yscr__a_load(&g_hammer_ack)) TEST_YIELD();
        }
        yscr__a_store(&g_hammer_stop, 1);
#if defined(_WIN32)
        WaitForSingleObject(th, INFINITE);
        CloseHandle(th);
#else
        pthread_join(th, NULL);
#endif
        CHECK_I(skipped, 0);
    }
    CHECK_I(yscr__in_close(), 1);
    g_virtual = was_virtual;
    yscr__in_up();                                       /* as the cases after this one found it */
    bridge_reset();
}

/* v0.4.0: the input bridge on its seam (no SDL): store, doorbell, decode. */
static void test_bridge(void) {
    static script c;
    yscr_screen s;
    yin_event e, o;
    yscr_input_stats st;
    int i, j, n, seq_b, recs = 0, last[BRIDGE_THREADS];
    bridge_reset();
    yscr__in.type = 0;
    e = box_event(1);
    CHECK_I(yscr_push_input(&e), YSCR_ERR_CLOSED);     /* no SDL screen yet */
    CHECK_I(yscr_push_input(NULL), YSCR_ERR_ARG);
    yscr__in.type = 0x8001;                              /* as SDL_RegisterEvents gives */
    CHECK_I(yscr_push_input(&e), YSCR_ERR_CLOSED);     /* registered, no screen's SDL up */
    CHECK_I(yscr__in.next, 0);
    yscr__in_up();                                       /* the window part of an open */
    CHECK_I(yscr_input_event_type(), 0x8001);
    /* in order, each doorbell its own record, the producer's stamp kept */
    for (i = 0; i < 3; i++) { e = box_event(i); CHECK_I(yscr_push_input(&e), YSCR_OK); }
    CHECK_I(g_nbells, 3);
    for (i = 0; i < 3; i++) {
        CHECK(yscr__in_decode(NULL, g_bells[i], &o));
        CHECK_I(o.control, i);
        CHECK_I(o.t, 1000 + i);
    }
    CHECK(!yscr__in_decode(NULL, g_bells[1], &o));       /* decoded already: not lost */
    CHECK_I(yscr__in.lost, 0);
    /* a skipped doorbell keeps its record, and no later doorbell takes it */
    bridge_reset();
    for (i = 0; i < 3; i++) { e = box_event(10 + i); yscr_push_input(&e); }
    CHECK(yscr__in_decode(NULL, g_bells[2], &o));
    CHECK_I(o.control, 12);
    CHECK(yscr__in_decode(NULL, g_bells[0], &o));
    CHECK_I(o.control, 10);
    seq_b = g_bells[1];
    CHECK(yscr__in_decode(NULL, seq_b, &o));            /* late, still its own */
    CHECK_I(o.control, 11);
    /* never decoded: overwritten when the store wraps, then reported lost */
    bridge_reset();
    e = box_event(77);
    yscr_push_input(&e);
    seq_b = g_bells[0];
    for (i = 0; i < YSCR_INPUT_STORE; i++) { e = box_event(i); yscr_push_input(&e); }
    CHECK_I(yscr__in.overwritten, 1);
    CHECK(!yscr__in_decode(NULL, seq_b, &o));
    CHECK_I(yscr__in.lost, 1);
    CHECK(yscr__in_decode(NULL, g_bells[1 + YSCR_INPUT_STORE - 1], &o));
    CHECK_I(o.control, YSCR_INPUT_STORE - 1);
    /* SDL's queue full: the doorbell is refused, the record kept, and the
     * doorbell rung again later, oldest first */
    bridge_reset();
    g_bell_refuse = 1;
    for (i = 0; i < 3; i++) { e = box_event(20 + i); CHECK_I(yscr_push_input(&e), YSCR_OK); }
    CHECK_I(g_nbells, 0);
    CHECK_I(yscr__in.refused, 3);
    CHECK_I(yscr__in.pending, 3);
    CHECK_I(yscr__in_rebell(), 0);                       /* still full */
    g_bell_refuse = 0;
    CHECK_I(yscr__in_rebell(), 3);
    CHECK_I(yscr__in.pending, 0);
    for (i = 0; i < 3; i++) {
        CHECK(yscr__in_decode(NULL, g_bells[i], &o));
        CHECK_I(o.control, 20 + i);
    }
    CHECK_I(yscr__in_rebell(), 0);
    /* a refused doorbell whose record was decoded some other way: nothing to ring */
    g_bell_refuse = 1;
    e = box_event(30);
    yscr_push_input(&e);
    g_bell_refuse = 0;
    CHECK(yscr__in_take(3, &o, NULL) == 1);              /* sequence 3 */
    CHECK_I(yscr__in.pending, 0);
    CHECK_I(yscr__in_rebell(), 0);
    /* producer threads: every event once, each producer's in its order */
    bridge_reset();
    {
#if defined(_WIN32)
        HANDLE th[BRIDGE_THREADS];
        for (i = 0; i < BRIDGE_THREADS; i++) th[i] = CreateThread(NULL, 0, bridge_producer, (LPVOID)(intptr_t)i, 0, NULL);
        WaitForMultipleObjects(BRIDGE_THREADS, th, TRUE, INFINITE);
        for (i = 0; i < BRIDGE_THREADS; i++) CloseHandle(th[i]);
#else
        pthread_t th[BRIDGE_THREADS];
        for (i = 0; i < BRIDGE_THREADS; i++) pthread_create(&th[i], NULL, bridge_producer, (void*)(intptr_t)i);
        for (i = 0; i < BRIDGE_THREADS; i++) pthread_join(th[i], NULL);
#endif
    }
    CHECK_I(g_nbells, BRIDGE_THREADS * BRIDGE_EACH);
    for (i = 0; i < BRIDGE_THREADS; i++) last[i] = -1;
    n = 0;
    for (i = 0; i < (int)g_nbells; i++) {
        if (!yscr__in_decode(NULL, g_bells[i], &o)) continue;
        n++;
        if (o.device < BRIDGE_THREADS) {
            if ((int)o.control <= last[o.device]) { CHECK((int)o.control > last[o.device]); break; }
            last[o.device] = (int)o.control;
        }
    }
    CHECK_I(n, BRIDGE_THREADS * BRIDGE_EACH);
    for (i = 0; i < BRIDGE_THREADS; i++) CHECK_I(last[i], BRIDGE_EACH - 1);
    yscr_get_input_stats(&st);
    CHECK_I(st.stored, BRIDGE_THREADS * BRIDGE_EACH);
    CHECK_I(st.overwritten, 0);
    CHECK_I(st.lost, 0);
    /* the ring record at begin(): once per change */
    bridge_reset();
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    g_bell_refuse = 1;
    e = box_event(1);
    yscr_push_input(&e);
    g_bell_refuse = 0;
    yscr__in_log(&s);
    yscr__in_log(&s);                                    /* no change: no record */
    yscr__in_rebell();
    yscr__in_log(&s);                                    /* only the waiting count fell */
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++)
        if (g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_INPUT_LOST) {
            CHECK_I(g_ev[j].u.u32[1], 1);
            CHECK_I(g_ev[j].u.u32[3], 1);
            recs++;
        }
    CHECK_I(recs, 1);
    bridge_reset();
    test_close_refused();
    bridge_reset();
    test_bridge_gate();
}

/* v0.4.1: the second-report filter (INPUT, "Second key reports") on
 * synthetic SDL 3.4 patterns: a raw report, then its message report. */
#define KMS(x) ((int64_t)(x) * 1000000)

static yin_event key_ev(int64_t t, uint32_t sc, uint32_t dev, int type, int repeat) {
    yin_event e;
    memset(&e, 0, sizeof e);
    e.t = t;
    e.kind = YIN_KIND_KEYBOARD;
    e.type = (uint8_t)type;
    e.control = sc;
    e.device = dev;
    e.flags = (uint8_t)(repeat ? YIN_REPEAT : 0);
    return e;
}

/* down and up of one report; returns what passed: 1 down, 2 up */
static int key_tap(yscr_screen* s, int64_t t, uint32_t sc, uint32_t dev) {
    yin_event d = key_ev(t, sc, dev, YIN_PRESS, 0), u = key_ev(t + 30000, sc, dev, YIN_RELEASE, 0);
    int k = yscr__key_keep(s, &d) ? 1 : 0;
    return k | (yscr__key_keep(s, &u) ? 2 : 0);
}

static void test_key_double(void) {
    static script c;
    static const int gap_ms[] = { 10, 49, 51, 200 };
    yscr_screen s;
    yscr_desc d;
    yscr_input_stats st;
    yin_event e;
    int i, j, n, recs = 0;
    /* doubled taps: kept within 50 ms, two presses beyond */
    for (i = 0; i < 4; i++) {
        bridge_reset();
        CHECK_I(key_tap(NULL, KMS(1000), 9, 0), 3);
        CHECK_I(key_tap(NULL, KMS(1000 + gap_ms[i]), 9, 0), gap_ms[i] < 50 ? 0 : 3);
        CHECK_I(yscr__in.key_doubles, gap_ms[i] < 50 ? 1 : 0);
        CHECK_I(yscr__in.key_double_ups, gap_ms[i] < 50 ? 1 : 0);
    }
    /* 0 ms: the raw report with the keyboard's id, the message one with 0 */
    bridge_reset();
    CHECK_I(key_tap(NULL, KMS(1000), 9, 65537), 3);
    CHECK_I(key_tap(NULL, KMS(1000), 9, 0), 0);
    /* the bounds: 49.999999 ms dropped, 50 ms kept */
    bridge_reset();
    CHECK_I(key_tap(NULL, KMS(1000), 9, 0), 3);
    CHECK_I(key_tap(NULL, KMS(1050) - 1, 9, 0), 0);
    bridge_reset();
    CHECK_I(key_tap(NULL, KMS(1000), 9, 0), 3);
    CHECK_I(key_tap(NULL, KMS(1050), 9, 0), 3);
    /* the message report stamped first (a tick-quantized time) */
    bridge_reset();
    CHECK_I(key_tap(NULL, KMS(1000), 9, 0), 3);
    CHECK_I(key_tap(NULL, KMS(995), 9, 0), 0);
    /* down, down, up, up: the kept press's own up passes, the second drops */
    bridge_reset();
    e = key_ev(KMS(1000), 9, 65537, YIN_PRESS, 0);
    CHECK(yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1009), 9, 0, YIN_PRESS, 0);
    CHECK(!yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1080), 9, 65537, YIN_RELEASE, 0);
    CHECK(yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1089), 9, 0, YIN_RELEASE, 0);
    CHECK(!yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1200), 9, 0, YIN_RELEASE, 0);  /* a stray up: not ours to drop */
    CHECK(yscr__key_keep(NULL, &e));
    /* v0.4.2: two keyboards on one key, and the second report's key-up
     * (device 0) comes while the other keyboard holds the key. Up to
     * v0.4.1 it took that keyboard's press: no key_double_ups, and the
     * other keyboard's own key-up passed too (trial_two_keyboards). Both
     * orders of the two first key-ups. */
    for (j = 0; j < 2; j++) {
        bridge_reset();
        e = key_ev(KMS(1000), 9, 65601, YIN_PRESS, 0);
        CHECK(yscr__key_keep(NULL, &e));
        e = key_ev(KMS(1009), 9, 0, YIN_PRESS, 0);       /* its second report */
        CHECK(!yscr__key_keep(NULL, &e));
        e = key_ev(KMS(1020), 9, 65659, YIN_PRESS, 0);   /* the other keyboard */
        CHECK(yscr__key_keep(NULL, &e));
        e = key_ev(KMS(j ? 1089 : 1080), 9, 65601, YIN_RELEASE, 0);
        CHECK(yscr__key_keep(NULL, &e));
        e = key_ev(KMS(j ? 1080 : 1089), 9, 0, YIN_RELEASE, 0);
        CHECK(!yscr__key_keep(NULL, &e));
        e = key_ev(KMS(1100), 9, 65659, YIN_RELEASE, 0);
        CHECK(yscr__key_keep(NULL, &e));
        CHECK_I(yscr__in.key_doubles, 1);
        CHECK_I(yscr__in.key_double_ups, 1);
    }
    /* the kept report is device 0 and the raw one dropped, while another
     * keyboard holds the key from earlier (its slot first in the table):
     * device 0's key-up is the kept press's, the raw key-up drops, and the
     * other keyboard's key-up passes */
    bridge_reset();
    e = key_ev(KMS(900), 9, 65659, YIN_PRESS, 0);
    CHECK(yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1000), 9, 0, YIN_PRESS, 0);
    CHECK(yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1001), 9, 65601, YIN_PRESS, 0);
    CHECK(!yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1080), 9, 0, YIN_RELEASE, 0);
    CHECK(yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1081), 9, 65601, YIN_RELEASE, 0);
    CHECK(!yscr__key_keep(NULL, &e));
    e = key_ev(KMS(1200), 9, 65659, YIN_RELEASE, 0);
    CHECK(yscr__key_keep(NULL, &e));
    CHECK_I(yscr__in.key_double_ups, 1);
    /* distinct keys 2 ms apart; two keyboards on one key 5 ms apart */
    bridge_reset();
    CHECK_I(key_tap(NULL, KMS(1000), 9, 0), 3);
    CHECK_I(key_tap(NULL, KMS(1002), 13, 0), 3);
    CHECK_I(key_tap(NULL, KMS(2000), 9, 11), 3);
    CHECK_I(key_tap(NULL, KMS(2005), 9, 22), 3);
    CHECK_I(yscr__in.key_doubles, 0);
    /* a held key: SDL marks the second report a repeat, and OS repeats
     * 33 ms apart all pass; one up */
    bridge_reset();
    e = key_ev(KMS(1000), 9, 0, YIN_PRESS, 0);
    CHECK(yscr__key_keep(NULL, &e));
    for (j = 1; j <= 5; j++) {
        e = key_ev(KMS(1000) + j * KMS(9), 9, 0, YIN_PRESS, 1);
        CHECK(yscr__key_keep(NULL, &e));
    }
    e = key_ev(KMS(1100), 9, 0, YIN_RELEASE, 0);
    CHECK(yscr__key_keep(NULL, &e));
    CHECK_I(yscr__in.key_doubles, 0);
    /* one report decoded twice: the event twice */
    bridge_reset();
    e = key_ev(KMS(1000), 9, 0, YIN_PRESS, 0);
    CHECK(yscr__key_keep(NULL, &e));
    CHECK(yscr__key_keep(NULL, &e));
    CHECK_I(yscr__in.key_doubles, 0);
    /* other kinds pass */
    bridge_reset();
    e = key_ev(KMS(1000), 1, 0, YIN_PRESS, 0);
    e.kind = YIN_KIND_MOUSE;
    CHECK(yscr__key_keep(NULL, &e));
    e.t += KMS(5);
    CHECK(yscr__key_keep(NULL, &e));
    /* more keys than the table: the oldest goes, the newest still filter */
    bridge_reset();
    for (j = 0; j < 20; j++) CHECK_I(key_tap(NULL, KMS(1000) + j, 4u + (uint32_t)j, 0), 3);
    for (j = 4; j < 20; j++) CHECK_I(key_tap(NULL, KMS(1010) + j, 4u + (uint32_t)j, 0), 0);
    CHECK_I(yscr__in.key_doubles, 16);
    /* the public call; the counters */
    bridge_reset();
    e = key_ev(KMS(1000), 9, 0, YIN_PRESS, 0);
    CHECK(yscr_key_filter(NULL, &e));
    e.t = KMS(1009);
    CHECK(!yscr_key_filter(NULL, &e));
    e.type = YIN_RELEASE;
    CHECK(yscr_key_filter(NULL, &e));                  /* the kept press's up */
    CHECK(!yscr_key_filter(NULL, &e));                 /* the second's */
    CHECK(!yscr_key_filter(NULL, NULL));
    yscr_get_input_stats(&st);
    CHECK_I(st.key_doubles, 1);
    CHECK_I(st.key_double_ups, 1);
    /* a screen: its window, off, the ring record */
    bridge_reset();
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = &c;
    d.ring = &g_ring;
    d.display_index = 7;
    d.key_dedup_ns = 1000000001;
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "key_dedup_ns") != NULL);
    d.key_dedup_ns = KMS(10);
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) return;
    CHECK_I(key_tap(&s, KMS(1000), 9, 65537), 3);
    CHECK_I(key_tap(&s, KMS(1009), 9, 0), 0);
    CHECK_I(key_tap(&s, KMS(1020), 9, 0), 3);        /* 11 ms after: two presses */
    e = key_ev(KMS(1025), 9, 0, YIN_PRESS, 0);        /* dropped, its up still to come */
    CHECK(!yscr__key_keep(&s, &e));
    s.key_dedup_ns = -1;                              /* off: every report */
    e.type = YIN_RELEASE;
    CHECK(yscr__key_keep(&s, &e));
    CHECK_I(key_tap(&s, KMS(1026), 9, 0), 3);
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++)
        if (g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_KEY_DOUBLE && recs++ == 0) {
            CHECK_I(g_ev[j].t_ns, KMS(1009));
            CHECK_I(g_ev[j].aux, 7);
            CHECK_I(g_ev[j].u.i64[0], KMS(9));
            CHECK_I(g_ev[j].u.u32[2], 9);
            CHECK_I(g_ev[j].u.u32[3], 0);
            CHECK_I(g_ev[j].u.u32[4], 65537);
        }
    CHECK_I(recs, 2);
    /* desc 0 is 50 ms */
    bridge_reset();
    ring_reset();
    d.key_dedup_ns = 0;
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) return;
    CHECK_I(key_tap(&s, KMS(1000), 9, 0), 3);
    CHECK_I(key_tap(&s, KMS(1049), 9, 0), 0);
    yscr_close(&s);
    bridge_reset();
}

/* v0.3.5: the raw mouse reader's pure parts on synthetic RAWMOUSE data:
 * the decoder, the queue, the unlisted-device log, the guard, the refusal. */
static void test_raw_mice(void) {
    static script c;
    yscr_screen s;
    yscr_desc d;
    yscr_mouse_event e, out;
    int j, n, unlisted_recs = 0, rm_recs = 0;
    int32_t susp = 0;
    /* the decoder: winuser.h's RI_MOUSE_* bits */
    yscr__mouse_decode(0, 0x0001 | 0x0008, 0, 3, -4, 0x77, 1000, &e);
    CHECK_I(e.down, YSCR_MOUSE_LEFT);
    CHECK_I(e.up, YSCR_MOUSE_RIGHT);
    CHECK_I(e.dx, 3);
    CHECK_I(e.dy, -4);
    CHECK_I(e.device, 0x77);
    CHECK_I(e.t, 1000);
    CHECK_I(e.flags, 0);
    yscr__mouse_decode(0, 0x0010 | 0x0040 | 0x0200, 0, 0, 0, 1, 0, &e);
    CHECK_I(e.down, YSCR_MOUSE_MIDDLE | YSCR_MOUSE_X1);
    CHECK_I(e.up, YSCR_MOUSE_X2);
    yscr__mouse_decode(0, 0x0020 | 0x0080 | 0x0100 | 0x0002 | 0x0004, 0, 0, 0, 1, 0, &e);
    CHECK_I(e.up, YSCR_MOUSE_MIDDLE | YSCR_MOUSE_X1 | YSCR_MOUSE_LEFT);
    CHECK_I(e.down, YSCR_MOUSE_X2 | YSCR_MOUSE_RIGHT);
    yscr__mouse_decode(0, 0x0400, (uint16_t)0xFF88, 0, 0, 1, 0, &e);     /* one notch toward the user */
    CHECK_I(e.wheel, -120);
    CHECK_I(e.hwheel, 0);
    yscr__mouse_decode(0, 0x0800, 240, 0, 0, 1, 0, &e);
    CHECK_I(e.hwheel, 240);
    CHECK_I(e.wheel, 0);
    yscr__mouse_decode(0x0001 | 0x0002, 0, 0, 65535, 32768, 1, 0, &e);
    CHECK_I(e.flags, YSCR_MOUSE_ABSOLUTE | YSCR_MOUSE_VIRTUAL_DESKTOP);
    CHECK_I(e.dx, 65535);
    /* the reader's reports go onto the bridge (origin 1); the deprecated
     * yscr_poll_mouse() reads them back, one event of a report at a time */
    bridge_reset();
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    yscr__device_log(&s, YSCR_DEV_MOUSE, YSCR_DEV_PRESENT, 0x77, "Mouse");
    {
        yin_event ev[12], o;
        int k, nn;
        yscr__mouse_decode(0, 0x0001, 0, 0, 0, 0x77, 10, &e);
        nn = yin_from_mouse(&e, ev, 12);
        for (k = 0; k < nn; k++) yscr__in_push(&ev[k], 1);
        memset(&o, 0, sizeof o);
        o.kind = YIN_KIND_BOX;                       /* another producer's */
        yscr__in_push(&o, 0);
        yscr__mouse_decode(0, 0, 0, 5, -2, 0x99, 11, &e);
        nn = yin_from_mouse(&e, ev, 12);
        for (k = 0; k < nn; k++) yscr__in_push(&ev[k], 1);
        yscr__in_push(&ev[0], 1);
        yscr__mouse_decode(0, 0x0400, 120, 0, 0, 0, 12, &e);         /* injected */
        nn = yin_from_mouse(&e, ev, 12);
        for (k = 0; k < nn; k++) yscr__in_push(&ev[k], 1);
    }
    CHECK(yscr_poll_mouse(&s, &out));
    CHECK_I(out.flags & YSCR_MOUSE_UNLISTED, 0);
    CHECK_I(out.down, YSCR_MOUSE_LEFT);
    CHECK_I(out.t, 10);
    CHECK(yscr_poll_mouse(&s, &out));
    CHECK_I(out.flags & YSCR_MOUSE_UNLISTED, YSCR_MOUSE_UNLISTED);
    CHECK_I(out.dx, 5);
    CHECK_I(out.dy, -2);
    CHECK(yscr_poll_mouse(&s, &out));
    CHECK_I(out.flags & YSCR_MOUSE_UNLISTED, YSCR_MOUSE_UNLISTED);
    CHECK(yscr_poll_mouse(&s, &out));
    CHECK_I(out.flags, 0);
    CHECK_I(out.wheel, 120);
    CHECK(!yscr_poll_mouse(&s, &out));
    {   /* their doorbells now decode as taken, not lost; the box event decodes */
        yin_event o;
        int k, taken = 0, decoded = 0;
        for (k = 0; k < (int)g_nbells; k++) {
            if (yscr__in_decode(&s, g_bells[k], &o)) { decoded++; CHECK_I(o.kind, YIN_KIND_BOX); }
            else taken++;
        }
        CHECK_I(decoded, 1);
        CHECK_I(taken, 4);
        CHECK_I(yscr__in.lost, 0);
    }
    /* the guard: relative mode suspends once; a lost registration asks again */
    CHECK_I(yscr__rm_guard(&susp, 0, 1), 0);
    CHECK_I(yscr__rm_guard(&susp, 1, 1), YSCR_RAW_MICE_SUSPENDED);
    CHECK_I(yscr__rm_guard(&susp, 1, 0), 0);
    CHECK_I(yscr__rm_guard(&susp, 0, 0), YSCR_RAW_MICE_REGISTERED);
    CHECK_I(susp, 0);
    CHECK_I(yscr__rm_guard(&susp, 0, 1), 0);
    yscr__rm_log(&s, YSCR_RAW_MICE_REGISTERED);
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* r = &g_ev[j];
        if (r->source != YRT_SRC_SCREEN) continue;
        if (r->kind == YSCR_EV_DEVICE && r->u.u64[1] == 0x99) {
            CHECK_I(r->u.u32[0], YSCR_DEV_MOUSE);
            CHECK_I(r->u.u32[1], YSCR_DEV_ADDED);
            CHECK(!strcmp(YSCR_DEV_NAME_OF(r), "raw, not in SDL's list"));
            unlisted_recs++;
        }
        if (r->kind == YSCR_EV_RAW_MICE) {
            CHECK_I(r->u.u32[0], YSCR_RAW_MICE_REGISTERED);
            rm_recs++;
        }
    }
    CHECK_I(unlisted_recs, 1);
    CHECK_I(rm_recs, 1);
    /* refused where there is no reader: the simulated display */
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.raw_mice = true;
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "raw_mice") != NULL);
}

/* The snap: nearest vblank at lead 0.5, the next one at or after under
 * YSCR_LEAD_NONE; a hold to a later vblank lands on it, natively or by
 * the header's own wait. */
static void test_snap_and_hold(int native, double lead) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    int i, checked = 0, j, n;
    int64_t want[100];
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = native;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, lead, 3));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 100; i++) {
        int ahead = i % 4;
        /* offsets inside +-0.4 frame, and one 1 us after the vblank */
        int64_t u = (i % 3 == 0) ? 1000 : ((i % 3 == 1) ? -(int64_t)(0.4 * P_NS) : (int64_t)(0.4 * P_NS));
        int64_t t, expect;
        yscr_record out;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        t = f.onset + (int64_t)ahead * P_NS + u;
        expect = f.onset + (int64_t)ahead * P_NS;
        if (lead < 0 && u > 0) expect += P_NS;          /* never early */
        want[i] = expect;
        CHECK_I(yscr_flip_at(&s, t, &out), YSCR_OK);
        if (!(out.flags & YSCR_FLIP_LATE_TARGET) && expect >= f.onset) CHECK_I(out.planned, expect);
    }
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx, flags;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        if (idx >= 100 || (flags & YSCR_FLIP_LATE_TARGET)) continue;
        CHECK_I((int64_t)e->t_ns, want[idx]);
        CHECK(!(flags & YSCR_FLIP_EARLY));
        checked++;
    }
    CHECK(checked >= 60);
}

/* Held frames on a DXGI-like display, from the probe of 2026-10-09
 * (docs/screen.md, "Held frames a vblank early"): the vblanks stay on the
 * grid, but the OS's count loses a vblank now and then, and in episodes
 * the OS's time is up to 0.45 period off the vblank, some of them in
 * agreement with each other. Each frame flips on the vblank nearest its
 * time. Before v0.4.3 the grid moved to such a time, the next hold woke
 * before the real vblank and its frame showed a vblank early; and a count
 * that had lost a vblank flagged on-time frames EARLY.
 * jump > 0: from that vblank on, the vblanks themselves come 0.3 period
 * later (the display's timing changed). The grid moves there after 16
 * agreeing times; until then frames may show early, after it none does. */
static void test_held_off_grid(int jump) {
    static script c;
    yscr_screen s;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    static int64_t want[600];
    yscr_sync_info si;
    int i, j, n, checked = 0, unstable = 0, early = 0, late_part = 0;
    int64_t lag = 0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    for (i = 0; i < MAX_ID; i++) {
        int k = i % 20;
        if (jump) {
            c.vb_off[i] = i >= jump ? (int64_t)P_NS * 3 / 10 : 0;
            continue;
        }
        if (k == 7 || k == 13) lag++;   /* 13: a lost count with an on-grid time */
        c.count_off[i] = lag;
        if (k == 7) c.t_off[i] = -(int64_t)P_NS * 40 / 100;
        if (k == 8) c.t_off[i] = (int64_t)P_NS * 30 / 100;
        if (k >= 9 && k <= 11) c.t_off[i] = -(int64_t)P_NS * 45 / 100;   /* 3 agree */
    }
    ring_reset();
    CHECK(open_scripted(&s, &c, 0.5, 4));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 600; i++) {
        int ahead = i % 5;
        int64_t u = (int64_t)P_NS * ((i * 7) % 9 - 4) / 10;   /* within +-0.4 period */
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        want[i] = f.onset + (int64_t)ahead * P_NS;
        CHECK_I(yscr_flip_at(&s, want[i] + u, NULL), YSCR_OK);
    }
    yscr_sync_check(&s, &si);
    CHECK_I(si.untimed, 0);
    CHECK(si.peak < 16);
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx, flags;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        if (idx >= 600 || (flags & YSCR_FLIP_LATE_TARGET)) continue;
        checked++;
        if (flags & YSCR_FLIP_GRID_UNSTABLE) {
            unstable++;
            CHECK_I(YSCR_EV_TIER_OF(e->u.u16[5]), YSCR_TIER_2);
        }
        if (flags & YSCR_FLIP_EARLY) early++;
        if (!jump || idx >= 300) {
            /* on the vblank asked for, and the onset is that vblank's time */
            CHECK_I((int64_t)e->t_ns, want[idx]);
            CHECK(!(flags & YSCR_FLIP_EARLY));
            CHECK_I(e->u.u16[4], 0);
            if (jump) CHECK(!(flags & YSCR_FLIP_GRID_UNSTABLE));
            late_part++;
        }
    }
    CHECK(checked >= 500);
    CHECK(late_part >= 250);
    if (jump) {
        CHECK(unstable >= 16 && unstable <= 17);   /* 16 agreeing times, then the grid moved */
        CHECK(early <= 17);
    } else {
        CHECK(unstable >= 100);
        CHECK_I(early, 0);
    }
}

/* Phases, wait_flip, offsets and the patch value clamp. */
static void test_phases_and_wait(void) {
    static script c;
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    yscr_record r;
    int64_t t0;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = &c;
    d.onset_offset_ns = 7000;
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) return;
    CHECK_I(yscr_wait_flip(&s, &r), YSCR_ERR_ORDER);   /* nothing flipped yet */
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I((f.onset - 7000 - c.t0) % P_NS, 0);
    t0 = now_ns();
    busy_until(t0 + 300000);
    yscr_mark(&s, YSCR_PHASE_EVALUATE);
    busy_until(now_ns() + 200000);
    yscr_mark(&s, YSCR_PHASE_UPLOAD);
    /* v0.20: a renderer extension's time; _GPU and indices out of range
     * are ignored, so the time since the last mark goes to DRAW */
    busy_until(now_ns() + 250000);
    yscr_mark(&s, YSCR_PHASE_EXTENSION);
    yscr_mark(&s, YSCR_PHASE_GPU);
    yscr_mark(&s, YSCR_N_PHASES);
    yscr_mark(&s, -1);
    yscr_set_patch(&s, 2.0f);
    CHECK_I(yscr_flip(&s), YSCR_OK);
    CHECK_I(yscr_wait_flip(&s, &r), YSCR_OK);
    CHECK(!(r.flags & YSCR_FLIP_PENDING));
    CHECK(r.phase_ns[YSCR_PHASE_EVALUATE] >= 300000);
    CHECK(r.phase_ns[YSCR_PHASE_UPLOAD] >= 200000);
    CHECK(r.phase_ns[YSCR_PHASE_UPLOAD] < 2000000);
    CHECK(r.phase_ns[YSCR_PHASE_EXTENSION] >= 250000);
    CHECK(r.phase_ns[YSCR_PHASE_EXTENSION] < 2000000);
    CHECK_I(r.phase_ns[YSCR_PHASE_SCRIPT], 0);
    CHECK_I(r.phase_ns[YSCR_PHASE_GPU], YSCR_PHASE_UNKNOWN);
    CHECK_I(YSCR_PHASE_EXTENSION, 6);
    CHECK_I(YSCR_N_PHASES, 7);
    if (!(r.flags & YSCR_FLIP_LATE_TARGET)) {
        CHECK_I(r.onset, f.onset);
        CHECK_I((r.onset - 7000 - c.t0) % P_NS, 0);
        CHECK_I(r.residual, 0);
    }
    CHECK(s.patch_value == 1.0f);
    /* a frame with no extension mark has none */
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I(yscr_flip(&s), YSCR_OK);
    CHECK_I(yscr_wait_flip(&s, &r), YSCR_OK);
    CHECK_I(r.phase_ns[YSCR_PHASE_EXTENSION], 0);
    yscr_close(&s);
}

/* Flips that were never shown, flips with no time, planned times, tiers
 * and min_tier. */
static void test_unshown_and_tiers(void) {
    static script c;
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    yscr_caps caps;
    int i, j, n, seen[6];
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_COMPOSED;
    /* warmup used ids 1 to 6 or more; act on ids far enough in */
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = &c;
    d.ring = &g_ring;
    d.min_tier = 1;
    ring_reset();
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) return;
    {
        uint64_t base = s.next_id + 1;   /* the id of frame 0 */
        c.act[base + 10] = 1;
        c.act[base + 11] = 2;
        c.act[base + 12] = 3;
        c.act[base + 13] = 4;
    }
    for (i = 0; i < 30; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_get_caps(&s, &caps);
    CHECK_I(caps.worst_tier, YSCR_TIER_3);
    CHECK(!caps.raw_keyboard);              /* no window: no raw keyboard path */
    yscr_close(&s);
    memset(seen, 0, sizeof seen);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx, flags, tier;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        tier = YSCR_EV_TIER_OF(e->u.u16[5]);
        if (flags & YSCR_FLIP_LATE_TARGET) continue;
        /* never shown: the ring carries the planned vblank */
        if (idx == 10) { CHECK(flags & YSCR_FLIP_SKIPPED); CHECK_I((int64_t)e->t_ns, e->u.i64[0]); CHECK_I(e->u.u16[4], 0); seen[0]++; }
        else if (idx == 11) { CHECK(flags & YSCR_FLIP_CANCELED); CHECK_I((int64_t)e->t_ns, e->u.i64[0]); seen[1]++; }
        else if (idx == 12) {
            CHECK(flags & YSCR_FLIP_OCCLUDED); CHECK(flags & YSCR_FLIP_ESTIMATED);
            CHECK_I((int64_t)e->t_ns, e->u.i64[0]); CHECK_I(tier, YSCR_TIER_3); seen[2]++;
        } else if (idx == 13) {
            CHECK(flags & YSCR_FLIP_ONSET_PLANNED); CHECK_I(tier, YSCR_TIER_3);
            CHECK(flags & YSCR_FLIP_BELOW_TIER); seen[3]++;
        } else if (idx > 14) {
            /* composed with an OS time: tier 2, below min_tier 1 */
            CHECK_I(tier, YSCR_TIER_2);
            CHECK(flags & YSCR_FLIP_BELOW_TIER);
            CHECK_I(e->u.u16[4], 0);
            seen[4]++;
        }
    }
    CHECK_I(seen[0], 1); CHECK_I(seen[1], 1); CHECK_I(seen[2], 1); CHECK_I(seen[3], 1);
    CHECK(seen[4] >= 10);
    /* the simulated display has its own tier */
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = P_NS;
    CHECK(yscr_open(&s, &d));
    for (i = 0; i < 3; i++) { CHECK_I(yscr_begin(&s, &f), YSCR_OK); CHECK_I(yscr_flip(&s), YSCR_OK); }
    {
        yscr_record r;
        CHECK_I(yscr_wait_flip(&s, &r), YSCR_OK);
        CHECK_I(r.tier, YSCR_TIER_SIM);
    }
    yscr_close(&s);
    d.min_tier = 4;
    CHECK(!yscr_open(&s, &d));
}

/* NSEvent stamps (INPUT, macOS), without a Mac: SDL 3.4's arithmetic on a
 * ring filled by hand. SDL's stamp is trunc(NSEvent.timestamp x 1e9) plus
 * its offset OFF in SDL ns; ysp_rt is mach ns plus MOFF. */
static int g_nsm_seq;
static void nsm_put(yscr__nsev* ring, int cls, int64_t t) {
    yscr__nsev* e = &ring[(uint32_t)++g_nsm_seq & (YSCR__NSM_N - 1)];
    e->t_ns = t;
    e->cls = (uint8_t)cls;
    e->seq = g_nsm_seq;
}

static void test_nsm_rules(void) {
    static yscr__nsev ring[YSCR__NSM_N];
    yscr__nsm_state st;
    const int64_t T = 1698580000000000LL;              /* mach ns: a Mac up 19.7 days      */
    const uint64_t OFF = (uint64_t)-1698580570430167LL; /* measured: SDL ns minus mach ns + 600 us */
    const int64_t BIAS = 600000, MOFF = 0;
    int64_t s_rt;
    int k;
    memset(ring, 0, sizeof ring);
    memset(&st, 0, sizeof st);
    g_nsm_seq = 0;
#define NSM_SDL(t) ((uint64_t)(t) + OFF)
    /* the classes of NSEvent types: keys, buttons and the 8 modifiers */
    CHECK_I(yscr__nsm_ns_class(10, 0x50), YSCR__NSM_KEY_DOWN);
    CHECK_I(yscr__nsm_ns_class(11, 0x50), YSCR__NSM_KEY_UP);
    CHECK_I(yscr__nsm_ns_class(1, 0), YSCR__NSM_BTN_DOWN);
    CHECK_I(yscr__nsm_ns_class(3, 0), YSCR__NSM_BTN_DOWN);
    CHECK_I(yscr__nsm_ns_class(25, 0), YSCR__NSM_BTN_DOWN);
    CHECK_I(yscr__nsm_ns_class(2, 0), YSCR__NSM_BTN_UP);
    CHECK_I(yscr__nsm_ns_class(4, 0), YSCR__NSM_BTN_UP);
    CHECK_I(yscr__nsm_ns_class(26, 0), YSCR__NSM_BTN_UP);
    CHECK_I(yscr__nsm_ns_class(12, 0x3B), YSCR__NSM_MOD + 0);   /* left control: SDL 224 */
    CHECK_I(yscr__nsm_ns_class(12, 0x38), YSCR__NSM_MOD + 1);   /* left shift: 225       */
    CHECK_I(yscr__nsm_ns_class(12, 0x3A), YSCR__NSM_MOD + 2);
    CHECK_I(yscr__nsm_ns_class(12, 0x37), YSCR__NSM_MOD + 3);
    CHECK_I(yscr__nsm_ns_class(12, 0x3E), YSCR__NSM_MOD + 4);
    CHECK_I(yscr__nsm_ns_class(12, 0x3C), YSCR__NSM_MOD + 5);
    CHECK_I(yscr__nsm_ns_class(12, 0x3D), YSCR__NSM_MOD + 6);
    CHECK_I(yscr__nsm_ns_class(12, 0x36), YSCR__NSM_MOD + 7);   /* right command: 231    */
    CHECK_I(yscr__nsm_ns_class(12, 0x39), -1);                  /* caps lock             */
    CHECK_I(yscr__nsm_ns_class(5, 0), -1);                      /* mouse moved           */
    /* a key down: its NSEvent's time, not SDL's */
    nsm_put(ring, YSCR__NSM_KEY_DOWN, T);
    s_rt = T + BIAS;
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_KEY_DOWN, NSM_SDL(T), s_rt, MOFF), T);
    CHECK_I(st.b_last, BIAS);
    /* taken: the same SDL event again finds nothing */
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_KEY_DOWN, NSM_SDL(T), s_rt, MOFF), 0);
    /* an event SDL did not deliver (a click on the title bar) is passed over:
     * its offset would be larger than SDL's */
    nsm_put(ring, YSCR__NSM_BTN_DOWN, T + 10000000);
    nsm_put(ring, YSCR__NSM_BTN_DOWN, T + 50000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_BTN_DOWN, NSM_SDL(T + 50000000),
                           T + 50000000 + BIAS, MOFF), T + 50000000);
    CHECK_I(st.passed, 1);
    /* the classes stay apart: a key up does not take a button's entry */
    nsm_put(ring, YSCR__NSM_BTN_UP, T + 60000000);
    nsm_put(ring, YSCR__NSM_KEY_UP, T + 61000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_KEY_UP, NSM_SDL(T + 61000000),
                           T + 61000000 + BIAS, MOFF), T + 61000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_BTN_UP, NSM_SDL(T + 60000000),
                           T + 60000000 + BIAS, MOFF), T + 60000000);
    /* SDL lowered its offset (a stamp would have come after the read): taken */
    nsm_put(ring, YSCR__NSM_KEY_DOWN, T + 100000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_KEY_DOWN, NSM_SDL(T + 100000000) - 400000,
                           T + 100000000 + BIAS - 400000, MOFF), T + 100000000);
    CHECK_I(st.b_last, BIAS - 400000);
    /* an SDL event with no NSEvent (SDL's key-up at a focus loss, at the
     * read): its offset is larger, so SDL's stamp stays */
    nsm_put(ring, YSCR__NSM_KEY_UP, T + 120000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_KEY_UP, NSM_SDL(T + 130000000),
                           T + 130000000 + BIAS, MOFF), 0);
    /* an NSEvent after SDL's stamp is not its pair */
    nsm_put(ring, YSCR__NSM_KEY_DOWN, T + 200000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_KEY_DOWN, NSM_SDL(T + 190000000),
                           T + 190000000 + BIAS, MOFF), 0);
    /* a modifier, stamped by SDL at the read: no offset test, its key only */
    nsm_put(ring, YSCR__NSM_MOD + 1, T + 300000000);
    nsm_put(ring, YSCR__NSM_MOD + 5, T + 301000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_MOD + 5, NSM_SDL(T + 309000000),
                           T + 309000000 + BIAS, MOFF), T + 301000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_MOD + 1, NSM_SDL(T + 309000000),
                           T + 309000000 + BIAS, MOFF), T + 300000000);
    /* more than 1 s old: not the pair */
    nsm_put(ring, YSCR__NSM_MOD + 2, T + 400000000);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_MOD + 2, NSM_SDL(T + 1500000000),
                           T + 1500000000 + BIAS, MOFF), 0);
    /* the ring wrapped past the class's next entry: the search starts at
     * the oldest entry kept (SDL's offset is the lowered one now); the
     * mach offset adds */
    for (k = 0; k < YSCR__NSM_N + 10; k++) nsm_put(ring, YSCR__NSM_BTN_UP, T + 2000000000LL + k * 1000000LL);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, YSCR__NSM_BTN_UP,
                           NSM_SDL(T + 2000000000LL + 10000000LL) - 400000,
                           T + 2000000000LL + 10000000LL + BIAS - 400000 + 7, 7), T + 2000000000LL + 10000000LL + 7);
    CHECK_I(yscr__nsm_pick(ring, (uint32_t)g_nsm_seq, &st, -1, 0, 0, 0), 0);
    CHECK_I(st.found, 8);
#undef NSM_SDL
}

/* The Metal presenter's rules (BACKENDS, METAL), without a Mac. */
static void test_metal_rules(void) {
    yscr_vblank v;
    int i, k, b;
    const int64_t T = 5000000000LL;
    /* (a) the target: half a period before the planned vblank (measured) */
    CHECK_I(yscr__mtl_target(T, 16000000), T - 8000000);
    CHECK_I(yscr__mtl_target(T, P_NS), T - P_NS / 2);
    /* (b) two frames in flight; the margin covers Core Animation's deadline */
    CHECK_I(YSCR__MTL_IN_FLIGHT, 2);
    CHECK(YSCR__MTL_MARGIN_NS >= 1170000 + 350000);   /* clean session: the deadline, the call's p99 */
    /* the display link's nominal period, as measured on the M27Q's "60 Hz" */
    CHECK_I(yscr__mtl_period(400330, 24000000), 16680417);
    CHECK_I(yscr__mtl_period(1, 60), 16666667);
    CHECK_I(yscr__mtl_period(0, 24000000), 0);
    CHECK_I(yscr__mtl_period(400330, 0), 0);
    {   /* the period from CADisplayLink's timestamps: their step, not the
         * duration's nominal timing (the M27Q: 16680375 against 16680417 ns) */
        int64_t ts[6];
        int j;
        for (j = 0; j < 6; j++) ts[j] = T + j * 16680375LL + (j & 1);
        CHECK_I(yscr__mtl_link_period(ts, 6, 16680417), 16680375);
        ts[3] = ts[4] - 2 * 16680375LL;   /* a missed callback: a gap of two periods */
        for (j = 4; j < 6; j++) ts[j - 1] = ts[j];
        CHECK_I(yscr__mtl_link_period(ts, 5, 16680417), 16680375);
        CHECK_I(yscr__mtl_link_period(ts, 1, 16680417), 0);   /* one callback: no period */
        CHECK_I(yscr__mtl_link_period(ts, 6, 0), 0);
        for (j = 0; j < 6; j++) ts[j] = T + j * 17100000LL;     /* 2.5% off the duration */
        CHECK_I(yscr__mtl_link_period(ts, 6, 16680417), 0);
        /* a process's first windowed open: the first timestamp 15.8 ms before
         * the second, then the grid (measured, 5 of 5 processes) */
        for (j = 0; j < 6; j++) ts[j] = T + j * 16680375LL;
        ts[0] = ts[1] - 15835500LL;
        CHECK_I(yscr__mtl_link_period(ts, 6, 16680417), 16680375);
        ts[0] = ts[1] - 25207458LL;
        CHECK_I(yscr__mtl_link_period(ts, 6, 16680417), 16680375);
        CHECK_I(yscr__mtl_link_period(ts, 2, 16680417), 0);   /* two callbacks: one, after the first */
    }
    /* a shown drawable: its time, counted from t0; composed, tier 2 (c) */
    yscr__mtl_vblank(7, T + 3 * P_NS + 1000, 0, YSCR__MTL_KIND_WINDOW, T, P_NS, &v);
    CHECK_I((int64_t)v.present_id, 7);
    CHECK_I(v.t_ns, T + 3 * P_NS + 1000);
    CHECK_I(v.count, 3);
    CHECK_I(v.path, YSCR_PATH_COMPOSED);
    CHECK_I(v.tier, YSCR_TIER_2);
    CHECK_I(v.flags, 0);
    for (k = 0; k < 3; k++) CHECK_I(yscr__mtl_tier(k), YSCR_TIER_2);
    CHECK(!strcmp(yscr__mtl_kind_name(YSCR__MTL_KIND_SPACE), "space"));
    CHECK(!strcmp(yscr__mtl_kind_name(YSCR__MTL_KIND_FULLSCREEN), "fullscreen"));
    CHECK(!strcmp(yscr__mtl_kind_name(YSCR__MTL_KIND_WINDOW), "window"));
    /* variable refresh: NSScreen's two refresh intervals apart (VARIABLE REFRESH) */
    CHECK(!yscr__mtl_variable(16680416, 16680416));   /* the M27Q at "60 Hz", measured */
    CHECK(!yscr__mtl_variable(8333333, 8333340));     /* rounding is not a variable mode */
    CHECK(!yscr__mtl_variable(0, 0));                 /* before macOS 12: no answer */
    CHECK(!yscr__mtl_variable(0, 16666667));
    CHECK(yscr__mtl_variable(8333333, 33333333));     /* ProMotion's variable mode */
    CHECK(yscr__mtl_variable(6944444, 20833333));     /* Adaptive-Sync, 48 to 144 Hz */
    CHECK(yscr__mtl_variable(16666667, 16700000));    /* 0.2% apart */
    {
        char m[512];
        yscr__mtl_vrr_message(m, sizeof m, 8333333, 33333333);
        CHECK(strstr(m, "8.333 to 33.333 ms") != NULL);
        CHECK(strstr(m, "System Settings > Displays > Refresh Rate") != NULL);
        CHECK(strstr(m, "refused as desc.vrr is") != NULL);
        /* it fits the screen's error buffer whole, at the widest numbers */
        CHECK(yscr__mtl_vrr_message(m, sizeof m, 41666667, 1000000000) < (int)sizeof(((yscr_screen*)0)->error));
    }
    /* not shown: no time; OCCLUDED only when the window was hidden; the core
     * makes such a flip estimated, tier 3 */
    yscr__mtl_vblank(8, 0, 1, YSCR__MTL_KIND_SPACE, T, P_NS, &v);
    CHECK_I(v.t_ns, 0);
    CHECK_I(v.flags, YSCR_FLIP_OCCLUDED);
    yscr__mtl_vblank(9, 0, 0, YSCR__MTL_KIND_WINDOW, T, P_NS, &v);
    CHECK_I(v.t_ns, 0);
    CHECK_I(v.flags, 0);
    /* pixels: BGRA8 with red in byte 2; BGR10A2 with 8 bits spread to 10 */
    CHECK_I(yscr__mtl_pixel(0x0000FFu, 0), 0xFFFF0000u);
    CHECK_I(yscr__mtl_pixel(0xFF0000u, 0), 0xFF0000FFu);
    CHECK_I(yscr__mtl_pixel(0x0000FFu, 1), 0xC0000000u | (1023u << 20));
    CHECK_I(yscr__mtl_pixel(0x000080u, 1), 0xC0000000u | (514u << 20));
    for (b = 0; b < 2; b++)
        for (i = 0; i < 256; i++) {
            uint32_t c = (uint32_t)i | ((uint32_t)(255 - i) << 8) | ((uint32_t)((i * 37 + 11) & 255) << 16);
            CHECK_I(yscr__mtl_code_of(yscr__mtl_pixel(c, b), b), c);
        }
    {   /* desc.color_depth: 0, 8 or 10, and 10 only where the backend draws it */
        static yscr_screen s;
        yscr_desc d;
        memset(&s, 0, sizeof s);
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_SIM;
        d.sim_period_ns = P_NS;
        d.color_depth = 7;
        CHECK(!yscr_open(&s, &d));
        CHECK(strstr(yscr_error(&s), "color_depth") != NULL);
        d.color_depth = 10;
        CHECK(!yscr_open(&s, &d));
        CHECK(strstr(yscr_error(&s), "METAL") != NULL);
        d.color_depth = 8;
        CHECK(yscr_open(&s, &d));
        yscr_close(&s);
    }
}

/* A display that shows a drawable as Core Animation did in the probe's
 * timing session (docs/screen_macos_probe.md): at the first vblank at or
 * after its target less 0.4 ms (here 0.1 ms; not the nearest vblank: a
 * target 0.95 period before a vblank showed on it), but never before the first vblank that comes at least a
 * period plus 1.1 ms (here 0.275 period) after the commit; the presented
 * handler comes 0.5 ms (here 0.125 period) after the vblank. acquire()
 * waits as the header's does: for the handler of the frame
 * YSCR__MTL_IN_FLIGHT before. The target and completion rules are the
 * header's own. */
#define MS_DEADLINE (P_NS + P_NS * 275 / 1000)
#define MS_HANDLER  (P_NS / 8)
typedef struct mtl_script {
    int      hide_from, hide_to, n, nq;
    int64_t  t0, last_count;
    uint64_t id[8];
    int64_t  shown[8], target[8];
    int      hidden[8];
} mtl_script;

static int ms_open(void* ctx, const yscr_presenter_open* in, yscr_caps* caps, char* err, size_t cap) {
    mtl_script* c = (mtl_script*)ctx;
    (void)in; (void)err; (void)cap;
    c->t0 = now_ns();
    c->last_count = -1;
    caps->kind = YSCR_FIXED_GRID;
    caps->period_ns = P_NS;
    caps->native_target = true;
    caps->hw_onset = true;
    caps->max_in_flight = YSCR__MTL_IN_FLIGHT;
    caps->margin_ns = MS_DEADLINE - P_NS + P_NS / 8;   /* the deadline's excess and the call */
    caps->mode.refresh_num = 250;
    caps->mode.refresh_den = 1;
    caps->mode.period_ns = P_NS;
    return YSCR_OK;
}
static void ms_close(void* ctx) { (void)ctx; }
static int ms_acquire(void* ctx, int64_t deadline_ns, yscr_vblank* newest) {
    mtl_script* c = (mtl_script*)ctx;
    (void)deadline_ns;
    newest->t_ns = 0;
    if (c->nq >= YSCR__MTL_IN_FLIGHT) {
        int64_t t = c->shown[c->nq - YSCR__MTL_IN_FLIGHT] + MS_HANDLER;
        if (t > now_ns()) vsleep_until(t);
    }
    return YSCR_OK;
}
static int ms_present(void* ctx, const yscr_present_req* req) {
    mtl_script* c = (mtl_script*)ctx;
    int64_t made = now_ns(), tg = req->target_ns > 0 ? yscr__mtl_target(req->target_ns, P_NS) : made;
    int64_t want = (int64_t)ceil((double)(tg - 100000 - c->t0) / (double)P_NS);
    int64_t first = (int64_t)ceil((double)(made + MS_DEADLINE - c->t0) / (double)P_NS);
    if (c->nq >= 8) return YSCR_ERR_LOST;
    if (want < first) want = first;
    if (want <= c->last_count) want = c->last_count + 1;
    c->last_count = want;
    c->id[c->nq] = req->present_id;
    c->target[c->nq] = tg;
    c->shown[c->nq] = c->t0 + want * P_NS;
    c->hidden[c->nq] = c->n >= c->hide_from && c->n < c->hide_to;
    c->nq++;
    c->n++;
    return YSCR_OK;
}
static int ms_completions(void* ctx, yscr_vblank* out, int cap) {
    mtl_script* c = (mtl_script*)ctx;
    int n = 0;
    while (n < cap && c->nq > 0 && c->shown[0] + MS_HANDLER <= now_ns()) {
        yscr__mtl_vblank(c->id[0], c->hidden[0] ? 0 : c->shown[0], c->hidden[0], YSCR__MTL_KIND_WINDOW, c->t0, P_NS, &out[n++]);
        c->nq--;
        memmove(c->id, c->id + 1, sizeof c->id[0] * (size_t)c->nq);
        memmove(c->shown, c->shown + 1, sizeof c->shown[0] * (size_t)c->nq);
        memmove(c->target, c->target + 1, sizeof c->target[0] * (size_t)c->nq);
        memmove(c->hidden, c->hidden + 1, sizeof c->hidden[0] * (size_t)c->nq);
    }
    return n;
}
static const yscr_presenter g_mtl_scripted = {
    YSCR_PRESENTER_VERSION, "metal-scripted", false, false, true,
    ms_open, ms_close, ms_acquire, ms_present, ms_completions, NULL, NULL, NULL, NULL
};

/* 60 frames on the scripted Metal display: every target a third of a period
 * off the grid, every 10th frame committed 0.8 period after a vblank (late
 * in the period, inside the commit's deadline), 3 frames hidden. Every frame
 * is shown on its planned vblank, one a vblank (full rate with two in
 * flight), tier 2; the hidden ones are estimated and OCCLUDED. */
static void test_metal_records(void) {
    static mtl_script c;
    static yscr_screen s;
    static yscr_frame f;
    yscr_desc d;
    int i, j, n, shown = 0, hidden = 0, steps1 = 0;
    int64_t prev = 0;
    memset(&c, 0, sizeof c);
    c.hide_from = 1000000;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_mtl_scripted;
    d.presenter_ctx = &c;
    d.ring = &g_ring;
    ring_reset();
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) return;
    c.hide_from = c.n + 20;
    c.hide_to = c.n + 23;
    for (i = 0; i < 60; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (i % 10 == 5) {   /* work that ends late in a period */
            int64_t t = now_ns() - c.t0;
            vsleep_until(c.t0 + (t / P_NS) * P_NS + P_NS * 8 / 10 + (t % P_NS > P_NS * 8 / 10 ? P_NS : 0));
        }
        CHECK_I(yscr_flip_at(&s, f.onset + ((i & 1) ? P_NS / 3 : -P_NS / 3), NULL), YSCR_OK);
    }
    yscr_wait_flip(&s, NULL);
    yscr_close(&s);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t flags, tier;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        tier = YSCR_EV_TIER_OF(e->u.u16[5]);
        if (flags & YSCR_FLIP_ESTIMATED) {
            CHECK(flags & YSCR_FLIP_OCCLUDED);   /* onset: the planned vblank */
            CHECK_I(tier, YSCR_TIER_3);
            hidden++;
        } else {
            /* shown on the vblank planned: neither early nor dropped */
            CHECK_I(tier, YSCR_TIER_2);
            CHECK(!(flags & YSCR_FLIP_EARLY));
            CHECK_I(e->u.u16[4], 0);
            if (prev && (int64_t)e->t_ns - prev == P_NS) steps1++;
            shown++;
        }
        prev = (int64_t)e->t_ns;
    }
    CHECK_I(hidden, 3);
    CHECK(shown >= 55);
    CHECK(steps1 >= 40);   /* full rate but for the frames with work and after the hidden ones */
}

/* Two screens as a group. */
static void test_group(void) {
    static script c[2];
    static yscr_screen s[2];
    yscr_screen* sp[2];
    yscr_frame f[2];
    int i, j, n, per[2] = { 0, 0 };
    memset(c, 0, sizeof c);
    c[0].depth = 1; c[0].path = YSCR_PATH_OVERLAY;
    c[1].depth = 1; c[1].path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s[0], &c[0], 0, 3));
    CHECK(open_scripted(&s[1], &c[1], 0, 4));
    sp[0] = &s[0]; sp[1] = &s[1];
    for (i = 0; i < 30; i++) {
        CHECK_I(yscr_begin_group(sp, 2, f), YSCR_OK);
        CHECK_I(yscr_flip_group_at(sp, 2, f[0].onset), YSCR_OK);
    }
    yscr_close(&s[0]);
    yscr_close(&s[1]);
    n = ring_drain();
    for (j = 0; j < n; j++)
        if (g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_FLIP) {
            if (g_ev[j].aux == 3) per[0]++;
            else if (g_ev[j].aux == 4) per[1]++;
        }
    CHECK_I(per[0], 30);
    CHECK_I(per[1], 30);
    CHECK_I(yscr_begin_group(NULL, 2, f), YSCR_ERR_ARG);
    CHECK_I(yscr_begin_group(sp, 2, f), YSCR_ERR_CLOSED);
    CHECK(strstr(yscr_error(sp[0]), "begin_group: screen 0 of the group: screen not open") != NULL);
}

static void test_errors(void) {
    static script c;
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    yscr_presenter bad = g_scripted;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    CHECK(!yscr_open(&s, NULL));
    CHECK(!yscr_open(NULL, &d));
    CHECK(!yscr_open(&s, &d));                       /* AUTO: no display backend without SDL */
    CHECK(strlen(yscr_error(&s)) > 0);
    d.backend = YSCR_BACKEND_SIM;
    d.vrr = true;
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "sweep") != NULL);
    d.vrr = false;
    d.lead = 1.5;
    CHECK(!yscr_open(&s, &d));
    d.lead = 0;
    d.patch.corner = 4;
    CHECK(!yscr_open(&s, &d));
    d.patch.corner = 0;
    d.backend = YSCR_BACKEND_GLX_OML;
    CHECK(!yscr_open(&s, &d));
    d.backend = YSCR_BACKEND_CUSTOM;
    CHECK(!yscr_open(&s, &d));                       /* no presenter */
    bad.version = 99;
    d.presenter = &bad;
    CHECK(!yscr_open(&s, &d));
    CHECK_I(yscr_begin(&s, &f), YSCR_ERR_CLOSED);
    CHECK(strcmp(yscr_error(&s), "ysp_screen: begin: screen not open") == 0);   /* v0.6 */
    CHECK_I(yscr_flip(&s), YSCR_ERR_CLOSED);
    CHECK(strcmp(yscr_error(&s), "ysp_screen: flip: screen not open") == 0);
    CHECK_I(yscr_begin(NULL, &f), YSCR_ERR_ARG);
    memset(&c, 0, sizeof c);
    c.depth = 1;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    CHECK(!yscr_open(&s, &d));                       /* already open */
    CHECK(yscr_is_open(&s));
    CHECK_I(yscr_flip(&s), YSCR_ERR_ORDER);        /* flip before begin */
    CHECK(strstr(yscr_error(&s), "flip: begin and flip out of turn") != NULL);
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK(strstr(yscr_error(&s), "flip: begin and flip out of turn") != NULL);   /* a success keeps it */
    CHECK_I(yscr_begin(&s, &f), YSCR_ERR_ORDER);   /* begin twice */
    CHECK(strstr(yscr_error(&s), "begin: begin and flip out of turn") != NULL);
    CHECK_I(yscr_wait_flip(&s, NULL), YSCR_ERR_ORDER);
    CHECK(strstr(yscr_error(&s), "wait_flip:") != NULL);
    CHECK_I(yscr_code(&s, 5, 1), YSCR_ERR_ARG);
    CHECK(strstr(yscr_error(&s), "code: bad argument") != NULL);
    CHECK_I(yscr_trigger_at(&s, 9, 1, 0), YSCR_ERR_ARG);
    CHECK(strstr(yscr_error(&s), "trigger_at: bad argument") != NULL);
    CHECK_I(yscr_flip(&s), YSCR_OK);
    CHECK(strstr(yscr_error(&s), "trigger_at: bad argument") != NULL);
    CHECK(yscr_gl_proc(&s, "glClear") == NULL);
    CHECK(yscr_window(&s) == NULL);
    CHECK_I(yscr_restamp(&s, 123), 0);
    CHECK_I(yscr_displays(NULL, 0), YSCR_ERR_NOT_IMPLEMENTED);
    yscr_close(&s);
    yscr_close(&s);                                  /* twice is fine */
    CHECK(!yscr_is_open(&s));
    CHECK(strcmp(yscr_strerror(YSCR_ERR_REFUSED), "refused") == 0);
    CHECK(strcmp(yscr_version(), YSCR_VERSION_STRING) == 0);
}

static yscr_mode mk(int w, int h, int num, int den) {
    yscr_mode m;
    memset(&m, 0, sizeof m);
    m.w = w; m.h = h; m.refresh_num = num; m.refresh_den = den;
    m.period_ns = (int64_t)den * 1000000000 / num;
    return m;
}

#if YSCR_VERSION_MINOR >= 23
/* NAMING A DISPLAY (v0.23.0): every field given, one display. */
static yscr_display_info mkd(uint32_t id, const char* name, int32_t x, int32_t y, int32_t w, int32_t h) {
    yscr_display_info d;
    memset(&d, 0, sizeof d);
    d.id = id;
    snprintf(d.name, sizeof d.name, "%s", name);
    d.x = x; d.y = y; d.w = w; d.h = h;
    d.primary = id == 1;
    return d;
}

static void test_find_display(void) {
    yscr_display_info list[4], out;
    const int32_t left[4] = { 0, 0, 1920, 1080 }, right[4] = { 1920, 0, 1920, 1080 };
    const int32_t nowhere[4] = { 0, 0, 1280, 720 }, w1[4] = { 0, 0, 1921, 1080 };
    char err[512];
    /* two of one model side by side, and an operator display */
    list[0] = mkd(1, "MD-2402 24\"", 0, 0, 1920, 1080);
    list[1] = mkd(2, "MD-2402 24\"", 1920, 0, 1920, 1080);
    list[2] = mkd(3, "DELL U2412M", -1920, 0, 1920, 1200);
    CHECK_I(yscr_find_display_in(list, 3, "DELL U2412M", NULL, &out, err, sizeof err), YSCR_OK);
    CHECK_I(out.id, 3);
    CHECK_I(err[0], 0);
    CHECK_I(yscr_find_display_in(list, 3, NULL, right, &out, err, sizeof err), YSCR_OK);
    CHECK_I(out.id, 2);
    CHECK_I(yscr_find_display_in(list, 3, "", right, &out, err, sizeof err), YSCR_OK);
    CHECK_I(out.id, 2);
    CHECK_I(yscr_find_display_in(list, 3, "MD-2402 24\"", left, &out, err, sizeof err), YSCR_OK);
    CHECK_I(out.id, 1);
    /* the name alone is two displays: refused, with the list */
    CHECK_I(yscr_find_display_in(list, 3, "MD-2402 24\"", NULL, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK_I(out.id, 0);
    CHECK(strstr(err, "more than one display") != NULL);
    CHECK(strstr(err, "'DELL U2412M' at -1920,0 1920x1200;") != NULL);
    CHECK(strstr(err, "'MD-2402 24\"' at 0,0 1920x1080 (primary);") != NULL);
    /* a near match is no match: the name at other bounds, bounds a pixel off */
    CHECK_I(yscr_find_display_in(list, 3, "DELL U2412M", left, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK(strstr(err, "no display is named 'DELL U2412M' at 0,0 1920x1080") != NULL);
    CHECK_I(yscr_find_display_in(list, 3, NULL, w1, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK_I(yscr_find_display_in(list, 3, NULL, nowhere, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK(strstr(err, "no display is at 0,0 1280x720") != NULL);
    CHECK_I(yscr_find_display_in(list, 3, "MD-2402", NULL, &out, err, sizeof err), YSCR_ERR_ARG);   /* exact names */
    CHECK_I(yscr_find_display_in(list, 3, "md-2402 24\"", NULL, &out, err, sizeof err), YSCR_ERR_ARG);
    /* each bound counts */
    {
        int k;
        for (k = 0; k < 4; k++) {
            int32_t b[4] = { 1920, 0, 1920, 1080 };
            b[k] += 1;
            CHECK_I(yscr_find_display_in(list, 3, NULL, b, &out, err, sizeof err), YSCR_ERR_ARG);
        }
    }
    /* neither field, no list, a NULL err */
    CHECK_I(yscr_find_display_in(list, 3, NULL, NULL, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK(strstr(err, "its name, its bounds or both") != NULL);
    CHECK_I(yscr_find_display_in(list, 3, "", NULL, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK_I(yscr_find_display_in(NULL, 0, "DELL U2412M", NULL, &out, err, sizeof err), YSCR_ERR_ARG);
    CHECK(strstr(err, "the displays: none") != NULL);
    CHECK_I(yscr_find_display_in(list, 3, "DELL U2412M", NULL, NULL, NULL, 0), YSCR_OK);
    CHECK_I(yscr_find_display_in(list, 3, "nope", NULL, NULL, NULL, 0), YSCR_ERR_ARG);
    /* a short err buffer is cut, never overrun */
    {
        char small[24];
        memset(small, 'x', sizeof small);
        CHECK_I(yscr_find_display_in(list, 3, "nope", NULL, &out, small, 16), YSCR_ERR_ARG);
        CHECK_I(small[15], 0);
        CHECK_I(small[16], 'x');
    }
    /* a closed screen has no display */
    {
        static yscr_screen closed;
        out.id = 9;
        yscr_get_display(&closed, &out);
        CHECK_I(out.id, 0);
        yscr_get_display(NULL, &out);
        yscr_get_display(&closed, NULL);
    }
}
#endif

#if defined(YSCR__KNOWN_MAX)
/* DISPLAY IDS (v0.24.0): one id per display, whatever SDL numbered it at
 * this start of its video; an id given once names its display for as
 * long as a display has its name and bounds. */
static yscr__dkey dk(uint32_t id, const char* name, int32_t x, int32_t y, int32_t w, int32_t h) {
    yscr__dkey k;
    memset(&k, 0, sizeof k);
    k.id = id;
    snprintf(k.name, sizeof k.name, "%s", name);
    k.x = x; k.y = y; k.w = w; k.h = h;
    return k;
}

static uint32_t res(uint32_t id, const yscr__dkey* cur, int n, int want_why) {
    int why = -1;
    uint32_t r = yscr__known_resolve(id, cur, n, &why);
    CHECK_I(why, want_why);
    return r;
}

static void test_display_ids(void) {
    yscr__dkey cur[40];
    uint32_t out[40], raw = 1, first_a = 0, first_b = 0, x0 = 0;
    int i, k;
    char err[256];
    memset(yscr__known, 0, sizeof yscr__known);
    /* two displays; each start of SDL's video numbers them anew (and
     * takes an id for something else between, as the dummy driver does) */
    for (i = 0; i < 200; i++) {
        cur[0] = dk(raw, "MD-2402 24\"", 0, 0, 1920, 1080);
        cur[1] = dk(raw + 1, "DELL U2412M", -1920, 0, 1920, 1200);
        raw += 3;
        yscr__known_ids(cur, 2, out);
        if (i == 0) { first_a = out[0]; first_b = out[1]; CHECK_I(first_a, 1); CHECK_I(first_b, 2); }
        CHECK_I(out[0], first_a);
        CHECK_I(out[1], first_b);
    }
    /* the first list's ids, 199 lists later: SDL's ids now */
    CHECK_I(res(first_a, cur, 2, 0), cur[0].id);
    CHECK_I(res(first_b, cur, 2, 0), cur[1].id);
    CHECK_I(res(cur[1].id, cur, 2, 0), cur[1].id);   /* a current id as it is */
    /* SDL lists them in the other order: by name and bounds, not place */
    { yscr__dkey t = cur[0]; cur[0] = cur[1]; cur[1] = t; }
    yscr__known_ids(cur, 2, out);
    CHECK_I(out[0], first_b);
    CHECK_I(out[1], first_a);
    CHECK_I(res(first_a, cur, 2, 0), cur[1].id);
    /* exact or refuse (review of 8701e9aa): a display renamed (the only
     * one at those bounds) or moved (the only one with that name) between
     * starts is refused, with what to do; v0.10.4 to 0.24.0's review
     * builds took them by bounds or by name */
    cur[0] = dk(1000, "DELL U2412M (renamed)", -1920, 0, 1920, 1200);
    cur[1] = dk(1001, "MD-2402 24\"", 0, 0, 2560, 1440);
    CHECK_I(res(first_b, cur, 2, YSCR__DID_GONE), first_b);
    yscr__known_why(first_b, YSCR__DID_GONE, cur, 2, err, sizeof err);
    CHECK(strstr(err, "display 2 was 'DELL U2412M' at -1920,0 1920x1200; no display has that name now: "
                      "find one by name (yscr_find_display)") != NULL);
    CHECK(strstr(err, "Now: 'DELL U2412M (renamed)' at -1920,0 1920x1200; 'MD-2402") != NULL);
    CHECK_I(res(first_a, cur, 2, YSCR__DID_GONE), first_a);
    yscr__known_why(first_a, YSCR__DID_GONE, cur, 2, err, sizeof err);
    CHECK(strstr(err, "display 1 was 'MD-2402 24\"' at 0,0 1920x1080; displays of that name now: 1, none with "
                      "those bounds and order: find it by name (yscr_find_display)") != NULL);
    CHECK(strstr(err, "gone") == NULL);                 /* its name is on screen */
    /* the same answer at each try: a refusal lists nothing (as open()
     * returns before its list), and a list does not make it resolve */
    CHECK_I(res(first_a, cur, 2, YSCR__DID_GONE), first_a);
    yscr__known_ids(cur, 2, out);
    CHECK_I(res(first_a, cur, 2, YSCR__DID_GONE), first_a);
    cur[0] = dk(1003, "MD-2402 24\"", 0, 0, 1280, 1024);
    cur[1] = dk(1004, "MD-2402 24\"", 0, 0, 2560, 1440);
    CHECK_I(res(first_a, cur, 2, YSCR__DID_GONE), first_a);
    yscr__known_why(first_a, YSCR__DID_GONE, cur, 2, err, sizeof err);
    CHECK(strstr(err, "displays of that name now: 2,") != NULL);
    /* an id never given (or one given before 32 other displays) */
    CHECK_I(res(77777, cur, 2, YSCR__DID_UNKNOWN), 77777);
    yscr__known_why(77777, YSCR__DID_UNKNOWN, cur, 2, err, sizeof err);
    CHECK(strstr(err, "display 77777 is no display now") != NULL);
    CHECK(strstr(err, "list the displays again") != NULL);

    /* twins: one model at one set of bounds on two X screens. The place
     * among the twins in SDL's list tells them apart. */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(10, "VG248", 0, 0, 1920, 1080);
    cur[1] = dk(11, "DELL U2412M", 1920, 0, 1920, 1200);
    cur[2] = dk(12, "VG248", 0, 0, 1920, 1080);
    yscr__known_ids(cur, 3, out);
    CHECK_I(out[0], 10); CHECK_I(out[1], 11); CHECK_I(out[2], 12);
    cur[0].id = 20; cur[1].id = 21; cur[2].id = 22;
    yscr__known_ids(cur, 3, out);
    CHECK_I(out[0], 10); CHECK_I(out[1], 11); CHECK_I(out[2], 12);
    CHECK_I(res(10, cur, 3, 0), 20);
    CHECK_I(res(12, cur, 3, 0), 22);
    /* the place among the twins, not the place in the table: the second
     * twin's entry earlier in the table (a slot freed and taken again) */
    {
        int a = -1, b = -1;
        yscr__known_display t;
        for (k = 0; k < YSCR__KNOWN_MAX; k++) {
            if (yscr__known[k].k.id == 10) a = k;
            if (yscr__known[k].k.id == 12) b = k;
        }
        CHECK(a >= 0 && b >= 0);
        if (a >= 0 && b >= 0) { t = yscr__known[a]; yscr__known[a] = yscr__known[b]; yscr__known[b] = t; }
        cur[0].id = 25; cur[1].id = 26; cur[2].id = 27;   /* a new start */
        yscr__known_ids(cur, 3, out);
        CHECK_I(out[0], 10); CHECK_I(out[1], 11); CHECK_I(out[2], 12);
    }
    /* one twin left: the first's id takes it; the second's is refused,
     * since which twin is left is unknown */
    cur[1].id = 31; cur[0].id = 30;
    CHECK_I(res(10, cur, 2, 0), 30);
    CHECK_I(res(12, cur, 2, YSCR__DID_GONE), 12);

    /* new bounds with the video up (the desktop's size changed): SDL's id
     * holds, so the display keeps its id, and its entry moves to the new
     * bounds, so the next start finds it there. The table gains no entry
     * per size. */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(40, "MD-2402 24\"", 0, 0, 1920, 1080);
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 40);
    cur[0].id = 41;                                     /* a new start */
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 40);
    cur[0].w = 1280; cur[0].h = 1024;                   /* the new size */
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 40);
    CHECK_I(res(40, cur, 1, 0), 41);
    cur[0].w = 1600; cur[0].h = 1200;                   /* again, same start */
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 40);
    for (k = 0, i = 0; i < YSCR__KNOWN_MAX; i++) k += yscr__known[i].k.id != 0;
    CHECK_I(k, 1);                                      /* not one per bounds */
    cur[0].id = 42;                                     /* a new start there */
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 40);
    /* back to the first size between starts: new bounds since the last
     * list, so a new id; then back again: the last entry seen there */
    cur[0].id = 43; cur[0].w = 1920; cur[0].h = 1080;
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 43);
    cur[0].id = 44; cur[0].w = 1600; cur[0].h = 1200;
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 40);
    cur[0].id = 45; cur[0].w = 1920; cur[0].h = 1080;
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 43);
    CHECK_I(res(40, cur, 1, YSCR__DID_GONE), 40);       /* not 43's display */
    /* 43 moved to 40's bounds with the video up: two entries at one key.
     * At each later start the id a list gives (the one seen last)
     * resolves, before a list and after, and the other is refused with
     * that id in the message (review of c28e392c: c28e392c refused both
     * for good) */
    cur[0].w = 1600; cur[0].h = 1200;
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 43);
    for (k = 0; k < 3; k++) {
        cur[0].id = 46 + (uint32_t)k;                   /* a new start */
        CHECK_I(res(43, cur, 1, 0), cur[0].id);
        CHECK_I(res(40, cur, 1, YSCR__DID_GONE), 40);
        yscr__known_why(40, YSCR__DID_GONE, cur, 1, err, sizeof err);
        CHECK(strstr(err, "has id 43 now") != NULL);
        yscr__known_ids(cur, 1, out);
        CHECK_I(out[0], 43);
        CHECK_I(res(43, cur, 1, 0), cur[0].id);
    }
    /* the review's counterexample A: a unique name, SDL's video held
     * between lists by a host (the player, the designer) */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(5, "DELL U2415", 0, 0, 1920, 1200);
    yscr__known_ids(cur, 1, out);                       /* start 1: 5 */
    CHECK_I(out[0], 5);
    cur[0] = dk(20, "DELL U2415", 1920, 0, 1920, 1200);
    yscr__known_ids(cur, 1, out);                       /* start 2, moved: 20 */
    CHECK_I(out[0], 20);
    cur[0].x = 0;                                       /* back, same start */
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 20);
    for (k = 0; k < 3; k++) {                           /* starts 3, 4, 5 */
        cur[0].id = 30 + (uint32_t)k;
        CHECK_I(res(20, cur, 1, 0), cur[0].id);
        CHECK_I(res(5, cur, 1, YSCR__DID_GONE), 5);
        yscr__known_ids(cur, 1, out);
        CHECK_I(out[0], 20);
    }
    /* counterexample B: unnamed displays of one size. While a screen is
     * open on D0, D1 (2) moves and D2 is plugged in at D1's old bounds:
     * D2 gets 3, its own entry at the key D1's entry kept (frozen). The
     * next start gives D2 the first of the two (2: as late, earlier in
     * the table) and D1 a new id; then 2 resolves to D2 at every start
     * and 3 is refused with 2 in the message, as the lists say */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(1, "", 0, 0, 1920, 1080);
    cur[1] = dk(2, "", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 2, out);
    CHECK_I(yscr__known_hold(1), 1);
    cur[1].x = 0; cur[1].y = 1080;                      /* D1 moved */
    cur[2] = dk(3, "", 1920, 0, 1920, 1080);            /* D2 plugged in */
    yscr__known_ids(cur, 3, out);
    CHECK_I(out[0], 1); CHECK_I(out[1], 2); CHECK_I(out[2], 3);
    yscr__known_release(1);
    for (k = 0; k < 3; k++) {
        cur[0].id = 10 + 3 * (uint32_t)k; cur[1].id = 11 + 3 * (uint32_t)k; cur[2].id = 12 + 3 * (uint32_t)k;
        CHECK_I(res(2, cur, 3, 0), cur[2].id);
        CHECK_I(res(3, cur, 3, YSCR__DID_GONE), 3);
        yscr__known_why(3, YSCR__DID_GONE, cur, 3, err, sizeof err);
        CHECK(strstr(err, "has id 2 now") != NULL);
        yscr__known_ids(cur, 3, out);
        CHECK_I(out[0], 1); CHECK_I(out[2], 2);
        if (k == 0) CHECK_I(out[1], 11);
        CHECK_I(res(2, cur, 3, 0), cur[2].id);
    }

    /* open() with a mode: the list, then open(id) starts SDL's video
     * again (SDL's id 53), resolves the id, lists the displays (as open()
     * does before the switch), switches the mode, and asks the window's
     * display's id (yscr_get_display()): the first id. With a display of
     * the same name elsewhere, the same. The same for open(0) and
     * open(SDL's current id), which resolve to SDL's id at once. */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(50, "MD-2402 24\"", 0, 0, 1920, 1080);
    cur[1] = dk(51, "MD-2402 24\"", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 2, out);
    CHECK_I(out[0], 50); CHECK_I(out[1], 51);
    for (k = 0; k < 3; k++) {
        uint32_t base = 53 + 10 * (uint32_t)k, want_id;
        cur[0].id = base; cur[1].id = base + 1;         /* open(): a new start */
        if (k == 0) CHECK_I(res(50, cur, 2, 0), base);  /* open(50) */
        if (k == 2) CHECK_I(res(base, cur, 2, 0), base);   /* open(SDL's id) */
        yscr__known_ids(cur, 2, out);                   /* open() lists them */
        CHECK_I(out[0], 50); CHECK_I(out[1], 51);
        want_id = out[0];
        CHECK_I(yscr__known_hold(base), 50);            /* and holds it */
        cur[0].w = 1280; cur[0].h = 1024;               /* desc.mode */
        yscr__known_ids(cur, 2, out);                   /* the window's display */
        CHECK_I(out[0], want_id); CHECK_I(out[1], 51);
        CHECK_I(res(50, cur, 2, 0), base);
        cur[0].w = 1920; cur[0].h = 1080;               /* closed */
        yscr__known_release(50);
        /* open, close, open: the same answer */
        if (k == 0) CHECK_I(res(50, cur, 2, 0), base);
    }
    cur[0].id = 90; cur[1].id = 91;                     /* listed after */
    yscr__known_ids(cur, 2, out);
    CHECK_I(out[0], 50); CHECK_I(out[1], 51);
    CHECK_I(res(50, cur, 2, 0), 90);
    /* without the list at open, the switch makes a new entry (the bug of
     * 803ad466 for open(0)) */
    cur[0].id = 95; cur[1].id = 96;
    cur[0].w = 1280; cur[0].h = 1024;
    yscr__known_ids(cur, 2, out);
    CHECK(out[0] != 50);
    cur[0].w = 1920; cur[0].h = 1080;

    /* one model twice (review of 803ad466): P is 1, Q is 2. Q drops out
     * (a monitor's power save) and SDL starts again: Q's id must not open
     * P, and the next list must keep P's id. Q back: its own id again. */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(1, "AOC 24G2", 0, 0, 1920, 1080);
    cur[1] = dk(2, "AOC 24G2", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 2, out);
    cur[0].id = 5;                                      /* Q gone, a new start */
    CHECK_I(res(2, cur, 1, YSCR__DID_GONE), 2);
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 1);
    CHECK_I(res(2, cur, 1, YSCR__DID_GONE), 2);
    cur[1].id = 7;                                      /* Q back */
    yscr__known_ids(cur, 2, out);
    CHECK_I(out[0], 1); CHECK_I(out[1], 2);
    CHECK_I(res(2, cur, 2, 0), 7);
    /* Q gone and P moved, a new start, no list yet: Q's id is refused */
    cur[0] = dk(8, "AOC 24G2", -1920, 0, 1920, 1080);
    CHECK_I(res(2, cur, 1, YSCR__DID_GONE), 2);
    /* and a monitor no entry knows at Q's bounds: refused */
    cur[1] = dk(9, "LG 27GL850", 1920, 0, 1920, 1080);
    CHECK_I(res(2, cur, 2, YSCR__DID_GONE), 2);
    /* the other monitors moved for the switch (Windows and macOS may):
     * while any screen is open, no list moves any entry, so after the
     * close, the layout back, the next start gives each its id (review of
     * 8701e9aa, M2) */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(100, "MD-2402 24\"", 0, 0, 1920, 1080);
    cur[1] = dk(101, "PHL 278B1 27\"", 1920, 0, 1920, 1080);
    cur[2] = dk(102, "DELL U2412M", 3840, 0, 1920, 1200);
    yscr__known_ids(cur, 3, out);
    CHECK_I(yscr__known_hold(100), 100);
    cur[0].w = 1280; cur[0].h = 1024;                   /* the switch */
    cur[1].x = 1280; cur[2].x = 3200;                   /* the OS's relayout */
    yscr__known_ids(cur, 3, out);
    CHECK_I(out[0], 100); CHECK_I(out[1], 101); CHECK_I(out[2], 102);
    yscr__known_release(100);
    cur[0].w = 1920; cur[0].h = 1080; cur[1].x = 1920; cur[2].x = 3840;   /* back */
    cur[0].id = 110; cur[1].id = 111; cur[2].id = 112;  /* a new start */
    CHECK_I(res(101, cur, 3, 0), 111);
    yscr__known_ids(cur, 3, out);
    CHECK_I(out[0], 100); CHECK_I(out[1], 101); CHECK_I(out[2], 102);
    /* the two never in one list: P alone, then Q alone; P back, Q gone */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(10, "AOC 24G2", 0, 0, 1920, 1080);
    yscr__known_ids(cur, 1, out);
    cur[0] = dk(11, "AOC 24G2", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 11);
    cur[0] = dk(12, "AOC 24G2", 0, 0, 1920, 1080);
    CHECK_I(res(11, cur, 1, YSCR__DID_GONE), 11);
    /* a resolve writes nothing: the display listed as 35 stays 35 after
     * an older id of its name is asked for */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(30, "BenQ XL2546K", 0, 0, 1920, 1080);
    yscr__known_ids(cur, 1, out);
    cur[0] = dk(35, "BenQ XL2546K", 1920, 0, 1920, 1080);   /* moved, a new start */
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 35);
    CHECK_I(res(30, cur, 1, YSCR__DID_GONE), 30);
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 35);
    /* bounds alone take nothing: a monitor of another name at an id's
     * bounds is refused, also a new model there (no replaced-monitor
     * rule since the review of 8701e9aa) */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(40, "Z", 0, 0, 1920, 1080);
    cur[1] = dk(41, "W", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 2, out);
    cur[0] = dk(42, "W", 0, 0, 1920, 1080);            /* Z gone, W moved, a new start */
    CHECK_I(res(40, cur, 1, YSCR__DID_GONE), 40);       /* W is 41's by name */
    yscr__known_ids(cur, 1, out);
    CHECK_I(res(40, cur, 1, YSCR__DID_GONE), 40);       /* and now listed */
    cur[0] = dk(43, "V", 0, 0, 1920, 1080);             /* a new model at Z's place */
    CHECK_I(res(40, cur, 1, YSCR__DID_GONE), 40);
    yscr__known_why(40, YSCR__DID_GONE, cur, 1, err, sizeof err);
    CHECK(strstr(err, "no display has that name now") != NULL && strstr(err, "Now: 'V' at 0,0 1920x1080;") != NULL);
    yscr__known_ids(cur, 1, out);
    CHECK_I(out[0], 43);                                /* its own id */
    CHECK_I(res(40, cur, 1, YSCR__DID_GONE), 40);

    /* two displays swapped, a new primary, renamed: refused, never the
     * other display now at an id's bounds */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(70, "MD-2402 24\"", 0, 0, 1920, 1080);
    cur[1] = dk(71, "PHL 278B1 27\"", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 2, out);
    cur[0] = dk(72, "PHL 278B1 27\"", 0, 0, 1920, 1080);
    cur[1] = dk(73, "MD-2402 24\"", 1920, 0, 1920, 1080);
    CHECK_I(res(70, cur, 2, YSCR__DID_GONE), 70);
    CHECK_I(res(71, cur, 2, YSCR__DID_GONE), 71);
    cur[1] = dk(74, "MD-2402 24\"", -1920, 0, 1920, 1080);   /* PHL made primary, at 0,0 */
    CHECK_I(res(70, cur, 2, YSCR__DID_GONE), 70);
    cur[2] = dk(75, "MD-2402 24\"", 3840, 0, 1920, 1080);
    CHECK_I(res(70, cur, 3, YSCR__DID_GONE), 70);
    cur[1] = dk(76, "DELL U2412M", -1920, 0, 1920, 1200);
    CHECK_I(res(71, cur, 2, YSCR__DID_GONE), 71);
    cur[0] = dk(77, "MD-2402 24\" (renamed)", 0, 0, 1920, 1080);
    CHECK_I(res(70, cur, 2, YSCR__DID_GONE), 70);
    /* in a list, the swap gives each display its own id: a new one for
     * a name at new bounds, never the other one's */
    cur[0] = dk(78, "PHL 278B1 27\"", 0, 0, 1920, 1080);
    cur[1] = dk(79, "MD-2402 24\"", 1920, 0, 1920, 1080);
    yscr__known_ids(cur, 2, out);
    CHECK(out[0] != 70 && out[1] != 71 && out[0] != out[1]);

    /* two displays the header treats as unnamed, one switched with the
     * video up: two ids, each its own */
    memset(yscr__known, 0, sizeof yscr__known);
    cur[0] = dk(90, "", 0, 0, 1024, 768);
    cur[1] = dk(91, "", 1024, 0, 1024, 768);
    yscr__known_ids(cur, 2, out);
    cur[1].w = 800; cur[1].h = 600;
    yscr__known_ids(cur, 2, out);
    CHECK_I(out[0], 90); CHECK_I(out[1], 91);
    cur[0].w = 1024; cur[1].x = 0;                      /* the second now where the first was */
    cur[0].x = 1024;
    yscr__known_ids(cur, 2, out);
    CHECK_I(out[0], 90); CHECK_I(out[1], 91);
    /* one of them moved between starts: unnamed, so never by its name */
    cur[0] = dk(92, "", 3000, 0, 1024, 768);
    CHECK_I(res(90, cur, 1, YSCR__DID_GONE), 90);
    CHECK_I(res(91, cur, 1, YSCR__DID_GONE), 91);

    /* fixed memory: a display listed every time keeps its id while 100
     * others come and go; the oldest of those goes after 32 */
    memset(yscr__known, 0, sizeof yscr__known);
    raw = 100;
    for (i = 0; i < 100; i++) {
        cur[0] = dk(raw++, "operator", 0, 0, 1280, 1024);
        cur[1] = dk(raw++, "projector", 1280, 0, 800 + i, 600);
        yscr__known_ids(cur, 2, out);
        if (i == 0) { first_a = out[0]; x0 = out[1]; }
        CHECK_I(out[0], first_a);
        /* x0's entry still there, its bounds not */
        if (i == YSCR__KNOWN_MAX - 2) CHECK_I(res(x0, cur, 2, YSCR__DID_GONE), x0);
        if (i == YSCR__KNOWN_MAX - 1) CHECK_I(res(x0, cur, 2, YSCR__DID_UNKNOWN), x0);
    }
    CHECK_I(res(first_a, cur, 2, 0), cur[0].id);
    CHECK_I(res(x0, cur, 2, YSCR__DID_UNKNOWN), x0);
    for (k = 0, i = 0; i < YSCR__KNOWN_MAX; i++) k += yscr__known[i].k.id != 0;
    CHECK_I(k, YSCR__KNOWN_MAX);

    /* more displays at once than entries: those past the table get SDL's
     * id; none takes the entry of another display in the same list */
    memset(yscr__known, 0, sizeof yscr__known);
    for (i = 0; i < 40; i++) cur[i] = dk(500 + (uint32_t)i, "wall", (int32_t)i * 100, 0, 100, 100);
    yscr__known_ids(cur, 40, out);
    for (i = 0; i < 40; i++) CHECK_I(out[i], 500 + i);
    for (i = 0; i < 40; i++) cur[i].id = 600 + (uint32_t)i;
    yscr__known_ids(cur, 40, out);
    for (i = 0; i < YSCR__KNOWN_MAX; i++) CHECK_I(out[i], 500 + i);
    for (; i < 40; i++) CHECK_I(out[i], 600 + i);
    for (i = 0; i < 40; i++) cur[i].id = 700 + (uint32_t)i;
    yscr__known_ids(cur, 40, out);
    for (i = 0; i < YSCR__KNOWN_MAX; i++) CHECK_I(out[i], 500 + i);
    for (; i < 40; i++) CHECK_I(out[i], 700 + i);
    memset(yscr__known, 0, sizeof yscr__known);
}
#endif

#if defined(YSCR__KNOWN_MAX)
/* Whether s is whole UTF-8 (no character cut). */
static int utf8_ok(const char* s) {
    const unsigned char* u = (const unsigned char*)s;
    while (*u) {
        int n = *u < 0x80 ? 1 : (*u & 0xE0) == 0xC0 ? 2 : (*u & 0xF0) == 0xE0 ? 3 : (*u & 0xF8) == 0xF0 ? 4 : 0, i;
        if (!n) return 0;
        for (i = 1; i < n; i++) if ((u[i] & 0xC0) != 0x80) return 0;
        u += n;
    }
    return 1;
}

/* Messages and names cut at a character's end (review of c28e392c): a
 * name of 1 to 3 ASCII bytes and then "\xe2\x82\xac" (a 3-byte character)
 * to 60 or more bytes, so that each byte of a character meets the cut of
 * the 256-byte message, the 64-byte name, and find_display_in's list. */
static void test_utf8_cuts(void) {
    int p, m, bad = 0, cut = 0;
    char err[256], name[64], big[96];
    yscr__dkey cur[3];
    yscr_display_info list[3];
    uint32_t out[3];
    for (p = 0; p < 3; p++)
        for (m = 18; m <= 30; m++) {
            int i, why = 0;
            size_t at = 0;
            for (i = 0; i <= p; i++) big[at++] = 'a';
            for (i = 0; i < m && at + 3 < sizeof big; i++) { memcpy(big + at, "\xe2\x82\xac", 3); at += 3; }
            big[at] = 0;
            yscr__copy(name, sizeof name, big);         /* a display's name */
            bad += !utf8_ok(name);
            cut += strlen(name) < strlen(big);
            memset(yscr__known, 0, sizeof yscr__known);
            cur[0] = dk(1, name, 0, 0, 1920, 1080);
            cur[1] = dk(2, name, 1920, 0, 1920, 1080);
            yscr__known_ids(cur, 2, out);
            cur[0] = dk(5, name, -1920, 0, 1920, 1080);   /* moved */
            cur[1] = dk(6, name, 3840, 0, 1920, 1080);
            cur[2] = dk(7, name, 5760, 0, 1920, 1080);
            (void)yscr__known_resolve(1, cur, 3, &why);
            CHECK_I(why, YSCR__DID_GONE);
            yscr__known_why(1, why, cur, 3, err, sizeof err);
            bad += !utf8_ok(err);
            cut += strlen(err) == sizeof err - 1 || strlen(err) >= sizeof err - 4;
            for (i = 0; i < 3; i++) {
                memset(&list[i], 0, sizeof list[i]);
                memcpy(list[i].name, name, sizeof name);
                list[i].x = 1920 * i; list[i].w = 1920; list[i].h = 1080;
            }
            CHECK_I(yscr_find_display_in(list, 3, "nothing", NULL, NULL, err, sizeof err), YSCR_ERR_ARG);
            bad += !utf8_ok(err);
            yscr__set_error(err, 40, "x %s", name);     /* the generic one */
            bad += !utf8_ok(err);
        }
    printf("utf-8 cuts: %d cut, %d not UTF-8\n", cut, bad);
    CHECK(cut > 20);
    CHECK_I(bad, 0);
    memset(yscr__known, 0, sizeof yscr__known);
}

/* DISPLAY IDS, random (reviews of 803ad466 and 8701e9aa): 4 displays
 * through starts of SDL's video, lists, hotplugs, moves, opens with a mode
 * switch (sometimes with the OS moving the other displays for it, undone at
 * the close) and resolves, with hotplugs and moves during an open too, and
 * with these checked after every step:
 *   (a) no id twice in one list;
 *   (b) no id in a list is the current SDL id of another current display;
 *   (c) an id given to display X never resolves to another display while
 *       X is present;
 *   (d) a display keeps its id from list to list, except in a new start
 *       of SDL's video when its name or bounds differ from those at its
 *       last list made while no screen was open, and except after a
 *       replug (a display plugged in while a screen is open may get its
 *       old id back at the next start); no list gives it an id another
 *       display had;
 *   (e) a resolve never gives a display that a list in this start gave
 *       another id; an open's window display keeps the id open() listed,
 *       and open()'s hold is on that id;
 *   (f) an id that is not current names only the display a list in this
 *       start gave it to, or one with exactly the name and bounds of its
 *       entry; never a display of another name than the display it was
 *       last given to;
 *   (g) a list made right after a resolve that took an id by its name and
 *       bounds gives that display that id (resolve and list agree).
 * (a), (b), (e), (f) and (g) hold for every display. (c) and (d) hold for a display
 * whose name no other display has, while the table has its entry; one
 * model twice can trade ids (DISPLAY IDS). YSCR_IDS_FUZZ_SEEDS sets the
 * number of seeds (default 3000: 0.25 s CPU here; 200000 passed). */
typedef struct { int present, x, w, mode; uint32_t sdl, id, last_start; char name[8]; int lx, lw; } fz_disp;
static uint64_t g_fz;
static uint32_t fz_rand(uint32_t n) {
    g_fz ^= g_fz << 13; g_fz ^= g_fz >> 7; g_fz ^= g_fz << 17;
    return (uint32_t)(g_fz % n);
}

static void test_display_ids_fuzz(void) {
    static const int xs[4] = { -1920, 0, 1920, 3840 }, ws[2] = { 1920, 2560 };
    static const char* names[5] = { "A", "B", "C", "D", "" };
    const char* env = getenv("YSCR_IDS_FUZZ_SEEDS");
    long n_seeds = env && atol(env) > 0 ? atol(env) : 3000, seed;
    long bad[7] = { 0, 0, 0, 0, 0, 0, 0 }, steps = 0, resolves = 0, refused = 0;
    for (seed = 1; seed <= n_seeds; seed++) {
        fz_disp d[4];
        uint32_t given_to[4096], sdl_next = 1, start = 1;
        int order[4], i, j, step, shared_name[4], open_at = -1, relayout = 0;
        uint32_t open_id = 0, held_id = 0;
        g_fz = 0x9E3779B97F4A7C15ull ^ (uint64_t)seed * 0x100000001B3ull;
        memset(yscr__known, 0, sizeof yscr__known);
        memset(given_to, 0xff, sizeof given_to);
        for (i = 0; i < 4; i++) {
            memset(&d[i], 0, sizeof d[i]);
            snprintf(d[i].name, sizeof d[i].name, "%s", names[fz_rand(5)]);
            d[i].present = fz_rand(4) != 0 || i == 0;
            d[i].x = xs[i]; d[i].w = ws[fz_rand(2)];
            d[i].sdl = d[i].present ? sdl_next++ : 0;
            order[i] = i;
        }
        for (i = 0; i < 4; i++) {
            shared_name[i] = 0;
            for (j = 0; j < 4; j++) if (j != i && !strcmp(d[i].name, d[j].name)) shared_name[i] = 1;
        }
        for (step = 0; step < 120; step++) {
            uint32_t r = fz_rand(100);
            yscr__dkey cur[4];
            uint32_t out[4];
            int who[4], n = 0, k;
            steps++;
            if (r < 10 && open_at < 0) {                /* a new start of SDL's video */
                start++;
                for (i = 3; i > 0; i--) { j = (int)fz_rand((uint32_t)i + 1); k = order[i]; order[i] = order[j]; order[j] = k; }
                sdl_next += fz_rand(3);
                for (i = 0; i < 4; i++) if (d[i].present) d[i].sdl = sdl_next++;
                continue;
            }
            if (r < 16) {                               /* hotplug, not of the window's display */
                i = (int)fz_rand(4);
                if (i == open_at) continue;
                if (d[i].present) { int m = 0; for (j = 0; j < 4; j++) m += d[j].present; if (m > 1) { d[i].present = 0; d[i].sdl = 0; } }
                else { d[i].present = 1; d[i].sdl = sdl_next++; d[i].id = 0; }
                continue;
            }
            if (r < 22) {                               /* a move or a new desktop size */
                i = (int)fz_rand(4);
                if (fz_rand(2)) d[i].x = xs[fz_rand(4)]; else d[i].w = ws[fz_rand(2)];
                continue;
            }
            for (i = 0; i < 4; i++) {
                int p = order[i];
                if (!d[p].present) continue;
                cur[n] = dk(d[p].sdl, d[p].name, d[p].x + (relayout && p != open_at ? -640 : 0), 0, d[p].mode ? 1280 : d[p].w,
                            d[p].mode ? 1024 : (d[p].w == 1920 ? 1080 : 1440));
                who[n++] = p;
            }
            if (r < 70) {                               /* a list */
                yscr__known_ids(cur, n, out);
                for (i = 0; i < n; i++) {
                    fz_disp* x = &d[who[i]];
                    for (j = 0; j < n; j++) {
                        if (j != i && out[j] == out[i]) bad[0]++;                       /* (a) */
                        if (j != i && out[i] == cur[j].id) bad[1]++;                    /* (b) */
                    }
                    if (!shared_name[who[i]]) {
                        int kept = x->id && x->id == out[i];
                        int same_home = x->lx == x->x && x->lw == x->w;
                        int known = 0;
                        for (k = 0; k < YSCR__KNOWN_MAX; k++) known |= yscr__known[k].k.id == x->id;
                        /* (d): the id changes only in a new start, for a display at other bounds than at its last list */
                        if (x->id && !kept && known && (x->last_start == start || same_home)) bad[3]++;
                        if (out[i] < 4096 && given_to[out[i]] != 0xffffffffu && given_to[out[i]] != (uint32_t)who[i] &&
                            !shared_name[given_to[out[i]]]) bad[3]++;
                    }
                    if (out[i] < 4096) given_to[out[i]] = (uint32_t)who[i];   /* twins may trade */
                    /* an id given while a screen is open (a replug) may give
                     * way to the display's old id at the next start */
                    if (open_at >= 0 && x->id != out[i]) x->lx = -999999;
                    x->id = out[i]; x->last_start = start;
                    if (open_at < 0) { x->lx = x->x; x->lw = x->w; }   /* else frozen: a screen is open */
                }
                if (open_at >= 0) {                      /* (e): the window's display */
                    for (i = 0; i < n; i++) if (who[i] == open_at && out[i] != open_id) bad[4]++;
                }
                continue;
            }
            if (r < 85) {                               /* a resolve of an id given, or of SDL's */
                uint32_t id = fz_rand(8) == 0 ? sdl_next + 5 : fz_rand(sdl_next + 1);
                int why = 0, q = -1;
                uint32_t got;
                resolves++;
                got = yscr__known_resolve(id, cur, n, &why);
                if (why) { refused++; continue; }
                for (i = 0; i < n; i++) if (cur[i].id == got) q = who[i];
                if (q < 0) { bad[4]++; continue; }
                if (id < 4096 && given_to[id] != 0xffffffffu && given_to[id] != (uint32_t)q) {
                    int x = (int)given_to[id];
                    if (d[x].present && !shared_name[x] && !shared_name[q]) bad[2]++;   /* (c) */
                    if (strcmp(d[q].name, d[x].name) != 0) bad[5]++;                    /* (f) */
                }
                if (got != id) {                        /* (f): by raw, or exact */
                    static yscr__known_display saved[YSCR__KNOWN_MAX];
                    uint32_t calls = yscr__known_calls, out2[4];
                    int c = -1;
                    for (j = 0; j < n; j++) if (cur[j].id == got) c = j;
                    for (k = 0; k < YSCR__KNOWN_MAX; k++)
                        if (yscr__known[k].k.id == id && yscr__known[k].raw != got && !yscr__dkey_same(&yscr__known[k].k, &cur[c]))
                            bad[5]++;
                    /* (g): a list now would give that display this id */
                    memcpy(saved, yscr__known, sizeof saved);
                    yscr__known_ids(cur, n, out2);
                    if (out2[c] != id) bad[6]++;
                    memcpy(yscr__known, saved, sizeof saved);
                    yscr__known_calls = calls;
                }
                /* (e): not a display listed in this start under another id */
                if (id != got && d[q].id && d[q].id != id && d[q].sdl == got) {
                    int listed_now = 0;
                    for (k = 0; k < YSCR__KNOWN_MAX; k++)
                        if (yscr__known[k].k.id == d[q].id && yscr__known[k].raw == got) listed_now = 1;
                    if (listed_now) bad[4]++;
                }
                continue;
            }
            if (open_at < 0) {                          /* open(id, 0 or SDL's id) with a mode */
                uint32_t id = fz_rand(3) == 0 ? 0 : fz_rand(3) == 0 ? cur[fz_rand((uint32_t)n)].id : fz_rand(sdl_next + 1);
                int why = 0, q = -1;
                uint32_t got = id ? yscr__known_resolve(id, cur, n, &why) : cur[0].id;
                if (why) continue;
                for (i = 0; i < n; i++) if (cur[i].id == got) q = i;
                if (q < 0) { bad[4]++; continue; }
                yscr__known_ids(cur, n, out);            /* open() lists them */
                open_at = who[q];
                open_id = out[q];
                for (i = 0; i < n; i++) {
                    fz_disp* x = &d[who[i]];
                    for (j = 0; j < n; j++) if (j != i && out[j] == out[i]) bad[0]++;   /* (a) */
                    x->id = out[i]; x->last_start = start; x->lx = x->x; x->lw = x->w;
                    if (out[i] < 4096) given_to[out[i]] = (uint32_t)who[i];
                }
                held_id = yscr__known_hold(cur[q].id);
                if (held_id != open_id) bad[4]++;
                d[open_at].mode = 1;                     /* the switch */
                cur[q].w = 1280; cur[q].h = 1024;
                relayout = (int)fz_rand(2);              /* the OS moves the others */
                for (i = 0; i < n; i++) if (relayout && i != q) cur[i].x -= 640;
                yscr__known_ids(cur, n, out);            /* yscr_get_display() */
                if (out[q] != open_id) bad[4]++;
            } else {                                    /* the close */
                d[open_at].mode = 0;
                open_at = -1;
                relayout = 0;
                yscr__known_release(held_id);
            }
        }
        if (open_at >= 0) yscr__known_release(held_id);
    }
    printf("display ids, random: %ld seeds, %ld steps, %ld resolves (%ld refused); "
           "(a) %ld (b) %ld (c) %ld (d) %ld (e) %ld (f) %ld (g) %ld\n", n_seeds, steps, resolves, refused, bad[0], bad[1],
           bad[2], bad[3], bad[4], bad[5], bad[6]);
    CHECK_I(bad[0], 0); CHECK_I(bad[1], 0); CHECK_I(bad[2], 0); CHECK_I(bad[3], 0); CHECK_I(bad[4], 0); CHECK_I(bad[5], 0);
    CHECK_I(bad[6], 0);
    memset(yscr__known, 0, sizeof yscr__known);
}
#endif

static void test_mode_multiple(void) {
    yscr_mode list[6], out;
    double ppm = 0;
    int k;
    memset(&out, 0, sizeof out);   /* gcc -O3 cannot see that a match fills it */
    list[0] = mk(1920, 1080, 60, 1);
    list[1] = mk(1920, 1080, 60000, 1001);
    list[2] = mk(1920, 1080, 120, 1);
    list[3] = mk(1920, 1080, 144, 1);
    list[4] = mk(1280, 720, 240, 1);
    list[5] = mk(1920, 1080, 15413000, 256880);   /* this laptop's 60.0008 Hz */
    /* 59.94 film-rate video wants 59.94 Hz, not 60 */
    k = yscr_mode_multiple_in(list, 6, 60000, 1001, 1920, 1080, 0, &out, &ppm);
    CHECK_I(k, 1);
    CHECK_I(out.refresh_num, 60000);
    CHECK(ppm > -1 && ppm < 1);
    /* 24000/1001: 59.94 is 2.5x, not an integer; 120 and 144 fail; refused */
    k = yscr_mode_multiple_in(list, 6, 24000, 1001, 1920, 1080, 0, &out, &ppm);
    CHECK_I(k, YSCR_ERR_REFUSED);
    /* 24 Hz: 144 = 6 x 24 and 120 = 5 x 24; the highest wins */
    k = yscr_mode_multiple_in(list, 6, 24, 1, 1920, 1080, 0, &out, &ppm);
    CHECK_I(k, 6);
    CHECK_I(out.refresh_num, 144);
    /* 30 Hz at 1920 x 1080: 120 (x4); 240 is another size */
    k = yscr_mode_multiple_in(list, 6, 30, 1, 1920, 1080, 0, &out, &ppm);
    CHECK_I(k, 4);
    CHECK_I(out.refresh_num, 120);
    /* any size: 240 */
    k = yscr_mode_multiple_in(list, 6, 30, 1, 0, 0, 0, &out, &ppm);
    CHECK_I(k, 8);
    CHECK_I(out.w, 1280);
    /* 60.0008 Hz is 13 ppm from 60: inside 200 ppm, outside 5 */
    k = yscr_mode_multiple_in(list + 5, 1, 60, 1, 0, 0, 0, &out, &ppm);
    CHECK_I(k, 1);
    CHECK(ppm > 12.5 && ppm < 13.5);
    k = yscr_mode_multiple_in(list + 5, 1, 60, 1, 0, 0, 5, &out, &ppm);
    CHECK_I(k, YSCR_ERR_REFUSED);
    CHECK_I(out.refresh_num, 15413000);                /* the nearest, reported */
    CHECK_I(yscr_mode_multiple_in(list, 6, 0, 1, 0, 0, 0, &out, &ppm), YSCR_ERR_ARG);
    CHECK_I(yscr_mode_multiple_in(NULL, 6, 60, 1, 0, 0, 0, &out, &ppm), YSCR_ERR_ARG);
}

#include "param_table_check.h"

static void ptc_fail(int line, const char* what) { fail(line, what); }

/* The names of the enum rows' values. backend's switch has no default, so
 * -Wswitch (gcc and clang -Wall; CI's -Werror) stops the build when
 * yscr_backend gains a value. corner and settle are YSCR_ macros, not a C
 * enum: a new macro needs a case here by review. */
static const char* scr_backend_name(int v) {
    switch ((yscr_backend)v) {
    case YSCR_BACKEND_AUTO: return "auto";
    case YSCR_BACKEND_DXGI_FLIP: return "dxgi_flip";
    case YSCR_BACKEND_COMPOSITION: return "composition";
    case YSCR_BACKEND_GLX_OML: return "glx_oml";
    case YSCR_BACKEND_WAYLAND: return "wayland";
    case YSCR_BACKEND_METAL: return "metal";
    case YSCR_BACKEND_WEB: return "web";
    case YSCR_BACKEND_SIM: return "sim";
    case YSCR_BACKEND_CUSTOM: return "custom";
    }
    return NULL;
}
static const char* scr_corner_name(int v) {
    switch (v) {
    case YSCR_TOP_LEFT: return "top_left";
    case YSCR_TOP_RIGHT: return "top_right";
    case YSCR_BOTTOM_LEFT: return "bottom_left";
    case YSCR_BOTTOM_RIGHT: return "bottom_right";
    default: return NULL;
    }
}
static const char* scr_settle_name(int v) {
    switch (v) {
    case YSCR_SETTLE_AUTO: return "auto";
    case YSCR_SETTLE_STRICT: return "strict";
    case YSCR_SETTLE_WARN: return "warn";
    case YSCR_SETTLE_OFF: return "off";
    default: return NULL;
    }
}

#define SCR_D(n, f, e) { n, offsetof(yscr_desc, f), sizeof(((yscr_desc*)0)->f), e }
static const ptc_slot g_scr_fields[] = {
    SCR_D("display", display, NULL), SCR_D("mode.w", mode.w, NULL), SCR_D("mode.h", mode.h, NULL),
    SCR_D("mode.refresh_num", mode.refresh_num, NULL), SCR_D("mode.refresh_den", mode.refresh_den, NULL),
    SCR_D("windowed", windowed, NULL), SCR_D("window_w", window_w, NULL), SCR_D("window_h", window_h, NULL),
    SCR_D("backend", backend, scr_backend_name), SCR_D("lead", lead, NULL), SCR_D("display_index", display_index, NULL),
    SCR_D("patch.on", patch.on, NULL), SCR_D("patch.size", patch.size, NULL),
    SCR_D("patch.corner", patch.corner, scr_corner_name), SCR_D("show_cursor", show_cursor, NULL),
    SCR_D("abort_keys.off", abort_keys.off, NULL), SCR_D("abort_keys.key", abort_keys.key, NULL),
    SCR_D("abort_keys.mods", abort_keys.mods, NULL), SCR_D("panic", panic, NULL),
    SCR_D("panic_presses", panic_presses, NULL), SCR_D("panic_window_ns", panic_window_ns, NULL),
    SCR_D("panic_grace_ns", panic_grace_ns, NULL), SCR_D("icon_sdl", icon_sdl, NULL),
    SCR_D("d3d11_video", d3d11_video, NULL), SCR_D("gamepads", gamepads, NULL), SCR_D("raw_mice", raw_mice, NULL),
    SCR_D("keep_synthetic", keep_synthetic, NULL),
    SCR_D("key_dedup_ns", key_dedup_ns, NULL), SCR_D("onset_offset_ns", onset_offset_ns, NULL),
    SCR_D("min_tier", min_tier, NULL), SCR_D("depth", depth, NULL), SCR_D("depth_learn", depth_learn, NULL),
    SCR_D("settle", settle, scr_settle_name), SCR_D("settle_flips", settle_flips, NULL),
    SCR_D("settle_min_ns", settle_min_ns, NULL), SCR_D("settle_max_ns", settle_max_ns, NULL),
    SCR_D("x11_override_redirect", x11_override_redirect, NULL),
    SCR_D("sim_period_ns", sim_period_ns, NULL), SCR_D("color_depth", color_depth, NULL),
};
#undef SCR_D
#define SCR_NF ((int)(sizeof g_scr_fields / sizeof g_scr_fields[0]))

/* Every row is a real field with its values, and its default is what a
 * zero field means: from a SIM screen opened with a zero desc where the
 * screen keeps the value, else from the constant that open() puts in.
 * Every other row's zero stays 0 (a value, or a sentinel such as display
 * 0, the primary display). */
static void test_params(void) {
    static ptc_row rows[64];
    static yscr_screen s;
    yscr_desc d;
    int n = 0, i, gamepads = 0, checked = 0;
    const yscr_param* p = yscr_params(&n);
    CHECK(p != NULL && n == SCR_NF && yscr_params(NULL) == p);
    if (!p || n > 64) return;
    for (i = 0; i < n; i++)   /* v0.3.3: off by default */
        if (!strcmp(p[i].name, "gamepads")) gamepads += p[i].def == 0 && !strcmp(p[i].type, "bool");
    CHECK_I(gamepads, 1);
    for (i = 0; i < n; i++) PTC_ROW(rows[i], p[i]);
    ptc_check_slots(rows, n, g_scr_fields, SCR_NF);
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;   /* backend's own zero is AUTO */
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) { fprintf(stderr, "screen_test: %s\n", yscr_error(&s)); return; }
    for (i = 0; i < n; i++) {
        const char* m = rows[i].name;
        double want;
        int x, y, size;
        if (!strcmp(m, "backend")) continue;
        if (!strcmp(m, "lead")) want = s.lead;
        else if (!strcmp(m, "patch.size")) { yscr__patch_rect(&s, &x, &y, &size); want = size; }
        else if (!strcmp(m, "abort_keys.key")) want = yscr__ab.key;
        else if (!strcmp(m, "abort_keys.mods")) want = yscr__ab.mods;
        else if (!strcmp(m, "settle_flips")) want = s.st_need;
        else if (!strcmp(m, "settle_min_ns")) want = (double)s.st_min;   /* fullscreen: none */
        else if (!strcmp(m, "settle_max_ns")) want = (double)s.st_max;
        else if (!strcmp(m, "sim_period_ns")) want = s.period_f;
        else if (!strcmp(m, "key_dedup_ns")) want = YSCR__KEY_DEDUP_NS;
        /* the literals of open(), which the screen does not keep */
        else if (!strcmp(m, "mode.refresh_den")) want = 1;
        else if (!strcmp(m, "window_w")) want = 800;
        else if (!strcmp(m, "window_h")) want = 600;
        else if (!strcmp(m, "panic_presses")) want = 3;
        else if (!strcmp(m, "panic_window_ns")) want = 2e9;
        else if (!strcmp(m, "panic_grace_ns")) want = 1e10;
        else want = 0;
        checked++;
        if (want != rows[i].def) {
            char msg[160];
            snprintf(msg, sizeof msg, "row %s: a zero field means %.17g, the table says %.17g", m, want, rows[i].def);
            fail(__LINE__, msg);
        }
    }
    CHECK_I(checked, n - 1);
    yscr_close(&s);
    for (i = 0; i < n; i++)
        CHECK(strcmp(p[i].name, "presenter") != 0 && strcmp(p[i].name, "ring") != 0 &&
              strcmp(p[i].name, "angle_dir") != 0);
}
#undef SCR_NF

/* Smoke test: the simulated backend in real time, the one test here that
 * the host's scheduling can touch. Its bounds hold on a loaded runner:
 * every onset is on the simulated grid, and a flip that was neither late
 * nor dropped has the onset begin() predicted. */
static void test_sim(void) {
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    char line[256];
    int i, late = 0, onset_ok = 0, completed = 0;
    int64_t prev = 0, grid0 = 0;
    g_virtual = 0;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = P_NS;
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) { g_virtual = 1; return; }
    for (i = 0; i < 120; i++) {
        yscr_record out;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(f.period, P_NS);
        if (!grid0) grid0 = f.onset;
        CHECK_I((f.onset - grid0) % P_NS, 0);
        if (i && f.last && f.last->index == i - 1) {
            completed++;
            CHECK_I(f.last->path, YSCR_PATH_SIMULATED);
            CHECK_I((f.last->onset - grid0) % P_NS, 0);
            CHECK(f.last->onset >= f.last->planned);   /* never early */
            if (!(f.last->flags & YSCR_FLIP_LATE_TARGET) && f.last->dropped == 0) {
                CHECK_I(f.last->onset, prev);
                onset_ok++;
            }
        }
        prev = f.onset;
        CHECK_I(yscr_flip_at(&s, f.onset, &out), YSCR_OK);
        if (out.flags & YSCR_FLIP_LATE_TARGET) late++;
    }
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "backend=sim") != NULL);
    {   /* v0.4.2: the sync guard saw nothing, in real time */
        yscr_sync_info si;
        yscr_sync_check(&s, &si);
        CHECK_I(si.untimed, 0);
        CHECK_I(si.same_refresh + si.no_wait + si.torn, 0);
        CHECK(si.observed >= 100);
    }
    yscr_close(&s);
    g_virtual = 1;
    CHECK(completed >= 1);
    if (late || onset_ok < completed) printf("  sim: %d of 120 frames late, %d of %d on the prediction\n", late, onset_ok, completed);
}

/* v0.21.0: SUB-FRAMES on the simulated display: the checks, the records'
 * layout and t_k, the describe line and the ring record. */
static void test_subframes(void) {
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;
    yscr_subframes q, b, back;
    char line[512];
    int i, k, n, got = 0, seen = 0;
    double ppm = 1.0;
    g_virtual = 0;
    ring_reset();
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = P_NS;
    d.ring = &g_ring;
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) { g_virtual = 1; return; }
    memset(&q, 0, sizeof q);
    q.n = 4; q.period_ns = P_NS; q.latency_ns = P_NS;
    for (k = 0; k < 4; k++) {
        q.s[k].x = (k & 1) * 400; q.s[k].y = (k >> 1) * 300; q.s[k].w = 400; q.s[k].h = 300;
        q.s[k].onset_ns = (int64_t)k * P_NS / 4; q.s[k].dur_ns = P_NS / 4;
    }
    /* refusals, each with its reason */
    b = q; b.n = 13; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    b = q; b.s[1].w = 0; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    CHECK(strstr(yscr_error(&s), "sub-frame 1") != NULL);
    b = q; b.s[2].channel = 4; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    b = q; b.s[3].onset_ns = -1; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    CHECK(strstr(yscr_error(&s), "not known") != NULL);
    b = q; b.s[2].onset_ns = 0; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    CHECK(strstr(yscr_error(&s), "order") != NULL);
    b = q; b.s[0].dur_ns = 0; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    b = q; b.latency_ns = -1; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    b = q; b.period_ns = P_NS + P_NS / 50; CHECK_I(yscr_set_subframes(&s, &b), YSCR_ERR_ARG);
    CHECK(strstr(yscr_error(&s), "another rate") != NULL);
    CHECK_I(yscr_subframes_get(&s, &back, &ppm), YSCR_OK);
    CHECK_I(back.n, 0);
    /* inside a frame: refused */
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I(yscr_set_subframes(&s, &q), YSCR_ERR_ORDER);
    CHECK_I(yscr_flip(&s), YSCR_OK);
    /* 300 ppm off the screen's period: kept, with a warning */
    b = q; b.period_ns = P_NS - P_NS * 3 / 10000;
    CHECK_I(yscr_set_subframes(&s, &b), YSCR_OK);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "subframes=4") != NULL && strstr(line, "WARNING=subframe-period") != NULL);
    CHECK_I(yscr_set_subframes(&s, &q), YSCR_OK);
    CHECK_I(yscr_subframes_get(&s, &back, &ppm), YSCR_OK);
    CHECK_I(back.n, 4);
    CHECK(fabs(ppm) < 1e-9);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "subframes=4") != NULL && strstr(line, "WARNING=subframe-period") == NULL);
    for (i = 0; i < 12; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (f.last && f.last->onset && f.last->index > 2) {
            CHECK_I(f.last->subframes, 4);
            for (k = 0; k < 4; k++) CHECK_I(yscr_subframe_onset(&s, f.last, k), f.last->onset + P_NS + (int64_t)k * P_NS / 4);
            CHECK_I(yscr_subframe_onset(&s, f.last, 4), 0);
            CHECK_I(yscr_subframe_onset(&s, f.last, -1), 0);
            got++;
        }
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    CHECK(got > 0);
    /* a record of an older layout gives no t_k, also when the new one has
     * the same n (the generation tells them apart) */
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I(yscr_flip(&s), YSCR_OK);
    b = q; b.latency_ns = 0;
    CHECK_I(yscr_set_subframes(&s, &b), YSCR_OK);
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK(f.last && f.last->onset);
    if (f.last && f.last->onset) {
        CHECK_I(f.last->subframes, 4);
        CHECK_I(yscr_subframe_onset(&s, f.last, 0), 0);
    }
    CHECK_I(yscr_flip(&s), YSCR_OK);
    CHECK_I(yscr_set_subframes(&s, NULL), YSCR_OK);
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    if (f.last && f.last->onset) CHECK_I(yscr_subframe_onset(&s, f.last, 0), 0);
    CHECK_I(yscr_flip(&s), YSCR_OK);
    n = ring_drain();
    for (i = 0; i < n; i++)
        if (g_ev[i].source == YRT_SRC_SCREEN && g_ev[i].kind == YSCR_EV_SUBFRAMES) {
            seen++;
            if (seen == 2) {   /* q */
                CHECK_I(g_ev[i].u.i64[0], P_NS);
                CHECK_I(g_ev[i].u.i64[1], P_NS);
                CHECK_I(g_ev[i].u.u16[14], 4);
                CHECK_I(g_ev[i].u.u16[15] & 0x100u, 0);
            }
            if (seen == 1) CHECK((g_ev[i].u.u16[15] & 0x100u) != 0);   /* 300 ppm */
        }
    CHECK_I(seen, 4);
    yscr_close(&s);
    g_virtual = 1;
}

/* v0.8.0: the simulated backend on ysp/rt.h's virtual clock, through the
 * header's own clock calls (the test's seam off). Exact where test_sim
 * allows a loaded host: no frame late or dropped, every onset on the
 * grid and on the prediction, and a real backend refused. */
static void test_sim_virtual(void) {
    yscr_screen s;
    yscr_desc d;
    static yscr_frame f;
    char line[512];
    int i, completed = 0;
    int64_t grid0 = 0;
    g_virtual = 0;
    CHECK_I(yrt_virtual_begin(0), 0);
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_DXGI_FLIP;
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "virtual") != NULL);
    memset(&s, 0, sizeof s);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = P_NS;
    CHECK(yscr_open(&s, &d));
    if (!yscr_is_open(&s)) { yrt_virtual_end(); g_virtual = 1; return; }
    for (i = 0; i < 120; i++) {
        yscr_record out;
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        if (!grid0) grid0 = f.onset;
        CHECK(f.onset == grid0 + (int64_t)i * P_NS);
        if (i && f.last) {
            completed++;
            CHECK_I(f.last->index, i - 1);
            CHECK_I(f.last->dropped, 0);
            CHECK(f.last->onset == f.last->planned && f.last->onset == grid0 + (int64_t)(i - 1) * P_NS);
        }
        CHECK_I(yscr_flip_at(&s, f.onset, &out), YSCR_OK);
        CHECK(!(out.flags & YSCR_FLIP_LATE_TARGET));
    }
    CHECK_I(completed, 119);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "backend=sim") != NULL && strstr(line, " clock=virtual ") != NULL);
    yscr_close(&s);
    yrt_virtual_end();
    g_virtual = 1;
}

#if YSCR_VERSION_MINOR > 24 || (YSCR_VERSION_MINOR == 24 && YSCR_VERSION_PATCH >= 2)
/* v0.24.2: each wait reads the clock before the look that decides. The
 * stall comes at the header's first clock read after the wait's start (a
 * look that found the flip still pending, or the push still inside), and
 * runs 300 ms, past the wait's end. Before, the wait looked and then read
 * the clock, so it gave up on what came in the stall (wst-01 to wst-03). */
static void stall_300ms(void) { vlose(YRT_MS(300)); }
static void stall_push_left(void) {   /* the push inside SDL leaves */
    yscr__a_dec(&yscr__in.busy);
    vlose(YSCR__IN_QUIET_NS + 1000);
}
static void stall_arm(long long at, void (*f)(void)) {
    g_stall_at = at;
    g_stall_hits = 0;
    g_stall_fn = f;
}
/* the stall's count, disarmed: a cleanup must not stall */
static int stall_disarm(void) {
    g_stall_fn = NULL;
    g_stall_when = NULL;
    return g_stall_hits;
}
/* settle: the stall hits the skip-th read after present p, past st_max */
static script* g_stall_c;
static int g_stall_p, g_stall_skip;
static int stall_after_present(void) {
    return g_stall_c->presents >= g_stall_p && g_stall_skip-- <= 0;
}
static void stall_past_max(void) { vlose(3000000000LL + YRT_MS(1)); }

static void test_wait_stall(void) {
    static script c;
    static yscr_frame f;
    yscr_screen s;
    yscr_record r;
    int i, n, rc, hit, flips;
    int32_t up;
    g_virtual = 1;

    /* yscr_wait_flip(): a flip in the stall is measured, not ESTIMATED.
     * Depth 2: the slot frees a vblank before the flip, so the look after
     * the acquire finds it pending (wst-01). */
    memset(&c, 0, sizeof c);
    c.depth = 2;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 3));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < 3; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    }
    stall_arm(g_vt + 1, stall_300ms);
    rc = yscr_wait_flip(&s, &r);
    hit = stall_disarm();
    CHECK_I(hit, 1);
    CHECK_I(rc, YSCR_OK);
    CHECK_I(r.index, 2);
    CHECK(!(r.flags & YSCR_FLIP_ESTIMATED));
    CHECK_I(r.tier, YSCR_TIER_1);

    /* yscr_close(): the last flip, completed in the stall, reaches the
     * ring measured (wst-02) */
    CHECK_I(yscr_begin(&s, &f), YSCR_OK);
    CHECK_I(yscr_flip_at(&s, f.onset, NULL), YSCR_OK);
    ring_drain();
    stall_arm(g_vt + 1, stall_300ms);
    yscr_close(&s);
    hit = stall_disarm();
    CHECK_I(hit, 1);
    n = ring_drain();
    for (i = 0, flips = 0; i < n; i++) {
        const yrt_event* e = &g_ev[i];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        flips++;
        CHECK_I(e->u.u32[9], 3);
        CHECK(!(YSCR_EV_FLAGS_OF(e->u.u16[5]) & YSCR_FLIP_ESTIMATED));
    }
    CHECK_I(flips, 1);

    /* the input bridge's last close: a push that left in the stall lets
     * SDL go down, not kept up to the process's end (wst-03) */
    up = yscr__in.up;
    bridge_reset();
    yscr__in.up = 0;
    yscr__in_up();
    yscr__a_inc(&yscr__in.busy);
    stall_arm(g_vt + 1, stall_push_left);
    rc = yscr__in_close();
    hit = stall_disarm();
    CHECK_I(hit, 1);
    CHECK_I(rc, 1);
    CHECK_I(yscr__in.keep, 0);
    CHECK_I(yscr__in.busy, 0);
    bridge_reset();
    yscr__in.up = up;
}
#endif

/* --------------------------------------------------------- the sync guard */

static int g_unsynced_want;   /* the fires the forced-off cases expect */
static struct { int n_unstable, n_unsynced; uint16_t flags[2048]; uint8_t tier[2048]; } g_sr;

/* n frames by yscr_flip(), or every hold-th frame 3 vblanks later; step:
 * the frame's busy time. Keeps each completed record's flags and tier. */
static void sync_frames(yscr_screen* s, int n, int64_t step, int hold) {
    static yscr_frame f;   /* static: gcc -O3 cannot see begin() fill it */
    int i, k;
    for (i = 0; i < n; i++) {
        if (yscr_begin(s, &f) != YSCR_OK) { fail(__LINE__, "begin"); return; }
        for (k = 0; k < f.n_done; k++) {
            const yscr_record* r = &f.done[k];
            if (r->index < 0 || r->index >= 2048) continue;
            g_sr.flags[r->index] = r->flags;
            g_sr.tier[r->index] = r->tier;
            g_sr.n_unstable += (r->flags & YSCR_FLIP_GRID_UNSTABLE) != 0;
            g_sr.n_unsynced += (r->flags & YSCR_FLIP_UNSYNCED) != 0;
        }
        if (step) busy_until(now_ns() + step);
        if (hold && i % hold == hold - 1) {
            if (yscr_flip_at(s, f.onset + 3 * P_NS, NULL) != YSCR_OK) { fail(__LINE__, "flip_at"); return; }
        } else if (yscr_flip(s) != YSCR_OK) {
            fail(__LINE__, "flip");
            return;
        }
    }
}

static bool open_sync(yscr_screen* s, script* c) {
    yscr_desc d;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = c;
    d.ring = &g_ring;
    d.display_index = 2;
    d.min_tier = 1;
    memset(&g_sr, 0, sizeof g_sr);
    return yscr_open(s, &d);
}

/* A driver that forces vsync off, four ways (script.vsync_off). Each fires
 * the guard once, by the rule its evidence feeds; from that flip on every
 * record is tier 3 and UNSYNCED, and the ring, the describe line and the
 * message say so. */
static void test_sync_forced_off(int mode) {
    static script c;
    yscr_screen s;
    yscr_sync_info si;
    yscr_caps caps;
    char line[1024];
    int fires = g_unsynced_fires, n, j, recs = 0, after = 0;
    int64_t fired;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.native = mode >= 3;
    c.path = YSCR_PATH_INDEPENDENT;
    c.vsync_off = mode;
    ring_reset();
    CHECK(open_sync(&s, &c));
    if (!yscr_is_open(&s)) return;
    yscr_sync_check(&s, &si);
    CHECK_I(si.untimed, 0);
    CHECK_I(si.fired_index, -1);
    CHECK_I(si.message[0], 0);
    sync_frames(&s, mode >= 3 ? 600 : 200, mode >= 3 ? P_NS / 3 : 0, 0);
    yscr_sync_check(&s, &si);
    CHECK_I(si.untimed, 1);
    CHECK_I(g_unsynced_fires - fires, 1);
    g_unsynced_want++;
    CHECK_I(si.rule, mode == 4 ? YSCR_SYNC_RULE_RATE : YSCR_SYNC_RULE_FLIPS);
    if (mode == 1) CHECK(si.no_wait >= 32);
    if (mode == 2) CHECK(si.torn >= 16);   /* then the grid moves with the tears: no_wait */
    if (mode == 3) CHECK(si.same_refresh >= 32);
    if (mode == 4) CHECK(si.same_refresh + si.no_wait + si.torn < 32);   /* the rate alone */
    if (mode == 1) CHECK(si.fired_index < 40);   /* 32 flips after open's own */
    if (mode != 4) CHECK(si.peak >= 32 && si.peak >= si.evidence);
    CHECK(strstr(si.message, "\"Wait for Vertical Refresh: Always off\"") != NULL);
    CHECK(strstr(si.message, "\"Vertical sync: Off\"") != NULL);
    CHECK(strstr(si.message, "\"Vertical Sync: Speed\"") != NULL);
    CHECK(strstr(si.message, "vblank_mode=0") != NULL);
    CHECK(strstr(si.message, "application's choice.") != NULL);   /* not cut short */
    yscr_get_caps(&s, &caps);
    CHECK_I(caps.worst_tier, YSCR_TIER_3);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "WARNING=not-vsynced") != NULL);
    fired = si.fired_index;
    CHECK(fired >= 0 && fired < 1900);
    if (fired >= 0 && fired < 1900) {
        for (j = 0; j < (int)fired; j++) CHECK(!(g_sr.flags[j] & YSCR_FLIP_UNSYNCED));
        for (j = (int)fired; j < (int)fired + 100 && j < (mode >= 3 ? 590 : 190); j++) {
            if (!g_sr.flags[j] || (g_sr.flags[j] & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED))) continue;
            after++;
            CHECK(g_sr.flags[j] & YSCR_FLIP_UNSYNCED);
            CHECK(g_sr.flags[j] & YSCR_FLIP_BELOW_TIER);
            CHECK_I(g_sr.tier[j], YSCR_TIER_3);
        }
    }
    CHECK(after >= 50);
    yscr_close(&s);
    yscr_sync_check(&s, &si);   /* closed: zeroes */
    CHECK_I(si.untimed, 0);
    CHECK_I(si.fired_index, -1);
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_UNSYNCED) continue;
        recs++;
        CHECK_I(e->aux, 2);
        CHECK_I(e->u.u32[0], mode == 4 ? YSCR_SYNC_RULE_RATE : YSCR_SYNC_RULE_FLIPS);
        CHECK_I(e->u.i64[3], fired);
        if (mode == 4) {
            CHECK(e->u.u32[4] >= 64);
            CHECK(e->u.u32[3] > e->u.u32[4] + 8);
        } else {
            CHECK(e->u.u32[1] >= 32);
            CHECK(e->u.u32[2] >= e->u.u32[1]);
        }
    }
    CHECK_I(recs, 1);
}

/* Legitimate paths never fire it, and give it no evidence at all:
 * 0: reported times that stretch after each late frame (later than the
 *    grid by up to 1.2 ms, then back in steps of 3% of a period, off the
 *    grid each time);
 * 1: a composed path with drops, held frames, preemption and missing
 *    statistics;
 * 2: a backend that holds frames to their target, with planned onsets,
 *    skipped presents and a path and depth that flap;
 * 3: vblanks that themselves come later, 10 long refreshes every 32, with
 *    held frames: most times are off the grid, so it follows them (THE
 *    GRID). The case was written for a panel that stretches frames; the
 *    scanout probe of 2026-10-09 found DXGI's times off the grid with the
 *    vblanks steady (test_held_off_grid plays that), so this is a display
 *    whose timing moves, which no measured one did.
 * 4: a timestamp 30% of a period early on one flip in 3 gives evidence
 *    on a third of the flips, and it stays under the threshold, with a
 *    count that loses a vblank every 50 presents, as DXGI's did;
 * 5: two flips in flight with a statistic for 1 present in 3: begin()
 *    estimates a flip before it shows, so the presents run ahead of the
 *    refreshes by up to the frames in flight. */
static void test_sync_legit(int which) {
    static script c;
    static const int64_t stretch_us[16] = { 0, 300, 600, 900, 1200, 1080, 960, 840, 720, 600, 480, 360, 240, 120, 0, 0 };
    int64_t extra = 0;
    yscr_screen s;
    yscr_sync_info si;
    int fires = g_unsynced_fires, i;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    if (which == 0) {
        for (i = 0; i < MAX_ID; i++) {
            c.t_off[i] = stretch_us[i % 16] * 1000;
            c.drop[i] = i % 16 == 0;
        }
    } else if (which == 5) {
        /* two flips in flight on a backend that holds frames to their
         * target, with no statistic for 2 presents in 3: begin() finds 3
         * pending and estimates them, one before it shows */
        c.native = 1;
        c.depth = 2;
        c.path = YSCR_PATH_COMPOSED;
        for (i = 0; i < MAX_ID; i++) c.missing[i] = i % 3 != 0;
    } else if (which == 4) {
        /* one flip in 3 with a time stamped 30% of a period early, a
         * presenter's clock error: evidence on a third of the flips, under
         * the threshold */
        for (i = 0; i < MAX_ID; i++) {
            c.t_off[i] = i % 3 == 0 ? -(int64_t)P_NS * 3 / 10 : 0;
            c.count_off[i] = i / 50;   /* and a count that loses a vblank now and then, as DXGI's */
        }
    } else if (which == 3) {
        /* the vblanks themselves stretch: every 32 refreshes, 10 longer
         * ones (20% of a period longer, then 2% less each), as measured;
         * the grid's count at a present call is then one too high */
        for (i = 0; i < MAX_ID; i++) {
            if (i % 32 >= 1 && i % 32 <= 10) extra += P_NS * (22 - 2 * (i % 32)) / 100;
            c.vb_off[i] = extra;
        }
    } else if (which == 1) {
        c.depth = 2;
        c.path = YSCR_PATH_COMPOSED;
        for (i = 0; i < MAX_ID; i++) {
            c.drop[i] = i % 7 == 3;
            c.missing[i] = i % 13 == 5;
        }
    } else {
        c.native = 1;
        c.depth = 2;
        c.path = YSCR_PATH_COMPOSED;
        c.free_at_flip = 1;
        c.change_id = 200;
        c.depth2 = 1;
        c.path2 = YSCR_PATH_INDEPENDENT;
        c.flap = 50;
        for (i = 0; i < MAX_ID; i++) {
            c.drop[i] = i % 7 == 3;
            c.act[i] = (unsigned char)(i % 17 == 9 ? 1 : i % 3 == 0 ? 4 : 0);
        }
    }
    ring_reset();
    CHECK(open_sync(&s, &c));
    if (!yscr_is_open(&s)) return;
    if (which == 0 || which == 4 || which == 5) {
        sync_frames(&s, 600, 0, 0);
    } else if (which == 3) {
        sync_frames(&s, 600, 0, 4);
    } else {
        for (i = 0; i < 30; i++) {
            c.preempt_next = (i % 3 + 1) * (P_NS / 3);
            sync_frames(&s, 20, P_NS / 4, 5);
        }
    }
    yscr_sync_check(&s, &si);
    CHECK_I(si.untimed, 0);
    CHECK_I(g_unsynced_fires - fires, 0);
    CHECK(si.observed >= (which == 5 ? 150u : 300u));
    if (which == 4) {
        CHECK(si.peak >= 16 && si.peak < 32);
        CHECK(si.torn >= 150);
        yscr_close(&s);
        return;
    }
    CHECK_I(si.peak, 0);
    CHECK_I(si.same_refresh, 0);
    CHECK_I(si.no_wait, 0);
    CHECK_I(si.torn, 0);
    CHECK_I(g_sr.n_unsynced, 0);
    if (which == 0) CHECK(g_sr.n_unstable >= 200);   /* the stretch was seen */
    if (which == 3) CHECK(g_sr.n_unstable >= 100);
    yscr_close(&s);
}

/* ------------------------------------------------------------ abort, panic */

/* One frame; the begin() result. */
static int one_frame(yscr_screen* s, yscr_frame* f) {
    int rc = yscr_begin(s, f);
    if (rc == YSCR_OK) CHECK_I(yscr_flip(s), YSCR_OK);
    return rc;
}

#define SDLK_F4_ 0x4000003Du
#define SDLK_F13_ 0x40000068u

/* The detector, the edge report and its ring record, the reasons. The
 * key feed is the one SDL's event watch and the Windows hook call. */
static void test_abort(void) {
    static script c;
    static yscr_screen s, s2;
    static yscr_frame f;
    yscr_desc d;
    int i, n, found = 0;
    int32_t held = 0;
    int64_t t;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_OVERLAY;
    ring_reset();
    /* an abort from before open is not this screen's */
    yscr_request_abort();
    CHECK(open_scripted(&s, &c, 0, 5));
    if (!yscr_is_open(&s)) return;
    CHECK_I(one_frame(&s, &f), YSCR_OK);
    ring_drain();

    /* Shift+Esc, the default: once, then the loop goes on */
    t = vnow() - 1234;
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_SDL), 0);
    f.index = 77;
    CHECK_I(yscr_begin(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_KEY);
    CHECK_I(f.abort_presses, 1);
    CHECK_I(f.abort_ns, t);
    CHECK_I(f.index, 0);                           /* the rest of f is 0 */
    CHECK(f.last == NULL);
    CHECK_I(yscr_flip(&s), YSCR_ERR_ORDER);    /* no frame begun */
    CHECK_I(one_frame(&s, &f), YSCR_OK);         /* reported once */
    n = ring_drain();
    for (i = 0; i < n; i++)
        if (g_ev[i].source == YRT_SRC_SCREEN && g_ev[i].kind == YSCR_EV_ABORT) {
            found++;
            CHECK_I((int64_t)g_ev[i].t_ns, t);      /* the press, not the report */
            CHECK_I(g_ev[i].aux, 5);
            CHECK_I(g_ev[i].u.u32[0], YSCR_ABORT_KEY);
            CHECK_I(g_ev[i].u.u32[1], YSCR__AB_SDL);
            CHECK_I(g_ev[i].u.u32[2], YSCR_KEY_ESCAPE);
            CHECK_I(g_ev[i].u.u32[3], YSCR_MOD_SHIFT);
            CHECK(g_ev[i].u.i64[2] > t);
        }
    CHECK_I(found, 1);

    /* Esc alone, another key: nothing; extra modifiers: still the combination */
    yscr__abort_key(YSCR_KEY_ESCAPE, 0, vnow(), YSCR__AB_SDL);
    yscr__abort_key('q', YSCR_MOD_SHIFT, vnow() + 100000000, YSCR__AB_SDL);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_CTRL, vnow() + 200000000, YSCR__AB_SDL);
    CHECK_I(one_frame(&s, &f), YSCR_OK);
    vlose(400000000);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT | YSCR_MOD_CTRL, vnow(), YSCR__AB_SDL);
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort_presses, 1);

    /* one press seen by the hook and by SDL (twice: its raw and its message
     * path) is one press; 200 ms later is two */
    vlose(400000000);
    t = vnow();
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 400000, YSCR__AB_SDL);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 11000000, YSCR__AB_SDL);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 200000000, YSCR__AB_SDL);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 200000000 - 5000000, YSCR__AB_HOOK);
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort_presses, 2);
    CHECK_I(f.abort_ns, t);

    /* repeats: a key-down only after an up */
    CHECK_I(yscr__abort_edge(&held, 1), 1);
    CHECK_I(yscr__abort_edge(&held, 1), 0);
    CHECK_I(yscr__abort_edge(&held, 1), 0);
    CHECK_I(yscr__abort_edge(&held, 0), 0);
    CHECK_I(yscr__abort_edge(&held, 1), 1);

    /* every reason, in one report */
    vlose(400000000);
    yscr__abort_push(YSCR_ABORT_CLOSE, YSCR__AB_SDL, 0, 0, vnow());
    yscr__abort_push(YSCR_ABORT_ALT_F4, YSCR__AB_SDL, SDLK_F4_, YSCR_MOD_ALT, vnow());
    yscr__abort_push(YSCR_ABORT_QUIT, YSCR__AB_SDL, 0, 0, vnow());
    yscr_request_abort();
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_CLOSE | YSCR_ABORT_ALT_F4 | YSCR_ABORT_QUIT | YSCR_ABORT_REQUEST);
    CHECK_I(f.abort_presses, 0);
    CHECK_I(one_frame(&s, &f), YSCR_OK);

    /* more than the log holds between two begin()s: the newest are reported */
    for (i = 0; i < YSCR__ABORT_LOG; i++) yscr_request_abort();
    for (i = 0; i < 4; i++) {
        vlose(100000000);
        yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, vnow(), YSCR__AB_SDL);
    }
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_REQUEST | YSCR_ABORT_KEY);
    CHECK_I(f.abort_presses, 4);                   /* the lost 4 are not read twice */
    CHECK_I(one_frame(&s, &f), YSCR_OK);

    /* one combination per process */
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.abort_keys.mods = YSCR_MOD_CTRL;
    memset(&s2, 0, sizeof s2);
    CHECK(!yscr_open(&s2, &d));
    CHECK(strstr(yscr_error(&s2), "abort_keys") != NULL);
    d.abort_keys.mods = YSCR_MOD_SHIFT;          /* the same as the default */
    CHECK(yscr_open(&s2, &d));
    yscr_close(&s2);
    yscr_close(&s);

    /* the key alone, and off */
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = &c;
    d.abort_keys.mods = YSCR_MOD_NONE;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    memset(&s, 0, sizeof s);
    CHECK(yscr_open(&s, &d));
    yscr__abort_key(YSCR_KEY_ESCAPE, 0, vnow(), YSCR__AB_SDL);
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_KEY);
    yscr_close(&s);
    d.abort_keys.mods = 0;
    d.abort_keys.off = true;
    d.abort_keys.key = SDLK_F4_ - 3;               /* F1 */
    memset(&c, 0, sizeof c);
    c.depth = 1;
    memset(&s, 0, sizeof s);
    CHECK(yscr_open(&s, &d));
    vlose(400000000);
    yscr__abort_key(SDLK_F4_ - 3, YSCR_MOD_SHIFT, vnow(), YSCR__AB_SDL);
    CHECK_I(one_frame(&s, &f), YSCR_OK);
    yscr_request_abort();                        /* requests still abort */
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    yscr_close(&s);
    d.abort_keys.off = false;
    d.abort_keys.mods = 0x40;                      /* not a YSCR_MOD_* */
    memset(&s, 0, sizeof s);
    CHECK(!yscr_open(&s, &d));
}

/* An abort on a group: reported on every member, and none begins. */
static void test_abort_group(void) {
    static script c[2];
    static yscr_screen s[2];
    yscr_screen* sp[2];
    static yscr_frame f[2];
    int i;
    memset(c, 0, sizeof c);
    c[0].depth = 1; c[1].depth = 1;
    ring_reset();
    CHECK(open_scripted(&s[0], &c[0], 0, 1));
    CHECK(open_scripted(&s[1], &c[1], 0, 2));
    sp[0] = &s[0]; sp[1] = &s[1];
    for (i = 0; i < 5; i++) {
        CHECK_I(yscr_begin_group(sp, 2, f), YSCR_OK);
        CHECK_I(yscr_flip_group_at(sp, 2, f[0].onset), YSCR_OK);
    }
    yscr_request_abort();
    CHECK_I(yscr_begin_group(sp, 2, f), YSCR_QUIT);
    CHECK_I(f[0].abort, YSCR_ABORT_REQUEST);
    CHECK_I(f[1].abort, YSCR_ABORT_REQUEST);
    CHECK(!s[0].begun && !s[1].begun);
    CHECK_I(yscr_begin_group(sp, 2, f), YSCR_OK);
    CHECK_I(yscr_flip_group_at(sp, 2, f[0].onset), YSCR_OK);
    yscr_close(&s[0]);
    yscr_close(&s[1]);
}

/* The panic rule: 3 presses in 2 s, and no abort reported for 10 s. */
static void test_panic_rule(void) {
    static script c;
    static yscr_screen s;
    static yscr_frame f;
    yscr_desc d;
    int64_t t;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 1));
    yscr__panic_config(3, YRT_S(2), YRT_S(10));
    vlose(20000000000LL);                          /* any earlier report is old */
    /* a hung loop: nothing reports */
    t = vnow();
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 500000000, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 1000000000, YSCR__AB_HOOK), 1);
    /* spread over 2.5 s: not three in the window */
    vlose(20000000000LL);
    t = vnow();
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 1250000000, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 2500000000LL, YSCR__AB_HOOK), 0);
    /* a tool that injects by virtual key (remote desktop, assistive
     * software): each press reported twice, the second 34.2 ms later, the
     * longest gap measured (INPUT). Two presses, not four: no panic. */
    vlose(20000000000LL);
    t = vnow();
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 34200000, YSCR__AB_SDL), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 500000000, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 534200000, YSCR__AB_SDL), 0);
    /* a live loop reports press 1: presses 2 and 3 are aborts, not a panic */
    vlose(20000000000LL);
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);       /* the presses above */
    vlose(20000000000LL);
    t = vnow();
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK), 0);
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    vlose(400000000);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, vnow(), YSCR__AB_HOOK), 0);
    vlose(400000000);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, vnow(), YSCR__AB_HOOK), 0);
    CHECK_I(one_frame(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort_presses, 2);
    /* the loop reported, then hung for longer than the grace */
    vlose(10500000000LL);
    t = vnow();
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 300000000, YSCR__AB_HOOK), 0);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 600000000, YSCR__AB_HOOK), 1);
    /* off without an armed watchdog */
    yscr__panic_config(0, 0, 0);
    vlose(20000000000LL);
    t = vnow();
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t, YSCR__AB_HOOK);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 300000000, YSCR__AB_HOOK);
    CHECK_I(yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, t + 600000000, YSCR__AB_HOOK), 0);
    yscr_close(&s);
    /* refusals at open */
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.panic = true;
    d.abort_keys.off = true;
    memset(&s, 0, sizeof s);
    CHECK(!yscr_open(&s, &d));
    d.abort_keys.off = false;
    d.abort_keys.key = SDLK_F13_;                  /* the hook cannot name it */
    CHECK(!yscr_open(&s, &d));
    d.abort_keys.key = 0;
    d.panic_presses = -1;
    CHECK(!yscr_open(&s, &d));
    d.panic_presses = 0;
    d.panic_grace_ns = -1;                         /* v0.6: ns, int64 */
    CHECK(!yscr_open(&s, &d) && strstr(yscr_error(&s), "panic_grace_ns") != NULL);
    d.panic_grace_ns = YRT_S(10);
    d.panic_window_ns = YRT_S(2);
    CHECK(yscr_open(&s, &d));                    /* SIM: nothing to arm */
    {
        char line[512];
        yscr_describe(&s, line, sizeof line);
        CHECK(strstr(line, "abort=shift+esc panic=n/a") != NULL);
    }
    yscr_close(&s);
}

/* v0.16.0: the macOS panic key, gamma, code risk and raw mouse rules,
 * without a Mac. */
static void test_mac_rules(void) {
    static float t[1024];
    yscr__mac_color c;
    yscr__hid_acc a;
    yscr_mouse_event e;
    int i, n;
    /* the panic key: Esc, F1 to F12, letters and digits by position */
    CHECK_I(yscr__kvk_of(yscr__scancode_us(YSCR_KEY_ESCAPE)), 53);
    CHECK_I(yscr__kvk_of(yscr__scancode_us(0x4000003Au)), 122);   /* F1 */
    CHECK_I(yscr__kvk_of(yscr__scancode_us(0x40000045u)), 111);   /* F12 */
    CHECK_I(yscr__kvk_of(yscr__scancode_us(0x40000041u)), 100);   /* F8 */
    CHECK_I(yscr__kvk_of(yscr__scancode_us(0x40000043u)), 109);   /* F10 */
    CHECK_I(yscr__kvk_of(yscr__scancode_us('a')), 0);
    CHECK_I(yscr__kvk_of(yscr__scancode_us('q')), 12);
    CHECK_I(yscr__kvk_of(yscr__scancode_us('z')), 6);
    CHECK_I(yscr__kvk_of(yscr__scancode_us('1')), 18);
    CHECK_I(yscr__kvk_of(yscr__scancode_us('5')), 23);
    CHECK_I(yscr__kvk_of(yscr__scancode_us('0')), 29);
    CHECK_I(yscr__kvk_of(0), -1);
    CHECK_I(yscr__kvk_of(104), -1);                                /* F13: not a panic key */
    /* every key the panic takes has a code, and no two share one */
    {
        int seen[128];
        uint32_t k;
        memset(seen, 0, sizeof seen);
        for (k = 0; k < 0x40000046u; k = k == 'z' ? 0x4000003Au : k + 1) {
            int v;
            if (!yscr__vk_known(k)) continue;
            v = yscr__kvk_of(yscr__scancode_us(k));
            CHECK(v >= 0 && v < 128);
            if (v >= 0 && v < 128) { CHECK_I(seen[v], 0); seen[v] = 1; }
        }
    }
    CHECK_I(yscr__cg_mods(0x00020000u), YSCR_MOD_SHIFT);
    CHECK_I(yscr__cg_mods(0x00040000u | 0x00100000u), YSCR_MOD_CTRL | YSCR_MOD_GUI);
    CHECK_I(yscr__cg_mods(0x00080000u | 0x100u), YSCR_MOD_ALT);   /* device bits are not modifiers */
    CHECK_I(yscr__cg_mods(0x00010000u), 0);                        /* caps lock */
    /* the transfer table: an 8-bit identity at 256 and 1024 entries */
    for (n = 256; n <= 1024; n += 768) {
        for (i = 0; i < n; i++) t[i] = (float)i / (float)(n - 1);
        CHECK(yscr__table_identity(t, (uint32_t)n));
        t[n / 2] += 1.0f / 255.0f;                                 /* one step off */
        CHECK(!yscr__table_identity(t, (uint32_t)n));
        t[n / 2] -= 1.0f / 255.0f;
        t[n / 2] += 0.4f / 255.0f;                                 /* under half a step: the same at 8 bits */
        CHECK(yscr__table_identity(t, (uint32_t)n));
    }
    for (i = 0; i < 256; i++) t[i] = (float)pow(i / 255.0, 1.0 / 1.8);   /* a gamma curve */
    CHECK(!yscr__table_identity(t, 256));
    CHECK(!yscr__table_identity(t, 1));
    /* the code risk: the M27Q as read (2026-11-05): SDR, untagged, its
     * 1920 x 1080 mode on a 2560 x 1440 panel, identity table */
    memset(&c, 0, sizeof c);
    c.have_screen = 1; c.edr = 1.0; c.edr_potential = 1.0; c.colorspace = YSCR__CS_UNTAGGED;
    c.mode_w = 1920; c.mode_h = 1080; c.native_w = 2560; c.native_h = 1440; c.win_w = 1920; c.win_h = 1080;
    c.gamma_ok = 1;
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_SCALED);
    c.windowed = 1;                                                /* a window: no SCALED, as on Windows */
    CHECK_I(yscr__mac_risk(&c), 0);
    c.windowed = 0;
    c.mode_w = 2560; c.mode_h = 1440; c.win_w = 2560; c.win_h = 1440;
    CHECK_I(yscr__mac_risk(&c), 0);
    c.win_w = 1280; c.win_h = 720;                                 /* the compositor scales the window */
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_SCALED);
    c.win_w = 2560; c.win_h = 1440;
    c.edr_potential = 16.0;                                        /* an XDR panel or an HDR mode */
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_ADVANCED_COLOR);
    c.edr_potential = 1.0; c.edr = 2.0;                            /* EDR shown now */
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_ADVANCED_COLOR);
    c.edr = 1.0; c.wants_edr = 1;
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_ADVANCED_COLOR);
    c.wants_edr = 0; c.colorspace = YSCR__CS_OTHER;                /* matched to the display */
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_ADVANCED_COLOR);
    c.colorspace = YSCR__CS_DISPLAY;                               /* the display's own: not matched */
    CHECK_I(yscr__mac_risk(&c), 0);
    c.gamma_ok = 0;
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_GAMMA);
    c.gamma_ok = 1; c.native_w = c.native_h = 0;                   /* no mode has the native flag */
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_STATE_UNKNOWN);
    c.native_w = 2560; c.native_h = 1440; c.have_screen = 0; c.edr_potential = 16.0;
    CHECK_I(yscr__mac_risk(&c), YSCR_CODE_RISK_STATE_UNKNOWN);    /* not read: unknown, not a guess */
    /* IOHIDValues into reports: the values of one report share (device, time) */
    memset(&a, 0, sizeof a);
    CHECK_I(yscr__hid_add(&a, 7, 1000, 1, 0x30, 3, 1, -127, 127, &e), 0);
    CHECK_I(yscr__hid_add(&a, 7, 1000, 1, 0x31, -2, 1, -127, 127, &e), 0);
    CHECK_I(yscr__hid_add(&a, 7, 1000, 9, 1, 1, 0, 0, 1, &e), 0);
    CHECK_I(yscr__hid_add(&a, 7, 9000, 1, 0x38, -1, 1, -127, 127, &e), 1);   /* a new report closes it */
    CHECK_I(e.t, 1000); CHECK_I(e.device, 7); CHECK_I(e.dx, 3); CHECK_I(e.dy, -2);
    CHECK_I(e.down, YSCR_MOUSE_LEFT); CHECK_I(e.up, 0); CHECK_I(e.wheel, 0);
    CHECK_I(yscr__hid_add(&a, 8, 9000, 9, 3, 1, 0, 0, 1, &e), 1);            /* another mouse at once */
    CHECK_I(e.wheel, -120); CHECK_I(e.device, 7);
    CHECK_I(yscr__hid_flush(&a, &e), 1);
    CHECK_I(e.device, 8); CHECK_I(e.down, YSCR_MOUSE_MIDDLE);
    CHECK_I(yscr__hid_flush(&a, &e), 0);
    /* buttons 2, 4, 5 up; the horizontal wheel; an element it does not use opens nothing */
    CHECK_I(yscr__hid_add(&a, 7, 20000, 0xFF00, 1, 5, 0, 0, 255, &e), 0);
    CHECK_I(yscr__hid_flush(&a, &e), 0);
    yscr__hid_add(&a, 7, 30000, 9, 2, 0, 0, 0, 1, &e);
    yscr__hid_add(&a, 7, 30000, 9, 4, 0, 0, 0, 1, &e);
    yscr__hid_add(&a, 7, 30000, 9, 5, 0, 0, 0, 1, &e);
    yscr__hid_add(&a, 7, 30000, 0x0C, 0x238, 2, 1, -127, 127, &e);
    CHECK_I(yscr__hid_flush(&a, &e), 1);
    CHECK_I(e.up, YSCR_MOUSE_RIGHT | YSCR_MOUSE_X1 | YSCR_MOUSE_X2); CHECK_I(e.hwheel, 240);
    /* an absolute pointer (a tablet): 0..65535 of the logical range */
    yscr__hid_add(&a, 9, 40000, 1, 0x30, 0, 0, 0, 32767, &e);
    yscr__hid_add(&a, 9, 40000, 1, 0x31, 32767, 0, 0, 32767, &e);
    CHECK_I(yscr__hid_flush(&a, &e), 1);
    CHECK_I(e.flags, YSCR_MOUSE_ABSOLUTE); CHECK_I(e.dx, 0); CHECK_I(e.dy, 65535);
    yscr__hid_add(&a, 9, 50000, 1, 0x30, 99999, 0, 0, 32767, &e);   /* past the range: clamped */
    yscr__hid_add(&a, 9, 50000, 1, 0x31, 5, 0, 7, 7, &e);           /* no range: 0 */
    CHECK_I(yscr__hid_flush(&a, &e), 1);
    CHECK_I(e.dx, 65535); CHECK_I(e.dy, 0);
    /* a device's values at their extremes saturate, never wrap */
    yscr__hid_add(&a, 1, 60000, 1, 0x30, INT64_MAX / 4, 1, 0, 0, &e);
    yscr__hid_add(&a, 1, 60000, 1, 0x30, INT64_MAX / 4, 1, 0, 0, &e);
    yscr__hid_add(&a, 1, 60000, 1, 0x38, -1000000, 1, 0, 0, &e);
    CHECK_I(yscr__hid_flush(&a, &e), 1);
    CHECK_I(e.dx, 2147483647); CHECK_I(e.wheel, -32767);
    /* v0.16.1: a value from before the reader's start, or older than its
     * device's newest, is stale; the values of one report share a stamp */
    CHECK(yscr__hid_stale(1000 - 44000000000LL, 1000, 0));
    CHECK(!yscr__hid_stale(1000, 1000, 0));
    CHECK(!yscr__hid_stale(5000, 1000, 0));
    CHECK(!yscr__hid_stale(5000, 1000, 5000));                     /* the same report */
    CHECK(!yscr__hid_stale(9000, 1000, 5000));                     /* the next one */
    CHECK(yscr__hid_stale(4999, 1000, 5000));                      /* out of order */
    CHECK(yscr__hid_empty(1, 0));                                  /* a relative 0 says nothing */
    CHECK(!yscr__hid_empty(1, -1));
    CHECK(!yscr__hid_empty(0, 0));                                 /* an absolute 0 is a position */
    {   /* random values: every report comes out once, none lost */
        uint32_t rng = 12345, closed = 0, opened = 0;
        int64_t tt = 0;
        memset(&a, 0, sizeof a);
        for (i = 0; i < 20000; i++) {
            uint32_t dev, page, usage;
            rng = rng * 1664525u + 1013904223u;
            dev = 1 + (rng >> 30);
            if ((rng >> 8) % 3 == 0) tt += 1000;
            page = (rng >> 12) % 2 ? 1 : 9;
            usage = page == 1 ? 0x30 + (rng >> 16) % 2 : 1 + (rng >> 16) % 5;
            if (!a.have || a.device != dev || a.t != tt) opened++;
            closed += (uint32_t)yscr__hid_add(&a, dev, tt, page, usage, (int64_t)(rng % 255) - 127, page == 1, -127,
                                              127, &e);
        }
        closed += (uint32_t)yscr__hid_flush(&a, &e);
        CHECK_I(closed, opened);
    }
}

/* The icon: each size fills its square, matches the art (FNV-1a of the
 * RGBA, from the previews' script) and has transparent corners. */
static void test_icon(void) {
    static uint8_t px[48 * 48 * 4];
    static const uint32_t fnv[3] = { 0xF62F93D2u, 0xC53A724Fu, 0x4DECB55Bu };
    yscr_screen s;
    yscr_desc d;
    static const uint8_t one[4] = { 1, 2, 3, 255 };
    int k, i;
    for (k = 0; k < 3; k++) {
        int side = yscr__icon_size[k][0];
        uint32_t h = 0x811C9DC5u;
        memset(px, 0xAB, sizeof px);
        CHECK(yscr__icon_decode(k, px, side * 4));
        for (i = 0; i < side * side * 4; i++) { h ^= px[i]; h *= 0x01000193u; }
        CHECK_I(h, fnv[k]);
        CHECK_I(px[3], 0);
        CHECK_I(px[(side * side - 1) * 4 + 3], 0);
    }
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.icon_rgba = one;
    CHECK(!yscr_open(&s, &d));                   /* no size */
    d.icon_w = 1; d.icon_h = 257;
    CHECK(!yscr_open(&s, &d));
    d.icon_h = 1;
    CHECK(yscr_open(&s, &d));                    /* no window: not used */
    yscr_close(&s);
}

/* ------------------------------------------------------- settling at open */

/* v0.5.0 (SETTLE). Opens with the mode and fields given; returns open()'s
 * result. The caller sets g_env (NULL: YSP_SETTLE unset). */
static bool open_settle(yscr_screen* s, script* c, int windowed, int settle, int64_t min_ns, int64_t max_ns) {
    yscr_desc d;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = c;
    d.ring = &g_ring;
    d.windowed = windowed != 0;
    d.settle = settle;
    d.settle_min_ns = min_ns;
    d.settle_max_ns = max_ns;
    return yscr_open(s, &d);
}

/* The YSCR_EV_SETTLE records in g_ev[0..n): their count, and the last. */
static int settle_events(int n, yrt_event* last) {
    int j, k = 0;
    if (last) memset(last, 0, sizeof *last);   /* none found: zeros, not stack bytes */
    for (j = 0; j < n; j++)
        if (g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_SETTLE) {
            k++;
            if (last) *last = g_ev[j];
        }
    return k;
}

static void script_clean(script* c) {
    memset(c, 0, sizeof *c);
    c->depth = 1;
    c->path = YSCR_PATH_OVERLAY;
}

#if YSCR_VERSION_MINOR > 24 || (YSCR_VERSION_MINOR == 24 && YSCR_VERSION_PATCH >= 2)
/* A stall past st_max after the flip that completes the run settles it,
 * and a strict open succeeds (wst-04). A clean open first counts its
 * presents; the stall hits the settle loop's clock read after the one
 * before the last (the first read after that present is flip_at's). */
static void test_settle_stall(void) {
    static script c;
    yscr_screen s;
    int rc, hit, flips;
    g_virtual = 1;
    g_env = NULL;
    script_clean(&c);
    ring_reset();
    CHECK(open_settle(&s, &c, 0, 0, 0, 0));
    if (!yscr_is_open(&s)) { g_env = "off"; return; }
    flips = c.presents;
    yscr_close(&s);
    script_clean(&c);
    ring_reset();
    g_stall_c = &c;
    g_stall_p = flips - 1;
    g_stall_skip = 1;
    g_stall_when = stall_after_present;
    stall_arm(0, stall_past_max);
    rc = open_settle(&s, &c, 0, 0, 0, 0);
    hit = stall_disarm();
    CHECK_I(hit, 1);
    /* The pin: the late look settled the run, one present short of a
     * clean open's. A stall at another read lets the next pass's begin()
     * settle it, with no late look, and wst-04 passes. */
    CHECK_I(c.presents, flips - 1);
    CHECK(rc);
    if (!yscr_is_open(&s)) { g_env = "off"; return; }
    {
        yscr_settle_info si;
        yscr_settle_check(&s, &si);
        CHECK_I(si.result, YSCR_SETTLED);
        CHECK(si.ns > 3000000000LL);
    }
    yscr_close(&s);
    g_env = "off";
}
#endif

/* A clean display settles at once in fullscreen and after the minimum in
 * a window; nothing of open's frames reaches the caller. */
static void test_settle_clean(void) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    static yscr_frame f;
    yrt_event e;
    char line[1024];
    int n, j, flips_in_ring = 0;
    g_env = NULL;
    /* fullscreen, AUTO: strict */
    script_clean(&c);
    ring_reset();
    CHECK(open_settle(&s, &c, 0, 0, 0, 0));
    if (!yscr_is_open(&s)) { g_env = "off"; return; }
    /* v0.5.1: open() returns holding a slot, so the bound back buffer is
     * free for a draw before the first begin() (ygfx_prime) */
    CHECK_I(s.slot_held, 1);
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK_I(si.mode, YSCR_SETTLE_STRICT);
    CHECK_I(si.source, YSCR_SETTLE_SRC_DEFAULT);
    CHECK_I(si.need, 6);
    CHECK(si.run >= 6);
    CHECK_I(si.spread_sd_ns, 0);
    CHECK_I(si.spread_mean_ns, 0);
    CHECK(si.ns < 400000000);                 /* 21 OS times at 250 Hz */
    CHECK(si.flips >= 21 && si.flips < 60);
    CHECK_I(si.max_ns, 3000000000LL);
    CHECK_I(si.min_ns, 0);
    n = ring_drain();
    CHECK_I(settle_events(n, &e), 1);
    CHECK_I(e.u.u16[0], YSCR_SETTLED);
    CHECK_I(e.u.u16[1], YSCR_SETTLE_STRICT);
    CHECK_I(e.u.i64[1], si.ns);
    CHECK_I(e.u.u32[4], (uint32_t)si.flips);
    CHECK_I(e.u.u32[6], 0);
    for (j = 0; j < n; j++) flips_in_ring += g_ev[j].source == YRT_SRC_SCREEN && g_ev[j].kind == YSCR_EV_FLIP;
    CHECK_I(flips_in_ring, 0);                /* open's frames are not records */
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, " settle=") != NULL && strstr(line, " flips)") != NULL);
    CHECK(strstr(line, "WARNING=not-settled") == NULL);
    for (j = 0; j < 4; j++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(f.index, j);
        if (j == 0) CHECK_I(f.n_done, 0);    /* open's last flips stay hidden */
        if (j > 1) CHECK(f.last && f.last->index == j - 1);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    yscr_close(&s);
    /* a window: the 2.5 s minimum, WARN */
    script_clean(&c);
    ring_reset();
    CHECK(open_settle(&s, &c, 1, 0, 0, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK_I(si.mode, YSCR_SETTLE_WARN);
    CHECK(si.ns >= 2500000000LL && si.ns < 2520000000LL);
    CHECK_I(si.max_ns, 4000000000LL);
    yscr_close(&s);
    /* a window with no minimum */
    script_clean(&c);
    CHECK(open_settle(&s, &c, 1, 0, -1, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK(si.ns < 400000000);
    yscr_close(&s);
    /* a window: tier 2 (composed) settles; fullscreen it fails on the tier */
    script_clean(&c);
    c.path = YSCR_PATH_COMPOSED;
    c.depth = 2;
    CHECK(open_settle(&s, &c, 1, 0, -1, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    yscr_close(&s);
    script_clean(&c);
    c.path = YSCR_PATH_COMPOSED;
    c.depth = 2;
    ring_reset();
    CHECK(!open_settle(&s, &c, 0, 0, 0, 0));
    CHECK(strstr(yscr_error(&s), "did not settle in 3.0 s (fullscreen, strict): tier") != NULL);
    CHECK(strstr(yscr_error(&s), "YSP_SETTLE=warn") != NULL);
    CHECK_I(c.closed, 1);
    n = ring_drain();
    CHECK_I(settle_events(n, &e), 1);         /* recorded before the close */
    CHECK_I(e.u.u16[0], YSCR_SETTLE_FAILED);
    CHECK_I(e.u.u16[3], YSCR_SETTLE_C_TIER);
    CHECK(e.u.i64[1] >= 3000000000LL);
    g_env = "off";
}

/* Each condition that keeps the run from settling, at the cap: strict
 * fails open() and names it; WARN opens and says so. */
static void test_settle_fail(int cond) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    char line[1024];
    int k, fires = g_unsynced_fires;
    static const char* const name[11] = {
        "none", "anchor", "statistics", "early", "late", "grid", "tier", "path", "depth", "spread", "unsynced"
    };
    g_env = NULL;
    script_clean(&c);
    switch (cond) {
    case YSCR_SETTLE_C_STATS: for (k = 1; k < MAX_ID; k++) c.missing[k] = (uint8_t)(k % 4 == 0); break;
    case YSCR_SETTLE_C_LATE:  for (k = 1; k < MAX_ID; k++) c.drop[k] = (uint8_t)(k % 4 == 0); break;
    case YSCR_SETTLE_C_GRID:  for (k = 1; k < MAX_ID; k++) c.t_off[k] = k % 3 == 0 ? P_NS * 3 / 10 : 0; break;
    case YSCR_SETTLE_C_PATH:   /* the path flaps every 4 presents */
        c.change_id = 1; c.flap = 4; c.path2 = YSCR_PATH_INDEPENDENT; c.depth2 = 1; break;
    case YSCR_SETTLE_C_SPREAD:   /* vblanks 15 us longer than the mode says: on the grid, mean off */
        for (k = 1; k < MAX_ID; k++) c.vb_off[k] = 15000LL * k;
        break;
    case YSCR_SETTLE_C_UNSYNCED: c.vsync_off = 1; c.path = YSCR_PATH_INDEPENDENT; break;
    default: break;
    }
    ring_reset();
    CHECK(!open_settle(&s, &c, 0, YSCR_SETTLE_STRICT, 0, 0));
    if (!strstr(yscr_error(&s), name[cond])) {
        printf("  settle %s: %s\n", name[cond], yscr_error(&s));
        fail(__LINE__, "the error names the condition");
    }
    if (cond == YSCR_SETTLE_C_UNSYNCED) {
        CHECK_I(g_unsynced_fires - fires, 1);
        g_unsynced_want++;
        fires = g_unsynced_fires;
    }
    /* the same display, WARN: open() succeeds and every report says so */
    CHECK(open_settle(&s, &c, 0, YSCR_SETTLE_WARN, 0, 0));
    if (!yscr_is_open(&s)) { g_env = "off"; return; }
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLE_FAILED);
    CHECK_I(si.condition, (uint32_t)cond);
    CHECK_I(si.mode, YSCR_SETTLE_WARN);
    CHECK_I(si.source, YSCR_SETTLE_SRC_DESC);
    CHECK(si.ns >= 3000000000LL);
    CHECK(strstr(si.message, name[cond]) != NULL);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "settle=FAILED(") != NULL && strstr(line, name[cond]) != NULL);
    CHECK(strstr(line, ",warn:desc)") != NULL);
    CHECK(strstr(line, "WARNING=not-settled") != NULL);
    if (cond == YSCR_SETTLE_C_SPREAD) {
        CHECK(si.spread_mean_ns > 10000 && si.spread_mean_ns < 20000);
        CHECK(strstr(line, "spread,sd=") != NULL);
    }
    yscr_close(&s);
    if (cond == YSCR_SETTLE_C_UNSYNCED) { CHECK_I(g_unsynced_fires - fires, 1); g_unsynced_want++; }
    g_env = "off";
}

/* A run broken late settles later: a window moves from the composed path
 * to an overlay at present 18, after open's black frames had a run. */
static void test_settle_late_change(void) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    g_env = NULL;
    script_clean(&c);
    c.path = YSCR_PATH_COMPOSED;
    c.depth = 2;
    c.change_id = 18;
    c.path2 = YSCR_PATH_OVERLAY;
    c.depth2 = 1;
    CHECK(open_settle(&s, &c, 1, 0, -1, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK(si.flips >= 18 + 6);
    yscr_close(&s);
    g_env = "off";
}

/* YSP_SETTLE overrides desc.settle, every override is in the describe
 * line, and a bad value fails open(). SIM skips. An abort ends settling
 * and stays for the caller's begin(). The fields are checked. */
/* v0.5.1 (FOREGROUND): the outcome reaches the describe line, the
 * settle record and yscr_settle_check(); the mode AUTO applies; a
 * refused foreground does not fail open(); a bad desc.foreground does. */
static bool open_fg(yscr_screen* s, script* c, int windowed, int mode, int fg) {
    yscr_desc d;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = c;
    d.ring = &g_ring;
    d.windowed = windowed != 0;
    d.settle_min_ns = -1;
    d.foreground = mode;
    g_fg = fg;
    return yscr_open(s, &d);
}

static void test_foreground(void) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    yrt_event e;
    char line[1024];
    int n;
    static const struct { int windowed, mode, fg; uint32_t applied; const char* name; } k[] = {
        { 0, YSCR_FOREGROUND_AUTO,  YSCR_FG_REFUSED, YSCR_FOREGROUND_FORCE, "foreground=refused" },
        { 0, YSCR_FOREGROUND_AUTO,  YSCR_FG_FORCED,  YSCR_FOREGROUND_FORCE, "foreground=forced" },
        { 1, YSCR_FOREGROUND_AUTO,  YSCR_FG_REFUSED, YSCR_FOREGROUND_HONOR, "foreground=refused" },
        { 0, YSCR_FOREGROUND_HONOR, YSCR_FG_GRANTED, YSCR_FOREGROUND_HONOR, "foreground=granted" },
        { 1, YSCR_FOREGROUND_FORCE, YSCR_FG_GRANTED, YSCR_FOREGROUND_FORCE, "foreground=granted" },
    };
    int i;
    g_env = NULL;
    /* no window: n/a, and the record's mode is 0 */
    script_clean(&c);
    ring_reset();
    CHECK(open_fg(&s, &c, 0, YSCR_FOREGROUND_AUTO, -1));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK_I(si.foreground, YSCR_FG_NA);
    n = ring_drain();
    CHECK_I(settle_events(n, &e), 1);
    CHECK_I(e.u.u32[8], YSCR_FG_NA);
    CHECK_I(e.u.u32[9], 0);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, " foreground=n/a ") != NULL);
    CHECK(strstr(line, "WARNING=not-foreground") == NULL);
    CHECK(strstr(line, "idle_wake") == NULL);   /* COMPOSITION only */
    yscr_close(&s);
    for (i = 0; i < (int)(sizeof k / sizeof k[0]); i++) {
        script_clean(&c);
        ring_reset();
        CHECK(open_fg(&s, &c, k[i].windowed, k[i].mode, k[i].fg));
        if (!yscr_is_open(&s)) continue;
        yscr_settle_check(&s, &si);
        CHECK_I(si.result, YSCR_SETTLED);            /* refused does not fail open */
        CHECK_I(si.foreground, (uint32_t)k[i].fg);
        n = ring_drain();
        CHECK_I(settle_events(n, &e), 1);
        CHECK_I(e.u.u32[8], (uint32_t)k[i].fg);
        CHECK_I(e.u.u32[9], k[i].applied);
        CHECK(yscr_describe(&s, line, sizeof line) > 0);
        CHECK(strstr(line, k[i].name) != NULL);
        CHECK((strstr(line, " WARNING=not-foreground") != NULL) == (k[i].fg == (int)YSCR_FG_REFUSED));
        yscr_close(&s);
        yscr_settle_check(&s, &si);
        CHECK_I(si.foreground, 0);                   /* closed */
    }
    /* out of range */
    script_clean(&c);
    CHECK(!open_fg(&s, &c, 0, 3, -1));
    CHECK(strstr(yscr_error(&s), "desc.foreground") != NULL);
    CHECK(!open_fg(&s, &c, 0, -1, -1));
    CHECK(strstr(yscr_error(&s), "desc.foreground") != NULL);
    g_fg = -1;
    g_env = "off";
}

static void test_settle_modes(void) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    yscr_desc d;
    static yscr_frame f;
    char line[1024];
    int k;
    script_clean(&c);
    for (k = 1; k < MAX_ID; k++) c.t_off[k] = k % 3 == 0 ? P_NS * 3 / 10 : 0;   /* never settles */
    g_env = "warn";
    CHECK(open_settle(&s, &c, 0, YSCR_SETTLE_STRICT, 0, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLE_FAILED);
    CHECK_I(si.source, YSCR_SETTLE_SRC_ENV);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, ",warn:env)") != NULL);
    yscr_close(&s);
    g_env = "off";
    CHECK(open_settle(&s, &c, 0, YSCR_SETTLE_STRICT, 0, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLE_SKIPPED);
    CHECK(si.ns < 200000000);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "settle=SKIPPED(env YSP_SETTLE=off)") != NULL);
    yscr_close(&s);
    g_env = "on";
    CHECK(!open_settle(&s, &c, 0, 0, 0, 0));
    CHECK(strstr(yscr_error(&s), "YSP_SETTLE must be off, warn or strict") != NULL);
    g_env = NULL;
    CHECK(open_settle(&s, &c, 0, YSCR_SETTLE_OFF, 0, 0));
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "settle=SKIPPED(desc)") != NULL);
    yscr_close(&s);
    /* desc fields */
    CHECK(!open_settle(&s, &c, 0, 4, 0, 0));
    CHECK(!open_settle(&s, &c, 1, 0, 0, 2000000000LL));   /* the window's minimum is above this cap */
    CHECK(strstr(yscr_error(&s), "below the cap") != NULL);
    CHECK(!open_settle(&s, &c, 0, 0, 0, -1));
    CHECK(!open_settle(&s, &c, 0, 0, 0, 61000000000LL));
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = &c;
    d.settle_flips = 65;
    CHECK(!yscr_open(&s, &d));
    /* an abort during settling: open() succeeds, begin() reports it */
    script_clean(&c);
    c.abort_at = 12;
    CHECK(open_settle(&s, &c, 1, 0, 0, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLE_ABORTED);
    CHECK(si.ns < 1000000000LL);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "settle=ABORTED(") != NULL);
    CHECK_I(yscr_begin(&s, &f), YSCR_QUIT);
    CHECK(f.abort & YSCR_ABORT_REQUEST);
    yscr_close(&s);
    /* SIM skips, recorded */
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = P_NS;
    g_virtual = 0;
    CHECK(yscr_open(&s, &d));
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "settle=SKIPPED(sim)") != NULL);
    yscr_close(&s);
    g_virtual = 1;
    g_env = "off";
}

/* desc.on_context (CONTEXT HOOK): once per open, with the screen open,
 * before the first present (the warm-up's). Its time is added to the cap
 * and not to the minimum. */
typedef struct hook_rec {
    int      calls, open_in_hook, settling;
    uint64_t presents;        /* presents before the hook: none          */
    int64_t  lose;            /* virtual ns the hook takes                */
    void*    ctx;
} hook_rec;
static hook_rec g_hook;
static void hook_fn(void* ctx, yscr_screen* s) {
    g_hook.calls++;
    g_hook.ctx = ctx;
    g_hook.open_in_hook = yscr_is_open(s);
    g_hook.settling = s->settling;
    g_hook.presents = s->next_id;
    if (g_hook.lose) vlose(g_hook.lose);
}
static bool open_hooked(yscr_screen* s, script* c, int windowed, int settle, int64_t lose) {
    yscr_desc d;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    memset(&g_hook, 0, sizeof g_hook);
    g_hook.lose = lose;
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_scripted;
    d.presenter_ctx = c;
    d.ring = &g_ring;
    d.windowed = windowed != 0;
    d.settle = settle;
    d.on_context = hook_fn;
    d.on_context_ctx = &g_hook;
    return yscr_open(s, &d);
}

static void test_context_hook(void) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    yscr_desc d;
    char line[1024];
    g_env = NULL;
    /* fullscreen: called once, before the warm-up and settling */
    script_clean(&c);
    CHECK(open_hooked(&s, &c, 0, 0, 0));
    yscr_settle_check(&s, &si);
    CHECK_I(g_hook.calls, 1);
    CHECK(g_hook.ctx == &g_hook);
    CHECK_I(g_hook.open_in_hook, 1);
    CHECK_I(g_hook.settling, 0);
    CHECK_I(g_hook.presents, 0);
    CHECK(si.flips >= 12);                        /* the warm-up's 6, then settling's */
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK_I(si.hook_ns, 0);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, " flips,hook=0.000s)") != NULL);
    yscr_close(&s);
    /* a hook of 2.95 s: the cap moves by its time, so it still settles */
    script_clean(&c);
    CHECK(open_hooked(&s, &c, 0, 0, 2950000000LL));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK_I(si.hook_ns, 2950000000LL);
    CHECK_I(si.max_ns, 3000000000LL + 2950000000LL);
    CHECK(si.ns > 2950000000LL && si.ns < 3400000000LL);
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, ",hook=2.950s)") != NULL);
    yscr_close(&s);
    /* a window: the minimum stays from the open() call */
    script_clean(&c);
    CHECK(open_hooked(&s, &c, 1, 0, 1000000000LL));
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    CHECK(si.ns >= 2500000000LL && si.ns < 2520000000LL);
    CHECK_I(si.max_ns, 4000000000LL + 1000000000LL);
    yscr_close(&s);
    /* settling fails after the hook: the hook ran, the presenter closed */
    script_clean(&c);
    c.path = YSCR_PATH_COMPOSED;
    c.depth = 2;
    CHECK(!open_hooked(&s, &c, 0, 0, 0));
    CHECK_I(g_hook.calls, 1);
    CHECK_I(c.closed, 1);
    /* settling off: called all the same */
    script_clean(&c);
    CHECK(open_hooked(&s, &c, 0, YSCR_SETTLE_OFF, 0));
    CHECK_I(g_hook.calls, 1);
    yscr_close(&s);
    /* an open refused before the context: never called */
    script_clean(&c);
    CHECK(!open_hooked(&s, &c, 0, 4, 0));
    CHECK_I(g_hook.calls, 0);
    CHECK_I(c.opened, 0);
    /* no hook: no token */
    script_clean(&c);
    CHECK(open_settle(&s, &c, 0, 0, 0, 0));
    CHECK(yscr_describe(&s, line, sizeof line) > 0);
    CHECK(strstr(line, "hook=") == NULL);
    yscr_settle_check(&s, &si);
    CHECK_I(si.max_ns, 3000000000LL);
    yscr_close(&s);
    /* SIM: no context, no settling; the hook still runs once */
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    memset(&g_hook, 0, sizeof g_hook);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = P_NS;
    d.on_context = hook_fn;
    g_virtual = 0;
    CHECK(yscr_open(&s, &d));
    CHECK_I(g_hook.calls, 1);
    CHECK(g_hook.ctx == NULL);
    yscr_close(&s);
    g_virtual = 1;
    g_env = "off";
}

/* COMPOSITION in a window reported each flip a second time, as an overlay
 * frame planned for the next vblank: v0.4.4 changed the path and the
 * depth on each (9 to 13 depth changes per open). A stale statistic moves
 * no path; the display settles. */
static void test_stale_statistics(void) {
    static script c;
    yscr_screen s;
    yscr_settle_info si;
    static yscr_frame f;
    yrt_event e;
    int i, n, paths = 0;
    script_clean(&c);
    c.native = 1;
    c.free_at_flip = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    c.dup = 1;
    c.dup_path = YSCR_PATH_OVERLAY;
    ring_reset();
    g_env = NULL;
    CHECK(open_settle(&s, &c, 0, 0, 0, 0));
    if (!yscr_is_open(&s)) { g_env = "off"; return; }
    yscr_settle_check(&s, &si);
    CHECK_I(si.result, YSCR_SETTLED);
    for (i = 0; i < 100; i++) {
        CHECK_I(yscr_begin(&s, &f), YSCR_OK);
        CHECK_I(yscr_flip(&s), YSCR_OK);
    }
    n = ring_drain();
    for (i = 0; i < n; i++) paths += g_ev[i].source == YRT_SRC_SCREEN && g_ev[i].kind == YSCR_EV_PATH;
    CHECK_I(paths, 1);                         /* unknown to independent, at open */
    CHECK_I(depth_events(n, &e), 1);           /* open's */
    CHECK_I(s.depth, 1);
    yscr_close(&s);
    g_env = "off";
}

/* v0.7.0: the web backend's two pure rules, without a browser (BACKENDS,
 * WEB). The presenter itself needs Emscripten and a page. */
static void test_web_rules(void) {
    static yscr__web w;
    const int64_t P = 16666667, T = 1000000000;
    int i;
    /* the shown vblank: c_cb and T are the callback that completed it */
    CHECK_I(yscr__web_shown(10, T, T - 14000000, P), 10);   /* presented in the frame before */
    CHECK_I(yscr__web_shown(10, T, T - 1, P), 10);
    CHECK_I(yscr__web_shown(10, T, T + 1300000, P), 11);    /* the task ran past the vsync */
    CHECK_I(yscr__web_shown(10, T, T + 20000000, P), 12);
    /* settling: 20 steady intervals settle, with the mean as the period */
    memset(&w, 0, sizeof w);
    for (i = 0; i < YSCR__WEB_N; i++) w.iv[i] = P + (i % 2 ? 50000 : -50000);
    w.n_iv = YSCR__WEB_N - 1;
    CHECK(!yscr__web_steady(&w));                           /* too few */
    w.n_iv = YSCR__WEB_N;
    CHECK(yscr__web_steady(&w));
    CHECK(w.period > P - 1000 && w.period < P + 1000);
    CHECK(w.sd_ns > 45000 && w.sd_ns < 55000);
    /* a skipped callback: not settled, and the median is the period */
    w.iv[7] = 2 * P;
    CHECK(!yscr__web_steady(&w));
    CHECK(w.period > P - 60000 && w.period < P + 60000);
    /* spread over the limit (0.5 ms) */
    for (i = 0; i < YSCR__WEB_N; i++) w.iv[i] = P + (i % 2 ? 1000000 : -1000000);
    CHECK(!yscr__web_steady(&w));
}

/* v0.10.0 (WINDOW THREAD): the mode rule, desc.window_thread's check, the
 * window call without a window thread, and a released screen. The thread
 * itself needs SDL and a display: examples/screen/window_thread.c and
 * examples/screen/abort.c run it. */
static int g_wcalls;
static void wcall(void* ctx) { g_wcalls += *(int*)ctx; }

static void test_window_thread(void) {
    static script c, c2;
    static yscr_screen s, s2;
    yscr_screen* sp[2];
    static yscr_frame f, fg[2];
    yscr_desc d;
    const char* e;
    int32_t why;
    int one = 1;
    char line[1024];
    const int32_t A = YSCR_WINDOW_THREAD_AUTO, ON = YSCR_WINDOW_THREAD_ON, OFF = YSCR_WINDOW_THREAD_OFF;

    /* AUTO: on for the native backends where the build has the thread */
    CHECK_I(yscr__wt_decide(A, 1, 1, 0, 0, &why, &e), ON);
    CHECK(e == NULL);
    CHECK_I(why, YSCR__WT_WHY_NONE);
    CHECK_I(yscr__wt_decide(A, 0, 1, 0, 0, &why, &e), OFF);   /* CUSTOM */
    CHECK_I(why, YSCR__WT_WHY_BACKEND);
    CHECK_I(yscr__wt_decide(A, 1, 0, 0, 0, &why, &e), OFF);   /* the web, YRT_NO_THREADS */
    CHECK_I(why, YSCR__WT_WHY_PLATFORM);
    CHECK_I(yscr__wt_decide(A, 1, 1, 0, 1, &why, &e), OFF);   /* SDL video is another thread's */
    CHECK_I(why, YSCR__WT_WHY_SDL);
    CHECK(e == NULL);
    /* AUTO follows the open screens; it cannot put a CUSTOM window on the thread */
    CHECK_I(yscr__wt_decide(A, 1, 1, OFF, 0, &why, &e), OFF);
    CHECK_I(why, YSCR__WT_WHY_PROCESS);
    CHECK_I(yscr__wt_decide(A, 1, 1, ON, 0, &why, &e), ON);
    CHECK_I(why, YSCR__WT_WHY_NONE);
    CHECK_I(yscr__wt_decide(A, 0, 1, ON, 0, &why, &e), 0);
    CHECK(e && strstr(e, "yscr_window_call") != NULL);
    CHECK_I(yscr__wt_decide(A, 0, 1, OFF, 0, &why, &e), OFF);
    CHECK(e == NULL);
    /* ON and OFF: as named, or open() fails */
    CHECK_I(yscr__wt_decide(ON, 0, 1, 0, 0, &why, &e), ON);   /* CUSTOM may ask */
    CHECK_I(why, YSCR__WT_WHY_NAMED);
    CHECK_I(yscr__wt_decide(ON, 1, 0, 0, 0, &why, &e), 0);
    CHECK(e && strstr(e, "YRT_NO_THREADS") != NULL);
    CHECK_I(yscr__wt_decide(ON, 1, 1, OFF, 0, &why, &e), 0);
    CHECK(e && strstr(e, "one mode per process") != NULL);
    CHECK_I(yscr__wt_decide(ON, 1, 1, 0, 1, &why, &e), 0);
    CHECK(e && strstr(e, "main thread") != NULL);
    /* v0.22.0: SDL's video kept up by an earlier close (2): ON names it,
     * AUTO takes the window thread off as for any SDL up elsewhere */
    CHECK_I(yscr__wt_decide(ON, 1, 1, 0, 2, &why, &e), 0);
    CHECK(e && strstr(e, "sdl_kept") != NULL);
    CHECK_I(yscr__wt_decide(A, 1, 1, 0, 2, &why, &e), OFF);
    CHECK_I(why, YSCR__WT_WHY_SDL);
    CHECK_I(yscr__wt_decide(ON, 1, 1, ON, 0, &why, &e), ON);
    CHECK_I(yscr__wt_decide(OFF, 1, 1, 0, 1, &why, &e), OFF);
    CHECK_I(why, YSCR__WT_WHY_NAMED);
    CHECK_I(yscr__wt_decide(OFF, 1, 1, ON, 0, &why, &e), 0);
    CHECK(e && strstr(e, "one mode per process") != NULL);

    /* desc.window_thread is checked on every backend */
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.window_thread = 3;
    memset(&s, 0, sizeof s);
    CHECK(!yscr_open(&s, &d));
    CHECK(strstr(yscr_error(&s), "desc.window_thread") != NULL);
    d.window_thread = -1;
    CHECK(!yscr_open(&s, &d));
    d.window_thread = ON;   /* no window on SIM: nothing to own */
    CHECK(yscr_open(&s, &d));
    yscr_describe(&s, line, sizeof line);
    CHECK(strstr(line, " window_thread=n/a ") != NULL);
    /* the window call runs here without a window thread */
    g_wcalls = 0;
    CHECK_I(yscr_window_call(&s, wcall, &one), YSCR_OK);
    CHECK_I(yscr_window_call(NULL, wcall, &one), YSCR_OK);
    CHECK_I(g_wcalls, 2);
    CHECK_I(yscr_window_call(&s, NULL, NULL), YSCR_ERR_ARG);
    CHECK(strcmp(yscr_error(&s), "ysp_screen: window_call: bad argument") == 0);
    yscr_close(&s);

    /* A released screen (PANIC): the abort that the release pushes, then
     * YSCR_ABORT_PANIC from every begin() until close. A screen whose window
     * the thread does not own reports the abort once, as any abort. */
    memset(&c, 0, sizeof c);
    c.depth = 1;
    memset(&c2, 0, sizeof c2);
    c2.depth = 1;
    ring_reset();
    CHECK(open_scripted(&s, &c, 0, 1));
    CHECK(open_scripted(&s2, &c2, 0, 2));
    CHECK_I(one_frame(&s, &f), YSCR_OK);
    CHECK_I(one_frame(&s2, &f), YSCR_OK);
    s.wt = 1;   /* as if the window thread owned its window */
    vlose(400000000);
    yscr__abort_key(YSCR_KEY_ESCAPE, YSCR_MOD_SHIFT, vnow(), YSCR__AB_HOOK);
    yscr__abort_push(YSCR_ABORT_PANIC, YSCR__AB_HOOK, 0, 0, vnow());
    yscr__a_store(&yscr__released, 1);
    CHECK_I(yscr_begin(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_KEY | YSCR_ABORT_PANIC);
    CHECK_I(f.abort_presses, 1);
    CHECK_I(yscr_begin(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_PANIC);
    CHECK_I(f.abort_presses, 0);
    CHECK_I(f.index, 0);
    CHECK_I(yscr_begin(&s, &f), YSCR_QUIT);
    CHECK_I(f.abort, YSCR_ABORT_PANIC);
    CHECK_I(yscr_flip(&s), YSCR_ERR_ORDER);
    yscr_describe(&s, line, sizeof line);
    CHECK(strstr(line, "WARNING=panic-released") != NULL);
    CHECK_I(yscr_begin(&s2, &f), YSCR_QUIT);                  /* once */
    CHECK_I(f.abort, YSCR_ABORT_KEY | YSCR_ABORT_PANIC);
    CHECK_I(one_frame(&s2, &f), YSCR_OK);
    yscr_describe(&s2, line, sizeof line);
    CHECK(strstr(line, "panic-released") == NULL);
    sp[0] = &s2; sp[1] = &s;   /* the released one last: no member may begin first */
    CHECK_I(yscr_begin_group(sp, 2, fg), YSCR_QUIT);
    CHECK_I(fg[0].abort, 0);
    CHECK_I(fg[1].abort, YSCR_ABORT_PANIC);
    CHECK(!s.begun && !s2.begun);
    s.wt = 0;
    yscr__a_store(&yscr__released, 0);
    CHECK_I(one_frame(&s, &f), YSCR_OK);
    yscr_close(&s);
    yscr_close(&s2);
}

/* v0.10.1 (THE GRID): the grid after a gap. The scripted vblanks move
 * 0.5 ms later during a 30 s gap, as this laptop's moved against a period
 * fitted over 2 s. Without the system's vblank the next 16 to 17 records
 * are GRID_UNSTABLE with the grid's late onset; with it (the seam stands
 * for DWM's last vblank) none is, and each onset is the vblank's time.
 * mode: 0 no system vblank, 1 the true one, 2 one 1.5 ms off (refused),
 * 3 a short gap (0.3 s: not consulted). */
static void test_gap_anchor(int mode) {
    static script c;
    yscr_screen s;
    static yscr_frame f;
    int i, j, n, unstable = 0, checked = 0, asked;
    const int pre = 100, post = 100;
    int64_t gap = mode == 3 ? 300000000LL : 30000000000LL;
    memset(&c, 0, sizeof c);
    c.depth = 1;
    c.path = YSCR_PATH_INDEPENDENT;
    ring_reset();
    g_sysvb_mode = 0;
    CHECK(open_scripted(&s, &c, 0.5, 6));
    if (!yscr_is_open(&s)) return;
    for (i = 0; i < pre; i++) CHECK_I(one_frame(&s, &f), YSCR_OK);
    CHECK_I(yscr_wait_flip(&s, NULL), YSCR_OK);
    /* the gap: no call; the vblanks after it come 0.5 ms later (or 0.03 ms
     * after a short gap, within the 1% that keeps a time on the grid) */
    {
        int64_t k0 = sc_count(&c, now_ns()) + 2;
        for (i = (int)k0; i < MAX_ID; i++) c.vb_off[i] = mode == 3 ? 30000 : 500000;
    }
    vlose(gap);
    g_sysvb_script = &c;
    g_sysvb_mode = mode == 0 ? 0 : mode == 2 ? 2 : 1;
    g_sysvb_asked = 0;
    for (i = 0; i < post; i++) CHECK_I(one_frame(&s, &f), YSCR_OK);
    asked = g_sysvb_asked;
    CHECK_I(yscr_wait_flip(&s, NULL), YSCR_OK);
    if (mode == 1) {
        CHECK_I(s.gap_anchors, 1);
        CHECK_I(s.gap_refused, 0);
        CHECK(s.gap_shift_max >= 490000 && s.gap_shift_max <= 510000);
    } else if (mode == 2) {
        CHECK_I(s.gap_anchors, 0);
        CHECK_I(s.gap_refused, 1);
    } else {
        CHECK_I(s.gap_anchors, 0);
    }
    if (mode == 3) CHECK_I(asked, 0);    /* a short gap: not consulted */
    else if (mode != 0) CHECK(asked >= 1);
    yscr_close(&s);
    g_sysvb_mode = 0;
    g_sysvb_script = NULL;
    n = ring_drain();
    for (j = 0; j < n; j++) {
        const yrt_event* e = &g_ev[j];
        uint32_t idx, flags;
        if (e->source != YRT_SRC_SCREEN || e->kind != YSCR_EV_FLIP) continue;
        idx = e->u.u32[9];
        if ((int)idx < pre) continue;
        flags = YSCR_EV_FLAGS_OF(e->u.u16[5]);
        checked++;
        if (flags & YSCR_FLIP_GRID_UNSTABLE) unstable++;
        else CHECK_I(((int64_t)e->t_ns - c.t0 - (int64_t)c.vb_off[MAX_ID - 1]) % P_NS, 0);   /* on a vblank */
        CHECK_I(e->u.u16[4], 0);   /* no drop */
    }
    CHECK(checked >= post - 2);
    if (mode == 0 || mode == 2) CHECK(unstable >= 16 && unstable <= 17);
    else CHECK_I(unstable, 0);
}

int main(void) {
    yrt_thread_elevate(NULL);
    test_web_rules();
    test_metal_rules();
    test_nsm_rules();
    test_metal_records();
    test_errors();
    test_mode_multiple();
#if YSCR_VERSION_MINOR >= 23
    test_find_display();
#endif
#if defined(YSCR__KNOWN_MAX)
    test_display_ids();
    test_display_ids_fuzz();
    test_utf8_cuts();
#endif
    test_params();
    test_prediction_and_ring();
    test_drop_and_late();
    test_depth();
    test_native_depth(0, 0);
    test_native_depth(1, 0);
    test_native_depth(2, 0);
    test_native_depth(0, 1);
    test_native_depth(1, 1);
    test_native_depth(2, 1);
    test_depth_misses(0, 0);
    test_depth_misses(1, 0);
    test_depth_misses(0, 1);
    test_depth_misses(1, 1);
    test_depth_path_native();
    test_depth_measured();
    test_depth_early(0);
    test_depth_early(1);
    test_depth_early(2);
    test_late_statistics(0);
    test_late_statistics(1);
    test_depth_pin();
    test_one_miss_and_early();
    test_flap_prediction(0);
    test_flap_prediction(1);
    test_done_and_native();
    test_preemption(0);
    test_preemption(1);
    test_triggers();
    test_trigger_fence(0);
    test_trigger_fence(1);
    test_trigger_channels();
    test_trigger_race();
    test_trigger_spec();
    test_codes();
    test_present_hook();
    test_missing();
    test_text_input();
    test_devices();
    test_bridge();
    test_key_double();
    test_raw_mice();
    test_snap_and_hold(1, 0);
    test_snap_and_hold(0, 0);
    test_snap_and_hold(1, YSCR_LEAD_NONE);
    test_snap_and_hold(0, YSCR_LEAD_NONE);
    test_held_off_grid(0);
    test_held_off_grid(400);
    test_phases_and_wait();
    test_group();
    test_unshown_and_tiers();
    test_abort();
    test_abort_group();
    test_panic_rule();
    test_mac_rules();
    test_icon();
    test_sim();
    test_sim_virtual();
    test_subframes();
    test_sync_forced_off(1);
    test_sync_forced_off(2);
    test_sync_forced_off(3);
    test_sync_forced_off(4);
    test_sync_legit(0);
    test_sync_legit(1);
    test_sync_legit(2);
    test_sync_legit(3);
    test_sync_legit(4);
    test_sync_legit(5);
    test_settle_clean();
#if YSCR_VERSION_MINOR > 24 || (YSCR_VERSION_MINOR == 24 && YSCR_VERSION_PATCH >= 2)
    test_settle_stall();
#endif
    test_settle_fail(YSCR_SETTLE_C_STATS);
    test_settle_fail(YSCR_SETTLE_C_LATE);
    test_settle_fail(YSCR_SETTLE_C_GRID);
    test_settle_fail(YSCR_SETTLE_C_PATH);
    test_settle_fail(YSCR_SETTLE_C_SPREAD);
    test_settle_fail(YSCR_SETTLE_C_UNSYNCED);
    test_settle_late_change();
    test_settle_modes();
    test_foreground();
    test_stale_statistics();
    test_context_hook();
    test_window_thread();
    test_gap_anchor(0);
    test_gap_anchor(1);
    test_gap_anchor(2);
    test_gap_anchor(3);
#if YSCR_VERSION_MINOR > 24 || (YSCR_VERSION_MINOR == 24 && YSCR_VERSION_PATCH >= 2)
    test_wait_stall();
#endif
    /* no case but the forced-off ones fired the guard */
    CHECK_I(g_unsynced_fires, g_unsynced_want);
    if (g_failures) {
        fprintf(stderr, "screen_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("screen_test: all checks passed\n");
    return 0;
}
