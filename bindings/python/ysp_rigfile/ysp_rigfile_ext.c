/* ysp_rigfile_ext.c - CPython extension wrapping ysp/rigfile.h (module ysp.rigfile)
 *
 *     import ysp.rigfile as yrig, ysp.device as yd
 *     prof = yrig.load()                       # the user's profile.json
 *     for note in prof.notes: print(note)     # what the checks found
 *     print(prof.hash)                         # for the data file's header
 *     trig = yd.Device(**prof.desc("trig"))    # the role's device
 *     resp = yd.Device(**prof.desc("resp"))
 *     print(prof.source(resp)["tier"])         # TIER_1 only with checked bounds
 *
 * The rig profile is one distribution and the device layer another: a
 * role's device opens through Profile.desc(), a dict of ysp.device.Device's
 * keyword arguments (yrig_desc()), so neither extension links the other.
 * yrig_open_device() is yrig_desc() and ydev_open() with the role in the
 * message, and is not bound: Device(**prof.desc(role)) is the same call.
 *
 * UNITS: every time is float seconds; the C struct keeps int64 ns. Lengths
 * are mm, as in the file.
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030A0000
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>

#define RG_VERSION YRIG_VERSION_STRING

static PyObject* RgError;
static PyObject* RgMissing;
static PyObject* RgFolder;
static PyObject* RgProfileType;

typedef struct {
    PyObject_HEAD
    yrig_profile* p;      /* calloc'd: about 50 KB */
} ProfileObject;

#define PROF(self) (((ProfileObject*)(self))->p)

/* An error with (message, code) as its args: Missing for no file, Folder
 * for a refused rig folder, Error for the rest. */
static PyObject* rg_fail(int code, const char* msg) {
    PyObject* exc = code == YRIG_ERR_MISSING ? RgMissing : code == YRIG_ERR_FOLDER ? RgFolder : RgError;
    PyObject* v = Py_BuildValue("(si)", msg && msg[0] ? msg : "ysp_rig: error", code);
    if (v) { PyErr_SetObject(exc, v); Py_DECREF(v); }
    return NULL;
}

static PyObject* rg_s(int64_t ns) { return PyFloat_FromDouble((double)ns / 1e9); }

static PyObject* rg_new_profile(void) {
    PyObject* o = PyObject_CallObject(RgProfileType, NULL);
    return o;
}

/* ---- Profile ---------------------------------------------------------------- */

static int Profile_init(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "rig", NULL };
    const char* rig = "rig";
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|s", kw, &rig)) return -1;
    if (!PROF(self)) {
        ((ProfileObject*)self)->p = (yrig_profile*)calloc(1, sizeof(yrig_profile));
        if (!PROF(self)) { PyErr_NoMemory(); return -1; }
    }
    if (strlen(rig) < 1 || strlen(rig) > 63) { PyErr_SetString(PyExc_ValueError, "rig: 1 to 63 bytes"); return -1; }
    yrig_init(PROF(self), rig);
    return 0;
}

static void Profile_dealloc(PyObject* self) {
    PyTypeObject* tp = Py_TYPE(self);
    freefunc f = (freefunc)PyType_GetSlot(tp, Py_tp_free);
    free(PROF(self));
    ((ProfileObject*)self)->p = NULL;
    f(self);
    Py_DECREF(tp);
}

static yrig_profile* rg_prof(PyObject* self) {
    if (!PROF(self)) PyErr_SetString(RgError, "Profile: not initialized");
    return PROF(self);
}

static PyObject* rg_lb(const yrig_loopback* lb, int latency) {
    if (!lb->set) Py_RETURN_NONE;
    if (latency)
        return Py_BuildValue("{s:i,s:N,s:N,s:N,s:N,s:s,s:s,s:i,s:s}", "n", (int)lb->n, "p5", rg_s(lb->p5_ns),
                             "median", rg_s(lb->median_ns), "p95", rg_s(lb->p95_ns), "max", rg_s(lb->max_ns),
                             "date", lb->date, "sha256", lb->sha256, "check", lb->check,
                             "check_name", yrig_check_name(lb->check));
    return Py_BuildValue("{s:i,s:N,s:N,s:L,s:L,s:s,s:s,s:i,s:s}", "n", (int)lb->n, "lo", rg_s(lb->lo_ns),
                         "hi", rg_s(lb->hi_ns), "lo_ns", (long long)lb->lo_ns, "hi_ns", (long long)lb->hi_ns,
                         "date", lb->date, "sha256", lb->sha256, "check", lb->check,
                         "check_name", yrig_check_name(lb->check));
}

static PyObject* rg_opt_s(int64_t ns) {
    if (ns < 0) Py_RETURN_NONE;
    return rg_s(ns);
}

/* None off the eye families, so a caller can test the family by the key. */
static PyObject* rg_eye(const yrig_role* r) {
    if (r->family_id < YRIG_FAMILY_EYELINK || r->family_id > YRIG_FAMILY_PUPIL_CORE) Py_RETURN_NONE;
    return Py_BuildValue("{s:s,s:i,s:s,s:s,s:N,s:O}", "host", r->eye.host, "port", (int)r->eye.port, "serial",
                         r->eye.serial, "clock", r->eye.clock == YRIG_CLOCK_SDK ? "sdk" : "bracket", "max_width",
                         rg_opt_s(r->eye.max_width_ns), "tcp", r->eye.tcp ? Py_True : Py_False);
}

static PyObject* rg_dpx(const yrig_role* r) {
    static const char* const pm[4] = { "off", "rgb", "gb", "b" };
    const yrig_dpx* d = &r->dpx;
    PyObject* din;
    if (r->family_id != YRIG_FAMILY_DPX) Py_RETURN_NONE;
    if (d->din_set) {
        din = Py_BuildValue("{s:k,s:k,s:k}", "box", (unsigned long)d->box_bits, "sync", (unsigned long)d->sync_bits,
                            "active_low", (unsigned long)d->active_low);
        if (!din) return NULL;
    } else {
        din = Py_None;
        Py_INCREF(din);
    }
    return Py_BuildValue("{s:s,s:N,s:O,s:s,s:O,s:O}", "model", d->model, "din", din, "debounce",
                         d->debounce ? Py_True : Py_False, "pixel_mode",
                         pm[d->pixel_mode >= 0 && d->pixel_mode < 4 ? d->pixel_mode : 0], "rear",
                         d->rear ? Py_True : Py_False, "ceiling", d->ceiling ? Py_True : Py_False);
}

static PyObject* rg_role(const yrig_role* r) {
    PyObject* buttons = PyDict_New();
    int i;
    if (!buttons) return NULL;
    for (i = 0; i < r->n_buttons && i < YRIG_MAX_BUTTONS; i++) {
        PyObject* v = PyUnicode_FromString(r->buttons[i].name);
        if (!v || PyDict_SetItemString(buttons, r->buttons[i].code, v) < 0) {
            Py_XDECREF(v);
            Py_DECREF(buttons);
            return NULL;
        }
        Py_DECREF(v);
    }
    return Py_BuildValue("{s:s,s:s,s:i,s:s,s:k,s:O,s:N,s:N,s:N,s:N,s:N,s:N,s:N}", "name", r->name, "family", r->family,
                         "family_id", r->family_id, "key", r->key, "baud", (unsigned long)r->baud,
                         "latched", r->latched ? Py_True : Py_False, "ftdi_latency", rg_opt_s(r->ftdi_latency_ns),
                         "pulse", rg_opt_s(r->pulse_ns), "buttons", buttons, "latency", rg_lb(&r->latency, 1),
                         "bounds", rg_lb(&r->bounds, 0), "eye", rg_eye(r), "dpx", rg_dpx(r));
}

static PyObject* Profile_role(PyObject* self, PyObject* args) {
    const char* name;
    yrig_profile* p = rg_prof(self);
    const yrig_role* r;
    if (!p || !PyArg_ParseTuple(args, "s", &name)) return NULL;
    r = yrig_find(p, name);
    if (!r) {
        char msg[200];
        snprintf(msg, sizeof msg, "the rig profile \"%s\" has no role \"%.31s\"", p->rig, name);
        return rg_fail(YRIG_ERR_MISSING, msg);
    }
    return rg_role(r);
}

/* The keyword arguments of ysp.device.Device for a role (yrig_desc()). */
static PyObject* Profile_desc(PyObject* self, PyObject* args) {
    const char* name;
    yrig_profile* p = rg_prof(self);
    ydev_desc d;
    char err[256];
    int rc;
    PyObject* out;
    if (!p || !PyArg_ParseTuple(args, "s", &name)) return NULL;
    memset(&d, 0, sizeof d);
    err[0] = '\0';
    rc = yrig_desc(p, name, &d, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    out = Py_BuildValue("{s:s,s:i,s:s,s:k,s:O}", "role", d.role, "family", d.family, "key", d.key,
                        "baud", (unsigned long)d.baud, "latched", d.latched ? Py_True : Py_False);
    if (out && d.pulse_ns > 0) {
        PyObject* v = rg_s(d.pulse_ns);
        if (!v || PyDict_SetItemString(out, "pulse", v) < 0) { Py_XDECREF(v); Py_DECREF(out); return NULL; }
        Py_DECREF(v);
    }
    return out;
}

static PyObject* rg_source(const yin_source* s) {
    return Py_BuildValue("{s:i,s:i,s:i,s:k,s:N,s:N,s:L,s:L,s:s}", "kind", (int)s->kind, "tier", (int)s->tier,
                         "partial", (int)s->partial, "device", (unsigned long)s->device, "lo", rg_s(s->lo_ns),
                         "hi", rg_s(s->hi_ns), "lo_ns", (long long)s->lo_ns, "hi_ns", (long long)s->hi_ns,
                         "note", s->note ? s->note : "");
}

static int rg_attr_long(PyObject* o, const char* name, long* out) {
    PyObject* v = PyObject_GetAttrString(o, name);
    if (!v) return -1;
    *out = PyLong_AsLong(v);
    Py_DECREF(v);
    return (*out == -1 && PyErr_Occurred()) ? -1 : 0;
}

/* source(role) or source(device): the tier rule (yrig_source_role(),
 * yrig_source()). A device is anything with role, family, kind and device
 * attributes (ysp.device.Device): its source entry is rebuilt from them in a
 * zeroed ydev_device, as ydev_source() reads only those fields. */
static PyObject* Profile_source(PyObject* self, PyObject* arg) {
    yrig_profile* p = rg_prof(self);
    yin_source s;
    if (!p) return NULL;
    if (PyUnicode_Check(arg)) {
        PyObject* b = PyUnicode_AsUTF8String(arg);
        if (!b) return NULL;
        memset(&s, 0, sizeof s);
        s = yrig_source_role(p, PyBytes_AsString(b), s);
        Py_DECREF(b);
        return rg_source(&s);
    }
    {
        PyObject *role_o, *b;
        long fam, kind, device;
        ydev_device* dev;
        char role[YDEV_ROLE_MAX];
        role_o = PyObject_GetAttrString(arg, "role");
        if (!role_o) {
            if (PyErr_ExceptionMatches(PyExc_AttributeError)) {
                PyErr_Clear();
                PyErr_SetString(PyExc_TypeError, "source: a role name or a ysp.device.Device");
            }
            return NULL;
        }
        b = PyUnicode_Check(role_o) ? PyUnicode_AsUTF8String(role_o) : NULL;
        Py_DECREF(role_o);
        if (!b) {
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "source: a role name or a ysp.device.Device");
            return NULL;
        }
        snprintf(role, sizeof role, "%s", PyBytes_AsString(b));
        Py_DECREF(b);
        if (rg_attr_long(arg, "family", &fam) < 0 || rg_attr_long(arg, "kind", &kind) < 0 ||
            rg_attr_long(arg, "device", &device) < 0)
            return NULL;
        dev = (ydev_device*)calloc(1, sizeof(ydev_device));
        if (!dev) return PyErr_NoMemory();
        dev->d.role = role;
        dev->d.family = (int)fam;
        dev->d.kind = (int)kind;
        dev->d.device = (uint32_t)device;
        s = yrig_source(p, dev);
        free(dev);
        return rg_source(&s);
    }
}

static PyObject* Profile_bind(PyObject* self, PyObject* args) {
    const char *role, *key;
    PyObject* fam_o;
    int fam = 0, rc;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "sOs", &role, &fam_o, &key)) return NULL;
    if (PyLong_Check(fam_o)) {
        fam = (int)PyLong_AsLong(fam_o);
        if (fam == -1 && PyErr_Occurred()) return NULL;
    } else if (PyUnicode_Check(fam_o)) {
        PyObject* b = PyUnicode_AsUTF8String(fam_o);
        if (!b) return NULL;
        fam = yrig_family_id(PyBytes_AsString(b));
        Py_DECREF(b);
    }
    if (!yrig_family_name(fam)[0]) {
        PyErr_SetString(PyExc_ValueError, "family: a ysp/box.h family name or number, or 'lsl', 'eyelink', "
                                          "'pupil_neon', 'pupil_core' or 'dpx'");
        return NULL;
    }
    rc = yrig_bind(p, role, fam, key);
    if (rc == YRIG_ERR_FULL) return rg_fail(rc, "bind: the profile has 32 roles (YRIG_MAX_ROLES)");
    if (rc != YRIG_OK)
        return rg_fail(rc, "bind: a role name of 1 to 31 of A-Z a-z 0-9 _ . -, a key below 160 bytes "
                           "without a quote; 'lsl:', 'eyelink:', 'pupil_neon:', 'pupil_core:' and 'dpx:' keys "
                           "for their own family only, an eyelink key a dotted IPv4 address, a pupil_neon or "
                           "pupil_core key a host and port (IPv6 for pupil_core only), a dpx key below 80 bytes");
    Py_RETURN_NONE;
}

static PyObject* Profile_remove(PyObject* self, PyObject* args) {
    const char* role;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "s", &role)) return NULL;
    return PyBool_FromLong(yrig_remove(p, role));
}

static PyObject* Profile_set_view(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "distance_mm", "width_mm", "width_px", NULL };
    double dist, width;
    long px;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "ddl", kw, &dist, &width, &px)) return NULL;
    /* the file's bounds (VIEWING GEOMETRY): refused here, before a save
     * would refuse the whole profile */
    if (!(dist > 0 && dist <= 100000) || !(width > 0 && width <= 100000) || px < 1 || px > 100000) {
        PyErr_SetString(PyExc_ValueError, "set_view: distance_mm and width_mm above 0 and at most 100000, "
                                          "width_px 1 to 100000");
        return NULL;
    }
    p->view.set = true;
    p->view.distance_mm = dist;
    p->view.width_mm = width;
    p->view.width_px = (int32_t)px;
    Py_RETURN_NONE;
}

static PyObject* Profile_clear_view(PyObject* self, PyObject* Py_UNUSED(a)) {
    yrig_profile* p = rg_prof(self);
    if (!p) return NULL;
    memset(&p->view, 0, sizeof p->view);
    Py_RETURN_NONE;
}

/* x, or (x, y), into xy. */
static int rg_xy(PyObject* o, double xy[2], const char* what) {
    if (PyFloat_Check(o) || PyLong_Check(o)) {
        xy[0] = xy[1] = PyFloat_AsDouble(o);
        return PyErr_Occurred() ? -1 : 0;
    }
    if (PySequence_Check(o) && PySequence_Size(o) == 2) {
        int k;
        for (k = 0; k < 2; k++) {
            PyObject* v = PySequence_GetItem(o, k);
            if (!v) return -1;
            xy[k] = PyFloat_AsDouble(v);
            Py_DECREF(v);
            if (PyErr_Occurred()) return -1;
        }
        return 0;
    }
    PyErr_Format(PyExc_TypeError, "set_signal: %s is a number or (x, y)", what);
    return -1;
}

/* The profile read back from its canonical bytes, as a save would: the
 * reader's message, or "" when it holds. */
static int rg_check(const yrig_profile* p, char* err, size_t cap) {
    size_t n = yrig_write(p, NULL, 0);
    char* b;
    yrig_profile* q;
    int rc;
    err[0] = '\0';
    if (!n) { snprintf(err, cap, "a value the format cannot hold"); return -1; }
    b = (char*)malloc(n + 1);
    q = (yrig_profile*)malloc(sizeof *q);
    if (!b || !q) { free(b); free(q); snprintf(err, cap, "out of memory"); return -1; }
    yrig_write(p, b, n + 1);
    rc = yrig_parse(q, b, n, NULL, err, cap);
    free(b);
    free(q);
    return rc == YRIG_OK ? 0 : -1;
}

static PyObject* Profile_set_signal(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "role", "units", "per_count", "device", "bounds", "late_s", NULL };
    const char *role, *units, *device = "any";
    PyObject *pc, *bounds = Py_None, *late = Py_None;
    yrig_profile* p = rg_prof(self);
    yrig_signal old, *s;
    double xy[2], lo[2] = { 0, 0 }, hi[2] = { 0, 0 };
    int k, u = 0, existed;
    int64_t late_ns = -1;
    char err[512];
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "ssO|sOO", kw, &role, &units, &pc, &device, &bounds, &late)) return NULL;
    for (k = 1; k <= 5; k++)
        if (strcmp(yrig_units_name(k), units) == 0) u = k;
    if (!u) {
        PyErr_SetString(PyExc_ValueError, "set_signal: units is display_px, display_cm, display_deg, workspace_cm or device");
        return NULL;
    }
    if (strcmp(device, "any") != 0 && strcmp(device, "click") != 0) {
        PyErr_SetString(PyExc_ValueError, "set_signal: device is 'any' or 'click'");
        return NULL;
    }
    if (rg_xy(pc, xy, "per_count") < 0) return NULL;
    if (bounds != Py_None) {
        PyObject *l = PyDict_Check(bounds) ? PyDict_GetItemString(bounds, "lo") : NULL;
        PyObject *h = PyDict_Check(bounds) ? PyDict_GetItemString(bounds, "hi") : NULL;
        if (!l || !h) {
            PyErr_SetString(PyExc_TypeError, "set_signal: bounds is {'lo': (x, y), 'hi': (x, y)} or None");
            return NULL;
        }
        if (rg_xy(l, lo, "bounds['lo']") < 0 || rg_xy(h, hi, "bounds['hi']") < 0) return NULL;
    }
    if (late != Py_None) {
        double sec = PyFloat_AsDouble(late);
        if (PyErr_Occurred()) return NULL;
        /* the file holds whole ns; the reader's range is 0 to 1 s */
        if (!(sec >= 0.0 && sec <= 1.0)) {
            PyErr_SetString(PyExc_ValueError, "set_signal: late_s is 0 to 1 (seconds) or None");
            return NULL;
        }
        late_ns = (int64_t)llround(sec * 1e9);
    }
    existed = yrig_find_signal(p, role) != NULL;
    s = yrig_add_signal(p, role);
    if (!s) {
        PyErr_Format(RgError, "set_signal: \"%.40s\" is not a role name (1 to 31 of A-Z a-z 0-9 _ . -), or the profile has %d signals",
                     role, YRIG_MAX_SIGNALS);
        return NULL;
    }
    old = *s;
    s->adapter = YRIG_ADAPTER_RAW_MOUSE;
    s->units = u;
    s->device = strcmp(device, "click") == 0 ? YRIG_DEVICE_CLICK : YRIG_DEVICE_ANY;
    s->per_count[0] = xy[0];
    s->per_count[1] = xy[1];
    s->bounded = bounds != Py_None;
    s->lo[0] = lo[0]; s->lo[1] = lo[1];
    s->hi[0] = hi[0]; s->hi[1] = hi[1];
    s->late_ns = late_ns;
    /* refused now, with the reader's message, not at the next save */
    if (rg_check(p, err, sizeof err) < 0) {
        if (existed) *s = old;
        else yrig_remove_signal(p, role);
        PyErr_Format(PyExc_ValueError, "set_signal: %s", err);
        return NULL;
    }
    Py_RETURN_NONE;
}

/* value through json.dumps(): the reader takes the JSON text as a file's,
 * so the option has one set of checks and messages. */
static PyObject* Profile_set_option(PyObject* self, PyObject* args) {
    const char *role, *name, *text;
    PyObject *value, *json, *dumped;
    char err[512];
    int rc;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "ssO", &role, &name, &value)) return NULL;
    json = PyImport_ImportModule("json");
    if (!json) return NULL;
    dumped = PyObject_CallMethod(json, "dumps", "O", value);
    Py_DECREF(json);
    if (!dumped) return NULL;
    text = PyUnicode_AsUTF8AndSize(dumped, NULL);
    if (!text) { Py_DECREF(dumped); return NULL; }
    rc = yrig_set_option(p, role, name, text, err, sizeof err);
    Py_DECREF(dumped);
    if (rc == YRIG_OK) Py_RETURN_NONE;
    if (rc == YRIG_ERR_FORMAT || rc == YRIG_ERR_ARG) {
        PyErr_Format(PyExc_ValueError, "set_option: %s", err);
        return NULL;
    }
    return rg_fail(rc, err);
}

static PyObject* Profile_remove_signal(PyObject* self, PyObject* args) {
    const char* role;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "s", &role)) return NULL;
    return PyBool_FromLong(yrig_remove_signal(p, role));
}

static PyObject* Profile_units_factor(PyObject* self, PyObject* args) {
    const char *from, *to;
    int k, f = 0, t = 0;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "ss", &from, &to)) return NULL;
    for (k = 1; k <= 5; k++) {
        if (strcmp(yrig_units_name(k), from) == 0) f = k;
        if (strcmp(yrig_units_name(k), to) == 0) t = k;
    }
    if (!f || !t) {
        PyErr_SetString(PyExc_ValueError, "units_factor: units are display_px, display_cm, display_deg, workspace_cm or device");
        return NULL;
    }
    return PyFloat_FromDouble(yrig_units_factor(p, f, t));
}

static PyObject* rg_pair(const double xy[2]) { return Py_BuildValue("(dd)", xy[0], xy[1]); }

static PyObject* Profile_get_signals(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    PyObject* d;
    int i;
    (void)c;
    if (!p || !(d = PyDict_New())) return NULL;
    for (i = 0; i < p->n_signals; i++) {
        const yrig_signal* s = &p->signal[i];
        PyObject* b = s->bounded ? Py_BuildValue("{s:N,s:N}", "lo", rg_pair(s->lo), "hi", rg_pair(s->hi)) : (Py_INCREF(Py_None), Py_None);
        PyObject* late = s->late_ns >= 0 ? rg_s(s->late_ns) : (Py_INCREF(Py_None), Py_None);
        PyObject* v = b && late ? Py_BuildValue("{s:s,s:s,s:N,s:s,s:N,s:N}", "adapter", yrig_adapter_name(s->adapter), "units",
                                                yrig_units_name(s->units), "per_count", rg_pair(s->per_count), "device",
                                                s->device == YRIG_DEVICE_CLICK ? "click" : "any", "bounds", b, "late", late)
                                : NULL;
        if (!v || PyDict_SetItemString(d, s->name, v) < 0) {
            Py_XDECREF(v);
            Py_DECREF(d);
            return NULL;
        }
        Py_DECREF(v);
    }
    return d;
}

static PyObject* Profile_save(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "name", NULL };
    const char* name = NULL;
    char err[512];
    int rc;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "|z", kw, &name)) return NULL;
    err[0] = '\0';
    rc = yrig_save(p, name, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    Py_RETURN_NONE;
}

static PyObject* Profile_save_file(PyObject* self, PyObject* args) {
    const char* path;
    char err[512];
    int rc;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "s", &path)) return NULL;
    err[0] = '\0';
    rc = yrig_save_file(p, path, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    Py_RETURN_NONE;
}

static PyObject* Profile_get_text(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    size_t n;
    char* buf;
    PyObject* s;
    (void)c;
    if (!p) return NULL;
    n = yrig_write(p, NULL, 0);
    if (n == 0) return rg_fail(YRIG_ERR_FORMAT, "text: the profile has a value the format cannot hold");
    buf = (char*)malloc(n + 1);
    if (!buf) return PyErr_NoMemory();
    if (yrig_write(p, buf, n + 1) != n) { free(buf); return rg_fail(YRIG_ERR_FORMAT, "text: write failed"); }
    s = PyUnicode_FromStringAndSize(buf, (Py_ssize_t)n);
    free(buf);
    return s;
}

static PyObject* Profile_get_hash(PyObject* self, void* c) {
    char hex[65];
    yrig_profile* p = rg_prof(self);
    (void)c;
    if (!p) return NULL;
    if (yrig_hash(p, hex) != YRIG_OK) return rg_fail(YRIG_ERR_FORMAT, "hash: the profile has a value the format cannot hold");
    return PyUnicode_FromString(hex);
}

static PyObject* Profile_get_notes(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    PyObject* l;
    int i;
    (void)c;
    if (!p) return NULL;
    l = PyList_New(0);
    for (i = 0; l && i < p->n_notes && i < YRIG_MAX_NOTES; i++) {
        PyObject* s = PyUnicode_FromString(p->notes[i]);
        if (!s || PyList_Append(l, s) < 0) { Py_XDECREF(s); Py_CLEAR(l); break; }
        Py_DECREF(s);
    }
    return l;
}

static PyObject* Profile_get_roles(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    PyObject* l;
    int i;
    (void)c;
    if (!p) return NULL;
    l = PyList_New(0);
    for (i = 0; l && i < p->n_roles && i < YRIG_MAX_ROLES; i++) {
        PyObject* s = PyUnicode_FromString(p->role[i].name);
        if (!s || PyList_Append(l, s) < 0) { Py_XDECREF(s); Py_CLEAR(l); break; }
        Py_DECREF(s);
    }
    return l;
}

static PyObject* Profile_get_display(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    const yrig_display* d;
    (void)c;
    if (!p) return NULL;
    d = &p->display;
    if (!d->set) Py_RETURN_NONE;
    return Py_BuildValue("{s:N,s:L,s:N,s:s,s:s,s:i,s:s}", "onset_offset", rg_s(d->onset_offset_ns),
                         "onset_offset_ns", (long long)d->onset_offset_ns, "latency", rg_lb(&d->latency, 1),
                         "calibration", d->calibration, "calibration_sha256", d->calibration_sha256,
                         "calibration_check", d->check, "calibration_check_name", yrig_check_name(d->check));
}

static PyObject* Profile_get_view(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    (void)c;
    if (!p) return NULL;
    if (!p->view.set) Py_RETURN_NONE;
    return Py_BuildValue("{s:d,s:d,s:i}", "distance_mm", p->view.distance_mm, "width_mm", p->view.width_mm,
                         "width_px", (int)p->view.width_px);
}

static PyObject* Profile_get_ppd(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    (void)c;
    return p ? PyFloat_FromDouble(yrig_ppd(p)) : NULL;
}

#define RG_STR(field, doc)                                                      \
    static PyObject* Profile_get_##field(PyObject* self, void* c) {             \
        yrig_profile* p = rg_prof(self);                                        \
        (void)c;                                                                \
        return p ? PyUnicode_FromString(p->field) : NULL;                       \
    }
RG_STR(rig, "")
RG_STR(written, "")
RG_STR(dir, "")

static PyGetSetDef Profile_getset[] = {
    { "rig", Profile_get_rig, NULL, "The rig's name.", NULL },
    { "written", Profile_get_written, NULL, "When it was last written (UTC, ISO 8601).", NULL },
    { "dir", Profile_get_dir, NULL, "The folder of its loopback/ files; '' when parsed without one.", NULL },
    { "notes", Profile_get_notes, NULL,
      "list[str]: what the checks at load found (a missing, changed or differing loopback file). Log them.", NULL },
    { "roles", Profile_get_roles, NULL, "list[str]: the role names, in file order.", NULL },
    { "display", Profile_get_display, NULL,
      "dict or None: onset_offset (seconds; yscr_desc.onset_offset_ns), onset_offset_ns, latency (the photodiode "
      "run, or None), calibration (a file name), calibration_sha256, calibration_check(_name).", NULL },
    { "view", Profile_get_view, NULL, "dict or None: distance_mm, width_mm, width_px (VIEWING GEOMETRY).", NULL },
    { "ppd", Profile_get_ppd, NULL, "Pixels per degree at the screen's center from view; 0 without one.", NULL },
    { "signals", Profile_get_signals, NULL,
      "dict {role: dict}: each signal role's adapter ('raw_mouse'), units, per_count (x, y), device ('any' or "
      "'click'), bounds ({'lo': (x, y), 'hi': (x, y)} or None) and late (seconds or None) (SIGNALS).", NULL },
    { "text", Profile_get_text, NULL, "The canonical JSON text (yrig_write).", NULL },
    { "hash", Profile_get_hash, NULL, "The SHA-256 of the canonical text, hex: name it in the data file's header.", NULL },
    { NULL }
};

static PyMethodDef Profile_methods[] = {
    { "role", Profile_role, METH_VARARGS,
      "role(name) -> dict: name, family ('xid', ..., 'lsl', 'eyelink', 'pupil_neon', 'pupil_core', 'dpx'), "
      "family_id, key, baud (0: the family's), latched, ftdi_latency and pulse (seconds or None), buttons "
      "{code: name}, latency and bounds (dicts with times in seconds and check/check_name, or None), eye (host, "
      "port, serial ('' for any unit), clock, max_width in seconds or None, tcp; None off the eye families) and dpx (model, din {box, "
      "sync, active_low} or None, debounce, pixel_mode, rear, ceiling; None off dpx). Raises Missing for no "
      "such role." },
    { "desc", Profile_desc, METH_VARARGS,
      "desc(role) -> dict: the keyword arguments of ysp.device.Device for the role (role, family, key, baud, "
      "latched, and pulse when the rig fixes it): ysp.device.Device(**prof.desc('trig')). Raises Missing for no "
      "such role, Error for an unbound role, an lsl role (start it with ysp/net.h), an eye tracker (ysp/eye.h) "
      "or a VPixx device (ysp/dpx.h)." },
    { "source", Profile_source, METH_O,
      "source(role or device) -> dict: kind, tier, partial, device, lo, hi, lo_ns, hi_ns, note. TIER_1 with the "
      "role's bounds only when its bounds file checked and its family maps a device clock; else TIER_UNKNOWN. "
      "With a ysp.device.Device, the device's family must be the role's." },
    { "bind", Profile_bind, METH_VARARGS,
      "bind(role, family, key): bind a role (added when new) to a device; drops its latency and bounds, which "
      "belonged to the old device and options of another family. family: a name ('lsl', 'eyelink', "
      "'pupil_neon', 'pupil_core', 'dpx' or a ysp/box.h family) or a number." },
    { "remove", Profile_remove, METH_VARARGS, "remove(role) -> bool." },
    { "set_view", (PyCFunction)(void (*)(void))Profile_set_view, METH_VARARGS | METH_KEYWORDS,
      "set_view(distance_mm, width_mm, width_px): the viewing geometry. It changes the hash." },
    { "clear_view", Profile_clear_view, METH_NOARGS, "clear_view(): no viewing geometry." },
    { "set_signal", (PyCFunction)(void (*)(void))Profile_set_signal, METH_VARARGS | METH_KEYWORDS,
      "set_signal(role, units, per_count, device='any', bounds=None, late_s=None): a raw mouse adapter for the signal "
      "role (added when new). per_count is a number or (x, y); bounds {'lo': (x, y), 'hi': (x, y)}. Raises "
      "ValueError, and changes nothing, for a value the file refuses (0, a range, 'any' beside another mouse)." },
    { "set_option", Profile_set_option, METH_VARARGS,
      "set_option(role, name, value): one option of the role, value as in the file: set_option('eye', 'clock', "
      "'sdk'), set_option('io', 'din', {'box': 31, 'sync': 256, 'active_low': 31}); None removes it. Raises "
      "ValueError with the reader's message, and changes nothing, for a value the file refuses (another family's "
      "option, a range); Missing for no such role." },
    { "remove_signal", Profile_remove_signal, METH_VARARGS, "remove_signal(role) -> bool." },
    { "units_factor", Profile_units_factor, METH_VARARGS,
      "units_factor(from_units, to_units) -> float: 1 for the same units, through view for two display units, "
      "else 0 (no conversion)." },
    { "save", (PyCFunction)(void (*)(void))Profile_save, METH_VARARGS | METH_KEYWORDS,
      "save(name=None): set written to now and write the profile to the user's rig folder (profile.json, or "
      "<name>.json), through a temporary file. Raises Folder when the folder is refused." },
    { "save_file", Profile_save_file, METH_VARARGS, "save_file(path): the same, to a path of your own." },
    { NULL }
};

static PyType_Slot Profile_slots[] = {
    { Py_tp_doc, (void*)"Profile(rig='rig'): a rig profile (ysp/rigfile.h). Profile(name) makes an empty one; "
                        "ysp.rigfile.load(), load_file() and parse() read one." },
    { Py_tp_new, (void*)PyType_GenericNew },
    { Py_tp_init, (void*)Profile_init },
    { Py_tp_dealloc, (void*)Profile_dealloc },
    { Py_tp_methods, Profile_methods },
    { Py_tp_getset, Profile_getset },
    { 0, NULL }
};

static PyType_Spec Profile_spec = { "ysp.rigfile.Profile", sizeof(ProfileObject), 0, Py_TPFLAGS_DEFAULT, Profile_slots };

/* ---- module functions ----------------------------------------------------- */

static PyObject* mod_load(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "name", NULL };
    const char* name = NULL;
    char err[512];
    int rc;
    PyObject* o;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|z", kw, &name)) return NULL;
    o = rg_new_profile();
    if (!o) return NULL;
    err[0] = '\0';
    rc = yrig_load(PROF(o), name, err, sizeof err);
    if (rc != YRIG_OK) { Py_DECREF(o); return rg_fail(rc, err); }
    return o;
}

static PyObject* mod_load_file(PyObject* m, PyObject* args) {
    const char* path;
    char err[512];
    int rc;
    PyObject* o;
    (void)m;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    o = rg_new_profile();
    if (!o) return NULL;
    err[0] = '\0';
    rc = yrig_load_file(PROF(o), path, err, sizeof err);
    if (rc != YRIG_OK) { Py_DECREF(o); return rg_fail(rc, err); }
    return o;
}

static PyObject* mod_parse(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "text", "dir", NULL };
    const char* text;
    Py_ssize_t n;
    const char* dir = NULL;
    char err[512];
    int rc;
    PyObject* o;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "s#|z", kw, &text, &n, &dir)) return NULL;
    o = rg_new_profile();
    if (!o) return NULL;
    err[0] = '\0';
    rc = yrig_parse(PROF(o), text, (size_t)n, dir, err, sizeof err);
    if (rc != YRIG_OK) { Py_DECREF(o); return rg_fail(rc, err); }
    return o;
}

static PyObject* mod_dir(PyObject* m, PyObject* Py_UNUSED(a)) {
    char d[512];
    int rc;
    (void)m;
    rc = yrig_dir(d, sizeof d);
    if (rc != YRIG_OK)
        return rg_fail(rc, "no rig folder: the user's config folder is not set, or another user can write it");
    return PyUnicode_FromString(d);
}

static PyObject* mod_path(PyObject* m, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "name", NULL };
    const char* name = NULL;
    char d[512], p[700];
    int rc;
    (void)m;
    if (!PyArg_ParseTupleAndKeywords(args, kwds, "|z", kw, &name)) return NULL;
    rc = yrig_dir(d, sizeof d);
    if (rc != YRIG_OK)
        return rg_fail(rc, "no rig folder: the user's config folder is not set, or another user can write it");
    rc = yrig_path(d, name, p, sizeof p);
    if (rc != YRIG_OK) return rg_fail(rc, "path: a profile name is 1 to 63 of A-Z a-z 0-9 _ -");
    return PyUnicode_FromString(p);
}

static PyObject* mod_check_name(PyObject* m, PyObject* arg) {
    long c = PyLong_AsLong(arg);
    (void)m;
    if (c == -1 && PyErr_Occurred()) return NULL;
    return PyUnicode_FromString(yrig_check_name((int)c));
}

static PyMethodDef module_methods[] = {
    { "load", (PyCFunction)(void (*)(void))mod_load, METH_VARARGS | METH_KEYWORDS,
      "load(name=None) -> Profile: the user's rig profile (profile.json, or <name>.json for a machine with two "
      "rigs) from dir(), with every loopback file checked (Profile.notes). Raises Missing when there is none, "
      "Folder when the folder is refused (another user can write it), Error for a bad file (the message names "
      "the field, line and column)." },
    { "load_file", mod_load_file, METH_VARARGS, "load_file(path) -> Profile: a profile anywhere; its loopback/ beside it." },
    { "parse", (PyCFunction)(void (*)(void))mod_parse, METH_VARARGS | METH_KEYWORDS,
      "parse(text, dir=None) -> Profile: from text; dir is the folder for the checks (None: none run)." },
    { "dir", mod_dir, METH_NOARGS,
      "dir() -> str: the user's rig folder (%APPDATA%\\ysp\\rig, ~/.config/ysp/rig). Raises Folder when refused." },
    { "path", (PyCFunction)(void (*)(void))mod_path, METH_VARARGS | METH_KEYWORDS,
      "path(name=None) -> str: dir()/profile.json or dir()/<name>.json." },
    { "check_name", mod_check_name, METH_O, "check_name(check) -> str: 'ok', 'missing', 'changed', ..." },
    { NULL }
};

static PyModuleDef ysp_rigfile_module = {
    PyModuleDef_HEAD_INIT, "ysp.rigfile",
    "ysp/rigfile.h: the rig profile (devices per role, loopback results, viewing geometry).",
    -1, module_methods, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_rigfile(void) {
    PyObject* m = PyModule_Create(&ysp_rigfile_module);
    int ok = 1;
    if (!m) return NULL;
    RgProfileType = PyType_FromSpec(&Profile_spec);
    if (!RgProfileType) goto fail;
    Py_INCREF(RgProfileType);
    if (PyModule_AddObject(m, "Profile", RgProfileType) < 0) goto fail;
    RgError = PyErr_NewException("ysp.rigfile.Error", NULL, NULL);
    RgMissing = RgError ? PyErr_NewException("ysp.rigfile.Missing", RgError, NULL) : NULL;
    RgFolder = RgError ? PyErr_NewException("ysp.rigfile.Folder", RgError, NULL) : NULL;
    if (!RgError || !RgMissing || !RgFolder) goto fail;
    Py_INCREF(RgError); Py_INCREF(RgMissing); Py_INCREF(RgFolder);
    if (PyModule_AddObject(m, "Error", RgError) < 0 || PyModule_AddObject(m, "Missing", RgMissing) < 0 ||
        PyModule_AddObject(m, "Folder", RgFolder) < 0)
        goto fail;
    if (PyModule_AddStringConstant(m, "__version__", RG_VERSION) < 0) goto fail;
    ok &= PyModule_AddStringConstant(m, "FORMAT", YRIG_FORMAT) == 0;
    ok &= PyModule_AddIntConstant(m, "FAMILY_LSL", YRIG_FAMILY_LSL) == 0;
    ok &= PyModule_AddIntConstant(m, "FAMILY_EYELINK", YRIG_FAMILY_EYELINK) == 0;
    ok &= PyModule_AddIntConstant(m, "FAMILY_PUPIL_NEON", YRIG_FAMILY_PUPIL_NEON) == 0;
    ok &= PyModule_AddIntConstant(m, "FAMILY_PUPIL_CORE", YRIG_FAMILY_PUPIL_CORE) == 0;
    ok &= PyModule_AddIntConstant(m, "FAMILY_DPX", YRIG_FAMILY_DPX) == 0;
    ok &= PyModule_AddIntConstant(m, "MAX_ROLES", YRIG_MAX_ROLES) == 0;
    ok &= PyModule_AddIntConstant(m, "OK", YRIG_OK) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_ARG", YRIG_ERR_ARG) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_IO", YRIG_ERR_IO) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_FOLDER", YRIG_ERR_FOLDER) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_JSON", YRIG_ERR_JSON) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_FORMAT", YRIG_ERR_FORMAT) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_MISSING", YRIG_ERR_MISSING) == 0;
    ok &= PyModule_AddIntConstant(m, "ERR_FULL", YRIG_ERR_FULL) == 0;
    ok &= PyModule_AddIntConstant(m, "CHECK_NONE", YRIG_CHECK_NONE) == 0;
    ok &= PyModule_AddIntConstant(m, "CHECK_OK", YRIG_CHECK_OK) == 0;
    ok &= PyModule_AddIntConstant(m, "CHECK_MISSING", YRIG_CHECK_MISSING) == 0;
    ok &= PyModule_AddIntConstant(m, "CHECK_CHANGED", YRIG_CHECK_CHANGED) == 0;
    ok &= PyModule_AddIntConstant(m, "CHECK_DIFFERS", YRIG_CHECK_DIFFERS) == 0;
    ok &= PyModule_AddIntConstant(m, "CHECK_NOT_RUN", YRIG_CHECK_NOT_RUN) == 0;
    /* ysp/input.h tiers, the source()'s tier */
    ok &= PyModule_AddIntConstant(m, "TIER_UNKNOWN", YIN_TIER_UNKNOWN) == 0;
    ok &= PyModule_AddIntConstant(m, "TIER_1", YIN_TIER_1) == 0;
    ok &= PyModule_AddIntConstant(m, "TIER_2", YIN_TIER_2) == 0;
    ok &= PyModule_AddIntConstant(m, "TIER_3", YIN_TIER_3) == 0;
    ok &= PyModule_AddIntConstant(m, "TIER_SIM", YIN_TIER_SIM) == 0;
    if (!ok) goto fail;
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
