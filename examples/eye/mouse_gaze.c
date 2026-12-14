/* mouse_gaze.c - ysp/eye.h's mouse emulation (YEYE_BACKEND_MOUSE) in a
 * window: the mouse is the gaze. A program written for a real tracker
 * runs the same way on it, so this is how to try a gaze-contingent display
 * or a calibration loop without a tracker.
 *
 * The frame loop feeds every mouse position to the tracker with its SDL
 * time (yeye_mouse_feed). The tracker makes samples at its rate from the
 * newest position, with the knobs below, and sends its fixation, saccade
 * and blink events through ysp/screen.h's input bridge, so they arrive in
 * the same poll loop as the mouse. A green dot shows the newest sample
 * (yeye_newest), as the gaze-contingent how-to in docs/eye.md does.
 *
 * At the start it runs a calibration (docs/eye.md, "How-to: calibrate from
 * the frame loop"): move the mouse onto each target; the loop accepts the
 * target when the gaze stays within 3 degrees of it for 300 ms. The
 * emulation adds --offset to the gaze, so the dot is off the pointer
 * before the calibration and on it after.
 *
 * Keys and buttons:
 *   c / v / d      calibrate / validate / drift check at the center
 *   Esc            stop the procedure (a RESULT is discarded)
 *   right button   held: the eyes closed (a blink)
 *   middle button  held: the eyes out of view (no gaze, no blink)
 *   Shift+Esc or closing the window ends the program.
 *
 * --sim runs on ysp/screen.h's simulated display with a scripted pointer:
 * a calibration, a still pointer, a 150 ms blink, then a validation. It
 * checks the results and exits 1 on a mismatch. The tracker runs in manual
 * mode (the simulated display has no input bridge). It runs on the real
 * clock (the tracker connects on a real thread), about 4 s.
 *
 * Usage: eye_mouse_gaze [--sim] [--rate HZ] [--offset X Y] [--noise PX]
 *                       [--latency-ms MS] [--dropout P]
 *   --rate HZ        samples per second (default 1000)
 *   --offset X Y     the gaze's offset from the pointer in px (30 -20)
 *   --noise PX       Gaussian noise per axis, px SD (0)
 *   --latency-ms MS  delivery delay of each sample (0)
 *   --dropout P      the fraction of samples with no gaze (0)
 * Exit code: 0, 1 when something did not open or a --sim check failed, 2
 * for a bad argument.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_GFX_IMPLEMENTATION
#include "ysp/gfx.h"
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIX_DEG     3.0f          /* the fixation test's radius            */
#define PPD         36.0f         /* the emulation's default px per degree */

static yscr_screen scr;
static ygfx_gfx gfx;
static yeye_tracker eye;

static int sim;
static uint64_t n_fix, n_sacc, n_blink, n_blink_end;
static int64_t t_start;

static void on_eye(const yin_event* in) {
    if (in->control == YIN_EYE_FIXATION && in->type == YIN_RELEASE) n_fix++;
    if (in->control == YIN_EYE_SACCADE && in->type == YIN_PRESS) n_sacc++;
    if (in->control == YIN_EYE_BLINK && in->type == YIN_PRESS) n_blink++;
    if (in->control == YIN_EYE_BLINK && in->type == YIN_RELEASE) {
        n_blink_end++;
        if (!sim) printf("blink at %.3f s\n", YRT_TO_S(in->t - t_start));
    }
}

/* The tracker's events go to the input bridge: the reader thread pushes,
 * the frame loop reads them with the mouse. The simulated display has no
 * SDL and so no bridge: --sim runs the tracker in manual mode, and
 * yeye_poll() calls this on the frame thread. */
static void sink(void* ctx, const yin_event* e) {
    (void)ctx;
    if (sim) on_eye(e);
    else (void)yscr_push_input(e);
}

static ygfx_stim disc(float d, float r, float g, float b) {
    ygfx_shape_desc s;
    memset(&s, 0, sizeof s);
    s.place = YGFX_TOP_LEFT;      /* the tracker's coordinates: window pixels */
    s.shape = YGFX_CIRCLE;
    s.w = d;
    s.h = d;
    s.color[0] = r; s.color[1] = g; s.color[2] = b;
    return ygfx_shape(&s);
}

/* The state of the procedure in progress, if any. */
static int cal_on, cal_end;       /* cal_end: the final state of the last one */
static uint32_t cal_seen, cal_seq;
static int64_t near_since;
static yeye_cal cal_last;
static void cal_begin(int what, float x, float y) {
    int rc = yeye_cal_start(&eye, what, x, y);
    if (rc != YEYE_OK) { printf("calibration: %s\n", yeye_strerror(rc)); return; }
    cal_on = 1;
    cal_seen = cal_seq = 0;
    near_since = 0;
}

/* One pass per frame. gaze_ok, gx, gy: the newest sample's gaze. */
static void cal_step(int64_t now, int gaze_ok, float gx, float gy, int64_t hold_ns, ygfx_stim* ring,
                     ygfx_stim* dot) {
    yeye_cal c;
    ring->visible = dot->visible = 0;
    if (!cal_on) return;
    yeye_cal_poll(&eye, &c);
    if (c.state == YEYE_CAL_RESULT) {
        printf("%s\n", c.message);
        cal_last = c;
        if (c.result == 0) yeye_cal_accept(&eye);   /* keep: DONE */
        else yeye_cal_stop(&eye);                   /* discard: ABORTED */
        yeye_cal_poll(&eye, &c);
    }
    if (c.state == YEYE_CAL_DONE || c.state == YEYE_CAL_FAILED || c.state == YEYE_CAL_ABORTED) {
        printf("calibration: %s%s%s\n", c.state == YEYE_CAL_DONE ? "done" : c.state == YEYE_CAL_FAILED ? "failed" : "stopped",
               c.state == YEYE_CAL_FAILED ? ": " : "", c.state == YEYE_CAL_FAILED ? c.message : "");
        cal_on = 0;
        cal_end = c.state;
        return;
    }
    if (!c.visible) return;
    ring->visible = dot->visible = 1;
    ring->x = dot->x = c.x;
    ring->y = dot->y = c.y;
    if (c.target_seq != cal_seq) { cal_seq = c.target_seq; near_since = 0; }
    /* the fixation: the gaze within FIX_DEG of the target for hold_ns */
    if (gaze_ok && hypotf(gx - c.x, gy - c.y) < FIX_DEG * PPD) {
        if (near_since == 0) near_since = now;
    } else near_since = 0;
    if (c.target_seq != cal_seen && near_since && now - near_since >= hold_ns) {
        cal_seen = c.target_seq;
        yeye_cal_accept(&eye);
    }
}

int main(int argc, char** argv) {
    yscr_desc sd;
    yeye_desc ed;
    yeye_mouse_desc md;
    yscr_frame f;
    yeye_sample s;
    int i, rc, failed = 0, gaze_ok = 0;
    float W, H, gx = 0, gy = 0;
    uint32_t held = 0;            /* YEYE_FEED_* of the held buttons */
    float mx = 0, my = 0;         /* the newest pointer position */
    int64_t hold_ns = YRT_MS(300);
    ygfx_stim ring, center, gaze;
    /* --sim's script */
    enum { S_CAL, S_HOLD, S_BLINK, S_VAL, S_END } step = S_CAL;
    int64_t step_t0 = 0;
    float hold_err = -1;
    yeye_cal cal_result = { 0 };

    memset(&md, 0, sizeof md);
    md.offset_x = 30;
    md.offset_y = -20;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--sim")) sim = 1;
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc) md.rate_hz = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--offset") && i + 2 < argc) {
            md.offset_x = (float)atof(argv[++i]);
            md.offset_y = (float)atof(argv[++i]);
        } else if (!strcmp(argv[i], "--noise") && i + 1 < argc) md.noise_px = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--latency-ms") && i + 1 < argc) md.latency_ns = (int64_t)(atof(argv[++i]) * 1e6);
        else if (!strcmp(argv[i], "--dropout") && i + 1 < argc) md.dropout = (float)atof(argv[++i]);
        else {
            fprintf(stderr, "usage: eye_mouse_gaze [--sim] [--rate HZ] [--offset X Y] [--noise PX] [--latency-ms MS] "
                            "[--dropout P]\n");
            return 2;
        }
    }
    if (sim) {   /* the checks below need the gaze exact */
        md.noise_px = 0;
        md.dropout = 0;
        hold_ns = YRT_MS(150);
    }

    memset(&sd, 0, sizeof sd);
    if (sim) sd.backend = YSCR_BACKEND_SIM;
    sd.windowed = true;
    sd.window_w = 1024;
    sd.window_h = 768;
    if (!ygfx_open_screen(&gfx, &scr, &sd, &(ygfx_desc){ .background = { 0.5f, 0.5f, 0.5f } })) {
        fprintf(stderr, "eye_mouse_gaze: %s\n", ygfx_error(&gfx));
        return 1;
    }
    ygfx_size(&gfx, &W, &H);
    ring = disc(24, 0, 0, 0);
    center = disc(6, 1, 1, 1);
    gaze = disc(14, 0.1f, 0.85f, 0.2f);

    memset(&ed, 0, sizeof ed);
    ed.backend = YEYE_BACKEND_MOUSE;
    ed.device = 1;
    ed.role = "eye";
    ed.screen_w = (int)W;         /* the calibration's targets: the window */
    ed.screen_h = (int)H;
    ed.sink = sink;
    ed.manual = sim;
    ed.mouse = &md;
    if (!yeye_open(&eye, &ed)) {
        fprintf(stderr, "eye_mouse_gaze: %s\n", yeye_error(&eye));
        ygfx_close(&gfx);
        yscr_close(&scr);
        return md.rate_hz < 0 || md.rate_hz > 2000 || md.dropout < 0 || md.dropout > 1 ? 2 : 1;
    }
    if (yeye_wait_running(&eye, YRT_S(2)) != YEYE_RUNNING) {
        fprintf(stderr, "eye_mouse_gaze: %s\n", yeye_error(&eye));
        failed = 1;
    } else {
        yeye_info info;
        yeye_info_get(&eye, &info);
        printf("tracker: %s; offset %.0f,%.0f px, noise %.1f px, latency %.1f ms, dropout %.2f\n", info.model,
               md.offset_x, md.offset_y, md.noise_px, md.latency_ns / 1e6, md.dropout);
        cal_begin(YEYE_CAL_CALIBRATE, 0, 0);
    }
    t_start = yrt_now_ns();

    while (!failed) {
        SDL_Event ev;
        yin_event in;
        int64_t now;
        rc = yscr_begin(&scr, &f);
        if (rc == YSCR_QUIT) break;
        if (rc != YSCR_OK) { fprintf(stderr, "eye_mouse_gaze: %s\n", yscr_error(&scr)); failed = 1; break; }
        now = yrt_now_ns();

        while (yscr_poll(&scr, &ev, NULL)) {
            if (!yscr_event_input(&scr, &ev, &in)) continue;
            if (in.kind == YIN_KIND_EYE) on_eye(&in);
            else if (in.kind == YIN_KIND_MOUSE && !sim) {
                uint32_t bit = in.control == 3 ? YEYE_FEED_BLINK : in.control == 2 ? YEYE_FEED_LOST : 0;
                if (in.type == YIN_SAMPLE && in.control == YIN_AXIS_POSITION) { mx = in.x; my = in.y; }
                else if (in.type == YIN_PRESS) held |= bit;
                else if (in.type == YIN_RELEASE) held &= ~bit;
                else continue;
                /* the time SDL gave the event: a late feed changes the next sample */
                (void)yeye_mouse_feed(&eye, mx, my, in.t, held);
            } else if (in.kind == YIN_KIND_KEYBOARD && in.type == YIN_PRESS && !sim) {
                if (in.code == 'c') cal_begin(YEYE_CAL_CALIBRATE, 0, 0);
                else if (in.code == 'v') cal_begin(YEYE_CAL_VALIDATE, 0, 0);
                else if (in.code == 'd') cal_begin(YEYE_CAL_DRIFT, 0.5f * W, 0.5f * H);
                else if (in.code == YSCR_KEY_ESCAPE && cal_on) yeye_cal_stop(&eye);
            }
        }

        if (sim) {
            /* the scripted pointer: on the target while one shows, else still */
            yeye_cal c;
            yeye_cal_poll(&eye, &c);
            if (cal_on && c.visible) { mx = c.x; my = c.y; }
            else if (step == S_HOLD || step == S_BLINK) { mx = W / 3; my = H / 3; }
            (void)yeye_mouse_feed(&eye, mx, my, 0, step == S_BLINK && now - step_t0 < YRT_MS(150) ? YEYE_FEED_BLINK : 0);
            (void)yeye_poll(&eye);   /* the samples up to now, and their events */
            if (now - t_start > YRT_S(30)) { fprintf(stderr, "eye_mouse_gaze: --sim: timed out at step %d\n", step); failed = 1; }
            if (step == S_CAL && !cal_on) {
                cal_result = cal_last;
                if (cal_end != YEYE_CAL_DONE) break;
                step = S_HOLD;
                step_t0 = now;
            } else if (step == S_HOLD && now - step_t0 > YRT_MS(300)) {
                hold_err = gaze_ok ? hypotf(gx - mx, gy - my) : -1;
                step = S_BLINK;
                step_t0 = now;
            } else if (step == S_BLINK && now - step_t0 > YRT_MS(400)) {
                step = S_VAL;
                cal_begin(YEYE_CAL_VALIDATE, 0, 0);
            } else if (step == S_VAL && !cal_on) {
                step = S_END;
                break;
            }
        }

        gaze_ok = yeye_newest(&eye, &s) && (s.flags & YEYE_LEFT);
        if (gaze_ok) { gx = s.x[0]; gy = s.y[0]; }
        cal_step(now, gaze_ok, gx, gy, hold_ns, &ring, &center);
        gaze.visible = (float)gaze_ok;
        gaze.x = gx;
        gaze.y = gy;
        ygfx_begin(&gfx, &f);
        ygfx_draw(&gfx, &ring);
        ygfx_draw(&gfx, &center);
        ygfx_draw(&gfx, &gaze);
        ygfx_end(&gfx);
        yscr_flip(&scr);
    }
    yeye_close(&eye);             /* first: its sink pushes into the screen's queue */
    printf("events: %llu fixations, %llu saccades, %llu blinks\n", (unsigned long long)n_fix,
           (unsigned long long)n_sacc, (unsigned long long)n_blink_end);
    ygfx_close(&gfx);
    yscr_close(&scr);

    if (sim && !failed) {
        /* The pointer sat on each target, so the raw gaze there is the
         * target plus the offset, and the correction removes it: errors 0.
         * After it the gaze is the pointer, exactly. One blink: the 150 ms
         * of BLINK feeds. The validation sees the same zero errors. */
        int bad = step != S_END || cal_result.state != YEYE_CAL_RESULT || cal_result.result != 0 ||
                  !(cal_result.err_mean < 0.01f) || cal_end != YEYE_CAL_DONE || !(hold_err >= 0 && hold_err < 0.01f) ||
                  n_blink != 1 || n_blink_end != 1 || cal_last.result != 0 || !(cal_last.err_max < 0.01f) || n_sacc < 8;
        if (bad) {
            fprintf(stderr,
                    "eye_mouse_gaze: --sim: step %d, calibration %d (%.3f deg), gaze off the pointer %.3f px, "
                    "%llu blinks, validation %d (%.3f deg max), %llu saccades\n",
                    step, cal_result.result, cal_result.err_mean, hold_err, (unsigned long long)n_blink_end,
                    cal_last.result, cal_last.err_max, (unsigned long long)n_sacc);
            return 1;
        }
        printf("--sim: the calibration, the gaze, the blink and the validation came out as scripted\n");
    }
    return failed;
}
