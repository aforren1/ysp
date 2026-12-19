/* Compile check: ysp/rigfile.h as a C translation unit, with its
 * implementation (which implements ysp/json.h and ysp/device.h, and so
 * ysp/rt.h, ysp/box.h and ysp/serial.h). CMake and CI build this as C11
 * with warnings as errors; rigfile.cpp builds the same source as C++17. It
 * reads a profile from text, writes it back, fills a desc and opens and
 * closes a manual instance whose port never opens, and returns 0. v0.7.0:
 * ysp/dpx.h (with its implementation, which yrig_dpx_setup() calls) and
 * ysp/eye.h (declarations: its glue fills a desc only) come after it, and
 * this header again adds the glue, which fills both descs. v0.8.0: the
 * mouse and webcam families and yrig_eye_cam_desc(). v0.9.0: an eyelink
 * role's edf option, which no desc carries (yrig_eye.edf_off). v0.11.0:
 * the commands and restore lists, which reach yeye_desc.commands and
 * .restore. */
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#include "ysp/eye.h"
#include "ysp/rigfile.h"

#include <string.h>

/* One field per entry point, spelled out, so a changed signature is a compile
 * error here rather than a surprise in a caller. init, load/save with a
 * caller buffer, and one open of another header's handle. */
typedef struct rigfile_api {
    const char* (*version)(void);
    const char* (*check_name)(int);
    const char* (*family_name)(int);
    int  (*family_id)(const char*);
    bool (*eye_key)(int, const char*, char*, int32_t*, char*);
    int  (*dir)(char*, size_t);
    int  (*path)(const char*, const char*, char*, size_t);
    int  (*load)(yrig_profile*, const char*, char*, size_t);
    int  (*load_file)(yrig_profile*, const char*, char*, size_t);
    int  (*parse)(yrig_profile*, const char*, size_t, const char*, char*, size_t);
    int  (*save)(yrig_profile*, const char*, char*, size_t);
    int  (*save_file)(yrig_profile*, const char*, char*, size_t);
    void (*init)(yrig_profile*, const char*);
    size_t (*write)(const yrig_profile*, char*, size_t);
    int  (*hash)(const yrig_profile*, char[65]);
    yrig_role* (*find)(const yrig_profile*, const char*);
    yrig_role* (*add)(yrig_profile*, const char*);
    bool (*remove)(yrig_profile*, const char*);
    int  (*bind)(yrig_profile*, const char*, int, const char*);
    int  (*set_option)(yrig_profile*, const char*, const char*, const char*, char*, size_t);
    int  (*store_loopback)(const char*, const void*, size_t, char[65], char*, size_t);
    int  (*read_latency)(const char*, size_t, yrig_loopback*, char*, size_t);
    int  (*read_loopback)(const char*, size_t, yrig_loopback*, char*, size_t);
    void (*sha256)(const void*, size_t, uint8_t[32]);
    int  (*desc)(const yrig_profile*, const char*, ydev_desc*, char*, size_t);
    bool (*open_device)(ydev_device*, const yrig_profile*, const char*, const ydev_desc*);
    yin_source (*source)(const yrig_profile*, const ydev_device*);
    yin_source (*source_role)(const yrig_profile*, const char*, yin_source);
    double (*ppd)(const yrig_profile*);
    yrig_signal* (*find_signal)(const yrig_profile*, const char*);
    yrig_signal* (*add_signal)(yrig_profile*, const char*);
    bool (*remove_signal)(yrig_profile*, const char*);
    double (*units_factor)(const yrig_profile*, int, int);
    const char* (*units_name)(int);
    const char* (*adapter_name)(int);
    const char* (*eye_name)(int);   /* v0.12.0 */
    int (*set_audio)(yrig_profile*, const char*, char*, size_t);                       /* v0.13.0 */
    int (*set_monitor)(yrig_profile*, const char*, const int32_t*, char*, size_t);
} rigfile_api;

/* The glue (v0.7.0), the same way. */
typedef struct rigfile_glue {
    int (*eye_desc)(const yrig_profile*, const char*, yeye_desc*, char*, size_t);
    int (*dpx_desc)(const yrig_profile*, const char*, ydpx_desc*, char*, size_t);
    int (*dpx_setup)(const yrig_profile*, const char*, ydpx_dev*, char*, size_t);
    int (*eye_cam_desc)(const yrig_profile*, const char*, yeye_cam_desc*, char*, size_t);   /* v0.8.0 */
} rigfile_glue;

static const rigfile_glue g_glue = { yrig_eye_desc, yrig_dpx_desc, yrig_dpx_setup, yrig_eye_cam_desc };

static const rigfile_api g_api = {
    yrig_version, yrig_check_name, yrig_family_name, yrig_family_id, yrig_eye_key, yrig_dir, yrig_path, yrig_load,
    yrig_load_file,
    yrig_parse, yrig_save, yrig_save_file, yrig_init, yrig_write, yrig_hash,
    yrig_find, yrig_add, yrig_remove, yrig_bind, yrig_set_option, yrig_store_loopback,
    yrig_read_latency, yrig_read_loopback, yrig_sha256, yrig_desc, yrig_open_device, yrig_source,
    yrig_source_role, yrig_ppd, yrig_find_signal, yrig_add_signal, yrig_remove_signal, yrig_units_factor,
    yrig_units_name, yrig_adapter_name, yrig_eye_name, yrig_set_audio, yrig_set_monitor
};

static yrig_profile g_prof;

int main(void) {
    static const char text[] =
        "{\"format\": \"ysp-rig 1\", \"rig\": \"check\", \"written\": \"2026-10-09T00:00:00Z\", "
        "\"roles\": {\"resp\": {\"family\": \"line\", \"key\": \"port:ysp-compile-check-no-such-port\"}}}";
    static ydev_device dev;
    char err[256], hash[65], out[512];
    ydev_desc d;
    int ok;
    if (g_api.parse(&g_prof, text, sizeof text - 1, NULL, err, sizeof err) != YRIG_OK) return 1;
    if (g_api.write(&g_prof, out, sizeof out) == 0 || g_api.hash(&g_prof, hash) != YRIG_OK) return 2;
    if (g_api.ppd(&g_prof) != 0.0) return 6;   /* v0.5.0: no view, no degrees */
    {   /* v0.7.0: an eye tracker and a VPixx device, their descs filled */
        yeye_desc e;
        ydpx_desc x;
        memset(&e, 0, sizeof e);
        memset(&x, 0, sizeof x);
        if (g_api.bind(&g_prof, "eye", g_api.family_id("pupil_core"), "pupil_core:127.0.0.1:50020") != YRIG_OK ||
            g_api.bind(&g_prof, "vpixx", YRIG_FAMILY_DPX, "dpx:") != YRIG_OK || strcmp(g_api.family_name(YRIG_FAMILY_DPX), "dpx") != 0 ||
            !g_api.eye_key(YRIG_FAMILY_PUPIL_NEON, "pupil_neon:10.0.0.2:8080/M1", NULL, NULL, NULL) ||
            g_api.set_option(&g_prof, "vpixx", "pixel_mode", "gb", err, sizeof err) != YRIG_OK ||
            g_api.set_option(&g_prof, "eye", "clock", "sdk", err, sizeof err) != YRIG_ERR_FORMAT)
            return 8;
        if (g_glue.eye_desc(&g_prof, "eye", &e, err, sizeof err) != YRIG_OK || e.backend != YEYE_BACKEND_PUPIL_CORE || e.port != 50020 ||
            g_glue.dpx_desc(&g_prof, "vpixx", &x, err, sizeof err) != YRIG_OK || strcmp(x.key, "dpx:") != 0 ||
            g_glue.dpx_setup(&g_prof, "eye", NULL, err, sizeof err) != YRIG_ERR_FORMAT)
            return 8;
        if (!g_api.remove(&g_prof, "eye") || !g_api.remove(&g_prof, "vpixx")) return 8;
    }
    {   /* v0.8.0: the mouse emulation and a webcam */
        yeye_desc e;
        yeye_cam_desc c;
        memset(&e, 0, sizeof e);
        memset(&c, 0, sizeof c);
        if (g_api.bind(&g_prof, "emu", YRIG_FAMILY_MOUSE, "mouse:") != YRIG_OK ||
            g_api.bind(&g_prof, "cam", g_api.family_id("webcam"), "webcam:Cam 1") != YRIG_OK ||
            g_api.set_option(&g_prof, "cam", "camera_size", "[640, 480]", err, sizeof err) != YRIG_OK ||
            g_api.set_option(&g_prof, "emu", "workers", "1", err, sizeof err) != YRIG_ERR_FORMAT ||
            g_glue.eye_desc(&g_prof, "emu", &e, err, sizeof err) != YRIG_OK || e.backend != YEYE_BACKEND_MOUSE ||
            g_glue.eye_desc(&g_prof, "cam", &e, err, sizeof err) != YRIG_OK || e.backend != YEYE_BACKEND_WEBCAM ||
            g_glue.eye_cam_desc(&g_prof, "cam", &c, err, sizeof err) != YRIG_OK || c.max_w != 640 ||
            strcmp(g_api.find(&g_prof, "cam")->eye.camera, "Cam 1") != 0 || g_api.hash(&g_prof, hash) != YRIG_OK)
            return 9;
        if (!g_api.remove(&g_prof, "emu") || !g_api.remove(&g_prof, "cam")) return 9;
    }
    {   /* v0.9.0: edf on an eyelink role, read as a field */
        const yrig_role* r;
        if (g_api.bind(&g_prof, "gaze", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1") != YRIG_OK ||
            g_api.set_option(&g_prof, "gaze", "edf", "false", err, sizeof err) != YRIG_OK || !(r = g_api.find(&g_prof, "gaze")) ||
            !r->eye.edf_off || g_api.hash(&g_prof, hash) != YRIG_OK ||
            g_api.bind(&g_prof, "gaze", YRIG_FAMILY_MOUSE, "mouse:") != YRIG_OK || r->eye.edf_off ||
            g_api.set_option(&g_prof, "gaze", "edf", "false", err, sizeof err) != YRIG_ERR_FORMAT)
            return 10;
        if (!g_api.remove(&g_prof, "gaze")) return 10;
    }
    {   /* v0.11.0: the commands and restore lists into the desc */
        yeye_desc e;
        memset(&e, 0, sizeof e);
        if (g_api.bind(&g_prof, "gaze", YRIG_FAMILY_EYELINK, "eyelink:100.1.1.1") != YRIG_OK ||
            g_api.set_option(&g_prof, "gaze", "commands", "[\"a = 1\", \"b = 2\"]", err, sizeof err) != YRIG_OK ||
            g_api.set_option(&g_prof, "gaze", "restore", "[\"sample_rate\"]", err, sizeof err) != YRIG_OK ||
            g_glue.eye_desc(&g_prof, "gaze", &e, err, sizeof err) != YRIG_OK || !e.commands || strcmp(e.commands, "a = 1\nb = 2") != 0 ||
            !e.eyelink_restore || strcmp(e.eyelink_restore, "sample_rate") != 0 || sizeof g_prof.role[0].eye.commands != 1024 ||
            sizeof g_prof.role[0].eye.restore != 512 || g_api.hash(&g_prof, hash) != YRIG_OK)
            return 11;
        if (!g_api.remove(&g_prof, "gaze")) return 11;
    }
    {   /* v0.12.0: an eye signal on a tracker role, which it holds */
        yrig_signal* s;
        if (g_api.bind(&g_prof, "tracker", YRIG_FAMILY_MOUSE, "mouse:") != YRIG_OK) return 12;
        s = g_api.add_signal(&g_prof, "gaze");
        if (!s) return 12;
        s->adapter = YRIG_ADAPTER_EYE;
        s->units = YRIG_UNITS_DISPLAY_PX;
        s->eye = YRIG_EYE_BOTH;
        memcpy(s->role, "tracker", sizeof "tracker");
        if (g_api.hash(&g_prof, hash) != YRIG_OK || strcmp(g_api.eye_name(s->eye), "both") != 0 ||
            strcmp(g_api.adapter_name(s->adapter), "eye") != 0 || g_api.remove(&g_prof, "tracker") ||
            sizeof s->role != 32 || !g_api.remove_signal(&g_prof, "gaze") || !g_api.remove(&g_prof, "tracker"))
            return 12;
    }
    {   /* v0.13.0: the sound device and the display, written and hashed */
        static const int32_t b[4] = { 0, 0, 1920, 1080 };
        if (g_api.set_audio(&g_prof, "ALC3246 Analog", err, sizeof err) != YRIG_OK ||
            g_api.set_monitor(&g_prof, "DP-1", b, err, sizeof err) != YRIG_OK || !g_prof.audio.set || !g_prof.monitor.has_bounds ||
            g_prof.monitor.w != 1920 || sizeof g_prof.audio.device != 256 || sizeof g_prof.monitor.name != 64 ||
            g_api.hash(&g_prof, hash) != YRIG_OK || g_api.set_monitor(&g_prof, "", NULL, err, sizeof err) != YRIG_OK ||
            g_api.set_audio(&g_prof, NULL, err, sizeof err) != YRIG_OK || g_prof.monitor.set || g_prof.audio.set)
            return 13;
    }
    {   /* v0.6.0: a signal, written and hashed */
        yrig_signal* s = g_api.add_signal(&g_prof, "hand");
        if (!s || g_api.find_signal(&g_prof, "hand") != s) return 7;
        s->adapter = YRIG_ADAPTER_RAW_MOUSE;
        s->units = YRIG_UNITS_DISPLAY_PX;
        if (g_api.hash(&g_prof, hash) != YRIG_OK || strcmp(g_api.units_name(s->units), "display_px") != 0 ||
            strcmp(g_api.adapter_name(s->adapter), "raw_mouse") != 0 || g_api.units_factor(&g_prof, 1, 1) != 1.0 ||
            !g_api.remove_signal(&g_prof, "hand"))
            return 7;
    }
    {
        static const char bounds[] = "format ysp-in-bounds 1\nn 1\nlo_s -0.0001\nhi_s 0.0002\ndate 2026-10-13T00:00:00Z\n";
        yrig_loopback lb;
        if (g_api.read_loopback(bounds, sizeof bounds - 1, &lb, err, sizeof err) != YRIG_FILE_IN_BOUNDS || lb.hi_ns != 200000) return 5;
    }
    memset(&d, 0, sizeof d);
    d.device = 1;
    d.manual = true;
    if (g_api.open_device(&dev, &g_prof, "nobody", &d) || !strstr(ydev_error(&dev), "nobody")) return 3;
    if (!g_api.open_device(&dev, &g_prof, "resp", &d)) return 3;
    ok = ydev_poll(&dev, 0) == YDEV_OPENING && g_api.source(&g_prof, &dev).tier == YIN_TIER_UNKNOWN;
    ydev_close(&dev);
    return ok ? 0 : 4;
}
