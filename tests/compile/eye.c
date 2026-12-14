/* Compile check: ysp/eye.h as a C translation unit, with its implementation
 * (which implements ysp/rt.h). CMake and CI build this as C11 and as C99
 * with warnings as errors; eye.cpp builds the same source as C++17. It
 * opens libeyelink_core from a path that does not exist (the loader must
 * report it, not crash), opens Neon without the phone's address
 * (refused), opens the webcam without ONNX Runtime (refused), and lays out
 * a stream ring. Returns 0. */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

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
} eye_api;

static const eye_api g_api = {
    yeye_version, yeye_strerror, yeye_state_name, yeye_backend_name, yeye_open, yeye_close, yeye_poll,
    yeye_wait_running, yeye_state, yeye_stats_get, yeye_info_get, yeye_source, yeye_error, yeye_newest,
    yeye_map_time, yeye_mark, yeye_command, yeye_record_start, yeye_record_stop, yeye_record_state,
    yeye_file_open, yeye_file_close, yeye_file_receive, yeye_cal_start, yeye_cal_poll, yeye_cal_accept,
    yeye_cal_key, yeye_cal_stop, yeye_stream_init, yeye_stream_read, yeye_stream_capacity, yeye_stream_dropped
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
    return !yeye_open(e, &d) && strstr(yeye_error(e), "ONNX Runtime not found") != NULL &&
           g_cam_api.feed(e, &f) != YEYE_OK && strcmp(yeye_backend_name(YEYE_BACKEND_WEBCAM), "webcam") == 0;
}

int main(void) {
    static yeye_tracker e;
    static unsigned char mem[YEYE_STREAM_BYTES(64)];
    static yeye_stream s;
    yeye_desc d;
    int ok;
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_EYELINK;
    d.device = 1;
    d.lib_path = "ysp-compile-check-no-such-libeyelink_core";
    ok = !g_api.open(&e, &d) && strstr(g_api.error(&e), "not found") != NULL;
    d.backend = YEYE_BACKEND_PUPIL_NEON;
    ok = ok && !g_api.open(&e, &d) && strstr(g_api.error(&e), "desc.address") != NULL;   /* the phone's */
    ok = ok && g_api.state(&e) == YEYE_CLOSED;
    ok = ok && g_api.stream_init(&s, mem, sizeof mem) == 0 && g_api.stream_capacity(&s) == 64;
    ok = ok && sizeof(yeye_sample) == 64 && strcmp(g_api.version(), YEYE_VERSION_STRING) == 0;
    ok = ok && cam_check(&e);
    return ok ? 0 : 1;
}
