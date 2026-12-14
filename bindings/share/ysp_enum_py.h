/* ysp_enum_py.h - the Python side of the enum tables (bindings/share/ysp_enum.h)
 *
 * Not a library header: the Python extensions include it after Python.h.
 * For each table entry a module keeps a ysp_penum: the class and its members
 * by value, made at import, so that a result costs a lookup, not a call into
 * enum.
 *
 *   ysp_penum_init(p, d, m, self, enum_mod)  the module named self makes the
 *       class when it owns the table (d->owner), and adds it to m; else it
 *       imports the owner and takes the owner's class, and does not add it:
 *       a class has one import path (docs/bindings.md, "Shared sets").
 *   ysp_penum_arg(p, o, what, &v)  an argument: a member of the class only.
 *       A bare int, a str, a bool or a member of another enum raises
 *       TypeError naming the class.
 *   ysp_penum_out(p, v)  a result: the member, or the int itself for a value
 *       outside the table (a header newer than the table), which still
 *       compares equal to a member of that value.
 *
 * Every function is static. Public domain / MIT-0, as the headers.
 */
#ifndef YSP_ENUM_PY_H
#define YSP_ENUM_PY_H

#include "ysp_enum.h"
#include <string.h>

/* The largest table of members by value; a set with a wider span looks a
 * member up through the class at each result. */
#define YSP_PENUM_SPAN 4096

typedef struct ysp_penum {
    const ysp_enum* d;
    PyObject*       cls;   /* a strong reference                       */
    PyObject**      by;    /* by[v - lo]; NULL for a gap, or no table  */
    int             lo, count;
} ysp_penum;

/* by[] from the class: every member now; an IntFlag's combinations of bits
 * at their first result (ysp_penum_out). Making all of them at import cost
 * ysp.response 15.5 ms of its import for two sets of 11 and 12 bits (Linux
 * desktop, CPython 3.12, 2026-12-14), against about 1 ms for a module
 * without such a set. */
YSP_ENUM_FN int ysp_penum__table(ysp_penum* p) {
    const ysp_enum* d = p->d;
    int i, lo = 0, hi = 0, mask = 0;
    for (i = 0; i < d->n; i++) {
        int v = d->m[i].value;
        if (i == 0 || v < lo) lo = v;
        if (i == 0 || v > hi) hi = v;
        mask |= v;
    }
    if (d->kind & YSP_ENUM_FLAG) { lo = 0; hi = mask; }
    p->lo = lo;
    p->count = hi - lo + 1;
    if (p->count > YSP_PENUM_SPAN || p->count < 1) { p->count = 0; return 0; }
    p->by = (PyObject**)PyMem_Calloc((size_t)p->count, sizeof(PyObject*));
    if (!p->by) { PyErr_NoMemory(); return -1; }
    for (i = 0; i < p->count; i++) {
        int v = lo + i;
        if (!ysp_enum_name(d, v)) continue;   /* a gap in the values, or a combination of flags */
        p->by[i] = PyObject_CallFunction(p->cls, "i", v);
        if (!p->by[i]) return -1;
    }
    return 0;
}

/* The class from the table: enum.IntEnum or enum.IntFlag through the
 * functional API, the members upper case. */
YSP_ENUM_FN int ysp_penum__make(ysp_penum* p, PyObject* m, PyObject* enum_mod) {
    const ysp_enum* d = p->d;
    PyObject *base, *members, *args, *kwargs, *cls, *doc;
    int i;
    base = PyObject_GetAttrString(enum_mod, (d->kind & YSP_ENUM_FLAG) ? "IntFlag" : "IntEnum");
    if (!base) return -1;
    members = PyList_New(d->n);
    for (i = 0; members && i < d->n; i++) {
        char up[40];
        PyObject* t;
        ysp_enum_upper(d->m[i].name, up, sizeof up);
        t = Py_BuildValue("(si)", up, d->m[i].value);
        if (!t) { Py_CLEAR(members); break; }
        PyList_SetItem(members, i, t);
    }
    args = members ? Py_BuildValue("(sO)", d->cls, members) : NULL;
    kwargs = Py_BuildValue("{s:s,s:s}", "module", d->owner, "qualname", d->cls);
    cls = args && kwargs ? PyObject_Call(base, args, kwargs) : NULL;
    Py_DECREF(base);
    Py_XDECREF(members);
    Py_XDECREF(args);
    Py_XDECREF(kwargs);
    if (!cls) return -1;
    doc = PyUnicode_FromString(d->doc);
    if (!doc || PyObject_SetAttrString(cls, "__doc__", doc) < 0) { Py_XDECREF(doc); Py_DECREF(cls); return -1; }
    Py_DECREF(doc);
    p->cls = cls;
    Py_INCREF(cls);
    if (PyModule_AddObject(m, d->cls, cls) < 0) { Py_DECREF(cls); return -1; }
    return 0;
}

/* The owner's class. The owner must have every member this module's table
 * has, under the same name: an older owner fails here, at the import, with
 * the distribution to upgrade, not later at a call. */
YSP_ENUM_FN int ysp_penum__import(ysp_penum* p, const char* self, PyObject* enum_mod) {
    const ysp_enum* d = p->d;
    char dist[64];
    PyObject *mod, *cls, *base;
    size_t k;
    int i, is;
    for (k = 0; d->owner[k] && k + 1 < sizeof dist; k++) dist[k] = d->owner[k] == '.' ? '-' : d->owner[k];
    dist[k] = '\0';
    mod = PyImport_ImportModule(d->owner);
    if (!mod) {
        if (PyErr_ExceptionMatches(PyExc_ImportError)) {
            PyObject *t, *v, *tb;
            PyErr_Fetch(&t, &v, &tb);
            PyErr_NormalizeException(&t, &v, &tb);
            PyErr_Format(PyExc_ImportError, "%s needs %s (the %s distribution) for %s.%s: %S", self, d->owner, dist,
                         d->owner, d->cls, v ? v : Py_None);
            Py_XDECREF(t);
            Py_XDECREF(v);
            Py_XDECREF(tb);
        }
        return -1;
    }
    cls = PyObject_GetAttrString(mod, d->cls);
    Py_DECREF(mod);
    if (!cls) {
        PyErr_Clear();
        PyErr_Format(PyExc_ImportError, "%s needs %s.%s: the installed %s is too old", self, d->owner, d->cls, dist);
        return -1;
    }
    base = PyObject_GetAttrString(enum_mod, (d->kind & YSP_ENUM_FLAG) ? "IntFlag" : "IntEnum");
    is = base && PyType_Check(cls) ? PyObject_IsSubclass(cls, base) : 0;
    Py_XDECREF(base);
    if (is <= 0) {
        if (is == 0) {
            PyErr_Clear();
            PyErr_Format(PyExc_ImportError, "%s needs %s.%s to be an enum.%s", self, d->owner, d->cls,
                         (d->kind & YSP_ENUM_FLAG) ? "IntFlag" : "IntEnum");
        }
        Py_DECREF(cls);
        return -1;
    }
    for (i = 0; i < d->n; i++) {
        char up[40];
        PyObject *mem = PyObject_CallFunction(cls, "i", d->m[i].value), *nm = NULL;
        int same = 0;
        ysp_enum_upper(d->m[i].name, up, sizeof up);
        if (mem) nm = PyObject_GetAttrString(mem, "name");
        if (nm && PyUnicode_Check(nm)) same = PyUnicode_CompareWithASCIIString(nm, up) == 0;
        Py_XDECREF(mem);
        Py_XDECREF(nm);
        if (!same) {
            PyErr_Clear();
            PyErr_Format(PyExc_ImportError, "%s needs %s.%s.%s = %d: upgrade %s", self, d->owner, d->cls, up,
                         d->m[i].value, dist);
            Py_DECREF(cls);
            return -1;
        }
    }
    p->cls = cls;
    return 0;
}

YSP_ENUM_FN int ysp_penum_init(ysp_penum* p, const ysp_enum* d, PyObject* m, const char* self, PyObject* enum_mod) {
    memset(p, 0, sizeof *p);
    p->d = d;
    if (strcmp(d->owner, self) == 0 ? ysp_penum__make(p, m, enum_mod) < 0 : ysp_penum__import(p, self, enum_mod) < 0)
        return -1;
    return ysp_penum__table(p);
}

/* A result's member (new reference). An IntFlag's combination is made at
 * its first result and kept in by[] (the GIL serializes the fill). */
YSP_ENUM_FN PyObject* ysp_penum_out(const ysp_penum* p, long v) {
    long i = v - p->lo;
    if (p->by) {
        if (i >= 0 && i < p->count) {
            if (!p->by[i] && (p->d->kind & YSP_ENUM_FLAG)) {
                PyObject* o = PyObject_CallFunction(p->cls, "l", v);
                if (!o) return NULL;
                p->by[i] = o;   /* by points at non-const storage; p is const for the callers */
            }
            if (p->by[i]) {
                Py_INCREF(p->by[i]);
                return p->by[i];
            }
        }
    } else if (ysp_enum_has(p->d, (int)v)) {
        PyObject* o = PyObject_CallFunction(p->cls, "l", v);
        if (o) return o;
        PyErr_Clear();
    }
    return PyLong_FromLong(v);
}

/* As ysp_penum_out, with None for the field's "not known" value. */
YSP_ENUM_FN PyObject* ysp_penum_out_opt(const ysp_penum* p, long v, long none) {
    if (v == none) Py_RETURN_NONE;
    return ysp_penum_out(p, v);
}

/* An argument: a member of the class only. A member's value of an owner
 * newer than this module's table is refused: the C call would not know it. */
YSP_ENUM_FN int ysp_penum_arg(const ysp_penum* p, PyObject* o, const char* what, int* out) {
    int is = PyObject_IsInstance(o, p->cls);
    long v;
    if (is < 0) return -1;
    if (!is) {
        PyObject* tn = PyObject_GetAttrString((PyObject*)Py_TYPE(o), "__name__");
        if (!tn) return -1;
        PyErr_Format(PyExc_TypeError, "%s: expected %s.%s, got %S", what, p->d->owner, p->d->cls, tn);
        Py_DECREF(tn);
        return -1;
    }
    v = PyLong_AsLong(o);
    if (v == -1 && PyErr_Occurred()) return -1;
    if (v < -2147483647L - 1 || v > 2147483647L || !ysp_enum_has(p->d, (int)v)) {
        PyErr_Format(PyExc_ValueError, "%s: %R is not known to this build (its table is older than %s's)", what, o,
                     p->d->owner);
        return -1;
    }
    *out = (int)v;
    return 0;
}

/* An optional argument: omitted (NULL) keeps *out. None is refused as any
 * other non-member: the default has one spelling, leaving the argument out. */
YSP_ENUM_FN int ysp_penum_arg_opt(const ysp_penum* p, PyObject* o, const char* what, int* out) {
    if (!o) return 0;
    return ysp_penum_arg(p, o, what, out);
}

#endif /* YSP_ENUM_PY_H */
