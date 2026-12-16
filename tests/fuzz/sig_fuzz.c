/* sig_fuzz.c - fuzz target for ysp/sig.h: ysig_check() and ysig_open() over
 * arbitrary node arrays (a definition's graph is untrusted input), then
 * every call on a graph that opened. The input bytes are the graph:
 *   byte 0     the node count (1..40) and whether a role and two adapters
 *              (a mouse and a pen, chosen by later bytes) come with it
 *   per node   op, four inputs (-1..n, so forward edges and cycles occur),
 *              lanes, history, then 16 parameters, each a byte that picks a
 *              value from a table (zeros, small integers, fractions, huge,
 *              negative, NaN, infinity), and for sines a data length
 *   the rest   a stream of events (kind, control, device, time steps that
 *              go back too), frames, resets, resets of a trial, recenters,
 *              sets, arms, value reads; v0.7.0: late events (1 to 20 ms
 *              before the newest call), ysig_feed_n() batches with late
 *              events in them, ysig_disarm_at() before and after the
 *              newest call, ysig_detected_to() and ysig_derived_to() with
 *              limits; resets, flushes, frames and settles as barriers
 * Every input must return without a sanitizer report, and a graph that
 * opened must replay its own journal to the same digest. A refusal is a
 * correct answer to a bad graph.
 *
 * libFuzzer, clang:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/sig_fuzz.c -o sig_fuzz -lm
 * Self-driven (no libFuzzer: gcc; random inputs and mutations of the
 * seeds, N iterations; on this kernel ASan needs setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/sig_fuzz.c -o sig_self -lm && setarch -R ./sig_self 1000000
 * Replay of files: -DYSP_FUZZ_REPLAY in place of -DYSP_FUZZ_SELF, the files
 * as arguments.
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
/* ysig_feed_n()'s bound on one feed's log use, checked on every quiet
 * feed of a batch (aborts if a feed asks a log for more) */
#define YSIG_DEBUG_FEED_BOUND
/* v0.8.1: each scan that starts at the late hint is checked against the
 * whole scan (aborts if they differ) */
#define YSIG_DEBUG_LATE_HINT
#define YSP_SIG_IMPLEMENTATION
#include "ysp/sig.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct rd { const uint8_t* p; size_t n, at; } rd;
static unsigned rb(rd* r) { return r->at < r->n ? r->p[r->at++] : 0u; }

static const double g_vals[32] = { 0, 1, -1, 2, 3, 0.5, 0.25, 4, 7, 10, 100, 1000, -5, 0.01, 1e-6, 30,
                                   300, 1e9, -1e9, 1e12, 1e300, -1e300, 65535, 4294967295.0, 0.001, 8000, 90,
                                   -90, 1e-300, 0, 0, 0 };

static uint64_t g_arena[(4u << 20) / 8];
static uint64_t g_arena2[(4u << 20) / 8];
static float g_ch[16];
static volatile double g_sink;
static long long g_taken, g_rows_all, g_hits_all, g_refused, g_caught, g_back;
static long long g_late, g_batches, g_dis_at, g_late_count;

#define J_CAP 2048
static ysig_entry g_j[J_CAP];
static float g_jv[J_CAP][4];
static int g_nj;
static void on_journal(void* user, const ysig_entry* e) {
    (void)user;
    if (g_nj >= J_CAP) { g_nj = J_CAP + 1; return; }
    g_j[g_nj] = *e;
    if (e->kind == YSIG_J_FRAME) {
        int k;
        for (k = 0; k < e->frame.n_values && k < 4; k++) g_jv[g_nj][k] = e->frame.values[k];
        g_j[g_nj].frame.values = e->frame.n_values ? g_jv[g_nj] : NULL;
    }
    g_nj++;
}
static void on_row(void* user, const ysig_row* r) { (void)user; g_sink += r->value.v[0]; }

/* a custom op, so the vtable path is fuzzed too */
static void cu_sample(void* st, const double* p, const ysig_value* in, int n_in, ysig_value* out) {
    double* s = (double*)st;
    (void)n_in;
    *s += in[0].v[0] * p[0];
    out->v[0] = *s;
}
static const ysig_param cu_params[] = { { "k", "f64", -10, 10, 0, "", "gain", NULL } };
static const ysig_op_vtable cu_vt = { YSIG_OP_ABI, "acc", { 0, 0, 0, 0 }, 1, sizeof(double), cu_params, 1, NULL,
                                      cu_sample, NULL };

static void build_node(rd* r, ysig_node* nd, int i, int n, double* data) {
    int k, op = (int)(rb(r) % 32);   /* 31: the custom op */
    *nd = ysig_node_of(op == 31 ? YSIG_OP_CUSTOM : op, -1, -1);
    for (k = 0; k < 4; k++) {
        int v = (int)(rb(r) % (unsigned)(n + 2)) - 1;
        nd->in[k] = (int16_t)(k < 2 || v < i ? v : -1);
    }
    nd->lanes = (uint8_t)(rb(r) % 6);
    k = (int)rb(r);
    nd->history = k < 200 ? 0 : k - 199;
    for (k = 0; k < YSIG_NP; k++) {
        unsigned b = rb(r);
        nd->p[k] = b < 224 ? g_vals[b % 29] : b < 240 ? (double)(b - 224) : b == 254 ? NAN : b == 255 ? INFINITY : -(double)(b - 240);
    }
    if (op == YSIG_OP_SINES || (rb(r) & 31) == 0) {
        int m = (int)(rb(r) % 48);
        for (k = 0; k < m; k++) data[k] = g_vals[rb(r) % 29];
        nd->data = data;
        nd->n_data = m;
    }
    nd->name = (i & 1) ? "node" : NULL;
}

/* One event from the bytes. The step byte's high nibble (unused by the
 * step) makes some late: 12 to 14 put it 1, 5 or 20 ms before the newest
 * call's time, which stays; 15 asks the caller for a batch (batch set) */
static void read_event(rd* r, yin_event* e, int64_t* t, int64_t* tfed, int* batch) {
    static const int64_t late_ms[3] = { 1, 5, 20 };
    unsigned k = rb(r), sb = rb(r);
    memset(e, 0, sizeof *e);
    *t += (int64_t)(sb % 16) * 100000 - ((k & 0x80) ? 300000 : 0);
    e->t = *t;
    if ((sb >> 4) >= 12 && (sb >> 4) <= 14) {
        e->t = *t - late_ms[(sb >> 4) - 12] * 1000000;
        g_late++;
    }
    if (batch) *batch = (sb >> 4) == 15;
    /* the ends of int64: the time arithmetic must saturate */
    if ((k & 0x60) == 0x60) e->t = (k & 0x10) ? INT64_MAX - (int64_t)(k & 7) : INT64_MIN + (int64_t)(k & 7);
    e->kind = (uint8_t)(k % 9);
    e->type = (uint8_t)(1 + rb(r) % 4);
    e->control = rb(r) % 4;
    e->device = rb(r) % 12;   /* more than a source's 8 device slots */
    e->x = (float)g_vals[rb(r) % 29];
    e->y = (float)((int)rb(r) - 128);
    e->value = (float)g_vals[rb(r) % 29];
    e->stamp = (uint8_t)(rb(r) % 6);
    if (e->t > *tfed) *tfed = e->t;
}

/* A detect of the graph, picked by a byte (node when there is none) */
static int pick_detect(const ysig_graph* g, unsigned pick, int node) {
    int i2, nd2 = 0, seen = 0;
    for (i2 = 0; i2 < g->n; i2++) nd2 += g->nd[i2].op == YSIG_OP_DETECT;
    for (i2 = 0; nd2 && i2 < g->n; i2++)
        if (g->nd[i2].op == YSIG_OP_DETECT && seen++ == (int)(pick % (unsigned)nd2)) node = i2;
    return node;
}

static void run_one(const uint8_t* data, size_t size) {
    static ysig_node nodes[48], mouse[3], pen[2];
    static double ndata[48][48], adata[5][48];
    const ysig_op_vtable* vts[1];
    ysig_role role;
    ysig_adapter ad;
    ysig_desc d;
    ysig_graph g, g2;
    rd r;
    char err[256];
    int n, i, ops = 0;
    unsigned b0;
    int64_t t = 1000, tfed = 1000;   /* tfed: the newest event time fed, the least valid poll */
    r.p = data;
    r.n = size;
    r.at = 0;
    b0 = rb(&r);
    n = 1 + (int)(b0 % 40);
    for (i = 0; i < n; i++) build_node(&r, &nodes[i], i, n, ndata[i]);
    memset(&d, 0, sizeof d);
    d.nodes = nodes;
    d.n_nodes = n;
    d.channels = g_ch;
    d.n_channels = (int)(rb(&r) % 17);
    vts[0] = &cu_vt;
    d.custom = vts;
    d.n_custom = 1;
    d.on_row = on_row;
    d.journal = on_journal;
    {
        /* v0.6.0: a window of 0 to 4 frames; logs from small (they run
         * full) to large */
        unsigned w = rb(&r);
        /* the first byte varies most in the inputs: off for one in five */
        d.catchup_frames = b0 % 5 == 0 ? 0 : 1 + (int)((b0 + w) % 4);
        d.catchup_calls = 16 + (int)(rb(&r) % 64) * 16;
        d.catchup_writes = 64 + (int)(rb(&r) % 64) * 256;
        /* v0.6.0: final-only rows and derived events, a small buffer too */
        w = rb(&r);
        d.rows_final = (w & 1) != 0;
        d.derived_final = (w & 2) != 0;
        d.catchup_rows = (w & 4) ? 2 + (int)(w >> 3) % 16 : 0;
    }
    if (b0 & 0x80) {
        /* a role and its adapter: a mouse, or a pen, from the bytes */
        memset(&role, 0, sizeof role);
        role.name = "hand";
        role.type = (uint8_t)(rb(&r) % 7);
        role.units = (uint8_t)(rb(&r) % 6);
        role.allow_relative = rb(&r) & 1;
        memset(&ad, 0, sizeof ad);
        ad.role = (rb(&r) & 7) ? "hand" : "eye";
        ad.type = (uint8_t)(rb(&r) % 7);
        ad.units = (uint8_t)(rb(&r) % 6);
        if (rb(&r) & 1) {
            for (i = 0; i < 3; i++) build_node(&r, &mouse[i], i, 3, adata[i]);
            ad.nodes = mouse;
            ad.n_nodes = 1 + (int)(rb(&r) % 3);
        } else {
            for (i = 0; i < 2; i++) build_node(&r, &pen[i], i, 2, adata[3 + i]);
            ad.nodes = pen;
            ad.n_nodes = 1 + (int)(rb(&r) % 2);
        }
        d.roles = &role;
        d.n_roles = 1;
        d.adapters = &ad;
        d.n_adapters = 1;
    }
    err[0] = 0;
    if (!ysig_check(&d, err, sizeof err)) { g_sink += (double)strlen(err); g_refused++; return; }
    d.arena_size = ysig_arena_size(&d);
    if (!d.arena_size || d.arena_size > sizeof g_arena) return;
    d.arena = g_arena;
    if (!ysig_open(&g, &d)) { fprintf(stderr, "sig_fuzz: check passed, open refused: %s\n", ysig_error(&g)); abort(); }
    g_nj = 0;
    ysig_reset(&g, t);
    while (r.at < r.n && ops < 4000) {
        unsigned c = rb(&r);
        ops++;
        switch (c % 8) {
        case 0: case 1: case 2: case 3: {
            yin_event e[8];
            int batch = 0;
            read_event(&r, &e[0], &t, &tfed, &batch);
            if (!batch) {
                g_sink += ysig_feed(&g, &e[0]);
            } else {
                /* v0.7.0: a batch of 1 to 8, late ones among them, the
                 * window run again once at its end; n 0 too */
                unsigned bb = rb(&r);
                int nb = (int)(bb % 9), q;
                for (q = 1; q < nb; q++) {
                    read_event(&r, &e[q], &t, &tfed, NULL);
                    /* v0.8.1: one device's samples, as a tracker sends
                     * them: behind a frame ahead, each takes the late
                     * hint of the one before */
                    if ((bb / 9) & 1) {
                        e[q].kind = e[0].kind; e[q].type = e[0].type; e[q].control = e[0].control;
                        e[q].device = e[0].device; e[q].code = e[0].code;
                    }
                }
                if (ysig_feed_n(&g, e, nb) < 0) { fprintf(stderr, "sig_fuzz: ysig_feed_n refused %d events\n", nb); abort(); }
                g_batches++;
            }
            break;
        }
        case 4: {
            ysig_frame_in f;
            float v[4];
            int k;
            for (k = 0; k < 4; k++) v[k] = (float)g_vals[rb(&r) % 29];
            memset(&f, 0, sizeof f);
            t += 16666667;
            f.index = ops;
            f.onset_ns = t;
            f.base_ns = (int64_t)rb(&r) * 10000000 - 500000000;
            f.values = v;
            f.n_values = (int)(rb(&r) % 5);
            {
                /* the poll: none (refused with a view), 0 as a time, early,
                 * the newest event, the onset, past it */
                unsigned pb = rb(&r);
                f.has_poll = pb % 6 != 0;
                f.poll_ns = pb % 6 == 1 ? 0 : pb % 6 == 2 ? t - (int64_t)pb * 100000 : pb % 6 == 3 ? tfed
                          : pb % 6 == 4 ? t : t + 1000;
                if (pb >= 250) { f.onset_ns = pb & 1 ? INT64_MAX : INT64_MIN + 1; f.poll_ns = f.onset_ns; f.has_poll = true; }
                /* v0.8.1: one frame in four ahead of the events by up to
                 * 19 ms, as a frame loop keys it at its onset, about one
                 * period past the poll; the events go on from t */
                else {
                    unsigned ab = rb(&r);
                    if (ab >= 192) f.onset_ns = t + (int64_t)(ab & 63) * 300000;
                }
            }
            {
                /* frames never stop because of data: after any event
                 * (INT64_MAX and far-future stamps too) a frame with a
                 * poll runs, and every bind holds its input's value */
                int rc = ysig_frame(&g, &f), b;
                if (rc != (!f.has_poll && g.has_view ? -1 : 0)) {
                    fprintf(stderr, "sig_fuzz: ysig_frame returned %d (poll %lld): %s\n", rc, (long long)f.poll_ns,
                            ysig_error(&g));
                    abort();
                }
                float want[16];
                int set[16], c, at_end = 1;
                memset(set, 0, sizeof set);
                /* v0.7.0: a late frame (R holds a call with a greater key:
                 * an event later than its onset, a state call or a
                 * disarm_at later than it) goes to its place by key; its
                 * channels hold R's values there, not the newest
                 * (docs/sig.md, Late input). The newest call, it is at
                 * R's end when no node has a greater key time */
                for (b = 0; b < g.n; b++)
                    if (g.nd[b].kt > ysig__kt(&g, f.onset_ns)) at_end = 0;
                /* binds run in node order: the last one on a channel wins */
                for (b = 0; rc == 0 && at_end && b < n; b++) {
                    const ysig_value* x;
                    int lane;
                    if (nodes[b].op != YSIG_OP_BIND) continue;
                    x = ysig_value_of(&g, nodes[b].in[0]);
                    for (lane = 0; lane < x->lanes; lane++) {
                        c = (int)g.nd[b].p[0] + lane;   /* ysig_set may have moved it */
                        want[c] = (float)x->v[lane];
                        set[c] = 1;
                    }
                }
                for (c = 0; rc == 0 && at_end && c < 16; c++)
                    if (set[c] && memcmp(&want[c], &g_ch[c], sizeof want[c])) {
                        fprintf(stderr, "sig_fuzz: channel %d holds %g, its bind's input %g\n", c, g_ch[c], want[c]);
                        abort();
                    }
            }
            break;
        }
        case 5: {
            ysig_hit h[8];
            yin_event e[8];
            ysig_value v;
            int node = (int)(rb(&r) % (unsigned)(g.n + 1));
            unsigned lb = rb(&r);
            if (lb < 128) {
                g_sink += ysig_detected(&g, h, (int)(rb(&r) % 9));
                g_sink += ysig_derived(&g, e, (int)(rb(&r) % 9));
            } else {
                /* v0.7.0: what is due by a limit; the rest stays queued */
                int64_t lim = t - (int64_t)(lb & 31) * 1000000 + ((lb & 32) ? 2000000 : 0);
                int nh = ysig_detected_to(&g, h, (int)(rb(&r) % 9), lim), nd = ysig_derived_to(&g, e, (int)(rb(&r) % 9), lim), q;
                for (q = 0; q < nh; q++)
                    if (h[q].t > lim) { fprintf(stderr, "sig_fuzz: ysig_detected_to() gave a hit after its limit\n"); abort(); }
                for (q = 0; q < nd; q++)
                    if (e[q].t > lim) { fprintf(stderr, "sig_fuzz: ysig_derived_to() gave an event after its limit\n"); abort(); }
                g_sink += nh + nd;
            }
            if (ysig_value_at(&g, node, t - (int64_t)rb(&r) * 1000000, &v) >= 0) g_sink += v.v[0];
            if (ysig_value_of(&g, node)) g_sink += ysig_value_of(&g, node)->v[0];
            break;
        }
        case 6: {
            int node = (int)(rb(&r) % (unsigned)(g.n + 1)), prm = (int)(rb(&r) % 17);
            unsigned b = rb(&r);
            double v = b < 240 ? g_vals[b % 29] : NAN;
            if (b & 1) g_sink += ysig_set(&g, node, prm, v);
            else g_sink += ysig_set_data(&g, node, prm, v);
            break;
        }
        default: {
            int node = (int)(rb(&r) % (unsigned)(g.n + 1));
            unsigned b = rb(&r);
            if (b % 5 == 0) { ysig_reset(&g, t); tfed = t; }
            else if (b % 5 == 1) {
                /* most arms on a detect: arms in the past run the window */
                if (!(b & 0x40)) node = pick_detect(&g, rb(&r), node);
                /* one in about 24 at the int64 floor: a past group's "N(G)
                 * earlier than tau" was tau - 1 (the reviewer's read of
                 * 501fea5) */
                g_sink += ysig_arm(&g, node, (b & 0x90) == 0x90 && b % 3 == 0 ? INT64_MIN + (int64_t)(b % 2) : t - (int64_t)(b % 7) * 1000000);
                /* v0.6.0: a settle at a time input is fed up to */
                if (b & 0x20) g_sink += ysig_settle(&g, t - (int64_t)(b % 3) * 500000);
            }
            else if (b % 5 == 2) {
                if (b & 0x40) {
                    /* v0.7.0: a disarm at a time, 4 ms before to 2 ms after
                     * the newest call's */
                    node = pick_detect(&g, rb(&r), node);
                    g_sink += ysig_disarm_at(&g, node, t + 2000000 - (int64_t)(b % 7) * 1000000);
                    g_dis_at++;
                } else {
                    g_sink += ysig_disarm(&g, node);
                }
                /* v0.6.0: a flush, a barrier that resets nothing */
                if (b & 0x20) g_sink += ysig_flush(&g);
            }
            else if (b % 5 == 3) ysig_reset_trial(&g, t);
            else {
                /* a recenter: refused or not, the journal must replay */
                double x = g_vals[rb(&r) % 29], y = g_vals[rb(&r) % 29];
                int role_i = (b & 0x40) ? -1 : (int)(rb(&r) % 3);
                g_sink += ysig_recenter(&g, role_i, x, y, t);
            }
            break;
        }
        }
    }
    /* the journal replays to the same digest */
    if (g_nj <= J_CAP) {
        ysig_stats a, b;
        int nj = g_nj;
        ysig_get_stats(&g, &a);
        g_taken += a.taken;
        g_rows_all += a.rows;
        g_hits_all += a.hits;
        g_caught += a.arm_caught_up;
        g_back += a.arm_past_far + a.arm_past_full + a.arm_past_off;
        g_late_count += a.late_far + a.late_full + a.late_off + a.late_barrier;
        d.journal = NULL;
        d.arena = g_arena2;
        if (!ysig_open(&g2, &d)) abort();
        if (ysig_replay(&g2, g_j, nj) != nj) { fprintf(stderr, "sig_fuzz: replay refused\n"); abort(); }
        ysig_get_stats(&g2, &b);
        if (a.digest != b.digest || a.rows != b.rows || a.hits != b.hits) {
            fprintf(stderr, "sig_fuzz: replay digest %016llx, live %016llx\n", (unsigned long long)b.digest,
                    (unsigned long long)a.digest);
            abort();
        }
        for (i = 0; i < g.n; i++)
            if (memcmp(ysig_value_of(&g, i), ysig_value_of(&g2, i), sizeof(ysig_value)) &&
                !(isnan(ysig_value_of(&g, i)->v[0]) || isnan(ysig_value_of(&g, i)->v[1]) ||
                  isnan(ysig_value_of(&g, i)->v[2]) || isnan(ysig_value_of(&g, i)->v[3]))) {
                fprintf(stderr, "sig_fuzz: replay value of node %d differs\n", i);
                abort();
            }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    run_one(data, size);
    return 0;
}

#if defined(YSP_FUZZ_SELF) || defined(YSP_FUZZ_SEEDS)
static uint64_t g_rng = 0x5167u;
static uint64_t gen(void) {
    uint64_t z = (g_rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static uint64_t mix(void) { return gen(); }
/* One node in the decoder's form: inputs stored + 1, parameters as indices
 * into g_vals, and no data. */
static size_t put_node(uint8_t* o, size_t n, int op, int a, int b, int c, int lanes, int hist, const uint8_t* p) {
    int k;
    o[n++] = (uint8_t)op;
    o[n++] = (uint8_t)(a + 1);
    o[n++] = (uint8_t)(b + 1);
    o[n++] = (uint8_t)(c + 1);
    o[n++] = 0;
    o[n++] = (uint8_t)lanes;
    o[n++] = (uint8_t)(hist ? 199 + hist : 0);
    for (k = 0; k < YSIG_NP; k++) o[n++] = p ? p[k] : 0;
    o[n++] = 1;
    return n;
}

/* A valid graph with a role and a relative adapter (a raw mouse, or a stick
 * through a rate integrator, then an offset or a scale), the experiment's
 * nodes on the role with the new ops, and a stream that recenters, resets
 * trials and arms: without it the adapter paths never open. */
/* A step byte: 0 to 1.5 ms on; one in six late (1, 5 or 20 ms) or a batch */
static uint8_t late_step(void) {
    uint8_t b = (uint8_t)(gen() % 16);
    if (gen() % 6 == 0) b = (uint8_t)(b | (12 + gen() % 4) << 4);
    return b;
}

static size_t seed_adapter(uint8_t* o) {
    size_t n = 1;
    int two[16], one[16], nt = 0, no = 0, nn = 8 + (int)(gen() % 18), i, rate = gen() % 3 == 0;
    int ex = (nn - 1 - 8 + 40) % 40;
    uint8_t p[YSIG_NP];
#define A2 (two[gen() % (unsigned)nt])
#define A1 (one[gen() % (unsigned)no])
#define PZ memset(p, 0, sizeof p)
    o[0] = (uint8_t)(128 + ex);       /* node count, and the adapter's bit: 128 % 40 is 8 */
    PZ;
    n = put_node(o, n, 2, -1, -1, -1, 0, 0, p);                 /* 0: the role */
    two[nt++] = 0;
    n = put_node(o, n, 20, -1, -1, -1, 0, 0, p);                /* 1: a channel */
    one[no++] = 1;
    for (i = 2; i < nn - 3; i++) {
        int op = (int)(gen() % 13), hist = gen() % 3 == 0 ? 8 : 0, lanes1 = 0, a = 0, b = -1, c = -1, fop = 11;
        PZ;
        switch (op) {
        case 0: fop = 11; a = A2; p[0] = (uint8_t)(gen() % 10); break;
        case 1: fop = 25; a = A2; b = A2; c = A1; break;
        case 2: fop = 26; a = A2; b = A1; break;
        case 3: fop = 27; a = A2; b = gen() % 2 ? A2 : -1; p[0] = (uint8_t)(gen() % 10); lanes1 = 1; break;
        case 4: fop = 28; if (gen() % 2) a = A1; else a = A2; b = gen() % 2 ? A1 : -1; p[0] = gen() % 2 ? 0 : 2; lanes1 = 1; break;
        case 5: fop = 29; a = A1; b = A1; c = gen() % 2 ? A1 : -1; lanes1 = 1; break;
        case 6: fop = 30; if (gen() % 2) a = A1; else a = A2; p[0] = 13; lanes1 = 1; break;
        case 7: case 8:
            fop = 22; if (gen() % 2) a = A1; else a = A2;
            p[0] = (uint8_t)(gen() % 2); p[1] = gen() % 2 ? 0 : 2; p[2] = (uint8_t)(1 + gen() % 9); p[3] = gen() % 2 ? 5 : 0;
            p[4] = gen() % 2 ? 13 : gen() % 2 ? 24 : 0; p[5] = gen() % 4 == 0; p[6] = (uint8_t)(gen() % 2); p[7] = (uint8_t)(gen() % 2);
            p[12] = (uint8_t)(gen() % 3); p[13] = gen() % 4 != 0;
            lanes1 = 1;
            break;
        case 9: fop = 5; a = A2; p[0] = 13; p[1] = 7; break;
        case 10: fop = 7; a = A2; p[0] = 24; p[1] = 7; break;
        case 11: fop = 4; a = A2; p[0] = 9; break;
        default: fop = 6; a = A2; p[0] = 13; p[1] = 7; lanes1 = 1; break;
        }
        n = put_node(o, n, fop, a, b, c, 0, hist, p);
        if (lanes1) { if (no < 16) one[no++] = i; } else if (nt < 16) two[nt++] = i;
    }
    PZ;
    p[0] = (uint8_t)(gen() % 2);
    n = put_node(o, n, 23, A2, -1, -1, 0, 0, p);                /* record */
    n = put_node(o, n, 24, A1, -1, -1, 0, 0, NULL);             /* emit */
    n = put_node(o, n, 21, A2, -1, -1, 0, 0, NULL);             /* bind */
    /* n_channels, then the role and the adapter */
    o[n++] = 16;
    o[n++] = 1;                                                 /* position2d */
    o[n++] = 4;                                                 /* display px */
    o[n++] = 1;                                                 /* allow_relative */
    o[n++] = 1;                                                 /* "hand" */
    o[n++] = gen() % 5 ? 2 : 1;                                 /* relative, sometimes absolute */
    o[n++] = 4;
    o[n++] = 1;                                                 /* the three-node form */
    PZ;
    p[0] = rate ? 7 : 1;                                        /* mouse (1) or gamepad (4), delta (1) or control 0 */
    p[1] = rate ? 0 : 1;
    n = put_node(o, n, 1, -1, -1, -1, 2, gen() % 2 ? 16 : 0, p);
    PZ;
    p[0] = p[1] = 6;                                            /* gain 0.25 */
    if (gen() % 2) { p[8] = p[9] = 18; p[12] = p[13] = 17; }    /* bounds +-1e9 */
    n = put_node(o, n, 3, 0, -1, -1, 0, gen() % 2 ? 16 : 0, p);
    PZ;
    p[0] = (uint8_t)(1 + gen() % 9);
    p[1] = 5;
    n = put_node(o, n, gen() % 2 ? 11 : 10, 1, -1, -1, 0, gen() % 2 ? 8 : 0, p);
    o[n++] = (uint8_t)(gen() % 2 ? 2 : 1);                      /* 3 or 2 of them */
    for (i = 0; i < 400 && n + 16 < 16000; i++) {
        uint64_t m = gen() % 32;
        if (m < 22) {
            o[n++] = 0;
            o[n++] = (uint8_t)(rate ? 4 : 1);
            o[n++] = late_step();
            o[n++] = 2;
            o[n++] = (uint8_t)(rate ? 0 : 1);
            o[n++] = (uint8_t)(gen() % 3);
            o[n++] = (uint8_t)(gen() % 29);
            o[n++] = (uint8_t)(120 + gen() % 17);
            o[n++] = (uint8_t)(gen() % 29);
            o[n++] = 4;
        } else if (m < 26) {
            int k;
            o[n++] = 4;
            for (k = 0; k < 4; k++) o[n++] = (uint8_t)(gen() % 2);
            o[n++] = (uint8_t)gen();
            o[n++] = 1;
            o[n++] = (uint8_t)(gen() % 250);
            o[n++] = (uint8_t)(gen() % 3 ? gen() % 192 : 192 + gen() % 64);   /* ahead */
        } else if (m < 28) {
            o[n++] = 5;
            o[n++] = (uint8_t)gen();
            o[n++] = (uint8_t)gen();                            /* a limit for half */
            o[n++] = 4;
            o[n++] = 4;
            o[n++] = (uint8_t)gen();
        } else {
            /* 7: reset, arm, disarm, reset of a trial, recenter */
            o[n++] = 7;
            o[n++] = (uint8_t)gen();
            if (m < 29) { o[n++] = 3; }
            else if (m < 30) { o[n++] = (uint8_t)(1 + 5 * (gen() % 40)); }
            else {
                o[n++] = 4;
                o[n++] = (uint8_t)(gen() % 13);
                o[n++] = (uint8_t)(gen() % 13);
                o[n++] = 0;
            }
        }
    }
#undef A2
#undef A1
#undef PZ
    return n;
}

/* Seeds: graphs that open (a cursor, two hands, a target with a detect), as
 * byte strings in the decoder's form, so mutations start near valid. */
static size_t seed(int which, uint8_t* o) {
    size_t n = 0;
    int i, k;
    if (which >= 6) return seed_adapter(o);
    /* op, in0..in3 (stored + 1 under the modulo), lanes, history, 16 params, a data flag */
    static const uint8_t cursor[][24] = {
        { 1, 0, 0, 0, 0, 2, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },   /* source mouse delta */
        { 3, 1, 0, 0, 0, 0, 0, 6, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },   /* integrate 0.25 */
        { 9, 2, 0, 0, 0, 0, 210, 0, 0, 0, 0, 0, 0, 0, 0, 26, 0, 0, 0, 0, 0, 0, 0, 1 }, /* affine 90 deg, history */
        { 22, 3, 0, 0, 0, 0, 0, 0, 2, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },  /* detect |v| >= 10 */
        { 24, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },  /* emit */
        { 23, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },  /* record */
        { 5, 3, 0, 0, 0, 0, 0, 13, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },  /* velocity 10 ms */
        { 21, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 },  /* bind */
    };
    int count = which == 0 ? 4 : 8;
    if (which >= 2) {
        /* a random graph in the decoder's form, biased to open: inputs
         * earlier, lanes from the op, parameters mostly small; the event
         * stream from the mice and the pen */
        int nn = 2 + (int)(gen() % 30), ops[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31 };
        o[n++] = (uint8_t)((nn - 1) | (gen() % 4 == 0 ? 0x80 : 0));
        for (i = 0; i < nn; i++) {
            int op = i < 3 ? 1 : ops[gen() % (sizeof ops / sizeof ops[0])];
            o[n++] = (uint8_t)op;
            for (k = 0; k < 4; k++) {
                /* inputs by the op: none for a source or a generator, two
                 * for diff and latch, three for mux, one or two for the
                 * combiners, one else */
                int gen_op = op == 1 || op == 18 || op == 19 || op == 20,
                    two = op == 17 || op == 26 || ((op == 14 || op == 15 || op == 16 || op == 9 || op == 10 || op == 27 || op == 28) && gen() % 2),
                    many = op == 25 || op == 29;
                int pick = !gen_op && i && (k == 0 || (k == 1 && (two || many)) || (k == 2 && many)) ? 1 + (int)(gen() % (unsigned)i) : 0;
                o[n++] = (uint8_t)pick;
            }
            o[n++] = (uint8_t)(op == 1 || op == 18 ? 2 : op == 13 || op == 19 ? 1 + gen() % 2 : 0);
            o[n++] = (uint8_t)(gen() % 8 == 0 ? 200 + gen() % 50 : 0);
            for (k = 0; k < 16; k++) {
                uint64_t m = gen() % 10;
                /* a source: a mouse (1) or a pen (3, at g_vals[4]); delta or
                 * position; device 0 or 1 */
                o[n++] = (uint8_t)(op == 1 ? (k == 0 ? (gen() % 2 ? 1 : 4) : k == 1 || k == 2 ? gen() % 2 : 0)
                                   : op >= 4 && op <= 7 && k == 0 ? (op == 4 ? 15 : 13)
                                   : op == 30 && k == 0 ? 13
                                   : op == 18 && k == 0 ? 1
                                   : m < 8 ? 0 : m < 9 ? 1 + gen() % 9 : gen());
            }
            o[n++] = (uint8_t)(op == 18 ? 6 : 1);
        }
        o[n++] = 16;
        for (i = 0; i < 600 && n + 12 < 16000; i++) {
            uint64_t m = gen() % 14;
            /* v0.7.0: arms on a detect, disarms at a time, limited reads */
            if (m == 9) { o[n++] = 7; o[n++] = (uint8_t)(1 + 5 * (gen() % 12)); o[n++] = (uint8_t)gen(); continue; }
            if (m == 10) { o[n++] = 7; o[n++] = (uint8_t)(67 + 5 * (gen() % 7)); o[n++] = (uint8_t)gen(); continue; }
            if (m == 11) { o[n++] = 5; o[n++] = (uint8_t)gen(); o[n++] = (uint8_t)(128 + gen() % 128); o[n++] = 8; o[n++] = 8; o[n++] = (uint8_t)gen(); continue; }
            if (m == 8 && gen() % 2) {
                /* v0.8.1: a frame with its poll at the newest event and,
                 * one in three, its onset ahead of it */
                o[n++] = 4;
                for (k = 0; k < 4; k++) o[n++] = (uint8_t)(gen() % 29);
                o[n++] = (uint8_t)gen();
                o[n++] = (uint8_t)(gen() % 5);
                o[n++] = 3;
                o[n++] = (uint8_t)(gen() % 3 ? gen() % 192 : 192 + gen() % 64);
                continue;
            }
            o[n++] = (uint8_t)(m < 8 ? 0 : m == 8 ? 4 : (uint8_t)gen());
            o[n++] = (uint8_t)(gen() % 2 ? 1 : 3);   /* kind: mouse, pen */
            o[n++] = late_step();
            o[n++] = 2;
            o[n++] = (uint8_t)(gen() % 2);
            o[n++] = (uint8_t)(gen() % 3);
            o[n++] = (uint8_t)(gen() % 29);
            o[n++] = (uint8_t)(120 + gen() % 17);
            o[n++] = (uint8_t)(gen() % 29);
            o[n++] = (uint8_t)(gen() % 6);
        }
        return n;
    }
    o[n++] = (uint8_t)(count - 1);
    for (i = 0; i < count; i++)
        for (k = 0; k < 24; k++) o[n++] = cursor[i][k];
    o[n++] = 4;   /* channels */
    for (i = 0; i < 300; i++) {
        o[n++] = (uint8_t)(i % 5 == 4 ? 4 : i % 7 == 6 ? 5 : 0);
        o[n++] = 1;   /* mouse */
        o[n++] = 2;   /* 0.2 ms on */
        o[n++] = 2;   /* sample */
        o[n++] = 1;   /* delta */
        o[n++] = 0;
        o[n++] = (uint8_t)(i % 29);
        o[n++] = (uint8_t)(128 + i % 7);
        o[n++] = (uint8_t)(i % 3);
        o[n++] = 4;
    }
    return n;
}
#endif

#if defined(YSP_FUZZ_SELF)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 14];
    long iters = argc > 1 ? atol(argv[1]) : 100000, it;
    long opened = 0;
    if (argc > 2) g_rng = (uint64_t)strtoull(argv[2], NULL, 10);
    for (it = 0; it < iters; it++) {
        size_t n, k;
        uint64_t m = mix();
        if (m % 4 == 0) {
            /* random bytes */
            n = (size_t)(mix() % 2048);
            for (k = 0; k < n; k++) buf[k] = (uint8_t)mix();
        } else {
            /* a seed with a few bytes changed, inserted or cut */
            int edits = 1 + (int)(mix() % 8), e;
            n = seed((int)(m % 8), buf);
            for (e = 0; e < edits; e++) {
                size_t at = (size_t)(mix() % n);
                switch (mix() % 4) {
                case 0: case 1: buf[at] = (uint8_t)mix(); break;
                case 2: if (n + 1 < sizeof buf) { memmove(buf + at + 1, buf + at, n - at); buf[at] = (uint8_t)mix(); n++; } break;
                default: if (n > 2) { memmove(buf + at, buf + at + 1, n - at - 1); n--; } break;
                }
            }
        }
        g_ch[0] = 0;
        g_nj = 0;
        run_one(buf, n);
        opened += g_nj > 0;   /* a graph opened and ran: not only refusals */
    }
    printf("sig_fuzz: %ld inputs, %lld refused by ysig_check(), %ld graphs opened and ran: %lld events taken, %lld rows, "
           "%lld hits; arms in the past run again %lld, fell back %lld; late events %lld, batches %lld, disarm_at %lld, "
           "late calls not placed (far, full, off, barrier) %lld\n", iters, g_refused, opened, g_taken, g_rows_all, g_hits_all,
           g_caught, g_back, g_late, g_batches, g_dis_at, g_late_count);
    {
        static const char* const name[6] = { "calls", "undo", "hits", "derived", "row buffer", "derived buffer" };
        int k;
        printf("sig_fuzz: %llu quiet feeds of batches checked against their need; largest use, as a share of the need:",
               (unsigned long long)ysig__dbg_feeds);
        for (k = 0; k < 6; k++)
            printf("%s %s %.3f (%llu)", k ? "," : "", name[k], ysig__dbg_share[k], (unsigned long long)ysig__dbg_use_max[k]);
        printf("\n");
    }
    printf("sig_fuzz: %llu late placements started at the hint, each equal to the whole scan\n", (unsigned long long)ysig__dbg_hints);
    return 0;
}
#elif defined(YSP_FUZZ_SEEDS)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 14];
    int i;
    if (argc < 2) { fprintf(stderr, "usage: seeds DIR\n"); return 1; }
    for (i = 0; i < 12; i++) {
        char path[1024];
        FILE* f;
        size_t n = seed(i < 2 ? i : i >= 8 ? 6 : 2, buf);
        snprintf(path, sizeof path, "%s/seed%d", argv[1], i);
        f = fopen(path, "wb");
        if (!f) return 1;
        fwrite(buf, 1, n, f);
        fclose(f);
    }
    return 0;
}
#elif defined(YSP_FUZZ_REPLAY)
int main(int argc, char** argv) {
    static uint8_t buf[1 << 20];
    int i, done = 0;
    for (i = 1; i < argc; i++) {
        FILE* f = fopen(argv[i], "rb");
        size_t n;
        if (!f) continue;
        n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        run_one(buf, n);
        done++;
    }
    printf("sig_fuzz: replayed %d inputs\n", done);
    return 0;
}
#endif
