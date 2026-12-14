/* ysp_input_enums.h - ysp/input.h's sets that more than one binding gives
 * (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/input.h and ysp_enum.h. The
 * owner is ysp.input (bindings/python/ysp_input): ysp.box, ysp.device,
 * ysp.rigfile, ysp.dpx and ysp.eye import its classes, so a Kind member of
 * one passes to another. MEX takes and gives the same names. An event's
 * fields stay numbers in every binding (docs/bindings.md, "One way: enums");
 * these classes name them.
 *
 * Kind has a caller-reserved range (ysp_enum.h): ysp/input.h gives 8 to 15
 * to the caller. USER is 8; 9 to 15 are "user+1" to "user+7", Kind.user(n)
 * in Python. ysp.response's KindMask has the same range as bits.
 */
#ifndef YSP_INPUT_ENUMS_H
#define YSP_INPUT_ENUMS_H

#include "ysp_enum.h"

static const ysp_enum_member ysp_input_m_kind[] = {
    { "keyboard", YIN_KIND_KEYBOARD }, { "mouse", YIN_KIND_MOUSE }, { "touch", YIN_KIND_TOUCH },
    { "pen", YIN_KIND_PEN }, { "gamepad", YIN_KIND_GAMEPAD }, { "box", YIN_KIND_BOX },
    { "eye", YIN_KIND_EYE }, { "sync", YIN_KIND_SYNC }, { "user", YIN_KIND_USER }
};
static const ysp_enum_member ysp_input_m_type[] = {
    { "none", YIN_NONE }, { "press", YIN_PRESS }, { "release", YIN_RELEASE },
    { "sample", YIN_SAMPLE }, { "proximity", YIN_PROXIMITY }
};
static const ysp_enum_member ysp_input_m_flag[] = {
    { "repeat", YIN_REPEAT }, { "synthetic", YIN_SYNTHETIC }, { "eraser", YIN_ERASER },
    { "unlisted", YIN_UNLISTED }, { "devticks", YIN_DEVTICKS }
};
static const ysp_enum_member ysp_input_m_tier[] = {
    { "unknown", YIN_TIER_UNKNOWN }, { "t1", YIN_TIER_1 }, { "t2", YIN_TIER_2 },
    { "t3", YIN_TIER_3 }, { "sim", YIN_TIER_SIM }
};

static const ysp_enum ysp_input_kind =
    YSP_ENUM_DEF_USER("ysp.input", "Kind", YSP_ENUM_ARRAY, ysp_input_m_kind,
                      "An input event's kind (yin_kind). USER to USER+7 (8 to 15) are the caller's: Kind.user(n).",
                      YIN_KIND_USER, 8);
static const ysp_enum ysp_input_event_type =
    YSP_ENUM_DEF("ysp.input", "EventType", YSP_ENUM_ARRAY, ysp_input_m_type, "An input event's type (yin_type).");
static const ysp_enum ysp_input_event_flag =
    YSP_ENUM_DEF("ysp.input", "EventFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, ysp_input_m_flag,
                 "An input event's flags (YIN_REPEAT, ...).");
static const ysp_enum ysp_input_tier =
    YSP_ENUM_DEF("ysp.input", "Tier", YSP_ENUM_ARRAY, ysp_input_m_tier,
                 "A timing tier (yin_tier): a source's tier, an event's stamp.");

#endif /* YSP_INPUT_ENUMS_H */
