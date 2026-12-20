/* ysp_vis_ext.c - CPython extension ysp._vis: ysp/screen.h, ysp/gfx.h, ysp/video.h in one module
 *
 * One module, because their handles point at each other and screen keeps
 * state per process (EGL, the abort log, the window thread). The thin
 * modules ysp.screen, ysp.gfx and ysp.video re-export from here
 * (docs/rig_spec.md, section 12; docs/bindings.md, ysp-vis):
 *
 *     import ysp.screen as yscr, ysp.gfx as ygfx
 *     with yscr.Screen(windowed=True) as s, ygfx.Gfx(s, background=(0.5,) * 3) as g:
 *         while True:
 *             f = s.begin()                  # GIL released; Abort on Shift+Esc
 *             g.begin(); g.rect(0, 0, 100, 100, (1, 1, 1)); g.end()
 *             s.flip()                       # GIL released
 *
 * TIMES: seconds (double), rounded to the nearest ns for the C call; a
 * negative or NaN time is refused before the call. Records, frames and
 * events give the exact ns beside the seconds.
 *
 * THREADS: on Windows the window belongs to ysp/screen.h's window thread,
 * so the host may wait between trials for any time (time.sleep, input)
 * without a hung window. open, close, begin, flip, flip_at, wait_flip, the
 * display lists and the window calls release the GIL; a second thread's
 * call on a Screen meanwhile raises BusyError. No C thread takes the GIL: no
 * Python callback runs on one. On macOS a window screen (METAL) and its gfx
 * and movies run on the process's main thread only, which is the thread
 * that runs a script: a call from another thread raises Error with the
 * reason (yv_main_thread_refusal), before SDL or Cocoa sees it.
 *
 * SHARING: audio.h and timeline.h are declarations here; their calls go
 * through the tables of ysp.audio and ysp.timeline (bindings/share/), which
 * this module imports when it loads.
 *
 * NATIVES: SDL3 is linked statically; ANGLE's libEGL and libGLESv2 (.dll on
 * Windows, .dylib on macOS) are beside this file, and desc.angle_dir is
 * always this file's directory.
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030B0000
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#define YSP_SHARE_PYTHON
#include "ysp_vis_core.h"
#include "ysp_enum_py.h"
#include "ysp_buf_py.h"

static PyObject *VsError, *VsArgumentError, *VsClosedError, *VsOrderError, *VsTimeoutError, *VsLostError,
    *VsRefusedError, *VsNotImplementedError, *VsBusyError, *VsAbort;
static PyObject *ScreenType, *GfxType;
static PyTypeObject *FrameType, *RecordType, *EventType, *DisplayType, *ModeType;

/* --- enums --------------------------------------------------------------------- */
/* One ysp_penum per table of yv_enums (ysp_vis_enums.h). This one extension
 * serves three owners, whose class names collide (screen's and video's
 * Backend and Path), so each owner's classes go to a module object of its
 * own, and ysp/screen.py, gfx.py and video.py take them from _screen_enums,
 * _gfx_enums and _video_enums. The sets of ysp.input and ysp.color are
 * imported from their owners and not re-exported (docs/bindings.md, "Shared
 * sets"). */

static ysp_penum vs_pe[YV_N_ENUMS];

static const ysp_penum* vs_pen(const ysp_enum* d) {
    int i;
    for (i = 0; i < YV_N_ENUMS; i++) if (yv_enums[i] == d) return &vs_pe[i];
    return NULL;
}

/* A result's member (new reference). */
static PyObject* vs_eout(const ysp_enum* d, long v) { return ysp_penum_out(vs_pen(d), v); }

/* A result's member, None for 0 outside the set (the field's "not known"). */
static PyObject* vs_eout0(const ysp_enum* d, long v) {
    if (v == 0 && !ysp_enum_has(d, 0)) Py_RETURN_NONE;
    return ysp_penum_out(vs_pen(d), v);
}

/* An argument: a member of d's class only (TypeError naming it). */
static int vs_earg(const ysp_enum* d, PyObject* o, const char* what, int* out) {
    return ysp_penum_arg(vs_pen(d), o, what, out);
}

/* The set o is a member of, or NULL: an IntEnum member's type is its class. */
static const ysp_enum* vs_eof(PyObject* o) {
    int i;
    if (!PyLong_Check(o) || PyBool_Check(o) || PyLong_CheckExact(o)) return NULL;
    for (i = 0; i < YV_N_ENUMS; i++) if ((PyObject*)Py_TYPE(o) == vs_pe[i].cls) return yv_enums[i];
    return NULL;
}

/* A tuple of the members of d (params()' values). */
static PyObject* vs_emembers(const ysp_enum* d) {
    PyObject* t = PyTuple_New(d->n);
    int i;
    for (i = 0; t && i < d->n; i++) {
        PyObject* x = vs_eout(d, d->m[i].value);
        if (!x) { Py_DECREF(t); return NULL; }
        PyTuple_SetItem(t, i, x);
    }
    return t;
}

static int vs_enums_init(PyObject* m) {
    static const char* const owners[3] = { "ysp.screen", "ysp.gfx", "ysp.video" };
    static const char* const attrs[3] = { "_screen_enums", "_gfx_enums", "_video_enums" };
    PyObject *tm[3] = { NULL, NULL, NULL }, *enum_mod;
    char err[256];
    int i, k, rc = -1;
    if (yv_enums_check(err, sizeof err) < 0) {
        PyErr_Format(PyExc_ImportError, "ysp._vis: the enum tables do not match the headers: %s", err);
        return -1;
    }
    enum_mod = PyImport_ImportModule("enum");
    if (!enum_mod) return -1;
    for (k = 0; k < 3; k++) if (!(tm[k] = PyModule_New(owners[k]))) goto done;
    for (i = 0; i < YV_N_ENUMS; i++) {
        const ysp_enum* e = yv_enums[i];
        for (k = 0; k < 3 && strcmp(e->owner, owners[k]); k++) {}
        if (ysp_penum_init(&vs_pe[i], e, k < 3 ? tm[k] : m, k < 3 ? owners[k] : "ysp._vis", enum_mod) < 0) goto done;
    }
    for (k = 0; k < 3; k++) {
        PyObject *dd = PyDict_New(), *key, *val, *src = PyModule_GetDict(tm[k]);
        Py_ssize_t pos = 0;
        if (!dd) goto done;
        while (PyDict_Next(src, &pos, &key, &val)) {
            if (PyUnicode_Check(key) && PyUnicode_ReadChar(key, 0) == '_') continue;
            if (PyDict_SetItem(dd, key, val) < 0) { Py_DECREF(dd); goto done; }
        }
        if (PyModule_AddObject(m, attrs[k], dd) < 0) { Py_DECREF(dd); goto done; }
    }
    rc = 0;
done:
    for (k = 0; k < 3; k++) Py_XDECREF(tm[k]);
    Py_DECREF(enum_mod);
    return rc;
}

/* --- errors ------------------------------------------------------------------ */

static PyObject* vs_exc(int code) {
    switch (code) {
    case YSCR_ERR_ARG: return VsArgumentError;
    case YSCR_ERR_CLOSED: return VsClosedError;
    case YSCR_ERR_TIMEOUT: return VsTimeoutError;
    case YSCR_ERR_LOST: return VsLostError;
    case YSCR_ERR_ORDER: return VsOrderError;
    case YSCR_ERR_NOT_IMPLEMENTED: return VsNotImplementedError;
    case YSCR_ERR_REFUSED: return VsRefusedError;
    default: return VsError;
    }
}

static PyObject* vs_gfx_exc(int code) {
    switch (code) {
    case YV_ERR_TYPE: return PyExc_TypeError;
    case YGFX_ERR_ARG: case YGFX_ERR_RANGE: case YGFX_ERR_FORMAT: return VsArgumentError;
    case YGFX_ERR_CLOSED: return VsClosedError;
    case YGFX_ERR_ORDER: return VsOrderError;
    case YGFX_ERR_LOST: return VsLostError;
    case YGFX_ERR_NOT_IMPLEMENTED: return VsNotImplementedError;
    case YGFX_ERR_REFUSED: return VsRefusedError;
    default: return VsError;
    }
}

static int vs_obj_s(PyObject* o, const char* what, int negative, int64_t* out) {
    double s = PyFloat_AsDouble(o);
    if (s == -1.0 && PyErr_Occurred()) return -1;
    if (yv_s_to_ns(s, negative, out) < 0) {
        PyErr_Format(VsArgumentError, "%s: seconds%s (NaN and infinity are refused)", what, negative ? "" : ", >= 0");
        return -1;
    }
    return 0;
}

static int vs_utf8(PyObject* o, char* buf, size_t cap) {
    PyObject* b;
    if (!PyUnicode_Check(o)) { PyErr_SetString(PyExc_TypeError, "a str"); return -1; }
    b = PyUnicode_AsUTF8String(o);
    if (!b) return -1;
    PyOS_snprintf(buf, cap, "%s", PyBytes_AsString(b));
    Py_DECREF(b);
    return 0;
}

/* --- structseqs ---------------------------------------------------------------- */

static PyObject* vs_seq(PyTypeObject* t, PyObject** v, int n) {
    PyObject* o;
    int i;
    for (i = 0; i < n; i++) {
        if (!v[i]) {
            for (i = 0; i < n; i++) Py_XDECREF(v[i]);
            return NULL;
        }
    }
    o = PyStructSequence_New(t);
    if (!o) { for (i = 0; i < n; i++) Py_DECREF(v[i]); return NULL; }
    for (i = 0; i < n; i++) PyStructSequence_SetItem(o, i, v[i]);   /* steals */
    return o;
}

static PyStructSequence_Field vs_record_fields[] = {
    { "index", "the frame number" },
    { "target", "the time given to flip_at, seconds on the ysp_rt clock" },
    { "target_ns", "the same, exact int ns" },
    { "planned", "the vblank the flip was planned for (+ onset_offset), seconds" },
    { "planned_ns", "the same, exact int ns" },
    { "onset", "the vblank it was shown on (+ onset_offset), seconds; 0 if never shown" },
    { "onset_ns", "the same, exact int ns" },
    { "residual", "onset - target, seconds" },
    { "residual_ns", "the same, exact int ns" },
    { "dropped", "vblanks between planned and shown: the system's lateness" },
    { "missed", "dropped > 0" },
    { "late", "FlipFlag.LATE_TARGET: the caller asked for a vblank it could no longer make" },
    { "path", "a Path value (an int): COMPOSED, OVERLAY, INDEPENDENT, SIMULATED" },
    { "tier", "a ysp.input.Tier value (an int), T1 to T3, SIM: how far the onset can be trusted" },
    { "flags", "FlipFlag bits (an int)" },
    { "phases", "seconds charged to each Phase, indexed by Phase.EVALUATE ... Phase.EXTENSION; None: unknown" },
    { "code_risk", "CodeRisk bits (an int); 0 without codes" },
    { "subframes_ns", "each sub-frame's onset, int ns (Gfx.set_subframes); () without a layout, or after another one was set" },
    { NULL, NULL }
};
static PyStructSequence_Desc vs_record_desc = {
    "ysp.screen.Record", "The record of one flip (yscr_record): times in seconds with the exact ns beside them.",
    vs_record_fields, 18 };

/* s gives the sub-frame layout the record was flipped with (NULL: none). */
static PyObject* vs_record(const yscr_screen* s, const yscr_record* r) {
    PyObject* v[18];
    PyObject* ph = PyTuple_New(YSCR_N_PHASES);
    PyObject* sub;
    int i, n = s && yscr_subframe_onset(s, r, 0) ? r->subframes : 0;
    if (ph) {
        for (i = 0; i < YSCR_N_PHASES; i++) {
            PyObject* x;
            if (r->phase_ns[i] == YSCR_PHASE_UNKNOWN) { x = Py_None; Py_INCREF(x); }
            else x = PyFloat_FromDouble((double)r->phase_ns[i] / 1e9);
            if (!x) { Py_DECREF(ph); ph = NULL; break; }
            PyTuple_SetItem(ph, i, x);
        }
    }
    v[0] = PyLong_FromLongLong(r->index);
    v[1] = PyFloat_FromDouble(yv_s(r->target));
    v[2] = PyLong_FromLongLong(r->target);
    v[3] = PyFloat_FromDouble(yv_s(r->planned));
    v[4] = PyLong_FromLongLong(r->planned);
    v[5] = PyFloat_FromDouble(yv_s(r->onset));
    v[6] = PyLong_FromLongLong(r->onset);
    v[7] = PyFloat_FromDouble(yv_s(r->residual));
    v[8] = PyLong_FromLongLong(r->residual);
    v[9] = PyLong_FromUnsignedLong(r->dropped);
    v[10] = PyBool_FromLong(r->dropped > 0);
    v[11] = PyBool_FromLong((r->flags & YSCR_FLIP_LATE_TARGET) != 0);
    v[12] = PyLong_FromLong(r->path);
    v[13] = PyLong_FromLong(r->tier);
    v[14] = PyLong_FromLong(r->flags);
    v[15] = ph;
    v[16] = PyLong_FromLong(r->code_risk);
    sub = PyTuple_New(n);
    for (i = 0; sub && i < n; i++) {
        PyObject* x = PyLong_FromLongLong(yscr_subframe_onset(s, r, i));
        if (!x) { Py_DECREF(sub); sub = NULL; break; }
        PyTuple_SetItem(sub, i, x);
    }
    v[17] = sub;
    return vs_seq(RecordType, v, 18);
}

static PyStructSequence_Field vs_frame_fields[] = {
    { "onset", "the predicted onset of this frame's flip, seconds on the ysp_rt clock" },
    { "onset_ns", "the same, exact int ns" },
    { "period", "the refresh period, seconds; 0 without a fixed period" },
    { "period_ns", "the same, exact int ns" },
    { "index", "the frame number, 0 for the first" },
    { "vblank", "the vblank count it is planned for" },
    { "done", "tuple of the Records completed since the begin() before, in completion order" },
    { "last", "the newest completed Record, or None before one" },
    { "done_lost", "records that did not fit in done since open (see Screen.records())" },
    { NULL, NULL }
};
static PyStructSequence_Desc vs_frame_desc = {
    "ysp.screen.Frame", "What begin() gives a frame (yscr_frame): draw for onset.", vs_frame_fields, 9 };

static PyObject* vs_frame(const yscr_screen* s, const yscr_frame* f) {
    PyObject* v[9];
    PyObject* done = PyTuple_New(f->n_done > 0 ? f->n_done : 0);
    PyObject* last = NULL;
    int i;
    if (done) {
        for (i = 0; i < f->n_done; i++) {
            PyObject* r = vs_record(s, &f->done[i]);
            if (!r) { Py_DECREF(done); done = NULL; break; }
            PyTuple_SetItem(done, i, r);
        }
    }
    /* f.last is the header's copy of done's final record: one object for both. */
    if (done && f->n_done > 0 && f->last && f->last->index == f->done[f->n_done - 1].index &&
        f->last->onset == f->done[f->n_done - 1].onset && f->last->flags == f->done[f->n_done - 1].flags) {
        last = PyTuple_GetItem(done, f->n_done - 1);
        Py_XINCREF(last);
    } else if (f->last) {
        last = vs_record(s, f->last);
    } else {
        last = Py_None;
        Py_INCREF(last);
    }
    v[0] = PyFloat_FromDouble(yv_s(f->onset));
    v[1] = PyLong_FromLongLong(f->onset);
    v[2] = PyFloat_FromDouble(yv_s(f->period));
    v[3] = PyLong_FromLongLong(f->period);
    v[4] = PyLong_FromLongLong(f->index);
    v[5] = PyLong_FromLongLong(f->vblank);
    v[6] = done;
    v[7] = last;
    v[8] = PyLong_FromUnsignedLong(f->done_lost);
    return vs_seq(FrameType, v, 9);
}

/* The shared input event layout (docs/bindings.md, "The input event"). */
static PyStructSequence_Field vs_event_fields[] = {
    { "t", "the event's time, seconds on the ysp_rt clock" },
    { "t_ns", "the same time, exact int ns" },
    { "device", "the instance within the kind" },
    { "control", "button, channel or scancode" },
    { "code", "keyboard: SDL keycode; pen: SDL's pen_state; else the device's" },
    { "mods", "keyboard: SDL_Keymod" },
    { "kind", "a ysp.input.Kind value (an int)" },
    { "type", "a ysp.input.EventType value (an int): PRESS, RELEASE, SAMPLE, PROXIMITY" },
    { "flags", "ysp.input.EventFlag bits (an int): REPEAT, SYNTHETIC, ERASER, UNLISTED, DEVTICKS" },
    { "stamp", "a ysp.input.Tier value (an int); 0: the source's" },
    { "unc", "this event's uncertainty, seconds (unc_us); 0: the source's" },
    { "x", "position or axis" },
    { "y", "position or axis" },
    { "value", "level, sample value" },
    { "aux", "extra value" },
    { "ticks", "the device clock, low 32 bits (with DEVTICKS)" },
    { NULL, NULL }
};
static PyStructSequence_Desc vs_event_desc = {
    "ysp.screen.Event", "One input event (ysp/input.h yin_event). t is seconds on the ysp_rt clock; t_ns the exact int ns.",
    vs_event_fields, 16 };

static PyObject* vs_event(const yin_event* e) {
    PyObject* v[16];
    v[0] = PyFloat_FromDouble(yv_s(e->t));
    v[1] = PyLong_FromLongLong(e->t);
    v[2] = PyLong_FromUnsignedLong(e->device);
    v[3] = PyLong_FromUnsignedLong(e->control);
    v[4] = PyLong_FromUnsignedLong(e->code);
    v[5] = PyLong_FromLong(e->mods);
    v[6] = PyLong_FromLong(e->kind);
    v[7] = PyLong_FromLong(e->type);
    v[8] = PyLong_FromLong(e->flags);
    v[9] = PyLong_FromLong(e->stamp);
    v[10] = PyFloat_FromDouble((double)e->unc_us * 1e-6);
    v[11] = PyFloat_FromDouble(e->x);
    v[12] = PyFloat_FromDouble(e->y);
    v[13] = PyFloat_FromDouble(e->value);
    v[14] = PyFloat_FromDouble(e->aux);
    v[15] = PyLong_FromUnsignedLong(e->ticks);
    return vs_seq(EventType, v, 16);
}

static PyStructSequence_Field vs_mode_fields[] = {
    { "w", "pixels" }, { "h", "pixels" },
    { "refresh_num", "the refresh as num/den Hz; 0: unknown" }, { "refresh_den", "" },
    { "refresh", "Hz" }, { "period", "seconds" }, { "period_ns", "exact int ns" },
    { "format", "SDL pixel format" }, { "density", "pixel density" },
    { NULL, NULL }
};
static PyStructSequence_Desc vs_mode_desc = { "ysp.screen.Mode", "A display mode (yscr_mode).", vs_mode_fields, 9 };

static PyObject* vs_mode(const yscr_mode* m) {
    PyObject* v[9];
    v[0] = PyLong_FromLong(m->w);
    v[1] = PyLong_FromLong(m->h);
    v[2] = PyLong_FromLong(m->refresh_num);
    v[3] = PyLong_FromLong(m->refresh_den);
    v[4] = PyFloat_FromDouble(m->refresh_den ? (double)m->refresh_num / m->refresh_den : 0.0);
    v[5] = PyFloat_FromDouble(yv_s(m->period_ns));
    v[6] = PyLong_FromLongLong(m->period_ns);
    v[7] = PyLong_FromUnsignedLong(m->format);
    v[8] = PyFloat_FromDouble(m->density);
    return vs_seq(ModeType, v, 9);
}

static PyStructSequence_Field vs_display_fields[] = {
    { "id", "the display's id: Screen(display=id)" }, { "name", "" },
    { "x", "desktop bounds, pixels" }, { "y", "" }, { "w", "" }, { "h", "" },
    { "primary", "the primary display" }, { "desktop", "the desktop Mode" },
    { "x_display", "Linux X11: the X display and screen, ':0.1'; '' elsewhere; None on a Display made from 8 items" },
    { NULL, NULL }
};
/* x_display is an attribute, not a tuple item: 0.23.0.1 is a fourth-number
 * release, and an unpacking of the 8 items must keep working. */
static PyStructSequence_Desc vs_display_desc = { "ysp.screen.Display", "A connected display (yscr_display_info).",
                                                 vs_display_fields, 8 };

static PyObject* vs_display(const yscr_display_info* d) {
    PyObject* v[9];
    v[0] = PyLong_FromUnsignedLong(d->id);
    v[1] = PyUnicode_FromString(d->name);
    v[2] = PyLong_FromLong(d->x);
    v[3] = PyLong_FromLong(d->y);
    v[4] = PyLong_FromLong(d->w);
    v[5] = PyLong_FromLong(d->h);
    v[6] = PyBool_FromLong(d->primary);
    v[7] = vs_mode(&d->desktop);
    v[8] = PyUnicode_FromString(d->x_display);
    return vs_seq(DisplayType, v, 9);
}

/* --- Screen -------------------------------------------------------------------- */

typedef struct ScreenObject {
    PyObject_HEAD
    yv_screen* v;
    int        busy;      /* a call runs without the GIL */
    unsigned long owner;  /* the thread that opened it */
    struct ScreenObject* next_open;
    struct vs_park* parked;   /* deallocs while busy, freed by sc_idle() */
} ScreenObject;

#define SC_OF(o) ((ScreenObject*)(o))

/* The open screens, for _close_all() at exit and for vs_video_enter(). */
static ScreenObject* vs_open_list;

/* SDL's video runs on one thread at a time (ysp/screen.h, WINDOW THREAD),
 * and Python threads release the GIL around these calls: two displays()
 * at once started and stopped SDL's video under each other and gave 0
 * displays (4 threads x 5 calls: 15 of 20 on Linux X11). An open, a
 * close, and displays(), modes(), mode_multiple() and find_display() take
 * this lock. A SIM open and close take it too: the header forbids open()
 * and close() of two screens at once (MEMORY AND THREADS), and its abort
 * slots have no lock of their own.
 *
 * It is taken with the GIL released; a holder may take the GIL after it
 * (vs_video_enter(), a close), never the other way, so the two cannot
 * wait for each other. No Python runs while it is held. A screen's close
 * runs under it with the GIL held (sc_shut), and gives back its gfx's
 * timeline pins and its movies' audio and timeline pins
 * (yv_pin_release). Those pins wait in vs_released, in the gfx's and the
 * movies' own nodes, and go back after the unlock: a release can run any
 * finalizer, which could take this lock again. Before, the gfx's
 * timeline pins went back here with no GIL at all (a SIGSEGV in
 * Timeline_dealloc). The lock also keeps the display lists and opens of
 * other threads, which run without the GIL, off SDL's video. */
static PyThread_type_lock vs_video_lock;

/* Whether this thread holds vs_video_lock: thread-local, so another
 * thread's yv_pin_release() never reads the holder's state. */
#if defined(_MSC_VER)
#define VS_THREAD_LOCAL __declspec(thread)
#else
#define VS_THREAD_LOCAL __thread
#endif
static VS_THREAD_LOCAL int vs_lock_mine;

static yv_pin_node* vs_released;   /* touched only by the lock's holder */

static void vs_lock_take(void) {
    PyThread_acquire_lock(vs_video_lock, WAIT_LOCK);
    vs_lock_mine = 1;
}

/* The unlock; the pins that came back under the lock (a screen's close
 * only), in their nodes. */
static yv_pin_node* vs_lock_give(void) {
    yv_pin_node* r = vs_released;
    vs_released = NULL;
    vs_lock_mine = 0;
    PyThread_release_lock(vs_video_lock);
    return r;
}

/* The unlock for a call that gives no pin back (an open, a display list). */
static void vs_lock_leave(void) { (void)vs_lock_give(); }

typedef struct vs_pin { void (*release)(void*); void* obj; } vs_pin;

/* Gives back the pins of vs_lock_give(), with the GIL, which the caller
 * held from the close on, so their nodes (in the gfx and its movies) are
 * still alive here. They are copied out first: a release can run a
 * finalizer that frees a movie and its nodes, or let another thread run.
 * Out of memory, they are not given back: their objects leak. */
static void vs_drop_released(yv_pin_node* head) {
    yv_pin_node* e;
    vs_pin* r;
    size_t n = 0, i = 0;
    for (e = head; e; e = e->next) n++;
    if (!n || !(r = (vs_pin*)PyMem_Malloc(n * sizeof *r))) return;
    for (e = head; e; e = e->next, i++) {
        r[i].release = e->release;
        r[i].obj = e->obj;
    }
    for (i = 0; i < n; i++) r[i].release(r[i].obj);
    PyMem_Free(r);
}

/* ysp_vis_core.h: a pin goes back with the GIL. In a screen's close, under
 * vs_video_lock, it waits in node until the unlock: a release can run a
 * finalizer, which could open a screen and take that lock again. The
 * header gives a NULL node only on paths that run outside the lock (bind,
 * timeline, a movie's open). */
static void yv_pin_release(void (*release)(void*), void* obj, yv_pin_node* node) {
    PyGILState_STATE st;
    if (vs_lock_mine && node) {
        node->release = release;
        node->obj = obj;
        node->next = vs_released;
        vs_released = node;
        return;
    }
    st = PyGILState_Ensure();
    release(obj);
    PyGILState_Release(st);
}

static void vs_unlist(ScreenObject* o) {
    ScreenObject** p = &vs_open_list;
    while (*p) {
        if (*p == o) { *p = o->next_open; o->next_open = NULL; return; }
        p = &(*p)->next_open;
    }
}

/* os.register_at_fork(after_in_child=): a fork while another thread held
 * the lock left the child's copy held, and the child's next open or list
 * call waited forever. That thread does not exist in the child, so a new
 * lock, and the screens other threads opened leave the list: their frame
 * loops do not run here, and they would refuse every list call. Only the
 * binding's state is reset, not SDL's or Xlib's: do not use a parent's
 * window screen in the child. */
static PyObject* vs_after_fork_child(PyObject* m, PyObject* unused) {
    PyThread_type_lock l = PyThread_allocate_lock();
    unsigned long me = PyThread_get_thread_ident();
    ScreenObject** p = &vs_open_list;
    (void)m;
    (void)unused;
    if (!l) return PyErr_NoMemory();
    vs_video_lock = l;   /* the old one is held for good: leaked */
    vs_lock_mine = 0;
    vs_released = NULL;  /* their objects stay pinned in the child */
    while (*p) {
        ScreenObject* o = *p;
        if (o->owner != me) { *p = o->next_open; o->next_open = NULL; }
        else p = &o->next_open;
    }
    Py_RETURN_NONE;
}
static PyMethodDef vs_after_fork_def = { "_ysp_vis_after_fork_child", vs_after_fork_child, METH_NOARGS, NULL };

/* 0 with Error set when this thread may not call into the screen (macOS: a
 * window screen's calls run on the main thread only). */
static int sc_thread(ScreenObject* o) {
    const char* r = o ? yv_screen_thread_refusal(o->v) : NULL;
    if (r) { PyErr_SetString(VsError, r); return 0; }
    return 1;
}

static int sc_ready(ScreenObject* o) {
    if (o->busy) { PyErr_SetString(VsBusyError, "ysp_screen: another thread is in a call on this Screen"); return 0; }
    if (!o->v || !o->v->open) { PyErr_SetString(VsClosedError, "ysp_screen: the screen is closed"); return 0; }
    return sc_thread(o);
}

static PyObject* sc_fail(ScreenObject* o, int code) {
    const char* m = o->v ? yscr_error(&o->v->s) : "";
    PyErr_SetString(vs_exc(code), m && m[0] ? m : yscr_strerror(code));
    return NULL;
}

/* The thread that opened a window screen whose frame loop runs SDL's
 * video on its thread (no window thread: Linux X11, Windows with
 * window_thread off; macOS refuses every call off the main thread before
 * this), when it is not me; else 0. The binding knows the opening thread,
 * not the one that runs the frames. Called with the GIL and the lock. */
static unsigned long vs_window_elsewhere(unsigned long me) {
    const ScreenObject* o;
    for (o = vs_open_list; o; o = o->next_open)
        if (o->v && o->v->open && o->owner != me && o->v->s.backend != YSCR_BACKEND_SIM &&
            o->v->s.wt_mode != YSCR_WINDOW_THREAD_ON)
            return o->owner;
    return 0;
}

static void vs_refuse_elsewhere(unsigned long owner, const char* what) {
    PyErr_Format(VsError, "ysp_screen: a window screen is open on another thread (threading.get_ident() %lu, the one "
                          "that opened it), and its frame loop runs SDL's video there with no window thread; %s on that "
                          "thread, or before it opens. If that thread has ended, close() the screen from here",
                 owner, what);
}

/* A Gfx or Movie freed while another thread is in a call on its screen
 * without the GIL (busy: Screen(), Gfx() and Movie() opens, begin(),
 * flip(), flip_at(), wait_flip(), title(), cursor(), grab(), a close's
 * lock wait): that call may be using it (a flip walks the gfx's movies),
 * and a dealloc cannot refuse or wait (a frame loop gives up the GIL only
 * while busy, so a waiter waited out the whole loop: 3.92 s of a 4 s
 * run). The C object and the references it needs are parked on the
 * screen and the dealloc returns; the busy call frees them in sc_idle(),
 * with the GIL. A parked node holds a reference to the screen (the
 * gfx's) or to the gfx (the movie's), so the screen outlives its parked
 * objects. Each object is parked once and freed once, by whoever
 * detaches the list. In a forked child whose busy thread was another of
 * the parent's, busy stays set: the parked objects leak, as nothing can
 * say when that call ended. */
typedef struct vs_park {
    int kind;                 /* 0: a yv_gfx, 1: a yv_movie */
    void* c;
    PyObject* ref[5];         /* gfx: the screen; movie: keep[0..3], the gfx */
    struct vs_park* next;
} vs_park;

/* For the tests (_vis._park_counts()): objects parked, freed, and freed
 * while the screen was not busy (0 unless sc_idle() regresses). */
static Py_ssize_t vs_n_parked, vs_n_unparked, vs_n_unparked_idle;

/* 1 when parked; 0 out of memory (the caller then leaks c and the refs). */
static int vs_park_add(ScreenObject* s, int kind, void* c, PyObject* const* ref, int n_ref) {
    vs_park* p = (vs_park*)PyMem_Calloc(1, sizeof *p);
    int k;
    if (!p) return 0;
    p->kind = kind;
    p->c = c;
    for (k = 0; k < n_ref && k < 5; k++) p->ref[k] = ref[k];
    p->next = s->parked;
    s->parked = p;
    vs_n_parked++;
    return 1;
}

/* Frees what was parked: the movies first (they close on their gfx),
 * then the gfx. The list is taken off s first: the frees can run Python
 * (pins, finalizers) that parks more. */
static void vs_free_parked(ScreenObject* s) {
    vs_park* list = s->parked;
    vs_park* p;
    int pass, k;
    s->parked = NULL;
    for (pass = 1; pass >= 0; pass--)
        for (p = list; p; p = p->next) {
            if (p->kind != pass) continue;
            vs_n_unparked++;
            if (!s->busy) vs_n_unparked_idle++;
            if (pass == 1) {
                yv_movie_free((yv_movie*)p->c);   /* closes, unpins, frees */
            } else {
                yv_gfx* g = (yv_gfx*)p->c;
                /* off the screen's thread on macOS: its GL objects stay
                 * until the process ends (Gfx_dealloc) */
                if (!(p->ref[0] && yv_screen_thread_refusal(SC_OF(p->ref[0])->v))) {
                    yv_gfx_close(g);
                    free(g);
                }
            }
        }
    while (list) {
        p = list->next;
        for (k = 0; k < 5; k++) Py_XDECREF(list->ref[k]);
        PyMem_Free(list);
        list = p;
    }
}

/* The end of a call that ran without the GIL: what other threads freed
 * meanwhile, then busy off. Busy stays set through the frees: a movie's
 * unpin can run Python that gives up the GIL (an Audio's close), and with
 * busy off another thread's begin(), flip() or open walked the gfx's
 * movies while this one freed them (a review saw 9 such frees in 15 s).
 * A call on the screen from a finalizer here raises BusyError. The caller
 * holds a reference to s. */
static void sc_idle(ScreenObject* s) {
    while (s->parked) vs_free_parked(s);
    s->busy = 0;
}

/* Closes the screen with the GIL held, so no other thread frees its Gfx,
 * Movie, Stim or Texture under the close (a Gfx or Movie dropped on another
 * thread during a close crashed: 0.23.0.1). The lock is taken first, with
 * the GIL released (the lock, then the GIL: the order of every holder).
 * Nothing the close waits for takes the GIL: the input bridge's pushes,
 * the window thread, the movies' decode threads and the audio callbacks
 * run no Python. Returns the pins the close gave back, for
 * vs_drop_released() with the GIL still held. */
static yv_pin_node* sc_shut(ScreenObject* o) {
    yv_pin_node* r = NULL;
    if (o->v && o->v->open) {
        Py_BEGIN_ALLOW_THREADS
        vs_lock_take();
        Py_END_ALLOW_THREADS
        yv_close(o->v);
        r = vs_lock_give();
    }
    vs_unlist(o);
    return r;
}

static void Screen_dealloc(PyObject* self) {
    ScreenObject* o = SC_OF(self);
    PyTypeObject* tp = Py_TYPE(self);
    freefunc fr = (freefunc)PyType_GetSlot(tp, Py_tp_free);
    if (yv_screen_thread_refusal(o->v)) {
        /* freed on another thread than the main one (macOS): closing here
         * would touch Cocoa and GL off their thread, so the screen stays
         * open until the process ends */
        vs_unlist(o);
    } else {
        vs_drop_released(sc_shut(o));
        yv_free(o->v);
    }
    o->v = NULL;
    fr(self);
    Py_DECREF(tp);
}

/* A keyword's value into the desc by the option table. */
static int sc_option(yscr_desc* d, const char* name, PyObject* val) {
    const yv_opt* opt = yv_find_opt(name);
    char err[256];
    if (!opt) {
        PyErr_Format(PyExc_TypeError, "Screen() got an unexpected keyword argument '%s' (options(): the list)", name);
        return -1;
    }
    /* an enum's default has one spelling, leaving it out: None is refused */
    if (opt->type == YV_ENUM) {
        int v;
        if (vs_earg(opt->e, val, name, &v) < 0) return -1;
        if (yv_opt_enum(d, opt, v, err, sizeof err) < 0) { PyErr_SetString(VsArgumentError, err); return -1; }
        return 0;
    }
    if (val == Py_None) return 0;
    if (opt->type == YV_STR) {
        char s[512];
        if (!PyUnicode_Check(val)) { PyErr_Format(PyExc_TypeError, "%s: a str", name); return -1; }
        if (vs_utf8(val, s, sizeof s) < 0) return -1;
        if (yv_opt_str(d, opt, s, err, sizeof err) < 0) { PyErr_SetString(VsArgumentError, err); return -1; }
        return 0;
    }
    if (opt->type == YV_SIZE || opt->type == YV_MODE) {
        long n[4] = { 0, 0, 0, 0 };
        Py_ssize_t k, want = opt->type == YV_SIZE ? 2 : 4, len = PySequence_Check(val) ? PySequence_Size(val) : -1;
        /* A Mode from modes() has 9 fields; its first four are the mode. */
        if (len < want || (opt->type == YV_SIZE && len != 2)) {
            PyErr_Clear();
            PyErr_Format(VsArgumentError, opt->type == YV_SIZE ? "%s: (w, h)" : "%s: a Mode, or (w, h, refresh_num, refresh_den)", name);
            return -1;
        }
        for (k = 0; k < want; k++) {
            PyObject* it = PySequence_GetItem(val, k);
            n[k] = it ? PyLong_AsLong(it) : -1;
            Py_XDECREF(it);
            if (n[k] == -1 && PyErr_Occurred()) return -1;
        }
        if (opt->type == YV_SIZE) {
            if (n[0] < 0 || n[1] < 0) { PyErr_Format(VsArgumentError, "%s: pixels, >= 0", name); return -1; }
            d->window_w = (int32_t)n[0];
            d->window_h = (int32_t)n[1];
        } else {
            d->mode.w = (int32_t)n[0];
            d->mode.h = (int32_t)n[1];
            d->mode.refresh_num = (int32_t)n[2];
            d->mode.refresh_den = (int32_t)n[3];
        }
        return 0;
    }
    {
        double x;
        if (opt->type == YV_BOOL) {
            int t = PyObject_IsTrue(val);
            if (t < 0) return -1;
            x = t;
        } else {
            x = PyFloat_AsDouble(val);
            if (x == -1.0 && PyErr_Occurred()) return -1;
        }
        if (yv_opt_num(d, opt, x, err, sizeof err) < 0) { PyErr_SetString(VsArgumentError, err); return -1; }
    }
    return 0;
}

static yv_gfx* vg_gstart(PyObject* opts);   /* vis_gfx.c */

static int Screen_init(PyObject* self, PyObject* args, PyObject* kw) {
    ScreenObject* o = SC_OF(self);
    yscr_desc d;
    bool ok;
    Py_ssize_t pos = 0;
    PyObject *k, *val, *gfx = NULL;
    unsigned long other;
    if (o->v) { PyErr_SetString(VsError, "Screen.__init__ called twice"); return -1; }
    if (PyTuple_Size(args) > 0) { PyErr_SetString(PyExc_TypeError, "Screen() takes keyword arguments only"); return -1; }
    memset(&d, 0, sizeof d);
    while (kw && PyDict_Next(kw, &pos, &k, &val)) {
        char name[64];
        if (vs_utf8(k, name, sizeof name) < 0) return -1;
        /* gfx: the Gfx options; its programs compile while the screen
         * settles, and Gfx(screen) then finishes the open */
        if (!strcmp(name, "gfx")) { gfx = val; continue; }
        if (sc_option(&d, name, val) < 0) return -1;
    }
    {
        const char* r = yv_main_thread_refusal(d.backend);
        if (r) { PyErr_SetString(VsError, r); return -1; }
    }
    o->v = (yv_screen*)calloc(1, sizeof(yv_screen));
    if (!o->v) { PyErr_NoMemory(); return -1; }
    if (gfx && gfx != Py_None && gfx != Py_False) {
        o->v->gstart = vg_gstart(gfx);
        if (!o->v->gstart) { free(o->v); o->v = NULL; return -1; }
    }
    o->busy = 1;
    /* listed before the open: a list call that takes the lock after it sees
     * v->open, which yv_open() sets under the lock */
    o->owner = PyThread_get_thread_ident();
    o->next_open = vs_open_list;
    vs_open_list = o;
    Py_BEGIN_ALLOW_THREADS
    vs_lock_take();
    Py_END_ALLOW_THREADS
    if (d.backend != YSCR_BACKEND_SIM && (other = vs_window_elsewhere(o->owner)) != 0) {
        /* its window would run SDL's video here while the other frame
         * loop runs it there */
        vs_lock_leave();
        sc_idle(o);
        vs_unlist(o);
        vs_refuse_elsewhere(other, "open another window screen");
        yv_free(o->v);
        o->v = NULL;
        return -1;
    }
    Py_BEGIN_ALLOW_THREADS
    ok = yv_open(o->v, &d);
    vs_lock_leave();
    Py_END_ALLOW_THREADS
    sc_idle(o);
    if (!ok) {
        const char* m = o->v->rec ? yscr_error(&o->v->s) : "out of memory";
        vs_unlist(o);
        PyErr_SetString(VsError, m && m[0] ? m : "ysp_screen: open failed");
        yv_free(o->v);
        o->v = NULL;
        return -1;
    }
    return 0;
}

static PyObject* Screen_close(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    yv_pin_node* r;
    (void)unused;
    if (o->busy) { PyErr_SetString(VsBusyError, "ysp_screen: another thread is in a call on this Screen"); return NULL; }
    if (!sc_thread(o)) return NULL;
    o->busy = 1;   /* the lock's wait runs without the GIL */
    r = sc_shut(o);
    vs_drop_released(r);   /* before the parked movies go: their nodes hold pins */
    sc_idle(o);
    Py_RETURN_NONE;
}

static PyObject* Screen_enter(PyObject* self, PyObject* unused) { (void)unused; Py_INCREF(self); return self; }
static PyObject* Screen_exit(PyObject* self, PyObject* args) { (void)args; return Screen_close(self, NULL); }

static PyObject* vs_abort(const yscr_frame* f) {
    char msg[200];
    PyObject* e;
    int panic = (f->abort & YSCR_ABORT_PANIC) != 0;
    PyOS_snprintf(msg, sizeof msg, "ysp_screen: abort 0x%x (%d press%s)%s", (unsigned)f->abort, (int)f->abort_presses,
                  f->abort_presses == 1 ? "" : "es",
                  panic ? ": the panic released the display; only close() is left" : "");
    static const char* names[5] = { "reasons", "presses", "t", "t_ns", "panic" };
    PyObject* v[5];
    int i, bad = 0;
    e = PyObject_CallFunction(VsAbort, "s", msg);
    if (!e) return NULL;
    v[0] = vs_eout(&yv_e_abort, (long)f->abort);
    v[1] = PyLong_FromLong(f->abort_presses);
    v[2] = PyFloat_FromDouble(yv_s(f->abort_ns));
    v[3] = PyLong_FromLongLong(f->abort_ns);
    v[4] = PyBool_FromLong(panic);
    for (i = 0; i < 5; i++) {
        if (!v[i] || PyObject_SetAttrString(e, names[i], v[i]) < 0) bad = 1;
        Py_XDECREF(v[i]);
    }
    if (bad) { Py_DECREF(e); return NULL; }
    PyErr_SetObject(VsAbort, e);
    Py_DECREF(e);
    return NULL;
}

static PyObject* Screen_begin(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    int rc;
    (void)unused;
    if (!sc_ready(o)) return NULL;
    o->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = yv_begin(o->v);
    Py_END_ALLOW_THREADS
    sc_idle(o);
    if (rc == YSCR_QUIT) return vs_abort(&o->v->f);
    if (rc < 0) return sc_fail(o, rc);
    return vs_frame(&o->v->s, &o->v->f);
}

static PyObject* sc_flip(ScreenObject* o, int64_t t, int at) {
    int rc;
    if (!sc_ready(o)) return NULL;
    if (o->v->gfx && o->v->gfx->in_frame) {
        PyErr_SetString(VsOrderError, "ysp_screen: Gfx.end() before flip()");
        return NULL;
    }
    o->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = yv_flip_at(o->v, t, at);
    Py_END_ALLOW_THREADS
    sc_idle(o);
    if (rc < 0) return sc_fail(o, rc);
    Py_RETURN_NONE;
}

static PyObject* Screen_flip(PyObject* self, PyObject* unused) { (void)unused; return sc_flip(SC_OF(self), 0, 0); }

static PyObject* Screen_flip_at(PyObject* self, PyObject* arg) {
    int64_t t;
    if (vs_obj_s(arg, "flip_at(t)", 0, &t) < 0) return NULL;
    return sc_flip(SC_OF(self), t, 1);
}

static PyObject* Screen_wait_flip(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    yscr_record r;
    int rc;
    (void)unused;
    if (!sc_ready(o)) return NULL;
    o->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = yscr_wait_flip(&o->v->s, &r);
    Py_END_ALLOW_THREADS
    sc_idle(o);
    if (rc < 0) return sc_fail(o, rc);
    return vs_record(&o->v->s, &r);
}

static PyObject* Screen_mark(PyObject* self, PyObject* arg) {
    ScreenObject* o = SC_OF(self);
    int ph;
    if (vs_earg(&yv_e_phase, arg, "mark(phase)", &ph) < 0) return NULL;
    if ((ph < YSCR_PHASE_EVALUATE || ph > YSCR_PHASE_UPLOAD) && ph != YSCR_PHASE_EXTENSION) {
        PyErr_SetString(VsArgumentError, "mark(phase): Phase.EVALUATE, SCRIPT, DRAW, UPLOAD or EXTENSION (the screen times SWAP and GPU)");
        return NULL;
    }
    if (!sc_ready(o)) return NULL;
    yscr_mark(&o->v->s, (int)ph);
    Py_RETURN_NONE;
}

static PyObject* Screen_records(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    PyObject* list;
    (void)unused;
    if (o->busy) { PyErr_SetString(VsBusyError, "ysp_screen: another thread is in a call on this Screen"); return NULL; }
    if (!o->v) return PyList_New(0);
    list = PyList_New(0);
    while (list && o->v->rec_n > 0) {
        yscr_record r;
        PyObject* x;
        yv_records(o->v, &r, 1);
        x = vs_record(&o->v->s, &r);
        if (!x || PyList_Append(list, x) < 0) { Py_XDECREF(x); Py_DECREF(list); return NULL; }
        Py_DECREF(x);
    }
    return list;
}

static PyObject* Screen_poll(PyObject* self, PyObject* args, PyObject* kw) {
    static char* kwlist[] = { "max", NULL };
    ScreenObject* o = SC_OF(self);
    Py_ssize_t max = 0, n = 0;
    PyObject* list;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|n", kwlist, &max)) return NULL;
    if (!sc_ready(o)) return NULL;
    yv_drain(o->v);
    list = PyList_New(0);
    while (list && o->v->ev_n > 0 && (max <= 0 || n < max)) {
        yin_event e;
        PyObject* x;
        yv_events(o->v, &e, 1);
        x = vs_event(&e);
        if (!x || PyList_Append(list, x) < 0) { Py_XDECREF(x); Py_DECREF(list); return NULL; }
        Py_DECREF(x);
        n++;
    }
    return list;
}

static PyObject* sc_window(ScreenObject* o, void (*fn)(void*), const char* text, int on) {
    int rc;
    if (!sc_ready(o)) return NULL;
    o->busy = 1;
    Py_BEGIN_ALLOW_THREADS
    rc = yv_window(o->v, fn, text, on);
    Py_END_ALLOW_THREADS
    sc_idle(o);
    if (rc == YSCR_ERR_NOT_IMPLEMENTED) {
        PyErr_SetString(VsNotImplementedError, "ysp_screen: this screen has no window (sim backend)");
        return NULL;
    }
    if (rc == YSCR_ERR_LOST) { PyErr_Format(VsLostError, "ysp_screen: SDL refused: %s", SDL_GetError()); return NULL; }
    if (rc < 0) return sc_fail(o, rc);
    Py_RETURN_NONE;
}

static PyObject* Screen_title(PyObject* self, PyObject* arg) {
    char t[512];
    if (vs_utf8(arg, t, sizeof t) < 0) return NULL;
    return sc_window(SC_OF(self), yv_w_title, t, 0);
}
static PyObject* Screen_cursor(PyObject* self, PyObject* arg) {
    int on = PyObject_IsTrue(arg);
    if (on < 0) return NULL;
    return sc_window(SC_OF(self), yv_w_cursor, NULL, on);
}
static PyObject* Screen_grab(PyObject* self, PyObject* arg) {
    int on = PyObject_IsTrue(arg);
    if (on < 0) return NULL;
    return sc_window(SC_OF(self), yv_w_grab, NULL, on);
}

static PyObject* Screen_describe(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    char line[2048];
    (void)unused;
    if (!sc_ready(o)) return NULL;
    yscr_describe(&o->v->s, line, sizeof line);
    return PyUnicode_FromString(line);
}

static PyObject* Screen_caps(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    yscr_caps c;
    (void)unused;
    if (!sc_ready(o)) return NULL;
    yscr_get_caps(&o->v->s, &c);
    return Py_BuildValue("{s:N,s:N,s:d,s:L,s:N,s:O,s:O,s:O,s:i,s:N,s:O,s:O,s:d,s:L}", "kind", vs_eout(&yv_e_timing, c.kind),
                         "backend", vs_eout(&yv_e_backend, c.backend),
                         "period", yv_s(c.period_ns), "period_ns", (long long)c.period_ns, "mode", vs_mode(&c.mode),
                         "native_target", c.native_target ? Py_True : Py_False, "hw_onset",
                         c.hw_onset ? Py_True : Py_False, "vrr_capable", c.vrr_capable ? Py_True : Py_False,
                         "max_in_flight", (int)c.max_in_flight, "worst_tier", vs_eout(&ysp_input_tier, c.worst_tier), "raw_keyboard",
                         c.raw_keyboard ? Py_True : Py_False, "os_input_stamps",
                         c.os_input_stamps ? Py_True : Py_False, "margin", yv_s(c.margin_ns), "margin_ns",
                         (long long)c.margin_ns);
}

static PyObject* Screen_settle(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    yscr_settle_info i;
    (void)unused;
    if (!sc_ready(o)) return NULL;
    yscr_settle_check(&o->v->s, &i);
    return Py_BuildValue("{s:N,s:N,s:N,s:N,s:d,s:i,s:i,s:i,s:N,s:d,s:d,s:L,s:L,s:d,s:s}", "result",
                         vs_eout(&yv_e_settle_result, (long)i.result), "mode", vs_eout(&yv_e_settle, (long)i.mode),
                         "source", vs_eout(&yv_e_settle_source, (long)i.source), "condition",
                         vs_eout(&yv_e_settle_condition, (long)i.condition), "time", yv_s(i.ns), "flips", i.flips,
                         "run", i.run, "need", i.need, "foreground", vs_eout(&yv_e_foreground_result, (long)i.foreground),
                         "min", yv_s(i.min_ns), "max",
                         yv_s(i.max_ns), "spread_sd_ns", (long long)i.spread_sd_ns, "spread_mean_ns",
                         (long long)i.spread_mean_ns, "hook", yv_s(i.hook_ns), "message", i.message);
}

static PyObject* Screen_sync(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    yscr_sync_info i;
    (void)unused;
    if (!sc_ready(o)) return NULL;
    yscr_sync_check(&o->v->s, &i);
    return Py_BuildValue("{s:O,s:N,s:L,s:i,s:i,s:i,s:I,s:s}", "untimed", i.untimed ? Py_True : Py_False, "rule",
                         vs_eout0(&yv_e_sync_rule, (long)i.rule), "fired_index", (long long)i.fired_index, "window", i.window, "evidence", i.evidence,
                         "peak", i.peak, "observed", i.observed, "message", i.message);
}

static PyObject* Screen_display(PyObject* self, PyObject* unused) {
    ScreenObject* o = SC_OF(self);
    yscr_display_info d;
    (void)unused;
    if (!sc_ready(o)) return NULL;
    yscr_get_display(&o->v->s, &d);
    /* SIM has no window; a window screen has id 0 when SDL, or on GLX_OML
     * the X lookup, did not say which display it is on (SDL's ids start
     * at 1) */
    if (d.id == 0) Py_RETURN_NONE;
    return vs_display(&d);
}

static PyObject* Screen_set_patch(PyObject* self, PyObject* arg) {
    ScreenObject* o = SC_OF(self);
    double x = PyFloat_AsDouble(arg);
    if (x == -1.0 && PyErr_Occurred()) return NULL;
    if (!(x == x)) { PyErr_SetString(VsArgumentError, "set_patch(v): 0..1, not NaN"); return NULL; }
    if (!sc_ready(o)) return NULL;
    yscr_set_patch(&o->v->s, (float)x);
    Py_RETURN_NONE;
}

static PyObject* Screen_get_open(PyObject* self, void* c) {
    ScreenObject* o = SC_OF(self);
    (void)c;
    return PyBool_FromLong(o->v && o->v->open && yscr_is_open(&o->v->s));
}
static PyObject* Screen_get_error(PyObject* self, void* c) {
    (void)c;
    return PyUnicode_FromString(SC_OF(self)->v ? yscr_error(&SC_OF(self)->v->s) : "");
}
static PyObject* Screen_get_records_lost(PyObject* self, void* c) {
    (void)c;
    return PyLong_FromUnsignedLongLong(SC_OF(self)->v ? SC_OF(self)->v->rec_lost : 0);
}
static PyObject* Screen_get_events_lost(PyObject* self, void* c) {
    (void)c;
    return PyLong_FromUnsignedLongLong(SC_OF(self)->v ? SC_OF(self)->v->ev_lost : 0);
}
static PyObject* Screen_get_size(PyObject* self, void* c) {
    ScreenObject* o = SC_OF(self);
    yscr_caps cp;
    (void)c;
    if (!sc_ready(o)) return NULL;
    yscr_get_caps(&o->v->s, &cp);
    return Py_BuildValue("(ii)", (int)cp.mode.w, (int)cp.mode.h);
}

static PyMethodDef Screen_methods[] = {
    { "close", Screen_close, METH_NOARGS, "close($self, /)\n--\n\nLets the last flip complete, then closes the window (and a Gfx on it)." },
    { "__enter__", Screen_enter, METH_NOARGS, "__enter__($self, /)\n--\n\nThe object itself." },
    { "__exit__", Screen_exit, METH_VARARGS, "__exit__($self, /, *args)\n--\n\nclose(); returns None." },
    { "begin", Screen_begin, METH_NOARGS,
      "begin($self, /)\n--\n\nReturns Frame: waits until the swap path takes a frame (GIL released) and predicts its onset. Raises "
      "Abort once for each abort (Shift+Esc, the close button, Alt+F4, request_abort(), the panic's release)." },
    { "flip", Screen_flip, METH_NOARGS, "flip($self, /)\n--\n\nPresents the frame at the onset begin() predicted (GIL released)." },
    { "flip_at", Screen_flip_at, METH_O,
      "flip_at($self, t, /)\n--\n\nPresents the frame for the vblank t (seconds, ysp_rt clock) snaps to; never before the first it can make." },
    { "wait_flip", Screen_wait_flip, METH_NOARGS,
      "wait_flip($self, /)\n--\n\nReturns Record: blocks until every flip so far has its record (as Psychtoolbox's Flip); GIL released." },
    { "mark", Screen_mark, METH_O, "mark($self, phase, /)\n--\n\nThe time since begin() or the last mark goes to phase (a Phase)." },
    { "records", Screen_records, METH_NOARGS,
      "records($self, /)\n--\n\nReturns list[Record]: every flip record completed since the last call, oldest first (records_lost counts overflow)." },
    { "poll", (PyCFunction)(void (*)(void))Screen_poll, METH_VARARGS | METH_KEYWORDS,
      "poll($self, /, max=0)\n--\n\nReturns list[Event]: the input events since the last poll, oldest first, each with its own time." },
    { "title", Screen_title, METH_O, "title($self, text, /)\n--\n\nThe window's title (through the window thread)." },
    { "cursor", Screen_cursor, METH_O, "cursor($self, show, /)\n--\n\nShows or hides the cursor (through the window thread)." },
    { "grab", Screen_grab, METH_O, "grab($self, on, /)\n--\n\nConfines the mouse to the window (through the window thread)." },
    { "describe", Screen_describe, METH_NOARGS, "describe($self, /)\n--\n\nReturns str: the log line (backend, adapter, ANGLE, mode, path, depth, warnings)." },
    { "caps", Screen_caps, METH_NOARGS, "caps($self, /)\n--\n\nReturns dict: the kind (a TimingKind), backend (a Backend), period, mode obtained, worst tier (a ysp.input.Tier)." },
    { "settle", Screen_settle, METH_NOARGS, "settle($self, /)\n--\n\nReturns dict: what open's settling did (yscr_settle_check); result, mode, source, condition and foreground are members." },
    { "sync", Screen_sync, METH_NOARGS, "sync($self, /)\n--\n\nReturns dict: the sync guard's state (yscr_sync_check); rule is the SyncRule that fired, or None." },
    { "display", Screen_display, METH_NOARGS,
      "display($self, /)\n--\n\nReturns Display or None: the display the window is on, read after the window was made "
      "(a window can be on another than the one asked for; describe() says so). None on Backend.SIM, and "
      "None when SDL (or on GLX_OML the X lookup) does not say which display the window is on." },
    { "set_patch", Screen_set_patch, METH_O, "set_patch($self, v, /)\n--\n\nThe photodiode patch's gray level, 0..1, for this and later frames." },
    { NULL, NULL, 0, NULL }
};

static PyGetSetDef Screen_getset[] = {
    { "open", Screen_get_open, NULL, "True while open", NULL },
    { "error", Screen_get_error, NULL, "the message of the last call that failed", NULL },
    { "records_lost", Screen_get_records_lost, NULL, "records overwritten before records() read them", NULL },
    { "events_lost", Screen_get_events_lost, NULL, "input events overwritten before poll() read them", NULL },
    { "size", Screen_get_size, NULL, "(w, h): the back buffer in pixels", NULL },
    { NULL, NULL, NULL, NULL, NULL }
};

static PyType_Slot Screen_slots[] = {
    { Py_tp_doc, "Screen(**options)\n--\n\nA stimulus display (ysp/screen.h) with flip at a time and a record of every flip. "
                 "Keyword options only; options() lists them (times in seconds). Opening settles the display: about "
                 "0.5 to 0.8 s fullscreen, 2.5 s in a window. Shift+Esc aborts (begin() raises Abort)." },
    { Py_tp_new, PyType_GenericNew },
    { Py_tp_init, Screen_init },
    { Py_tp_dealloc, Screen_dealloc },
    { Py_tp_methods, Screen_methods },
    { Py_tp_getset, Screen_getset },
    { 0, NULL }
};
static PyType_Spec Screen_spec = { "ysp.screen.Screen", sizeof(ScreenObject), 0, Py_TPFLAGS_DEFAULT, Screen_slots };

/* --- Gfx, Stim, DrawList, Group, Texture: ysp.gfx (vis_gfx.c) ------------------------------ */

#include "vis_gfx.c"
#include "vis_text.c"   /* Font, Text */

/* --- ysp.video: Movie, SeqWriter, probe(), make_index() ---------------------------- */

#include "vis_video.c"

/* --- module functions ----------------------------------------------------------- */

/* SDL's video calls of displays(), modes() and mode_multiple(): the main
 * thread on macOS, as a window screen's. */
static int m_thread(void) {
    const char* r = yv_main_thread_refusal(YSCR_BACKEND_AUTO);
    if (r) { PyErr_SetString(VsError, r); return 0; }
    return 1;
}

/* 1 with vs_video_lock held, for one SDL video call; 0 with Error set.
 * Refused while a window screen runs on another thread with no window
 * thread (Linux X11, macOS, Windows with window_thread OFF): its frame
 * loop calls SDL's video on that thread, so a list from here would race
 * it. With the window thread on, the header runs the list there. */
static int vs_video_enter(void) {
    unsigned long other;
    if (!m_thread()) return 0;
    Py_BEGIN_ALLOW_THREADS
    vs_lock_take();
    Py_END_ALLOW_THREADS
    if ((other = vs_window_elsewhere(PyThread_get_thread_ident())) != 0) {
        vs_lock_leave();
        vs_refuse_elsewhere(other, "call displays(), modes(), mode_multiple() and find_display()");
        return 0;
    }
    return 1;
}

static PyObject* m_displays(PyObject* m, PyObject* unused) {
    yscr_display_info d[16];
    int n, i;
    PyObject* list;
    (void)m;
    (void)unused;
    if (!vs_video_enter()) return NULL;
    Py_BEGIN_ALLOW_THREADS
    n = yscr_displays(d, 16);
    vs_lock_leave();
    Py_END_ALLOW_THREADS
    if (n < 0) { PyErr_SetString(vs_exc(n), yscr_strerror(n)); return NULL; }
    if (n > 16) n = 16;
    list = PyList_New(0);
    for (i = 0; list && i < n; i++) {
        PyObject* x = vs_display(&d[i]);
        if (!x || PyList_Append(list, x) < 0) { Py_XDECREF(x); Py_DECREF(list); return NULL; }
        Py_DECREF(x);
    }
    return list;
}

/* A str into buf whole: a name cut to fit could match another display. */
static int vs_utf8_fit(PyObject* o, char* buf, size_t cap, const char* what) {
    Py_ssize_t n;
    const char* u;
    if (!PyUnicode_Check(o)) { PyErr_Format(PyExc_TypeError, "find_display: %s is a str", what); return -1; }
    u = PyUnicode_AsUTF8AndSize(o, &n);
    if (!u) return -1;
    if ((size_t)n >= cap) {
        PyErr_Format(VsArgumentError, "find_display: %s is %zd bytes; the most is %zu", what, n, cap - 1);
        return -1;
    }
    if (strlen(u) != (size_t)n) { PyErr_Format(VsArgumentError, "find_display: %s has a NUL", what); return -1; }
    memcpy(buf, u, (size_t)n + 1);
    return 0;
}

/* An integer (int, numpy's ints: __index__) in [lo, hi], not a bool. */
static int vs_int_in(PyObject* o, long long lo, long long hi, long long* out, const char* what) {
    PyObject* i;
    int over = 0;
    long long x;
    if (PyBool_Check(o) || !(i = PyNumber_Index(o))) {
        /* another error from __index__ is the caller's to see */
        if (PyErr_Occurred() && !PyErr_ExceptionMatches(PyExc_TypeError)) return -1;
        PyErr_Clear();
        PyErr_Format(PyExc_TypeError, "find_display: %s is an int", what);
        return -1;
    }
    x = PyLong_AsLongLongAndOverflow(i, &over);
    Py_DECREF(i);
    if (x == -1 && PyErr_Occurred()) return -1;
    if (over || x < lo || x > hi) { PyErr_Format(VsArgumentError, "find_display: %s is out of range", what); return -1; }
    *out = x;
    return 0;
}

/* A pixel position of a Display or of bounds, into an int32. */
static int vs_i32(PyObject* o, int32_t* out, const char* what) {
    long long x;
    if (vs_int_in(o, INT32_MIN, INT32_MAX, &x, what) < 0) return -1;
    *out = (int32_t)x;
    return 0;
}

/* A Display of the caller's list in the header's struct: the fields the
 * rule matches and the message lists. desktop stays zero: the result is
 * the caller's own object, found by index, not rebuilt. */
static int vs_display_in(PyObject* o, yscr_display_info* d) {
    PyObject* f;   /* borrowed, as each item below */
    long long id;
    if (!PyObject_TypeCheck(o, DisplayType)) {
        PyErr_SetString(PyExc_TypeError, "find_display: displays is a list of Display (displays() gives one)");
        return -1;
    }
    memset(d, 0, sizeof *d);
    f = PyStructSequence_GetItem(o, 0);
    if (vs_int_in(f, 0, UINT32_MAX, &id, "a Display's id") < 0) return -1;
    d->id = (uint32_t)id;
    if (vs_utf8_fit(PyStructSequence_GetItem(o, 1), d->name, sizeof d->name, "a Display's name") < 0) return -1;
    if (vs_i32(PyStructSequence_GetItem(o, 2), &d->x, "a Display's x") < 0) return -1;
    if (vs_i32(PyStructSequence_GetItem(o, 3), &d->y, "a Display's y") < 0) return -1;
    if (vs_i32(PyStructSequence_GetItem(o, 4), &d->w, "a Display's w") < 0) return -1;
    if (vs_i32(PyStructSequence_GetItem(o, 5), &d->h, "a Display's h") < 0) return -1;
    switch (PyObject_IsTrue(PyStructSequence_GetItem(o, 6))) {
    case -1: return -1;
    case 1: d->primary = true; break;
    default: break;
    }
    /* None: a Display made from 8 items, which leaves the attribute out */
    f = PyStructSequence_GetItem(o, 8);
    return f == Py_None ? 0 : vs_utf8_fit(f, d->x_display, sizeof d->x_display, "a Display's x_display");
}

static PyObject* m_find_display(PyObject* m, PyObject* args, PyObject* kw) {
    static char* kwlist[] = { "name", "bounds", "displays", NULL };
    PyObject *no = Py_None, *bo = Py_None, *lo = Py_None, *res = NULL;
    const char* name = NULL;
    char err[8192] = "";
    int32_t b[4];
    yscr_display_info out, *list = NULL;
    Py_ssize_t n = 0, i, len;
    int rc, k;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|OO$O", kwlist, &no, &bo, &lo)) return NULL;
    if (no != Py_None) {
        /* any length: a name longer than the header's 63 bytes matches none, and the message says so */
        if (!PyUnicode_Check(no)) { PyErr_SetString(PyExc_TypeError, "find_display: name is a str"); return NULL; }
        if (!(name = PyUnicode_AsUTF8AndSize(no, &len))) return NULL;
        if (strlen(name) != (size_t)len) { PyErr_SetString(VsArgumentError, "find_display: name has a NUL"); return NULL; }
    }
    if (bo != Py_None) {
        if (!PySequence_Check(bo) || PyUnicode_Check(bo) || PyBytes_Check(bo) || PyByteArray_Check(bo) ||
            PySequence_Size(bo) != 4) {
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "find_display: bounds is (x, y, w, h), four ints");
            return NULL;
        }
        for (k = 0; k < 4; k++) {
            PyObject* v = PySequence_GetItem(bo, k);
            int bad = !v || vs_i32(v, &b[k], "a bound") < 0;
            Py_XDECREF(v);
            if (bad) return NULL;
        }
    }
    if (lo == Py_None) {
        /* SDL's display list, as displays() */
        if (!vs_video_enter()) return NULL;
        Py_BEGIN_ALLOW_THREADS
        rc = yscr_find_display(name, bo != Py_None ? b : NULL, &out, err, sizeof err);
        vs_lock_leave();
        Py_END_ALLOW_THREADS
        if (rc < 0) { PyErr_SetString(vs_exc(rc), err[0] ? err : yscr_strerror(rc)); return NULL; }
        return vs_display(&out);
    }
    if (!PyList_Check(lo) && !PyTuple_Check(lo)) {
        PyErr_SetString(PyExc_TypeError, "find_display: displays is a list of Display (displays() gives one)");
        return NULL;
    }
    n = PySequence_Size(lo);
    if (n < 0) return NULL;
    if (n > INT32_MAX) { PyErr_SetString(VsArgumentError, "find_display: too many displays"); return NULL; }
    list = (yscr_display_info*)PyMem_Calloc((size_t)(n > 0 ? n : 1), sizeof *list);
    if (!list) return PyErr_NoMemory();
    for (i = 0; i < n; i++) {
        PyObject* d = PySequence_GetItem(lo, i);
        int bad = !d || vs_display_in(d, &list[i]) < 0;
        Py_XDECREF(d);
        if (bad) goto done;
    }
    rc = yscr_find_display_in(list, (int)n, name, bo != Py_None ? b : NULL, &out, err, sizeof err);
    if (rc < 0) { PyErr_SetString(vs_exc(rc), err[0] ? err : yscr_strerror(rc)); goto done; }
    /* *out is a copy of the one entry that matched: give the caller's object.
     * Field by field: a struct copy need not copy the padding. */
    for (i = 0; i < n; i++) {
        const yscr_display_info* e = &list[i];
        if (e->id == out.id && e->x == out.x && e->y == out.y && e->w == out.w && e->h == out.h &&
            e->primary == out.primary && !strcmp(e->name, out.name) && !strcmp(e->x_display, out.x_display)) {
            res = PySequence_GetItem(lo, i);
            break;
        }
    }
    if (!res && !PyErr_Occurred()) PyErr_SetString(VsError, "find_display: the match is not in the list");
done:
    PyMem_Free(list);
    return res;
}

static PyObject* m_modes(PyObject* m, PyObject* args, PyObject* kw) {
    static char* kwlist[] = { "display", NULL };
    unsigned int disp = 0;
    yscr_mode md[256];
    int n, i;
    PyObject* list;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "|I", kwlist, &disp)) return NULL;
    if (!vs_video_enter()) return NULL;
    Py_BEGIN_ALLOW_THREADS
    n = yscr_modes(disp, md, 256);
    vs_lock_leave();
    Py_END_ALLOW_THREADS
    if (n < 0) { PyErr_SetString(vs_exc(n), yscr_strerror(n)); return NULL; }
    if (n > 256) n = 256;
    list = PyList_New(0);
    for (i = 0; list && i < n; i++) {
        PyObject* x = vs_mode(&md[i]);
        if (!x || PyList_Append(list, x) < 0) { Py_XDECREF(x); Py_DECREF(list); return NULL; }
        Py_DECREF(x);
    }
    return list;
}

static PyObject* m_mode_multiple(PyObject* m, PyObject* args, PyObject* kw) {
    static char* kwlist[] = { "num", "den", "w", "h", "tol_ppm", "display", NULL };
    int num, den = 1, w = 0, h = 0, k;
    double tol = 0.0, err = 0.0;
    unsigned int disp = 0;
    yscr_mode out;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kw, "i|iiidI", kwlist, &num, &den, &w, &h, &tol, &disp)) return NULL;
    memset(&out, 0, sizeof out);
    if (!vs_video_enter()) return NULL;
    Py_BEGIN_ALLOW_THREADS
    k = yscr_mode_multiple(disp, num, den, w, h, tol, &out, &err);
    vs_lock_leave();
    Py_END_ALLOW_THREADS
    if (k < 0 && k != YSCR_ERR_REFUSED) { PyErr_SetString(vs_exc(k), yscr_strerror(k)); return NULL; }
    return Py_BuildValue("(iNd)", k < 0 ? 0 : k, vs_mode(&out), err);
}

static PyObject* m_request_abort(PyObject* m, PyObject* unused) { (void)m; (void)unused; yscr_request_abort(); Py_RETURN_NONE; }

static PyObject* m_input_stats(PyObject* m, PyObject* unused) {
    yscr_input_stats s;
    (void)m;
    (void)unused;
    yscr_get_input_stats(&s);
    return Py_BuildValue("{s:I,s:I,s:I,s:I,s:I,s:I,s:I}", "stored", s.stored, "overwritten", s.overwritten, "refused",
                         s.refused, "pending", s.pending, "lost", s.lost, "key_doubles", s.key_doubles,
                         "key_double_ups", s.key_double_ups);
}

static PyObject* m_now(PyObject* m, PyObject* unused) { (void)m; (void)unused; return PyFloat_FromDouble(yv_s(yrt_now_ns())); }
static PyObject* m_now_ns(PyObject* m, PyObject* unused) { (void)m; (void)unused; return PyLong_FromLongLong(yrt_now_ns()); }

static PyObject* m_options(PyObject* m, PyObject* unused) {
    PyObject* d = PyDict_New();
    int i;
    (void)m;
    (void)unused;
    for (i = 0; d && yv_opts[i].name; i++) {
        PyObject* s = PyUnicode_FromString(yv_opts[i].doc);
        if (!s || PyDict_SetItemString(d, yv_opts[i].name, s) < 0) { Py_XDECREF(s); Py_DECREF(d); return NULL; }
        Py_DECREF(s);
    }
    return d;
}

static PyObject* m_close_all(PyObject* m, PyObject* unused) {
    (void)m;
    (void)unused;
    while (vs_open_list) {
        ScreenObject* o = vs_open_list;
        yv_pin_node* r;
        if (o->busy) { vs_unlist(o); continue; }   /* another thread is in it: leave it to the process's end */
        Py_INCREF((PyObject*)o);   /* another thread's last reference may go in the lock's wait */
        o->busy = 1;
        r = sc_shut(o);
        vs_drop_released(r);
        sc_idle(o);
        Py_DECREF((PyObject*)o);
    }
    Py_RETURN_NONE;
}

static PyObject* m_shared(PyObject* m, PyObject* unused) {
    (void)m;
    (void)unused;
    return Py_BuildValue("{s:s,s:s,s:s,s:s,s:I,s:s,s:s,s:s,s:s}", "audio", ysp_audio_api_ptr->head.version, "audio_built",
                         YAU_VERSION_STRING, "timeline", ysp_timeline_api_ptr->head.version, "timeline_built",
                         YTL_VERSION_STRING, "abi", (unsigned)YSP_SHARE_ABI, "screen", yscr_version(), "gfx",
                         ygfx_version(), "video", yvid_version(), "module_dir", yv_module_dir());
}

static PyObject* m_park_counts(PyObject* m, PyObject* unused) {
    (void)m; (void)unused;
    return Py_BuildValue("(nnn)", vs_n_parked, vs_n_unparked, vs_n_unparked_idle);
}

static PyMethodDef module_methods[] = {
    { "displays", m_displays, METH_NOARGS, "displays($module, /)\n--\n\nReturns list[Display]: the connected displays (call at setup: about 0.1 s)." },
    { "find_display", (PyCFunction)(void (*)(void))m_find_display, METH_VARARGS | METH_KEYWORDS,
      "find_display($module, /, name=None, bounds=None, *, displays=None)\n--\n\nReturns Display: the one display with "
      "this name (exact) and these desktop bounds (x, y, w, h); give either or both (a rig profile's monitor: "
      "find_display(**prof.monitor)). Raises ArgumentError, listing the displays, for none or several. On X11, several "
      "matches with one on $DISPLAY's X screen give that one. displays: match in this list of Display instead (no "
      "SDL call, no X screen step); the result is the list's own object." },
    { "modes", (PyCFunction)(void (*)(void))m_modes, METH_VARARGS | METH_KEYWORDS,
      "modes($module, /, display=0)\n--\n\nReturns list[Mode]: the fullscreen modes of a display, largest and fastest first." },
    { "mode_multiple", (PyCFunction)(void (*)(void))m_mode_multiple, METH_VARARGS | METH_KEYWORDS,
      "mode_multiple($module, /, num, den=1, w=0, h=0, tol_ppm=0, display=0)\n--\n\nReturns (k, Mode, err_ppm): the mode whose refresh is k "
      "times num/den Hz; k 0 when none qualifies (Mode is then the nearest)." },
    { "request_abort", m_request_abort, METH_NOARGS, "request_abort($module, /)\n--\n\nThe next begin() of every open screen raises Abort." },
    { "input_stats", m_input_stats, METH_NOARGS, "input_stats($module, /)\n--\n\nReturns dict: the input bridge's counters." },
    { "now", m_now, METH_NOARGS, "now($module, /)\n--\n\nReturns seconds on the ysp_rt clock, the clock of every time here." },
    { "now_ns", m_now_ns, METH_NOARGS, "now_ns($module, /)\n--\n\nReturns int: the same, exact ns." },
    { "options", m_options, METH_NOARGS, "options($module, /)\n--\n\nReturns dict: Screen()'s keyword options and what each does." },
    { "_close_all", m_close_all, METH_NOARGS, "Closes every open Screen (atexit)." },
    { "_park_counts", m_park_counts, METH_NOARGS, "For the tests: (parked, freed, freed while not busy), Gfx and Movie objects freed during a call on their screen." },
    { "_shared", m_shared, METH_NOARGS, "The versions of the shared tables and of the headers compiled here." },
    VV_MODULE_METHODS
    { NULL, NULL, 0, NULL }
};

static struct PyModuleDef vis_module = {
    PyModuleDef_HEAD_INIT, "ysp._vis",
    "ysp/screen.h, ysp/gfx.h and ysp/video.h in one extension; import ysp.screen, ysp.gfx and ysp.video.", -1,
    module_methods, NULL, NULL, NULL, NULL,
};

static PyObject* vs_add_exc(PyObject* m, const char* qual, const char* attr, PyObject* base) {
    PyObject* e = PyErr_NewException(qual, base, NULL);
    if (!e) return NULL;
    Py_INCREF(e);
    if (PyModule_AddObject(m, attr, e) < 0) { Py_DECREF(e); Py_DECREF(e); return NULL; }
    return e;
}

static PyObject* vs_add_exc2(PyObject* m, const char* qual, const char* attr, PyObject* b1, PyObject* b2) {
    PyObject *t = PyTuple_Pack(2, b1, b2), *e;
    if (!t) return NULL;
    e = vs_add_exc(m, qual, attr, t);
    Py_DECREF(t);
    return e;
}

static PyObject* vs_add_type(PyObject* m, PyType_Spec* spec, const char* name) {
    PyObject* t = PyType_FromSpec(spec);
    if (!t) return NULL;
    Py_INCREF(t);
    if (PyModule_AddObject(m, name, t) < 0) { Py_DECREF(t); Py_DECREF(t); return NULL; }
    return t;
}

static PyTypeObject* vs_add_seq(PyObject* m, PyStructSequence_Desc* d, const char* name) {
    PyTypeObject* t = PyStructSequence_NewType(d);
    if (!t) return NULL;
    Py_INCREF((PyObject*)t);
    if (PyModule_AddObject(m, name, (PyObject*)t) < 0) { Py_DECREF(t); Py_DECREF(t); return NULL; }
    return t;
}

PyMODINIT_FUNC PyInit__vis(void) {
    PyObject* m;
    /* The tables first: a missing or mismatched ysp.audio or ysp.timeline
     * refuses the import with the reason (VERSIONS in ysp_share.h). */
    if (ysp_audio_api_import_py() < 0) return NULL;
    if (ysp_timeline_api_import_py() < 0) return NULL;
    if (!vs_video_lock && !(vs_video_lock = PyThread_allocate_lock())) return PyErr_NoMemory();
    m = PyModule_Create(&vis_module);
    if (!m) return NULL;
    if (vs_enums_init(m) < 0) goto fail;
    if (!(ScreenType = vs_add_type(m, &Screen_spec, "Screen"))) goto fail;
    if (vg_init(m) < 0) goto fail;   /* ysp.gfx: Gfx, Stim, DrawList, Group, Texture */
    if (!(FrameType = vs_add_seq(m, &vs_frame_desc, "Frame"))) goto fail;
    if (!(RecordType = vs_add_seq(m, &vs_record_desc, "Record"))) goto fail;
    if (!(EventType = vs_add_seq(m, &vs_event_desc, "Event"))) goto fail;
    if (!(ModeType = vs_add_seq(m, &vs_mode_desc, "Mode"))) goto fail;
    if (!(DisplayType = vs_add_seq(m, &vs_display_desc, "Display"))) goto fail;
    if (!(VsError = vs_add_exc(m, "ysp.screen.Error", "Error", NULL))) goto fail;
    if (!(VsArgumentError = vs_add_exc2(m, "ysp.screen.ArgumentError", "ArgumentError", VsError, PyExc_ValueError))) goto fail;
    if (!(VsClosedError = vs_add_exc(m, "ysp.screen.ClosedError", "ClosedError", VsError))) goto fail;
    if (!(VsOrderError = vs_add_exc(m, "ysp.screen.OrderError", "OrderError", VsError))) goto fail;
    if (!(VsTimeoutError = vs_add_exc2(m, "ysp.screen.TimeoutError", "TimeoutError", VsError, PyExc_TimeoutError))) goto fail;
    if (!(VsLostError = vs_add_exc(m, "ysp.screen.LostError", "LostError", VsError))) goto fail;
    if (!(VsRefusedError = vs_add_exc(m, "ysp.screen.RefusedError", "RefusedError", VsError))) goto fail;
    if (!(VsNotImplementedError = vs_add_exc2(m, "ysp.screen.NotImplementedError", "NotImplementedError", VsError,
                                              PyExc_NotImplementedError))) goto fail;
    if (!(VsBusyError = vs_add_exc(m, "ysp.screen.BusyError", "BusyError", VsError))) goto fail;
    /* Not an Error: the operator asked to stop. */
    if (!(VsAbort = vs_add_exc(m, "ysp.screen.Abort", "Abort", NULL))) goto fail;
    if (vv_init(m) < 0) goto fail;
    if (PyModule_AddIntConstant(m, "PANIC_EXIT_CODE", YSCR_PANIC_EXIT_CODE) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "__version__", YV_VERSION) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "SCREEN_VERSION", YSCR_VERSION_STRING) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "GFX_VERSION", YGFX_VERSION_STRING) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "VIDEO_VERSION", YVID_VERSION_STRING) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "ANGLE_DIR", yv_module_dir()) < 0) goto fail;
    {
        /* POSIX only: Windows has no fork */
        PyObject* os = PyImport_ImportModule("os");
        PyObject* reg = os ? PyObject_GetAttrString(os, "register_at_fork") : NULL;
        Py_XDECREF(os);
        if (reg) {
            PyObject* fn = PyCFunction_New(&vs_after_fork_def, NULL);
            PyObject* a = PyTuple_New(0);
            PyObject* kw = Py_BuildValue("{s:O}", "after_in_child", fn);
            PyObject* res = fn && a && kw ? PyObject_Call(reg, a, kw) : NULL;
            Py_XDECREF(fn);
            Py_XDECREF(a);
            Py_XDECREF(kw);
            Py_DECREF(reg);
            if (!res) goto fail;
            Py_DECREF(res);
        } else if (PyErr_ExceptionMatches(PyExc_AttributeError)) {
            PyErr_Clear();
        } else {
            goto fail;
        }
    }
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
