/* ysp_dpx.c - MATLAB/Octave MEX binding for ysp/dpx.h (builds to ysp_dpx.<mexext>)
 *
 * Command dispatch: the first argument is a command string; 'open' returns a
 * uint64 counter handle, never reused.
 *
 *     h = ysp_dpx('open', struct('role', 'vpixx'));     % finds libdpx
 *     ysp_dpx('pulse', h, 12, 0.001);                    % DOUT 15:0 = 12 for 1 ms
 *     ev = ysp_dpx('wait', h, 1.0);                      % struct array, t in s
 *     ysp_dpx('seq_set', h, 'QUAD4X');                   % the PROPixx at 480 Hz
 *     v = ysp_dpx('video', h);
 *     sf = ysp_dpx('subframes', 'QUAD4X', 1920, 1080, v.period_ns);
 *     ysp_dpx('close', h);
 *
 * Without a device: ysp_dpx('sim_reset') and struct('role', 'r', 'lib', '@sim').
 *
 * UNITS: every time is seconds as a double; the C API takes int64 ns,
 * rounded to the nearest ns here. An int64 argument where a period is asked
 * is taken as exact ns. Exact ns come back as int64 beside the seconds
 * (t_ns, period_ns); an unknown time is NaN, and int64(-1) in ns.
 *
 * THREADS: the header's reader thread never calls into MATLAB or Octave;
 * events wait in a C ring (../python/ysp_dpx/ysp_dpx_bind.h, shared with the
 * Python binding) that 'poll' and 'wait' empty. Every call runs on the
 * interpreter's thread, the thread that opened, as the header's
 * configuration calls require. A MEX call owns the interpreter, so 'wait'
 * cannot be interrupted with Ctrl+C: give a finite timeout and loop.
 *
 * ONE LIBDPX STATE: libdpx keeps one selected device and one register cache
 * per process. One handle may be open on the real libdpx and one on the
 * simulated system; a second 'open' fails naming the open role. A libdpx
 * that another MEX file linked statically (Psychtoolbox's Datapixx) is
 * another copy: this binding cannot see it, and both drive the same device.
 * Close one before using the other.
 *
 * LIFETIME: 'clear ysp_dpx', 'clear mex' and the interpreter's exit close
 * every handle (mexAtExit through ysp_mex_util.h): the reader stops and the
 * DIN log stops writing the device's RAM. libdpx stays loaded.
 *
 * Build with build.m; it needs ../python/ysp_dpx/ysp_dpx_bind.h and
 * ../../tests/adapt/dpx_fake.h, and -ldl on Linux.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define PM_MOD "ysp_dpx"
#include "ysp_mex_util.h"

#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#include "../../tests/adapt/dpx_fake.h"
#include "../python/ysp_dpx/ysp_dpx_bind.h"

/* The binding's own version; the second output of 'version' is the header's. */
#define DX_BINDING_VERSION "1.0.1"   /* 1.0.1: constants ORIENT_REAR, ORIENT_CEILING */
#define DX_QUEUE_DEFAULT 1024u
#define DX_QUEUE_MAX (1u << 20)
#define DX_RECORDS_DEFAULT 4096u
#define DX_RECORDS_MAX (1u << 20)
#define DX_CHUNK 1024   /* values per encoder call: the interleaved scratch stays in L1 */

typedef struct dx_dev {
    ydpx_dev* dev;       /* calloc'd: about 50 KB */
    ydpx_lib* lib;
    int       sim;
    int       opened;
    ydb_queue q;
    yrt_ring  ring;
    void*     ring_mem;
} dx_dev;

static ydpx_lib g_real;
static int      g_real_shared;
static dx_dev*  g_owner[2];

static void dx_close(dx_dev* d) {
    if (!d->opened) return;
    ydpx_close(d->dev);
    ydb_queue_close(&d->q);
    d->opened = 0;
    if (g_owner[d->sim] == d) g_owner[d->sim] = NULL;
}

static void dx_free(dx_dev* d) {
    dx_close(d);
    ydb_queue_free(&d->q);
    yrt_ring_close(&d->ring);
    free(d->ring_mem);
    free(d->dev);
    free(d);
}

static void dx_destroy(void* p) { dx_free((dx_dev*)p); }

static dx_dev* dx_get(const mxArray* a) { return (dx_dev*)pm_lookup(a); }

static dx_dev* dx_open_dev(const mxArray* a) {
    dx_dev* d = dx_get(a);
    if (!d->opened) pm_err("closed", "the handle is closed");
    return d;
}

/* ---- arguments ------------------------------------------------------------ */

#define DX_INF 1
#define DX_POS 2

static int64_t dx_seconds(const mxArray* a, const char* what, int flags) {
    double s = pm_scalar(a, what), whole;
    int64_t ns;
    if (!(s >= 0)) pm_err("arg", "%s: seconds, >= 0 (not NaN)", what);
    if (s == HUGE_VAL) {
        if (flags & DX_INF) return INT64_MAX;
        pm_err("arg", "%s: seconds, finite", what);
    }
    if (s >= 9223372036.0) pm_err("arg", "%s: seconds, < 9223372036 (int64 ns)", what);
    whole = floor(s);
    ns = (int64_t)whole * 1000000000 + (int64_t)llround((s - whole) * 1e9);
    if (ns == 0 && s > 0 && (flags & DX_POS)) ns = 1;
    return ns;
}

/* A period: an int64 is exact ns, a double is seconds. Over INT64_MAX / 13
 * the header's k * period overflows, so it refuses one; this says why. */
static int64_t dx_period(const mxArray* a, const char* what) {
    int64_t ns;
    if (mxIsInt64(a) && mxGetNumberOfElements(a) == 1) ns = *(const int64_t*)mxGetData(a);
    else ns = dx_seconds(a, what, DX_POS);
    if (ns <= 0 || ns > INT64_MAX / 13) pm_err("arg", "%s: 1 ns to INT64_MAX / 13 ns (about 22 years)", what);
    return ns;
}

static double dx_s(int64_t ns) { return ns == INT64_MAX ? HUGE_VAL : (double)ns / 1e9; }
static mxArray* dx_d(double v) { return mxCreateDoubleScalar(v); }
static mxArray* dx_i64(int64_t v) {
    mxArray* a = mxCreateNumericMatrix(1, 1, mxINT64_CLASS, mxREAL);
    *(int64_t*)mxGetData(a) = v;
    return a;
}
static mxArray* dx_tf(int v) { return mxCreateLogicalScalar(v != 0); }
static void dx_set(mxArray* s, const char* name, mxArray* v) { mxSetField(s, 0, name, v); }

static uint32_t dx_u32(const mxArray* a, const char* what, uint32_t max) {
    double d = pm_scalar(a, what);
    if (!(d >= 0) || d != floor(d) || d > (double)max) pm_err("arg", "%s: an integer, 0 to %u", what, max);
    return (uint32_t)d;
}

/* An integer constant or a name from t (case-insensitive). */
static int dx_enum(const mxArray* a, const ydb_name* t, const char* what) {
    char err[400];
    int v;
    if (!mxIsChar(a)) return pm_int(a, what);
    if (ydb_parse(t, pm_string(a, what), what, &v, err, sizeof err) < 0) pm_err("arg", "%s", err);
    return v;
}

static unsigned dx_feat(const mxArray* a) {
    int v = dx_enum(a, ydb_feat_names, "feature"), i;
    for (i = 0; ydb_feat_names[i].name; i++)
        if (ydb_feat_names[i].value == v) return (unsigned)v;
    pm_err("arg", "feature: %d is not one FEAT_* bit", v);
    return 0;
}

static const char* dx_code_id(int rc) {
    switch (rc) {
    case YDPX_ERR_ARG: return "arg";
    case YDPX_ERR_NOLIB: return "nolib";
    case YDPX_ERR_SYMBOL: return "symbol";
    case YDPX_ERR_STATE: return "state";
    case YDPX_ERR_DPX: return "dpx";
    case YDPX_ERR_UNSUPPORTED: return "unsupported";
    case YDPX_ERR_READBACK: return "readback";
    default: return "error";
    }
}

static void dx_out_done(const char* what, int rc) {
    if (rc < 0) pm_err(dx_code_id(rc), "ysp_dpx: %s: %s", what, ydpx_strerror(rc));
}

static void dx_cfg_done(dx_dev* d, int rc, const char* what) {
    if (rc >= 0) return;
    if (rc == YDPX_ERR_ARG) pm_err("arg", "ysp_dpx: %s: %s", what, ydpx_strerror(rc));
    pm_err(dx_code_id(rc), "%s", ydpx_error(d->dev));
}

/* The table for desc.lib: absent or '' (the real libdpx, searched), '@sim',
 * or a path. */
static ydpx_lib* dx_lib(const mxArray* v, int* is_sim) {
    char* path = v ? pm_string(v, "lib") : NULL;
    *is_sim = path && strcmp(path, "@sim") == 0;
    if (*is_sim) {
        if (!ydb_sim_lib.ready) {
            if (!ydb_sim_ready()) pm_err("nolib", "%s", ydpx_lib_error(&ydb_sim_lib));
            ydb_sim_reset(NULL);
        }
        return &ydb_sim_lib;
    }
    if (path && !path[0]) path = NULL;
    if (g_real.ready) {
        if (path && strcmp(path, g_real.path) != 0)
            pm_err("arg", "ysp_dpx: libdpx is already loaded from %s in this process; it cannot load %s too",
                   g_real.path, path);
        return &g_real;
    }
    g_real_shared = ydb_libdpx_loaded(path);
    if (!ydpx_lib_open(&g_real, path)) pm_err("nolib", "%s", ydpx_lib_error(&g_real));
    if (g_real_shared)
        mexWarnMsgIdAndTxt("ysp_dpx:shared",
                           "ysp_dpx: libdpx was already loaded in this process: that module shares libdpx's one "
                           "selected device, register cache and error without ysp_dpx's lock");
    return &g_real;
}

/* ---- results -------------------------------------------------------------- */

static mxArray* dx_events(const ydb_queue* q, uint64_t tail, uint64_t n) {
    static const char* f[] = { "t", "t_ns", "device", "control", "code", "mods", "kind", "type", "flags", "stamp",
                               "unc", "x", "y", "value", "aux", "ticks" };
    mxArray* s = mxCreateStructMatrix(1, (size_t)n, 16, f);
    uint64_t i;
    for (i = 0; i < n; i++) {
        const yin_event* e = ydb_queue_at(q, tail + i);
        size_t k = (size_t)i;
        mxSetFieldByNumber(s, k, 0, dx_d((double)e->t / 1e9));
        mxSetFieldByNumber(s, k, 1, dx_i64(e->t));
        mxSetFieldByNumber(s, k, 2, dx_d((double)e->device));
        mxSetFieldByNumber(s, k, 3, dx_d((double)e->control));
        mxSetFieldByNumber(s, k, 4, dx_d((double)e->code));
        mxSetFieldByNumber(s, k, 5, dx_d((double)e->mods));
        mxSetFieldByNumber(s, k, 6, dx_d((double)e->kind));
        mxSetFieldByNumber(s, k, 7, dx_d((double)e->type));
        mxSetFieldByNumber(s, k, 8, dx_d((double)e->flags));
        mxSetFieldByNumber(s, k, 9, dx_d((double)e->stamp));
        mxSetFieldByNumber(s, k, 10, dx_d((double)e->unc_us * 1e-6));
        mxSetFieldByNumber(s, k, 11, dx_d((double)e->x));
        mxSetFieldByNumber(s, k, 12, dx_d((double)e->y));
        mxSetFieldByNumber(s, k, 13, dx_d((double)e->value));
        mxSetFieldByNumber(s, k, 14, dx_d((double)e->aux));
        mxSetFieldByNumber(s, k, 15, dx_d((double)e->ticks));
    }
    return s;
}

static mxArray* dx_take(dx_dev* d, uint64_t max) {
    uint64_t tail, n;
    mxArray* s;
    if (ydb_queue_claim(&d->q, max, &tail, &n) < 0) pm_err("busy", "another call is taking the events");
    s = dx_events(&d->q, tail, n);
    ydb_queue_release(&d->q, n);
    return s;
}

static mxArray* dx_ident(const ydpx_ident* id) {
    static const char* f[] = { "model", "model_name", "devsel", "part", "firmware", "ram_bytes", "ppx_firmware",
                               "has", "has_propixx", "has_trackpixx", "serial" };
    mxArray* s = mxCreateStructMatrix(1, 1, 11, f);
    dx_set(s, "model", dx_d(id->model));
    dx_set(s, "model_name", mxCreateString(ydpx_model_name(id->model)));
    dx_set(s, "devsel", dx_d(id->devsel));
    dx_set(s, "part", dx_d(id->part));
    dx_set(s, "firmware", dx_d(id->firmware));
    dx_set(s, "ram_bytes", dx_d(id->ram_bytes));
    dx_set(s, "ppx_firmware", dx_d(id->ppx_firmware));
    dx_set(s, "has", dx_d(id->has));
    dx_set(s, "has_propixx", dx_tf(id->has & YDPX_HAS_PROPIXX));
    dx_set(s, "has_trackpixx", dx_tf(id->has & YDPX_HAS_TRACKPIXX));
    dx_set(s, "serial", mxCreateString(id->serial));
    return s;
}

/* An identity from a struct (model, firmware, ppx_firmware, has; model
 * required), or the open handle's. */
static void dx_ident_in(const mxArray* a, ydpx_ident* id) {
    const mxArray* v;
    memset(id, 0, sizeof *id);
    if (!mxIsStruct(a)) { *id = dx_get(a)->dev->id; return; }
    if (mxGetNumberOfElements(a) != 1) pm_err("arg", "identity: a 1x1 struct");
    if (!(v = pm_field(a, "model"))) pm_err("arg", "identity: needs 'model'");
    id->model = dx_enum(v, ydb_model_names, "model");
    if ((v = pm_field(a, "firmware"))) id->firmware = dx_u32(v, "firmware", 0xFFFFFFFFu);
    if ((v = pm_field(a, "ppx_firmware"))) id->ppx_firmware = dx_u32(v, "ppx_firmware", 0xFFFFFFFFu);
    if ((v = pm_field(a, "has"))) id->has = dx_u32(v, "has", 0xFFFFFFFFu);
}

static mxArray* dx_caps(const ydpx_ident* id) {
    int i, n = 0;
    const char* names[16];
    char lower[16][24];
    mxArray* s;
    for (i = 0; ydb_feat_names[i].name && i < 16; i++) {
        size_t k;
        for (k = 0; ydb_feat_names[i].name[k] && k + 1 < sizeof lower[i]; k++) {
            char c = ydb_feat_names[i].name[k];
            lower[i][k] = (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        }
        lower[i][k] = 0;
        names[i] = lower[i];
        n++;
    }
    s = mxCreateStructMatrix(1, 1, n, names);
    for (i = 0; i < n; i++) {
        static const char* cf[] = { "answer", "why" };
        const char* why = NULL;
        int c = ydpx_cap(id, (unsigned)ydb_feat_names[i].value, &why);
        mxArray* e = mxCreateStructMatrix(1, 1, 2, cf);
        dx_set(e, "answer", mxCreateString(ydb_cap_name(c)));
        dx_set(e, "why", mxCreateString(why ? why : ""));
        mxSetFieldByNumber(s, 0, i, e);
    }
    return s;
}

static mxArray* dx_fit(const yrt_fit_info* f) {
    static const char* ff[] = { "t0", "ns_per_tick", "ppm", "spread", "width", "span", "points", "pairs", "epoch",
                                "rejected", "pending", "ready", "slope" };
    mxArray* s = mxCreateStructMatrix(1, 1, 13, ff);
    dx_set(s, "t0", dx_d(dx_s(f->t0_ns)));
    dx_set(s, "ns_per_tick", dx_d(f->ns_per_tick));
    dx_set(s, "ppm", dx_d(f->ppm));
    dx_set(s, "spread", dx_d(dx_s(f->spread_ns)));
    dx_set(s, "width", dx_d(dx_s(f->width_ns)));
    dx_set(s, "span", dx_d(dx_s(f->span_ns)));
    dx_set(s, "points", dx_d(f->points));
    dx_set(s, "pairs", dx_d(f->pairs));
    dx_set(s, "epoch", dx_d(f->epoch));
    dx_set(s, "rejected", dx_d(f->rejected));
    dx_set(s, "pending", dx_d(f->pending));
    dx_set(s, "ready", dx_tf(f->ready));
    dx_set(s, "slope", dx_tf(f->slope));
    return s;
}

static mxArray* dx_stats(dx_dev* d) {
    static const char* f[] = { "state", "state_name", "opens", "polls", "din_records", "events", "clamped",
                               "din_torn", "outs", "outs_failed", "marks", "marks_lost", "rt", "update_hist",
                               "poll_max", "reader_cpu", "last_poll", "last_device_ns", "fit", "queued",
                               "queue_events", "queue_dropped", "queue_max_used", "queue_capacity" };
    static const char* rf[] = { "count", "total", "max" };
    ydpx_stats st;
    mxArray *s, *rt, *hist;
    int k;
    memset(&st, 0, sizeof st);
    if (d->opened) ydpx_stats_get(d->dev, &st);
    else { st = d->dev->st; st.state = YDPX_CLOSED; }
    s = mxCreateStructMatrix(1, 1, 24, f);
    dx_set(s, "state", dx_d(st.state));
    dx_set(s, "state_name", mxCreateString(ydpx_state_name(st.state)));
    dx_set(s, "opens", dx_d(st.opens));
    dx_set(s, "polls", dx_d((double)st.polls));
    dx_set(s, "din_records", dx_d((double)st.din_records));
    dx_set(s, "events", dx_d((double)st.events));
    dx_set(s, "clamped", dx_d((double)st.clamped));
    dx_set(s, "din_torn", dx_d((double)st.din_torn));
    dx_set(s, "outs", dx_d((double)st.outs));
    dx_set(s, "outs_failed", dx_d((double)st.outs_failed));
    dx_set(s, "marks", dx_d((double)st.marks));
    dx_set(s, "marks_lost", dx_d((double)st.marks_lost));
    rt = mxCreateStructMatrix(1, 1, YDPX_RT_KINDS, (const char**)ydb_rt_kind_names);
    for (k = 0; k < YDPX_RT_KINDS; k++) {
        mxArray* e = mxCreateStructMatrix(1, 1, 3, rf);
        dx_set(e, "count", dx_d((double)st.rt[k]));
        dx_set(e, "total", dx_d(dx_s(st.rt_ns[k])));
        dx_set(e, "max", dx_d(dx_s(st.rt_max_ns[k])));
        mxSetFieldByNumber(rt, 0, k, e);
    }
    dx_set(s, "rt", rt);
    hist = mxCreateDoubleMatrix(1, YDPX_HIST_BINS, mxREAL);
    for (k = 0; k < YDPX_HIST_BINS; k++) mxGetPr(hist)[k] = (double)st.update_hist[k];
    dx_set(s, "update_hist", hist);
    dx_set(s, "poll_max", dx_d(dx_s(st.poll_max_ns)));
    dx_set(s, "reader_cpu", dx_d(dx_s(st.reader_cpu_ns)));
    dx_set(s, "last_poll", dx_d(dx_s(st.last_poll_ns)));
    dx_set(s, "last_device_ns", pm_u64_out(st.last_device_ns));
    dx_set(s, "fit", dx_fit(&st.fit));
    dx_set(s, "queued", dx_d((double)ydb_queue_pending(&d->q)));
    dx_set(s, "queue_events", dx_d((double)d->q.events));
    dx_set(s, "queue_dropped", dx_d((double)d->q.dropped));
    dx_set(s, "queue_max_used", dx_d((double)d->q.max_used));
    dx_set(s, "queue_capacity", dx_d((double)d->q.cap));
    return s;
}

static mxArray* dx_video(const ydpx_video_info* v) {
    static const char* f[] = { "period", "period_ns", "w", "h", "vtotal", "mode", "mode_name", "seq", "seq_name",
                               "orient", "rear", "ceiling" };
    mxArray* s = mxCreateStructMatrix(1, 1, 12, f);
    dx_set(s, "period", dx_d(dx_s(v->period_ns)));
    dx_set(s, "period_ns", dx_i64(v->period_ns));
    dx_set(s, "w", dx_d(v->w));
    dx_set(s, "h", dx_d(v->h));
    dx_set(s, "vtotal", dx_d(v->vtotal));
    dx_set(s, "mode", dx_d(v->mode));
    dx_set(s, "mode_name", mxCreateString(ydpx_vid_mode_name(v->mode)));
    dx_set(s, "seq", dx_d(v->seq));
    dx_set(s, "seq_name", mxCreateString(v->seq < 0 ? "" : ydpx_seq_name(v->seq)));
    dx_set(s, "orient", dx_d(v->orient));
    dx_set(s, "rear", dx_tf(v->orient & YDPX_ORIENT_REAR));
    dx_set(s, "ceiling", dx_tf(v->orient & YDPX_ORIENT_CEILING));
    return s;
}

static mxArray* dx_subframes(const ydpx_subframes* sf) {
    static const char* f[] = { "prog", "name", "n", "in_w", "in_h", "period", "period_ns", "latency", "latency_ns",
                               "flags", "subframes" };
    static const char* sff[] = { "index", "x", "y", "w", "h", "channel", "view", "onset", "onset_ns", "dur",
                                 "dur_ns" };
    mxArray *s = mxCreateStructMatrix(1, 1, 11, f), *list = mxCreateStructMatrix(1, (size_t)sf->n, 11, sff);
    int k;
    for (k = 0; k < sf->n; k++) {
        const ydpx_subframe* e = &sf->s[k];
        mxSetField(list, (size_t)k, "index", dx_d(k));
        mxSetField(list, (size_t)k, "x", dx_d(e->x));
        mxSetField(list, (size_t)k, "y", dx_d(e->y));
        mxSetField(list, (size_t)k, "w", dx_d(e->w));
        mxSetField(list, (size_t)k, "h", dx_d(e->h));
        mxSetField(list, (size_t)k, "channel", dx_d(e->channel));
        mxSetField(list, (size_t)k, "view", dx_d(e->view));
        mxSetField(list, (size_t)k, "onset", dx_d(e->onset_ns < 0 ? mxGetNaN() : dx_s(e->onset_ns)));
        mxSetField(list, (size_t)k, "onset_ns", dx_i64(e->onset_ns < 0 ? -1 : e->onset_ns));
        mxSetField(list, (size_t)k, "dur", dx_d(e->dur_ns < 0 ? mxGetNaN() : dx_s(e->dur_ns)));
        mxSetField(list, (size_t)k, "dur_ns", dx_i64(e->dur_ns < 0 ? -1 : e->dur_ns));
    }
    dx_set(s, "prog", dx_d(sf->prog));
    dx_set(s, "name", mxCreateString(ydpx_seq_name(sf->prog)));
    dx_set(s, "n", dx_d(sf->n));
    dx_set(s, "in_w", dx_d(sf->in_w));
    dx_set(s, "in_h", dx_d(sf->in_h));
    dx_set(s, "period", dx_d(dx_s(sf->period_ns)));
    dx_set(s, "period_ns", dx_i64(sf->period_ns));
    dx_set(s, "latency", dx_d(dx_s(sf->latency_ns)));
    dx_set(s, "latency_ns", dx_i64(sf->latency_ns));
    dx_set(s, "flags", dx_d(sf->flags));
    dx_set(s, "subframes", list);
    return s;
}

/* A record as a struct: kind, t, t_ns, seq, aux and the kind's fields. */
static mxArray* dx_record(const yrt_event* e) {
    const yrt_payload* u = &e->u;
    const char* kind = ydb_rec_name(e->source, e->kind);
    const char* f[16];
    mxArray* v[16];
    int n = 0, i;
    mxArray* s;
#define DX_F(name, val) do { f[n] = (name); v[n] = (val); n++; } while (0)
    DX_F("kind", mxCreateString(kind));
    DX_F("t", dx_d(dx_s(e->t_ns)));
    DX_F("t_ns", dx_i64(e->t_ns));
    DX_F("seq", dx_d(e->seq));
    DX_F("aux", dx_d(e->aux));
    if (e->source == YRT_SRC_DEVICE) {
        switch (e->kind) {
        case YDPX_REC_STATE:
            DX_F("old", dx_d(u->u32[0]));
            DX_F("new", dx_d(u->u32[1]));
            DX_F("new_name", mxCreateString(ydpx_state_name((int)u->u32[1])));
            DX_F("why", dx_d(u->u32[2]));
            DX_F("opens", dx_d(u->u32[3]));
            break;
        case YDPX_REC_GAP:
            DX_F("last_good", dx_d(dx_s(u->i64[0])));
            DX_F("back", dx_d(dx_s(u->i64[1])));
            break;
        case YDPX_REC_TEXT: {
            char text[41];
            memcpy(text, u->text, 40);
            text[40] = 0;
            DX_F("text", mxCreateString(text));
            break;
        }
        case YDPX_REC_OUT:
            DX_F("t_before", dx_d(dx_s(u->i64[0])));
            DX_F("t_after", dx_d(dx_s(u->i64[1])));
            DX_F("width", dx_d(dx_s(u->i64[2])));
            DX_F("deadline", dx_d(dx_s(u->i64[3])));
            DX_F("code", dx_d(u->u32[8]));
            DX_F("flags", dx_d(u->u16[18]));
            DX_F("out", dx_d(u->u16[19]));
            break;
        case YDPX_REC_IDENT:
            DX_F("model", dx_d(u->u32[0]));
            DX_F("firmware", dx_d(u->u32[2]));
            DX_F("ppx_firmware", dx_d(u->u32[4]));
            DX_F("has", dx_d(u->u32[5]));
            break;
        case YDPX_REC_CONFIG:
            DX_F("what", mxCreateString(ydb_cfg_name(u->u32[0])));
            DX_F("asked", dx_d(u->u32[1]));
            DX_F("got", dx_d(u->u32[2]));
            DX_F("result", dx_d(u->i32[3]));
            break;
        case YDPX_REC_MARK:
            DX_F("device_ns", pm_u64_out(u->u64[0]));
            DX_F("mapped", dx_d(u->i64[1] ? dx_s(u->i64[1]) : mxGetNaN()));
            DX_F("mapped_ns", dx_i64(u->i64[1] ? u->i64[1] : -1));
            DX_F("out_t_before", dx_d(dx_s(u->i64[2])));
            DX_F("code", dx_d(u->u32[6]));
            DX_F("flags", dx_d(u->u16[14]));
            DX_F("out", dx_d(u->u16[15]));
            break;
        default: break;
        }
    } else if (e->source == YRT_SRC_RT && e->kind == YRT_KIND_LOSS) {
        DX_F("lost", dx_d((double)u->u64[0]));
        DX_F("lost_total", dx_d((double)u->u64[1]));
    }
#undef DX_F
    s = mxCreateStructMatrix(1, 1, n, f);
    for (i = 0; i < n; i++) mxSetFieldByNumber(s, 0, i, v[i]);
    return s;
}

/* ---- encoders on MATLAB arrays (column-major, planes last) ------------------- */

/* 16-bit values of a uint16 array, or of a double/single array in 0..1
 * through ydpx_u16_from_unit(). Returns the values (mxMalloc'd when
 * converted) and their count. */
static const uint16_t* dx_u16_in(const mxArray* a, const char* what, size_t* n) {
    size_t i;
    uint16_t* out;
    *n = mxGetNumberOfElements(a);
    if (mxIsComplex(a)) pm_err("arg", "%s: real values", what);
    if (mxIsUint16(a)) return (const uint16_t*)mxGetData(a);
    if (!mxIsDouble(a) && !mxIsSingle(a)) pm_err("arg", "%s: uint16, or double/single in 0..1", what);
    out = (uint16_t*)mxMalloc((*n ? *n : 1) * sizeof *out);
    if (mxIsDouble(a)) {
        const double* p = mxGetPr(a);
        for (i = 0; i < *n; i++) out[i] = ydpx_u16_from_unit(p[i]);
    } else {
        const float* p = (const float*)mxGetData(a);
        for (i = 0; i < *n; i++) out[i] = ydpx_u16_from_unit(p[i]);
    }
    return out;
}

/* m16_encode: size(values) + 3 planes: R the high byte, G the low byte, B
 * the overlay. The header writes interleaved pixels; a small interleaved
 * scratch is spread into the planes. */
static mxArray* dx_m16_encode(const mxArray* va, const mxArray* oa) {
    size_t n, i, k, dims[8];
    mwSize nd = mxGetNumberOfDimensions(va);
    const mwSize* d = mxGetDimensions(va);
    const uint16_t* v = dx_u16_in(va, "values", &n);
    const uint8_t* ov = NULL;
    uint8_t rgb[3 * DX_CHUNK], *out;
    mxArray* r;
    if (oa) {
        size_t on;
        ov = pm_bytes_in(oa, "overlay", &on);
        if (on != n) pm_err("arg", "overlay: one uint8 per value (%zu)", n);
    }
    if (nd > 7) pm_err("arg", "values: at most 7 dimensions");
    for (i = 0; i < nd; i++) dims[i] = d[i];
    dims[nd] = 3;
    r = mxCreateNumericArray(nd + 1, dims, mxUINT8_CLASS, mxREAL);
    out = (uint8_t*)mxGetData(r);
    for (i = 0; i < n; i += DX_CHUNK) {
        size_t m = n - i < DX_CHUNK ? n - i : DX_CHUNK;
        ydpx_m16_encode(v + i, m, ov ? ov + i : NULL, rgb);
        for (k = 0; k < m; k++) {
            out[i + k] = rgb[3 * k];
            out[n + i + k] = rgb[3 * k + 1];
            out[2 * n + i + k] = rgb[3 * k + 2];
        }
    }
    return r;
}

/* m16_decode: [values uint16, overlay uint8] of an ... x 3 uint8 image. */
static void dx_m16_decode(const mxArray* a, mxArray** vals, mxArray** ovl) {
    mwSize nd = mxGetNumberOfDimensions(a);
    const mwSize* d = mxGetDimensions(a);
    size_t n, i, k, dims[8];
    const uint8_t* in;
    uint8_t rgb[3 * DX_CHUNK];
    uint16_t* vo;
    uint8_t* oo;
    if (!mxIsUint8(a) || nd < 2 || d[nd - 1] != 3 || nd > 8) pm_err("arg", "rgb: a uint8 array of ... x 3");
    for (i = 0; i + 1 < nd; i++) dims[i] = d[i];
    if (nd == 2) { dims[1] = 1; }   /* n x 3: n x 1 */
    n = mxGetNumberOfElements(a) / 3;
    in = (const uint8_t*)mxGetData(a);
    *vals = mxCreateNumericArray(nd == 2 ? 2 : nd - 1, dims, mxUINT16_CLASS, mxREAL);
    *ovl = mxCreateNumericArray(nd == 2 ? 2 : nd - 1, dims, mxUINT8_CLASS, mxREAL);
    vo = (uint16_t*)mxGetData(*vals);
    oo = (uint8_t*)mxGetData(*ovl);
    for (i = 0; i < n; i += DX_CHUNK) {
        size_t m = n - i < DX_CHUNK ? n - i : DX_CHUNK;
        for (k = 0; k < m; k++) {
            rgb[3 * k] = in[i + k];
            rgb[3 * k + 1] = in[n + i + k];
            rgb[3 * k + 2] = in[2 * n + i + k];
        }
        ydpx_m16_decode(rgb, m, vo + i, oo + i);
    }
}

/* c48_encode: an h x w x 3 image of 16-bit colors to h x 2w x 3 uint8; the
 * even column (1-based odd) the high bytes, the next the low bytes. */
static mxArray* dx_c48_encode(const mxArray* a) {
    mwSize nd = mxGetNumberOfDimensions(a);
    const mwSize* d = mxGetDimensions(a);
    size_t h, w, n, plane, oplane, c, r0, k, dims[3];
    const uint16_t* v;
    uint16_t col[3 * DX_CHUNK];
    uint8_t pix[6 * DX_CHUNK], *out;
    mxArray* res;
    if (nd != 3 || d[2] != 3) pm_err("arg", "rgb16: an h x w x 3 array");
    h = d[0];
    w = d[1];
    v = dx_u16_in(a, "rgb16", &n);
    dims[0] = h;
    dims[1] = 2 * w;
    dims[2] = 3;
    res = mxCreateNumericArray(3, dims, mxUINT8_CLASS, mxREAL);
    out = (uint8_t*)mxGetData(res);
    plane = h * w;
    oplane = h * 2 * w;
    for (c = 0; c < w; c++)
        for (r0 = 0; r0 < h; r0 += DX_CHUNK) {
            size_t m = h - r0 < DX_CHUNK ? h - r0 : DX_CHUNK;
            for (k = 0; k < m; k++) {
                size_t at = (r0 + k) + h * c;
                col[3 * k] = v[at];
                col[3 * k + 1] = v[plane + at];
                col[3 * k + 2] = v[2 * plane + at];
            }
            ydpx_c48_encode(col, m, pix);
            for (k = 0; k < m; k++) {
                size_t hi = (r0 + k) + h * (2 * c), lo = hi + h;
                out[hi] = pix[6 * k];
                out[oplane + hi] = pix[6 * k + 1];
                out[2 * oplane + hi] = pix[6 * k + 2];
                out[lo] = pix[6 * k + 3];
                out[oplane + lo] = pix[6 * k + 4];
                out[2 * oplane + lo] = pix[6 * k + 5];
            }
        }
    return res;
}

static mxArray* dx_c48_decode(const mxArray* a) {
    mwSize nd = mxGetNumberOfDimensions(a);
    const mwSize* d = mxGetDimensions(a);
    size_t h, w, plane, iplane, c, r0, k, dims[3];
    const uint8_t* in;
    uint8_t pix[6 * DX_CHUNK];
    uint16_t col[3 * DX_CHUNK], *out;
    mxArray* res;
    if (!mxIsUint8(a) || nd != 3 || d[2] != 3 || d[1] % 2) pm_err("arg", "rgb: a uint8 h x 2w x 3 array");
    h = d[0];
    w = d[1] / 2;
    dims[0] = h;
    dims[1] = w;
    dims[2] = 3;
    res = mxCreateNumericArray(3, dims, mxUINT16_CLASS, mxREAL);
    out = (uint16_t*)mxGetData(res);
    in = (const uint8_t*)mxGetData(a);
    plane = h * w;
    iplane = h * 2 * w;
    for (c = 0; c < w; c++)
        for (r0 = 0; r0 < h; r0 += DX_CHUNK) {
            size_t m = h - r0 < DX_CHUNK ? h - r0 : DX_CHUNK;
            for (k = 0; k < m; k++) {
                size_t hi = (r0 + k) + h * (2 * c), lo = hi + h;
                pix[6 * k] = in[hi];
                pix[6 * k + 1] = in[iplane + hi];
                pix[6 * k + 2] = in[2 * iplane + hi];
                pix[6 * k + 3] = in[lo];
                pix[6 * k + 4] = in[iplane + lo];
                pix[6 * k + 5] = in[2 * iplane + lo];
            }
            ydpx_c48_decode(pix, m, col);
            for (k = 0; k < m; k++) {
                size_t at = (r0 + k) + h * c;
                out[at] = col[3 * k];
                out[plane + at] = col[3 * k + 1];
                out[2 * plane + at] = col[3 * k + 2];
            }
        }
    return res;
}

/* ---- constants ------------------------------------------------------------ */

static mxArray* dx_constants(void) {
    static const struct { const char* name; double v; } c[] = {
        { "OK", YDPX_OK }, { "ERR_ARG", YDPX_ERR_ARG }, { "ERR_NOLIB", YDPX_ERR_NOLIB },
        { "ERR_SYMBOL", YDPX_ERR_SYMBOL }, { "ERR_STATE", YDPX_ERR_STATE }, { "ERR_DPX", YDPX_ERR_DPX },
        { "ERR_UNSUPPORTED", YDPX_ERR_UNSUPPORTED }, { "ERR_READBACK", YDPX_ERR_READBACK },
        { "CLOSED", YDPX_CLOSED }, { "OPENING", YDPX_OPENING }, { "RUNNING", YDPX_RUNNING }, { "LOST", YDPX_LOST },
        { "FAILED", YDPX_FAILED },
        { "WHY_START", YDPX_WHY_START }, { "WHY_IDENTIFIED", YDPX_WHY_IDENTIFIED },
        { "WHY_DISCONNECTED", YDPX_WHY_DISCONNECTED }, { "WHY_SILENT", YDPX_WHY_SILENT },
        { "WHY_WRONG_DEVICE", YDPX_WHY_WRONG_DEVICE }, { "WHY_STOP", YDPX_WHY_STOP },
        { "OUT_DEVICE_TIMED", YDPX_OUT_DEVICE_TIMED }, { "OUT_FAILED", YDPX_OUT_FAILED }, { "OUT_FLIP", YDPX_OUT_FLIP },
        { "OUT_REPLACED", YDPX_OUT_REPLACED }, { "OUT_PULSE", YDPX_OUT_PULSE }, { "OUT_VSYNC", YDPX_OUT_VSYNC },
        { "MODEL_DATAPIXX", YDPX_MODEL_DATAPIXX }, { "MODEL_DATAPIXX2", YDPX_MODEL_DATAPIXX2 },
        { "MODEL_DATAPIXX3", YDPX_MODEL_DATAPIXX3 }, { "MODEL_VIEWPIXX", YDPX_MODEL_VIEWPIXX },
        { "MODEL_PROPIXX_CTRL", YDPX_MODEL_PROPIXX_CTRL }, { "MODEL_PROPIXX", YDPX_MODEL_PROPIXX },
        { "MODEL_TRACKPIXX", YDPX_MODEL_TRACKPIXX }, { "MODEL_IOHUB", YDPX_MODEL_IOHUB },
        { "HAS_PROPIXX", YDPX_HAS_PROPIXX }, { "HAS_TRACKPIXX", YDPX_HAS_TRACKPIXX },
        { "FEAT_PIXEL", YDPX_FEAT_PIXEL }, { "FEAT_PIXEL_GB", YDPX_FEAT_PIXEL_GB }, { "FEAT_PIXEL_B", YDPX_FEAT_PIXEL_B },
        { "FEAT_PSYNC", YDPX_FEAT_PSYNC }, { "FEAT_VIDEO", YDPX_FEAT_VIDEO }, { "FEAT_SEQ", YDPX_FEAT_SEQ },
        { "FEAT_SERIAL", YDPX_FEAT_SERIAL }, { "FEAT_DIN_LOG", YDPX_FEAT_DIN_LOG },
        { "FEAT_DOUT_SCHED", YDPX_FEAT_DOUT_SCHED },
        { "PIXEL_OFF", YDPX_PIXEL_OFF }, { "PIXEL_RGB", YDPX_PIXEL_RGB }, { "PIXEL_GB", YDPX_PIXEL_GB },
        { "PIXEL_B", YDPX_PIXEL_B },
        { "VID_C24", YDPX_VID_C24 }, { "VID_L48", YDPX_VID_L48 }, { "VID_M16", YDPX_VID_M16 }, { "VID_C48", YDPX_VID_C48 },
        { "VID_L48D", YDPX_VID_L48D }, { "VID_M16D", YDPX_VID_M16D }, { "VID_C36D", YDPX_VID_C36D },
        { "VID_RB24", YDPX_VID_RB24 }, { "VID_RB3D", YDPX_VID_RB3D }, { "VID_M16G", YDPX_VID_M16G },
        { "SEQ_RGB", YDPX_SEQ_RGB }, { "SEQ_RB3D", YDPX_SEQ_RB3D }, { "SEQ_QUAD4X", YDPX_SEQ_QUAD4X },
        { "SEQ_RGB240", YDPX_SEQ_RGB240 }, { "SEQ_RGB180", YDPX_SEQ_RGB180 }, { "SEQ_QUAD12X", YDPX_SEQ_QUAD12X },
        { "SEQ_RGB_CAL_HBD", YDPX_SEQ_RGB_CAL_HBD }, { "SEQ_GREY3X", YDPX_SEQ_GREY3X },
        { "SEQ_GREY720", YDPX_SEQ_GREY720 }, { "SEQ_RGB2", YDPX_SEQ_RGB2 }, { "SEQ_CUSTOM", YDPX_SEQ_CUSTOM },
        { "MAX_SUBFRAMES", YDPX_MAX_SUBFRAMES },
        { "CH_RGB", YDPX_CH_RGB }, { "CH_R", YDPX_CH_R }, { "CH_G", YDPX_CH_G }, { "CH_B", YDPX_CH_B },
        { "VIEW_BOTH", YDPX_VIEW_BOTH }, { "VIEW_LEFT", YDPX_VIEW_LEFT }, { "VIEW_RIGHT", YDPX_VIEW_RIGHT },
        { "SF_EQUAL_SLOTS", YDPX_SF_EQUAL_SLOTS }, { "SF_DOC_120HZ", YDPX_SF_DOC_120HZ },
        { "SF_FLIP_X", YDPX_SF_FLIP_X }, { "SF_FLIP_Y", YDPX_SF_FLIP_Y }, { "SF_PARTIAL", YDPX_SF_PARTIAL },
        { "ORIENT_REAR", YDPX_ORIENT_REAR }, { "ORIENT_CEILING", YDPX_ORIENT_CEILING },
        { "KIND_BOX", YIN_KIND_BOX }, { "KIND_SYNC", YIN_KIND_SYNC }, { "PRESS", YIN_PRESS },
        { "RELEASE", YIN_RELEASE }, { "DEVTICKS", YIN_DEVTICKS }, { "TIER_UNKNOWN", YIN_TIER_UNKNOWN },
    };
    const char* names[128];
    size_t i, n = sizeof c / sizeof c[0];
    mxArray* s;
    for (i = 0; i < n; i++) names[i] = c[i].name;
    s = mxCreateStructMatrix(1, 1, (int)n, names);
    for (i = 0; i < n; i++) mxSetFieldByNumber(s, 0, (int)i, dx_d(c[i].v));
    return s;
}

/* ---- open ------------------------------------------------------------------ */

static void cmd_open(mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    static const char* const fields[] = { "role", "key", "device", "lib", "box_bits", "sync_bits", "active_low",
                                          "debounce", "no_din", "poll", "retry", "stall", "din_base", "din_bytes",
                                          "dout_base", "no_elevate", "queue", "records" };
    const mxArray *s, *v;
    ydpx_desc desc;
    ydpx_lib* L;
    dx_dev* d;
    uint32_t queue = DX_QUEUE_DEFAULT, records = DX_RECORDS_DEFAULT;
    int is_sim;
    pm_nargs(nrhs, 2, "h = ysp_dpx('open', struct('role', r, ...))");
    s = prhs[1];
    pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "open");
    memset(&desc, 0, sizeof desc);
    if (!(v = pm_field(s, "role"))) pm_err("arg", "open: role is required");
    desc.role = pm_string(v, "role");
    desc.key = (v = pm_field(s, "key")) ? pm_string(v, "key") : "dpx:";
    desc.device = (v = pm_field(s, "device")) ? dx_u32(v, "device", 0xFFFFFFFFu) : 1;
    if (!desc.device) pm_err("arg", "device: > 0 (each event's device field)");
    if (pm_field(s, "box_bits") || pm_field(s, "sync_bits") || pm_field(s, "active_low")) {
        desc.din_custom = true;
        if ((v = pm_field(s, "box_bits"))) desc.box_bits = dx_u32(v, "box_bits", 0xFFFF);
        if ((v = pm_field(s, "sync_bits"))) desc.sync_bits = dx_u32(v, "sync_bits", 0xFFFF);
        if ((v = pm_field(s, "active_low"))) desc.active_low = dx_u32(v, "active_low", 0xFFFF);
    }
    if ((v = pm_field(s, "debounce"))) desc.debounce = pm_bool(v, "debounce") != 0;
    if ((v = pm_field(s, "no_din"))) desc.no_din = pm_bool(v, "no_din") != 0;
    if ((v = pm_field(s, "no_elevate"))) desc.no_elevate = pm_bool(v, "no_elevate") != 0;
    if ((v = pm_field(s, "poll")) && !(desc.poll_ns = dx_seconds(v, "poll", DX_POS))) pm_err("arg", "poll: > 0");
    if ((v = pm_field(s, "retry")) && !(desc.retry_ns = dx_seconds(v, "retry", DX_POS))) pm_err("arg", "retry: > 0");
    if ((v = pm_field(s, "stall")) && !(desc.stall_ns = dx_seconds(v, "stall", DX_POS))) pm_err("arg", "stall: > 0");
    if ((v = pm_field(s, "din_base"))) desc.din_base = dx_u32(v, "din_base", 0xFFFFFFFFu);
    if ((v = pm_field(s, "din_bytes"))) desc.din_bytes = dx_u32(v, "din_bytes", 0xFFFFFFFFu);
    if ((v = pm_field(s, "dout_base"))) desc.dout_base = dx_u32(v, "dout_base", 0xFFFFFFFFu);
    if ((v = pm_field(s, "queue"))) {
        queue = dx_u32(v, "queue", DX_QUEUE_MAX);
        if (queue < 1) pm_err("arg", "queue: 1 to %u events", DX_QUEUE_MAX);
    }
    if ((v = pm_field(s, "records"))) {
        records = dx_u32(v, "records", DX_RECORDS_MAX);
        if (records == 1) pm_err("arg", "records: 0 (none), or 2 to %u", DX_RECORDS_MAX);
    }
    L = dx_lib(pm_field(s, "lib"), &is_sim);
    if (g_owner[is_sim])
        pm_err("state", "ysp_dpx: libdpx has one global state per process, and the handle '%s' is open on %s: "
               "close it first", g_owner[is_sim]->dev->role_buf, is_sim ? "the simulated system" : "libdpx");
    d = (dx_dev*)calloc(1, sizeof *d);
    if (!d) pm_err("memory", "out of memory");
    d->dev = (ydpx_dev*)calloc(1, sizeof(ydpx_dev));
    if (!d->dev || ydb_queue_init(&d->q, queue) < 0) { free(d->dev); free(d); pm_err("memory", "out of memory"); }
    if (records) {
        yrt_ring_desc rd;
        size_t n = 2;
        while (n < records) n <<= 1;
        d->ring_mem = malloc(YRT_RING_BYTES(n));
        rd.memory = d->ring_mem;
        rd.bytes = YRT_RING_BYTES(n);
        if (!d->ring_mem || !yrt_ring_open(&d->ring, &rd)) { dx_free(d); pm_err("memory", "the record ring"); }
        desc.ring = &d->ring;
    }
    desc.lib = L;
    desc.sink = ydb_sink;
    desc.sink_ctx = &d->q;
    d->lib = L;
    d->sim = is_sim;
    if (!ydpx_open(d->dev, &desc)) {
        char msg[240];
        snprintf(msg, sizeof msg, "%s", ydpx_error(d->dev));
        dx_free(d);
        pm_err("dpx", "%s", msg);
    }
    d->opened = 1;
    g_owner[is_sim] = d;
    plhs[0] = pm_handle_out(pm_register(d));
}

/* ---- the simulated system ------------------------------------------------------ */

static void cmd_sim_reset(int nrhs, const mxArray* prhs[]) {
    static const char* const fields[] = { "ppm", "write", "read", "jitter", "period", "models", "firmware", "serial",
                                          "accept_pixel", "accept_vid" };
    ydb_sim_opts o;
    const mxArray *s, *v;
    memset(&o, 0, sizeof o);
    if (nrhs >= 2 && !mxIsEmpty(prhs[1])) {
        s = prhs[1];
        pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "sim_reset");
        if ((v = pm_field(s, "ppm"))) {
            o.ppm = pm_finite(v, "ppm");
            if (o.ppm <= -1000 || o.ppm >= 1000) pm_err("arg", "ppm: -1000 to 1000");
        }
        if ((v = pm_field(s, "write"))) o.write_ns = dx_seconds(v, "write", 0);
        if ((v = pm_field(s, "read"))) o.read_ns = dx_seconds(v, "read", 0);
        if ((v = pm_field(s, "jitter"))) o.jitter_ns = dx_seconds(v, "jitter", 0);
        if (o.write_ns > YRT_MS(100) || o.read_ns > YRT_MS(100) || o.jitter_ns > YRT_MS(100))
            pm_err("arg", "write, read, jitter: at most 0.1 s");
        if ((v = pm_field(s, "period"))) o.period_ns = dx_period(v, "period");
        /* the fake adds k * period to its boot time; a video frame is far below 1 s */
        if (o.period_ns > YRT_S(1)) pm_err("arg", "period: at most 1 s");
        if ((v = pm_field(s, "models"))) {
            size_t i, n = mxIsCell(v) ? mxGetNumberOfElements(v) : 1;
            for (i = 0; i < n; i++) {
                int m = dx_enum(mxIsCell(v) ? mxGetCell(v, i) : v, ydb_model_names, "models");
                if (m < 1 || m > 8) pm_err("arg", "models: MODEL_* values");
                o.models |= 1u << m;
            }
        }
        if ((v = pm_field(s, "firmware"))) {
            /* a struct of model name -> revision */
            int i, nf;
            if (!mxIsStruct(v)) pm_err("arg", "firmware: a struct, model name -> revision");
            nf = mxGetNumberOfFields(v);
            for (i = 0; i < nf; i++) {
                int m;
                char err[400];
                if (ydb_parse(ydb_model_names, mxGetFieldNameByNumber(v, i), "firmware", &m, err, sizeof err) < 0)
                    pm_err("arg", "%s", err);
                if (m < 1 || m > 8) pm_err("arg", "firmware: MODEL_* names");
                o.fw[m] = dx_u32(mxGetFieldByNumber(v, 0, i), "firmware revision", 0xFFFF);
            }
        }
        if ((v = pm_field(s, "serial"))) {
            char* sn = pm_string(v, "serial");
            if (strlen(sn) >= sizeof o.serial) pm_err("arg", "serial: at most 63 bytes");
            snprintf(o.serial, sizeof o.serial, "%s", sn);
        }
        if ((v = pm_field(s, "accept_pixel"))) { o.accept_pixel = dx_u32(v, "accept_pixel", 7); o.set_accept_pixel = 1; }
        if ((v = pm_field(s, "accept_vid"))) { o.accept_vid = dx_u32(v, "accept_vid", 0xFFFFFFFFu); o.set_accept_vid = 1; }
    }
    if (g_owner[1]) pm_err("state", "ysp_dpx: the handle '%s' is open on the simulated system: close it first",
                           g_owner[1]->dev->role_buf);
    if (!ydb_sim_ready()) pm_err("nolib", "%s", ydpx_lib_error(&ydb_sim_lib));
    ydb_sim_reset(&o);
}

static void dx_sim_need(void) {
    if (!ydb_sim_lib.ready) pm_err("state", "ysp_dpx: no simulated system: call ysp_dpx('sim_reset') first");
}

static mxArray* dx_sim_dout(void) {
    static const char* f[] = { "device_ns", "t", "t_ns", "value", "scheduled" };
    ydpxfake* fk = ydpxfake_ctl();
    ydpxfake_edge e[YDPXFAKE_DOUT_LOG];
    int n, i;
    mxArray* s;
    ydb_sim_lock();
    n = fk->n_dout;
    memcpy(e, fk->dout, (size_t)n * sizeof e[0]);
    ydb_sim_unlock();
    s = mxCreateStructMatrix(1, (size_t)n, 5, f);
    for (i = 0; i < n; i++) {
        int64_t h = ydpxfake_host_of(e[i].device_ns);
        mxSetField(s, (size_t)i, "device_ns", pm_u64_out(e[i].device_ns));
        mxSetField(s, (size_t)i, "t", dx_d(dx_s(h)));
        mxSetField(s, (size_t)i, "t_ns", dx_i64(h));
        mxSetField(s, (size_t)i, "value", dx_d(e[i].value));
        mxSetField(s, (size_t)i, "scheduled", dx_tf(e[i].sched));
    }
    return s;
}

static mxArray* dx_sim_registers(void) {
    static const char* f[] = { "dout", "din", "pixel", "psync_line", "psync_single", "psync_blank", "vid", "seq",
                               "rear", "ceiling", "din_log", "din_dir", "din_out", "open", "present", "server",
                               "frozen", "clut_writes" };
    ydpxfake* fk = ydpxfake_ctl();
    double v[18];
    mxArray* s;
    int i;
    ydb_sim_lock();
    v[0] = fk->d_dout_value; v[1] = fk->din_value; v[2] = fk->d_pixel; v[3] = fk->d_psync_line;
    v[4] = fk->d_psync_single; v[5] = fk->d_psync_blank; v[6] = fk->d_vid; v[7] = fk->d_seq; v[8] = fk->d_rear;
    v[9] = fk->d_ceiling; v[10] = fk->din_log_events; v[11] = fk->d_din_dir; v[12] = fk->d_din_out;
    v[13] = fk->open; v[14] = fk->present; v[15] = fk->server; v[16] = fk->frozen; v[17] = fk->clut_writes;
    ydb_sim_unlock();
    s = mxCreateStructMatrix(1, 1, 18, f);
    for (i = 0; i < 18; i++) mxSetFieldByNumber(s, 0, i, dx_d(v[i]));
    return s;
}

/* ---- dispatch ---------------------------------------------------------------- */

void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    char* cmd;
    pm_destroy = dx_destroy;
    if (nrhs < 1 || !mxIsChar(prhs[0])) pm_err("usage", "first argument must be a command string");
    cmd = mxArrayToString(prhs[0]);

    /* ---- module ---- */
    if (strcmp(cmd, "version") == 0) {
        plhs[0] = mxCreateString(DX_BINDING_VERSION);
        if (nlhs > 1) plhs[1] = mxCreateString(YDPX_VERSION_STRING);
        return;
    }
    if (strcmp(cmd, "now") == 0) { plhs[0] = dx_d((double)yrt_now_ns() / 1e9); return; }
    if (strcmp(cmd, "constants") == 0) { plhs[0] = dx_constants(); return; }
    if (strcmp(cmd, "strerror") == 0) {
        pm_nargs(nrhs, 2, "s = ysp_dpx('strerror', code)");
        plhs[0] = mxCreateString(ydpx_strerror(pm_int(prhs[1], "code")));
        return;
    }
    if (strcmp(cmd, "seq_name") == 0 || strcmp(cmd, "seq_min_rev") == 0) {
        int prog;
        pm_nargs(nrhs, 2, "ysp_dpx('seq_name', prog)");
        prog = dx_enum(prhs[1], ydb_seq_names, "program");
        plhs[0] = cmd[4] == 'n' ? mxCreateString(ydpx_seq_name(prog)) : dx_d(ydpx_seq_min_rev(prog));
        return;
    }
    if (strcmp(cmd, "lib_info") == 0) {
        static const char* f[] = { "loaded", "path", "shared", "open", "sim_open" };
        plhs[0] = mxCreateStructMatrix(1, 1, 5, f);
        dx_set(plhs[0], "loaded", dx_tf(g_real.ready));
        dx_set(plhs[0], "path", mxCreateString(g_real.ready ? g_real.path : ""));
        dx_set(plhs[0], "shared", dx_tf(g_real_shared));
        dx_set(plhs[0], "open", dx_tf(g_owner[0] != NULL));
        dx_set(plhs[0], "sim_open", dx_tf(g_owner[1] != NULL));
        return;
    }
    if (strcmp(cmd, "devices") == 0) {
        /* [list, why] = ysp_dpx('devices'[, lib]): why says why the list is empty */
        ydpx_ident ids[8];
        char err[160];
        int is_sim, n, i;
        ydpx_lib* L = dx_lib(nrhs >= 2 && !mxIsEmpty(prhs[1]) ? prhs[1] : NULL, &is_sim);
        static const char* f[] = { "model", "model_name", "devsel", "part", "firmware", "ram_bytes", "ppx_firmware",
                                   "has", "has_propixx", "has_trackpixx", "serial" };
        if (g_owner[is_sim])
            pm_err("state", "ysp_dpx: devices: the handle '%s' is open on this libdpx; use 'identity'",
                   g_owner[is_sim]->dev->role_buf);
        err[0] = 0;
        n = ydpx_list(L, ids, 8, err);
        if (n < 0) pm_err(dx_code_id(n), "%s", err);
        plhs[0] = mxCreateStructMatrix(1, (size_t)n, 11, f);
        for (i = 0; i < n; i++) {
            mxArray* one = dx_ident(&ids[i]);
            int k;
            for (k = 0; k < 11; k++) mxSetFieldByNumber(plhs[0], (size_t)i, k, mxDuplicateArray(mxGetFieldByNumber(one, 0, k)));
            mxDestroyArray(one);
        }
        if (nlhs > 1) plhs[1] = mxCreateString(n ? "" : err);
        return;
    }
    if (strcmp(cmd, "subframes") == 0) {
        /* sf = ysp_dpx('subframes', prog, w, h, period[, orient]) */
        ydpx_subframes sf;
        int prog, rc;
        unsigned orient = 0;
        pm_nargs(nrhs, 5, "sf = ysp_dpx('subframes', prog, w, h, period[, orient])");
        prog = dx_enum(prhs[1], ydb_seq_names, "program");
        if (nrhs >= 6) orient = dx_u32(prhs[5], "orient", 3);
        rc = ydpx_subframes_get(prog, pm_int(prhs[2], "w"), pm_int(prhs[3], "h"), dx_period(prhs[4], "period"),
                                orient, &sf);
        if (rc == YDPX_ERR_UNSUPPORTED)
            pm_err("unsupported", "ysp_dpx: subframes: VPixx does not document the layout of %s", ydpx_seq_name(prog));
        if (rc < 0) pm_err("arg", "ysp_dpx: subframes: a size > 0 and even w and h for a quadrant program");
        plhs[0] = dx_subframes(&sf);
        return;
    }
    if (strcmp(cmd, "m16_encode") == 0) {
        pm_nargs(nrhs, 2, "rgb = ysp_dpx('m16_encode', values[, overlay])");
        plhs[0] = dx_m16_encode(prhs[1], nrhs >= 3 && !mxIsEmpty(prhs[2]) ? prhs[2] : NULL);
        return;
    }
    if (strcmp(cmd, "m16_decode") == 0) {
        mxArray *vals, *ovl;
        pm_nargs(nrhs, 2, "[values, overlay] = ysp_dpx('m16_decode', rgb)");
        dx_m16_decode(prhs[1], &vals, &ovl);
        plhs[0] = vals;
        if (nlhs > 1) plhs[1] = ovl;
        else mxDestroyArray(ovl);
        return;
    }
    if (strcmp(cmd, "c48_encode") == 0) {
        pm_nargs(nrhs, 2, "rgb = ysp_dpx('c48_encode', rgb16)");
        plhs[0] = dx_c48_encode(prhs[1]);
        return;
    }
    if (strcmp(cmd, "c48_decode") == 0) {
        pm_nargs(nrhs, 2, "rgb16 = ysp_dpx('c48_decode', rgb)");
        plhs[0] = dx_c48_decode(prhs[1]);
        return;
    }
    if (strcmp(cmd, "u16_from_unit") == 0) {
        pm_nargs(nrhs, 2, "v = ysp_dpx('u16_from_unit', x)");
        plhs[0] = dx_d(ydpx_u16_from_unit(pm_scalar(prhs[1], "x")));
        return;
    }
    if (strcmp(cmd, "cap") == 0 || strcmp(cmd, "caps") == 0) {
        /* [answer, why] = ysp_dpx('cap', h_or_identity, feature); s = ysp_dpx('caps', h_or_identity) */
        ydpx_ident id;
        pm_nargs(nrhs, 2, "ysp_dpx('cap', h_or_identity, feature)");
        dx_ident_in(prhs[1], &id);
        if (cmd[3] == 's') { plhs[0] = dx_caps(&id); return; }
        pm_nargs(nrhs, 3, "[answer, why] = ysp_dpx('cap', h_or_identity, feature)");
        {
            const char* why = NULL;
            int c = ydpx_cap(&id, dx_feat(prhs[2]), &why);
            plhs[0] = mxCreateString(ydb_cap_name(c));
            if (nlhs > 1) plhs[1] = mxCreateString(why ? why : "");
        }
        return;
    }
    if (strcmp(cmd, "open") == 0) { cmd_open(plhs, nrhs, prhs); return; }

    /* ---- the simulated system ---- */
    if (strcmp(cmd, "sim_reset") == 0) { cmd_sim_reset(nrhs, prhs); return; }
    if (strncmp(cmd, "sim_", 4) == 0) {
        ydpxfake* fk = ydpxfake_ctl();
        dx_sim_need();
        if (strcmp(cmd, "sim_din") == 0) {
            uint32_t datum;
            int64_t t;
            pm_nargs(nrhs, 2, "ysp_dpx('sim_din', datum[, t])");
            datum = dx_u32(prhs[1], "datum", 0xFFFFFF);
            t = nrhs >= 3 && !mxIsEmpty(prhs[2]) ? dx_seconds(prhs[2], "t", 0) : yrt_now_ns();
            ydb_sim_lock();
            ydpxfake_din_at(t, datum);
            ydb_sim_unlock();
            return;
        }
        if (strcmp(cmd, "sim_unplug") == 0 || strcmp(cmd, "sim_replug") == 0) {
            ydb_sim_lock();
            fk->present = cmd[4] == 'r';
            ydb_sim_unlock();
            return;
        }
        if (strcmp(cmd, "sim_server") == 0 || strcmp(cmd, "sim_frozen") == 0) {
            int on;
            pm_nargs(nrhs, 2, "ysp_dpx('sim_server', tf)");
            on = pm_bool(prhs[1], "tf");
            ydb_sim_lock();
            if (cmd[4] == 's') fk->server = on;
            else {
                if (on && !fk->frozen) fk->frozen_ns = ydpxfake_device_ns(yrt_now_ns());
                fk->frozen = on;
            }
            ydb_sim_unlock();
            return;
        }
        if (strcmp(cmd, "sim_accept") == 0) {
            /* ysp_dpx('sim_accept', pixel, vid): [] keeps a value */
            uint32_t p = 0, vm = 0;
            int sp = nrhs >= 2 && !mxIsEmpty(prhs[1]), sv = nrhs >= 3 && !mxIsEmpty(prhs[2]);
            if (sp) p = dx_u32(prhs[1], "pixel", 7);
            if (sv) vm = dx_u32(prhs[2], "vid", 0xFFFFFFFFu);
            ydb_sim_lock();
            if (sp) fk->accept_pixel = p;
            if (sv) fk->accept_vid = vm;
            ydb_sim_unlock();
            return;
        }
        if (strcmp(cmd, "sim_dout") == 0) { plhs[0] = dx_sim_dout(); return; }
        if (strcmp(cmd, "sim_registers") == 0) { plhs[0] = dx_sim_registers(); return; }
        if (strcmp(cmd, "sim_clut") == 0) {
            /* 256 x 3, one row per entry */
            uint16_t c[768];
            int k;
            ydb_sim_lock();
            memcpy(c, fk->clut, sizeof c);
            ydb_sim_unlock();
            plhs[0] = mxCreateDoubleMatrix(256, 3, mxREAL);
            for (k = 0; k < 768; k++) mxGetPr(plhs[0])[(k / 3) + 256 * (k % 3)] = c[k];
            return;
        }
        if (strcmp(cmd, "sim_device_ns") == 0) {
            int64_t t = nrhs >= 2 && !mxIsEmpty(prhs[1]) ? dx_seconds(prhs[1], "t", 0) : yrt_now_ns();
            uint64_t dn;
            ydb_sim_lock();
            dn = ydpxfake_device_ns(t);
            ydb_sim_unlock();
            plhs[0] = pm_u64_out(dn);
            return;
        }
        pm_err("usage", "unknown command '%s'", cmd);
    }

    pm_nargs(nrhs, 2, "ysp_dpx(command, handle, ...)");

    /* ---- a handle ---- */
    if (strcmp(cmd, "close") == 0) {
        dx_dev* d = dx_get(prhs[1]);
        pm_unregister(d);
        dx_free(d);
        return;
    }
    if (strcmp(cmd, "poll") == 0 || strcmp(cmd, "wait") == 0) {
        dx_dev* d = dx_get(prhs[1]);
        uint64_t max = 0;
        int ai = 2;
        if (cmd[0] == 'w') {
            int64_t timeout, end;
            int closed = 0;
            pm_nargs(nrhs, 3, "ev = ysp_dpx('wait', h, timeout[, max])");
            timeout = dx_seconds(prhs[2], "timeout", DX_INF);
            end = timeout == INT64_MAX ? INT64_MAX : yrt_now_ns() + timeout;
            ai = 3;
            while (!ydb_queue_pending(&d->q) && !closed) {
                int64_t left = end == INT64_MAX ? YRT_MS(50) : end - yrt_now_ns();
                if (left <= 0) break;
                ydb_queue_wait(&d->q, left > YRT_MS(50) ? YRT_MS(50) : left, &closed);
            }
        }
        if (nrhs > ai && !mxIsEmpty(prhs[ai])) max = dx_u32(prhs[ai], "max", 0xFFFFFFFFu);
        plhs[0] = dx_take(d, max);
        return;
    }
    if (strcmp(cmd, "pending") == 0) { plhs[0] = dx_d((double)ydb_queue_pending(&dx_get(prhs[1])->q)); return; }
    if (strcmp(cmd, "clear") == 0) { plhs[0] = dx_d((double)ydb_queue_clear(&dx_get(prhs[1])->q)); return; }
    if (strcmp(cmd, "set") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        uint32_t value, mask = 0xFFFFFF;
        pm_nargs(nrhs, 3, "ysp_dpx('set', h, value[, mask])");
        value = dx_u32(prhs[2], "value", 0xFFFFFF);
        if (nrhs >= 4 && !mxIsEmpty(prhs[3])) mask = dx_u32(prhs[3], "mask", 0xFFFFFF);
        dx_out_done("set", ydpx_out_set(d->dev, value, mask));
        return;
    }
    if (strcmp(cmd, "pulse") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        uint32_t code;
        int64_t width;
        pm_nargs(nrhs, 4, "ysp_dpx('pulse', h, code, width)");
        code = dx_u32(prhs[2], "code", 0xFFFF);
        width = dx_seconds(prhs[3], "width", DX_POS);
        if (width < 100 || width > (int64_t)UINT32_MAX) pm_err("arg", "width: 100 ns to 4.29 s (the DOUT schedule)");
        dx_out_done("pulse", ydpx_out_pulse(d->dev, code, width));
        return;
    }
    if (strcmp(cmd, "vsync") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        uint32_t code;
        int64_t width = 0, deadline = 0;
        pm_nargs(nrhs, 3, "ysp_dpx('vsync', h, code[, width[, deadline]])");
        if (nrhs >= 4 && !mxIsEmpty(prhs[3])) width = dx_seconds(prhs[3], "width", DX_POS);
        code = dx_u32(prhs[2], "code", width ? 0xFFFF : 0xFFFFFF);
        if (width && (width < 100 || width > (int64_t)UINT32_MAX))
            pm_err("arg", "width: 0 (a set of all 24 bits), or 100 ns to 4.29 s (a pulse on 15:0)");
        if (nrhs >= 5 && !mxIsEmpty(prhs[4])) deadline = dx_seconds(prhs[4], "deadline", 0);
        dx_out_done("vsync", ydpx_out_vsync(d->dev, code, width, deadline));
        return;
    }
    if (strcmp(cmd, "pixel_mode") == 0 || strcmp(cmd, "vid_mode") == 0 || strcmp(cmd, "seq_set") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        int x, rc;
        pm_nargs(nrhs, 3, "ysp_dpx(command, h, value)");
        if (cmd[0] == 'p') { x = dx_enum(prhs[2], ydb_pixel_names, "pixel mode"); rc = ydpx_pixel_mode(d->dev, x); }
        else if (cmd[0] == 'v') { x = dx_enum(prhs[2], ydb_vid_names, "video mode"); rc = ydpx_vid_mode(d->dev, x); }
        else { x = dx_enum(prhs[2], ydb_seq_names, "program"); rc = ydpx_seq_set(d->dev, x); }
        dx_cfg_done(d, rc, cmd);
        return;
    }
    if (strcmp(cmd, "psync") == 0) {
        /* ysp_dpx('psync', h, line[, single_line[, blank_line]]) */
        dx_dev* d = dx_open_dev(prhs[1]);
        int line;
        unsigned fl = 0;
        pm_nargs(nrhs, 3, "ysp_dpx('psync', h, line[, single_line[, blank_line]])");
        line = pm_int(prhs[2], "line");
        if (line < 0 || line > 0xFFFF) pm_err("arg", "line: 0 to 65535");
        if (nrhs >= 4 && pm_bool(prhs[3], "single_line")) fl |= YDPX_PSYNC_SINGLE_LINE;
        if (nrhs >= 5 && pm_bool(prhs[4], "blank_line")) fl |= YDPX_PSYNC_BLANK_LINE;
        dx_cfg_done(d, ydpx_psync(d->dev, line, fl), "psync");
        return;
    }
    if (strcmp(cmd, "din_drive") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        pm_nargs(nrhs, 4, "ysp_dpx('din_drive', h, dir, value)");
        dx_cfg_done(d, ydpx_din_drive(d->dev, dx_u32(prhs[2], "dir", 0xFFFFFF), dx_u32(prhs[3], "value", 0xFFFFFF)),
                    "din_drive");
        return;
    }
    if (strcmp(cmd, "vid_clut") == 0) {
        /* 256 x 3 (a row per entry) or 768 values R0 G0 B0 R1 ...; 0..65535, or uint16 */
        dx_dev* d = dx_open_dev(prhs[1]);
        uint16_t clut[768];
        double tmp[768];
        size_t k;
        pm_nargs(nrhs, 3, "ysp_dpx('vid_clut', h, clut)");
        if (mxGetNumberOfElements(prhs[2]) != 768) pm_err("arg", "clut: 256 x 3, or 768 values");
        pm_vector(prhs[2], "clut", tmp, 768);
        for (k = 0; k < 768; k++) {
            /* a 256 x 3 matrix is column-major: entry k / 3, channel k % 3 */
            double x = (mxGetM(prhs[2]) == 256 && mxGetN(prhs[2]) == 3) ? tmp[(k / 3) + 256 * (k % 3)] : tmp[k];
            if (!(x >= 0 && x <= 65535 && x == floor(x))) pm_err("arg", "clut: integers 0 to 65535");
            clut[k] = (uint16_t)x;
        }
        dx_cfg_done(d, ydpx_vid_clut(d->dev, clut), "vid_clut");
        return;
    }
    if (strcmp(cmd, "seq_get") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        int rc = ydpx_seq_get(d->dev);
        dx_cfg_done(d, rc, "seq_get");
        plhs[0] = dx_d(rc);
        return;
    }
    if (strcmp(cmd, "orient") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        unsigned fl = 0;
        if (nrhs >= 3 && pm_bool(prhs[2], "rear")) fl |= YDPX_ORIENT_REAR;
        if (nrhs >= 4 && pm_bool(prhs[3], "ceiling")) fl |= YDPX_ORIENT_CEILING;
        dx_cfg_done(d, ydpx_ppx_orient(d->dev, fl), "orient");
        return;
    }
    if (strcmp(cmd, "video") == 0) {
        dx_dev* d = dx_open_dev(prhs[1]);
        ydpx_video_info v;
        dx_cfg_done(d, ydpx_video(d->dev, &v), "video");
        plhs[0] = dx_video(&v);
        return;
    }
    if (strcmp(cmd, "identity") == 0) {
        dx_dev* d = dx_get(prhs[1]);
        ydpx_ident id = d->dev->id;
        if (d->opened) ydpx_identity(d->dev, &id);
        plhs[0] = dx_ident(&id);
        return;
    }
    if (strcmp(cmd, "map") == 0) {
        /* [t, t_ns] = ysp_dpx('map', h, device_ns): NaN and int64(-1) before the fit has a map */
        dx_dev* d = dx_open_dev(prhs[1]);
        int64_t t;
        pm_nargs(nrhs, 3, "[t, t_ns] = ysp_dpx('map', h, device_ns)");
        t = ydpx_map(d->dev, pm_u64(prhs[2], "device_ns"));
        plhs[0] = dx_d(t ? dx_s(t) : mxGetNaN());
        if (nlhs > 1) plhs[1] = dx_i64(t ? t : -1);
        return;
    }
    if (strcmp(cmd, "stats") == 0) { plhs[0] = dx_stats(dx_get(prhs[1])); return; }
    if (strcmp(cmd, "state") == 0) {
        dx_dev* d = dx_get(prhs[1]);
        int st = d->opened ? ydpx_state(d->dev) : YDPX_CLOSED;
        plhs[0] = dx_d(st);
        if (nlhs > 1) plhs[1] = mxCreateString(ydpx_state_name(st));
        return;
    }
    if (strcmp(cmd, "error") == 0) { plhs[0] = mxCreateString(ydpx_error(dx_get(prhs[1])->dev)); return; }
    if (strcmp(cmd, "source") == 0) {
        static const char* f[] = { "kind", "tier", "partial", "device", "lo", "hi", "note" };
        yin_source src = ydpx_source(dx_get(prhs[1])->dev, YIN_KIND_BOX);
        plhs[0] = mxCreateStructMatrix(1, 1, 7, f);
        dx_set(plhs[0], "kind", dx_d(src.kind));
        dx_set(plhs[0], "tier", dx_d(src.tier));
        dx_set(plhs[0], "partial", dx_d(src.partial));
        dx_set(plhs[0], "device", dx_d(src.device));
        dx_set(plhs[0], "lo", dx_d(dx_s(src.lo_ns)));
        dx_set(plhs[0], "hi", dx_d(dx_s(src.hi_ns)));
        dx_set(plhs[0], "note", mxCreateString(src.note ? src.note : ""));
        return;
    }
    if (strcmp(cmd, "info") == 0) {
        static const char* f[] = { "role", "key", "device", "lib", "simulated", "box_bits", "sync_bits", "active_low",
                                   "poll", "is_open" };
        dx_dev* d = dx_get(prhs[1]);
        plhs[0] = mxCreateStructMatrix(1, 1, 10, f);
        dx_set(plhs[0], "role", mxCreateString(d->dev->role_buf));
        dx_set(plhs[0], "key", mxCreateString(d->dev->key_buf));
        dx_set(plhs[0], "device", dx_d(d->dev->d.device));
        dx_set(plhs[0], "lib", mxCreateString(d->lib->path));
        dx_set(plhs[0], "simulated", dx_tf(d->sim));
        dx_set(plhs[0], "box_bits", dx_d(d->dev->d.box_bits));
        dx_set(plhs[0], "sync_bits", dx_d(d->dev->d.sync_bits));
        dx_set(plhs[0], "active_low", dx_d(d->dev->d.active_low));
        dx_set(plhs[0], "poll", dx_d(dx_s(d->dev->d.poll_ns)));
        dx_set(plhs[0], "is_open", dx_tf(d->opened));
        return;
    }
    if (strcmp(cmd, "records") == 0) {
        /* recs = ysp_dpx('records', h[, max]): a 1 x N cell of structs (the kinds differ in fields) */
        dx_dev* d = dx_get(prhs[1]);
        uint32_t max = nrhs >= 3 && !mxIsEmpty(prhs[2]) ? dx_u32(prhs[2], "max", 0xFFFFFFFFu) : 0;
        yrt_event buf[64];
        mxArray** items = NULL;
        size_t n = 0, cap = 0, i;
        if (d->ring_mem)
            for (;;) {
                int want = 64, got, k;
                if (max && max - n < (size_t)want) want = (int)(max - n);
                if (want <= 0) break;
                got = yrt_ring_drain(&d->ring, buf, want);
                if (got <= 0) break;
                if (n + (size_t)got > cap) {
                    cap = cap ? 2 * cap : 256;
                    while (cap < n + (size_t)got) cap *= 2;
                    items = (mxArray**)mxRealloc(items, cap * sizeof *items);
                }
                for (k = 0; k < got; k++) items[n++] = dx_record(&buf[k]);
            }
        plhs[0] = mxCreateCellMatrix(1, n);
        for (i = 0; i < n; i++) mxSetCell(plhs[0], i, items[i]);
        return;
    }
    pm_err("usage", "unknown command '%s'", cmd);
}
