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
    yeye_close(b->e);
    yeb_queue_close(&b->q);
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

/* ---- names ----------------------------------------------------------------------- */

YEB_FN int yeb_backend_of(const char* s) {
    if (strcmp(s, "eyelink") == 0) return YEYE_BACKEND_EYELINK;
    if (strcmp(s, "neon") == 0 || strcmp(s, "pupil_neon") == 0) return YEYE_BACKEND_PUPIL_NEON;
    if (strcmp(s, "core") == 0 || strcmp(s, "pupil_core") == 0) return YEYE_BACKEND_PUPIL_CORE;
    if (strcmp(s, "mouse") == 0) return YEYE_BACKEND_MOUSE;
    return 0;
}

YEB_FN int yeb_cal_what_of(const char* s) {
    if (strcmp(s, "calibrate") == 0) return YEYE_CAL_CALIBRATE;
    if (strcmp(s, "validate") == 0) return YEYE_CAL_VALIDATE;
    if (strcmp(s, "drift") == 0) return YEYE_CAL_DRIFT;
    return 0;
}

YEB_FN const char* yeb_cal_state_name(int s) {
    switch (s) {
    case YEYE_CAL_IDLE: return "IDLE";
    case YEYE_CAL_STARTING: return "STARTING";
    case YEYE_CAL_SETUP: return "SETUP";
    case YEYE_CAL_TARGET: return "TARGET";
    case YEYE_CAL_DONE: return "DONE";
    case YEYE_CAL_FAILED: return "FAILED";
    case YEYE_CAL_ABORTED: return "ABORTED";
    case YEYE_CAL_RESULT: return "RESULT";
    default: return "?";
    }
}

YEB_FN const char* yeb_record_name(int s) {
    switch (s) {
    case YEYE_RECORD_OFF: return "OFF";
    case YEYE_RECORD_STARTING: return "STARTING";
    case YEYE_RECORD_ON: return "ON";
    case YEYE_RECORD_STOPPING: return "STOPPING";
    default: return "?";
    }
}

#endif /* YSP_EYE_BIND_H */
