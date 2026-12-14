/* ysp_pack_bind.h - the enum tables that ysp.pack (Python, ysp_pack_ext.c)
 * and ysp_pack (MEX, bindings/mex/ysp_pack.c) share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/pack.h and with bindings/share/
 * on the include path. Python makes its classes from these tables and MEX
 * takes the same names, so the two cannot spell a value differently
 * (docs/bindings.md, "One way: enums"). No other module takes these sets.
 *
 * The names are the C enums' suffixes in lower case, which are also
 * ypak_kind_name()'s names (the manifest's "kind" strings);
 * ypb_kinds_check() holds the two lists to each other.
 */
#ifndef YSP_PACK_BIND_H
#define YSP_PACK_BIND_H

#include "ysp_enum.h"
#include <string.h>

static const ysp_enum_member ypb_m_verify[] = { { "use", YPAK_VERIFY_USE }, { "open", YPAK_VERIFY_OPEN },
                                                { "none", YPAK_VERIFY_NONE } };
static const ysp_enum_member ypb_m_kind[] = {
    { "manifest", YPAK_KIND_MANIFEST }, { "chunks", YPAK_KIND_CHUNKS }, { "experiment", YPAK_KIND_EXPERIMENT },
    { "file", YPAK_KIND_FILE }, { "table", YPAK_KIND_TABLE }, { "calibration", YPAK_KIND_CALIBRATION },
    { "font", YPAK_KIND_FONT }, { "curveset", YPAK_KIND_CURVESET }, { "glyphruns", YPAK_KIND_GLYPHRUNS },
    { "artwork", YPAK_KIND_ARTWORK }, { "audio", YPAK_KIND_AUDIO }, { "shader", YPAK_KIND_SHADER },
    { "texture", YPAK_KIND_TEXTURE }, { "video", YPAK_KIND_VIDEO }, { "video_index", YPAK_KIND_VIDEO_INDEX },
    { "frameseq", YPAK_KIND_FRAMESEQ }, { "alpha", YPAK_KIND_ALPHA }
};

static const ysp_enum ypb_e_verify =
    YSP_ENUM_DEF("ysp.pack", "Verify", 0, ypb_m_verify,
                 "When a pack's entries are hashed (ypak_verify): USE an entry on its first read, OPEN every "
                 "entry at open, NONE none after open.");
static const ysp_enum ypb_e_kind =
    YSP_ENUM_DEF("ysp.pack", "Kind", 0, ypb_m_kind, "What an entry holds (YPAK_KIND_*), the manifest's \"kind\".");

/* The order of the Python module's classes. */
static const ysp_enum* const ypb_sets[] = { &ypb_e_verify, &ypb_e_kind };
#define YPB_N_SETS ((int)(sizeof ypb_sets / sizeof ypb_sets[0]))

/* 0, or -1 with the first difference in err: the table must name every
 * kind of ypak_kind_name() with its value. */
YSP_ENUM_FN int ypb_kinds_check(char* err, size_t cap) {
    uint32_t k;
    if (ypb_e_kind.n != (int)YPAK_KIND_COUNT - 1) {
        snprintf(err, cap, "ysp_pack_bind.h: %d kinds, ysp/pack.h has %d", ypb_e_kind.n, (int)YPAK_KIND_COUNT - 1);
        return -1;
    }
    for (k = 1; k < (uint32_t)YPAK_KIND_COUNT; k++) {
        const char* a = ysp_enum_name(&ypb_e_kind, (int)k);
        const char* b = ypak_kind_name(k);
        if (!a || !b || strcmp(a, b) != 0) {
            snprintf(err, cap, "ysp_pack_bind.h: kind %u is '%s', ysp/pack.h says '%s'", (unsigned)k, a ? a : "",
                     b ? b : "");
            return -1;
        }
    }
    return 0;
}

#endif /* YSP_PACK_BIND_H */
