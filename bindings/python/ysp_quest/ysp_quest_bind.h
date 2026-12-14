/* ysp_quest_bind.h - the enum tables that ysp.quest (Python,
 * ysp_quest_ext.c) and ysp_quest (MEX, bindings/mex/ysp_quest.c) share.
 *
 * Not a library header: include it after ysp/quest.h (with YQST_ASYNC) and
 * ysp_enum.h (bindings/share/). Each closed set of ysp/quest.h is one table
 * of lower-case names and C values: Python makes its IntEnum classes from
 * them and MEX takes and gives the names, so the two cannot spell a value
 * differently (docs/bindings.md, "One way: enums"). No other module uses
 * these sets, so ysp.quest owns them. The worker's scheduling rung is
 * ysp/rt.h's set: its table is bindings/share/ysp_rt_enums.h and its owner
 * ysp.rt.
 *
 * The error codes are a set because a result carries one: a Snapshot's
 * update_rc is what yqst_update() returned for that response. The names are
 * also the MEX error ids' last part (ysp_quest:busy).
 */
#ifndef YSP_QUEST_BIND_H
#define YSP_QUEST_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member yqb_m_pf[] = { { "gumbel", YQST_PF_GUMBEL }, { "weibull", YQST_PF_WEIBULL },
                                            { "logistic", YQST_PF_LOGISTIC }, { "normal", YQST_PF_NORMAL },
                                            { "hypsec", YQST_PF_HYPSEC }, { "custom", YQST_PF_CUSTOM } };
static const ysp_enum_member yqb_m_select[] = { { "entropy", YQST_SELECT_ENTROPY }, { "quantile", YQST_SELECT_QUANTILE },
                                                { "mean", YQST_SELECT_MEAN }, { "mode", YQST_SELECT_MODE } };
static const ysp_enum_member yqb_m_est[] = { { "mean", YQST_EST_MEAN }, { "mode", YQST_EST_MODE },
                                             { "median", YQST_EST_MEDIAN } };
static const ysp_enum_member yqb_m_tie[] = { { "lowest", YQST_TIE_LOWEST }, { "nearest", YQST_TIE_NEAREST },
                                             { "alternate", YQST_TIE_ALTERNATE }, { "random", YQST_TIE_RANDOM } };
static const ysp_enum_member yqb_m_stop[] = { { "none", YQST_STOP_NONE }, { "trials", YQST_STOP_TRIALS },
                                              { "entropy", YQST_STOP_ENTROPY }, { "sd", YQST_STOP_SD },
                                              { "full", YQST_STOP_FULL } };
static const ysp_enum_member yqb_m_err[] = { { "ok", YQST_OK }, { "arg", YQST_ERR_ARG }, { "closed", YQST_ERR_CLOSED },
                                             { "full", YQST_ERR_FULL }, { "memory", YQST_ERR_MEMORY },
                                             { "busy", YQST_ERR_BUSY }, { "timeout", YQST_ERR_TIMEOUT } };

#define YQB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.quest", cls, kind, m, doc)
static const ysp_enum yqb_e_pf = YQB_E("PF", 0, yqb_m_pf, "The psychometric function's shape (yqst_pf).");
static const ysp_enum yqb_e_select = YQB_E("Select", 0, yqb_m_select, "How next() picks the stimulus (yqst_select).");
static const ysp_enum yqb_e_est = YQB_E("Estimator", 0, yqb_m_est, "The parameter estimate (yqst_estimator).");
static const ysp_enum yqb_e_tie = YQB_E("Tiebreak", 0, yqb_m_tie,
                                        "Which stimulus wins a tie in the selection (yqst_tiebreak).");
static const ysp_enum yqb_e_stop = YQB_E("Stop", 0, yqb_m_stop,
                                         "Which criterion ended the run (yqst_stop); NONE while running.");
static const ysp_enum yqb_e_err = YQB_E("ErrorCode", 0, yqb_m_err,
                                        "A result code (YQST_OK, YQST_ERR_*): a Snapshot's update_rc.");

#endif /* YSP_QUEST_BIND_H */
