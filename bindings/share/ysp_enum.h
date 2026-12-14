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
 * A set may reserve a range for the caller (docs/bindings.md, "Caller-reserved
 * ranges"): ysp/input.h's kinds 8 to 15, ysp/timeline.h's 16 to 255. The
 * table names the range's first value (the member "user") and its count of
 * values. The others have no member: each takes that member's name and "+n",
 * so "user+4" is user + 4 (in an IntFlag, user << 4). Python makes them on
 * demand (ysp_enum_py.h); MEX matches and gives the same names.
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
    int                    user;     /* the caller's range: its first value, a member */
    int                    user_n;   /* its count of values; 0: no range              */
} ysp_enum;

#define YSP_ENUM_DEF(owner, cls, kind, m, doc) { owner, cls, kind, m, (int)(sizeof m / sizeof m[0]), doc, 0, 0 }
/* A set with a caller-reserved range: user is a member's value, n the count
 * of values from it (user + 0 to n - 1; in an IntFlag, user << 0 to n - 1). */
#define YSP_ENUM_DEF_USER(owner, cls, kind, m, doc, user, n) \
    { owner, cls, kind, m, (int)(sizeof m / sizeof m[0]), doc, user, n }

/* The member's name, or NULL when v is not in the set. */
YSP_ENUM_FN const char* ysp_enum_name(const ysp_enum* e, int v) {
    int i;
    for (i = 0; i < e->n; i++)
        if (e->m[i].value == v) return e->m[i].name;
    return NULL;
}

/* The value of the caller's n. */
YSP_ENUM_FN int ysp_enum_user_value(const ysp_enum* e, int n) {
    return (e->kind & YSP_ENUM_FLAG) ? (int)((unsigned)e->user << n) : e->user + n;
}

/* n (1 to user_n - 1) when v is a value of the caller's range other than
 * the named first one, else -1. In an IntFlag, v is one bit. */
YSP_ENUM_FN int ysp_enum_user_index(const ysp_enum* e, int v) {
    int n;
    if (e->user_n <= 1) return -1;
    if (!(e->kind & YSP_ENUM_FLAG)) return v > e->user && v - e->user < e->user_n ? v - e->user : -1;
    for (n = 1; n < e->user_n; n++)
        if (v == ysp_enum_user_value(e, n)) return n;
    return -1;
}

/* "user+n" in any case to the caller's n: n in decimal, 1 to user_n - 1,
 * without a sign or a leading zero ("user" alone is the member). One
 * spelling per value, as the members have. */
YSP_ENUM_FN int ysp_enum__user_value(const ysp_enum* e, const char* s, int* out) {
    const char* p = e->user_n > 1 ? ysp_enum_name(e, e->user) : NULL;
    long n = 0;
    if (!p) return -1;
    for (; *p; p++, s++)
        if ((*s >= 'A' && *s <= 'Z' ? *s - 'A' + 'a' : *s) != *p) return -1;
    if (*s++ != '+' || *s < '1' || *s > '9') return -1;
    for (; *s >= '0' && *s <= '9' && n < e->user_n; s++) n = n * 10 + (*s - '0');
    if (*s || n >= e->user_n) return -1;
    *out = ysp_enum_user_value(e, (int)n);
    return 0;
}

/* v's name: the member's, or "user+n" in buf for the caller's range; NULL
 * when v is neither. */
YSP_ENUM_FN const char* ysp_enum_format(const ysp_enum* e, int v, char* buf, size_t cap) {
    const char* nm = ysp_enum_name(e, v);
    int n;
    if (nm) return nm;
    n = ysp_enum_user_index(e, v);
    if (n < 0 || !cap) return NULL;
    snprintf(buf, cap, "%s+%d", ysp_enum_name(e, e->user), n);
    return buf;
}

/* A name in any case to its value: 0, or -1 when no member has it and it
 * is no "user+n" of the caller's range. */
YSP_ENUM_FN int ysp_enum_value(const ysp_enum* e, const char* s, int* out) {
    int i;
    for (i = 0; i < e->n; i++) {
        const char* a = s;
        const char* b = e->m[i].name;
        for (; *a && *b; a++, b++)
            if ((*a >= 'A' && *a <= 'Z' ? *a - 'A' + 'a' : *a) != *b) break;
        if (!*a && !*b) { *out = e->m[i].value; return 0; }
    }
    return ysp_enum__user_value(e, s, out);
}

/* Whether v is a member or of the caller's range (IntEnum), or a set of the
 * members' and the range's bits (IntFlag). */
YSP_ENUM_FN int ysp_enum_has(const ysp_enum* e, int v) {
    int i, mask = 0;
    if (!(e->kind & YSP_ENUM_FLAG)) return ysp_enum_name(e, v) != NULL || ysp_enum_user_index(e, v) > 0;
    for (i = 0; i < e->n; i++) mask |= e->m[i].value;
    for (i = 1; i < e->user_n; i++) mask |= ysp_enum_user_value(e, i);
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
    if (e->user_n > 1 && len + 1 < cap) {
        const char* u = ysp_enum_name(e, e->user);
        if (e->user_n == 2) snprintf(buf + len, cap - len, ", '%s+1'", u);
        else snprintf(buf + len, cap - len, ", '%s+1' to '%s+%d'", u, u, e->user_n - 1);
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
