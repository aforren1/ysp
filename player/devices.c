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
 */
#include "player.h"
#include "ysp/eye.h"
#include "ysp/dpx.h"
/* again, after ysp/eye.h and ysp/dpx.h: yrig_eye_desc(), yrig_dpx_desc(),
 * yrig_dpx_setup() (ysp/rigfile.h, GLUE) */
#include "ysp/rigfile.h"

#include <stdio.h>
#include <string.h>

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
    PL_EYE_RECORD_S  = 2
};
#define PL_EYE_RETRY_NS 1000000000LL   /* a recording asked again after a loss */

struct pl_xdev {
    const pl_family* fam;
    pl_player*   p;
    uint32_t     device;        /* the role's index (ydev_roles)             */
    /* eye */
    yeye_tracker* eye;          /* about 350 KB: allocated, not inline        */
    bool         eye_open;
    bool         feed_mouse;    /* the mouse emulation: the screen's mouse    */
    yeye_stream  stream;
    yeye_sample* buf;
    int64_t      record_asked;  /* the last yeye_record_start() after a loss */
    uint32_t     record_opens;  /* the tracker's opens when it last recorded  */
    bool         record_asking;
    uint32_t     record_restarts;
    uint64_t     rows;
    int          units, pupil_unit;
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
    if (x->p->ring_open) (void)yrt_ring_push(&x->p->ring, &r);
    (void)yscr_push_input(e);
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

int pl_xdev_open_eye(pl_player* p, pl_role* r, yeye_desc* d) {
    pl_xdev* x = r->x;
    yeye_info info;
    yscr_caps caps;
    int rc;
    memset(&caps, 0, sizeof caps);
    if (p->scr_open) yscr_get_caps(&p->scr, &caps);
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
        p->xdev_feeds = true;
    }
    if (yeye_wait_running(x->eye, YRT_S(PL_EYE_WAIT_S)) < 0) {
        pl_fail(p, "the role '%s' (%s) did not connect in %d s: %s", r->def->name, r->rig ? r->rig->key : yeye_backend_name(d->backend),
                PL_EYE_WAIT_S, yeye_error(x->eye));
        return -1;
    }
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
    char err[400];
    memset(&d, 0, sizeof d);
    if (yrig_eye_desc(p->rig, r->def->name, &d, err, sizeof err) != YRIG_OK) {
        pl_fail(p, "the role '%s': %s", r->def->name, err);
        return -1;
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
    (void)p;
    memset(&t, 0, sizeof t);
    if (x->fam->kind == PL_X_DPX) return ydpx_trigger_channel(x->dpx, -x->period_ns / 2);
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
 * times (ysp/eye.h, MOUSE), for a family that takes them. */
void pl_xdev_input(pl_player* p, const yin_event* in) {
    int i;
    if (!p->xdev_feeds || in->kind != YIN_KIND_MOUSE || in->type != YIN_SAMPLE || in->control != YIN_AXIS_POSITION) return;
    for (i = 0; i < p->def->n_roles; i++) {
        pl_xdev* x = p->roles[i].x;
        if (x && x->eye_open && x->feed_mouse) (void)yeye_mouse_feed(x->eye, in->x, in->y, in->t, 0);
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
        if (x && x->eye_open && yeye_record_state(x->eye) != YEYE_RECORD_OFF) (void)yeye_record_stop(x->eye, YRT_S(PL_EYE_RECORD_S));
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
        if (!pl_role_eye_stream(r->def)) continue;
        if ((r->stream = pl_stream(p, r->def->name, pl_eye_cols, (int)(sizeof pl_eye_cols / sizeof pl_eye_cols[0]))) < 0) return -1;
        if (!p->checking && !p->wq_rows && p->writer_open) {
            /* the writer's side buffer: a sample row is wider than a job */
            p->wq_rows = (unsigned char*)pl_alloc(p, (size_t)PL_WRITE_QUEUE * PL_WQ_ROW_BYTES);
            if (!p->wq_rows) return -1;
        }
    }
    return 0;
}

static const char* pl_units_name(int u) {
    return u == YEYE_UNITS_SCREEN_PX ? "screen_px" : u == YEYE_UNITS_SCENE_PX ? "scene_px" : u == YEYE_UNITS_SCENE_NORM ? "scene_norm" : "unknown";
}

static const char* pl_pupil_name(int u) {
    return u == YEYE_PUPIL_MM ? "mm" : u == YEYE_PUPIL_PX ? "px" : "arbitrary";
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
 * eye tracker or a VPixx device. */
yjs_value* pl_xdev_session_end(pl_player* p, yjs_arena* a) {
    yjs_value* arr = NULL;
    int i;
    for (i = 0; p->roles && i < p->def->n_roles; i++) {
        const pl_role* r = &p->roles[i];
        pl_xdev* x = r->x;
        yjs_value* o;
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
