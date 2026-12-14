/* ysp_color_enums.h - ysp/color.h's sets that more than one binding gives
 * (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/color.h and ysp_enum.h. The
 * owner is ysp.color (bindings/python/ysp_color): ysp.gfx imports its Space
 * and Cones, so a ysp.color.Space member passes to Gfx.color() and a
 * stimulus's space= (docs/bindings.md, "Shared sets"). MEX takes and gives
 * the same names.
 *
 * The names are the C enums' suffixes in lower case: YCOL_SPACE_DISPLAY_P3
 * is "display_p3". ycol_space_from_name()'s own names ("display-p3",
 * "dkl-cart") hold a '-', which no Python member name can; ysp_color_enums_check()
 * holds the two lists to each other at import.
 */
#ifndef YSP_COLOR_ENUMS_H
#define YSP_COLOR_ENUMS_H

#include "ysp_enum.h"
#include <string.h>

static const ysp_enum_member ysp_color_m_space[] = {
    { "rgb", YCOL_SPACE_RGB }, { "device", YCOL_SPACE_DEVICE }, { "xyz", YCOL_SPACE_XYZ }, { "xyy", YCOL_SPACE_XYY },
    { "cielab", YCOL_SPACE_CIELAB }, { "cielch", YCOL_SPACE_CIELCH }, { "cieluv", YCOL_SPACE_CIELUV },
    { "cielchuv", YCOL_SPACE_CIELCHUV }, { "oklab", YCOL_SPACE_OKLAB }, { "oklch", YCOL_SPACE_OKLCH },
    { "srgb", YCOL_SPACE_SRGB }, { "display_p3", YCOL_SPACE_DISPLAY_P3 }, { "rec2020", YCOL_SPACE_REC2020 },
    { "lms", YCOL_SPACE_LMS }, { "cone", YCOL_SPACE_CONE }, { "dkl", YCOL_SPACE_DKL },
    { "dkl_cart", YCOL_SPACE_DKL_CART }, { "mb", YCOL_SPACE_MB }
};
static const ysp_enum_member ysp_color_m_cones[] = { { "ss2", YCOL_CONES_SS2 }, { "ss10", YCOL_CONES_SS10 } };

static const ysp_enum ysp_color_space =
    YSP_ENUM_DEF("ysp.color", "Space", 0, ysp_color_m_space, "A color space (ycol_space).");
static const ysp_enum ysp_color_cones =
    YSP_ENUM_DEF("ysp.color", "Cones", 0, ysp_color_m_cones,
                 "Cone fundamentals: Stockman and Sharpe (2000), 2 or 10 degree (ycol_cones).");

/* 0, or -1 with the first difference in err: the table must name every
 * space of ycol_spaces(), with its value, '-' read as '_'. */
YSP_ENUM_FN int ysp_color_enums_check(char* err, size_t cap) {
    int n, i;
    const ycol_space_info* si = ycol_spaces(&n);
    if (n != ysp_color_space.n) {
        snprintf(err, cap, "ysp_color_enums.h: %d spaces, ysp/color.h has %d", ysp_color_space.n, n);
        return -1;
    }
    for (i = 0; i < n; i++) {
        char nm[32];
        size_t k;
        int v = -1;
        for (k = 0; si[i].name[k] && k + 1 < sizeof nm; k++) nm[k] = si[i].name[k] == '-' ? '_' : si[i].name[k];
        nm[k] = '\0';
        if (ysp_enum_value(&ysp_color_space, nm, &v) < 0 || v != (int)si[i].space) {
            snprintf(err, cap, "ysp_color_enums.h: space '%s' (%d) differs from ysp/color.h", nm, (int)si[i].space);
            return -1;
        }
    }
    return 0;
}

#endif /* YSP_COLOR_ENUMS_H */
