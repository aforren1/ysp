/* ysp_audio_bind.h - the enum tables that ysp.audio (Python, ysp_audio_ext.c)
 * and ysp_audio (MEX, bindings/mex/ysp_audio.c) share (bindings/share/ysp_enum.h)
 *
 * Not a library header: include it after ysp/audio.h and with bindings/share/
 * on the include path. Python makes its classes from these tables and MEX
 * takes and gives the same names, so the two cannot spell a value
 * differently (docs/bindings.md, "One way: enums").
 *
 * The classes are ysp.audio's own. Tier is not ysp.input's Tier: yau_tier
 * has WEB (a browser's estimate), which yin_tier lacks, and an owner's
 * class must hold every member of a user's table. No other module takes or
 * gives these sets: ysp-vis reaches an Audio through ysp_audio_api.h and
 * passes no enum value across.
 *
 * The names are the C names' suffixes in lower case, except Tier's, which
 * take ysp.input's spelling ("t1", "sim"), so a log reads the same. No set
 * here is in a numeric array, so none has YSP_ENUM_ARRAY: MEX has no
 * 'constants'. Backend leaves out YAU_BACKEND_CUSTOM: it needs a C device
 * table, which neither binding can give.
 */
#ifndef YSP_AUDIO_BIND_H
#define YSP_AUDIO_BIND_H

#include "ysp_enum.h"

static const ysp_enum_member yab_m_backend[] = {
    { "auto", YAU_BACKEND_AUTO }, { "wasapi", YAU_BACKEND_WASAPI }, { "coreaudio", YAU_BACKEND_COREAUDIO },
    { "alsa", YAU_BACKEND_ALSA }, { "pulse", YAU_BACKEND_PULSE },   { "web", YAU_BACKEND_WEB },
    { "null", YAU_BACKEND_NULL }
};
static const ysp_enum_member yab_m_sample[] = { { "f32", YAU_F32 }, { "s16", YAU_S16 }, { "s24", YAU_S24 } };
static const ysp_enum_member yab_m_dist[] = { { "gauss", YAU_GAUSS }, { "uniform", YAU_UNIFORM } };
static const ysp_enum_member yab_m_tier[] = { { "unknown", YAU_TIER_UNKNOWN }, { "t1", YAU_TIER_1 },
                                              { "t2", YAU_TIER_2 },           { "t3", YAU_TIER_3 },
                                              { "sim", YAU_TIER_SIM },        { "web", YAU_TIER_WEB } };
static const ysp_enum_member yab_m_onset_flag[] = {
    { "pending", YAU_ONSET_PENDING }, { "late", YAU_ONSET_LATE },
    { "canceled", YAU_ONSET_CANCELED }, { "stopped", YAU_ONSET_STOPPED },
    { "xrun", YAU_ONSET_XRUN },       { "clipped", YAU_ONSET_CLIPPED },
    { "unconfirmed", YAU_ONSET_UNCONFIRMED }, { "below_tier", YAU_ONSET_BELOW_TIER },
    { "lost", YAU_ONSET_LOST },       { "gap", YAU_ONSET_GAP }
};
static const ysp_enum_member yab_m_pos_source[] = { { "callback", YAU_POS_CALLBACK }, { "device", YAU_POS_DEVICE } };
static const ysp_enum_member yab_m_stream_state[] = { { "idle", YAU_STREAM_IDLE },       { "queued", YAU_STREAM_QUEUED },
                                                      { "waiting", YAU_STREAM_WAITING }, { "playing", YAU_STREAM_PLAYING },
                                                      { "ended", YAU_STREAM_ENDED } };
static const ysp_enum_member yab_m_wav_format[] = { { "s16", YAU_WAV_S16 }, { "s24", YAU_WAV_S24 },
                                                    { "s24_32", YAU_WAV_S24_32 }, { "f32", YAU_WAV_F32 } };

#define YAB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.audio", cls, kind, m, doc)
static const ysp_enum yab_e_backend =
    YAB_E("Backend", 0, yab_m_backend,
          "The audio API (yau_backend): AUTO picks the platform's own; NULL is miniaudio's null device, for tests.");
static const ysp_enum yab_e_sample =
    YAB_E("Sample", 0, yab_m_sample, "The device's sample format (yau_sample); the binding's samples are float32.");
static const ysp_enum yab_e_dist = YAB_E("Dist", 0, yab_m_dist, "The distribution of noise() (YAU_GAUSS, YAU_UNIFORM).");
static const ysp_enum yab_e_tier =
    YAB_E("Tier", 0, yab_m_tier,
          "The timing tier of an onset or a capture time (yau_tier): T1 an OS observation of the frame at the output, "
          "T2 a fit time confirmed played, T3 unconfirmed, SIM no hardware, WEB a browser's estimate. Not ysp.input.Tier, "
          "which has no WEB.");
static const ysp_enum yab_e_onset_flag =
    YAB_E("OnsetFlag", YSP_ENUM_FLAG, yab_m_onset_flag, "The bits of Onset.flags (YAU_ONSET_*).");
static const ysp_enum yab_e_pos_source =
    YAB_E("PosSource", 0, yab_m_pos_source,
          "What the device-clock fit reads (YAU_POS_*): callback entry times, or the OS's position reports.");
static const ysp_enum yab_e_stream_state =
    YAB_E("StreamState", 0, yab_m_stream_state, "A stream's state (YAU_STREAM_*): reset() an ENDED one before its next play.");
static const ysp_enum yab_e_wav_format = YAB_E("WavFormat", 0, yab_m_wav_format, "A WAV file's sample format (YAU_WAV_*).");

/* The order of the Python module's classes. */
static const ysp_enum* const yab_sets[] = { &yab_e_backend,    &yab_e_sample,       &yab_e_dist,
                                            &yab_e_tier,       &yab_e_onset_flag,   &yab_e_pos_source,
                                            &yab_e_stream_state, &yab_e_wav_format };
#define YAB_N_SETS ((int)(sizeof yab_sets / sizeof yab_sets[0]))
enum { YAB_BACKEND, YAB_SAMPLE, YAB_DIST, YAB_TIER, YAB_ONSET_FLAG, YAB_POS_SOURCE, YAB_STREAM_STATE, YAB_WAV_FORMAT };

#endif /* YSP_AUDIO_BIND_H */
