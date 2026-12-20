/* Compile check: ysp/eye.h as a C translation unit, with its implementation
 * (which implements ysp/rt.h). CMake and CI build this as C11 and as C99
 * with warnings as errors; eye.cpp builds the same source as C++17. It
 * opens libeyelink_core from a path that does not exist (the loader must
 * report it, not crash), opens Neon without the phone's address
 * (refused), opens the mouse emulation with a rate it refuses (and gives
 * the closed instance a target onset, refused), opens the
 * webcam without ONNX Runtime (refused) and with an OrtApiBase without
 * GetApi (refused), opens Core with dummy and EyeLink with a port (both
 * refused), reads the stats of a closed instance, and lays out a stream
 * ring.
 * Returns 0. */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stddef.h>
#include <string.h>

/* One field per entry point, spelled out, so a changed signature is a compile
 * error here rather than a surprise in a caller. Times are int64_t ns. */
typedef struct eye_api {
    const char* (*version)(void);
    const char* (*strerror)(int);
    const char* (*state_name)(int);
    const char* (*backend_name)(int);
    bool (*open)(yeye_tracker*, const yeye_desc*);
    void (*close)(yeye_tracker*);
    int  (*poll)(yeye_tracker*);
    int  (*wait_running)(yeye_tracker*, int64_t);
    int  (*state)(yeye_tracker*);
    void (*stats_get)(yeye_tracker*, yeye_stats*);
    void (*info_get)(yeye_tracker*, yeye_info*);
    yin_source (*source)(const yeye_tracker*);
    const char* (*error)(const yeye_tracker*);
    bool (*newest)(yeye_tracker*, yeye_sample*);
    int64_t (*map_time)(yeye_tracker*, int64_t);
    int  (*mark)(yeye_tracker*, const char*, int64_t);
    int  (*command)(yeye_tracker*, const char*, char*, size_t, int64_t);
    int  (*record_start)(yeye_tracker*, int64_t);
    int  (*record_stop)(yeye_tracker*, int64_t);
    int  (*record_state)(yeye_tracker*);
    int  (*file_open)(yeye_tracker*, const char*, int64_t);
    int  (*file_close)(yeye_tracker*, int64_t);
    int64_t (*file_receive)(yeye_tracker*, const char*, const char*, int64_t);
    int  (*cal_start)(yeye_tracker*, int, float, float);
    int  (*cal_poll)(yeye_tracker*, yeye_cal*);
    int  (*cal_accept)(yeye_tracker*);
    int  (*cal_key)(yeye_tracker*, int);
    int  (*cal_stop)(yeye_tracker*);
    int  (*stream_init)(yeye_stream*, void*, size_t);
    int  (*stream_read)(yeye_stream*, yeye_sample*, int);
    uint32_t (*stream_capacity)(const yeye_stream*);
    uint32_t (*stream_dropped)(yeye_stream*);
    int  (*mouse_feed)(yeye_tracker*, float, float, int64_t, uint32_t);
    int  (*cal_shown)(yeye_tracker*, uint32_t, int64_t);   /* v0.6.0 */
    int  (*eyelink_read)(yeye_tracker*, const char*, char*, size_t, int64_t);             /* v0.7.0 */
    int  (*eyelink_saved)(yeye_tracker*, int, char*, size_t);                             /* v0.7.0 */
    int  (*pupil_core_notify)(yeye_tracker*, const char*, const void*, size_t, int64_t);   /* v0.7.0 */
} eye_api;

static const eye_api g_api = {
    yeye_version, yeye_strerror, yeye_state_name, yeye_backend_name, yeye_open, yeye_close, yeye_poll,
    yeye_wait_running, yeye_state, yeye_stats_get, yeye_info_get, yeye_source, yeye_error, yeye_newest,
    yeye_map_time, yeye_mark, yeye_command, yeye_record_start, yeye_record_stop, yeye_record_state,
    yeye_file_open, yeye_file_close, yeye_file_receive, yeye_cal_start, yeye_cal_poll, yeye_cal_accept,
    yeye_cal_key, yeye_cal_stop, yeye_stream_init, yeye_stream_read, yeye_stream_capacity, yeye_stream_dropped,
    yeye_mouse_feed, yeye_cal_shown, yeye_eyelink_read, yeye_eyelink_saved, yeye_pupil_core_notify
};

/* The webcam backend's entry points (YEYE_BACKEND_WEBCAM). */
typedef struct eye_cam_api {
    int (*feed)(yeye_tracker*, const yeye_frame*);
    int (*stats_get)(yeye_tracker*, yeye_cam_stats*);
} eye_cam_api;

static const eye_cam_api g_cam_api = { yeye_cam_feed, yeye_cam_stats_get };

/* The webcam with a runtime that does not exist: refused at the open, by
 * name; a feed to a closed instance is refused. */
static int cam_check(yeye_tracker* e) {
    yeye_desc d;
    yeye_cam_desc cd;
    yeye_frame f;
    unsigned char px[3] = { 1, 2, 3 };
    memset(&d, 0, sizeof d);
    memset(&cd, 0, sizeof cd);
    cd.model_dir = "ysp-compile-check-no-models";
    d.backend = YEYE_BACKEND_WEBCAM;
    d.device = 1;
    d.screen_w = 1920;
    d.screen_h = 1080;
    d.cam = &cd;
    d.lib_path = "ysp-compile-check-no-such-onnxruntime";
    memset(&f, 0, sizeof f);
    f.pixels = px;
    f.w = f.h = 1;
    f.pitch = 3;
    f.format = YEYE_PIX_RGB24;
    if (!(!yeye_open(e, &d) && strstr(yeye_error(e), "ONNX Runtime not found") != NULL &&
          g_cam_api.feed(e, &f) != YEYE_OK && strcmp(yeye_backend_name(YEYE_BACKEND_WEBCAM), "webcam") == 0))
        return 0;
    /* v0.3.0: an OrtApiBase handed in replaces the load (lib_path is not
     * read); one without GetApi is refused at the open */
    {
        static void* const no_api[2] = { NULL, NULL };
        cd.ort_api_base = no_api;
        return !yeye_open(e, &d) && strstr(yeye_error(e), "without GetApi") != NULL;
    }
}

int main(void) {
    static yeye_tracker e;
    static unsigned char mem[YEYE_STREAM_BYTES(64)];
    static yeye_stream s;
    yeye_desc d;
    yeye_mouse_desc md;
    int ok;
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_EYELINK;
    d.device = 1;
    d.lib_path = "ysp-compile-check-no-such-libeyelink_core";
    ok = !g_api.open(&e, &d) && strstr(g_api.error(&e), "not found") != NULL;
    d.backend = YEYE_BACKEND_PUPIL_NEON;
    ok = ok && !g_api.open(&e, &d) && strstr(g_api.error(&e), "desc.address") != NULL;   /* the phone's */
    ok = ok && g_api.state(&e) == YEYE_CLOSED;
    memset(&md, 0, sizeof md);
    md.rate_hz = 5000;
    d.backend = YEYE_BACKEND_MOUSE;
    d.mouse = &md;
    ok = ok && !g_api.open(&e, &d) && strstr(g_api.error(&e), "desc.mouse") != NULL;
    ok = ok && g_api.mouse_feed(&e, 1, 1, 0, 0) == YEYE_ERR_STATE;
    /* v0.6.0: a target's onset on a closed instance; the record's kind */
    ok = ok && g_api.cal_shown(&e, 1, 1) == YEYE_ERR_STATE && YEYE_REC_CAL_TARGET == 41u;
    /* v0.7.0: a read on a closed instance; the record's kind */
    ok = ok && g_api.eyelink_read(&e, "sample_rate", NULL, 0, 0) == YEYE_ERR_STATE && YEYE_CMD_READ == 1u;
    ok = ok && g_api.eyelink_saved(&e, 0, NULL, 0) == YEYE_ERR_STATE && YEYE_CMD_RESTORE == 3u;
    ok = ok && g_api.pupil_core_notify(&e, "ysp.x", NULL, 0, 0) == YEYE_ERR_STATE && YEYE_CMD_NOTIFY == 4u;
    ok = ok && g_api.pupil_core_notify(&e, "", NULL, 0, 0) == YEYE_ERR_ARG && YEYE_PUPIL_CORE_NOTIFY_MAX == 1024;
    {   /* v0.8.0: one backend's limits and fields carry the backend in the name */
        yeye_stats st;
        st.eyelink_mode = -1;
        ok = ok && YEYE_EYELINK_RESTORE_MAX == 16 && YEYE_EYELINK_VAR_NAME_MAX == 64 && YEYE_EYELINK_VALUE_MAX == 200 &&
             YEYE_PUPIL_CORE_SUBJECT_MAX == 128 && st.eyelink_mode == -1;
    }
    {   /* v0.7.0: connect commands on a backend that takes none */
        yeye_desc c = d;
        c.backend = YEYE_BACKEND_PUPIL_NEON;
        c.address = "127.0.0.1";
        c.commands = "x";
        ok = ok && !g_api.open(&e, &c) && strstr(g_api.error(&e), "takes no commands") != NULL &&
             YEYE_CMD_CONNECT == 5u && YEYE_COMMANDS_MAX == 16;
    }
    {   /* v0.7.0: a restore list on a backend that reads no variables */
        yeye_desc c = d;
        c.backend = YEYE_BACKEND_PUPIL_NEON;
        c.address = "127.0.0.1";
        c.eyelink_restore = "sample_rate";
        ok = ok && !g_api.open(&e, &c) && strstr(g_api.error(&e), "desc.eyelink_restore") != NULL;
    }
    {   /* v0.9.0: a field the backend does not read, refused before any connect */
        yeye_desc c = d;
        c.backend = YEYE_BACKEND_PUPIL_CORE;
        c.dummy = true;
        ok = ok && !g_api.open(&e, &c) && strstr(g_api.error(&e), "desc.dummy") != NULL;
        c.backend = YEYE_BACKEND_EYELINK;
        c.dummy = false;
        c.port = 8080;
        ok = ok && !g_api.open(&e, &c) && strstr(g_api.error(&e), "desc.port 8080") != NULL;
    }
    {   /* v0.10.0: the time-request pauses, 0 on a closed instance. The field
         * sits in the padding after last_result where 64-bit fields align
         * to 8 (on i386 they align to 4 in a struct, and yeye_stats grows) */
        yeye_stats st;
        g_api.stats_get(&e, &st);
        ok = ok && st.probe_backoffs == 0 && sizeof st.probe_backoffs == 4;
#if UINTPTR_MAX > 0xFFFFFFFFu
        ok = ok && sizeof(yeye_stats) == 336 &&
             offsetof(yeye_stats, probe_backoffs) == offsetof(yeye_stats, last_result) + 4;
#endif
    }
    {   /* v0.11.0: a TEXT record's number and index after the string, the
         * layout of ysp/device.h's; the counter in a padding hole before
         * the mark queue, so yeye_tracker does not grow */
        yrt_payload u;
        ok = ok && YEYE_TEXT_NO == 38 && YEYE_TEXT_PIECE == 39 && YEYE_TEXT_PIECE + 1 == (int)sizeof u.text;
        ok = ok && sizeof e.text_no == 4;
#if UINTPTR_MAX > 0xFFFFFFFFu
        ok = ok && offsetof(yeye_tracker, text_no) == offsetof(yeye_tracker, file_open) + 4 &&
             offsetof(yeye_tracker, q) == offsetof(yeye_tracker, text_no) + 4;
#endif
    }
    ok = ok && g_api.stream_init(&s, mem, sizeof mem) == 0 && g_api.stream_capacity(&s) == 64;
    ok = ok && sizeof(yeye_sample) == 64 && strcmp(g_api.version(), YEYE_VERSION_STRING) == 0;
    {   /* v0.2.0: the unit's serial; "" before a connect */
        yeye_info info;
        g_api.info_get(&e, &info);
        ok = ok && sizeof info.serial == 64 && info.serial[0] == '\0';
    }
    ok = ok && cam_check(&e);
    return ok ? 0 : 1;
}
