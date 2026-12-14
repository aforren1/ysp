/* ysp_box_enums.h - ysp/box.h's sets (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/box.h and ysp_enum.h. The
 * owner is ysp.box: ysp.device and ysp.rigfile import its Family, so a
 * Device's family, a rig profile's desc() and ysp.box.caps() take and give
 * one class. MEX takes and gives the same names.
 */
#ifndef YSP_BOX_ENUMS_H
#define YSP_BOX_ENUMS_H

#include "ysp_enum.h"

static const ysp_enum_member ysp_box_m_family[] = {
    { "xid", YBOX_XID }, { "line", YBOX_LINE }, { "photo", YBOX_PHOTO }, { "triggerbox", YBOX_TRIGGERBOX },
    { "biosemi", YBOX_BIOSEMI }, { "mmbts", YBOX_MMBTS }, { "lines", YBOX_LINES }, { "parallel", YBOX_PARALLEL }
};
static const ysp_enum_member ysp_box_m_op[] = {
    { "set", YBOX_OP_SET }, { "pulse", YBOX_OP_PULSE }, { "width", YBOX_OP_WIDTH }, { "close", YBOX_OP_CLOSE }
};
static const ysp_enum_member ysp_box_m_cap[] = {
    { "in", YBOX_CAP_IN }, { "out", YBOX_CAP_OUT }, { "lines", YBOX_CAP_LINES },
    { "pulse", YBOX_CAP_PULSE }, { "fixed", YBOX_CAP_FIXED }, { "ident", YBOX_CAP_IDENT }
};

static const ysp_enum ysp_box_family =
    YSP_ENUM_DEF("ysp.box", "Family", 0, ysp_box_m_family, "A box protocol family (ybox_family).");
static const ysp_enum ysp_box_op =
    YSP_ENUM_DEF("ysp.box", "Op", 0, ysp_box_m_op, "What encode() writes (YBOX_OP_*).");
static const ysp_enum ysp_box_cap =
    YSP_ENUM_DEF("ysp.box", "Cap", YSP_ENUM_FLAG, ysp_box_m_cap, "What a family does (ybox_caps()).");

#endif /* YSP_BOX_ENUMS_H */
