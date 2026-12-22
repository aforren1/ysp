/* audio_pulse_test.c - ysp/audio.h's PulseAudio position source on a real
 * sound server.
 *
 * Needs a PulseAudio server (or PipeWire's PulseAudio service) and plays
 * 10 s of silence, so ctest does not run it. CMake builds it as
 * test_audio_pulse on Linux with miniaudio; the mutation list
 * (tests/mutate/audio.toml, pulse-*) runs it.
 *
 *   1. A 16-bit project at the default sink's rate opens on
 *      YAU_BACKEND_PULSE (a float project is refused where the sink runs
 *      s16, docs/audio.md "The sink's sample format"). The sink's rate is the
 *      one it runs now: PulseAudio moves an idle sink between its default
 *      and alternate rates (44100, 48000 here), so a fixed rate failed
 *      the open after another program's stream had moved it.
 *   2. The position source is the device (PulseAudio's stream timing info),
 *      and the OS claim names it.
 *   3. Over 10 s: no underrun or halt, the fit's spread under 20 us (2.7
 *      to 4.9 us measured; without the sink's latency subtracted 58 to 70
 *      us; callback times 450 to 620 us), the drift within 100 ppm.
 *   4. The fit is on the ysp_rt clock and not ahead of the frames written:
 *      the frame written last plays after now, and within 1 s.
 *   5. v0.10.1: the waits on the server read the clock before they look.
 *      A stall at a clock read inside a wait sleeps 100 ms (the server's
 *      reply comes in) and moves the header's clock 3 s on, past the
 *      wait's 2 s end, as a caller preempted there would find it. A sink
 *      list's wait (pulse-17) and the connect's (pulse-18, stalled while
 *      the context sets its name, one reply from READY) still succeed.
 *      The connect tries until a clock read finds the context there, up
 *      to 300 times; when none does, that case says SKIP and passes.
 *      Not in ctest or CI: run by hand.
 *
 * Exit 0 on pass, 1 on a failed check; 0 with "SKIP" when no PulseAudio
 * server answers, unless YAU_PULSE_TEST_REQUIRE=1 (the mutation list).
 */
/* the header's clock (a test seam), g_skew ahead of ysp/rt.h's; the
 * stall of case 5 moves it */
static long long pt_now(void);
#define YAU__NOW() ((int64_t)pt_now())
#define YSP_AUDIO_IMPLEMENTATION
#include "ysp/audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "audio_pulse_test: FAIL line %d: %s\n", __LINE__, #c); g_failures++; } } while (0)

/* Case 5's stall: at the clock read g_stall_read counts down to (-1 none),
 * or at the first read with the context of g_stall_pac in state 3
 * (SETTING_NAME). */
static int64_t g_skew;
static int g_stall_read = -1, g_stall_hits;
static yau__pac* g_stall_pac;
static yau__pa_state_fn g_ctx_state;
static void stall(void) {
    g_stall_read = -1;
    g_stall_pac = NULL;
    g_stall_hits++;
    yrt_sleep_ns(YRT_MS(100));
    g_skew += 3000000000LL;
}
static long long pt_now(void) {
    if (g_stall_read >= 0 && g_stall_read-- == 0) stall();
    if (g_stall_pac && g_stall_pac->c && g_ctx_state && g_ctx_state(g_stall_pac->c) == 3) stall();
    return (long long)(yrt_now_ns() + g_skew);
}

#if YAU_VERSION_MAJOR > 0 || YAU_VERSION_MINOR > 10 || (YAU_VERSION_MINOR == 10 && YAU_VERSION_PATCH >= 1)
static void test_wait_stall(void) {
    yau__pac p;
    yau__pa_scan sc;
    void* op;
    int ok, hit, k;
    ma_handle lib = ma_dlopen(NULL, "libpulse.so.0");
    g_ctx_state = lib ? (yau__pa_state_fn)ma_dlsym(NULL, lib, "pa_context_get_state") : NULL;
    CHECK(g_ctx_state != NULL);

    /* the sink list: the stall at the wait's second clock read, after its
     * first look, while the request is out (pulse-17). The first run of
     * the main loop writes the request; the reply comes back after that
     * run ends (0 of 300 replies came within it here, 0 of 600 in a second
     * measurement), so it comes in the stall, and hit == 1 holds */
    CHECK(yau__pac_open(&p));
    if (p.c) {
        memset(&sc, 0, sizeof sc);
        sc.p = &p;
        sc.is_sink = 1;
        op = p.sinks(p.c, yau__pa_scan_cb, &sc);
        g_stall_hits = 0;
        g_stall_read = 1;
        ok = yau__pac_wait(&p, &op, 1);
        hit = g_stall_hits;
        g_stall_read = -1;
        g_skew = 0;
        CHECK(hit == 1);
        CHECK(ok);
        CHECK(sc.n > 0);
        printf("wait stall: sink list %s, %d sinks\n", ok ? "done" : "FAILED", sc.n);
        yau__pac_close(&p);
    }

    /* the connect: stalled with the name sent, the reply in the stall
     * (pulse-18, pulse-19). A connect often goes from AUTHORIZING to READY
     * in one run of the main loop, with no clock read in SETTING_NAME: 46
     * of 300 connects had one in one minute, 66 and 128 of 200 in others.
     * So it tries up to 300 times, and says SKIP, not FAIL, when no clock
     * read found the context there (then the case checked nothing) */
    for (k = 0; k < 300; k++) {
        g_stall_hits = 0;
        g_stall_pac = &p;
        ok = yau__pac_open(&p);
        hit = g_stall_hits;
        g_stall_pac = NULL;
        g_skew = 0;
        if (hit || !ok) break;
        yau__pac_close(&p);
    }
    if (ok && !hit) {
        printf("wait stall: SKIP the connect's stall: in %d connects no clock read found the context setting its "
               "name\n", k);
    } else {
        CHECK(hit == 1);
        CHECK(ok);
        printf("wait stall: connect %s, try %d\n", ok ? "done" : "FAILED", k + 1);
        if (ok) yau__pac_close(&p);
    }
    if (lib) ma_dlclose(NULL, lib);
}
#endif

int main(void) {
    static yau_audio au;
    yau_desc d;
    yau_caps c;
    char line[512];
    int64_t end, t_now, t_last;
    const char* req = getenv("YAU_PULSE_TEST_REQUIRE");
    memset(&d, 0, sizeof d);
    d.backend = YAU_BACKEND_PULSE;
    d.format.sample = YAU_S16;
    {
        char r[32] = "";
        FILE* f = popen("pactl list short sinks 2>/dev/null | awk -v s=\"$(pactl get-default-sink 2>/dev/null)\" "
                        "'$2==s {for (i = 1; i <= NF; i++) if ($i ~ /Hz$/) print $i}' | tr -dc 0-9", "r");
        if (f) { if (!fgets(r, sizeof r, f)) r[0] = 0; pclose(f); }
        d.format.rate = (uint32_t)atoi(r);   /* 0: the header's 48000 */
    }
    /* a first open after the sink was suspended (an AUTO run before this
     * one) runs 3 s and closes: just after a resume PulseAudio's latency
     * estimate moved, and the fit's spread was 52 and 101 us in two runs */
    if (yau_open(&au, &d)) {
        int64_t w = yrt_now_ns() + 3000000000LL;
        while (yrt_now_ns() < w) { (void)yau_update(&au); yrt_sleep_ns(YRT_MS(20)); }
        yau_close(&au);
    }
    if (!yau_open(&au, &d)) {
        if (req && req[0] == '1') {
            fprintf(stderr, "audio_pulse_test: FAIL open: %s\n", yau_error(&au));
            return 1;
        }
        printf("audio_pulse_test: SKIP (%s)\n", yau_error(&au));
        return 0;
    }
    end = yrt_now_ns() + 10000000000LL;
    while (yrt_now_ns() < end) {
        (void)yau_update(&au);
        yrt_sleep_ns(YRT_MS(20));
    }
    (void)yau_update(&au);
    yau_get_caps(&au, &c);
    yau_describe(&au, line, sizeof line);
    printf("%s\n", line);
    printf("pos_source %d, drift %+.2f ppm, spread %.1f us, xruns %u\n", (int)c.pos_source, c.drift_ppm,
           c.fit_spread_ns / 1e3, (unsigned)c.xruns);
    CHECK(c.pos_source == YAU_POS_DEVICE);
    CHECK(strstr(line, "pulse:timing-info") != NULL);
#if YAU_VERSION_MINOR >= 10
    {   /* v0.10.0: the sink the stream went to, by its name, which is the
         * server's default here (no desc.device) */
        char sink[256] = { 0 };
        FILE* f = popen("pactl get-default-sink 2>/dev/null", "r");
        if (f) { if (!fgets(sink, sizeof sink, f)) sink[0] = 0; pclose(f); }
        sink[strcspn(sink, "\r\n")] = 0;
        printf("id '%s', the server's default sink '%s'\n", c.id, sink);
        CHECK(c.id[0] != 0 && strstr(line, " id=''") == NULL);
        if (sink[0]) CHECK(strcmp(c.id, sink) == 0);
    }
#endif
    CHECK(c.xruns == 0);
    CHECK(c.fit_spread_ns > 0 && c.fit_spread_ns < 20000);
    CHECK(fabs(c.drift_ppm) < 100);
    /* the last frame written is still ahead of the output, and on the
     * ysp_rt clock: within the buffer and the sink's latency of now */
    t_now = yrt_now_ns();
    t_last = yau_time_of(&au, au.w);
    printf("frame written last plays %.2f ms from now\n", (double)(t_last - t_now) / 1e6);
    CHECK(t_last > t_now);
    CHECK(t_last < t_now + 1000000000LL);
    yau_close(&au);
#if YAU_VERSION_MAJOR > 0 || YAU_VERSION_MINOR > 10 || (YAU_VERSION_MINOR == 10 && YAU_VERSION_PATCH >= 1)
    test_wait_stall();
#endif
    if (g_failures) return 1;
    printf("audio_pulse_test: all checks passed\n");
    return 0;
}
