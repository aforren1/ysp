/* ysp_vis_enums.h - the enum tables of ysp-vis (bindings/share/ysp_enum.h)
 *
 * Not a library header: ysp_vis_core.h includes it after ysp/screen.h,
 * ysp/gfx.h, ysp/video.h and pack/layout. The Python module ysp._vis makes
 * the classes of ysp.screen, ysp.gfx and ysp.video from these tables (each
 * table names the module that owns its class); the MEX core takes and gives
 * the same names (bindings/mex/ysp_mex_enum.h). So a name is the same in
 * Python and in MATLAB (docs/bindings.md, "One way: enums").
 *
 * Shared sets: ysp.gfx owns Align, which ysp.video's draw() takes too;
 * ysp.color owns Space and Cones (ysp_color_enums.h); ysp.input owns Kind,
 * EventType, EventFlag and Tier, which name an input event's fields and a
 * record's tier (ysp_input_enums.h).
 *
 * The names are the C suffixes in lower case, as ysp/gfx.h's parameter
 * tables spell them. A set of the gfx parameter rows leaves out the values
 * the binding does not take (mask_tex, compound). yv_enums_check() holds
 * each such table to its row of ygfx_enum_params() at import, so a new name
 * in ysp/gfx.h fails the import, not a call.
 *
 * YSP_ENUM_ARRAY marks the sets whose values come in numeric fields that stay
 * numbers (a record's path, tier, flags and phases; a movie record's
 * decision and why): MEX's 'constants' gives those.
 */
#ifndef YSP_VIS_ENUMS_H
#define YSP_VIS_ENUMS_H

#include "ysp_enum.h"
#include "ysp_input_enums.h"
#include "ysp_color_enums.h"

/* ---- ysp.screen ------------------------------------------------------------- */

static const ysp_enum_member yv_m_backend[] = {
    { "auto", YSCR_BACKEND_AUTO }, { "dxgi_flip", YSCR_BACKEND_DXGI_FLIP }, { "composition", YSCR_BACKEND_COMPOSITION },
    { "glx_oml", YSCR_BACKEND_GLX_OML }, { "metal", YSCR_BACKEND_METAL }, { "sim", YSCR_BACKEND_SIM }
};
static const ysp_enum_member yv_m_settle[] = {
    { "auto", YSCR_SETTLE_AUTO }, { "strict", YSCR_SETTLE_STRICT }, { "warn", YSCR_SETTLE_WARN }, { "off", YSCR_SETTLE_OFF }
};
static const ysp_enum_member yv_m_foreground[] = {
    { "auto", YSCR_FOREGROUND_AUTO }, { "honor", YSCR_FOREGROUND_HONOR }, { "force", YSCR_FOREGROUND_FORCE }
};
static const ysp_enum_member yv_m_window_thread[] = {
    { "auto", YSCR_WINDOW_THREAD_AUTO }, { "on", YSCR_WINDOW_THREAD_ON }, { "off", YSCR_WINDOW_THREAD_OFF }
};
static const ysp_enum_member yv_m_corner[] = {
    { "top_left", YSCR_TOP_LEFT }, { "top_right", YSCR_TOP_RIGHT }, { "bottom_left", YSCR_BOTTOM_LEFT },
    { "bottom_right", YSCR_BOTTOM_RIGHT }
};
static const ysp_enum_member yv_m_phase[] = {
    { "evaluate", YSCR_PHASE_EVALUATE }, { "script", YSCR_PHASE_SCRIPT }, { "draw", YSCR_PHASE_DRAW },
    { "upload", YSCR_PHASE_UPLOAD }, { "swap", YSCR_PHASE_SWAP }, { "gpu", YSCR_PHASE_GPU },
    { "extension", YSCR_PHASE_EXTENSION }
};
static const ysp_enum_member yv_m_path[] = {
    { "unknown", YSCR_PATH_UNKNOWN }, { "composed", YSCR_PATH_COMPOSED }, { "overlay", YSCR_PATH_OVERLAY },
    { "independent", YSCR_PATH_INDEPENDENT }, { "simulated", YSCR_PATH_SIMULATED }
};
static const ysp_enum_member yv_m_flip_flag[] = {
    { "pending", YSCR_FLIP_PENDING }, { "estimated", YSCR_FLIP_ESTIMATED }, { "late_target", YSCR_FLIP_LATE_TARGET },
    { "occluded", YSCR_FLIP_OCCLUDED }, { "grid_unstable", YSCR_FLIP_GRID_UNSTABLE }, { "early", YSCR_FLIP_EARLY },
    { "skipped", YSCR_FLIP_SKIPPED }, { "canceled", YSCR_FLIP_CANCELED }, { "onset_planned", YSCR_FLIP_ONSET_PLANNED },
    { "below_tier", YSCR_FLIP_BELOW_TIER }, { "code_at_risk", YSCR_FLIP_CODE_AT_RISK },
    { "text_input", YSCR_FLIP_TEXT_INPUT }, { "unsynced", YSCR_FLIP_UNSYNCED }
};
static const ysp_enum_member yv_m_code_risk[] = {
    { "composed", YSCR_CODE_RISK_COMPOSED }, { "advanced_color", YSCR_CODE_RISK_ADVANCED_COLOR },
    { "gamma", YSCR_CODE_RISK_GAMMA }, { "scaled", YSCR_CODE_RISK_SCALED }, { "unverified", YSCR_CODE_RISK_UNVERIFIED },
    { "verify_failed", YSCR_CODE_RISK_VERIFY_FAILED }, { "state_unknown", YSCR_CODE_RISK_STATE_UNKNOWN }
};
static const ysp_enum_member yv_m_abort[] = {
    { "key", YSCR_ABORT_KEY }, { "close", YSCR_ABORT_CLOSE }, { "alt_f4", YSCR_ABORT_ALT_F4 },
    { "quit", YSCR_ABORT_QUIT }, { "request", YSCR_ABORT_REQUEST }, { "panic", YSCR_ABORT_PANIC }
};
static const ysp_enum_member yv_m_timing[] = {
    { "fixed_grid", YSCR_FIXED_GRID }, { "continuous", YSCR_CONTINUOUS }, { "callback", YSCR_CALLBACK }
};
static const ysp_enum_member yv_m_settle_result[] = {
    { "settled", YSCR_SETTLED }, { "failed", YSCR_SETTLE_FAILED }, { "skipped", YSCR_SETTLE_SKIPPED },
    { "aborted", YSCR_SETTLE_ABORTED }
};
static const ysp_enum_member yv_m_settle_source[] = {
    { "default", YSCR_SETTLE_SRC_DEFAULT }, { "desc", YSCR_SETTLE_SRC_DESC }, { "env", YSCR_SETTLE_SRC_ENV },
    { "backend", YSCR_SETTLE_SRC_BACKEND }
};
static const ysp_enum_member yv_m_settle_condition[] = {
    { "none", YSCR_SETTLE_C_NONE }, { "anchor", YSCR_SETTLE_C_ANCHOR }, { "stats", YSCR_SETTLE_C_STATS },
    { "early", YSCR_SETTLE_C_EARLY }, { "late", YSCR_SETTLE_C_LATE }, { "grid", YSCR_SETTLE_C_GRID },
    { "tier", YSCR_SETTLE_C_TIER }, { "path", YSCR_SETTLE_C_PATH }, { "depth", YSCR_SETTLE_C_DEPTH },
    { "spread", YSCR_SETTLE_C_SPREAD }, { "unsynced", YSCR_SETTLE_C_UNSYNCED }
};
static const ysp_enum_member yv_m_foreground_result[] = {
    { "na", YSCR_FG_NA }, { "granted", YSCR_FG_GRANTED }, { "forced", YSCR_FG_FORCED }, { "refused", YSCR_FG_REFUSED }
};
static const ysp_enum_member yv_m_sync_rule[] = { { "flips", YSCR_SYNC_RULE_FLIPS }, { "rate", YSCR_SYNC_RULE_RATE } };

static const ysp_enum yv_e_backend = YSP_ENUM_DEF("ysp.screen", "Backend", 0, yv_m_backend,
    "The presenter (yscr_backend): auto, dxgi_flip and composition (Windows), glx_oml (Linux X11), metal (macOS), sim.");
static const ysp_enum yv_e_settle = YSP_ENUM_DEF("ysp.screen", "Settle", 0, yv_m_settle,
    "Open's settling (desc.settle): strict fails the open, warn records it, off skips it.");
static const ysp_enum yv_e_foreground = YSP_ENUM_DEF("ysp.screen", "Foreground", 0, yv_m_foreground,
    "How the window takes the foreground at open (desc.foreground).");
static const ysp_enum yv_e_window_thread = YSP_ENUM_DEF("ysp.screen", "WindowThread", 0, yv_m_window_thread,
    "Whether ysp/screen.h's own thread owns the window (desc.window_thread).");
static const ysp_enum yv_e_corner = YSP_ENUM_DEF("ysp.screen", "Corner", 0, yv_m_corner,
    "The photodiode patch's corner (desc.patch.corner).");
static const ysp_enum yv_e_phase = YSP_ENUM_DEF("ysp.screen", "Phase", YSP_ENUM_ARRAY, yv_m_phase,
    "A frame phase: Screen.mark() and the index into Record.phases.");
static const ysp_enum yv_e_path = YSP_ENUM_DEF("ysp.screen", "Path", YSP_ENUM_ARRAY, yv_m_path,
    "How a flip reached the display (yscr_path): Record.path.");
static const ysp_enum yv_e_flip_flag = YSP_ENUM_DEF("ysp.screen", "FlipFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yv_m_flip_flag,
    "A flip record's flags (YSCR_FLIP_*): Record.flags.");
static const ysp_enum yv_e_code_risk = YSP_ENUM_DEF("ysp.screen", "CodeRisk", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yv_m_code_risk,
    "Why a code pixel may not reach the display exactly (YSCR_CODE_RISK_*): Record.code_risk.");
static const ysp_enum yv_e_abort = YSP_ENUM_DEF("ysp.screen", "AbortReason", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yv_m_abort,
    "Why begin() raised Abort (YSCR_ABORT_*): Abort.reasons.");
static const ysp_enum yv_e_timing = YSP_ENUM_DEF("ysp.screen", "TimingKind", 0, yv_m_timing,
    "The presenter's timing model (yscr_kind): caps()['kind'].");
static const ysp_enum yv_e_settle_result = YSP_ENUM_DEF("ysp.screen", "SettleResult", 0, yv_m_settle_result,
    "What open's settling came to: settle()['result'].");
static const ysp_enum yv_e_settle_source = YSP_ENUM_DEF("ysp.screen", "SettleSource", 0, yv_m_settle_source,
    "Where the settle mode came from: settle()['source'].");
static const ysp_enum yv_e_settle_condition = YSP_ENUM_DEF("ysp.screen", "SettleCondition", 0, yv_m_settle_condition,
    "The condition not met at the cap, or the last that broke a run: settle()['condition'].");
static const ysp_enum yv_e_foreground_result = YSP_ENUM_DEF("ysp.screen", "ForegroundResult", 0, yv_m_foreground_result,
    "How the window got the foreground (YSCR_FG_*): settle()['foreground'].");
static const ysp_enum yv_e_sync_rule = YSP_ENUM_DEF("ysp.screen", "SyncRule", 0, yv_m_sync_rule,
    "The sync guard's rule that fired: sync()['rule'].");

/* ---- ysp.gfx ------------------------------------------------------------------ */

static const ysp_enum_member yv_m_units[] = { { "px", YGFX_PX }, { "deg", YGFX_DEG } };
static const ysp_enum_member yv_m_dither[] = {
    { "none", YGFX_DITHER_NONE }, { "ordered", YGFX_DITHER_ORDERED }, { "noise", YGFX_DITHER_NOISE }
};
/* YGFX_OUT_8 is "bits8": a member's name cannot start with a digit. */
static const ysp_enum_member yv_m_output[] = {
    { "bits8", YGFX_OUT_8 }, { "mono_pp", YGFX_OUT_MONO_PP }, { "color_pp", YGFX_OUT_COLOR_PP }
};
static const ysp_enum_member yv_m_align[] = {
    { "center", YGFX_CENTER }, { "top_left", YGFX_TOP_LEFT }, { "top", YGFX_TOP }, { "top_right", YGFX_TOP_RIGHT },
    { "left", YGFX_LEFT }, { "right", YGFX_RIGHT }, { "bottom_left", YGFX_BOTTOM_LEFT }, { "bottom", YGFX_BOTTOM },
    { "bottom_right", YGFX_BOTTOM_RIGHT }
};
/* The parameter rows' sets: values as ygfx_enum_params() lists them. */
static const ysp_enum_member yv_m_shape[] = {
    { "rect", 0 }, { "circle", 1 }, { "annulus", 2 }, { "line", 3 }, { "polygon", 4 }, { "cross", 5 },
    { "rrect", 8 }, { "arc", 9 }, { "pie", 10 }, { "capsule", 11 }, { "ngon", 12 }, { "star", 13 },
    { "ellipse", 14 }, { "qbezier", 15 }, { "polyline", 16 }
};
static const ysp_enum_member yv_m_aperture[] = {
    { "rect", 0 }, { "circle", 1 }, { "annulus", 2 }, { "line", 3 }, { "polygon", 4 }, { "cross", 5 }, { "no_aperture", 6 }
};
static const ysp_enum_member yv_m_edge[] = { { "hard", 0 }, { "cosine", 1 }, { "gaussian", 2 } };
static const ysp_enum_member yv_m_dist[] = { { "uniform", 0 }, { "binary", 1 }, { "gaussian", 2 }, { "simplex", 3 } };
static const ysp_enum_member yv_m_stroke_align[] = { { "center", 0 }, { "inside", 1 }, { "outside", 2 } };
static const ysp_enum_member yv_m_join[] = { { "round", 0 }, { "miter", 1 }, { "bevel", 2 } };
static const ysp_enum_member yv_m_cap[] = { { "butt", 0 }, { "round", 1 }, { "square", 2 } };
static const ysp_enum_member yv_m_blend[] = { { "over", 0 }, { "add", 1 }, { "multiply", 2 } };
static const ysp_enum_member yv_m_tex_format[] = {
    { "r8", YGFX_R8 }, { "rg8", YGFX_RG8 }, { "rgba8", YGFX_RGBA8 }, { "r16f", YGFX_R16F },
    { "rgba16f", YGFX_RGBA16F }, { "r32f", YGFX_R32F }, { "rgba32f", YGFX_RGBA32F }, { "r16ui", YGFX_R16UI }
};
/* YV_K_* of ysp_vis_gfx.h */
static const ysp_enum_member yv_m_stim_kind[] = {
    { "shape", 1 }, { "grating", 2 }, { "gabor", 3 }, { "noise", 4 }, { "image", 5 }, { "dots", 6 },
    { "instances", 7 }, { "text", 8 }
};
static const ysp_enum_member yv_m_text_align[] = {
    { "start", YLAY_ALIGN_START }, { "end", YLAY_ALIGN_END }, { "center", YLAY_ALIGN_CENTER }
};
static const ysp_enum_member yv_m_text_dir[] = { { "auto", YLAY_DIR_AUTO }, { "ltr", YLAY_DIR_LTR }, { "rtl", YLAY_DIR_RTL } };

static const ysp_enum yv_e_units = YSP_ENUM_DEF("ysp.gfx", "Units", 0, yv_m_units,
    "The gfx's unit (desc.units): pixels, or degrees of visual angle (the option view).");
static const ysp_enum yv_e_dither = YSP_ENUM_DEF("ysp.gfx", "Dither", 0, yv_m_dither,
    "The output stage's dither (desc.dither).");
static const ysp_enum yv_e_output = YSP_ENUM_DEF("ysp.gfx", "Output", 0, yv_m_output,
    "The output stage's encoding (desc.output): 8 bits per channel, or VPixx M16 (mono_pp) and C48 (color_pp).");
static const ysp_enum yv_e_align = YSP_ENUM_DEF("ysp.gfx", "Align", 0, yv_m_align,
    "One of nine points of a box (ygfx_align): place (of the screen) and anchor (of the stimulus).");
static const ysp_enum yv_e_shape = YSP_ENUM_DEF("ysp.gfx", "Shape", 0, yv_m_shape,
    "A shape stimulus's SDF shape (the shape row of ygfx_enum_params()).");
static const ysp_enum yv_e_aperture = YSP_ENUM_DEF("ysp.gfx", "Aperture", 0, yv_m_aperture,
    "The aperture of a grating, noise or dot field; a dot field takes RECT (with a box), CIRCLE or NO_APERTURE.");
static const ysp_enum yv_e_edge = YSP_ENUM_DEF("ysp.gfx", "Edge", 0, yv_m_edge,
    "The edge profile of an aperture; edge_width is its width.");
static const ysp_enum yv_e_dist = YSP_ENUM_DEF("ysp.gfx", "Dist", 0, yv_m_dist, "The noise's distribution.");
static const ysp_enum yv_e_stroke_align = YSP_ENUM_DEF("ysp.gfx", "StrokeAlign", 0, yv_m_stroke_align,
    "Where a stroke's band lies about the boundary.");
static const ysp_enum yv_e_join = YSP_ENUM_DEF("ysp.gfx", "Join", 0, yv_m_join, "A stroke's corners.");
static const ysp_enum yv_e_cap = YSP_ENUM_DEF("ysp.gfx", "Cap", 0, yv_m_cap, "The ends of dashes, trims and open paths.");
static const ysp_enum yv_e_blend = YSP_ENUM_DEF("ysp.gfx", "Blend", 0, yv_m_blend,
    "How a shape's or a text's color meets the scene, in linear light.");
static const ysp_enum yv_e_tex_format = YSP_ENUM_DEF("ysp.gfx", "TextureFormat", 0, yv_m_tex_format,
    "A texture's texel format (ygfx_format).");
static const ysp_enum yv_e_stim_kind = YSP_ENUM_DEF("ysp.gfx", "StimKind", 0, yv_m_stim_kind,
    "A stimulus's kind: Stim.kind, and params(kind).");
static const ysp_enum yv_e_text_align = YSP_ENUM_DEF("ysp.gfx", "TextAlign", 0, yv_m_text_align,
    "A text's line alignment; start and end follow the direction.");
static const ysp_enum yv_e_text_dir = YSP_ENUM_DEF("ysp.gfx", "TextDir", 0, yv_m_text_dir,
    "A text's base direction; auto takes the first strong character's.");

/* ---- ysp.video ----------------------------------------------------------------- */

static const ysp_enum_member yv_m_light[] = { { "auto", YVID_LIGHT_AUTO }, { "codes", YVID_LIGHT_CODES }, { "eotf", YVID_LIGHT_EOTF } };
static const ysp_enum_member yv_m_chroma[] = { { "sited", YVID_CHROMA_SITED }, { "nearest", YVID_CHROMA_NEAREST } };
static const ysp_enum_member yv_m_vbackend[] = {
    { "auto", YVID_BACKEND_AUTO }, { "seq", YVID_BACKEND_SEQ }, { "plmpeg", YVID_BACKEND_PLMPEG }, { "mf", YVID_BACKEND_MF },
    { "avf", YVID_BACKEND_AVF }, { "ffmpeg", YVID_BACKEND_FFMPEG }
};
static const ysp_enum_member yv_m_hw[] = {
    { "auto", YVID_HW_AUTO }, { "off", YVID_HW_OFF }, { "dxva", YVID_HW_DXVA }, { "videotoolbox", YVID_HW_VIDEOTOOLBOX },
    { "vaapi", YVID_HW_VAAPI }
};
static const ysp_enum_member yv_m_vpath[] = {
    { "auto", YVID_PATH_AUTO }, { "upload", YVID_PATH_UPLOAD }, { "shared", YVID_PATH_SHARED }, { "gpu", YVID_PATH_GPU }
};
static const ysp_enum_member yv_m_frame_format[] = {
    { "r8", YVID_FMT_R8 }, { "rg8", YVID_FMT_RG8 }, { "rgba8", YVID_FMT_RGBA8 }, { "r16f", YVID_FMT_R16F },
    { "rgba16f", YVID_FMT_RGBA16F }, { "r32f", YVID_FMT_R32F }, { "rgba32f", YVID_FMT_RGBA32F }, { "r16", YVID_FMT_R16 },
    { "i420", YVID_FMT_I420 }, { "nv12", YVID_FMT_NV12 }, { "p010", YVID_FMT_P010 }
};
static const ysp_enum_member yv_m_codec[] = {
    { "seq", YVID_CODEC_SEQ }, { "mpeg1", YVID_CODEC_MPEG1 }, { "h264", YVID_CODEC_H264 }, { "hevc", YVID_CODEC_HEVC },
    { "custom", YVID_CODEC_CUSTOM }
};
static const ysp_enum_member yv_m_matrix[] = {
    { "rgb", YVID_MATRIX_RGB }, { "bt601", YVID_MATRIX_BT601 }, { "bt709", YVID_MATRIX_BT709 }, { "bt2020", YVID_MATRIX_BT2020 }
};
static const ysp_enum_member yv_m_range[] = { { "limited", YVID_RANGE_LIMITED }, { "full", YVID_RANGE_FULL } };
static const ysp_enum_member yv_m_transfer[] = {
    { "device", YVID_TRC_DEVICE }, { "bt1886", YVID_TRC_BT1886 }, { "srgb", YVID_TRC_SRGB }, { "linear", YVID_TRC_LINEAR },
    { "gamma22", YVID_TRC_GAMMA22 }
};
static const ysp_enum_member yv_m_primaries[] = {
    { "device", YVID_PRIM_DEVICE }, { "bt709", YVID_PRIM_BT709 }, { "bt601_525", YVID_PRIM_BT601_525 },
    { "bt601_625", YVID_PRIM_BT601_625 }, { "bt2020", YVID_PRIM_BT2020 }
};
static const ysp_enum_member yv_m_siting[] = { { "none", YVID_SITING_NONE }, { "left", YVID_SITING_LEFT }, { "center", YVID_SITING_CENTER } };
static const ysp_enum_member yv_m_compression[] = { { "raw", YVID_SEQ_RAW }, { "qoi", YVID_SEQ_QOI } };
static const ysp_enum_member yv_m_decision[] = { { "shown", YVID_SHOWN }, { "repeated", YVID_REPEATED }, { "dropped", YVID_DROPPED } };
static const ysp_enum_member yv_m_why[] = {
    { "due", YVID_WHY_DUE }, { "cadence", YVID_WHY_CADENCE }, { "display_late", YVID_WHY_DISPLAY_LATE },
    { "decode_late", YVID_WHY_DECODE_LATE }, { "drift", YVID_WHY_DRIFT }, { "seek", YVID_WHY_SEEK },
    { "loop", YVID_WHY_LOOP }, { "manual", YVID_WHY_MANUAL }
};
static const ysp_enum_member yv_m_frame_flag[] = {
    { "pending", YVID_F_PENDING }, { "late", YVID_F_LATE }, { "estimated", YVID_F_ESTIMATED },
    { "below_tier", YVID_F_BELOW_TIER }, { "audio_clock", YVID_F_AUDIO_CLOCK }, { "ts_mismatch", YVID_F_TS_MISMATCH },
    { "hash_mismatch", YVID_F_HASH_MISMATCH }, { "not_shown", YVID_F_NOT_SHOWN }
};
static const ysp_enum_member yv_m_record_kind[] = {
    { "frame", YVID_EV_FRAME }, { "drop", YVID_EV_DROP }, { "open", YVID_EV_OPEN }, { "play", YVID_EV_PLAY },
    { "pause", YVID_EV_PAUSE }, { "seek", YVID_EV_SEEK }, { "loop", YVID_EV_LOOP }, { "end", YVID_EV_END },
    { "clock", YVID_EV_CLOCK }, { "decode", YVID_EV_DECODE }, { "sound", YVID_EV_SOUND }, { "rate", YVID_EV_RATE }
};
static const ysp_enum_member yv_m_sound_action[] = { { "start", 1 }, { "stop", 2 } };

static const ysp_enum yv_e_light = YSP_ENUM_DEF("ysp.video", "Light", 0, yv_m_light,
    "What a movie's values are (desc.light): codes as device values, or linear light through the calibration.");
static const ysp_enum yv_e_chroma = YSP_ENUM_DEF("ysp.video", "Chroma", 0, yv_m_chroma,
    "How 4:2:0 chroma is sampled (desc.chroma).");
static const ysp_enum yv_e_vbackend = YSP_ENUM_DEF("ysp.video", "Backend", 0, yv_m_vbackend,
    "The decoder (yvid_backend): from the file (auto), a frame sequence, pl_mpeg, Media Foundation, AVFoundation, FFmpeg.");
static const ysp_enum yv_e_hw = YSP_ENUM_DEF("ysp.video", "HwDecode", 0, yv_m_hw,
    "The MP4 decoder (desc.hw_decode): the platform's hardware decoder or its software one.");
static const ysp_enum yv_e_vpath = YSP_ENUM_DEF("ysp.video", "Path", YSP_ENUM_ARRAY, yv_m_vpath,
    "How a frame reaches the GPU (yvid_path): info['path'] and Record.path.");
static const ysp_enum yv_e_frame_format = YSP_ENUM_DEF("ysp.video", "FrameFormat", 0, yv_m_frame_format,
    "A movie frame's format (YVID_FMT_*): SeqWriter(format=), info['format'].");
static const ysp_enum yv_e_codec = YSP_ENUM_DEF("ysp.video", "Codec", 0, yv_m_codec, "A movie's codec (YVID_CODEC_*).");
static const ysp_enum yv_e_matrix = YSP_ENUM_DEF("ysp.video", "Matrix", 0, yv_m_matrix, "The YCbCr matrix (YVID_MATRIX_*).");
static const ysp_enum yv_e_range = YSP_ENUM_DEF("ysp.video", "Range", 0, yv_m_range, "The code range (YVID_RANGE_*).");
static const ysp_enum yv_e_transfer = YSP_ENUM_DEF("ysp.video", "Transfer", 0, yv_m_transfer,
    "The transfer function (YVID_TRC_*).");
static const ysp_enum yv_e_primaries = YSP_ENUM_DEF("ysp.video", "Primaries", 0, yv_m_primaries,
    "The color primaries (YVID_PRIM_*).");
static const ysp_enum yv_e_siting = YSP_ENUM_DEF("ysp.video", "Siting", 0, yv_m_siting, "The chroma siting (YVID_SITING_*).");
static const ysp_enum yv_e_compression = YSP_ENUM_DEF("ysp.video", "Compression", 0, yv_m_compression,
    "A frame sequence's frames: raw, or QOI (rgba8 only).");
static const ysp_enum yv_e_decision = YSP_ENUM_DEF("ysp.video", "Decision", YSP_ENUM_ARRAY, yv_m_decision,
    "What a display frame did with the movie (yvid_decision): Record.decision.");
static const ysp_enum yv_e_why = YSP_ENUM_DEF("ysp.video", "Why", YSP_ENUM_ARRAY, yv_m_why,
    "The reason for a decision (yvid_why): Record.why.");
static const ysp_enum yv_e_frame_flag = YSP_ENUM_DEF("ysp.video", "FrameFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yv_m_frame_flag,
    "A movie record's flags (YVID_F_*): Record.flags.");
static const ysp_enum yv_e_record_kind = YSP_ENUM_DEF("ysp.video", "RecordKind", 0, yv_m_record_kind,
    "A movie record's kind (YVID_EV_*): events()' and result()'s 'kind'.");
static const ysp_enum yv_e_sound_action = YSP_ENUM_DEF("ysp.video", "SoundAction", 0, yv_m_sound_action,
    "A SOUND record's action: the soundtrack started or stopped.");

/* Every set of ysp-vis, in the order the classes are made. Python imports
 * the sets of other owners (ysp.input, ysp.color) and makes its own. */
static const ysp_enum* const yv_enums[] = {
    &yv_e_backend, &yv_e_settle, &yv_e_foreground, &yv_e_window_thread, &yv_e_corner, &yv_e_phase, &yv_e_path,
    &yv_e_flip_flag, &yv_e_code_risk, &yv_e_abort, &yv_e_timing, &yv_e_settle_result, &yv_e_settle_source,
    &yv_e_settle_condition, &yv_e_foreground_result, &yv_e_sync_rule,
    &yv_e_units, &yv_e_dither, &yv_e_output, &yv_e_align, &yv_e_shape, &yv_e_aperture, &yv_e_edge,
    &yv_e_dist, &yv_e_stroke_align, &yv_e_join, &yv_e_cap, &yv_e_blend, &yv_e_tex_format, &yv_e_stim_kind,
    &yv_e_text_align, &yv_e_text_dir,
    &yv_e_light, &yv_e_chroma, &yv_e_vbackend, &yv_e_hw, &yv_e_vpath, &yv_e_frame_format, &yv_e_codec, &yv_e_matrix,
    &yv_e_range, &yv_e_transfer, &yv_e_primaries, &yv_e_siting, &yv_e_compression, &yv_e_decision, &yv_e_why,
    &yv_e_frame_flag, &yv_e_record_kind, &yv_e_sound_action,
    &ysp_input_kind, &ysp_input_event_type, &ysp_input_event_flag, &ysp_input_tier, &ysp_color_space, &ysp_color_cones
};
#define YV_N_ENUMS ((int)(sizeof yv_enums / sizeof yv_enums[0]))

/* The set of each row of ygfx_enum_params(); NULL for a bool or a count. */
static const ysp_enum* yv_row_enum(int row) {
    switch (row) {
    case YGFX_E_PLACE: case YGFX_E_ANCHOR: return &yv_e_align;
    case YGFX_E_SHAPE: return &yv_e_shape;
    case YGFX_E_APERTURE: case YGFX_E_DOTS_APERTURE: return &yv_e_aperture;
    case YGFX_E_EDGE: return &yv_e_edge;
    case YGFX_E_DIST: return &yv_e_dist;
    case YGFX_E_STROKE_ALIGN: return &yv_e_stroke_align;
    case YGFX_E_JOIN: return &yv_e_join;
    case YGFX_E_CAP: return &yv_e_cap;
    case YGFX_E_BLEND: return &yv_e_blend;
    default: return NULL;
    }
}

/* 0, or -1 with the difference in err: each row set against its row's
 * "name=value" list (the names it leaves out are the binding's choice), and
 * every row with a list has a set; the color spaces against ysp/color.h. A
 * dot field's aperture row takes part of Aperture: one class for one
 * parameter name, and ygfx_enum_set() refuses the rest. */
static int yv_enums_check(char* err, size_t cap) {
    /* left out: the mask texture and compounds are not bound, and a shape
     * stimulus has a shape */
    static const char* const unbound[] = { "mask_tex", "compound", "no_aperture", NULL };
    const ygfx_param* t;
    int n, row, i;
    t = ygfx_enum_params(&n);
    for (row = 0; row < n; row++) {
        const ysp_enum* e = yv_row_enum(row);
        const char* p = t[row].values;
        int seen = 0;
        if (!p) {
            if (e) { snprintf(err, cap, "ysp_vis_enums.h: row %s has no names in ysp/gfx.h", t[row].name); return -1; }
            continue;
        }
        if (!e) { snprintf(err, cap, "ysp_vis_enums.h: row %s has no set", t[row].name); return -1; }
        while (*p) {
            char nm[40];
            const char* eq = strchr(p, '=');
            size_t len = eq ? (size_t)(eq - p) : 0;
            int v, mine = -1, skip = 0;
            if (!eq || len >= sizeof nm) { snprintf(err, cap, "ysp_vis_enums.h: row %s: bad list", t[row].name); return -1; }
            memcpy(nm, p, len);
            nm[len] = '\0';
            v = atoi(eq + 1);
            for (i = 0; unbound[i]; i++)
                if (!strcmp(nm, unbound[i]) && (i < 2 || row == YGFX_E_SHAPE)) skip = 1;
            if (!skip) {
                if (ysp_enum_value(e, nm, &mine) < 0 || mine != v) {
                    snprintf(err, cap, "ysp_vis_enums.h: row %s: '%s' = %d in ysp/gfx.h, not in %s", t[row].name, nm, v, e->cls);
                    return -1;
                }
                seen++;
            }
            p = strchr(eq, ',');
            p = p ? p + 1 : eq + strlen(eq);
        }
        if (row == YGFX_E_DOTS_APERTURE ? seen > e->n : seen != e->n) { snprintf(err, cap, "ysp_vis_enums.h: %s has %d names, row %s %d", e->cls, e->n, t[row].name, seen); return -1; }
    }
    return ysp_color_enums_check(err, cap);
}

#endif /* YSP_VIS_ENUMS_H */
