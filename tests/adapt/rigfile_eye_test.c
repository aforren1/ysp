/* ysp/rigfile.h's eye glue into a real yeye_open(): ysp/eye.h's
 * implementation with the fake libeyelink_core compiled in
 * (desc.eyelink_fns), so the address that the library gets is the one
 * the rig profile's key names. Also a Pupil Core desc to a port with no
 * listener on [::1] and 127.0.0.1: accepted by yeye_open(), not RUNNING,
 * and closed. tests/adapt/rigfile_test.c checks the glue's fields.
 * Self-checking: exit 0 on pass. Real time and threads, about 1 s. */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include "eye_fake_eyelink.h"
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"

#include <stdio.h>
#include <string.h>

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static const char PROFILE[] =
    "{\"format\": \"ysp-rig 1\", \"rig\": \"r\", \"written\": \"2026-12-13T10:00:00Z\", \"roles\": {\n"
    " \"gaze\": {\"family\": \"eyelink\", \"key\": \"eyelink:100.1.1.7\",\n"
    "          \"options\": {\"clock\": \"sdk\", \"max_width_s\": 0.004}},\n"
    " \"core6\": {\"family\": \"pupil_core\", \"key\": \"pupil_core:[::1]:1\"},\n"
    " \"core4\": {\"family\": \"pupil_core\", \"key\": \"pupil_core:127.0.0.1:1\"}\n"
    "}}\n";

static yrig_profile g_p;
static yeye_tracker g_e;   /* about 350 KB: static */
static yeye_eyelink_fns g_fns;

static int64_t host_now(void) { return yrt_now_ns(); }

static void core_refused(const char* role) {
    yeye_desc d;
    char err[256];
    int64_t t0;
    memset(&d, 0, sizeof d);
    d.device = 2;
    d.no_elevate = true;
    d.retry_ns = YRT_S(10);   /* one try in this test's time */
    CHECK(yrig_eye_desc(&g_p, role, &d, err, sizeof err) == YRIG_OK);
    CHECK(d.backend == YEYE_BACKEND_PUPIL_CORE && d.port == 1);
    CHECK(yeye_open(&g_e, &d));
    CHECK(yeye_wait_running(&g_e, YRT_MS(300)) != YEYE_RUNNING);
    t0 = yrt_now_ns();
    yeye_close(&g_e);
    CHECK(yrt_now_ns() - t0 < YRT_S(2));
    printf("  %s (%s): not RUNNING, as no listener answers; error \"%s\"\n", role, d.address, yeye_error(&g_e));
}

int main(void) {
    yeye_desc d;
    yeye_info info;
    char err[256];
    fake_el* F;
    printf("%s, %s\n", yrig_version(), yeye_version());
    CHECK(yrig_parse(&g_p, PROFILE, strlen(PROFILE), NULL, err, sizeof err) == YRIG_OK);

    /* EyeLink: the profile's address reaches set_eyelink_address() */
    fake_el_fill(&g_fns);
    F = fake_el_get_state();
    F->now = host_now;
    fake_el_reset();
    memset(&d, 0, sizeof d);
    d.screen_w = 1920;   /* the experiment's */
    d.screen_h = 1080;
    d.no_elevate = true;
    d.retry_ns = YRT_MS(100);
    d.eyelink_fns = &g_fns;
    CHECK(yrig_eye_desc(&g_p, "gaze", &d, err, sizeof err) == YRIG_OK);
    /* the role's index is the caller's: yeye_open() refuses a desc
     * without it, before the library is called */
    CHECK(!yeye_open(&g_e, &d));
    CHECK(strstr(yeye_error(&g_e), "desc.device must be > 0") != NULL && F->address[0] == '\0');
    d.device = 1;
    CHECK(yeye_open(&g_e, &d));
    CHECK(yeye_wait_running(&g_e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(strcmp(F->address, "100.1.1.7") == 0);
    yeye_info_get(&g_e, &info);
    CHECK(info.backend == YEYE_BACKEND_EYELINK && !info.dummy);
    /* EyeLink reports no serial, and its key takes none: the glue gives
     * none, which yeye_open() would refuse on EyeLink */
    CHECK(info.serial[0] == '\0' && d.serial == NULL);
    yeye_close(&g_e);
    CHECK(F->opens == 1 && F->closes == 1);
    printf("  gaze: RUNNING, the library got %s\n", F->address);

    /* a key edited in memory: the glue refuses, the library sees nothing */
    strcpy(yrig_find(&g_p, "gaze")->key, "eyelink:100.1.1.8");
    F->address[0] = '\0';
    memset(&d, 0, sizeof d);
    CHECK(yrig_eye_desc(&g_p, "gaze", &d, err, sizeof err) == YRIG_ERR_FORMAT);
    CHECK(strstr(err, "roles.gaze.key: changed in memory") != NULL);
    CHECK(d.address == NULL && F->address[0] == '\0' && F->opens == 1);
    CHECK(yrig_bind(&g_p, "gaze", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.8") == YRIG_OK);
    d.device = 1;
    d.no_elevate = true;
    d.eyelink_fns = &g_fns;
    CHECK(yrig_eye_desc(&g_p, "gaze", &d, err, sizeof err) == YRIG_OK);
    CHECK(yeye_open(&g_e, &d));
    CHECK(yeye_wait_running(&g_e, YRT_S(2)) == YEYE_RUNNING);
    CHECK(strcmp(F->address, "100.1.1.8") == 0);
    yeye_close(&g_e);

    /* Pupil Core on IPv6 and IPv4, no listener */
    core_refused("core6");
    core_refused("core4");

    if (g_fail) {
        printf("rigfile_eye_test: %d of %d checks FAILED\n", g_fail, g_checks);
        return 1;
    }
    printf("rigfile_eye_test: all %d checks passed\n", g_checks);
    return 0;
}
