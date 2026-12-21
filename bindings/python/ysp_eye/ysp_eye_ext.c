/* ysp_eye_ext.c - CPython extension wrapping ysp/eye.h (module ysp.eye)
 *
 *     import ysp.eye as ye
 *     eye = ye.Tracker(ye.Backend.EYELINK, screen=(1920, 1080))   # or PUPIL_NEON, ...
 *     if not eye.wait_running(10.0): raise SystemExit(eye.error)
 *     eye.file_open("S01.edf"); eye.record_start()
 *     s = eye.newest()                     # the newest Sample, or None
 *     if s and s.flags & ye.SampleFlag.LEFT: place(s.x_left, s.y_left)
 *     eye.mark("TARGET_ON", flip_onset)    # seconds on ye.now()
 *     cols = eye.samples()                 # every sample since the last call
 *     for e in eye.events(): ...           # fixations, saccades, blinks
 *     eye.record_stop(); eye.file_close()
 *     eye.file_receive("", "data/S01.edf"); eye.close()
 *
 * THE WEBCAM (Backend.WEBCAM): the caller feeds camera frames, a buffer of
 * uint8 H x W x 3 or 4 (a NumPy array, an OpenCV frame), with their capture
 * time on now(). The binding reads the buffer in place (a view it cannot
 * describe as rows is copied once) and yeye_cam_feed() copies it into its
 * queue:
 *
 *     eye = ye.Tracker(ye.Backend.WEBCAM, screen=(1920, 1080),
 *                      lib_path="libonnxruntime.so", cam={"model_dir": "models"})
 *     eye.cam_feed(frame, t)                               # t: seconds on now()
 *     eye.cam_feed(bgr, t, format=ye.PixelFormat.BGR24)    # OpenCV's order
 *     st = eye.cam_stats()                                 # st["stages"]["embedding"]["p99"]
 *
 * ENUMS: every closed set is an enum.IntEnum or IntFlag made from
 * ysp_eye_bind.h's table, which the MEX binding reads too. An argument
 * takes the member only; a scalar result is the member; the numeric
 * columns and the event fields stay plain ints (docs/bindings.md, "One
 * way"). Kind, EventType, EventFlag and Tier are ysp.input's classes,
 * imported, so ysp-eye depends on ysp-input (docs/bindings.md, "Shared
 * sets").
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
 * close(). A wait that the exit's close ends does not return: its thread
 * is a daemon thread, and Python on it during finalization can abort the
 * exit (ey_park_at_exit).
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030B0000   /* the CPython 3.11+ stable ABI */
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#include "ysp_eye_bind.h"
#include "ysp_enum_py.h"
#include "ysp_buf_py.h"

#include <limits.h>
#include <math.h>
#include <string.h>

/* The header's version and a fourth number for the binding's change on it
 * (docs/bindings.md, "Versions"). .1 (2026-12-14): the webcam (cam=,
 * cam_feed, cam_stats, cam_lost, Backend.WEBCAM, PixelFormat). .2
 * (2026-12-15): the CPython 3.11 floor, cam_feed reads frames in place. .3
 * (2026-12-15): a wait that the exit's close ends does not return. From
 * ysp/eye.h v0.6.0 (cal_shown) the header's version alone; on v0.11.0,
 * .1 (2026-12-21): wait_running()'s last slice by the clock before it.
 * From v0.12.0 the header's version alone. */
#define EY_VERSION YEYE_VERSION_STRING

static PyObject* EyError;
static PyObject* EyClosed;
static PyTypeObject* EySampleType;
static PyTypeObject* EyEventType;
static PyTypeObject* EyCalType;
static PyObject* EyTrackerType;
static PyObject* EyArrayType;   /* array.array */

/* Trackers open on the fake (the GIL's). */
static int g_fake_users = 0;

/* ---- enums ------------------------------------------------------------------ */

/* The classes of ysp_eye_bind.h's table and each one's members by value
 * (bindings/share/ysp_enum_py.h), made or imported at import: newest()
 * gives SampleFlag members at the cost of an int. Kind, EventType,
 * EventFlag and Tier are ysp.input's classes. */
static ysp_penum ey_enum[YEB_N_ENUMS];

/* A result's member (new reference); a value outside the table (a header
 * newer than the table) is the int it is. */
static PyObject* ey_out(int e, long v) { return ysp_penum_out(&ey_enum[e], v); }

/* As ey_out, with None for the field's "not known yet" value. */
static PyObject* ey_out_opt(int e, long v, long none) { return ysp_penum_out_opt(&ey_enum[e], v, none); }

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
    PyObject* v = Py_BuildValue("(sN)", msg && msg[0] ? msg : yeye_strerror(code), ey_out(YEB_ERROR_CODE, code));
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
    { "flags",       "a SampleFlag: LEFT, RIGHT, MAPPED, SDK_TIME, HOST_TIME" },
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
    v[14] = ey_out(YEB_SAMPLE_FLAG, (long)s->flags);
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
    { "control", "an EyeControl value: GAZE, FIXATION, SACCADE, BLINK (a plain int)" },
    { "code",    "the eye, an Eye value: LEFT, RIGHT, BOTH (a plain int)" },
    { "mods",    "EventMods values; ONLINE: the tracker's online detector (Pupil Core) (a plain int)" },
    { "kind",    "a ysp.input.Kind value: EYE (a plain int)" },
    { "type",    "a ysp.input.EventType value: PRESS (start), RELEASE (end), SAMPLE, PROXIMITY (a plain int)" },
    { "flags",   "ysp.input.EventFlag values: DEVTICKS (a plain int)" },
    { "stamp",   "a ysp.input.Tier value; 0: the source's (a plain int)" },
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
    { "state",      "a CalState" },
    { "what",       "a CalWhat; None before the first cal_start()" },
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
    "The calibration's state (yeye_cal). At CalState.RESULT keep the result with cal_accept() or discard it with "
    "cal_stop().",
    ey_cal_fields,
    10
};

static PyObject* ey_cal(const yeye_cal* c) {
    PyObject* o = PyStructSequence_New(EyCalType);
    PyObject* v[10];
    int i;
    if (!o) return NULL;
    v[0] = ey_out(YEB_CAL_STATE, c->state);
    v[1] = ey_out_opt(YEB_CAL_WHAT, c->what, 0);
    v[2] = PyBool_FromLong(c->visible);
    v[3] = PyFloat_FromDouble((double)c->x);
    v[4] = PyFloat_FromDouble((double)c->y);
    v[5] = PyLong_FromUnsignedLong((unsigned long)c->target_seq);
    v[6] = PyLong_FromLong(c->result);
    v[7] = PyFloat_FromDouble((double)c->err_mean);
    v[8] = PyFloat_FromDouble((double)c->err_max);
    v[9] = PyUnicode_DecodeUTF8(c->message, (Py_ssize_t)strnlen(c->message, sizeof c->message), "replace");
    for (i = 0; i < 10; i++) {
        if (!v[i]) {
            int k;
            for (k = 0; k < 10; k++) Py_XDECREF(v[k]);
            Py_DECREF(o);
            return NULL;
        }
    }
    for (i = 0; i < 10; i++) PyStructSequence_SetItem(o, i, v[i]);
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
static int g_exiting = 0;              /* the GIL's: the atexit close has begun */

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

/* For a wait that the exit's close ended, after it left the count. Its
 * thread is a daemon thread: threading joins the others before atexit
 * runs. Back in Python it would raise Closed while the interpreter
 * finalizes; threading prints the traceback, and a write to stderr that
 * holds the stream's lock when finalization starts stops the thread there,
 * so the flush of stderr at the end aborts the process ("Fatal Python
 * error: _enter_buffered_busy", CI on macOS, 2026-12-15). So the thread
 * stays here without the GIL until the process ends, as CPython itself
 * stops a daemon thread that asks for the GIL after finalization starts. */
static void ey_park_at_exit(void) {
    (void)PyEval_SaveThread();
    for (;;) (void)yrt_sleep_until(yrt_now_ns() + YRT_MS(1000), 0);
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

/* An enum argument: a member of the enum's class only. A bare int or a name
 * is refused, so a script has one spelling, the one a type checker sees
 * (docs/bindings.md, "One way"). */
static int ey_arg(PyObject* o, int e, const char* what, int* out) { return ysp_penum_arg(&ey_enum[e], o, what, out); }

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
/* A list of strings for the desc (eyelink_restore, commands): one string, a line
 * each, as the header takes them. An entry that is empty or holds a line
 * break would shift the header's numbering, so it is refused here; the
 * rest is the header's to check, and its error names the entry. */
#define EY_LIST_MAX 16
#define EY_LIST_LEN 256
#define EY_LINES_CAP (EY_LIST_MAX * EY_LIST_LEN)
static int ey_strlist(PyObject* o, const char* what, char* buf, const char** out) {
    Py_ssize_t i, len;
    size_t at = 0;
    *out = NULL;
    if (!o || o == Py_None) return 0;
    if (PyUnicode_Check(o) || PyBytes_Check(o) || !PySequence_Check(o)) {
        PyErr_Format(PyExc_TypeError, "%s: a list of str", what);
        return -1;
    }
    len = PySequence_Size(o);
    if (len < 0) return -1;
    if (len > EY_LIST_MAX) {
        PyErr_Format(PyExc_ValueError, "%s: at most %d entries", what, EY_LIST_MAX);
        return -1;
    }
    for (i = 0; i < len; i++) {
        PyObject* it = PySequence_GetItem(o, i);
        const char* s = NULL;
        Py_ssize_t sl = 0;
        if (!it) return -1;
        if (!PyUnicode_Check(it)) {
            PyErr_Format(PyExc_TypeError, "%s[%d]: a str", what, (int)i);
        } else if ((s = PyUnicode_AsUTF8AndSize(it, &sl)) != NULL &&
                   (sl < 1 || sl >= EY_LIST_LEN || (Py_ssize_t)strlen(s) != sl || memchr(s, '\n', (size_t)sl))) {
            PyErr_Format(PyExc_ValueError, "%s[%d]: 1 to %d bytes, no NUL, no line break", what, (int)i,
                         EY_LIST_LEN - 1);
            s = NULL;
        }
        if (s) {
            memcpy(buf + at, s, (size_t)sl);
            at += (size_t)sl;
            buf[at++] = '\n';
        }
        Py_DECREF(it);
        if (!s) return -1;
    }
    buf[at ? at - 1 : 0] = '\0';
    if (len) *out = buf;
    return 0;
}

static int ey_mouse(PyObject* o, yeye_mouse_desc* m) {
    static const char* const keys[] = { "rate_hz", "eyes", "ppd", "noise_px", "offset_x", "offset_y", "dropout",
                                        "latency", "clock_offset", "drift_ppm", "sacc_deg_s", "vel_window", "seed" };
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
            if (ey_arg(v, YEB_EYE, "mouse['eyes']", &e) < 0) return -1;
            m->eyes = yeb_mouse_eyes(e);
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

/* The WEBCAM settings from a dict: yeye_cam_desc's fields, settle and
 * capture in seconds, cpus a collection of CPU numbers. An unknown key is
 * an error, as for mouse=; 0 or a missing key takes the header's default,
 * and the header checks the ranges. *keep holds model_dir's bytes until the
 * open has copied them. ort_api_base is not bound (docs/bindings.md). */
static int ey_cam(PyObject* o, yeye_cam_desc* cd, PyObject** keep) {
    static const char* const keys[] = { "model_dir", "max_w", "max_h", "threads", "settle", "capture", "ppd",
                                        "lambda", "max_rows", "image_mode", "cpus", "workers" };
    PyObject *k, *v;
    Py_ssize_t pos = 0;
    int i;
    memset(cd, 0, sizeof *cd);
    if (!PyDict_Check(o)) { PyErr_SetString(PyExc_TypeError, "cam: a dict of the webcam's settings"); return -1; }
    while (PyDict_Next(o, &pos, &k, &v)) {
        const char* name = PyUnicode_Check(k) ? PyUnicode_AsUTF8AndSize(k, NULL) : NULL;
        if (!name) {
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "cam: the keys are str");
            return -1;
        }
        for (i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if (strcmp(name, keys[i]) == 0) break;
        if (i == (int)(sizeof keys / sizeof keys[0])) {
            PyErr_Format(PyExc_ValueError, "cam: no setting '%s'", name);
            return -1;
        }
        if (i == 0) {   /* str, bytes or os.PathLike, in the file system's encoding */
            if (!PyUnicode_FSConverter(v, keep)) return -1;
            cd->model_dir = PyBytes_AsString(*keep);
        } else if (i == 9) {
            if (!PyBool_Check(v)) { PyErr_SetString(PyExc_TypeError, "cam['image_mode']: a bool"); return -1; }
            cd->image_mode = v == Py_True;
        } else if (i == 10) {
            PyObject *it, *c;
            /* a str iterates too, and its digits would read as CPUs */
            it = PyUnicode_Check(v) || PyBytes_Check(v) ? NULL : PyObject_GetIter(v);
            if (!it) {
                PyErr_Clear();
                PyErr_SetString(PyExc_TypeError, "cam['cpus']: a collection of CPU numbers (ints)");
                return -1;
            }
            while ((c = PyIter_Next(it))) {
                long long n = PyLong_Check(c) && !PyBool_Check(c) ? PyLong_AsLongLong(c) : -1;
                Py_DECREF(c);
                PyErr_Clear();   /* an overflow is out of range below */
                if (yeb_cam_cpu(cd, n) < 0) {
                    Py_DECREF(it);
                    PyErr_SetString(PyExc_ValueError, "cam['cpus']: CPU numbers, ints 0 to 1023");
                    return -1;
                }
            }
            Py_DECREF(it);
            if (PyErr_Occurred()) return -1;
        } else if (i == 4 || i == 5) {
            int64_t ns;
            if (ey_seconds(v, i == 4 ? "cam['settle']" : "cam['capture']", EY_S_POS, &ns) < 0) return -1;
            if (i == 4) cd->settle_ns = ns;
            else cd->capture_ns = ns;
        } else if (i == 6 || i == 7) {
            double f = PyFloat_AsDouble(v);
            if (f == -1.0 && PyErr_Occurred()) return -1;
            /* a value that converts to 0 would run with the default */
            if (f != 0.0 && (float)f == 0.0f) {
                PyErr_Format(PyExc_ValueError, "cam['%s']: below a float's range (0 or at least 1e-38)", name);
                return -1;
            }
            if (i == 6) cd->ppd = (float)f;
            else cd->lambda = (float)f;
        } else {   /* max_w, max_h, threads, max_rows, workers */
            long long n;
            int iv;
            if (!PyLong_Check(v) || PyBool_Check(v)) { PyErr_Format(PyExc_TypeError, "cam['%s']: an int", name); return -1; }
            n = PyLong_AsLongLong(v);
            if (n == -1 && PyErr_Occurred()) {
                if (!PyErr_ExceptionMatches(PyExc_OverflowError)) return -1;
                PyErr_Clear();
            }
            iv = n < -1 ? -1 : n > 1000000 ? 1000000 : (int)n;   /* out of range either way: the header says so */
            if (i == 1) cd->max_w = iv;
            else if (i == 2) cd->max_h = iv;
            else if (i == 3) cd->threads = iv;
            else if (i == 8) cd->max_rows = iv;
            else cd->workers = iv;
        }
    }
    return 0;
}

static int tracker_open(TrackerObject* t, PyObject* args, PyObject* kwds, PyObject** cam_keep);

static int Tracker_init(PyObject* self, PyObject* args, PyObject* kwds) {
    PyObject* cam_keep = NULL;
    int rc = tracker_open(TR(self), args, kwds, &cam_keep);
    Py_XDECREF(cam_keep);
    return rc;
}

static int tracker_open(TrackerObject* t, PyObject* args, PyObject* kwds, PyObject** cam_keep) {
    static char* kw[] = { "backend", "address", "port", "role", "device", "lib_path", "dummy", "screen",
                          "gaze_events", "stream", "queue", "clock", "msg_offset", "probe", "max_width", "retry",
                          "silent", "poll", "no_elevate", "neon_tcp", "fake", "serial", "mouse", "cam", "eyelink_restore",
                          "commands", NULL };
    PyObject *backend_o, *screen_o = NULL, *clock_o = NULL, *msg_o = NULL, *probe_o = NULL, *mw_o = NULL,
             *retry_o = NULL, *silent_o = NULL, *poll_o = NULL, *mouse_o = NULL, *cam_o = NULL, *restore_o = NULL,
             *commands_o = NULL;
    char rs_buf[EY_LINES_CAP], cc_buf[EY_LINES_CAP];
    const char *address = NULL, *role = NULL, *lib_path = NULL, *serial = NULL;
    int port = 0, dummy = 0, gaze_events = 0, no_elevate = 0, neon_tcp = 0, fake = 0, rc;
    unsigned int device = 1, stream = YEB_STREAM_DEFAULT, queue = YEB_QUEUE_DEFAULT;
    PyObject *device_o = NULL, *stream_o = NULL, *queue_o = NULL;
    yeye_desc d;
    yeye_mouse_desc md;
    yeye_cam_desc cd;
    yeb_eye* b;
    char err[300];

    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|$zizOzpOpOOOOOOOOOpppzOOOO", kw, &backend_o, &address, &port, &role,
                                     &device_o, &lib_path, &dummy, &screen_o, &gaze_events, &stream_o, &queue_o, &clock_o,
                                     &msg_o, &probe_o, &mw_o, &retry_o, &silent_o, &poll_o, &no_elevate, &neon_tcp,
                                     &fake, &serial, &mouse_o, &cam_o, &restore_o, &commands_o))
        return -1;
    if (t->b) { PyErr_SetString(EyError, "Tracker: already opened; make a new Tracker"); return -1; }
    memset(&d, 0, sizeof d);
    if (ey_arg(backend_o, YEB_BACKEND, "backend", &d.backend) < 0) return -1;
    if (mouse_o && mouse_o != Py_None) {
        if (d.backend != YEYE_BACKEND_MOUSE) {
            PyErr_SetString(PyExc_ValueError, "mouse: only with Backend.MOUSE");
            return -1;
        }
        if (ey_mouse(mouse_o, &md) < 0) return -1;
        d.mouse = &md;   /* the header copies the knobs at open */
    }
    if (cam_o && cam_o != Py_None) {
        if (d.backend != YEYE_BACKEND_WEBCAM) {
            PyErr_SetString(PyExc_ValueError, "cam: only with Backend.WEBCAM");
            return -1;
        }
        if (ey_cam(cam_o, &cd, cam_keep) < 0) return -1;
        d.cam = &cd;   /* the header copies it at open, model_dir too */
    }
    if (clock_o && ey_arg(clock_o, YEB_CLOCK, "clock", &d.clock) < 0) return -1;
    if (msg_o && ey_arg(msg_o, YEB_MSG_OFFSET, "msg_offset", &d.msg_offset) < 0) return -1;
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
    if (ey_strlist(restore_o, "eyelink_restore", rs_buf, &d.eyelink_restore) < 0 ||
        ey_strlist(commands_o, "commands", cc_buf, &d.commands) < 0)
        return -1;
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
        PyErr_SetString(PyExc_ValueError, "fake: only with Backend.EYELINK (the fake is a libeyelink_core)");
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
        /* the last slice by the clock before it (ysp/eye.h 0.10.0's rule):
         * a clock read after the slice also counts the wait for the GIL,
         * and gave False for a tracker that ran meanwhile (.1) */
        int64_t now = yrt_now_ns(), slice = end - now;
        int last = slice <= EY_SLICE_NS;
        if (slice > EY_SLICE_NS) slice = EY_SLICE_NS;
        if (slice < 0) slice = 0;
        Py_BEGIN_ALLOW_THREADS
        rc = yeye_wait_running(t->b->e, slice);
        Py_END_ALLOW_THREADS
        if (rc != YEYE_ERR_TIMEOUT || last) break;
        /* a close on another thread (or the exit's) ends the wait */
        if (t->closing) {
            tr_leave(t);
            if (g_exiting) ey_park_at_exit();
            return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: closed during the wait");
        }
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
    /* events returned to a daemon thread at the exit would run Python there
     * while the interpreter finalizes, as a Closed would in wait_running */
    if (t->closing && g_exiting) ey_park_at_exit();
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
             rc == YEYE_ERR_NA ? " (the backend is not Backend.MOUSE)"
             : rc == YEYE_ERR_ARG ? " (x, y finite and within 1e7 px unless blink or lost)"
             : rc == YEYE_ERR_FULL ? " (1024 feeds wait for the reader)" : "");
    return ey_fail(EyError, rc, msg);
}

/* ---- the webcam's feed ---- */

/* A frame is read in place when its rows are tight pixels with a positive
 * row stride (a C-contiguous array, or a crop of rows and columns): the
 * header takes a pitch and copies the frame into its queue. Any other view
 * of H x W x C uint8 (flipped, transposed, a channel slice) is copied once
 * into C order, so the inputs that memoryview.tobytes() took still go in.
 * fmt: the format given, 0 for the one the channels name. The caller
 * releases *b after the feed. */
static int ey_frame(PyObject* o, int fmt, yeye_frame* f, ysp_pbuf* b) {
    const Py_ssize_t* st;
    Py_ssize_t h, w, c;
    const char* bfmt;
    int want;
    if (ysp_pbuf_get(o, b) < 0) {
        PyErr_Clear();
        PyErr_SetString(PyExc_TypeError, "frame: a buffer of uint8 (a NumPy array, a memoryview)");
        return -1;
    }
    bfmt = b->v.format ? b->v.format : "B";
    if (bfmt[0] == '@' || bfmt[0] == '=' || bfmt[0] == '<' || bfmt[0] == '>' || bfmt[0] == '!') bfmt++;
    if (strcmp(bfmt, "B") != 0) {
        PyErr_Format(PyExc_TypeError, "frame: uint8 pixels (buffer format 'B', got '%s')", bfmt);
        return -1;
    }
    if (b->v.ndim != 3) {
        PyErr_Format(PyExc_ValueError, "frame: 3 dimensions, height x width x channels (got %d)", b->v.ndim);
        return -1;
    }
    h = b->v.shape[0];
    w = b->v.shape[1];
    c = b->v.shape[2];
    if (c != 3 && c != 4) {
        PyErr_Format(PyExc_ValueError, "frame: 3 or 4 channels (got %zd)", c);
        return -1;
    }
    if (h < 1 || w < 1 || h > INT_MAX || w > INT_MAX / 4) {
        PyErr_Format(PyExc_ValueError, "frame: %zd x %zd pixels", h, w);
        return -1;
    }
    want = c == 3 ? YEYE_PIX_RGB24 : YEYE_PIX_RGBA32;
    if (fmt) {
        int bpp = fmt == YEYE_PIX_RGB24 || fmt == YEYE_PIX_BGR24 ? 3 : 4;
        if (bpp != c) {
            char up[16];
            const char* n = yeb_enum_name(YEB_PIXEL_FORMAT, fmt);
            size_t k;
            for (k = 0; n[k] && k + 1 < sizeof up; k++) up[k] = (char)(n[k] >= 'a' && n[k] <= 'z' ? n[k] - 32 : n[k]);
            up[k] = '\0';
            PyErr_Format(PyExc_ValueError, "format: PixelFormat.%s takes %d channels, the frame has %zd", up, bpp, c);
            return -1;
        }
        want = fmt;
    }
    st = b->v.strides;
    if (!b->v.suboffsets && st && st[2] == 1 && st[1] == c && st[0] >= w * c && st[0] <= INT_MAX) {
        f->pixels = b->v.buf;
        f->pitch = (int)st[0];
    } else {
        if (ysp_pbuf_c(b, 1) < 0) return -1;
        f->pixels = b->p;
        f->pitch = (int)(w * c);
    }
    f->w = (int)w;
    f->h = (int)h;
    f->format = want;
    return 0;
}

static PyObject* Tracker_cam_feed(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "frame", "t", "format", NULL };
    TrackerObject* t = TR(self);
    PyObject *frame_o, *t_o = NULL, *fmt_o = NULL;
    ysp_pbuf pb;
    yeye_frame f;
    int fmt = 0, rc;
    char msg[200];
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|O$O", kw, &frame_o, &t_o, &fmt_o)) return NULL;
    memset(&f, 0, sizeof f);
    if (t_o && t_o != Py_None && ey_seconds(t_o, "t", 0, &f.t_ns) < 0) return NULL;
    if (fmt_o && fmt_o != Py_None && ey_arg(fmt_o, YEB_PIXEL_FORMAT, "format", &fmt) < 0) return NULL;
    if (ey_frame(frame_o, fmt, &f, &pb) < 0) { ysp_pbuf_release(&pb); return NULL; }
    if (tr_enter(t) < 0) { ysp_pbuf_release(&pb); return NULL; }
    /* the copy of a 1280 x 720 frame takes about a tenth of a ms: other
     * threads run meanwhile; tr_enter keeps close() out until it ends, and
     * the export keeps a bytearray from resizing under it */
    Py_BEGIN_ALLOW_THREADS
    rc = yeye_cam_feed(t->b->e, &f);
    Py_END_ALLOW_THREADS
    tr_leave(t);
    ysp_pbuf_release(&pb);
    if (rc == YEYE_OK) Py_RETURN_NONE;
    /* the feed writes no message (any thread may call it) */
    snprintf(msg, sizeof msg, "cam_feed: ysp_eye: %s%s", yeye_strerror(rc),
             rc == YEYE_ERR_NA ? " (the backend is not Backend.WEBCAM)"
             : rc == YEYE_ERR_ARG ? " (the frame is larger than cam's max_w x max_h)"
             : rc == YEYE_ERR_STATE ? " (closed, or cam_lost() said the camera is gone)"
             : rc == YEYE_ERR_BUSY ? " (another thread feeds)" : "");
    return ey_fail(EyError, rc, msg);
}

static PyObject* Tracker_cam_lost(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "why", NULL };
    TrackerObject* t = TR(self);
    const char* why = NULL;
    int rc;
    char msg[160];
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|z", kw, &why)) return NULL;
    if (tr_check(t) < 0) return NULL;
    rc = yeye_cam_lost(t->b->e, why);
    if (rc == YEYE_OK) Py_RETURN_NONE;
    snprintf(msg, sizeof msg, "cam_lost: ysp_eye: %s%s", yeye_strerror(rc),
             rc == YEYE_ERR_NA ? " (the backend is not Backend.WEBCAM)" : "");
    return ey_fail(EyError, rc, msg);
}

static PyObject* ey_cam_stage(const yeye_cam_stage* g) {
    return Py_BuildValue("{s:K,s:d,s:d,s:d,s:d}", "n", (unsigned long long)g->n, "mean", g->mean_ms / 1e3,
                         "p50", g->p50_ms / 1e3, "p99", g->p99_ms / 1e3, "max", g->max_ms / 1e3);
}

static PyObject* Tracker_cam_stats(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yeye_cam_stats s;
    PyObject *stages, *since;
    int rc, k;
    char msg[160];
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    tr_settle(t);
    rc = yeb_cam_stats(t->b, &s);
    if (rc != YEYE_OK) {
        snprintf(msg, sizeof msg, "cam_stats: ysp_eye: %s%s", yeye_strerror(rc),
                 rc == YEYE_ERR_NA ? " (the backend is not Backend.WEBCAM)" : "");
        return ey_fail(rc == YEYE_ERR_STATE ? EyClosed : EyError, rc, msg);
    }
    stages = PyDict_New();
    for (k = 0; stages && k < YEYE_CAM_STAGES; k++) {
        PyObject* g = ey_cam_stage(&s.stage[k]);
        if (!g || PyDict_SetItemString(stages, yeb_cam_stages[k], g) < 0) Py_CLEAR(stages);
        Py_XDECREF(g);
    }
    if (!stages) return NULL;
    if (s.stalled_since) since = ey_s(s.stalled_since);
    else { since = Py_None; Py_INCREF(since); }
    return Py_BuildValue("{s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:N,s:I,s:O,s:N,s:N}", "fed", (unsigned long long)s.fed,
                         "refused", (unsigned long long)s.refused, "dropped", (unsigned long long)s.dropped,
                         "processed", (unsigned long long)s.processed, "faces", (unsigned long long)s.faces,
                         "lost", (unsigned long long)s.lost, "stalls", (unsigned long long)s.stalls,
                         "stalled_since", since, "rows", (unsigned)s.rows,
                         "calibrated", s.calibrated ? Py_True : Py_False,
                         "latency", PyFloat_FromDouble((double)s.latency_ns / 1e9), "stages", stages);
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

static PyObject* Tracker_eyelink_read(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "name", "timeout", NULL };
    TrackerObject* t = TR(self);
    const char* name;
    PyObject* t_o = NULL;
    int64_t timeout = YRT_S(1);
    char reply[256];
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|O", kw, &name, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "timeout", 0, &timeout) < 0) return NULL;
    if (tr_enter(t) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = yeye_eyelink_read(t->b->e, name, reply, sizeof reply, timeout);
    Py_END_ALLOW_THREADS
    tr_leave(t);
    if (rc < 0) return ey_rc(t, rc, "eyelink_read");
    if (timeout == 0) Py_RETURN_NONE;
    return PyUnicode_DecodeUTF8(reply, (Py_ssize_t)strlen(reply), "replace");
}

static PyObject* Tracker_eyelink_saved(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    PyObject* d;
    char value[YEYE_EYELINK_VALUE_MAX];
    int k, n, rc = YEYE_OK;
    if (tr_enter(t) < 0) return NULL;
    n = t->b->e->rs_n;
    d = PyDict_New();
    for (k = 0; d && k < n; k++) {
        PyObject* v;
        rc = yeye_eyelink_saved(t->b->e, k, value, sizeof value);
        if (rc == YEYE_ERR_STATE) break;
        v = rc == YEYE_OK ? PyUnicode_DecodeUTF8(value, (Py_ssize_t)strlen(value), "replace") : (Py_INCREF(Py_None), Py_None);
        if (!v || PyDict_SetItemString(d, t->b->e->rs_name[k], v) < 0) Py_CLEAR(d);
        Py_XDECREF(v);
    }
    tr_leave(t);
    if (rc == YEYE_ERR_STATE) {
        Py_XDECREF(d);
        return ey_fail(EyError, YEYE_ERR_STATE, "eyelink_saved: the first connect has not read them yet");
    }
    return d;
}

static PyObject* Tracker_pupil_core_notify(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "subject", "payload", "timeout", NULL };
    TrackerObject* t = TR(self);
    const char* subject;
    PyObject *p_o = NULL, *t_o = NULL;
    Py_buffer view;
    int64_t timeout = YRT_S(1);
    int rc, have = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|OO", kw, &subject, &p_o, &t_o)) return NULL;
    if (t_o && t_o != Py_None && ey_seconds(t_o, "timeout", 0, &timeout) < 0) return NULL;
    if (p_o && p_o != Py_None) {
        if (PyUnicode_Check(p_o)) {
            PyErr_SetString(PyExc_TypeError, "payload: msgpack bytes (msgpack.packb({...})), not str");
            return NULL;
        }
        if (PyObject_GetBuffer(p_o, &view, PyBUF_SIMPLE) < 0) return NULL;
        have = 1;
    }
    if (tr_enter(t) < 0) {
        if (have) PyBuffer_Release(&view);
        return NULL;
    }
    Py_BEGIN_ALLOW_THREADS
    rc = yeye_pupil_core_notify(t->b->e, subject, have ? view.buf : NULL, have ? (size_t)view.len : 0, timeout);
    Py_END_ALLOW_THREADS
    tr_leave(t);
    if (have) PyBuffer_Release(&view);
    if (rc < 0) return ey_rc(t, rc, "pupil_core_notify");
    Py_RETURN_NONE;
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
    TrackerObject* t = TR(self);
    PyObject* what_o;
    double x = 0.0, y = 0.0;
    int what;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|dd", kw, &what_o, &x, &y)) return NULL;
    if (ey_arg(what_o, YEB_CAL_WHAT, "what", &what) < 0) return NULL;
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

/* The flip onset of a target's first frame. False, not an error, when
 * the target is no longer shown: the procedure can move on between the
 * poll and the flip, and a frame loop must not stop on that race. */
static PyObject* Tracker_cal_shown(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "target_seq", "onset", NULL };
    TrackerObject* t = TR(self);
    long long seq;
    PyObject *seq_o, *on_o;
    int64_t onset;
    int rc;
    char msg[160];
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OO", kw, &seq_o, &on_o)) return NULL;
    seq = PyLong_AsLongLong(seq_o);
    if (seq == -1 && PyErr_Occurred()) return NULL;
    if (seq <= 0 || seq > 0xffffffffll) { PyErr_SetString(PyExc_ValueError, "target_seq: 1 to 4294967295"); return NULL; }
    if (ey_seconds(on_o, "onset", EY_S_POS, &onset) < 0) return NULL;
    if (onset <= 0) { PyErr_SetString(PyExc_ValueError, "onset: seconds on now(), > 0"); return NULL; }
    if (tr_check(t) < 0) return NULL;
    rc = yeye_cal_shown(t->b->e, (uint32_t)seq, onset);
    if (rc == YEYE_OK) Py_RETURN_TRUE;
    /* open (tr_check): STATE says the target is not shown now */
    if (rc == YEYE_ERR_STATE) Py_RETURN_FALSE;
    /* yeye_cal_shown writes no message (any thread may call it) */
    snprintf(msg, sizeof msg, "cal_shown: ysp_eye: %s%s", yeye_strerror(rc),
             rc == YEYE_ERR_NA ? " (the backend draws no targets: Core, Neon)" : "");
    return ey_fail(EyError, rc, msg);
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
    out = Py_BuildValue("{s:N,s:N,s:I,s:I,s:I,s:O,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:I,s:K,"
                        "s:N,s:N,s:N,s:N,s:N,s:d,s:N,s:N,s:N,s:K,s:K,s:K,s:K,s:k,s:k,s:k,s:i,s:i}",
                        "state", ey_out(YEB_STATE, s.state), "record", ey_out(YEB_RECORD_STATE, s.record),
                        "opens", (unsigned)s.opens,
                        "open_fails", (unsigned)s.open_fails, "demoted", (unsigned)s.demoted,
                        "rt_filter", s.rt_filter ? Py_True : Py_False,
                        "samples", (unsigned long long)s.samples, "events", (unsigned long long)s.events,
                        "items", (unsigned long long)s.items, "link_gaps", (unsigned long long)s.link_gaps,
                        "dropped", (unsigned long long)s.dropped, "clamped", (unsigned long long)s.clamped,
                        "no_sink", (unsigned long long)s.no_sink, "marks", (unsigned long long)s.marks,
                        "marks_failed", (unsigned long long)s.marks_failed, "probes", (unsigned long long)s.probes,
                        "probe_timeouts", (unsigned long long)s.probe_timeouts,
                        "probe_backoffs", (unsigned)s.probe_backoffs,
                        "stream_dropped", (unsigned long long)(t->b->stream_n ? yeye_stream_dropped(&t->b->stream) : 0u),
                        "last_rx", ey_s(s.last_rx_ns), "latency", ey_sns(s.latency_ns),
                        "latency_max", ey_sns(s.latency_max_ns), "busy", ey_sns(s.busy_ns),
                        "bracket_minus_sdk", ey_sns(s.bracket_minus_sdk_ns), "measured_hz", s.measured_hz,
                        "last_result", ey_out(YEB_ERROR_CODE, s.last_result), "bracket", br, "sdk", sd,
                        "queued", (unsigned long long)qn, "queue_events", (unsigned long long)qev,
                        "queue_dropped", (unsigned long long)qdrop, "queue_max_used", (unsigned long long)qmax,
                        "queue_capacity", (unsigned long)q->cap, "stream_capacity", (unsigned long)t->b->stream_n,
                        "stream_pending", (unsigned long)yeb_stream_pending(t->b), "eyelink_mode", s.eyelink_mode,
                        "commands_failed", s.commands_failed);
    return out;
}

static PyObject* Tracker_info(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yeye_info i;
    int filled;
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    tr_settle(t);
    yeye_info_get(t->b->e, &i);
    /* the backend fills units at RUNNING; before it eyes 0 would read as
     * LEFT, so the three fields it fills then are None */
    filled = i.units != 0;
    return Py_BuildValue("{s:N,s:i,s:N,s:i,s:N,s:N,s:O,s:O,s:s,s:s,s:s,s:i,s:i,s:s}",
                         "backend", ey_out(YEB_BACKEND, t->b->e->d.backend), "kind", i.kind,
                         "eyes", filled ? ey_out_opt(YEB_EYE, i.eyes, -1) : (Py_INCREF(Py_None), Py_None),
                         "rate_hz", i.rate_hz, "units", ey_out_opt(YEB_UNITS, i.units, 0),
                         "pupil_unit", filled ? ey_out_opt(YEB_PUPIL_UNIT, i.pupil_unit, 0) : (Py_INCREF(Py_None), Py_None),
                         "calibration", i.calibration ? Py_True : Py_False,
                         "dummy", i.dummy ? Py_True : Py_False, "model", i.model, "lib", i.lib,
                         "lib_path", i.lib_path, "scene_w", i.scene_w, "scene_h", i.scene_h, "serial", i.serial);
}

static PyObject* Tracker_source(PyObject* self, PyObject* Py_UNUSED(a)) {
    TrackerObject* t = TR(self);
    yin_source s;
    if (!t->b) return ey_fail(EyClosed, YEYE_ERR_STATE, "ysp_eye: the tracker is not open");
    s = yeye_source(t->b->e);
    return Py_BuildValue("{s:N,s:N,s:O,s:k,s:N,s:N,s:L,s:L,s:s}",
                         "kind", ey_out(YEB_KIND, s.kind), "tier", ey_out(YEB_TIER, s.tier),
                         "partial", s.partial ? Py_True : Py_False,
                         "device", (unsigned long)s.device, "lo", ey_sns(s.lo_ns), "hi", ey_sns(s.hi_ns),
                         "lo_ns", (long long)s.lo_ns, "hi_ns", (long long)s.hi_ns, "note", s.note ? s.note : "");
}

static PyObject* Tracker_get_state(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    (void)c;
    if (!t->b) return ey_out(YEB_STATE, YEYE_CLOSED);
    tr_settle(t);
    return ey_out(YEB_STATE, yeye_state(t->b->e));
}

static PyObject* Tracker_get_record_state(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    (void)c;
    if (!t->b) return ey_out(YEB_RECORD_STATE, YEYE_RECORD_OFF);
    tr_settle(t);
    return ey_out(YEB_RECORD_STATE, yeye_record_state(t->b->e));
}

static PyObject* Tracker_get_error(PyObject* self, void* c) {
    TrackerObject* t = TR(self);
    char msg[300];
    (void)c;
    if (!t->b) return PyUnicode_FromString("");
    tr_settle(t);
    /* a FAILED tracker's reason: a state read puts it in yeye_error()
     * (ysp/eye.h 0.12.0; before, the reader wrote it under the lock that
     * the state read takes) */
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
EY_GET(backend, ey_out(YEB_BACKEND, b->e->d.backend))
EY_GET(role, PyUnicode_FromString(b->e->role_buf))
EY_GET(address, PyUnicode_FromString(b->e->addr_buf))
EY_GET(device, PyLong_FromUnsignedLong((unsigned long)b->e->d.device))
EY_GET(fake, PyBool_FromLong(b->fake))
#undef EY_GET

/* Each docstring starts with its signature in CPython's __text_signature__
 * form ("name($self, ...)\n--\n\n"), so inspect.signature() and mypy's
 * stubtest see the parameters; the types are in ysp/eye.pyi
 * (eye.pyi.in, tools/gen_stubs.py). */
static PyGetSetDef Tracker_getset[] = {
    { "state", Tracker_get_state, NULL, "The tracker's State.", NULL },
    { "record_state", Tracker_get_record_state, NULL, "The recording's RecordState.", NULL },
    { "error", Tracker_get_error, NULL, "The last error message (yeye_error()).", NULL },
    { "is_open", Tracker_get_is_open, NULL, "False after close().", NULL },
    { "pending", Tracker_get_pending, NULL, "Events waiting in the queue.", NULL },
    { "backend", Tracker_get_backend, NULL, "The Backend.", NULL },
    { "role", Tracker_get_role, NULL, "The role (logged; 'eye' by default).", NULL },
    { "address", Tracker_get_address, NULL, "The tracker's address, the default filled in; '' for MOUSE and WEBCAM, which have none.", NULL },
    { "device", Tracker_get_device, NULL, "The device index of the events (yin_event.device).", NULL },
    { "fake", Tracker_get_fake, NULL, "True on the fake libeyelink_core.", NULL },
    { NULL }
};

#define EY_KW (METH_VARARGS | METH_KEYWORDS)
#define EY_FN(f) ((PyCFunction)(void (*)(void))(f))

static PyMethodDef Tracker_methods[] = {
    { "close", Tracker_close, METH_NOARGS,
      "close($self, /)\n--\n\n"
      "Stop the reader: a recording stops, a file the session opened closes, the link closes. Waits for "
      "a connect in progress (EyeLink without a tracker: up to 3 s), and for other threads' requests in progress "
      "(command, record_*, file_*) up to their timeouts; wait() and wait_running() on other threads end at once "
      "(wait_running raises Closed). The GIL is released meanwhile. Twice is harmless." },
    { "__enter__", Tracker_enter, METH_NOARGS, "__enter__($self, /)\n--\n\nThe Tracker itself." },
    { "__exit__", Tracker_exit, METH_VARARGS, "__exit__($self, /, *args)\n--\n\nclose(); returns False." },
    { "wait_running", EY_FN(Tracker_wait_running), EY_KW,
      "wait_running($self, /, timeout)\n--\n\n"
      "Wait for State.RUNNING (seconds; math.inf: no end). False on a timeout; raises Error when the tracker "
      "ends State.FAILED." },
    { "newest", Tracker_newest, METH_NOARGS,
      "newest($self, /)\n--\n\n"
      "The newest Sample, from the header's lock-free slot; None before the first sample, or when the reader "
      "held the slot for 50 us (keep the last one for that frame)." },
    { "samples", EY_FN(Tracker_samples), EY_KW,
      "samples($self, /, max=0)\n--\n\n"
      "The stream ring's samples since the last call, oldest first, as columns: an array.array per Sample "
      "field (t and unc 'd' seconds, t_ns and dev_ns 'q', the gaze, pupil, q and ppd 'f' float32, seq 'I', "
      "flags 'H' with SampleFlag values). numpy.asarray(col) views a column without a copy." },
    { "events", EY_FN(Tracker_events), EY_KW,
      "events($self, /, max=0)\n--\n\nThe queued eye Events, oldest first; does not wait." },
    { "wait", EY_FN(Tracker_wait), EY_KW,
      "wait($self, /, timeout, max=0)\n--\n\n"
      "Wait up to timeout seconds for an event, then take the queued Events." },
    { "clear", Tracker_clear, METH_NOARGS, "clear($self, /)\n--\n\nDrop the queued events; how many." },
    { "mark", EY_FN(Tracker_mark), EY_KW,
      "mark($self, /, text, t=None)\n--\n\n"
      "A message for the tracker's data file about an event at t (seconds on now(); None: now), for example a "
      "flip's onset. Queues and returns the mark's number; never waits." },
    { "command", EY_FN(Tracker_command), EY_KW,
      "command($self, /, text, timeout=1.0)\n--\n\n"
      "A raw command and the tracker's reply. timeout 0 queues it and returns None. Raises Error (code "
      "ErrorCode.TRACKER) when the tracker refuses it." },
    { "eyelink_read", EY_FN(Tracker_eyelink_read), EY_KW,
      "eyelink_read($self, /, name, timeout=1.0)\n--\n\n"
      "EyeLink: the value of the tracker's variable name ('sample_rate', 'screen_pixel_coords') as the tracker "
      "writes it, for example '0.000000,0.000000,1919.000000,1079.000000'. timeout 0 queues it and returns None "
      "(the record has the reply). Raises Error (ErrorCode.TRACKER: the tracker does not know the name; NA: "
      "another backend or the library's simulation; ARG: empty, over 240 characters, a space, '=' or a control "
      "character)." },
    { "pupil_core_notify", EY_FN(Tracker_pupil_core_notify), EY_KW,
      "pupil_core_notify($self, /, subject, payload=None, timeout=1.0)\n--\n\n"
      "Pupil Core: a notification through Pupil Remote, topic 'notify.<subject>'. payload: the other keys as one "
      "msgpack map (bytes, for example msgpack.packb({'name': 'Annotation_Capture'}, use_bin_type=True)), at most "
      "1024 bytes; eye.h writes 'subject'. timeout 0 queues it. Raises Error (ARG: a subject other than 1 "
      "to 127 letters, digits, '.', '_' or '-', or a payload that is not one map of string keys, or has 'subject' "
      "or 'topic'; NA: EyeLink, Neon, the webcam; TRACKER: Capture did not forward it). The mouse emulation "
      "logs it and ignores it." },
    { "eyelink_saved", Tracker_eyelink_saved, METH_NOARGS,
      "eyelink_saved($self, /)\n--\n\n"
      "EyeLink: what the first connect read for each name of eyelink_restore=, before any command: a dict of name to "
      "value, None for a name the tracker refused, did not answer, or whose value is too long to write back (the "
      "COMMAND record says which). close() writes each value back. Raises Error (ErrorCode.STATE) before the "
      "first connect has read them." },
    { "record_start", EY_FN(Tracker_record_start), EY_KW,
      "record_start($self, /, timeout=2.0)\n--\n\n"
      "Wait until the tracker records. timeout 0 queues it (watch record_state)." },
    { "record_stop", EY_FN(Tracker_record_stop), EY_KW,
      "record_stop($self, /, timeout=2.0)\n--\n\nWait until the tracker stops recording." },
    { "file_open", EY_FN(Tracker_file_open), EY_KW,
      "file_open($self, /, name, timeout=5.0)\n--\n\n"
      "Open the tracker's data file (EyeLink: 1 to 8 letters, digits or underscores, then .edf or nothing)." },
    { "file_close", EY_FN(Tracker_file_close), EY_KW,
      "file_close($self, /, timeout=5.0)\n--\n\nClose the tracker's data file." },
    { "file_receive", EY_FN(Tracker_file_receive), EY_KW,
      "file_receive($self, /, src, dest, timeout=120.0)\n--\n\n"
      "Copy the tracker's file src ('': the last one) to the local path dest; its size in bytes. Holds the "
      "reader (no samples, no marks) until it ends: stop recording first." },
    { "cal_start", EY_FN(Tracker_cal_start), EY_KW,
      "cal_start($self, /, what, x=0.0, y=0.0)\n--\n\n"
      "Start a CalWhat procedure (DRIFT at the target x, y in the tracker's coordinates). Queues and returns; "
      "drive it with cal_poll() from the frame loop." },
    { "cal_poll", Tracker_cal_poll, METH_NOARGS,
      "cal_poll($self, /)\n--\n\nThe calibration's state and target (Cal)." },
    { "cal_accept", Tracker_cal_accept, METH_NOARGS,
      "cal_accept($self, /)\n--\n\n"
      "CalState.TARGET: accept the fixation on the target; CalState.RESULT: keep the result (CalState.DONE)." },
    { "cal_key", Tracker_cal_key, METH_O,
      "cal_key($self, key, /)\n--\n\nA key to the tracker (EyeLink: 'c' 99, 'v' 118, Enter 13, Escape 27)." },
    { "cal_shown", EY_FN(Tracker_cal_shown), EY_KW,
      "cal_shown($self, /, target_seq, onset)\n--\n\n"
      "The flip onset (seconds on now()) of the first frame that drew target target_seq. The webcam starts the "
      "target's capture its settle time after it; EyeLink and the mouse record it. False when cal_poll() no longer "
      "shows that target; Error(ErrorCode.NA) on Core and Neon." },
    { "cal_stop", Tracker_cal_stop, METH_NOARGS,
      "cal_stop($self, /)\n--\n\nEnd the procedure; at CalState.RESULT discard the result (CalState.ABORTED)." },
    { "mouse_feed", EY_FN(Tracker_mouse_feed), EY_KW,
      "mouse_feed($self, /, x, y, t=None, *, blink=False, lost=False)\n--\n\n"
      "Backend.MOUSE: the position in display pixels at t (seconds on now(); None: now). blink: the eyes are "
      "closed; lost: out of view (with either, x and y may be NaN). The samples hold the newest position until "
      "the next feed. Raises Error (ErrorCode.FULL when 1024 feeds wait, ErrorCode.NA for another backend)." },
    { "cam_feed", EY_FN(Tracker_cam_feed), EY_KW,
      "cam_feed($self, /, frame, t=None, *, format=None)\n--\n\n"
      "Backend.WEBCAM: one camera frame, a buffer of uint8 height x width x 3 or 4 (a NumPy array, an OpenCV "
      "frame, a memoryview), rows top first, at its capture time t (seconds on now(); None: the call's time). "
      "format: a PixelFormat; None: RGB24 for 3 channels, RGBA32 for 4 (OpenCV's frames are BGR24). The header "
      "copies the frame and returns; the binding first copies it in C order, so any view goes in (a crop, a "
      "flipped or a transposed view, a channel slice). A frame the "
      "worker has not taken when the next comes is replaced (cam_stats()['dropped']). Raises Error (ErrorCode.ARG: "
      "larger than cam's max_w x max_h; STATE: closed, or after cam_lost(); NA: another backend)." },
    { "cam_lost", EY_FN(Tracker_cam_lost), EY_KW,
      "cam_lost($self, /, why=None)\n--\n\n"
      "Backend.WEBCAM: the camera is gone for good (unplugged, access revoked). The state goes State.LOST, then "
      "State.FAILED at the next connect try, with why in error; cam_feed() then raises. A new Tracker starts over." },
    { "cam_stats", Tracker_cam_stats, METH_NOARGS,
      "cam_stats($self, /)\n--\n\n"
      "Backend.WEBCAM: the frame counts (fed, refused, dropped, processed, faces, lost results, stalls), "
      "stalled_since (seconds on now() of the last frame before a stall in progress; None: none), the calibration "
      "rows, calibrated, latency (the newest result's age at its reading, seconds) and stages: for each of wait, "
      "detector, landmarks, strip, embedding, total and queue, n and mean, p50, p99 and max in seconds (p50 and p99 "
      "are histogram bounds). After close(), the counts at the close." },
    { "map_time", Tracker_map_time, METH_O,
      "map_time($self, dev_ns, /)\n--\n\n"
      "The ysp_rt time (seconds) of a device time in ns; None without a map." },
    { "stats", Tracker_stats, METH_NOARGS,
      "stats($self, /)\n--\n\nThe reader's counters, the two clock fits, the queue and the stream ring." },
    { "info", Tracker_info, METH_NOARGS,
      "info($self, /)\n--\n\nWho the tracker is: eyes, units and pupil_unit are None until State.RUNNING." },
    { "source", Tracker_source, METH_NOARGS,
      "source($self, /)\n--\n\nThe events' timing tier (ysp/input.h yin_source)." },
    { NULL }
};

static PyType_Slot Tracker_slots[] = {
    { Py_tp_doc, (void*)"Tracker(backend, *, address=None, port=0, role=None, device=1, lib_path=None, "
                        "dummy=False, screen=None, gaze_events=False, stream=16384, queue=4096, "
                        "clock=Clock.BRACKET, msg_offset=MsgOffset.TEXT, probe=None, max_width=None, retry=None, "
                        "silent=None, poll=None, no_elevate=False, neon_tcp=False, fake=False, serial=None, "
                        "mouse=None, cam=None, eyelink_restore=None, commands=None)\n--\n\n"
                        "An eye tracker (ysp/eye.h). backend: a Backend (MOUSE: the emulation, gaze from "
                        "mouse_feed()). port: Neon and Core only; dummy: EYELINK only (the other backends raise "
                        "Error). serial (Neon): the module serial to accept; another unit, at a connect or "
                        "a reconnect, ends the tracker State.FAILED before any sample. Returns while the reader "
                        "connects (State.OPENING); wait_running() waits for State.RUNNING. fake=True: the tests' "
                        "fake libeyelink_core (samples, events, calibration) instead of the real library. mouse: a "
                        "dict of the emulation's knobs (rate_hz, eyes an Eye, ppd, noise_px, offset_x, offset_y, "
                        "dropout, latency, clock_offset, drift_ppm, sacc_deg_s, vel_window, seed; times in "
                        "seconds), all off by default. cam (WEBCAM, which needs screen): a dict of the webcam's "
                        "settings (model_dir, max_w, max_h, threads, settle, capture, ppd, lambda, max_rows, "
                        "image_mode, cpus a collection of CPU numbers, workers; times in seconds; 0 or absent: the "
                        "default); lib_path is ONNX Runtime's library, else $YSP_ONNXRUNTIME_PATH, else the "
                        "platform's names; model_dir else $YSP_EYE_CAM_MODELS. eyelink_restore (EyeLink; MOUSE "
                        "takes it and saves nothing): up to 16 variable names that the first connect reads before "
                        "any command and close() writes back (eyelink_saved()). commands (EyeLink, Core; MOUSE logs and ignores "
                        "them): up to 16 commands sent at each connect after the header's own; a refused one is "
                        "logged and counted in stats()['commands_failed'], and the connect goes on." },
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

static PyObject* mod_close_all(PyObject* m, PyObject* Py_UNUSED(a)) {
    (void)m;
    while (g_open) tr_close(g_open);   /* tr_close unlinks it */
    Py_RETURN_NONE;
}

/* The atexit hook: _close_all, and a wait it ends does not return
 * (ey_park_at_exit). Not a module member, so the tests' _close_all between
 * tests leaves the waits of later tests their Closed. */
static PyObject* mod_at_exit(PyObject* m, PyObject* a) {
    g_exiting = 1;
    return mod_close_all(m, a);
}
static PyMethodDef mod_at_exit_def = { "_at_exit", mod_at_exit, METH_NOARGS, NULL };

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
      "now($module, /)\n--\n\n"
      "Seconds on the ysp_rt clock (QueryPerformanceCounter, CLOCK_MONOTONIC), the clock of every sample's and "
      "event's t." },
    { "_close_all", mod_close_all, METH_NOARGS, "_close_all($module, /)\n--\n\nCloses every open Tracker, as the exit does." },
    { "fake_reset", EY_FN(mod_fake_reset), EY_KW,
      "fake_reset($module, /, **settings)\n--\n\n"
      "The fake libeyelink_core's defaults (1 kHz, both eyes, 5 targets), then the settings. Only while no "
      "Tracker is open on the fake." },
    { "fake_set", EY_FN(mod_fake_set), EY_KW,
      "fake_set($module, /, **settings)\n--\n\n"
      "Change the fake while it runs: link_down=1 (the link drops), quiet=1 (no samples), open_block_ms, "
      "rate_hz, cal_targets, ..." },
    { "fake_state", mod_fake_state, METH_NOARGS,
      "fake_state($module, /)\n--\n\nThe fake's settings and counters." },
    { "fake_messages", mod_fake_messages, METH_NOARGS,
      "fake_messages($module, /)\n--\n\n"
      "The messages the fake tracker got, as (t, exectime, text) (t: seconds on now())." },
    { NULL }
};

static PyModuleDef ysp_eye_module = {
    PyModuleDef_HEAD_INIT, "ysp.eye",
    "ysp/eye.h: eye trackers (EyeLink, Pupil Labs Neon, Pupil Labs Core, a mouse emulation, a webcam) on the ysp_rt "
    "clock: the newest sample, the sample stream, eye events, marks, recording, the data file and calibration.",
    -1, module_methods, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_eye(void) {
    PyObject *m, *arr_mod, *enum_mod, *atexit_mod, *fn, *r;
    int e;
    yeb_fake_reset();
    m = PyModule_Create(&ysp_eye_module);
    if (!m) return NULL;
    arr_mod = PyImport_ImportModule("array");
    if (!arr_mod) goto fail;
    EyArrayType = PyObject_GetAttrString(arr_mod, "array");
    Py_DECREF(arr_mod);
    if (!EyArrayType) goto fail;
    /* the enums first: the results below and the error codes use them */
    enum_mod = PyImport_ImportModule("enum");
    if (!enum_mod) goto fail;
    for (e = 0; e < YEB_N_ENUMS; e++)
        if (ysp_penum_init(&ey_enum[e], yeb_enums[e], m, "ysp.eye", enum_mod) < 0) { Py_DECREF(enum_mod); goto fail; }
    Py_DECREF(enum_mod);
    EySampleType = PyStructSequence_NewType(&ey_sample_desc);
    EyEventType = PyStructSequence_NewType(&ey_event_desc);
    EyCalType = PyStructSequence_NewType(&ey_cal_desc);
    if (!EySampleType || !EyEventType || !EyCalType) goto fail;
    Py_INCREF((PyObject*)EySampleType); Py_INCREF((PyObject*)EyEventType); Py_INCREF((PyObject*)EyCalType);
    if (PyModule_AddObject(m, "Sample", (PyObject*)EySampleType) < 0 ||
        PyModule_AddObject(m, "Event", (PyObject*)EyEventType) < 0 ||
        PyModule_AddObject(m, "Cal", (PyObject*)EyCalType) < 0)
        goto fail;
    EyTrackerType = PyType_FromSpec(&Tracker_spec);
    if (!EyTrackerType) goto fail;
    Py_INCREF(EyTrackerType);
    if (PyModule_AddObject(m, "Tracker", EyTrackerType) < 0) goto fail;
    EyError = PyErr_NewExceptionWithDoc("ysp.eye.Error", "A failed call: args are (message, ErrorCode).", NULL, NULL);
    if (!EyError) goto fail;
    EyClosed = PyErr_NewExceptionWithDoc("ysp.eye.Closed", "The tracker is closed.", EyError, NULL);
    if (!EyClosed) goto fail;
    Py_INCREF(EyError); Py_INCREF(EyClosed);
    if (PyModule_AddObject(m, "Error", EyError) < 0 || PyModule_AddObject(m, "Closed", EyClosed) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "__version__", EY_VERSION) < 0) goto fail;
    /* limits, not closed sets, so plain ints */
    if (PyModule_AddIntConstant(m, "TEXT_MAX", YEYE_TEXT_MAX) < 0 || PyModule_AddIntConstant(m, "QUEUE", YEYE_QUEUE) < 0)
        goto fail;
    /* every open Tracker closes at the exit: the reader stops a recording
     * and closes the tracker's file, which a process that just ends leaves
     * open on the Host PC */
    atexit_mod = PyImport_ImportModule("atexit");
    if (!atexit_mod) goto fail;
    fn = PyCFunction_New(&mod_at_exit_def, m);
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
