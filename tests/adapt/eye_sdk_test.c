/* ysp/eye.h against the real libeyelink_core in its simulation (dummy
 * mode): the loader finds the library and resolves every function the
 * header uses, the tracker opens, records, takes a mark and a file, and
 * closes. Needs the EyeLink Developers Kit 2.0 or later; CMake registers it
 * with ctest only when it finds libeyelink_core. Exit 0 on pass, 77 (ctest
 * SKIP_RETURN_CODE) when the library is not there.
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

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static yeye_tracker g_e;
static unsigned char g_ring_mem[YRT_RING_BYTES(4096)];
static yrt_ring g_ring;

int main(int argc, char** argv) {
    yeye_desc d;
    yeye_tracker* e = &g_e;
    yeye_info info;
    yeye_stats st;
    yrt_ring_desc rd;
    int rc;
    int64_t t0;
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
