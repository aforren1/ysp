/* webcam.c - gaze from a webcam with ysp/eye.h's webcam backend: SDL3's
 * camera feeds the frames, the frame loop calibrates and draws the gaze.
 *
 *   eye_webcam [--camera N] [--models DIR|BUNDLE] [--lib PATH] [--threads N]
 *              [--ppd PX] [--window]
 *
 *   --threads: ONNX Runtime's threads per model (default 2).
 *
 *   C        calibrate: 13 targets, 1.5 s each; look at each dot
 *   V        validate: 9 other targets; the result gives the error
 *   Space    on a target: start its capture now
 *   Esc      stop a procedure; with none, quit
 *
 *   A procedure ends in RESULT: a calibration that fitted is kept, one that
 *   failed is discarded; the message prints. After a calibration, a dot
 *   shows the gaze. The top-left line shows the frames fed, dropped and
 *   processed and the worker's stage times. At the end the stats print.
 *
 *   The runtime and the models: tools/vendor_eye_cam.py --write, then
 *   --lib third_party/onnxruntime/<platform>/<library> (or
 *   YSP_ONNXRUNTIME_PATH) and --models third_party/eye_cam/models, or the
 *   bundle file that --bundle writes (or YSP_EYE_CAM_MODELS). --ppd:
 *   display pixels per degree at the viewing distance, for the
 *   validation's error in degrees.
 *
 * It has not run: no camera was attached to the machine it was built on
 * (docs/eye.md, "Webcam: what a camera run must measure").
 *
 * Exit code 0; 1 when the camera or the tracker did not start; 2 for a
 * usage error.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include <SDL3/SDL.h>
#include "ysp/eye.h"   /* again, after SDL_camera.h: the camera glue */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static yeye_tracker g_eye;

static void fill_circle(SDL_Renderer* r, float x, float y, float rad) {
    float dy;
    for (dy = -rad; dy <= rad; dy += 1.0f) {
        float dx = SDL_sqrtf(rad * rad - dy * dy);
        SDL_RenderLine(r, x - dx, y + dy, x + dx, y + dy);
    }
}

/* The camera's format nearest 1280 x 720 at 30 fps or more; frames in
 * XRGB8888 (BGRX in memory), which SDL converts to and the glue takes. */
static bool pick_spec(SDL_CameraID id, SDL_CameraSpec* out) {
    int n = 0, i, best = -1;
    long best_score = 0;
    SDL_CameraSpec** specs = SDL_GetCameraSupportedFormats(id, &n);
    for (i = 0; specs && i < n; i++) {
        const SDL_CameraSpec* s = specs[i];
        double fps = s->framerate_denominator ? (double)s->framerate_numerator / s->framerate_denominator : 0.0;
        long score = labs((long)s->width * s->height - 1280L * 720L) + (fps < 29.0 ? 100000000L : 0L);
        if (s->width > 1280 || s->height > 720) continue;
        if (best < 0 || score < best_score) { best = i; best_score = score; }
    }
    if (best >= 0) *out = *specs[best];
    SDL_free(specs);
    if (best < 0) return false;
    out->format = SDL_PIXELFORMAT_XRGB8888;
    return true;
}

int main(int argc, char** argv) {
    int cam_index = 0, threads = 0, windowed = 0, i, quit = 0, ow = 0, oh = 0;
    float ppd = 0.0f;
    const char* models = NULL;
    const char* lib = NULL;
    SDL_Window* win;
    SDL_Renderer* ren;
    SDL_CameraID* cams;
    SDL_Camera* cam = NULL;
    SDL_CameraSpec spec;
    yeye_sdl_camera sync;
    yeye_desc d;
    yeye_cam_desc cd;
    int ncams = 0, approved = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--camera") == 0 && i + 1 < argc) cam_index = atoi(argv[++i]);
        else if (strcmp(argv[i], "--models") == 0 && i + 1 < argc) models = argv[++i];
        else if (strcmp(argv[i], "--lib") == 0 && i + 1 < argc) lib = argv[++i];
        else if (strcmp(argv[i], "--threads") == 0 && i + 1 < argc) threads = atoi(argv[++i]);
        else if (strcmp(argv[i], "--ppd") == 0 && i + 1 < argc) ppd = (float)atof(argv[++i]);
        else if (strcmp(argv[i], "--window") == 0) windowed = 1;
        else {
            fprintf(stderr, "usage: eye_webcam [--camera N] [--models DIR|BUNDLE] [--lib PATH] [--threads N] [--ppd PX] [--window]\n");
            return 2;
        }
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_CAMERA)) { fprintf(stderr, "SDL_Init: %s\n", SDL_GetError()); return 1; }
    if (!SDL_CreateWindowAndRenderer("eye_webcam", 1280, 720,
                                     (windowed ? 0 : SDL_WINDOW_FULLSCREEN) | SDL_WINDOW_HIGH_PIXEL_DENSITY, &win, &ren)) {
        fprintf(stderr, "window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(ren, 1);
    SDL_GetRenderOutputSize(ren, &ow, &oh);
    cams = SDL_GetCameras(&ncams);
    if (!cams || cam_index < 0 || cam_index >= ncams || !pick_spec(cams[cam_index], &spec) ||
        !(cam = SDL_OpenCamera(cams[cam_index], &spec))) {
        fprintf(stderr, "camera %d of %d: %s\n", cam_index, ncams, SDL_GetError());
        SDL_free(cams);
        SDL_Quit();
        return 1;
    }
    printf("camera: %s, %d x %d at %d/%d fps\n", SDL_GetCameraName(cams[cam_index]), spec.width, spec.height,
           spec.framerate_numerator, spec.framerate_denominator);
    SDL_free(cams);
    /* SDL's time of a frame is its tick at the first frame plus the device's
     * time since; one offset maps it to ysp_rt (docs/eye.md) */
    yeye_sdl_camera_sync(&sync, cam);
    memset(&cd, 0, sizeof cd);
    cd.model_dir = models;
    cd.threads = threads;
    cd.ppd = ppd;
    cd.max_w = spec.width;
    cd.max_h = spec.height;
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_WEBCAM;
    d.device = 1;
    d.screen_w = ow;
    d.screen_h = oh;
    d.lib_path = lib;
    d.cam = &cd;
    if (!yeye_open(&g_eye, &d) || yeye_wait_running(&g_eye, YRT_S(20)) != YEYE_RUNNING) {
        fprintf(stderr, "tracker: %s\n", yeye_error(&g_eye));
        yeye_close(&g_eye);
        SDL_CloseCamera(cam);
        SDL_Quit();
        return 1;
    }
    {
        yeye_info info;
        yeye_info_get(&g_eye, &info);
        printf("tracker: %s, %s, display %d x %d px\n", info.model, info.lib, ow, oh);
    }
    while (!quit) {
        SDL_Event ev;
        SDL_Surface* frame;
        Uint64 ts = 0;
        yeye_cal c;
        yeye_sample s;
        yeye_cam_stats cs;
        char line[256];
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) quit = 1;
            if (ev.type == SDL_EVENT_CAMERA_DEVICE_APPROVED) approved = 1;
            /* removed or denied: SDL's frames after that are black stand-ins;
             * the glue stops feeding and the tracker goes LOST, then FAILED */
            if (yeye_sdl_camera_event(&g_eye, &sync, &ev)) {
                fprintf(stderr, "camera: %s\n", ev.type == SDL_EVENT_CAMERA_DEVICE_DENIED ? "access denied" : "removed");
                quit = 1;
            }
            if (ev.type == SDL_EVENT_KEY_DOWN) {
                yeye_cal_poll(&g_eye, &c);
                if (ev.key.key == SDLK_ESCAPE) {
                    if (c.state == YEYE_CAL_TARGET || c.state == YEYE_CAL_STARTING || c.state == YEYE_CAL_RESULT)
                        yeye_cal_stop(&g_eye);
                    else quit = 1;
                }
                if (ev.key.key == SDLK_C) yeye_cal_start(&g_eye, YEYE_CAL_CALIBRATE, 0, 0);
                if (ev.key.key == SDLK_V) yeye_cal_start(&g_eye, YEYE_CAL_VALIDATE, 0, 0);
                if (ev.key.key == SDLK_SPACE && c.state == YEYE_CAL_TARGET) yeye_cal_accept(&g_eye);
            }
        }
        if (!approved && (int)SDL_GetCameraPermissionState(cam) > 0) approved = 1;
        /* every frame the camera has: the backend keeps the newest */
        while (approved && (frame = SDL_AcquireCameraFrame(cam, &ts)) != NULL) {
            (void)yeye_sdl_camera_feed(&g_eye, &sync, frame, ts);
            SDL_ReleaseCameraFrame(cam, frame);
        }
        SDL_SetRenderDrawColor(ren, 96, 96, 96, 255);
        SDL_RenderClear(ren);
        yeye_cal_poll(&g_eye, &c);
        if (c.state == YEYE_CAL_RESULT) {
            printf("%s: result %d, error %.2f deg mean, %.2f deg max: %s\n",
                   c.what == YEYE_CAL_CALIBRATE ? "calibration" : "validation", c.result, (double)c.err_mean,
                   (double)c.err_max, c.message);
            if (c.result >= 0) yeye_cal_accept(&g_eye);
            else yeye_cal_stop(&g_eye);
        }
        if (c.state == YEYE_CAL_TARGET && c.visible) {
            SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
            fill_circle(ren, c.x, c.y, 12.0f);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            fill_circle(ren, c.x, c.y, 3.0f);
        } else if (yeye_newest(&g_eye, &s) && (s.flags & YEYE_LEFT)) {
            SDL_SetRenderDrawColor(ren, 255, 64, 32, 255);
            fill_circle(ren, s.x[0], s.y[0], 10.0f);
        }
        yeye_cam_stats_get(&g_eye, &cs);
        snprintf(line, sizeof line, "fed %llu  dropped %llu  processed %llu  face %llu  landmarks %.1f ms  embedding %.1f ms%s",
                 (unsigned long long)cs.fed, (unsigned long long)cs.dropped, (unsigned long long)cs.processed,
                 (unsigned long long)cs.faces, cs.stage[YEYE_CAM_LANDMARKS].mean_ms, cs.stage[YEYE_CAM_EMBEDDING].mean_ms,
                 cs.calibrated ? "" : "  (C: calibrate)");
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
        SDL_RenderDebugText(ren, 8.0f, 8.0f, line);
        SDL_RenderPresent(ren);
    }
    /* the feeds stop before the close */
    SDL_CloseCamera(cam);
    {
        yeye_cam_stats cs;
        static const char* const sn[YEYE_CAM_STAGES] = { "wait", "detector", "landmarks", "strip", "embedding", "total", "queue" };
        int k;
        yeye_cam_stats_get(&g_eye, &cs);
        printf("frames: fed %llu, dropped %llu, refused %llu, processed %llu, with a face %llu; latency %.1f ms\n",
               (unsigned long long)cs.fed, (unsigned long long)cs.dropped, (unsigned long long)cs.refused,
               (unsigned long long)cs.processed, (unsigned long long)cs.faces, cs.latency_ns / 1e6);
        for (k = 0; k < YEYE_CAM_STAGES; k++)
            printf("  %-10s n %6llu  mean %6.2f ms  p50 %5.1f  p99 %5.1f  max %6.2f\n", sn[k],
                   (unsigned long long)cs.stage[k].n, cs.stage[k].mean_ms, cs.stage[k].p50_ms, cs.stage[k].p99_ms,
                   cs.stage[k].max_ms);
    }
    yeye_close(&g_eye);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
