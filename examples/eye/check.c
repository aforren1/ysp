/* check.c - an EyeLink on ysp/eye.h: who it is, its rate, its clock.
 *
 *   eye_check [--address IP] [--dummy] [--lib PATH] [--seconds S]
 *             [--clock bracket|sdk] [--edf NAME --out PATH]
 *
 *   Opens the tracker (--address, 100.1.1.1 by default; --dummy for the
 *   library's simulation), waits up to 10 s for the link, prints the model,
 *   the library and its path, starts a recording, and then each second for
 *   S seconds (10): the measured rate, the newest gaze, the latency (the
 *   newest sample's arrival minus its t), the BRACKET map minus the SDK
 *   map, both maps' evidence, and the probes that got no reply. It sends
 *   "eye_check <n>" as a mark each second. With --edf it opens NAME on the
 *   Host PC before the recording and copies it to PATH after.
 *
 * Exit code 0 when the tracker ran and recorded; 1 when it did not connect
 * or a step failed; 2 for a usage error or no libeyelink_core.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static yeye_tracker g_e;

int main(int argc, char** argv) {
    yeye_tracker* e = &g_e;
    yeye_desc d;
    yeye_info info;
    const char* edf = NULL;
    const char* out = NULL;
    int seconds = 10, i, rc, failed = 0;
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_EYELINK;
    d.device = 1;
    d.role = "eye";
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--address") && i + 1 < argc) d.address = argv[++i];
        else if (!strcmp(argv[i], "--dummy")) d.dummy = true;
        else if (!strcmp(argv[i], "--lib") && i + 1 < argc) d.lib_path = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--clock") && i + 1 < argc) {
            const char* c = argv[++i];
            if (!strcmp(c, "sdk")) d.clock = YEYE_CLOCK_SDK;
            else if (strcmp(c, "bracket") != 0) seconds = -1;
        } else if (!strcmp(argv[i], "--edf") && i + 1 < argc) edf = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else seconds = -1;
    }
    if (seconds < 1 || (edf && !out) || (out && !edf)) {
        fprintf(stderr, "usage: eye_check [--address IP] [--dummy] [--lib PATH] [--seconds S] "
                        "[--clock bracket|sdk] [--edf NAME --out PATH]\n");
        return 2;
    }
    if (!yeye_open(e, &d)) {
        fprintf(stderr, "eye_check: %s\n", yeye_error(e));
        return strstr(yeye_error(e), "not found") || strstr(yeye_error(e), "has no") ? 2 : 1;
    }
    rc = yeye_wait_running(e, YRT_S(10));
    if (rc != YEYE_RUNNING) {
        fprintf(stderr, "eye_check: %s\n", yeye_error(e));
        yeye_close(e);
        return 1;
    }
    yeye_info_get(e, &info);
    printf("tracker: %s (version %d)%s; library %s at %s\n", info.model, info.kind, info.dummy ? ", simulation" : "",
           info.lib, info.lib_path);
    if (edf && yeye_file_open(e, edf, YRT_S(2)) != YEYE_OK) {
        fprintf(stderr, "eye_check: open %s: %s\n", edf, yeye_error(e));
        failed = 1;
    }
    if (yeye_record_start(e, YRT_S(2)) != YEYE_OK) {
        fprintf(stderr, "eye_check: record: %s\n", yeye_error(e));
        yeye_close(e);
        return 1;
    }
    for (i = 1; i <= seconds; i++) {
        yeye_stats st;
        yeye_sample s;
        char mark[32];
        memset(&s, 0, sizeof s);
        (void)yrt_sleep_ns(YRT_S(1));
        snprintf(mark, sizeof mark, "eye_check %d", i);
        if (yeye_mark(e, mark, 0) < 0) failed = 1;
        yeye_stats_get(e, &st);
        printf("%3d s  %s  %7.1f Hz  latency %6.0f us (max %6.0f)  BRACKET-SDK %+7.0f us  "
               "bracket width %4.0f spread %4.0f us  sdk spread %4.0f us  no reply %llu",
               i, yeye_state_name(st.state), st.measured_hz, (double)st.latency_ns / 1000.0,
               (double)st.latency_max_ns / 1000.0, (double)st.bracket_minus_sdk_ns / 1000.0,
               (double)st.bracket.width_ns / 1000.0, (double)st.bracket.spread_ns / 1000.0,
               (double)st.sdk.spread_ns / 1000.0, (unsigned long long)st.probe_timeouts);
        if (yeye_newest(e, &s))
            printf("  gaze L %.1f,%.1f R %.1f,%.1f", s.x[0], s.y[0], s.x[1], s.y[1]);
        printf("\n");
    }
    if (yeye_record_stop(e, YRT_S(2)) != YEYE_OK) failed = 1;
    if (edf) {
        int64_t got;
        if (yeye_file_close(e, YRT_S(5)) != YEYE_OK) failed = 1;
        got = yeye_file_receive(e, "", out, YRT_S(120));
        if (got < 0) {
            fprintf(stderr, "eye_check: receive: %s\n", yeye_error(e));
            failed = 1;
        } else {
            printf("received %lld bytes into %s\n", (long long)got, out);
        }
    }
    yeye_close(e);
    return failed;
}
