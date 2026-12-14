/* ysp_mex_enum.h - the MEX side of the enum tables (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp_mex_util.h. An enum argument is
 * its lower-case name, matched without case; a number is refused with
 * PM_MOD:arg and the names listed. A scalar result is the name; a set of
 * flags is a 1 x n cell of names. 'constants' gives only the sets whose
 * values come in numeric arrays (YSP_ENUM_ARRAY): one struct per set, named
 * as the Python class, with the upper-case names as fields, so
 * c.Kind.BOX is ysp.input.Kind.BOX (docs/bindings.md, "One way: enums").
 *
 * A set with a caller-reserved range (ysp_enum.h) takes and gives its values
 * without a member as "user+n" (n from 1; "user" is the member), the name
 * of Python's Kind.user(n) in lower case. 'constants' has only the members.
 */
#ifndef YSP_MEX_ENUM_H
#define YSP_MEX_ENUM_H

#ifndef YSP_MEX_UTIL_H
#error "include ysp_mex_util.h before ysp_mex_enum.h"
#endif
#include "ysp_enum.h"

/* An enum argument: its name only. */
PM_FN int pm_enum_arg(const mxArray* a, const ysp_enum* e, const char* what) {
    char list[400];
    char* s;
    int v = 0;
    ysp_enum_list(e, list, sizeof list);
    if (!mxIsChar(a)) pm_err("arg", "%s: a name, one of %s", what, list);
    s = pm_string(a, what);
    if (ysp_enum_value(e, s, &v) < 0) pm_err("arg", "%s: unknown name '%s'; one of %s", what, s, list);
    return v;
}

/* A set of flags: a cell of names ({} for none) or one name. */
PM_FN int pm_flags_arg(const mxArray* a, const ysp_enum* e, const char* what) {
    int v = 0;
    size_t i, n;
    if (mxIsChar(a)) return pm_enum_arg(a, e, what);
    if (!mxIsCell(a)) {
        char list[400];
        ysp_enum_list(e, list, sizeof list);
        pm_err("arg", "%s: a cell of names, each one of %s", what, list);
    }
    n = mxGetNumberOfElements(a);
    for (i = 0; i < n; i++) {
        const mxArray* c = mxGetCell(a, i);
        if (!c) pm_err("arg", "%s: an empty cell", what);
        v |= pm_enum_arg(c, e, what);
    }
    return v;
}

/* A scalar result: the name ("user+n" in a caller-reserved range); '' for a
 * value outside the table (the field's "not known" value, or a header newer
 * than the table). */
PM_FN mxArray* pm_enum_out(const ysp_enum* e, int v) {
    char buf[48];
    const char* n = ysp_enum_format(e, v, buf, sizeof buf);
    return mxCreateString(n ? n : "");
}

/* A set of flags: a 1 x n cell of the names of the bits set, in the table's
 * order, then the caller's range's bits ("user+n") in order. A bit outside
 * the table is left out. */
PM_FN mxArray* pm_flags_out(const ysp_enum* e, int v) {
    mxArray* c;
    int i, n = 0, k = 0;
    for (i = 0; i < e->n; i++)
        if (e->m[i].value && (v & e->m[i].value) == e->m[i].value) n++;
    for (i = 1; i < e->user_n; i++)
        if (v & ysp_enum_user_value(e, i)) n++;
    c = mxCreateCellMatrix(1, (size_t)n);
    for (i = 0; i < e->n; i++)
        if (e->m[i].value && (v & e->m[i].value) == e->m[i].value) mxSetCell(c, (size_t)k++, mxCreateString(e->m[i].name));
    for (i = 1; i < e->user_n; i++)
        if (v & ysp_enum_user_value(e, i)) {
            char buf[48];
            mxSetCell(c, (size_t)k++, mxCreateString(ysp_enum_format(e, ysp_enum_user_value(e, i), buf, sizeof buf)));
        }
    return c;
}

/* 'constants': a struct with one field per set of sets[] that has
 * YSP_ENUM_ARRAY, each a struct of the members' numbers. */
PM_FN mxArray* pm_enum_constants(const ysp_enum* const* sets, int n_sets) {
    const char* names[64];
    const ysp_enum* use[64];
    mxArray* s;
    int i, n = 0;
    for (i = 0; i < n_sets && n < 64; i++)
        if (sets[i]->kind & YSP_ENUM_ARRAY) { use[n] = sets[i]; names[n++] = sets[i]->cls; }
    s = mxCreateStructMatrix(1, 1, n, names);
    for (i = 0; i < n; i++) {
        const ysp_enum* d = use[i];
        char up[32][40];
        const char* fields[32];
        mxArray* m;
        int k;
        if (d->n > 32) pm_err("internal", "constants: %s has more than 32 members", d->cls);
        for (k = 0; k < d->n; k++) {
            ysp_enum_upper(d->m[k].name, up[k], sizeof up[k]);
            fields[k] = up[k];
        }
        m = mxCreateStructMatrix(1, 1, d->n, fields);
        for (k = 0; k < d->n; k++) mxSetFieldByNumber(m, 0, k, mxCreateDoubleScalar((double)d->m[k].value));
        mxSetFieldByNumber(s, 0, i, m);
    }
    return s;
}

#endif /* YSP_MEX_ENUM_H */
