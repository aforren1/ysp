/* ysp_color_bind.h - the enum tables that ysp.color (Python, ysp_color_ext.c)
 * and ysp_color (MEX, bindings/mex/ysp_color.c) share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/color.h and ysp_enum.h, with
 * bindings/share/ on the include path. Python makes its classes from these
 * tables and MEX takes and gives the same names, so the two cannot spell a
 * value differently (docs/bindings.md, "One way: enums"). Space and Cones are
 * in bindings/share/ysp_color_enums.h, because ysp.gfx takes them too; no
 * other module takes the sets here.
 *
 * The names are the C names' suffixes in lower case. Three sets have no C
 * enum of their own: Gun (ycol_cal_add's gun, -1 to 3, with YCOL_GUN_BLACK
 * and YCOL_GUN_WHITE), Channel (ycol_gamut's below and above, bit k for
 * channel k) and ConvertFlag (ycol_convert_n's flag bytes). Gun, Channel and
 * ColorFlag come in MEX's numeric arrays (cal_derive's readings, a gamut's
 * columns, convert's flags), so they have YSP_ENUM_ARRAY: 'constants' gives
 * them.
 */
#ifndef YSP_COLOR_BIND_H
#define YSP_COLOR_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member ycb_m_lum_method[] = { { "hfp", YCOL_LUM_HFP }, { "min_motion", YCOL_LUM_MIN_MOTION },
                                                    { "min_border", YCOL_LUM_MIN_BORDER }, { "other", YCOL_LUM_OTHER } };
static const ysp_enum_member ycb_m_adapt[] = { { "none", YCOL_ADAPT_NONE }, { "bradford", YCOL_ADAPT_BRADFORD } };
static const ysp_enum_member ycb_m_plane[] = { { "dkl", YCOL_PLANE_DKL }, { "cone", YCOL_PLANE_CONE },
                                               { "oklch", YCOL_PLANE_OKLCH }, { "cielch", YCOL_PLANE_CIELCH } };
static const ysp_enum_member ycb_m_map[] = { { "scale", YCOL_MAP_SCALE }, { "chroma_oklch", YCOL_MAP_CHROMA_OKLCH },
                                             { "chroma_cielch", YCOL_MAP_CHROMA_CIELCH },
                                             { "chroma_dkl", YCOL_MAP_CHROMA_DKL }, { "clip", YCOL_MAP_CLIP } };
static const ysp_enum_member ycb_m_gun[] = { { "black", YCOL_GUN_BLACK }, { "r", 0 }, { "g", 1 }, { "b", 2 },
                                             { "white", YCOL_GUN_WHITE } };
static const ysp_enum_member ycb_m_err[] = { { "ok", YCOL_OK }, { "arg", YCOL_ERR_ARG }, { "full", YCOL_ERR_FULL },
                                             { "refused", YCOL_ERR_REFUSED }, { "format", YCOL_ERR_FORMAT },
                                             { "range", YCOL_ERR_RANGE } };
static const ysp_enum_member ycb_m_channel[] = { { "r", 0x1 }, { "g", 0x2 }, { "b", 0x4 } };
static const ysp_enum_member ycb_m_color_flag[] = { { "achromatic", YCOL_F_ACHROMATIC },
                                                    { "via_device", YCOL_F_VIA_DEVICE } };
static const ysp_enum_member ycb_m_convert_flag[] = { { "in_gamut", 0x1 }, { "refused", 0x2 } };
static const ysp_enum_member ycb_m_cal_flag[] = { { "nominal", YCOL_CAL_NOMINAL }, { "has_xy", YCOL_CAL_HAS_XY },
                                                  { "has_spectra", YCOL_CAL_HAS_SPECTRA },
                                                  { "spectra_nominal", YCOL_CAL_SPECTRA_NOMINAL } };
static const ysp_enum_member ycb_m_lum_flag[] = { { "stated", YCOL_LUM_STATED }, { "fit_s", YCOL_LUM_FIT_S } };
static const ysp_enum_member ycb_m_can[] = { { "rgb", YCOL_CAN_RGB }, { "xyz", YCOL_CAN_XYZ }, { "lms", YCOL_CAN_LMS },
                                             { "bg", YCOL_CAN_BG } };

#define YCB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.color", cls, kind, m, doc)
static const ysp_enum ycb_e_lum_method =
    YCB_E("LumMethod", 0, ycb_m_lum_method, "How a participant set the luminance nulls (ycol_lum_method).");
static const ysp_enum ycb_e_adapt =
    YCB_E("Adapt", 0, ycb_m_adapt, "What a D65 source's white becomes on the display (ycol_adapt).");
static const ysp_enum ycb_e_plane =
    YCB_E("Plane", 0, ycb_m_plane, "The plane of a gamut ring (ycol_plane): what fixed and the radii are.");
static const ysp_enum ycb_e_map =
    YCB_E("MapMethod", 0, ycb_m_map, "How a color outside the gamut is brought inside (ycol_map_method).");
static const ysp_enum ycb_e_gun =
    YCB_E("Gun", YSP_ENUM_ARRAY, ycb_m_gun,
          "What a calibration reading measured: all guns at 0 (BLACK), one gun (R, G, B), or all at the level "
          "(WHITE, the additivity check).");
static const ysp_enum ycb_e_err =
    YCB_E("ErrorCode", 0, ycb_m_err, "A result code (YCOL_OK, YCOL_ERR_*): Gamut.status.");
static const ysp_enum ycb_e_channel =
    YCB_E("Channel", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, ycb_m_channel,
          "Linear RGB channels as bits: a Gamut's below (under 0) and above (over 1).");
static const ysp_enum ycb_e_color_flag =
    YCB_E("ColorFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, ycb_m_color_flag, "A converted color's flags (YCOL_F_*).");
static const ysp_enum ycb_e_convert_flag =
    YCB_E("ConvertFlag", YSP_ENUM_FLAG, ycb_m_convert_flag,
          "The bits of each byte of Context.convert_n()'s flags: in gamut, refused (the triple is NaN).");
static const ysp_enum ycb_e_cal_flag =
    YCB_E("CalFlag", YSP_ENUM_FLAG, ycb_m_cal_flag, "A calibration's flags (YCOL_CAL_*).");
static const ysp_enum ycb_e_lum_flag =
    YCB_E("LumFlag", YSP_ENUM_FLAG, ycb_m_lum_flag, "A luminance record's flags (YCOL_LUM_STATED, YCOL_LUM_FIT_S).");
static const ysp_enum ycb_e_can =
    YCB_E("Can", YSP_ENUM_FLAG, ycb_m_can,
          "What a context can convert (YCOL_CAN_*): Context.can, and what a space needs (spaces()).");
#undef YCB_E

/* The order of the Python module's classes after Space and Cones; MEX's
 * 'constants' reads it too. */
static const ysp_enum* const ycb_sets[] = { &ycb_e_lum_method, &ycb_e_adapt, &ycb_e_plane, &ycb_e_map,
                                            &ycb_e_gun, &ycb_e_err, &ycb_e_channel, &ycb_e_color_flag,
                                            &ycb_e_convert_flag, &ycb_e_cal_flag, &ycb_e_lum_flag, &ycb_e_can };
#define YCB_N_SETS ((int)(sizeof ycb_sets / sizeof ycb_sets[0]))
enum { YCB_LUM_METHOD, YCB_ADAPT, YCB_PLANE, YCB_MAP, YCB_GUN, YCB_ERR, YCB_CHANNEL, YCB_COLOR_FLAG, YCB_CONVERT_FLAG,
       YCB_CAL_FLAG, YCB_LUM_FLAG, YCB_CAN };

#endif /* YSP_COLOR_BIND_H */
