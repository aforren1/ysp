/* ysp_serial_bind.h - the enum tables that ysp.serial (Python,
 * ysp_serial_ext.c) and ysp_serial (MEX, bindings/mex/ysp_serial.c) share
 * (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/serial.h and with bindings/share/
 * on the include path. Python makes its classes from these tables and MEX
 * takes the same names, so the two cannot spell a value differently
 * (docs/bindings.md, "One way: enums"). No other module takes these sets.
 * The async workers' policy is ysp/rt.h's set, owned by ysp.rt
 * (bindings/share/ysp_rt_enums.h).
 *
 * The names are the C enums' suffixes in lower case. Stop bits are a count
 * (1 or 2), as data bits are, so they are an int and not a set here. The
 * purge set is MEX's only: Python's purge() takes the rx and tx bools.
 */
#ifndef YSP_SERIAL_BIND_H
#define YSP_SERIAL_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ysb_m_parity[] = { { "none", YSER_PARITY_NONE }, { "odd", YSER_PARITY_ODD },
                                                { "even", YSER_PARITY_EVEN }, { "mark", YSER_PARITY_MARK },
                                                { "space", YSER_PARITY_SPACE } };
static const ysp_enum_member ysb_m_flow[] = { { "none", YSER_FLOW_NONE }, { "rtscts", YSER_FLOW_RTSCTS },
                                              { "xonxoff", YSER_FLOW_XONXOFF } };
static const ysp_enum_member ysb_m_line[] = { { "cts", YSER_LINE_CTS }, { "dsr", YSER_LINE_DSR },
                                              { "ri", YSER_LINE_RI }, { "dcd", YSER_LINE_DCD } };
static const ysp_enum_member ysb_m_purge[] = { { "rx", YSER_PURGE_RX }, { "tx", YSER_PURGE_TX },
                                               { "both", YSER_PURGE_RX | YSER_PURGE_TX } };

#define YSB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.serial", cls, kind, m, doc)
static const ysp_enum ysb_e_parity =
    YSB_E("Parity", 0, ysb_m_parity, "The parity bit (yser_parity). MARK and SPACE: Windows and Linux only.");
static const ysp_enum ysb_e_flow =
    YSB_E("Flow", 0, ysb_m_flow,
          "Flow control (yser_flow): none, the RTS/CTS handshake, or XON/XOFF (0x11 and 0x13 become control "
          "codes).");
static const ysp_enum ysb_e_line =
    YSB_E("Line", YSP_ENUM_FLAG, ysb_m_line, "The input lines that are asserted (YSER_LINE_*): get_lines().");
/* MEX only: 'purge''s third argument. */
static const ysp_enum ysb_e_purge = YSB_E("Purge", 0, ysb_m_purge, "Which buffers 'purge' discards.");

/* The order of the Python module's classes. */
static const ysp_enum* const ysb_sets[] = { &ysb_e_parity, &ysb_e_flow, &ysb_e_line };
#define YSB_N_SETS ((int)(sizeof ysb_sets / sizeof ysb_sets[0]))
enum { YSB_PARITY, YSB_FLOW, YSB_LINE };

#endif /* YSP_SERIAL_BIND_H */
