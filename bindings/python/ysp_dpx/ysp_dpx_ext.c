/* ysp_dpx_ext.c - CPython extension wrapping ysp/dpx.h (module ysp.dpx)
 *
 *     import ysp.dpx as dpx
 *     d = dpx.Dpx("vpixx")                  # libdpx found at run time
 *     d.pulse(12, 0.001)                    # DOUT 15:0 = 12 for 1 ms, timed by the device
 *     for e in d.wait(1.0):                 # RESPONSEPixx buttons, t in seconds on now()
 *         print(e.t, e.control, e.type == dpx.PRESS)
 *     d.seq_set("QUAD4X")                   # the PROPixx at 480 Hz
 *     sf = dpx.subframes("QUAD4X", 1920, 1080, period_ns=d.video()["period_ns"])
 *     d.close()
 *
 * UNITS: every time is float seconds; the C API takes int64 ns, rounded to
 * the nearest ns here. The exact ns sits beside each absolute time (t_ns,
 * period_ns, onset_ns).
 *
 * THREADS: the header's reader thread never takes the GIL. Its sink is a C
 * ring (ysp_dpx_bind.h) that Dpx.poll() and Dpx.wait() empty. Every call
 * that makes a libdpx round trip releases the GIL: a round trip is about
 * 125 to 250 us over USB, and the one after a vsync output waits up to a
 * frame. The configuration calls run one at a time (a lock of the object):
 * the header writes their message into the instance without a lock.
 *
 * ONE LIBDPX STATE: libdpx keeps one selected device, one register cache
 * and one error for the process, so the header allows one instance per
 * table. This module holds one table for the real libdpx and one for the
 * simulated system (Sim), so one Dpx of each may be open; a second raises
 * Error naming the open one. A libdpx that another module loaded before
 * this one (pypixxlib) shares that state without this module's lock:
 * lib_info()['shared'] says so, and the open warns.
 *
 * LIFETIME: a call that takes the instance's locks counts itself in
 * `users`; close() waits for those calls, then ydpx_close() stops the
 * reader. close() runs at the end of a with block, when the object is
 * freed, and at the interpreter's exit (atexit), so the DIN log stops
 * writing the device's RAM.
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030A0000   /* the CPython 3.10+ stable ABI */
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#include "dpx_fake.h"
#include "ysp_dpx_bind.h"

#include <limits.h>
#include <math.h>
#include <string.h>

#define DP_VERSION YDPX_VERSION_STRING   /* no binding-only change since v0.1.0 */
#define DP_QUEUE_DEFAULT 1024
#define DP_QUEUE_MAX (1u << 20)
#define DP_RECORDS_DEFAULT 4096
#define DP_RECORDS_MAX (1u << 20)
#define DP_SLICE_NS YRT_MS(50)   /* the longest GIL-free wait before signals get a look */

static PyObject* DpError;
static PyObject* DpClosed;
static PyTypeObject* DpEventType;
static PyObject* DpDpxType;
static PyObject* DpSimType;

/* The real libdpx: loaded at the first open or devices(), kept to the
 * process's end (libdpx's socket state is not known to survive an unload). */
static ydpx_lib g_real;
static int      g_real_shared;   /* another module had loaded libdpx first */

struct DpxObject;
/* The open instance of each table (the real libdpx, the simulated system). */
static struct DpxObject* g_owner[2];

/* ---- seconds ---------------------------------------------------------------- */

#define DP_S_INF 1   /* math.inf is allowed; *out = INT64_MAX */
#define DP_S_POS 2   /* a positive value never rounds to 0 */

static int dp_seconds(PyObject* o, const char* what, int flags, int64_t* out) {
    double s = PyFloat_AsDouble(o);
    double whole;
    int64_t ns;
    if (s == -1.0 && PyErr_Occurred()) return -1;
    if (!(s >= 0)) {
        PyErr_Format(PyExc_ValueError, "%s: seconds, >= 0 (not NaN)", what);
        return -1;
    }
    if (s == HUGE_VAL) {
        if (flags & DP_S_INF) { *out = INT64_MAX; return 0; }
        PyErr_Format(PyExc_ValueError, "%s: seconds, finite", what);
        return -1;
    }
    if (s >= 9223372036.0) {
        PyErr_Format(PyExc_OverflowError, "%s: seconds, < 9223372036 (int64 ns)", what);
        return -1;
    }
    whole = floor(s);
    ns = (int64_t)whole * 1000000000 + (int64_t)llround((s - whole) * 1e9);
    if (ns == 0 && s > 0 && (flags & DP_S_POS)) ns = 1;
    *out = ns;
    return 0;
}

static PyObject* dp_s(int64_t ns) {
    if (ns == INT64_MAX) return PyFloat_FromDouble(HUGE_VAL);
    return PyFloat_FromDouble((double)ns / 1e9);
}

/* An error with (message, code) as its args. */
static PyObject* dp_fail(PyObject* exc, int code, const char* msg) {
    PyObject* v = Py_BuildValue("(si)", msg && msg[0] ? msg : ydpx_strerror(code), code);
    if (v) { PyErr_SetObject(exc, v); Py_DECREF(v); }
    return NULL;
}

static PyObject* dp_code_fail(const char* what, int code) {
    char msg[200];
    snprintf(msg, sizeof msg, "ysp_dpx: %s: %s", what, ydpx_strerror(code));
    return dp_fail(DpError, code, msg);
}

static int dp_u32(PyObject* o, const char* what, uint32_t max, uint32_t* out) {
    unsigned long long v;
    if (!PyLong_Check(o)) { PyErr_Format(PyExc_TypeError, "%s: an int", what); return -1; }
    v = PyLong_AsUnsignedLongLong(o);
    if (v == (unsigned long long)-1 && PyErr_Occurred()) return -1;
    if (v > max) { PyErr_Format(PyExc_OverflowError, "%s: 0 to 0x%X", what, max); return -1; }
    *out = (uint32_t)v;
    return 0;
}

/* A UTF-8 copy of a str; NULL with an exception. The bytes object owns it. */
static const char* dp_utf8(PyObject* o, const char* what, PyObject** keep) {
    if (!PyUnicode_Check(o)) { PyErr_Format(PyExc_TypeError, "%s: a str", what); return NULL; }
    *keep = PyUnicode_AsUTF8String(o);
    if (!*keep) return NULL;
    return PyBytes_AsString(*keep);
}

/* An int, or a name from t (case-insensitive). */
static int dp_enum(PyObject* o, const ydb_name* t, const char* what, int* out) {
    char err[400];
    if (PyLong_Check(o)) {
        long v = PyLong_AsLong(o);
        if (v == -1 && PyErr_Occurred()) return -1;
        if (v < INT_MIN || v > INT_MAX) { PyErr_Format(PyExc_OverflowError, "%s: out of range", what); return -1; }
        *out = (int)v;
        return 0;
    }
    if (PyUnicode_Check(o)) {
        PyObject* keep = NULL;
        const char* s = dp_utf8(o, what, &keep);
        int rc;
        if (!s) return -1;
        rc = ydb_parse(t, s, what, out, err, sizeof err);
        Py_DECREF(keep);
        if (rc < 0) { PyErr_SetString(PyExc_ValueError, err); return -1; }
        return 0;
    }
    PyErr_Format(PyExc_TypeError, "%s: an int constant or a name", what);
    return -1;
}

/* ---- the Event (ysp/input.h yin_event, the layout every ysp binding shares) ---- */

static PyStructSequence_Field dp_event_fields[] = {
    { "t",       "the event's time, seconds on the ysp_rt clock (now())" },
    { "t_ns",    "the same time, exact int ns" },
    { "device",  "the instance: Dpx(device=) (yin_event.device)" },
    { "control", "the DIN bit + 1" },
    { "code",    "0 (keyboards only)" },
    { "mods",    "0 (keyboards only)" },
    { "kind",    "KIND_BOX for box_bits, KIND_SYNC for sync_bits" },
    { "type",    "PRESS when the bit went active, else RELEASE" },
    { "flags",   "DEVTICKS: ticks is the device timetag" },
    { "stamp",   "0: the source's tier (UNKNOWN until a loopback)" },
    { "unc",     "this event's uncertainty, seconds: the fit's widest bracket plus its spread" },
    { "x",       "the DIN log datum (DIN 15:0 after the transition)" },
    { "y",       "0" },
    { "value",   "1 active, 0 inactive" },
    { "aux",     "0" },
    { "ticks",   "the device timetag's low 32 bits, ns" },
    { NULL, NULL }
};

static PyStructSequence_Desc dp_event_desc = {
    "ysp.dpx.Event",
    "One input event (ysp/input.h yin_event), the fields and order of ysp.device.Event. t is seconds on "
    "the ysp_rt clock; t_ns the exact int ns.",
    dp_event_fields,
    16
};

static PyObject* dp_event(const yin_event* e) {
    PyObject* o = PyStructSequence_New(DpEventType);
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
    for (i = 0; i < 16; i++) PyStructSequence_SetItem(o, i, v[i]);   /* steals */
    return o;
}

/* ---- identity and capabilities -------------------------------------------------- */

static PyObject* dp_ident_dict(const ydpx_ident* id) {
    return Py_BuildValue("{s:i,s:s,s:i,s:i,s:I,s:I,s:I,s:I,s:O,s:O,s:s}",
                         "model", id->model, "model_name", ydpx_model_name(id->model), "devsel", id->devsel,
                         "part", id->part, "firmware", id->firmware, "ram_bytes", id->ram_bytes,
                         "ppx_firmware", id->ppx_firmware, "has", id->has,
                         "has_propixx", (id->has & YDPX_HAS_PROPIXX) ? Py_True : Py_False,
                         "has_trackpixx", (id->has & YDPX_HAS_TRACKPIXX) ? Py_True : Py_False,
                         "serial", id->serial);
}

/* An identity from a mapping with model (int or name), firmware,
 * ppx_firmware and has (each optional but model). */
static int dp_ident_from(PyObject* o, ydpx_ident* id) {
    PyObject* v;
    memset(id, 0, sizeof *id);
    if (!PyMapping_Check(o)) { PyErr_SetString(PyExc_TypeError, "identity: a dict (Dpx.identity(), devices())"); return -1; }
    v = PyMapping_GetItemString(o, "model");
    if (!v) { PyErr_Clear(); PyErr_SetString(PyExc_ValueError, "identity: needs 'model'"); return -1; }
    if (dp_enum(v, ydb_model_names, "model", &id->model) < 0) { Py_DECREF(v); return -1; }
    Py_DECREF(v);
#define DP_IDENT_U(key, field)                                                         \
    v = PyMapping_GetItemString(o, key);                                               \
    if (v) {                                                                           \
        uint32_t u;                                                                    \
        int rc = dp_u32(v, key, 0xFFFFFFFFu, &u);                                      \
        Py_DECREF(v);                                                                  \
        if (rc < 0) return -1;                                                         \
        id->field = u;                                                                 \
    } else PyErr_Clear();
    DP_IDENT_U("firmware", firmware)
    DP_IDENT_U("ppx_firmware", ppx_firmware)
    DP_IDENT_U("has", has)
#undef DP_IDENT_U
    return 0;
}

static int dp_feat(PyObject* o, unsigned* out) {
    int v, i;
    if (dp_enum(o, ydb_feat_names, "feature", &v) < 0) return -1;
    for (i = 0; ydb_feat_names[i].name; i++)
        if (ydb_feat_names[i].value == v) { *out = (unsigned)v; return 0; }
    PyErr_Format(PyExc_ValueError, "feature: %d is not one FEAT_* bit", v);
    return -1;
}

static PyObject* dp_cap_tuple(const ydpx_ident* id, unsigned feat) {
    const char* why = NULL;
    int c = ydpx_cap(id, feat, &why);
    return Py_BuildValue("(ss)", ydb_cap_name(c), why ? why : "");
}

static PyObject* dp_caps_dict(const ydpx_ident* id) {
    PyObject* d = PyDict_New();
    int i;
    if (!d) return NULL;
    for (i = 0; ydb_feat_names[i].name; i++) {
        PyObject* t = dp_cap_tuple(id, (unsigned)ydb_feat_names[i].value);
        char key[32];
        size_t k;
        for (k = 0; ydb_feat_names[i].name[k] && k + 1 < sizeof key; k++)
            key[k] = (char)(ydb_feat_names[i].name[k] - (ydb_feat_names[i].name[k] >= 'A' && ydb_feat_names[i].name[k] <= 'Z' ? 'A' - 'a' : 0));
        key[k] = 0;
        if (!t || PyDict_SetItemString(d, key, t) < 0) { Py_XDECREF(t); Py_DECREF(d); return NULL; }
        Py_DECREF(t);
    }
    return d;
}

/* ---- the libraries ---------------------------------------------------------------- */

static int dp_is_sim_arg(PyObject* lib) {
    if (!lib || lib == Py_None) return 0;
    if (PyObject_TypeCheck(lib, (PyTypeObject*)DpSimType)) return 1;
    if (PyUnicode_Check(lib)) {
        PyObject* b = PyUnicode_AsUTF8String(lib);
        int is = b && strcmp(PyBytes_AsString(b), "@sim") == 0;
        Py_XDECREF(b);
        PyErr_Clear();
        return is;
    }
    return 0;
}

/* The table for lib: None (the real libdpx, searched), a path, "@sim" or a
 * Sim. NULL with an exception. */
static ydpx_lib* dp_lib(PyObject* lib, int* is_sim) {
    const char* path = NULL;
    PyObject* keep = NULL;
    *is_sim = dp_is_sim_arg(lib);
    if (*is_sim) {
        if (!ydb_sim_lib.ready) {
            if (!ydb_sim_ready()) { dp_fail(DpError, YDPX_ERR_ARG, ydpx_lib_error(&ydb_sim_lib)); return NULL; }
            ydb_sim_reset(NULL);
        }
        return &ydb_sim_lib;
    }
    if (lib && lib != Py_None) {
        path = dp_utf8(lib, "lib", &keep);
        if (!path) return NULL;
        if (!path[0]) path = NULL;
    }
    if (g_real.ready) {
        if (path && strcmp(path, g_real.path) != 0) {
            char msg[700];
            snprintf(msg, sizeof msg, "ysp_dpx: libdpx is already loaded from %s in this process; it cannot load %s too",
                     g_real.path, path);
            Py_XDECREF(keep);
            dp_fail(DpError, YDPX_ERR_ARG, msg);
            return NULL;
        }
        Py_XDECREF(keep);
        return &g_real;
    }
    g_real_shared = ydb_libdpx_loaded(path);
    if (!ydpx_lib_open(&g_real, path)) {
        char msg[320];
        snprintf(msg, sizeof msg, "%s", ydpx_lib_error(&g_real));
        Py_XDECREF(keep);
        dp_fail(DpError, YDPX_ERR_NOLIB, msg);
        return NULL;
    }
    Py_XDECREF(keep);
    if (g_real_shared &&
        PyErr_WarnEx(PyExc_RuntimeWarning,
                     "ysp_dpx: libdpx was already loaded in this process (pypixxlib?): that module shares libdpx's one "
                     "selected device, register cache and error without ysp.dpx's lock; do not use both at once",
                     1) < 0)
        return NULL;
    return &g_real;
}

/* ---- the instance ---------------------------------------------------------------- */

typedef struct DpxObject {
    PyObject_HEAD
    ydpx_dev*    dev;       /* calloc'd: about 50 KB                          */
    ydpx_lib*    lib;
    int          sim;       /* 1 on the simulated system                      */
    ydb_queue    q;
    yrt_ring     ring;
    void*        ring_mem;
    ydb_mutex    lk;        /* opened, closing, users                         */
    ydb_cond     cv;
    ydb_mutex    cfg;       /* one configuration call at a time               */
    int          inited;    /* lk, cv and cfg exist                           */
    int          opened;
    int          closing;
    int          users;     /* calls inside that use the instance's locks     */
    char         role[32];  /* for the messages: set before the open, which
                             * fills dev->role_buf only once it runs        */
} DpxObject;

#define DPX(self) ((DpxObject*)(self))

/* 1: entered (call dp_leave), 0: closed, -1: closed and need_open (an
 * exception is set). A close in progress is waited out. */
static int dp_enter(PyObject* self, int need_open) {
    DpxObject* d = DPX(self);
    int st = 0, closing;
    if (!d->inited) goto closed;
    ydb_lock(&d->lk);
    closing = d->closing;
    if (!closing) { st = d->opened; if (st) d->users++; }
    ydb_unlock(&d->lk);
    if (closing) {
        Py_BEGIN_ALLOW_THREADS
        ydb_lock(&d->lk);
        while (d->closing) ydb_cond_wait(&d->cv, &d->lk, YRT_MS(50));
        st = d->opened;
        if (st) d->users++;
        ydb_unlock(&d->lk);
        Py_END_ALLOW_THREADS
    }
    if (st) return 1;
closed:
    if (need_open) {
        dp_fail(DpClosed, YDPX_ERR_STATE, "ysp_dpx: the Dpx is closed");
        return -1;
    }
    return 0;
}

static void dp_leave(PyObject* self) {
    DpxObject* d = DPX(self);
    ydb_lock(&d->lk);
    d->users--;
    if (d->users == 0 && d->closing) ydb_broadcast(&d->cv);
    ydb_unlock(&d->lk);
}

static int dp_opt_seconds(PyObject* o, const char* what, int64_t* out) {
    if (!o || o == Py_None) return 0;
    if (dp_seconds(o, what, DP_S_POS, out) < 0) return -1;
    if (*out == 0) { PyErr_Format(PyExc_ValueError, "%s: > 0 (omit it for the default)", what); return -1; }
    return 0;
}

static int dp_opt_u32(PyObject* o, const char* what, uint32_t max, uint32_t* out) {
    if (!o || o == Py_None) return 0;
    return dp_u32(o, what, max, out);
}

static int Dpx_init(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "role", "key", "device", "lib", "box_bits", "sync_bits", "active_low", "debounce",
                          "no_din", "poll", "retry", "stall", "din_base", "din_bytes", "dout_base", "no_elevate",
                          "queue", "records", NULL };
    DpxObject* d = DPX(self);
    const char* role;
    const char* key = "dpx:";
    PyObject *lib_o = NULL, *box_o = NULL, *sync_o = NULL, *low_o = NULL, *poll_o = NULL, *retry_o = NULL,
             *stall_o = NULL, *dinb_o = NULL, *dinn_o = NULL, *doutb_o = NULL;
    PyObject *dev_o = NULL, *queue_o = NULL, *rec_o = NULL;
    uint32_t device = 1, queue = DP_QUEUE_DEFAULT, records = DP_RECORDS_DEFAULT;
    int debounce = 0, no_din = 0, no_elevate = 0, is_sim, slot;
    ydpx_desc desc;
    ydpx_lib* L;
    bool ok;
    char err[240];

    /* device, queue and records as objects: format 'I' wraps 2**32 + 5 to 5 */
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s|$sOOOOOppOOOOOOpOO", kw, &role, &key, &dev_o, &lib_o, &box_o,
                                     &sync_o, &low_o, &debounce, &no_din, &poll_o, &retry_o, &stall_o, &dinb_o,
                                     &dinn_o, &doutb_o, &no_elevate, &queue_o, &rec_o))
        return -1;
    if (d->dev) {
        PyErr_SetString(DpError, "Dpx: __init__ already ran on this object (an open or a failed open); make a new Dpx");
        return -1;
    }
    if (dp_opt_u32(dev_o, "device", 0xFFFFFFFFu, &device) < 0 || dp_opt_u32(queue_o, "queue", 0xFFFFFFFFu, &queue) < 0 ||
        dp_opt_u32(rec_o, "records", 0xFFFFFFFFu, &records) < 0)
        return -1;
    memset(&desc, 0, sizeof desc);
    desc.role = role;
    desc.key = key;
    desc.device = device;
    if (device == 0) { PyErr_SetString(PyExc_ValueError, "device: > 0 (each event's device field)"); return -1; }
    if (box_o || sync_o || low_o) {
        desc.din_custom = true;
        if (dp_opt_u32(box_o, "box_bits", 0xFFFFu, &desc.box_bits) < 0 ||
            dp_opt_u32(sync_o, "sync_bits", 0xFFFFu, &desc.sync_bits) < 0 ||
            dp_opt_u32(low_o, "active_low", 0xFFFFu, &desc.active_low) < 0)
            return -1;
    }
    desc.debounce = debounce != 0;
    desc.no_din = no_din != 0;
    desc.no_elevate = no_elevate != 0;
    if (dp_opt_seconds(poll_o, "poll", &desc.poll_ns) < 0 || dp_opt_seconds(retry_o, "retry", &desc.retry_ns) < 0 ||
        dp_opt_seconds(stall_o, "stall", &desc.stall_ns) < 0)
        return -1;
    if (dp_opt_u32(dinb_o, "din_base", 0xFFFFFFFFu, &desc.din_base) < 0 ||
        dp_opt_u32(dinn_o, "din_bytes", 0xFFFFFFFFu, &desc.din_bytes) < 0 ||
        dp_opt_u32(doutb_o, "dout_base", 0xFFFFFFFFu, &desc.dout_base) < 0)
        return -1;
    if (queue < 1 || queue > DP_QUEUE_MAX) { PyErr_Format(PyExc_ValueError, "queue: 1 to %u events", DP_QUEUE_MAX); return -1; }
    if (records != 0 && (records < 2 || records > DP_RECORDS_MAX)) {
        PyErr_Format(PyExc_ValueError, "records: 0 (none), or 2 to %u", DP_RECORDS_MAX);
        return -1;
    }
    L = dp_lib(lib_o, &is_sim);
    if (!L) return -1;
    slot = is_sim ? 1 : 0;
    if (g_owner[slot]) {
        snprintf(err, sizeof err, "ysp_dpx: libdpx has one global state per process, and the Dpx '%.31s' is open on "
                 "%s: close it first", g_owner[slot]->role, is_sim ? "the simulated system" : "libdpx");
        dp_fail(DpError, YDPX_ERR_STATE, err);
        return -1;
    }
    d->dev = (ydpx_dev*)calloc(1, sizeof(ydpx_dev));
    if (!d->dev) { PyErr_NoMemory(); return -1; }
    if (ydb_queue_init(&d->q, queue) < 0) { PyErr_NoMemory(); return -1; }
    if (records) {
        yrt_ring_desc rd;
        size_t n = 2;
        while (n < records) n <<= 1;
        d->ring_mem = malloc(YRT_RING_BYTES(n));
        if (!d->ring_mem) { PyErr_NoMemory(); return -1; }
        rd.memory = d->ring_mem;
        rd.bytes = YRT_RING_BYTES(n);
        if (!yrt_ring_open(&d->ring, &rd)) { PyErr_SetString(DpError, yrt_ring_error(&d->ring)); return -1; }
        desc.ring = &d->ring;
    }
    desc.lib = L;
    desc.sink = ydb_sink;
    desc.sink_ctx = &d->q;
    ydb_sync_init(&d->lk, &d->cv);
    ydb_sync_init(&d->cfg, NULL);
    d->inited = 1;
    d->lib = L;
    d->sim = is_sim;
    snprintf(d->role, sizeof d->role, "%s", role);
    /* the slot is taken before the GIL goes: a Sim() or a second Dpx from
     * another thread during the open must see it */
    g_owner[slot] = d;

    Py_BEGIN_ALLOW_THREADS
    ok = ydpx_open(d->dev, &desc);
    Py_END_ALLOW_THREADS
    if (!ok) {
        g_owner[slot] = NULL;
        snprintf(err, sizeof err, "%s", ydpx_error(d->dev));
        dp_fail(DpError, YDPX_ERR_DPX, err);
        return -1;
    }
    d->opened = 1;
    return 0;
}

/* Close: wait for the calls inside; ydpx_close() without the GIL. */
static void dp_close(PyObject* self) {
    DpxObject* d = DPX(self);
    int act = 0;
    if (!d->inited) return;
    ydb_lock(&d->lk);
    if (d->opened && !d->closing) { d->closing = 1; act = 1; }
    ydb_unlock(&d->lk);
    if (!act) {
        Py_BEGIN_ALLOW_THREADS
        ydb_lock(&d->lk);
        while (d->closing) ydb_cond_wait(&d->cv, &d->lk, YRT_MS(50));
        ydb_unlock(&d->lk);
        Py_END_ALLOW_THREADS
        return;
    }
    Py_BEGIN_ALLOW_THREADS
    ydb_lock(&d->lk);
    while (d->users > 0) ydb_cond_wait(&d->cv, &d->lk, YRT_MS(50));
    ydb_unlock(&d->lk);
    ydpx_close(d->dev);
    ydb_queue_close(&d->q);
    ydb_lock(&d->lk);
    d->opened = 0;
    d->closing = 0;
    ydb_unlock(&d->lk);
    ydb_broadcast(&d->cv);
    Py_END_ALLOW_THREADS
    if (g_owner[d->sim] == d) g_owner[d->sim] = NULL;
}

static void Dpx_dealloc(PyObject* self) {
    DpxObject* d = DPX(self);
    PyTypeObject* tp = Py_TYPE(self);
    freefunc f = (freefunc)PyType_GetSlot(tp, Py_tp_free);
    if (d->inited) {
        dp_close(self);
        if (g_owner[d->sim] == d) g_owner[d->sim] = NULL;
        ydb_sync_free(&d->lk, &d->cv);
        ydb_sync_free(&d->cfg, NULL);
        d->inited = 0;
    }
    ydb_queue_free(&d->q);
    yrt_ring_close(&d->ring);
    free(d->ring_mem);
    d->ring_mem = NULL;
    free(d->dev);
    d->dev = NULL;
    f(self);
    Py_DECREF(tp);
}

static PyObject* Dpx_close(PyObject* self, PyObject* Py_UNUSED(a)) { dp_close(self); Py_RETURN_NONE; }
static PyObject* Dpx_enter(PyObject* self, PyObject* Py_UNUSED(a)) { Py_INCREF(self); return self; }
static PyObject* Dpx_exit(PyObject* self, PyObject* Py_UNUSED(a)) { dp_close(self); Py_RETURN_FALSE; }

/* ---- events ---- */

/* The events are copied out and released before any Python object is made:
 * an allocation can run the GC, and finalizers can run Python code that
 * polls this Dpx from another thread while a claim is held. The GIL is held
 * from the claim to the release, so two Python threads never meet there.
 * On a MemoryError while building, the copied events are lost. */
static PyObject* dp_take(PyObject* self, Py_ssize_t max) {
    DpxObject* d = DPX(self);
    uint64_t tail, n, i;
    yin_event* ev;
    PyObject* out;
    if (!d->q.ev) return PyList_New(0);
    if (ydb_queue_claim(&d->q, (uint64_t)max, &tail, &n) < 0) {
        PyErr_SetString(DpError, "poll: another thread is taking this Dpx's events");
        return NULL;
    }
    ev = (yin_event*)PyMem_Malloc((size_t)(n ? n : 1) * sizeof *ev);
    if (!ev) {
        ydb_queue_release(&d->q, 0);
        return PyErr_NoMemory();
    }
    for (i = 0; i < n; i++) ev[i] = *ydb_queue_at(&d->q, tail + i);
    ydb_queue_release(&d->q, n);
    out = PyList_New((Py_ssize_t)n);
    for (i = 0; out && i < n; i++) {
        PyObject* e = dp_event(&ev[i]);
        if (!e) { Py_CLEAR(out); break; }
        PyList_SetItem(out, (Py_ssize_t)i, e);   /* steals */
    }
    PyMem_Free(ev);
    return out;
}

static PyObject* Dpx_poll(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "max", NULL };
    Py_ssize_t max = 0;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|n", kw, &max)) return NULL;
    if (max < 0) { PyErr_SetString(PyExc_ValueError, "max: events, >= 0 (0: all)"); return NULL; }
    return dp_take(self, max);
}

static PyObject* Dpx_wait(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "timeout", "max", NULL };
    PyObject* t_o;
    Py_ssize_t max = 0;
    int64_t timeout, end;
    DpxObject* d = DPX(self);
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|n", kw, &t_o, &max)) return NULL;
    if (max < 0) { PyErr_SetString(PyExc_ValueError, "max: events, >= 0 (0: all)"); return NULL; }
    if (dp_seconds(t_o, "timeout", DP_S_INF, &timeout) < 0) return NULL;
    if (!d->q.ev) return PyList_New(0);
    end = timeout == INT64_MAX ? INT64_MAX : yrt_now_ns() + timeout;
    for (;;) {
        uint64_t n;
        int closed;
        int64_t now = yrt_now_ns(), slice = end - now;
        if (slice > DP_SLICE_NS) slice = DP_SLICE_NS;
        if (slice < 0) slice = 0;
        Py_BEGIN_ALLOW_THREADS
        n = ydb_queue_wait(&d->q, slice, &closed);
        Py_END_ALLOW_THREADS
        if (n || closed || yrt_now_ns() >= end) break;
        if (PyErr_CheckSignals() < 0) return NULL;
    }
    return dp_take(self, max);
}

static PyObject* Dpx_clear(PyObject* self, PyObject* Py_UNUSED(a)) {
    DpxObject* d = DPX(self);
    if (!d->q.ev) return PyLong_FromLong(0);
    return PyLong_FromUnsignedLongLong((unsigned long long)ydb_queue_clear(&d->q));
}

static PyObject* Dpx_get_pending(PyObject* self, void* c) {
    DpxObject* d = DPX(self);
    (void)c;
    return PyLong_FromUnsignedLongLong(d->q.ev ? (unsigned long long)ydb_queue_pending(&d->q) : 0ull);
}

/* ---- outputs (any thread) ---- */

static PyObject* dp_out_done(const char* what, int rc) {
    if (rc < 0) return dp_code_fail(what, rc);
    Py_RETURN_NONE;
}

static PyObject* Dpx_set(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "value", "mask", NULL };
    PyObject *v_o, *m_o = NULL;
    uint32_t value, mask = 0xFFFFFFu;
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|O", kw, &v_o, &m_o)) return NULL;
    if (dp_u32(v_o, "value", 0xFFFFFFu, &value) < 0 || dp_opt_u32(m_o, "mask", 0xFFFFFFu, &mask) < 0) return NULL;
    if (dp_enter(self, 1) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = ydpx_out_set(DPX(self)->dev, value, mask);
    Py_END_ALLOW_THREADS
    dp_leave(self);
    return dp_out_done("set", rc);
}

static PyObject* Dpx_pulse(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "code", "width", NULL };
    PyObject *c_o, *w_o;
    uint32_t code;
    int64_t width;
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OO", kw, &c_o, &w_o)) return NULL;
    if (dp_u32(c_o, "code", 0xFFFFu, &code) < 0 || dp_seconds(w_o, "width", DP_S_POS, &width) < 0) return NULL;
    if (width < 100 || width > (int64_t)UINT32_MAX) {
        PyErr_SetString(PyExc_ValueError, "width: 100 ns to 4.29 s (the DOUT schedule's NANO rate)");
        return NULL;
    }
    if (dp_enter(self, 1) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = ydpx_out_pulse(DPX(self)->dev, code, width);
    Py_END_ALLOW_THREADS
    dp_leave(self);
    return dp_out_done("pulse", rc);
}

static PyObject* Dpx_vsync(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "code", "width", "deadline", NULL };
    PyObject *c_o, *w_o = NULL, *dl_o = NULL;
    uint32_t code;
    int64_t width = 0, deadline = 0;
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|OO", kw, &c_o, &w_o, &dl_o)) return NULL;
    if (w_o && w_o != Py_None && dp_seconds(w_o, "width", DP_S_POS, &width) < 0) return NULL;
    if (dp_u32(c_o, "code", width ? 0xFFFFu : 0xFFFFFFu, &code) < 0) return NULL;
    if (width && (width < 100 || width > (int64_t)UINT32_MAX)) {
        PyErr_SetString(PyExc_ValueError, "width: 0 (a set of all 24 bits), or 100 ns to 4.29 s (a pulse on 15:0)");
        return NULL;
    }
    if (dl_o && dl_o != Py_None && dp_seconds(dl_o, "deadline", 0, &deadline) < 0) return NULL;
    if (dp_enter(self, 1) < 0) return NULL;
    Py_BEGIN_ALLOW_THREADS
    rc = ydpx_out_vsync(DPX(self)->dev, code, width, deadline);
    Py_END_ALLOW_THREADS
    dp_leave(self);
    return dp_out_done("vsync", rc);
}

/* ---- configuration (one at a time) ---- */

/* The call's result: None, or Error with the header's message. Called with
 * the cfg lock held (the message is the instance's, written by the call). */
static PyObject* dp_cfg_done(DpxObject* d, int rc, const char* what) {
    char msg[240];
    if (rc >= 0) { ydb_unlock(&d->cfg); Py_RETURN_NONE; }
    if (rc == YDPX_ERR_ARG) snprintf(msg, sizeof msg, "ysp_dpx: %s: %s", what, ydpx_strerror(rc));
    else snprintf(msg, sizeof msg, "%s", ydpx_error(d->dev));
    ydb_unlock(&d->cfg);
    return dp_fail(DpError, rc, msg);
}

#define DP_CFG_BEGIN(self)                                                \
    if (dp_enter(self, 1) < 0) return NULL;                               \
    Py_BEGIN_ALLOW_THREADS                                                \
    ydb_lock(&DPX(self)->cfg);
#define DP_CFG_END(self) Py_END_ALLOW_THREADS dp_leave(self);

static PyObject* Dpx_pixel_mode(PyObject* self, PyObject* arg) {
    int mode, rc;
    PyObject* r;
    if (dp_enum(arg, ydb_pixel_names, "pixel mode", &mode) < 0) return NULL;
    DP_CFG_BEGIN(self)
    rc = ydpx_pixel_mode(DPX(self)->dev, mode);
    DP_CFG_END(self)
    r = dp_cfg_done(DPX(self), rc, "pixel_mode");
    return r;
}

static PyObject* Dpx_psync(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "line", "single_line", "blank_line", NULL };
    int line, single = 0, blank = 0, rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "i|$pp", kw, &line, &single, &blank)) return NULL;
    if (line < 0 || line > 0xFFFF) { PyErr_SetString(PyExc_ValueError, "line: 0 to 65535"); return NULL; }
    DP_CFG_BEGIN(self)
    rc = ydpx_psync(DPX(self)->dev, line, (single ? YDPX_PSYNC_SINGLE_LINE : 0u) | (blank ? YDPX_PSYNC_BLANK_LINE : 0u));
    DP_CFG_END(self)
    return dp_cfg_done(DPX(self), rc, "psync");
}

static PyObject* Dpx_din_drive(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "dir", "value", NULL };
    PyObject *d_o, *v_o;
    uint32_t dir, value;
    int rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "OO", kw, &d_o, &v_o)) return NULL;
    if (dp_u32(d_o, "dir", 0xFFFFFFu, &dir) < 0 || dp_u32(v_o, "value", 0xFFFFFFu, &value) < 0) return NULL;
    DP_CFG_BEGIN(self)
    rc = ydpx_din_drive(DPX(self)->dev, dir, value);
    DP_CFG_END(self)
    return dp_cfg_done(DPX(self), rc, "din_drive");
}

static PyObject* Dpx_vid_mode(PyObject* self, PyObject* arg) {
    int mode, rc;
    if (dp_enum(arg, ydb_vid_names, "video mode", &mode) < 0) return NULL;
    DP_CFG_BEGIN(self)
    rc = ydpx_vid_mode(DPX(self)->dev, mode);
    DP_CFG_END(self)
    return dp_cfg_done(DPX(self), rc, "vid_mode");
}

/* 768 values 0..65535 (R0 G0 B0 R1 ...), from a buffer of uint16 or any
 * sequence of ints (256 rows of 3 too). */
static int dp_clut(PyObject* o, uint16_t* clut) {
    PyObject* flat = NULL;
    Py_ssize_t n, i;
    PyObject* mv = PyMemoryView_FromObject(o);
    if (mv) {
        PyObject* fmt = PyObject_GetAttrString(mv, "format");
        PyObject* fb = fmt ? PyUnicode_AsUTF8String(fmt) : NULL;
        const char* f = fb ? PyBytes_AsString(fb) : "";
        int is_h = f && (!strcmp(f, "H") || !strcmp(f, "@H") || !strcmp(f, "=H") || !strcmp(f, "<H"));
        Py_XDECREF(fmt);
        Py_XDECREF(fb);
        PyErr_Clear();
        if (is_h) {
            PyObject* b = PyBytes_FromObject(mv);
            Py_DECREF(mv);
            if (!b) return -1;
            if (PyBytes_Size(b) != 768 * 2) {
                Py_DECREF(b);
                PyErr_SetString(PyExc_ValueError, "clut: 768 uint16 values (256 x RGB)");
                return -1;
            }
            memcpy(clut, PyBytes_AsString(b), 768 * 2);
            Py_DECREF(b);
            return 0;
        }
        Py_DECREF(mv);
    }
    PyErr_Clear();
    /* a sequence: flat, or of 256 rows of 3 */
    n = PySequence_Size(o);
    if (n < 0) { PyErr_SetString(PyExc_TypeError, "clut: 768 uint16 values, or 256 rows of 3"); return -1; }
    if (n == 256) {
        flat = PyList_New(0);
        if (!flat) return -1;
        for (i = 0; i < 256; i++) {
            PyObject* row = PySequence_GetItem(o, i);
            PyObject* r;
            if (!row) { Py_DECREF(flat); return -1; }
            if (PySequence_Size(row) != 3) {
                Py_DECREF(row);
                Py_DECREF(flat);
                PyErr_SetString(PyExc_ValueError, "clut: 256 rows of 3 values");
                return -1;
            }
            r = PySequence_InPlaceConcat(flat, row);
            Py_DECREF(row);
            if (!r) { Py_DECREF(flat); return -1; }
            Py_DECREF(r);
        }
        o = flat;
        n = 768;
    }
    if (n != 768) { Py_XDECREF(flat); PyErr_SetString(PyExc_ValueError, "clut: 768 values (256 x RGB)"); return -1; }
    for (i = 0; i < 768; i++) {
        PyObject* v = PySequence_GetItem(o, i);
        uint32_t u;
        int rc = v ? dp_u32(v, "clut value", 0xFFFFu, &u) : -1;
        Py_XDECREF(v);
        if (rc < 0) { Py_XDECREF(flat); return -1; }
        clut[i] = (uint16_t)u;
    }
    Py_XDECREF(flat);
    return 0;
}

static PyObject* Dpx_vid_clut(PyObject* self, PyObject* arg) {
    uint16_t clut[768];
    int rc;
    if (dp_clut(arg, clut) < 0) return NULL;
    DP_CFG_BEGIN(self)
    rc = ydpx_vid_clut(DPX(self)->dev, clut);
    DP_CFG_END(self)
    return dp_cfg_done(DPX(self), rc, "vid_clut");
}

static PyObject* Dpx_seq_set(PyObject* self, PyObject* arg) {
    int prog, rc;
    if (dp_enum(arg, ydb_seq_names, "program", &prog) < 0) return NULL;
    DP_CFG_BEGIN(self)
    rc = ydpx_seq_set(DPX(self)->dev, prog);
    DP_CFG_END(self)
    return dp_cfg_done(DPX(self), rc, "seq_set");
}

static PyObject* Dpx_seq_get(PyObject* self, PyObject* Py_UNUSED(a)) {
    int rc;
    PyObject* r;
    DP_CFG_BEGIN(self)
    rc = ydpx_seq_get(DPX(self)->dev);
    DP_CFG_END(self)
    if (rc < 0) return dp_cfg_done(DPX(self), rc, "seq_get");
    ydb_unlock(&DPX(self)->cfg);
    r = PyLong_FromLong(rc);
    return r;
}

static PyObject* Dpx_orient(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "rear", "ceiling", NULL };
    int rear = 0, ceiling = 0, rc;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|pp", kw, &rear, &ceiling)) return NULL;
    DP_CFG_BEGIN(self)
    rc = ydpx_ppx_orient(DPX(self)->dev, (rear ? YDPX_ORIENT_REAR : 0u) | (ceiling ? YDPX_ORIENT_CEILING : 0u));
    DP_CFG_END(self)
    return dp_cfg_done(DPX(self), rc, "orient");
}

static PyObject* Dpx_video(PyObject* self, PyObject* Py_UNUSED(a)) {
    ydpx_video_info v;
    int rc;
    DP_CFG_BEGIN(self)
    rc = ydpx_video(DPX(self)->dev, &v);
    DP_CFG_END(self)
    if (rc < 0) return dp_cfg_done(DPX(self), rc, "video");
    ydb_unlock(&DPX(self)->cfg);
    return Py_BuildValue("{s:N,s:L,s:i,s:i,s:i,s:i,s:s,s:i,s:s,s:I,s:O,s:O}",
                         "period", dp_s(v.period_ns), "period_ns", (long long)v.period_ns, "w", v.w, "h", v.h,
                         "vtotal", v.vtotal, "mode", v.mode, "mode_name", ydpx_vid_mode_name(v.mode), "seq", v.seq,
                         "seq_name", v.seq < 0 ? "" : ydpx_seq_name(v.seq), "orient", v.orient,
                         "rear", (v.orient & YDPX_ORIENT_REAR) ? Py_True : Py_False,
                         "ceiling", (v.orient & YDPX_ORIENT_CEILING) ? Py_True : Py_False);
}

/* ---- status ---- */

static PyObject* Dpx_identity(PyObject* self, PyObject* Py_UNUSED(a)) {
    ydpx_ident id;
    int st = dp_enter(self, 0);
    memset(&id, 0, sizeof id);
    if (st < 0) return NULL;
    if (st) {
        Py_BEGIN_ALLOW_THREADS   /* the libdpx lock: up to a frame after a vsync output */
        ydpx_identity(DPX(self)->dev, &id);
        Py_END_ALLOW_THREADS
        dp_leave(self);
    } else if (DPX(self)->dev) {
        id = DPX(self)->dev->id;   /* closed: the last identity */
    }
    return dp_ident_dict(&id);
}

static PyObject* Dpx_cap(PyObject* self, PyObject* arg) {
    unsigned feat;
    if (dp_feat(arg, &feat) < 0) return NULL;
    if (!DPX(self)->dev) { PyErr_SetString(DpError, "cap: not opened"); return NULL; }
    return dp_cap_tuple(&DPX(self)->dev->id, feat);
}

static PyObject* Dpx_caps(PyObject* self, PyObject* Py_UNUSED(a)) {
    if (!DPX(self)->dev) { PyErr_SetString(DpError, "caps: not opened"); return NULL; }
    return dp_caps_dict(&DPX(self)->dev->id);
}

static int dp_device_ns(PyObject* o, uint64_t* out) {
    unsigned long long v;
    if (!PyLong_Check(o)) { PyErr_SetString(PyExc_TypeError, "device_ns: an int (ns since the device's power-up)"); return -1; }
    v = PyLong_AsUnsignedLongLong(o);
    if (v == (unsigned long long)-1 && PyErr_Occurred()) return -1;
    *out = (uint64_t)v;
    return 0;
}

static PyObject* dp_map(PyObject* self, PyObject* arg, int ns) {
    uint64_t dn;
    int64_t t = 0;
    int st;
    if (dp_device_ns(arg, &dn) < 0) return NULL;
    st = dp_enter(self, 1);
    if (st < 0) return NULL;
    t = ydpx_map(DPX(self)->dev, dn);
    dp_leave(self);
    if (t == 0) Py_RETURN_NONE;   /* no map yet */
    return ns ? PyLong_FromLongLong((long long)t) : dp_s(t);
}
static PyObject* Dpx_map(PyObject* self, PyObject* arg) { return dp_map(self, arg, 0); }
static PyObject* Dpx_map_ns(PyObject* self, PyObject* arg) { return dp_map(self, arg, 1); }

static PyObject* dp_fit_dict(const yrt_fit_info* f) {
    return Py_BuildValue("{s:N,s:K,s:d,s:d,s:N,s:N,s:N,s:I,s:I,s:I,s:I,s:I,s:O,s:O}",
                         "t0", dp_s(f->t0_ns), "ticks0", (unsigned long long)f->ticks0,
                         "ns_per_tick", f->ns_per_tick, "ppm", f->ppm,
                         "spread", dp_s(f->spread_ns), "width", dp_s(f->width_ns), "span", dp_s(f->span_ns),
                         "points", (unsigned)f->points, "pairs", (unsigned)f->pairs,
                         "epoch", (unsigned)f->epoch, "rejected", (unsigned)f->rejected,
                         "pending", (unsigned)f->pending, "ready", f->ready ? Py_True : Py_False,
                         "slope", f->slope ? Py_True : Py_False);
}

static PyObject* Dpx_stats(PyObject* self, PyObject* Py_UNUSED(a)) {
    DpxObject* d = DPX(self);
    ydpx_stats s;
    PyObject *rt = NULL, *hist = NULL, *fit = NULL, *out;
    int st = dp_enter(self, 0), k;
    if (st < 0) return NULL;
    memset(&s, 0, sizeof s);
    if (st) { ydpx_stats_get(d->dev, &s); dp_leave(self); }
    else if (d->dev) { s = d->dev->st; s.state = YDPX_CLOSED; }
    rt = PyDict_New();
    hist = PyList_New(YDPX_HIST_BINS);
    if (!rt || !hist) goto fail;
    for (k = 0; k < YDPX_RT_KINDS; k++) {
        PyObject* e = Py_BuildValue("{s:K,s:N,s:N}", "count", (unsigned long long)s.rt[k], "total", dp_s(s.rt_ns[k]),
                                    "max", dp_s(s.rt_max_ns[k]));
        if (!e || PyDict_SetItemString(rt, ydb_rt_kind_names[k], e) < 0) { Py_XDECREF(e); goto fail; }
        Py_DECREF(e);
    }
    for (k = 0; k < YDPX_HIST_BINS; k++) {
        PyObject* v = PyLong_FromUnsignedLong((unsigned long)s.update_hist[k]);
        if (!v) goto fail;
        PyList_SetItem(hist, k, v);
    }
    fit = dp_fit_dict(&s.fit);
    if (!fit) goto fail;
    out = Py_BuildValue("{s:i,s:s,s:I,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:K,s:N,s:N,s:N,s:N,s:N,s:N,s:K,s:N,"
                        "s:K,s:K,s:K,s:K,s:I}",
                        "state", s.state, "state_name", ydpx_state_name(s.state), "opens", (unsigned)s.opens,
                        "polls", (unsigned long long)s.polls, "din_records", (unsigned long long)s.din_records,
                        "events", (unsigned long long)s.events, "clamped", (unsigned long long)s.clamped,
                        "din_torn", (unsigned long long)s.din_torn, "outs", (unsigned long long)s.outs,
                        "outs_failed", (unsigned long long)s.outs_failed, "marks", (unsigned long long)s.marks,
                        "marks_lost", (unsigned long long)s.marks_lost, "rt", rt, "update_hist", hist,
                        "poll_max", dp_s(s.poll_max_ns), "reader_cpu", dp_s(s.reader_cpu_ns),
                        "last_poll", dp_s(s.last_poll_ns), "last_poll_ns", PyLong_FromLongLong((long long)s.last_poll_ns),
                        "last_device_ns", (unsigned long long)s.last_device_ns, "fit", fit,
                        "queued", (unsigned long long)(d->q.ev ? ydb_queue_pending(&d->q) : 0),
                        "queue_events", (unsigned long long)d->q.events, "queue_dropped", (unsigned long long)d->q.dropped,
                        "queue_max_used", (unsigned long long)d->q.max_used, "queue_capacity", (unsigned)d->q.cap);
    return out;
fail:
    Py_XDECREF(rt);
    Py_XDECREF(hist);
    Py_XDECREF(fit);
    return NULL;
}

static PyObject* Dpx_source(PyObject* self, PyObject* Py_UNUSED(a)) {
    yin_source s;
    if (!DPX(self)->dev) { PyErr_SetString(DpError, "source: not opened"); return NULL; }
    s = ydpx_source(DPX(self)->dev, YIN_KIND_BOX);
    return Py_BuildValue("{s:i,s:i,s:i,s:k,s:N,s:N,s:L,s:L,s:s}",
                         "kind", (int)s.kind, "tier", (int)s.tier, "partial", (int)s.partial,
                         "device", (unsigned long)s.device, "lo", dp_s(s.lo_ns), "hi", dp_s(s.hi_ns),
                         "lo_ns", (long long)s.lo_ns, "hi_ns", (long long)s.hi_ns, "note", s.note ? s.note : "");
}

/* ---- records (desc.ring): the outputs' device times live here ---- */

static PyObject* dp_record(const yrt_event* e) {
    const yrt_payload* u = &e->u;
    PyObject* d = Py_BuildValue("{s:s,s:I,s:I,s:N,s:L,s:I,s:I}", "kind", ydb_rec_name(e->source, e->kind),
                                "source", (unsigned)e->source, "kind_id", (unsigned)e->kind, "t", dp_s(e->t_ns),
                                "t_ns", (long long)e->t_ns, "seq", (unsigned)e->seq, "aux", (unsigned)e->aux);
    PyObject* x = NULL;
    if (!d) return NULL;
    if (e->source == YRT_SRC_DEVICE) {
        switch (e->kind) {
        case YDPX_REC_STATE:
            x = Py_BuildValue("{s:I,s:I,s:s,s:s,s:I,s:I}", "old", u->u32[0], "new", u->u32[1],
                              "old_name", ydpx_state_name((int)u->u32[0]), "new_name", ydpx_state_name((int)u->u32[1]),
                              "why", u->u32[2], "opens", u->u32[3]);
            break;
        case YDPX_REC_GAP:
            x = Py_BuildValue("{s:N,s:L,s:N,s:L}", "last_good", dp_s(u->i64[0]), "last_good_ns", (long long)u->i64[0],
                              "back", dp_s(u->i64[1]), "back_ns", (long long)u->i64[1]);
            break;
        case YDPX_REC_TEXT: {
            char text[41];
            memcpy(text, u->text, 40);
            text[40] = 0;
            x = Py_BuildValue("{s:s}", "text", text);
            break;
        }
        case YDPX_REC_OUT:
            x = Py_BuildValue("{s:N,s:L,s:N,s:N,s:N,s:L,s:I,s:I,s:I}", "t_before", dp_s(u->i64[0]),
                              "t_before_ns", (long long)u->i64[0], "t_after", dp_s(u->i64[1]), "width", dp_s(u->i64[2]),
                              "deadline", dp_s(u->i64[3]), "deadline_ns", (long long)u->i64[3], "code", u->u32[8],
                              "flags", (unsigned)u->u16[18], "out", (unsigned)u->u16[19]);
            break;
        case YDPX_REC_IDENT:
            x = Py_BuildValue("{s:I,s:s,s:I,s:I,s:I,s:I,s:I}", "model", u->u32[0], "model_name",
                              ydpx_model_name((int)u->u32[0]), "part", u->u32[1], "firmware", u->u32[2],
                              "ram_bytes", u->u32[3], "ppx_firmware", u->u32[4], "has", u->u32[5]);
            break;
        case YDPX_REC_CONFIG:
            x = Py_BuildValue("{s:s,s:I,s:I,s:i}", "what", ydb_cfg_name(u->u32[0]), "asked", u->u32[1],
                              "got", u->u32[2], "result", u->i32[3]);
            break;
        case YDPX_REC_MARK:
            x = Py_BuildValue("{s:K,s:N,s:N,s:N,s:I,s:I,s:I}", "device_ns", (unsigned long long)u->u64[0],
                              "mapped", u->i64[1] ? dp_s(u->i64[1]) : (Py_INCREF(Py_None), Py_None),
                              "mapped_ns", u->i64[1] ? PyLong_FromLongLong((long long)u->i64[1]) : (Py_INCREF(Py_None), Py_None),
                              "out_t_before", dp_s(u->i64[2]), "code", u->u32[6], "flags", (unsigned)u->u16[14],
                              "out", (unsigned)u->u16[15]);
            break;
        default: break;
        }
    } else if (e->source == YRT_SRC_RT) {
        switch (e->kind) {
        case YRT_KIND_LOSS:
            x = Py_BuildValue("{s:K,s:K}", "lost", (unsigned long long)u->u64[0], "lost_total", (unsigned long long)u->u64[1]);
            break;
        case YRT_KIND_CLOCK:
            x = Py_BuildValue("{s:K,s:N,s:K}", "ticks", (unsigned long long)u->u64[0], "width", dp_s((int64_t)u->u64[1]),
                              "epoch", (unsigned long long)u->u64[2]);
            break;
        case YRT_KIND_FIT:
            x = Py_BuildValue("{s:N,s:L,s:K,s:d,s:N,s:I,s:I}", "anchor", dp_s(u->i64[0]), "anchor_ns", (long long)u->i64[0],
                              "anchor_ticks", (unsigned long long)u->u64[1], "ns_per_tick", u->f64[2],
                              "spread", dp_s(u->i64[3]), "epoch", u->u32[8], "points", u->u32[9]);
            break;
        default: break;
        }
    }
    if (x) {
        int rc = PyDict_Update(d, x);
        Py_DECREF(x);
        if (rc < 0) { Py_DECREF(d); return NULL; }
    } else if (PyErr_Occurred()) {
        Py_DECREF(d);
        return NULL;
    }
    return d;
}

static PyObject* Dpx_records(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "max", NULL };
    DpxObject* d = DPX(self);
    Py_ssize_t max = 0, got = 0;
    yrt_event buf[64];
    PyObject* out;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|n", kw, &max)) return NULL;
    if (max < 0) { PyErr_SetString(PyExc_ValueError, "max: records, >= 0 (0: all)"); return NULL; }
    out = PyList_New(0);
    if (!out || !d->ring_mem) return out;
    /* one drainer: the GIL is held from the drain to the last append */
    for (;;) {
        int cap = 64, n, i;
        if (max && max - got < cap) cap = (int)(max - got);
        if (cap <= 0) break;
        n = yrt_ring_drain(&d->ring, buf, cap);
        if (n <= 0) break;
        for (i = 0; i < n; i++) {
            PyObject* r = dp_record(&buf[i]);
            if (!r || PyList_Append(out, r) < 0) { Py_XDECREF(r); Py_DECREF(out); return NULL; }
            Py_DECREF(r);
        }
        got += n;
    }
    return out;
}

static PyObject* Dpx_get_state(PyObject* self, void* c) {
    int st = dp_enter(self, 0), s = YDPX_CLOSED;
    (void)c;
    if (st < 0) return NULL;
    if (st) { s = ydpx_state(DPX(self)->dev); dp_leave(self); }
    return PyLong_FromLong(s);
}

static PyObject* Dpx_get_state_name(PyObject* self, void* c) {
    PyObject* s = Dpx_get_state(self, c);
    long v;
    if (!s) return NULL;
    v = PyLong_AsLong(s);
    Py_DECREF(s);
    return PyUnicode_FromString(ydpx_state_name((int)v));
}

static PyObject* Dpx_get_is_open(PyObject* self, void* c) {
    DpxObject* d = DPX(self);
    int o = 0;
    (void)c;
    if (d->inited) { ydb_lock(&d->lk); o = d->opened && !d->closing; ydb_unlock(&d->lk); }
    return PyBool_FromLong(o);
}

static PyObject* Dpx_get_error(PyObject* self, void* c) {
    char msg[240];
    DpxObject* d = DPX(self);
    (void)c;
    if (!d->dev) return PyUnicode_FromString("");
    if (d->inited) {
        Py_BEGIN_ALLOW_THREADS
        ydb_lock(&d->cfg);
        Py_END_ALLOW_THREADS
        snprintf(msg, sizeof msg, "%s", ydpx_error(d->dev));
        ydb_unlock(&d->cfg);
    } else {
        snprintf(msg, sizeof msg, "%s", ydpx_error(d->dev));
    }
    return PyUnicode_FromString(msg);
}

#define DP_GET(name, expr)                                                         \
    static PyObject* Dpx_get_##name(PyObject* self, void* c) {                     \
        ydpx_dev* dv = DPX(self)->dev;                                             \
        (void)c;                                                                   \
        if (!dv) { PyErr_SetString(DpError, "not opened"); return NULL; }          \
        return expr;                                                               \
    }
DP_GET(role, PyUnicode_FromString(dv->role_buf))
DP_GET(key, PyUnicode_FromString(dv->key_buf))
DP_GET(device, PyLong_FromUnsignedLong((unsigned long)dv->d.device))
DP_GET(lib_path, PyUnicode_FromString(DPX(self)->lib->path))
DP_GET(simulated, PyBool_FromLong(DPX(self)->sim))
DP_GET(box_bits, PyLong_FromUnsignedLong((unsigned long)dv->d.box_bits))
DP_GET(sync_bits, PyLong_FromUnsignedLong((unsigned long)dv->d.sync_bits))
DP_GET(active_low, PyLong_FromUnsignedLong((unsigned long)dv->d.active_low))
DP_GET(poll_period, dp_s(dv->d.poll_ns))

static PyGetSetDef Dpx_getset[] = {
    { "role", Dpx_get_role, NULL, "The role (the experiment's name for the device).", NULL },
    { "key", Dpx_get_key, NULL, "The match key: dpx: or dpx:<serial>.", NULL },
    { "device", Dpx_get_device, NULL, "Each event's device field.", NULL },
    { "lib_path", Dpx_get_lib_path, NULL, "Where libdpx was loaded from; '@sim' for the simulated system.", NULL },
    { "simulated", Dpx_get_simulated, NULL, "True on the simulated system (Sim).", NULL },
    { "box_bits", Dpx_get_box_bits, NULL, "DIN bits that give KIND_BOX events.", NULL },
    { "sync_bits", Dpx_get_sync_bits, NULL, "DIN bits that give KIND_SYNC events.", NULL },
    { "active_low", Dpx_get_active_low, NULL, "DIN bits active at 0.", NULL },
    { "poll_period", Dpx_get_poll_period, NULL, "The reader's poll period, seconds.", NULL },
    { "state", Dpx_get_state, NULL, "CLOSED, OPENING, RUNNING, LOST or FAILED.", NULL },
    { "state_name", Dpx_get_state_name, NULL, "The state's name.", NULL },
    { "is_open", Dpx_get_is_open, NULL, "True until close().", NULL },
    { "error", Dpx_get_error, NULL, "The last configuration call's or the open's message.", NULL },
    { "pending", Dpx_get_pending, NULL, "Events waiting in the ring.", NULL },
    { NULL }
};

static PyMethodDef Dpx_methods[] = {
    { "close", Dpx_close, METH_NOARGS,
      "close(): stop the reader thread, turn the DIN log off and close libdpx. Safe twice." },
    { "__enter__", Dpx_enter, METH_NOARGS, NULL },
    { "__exit__", Dpx_exit, METH_VARARGS, NULL },
    { "poll", (PyCFunction)(void (*)(void))Dpx_poll, METH_VARARGS | METH_KEYWORDS,
      "poll(max=0) -> list[Event]: the events waiting, oldest first; at most max (0: all)." },
    { "wait", (PyCFunction)(void (*)(void))Dpx_wait, METH_VARARGS | METH_KEYWORDS,
      "wait(timeout, max=0) -> list[Event]: block (without the GIL) up to timeout seconds (math.inf: forever) for "
      "an event, then poll()." },
    { "clear", Dpx_clear, METH_NOARGS, "clear() -> int: drop the waiting events; the count." },
    { "set", (PyCFunction)(void (*)(void))Dpx_set, METH_VARARGS | METH_KEYWORDS,
      "set(value, mask=0xFFFFFF): DOUT bits in mask to value, one register write, at once." },
    { "pulse", (PyCFunction)(void (*)(void))Dpx_pulse, METH_VARARGS | METH_KEYWORDS,
      "pulse(code, width): DOUT 15:0 to code (< 65536) for width seconds, then 0; the DOUT schedule times both edges." },
    { "vsync", (PyCFunction)(void (*)(void))Dpx_vsync, METH_VARARGS | METH_KEYWORDS,
      "vsync(code, width=0, deadline=None): written at the leading edge of the next vertical sync: width 0 sets all "
      "24 bits, width > 0 is a pulse on 15:0. deadline (seconds, the vblank it is for) is logged. The next round "
      "trip of any call waits for the sync, up to a frame." },
    { "pixel_mode", Dpx_pixel_mode, METH_O,
      "pixel_mode(mode): PIXEL_OFF, PIXEL_RGB, PIXEL_GB, PIXEL_B (or 'off', 'rgb', 'gb', 'b'); refused when the "
      "device reads back another value (ERR_READBACK) or the model lacks it (ERR_UNSUPPORTED)." },
    { "psync", (PyCFunction)(void (*)(void))Dpx_psync, METH_VARARGS | METH_KEYWORDS,
      "psync(line, *, single_line=False, blank_line=False): pixel sync on that raster line." },
    { "din_drive", (PyCFunction)(void (*)(void))Dpx_din_drive, METH_VARARGS | METH_KEYWORDS,
      "din_drive(dir, value): drive the DIN pins set in dir (RESPONSEPixx lights: dir 0x1F0000)." },
    { "vid_mode", Dpx_vid_mode, METH_O, "vid_mode(mode): VID_C24, VID_M16, VID_C48, ... (or 'M16')." },
    { "vid_clut", Dpx_vid_clut, METH_O,
      "vid_clut(clut): 768 uint16 values R0 G0 B0 R1 ... (a buffer or a sequence; 256 rows of 3 too), at the next "
      "blank. No read back exists: stored when libdpx reports no error, and written again after a reconnect." },
    { "seq_set", Dpx_seq_set, METH_O,
      "seq_set(prog): the PROPixx sequencer program, SEQ_QUAD4X, SEQ_QUAD12X, ... (or 'QUAD4X'). Refused below the "
      "program's firmware (seq_min_rev())." },
    { "seq_get", Dpx_seq_get, METH_NOARGS, "seq_get() -> int: the PROPixx's program." },
    { "orient", (PyCFunction)(void (*)(void))Dpx_orient, METH_VARARGS | METH_KEYWORDS,
      "orient(rear=False, ceiling=False): the PROPixx's rear projection and ceiling mount." },
    { "video", Dpx_video, METH_NOARGS,
      "video() -> dict: period (the device's measured frame period, seconds) and period_ns, w, h, vtotal, mode, "
      "seq (-1: no PROPixx), orient." },
    { "identity", Dpx_identity, METH_NOARGS,
      "identity() -> dict: model, model_name, devsel, part, firmware, ram_bytes, ppx_firmware, has, has_propixx, "
      "has_trackpixx, serial." },
    { "cap", Dpx_cap, METH_O,
      "cap(feature) -> (answer, why): whether VPixx documents FEAT_* for this model and firmware: 'yes', 'no' or "
      "'try' (the read back decides)." },
    { "caps", Dpx_caps, METH_NOARGS, "caps() -> dict: cap() of every feature, by its lower-case name." },
    { "map", Dpx_map, METH_O, "map(device_ns) -> float | None: the ysp_rt time of a device time; None before the fit has a map." },
    { "map_ns", Dpx_map_ns, METH_O, "map_ns(device_ns) -> int | None: the same, exact ns." },
    { "stats", Dpx_stats, METH_NOARGS,
      "stats() -> dict: polls, events, outputs, marks, round trips by kind (count, total, max seconds), the "
      "update round-trip histogram (10 us bins), the fit, the reader's CPU time, the event ring." },
    { "source", Dpx_source, METH_NOARGS, "source() -> dict: the DIN events' source entry (tier UNKNOWN: no loopback)." },
    { "records", (PyCFunction)(void (*)(void))Dpx_records, METH_VARARGS | METH_KEYWORDS,
      "records(max=0) -> list[dict]: the instance's records since the last call: state, gap, text, out, ident, "
      "config, mark (an output's device time and its map), and the fit's clock, fit and loss." },
    { NULL }
};

static PyType_Slot Dpx_slots[] = {
    { Py_tp_init, (void*)Dpx_init },
    { Py_tp_new, (void*)PyType_GenericNew },
    { Py_tp_dealloc, (void*)Dpx_dealloc },
    { Py_tp_methods, Dpx_methods },
    { Py_tp_getset, Dpx_getset },
    { Py_tp_doc, (void*)
      "Dpx(role, *, key='dpx:', device=1, lib=None, box_bits=None, sync_bits=None, active_low=None, "
      "debounce=False, no_din=False, poll=None, retry=None, stall=None, din_base=None, din_bytes=None, "
      "dout_base=None, no_elevate=False, queue=1024, records=4096)\n\n"
      "One VPixx system on the ysp_rt clock (ysp/dpx.h). lib: None finds libdpx ($YSP_DPX_PATH, then the VPixx "
      "Software Tools install), a str is its path, '@sim' or a Sim is the simulated system. Without box_bits, "
      "sync_bits and active_low the DIN bits are a RESPONSEPixx's (0x1F, active low). Times are seconds. Raises "
      "Error with the reason when no device answers." },
    { 0, NULL }
};

static PyType_Spec Dpx_spec = { "ysp.dpx.Dpx", sizeof(DpxObject), 0, Py_TPFLAGS_DEFAULT, Dpx_slots };

/* ---- Sim: the simulated system (tests/adapt/dpx_fake.h) -------------------------- */

typedef struct { PyObject_HEAD } SimObject;

static int dp_sim_free(void) {
    if (g_owner[1]) {
        char msg[160];
        snprintf(msg, sizeof msg, "ysp_dpx: the Dpx '%.31s' is open on the simulated system: close it first",
                 g_owner[1]->role);
        dp_fail(DpError, YDPX_ERR_STATE, msg);
        return -1;
    }
    return 0;
}

static int Sim_init(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "ppm", "write", "read", "jitter", "period", "models", "firmware", "serial",
                          "accept_pixel", "accept_vid", NULL };
    ydb_sim_opts o;
    PyObject *w_o = NULL, *r_o = NULL, *j_o = NULL, *p_o = NULL, *m_o = NULL, *fw_o = NULL, *ap_o = NULL, *av_o = NULL;
    const char* serial = NULL;
    double ppm = 0.0;
    (void)self;
    memset(&o, 0, sizeof o);
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|$dOOOOOOzOO", kw, &ppm, &w_o, &r_o, &j_o, &p_o, &m_o, &fw_o,
                                     &serial, &ap_o, &av_o))
        return -1;
    if (!(ppm > -1000 && ppm < 1000)) { PyErr_SetString(PyExc_ValueError, "ppm: -1000 to 1000"); return -1; }
    o.ppm = ppm;
    if ((w_o && w_o != Py_None && dp_seconds(w_o, "write", 0, &o.write_ns) < 0) ||
        (r_o && r_o != Py_None && dp_seconds(r_o, "read", 0, &o.read_ns) < 0) ||
        (j_o && j_o != Py_None && dp_seconds(j_o, "jitter", 0, &o.jitter_ns) < 0) ||
        (p_o && p_o != Py_None && dp_seconds(p_o, "period", DP_S_POS, &o.period_ns) < 0))
        return -1;
    if (o.write_ns > YRT_MS(100) || o.read_ns > YRT_MS(100) || o.jitter_ns > YRT_MS(100)) {
        PyErr_SetString(PyExc_ValueError, "write, read, jitter: at most 0.1 s");
        return -1;
    }
    /* the fake adds k * period to its boot time; a video frame is far below 1 s */
    if (p_o && p_o != Py_None && (o.period_ns <= 0 || o.period_ns > YRT_S(1))) {
        PyErr_SetString(PyExc_ValueError, "period: more than 0, at most 1 s");
        return -1;
    }
    if (m_o && m_o != Py_None) {
        PyObject* it = PyObject_GetIter(m_o);
        PyObject* x;
        if (!it) return -1;
        while ((x = PyIter_Next(it))) {
            int m;
            int rc = dp_enum(x, ydb_model_names, "models", &m);
            Py_DECREF(x);
            if (rc < 0) { Py_DECREF(it); return -1; }
            if (m < 1 || m > 8) { Py_DECREF(it); PyErr_SetString(PyExc_ValueError, "models: MODEL_* values"); return -1; }
            o.models |= 1u << m;
        }
        Py_DECREF(it);
        if (PyErr_Occurred()) return -1;
        if (!o.models) { PyErr_SetString(PyExc_ValueError, "models: at least one"); return -1; }
    }
    if (fw_o && fw_o != Py_None) {
        PyObject *k, *v;
        Py_ssize_t pos = 0;
        if (!PyDict_Check(fw_o)) { PyErr_SetString(PyExc_TypeError, "firmware: a dict, model -> revision"); return -1; }
        while (PyDict_Next(fw_o, &pos, &k, &v)) {
            int m;
            uint32_t rev;
            if (dp_enum(k, ydb_model_names, "firmware", &m) < 0 || dp_u32(v, "firmware revision", 0xFFFFu, &rev) < 0)
                return -1;
            if (m < 1 || m > 8) { PyErr_SetString(PyExc_ValueError, "firmware: MODEL_* keys"); return -1; }
            o.fw[m] = rev;
        }
    }
    if (serial) {
        if (strlen(serial) >= sizeof o.serial) { PyErr_SetString(PyExc_ValueError, "serial: at most 63 bytes"); return -1; }
        snprintf(o.serial, sizeof o.serial, "%s", serial);
    }
    if (ap_o && ap_o != Py_None) {
        if (dp_u32(ap_o, "accept_pixel", 7u, &o.accept_pixel) < 0) return -1;
        o.set_accept_pixel = 1;
    }
    if (av_o && av_o != Py_None) {
        if (dp_u32(av_o, "accept_vid", 0xFFFFFFFFu, &o.accept_vid) < 0) return -1;
        o.set_accept_vid = 1;
    }
    if (dp_sim_free() < 0) return -1;
    if (!ydb_sim_ready()) { dp_fail(DpError, YDPX_ERR_ARG, ydpx_lib_error(&ydb_sim_lib)); return -1; }
    ydb_sim_reset(&o);
    return 0;
}

static PyObject* Sim_din(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "datum", "t", NULL };
    PyObject *d_o, *t_o = NULL;
    uint32_t datum;
    int64_t t;
    (void)self;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|O", kw, &d_o, &t_o)) return NULL;
    if (dp_u32(d_o, "datum", 0xFFFFFFu, &datum) < 0) return NULL;
    if (t_o && t_o != Py_None) { if (dp_seconds(t_o, "t", 0, &t) < 0) return NULL; }
    else t = yrt_now_ns();
    Py_BEGIN_ALLOW_THREADS
    ydb_sim_lock();
    ydpxfake_din_at(t, datum);
    ydb_sim_unlock();
    Py_END_ALLOW_THREADS
    Py_RETURN_NONE;
}

static PyObject* dp_sim_flag(int which, int v) {
    ydpxfake* f = ydpxfake_ctl();
    Py_BEGIN_ALLOW_THREADS
    ydb_sim_lock();
    if (which == 0) f->present = v;
    else if (which == 1) f->server = v;
    else {
        if (v && !f->frozen) f->frozen_ns = ydpxfake_device_ns(yrt_now_ns());
        f->frozen = v;
    }
    ydb_sim_unlock();
    Py_END_ALLOW_THREADS
    Py_RETURN_NONE;
}

static PyObject* Sim_unplug(PyObject* self, PyObject* Py_UNUSED(a)) { (void)self; return dp_sim_flag(0, 0); }
static PyObject* Sim_replug(PyObject* self, PyObject* Py_UNUSED(a)) { (void)self; return dp_sim_flag(0, 1); }

static PyObject* Sim_accept(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "pixel", "vid", NULL };
    PyObject *p_o = NULL, *v_o = NULL;
    uint32_t p = 0, v = 0;
    ydpxfake* f = ydpxfake_ctl();
    (void)self;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|OO", kw, &p_o, &v_o)) return NULL;
    if (dp_opt_u32(p_o, "pixel", 7u, &p) < 0 || dp_opt_u32(v_o, "vid", 0xFFFFFFFFu, &v) < 0) return NULL;
    ydb_sim_lock();
    if (p_o && p_o != Py_None) f->accept_pixel = p;
    if (v_o && v_o != Py_None) f->accept_vid = v;
    ydb_sim_unlock();
    Py_RETURN_NONE;
}

static PyObject* Sim_dout(PyObject* self, PyObject* Py_UNUSED(a)) {
    ydpxfake* f = ydpxfake_ctl();
    ydpxfake_edge e[YDPXFAKE_DOUT_LOG];
    int n, i;
    PyObject* out;
    (void)self;
    ydb_sim_lock();
    n = f->n_dout;
    memcpy(e, f->dout, (size_t)n * sizeof e[0]);
    ydb_sim_unlock();
    out = PyList_New(n);
    for (i = 0; out && i < n; i++) {
        int64_t h = ydpxfake_host_of(e[i].device_ns);
        PyObject* d = Py_BuildValue("{s:K,s:N,s:L,s:I,s:O}", "device_ns", (unsigned long long)e[i].device_ns,
                                    "t", dp_s(h), "t_ns", (long long)h, "value", e[i].value,
                                    "scheduled", e[i].sched ? Py_True : Py_False);
        if (!d) { Py_CLEAR(out); break; }
        PyList_SetItem(out, i, d);
    }
    return out;
}

/* Copies under the lock into locals: the fake is 16 MB (its RAM), too big
 * for a stack copy, and building Python objects under the lib lock could run
 * a Dpx's dealloc, which takes that lock. */
static PyObject* Sim_registers(PyObject* self, PyObject* Py_UNUSED(a)) {
    ydpxfake* f = ydpxfake_ctl();
    long long v[23];
    (void)self;
    ydb_sim_lock();
    v[0] = f->d_dout_value; v[1] = f->din_value; v[2] = f->d_pixel; v[3] = f->d_psync_line;
    v[4] = f->d_psync_single; v[5] = f->d_psync_blank; v[6] = f->d_vid; v[7] = f->d_seq; v[8] = f->d_rear;
    v[9] = f->d_ceiling; v[10] = f->din_log_events; v[11] = f->d_din_dir; v[12] = f->d_din_out;
    v[13] = f->din_debounce; v[14] = f->open; v[15] = f->present; v[16] = f->server; v[17] = f->din_base;
    v[18] = f->din_size; v[19] = f->frozen; v[20] = f->not_ready; v[21] = f->busy_until > yrt_now_ns();
    v[22] = f->clut_writes;
    ydb_sim_unlock();
    return Py_BuildValue("{s:L,s:L,s:L,s:L,s:N,s:N,s:L,s:L,s:N,s:N,s:N,s:L,s:L,s:N,s:L,s:N,s:N,s:L,s:L,s:N,s:N,s:N,s:L}",
                         "dout", v[0], "din", v[1], "pixel", v[2], "psync_line", v[3],
                         "psync_single", PyBool_FromLong(v[4] != 0), "psync_blank", PyBool_FromLong(v[5] != 0),
                         "vid", v[6], "seq", v[7], "rear", PyBool_FromLong(v[8] != 0),
                         "ceiling", PyBool_FromLong(v[9] != 0), "din_log", PyBool_FromLong(v[10] != 0),
                         "din_dir", v[11], "din_out", v[12], "debounce", PyBool_FromLong(v[13] != 0), "open", v[14],
                         "present", PyBool_FromLong(v[15] != 0), "server", PyBool_FromLong(v[16] != 0),
                         "din_base", v[17], "din_bytes", v[18], "frozen", PyBool_FromLong(v[19] != 0),
                         "not_ready", PyBool_FromLong(v[20] != 0), "busy", PyBool_FromLong(v[21] != 0),
                         "clut_writes", v[22]);
}

static PyObject* Sim_counts(PyObject* self, PyObject* Py_UNUSED(a)) {
    ydpxfake* f = ydpxfake_ctl();
    long long v[13];
    (void)self;
    ydb_sim_lock();
    v[0] = (long long)f->rt_update; v[1] = (long long)f->rt_write; v[2] = (long long)f->rt_vsync;
    v[3] = (long long)f->rt_read; v[4] = (long long)f->rt_wram; v[5] = (long long)f->rt_open;
    v[6] = (long long)f->rt_clut; v[7] = (long long)f->opens; v[8] = (long long)f->closes;
    v[9] = (long long)f->calls; v[10] = f->select_errors; v[11] = f->serial_oob; v[12] = f->overlaps;
    ydb_sim_unlock();
    return Py_BuildValue("{s:L,s:L,s:L,s:L,s:L,s:L,s:L,s:L,s:L,s:L,s:L,s:L,s:L}",
                         "update", v[0], "write", v[1], "vsync", v[2], "read", v[3], "ram", v[4], "open", v[5],
                         "clut", v[6], "opens", v[7], "closes", v[8], "calls", v[9], "select_errors", v[10],
                         "serial_oob", v[11], "overlaps", v[12]);
}

static PyObject* Sim_clut(PyObject* self, PyObject* Py_UNUSED(a)) {
    uint16_t c[768];
    PyObject* out;
    int i;
    (void)self;
    ydb_sim_lock();
    memcpy(c, ydpxfake_ctl()->clut, sizeof c);
    ydb_sim_unlock();
    out = PyList_New(768);
    for (i = 0; out && i < 768; i++) {
        PyObject* v = PyLong_FromLong(c[i]);
        if (!v) { Py_CLEAR(out); break; }
        PyList_SetItem(out, i, v);
    }
    return out;
}

static PyObject* Sim_device_ns(PyObject* self, PyObject* args) {
    PyObject* t_o = NULL;
    int64_t t;
    uint64_t dn;
    (void)self;
    if (!PyArg_ParseTuple(args, "|O", &t_o)) return NULL;
    if (t_o && t_o != Py_None) { if (dp_seconds(t_o, "t", 0, &t) < 0) return NULL; }
    else t = yrt_now_ns();
    ydb_sim_lock();
    dn = ydpxfake_device_ns(t);
    ydb_sim_unlock();
    return PyLong_FromUnsignedLongLong((unsigned long long)dn);
}

static PyObject* Sim_get_flag(int which) {
    ydpxfake* f = ydpxfake_ctl();
    int v;
    ydb_sim_lock();
    v = which == 0 ? f->present : which == 1 ? f->server : f->frozen;
    ydb_sim_unlock();
    return PyBool_FromLong(v);
}
static PyObject* Sim_get_present(PyObject* self, void* c) { (void)self; (void)c; return Sim_get_flag(0); }
static PyObject* Sim_get_server(PyObject* self, void* c) { (void)self; (void)c; return Sim_get_flag(1); }
static PyObject* Sim_get_frozen(PyObject* self, void* c) { (void)self; (void)c; return Sim_get_flag(2); }
static int dp_sim_set(PyObject* v, int which) {
    int b = PyObject_IsTrue(v);
    PyObject* r;
    if (b < 0) return -1;
    r = dp_sim_flag(which, b);
    Py_XDECREF(r);
    return r ? 0 : -1;
}
static int Sim_set_server(PyObject* self, PyObject* v, void* c) {
    (void)self; (void)c;
    if (!v) { PyErr_SetString(PyExc_AttributeError, "server cannot be deleted"); return -1; }
    return dp_sim_set(v, 1);
}
static int Sim_set_frozen(PyObject* self, PyObject* v, void* c) {
    (void)self; (void)c;
    if (!v) { PyErr_SetString(PyExc_AttributeError, "frozen cannot be deleted"); return -1; }
    return dp_sim_set(v, 2);
}

static PyGetSetDef Sim_getset[] = {
    { "present", Sim_get_present, NULL, "The device is plugged in (unplug(), replug()).", NULL },
    { "server", Sim_get_server, Sim_set_server, "The device server runs; False: an open fails as with no server.", NULL },
    { "frozen", Sim_get_frozen, Sim_set_frozen, "The device clock stands still (the instance goes LOST after stall).", NULL },
    { NULL }
};

static PyMethodDef Sim_methods[] = {
    { "din", (PyCFunction)(void (*)(void))Sim_din, METH_VARARGS | METH_KEYWORDS,
      "din(datum, t=None): DIN 23:0 become datum at t (seconds on now(); None: now); with the log on, a record "
      "with the device time goes to the DIN ring. A RESPONSEPixx button is active low: datum 0xFFFE presses "
      "button 1." },
    { "unplug", Sim_unplug, METH_NOARGS, "unplug(): the device leaves; round trips fail." },
    { "replug", Sim_replug, METH_NOARGS, "replug(): the device comes back (its clock and registers kept)." },
    { "accept", (PyCFunction)(void (*)(void))Sim_accept, METH_VARARGS | METH_KEYWORDS,
      "accept(pixel=None, vid=None): what the device takes from now on: pixel bits (1 RGB, 2 GB, 4 B), video modes "
      "(1 << mode); a value it does not take reads back as the old one." },
    { "dout", Sim_dout, METH_NOARGS,
      "dout() -> list[dict]: every DOUT edge the device made: device_ns, t (the true ysp_rt time), value, scheduled." },
    { "registers", Sim_registers, METH_NOARGS, "registers() -> dict: the device's registers now." },
    { "counts", Sim_counts, METH_NOARGS, "counts() -> dict: round trips by kind, opens, calls, select errors." },
    { "clut", Sim_clut, METH_NOARGS, "clut() -> list[int]: the 768 CLUT values the device holds." },
    { "device_ns", Sim_device_ns, METH_VARARGS, "device_ns(t=None) -> int: the device clock at t (seconds; None: now)." },
    { NULL }
};

static PyType_Slot Sim_slots[] = {
    { Py_tp_init, (void*)Sim_init },
    { Py_tp_new, (void*)PyType_GenericNew },
    { Py_tp_methods, Sim_methods },
    { Py_tp_getset, Sim_getset },
    { Py_tp_doc, (void*)
      "Sim(*, ppm=0.0, write=0.0, read=0.0, jitter=0.0, period=None, models=None, firmware=None, serial=None, "
      "accept_pixel=None, accept_vid=None)\n\n"
      "The simulated VPixx system of tests/adapt/dpx_fake.h on the real clock: a DATAPixx3 (rev 30, serial "
      "DP3-123456) with a PROPixx controller (rev 50), a PROPixx (rev 60) and a TRACKPixx (rev 20), every value "
      "taken. There is one per process, as there is one libdpx: making a Sim resets it (refused while a Dpx is "
      "open on it). Open a Dpx on it with Dpx(role, lib=sim) or lib='@sim'. write, read and jitter are the legs "
      "of each round trip in seconds (at most 0.1 s); period is the video frame (1/120 s, at most 1 s)." },
    { 0, NULL }
};

static PyType_Spec Sim_spec = { "ysp.dpx.Sim", sizeof(SimObject), 0, Py_TPFLAGS_DEFAULT, Sim_slots };

/* ---- pure functions: sub-frames and encodings ----------------------------------- */

static PyObject* mod_subframes(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "prog", "w", "h", "period", "period_ns", "rear", "ceiling", NULL };
    PyObject *p_o, *per_o = NULL, *perns_o = NULL;
    int prog, w, h, rear = 0, ceiling = 0, rc, k;
    int64_t period = 0;
    ydpx_subframes sf;
    PyObject *list, *out;
    char msg[200];
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "Oii|O$Opp", kw, &p_o, &w, &h, &per_o, &perns_o, &rear, &ceiling))
        return NULL;
    if (dp_enum(p_o, ydb_seq_names, "program", &prog) < 0) return NULL;
    if ((per_o && per_o != Py_None) == (perns_o && perns_o != Py_None)) {
        PyErr_SetString(PyExc_TypeError, "subframes: give period (seconds) or period_ns (int), the measured frame period");
        return NULL;
    }
    if (per_o && per_o != Py_None) {
        if (dp_seconds(per_o, "period", DP_S_POS, &period) < 0) return NULL;
    } else {
        long long v = PyLong_AsLongLong(perns_o);
        if (v == -1 && PyErr_Occurred()) return NULL;
        period = (int64_t)v;
    }
    rc = ydpx_subframes_get(prog, w, h, period, (rear ? YDPX_ORIENT_REAR : 0u) | (ceiling ? YDPX_ORIENT_CEILING : 0u), &sf);
    if (rc < 0) {
        if (rc == YDPX_ERR_UNSUPPORTED)
            snprintf(msg, sizeof msg, "ysp_dpx: subframes: VPixx does not document the layout of %s", ydpx_seq_name(prog));
        else
            snprintf(msg, sizeof msg, "ysp_dpx: subframes: a size > 0, a period of 1 ns to INT64_MAX / 13 ns, and even "
                     "w and h for a quadrant program");
        return dp_fail(DpError, rc, msg);
    }
    list = PyList_New(sf.n);
    for (k = 0; list && k < sf.n; k++) {
        const ydpx_subframe* s = &sf.s[k];
        PyObject* o;
        PyObject *on = s->onset_ns < 0 ? (Py_INCREF(Py_None), Py_None) : dp_s(s->onset_ns);
        PyObject *onn = s->onset_ns < 0 ? (Py_INCREF(Py_None), Py_None) : PyLong_FromLongLong((long long)s->onset_ns);
        PyObject *du = s->dur_ns < 0 ? (Py_INCREF(Py_None), Py_None) : dp_s(s->dur_ns);
        PyObject *dun = s->dur_ns < 0 ? (Py_INCREF(Py_None), Py_None) : PyLong_FromLongLong((long long)s->dur_ns);
        o = Py_BuildValue("{s:i,s:i,s:i,s:i,s:i,s:i,s:i,s:N,s:N,s:N,s:N}", "index", k, "x", s->x, "y", s->y, "w", s->w,
                          "h", s->h, "channel", s->channel, "view", s->view, "onset", on, "onset_ns", onn, "dur", du,
                          "dur_ns", dun);
        if (!o) { Py_CLEAR(list); break; }
        PyList_SetItem(list, k, o);
    }
    if (!list) return NULL;
    out = Py_BuildValue("{s:i,s:s,s:i,s:i,s:i,s:N,s:L,s:N,s:L,s:I,s:N}", "prog", sf.prog, "name", ydpx_seq_name(sf.prog),
                        "n", sf.n, "in_w", sf.in_w, "in_h", sf.in_h, "period", dp_s(sf.period_ns),
                        "period_ns", (long long)sf.period_ns, "latency", dp_s(sf.latency_ns),
                        "latency_ns", (long long)sf.latency_ns, "flags", sf.flags, "subframes", list);
    return out;
}

/* A buffer's facts through a memoryview (the Limited API before 3.11 has no
 * PyObject_GetBuffer): format letter, ndim, shape. The data come as a C-order
 * bytes copy (tobytes). */
typedef struct dp_buf {
    PyObject*  bytes;
    const char* p;
    Py_ssize_t nbytes;
    char       fmt;
    int        ndim;
    Py_ssize_t shape[8];
} dp_buf;

static int dp_buf_get(PyObject* o, const char* what, dp_buf* b) {
    PyObject *mv, *f = NULL, *fb = NULL, *nd = NULL, *sh = NULL;
    const char* fs;
    Py_ssize_t i;
    memset(b, 0, sizeof *b);
    mv = PyMemoryView_FromObject(o);
    if (!mv) {
        PyErr_Clear();
        PyErr_Format(PyExc_TypeError, "%s: a buffer (a NumPy array, array.array, memoryview)", what);
        return -1;
    }
    f = PyObject_GetAttrString(mv, "format");
    nd = PyObject_GetAttrString(mv, "ndim");
    sh = PyObject_GetAttrString(mv, "shape");
    fb = f ? PyUnicode_AsUTF8String(f) : NULL;
    if (!fb || !nd || !sh) goto fail;
    fs = PyBytes_AsString(fb);
    if (fs[0] == '@' || fs[0] == '=' || fs[0] == '<') fs++;
    if (!fs[0] || fs[1]) { PyErr_Format(PyExc_TypeError, "%s: format '%s' is not one number type", what, fs); goto fail; }
    b->fmt = fs[0];
    b->ndim = (int)PyLong_AsLong(nd);
    if (b->ndim < 1 || b->ndim > 8) { PyErr_Format(PyExc_ValueError, "%s: 1 to 8 dimensions", what); goto fail; }
    for (i = 0; i < b->ndim; i++) b->shape[i] = PyLong_AsSsize_t(PyTuple_GetItem(sh, i));
    if (PyErr_Occurred()) goto fail;
    b->bytes = PyBytes_FromObject(mv);
    if (!b->bytes) goto fail;
    b->p = PyBytes_AsString(b->bytes);
    b->nbytes = PyBytes_Size(b->bytes);
    Py_DECREF(f); Py_DECREF(fb); Py_DECREF(nd); Py_DECREF(sh); Py_DECREF(mv);
    return 0;
fail:
    Py_XDECREF(f); Py_XDECREF(fb); Py_XDECREF(nd); Py_XDECREF(sh); Py_DECREF(mv);
    return -1;
}

/* 16-bit values from a buffer: uint16 as they are; float32 and float64
 * as 0..1 through ydpx_u16_from_unit() (Psychtoolbox's rounding). A
 * PyMem block of n values, or NULL with an exception. *own says whether
 * the caller frees it (else it points into b->bytes). */
static const uint16_t* dp_u16s(dp_buf* b, const char* what, Py_ssize_t* n, uint16_t** own) {
    Py_ssize_t i;
    *own = NULL;
    if (b->fmt == 'H') { *n = b->nbytes / 2; return (const uint16_t*)(const void*)b->p; }
    if (b->fmt == 'f' || b->fmt == 'd') {
        int dbl = b->fmt == 'd';
        *n = b->nbytes / (dbl ? 8 : 4);
        *own = (uint16_t*)PyMem_Malloc((size_t)(*n ? *n : 1) * 2);
        if (!*own) { PyErr_NoMemory(); return NULL; }
        for (i = 0; i < *n; i++) {
            double x;
            if (dbl) memcpy(&x, b->p + 8 * i, 8);
            else { float y; memcpy(&y, b->p + 4 * i, 4); x = y; }
            (*own)[i] = ydpx_u16_from_unit(x);
        }
        return *own;
    }
    PyErr_Format(PyExc_TypeError, "%s: uint16 values, or float32/float64 in 0..1 (format '%c')", what, b->fmt);
    return NULL;
}

/* The output: a caller's bytearray of exactly n bytes, or a new one. */
static unsigned char* dp_out_bytes(PyObject* out_o, Py_ssize_t n, PyObject** out) {
    if (out_o && out_o != Py_None) {
        if (!PyByteArray_Check(out_o)) { PyErr_SetString(PyExc_TypeError, "out: a bytearray"); return NULL; }
        if (PyByteArray_Size(out_o) != n) {
            PyErr_Format(PyExc_ValueError, "out: a bytearray of %zd bytes", n);
            return NULL;
        }
        Py_INCREF(out_o);
        *out = out_o;
    } else {
        *out = PyByteArray_FromStringAndSize(NULL, n ? n : 1);
        if (!*out) return NULL;
        if (!n && PyByteArray_Resize(*out, 0) < 0) { Py_CLEAR(*out); return NULL; }
    }
    return (unsigned char*)PyByteArray_AsString(*out);
}

/* A memoryview of fmt over obj with shape. Steals obj. */
static PyObject* dp_view(PyObject* obj, const char* fmt, const Py_ssize_t* shape, int ndim) {
    PyObject *mv, *sh, *r;
    int i;
    mv = PyMemoryView_FromObject(obj);
    Py_DECREF(obj);
    if (!mv) return NULL;
    for (i = 0; i < ndim; i++)
        if (shape[i] == 0) {   /* memoryview.cast refuses a 0 in the shape: a flat empty view */
            if (fmt[0] == 'B') return mv;
            r = PyObject_CallMethod(mv, "cast", "s", fmt);
            Py_DECREF(mv);
            return r;
        }
    sh = PyTuple_New(ndim);
    for (i = 0; sh && i < ndim; i++) PyTuple_SetItem(sh, i, PyLong_FromSsize_t(shape[i]));
    r = sh ? PyObject_CallMethod(mv, "cast", "sO", fmt, sh) : NULL;
    Py_XDECREF(sh);
    Py_DECREF(mv);
    return r;
}

static PyObject* mod_m16_encode(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "values", "overlay", "out", NULL };
    PyObject *v_o, *ov_o = NULL, *out_o = NULL, *out = NULL;
    dp_buf vb, ob;
    const uint16_t* v;
    uint16_t* own = NULL;
    const uint8_t* ov = NULL;
    unsigned char* dst;
    Py_ssize_t n, shape[9];
    int i, mine;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|O$O", kw, &v_o, &ov_o, &out_o)) return NULL;
    memset(&ob, 0, sizeof ob);
    if (dp_buf_get(v_o, "values", &vb) < 0) return NULL;
    v = dp_u16s(&vb, "values", &n, &own);
    if (!v) goto fail;
    if (ov_o && ov_o != Py_None) {
        if (dp_buf_get(ov_o, "overlay", &ob) < 0) goto fail;
        if (ob.fmt != 'B' || ob.nbytes != n) {
            PyErr_Format(PyExc_ValueError, "overlay: %zd uint8 values, one per value", n);
            goto fail;
        }
        ov = (const uint8_t*)ob.p;
    }
    mine = !(out_o && out_o != Py_None);
    dst = dp_out_bytes(out_o, 3 * n, &out);
    if (!dst) goto fail;
    if (mine) {   /* a buffer nobody else sees yet: encode without the GIL */
        Py_BEGIN_ALLOW_THREADS
        ydpx_m16_encode(v, (size_t)n, ov, dst);
        Py_END_ALLOW_THREADS
    } else {
        ydpx_m16_encode(v, (size_t)n, ov, dst);
    }
    for (i = 0; i < vb.ndim; i++) shape[i] = vb.shape[i];
    shape[vb.ndim] = 3;
    PyMem_Free(own);
    Py_DECREF(vb.bytes);
    Py_XDECREF(ob.bytes);
    return dp_view(out, "B", shape, vb.ndim + 1);
fail:
    PyMem_Free(own);
    Py_XDECREF(vb.bytes);
    Py_XDECREF(ob.bytes);
    Py_XDECREF(out);
    return NULL;
}

static PyObject* mod_m16_decode(PyObject* m, PyObject* arg) {
    dp_buf b;
    PyObject *vals, *ov;
    Py_ssize_t n, shape[8];
    int i, nd;
    (void)m;
    if (dp_buf_get(arg, "rgb", &b) < 0) return NULL;
    if (b.fmt != 'B' || b.nbytes % 3 || (b.ndim > 1 && b.shape[b.ndim - 1] != 3)) {
        Py_DECREF(b.bytes);
        PyErr_SetString(PyExc_ValueError, "rgb: uint8 pixels of 3 bytes (shape (..., 3))");
        return NULL;
    }
    n = b.nbytes / 3;
    vals = PyByteArray_FromStringAndSize(NULL, n ? 2 * n : 1);
    ov = PyByteArray_FromStringAndSize(NULL, n ? n : 1);
    if (!vals || !ov) { Py_XDECREF(vals); Py_XDECREF(ov); Py_DECREF(b.bytes); return NULL; }
    ydpx_m16_decode((const uint8_t*)b.p, (size_t)n, (uint16_t*)(void*)PyByteArray_AsString(vals),
                    (uint8_t*)PyByteArray_AsString(ov));
    if (b.ndim > 1) { nd = b.ndim - 1; for (i = 0; i < nd; i++) shape[i] = b.shape[i]; }
    else { nd = 1; shape[0] = n; }
    Py_DECREF(b.bytes);
    if (!n) { PyByteArray_Resize(vals, 0); PyByteArray_Resize(ov, 0); }
    vals = dp_view(vals, "H", shape, nd);
    ov = vals ? dp_view(ov, "B", shape, nd) : (Py_DECREF(ov), (PyObject*)NULL);
    if (!vals || !ov) { Py_XDECREF(vals); Py_XDECREF(ov); return NULL; }
    return Py_BuildValue("(NN)", vals, ov);
}

static PyObject* mod_c48_encode(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "rgb16", "out", NULL };
    PyObject *v_o, *out_o = NULL, *out = NULL;
    dp_buf b;
    const uint16_t* v;
    uint16_t* own = NULL;
    unsigned char* dst;
    Py_ssize_t n, colors, shape[8];
    int i, nd, mine;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "O|$O", kw, &v_o, &out_o)) return NULL;
    if (dp_buf_get(v_o, "rgb16", &b) < 0) return NULL;
    v = dp_u16s(&b, "rgb16", &n, &own);
    if (!v) goto fail;
    if (n % 3 || (b.ndim > 1 && b.shape[b.ndim - 1] != 3)) {
        PyErr_SetString(PyExc_ValueError, "rgb16: colors of 3 values (shape (..., w, 3))");
        goto fail;
    }
    colors = n / 3;
    mine = !(out_o && out_o != Py_None);
    dst = dp_out_bytes(out_o, 6 * colors, &out);
    if (!dst) goto fail;
    if (mine) {
        Py_BEGIN_ALLOW_THREADS
        ydpx_c48_encode(v, (size_t)colors, dst);
        Py_END_ALLOW_THREADS
    } else {
        ydpx_c48_encode(v, (size_t)colors, dst);
    }
    /* (..., w, 3) -> (..., 2w, 3); flat (3n,) -> (2n, 3) */
    if (b.ndim >= 2) {
        nd = b.ndim;
        for (i = 0; i < nd; i++) shape[i] = b.shape[i];
        shape[nd - 2] *= 2;
    } else { nd = 2; shape[0] = 2 * colors; shape[1] = 3; }
    PyMem_Free(own);
    Py_DECREF(b.bytes);
    return dp_view(out, "B", shape, nd);
fail:
    PyMem_Free(own);
    Py_XDECREF(b.bytes);
    Py_XDECREF(out);
    return NULL;
}

static PyObject* mod_c48_decode(PyObject* m, PyObject* arg) {
    dp_buf b;
    PyObject* vals;
    Py_ssize_t colors, shape[8];
    int i, nd;
    (void)m;
    if (dp_buf_get(arg, "rgb", &b) < 0) return NULL;
    if (b.fmt != 'B' || b.nbytes % 6 || (b.ndim > 1 && b.shape[b.ndim - 1] != 3) ||
        (b.ndim > 2 && b.shape[b.ndim - 2] % 2)) {
        Py_DECREF(b.bytes);
        PyErr_SetString(PyExc_ValueError, "rgb: uint8 pixel pairs of 3 bytes each (shape (..., 2w, 3))");
        return NULL;
    }
    colors = b.nbytes / 6;
    vals = PyByteArray_FromStringAndSize(NULL, colors ? 6 * colors : 1);
    if (!vals) { Py_DECREF(b.bytes); return NULL; }
    ydpx_c48_decode((const uint8_t*)b.p, (size_t)colors, (uint16_t*)(void*)PyByteArray_AsString(vals));
    if (b.ndim >= 2) {
        nd = b.ndim;
        for (i = 0; i < nd; i++) shape[i] = b.shape[i];
        shape[nd - 2] /= 2;
    } else { nd = 2; shape[0] = colors; shape[1] = 3; }
    Py_DECREF(b.bytes);
    if (!colors) PyByteArray_Resize(vals, 0);
    return dp_view(vals, "H", shape, nd);
}

static PyObject* mod_u16_from_unit(PyObject* m, PyObject* arg) {
    double x = PyFloat_AsDouble(arg);
    (void)m;
    if (x == -1.0 && PyErr_Occurred()) return NULL;
    return PyLong_FromLong(ydpx_u16_from_unit(x));
}

/* ---- module functions ---------------------------------------------------------------- */

static PyObject* mod_now(PyObject* m, PyObject* Py_UNUSED(a)) {
    (void)m;
    return PyFloat_FromDouble((double)yrt_now_ns() / 1e9);
}

static PyObject* mod_devices(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "lib", NULL };
    PyObject *lib_o = NULL, *list;
    ydpx_ident ids[8];
    ydpx_lib* L;
    char err[160];
    int n, i, is_sim;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|O", kw, &lib_o)) return NULL;
    L = dp_lib(lib_o, &is_sim);
    if (!L) return NULL;
    if (g_owner[is_sim]) {
        snprintf(err, sizeof err, "ysp_dpx: devices(): the Dpx '%.31s' is open on this libdpx; use its identity()",
                 g_owner[is_sim]->role);
        return dp_fail(DpError, YDPX_ERR_STATE, err);
    }
    Py_BEGIN_ALLOW_THREADS
    n = ydpx_list(L, ids, 8, err);
    Py_END_ALLOW_THREADS
    if (n < 0) return dp_fail(DpError, n, err);
    list = PyList_New(n);
    for (i = 0; list && i < n; i++) {
        PyObject* d = dp_ident_dict(&ids[i]);
        if (!d) { Py_CLEAR(list); break; }
        PyList_SetItem(list, i, d);
    }
    return list;
}

static PyObject* mod_lib_info(PyObject* m, PyObject* Py_UNUSED(a)) {
    PyObject *missing, *out;
    int i;
    (void)m;
    missing = PyList_New(0);
    if (!missing) return NULL;
    if (g_real.ready)
        for (i = 0; ydb_feat_names[i].name; i++)
            if (g_real.missing & (unsigned)ydb_feat_names[i].value) {
                PyObject* s = PyUnicode_FromString(ydb_feat_names[i].name);
                if (!s || PyList_Append(missing, s) < 0) { Py_XDECREF(s); Py_DECREF(missing); return NULL; }
                Py_DECREF(s);
            }
    out = Py_BuildValue("{s:O,s:s,s:O,s:N,s:O,s:O}", "loaded", g_real.ready ? Py_True : Py_False,
                        "path", g_real.ready ? g_real.path : "", "shared", g_real_shared ? Py_True : Py_False,
                        "missing", missing, "open", g_owner[0] ? Py_True : Py_False,
                        "sim_open", g_owner[1] ? Py_True : Py_False);
    return out;
}

static PyObject* mod_cap(PyObject* m, PyObject* args) {
    PyObject *id_o, *f_o;
    ydpx_ident id;
    unsigned feat;
    (void)m;
    if (!PyArg_ParseTuple(args, "OO", &id_o, &f_o)) return NULL;
    if (dp_ident_from(id_o, &id) < 0 || dp_feat(f_o, &feat) < 0) return NULL;
    return dp_cap_tuple(&id, feat);
}

static PyObject* mod_caps(PyObject* m, PyObject* arg) {
    ydpx_ident id;
    (void)m;
    if (dp_ident_from(arg, &id) < 0) return NULL;
    return dp_caps_dict(&id);
}

#define DP_NAME_FN(fn, call, what)                                          \
    static PyObject* fn(PyObject* m, PyObject* arg) {                       \
        long v = PyLong_AsLong(arg);                                        \
        (void)m;                                                            \
        if (v == -1 && PyErr_Occurred()) return NULL;                       \
        return call;                                                        \
    }
DP_NAME_FN(mod_strerror, PyUnicode_FromString(ydpx_strerror((int)v)), "code")
DP_NAME_FN(mod_state_name, PyUnicode_FromString(ydpx_state_name((int)v)), "state")
DP_NAME_FN(mod_model_name, PyUnicode_FromString(ydpx_model_name((int)v)), "model")
DP_NAME_FN(mod_vid_mode_name, PyUnicode_FromString(ydpx_vid_mode_name((int)v)), "mode")

static PyObject* mod_seq_name(PyObject* m, PyObject* arg) {
    int prog;
    (void)m;
    if (dp_enum(arg, ydb_seq_names, "program", &prog) < 0) return NULL;
    return PyUnicode_FromString(ydpx_seq_name(prog));
}

static PyObject* mod_seq_min_rev(PyObject* m, PyObject* arg) {
    int prog;
    (void)m;
    if (dp_enum(arg, ydb_seq_names, "program", &prog) < 0) return NULL;
    return PyLong_FromUnsignedLong(ydpx_seq_min_rev(prog));
}

static PyObject* mod_close_all(PyObject* m, PyObject* Py_UNUSED(a)) {
    int i;
    (void)m;
    for (i = 0; i < 2; i++)
        if (g_owner[i]) {
            /* dp_close releases the GIL: a borrowed instance could be freed
             * by another thread's last reference meanwhile */
            PyObject* o = (PyObject*)g_owner[i];
            Py_INCREF(o);
            dp_close(o);
            Py_DECREF(o);
        }
    Py_RETURN_NONE;
}

static PyMethodDef module_methods[] = {
    { "now", mod_now, METH_NOARGS, "now() -> float: seconds on the ysp_rt clock, the clock of every event's t." },
    { "devices", (PyCFunction)(void (*)(void))mod_devices, METH_VARARGS | METH_KEYWORDS,
      "devices(lib=None) -> list[dict]: the VPixx devices libdpx finds, as identity() gives them (the first of "
      "each model); [] when none answers (Dpx() gives the reason). Not while a Dpx is open on that libdpx." },
    { "lib_info", mod_lib_info, METH_NOARGS,
      "lib_info() -> dict: loaded, path, shared (libdpx was in the process before this module loaded it), missing "
      "(feature groups without their functions), open, sim_open." },
    { "cap", mod_cap, METH_VARARGS,
      "cap(identity, feature) -> (answer, why): the capability table for an identity dict (model, firmware, "
      "ppx_firmware, has), without a device." },
    { "caps", mod_caps, METH_O, "caps(identity) -> dict: cap() of every feature." },
    { "subframes", (PyCFunction)(void (*)(void))mod_subframes, METH_VARARGS | METH_KEYWORDS,
      "subframes(prog, w, h, period=None, *, period_ns=None, rear=False, ceiling=False) -> dict: what the PROPixx "
      "shows of one w x h input frame under prog: n, latency (an upper bound: one period), flags (SF_*), and "
      "subframes, a list of dicts (index, x, y, w, h: the source rectangle; channel CH_*; view VIEW_*; onset and "
      "dur in seconds from the frame's start, with onset_ns and dur_ns; None where VPixx gives no time). Give the "
      "device's measured period (video()['period_ns']), never a nominal rate." },
    { "m16_encode", (PyCFunction)(void (*)(void))mod_m16_encode, METH_VARARGS | METH_KEYWORDS,
      "m16_encode(values, overlay=None, *, out=None) -> memoryview('B', shape + (3,); an empty input gives a flat "
      "empty view, as memoryview.cast cannot make a shape with a 0): M16 pixels: red the high "
      "byte, green the low byte, blue the overlay index. values: uint16, or float32/float64 in 0..1 "
      "(u16_from_unit). out: a bytearray of 3 bytes per value to fill instead of a new one." },
    { "m16_decode", mod_m16_decode, METH_O,
      "m16_decode(rgb) -> (values memoryview('H'), overlay memoryview('B')): the inverse of m16_encode." },
    { "c48_encode", (PyCFunction)(void (*)(void))mod_c48_encode, METH_VARARGS | METH_KEYWORDS,
      "c48_encode(rgb16, *, out=None) -> memoryview('B', (..., 2w, 3)): C48 pixel pairs: the even pixel the high "
      "bytes of a color, the odd pixel the low bytes; the input is half the output's width. rgb16: uint16, or "
      "float32/float64 in 0..1, shape (..., w, 3)." },
    { "c48_decode", mod_c48_decode, METH_O, "c48_decode(rgb) -> memoryview('H', (..., w, 3)): the inverse of c48_encode." },
    { "u16_from_unit", mod_u16_from_unit, METH_O,
      "u16_from_unit(x) -> int: floor(x * 65535 + 0.5), clamped to 0..65535 (Psychtoolbox's Color++ rounding)." },
    { "strerror", mod_strerror, METH_O, "strerror(code) -> str: the name of an ERR_* code." },
    { "state_name", mod_state_name, METH_O, "state_name(state) -> str." },
    { "model_name", mod_model_name, METH_O, "model_name(model) -> str." },
    { "seq_name", mod_seq_name, METH_O, "seq_name(prog) -> str." },
    { "seq_min_rev", mod_seq_min_rev, METH_O, "seq_min_rev(prog) -> int: the PROPixx firmware a program needs (libdpx.h)." },
    { "vid_mode_name", mod_vid_mode_name, METH_O, "vid_mode_name(mode) -> str." },
    { "_close_all", mod_close_all, METH_NOARGS, "Closes every open Dpx (atexit)." },
    { NULL }
};

static PyModuleDef ysp_dpx_module = {
    PyModuleDef_HEAD_INIT, "ysp.dpx",
    "ysp/dpx.h: VPixx devices (DATAPixx, VIEWPixx, PROPixx) on the ysp_rt clock, libdpx loaded at run time: DIN "
    "events, DOUT outputs, Pixel Mode, video modes, the PROPixx sequencer, sub-frame layouts and the M16 and C48 "
    "encoders.",
    -1, module_methods, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_dpx(void) {
    static const struct { const char* name; long v; } c[] = {
        { "OK", YDPX_OK }, { "ERR_ARG", YDPX_ERR_ARG }, { "ERR_NOLIB", YDPX_ERR_NOLIB },
        { "ERR_SYMBOL", YDPX_ERR_SYMBOL }, { "ERR_STATE", YDPX_ERR_STATE }, { "ERR_DPX", YDPX_ERR_DPX },
        { "ERR_UNSUPPORTED", YDPX_ERR_UNSUPPORTED }, { "ERR_READBACK", YDPX_ERR_READBACK },
        { "CLOSED", YDPX_CLOSED }, { "OPENING", YDPX_OPENING }, { "RUNNING", YDPX_RUNNING }, { "LOST", YDPX_LOST },
        { "FAILED", YDPX_FAILED },
        { "WHY_START", YDPX_WHY_START }, { "WHY_IDENTIFIED", YDPX_WHY_IDENTIFIED },
        { "WHY_DISCONNECTED", YDPX_WHY_DISCONNECTED }, { "WHY_SILENT", YDPX_WHY_SILENT },
        { "WHY_WRONG_DEVICE", YDPX_WHY_WRONG_DEVICE }, { "WHY_STOP", YDPX_WHY_STOP },
        { "REC_STATE", YDPX_REC_STATE }, { "REC_GAP", YDPX_REC_GAP }, { "REC_TEXT", YDPX_REC_TEXT },
        { "REC_OUT", YDPX_REC_OUT }, { "REC_IDENT", YDPX_REC_IDENT }, { "REC_CONFIG", YDPX_REC_CONFIG },
        { "REC_MARK", YDPX_REC_MARK },
        { "OUT_DEVICE_TIMED", YDPX_OUT_DEVICE_TIMED }, { "OUT_FAILED", YDPX_OUT_FAILED }, { "OUT_FLIP", YDPX_OUT_FLIP },
        { "OUT_REPLACED", YDPX_OUT_REPLACED }, { "OUT_PULSE", YDPX_OUT_PULSE }, { "OUT_VSYNC", YDPX_OUT_VSYNC },
        { "MODEL_NONE", YDPX_MODEL_NONE }, { "MODEL_DATAPIXX", YDPX_MODEL_DATAPIXX },
        { "MODEL_DATAPIXX2", YDPX_MODEL_DATAPIXX2 }, { "MODEL_DATAPIXX3", YDPX_MODEL_DATAPIXX3 },
        { "MODEL_VIEWPIXX", YDPX_MODEL_VIEWPIXX }, { "MODEL_PROPIXX_CTRL", YDPX_MODEL_PROPIXX_CTRL },
        { "MODEL_PROPIXX", YDPX_MODEL_PROPIXX }, { "MODEL_TRACKPIXX", YDPX_MODEL_TRACKPIXX },
        { "MODEL_IOHUB", YDPX_MODEL_IOHUB },
        { "HAS_PROPIXX", YDPX_HAS_PROPIXX }, { "HAS_TRACKPIXX", YDPX_HAS_TRACKPIXX },
        { "FEAT_PIXEL", YDPX_FEAT_PIXEL }, { "FEAT_PIXEL_GB", YDPX_FEAT_PIXEL_GB }, { "FEAT_PIXEL_B", YDPX_FEAT_PIXEL_B },
        { "FEAT_PSYNC", YDPX_FEAT_PSYNC }, { "FEAT_VIDEO", YDPX_FEAT_VIDEO }, { "FEAT_SEQ", YDPX_FEAT_SEQ },
        { "FEAT_SERIAL", YDPX_FEAT_SERIAL }, { "FEAT_DIN_LOG", YDPX_FEAT_DIN_LOG },
        { "FEAT_DOUT_SCHED", YDPX_FEAT_DOUT_SCHED },
        { "CAP_NO", YDPX_CAP_NO }, { "CAP_YES", YDPX_CAP_YES }, { "CAP_TRY", YDPX_CAP_TRY },
        { "PIXEL_OFF", YDPX_PIXEL_OFF }, { "PIXEL_RGB", YDPX_PIXEL_RGB }, { "PIXEL_GB", YDPX_PIXEL_GB },
        { "PIXEL_B", YDPX_PIXEL_B },
        { "PSYNC_SINGLE_LINE", YDPX_PSYNC_SINGLE_LINE }, { "PSYNC_BLANK_LINE", YDPX_PSYNC_BLANK_LINE },
        { "VID_C24", YDPX_VID_C24 }, { "VID_L48", YDPX_VID_L48 }, { "VID_M16", YDPX_VID_M16 }, { "VID_C48", YDPX_VID_C48 },
        { "VID_L48D", YDPX_VID_L48D }, { "VID_M16D", YDPX_VID_M16D }, { "VID_C36D", YDPX_VID_C36D },
        { "VID_RB24", YDPX_VID_RB24 }, { "VID_RB3D", YDPX_VID_RB3D }, { "VID_M16G", YDPX_VID_M16G },
        { "SEQ_RGB", YDPX_SEQ_RGB }, { "SEQ_RB3D", YDPX_SEQ_RB3D }, { "SEQ_QUAD4X", YDPX_SEQ_QUAD4X },
        { "SEQ_RGB240", YDPX_SEQ_RGB240 }, { "SEQ_RGB180", YDPX_SEQ_RGB180 }, { "SEQ_QUAD12X", YDPX_SEQ_QUAD12X },
        { "SEQ_RGB_CAL_HBD", YDPX_SEQ_RGB_CAL_HBD }, { "SEQ_GREY3X", YDPX_SEQ_GREY3X },
        { "SEQ_GREY720", YDPX_SEQ_GREY720 }, { "SEQ_RGB2", YDPX_SEQ_RGB2 }, { "SEQ_CUSTOM", YDPX_SEQ_CUSTOM },
        { "ORIENT_REAR", YDPX_ORIENT_REAR }, { "ORIENT_CEILING", YDPX_ORIENT_CEILING },
        { "CFG_PIXEL", YDPX_CFG_PIXEL }, { "CFG_PSYNC", YDPX_CFG_PSYNC }, { "CFG_DRIVE", YDPX_CFG_DRIVE },
        { "CFG_VID", YDPX_CFG_VID }, { "CFG_CLUT", YDPX_CFG_CLUT }, { "CFG_SEQ", YDPX_CFG_SEQ },
        { "CFG_ORIENT", YDPX_CFG_ORIENT },
        { "MAX_SUBFRAMES", YDPX_MAX_SUBFRAMES },
        { "CH_RGB", YDPX_CH_RGB }, { "CH_R", YDPX_CH_R }, { "CH_G", YDPX_CH_G }, { "CH_B", YDPX_CH_B },
        { "VIEW_BOTH", YDPX_VIEW_BOTH }, { "VIEW_LEFT", YDPX_VIEW_LEFT }, { "VIEW_RIGHT", YDPX_VIEW_RIGHT },
        { "SF_EQUAL_SLOTS", YDPX_SF_EQUAL_SLOTS }, { "SF_DOC_120HZ", YDPX_SF_DOC_120HZ },
        { "SF_FLIP_X", YDPX_SF_FLIP_X }, { "SF_FLIP_Y", YDPX_SF_FLIP_Y }, { "SF_PARTIAL", YDPX_SF_PARTIAL },
        { "RT_UPDATE", YDPX_RT_UPDATE }, { "RT_WRITE", YDPX_RT_WRITE }, { "RT_VSYNC", YDPX_RT_VSYNC },
        { "RT_READ", YDPX_RT_READ }, { "RT_RAM", YDPX_RT_RAM }, { "RT_OTHER", YDPX_RT_OTHER },
        /* ysp/input.h (the C names without YIN_) */
        { "KIND_BOX", YIN_KIND_BOX }, { "KIND_SYNC", YIN_KIND_SYNC }, { "PRESS", YIN_PRESS },
        { "RELEASE", YIN_RELEASE }, { "DEVTICKS", YIN_DEVTICKS }, { "TIER_UNKNOWN", YIN_TIER_UNKNOWN },
        { "TIER_1", YIN_TIER_1 }, { "TIER_2", YIN_TIER_2 }, { "TIER_3", YIN_TIER_3 }, { "TIER_SIM", YIN_TIER_SIM },
    };
    PyObject *m, *atexit_mod, *reg, *fn, *r;
    size_t i;
    m = PyModule_Create(&ysp_dpx_module);
    if (!m) return NULL;
    DpEventType = PyStructSequence_NewType(&dp_event_desc);
    if (!DpEventType) goto fail;
    Py_INCREF(DpEventType);
    if (PyModule_AddObject(m, "Event", (PyObject*)DpEventType) < 0) { Py_DECREF(DpEventType); goto fail; }
    DpDpxType = PyType_FromSpec(&Dpx_spec);
    DpSimType = PyType_FromSpec(&Sim_spec);
    if (!DpDpxType || !DpSimType) goto fail;
    Py_INCREF(DpDpxType); Py_INCREF(DpSimType);
    if (PyModule_AddObject(m, "Dpx", DpDpxType) < 0 || PyModule_AddObject(m, "Sim", DpSimType) < 0) goto fail;
    DpError = PyErr_NewException("ysp.dpx.Error", NULL, NULL);
    if (!DpError) goto fail;
    DpClosed = PyErr_NewException("ysp.dpx.Closed", DpError, NULL);
    if (!DpClosed) goto fail;
    Py_INCREF(DpError); Py_INCREF(DpClosed);
    if (PyModule_AddObject(m, "Error", DpError) < 0 || PyModule_AddObject(m, "Closed", DpClosed) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "__version__", DP_VERSION) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "HEADER_VERSION", YDPX_VERSION_STRING) < 0) goto fail;
    if (PyModule_AddStringConstant(m, "SIM", "@sim") < 0) goto fail;
    for (i = 0; i < sizeof c / sizeof c[0]; i++)
        if (PyModule_AddIntConstant(m, c[i].name, c[i].v) < 0) goto fail;
    /* close at the interpreter's exit: the reader thread stops before the
     * interpreter goes, and the DIN log stops writing the device's RAM */
    atexit_mod = PyImport_ImportModule("atexit");
    if (!atexit_mod) goto fail;
    reg = PyObject_GetAttrString(atexit_mod, "register");
    fn = PyObject_GetAttrString(m, "_close_all");
    r = reg && fn ? PyObject_CallFunctionObjArgs(reg, fn, NULL) : NULL;
    Py_XDECREF(reg);
    Py_XDECREF(fn);
    Py_DECREF(atexit_mod);
    if (!r) goto fail;
    Py_DECREF(r);
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
