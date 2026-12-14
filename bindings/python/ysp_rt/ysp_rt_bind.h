/* ysp_rt_bind.h - the enum tables that ysp.rt (Python, ysp_rt_ext.c) and
 * ysp_rt (MEX, bindings/mex/ysp_rt.c) share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/rt.h and with bindings/share/
 * on the include path. Python makes its classes from these tables and MEX
 * takes the same names, so the two cannot spell a value differently
 * (docs/bindings.md, "One way: enums"). No other module takes these sets;
 * Policy, which other modules return, is in bindings/share/ysp_rt_enums.h.
 *
 * The names are the C enums' suffixes in lower case. FitFlag's bits come
 * back from MEX 'fit_add' as a numeric array (one value per pair), so it has
 * YSP_ENUM_ARRAY: MEX's 'constants' gives it.
 */
#ifndef YSP_RT_BIND_H
#define YSP_RT_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member yrtb_m_dir_kind[] = { { "cache", YRT_DIR_CACHE }, { "config", YRT_DIR_CONFIG } };
static const ysp_enum_member yrtb_m_fit_mode[] = { { "late", YRT_FIT_LATE }, { "bracket", YRT_FIT_BRACKET },
                                                   { "unbiased", YRT_FIT_UNBIASED } };
static const ysp_enum_member yrtb_m_fit_flag[] = { { "point", YRT_FIT_POINT }, { "refit", YRT_FIT_REFIT },
                                                   { "restart", YRT_FIT_RESTART }, { "rejected", YRT_FIT_REJECTED },
                                                   { "pending", YRT_FIT_PENDING } };

static const ysp_enum yrtb_e_dir_kind =
    YSP_ENUM_DEF("ysp.rt", "DirKind", 0, yrtb_m_dir_kind,
                 "Which per-user folder (yrt_dir_kind): CACHE for files a program can make again, CONFIG for "
                 "files to keep.");
static const ysp_enum yrtb_e_fit_mode =
    YSP_ENUM_DEF("ysp.rt", "FitMode", 0, yrtb_m_fit_mode,
                 "What a Fit's host times are worth (yrt_fit_mode): LATE stamps are late, never early; BRACKET "
                 "pairs carry a bracket's end and width; UNBIASED stamps scatter both ways.");
static const ysp_enum yrtb_e_fit_flag =
    YSP_ENUM_DEF("ysp.rt", "FitFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yrtb_m_fit_flag,
                 "What Fit.add() did with a pair (YRT_FIT_*): a point, a new map, a new epoch, refused, or held.");

/* The order of the Python module's classes; MEX's 'constants' reads it too. */
static const ysp_enum* const yrtb_sets[] = { &yrtb_e_dir_kind, &yrtb_e_fit_mode, &yrtb_e_fit_flag };
#define YRTB_N_SETS ((int)(sizeof yrtb_sets / sizeof yrtb_sets[0]))

#endif /* YSP_RT_BIND_H */
