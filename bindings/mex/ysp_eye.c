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
 * The webcam (backend 'webcam'; ONNX Runtime and the models from
 * tools/vendor_eye_cam.py): frames from the caller, MATLAB's H x W x 3
 * uint8 RGB images, at their capture time:
 *
 *     h = ysp_eye('open', struct('backend', 'webcam', 'screen', [1920 1080], ...
 *                                'lib_path', ort, 'cam', struct('model_dir', models)));
 *     ysp_eye('cam_feed', h, img, t);   % t: seconds on ysp_eye('now'); [] or none: now
 *     st = ysp_eye('cam_stats', h);     % st.stages.embedding.p99, seconds
 *
 * An enum is its lower-case name, in any case, in and out: 'backend',
 * 'clock', 'msg_offset', mouse.eyes and cal_start's what take the name only
 * (a number is ysp_eye:arg), and 'state', 'record_state', the stats, info,
 * source and cal_poll fields give the name ('' for "not known yet"). The
 * names come from ysp_eye_bind.h's table, as Python's IntEnum members do.
 * The numeric arrays (newest_row, the samples, the events) keep numbers;
 * 'constants' gives those numbers only, one struct per set
 * (c.EyeControl.FIXATION). functionSignatures.json, beside this file and
 * the built MEX file, gives MATLAB's tab completion of the commands and
 * the choices.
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
#include "ysp_mex_enum.h"
#include "../python/ysp_eye/ysp_eye_bind.h"
#include <limits.h>

/* The binding's own version; the second output of 'version' is the header's. */
/* 3.1.1: 'error' no longer reads the state first: ysp/eye.h 0.12.0's
 * yeye_error() takes the lock and gives a FAILED tracker's reason
 * (2026-12-21).
 * 3.1.0: stats.probe_backoffs (ysp/eye.h v0.10.0, 2026-12-20).
 * 3.0.0: the one-backend names of ysp/eye.h v0.8.0: 'eyelink_read',
 * 'eyelink_saved', 'pupil_core_notify', the open's eyelink_restore,
 * stats.eyelink_mode; the 2.4.0 names are gone (2026-12-16).
 * 2.4.0: 'read', an EyeLink variable's value; stats.eyelink_mode; the open's
 * restore (a cell of names) and 'saved'; 'notify', a Pupil Core
 * notification (ysp/eye.h v0.7.0, 2026-12-16).
 * 2.3.0: 'cal_shown', a target's flip onset (ysp/eye.h v0.6.0, 2026-12-15).
 * 2.2.0: the webcam: backend 'webcam', the open's cam struct, 'cam_feed',
 * 'cam_stats', 'cam_lost' (2026-12-14).
 * 2.1.0: the shared tables (bindings/share/): 'constants' Kind has USER, as
 * ysp.input.Kind (2026-12-14).
 * 2.0.0: an enum is its name only, in and out (docs/bindings.md, "One way");
 * 'constants' only for the numeric arrays; no 'strerror', no *_name fields.
 * 1.1.0: info.serial, open fields serial and mouse, 'mouse_feed' (ysp/eye.h v0.2.0) */
#define EM_BINDING_VERSION "3.1.1"

typedef struct em_eye {
    yeb_eye  b;
    int      opened;
    /* the webcam: rows of RGB24 made from MATLAB's planes, grown to the
     * largest frame fed, at most cam.max_w x max_h */
    uint8_t* rgb;
    size_t   rgb_cap;
    int      max_w, max_h;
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
    free(t->rgb);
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

/* A result code to an error id: its ErrorCode name (arg, state, tracker,
 * timeout, na, full, busy), the spelling Python's Error carries. */
static const char* em_id(int rc) {
    const char* n = yeb_enum_name(YEB_ERROR_CODE, rc);
    return n && rc < 0 ? n : "error";
}

static void em_fail(em_eye* t, const char* what, int rc) {
    const char* id = em_id(rc);
    if (t && t->b.e && (rc == YEYE_ERR_TRACKER || rc == YEYE_ERR_TIMEOUT || rc == YEYE_ERR_BUSY ||
                        rc == YEYE_ERR_STATE || rc == YEYE_ERR_ARG))
        pm_err(id, "%s: %s", what, yeye_error(t->b.e));
    pm_err(id, "%s: ysp_eye: %s", what, yeye_strerror(rc));
}

/* An enum argument: its name from ysp_eye_bind.h's table, in any case. A
 * number is refused: one spelling, the one the results use too. */
static int em_enum(const mxArray* a, int e, const char* what) {
    char list[200];
    int v = 0;
    yeb_enum_list(e, list, sizeof list);
    if (!mxIsChar(a)) pm_err("arg", "%s: a name, one of %s", what, list);
    if (yeb_enum_value(e, pm_string(a, what), &v) < 0)
        pm_err("arg", "%s: unknown name '%s'; one of %s", what, pm_string(a, what), list);
    return v;
}

/* A scalar result: the member's name; '' for the field's "not known yet"
 * value or a value outside the table (a header newer than the table). */
static mxArray* em_name(int e, int v) {
    const char* n = yeb_enum_name(e, v);
    return mxCreateString(n ? n : "");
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
    static const char* f[] = { "state", "what", "visible", "x", "y", "target_seq", "result", "err_mean", "err_max",
                               "message" };
    mxArray* s = mxCreateStructMatrix(1, 1, 10, f);
    char msg[sizeof c->message + 1];
    memcpy(msg, c->message, sizeof c->message);
    msg[sizeof c->message] = '\0';
    em_set(s, "state", em_name(YEB_CAL_STATE, c->state));
    em_set(s, "what", em_name(YEB_CAL_WHAT, c->what));   /* '' before the first cal_start */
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
    static const char* f[] = { "state", "record", "opens", "open_fails", "demoted",
                               "rt_filter", "samples", "events", "items", "link_gaps", "dropped", "clamped",
                               "no_sink", "marks", "marks_failed", "probes", "probe_timeouts", "probe_backoffs", "last_rx", "latency",
                               "latency_max", "busy", "bracket_minus_sdk", "measured_hz", "last_result", "bracket",
                               "sdk", "queued", "queue_events", "queue_dropped", "queue_max_used", "queue_capacity",
                               "stream_capacity", "stream_pending", "stream_dropped", "eyelink_mode",
                               "commands_failed" };
    yeye_stats st;
    yeb_queue* q = &t->b.q;
    mxArray* s;
    yeye_stats_get(t->b.e, &st);
    s = mxCreateStructMatrix(1, 1, (int)(sizeof f / sizeof f[0]), f);
    em_set(s, "state", em_name(YEB_STATE, st.state));
    em_set(s, "record", em_name(YEB_RECORD_STATE, st.record));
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
    em_set(s, "probe_backoffs", em_d((double)st.probe_backoffs));
    em_set(s, "last_rx", em_d(em_s(st.last_rx_ns)));
    em_set(s, "latency", em_d((double)st.latency_ns / 1e9));
    em_set(s, "latency_max", em_d((double)st.latency_max_ns / 1e9));
    em_set(s, "busy", em_d((double)st.busy_ns / 1e9));
    em_set(s, "bracket_minus_sdk", em_d((double)st.bracket_minus_sdk_ns / 1e9));
    em_set(s, "measured_hz", em_d(st.measured_hz));
    em_set(s, "last_result", em_name(YEB_ERROR_CODE, st.last_result));
    em_set(s, "eyelink_mode", em_d(st.eyelink_mode));
    em_set(s, "commands_failed", em_d(st.commands_failed));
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
    static const char* f[] = { "backend", "kind", "eyes", "rate_hz", "units", "pupil_unit",
                               "calibration", "dummy", "model", "lib", "lib_path", "scene_w", "scene_h", "serial", "role",
                               "address", "device", "fake", "is_open" };
    yeye_info i;
    mxArray* s;
    yeye_info_get(t->b.e, &i);
    s = mxCreateStructMatrix(1, 1, (int)(sizeof f / sizeof f[0]), f);
    em_set(s, "backend", em_name(YEB_BACKEND, t->b.e->d.backend));
    em_set(s, "kind", em_d(i.kind));
    /* the backend fills units at RUNNING; before it eyes 0 would read as
     * 'left', so the three fields it fills then are '' */
    em_set(s, "eyes", em_name(YEB_EYE, i.units ? i.eyes : -1));
    em_set(s, "rate_hz", em_d(i.rate_hz));
    em_set(s, "units", em_name(YEB_UNITS, i.units));
    em_set(s, "pupil_unit", em_name(YEB_PUPIL_UNIT, i.units ? i.pupil_unit : 0));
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
    em_set(s, "kind", em_name(YEB_KIND, src->kind));
    em_set(s, "tier", em_name(YEB_TIER, src->tier));
    em_set(s, "partial", mxCreateLogicalScalar(src->partial != 0));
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
    const mxArray* v;
    double x;
    memset(m, 0, sizeof *m);
    pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "mouse");
    if ((v = pm_field(s, "rate_hz"))) m->rate_hz = pm_int(v, "mouse.rate_hz");
    if ((v = pm_field(s, "eyes"))) m->eyes = yeb_mouse_eyes(em_enum(v, YEB_EYE, "mouse.eyes"));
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

/* The WEBCAM settings: yeye_cam_desc's fields, settle and capture in
 * seconds, cpus a vector of CPU numbers. 0 or [] takes the header's
 * default; the header checks the ranges. model_dir is mxMalloc'd for this
 * call, and the open copies it. ort_api_base is not bound
 * (docs/bindings.md). */
static void em_cam(const mxArray* s, yeye_cam_desc* cd) {
    static const char* const fields[] = { "model_dir", "max_w", "max_h", "threads", "settle", "capture", "ppd",
                                          "lambda", "max_rows", "image_mode", "cpus", "workers" };
    const mxArray* v;
    memset(cd, 0, sizeof *cd);
    pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "cam");
    if ((v = pm_field(s, "model_dir"))) {
        if (!mxIsChar(v)) pm_err("arg", "cam.model_dir must be a string");
        cd->model_dir = em_utf8(v);
    }
    if ((v = pm_field(s, "max_w"))) cd->max_w = pm_int(v, "cam.max_w");
    if ((v = pm_field(s, "max_h"))) cd->max_h = pm_int(v, "cam.max_h");
    if ((v = pm_field(s, "threads"))) cd->threads = pm_int(v, "cam.threads");
    if ((v = pm_field(s, "max_rows"))) cd->max_rows = pm_int(v, "cam.max_rows");
    if ((v = pm_field(s, "workers"))) cd->workers = pm_int(v, "cam.workers");
    if ((v = pm_field(s, "settle"))) cd->settle_ns = em_seconds(v, "cam.settle", EM_POS);
    if ((v = pm_field(s, "capture"))) cd->capture_ns = em_seconds(v, "cam.capture", EM_POS);
    if ((v = pm_field(s, "ppd"))) cd->ppd = em_mouse_f(v, "cam.ppd");
    if ((v = pm_field(s, "lambda"))) cd->lambda = em_mouse_f(v, "cam.lambda");
    if ((v = pm_field(s, "image_mode"))) cd->image_mode = pm_bool(v, "cam.image_mode") != 0;
    if ((v = pm_field(s, "cpus"))) {
        double c[1024];
        int n = pm_vector(v, "cam.cpus", c, 1024), i;
        for (i = 0; i < n; i++)
            if (c[i] != floor(c[i]) || yeb_cam_cpu(cd, c[i] >= 0 && c[i] < 1024 ? (long long)c[i] : -1) < 0)
                pm_err("arg", "cam.cpus: CPU numbers, integers 0 to 1023");
    }
}

/* A cell of strings for the desc (eyelink_restore, commands): one mxMalloc'd
 * string, a line each, as the header takes them (it copies them at open).
 * An entry that is empty or holds a line break would shift the header's
 * numbering; the rest is the header's to check. NULL for an empty cell. */
#define EM_LIST_MAX 16
static const char* em_strlist(const mxArray* v, const char* what) {
    size_t i, n, at = 0;
    char* out;
    if (!mxIsCell(v)) pm_err("arg", "%s: a cell array of strings", what);
    n = mxGetNumberOfElements(v);
    if (n > EM_LIST_MAX) pm_err("arg", "%s: at most %d entries", what, EM_LIST_MAX);
    if (n == 0) return NULL;
    out = (char*)mxMalloc(n * 256 + 1);
    for (i = 0; i < n; i++) {
        const mxArray* c = mxGetCell(v, (mwIndex)i);
        char* s;
        size_t k;
        if (!c || !mxIsChar(c)) pm_err("arg", "%s{%d}: a string", what, (int)i + 1);
        s = mxArrayToString(c);
        k = s ? strlen(s) : 0;
        if (k < 1 || k > 255 || memchr(s, '\n', k))
            pm_err("arg", "%s{%d}: 1 to 255 characters, no line break", what, (int)i + 1);
        memcpy(out + at, s, k);
        at += k;
        out[at++] = '\n';
    }
    out[at - 1] = '\0';
    return out;
}

static void cmd_open(mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    static const char* const fields[] = { "backend", "address", "port", "role", "device", "lib_path", "dummy",
                                          "screen", "gaze_events", "stream", "queue", "clock", "msg_offset", "probe",
                                          "max_width", "retry", "silent", "poll", "no_elevate", "neon_tcp", "fake",
                                          "serial", "mouse", "cam", "eyelink_restore", "commands" };
    const mxArray* s;
    const mxArray* v;
    yeye_desc d;
    yeye_mouse_desc md;
    yeye_cam_desc cd;
    em_eye* t;
    uint32_t stream = YEB_STREAM_DEFAULT, queue = YEB_QUEUE_DEFAULT;
    int fake = 0;
    char err[300];
    pm_nargs(nrhs, 2, "h = ysp_eye('open', struct('backend', 'eyelink' | 'pupil_neon' | 'pupil_core' | 'mouse' | 'webcam', ...))");
    s = prhs[1];
    pm_check_fields(s, fields, (int)(sizeof fields / sizeof fields[0]), "open");
    memset(&d, 0, sizeof d);
    if (!(v = pm_field(s, "backend")))
        pm_err("arg", "open: backend is required ('eyelink', 'pupil_neon', 'pupil_core', 'mouse' or 'webcam')");
    d.backend = em_enum(v, YEB_BACKEND, "backend");
    if ((v = pm_field(s, "mouse"))) {
        if (d.backend != YEYE_BACKEND_MOUSE) pm_err("arg", "mouse: only with backend 'mouse'");
        em_mouse(v, &md);
        d.mouse = &md;   /* the header copies the knobs at open */
    }
    if ((v = pm_field(s, "cam"))) {
        if (d.backend != YEYE_BACKEND_WEBCAM) pm_err("arg", "cam: only with backend 'webcam'");
        em_cam(v, &cd);
        d.cam = &cd;   /* the header copies it at open, model_dir too */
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
    if ((v = pm_field(s, "clock"))) d.clock = em_enum(v, YEB_CLOCK, "clock");
    if ((v = pm_field(s, "msg_offset"))) d.msg_offset = em_enum(v, YEB_MSG_OFFSET, "msg_offset");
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
    if ((v = pm_field(s, "eyelink_restore"))) d.eyelink_restore = em_strlist(v, "eyelink_restore");
    if ((v = pm_field(s, "commands"))) d.commands = em_strlist(v, "commands");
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
    /* the header's defaults (yeye_cam_desc: 0 = 1280 x 720) bound the
     * conversion's buffer; a larger frame is refused before it */
    t->max_w = d.cam && cd.max_w ? cd.max_w : 1280;
    t->max_h = d.cam && cd.max_h ? cd.max_h : 720;
    plhs[0] = pm_handle_out(pm_register(t));
}

/* ---- the webcam ------------------------------------------------------------------ */

/* MATLAB's H x W x 3 image (three column-major planes) to rows of RGB24, in
 * tiles of 32 x 32 pixels: both sides stay in L1. Measured against rows
 * outer and columns outer, gcc 12 -O2, i5-14500 P-core: 154 us at 640 x 480
 * and 484 us at 1280 x 720, 2.1 and 2.0 times faster than rows outer
 * (docs/bindings.md). */
#define EM_TILE 32
static void em_planes_to_rgb(const uint8_t* src, uint8_t* dst, size_t h, size_t w) {
    const uint8_t *r = src, *g = src + h * w, *b = src + 2 * h * w;
    size_t x0, y0, x, y;
    for (y0 = 0; y0 < h; y0 += EM_TILE) {
        size_t y1 = y0 + EM_TILE < h ? y0 + EM_TILE : h;
        for (x0 = 0; x0 < w; x0 += EM_TILE) {
            size_t x1 = x0 + EM_TILE < w ? x0 + EM_TILE : w;
            for (y = y0; y < y1; y++) {
                uint8_t* d = dst + (y * w + x0) * 3;
                for (x = x0; x < x1; x++, d += 3) {
                    d[0] = r[x * h + y];
                    d[1] = g[x * h + y];
                    d[2] = b[x * h + y];
                }
            }
        }
    }
}

static void em_cam_feed(em_eye* t, const mxArray* img, int64_t at) {
    const mwSize* dims;
    size_t h, w, need;
    yeye_frame f;
    int rc;
    if (!mxIsUint8(img) || mxIsComplex(img) || mxGetNumberOfDimensions(img) != 3)
        pm_err("arg", "cam_feed: the frame is an H x W x 3 uint8 RGB image");
    dims = mxGetDimensions(img);
    h = (size_t)dims[0];
    w = (size_t)dims[1];
    if (dims[2] != 3 || h < 1 || w < 1) pm_err("arg", "cam_feed: the frame is an H x W x 3 uint8 RGB image");
    f.w = w > (size_t)INT_MAX ? INT_MAX : (int)w;
    f.h = h > (size_t)INT_MAX ? INT_MAX : (int)h;
    f.pitch = w > (size_t)(INT_MAX / 3) ? INT_MAX : (int)(w * 3);
    f.format = YEYE_PIX_RGB24;
    f.t_ns = at;
    if (w <= (size_t)t->max_w && h <= (size_t)t->max_h) {
        need = h * w * 3;
        if (need > t->rgb_cap) {
            uint8_t* p = (uint8_t*)realloc(t->rgb, need);
            if (!p) pm_err("memory", "cam_feed: out of memory");
            t->rgb = p;
            t->rgb_cap = need;
        }
        em_planes_to_rgb((const uint8_t*)mxGetData(img), t->rgb, h, w);
        f.pixels = t->rgb;
    } else {
        /* too large: no conversion; the header refuses it unread and
         * counts it (cam_stats' refused), as for a Python frame */
        f.pixels = mxGetData(img);
    }
    rc = yeye_cam_feed(t->b.e, &f);
    if (rc < 0) {   /* the feed writes no message (any thread may call it) */
        pm_err(em_id(rc), "cam_feed: ysp_eye: %s%s", yeye_strerror(rc),
               rc == YEYE_ERR_NA ? " (the backend is not 'webcam')"
               : rc == YEYE_ERR_ARG ? " (the frame is larger than cam.max_w x max_h)"
               : rc == YEYE_ERR_STATE ? " (closed, or 'cam_lost' said the camera is gone)" : "");
    }
}

static mxArray* em_cam_stats(em_eye* t) {
    static const char* f[] = { "fed", "refused", "dropped", "processed", "faces", "lost", "stalls", "stalled_since",
                               "rows", "calibrated", "latency", "stages" };
    static const char* sf[] = { "n", "mean", "p50", "p99", "max" };
    yeye_cam_stats st;
    mxArray *s, *stages;
    int rc = yeb_cam_stats(&t->b, &st), k;
    if (rc < 0)
        pm_err(em_id(rc), "cam_stats: ysp_eye: %s%s", yeye_strerror(rc), rc == YEYE_ERR_NA ? " (the backend is not 'webcam')" : "");
    s = mxCreateStructMatrix(1, 1, (int)(sizeof f / sizeof f[0]), f);
    em_set(s, "fed", em_d((double)st.fed));
    em_set(s, "refused", em_d((double)st.refused));
    em_set(s, "dropped", em_d((double)st.dropped));
    em_set(s, "processed", em_d((double)st.processed));
    em_set(s, "faces", em_d((double)st.faces));
    em_set(s, "lost", em_d((double)st.lost));
    em_set(s, "stalls", em_d((double)st.stalls));
    /* NaN: no stall in progress */
    em_set(s, "stalled_since", em_d(st.stalled_since ? (double)st.stalled_since / 1e9 : mxGetNaN()));
    em_set(s, "rows", em_d(st.rows));
    em_set(s, "calibrated", mxCreateLogicalScalar(st.calibrated));
    em_set(s, "latency", em_d((double)st.latency_ns / 1e9));
    stages = mxCreateStructMatrix(1, 1, YEYE_CAM_STAGES, (const char**)yeb_cam_stages);
    for (k = 0; k < YEYE_CAM_STAGES; k++) {
        const yeye_cam_stage* g = &st.stage[k];
        mxArray* one = mxCreateStructMatrix(1, 1, 5, sf);
        em_set(one, "n", em_d((double)g->n));
        em_set(one, "mean", em_d(g->mean_ms / 1e3));
        em_set(one, "p50", em_d(g->p50_ms / 1e3));
        em_set(one, "p99", em_d(g->p99_ms / 1e3));
        em_set(one, "max", em_d(g->max_ms / 1e3));
        mxSetFieldByNumber(stages, 0, k, one);
    }
    em_set(s, "stages", stages);
    return s;
}

/* ---- constants and the fake ---------------------------------------------------- */

/* The numbers of the numeric arrays only ('newest_row', the samples' flags,
 * the events' fields): every other enum is a name in and out. One struct per
 * set, named as the Python class, its fields the upper-case names, so
 * c.EyeControl.FIXATION is ysp.eye.EyeControl.FIXATION. */
static mxArray* em_constants(void) { return pm_enum_constants(yeb_enums, YEB_N_ENUMS); }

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
            pm_err(em_id(rc), "mark: ysp_eye: %s%s", yeye_strerror(rc),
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
            char* st = mxIsChar(prhs[5]) ? pm_string(prhs[5], "state") : NULL;
            if (st && pm_lower_eq(st, "blink")) flags = YEYE_FEED_BLINK;
            else if (st && pm_lower_eq(st, "lost")) flags = YEYE_FEED_LOST;
            else pm_err("arg", "state: a name, 'blink' or 'lost'");
        }
        rc = yeye_mouse_feed(t->b.e, (float)pm_scalar(prhs[2], "x"), (float)pm_scalar(prhs[3], "y"), at, flags);
        if (rc < 0) {   /* the feed writes no message (any thread may call it) */
            pm_err(em_id(rc), "mouse_feed: ysp_eye: %s%s", yeye_strerror(rc),
                   rc == YEYE_ERR_NA ? " (the backend is not 'mouse')"
                   : rc == YEYE_ERR_ARG ? " (x, y finite and within 1e7 px unless 'blink' or 'lost')"
                   : rc == YEYE_ERR_FULL ? " (1024 feeds wait for the reader)" : "");
        }
        return;
    }
    if (strcmp(cmd, "cam_feed") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        pm_nargs(nrhs, 3, "ysp_eye('cam_feed', h, img, [t])");
        em_cam_feed(t, prhs[2], nrhs > 3 && !mxIsEmpty(prhs[3]) ? em_seconds(prhs[3], "t", 0) : 0);
        return;
    }
    if (strcmp(cmd, "cam_stats") == 0) { plhs[0] = em_cam_stats(em_open_get(prhs[1])); return; }
    if (strcmp(cmd, "cam_lost") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int rc = yeye_cam_lost(t->b.e, nrhs > 2 && !mxIsEmpty(prhs[2]) ? pm_string(prhs[2], "why") : NULL);
        if (rc < 0)
            pm_err(em_id(rc), "cam_lost: ysp_eye: %s%s", yeye_strerror(rc), rc == YEYE_ERR_NA ? " (the backend is not 'webcam')" : "");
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
    if (strcmp(cmd, "eyelink_read") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        char reply[256];
        int64_t timeout;
        int rc;
        pm_nargs(nrhs, 3, "value = ysp_eye('eyelink_read', h, name, [timeout])");
        timeout = em_opt_timeout(nrhs, prhs, 3, YRT_S(1), 0);
        rc = yeye_eyelink_read(t->b.e, pm_string(prhs[2], "name"), reply, sizeof reply, timeout);
        if (rc < 0) em_fail(t, "eyelink_read", rc);
        plhs[0] = timeout == 0 ? mxCreateDoubleMatrix(0, 0, mxREAL) : mxCreateString(reply);
        return;
    }
    if (strcmp(cmd, "pupil_core_notify") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        const void* p = NULL;
        size_t n = 0;
        int64_t timeout;
        int rc;
        pm_nargs(nrhs, 3, "ysp_eye('pupil_core_notify', h, subject, [payload], [timeout])");
        if (nrhs > 3 && !mxIsEmpty(prhs[3])) p = pm_bytes_in(prhs[3], "payload", &n);
        timeout = em_opt_timeout(nrhs, prhs, 4, YRT_S(1), 0);
        rc = yeye_pupil_core_notify(t->b.e, pm_string(prhs[2], "subject"), p, n, timeout);
        if (rc < 0) em_fail(t, "pupil_core_notify", rc);
        return;
    }
    if (strcmp(cmd, "eyelink_saved") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        int n = t->b.e->rs_n, k, rc;
        mxArray *names = mxCreateCellMatrix(1, (mwSize)n), *vals = mxCreateCellMatrix(1, (mwSize)n);
        char value[YEYE_EYELINK_VALUE_MAX];
        for (k = 0; k < n; k++) {
            rc = yeye_eyelink_saved(t->b.e, k, value, sizeof value);
            if (rc == YEYE_ERR_STATE) {
                mxDestroyArray(names);
                mxDestroyArray(vals);
                pm_err(em_id(rc), "eyelink_saved: the first connect has not read them yet");
            }
            mxSetCell(names, (mwIndex)k, mxCreateString(t->b.e->rs_name[k]));
            mxSetCell(vals, (mwIndex)k, rc == YEYE_OK ? mxCreateString(value) : mxCreateDoubleMatrix(0, 0, mxREAL));
        }
        plhs[0] = vals;
        if (nlhs > 1) plhs[1] = names;
        else mxDestroyArray(names);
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
        plhs[0] = em_name(YEB_RECORD_STATE, t->opened ? yeye_record_state(t->b.e) : YEYE_RECORD_OFF);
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
        em_eye* t = em_open_get(prhs[1]);
        double x = 0.0, y = 0.0;
        int what, rc;
        pm_nargs(nrhs, 3, "ysp_eye('cal_start', h, what, [x, y])");
        what = em_enum(prhs[2], YEB_CAL_WHAT, "what");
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
    /* false, not an error, when the target is no longer shown: the
     * procedure can move on between the poll and the flip */
    if (strcmp(cmd, "cal_shown") == 0) {
        em_eye* t = em_open_get(prhs[1]);
        uint32_t seq;
        int64_t onset;
        int rc;
        pm_nargs(nrhs, 4, "ok = ysp_eye('cal_shown', h, target_seq, onset)");
        seq = em_u32(prhs[2], "target_seq");
        onset = em_seconds(prhs[3], "onset", EM_POS);
        if (seq == 0) pm_err("arg", "target_seq: 1 to 2^32 - 1");
        if (onset <= 0) pm_err("arg", "onset: seconds on ysp_eye('now'), > 0");
        rc = yeye_cal_shown(t->b.e, seq, onset);
        if (rc < 0 && rc != YEYE_ERR_STATE)
            /* yeye_cal_shown writes no message (any thread may call it) */
            pm_err(em_id(rc), "cal_shown: ysp_eye: %s%s", yeye_strerror(rc),
                   rc == YEYE_ERR_NA ? " (the backend draws no targets: Core, Neon)" : "");
        plhs[0] = mxCreateLogicalScalar(rc == YEYE_OK);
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
        plhs[0] = em_name(YEB_STATE, yeye_state(t->b.e));
        return;
    }
    if (strcmp(cmd, "error") == 0) {
        em_eye* t = em_get(prhs[1]);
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
