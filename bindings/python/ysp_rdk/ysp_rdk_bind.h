/* ysp_rdk_bind.h - the enum tables that ysp.rdk (Python, ysp_rdk_ext.c) and
 * ysp_rdk (MEX, bindings/mex/ysp_rdk.c) share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/rdk.h and with bindings/share/
 * on the include path. Python makes its classes from these tables and MEX
 * takes the same names, so the two cannot spell a value differently
 * (docs/bindings.md, "One way: enums"). No other module takes these sets:
 * ysp.gfx's Aperture is gfx.h's set, with other values, so the class here is
 * ysp.rdk's own.
 *
 * The names are the C enums' suffixes in lower case. Event's bits are a
 * numeric array (events()), so it has YSP_ENUM_ARRAY: MEX's 'constants'
 * gives it.
 */
#ifndef YSP_RDK_BIND_H
#define YSP_RDK_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member yrb_m_algorithm[] = { { "custom", YRDK_CUSTOM }, { "wn", YRDK_WN }, { "mn", YRDK_MN },
                                                   { "ll", YRDK_LL }, { "bm", YRDK_BM } };
static const ysp_enum_member yrb_m_aperture[] = { { "circle", YRDK_CIRCLE }, { "rect", YRDK_RECT } };
static const ysp_enum_member yrb_m_signal[] = { { "same", YRDK_SIGNAL_SAME }, { "different", YRDK_SIGNAL_DIFFERENT },
                                                { "least_recent", YRDK_SIGNAL_LEAST_RECENT } };
static const ysp_enum_member yrb_m_select[] = { { "exact", YRDK_EXACT }, { "bernoulli", YRDK_BERNOULLI } };
static const ysp_enum_member yrb_m_noise[] = { { "direction", YRDK_NOISE_DIRECTION },
                                               { "position", YRDK_NOISE_POSITION }, { "walk", YRDK_NOISE_WALK } };
static const ysp_enum_member yrb_m_edge[] = { { "wrap", YRDK_WRAP }, { "replot", YRDK_REPLOT } };
static const ysp_enum_member yrb_m_clock[] = { { "onset", YRDK_CLOCK_ONSET }, { "frames", YRDK_CLOCK_FRAMES } };
static const ysp_enum_member yrb_m_event[] = { { "signal", YRDK_EV_SIGNAL }, { "wrapped", YRDK_EV_WRAPPED },
                                               { "placed", YRDK_EV_PLACED } };

#define YRB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.rdk", cls, kind, m, doc)
static const ysp_enum yrb_e_algorithm =
    YRB_E("Algorithm", 0, yrb_m_algorithm,
          "The motion algorithm (yrdk_algorithm): CUSTOM takes the rule fields; WN, MN, LL and BM are presets.");
static const ysp_enum yrb_e_aperture = YRB_E("Aperture", 0, yrb_m_aperture, "The field's shape (yrdk_shape).");
static const ysp_enum yrb_e_signal =
    YRB_E("Signal", 0, yrb_m_signal, "Which dots carry the signal from one update to the next (yrdk_signal).");
static const ysp_enum yrb_e_select =
    YRB_E("Select", 0, yrb_m_select, "How many dots are signal: exactly coherence x n, or each by chance (yrdk_select).");
static const ysp_enum yrb_e_noise = YRB_E("Noise", 0, yrb_m_noise, "What a noise dot does (yrdk_noise).");
static const ysp_enum yrb_e_edge = YRB_E("Edge", 0, yrb_m_edge, "What a dot that leaves the field does (yrdk_edge).");
static const ysp_enum yrb_e_clock =
    YRB_E("Clock", 0, yrb_m_clock, "What a step's displacement follows: the onsets or a frame count (yrdk_clock).");
static const ysp_enum yrb_e_event =
    YRB_E("Event", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yrb_m_event,
          "A dot's events on its last update (YRDK_EV_*): the bits of events(), a uint8 array.");

/* The order of the Python module's classes; MEX's 'constants' reads it too. */
static const ysp_enum* const yrb_sets[] = { &yrb_e_algorithm, &yrb_e_aperture, &yrb_e_signal, &yrb_e_select,
                                            &yrb_e_noise, &yrb_e_edge, &yrb_e_clock, &yrb_e_event };
#define YRB_N_SETS ((int)(sizeof yrb_sets / sizeof yrb_sets[0]))
enum { YRB_ALGORITHM, YRB_APERTURE, YRB_SIGNAL, YRB_SELECT, YRB_NOISE, YRB_EDGE, YRB_CLOCK, YRB_EVENT };

#endif /* YSP_RDK_BIND_H */
