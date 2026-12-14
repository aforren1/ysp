/* eye_mouse_fuzz.c - fuzz target for ysp/eye.h's mouse emulation backend
 * (YEYE_BACKEND_MOUSE): the knobs, yeye_mouse_feed() with any float and
 * time a binding may pass, and the generator, the detector and the
 * calibration behind them. One tracker in manual mode on a test clock;
 * each input resets the backend with its knobs and runs its operations:
 *   bytes 0 to 23   the knobs (rate, eyes, ppd, noise, offsets, dropout,
 *                   latency, clock offset, drift, threshold, window, seed);
 *                   knobs the backend refuses end the input
 *   then ops, each a byte and its payload:
 *     0  feed: x, y (raw float bits), a time step (int16, 10 us units, 0:
 *        now), flags (a byte)
 *     1  advance the clock (uint16, 10 us units) and poll
 *     2  a calibration start (a byte: what), x, y (raw float bits)
 *     3  accept   4  stop   5  a mark (uint16, 10 us before now)
 *     6  poll     7  recording on or off (a byte)
 * Checks on every sample: seq increments by 1; dev_ns by the sample
 * period (floor or ceil of 1e9 / rate); t never after the clock (the
 * clamp), and without drift the device clock's own time to 1 ns once the
 * fit has a map (sparse probes under a drift may move t back at a refit:
 * the fit's, not the backend's); flags within the defined bits; a valid
 * eye's x and y finite. On every event: a control and a type the backend
 * makes; a fixation's or saccade's position finite. A failed check
 * aborts.
 *
 * Self-driven, as tests/fuzz/eye_fuzz.c (gcc; on this kernel ASan needs
 * setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/eye_mouse_fuzz.c -o eye_mouse_self -lm -ldl -lpthread && setarch -R ./eye_mouse_self 1000000
 * N = 0 runs each seed once (ctest eye_mouse_fuzz_seeds). libFuzzer:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/eye_mouse_fuzz.c -o eye_mouse_fuzz
 * Replay of files: -DYSP_FUZZ_REPLAY, the files as arguments.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A failed check names its line, then aborts. */
#define FAIL() do { fprintf(stderr, "eye_mouse_fuzz: check failed at line %d\n", __LINE__); abort(); } while (0)

static yeye_tracker g_e;
static unsigned char g_stream_mem[YEYE_STREAM_BYTES(4096)];
static yeye_stream g_stream;
static volatile int64_t g_clock = 1000000000000LL;
static int g_open = 0;
static unsigned long long g_ok, g_runs, g_samples, g_events;

#if defined(_MSC_VER) && !defined(__clang__)
static int64_t clk_now(void* ctx) { (void)ctx; return (int64_t)_InterlockedOr64((volatile __int64*)&g_clock, 0); }
static void clk_add(int64_t d) { (void)_InterlockedExchangeAdd64((volatile __int64*)&g_clock, d); }
#else
static int64_t clk_now(void* ctx) { (void)ctx; return __atomic_load_n(&g_clock, __ATOMIC_ACQUIRE); }
static void clk_add(int64_t d) { (void)__atomic_fetch_add(&g_clock, d, __ATOMIC_ACQ_REL); }
#endif

static void sink(void* ctx, const yin_event* ev) {
    (void)ctx;
    g_events++;
    if (ev->kind != YIN_KIND_EYE) FAIL();
    if (ev->control == YIN_EYE_GAZE) {
        if (ev->type != YIN_PROXIMITY) FAIL();
    } else if (ev->control == YIN_EYE_FIXATION || ev->control == YIN_EYE_SACCADE) {
        if (ev->type != YIN_PRESS && ev->type != YIN_RELEASE) FAIL();
        if (!(ev->x == ev->x) || !(ev->y == ev->y)) FAIL();   /* a seen eye's position */
    } else if (ev->control == YIN_EYE_BLINK) {
        if (ev->type != YIN_PRESS && ev->type != YIN_RELEASE) FAIL();
    } else {
        FAIL();
    }
}

static int open_once(void) {
    yeye_desc d;
    int i;
    if (g_open) return 1;
    yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem);
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_MOUSE;
    d.device = 1;
    d.manual = true;
    d.now = clk_now;
    d.stream = &g_stream;
    d.sink = sink;
    d.screen_w = 1920;
    d.screen_h = 1080;
    d.no_elevate = true;
    if (!yeye_open(&g_e, &d)) return 0;
    for (i = 0; i < 5000 && yeye_poll(&g_e) != YEYE_RUNNING; i++) (void)yrt_sleep_ns(YRT_MS(1));
    g_open = yeye_state(&g_e) == YEYE_RUNNING;
    return g_open;
}

static uint16_t u16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t u32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static float f32(const uint8_t* p) { uint32_t v = u32(p); float f; memcpy(&f, &v, 4); return f; }

static uint32_t g_last_seq;
static int64_t g_last_dev;
static int g_have_last;

static void check_samples(const yeye__mb* b) {
    int rate = b->k.rate_hz;
    yeye_sample s[64];
    int n, i, k;
    int64_t lo = 1000000000LL / rate, hi = lo + (1000000000LL % rate ? 1 : 0);
    while ((n = yeye_stream_read(&g_stream, s, 64)) > 0) {
        for (i = 0; i < n; i++) {
            g_samples++;
            if (s[i].flags & ~(YEYE_LEFT | YEYE_RIGHT | YEYE_SDK_TIME | YEYE_HOST_TIME)) FAIL();
            for (k = 0; k < 2; k++)
                if ((s[i].flags & (k ? YEYE_RIGHT : YEYE_LEFT)) &&
                    !(s[i].x[k] - s[i].x[k] == 0.0f && s[i].y[k] - s[i].y[k] == 0.0f))
                    FAIL();
            if (g_have_last) {
                int64_t dd = s[i].dev_ns - g_last_dev;
                if (s[i].seq != g_last_seq + 1u || dd < lo || dd > hi) FAIL();
            }
            if (s[i].t > clk_now(NULL)) FAIL();
            if (b->k.drift_ppm == 0.0 && !(s[i].flags & YEYE_HOST_TIME) && llabs(s[i].t - yeye__mb_host(b, s[i].dev_ns)) > 1)
                FAIL();
            g_have_last = 1;
            g_last_seq = s[i].seq;
            g_last_dev = s[i].dev_ns;
        }
    }
}

static void run_one(const uint8_t* p, size_t n) {
    yeye_mouse_desc m;
    yeye__mb* b;
    size_t i;
    int polls = 0;
    if (n < 24 || !open_once()) return;
    g_runs++;
    memset(&m, 0, sizeof m);
    m.rate_hz = u16(p) % 2101;                       /* 2001 to 2100: refused */
    m.eyes = p[2] & 7u;                              /* 4 and up: refused */
    m.ppd = (float)u16(p + 3) / 16.0f;
    m.noise_px = (float)p[5] / 4.0f;
    m.offset_x = (float)(int16_t)u16(p + 6) / 4.0f;
    m.offset_y = (float)(int16_t)u16(p + 8) / 4.0f;
    m.dropout = (float)p[10] / 200.0f;               /* above 1: refused */
    m.latency_ns = (int64_t)(u16(p + 11) % 1100) * YRT_MS(1);
    m.clock_offset_ns = (int64_t)(int32_t)u32(p + 13) * YRT_MS(1);
    m.drift_ppm = (double)(int16_t)u16(p + 17) / 16.0;
    m.sacc_deg_s = (float)u16(p + 19) / 64.0f;
    m.vel_window_ns = (int64_t)p[21] * YRT_MS(1);
    m.seed = u16(p + 22);
    g_e.d.mouse = &m;
    if (yeye__mb_load(&g_e) != YEYE_OK) return;     /* knobs refused */
    g_ok++;
    b = yeye__mb_of(&g_e);
    (void)yeye__mb_connect(&g_e, &g_e.info);
    /* a new device clock: the fits start over, as at a reconnect */
    yeye__fits_open(&g_e);
    g_e.prox = g_e.prox_known = 0;
    g_e.next_probe = g_e.next_bracket = 0;   /* a pair before the first sample, as at a connect */
    g_have_last = 0;
    {
        yeye_sample junk[64];
        while (yeye_stream_read(&g_stream, junk, 64) > 0) {}
    }
    for (i = 24; i < n && polls < 4000;) {
        uint8_t op = (uint8_t)(p[i++] & 7u);
        switch (op) {
        case 0:
            if (i + 11 > n) return;
            {
                int16_t dt = (int16_t)u16(p + i + 8);
                int64_t t = dt == 0 ? 0 : clk_now(NULL) + (int64_t)dt * YRT_US(10);
                (void)yeye_mouse_feed(&g_e, f32(p + i), f32(p + i + 4), t < 0 ? -t : t, (uint32_t)p[i + 10] & 7u);
            }
            i += 11;
            break;
        case 1:
            if (i + 2 > n) return;
            clk_add((int64_t)u16(p + i) * YRT_US(10));
            i += 2;
            (void)yeye_poll(&g_e);
            polls++;
            check_samples(b);
            break;
        case 2:
            if (i + 9 > n) return;
            (void)yeye_cal_start(&g_e, 1 + p[i] % 3, f32(p + i + 1), f32(p + i + 5));
            i += 9;
            break;
        case 3: (void)yeye_cal_accept(&g_e); break;
        case 4: (void)yeye_cal_stop(&g_e); break;
        case 5:
            if (i + 2 > n) return;
            {
                int64_t t = clk_now(NULL) - (int64_t)u16(p + i) * YRT_US(10);
                (void)yeye_mark(&g_e, "m", t > 0 ? t : 0);
            }
            i += 2;
            break;
        case 6:
            (void)yeye_poll(&g_e);
            polls++;
            check_samples(b);
            break;
        default:
            if (i + 1 > n) return;
            if (p[i++] & 1) (void)yeye_record_start(&g_e, 0);
            else (void)yeye_record_stop(&g_e, 0);
            break;
        }
    }
    clk_add(YRT_MS(5));
    (void)yeye_poll(&g_e);
    check_samples(b);
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    run_one(data, size);
    return 0;
}

#if defined(YSP_FUZZ_SELF) || defined(YSP_FUZZ_SEEDS)
static size_t put_f(uint8_t* o, float f) { memcpy(o, &f, 4); return 4; }
static size_t put_u16(uint8_t* o, unsigned v) { o[0] = (uint8_t)v; o[1] = (uint8_t)(v >> 8); return 2; }

/* Seeds: valid knobs (variant v) and a script: feeds, steps, a
 * calibration with accepts, a blink, marks. */
static size_t seed(int v, uint8_t* o, size_t cap) {
    size_t n = 0;
    int k;
    memset(o, 0, 24);
    put_u16(o, v % 4 == 0 ? 1000 : v % 4 == 1 ? 250 : v % 4 == 2 ? 2000 : 0);
    o[2] = (uint8_t)(v % 3);
    put_u16(o + 3, 36 * 16);
    o[5] = (uint8_t)(v & 1 ? 8 : 0);
    put_u16(o + 6, v & 2 ? 40 : 0);
    o[10] = (uint8_t)(v & 4 ? 10 : 0);
    put_u16(o + 11, v & 8 ? 30 : 0);
    put_u16(o + 17, (unsigned)(v & 1 ? 1600 : 0));
    n = 24;
    for (k = 0; k < 40 && n + 32 < cap; k++) {
        o[n++] = 0;
        n += put_f(o + n, 100.0f + 20.0f * (float)k);
        n += put_f(o + n, 500.0f);
        n += put_u16(o + n, 0);
        o[n++] = (uint8_t)(k == 20 ? YEYE_FEED_BLINK : k == 30 ? YEYE_FEED_LOST : 0);
        o[n++] = 1;
        n += put_u16(o + n, 300 + 50 * (k % 3));   /* 3 to 4 ms */
        if (k == 5) { o[n++] = 2; o[n++] = (uint8_t)(v % 3); n += put_f(o + n, 960.0f); n += put_f(o + n, 540.0f); }
        if (k > 5 && k < 16) o[n++] = 3;
        if (k == 17) o[n++] = 3;
        if (k == 10) { o[n++] = 5; n += put_u16(o + n, 100); }
        if (k == 12) { o[n++] = 7; o[n++] = 1; }
    }
    return n;
}
#endif

#if defined(YSP_FUZZ_REPLAY)
int main(int argc, char** argv) {
    static uint8_t b[1 << 16];
    int i;
    for (i = 1; i < argc; i++) {
        FILE* fh = fopen(argv[i], "rb");
        size_t n;
        if (!fh) continue;
        n = fread(b, 1, sizeof b, fh);
        fclose(fh);
        run_one(b, n);
    }
    printf("eye_mouse_fuzz replay: %d files\n", argc - 1);
    return 0;
}
#elif defined(YSP_FUZZ_SELF)
static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint64_t mix(void) {
    uint64_t z = (g_rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
int main(int argc, char** argv) {
    static uint8_t buf[1 << 12];
    long long per = argc > 1 ? atoll(argv[1]) : 100000, it;
    if (argc > 2) g_rng = (uint64_t)strtoull(argv[2], NULL, 10);
    if (!open_once()) { printf("eye_mouse_fuzz: the tracker did not open\n"); return 1; }
    if (per == 0) {
        int i;
        for (i = 0; i < 32; i++) run_one(buf, seed(i, buf, sizeof buf));
        printf("eye_mouse_fuzz: 32 seeds, %llu samples, %llu events\n", g_samples, g_events);
        yeye_close(&g_e);
        return 0;
    }
    for (it = 0; it < per; it++) {
        size_t n, k;
        uint64_t m = mix();
        if (m % 8 == 0) {
            n = 24 + (size_t)(mix() % 1024);
            for (k = 0; k < n; k++) buf[k] = (uint8_t)mix();
        } else {
            int edits = 1 + (int)(mix() % 8), e;
            n = seed((int)((m >> 8) % 32u), buf, sizeof buf);
            for (e = 0; e < edits; e++) {
                size_t at = (size_t)(mix() % n);
                switch (mix() % 6) {
                case 0: case 1: buf[at] = (uint8_t)mix(); break;
                case 2: buf[at] ^= (uint8_t)(1u << (mix() % 8)); break;
                case 3: if (n + 1 < sizeof buf) { memmove(buf + at + 1, buf + at, n - at); buf[at] = (uint8_t)mix(); n++; } break;
                case 4: if (n > 25) { memmove(buf + at, buf + at + 1, n - at - 1); n--; } break;
                default: if (at > 24) n = at; break;
                }
            }
        }
        run_one(buf, n);
    }
    printf("eye_mouse_fuzz: %lld inputs, %llu with knobs the backend took, %llu samples, %llu events\n", per, g_ok,
           g_samples, g_events);
    yeye_close(&g_e);
    return 0;
}
#elif defined(YSP_FUZZ_SEEDS)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 12];
    int i;
    if (argc < 2) { fprintf(stderr, "usage: seeds DIR\n"); return 1; }
    for (i = 0; i < 32; i++) {
        char path[1024];
        FILE* f;
        size_t n = seed(i, buf, sizeof buf);
        snprintf(path, sizeof path, "%s/mouse_seed_%02d", argv[1], i);
        f = fopen(path, "wb");
        if (!f) return 1;
        fwrite(buf, 1, n, f);
        fclose(f);
    }
    return 0;
}
#endif
