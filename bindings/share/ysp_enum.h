/* ysp_enum.h - the enum tables of the bindings (docs/bindings.md, "One way:
 * enums")
 *
 * Not a library header: the Python extensions and the MEX files include it.
 * A closed set of values (a family, a state, a set of flags) is one table: the
 * class name, the module that owns the class, the kind (IntEnum or IntFlag),
 * the members as lower-case names and C values, and a doc string. Python
 * makes its enum class from the table (bindings/share/ysp_enum_py.h); MEX
 * takes and gives the names from the same table. So a name cannot differ
 * between the two languages, nor between two modules that use one set.
 *
 * A set that more than one module uses has one table in bindings/share/
 * (ysp_input_enums.h, ysp_box_enums.h) and one owner: the Python module that
 * makes the class. The other modules import the owner's class, so a member
 * passes from one module to the other (docs/bindings.md, "Shared sets").
 *
 * Every function is static. Public domain / MIT-0, as the headers.
 */
#ifndef YSP_ENUM_H
#define YSP_ENUM_H

#include <stddef.h>
#include <stdio.h>

#if defined(__GNUC__) || defined(__clang__)
#define YSP_ENUM_FN static __attribute__((unused))
#else
#define YSP_ENUM_FN static
#endif

typedef struct ysp_enum_member { const char* name; int value; } ysp_enum_member;

#define YSP_ENUM_FLAG  1   /* enum.IntFlag: a value is a set of the members' bits      */
#define YSP_ENUM_ARRAY 2   /* also in numeric arrays: MEX's 'constants' gives the set  */

typedef struct ysp_enum {
    const char*            owner;   /* the Python module that makes the class: "ysp.box" */
    const char*            cls;     /* the class name: "Family"                          */
    int                    kind;    /* YSP_ENUM_FLAG, YSP_ENUM_ARRAY                      */
    const ysp_enum_member* m;
    int                    n;
    const char*            doc;
} ysp_enum;

#define YSP_ENUM_DEF(owner, cls, kind, m, doc) { owner, cls, kind, m, (int)(sizeof m / sizeof m[0]), doc }

/* The member's name, or NULL when v is not in the set. */
YSP_ENUM_FN const char* ysp_enum_name(const ysp_enum* e, int v) {
    int i;
    for (i = 0; i < e->n; i++)
        if (e->m[i].value == v) return e->m[i].name;
    return NULL;
}

/* A name in any case to its value: 0, or -1 when no member has it. */
YSP_ENUM_FN int ysp_enum_value(const ysp_enum* e, const char* s, int* out) {
    int i;
    for (i = 0; i < e->n; i++) {
        const char* a = s;
        const char* b = e->m[i].name;
        for (; *a && *b; a++, b++)
            if ((*a >= 'A' && *a <= 'Z' ? *a - 'A' + 'a' : *a) != *b) break;
        if (!*a && !*b) { *out = e->m[i].value; return 0; }
    }
    return -1;
}

/* Whether v is a member (IntEnum) or a set of the members' bits (IntFlag). */
YSP_ENUM_FN int ysp_enum_has(const ysp_enum* e, int v) {
    int i, mask = 0;
    if (!(e->kind & YSP_ENUM_FLAG)) return ysp_enum_name(e, v) != NULL;
    for (i = 0; i < e->n; i++) mask |= e->m[i].value;
    return (v & ~mask) == 0;
}

/* "'a', 'b', 'c'" for an error message. */
YSP_ENUM_FN void ysp_enum_list(const ysp_enum* e, char* buf, size_t cap) {
    size_t len = 0;
    int i;
    if (!cap) return;
    buf[0] = '\0';
    for (i = 0; i < e->n && len + 1 < cap; i++) {
        int k = snprintf(buf + len, cap - len, "%s'%s'", i ? ", " : "", e->m[i].name);
        if (k < 0) break;
        len += (size_t)k;
    }
}

/* A member's name in upper case, the Python member's and the MEX
 * 'constants' field's spelling. */
YSP_ENUM_FN void ysp_enum_upper(const char* name, char* buf, size_t cap) {
    size_t k;
    if (!cap) return;
    for (k = 0; name[k] && k + 1 < cap; k++)
        buf[k] = (char)(name[k] >= 'a' && name[k] <= 'z' ? name[k] - 'a' + 'A' : name[k]);
    buf[k] = '\0';
}

#endif /* YSP_ENUM_H */
