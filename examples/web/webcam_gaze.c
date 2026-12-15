/* webcam_gaze.c - webcam eye tracking in the browser with ysp/eye.h's
 * webcam backend: the same pipeline as on a rig (MediaPipe's face
 * landmarker, saccade.js's eye strip and eye-embedding model, the ridge
 * calibration), compiled to WebAssembly, with onnxruntime-web running the
 * three models (ort_web.h hands the backend an OrtApiBase that forwards to
 * it; docs/web.md, "Inference in the browser").
 *
 * The page opens the camera (getUserMedia) and feeds each new video frame
 * to the backend with its capture time (web_cam_frame below). Phases:
 * the camera preview with a "face found" line, so the participant can
 * center themselves; the backend's 13-point calibration (1 s to settle and
 * 0.5 s of capture per target), kept when it fits; then the gaze as a dot,
 * with the frame rates, the stage times, the inference calls and the
 * display's frames on the page. Space or a tap starts a calibration, V a
 * 9-point validation (its error in pixels), Esc stops a procedure, and
 * the page's Stop button (or Shift+Esc) ends the run. At the end the page
 * offers the gaze samples (CSV) and the session's numbers (JSON).
 *
 * The gaze is not a timing claim and its accuracy is not measured here:
 * the camera's latency, the display's and the browser's are unknown
 * (docs/web.md). Frames never leave the page.
 *
 * Usage (from the page): webcam_gaze [--size WxH] [--cam WxH] [--auto S]
 *   --size WxH  the canvas in CSS pixels (the page passes its stage's)
 *   --cam WxH   the camera size to ask for (default 640x480)
 *   --auto S    no input: calibrate once a face shows (or after 3 s),
 *               accept, show the gaze for S seconds, end (the headless
 *               checks of docs/web.md)
 * Exit code: 0; 1 when the camera, the screen or the tracker did not
 * start; 2 for a bad argument.
 *
 * Web only: it needs -pthread (ysp/eye.h's threads), a cross-origin
 * isolated page and onnxruntime-web (examples/web/build.sh).
 */
#if !defined(__EMSCRIPTEN__)
#error "webcam_gaze.c is the browser demo; examples/eye/webcam.c is the native one"
#endif
#define YSP_GFX_IMPLEMENTATION
#include "ysp/gfx.h"
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include "ort_web.h"
#include "web_common.h"

#include <emscripten.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- the page's half ---------------------------------------------------- */

EM_JS(double, web_perf_ms, (void), { return performance.now(); })
EM_JS(double, web_raf_t_ms, (void), { return Module['yscrRafT'] || 0; })
/* Opens the camera (the page's getUserMedia); 1 and the size it gave, or 0. */
EM_ASYNC_JS(int, web_cam_open, (int want_w, int want_h, int* w, int* h), {
    try {
        const r = await Module['wg'].openCamera(want_w, want_h);
        HEAP32[w >> 2] = r.w;
        HEAP32[h >> 2] = r.h;
        return 1;
    } catch (e) {
        err('camera: ' + (e && e.message ? e.message : e));
        return 0;
    }
})
/* Where the page writes each frame's RGBA pixels, and whether to feed. The
 * copy is defined here, not in the page: Emscripten rewrites this file's
 * heap accesses for a heap that another thread may grow. */
EM_JS(void, web_cam_buffer, (void* buf, int bytes, int on), {
    Module['wg'].setBuffer(buf, bytes, on, (d) => HEAPU8.set(d.length <= bytes ? d : d.subarray(0, bytes), buf));
})
EM_JS(void, web_cam_close, (void), { Module['wg'].closeCamera(); })
/* The run's end, before the tracker closes: the page may still use the
 * sessions (?profile=1 ends their profiles, which their release would lose).
 * The workers go on feeding meanwhile. */
EM_ASYNC_JS(void, web_before_close, (void), {
    try {
        if (Module['wg'].beforeClose) await Module['wg'].beforeClose();
    } catch (e) {
        err('before close: ' + (e && e.message ? e.message : e));
    }
})
/* The phase (0 loading, 1 preview, 2 procedure, 3 gaze), and the text under it. */
EM_JS(void, web_phase, (int phase, const char* text), { Module['wg'].phase(phase, UTF8ToString(text)); })
/* The preview's line: 0 waiting for frames, 1 no face, 2 a face. */
EM_JS(void, web_face, (int state), { Module['wg'].face(state); })
/* the page's ?workers= (desc.cam.workers; 0 is ysp/eye.h's default, 2) */
EM_JS(int, web_workers, (void), { return Module['wgWorkers'] | 0; })
EM_JS(void, web_stats, (const char* json), {
    const s = UTF8ToString(json);
    try { Module['wg'].stats(JSON.parse(s)); } catch (e) { err('stats: ' + e.message + ': ' + s); }
})
EM_JS(void, web_done, (const char* json, const char* csv), {
    Module['yspResult'] = JSON.parse(UTF8ToString(json));
    Module['yspCsv'] = UTF8ToString(csv);
    if (Module['onYspDone']) Module['onYspDone'](Module['yspResult']);
})
EM_JS_DEPS(web_gaze_deps, "$UTF8ToString")

static uint64_t perf_ns(void) { return (uint64_t)(web_perf_ms() * 1e6); }

/* --- state -------------------------------------------------------------- */

#define MAX_SAMPLES 65536   /* 36 min at 30 Hz */
#define RING 1024           /* the newest intervals kept for p50 and p99 */

enum { PH_LOADING, PH_PREVIEW, PH_PROC, PH_GAZE };

typedef struct sample_row { int64_t t; float x, y, q; uint8_t valid, phase; } sample_row;
typedef struct ring_t { float v[RING]; uint32_t n; } ring_t;
/* no desc.cam.ppd here (the display's size and distance are unknown), so the
 * errors are in pixels, in the message only */
typedef struct cal_row { int what, result; char message[160]; } cal_row;

static yeye_tracker g_eye;
static unsigned char g_stream_mem[YEYE_STREAM_BYTES(1024)];
static yeye_stream g_stream;
static uint8_t* g_buf;
static int g_cam_w, g_cam_h, g_open, g_feeding;
static int64_t g_perf_off;   /* ysp_rt ns minus performance.now() ns */
static sample_row g_rows[MAX_SAMPLES];
static int g_nrows, g_phase = PH_LOADING;
static ring_t g_cam_iv, g_grab, g_frame_iv;
static uint64_t g_cam_frames, g_cam_refused, g_future, g_src_n[5];
static int64_t g_cam_prev_t, g_cam_first_t;
static cal_row g_cals[32];
static int g_ncal;

static void ring_add(ring_t* r, double x) { r->v[r->n++ % RING] = (float)x; }
/* JSON has no NaN: a stage that has not run reports NaN (eye.h), the page 0 */
static double fz(double x) { return isfinite(x) ? x : 0.0; }

static int cmpf(const void* a, const void* b) {
    float x = *(const float*)a, y = *(const float*)b;
    return x < y ? -1 : x > y;
}

/* p50 and p99 of the newest values (and their mean). */
static void ring_stats(const float* v, uint32_t total, double* mean, double* p50, double* p99) {
    static float tmp[RING];
    uint32_t n = total < RING ? total : RING, i;
    double m = 0;
    *mean = *p50 = *p99 = 0;
    if (!n) return;
    memcpy(tmp, v, n * sizeof *tmp);
    for (i = 0; i < n; i++) m += tmp[i];
    qsort(tmp, n, sizeof *tmp, cmpf);
    *mean = m / n;
    *p50 = tmp[(n - 1) / 2];
    *p99 = tmp[(uint32_t)((n - 1) * 0.99 + 0.5)];
}

/* The page, at each new video frame: its RGBA pixels are in g_buf. t_ms:
 * its time on performance.now()'s clock; src: which time it is (1 the
 * camera's captureTime, 2 receiveTime, 3 presentationTime, 4 the
 * callback's); grab_ms: the page's copy of it. */
EMSCRIPTEN_KEEPALIVE int web_cam_frame(int w, int h, double t_ms, int src, double grab_ms) {
    yeye_frame f;
    int64_t t, now = yrt_now_ns();
    int rc;
    if (!g_open || !g_feeding || w != g_cam_w || h != g_cam_h) return -1;
    t = (int64_t)llround(t_ms * 1e6) + g_perf_off;
    /* a stamp after now is no capture time: the call's own time then */
    if (t > now) { g_future++; t = now; }
    if (src >= 1 && src <= 4) g_src_n[src]++;
    if (g_cam_prev_t) ring_add(&g_cam_iv, (double)(t - g_cam_prev_t) * 1e-6);
    else g_cam_first_t = t;
    g_cam_prev_t = t;
    ring_add(&g_grab, grab_ms);
    f.pixels = g_buf;
    f.w = w;
    f.h = h;
    f.pitch = w * 4;
    f.format = YEYE_PIX_RGBA32;
    f.t_ns = t;
    rc = yeye_cam_feed(&g_eye, &f);
    if (rc == YEYE_OK) g_cam_frames++;
    else g_cam_refused++;
    return rc;
}

/* --- JSON pieces -------------------------------------------------------- */

static size_t put(char* b, size_t cap, size_t k, const char* fmt, ...) {
    va_list ap;
    int m;
    if (k >= cap) return k;
    va_start(ap, fmt);
    m = vsnprintf(b + k, cap - k, fmt, ap);
    va_end(ap);
    return m < 0 ? k : k + (size_t)m;
}

static size_t put_str(char* b, size_t cap, size_t k, const char* s) {
    k = put(b, cap, k, "\"");
    for (; *s && k + 8 < cap; s++) {
        if (*s == '"' || *s == '\\') b[k++] = '\\';
        if ((unsigned char)*s < 0x20) { k = put(b, cap, k, "\\u%04x", (unsigned)(unsigned char)*s); continue; }
        b[k++] = *s;
    }
    b[k] = 0;
    return put(b, cap, k, "\"");
}

static size_t put_ring(char* b, size_t cap, size_t k, const char* name, const ring_t* r) {
    double m, p50, p99;
    ring_stats(r->v, r->n, &m, &p50, &p99);
    return put(b, cap, k, "\"%s\":{\"n\":%u,\"mean\":%.3f,\"p50\":%.3f,\"p99\":%.3f}", name, (unsigned)r->n, fz(m), fz(p50), fz(p99));
}

/* Everything the page shows during the run, and the run's summary at the end. */
static size_t stats_json(char* b, size_t cap, double rate_hz, double valid_hz, int64_t frames, int64_t long_frames,
                         int64_t dropped, double period_ms, const char* describe) {
    static const char* const sn[YEYE_CAM_STAGES] = { "wait", "detector", "landmarks", "strip", "embedding", "total", "queue" };
    static const char* const src_name[5] = { "", "captureTime", "receiveTime", "presentationTime", "callback" };
    yeye_cam_stats cs;
    yeye_info info;
    size_t k = 0;
    int i, src = 0;
    double cam_fps = 0;
    memset(&cs, 0, sizeof cs);
    (void)yeye_cam_stats_get(&g_eye, &cs);
    yeye_info_get(&g_eye, &info);
    for (i = 1; i <= 4; i++) if (g_src_n[i] > g_src_n[src]) src = i;
    if (g_cam_frames > 1 && g_cam_prev_t > g_cam_first_t)
        cam_fps = (double)(g_cam_frames - 1) / ((double)(g_cam_prev_t - g_cam_first_t) * 1e-9);
    k = put(b, cap, k, "{\"state\":\"%s\",\"phase\":%d,\"cam_w\":%d,\"cam_h\":%d,\"cam_fps\":%.2f,\"cam_frames\":%llu,"
            "\"cam_refused\":%llu,\"clock\":\"%s\",\"future_stamps\":%llu,",
            yeye_state_name(yeye_state(&g_eye)), g_phase, g_cam_w, g_cam_h, cam_fps, (unsigned long long)g_cam_frames,
            (unsigned long long)g_cam_refused, src_name[src], (unsigned long long)g_future);
    k = put_ring(b, cap, k, "cam_interval_ms", &g_cam_iv);
    k = put(b, cap, k, ",");
    k = put_ring(b, cap, k, "grab_ms", &g_grab);
    k = put(b, cap, k, ",\"fed\":%llu,\"dropped\":%llu,\"refused\":%llu,\"processed\":%llu,\"faces\":%llu,\"lost\":%llu,"
            "\"stalls\":%llu,\"latency_ms\":%.2f,\"calibrated\":%d,\"stages\":{",
            (unsigned long long)cs.fed, (unsigned long long)cs.dropped, (unsigned long long)cs.refused,
            (unsigned long long)cs.processed, (unsigned long long)cs.faces, (unsigned long long)cs.lost,
            (unsigned long long)cs.stalls, (double)cs.latency_ns * 1e-6, cs.calibrated ? 1 : 0);
    for (i = 0; i < YEYE_CAM_STAGES; i++)
        k = put(b, cap, k, "%s\"%s\":{\"n\":%llu,\"mean\":%.3f,\"p50\":%.1f,\"p99\":%.1f,\"max\":%.3f}", i ? "," : "", sn[i],
                (unsigned long long)cs.stage[i].n, fz(cs.stage[i].mean_ms), fz(cs.stage[i].p50_ms), fz(cs.stage[i].p99_ms),
                fz(cs.stage[i].max_ms));
    k = put(b, cap, k, "},\"inference\":[");
    pthread_mutex_lock(&g_wort_mx);
    for (i = 0; i < WORT_SESSIONS && g_wort_hist[i].n; i++) {
        static const char* const what[6] = { "queue", "run", "back", "total", "js", "pre" };
        /* ysp/eye.h makes its sessions in the order of its model files */
        static const char* const model[3] = { "detector", "landmarks", "embedding" };
        const wort_hist* hs = &g_wort_hist[i];
        const float* v[6];
        double nn = (double)hs->n;
        int q;
        v[0] = hs->queue; v[1] = hs->run; v[2] = hs->back; v[3] = hs->total; v[4] = hs->js; v[5] = hs->pre;
        k = put(b, cap, k, "%s{\"input\":", i ? "," : "");
        k = put_str(b, cap, k, hs->name);
        k = put(b, cap, k, ",\"model\":\"%s\",\"n\":%u,\"create_ms\":%.1f", i < 3 ? model[i] : "other", (unsigned)hs->n,
                hs->create_ms);
        for (q = 0; q < 6; q++) {
            double m, p50, p99;
            ring_stats(v[q], hs->n, &m, &p50, &p99);
            k = put(b, cap, k, ",\"%s\":{\"mean\":%.3f,\"p50\":%.3f,\"p99\":%.3f}", what[q], fz(m), fz(p50), fz(p99));
        }
        /* the means over every run, not the ring's newest */
        k = put(b, cap, k, ",\"all\":{\"queue\":%.3f,\"run\":%.3f,\"back\":%.3f,\"total\":%.3f,\"js\":%.3f,\"pre\":%.3f}}",
                hs->sum_queue / nn, hs->sum_run / nn, hs->sum_back / nn, hs->sum_total / nn, hs->sum_js / nn, hs->sum_pre / nn);
    }
    k = put(b, cap, k, "]");
    /* The landmarks stage outside its ORT call (docs/web.md, "The landmarks
     * stage, split"): ysp/eye.h's stage mean (every frame) minus the mean
     * of the landmarks session's whole calls (every call). One call per
     * stage, so the two means cover the same work when the counts match;
     * both counts go out so that a reader can check. */
    if (g_wort_hist[1].n && cs.stage[YEYE_CAM_LANDMARKS].n) {
        const wort_hist* hs = &g_wort_hist[1];
        double nn = (double)hs->n, sm = cs.stage[YEYE_CAM_LANDMARKS].mean_ms, cm = hs->sum_total / nn;
        k = put(b, cap, k, ",\"landmarks_split\":{\"stage_n\":%llu,\"call_n\":%u,\"stage_mean\":%.3f,\"call_mean\":%.3f,"
                "\"outside\":%.3f,\"queue\":%.3f,\"js\":%.3f,\"pre\":%.3f,\"run\":%.3f,\"back\":%.3f}",
                (unsigned long long)cs.stage[YEYE_CAM_LANDMARKS].n, (unsigned)hs->n, fz(sm), cm, fz(sm - cm),
                hs->sum_queue / nn, hs->sum_js / nn, hs->sum_pre / nn, hs->sum_run / nn, hs->sum_back / nn);
    }
    pthread_mutex_unlock(&g_wort_mx);
    k = put(b, cap, k, ",\"gaze_hz\":%.2f,\"gaze_valid_hz\":%.2f,\"samples\":%d,\"display\":{\"frames\":%lld,"
            "\"long\":%lld,\"dropped\":%lld,\"period_ms\":%.3f,",
            fz(rate_hz), fz(valid_hz), g_nrows, (long long)frames, (long long)long_frames, (long long)dropped, period_ms);
    k = put_ring(b, cap, k, "interval_ms", &g_frame_iv);
    k = put(b, cap, k, "},\"lib\":");
    k = put_str(b, cap, k, info.lib);
    k = put(b, cap, k, ",\"model\":");
    k = put_str(b, cap, k, info.model);
    k = put(b, cap, k, ",\"error\":");
    k = put_str(b, cap, k, yeye_state(&g_eye) == YEYE_FAILED ? yeye_error(&g_eye) : "");
    if (describe) {
        k = put(b, cap, k, ",\"screen\":");
        k = put_str(b, cap, k, describe);
        k = put(b, cap, k, ",\"calibrations\":[");
        for (i = 0; i < g_ncal; i++) {
            k = put(b, cap, k, "%s{\"what\":\"%s\",\"result\":%d,\"message\":",
                    i ? "," : "", g_cals[i].what == YEYE_CAL_CALIBRATE ? "calibrate" : "validate", g_cals[i].result);
            k = put_str(b, cap, k, g_cals[i].message);
            k = put(b, cap, k, "}");
        }
        k = put(b, cap, k, "]");
    }
    return put(b, cap, k, "}");
}

/* --- main --------------------------------------------------------------- */

int main(int argc, char** argv) {
    static yscr_screen scr;
    static ygfx_gfx gfx;
    yscr_desc sd;
    ygfx_desc gd;
    yscr_caps caps;
    yscr_frame fr;
    yeye_desc d;
    yeye_cam_desc cd;
    yrt_corr_desc crd;
    yrt_corr corr;
    ygfx_shape_desc sh;
    ygfx_stim ring_s, dot_s, gaze_s;
    float gw = 0, gh = 0, k_px = 1, unit;
    char line[1536], msg[256];
    static char json[24576];
    int i, win_w = 960, win_h = 600, want_w = 640, want_h = 480, auto_s = 0, failed = 0, stopped = 0;
    int64_t t_running = 0, t_gaze = 0, t_stats = 0, rate_t0 = 0, last_faces = -1, last_processed = 0;
    int64_t frames = 0, long_frames = 0, dropped = 0;
    int rate_n = 0, rate_valid = 0, face_state = -1, auto_started = 0, auto_end = 0;
    double rate_hz = 0, valid_hz = 0, prev_raf = 0, period_ms = 0;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--size") && i + 1 < argc && web_size_arg(argv[i + 1], &win_w, &win_h)) i++;
        else if (!strcmp(argv[i], "--cam") && i + 1 < argc && web_size_arg(argv[i + 1], &want_w, &want_h)) i++;
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_s = atoi(argv[++i]);
        else {
            fprintf(stderr, "usage: webcam_gaze [--size WxH] [--cam WxH] [--auto S]\n");
            return 2;
        }
    }
    if (auto_s < 0 || auto_s > 3600) { fprintf(stderr, "webcam_gaze: --auto 0..3600 s\n"); return 2; }

    /* performance.now() on the ysp_rt clock: the camera's stamps come on it */
    memset(&crd, 0, sizeof crd);
    crd.read = perf_ns;
    if (yrt_correlate(&crd, &corr) > 0) g_perf_off = corr.rt_ns - (int64_t)corr.other;

    if (!web_cam_open(want_w, want_h, &g_cam_w, &g_cam_h) || g_cam_w < 16 || g_cam_h < 16 || g_cam_w > 4096 ||
        g_cam_h > 4096) {
        fprintf(stderr, "webcam_gaze: no camera\n");
        web_done("{\"error\":\"no camera\"}", "");
        return 1;
    }
    printf("camera: %d x %d\n", g_cam_w, g_cam_h);
    g_buf = (uint8_t*)malloc((size_t)g_cam_w * (size_t)g_cam_h * 4u);
    if (!g_buf) { web_done("{\"error\":\"no memory\"}", ""); return 1; }

    memset(&sd, 0, sizeof sd);
    sd.windowed = true;
    sd.window_w = win_w;
    sd.window_h = win_h;
    memset(&gd, 0, sizeof gd);
    gd.background[0] = gd.background[1] = gd.background[2] = 0.35f;
    if (!ygfx_open_screen(&gfx, &scr, &sd, &gd)) {
        fprintf(stderr, "webcam_gaze: %s\n", ygfx_error(&gfx));
        web_cam_close();
        web_done("{\"error\":\"the screen did not open\"}", "");
        return 1;
    }
    yscr_get_caps(&scr, &caps);
    ygfx_size(&gfx, &gw, &gh);
    /* the tracker's gaze and targets are drawing-buffer pixels; gfx units
     * may differ (a high-density display) */
    k_px = caps.mode.w > 0 ? gw / (float)caps.mode.w : 1.0f;
    unit = (gw < gh ? gw : gh) / 480.0f;
    memset(&sh, 0, sizeof sh);
    sh.place = YGFX_TOP_LEFT;
    sh.shape = YGFX_ELLIPSE;
    sh.edge = YGFX_EDGE_COSINE;
    sh.edge_width = 1;
    sh.w = sh.h = 22 * unit;
    sh.color[0] = sh.color[1] = sh.color[2] = 1.0f;
    ring_s = ygfx_shape(&sh);
    sh.w = sh.h = 5 * unit;
    sh.color[0] = sh.color[1] = sh.color[2] = 0.0f;
    dot_s = ygfx_shape(&sh);
    sh.w = sh.h = 18 * unit;
    sh.color[0] = 1.0f; sh.color[1] = 0.45f; sh.color[2] = 0.1f;
    sh.opacity = 0.85f;
    gaze_s = ygfx_shape(&sh);
    ygfx_prime(&gfx);
    yscr_describe(&scr, line, sizeof line);
    printf("%s\n", line);

    /* the tracker: models from the page's files, inference through ort_web.h */
    memset(&cd, 0, sizeof cd);
    cd.model_dir = "/models";
    cd.max_w = g_cam_w;
    cd.max_h = g_cam_h;
    cd.ort_api_base = wort_api_base();
    cd.workers = web_workers();
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_WEBCAM;
    d.device = 1;
    d.screen_w = caps.mode.w;
    d.screen_h = caps.mode.h;
    d.cam = &cd;
    yeye_stream_init(&g_stream, g_stream_mem, sizeof g_stream_mem);
    d.stream = &g_stream;
    if (!yeye_open(&g_eye, &d)) {
        fprintf(stderr, "webcam_gaze: %s\n", yeye_error(&g_eye));
        failed = 1;
    } else {
        g_open = 1;
        g_feeding = 1;
        web_cam_buffer(g_buf, g_cam_w * g_cam_h * 4, 1);
    }
    web_phase(PH_LOADING, "Loading the three models into ONNX Runtime Web...");
    web_ready();

    /* never yeye_wait_running() here: the sessions are made on the main
     * thread, between frames (ort_web.h), so this loop must keep yielding */
    while (!failed) {
        SDL_Event ev;
        yeye_cal c;
        yeye_sample smp[64];
        int rc = yscr_begin(&scr, &fr), n, state, show_target = 0, have_gaze = 0;
        float tx = 0, ty = 0, gx = 0, gy = 0;
        int64_t now;
        if (rc == YSCR_QUIT) { stopped = 1; break; }
        if (rc != YSCR_OK) { fprintf(stderr, "webcam_gaze: %s\n", yscr_error(&scr)); failed = 1; break; }
        now = yrt_now_ns();
        /* the display: the frame callbacks' own times, and the records */
        {
            double t = web_raf_t_ms();
            if (prev_raf > 0 && t > prev_raf) {
                double iv = t - prev_raf;
                ring_add(&g_frame_iv, iv);
                frames++;
                if (period_ms > 0 && iv > 1.5 * period_ms) long_frames++;
            }
            prev_raf = t;
            if (fr.period > 0) period_ms = (double)fr.period * 1e-6;
            for (i = 0; i < fr.n_done; i++)
                if (!(fr.done[i].flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED))) dropped += fr.done[i].dropped;
        }
        state = yeye_state(&g_eye);
        if (state == YEYE_FAILED) {
            snprintf(msg, sizeof msg, "The tracker failed: %s", yeye_error(&g_eye));
            fprintf(stderr, "webcam_gaze: %s\n", yeye_error(&g_eye));
            web_phase(PH_LOADING, msg);
            failed = 1;
            break;
        }
        if (state == YEYE_RUNNING && g_phase == PH_LOADING) {
            yeye_info info;
            yeye_info_get(&g_eye, &info);
            printf("tracker: %s, %s, display %d x %d px\n", info.model, info.lib, caps.mode.w, caps.mode.h);
            g_phase = PH_PREVIEW;
            t_running = now;
            web_phase(g_phase, auto_s ? "Calibration starts by itself." :
                                        "Center your face in the oval. Then press Space or tap to calibrate.");
        }
        yeye_cal_poll(&g_eye, &c);
        while (yscr_poll(&scr, &ev, NULL)) {
            int start = 0;
            if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                if (ev.key.key == SDLK_SPACE || ev.key.key == SDLK_C) start = YEYE_CAL_CALIBRATE;
                if (ev.key.key == SDLK_V && g_phase == PH_GAZE) start = YEYE_CAL_VALIDATE;
                if (ev.key.key == SDLK_ESCAPE && g_phase == PH_PROC) yeye_cal_stop(&g_eye);
            }
            if (ev.type == SDL_EVENT_FINGER_DOWN || (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == 1))
                start = YEYE_CAL_CALIBRATE;
            if (start && (g_phase == PH_PREVIEW || g_phase == PH_GAZE) && !auto_s) {
                yeye_cal_start(&g_eye, start, 0, 0);
                g_phase = PH_PROC;
                web_phase(g_phase, start == YEYE_CAL_CALIBRATE ? "Look at each dot until it moves (13 dots, 20 s)."
                                                               : "Look at each dot until it moves (9 dots).");
            }
        }
        if (auto_s && !auto_started && g_phase == PH_PREVIEW && (face_state == 2 || now - t_running > YRT_S(3))) {
            auto_started = 1;
            yeye_cal_start(&g_eye, YEYE_CAL_CALIBRATE, 0, 0);
            g_phase = PH_PROC;
            web_phase(g_phase, "Look at each dot until it moves (13 dots, 20 s).");
        }
        if (g_phase == PH_PROC) {
            if (c.state == YEYE_CAL_TARGET && c.visible) { show_target = 1; tx = c.x * k_px; ty = c.y * k_px; }
            if (c.state == YEYE_CAL_RESULT) {
                printf("%s: result %d: %s\n", c.what == YEYE_CAL_CALIBRATE ? "calibration" : "validation", c.result, c.message);
                if (g_ncal < 32) {
                    cal_row* cr = &g_cals[g_ncal++];
                    cr->what = c.what;
                    cr->result = c.result;
                    snprintf(cr->message, sizeof cr->message, "%s", c.message);
                }
                if (c.result >= 0) yeye_cal_accept(&g_eye);
                else yeye_cal_stop(&g_eye);
            }
            if (c.state == YEYE_CAL_DONE || c.state == YEYE_CAL_FAILED || c.state == YEYE_CAL_ABORTED) {
                yeye_info info;
                yeye_info_get(&g_eye, &info);
                g_phase = info.calibration ? PH_GAZE : PH_PREVIEW;
                snprintf(msg, sizeof msg, "%s%s", c.state == YEYE_CAL_DONE ? "" : "That did not fit: ",
                         g_ncal ? g_cals[g_ncal - 1].message : "");
                if (g_phase == PH_GAZE && !t_gaze) t_gaze = now;
                web_phase(g_phase, g_phase == PH_GAZE ? (auto_s ? msg : "The dot is your gaze. Space: calibrate again. V: validate.")
                                                      : msg);
            }
        }
        /* the samples: one per processed frame, NaN without a face or a map */
        while ((n = yeye_stream_read(&g_stream, smp, 64)) > 0)
            for (i = 0; i < n; i++) {
                int valid = (smp[i].flags & YEYE_LEFT) != 0;
                rate_n++;
                rate_valid += valid;
                if (g_nrows < MAX_SAMPLES) {
                    sample_row* r = &g_rows[g_nrows++];
                    r->t = smp[i].t;
                    r->x = smp[i].x[0];
                    r->y = smp[i].y[0];
                    r->q = smp[i].q[0];
                    r->valid = (uint8_t)valid;
                    r->phase = (uint8_t)g_phase;
                }
            }
        if (g_phase == PH_GAZE) {
            yeye_sample s;
            if (yeye_newest(&g_eye, &s) && (s.flags & YEYE_LEFT)) { have_gaze = 1; gx = s.x[0] * k_px; gy = s.y[0] * k_px; }
        }
        /* four times a second: the rates, the face line, the page's numbers */
        if (now - t_stats >= YRT_MS(250)) {
            yeye_cam_stats cs;
            if (!rate_t0) rate_t0 = now;
            if (now - rate_t0 >= YRT_S(1)) {
                rate_hz = rate_n / ((double)(now - rate_t0) * 1e-9);
                valid_hz = rate_valid / ((double)(now - rate_t0) * 1e-9);
                rate_n = rate_valid = 0;
                rate_t0 = now;
            }
            memset(&cs, 0, sizeof cs);
            if (g_open && yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK) {
                int fs = cs.processed == (uint64_t)last_processed ? 0 : cs.faces != (uint64_t)last_faces ? 2 : 1;
                if (last_faces >= 0 && fs != face_state && (fs != 0 || now - t_stats > YRT_MS(600))) {
                    face_state = fs;
                    web_face(fs);
                }
                last_faces = (int64_t)cs.faces;
                last_processed = (int64_t)cs.processed;
            }
            stats_json(json, sizeof json, rate_hz, valid_hz, frames, long_frames, dropped, period_ms, NULL);
            web_stats(json);
            t_stats = now;
        }
        if (auto_s && t_gaze && now - t_gaze > YRT_S(auto_s)) auto_end = 1;
        if (auto_s && auto_started && g_phase == PH_PREVIEW) auto_end = 1;   /* the calibration did not fit */
        ygfx_begin(&gfx, &fr);
        if (show_target) {
            /* x, y is the shape's anchor, its center by default */
            ring_s.x = dot_s.x = tx;
            ring_s.y = dot_s.y = ty;
            ygfx_draw(&gfx, &ring_s);
            ygfx_draw(&gfx, &dot_s);
        } else if (have_gaze) {
            gaze_s.x = gx;
            gaze_s.y = gy;
            ygfx_draw(&gfx, &gaze_s);
        }
        ygfx_end(&gfx);
        yscr_flip(&scr);
        if (auto_end) break;
    }

    if (g_open) web_before_close();
    /* The close joins the worker on this thread, so no inference call may
     * be in flight: stop feeding, then yield until the worker is idle. */
    g_feeding = 0;
    if (g_open) {
        int64_t until = yrt_now_ns() + YRT_S(5);
        int quiet = 0;
        web_cam_buffer(g_buf, g_cam_w * g_cam_h * 4, 0);
        while (yrt_now_ns() < until && quiet < 5) {
            emscripten_sleep(20);
            quiet = wort_busy() == 0 ? quiet + 1 : 0;
        }
    }
    yscr_wait_flip(&scr, NULL);
    yscr_describe(&scr, line, sizeof line);
    printf("%s\n", line);
    stats_json(json, sizeof json, rate_hz, valid_hz, frames, long_frames, dropped, period_ms, line);
    if (g_open) yeye_close(&g_eye);
    g_open = 0;
    web_cam_close();
    ygfx_close(&gfx);
    yscr_close(&scr);
    {
        size_t cap = 64 + (size_t)g_nrows * 72, c = 0;
        char* csv = (char*)malloc(cap);
        static const char* const ph[4] = { "loading", "preview", "procedure", "gaze" };
        if (csv) {
            c = put(csv, cap, c, "t_s,x_px,y_px,valid,weight,phase\n");
            for (i = 0; i < g_nrows; i++) {
                const sample_row* r = &g_rows[i];
                if (r->valid)
                    c = put(csv, cap, c, "%.6f,%.2f,%.2f,1,%.4f,%s\n", (double)r->t * 1e-9, (double)r->x, (double)r->y,
                            (double)r->q, ph[r->phase & 3]);
                else
                    c = put(csv, cap, c, "%.6f,,,0,%.4f,%s\n", (double)r->t * 1e-9, isnan(r->q) ? 0.0 : (double)r->q,
                            ph[r->phase & 3]);
            }
        }
        printf("samples %d; %s\n", g_nrows, stopped ? "stopped" : failed ? "failed" : "done");
        web_done(json, csv ? csv : "");
        free(csv);
    }
    free(g_buf);
    return failed;
}
