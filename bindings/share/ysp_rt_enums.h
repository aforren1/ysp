/* ysp_rt_enums.h - ysp/rt.h's sets that more than one binding gives
 * (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/rt.h and ysp_enum.h. The owner
 * is ysp.rt (bindings/python/ysp_rt): ysp.quest and ysp.aep import its
 * Policy, and ysp.serial and ysp.parallel will at their own turn, so a
 * worker's rung is one class in every module (docs/bindings.md, "Shared
 * sets"). MEX takes and gives the same names.
 *
 * The names are the C enum's suffixes in lower case: YRT_POLICY_TIME_CRITICAL
 * is "time_critical". yrt_policy_name() gives the upper-case spelling for log
 * lines; a binding gives the member (Python) or this name (MEX).
 */
#ifndef YSP_RT_ENUMS_H
#define YSP_RT_ENUMS_H

#include "ysp_enum.h"

static const ysp_enum_member ysp_rt_m_policy[] = {
    { "none", YRT_POLICY_NONE }, { "deadline", YRT_POLICY_DEADLINE },
    { "time_constraint", YRT_POLICY_TIME_CONSTRAINT }, { "fifo", YRT_POLICY_FIFO },
    { "time_critical", YRT_POLICY_TIME_CRITICAL }, { "normal", YRT_POLICY_NORMAL },
    { "below_normal", YRT_POLICY_BELOW_NORMAL }
};

static const ysp_enum ysp_rt_policy =
    YSP_ENUM_DEF("ysp.rt", "Policy", 0, ysp_rt_m_policy,
                 "A rung of the scheduling ladder (yrt_policy): what a worker thread obtained. Log it "
                 "beside timing data.");

#endif /* YSP_RT_ENUMS_H */
