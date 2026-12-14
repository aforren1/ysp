/* ysp_parallel_bind.h - the enum tables that ysp.parallel (Python,
 * ysp_parallel_ext.c) and ysp_parallel (MEX, bindings/mex/ysp_parallel.c)
 * share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/parallel.h and with
 * bindings/share/ on the include path. Python makes its classes from these
 * tables and MEX takes the same names, so the two cannot spell a value
 * differently (docs/bindings.md, "One way: enums"). No other module takes
 * these sets. The async worker's policy is ysp/rt.h's set, owned by ysp.rt
 * (bindings/share/ysp_rt_enums.h).
 *
 * The names are the C names' suffixes in lower case. Status and Control are
 * the registers' named bits; a register's other bits (status bits 0 to 2,
 * control bits 4, 6 and 7) have no name in ysp/parallel.h, so the bindings
 * neither give nor take them. The data byte is a number (a trigger code), not
 * a set. LPT1 to LPT3 are base addresses, not a set: base_addr takes any
 * address.
 */
#ifndef YSP_PARALLEL_BIND_H
#define YSP_PARALLEL_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ypb_m_backend[] = { { "default", YPAR_BACKEND_DEFAULT }, { "ppdev", YPAR_BACKEND_PPDEV },
                                                 { "direct", YPAR_BACKEND_DIRECT }, { "inpout", YPAR_BACKEND_INPOUT } };
static const ysp_enum_member ypb_m_status[] = { { "error", YPAR_STATUS_ERROR }, { "select", YPAR_STATUS_SELECT },
                                                { "paper", YPAR_STATUS_PAPER }, { "ack", YPAR_STATUS_ACK },
                                                { "busy", YPAR_STATUS_BUSY } };
static const ysp_enum_member ypb_m_control[] = { { "strobe", YPAR_CONTROL_STROBE },
                                                 { "autofeed", YPAR_CONTROL_AUTOFEED },
                                                 { "init", YPAR_CONTROL_INIT },
                                                 { "select", YPAR_CONTROL_SELECT },
                                                 { "dir", YPAR_CONTROL_DIR } };

#define YPB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.parallel", cls, kind, m, doc)
static const ysp_enum ypb_e_backend =
    YPB_E("Backend", 0, ypb_m_backend,
          "The port access (ypar_backend): DEFAULT is PPDEV on Linux and INPOUT on Windows; DIRECT is raw x86 "
          "port I/O (Linux, root).");
static const ysp_enum ypb_e_status =
    YPB_E("Status", YSP_ENUM_FLAG, ypb_m_status,
          "The status register's named bits (YPAR_STATUS_*), as read: BUSY is inverted in hardware.");
static const ysp_enum ypb_e_control =
    YPB_E("Control", YSP_ENUM_FLAG, ypb_m_control,
          "The control register's named bits (YPAR_CONTROL_*), as written: STROBE, AUTOFEED and SELECT are "
          "inverted in hardware; DIR set makes a bidirectional port's data lines inputs.");

/* The order of the Python module's classes. */
static const ysp_enum* const ypb_sets[] = { &ypb_e_backend, &ypb_e_status, &ypb_e_control };
#define YPB_N_SETS ((int)(sizeof ypb_sets / sizeof ypb_sets[0]))
enum { YPB_BACKEND, YPB_STATUS, YPB_CONTROL };

/* The named bits of a register set. */
YSP_ENUM_FN int ypb_mask(const ysp_enum* e) {
    int i, m = 0;
    for (i = 0; i < e->n; i++) m |= e->m[i].value;
    return m;
}

#endif /* YSP_PARALLEL_BIND_H */
