/* ysp_input_ext.c - CPython extension: ysp/input.h's shared enum classes (module ysp.input)
 *
 *     import ysp.input as yin
 *     yin.Kind.BOX, yin.EventType.PRESS, yin.EventFlag.DEVTICKS, yin.Tier.T1
 *
 * The classes that more than one binding gives: an event's kind, type,
 * flags and stamp, and a source's tier. ysp.box, ysp.device, ysp.rigfile,
 * ysp.dpx and ysp.eye import them from here and do not make their own, so a
 * member from one module passes to another (isinstance holds) and a type
 * checker sees one class (docs/bindings.md, "Shared sets"). The table is
 * bindings/share/ysp_input_enums.h, which the MEX files read too.
 *
 * Nothing else: ysp/input.h's adapters take SDL and OS events, which a
 * script does not hold.
 */
#ifndef Py_LIMITED_API
#define Py_LIMITED_API 0x030B0000
#endif
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "ysp/input.h"
#include "ysp_enum_py.h"
#include "ysp_input_enums.h"

static const ysp_enum* const in_sets[] = { &ysp_input_kind, &ysp_input_event_type, &ysp_input_event_flag,
                                           &ysp_input_tier };
#define IN_N_SETS ((int)(sizeof in_sets / sizeof in_sets[0]))
static ysp_penum in_enum[IN_N_SETS];

static PyModuleDef ysp_input_module = {
    PyModuleDef_HEAD_INIT, "ysp.input",
    "ysp/input.h's enum classes that the ysp bindings share: Kind, EventType, EventFlag, Tier.",
    -1, NULL, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_input(void) {
    PyObject *m, *enum_mod;
    int i;
    m = PyModule_Create(&ysp_input_module);
    if (!m) return NULL;
    enum_mod = PyImport_ImportModule("enum");
    if (!enum_mod) goto fail;
    for (i = 0; i < IN_N_SETS; i++)
        if (ysp_penum_init(&in_enum[i], in_sets[i], m, "ysp.input", enum_mod) < 0) { Py_DECREF(enum_mod); goto fail; }
    Py_DECREF(enum_mod);
    /* the header's version; a change to this binding alone adds a fourth number
     * (.2: the CPython 3.11 floor, 2026-12-15; .1: Kind.user(n), the caller's
     * kinds 9 to 15, 2026-12-14) */
    if (PyModule_AddStringConstant(m, "__version__", YIN_VERSION_STRING ".2") < 0) goto fail;
    return m;
fail:
    Py_DECREF(m);
    return NULL;
}
