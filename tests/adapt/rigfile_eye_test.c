/* ysp/rigfile.h's eye glue into a real yeye_open(): ysp/eye.h's
 * implementation with the fake libeyelink_core compiled in
 * (desc.eyelink_fns), so the address that the library gets is the one
 * the rig profile's key names. Also a Pupil Core desc to a port with no
 * listener on [::1] and 127.0.0.1: accepted by yeye_open(), not RUNNING,
 * and closed. A mouse role (v0.8.0) RUNNING with its source's tier SIM
 * kept, and a webcam role whose glue-filled descs pass ysp/eye.h's checks
 * and stop at the runtime's load (none at the path given). The EyeLink
 * role's commands and restore lists (v0.11.0) reach the library: the
 * commands at the connect, the saved value at the close.
 * tests/adapt/rigfile_test.c checks the glue's fields.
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
    "          \"options\": {\"clock\": \"sdk\", \"max_width_s\": 0.004,\n"
    "                      \"commands\": [\"calibration_type = HV5\", \"heuristic_filter = 1 2\"],\n"
    "                      \"restore\": [\"sample_rate\"]}},\n"
    " \"core6\": {\"family\": \"pupil_core\", \"key\": \"pupil_core:[::1]:1\"},\n"
    " \"core4\": {\"family\": \"pupil_core\", \"key\": \"pupil_core:127.0.0.1:1\"},\n"
    " \"emu\": {\"family\": \"mouse\", \"key\": \"mouse:\"},\n"
    " \"cam\": {\"family\": \"webcam\", \"key\": \"webcam:Cam\",\n"
    "          \"options\": {\"camera_size\": [640, 480], \"threads\": 1, \"workers\": 1, \"cpus\": [0]}}\n"
    "}, \"view\": {\"distance_mm\": 570, \"width_mm\": 518.4, \"width_px\": 1920}}\n";

static yrig_profile g_p;
static yeye_tracker g_e;   /* about 396 KB: static */
static yeye_eyelink_fns g_fns;

static int64_t host_now(void) { return yrt_now_ns(); }

static int cmd_at(const fake_el* F, const char* text) {
    int k;
    for (k = 0; k < F->n_cmds; k++)
        if (strcmp(F->cmds[k], text) == 0) return k;
    return -1;
}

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
    {
        /* the commands in the list's order; the saved value back at the
         * close, after the command that changed it */
        char v[32];
        int a = cmd_at(F, "calibration_type = HV5"), b = cmd_at(F, "heuristic_filter = 1 2");
        CHECK(a >= 0 && b == a + 1);
        CHECK(yeye_eyelink_saved(&g_e, 0, v, sizeof v) == YEYE_OK);
        snprintf(err, sizeof err, "sample_rate = %s", v);
        CHECK(yeye_command(&g_e, "sample_rate = 250", NULL, 0, YRT_S(1)) == YEYE_OK);
        yeye_close(&g_e);
        CHECK(cmd_at(F, err) > cmd_at(F, "sample_rate = 250") && cmd_at(F, "sample_rate = 250") > b);
        printf("  gaze: commands at the connect, \"%s\" at the close\n", err);
    }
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

    /* the mouse emulation: no device, RUNNING; its tier SIM kept */
    {
        yeye_mouse_desc m;
        yin_source src;
        memset(&d, 0, sizeof d);
        memset(&m, 0, sizeof m);
        d.device = 3;
        d.no_elevate = true;
        d.screen_w = 1920;
        d.screen_h = 1080;
        m.ppd = (float)yrig_ppd(&g_p);   /* the program's knob, from the rig's view */
        d.mouse = &m;
        CHECK(yrig_eye_desc(&g_p, "emu", &d, err, sizeof err) == YRIG_OK);
        CHECK(yeye_open(&g_e, &d));
        CHECK(yeye_wait_running(&g_e, YRT_S(2)) == YEYE_RUNNING);
        yeye_info_get(&g_e, &info);
        CHECK(info.backend == YEYE_BACKEND_MOUSE);
        src = yrig_source_role(&g_p, "emu", yeye_source(&g_e));
        CHECK(src.tier == YIN_TIER_SIM);
        yeye_close(&g_e);
        printf("  emu: RUNNING on the mouse emulation, tier SIM\n");
    }

    /* the webcam: the glue's descs pass ysp/eye.h's checks; the open stops
     * at the runtime's load. A desc ysp/eye.h refuses fails before it. */
    {
        yeye_cam_desc c;
        memset(&d, 0, sizeof d);
        memset(&c, 0, sizeof c);
        d.device = 4;
        d.no_elevate = true;
        d.screen_w = 1920;
        d.screen_h = 1080;
        d.lib_path = "/nonexistent/ysp-rigfile-eye-test/libonnxruntime.so";
        c.model_dir = "/nonexistent/ysp-rigfile-eye-test/models";
        CHECK(yrig_eye_desc(&g_p, "cam", &d, err, sizeof err) == YRIG_OK);
        CHECK(yrig_eye_cam_desc(&g_p, "cam", &c, err, sizeof err) == YRIG_OK);
        CHECK(d.backend == YEYE_BACKEND_WEBCAM && c.max_w == 640 && c.workers == 1 && c.cpus[0] == 1u && c.ppd > 0.0f);
        d.cam = &c;
        CHECK(!yeye_open(&g_e, &d));
        CHECK(strstr(yeye_error(&g_e), "desc.cam") == NULL);
        printf("  cam: the descs taken; the open stops at \"%s\"\n", yeye_error(&g_e));
        c.workers = 3;   /* outside ysp/eye.h's range: refused before the load */
        CHECK(!yeye_open(&g_e, &d));
        CHECK(strstr(yeye_error(&g_e), "desc.cam") != NULL);
    }

    if (g_fail) {
        printf("rigfile_eye_test: %d of %d checks FAILED\n", g_fail, g_checks);
        return 1;
    }
    printf("rigfile_eye_test: all %d checks passed\n", g_checks);
    return 0;
}
