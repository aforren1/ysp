/* tagging.c - frequency tagging (SSVEP, RIFT): objects and a region of
 * the screen, each modulated at its own frequency, waveform and phase, on
 * a plain display or at the PROPixx's QUAD4X (480 Hz) or QUAD12X (1440
 * Hz) sub-frames. Step 1 of docs/frequency_tagging_design.md, on step 2's
 * calls (its 2.5: ysp/timeline.h 0.9.0's periodic segments and slot
 * values).
 *
 * Each tag is a periodic segment (ytl_periodic()) on one stimulus field's
 * channel, in one sequence from base time 0, open (to the end of the run):
 *   A  a gabor's contrast, a sine, default 7.5 Hz,
 *      0 to 0.8; a tag monitor patch in the top-left corner (a GRATING
 *      with sf 0, so g = 1: Lbg (1 + contrast)) copies it, for a
 *      photodiode
 *   B  a disc's gate, a square, default 12 Hz, 50% duty
 *   C  a patch's red channel, a sine, default 9 Hz, 0.2 to 0.8, phase
 *      pi/2; not drawn at QUAD12X, which shows each channel as gray
 *   R  the right third of the image: a black MULTIPLY rectangle whose
 *      opacity is a sine, default 20 Hz, 0 to 1. It tags what is under it
 *      (a checkerboard, static content drawn once into a render target)
 *      with no change to those stimuli: light = content x (1 - opacity)
 *
 * THE LOAD RULE (the design's 1.8), at R, the slot rate (the refresh rate,
 * or the input rate times n at QUAD4X and QUAD12X), from the period the
 * screen measures:
 *   - a square needs N = R / f slots a cycle, and duty x N and its phase
 *     in slots, each within 0.1% of a whole number; else it is refused
 *     with the two nearest exact frequencies (exit 3), or with --snap it
 *     takes the nearer one. It is frame-locked: N slots of T / n.
 *   - a sine is refused at or above R / 2, and warned below 6 slots a
 *     cycle with its image at R - f and that image's level (an ideal
 *     sample-and-hold). A sine with a whole N is frame-locked; any other
 *     is time-locked, with a period of 1 / f in whole ns.
 *   - a tag at 3 to 60 Hz with a depth over 0.2 on more than a quarter of
 *     the image gets a photosensitive-epilepsy warning line, never a
 *     refusal.
 * The header rounds a square's duty and phase to whole slots; the rule
 * only checks that they are whole within 0.1%. A frame-locked period is
 * N x T / n as a double, not rounded to ns, so its edges stay on the slot
 * grid for any run length (timeline.h, PERIODIC).
 *
 * THE TIME A TAG IS READ AT is the vblank grid's: the frame's vblank
 * count from the first frame times the period measured at the first frame,
 * plus the sub-frame's onset in the layout. Not the predicted onset: that
 * follows the display's real period, which a fit over the first seconds
 * misses by ppm (screen.md: 1 to 41 ppm after 2 s), so a tag whose
 * period is N slots of that fit slips one slot when the error adds up to
 * half a slot (at 6 ppm: about 1 minute at QUAD12X). On the grid a tag
 * of N slots is N slots of the real display, for any run length. A
 * dropped frame advances the vblank count, so the tag keeps its phase (a
 * frame count would lose one slot per drop). The data must carry the
 * achieved frequency, which the program gives from the records.
 *
 * THE VALUE OF A SLOT. Plain display: ytl_evaluate() and ygfx_apply(), as
 * in the design's 2.1. Sub-frames: one ytl_evaluate() per input frame,
 * then for each sub-frame k ytl_value_at() of each channel at the
 * sub-frame's grid time and length, and ygfx_apply() (the design's 2.5).
 * Both read a square at onset + lead x the slot's length (timeline.h,
 * SLOTS), so the program adds no offset of its own.
 *
 * LIGHT. ysp/gfx.h draws in linear device RGB; with a calibration the
 * output stage's table makes a sine in a field a sine in light. Without
 * one (the default) scene values are device codes and the display's
 * transfer function bends a sine: the program says so. --gamma G uses a
 * NOMINAL power-law display of gamma G (not a measurement); --cal FILE a
 * ysp/color.h calibration (plain and QUAD4X; at QUAD12X the gray mode's
 * transfer is one table, so give --gamma or a gray table of your own).
 *
 * NO PROPIXX IS NEEDED, AND NONE IS USED: as in gfx_subframes, a window
 * shows the packed input frame. The program sets no sequencer mode
 * (ysp/dpx.h ydpx_seq_set()) and reads no period from the device: pass
 * the period ydpx_video() measured with --period-ns. Light is not
 * measured here: the design's 1.4 lists what a photodiode must check.
 *
 * THE CHECK, every run; --sim exits 1 on a mismatch. For every slot of
 * every frame shown on its planned vblank, each tag's value against the
 * ideal waveform at that slot's place on the grid, from the tag's own
 * numbers, not from the timeline: a square from the slot's index into its
 * N-slot cycle, a sine as cos(2 pi t / P + phase) with P = N x T / n
 * (frame-locked) or the period in ns (time-locked). Frames shown late are
 * counted, not checked. The frequency of each tag: ytl_periodic_resolve()'s
 * hz (on the grid), and in real time from the records: hz times the lock
 * period over the records' period (a least-squares fit of the onsets on
 * the vblank counts), from the square's rising edges, and from the sine's
 * rising mean crossings (a least-squares fit; linear between slots, so
 * within 1e-4). The data must carry the measured one, with hz beside it.
 * Also the frame work time (evaluate, slot values, apply, begin() to
 * end()) per frame on the real clock, with the load average.
 *
 * --sim: the simulated display on ysp/rt.h's virtual clock with the null
 * gfx backend: no GL and no presentation (draws are validated, not
 * rasterized), 4 s.
 *
 * Usage: gfx_tagging [--n 4|12] [--sim] [--rate HZ] [--seconds S]
 *                    [--fullscreen] [--period-ns P] [--snap]
 *                    [--fa HZ] [--fb HZ] [--fc HZ] [--fr HZ]
 *                    [--gamma G | --cal FILE]
 *   --n          4 (QUAD4X) or 12 (QUAD12X); default a plain display
 *   --rate HZ    --sim only: the simulated display's rate (default 60, or
 *                120 with --n, the PROPixx's input rate)
 *   --seconds S  run S seconds (default 10, --sim 4; Shift+Esc ends it)
 *   --period-ns  with --n: the input period the sub-frame onsets come from
 *                (default: the screen's)
 *   --snap       a square the rate cannot show takes the nearest exact
 *                frequency, in place of a refusal
 *   --fa .. --fr the tags' frequencies
 * Exit code: 0; 1 when the screen or the gfx did not open, a call was
 * refused or a --sim check failed; 2 for a bad argument; 3 when the load
 * rule refused a tag.
 * On Windows set YSCR_ANGLE_DIR to ANGLE's directory.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_GFX_IMPLEMENTATION
#include "ysp/gfx.h"
#define YSP_TIMELINE_IMPLEMENTATION
#include "ysp/timeline.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI    3.14159265358979323846
#define RING  256    /* what each slot showed, by frame index, until its record */
#define TOL   1e-3   /* the load rule's 0.1%                                    */
#define TRIAL 1      /* the timeline base the tags run on                       */

enum { T_A, T_B, T_C, T_R, N_TAGS };

typedef struct tag {
    const char* name;
    const char* field;     /* what it modulates, for the table          */
    int    square;
    double f_req, lo, hi, phase, duty;
    double area;           /* fraction of the slot image it covers      */
    /* resolved by the load rule */
    int    on;             /* drawn in this mode                        */
    double f, n_slots;     /* f after a snap; R / f                     */
    int    locked;         /* a period of nslots slots                  */
    int64_t nslots;
    int64_t dn, pslots;    /* square, the check's model only: hi slots,
                            * phase in slots (the header rounds its own) */
    float  lo_f, hi_f;     /* the levels, as the segment holds them     */
    ytl_periodic_desc pd;
    ytl_periodic_info inf; /* ytl_periodic_resolve(): period, phase, hz */
    /* the check */
    int64_t checked, bad;
    double worst;
    int    have_prev;
    int64_t prev_t;
    double prev_v;
    int64_t rises, rise0, rise_last;           /* square: rising edges, RT */
    double cx, cy, cxx, cxy, cn;                /* sine: crossing fit       */
    int64_t cross0;
} tag;

static yscr_screen scr;
static ygfx_gfx gfx;
static ytl_timeline tl;
static ytl_event tl_events[8];
static ytl_key tl_keys[64];   /* a segment that starts a block: 3 keys, 3 or 4 curve slots */
static ycol_cal cal;
static tag tags[N_TAGS];
static yscr_subframes q;
static ygfx_stim gabor, monitor, disc, patch, region, backdrop;
static float shown[RING][YSCR_MAX_SUBFRAMES][N_TAGS];
static int64_t ring_index[RING], ring_vblank[RING];
static int64_t T;         /* the lock period: the screen's, measured at frame 0 */
static int64_t t0, vb0;   /* frame 0's first slot: RT ns, and its vblank count  */
static int n = 1;         /* slots a frame                                      */
static double slot_ns;    /* T / n                                              */

static int fail(const char* what, const char* msg) {
    fprintf(stderr, "gfx_tagging: %s: %s\n", what, msg);
    return 1;
}

static double sinc(double x) { return x == 0 ? 1.0 : sin(PI * x) / (PI * x); }

static int whole(double x, double tol) { return fabs(x - floor(x + 0.5)) <= tol; }

/* The time base: slot k of the frame planned for vblank vb, on the grid. */
static int64_t grid(int64_t vb, int k) {
    return (vb - vb0) * T + (n > 1 ? q.s[k].onset_ns - q.s[0].onset_ns : 0);
}

/* A square's N is exact when it is whole and duty x N is a whole number of
 * slots with both levels shown. */
static int square_ok(int64_t ns, double duty) {
    double d = duty * (double)ns;
    return ns >= 2 && whole(d, 1e-9) && d >= 0.5 && d <= (double)ns - 0.5;
}

/* The load rule for one tag at slot rate R (the design's 1.8). Returns 0,
 * or 3 when the tag is refused (the reason printed). */
static int load_rule(tag* t, double R, int snap) {
    double N = R / t->f_req;
    t->f = t->f_req;
    t->n_slots = N;
    if (!t->square) {
        if (t->f_req >= R / 2) {
            printf("REFUSED %s: a %.4g Hz sine at R = %.4f Hz is at or above R / 2 (aliasing)\n", t->name, t->f_req, R);
            return 3;
        }
        t->locked = whole(N, TOL * N);
        t->nslots = t->locked ? (int64_t)floor(N + 0.5) : 0;
        if (N < 6) {
            double img = R - t->f_req;
            printf("warning %s: a sine of %.3g slots a cycle (below 6): its image at %.4g Hz is %.1f dB from the fundamental\n",
                   t->name, N, img, 20 * log10(fabs(sinc(img / R) / sinc(t->f_req / R))));
        }
        return 0;
    }
    {
        int64_t ns = (int64_t)floor(N + 0.5), lo, hi;
        if (whole(N, TOL * N) && square_ok(ns, t->duty) && whole(t->phase / (2 * PI) * (double)ns, TOL)) {
            t->locked = 1;
            t->nslots = ns;
        } else {
            /* the nearest exact N on each side: lo gives the frequency above */
            for (lo = (int64_t)floor(N); lo >= 2 && !square_ok(lo, t->duty); lo--) {}
            for (hi = (int64_t)ceil(N); hi < (int64_t)ceil(N) + 1000 && !square_ok(hi, t->duty); hi++) {}
            if (!snap || (lo < 2 && !square_ok(hi, t->duty))) {
                printf("REFUSED %s: a %.4g Hz square at R = %.4f Hz is %.4g slots a cycle; ", t->name, t->f_req, R, N);
                if (!whole(N, TOL * N) || !square_ok(ns, t->duty))
                    printf("exact for duty %.3g: %.6g Hz (N %lld) and %.6g Hz (N %lld); --snap takes the nearer\n", t->duty,
                           lo >= 2 ? R / (double)lo : 0.0, (long long)lo, R / (double)hi, (long long)hi);
                else printf("its phase is not a whole number of slots\n");
                return 3;
            }
            ns = lo < 2 || fabs(R / (double)hi - t->f_req) < fabs(R / (double)lo - t->f_req) ? hi : lo;
            t->f = R / (double)ns;
            t->n_slots = (double)ns;
            t->locked = 1;
            t->nslots = ns;
            printf("snapped %s: %.4g Hz to %.6g Hz (N %lld); the data must carry the snapped frequency\n", t->name, t->f_req,
                   t->f, (long long)ns);
            if (!whole(t->phase / (2 * PI) * (double)ns, TOL)) {
                printf("REFUSED %s: its phase is not a whole number of slots at N %lld\n", t->name, (long long)ns);
                return 3;
            }
        }
        /* the check's model of the square, apart from the header's rounding,
         * so that a fault there shows as a slot off */
        t->dn = (int64_t)floor(t->duty * (double)t->nslots + 0.5);
        t->pslots = (int64_t)floor(t->phase / (2 * PI) * (double)t->nslots + 0.5);
        t->pslots = ((t->pslots % t->nslots) + t->nslots) % t->nslots;
        return 0;
    }
}

/* The photosensitive-epilepsy line of the design's 1.4. */
static void safety(const tag* t) {
    double depth = fabs(t->hi - t->lo);
    if (t->f >= 3 && t->f <= 60 && depth > 0.2 && t->area > 0.25)
        printf("warning %s: %.3g Hz at depth %.2g on %.0f%% of the image can trigger seizures in people with photosensitive "
               "epilepsy; the ethics approval decides\n", t->name, t->f, depth, 100 * t->area);
}

/* The segment, open from the cursor: frame-locked as N slots of the
 * measured T / n, else time-locked at 1 / f in whole ns. Returns 0, or a
 * negative code when the desc is refused. */
static int build_tag(tag* t, ytl_seq* s, int ch) {
    t->lo_f = (float)t->lo;
    t->hi_f = (float)t->hi;
    memset(&t->pd, 0, sizeof t->pd);
    if (t->locked) {
        if (t->nslots > INT32_MAX) return YTL_ERR_ARG;
        t->pd.slot_ns = slot_ns;
        t->pd.slots = (int32_t)t->nslots;
    } else t->pd.period_ns = llround(1e9 / t->f);
    t->pd.wave = t->square ? YTL_WAVE_SQUARE : YTL_WAVE_SINE;
    t->pd.lo = t->lo_f;
    t->pd.hi = t->hi_f;
    t->pd.phase = t->phase;
    t->pd.duty = t->square ? (float)t->duty : 0.0f;
    if (!ytl_periodic_resolve(&t->pd, &t->inf)) return YTL_ERR_ARG;
    ytl_periodic(s, ch, &t->pd);
    return s->err;
}

/* The sine's period on the grid: N slots as a double, or the whole ns a
 * time-locked segment was given (1 / f's rounding is reported apart, as
 * hz). */
static double sine_period(const tag* t) {
    return t->locked ? (double)t->nslots * slot_ns : (double)t->pd.period_ns;
}

/* The ideal value of the slot at grid time g, from the tag's numbers and
 * not from the timeline. A square from the slot's index in its cycle; a
 * sine from its period and its phase in radians. */
static double ideal(const tag* t, int64_t g) {
    if (t->square) {
        int64_t j = (int64_t)floor((double)g / slot_ns + 0.5), m = ((j + t->pslots) % t->nslots + t->nslots) % t->nslots;
        return m < t->dn ? t->hi_f : t->lo_f;
    } else {
        double P = sine_period(t), r = fmod((double)g, P);
        return t->lo_f + ((double)t->hi_f - t->lo_f) * 0.5 * (1 + cos(2 * PI * r / P + t->phase));
    }
}

/* A sine's tolerance. The segment folds time into its cycle in whole ns
 * and rounds its phase to ns (timeline.h, PERIODIC): up to 2 ns of phase
 * against the exact wave, on top of a float of a double cosine (6e-8). */
static double sine_tol(const tag* t) {
    return 1e-6 + fabs((double)t->hi_f - t->lo_f) * PI * 2.0 / sine_period(t);
}

/* One slot: g its grid time, ts its recorded onset (RT), v what was drawn. */
static void check_slot(tag* t, int64_t g, int64_t ts, double v) {
    double e = fabs(v - ideal(t, g));
    t->checked++;
    if (e > t->worst) t->worst = e;
    if (e > (t->square ? 0.0 : sine_tol(t))) t->bad++;
    if (t->have_prev) {
        if (t->square) {
            if (t->prev_v < v) {
                if (!t->rises) t->rise0 = ts;
                t->rise_last = ts;
                t->rises++;
            }
        } else {
            double mid = 0.5 * ((double)t->lo_f + t->hi_f), a = t->prev_v - mid, b = v - mid;
            if (a < 0 && b >= 0) {   /* a rising mean crossing */
                double x, tc;
                if (t->cn == 0) t->cross0 = t->prev_t;
                tc = (double)(t->prev_t - t->cross0) + (double)(ts - t->prev_t) * (-a / (b - a));
                x = t->cn;
                t->cx += x; t->cy += tc; t->cxx += x * x; t->cxy += x * tc; t->cn += 1;
            }
        }
    }
    t->have_prev = 1;
    t->prev_t = ts;
    t->prev_v = v;
}

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

static double loadavg(void) {
    double la = -1;
    FILE* fp = fopen("/proc/loadavg", "r");
    if (fp) {
        if (fscanf(fp, "%lf", &la) != 1) la = -1;
        fclose(fp);
    }
    return la;
}

int main(int argc, char** argv) {
    static const float srgb_xy[4][2] = { { 0.64f, 0.33f }, { 0.30f, 0.60f }, { 0.15f, 0.06f }, { 0.3127f, 0.3290f } };
    yscr_desc sd;
    ygfx_desc gd;
    ytl_desc td;
    yscr_frame f, sf;
    ytl_event fired[8];
    char line[1024];
    const char* cal_path = NULL;
    int i, k, sim = 0, full = 0, snap = 0, frames = 0, refused = 0, drops = 0, late = 0, rc, rule = 0;
    int records = 0, unmatched = 0, max_frames;
    double seconds = 0, rate = 0, gamma = 0, W, H;
    double gx = 0, gy = 0, gxx = 0, gxy = 0, gn = 0;   /* record onsets (y) on vblank counts (x) */
    int64_t period = 0, x0 = 0, y0 = 0, *work = NULL;
    ygfx_bind binds[5];

    tags[T_A] = (tag){ .name = "A", .field = "gabor contrast", .square = 0, .f_req = 7.5, .lo = 0, .hi = 0.8 };
    tags[T_B] = (tag){ .name = "B", .field = "disc gate", .square = 1, .f_req = 12, .lo = 0, .hi = 1, .duty = 0.5 };
    tags[T_C] = (tag){ .name = "C", .field = "patch red", .square = 0, .f_req = 9, .lo = 0.2, .hi = 0.8, .phase = PI / 2 };
    tags[T_R] = (tag){ .name = "R", .field = "region opacity", .square = 0, .f_req = 20, .lo = 0, .hi = 1 };

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--n") && i + 1 < argc) n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--sim")) sim = 1;
        else if (!strcmp(argv[i], "--fullscreen")) full = 1;
        else if (!strcmp(argv[i], "--snap")) snap = 1;
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc) rate = atof(argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--period-ns") && i + 1 < argc) period = atoll(argv[++i]);
        else if (!strcmp(argv[i], "--fa") && i + 1 < argc) tags[T_A].f_req = atof(argv[++i]);
        else if (!strcmp(argv[i], "--fb") && i + 1 < argc) tags[T_B].f_req = atof(argv[++i]);
        else if (!strcmp(argv[i], "--fc") && i + 1 < argc) tags[T_C].f_req = atof(argv[++i]);
        else if (!strcmp(argv[i], "--fr") && i + 1 < argc) tags[T_R].f_req = atof(argv[++i]);
        else if (!strcmp(argv[i], "--gamma") && i + 1 < argc) gamma = atof(argv[++i]);
        else if (!strcmp(argv[i], "--cal") && i + 1 < argc) cal_path = argv[++i];
        else {
            fprintf(stderr, "usage: gfx_tagging [--n 4|12] [--sim] [--rate HZ] [--seconds S] [--fullscreen] [--period-ns P] [--snap]\n"
                            "                   [--fa HZ] [--fb HZ] [--fc HZ] [--fr HZ] [--gamma G | --cal FILE]\n");
            return 2;
        }
    }
    /* --sim runs on ysp/rt.h's virtual clock: the same records on any host */
    if (sim) yrt_virtual_begin(0);
    for (i = 0; i < N_TAGS; i++)
        if (!(tags[i].f_req > 0 && tags[i].f_req < 1e4)) { fprintf(stderr, "gfx_tagging: a tag frequency is above 0 and below 10 kHz\n"); return 2; }
    if ((n != 1 && n != 4 && n != 12) || !(seconds >= 0 && seconds <= 3600) || !(rate >= 0 && rate <= 2000) || (rate > 0 && !sim) ||
        period < 0 || (period && n == 1) || !(gamma >= 0 && gamma <= 10) || (gamma > 0 && cal_path) || (cal_path && n == 12)) {
        fprintf(stderr, "gfx_tagging: --n is 4 or 12; --rate (up to 2000) with --sim only; --period-ns with --n only; "
                        "--seconds up to 3600; --gamma or --cal, and no --cal at QUAD12X (one gray table: give --gamma)\n");
        return 2;
    }
    if (seconds == 0) seconds = sim ? 4 : 10;
    if (rate == 0) rate = n > 1 ? 120 : 60;

    memset(&sd, 0, sizeof sd);
    sd.windowed = !full;
    sd.window_w = 960; sd.window_h = 540;
    if (sim) { sd.backend = YSCR_BACKEND_SIM; sd.sim_period_ns = llround(1e9 / rate); }
    memset(&gd, 0, sizeof gd);
    gd.background[0] = gd.background[1] = gd.background[2] = 0.5f;
    if (cal_path) {
        static unsigned char bytes[sizeof(ycol_cal)];
        char err[200];
        size_t nb;
        FILE* fp = fopen(cal_path, "rb");
        if (!fp) { fprintf(stderr, "gfx_tagging: cannot read %s\n", cal_path); return 2; }
        nb = fread(bytes, 1, sizeof bytes, fp);
        fclose(fp);
        if (ycol_cal_load(&cal, bytes, nb, err, sizeof err) < 0) { fprintf(stderr, "gfx_tagging: %s\n", err); return 2; }
        gd.cal = &cal;
    } else if (gamma > 0 && n != 12) {
        if (ycol_cal_nominal(&cal, srgb_xy, 100.0f, gamma) < 0) return fail("calibration", "the nominal display was refused");
        gd.cal = &cal;
    }
    if (!ygfx_open_screen(&gfx, &scr, &sd, &gd)) return fail("open", ygfx_error(&gfx));
    if (n > 1) {
        if (!period) period = scr.caps.mode.period_ns;
        if ((gfx.w | gfx.h) & 1) return fail("layout", "the quadrants need an even scene width and height");
        if (ygfx_subframes_quad(n, gfx.w, gfx.h, period, &q) < 0) return fail("layout", "the screen has no fixed period: give --period-ns");
        if (ygfx_set_subframes(&gfx, &q) < 0) return fail("set_subframes", ygfx_error(&gfx));
        W = q.s[0].w; H = q.s[0].h;
        if (gamma > 0) {   /* QUAD12X: one transfer, the gray mode's */
            static float lut[256];
            for (i = 0; i < 256; i++) lut[i] = (float)pow(i / 255.0, 1.0 / gamma);
            if (ygfx_set_lut_grey(&gfx, lut, 256) < 0) return fail("set_lut_grey", ygfx_error(&gfx));
        }
    } else {
        memset(&q, 0, sizeof q);
        W = gfx.w; H = gfx.h;
    }

    /* the static part: a checkerboard under the region, drawn once into a
     * target the size of a slot's image and shown as an image in each slot
     * (px: a sub-frame's own pixels) */
    {
        ygfx_target_desc tdsc;
        ygfx_image_desc id;
        ygfx_shape_desc sh;
        ygfx_stim part;
        ygfx_tex marks;
        int cx, cy, nx = 4, ny = 6;
        double x0r = W / 6, cw = (W / 2 - x0r) / nx, ch = H / ny;
        memset(&tdsc, 0, sizeof tdsc);
        tdsc.w = (int)W; tdsc.h = (int)H;
        marks = ygfx_target(&gfx, &tdsc);
        if (!marks.id) return fail("target", ygfx_error(&gfx));
        ygfx_begin_setup(&gfx);
        ygfx_begin_target(&gfx, marks, (const float[4]){ 0, 0, 0, 0 });
        memset(&sh, 0, sizeof sh);
        sh.shape = YGFX_RECT;
        for (cy = 0; cy < ny; cy++)
            for (cx = 0; cx < nx; cx++) {
                sh.color[0] = sh.color[1] = sh.color[2] = (cx + cy) & 1 ? 0.75f : 0.25f;
                sh.w = (float)cw; sh.h = (float)ch;
                sh.x = (float)(x0r + (cx + 0.5) * cw); sh.y = (float)(-H / 2 + (cy + 0.5) * ch);
                part = ygfx_shape(&sh);
                refused += ygfx_draw(&gfx, &part) < 0;
            }
        ygfx_end_target(&gfx);
        if (ygfx_end_setup(&gfx) < 0) return fail("setup pass", ygfx_error(&gfx));
        memset(&id, 0, sizeof id);
        id.tex = marks;
        backdrop = ygfx_image(&gfx, &id);
    }
    /* A, B, C across the left two thirds; R over the checkerboard */
    {
        ygfx_gabor_desc ga;
        ygfx_grating_desc gr;
        ygfx_shape_desc sh;
        double size = fmin(2 * W / 9, H / 2) * 0.8;
        memset(&ga, 0, sizeof ga);
        ga.x = (float)(-W / 2 + W / 9); ga.sigma = (float)(size / 6); ga.sf = (float)(3 / size);
        gabor = ygfx_gabor(&ga);
        memset(&gr, 0, sizeof gr);
        gr.place = YGFX_TOP_LEFT; gr.anchor = YGFX_TOP_LEFT;
        gr.w = gr.h = (float)(H / 8);   /* sf 0, phase 0: g = 1, a uniform patch */
        monitor = ygfx_grating(&gr);
        memset(&sh, 0, sizeof sh);
        sh.shape = YGFX_CIRCLE; sh.w = sh.h = (float)size; sh.edge = YGFX_EDGE_COSINE; sh.edge_width = 2;
        sh.x = (float)(-W / 2 + W / 3);
        sh.color[0] = sh.color[1] = sh.color[2] = 0.9f;
        disc = ygfx_shape(&sh);
        memset(&sh, 0, sizeof sh);
        sh.shape = YGFX_RECT; sh.w = sh.h = (float)size;
        sh.x = (float)(-W / 2 + 5 * W / 9);
        sh.color[0] = 0.5f; sh.color[1] = sh.color[2] = 0.4f;
        patch = ygfx_shape(&sh);
        memset(&sh, 0, sizeof sh);
        sh.shape = YGFX_RECT; sh.place = YGFX_RIGHT; sh.anchor = YGFX_RIGHT;
        sh.w = (float)(W / 3); sh.h = (float)H;
        sh.blend = YGFX_BLEND_MODE_MULTIPLY;   /* color black: content x (1 - opacity) */
        region = ygfx_shape(&sh);
        tags[T_A].area = size * size / (W * H);
        tags[T_B].area = PI / 4 * size * size / (W * H);
        tags[T_C].area = size * size / (W * H);
        tags[T_R].area = 1.0 / 3.0;
    }
    binds[0] = (ygfx_bind){ .stim = &gabor,   .param = YGFX_P_CONTRAST, .channel = T_A };
    binds[1] = (ygfx_bind){ .stim = &monitor, .param = YGFX_P_CONTRAST, .channel = T_A };
    binds[2] = (ygfx_bind){ .stim = &disc,    .param = YGFX_P_GATE,     .channel = T_B };
    binds[3] = (ygfx_bind){ .stim = &patch,   .param = YGFX_P_COLOR_R,  .channel = T_C };
    binds[4] = (ygfx_bind){ .stim = &region,  .param = YGFX_P_OPACITY,  .channel = T_R };

    memset(&td, 0, sizeof td);
    td.events = tl_events;
    td.event_capacity = 8;
    td.n_channels = N_TAGS;
    td.keys = tl_keys;
    td.key_capacity = (int)(sizeof tl_keys / sizeof tl_keys[0]);
    if (!ytl_open(&tl, &td)) return fail("timeline", ytl_error(&tl));

    ygfx_describe(&gfx, line, sizeof line);
    printf("%s\n", line);
    yscr_describe(&scr, line, sizeof line);
    printf("%s\n", line);
    if (!gd.cal && gamma <= 0)
        printf("no calibration: scene values are device codes, so a sine in a field is not a sine in light "
               "(--gamma G for a nominal display, --cal FILE for a measured one)\n");
    else if (gamma > 0)
        printf("a NOMINAL display of gamma %.3g (not a measurement): fields are linear light on that display\n", gamma);

    /* the frame times: one allocation, before the loop */
    max_frames = (int)(seconds * (sim ? rate : 1000)) + 64;
    work = (int64_t*)malloc(sizeof *work * (size_t)max_frames);
    if (!work) return fail("memory", "no room for the frame times");

    while ((rc = yscr_begin(&scr, &f)) == YSCR_OK) {
        int r;
        int64_t w0;
        if (frames == 0) {
            /* the load rule and the segments at the screen's period, also at
             * sub-frames: the grid counts the screen's vblanks */
            double R;
            ytl_seq s;
            T = f.period;
            if (T <= 0) { yscr_flip(&scr); rc = -1; fprintf(stderr, "gfx_tagging: the screen has no fixed period\n"); break; }
            R = 1e9 * n / (double)T;
            slot_ns = (double)T / n;
            printf("%s, R = %.6f Hz (period %lld ns, %d slot%s a frame), slot %.4f ms%s\n",
                   n == 1 ? "plain display" : n == 4 ? "QUAD4X" : "QUAD12X", R, (long long)T, n, n > 1 ? "s" : "",
                   slot_ns * 1e-6, sim ? "; --sim: virtual clock, null gfx backend, nothing presented" : "");
            if (n > 1 && fabs((double)q.period_ns / (double)T - 1) > 200e-6)
                printf("warning: the layout's period %lld ns is %.0f ppm from the screen's %lld ns: give --period-ns\n",
                       (long long)q.period_ns, ((double)q.period_ns / (double)T - 1) * 1e6, (long long)T);
            tags[T_C].on = n != 12;
            if (n == 12) printf("C is not drawn: QUAD12X shows each channel as gray, so a color tag needs QUAD4X or RGB\n");
            tags[T_A].on = tags[T_B].on = tags[T_R].on = 1;
            for (i = 0; i < N_TAGS; i++) {
                if (!tags[i].on) continue;
                if (load_rule(&tags[i], R, snap)) rule = 3;
                else safety(&tags[i]);
            }
            if (rule) { yscr_flip(&scr); break; }
            printf("tag  field           wave    asked Hz  N         period    hz            period ns   phase\n");
            s = ytl_seq_on(&tl, TRIAL);
            for (i = 0; i < N_TAGS; i++) {
                tag* t = &tags[i];
                if (!t->on) continue;
                if (build_tag(t, &s, i) < 0) return fail("periodic", ytl_error(&tl));
                printf("%-4s %-15s %-7s %-9.4g %-9.4f %-9s %-13.9f %-11lld %.4g rad (%lld ns)\n", t->name, t->field,
                       t->square ? "square" : "sine", t->f_req, t->n_slots, t->locked ? "N slots" : "1 / f", t->inf.hz,
                       (long long)t->inf.period_ns, t->phase, (long long)t->inf.phase_ns);
            }
            t0 = n > 1 ? f.onset + q.latency_ns + q.s[0].onset_ns : f.onset;
            vb0 = f.vblank;
            ytl_anchor(&tl, TRIAL, t0, 0);
        }
        if (f.onset - t0 > (int64_t)(seconds * 1e9) || frames >= max_frames) { yscr_flip(&scr); break; }

        /* the records: each slot's value against the ideal at the slot's
         * place on the grid, if the frame showed on its planned vblank */
        for (i = 0; i < f.n_done; i++) {
            const yscr_record* rec = &f.done[i];
            int ri = (int)(rec->index % RING), ti;
            if (rec->onset == 0) continue;
            if (ring_index[ri] != rec->index || f.index - rec->index >= RING) { unmatched++; continue; }
            records++;
            drops += rec->dropped != 0;
            late += (rec->flags & YSCR_FLIP_LATE_TARGET) != 0;
            if (rec->dropped || (rec->flags & YSCR_FLIP_LATE_TARGET)) {
                /* shown after its vblank: by design not that vblank's value;
                 * counted, not checked */
                for (ti = 0; ti < N_TAGS; ti++) tags[ti].have_prev = 0;
                continue;
            }
            {   /* the records' period: onsets on vblank counts */
                double x, y;
                if (gn == 0) { x0 = ring_vblank[ri]; y0 = rec->onset; }
                x = (double)(ring_vblank[ri] - x0);
                y = (double)(rec->onset - y0);
                gx += x; gy += y; gxx += x * x; gxy += x * y; gn++;
            }
            for (k = 0; k < n; k++) {
                /* the slot's place from the record's own sub-frame onsets
                 * (the screen's layout), not from grid() */
                int64_t ts = n > 1 ? yscr_subframe_onset(&scr, rec, k) : rec->onset;
                int64_t g = (ring_vblank[ri] - vb0) * T + (n > 1 ? ts - yscr_subframe_onset(&scr, rec, 0) : 0);
                if (!ts) { unmatched++; continue; }
                for (ti = 0; ti < N_TAGS; ti++)
                    if (tags[ti].on) check_slot(&tags[ti], g, ts, shown[ri][k][ti]);
            }
        }

        w0 = yrt_real_ns();
        {
            YRT_ZONE(zf, "tag.frame");
            YRT_ZONE_VALUE(zf, n);
            r = (int)(f.index % RING);
            ring_index[r] = f.index;
            ring_vblank[r] = f.vblank;
            if (n == 1) {
                YRT_ZONE(ze, "tag.evaluate");
                ytl_evaluate(&tl, &(ytl_frame){ t0 + grid(f.vblank, 0), T, f.index }, fired, 8);
                ygfx_apply(binds, 5, ytl_values(&tl));
                YRT_ZONE_END(ze);
                refused += ygfx_begin(&gfx, &f) < 0;
                shown[r][0][T_A] = gabor.contrast;
                shown[r][0][T_B] = disc.gate;
                shown[r][0][T_C] = patch.color[0];
                shown[r][0][T_R] = region.opacity;
                refused += ygfx_draw(&gfx, &backdrop) < 0;
                refused += ygfx_draw(&gfx, &gabor) < 0;
                refused += ygfx_draw(&gfx, &disc) < 0;
                refused += ygfx_draw(&gfx, &patch) < 0;
                refused += ygfx_draw(&gfx, &monitor) < 0;
                refused += ygfx_draw(&gfx, &region) < 0;
            } else {
                YRT_ZONE(ze, "tag.evaluate");
                ytl_evaluate(&tl, &(ytl_frame){ t0 + grid(f.vblank, 0), T, f.index }, fired, 8);
                YRT_ZONE_END(ze);
                refused += ygfx_begin(&gfx, &f) < 0;
                for (k = 0; k < n; k++) {
                    float v[N_TAGS] = { 0 };
                    YRT_ZONE(zs, "tag.subframe");
                    YRT_ZONE_VALUE(zs, k);
                    if (ygfx_subframe(&gfx, k, &sf) < 0) { refused++; YRT_ZONE_END(zs); continue; }
                    {
                        /* the slot on the grid with its own length, so a
                         * square is read at its onset + lead x T / n */
                        ytl_frame slot = { t0 + grid(f.vblank, k), sf.period, 0 };
                        YRT_ZONE(zv, "tag.value_at");
                        for (i = 0; i < N_TAGS; i++)
                            if (tags[i].on && !ytl_value_at(&tl, i, &slot, &v[i])) refused++;
                        ygfx_apply(binds, 5, v);   /* the tag monitor copies A */
                        YRT_ZONE_END(zv);
                    }
                    shown[r][k][T_A] = gabor.contrast;
                    shown[r][k][T_B] = disc.gate;
                    shown[r][k][T_C] = patch.color[0];
                    shown[r][k][T_R] = region.opacity;
                    refused += ygfx_draw(&gfx, &backdrop) < 0;
                    refused += ygfx_draw(&gfx, &gabor) < 0;
                    refused += ygfx_draw(&gfx, &disc) < 0;
                    if (tags[T_C].on) refused += ygfx_draw(&gfx, &patch) < 0;
                    refused += ygfx_draw(&gfx, &monitor) < 0;
                    refused += ygfx_draw(&gfx, &region) < 0;
                    YRT_ZONE_END(zs);
                }
            }
            if (ygfx_end(&gfx) < 0) { refused++; fprintf(stderr, "gfx_tagging: %s\n", ygfx_error(&gfx)); }
            YRT_ZONE_END(zf);
        }
        work[frames] = yrt_real_ns() - w0;
        if (refused && frames == 0) fprintf(stderr, "gfx_tagging: a call was refused: %s\n", ygfx_error(&gfx));
        yscr_flip(&scr);
        YRT_FRAME_MARK();
        frames++;
    }
    if (rc != YSCR_OK && rc != YSCR_QUIT) fprintf(stderr, "gfx_tagging: %s\n", rc == -1 ? "no period" : yscr_error(&scr));
    ygfx_close(&gfx);
    yscr_close(&scr);
    ytl_close(&tl);
    if (rule) { free(work); return 3; }

    {
        int broken = refused != 0 || rc == -1, mismatch = 0;
        double Treal = gn > 2 && gn * gxx - gx * gx > 0 ? (gn * gxy - gx * gy) / (gn * gxx - gx * gx) : NAN;
        printf("%d frames, %d flip records (%d dropped a vblank, %d late, %d not matched), %d calls refused\n", frames, records,
               drops, late, unmatched, refused);
        printf("the records' period %.3f ns, %+.2f ppm from the lock period: achieved = hz x lock / records'\n", Treal,
               (Treal / (double)T - 1) * 1e6);
        printf("tag  slots   worst error  bad  hz (resolve)    achieved Hz: records' period  edges or crossings (count)\n");
        for (i = 0; i < N_TAGS; i++) {
            tag* t = &tags[i];
            /* hz is the frequency on the grid; in real time it scales by the
             * lock period over the records' */
            double ft = t->inf.hz;
            double fa = ft * (double)T / Treal, fe = NAN;
            int ok;
            if (!t->on) continue;
            if (t->square && t->rises > 1) fe = 1e9 * (double)(t->rises - 1) / (double)(t->rise_last - t->rise0);
            if (!t->square && t->cn > 2 && t->cn * t->cxx - t->cx * t->cx > 0)
                fe = 1e9 / ((t->cn * t->cxy - t->cx * t->cy) / (t->cn * t->cxx - t->cx * t->cx));
            printf("%-4s %-7lld %-12.3g %-4lld %-15.9f %-29.9f %.9f (%lld)\n", t->name, (long long)t->checked, t->worst,
                   (long long)t->bad, ft, fa, fe, (long long)(t->square ? t->rises : (int64_t)t->cn));
            /* every slot on its ideal; hz is N slots of T / n, or 1 / the
             * period in ns; on the simulated display the records' period is
             * the lock period, so the achieved frequency is hz; a square's
             * edges on it (2 ns over the span); a sine's crossings within
             * 1e-4 */
            ok = t->bad == 0 &&
                 fabs(ft - (t->locked ? 1e9 * n / ((double)T * (double)t->nslots) : 1e9 / (double)t->pd.period_ns)) <= 1e-12 * ft &&
                 (!sim || (t->checked >= (int64_t)(frames - 4) * n && fabs(fa - ft) <= 1e-9 * ft &&
                 (t->square ? fabs(fe - fa) * (double)(t->rise_last - t->rise0) <= 2.0 * fa : fabs(fe - fa) <= 1e-4 * fa)));
            if (!ok) {
                fprintf(stderr, "gfx_tagging: tag %s off: %lld of %lld slots off (worst %.3g); %.9f and %.9f Hz, planned %.9f\n",
                        t->name, (long long)t->bad, (long long)t->checked, t->worst, fa, fe, ft);
                mismatch = 1;
            }
        }
        if (sim && (drops || late || unmatched)) mismatch = 1;
        if (frames > 0) {
            int64_t sum = 0;
            for (i = 0; i < frames; i++) sum += work[i];
            qsort(work, (size_t)frames, sizeof *work, cmp_i64);
            printf("frame work (evaluate, slot values, apply, begin() to end(); %s): mean %.2f us, p50 %.2f, p99 %.2f, max %.2f over %d "
                   "frames; load average %.2f\n", sim ? "null gfx backend" : "the gfx's CPU side", (double)sum / frames * 1e-3,
                   (double)work[frames / 2] * 1e-3, (double)work[(int)((frames - 1) * 0.99)] * 1e-3, (double)work[frames - 1] * 1e-3,
                   frames, loadavg());
        }
        free(work);
        printf("%s\n", mismatch ? "MISMATCH" : "every slot checked on its ideal waveform");
        return broken || (sim && mismatch) ? 1 : 0;
    }
}
