/* ysp_eye_bind.h - binding-internal code that ysp.eye (Python,
 * ysp_eye_ext.c) and ysp_eye (MEX, bindings/mex/ysp_eye.c) share.
 * Not a library header: include it once, after ysp/eye.h with its
 * implementation, with tests/adapt/ on the include path. Every function is
 * static.
 *
 *   - yeb_mutex, yeb_cond: a lock and a condition variable (Win32,
 *     pthreads). On POSIX the lock inherits priority, as the header's own
 *     locks do: the reader thread takes it for each event and may run
 *     SCHED_FIFO after it elevates, while the host thread that holds it is
 *     SCHED_OTHER. Without inheritance a middle-priority thread could hold
 *     the reader behind the host.
 *   - yeb_queue: the tracker's sink. The reader thread copies each event
 *     into a bounded ring and wakes waiters; it never waits for the
 *     consumer and never touches an interpreter. A full ring drops the new
 *     event and counts it.
 *   - yeb_eye: one tracker, its stream ring's memory, its event queue and
 *     the drain's scratch copy, all allocated at the open, none after it.
 *   - The fake: tests/adapt/eye_fake_eyelink.h compiled in, its functions
 *     static and named fake_*, for desc.eyelink_fns. libeyelink_core's own
 *     simulation (desc.dummy) sends no samples and runs no calibration, so
 *     the fake is how a script, a test or CI runs without a tracker. It is
 *     one per process, as the library keeps one connection.
 *   - The webcam: the stage names of yeye_cam_stats, the counters kept at
 *     the close, and desc.cam.cpus from CPU numbers.
 *   - yeb_enums: every closed set of values, as lower-case names and C
 *     values (bindings/share/ysp_enum.h). Python builds its IntEnum and
 *     IntFlag classes from it and MEX matches and returns the names, so the
 *     two languages cannot spell a value differently (docs/bindings.md,
 *     "One way: enums"). ysp/input.h's shared sets (Kind, EventType,
 *     EventFlag, Tier) are ysp.input's (bindings/share/ysp_input_enums.h).
 *     Include bindings/share/ on the include path.
 */
#ifndef YSP_EYE_BIND_H
#define YSP_EYE_BIND_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "eye_fake_eyelink.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
#include "ysp_enum.h"
#include "ysp_input_enums.h"

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <pthread.h>
    #include <time.h>
    #include <unistd.h>
#endif

#if defined(__GNUC__) || defined(__clang__)
#define YEB_FN static __attribute__((unused))
#else
#define YEB_FN static
#endif

/* ---- lock and condition variable ------------------------------------------ */

#if defined(_WIN32)
typedef CRITICAL_SECTION   yeb_mutex;
typedef CONDITION_VARIABLE yeb_cond;
YEB_FN void yeb_sync_init(yeb_mutex* m, yeb_cond* c) {
    InitializeCriticalSection(m);
    if (c) InitializeConditionVariable(c);
}
YEB_FN void yeb_sync_free(yeb_mutex* m, yeb_cond* c) { (void)c; DeleteCriticalSection(m); }
YEB_FN void yeb_lock(yeb_mutex* m)     { EnterCriticalSection(m); }
YEB_FN void yeb_unlock(yeb_mutex* m)   { LeaveCriticalSection(m); }
YEB_FN void yeb_broadcast(yeb_cond* c) { WakeAllConditionVariable(c); }
/* Whole ms, rounded up, so a short wait never spins; a broadcast ends it. */
YEB_FN void yeb_cond_wait(yeb_cond* c, yeb_mutex* m, int64_t ns) {
    (void)SleepConditionVariableCS(c, m, (DWORD)((ns + 999999) / 1000000));
}
#else
typedef pthread_mutex_t yeb_mutex;
typedef pthread_cond_t  yeb_cond;
YEB_FN void yeb_sync_init(yeb_mutex* m, yeb_cond* c) {
    pthread_mutexattr_t ma;
    int ok = pthread_mutexattr_init(&ma) == 0;
#if defined(_POSIX_THREAD_PRIO_INHERIT) && _POSIX_THREAD_PRIO_INHERIT > 0
    if (ok) (void)pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
#endif
    if (!ok || pthread_mutex_init(m, &ma) != 0) pthread_mutex_init(m, NULL);
    if (ok) pthread_mutexattr_destroy(&ma);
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
YEB_FN void yeb_sync_free(yeb_mutex* m, yeb_cond* c) {
    if (c) pthread_cond_destroy(c);
    pthread_mutex_destroy(m);
}
YEB_FN void yeb_lock(yeb_mutex* m)     { pthread_mutex_lock(m); }
YEB_FN void yeb_unlock(yeb_mutex* m)   { pthread_mutex_unlock(m); }
YEB_FN void yeb_broadcast(yeb_cond* c) { pthread_cond_broadcast(c); }
YEB_FN void yeb_cond_wait(yeb_cond* c, yeb_mutex* m, int64_t ns) {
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

/* ---- the event queue (the tracker's sink) ----------------------------------- */

typedef struct yeb_queue {
    yeb_mutex  lock;
    yeb_cond   cond;          /* an event arrived, or the tracker closed      */
    yin_event* ev;            /* cap slots, allocated at the open             */
    uint32_t   cap;
    /* head and tail only grow; head - tail is the fill. The reader writes
     * slot head % cap; the consumer copies [tail, head) without the lock,
     * because the reader does not touch those slots until tail moves. */
    uint64_t   head, tail;
    uint64_t   events;        /* pushed or dropped                            */
    uint64_t   dropped;       /* lost to a full ring                          */
    uint64_t   max_used;
    int        closed;
    int        busy;          /* a consumer is copying                        */
} yeb_queue;

YEB_FN int yeb_queue_init(yeb_queue* q, uint32_t cap) {
    memset(q, 0, sizeof *q);
    q->ev = (yin_event*)calloc(cap, sizeof(yin_event));
    if (!q->ev) return -1;
    q->cap = cap;
    yeb_sync_init(&q->lock, &q->cond);
    return 0;
}

YEB_FN void yeb_queue_free(yeb_queue* q) {
    if (!q->ev) return;
    yeb_sync_free(&q->lock, &q->cond);
    free(q->ev);
    q->ev = NULL;
}

/* The sink: the reader thread, for each event. One lock, no allocation. */
YEB_FN void yeb_sink(void* ctx, const yin_event* e) {
    yeb_queue* q = (yeb_queue*)ctx;
    yeb_lock(&q->lock);
    q->events++;
    if (q->head - q->tail < q->cap) {
        q->ev[q->head % q->cap] = *e;
        q->head++;
        if (q->head - q->tail > q->max_used) q->max_used = q->head - q->tail;
    } else {
        q->dropped++;
    }
    yeb_unlock(&q->lock);
    yeb_broadcast(&q->cond);
}

YEB_FN void yeb_queue_close(yeb_queue* q) {
    if (!q->ev) return;
    yeb_lock(&q->lock);
    q->closed = 1;
    yeb_unlock(&q->lock);
    yeb_broadcast(&q->cond);
}

/* Wait at most ns for an event or the close; the fill. The caller slices a
 * long wait to look at its interpreter. */
YEB_FN uint64_t yeb_queue_wait(yeb_queue* q, int64_t ns, int* closed) {
    uint64_t n;
    int64_t end = yrt_now_ns() + (ns > 0 ? ns : 0);
    yeb_lock(&q->lock);
    for (;;) {
        int64_t now;
        n = q->head - q->tail;
        if (n || q->closed) break;
        now = yrt_now_ns();
        if (now >= end) break;
        yeb_cond_wait(&q->cond, &q->lock, end - now < YRT_MS(50) ? end - now : YRT_MS(50));
    }
    if (closed) *closed = q->closed;
    yeb_unlock(&q->lock);
    return n;
}

/* Claim [tail, tail + n) for copying: at most max (0: all); -1 when another
 * consumer is copying. */
YEB_FN int yeb_queue_claim(yeb_queue* q, uint64_t max, uint64_t* tail, uint64_t* n) {
    yeb_lock(&q->lock);
    if (q->busy) { yeb_unlock(&q->lock); return -1; }
    q->busy = 1;
    *tail = q->tail;
    *n = q->head - q->tail;
    if (max > 0 && *n > max) *n = max;
    yeb_unlock(&q->lock);
    return 0;
}

YEB_FN void yeb_queue_release(yeb_queue* q, uint64_t took) {
    yeb_lock(&q->lock);
    q->tail += took;
    q->busy = 0;
    yeb_unlock(&q->lock);
}

/* Drop what is queued: 0 with the count in *n, or -1 while a consumer is
 * copying (moving tail under its claim would hand the reader slots that
 * the claim still reads; a clear from a finalizer that runs inside the
 * copy does that). */
YEB_FN int yeb_queue_clear(yeb_queue* q, uint64_t* n) {
    yeb_lock(&q->lock);
    if (q->busy) { yeb_unlock(&q->lock); return -1; }
    *n = q->head - q->tail;
    q->tail = q->head;
    yeb_unlock(&q->lock);
    return 0;
}

/* Drop n from the front without a claim: for a host whose calls run one
 * at a time and cannot keep a claim across a step that may not return
 * (MEX: an mxCreate* failure leaves by longjmp). */
YEB_FN void yeb_queue_skip(yeb_queue* q, uint64_t n) {
    yeb_lock(&q->lock);
    q->tail += n;
    yeb_unlock(&q->lock);
}

YEB_FN uint64_t yeb_queue_fill(yeb_queue* q) {
    uint64_t n;
    yeb_lock(&q->lock);
    n = q->head - q->tail;
    yeb_unlock(&q->lock);
    return n;
}

YEB_FN const yin_event* yeb_queue_at(const yeb_queue* q, uint64_t i) { return &q->ev[i % q->cap]; }

/* ---- one tracker ------------------------------------------------------------- */

#define YEB_STREAM_DEFAULT 16384u        /* 1 MB: 8 s at 2 kHz              */
#define YEB_STREAM_MAX     (1u << 22)    /* 256 MB                          */
#define YEB_QUEUE_DEFAULT  4096u
#define YEB_QUEUE_MAX      (1u << 20)

typedef struct yeb_eye {
    yeye_tracker*    e;           /* calloc'd: about 350 KB                    */
    yeye_stream      stream;      /* points into stream_mem: never moves       */
    unsigned char*   stream_mem;
    yeye_sample*     scratch;     /* the drain's copy: stream_n samples        */
    uint32_t         stream_n;    /* 0: no ring                                */
    yeb_queue        q;
    int              fake;        /* on the fake libeyelink_core               */
    yeye_eyelink_fns fns;         /* the fake's table                          */
    /* The webcam's counters at the close: yeye_cam_stats_get() refuses a
     * closed tracker, and a host reads the run's totals after it. */
    yeye_cam_stats   cam_last;
    int              cam_last_ok;
} yeb_eye;

YEB_FN void yeb_free(yeb_eye* b) {
    yeb_queue_free(&b->q);
    free(b->e);
    free(b->stream_mem);
    free(b->scratch);
    b->e = NULL;
    b->stream_mem = NULL;
    b->scratch = NULL;
}

/* Allocates everything, then yeye_open(); d gets the stream, the sink and
 * (fake) the table. 0, or -1 with the message in err and nothing kept. No
 * interpreter call: a host may run it without its lock. */
YEB_FN int yeb_open(yeb_eye* b, yeye_desc* d, uint32_t stream_n, uint32_t queue_n, int fake, char* err, size_t cap) {
    memset(b, 0, sizeof *b);
    if (stream_n && (stream_n < 2 || stream_n > YEB_STREAM_MAX || (stream_n & (stream_n - 1)))) {
        snprintf(err, cap, "ysp_eye: stream: 0 (no ring) or a power of two, 2 to %u samples", YEB_STREAM_MAX);
        return -1;
    }
    if (queue_n < 1 || queue_n > YEB_QUEUE_MAX) {
        snprintf(err, cap, "ysp_eye: queue: 1 to %u events", YEB_QUEUE_MAX);
        return -1;
    }
    b->e = (yeye_tracker*)calloc(1, sizeof(yeye_tracker));
    if (!b->e || yeb_queue_init(&b->q, queue_n) < 0) goto nomem;
    if (stream_n) {
        b->stream_mem = (unsigned char*)malloc(YEYE_STREAM_BYTES(stream_n));
        b->scratch = (yeye_sample*)malloc((size_t)stream_n * sizeof(yeye_sample));
        if (!b->stream_mem || !b->scratch) goto nomem;
        if (yeye_stream_init(&b->stream, b->stream_mem, YEYE_STREAM_BYTES(stream_n)) != 0) goto nomem;
        b->stream_n = yeye_stream_capacity(&b->stream);
        d->stream = &b->stream;
    } else {
        d->stream = NULL;
    }
    d->sink = yeb_sink;
    d->sink_ctx = &b->q;
    if (fake) {
        fake_el_fill(&b->fns);
        d->eyelink_fns = &b->fns;
        d->lib_path = NULL;
        b->fake = 1;
    }
    if (!yeye_open(b->e, d)) {
        snprintf(err, cap, "%s", yeye_error(b->e));
        yeb_free(b);
        return -1;
    }
    return 0;
nomem:
    snprintf(err, cap, "ysp_eye: out of memory");
    yeb_free(b);
    return -1;
}

/* The samples in the stream ring, read with the ring's own atomic loads:
 * the reader moves head while the host reads. */
YEB_FN uint32_t yeb_stream_pending(yeb_eye* b) {
    if (!b->stream_n) return 0;
    return yeye__ld(&b->stream.head) - yeye__ld(&b->stream.tail);
}

/* Stops the reader (a recording, a file it opened, the link; it waits for
 * a connect in progress), then wakes the queue's waiters. The handle stays
 * readable (state, stats, error) and the stream and queue drainable until
 * yeb_free(). No interpreter call. */
YEB_FN void yeb_close(yeb_eye* b) {
    if (!b->e) return;
    if (b->e->d.backend == YEYE_BACKEND_WEBCAM && !b->cam_last_ok)
        b->cam_last_ok = yeye_cam_stats_get(b->e, &b->cam_last) == YEYE_OK;
    yeye_close(b->e);
    yeb_queue_close(&b->q);
}

/* ---- the webcam ------------------------------------------------------------ */

/* yeye_cam_stats.stage[]'s names, the keys (Python) and fields (MEX) of the
 * stage times, in the header's order. */
static const char* const yeb_cam_stages[YEYE_CAM_STAGES] = { "wait", "detector", "landmarks", "strip",
                                                             "embedding", "total", "queue" };
typedef char yeb_cam_stages_check[YEYE_CAM_STAGES == 7 && YEYE_CAM_QUEUE == 6 ? 1 : -1];

/* The webcam's counters; after the close, the ones the close read. */
YEB_FN int yeb_cam_stats(yeb_eye* b, yeye_cam_stats* out) {
    int rc = yeye_cam_stats_get(b->e, out);
    if (rc == YEYE_ERR_STATE && b->cam_last_ok) {
        *out = b->cam_last;
        return YEYE_OK;
    }
    return rc;
}

/* A CPU of desc.cam.cpus: 0, or -1 when it is outside the set's 1024. */
YEB_FN int yeb_cam_cpu(yeye_cam_desc* cd, long long cpu) {
    if (cpu < 0 || cpu >= 1024) return -1;
    cd->cpus[cpu / 64] |= (uint64_t)1 << (cpu % 64);
    return 0;
}

/* ---- the fake ------------------------------------------------------------------ */

static int64_t yeb_fake_now(void) { return yrt_now_ns(); }

/* The defaults of tests/adapt/eye_test.c, on the ysp_rt clock. Only while
 * no tracker is open on the fake. */
YEB_FN void yeb_fake_reset(void) {
    fake_el_s.now = yeb_fake_now;
    fake_el_reset();
}

typedef struct yeb_knob {
    const char* name;
    size_t      off;
    int         kind;   /* 0 int, set live; 1 double, set while closed; 2 int, read only */
} yeb_knob;

#define YEB_K(n, k) { #n, offsetof(fake_el, n), k }
static const yeb_knob yeb_knobs[] = {
    YEB_K(rate_hz, 0), YEB_K(eyes, 0), YEB_K(link_down, 0), YEB_K(wrong_link, 0), YEB_K(quiet, 0),
    YEB_K(open_block_ms, 0), YEB_K(events, 0), YEB_K(loss_every, 0), YEB_K(record_delay_ms, 0),
    YEB_K(cmd_delay_ms, 0), YEB_K(reply_never, 0), YEB_K(reply_min_us, 0), YEB_K(reply_jit_us, 0),
    YEB_K(sdk_none, 0), YEB_K(edf_bytes, 0), YEB_K(cal_targets, 0), YEB_K(lib_thread_rt, 0),
    YEB_K(ppm, 1), YEB_K(offset_us, 1), YEB_K(sdk_bias_us, 1), YEB_K(sdk_jit_us, 1),
    YEB_K(opens, 2), YEB_K(closes, 2), YEB_K(open_calls, 2), YEB_K(connected, 2), YEB_K(dummy, 2),
    YEB_K(recording, 2), YEB_K(file_open, 2), YEB_K(file_closes, 2), YEB_K(receives, 2), YEB_K(accepts, 2),
    YEB_K(aborts, 2), YEB_K(keys, 2), YEB_K(applies, 2), YEB_K(cal_applied, 2), YEB_K(cal_discards, 2),
    YEB_K(cal_left, 2), YEB_K(samples_sent, 2), YEB_K(events_sent, 2), YEB_K(lost_events, 2),
    YEB_K(lib_alive, 2), YEB_K(lib_starts, 2), YEB_K(overlap, 2), YEB_K(n_msgs, 2), YEB_K(data_starts, 2),
    YEB_K(data_stops, 2), YEB_K(mode, 2), YEB_K(open_policy, 2), YEB_K(rt_errno, 2), YEB_K(lib_policy0, 2),
    YEB_K(lib_policy, 2),
};
#undef YEB_K
#define YEB_N_KNOBS ((int)(sizeof yeb_knobs / sizeof yeb_knobs[0]))

YEB_FN const yeb_knob* yeb_fake_knob(const char* name) {
    int i;
    for (i = 0; i < YEB_N_KNOBS; i++)
        if (strcmp(yeb_knobs[i].name, name) == 0) return &yeb_knobs[i];
    return NULL;
}

/* 0, or -1 with the reason in err: an unknown or read-only name, or a
 * double while a tracker is open on the fake (the reader reads them
 * without atomics). */
YEB_FN int yeb_fake_set(const char* name, double v, int open_on_fake, char* err, size_t cap) {
    const yeb_knob* k = yeb_fake_knob(name);
    unsigned char* base = (unsigned char*)&fake_el_s;
    if (!k || k->kind == 2) {
        snprintf(err, cap, "ysp_eye: fake: '%s' is not a setting (rate_hz, eyes, link_down, wrong_link, quiet, "
                           "open_block_ms, events, loss_every, record_delay_ms, cmd_delay_ms, reply_never, "
                           "reply_min_us, reply_jit_us, sdk_none, edf_bytes, cal_targets, lib_thread_rt, ppm, "
                           "offset_us, sdk_bias_us, sdk_jit_us)", name);
        return -1;
    }
    if (k->kind == 1) {
        if (open_on_fake) {
            snprintf(err, cap, "ysp_eye: fake: '%s' only while no tracker is open on the fake", name);
            return -1;
        }
        memcpy(base + k->off, &v, sizeof v);
        return 0;
    }
    if (!(v >= -2147483648.0 && v <= 2147483647.0) || v != (double)(int)v) {
        snprintf(err, cap, "ysp_eye: fake: '%s' is an integer", name);
        return -1;
    }
    FAKE_ST((int*)(void*)(base + k->off), (int)v);
    return 0;
}

YEB_FN double yeb_fake_get(const yeb_knob* k) {
    const unsigned char* base = (const unsigned char*)&fake_el_s;
    if (k->kind == 1) {
        double v;
        memcpy(&v, base + k->off, sizeof v);
        return v;
    }
    return (double)FAKE_LD((int*)(void*)(base + k->off));
}

/* The messages the fake got so far (at most FAKE_EL_MSGS). */
YEB_FN int yeb_fake_messages(void) { return FAKE_LD(&fake_el_s.n_msgs); }
YEB_FN const fake_el_msg* yeb_fake_message(int i) { return &fake_el_s.msgs[i]; }

/* ---- enums ------------------------------------------------------------------------ */

/* Every closed set of values the bindings take or give, in one table that
 * both read, so the two cannot disagree (docs/bindings.md, "One way").
 * Python makes an enum.IntEnum (IntFlag for YSP_ENUM_FLAG) per entry this
 * module owns, named cls, with the upper-case names as members, and imports
 * the classes ysp.input owns; MEX takes and gives the names as written
 * here, lower case. YSP_ENUM_ARRAY marks a set whose values also come in
 * numeric arrays (the sample flags, the event fields): Python and MEX give
 * those as plain numbers, and MEX's 'constants' lists only these sets,
 * because a MEX caller needs the numbers only to read the arrays. */

enum {
    YEB_BACKEND, YEB_CLOCK, YEB_MSG_OFFSET, YEB_CAL_WHAT, YEB_EYE, YEB_STATE, YEB_RECORD_STATE, YEB_CAL_STATE,
    YEB_UNITS, YEB_PUPIL_UNIT, YEB_ERROR_CODE, YEB_SAMPLE_FLAG, YEB_KIND, YEB_EVENT_TYPE, YEB_EVENT_FLAG,
    YEB_EYE_CONTROL, YEB_EVENT_MODS, YEB_TIER, YEB_PIXEL_FORMAT, YEB_N_ENUMS
};

static const ysp_enum_member yeb_m_backend[] = { { "eyelink", YEYE_BACKEND_EYELINK }, { "pupil_neon", YEYE_BACKEND_PUPIL_NEON },
                                                 { "pupil_core", YEYE_BACKEND_PUPIL_CORE }, { "mouse", YEYE_BACKEND_MOUSE },
                                                 { "webcam", YEYE_BACKEND_WEBCAM } };
static const ysp_enum_member yeb_m_clock[] = { { "bracket", YEYE_CLOCK_BRACKET }, { "sdk", YEYE_CLOCK_SDK } };
static const ysp_enum_member yeb_m_msg[] = { { "text", YEYE_MSG_TEXT }, { "exectime", YEYE_MSG_EXECTIME } };
static const ysp_enum_member yeb_m_cal_what[] = { { "calibrate", YEYE_CAL_CALIBRATE }, { "validate", YEYE_CAL_VALIDATE },
                                                  { "drift", YEYE_CAL_DRIFT } };
/* ysp/input.h's eye codes: an event's code, yeye_info.eyes, and (through
 * yeb_mouse_eyes) the mouse emulation's eyes, one spelling for all three.
 * Only this module gives them, so the class is ysp.eye's. */
static const ysp_enum_member yeb_m_eye[] = { { "left", YIN_EYE_LEFT }, { "right", YIN_EYE_RIGHT }, { "both", YIN_EYE_BOTH } };
static const ysp_enum_member yeb_m_state[] = { { "closed", YEYE_CLOSED }, { "opening", YEYE_OPENING },
                                               { "running", YEYE_RUNNING }, { "lost", YEYE_LOST }, { "failed", YEYE_FAILED } };
static const ysp_enum_member yeb_m_record[] = { { "off", YEYE_RECORD_OFF }, { "starting", YEYE_RECORD_STARTING },
                                                { "on", YEYE_RECORD_ON }, { "stopping", YEYE_RECORD_STOPPING } };
static const ysp_enum_member yeb_m_cal_state[] = { { "idle", YEYE_CAL_IDLE }, { "starting", YEYE_CAL_STARTING },
                                                   { "setup", YEYE_CAL_SETUP }, { "target", YEYE_CAL_TARGET },
                                                   { "done", YEYE_CAL_DONE }, { "failed", YEYE_CAL_FAILED },
                                                   { "aborted", YEYE_CAL_ABORTED }, { "result", YEYE_CAL_RESULT } };
static const ysp_enum_member yeb_m_units[] = { { "screen_px", YEYE_UNITS_SCREEN_PX }, { "scene_px", YEYE_UNITS_SCENE_PX },
                                               { "scene_norm", YEYE_UNITS_SCENE_NORM } };
static const ysp_enum_member yeb_m_pupil[] = { { "arbitrary", YEYE_PUPIL_ARBITRARY }, { "mm", YEYE_PUPIL_MM },
                                               { "px", YEYE_PUPIL_PX } };
/* the names are the MEX error ids' last part too (ysp_eye:timeout) */
static const ysp_enum_member yeb_m_err[] = { { "ok", YEYE_OK }, { "arg", YEYE_ERR_ARG }, { "nolib", YEYE_ERR_NOLIB },
                                             { "symbol", YEYE_ERR_SYMBOL }, { "state", YEYE_ERR_STATE },
                                             { "tracker", YEYE_ERR_TRACKER }, { "timeout", YEYE_ERR_TIMEOUT },
                                             { "na", YEYE_ERR_NA }, { "full", YEYE_ERR_FULL }, { "busy", YEYE_ERR_BUSY } };
static const ysp_enum_member yeb_m_sflag[] = { { "left", YEYE_LEFT }, { "right", YEYE_RIGHT }, { "mapped", YEYE_MAPPED },
                                               { "sdk_time", YEYE_SDK_TIME }, { "host_time", YEYE_HOST_TIME } };
static const ysp_enum_member yeb_m_control[] = { { "gaze", YIN_EYE_GAZE }, { "fixation", YIN_EYE_FIXATION },
                                                 { "saccade", YIN_EYE_SACCADE }, { "blink", YIN_EYE_BLINK } };
static const ysp_enum_member yeb_m_mods[] = { { "online", YEYE_EV_ONLINE } };
/* yeye_frame.format: the webcam's frames. MEX takes MATLAB's H x W x 3
 * image only, so only Python names one. */
static const ysp_enum_member yeb_m_pix[] = { { "rgb24", YEYE_PIX_RGB24 }, { "bgr24", YEYE_PIX_BGR24 },
                                             { "rgba32", YEYE_PIX_RGBA32 }, { "bgra32", YEYE_PIX_BGRA32 } };

#define YEB_E(cls, kind, m, doc) YSP_ENUM_DEF("ysp.eye", cls, kind, m, doc)
static const ysp_enum yeb_e_backend = YEB_E("Backend", 0, yeb_m_backend, "The tracker's backend (yeye_desc.backend).");
static const ysp_enum yeb_e_clock = YEB_E("Clock", 0, yeb_m_clock, "Which fit stamps a sample's t (yeye_desc.clock).");
static const ysp_enum yeb_e_msg = YEB_E("MsgOffset", 0, yeb_m_msg, "How a mark's delay reaches EyeLink (yeye_desc.msg_offset).");
static const ysp_enum yeb_e_cal_what = YEB_E("CalWhat", 0, yeb_m_cal_what, "The procedure of cal_start().");
static const ysp_enum yeb_e_eye = YEB_E("Eye", YSP_ENUM_ARRAY, yeb_m_eye,
                                        "An eye, or both: an event's code, info()['eyes'] and the mouse emulation's eyes.");
static const ysp_enum yeb_e_state = YEB_E("State", 0, yeb_m_state, "The tracker's state.");
static const ysp_enum yeb_e_record = YEB_E("RecordState", 0, yeb_m_record, "The recording's state.");
static const ysp_enum yeb_e_cal_state = YEB_E("CalState", 0, yeb_m_cal_state, "The calibration's state (Cal.state).");
static const ysp_enum yeb_e_units = YEB_E("Units", 0, yeb_m_units, "The raw gaze's coordinates (info()['units']).");
static const ysp_enum yeb_e_pupil = YEB_E("PupilUnit", 0, yeb_m_pupil, "The pupil's unit (info()['pupil_unit']).");
static const ysp_enum yeb_e_err = YEB_E("ErrorCode", 0, yeb_m_err, "A result code: Error.args[1], stats()['last_result'].");
static const ysp_enum yeb_e_sflag = YEB_E("SampleFlag", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yeb_m_sflag,
                                          "A sample's flags (Sample.flags, the flags column).");
static const ysp_enum yeb_e_control = YEB_E("EyeControl", YSP_ENUM_ARRAY, yeb_m_control, "An eye event's control (ysp/input.h).");
static const ysp_enum yeb_e_mods = YEB_E("EventMods", YSP_ENUM_FLAG | YSP_ENUM_ARRAY, yeb_m_mods, "An eye event's mods.");
static const ysp_enum yeb_e_pix = YEB_E("PixelFormat", 0, yeb_m_pix,
                                        "A webcam frame's bytes per pixel, in memory order (yeye_frame.format).");
#undef YEB_E

static const ysp_enum* const yeb_enums[YEB_N_ENUMS] = {
    &yeb_e_backend, &yeb_e_clock, &yeb_e_msg, &yeb_e_cal_what, &yeb_e_eye, &yeb_e_state, &yeb_e_record,
    &yeb_e_cal_state, &yeb_e_units, &yeb_e_pupil, &yeb_e_err, &yeb_e_sflag, &ysp_input_kind, &ysp_input_event_type,
    &ysp_input_event_flag, &yeb_e_control, &yeb_e_mods, &ysp_input_tier, &yeb_e_pix,
};

/* The member's name, or NULL when v is not in the set. */
YEB_FN const char* yeb_enum_name(int e, int v) { return ysp_enum_name(yeb_enums[e], v); }

/* A name in any case to its value: 0, or -1 when no member has it. */
YEB_FN int yeb_enum_value(int e, const char* s, int* out) { return ysp_enum_value(yeb_enums[e], s, out); }

/* "'a', 'b', 'c'" for an error message. */
YEB_FN void yeb_enum_list(int e, char* buf, size_t cap) { ysp_enum_list(yeb_enums[e], buf, cap); }

/* An Eye value to yeye_mouse_desc.eyes, which takes the sample flags. */
YEB_FN uint32_t yeb_mouse_eyes(int eye) {
    return eye == YIN_EYE_LEFT ? YEYE_LEFT : eye == YIN_EYE_RIGHT ? YEYE_RIGHT : YEYE_LEFT | YEYE_RIGHT;
}

#endif /* YSP_EYE_BIND_H */
