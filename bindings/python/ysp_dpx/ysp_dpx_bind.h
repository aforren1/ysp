/* ysp_dpx_bind.h - binding-internal code that ysp.dpx (Python,
 * ysp_dpx_ext.c) and ysp_dpx (MEX, bindings/mex/ysp_dpx.c) share.
 * Not a library header: include it once, after ysp/dpx.h with its
 * implementation and after tests/adapt/dpx_fake.h. Every function is static.
 *
 *   - ydb_mutex, ydb_cond: a lock and a condition variable (Win32, pthreads).
 *   - ydb_queue: the instance's sink. The reader thread pushes each event
 *     into a bounded ring and wakes waiters; it never waits for the consumer
 *     and never touches an interpreter. A full ring drops the new event and
 *     counts it. It is ysp_device_bind.h's queue: that file also holds
 *     ysp/device.h's simulated board, which needs ysp/device.h.
 *   - ydb_enums: every closed set of values (programs, video modes, Pixel
 *     Mode, features, models, record kinds, ...), as lower-case names and C
 *     values. Python builds its enum classes from it and MEX matches and
 *     returns the names, so the two cannot spell a value differently.
 *   - the simulated system: tests/adapt/dpx_fake.h (a DATAPixx3 with a
 *     PROPixx and a TRACKPixx, on a device clock with drift) in a ydpx_lib
 *     of its own, on the real clock. The fake is not thread-safe: the
 *     header calls it under its libdpx lock, so every host-side change
 *     takes that lock too (ydb_sim_lock).
 */
#ifndef YSP_DPX_BIND_H
#define YSP_DPX_BIND_H

#ifndef YDPXFAKE_H
#error "include tests/adapt/dpx_fake.h before ysp_dpx_bind.h"
#endif

#include "ysp_enum.h"
#include "ysp_input_enums.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <pthread.h>
    #include <time.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#define YDB_FN static __attribute__((unused))
#else
#define YDB_FN static
#endif

/* ---- lock and condition variable ------------------------------------------ */

#if defined(_WIN32)
typedef CRITICAL_SECTION   ydb_mutex;
typedef CONDITION_VARIABLE ydb_cond;
YDB_FN void ydb_sync_init(ydb_mutex* m, ydb_cond* c) {
    InitializeCriticalSection(m);
    if (c) InitializeConditionVariable(c);
}
YDB_FN void ydb_sync_free(ydb_mutex* m, ydb_cond* c) { (void)c; DeleteCriticalSection(m); }
YDB_FN void ydb_lock(ydb_mutex* m)     { EnterCriticalSection(m); }
YDB_FN void ydb_unlock(ydb_mutex* m)   { LeaveCriticalSection(m); }
YDB_FN void ydb_broadcast(ydb_cond* c) { WakeAllConditionVariable(c); }
/* Whole ms, rounded up, so a short wait never spins; a broadcast ends it. */
YDB_FN void ydb_cond_wait(ydb_cond* c, ydb_mutex* m, int64_t ns) {
    (void)SleepConditionVariableCS(c, m, (DWORD)((ns + 999999) / 1000000));
}
#else
typedef pthread_mutex_t ydb_mutex;
typedef pthread_cond_t  ydb_cond;
YDB_FN void ydb_sync_init(ydb_mutex* m, ydb_cond* c) {
    pthread_mutex_init(m, NULL);
    if (c) {
        pthread_condattr_t at;
        pthread_condattr_init(&at);
#if !defined(__APPLE__)
        /* a wall-clock step must not stretch a wait */
        pthread_condattr_setclock(&at, CLOCK_MONOTONIC);
#endif
        pthread_cond_init(c, &at);
        pthread_condattr_destroy(&at);
    }
}
YDB_FN void ydb_sync_free(ydb_mutex* m, ydb_cond* c) {
    if (c) pthread_cond_destroy(c);
    pthread_mutex_destroy(m);
}
YDB_FN void ydb_lock(ydb_mutex* m)     { pthread_mutex_lock(m); }
YDB_FN void ydb_unlock(ydb_mutex* m)   { pthread_mutex_unlock(m); }
YDB_FN void ydb_broadcast(ydb_cond* c) { pthread_cond_broadcast(c); }
YDB_FN void ydb_cond_wait(ydb_cond* c, ydb_mutex* m, int64_t ns) {
    struct timespec ts;
#if defined(__APPLE__)
    ts.tv_sec = (time_t)(ns / 1000000000);
    ts.tv_nsec = (long)(ns % 1000000000);
    (void)pthread_cond_timedwait_relative_np(c, m, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ts.tv_sec += (time_t)(ns / 1000000000);
    ts.tv_nsec += (long)(ns % 1000000000);
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    (void)pthread_cond_timedwait(c, m, &ts);
#endif
}
#endif

/* ---- the event queue (the instance's sink) ---------------------------------- */

typedef struct ydb_queue {
    ydb_mutex  lock;
    ydb_cond   cond;          /* an event arrived, or the instance closed     */
    yin_event* ev;            /* cap slots, allocated at init                 */
    uint32_t   cap;
    /* head and tail only grow; head - tail is the fill. The reader writes
     * slot head % cap; a consumer copies [tail, head) without the lock,
     * because the reader does not touch those slots until tail moves. */
    uint64_t   head, tail;
    uint64_t   events;        /* pushed or dropped                            */
    uint64_t   dropped;       /* lost to a full ring                          */
    uint64_t   max_used;
    int        closed;
    int        busy;          /* a consumer is copying                        */
} ydb_queue;

YDB_FN int ydb_queue_init(ydb_queue* q, uint32_t cap) {
    memset(q, 0, sizeof *q);
    q->ev = (yin_event*)calloc(cap, sizeof(yin_event));
    if (!q->ev) return -1;
    q->cap = cap;
    ydb_sync_init(&q->lock, &q->cond);
    return 0;
}

/* After the instance closed and no consumer is inside. */
YDB_FN void ydb_queue_free(ydb_queue* q) {
    if (!q->ev) return;
    ydb_sync_free(&q->lock, &q->cond);
    free(q->ev);
    q->ev = NULL;
}

/* The sink: the reader thread, for each event. One lock, no allocation. */
YDB_FN void ydb_sink(void* ctx, const yin_event* e) {
    ydb_queue* q = (ydb_queue*)ctx;
    ydb_lock(&q->lock);
    q->events++;
    if (q->head - q->tail < q->cap) {
        q->ev[q->head % q->cap] = *e;
        q->head++;
        if (q->head - q->tail > q->max_used) q->max_used = q->head - q->tail;
    } else {
        q->dropped++;
    }
    ydb_unlock(&q->lock);
    ydb_broadcast(&q->cond);
}

YDB_FN void ydb_queue_close(ydb_queue* q) {
    if (!q->ev) return;
    ydb_lock(&q->lock);
    q->closed = 1;
    ydb_unlock(&q->lock);
    ydb_broadcast(&q->cond);
}

/* Wait at most ns for an event or the close. Returns the fill; *closed
 * whether the instance closed. The caller slices a long wait to look at
 * its interpreter. */
YDB_FN uint64_t ydb_queue_wait(ydb_queue* q, int64_t ns, int* closed) {
    uint64_t n;
    int64_t end = yrt_now_ns() + ns;
    ydb_lock(&q->lock);
    for (;;) {
        int64_t now;
        n = q->head - q->tail;
        if (n || q->closed) break;
        now = yrt_now_ns();
        if (now >= end) break;
        ydb_cond_wait(&q->cond, &q->lock, end - now < YRT_MS(50) ? end - now : YRT_MS(50));
    }
    if (closed) *closed = q->closed;
    ydb_unlock(&q->lock);
    return n;
}

/* Claim [tail, tail + n) for copying: at most max (0: all). -1 when another
 * consumer is copying. */
YDB_FN int ydb_queue_claim(ydb_queue* q, uint64_t max, uint64_t* tail, uint64_t* n) {
    ydb_lock(&q->lock);
    if (q->busy) { ydb_unlock(&q->lock); return -1; }
    q->busy = 1;
    *tail = q->tail;
    *n = q->head - q->tail;
    if (max > 0 && *n > max) *n = max;
    ydb_unlock(&q->lock);
    return 0;
}

/* End a claim; took events leave the ring (0 keeps them for the next call). */
YDB_FN void ydb_queue_release(ydb_queue* q, uint64_t took) {
    ydb_lock(&q->lock);
    q->tail += took;
    q->busy = 0;
    ydb_unlock(&q->lock);
}

YDB_FN const yin_event* ydb_queue_at(const ydb_queue* q, uint64_t i) { return &q->ev[i % q->cap]; }

YDB_FN uint64_t ydb_queue_clear(ydb_queue* q) {
    uint64_t n = 0;
    ydb_lock(&q->lock);
    if (!q->busy) { n = q->head - q->tail; q->tail = q->head; }
    ydb_unlock(&q->lock);
    return n;
}

YDB_FN uint64_t ydb_queue_pending(ydb_queue* q) {
    uint64_t n;
    ydb_lock(&q->lock);
    n = q->head - q->tail;
    ydb_unlock(&q->lock);
    return n;
}

/* ---- enums ------------------------------------------------------------------ */

/* Every closed set of values the bindings take or give, in one table both
 * read (bindings/share/ysp_enum.h; docs/bindings.md, "One way: enums").
 * Python makes an enum class per entry, named cls, with the upper-case names
 * as members; MEX takes and gives the names as written here. ysp.rigfile
 * imports PixelMode and Model, so a rig profile's dpx part passes straight
 * to Dpx.pixel_mode() and compares with identity()['model']. Kind and Tier
 * are ysp.input's (bindings/share/ysp_input_enums.h). */

static const ysp_enum_member ydb_m_err[] = {
    { "ok", YDPX_OK }, { "arg", YDPX_ERR_ARG }, { "nolib", YDPX_ERR_NOLIB }, { "symbol", YDPX_ERR_SYMBOL },
    { "state", YDPX_ERR_STATE }, { "dpx", YDPX_ERR_DPX }, { "unsupported", YDPX_ERR_UNSUPPORTED },
    { "readback", YDPX_ERR_READBACK }
};
static const ysp_enum_member ydb_m_state[] = {
    { "closed", YDPX_CLOSED }, { "opening", YDPX_OPENING }, { "running", YDPX_RUNNING }, { "lost", YDPX_LOST },
    { "failed", YDPX_FAILED }
};
static const ysp_enum_member ydb_m_why[] = {
    { "start", YDPX_WHY_START }, { "identified", YDPX_WHY_IDENTIFIED }, { "disconnected", YDPX_WHY_DISCONNECTED },
    { "silent", YDPX_WHY_SILENT }, { "wrong_device", YDPX_WHY_WRONG_DEVICE }, { "stop", YDPX_WHY_STOP }
};
/* the device's record kinds and the fit's (ysp/rt.h): no value is in both */
static const ysp_enum_member ydb_m_rec[] = {
    { "state", YDPX_REC_STATE }, { "gap", YDPX_REC_GAP }, { "text", YDPX_REC_TEXT }, { "out", YDPX_REC_OUT },
    { "loss", YRT_KIND_LOSS }, { "clock", YRT_KIND_CLOCK }, { "fit", YRT_KIND_FIT },
    { "ident", YDPX_REC_IDENT }, { "config", YDPX_REC_CONFIG }, { "mark", YDPX_REC_MARK }
};
static const ysp_enum_member ydb_m_out[] = {
    { "device_timed", YDPX_OUT_DEVICE_TIMED }, { "failed", YDPX_OUT_FAILED }, { "flip", YDPX_OUT_FLIP },
    { "replaced", YDPX_OUT_REPLACED }, { "pulse", YDPX_OUT_PULSE }, { "vsync", YDPX_OUT_VSYNC }
};
static const ysp_enum_member ydb_m_model[] = {
    { "datapixx", YDPX_MODEL_DATAPIXX }, { "datapixx2", YDPX_MODEL_DATAPIXX2 }, { "datapixx3", YDPX_MODEL_DATAPIXX3 },
    { "viewpixx", YDPX_MODEL_VIEWPIXX }, { "propixx_ctrl", YDPX_MODEL_PROPIXX_CTRL }, { "propixx", YDPX_MODEL_PROPIXX },
    { "trackpixx", YDPX_MODEL_TRACKPIXX }, { "iohub", YDPX_MODEL_IOHUB }
};
static const ysp_enum_member ydb_m_has[] = { { "propixx", YDPX_HAS_PROPIXX }, { "trackpixx", YDPX_HAS_TRACKPIXX } };
/* the order of caps() and of the hosts' feature lists */
static const ysp_enum_member ydb_m_feat[] = {
    { "pixel", YDPX_FEAT_PIXEL }, { "pixel_gb", YDPX_FEAT_PIXEL_GB }, { "pixel_b", YDPX_FEAT_PIXEL_B },
    { "psync", YDPX_FEAT_PSYNC }, { "video", YDPX_FEAT_VIDEO }, { "seq", YDPX_FEAT_SEQ },
    { "serial", YDPX_FEAT_SERIAL }, { "din_log", YDPX_FEAT_DIN_LOG }, { "dout_sched", YDPX_FEAT_DOUT_SCHED }
};
static const ysp_enum_member ydb_m_cap[] = { { "no", YDPX_CAP_NO }, { "yes", YDPX_CAP_YES }, { "try", YDPX_CAP_TRY } };
static const ysp_enum_member ydb_m_pixel[] = {
    { "off", YDPX_PIXEL_OFF }, { "rgb", YDPX_PIXEL_RGB }, { "gb", YDPX_PIXEL_GB }, { "b", YDPX_PIXEL_B }
};
static const ysp_enum_member ydb_m_vid[] = {
    { "c24", YDPX_VID_C24 }, { "l48", YDPX_VID_L48 }, { "m16", YDPX_VID_M16 }, { "c48", YDPX_VID_C48 },
    { "l48d", YDPX_VID_L48D }, { "m16d", YDPX_VID_M16D }, { "c36d", YDPX_VID_C36D }, { "rb24", YDPX_VID_RB24 },
    { "rb3d", YDPX_VID_RB3D }, { "m16g", YDPX_VID_M16G }
};
static const ysp_enum_member ydb_m_seq[] = {
    { "rgb", YDPX_SEQ_RGB }, { "rb3d", YDPX_SEQ_RB3D }, { "quad4x", YDPX_SEQ_QUAD4X },
    { "rgb240", YDPX_SEQ_RGB240 }, { "rgb180", YDPX_SEQ_RGB180 }, { "quad12x", YDPX_SEQ_QUAD12X },
    { "rgb_cal_hbd", YDPX_SEQ_RGB_CAL_HBD }, { "grey3x", YDPX_SEQ_GREY3X }, { "grey720", YDPX_SEQ_GREY720 },
    { "rgb2", YDPX_SEQ_RGB2 }, { "custom", YDPX_SEQ_CUSTOM }
};
static const ysp_enum_member ydb_m_cfg[] = {
    { "pixel", YDPX_CFG_PIXEL }, { "psync", YDPX_CFG_PSYNC }, { "din_drive", YDPX_CFG_DRIVE },
    { "vid_mode", YDPX_CFG_VID }, { "vid_clut", YDPX_CFG_CLUT }, { "seq", YDPX_CFG_SEQ }, { "orient", YDPX_CFG_ORIENT }
};
static const ysp_enum_member ydb_m_ch[] = { { "rgb", YDPX_CH_RGB }, { "r", YDPX_CH_R }, { "g", YDPX_CH_G }, { "b", YDPX_CH_B } };
static const ysp_enum_member ydb_m_view[] = { { "both", YDPX_VIEW_BOTH }, { "left", YDPX_VIEW_LEFT }, { "right", YDPX_VIEW_RIGHT } };
static const ysp_enum_member ydb_m_sf[] = {
    { "equal_slots", YDPX_SF_EQUAL_SLOTS }, { "doc_120hz", YDPX_SF_DOC_120HZ }, { "flip_x", YDPX_SF_FLIP_X },
    { "flip_y", YDPX_SF_FLIP_Y }, { "partial", YDPX_SF_PARTIAL }
};

enum {
    YDB_ERROR_CODE, YDB_STATE, YDB_WHY, YDB_RECORD_KIND, YDB_OUT_FLAG, YDB_MODEL, YDB_HAS, YDB_FEATURE, YDB_CAP,
    YDB_PIXEL_MODE, YDB_VID_MODE, YDB_SEQ, YDB_CONFIG, YDB_CHANNEL, YDB_VIEW, YDB_SUBFRAME_FLAG,
    YDB_KIND, YDB_EVENT_TYPE, YDB_EVENT_FLAG, YDB_TIER, YDB_N_ENUMS
};

#define YDB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.dpx", cls, kind, m, doc)
static const ysp_enum ydb_e_err = YDB_E("ErrorCode", 0, ydb_m_err, "A result code: Error.args[1], a config record's result.");
static const ysp_enum ydb_e_state = YDB_E("State", 0, ydb_m_state, "The instance's state.");
static const ysp_enum ydb_e_why = YDB_E("Why", 0, ydb_m_why, "Why a state record's state changed.");
static const ysp_enum ydb_e_rec = YDB_E("RecordKind", 0, ydb_m_rec, "A record's kind (records()).");
static const ysp_enum ydb_e_out = YDB_E("OutFlag", YSP_ENUM_FLAG, ydb_m_out, "An out or mark record's flags.");
static const ysp_enum ydb_e_model = YDB_E("Model", 0, ydb_m_model, "A VPixx device model (identity()['model']).");
static const ysp_enum ydb_e_has = YDB_E("Has", YSP_ENUM_FLAG, ydb_m_has, "The devices behind the I/O device (identity()['has']).");
static const ysp_enum ydb_e_feat = YDB_E("Feature", YSP_ENUM_FLAG, ydb_m_feat, "A feature group: cap(), caps(), lib_info()['missing'].");
static const ysp_enum ydb_e_cap = YDB_E("Cap", 0, ydb_m_cap, "cap()'s answer: YES, NO, or TRY (the read back decides).");
static const ysp_enum ydb_e_pixel = YDB_E("PixelMode", 0, ydb_m_pixel, "Which video lines drive DOUT (pixel_mode()).");
static const ysp_enum ydb_e_vid = YDB_E("VidMode", 0, ydb_m_vid, "A video mode (vid_mode(), video()['mode']).");
static const ysp_enum ydb_e_seq = YDB_E("Seq", 0, ydb_m_seq, "A PROPixx sequencer program (seq_set(), subframes()).");
static const ysp_enum ydb_e_cfg = YDB_E("Config", 0, ydb_m_cfg, "What a config record set.");
static const ysp_enum ydb_e_ch = YDB_E("Channel", 0, ydb_m_ch, "A sub-frame's channel.");
static const ysp_enum ydb_e_view = YDB_E("View", 0, ydb_m_view, "A sub-frame's view.");
static const ysp_enum ydb_e_sf = YDB_E("SubframeFlag", YSP_ENUM_FLAG, ydb_m_sf, "A sub-frame layout's flags (subframes()['flags']).");
#undef YDB_E

static const ysp_enum* const ydb_enums[YDB_N_ENUMS] = {
    &ydb_e_err, &ydb_e_state, &ydb_e_why, &ydb_e_rec, &ydb_e_out, &ydb_e_model, &ydb_e_has, &ydb_e_feat, &ydb_e_cap,
    &ydb_e_pixel, &ydb_e_vid, &ydb_e_seq, &ydb_e_cfg, &ydb_e_ch, &ydb_e_view, &ydb_e_sf,
    &ysp_input_kind, &ysp_input_event_type, &ysp_input_event_flag, &ysp_input_tier
};

/* The round-trip kinds of ydpx_stats.rt: dict keys and struct fields, not
 * values a caller passes. */
static const char* const ydb_rt_kind_names[YDPX_RT_KINDS] = { "update", "write", "vsync", "read", "ram", "other" };

/* A record's kind in the table: a device record or the fit's; else -1. */
YDB_FN int ydb_rec_kind(uint16_t source, uint16_t kind) {
    if (source == YRT_SRC_DEVICE && kind != YRT_KIND_LOSS && kind != YRT_KIND_CLOCK && kind != YRT_KIND_FIT &&
        ysp_enum_name(&ydb_e_rec, kind))
        return kind;
    if (source == YRT_SRC_RT && (kind == YRT_KIND_LOSS || kind == YRT_KIND_CLOCK || kind == YRT_KIND_FIT)) return kind;
    return -1;
}

/* ---- the binding's libdpx --------------------------------------------------- */

/* Whether a libdpx is already in the process before this module loads one
 * (pypixxlib, a Psychtoolbox MEX): that copy has its own global state and
 * its own selection, which this module's lock does not cover. Probed
 * without loading anything. */
YDB_FN int ydb_libdpx_loaded(const char* path) {
#if defined(_WIN32)
    if (path && path[0]) return GetModuleHandleA(path) != NULL;
    return GetModuleHandleA("libdpx.dll") != NULL;
#else
    static const char* const names[] = {
#if defined(__APPLE__)
        "libdpx.dylib",
#else
        "libdpx.so", "/usr/local/share/VPixx Software Tools/Software Tools/libdpx/lib/libdpx.so",
#endif
        NULL };
    int i;
    void* h;
    if (path && path[0]) {
        h = dlopen(path, RTLD_LAZY | RTLD_NOLOAD);
        if (h) { dlclose(h); return 1; }
        return 0;
    }
    for (i = 0; names[i]; i++) {
        h = dlopen(names[i], RTLD_LAZY | RTLD_NOLOAD);
        if (h) { dlclose(h); return 1; }
    }
    return 0;
#endif
}

/* ---- the simulated system ----------------------------------------------------- */

typedef struct ydb_sim_opts {
    double   ppm;                 /* the device clock runs fast by this        */
    int64_t  write_ns, read_ns;   /* the legs of a round trip                  */
    int64_t  jitter_ns;           /* 0 .. this added to each leg               */
    int64_t  period_ns;           /* the video frame; 0 = 8333333 (120 Hz)     */
    unsigned models;              /* 1 << YDPX_MODEL_*; 0 = the default system */
    unsigned fw[9];               /* 0 = the default                           */
    char     serial[64];          /* the I/O device's; "" = the default        */
    unsigned accept_pixel;        /* 1 RGB, 2 GB, 4 B; the default 7           */
    unsigned accept_vid;          /* 1 << mode; the default all                */
    int      set_accept_pixel, set_accept_vid;
} ydb_sim_opts;

static ydpx_lib ydb_sim_lib;      /* the fake's functions; filled once        */

static int64_t ydb_sim_now(void* ctx) { (void)ctx; return yrt_now_ns(); }

/* A leg of a round trip takes real time, so a vsync write holds the next
 * round trip until the simulated sync, as the device server does. */
static void ydb_sim_advance(void* ctx, int64_t ns) {
    (void)ctx;
    if (ns > 0) (void)yrt_sleep_until(yrt_now_ns() + ns, 0);
}

/* The fake under the header's libdpx lock (the fake is not thread-safe). */
YDB_FN void ydb_sim_lock(void)   { ydpx__lock(ydpx__lmx(&ydb_sim_lib)); }
YDB_FN void ydb_sim_unlock(void) { ydpx__unlock(ydpx__lmx(&ydb_sim_lib)); }

/* The table, once per process: a second fill would zero a lock in use. */
YDB_FN int ydb_sim_ready(void) {
    if (ydb_sim_lib.ready) return 1;
    ydpxfake_reset();
    if (!ydpxfake_fill(&ydb_sim_lib)) return 0;
    snprintf(ydb_sim_lib.path, sizeof ydb_sim_lib.path, "%s", "@sim");
    return 1;
}

/* The fake's state from o (NULL: the defaults), on the real clock. The
 * caller has checked that no instance is open on it. */
YDB_FN void ydb_sim_reset(const ydb_sim_opts* o) {
    ydpxfake* f = ydpxfake_ctl();
    int m;
    ydb_sim_lock();
    ydpxfake_reset();
    f->host_now = ydb_sim_now;
    f->advance = ydb_sim_advance;
    f->boot_host = yrt_now_ns();
    /* every line high: a RESPONSEPixx's buttons (active low) released */
    f->din_value = 0xFFFFu;
    if (o) {
        f->ppm = o->ppm;
        f->write_ns = o->write_ns;
        f->read_ns = o->read_ns;
        f->jitter_ns = o->jitter_ns;
        f->vsync_period_ns = o->period_ns;
        if (o->models) f->models = o->models;
        for (m = 0; m < 9; m++) if (o->fw[m]) f->fw[m] = o->fw[m];
        if (o->serial[0]) {
            for (m = 1; m <= 5; m++)
                if (f->models & (1u << m)) { snprintf(f->serial[m], sizeof f->serial[m], "%s", o->serial); break; }
        }
        if (o->set_accept_pixel) f->accept_pixel = o->accept_pixel;
        if (o->set_accept_vid) f->accept_vid = o->accept_vid;
    }
    ydb_sim_unlock();
}

#endif /* YSP_DPX_BIND_H */
