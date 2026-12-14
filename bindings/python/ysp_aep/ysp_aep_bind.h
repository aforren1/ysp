/* ysp_aep_bind.h - the enum tables that ysp.aep (Python, ysp_aep_ext.c) and
 * ysp_aep (MEX, bindings/mex/ysp_aep.c) share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/aep.h and ysp_enum.h, with
 * bindings/share/ on the include path. Every closed set of the binding is one
 * table here, as lower-case names and C values: Python makes its IntEnum
 * classes from them and MEX takes and gives the same names, so the two
 * languages cannot spell a value differently (docs/bindings.md, "One way:
 * enums"). The worker's rung is ysp/rt.h's set, owned by ysp.rt
 * (bindings/share/ysp_rt_enums.h).
 *
 * No set is in a numeric array: an index that may carry a code
 * (Snapshot.proposed) stays a number, so MEX has no 'constants'.
 */
#ifndef YSP_AEP_BIND_H
#define YSP_AEP_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member yab_m_lik[] = {
    { "bernoulli", YAEP_LIK_BERNOULLI }, { "ordinal", YAEP_LIK_ORDINAL },
    { "categorical", YAEP_LIK_CATEGORICAL }, { "gaussian", YAEP_LIK_GAUSSIAN },
    { "pairwise", YAEP_LIK_PAIRWISE }
};
static const ysp_enum_member yab_m_kernel[] = { { "rbf", YAEP_KERNEL_RBF }, { "semip", YAEP_KERNEL_SEMIP } };
static const ysp_enum_member yab_m_link[] = { { "probit", YAEP_LINK_PROBIT }, { "logit", YAEP_LINK_LOGIT } };
static const ysp_enum_member yab_m_model[] = { { "gp", YAEP_MODEL_GP }, { "psychometric", YAEP_MODEL_PSYCHOMETRIC } };
static const ysp_enum_member yab_m_dim[] = {
    { "continuous", YAEP_DIM_CONTINUOUS }, { "integer", YAEP_DIM_INTEGER }, { "categorical", YAEP_DIM_CATEGORICAL }
};
static const ysp_enum_member yab_m_acq[] = {
    { "lse", YAEP_ACQ_LSE }, { "eavc", YAEP_ACQ_EAVC }, { "localmi", YAEP_ACQ_LOCALMI },
    { "balv", YAEP_ACQ_BALV }, { "bald", YAEP_ACQ_BALD }, { "random", YAEP_ACQ_RANDOM },
    { "ucb", YAEP_ACQ_UCB }, { "ei", YAEP_ACQ_EI }, { "thompson", YAEP_ACQ_THOMPSON }
};
static const ysp_enum_member yab_m_stop[] = {
    { "none", YAEP_STOP_NONE }, { "trials", YAEP_STOP_TRIALS },
    { "threshold_sd", YAEP_STOP_THRESHOLD_SD }, { "full", YAEP_STOP_FULL }
};
/* the names are the MEX error ids' last part too (ysp_aep:nocross) */
static const ysp_enum_member yab_m_err[] = {
    { "ok", YAEP_OK }, { "arg", YAEP_ERR_ARG }, { "closed", YAEP_ERR_CLOSED }, { "full", YAEP_ERR_FULL },
    { "memory", YAEP_ERR_MEMORY }, { "nocross", YAEP_ERR_NOCROSS }, { "numeric", YAEP_ERR_NUMERIC },
    { "busy", YAEP_ERR_BUSY }, { "timeout", YAEP_ERR_TIMEOUT }
};

#define YAB_E(cls, m, doc) YSP_ENUM_DEF("ysp.aep", cls, 0, m, doc)
static const ysp_enum yab_e_lik = YAB_E("Lik", yab_m_lik, "The likelihood: what a response is (yaep_lik).");
static const ysp_enum yab_e_kernel = YAB_E("Kernel", yab_m_kernel, "The GP model's kernel (yaep_kernel).");
static const ysp_enum yab_e_link = YAB_E("Link", yab_m_link, "The link from the latent to a probability (yaep_link).");
static const ysp_enum yab_e_model = YAB_E("Model", yab_m_model, "What the latent is (yaep_model).");
static const ysp_enum yab_e_dim = YAB_E("DimKind", yab_m_dim, "What a dimension's values are (yaep_dim_kind).");
static const ysp_enum yab_e_acq = YAB_E("Acq", yab_m_acq, "The acquisition: how the next stimulus is chosen (yaep_acq).");
static const ysp_enum yab_e_stop = YAB_E("Stop", yab_m_stop, "Why the run stopped (yaep_stop).");
static const ysp_enum yab_e_err = YAB_E("ErrorCode", yab_m_err,
                                        "A result code (YAEP_OK, YAEP_ERR_*): Error.code, Snapshot.update_rc, "
                                        "Snapshot.threshold_rc.");
#undef YAB_E

#endif /* YSP_AEP_BIND_H */
