/* ysp_rigfile_bind.h - the enum tables that ysp.rigfile (Python,
 * ysp_rigfile_ext.c) and ysp_rigfile (MEX, bindings/mex/ysp_rigfile.c)
 * share (bindings/share/ysp_enum.h; docs/bindings.md, "One way: enums").
 * Not a library header: include it after ysp/eye.h, ysp/dpx.h and
 * ysp/rigfile.h (declarations are enough), ysp_enum.h, ysp_input_enums.h
 * and ysp_box_enums.h.
 *
 *   - This module's sets: the families of other headers (Family), a
 *     loopback file's check, the error codes, a signal's units, device and
 *     adapter, a gaze signal's eye.
 *   - The sets a rig profile hands to another module, as that module's
 *     class: a role's family is ysp.box.Family for a box device and
 *     ysp.rigfile.Family for the others; an eye role's backend and clock
 *     are ysp.eye's Backend and Clock; a dpx role's pixel_mode and model are
 *     ysp.dpx's PixelMode and Model. So desc(role) passes straight into
 *     ysp.device.Device, ysp.eye.Tracker or ysp.dpx.Dpx. Python imports
 *     ysp.eye and ysp.dpx only when it reads such a role (ysp_penum_init at
 *     the first use), so a rig without them needs neither distribution.
 *     These tables list only the members a profile can hold; the owner's
 *     class must have them (checked at that import).
 */
#ifndef YSP_RIGFILE_BIND_H
#define YSP_RIGFILE_BIND_H

#include <string.h>
#include "ysp_enum.h"

/* ---- ysp.rigfile's own sets ------------------------------------------------- */

/* The families other headers open; the box families are ysp.box.Family. */
static const ysp_enum_member yrb_m_family[] = {
    { "lsl", YRIG_FAMILY_LSL }, { "eyelink", YRIG_FAMILY_EYELINK }, { "pupil_neon", YRIG_FAMILY_PUPIL_NEON },
    { "pupil_core", YRIG_FAMILY_PUPIL_CORE }, { "dpx", YRIG_FAMILY_DPX }, { "mouse", YRIG_FAMILY_MOUSE },
    { "webcam", YRIG_FAMILY_WEBCAM }
};
static const ysp_enum_member yrb_m_check[] = {
    { "none", YRIG_CHECK_NONE }, { "ok", YRIG_CHECK_OK }, { "missing", YRIG_CHECK_MISSING },
    { "changed", YRIG_CHECK_CHANGED }, { "differs", YRIG_CHECK_DIFFERS }, { "not_run", YRIG_CHECK_NOT_RUN }
};
/* the names are the MEX error ids' last part too (ysp_rigfile:missing) */
static const ysp_enum_member yrb_m_err[] = {
    { "ok", YRIG_OK }, { "arg", YRIG_ERR_ARG }, { "io", YRIG_ERR_IO }, { "folder", YRIG_ERR_FOLDER },
    { "json", YRIG_ERR_JSON }, { "format", YRIG_ERR_FORMAT }, { "missing", YRIG_ERR_MISSING }, { "full", YRIG_ERR_FULL }
};
/* the file's spellings (yrig_units_name()), so a set_signal() call reads as
 * the file does */
static const ysp_enum_member yrb_m_units[] = {
    { "display_px", YRIG_UNITS_DISPLAY_PX }, { "display_cm", YRIG_UNITS_DISPLAY_CM },
    { "display_deg", YRIG_UNITS_DISPLAY_DEG }, { "workspace_cm", YRIG_UNITS_WORKSPACE_CM },
    { "device", YRIG_UNITS_DEVICE }
};
static const ysp_enum_member yrb_m_sigdev[] = { { "any", YRIG_DEVICE_ANY }, { "click", YRIG_DEVICE_CLICK } };
static const ysp_enum_member yrb_m_adapter[] = { { "raw_mouse", YRIG_ADAPTER_RAW_MOUSE }, { "eye", YRIG_ADAPTER_EYE } };
static const ysp_enum_member yrb_m_eye[] = { { "left", YRIG_EYE_LEFT }, { "right", YRIG_EYE_RIGHT }, { "both", YRIG_EYE_BOTH } };

#define YRB_E(cls, m, doc) YSP_ENUM_DEF("ysp.rigfile", cls, 0, m, doc)
static const ysp_enum yrb_family = YRB_E("Family", yrb_m_family,
                                         "A role's family that another header opens; a box device's is ysp.box.Family.");
static const ysp_enum yrb_check = YRB_E("Check", yrb_m_check, "What the load's check found for a loopback file.");
static const ysp_enum yrb_err = YRB_E("ErrorCode", yrb_m_err, "A result code: Error.args[1].");
static const ysp_enum yrb_units = YRB_E("Units", yrb_m_units, "A signal's units (SIGNALS).");
static const ysp_enum yrb_sigdev = YRB_E("SignalDevice", yrb_m_sigdev,
                                         "Which mouse a signal takes: ANY, or CLICK (the one clicked first).");
static const ysp_enum yrb_adapter = YRB_E("Adapter", yrb_m_adapter, "A signal's adapter.");
static const ysp_enum yrb_eye = YRB_E("Eye", yrb_m_eye, "The eye a gaze signal takes: LEFT, RIGHT, or BOTH (their mean).");
#undef YRB_E

/* ---- other modules' sets, as a profile holds them ----------------------------- */

static const ysp_enum_member yrb_m_backend[] = {
    { "eyelink", YEYE_BACKEND_EYELINK }, { "pupil_neon", YEYE_BACKEND_PUPIL_NEON }, { "pupil_core", YEYE_BACKEND_PUPIL_CORE },
    { "mouse", YEYE_BACKEND_MOUSE }, { "webcam", YEYE_BACKEND_WEBCAM }
};
static const ysp_enum_member yrb_m_clock[] = { { "bracket", YEYE_CLOCK_BRACKET }, { "sdk", YEYE_CLOCK_SDK } };
static const ysp_enum_member yrb_m_pixel[] = {
    { "off", YDPX_PIXEL_OFF }, { "rgb", YDPX_PIXEL_RGB }, { "gb", YDPX_PIXEL_GB }, { "b", YDPX_PIXEL_B }
};
/* the I/O devices a dpx role can name: rigfile.h's list, in its order */
static const ysp_enum_member yrb_m_model[] = {
    { "datapixx", YDPX_MODEL_DATAPIXX }, { "datapixx2", YDPX_MODEL_DATAPIXX2 }, { "datapixx3", YDPX_MODEL_DATAPIXX3 },
    { "viewpixx", YDPX_MODEL_VIEWPIXX }, { "propixx_ctrl", YDPX_MODEL_PROPIXX_CTRL }
};
/* the file's spelling of each yrb_m_model entry (ydpx_model_name()) */
static const char* const yrb_model_file[] = { "DATAPixx", "DATAPixx2", "DATAPixx3", "VIEWPixx", "PROPixx controller" };

static const ysp_enum yrb_backend = YSP_ENUM_DEF("ysp.eye", "Backend", 0, yrb_m_backend, "");
static const ysp_enum yrb_clock = YSP_ENUM_DEF("ysp.eye", "Clock", 0, yrb_m_clock, "");
static const ysp_enum yrb_pixel = YSP_ENUM_DEF("ysp.dpx", "PixelMode", 0, yrb_m_pixel, "");
static const ysp_enum yrb_model = YSP_ENUM_DEF("ysp.dpx", "Model", 0, yrb_m_model, "");

/* A role's family: ysp.box.Family's table for a box device, else this
 * module's. NULL for a value in neither. */
YSP_ENUM_FN const ysp_enum* yrb_family_set(int family) {
    if (ysp_enum_name(&ysp_box_family, family)) return &ysp_box_family;
    if (ysp_enum_name(&yrb_family, family)) return &yrb_family;
    return NULL;
}

/* A family name in any case, either table: 0, or -1. */
YSP_ENUM_FN int yrb_family_value(const char* s, int* out) {
    return ysp_enum_value(&ysp_box_family, s, out) == 0 || ysp_enum_value(&yrb_family, s, out) == 0 ? 0 : -1;
}

/* The file's model name to its YDPX_MODEL_* value; -1 for "" (any). */
YSP_ENUM_FN int yrb_model_value(const char* file) {
    int i;
    for (i = 0; i < (int)(sizeof yrb_model_file / sizeof yrb_model_file[0]); i++)
        if (strcmp(file, yrb_model_file[i]) == 0) return yrb_m_model[i].value;
    return -1;
}

/* yrig_dpx.pixel_mode (YRIG_PIXEL_*) to ysp/dpx.h's number. */
YSP_ENUM_FN int yrb_pixel_value(int rig) {
    return rig == YRIG_PIXEL_RGB ? YDPX_PIXEL_RGB : rig == YRIG_PIXEL_GB ? YDPX_PIXEL_GB : rig == YRIG_PIXEL_B ? YDPX_PIXEL_B
                                                                                                           : YDPX_PIXEL_OFF;
}

#endif /* YSP_RIGFILE_BIND_H */
