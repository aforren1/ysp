/* ysp/eye.h: the mouse emulation backend (YEYE_BACKEND_MOUSE). Manual mode
 * on a test clock for exact times: samples at the set rate from a scripted
 * feed, held positions, latency, the detector's events on scripted
 * trajectories, blinks and loss, the clock fit with an offset and a drift,
 * calibration, validation and drift checks, marks, recording and commands,
 * a full feed ring, noise and dropout; then real threads: 1 kHz with two
 * feeders, close during a run, the fit under real scheduling.
 * Self-checking: exit 0 on pass. About 10 s.
 *
 * `test_eye_mouse --measure` adds the numbers docs/eye.md quotes: the
 * backend's cost per sample, a whole reader step's cost per sample, and the
 * reader's CPU at 1000 Hz (10 s). */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <pthread.h>
#include <sys/resource.h>
#include <time.h>
#endif

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)
#define CHECKF(c, ...) do { if (!(c)) { printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); \
                                        printf("\n"); g_fail++; } } while (0)

#if defined(_MSC_VER) && !defined(__clang__)
#define LD64(p) ((int64_t)_InterlockedOr64((volatile __int64*)(p), 0))
#define ST64(p, v) ((void)_InterlockedExchange64((volatile __int64*)(p), (__int64)(v)))
#define LDI(p) ((int)_InterlockedOr((volatile long*)(p), 0))
#define STI(p, v) ((void)_InterlockedExchange((volatile long*)(p), (long)(v)))
#else
#define LD64(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define ST64(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define LDI(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STI(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#endif

static yeye_tracker g_e;
static unsigned char g_ring_mem[YRT_RING_BYTES(16384)];
static yrt_ring g_ring;
static unsigned char g_stream_mem[YEYE_STREAM_BYTES(16384)];
static yeye_stream g_stream;

/* --- the test clock: the helper thread reads it too ------------------------ */

#define T0 ((int64_t)1000000000000LL)   /* 1000 s */
static volatile int64_t g_clock = T0;
static int64_t clk_now(void* ctx) { (void)ctx; return LD64(&g_clock); }
static void clk_set(int64_t t) { ST64(&g_clock, t); }

/* --- the sink and the records --------------------------------------------- */

#define SINK_MAX 65536
static yin_event g_ev[SINK_MAX];
static volatile int g_nev = 0;
static void sink(void* ctx, const yin_event* ev) {
    int n = LDI(&g_nev);
    (void)ctx;
    if (n < SINK_MAX) g_ev[n] = *ev;
    STI(&g_nev, n + 1);
}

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
    while (g_nrec < 16384 && (n = yrt_ring_drain(&g_ring, g_rec + g_nrec, 16384 - g_nrec)) > 0) g_nrec += n;
    if (g_nrec >= 16384) {   /* keep the newest half */
        memmove(g_rec, g_rec + 8192, 8192 * sizeof g_rec[0]);
        g_nrec = 8192;
    }
}
static const yrt_event* find_rec(uint16_t kind, int k) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == kind && k-- == 0) return &g_rec[i];
    return NULL;
}
static int count_rec(uint16_t kind) {
    int i, n = 0;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == kind) n++;
    return n;
}
static int find_text(const char* s) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == YEYE_REC_TEXT && strstr(g_rec[i].u.text, s)) return 1;
    return 0;
}

/* --- samples ------------------------------------------------------------------- */

#define S_MAX 80000
static yeye_sample g_s[S_MAX];
static int g_ns = 0;
static void drain(void) {
    int n;
    while ((n = yeye_stream_read(&g_stream, g_s + (g_ns < S_MAX ? g_ns : 0), g_ns < S_MAX ? S_MAX - g_ns : S_MAX)) > 0)
        g_ns = g_ns < S_MAX ? g_ns + n : n;
}

static void real_sleep_ms(int ms) { (void)yrt_sleep_ns(YRT_MS(ms)); }

static void mdesc(yeye_desc* d, yeye_mouse_desc* m) {
    memset(d, 0, sizeof *d);
    memset(m, 0, sizeof *m);
    yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem);
    d->backend = YEYE_BACKEND_MOUSE;
    d->device = 4;
    d->manual = true;
    d->now = clk_now;
    d->stream = &g_stream;
    d->ring = &g_ring;
    d->sink = sink;
    d->screen_w = 1920;
    d->screen_h = 1080;
    d->no_elevate = true;
    d->mouse = m;
}

/* Open at T0 on the test clock and poll to RUNNING (the connect's helper
 * thread answers in real time; the test clock does not move meanwhile). */
static int open_manual(yeye_desc* d) {
    int i;
    yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem);
    ring_open();
    STI(&g_nev, 0);
    g_ns = 0;
    clk_set(T0);
    if (!yeye_open(&g_e, d)) { printf("open: %s\n", yeye_error(&g_e)); return 0; }
    for (i = 0; i < 5000; i++) {
        if (yeye_poll(&g_e) == YEYE_RUNNING) return 1;
        real_sleep_ms(1);
    }
    return 0;
}

/* Step the clock to t in steps of step_ns, a poll at each. */
static void run_to(int64_t t, int64_t step_ns) {
    int64_t c = clk_now(NULL);
    while (c < t) {
        c = c + step_ns < t ? c + step_ns : t;
        clk_set(c);
        (void)yeye_poll(&g_e);
        drain();
        ring_drain();
    }
}

static const yeye_sample* sample_at(int64_t t) {
    int i;
    for (i = 0; i < g_ns; i++)
        if (g_s[i].t == t) return &g_s[i];
    return NULL;
}

static const yin_event* find_ev(uint32_t control, int type, int k) {
    int i, n = LDI(&g_nev);
    for (i = 0; i < n && i < SINK_MAX; i++)
        if (g_ev[i].control == control && g_ev[i].type == type && k-- == 0) return &g_ev[i];
    return NULL;
}
static int count_ev(uint32_t control, int type) {
    int i, n = LDI(&g_nev), k = 0;
    for (i = 0; i < n && i < SINK_MAX; i++)
        if (g_ev[i].control == control && g_ev[i].type == type) k++;
    return k;
}

/* --- desc and feed checks ---------------------------------------------------- */

static void test_args(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_info info;
    yin_source src;
    float nan_ = NAN;
    mdesc(&d, &m);
    m.rate_hz = 3000;
    CHECK(!yeye_open(&g_e, &d) && strstr(yeye_error(&g_e), "rate_hz"));
    mdesc(&d, &m);
    m.eyes = 4;
    CHECK(!yeye_open(&g_e, &d) && strstr(yeye_error(&g_e), "eyes"));
    mdesc(&d, &m);
    m.dropout = 1.5f;
    CHECK(!yeye_open(&g_e, &d) && strstr(yeye_error(&g_e), "dropout"));
    mdesc(&d, &m);
    m.latency_ns = YRT_S(2);
    CHECK(!yeye_open(&g_e, &d) && strstr(yeye_error(&g_e), "latency_ns"));
    mdesc(&d, &m);
    m.drift_ppm = 2000.0;
    CHECK(!yeye_open(&g_e, &d) && strstr(yeye_error(&g_e), "drift_ppm"));
    mdesc(&d, &m);
    m.noise_px = nan_;
    CHECK(!yeye_open(&g_e, &d) && strstr(yeye_error(&g_e), "noise_px"));
    CHECK(yeye_mouse_feed(&g_e, 1, 1, 0, 0) == YEYE_ERR_STATE);   /* not open */
    CHECK(strcmp(yeye_backend_name(YEYE_BACKEND_MOUSE), "mouse") == 0);

    /* defaults: desc.mouse NULL */
    mdesc(&d, &m);
    d.mouse = NULL;
    CHECK(open_manual(&d));
    yeye_info_get(&g_e, &info);
    CHECK(info.backend == YEYE_BACKEND_MOUSE && info.rate_hz == 1000 && info.eyes == (int)YIN_EYE_BOTH);
    CHECK(info.units == YEYE_UNITS_SCREEN_PX && info.pupil_unit == YEYE_PUPIL_MM && info.calibration && !info.dummy);
    CHECK(strstr(info.model, "mouse") != NULL);
    src = yeye_source(&g_e);
    CHECK(src.tier == YIN_TIER_SIM && strstr(src.note, "mouse"));
    CHECK(yeye_mouse_feed(&g_e, nan_, 1, 0, 0) == YEYE_ERR_ARG);
    CHECK(yeye_mouse_feed(&g_e, 1, (float)HUGE_VAL, 0, 0) == YEYE_ERR_ARG);
    CHECK(yeye_mouse_feed(&g_e, 1, 1, -1, 0) == YEYE_ERR_ARG);
    CHECK(yeye_mouse_feed(&g_e, 1, 1, 0, 4) == YEYE_ERR_ARG);
    CHECK(yeye_mouse_feed(&g_e, nan_, nan_, 0, YEYE_FEED_BLINK) == YEYE_OK);   /* no position needed */
    CHECK(yeye_mouse_feed(&g_e, 1, 1, 0, 0) == YEYE_OK);
    CHECK(yeye_file_open(&g_e, "a.edf", 0) == YEYE_ERR_NA);
    CHECK(yeye_file_close(&g_e, 0) == YEYE_ERR_NA);
    CHECK(yeye_file_receive(&g_e, "", "x.edf", YRT_S(1)) == YEYE_ERR_NA);
    yeye_close(&g_e);
    CHECK(yeye_mouse_feed(&g_e, 1, 1, 0, 0) == YEYE_ERR_STATE);

    /* another backend: not applicable (Core, manual, never polled) */
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_PUPIL_CORE;
    d.device = 1;
    d.manual = true;
    d.port = 1;
    CHECK(yeye_open(&g_e, &d));
    CHECK(yeye_mouse_feed(&g_e, 1, 1, 0, 0) == YEYE_ERR_NA);
    yeye_close(&g_e);
}

/* --- samples, rate, hold, latency ------------------------------------------------ */

static void test_samples(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_stats st;
    const yeye_sample* s;
    int i, ok;
    mdesc(&d, &m);
    m.clock_offset_ns = YRT_S(5);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 100, 200, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(500) + YRT_US(500), YRT_US(500));
    CHECK(yeye_mouse_feed(&g_e, 300, 400, T0 + YRT_MS(500) + YRT_US(250), 0) == YEYE_OK);
    run_to(T0 + YRT_S(1), YRT_US(500));
    CHECKF(g_ns == 1001, "%d samples in 1 s at 1000 Hz", g_ns);
    ok = 1;
    for (i = 0; i < g_ns; i++) {
        const yeye_sample* q = &g_s[i];
        int64_t want = T0 + (int64_t)i * YRT_MS(1);
        float wx = q->t <= T0 + YRT_MS(500) ? 100.0f : 300.0f, wy = q->t <= T0 + YRT_MS(500) ? 200.0f : 400.0f;
        if (q->t != want || q->dev_ns != want + YRT_S(5) || q->seq != (uint32_t)(i + 1) || q->x[0] != wx ||
            q->x[1] != wx || q->y[0] != wy ||
            q->flags != (YEYE_LEFT | YEYE_RIGHT) || q->pupil[0] != 4.0f || q->ppd_x != 36.0f || q->q[0] == q->q[0]) {
            if (ok) printf("  sample %d: t %lld dev %lld x %g y %g flags %u\n", i, (long long)(q->t - T0),
                           (long long)(q->dev_ns - T0), q->x[0], q->y[0], q->flags);
            ok = 0;
        }
    }
    CHECK(ok);
    yeye_stats_get(&g_e, &st);
    CHECK(st.bracket.ready && st.bracket.rejected == 0 && st.clamped == 0 && st.dropped == 0);
    CHECK(st.latency_ns >= 0 && st.latency_ns < YRT_US(500));
    yeye_close(&g_e);

    /* 300 Hz: a period of 3333333.3 ns, each sample within 1 ns of k / 300 s */
    mdesc(&d, &m);
    m.rate_hz = 300;
    m.eyes = YEYE_LEFT;
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 10, 20, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_S(1), YRT_US(500));
    CHECKF(g_ns == 301, "%d samples in 1 s at 300 Hz", g_ns);
    ok = 1;
    for (i = 0; i < g_ns; i++)
        if (g_s[i].t != T0 + (int64_t)i * 1000000000LL / 300 || g_s[i].flags != YEYE_LEFT || g_s[i].x[1] == g_s[i].x[1])
            ok = 0;
    CHECK(ok);
    CHECK(count_ev(YIN_EYE_FIXATION, YIN_PRESS) == 1 && find_ev(YIN_EYE_FIXATION, YIN_PRESS, 0)->code == YIN_EYE_LEFT);
    yeye_close(&g_e);

    /* latency: a sample leaves 50 ms after its time, its position the one at
     * its time */
    mdesc(&d, &m);
    m.latency_ns = YRT_MS(50);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 100, 100, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(500) + YRT_US(500), YRT_US(500));
    CHECKF(g_ns == 451, "%d samples by 500.5 ms with 50 ms latency", g_ns);
    CHECK(yeye_mouse_feed(&g_e, 300, 300, T0 + YRT_MS(500) + YRT_US(250), 0) == YEYE_OK);
    run_to(T0 + YRT_S(1), YRT_US(500));
    s = sample_at(T0 + YRT_MS(500));
    CHECK(s && s->x[0] == 100.0f);
    s = sample_at(T0 + YRT_MS(501));
    CHECK(s && s->x[0] == 300.0f);
    yeye_stats_get(&g_e, &st);
    CHECKF(st.latency_ns >= YRT_MS(50) && st.latency_ns < YRT_MS(50) + YRT_US(500), "latency %lld",
           (long long)st.latency_ns);
    yeye_close(&g_e);

    /* before the first feed: tracked, not valid; the first feed's PROXIMITY */
    mdesc(&d, &m);
    CHECK(open_manual(&d));
    run_to(T0 + YRT_MS(10), YRT_US(500));
    CHECK(g_ns == 11 && g_s[0].flags == 0 && g_s[0].x[0] != g_s[0].x[0]);
    /* now: T0 + 10 ms, whose sample has left: the next one has it */
    CHECK(yeye_mouse_feed(&g_e, 5, 5, 0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(20), YRT_US(500));
    s = sample_at(T0 + YRT_MS(10));
    CHECK(s && s->flags == 0);
    s = sample_at(T0 + YRT_MS(11));
    CHECK(s && s->flags == (YEYE_LEFT | YEYE_RIGHT));
    CHECK(count_ev(YIN_EYE_GAZE, YIN_PROXIMITY) == 2 && find_ev(YIN_EYE_GAZE, YIN_PROXIMITY, 0)->t == T0 + YRT_MS(11));
    /* a feed time ahead of now is taken as now, so it holds nothing back */
    CHECK(yeye_mouse_feed(&g_e, 7, 7, T0 + YRT_S(100), 0) == YEYE_OK);
    run_to(T0 + YRT_MS(22), YRT_US(500));
    s = sample_at(T0 + YRT_MS(21));
    CHECK(s && s->x[0] == 7.0f);
    yeye_close(&g_e);
}

/* --- the detector -------------------------------------------------------------------- */

static int ev_is(const yin_event* e, int64_t t, float x, float y) {
    return e && e->t == t && fabsf(e->x - x) < 1e-3f && fabsf(e->y - y) < 1e-3f && e->code == YIN_EYE_BOTH &&
           e->kind == YIN_KIND_EYE && e->device == 4;
}

static void test_detector(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    const yin_event* e;
    int i;
    /* a step of 500 px at 300.25 ms: 25000 px/s over the 20-sample window */
    mdesc(&d, &m);
    m.clock_offset_ns = -YRT_S(3);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 500, 500, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(300) + YRT_US(500), YRT_US(500));
    CHECK(yeye_mouse_feed(&g_e, 1000, 500, T0 + YRT_MS(300) + YRT_US(250), 0) == YEYE_OK);
    run_to(T0 + YRT_MS(600), YRT_US(500));
    CHECK(count_ev(YIN_EYE_FIXATION, YIN_PRESS) == 2 && count_ev(YIN_EYE_FIXATION, YIN_RELEASE) == 1);
    CHECK(count_ev(YIN_EYE_SACCADE, YIN_PRESS) == 1 && count_ev(YIN_EYE_SACCADE, YIN_RELEASE) == 1);
    CHECK(ev_is(find_ev(YIN_EYE_FIXATION, YIN_PRESS, 0), T0, 500, 500));
    CHECK(ev_is(find_ev(YIN_EYE_FIXATION, YIN_RELEASE, 0), T0 + YRT_MS(300), 500, 500));
    CHECK(ev_is(find_ev(YIN_EYE_SACCADE, YIN_PRESS, 0), T0 + YRT_MS(301), 500, 500));
    e = find_ev(YIN_EYE_SACCADE, YIN_RELEASE, 0);
    CHECK(ev_is(e, T0 + YRT_MS(320), 1000, 500));
    CHECKF(e && fabsf(e->value - 25000.0f / 36.0f) < 0.01f, "peak %g deg/s", e ? e->value : -1.0f);
    CHECK(ev_is(find_ev(YIN_EYE_FIXATION, YIN_PRESS, 1), T0 + YRT_MS(321), 1000, 500));
    e = find_ev(YIN_EYE_FIXATION, YIN_PRESS, 0);
    CHECK(e && e->value == 4.0f && (e->flags & YIN_DEVTICKS) && e->ticks == (uint32_t)((T0 - YRT_S(3)) / 1000));
    yeye_close(&g_e);

    /* at the threshold: 1080 px/s is 21.6 px over 20 ms; 21 px is under, 22
     * over */
    for (i = 0; i < 2; i++) {
        mdesc(&d, &m);
        CHECK(open_manual(&d));
        CHECK(yeye_mouse_feed(&g_e, 100, 100, T0, 0) == YEYE_OK);
        run_to(T0 + YRT_MS(100) + YRT_US(500), YRT_US(500));
        CHECK(yeye_mouse_feed(&g_e, i ? 122.0f : 121.0f, 100, T0 + YRT_MS(100) + YRT_US(250), 0) == YEYE_OK);
        run_to(T0 + YRT_MS(300), YRT_US(500));
        CHECKF(count_ev(YIN_EYE_SACCADE, YIN_PRESS) == i, "step %d px: %d saccades", i ? 22 : 21,
               count_ev(YIN_EYE_SACCADE, YIN_PRESS));
        yeye_close(&g_e);
    }

    /* a drag at 200 px/s from a 125 Hz mouse (1.6 px each 8 ms): no saccade
     * over the 20 ms window; over a 1 ms window each step is 1600 px/s */
    for (i = 0; i < 2; i++) {
        int k;
        mdesc(&d, &m);
        if (i) m.vel_window_ns = YRT_MS(1);
        CHECK(open_manual(&d));
        for (k = 0; k < 125; k++) {
            run_to(T0 + (int64_t)k * YRT_MS(8) + YRT_US(1), YRT_US(500));
            CHECK(yeye_mouse_feed(&g_e, 100.0f + 1.6f * (float)k, 100, T0 + (int64_t)k * YRT_MS(8), 0) == YEYE_OK);
        }
        run_to(T0 + YRT_S(1) + YRT_MS(50), YRT_US(500));
        if (i == 0) CHECKF(count_ev(YIN_EYE_SACCADE, YIN_PRESS) == 0, "%d saccades", count_ev(YIN_EYE_SACCADE, YIN_PRESS));
        else CHECKF(count_ev(YIN_EYE_SACCADE, YIN_PRESS) >= 100, "%d saccades", count_ev(YIN_EYE_SACCADE, YIN_PRESS));
        yeye_close(&g_e);
    }
}

/* --- blinks and loss ------------------------------------------------------------- */

static void test_blink(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    const yin_event* e;
    int lost, i, bad = 0;
    for (lost = 0; lost < 2; lost++) {
        mdesc(&d, &m);
        CHECK(open_manual(&d));
        CHECK(yeye_mouse_feed(&g_e, 640, 480, T0, 0) == YEYE_OK);
        run_to(T0 + YRT_MS(200) + YRT_US(500), YRT_US(500));
        CHECK(yeye_mouse_feed(&g_e, 640, 480, T0 + YRT_MS(200) + YRT_US(250), lost ? YEYE_FEED_LOST : YEYE_FEED_BLINK) ==
              YEYE_OK);
        run_to(T0 + YRT_MS(400) + YRT_US(500), YRT_US(500));
        CHECK(yeye_mouse_feed(&g_e, 700, 480, T0 + YRT_MS(400) + YRT_US(250), 0) == YEYE_OK);
        run_to(T0 + YRT_MS(600), YRT_US(500));
        for (i = 0; i < g_ns; i++) {
            int in = g_s[i].t > T0 + YRT_MS(200) && g_s[i].t <= T0 + YRT_MS(400);
            if ((in && g_s[i].flags != 0) || (!in && g_s[i].flags != (YEYE_LEFT | YEYE_RIGHT))) bad++;
        }
        CHECK(bad == 0 && g_ns == 601);
        CHECK(ev_is(find_ev(YIN_EYE_FIXATION, YIN_RELEASE, 0), T0 + YRT_MS(200), 640, 480));
        CHECK(ev_is(find_ev(YIN_EYE_FIXATION, YIN_PRESS, 1), T0 + YRT_MS(401), 700, 480));
        if (!lost) {
            e = find_ev(YIN_EYE_BLINK, YIN_PRESS, 0);
            CHECK(e && e->t == T0 + YRT_MS(201) && e->x != e->x && e->code == YIN_EYE_BOTH);
            e = find_ev(YIN_EYE_BLINK, YIN_RELEASE, 0);
            CHECK(e && e->t == T0 + YRT_MS(400));
        } else {
            CHECK(count_ev(YIN_EYE_BLINK, YIN_PRESS) == 0 && count_ev(YIN_EYE_BLINK, YIN_RELEASE) == 0);
        }
        /* PROXIMITY per eye: off at the first invalid sample, on at the first
         * valid one */
        CHECK(count_ev(YIN_EYE_GAZE, YIN_PROXIMITY) == 4);
        e = find_ev(YIN_EYE_GAZE, YIN_PROXIMITY, 0);
        CHECK(e && e->t == T0 + YRT_MS(201) && e->value == 0.0f);
        e = find_ev(YIN_EYE_GAZE, YIN_PROXIMITY, 3);
        CHECK(e && e->t == T0 + YRT_MS(401) && e->value == 1.0f);
        yeye_close(&g_e);
    }
    /* a blink that ends in a loss: its end is its last blink sample */
    mdesc(&d, &m);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 640, 480, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(100) + YRT_US(500), YRT_US(500));
    CHECK(yeye_mouse_feed(&g_e, 0, 0, T0 + YRT_MS(100) + YRT_US(250), YEYE_FEED_BLINK) == YEYE_OK);
    run_to(T0 + YRT_MS(150) + YRT_US(500), YRT_US(500));
    CHECK(yeye_mouse_feed(&g_e, 0, 0, T0 + YRT_MS(150) + YRT_US(250), YEYE_FEED_LOST) == YEYE_OK);
    run_to(T0 + YRT_MS(200), YRT_US(500));
    e = find_ev(YIN_EYE_BLINK, YIN_RELEASE, 0);
    CHECK(e && e->t == T0 + YRT_MS(150));
    yeye_close(&g_e);
}

/* --- the clock fit with an offset and a drift ------------------------------------ */

static double g_fit_err_ns = 0.0, g_fit_err_early_ns = 0.0, g_fit_ppm = 0.0;

static void test_drift(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_stats st;
    int i, n_late = 0;
    double worst = 0.0, worst_early = 0.0;
    const double ppm = 100.0;
    mdesc(&d, &m);
    m.clock_offset_ns = -YRT_S(900);   /* a device clock that started 100 s before T0 */
    m.drift_ppm = ppm;
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 1, 1, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_S(30), YRT_US(500));
    yeye_stats_get(&g_e, &st);
    CHECKF(g_ns > 29900, "%d samples", g_ns);
    for (i = 0; i < g_ns; i++) {
        /* the truth: the ysp_rt time at which the device clock read dev_ns */
        double u = (double)(g_s[i].dev_ns + YRT_S(900) - T0) / (1.0 + ppm * 1e-6);
        double err = (double)(g_s[i].t - T0) - u;
        if (g_s[i].t - T0 >= YRT_S(10)) { if (fabs(err) > worst) worst = fabs(err); n_late++; }
        else if (fabs(err) > worst_early) worst_early = fabs(err);
    }
    g_fit_err_ns = worst;
    g_fit_err_early_ns = worst_early;
    g_fit_ppm = st.bracket.ppm;
    CHECKF(n_late > 19000 && worst < 50.0, "after 10 s: %d samples, worst %.1f ns", n_late, worst);
    CHECKF(worst_early < 5000.0, "first 10 s: worst %.1f ns", worst_early);
    /* the fitted tick: 1 / (1 + 100e-6) ns per device ns */
    CHECKF(fabs(st.bracket.ppm - (1.0 / (1.0 + ppm * 1e-6) - 1.0) * 1e6) < 0.05, "ppm %.4f", st.bracket.ppm);
    CHECK(st.bracket.slope && st.bracket.rejected == 0 && st.bracket.pairs > 900 && st.bracket.epoch == 0);
    /* each sample leaves at its own time (a poll every 500 us), not later as
     * the drift adds up */
    CHECKF(st.latency_max_ns < YRT_MS(1), "latency max %lld ns", (long long)st.latency_max_ns);
    CHECK(count_rec(YEYE_REC_CLOCKS) >= 25);
    /* yeye_map_time() of a device time the test computes */
    {
        int64_t dev = (int64_t)T0 - YRT_S(900) + (int64_t)llround(29.0e9 * (1.0 + ppm * 1e-6));
        int64_t t = yeye_map_time(&g_e, dev);
        CHECKF(llabs(t - (T0 + YRT_S(29))) < 50, "map_time %lld", (long long)(t - T0 - YRT_S(29)));
    }
    yeye_close(&g_e);
}

/* --- calibration --------------------------------------------------------------------- */

/* Run a procedure: each new target, the mouse goes there (plus aim) and stays
 * 150 ms, then accept; poll until RESULT or an end. */
static int run_cal(int what, float x, float y, float aim_x, float aim_y, int blink_at, yeye_cal* out, int* targets) {
    uint32_t seen = 0;
    int n = 0, guard;
    yeye_cal c;
    CHECK(yeye_cal_start(&g_e, what, x, y) == YEYE_OK);
    for (guard = 0; guard < 400; guard++) {
        run_to(clk_now(NULL) + YRT_MS(1), YRT_US(500));
        CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK);
        if (c.state == YEYE_CAL_RESULT || c.state == YEYE_CAL_DONE || c.state == YEYE_CAL_FAILED ||
            c.state == YEYE_CAL_ABORTED)
            break;
        if (c.visible && c.target_seq != seen) {
            seen = c.target_seq;
            n++;
            CHECK(yeye_mouse_feed(&g_e, c.x + aim_x, c.y + aim_y, 0, n == blink_at ? YEYE_FEED_BLINK : 0) == YEYE_OK);
            run_to(clk_now(NULL) + YRT_MS(150), YRT_US(500));
            CHECK(yeye_cal_accept(&g_e) == YEYE_OK);
        }
    }
    *out = c;
    *targets = n;
    return c.state;
}

static void finish_cal(int keep) {
    yeye_cal c;
    if (keep) CHECK(yeye_cal_accept(&g_e) == YEYE_OK);
    else CHECK(yeye_cal_stop(&g_e) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK);
    CHECKF(c.state == (keep ? YEYE_CAL_DONE : YEYE_CAL_ABORTED), "state %d", c.state);
}

static float newest_x(void) {
    yeye_sample s;
    run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
    return yeye_newest(&g_e, &s) && (s.flags & YEYE_LEFT) ? s.x[0] : NAN;
}

/* The gaze's x with the mouse at (fx, 540) from now. */
static float gaze_x(float fx) {
    CHECK(yeye_mouse_feed(&g_e, fx, 540, 0, 0) == YEYE_OK);
    return newest_x();
}

static void test_cal(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_cal c;
    int n, st;
    mdesc(&d, &m);
    m.offset_x = 36.0f;   /* 1 degree right */
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 960, 540, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(10), YRT_US(500));
    CHECK(gaze_x(960) == 996.0f);

    /* a validation before any calibration: 1 degree mean and max: poor */
    st = run_cal(YEYE_CAL_VALIDATE, 0, 0, 0, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && n == 9 && c.result == 1 && fabsf(c.err_mean - 1.0f) < 1e-4f &&
           fabsf(c.err_max - 1.0f) < 1e-4f, "state %d targets %d result %d err %g %g", st, n, c.result, c.err_mean,
           c.err_max);
    CHECK(strstr(c.message, "ERROR 1.00 avg. 1.00 max") != NULL);
    finish_cal(0);
    CHECK(gaze_x(960) == 996.0f);

    /* a calibration: the offset found, nothing left; applied when kept */
    st = run_cal(YEYE_CAL_CALIBRATE, 0, 0, 0, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && n == 9 && c.result == 0 && c.err_mean < 1e-4f && c.err_max < 1e-4f,
           "state %d targets %d result %d err %g %g", st, n, c.result, c.err_mean, c.err_max);
    CHECK(strstr(c.message, "OFFSET 36.0,0.0") != NULL);
    CHECK(gaze_x(960) == 996.0f);   /* RESULT: not yet in use */
    finish_cal(1);
    CHECK(gaze_x(960) == 960.0f);

    /* the nine targets: the center first, then top, bottom, left, right */
    {
        int k, at = 0;
        float tx[9];
        uint32_t seen = 0;
        CHECK(yeye_cal_start(&g_e, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
        for (k = 0; k < 400 && at < 9; k++) {
            run_to(clk_now(NULL) + YRT_MS(1), YRT_US(500));
            CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK);
            if (c.visible && c.target_seq != seen) {
                seen = c.target_seq;
                tx[at++] = c.x;
                if (at == 1) CHECK(c.x == 960.0f && c.y == 540.0f);
                if (at == 2) CHECK(c.x == 960.0f && c.y == (float)lroundf(1080.0f * (0.5f - 0.415f)));
                if (at == 4) CHECK(c.x == (float)lroundf(1920.0f * (0.5f - 0.44f)) && c.y == 540.0f);
                CHECK(yeye_mouse_feed(&g_e, c.x, c.y, 0, 0) == YEYE_OK);
                run_to(clk_now(NULL) + YRT_MS(150), YRT_US(500));
                CHECK(yeye_cal_accept(&g_e) == YEYE_OK);
            }
        }
        CHECK(at == 9 && tx[8] == (float)lroundf(1920.0f * 0.94f));
        run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
        CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.state == YEYE_CAL_RESULT && c.err_mean < 1e-4f);
        finish_cal(1);
    }

    /* a drift check at (960, 540) with the mouse 10 px right: 0.28 degree */
    st = run_cal(YEYE_CAL_DRIFT, 960, 540, 10, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && n == 1 && c.result == 0 && fabsf(c.err_mean - 10.0f / 36.0f) < 1e-4f &&
           c.err_max != c.err_max, "state %d targets %d err %g", st, n, c.err_mean);
    CHECK(strstr(c.message, "OFFSET 0.28 deg.") != NULL);
    finish_cal(1);
    CHECK(gaze_x(960) == 950.0f);

    /* a blink at the third target: no gaze, FAILED */
    st = run_cal(YEYE_CAL_CALIBRATE, 0, 0, 0, 0, 3, &c, &n);
    CHECKF(st == YEYE_CAL_FAILED && c.result == -1 && strstr(c.message, "target 3"), "state %d: %s", st, c.message);
    /* a stop at the second target: ABORTED, the correction kept */
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
    CHECK(yeye_cal_accept(&g_e) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.state == YEYE_CAL_TARGET && c.target_seq == 2);
    CHECK(yeye_cal_key(&g_e, 13) == YEYE_OK);   /* keys: ignored */
    finish_cal(0);
    CHECK(gaze_x(960) == 950.0f);
    CHECK(count_rec(YEYE_REC_CAL) >= 10);
    yeye_close(&g_e);

    /* noise: what remains after the mean of 200 eye samples per target */
    mdesc(&d, &m);
    m.noise_px = 20.0f;
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 960, 540, T0, 0) == YEYE_OK);
    st = run_cal(YEYE_CAL_CALIBRATE, 0, 0, 0, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && c.result == 0 && c.err_mean > 0.01f && c.err_mean < 0.2f, "err %g", c.err_mean);
    yeye_close(&g_e);

    /* no display size: no calibration */
    mdesc(&d, &m);
    d.screen_w = d.screen_h = 0;
    CHECK(open_manual(&d));
    {
        yeye_info info;
        yeye_info_get(&g_e, &info);
        CHECK(!info.calibration);
    }
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(2), YRT_US(500));
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.state == YEYE_CAL_FAILED);
    yeye_close(&g_e);
}

/* --- marks, recording, commands, a full feed ring ------------------------------------ */

static void test_marks(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    const yrt_event* r;
    int i;
    mdesc(&d, &m);
    m.clock_offset_ns = YRT_S(5);
    m.drift_ppm = 0.0;
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 1, 1, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(10), YRT_US(500));
    CHECK(yeye_mark(&g_e, "TARGET_ON", T0 + YRT_MS(5)) == 1);
    CHECK(yeye_mark(&g_e, "LATER", T0 + YRT_MS(50)) == 2);
    run_to(T0 + YRT_MS(30), YRT_US(500));
    CHECK(count_rec(YEYE_REC_MARK) == 1);   /* the second waits for its time */
    run_to(T0 + YRT_MS(60), YRT_US(500));
    r = find_rec(YEYE_REC_MARK, 0);
    CHECK(r && r->u.i64[3] == T0 + YRT_MS(5) && r->u.i64[2] == T0 + YRT_MS(5) + YRT_S(5) &&
          (r->u.u16[18] & YEYE_MARK_DEVTIME) && !(r->u.u16[18] & YEYE_MARK_FAILED) && r->u.u16[19] == 1);
    r = find_rec(YEYE_REC_MARK, 1);
    CHECK(r && r->u.i64[2] == T0 + YRT_MS(50) + YRT_S(5) && r->t_ns >= T0 + YRT_MS(50));
    CHECK(find_text("mark TARGET_ON"));

    /* recording: on and off at once */
    CHECK(yeye_record_start(&g_e, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(62), YRT_US(500));
    CHECK(yeye_record_state(&g_e) == YEYE_RECORD_ON);
    CHECK(yeye_record_stop(&g_e, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(64), YRT_US(500));
    CHECK(yeye_record_state(&g_e) == YEYE_RECORD_OFF);
    CHECK(count_rec(YEYE_REC_RECORD) >= 3);

    /* a command: taken, logged, not acted on */
    CHECK(yeye_command(&g_e, "calibration_type = HV5", NULL, 0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(66), YRT_US(500));
    r = find_rec(YEYE_REC_COMMAND, 0);
    CHECK(r && r->u.i32[0] == YEYE_OK);
    CHECK(find_text("reply ignored by the mouse"));

    /* the feed ring: 1024 wait, the next is refused and logged */
    for (i = 0; i < 1024; i++)
        if (yeye_mouse_feed(&g_e, (float)i, 0, 0, 0) != YEYE_OK) break;
    CHECK(i == 1024);
    CHECK(yeye_mouse_feed(&g_e, 0, 0, 0, 0) == YEYE_ERR_FULL);
    run_to(T0 + YRT_MS(70), YRT_US(500));
    CHECK(find_text("feed 1 feeds refused"));
    CHECK(yeye_mouse_feed(&g_e, 0, 0, 0, 0) == YEYE_OK);
    CHECK(newest_x() == 0.0f);
    yeye_close(&g_e);
}

/* --- noise and dropout ----------------------------------------------------------------- */

static void test_noise(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    int i, invalid = 0, n = 0, run;
    double s1 = 0, s2 = 0, first[2];
    for (run = 0; run < 2; run++) {
        mdesc(&d, &m);
        m.noise_px = 5.0f;
        m.dropout = 0.1f;
        m.seed = 42;
        CHECK(open_manual(&d));
        CHECK(yeye_mouse_feed(&g_e, 500, 500, T0, 0) == YEYE_OK);
        run_to(T0 + YRT_S(20), YRT_MS(1));
        first[run] = g_s[1].x[0] == g_s[1].x[0] ? g_s[1].x[0] : g_s[2].x[0];
        if (run == 1) break;
        for (i = 0; i < g_ns; i++) {
            if (!(g_s[i].flags & YEYE_LEFT)) { invalid++; continue; }
            s1 += g_s[i].x[0] - 500.0;
            s2 += (g_s[i].x[0] - 500.0) * (g_s[i].x[0] - 500.0);
            n++;
        }
        {
            double sd = sqrt(s2 / n - (s1 / n) * (s1 / n)), frac = (double)invalid / g_ns;
            CHECKF(sd > 4.85 && sd < 5.15 && fabs(s1 / n) < 0.1, "SD %.3f mean %.3f", sd, s1 / n);
            CHECKF(frac > 0.093 && frac < 0.107, "dropout %.4f", frac);
        }
        /* the detector sees the eye, not the noise or the dropout */
        CHECK(count_ev(YIN_EYE_FIXATION, YIN_PRESS) == 1 && count_ev(YIN_EYE_SACCADE, YIN_PRESS) == 0);
        CHECK(count_ev(YIN_EYE_GAZE, YIN_PROXIMITY) > 1000);
        yeye_close(&g_e);
    }
    CHECK(first[0] == first[1]);   /* the seed repeats the run */
    yeye_close(&g_e);
}

/* --- real threads ---------------------------------------------------------------------- */

typedef struct feeder {
    yeye_tracker* e;
    volatile int  stop;
    int           base;
    long          ok, busy, other;
} feeder;

#if defined(_WIN32)
static DWORD WINAPI feeder_thread(LPVOID arg)
#else
static void* feeder_thread(void* arg)
#endif
{
    feeder* f = (feeder*)arg;
    int i = 0;
    while (!LDI(&f->stop)) {
        /* y = 2 x in every feed: a torn slot would break it */
        float x = (float)(f->base + (i++ % 1000));
        int rc = yeye_mouse_feed(f->e, x, 2.0f * x, 0, 0);
        if (rc == YEYE_OK) f->ok++;
        else if (rc == YEYE_ERR_BUSY || rc == YEYE_ERR_FULL) f->busy++;
        else { f->other++; if (rc == YEYE_ERR_STATE) break; }
        (void)yrt_sleep_until(yrt_now_ns() + YRT_US(500), 0);
    }
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

typedef struct thr {
#if defined(_WIN32)
    HANDLE h;
#else
    pthread_t t;
#endif
} thr;
static void thr_start(thr* t, feeder* f) {
#if defined(_WIN32)
    t->h = CreateThread(NULL, 0, feeder_thread, f, 0, NULL);
#else
    pthread_create(&t->t, NULL, feeder_thread, f);
#endif
}
static void thr_join(thr* t) {
#if defined(_WIN32)
    WaitForSingleObject(t->h, INFINITE);
    CloseHandle(t->h);
#else
    pthread_join(t->t, NULL);
#endif
}

static double g_rt_err_ns = 0.0, g_rt_close_ms = 0.0;

static void test_threads(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_stats st;
    feeder f[2];
    thr th[2];
    int i, gaps = 0, torn = 0, k;
    int64_t t_close;
    double worst = 0.0;
    const double ppm = -50.0;
    yeye__mb* b;
    mdesc(&d, &m);
    d.manual = false;
    d.now = NULL;
    m.clock_offset_ns = YRT_S(7);
    m.drift_ppm = ppm;
    yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem);
    ring_open();
    STI(&g_nev, 0);
    g_ns = 0;
    CHECK(yeye_open(&g_e, &d));
    CHECK(yeye_wait_running(&g_e, YRT_S(2)) == YEYE_RUNNING);
    memset(f, 0, sizeof f);
    for (k = 0; k < 2; k++) {
        f[k].e = &g_e;
        f[k].base = k * 1000;
        thr_start(&th[k], &f[k]);
    }
    for (i = 0; i < 80; i++) {   /* 8 s */
        real_sleep_ms(100);
        drain();
        ring_drain();
    }
    yeye_stats_get(&g_e, &st);
    CHECKF(st.measured_hz > 990.0 && st.measured_hz < 1010.0, "%.1f Hz", st.measured_hz);
    CHECK(st.dropped == 0 && st.bracket.ready);
    b = yeye__mb_of(&g_e);
    for (i = 0; i < g_ns; i++) {
        if (i > 0 && (g_s[i].seq != g_s[i - 1].seq + 1 || g_s[i].dev_ns - g_s[i - 1].dev_ns != YRT_MS(1))) gaps++;
        if ((g_s[i].flags & YEYE_LEFT) && g_s[i].y[0] != 2.0f * g_s[i].x[0]) torn++;
        if (g_s[i].t - b->t_open > YRT_S(6)) {
            double truth = (double)(g_s[i].dev_ns - YRT_S(7) - b->t_open) / (1.0 + ppm * 1e-6);
            double err = (double)(g_s[i].t - b->t_open) - truth;
            if (fabs(err) > worst) worst = fabs(err);
        }
    }
    g_rt_err_ns = worst;
    CHECKF(g_ns > 7500 && gaps == 0 && torn == 0, "%d samples, %d gaps, %d torn", g_ns, gaps, torn);
    CHECKF(worst < 20000.0, "map error after 6 s %.0f ns", worst);
    /* close while both feed */
    t_close = yrt_now_ns();
    yeye_close(&g_e);
    g_rt_close_ms = (double)(yrt_now_ns() - t_close) / 1e6;
    CHECKF(g_rt_close_ms < 100.0, "close %.1f ms", g_rt_close_ms);
    for (k = 0; k < 2; k++) {
        STI(&f[k].stop, 1);
        thr_join(&th[k]);
    }
    /* after the joins: the feeders' counters are theirs until then; a feed
     * after the close is STATE, which ends a feeder early */
    CHECK(f[0].ok > 1000 && f[1].ok > 1000);
    CHECK(f[0].other <= 1 && f[1].other <= 1);
    CHECK(yeye_mouse_feed(&g_e, 1, 2, 0, 0) == YEYE_ERR_STATE);
    CHECK(yeye_state(&g_e) == YEYE_CLOSED);
    printf("threads: %d samples at %.1f Hz, map within %.0f ns after 6 s (offset 7 s, %g ppm), close %.2f ms, "
           "feeds %ld + %ld, busy or full %ld\n",
           g_ns, st.measured_hz, worst, ppm, g_rt_close_ms, f[0].ok, f[1].ok, f[0].busy + f[1].busy);
}

/* --- measurements ------------------------------------------------------------------------- */

static int64_t cpu_ns(void) {
#if defined(_WIN32)
    FILETIME c, x, k, u;
    GetProcessTimes(GetCurrentProcess(), &c, &x, &k, &u);
    return (int64_t)((((uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime) +
                      ((uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime)) * 100u);
#else
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    return (int64_t)ru.ru_utime.tv_sec * 1000000000 + (int64_t)ru.ru_utime.tv_usec * 1000 +
           (int64_t)ru.ru_stime.tv_sec * 1000000000 + (int64_t)ru.ru_stime.tv_usec * 1000;
#endif
}

static void count_sink(void* ctx, const yin_event* ev) { (void)ctx; (void)ev; }

static void measure(void) {
    static yeye__item items[64];
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_stats st;
    int pass, rep;
    for (pass = 0; pass < 2; pass++) {
        for (rep = 0; rep < 3; rep++) {
            int64_t t0, t1, n = 0;
            int k;
            /* the backend alone: 100 s of samples generated from a backlog */
            mdesc(&d, &m);
            d.sink = count_sink;
            if (pass) { m.noise_px = 2.0f; m.dropout = 0.01f; }
            CHECK(open_manual(&d));
            CHECK(yeye_mouse_feed(&g_e, 500, 500, T0, 0) == YEYE_OK);
            clk_set(T0 + YRT_S(100));
            t0 = yrt_now_ns();
            while ((k = yeye__mb_read(&g_e, items, 64)) > 0) n += k;
            t1 = yrt_now_ns();
            printf("measure: backend, %s: %lld items, %.1f ns per sample\n", pass ? "noise 2 px, dropout 1 %" : "no noise",
                   (long long)n, (double)(t1 - t0) / 100001.0);
            yeye_close(&g_e);
            /* a whole reader step: stamp, stream, newest, the sink */
            mdesc(&d, &m);
            d.sink = count_sink;
            if (pass) { m.noise_px = 2.0f; m.dropout = 0.01f; }
            CHECK(open_manual(&d));
            CHECK(yeye_mouse_feed(&g_e, 500, 500, T0, 0) == YEYE_OK);
            t0 = yrt_now_ns();
            for (k = 1; k <= 100000; k++) {
                clk_set(T0 + (int64_t)k * YRT_MS(1));
                (void)yeye_poll(&g_e);
                (void)yeye_stream_read(&g_stream, g_s, 16);
            }
            t1 = yrt_now_ns();
            yeye_stats_get(&g_e, &st);
            printf("measure: a poll per sample, %s: %llu samples, %.1f ns per poll\n",
                   pass ? "noise 2 px, dropout 1 %" : "no noise", (unsigned long long)st.samples, (double)(t1 - t0) / 1e5);
            yeye_close(&g_e);
        }
    }
    /* the reader at 1000 Hz, 10 s, real time; the main thread sleeps */
    for (rep = 0; rep < 3; rep++) {
        int64_t c0, w0, c1, w1;
        int i;
        mdesc(&d, &m);
        d.manual = false;
        d.now = NULL;
        d.sink = count_sink;
        d.stream = NULL;
        CHECK(yeye_open(&g_e, &d));
        CHECK(yeye_wait_running(&g_e, YRT_S(2)) == YEYE_RUNNING);
        CHECK(yeye_mouse_feed(&g_e, 500, 500, 0, 0) == YEYE_OK);
        real_sleep_ms(500);
        yeye_stats_get(&g_e, &st);
        w0 = st.busy_ns;
        c0 = cpu_ns();
        {
            int64_t a = yrt_now_ns();
            for (i = 0; i < 100; i++) real_sleep_ms(100);
            c1 = cpu_ns();
            yeye_stats_get(&g_e, &st);
            w1 = st.busy_ns;
            printf("measure: reader at 1000 Hz (poll 500 us), 10 s: process CPU %.3f %% of a core, the reader's steps "
                   "%.3f %%, %.1f Hz, latency max %.3f ms\n",
                   100.0 * (double)(c1 - c0) / (double)(yrt_now_ns() - a), 100.0 * (double)(w1 - w0) / (double)(yrt_now_ns() - a),
                   st.measured_hz, (double)st.latency_max_ns / 1e6);
        }
        yeye_close(&g_e);
    }
}

int main(int argc, char** argv) {
    int do_measure = argc > 1 && strcmp(argv[1], "--measure") == 0;
    test_args();
    test_samples();
    test_detector();
    test_blink();
    test_drift();
    test_cal();
    test_marks();
    test_noise();
    test_threads();
    printf("fit with +100 ppm and a -900 s offset (test clock): worst %.1f ns after 10 s, %.1f ns before; fitted %.4f ppm\n",
           g_fit_err_ns, g_fit_err_early_ns, g_fit_ppm);
    if (do_measure) measure();
    if (g_fail) { printf("test_eye_mouse: %d FAILED\n", g_fail); return 1; }
    printf("test_eye_mouse: all checks passed\n");
    return 0;
}
