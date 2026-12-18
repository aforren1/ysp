/* ysp_rigfile_ext.c - CPython extension wrapping ysp/rigfile.h (module ysp.rigfile)
 *
 *     import ysp.rigfile as yrig, ysp.device as yd, ysp.eye as ye, ysp.dpx as ydpx
 *     prof = yrig.load()                       # the user's profile.json
 *     for note in prof.notes: print(note)     # what the checks found
 *     print(prof.hash)                         # for the data file's header
 *     trig = yd.Device(**prof.desc("trig"))    # the role's device
 *     resp = yd.Device(**prof.desc("resp"))
 *     print(prof.source(resp)["tier"])         # Tier.T1 only with checked bounds
 *     eye = ye.Tracker(**prof.desc("eye"))     # an eye role: Tracker's arguments
 *     vp = ydpx.Dpx(**prof.desc("vpixx"))      # a dpx role: Dpx's arguments
 *     vp.pixel_mode(prof.role("vpixx")["dpx"]["pixel_mode"])
 *
 * The rig profile is one distribution and the device layers others: a
 * role's device opens through Profile.desc(), a dict of the keyword
 * arguments of ysp.device.Device, ysp.eye.Tracker or ysp.dpx.Dpx
 * (yrig_desc(), yrig_eye_desc(), yrig_dpx_desc()), so no extension links
 * another. yrig_open_device() is yrig_desc() and ydev_open() with the role
 * in the message, and is not bound: Device(**prof.desc(role)) is the same
 * call. yrig_dpx_setup() needs the open ydpx_dev, which ysp.dpx holds: the
 * caller makes its calls (pixel_mode(), orient()) with the role's values.
 *
 * ENUMS: a value another module takes is that module's member, so desc()
 * and role() pass straight in (docs/bindings.md, "Shared sets"): a box
 * family is ysp.box.Family, a source's kind and tier ysp.input's, an eye
 * role's backend and clock ysp.eye's, a dpx role's pixel_mode and model
 * ysp.dpx's. ysp-box and ysp-input are dependencies; ysp.eye and ysp.dpx
 * are imported at the first eye or dpx role read, so a rig without them
 * needs neither, and reading such a role without the distribution raises
 * ImportError naming it. This module's own sets (Family of the other
 * headers, Check, ErrorCode, Units, SignalDevice, Adapter) are in
 * ysp_rigfile_bind.h, which the MEX binding reads too.
 *
 * UNITS: every time is float seconds; the C struct keeps int64 ns. Lengths
 * are mm, as in the file.
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030B0000
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

/* ysp/eye.h and ysp/dpx.h first, declarations only: ysp/rigfile.h then
 * defines its glue, yrig_eye_desc() and yrig_dpx_desc() */
#include "ysp/eye.h"
#include "ysp/dpx.h"
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"
#include "ysp_enum_py.h"
#include "ysp_input_enums.h"
#include "ysp_box_enums.h"
#include "ysp_rigfile_bind.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>

/* .0 of 0.11.1: desc() of an eyelink role gives eyelink_restore, ysp-eye 0.8.0's name for the list (2026-12-16).
 * .0 of 0.11.0: role()['eye'] has commands and restore, desc() of an eye role passes them to ysp.eye.Tracker
 * (ysp-eye 0.7.0) (2026-12-16). .1 of 0.9.0: the CPython 3.11 floor (2026-12-15). .0 of 0.9.0: role()['eye']['edf'] (2026-12-15).
 * .2 of 0.8.0: the CPython 3.11 floor (2026-12-15), on its branch. .1 of 0.8.0: desc() of a webcam role, with its cam settings (yrig_eye_cam_desc(); ysp-eye 0.5.1.1
 * binds the webcam) (2026-12-15). .0: the mouse and webcam families; role()['eye'] has camera, camera_size, threads, workers
 * and cpus (2026-12-14). Before, on 0.7.0: */
/* .2: a source's kind may be Kind.user(n) (2026-12-14); .1: binding change 1, enums as members only,
 * desc() for eye and dpx roles, the stub (2026-12-14) */
#define RG_VERSION YRIG_VERSION_STRING ".0"

static PyObject* RgError;
static PyObject* RgMissing;
static PyObject* RgFolder;
static PyObject* RgProfileType;

typedef struct {
    PyObject_HEAD
    yrig_profile* p;      /* calloc'd: about 110 KB */
} ProfileObject;

#define PROF(self) (((ProfileObject*)(self))->p)

/* ---- enums ------------------------------------------------------------------ */

enum { RG_FAMILY, RG_CHECK, RG_ERR, RG_UNITS, RG_SIGDEV, RG_ADAPTER, RG_EYE, RG_BOX_FAMILY, RG_KIND, RG_TIER, RG_N_ENUMS };
static const ysp_enum* const rg_sets[RG_N_ENUMS] = { &yrb_family, &yrb_check, &yrb_err, &yrb_units, &yrb_sigdev,
                                                     &yrb_adapter, &yrb_eye, &ysp_box_family, &ysp_input_kind, &ysp_input_tier };
static ysp_penum rg_enum[RG_N_ENUMS];

/* ysp.eye's and ysp.dpx's classes, imported at the first eye or dpx role:
 * a rig without them needs neither distribution. */
enum { RG_BACKEND, RG_CLOCK, RG_PIXEL, RG_MODEL, RG_N_LAZY };
static const ysp_enum* const rg_lazy_sets[RG_N_LAZY] = { &yrb_backend, &yrb_clock, &yrb_pixel, &yrb_model };
static ysp_penum rg_lazy[RG_N_LAZY];
static int rg_lazy_ready[RG_N_LAZY];

/* NULL with ImportError naming the distribution when it is not installed. */
static ysp_penum* rg_lazy_get(int k) {
    PyObject* enum_mod;
    int rc;
    if (rg_lazy_ready[k]) return &rg_lazy[k];
    enum_mod = PyImport_ImportModule("enum");
    if (!enum_mod) return NULL;
    rc = ysp_penum_init(&rg_lazy[k], rg_lazy_sets[k], NULL, "ysp.rigfile", enum_mod);
    Py_DECREF(enum_mod);
    if (rc < 0) {
        int i;
        if (rg_lazy[k].by)
            for (i = 0; i < rg_lazy[k].count; i++) Py_CLEAR(rg_lazy[k].by[i]);
        PyMem_Free(rg_lazy[k].by);
        Py_CLEAR(rg_lazy[k].cls);
        memset(&rg_lazy[k], 0, sizeof rg_lazy[k]);
        return NULL;
    }
    rg_lazy_ready[k] = 1;
    return &rg_lazy[k];
}

static PyObject* rg_lazy_out(int k, long v) {
    ysp_penum* e = rg_lazy_get(k);
    return e ? ysp_penum_out(e, v) : NULL;
}

/* A role's family: a ysp.box.Family member for a box device, else a
 * Family member. */
static PyObject* rg_family_out(int family) {
    return ysp_penum_out(&rg_enum[yrb_family_set(family) == &ysp_box_family ? RG_BOX_FAMILY : RG_FAMILY], family);
}

/* An error with (message, code) as its args: Missing for no file, Folder
 * for a refused rig folder, Error for the rest. */
static PyObject* rg_fail(int code, const char* msg) {
    PyObject* exc = code == YRIG_ERR_MISSING ? RgMissing : code == YRIG_ERR_FOLDER ? RgFolder : RgError;
    PyObject* v = Py_BuildValue("(sN)", msg && msg[0] ? msg : "ysp_rig: error", ysp_penum_out(&rg_enum[RG_ERR], code));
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
        return Py_BuildValue("{s:i,s:N,s:N,s:N,s:N,s:s,s:s,s:N}", "n", (int)lb->n, "p5", rg_s(lb->p5_ns),
                             "median", rg_s(lb->median_ns), "p95", rg_s(lb->p95_ns), "max", rg_s(lb->max_ns),
                             "date", lb->date, "sha256", lb->sha256, "check", ysp_penum_out(&rg_enum[RG_CHECK], lb->check));
    return Py_BuildValue("{s:i,s:N,s:N,s:L,s:L,s:s,s:s,s:N}", "n", (int)lb->n, "lo", rg_s(lb->lo_ns),
                         "hi", rg_s(lb->hi_ns), "lo_ns", (long long)lb->lo_ns, "hi_ns", (long long)lb->hi_ns,
                         "date", lb->date, "sha256", lb->sha256, "check", ysp_penum_out(&rg_enum[RG_CHECK], lb->check));
}

static PyObject* rg_opt_s(int64_t ns) {
    if (ns < 0) Py_RETURN_NONE;
    return rg_s(ns);
}

static PyObject* rg_opt_i(int32_t v) {
    if (v <= 0) Py_RETURN_NONE;
    return PyLong_FromLong((long)v);
}

static int rg_put(PyObject* d, const char* k, PyObject* v);

/* A yrig_eye line list (commands, restore) as a list of str; empty lines
 * are none, as ysp/eye.h reads them. */
static PyObject* rg_lines(const char* s) {
    PyObject* l = PyList_New(0);
    while (l && *s) {
        size_t n = strcspn(s, "\n");
        if (n) {
            PyObject* v = PyUnicode_FromStringAndSize(s, (Py_ssize_t)n);
            if (!v || PyList_Append(l, v) < 0) {
                Py_XDECREF(v);
                Py_CLEAR(l);
                break;
            }
            Py_DECREF(v);
        }
        s += n + (s[n] == '\n');
    }
    return l;
}

/* None off the eye families, so a caller can test the family by the key. */
static PyObject* rg_eye(const yrig_role* r) {
    PyObject *clock, *size, *cpus, *out;
    int c;
    if (!YRIG__EYE(r->family_id)) Py_RETURN_NONE;
    if (!(cpus = PyList_New(0))) return NULL;
    for (c = 0; c < 1024; c++) {
        PyObject* v;
        if (!(r->eye.cpus[c / 64] & ((uint64_t)1 << (c % 64)))) continue;
        if (!(v = PyLong_FromLong(c)) || PyList_Append(cpus, v) < 0) {
            Py_XDECREF(v);
            Py_DECREF(cpus);
            return NULL;
        }
        Py_DECREF(v);
    }
    if (r->eye.cam_w > 0 && r->eye.cam_h > 0) size = Py_BuildValue("(ii)", (int)r->eye.cam_w, (int)r->eye.cam_h);
    else {
        size = Py_None;
        Py_INCREF(size);
    }
    if (!size) { Py_DECREF(cpus); return NULL; }
    clock = rg_lazy_out(RG_CLOCK, r->eye.clock == YRIG_CLOCK_SDK ? YEYE_CLOCK_SDK : YEYE_CLOCK_BRACKET);
    if (!clock) { Py_DECREF(cpus); Py_DECREF(size); return NULL; }
    /* edf: the option as the profile spells it, true unless an eyelink
     * role turns the file off */
    out = Py_BuildValue("{s:s,s:i,s:s,s:N,s:N,s:O,s:s,s:N,s:N,s:N,s:N,s:O}", "host", r->eye.host, "port", (int)r->eye.port,
                        "serial", r->eye.serial, "clock", clock, "max_width", rg_opt_s(r->eye.max_width_ns), "tcp",
                        r->eye.tcp ? Py_True : Py_False, "camera", r->eye.camera, "camera_size", size, "threads",
                        rg_opt_i(r->eye.threads), "workers", rg_opt_i(r->eye.workers), "cpus", cpus, "edf",
                        r->eye.edf_off ? Py_False : Py_True);
    /* 0.11.0: [] when not stated, on every eye family */
    if (out && (rg_put(out, "commands", rg_lines(r->eye.commands)) < 0 || rg_put(out, "restore", rg_lines(r->eye.restore)) < 0))
        Py_CLEAR(out);
    return out;
}

static PyObject* rg_dpx(const yrig_role* r) {
    const yrig_dpx* d = &r->dpx;
    PyObject *din, *pixel, *model;
    int mv;
    if (r->family_id != YRIG_FAMILY_DPX) Py_RETURN_NONE;
    pixel = rg_lazy_out(RG_PIXEL, yrb_pixel_value(d->pixel_mode));
    if (!pixel) return NULL;
    mv = yrb_model_value(d->model);
    model = mv < 0 ? (Py_INCREF(Py_None), Py_None) : rg_lazy_out(RG_MODEL, mv);
    if (!model) { Py_DECREF(pixel); return NULL; }
    if (d->din_set) {
        din = Py_BuildValue("{s:k,s:k,s:k}", "box", (unsigned long)d->box_bits, "sync", (unsigned long)d->sync_bits,
                            "active_low", (unsigned long)d->active_low);
        if (!din) { Py_DECREF(pixel); Py_DECREF(model); return NULL; }
    } else {
        din = Py_None;
        Py_INCREF(din);
    }
    return Py_BuildValue("{s:N,s:N,s:O,s:N,s:O,s:O}", "model", model, "din", din, "debounce",
                         d->debounce ? Py_True : Py_False, "pixel_mode", pixel, "rear", d->rear ? Py_True : Py_False,
                         "ceiling", d->ceiling ? Py_True : Py_False);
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
    return Py_BuildValue("{s:s,s:N,s:s,s:k,s:O,s:N,s:N,s:N,s:N,s:N,s:N,s:N}", "name", r->name, "family",
                         rg_family_out(r->family_id), "key", r->key, "baud", (unsigned long)r->baud,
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

/* A key the dict gets only when the value is set: v is stolen. */
static int rg_put(PyObject* d, const char* k, PyObject* v) {
    int rc;
    if (!v) return -1;
    rc = PyDict_SetItemString(d, k, v);
    Py_DECREF(v);
    return rc;
}

/* Tracker's cam= for a webcam role (yrig_eye_cam_desc()): only what the
 * rig names, so the rest stays ysp.eye's default; model_dir and the
 * calibration's settings are the caller's to add. */
static PyObject* rg_desc_cam(yrig_profile* p, const char* name) {
    yeye_cam_desc c;
    char err[256];
    PyObject *out, *cpus = NULL;
    int rc, k;
    memset(&c, 0, sizeof c);
    err[0] = '\0';
    rc = yrig_eye_cam_desc(p, name, &c, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    if (!(out = PyDict_New())) return NULL;
    if ((c.max_w > 0 && (rg_put(out, "max_w", PyLong_FromLong(c.max_w)) < 0 || rg_put(out, "max_h", PyLong_FromLong(c.max_h)) < 0)) ||
        (c.threads > 0 && rg_put(out, "threads", PyLong_FromLong(c.threads)) < 0) ||
        (c.workers > 0 && rg_put(out, "workers", PyLong_FromLong(c.workers)) < 0) ||
        (c.ppd > 0.0f && rg_put(out, "ppd", PyFloat_FromDouble(c.ppd)) < 0))
        goto fail;
    for (k = 0; k < 1024; k++) {
        if (!(c.cpus[k / 64] >> (k % 64) & 1u)) continue;
        if (!cpus && !(cpus = PyList_New(0))) goto fail;
        {
            PyObject* n = PyLong_FromLong(k);
            if (!n || PyList_Append(cpus, n) < 0) { Py_XDECREF(n); goto fail; }
            Py_DECREF(n);
        }
    }
    if (cpus) {
        rc = PyDict_SetItemString(out, "cpus", cpus);
        Py_CLEAR(cpus);
        if (rc < 0) goto fail;
    }
    return out;
fail:
    Py_XDECREF(cpus);
    Py_DECREF(out);
    return NULL;
}

/* The keyword arguments of ysp.eye.Tracker for an eye role (yrig_eye_desc()). */
static PyObject* rg_desc_eye(yrig_profile* p, const char* name) {
    yeye_desc d;
    char err[256];
    PyObject *out, *backend, *clock;
    int rc;
    memset(&d, 0, sizeof d);
    err[0] = '\0';
    rc = yrig_eye_desc(p, name, &d, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    backend = rg_lazy_out(RG_BACKEND, d.backend);
    clock = backend ? rg_lazy_out(RG_CLOCK, d.clock) : NULL;
    if (!clock) { Py_XDECREF(backend); return NULL; }
    out = Py_BuildValue("{s:N,s:i,s:s,s:N,s:O}", "backend", backend, "port", (int)d.port, "role", d.role ? d.role : "",
                        "clock", clock, "neon_tcp", d.neon_tcp ? Py_True : Py_False);
    if (!out) return NULL;
    /* the Tracker's own default where the rig names none; the mouse has no
     * address */
    if ((d.address && rg_put(out, "address", PyUnicode_FromString(d.address)) < 0) || (d.serial && rg_put(out, "serial", PyUnicode_FromString(d.serial)) < 0) ||
        (d.max_width_ns > 0 && rg_put(out, "max_width", rg_s(d.max_width_ns)) < 0) ||
        (d.commands && rg_put(out, "commands", rg_lines(d.commands)) < 0) || (d.eyelink_restore && rg_put(out, "eyelink_restore", rg_lines(d.eyelink_restore)) < 0)) {
        Py_DECREF(out);
        return NULL;
    }
    if (d.backend == YEYE_BACKEND_WEBCAM && rg_put(out, "cam", rg_desc_cam(p, name)) < 0) {
        Py_DECREF(out);
        return NULL;
    }
    return out;
}

/* The keyword arguments of ysp.dpx.Dpx for a dpx role (yrig_dpx_desc()).
 * The trigger width (trigger_width_ns) has no Dpx argument: it is
 * role()['pulse'], for Dpx.pulse(). */
static PyObject* rg_desc_dpx(yrig_profile* p, const char* name) {
    ydpx_desc d;
    char err[256];
    PyObject* out;
    int rc;
    memset(&d, 0, sizeof d);
    err[0] = '\0';
    rc = yrig_dpx_desc(p, name, &d, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    out = Py_BuildValue("{s:s,s:s,s:O}", "role", d.role ? d.role : "", "key", d.key ? d.key : "dpx:", "debounce",
                        d.debounce ? Py_True : Py_False);
    if (out && d.din_custom &&
        (rg_put(out, "box_bits", PyLong_FromUnsignedLong(d.box_bits)) < 0 ||
         rg_put(out, "sync_bits", PyLong_FromUnsignedLong(d.sync_bits)) < 0 ||
         rg_put(out, "active_low", PyLong_FromUnsignedLong(d.active_low)) < 0)) {
        Py_DECREF(out);
        return NULL;
    }
    return out;
}

/* The keyword arguments of the class that opens the role: ysp.device.Device
 * (yrig_desc()), ysp.eye.Tracker or ysp.dpx.Dpx. */
static PyObject* Profile_desc(PyObject* self, PyObject* args) {
    const char* name;
    yrig_profile* p = rg_prof(self);
    const yrig_role* r;
    ydev_desc d;
    char err[256];
    int rc;
    PyObject* out;
    if (!p || !PyArg_ParseTuple(args, "s", &name)) return NULL;
    r = yrig_find(p, name);
    if (r && YRIG__EYE(r->family_id)) return rg_desc_eye(p, name);
    if (r && r->family_id == YRIG_FAMILY_DPX) return rg_desc_dpx(p, name);
    memset(&d, 0, sizeof d);
    err[0] = '\0';
    rc = yrig_desc(p, name, &d, err, sizeof err);
    if (rc != YRIG_OK) return rg_fail(rc, err);
    out = Py_BuildValue("{s:s,s:N,s:s,s:k,s:O}", "role", d.role, "family", ysp_penum_out(&rg_enum[RG_BOX_FAMILY], d.family),
                        "key", d.key, "baud", (unsigned long)d.baud, "latched", d.latched ? Py_True : Py_False);
    if (out && d.pulse_ns > 0 && rg_put(out, "pulse", rg_s(d.pulse_ns)) < 0) {
        Py_DECREF(out);
        return NULL;
    }
    return out;
}

static PyObject* rg_source(const yin_source* s) {
    return Py_BuildValue("{s:N,s:N,s:O,s:k,s:N,s:N,s:L,s:L,s:s}", "kind", ysp_penum_out(&rg_enum[RG_KIND], s->kind),
                         "tier", ysp_penum_out(&rg_enum[RG_TIER], s->tier), "partial", s->partial ? Py_True : Py_False,
                         "device", (unsigned long)s->device, "lo", rg_s(s->lo_ns),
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
    int is_box, is_other;
    if (!p || !PyArg_ParseTuple(args, "sOs", &role, &fam_o, &key)) return NULL;
    /* a family has one class: ysp.box.Family for a box device, Family for
     * the others; the two hold different values */
    if ((is_box = PyObject_IsInstance(fam_o, rg_enum[RG_BOX_FAMILY].cls)) < 0 ||
        (is_other = PyObject_IsInstance(fam_o, rg_enum[RG_FAMILY].cls)) < 0)
        return NULL;
    if (!is_box && !is_other) {
        PyObject* tn = PyObject_GetAttrString((PyObject*)Py_TYPE(fam_o), "__name__");
        if (!tn) return NULL;
        PyErr_Format(PyExc_TypeError, "family: expected ysp.box.Family or ysp.rigfile.Family, got %S", tn);
        Py_DECREF(tn);
        return NULL;
    }
    if (ysp_penum_arg(&rg_enum[is_box ? RG_BOX_FAMILY : RG_FAMILY], fam_o, "family", &fam) < 0) return NULL;
    rc = yrig_bind(p, role, fam, key);
    if (rc == YRIG_ERR_FULL) return rg_fail(rc, "bind: the profile has 32 roles (YRIG_MAX_ROLES)");
    if (rc == YRIG_ERR_FORMAT) {
        int i;
        for (i = 0; i < p->n_signals; i++)
            if (p->signal[i].adapter == YRIG_ADAPTER_EYE && strcmp(p->signal[i].role, role) == 0)
                return rg_fail(rc, "bind: an eye signal reads the role: an eye tracker family only, or remove the signal first");
    }
    if (rc != YRIG_OK)
        return rg_fail(rc, "bind: a role name of 1 to 31 of A-Z a-z 0-9 _ . -, a key below 160 bytes "
                           "of UTF-8 without a control character (an lsl key: no field, %XX decoded, with a control byte or both ' and "
                           "\"); 'lsl:', 'eyelink:', 'pupil_neon:', 'pupil_core:', 'dpx:', 'mouse:' "
                           "and 'webcam:' keys for their own family only, an eyelink key a dotted IPv4 address, a "
                           "pupil_neon or pupil_core key a host and port (IPv6 for pupil_core only), a dpx key below "
                           "80 bytes, a mouse key 'mouse:' alone, a webcam key a camera name below 128 bytes");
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
    PyObject* px_o;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "ddO", kw, &dist, &width, &px_o)) return NULL;
    /* an int, not a bool: True would be 1 px */
    if (!PyLong_Check(px_o) || PyBool_Check(px_o)) {
        PyErr_SetString(PyExc_TypeError, "width_px: an int");
        return NULL;
    }
    px = PyLong_AsLong(px_o);
    if (px == -1 && PyErr_Occurred()) return NULL;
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

static PyObject* Profile_set_audio(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "device", NULL };
    const char* dev;
    char err[512];
    int rc;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "s", kw, &dev)) return NULL;
    /* "" would clear it in C; here clear_audio() says so */
    if (!dev[0]) {
        PyErr_SetString(PyExc_ValueError, "set_audio: the rig profile: audio.device: must be 1 to 255 bytes");
        return NULL;
    }
    rc = yrig_set_audio(p, dev, err, sizeof err);
    if (rc == YRIG_OK) Py_RETURN_NONE;
    if (rc == YRIG_ERR_ARG || rc == YRIG_ERR_FORMAT) {
        PyErr_Format(PyExc_ValueError, "set_audio: %s", err);
        return NULL;
    }
    return rg_fail(rc, err);
}

static PyObject* Profile_clear_audio(PyObject* self, PyObject* Py_UNUSED(a)) {
    yrig_profile* p = rg_prof(self);
    if (!p) return NULL;
    memset(&p->audio, 0, sizeof p->audio);
    Py_RETURN_NONE;
}

static PyObject* Profile_set_monitor(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "name", "bounds", NULL };
    const char* name = NULL;
    PyObject* bo = Py_None;
    int32_t b[4];
    char err[512];
    int rc, k;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "|zO", kw, &name, &bo)) return NULL;
    if (bo != Py_None) {
        if (!PySequence_Check(bo) || PySequence_Size(bo) != 4) {
            if (!PyErr_Occurred()) PyErr_SetString(PyExc_TypeError, "bounds: (x, y, w, h), four ints");
            return NULL;
        }
        for (k = 0; k < 4; k++) {
            PyObject* v = PySequence_GetItem(bo, k);
            long x;
            if (!v) return NULL;
            /* an int, not a bool or a float: a pixel count */
            if (!PyLong_Check(v) || PyBool_Check(v)) {
                Py_DECREF(v);
                PyErr_SetString(PyExc_TypeError, "bounds: (x, y, w, h), four ints");
                return NULL;
            }
            x = PyLong_AsLong(v);
            Py_DECREF(v);
            if (x == -1 && PyErr_Occurred()) return NULL;
            /* the file's range is the reader's; this keeps the value in an int32 first */
            if (x < -2000000000L || x > 2000000000L) {
                PyErr_Format(PyExc_ValueError, "set_monitor: bounds[%d] %ld is out of range", k, x);
                return NULL;
            }
            b[k] = (int32_t)x;
        }
    }
    if ((!name || !name[0]) && bo == Py_None) {
        PyErr_SetString(PyExc_ValueError, "set_monitor: the rig profile: monitor: needs name, bounds or both "
                                          "(clear_monitor() removes it)");
        return NULL;
    }
    rc = yrig_set_monitor(p, name, bo != Py_None ? b : NULL, err, sizeof err);
    if (rc == YRIG_OK) Py_RETURN_NONE;
    if (rc == YRIG_ERR_ARG || rc == YRIG_ERR_FORMAT) {
        PyErr_Format(PyExc_ValueError, "set_monitor: %s", err);
        return NULL;
    }
    return rg_fail(rc, err);
}

static PyObject* Profile_clear_monitor(PyObject* self, PyObject* Py_UNUSED(a)) {
    yrig_profile* p = rg_prof(self);
    if (!p) return NULL;
    memset(&p->monitor, 0, sizeof p->monitor);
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
    const char* role;
    PyObject *units_o, *device_o = NULL, *pc, *bounds = Py_None, *late = Py_None;
    yrig_profile* p = rg_prof(self);
    yrig_signal old, *s;
    double xy[2], lo[2] = { 0, 0 }, hi[2] = { 0, 0 };
    int u = 0, dev = YRIG_DEVICE_ANY, existed;
    int64_t late_ns = -1;
    char err[512];
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "sOO|OOO", kw, &role, &units_o, &pc, &device_o, &bounds, &late))
        return NULL;
    if (ysp_penum_arg(&rg_enum[RG_UNITS], units_o, "units", &u) < 0 ||
        ysp_penum_arg_opt(&rg_enum[RG_SIGDEV], device_o, "device", &dev) < 0)
        return NULL;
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
    s->device = dev;
    s->per_count[0] = xy[0];
    s->per_count[1] = xy[1];
    s->bounded = bounds != Py_None;
    s->lo[0] = lo[0]; s->lo[1] = lo[1];
    s->hi[0] = hi[0]; s->hi[1] = hi[1];
    s->late_ns = late_ns;
    /* an eye signal made a raw mouse: the reader refuses its role and eye */
    s->role[0] = '\0';
    s->eye = 0;
    /* refused now, with the reader's message, not at the next save */
    if (rg_check(p, err, sizeof err) < 0) {
        if (existed) *s = old;
        else yrig_remove_signal(p, role);
        PyErr_Format(PyExc_ValueError, "set_signal: %s", err);
        return NULL;
    }
    Py_RETURN_NONE;
}

/* An eye adapter (rigfile.h v0.12.0): the same check as set_signal(). */
static PyObject* Profile_set_eye_signal(PyObject* self, PyObject* args, PyObject* kwds) {
    static char* kw[] = { "role", "tracker", "eye", "units", "late_s", NULL };
    const char *role, *tracker;
    PyObject *eye_o, *units_o, *late = Py_None;
    yrig_profile* p = rg_prof(self);
    yrig_signal old, *s;
    int u = 0, eye = 0, existed;
    int64_t late_ns = -1;
    char err[512];
    if (!p || !PyArg_ParseTupleAndKeywords(args, kwds, "ssOO|O", kw, &role, &tracker, &eye_o, &units_o, &late)) return NULL;
    if (ysp_penum_arg(&rg_enum[RG_EYE], eye_o, "eye", &eye) < 0 || ysp_penum_arg(&rg_enum[RG_UNITS], units_o, "units", &u) < 0)
        return NULL;
    if (late != Py_None) {
        double sec = PyFloat_AsDouble(late);
        if (PyErr_Occurred()) return NULL;
        if (!(sec >= 0.0 && sec <= 1.0)) {
            PyErr_SetString(PyExc_ValueError, "set_eye_signal: late_s is 0 to 1 (seconds) or None");
            return NULL;
        }
        late_ns = (int64_t)llround(sec * 1e9);
    }
    /* the struct holds 31 bytes: a longer name is not a role's, and the
     * reader's message says so */
    if (strlen(tracker) > 31) {
        PyErr_Format(PyExc_ValueError, "set_eye_signal: tracker \"%.40s\" is not a role name (1 to 31 of A-Z a-z 0-9 _ . -)", tracker);
        return NULL;
    }
    existed = yrig_find_signal(p, role) != NULL;
    s = yrig_add_signal(p, role);
    if (!s) {
        PyErr_Format(RgError, "set_eye_signal: \"%.40s\" is not a role name (1 to 31 of A-Z a-z 0-9 _ . -), or the profile has %d signals",
                     role, YRIG_MAX_SIGNALS);
        return NULL;
    }
    old = *s;
    s->adapter = YRIG_ADAPTER_EYE;
    s->units = u;
    s->device = YRIG_DEVICE_ANY;
    s->per_count[0] = s->per_count[1] = 1.0;
    s->bounded = false;
    s->lo[0] = s->lo[1] = s->hi[0] = s->hi[1] = 0.0;
    s->late_ns = late_ns;
    snprintf(s->role, sizeof s->role, "%s", tracker);
    s->eye = eye;
    if (rg_check(p, err, sizeof err) < 0) {
        if (existed) *s = old;
        else yrig_remove_signal(p, role);
        PyErr_Format(PyExc_ValueError, "set_eye_signal: %s", err);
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
    PyObject *from_o, *to_o;
    int f = 0, t = 0;
    yrig_profile* p = rg_prof(self);
    if (!p || !PyArg_ParseTuple(args, "OO", &from_o, &to_o)) return NULL;
    if (ysp_penum_arg(&rg_enum[RG_UNITS], from_o, "from_units", &f) < 0 ||
        ysp_penum_arg(&rg_enum[RG_UNITS], to_o, "to_units", &t) < 0)
        return NULL;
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
        bool eye = s->adapter == YRIG_ADAPTER_EYE;
        PyObject* b = s->bounded ? Py_BuildValue("{s:N,s:N}", "lo", rg_pair(s->lo), "hi", rg_pair(s->hi)) : (Py_INCREF(Py_None), Py_None);
        PyObject* late = s->late_ns >= 0 ? rg_s(s->late_ns) : (Py_INCREF(Py_None), Py_None);
        /* an eye signal has no scale and no mouse; a raw mouse no tracker */
        PyObject* pc = eye ? (Py_INCREF(Py_None), Py_None) : rg_pair(s->per_count);
        PyObject* dev = eye ? (Py_INCREF(Py_None), Py_None) : ysp_penum_out(&rg_enum[RG_SIGDEV], s->device);
        PyObject* tr = eye ? PyUnicode_FromString(s->role) : (Py_INCREF(Py_None), Py_None);
        PyObject* ey = eye ? ysp_penum_out(&rg_enum[RG_EYE], s->eye) : (Py_INCREF(Py_None), Py_None);
        PyObject* v = NULL;
        /* Py_BuildValue() takes the N references, on failure too */
        if (b && late && pc && dev && tr && ey)
            v = Py_BuildValue("{s:N,s:N,s:N,s:N,s:N,s:N,s:N,s:N}", "adapter", ysp_penum_out(&rg_enum[RG_ADAPTER], s->adapter), "units",
                              ysp_penum_out(&rg_enum[RG_UNITS], s->units), "per_count", pc, "device", dev, "bounds", b, "late", late,
                              "tracker", tr, "eye", ey);
        else {
            Py_XDECREF(b);
            Py_XDECREF(late);
            Py_XDECREF(pc);
            Py_XDECREF(dev);
            Py_XDECREF(tr);
            Py_XDECREF(ey);
        }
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
    return Py_BuildValue("{s:N,s:L,s:N,s:s,s:s,s:N}", "onset_offset", rg_s(d->onset_offset_ns),
                         "onset_offset_ns", (long long)d->onset_offset_ns, "latency", rg_lb(&d->latency, 1),
                         "calibration", d->calibration, "calibration_sha256", d->calibration_sha256,
                         "calibration_check", ysp_penum_out(&rg_enum[RG_CHECK], d->check));
}

static PyObject* Profile_get_view(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    (void)c;
    if (!p) return NULL;
    if (!p->view.set) Py_RETURN_NONE;
    return Py_BuildValue("{s:d,s:d,s:i}", "distance_mm", p->view.distance_mm, "width_mm", p->view.width_mm,
                         "width_px", (int)p->view.width_px);
}

static PyObject* Profile_get_audio(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    (void)c;
    if (!p) return NULL;
    if (!p->audio.set) Py_RETURN_NONE;
    return Py_BuildValue("{s:s}", "device", p->audio.device);
}

static PyObject* Profile_get_monitor(PyObject* self, void* c) {
    yrig_profile* p = rg_prof(self);
    const yrig_monitor* m;
    PyObject *name, *bounds;
    (void)c;
    if (!p) return NULL;
    m = &p->monitor;
    if (!m->set) Py_RETURN_NONE;
    if (m->name[0]) name = PyUnicode_FromString(m->name);
    else { name = Py_None; Py_INCREF(name); }
    if (!name) return NULL;
    if (m->has_bounds) bounds = Py_BuildValue("(iiii)", (int)m->x, (int)m->y, (int)m->w, (int)m->h);
    else { bounds = Py_None; Py_INCREF(bounds); }
    if (!bounds) { Py_DECREF(name); return NULL; }
    return Py_BuildValue("{s:N,s:N}", "name", name, "bounds", bounds);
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
      "run, or None), calibration (a file name), calibration_sha256, calibration_check (a Check).", NULL },
    { "view", Profile_get_view, NULL, "dict or None: distance_mm, width_mm, width_px (VIEWING GEOMETRY).", NULL },
    { "audio", Profile_get_audio, NULL,
      "dict or None: device, the sound device the program plays to (ysp/audio.h's desc.device; OUTPUTS).", NULL },
    { "monitor", Profile_get_monitor, NULL,
      "dict or None: name (str or None) and bounds ((x, y, w, h) or None), the display the program opens "
      "(ysp/screen.h's yscr_find_display(); OUTPUTS).", NULL },
    { "ppd", Profile_get_ppd, NULL, "Pixels per degree at the screen's center from view; 0 without one.", NULL },
    { "signals", Profile_get_signals, NULL,
      "dict {role: dict}: each signal role's adapter (an Adapter), units (Units), per_count (x, y), device "
      "(SignalDevice), bounds ({'lo': (x, y), 'hi': (x, y)} or None), late (seconds or None), tracker (the eye "
      "tracker's role) and eye (an Eye) (SIGNALS). A raw mouse has tracker and eye None; an eye signal has "
      "per_count, device and bounds None.", NULL },
    { "text", Profile_get_text, NULL, "The canonical JSON text (yrig_write).", NULL },
    { "hash", Profile_get_hash, NULL, "The SHA-256 of the canonical text, hex: name it in the data file's header.", NULL },
    { NULL }
};

static PyMethodDef Profile_methods[] = {
    { "role", Profile_role, METH_VARARGS,
      "role($self, name, /)\n--\n\n"
      "A dict: name, family (a ysp.box.Family for a box device, else a Family), key, baud (0: the family's), "
      "latched, ftdi_latency and pulse (seconds or None), buttons {code: name}, latency and bounds (dicts with times "
      "in seconds and check, a Check, or None), eye (host, port, serial ('' for any unit), clock (a ysp.eye.Clock), "
      "max_width in seconds or None, tcp, and the webcam's camera (the name; '' for the first), camera_size (w, h) or "
      "None, threads and workers (None: ysp.eye's default), cpus (a list), edf (False: the program opens no file on an "
      "EyeLink Host PC), commands and restore (lists of str, [] when not stated); None off the eye families) and dpx (model (a ysp.dpx.Model, None for any), "
      "din {box, sync, active_low} or None, debounce, pixel_mode (a ysp.dpx.PixelMode), rear, ceiling; None off "
      "dpx). Raises Missing for no such role; ImportError for an eye or dpx role without ysp-eye or ysp-dpx." },
    { "desc", Profile_desc, METH_VARARGS,
      "desc($self, role, /)\n--\n\n"
      "The keyword arguments of the class that opens the role: ysp.device.Device(**prof.desc('trig')) for a box "
      "device (role, family, key, baud, latched, and pulse when the rig fixes it); ysp.eye.Tracker for an eye "
      "tracker (backend, port, role, clock, neon_tcp, and address, serial, max_width, commands and eyelink_restore when the rig names them; "
      "the mouse's knobs are the caller's, ppd from the ppd property; a webcam role adds cam, a dict of what the "
      "rig names: max_w and max_h from camera_size, threads, workers, cpus, ppd; add model_dir); "
      "ysp.dpx.Dpx for a VPixx device (role, key, debounce, and box_bits, sync_bits, active_low when the rig "
      "names its DIN wiring; then call pixel_mode() and orient() with role()['dpx']). Raises Missing for no such "
      "role, Error for an unbound role or an lsl role (start it with ysp/net.h)." },
    { "source", Profile_source, METH_O,
      "source($self, role_or_device, /)\n--\n\n"
      "A dict: kind (a ysp.input.Kind), tier (a ysp.input.Tier), partial, device, lo, hi, lo_ns, hi_ns, note. "
      "Tier.T1 with the role's bounds only when its bounds file checked and its family maps a device clock; else "
      "Tier.UNKNOWN. With a ysp.device.Device, the device's family must be the role's." },
    { "bind", Profile_bind, METH_VARARGS,
      "bind($self, role, family, key, /)\n--\n\n"
      "Bind a role (added when new) to a device; drops its latency and bounds, which belonged to the old device, "
      "and options of another family. family: a ysp.box.Family, or a Family (lsl, eyelink, pupil_neon, "
      "pupil_core, dpx, mouse, webcam)." },
    { "remove", Profile_remove, METH_VARARGS,
      "remove($self, role, /)\n--\n\nRemove a role; True when it was there and went, False when there was none or an eye "
      "signal reads it (remove or change that signal first)." },
    { "set_view", (PyCFunction)(void (*)(void))Profile_set_view, METH_VARARGS | METH_KEYWORDS,
      "set_view($self, /, distance_mm, width_mm, width_px)\n--\n\nThe viewing geometry. It changes the hash." },
    { "clear_view", Profile_clear_view, METH_NOARGS, "clear_view($self, /)\n--\n\nNo viewing geometry." },
    { "set_audio", (PyCFunction)(void (*)(void))Profile_set_audio, METH_VARARGS | METH_KEYWORDS,
      "set_audio($self, /, device)\n--\n\n"
      "The sound device the program plays to: an id or a part of a name only one device has (ysp/audio.h's "
      "desc.device). Raises ValueError with the reader's message, and changes nothing, for a value the file "
      "refuses. It changes the hash." },
    { "clear_audio", Profile_clear_audio, METH_NOARGS, "clear_audio($self, /)\n--\n\nNo sound device: the OS's default." },
    { "set_monitor", (PyCFunction)(void (*)(void))Profile_set_monitor, METH_VARARGS | METH_KEYWORDS,
      "set_monitor($self, /, name=None, bounds=None)\n--\n\n"
      "The display the program opens: its name as yscr_displays() gives it, its desktop bounds (x, y, w, h), or "
      "both; every part given must match one display, and only one. Raises ValueError with the reader's message, "
      "and changes nothing, for a value the file refuses or neither part. It changes the hash." },
    { "clear_monitor", Profile_clear_monitor, METH_NOARGS, "clear_monitor($self, /)\n--\n\nNo display: the primary one." },
    { "set_signal", (PyCFunction)(void (*)(void))Profile_set_signal, METH_VARARGS | METH_KEYWORDS,
      "set_signal($self, /, role, units, per_count, device=ysp.rigfile.SignalDevice.ANY, bounds=None, late_s=None)\n--\n\n"
      "A raw mouse adapter for the signal role (added when new). units: a Units; per_count a number or (x, y); "
      "device a SignalDevice; bounds {'lo': (x, y), 'hi': (x, y)}. Raises ValueError, and changes nothing, for a "
      "value the file refuses (0, a range, ANY beside another mouse)." },
    { "set_eye_signal", (PyCFunction)(void (*)(void))Profile_set_eye_signal, METH_VARARGS | METH_KEYWORDS,
      "set_eye_signal($self, /, role, tracker, eye, units, late_s=None)\n--\n\n"
      "An eye adapter for the gaze signal role (added when new): the gaze of the role tracker, an eye tracker "
      "role of this profile. eye: an Eye; units: Units.DISPLAY_PX or Units.DEVICE. Raises ValueError, and changes "
      "nothing, for a value the file refuses (no such role, not an eye tracker, other units)." },
    { "set_option", Profile_set_option, METH_VARARGS,
      "set_option($self, role, name, value, /)\n--\n\n"
      "One option of the role, value as in the file: set_option('eye', 'clock', 'sdk'), set_option('io', 'din', "
      "{'box': 31, 'sync': 256, 'active_low': 31}); None removes it. Raises ValueError with the reader's message, "
      "and changes nothing, for a value the file refuses (another family's option, a range); Missing for no such "
      "role." },
    { "remove_signal", Profile_remove_signal, METH_VARARGS,
      "remove_signal($self, role, /)\n--\n\nRemove a signal role; whether it was there." },
    { "units_factor", Profile_units_factor, METH_VARARGS,
      "units_factor($self, from_units, to_units, /)\n--\n\n"
      "The factor between two Units: 1 for the same units, through view for two display units, else 0 (no "
      "conversion)." },
    { "save", (PyCFunction)(void (*)(void))Profile_save, METH_VARARGS | METH_KEYWORDS,
      "save($self, /, name=None)\n--\n\n"
      "Set written to now and write the profile to the user's rig folder (profile.json, or <name>.json), through "
      "a temporary file. Raises Folder when the folder is refused." },
    { "save_file", Profile_save_file, METH_VARARGS, "save_file($self, path, /)\n--\n\nThe same, to a path of your own." },
    { NULL }
};

static PyType_Slot Profile_slots[] = {
    { Py_tp_doc, (void*)"Profile(rig='rig')\n--\n\nA rig profile (ysp/rigfile.h). Profile(name) makes an empty one; "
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

static PyMethodDef module_methods[] = {
    { "load", (PyCFunction)(void (*)(void))mod_load, METH_VARARGS | METH_KEYWORDS,
      "load($module, /, name=None)\n--\n\n"
      "The user's rig profile (profile.json, or <name>.json for a machine with two rigs) from dir(), with every "
      "loopback file checked (Profile.notes). Raises Missing when there is none, Folder when the folder is "
      "refused (another user can write it), Error for a bad file (the message names the field, line and column)." },
    { "load_file", mod_load_file, METH_VARARGS,
      "load_file($module, path, /)\n--\n\nA profile anywhere; its loopback/ beside it." },
    { "parse", (PyCFunction)(void (*)(void))mod_parse, METH_VARARGS | METH_KEYWORDS,
      "parse($module, /, text, dir=None)\n--\n\nA profile from text; dir is the folder for the checks (None: none run)." },
    { "dir", mod_dir, METH_NOARGS,
      "dir($module, /)\n--\n\nThe user's rig folder (%APPDATA%\\ysp\\rig, ~/.config/ysp/rig). Raises Folder when refused." },
    { "path", (PyCFunction)(void (*)(void))mod_path, METH_VARARGS | METH_KEYWORDS,
      "path($module, /, name=None)\n--\n\ndir()/profile.json or dir()/<name>.json." },
    { NULL }
};

static PyModuleDef ysp_rigfile_module = {
    PyModuleDef_HEAD_INIT, "ysp.rigfile",
    "ysp/rigfile.h: the rig profile (devices per role, loopback results, viewing geometry).",
    -1, module_methods, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_rigfile(void) {
    PyObject *m = PyModule_Create(&ysp_rigfile_module), *enum_mod;
    int ok = 1, i;
    if (!m) return NULL;
    /* the enums first: the errors and the results use them */
    enum_mod = PyImport_ImportModule("enum");
    if (!enum_mod) goto fail;
    for (i = 0; i < RG_N_ENUMS; i++)
        if (ysp_penum_init(&rg_enum[i], rg_sets[i], m, "ysp.rigfile", enum_mod) < 0) { Py_DECREF(enum_mod); goto fail; }
    Py_DECREF(enum_mod);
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
    ok &= PyModule_AddIntConstant(m, "MAX_ROLES", YRIG_MAX_ROLES) == 0;
    if (!ok) goto fail;
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
