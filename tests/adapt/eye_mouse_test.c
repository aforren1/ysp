/* ysp/eye.h: the mouse emulation backend (YEYE_BACKEND_MOUSE). Manual mode
 * on a test clock for exact times: samples at the set rate from a scripted
 * feed, held positions, latency, the detector's events on scripted
 * trajectories, blinks and loss, the clock fit with an offset and a drift,
 * calibration, validation and drift checks, marks, recording and commands,
 * a full feed ring, noise and dropout; then real threads: 1 kHz with two
 * feeders, close during a run, the fit under real scheduling. Then the
 * review's cases: a feed parked across a close and a reopen (as MOUSE and
 * as EyeLink), the longest latency at the highest rate with 8 kHz feeds,
 * out-of-order feed times, the latency's warm-up with a recording, a
 * calibration under a latency, reconnects, the reader's item cap, and a
 * slow drag fed at 30 Hz. Self-checking: exit 0 on pass. About 8 s.
 *
 * `test_eye_mouse --measure` adds the numbers docs/eye.md quotes: the
 * backend's cost per sample, a whole reader step's cost per sample, the
 * reader's take of feeds per feed, and the reader's CPU at 1000 Hz (10 s). */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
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
    /* the latency's warm-up: samples from 50 ms before the connect, no eye */
    CHECKF(g_ns == 501, "%d samples by 500.5 ms with 50 ms latency", g_ns);
    CHECK(g_s[0].t == T0 - YRT_MS(50) && g_s[0].flags == 0 && g_s[49].flags == 0);
    s = sample_at(T0);
    CHECK(s && s->x[0] == 100.0f && s->flags == (YEYE_LEFT | YEYE_RIGHT));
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
    /* v0.7.0: an EyeLink program's restore list runs; nothing is saved */
    d.eyelink_restore = "sample_rate";
    d.commands = "calibration_type = HV5";   /* and its connect commands: logged, ignored */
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
    /* v0.9.0: the emulation has no address, so none is logged */
    CHECK(!find_text("address") && g_e.addr_buf[0] == '\0');

    /* recording: on and off at once */
    CHECK(yeye_record_start(&g_e, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(62), YRT_US(500));
    CHECK(yeye_record_state(&g_e) == YEYE_RECORD_ON);
    CHECK(yeye_record_stop(&g_e, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(64), YRT_US(500));
    CHECK(yeye_record_state(&g_e) == YEYE_RECORD_OFF);
    CHECK(count_rec(YEYE_REC_RECORD) >= 3);

    /* a read (v0.7.0): the emulation has no tracker state to report */
    {
        char rb[16] = "x";
        CHECK(yeye_eyelink_read(&g_e, "sample_rate", rb, sizeof rb, YRT_S(1)) == YEYE_ERR_NA && rb[0] == '\0');
        CHECK(yeye_eyelink_saved(&g_e, 0, rb, sizeof rb) == YEYE_ERR_NA);
        r = find_rec(YEYE_REC_COMMAND, 0);
        CHECK(r && r->u.u32[1] == YEYE_CMD_SAVE && r->u.i32[0] == YEYE_ERR_NA);
        r = find_rec(YEYE_REC_COMMAND, 1);
        CHECK(r && r->u.u32[1] == YEYE_CMD_CONNECT && r->u.i32[0] == YEYE_OK);
        CHECK(find_text("cmd calibration_type = HV5"));
    }
    /* a command: taken, logged, not acted on */
    CHECK(yeye_command(&g_e, "calibration_type = HV5", NULL, 0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(66), YRT_US(500));
    r = find_rec(YEYE_REC_COMMAND, 2);   /* 0: the restore list's SAVE, 1: desc.commands */
    CHECK(r && r->u.i32[0] == YEYE_OK && r->u.u32[1] == YEYE_CMD_COMMAND);
    CHECK(find_text("reply ignored by the mouse"));
    /* a notification (v0.7.0): as a command, checked, then logged */
    CHECK(yeye_pupil_core_notify(&g_e, "ysp bad", NULL, 0, 0) == YEYE_ERR_ARG);
    CHECK(yeye_pupil_core_notify(&g_e, "ysp.x", "\x81\xa1n\x01", 4, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(68), YRT_US(500));
    r = find_rec(YEYE_REC_COMMAND, 3);
    CHECK(r && r->u.i32[0] == YEYE_OK && r->u.u32[1] == YEYE_CMD_NOTIFY);
    CHECK(find_text("notify ysp.x"));
    {   /* {"b": bin}: 1024 bytes taken, 1025 refused */
        static unsigned char big[1100];
        size_t len = 1019;
        big[0] = 0x81; big[1] = 0xa1; big[2] = 'b'; big[3] = 0xc5;
        big[4] = (unsigned char)(len >> 8); big[5] = (unsigned char)len;
        CHECK(yeye_pupil_core_notify(&g_e, "ysp.big", big, 6 + len, 0) == YEYE_ERR_ARG && strstr(yeye_error(&g_e), "1024"));
        len = 1018;
        big[4] = (unsigned char)(len >> 8); big[5] = (unsigned char)len;
        CHECK(yeye_pupil_core_notify(&g_e, "ysp.big", big, 6 + len, 0) == YEYE_OK);
        run_to(T0 + YRT_MS(69), YRT_US(500));
    }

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

/* --- a feed across a close and a reopen --------------------------------------------------- */

/* The feeder parks in desc.now, inside its claim, until released: the
 * point where a close that does not wait would let it write into the next
 * instance. Only the thread that marks itself parks. */
#if defined(_MSC_VER)
static __declspec(thread) int t_parker = 0;
#else
static __thread int t_parker = 0;
#endif
static volatile int g_park_armed = 0, g_parked = 0, g_park_go = 0, g_park_rc = 0;
static int64_t park_now(void* ctx) {
    if (t_parker && LDI(&g_park_armed)) {
        STI(&g_park_armed, 0);
        STI(&g_parked, 1);
        while (!LDI(&g_park_go)) real_sleep_ms(1);
    }
    return clk_now(ctx);
}

#if defined(_WIN32)
static DWORD WINAPI parker_thread(LPVOID arg)
#else
static void* parker_thread(void* arg)
#endif
{
    (void)arg;
    t_parker = 1;
    STI(&g_park_rc, yeye_mouse_feed(&g_e, 700, 700, 0, 0));
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

#if defined(_WIN32)
static DWORD WINAPI releaser_thread(LPVOID arg)
#else
static void* releaser_thread(void* arg)
#endif
{
    (void)arg;
    real_sleep_ms(50);
    STI(&g_park_go, 1);
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

typedef struct thr2 {
#if defined(_WIN32)
    HANDLE h;
#else
    pthread_t t;
#endif
} thr2;
#if defined(_WIN32)
static void thr2_start(thr2* t, LPTHREAD_START_ROUTINE fn) { t->h = CreateThread(NULL, 0, fn, NULL, 0, NULL); }
static void thr2_join(thr2* t) { WaitForSingleObject(t->h, INFINITE); CloseHandle(t->h); }
#else
static void thr2_start(thr2* t, void* (*fn)(void*)) { pthread_create(&t->t, NULL, fn, NULL); }
static void thr2_join(thr2* t) { pthread_join(t->t, NULL); }
#endif

/* Park a feed in an open MOUSE instance, then close: the close waits for
 * the feed (released after about 50 ms by another thread). The caller
 * reopens, then park_join(): a close that did not wait would let the feed
 * write into the reopened instance. */
static thr2 g_park_p, g_park_r;
static double park_and_close(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    int i;
    int64_t t0;
    double ms;
    mdesc(&d, &m);
    d.now = park_now;
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 100, 100, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(10), YRT_US(500));
    STI(&g_parked, 0);
    STI(&g_park_go, 0);
    STI(&g_park_rc, -999);
    STI(&g_park_armed, 1);
    thr2_start(&g_park_p, parker_thread);
    for (i = 0; i < 2000 && !LDI(&g_parked); i++) real_sleep_ms(1);
    CHECK(LDI(&g_parked));
    thr2_start(&g_park_r, releaser_thread);
    t0 = yrt_now_ns();
    yeye_close(&g_e);
    ms = (double)(yrt_now_ns() - t0) / 1e6;
    CHECKF(ms >= 40.0, "the close took %.1f ms: it did not wait for the parked feed", ms);
    return ms;
}
static void park_join(void) {
    thr2_join(&g_park_r);
    thr2_join(&g_park_p);
    CHECKF(LDI(&g_park_rc) == YEYE_OK, "the parked feed: %d", LDI(&g_park_rc));
}

static double g_park_close_ms = 0.0, g_open_claim_ms = 0.0;

static void test_park(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye__mb* b;
    int i, valid = 0, wrong = 0;

    /* close and reopen as MOUSE: the new instance starts empty and shows
     * only its own feeds */
    g_park_close_ms = park_and_close();
    mdesc(&d, &m);
    CHECK(open_manual(&d));
    b = yeye__mb_of(&g_e);
    CHECK(b->head == 0 && b->tail == 0 && b->pn == 0);
    park_join();
    CHECK(yeye_mouse_feed(&g_e, 200, 200, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(100), YRT_US(500));
    for (i = 0; i < g_ns; i++) {
        if (!(g_s[i].flags & YEYE_LEFT)) continue;
        valid++;
        if (g_s[i].x[0] != 200.0f || g_s[i].y[0] != 200.0f) wrong++;
    }
    CHECKF(valid == 101 && wrong == 0, "%d valid, %d not at the new feed", valid, wrong);
    CHECK(count_ev(YIN_EYE_SACCADE, YIN_PRESS) == 0);
    CHECK(b->head == 1);
    yeye_close(&g_e);

    /* close and reopen as EyeLink: a feed is NA and leaves bmem as it was */
    (void)park_and_close();
    {
        static unsigned char before[YEYE_BACKEND_BYTES];
        static yeye_eyelink_fns fns;
        fake_el* fk;
        fake_el_fill(&fns);
        fake_el_reset();
        fk = fake_el_get_state();
        fk->now = yrt_now_ns;
        memset(&d, 0, sizeof d);
        d.backend = YEYE_BACKEND_EYELINK;
        d.device = 3;
        d.eyelink_fns = &fns;
        d.manual = true;
        d.no_elevate = true;
        CHECK(yeye_open(&g_e, &d));
        memcpy(before, g_e.bmem.b, sizeof before);
        park_join();
        CHECK(yeye_mouse_feed(&g_e, 300, 300, 0, 0) == YEYE_ERR_NA);
        CHECK(yeye_mouse_feed(&g_e, 300, 300, 0, YEYE_FEED_BLINK) == YEYE_ERR_NA);
        CHECK(memcmp(before, g_e.bmem.b, sizeof before) == 0);
        yeye_close(&g_e);
        CHECK(yeye_mouse_feed(&g_e, 300, 300, 0, 0) == YEYE_ERR_STATE);
    }
}

/* --- the latency's feeds, out-of-order times, the warm-up ------------------------------- */

static void test_latency_feeds(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye__mb* b;
    int i, valid = 0, wrong = 0, refused = 0;
    /* the longest latency at the highest rate, a feed every 125 us (8 kHz):
     * none refused, each sample at the newest feed at or before its time */
    mdesc(&d, &m);
    m.rate_hz = 2000;
    m.latency_ns = YRT_S(1);
    CHECK(open_manual(&d));
    b = yeye__mb_of(&g_e);
    for (i = 0; i <= 24000; i++) {
        clk_set(T0 + (int64_t)i * YRT_US(125));
        if (yeye_mouse_feed(&g_e, (float)i, (float)(2 * i), 0, 0) != YEYE_OK) refused++;
        if (i % 4 == 0) {
            (void)yeye_poll(&g_e);
            drain();
        }
    }
    run_to(T0 + YRT_S(4) + YRT_MS(1), YRT_US(500));
    for (i = 0; i < g_ns; i++) {
        int64_t h = g_s[i].t;
        float want = h >= T0 ? (float)((h - T0) / YRT_US(125) < 24000 ? (h - T0) / YRT_US(125) : 24000) : NAN;
        if (h < T0) { if (g_s[i].flags) wrong++; continue; }
        valid++;
        if (g_s[i].flags != (YEYE_LEFT | YEYE_RIGHT) || g_s[i].x[0] != want || g_s[i].y[0] != 2.0f * want) {
            if (!wrong) printf("  sample at %lld: x %g, want %g\n", (long long)(h - T0), g_s[i].x[0], want);
            wrong++;
        }
    }
    CHECKF(refused == 0 && b->refused == 0, "%d feeds refused", refused);
    CHECKF(valid == 6003 && wrong == 0 && g_ns == 8003, "%d samples, %d valid, %d wrong", g_ns, valid, wrong);
    yeye_close(&g_e);

    /* a feed whose time is before the previous feed's takes the previous
     * one's time: the later feed shows from there */
    mdesc(&d, &m);
    m.latency_ns = YRT_MS(50);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 0, 0, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(30), YRT_US(500));
    CHECK(yeye_mouse_feed(&g_e, 1, 1, T0 + YRT_MS(20), 0) == YEYE_OK);
    CHECK(yeye_mouse_feed(&g_e, 2, 2, T0 + YRT_MS(5), 0) == YEYE_OK);
    CHECK(yeye__mb_of(&g_e)->ring[2].t == T0 + YRT_MS(20));
    run_to(T0 + YRT_MS(100), YRT_US(500));
    CHECK(sample_at(T0 + YRT_MS(5)) && sample_at(T0 + YRT_MS(5))->x[0] == 0.0f);
    CHECK(sample_at(T0 + YRT_MS(19)) && sample_at(T0 + YRT_MS(19))->x[0] == 0.0f);
    CHECK(sample_at(T0 + YRT_MS(20)) && sample_at(T0 + YRT_MS(20))->x[0] == 2.0f);
    yeye_close(&g_e);

    /* times that alternate by 400 ms under a 1 s latency at 2 kHz: taken
     * as time-ordered, they collapse and none is refused */
    mdesc(&d, &m);
    m.rate_hz = 2000;
    m.latency_ns = YRT_S(1);
    CHECK(open_manual(&d));
    b = yeye__mb_of(&g_e);
    refused = 0;
    for (i = 0; i <= 16000; i++) {
        int64_t t = T0 + YRT_S(1) + (int64_t)i * YRT_US(125);
        clk_set(t);
        if (yeye_mouse_feed(&g_e, (float)i, 0, i & 1 ? t - YRT_MS(400) : t, 0) != YEYE_OK) refused++;
        if (i % 4 == 0) {
            (void)yeye_poll(&g_e);
            drain();
        }
    }
    CHECKF(refused == 0 && b->refused == 0, "%d alternating feeds refused", refused);
    yeye_close(&g_e);
}

static int64_t drop_and_reconnect(float feed_x);

/* A recording from the connect with a latency above silent_ns stays up:
 * the warm-up's samples come at once, without an eye. */
static void test_warmup(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    int i, down = 0, early_valid = 0, late_invalid = 0;
    mdesc(&d, &m);
    d.silent_ns = YRT_MS(300);
    d.retry_ns = YRT_MS(20);
    m.latency_ns = YRT_MS(500);
    CHECK(open_manual(&d));
    CHECK(yeye_record_start(&g_e, 0) == YEYE_OK);
    CHECK(yeye_mouse_feed(&g_e, 100, 100, T0, 0) == YEYE_OK);
    for (i = 1; i <= 4000; i++) {
        clk_set(T0 + (int64_t)i * YRT_US(500));
        if (yeye_poll(&g_e) != YEYE_RUNNING) down++;
        drain();
        ring_drain();
    }
    CHECKF(down == 0, "%d polls not RUNNING", down);
    CHECK(yeye_record_state(&g_e) == YEYE_RECORD_ON);
    for (i = 0; i < g_ns; i++) {
        if (g_s[i].t < T0 && g_s[i].flags) early_valid++;
        if (g_s[i].t >= T0 && g_s[i].flags != (YEYE_LEFT | YEYE_RIGHT)) late_invalid++;
    }
    CHECKF(g_ns == 2001 && g_s[0].t == T0 - YRT_MS(500) && early_valid == 0 && late_invalid == 0,
           "%d samples, first at %lld, %d valid in the warm-up, %d invalid after", g_ns,
           (long long)(g_ns ? g_s[0].t - T0 : 0), early_valid, late_invalid);
    /* a reconnect's warm-up: no eye, though a position is held */
    {
        int64_t up = drop_and_reconnect(NAN);
        int warm = 0, warm_valid = 0, after_invalid = 0;
        run_to(clk_now(NULL) + YRT_S(1), YRT_US(500));
        for (i = 0; i < g_ns; i++) {
            if (g_s[i].t >= up - YRT_MS(500) && g_s[i].t < up) { warm++; if (g_s[i].flags) warm_valid++; }
            if (g_s[i].t >= up && g_s[i].flags != (YEYE_LEFT | YEYE_RIGHT)) after_invalid++;
        }
        CHECKF(warm == 500 && warm_valid == 0 && after_invalid == 0 && sample_at(up) && sample_at(up)->x[0] == 100.0f,
               "reconnect: %d warm-up samples, %d valid; %d invalid after", warm, warm_valid, after_invalid);
    }
    yeye_close(&g_e);
}

/* With a latency, a target's gaze is where the mouse was at the accept. */
static void test_cal_latency(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_cal c;
    int n, st;
    mdesc(&d, &m);
    m.offset_x = 36.0f;
    m.latency_ns = YRT_MS(300);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 960, 540, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(10), YRT_US(500));
    st = run_cal(YEYE_CAL_CALIBRATE, 0, 0, 0, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && n == 9 && c.result == 0 && c.err_mean < 1e-4f && c.err_max < 1e-4f,
           "state %d targets %d result %d err %g %g", st, n, c.result, c.err_mean, c.err_max);
    CHECKF(strstr(c.message, "OFFSET 36.0,0.0") != NULL, "%s", c.message);
    finish_cal(1);
    /* a drift check 10 px off, its noise from its own stream */
    st = run_cal(YEYE_CAL_DRIFT, 960, 540, 10, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && fabsf(c.err_mean - 10.0f / 36.0f) < 1e-4f, "err %g", c.err_mean);
    finish_cal(0);
    yeye_close(&g_e);

    /* noise and dropout under a latency: what remains is the noise's */
    mdesc(&d, &m);
    m.noise_px = 20.0f;
    m.dropout = 0.2f;
    m.latency_ns = YRT_MS(300);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 960, 540, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(10), YRT_US(500));
    st = run_cal(YEYE_CAL_CALIBRATE, 0, 0, 0, 0, 0, &c, &n);
    CHECKF(st == YEYE_CAL_RESULT && c.result == 0 && c.err_mean > 0.01f && c.err_mean < 0.2f, "err %g", c.err_mean);
    yeye_close(&g_e);
}

/* --- a reconnect ----------------------------------------------------------------------- */

/* The emulation's link drops (up = 0, as alive() then says); poll until
 * RUNNING again. The connect helper answers in real time. */
static int64_t g_t_drop = 0;
static int64_t drop_and_reconnect(float feed_x) {
    int i;
    g_t_drop = clk_now(NULL);
    yeye__mb_of(&g_e)->up = 0;
    for (i = 0; i < 200 && yeye_state(&g_e) == YEYE_RUNNING; i++) run_to(clk_now(NULL) + YRT_MS(1), YRT_US(500));
    CHECK(yeye_state(&g_e) == YEYE_LOST);
    if (feed_x == feed_x) CHECK(yeye_mouse_feed(&g_e, feed_x, 300, 0, 0) == YEYE_OK);
    for (i = 0; i < 5000; i++) {
        clk_set(clk_now(NULL) + YRT_MS(1));
        if (yeye_poll(&g_e) == YEYE_RUNNING) break;
        drain();
        ring_drain();
        real_sleep_ms(1);
    }
    CHECK(yeye_state(&g_e) == YEYE_RUNNING);
    return yeye__mb_of(&g_e)->t_up;
}

/* Samples with a time in (from, to): none in a disconnect's gap. */
static int count_between(int64_t from, int64_t to) {
    int i, n = 0;
    for (i = 0; i < g_ns; i++)
        if (g_s[i].t > from && g_s[i].t < to) n++;
    return n;
}

static void test_reconnect(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    int i, back = 0, gap_bad = 0, in_gap = 0;
    int64_t up1, up2;
    const yeye_sample* s;
    mdesc(&d, &m);
    d.retry_ns = YRT_MS(20);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 300, 300, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(100), YRT_US(500));
    CHECK(count_ev(YIN_EYE_FIXATION, YIN_PRESS) == 1 && count_ev(YIN_EYE_FIXATION, YIN_RELEASE) == 0);
    /* no feed while lost: the held position stays */
    up1 = drop_and_reconnect(NAN);
    run_to(clk_now(NULL) + YRT_MS(50), YRT_US(500));
    in_gap += count_between(g_t_drop, up1);
    CHECK(count_ev(YIN_EYE_FIXATION, YIN_RELEASE) == 1 && count_ev(YIN_EYE_FIXATION, YIN_PRESS) == 2);
    CHECK(find_ev(YIN_EYE_FIXATION, YIN_RELEASE, 0) && find_ev(YIN_EYE_FIXATION, YIN_RELEASE, 0)->t < up1);
    s = sample_at(up1);
    CHECK(s && s->x[0] == 300.0f);
    /* a feed while lost waits in the ring and shows after it */
    up2 = drop_and_reconnect(777.0f);
    run_to(clk_now(NULL) + YRT_MS(50), YRT_US(500));
    in_gap += count_between(g_t_drop, up2);
    s = sample_at(up2);
    CHECK(s && s->x[0] == 777.0f);
    CHECK(count_ev(YIN_EYE_FIXATION, YIN_RELEASE) == 2 && count_ev(YIN_EYE_SACCADE, YIN_PRESS) == 0);
    /* the device time only goes on; no sample in a gap */
    for (i = 1; i < g_ns; i++) {
        int64_t dd = g_s[i].dev_ns - g_s[i - 1].dev_ns;
        if (dd <= 0) back++;
        if (dd != YRT_MS(1) && g_s[i].t != up1 && g_s[i].t != up2) gap_bad++;
    }
    CHECKF(back == 0 && gap_bad == 0 && in_gap == 0 && up1 < up2, "%d steps back, %d odd steps, %d samples in a gap",
           back, gap_bad, in_gap);
    yeye_close(&g_e);
}

/* A slow drag fed at 30 Hz: 25 px steps, 750 px/s (20.8 deg/s at 36 px per
 * degree, under the 30 deg/s threshold). A window shorter than the feeds'
 * interval sees each step as a jump; one as long sees the drag. */
static int g_drag_sacc_20ms = 0;
static void test_slow_drag(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    int pass, i;
    for (pass = 0; pass < 2; pass++) {
        mdesc(&d, &m);
        m.vel_window_ns = pass ? YRT_MS(100) : 0;
        CHECK(open_manual(&d));
        for (i = 0; i < 60; i++) {
            int64_t t = T0 + (int64_t)i * 1000000000LL / 30;
            run_to(t, YRT_US(500));
            CHECK(yeye_mouse_feed(&g_e, 100.0f + 25.0f * (float)i, 500, t, 0) == YEYE_OK);
        }
        run_to(T0 + YRT_S(2) + YRT_MS(100), YRT_US(500));
        if (pass == 0) {
            g_drag_sacc_20ms = count_ev(YIN_EYE_SACCADE, YIN_PRESS);
            CHECKF(g_drag_sacc_20ms > 50, "20 ms window: %d saccades", g_drag_sacc_20ms);
        } else {
            CHECKF(count_ev(YIN_EYE_SACCADE, YIN_PRESS) == 0 && count_ev(YIN_EYE_FIXATION, YIN_PRESS) == 1,
                   "100 ms window: %d saccades", count_ev(YIN_EYE_SACCADE, YIN_PRESS));
        }
        yeye_close(&g_e);
    }
}

/* A claim held across an open (a feeder that took it and has not yet
 * read the gate): the open neither clears nor waits for it, and no second
 * feeder gets in until the holder gives it back. */
static void test_open_claim(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    int64_t t0;
    double ms;
    CHECK(yeye__ld(&g_e.feed_gate) == 0u && g_e.feed_claim == 0);   /* closed */
    CHECK(yeye__xchg(&g_e.feed_claim, 1) == 0);                      /* feeder A */
    mdesc(&d, &m);
    t0 = yrt_now_ns();
    CHECK(open_manual(&d));
    ms = (double)(yrt_now_ns() - t0) / 1e6;
    CHECK(g_e.feed_claim == 1);
    CHECK(yeye_mouse_feed(&g_e, 50, 50, 0, 0) == YEYE_ERR_BUSY);    /* feeder B */
    CHECK(yeye__ld(&g_e.feed_gate) == 1u);                          /* what A reads */
    (void)yeye__xchg(&g_e.feed_claim, 0);
    CHECK(yeye_mouse_feed(&g_e, 60, 60, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(5), YRT_US(500));
    CHECK(sample_at(T0 + YRT_MS(5)) && sample_at(T0 + YRT_MS(5))->x[0] == 60.0f);
    yeye_close(&g_e);
    g_open_claim_ms = ms;
}

/* A reconnect at the time of the last sample sent: the next sample one
 * period after it, not 1 ns. */
static void test_reconnect_spacing(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_info info;
    int i, close_steps = 0;
    mdesc(&d, &m);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 10, 10, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(100), YRT_US(500));
    CHECK(yeye__mb_of(&g_e)->dev_sent == T0 + YRT_MS(100));
    yeye__mb_disconnect(&g_e, 0);
    CHECK(yeye__mb_connect(&g_e, &info) == YEYE_OK);
    run_to(T0 + YRT_MS(110), YRT_US(500));
    for (i = 1; i < g_ns; i++)
        if (g_s[i].dev_ns - g_s[i - 1].dev_ns < YRT_MS(1)) close_steps++;
    CHECKF(close_steps == 0 && sample_at(T0 + YRT_MS(101)) && !sample_at(T0 + YRT_MS(100) + 1),
           "%d steps under a period", close_steps);
    yeye_close(&g_e);
}

/* --- the reader's item cap ---------------------------------------------------------------- */

/* A blink's first sample makes 3 items: the reader stops short of a cap it
 * would cross. */
static void test_cap(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye__item buf[6];
    int i, n, intact = 1;
    mdesc(&d, &m);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 100, 100, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(50), YRT_US(500));
    clk_set(T0 + YRT_MS(52));
    CHECK(yeye_mouse_feed(&g_e, 0, 0, T0 + YRT_MS(52), YEYE_FEED_BLINK) == YEYE_OK);
    memset(buf, 0x5A, sizeof buf);
    n = yeye__mb_read(&g_e, buf, 3);
    for (i = 3; i < 6; i++) {
        const unsigned char* p = (const unsigned char*)&buf[i];
        size_t j;
        for (j = 0; j < sizeof buf[i]; j++)
            if (p[j] != 0x5A) intact = 0;
    }
    CHECKF(n == 1 && intact, "%d items, past the cap %s", n, intact ? "intact" : "written");
    n = yeye__mb_read(&g_e, buf, 3);
    CHECK(n == 3 && buf[1].kind == YEYE__ITEM_EVENT && buf[2].control == YIN_EYE_BLINK);
    yeye_close(&g_e);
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
    /* the reader's take of feeds into the pending ones: 1000 feeds 125 us
     * apart under a 1 s latency at 2 kHz, so no sample is due */
    for (rep = 0; rep < 3; rep++) {
        int64_t t0, t1, best = INT64_MAX;
        int k, round;
        mdesc(&d, &m);
        d.sink = count_sink;
        m.rate_hz = 2000;
        m.latency_ns = YRT_S(1);
        CHECK(open_manual(&d));
        for (round = 0; round < 20; round++) {
            for (k = 0; k < 1000; k++) {
                clk_set(clk_now(NULL) + YRT_US(125));
                CHECK(yeye_mouse_feed(&g_e, (float)k, 0, 0, 0) == YEYE_OK);
            }
            t0 = yrt_now_ns();
            (void)yeye__mb_read(&g_e, items, 64);
            t1 = yrt_now_ns();
            if (t1 - t0 < best) best = t1 - t0;
            while (yeye__mb_read(&g_e, items, 64) > 0) {}   /* the samples due */
        }
        printf("measure: the reader's take of 1000 feeds, 125 us apart, 1 s latency at 2 kHz: %.1f ns per feed "
               "(best of 20)\n", (double)best / 1000.0);
        yeye_close(&g_e);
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

/* --- v0.6.0: yeye_cal_shown() and the CAL_TARGET records, through the whole
 *     core on the test clock ----------------------------------------------------- */

static int64_t g_tgt_seen;   /* the clock when await_target() first saw it */
static int await_target(uint32_t seq, yeye_cal* c) {
    int k;
    for (k = 0; k < 400; k++) {
        CHECK(yeye_cal_poll(&g_e, c) == YEYE_OK);
        if (c->state == YEYE_CAL_TARGET && c->visible && c->target_seq == seq) {
            g_tgt_seen = clk_now(NULL);
            return 1;
        }
        run_to(clk_now(NULL) + YRT_US(500), YRT_US(500));
    }
    return 0;
}

/* The mouse on the target for 150 ms, then the accept; the clock of the
 * call (the reader takes it at the next step, 500 us later). */
static int64_t look_accept(const yeye_cal* c) {
    CHECK(yeye_mouse_feed(&g_e, c->x, c->y, 0, 0) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(150), YRT_US(500));
    CHECK(yeye_cal_accept(&g_e) == YEYE_OK);
    return clk_now(NULL);
}

static int rec_index(uint16_t kind, int k) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_EYE && g_rec[i].kind == kind && k-- == 0) return i;
    return -1;
}

static uint16_t tgt_bits(uint32_t flags, int what) { return (uint16_t)(flags | (uint32_t)what << 12); }

static void test_cal_targets(void) {
    yeye_desc d;
    yeye_mouse_desc m;
    yeye_cal c;
    int64_t on1, acc1, on2;
    const yrt_event* r;
    uint32_t k;
    mdesc(&d, &m);
    CHECK(open_manual(&d));
    CHECK(yeye_mouse_feed(&g_e, 960, 540, T0, 0) == YEYE_OK);
    run_to(T0 + YRT_MS(10), YRT_US(500));
    /* no target shown: refused at the call */
    CHECK(yeye_cal_shown(&g_e, 1, clk_now(NULL)) == YEYE_ERR_STATE);
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    CHECK(await_target(1, &c));
    CHECK(yeye_cal_shown(&g_e, 0, clk_now(NULL)) == YEYE_ERR_ARG);
    CHECK(yeye_cal_shown(&g_e, 1, 0) == YEYE_ERR_ARG);
    CHECK(yeye_cal_shown(&g_e, 2, clk_now(NULL)) == YEYE_ERR_STATE);   /* not up yet */
    /* the flip after the poll; its record a frame later */
    on1 = clk_now(NULL) + YRT_US(16667);
    run_to(on1 + YRT_US(16667), YRT_US(500));
    CHECK(yeye_cal_shown(&g_e, 1, on1) == YEYE_OK);
    CHECK(yeye_cal_shown(&g_e, 1, on1 + YRT_MS(1)) == YEYE_OK);   /* the reader keeps the first */
    acc1 = look_accept(&c);
    /* target 2: an onset before it appeared and one 2 s ahead, refused by
     * the reader; then one taken */
    CHECK(await_target(2, &c));
    CHECK(yeye_cal_shown(&g_e, 2, g_tgt_seen - YRT_MS(5)) == YEYE_OK);
    CHECK(yeye_cal_shown(&g_e, 2, clk_now(NULL) + YRT_S(2)) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(1), YRT_US(500));
    on2 = clk_now(NULL);
    CHECK(yeye_cal_shown(&g_e, 2, on2) == YEYE_OK);
    (void)look_accept(&c);
    /* target 3: the call crosses the reader's move. The accept moved the
     * procedure on; the snapshot still shows 3 */
    CHECK(await_target(3, &c));
    (void)look_accept(&c);
    run_to(clk_now(NULL) + YRT_US(500), YRT_US(500));
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.target_seq == 3);
    CHECK(yeye_cal_shown(&g_e, 3, clk_now(NULL)) == YEYE_OK);
    for (k = 4; k <= 9; k++) {
        CHECK(await_target(k, &c));
        (void)look_accept(&c);
    }
    run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.state == YEYE_CAL_RESULT);
    CHECKF(count_rec((uint16_t)YEYE_REC_CAL_TARGET) == 9, "%d records", count_rec((uint16_t)YEYE_REC_CAL_TARGET));
    /* in order, before the RESULT's CAL record */
    CHECK(rec_index((uint16_t)YEYE_REC_CAL_TARGET, 8) >= 0 &&
          rec_index((uint16_t)YEYE_REC_CAL_TARGET, 8) < rec_index((uint16_t)YEYE_REC_CAL, count_rec((uint16_t)YEYE_REC_CAL) - 1));
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 0);
    CHECK(r && r->aux == 4u && r->u.u32[8] == 1u && r->u.i64[0] == on1);
    CHECKF(r && r->u.u16[19] == tgt_bits(YEYE_TGT_SHOWN | YEYE_TGT_ACCEPTED, YEYE_CAL_CALIBRATE), "flags 0x%x",
           r ? r->u.u16[19] : 0);
    /* the mouse's window: the 100 ms up to the accept, 1 kHz samples */
    CHECKF(r && r->u.i64[2] == acc1 + YRT_US(500) && r->u.i64[2] - r->u.i64[1] == YRT_MS(100) &&
           r->u.u16[18] >= 100 && r->u.u16[18] <= 101, "window %lld %lld frames %u",
           r ? (long long)(r->u.i64[1] - T0) : 0, r ? (long long)(r->u.i64[2] - T0) : 0, r ? r->u.u16[18] : 0);
    CHECK(r && r->u.f32[6] == 960.0f && r->u.f32[7] == 540.0f && r->t_ns > r->u.i64[2]);
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 1);
    CHECK(r && r->u.u32[8] == 2u && r->u.i64[0] == on2 &&
          r->u.u16[19] == tgt_bits(YEYE_TGT_SHOWN | YEYE_TGT_ACCEPTED, YEYE_CAL_CALIBRATE));
    for (k = 3; k <= 9; k++) {
        r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, (int)k - 1);
        CHECK(r && r->u.u32[8] == k && r->u.i64[0] == 0 && r->u.u16[19] == tgt_bits(YEYE_TGT_ACCEPTED, YEYE_CAL_CALIBRATE));
    }
    CHECK(find_text("target 1: a second onset"));
    CHECK(find_text("target 2: before the targ"));
    CHECK(find_text("target 2: more than 1 s a"));
    CHECK(find_text("target 3: not the target "));
    finish_cal(1);
    CHECK(count_rec((uint16_t)YEYE_REC_CAL_TARGET) == 9);

    /* a stop on a target: written at once, cut, without a window */
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
    CHECK(await_target(1, &c));
    CHECK(yeye_cal_shown(&g_e, 1, clk_now(NULL)) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(1), YRT_US(500));
    finish_cal(0);
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 9);
    CHECK(r && r->u.u32[8] == 1u && r->u.i64[1] == 0 && r->u.i64[2] == 0 && r->u.u16[18] == 0 &&
          r->u.u16[19] == tgt_bits(YEYE_TGT_SHOWN | YEYE_TGT_CUT, YEYE_CAL_VALIDATE));

    /* a new procedure over a target: the old one's target cut; then a
     * drift check's one target */
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    CHECK(await_target(1, &c));
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_DRIFT, 900, 500) == YEYE_OK);
    run_to(clk_now(NULL) + YRT_MS(1), YRT_US(500));
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 10);
    CHECK(r && r->u.u32[8] == 1u && r->u.u16[19] == tgt_bits(YEYE_TGT_CUT, YEYE_CAL_CALIBRATE));
    CHECK(await_target(1, &c) && c.what == YEYE_CAL_DRIFT && c.x == 900.0f);
    (void)look_accept(&c);
    run_to(clk_now(NULL) + YRT_MS(2), YRT_US(500));
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.state == YEYE_CAL_RESULT);
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 11);
    CHECK(r && r->u.u32[8] == 1u && r->u.f32[6] == 900.0f && r->u.f32[7] == 500.0f &&
          r->u.u16[19] == tgt_bits(YEYE_TGT_ACCEPTED, YEYE_CAL_DRIFT));
    finish_cal(0);

    /* a loss on a target: cut */
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    CHECK(await_target(1, &c));
    (void)look_accept(&c);
    CHECK(await_target(2, &c));
    (void)drop_and_reconnect(NAN);
    CHECK(yeye_cal_poll(&g_e, &c) == YEYE_OK && c.state == YEYE_CAL_ABORTED);
    CHECKF(count_rec((uint16_t)YEYE_REC_CAL_TARGET) == 14, "%d records", count_rec((uint16_t)YEYE_REC_CAL_TARGET));
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 12);
    CHECK(r && r->u.u32[8] == 1u && r->u.u16[19] == tgt_bits(YEYE_TGT_ACCEPTED, YEYE_CAL_CALIBRATE));
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 13);
    CHECK(r && r->u.u32[8] == 2u && r->u.u16[19] == tgt_bits(YEYE_TGT_CUT, YEYE_CAL_CALIBRATE));

    /* a target hidden and shown again under its seq is one target: the
     * core's own step, as a backend that blinks its target would drive it
     * (manual mode: the test is the reader) */
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    CHECK(await_target(1, &c));
    g_e.cal.visible = false;
    yeye__tgt_track(&g_e);
    g_e.cal.visible = true;
    yeye__tgt_track(&g_e);
    finish_cal(0);
    CHECKF(count_rec((uint16_t)YEYE_REC_CAL_TARGET) == 15, "%d records", count_rec((uint16_t)YEYE_REC_CAL_TARGET));
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 14);
    CHECK(r && r->u.u32[8] == 1u && r->u.u16[19] == tgt_bits(0u, YEYE_CAL_CALIBRATE));

    /* the close on a target: written, cut */
    CHECK(yeye_cal_start(&g_e, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
    CHECK(await_target(1, &c));
    yeye_close(&g_e);
    ring_drain();
    CHECKF(count_rec((uint16_t)YEYE_REC_CAL_TARGET) == 16, "%d records", count_rec((uint16_t)YEYE_REC_CAL_TARGET));
    r = find_rec((uint16_t)YEYE_REC_CAL_TARGET, 15);
    CHECK(r && r->u.u32[8] == 1u && r->u.u16[19] == tgt_bits(YEYE_TGT_CUT, YEYE_CAL_VALIDATE));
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
    test_park();
    test_latency_feeds();
    test_warmup();
    test_cal_latency();
    test_reconnect();
    test_cap();
    test_open_claim();
    test_reconnect_spacing();
    test_slow_drag();
    test_cal_targets();
    printf("slow drag at 30 Hz feeds, 20.8 deg/s: %d saccades with the 20 ms window, 0 with 100 ms\n", g_drag_sacc_20ms);
    printf("close with a parked feed: %.1f ms (the feed released after 50 ms); open with a held claim: %.1f ms to "
           "RUNNING, the claim left held\n", g_park_close_ms, g_open_claim_ms);
    printf("fit with +100 ppm and a -900 s offset (test clock): worst %.1f ns after 10 s, %.1f ns before; fitted %.4f ppm\n",
           g_fit_err_ns, g_fit_err_early_ns, g_fit_ppm);
    if (do_measure) measure();
    if (g_fail) { printf("test_eye_mouse: %d FAILED\n", g_fail); return 1; }
    printf("test_eye_mouse: all checks passed\n");
    return 0;
}
