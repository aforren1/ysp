/* subframes.c - a moving target at the PROPixx's QUAD4X (480 Hz) or
 * QUAD12X (1440 Hz) sub-frame rates, drawn with ysp/gfx.h's SUB-FRAMES.
 *
 * Each 120 Hz input frame holds n sub-frames: QUAD4X draws 4 quadrants
 * of w/2 x h/2 in color, QUAD12X the same quadrants 3 times, once per
 * color channel, each shown by the projector as grey. The program draws a
 * disc that swings left and right (1 Hz, an amplitude of a third of the
 * sub-frame's width) and places it in each sub-frame from that sub-frame's
 * own onset, t_k = f.onset + latency + k * T / n (ygfx_subframe()). A
 * cross and a border, the same in every sub-frame, go into a render target
 * once, at setup, and are drawn as an image in each sub-frame.
 *
 * NO PROPIXX IS NEEDED, AND NONE IS USED. On a normal monitor you see the
 * packed input frame: four quadrants, each with the disc at its own
 * position (QUAD4X), or the disc in red, green and blue at 12 positions
 * (QUAD12X). A PROPixx in that sequencer mode shows the quadrants one
 * after the other, full screen. The program does not set the projector's
 * mode (ysp/dpx.h, ydpx_seq_set()) and reads no period from it: the layout
 * comes from ygfx_subframes_quad() with --period-ns, or the screen's own
 * period. Pass the period that ydpx_video() measured on the rig.
 * Sub-frame onsets are not measured here: a photodiode on each quadrant
 * gives them (docs/dpx.md, "What a loopback must measure").
 *
 * --sim: the simulated display (no GL) for 2 s. It checks that each frame
 * shown on its predicted vblank has the sub-frame onsets the gfx drew for:
 * yscr_subframe_onset() of its flip record against ygfx_subframe()'s
 * onset, for every k. Exits 1 on a mismatch.
 *
 * Usage: gfx_subframes [--n 4|12] [--sim] [--fullscreen] [--seconds S]
 *                      [--period-ns P]
 *   --n          4 (QUAD4X, the default) or 12 (QUAD12X)
 *   --seconds S  run S seconds (default 10; Shift+Esc ends it sooner)
 *   --period-ns  the input period the onsets come from (default: the
 *                screen's); more than 1% from the screen's is refused
 * Exit code: 0; 1 when the screen or the gfx did not open, a call was
 * refused or a --sim check failed; 2 for a bad argument.
 * On Windows set YSCR_ANGLE_DIR to ANGLE's directory.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_GFX_IMPLEMENTATION
#include "ysp/gfx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI   3.14159265358979323846
#define RING 1024   /* sub-frame onsets by frame index, for --sim */

static yscr_screen scr;
static ygfx_gfx gfx;
static int64_t drawn[RING][YSCR_MAX_SUBFRAMES];
static int64_t drawn_index[RING];

static int fail(const char* what, const char* msg) {
    fprintf(stderr, "gfx_subframes: %s: %s\n", what, msg);
    return 1;
}

int main(int argc, char** argv) {
    yscr_desc sd;
    ygfx_desc gd;
    yscr_subframes q;
    ygfx_target_desc td;
    ygfx_image_desc id;
    ygfx_shape_desc sh;
    ygfx_tex marks;
    ygfx_stim disc, img, part;
    yscr_frame f, sf;
    char line[1024];
    int i, k, n = 4, sim = 0, full = 0, frames = 0, checked = 0, bad = 0, refused = 0;
    double seconds = 10.0;
    int64_t period = 0, t0 = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--n") && i + 1 < argc) n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sim")) sim = 1;
        else if (!strcmp(argv[i], "--fullscreen")) full = 1;
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--period-ns") && i + 1 < argc) period = atoll(argv[++i]);
        else {
            fprintf(stderr, "usage: gfx_subframes [--n 4|12] [--sim] [--fullscreen] [--seconds S] [--period-ns P]\n");
            return 2;
        }
    }
    if ((n != 4 && n != 12) || !(seconds > 0)) { fprintf(stderr, "gfx_subframes: --n is 4 or 12, --seconds > 0\n"); return 2; }
    if (sim) seconds = 2.0;
    memset(&sd, 0, sizeof sd);
    sd.windowed = !full;
    sd.window_w = 960; sd.window_h = 540;
    if (sim) { sd.backend = YSCR_BACKEND_SIM; sd.sim_period_ns = 8333333; }   /* a 120 Hz input */
    memset(&gd, 0, sizeof gd);
    gd.background[0] = gd.background[1] = gd.background[2] = 0.2f;
    if (!ygfx_open_screen(&gfx, &scr, &sd, &gd)) return fail("open", ygfx_error(&gfx));
    if (!period) period = scr.caps.mode.period_ns;
    if ((gfx.w | gfx.h) & 1) return fail("layout", "the quadrants need an even scene width and height");
    if (ygfx_subframes_quad(n, gfx.w, gfx.h, period, &q) < 0) return fail("layout", "the screen has no fixed period: give --period-ns");
    if (ygfx_set_subframes(&gfx, &q) < 0) return fail("set_subframes", ygfx_error(&gfx));

    /* the static part: a cross and a border, once, in a target the size of
     * a sub-frame (px units: the sub-frame's own pixels) */
    memset(&td, 0, sizeof td);
    td.w = q.s[0].w; td.h = q.s[0].h;
    marks = ygfx_target(&gfx, &td);
    if (!marks.id) return fail("target", ygfx_error(&gfx));
    ygfx_begin_setup(&gfx);
    ygfx_begin_target(&gfx, marks, (const float[4]){ 0, 0, 0, 0 });
    memset(&sh, 0, sizeof sh);
    sh.shape = YGFX_RECT; sh.color[0] = sh.color[1] = sh.color[2] = 0.6f;
    sh.w = (float)td.w - 4; sh.h = (float)td.h - 4; sh.stroke = 2;
    part = ygfx_shape(&sh);
    refused += ygfx_draw(&gfx, &part) < 0;
    sh.stroke = 0; sh.w = 24; sh.h = 2;
    part = ygfx_shape(&sh);
    refused += ygfx_draw(&gfx, &part) < 0;
    sh.w = 2; sh.h = 24;
    part = ygfx_shape(&sh);
    refused += ygfx_draw(&gfx, &part) < 0;
    ygfx_end_target(&gfx);
    if (ygfx_end_setup(&gfx) < 0) return fail("setup pass", ygfx_error(&gfx));
    memset(&id, 0, sizeof id);
    id.tex = marks;
    img = ygfx_image(&gfx, &id);

    memset(&sh, 0, sizeof sh);
    sh.shape = YGFX_CIRCLE; sh.w = sh.h = (float)q.s[0].h / 8; sh.edge = YGFX_EDGE_COSINE; sh.edge_width = 2;
    sh.color[0] = sh.color[1] = sh.color[2] = 1.0f;   /* QUAD12X: written into one channel each */
    disc = ygfx_shape(&sh);

    ygfx_describe(&gfx, line, sizeof line);
    printf("%s\n", line);
    yscr_describe(&scr, line, sizeof line);
    printf("%s\n", line);
    printf("QUAD%dX layout: %d sub-frames of %d x %d, T = %lld ns, slots of %.3f ms, latency (an upper bound) %lld ns.\n"
           "No PROPixx: this window shows the packed input frame, not the sub-frames.\n",
           n == 4 ? 4 : 12, n, q.s[0].w, q.s[0].h, (long long)q.period_ns, (double)q.s[0].dur_ns * 1e-6,
           (long long)q.latency_ns);

    while (yscr_begin(&scr, &f) == YSCR_OK) {
        int r;
        if (!t0) t0 = f.onset;
        if (f.onset - t0 > (int64_t)(seconds * 1e9)) { yscr_flip(&scr); break; }
        if (sim && f.last && f.last->onset && !(f.last->flags & YSCR_FLIP_LATE_TARGET) && f.last->dropped == 0) {
            r = (int)(f.last->index % RING);
            if (drawn_index[r] == f.last->index) {
                for (k = 0; k < n; k++) bad += yscr_subframe_onset(&scr, f.last, k) != drawn[r][k];
                checked++;
            }
        }
        ygfx_begin(&gfx, &f);
        r = (int)(f.index % RING);
        drawn_index[r] = f.index;
        for (k = 0; k < n; k++) {
            if (ygfx_subframe(&gfx, k, &sf) < 0) { refused++; continue; }
            drawn[r][k] = sf.onset;
            /* the phase from this sub-frame's own onset, in double */
            disc.x = (float)((double)q.s[0].w / 3.0 * sin(2.0 * PI * (double)(sf.onset - t0) * 1e-9));
            refused += ygfx_draw(&gfx, &img) < 0;
            refused += ygfx_draw(&gfx, &disc) < 0;
        }
        if (ygfx_end(&gfx) < 0) { refused++; fprintf(stderr, "gfx_subframes: %s\n", ygfx_error(&gfx)); }
        yscr_flip(&scr);
        frames++;
    }
    if (f.last && f.last->onset && f.last->subframes == n) {
        printf("the last completed flip, frame %lld: onset %lld ns; sub-frame onsets after it, ms:",
               (long long)f.last->index, (long long)f.last->onset);
        for (k = 0; k < n; k++) printf(" %.3f", (double)(yscr_subframe_onset(&scr, f.last, k) - f.last->onset) * 1e-6);
        printf("\n");
    }
    printf("%d frames, %d sub-frames drawn, %d calls refused\n", frames, frames * n, refused);
    if (sim) printf("--sim: %d frames checked, %d sub-frame onsets differ between the gfx and the flip record\n", checked, bad);
    ygfx_close(&gfx);
    yscr_close(&scr);
    return refused || (sim && (bad || checked < 100)) ? 1 : 0;
}
