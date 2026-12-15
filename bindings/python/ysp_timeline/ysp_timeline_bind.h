/* ysp_timeline_bind.h - ysp.timeline's enum tables (bindings/share/ysp_enum.h)
 *
 * Not a library header: the Python extension (ysp_timeline_ext.c) and the MEX
 * file (bindings/mex/ysp_timeline.c) include it after ysp/timeline.h and
 * ysp_enum.h. Python makes its classes from these tables; MEX takes and gives
 * the same names (docs/bindings.md, "One way: enums"). No other module uses
 * these sets, so the owner is ysp.timeline.
 *
 * One name per value. The header's names win: an ease is named for its
 * formula (CUBIC_OUT), not for GSAP's spelling of the curve (power2.out); a
 * second name for one curve would be a second way to write it. README.md
 * and docs/timeline.md give the GSAP names beside these.
 *
 * Kind has the header's kinds 0 to 7 and USER (YTL_KIND_USER, 16), the
 * first of the caller's range 16 to 255 (ysp_enum.h, a caller-reserved
 * range): 17 to 255 are "user+1" to "user+239", Kind.user(n) in Python. An
 * event's kind stays a number.
 * YTL_OP_NONE (0) is not in Op: the header refuses it in a table.
 */
#ifndef YSP_TIMELINE_BIND_H
#define YSP_TIMELINE_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ytb_m_ease[] = {
    { "linear", YTL_EASE_LINEAR }, { "step", YTL_EASE_STEP }, { "cosine", YTL_EASE_COSINE },
    { "quad_in", YTL_EASE_QUAD_IN }, { "quad_out", YTL_EASE_QUAD_OUT }, { "log", YTL_EASE_LOG },
    { "bezier", YTL_EASE_BEZIER }, { "quad_in_out", YTL_EASE_QUAD_IN_OUT }, { "cubic_in", YTL_EASE_CUBIC_IN },
    { "cubic_out", YTL_EASE_CUBIC_OUT }, { "cubic_in_out", YTL_EASE_CUBIC_IN_OUT }
};
static const ysp_enum_member ytb_m_interp[] = {
    { "linear", YTL_INTERP_LINEAR }, { "step", YTL_INTERP_STEP }, { "cubic", YTL_INTERP_CUBIC }
};
static const ysp_enum_member ytb_m_kind[] = {
    { "mark", YTL_MARK }, { "trigger", YTL_TRIGGER }, { "onset", YTL_ONSET }, { "offset", YTL_OFFSET },
    { "set", YTL_SET }, { "call_start", YTL_CALL_START }, { "call_complete", YTL_CALL_COMPLETE },
    { "target_set", YTL_TARGET_SET }, { "user", YTL_KIND_USER }
};
static const ysp_enum_member ytb_m_flag[] = {
    { "fired", YTL_EV_FIRED }, { "late", YTL_EV_LATE }, { "skipped", YTL_EV_SKIPPED }
};
static const ysp_enum_member ytb_m_op[] = {
    { "on", YTL_OP_ON }, { "off", YTL_OP_OFF }, { "set_value", YTL_OP_SET_VALUE }, { "trigger", YTL_OP_TRIGGER },
    { "mark", YTL_OP_MARK }, { "wait", YTL_OP_WAIT }, { "at", YTL_OP_AT }, { "to", YTL_OP_TO },
    { "then", YTL_OP_THEN }, { "periodic", YTL_OP_PERIODIC }
};
static const ysp_enum_member ytb_m_wave[] = { { "square", YTL_WAVE_SQUARE }, { "sine", YTL_WAVE_SINE } };
/* the names are the MEX error ids' last part too (ysp_timeline:not_found) */
static const ysp_enum_member ytb_m_err[] = {
    { "ok", 0 }, { "arg", YTL_ERR_ARG }, { "closed", YTL_ERR_CLOSED }, { "order", YTL_ERR_ORDER },
    { "full", YTL_ERR_FULL }, { "bound", YTL_ERR_BOUND }, { "not_found", YTL_ERR_NOT_FOUND }
};

#define YTB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.timeline", cls, kind, m, doc)
/* ARRAY: an ease is a column of MEX's keys matrix; a kind and the flags are
 * an event's numeric fields */
static const ysp_enum ytb_e_ease = YTB_E("Ease", YSP_ENUM_ARRAY, ytb_m_ease,
                                         "The easing of a segment or a tween (ytl_ease). A Bezier curve is given "
                                         "as (x1, y1, x2, y2), not as BEZIER.");
static const ysp_enum ytb_e_interp = YTB_E("Interp", 0, ytb_m_interp,
                                           "How a sampled track reads between two samples (ytl_interp).");
static const ysp_enum ytb_e_kind =
    YSP_ENUM_DEF_USER("ysp.timeline", "Kind", YSP_ENUM_ARRAY, ytb_m_kind,
                      "An event's kind (ytl_kind). USER to USER+239 (16 to 255) are the caller's: Kind.user(n). "
                      "Event.kind is a number that compares equal to these.",
                      YTL_KIND_USER, 256 - YTL_KIND_USER);
static const ysp_enum ytb_e_flag = YTB_E("EventFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, ytb_m_flag,
                                         "An event's flags (YTL_EV_*), set by the header; Event.flags is a "
                                         "number.");
static const ysp_enum ytb_e_op = YTB_E("Op", 0, ytb_m_op, "An op of an op table (Seq.run(), check_ops()).");
static const ysp_enum ytb_e_wave = YTB_E("Wave", 0, ytb_m_wave,
                                         "The waveform of a periodic segment (ytl_wave, Seq.periodic()).");
static const ysp_enum ytb_e_err = YTB_E("ErrorCode", 0, ytb_m_err,
                                        "A result code (YTL_ERR_*): Seq.error, the sticky error of a sequence.");

#endif /* YSP_TIMELINE_BIND_H */
