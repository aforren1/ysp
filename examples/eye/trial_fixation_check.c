/* trial_fixation_check.c - a pre-trial fixation check: ysp/eye.h's gaze
 * through a ysp/sig.h graph (ysp/screen.h, ysp/gfx.h).
 *
 * A fixation point at the screen's center. Each trial is three states, as
 * docs/experiment_format.md D20 writes them:
 *   fixate  the point is on; the exit "held" is the filtered gaze inside
 *           the region (FIX_R_DEG) for HOLD_S, counted from the state's
 *           entry or the later entry into the region; once the hold runs,
 *           the gaze may drift out to the break region (the detect's
 *           hysteresis, MARGIN_DEG) without starting it again; no hit
 *           within TIMEOUT_S of the state's first frame ends the trial
 *           "timeout"
 *   cue     a cue beside the point for CUE_S from the state's first frame;
 *           the exit "broke" is the filtered gaze out of the break region
 *           (FIX_R_DEG + MARGIN_DEG), back to fixate; a fourth visit to
 *           fixate (MAX_VISITS 3) ends the trial "too_many_breaks"
 *   end     "ok" when the cue ran its time
 * This is a fixation check (a region and a hold), the lab's usual
 * fixation control. It detects no fixation: the tracker's events and the
 * analysis do that (docs/devices_spec.md).
 *
 * The gaze is the mouse, through ysp/eye.h's mouse emulation
 * (YEYE_BACKEND_MOUSE): the tracker makes samples at --rate from the
 * pointer, with the noise, dropout and latency knobs, for both eyes, and
 * sends each eye's sample as a GAZE yin_event (desc.gaze_events; code
 * YIN_EYE_LEFT or _RIGHT). The graph (open_graph()):
 *   gaze (role, an adapter of one eye source, the left eye by code) ->
 *   lowpass (--cutoff, --order) -> distance to the point -> detect "held"
 *   (le, hold, hysteresis) and detect "broke" (ge, entry now); bind of the
 *   filtered gaze for the dot.
 * Design notes and measurements: docs/sig.md, "Check fixation before a
 * trial".
 *
 * Data. --out, one row per trial: trial_index, pass (0 exact, 1 with the
 * knobs; window: 0), scenario, outcome (ok, timeout, too_many_breaks),
 * fixate_visits, breaks, held_s (the last "held" hit, from the trial's
 * first frame onset), held_err_s (--sim: held_s minus the scripted entry
 * plus HOLD_S), break_s (the first "broke" hit), break_err_s (--sim: minus
 * the scripted exit), end_s (the exit that ended the trial). Empty: none.
 *
 * Usage: trial_fixation_check [--sim [--edge]] [--rate HZ] [--cutoff HZ] [--order N] [--noise PX]
 *          [--dropout P] [--latency-ms MS] [--hysteresis PX] [--trials N] [--out FILE]
 *   --sim            the simulated display and the virtual clock, a scripted
 *                    gaze; two passes of the scenarios (exact, then with the
 *                    knobs); checks every hit and outcome
 *   --edge           with --sim: no checks; the gaze lands near the
 *                    region's edge, with noise, and the hold's delay is
 *                    printed per distance from the edge
 *   --rate HZ        gaze samples per second (1000; --sim: a divisor of 1e9)
 *   --cutoff HZ      the lowpass's cutoff; 0: no filter (30)
 *   --order N        1 or 2 first-order sections (1)
 *   --noise PX, --dropout P, --latency-ms MS   the emulation's knobs; --sim's
 *                    second pass (6 px, 0.05, 5 ms); a window: 0. The
 *                    scenario "drift" rests 9 px inside the break radius:
 *                    with 6 px and a cutoff of 60 Hz or none, the noise
 *                    breaks it, so give those --noise 2
 *   --hysteresis PX  "held"'s hysteresis: a running hold ends only past
 *                    the region plus this (MARGIN_DEG, 18 px: the break
 *                    region's edge); 0 restarts the hold on every sample
 *                    past the region
 *   --trials N       a window: trials before the end (10)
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
#define YSP_SIG_IMPLEMENTATION
#include "ysp/sig.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The design (s, deg; px from the emulation's 36 px per degree) */
#define PPD           36.0    /* yeye_mouse_desc.ppd's default                */
#define FIX_R_DEG     2.0     /* the fixation region                          */
#define MARGIN_DEG    0.5     /* the break region is this much larger, and
                               * a running hold's hysteresis               */
#define HOLD_S        0.3
#define CUE_S         0.5
#define TIMEOUT_S     2.0
#define ITI_S         0.3
#define MAX_VISITS    3
#define CUTOFF_HZ     30.0
#define FC_PI         3.14159265358979323846

enum { S_ITI, S_FIXATE, S_CUE };
enum { OUT_NONE, OUT_OK, OUT_TIMEOUT, OUT_TOO_MANY };
static const char* const out_name[] = { "", "ok", "timeout", "too_many_breaks" };
/* The task's graph, then the adapter's source */
enum { N_GAZE, N_LP, N_DIST, N_HELD, N_BROKE, N_BIND, N_EXP };
enum { MAX_HITS = 8, EVBUF = 4096, MAX_FRAMES = 1 << 17 };

/* The scripted gaze and the self-checks of --sim, at the end of the file.
 * Without sim_begin() each call does nothing. */
static void sim_begin(void);
static int sim_trials(void);
static void sim_trial_start(int trial, int64_t t0, int64_t period);
static void sim_feed_due(int next_trial, int64_t now);
static void sim_gaze(const yin_event* e);
static void sim_trial_done(int trial, int pass);
static int sim_pass_done(int pass, const int64_t* cost, int n_frames, double ev_per_frame);

static struct {
    bool sim, edge;
    int rate, order, trials;
    double cutoff, noise, dropout, latency_ms, hyst;
    const char* out_path;
} opt = { .rate = 1000, .order = 1, .trials = 10, .cutoff = CUTOFF_HZ, .noise = -1, .dropout = -1, .latency_ms = -1,
          .hyst = MARGIN_DEG * PPD, .out_path = "trial_fixation_check.csv" };

static yscr_screen scr;
static ygfx_gfx gfx;
static yeye_tracker eye;
static ysig_graph sg;
static ysig_node exp_nodes[N_EXP], ad_nodes[1];
static uint64_t sig_arena[(2048u << 10) / 8];   /* the window of checkpoints is most of it */
static float sig_ch[2];
static FILE* out;
static ygfx_stim fix_dot, region, cue, gaze_dot;
static float fx, fy;                  /* the fixation point, window px */
static double r_px, r_break_px;

/* Where the run is */
static yin_event evbuf[EVBUF];
static int n_ev;
static int64_t gaze_t;                /* the newest tracker event fed: input known to here */
static bool gaze_seen;
static struct {
    int index, pass, state, outcome, visits, n_held, n_broke;
    int64_t t0, entry_t, entry_onset, t_end;
    int64_t held[MAX_HITS], broke[MAX_HITS];
} tr;

static bool fail(const char* why) {
    fprintf(stderr, "trial_fixation_check: %s\n", why);
    return false;
}

static int parse_options(int argc, char** argv) {
    int i;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--sim")) opt.sim = 1;
        else if (!strcmp(argv[i], "--edge")) opt.edge = 1;
        else if (!strcmp(argv[i], "--rate") && i + 1 < argc) opt.rate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cutoff") && i + 1 < argc) opt.cutoff = atof(argv[++i]);
        else if (!strcmp(argv[i], "--order") && i + 1 < argc) opt.order = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--noise") && i + 1 < argc) opt.noise = atof(argv[++i]);
        else if (!strcmp(argv[i], "--dropout") && i + 1 < argc) opt.dropout = atof(argv[++i]);
        else if (!strcmp(argv[i], "--latency-ms") && i + 1 < argc) opt.latency_ms = atof(argv[++i]);
        else if (!strcmp(argv[i], "--hysteresis") && i + 1 < argc) opt.hyst = atof(argv[++i]);
        else if (!strcmp(argv[i], "--trials") && i + 1 < argc) opt.trials = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) opt.out_path = argv[++i];
        else {
            fprintf(stderr, "usage: trial_fixation_check [--sim [--edge]] [--rate HZ] [--cutoff HZ] [--order N] "
                            "[--noise PX] [--dropout P] [--latency-ms MS] [--hysteresis PX] [--trials N] [--out FILE]\n");
            return 2;
        }
    }
    /* the sim's expected sample times are whole ns only for these */
    if (opt.rate < 1 || opt.rate > 2000 || (opt.sim && 1000000000 % opt.rate) || (opt.order != 1 && opt.order != 2) ||
        !(opt.cutoff >= 0 && (opt.cutoff == 0 || opt.cutoff < opt.rate / 2.0)) || opt.hyst < 0 || opt.trials < 1 ||
        (opt.edge && !opt.sim) || opt.noise > 100 || opt.dropout > 1 || opt.latency_ms > 1000) {
        fprintf(stderr, "trial_fixation_check: --rate 1..2000 (--sim: a divisor of 1e9), --order 1 or 2, --cutoff 0 or "
                        "under half the rate, --edge with --sim, --noise to 100, --dropout to 1, --latency-ms to 1000\n");
        return 2;
    }
    return 0;
}

/* The tracker's events. In --sim the tracker is manual: yeye_poll() calls
 * this on the frame thread, so the event goes straight to the frame's
 * buffer. In a window the reader thread calls it: the screen's input
 * bridge carries the event to the frame loop's poll. */
static void take_event(const yin_event* e);
static void sink(void* ctx, const yin_event* e) {
    (void)ctx;
    if (opt.sim) take_event(e);
    else (void)yscr_push_input(e);
}

/* The graph's calls of one frame, together, so --sim can time them */
static void flush_events(void) {
    if (n_ev) (void)ysig_feed_n(&sg, evbuf, n_ev);
    n_ev = 0;
}
static void take_event(const yin_event* e) {
    /* any tracker event says what the eye did up to its time: a lost eye's
     * PROXIMITY too */
    if (e->kind == YIN_KIND_EYE && e->t > gaze_t) gaze_t = e->t;
    if (e->kind == YIN_KIND_EYE && e->control == YIN_EYE_GAZE && e->type == YIN_SAMPLE) {
        gaze_seen = true;
        sim_gaze(e);
    }
    if (n_ev == EVBUF) flush_events();
    evbuf[n_ev++] = *e;
}

/* The emulation's latency knob, ns: --sim's second pass and a window */
static int64_t knob_latency_ns(void) {
    return (int64_t)((opt.latency_ms >= 0 ? opt.latency_ms : opt.sim ? 5 : 0) * 1e6);
}

/* The longest time from a sample's stamp to the poll that reads it (the
 * player's B, docs/player.md). --sim: the latency knob exactly, since the
 * manual tracker makes every sample due by the poll. A window adds the
 * reader's 0.5 ms step and its wake-up, 1 ms in all: not measured, and a
 * real tracker's bound comes from a measurement on the rig. */
static int64_t late_bound_ns;

/* The emulated tracker. --sim pass 1 and a window take the knobs. */
static int64_t sim_clock;
static int64_t sim_now(void* ctx) { (void)ctx; return sim_clock; }
static bool open_tracker(int pass) {
    double noise = opt.noise >= 0 ? opt.noise : opt.sim ? 6 : 0;
    double drop = opt.dropout >= 0 ? opt.dropout : opt.sim ? 0.05 : 0;
    bool knobs = !opt.sim || pass == 1 || opt.edge;
    yeye_mouse_desc md = { .rate_hz = opt.rate,
                           /* both eyes (0), each with its own noise: the
                            * source takes the left eye by code */
                           .noise_px = knobs ? (float)noise : 0,
                           .dropout = knobs ? (float)drop : 0,
                           .latency_ns = knobs ? knob_latency_ns() : 0,
                           .seed = 20261215u + (uint64_t)pass };
    late_bound_ns = md.latency_ns + (opt.sim ? 0 : YRT_MS(1));
    /* the script's clock starts where the virtual clock is: a tracker
     * opened at 0 would owe every sample since */
    if (opt.sim) sim_clock = yrt_now_ns() > sim_clock ? yrt_now_ns() : sim_clock;
    /* --sim: the script's clock, so the samples are a function of the
     * script; the frame loop sets it to the onset before each poll */
    if (!yeye_open(&eye, &(yeye_desc){ .backend = YEYE_BACKEND_MOUSE, .device = 1, .role = "gaze",
                                       .screen_w = (int)(2 * fx), .screen_h = (int)(2 * fy), .sink = sink,
                                       .gaze_events = true, .manual = opt.sim, .mouse = &md,
                                       .now = opt.sim ? sim_now : NULL }))
        return fail(yeye_error(&eye));
    if (yeye_wait_running(&eye, YRT_S(2)) != YEYE_RUNNING) return fail(yeye_error(&eye));
    if (!opt.sim || pass == 0 || opt.edge)
        printf("tracker: mouse emulation, %d Hz, both eyes (the graph takes the left); noise %.1f px, dropout %.2f, "
               "latency %.1f ms\n", opt.rate, md.noise_px, md.dropout, (double)md.latency_ns / 1e6);
    return true;
}

/* The task's part reads the role "gaze" and knows no device. The filter
 * comes before the distance, so the hold and the break see one signal,
 * the one the dot shows. */
static void task_nodes(void) {
    ysig_node* n = exp_nodes;
    n[N_GAZE] = ysig_node_of(YSIG_OP_ROLE, -1, -1);
    if (opt.cutoff > 0)
        n[N_LP] = YSIG_NODE(YSIG_OP_LOWPASS, N_GAZE, -1, .p = {
            [YSIG_LOWPASS_CUTOFF] = opt.cutoff, [YSIG_LOWPASS_ORDER] = opt.order, [YSIG_LOWPASS_RATE] = opt.rate });
    else
        n[N_LP] = ysig_node_of(YSIG_OP_OFFSET, N_GAZE, -1);   /* the identity: the indices stay */
    n[N_DIST] = YSIG_NODE(YSIG_OP_DISTANCE, N_LP, -1, .p = { [YSIG_DISTANCE_POINT_X] = fx, [YSIG_DISTANCE_POINT_Y] = fy });
    /* the hold starts inside the region and goes on out to the region
     * plus the hysteresis (sig.h 0.8.0), so tracker noise near the edge
     * does not start it again */
    n[N_HELD] = YSIG_NODE(YSIG_OP_DETECT, N_DIST, -1, .name = "held", .p = {
        [YSIG_DETECT_TEST] = YSIG_TEST_LE, [YSIG_DETECT_LEVEL] = r_px, [YSIG_DETECT_HYSTERESIS] = opt.hyst,
        [YSIG_DETECT_HOLD] = HOLD_S, [YSIG_DETECT_START] = 1 });          /* armed at fixate's entry */
    /* "held" gives one hit per arm, for an entry: leaving needs its own
     * test. Entry now: a gaze already out at the cue's entry is a break
     * then. The sample that ends a hold is tested after the hold ends, so
     * it can be out of both regions when "broke" arms at the hit's time;
     * with entry arm that break would be held. No hysteresis: one hit per
     * arm and no hold, so it would change nothing */
    n[N_BROKE] = YSIG_NODE(YSIG_OP_DETECT, N_DIST, -1, .name = "broke", .p = {
        [YSIG_DETECT_TEST] = YSIG_TEST_GE, [YSIG_DETECT_LEVEL] = r_break_px,
        [YSIG_DETECT_START] = 1, [YSIG_DETECT_ENTRY] = YSIG_ENTRY_NOW });
    n[N_BIND] = YSIG_NODE(YSIG_OP_BIND, N_LP, -1, .p = { [YSIG_BIND_CHANNEL] = 0 });
}

static bool open_graph(void) {
    ysig_adapter ad = { .role = "gaze", .name = "eye.h gaze events", .type = YSIG_TYPE_GAZE,
                        .units = YSIG_UNITS_DISPLAY_PX, .nodes = ad_nodes, .n_nodes = 1 };
    /* a window of checkpoints, as the player keeps: "held" is armed at a
     * break's time, which the graph has already passed when it hands out
     * the break, and a sample that arrives after a frame with a later
     * onset (the tracker's latency) runs the graph again from one. Its span
     * is the player's rule: the lateness bound plus three frames (60 Hz
     * assumed), over 7/8 */
    int64_t span = ((knob_latency_ns() + YRT_MS(1) + 3 * 16666667) * 8 + 6) / 7;
    ysig_desc d;
    /* the left eye: an any-code source would take each binocular sample
     * twice, once per eye */
    ad_nodes[0] = YSIG_NODE(YSIG_OP_SOURCE, -1, -1, .lanes = 2, .p = {
        [YSIG_SOURCE_KIND] = YIN_KIND_EYE, [YSIG_SOURCE_CONTROL] = YIN_EYE_GAZE,
        [YSIG_SOURCE_TIER] = yeye_source(&eye).tier, [YSIG_SOURCE_BY_CODE] = 1, [YSIG_SOURCE_CODE] = YIN_EYE_LEFT });
    task_nodes();
    d = (ysig_desc){ .nodes = exp_nodes, .n_nodes = N_EXP,
                     .roles = &(ysig_role){ .name = "gaze", .type = YSIG_TYPE_GAZE, .units = YSIG_UNITS_DISPLAY_PX },
                     .n_roles = 1, .adapters = &ad, .n_adapters = 1, .channels = sig_ch, .n_channels = 2,
                     .arena = sig_arena, .catchup_frames = 8, .catchup_ns = span > YRT_MS(50) ? span : YRT_MS(50) };
    d.arena_size = ysig_arena_size(&d);
    if (d.arena_size == 0 || d.arena_size > sizeof sig_arena) {
        char err[256];
        if (!ysig_check(&d, err, sizeof err)) return fail(err);
        fprintf(stderr, "trial_fixation_check: the graph needs %llu bytes of arena\n", (unsigned long long)d.arena_size);
        return false;
    }
    if (!ysig_open(&sg, &d)) return fail(ysig_error(&sg));
    return true;
}

static ygfx_stim disc(float d, float stroke, float r, float g, float b) {
    return ygfx_shape(&(ygfx_shape_desc){ .shape = YGFX_CIRCLE, .place = YGFX_TOP_LEFT,   /* the gaze's window px */
                                          .x = fx, .y = fy, .w = d, .h = d, .stroke = stroke, .color = { r, g, b } });
}

static bool open_task(void) {
    float W, H;
    if (!ygfx_open_screen(&gfx, &scr,
                          &(yscr_desc){ .backend = opt.sim ? YSCR_BACKEND_SIM : 0, .windowed = true, .window_w = 1024,
                                        .window_h = 768 },
                          &(ygfx_desc){ .background = { 0.5f, 0.5f, 0.5f } }))
        return fail(ygfx_error(&gfx));
    ygfx_size(&gfx, &W, &H);
    fx = W / 2;
    fy = H / 2;
    r_px = FIX_R_DEG * PPD;
    r_break_px = (FIX_R_DEG + MARGIN_DEG) * PPD;
    fix_dot = disc(8, 0, 1, 1, 1);
    region = disc((float)(2 * r_px), 1, 0.35f, 0.35f, 0.35f);
    cue = disc(16, 0, 0.9f, 0.7f, 0.1f);
    cue.x = fx + 4 * (float)PPD;
    gaze_dot = disc(10, 0, 0.1f, 0.85f, 0.2f);
    if (!open_tracker(0) || !open_graph()) return false;
    out = fopen(opt.out_path, "w");
    if (!out) return fail("cannot write the data file");
    fprintf(out, "# region %.1f px (%.2f deg), break %.1f px, hold %.3f s, cue %.3f s, timeout %.3f s, max visits %d\n",
            r_px, FIX_R_DEG, r_break_px, HOLD_S, CUE_S, TIMEOUT_S, MAX_VISITS);
    fprintf(out, "# gaze %d Hz; lowpass %.3g Hz order %d (0: none); hysteresis %.3g px; %s\n", opt.rate, opt.cutoff,
            opt.order, opt.hyst, opt.sim ? "scripted gaze (tier SIM)" : "the mouse as gaze");
    fprintf(out, "trial_index,pass,scenario,outcome,fixate_visits,breaks,held_s,held_err_s,break_s,break_err_s,end_s\n");
    return true;
}

/* A trial starts on the first frame after the ITI: the experiment's nodes
 * restart, and "held" arms at the point's onset */
static void start_trial(const yscr_frame* f, int index, int pass) {
    memset(&tr, 0, sizeof tr);
    tr.index = index;
    tr.pass = pass;
    tr.t0 = tr.entry_t = tr.entry_onset = f->onset;
    tr.state = S_FIXATE;
    tr.visits = 1;
    ysig_reset_trial(&sg, f->onset);
    ysig_arm(&sg, N_HELD, f->onset);
    sim_trial_start(index, f->onset, f->period);
}

/* The detects stop at the exit's time. A plain ysig_disarm() ends the arm
 * at the graph's input time, which is the onset of the frame just made,
 * ahead of the tracker's samples: a sample between the exit and that
 * onset could still give a hit. (Before sig.h 0.8.0 the samples that
 * arrived after a plain disarm also counted late_unverified: 12 in the
 * --sim run at 2 ms latency.) */
static void end_trial(int outcome, int64_t t) {
    tr.outcome = outcome;
    tr.t_end = t;
    tr.state = S_ITI;
    ysig_disarm_at(&sg, N_HELD, t);
    ysig_disarm_at(&sg, N_BROKE, t);
}

/* The exits of D20: a hit, or a time from the state's first frame onset;
 * the earliest wins. Only what the complete gaze decides is taken (the
 * player's rule, docs/player.md "late input"): a hit at or before
 * `complete`, a time at or before it. A hit the graph found ahead of the
 * gaze, a frame's hold among them, stays queued, and a late sample may
 * still move it. An arm can hand out hits at once (an arm in the past runs
 * the graph again), so the loop asks again after each change. A hit before
 * its state's entry does not count (D20 rule 3). Hits later than the
 * timed exit stay queued: the disarm at that time takes them back, and
 * one handed out would count as superseded (arm_hits_superseded). */
static void run_exits(const yscr_frame* f, int64_t complete) {
    ysig_hit h[MAX_HITS];
    int n, i, changed = 1;
    while (changed && tr.state != S_ITI) {
        int64_t t_hit = INT64_MAX, t_time = tr.entry_onset + YRT_S(tr.state == S_FIXATE ? TIMEOUT_S : CUE_S);
        changed = 0;
        n = ysig_detected_to(&sg, h, MAX_HITS, complete < t_time ? complete : t_time);
        for (i = 0; i < n; i++)
            if (h[i].node == (tr.state == S_FIXATE ? N_HELD : N_BROKE) && h[i].t >= tr.entry_t && h[i].t < t_hit)
                t_hit = h[i].t;
        if (t_hit == INT64_MAX && complete < t_time) break;
        if (tr.state == S_FIXATE) {
            if (t_hit > t_time) { end_trial(OUT_TIMEOUT, t_time); break; }
            if (tr.n_held < MAX_HITS) tr.held[tr.n_held] = t_hit;
            tr.n_held++;
            tr.state = S_CUE;
            ysig_arm(&sg, N_BROKE, t_hit);
        } else {
            if (t_hit > t_time) { end_trial(OUT_OK, t_time); break; }
            if (tr.n_broke < MAX_HITS) tr.broke[tr.n_broke] = t_hit;
            tr.n_broke++;
            if (++tr.visits > MAX_VISITS) {
                tr.visits = MAX_VISITS;
                end_trial(OUT_TOO_MANY, t_hit);
                break;
            }
            tr.state = S_FIXATE;
            ysig_arm(&sg, N_HELD, t_hit);
        }
        /* the new state's first frame is this one: every hit handed out is
         * at or before its onset */
        tr.entry_t = t_hit;
        tr.entry_onset = f->onset;
        changed = 1;
    }
}

static void write_row(int pass, const char* scen, double held_err, double break_err) {
    char hs[32] = "", he[32] = "", bs[32] = "", be[32] = "";
    if (tr.n_held) snprintf(hs, sizeof hs, "%.6f", YRT_TO_S(tr.held[(tr.n_held > MAX_HITS ? MAX_HITS : tr.n_held) - 1] - tr.t0));
    if (tr.n_broke) snprintf(bs, sizeof bs, "%.6f", YRT_TO_S(tr.broke[0] - tr.t0));
    if (!isnan(held_err)) snprintf(he, sizeof he, "%.6f", held_err);
    if (!isnan(break_err)) snprintf(be, sizeof be, "%.6f", break_err);
    fprintf(out, "%d,%d,%s,%s,%d,%d,%s,%s,%s,%s,%.6f\n", tr.index, pass, scen, out_name[tr.outcome], tr.visits,
            tr.n_broke, hs, he, bs, be, YRT_TO_S(tr.t_end - tr.t0));
    if (!opt.sim)
        printf("trial %d: %s, %d visit%s to fixate, %d break%s\n", tr.index, out_name[tr.outcome], tr.visits,
               tr.visits == 1 ? "" : "s", tr.n_broke, tr.n_broke == 1 ? "" : "s");
}

static void draw(const yscr_frame* f) {
    ygfx_begin(&gfx, f);
    if (tr.state != S_ITI) {
        ygfx_draw(&gfx, &region);
        ygfx_draw(&gfx, &fix_dot);
    }
    if (tr.state == S_CUE) ygfx_draw(&gfx, &cue);
    /* the filtered gaze, as the detects see it */
    gaze_dot.x = sig_ch[0];
    gaze_dot.y = sig_ch[1];
    if (gaze_seen) ygfx_draw(&gfx, &gaze_dot);
    ygfx_end(&gfx);
}

/* The frame's input. A window: the mouse goes to the tracker with SDL's
 * time, and the tracker's events come back through the input bridge.
 * --sim: the script is known up to the onset, so the tracker's clock goes
 * there first (a feed later than its now is taken as now), then the feeds,
 * then the samples due by then. */
static void poll_input(const yscr_frame* f, int next_trial) {
    static uint32_t buttons;
    static float mx, my;
    SDL_Event ev;
    yin_event in;
    while (yscr_poll(&scr, &ev, NULL)) {
        if (!yscr_event_input(&scr, &ev, &in)) continue;
        if (in.kind == YIN_KIND_EYE) take_event(&in);
        else if (in.kind == YIN_KIND_MOUSE) {
            /* right button: the eyes closed; middle: out of view */
            uint32_t bit = in.control == 3 ? YEYE_FEED_BLINK : in.control == 2 ? YEYE_FEED_LOST : 0;
            if (in.type == YIN_SAMPLE && in.control == YIN_AXIS_POSITION) { mx = in.x; my = in.y; }
            else if (in.type == YIN_PRESS) buttons |= bit;
            else if (in.type == YIN_RELEASE) buttons &= ~bit;
            else continue;
            (void)yeye_mouse_feed(&eye, mx, my, in.t, buttons);
        }
    }
    if (opt.sim) {
        sim_clock = f->onset;
        sim_feed_due(next_trial, f->onset);
        (void)yeye_poll(&eye);
    }
}

/* The window's counts: any of the last group would make a hit time
 * wrong. Late polls are the frames run again for a late sample, which see
 * it past their poll (the tracker's latency, not a bad stamp); samples
 * before a reset are the ITI's, which came after the trial's reset. */
static bool print_graph_stats(void) {
    ysig_stats st;
    int64_t bad;
    ysig_get_stats(&sg, &st);
    bad = st.arm_hits_retracted + st.arm_hits_superseded + st.late_hits_voided + st.hits_lost + st.arm_past_far +
          st.arm_past_full + st.late_far + st.late_full + st.arm_unverified + st.late_unverified;
    printf("graph: %lld events taken, %lld hits, %lld arms run again; %lld late polls (at most %.3f ms), %lld samples "
           "before a reset; %lld hits undone or placements outside the window or unverified\n",
           (long long)st.taken, (long long)st.hits, (long long)st.arm_caught_up, (long long)st.late_poll,
           (double)st.late_poll_max_ns / 1e6, (long long)st.late_barrier, (long long)bad);
    if (bad)
        printf("graph: retracted %lld, superseded %lld, voided %lld, lost %lld, arm far %lld, arm full %lld, late far "
               "%lld, late full %lld, arm unverified %lld, late unverified %lld\n",
               (long long)st.arm_hits_retracted, (long long)st.arm_hits_superseded, (long long)st.late_hits_voided,
               (long long)st.hits_lost, (long long)st.arm_past_far, (long long)st.arm_past_full, (long long)st.late_far,
               (long long)st.late_full, (long long)st.arm_unverified, (long long)st.late_unverified);
    return bad == 0;
}

static int64_t frame_cost[MAX_FRAMES];

int main(int argc, char** argv) {
    int rc, pass, n_pass, trial = 0, n_trials, n_frames = 0, failed = 0, aborted = 0;
    int64_t iti_end = 0, n_events = 0, t_start, poll_t;

    if ((rc = parse_options(argc, argv)) != 0) return rc;
    if (opt.sim) {
        yrt_virtual_begin(0);   /* ysp/rt.h's virtual clock: the same run on any host */
        sim_begin();
    }
    if (!open_task()) return 1;
    n_pass = opt.sim && !opt.edge ? 2 : 1;
    n_trials = opt.sim ? sim_trials() : opt.trials;
    printf("signal path: %d nodes; lowpass %s; region %.0f px, break %.0f px, hold %.0f ms\n", sg.n,
           opt.cutoff > 0 ? (opt.order == 2 ? "2nd order" : "1st order") : "none", r_px, r_break_px, HOLD_S * 1e3);
    if (opt.cutoff > 0) printf("lowpass cutoff %.3g Hz\n", opt.cutoff);

    for (pass = 0; pass < n_pass && !failed && !aborted; pass++) {
        if (pass > 0 && !open_tracker(pass)) { failed = 1; break; }
        t_start = opt.sim ? sim_clock : yrt_now_ns();
        ysig_reset(&sg, t_start);
        gaze_t = t_start;
        tr.state = S_ITI;
        n_frames = 0;
        n_events = 0;
        iti_end = INT64_MIN;   /* an ITI before the first trial too: the gaze settles */
        for (trial = 0; trial < n_trials || tr.state != S_ITI;) {
            yscr_frame f;
            int64_t c0, complete;
            rc = yscr_begin(&scr, &f);
            if (rc == YSCR_QUIT) { aborted = 1; break; }
            if (rc != YSCR_OK) { fail(yscr_error(&scr)); failed = 1; break; }
            if (iti_end == INT64_MIN) iti_end = f.onset + YRT_S(ITI_S);
            poll_t = opt.sim ? f.onset : yrt_now_ns();
            poll_input(&f, trial);

            c0 = yrt_real_ns();
            n_events += n_ev;
            flush_events();
            if (tr.state == S_ITI && trial < n_trials && f.onset >= iti_end) start_trial(&f, trial, pass);
            /* the poll: gaze is known up to its newest sample, not to the
             * clock. A tracker's samples lag (latency); a poll at the clock
             * would let the filter's view and a hold run ahead of them.
             * run_exits() also holds back a hit past the complete gaze, so
             * --sim passes without this rule alone; without both, late_exit
             * fails. With no filter the distance is no view, a frame runs
             * its hold to the onset whatever the poll, and only run_exits()
             * stops it */
            if (ysig_frame(&sg, &(ysig_frame_in){ f.index, f.onset, 0, NULL, 0, gaze_t < f.onset ? gaze_t : f.onset,
                                                 true }) != 0) {
                fail(ysig_error(&sg));
                failed = 1;
                break;
            }
            /* the gaze is complete to here: the tracker stamps in order, and
             * no sample stamped before the poll minus the bound can still
             * come (docs/player.md, "Complete to") */
            complete = gaze_t - 1 > poll_t - late_bound_ns ? gaze_t - 1 : poll_t - late_bound_ns;
            if (tr.state != S_ITI) {
                run_exits(&f, complete);
                if (tr.state == S_ITI) {
                    sim_trial_done(trial, pass);
                    if (!opt.sim) write_row(pass, "mouse", NAN, NAN);
                    trial++;
                    iti_end = f.onset + YRT_S(ITI_S);
                }
            }
            if (n_frames < MAX_FRAMES) frame_cost[n_frames++] = yrt_real_ns() - c0;
            draw(&f);
            yscr_flip(&scr);
        }
        yeye_close(&eye);   /* first: in a window its sink pushes into the screen's queue */
        if (opt.sim && !failed && !aborted)
            failed |= sim_pass_done(pass, frame_cost, n_frames, n_frames ? (double)n_events / n_frames : 0);
    }
    fclose(out);
    ygfx_close(&gfx);
    yscr_close(&scr);
    if (!print_graph_stats() && opt.sim) failed = 1;
    if (!opt.sim) printf("%d trials written to %s%s\n", trial, opt.out_path, aborted ? " (stopped with Shift+Esc)" : "");
    if (opt.sim && !opt.edge) printf("--sim: %s\n", failed ? "a check failed" : "every hit and outcome came out as scripted");
    return failed;
}

/* ---- The scripted participant and the self-checks (--sim) -------------
 *
 * The gaze is a list of jumps (a saccade takes no time here): from t_s on
 * the trial's first frame onset (or on the jump before, with rel), the
 * gaze is at (dx, dy) deg from the point. Each jump that should start the
 * hold (ENTER) or end the cue (BREAK, AT_HELD) gives an expected hit: the
 * first sample at or after the jump (each sample holds the newest feed at
 * or before it), then the filter's step response, sample by sample, until
 * the distance passes the level: after m samples a first-order section
 * leaves b^m of the step and two leave b^m (1 + m a), a = 1 - exp(-2 pi fc
 * / rate), b = 1 - a. In pass 0 (no knobs) the hits must be those exactly,
 * and each sample's position the script's. Pass 1 (noise, dropout,
 * latency) must give the same outcomes, visits and breaks, with every hit
 * within SIM_TOL_S.
 *
 * Two scenarios aim at the frame loop's rules. late_exit: a hold that
 * would end just before a frame's onset is broken two samples before its
 * end; with the tracker's latency those samples arrive after that frame.
 * With no filter that frame finds the hold complete at its onset, and
 * taking the hit at once would start the cue; run_exits() waits for the
 * complete gaze, and the late samples remove it. A lowpass is a view, so
 * a frame's hold clock is the poll, and the poll rule alone stops it:
 * remove both rules to see it fail with the filter (pass 1 only, as pass
 * 0 has no latency). leave_at_end: the gaze jumps 20 deg out at the
 * sample that ends the hold, far enough that the first filtered sample
 * (30 Hz, first order, 1 kHz) is past the break radius before "broke"
 * arms; only entry now sees it. */
#define SIM_TOL_S     0.005
enum { J_NONE, J_ENTER, J_BREAK, J_SYNC, J_EXIT, J_AT_HELD };
/* J_SYNC: an entry whose hold would end just before a frame onset (no
 * hit); J_EXIT: out of the hold's band two samples before that hold's end;
 * J_AT_HELD: a break at the previous expected "held" hit */
typedef struct sim_jump { double t_s, dx, dy; int what, rel; } sim_jump;
typedef struct sim_scen {
    const char* name;
    int outcome, visits;
    int n;
    sim_jump j[8];
} sim_scen;
static const sim_scen scen[] = {
    { "hold", OUT_OK, 1, 2, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0.3, -0.2, J_ENTER, 0 } } },
    /* out again before the hold ends: it starts over */
    { "wander", OUT_OK, 1, 4, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0, 0, J_NONE, 0 }, { 0.45, 4, 0, J_NONE, 0 },
                                { 0.60, 0.2, 0.3, J_ENTER, 0 } } },
    { "break_retry", OUT_OK, 2, 4, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0, 0, J_ENTER, 0 }, { 0.80, 5, 3, J_BREAK, 0 },
                                     { 1.00, 0.2, 0.1, J_ENTER, 0 } } },
    /* past the region, inside the break region: no break */
    { "drift", OUT_OK, 1, 3, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0, 0, J_ENTER, 0 }, { 0.75, 2.25, 0, J_NONE, 0 } } },
    /* near, never in */
    { "timeout", OUT_TIMEOUT, 1, 2, { { 0, 5, 0, J_NONE, 0 }, { 0.50, 2.3, 0, J_NONE, 0 } } },
    { "too_many", OUT_TOO_MANY, 3, 7, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0, 0, J_ENTER, 0 }, { 0.80, -5, 2, J_BREAK, 0 },
                                        { 1.00, 0, 0, J_ENTER, 0 }, { 1.50, -5, 2, J_BREAK, 0 },
                                        { 1.70, 0, 0, J_ENTER, 0 }, { 2.20, 5, -3, J_BREAK, 0 } } },
    { "late_exit", OUT_OK, 1, 4, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0, 0, J_SYNC, 0 }, { 0, 4, 0, J_EXIT, 0 },
                                   { 0.10, 0.1, 0.1, J_ENTER, 1 } } },
    { "leave_at_end", OUT_OK, 2, 4, { { 0, 8, 0, J_NONE, 0 }, { 0.30, 0, 0, J_ENTER, 0 }, { 0, 20, 0, J_AT_HELD, 0 },
                                      { 0.20, 0, 0, J_ENTER, 1 } } },
};
#define N_SCEN ((int)(sizeof scen / sizeof scen[0]))
/* --edge: the gaze lands this far inside the region's edge, px */
static const double edge_px[] = { 24, 16, 12, 8, 4, 2 };
#define N_EDGE ((int)(sizeof edge_px / sizeof edge_px[0]))
#define EDGE_REPS 20

static bool sim_on;
static int sim_cur, sim_next_jump, sim_iti_for = -1;
static int64_t sim_jt[8];   /* the trial's jump times */
static int64_t grid0, sim_period;
static sim_scen sim_edge;
/* the feeds so far (window px), to check each sample against */
static struct { int64_t t; float x, y; } sim_fed[64];
static int n_fed;
static uint64_t pos_bad, grid_bad, n_gaze;
static int pass_failed, sim_pass;
/* the expected hits of the trial, and the errors seen */
static int64_t exp_held[MAX_HITS], exp_broke[MAX_HITS], true_held[MAX_HITS], true_broke[MAX_HITS];
static int n_exp_held, n_exp_broke;
static double err_held_min, err_held_max, err_held_sum, err_brk_min, err_brk_max, err_brk_sum, dev_max;
static int n_err_held, n_err_brk;
/* --edge: per distance, trials with a hold, the sum of its delay */
static int edge_done[N_EDGE];
static double edge_delay[N_EDGE], edge_delay_max[N_EDGE];
static int edge_breaks[N_EDGE];

static void sim_begin(void) {
    sim_on = true;
    sim_period = 1000000000 / opt.rate;
}
static int sim_trials(void) { return opt.edge ? N_EDGE * EDGE_REPS : N_SCEN; }

static const sim_scen* scen_of(int trial) {
    if (!opt.edge) return &scen[trial];
    sim_edge = (sim_scen){ "edge", OUT_OK, 1, 2, { { 0, 8, 0, J_NONE, 0 },
                                                   { 0.30, FIX_R_DEG - edge_px[trial / EDGE_REPS] / PPD, 0, J_ENTER, 0 } } };
    return &sim_edge;
}

static void sim_put(int64_t t, double dx, double dy) {
    float x = (float)(fx + dx * PPD), y = (float)(fy + dy * PPD);
    (void)yeye_mouse_feed(&eye, x, y, t, 0);
    if (n_fed == 64) { memmove(sim_fed, sim_fed + 32, 32 * sizeof sim_fed[0]); n_fed = 32; }
    sim_fed[n_fed].t = t;
    sim_fed[n_fed].x = x;
    sim_fed[n_fed].y = y;
    n_fed++;
}

/* The first sample at or after t, on the tracker's grid */
static int64_t grid_at(int64_t t) {
    int64_t k = t <= grid0 ? 0 : (t - grid0 + sim_period - 1) / sim_period;
    return grid0 + k * sim_period;
}

/* When the filtered gaze passes `level` (inside: under it) after a jump
 * at t from (x0, y0) to (x1, y1), px from the point */
static int64_t cross_at(double x0, double y0, double x1, double y1, double level, int inside, int64_t t) {
    double a = opt.cutoff > 0 ? 1 - exp(-2 * FC_PI * opt.cutoff * (double)sim_period / 1e9) : 1, b = 1 - a;
    int64_t ts = grid_at(t);
    int m;
    for (m = 1; m < 1000000; m++, ts += sim_period) {
        double e = opt.cutoff > 0 ? pow(b, m) * (opt.order == 2 ? 1 + m * a : 1) : 0;
        double d = hypot(x1 + (x0 - x1) * e, y1 + (y0 - y1) * e);
        if (inside ? d <= level : d >= level) return ts;
    }
    return INT64_MAX;
}

/* A jump's position as the feed rounds it, px from the point */
static void jump_px(const sim_jump* j, double* x, double* y) {
    *x = (float)(fx + j->dx * PPD) - fx;
    *y = (float)(fy + j->dy * PPD) - fy;
}

/* The trial's jump times and expected hits. period: the display's, whose
 * onsets are t0 + k period on the simulated display. */
static void sim_trial_start(int trial, int64_t t0, int64_t period) {
    const sim_scen* s;
    int64_t sync_end = 0, lat = sim_pass == 1 ? knob_latency_ns() : 0;
    int k;
    if (!sim_on) return;
    s = scen_of(trial);
    sim_cur = trial;
    sim_jt[0] = t0;
    sim_next_jump = 1;   /* jump 0 was fed at the ITI's start */
    n_exp_held = n_exp_broke = 0;
    for (k = 1; k < s->n; k++) {
        const sim_jump* j = &s->j[k];
        double x0, y0, x1, y1;
        int64_t t = (j->rel ? sim_jt[k - 1] : t0) + YRT_S(j->t_s);
        jump_px(&s->j[k - 1], &x0, &y0);
        jump_px(j, &x1, &y1);
        if (j->what == J_SYNC) {
            /* later by whole samples until the hold ends at most
             * lat - 2 samples before an onset, so that frame comes before
             * the samples that break it (only with a latency to use) */
            int64_t d;
            for (d = 0; d < period + sim_period; d += sim_period) {
                int64_t end = cross_at(x0, y0, x1, y1, r_px, 1, t + d) + YRT_S(HOLD_S);
                int64_t onset = t0 + (end - t0 + period - 1) / period * period;
                if (lat <= 2 * sim_period || onset - end < lat - 2 * sim_period) {
                    t += d;
                    sync_end = end;
                    break;
                }
            }
        } else if (j->what == J_EXIT) {
            /* the latest sample from which the filtered gaze is past the
             * hold's band (the region plus the hysteresis) two samples
             * before the hold's end */
            t = sync_end - 2 * sim_period;
            while (cross_at(x0, y0, x1, y1, r_px + opt.hyst, 0, t) > sync_end - 2 * sim_period) t -= sim_period;
        } else if (j->what == J_AT_HELD && n_exp_held > 0) {
            t = exp_held[n_exp_held - 1];
        }
        sim_jt[k] = t;
        if (j->what == J_ENTER && n_exp_held < MAX_HITS) {
            true_held[n_exp_held] = t + YRT_S(HOLD_S);
            exp_held[n_exp_held++] = cross_at(x0, y0, x1, y1, r_px, 1, t) + YRT_S(HOLD_S);
        } else if ((j->what == J_BREAK || j->what == J_AT_HELD) && n_exp_broke < MAX_HITS) {
            true_broke[n_exp_broke] = t;
            exp_broke[n_exp_broke++] = cross_at(x0, y0, x1, y1, r_break_px, 0, t);
        }
    }
}

static void sim_feed_due(int next_trial, int64_t now) {
    const sim_scen* s;
    if (!sim_on) return;
    if (tr.state == S_ITI) {
        /* the next trial's first gaze, from the ITI's start, so the filter
         * has settled there when the trial resets it */
        if (next_trial < sim_trials() && sim_iti_for != next_trial) {
            s = scen_of(next_trial);
            sim_put(now, s->j[0].dx, s->j[0].dy);
            sim_iti_for = next_trial;
        }
        return;
    }
    s = scen_of(sim_cur);
    while (sim_next_jump > 0 && sim_next_jump < s->n && sim_jt[sim_next_jump] <= now) {
        const sim_jump* j = &s->j[sim_next_jump];
        sim_put(sim_jt[sim_next_jump++], j->dx, j->dy);
    }
}

/* Pass 0: each sample holds the newest feed at or before its time, on the
 * tracker's grid */
static void sim_gaze(const yin_event* e) {
    int k;
    if (!sim_on) return;
    n_gaze++;
    if (!grid0) grid0 = e->t;
    if ((e->t - grid0) % sim_period) grid_bad++;
    if (sim_pass != 0 || opt.edge) return;
    for (k = n_fed - 1; k >= 0 && sim_fed[k].t > e->t; k--) { }
    if (k >= 0 && (e->x != sim_fed[k].x || e->y != sim_fed[k].y)) pos_bad++;
}

static void sim_err(int64_t got, int64_t want, int64_t truth, int held) {
    double err = YRT_TO_S(got - truth), dev = fabs(YRT_TO_S(got - want));
    if (dev > dev_max) dev_max = dev;
    if (held) {
        if (!n_err_held || err < err_held_min) err_held_min = err;
        if (!n_err_held || err > err_held_max) err_held_max = err;
        err_held_sum += err;
        n_err_held++;
    } else {
        if (!n_err_brk || err < err_brk_min) err_brk_min = err;
        if (!n_err_brk || err > err_brk_max) err_brk_max = err;
        err_brk_sum += err;
        n_err_brk++;
    }
}

static void sim_trial_done(int trial, int pass) {
    const sim_scen* s;
    int k, bad, nh, nb;
    double tol = pass == 0 ? 0 : SIM_TOL_S;
    if (!sim_on) return;
    s = scen_of(trial);
    nh = tr.n_held < MAX_HITS ? tr.n_held : MAX_HITS;
    nb = tr.n_broke < MAX_HITS ? tr.n_broke : MAX_HITS;
    write_row(pass, s->name, nh && n_exp_held >= nh ? YRT_TO_S(tr.held[nh - 1] - true_held[nh - 1]) : NAN,
              nb && n_exp_broke ? YRT_TO_S(tr.broke[0] - true_broke[0]) : NAN);
    if (opt.edge) {
        int d = trial / EDGE_REPS;
        if (tr.n_held) {
            double delay = YRT_TO_S(tr.held[0] - true_held[0]);
            edge_done[d]++;
            edge_delay[d] += delay;
            if (delay > edge_delay_max[d]) edge_delay_max[d] = delay;
        }
        edge_breaks[d] += tr.n_broke;
        return;
    }
    bad = tr.outcome != s->outcome || tr.visits != s->visits || tr.n_held != n_exp_held || tr.n_broke != n_exp_broke;
    for (k = 0; !bad && k < nh; k++) {
        sim_err(tr.held[k], exp_held[k], true_held[k], 1);
        if (fabs(YRT_TO_S(tr.held[k] - exp_held[k])) > tol) bad = 1;
    }
    for (k = 0; !bad && k < nb; k++) {
        sim_err(tr.broke[k], exp_broke[k], true_broke[k], 0);
        if (fabs(YRT_TO_S(tr.broke[k] - exp_broke[k])) > tol) bad = 1;
    }
    if (bad) {
        fprintf(stderr, "trial_fixation_check: check: pass %d trial %d (%s): %s, %d visits, %d held, %d breaks; "
                        "expected %s, %d visits, %d held, %d breaks\n",
                pass, trial, s->name, out_name[tr.outcome], tr.visits, tr.n_held, tr.n_broke, out_name[s->outcome],
                s->visits, n_exp_held, n_exp_broke);
        for (k = 0; k < nh && k < n_exp_held; k++)
            fprintf(stderr, "  held %d: %.6f s, expected %.6f s\n", k, YRT_TO_S(tr.held[k] - tr.t0),
                    YRT_TO_S(exp_held[k] - tr.t0));
        for (k = 0; k < nb && k < n_exp_broke; k++)
            fprintf(stderr, "  break %d: %.6f s, expected %.6f s\n", k, YRT_TO_S(tr.broke[k] - tr.t0),
                    YRT_TO_S(exp_broke[k] - tr.t0));
        pass_failed = 1;
    }
}

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

static int sim_pass_done(int pass, const int64_t* cost, int n_frames, double ev_per_frame) {
    static int64_t sorted[MAX_FRAMES];
    int k, failed = pass_failed;
    if (!sim_on) return 0;
    memcpy(sorted, cost, (size_t)n_frames * sizeof sorted[0]);
    qsort(sorted, (size_t)n_frames, sizeof sorted[0], cmp_i64);
    printf("pass %d: %d frames, %.1f events a frame; the signal path a frame (feed, frame, exits): p50 %.2f us, "
           "p99 %.2f us, max %.2f us\n",
           pass, n_frames, ev_per_frame, n_frames ? (double)sorted[n_frames / 2] / 1e3 : 0.0,
           n_frames ? (double)sorted[(int)(n_frames * 0.99)] / 1e3 : 0.0, n_frames ? (double)sorted[n_frames - 1] / 1e3 : 0.0);
    if (opt.edge) {
        printf("edge: noise %.1f px, %d trials per distance; the hold's delay past entry + %.0f ms\n",
               opt.noise >= 0 ? opt.noise : 6.0, EDGE_REPS, HOLD_S * 1e3);
        printf("inside_px  held  mean_delay_ms  max_delay_ms  breaks\n");
        for (k = 0; k < N_EDGE; k++) {
            if (edge_done[k])
                printf("%9.0f  %2d/%d  %13.2f  %12.2f  %6d\n", edge_px[k], edge_done[k], EDGE_REPS,
                       edge_delay[k] / edge_done[k] * 1e3, edge_delay_max[k] * 1e3, edge_breaks[k]);
            else printf("%9.0f  %2d/%d  %13s  %12s  %6d\n", edge_px[k], 0, EDGE_REPS, "-", "-", edge_breaks[k]);
        }
        return 0;
    }
    printf("pass %d: held minus (entry + hold): %.3f to %.3f ms (mean %.3f, %d hits); break minus exit: %.3f to %.3f ms "
           "(mean %.3f, %d hits); off the expected by at most %.3f ms\n",
           pass, err_held_min * 1e3, err_held_max * 1e3, n_err_held ? err_held_sum / n_err_held * 1e3 : 0, n_err_held,
           err_brk_min * 1e3, err_brk_max * 1e3, n_err_brk ? err_brk_sum / n_err_brk * 1e3 : 0, n_err_brk, dev_max * 1e3);
    printf("pass %d: %llu gaze samples, %llu off the %lld ns grid, %llu off the script\n", pass,
           (unsigned long long)n_gaze, (unsigned long long)grid_bad, (long long)sim_period, (unsigned long long)pos_bad);
    if (grid_bad || pos_bad) failed = 1;
    /* the next pass starts its own counts and its own grid */
    n_gaze = grid_bad = pos_bad = 0;
    grid0 = 0;
    n_fed = 0;
    sim_iti_for = -1;
    n_err_held = n_err_brk = 0;
    err_held_sum = err_brk_sum = dev_max = 0;
    pass_failed = 0;
    sim_pass++;
    return failed;
}
