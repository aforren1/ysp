/* ysp_stair_bind.h - the enum tables that ysp.stair (Python,
 * ysp_stair_ext.c) and ysp_stair (MEX, bindings/mex/ysp_stair.c) share.
 *
 * Not a library header: include it after ysp/stair.h and ysp_enum.h
 * (bindings/share/). Each closed set of ysp/stair.h is one table of
 * lower-case names and C values: Python makes its IntEnum and IntFlag
 * classes from them and MEX takes and gives the names, so the two cannot
 * spell a value differently (docs/bindings.md, "One way: enums"). No other
 * module uses these sets, so ysp.stair owns them.
 *
 * The error codes are not a set here: no call returns one in either
 * language. A failure raises (Python: ArgumentError, Closed, Full; MEX:
 * ysp_stair:arg, :closed, :full).
 */
#ifndef YSP_STAIR_BIND_H
#define YSP_STAIR_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ysb_m_rule[] = { { "updown", YST_RULE_UPDOWN }, { "asa", YST_RULE_ASA } };
static const ysp_enum_member ysb_m_step[] = { { "lin", YST_STEP_LIN }, { "log", YST_STEP_LOG }, { "db", YST_STEP_DB } };
static const ysp_enum_member ysb_m_est[] = { { "reversals", YST_EST_REVERSALS }, { "trials", YST_EST_TRIALS },
                                             { "median_rev", YST_EST_MEDIAN_REV }, { "last", YST_EST_LAST } };
static const ysp_enum_member ysb_m_stop[] = { { "none", YST_STOP_NONE }, { "reversals", YST_STOP_REVERSALS },
                                              { "trials", YST_STOP_TRIALS }, { "limit", YST_STOP_LIMIT },
                                              { "full", YST_STOP_FULL } };
static const ysp_enum_member ysb_m_event[] = { { "step", YST_EVENT_STEP }, { "reversal", YST_EVENT_REVERSAL },
                                               { "done", YST_EVENT_DONE } };

#define YSB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.stair", cls, kind, m, doc)
static const ysp_enum ysb_e_rule = YSB_E("Rule", 0, ysb_m_rule, "The staircase's rule (yst_rule).");
static const ysp_enum ysb_e_step = YSB_E("StepType", 0, ysb_m_step,
                                         "How a step moves the level: added, in log10, or in dB (yst_step_type).");
static const ysp_enum ysb_e_est = YSB_E("Estimator", 0, ysb_m_est, "The threshold estimate (yst_estimator).");
static const ysp_enum ysb_e_stop = YSB_E("Stop", 0, ysb_m_stop,
                                         "Which criterion ended the staircase (yst_stop); NONE while running.");
static const ysp_enum ysb_e_event = YSB_E("Event", YSP_ENUM_FLAG, ysb_m_event,
                                          "What an update did (YST_EVENT_*): a step, a reversal, the stop.");

#endif /* YSP_STAIR_BIND_H */
