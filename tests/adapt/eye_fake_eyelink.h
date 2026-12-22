/* A fake libeyelink_core for ysp/eye.h's tests.
 *
 * Two uses. eye_fake_eyelink.c defines FAKE_EL_EXPORT and builds this as a
 * shared library with the SDK's function names, which test_eye loads
 * through the header's real loader. Without FAKE_EL_EXPORT the functions
 * are static and named fake_<name>, and fake_el_fill() puts them in a
 * yeye_eyelink_fns table for desc.eyelink_fns (the mutation runs, one
 * source file).
 *
 * The tracker's clock: tracker_us = (host - origin) * (1 + ppm / 1e6) +
 * offset_us, from the host clock fake_el.now (set it to yrt_now_ns).
 * Samples at rate_hz while recording, gaze a function of the sample's own
 * time, so a torn copy shows: x[0] = ms % 1000, y[0] = (ms / 1000) % 1000,
 * x[1] = x[0] + 1, y[1] = y[0] + 2, pupil 800 + left eye's x / 10.
 *
 * As the real library, the open starts a thread of its own (inheriting the
 * caller's policy, after asking for SCHED_RR on the caller), a failed open
 * too, and only close_eyelink_connection() ends it; the SDK's clock
 * estimate lags the tracker by up to sdk_jit_us and never decreases;
 * eyelink_cal_result() resets to NO_REPLY when read; and a calibration's
 * result waits at the result screen for Enter (kept) or Escape (discarded). */
#ifndef EYE_FAKE_EYELINK_H
#define EYE_FAKE_EYELINK_H

#include "ysp/eye.h"
#include <ctype.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(__linux__)
#include <sys/resource.h>
#include <sched.h>
#include <errno.h>
#endif
#if !defined(_WIN32)
#include <pthread.h>
#endif

#if defined(FAKE_EL_EXPORT)
    #if defined(_WIN32)
        #define FAKE_EL_API __declspec(dllexport)
    #else
        #define FAKE_EL_API __attribute__((visibility("default")))
    #endif
    #define FAKE_N(x) x
#else
    #define FAKE_EL_API static
    #define FAKE_N(x) fake_##x
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define FAKE_EL_QUEUE 512
#define FAKE_EL_MSGS  256
#define FAKE_EL_EMPTIES 4096

typedef struct fake_el_item {
    int16_t  type;               /* 200 sample, or an event code */
    unsigned char b[268];        /* ALLF_DATA's bytes             */
} fake_el_item;

typedef struct fake_el_msg {
    int64_t  host_ns;
    uint32_t exectime;
    char     text[256];
} fake_el_msg;

typedef struct fake_el {
    int64_t (*now)(void);
    /* the tracker */
    volatile int rate_hz;        /* 500, 1000 or 2000                 */
    volatile int eyes;           /* 0 left, 1 right, 2 both           */
    double   ppm;
    double   offset_us;
    int64_t  origin;
    /* time replies: the reply arrives reply_min_us + [0, reply_jit_us]
     * after the request; the tracker read its clock inside that span */
    volatile int reply_min_us, reply_jit_us;
    volatile int reply_never;    /* no time reply at all              */
    /* a read that finds no reply returns after this long: a reader
     * preempted between eyelink_read_time() and its clock read */
    volatile int read_stall_ms;
    /* a link of mixed widths: this percentage of time replies arrive
     * reply_wide_us after the request instead */
    volatile int reply_wide_pct, reply_wide_us;
    /* each reply read: the time from its request to the read that took it,
     * the fake's side of the probe's bracket (the first 64) */
    int64_t  served_ns[64];
    volatile int n_served;
    /* the SDK's estimate: biased, behind the tracker by 0 to sdk_jit_us,
     * never decreasing */
    double   sdk_bias_us, sdk_jit_us, sdk_last;
    volatile int sdk_none;       /* tracker_double_usec() = -1        */
    /* the link */
    volatile int link_down;      /* is_connected 0, open fails         */
    volatile int wrong_link;     /* open returns -202                  */
    volatile int quiet;          /* recording, but no samples          */
    volatile int open_block_ms;  /* an open that blocks this long      */
    /* with open_hold, open k (from 0) returns once open_release > k, or
     * after 10 s: a test that moves the clock itself ends the open when it
     * has moved it. The bound is for a test thread starved that long; an
     * open for which open_hold_on() gives 0 is not held, as an open on
     * the test's own thread (a connect on the caller's thread) would wait
     * for itself */
    volatile int open_hold, open_release;
    int (*open_hold_on)(void);
    volatile int events;         /* fixations and saccades            */
    volatile int loss_every;     /* every n-th sample: right eye missing; 0 none */
    volatile int record_delay_ms;
    volatile int cmd_delay_ms;
    int      edf_bytes;
    /* calibration */
    int      cal_targets;
    /* state */
    int      connected, dummy, recording, rec_pending, file_open, file_ever;
    int64_t  rec_at;
    int      mode;               /* IN_* bits                          */
    int      cal_active, cal_kind, cal_k, cal_result;
    int16_t  drift_x, drift_y;
    int64_t  setup_at;
    int64_t  next_sample_us;     /* the next sample's tracker time    */
    uint64_t sample_n;
    int      req_pending;
    int64_t  req_arrive, req_t;
    uint32_t req_value, last_time;
    int      cmd_pending, cmd_result;
    int64_t  cmd_at;
    char     cmd_last[256], address[64], file_name[64];
    fake_el_item q[FAKE_EL_QUEUE];
    int      q_head, q_n;
    fake_el_item cur;
    fake_el_msg msgs[FAKE_EL_MSGS];
    int      n_msgs;
    uint64_t rng;
    /* counters */
    volatile int in_call, overlap;
    int      opens, closes, data_starts, data_stops, file_closes, receives, accepts, aborts, keys, applies;
    int      lost_events, samples_sent, events_sent;
    long     rtprio_seen;        /* the soft RLIMIT_RTPRIO in the last open; -1 = not Linux */
    int      rt_errno;           /* sched_setscheduler(SCHED_RR 1) in the open: 0 granted */
    int      open_policy;        /* sched_getscheduler(0) of the open's caller, flags too; -1 n/a */
    int      cal_await, cal_applied, cal_discards, cal_left;
    /* every open: its start and end, host ns (the first 32) */
    int      open_calls;
    int64_t  open_t0[32], open_t1[32];
    /* the library's thread */
    volatile int lib_thread_rt;  /* it raises itself to SCHED_RR 1 (what root's
                                  * inherited SCHED_RR 99 looks like)       */
    volatile int lib_alive, lib_starts, lib_stop;
    volatile int lib_policy0;    /* its policy when it started (-1 n/a)     */
    volatile int lib_policy;     /* its policy now                           */
    unsigned char lib_thread[64];
    /* the file's transfer (the player's tests); 0 keeps the old behavior */
    int      edf_check_src;      /* a src other than "" or the open name
                                  * (any case) is FILE_CANT_OPEN, as the Host
                                  * PC has no such file                     */
    volatile int edf_fail;       /* half the bytes, then FILE_XFER_ABORTED  */
    char     received_src[64];   /* the last receive's src                   */
    /* variables (eyelink_read_request): "name = value" and "name value"
     * commands set them; sample_rate and screen_pixel_coords have values
     * before any. The reply arrives var_delay_ms after the request. As the
     * real library (disassembled 1.7 to 2.0): a request resets the reply
     * to NO_REPLY and a reply counts only for the newest request, and a
     * reply stays readable until the next request. var_naive models a
     * library without those: a late reply lands whichever request it
     * answers, and a read takes it (NO_REPLY after) */
    volatile int var_delay_ms;
    volatile int var_naive;
    /* while set, no reply lands (each lands at its time once it clears): a
     * read that must time out does under any load */
    volatile int var_hold;
    int      var_n, var_reads, var_serial, var_ready;
    char     var_name[16][64], var_val[16][200];
    char     var_reply[200], var_last[64];
    struct { int serial; int64_t at; char text[200]; } var_fly[8];
    int      var_fly_n;
    volatile int rate_rec_lock;  /* "sample_rate ..." refused while recording */
    /* every command sent, in order (the first 64) */
    char     cmds[64][96];
    int      n_cmds;
    /* every read that found no data, host ns, a ring (the entry, then the
     * count). A reader's step ends its reads with one, so a test sees when
     * the reader ran: a mark sent late with no step between its queuing
     * and its send waited on the OS, not on the library. */
    int64_t  empty_ns[FAKE_EL_EMPTIES];
    int      n_empty;
} fake_el;

static fake_el fake_el_s;

FAKE_EL_API fake_el* fake_el_get_state(void);

#if defined(_WIN32)
#include <windows.h>
static int64_t fake_el__mono(void) {
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return (int64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}
static void fake_el__sleep_ms(int ms) { Sleep((DWORD)ms); }
#else
#include <time.h>
static int64_t fake_el__mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + (int64_t)ts.tv_nsec;
}
static void fake_el__sleep_ms(int ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}
#endif

static int64_t fake_el__host(void) { return fake_el_s.now ? fake_el_s.now() : fake_el__mono(); }

/* the tracker's clock at a host time, us */
static double fake_el_tracker_us(int64_t host) {
    fake_el* f = &fake_el_s;
    return (double)(host - f->origin) / 1000.0 * (1.0 + f->ppm * 1e-6) + f->offset_us;
}

static double fake_el__rand01(void) {
    fake_el* f = &fake_el_s;
    f->rng = f->rng * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(f->rng >> 11) / 9007199254740992.0;
}

/* Call tracking: the header promises one thread in the library at a time. */
#if defined(_MSC_VER)
#define FAKE_ENTER() do { if (InterlockedIncrement((volatile long*)&fake_el_s.in_call) > 1) fake_el_s.overlap++; } while (0)
#define FAKE_LEAVE() InterlockedDecrement((volatile long*)&fake_el_s.in_call)
#else
#define FAKE_ENTER() do { if (__atomic_add_fetch(&fake_el_s.in_call, 1, __ATOMIC_ACQ_REL) > 1) fake_el_s.overlap++; } while (0)
#define FAKE_LEAVE() __atomic_sub_fetch(&fake_el_s.in_call, 1, __ATOMIC_ACQ_REL)
#endif
/* Knobs a test turns while the reader runs, and counts it reads: atomic. */
#if defined(_MSC_VER)
#define FAKE_LD(p)    ((int)InterlockedOr((volatile long*)(p), 0))
#define FAKE_ST(p, v) ((void)InterlockedExchange((volatile long*)(p), (long)(v)))
#else
#define FAKE_LD(p)    __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define FAKE_ST(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#endif

#if !defined(FAKE_EL_EXPORT) || defined(FAKE_EL_LOAD_DEFAULTS)
/* Defaults (the in-process copy, and eye_fake_eyelink.c's at its load;
 * eye_test.c repeats this for the shared library's). */
static void fake_el_reset(void) {
    fake_el* f = &fake_el_s;
    int64_t (*now)(void) = f->now;
    memset(f, 0, sizeof *f);
    f->now = now;
    f->rate_hz = 1000;
    f->eyes = 2;
    f->ppm = 0.0;
    f->offset_us = 123456789.0;
    f->origin = fake_el__host();
    f->reply_min_us = 150;
    f->reply_jit_us = 300;
    f->sdk_bias_us = 0.0;
    f->sdk_jit_us = 0.0;
    f->events = 1;
    f->edf_bytes = 4096;
    f->cal_targets = 5;
    f->cmd_delay_ms = 1;
    f->cal_result = 1000;
    f->rng = 0x12345678u;
}
#endif

/* A string cut to the field, as the kit's fixed fields cut it. Not
 * snprintf("%s"): GCC 16's -Wformat-truncation calls that an error when the
 * source may be longer. */
static void fake_el__copy(char* dst, size_t cap, const char* src) {
    size_t n = src ? strlen(src) : 0;
    if (n >= cap) n = cap - 1;
    if (n) memcpy(dst, src, n);
    dst[n] = '\0';
}

static void fake_el__push(int16_t type, const void* data, size_t n) {
    fake_el* f = &fake_el_s;
    fake_el_item* it;
    if (f->q_n >= FAKE_EL_QUEUE) return;
    it = &f->q[(f->q_head + f->q_n) % FAKE_EL_QUEUE];
    memset(it, 0, sizeof *it);
    it->type = type;
    memcpy(it->b, data, n);
    f->q_n++;
}

typedef struct fake_el_fsample {
    uint32_t time;
    int16_t  type;
    uint16_t flags;
    float    px[2], py[2], hx[2], hy[2], pa[2], gx[2], gy[2];
    float    rx, ry;
    uint16_t status, input, buttons;
    int16_t  htype;
    int16_t  hdata[8];
} fake_el_fsample;

typedef struct fake_el_fevent {
    uint32_t time;
    int16_t  type;
    uint16_t read;
    int16_t  eye;
    uint32_t sttime, entime;
    float    hstx, hsty, gstx, gsty, sta, henx, heny, genx, geny, ena;
    float    havx, havy, gavx, gavy, ava, avel, pvel, svel, evel;
    float    supd_x, eupd_x, supd_y, eupd_y;
    uint16_t status;
} fake_el_fevent;

/* An event whose gaze encodes its own time (x = ms % 1000, y = (ms / 1000)
 * % 1000 of sttime for a start, entime for an end), so a test can tell
 * which of its times the header used. */
static void fake_el__event(int16_t type, uint32_t st, uint32_t en) {
    fake_el_fevent v;
    uint32_t own = (type == 7 || type == 5 || type == 3) ? st : en;
    float x = (float)(own % 1000u), y = (float)((own / 1000u) % 1000u);
    memset(&v, 0, sizeof v);
    v.time = own;
    v.type = type;
    v.eye = 0;
    v.sttime = st;
    v.entime = en;
    v.gstx = x; v.gsty = y; v.sta = 900.0f;
    v.genx = x; v.geny = y; v.ena = 905.0f;
    v.gavx = x; v.gavy = y; v.ava = 901.0f;
    v.pvel = 300.0f;
    fake_el__push(type, &v, sizeof v);
    fake_el_s.events_sent++;
}

/* Samples due by now into the queue; a backlog over the queue is skipped
 * with a LOST_DATA_EVENT, as the link's buffer would overflow. */
static void fake_el__generate(void) {
    fake_el* f = &fake_el_s;
    double now_us;
    double step;
    if (!f->connected || FAKE_LD(&f->link_down)) return;
    if (f->rec_pending && fake_el__host() >= f->rec_at) {
        f->rec_pending = 0;
        f->recording = 1;
        f->mode = 4;
        f->next_sample_us = 0;
    }
    /* the simulation: record mode, no samples (libeyelink_core 2.0.0.548).
     * recording atomic: a test starts the operator's recording while the
     * reader polls */
    if (!FAKE_LD(&f->recording) || FAKE_LD(&f->quiet) || f->dummy) return;
    now_us = fake_el_tracker_us(fake_el__host());
    step = 1e6 / (double)f->rate_hz;
    if (f->next_sample_us == 0) f->next_sample_us = (int64_t)(now_us / step + 1.0) * (int64_t)step;
    if ((now_us - (double)f->next_sample_us) / step > FAKE_EL_QUEUE - f->q_n - 8) {
        fake_el_fevent v;
        memset(&v, 0, sizeof v);
        v.type = 0x3F;
        v.time = (uint32_t)(f->next_sample_us / 1000);
        fake_el__push(0x3F, &v, sizeof v);
        f->lost_events++;
        f->next_sample_us = (int64_t)(now_us / step) * (int64_t)step;
    }
    while ((double)f->next_sample_us <= now_us && f->q_n < FAKE_EL_QUEUE - 4) {
        fake_el_fsample s;
        int64_t us = f->next_sample_us;
        uint32_t ms = (uint32_t)(us / 1000);
        uint64_t i = f->sample_n++;
        int k;
        memset(&s, 0, sizeof s);
        s.time = ms;
        s.type = 200;
        s.flags = (uint16_t)((us % 1000) >= 500 ? 0x0002u : 0u);
        if (f->eyes != 1) s.flags |= 0x8000u;
        if (f->eyes != 0) s.flags |= 0x4000u;
        for (k = 0; k < 2; k++) {
            s.gx[k] = (float)(ms % 1000u) + (float)k;
            s.gy[k] = (float)((ms / 1000u) % 1000u) + 2.0f * (float)k;
            s.pa[k] = 800.0f + (float)(ms % 1000u) / 10.0f;
            s.px[k] = s.py[k] = s.hx[k] = s.hy[k] = 0.0f;
        }
        if (f->loss_every > 0 && i % (uint64_t)f->loss_every == (uint64_t)f->loss_every - 1) {
            s.gx[1] = s.gy[1] = -32768.0f;
            s.pa[1] = 0.0f;
        }
        s.rx = 35.5f;
        s.ry = 36.5f;
        fake_el__push(200, &s, sizeof s);
        f->samples_sent++;
        if (f->events) {
            uint64_t p = (uint64_t)f->rate_hz / 4;   /* 250 ms */
            uint64_t j = i % p;
            /* the tracker reports an event some ms after its time, as a
             * parser that needs the samples after it does */
            if (j == 0) fake_el__event(7, ms - 30u, 0);
            else if (j == p / 2) fake_el__event(8, ms - 120u, ms - 20u);
            else if (j == p / 2 + 1) fake_el__event(5, ms - 10u, 0);
            else if (j == p - 1) fake_el__event(6, ms - 40u, ms - 5u);
        }
        f->next_sample_us = us + (int64_t)step;
    }
}

/* --- the library's thread ------------------------------------------------------- */


static int fake_el__policy(void) {
#if defined(__linux__)
    return sched_getscheduler(0);
#else
    return -1;
#endif
}

#if defined(_WIN32)
static DWORD WINAPI fake_el__lib_main(LPVOID arg)
#else
static void* fake_el__lib_main(void* arg)
#endif
{
    fake_el* f = &fake_el_s;
    (void)arg;
#if defined(__linux__)
    if (f->lib_thread_rt) {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = 1;
        (void)sched_setscheduler(0, SCHED_RR, &sp);
    }
#endif
    FAKE_ST(&f->lib_policy0, fake_el__policy());
    while (!FAKE_LD(&f->lib_stop)) {
        FAKE_ST(&f->lib_policy, fake_el__policy());
        fake_el__sleep_ms(1);
    }
    FAKE_ST(&f->lib_alive, 0);
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static void fake_el__lib_start(void) {
    fake_el* f = &fake_el_s;
    if (FAKE_LD(&f->lib_alive)) return;
    FAKE_ST(&f->lib_stop, 0);
    FAKE_ST(&f->lib_policy0, -2);
    FAKE_ST(&f->lib_alive, 1);
    f->lib_starts++;
#if defined(_WIN32)
    {
        HANDLE h = CreateThread(NULL, 0, fake_el__lib_main, NULL, 0, NULL);
        memcpy(f->lib_thread, &h, sizeof h);
    }
#else
    {
        pthread_t th;
        if (pthread_create(&th, NULL, fake_el__lib_main, NULL) != 0) { FAKE_ST(&f->lib_alive, 0); return; }
        memcpy(f->lib_thread, &th, sizeof th);
    }
#endif
    /* the thread has its policy before the open goes on, as a thread made
     * with inherited attributes has it at its creation */
    while (FAKE_LD(&f->lib_policy0) == -2) fake_el__sleep_ms(1);
}

static void fake_el__lib_stop(void) {
    fake_el* f = &fake_el_s;
    if (!FAKE_LD(&f->lib_alive)) return;
    FAKE_ST(&f->lib_stop, 1);
#if defined(_WIN32)
    {
        HANDLE h;
        memcpy(&h, f->lib_thread, sizeof h);
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
    }
#else
    {
        pthread_t th;
        memcpy(&th, f->lib_thread, sizeof th);
        pthread_join(th, NULL);
    }
#endif
}

/* --- the SDK's functions ------------------------------------------------------- */

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(open_eyelink_connection)(int16_t mode) {
    fake_el* f = &fake_el_s;
    int k;
    FAKE_ENTER();
    k = f->open_calls;
    FAKE_ST(&f->open_calls, k + 1);   /* a test waits for it */
    if (k < 32) f->open_t0[k] = fake_el__host();
    if (f->open_block_ms) fake_el__sleep_ms(f->open_block_ms);
    {
        int w;
        int hold = FAKE_LD(&f->open_hold) && (!f->open_hold_on || f->open_hold_on());
        for (w = 0; w < 10000 && hold && FAKE_LD(&f->open_release) <= k; w++) fake_el__sleep_ms(1);
    }
    f->rtprio_seen = -1;
    f->open_policy = fake_el__policy();
#if defined(__linux__) && defined(RLIMIT_RTPRIO)
    {
        /* the real open asks for SCHED_RR 99 on its caller, starts its
         * thread, and sets the caller to SCHED_OTHER; priority 1 here, so
         * a grant runs nothing real-time for long */
        struct rlimit r;
        struct sched_param sp;
        if (getrlimit(RLIMIT_RTPRIO, &r) == 0) f->rtprio_seen = (long)r.rlim_cur;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = 1;
        f->rt_errno = sched_setscheduler(0, SCHED_RR, &sp) == 0 ? 0 : errno;
        fake_el__lib_start();
        sp.sched_priority = 0;
        (void)sched_setscheduler(0, SCHED_OTHER, &sp);
    }
#else
    fake_el__lib_start();
#endif
    if (k < 32) f->open_t1[k] = fake_el__host();
    if (f->wrong_link) { FAKE_LEAVE(); return -202; }
    if (mode == 0 && FAKE_LD(&f->link_down)) { FAKE_LEAVE(); return -201; }
    f->connected = 1;
    f->dummy = mode == 1;
    f->recording = f->rec_pending = 0;
    f->mode = 1;
    f->q_n = 0;
    f->req_pending = 0;
    f->last_time = 0;
    f->opens++;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API void YEYE_ELCALL FAKE_N(close_eyelink_connection)(void) {
    FAKE_ENTER();
    fake_el__lib_stop();
    fake_el_s.connected = 0;
    fake_el_s.recording = 0;
    fake_el_s.closes++;
    FAKE_LEAVE();
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(set_eyelink_address)(char* addr) {
    FAKE_ENTER();
    fake_el__copy(fake_el_s.address, sizeof fake_el_s.address, addr);
    FAKE_LEAVE();
    return strcmp(addr, "bad") == 0 ? -1 : 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_is_connected)(void) {
    int16_t r;
    FAKE_ENTER();
    r = (int16_t)(!fake_el_s.connected || FAKE_LD(&fake_el_s.link_down) ? 0 : fake_el_s.dummy ? -1 : 1);
    FAKE_LEAVE();
    return r;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_get_tracker_version)(char* c) {
    FAKE_ENTER();
    strcpy(c, fake_el_s.dummy ? "" : "EYELINK CL 6.12");
    FAKE_LEAVE();
    return (int16_t)(fake_el_s.dummy ? 0 : 3);
}

FAKE_EL_API void YEYE_ELCALL FAKE_N(eyelink_dll_version)(char* c) {
    FAKE_ENTER();
    strcpy(c, "2.0.0.fake");
    FAKE_LEAVE();
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_eye_available)(void) { return (int16_t)fake_el_s.eyes; }

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_mode_data)(int16_t* sample_rate, int16_t* crmode, int16_t* file_filter,
                                                          int16_t* link_filter) {
    FAKE_ENTER();
    if (sample_rate) *sample_rate = (int16_t)fake_el_s.rate_hz;
    if (crmode) *crmode = 0;
    if (file_filter) *file_filter = 1;
    if (link_filter) *link_filter = 1;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_get_next_data)(void* buf) {
    fake_el* f = &fake_el_s;
    int16_t t;
    (void)buf;
    FAKE_ENTER();
    fake_el__generate();
    if (f->q_n == 0) {
        f->empty_ns[f->n_empty % FAKE_EL_EMPTIES] = fake_el__host();
        FAKE_ST(&f->n_empty, f->n_empty + 1);
        FAKE_LEAVE();
        return 0;
    }
    f->cur = f->q[f->q_head];
    f->q_head = (f->q_head + 1) % FAKE_EL_QUEUE;
    f->q_n--;
    t = f->cur.type;
    FAKE_LEAVE();
    return t;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_get_float_data)(void* buf) {
    FAKE_ENTER();
    memcpy(buf, fake_el_s.cur.b, sizeof fake_el_s.cur.b);
    FAKE_LEAVE();
    return fake_el_s.cur.type;
}

FAKE_EL_API uint32_t YEYE_ELCALL FAKE_N(eyelink_request_time)(void) {
    fake_el* f = &fake_el_s;
    int64_t t;
    FAKE_ENTER();
    t = fake_el__host();
    f->last_time = 0;
    if (f->connected && !f->dummy && !FAKE_LD(&f->link_down) && !f->reply_never) {
        double d = (double)f->reply_min_us + fake_el__rand01() * (double)f->reply_jit_us;
        double u;
        if (f->reply_wide_pct > 0 && fake_el__rand01() * 100.0 < (double)f->reply_wide_pct) d = (double)f->reply_wide_us;
        u = fake_el__rand01();
        f->req_pending = 1;
        f->req_t = t;
        f->req_arrive = t + (int64_t)(d * 1000.0);
        f->req_value = (uint32_t)(int64_t)(fake_el_tracker_us(t + (int64_t)(d * u * 1000.0)) / 1000.0);
    }
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API uint32_t YEYE_ELCALL FAKE_N(eyelink_read_time)(void) {
    fake_el* f = &fake_el_s;
    uint32_t r;
    int stall = 0;
    FAKE_ENTER();
    int64_t now = fake_el__host();
    if (f->req_pending && now >= f->req_arrive) {
        f->req_pending = 0;
        f->last_time = f->req_value;
        if (f->n_served < 64) f->served_ns[f->n_served] = now - f->req_t;
        FAKE_ST(&f->n_served, f->n_served < 64 ? f->n_served + 1 : 64);
    } else if (f->req_pending) {
        stall = f->read_stall_ms;
    }
    r = f->last_time;
    FAKE_LEAVE();
    if (stall > 0) fake_el__sleep_ms(stall);
    return r;
}

FAKE_EL_API double YEYE_ELCALL FAKE_N(eyelink_tracker_double_usec)(void) {
    fake_el* f = &fake_el_s;
    double v;
    FAKE_ENTER();
    if (!f->connected || f->dummy || FAKE_LD(&f->link_down) || f->sdk_none) { FAKE_LEAVE(); return -1.0; }
    v = fake_el_tracker_us(fake_el__host()) + f->sdk_bias_us - fake_el__rand01() * f->sdk_jit_us;
    if (v < f->sdk_last) v = f->sdk_last;   /* "will never decrease" */
    f->sdk_last = v;
    FAKE_LEAVE();
    return v;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_reset_data)(int16_t clear) {
    (void)clear;
    FAKE_ENTER();
    fake_el_s.q_n = 0;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_data_start)(uint16_t flags, int16_t lock) {
    fake_el* f = &fake_el_s;
    (void)lock;
    FAKE_ENTER();
    f->data_starts++;
    if (!f->connected || (flags & 12u) == 0) { FAKE_LEAVE(); return -1; }
    f->rec_pending = 1;
    f->rec_at = fake_el__host() + (int64_t)f->record_delay_ms * 1000000;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_data_stop)(void) {
    FAKE_ENTER();
    fake_el_s.data_stops++;
    fake_el_s.recording = 0;
    fake_el_s.rec_pending = 0;
    fake_el_s.mode = 1;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_current_mode)(void) {
    fake_el* f = &fake_el_s;
    int16_t m;
    FAKE_ENTER();
    fake_el__generate();
    if (f->setup_at && fake_el__host() >= f->setup_at) { f->setup_at = 0; f->mode = 2; }
    m = (int16_t)FAKE_LD(&f->mode);   /* a test sets it while the reader polls */
    FAKE_LEAVE();
    return m;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_abort)(void) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    f->aborts++;
    if (f->cal_active) { f->cal_active = 0; f->cal_result = 27; }
    if (f->cal_await) { f->cal_await = 0; f->cal_left++; }   /* off line: neither key */
    f->mode = 1;
    f->recording = 0;
    f->setup_at = 0;
    FAKE_LEAVE();
    return 0;
}

/* A variable's text as the tracker answers it: screen_pixel_coords as four
 * numbers "%f,%f,%f,%f" (the SDK's eyelink_read_request() example), others
 * as set. */
static void fake_el__var_set(const char* name, size_t nl, const char* v) {
    fake_el* f = &fake_el_s;
    char val[200];
    int k;
    if (nl == 0 || nl >= sizeof f->var_name[0]) return;
    if (nl == 19 && strncmp(name, "screen_pixel_coords", 19) == 0) {
        double a[4] = { 0, 0, 0, 0 };
        char* end;
        int i;
        for (i = 0; i < 4; i++) {
            while (*v == ' ' || *v == ',') v++;
            a[i] = strtod(v, &end);
            if (end == v) return;   /* the tracker refuses it: no change */
            v = end;
        }
        snprintf(val, sizeof val, "%f,%f,%f,%f", a[0], a[1], a[2], a[3]);
    } else {
        fake_el__copy(val, sizeof val, v);
    }
    for (k = 0; k < f->var_n; k++)
        if (strlen(f->var_name[k]) == nl && strncmp(f->var_name[k], name, nl) == 0) break;
    if (k == f->var_n) {
        if (f->var_n == 16) return;
        memcpy(f->var_name[k], name, nl);
        f->var_name[k][nl] = '\0';
        f->var_n++;
    }
    fake_el__copy(f->var_val[k], sizeof f->var_val[k], val);
}

static void fake_el__var_get(const char* name, char* out, size_t cap) {
    fake_el* f = &fake_el_s;
    int k;
    for (k = 0; k < f->var_n; k++)
        if (strcmp(f->var_name[k], name) == 0) { fake_el__copy(out, cap, f->var_val[k]); return; }
    if (strcmp(name, "sample_rate") == 0) snprintf(out, cap, "%d", f->rate_hz);
    else if (strcmp(name, "screen_pixel_coords") == 0) fake_el__copy(out, cap, "0.000000,0.000000,1023.000000,767.000000");
    else fake_el__copy(out, cap, "Unknown Variable Name");
}

/* "name = value" or "name value" */
static void fake_el__var_command(const char* text) {
    const char* p = text;
    size_t nl;
    while (*p && *p != ' ' && *p != '=') p++;
    nl = (size_t)(p - text);
    while (*p == ' ') p++;
    if (*p == '=') p++;
    while (*p == ' ') p++;
    if (*p) fake_el__var_set(text, nl, p);
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_send_command)(char* text) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    {
        /* a sample rate does not change while the tracker records */
        int refused = strncmp(text, "bad", 3) == 0 ||
                      (f->rate_rec_lock && f->recording && strncmp(text, "sample_rate", 11) == 0);
        fake_el__copy(f->cmd_last, sizeof f->cmd_last, text);
        if (!refused) fake_el__var_command(text);
        f->cmd_pending = 1;
        f->cmd_at = fake_el__host() + (int64_t)f->cmd_delay_ms * 1000000;
        f->cmd_result = refused ? -1 : 0;
        if (f->n_cmds < 64) {
            fake_el__copy(f->cmds[f->n_cmds], sizeof f->cmds[0], text);
            FAKE_ST(&f->n_cmds, f->n_cmds + 1);   /* a test waits for it */
        }
    }
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_command_result)(void) {
    fake_el* f = &fake_el_s;
    int16_t r = 1000;
    FAKE_ENTER();
    if (f->cmd_pending && fake_el__host() >= f->cmd_at) r = (int16_t)f->cmd_result;
    FAKE_LEAVE();
    return r;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_last_message)(char* buf) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    snprintf(buf, 200, "%s %.150s", f->cmd_result == 0 ? "ok" : "error:", f->cmd_last);
    FAKE_LEAVE();
    return (int16_t)strlen(buf);
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_read_request)(char* text) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    if (strlen(text) + 1 > 244) { FAKE_LEAVE(); return -1; }
    FAKE_ST(&f->var_reads, f->var_reads + 1);   /* a test waits for it */
    fake_el__copy(f->var_last, sizeof f->var_last, text);
    f->var_serial++;
    if (!f->var_naive) f->var_ready = 0;
    if (f->connected && !f->dummy && f->var_fly_n < 8) {
        int k = f->var_fly_n++;
        f->var_fly[k].serial = f->var_serial;
        f->var_fly[k].at = fake_el__host() + (int64_t)f->var_delay_ms * 1000000;
        fake_el__var_get(text, f->var_fly[k].text, sizeof f->var_fly[k].text);
    }
    FAKE_LEAVE();
    return f->connected ? 0 : -1;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_read_reply)(char* buf) {
    fake_el* f = &fake_el_s;
    int64_t now;
    int k = 0, r = 1000;
    FAKE_ENTER();
    now = fake_el__host();
    while (k < f->var_fly_n) {
        if (f->var_fly[k].at > now || FAKE_LD(&f->var_hold)) { k++; continue; }
        if (f->var_naive || f->var_fly[k].serial == f->var_serial) {
            fake_el__copy(f->var_reply, sizeof f->var_reply, f->var_fly[k].text);
            f->var_ready = 1;
        }
        f->var_fly[k] = f->var_fly[--f->var_fly_n];
    }
    if (f->var_ready && !f->dummy) {
        strcpy(buf, f->var_reply);
        if (f->var_naive) f->var_ready = 0;
        r = 0;
    }
    FAKE_LEAVE();
    return (int16_t)r;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_send_message_ex)(uint32_t exectime, char* msg) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    if (f->n_msgs < FAKE_EL_MSGS) {
        /* the entry, then the count: a test thread reads the count first */
        fake_el_msg* m = &f->msgs[f->n_msgs];
        m->host_ns = fake_el__host();
        m->exectime = exectime;
        fake_el__copy(m->text, sizeof m->text, msg);
        FAKE_ST(&f->n_msgs, f->n_msgs + 1);
    }
    FAKE_LEAVE();
    return f->connected ? 0 : -1;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(open_data_file)(char* name) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    fake_el__copy(f->file_name, sizeof f->file_name, name);
    f->file_open = 1;
    f->file_ever = 1;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(close_data_file)(void) {
    FAKE_ENTER();
    fake_el_s.file_open = 0;
    fake_el_s.file_closes++;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int32_t YEYE_ELCALL FAKE_N(receive_data_file)(const char* src, const char* dest, int16_t dest_is_path) {
    fake_el* f = &fake_el_s;
    FILE* fp;
    int i;
    (void)src;
    (void)dest_is_path;
    FAKE_ENTER();
    f->receives++;
    fake_el__copy(f->received_src, sizeof f->received_src, src ? src : "");
    if (!f->file_ever || f->file_open) { FAKE_LEAVE(); return -1; }
    if (f->edf_check_src && src && src[0]) {
        size_t k;
        for (k = 0; src[k] && f->file_name[k]; k++)
            if (tolower((unsigned char)src[k]) != tolower((unsigned char)f->file_name[k])) break;
        if (src[k] || f->file_name[k]) { FAKE_LEAVE(); return -1; }   /* FILE_CANT_OPEN */
    }
    fp = fopen(dest, "wb");
    if (!fp) { FAKE_LEAVE(); return -1; }
    for (i = 0; i < (f->edf_fail ? f->edf_bytes / 2 : f->edf_bytes); i++) fputc((unsigned char)(i * 7), fp);
    fclose(fp);
    FAKE_LEAVE();
    return f->edf_fail ? -2 : f->edf_bytes;   /* -2: FILE_XFER_ABORTED */
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_start_setup)(void) {
    FAKE_ENTER();
    fake_el_s.setup_at = fake_el__host() + 3000000;
    FAKE_LEAVE();
    return 0;
}

static void fake_el__target(int k, int16_t* x, int16_t* y) {
    static const int16_t xs[5] = { 960, 960, 960, 192, 1728 };
    static const int16_t ys[5] = { 540, 108, 972, 540, 540 };
    *x = xs[k % 5];
    *y = ys[k % 5];
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_target_check)(int16_t* x, int16_t* y) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    if (!f->cal_active) { FAKE_LEAVE(); return 0; }
    if (f->cal_kind == 3) { *x = f->drift_x; *y = f->drift_y; }
    else fake_el__target(f->cal_k, x, y);
    FAKE_LEAVE();
    return 1;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_accept_trigger)(void) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    f->accepts++;
    if (f->cal_active) {
        f->cal_k++;
        if (f->cal_kind == 3 || f->cal_k >= f->cal_targets) {
            f->cal_active = 0;
            f->cal_result = 0;
            f->cal_await = f->cal_kind != 3;   /* the result screen */
            f->mode = f->cal_kind == 3 ? 1 : 2;
        }
    }
    FAKE_LEAVE();
    return 0;
}

/* "Reading result resets it to NO_REPLY" (eyelink.h) */
FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_cal_result)(void) {
    int16_t r;
    FAKE_ENTER();
    r = (int16_t)fake_el_s.cal_result;
    fake_el_s.cal_result = 1000;
    FAKE_LEAVE();
    return r;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_cal_message)(char* msg) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    if (f->cal_kind == 2) strcpy(msg, "LEFT GOOD ERROR 0.35 avg. 0.81 max OFFSET 0.10 deg. 3.2,-1.0 pix.");
    else if (f->cal_kind == 3) strcpy(msg, "drift_correction: 0.11 0.02 OFFSET 0.11 deg. 4.0,0.8 pix.");
    else strcpy(msg, "");
    FAKE_LEAVE();
    return (int16_t)strlen(msg);
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_send_keybutton)(uint16_t code, uint16_t mods, int16_t state) {
    fake_el* f = &fake_el_s;
    (void)mods;
    FAKE_ENTER();
    f->keys++;
    if (state == 10 && f->cal_await && (code == 13 || code == 27)) {
        /* the result screen: Enter keeps the result, Escape discards it */
        f->cal_await = 0;
        if (code == 13) f->cal_applied++;
        else f->cal_discards++;
    } else if (state == 10 && (f->mode & 2) && !f->cal_active && (code == 'c' || code == 'v')) {
        f->cal_await = 0;
        f->cal_active = 1;
        f->cal_kind = code == 'c' ? 1 : 2;
        f->cal_k = 0;
        f->cal_result = 1000;
        f->mode = 2 | 8;
    } else if (state == 10 && code == 27 && f->cal_active) {
        f->cal_active = 0;
        f->cal_result = 27;
        f->mode = 2;
    }
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_driftcorr_start)(int16_t x, int16_t y) {
    fake_el* f = &fake_el_s;
    FAKE_ENTER();
    f->cal_active = 1;
    f->cal_kind = 3;
    f->cal_k = 0;
    f->cal_result = 1000;
    f->drift_x = x;
    f->drift_y = y;
    f->mode = 8 | 16;
    FAKE_LEAVE();
    return 0;
}

FAKE_EL_API int16_t YEYE_ELCALL FAKE_N(eyelink_apply_driftcorr)(void) { fake_el_s.applies++; return 0; }

FAKE_EL_API fake_el* fake_el_get_state(void) { return &fake_el_s; }

#if !defined(FAKE_EL_EXPORT)
static void fake_el_fill(yeye_eyelink_fns* t) {
    memset(t, 0, sizeof *t);
#define FAKE_F(n) t->n = FAKE_N(n)
    FAKE_F(open_eyelink_connection); FAKE_F(close_eyelink_connection); FAKE_F(set_eyelink_address);
    FAKE_F(eyelink_is_connected); FAKE_F(eyelink_get_tracker_version); FAKE_F(eyelink_dll_version);
    FAKE_F(eyelink_eye_available); FAKE_F(eyelink_mode_data); FAKE_F(eyelink_get_next_data);
    FAKE_F(eyelink_get_float_data); FAKE_F(eyelink_request_time); FAKE_F(eyelink_read_time);
    FAKE_F(eyelink_tracker_double_usec); FAKE_F(eyelink_reset_data); FAKE_F(eyelink_data_start);
    FAKE_F(eyelink_data_stop); FAKE_F(eyelink_current_mode); FAKE_F(eyelink_abort);
    FAKE_F(eyelink_send_command); FAKE_F(eyelink_command_result); FAKE_F(eyelink_last_message);
    FAKE_F(eyelink_send_message_ex); FAKE_F(open_data_file); FAKE_F(close_data_file);
    FAKE_F(receive_data_file); FAKE_F(eyelink_start_setup); FAKE_F(eyelink_target_check);
    FAKE_F(eyelink_accept_trigger); FAKE_F(eyelink_cal_result); FAKE_F(eyelink_cal_message);
    FAKE_F(eyelink_send_keybutton); FAKE_F(eyelink_driftcorr_start); FAKE_F(eyelink_apply_driftcorr);
    FAKE_F(eyelink_read_request); FAKE_F(eyelink_read_reply);
#undef FAKE_F
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* EYE_FAKE_EYELINK_H */
