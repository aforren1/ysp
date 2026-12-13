/* ysp/eye.h against the real libeyelink_core in its simulation (dummy
 * mode): the loader finds the library and resolves every function the
 * header uses, the tracker opens, records, takes a mark and a file, and
 * closes. Needs the EyeLink Developers Kit 2.0 or later; CMake registers it
 * with ctest only when it finds libeyelink_core. Exit 0 on pass, 77 (ctest
 * SKIP_RETURN_CODE) when the library is not there.
 *
 * Linux: the caller of a manual-mode open keeps its policy (SCHED_BATCH
 * here), and the library's own thread runs SCHED_OTHER.
 *
 * `eye_sdk_test --failed-connect` (ctest test_eye_sdk_noconnect, about 8 s)
 * connects to 127.0.0.2, where no tracker answers, until two tries have
 * failed, closes, and checks that the library's thread is gone and the
 * process lives on: a failed open left that thread running, and the
 * library's unload under it ended the process (SIGSEGV).
 *
 * `eye_sdk_test --no-tracker` also opens a real connection to 100.1.1.1
 * with no tracker there, and times how long yeye_close() waits for the
 * library's connect to give up (not under ctest: it sends UDP to that
 * address). */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <string.h>
#if defined(__linux__)
#include <sched.h>
#ifndef SCHED_BATCH
#define SCHED_BATCH 3
#endif
#endif

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static yeye_tracker g_e;
static unsigned char g_ring_mem[YRT_RING_BYTES(4096)];
static yrt_ring g_ring;

#if defined(__linux__)
/* the process's threads: their count, and how many run `policy` other than
 * the caller */
static int threads(int policy, int* with_policy) {
    static int32_t ids[YEYE__TIDS];
    int n = yeye__tids(ids, YEYE__TIDS), i;
    *with_policy = 0;
    for (i = 0; i < n; i++)
        if (ids[i] != (int32_t)syscall(SYS_gettid) && sched_getscheduler((pid_t)ids[i]) == policy) (*with_policy)++;
    return n;
}
#endif

static int failed_connect(void) {
#if defined(__linux__)
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_stats st;
    int base, now, other, k;
    int64_t t0;
    base = threads(SCHED_OTHER, &other);
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_EYELINK;
    d.device = 1;
    d.address = "127.0.0.2";
    d.retry_ns = YRT_MS(100);
    d.no_elevate = true;
    if (!yeye_open(e, &d)) {
        printf("eye_sdk_test: %s\n", yeye_error(e));
        return strstr(yeye_error(e), "not found") ? 77 : 1;
    }
    t0 = yrt_now_ns();
    for (k = 0; k < 120; k++) {
        yeye_stats_get(e, &st);
        if (st.open_fails >= 2) break;
        (void)yrt_sleep_ns(YRT_MS(100));
    }
    printf("eye_sdk_test: 127.0.0.2: %u tries failed in %.1f s\n", st.open_fails, (double)(yrt_now_ns() - t0) / 1e9);
    CHECK(st.open_fails >= 2);
    CHECK(yeye_state(e) == YEYE_OPENING);
    t0 = yrt_now_ns();
    yeye_close(e);
    printf("eye_sdk_test: close waited %.0f ms\n", (double)(yrt_now_ns() - t0) / 1e6);
    (void)yrt_sleep_ns(YRT_S(2));
    now = threads(SCHED_OTHER, &other);
    printf("eye_sdk_test: threads before %d, 2 s after close %d\n", base, now);
    CHECK(now == base);
#endif
    if (g_fail) {
        printf("eye_sdk_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("eye_sdk_test: all passed\n");
    return 0;
}

int main(int argc, char** argv) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_info info;
    yeye_stats st;
    yrt_ring_desc rd;
    int rc;
    int64_t t0;
    if (argc > 1 && strcmp(argv[1], "--failed-connect") == 0) return failed_connect();
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    CHECK(yrt_ring_open(&g_ring, &rd));
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_EYELINK;
    d.device = 1;
    d.dummy = true;
    d.ring = &g_ring;
    d.screen_w = 1920;
    d.screen_h = 1080;
    d.no_elevate = true;
    t0 = yrt_now_ns();
    if (!yeye_open(e, &d)) {
        printf("eye_sdk_test: %s\n", yeye_error(e));
        if (strstr(yeye_error(e), "not found")) {
            printf("eye_sdk_test: skipped (no libeyelink_core)\n");
            return 77;
        }
        return 1;
    }
    rc = yeye_wait_running(e, YRT_S(5));
    printf("eye_sdk_test: open to RUNNING in %.1f ms\n", (double)(yrt_now_ns() - t0) / 1e6);
    CHECK(rc == YEYE_RUNNING);
    yeye_info_get(e, &info);
    printf("eye_sdk_test: %s, library %s at %s\n", info.model, info.lib, info.lib_path);
    CHECK(info.dummy);
    CHECK(info.lib[0] != '\0');
    CHECK(strcmp(info.model, "simulation") == 0);
    rc = yeye_record_start(e, YRT_S(2));
    CHECK(rc == YEYE_OK);
    CHECK(yeye_record_state(e) == YEYE_RECORD_ON);
    CHECK(yeye_mark(e, "eye_sdk_test", 0) > 0);
    CHECK(yeye_file_open(e, "ysptest", YRT_S(2)) == YEYE_OK);
    (void)yrt_sleep_ns(YRT_MS(300));
    yeye_stats_get(e, &st);
    CHECK(st.marks == 1);
    CHECK(st.samples == 0);           /* the simulation sends none */
    CHECK(st.probes == 0);            /* nor a clock to probe */
    CHECK(yeye_state(e) == YEYE_RUNNING);
    CHECK(yeye_record_stop(e, YRT_S(2)) == YEYE_OK);
    yeye_close(e);
    CHECK(yeye_state(e) == YEYE_CLOSED);

#if defined(__linux__)
    {
        /* manual mode from a SCHED_BATCH caller: the library's open asks for
         * SCHED_RR 99 and sets its caller to SCHED_OTHER, but it runs on the
         * connect helper; its thread inherits the helper's SCHED_OTHER */
        struct sched_param sp;
        int batch = 0, n;
        memset(&sp, 0, sizeof sp);
        CHECK(sched_setscheduler(0, SCHED_BATCH, &sp) == 0);
        d.manual = true;
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(5)) == YEYE_RUNNING);
        n = threads(SCHED_BATCH, &batch);
        printf("eye_sdk_test: manual mode: caller policy %d (BATCH %d), %d threads, %d other than it on BATCH\n",
               sched_getscheduler(0), SCHED_BATCH, n, batch);
        CHECK(sched_getscheduler(0) == SCHED_BATCH);
        CHECK(n >= 2);
        CHECK(batch == 0);
        yeye_stats_get(e, &st);
        CHECK(st.rt_filter);
        yeye_close(e);
        (void)sched_setscheduler(0, SCHED_OTHER, &sp);
        d.manual = false;
    }
#endif

    if (argc > 1 && strcmp(argv[1], "--no-tracker") == 0) {
        int64_t t1;
        d.dummy = false;
        d.address = "100.1.1.1";
        CHECK(yeye_open(e, &d));
        CHECK(yeye_wait_running(e, YRT_S(1)) == YEYE_ERR_TIMEOUT);
        CHECK(yeye_state(e) == YEYE_OPENING);
        t1 = yrt_now_ns();
        yeye_close(e);
        printf("eye_sdk_test: no tracker: close after 1 s of OPENING waited %.0f ms for the library's connect\n",
               (double)(yrt_now_ns() - t1) / 1e6);
    }
    if (g_fail) {
        printf("eye_sdk_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("eye_sdk_test: all passed\n");
    return 0;
}
