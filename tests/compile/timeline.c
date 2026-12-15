/* Compile check: ysp/timeline.h as a C translation unit with the
 * implementation enabled. CMake and CI build this as C11 with warnings as
 * errors; timeline.cpp builds the same source as C++17. The header has
 * no threads, so there is no YTL_NO_THREADS variant. It runs and returns 0
 * to prove it links, and that a sequence built by calls and one built from
 * an op table both apply. v0.6.0: target tweens on a stimulus's fields,
 * written as a caller writes them, with no cast in C++. v0.7.0: a set's
 * record, a prune and the horizon. v0.8.0: a trigger on a channel, by
 * call and by op, and the parameter tables. v0.8.2: a response's sequence
 * from a frame's onset and its end mark found among the fired events.
 * v0.9.0: a frame-locked tag and its untag, by call and by op, read at
 * four slots of a frame. */
#define YSP_TIMELINE_IMPLEMENTATION
#include "ysp/timeline.h"

#include <string.h>

/* The lifecycle and the calls v0.5.0 changed, one field per entry point, so
 * a changed signature is a compile error here. */
typedef struct tl_api {
    bool (*open)(ytl_timeline*, const ytl_desc*);
    void (*close)(ytl_timeline*);
    const char* (*error)(const ytl_timeline*);
    int (*peek)(ytl_timeline*, int, int64_t, int64_t, ytl_event*, int);
    int (*clamped)(ytl_timeline*, int);
    int (*check_ops)(ytl_timeline*, int, const ytl_op*, int, int*);
    void (*wait)(ytl_seq*, int64_t);
    int64_t (*ns)(double);
    bool (*horizon)(const ytl_timeline*, int, int64_t*);   /* v0.7.0 */
    void (*trigger_ch)(ytl_seq*, int, int32_t);             /* v0.8.0 */
    const ytl_param* (*op_params)(int, int*);
    const ytl_param* (*desc_params)(int*);
    ytl_seq (*seq_at)(ytl_timeline*, int, int64_t);         /* v0.8.2 */
    int (*find_mark)(const ytl_event*, int, int32_t);
    int64_t (*periodic)(ytl_seq*, int, const ytl_periodic_desc*);   /* v0.9.0 */
    bool (*periodic_resolve)(const ytl_periodic_desc*, ytl_periodic_info*);
    bool (*value_at)(const ytl_timeline*, int, const ytl_frame*, float*);
} tl_api;

static const tl_api g_api = {
    ytl_open, ytl_close, ytl_error, ytl_peek, ytl_clamped, ytl_check_ops, ytl_wait, ytl_ns, ytl_horizon,
    ytl_trigger_ch, ytl_op_params, ytl_desc_params, ytl_seq_at, ytl_find_mark, ytl_periodic,
    ytl_periodic_resolve, ytl_value_at
};

/* A 12 Hz square on 144 Hz frames, shown at QUAD4X slots: each slot of
 * frame 6 (a cycle is 12 frames) is at lo, each of frame 0 at hi. */
static int tag(ytl_timeline* tl) {
    const double slot = 6944444.444444444;
    ytl_periodic_desc d;
    ytl_periodic_info inf;
    ytl_tween_desc u;
    ytl_frame f;
    ytl_seq q;
    int i, k;
    memset(&d, 0, sizeof d);
    d.slot_ns = slot;
    d.slots = 12;
    d.wave = YTL_WAVE_SQUARE;
    d.hi = 1.0f;
    if (!g_api.periodic_resolve(&d, &inf) || inf.hz < 11.999 || inf.hz > 12.001) return 1;
    q = ytl_seq_on(tl, 1);
    if (g_api.periodic(&q, 0, &d) != 0) return 1;
    ytl_wait(&q, YRT_S(1));
    memset(&u, 0, sizeof u);
    u.ease = YTL_EASE_STEP;
    ytl_to(&q, 0, &u);
    if (q.err != 0 || ytl_anchor(tl, 1, 0, 0) != 0) return 1;
    for (i = 0; i <= 6; i++) {
        f.onset = (int64_t)(i * slot + 0.5);
        f.period = (int64_t)slot;
        f.index = i;
        if (ytl_evaluate(tl, &f, NULL, 0) < 0) return 1;
        for (k = 0; k < 4; k++) {
            ytl_frame s;
            float v;
            s.onset = f.onset + k * f.period / 4;
            s.period = f.period / 4;
            s.index = 0;
            if (!g_api.value_at(tl, 0, &s, &v)) return 1;
            if ((i == 0 && v != 1.0f) || (i == 6 && v != 0.0f)) return 1;
        }
    }
    return 0;
}

/* A response on frame 3: the stimulus off from that frame's onset, the end
 * mark 0.25 s later, found by the frame loop when it fires. */
static int response(ytl_timeline* tl) {
    ytl_event fired[16];
    ytl_frame f;
    ytl_seq q;
    int i, n, found = -1;
    if (ytl_anchor(tl, 1, 0, 0) != 0) return 1;
    for (i = 0; i < 40 && found < 0; i++) {
        f.onset = i * YRT_US(16667);
        f.period = YRT_US(16667);
        f.index = i;
        if (i == 3) {
            q = g_api.seq_at(tl, 1, f.onset);
            ytl_off(&q, 0);
            ytl_wait(&q, YRT_MS(250));
            ytl_mark(&q, 9, 0);
            if (q.err != 0) return 1;
        }
        n = ytl_evaluate(tl, &f, fired, 16);
        if (n < 0) return 1;
        if (g_api.find_mark(fired, n < 16 ? n : 16, 9) >= 0) found = i;
    }
    return found == 3 + 15 ? 0 : 1;   /* 0.25 s = 15 frames of 16.667 ms */
}

/* A designer's panel from the tables: every kind's rows, by name. */
static int params(void) {
    int k, n, total = 0;
    const ytl_param* p = g_api.op_params(YTL_OP_NONE, &n);
    if (n != 1 || !p[0].values) return 1;
    for (k = YTL_OP_ON; k <= YTL_OP_PERIODIC; k++) {
        p = g_api.op_params(k, &n);
        if (!p || !p[0].name || !p[0].type || !p[0].unit || !p[0].doc) return 1;
        total += n;
    }
    p = g_api.desc_params(&n);
    return total > 0 && n > 0 && p[0].min <= p[0].def && p[0].def <= p[0].max ? 0 : 1;
}

/* The unit macros are constant expressions: a static initializer. */
static const int64_t g_units[4] = { YRT_S(1), YRT_MS(1), YRT_US(1), YRT_NS(1) };

/* Every time field the caller writes, by name. */
static int names(void) {
    ytl_event e;
    ytl_key k;
    ytl_track tr;
    ytl_tween_desc tw;
    ytl_op op;
    memset(&e, 0, sizeof e);
    memset(&k, 0, sizeof k);
    memset(&tr, 0, sizeof tr);
    memset(&tw, 0, sizeof tw);
    memset(&op, 0, sizeof op);
    e.time_ns = YRT_MS(1);
    k.time_ns = YRT_MS(2);
    tr.t0_ns = YRT_MS(3);
    tr.period_ns = YRT_MS(4);
    tw.duration_ns = YRT_MS(5);
    tw.start_ns = YRT_MS(6);
    tw.delay_ns = YRT_MS(7);
    op.t_ns = YRT_MS(8);
    return e.time_ns + k.time_ns + tr.t0_ns + tr.period_ns + tw.duration_ns + tw.start_ns
           + tw.delay_ns + op.t_ns == YRT_MS(36) ? 0 : 1;
}

static ytl_target_slot g_targets[16];
static ytl_tween_slot g_tweens[16];

static int open_tl(ytl_timeline* tl, ytl_event* ev, ytl_key* keys) {
    ytl_desc d;
    memset(&d, 0, sizeof d);
    d.events = ev;
    d.event_capacity = 16;
    d.n_channels = 3;
    d.keys = keys;
    d.key_capacity = 32;
    d.targets = g_targets;
    d.target_capacity = 16;
    d.tweens = g_tweens;
    d.tween_capacity = 16;
    return ytl_open(tl, &d) ? 0 : 1;
}

/* A stimulus as ysp/gfx.h lays one out: plain fields. */
typedef struct stim {
    float   x, y, contrast, visible;
    float   color[3];
    int32_t seed;
} stim;

static int g_done;
static void on_done(ytl_timeline* tl, int id, void* user) {
    (void)tl;
    (void)id;
    *(int*)user += 1;
}

static int targets(ytl_timeline* tl) {
    static stim s, dots[4];
    ytl_seq q = ytl_seq_on(tl, 1);
    ytl_anim a;
    int64_t label;
    ytl_frame f;
    int i;
    ytl_tween_set(&q, &s.visible, 1.0f);
    ytl_tween_to(&q, &s.x, 300.0f, YRT_MS(500), YTL_EASE_CUBIC_OUT);
    ytl_tween_from(&q, &s.contrast, 0.0f, YRT_MS(200), YTL_EASE_QUAD_IN_OUT);
    ytl_at(&q, q.prev_end);                  /* ">" */
    label = q.t;
    ytl_tween_from_to(&q, &s.y, 0.0f, 50.0f, YRT_MS(100), YTL_EASE_CUBIC_IN);
    memset(&a, 0, sizeof a);
    a.target = s.color;
    a.n = 3;
    a.to[0] = 1.0f;
    a.duration_ns = YRT_MS(200);
    a.cycles = 2;
    a.yoyo = true;
    a.on_complete = on_done;
    a.user = &g_done;
    ytl_animate(&q, &a);
    memset(&a, 0, sizeof a);
    a.target = &s.seed;
    a.type = YTL_I32;
    a.to[0] = 9.0f;
    a.duration_ns = YRT_MS(90);
    ytl_animate(&q, &a);
    ytl_at(&q, label + YRT_MS(200));
    memset(&a, 0, sizeof a);
    a.target = &dots[0].y;
    a.to[0] = 40.0f;
    a.duration_ns = YRT_MS(100);
    a.stagger_ns = YRT_MS(50);
    if (ytl_animate_n(&q, &a, sizeof dots[0], 4) < 0 || q.err != 0) return 1;
    if (ytl_anchor(tl, 1, 0, 0) != 0) return 1;
    for (i = 0; i < 120; i++) {
        f.onset = i * YRT_US(16667);
        f.period = YRT_US(16667);
        f.index = i;
        if (ytl_evaluate(tl, &f, NULL, 0) < 0) return 1;
    }
    if (s.x != 300.0f || s.visible != 1.0f || s.y != 50.0f || s.seed != 9 || dots[3].y != 40.0f
        || g_done != 1)
        return 1;
    if (ytl_kill(tl, &s.x) != 1 || ytl_tween_count(tl, NULL) != 9) return 1;
    {
        /* The set left a record of the frame that showed it. */
        int n = 0, k, rec = 0;
        int64_t h = 0;
        const ytl_event* e = ytl_events(tl, 1, &n);
        for (k = 0; k < n; k++)
            if (e[k].kind == YTL_TARGET_SET && e[k].user == (uint64_t)(uintptr_t)&s.visible && e[k].frame == 0) rec++;
        if (rec != 1 || g_api.horizon(tl, 1, &h)) return 1;
        if (ytl_prune(tl, 1) < 1 || !g_api.horizon(tl, 1, &h) || h <= 0 || ytl_tween_count(tl, NULL) != 9) return 1;
    }
    return 0;
}

int main(void) {
    static ytl_event ev[16];
    static ytl_key keys[32];
    static ytl_timeline tl;
    ytl_tween_desc up;
    ytl_seq q;
    if (g_units[0] != INT64_C(1000000000) || g_units[1] != INT64_C(1000000)
        || g_units[2] != 1000 || g_units[3] != 1 || g_api.ns(0.5) != YRT_MS(500) || names() || params())
        return 1;
    g_api.close(&tl);
    g_api.close(&tl);
    if (g_api.open(&tl, NULL) || g_api.error(&tl)[0] == '\0') return 1;
    if (open_tl(&tl, ev, keys)) return 1;
    if (g_api.clamped(&tl, 1) != 0 || g_api.peek(&tl, 1, 0, 1, NULL, 0) != 0) return 1;
    /* The builder: C99 and C++17 alike. */
    memset(&up, 0, sizeof up);
    up.to = 0.5f;
    up.duration_ns = YRT_MS(100);
    up.ease = YTL_EASE_COSINE;
    q = ytl_seq_on(&tl, 1);
    ytl_on(&q, 0);
    ytl_wait(&q, YRT_MS(500));
    ytl_off(&q, 0);
    ytl_trigger(&q, 12);
    g_api.trigger_ch(&q, 1, 13);
    ytl_to(&q, 2, &up);
    ytl_wait(&q, YRT_MS(600));
    up.to = 0.0f;
    ytl_then(&q, 2, &up);
    if (q.err != 0) return 1;
    if (open_tl(&tl, ev, keys) || targets(&tl)) return 1;
    if (open_tl(&tl, ev, keys) || response(&tl)) return 1;
    if (open_tl(&tl, ev, keys) || tag(&tl)) return 1;
#ifndef __cplusplus
    /* The op table: designated initializers, C99 (C++20 in
     * timeline_ops.cpp). */
    {
        static const ytl_op trial[] = {
            YTL_ON(0),
            YTL_WAIT(YRT_MS(500)),
            YTL_OFF(0), YTL_SET_VALUE(1, 2.0f), YTL_TRIGGER(12), YTL_TRIGGER_CH(1, 13), YTL_MARK(3, 7),
            YTL_TO(2, .to = 0.5f, .duration_ns = YRT_MS(100), .ease = YTL_EASE_COSINE),
            YTL_WAIT(YRT_MS(600)),
            YTL_THEN(2, .to = 0.0f, .duration_ns = YRT_MS(100), .ease = YTL_EASE_COSINE),
            YTL_AT(0),
            YTL_AT(YRT_MS(1200)),
            YTL_PERIODIC(2, .slot_ns = 6944444.444444444, .slots = 12, .wave = YTL_WAVE_SQUARE, .hi = 1.0f),
            YTL_WAIT(YRT_S(1)),
            YTL_TO(2, .to = 0.0f, .ease = YTL_EASE_STEP),
        };
        int bad = 0;
        if (open_tl(&tl, ev, keys)) return 1;
        if (ytl_check_ops(&tl, 1, trial, YTL_COUNT(trial), &bad) != 0) return 1;
        q = ytl_seq_on(&tl, 1);
        if (ytl_run(&q, trial, YTL_COUNT(trial)) != 0) return 1;
    }
#endif
    g_api.close(&tl);
    return 0;
}
