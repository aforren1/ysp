/* ysp_trials_bind.h - the enum tables that ysp.trials (Python,
 * ysp_trials_ext.c) and ysp_trials (MEX, bindings/mex/ysp_trials.c) share.
 *
 * Not a library header: include it after ysp/trials.h and bindings/share/
 * ysp_enum.h. Each closed set of ysp/trials.h and ysp/table.h is one table
 * (bindings/share/ysp_enum.h): Python makes its IntEnum class from it and
 * MEX takes and gives the names, so the two cannot spell a value
 * differently (docs/bindings.md, "One way: enums"). No other module takes
 * these sets, so ysp.trials owns every class. The names are the C enums'
 * suffixes in lower case.
 *
 * Not sets, and so not here: an outcome (an int >= 0, or the sentinels
 * INVALID and REQUEUE), a factor (an index, or CONDITION) and a level (an
 * index, or ANY_LEVEL) are ints with a sentinel; the MAX_* bounds are counts.
 * A trial's flags are the history's bools (practice, warmup, ...), one per
 * bit, as TrialInfo and the data line give them.
 */
#ifndef YSP_TRIALS_BIND_H
#define YSP_TRIALS_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ytrb_m_order[] = {
    { "sequential", YTR_ORDER_SEQUENTIAL }, { "random", YTR_ORDER_RANDOM },
    { "full_random", YTR_ORDER_FULL_RANDOM }, { "constrained", YTR_ORDER_CONSTRAINED },
    { "list", YTR_ORDER_LIST }, { "with_replacement", YTR_ORDER_WITH_REPLACEMENT }
};
static const ysp_enum_member ytrb_m_interleave[] = { { "random", YTR_INTERLEAVE_RANDOM },
                                                    { "round_robin", YTR_INTERLEAVE_ROUND_ROBIN } };
static const ysp_enum_member ytrb_m_rule[] = {
    { "max_run", YTR_RULE_MAX_RUN }, { "max_in_window", YTR_RULE_MAX_IN_WINDOW }, { "min_gap", YTR_RULE_MIN_GAP },
    { "no_transition", YTR_RULE_NO_TRANSITION }, { "first_not", YTR_RULE_FIRST_NOT },
    { "followed_by", YTR_RULE_FOLLOWED_BY }, { "preceded_by", YTR_RULE_PRECEDED_BY }, { "chunk", YTR_RULE_CHUNK },
    { "balance", YTR_RULE_BALANCE }
};
static const ysp_enum_member ytrb_m_group_mode[] = { { "none", YTR_GROUPS_NONE }, { "blocked", YTR_GROUPS_BLOCKED },
                                                    { "alternate", YTR_GROUPS_ALTERNATE } };
static const ysp_enum_member ytrb_m_group_order[] = {
    { "sequential", YTR_GROUP_ORDER_SEQUENTIAL }, { "random", YTR_GROUP_ORDER_RANDOM },
    { "latin", YTR_GROUP_ORDER_LATIN }, { "balanced_latin", YTR_GROUP_ORDER_BALANCED_LATIN },
    { "list", YTR_GROUP_ORDER_LIST }
};
static const ysp_enum_member ytrb_m_dist[] = { { "uniform", YTR_JITTER_UNIFORM }, { "choice", YTR_JITTER_CHOICE },
                                              { "exponential", YTR_JITTER_EXPONENTIAL } };
/* ysp/table.h's column types: ytb_type_name()'s names, and "auto" for a
 * declaration that leaves the column to inference */
static const ysp_enum_member ytrb_m_column_type[] = { { "auto", YTB_AUTO }, { "integer", YTB_INTEGER },
                                                     { "number", YTB_NUMBER }, { "string", YTB_STRING } };

#define YTRB_E(cls, m, doc) YSP_ENUM_DEF("ysp.trials", cls, 0, m, doc)
static const ysp_enum ytrb_e_order = YTRB_E("Order", ytrb_m_order, "The order of the condition trials (ytr_order).");
static const ysp_enum ytrb_e_interleave =
    YTRB_E("Interleave", ytrb_m_interleave, "How the tracks take turns (ytr_interleave).");
static const ysp_enum ytrb_e_rule = YTRB_E("Rule", ytrb_m_rule, "A constraint's rule (ytr_rule): a constraint dict's rule.");
static const ysp_enum ytrb_e_group_mode =
    YTRB_E("GroupMode", ytrb_m_group_mode, "How the groups of a factor run (ytr_group_mode).");
static const ysp_enum ytrb_e_group_order =
    YTRB_E("GroupOrder", ytrb_m_group_order, "The order of the groups (ytr_group_order).");
static const ysp_enum ytrb_e_dist =
    YTRB_E("JitterDist", ytrb_m_dist, "A jitter's distribution (ytr_jitter_dist): a jitter dict's dist.");
static const ysp_enum ytrb_e_column_type =
    YTRB_E("ColumnType", ytrb_m_column_type, "A table column's type (ytb_type); AUTO only in Table(types=).");
#undef YTRB_E

#endif /* YSP_TRIALS_BIND_H */
