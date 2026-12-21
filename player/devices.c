/* player/devices.c - eye trackers (ysp/eye.h) and VPixx devices (ysp/dpx.h)
 * as roles of a real run (docs/player.md, "How-to: use an eye tracker or a
 * VPixx device").
 *
 * A role that the rig profile binds to one of these families is not a
 * ysp/device.h instance: yrig_open_device() refuses it and names the
 * header. Here the profile's glue fills the header's desc, and the role
 * gets what a box role gets: its events on the screen's input bridge, a
 * trigger channel when it is an output, its records in the player's ring,
 * the same role index. An eye tracker adds a stream of its samples.
 *
 * A family is one row of pl_families: its name in the rig profile and the
 * header that opens it. The header's own desc comes from ysp/rigfile.h's
 * glue, which picks the backend by family, so a new eye family that the
 * glue knows is one row here.
 *
 * An EyeLink role also gets the tracker's own file (EDF): opened on the
 * Host PC before the recording starts, closed at the end and copied into
 * the data set, with its size and SHA-256 in session.json (pl_xdev_edf()).
 */
#include "player.h"
#include "ysp/eye.h"
#include "ysp/dpx.h"
/* again, after ysp/eye.h and ysp/dpx.h: yrig_eye_desc(), yrig_dpx_desc(),
 * yrig_dpx_setup() (ysp/rigfile.h, GLUE) */
#include "ysp/rigfile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_MSC_VER)
#include <intrin.h>
static long pl_xa_add(long* x, long v) { return _InterlockedExchangeAdd((volatile long*)x, v) + v; }
static long pl_xa_ld(long* x) { return _InterlockedCompareExchange((volatile long*)x, 0, 0); }
#else
static long pl_xa_add(long* x, long v) { return __atomic_add_fetch(x, v, __ATOMIC_SEQ_CST); }
static long pl_xa_ld(long* x) { return __atomic_load_n(x, __ATOMIC_SEQ_CST); }
#endif

/* player.h declares it only after ysp/eye.h, which it does not include */
int pl_xdev_open_eye(pl_player* p, pl_role* r, yeye_desc* d);

typedef struct pl_family {
    const char* name;    /* the rig profile's family                          */
    int         kind;    /* PL_X_EYE or PL_X_DPX                              */
} pl_family;

/* What the frame loop feeds an instance follows from its backend, which
 * the glue picks (pl_xdev_open_eye()): a row needs nothing more. */
static const pl_family pl_families[] = {
    { "eyelink",    PL_X_EYE },
    { "pupil_neon", PL_X_EYE },
    { "pupil_core", PL_X_EYE },
    { "mouse",      PL_X_EYE },   /* gaze from the screen's mouse (pl_xdev_input()) */
    { "webcam",     PL_X_EYE },   /* a row so that it is refused by name (pl_xdev_open()) */
    { "dpx",        PL_X_DPX },
};

enum {
    PL_EYE_STREAM_N  = 16384,  /* samples between two frames' reads: 8 s at
                                * 2 kHz, for the frames the load holds back */
    PL_EYE_READ      = 256,    /* samples one read takes                    */
    PL_EYE_WAIT_S    = 10,     /* a connect: EyeLink's library alone takes
                                * 2.1 to 2.8 s to give up (docs/eye.md)     */
    PL_EYE_RECORD_S  = 2,
    PL_EDF_OPEN_S    = 5,      /* the file's open and close on the Host PC   */
    /* The copy. Its time grows with the session: an hour at 1000 Hz is tens
     * of MB, and the link was not measured here (no tracker), so the bound
     * is wide. The library's transfer cannot be stopped: past the bound the
     * copy counts as failed, and the close waits for the transfer to end. */
    PL_EDF_RECEIVE_S = 600
};
#define PL_EYE_RETRY_NS 1000000000LL   /* a recording asked again after a loss */

/* ysp/eye.h's texts (0.24.0): the open, the reader, the connect helper and
 * the close write them, so two can be joining at once. 8 numbers back is
 * far past two writers' interleaving; a text older than that has lost its
 * end. */
enum { PL_EYE_TEXT_SLOTS = 8 };
typedef struct pl_eye_text {
    char     text[PL_WQ_ROW_BYTES];
    size_t   n;                 /* bytes in text; 0: a free slot              */
    size_t   what;              /* the length of its "<what> "                */
    int64_t  t_ns;              /* its first record's time                    */
    int      trial;
    bool     cut;               /* longer than text: cut                      */
    bool     lossy;             /* a record of it is missing                  */
    bool     before;            /* numbers before it were skipped             */
    bool     mark;              /* a mark's: joined for its numbers, no row   */
    uint8_t  no;                /* its number (YEYE_TEXT_NO)                  */
    uint8_t  piece;             /* its last record's index (YEYE_TEXT_PIECE)  */
} pl_eye_text;

struct pl_xdev {
    const pl_family* fam;
    pl_player*   p;
    uint32_t     device;        /* the role's index (ydev_roles)             */
    /* eye */
    yeye_tracker* eye;          /* about 396 KB: allocated, not inline        */
    bool         eye_open;
    bool         feed_mouse;    /* the mouse emulation: the screen's mouse    */
    float        mx, my;        /* ... its newest position (0.19.0)           */
    bool         have_pos;
    uint32_t     buttons;       /* ... YEYE_FEED_* of the buttons held        */
    bool         feed_buttons;  /* ... and its buttons, for a gaze role only  */
    pl_gate      gate;          /* the sink's way into the bridge             */
    bool         gate_stuck;    /* the early end's close gave up on a push    */
    yeye_stream  stream;
    yeye_sample* buf;
    int64_t      record_asked;  /* the last yeye_record_start() after a loss */
    uint32_t     record_opens;  /* the tracker's opens when it last recorded  */
    bool         record_asking;
    uint32_t     record_restarts;
    uint64_t     rows;
    int          units, pupil_unit;
    /* the tracker's file (EyeLink's EDF) */
    char         edf_name[16];  /* on the Host PC; "" when none was opened    */
    uint32_t     edf_opens;     /* the tracker's opens when the file opened   */
    bool         edf_done;      /* the end's copy ran                          */
    bool         edf_ok;        /* ... and the file is in the data set         */
    bool         edf_lost;      /* a lost link closed the file before the end */
    int64_t      edf_bytes;
    char         edf_sha256[65];
    char         edf_err[300];
    /* the tracker's log (0.20.0): TEXT records joined by their numbers
     * (0.24.0, ysp/eye.h 0.11.0), a slot a text still joining */
    pl_eye_text  log[PL_EYE_TEXT_SLOTS];
    bool         log_seen;      /* a text came                                */
    uint8_t      log_next;      /* one past the highest number that came      */
    uint8_t      log_missing[32];   /* a bit a number skipped, not come yet   */
    uint32_t     log_lost;      /* skipped numbers that can no longer come    */
    /* at the end (pl_xdev_end()) */
    int          end_mode;      /* yeye_stats.eyelink_mode, before the stop   */
    bool         mode_taken;    /* ... taken                                  */
    /* dpx */
    ydpx_lib     lib;
    bool         lib_open;
    ydpx_dev*    dpx;
    bool         dpx_open;
    int64_t      period_ns;     /* the device's video period at open          */
    yrt_event    held;          /* an OUT record waiting for its MARK         */
    bool         has_held;
};

/* An eye sample as a row of streams/<role>.csv: the time on the ysp_rt
 * clock, the device's own time (devices_spec.md 11.4: t, device ticks,
 * channels), then the sample's fields. */
typedef struct pl_eye_row {
    int64_t t_ns, dev_ns;
    double  x_left, y_left, x_right, y_right;
    double  pupil_left, pupil_right, q_left, q_right, ppd_x, ppd_y;
    int64_t seq;
    int     flags, unc_us;
} pl_eye_row;

static const ytr_col pl_eye_cols[] = {
    YTR_COL_D(pl_eye_row, t_ns, YTR_COL_TIME_NS, 9),   YTR_COL_D(pl_eye_row, dev_ns, YTR_COL_TIME_NS, 9),
    YTR_COL_D(pl_eye_row, x_left, YTR_COL_DOUBLE, 3),  YTR_COL_D(pl_eye_row, y_left, YTR_COL_DOUBLE, 3),
    YTR_COL_D(pl_eye_row, x_right, YTR_COL_DOUBLE, 3), YTR_COL_D(pl_eye_row, y_right, YTR_COL_DOUBLE, 3),
    YTR_COL_D(pl_eye_row, pupil_left, YTR_COL_DOUBLE, 3), YTR_COL_D(pl_eye_row, pupil_right, YTR_COL_DOUBLE, 3),
    YTR_COL_D(pl_eye_row, q_left, YTR_COL_DOUBLE, 4),  YTR_COL_D(pl_eye_row, q_right, YTR_COL_DOUBLE, 4),
    YTR_COL_D(pl_eye_row, ppd_x, YTR_COL_DOUBLE, 3),   YTR_COL_D(pl_eye_row, ppd_y, YTR_COL_DOUBLE, 3),
    YTR_COL(pl_eye_row, seq, YTR_COL_INT64),           YTR_COL(pl_eye_row, flags, YTR_COL_INT),
    YTR_COL(pl_eye_row, unc_us, YTR_COL_INT),
};

/* A CLOCKS record (ysp/eye.h, RECORDS) as a row of
 * streams/<role>_clocks.csv: once a second, the BRACKET map minus the SDK
 * map, the BRACKET width, the SDK spread, the newest sample's arrival minus
 * its t, the BRACKET pairs and the probes with no reply. Durations in
 * seconds (TIME_NS). */
typedef struct pl_clock_row {
    int64_t t_ns, bracket_minus_sdk_ns, bracket_width_ns, sdk_spread_ns, latency_ns;
    int64_t bracket_pairs, probes_unanswered;
} pl_clock_row;

static const ytr_col pl_clock_cols[] = {
    YTR_COL_D(pl_clock_row, t_ns, YTR_COL_TIME_NS, 9),          YTR_COL_D(pl_clock_row, bracket_minus_sdk_ns, YTR_COL_TIME_NS, 9),
    YTR_COL_D(pl_clock_row, bracket_width_ns, YTR_COL_TIME_NS, 9), YTR_COL_D(pl_clock_row, sdk_spread_ns, YTR_COL_TIME_NS, 9),
    YTR_COL_D(pl_clock_row, latency_ns, YTR_COL_TIME_NS, 9),    YTR_COL(pl_clock_row, bracket_pairs, YTR_COL_INT64),
    YTR_COL(pl_clock_row, probes_unanswered, YTR_COL_INT64),
};

static const pl_family* pl_family_of(const char* name) {
    size_t i;
    for (i = 0; name && i < sizeof pl_families / sizeof pl_families[0]; i++)
        if (strcmp(pl_families[i].name, name) == 0) return &pl_families[i];
    return NULL;
}

int pl_xdev_kind(const char* family) {
    const pl_family* f = pl_family_of(family);
    return f ? f->kind : PL_X_NONE;
}

/* The role's yeye_tracker or ydpx_dev, for the tests' fakes. */
void* pl_xdev_instance(const pl_role* r) {
    if (!r->x) return NULL;
    return r->x->fam->kind == PL_X_EYE ? (void*)r->x->eye : (void*)r->x->dpx;
}

pl_gate* pl_xdev_gate(pl_role* r) { return r->x ? &r->x->gate : NULL; }

bool pl_role_eye_stream(const yexp_role* r) {
    int i;
    for (i = 0; i < r->n_family; i++)
        if (pl_xdev_kind(r->family[i]) == PL_X_EYE) return true;
    return false;
}

/* The role's index in the ydev_roles table, as ydev_open() gives a box's,
 * so its events and records join by it (ysp/device.h, ROLES). */
static uint32_t pl_role_index(pl_player* p, const char* name) {
    ydev_roles* r = &p->dev_roles;
    int i = ydev_role_index(r, name);
    if (i) return (uint32_t)i;
    if (r->n >= YDEV_MAX_ROLES || strlen(name) >= sizeof r->name[0]) return 0;
    snprintf(r->name[r->n], sizeof r->name[0], "%s", name);
    r->dev[r->n] = NULL;
    return (uint32_t)++r->n;
}

/* An instance's events: to the screen's input bridge, where the collectors
 * read them, and to the player's ring, where the drain writes each to
 * events.csv (2.10: device events). The reader thread's: no lock, no
 * allocation (ysp/rt.h's ring takes many producers). */
static void pl_xdev_sink(void* ctx, const yin_event* e) {
    pl_xdev* x = (pl_xdev*)ctx;
    yrt_event r;
    memset(&r, 0, sizeof r);
    r.t_ns = e->t;
    r.source = (uint16_t)PL_SRC_INPUT;
    r.kind = 1;
    r.aux = x->device;
    memcpy(r.u.bytes, (const unsigned char*)e + sizeof e->t, sizeof(yin_event) - sizeof e->t);
    /* a gaze sample (desc.gaze_events, for a gaze role) is in the role's
     * stream already: as a row of events.csv it would be 4000 a second */
    if (x->p->ring_open && !(e->kind == YIN_KIND_EYE && e->control == YIN_EYE_GAZE && e->type == YIN_SAMPLE))
        (void)yrt_ring_push(&x->p->ring, &r);
    if (pl_gate_enter(&x->gate)) {
        (void)yscr_push_input(e);
        pl_gate_leave(&x->gate);
    }
}

/* A reader thread's push into the screen's input bridge, unless the gate
 * is off: busy before the flag's read, so pl_gate_wait() sees either the
 * push in progress or the flag before it */
bool pl_gate_enter(pl_gate* g) {
    pl_xa_add(&g->busy, 1);
    if (!pl_xa_ld(&g->off)) return true;
    pl_xa_add(&g->busy, -1);
    return false;
}

void pl_gate_leave(pl_gate* g) { pl_xa_add(&g->busy, -1); }

void pl_gate_off(pl_gate* g) { (void)pl_xa_add(&g->off, 1); }

/* Up to wait_ns for the pushes in progress: a reader stuck inside one
 * (SDL's lock held elsewhere) must not hold the close for ever */
bool pl_gate_wait(pl_gate* g, int64_t wait_ns) {
    int64_t end = yrt_now_ns() + wait_ns;
    while (pl_xa_ld(&g->busy) != 0) {
        if (yrt_now_ns() >= end) return false;
        yrt_sleep_ns(YRT_US(100));
    }
    return true;
}

/* Before the screen closes: no reader thread (a tracker's, a VPixx
 * device's, a box's) pushes into the input bridge any more, and none is
 * inside a push. An early end (an error) closes the screen while the
 * devices still run; a push into SDL's queue as SDL quits blocked on its
 * lock for ever (a 2 kHz tracker's gaze events, the player 0.19.0's stall
 * test), and yeye_close() waited on that thread. */
void pl_xdev_quiet(pl_player* p) {
    int i;
    pl_gate_off(&p->dev_gate);
    for (i = 0; p->roles && i < p->def->n_roles; i++)
        if (p->roles[i].x) pl_gate_off(&p->roles[i].x->gate);
    if (!pl_gate_wait(&p->dev_gate, PL_GATE_WAIT_NS))
        fprintf(stderr, "ysp_player: a box device's reader is still inside a push to the input bridge after %.1f s; the screen closes anyway\n",
                (double)PL_GATE_WAIT_NS / 1e9);
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        /* a tracker the early end's close waited for already
         * (pl_xdev_close_eyes_early()): no second full wait, and its line
         * is on stderr */
        if (x && !pl_gate_wait(&x->gate, x->gate_stuck ? 0 : PL_GATE_WAIT_NS) && !x->gate_stuck)
            fprintf(stderr, "ysp_player: the role '%s': its reader is still inside a push to the input bridge after %.1f s; the screen closes anyway\n",
                    p->roles[i].def->name, (double)PL_GATE_WAIT_NS / 1e9);
    }
}

bool pl_xdev_input_of(const yrt_event* r, yin_event* out) {
    if (r->source != PL_SRC_INPUT || r->kind != 1) return false;
    memset(out, 0, sizeof *out);
    out->t = r->t_ns;
    memcpy((unsigned char*)out + sizeof out->t, r->u.bytes, sizeof(yin_event) - sizeof out->t);
    return true;
}

/* An eye tracker's MARK record as an output's write: the send's start and
 * end, the mark's time (a flip's planned onset, or a press), the flags
 * (YEYE_MARK_*; FAILED is ysp/device.h's bit). The record has no code: the
 * caller matches the mark to its code by its time. */
bool pl_xdev_mark_of(const yrt_event* r, int64_t* t0, int64_t* t1, int64_t* t_ns, uint32_t* flags) {
    if (r->source != YRT_SRC_EYE || r->kind != YEYE_REC_MARK) return false;
    *t0 = r->u.i64[0];
    *t1 = r->u.i64[1];
    *t_ns = r->u.i64[3];
    /* an out row's flags are ysp/device.h's; eye.h's own bits (how the
     * delay went) stay in the tracker's file */
    *flags = (r->u.u16[18] & YEYE_MARK_FAILED) ? YDEV_OUT_FAILED : 0u;
    return true;
}

/* --- open ----------------------------------------------------------------- */

static int pl_dpx_open(pl_player* p, pl_role* r) {
    pl_xdev* x = r->x;
    ydpx_desc d;
    char err[400];
    const char* role = r->def->name;
    if (p->test_dpx_fill) {
        /* a test's fake: it fills the table and calls ydpx_lib_init() */
        if (!p->test_dpx_fill(&x->lib)) { pl_fail(p, "the role '%s': the test's libdpx table", role); return -1; }
    } else if (!ydpx_lib_open(&x->lib, NULL)) {
        pl_fail(p, "the role '%s' (dpx at %s): %s", role, r->rig->key, ydpx_lib_error(&x->lib));
        return -1;
    }
    x->lib_open = true;
    memset(&d, 0, sizeof d);
    if (yrig_dpx_desc(p->rig, role, &d, err, sizeof err) != YRIG_OK) {
        pl_fail(p, "the role '%s': %s", role, err);
        return -1;
    }
    /* the rig's pulse_s wins (yrig_dpx_desc() set it); else the
     * definition's; else a code stays on DOUT until the next */
    if (d.trigger_width_ns == 0 && r->def->pulse_ns > 0) {
        if (r->def->pulse_ns < 100 || r->def->pulse_ns > (int64_t)4294967295LL) {
            pl_fail(p, "the role '%s': pulse_s %.9g s is outside ysp/dpx.h's pulses, 100 ns to 4.294967295 s", role, (double)r->def->pulse_ns / 1e9);
            return -1;
        }
        d.trigger_width_ns = r->def->pulse_ns;
    }
    d.lib = &x->lib;
    d.device = x->device;
    d.sink = pl_xdev_sink;
    d.sink_ctx = x;
    d.ring = p->ring_open ? &p->ring : NULL;
    x->dpx = (ydpx_dev*)pl_alloc(p, sizeof(ydpx_dev));
    if (!x->dpx) return -1;
    if (!ydpx_open(x->dpx, &d)) {
        pl_fail(p, "the role '%s' (dpx at %s): %s", role, r->rig->key, ydpx_error(x->dpx));
        ydpx_close(x->dpx);
        return -1;
    }
    x->dpx_open = true;
    if (yrig_dpx_setup(p->rig, role, x->dpx, err, sizeof err) != YRIG_OK) {
        pl_fail(p, "the role '%s': %s", role, err);
        return -1;
    }
    if (r->def->direction != 0) {
        /* A vsync write latches at the next vertical sync, so the channel
         * fires half a frame early: later would latch a frame late, a whole
         * frame earlier would latch a frame early (ysp/dpx.h, GLUE). The
         * device measures the period of the video it gets, which is the
         * display's. */
        ydpx_video_info v;
        memset(&v, 0, sizeof v);
        if (ydpx_video(x->dpx, &v) != YDPX_OK || v.period_ns <= 0) {
            pl_fail(p, "the role '%s' (dpx at %s) is an output, and the device measures no video period: a code at a flip needs the display's "
                       "video through the device",
                    role, r->rig->key);
            return -1;
        }
        x->period_ns = v.period_ns;
    }
    r->source = yrig_source_role(p->rig, role, ydpx_source(x->dpx, YIN_KIND_BOX));
    return 0;
}

/* --- the tracker's file -------------------------------------------------- */

/* The name on the Host PC: Y and the open's UTC time in seconds as 7
 * base-36 digits (enough to the year 4453), then .EDF. EyeLink takes 8
 * letters, digits or underscores (ysp/eye.h, yeye_file_open()) and
 * overwrites a file of the same name, so the name must differ from every
 * earlier session's on that Host PC, including one whose copy failed and
 * whose file is still the only one. A participant's ID or the data set's
 * folder name does not fit in 8 characters and can repeat; a time in
 * seconds repeats only for two opens in one second, and a start takes
 * longer than that. session.json maps the name to its data set. */
static void pl_edf_name(char out[16], int64_t unix_s) {
    static const char dig[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    int i;
    if (unix_s < 0) unix_s = 0;
    out[0] = 'Y';
    for (i = 7; i >= 1; i--) {
        out[i] = dig[unix_s % 36];
        unix_s /= 36;
    }
    memcpy(out + 8, ".EDF", 5);
}

/* <out>/<role>.edf, or with .part while the copy runs: a file that
 * stopped halfway never has the final name. The length, as snprintf()
 * gives it. */
static int pl_edf_path(const pl_player* p, const pl_role* r, char* out, size_t cap, const char* tail) {
    return snprintf(out, cap, "%s/%s.edf%s", p->args.out_dir ? p->args.out_dir : ".", r->def->name, tail);
}

static int pl_edf_open(pl_player* p, pl_role* r) {
    pl_xdev* x = r->x;
    char path[YEYE_PATH_MAX + 32];
    yeye_stats st;
    /* checked now, not at the end: the session would run and lose its copy */
    if (pl_edf_path(p, r, path, sizeof path, ".part") >= YEYE_PATH_MAX) {
        pl_fail(p, "the role '%s': the data set's path is too long for the tracker's file (%d bytes at most): %s", r->def->name,
                YEYE_PATH_MAX - 1, path);
        return -1;
    }
    pl_edf_name(x->edf_name, (int64_t)time(NULL));
    if (yeye_file_open(x->eye, x->edf_name, YRT_S(PL_EDF_OPEN_S)) != YEYE_OK) {
        pl_fail(p, "the role '%s' (%s): the tracker's file %s did not open: %s", r->def->name, r->rig ? r->rig->key : "eyelink", x->edf_name,
                yeye_error(x->eye));
        x->edf_name[0] = '\0';
        return -1;
    }
    yeye_stats_get(x->eye, &st);
    x->edf_opens = st.opens;
    return 0;
}

/* A copy that did not happen: in session.json (pl_xdev_session_end()), in
 * the run's error and exit code, and on stderr when another error came
 * first. The file stays on the Host PC under its name. */
static int pl_edf_failed(pl_player* p, pl_role* r, const char* why) {
    pl_xdev* x = r->x;
    bool first = !p->failed;
    snprintf(x->edf_err, sizeof x->edf_err, "%.299s", why);
    pl_fail(p, "the role '%s': the tracker's file %s was not copied: %s; it stays on the Host PC", r->def->name, x->edf_name, why);
    if (!first)
        fprintf(stderr, "ysp_player: the role '%s': the tracker's file %s was not copied: %s; it stays on the Host PC\n", r->def->name,
                x->edf_name, why);
    return -1;
}

/* The copy's bytes and SHA-256, read back from the disk: what the data set
 * holds, not what the library said it wrote. */
static int pl_edf_hash(const char* path, int64_t* bytes, char hex[65]) {
    ypak_sha256_state st;
    uint8_t d[32];
    unsigned char* buf;
    size_t n;
    int i;
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    buf = (unsigned char*)malloc(65536);
    if (!buf) { fclose(f); return -1; }
    ypak_sha256_init(&st);
    *bytes = 0;
    while ((n = fread(buf, 1, 65536, f)) > 0) {
        ypak_sha256_update(&st, buf, n);
        *bytes += (int64_t)n;
    }
    i = ferror(f);
    fclose(f);
    free(buf);
    if (i) return -1;
    ypak_sha256_final(&st, d);
    for (i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
    return 0;
}

static int pl_edf_receive(pl_player* p, pl_role* r) {
    pl_xdev* x = r->x;
    char part[YEYE_PATH_MAX + 32], dest[YEYE_PATH_MAX + 32], why[600];
    yeye_stats st;
    int64_t got, bytes = 0;
    x->edf_done = true;
    (void)pl_edf_path(p, r, dest, sizeof dest, "");
    (void)pl_edf_path(p, r, part, sizeof part, ".part");
    printf("ysp_player: the role '%s': copying the tracker's file %s to %s\n", r->def->name, x->edf_name, dest);
    fflush(stdout);
    /* a link lost at the end may come back: the file is on the Host PC */
    if (yeye_state(x->eye) != YEYE_RUNNING && yeye_wait_running(x->eye, YRT_S(PL_EYE_WAIT_S)) < 0) {
        snprintf(why, sizeof why, "the tracker did not connect in %d s: %s", PL_EYE_WAIT_S, yeye_error(x->eye));
        return pl_edf_failed(p, r, why);
    }
    /* an early end (an error) comes here with the recording on */
    if (yeye_record_state(x->eye) != YEYE_RECORD_OFF) (void)yeye_record_stop(x->eye, YRT_S(PL_EYE_RECORD_S));
    /* A lost link's disconnect closed the file (ysp/eye.h), and the player
     * opened no other: a new one by this name would overwrite it. The file
     * then ends at the loss; the samples after it are in the stream only. */
    yeye_stats_get(x->eye, &st);
    x->edf_lost = st.opens != x->edf_opens;
    if (!x->edf_lost && yeye_file_close(x->eye, YRT_S(PL_EDF_OPEN_S)) != YEYE_OK) {
        snprintf(why, sizeof why, "the close: %s", yeye_error(x->eye));
        return pl_edf_failed(p, r, why);
    }
    got = yeye_file_receive(x->eye, x->edf_name, part, YRT_S(PL_EDF_RECEIVE_S));
    if (got <= 0) {
        snprintf(why, sizeof why, "the transfer: %s", got < 0 ? yeye_error(x->eye) : "no bytes");
        (void)remove(part);
        return pl_edf_failed(p, r, why);
    }
    if (pl_edf_hash(part, &bytes, x->edf_sha256) < 0 || bytes != got) {
        snprintf(why, sizeof why, "%s holds %lld bytes, the transfer reported %lld", part, (long long)bytes, (long long)got);
        (void)remove(part);
        return pl_edf_failed(p, r, why);
    }
    if (rename(part, dest) != 0) {
        snprintf(why, sizeof why, "%s could not be renamed to %.64s", part, strrchr(dest, '/') ? strrchr(dest, '/') + 1 : dest);
        (void)remove(part);
        return pl_edf_failed(p, r, why);
    }
    x->edf_bytes = bytes;
    x->edf_ok = true;
    printf("ysp_player: the role '%s': %lld bytes, SHA-256 %s\n", r->def->name, (long long)bytes, x->edf_sha256);
    return 0;
}

/* The session's end, or an early end's close (pl_close()): each file the
 * player opened, closed and copied into the data set. The number of
 * copies that failed; each is in pl_fail() and session.json. */
int pl_xdev_edf(pl_player* p) {
    int i, failed = 0;
    p->xdev_ending = true;   /* no recording asked again */
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_role* r = &p->roles[i];
        if (r->x && r->x->eye_open && r->x->edf_name[0] && !r->x->edf_done && pl_edf_receive(p, r) < 0) failed++;
    }
    return failed;
}

/* A file that no copy has taken yet. */
bool pl_xdev_edf_pending(const pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++)
        if (p->roles[i].x && p->roles[i].x->eye_open && p->roles[i].x->edf_name[0] && !p->roles[i].x->edf_done) return true;
    return false;
}

/* A start that failed before the data set existed: no folder to copy
 * into, so the file's name goes to stderr. */
void pl_xdev_edf_left(pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (!x || !x->eye_open || !x->edf_name[0] || x->edf_done) continue;
        x->edf_done = true;
        fprintf(stderr, "ysp_player: the role '%s': no data set, so the tracker's file %s stays on the Host PC\n", p->roles[i].def->name,
                x->edf_name);
    }
}

int pl_xdev_open_eye(pl_player* p, pl_role* r, yeye_desc* d) {
    pl_xdev* x = r->x;
    yeye_info info;
    yscr_caps caps;
    int rc;
    memset(&caps, 0, sizeof caps);
    if (p->scr_open) yscr_get_caps(&p->scr, &caps);
    /* an instance opened again (a test) starts with no file */
    x->edf_name[0] = x->edf_err[0] = x->edf_sha256[0] = '\0';
    x->edf_done = x->edf_ok = x->edf_lost = false;
    x->edf_bytes = 0;
    x->mode_taken = false;
    /* ... and texts numbered from 0 (ysp/eye.h's open) */
    memset(x->log, 0, sizeof x->log);
    memset(x->log_missing, 0, sizeof x->log_missing);
    x->log_seen = false;
    x->log_next = 0;
    x->log_lost = 0;
    d->device = x->device;
    d->sink = pl_xdev_sink;
    d->sink_ctx = x;
    d->stream = &x->stream;
    d->ring = p->ring_open ? &p->ring : NULL;
    /* EyeLink's gaze in display pixels: the tracker's screen coordinates
     * are set to the mode the screen got */
    if (d->screen_w <= 0 && caps.mode.w > 0) {
        d->screen_w = caps.mode.w;
        d->screen_h = caps.mode.h;
    }
    if (p->test_eyelink_fns && d->backend == YEYE_BACKEND_EYELINK) d->eyelink_fns = (const yeye_eyelink_fns*)p->test_eyelink_fns;
    if (d->backend == YEYE_BACKEND_WEBCAM) {
        /* the camera's frames come from the caller (yeye_cam_feed()), and
         * the player opens no camera */
        pl_fail(p, "the role '%s': the player does not feed a camera to the webcam backend yet", r->def->name);
        return -1;
    }
    if (!yeye_open(x->eye, d)) {
        pl_fail(p, "the role '%s' (%s): %s", r->def->name, r->rig ? r->rig->key : yeye_backend_name(d->backend), yeye_error(x->eye));
        yeye_close(x->eye);
        return -1;
    }
    x->eye_open = true;
    /* the emulation's gaze is the screen's mouse (pl_xdev_input()) */
    if (d->backend == YEYE_BACKEND_MOUSE) {
        x->feed_mouse = true;
        /* a gaze role's run: the buttons take the eyes away. Elsewhere a
         * button is a response, and the stream keeps its gaze */
        x->feed_buttons = d->gaze_events;
        p->xdev_feeds = true;
    }
    if (yeye_wait_running(x->eye, YRT_S(PL_EYE_WAIT_S)) < 0) {
        pl_fail(p, "the role '%s' (%s) did not connect in %d s: %s", r->def->name, r->rig ? r->rig->key : yeye_backend_name(d->backend),
                PL_EYE_WAIT_S, yeye_error(x->eye));
        return -1;
    }
    /* the file before the recording: EyeLink opens no file while it records */
    if (d->backend == YEYE_BACKEND_EYELINK && !(r->rig && r->rig->eye.edf_off) && pl_edf_open(p, r) < 0) return -1;
    /* the session records from its start: EyeLink sends samples and events
     * only while it records; the Pupil devices record on their side */
    if ((rc = yeye_record_start(x->eye, YRT_S(PL_EYE_RECORD_S))) != YEYE_OK) {
        pl_fail(p, "the role '%s' (%s): the recording did not start: %s", r->def->name, r->rig ? r->rig->key : yeye_backend_name(d->backend),
                yeye_strerror(rc));
        return -1;
    }
    {
        yeye_stats st;
        yeye_stats_get(x->eye, &st);
        x->record_opens = st.opens;
    }
    memset(&info, 0, sizeof info);
    yeye_info_get(x->eye, &info);
    x->units = info.units;
    x->pupil_unit = info.pupil_unit;
    r->source = yrig_source_role(p->have_rig ? p->rig : NULL, r->def->name, yeye_source(x->eye));
    return 0;
}

static int pl_eye_open(pl_player* p, pl_role* r) {
    yeye_desc d;
    yeye_mouse_desc k;
    char err[400];
    memset(&d, 0, sizeof d);
    if (yrig_eye_desc(p->rig, r->def->name, &d, err, sizeof err) != YRIG_OK) {
        pl_fail(p, "the role '%s': %s", r->def->name, err);
        return -1;
    }
    /* every sample as an event too, for a gaze role's graph (0.19.0);
     * off otherwise: the stream has every sample */
    d.gaze_events = pl_v2_gaze_wanted(p, r->def->name);
    memset(&k, 0, sizeof k);
    if (d.backend == YEYE_BACKEND_MOUSE && p->args.eye_mouse_hz) {
        k.rate_hz = p->args.eye_mouse_hz;
        d.mouse = &k;   /* copied at the open */
    }
    return pl_xdev_open_eye(p, r, &d);
}

/* The instance's memory and its role index, then the open: a VPixx device
 * at once (an output's trigger channel needs its video period before the
 * screen opens); an eye tracker once the screen has its mode (screen_open
 * true), as its gaze is set to the display's pixels. An eye output's
 * trigger channel points at the tracker before it opens: no trigger fires
 * before the session's first trial. */
int pl_xdev_open(pl_player* p, pl_role* r, bool screen_open) {
    const pl_family* f = r->rig ? pl_family_of(r->rig->family) : NULL;
    pl_xdev* x = r->x;
    if (!f) return 0;
    /* before the screen opens, so a session does not start with it */
    if (strcmp(f->name, "webcam") == 0) {
        pl_fail(p, "the role '%s': the player does not feed a camera to the webcam backend yet", r->def->name);
        return -1;
    }
    if (!x) {
        x = r->x = (pl_xdev*)pl_alloc(p, sizeof(pl_xdev));
        if (!x) return -1;
        memset(x, 0, sizeof *x);
        x->fam = f;
        x->p = p;
        x->device = pl_role_index(p, r->def->name);
        if (!x->device) { pl_fail(p, "the role '%s': no room in the role table (%d roles)", r->def->name, YDEV_MAX_ROLES); return -1; }
        r->device = x->device;
        if (f->kind == PL_X_EYE) {
            void* mem = pl_alloc(p, YEYE_STREAM_BYTES(PL_EYE_STREAM_N));
            x->eye = (yeye_tracker*)pl_alloc(p, sizeof(yeye_tracker));
            x->buf = (yeye_sample*)pl_alloc(p, sizeof(yeye_sample) * PL_EYE_READ);
            if (!mem || !x->eye || !x->buf) return -1;
            memset(x->eye, 0, sizeof *x->eye);
            if (yeye_stream_init(&x->stream, mem, YEYE_STREAM_BYTES(PL_EYE_STREAM_N)) != YEYE_OK) { pl_fail(p, "the eye stream's ring"); return -1; }
        }
    }
    if (f->kind == PL_X_DPX) return x->dpx_open ? 0 : pl_dpx_open(p, r);
    if (!screen_open || x->eye_open) return 0;
    return pl_eye_open(p, r);
}

yscr_trigger_desc pl_xdev_trigger(pl_player* p, pl_role* r) {
    yscr_trigger_desc t;
    pl_xdev* x = r->x;
    memset(&t, 0, sizeof t);
    /* a DOUT vsync write goes out at the device's next video sync, which
     * is the vblank, not the light: it must start half a period before the
     * vblank, so the screen's onset offset comes out of the channel's */
    if (x->fam->kind == PL_X_DPX) return ydpx_trigger_channel(x->dpx, -x->period_ns / 2 - p->onset_offset_ns);
    /* the tracker is not open yet: yeye_trigger_channel() reads its role */
    t.fn = yeye_trigger_fn;
    t.ctx = x->eye;
    t.offset_ns = 0;
    t.name = r->def->name;
    return t;
}

/* A code the frame loop writes (a response's, on an output with no rule):
 * a DOUT pulse at once, or a mark at the press's time. Its record comes
 * through the ring like a flip's. */
int pl_xdev_out_now(pl_player* p, pl_role* r, uint32_t code, int64_t t_ns) {
    pl_xdev* x = r->x;
    char text[24];
    (void)p;
    if (x->fam->kind == PL_X_DPX) {
        int64_t w = x->dpx->d.trigger_width_ns;
        return w > 0 ? ydpx_out_pulse(x->dpx, code, w) : ydpx_out_set(x->dpx, code, 0xFFFFu);
    }
    snprintf(text, sizeof text, "TRIG %u", (unsigned)code);
    return yeye_mark(x->eye, text, t_ns > 0 ? t_ns : 0);
}

/* --- the frame ------------------------------------------------------------ */

static void pl_eye_row_of(const yeye_sample* s, pl_eye_row* w) {
    w->t_ns = s->t;
    w->dev_ns = s->dev_ns;
    w->x_left = s->x[0];
    w->y_left = s->y[0];
    w->x_right = s->x[1];
    w->y_right = s->y[1];
    w->pupil_left = s->pupil[0];
    w->pupil_right = s->pupil[1];
    w->q_left = s->q[0];
    w->q_right = s->q[1];
    w->ppd_x = s->ppd_x;
    w->ppd_y = s->ppd_y;
    w->seq = (int64_t)s->seq;
    w->flags = (int)s->flags;
    w->unc_us = (int)s->unc_us;
}

/* Every eye sample since the last frame to its stream, and a recording
 * that a lost link ended asked again (ysp/eye.h, LIFECYCLE). Neither
 * blocks: the writer thread writes the rows. */
int pl_xdev_frame(pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_role* r = &p->roles[i];
        pl_xdev* x = r->x;
        int n, k;
        if (!x || !x->eye_open) continue;
        while ((n = yeye_stream_read(&x->stream, x->buf, PL_EYE_READ)) > 0) {
            for (k = 0; k < n; k++) {
                pl_eye_row w;
                pl_eye_row_of(&x->buf[k], &w);
                if (r->stream >= 0 && p->ds_open && pl_wq_push_row(p, r->stream, &w, sizeof w) < 0) return -1;
                x->rows++;
            }
            if (n < PL_EYE_READ) break;
        }
        {
            int rs = yeye_record_state(x->eye);
            if (rs == YEYE_RECORD_OFF && yeye_state(x->eye) == YEYE_RUNNING && !p->xdev_ending) {
                /* only a recording that a reconnect ended: one the operator
                 * stopped on the tracker stays stopped */
                yeye_stats st;
                int64_t now = yrt_now_ns();
                yeye_stats_get(x->eye, &st);
                if (st.opens != x->record_opens && now - x->record_asked >= PL_EYE_RETRY_NS) {
                    x->record_asked = now;
                    x->record_restarts++;
                    x->record_asking = true;
                    (void)yeye_record_start(x->eye, 0);   /* asked, not waited for */
                }
            } else if (rs == YEYE_RECORD_ON && x->record_asking) {
                yeye_stats st;
                yeye_stats_get(x->eye, &st);
                x->record_opens = st.opens;
                x->record_asking = false;
            }
        }
    }
    return 0;
}

/* The mouse emulation's gaze: the screen's mouse positions with their
 * times (ysp/eye.h, MOUSE), for a family that takes them. When a gaze role
 * reads the role (0.19.0), a button held takes the eyes away, as in
 * examples/eye/mouse_gaze.c: the right one closes them (a blink), the
 * middle one puts them out of view, so a desk can lose the track that the
 * role's signal_lost reads. Without a gaze role the buttons stay
 * responses only: a right click would write a blink into the stream. */
void pl_xdev_input(pl_player* p, const yin_event* in) {
    int i;
    uint32_t bit = 0;
    bool pos;
    if (!p->xdev_feeds || in->kind != YIN_KIND_MOUSE) return;
    pos = in->type == YIN_SAMPLE && in->control == YIN_AXIS_POSITION;
    if (!pos) {
        if (in->type != YIN_PRESS && in->type != YIN_RELEASE) return;
        bit = in->control == 3 ? YEYE_FEED_BLINK : in->control == 2 ? YEYE_FEED_LOST : 0u;
        if (!bit) return;
    }
    for (i = 0; i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (!x || !x->eye_open || !x->feed_mouse || (!pos && !x->feed_buttons)) continue;
        if (pos) {
            x->mx = in->x;
            x->my = in->y;
            x->have_pos = true;
        } else if (in->type == YIN_PRESS) {
            x->buttons |= bit;
        } else {
            x->buttons &= ~bit;
        }
        /* with a flag the position is ignored; with none, it is needed */
        if (x->have_pos || x->buttons) (void)yeye_mouse_feed(x->eye, x->mx, x->my, in->t, x->buttons);
    }
}

/* The session's end: each recording stopped, so its last samples are in
 * the stream, then read. The marks' and events' records follow through the
 * caller's drain. */
int pl_xdev_end(pl_player* p) {
    int i;
    p->xdev_ending = true;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (!x || !x->eye_open) continue;
        {
            /* EyeLink's mode as the trials ended, before the stop leaves
             * record mode: an operator's setup or offline shows here */
            yeye_stats st;
            yeye_stats_get(x->eye, &st);
            x->end_mode = st.eyelink_mode;
            x->mode_taken = true;
        }
        if (yeye_record_state(x->eye) != YEYE_RECORD_OFF) (void)yeye_record_stop(x->eye, YRT_S(PL_EYE_RECORD_S));
    }
    return pl_xdev_frame(p);
}

/* --- a VPixx output's device time ------------------------------------------ */

/* A VPixx output's OUT record has the write's host times; the MARK record
 * that the next poll writes has the device's time of the edge (for a vsync
 * write, the sync's), mapped to ysp_rt. The OUT record waits here for it;
 * one marker register means one record waits per device. */
int pl_xdev_out_hold(pl_player* p, const yrt_event* r, yrt_event* ready) {
    const pl_role* ro = NULL;
    pl_xdev* x;
    int i;
    if (r->source != YRT_SRC_DEVICE || (r->kind != YDPX_REC_OUT && r->kind != YDPX_REC_MARK)) return -1;
    for (i = 0; i < p->def->n_roles && !ro; i++)
        if (p->roles[i].x && p->roles[i].device == r->aux) ro = &p->roles[i];
    if (!ro || ro->x->fam->kind != PL_X_DPX) return -1;
    x = ro->x;
    if (r->kind == YDPX_REC_OUT) {
        if (r->u.u16[18] & YDPX_OUT_FAILED) return -1;   /* no marker */
        if (x->has_held) {
            /* its MARK did not come before this write took the register
             * (dpx.h counts it in marks_lost): the write's own times */
            *ready = x->held;
            x->held = *r;
            return 1;
        }
        x->held = *r;
        x->has_held = true;
        return 0;
    }
    if (!x->has_held || x->held.u.u16[19] != r->u.u16[15]) return 0;
    *ready = x->held;
    x->has_held = false;
    if (r->u.i64[1] == 0) return 1;   /* no map yet */
    ready->u.i64[0] = r->u.i64[1];
    ready->u.i64[1] = r->u.i64[1];
    ready->u.i64[2] = r->u.i64[0];    /* the device ns, for the row's ticks */
    ready->u.u16[18] = (uint16_t)(ready->u.u16[18] | PL_OUT_MARKED);
    return 1;
}

/* A held record older than before (all of them at the end): its MARK is
 * lost, or the device is. */
bool pl_xdev_out_stale(pl_player* p, int64_t before, yrt_event* ready) {
    int i;
    for (i = 0; i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (x && x->has_held && x->held.t_ns < before) {
            *ready = x->held;
            x->has_held = false;
            return true;
        }
    }
    return false;
}

/* --- the tracker's log (0.20.0) ------------------------------------------- */

/* The eye role whose instance has index device, or NULL. */
static pl_role* pl_xdev_eye_role(pl_player* p, uint32_t device) {
    int i;
    for (i = 0; device && p->roles && i < p->def->n_roles; i++)
        if (p->roles[i].x && p->roles[i].device == device && p->roles[i].x->eye) return &p->roles[i];
    return NULL;
}

/* The trial whose first onset t is at or after, else missing: as the
 * tracker's events (pl_device_rec()). */
static int pl_xdev_trial_at(const pl_player* p, int64_t t) {
    return p->in_trial && t >= p->trial_start_onset ? p->global_trial - 1 : YTR_MISSING_INT;
}

/* A text's row, written, and its slot freed. flags: PL_DEV_TEXT_CUT (1)
 * cut to the side buffer's slot, PL_DEV_TEXT_LOSS (2) a record of it
 * missing, PL_DEV_TEXT_BEFORE (4) numbers before it skipped, as a box's
 * device_text rows. A mark's text has no row. */
static int pl_xdev_log_text_out(pl_player* p, pl_role* r, pl_eye_text* s) {
    yds_event ev;
    size_t n = s->n;
    if (!n) return 0;
    s->n = 0;
    if (s->mark || !p->ds_open) return 0;
    yds_event_init(&ev);
    ev.t_ns = s->t_ns;
    ev.trial_index = s->trial;
    ev.kind = "eye_text";
    ev.role = r->def->name;
    ev.flags = (s->cut ? PL_DEV_TEXT_CUT : 0) | (s->lossy ? PL_DEV_TEXT_LOSS : 0) | (s->before ? PL_DEV_TEXT_BEFORE : 0);
    s->text[n] = '\0';
    return pl_event_text(p, &ev, s->text);
}

/* How far a slot's number is behind the newest number. */
static unsigned pl_xdev_log_age(const pl_xdev* x, const pl_eye_text* s) {
    return ((unsigned)x->log_next - 1u - s->no) & 0xFFu;
}

/* Up to count texts joining that are min_age or more numbers behind the
 * newest, written oldest first with PL_DEV_TEXT_LOSS: eye.h ends every
 * text with a short record, so their ends are missing. */
static int pl_xdev_log_end_older(pl_player* p, pl_role* r, unsigned min_age, int count) {
    pl_xdev* x = r->x;
    for (; count > 0; count--) {
        pl_eye_text* old = NULL;
        int i;
        for (i = 0; i < PL_EYE_TEXT_SLOTS; i++)
            if (x->log[i].n && pl_xdev_log_age(x, &x->log[i]) >= min_age && (!old || pl_xdev_log_age(x, &x->log[i]) > pl_xdev_log_age(x, old)))
                old = &x->log[i];
        if (!old) return 0;
        old->lossy = true;
        if (pl_xdev_log_text_out(p, r, old) < 0) return -1;
    }
    return 0;
}

static bool pl_xdev_log_bit(const pl_xdev* x, unsigned no) { return (x->log_missing[no >> 3] >> (no & 7u) & 1u) != 0; }
static void pl_xdev_log_set(pl_xdev* x, unsigned no, bool on) {
    if (on) x->log_missing[no >> 3] |= (uint8_t)(1u << (no & 7u));
    else x->log_missing[no >> 3] &= (uint8_t)~(1u << (no & 7u));
}

/* A new text's number into the role's count: true when numbers before it
 * were skipped. An instance's texts are numbered from 0, one by one, but
 * two threads write them, so a number can come after a higher one: a
 * skipped number waits in log_missing, and counts as lost once it is 128
 * behind the newest (it would read as a new number) or at the end. A
 * number behind the newest that was not skipped is the rest of a text
 * whose slot ended (pl_xdev_log_end_older()). */
static bool pl_xdev_log_number(pl_xdev* x, unsigned no) {
    unsigned d, q;
    if (!x->log_seen) {
        x->log_seen = true;
        x->log_next = 0;
    }
    d = (no - x->log_next) & 0xFFu;
    if (d >= 128u) {
        pl_xdev_log_set(x, no, false);   /* late: not lost */
        return false;
    }
    for (q = x->log_next;; q = (q + 1u) & 0xFFu) {
        unsigned out = (q - 128u) & 0xFFu;
        if (pl_xdev_log_bit(x, out)) {
            pl_xdev_log_set(x, out, false);
            x->log_lost++;
        }
        if (q == no) break;
        pl_xdev_log_set(x, q, true);
    }
    x->log_next = (uint8_t)(no + 1u);
    return d > 0;
}

/* The role's texts that never came: numbers skipped (devices_end). */
uint32_t pl_xdev_texts_lost(const pl_role* r) {
    uint32_t n;
    int i;
    if (!r->x) return 0;
    n = r->x->log_lost;
    for (i = 0; i < 256; i++) n += pl_xdev_log_bit(r->x, (unsigned)i) ? 1u : 0u;
    return n;
}

/* A TEXT record: "<what> <piece>" with its NUL at [37] at the latest,
 * then the text's number and the record's index in it (ysp/eye.h 0.11.0,
 * yeye__text(): YEYE_TEXT_NO, YEYE_TEXT_PIECE). A piece has 36 minus the
 * what's length characters; a full piece continues the text and a
 * shorter one, empty if need be, ends it. A record joins the text of its
 * number in a slot, whatever came between: the reader, the connect helper
 * and the close write texts and other records, so a text's records need
 * not be adjacent. A text whose first record is missing, whose index
 * skips, or whose end does not come before the text 8 numbers on, or the
 * end, is written with PL_DEV_TEXT_LOSS. A whole lost text leaves no row:
 * its skipped number counts in the role's texts_lost (devices_end), and
 * the text that skipped it gets PL_DEV_TEXT_BEFORE. A skipped number can
 * still come, from a writer that took it and was descheduled before its
 * push: it is then not counted, and the flag stays. Texts lost after the
 * role's last text are not seen; 128 or more lost in a row count wrong.
 * A mark's text is joined, for its numbers, and has no row: the out row
 * has its code, the tracker's file its text. */
static int pl_xdev_log_text(pl_player* p, pl_role* r, const yrt_event* e) {
    enum { CAP = (int)sizeof(((yrt_payload*)0)->text) };
    pl_xdev* x = r->x;
    const char* t = e->u.text;
    size_t n = 0, w, room, piece;
    unsigned no, idx;
    pl_eye_text* s = NULL;
    /* ysp/eye.h's labels are one word but these: a label's length sets
     * the room of its pieces, so a space in it must not end it */
    static const char* const spaced[] = { "no eye events" };
    size_t i;
    while (n < (size_t)YEYE_TEXT_NO && t[n]) n++;
    for (w = 0; w < n && t[w] != ' '; w++) {}
    for (i = 0; i < sizeof spaced / sizeof spaced[0]; i++) {
        size_t m = strlen(spaced[i]);
        if (n >= m && memcmp(t, spaced[i], m) == 0 && (n == m || t[m] == ' ')) w = m;
    }
    no = e->u.bytes[YEYE_TEXT_NO];
    idx = e->u.bytes[YEYE_TEXT_PIECE];
    piece = w < n ? n - w - 1 : 0;
    room = (size_t)CAP - 4 - w;
    for (i = 0; i < PL_EYE_TEXT_SLOTS; i++)
        if (x->log[i].n && x->log[i].no == no) s = &x->log[i];
    if (s && (s->what != w + 1 || memcmp(s->text, t, w) != 0)) {
        /* its number, another what: a text 256 on, the old one's end lost */
        s->lossy = true;
        if (pl_xdev_log_text_out(p, r, s) < 0) return -1;
        s = NULL;
    }
    if (s) {
        size_t k = piece;
        if (idx != ((s->piece + 1u) & 0xFFu)) s->lossy = true;   /* a record between is missing */
        if (s->n + k > sizeof s->text - 1) {
            k = sizeof s->text - 1 - s->n;
            s->cut = true;
        }
        memcpy(s->text + s->n, t + w + 1, k);
        s->n += k;
    } else {
        bool before = pl_xdev_log_number(x, no);
        if (pl_xdev_log_end_older(p, r, PL_EYE_TEXT_SLOTS, PL_EYE_TEXT_SLOTS) < 0) return -1;
        for (i = 0; i < PL_EYE_TEXT_SLOTS && !s; i++)
            if (!x->log[i].n) s = &x->log[i];
        if (!s) {
            /* every slot holds a text, the newest 8 numbers: this one is
             * older still (a late text, or the rest of an ended one) */
            if (pl_xdev_log_end_older(p, r, 0, 1) < 0) return -1;
            for (i = 0; i < PL_EYE_TEXT_SLOTS && !s; i++)
                if (!x->log[i].n) s = &x->log[i];
            if (!s) s = &x->log[0];   /* not reached: the end freed one */
        }
        memcpy(s->text, t, n);   /* n < CAP < the buffer */
        s->n = n;
        if (w == n) s->text[s->n++] = ' ';   /* "<what>" alone: an empty text */
        s->what = w + 1;
        s->no = (uint8_t)no;
        s->t_ns = e->t_ns;
        s->trial = pl_xdev_trial_at(p, e->t_ns);
        s->cut = false;
        s->lossy = idx != 0;   /* its first record is missing */
        s->before = before;
        s->mark = w == 4 && memcmp(t, "mark", 4) == 0;
    }
    s->piece = (uint8_t)idx;
    /* a full record continues the text */
    return piece == room ? 0 : pl_xdev_log_text_out(p, r, s);
}

static const char* pl_record_state_name(uint32_t s) {
    static const char* const N[] = { "off", "starting", "on", "stopping" };
    return s < 4 ? N[s] : "?";
}

static const char* pl_command_name(uint32_t what) {
    static const char* const N[] = { "command", "read", "save", "restore", "notify", "connect" };
    return what < 6 ? N[what] : "?";
}

static const char* pl_file_op_name(uint32_t op) {
    return op == YEYE_FILE_OPEN ? "open" : op == YEYE_FILE_CLOSE ? "close" : op == YEYE_FILE_RECEIVE ? "receive" : "?";
}

/* The records ysp/eye.h writes to the ring (RECORDS) but MARK, which is an
 * out row (pl_device_rec()): each as an events.csv row of kind eye_<record>,
 * in the ring's order; CLOCKS as a row of streams/<role>_clocks.csv. The
 * frame thread's drain: no allocation, the rows go to the writer's queue.
 * CAL, CAL_TARGET and CAM are not written: the player starts no
 * calibration and feeds no camera. */
int pl_xdev_log(pl_player* p, const yrt_event* e) {
    pl_role* r;
    yds_event ev;
    if (e->source != YRT_SRC_EYE || !(r = pl_xdev_eye_role(p, e->aux))) return 0;
    if (e->kind == YEYE_REC_TEXT) return pl_xdev_log_text(p, r, e) < 0 ? -1 : 1;
    if (e->kind == YEYE_REC_MARK) return 0;
    if (!p->ds_open) return 1;
    if (e->kind == YEYE_REC_CLOCKS) {
        pl_clock_row c;
        if (r->clock_stream < 0) return 1;
        c.t_ns = e->t_ns;
        c.bracket_minus_sdk_ns = e->u.i64[0];
        c.bracket_width_ns = e->u.i64[1];
        c.sdk_spread_ns = e->u.i64[2];
        c.latency_ns = e->u.i64[3];
        c.bracket_pairs = (int64_t)e->u.u32[8];
        c.probes_unanswered = (int64_t)e->u.u32[9];
        return pl_wq_push_row(p, r->clock_stream, &c, sizeof c) < 0 ? -1 : 1;
    }
    yds_event_init(&ev);
    ev.t_ns = e->t_ns;
    ev.role = r->def->name;
    switch (e->kind) {
    case YEYE_REC_STATE:
        ev.kind = "eye_state";
        ev.code = (int64_t)e->u.u32[1];
        ev.control = (int64_t)e->u.u32[0];
        ev.flags = (int)e->u.u32[2];
        ev.text = yeye_state_name((int)e->u.u32[1]);
        break;
    case YEYE_REC_GAP:
        ev.kind = "eye_gap";
        ev.t_ns = e->u.i64[0];
        ev.end_ns = e->u.i64[1];
        break;
    case YEYE_REC_IDENT:
        ev.kind = "eye_ident";
        ev.code = (int64_t)e->u.u32[0];
        ev.control = (int64_t)e->u.u32[1];
        ev.flags = (int)e->u.i32[2];
        if (e->u.u32[3]) ev.value = (double)e->u.u32[3];
        ev.text = yeye_backend_name((int)e->u.u32[0]);
        break;
    case YEYE_REC_RECORD:
        ev.kind = "eye_record";
        ev.code = (int64_t)e->u.u32[1];
        ev.control = (int64_t)e->u.u32[0];
        ev.flags = (int)e->u.u32[2];
        ev.text = pl_record_state_name(e->u.u32[1]);
        break;
    case YEYE_REC_DATA_GAP:
        ev.kind = "eye_data_gap";
        ev.ticks = e->u.i64[0];
        break;
    case YEYE_REC_DROP:
        ev.kind = "eye_drop";
        ev.value = (double)e->u.u64[0];
        break;
    case YEYE_REC_COMMAND:
        ev.kind = "eye_command";
        ev.code = (int64_t)e->u.i32[0];
        ev.control = (int64_t)e->u.u32[1];
        ev.text = pl_command_name(e->u.u32[1]);
        break;
    case YEYE_REC_FILE:
        ev.kind = "eye_file";
        ev.code = (int64_t)e->u.i32[1];
        ev.control = (int64_t)e->u.u32[0];
        ev.value = (double)e->u.i64[1];
        ev.text = pl_file_op_name(e->u.u32[0]);
        break;
    default:
        return 1;
    }
    ev.trial_index = pl_xdev_trial_at(p, ev.t_ns);
    return pl_event_queue(p, &ev) < 0 ? -1 : 1;
}

/* --- a box's log (0.23.0) --------------------------------------------------- */

/* The box role (ysp/device.h) whose instance has index device, or NULL. */
static pl_role* pl_dev_role(pl_player* p, uint32_t device) {
    int i;
    for (i = 0; device && p->roles && i < p->def->n_roles; i++)
        if (p->roles[i].dev && p->roles[i].device == device) return &p->roles[i];
    return NULL;
}

/* The text joining on the role, written: PL_DEV_TEXT_CUT when cut to the
 * side buffer's slot, PL_DEV_TEXT_LOSS when a record of it is missing. */
static int pl_dev_text_out(pl_player* p, pl_role* r) {
    pl_dev_text* x = &r->dev_text;
    yds_event ev;
    if (!x->n) return 0;
    yds_event_init(&ev);
    ev.t_ns = x->t_ns;
    ev.trial_index = x->trial;
    ev.kind = "device_text";
    ev.role = r->def->name;
    ev.flags = (x->cut ? PL_DEV_TEXT_CUT : 0) | (x->lossy ? PL_DEV_TEXT_LOSS : 0) | (x->after_gap ? PL_DEV_TEXT_BEFORE : 0);
    x->text[x->n] = '\0';
    x->n = 0;
    x->cut = x->lossy = x->after_gap = false;
    return p->ds_open ? pl_event_text(p, &ev, x->text) : 0;
}

/* A text still joining when it can no longer go on (another text of the
 * role, its STATE or GAP record, the end): device.h ends every text with
 * a short record, so its end is missing. */
static int pl_dev_text_end(pl_player* p, pl_role* r) {
    if (r->dev_text.n) r->dev_text.lossy = true;
    return pl_dev_text_out(p, r);
}

/* A TEXT record: "<what> <piece>" with its NUL at [37] at the latest,
 * then the text's number and the record's index in it (ysp/device.h
 * v0.9.0, ydev__text(): YDEV_TEXT_NO, YDEV_TEXT_PIECE). A piece has 36
 * minus the what's length characters; a full piece continues the text
 * and a shorter one, empty if need be, ends it. A record joins the text
 * joining only with the same what and number and the next index: a full
 * ring's refusals show as a gap there, wherever the LOSS record falls in
 * the drain (a stalled ticket, ysp/rt.h). The pieces of one text do not
 * share a time: the row takes the first's. A text whose first record is
 * missing, whose index skips, or whose end never comes is written with
 * PL_DEV_TEXT_LOSS. A whole lost text leaves no row, but the numbers of
 * one instance's texts are consecutive: a skipped number counts in the
 * role's texts_lost (devices_end), and the next text gets
 * PL_DEV_TEXT_BEFORE. Texts lost after the role's last text are not seen.
 * Texts 256 apart share a number: 256 texts lost in a row count as none,
 * and a text whose end is lost and the 256th after it, of the same word,
 * starting at index 1, would join. One open writes 3 to 5 texts. */
int pl_dev_log(pl_player* p, const yrt_event* e) {
    enum { CAP = (int)sizeof(((yrt_payload*)0)->text) };
    pl_role* r;
    pl_dev_text* x;
    const char* t;
    size_t n = 0, w, room, piece, m;
    unsigned no, idx;
    if (e->source != YRT_SRC_DEVICE || !(r = pl_dev_role(p, e->aux))) return 0;
    x = &r->dev_text;
    if (e->kind == YDEV_REC_STATE || e->kind == YDEV_REC_GAP) {
        /* the reader writes these between texts, never inside one; OUT
         * and mark records come from other threads and may */
        return pl_dev_text_end(p, r) < 0 ? -1 : 0;
    }
    if (e->kind != YDEV_REC_TEXT) return 0;
    t = e->u.text;
    while (n < (size_t)YDEV_TEXT_NO && t[n]) n++;
    for (w = 0; w < n && t[w] != ' '; w++) {}
    /* "xid mode" is one what: its length sets its pieces' room */
    m = strlen("xid mode");
    if (n >= m && memcmp(t, "xid mode", m) == 0 && (n == m || t[m] == ' ')) w = m;
    /* a mark's text comes from the caller's thread between the reader's
     * records, has no number, and the out row has its code: no row, no
     * end */
    if (w == 4 && memcmp(t, "mark", 4) == 0) return 1;
    no = e->u.bytes[YDEV_TEXT_NO];
    idx = e->u.bytes[YDEV_TEXT_PIECE];
    piece = w < n ? n - w - 1 : 0;
    room = (size_t)CAP - 4 - w;
    if (x->n && x->no == no && x->what == w + 1 && memcmp(x->text, t, w) == 0) {
        size_t k = piece;
        if (idx != ((x->piece + 1u) & 0xFFu)) x->lossy = true;   /* a record between is missing */
        if (x->n + k > sizeof x->text - 1) {
            k = sizeof x->text - 1 - x->n;
            x->cut = true;
        }
        memcpy(x->text + x->n, t + w + 1, k);
        x->n += k;
    } else {
        uint8_t want = x->seen ? x->next_no : 0;   /* an instance's first text is 0 */
        if (pl_dev_text_end(p, r) < 0) return -1;
        /* the number before the expected one: the rest of a text that a
         * STATE or GAP ended, not a new text */
        if (!(x->seen && no == ((want - 1u) & 0xFFu))) {
            uint32_t skipped = (no - want) & 0xFFu;
            x->texts_lost += skipped;
            x->after_gap = skipped > 0;
            x->next_no = (uint8_t)(no + 1u);
            x->seen = true;
        }
        memcpy(x->text, t, n);   /* n < CAP < the buffer */
        x->n = n;
        if (w == n) x->text[x->n++] = ' ';   /* "<what>" alone: an empty text */
        x->what = w + 1;
        x->no = (uint8_t)no;
        x->t_ns = e->t_ns;
        x->trial = pl_xdev_trial_at(p, e->t_ns);
        x->lossy = idx != 0;   /* its first record is missing */
    }
    x->piece = (uint8_t)idx;
    /* a full record continues the text */
    return piece == room ? 1 : (pl_dev_text_out(p, r) < 0 ? -1 : 1);
}

/* The texts still joining, at the end: the trackers' and the boxes'. */
int pl_xdev_log_flush(pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        if (p->roles[i].x && p->roles[i].x->eye && pl_xdev_log_end_older(p, &p->roles[i], 0, PL_EYE_TEXT_SLOTS) < 0) return -1;
        if (p->roles[i].dev && pl_dev_text_end(p, &p->roles[i]) < 0) return -1;
    }
    return 0;
}

/* devices_end's texts_lost again, after the last drain and the texts'
 * flush (0.24.0). The end writes devices_end before the trackers' close
 * and that drain, so that a close killed or failed keeps it; a text the
 * close's drain finds lost (the file's copy, the restore list) or a
 * skipped number that comes there would leave the count wrong. Each role
 * of devices_end that has texts_lost gets its count now: an eye role's
 * (pl_xdev_texts_lost()) or a box's. 0, or -1 when session.json fails. */
int pl_xdev_session_texts(pl_player* p) {
    const yjs_value* root = yds_session(&p->ds);
    const yjs_value* old = root ? yjs_get(root, "devices_end") : NULL;
    yjs_arena a;
    yjs_value* arr;
    bool changed = false;
    int rc = 0;
    uint32_t k;
    if (!old || old->type != YJS_ARRAY || !p->roles) return 0;
    yjs_arena_init_heap(&a, 0);
    arr = yjs_copy(&a, old);
    for (k = 0; arr && k < arr->n; k++) {
        yjs_value* o = arr->u.items[k];
        const yjs_value* role = yjs_get(o, "role");
        int64_t had;
        uint32_t now;
        int i;
        const pl_role* r = NULL;
        if (!role || role->type != YJS_STRING || yjs_int64(yjs_get(o, "texts_lost"), &had) != YJS_OK) continue;
        for (i = 0; i < p->def->n_roles && !r; i++)
            if (strcmp(p->roles[i].def->name, role->u.s) == 0) r = &p->roles[i];
        if (!r) continue;
        now = r->dev ? r->dev_text.texts_lost : pl_xdev_texts_lost(r);
        if ((int64_t)now == had) continue;
        yjs_set(&a, o, "texts_lost", yjs_new_int(&a, (int64_t)now));
        changed = true;
    }
    if (!arr) rc = -1;
    else if (changed && yds_session_set(&p->ds, "devices_end", arr) < 0) rc = -1;
    yjs_arena_free(&a);
    return rc;
}

/* After session.json's end fields (devices_end has the open trackers'
 * counts): each tracker's close, which writes the restore list back
 * (ysp/eye.h, RESTORE records) and logs it. */
void pl_xdev_close_eyes(pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (!x || !x->eye_open) continue;
        yeye_close(x->eye);
        x->eye_open = false;
    }
}

/* An early end's close (an error; pl_close()), with the screen and the data
 * set still open: each tracker's pushes into the input bridge stop first.
 * A tracker whose reader is still inside a push after PL_GATE_WAIT_NS stays
 * open, because yeye_close() joins that thread with no time limit;
 * pl_devices_close() closes it after the screen, and its close writes no
 * rows. pl_xdev_quiet() then does not wait for it again. Returns the number
 * of trackers closed. */
int pl_xdev_close_eyes_early(pl_player* p) {
    int i, n = 0;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (!x || !x->eye_open) continue;
        pl_gate_off(&x->gate);
        if (!pl_gate_wait(&x->gate, PL_GATE_WAIT_NS)) {
            x->gate_stuck = true;
            fprintf(stderr, "ysp_player: the role '%s': its reader is still inside a push to the input bridge after %.1f s; the tracker closes "
                            "after the screen, and its last rows are not written\n",
                    p->roles[i].def->name, (double)PL_GATE_WAIT_NS / 1e9);
            continue;
        }
        yeye_close(x->eye);
        x->eye_open = false;
        n++;
    }
    return n;
}

/* A tracker that has not closed yet. */
bool pl_xdev_eyes_open(const pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++)
        if (p->roles[i].x && p->roles[i].x->eye_open) return true;
    return false;
}

void pl_xdev_close(pl_player* p, pl_role* r) {
    pl_xdev* x = r->x;
    (void)p;
    if (!x) return;
    if (x->eye_open) { yeye_close(x->eye); x->eye_open = false; }
    if (x->dpx_open) { ydpx_close(x->dpx); x->dpx_open = false; }
    if (x->lib_open) {
        ydpx_lib_close(&x->lib);   /* safe on a test's table: no handle */
        x->lib_open = false;
    }
}

/* --- the data set ----------------------------------------------------------- */

/* streams/<role>.csv for every role that lists an eye family, a real run's
 * and --sim's alike (2.10: the same files), empty unless a tracker fed it. */
int pl_xdev_streams(pl_player* p) {
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        pl_role* r = &p->roles[i];
        r->stream = -1;
        r->clock_stream = -1;
        if (!pl_role_eye_stream(r->def)) continue;
        if ((r->stream = pl_stream(p, r->def->name, pl_eye_cols, (int)(sizeof pl_eye_cols / sizeof pl_eye_cols[0]))) < 0) return -1;
        {
            /* the tracker's CLOCKS records (0.20.0). The role's own stream
             * took its name, so it fits here; a name past YDS_MAX_NAME is
             * the stream's refusal, by name */
            snprintf(r->clock_name, sizeof r->clock_name, "%s_clocks", r->def->name);
            if ((r->clock_stream = pl_stream(p, r->clock_name, pl_clock_cols, (int)(sizeof pl_clock_cols / sizeof pl_clock_cols[0]))) < 0) return -1;
        }
        if (!p->checking && !p->wq_rows && p->writer_open) {
            /* the writer's side buffer: a sample row is wider than a job */
            p->wq_rows = (unsigned char*)pl_alloc(p, (size_t)PL_WRITE_QUEUE * PL_WQ_ROW_BYTES);
            if (!p->wq_rows) return -1;
        }
    }
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        if (!p->roles[i].dev || p->checking || p->wq_rows || !p->writer_open) continue;
        /* a box's device_text rows (0.23.0) wait there too */
        p->wq_rows = (unsigned char*)pl_alloc(p, (size_t)PL_WRITE_QUEUE * PL_WQ_ROW_BYTES);
        if (!p->wq_rows) return -1;
    }
    return 0;
}

static const char* pl_units_name(int u) {
    return u == YEYE_UNITS_SCREEN_PX ? "screen_px" : u == YEYE_UNITS_SCENE_PX ? "scene_px" : u == YEYE_UNITS_SCENE_NORM ? "scene_norm" : "unknown";
}

static const char* pl_pupil_name(int u) {
    return u == YEYE_PUPIL_MM ? "mm" : u == YEYE_PUPIL_PX ? "px" : "arbitrary";
}

/* session.json's device row of a box's role, at the start: the device is
 * RUNNING (pl_role_open() waits for it), so its pin is set. The pin does
 * not change in a session: a reconnect takes only a port that matches it.
 * A reconnect's port, key and location are in its device_text rows. */
/* A device's string for session.json, escaped as ydev_port_key() escapes
 * a key's fields: '%', control bytes and bytes above 0x7E as %XX. A serial
 * number is the USB descriptor's bytes and need not be UTF-8, which
 * ysp/json.h refuses (yjs_new_stringz() gives NULL, and the field would be
 * missing). out holds 3 * the input's bytes. */
static void pl_dev_escape(char* out, size_t cap, const char* s) {
    static const char hex[] = "0123456789ABCDEF";
    size_t k = 0;
    for (; *s && k + 4 <= cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '%' || c < 0x20 || c > 0x7E) {
            out[k++] = '%';
            out[k++] = hex[c >> 4];
            out[k++] = hex[c & 15];
        } else {
            out[k++] = (char)c;
        }
    }
    out[k] = '\0';
}

static void pl_dev_field(yjs_arena* a, yjs_value* o, const char* key, const char* s) {
    char buf[3 * sizeof(((ydev_stats*)0)->found) + 1];
    pl_dev_escape(buf, sizeof buf, s);
    yjs_set(a, o, key, yjs_new_stringz(a, buf));
}

void pl_dev_session(const pl_role* r, yjs_arena* a, yjs_value* o) {
    ydev_stats st;
    if (!r->dev) return;
    ydev_get_stats(r->dev, &st);
    pl_dev_field(a, o, "port", st.found);
    pl_dev_field(a, o, "ident", st.ident);
    /* "" for a port the OS does not list (a pseudo-terminal by its port:
     * name) and for another transport (parallel). The key and the pin are
     * escaped already (ydev_port_key(): bytes 0x21 to 0x7E only), and a
     * second escape would change their '%' */
    yjs_set(a, o, "port_key", yjs_new_stringz(a, st.port_key));
    pl_dev_field(a, o, "serial_number", st.serial_number);
    pl_dev_field(a, o, "location", st.location);
    yjs_set(a, o, "pin", yjs_new_stringz(a, st.pin));
}

/* session.json's device row of a bound role, at the start: who answered. */
void pl_xdev_session(pl_player* p, const pl_role* r, yjs_arena* a, yjs_value* o) {
    const pl_xdev* x = r->x;
    char line[200];
    (void)p;
    if (!x) return;
    if (x->eye_open) {
        yeye_info info;
        memset(&info, 0, sizeof info);
        yeye_info_get(x->eye, &info);
        snprintf(line, sizeof line, "%s%s%s", info.model, info.serial[0] ? " serial " : "", info.serial);
        yjs_set(a, o, "ident", yjs_new_stringz(a, line));
        yjs_set(a, o, "backend", yjs_new_stringz(a, yeye_backend_name(info.backend)));
        if (info.lib[0]) yjs_set(a, o, "lib", yjs_new_stringz(a, info.lib));
        if (info.lib_path[0]) yjs_set(a, o, "lib_path", yjs_new_stringz(a, info.lib_path));
        if (info.rate_hz > 0) yjs_set(a, o, "rate_hz", yjs_new_int(a, info.rate_hz));
        yjs_set(a, o, "units", yjs_new_stringz(a, pl_units_name(info.units)));
        yjs_set(a, o, "pupil_unit", yjs_new_stringz(a, pl_pupil_name(info.pupil_unit)));
        if (info.units == YEYE_UNITS_SCENE_PX) {
            yjs_set(a, o, "scene_w", yjs_new_int(a, info.scene_w));
            yjs_set(a, o, "scene_h", yjs_new_int(a, info.scene_h));
        }
        yjs_set(a, o, "stream", yjs_new_stringz(a, r->def->name));
        /* named at the start, so a session that ends in a crash still says
         * which file on the Host PC is its own */
        if (x->edf_name[0]) yjs_set(a, o, "edf_host_file", yjs_new_stringz(a, x->edf_name));
        else if (info.backend == YEYE_BACKEND_EYELINK && r->rig && r->rig->eye.edf_off) yjs_set(a, o, "edf_off", yjs_new(a, YJS_TRUE));
    } else if (x->dpx_open) {
        ydpx_ident id;
        memset(&id, 0, sizeof id);
        ydpx_identity(x->dpx, &id);
        snprintf(line, sizeof line, "%s firmware %u%s%s", ydpx_model_name(id.model), id.firmware, id.serial[0] ? " serial " : "", id.serial);
        yjs_set(a, o, "ident", yjs_new_stringz(a, line));
        if (x->period_ns > 0) yjs_set(a, o, "video_period_s", yjs_new_fixed(a, x->period_ns, 9));
        if (x->dpx->d.trigger_width_ns > 0) yjs_set(a, o, "pulse_s", yjs_new_fixed(a, x->dpx->d.trigger_width_ns, 9));
    }
}

/* session.json at the close: what each instance counted. NULL without an
 * eye tracker, a VPixx device or a box. */
yjs_value* pl_xdev_session_end(pl_player* p, yjs_arena* a) {
    yjs_value* arr = NULL;
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        const pl_role* r = &p->roles[i];
        pl_xdev* x = r->x;
        yjs_value* o;
        if (r->dev) {
            /* a box: its texts whose records all went (0.23.0) */
            if (!arr) arr = yjs_new(a, YJS_ARRAY);
            o = yjs_new(a, YJS_OBJECT);
            yjs_set(a, o, "role", yjs_new_stringz(a, r->def->name));
            yjs_set(a, o, "texts_lost", yjs_new_int(a, (int64_t)r->dev_text.texts_lost));
            yjs_push(a, arr, o);
            continue;
        }
        if (!x || (!x->eye_open && !x->dpx_open)) continue;
        if (!arr) arr = yjs_new(a, YJS_ARRAY);
        o = yjs_new(a, YJS_OBJECT);
        yjs_set(a, o, "role", yjs_new_stringz(a, r->def->name));
        if (x->eye_open) {
            yeye_stats st;
            yeye_info info;
            memset(&info, 0, sizeof info);
            yeye_stats_get(x->eye, &st);
            yeye_info_get(x->eye, &info);
            yjs_set(a, o, "state", yjs_new_stringz(a, yeye_state_name(st.state)));
            /* EyeLink reports its rate with the first sample, after the
             * start row */
            yjs_set(a, o, "rate_hz", yjs_new_int(a, info.rate_hz));
            yjs_set(a, o, "opens", yjs_new_int(a, (int64_t)st.opens));
            yjs_set(a, o, "samples", yjs_new_int(a, (int64_t)st.samples));
            yjs_set(a, o, "rows", yjs_new_int(a, (int64_t)x->rows));
            yjs_set(a, o, "dropped", yjs_new_int(a, (int64_t)yeye_stream_dropped(&x->stream)));
            yjs_set(a, o, "events", yjs_new_int(a, (int64_t)st.events));
            yjs_set(a, o, "link_gaps", yjs_new_int(a, (int64_t)st.link_gaps));
            yjs_set(a, o, "marks", yjs_new_int(a, (int64_t)st.marks));
            yjs_set(a, o, "marks_failed", yjs_new_int(a, (int64_t)st.marks_failed));
            yjs_set(a, o, "record_restarts", yjs_new_int(a, (int64_t)x->record_restarts));
            /* the last connect's: each connect's commands are eye_command
             * rows of events.csv (0.20.0) */
            yjs_set(a, o, "commands_failed", yjs_new_int(a, (int64_t)st.commands_failed));
            /* its texts that never came (0.24.0), as a box's */
            yjs_set(a, o, "texts_lost", yjs_new_int(a, (int64_t)pl_xdev_texts_lost(r)));
            /* an early end (an error) comes with no pl_xdev_end(): now's */
            if (info.backend == YEYE_BACKEND_EYELINK)
                yjs_set(a, o, "eyelink_mode", yjs_new_int(a, (int64_t)(x->mode_taken ? x->end_mode : st.eyelink_mode)));
            if (x->edf_name[0] && x->edf_done) {
                yjs_value* f = yjs_new(a, YJS_OBJECT);
                char name[80];
                yjs_set(a, f, "host_file", yjs_new_stringz(a, x->edf_name));
                /* false: a lost link closed the file, which ends there */
                yjs_set(a, f, "complete", yjs_new(a, x->edf_lost ? YJS_FALSE : YJS_TRUE));
                if (x->edf_ok) {
                    snprintf(name, sizeof name, "%s.edf", r->def->name);
                    yjs_set(a, f, "file", yjs_new_stringz(a, name));
                    yjs_set(a, f, "bytes", yjs_new_int(a, x->edf_bytes));
                    yjs_set(a, f, "sha256", yjs_new_stringz(a, x->edf_sha256));
                } else {
                    yjs_set(a, f, "error", yjs_new_stringz(a, x->edf_err));
                }
                yjs_set(a, o, "edf", f);
            }
        } else {
            ydpx_stats st;
            ydpx_stats_get(x->dpx, &st);
            yjs_set(a, o, "state", yjs_new_stringz(a, ydpx_state_name(st.state)));
            yjs_set(a, o, "opens", yjs_new_int(a, (int64_t)st.opens));
            yjs_set(a, o, "events", yjs_new_int(a, (int64_t)st.events));
            yjs_set(a, o, "outs", yjs_new_int(a, (int64_t)st.outs));
            yjs_set(a, o, "outs_failed", yjs_new_int(a, (int64_t)st.outs_failed));
            yjs_set(a, o, "marks_lost", yjs_new_int(a, (int64_t)st.marks_lost));
        }
        yjs_push(a, arr, o);
    }
    return arr;
}

const char* pl_xdev_versions(int kind) { return kind == PL_X_EYE ? yeye_version() : ydpx_version(); }
