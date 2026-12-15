/* timeline_fuzz.c - fuzz target for ysp/timeline.h's op tables (v0.9.0).
 * A pack's or a definition's op table is untrusted input: ytl_check_ops()
 * and ytl_run() take it as fields, PERIODIC's doubles and enums included.
 * The input bytes are:
 *   bytes 0-2  channels (1..8), the key arena (0 to 512 slots), the event
 *              storage (0 to 64) and the lead
 *   bytes 3-   up to 2 drivers set before the table (a keyed track, a
 *              channel tween), so a block takes over from them
 *   then       the op count (0..24) and per op a kind (11 and up are
 *              invalid), a channel (-1 to channels) and its fields, each a
 *              byte that picks a value from a table (0, small, huge, past
 *              2^62, negative, NaN, infinity)
 *   the rest   frames: onset steps, periods, and slots read with
 *              ytl_value_at()
 * Every input must return without a sanitizer report, and:
 *   - ytl_run() returns what ytl_check_ops() returns, at the same op, and
 *     a refused table leaves the handle as it was;
 *   - a table that runs gives the same arena, storage and values as the
 *     same calls made one by one;
 *   - ytl_value_at() before an evaluate gives each track channel the value
 *     the evaluate writes (one period for all frames: SLOTS's limit needs
 *     a frame whose window reaches less far than an earlier one), and after
 *     it every channel's value;
 *   - ytl_periodic_resolve() on a desc that passes gives a period of 2 to
 *     2^62, a phase in the period and a square's hi time inside it.
 * A refusal is a correct answer to a bad table.
 *
 * libFuzzer, clang:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/timeline_fuzz.c -o timeline_fuzz -lm
 * Self-driven (no libFuzzer: gcc; random inputs and mutations of the
 * seeds, N iterations, seed S; 0 runs the seeds alone; on the Linux
 * desktop ASan needs setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/timeline_fuzz.c -o timeline_self -lm && setarch -R ./timeline_self 200000
 * Replay of files: -DYSP_FUZZ_REPLAY in place of -DYSP_FUZZ_SELF, the files
 * as arguments.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_TIMELINE_IMPLEMENTATION
#include "ysp/timeline.h"

#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct rd { const uint8_t* p; size_t n, at; } rd;
static unsigned rb(rd* r) { return r->at < r->n ? r->p[r->at++] : 0u; }

#define L62 INT64_C(4611686018427387904)
static const int64_t g_i64[24] = { 0, 1, 2, 3, -1, 1000, 1000000, 694444, 6944444, 16666667, 100000000, 133333333,
                                   1000000000, 10000000000, L62 - 1, L62, -L62, -L62 + 1, INT64_MAX, INT64_MIN,
                                   500000000, 41666667, 2000000, -5000000 };
static volatile double g_zero;
static double d_at(unsigned b) {
    static const double t[20] = { 0, 1, 0.5, 694444.444444, 6944444.444444, 16666666.67, 1e9, 1e9 + 1, -1,
                                  DBL_MAX, 1e-300, 3.14159265358979, -100, 1e300, 2.5, 6.283185307179586,
                                  2000000, 4166666.6666667, 0.25, 1e-9 };
    b %= 23u;
    if (b == 20) return 0.0 / g_zero;   /* NaN */
    if (b == 21) return 1.0 / g_zero;
    if (b == 22) return -1.0 / g_zero;
    return t[b];
}
static float f_at(unsigned b) {
    static const float t[16] = { 0.0f, 1.0f, -1.0f, 0.5f, 0.25f, 0.999f, 1.0000001f, FLT_MAX, -FLT_MAX, 1e-30f,
                                 2.0f, 0.1f, 0.9f, 0.99999994f, 0.75f, -0.5f };
    b %= 18u;
    if (b == 16) return (float)(0.0 / g_zero);
    if (b == 17) return (float)(1.0 / g_zero);
    return t[b];
}
static int32_t i32_at(unsigned b) {
    static const int32_t t[16] = { 0, 1, 2, 3, 4, 5, 9, 12, 40, 96, -1, -2, INT32_MAX, INT32_MIN, 100, 7 };
    return t[b % 16u];
}

#define NCH_MAX 8
#define KCAP 512
#define ECAP 64
#define OPS_MAX 24
static ytl_timeline g_tl, g_tl2, g_snap;
static ytl_key g_k[KCAP], g_k2[KCAP], g_ksnap[KCAP];
static ytl_event g_e[ECAP], g_e2[ECAP], g_esnap[ECAP];
static ytl_op g_ops[OPS_MAX];
static ytl_key g_track[3];
static volatile float g_sink;
static long long g_tables, g_ran, g_refused, g_frames, g_slots, g_pd_ran;

static void die(const char* why) {
    fprintf(stderr, "timeline_fuzz: %s\n", why);
    abort();
}

static bool open2(ytl_timeline* tl, ytl_event* e, ytl_key* k, int nch, int kcap, int ecap, double lead) {
    ytl_desc d;
    memset(&d, 0, sizeof d);
    memset(e, 0, ECAP * sizeof *e);
    memset(k, 0, KCAP * sizeof *k);
    d.events = e;
    d.event_capacity = ecap;
    d.keys = k;
    d.key_capacity = kcap;
    d.n_channels = nch;
    d.lead = lead;
    return ytl_open(tl, &d);
}

/* The drivers before the table, the same on both timelines. */
static void pre(ytl_timeline* tl, int kind, int ch, int64_t start) {
    if (kind == 1) {
        g_track[0].time_ns = 0;
        g_track[0].value = 0.0f;
        g_track[0].ease = YTL_EASE_LINEAR;
        g_track[1].time_ns = 300000000;
        g_track[1].value = 1.0f;
        g_track[1].ease = YTL_EASE_STEP;
        g_track[2].time_ns = 600000000;
        g_track[2].value = -1.0f;
        (void)ytl_set_keys(tl, ch, 1, g_track, 3);
    } else if (kind == 2) {
        ytl_tween_desc t;
        memset(&t, 0, sizeof t);
        t.to = 0.5f;
        t.duration_ns = 200000000;
        t.start_ns = start;
        t.start_set = true;
        (void)ytl_tween(tl, ch, 1, &t);
    } else if (kind == 3) {
        ytl_event ev;
        memset(&ev, 0, sizeof ev);
        ev.time_ns = start;
        ev.base = 1;
        ev.kind = YTL_SET;
        ev.target = ch;
        ev.value = 0.25f;
        (void)ytl_add(tl, &ev);
    }
}

static void read_op(rd* r, ytl_op* o, int nch) {
    unsigned k = rb(r);
    memset(o, 0, sizeof *o);
    o->op = (int)(k % 13u);
    o->ch = (int)(rb(r) % (unsigned)(nch + 2)) - 1;
    switch (o->op) {
    case YTL_OP_SET_VALUE: o->value = f_at(rb(r)); break;
    case YTL_OP_TRIGGER: o->code = i32_at(rb(r)); break;
    case YTL_OP_MARK: o->code = i32_at(rb(r)); o->user = rb(r); break;
    case YTL_OP_WAIT: case YTL_OP_AT: o->t_ns = g_i64[rb(r) % 24u]; break;
    case YTL_OP_TO: case YTL_OP_THEN: {
        unsigned fl = rb(r);
        o->tween.to = f_at(rb(r));
        o->tween.from = f_at(rb(r));
        o->tween.duration_ns = g_i64[rb(r) % 24u];
        o->tween.delay_ns = fl & 1u ? g_i64[rb(r) % 24u] : 0;
        o->tween.ease = (int)(rb(r) % 13u);
        o->tween.cycles = fl & 2u ? (int)(rb(r) % 8u) - 2 : 0;
        o->tween.from_set = (fl & 4u) != 0;
        o->tween.yoyo = (fl & 8u) != 0;
        o->tween.keep_velocity = (fl & 16u) != 0;
        o->tween.start_set = (fl & 32u) != 0;
        if (o->tween.ease == YTL_EASE_BEZIER) {
            o->tween.curve.x1 = f_at(rb(r));
            o->tween.curve.y1 = f_at(rb(r));
            o->tween.curve.x2 = f_at(rb(r));
            o->tween.curve.y2 = f_at(rb(r));
        }
        break;
    }
    case YTL_OP_PERIODIC: {
        unsigned fl = rb(r);
        if (fl & 1u) {
            o->periodic.slots = i32_at(rb(r));
            o->periodic.slot_ns = d_at(rb(r));
        } else {
            o->periodic.period_ns = g_i64[rb(r) % 24u];
        }
        if (fl & 2u) o->periodic.phase = d_at(rb(r));
        if (fl & 4u) o->periodic.cycles = i32_at(rb(r));
        if (fl & 8u) o->periodic.duty = f_at(rb(r));
        if (fl & 16u) {   /* both sources, or a stray field */
            o->periodic.period_ns = g_i64[rb(r) % 24u];
            o->periodic.slot_ns = d_at(rb(r));
        }
        o->periodic.wave = (int)(rb(r) % 3u);
        o->periodic.lo = f_at(rb(r));
        o->periodic.hi = f_at(rb(r));
        break;
    }
    default: break;
    }
}

/* The same table as calls, one by one. */
static void calls(ytl_seq* q, int n) {
    int i;
    for (i = 0; i < n; i++) {
        const ytl_op* o = &g_ops[i];
        switch (o->op) {
        case YTL_OP_ON: ytl_on(q, o->ch); break;
        case YTL_OP_OFF: ytl_off(q, o->ch); break;
        case YTL_OP_SET_VALUE: ytl_set_value(q, o->ch, o->value); break;
        case YTL_OP_TRIGGER: ytl_trigger_ch(q, o->ch, o->code); break;
        case YTL_OP_MARK: ytl_mark(q, o->code, o->user); break;
        case YTL_OP_WAIT: ytl_wait(q, o->t_ns); break;
        case YTL_OP_AT: ytl_at(q, o->t_ns); break;
        case YTL_OP_TO: (void)ytl_to(q, o->ch, &o->tween); break;
        case YTL_OP_THEN: ytl_then(q, o->ch, &o->tween); break;
        case YTL_OP_PERIODIC: (void)ytl_periodic(q, o->ch, &o->periodic); break;
        default: break;
        }
    }
}

static void check_resolve(const ytl_periodic_desc* d) {
    ytl_periodic_info inf;
    if (!ytl_periodic_resolve(d, &inf)) return;
    if (inf.period_ns < 2 || inf.period_ns >= L62) die("resolve: period out of range");
    if (inf.phase_ns < 0 || inf.phase_ns >= inf.period_ns) die("resolve: phase outside the period");
    if (d->wave == YTL_WAVE_SQUARE && (inf.high_ns < 1 || inf.high_ns >= inf.period_ns)) die("resolve: hi time");
    if (!(inf.hz > 0.0) || inf.hz != inf.hz) die("resolve: frequency");
}

static void run_one(const uint8_t* data, size_t size) {
    static const int kcaps[6] = { 0, 8, 16, 40, 128, KCAP };
    static const int ecaps[4] = { 0, 4, 16, ECAP };
    static const double leads[4] = { 0.0, 0.25, 0.9, YTL_LEAD_NONE };
    static const int64_t periods[6] = { 16666667, 6944444, 2000000, 8333333, 694444, 0 };
    rd r = { data, size, 0 };
    int nch = 1 + (int)(rb(&r) % NCH_MAX), kcap = kcaps[rb(&r) % 6u];
    unsigned b2 = rb(&r);
    int ecap = ecaps[b2 % 4u], n, i, rc, rc2, bad = -1, f, ch;
    double lead = leads[(b2 >> 2) % 4u];
    int64_t onset, period;
    ytl_seq q, q2;
    if (!open2(&g_tl, g_e, g_k, nch, kcap, ecap, lead) || !open2(&g_tl2, g_e2, g_k2, nch, kcap, ecap, lead))
        die("open");
    for (i = 0; i < 2; i++) {
        unsigned a = rb(&r);
        int c = (int)(rb(&r) % (unsigned)nch);
        int64_t st = g_i64[rb(&r) % 24u];
        pre(&g_tl, (int)(a % 4u), c, st);
        pre(&g_tl2, (int)(a % 4u), c, st);
    }
    n = (int)(rb(&r) % (OPS_MAX + 1));
    for (i = 0; i < n; i++) {
        read_op(&r, &g_ops[i], nch);
        if (g_ops[i].op == YTL_OP_PERIODIC) check_resolve(&g_ops[i].periodic);
    }
    g_tables++;
    rc = ytl_check_ops(&g_tl, 1, g_ops, n, &bad);
    q = ytl_seq_on(&g_tl, 1);   /* a sequence id is handle state: before the snapshot */
    memcpy(&g_snap, &g_tl, sizeof g_snap);
    memcpy(g_ksnap, g_k, sizeof g_k);
    memcpy(g_esnap, g_e, sizeof g_e);
    rc2 = ytl_run(&q, g_ops, n);
    if (rc2 != rc) die("run and check_ops disagree");
    if (rc != 0) {
        g_refused++;
        if (q.err_call != bad) die("run and check_ops name different ops");
        if (memcmp(&g_snap, &g_tl, offsetof(ytl_timeline, error)) != 0 || memcmp(g_ksnap, g_k, sizeof g_k) != 0
            || memcmp(g_esnap, g_e, sizeof g_e) != 0)
            die("a refused table changed the handle");
    } else {
        g_ran++;
        for (i = 0; i < n; i++) g_pd_ran += g_ops[i].op == YTL_OP_PERIODIC;
        q2 = ytl_seq_on(&g_tl2, 1);
        calls(&q2, n);
        if (q2.err != 0) die("the calls refused a table that ran");
        if (memcmp(g_k, g_k2, sizeof g_k) != 0 || memcmp(g_e, g_e2, sizeof g_e) != 0)
            die("the table and the calls built different arenas or storage");
    }
    /* frames: one period for the whole run, onsets that do not go back */
    onset = g_i64[rb(&r) % 24u] % 1000000000;
    if (onset < 0) onset = -onset;
    period = periods[rb(&r) % 6u];
    (void)ytl_anchor(&g_tl, 1, onset, 0);
    (void)ytl_anchor(&g_tl2, 1, onset, 0);
    for (f = 0; f < 64 && r.at < r.n; f++) {
        ytl_frame fr;
        float pre_v[NCH_MAX];
        unsigned s = rb(&r), nsl;
        onset += (int64_t)(s % 64u) * 3000000 + (s >= 250 ? 1000000000 : 0);
        fr.onset = onset;
        fr.period = period;
        fr.index = f;
        for (ch = 0; ch < nch; ch++)
            if (!ytl_value_at(&g_tl, ch, &fr, &pre_v[ch])) die("value_at refused a valid frame");
        if (ytl_evaluate(&g_tl, &fr, NULL, 0) < 0) die("evaluate");
        if (rc == 0 && ytl_evaluate(&g_tl2, &fr, NULL, 0) < 0) die("evaluate (calls)");
        g_frames++;
        for (ch = 0; ch < nch; ch++) {
            float post;
            const float v = ytl_value(&g_tl, ch);
            (void)ytl_value_at(&g_tl, ch, &fr, &post);
            if (memcmp(&post, &v, sizeof v) != 0) die("value_at after the evaluate differs from the value");
            if (g_tl.chans[ch].n_events == 0 && memcmp(&pre_v[ch], &v, sizeof v) != 0)
                die("value_at before the evaluate differs from what it writes");
            if (rc == 0 && memcmp(&v, &ytl_values(&g_tl2)[ch], sizeof v) != 0) die("the table and the calls show different values");
            g_sink += v;
        }
        nsl = 1 + s % 12u;
        for (i = 0; i < (int)nsl && period > 0; i++) {
            ytl_frame sl;
            float v;
            sl.onset = onset + i * period / (int64_t)nsl;
            sl.period = period / (int64_t)nsl;
            sl.index = 0;
            for (ch = 0; ch < nch; ch++) {
                if (!ytl_value_at(&g_tl, ch, &sl, &v)) die("value_at refused a slot");
                g_sink += v;
                g_slots++;
            }
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    run_one(data, size);
    return 0;
}

#if defined(YSP_FUZZ_SELF) || defined(YSP_FUZZ_SEEDS)
/* Seeds in the decoder's form: the header, no drivers or one, then ops. */
static size_t seed(int which, uint8_t* o) {
    size_t n = 0;
    int i;
    o[n++] = 3;       /* 4 channels */
    o[n++] = 5;       /* 512 arena slots */
    o[n++] = 3;       /* 64 events, lead 0 */
    if (which % 2) { o[n++] = 1; o[n++] = 0; o[n++] = 0; }   /* a keyed track on channel 0 */
    else { o[n++] = 0; o[n++] = 0; o[n++] = 0; }
    o[n++] = 0; o[n++] = 0; o[n++] = 0;
    switch (which % 6) {
    case 0:   /* a frame-locked square tag, a wait, a STEP untag */
        o[n++] = 4;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 1; o[n++] = 1; o[n++] = 7; o[n++] = 4; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        o[n++] = YTL_OP_TRIGGER; o[n++] = 1; o[n++] = 7;
        o[n++] = YTL_OP_WAIT; o[n++] = 0; o[n++] = 12;
        o[n++] = YTL_OP_TO; o[n++] = 1; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        break;
    case 1:   /* a time-locked sine with a phase, finite, then a tween */
        o[n++] = 3;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 1; o[n++] = 6; o[n++] = 11; o[n++] = 11; o[n++] = 3; o[n++] = 1; o[n++] = 2; o[n++] = 1;
        o[n++] = YTL_OP_WAIT; o[n++] = 0; o[n++] = 12;
        o[n++] = YTL_OP_THEN; o[n++] = 1; o[n++] = 0; o[n++] = 3; o[n++] = 0; o[n++] = 10; o[n++] = 2;
        break;
    case 2:   /* two channels, a square with a duty, a sine; both untagged */
        o[n++] = 5;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 2; o[n++] = 9; o[n++] = 7; o[n++] = 16; o[n++] = 12; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 3; o[n++] = 0; o[n++] = 11; o[n++] = 1; o[n++] = 2; o[n++] = 1;
        o[n++] = YTL_OP_WAIT; o[n++] = 0; o[n++] = 20;
        o[n++] = YTL_OP_TO; o[n++] = 2; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        o[n++] = YTL_OP_TO; o[n++] = 3; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 10; o[n++] = 0;
        break;
    case 3:   /* one segment closes another */
        o[n++] = 3;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 1; o[n++] = 0; o[n++] = 10; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        o[n++] = YTL_OP_WAIT; o[n++] = 0; o[n++] = 12;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 1; o[n++] = 0; o[n++] = 22; o[n++] = 1; o[n++] = 3; o[n++] = 14;
        break;
    case 4:   /* refused: both sources */
        o[n++] = 1;
        o[n++] = YTL_OP_PERIODIC; o[n++] = 1; o[n++] = 17; o[n++] = 7; o[n++] = 4; o[n++] = 9; o[n++] = 4; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        break;
    default:  /* tweens alone, a Bezier among them */
        o[n++] = 3;
        o[n++] = YTL_OP_TO; o[n++] = 1; o[n++] = 0; o[n++] = 1; o[n++] = 0; o[n++] = 10; o[n++] = YTL_EASE_BEZIER;
        o[n++] = 3; o[n++] = 0; o[n++] = 12; o[n++] = 1;
        o[n++] = YTL_OP_WAIT; o[n++] = 0; o[n++] = 12;
        o[n++] = YTL_OP_TO; o[n++] = 1; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 0; o[n++] = 1;
        break;
    }
    o[n++] = 9;                      /* the first onset */
    o[n++] = (uint8_t)(which % 6);   /* the period */
    for (i = 0; i < 64; i++) o[n++] = (uint8_t)(i * 37 % 64 + (i == 40 ? 250 : 0));
    return n;
}

static uint64_t g_rng = 0x7417u;
static uint64_t mix(void) {
    uint64_t z = (g_rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
#endif

#if defined(YSP_FUZZ_SELF)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 12];
    long iters = argc > 1 ? atol(argv[1]) : 100000, it;
    int i;
    if (argc > 2) g_rng = (uint64_t)strtoull(argv[2], NULL, 10);
    for (i = 0; i < 12; i++) run_one(buf, seed(i, buf));
    if (g_ran < 8 || g_pd_ran < 8) die("the seeds do not run");
    for (it = 0; it < iters; it++) {
        size_t n, k;
        uint64_t m = mix();
        if (m % 4 == 0) {
            n = (size_t)(mix() % 1024);
            for (k = 0; k < n; k++) buf[k] = (uint8_t)mix();
        } else {
            int edits = 1 + (int)(mix() % 8), e;
            n = seed((int)(m % 12), buf);
            for (e = 0; e < edits; e++) {
                size_t at = (size_t)(mix() % n);
                switch (mix() % 4) {
                case 0: case 1: buf[at] = (uint8_t)mix(); break;
                case 2: if (n + 1 < sizeof buf) { memmove(buf + at + 1, buf + at, n - at); buf[at] = (uint8_t)mix(); n++; } break;
                default: if (n > 2) { memmove(buf + at, buf + at + 1, n - at - 1); n--; } break;
                }
            }
        }
        run_one(buf, n);
    }
    printf("timeline_fuzz: %lld tables, %lld ran (%lld periodic ops), %lld refused; %lld frames, %lld slot reads\n",
           g_tables, g_ran, g_pd_ran, g_refused, g_frames, g_slots);
    return 0;
}
#elif defined(YSP_FUZZ_SEEDS)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 12];
    int i;
    if (argc < 2) { fprintf(stderr, "usage: seeds DIR\n"); return 1; }
    for (i = 0; i < 12; i++) {
        char path[1024];
        FILE* fh;
        size_t n = seed(i, buf);
        snprintf(path, sizeof path, "%s/seed%d", argv[1], i);
        fh = fopen(path, "wb");
        if (!fh) return 1;
        fwrite(buf, 1, n, fh);
        fclose(fh);
    }
    return 0;
}
#elif defined(YSP_FUZZ_REPLAY)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 20];
    int i, done = 0;
    for (i = 1; i < argc; i++) {
        FILE* fh = fopen(argv[i], "rb");
        size_t n;
        if (!fh) continue;
        n = fread(buf, 1, sizeof buf, fh);
        fclose(fh);
        run_one(buf, n);
        done++;
    }
    printf("timeline_fuzz: replayed %d inputs\n", done);
    return 0;
}
#endif
