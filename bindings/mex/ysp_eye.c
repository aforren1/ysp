/* ysp_eye.c - MATLAB/Octave MEX binding for ysp/eye.h (builds to ysp_eye.<mexext>)
 *
 * Command dispatch: the first argument is a command string; 'open' returns
 * a uint64 counter handle, never reused.
 *
 *     h = ysp_eye('open', struct('backend', 'eyelink', 'screen', [1920 1080]));
 *     if ~ysp_eye('wait_running', h, 10), error(ysp_eye('error', h)); end
 *     ysp_eye('file_open', h, 'S01.edf'); ysp_eye('record_start', h);
 *     g = ysp_eye('newest_row', h);     % [t xl yl xr yr pl pr ql qr ppdx ppdy seq flags unc], [] for none
 *     n = ysp_eye('mark', h, 'TARGET_ON', onset);   % seconds on ysp_eye('now')
 *     S = ysp_eye('samples', h);        % every sample since the last call, as columns
 *     ev = ysp_eye('events', h);        % fixations, saccades, blinks (the shared event layout)
 *     ysp_eye('record_stop', h); ysp_eye('file_close', h);
 *     ysp_eye('file_receive', h, '', 'data/S01.edf'); ysp_eye('close', h);
 *
 * The mouse emulation (backend 'mouse', no tracker): the knobs in a struct,
 * the gaze from the caller:
 *
 *     h = ysp_eye('open', struct('backend', 'mouse', 'screen', [1920 1080], ...
 *                                'mouse', struct('offset_x', 30, 'noise_px', 2)));
 *     ysp_eye('mouse_feed', h, x, y);             % display px, now
 *     ysp_eye('mouse_feed', h, x, y, t, 'blink'); % at t; 'lost': out of view
 *
 * Every time is seconds as a double; the C API takes int64 ns, rounded to
 * the nearest ns here; t_ns and dev_ns are int64. The reader thread never
 * calls into MATLAB or Octave: events wait in a C ring
 * (../python/ysp_eye/ysp_eye_bind.h, shared with the Python binding), the
 * samples in the header's stream ring, the newest sample in its lock-free
 * slot. A MEX call owns the interpreter, so a wait (wait_running, wait,
 * command, record, file) cannot be interrupted with Ctrl+C: give a finite
 * timeout and loop. Every open handle is closed when the MEX file is
 * cleared (clear ysp_eye, clear mex, the exit): the reader stops a
 * recording and closes the tracker's file and the link.
 *
 * Build with build.m (it adds tests/adapt/ for the fake libeyelink_core
 * that 'open' with fake = true uses).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
/* ysp/eye.h's implementation first: it includes winsock2.h before
 * windows.h, which mex.h may pull in. */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#define PM_MOD "ysp_eye"
#include "ysp_mex_util.h"
#include "../python/ysp_eye/ysp_eye_bind.h"

/* The binding's own version; the second output of 'version' is the header's. */
#define EM_BINDING_VERSION "1.1.0"   /* 1.1.0: info.serial, open fields serial and mouse, 'mouse_feed' (ysp/eye.h v0.2.0) */

typedef struct em_eye {
    yeb_eye b;
    int     opened;
} em_eye;

static int em_fake_users = 0;
static int em_fake_ready = 0;

static void em_fake_init(void) {
    if (!em_fake_ready) { yeb_fake_reset(); em_fake_ready = 1; }
}

static void em_close(em_eye* t) {
    if (!t->opened) return;
    yeb_close(&t->b);
    if (t->b.fake) em_fake_users--;
    t->opened = 0;
}

/* The handle table's destroy: 'close', and every handle at clear and exit. */
static void em_destroy(void* p) {
    em_eye* t = (em_eye*)p;
    em_close(t);
    yeb_free(&t->b);
    free(t);
}

static em_eye* em_get(const mxArray* a) { return (em_eye*)pm_lookup(a); }

static em_eye* em_open_get(const mxArray* a) {
    em_eye* t = em_get(a);
    if (!t->opened) pm_err("closed", "the tracker is closed");
    return t;
}

/* ---- arguments ---------------------------------------------------------- */

#define EM_INF 1
#define EM_POS 2

static int64_t em_seconds(const mxArray* a, const char* what, int flags) {
    double s = pm_scalar(a, what), whole;
    int64_t ns;
    if (!(s >= 0)) pm_err("arg", "%s: seconds, >= 0 (not NaN)", what);
    if (s == HUGE_VAL) {
        if (flags & EM_INF) return INT64_MAX;
        pm_err("arg", "%s: seconds, finite", what);
    }
    if (s >= 9223372036.0) pm_err("arg", "%s: seconds, < 9223372036 (int64 ns)", what);
    whole = floor(s);
    ns = (int64_t)whole * 1000000000 + (int64_t)llround((s - whole) * 1e9);
    if (ns == 0 && s > 0 && (flags & EM_POS)) ns = 1;
    return ns;
}

static double em_s(int64_t ns) { return ns == INT64_MAX ? HUGE_VAL : (double)ns / 1e9; }

static uint32_t em_u32(const mxArray* a, const char* what) {
    double d = pm_scalar(a, what);
    if (!(d >= 0) || d != floor(d) || d > 4294967295.0) pm_err("arg", "%s: an integer, 0 to 2^32 - 1", what);
    return (uint32_t)d;
}

static mxArray* em_d(double v) { return mxCreateDoubleScalar(v); }

/* A path as UTF-8, mxMalloc'd for this call. Octave keeps char as UTF-8
 * bytes and has no mxArrayToUTF8String() (Octave 7.3 does not export it). */
static char* em_utf8(const mxArray* a) {
#ifdef HAVE_OCTAVE
    return mxArrayToString(a);
#else
    return mxArrayToUTF8String(a);
#endif
}

static mxArray* em_i64(int64_t v) {
    mxArray* a = mxCreateNumericMatrix(1, 1, mxINT64_CLASS, mxREAL);
    *(int64_t*)mxGetData(a) = v;
    return a;
}

static void em_set(mxArray* s, const char* name, mxArray* v) { mxSetField(s, 0, name, v); }

/* A result code to an error id: arg, state, tracker, timeout, na, full, busy. */
static void em_fail(em_eye* t, const char* what, int rc) {
    const char* id = rc == YEYE_ERR_ARG ? "arg" : rc == YEYE_ERR_STATE ? "state" : rc == YEYE_ERR_TRACKER ? "tracker"
                   : rc == YEYE_ERR_TIMEOUT ? "timeout" : rc == YEYE_ERR_NA ? "na" : rc == YEYE_ERR_FULL ? "full"
                   : rc == YEYE_ERR_BUSY ? "busy" : "error";
    if (t && t->b.e && (rc == YEYE_ERR_TRACKER || rc == YEYE_ERR_TIMEOUT || rc == YEYE_ERR_BUSY ||
                        rc == YEYE_ERR_STATE || rc == YEYE_ERR_ARG))
        pm_err(id, "%s: %s", what, yeye_error(t->b.e));
    pm_err(id, "%s: ysp_eye: %s", what, yeye_strerror(rc));
}

static int em_choice(const mxArray* a, const char* what, const char* const* names, const int* values, int n) {
    int i;
    if (mxIsChar(a)) {
        char* s = pm_string(a, what);
        for (i = 0; i < n; i++)
            if (pm_lower_eq(s, names[i])) return values[i];
        pm_err("arg", "%s: unknown name '%s'", what, s);
    }
    i = pm_int(a, what);
    {
        int k;
        for (k = 0; k < n; k++)
            if (values[k] == i) return i;
    }
    pm_err("arg", "%s: %d is not a valid value", what, i);
    return 0;
}

/* ---- results -------------------------------------------------------------- */

static const char* const em_sample_fields[] = { "t", "t_ns", "dev_ns", "x", "y", "pupil", "q", "ppd", "seq",
                                                "flags", "unc" };
#define EM_NSF 11

/* One sample as a struct, or the samples as columns: x, y, pupil, q are
 * n x 2 ([left right], the C index + 1), ppd n x 2 ([x y]). */
static mxArray* em_samples(const yeye_sample* s, size_t n) {
    mxArray* o = mxCreateStructMatrix(1, 1, EM_NSF, (const char**)em_sample_fields);
    mxArray* t = mxCreateDoubleMatrix(n, 1, mxREAL);
    mxArray* tn = mxCreateNumericMatrix(n, 1, mxINT64_CLASS, mxREAL);
    mxArray* dn = mxCreateNumericMatrix(n, 1, mxINT64_CLASS, mxREAL);
    mxArray* x = mxCreateDoubleMatrix(n, 2, mxREAL);
    mxArray* y = mxCreateDoubleMatrix(n, 2, mxREAL);
    mxArray* p = mxCreateDoubleMatrix(n, 2, mxREAL);
    mxArray* q = mxCreateDoubleMatrix(n, 2, mxREAL);
    mxArray* ppd = mxCreateDoubleMatrix(n, 2, mxREAL);
    mxArray* seq = mxCreateDoubleMatrix(n, 1, mxREAL);
    mxArray* fl = mxCreateDoubleMatrix(n, 1, mxREAL);
    mxArray* unc = mxCreateDoubleMatrix(n, 1, mxREAL);
    double *pt = mxGetPr(t), *px = mxGetPr(x), *py = mxGetPr(y), *pp = mxGetPr(p), *pq = mxGetPr(q),
           *pd = mxGetPr(ppd), *ps = mxGetPr(seq), *pf = mxGetPr(fl), *pu = mxGetPr(unc);
    int64_t* ptn = (int64_t*)mxGetData(tn);
    int64_t* pdn = (int64_t*)mxGetData(dn);
    size_t i;
    for (i = 0; i < n; i++) {
        pt[i] = (double)s[i].t / 1e9;
        ptn[i] = s[i].t;
        pdn[i] = s[i].dev_ns;
        px[i] = s[i].x[0];
        px[n + i] = s[i].x[1];
        py[i] = s[i].y[0];
        py[n + i] = s[i].y[1];
        pp[i] = s[i].pupil[0];
        pp[n + i] = s[i].pupil[1];
        pq[i] = s[i].q[0];
        pq[n + i] = s[i].q[1];
        pd[i] = s[i].ppd_x;
        pd[n + i] = s[i].ppd_y;
        ps[i] = s[i].seq;
        pf[i] = s[i].flags;
        pu[i] = (double)s[i].unc_us * 1e-6;
    }
    em_set(o, "t", t);
    em_set(o, "t_ns", tn);
    em_set(o, "dev_ns", dn);
    em_set(o, "x", x);
    em_set(o, "y", y);
    em_set(o, "pupil", p);
    em_set(o, "q", q);
    em_set(o, "ppd", ppd);
    em_set(o, "seq", seq);
    em_set(o, "flags", fl);
    em_set(o, "unc", unc);
    return o;
}

#define EM_ROW 14

/* The frame loop's form: one row of doubles, no struct (a struct costs
 * MATLAB and Octave several us more a call; docs/bindings.md). */
static mxArray* em_row(const yeye_sample* s) {
    mxArray* a = mxCreateDoubleMatrix(1, EM_ROW, mxREAL);
    double* r = mxGetPr(a);
    r[0] = (double)s->t / 1e9;
    r[1] = s->x[0];
    r[2] = s->y[0];
    r[3] = s->x[1];
    r[4] = s->y[1];
    r[5] = s->pupil[0];
    r[6] = s->pupil[1];
    r[7] = s->q[0];
    r[8] = s->q[1];
    r[9] = s->ppd_x;
    r[10] = s->ppd_y;
    r[11] = s->seq;
    r[12] = s->flags;
    r[13] = (double)s->unc_us * 1e-6;
    return a;
}

/* The input event: the layout of ysp_box, ysp_device and ysp_response. */
static mxArray* em_events(const yeb_queue* q, uint64_t tail, uint64_t n) {
    static const char* f[] = { "t", "t_ns", "device", "control", "code", "mods", "kind", "type", "flags", "stamp",
                               "unc", "x", "y", "value", "aux", "ticks" };
    mxArray* s = mxCreateStructMatrix(1, (size_t)n, 16, f);
    uint64_t i;
    for (i = 0; i < n; i++) {
        const yin_event* e = yeb_queue_at(q, tail + i);
        size_t k = (size_t)i;
        mxSetFieldByNumber(s, k, 0, em_d((double)e->t / 1e9));
        mxSetFieldByNumber(s, k, 1, em_i64(e->t));
        mxSetFieldByNumber(s, k, 2, em_d((double)e->device));
        mxSetFieldByNumber(s, k, 3, em_d((double)e->control));
        mxSetFieldByNumber(s, k, 4, em_d((double)e->code));
        mxSetFieldByNumber(s, k, 5, em_d((double)e->mods));
        mxSetFieldByNumber(s, k, 6, em_d((double)e->kind));
        mxSetFieldByNumber(s, k, 7, em_d((double)e->type));
        mxSetFieldByNumber(s, k, 8, em_d((double)e->flags));
        mxSetFieldByNumber(s, k, 9, em_d((double)e->stamp));
        mxSetFieldByNumber(s, k, 10, em_d((double)e->unc_us * 1e-6));
        mxSetFieldByNumber(s, k, 11, em_d((double)e->x));
        mxSetFieldByNumber(s, k, 12, em_d((double)e->y));
        mxSetFieldByNumber(s, k, 13, em_d((double)e->value));
        mxSetFieldByNumber(s, k, 14, em_d((double)e->aux));
        mxSetFieldByNumber(s, k, 15, em_d((double)e->ticks));
    }
    return s;
}

static mxArray* em_take(em_eye* t, uint64_t max) {
    uint64_t tail = 0, n = 0;
    mxArray* s;
    if (yeb_queue_claim(&t->b.q, max, &tail, &n) < 0) pm_err("busy", "another call is taking the events");
    /* An mxCreate* failure leaves by longjmp and would keep the claim
     * forever, so the claim ends before the build. MEX calls run one at a
     * time and only they move tail, so the slots stay put until the skip. */
    yeb_queue_release(&t->b.q, 0);
    s = em_events(&t->b.q, tail, n);
    yeb_queue_skip(&t->b.q, n);
    return s;
}

static mxArray* em_cal(const yeye_cal* c) {
    static const char* f[] = { "state", "state_name", "what", "visible", "x", "y", "target_seq", "result",
                               "err_mean", "err_max", "message" };
    mxArray* s = mxCreateStructMatrix(1, 1, 11, f);
    char msg[sizeof c->message + 1];
    memcpy(msg, c->message, sizeof c->message);
    msg[sizeof c->message] = '\0';
    em_set(s, "state", em_d(c->state));
    em_set(s, "state_name", mxCreateString(yeb_cal_state_name(c->state)));
    em_set(s, "what", em_d(c->what));
    em_set(s, "visible", mxCreateLogicalScalar(c->visible));
    em_set(s, "x", em_d(c->x));
    em_set(s, "y", em_d(c->y));
    em_set(s, "target_seq", em_d(c->target_seq));
    em_set(s, "result", em_d(c->result));
    em_set(s, "err_mean", em_d(c->err_mean));
    em_set(s, "err_max", em_d(c->err_max));
    em_set(s, "message", mxCreateString(msg));
    return s;
}

static mxArray* em_fit(const yrt_fit_info* fi) {
    static const char* ff[] = { "t0", "ticks0", "ns_per_tick", "ppm", "spread", "width", "span", "points", "pairs",
                                "epoch", "rejected", "pending", "ready", "slope" };
    mxArray* fit = mxCreateStructMatrix(1, 1, 14, ff);
    em_set(fit, "t0", em_d(em_s(fi->t0_ns)));
    em_set(fit, "ticks0", pm_u64_out((uint64_t)fi->ticks0));
    em_set(fit, "ns_per_tick", em_d(fi->ns_per_tick));
    em_set(fit, "ppm", em_d(fi->ppm));
    em_set(fit, "spread", em_d(em_s(fi->spread_ns)));
    em_set(fit, "width", em_d(em_s(fi->width_ns)));
    em_set(fit, "span", em_d(em_s(fi->span_ns)));
    em_set(fit, "points", em_d(fi->points));
    em_set(fit, "pairs", em_d(fi->pairs));
    em_set(fit, "epoch", em_d(fi->epoch));
    em_set(fit, "rejected", em_d(fi->rejected));
    em_set(fit, "pending", em_d(fi->pending));
    em_set(fit, "ready", mxCreateLogicalScalar(fi->ready));
    em_set(fit, "slope", mxCreateLogicalScalar(fi->slope));
    return fit;
}

static mxArray* em_stats(em_eye* t) {
    static const char* f[] = { "state", "state_name", "record", "record_name", "opens", "open_fails", "demoted",
                               "rt_filter", "samples", "events", "items", "link_gaps", "dropped", "clamped",
                               "no_sink", "marks", "marks_failed", "probes", "probe_timeouts", "last_rx", "latency",
                               "latency_max", "busy", "bracket_minus_sdk", "measured_hz", "last_result", "bracket",
                               "sdk", "queued", "queue_events", "queue_dropped", "queue_max_used", "queue_capacity",
                               "stream_capacity", "stream_pending", "stream_dropped" };
    yeye_stats st;
    yeb_queue* q = &t->b.q;
    mxArray* s;
    yeye_stats_get(t->b.e, &st);
    s = mxCreateStructMatrix(1, 1, (int)(sizeof f / sizeof f[0]), f);
    em_set(s, "state", em_d(st.state));
    em_set(s, "state_name", mxCreateString(yeye_state_name(st.state)));
    em_set(s, "record", em_d(st.record));
    em_set(s, "record_name", mxCreateString(yeb_record_name(st.record)));
    em_set(s, "opens", em_d(st.opens));
    em_set(s, "open_fails", em_d(st.open_fails));
    em_set(s, "demoted", em_d(st.demoted));
    em_set(s, "rt_filter", mxCreateLogicalScalar(st.rt_filter));
    em_set(s, "samples", em_d((double)st.samples));
    em_set(s, "events", em_d((double)st.events));
    em_set(s, "items", em_d((double)st.items));
    em_set(s, "link_gaps", em_d((double)st.link_gaps));
    em_set(s, "dropped", em_d((double)st.dropped));
    em_set(s, "clamped", em_d((double)st.clamped));
    em_set(s, "no_sink", em_d((double)st.no_sink));
    em_set(s, "marks", em_d((double)st.marks));
    em_set(s, "marks_failed", em_d((double)st.marks_failed));
    em_set(s, "probes", em_d((double)st.probes));
    em_set(s, "probe_timeouts", em_d((double)st.probe_timeouts));
    em_set(s, "last_rx", em_d(em_s(st.last_rx_ns)));
    em_set(s, "latency", em_d((double)st.latency_ns / 1e9));
    em_set(s, "latency_max", em_d((double)st.latency_max_ns / 1e9));
    em_set(s, "busy", em_d((double)st.busy_ns / 1e9));
    em_set(s, "bracket_minus_sdk", em_d((double)st.bracket_minus_sdk_ns / 1e9));
    em_set(s, "measured_hz", em_d(st.measured_hz));
    em_set(s, "last_result", em_d(st.last_result));
    em_set(s, "bracket", em_fit(&st.bracket));
    em_set(s, "sdk", em_fit(&st.sdk));
    yeb_lock(&q->lock);
    em_set(s, "queued", em_d((double)(q->head - q->tail)));
    em_set(s, "queue_events", em_d((double)q->events));
    em_set(s, "queue_dropped", em_d((double)q->dropped));
    em_set(s, "queue_max_used", em_d((double)q->max_used));
    em_set(s, "queue_capacity", em_d((double)q->cap));
    yeb_unlock(&q->lock);
    em_set(s, "stream_capacity", em_d((double)t->b.stream_n));
    em_set(s, "stream_pending", em_d((double)yeb_stream_pending(&t->b)));
    em_set(s, "stream_dropped", em_d(t->b.stream_n ? (double)yeye_stream_dropped(&t->b.stream) : 0.0));
    return s;
}

static mxArray* em_info(em_eye* t) {
    static const char* f[] = { "backend", "backend_name", "kind", "eyes", "rate_hz", "units", "pupil_unit",
                               "calibration", "dummy", "model", "lib", "lib_path", "scene_w", "scene_h", "serial", "role",
                               "address", "device", "fake", "is_open" };
    yeye_info i;
    mxArray* s;
    yeye_info_get(t->b.e, &i);
    s = mxCreateStructMatrix(1, 1, (int)(sizeof f / sizeof f[0]), f);
    em_set(s, "backend", em_d(t->b.e->d.backend));
    em_set(s, "backend_name", mxCreateString(yeye_backend_name(t->b.e->d.backend)));
    em_set(s, "kind", em_d(i.kind));
    em_set(s, "eyes", em_d(i.eyes));
    em_set(s, "rate_hz", em_d(i.rate_hz));
    em_set(s, "units", em_d(i.units));
    em_set(s, "pupil_unit", em_d(i.pupil_unit));
    em_set(s, "calibration", mxCreateLogicalScalar(i.calibration));
    em_set(s, "dummy", mxCreateLogicalScalar(i.dummy));
    em_set(s, "model", mxCreateString(i.model));
    em_set(s, "lib", mxCreateString(i.lib));
    em_set(s, "lib_path", mxCreateString(i.lib_path));
    em_set(s, "scene_w", em_d(i.scene_w));
    em_set(s, "scene_h", em_d(i.scene_h));
    em_set(s, "serial", mxCreateString(i.serial));
    em_set(s, "role", mxCreateString(t->b.e->role_buf));
    em_set(s, "address", mxCreateString(t->b.e->addr_buf));
    em_set(s, "device", em_d(t->b.e->d.device));
    em_set(s, "fake", mxCreateLogicalScalar(t->b.fake != 0));
    em_set(s, "is_open", mxCreateLogicalScalar(t->opened != 0));
    return s;
}

static mxArray* em_source(const yin_source* src) {
    static const char* f[] = { "kind", "tier", "partial", "device", "lo", "hi", "lo_ns", "hi_ns", "note" };
    mxArray* s = mxCreateStructMatrix(1, 1, 9, f);
    em_set(s, "kind", em_d(src->kind));
    em_set(s, "tier", em_d(src->tier));
    em_set(s, "partial", em_d(src->partial));
    em_set(s, "device", em_d(src->device));
    em_set(s, "lo", em_d((double)src->lo_ns / 1e9));
    em_set(s, "hi", em_d((double)src->hi_ns / 1e9));
    em_set(s, "lo_ns", em_i64(src->lo_ns));
    em_set(s, "hi_ns", em_i64(src->hi_ns));
    em_set(s, "note", mxCreateString(src->note ? src->note : ""));
    return s;
}

/* ---- open ------------------------------------------------------------------ */

/* A MOUSE knob's float. One that converts to 0 would run with the knob's
 * default: refused. */
static float em_mouse_f(const mxArray* v, const char* name) {
    double x = pm_scalar(v, name);
    if (x != 0.0 && (float)x == 0.0f) pm_err("arg", "%s: below a float's range (0 or at least 1e-38)", name);
    return (float)x;
}
static int64_t em_mouse_s(const mxArray* v, const char* name) {
    int64_t ns = em_seconds(v, name, 0);
    if (ns == 0 && pm_scalar(v, name) != 0.0) pm_err("arg", "%s: 0 or at least 1 ns", name);
    return ns;
}

/* The MOUSE knobs: yeye_mouse_desc's fields, the times in seconds. The
 * header checks the ranges. */
static void em_mouse(const mxArray* s, yeye_mouse_desc* m) {
    static const char* const fields[] = { "rate_hz", "eyes", "ppd", "noise_px", "offset_x", "offset_y", "dropout",
                                          "latency", "clock_offset", "drift_ppm", "sacc_deg_s", "vel_window", "seed" };
    static const char* const enames[] = { "both", "left", "right" };
    static const int evals[] = { YEYE_LEFT | YEYE_RIGHT, YEYE_LEFT, YEYE_RIGHT };
    const mxArray* v;
    double x;
    memset(m, 0, sizeof *m);
    pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "mouse");
    if ((v = pm_field(s, "rate_hz"))) m->rate_hz = pm_int(v, "mouse.rate_hz");
    if ((v = pm_field(s, "eyes"))) m->eyes = (uint32_t)em_choice(v, "mouse.eyes", enames, evals, 3);
    if ((v = pm_field(s, "ppd"))) m->ppd = em_mouse_f(v, "mouse.ppd");
    if ((v = pm_field(s, "noise_px"))) m->noise_px = em_mouse_f(v, "mouse.noise_px");
    if ((v = pm_field(s, "offset_x"))) m->offset_x = em_mouse_f(v, "mouse.offset_x");
    if ((v = pm_field(s, "offset_y"))) m->offset_y = em_mouse_f(v, "mouse.offset_y");
    if ((v = pm_field(s, "dropout"))) m->dropout = em_mouse_f(v, "mouse.dropout");
    if ((v = pm_field(s, "latency"))) m->latency_ns = em_mouse_s(v, "mouse.latency");
    if ((v = pm_field(s, "clock_offset"))) {   /* signed: em_seconds takes no negative time */
        x = pm_finite(v, "mouse.clock_offset");
        if (!(fabs(x) < 1e9)) pm_err("arg", "mouse.clock_offset: seconds, within +-1e9");
        m->clock_offset_ns = (int64_t)llround(x * 1e9);
    }
    if ((v = pm_field(s, "drift_ppm"))) m->drift_ppm = pm_scalar(v, "mouse.drift_ppm");
    if ((v = pm_field(s, "sacc_deg_s"))) m->sacc_deg_s = em_mouse_f(v, "mouse.sacc_deg_s");
    if ((v = pm_field(s, "vel_window"))) m->vel_window_ns = em_mouse_s(v, "mouse.vel_window");
    if ((v = pm_field(s, "seed"))) {
        x = pm_scalar(v, "mouse.seed");
        if (!(x >= 0 && x <= 9007199254740992.0) || x != floor(x)) pm_err("arg", "mouse.seed: an integer, 0 to 2^53");
        m->seed = (uint64_t)x;
    }
}

static void cmd_open(mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    static const char* const fields[] = { "backend", "address", "port", "role", "device", "lib_path", "dummy",
                                          "screen", "gaze_events", "stream", "queue", "clock", "msg_offset", "probe",
                                          "max_width", "retry", "silent", "poll", "no_elevate", "neon_tcp", "fake",
                                          "serial", "mouse" };
    static const char* const bnames[] = { "eyelink", "neon", "core", "pupil_neon", "pupil_core", "mouse" };
    static const int bvals[] = { YEYE_BACKEND_EYELINK, YEYE_BACKEND_PUPIL_NEON, YEYE_BACKEND_PUPIL_CORE,
                                 YEYE_BACKEND_PUPIL_NEON, YEYE_BACKEND_PUPIL_CORE, YEYE_BACKEND_MOUSE };
    static const char* const cnames[] = { "bracket", "sdk" };
    static const int cvals[] = { YEYE_CLOCK_BRACKET, YEYE_CLOCK_SDK };
    static const char* const mnames[] = { "text", "exectime" };
    static const int mvals[] = { YEYE_MSG_TEXT, YEYE_MSG_EXECTIME };
    const mxArray* s;
    const mxArray* v;
    yeye_desc d;
    yeye_mouse_desc md;
    em_eye* t;
    uint32_t stream = YEB_STREAM_DEFAULT, queue = YEB_QUEUE_DEFAULT;
    int fake = 0;
    char err[300];
    pm_nargs(nrhs, 2, "h = ysp_eye('open', struct('backend', 'eyelink' | 'neon' | 'core' | 'mouse', ...))");
    s = prhs[1];
    pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "open");
    memset(&d, 0, sizeof d);
    if (!(v = pm_field(s, "backend"))) pm_err("arg", "open: backend is required ('eyelink', 'neon', 'core' or 'mouse')");
    d.backend = em_choice(v, "backend", bnames, bvals, 6);
    if ((v = pm_field(s, "mouse"))) {
        if (d.backend != YEYE_BACKEND_MOUSE) pm_err("arg", "mouse: only with backend 'mouse'");
        em_mouse(v, &md);
        d.mouse = &md;   /* the header copies the knobs at open */
    }
    d.device = 1;
    if ((v = pm_field(s, "address"))) d.address = pm_string(v, "address");
    if ((v = pm_field(s, "port"))) {
        d.port = pm_int(v, "port");
        if (d.port < 0 || d.port > 65535) pm_err("arg", "port: 0 to 65535");
    }
    if ((v = pm_field(s, "role"))) d.role = pm_string(v, "role");
    if ((v = pm_field(s, "device"))) {
        d.device = em_u32(v, "device");
        if (d.device == 0) pm_err("arg", "device: > 0 (yin_event.device; 0 means unknown)");
    }
    if ((v = pm_field(s, "lib_path"))) d.lib_path = pm_string(v, "lib_path");
    if ((v = pm_field(s, "dummy"))) d.dummy = pm_bool(v, "dummy") != 0;
    if ((v = pm_field(s, "screen"))) {
        double wh[2];
        pm_vector_n(v, "screen", wh, 2);
        if (!(wh[0] >= 1 && wh[0] <= 32767 && wh[1] >= 1 && wh[1] <= 32767) || wh[0] != floor(wh[0]) ||
            wh[1] != floor(wh[1]))
            pm_err("arg", "screen: [width height] in display pixels, 1 to 32767 each");
        d.screen_w = (int)wh[0];
        d.screen_h = (int)wh[1];
    }
    if ((v = pm_field(s, "gaze_events"))) d.gaze_events = pm_bool(v, "gaze_events") != 0;
    if ((v = pm_field(s, "stream"))) {
        stream = em_u32(v, "stream");
        if (stream && (stream < 2 || stream > YEB_STREAM_MAX || (stream & (stream - 1))))
            pm_err("arg", "stream: 0 (no ring) or a power of two, 2 to %u samples", YEB_STREAM_MAX);
    }
    if ((v = pm_field(s, "queue"))) {
        queue = em_u32(v, "queue");
        if (queue < 1 || queue > YEB_QUEUE_MAX) pm_err("arg", "queue: 1 to %u events", YEB_QUEUE_MAX);
    }
    if ((v = pm_field(s, "clock"))) d.clock = em_choice(v, "clock", cnames, cvals, 2);
    if ((v = pm_field(s, "msg_offset"))) d.msg_offset = em_choice(v, "msg_offset", mnames, mvals, 2);
    if ((v = pm_field(s, "probe")) && (d.probe_ns = em_seconds(v, "probe", EM_POS)) == 0) pm_err("arg", "probe: > 0");
    if ((v = pm_field(s, "max_width")) && (d.max_width_ns = em_seconds(v, "max_width", EM_POS)) == 0)
        pm_err("arg", "max_width: > 0");
    if ((v = pm_field(s, "retry")) && (d.retry_ns = em_seconds(v, "retry", EM_POS)) == 0) pm_err("arg", "retry: > 0");
    if ((v = pm_field(s, "poll")) && (d.poll_ns = em_seconds(v, "poll", EM_POS)) == 0) pm_err("arg", "poll: > 0");
    if ((v = pm_field(s, "silent"))) {
        int64_t x = em_seconds(v, "silent", EM_INF | EM_POS);
        if (x == 0) pm_err("arg", "silent: > 0, or Inf for never LOST");
        d.silent_ns = x == INT64_MAX ? -1 : x;
    }
    if ((v = pm_field(s, "no_elevate"))) d.no_elevate = pm_bool(v, "no_elevate") != 0;
    if ((v = pm_field(s, "neon_tcp"))) d.neon_tcp = pm_bool(v, "neon_tcp") != 0;
    if ((v = pm_field(s, "serial"))) d.serial = pm_string(v, "serial");
    if ((v = pm_field(s, "fake"))) fake = pm_bool(v, "fake");
    if (fake && d.backend != YEYE_BACKEND_EYELINK) pm_err("arg", "fake: only with backend 'eyelink'");
    if (fake && d.lib_path) pm_err("arg", "fake: no lib_path with the fake");
    if (fake) em_fake_init();
    t = (em_eye*)calloc(1, sizeof *t);
    if (!t) pm_err("memory", "out of memory");
    if (yeb_open(&t->b, &d, stream, queue, fake, err, sizeof err) < 0) {
        free(t);
        pm_err("open", "%s", err);
        return;
    }
    t->opened = 1;
    if (fake) em_fake_users++;
    plhs[0] = pm_handle_out(pm_register(t));
}

/* ---- constants and the fake ---------------------------------------------------- */

static mxArray* em_constants(void) {
    static const struct { const char* name; double v; } c[] = {
        { "EYELINK", YEYE_BACKEND_EYELINK }, { "PUPIL_NEON", YEYE_BACKEND_PUPIL_NEON },
        { "PUPIL_CORE", YEYE_BACKEND_PUPIL_CORE }, { "MOUSE", YEYE_BACKEND_MOUSE },
        { "CLOSED", YEYE_CLOSED }, { "OPENING", YEYE_OPENING }, { "RUNNING", YEYE_RUNNING }, { "LOST", YEYE_LOST },
        { "FAILED", YEYE_FAILED },
        { "OK", YEYE_OK }, { "ERR_ARG", YEYE_ERR_ARG }, { "ERR_NOLIB", YEYE_ERR_NOLIB },
        { "ERR_SYMBOL", YEYE_ERR_SYMBOL }, { "ERR_STATE", YEYE_ERR_STATE }, { "ERR_TRACKER", YEYE_ERR_TRACKER },
        { "ERR_TIMEOUT", YEYE_ERR_TIMEOUT }, { "ERR_NA", YEYE_ERR_NA }, { "ERR_FULL", YEYE_ERR_FULL },
        { "ERR_BUSY", YEYE_ERR_BUSY },
        { "LEFT", YEYE_LEFT }, { "RIGHT", YEYE_RIGHT }, { "MAPPED", YEYE_MAPPED }, { "SDK_TIME", YEYE_SDK_TIME },
        { "HOST_TIME", YEYE_HOST_TIME },
        { "UNITS_SCREEN_PX", YEYE_UNITS_SCREEN_PX }, { "UNITS_SCENE_PX", YEYE_UNITS_SCENE_PX },
        { "UNITS_SCENE_NORM", YEYE_UNITS_SCENE_NORM },
        { "PUPIL_ARBITRARY", YEYE_PUPIL_ARBITRARY }, { "PUPIL_MM", YEYE_PUPIL_MM }, { "PUPIL_PX", YEYE_PUPIL_PX },
        { "CLOCK_BRACKET", YEYE_CLOCK_BRACKET }, { "CLOCK_SDK", YEYE_CLOCK_SDK },
        { "MSG_TEXT", YEYE_MSG_TEXT }, { "MSG_EXECTIME", YEYE_MSG_EXECTIME },
        { "RECORD_OFF", YEYE_RECORD_OFF }, { "RECORD_STARTING", YEYE_RECORD_STARTING },
        { "RECORD_ON", YEYE_RECORD_ON }, { "RECORD_STOPPING", YEYE_RECORD_STOPPING },
        { "CAL_CALIBRATE", YEYE_CAL_CALIBRATE }, { "CAL_VALIDATE", YEYE_CAL_VALIDATE }, { "CAL_DRIFT", YEYE_CAL_DRIFT },
        { "CAL_IDLE", YEYE_CAL_IDLE }, { "CAL_STARTING", YEYE_CAL_STARTING }, { "CAL_SETUP", YEYE_CAL_SETUP },
        { "CAL_TARGET", YEYE_CAL_TARGET }, { "CAL_DONE", YEYE_CAL_DONE }, { "CAL_FAILED", YEYE_CAL_FAILED },
        { "CAL_ABORTED", YEYE_CAL_ABORTED }, { "CAL_RESULT", YEYE_CAL_RESULT },
        { "EV_ONLINE", YEYE_EV_ONLINE }, { "TEXT_MAX", YEYE_TEXT_MAX }, { "QUEUE", YEYE_QUEUE },
        { "KIND_EYE", YIN_KIND_EYE },
        { "NONE", YIN_NONE }, { "PRESS", YIN_PRESS }, { "RELEASE", YIN_RELEASE }, { "SAMPLE", YIN_SAMPLE },
        { "PROXIMITY", YIN_PROXIMITY }, { "DEVTICKS", YIN_DEVTICKS },
        { "EYE_GAZE", YIN_EYE_GAZE }, { "EYE_FIXATION", YIN_EYE_FIXATION }, { "EYE_SACCADE", YIN_EYE_SACCADE },
        { "EYE_BLINK", YIN_EYE_BLINK }, { "EYE_LEFT", YIN_EYE_LEFT }, { "EYE_RIGHT", YIN_EYE_RIGHT },
        { "EYE_BOTH", YIN_EYE_BOTH },
        { "TIER_UNKNOWN", YIN_TIER_UNKNOWN }, { "TIER_1", YIN_TIER_1 }, { "TIER_2", YIN_TIER_2 },
        { "TIER_3", YIN_TIER_3 }, { "TIER_SIM", YIN_TIER_SIM },
    };
    const char* names[96];
    int n = (int)(sizeof c / sizeof c[0]), i;
    mxArray* s;
    for (i = 0; i < n; i++) names[i] = c[i].name;
    s = mxCreateStructMatrix(1, 1, n, names);
    for (i = 0; i < n; i++) mxSetFieldByNumber(s, 0, i, em_d(c[i].v));
    return s;
}

static void em_fake_apply(const mxArray* s) {
    int nf, i;
    char err[400];
    if (!mxIsStruct(s) || mxGetNumberOfElements(s) != 1) pm_err("arg", "the fake's settings: a 1x1 struct");
    nf = mxGetNumberOfFields(s);
    for (i = 0; i < nf; i++) {
        const char* name = mxGetFieldNameByNumber(s, i);
        const mxArray* v = mxGetFieldByNumber(s, 0, i);
        if (!v || mxIsEmpty(v)) continue;
        if (yeb_fake_set(name, pm_scalar(v, name), em_fake_users > 0, err, sizeof err) < 0) pm_err("arg", "%s", err);
    }
}

static mxArray* em_fake_state(void) {
    const char* names[YEB_N_KNOBS];
    mxArray* s;
    int i;
    for (i = 0; i < YEB_N_KNOBS; i++) names[i] = yeb_knobs[i].name;
    s = mxCreateStructMatrix(1, 1, YEB_N_KNOBS, names);
    for (i = 0; i < YEB_N_KNOBS; i++) mxSetFieldByNumber(s, 0, i, em_d(yeb_fake_get(&yeb_knobs[i])));
    return s;
}

static mxArray* em_fake_messages(void) {
    static const char* f[] = { "t", "exectime", "text" };
    int n = yeb_fake_messages(), i;
    mxArray* s = mxCreateStructMatrix(1, (size_t)n, 3, f);
    for (i = 0; i < n; i++) {
        const fake_el_msg* g = yeb_fake_message(i);
        mxSetField(s, (size_t)i, "t", em_d((double)g->host_ns / 1e9));
        mxSetField(s, (size_t)i, "exectime", em_d((double)g->exectime));
        mxSetField(s, (size_t)i, "text", mxCreateString(g->text));
    }
    return s;
}

/* ---- dispatch ------------------------------------------------------------------- */

#define EM_SLICE_NS YRT_MS(50)

static int64_t em_opt_timeout(int nrhs, const mxArray* prhs[], int i, int64_t dflt, int flags) {
    return nrhs > i ? em_seconds(prhs[i], "timeout", flags) : dflt;
}

void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    char* cmd;
    pm_destroy = em_destroy;
    if (nrhs < 1 || !mxIsChar(prhs[0])) pm_err("usage", "first argument must be a command string");
    cmd = mxArrayToString(prhs[0]);

    if (strcmp(cmd, "version") == 0) {
        plhs[0] = mxCreateString(EM_BINDING_VERSION);
        if (nlhs > 1) plhs[1] = mxCreateString(yeye_version());
        return;
    }
    if (strcmp(cmd, "now") == 0) { plhs[0] = em_d((double)yrt_now_ns() / 1e9); return; }
    if (strcmp(cmd, "constants") == 0) { plhs[0] = em_constants(); return; }
    if (strcmp(cmd, "strerror") == 0) {
        pm_nargs(nrhs, 2, "s = ysp_eye('strerror', code)");
        plhs[0] = mxCreateString(yeye_strerror(pm_int(prhs[1], "code")));
        return;
    }
    if (strcmp(cmd, "open") == 0) { cmd_open(plhs, nrhs, prhs); return; }
    if (strcmp(cmd, "fake_reset") == 0) {
        if (em_fake_users > 0) pm_err("busy", "fake_reset: a tracker is open on the fake; close it first");
        yeb_fake_reset();
        em_fake_ready = 1;
        if (nrhs > 1) em_fake_apply(prhs[1]);
        return;
    }
    if (strcmp(cmd, "fake_set") == 0) {
        pm_nargs(nrhs, 2, "ysp_eye('fake_set', struct('link_down', 1, ...))");
        em_fake_init();
        em_fake_apply(prhs[1]);
        return;
    }
    if (strcmp(cmd, "fake_state") == 0) { em_fake_init(); plhs[0] = em_fake_state(); return; }
    if (strcmp(cmd, "fake_messages") == 0) { em_fake_init(); plhs[0] = em_fake_messages(); return; }

    pm_nargs(nrhs, 2, "ysp_eye(command, handle, ...)");

    if (strcmp(cmd, "close") == 0) {
        em_eye* t = em_get(prhs[1]);
        pm_unregister(t);
        em_destroy(t);
        return;
    }
    /* The frame loop's calls first: the dispatch is a chain of strcmp. */
    if (strcmp(cmd, "newest_row") == 0 || strcmp(cmd, "newest") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        yeye_sample s;
        if (!yeye_newest(t->b.e, &s)) { plhs[0] = mxCreateDoubleMatrix(0, 0, mxREAL); return; }
        plhs[0] = cmd[6] == '_' ? em_row(&s) : em_samples(&s, 1);
        return;
    }
    if (strcmp(cmd, "mark") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int rc;
        pm_nargs(nrhs, 3, "n = ysp_eye('mark', h, text, [t])");
        rc = yeye_mark(t->b.e, pm_string(prhs[2], "text"), nrhs > 3 ? em_seconds(prhs[3], "t", 0) : 0);
        if (rc < 1) {
            const char* id = rc == YEYE_ERR_ARG ? "arg" : rc == YEYE_ERR_FULL ? "full" : rc == YEYE_ERR_NA ? "na" : "state";
            pm_err(id, "mark: ysp_eye: %s%s", yeye_strerror(rc),
                   rc == YEYE_ERR_ARG ? " (1 to 240 characters; EyeLink 232)" : rc == YEYE_ERR_FULL ? " (32 queued)" : "");
        }
        plhs[0] = em_d(rc);
        return;
    }
    if (strcmp(cmd, "mouse_feed") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        uint32_t flags = 0;
        int64_t at = 0;
        int rc;
        pm_nargs(nrhs, 4, "ysp_eye('mouse_feed', h, x, y, [t], ['blink' | 'lost'])");
        if (nrhs > 4 && !mxIsEmpty(prhs[4])) at = em_seconds(prhs[4], "t", 0);
        if (nrhs > 5 && !mxIsEmpty(prhs[5])) {
            static const char* const fnames[] = { "blink", "lost" };
            static const int fvals[] = { (int)YEYE_FEED_BLINK, (int)YEYE_FEED_LOST };
            flags = (uint32_t)em_choice(prhs[5], "state", fnames, fvals, 2);
        }
        rc = yeye_mouse_feed(t->b.e, (float)pm_scalar(prhs[2], "x"), (float)pm_scalar(prhs[3], "y"), at, flags);
        if (rc < 0) {   /* the feed writes no message (any thread may call it) */
            const char* id = rc == YEYE_ERR_ARG ? "arg" : rc == YEYE_ERR_FULL ? "full" : rc == YEYE_ERR_NA ? "na"
                           : rc == YEYE_ERR_BUSY ? "busy" : "state";
            pm_err(id, "mouse_feed: ysp_eye: %s%s", yeye_strerror(rc),
                   rc == YEYE_ERR_NA ? " (the backend is not 'mouse')"
                   : rc == YEYE_ERR_ARG ? " (x, y finite and within 1e7 px unless 'blink' or 'lost')"
                   : rc == YEYE_ERR_FULL ? " (1024 feeds wait for the reader)" : "");
        }
        return;
    }
    if (strcmp(cmd, "cal_poll") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        yeye_cal c;
        int rc = yeye_cal_poll(t->b.e, &c);
        if (rc < 0) em_fail(t, "cal_poll", rc);
        plhs[0] = em_cal(&c);
        return;
    }
    if (strcmp(cmd, "samples") == 0) {
        em_eye* t = em_get(prhs[1]);
        int cap, n;
        if (!t->b.stream_n) pm_err("state", "samples: opened with stream = 0");
        cap = (int)t->b.stream_n;
        if (nrhs > 2) {
            double m = pm_scalar(prhs[2], "max");
            if (!(m >= 0) || m != floor(m)) pm_err("arg", "max: samples, >= 0 (0: all)");
            if (m > 0 && m < cap) cap = (int)m;
        }
        n = yeye_stream_read(&t->b.stream, t->b.scratch, cap);
        plhs[0] = em_samples(t->b.scratch, (size_t)n);
        return;
    }
    if (strcmp(cmd, "events") == 0 || strcmp(cmd, "wait") == 0) {
        em_eye* t = em_get(prhs[1]);
        int is_wait = cmd[0] == 'w';
        int ai = is_wait ? 3 : 2;
        uint64_t max = 0;
        if (is_wait) {
            int64_t timeout, end;
            pm_nargs(nrhs, 3, "ev = ysp_eye('wait', h, timeout, [max])");
            timeout = em_seconds(prhs[2], "timeout", EM_INF);
            end = timeout == INT64_MAX || timeout > INT64_MAX - yrt_now_ns() ? INT64_MAX : yrt_now_ns() + timeout;
            for (;;) {
                int closed;
                int64_t now = yrt_now_ns(), slice = end - now;
                if (slice > EM_SLICE_NS) slice = EM_SLICE_NS;
                if (slice < 0) slice = 0;
                if (yeb_queue_wait(&t->b.q, slice, &closed) || closed || yrt_now_ns() >= end) break;
            }
        }
        if (nrhs > ai) {
            double m = pm_scalar(prhs[ai], "max");
            if (!(m >= 0) || m != floor(m)) pm_err("arg", "max: events, >= 0 (0: all)");
            max = (uint64_t)m;
        }
        plhs[0] = em_take(t, max);
        return;
    }
    if (strcmp(cmd, "pending") == 0 || strcmp(cmd, "clear") == 0) {
        em_eye* t = em_get(prhs[1]);
        uint64_t n = 0;
        if (cmd[0] != 'c') n = yeb_queue_fill(&t->b.q);
        else if (yeb_queue_clear(&t->b.q, &n) < 0) pm_err("busy", "clear: another call is taking the events");
        plhs[0] = em_d((double)n);
        return;
    }
    if (strcmp(cmd, "wait_running") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int rc;
        pm_nargs(nrhs, 3, "ok = ysp_eye('wait_running', h, timeout)");
        rc = yeye_wait_running(t->b.e, em_seconds(prhs[2], "timeout", EM_INF));
        if (rc == YEYE_RUNNING) { plhs[0] = mxCreateLogicalScalar(1); return; }
        if (rc == YEYE_ERR_TIMEOUT) { plhs[0] = mxCreateLogicalScalar(0); return; }
        pm_err("failed", "%s", yeye_error(t->b.e));
    }
    if (strcmp(cmd, "command") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        char reply[256];
        int64_t timeout;
        int rc;
        pm_nargs(nrhs, 3, "reply = ysp_eye('command', h, text, [timeout])");
        timeout = em_opt_timeout(nrhs, prhs, 3, YRT_S(1), 0);
        rc = yeye_command(t->b.e, pm_string(prhs[2], "text"), reply, sizeof reply, timeout);
        if (rc < 0) em_fail(t, "command", rc);
        plhs[0] = timeout == 0 ? mxCreateDoubleMatrix(0, 0, mxREAL) : mxCreateString(reply);
        return;
    }
    if (strcmp(cmd, "record_start") == 0 || strcmp(cmd, "record_stop") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int64_t timeout = em_opt_timeout(nrhs, prhs, 2, YRT_S(2), 0);
        int rc = strcmp(cmd, "record_start") == 0 ? yeye_record_start(t->b.e, timeout)
                                                  : yeye_record_stop(t->b.e, timeout);
        if (rc < 0) em_fail(t, cmd, rc);
        return;
    }
    if (strcmp(cmd, "record_state") == 0) {
        em_eye* t = em_get(prhs[1]);
        int r = t->opened ? yeye_record_state(t->b.e) : YEYE_RECORD_OFF;
        plhs[0] = em_d(r);
        if (nlhs > 1) plhs[1] = mxCreateString(yeb_record_name(r));
        return;
    }
    if (strcmp(cmd, "file_open") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int rc;
        pm_nargs(nrhs, 3, "ysp_eye('file_open', h, name, [timeout])");
        rc = yeye_file_open(t->b.e, pm_string(prhs[2], "name"), em_opt_timeout(nrhs, prhs, 3, YRT_S(5), 0));
        if (rc < 0) em_fail(t, "file_open", rc);
        return;
    }
    if (strcmp(cmd, "file_close") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int rc = yeye_file_close(t->b.e, em_opt_timeout(nrhs, prhs, 2, YRT_S(5), 0));
        if (rc < 0) em_fail(t, "file_close", rc);
        return;
    }
    if (strcmp(cmd, "file_receive") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int64_t rc, timeout;
        char *src, *dest;
        pm_nargs(nrhs, 4, "n = ysp_eye('file_receive', h, src, dest, [timeout])");
        src = pm_string(prhs[2], "src");
        if (!mxIsChar(prhs[3])) pm_err("arg", "dest must be a string");
        dest = em_utf8(prhs[3]);
        timeout = em_opt_timeout(nrhs, prhs, 4, YRT_S(120), EM_POS);
        if (timeout == 0) pm_err("arg", "timeout: > 0 (the receive waits for the size)");
        rc = yeye_file_receive(t->b.e, src, dest, timeout);
        if (rc < 0) em_fail(t, "file_receive", (int)rc);
        plhs[0] = em_d((double)rc);
        return;
    }
    if (strcmp(cmd, "cal_start") == 0) {
        static const char* const names[] = { "calibrate", "validate", "drift" };
        static const int vals[] = { YEYE_CAL_CALIBRATE, YEYE_CAL_VALIDATE, YEYE_CAL_DRIFT };
        em_eye* t = em_open_get(prhs[1]);
        double x = 0.0, y = 0.0;
        int what, rc;
        pm_nargs(nrhs, 3, "ysp_eye('cal_start', h, what, [x, y])");
        what = em_choice(prhs[2], "what", names, vals, 3);
        if (nrhs > 3) x = pm_finite(prhs[3], "x");
        if (nrhs > 4) y = pm_finite(prhs[4], "y");
        rc = yeye_cal_start(t->b.e, what, (float)x, (float)y);
        if (rc < 0) em_fail(t, "cal_start", rc);
        return;
    }
    if (strcmp(cmd, "cal_accept") == 0 || strcmp(cmd, "cal_stop") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int rc = cmd[4] == 'a' ? yeye_cal_accept(t->b.e) : yeye_cal_stop(t->b.e);
        if (rc < 0) em_fail(t, cmd, rc);
        return;
    }
    if (strcmp(cmd, "cal_key") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int key, rc;
        pm_nargs(nrhs, 3, "ysp_eye('cal_key', h, key)");
        key = pm_int(prhs[2], "key");
        if (key <= 0 || key > 0xffff) pm_err("arg", "key: 1 to 65535 (Enter 13, Escape 27)");
        rc = yeye_cal_key(t->b.e, key);
        if (rc < 0) em_fail(t, "cal_key", rc);
        return;
    }
    if (strcmp(cmd, "map_time") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int64_t dev, r;
        pm_nargs(nrhs, 3, "t = ysp_eye('map_time', h, dev_ns)");
        if (mxIsInt64(prhs[2]) && mxGetNumberOfElements(prhs[2]) == 1) dev = *(const int64_t*)mxGetData(prhs[2]);
        else {
            double v = pm_scalar(prhs[2], "dev_ns");
            if (v != floor(v) || !(fabs(v) <= 9007199254740992.0)) pm_err("arg", "dev_ns: an int64, or an integer below 2^53");
            dev = (int64_t)v;
        }
        r = yeye_map_time(t->b.e, dev);
        plhs[0] = r == 0 ? mxCreateDoubleMatrix(0, 0, mxREAL) : em_d((double)r / 1e9);
        return;
    }
    if (strcmp(cmd, "state") == 0) {
        em_eye* t = em_get(prhs[1]);
        int s = yeye_state(t->b.e);
        plhs[0] = em_d(s);
        if (nlhs > 1) plhs[1] = mxCreateString(yeye_state_name(s));
        return;
    }
    if (strcmp(cmd, "error") == 0) {
        em_eye* t = em_get(prhs[1]);
        (void)yeye_state(t->b.e);   /* after the reader's last write under the lock */
        plhs[0] = mxCreateString(yeye_error(t->b.e));
        return;
    }
    if (strcmp(cmd, "stats") == 0) { plhs[0] = em_stats(em_get(prhs[1])); return; }
    if (strcmp(cmd, "info") == 0) { plhs[0] = em_info(em_get(prhs[1])); return; }
    if (strcmp(cmd, "source") == 0) {
        yin_source s = yeye_source(em_get(prhs[1])->b.e);
        plhs[0] = em_source(&s);
        return;
    }
    pm_err("usage", "unknown command '%s'", cmd);
}
