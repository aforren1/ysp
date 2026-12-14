/* dpx_fake.h - a fake libdpx for tests/adapt/dpx_test.c.
 *
 * The libdpx functions ysp/dpx.h declares, over a simulated VPixx system:
 * a device clock with a start offset and drift (ppm), round trips with a
 * write and a read leg and jitter, the register cache (Set and Get touch
 * the cache; a write pushes it to the device, an update pushes and reads
 * back), the DIN log written to RAM as 10-byte records, the DOUT value and
 * schedule with a log of every edge on the device clock, the marker, the
 * video sync, Pixel Mode, pixel sync, video mode, CLUT, the PROPixx
 * sequencer and orientation with firmware checks, unplug, replug and a
 * frozen clock.
 *
 * In the test (YDPXFAKE_API static, the default) the functions are
 * static and ydpxfake_fill() puts them in a ydpx_lib. Built as a shared
 * library (dpx_fake_lib.c) they are exported under libdpx's names, with
 * ydpxfake_ctl() to reach the state; YDPXFAKE_OMIT_NANOTIME leaves out
 * DPxGetNanoTime, a required function, for the loader's failure path.
 * Host time comes from ctl->host_now (the test's clock) or the monotonic
 * clock; ctl->advance moves a virtual clock by each leg (NULL: legs take
 * no time). Not thread-safe: ysp/dpx.h calls it under its libdpx lock,
 * and the test changes the state inside ydpx_with() or in manual mode.
 */
#ifndef YDPXFAKE_H
#define YDPXFAKE_H

#include <stdint.h>
#include <string.h>
#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#else
    #include <time.h>
#endif

#ifndef YDPXFAKE_API
#define YDPXFAKE_API static
#endif

#define YDPXFAKE_RAM   (16u << 20)
#define YDPXFAKE_DOUT_LOG 256

typedef struct ydpxfake_edge {
    uint64_t device_ns;
    uint32_t value;      /* DOUT after the edge, 24 bits                     */
    int      sched;      /* 1 from the schedule, 0 from a value write        */
} ydpxfake_edge;

typedef struct ydpxfake {
    /* the host clock and the round trip */
    int64_t  (*host_now)(void* ctx);       /* NULL = the monotonic clock     */
    void     (*advance)(void* ctx, int64_t ns);
    void*    clock_ctx;
    int64_t  boot_host;      /* host time of the device's power-up            */
    int64_t  dev_start_ns;   /* the device clock at boot_host                 */
    double   ppm;            /* the device clock runs fast by this            */
    int64_t  write_ns, read_ns;   /* the two legs of a round trip              */
    int64_t  jitter_ns;      /* 0 .. jitter added to each leg                 */
    uint32_t rng;
    int64_t  vsync_period_ns;     /* host ns; 0 = 8333333                      */
    int64_t  busy_until;     /* a vsync write holds the next round trip       */
    /* the system */
    int      server, present, open, frozen, ready_zero_when_unplugged;
    int      error;
    unsigned models;         /* 1 << YDPX_MODEL_* present                     */
    int      selected;       /* the user's devsel (libdpx's dpxUsrDevsel)     */
    int      sys_sel;        /* dpxSysDevsel: -2 after a failed select         */
    unsigned select_errors;  /* the lines libdpx would print to stderr         */
    unsigned pixel_b_refused;   /* Pixel Mode B calls with no DATAPixx3       */
    unsigned pixel_refused;  /* RGB or GB calls outside devsel 20 to 59     */
    unsigned pixel_undocumented;   /* RGB or GB calls libdpx.h does not document */
    unsigned serial_oob;     /* DPxGetSerialNumber() read outside the table    */
    uint32_t din_torn;       /* bytes of a record being written: the write
                              * address read back is inside it                */
    int      in_leg;
    int64_t  open_ns;        /* DPxOpen() takes this long ...                 */
    int      open_slow;      /* ... for this many calls                       */
    int      not_ready;      /* DPxIsReady() 0, the device still in the table */
    unsigned overlaps;       /* round-trip legs of two callers at once        */
    unsigned fw[9];
    int      part[9];
    char     serial[9][64];
    unsigned ram_size;
    unsigned accept_pixel;   /* 1 RGB, 2 GB, 4 B: what the device takes        */
    unsigned accept_vid;     /* 1 << mode                                      */
    uint64_t frozen_ns;
    /* the cache (c_) and the device (d_) */
    int      c_marker_req, c_sched_start;
    uint64_t c_nano, c_marker;
    uint32_t c_din_wr, c_din_value;
    uint32_t c_dout_value, d_dout_value;
    uint64_t d_marker;
    int      din_log_events, din_log_timetags, din_debounce;
    uint32_t din_base, din_size, din_wr;
    uint32_t din_value;      /* the pins now                                   */
    uint32_t c_din_dir, d_din_dir, c_din_out, d_din_out;
    uint32_t c_dout_base, c_dout_size;
    uint32_t c_sched_onset, c_sched_rate, c_sched_count;
    int      c_sched_units, sched_running;
    int      c_pixel, d_pixel;          /* bits: 1 RGB, 2 GB, 4 B            */
    int      c_psync_line, d_psync_line, c_psync_single, d_psync_single, c_psync_blank, d_psync_blank;
    int      c_vid, d_vid;
    int      c_seq, d_seq;
    int      c_rear, d_rear, c_ceiling, d_ceiling;
    uint16_t clut[768];
    int      clut_writes;
    /* what happened */
    ydpxfake_edge dout[YDPXFAKE_DOUT_LOG];
    int      n_dout;
    uint64_t rt_update, rt_write, rt_vsync, rt_read, rt_wram, rt_open, rt_clut;
    uint64_t opens, closes, calls;
    uint64_t last_vsync_ns;  /* device time of the last vsync write's sync     */
    unsigned char ram[YDPXFAKE_RAM];
} ydpxfake;

static ydpxfake ydpxfake_g;

#ifndef YDPXFAKE_CTL_API
#define YDPXFAKE_CTL_API static inline
#endif
YDPXFAKE_CTL_API ydpxfake* ydpxfake_ctl(void) { return &ydpxfake_g; }

static int64_t ydpxfake__mono(void) {
#if defined(_WIN32)
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (int64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
#endif
}

static int64_t ydpxfake__now(void) {
    ydpxfake* f = &ydpxfake_g;
    return f->host_now ? f->host_now(f->clock_ctx) : ydpxfake__mono();
}

/* A leg of a round trip. libdpx has one global state, so two legs at
 * once mean a caller left out the lock: counted in overlaps. */
static void ydpxfake__wait(int64_t ns) {
    ydpxfake* f = &ydpxfake_g;
    if (f->in_leg) f->overlaps++;
    f->in_leg = 1;
    if (ns > 0 && f->advance) f->advance(f->clock_ctx, ns);
    f->in_leg = 0;
}

static int64_t ydpxfake__leg(int64_t base) {
    ydpxfake* f = &ydpxfake_g;
    int64_t j = 0;
    if (f->jitter_ns > 0) {
        f->rng = f->rng * 1664525u + 1013904223u;
        j = (int64_t)((f->rng >> 8) % (uint32_t)(f->jitter_ns + 1));
    }
    return base + j;
}

/* The device clock at a host time. */
static uint64_t ydpxfake_device_ns(int64_t host) {
    ydpxfake* f = &ydpxfake_g;
    double d = (double)(host - f->boot_host) * (1.0 + f->ppm * 1e-6);
    if (f->frozen) return f->frozen_ns;
    return (uint64_t)(f->dev_start_ns + (int64_t)d);
}

/* The host time of a device time (the truth a test checks a map against). */
static inline int64_t ydpxfake_host_of(uint64_t dev_ns) {
    ydpxfake* f = &ydpxfake_g;
    double d = (double)((int64_t)dev_ns - f->dev_start_ns) / (1.0 + f->ppm * 1e-6);
    return f->boot_host + (int64_t)(d + (d < 0 ? -0.5 : 0.5));
}

static void ydpxfake__le16(unsigned char* p, unsigned v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}

static unsigned ydpxfake__rd16(uint32_t a) {
    ydpxfake* f = &ydpxfake_g;
    if (a + 2 > YDPXFAKE_RAM) return 0;
    return (unsigned)f->ram[a] | ((unsigned)f->ram[a + 1] << 8);
}

static void ydpxfake__dout_edge(uint64_t t, uint32_t v, int sched) {
    ydpxfake* f = &ydpxfake_g;
    if (f->n_dout < YDPXFAKE_DOUT_LOG) {
        f->dout[f->n_dout].device_ns = t;
        f->dout[f->n_dout].value = v;
        f->dout[f->n_dout].sched = sched;
        f->n_dout++;
    }
}

/* A DIN transition at a host time: the pins change, and with the log on a
 * record goes to RAM. */
static inline void ydpxfake_din_at(int64_t host, uint32_t datum) {
    ydpxfake* f = &ydpxfake_g;
    uint64_t t = ydpxfake_device_ns(host);
    int i;
    f->din_value = datum & 0xFFFFFFu;
    if (!f->din_log_events || !f->din_log_timetags || !f->din_size || !f->present) return;
    for (i = 0; i < 8; i++) f->ram[f->din_wr + (uint32_t)i] = (unsigned char)((t >> (8 * i)) & 0xFFu);
    ydpxfake__le16(f->ram + f->din_wr + 8, datum & 0xFFFFu);
    f->din_wr += 10;
    if (f->din_wr >= f->din_base + f->din_size) f->din_wr = f->din_base;
}

/* The cache to the device at host time t (a write's effect). */
static void ydpxfake__apply(int64_t t) {
    ydpxfake* f = &ydpxfake_g;
    uint64_t dn = ydpxfake_device_ns(t);
    if (f->c_dout_value != f->d_dout_value) {
        f->d_dout_value = f->c_dout_value;
        ydpxfake__dout_edge(dn, f->d_dout_value, 0);
    }
    if (f->c_sched_start) {
        uint32_t a = f->c_dout_base;
        uint32_t n = f->c_sched_count ? f->c_sched_count : 1;
        uint32_t k;
        uint64_t period = f->c_sched_units == 0x20 ? f->c_sched_rate : 0;
        for (k = 0; k < n && period; k++) {
            uint32_t v = ydpxfake__rd16(a);
            /* the schedule drives DOUT 15:0 only */
            f->d_dout_value = (f->d_dout_value & 0xFF0000u) | v;
            ydpxfake__dout_edge(dn + f->c_sched_onset + (uint64_t)k * period, f->d_dout_value, 1);
            a += 2;
            if (a >= f->c_dout_base + f->c_dout_size) a = f->c_dout_base;
        }
        f->c_dout_value = f->d_dout_value;
        f->c_sched_start = 0;
        f->sched_running = 0;
    }
    if (f->c_marker_req) { f->d_marker = dn; f->c_marker_req = 0; }
    f->d_din_dir = f->c_din_dir;
    f->d_din_out = f->c_din_out;
    {
        int p = f->c_pixel & (int)f->accept_pixel;
        f->d_pixel = p;
    }
    f->d_psync_line = f->c_psync_line;
    f->d_psync_single = f->c_psync_single;
    f->d_psync_blank = f->c_psync_blank;
    if (f->accept_vid & (1u << (f->c_vid & 31))) f->d_vid = f->c_vid;
    f->d_rear = f->c_rear;
    f->d_ceiling = f->c_ceiling;
}

static void ydpxfake__readback(int64_t t) {
    ydpxfake* f = &ydpxfake_g;
    f->c_nano = ydpxfake_device_ns(t);
    f->c_marker = f->d_marker;
    f->c_din_wr = f->din_wr + f->din_torn;
    if (f->din_size && f->c_din_wr >= f->din_base + f->din_size) f->c_din_wr -= f->din_size;
    f->c_din_value = f->din_value;
    f->c_dout_value = f->d_dout_value;
    f->c_din_dir = f->d_din_dir;
    f->c_din_out = f->d_din_out;
    f->c_pixel = f->d_pixel;
    f->c_psync_line = f->d_psync_line;
    f->c_psync_single = f->d_psync_single;
    f->c_psync_blank = f->d_psync_blank;
    f->c_vid = f->d_vid;
    f->c_seq = f->d_seq;
    f->c_rear = f->d_rear;
    f->c_ceiling = f->d_ceiling;
}

/* The start of a round trip: a held vsync write first, then the device
 * there. 0 when the device answers. */
static int ydpxfake__trip_begin(void) {
    ydpxfake* f = &ydpxfake_g;
    int64_t now;
    f->calls++;
    if (!f->open) return -1;
    if (!f->present) { f->error = -1001; return -1; }
    now = ydpxfake__now();
    if (f->busy_until > now) ydpxfake__wait(f->busy_until - now);
    f->busy_until = 0;
    return 0;
}

static unsigned ydpxfake__min_rev(int prog) {
    switch (prog) {
    case 0x00: return 6;  case 0x10: return 6;  case 0x20: return 9;  case 0x30: return 10;
    case 0x40: return 10; case 0x50: return 11; case 0x60: return 24; case 0x90: return 26;
    case 0xA0: return 26; case 0xB0: return 6;  default: return 1000;
    }
}

static int ydpxfake__present(int devsel) {
    ydpxfake* f = &ydpxfake_g;
    return f->open && devsel >= 10 && devsel % 10 == 0 && devsel / 10 <= 8 && (f->models & (1u << (devsel / 10)));
}

/* As libdpx's register getters: the system selection from the user's,
 * -2 when that device is absent (then they read 0). */
static int ydpxfake__sel_model(void) {
    ydpxfake* f = &ydpxfake_g;
    if (ydpxfake__present(f->selected)) {
        f->sys_sel = f->selected;
        return f->selected / 10;
    }
    f->sys_sel = -2;
    return 0;
}

/* --- libdpx ----------------------------------------------------------------------- */

YDPXFAKE_API int DPxOpen(void) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    f->rt_open++;
    if (f->open_slow > 0) {
        f->open_slow--;
        ydpxfake__wait(f->open_ns);
    }
    if (!f->server || !f->present) return -2;
    f->open = 1;
    f->opens++;
    f->error = 0;
    f->selected = -1;
    f->sys_sel = -2;
    return 0;
}
YDPXFAKE_API void DPxClose(void) { ydpxfake_g.calls++; ydpxfake_g.open = 0; ydpxfake_g.closes++; }
YDPXFAKE_API int DPxIsReady(void) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    if (!f->present && f->ready_zero_when_unplugged) return 0;
    return f->open && !f->not_ready;
}
YDPXFAKE_API int DPxGetError(void) { ydpxfake_g.calls++; return ydpxfake_g.error; }
YDPXFAKE_API void DPxClearError(void) { ydpxfake_g.calls++; ydpxfake_g.error = 0; }
YDPXFAKE_API int DPxIsConnectedToServer(void) { ydpxfake_g.calls++; return ydpxfake_g.server; }
/* libdpx 2024-10-23 (disassembled): an absent device prints "ERROR:
 * Invalid device for current operation" to stderr, sets the error to
 * -1012, keeps the absent devsel as the user's selection and leaves the
 * system selection at -2; a devsel out of range prints, sets -1011 and
 * changes nothing. */
YDPXFAKE_API int DPxSelectDevice(int devsel) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    if (devsel < -1 || devsel >= 90) {
        f->select_errors++;
        f->error = -1011;
        return 0;
    }
    f->selected = devsel;
    f->sys_sel = -2;
    if (devsel == -1) {
        int m;
        for (m = 1; m <= 8; m++)
            if (ydpxfake__present(10 * m)) { f->sys_sel = 10 * m; break; }
        return 0;
    }
    if (ydpxfake__present(devsel)) {
        f->sys_sel = devsel;
        return 1;
    }
    f->select_errors++;
    f->error = -1012;
    return 0;
}
/* A table look-up: no message, no error, no selection. */
YDPXFAKE_API int DPxDetectDevice(int devsel) {
    ydpxfake_g.calls++;
    return ydpxfake__present(devsel);
}
YDPXFAKE_API void DPxWriteRegCache(void) {
    ydpxfake* f = &ydpxfake_g;
    int64_t t;
    if (ydpxfake__trip_begin()) return;
    f->rt_write++;
    ydpxfake__wait(ydpxfake__leg(f->write_ns));
    t = ydpxfake__now();
    ydpxfake__apply(t);
    ydpxfake__wait(ydpxfake__leg(f->read_ns));   /* the acknowledgment */
}
YDPXFAKE_API void DPxUpdateRegCache(void) {
    ydpxfake* f = &ydpxfake_g;
    int64_t t;
    if (ydpxfake__trip_begin()) return;
    f->rt_update++;
    ydpxfake__wait(ydpxfake__leg(f->write_ns));
    t = ydpxfake__now();
    ydpxfake__apply(t);
    ydpxfake__readback(t);
    ydpxfake__wait(ydpxfake__leg(f->read_ns));
}
YDPXFAKE_API void DPxWriteRegCacheAfterVideoSync(void) {
    ydpxfake* f = &ydpxfake_g;
    int64_t t, period, k, tv;
    if (ydpxfake__trip_begin()) return;
    f->rt_vsync++;
    ydpxfake__wait(ydpxfake__leg(f->write_ns));
    t = ydpxfake__now();
    period = f->vsync_period_ns > 0 ? f->vsync_period_ns : 8333333;
    k = (t - f->boot_host) / period + 1;
    tv = f->boot_host + k * period;
    ydpxfake__apply(tv);
    f->last_vsync_ns = ydpxfake_device_ns(tv);
    f->busy_until = tv;
}
YDPXFAKE_API void DPxGetNanoTime(unsigned* hi, unsigned* lo);
#if !defined(YDPXFAKE_OMIT_NANOTIME)
YDPXFAKE_API void DPxGetNanoTime(unsigned* hi, unsigned* lo) {
    ydpxfake_g.calls++;
    *hi = (unsigned)(ydpxfake_g.c_nano >> 32);
    *lo = (unsigned)(ydpxfake_g.c_nano & 0xFFFFFFFFu);
}
#endif
YDPXFAKE_API void DPxSetMarker(void) { ydpxfake_g.calls++; ydpxfake_g.c_marker_req = 1; }
YDPXFAKE_API void DPxGetNanoMarker(unsigned* hi, unsigned* lo) {
    ydpxfake_g.calls++;
    *hi = (unsigned)(ydpxfake_g.c_marker >> 32);
    *lo = (unsigned)(ydpxfake_g.c_marker & 0xFFFFFFFFu);
}
YDPXFAKE_API void DPxReadRam(unsigned address, unsigned length, void* buffer) {
    ydpxfake* f = &ydpxfake_g;
    if (ydpxfake__trip_begin()) return;
    f->rt_read++;
    ydpxfake__wait(ydpxfake__leg(f->write_ns));
    if ((uint64_t)address + length <= YDPXFAKE_RAM) memcpy(buffer, f->ram + address, length);
    else f->error = -1002;
    ydpxfake__wait(ydpxfake__leg(f->read_ns));
}
YDPXFAKE_API void DPxWriteRam(unsigned address, unsigned length, const void* buffer) {
    ydpxfake* f = &ydpxfake_g;
    if (ydpxfake__trip_begin()) return;
    f->rt_wram++;
    ydpxfake__wait(ydpxfake__leg(f->write_ns));
    if ((uint64_t)address + length <= YDPXFAKE_RAM) memcpy(f->ram + address, buffer, length);
    else f->error = -1003;
    ydpxfake__wait(ydpxfake__leg(f->read_ns));
}
YDPXFAKE_API unsigned DPxGetRamSize(void) { ydpxfake_g.calls++; return ydpxfake_g.ram_size; }
YDPXFAKE_API int DPxGetPartNumber(void) { ydpxfake_g.calls++; return ydpxfake_g.part[ydpxfake__sel_model() % 9]; }
YDPXFAKE_API unsigned DPxGetFirmwareRev(void) { ydpxfake_g.calls++; return ydpxfake_g.fw[ydpxfake__sel_model() % 9]; }
/* libdpx indexes its table by the system selection with no check. */
YDPXFAKE_API const char* DPxGetSerialNumber(void) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    if (f->sys_sel < 10 || f->sys_sel > 80) {
        f->serial_oob++;
        return "OOB";
    }
    return f->serial[f->sys_sel / 10];
}
YDPXFAKE_API void DPxEnableDinLogTimetags(void) { ydpxfake_g.calls++; ydpxfake_g.din_log_timetags = 1; }
YDPXFAKE_API void DPxEnableDinLogEvents(void) { ydpxfake_g.calls++; ydpxfake_g.din_log_events = 1; }
YDPXFAKE_API void DPxDisableDinLogEvents(void) { ydpxfake_g.calls++; ydpxfake_g.din_log_events = 0; }
YDPXFAKE_API void DPxSetDinBuff(unsigned addr, unsigned size) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    f->din_base = addr;
    f->din_size = size;
    f->din_wr = addr;
    f->c_din_wr = addr;
}
YDPXFAKE_API unsigned DPxGetDinBuffWriteAddr(void) { ydpxfake_g.calls++; return ydpxfake_g.c_din_wr; }
YDPXFAKE_API int DPxGetDinValue(void) { ydpxfake_g.calls++; return (int)ydpxfake_g.c_din_value; }
YDPXFAKE_API void DPxSetDinDataDir(int mask) { ydpxfake_g.calls++; ydpxfake_g.c_din_dir = (uint32_t)mask & 0xFFFFFFu; }
YDPXFAKE_API int DPxGetDinDataDir(void) { ydpxfake_g.calls++; return (int)ydpxfake_g.c_din_dir; }
YDPXFAKE_API void DPxSetDinDataOut(int data) { ydpxfake_g.calls++; ydpxfake_g.c_din_out = (uint32_t)data & 0xFFFFFFu; }
YDPXFAKE_API int DPxGetDinDataOut(void) { ydpxfake_g.calls++; return (int)ydpxfake_g.c_din_out; }
YDPXFAKE_API void DPxEnableDinDebounce(void) { ydpxfake_g.calls++; ydpxfake_g.din_debounce = 1; }
YDPXFAKE_API void DPxDisableDinDebounce(void) { ydpxfake_g.calls++; ydpxfake_g.din_debounce = 0; }
YDPXFAKE_API void DPxSetDoutValue(int value, int mask) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    f->c_dout_value = (f->c_dout_value & ~(uint32_t)mask) | ((uint32_t)value & (uint32_t)mask);
    f->c_dout_value &= 0xFFFFFFu;
}
YDPXFAKE_API int DPxGetDoutValue(void) { ydpxfake_g.calls++; return (int)ydpxfake_g.c_dout_value; }
YDPXFAKE_API void DPxSetDoutBuff(unsigned addr, unsigned size) {
    ydpxfake_g.calls++;
    ydpxfake_g.c_dout_base = addr;
    ydpxfake_g.c_dout_size = size;
}
YDPXFAKE_API void DPxSetDoutSched(unsigned onset, unsigned rate, int units, unsigned count) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    f->c_sched_onset = onset;
    f->c_sched_rate = rate;
    f->c_sched_units = units;
    f->c_sched_count = count;
}
YDPXFAKE_API void DPxStartDoutSched(void) { ydpxfake_g.calls++; ydpxfake_g.c_sched_start = 1; }
YDPXFAKE_API void DPxStopDoutSched(void) { ydpxfake_g.calls++; ydpxfake_g.c_sched_start = 0; }
/* libdpx 2024-10-23 (disassembled): the six RGB and GB functions act on
 * the user's devsel only in 20 to 59 (DATAPixx2, DATAPixx3, VIEWPixx,
 * PROPixx controller; a SIMD range test), or with devsel -1 on the first
 * present of 50, 20, 30, 40. Otherwise (a DATAPixx, devsel 10, too) they
 * print "Invalid device for current operation", set -1012 and leave the
 * system selection at -2. A call that acts where libdpx.h does not
 * document the mode (VIEWPixx rev < 31 for RGB, < 48 for GB) is counted,
 * so the tests see that the header keeps to the table. */
static int ydpxfake__pixel_sel(int gb) {
    ydpxfake* f = &ydpxfake_g;
    int d = f->selected;
    f->calls++;
    f->sys_sel = -2;
    if (d == -1) {
        static const int order[4] = { 50, 20, 30, 40 };
        int i;
        for (i = 0; i < 4 && d == -1; i++)
            if (ydpxfake__present(order[i])) d = order[i];
    }
    if (d < 20 || d > 59 || !ydpxfake__present(d)) {
        f->select_errors++;
        f->error = -1012;
        f->pixel_refused++;
        return 0;
    }
    f->sys_sel = d;
    if (d == 40 && f->fw[4] < (gb ? 48u : 31u)) f->pixel_undocumented++;
    return 1;
}
YDPXFAKE_API void DPxEnableDoutPixelMode(void) { if (ydpxfake__pixel_sel(0)) ydpxfake_g.c_pixel |= 1; }
YDPXFAKE_API void DPxDisableDoutPixelMode(void) { if (ydpxfake__pixel_sel(0)) ydpxfake_g.c_pixel &= ~1; }
YDPXFAKE_API int DPxIsDoutPixelMode(void) { return ydpxfake__pixel_sel(0) ? ydpxfake_g.c_pixel & 1 : 0; }
YDPXFAKE_API void DPxEnableDoutPixelModeGB(void) { if (ydpxfake__pixel_sel(1)) ydpxfake_g.c_pixel |= 2; }
YDPXFAKE_API void DPxDisableDoutPixelModeGB(void) { if (ydpxfake__pixel_sel(1)) ydpxfake_g.c_pixel &= ~2; }
YDPXFAKE_API int DPxIsDoutPixelModeGB(void) { return ydpxfake__pixel_sel(1) ? (ydpxfake_g.c_pixel >> 1) & 1 : 0; }
/* libdpx 2024-10-23 (disassembled): the Pixel Mode B functions select the
 * DATAPixx3 themselves (devsel 30), whatever the user selected; without
 * one they print "Invalid device for current operation", set -1012 and
 * leave the system selection at -2. */
static int ydpxfake__dp3(void) {
    ydpxfake* f = &ydpxfake_g;
    f->calls++;
    if (ydpxfake__present(30)) {
        f->sys_sel = 30;
        return 1;
    }
    f->select_errors++;
    f->error = -1012;
    f->sys_sel = -2;
    f->pixel_b_refused++;
    return 0;
}
YDPXFAKE_API void DPxEnableDoutPixelModeB(void) { if (ydpxfake__dp3()) ydpxfake_g.c_pixel |= 4; }
YDPXFAKE_API void DPxDisableDoutPixelModeB(void) { if (ydpxfake__dp3()) ydpxfake_g.c_pixel &= ~4; }
YDPXFAKE_API int DPxIsDoutPixelModeB(void) { return ydpxfake__dp3() ? (ydpxfake_g.c_pixel >> 2) & 1 : 0; }
YDPXFAKE_API void DPxSetVidPsyncRasterLine(int line) { ydpxfake_g.calls++; ydpxfake_g.c_psync_line = line; }
YDPXFAKE_API int DPxGetVidPsyncRasterLine(void) { ydpxfake_g.calls++; return ydpxfake_g.c_psync_line; }
YDPXFAKE_API void DPxEnableVidPsyncSingleLine(void) { ydpxfake_g.calls++; ydpxfake_g.c_psync_single = 1; }
YDPXFAKE_API void DPxDisableVidPsyncSingleLine(void) { ydpxfake_g.calls++; ydpxfake_g.c_psync_single = 0; }
YDPXFAKE_API int DPxIsVidPsyncSingleLine(void) { ydpxfake_g.calls++; return ydpxfake_g.c_psync_single; }
YDPXFAKE_API void DPxEnableVidPsyncBlankLine(void) { ydpxfake_g.calls++; ydpxfake_g.c_psync_blank = 1; }
YDPXFAKE_API void DPxDisableVidPsyncBlankLine(void) { ydpxfake_g.calls++; ydpxfake_g.c_psync_blank = 0; }
YDPXFAKE_API int DPxIsVidPsyncBlankLine(void) { ydpxfake_g.calls++; return ydpxfake_g.c_psync_blank; }
YDPXFAKE_API void DPxSetVidMode(int mode) { ydpxfake_g.calls++; ydpxfake_g.c_vid = mode; }
YDPXFAKE_API int DPxGetVidMode(void) { ydpxfake_g.calls++; return ydpxfake_g.c_vid; }
YDPXFAKE_API void DPxSetVidClut(uint16_t* clut) {
    ydpxfake* f = &ydpxfake_g;
    if (ydpxfake__trip_begin()) return;
    f->rt_clut++;
    memcpy(f->clut, clut, sizeof f->clut);
    f->clut_writes++;
}
YDPXFAKE_API unsigned DPxGetVidVPeriod(void) {
    ydpxfake_g.calls++;
    return (unsigned)(ydpxfake_g.vsync_period_ns > 0 ? ydpxfake_g.vsync_period_ns : 8333333);
}
YDPXFAKE_API int DPxGetVidHActive(void) { ydpxfake_g.calls++; return 1920; }
YDPXFAKE_API int DPxGetVidVActive(void) { ydpxfake_g.calls++; return 1080; }
YDPXFAKE_API int DPxGetVidVTotal(void) { ydpxfake_g.calls++; return 1125; }
YDPXFAKE_API void DPxSetPPxDlpSeqPgrm(int program) {
    ydpxfake* f = &ydpxfake_g;
    /* libdpx.h: contains an implicit DPxUpdateRegCache() */
    if (ydpxfake__trip_begin()) return;
    f->rt_update++;
    if (ydpxfake__sel_model() == 6 && f->fw[6] >= ydpxfake__min_rev(program)) f->d_seq = program;
    ydpxfake__apply(ydpxfake__now());
    ydpxfake__readback(ydpxfake__now());
}
YDPXFAKE_API int DPxGetPPxDlpSeqPgrm(void) { ydpxfake_g.calls++; return ydpxfake_g.c_seq; }
YDPXFAKE_API void DPxEnablePPxRearProjection(void) { ydpxfake_g.calls++; ydpxfake_g.c_rear = 1; }
YDPXFAKE_API void DPxDisablePPxRearProjection(void) { ydpxfake_g.calls++; ydpxfake_g.c_rear = 0; }
YDPXFAKE_API int DPxIsPPxRearProjection(void) { ydpxfake_g.calls++; return ydpxfake_g.c_rear; }
YDPXFAKE_API void DPxEnablePPxCeilingMount(void) { ydpxfake_g.calls++; ydpxfake_g.c_ceiling = 1; }
YDPXFAKE_API void DPxDisablePPxCeilingMount(void) { ydpxfake_g.calls++; ydpxfake_g.c_ceiling = 0; }
YDPXFAKE_API int DPxIsPPxCeilingMount(void) { ydpxfake_g.calls++; return ydpxfake_g.c_ceiling; }

/* A system: a DATAPixx3 with a PROPixx and a TRACKPixx, everything
 * accepted, the clock offset and drifting. */
static inline void ydpxfake_reset(void) {
    ydpxfake* f = &ydpxfake_g;
    memset(f, 0, sizeof *f);
    f->server = 1;
    f->present = 1;
    f->models = (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7);
    f->fw[3] = 30; f->fw[5] = 50; f->fw[6] = 60; f->fw[7] = 20;
    f->part[3] = 3000; f->part[5] = 5000; f->part[6] = 6000; f->part[7] = 7000;
    memcpy(f->serial[3], "DP3-123456", 11);
    memcpy(f->serial[5], "PPC-5", 6);
    memcpy(f->serial[6], "PPX-6", 6);
    memcpy(f->serial[7], "TPX-7", 6);
    f->ram_size = YDPXFAKE_RAM;
    f->accept_pixel = 7;
    f->accept_vid = 0xFFFFFFFFu;
    f->dev_start_ns = 123456789012LL;
    f->rng = 12345u;
    f->selected = -1;
    f->sys_sel = -2;
}

#if defined(YSP_DPX_H_INCLUDED) && !defined(YDPXFAKE_NO_FILL)
/* The fake's functions into a table, then ydpx_lib_init(). */
static bool ydpxfake_fill(ydpx_lib* L) {
    memset(L, 0, sizeof *L);
    L->Open = DPxOpen; L->Close = DPxClose; L->IsReady = DPxIsReady; L->GetError = DPxGetError;
    L->ClearError = DPxClearError; L->IsConnectedToServer = DPxIsConnectedToServer;
    L->SelectDevice = DPxSelectDevice; L->DetectDevice = DPxDetectDevice; L->UpdateRegCache = DPxUpdateRegCache;
    L->WriteRegCache = DPxWriteRegCache; L->WriteRegCacheAfterVideoSync = DPxWriteRegCacheAfterVideoSync;
    L->GetNanoTime = DPxGetNanoTime; L->SetMarker = DPxSetMarker; L->GetNanoMarker = DPxGetNanoMarker;
    L->ReadRam = DPxReadRam; L->WriteRam = DPxWriteRam; L->GetRamSize = DPxGetRamSize;
    L->GetPartNumber = DPxGetPartNumber; L->GetFirmwareRev = DPxGetFirmwareRev;
    L->EnableDinLogTimetags = DPxEnableDinLogTimetags; L->EnableDinLogEvents = DPxEnableDinLogEvents;
    L->DisableDinLogEvents = DPxDisableDinLogEvents; L->SetDinBuff = DPxSetDinBuff;
    L->GetDinBuffWriteAddr = DPxGetDinBuffWriteAddr; L->GetDinValue = DPxGetDinValue;
    L->SetDinDataDir = DPxSetDinDataDir; L->GetDinDataDir = DPxGetDinDataDir; L->SetDinDataOut = DPxSetDinDataOut;
    L->GetDinDataOut = DPxGetDinDataOut; L->EnableDinDebounce = DPxEnableDinDebounce;
    L->DisableDinDebounce = DPxDisableDinDebounce; L->SetDoutValue = DPxSetDoutValue;
    L->GetDoutValue = DPxGetDoutValue; L->SetDoutBuff = DPxSetDoutBuff; L->SetDoutSched = DPxSetDoutSched;
    L->StartDoutSched = DPxStartDoutSched; L->StopDoutSched = DPxStopDoutSched;
    L->EnableDoutPixelMode = DPxEnableDoutPixelMode; L->DisableDoutPixelMode = DPxDisableDoutPixelMode;
    L->IsDoutPixelMode = DPxIsDoutPixelMode; L->EnableDoutPixelModeGB = DPxEnableDoutPixelModeGB;
    L->DisableDoutPixelModeGB = DPxDisableDoutPixelModeGB; L->IsDoutPixelModeGB = DPxIsDoutPixelModeGB;
    L->EnableDoutPixelModeB = DPxEnableDoutPixelModeB; L->DisableDoutPixelModeB = DPxDisableDoutPixelModeB;
    L->IsDoutPixelModeB = DPxIsDoutPixelModeB; L->SetVidPsyncRasterLine = DPxSetVidPsyncRasterLine;
    L->GetVidPsyncRasterLine = DPxGetVidPsyncRasterLine; L->EnableVidPsyncSingleLine = DPxEnableVidPsyncSingleLine;
    L->DisableVidPsyncSingleLine = DPxDisableVidPsyncSingleLine; L->IsVidPsyncSingleLine = DPxIsVidPsyncSingleLine;
    L->EnableVidPsyncBlankLine = DPxEnableVidPsyncBlankLine; L->DisableVidPsyncBlankLine = DPxDisableVidPsyncBlankLine;
    L->IsVidPsyncBlankLine = DPxIsVidPsyncBlankLine; L->SetVidMode = DPxSetVidMode; L->GetVidMode = DPxGetVidMode;
    L->SetVidClut = DPxSetVidClut; L->GetVidVPeriod = DPxGetVidVPeriod; L->GetVidHActive = DPxGetVidHActive;
    L->GetVidVActive = DPxGetVidVActive; L->GetVidVTotal = DPxGetVidVTotal; L->SetPPxDlpSeqPgrm = DPxSetPPxDlpSeqPgrm;
    L->GetPPxDlpSeqPgrm = DPxGetPPxDlpSeqPgrm; L->EnablePPxRearProjection = DPxEnablePPxRearProjection;
    L->DisablePPxRearProjection = DPxDisablePPxRearProjection; L->IsPPxRearProjection = DPxIsPPxRearProjection;
    L->EnablePPxCeilingMount = DPxEnablePPxCeilingMount; L->DisablePPxCeilingMount = DPxDisablePPxCeilingMount;
    L->IsPPxCeilingMount = DPxIsPPxCeilingMount; L->GetSerialNumber = DPxGetSerialNumber;
    return ydpx_lib_init(L);
}
#endif

#endif /* YDPXFAKE_H */
