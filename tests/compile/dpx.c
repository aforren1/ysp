/* Compile check: ysp/dpx.h as a C translation unit, with its implementation
 * (which implements ysp/rt.h). CMake and CI build this as C11 with warnings
 * as errors, and as C99 (compile_dpx_c99); dpx.cpp builds the same source
 * as C++17. It opens libdpx from a path that does not exist (the loader must
 * report it, not crash), lays out a QUAD12X frame, and opens nothing.
 * Returns 0. */
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"

#include <string.h>

/* One field per entry point, spelled out, so a changed signature is a compile
 * error here rather than a surprise in a caller. */
typedef struct dpx_api {
    const char* (*version)(void);
    bool (*lib_open)(ydpx_lib*, const char*);
    bool (*lib_init)(ydpx_lib*);
    void (*lib_close)(ydpx_lib*);
    const char* (*lib_error)(const ydpx_lib*);
    void* (*lib_sym)(const ydpx_lib*, const char*);
    const char* (*strerror)(int);
    const char* (*state_name)(int);
    const char* (*model_name)(int);
    int (*cap)(const ydpx_ident*, unsigned, const char**);
    unsigned (*seq_min_rev)(int);
    const char* (*seq_name)(int);
    const char* (*vid_mode_name)(int);
    int (*subframes_get)(int, int, int, int64_t, unsigned, ydpx_subframes*);
    void (*m16_encode)(const uint16_t*, size_t, const uint8_t*, uint8_t*);
    void (*m16_decode)(const uint8_t*, size_t, uint16_t*, uint8_t*);
    void (*c48_encode)(const uint16_t*, size_t, uint8_t*);
    void (*c48_decode)(const uint8_t*, size_t, uint16_t*);
    uint16_t (*u16_from_unit)(double);
    void (*din_record)(const unsigned char*, uint64_t*, uint16_t*);
    bool (*open)(ydpx_dev*, const ydpx_desc*);
    void (*close)(ydpx_dev*);
    int (*poll)(ydpx_dev*);
    int (*state)(ydpx_dev*);
    void (*stats_get)(ydpx_dev*, ydpx_stats*);
    void (*identity)(ydpx_dev*, ydpx_ident*);
    int64_t (*map)(ydpx_dev*, uint64_t);
    yin_source (*source)(const ydpx_dev*, int);
    const char* (*error)(const ydpx_dev*);
    int (*out_set)(ydpx_dev*, uint32_t, uint32_t);
    int (*out_pulse)(ydpx_dev*, uint32_t, int64_t);
    int (*out_vsync)(ydpx_dev*, uint32_t, int64_t, int64_t);
    int (*out_flip)(ydpx_dev*, uint32_t, int64_t, int64_t);
    int (*pixel_mode)(ydpx_dev*, int);
    int (*psync)(ydpx_dev*, int, unsigned);
    int (*din_drive)(ydpx_dev*, uint32_t, uint32_t);
    int (*vid_mode)(ydpx_dev*, int);
    int (*vid_clut)(ydpx_dev*, const uint16_t*);
    int (*seq_set)(ydpx_dev*, int);
    int (*seq_get)(ydpx_dev*);
    int (*ppx_orient)(ydpx_dev*, unsigned);
    int (*video)(ydpx_dev*, ydpx_video_info*);
    int (*with)(ydpx_dev*, int, void (*)(void*, const ydpx_lib*), void*);
    int (*list)(ydpx_lib*, ydpx_ident*, int, char*);
} dpx_api;

static const dpx_api g_api = {
    ydpx_version, ydpx_lib_open, ydpx_lib_init, ydpx_lib_close, ydpx_lib_error, ydpx_lib_sym,
    ydpx_strerror, ydpx_state_name, ydpx_model_name, ydpx_cap, ydpx_seq_min_rev, ydpx_seq_name,
    ydpx_vid_mode_name, ydpx_subframes_get, ydpx_m16_encode, ydpx_m16_decode, ydpx_c48_encode,
    ydpx_c48_decode, ydpx_u16_from_unit, ydpx_din_record, ydpx_open, ydpx_close, ydpx_poll,
    ydpx_state, ydpx_stats_get, ydpx_identity, ydpx_map, ydpx_source, ydpx_error, ydpx_out_set,
    ydpx_out_pulse, ydpx_out_vsync, ydpx_out_flip, ydpx_pixel_mode, ydpx_psync, ydpx_din_drive,
    ydpx_vid_mode, ydpx_vid_clut, ydpx_seq_set, ydpx_seq_get, ydpx_ppx_orient, ydpx_video,
    ydpx_with, ydpx_list
};

int main(void) {
    static ydpx_lib lib;
    static ydpx_dev dev;
    ydpx_desc d;
    ydpx_subframes sf;
    int ok = !g_api.lib_open(&lib, "ysp-compile-check-no-such-libdpx") && g_api.lib_error(&lib)[0] != '\0';
    ok = ok && g_api.subframes_get(YDPX_SEQ_QUAD12X, 1920, 1080, 8333333, 0, &sf) == YDPX_OK && sf.n == 12;
    ok = ok && sf.s[4].channel == YDPX_CH_G && sf.s[5].x == 960;
    memset(&d, 0, sizeof d);
    d.lib = &lib;   /* not open: refused */
    d.role = "check";
    d.device = 1;
    d.poll_ns = YRT_MS(1);
    ok = ok && !g_api.open(&dev, &d) && g_api.state(&dev) == YDPX_CLOSED;
    ok = ok && g_api.out_pulse(&dev, 1, 1000) == YDPX_ERR_STATE;
    ok = ok && g_api.out_pulse(&dev, 1, 0) == YDPX_ERR_ARG;
    {   /* a closed instance counts nothing (v0.2.0's stats fields) */
        ydpx_stats st;
        g_api.stats_get(&dev, &st);
        ok = ok && st.outs == 0 && st.flips_failed == 0 && st.out_err == YDPX_OK && st.out_err_seq == 0;
    }
    g_api.close(&dev);
    g_api.lib_close(&lib);
    g_api.lib_close(&lib);
    return ok ? 0 : 1;
}
