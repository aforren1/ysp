/* ysp_eye_ext.c - CPython extension wrapping ysp/eye.h (module ysp.eye)
 *
 *     import ysp.eye as ye
 *     eye = ye.Tracker("eyelink", screen=(1920, 1080))   # or "neon", "core"
 *     if not eye.wait_running(10.0): raise SystemExit(eye.error)
 *     eye.file_open("S01.edf"); eye.record_start()
 *     s = eye.newest()                     # the newest Sample, or None
 *     if s and s.flags & ye.LEFT: place(s.x_left, s.y_left)
 *     eye.mark("TARGET_ON", flip_onset)    # seconds on ye.now()
 *     cols = eye.samples()                 # every sample since the last call
 *     for e in eye.events(): ...           # fixations, saccades, blinks
 *     eye.record_stop(); eye.file_close()
 *     eye.file_receive("", "data/S01.edf"); eye.close()
 *
 * UNITS: every time is float seconds, as in every ysp binding; the C API
 * takes int64 ns, and the conversion happens here, rounded to the nearest
 * ns. The exact ns is beside each absolute time (t_ns, dev_ns).
 *
 * THREADS: each Tracker has the header's reader thread and, during a
 * connect, its helper. Neither takes the GIL nor calls Python: events wait
 * in a C ring (ysp_eye_bind.h) that events() and wait() empty, samples in
 * the header's stream ring that samples() empties, and the newest sample in
 * the header's lock-free slot. Calls that wait (wait_running, wait,
 * command, record, file and close) release the GIL. The binding starts no
 * thread of its own.
 *
 * LIFETIME: the counters below (opened, closing, users) change with the
 * GIL held. A call that releases the GIL counts itself in `users`; close()
 * marks the tracker closing, waits for those calls to leave, then runs
 * yeye_close() without the GIL. A call that keeps the GIL from its check to
 * its end needs no count: close() cannot start meanwhile. wait() and
 * wait_running() wait in 50 ms slices and leave at a close; a request
 * (command, record_*, file_*) cannot be cut short (the header's request
 * slot has no abort), so close() waits for it up to its timeout. Every open
 * Tracker is closed at the interpreter's exit (atexit), so a recording
 * stops and the tracker's file closes even when a script ends without
 * close().
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030A0000   /* the CPython 3.10+ stable ABI */
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include "ysp_eye_bind.h"

#include <limits.h>
#include <math.h>
#include <string.h>

static PyObject* EyError;
static PyObject* EyClosed;
static PyTypeObject* EySampleType;
static PyTypeObject* EyEventType;
static PyTypeObject* EyCalType;
static PyObject* EyTrackerType;
static PyObject* EyArrayType;   /* array.array */

/* Trackers open on the fake (the GIL's). */
static int g_fake_users = 0;

/* ---- seconds ---------------------------------------------------------------- */

#define EY_S_INF 1   /* math.inf is allowed; *out = INT64_MAX */
#define EY_S_POS 2   /* a positive value never rounds to 0 */

/* Python seconds to int64 ns, rounded to the nearest ns: the whole seconds
 * convert exactly and only the fraction is scaled. Negative and NaN are
 * refused before the C call. */
static int ey_seconds(PyObject* o, const char* what, int flags, int64_t* out) {
    double s = PyFloat_AsDouble(o);
    double whole;
    int64_t ns;
    if (s == -1.0 && PyErr_Occurred()) return -1;
    if (!(s >= 0)) {
        PyErr_Format(PyExc_ValueError, "%s: seconds, >= 0 (not NaN)", what);
        return -1;
    }
    if (s == HUGE_VAL) {
        if (flags & EY_S_INF) { *out = INT64_MAX; return 0; }
        PyErr_Format(PyExc_ValueError, "%s: seconds, finite", what);
        return -1;
    }
    if (s >= 9223372036.0) {
        PyErr_Format(PyExc_OverflowError, "%s: seconds, < 9223372036 (int64 ns)", what);
        return -1;
    }
    whole = floor(s);
    ns = (int64_t)whole * 1000000000 + (int64_t)llround((s - whole) * 1e9);
    if (ns == 0 && s > 0 && (flags & EY_S_POS)) ns = 1;
    *out = ns;
    return 0;
}

static PyObject* ey_s(int64_t ns) {
    if (ns == INT64_MAX) return PyFloat_FromDouble(HUGE_VAL);
    return PyFloat_FromDouble((double)ns / 1e9);
}

/* An error with (message, code) as its args. */
static PyObject* ey_fail(PyObject* exc, int code, const char* msg) {
    PyObject* v = Py_BuildValue("(si)", msg && msg[0] ? msg : yeye_strerror(code), code);
    if (v) { PyErr_SetObject(exc, v); Py_DECREF(v); }
    return NULL;
}

/* ---- the structseqs ------------------------------------------------------------ */

static PyStructSequence_Field ey_sample_fields[] = {
    { "t",           "the sample's time, seconds on the ysp_rt clock (now())" },
    { "t_ns",        "the same time, exact int ns" },
    { "dev_ns",      "the device's own clock, int ns" },
    { "x_left",      "left eye's gaze x (NaN when invalid)" },
    { "y_left",      "left eye's gaze y" },
    { "x_right",     "right eye's gaze x" },
    { "y_right",     "right eye's gaze y" },
    { "pupil_left",  "left pupil, info()['pupil_unit']" },
    { "pupil_right", "right pupil" },
    { "q_left",      "left eye's quality (Core: confidence); NaN = none" },
    { "q_right",     "right eye's quality" },
    { "ppd_x",       "EyeLink and the mouse emulation: pixels per degree at the gaze; NaN otherwise" },
    { "ppd_y",       "EyeLink and the mouse emulation: pixels per degree at the gaze; NaN otherwise" },
    { "seq",         "the sample's number since the open, from 1" },
    { "flags",       "LEFT, RIGHT, MAPPED, SDK_TIME, HOST_TIME" },
    { "unc",         "the time's uncertainty, seconds (unc_us)" },
    { NULL, NULL }
};

static PyStructSequence_Desc ey_sample_desc = {
    "ysp.eye.Sample",
    "One gaze sample (yeye_sample). t is seconds on the ysp_rt clock, t_ns the exact int ns; "
    "_left is the C index 0, _right index 1.",
    ey_sample_fields,
    16
};

#define EY_NSAMPLE 16

static PyObject* ey_sample(const yeye_sample* s) {
    PyObject* o = PyStructSequence_New(EySampleType);
    PyObject* v[EY_NSAMPLE];
    int i;
    if (!o) return NULL;
    v[0] = PyFloat_FromDouble((double)s->t / 1e9);
    v[1] = PyLong_FromLongLong((long long)s->t);
    v[2] = PyLong_FromLongLong((long long)s->dev_ns);
    v[3] = PyFloat_FromDouble((double)s->x[0]);
    v[4] = PyFloat_FromDouble((double)s->y[0]);
    v[5] = PyFloat_FromDouble((double)s->x[1]);
    v[6] = PyFloat_FromDouble((double)s->y[1]);
    v[7] = PyFloat_FromDouble((double)s->pupil[0]);
    v[8] = PyFloat_FromDouble((double)s->pupil[1]);
    v[9] = PyFloat_FromDouble((double)s->q[0]);
    v[10] = PyFloat_FromDouble((double)s->q[1]);
    v[11] = PyFloat_FromDouble((double)s->ppd_x);
    v[12] = PyFloat_FromDouble((double)s->ppd_y);
    v[13] = PyLong_FromUnsignedLong((unsigned long)s->seq);
    v[14] = PyLong_FromLong((long)s->flags);
    v[15] = PyFloat_FromDouble((double)s->unc_us * 1e-6);
    for (i = 0; i < EY_NSAMPLE; i++) {
        if (!v[i]) {
            int k;
            for (k = 0; k < EY_NSAMPLE; k++) Py_XDECREF(v[k]);
            Py_DECREF(o);
            return NULL;
        }
    }
    for (i = 0; i < EY_NSAMPLE; i++) PyStructSequence_SetItem(o, i, v[i]);   /* steals */
    return o;
}

/* ysp/input.h's yin_event, in the layout ysp.box, ysp.device and
 * ysp.response share (docs/bindings.md, "The input event"). */
static PyStructSequence_Field ey_event_fields[] = {
    { "t",       "the event's time, seconds on the ysp_rt clock (now())" },
    { "t_ns",    "the same time, exact int ns" },
    { "device",  "the tracker's device index (yin_event.device)" },
    { "control", "EYE_GAZE, EYE_FIXATION, EYE_SACCADE, EYE_BLINK" },
    { "code",    "the eye: EYE_LEFT, EYE_RIGHT, EYE_BOTH" },
    { "mods",    "EV_ONLINE: the tracker's online detector (Pupil Core)" },
    { "kind",    "KIND_EYE" },
    { "type",    "PRESS (start), RELEASE (end), SAMPLE, PROXIMITY" },
    { "flags",   "DEVTICKS" },
    { "stamp",   "TIER_*; 0: the source's" },
    { "unc",     "this event's uncertainty, seconds (unc_us)" },
    { "x",       "gaze x (FIXATION PRESS: start; RELEASE: mean)" },
    { "y",       "gaze y" },
    { "value",   "pupil, or a saccade's peak velocity (deg/s), or PROXIMITY's 0 and 1" },
    { "aux",     "extra value" },
    { "ticks",   "the device clock in us, low 32 bits (with DEVTICKS)" },
    { NULL, NULL }
};

static PyStructSequence_Desc ey_event_desc = {
    "ysp.eye.Event",
    "One input event (ysp/input.h yin_event). t is seconds on the ysp_rt clock; t_ns the exact int ns.",
    ey_event_fields,
    16
};

static PyObject* ey_event(const yin_event* e) {
    PyObject* o = PyStructSequence_New(EyEventType);
    PyObject* v[16];
    int i;
    if (!o) return NULL;
    v[0] = PyFloat_FromDouble((double)e->t / 1e9);
    v[1] = PyLong_FromLongLong((long long)e->t);
    v[2] = PyLong_FromUnsignedLong((unsigned long)e->device);
    v[3] = PyLong_FromUnsignedLong((unsigned long)e->control);
    v[4] = PyLong_FromUnsignedLong((unsigned long)e->code);
    v[5] = PyLong_FromLong((long)e->mods);
    v[6] = PyLong_FromLong((long)e->kind);
    v[7] = PyLong_FromLong((long)e->type);
    v[8] = PyLong_FromLong((long)e->flags);
    v[9] = PyLong_FromLong((long)e->stamp);
    v[10] = PyFloat_FromDouble((double)e->unc_us * 1e-6);
    v[11] = PyFloat_FromDouble((double)e->x);
    v[12] = PyFloat_FromDouble((double)e->y);
    v[13] = PyFloat_FromDouble((double)e->value);
    v[14] = PyFloat_FromDouble((double)e->aux);
    v[15] = PyLong_FromUnsignedLong((unsigned long)e->ticks);
    for (i = 0; i < 16; i++) {
        if (!v[i]) {
            int k;
            for (k = 0; k < 16; k++) Py_XDECREF(v[k]);
            Py_DECREF(o);
            return NULL;
        }
    }
    for (i = 0; i < 16; i++) PyStructSequence_SetItem(o, i, v[i]);
    return o;
}

static PyStructSequence_Field ey_cal_fields[] = {
    { "state",      "CAL_IDLE, CAL_STARTING, CAL_SETUP, CAL_TARGET, CAL_RESULT, CAL_DONE, CAL_FAILED, CAL_ABORTED" },
    { "state_name", "the state's name" },
    { "what",       "CAL_CALIBRATE, CAL_VALIDATE, CAL_DRIFT" },
    { "visible",    "a target to draw at x, y" },
    { "x",          "the target, through the tracker's map (display px with screen=)" },
    { "y",          "the target" },
    { "target_seq", "+1 at each new target position" },
    { "result",     "the tracker's code (EyeLink: 0 OK, 1 poor, 27 aborted, -1 failed)" },
    { "err_mean",   "mean error, degrees, from the tracker's message; NaN = none" },
    { "err_max",    "maximum error, degrees; NaN = none" },
    { "message",    "the tracker's message" },
    { NULL, NULL }
};

static PyStructSequence_Desc ey_cal_desc = {
    "ysp.eye.Cal",
    "The calibration's state (yeye_cal). At CAL_RESULT keep the result with cal_accept() or discard it with "
    "cal_stop().",
    ey_cal_fields,
    11
};

static PyObject* ey_cal(const yeye_cal* c) {
    PyObject* o = PyStructSequence_New(EyCalType);
    PyObject* v[11];
    int i;
    if (!o) return NULL;
    v[0] = PyLong_FromLong(c->state);
    v[1] = PyUnicode_FromString(yeb_cal_state_name(c->state));
    v[2] = PyLong_FromLong(c->what);
    v[3] = PyBool_FromLong(c->visible);
    v[4] = PyFloat_FromDouble((double)c->x);
    v[5] = PyFloat_FromDouble((double)c->y);
    v[6] = PyLong_FromUnsignedLong((unsigned long)c->target_seq);
    v[7] = PyLong_FromLong(c->result);
    v[8] = PyFloat_FromDouble((double)c->err_mean);
    v[9] = PyFloat_FromDouble((double)c->err_max);
    v[10] = PyUnicode_DecodeUTF8(c->message, (Py_ssize_t)strnlen(c->message, sizeof c->message), "replace");
    for (i = 0; i < 11; i++) {
        if (!v[i]) {
            int k;
            for (k = 0; k < 11; k++) Py_XDECREF(v[k]);
            Py_DECREF(o);
            return NULL;
        }
    }
    for (i = 0; i < 11; i++) PyStructSequence_SetItem(o, i, v[i]);
    return o;
}

/* ---- Tracker ------------------------------------------------------------------- */

typedef struct TrackerObject {
    PyObject_HEAD
    yeb_eye* b;                      /* NULL before a successful open     */
    int      opened;                 /* the GIL's                          */
    int      closing;                /* the GIL's                          */
    int      users;                  /* the GIL's: calls inside without it */
    int      draining;               /* the GIL's: samples() is building   */
    struct TrackerObject* next;      /* the open list, for the exit        */
} TrackerObject;

#define TR(self) ((TrackerObject*)(self))

static TrackerObject* g_open = NULL;   /* borrowed: a Tracker leaves at its close */

static void tr_link(TrackerObject* t) { t->next = g_open; g_open = t; }
static void tr_unlink(TrackerObject* t) {
    TrackerObject** pp = &g_open;
    while (*pp) {
        if (*pp == t) { *pp = t->next; t->next = NULL; return; }
        pp = &(*pp)->next;
    }
}

static void ey_nap_nogil(int64_t ns) {
    Py_BEGIN_ALLOW_THREADS
    (void)yrt_sleep_until(yrt_now_ns() + ns, 0);
    Py_END_ALLOW_THREADS
}

/* A close on another thread ends first; then the handle is open or closed. */
static void tr_settle(TrackerObject* t) {
    while (t->closing) ey_nap_nogil(YRT_MS(1));
}

/* For a call that keeps the GIL: 0 open, -1 closed (Closed raised). */
static int tr_check(TrackerObject* t) {
    if (t->b && t->closing) tr_settle(t);
    if (!t->b || !t->opened) {
        ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is closed");
        return -1;
    }
    return 0;
}

/* For a call that releases the GIL: as tr_check, and counted. */
static int tr_enter(TrackerObject* t) {
    if (tr_check(t) < 0) return -1;
    t->users++;
    return 0;
}
static void tr_leave(TrackerObject* t) { t->users--; }

/* PyErr_CheckSignals() for a counted call. The count drops around it: a
 * handler that calls close() would otherwise wait for its own count. -1
 * with the handler's exception; 1 when the tracker closed or is closing
 * (the caller leaves without touching the handle); 0 to go on, counted. */
static int tr_signals(TrackerObject* t) {
    int rc;
    t->users--;
    rc = PyErr_CheckSignals();
    if (rc < 0) return -1;
    if (t->closing || !t->opened) return 1;
    t->users++;
    return 0;
}

static void tr_close(TrackerObject* t) {
    yeb_eye* b = t->b;
    if (!b || !t->opened) return;
    if (t->closing) { tr_settle(t); return; }
    t->closing = 1;
    while (t->users > 0) ey_nap_nogil(YRT_MS(1));
    tr_unlink(t);
    Py_BEGIN_ALLOW_THREADS
    yeb_close(b);
    Py_END_ALLOW_THREADS
    if (b->fake) g_fake_users--;
    t->opened = 0;
    t->closing = 0;
}

static int ey_choice(PyObject* o, const char* what, const char* const* names, const int* values, int n, int* out) {
    int i;
    if (PyLong_Check(o)) {
        long v = PyLong_AsLong(o);
        if (v == -1 && PyErr_Occurred()) return -1;
        for (i = 0; i < n; i++)
            if (values[i] == v) { *out = (int)v; return 0; }
    } else if (PyUnicode_Check(o)) {
        const char* s = PyUnicode_AsUTF8AndSize(o, NULL);
        if (!s) return -1;
        for (i = 0; i < n; i++)
            if (strcmp(s, names[i]) == 0) { *out = values[i]; return 0; }
    }
    {
        char list[160];
        size_t len = 0;
        list[0] = '\0';
        for (i = 0; i < n && len + 1 < sizeof list; i++)
            len += (size_t)snprintf(list + len, sizeof list - len, "%s'%s'", i ? ", " : "", names[i]);
        PyErr_Format(PyExc_ValueError, "%s: one of %s, or its constant", what, list);
    }
    return -1;
}

/* An optional unsigned 32-bit integer: None or omitted keeps *out. The
 * 'I' format wraps -1 and 2**32 + n silently. */
static int ey_u32(PyObject* o, const char* what, unsigned int* out) {
    long long v;
    if (!o || o == Py_None) return 0;
    if (!PyLong_Check(o)) { PyErr_Format(PyExc_TypeError, "%s: an int", what); return -1; }
    v = PyLong_AsLongLong(o);
    if (v == -1 && PyErr_Occurred()) {
        if (!PyErr_ExceptionMatches(PyExc_OverflowError)) return -1;
        PyErr_Clear();
        v = -1;
    }
    if (v < 0 || v > 0xFFFFFFFFLL) { PyErr_Format(PyExc_ValueError, "%s: 0 to 2**32 - 1", what); return -1; }
    *out = (unsigned int)v;
    return 0;
}

/* An optional time: None or omitted keeps the C default (0). */
static int ey_opt_s(PyObject* o, const char* what, int flags, int64_t* out) {
    if (!o || o == Py_None) return 0;
    if (ey_seconds(o, what, flags, out) < 0) return -1;
    if (*out == 0) {
        PyErr_Format(PyExc_ValueError, "%s: > 0 (None for the default)", what);
        return -1;
    }
    return 0;
}

/* The MOUSE knobs from a dict (yeye_mouse_desc's fields; the times in
 * seconds). An unknown key is an error: a misspelled knob would otherwise
 * run with its default. The header checks the ranges. */
static int ey_mouse(PyObject* o, yeye_mouse_desc* m) {
    static const char* const keys[] = { "rate_hz", "eyes", "ppd", "noise_px", "offset_x", "offset_y", "dropout",
                                        "latency", "clock_offset", "drift_ppm", "sacc_deg_s", "vel_window", "seed" };
    static const char* const enames[] = { "both", "left", "right" };
    static const int evals[] = { YEYE_LEFT | YEYE_RIGHT, YEYE_LEFT, YEYE_RIGHT };
    PyObject *k, *v;
    Py_ssize_t pos = 0;
    int i;
    memset(m, 0, sizeof *m);
    if (!PyDict_Check(o)) { PyErr_SetString(PyExc_TypeError, "mouse: a dict of knobs"); return -1; }
    while (PyDict_Next(o, &pos, &k, &v)) {
        const char* name = PyUnicode_Check(k) ? PyUnicode_AsUTF8AndSize(k, NULL) : NULL;
        double f;
        if (!name) {
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "mouse: the keys are str");
            return -1;
        }
        for (i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if (strcmp(name, keys[i]) == 0) break;
        if (i == (int)(sizeof keys / sizeof keys[0])) {
            PyErr_Format(PyExc_ValueError, "mouse: no knob '%s'", name);
            return -1;
        }
        if (i == 1) {
            int e;
            if (ey_choice(v, "mouse['eyes']", enames, evals, 3, &e) < 0) return -1;
            m->eyes = (uint32_t)e;
            continue;
        }
        if (i == 0 || i == 12) {
            long long n;
            if (!PyLong_Check(v)) { PyErr_Format(PyExc_TypeError, "mouse['%s']: an int", name); return -1; }
            if (i == 12) {
                unsigned long long u = PyLong_AsUnsignedLongLong(v);
                if (u == (unsigned long long)-1 && PyErr_Occurred()) return -1;
                m->seed = (uint64_t)u;
                continue;
            }
            n = PyLong_AsLongLong(v);
            if (n == -1 && PyErr_Occurred()) return -1;
            m->rate_hz = n < -1 ? -1 : n > 1000000 ? 1000000 : (int)n;   /* out of range either way */
            continue;
        }
        f = PyFloat_AsDouble(v);
        if (f == -1.0 && PyErr_Occurred()) return -1;
        /* a value that converts to 0 would run with the knob's default */
        if (i == 7 || i == 8 || i == 11) {   /* seconds */
            int64_t ns;
            if (!(fabs(f) < 1e9)) { PyErr_Format(PyExc_ValueError, "mouse['%s']: seconds, finite", name); return -1; }
            ns = (int64_t)llround(f * 1e9);
            if (f != 0.0 && ns == 0) {
                PyErr_Format(PyExc_ValueError, "mouse['%s']: 0 or at least 1 ns", name);
                return -1;
            }
            if (i == 7) m->latency_ns = ns;
            else if (i == 8) m->clock_offset_ns = ns;
            else m->vel_window_ns = ns;
        } else if (i == 9) m->drift_ppm = f;
        else {
            float* dst = i == 2 ? &m->ppd : i == 3 ? &m->noise_px : i == 4 ? &m->offset_x : i == 5 ? &m->offset_y
                       : i == 6 ? &m->dropout : &m->sacc_deg_s;
            if (f != 0.0 && (float)f == 0.0f) {
                PyErr_Format(PyExc_ValueError, "mouse['%s']: below a float's range (0 or at least 1e-38)", name);
                return -1;
            }
            *dst = (float)f;
        }
    }
    return 0;
}

static int Tracker_init(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "backend", "address", "port", "role", "device", "lib_path", "dummy", "screen",
                          "gaze_events", "stream", "queue", "clock", "msg_offset", "probe", "max_width", "retry",
                          "silent", "poll", "no_elevate", "neon_tcp", "fake", "serial", "mouse", NULL };
    static const char* const bnames[] = { "eyelink", "neon", "core", "pupil_neon", "pupil_core", "mouse" };
    static const int bvals[] = { YEYE_BACKEND_EYELINK, YEYE_BACKEND_PUPIL_NEON, YEYE_BACKEND_PUPIL_CORE,
                                 YEYE_BACKEND_PUPIL_NEON, YEYE_BACKEND_PUPIL_CORE, YEYE_BACKEND_MOUSE };
    static const char* const cnames[] = { "bracket", "sdk" };
    static const int cvals[] = { YEYE_CLOCK_BRACKET, YEYE_CLOCK_SDK };
    static const char* const mnames[] = { "text", "exectime" };
    static const int mvals[] = { YEYE_MSG_TEXT, YEYE_MSG_EXECTIME };
    TrackerObject* t = TR(self);
    PyObject *backend_o, *screen_o = NULL, *clock_o = NULL, *msg_o = NULL, *probe_o = NULL, *mw_o = NULL,
             *retry_o = NULL, *silent_o = NULL, *poll_o = NULL, *mouse_o = NULL;
    const char *address = NULL, *role = NULL, *lib_path = NULL, *serial = NULL;
    int port = 0, dummy = 0, gaze_events = 0, no_elevate = 0, neon_tcp = 0, fake = 0, rc;
    unsigned int device = 1, stream = YEB_STREAM_DEFAULT, queue = YEB_QUEUE_DEFAULT;
    PyObject *device_o = NULL, *stream_o = NULL, *queue_o = NULL;
    yeye_desc d;
    yeye_mouse_desc md;
    yeb_eye* b;
    char err[300];

    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|$zizOzpOpOOOOOOOOOpppzO", kw, &backend_o, &address, &port, &role,
                                     &device_o, &lib_path, &dummy, &screen_o, &gaze_events, &stream_o, &queue_o, &clock_o,
                                     &msg_o, &probe_o, &mw_o, &retry_o, &silent_o, &poll_o, &no_elevate, &neon_tcp,
                                     &fake, &serial, &mouse_o))
        return -1;
    if (t->b) { PyErr_SetString(EyError, "Tracker: already opened; make a new Tracker"); return -1; }
    memset(&d, 0, sizeof d);
    if (ey_choice(backend_o, "backend", bnames, bvals, 6, &d.backend) < 0) return -1;
    if (mouse_o && mouse_o != Py_None) {
        if (d.backend != YEYE_BACKEND_MOUSE) {
            PyErr_SetString(PyExc_ValueError, "mouse: only with backend 'mouse'");
            return -1;
        }
        if (ey_mouse(mouse_o, &md) < 0) return -1;
        d.mouse = &md;   /* the header copies the knobs at open */
    }
    if (clock_o && clock_o != Py_None && ey_choice(clock_o, "clock", cnames, cvals, 2, &d.clock) < 0) return -1;
    if (msg_o && msg_o != Py_None && ey_choice(msg_o, "msg_offset", mnames, mvals, 2, &d.msg_offset) < 0) return -1;
    if (ey_u32(device_o, "device", &device) < 0 || ey_u32(stream_o, "stream", &stream) < 0 ||
        ey_u32(queue_o, "queue", &queue) < 0)
        return -1;
    if (port < 0 || port > 65535) { PyErr_SetString(PyExc_ValueError, "port: 0 to 65535 (0: the default)"); return -1; }
    if (device < 1) { PyErr_SetString(PyExc_ValueError, "device: > 0 (yin_event.device; 0 means unknown)"); return -1; }
    if (stream && (stream < 2 || stream > YEB_STREAM_MAX || (stream & (stream - 1)))) {
        PyErr_Format(PyExc_ValueError, "stream: 0 (no ring) or a power of two, 2 to %u samples", YEB_STREAM_MAX);
        return -1;
    }
    if (queue < 1 || queue > YEB_QUEUE_MAX) {
        PyErr_Format(PyExc_ValueError, "queue: 1 to %u events", YEB_QUEUE_MAX);
        return -1;
    }
    d.address = address;
    d.port = port;
    d.role = role;
    d.device = device;
    d.lib_path = lib_path;
    d.dummy = dummy ? true : false;
    d.gaze_events = gaze_events ? true : false;
    d.no_elevate = no_elevate ? true : false;
    d.neon_tcp = neon_tcp ? true : false;
    d.serial = serial;
    if (screen_o && screen_o != Py_None) {
        int w, h;
        if (!PyArg_ParseTuple(screen_o, "ii;screen: a (width, height) tuple of display pixels", &w, &h)) return -1;
        if (w < 1 || h < 1 || w > 32767 || h > 32767) {
            PyErr_SetString(PyExc_ValueError, "screen: (width, height), 1 to 32767 each");
            return -1;
        }
        d.screen_w = w;
        d.screen_h = h;
    }
    if (ey_opt_s(probe_o, "probe", EY_S_POS, &d.probe_ns) < 0 || ey_opt_s(mw_o, "max_width", EY_S_POS, &d.max_width_ns) < 0 ||
        ey_opt_s(retry_o, "retry", EY_S_POS, &d.retry_ns) < 0 || ey_opt_s(poll_o, "poll", EY_S_POS, &d.poll_ns) < 0)
        return -1;
    if (silent_o && silent_o != Py_None) {
        int64_t v;
        if (ey_seconds(silent_o, "silent", EY_S_INF | EY_S_POS, &v) < 0) return -1;
        if (v == 0) { PyErr_SetString(PyExc_ValueError, "silent: > 0, or math.inf for never LOST"); return -1; }
        d.silent_ns = v == INT64_MAX ? -1 : v;
    }
    if (fake && d.backend != YEYE_BACKEND_EYELINK) {
        PyErr_SetString(PyExc_ValueError, "fake: only with backend 'eyelink' (the fake is a libeyelink_core)");
        return -1;
    }
    if (fake && lib_path) { PyErr_SetString(PyExc_ValueError, "fake: no lib_path with the fake"); return -1; }
    b = (yeb_eye*)calloc(1, sizeof *b);
    if (!b) { PyErr_NoMemory(); return -1; }
    if (fake) g_fake_users++;
    Py_BEGIN_ALLOW_THREADS
    rc = yeb_open(b, &d, stream, queue, fake, err, sizeof err);
    Py_END_ALLOW_THREADS
    if (rc < 0) {
        if (fake) g_fake_users--;
        free(b);
        ey_fail(EyError, YEYE_ERR_ARG, err);
        return -1;
    }
    t->b = b;
    t->opened = 1;
    tr_link(t);
    return 0;
}

static void Tracker_dealloc(PyObject* self) {
    TrackerObject* t = TR(self);
    PyTypeObject* tp = Py_TYPE(self);
    freefunc f = (freefunc)PyType_GetSlot(tp, Py_tp_free);
    if (t->b) {
        tr_close(t);
        yeb_free(t->b);
        free(t->b);
        t->b = NULL;
    }
    f(self);
    Py_DECREF(tp);
}

static PyObject* Tracker_close(PyObject* self, PyObject* Py_UNUSED(a)) {
    tr_close(TR(self));
    Py_RETURN_NONE;
}

static PyObject* Tracker_enter(PyObject* self, PyObject* Py_UNUSED(a)) {
    Py_INCREF(self);
    return self;
}

static PyObject* Tracker_exit(PyObject* self, PyObject* Py_UNUSED(a)) {
    tr_close(TR(self));
    Py_RETURN_FALSE;
}

/* The longest a GIL-free wait lasts before signals get a look. */
#define EY_SLICE_NS YRT_MS(50)

static PyObject* Tracker_wait_running(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "timeout", NULL };
    TrackerObject* t = TR(self);
    PyObject* t_o;
    int64_t timeout, end;
    int rc = YEYE_ERR_TIMEOUT, sig;
    char msg[300];
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O", kw, &t_o)) return NULL;
    if (ey_seconds(t_o, "timeout", EY_S_INF, &timeout) < 0) return NULL;
    if (tr_enter(t) < 0) return NULL;
    end = timeout == INT64_MAX || timeout > INT64_MAX - yrt_now_ns() ? INT64_MAX : yrt_now_ns() + timeout;
    for (;;) {
        int64_t now = yrt_now_ns(), slice = end - now;
        if (slice > EY_SLICE_NS) slice = EY_SLICE_NS;
        if (slice < 0) slice = 0;
        Py_BEGIN_ALLOW_THREADS
        rc = yeye_wait_running(t->b->e, slice);
        Py_END_ALLOW_THREADS
        if (rc != YEYE_ERR_TIMEOUT || yrt_now_ns() >= end) break;
        /* a close on another thread (or the exit's) ends the wait */
        if (t->closing) { tr_leave(t); return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: closed during the wait"); }
        sig = tr_signals(t);
        if (sig < 0) return NULL;
        if (sig > 0) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: closed during the wait");
    }
    snprintf(msg, sizeof msg, "%s", yeye_error(t->b->e));
    tr_leave(t);
    if (rc == YEYE_RUNNING) Py_RETURN_TRUE;
    if (rc == YEYE_ERR_TIMEOUT) Py_RETURN_FALSE;
    return ey_fail(EyError, rc, msg);
}

/* ---- samples ---- */

static PyObject* Tracker_newest(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yeye_sample s;
    if (!t->opened || t->closing) {
        if (tr_check(t) < 0) return NULL;
    }
    if (!yeye_newest(t->b->e, &s)) Py_RETURN_NONE;
    return ey_sample(&s);
}

/* A column as array.array(code) of n items, filled by fill(). */
typedef void (*ey_fill_fn)(const yeye_sample* s, int n, void* out);
#define EY_COL(name, type, expr)                                                   \
    static void ey_fill_##name(const yeye_sample* s, int n, void* out) {           \
        type* o = (type*)out;                                                      \
        int i;                                                                     \
        for (i = 0; i < n; i++) o[i] = (type)(expr);                               \
    }
EY_COL(t, double, (double)s[i].t / 1e9)
EY_COL(t_ns, long long, s[i].t)
EY_COL(dev_ns, long long, s[i].dev_ns)
EY_COL(x_left, float, s[i].x[0])
EY_COL(y_left, float, s[i].y[0])
EY_COL(x_right, float, s[i].x[1])
EY_COL(y_right, float, s[i].y[1])
EY_COL(pupil_left, float, s[i].pupil[0])
EY_COL(pupil_right, float, s[i].pupil[1])
EY_COL(q_left, float, s[i].q[0])
EY_COL(q_right, float, s[i].q[1])
EY_COL(ppd_x, float, s[i].ppd_x)
EY_COL(ppd_y, float, s[i].ppd_y)
EY_COL(seq, unsigned int, s[i].seq)
EY_COL(flags, unsigned short, s[i].flags)
EY_COL(unc, double, (double)s[i].unc_us * 1e-6)
#undef EY_COL

static const struct { const char* name; const char* code; size_t size; ey_fill_fn fill; } ey_cols[] = {
    { "t", "d", sizeof(double), ey_fill_t },
    { "t_ns", "q", sizeof(long long), ey_fill_t_ns },
    { "dev_ns", "q", sizeof(long long), ey_fill_dev_ns },
    { "x_left", "f", sizeof(float), ey_fill_x_left },
    { "y_left", "f", sizeof(float), ey_fill_y_left },
    { "x_right", "f", sizeof(float), ey_fill_x_right },
    { "y_right", "f", sizeof(float), ey_fill_y_right },
    { "pupil_left", "f", sizeof(float), ey_fill_pupil_left },
    { "pupil_right", "f", sizeof(float), ey_fill_pupil_right },
    { "q_left", "f", sizeof(float), ey_fill_q_left },
    { "q_right", "f", sizeof(float), ey_fill_q_right },
    { "ppd_x", "f", sizeof(float), ey_fill_ppd_x },
    { "ppd_y", "f", sizeof(float), ey_fill_ppd_y },
    { "seq", "I", sizeof(unsigned int), ey_fill_seq },
    { "flags", "H", sizeof(unsigned short), ey_fill_flags },
    { "unc", "d", sizeof(double), ey_fill_unc },
};

static PyObject* ey_columns(const yeye_sample* s, int n) {
    PyObject* d = PyDict_New();
    size_t c;
    if (!d) return NULL;
    for (c = 0; c < sizeof ey_cols / sizeof ey_cols[0]; c++) {
        PyObject* bytes = PyBytes_FromStringAndSize(NULL, (Py_ssize_t)(ey_cols[c].size * (size_t)n));
        PyObject* arr;
        if (!bytes) { Py_DECREF(d); return NULL; }
        ey_cols[c].fill(s, n, PyBytes_AsString(bytes));
        arr = PyObject_CallFunction(EyArrayType, "sO", ey_cols[c].code, bytes);
        Py_DECREF(bytes);
        if (!arr || PyDict_SetItemString(d, ey_cols[c].name, arr) < 0) {
            Py_XDECREF(arr);
            Py_DECREF(d);
            return NULL;
        }
        Py_DECREF(arr);
    }
    return d;
}

/* The stream ring's samples since the last call, oldest first, as columns.
 * The GIL is held throughout, so one thread drains at a time (the ring has
 * one consumer). After close() the samples left are still there. */
static PyObject* Tracker_samples(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "max", NULL };
    TrackerObject* t = TR(self);
    Py_ssize_t max = 0;
    int n, cap;
    PyObject* out;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|n", kw, &max)) return NULL;
    if (max < 0) { PyErr_SetString(PyExc_ValueError, "max: samples, >= 0 (0: all)"); return NULL; }
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    if (!t->b->stream_n) return ey_fail(EyError, YEYE_ERR_STATE, "ysp_eye: samples: opened with stream=0");
    /* building the columns runs Python (array.array, and a finalizer the
     * GC starts there), which could drain into scratch under this build */
    if (t->draining) return ey_fail(EyError, YEYE_ERR_BUSY, "samples: a call is taking this tracker's samples");
    cap = (int)t->b->stream_n;
    if (max > 0 && max < cap) cap = (int)max;
    n = yeye_stream_read(&t->b->stream, t->b->scratch, cap);
    t->draining = 1;
    out = ey_columns(t->b->scratch, n);
    t->draining = 0;
    return out;
}

/* ---- events ---- */

static PyObject* ey_take(TrackerObject* t, Py_ssize_t max) {
    yeb_queue* q = &t->b->q;
    uint64_t tail, n, i;
    PyObject* out;
    if (yeb_queue_claim(q, (uint64_t)max, &tail, &n) < 0) {
        PyErr_SetString(EyError, "events: another thread is taking this tracker's events");
        return NULL;
    }
    out = PyList_New((Py_ssize_t)n);
    for (i = 0; out && i < n; i++) {
        PyObject* e = ey_event(yeb_queue_at(q, tail + i));
        if (!e) { Py_CLEAR(out); break; }
        PyList_SetItem(out, (Py_ssize_t)i, e);
    }
    /* on failure the events stay for the next call */
    yeb_queue_release(q, out ? n : 0);
    return out;
}

static PyObject* Tracker_events(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "max", NULL };
    Py_ssize_t max = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|n", kw, &max)) return NULL;
    if (max < 0) { PyErr_SetString(PyExc_ValueError, "max: events, >= 0 (0: all)"); return NULL; }
    if (!TR(self)->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    return ey_take(TR(self), max);
}

static PyObject* Tracker_wait(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "timeout", "max", NULL };
    TrackerObject* t = TR(self);
    PyObject* t_o;
    Py_ssize_t max = 0;
    int64_t timeout, end;
    int sig;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|n", kw, &t_o, &max)) return NULL;
    if (max < 0) { PyErr_SetString(PyExc_ValueError, "max: events, >= 0 (0: all)"); return NULL; }
    if (ey_seconds(t_o, "timeout", EY_S_INF, &timeout) < 0) return NULL;
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    end = timeout == INT64_MAX || timeout > INT64_MAX - yrt_now_ns() ? INT64_MAX : yrt_now_ns() + timeout;
    /* counted: close() must not free the queue's lock under the wait */
    t->users++;
    for (;;) {
        uint64_t n;
        int closed;
        int64_t now = yrt_now_ns(), slice = end - now;
        if (slice > EY_SLICE_NS) slice = EY_SLICE_NS;
        if (slice < 0) slice = 0;
        Py_BEGIN_ALLOW_THREADS
        n = yeb_queue_wait(&t->b->q, slice, &closed);
        Py_END_ALLOW_THREADS
        if (n || closed || t->closing || yrt_now_ns() >= end) break;
        sig = tr_signals(t);
        if (sig < 0) return NULL;
        if (sig > 0) return ey_take(t, max);   /* the queue outlives the close */
    }
    t->users--;
    return ey_take(t, max);
}

static PyObject* Tracker_clear(PyObject* self, PyObject* Py_UNUSED(a)) {
    uint64_t n;
    if (!TR(self)->b) return PyLong_FromLong(0);
    if (yeb_queue_clear(&TR(self)->b->q, &n) < 0) {
        PyErr_SetString(EyError, "clear: a call is taking this tracker's events");
        return NULL;
    }
    return PyLong_FromUnsignedLongLong((unsigned long long)n);
}

/* ---- the mouse emulation's feed ---- */

static PyObject* Tracker_mouse_feed(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "x", "y", "t", "blink", "lost", NULL };
    TrackerObject* t = TR(self);
    float x, y;
    PyObject* t_o = NULL;
    int blink = 0, lost = 0, rc;
    int64_t at = 0;
    char msg[200];
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "ff|O$pp", kw, &x, &y, &t_o, &blink, &lost)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "t", 0, &at) < 0) return NULL;
    if (tr_check(t) < 0) return NULL;
    rc = yeye_mouse_feed(t->b->e, x, y, at, (blink ? YEYE_FEED_BLINK : 0u) | (lost ? YEYE_FEED_LOST : 0u));
    if (rc == YEYE_OK) Py_RETURN_NONE;
    /* the feed writes no message (any thread may call it) */
    snprintf(msg, sizeof msg, "mouse_feed: ysp_eye: %s%s", yeye_strerror(rc),
             rc == YEYE_ERR_NA ? " (the backend is not 'mouse')"
             : rc == YEYE_ERR_ARG ? " (x, y finite and within 1e7 px unless blink or lost)"
             : rc == YEYE_ERR_FULL ? " (1024 feeds wait for the reader)" : "");
    return ey_fail(EyError, rc, msg);
}

/* ---- marks, commands, recording, files ---- */

static PyObject* ey_rc(TrackerObject* t, int rc, const char* what) {
    char msg[320];
    if (rc >= 0) Py_RETURN_NONE;
    if (t->b && t->b->e && (rc == YEYE_ERR_TRACKER || rc == YEYE_ERR_TIMEOUT || rc == YEYE_ERR_BUSY ||
                            rc == YEYE_ERR_STATE || rc == YEYE_ERR_ARG))
        snprintf(msg, sizeof msg, "%s: %s", what, yeye_error(t->b->e));
    else
        snprintf(msg, sizeof msg, "%s: ysp_eye: %s", what, yeye_strerror(rc));
    return ey_fail(EyError, rc, msg);
}

static PyObject* Tracker_mark(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "text", "t", NULL };
    TrackerObject* t = TR(self);
    const char* text;
    PyObject* t_o = NULL;
    int64_t at = 0;
    int rc;
    char msg[160];
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|O", kw, &text, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "t", 0, &at) < 0) return NULL;
    if (tr_check(t) < 0) return NULL;
    rc = yeye_mark(t->b->e, text, at);
    if (rc >= 1) return PyLong_FromLong(rc);
    /* yeye_mark writes no message (any thread may call it) */
    snprintf(msg, sizeof msg, "mark: ysp_eye: %s%s", yeye_strerror(rc),
             rc == YEYE_ERR_ARG ? " (1 to 240 characters; EyeLink 232)" : rc == YEYE_ERR_FULL ? " (32 queued)" : "");
    return ey_fail(EyError, rc, msg);
}

static PyObject* Tracker_command(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "text", "timeout", NULL };
    TrackerObject* t = TR(self);
    const char* text;
    PyObject* t_o = NULL;
    int64_t timeout = YRT_S(1);
    char reply[256];
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|O", kw, &text, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "timeout", 0, &timeout) < 0) return NULL;
    if (tr_enter(t) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = yeye_command(t->b->e, text, reply, sizeof reply, timeout);
    Py_END_ALLOW_THREADS
    tr_leave(t);
    if (rc < 0) return ey_rc(t, rc, "command");
    if (timeout == 0) Py_RETURN_NONE;
    return PyUnicode_DecodeUTF8(reply, (Py_ssize_t)strlen(reply), "replace");
}

typedef int (*ey_timed_fn)(yeye_tracker* e, int64_t timeout_ns);

static PyObject* ey_timed(PyObject* self, PyObject* args, PyObject* kwds, ey_timed_fn fn, int64_t dflt,
                          const char* what) {
    static char* kw[] = { "timeout", NULL };
    TrackerObject* t = TR(self);
    PyObject* t_o = NULL;
    int64_t timeout = dflt;
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|O", kw, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "timeout", 0, &timeout) < 0) return NULL;
    if (tr_enter(t) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = fn(t->b->e, timeout);
    Py_END_ALLOW_THREADS
    tr_leave(t);
    return ey_rc(t, rc, what);
}

static PyObject* Tracker_record_start(PyObject* s, PyObject* a, PyObject* k) {
    return ey_timed(s, a, k, yeye_record_start, YRT_S(2), "record_start");
}
static PyObject* Tracker_record_stop(PyObject* s, PyObject* a, PyObject* k) {
    return ey_timed(s, a, k, yeye_record_stop, YRT_S(2), "record_stop");
}
static PyObject* Tracker_file_close(PyObject* s, PyObject* a, PyObject* k) {
    return ey_timed(s, a, k, yeye_file_close, YRT_S(5), "file_close");
}

static PyObject* Tracker_file_open(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "name", "timeout", NULL };
    TrackerObject* t = TR(self);
    const char* name;
    PyObject* t_o = NULL;
    int64_t timeout = YRT_S(5);
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|O", kw, &name, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "timeout", 0, &timeout) < 0) return NULL;
    if (tr_enter(t) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = yeye_file_open(t->b->e, name, timeout);
    Py_END_ALLOW_THREADS
    tr_leave(t);
    return ey_rc(t, rc, "file_open");
}

static PyObject* Tracker_file_receive(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "src", "dest", "timeout", NULL };
    TrackerObject* t = TR(self);
    const char* src;
    PyObject *dest_o, *t_o = NULL, *dest_b = NULL;
    int64_t timeout = YRT_S(120), rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "sO|O", kw, &src, &dest_o, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "timeout", EY_S_POS, &timeout) < 0) return NULL;
    if (timeout == 0) { PyErr_SetString(PyExc_ValueError, "timeout: > 0 (the receive waits for the size)"); return NULL; }
    if (!PyUnicode_FSConverter(dest_o, &dest_b)) return NULL;
    if (tr_enter(t) < 0) { Py_DECREF(dest_b); return NULL; }
    {
        const char* dest = PyBytes_AsString(dest_b);
        Py_BEGIN_ALLOW_THREADS
        rc = yeye_file_receive(t->b->e, src, dest, timeout);
        Py_END_ALLOW_THREADS
    }
    tr_leave(t);
    Py_DECREF(dest_b);
    if (rc < 0) return ey_rc(t, (int)rc, "file_receive");
    return PyLong_FromLongLong((long long)rc);
}

/* ---- calibration ---- */

static PyObject* Tracker_cal_start(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "what", "x", "y", NULL };
    static const char* const names[] = { "calibrate", "validate", "drift" };
    static const int vals[] = { YEYE_CAL_CALIBRATE, YEYE_CAL_VALIDATE, YEYE_CAL_DRIFT };
    TrackerObject* t = TR(self);
    PyObject* what_o;
    double x = 0.0, y = 0.0;
    int what;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|dd", kw, &what_o, &x, &y)) return NULL;
    if (ey_choice(what_o, "what", names, vals, 3, &what) < 0) return NULL;
    if (!isfinite(x) || !isfinite(y)) { PyErr_SetString(PyExc_ValueError, "x, y: finite"); return NULL; }
    if (tr_check(t) < 0) return NULL;
    return ey_rc(t, yeye_cal_start(t->b->e, what, (float)x, (float)y), "cal_start");
}

static PyObject* Tracker_cal_poll(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yeye_cal c;
    int rc;
    if (tr_check(t) < 0) return NULL;
    rc = yeye_cal_poll(t->b->e, &c);
    if (rc < 0) return ey_rc(t, rc, "cal_poll");
    return ey_cal(&c);
}

static PyObject* Tracker_cal_accept(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    if (tr_check(t) < 0) return NULL;
    return ey_rc(t, yeye_cal_accept(t->b->e), "cal_accept");
}

static PyObject* Tracker_cal_stop(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    if (tr_check(t) < 0) return NULL;
    return ey_rc(t, yeye_cal_stop(t->b->e), "cal_stop");
}

static PyObject* Tracker_cal_key(PyObject* self, PyObject* arg) {
    TrackerObject* t = TR(self);
    long key = PyLong_AsLong(arg);
    if (key == -1 && PyErr_Occurred()) return NULL;
    if (key <= 0 || key > 0xffff) { PyErr_SetString(PyExc_ValueError, "key: 1 to 65535 (Enter 13, Escape 27)"); return NULL; }
    if (tr_check(t) < 0) return NULL;
    return ey_rc(t, yeye_cal_key(t->b->e, (int)key), "cal_key");
}

/* ---- status ---- */

static PyObject* Tracker_map_time(PyObject* self, PyObject* arg) {
    TrackerObject* t = TR(self);
    long long dev = PyLong_AsLongLong(arg);
    int64_t r;
    if (dev == -1 && PyErr_Occurred()) return NULL;
    if (tr_check(t) < 0) return NULL;
    r = yeye_map_time(t->b->e, (int64_t)dev);
    if (r == 0) Py_RETURN_NONE;
    return ey_s(r);
}

static PyObject* ey_fit(const yrt_fit_info* f) {
    return Py_BuildValue("{s:N,s:K,s:d,s:d,s:N,s:N,s:N,s:I,s:I,s:I,s:I,s:I,s:O,s:O}",
                         "t0", ey_s(f->t0_ns), "ticks0", (unsigned long long)f->ticks0,
                         "ns_per_tick", f->ns_per_tick, "ppm", f->ppm,
                         "spread", ey_s(f->spread_ns), "width", ey_s(f->width_ns), "span", ey_s(f->span_ns),
                         "points", (unsigned)f->points, "pairs", (unsigned)f->pairs,
                         "epoch", (unsigned)f->epoch, "rejected", (unsigned)f->rejected,
                         "pending", (unsigned)f->pending, "ready", f->ready ? Py_True : Py_False,
                         "slope", f->slope ? Py_True : Py_False);
}

static PyObject* ey_sns(int64_t ns) { return PyFloat_FromDouble((double)ns / 1e9); }

static PyObject* Tracker_stats(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yeye_stats s;
    yeb_queue* q;
    PyObject *br, *sd, *out;
    uint64_t qn, qev, qdrop, qmax;
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    tr_settle(t);
    yeye_stats_get(t->b->e, &s);
    q = &t->b->q;
    yeb_lock(&q->lock);
    qn = q->head - q->tail;
    qev = q->events;
    qdrop = q->dropped;
    qmax = q->max_used;
    yeb_unlock(&q->lock);
    br = ey_fit(&s.bracket);
    sd = br ? ey_fit(&s.sdk) : NULL;
    if (!sd) { Py_XDECREF(br); return NULL; }
    out = Py_BuildValue("{s:i,s:s,s:i,s:s,s:I,s:I,s:I,s:O,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,"
                        "s:N,s:N,s:N,s:N,s:N,s:d,s:i,s:N,s:N,s:K,s:K,s:K,s:K,s:k,s:k,s:k}",
                        "state", s.state, "state_name", yeye_state_name(s.state), "record", s.record,
                        "record_name", yeb_record_name(s.record), "opens", (unsigned)s.opens,
                        "open_fails", (unsigned)s.open_fails, "demoted", (unsigned)s.demoted,
                        "rt_filter", s.rt_filter ? Py_True : Py_False,
                        "samples", (unsigned long long)s.samples, "events", (unsigned long long)s.events,
                        "items", (unsigned long long)s.items, "link_gaps", (unsigned long long)s.link_gaps,
                        "dropped", (unsigned long long)s.dropped, "clamped", (unsigned long long)s.clamped,
                        "no_sink", (unsigned long long)s.no_sink, "marks", (unsigned long long)s.marks,
                        "marks_failed", (unsigned long long)s.marks_failed, "probes", (unsigned long long)s.probes,
                        "probe_timeouts", (unsigned long long)s.probe_timeouts,
                        "stream_dropped", (unsigned long long)(t->b->stream_n ? yeye_stream_dropped(&t->b->stream) : 0u),
                        "last_rx", ey_s(s.last_rx_ns), "latency", ey_sns(s.latency_ns),
                        "latency_max", ey_sns(s.latency_max_ns), "busy", ey_sns(s.busy_ns),
                        "bracket_minus_sdk", ey_sns(s.bracket_minus_sdk_ns), "measured_hz", s.measured_hz,
                        "last_result", s.last_result, "bracket", br, "sdk", sd,
                        "queued", (unsigned long long)qn, "queue_events", (unsigned long long)qev,
                        "queue_dropped", (unsigned long long)qdrop, "queue_max_used", (unsigned long long)qmax,
                        "queue_capacity", (unsigned long)q->cap, "stream_capacity", (unsigned long)t->b->stream_n,
                        "stream_pending", (unsigned long)yeb_stream_pending(t->b));
    return out;
}

static PyObject* Tracker_info(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yeye_info i;
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    tr_settle(t);
    yeye_info_get(t->b->e, &i);
    return Py_BuildValue("{s:i,s:s,s:i,s:i,s:i,s:i,s:i,s:O,s:O,s:s,s:s,s:s,s:i,s:i,s:s}",
                         "backend", i.backend, "backend_name", yeye_backend_name(t->b->e->d.backend),
                         "kind", i.kind, "eyes", i.eyes, "rate_hz", i.rate_hz, "units", i.units,
                         "pupil_unit", i.pupil_unit, "calibration", i.calibration ? Py_True : Py_False,
                         "dummy", i.dummy ? Py_True : Py_False, "model", i.model, "lib", i.lib,
                         "lib_path", i.lib_path, "scene_w", i.scene_w, "scene_h", i.scene_h, "serial", i.serial);
}

static PyObject* Tracker_source(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yin_source s;
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    s = yeye_source(t->b->e);
    return Py_BuildValue("{s:i,s:i,s:i,s:k,s:N,s:N,s:L,s:L,s:s}",
                         "kind", (int)s.kind, "tier", (int)s.tier, "partial", (int)s.partial,
                         "device", (unsigned long)s.device, "lo", ey_sns(s.lo_ns), "hi", ey_sns(s.hi_ns),
                         "lo_ns", (long long)s.lo_ns, "hi_ns", (long long)s.hi_ns, "note", s.note ? s.note : "");
}

static PyObject* Tracker_get_state(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    (void)c;
    if (!t->b) return PyLong_FromLong(YEYE_CLOSED);
    tr_settle(t);
    return PyLong_FromLong(yeye_state(t->b->e));
}

static PyObject* Tracker_get_state_name(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    (void)c;
    if (!t->b) return PyUnicode_FromString(yeye_state_name(YEYE_CLOSED));
    tr_settle(t);
    return PyUnicode_FromString(yeye_state_name(yeye_state(t->b->e)));
}

static PyObject* Tracker_get_record_state(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    (void)c;
    if (!t->b) return PyLong_FromLong(YEYE_RECORD_OFF);
    tr_settle(t);
    return PyLong_FromLong(yeye_record_state(t->b->e));
}

static PyObject* Tracker_get_error(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    char msg[300];
    (void)c;
    if (!t->b) return PyUnicode_FromString("");
    tr_settle(t);
    /* the reader writes its message under the instance's lock; a state
     * read takes that lock, so the copy is after its last write */
    (void)yeye_state(t->b->e);
    snprintf(msg, sizeof msg, "%s", yeye_error(t->b->e));
    return PyUnicode_DecodeUTF8(msg, (Py_ssize_t)strlen(msg), "replace");
}

static PyObject* Tracker_get_is_open(PyObject* self, void* c) {
    (void)c;
    return PyBool_FromLong(TR(self)->b && TR(self)->opened && !TR(self)->closing);
}

static PyObject* Tracker_get_pending(PyObject* self, void* c) {
    (void)c;
    if (!TR(self)->b) return PyLong_FromLong(0);
    return PyLong_FromUnsignedLongLong((unsigned long long)yeb_queue_fill(&TR(self)->b->q));
}

#define EY_GET(name, expr)                                                             \
    static PyObject* Tracker_get_##name(PyObject* self, void* c) {                     \
        yeb_eye* b = TR(self)->b;                                                      \
        (void)c;                                                                       \
        if (!b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open"); \
        return expr;                                                                   \
    }
EY_GET(backend, PyLong_FromLong(b->e->d.backend))
EY_GET(backend_name, PyUnicode_FromString(yeye_backend_name(b->e->d.backend)))
EY_GET(role, PyUnicode_FromString(b->e->role_buf))
EY_GET(address, PyUnicode_FromString(b->e->addr_buf))
EY_GET(device, PyLong_FromUnsignedLong((unsigned long)b->e->d.device))
EY_GET(fake, PyBool_FromLong(b->fake))
#undef EY_GET

static PyGetSetDef Tracker_getset[] = {
    { "state", Tracker_get_state, NULL, "CLOSED, OPENING, RUNNING, LOST or FAILED.", NULL },
    { "state_name", Tracker_get_state_name, NULL, "The state's name.", NULL },
    { "record_state", Tracker_get_record_state, NULL, "RECORD_OFF, RECORD_STARTING, RECORD_ON, RECORD_STOPPING.", NULL },
    { "error", Tracker_get_error, NULL, "The last error message (yeye_error()).", NULL },
    { "is_open", Tracker_get_is_open, NULL, "False after close().", NULL },
    { "pending", Tracker_get_pending, NULL, "Events waiting in the queue.", NULL },
    { "backend", Tracker_get_backend, NULL, "EYELINK, PUPIL_NEON, PUPIL_CORE or MOUSE.", NULL },
    { "backend_name", Tracker_get_backend_name, NULL, "The backend's name.", NULL },
    { "role", Tracker_get_role, NULL, "The role (logged; 'eye' by default).", NULL },
    { "address", Tracker_get_address, NULL, "The tracker's address, the default filled in.", NULL },
    { "device", Tracker_get_device, NULL, "The device index of the events (yin_event.device).", NULL },
    { "fake", Tracker_get_fake, NULL, "True on the fake libeyelink_core.", NULL },
    { NULL }
};

static PyMethodDef Tracker_methods[] = {
    { "close", Tracker_close, METH_NOARGS,
      "close(): stop the reader: a recording stops, a file the session opened closes, the link closes. Waits for "
      "a connect in progress (EyeLink without a tracker: up to 3 s), and for other threads' requests in progress "
      "(command, record_*, file_*) up to their timeouts; wait() and wait_running() on other threads end at once "
      "(wait_running raises Closed). The GIL is released meanwhile. Twice is harmless." },
    { "__enter__", Tracker_enter, METH_NOARGS, NULL },
    { "__exit__", Tracker_exit, METH_VARARGS, NULL },
    { "wait_running", (PyCFunction)(void (*)(void))Tracker_wait_running, METH_VARARGS | METH_KEYWORDS,
      "wait_running(timeout) -> bool: wait for RUNNING (seconds; math.inf: no end). False on a timeout; raises "
      "Error when the tracker ends FAILED." },
    { "newest", Tracker_newest, METH_NOARGS,
      "newest() -> Sample | None: the newest sample, from the header's lock-free slot; None before the first "
      "sample, or when the reader held the slot for 50 us (keep the last one for that frame)." },
    { "samples", (PyCFunction)(void (*)(void))Tracker_samples, METH_VARARGS | METH_KEYWORDS,
      "samples(max=0) -> dict: the stream ring's samples since the last call, oldest first, as columns: "
      "array.array per Sample field (t and unc 'd' seconds, t_ns and dev_ns 'q', the gaze, pupil, q and ppd "
      "'f' float32, seq 'I', flags 'H'). numpy.asarray(col) views a column without a copy." },
    { "events", (PyCFunction)(void (*)(void))Tracker_events, METH_VARARGS | METH_KEYWORDS,
      "events(max=0) -> list[Event]: the queued eye events, oldest first; does not wait." },
    { "wait", (PyCFunction)(void (*)(void))Tracker_wait, METH_VARARGS | METH_KEYWORDS,
      "wait(timeout, max=0) -> list[Event]: wait up to timeout seconds for an event, then take the queued ones." },
    { "clear", Tracker_clear, METH_NOARGS, "clear() -> int: drop the queued events; how many." },
    { "mark", (PyCFunction)(void (*)(void))Tracker_mark, METH_VARARGS | METH_KEYWORDS,
      "mark(text, t=None) -> int: a message for the tracker's data file about an event at t (seconds on now(); "
      "None: now), for example a flip's onset. Queues and returns the mark's number; never waits." },
    { "command", (PyCFunction)(void (*)(void))Tracker_command, METH_VARARGS | METH_KEYWORDS,
      "command(text, timeout=1.0) -> str | None: a raw command and the tracker's reply. timeout 0 queues it and "
      "returns None. Raises Error (code ERR_TRACKER) when the tracker refuses it." },
    { "record_start", (PyCFunction)(void (*)(void))Tracker_record_start, METH_VARARGS | METH_KEYWORDS,
      "record_start(timeout=2.0): wait until the tracker records. timeout 0 queues it (watch record_state)." },
    { "record_stop", (PyCFunction)(void (*)(void))Tracker_record_stop, METH_VARARGS | METH_KEYWORDS,
      "record_stop(timeout=2.0): wait until the tracker stops recording." },
    { "file_open", (PyCFunction)(void (*)(void))Tracker_file_open, METH_VARARGS | METH_KEYWORDS,
      "file_open(name, timeout=5.0): open the tracker's data file (EyeLink: 1 to 8 letters, digits or "
      "underscores, then .edf or nothing)." },
    { "file_close", (PyCFunction)(void (*)(void))Tracker_file_close, METH_VARARGS | METH_KEYWORDS,
      "file_close(timeout=5.0): close the tracker's data file." },
    { "file_receive", (PyCFunction)(void (*)(void))Tracker_file_receive, METH_VARARGS | METH_KEYWORDS,
      "file_receive(src, dest, timeout=120.0) -> int: copy the tracker's file src ('': the last one) to the local "
      "path dest; its size in bytes. Holds the reader (no samples, no marks) until it ends: stop recording first." },
    { "cal_start", (PyCFunction)(void (*)(void))Tracker_cal_start, METH_VARARGS | METH_KEYWORDS,
      "cal_start(what, x=0, y=0): 'calibrate', 'validate' or 'drift' (at the target x, y in the tracker's "
      "coordinates). Queues and returns; drive it with cal_poll() from the frame loop." },
    { "cal_poll", Tracker_cal_poll, METH_NOARGS, "cal_poll() -> Cal: the calibration's state and target." },
    { "cal_accept", Tracker_cal_accept, METH_NOARGS,
      "cal_accept(): CAL_TARGET: accept the fixation on the target; CAL_RESULT: keep the result (CAL_DONE)." },
    { "cal_key", Tracker_cal_key, METH_O, "cal_key(key): a key to the tracker (EyeLink: 'c' 99, 'v' 118, Enter 13, "
                                          "Escape 27)." },
    { "cal_stop", Tracker_cal_stop, METH_NOARGS,
      "cal_stop(): end the procedure; at CAL_RESULT discard the result (CAL_ABORTED)." },
    { "mouse_feed", (PyCFunction)(void (*)(void))Tracker_mouse_feed, METH_VARARGS | METH_KEYWORDS,
      "mouse_feed(x, y, t=None, *, blink=False, lost=False): backend 'mouse': the position in display pixels at t "
      "(seconds on now(); None: now). blink: the eyes are closed; lost: out of view (with either, x and y may be NaN). "
      "The samples hold the newest position until the next feed. Raises Error (ERR_FULL when 1024 feeds wait, "
      "ERR_NA for another backend)." },
    { "map_time", Tracker_map_time, METH_O,
      "map_time(dev_ns) -> float | None: the ysp_rt time (seconds) of a device time in ns; None without a map." },
    { "stats", Tracker_stats, METH_NOARGS, "stats() -> dict: the reader's counters, the two clock fits, the queue "
                                           "and the stream ring." },
    { "info", Tracker_info, METH_NOARGS, "info() -> dict: who the tracker is (filled at RUNNING)." },
    { "source", Tracker_source, METH_NOARGS, "source() -> dict: the events' timing tier (ysp/input.h yin_source)." },
    { NULL }
};

static PyType_Slot Tracker_slots[] = {
    { Py_tp_doc, (void*)"Tracker(backend, *, address=None, port=0, role=None, device=1, lib_path=None, dummy=False, "
                        "screen=None, gaze_events=False, stream=16384, queue=4096, clock='bracket', "
                        "msg_offset='text', probe=None, max_width=None, retry=None, silent=None, poll=None, "
                        "no_elevate=False, neon_tcp=False, fake=False, serial=None, mouse=None): an eye tracker (ysp/eye.h). backend "
                        "'eyelink', 'neon', 'core' or 'mouse' (the emulation: gaze from mouse_feed()). serial (Neon): the "
                        "module serial to accept; another unit, at a connect or a reconnect, ends the tracker 'failed' before "
                        "any sample. Returns while the reader connects (OPENING); wait_running() waits for RUNNING. fake=True: "
                        "the tests' fake libeyelink_core (samples, events, calibration) instead of the real library. "
                        "mouse: a dict of the emulation's knobs (rate_hz, eyes 'both'/'left'/'right', ppd, "
                        "noise_px, offset_x, offset_y, dropout, latency, clock_offset, drift_ppm, sacc_deg_s, "
                        "vel_window, seed; times in seconds), all off by default." },
    { Py_tp_new, (void*)PyType_GenericNew },
    { Py_tp_init, (void*)Tracker_init },
    { Py_tp_dealloc, (void*)Tracker_dealloc },
    { Py_tp_methods, Tracker_methods },
    { Py_tp_getset, Tracker_getset },
    { 0, NULL }
};

static PyType_Spec Tracker_spec = { "ysp.eye.Tracker", sizeof(TrackerObject), 0, Py_TPFLAGS_DEFAULT, Tracker_slots };

/* ---- module functions ------------------------------------------------------------ */

static PyObject* mod_now(PyObject* m, PyObject* Py_UNUSED(a)) {
    (void)m;
    return PyFloat_FromDouble((double)yrt_now_ns() / 1e9);
}

static PyObject* mod_strerror(PyObject* m, PyObject* arg) {
    long c = PyLong_AsLong(arg);
    (void)m;
    if (c == -1 && PyErr_Occurred()) return NULL;
    return PyUnicode_FromString(yeye_strerror((int)c));
}

static PyObject* mod_state_name(PyObject* m, PyObject* arg) {
    long s = PyLong_AsLong(arg);
    (void)m;
    if (s == -1 && PyErr_Occurred()) return NULL;
    return PyUnicode_FromString(yeye_state_name((int)s));
}

static PyObject* mod_backend_name(PyObject* m, PyObject* arg) {
    long s = PyLong_AsLong(arg);
    (void)m;
    if (s == -1 && PyErr_Occurred()) return NULL;
    return PyUnicode_FromString(yeye_backend_name((int)s));
}

static PyObject* mod_cal_state_name(PyObject* m, PyObject* arg) {
    long s = PyLong_AsLong(arg);
    (void)m;
    if (s == -1 && PyErr_Occurred()) return NULL;
    return PyUnicode_FromString(yeb_cal_state_name((int)s));
}

static PyObject* mod_close_all(PyObject* m, PyObject* Py_UNUSED(a)) {
    (void)m;
    while (g_open) tr_close(g_open);   /* tr_close unlinks it */
    Py_RETURN_NONE;
}

/* ---- the fake ---- */

static int ey_fake_apply(PyObject* kwds) {
    PyObject *key, *value;
    Py_ssize_t pos = 0;
    char err[400];
    if (!kwds) return 0;
    while (PyDict_Next(kwds, &pos, &key, &value)) {
        const char* name = PyUnicode_AsUTF8AndSize(key, NULL);
        double v;
        if (!name) return -1;
        if (PyBool_Check(value)) v = value == Py_True ? 1.0 : 0.0;
        else {
            v = PyFloat_AsDouble(value);
            if (v == -1.0 && PyErr_Occurred()) return -1;
        }
        if (yeb_fake_set(name, v, g_fake_users > 0, err, sizeof err) < 0) {
            PyErr_SetString(PyExc_ValueError, err);
            return -1;
        }
    }
    return 0;
}

static PyObject* mod_fake_reset(PyObject* m, PyObject* args, PyObject* kwds) {
    (void)m;
    if (PyTuple_Size(args) != 0) { PyErr_SetString(PyExc_TypeError, "fake_reset(**settings): keywords only"); return NULL; }
    if (g_fake_users > 0) {
        PyErr_SetString(EyError, "fake_reset: a Tracker is open on the fake; close it first");
        return NULL;
    }
    yeb_fake_reset();
    if (ey_fake_apply(kwds) < 0) return NULL;
    Py_RETURN_NONE;
}

static PyObject* mod_fake_set(PyObject* m, PyObject* args, PyObject* kwds) {
    (void)m;
    if (PyTuple_Size(args) != 0) { PyErr_SetString(PyExc_TypeError, "fake_set(**settings): keywords only"); return NULL; }
    if (ey_fake_apply(kwds) < 0) return NULL;
    Py_RETURN_NONE;
}

static PyObject* mod_fake_state(PyObject* m, PyObject* Py_UNUSED(a)) {
    PyObject* d = PyDict_New();
    int i;
    (void)m;
    if (!d) return NULL;
    for (i = 0; i < YEB_N_KNOBS; i++) {
        double v = yeb_fake_get(&yeb_knobs[i]);
        PyObject* o = yeb_knobs[i].kind == 1 ? PyFloat_FromDouble(v) : PyLong_FromLong((long)v);
        if (!o || PyDict_SetItemString(d, yeb_knobs[i].name, o) < 0) { Py_XDECREF(o); Py_DECREF(d); return NULL; }
        Py_DECREF(o);
    }
    return d;
}

static PyObject* mod_fake_messages(PyObject* m, PyObject* Py_UNUSED(a)) {
    int n = yeb_fake_messages(), i;
    PyObject* out = PyList_New(n);
    (void)m;
    for (i = 0; out && i < n; i++) {
        const fake_el_msg* g = yeb_fake_message(i);
        PyObject* it = Py_BuildValue("(dks)", (double)g->host_ns / 1e9, (unsigned long)g->exectime, g->text);
        if (!it) { Py_CLEAR(out); break; }
        PyList_SetItem(out, i, it);
    }
    return out;
}

static PyMethodDef module_methods[] = {
    { "now", mod_now, METH_NOARGS,
      "now() -> float: seconds on the ysp_rt clock (QueryPerformanceCounter, CLOCK_MONOTONIC), the clock of every "
      "sample's and event's t." },
    { "strerror", mod_strerror, METH_O, "strerror(code) -> str: the name of an ERR_* code." },
    { "state_name", mod_state_name, METH_O, "state_name(state) -> str." },
    { "backend_name", mod_backend_name, METH_O, "backend_name(backend) -> str." },
    { "cal_state_name", mod_cal_state_name, METH_O, "cal_state_name(state) -> str: a CAL_* state's name." },
    { "_close_all", mod_close_all, METH_NOARGS, "Closes every open Tracker (atexit)." },
    { "fake_reset", (PyCFunction)(void (*)(void))mod_fake_reset, METH_VARARGS | METH_KEYWORDS,
      "fake_reset(**settings): the fake libeyelink_core's defaults (1 kHz, both eyes, 5 targets), then the "
      "settings. Only while no Tracker is open on the fake." },
    { "fake_set", (PyCFunction)(void (*)(void))mod_fake_set, METH_VARARGS | METH_KEYWORDS,
      "fake_set(**settings): change the fake while it runs: link_down=1 (the link drops), quiet=1 (no samples), "
      "open_block_ms, rate_hz, cal_targets, ..." },
    { "fake_state", mod_fake_state, METH_NOARGS, "fake_state() -> dict: the fake's settings and counters." },
    { "fake_messages", mod_fake_messages, METH_NOARGS,
      "fake_messages() -> list of (t, exectime, text): the messages the fake tracker got (t: seconds on now())." },
    { NULL }
};

static PyModuleDef ysp_eye_module = {
    PyModuleDef_HEAD_INIT, "ysp.eye",
    "ysp/eye.h: eye trackers (EyeLink, Pupil Labs Neon, Pupil Labs Core, a mouse emulation) on the ysp_rt clock: the newest sample, "
    "the sample stream, eye events, marks, recording, the data file and calibration.",
    -1, module_methods, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_eye(void) {
    static const struct { const char* name; long v; } c[] = {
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
        /* ysp/input.h: the C names without YIN_ */
        { "KIND_EYE", YIN_KIND_EYE },
        { "NONE", YIN_NONE }, { "PRESS", YIN_PRESS }, { "RELEASE", YIN_RELEASE }, { "SAMPLE", YIN_SAMPLE },
        { "PROXIMITY", YIN_PROXIMITY }, { "DEVTICKS", YIN_DEVTICKS },
        { "EYE_GAZE", YIN_EYE_GAZE }, { "EYE_FIXATION", YIN_EYE_FIXATION }, { "EYE_SACCADE", YIN_EYE_SACCADE },
        { "EYE_BLINK", YIN_EYE_BLINK }, { "EYE_LEFT", YIN_EYE_LEFT }, { "EYE_RIGHT", YIN_EYE_RIGHT },
        { "EYE_BOTH", YIN_EYE_BOTH },
        { "TIER_UNKNOWN", YIN_TIER_UNKNOWN }, { "TIER_1", YIN_TIER_1 }, { "TIER_2", YIN_TIER_2 },
        { "TIER_3", YIN_TIER_3 }, { "TIER_SIM", YIN_TIER_SIM },
    };
    PyObject *m, *arr_mod, *atexit_mod, *fn, *r;
    size_t i;
    yeb_fake_reset();
    m = PyModule_Create(&ysp_eye_module);
    if (!m) return NULL;
    arr_mod = PyImport_ImportModule("array");
    if (!arr_mod) goto fail;
    EyArrayType = PyObject_GetAttrString(arr_mod, "array");
    Py_DECREF(arr_mod);
    if (!EyArrayType) goto fail;
    EySampleType = PyStructSequence_NewType(&ey_sample_desc);
    EyEventType = PyStructSequence_NewType(&ey_event_desc);
    EyCalType = PyStructSequence_NewType(&ey_cal_desc);
    if (!EySampleType || !EyEventType || !EyCalType) goto fail;
    Py_INCREF(EySampleType); Py_INCREF(EyEventType); Py_INCREF(EyCalType);
    if (PyModule_AddObject(m, "Sample", (PyObject*)EySampleType) < 0 ||
        PyModule_AddObject(m, "Event", (PyObject*)EyEventType) < 0 ||
        PyModule_AddObject(m, "Cal", (PyObject*)EyCalType) < 0)
        goto fail;
    EyTrackerType = PyType_FromSpec(&Tracker_spec);
    if (!EyTrackerType) goto fail;
    Py_INCREF(EyTrackerType);
    if (PyModule_AddObject(m, "Tracker", EyTrackerType) < 0) goto fail;
    EyError = PyErr_NewException("ysp.eye.Error", NULL, NULL);
    if (!EyError) goto fail;
    EyClosed = PyErr_NewException("ysp.eye.Closed", EyError, NULL);
    if (!EyClosed) goto fail;
    Py_INCREF(EyError); Py_INCREF(EyClosed);
    if (PyModule_AddObject(m, "Error", EyError) < 0 || PyModule_AddObject(m, "Closed", EyClosed) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "__version__", YEYE_VERSION_STRING) < 0) goto fail;
    for (i = 0; i < sizeof c / sizeof c[0]; i++)
        if (PyModule_AddIntConstant(m, c[i].name, c[i].v) < 0) goto fail;
    /* every open Tracker closes at the exit: the reader stops a recording
     * and closes the tracker's file, which a process that just ends leaves
     * open on the Host PC */
    atexit_mod = PyImport_ImportModule("atexit");
    if (!atexit_mod) goto fail;
    fn = PyObject_GetAttrString(m, "_close_all");
    r = fn ? PyObject_CallMethod(atexit_mod, "register", "O", fn) : NULL;
    Py_XDECREF(fn);
    Py_DECREF(atexit_mod);
    if (!r) goto fail;
    Py_DECREF(r);
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
