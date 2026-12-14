/* ysp_response_bind.h - ysp.response's own enum tables (bindings/share/ysp_enum.h)
 *
 * Not a library header: the Python extension (ysp_response_ext.c) and the
 * MEX file (bindings/mex/ysp_response.c) include it after ysp/response.h and
 * ysp_enum.h, so a name is the same in both (docs/bindings.md, "One way:
 * enums"). The input sets (Kind, EventType, EventFlag, Tier) are ysp.input's
 * (bindings/share/ysp_input_enums.h).
 *
 * The names are the parameter table's (yrsp_params(): mode "all", match
 * "keycode", cross "rising"), and the C macros' suffixes in lower case for
 * the rest.
 *
 * KindMask is a set of kinds, bit 1 << kind (YIN_KIND_BIT): desc.kinds and
 * desc.trace_kinds. It is not Kind, whose values are the kinds themselves.
 * Its ALL is YIN_KINDS_ALL (0xFFFF): every bit, the caller's kinds 9 to 15
 * too, and in desc.kinds the header leaves SYNC out of it. So ALL is not
 * the union of the other members (that has SYNC and no kind above USER), and
 * it is no second spelling. The caller's kinds have the caller-reserved
 * range of Kind as bits (ysp_enum.h): USER is 1 << 8, "user+1" to "user+7"
 * are 1 << 9 to 1 << 15, KindMask.user(n) in Python, the bit of
 * ysp.input.Kind.user(n). One spelling per bit, as for the named kinds.
 *
 * YRSP_E_CLASS_MASK has no member: it is a mask over four members (VALID,
 * EARLY, ANTICIPATION, LATE), not a flag an entry carries.
 */
#ifndef YSP_RESPONSE_BIND_H
#define YSP_RESPONSE_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member yrb_m_status[] = { { "idle", YRSP_IDLE }, { "open", YRSP_OPEN }, { "ended", YRSP_ENDED } };
static const ysp_enum_member yrb_m_mode[] = { { "all", YRSP_CHOICES_ALL }, { "list", YRSP_CHOICES_LIST },
                                              { "none", YRSP_CHOICES_NONE } };
static const ysp_enum_member yrb_m_match[] = { { "scancode", YRSP_MATCH_SCANCODE }, { "keycode", YRSP_MATCH_KEYCODE } };
static const ysp_enum_member yrb_m_cross[] = { { "none", YRSP_CROSS_NONE }, { "rising", YRSP_CROSS_RISING },
                                               { "falling", YRSP_CROSS_FALLING }, { "distance", YRSP_CROSS_DISTANCE } };
static const ysp_enum_member yrb_m_onset[] = { { "other", YRSP_ONSET_OTHER }, { "flip", YRSP_ONSET_FLIP },
                                               { "audio", YRSP_ONSET_AUDIO }, { "plan", YRSP_ONSET_PLAN } };
static const ysp_enum_member yrb_m_entry_flag[] = {
    { "valid", YRSP_E_VALID }, { "early", YRSP_E_EARLY }, { "anticipation", YRSP_E_ANTICIPATION },
    { "late", YRSP_E_LATE }, { "after_end", YRSP_E_AFTER_END }, { "not_choice", YRSP_E_NOT_CHOICE },
    { "held", YRSP_E_HELD }, { "crossing", YRSP_E_CROSSING }, { "reclassified", YRSP_E_RECLASSIFIED },
    { "released", YRSP_E_RELEASED }, { "ended", YRSP_E_ENDED }
};
static const ysp_enum_member yrb_m_result_flag[] = {
    { "responded", YRSP_R_RESPONDED }, { "timeout", YRSP_R_TIMEOUT }, { "ended_early", YRSP_R_ENDED_EARLY },
    { "onset_plan", YRSP_R_ONSET_PLAN }, { "no_onset", YRSP_R_NO_ONSET }, { "log_full", YRSP_R_LOG_FULL },
    { "trace_full", YRSP_R_TRACE_FULL }, { "reclassified", YRSP_R_RECLASSIFIED },
    { "held_at_open", YRSP_R_HELD_AT_OPEN }, { "hold_timeout", YRSP_R_HOLD_TIMEOUT },
    { "sent_mismatch", YRSP_R_SENT_MISMATCH }
};
static const ysp_enum_member yrb_m_kind_mask[] = {
    { "keyboard", YIN_KIND_BIT(YIN_KIND_KEYBOARD) }, { "mouse", YIN_KIND_BIT(YIN_KIND_MOUSE) },
    { "touch", YIN_KIND_BIT(YIN_KIND_TOUCH) }, { "pen", YIN_KIND_BIT(YIN_KIND_PEN) },
    { "gamepad", YIN_KIND_BIT(YIN_KIND_GAMEPAD) }, { "box", YIN_KIND_BIT(YIN_KIND_BOX) },
    { "eye", YIN_KIND_BIT(YIN_KIND_EYE) }, { "sync", YIN_KIND_BIT(YIN_KIND_SYNC) },
    { "user", YIN_KIND_BIT(YIN_KIND_USER) }, { "all", YIN_KINDS_ALL }
};

#define YRB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.response", cls, kind, m, doc)
static const ysp_enum yrb_e_status =
    YRB_E("Status", 0, yrb_m_status, "The collector's status: what feed(), key(), update() and set_onset() return.");
static const ysp_enum yrb_e_mode =
    YRB_E("Mode", 0, yrb_m_mode,
          "Which presses count (desc.mode): ALL (every press of the kinds), LIST (the choices; choices imply it), "
          "NONE.");
static const ysp_enum yrb_e_match =
    YRB_E("Match", 0, yrb_m_match, "A keyboard choice matches the physical key (SCANCODE) or the layout's (KEYCODE).");
static const ysp_enum yrb_e_cross =
    YRB_E("Cross", 0, yrb_m_cross, "NONE: a press; else a threshold crossing on an analog channel (choice cross).");
/* ARRAY: data_row()'s onset_src column (numbers in MEX's row too) */
static const ysp_enum yrb_e_onset =
    YRB_E("OnsetSource", YSP_ENUM_ARRAY, yrb_m_onset, "Where the onset came from (yrsp_onset.src).");
static const ysp_enum yrb_e_entry_flag =
    YRB_E("EntryFlag", YSP_ENUM_FLAG, yrb_m_entry_flag,
          "An entry's flags (YRSP_E_*). Its class is the one of VALID, EARLY, ANTICIPATION and LATE it has.");
/* ARRAY: data_row()'s rsp_flags column */
static const ysp_enum yrb_e_result_flag =
    YRB_E("ResultFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yrb_m_result_flag, "A result's flags (YRSP_R_*).");
static const ysp_enum yrb_e_kind_mask =
    YSP_ENUM_DEF_USER("ysp.response", "KindMask", YSP_ENUM_FLAG, yrb_m_kind_mask,
                      "A set of kinds, bit 1 << kind (desc.kinds, desc.trace_kinds). KindMask.user(n) is the bit of "
                      "Kind.user(n). ALL is every kind, USER to USER+7 too; in kinds the header leaves SYNC out of "
                      "ALL.",
                      YIN_KIND_BIT(YIN_KIND_USER), 8);
#undef YRB_E

#endif /* YSP_RESPONSE_BIND_H */
