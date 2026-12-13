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
 *   - the names of the header's numbers (programs, video modes, Pixel Mode,
 *     features, models, record kinds), and their parsers, so both hosts
 *     take 'QUAD4X' where C takes YDPX_SEQ_QUAD4X.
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

/* ---- names ------------------------------------------------------------------ */

typedef struct ydb_name { const char* name; int value; } ydb_name;

static const ydb_name ydb_seq_names[] = {
    { "RGB", YDPX_SEQ_RGB }, { "RB3D", YDPX_SEQ_RB3D }, { "QUAD4X", YDPX_SEQ_QUAD4X },
    { "RGB240", YDPX_SEQ_RGB240 }, { "RGB180", YDPX_SEQ_RGB180 }, { "QUAD12X", YDPX_SEQ_QUAD12X },
    { "RGB_CAL_HBD", YDPX_SEQ_RGB_CAL_HBD }, { "GREY3X", YDPX_SEQ_GREY3X }, { "GREY720", YDPX_SEQ_GREY720 },
    { "RGB2", YDPX_SEQ_RGB2 }, { "CUSTOM", YDPX_SEQ_CUSTOM }, { NULL, 0 }
};
static const ydb_name ydb_vid_names[] = {
    { "C24", YDPX_VID_C24 }, { "L48", YDPX_VID_L48 }, { "M16", YDPX_VID_M16 }, { "C48", YDPX_VID_C48 },
    { "L48D", YDPX_VID_L48D }, { "M16D", YDPX_VID_M16D }, { "C36D", YDPX_VID_C36D }, { "RB24", YDPX_VID_RB24 },
    { "RB3D", YDPX_VID_RB3D }, { "M16G", YDPX_VID_M16G }, { NULL, 0 }
};
static const ydb_name ydb_pixel_names[] = {
    { "OFF", YDPX_PIXEL_OFF }, { "RGB", YDPX_PIXEL_RGB }, { "GB", YDPX_PIXEL_GB }, { "B", YDPX_PIXEL_B }, { NULL, 0 }
};
/* the order of 'caps' and of the hosts' feature lists */
static const ydb_name ydb_feat_names[] = {
    { "PIXEL", YDPX_FEAT_PIXEL }, { "PIXEL_GB", YDPX_FEAT_PIXEL_GB }, { "PIXEL_B", YDPX_FEAT_PIXEL_B },
    { "PSYNC", YDPX_FEAT_PSYNC }, { "VIDEO", YDPX_FEAT_VIDEO }, { "SEQ", YDPX_FEAT_SEQ },
    { "SERIAL", YDPX_FEAT_SERIAL }, { "DIN_LOG", YDPX_FEAT_DIN_LOG }, { "DOUT_SCHED", YDPX_FEAT_DOUT_SCHED },
    { NULL, 0 }
};
static const ydb_name ydb_model_names[] = {
    { "DATAPIXX", YDPX_MODEL_DATAPIXX }, { "DATAPIXX2", YDPX_MODEL_DATAPIXX2 }, { "DATAPIXX3", YDPX_MODEL_DATAPIXX3 },
    { "VIEWPIXX", YDPX_MODEL_VIEWPIXX }, { "PROPIXX_CTRL", YDPX_MODEL_PROPIXX_CTRL }, { "PROPIXX", YDPX_MODEL_PROPIXX },
    { "TRACKPIXX", YDPX_MODEL_TRACKPIXX }, { "IOHUB", YDPX_MODEL_IOHUB }, { NULL, 0 }
};
static const char* const ydb_rt_kind_names[YDPX_RT_KINDS] = { "update", "write", "vsync", "read", "ram", "other" };

YDB_FN int ydb_ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 'a' + 'A') : *a;
        char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 'a' + 'A') : *b;
        if (ca != cb) return 0;
    }
    return *a == 0 && *b == 0;
}

/* A name to its value, case-insensitively; 0, or -1 with the list in err. */
YDB_FN int ydb_parse(const ydb_name* t, const char* s, const char* what, int* out, char* err, size_t cap) {
    size_t n = 0;
    int i;
    for (i = 0; t[i].name; i++)
        if (ydb_ieq(s, t[i].name)) { *out = t[i].value; return 0; }
    n += (size_t)snprintf(err, cap, "%s: '%.40s' is not one of", what, s);
    for (i = 0; t[i].name && n < cap; i++) n += (size_t)snprintf(err + n, cap - n, "%s %s", i ? "," : "", t[i].name);
    return -1;
}

/* A value in a table; -1 with a message when it is not one. */
YDB_FN int ydb_known(const ydb_name* t, int v, const char* what, char* err, size_t cap) {
    int i;
    for (i = 0; t[i].name; i++)
        if (t[i].value == v) return 0;
    snprintf(err, cap, "%s: %d (0x%x) is not a value this header knows", what, v, (unsigned)v);
    return -1;
}

YDB_FN const char* ydb_pixel_name(int m) {
    int i;
    for (i = 0; ydb_pixel_names[i].name; i++)
        if (ydb_pixel_names[i].value == m) return ydb_pixel_names[i].name;
    return "?";
}

YDB_FN const char* ydb_cap_name(int c) {
    return c == YDPX_CAP_YES ? "yes" : c == YDPX_CAP_TRY ? "try" : "no";
}

YDB_FN const char* ydb_rec_name(uint16_t source, uint16_t kind) {
    if (source == YRT_SRC_DEVICE) {
        switch (kind) {
        case YDPX_REC_STATE:  return "state";
        case YDPX_REC_GAP:    return "gap";
        case YDPX_REC_TEXT:   return "text";
        case YDPX_REC_OUT:    return "out";
        case YDPX_REC_IDENT:  return "ident";
        case YDPX_REC_CONFIG: return "config";
        case YDPX_REC_MARK:   return "mark";
        default:              return "?";
        }
    }
    if (source == YRT_SRC_RT) {
        switch (kind) {
        case YRT_KIND_LOSS:  return "loss";
        case YRT_KIND_CLOCK: return "clock";
        case YRT_KIND_FIT:   return "fit";
        default:             return "?";
        }
    }
    return "?";
}

YDB_FN const char* ydb_cfg_name(unsigned c) {
    switch (c) {
    case YDPX_CFG_PIXEL:  return "pixel";
    case YDPX_CFG_PSYNC:  return "psync";
    case YDPX_CFG_DRIVE:  return "din_drive";
    case YDPX_CFG_VID:    return "vid_mode";
    case YDPX_CFG_CLUT:   return "vid_clut";
    case YDPX_CFG_SEQ:    return "seq";
    case YDPX_CFG_ORIENT: return "orient";
    default:              return "?";
    }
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
