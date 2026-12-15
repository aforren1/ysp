/* tests/player/devices_test.c - the player's eye-tracker and VPixx roles
 * (player/devices.c) against the fakes of tests/adapt: an EyeLink library
 * (eye_fake_eyelink.h, in process) and a VPixx system (dpx_fake.h), bound
 * by a rig profile through ysp/rigfile.h's glue, as a real run binds them.
 *
 * What it checks, with no screen: each role opens and runs with its own
 * role index; the eye role records from the start; a trigger channel's
 * code reaches the ring as the device's own record of the write (a DOUT
 * vsync write at the flip, a mark at the flip's time); a code from the
 * frame loop too; DIN presses and the tracker's events reach the ring as
 * input records with the role's index; every sample leaves the stream; a
 * recording that a lost link ended is asked again; the mouse emulation
 * takes the screen's mouse positions; the session's end stops the
 * recording; every instance closes. The frame loop's part (events.csv, the
 * rows' output counts, streams/<role>.csv) runs in a real window
 * (tests/player/real_test.py, case devices).
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1   /* the fakes' clock_gettime() and nanosleep() under -std=c11 */
#endif
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#if defined(PL_DEVICES_MUT)
/* the mutation runner (tests/mutate/player_devices.toml): the player's
 * sources compiled in, devices.c the mutated copy */
#include "impl.c"
#include "eval.c"
#include "host.c"
#include "lower.c"
#include "run.c"
#include "v2.c"
#include "devices.c"
#else
#include "player.h"
#endif
#include "ysp/eye.h"
#include "ysp/dpx.h"
#include "eye_fake_eyelink.h"
#include "dpx_fake.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int pl_xdev_open_eye(pl_player* p, pl_role* r, yeye_desc* d);


static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

static const char g_rig[] =
    "{\"format\": \"ysp-rig 1\", \"rig\": \"r\", \"written\": \"2026-12-14T10:00:00Z\", \"roles\": {\n"
    " \"eye\": {\"family\": \"eyelink\", \"key\": \"eyelink:100.1.1.1\"},\n"
    " \"mouse\": {\"family\": \"mouse\", \"key\": \"mouse:\"},\n"
    " \"cam\": {\"family\": \"webcam\", \"key\": \"webcam:\"},\n"
    " \"vpx\": {\"family\": \"dpx\", \"key\": \"dpx:\", \"pulse_s\": 0.002,\n"
    "          \"options\": {\"buttons\": {\"1\": \"red\"}}}\n"
    "}}\n";

static pl_player g_p;              /* large: static */
static yrig_profile g_rig_p;
static yeye_eyelink_fns g_fns;
static unsigned char g_ring_mem[YRT_RING_BYTES(4096)];
static yrt_event g_recs[4096];
static int g_n;

static int64_t host_now(void) { return yrt_now_ns(); }
static bool fill_dpx(void* lib) { return ydpxfake_fill((ydpx_lib*)lib); }

/* Every record in the ring so far, appended to g_recs. */
static void drain(void) {
    int n;
    while (g_n < 4096 && (n = yrt_ring_drain(&g_p.ring, g_recs + g_n, 4096 - g_n)) > 0) g_n += n;
}

/* The role's records of kind k from source s that pass f, after waiting up
 * to 2 s for the first. */
typedef bool (*rec_pred)(const yrt_event* r, const void* ctx);
static const yrt_event* find_rec(rec_pred f, const void* ctx) {
    int64_t end = yrt_now_ns() + YRT_S(2);
    for (;;) {
        int i;
        drain();
        for (i = 0; i < g_n; i++)
            if (f(&g_recs[i], ctx)) return &g_recs[i];
        if (yrt_now_ns() > end) return NULL;
        yrt_sleep_ns(YRT_MS(2));
    }
}

typedef struct out_want { uint32_t device, code, flags; int64_t deadline; } out_want;
static bool is_dpx_out(const yrt_event* r, const void* ctx) {
    const out_want* w = (const out_want*)ctx;
    return r->source == YRT_SRC_DEVICE && r->kind == YDPX_REC_OUT && r->aux == w->device && r->u.u32[8] == w->code &&
           (r->u.u16[18] & w->flags) == w->flags && (w->deadline == 0 || r->u.i64[3] == w->deadline);
}
typedef struct seq_want { uint32_t device; uint16_t seq; } seq_want;
static bool is_dpx_mark(const yrt_event* r, const void* ctx) {
    const seq_want* w = (const seq_want*)ctx;
    return r->source == YRT_SRC_DEVICE && r->kind == YDPX_REC_MARK && r->aux == w->device && r->u.u16[15] == w->seq;
}
static bool is_mark(const yrt_event* r, const void* ctx) {
    const out_want* w = (const out_want*)ctx;
    int64_t t0, t1, t;
    uint32_t fl;
    return pl_xdev_mark_of(r, &t0, &t1, &t, &fl) && r->aux == w->device && t == w->deadline && !(fl & YEYE_MARK_FAILED);
}
typedef struct in_want { uint32_t device; int kind, type, control; } in_want;
static bool is_input(const yrt_event* r, const void* ctx) {
    const in_want* w = (const in_want*)ctx;
    yin_event in;
    if (!pl_xdev_input_of(r, &in)) return false;
    /* the drain joins the role by the record's aux */
    return r->aux == w->device && in.device == w->device && in.kind == w->kind && (w->type < 0 || in.type == w->type) && (w->control < 0 || (int)in.control == w->control);
}

typedef struct din_ctx { uint32_t datum; } din_ctx;
static void din_set(void* ctx, const ydpx_lib* lib) {
    (void)lib;
    ydpxfake_din_at(ydpxfake__now(), ((din_ctx*)ctx)->datum);
}

static int64_t json_int(const yjs_value* o, const char* key) {
    int64_t n;
    return yjs_int64(yjs_get(o, key), &n) == YJS_OK ? n : -1;
}

int main(void) {
    static const char* const fam_eye[] = { "eyelink", "keyboard" };
    static const char* const fam_dpx[] = { "dpx" };
    static const char* const fam_box[] = { "xid" };
    static const char* const fam_mouse[] = { "mouse" };
    static const char* const fam_cam[] = { "webcam" };
    yexp_role roles[5];
    yexp_def def;
    yrt_ring_desc rd;
    char err[400];
    pl_player* p = &g_p;
    (void)fake_el_get_state;
    pl_role* eye, *vpx, *mouse, *cam;
    yscr_trigger_desc te, tv;
    yscr_trigger_info info;
    out_want w;
    in_want iw;
    int i;

    /* the family table */
    CHECK(pl_xdev_kind("eyelink") == PL_X_EYE && pl_xdev_kind("pupil_neon") == PL_X_EYE && pl_xdev_kind("pupil_core") == PL_X_EYE);
    CHECK(pl_xdev_kind("dpx") == PL_X_DPX && pl_xdev_kind("xid") == PL_X_NONE && pl_xdev_kind(NULL) == PL_X_NONE);
    CHECK(pl_xdev_kind("mouse") == PL_X_EYE && pl_xdev_kind("webcam") == PL_X_EYE);

    memset(roles, 0, sizeof roles);
    roles[0].name = "eye";   roles[0].direction = 2; roles[0].family = fam_eye; roles[0].n_family = 2;
    roles[1].name = "mouse"; roles[1].direction = 0; roles[1].family = fam_mouse; roles[1].n_family = 1;
    roles[2].name = "resp";  roles[2].direction = 0; roles[2].family = fam_box; roles[2].n_family = 1;
    roles[3].name = "vpx";   roles[3].direction = 2; roles[3].family = fam_dpx; roles[3].n_family = 1;
    roles[4].name = "cam";   roles[4].direction = 0; roles[4].family = fam_cam; roles[4].n_family = 1;
    CHECK(pl_role_eye_stream(&roles[0]) && pl_role_eye_stream(&roles[1]) && !pl_role_eye_stream(&roles[2]) && !pl_role_eye_stream(&roles[3]));
    memset(&def, 0, sizeof def);
    def.roles = roles;
    def.n_roles = 5;

    if (yrig_parse(&g_rig_p, g_rig, sizeof g_rig - 1, NULL, err, sizeof err) != YRIG_OK) {
        printf("FAIL: the profile: %s\n", err);
        return 1;
    }
    memset(p, 0, sizeof *p);
    p->def = &def;
    p->rig = &g_rig_p;
    p->have_rig = true;
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    CHECK(yrt_ring_open(&p->ring, &rd));
    p->ring_open = true;
    p->roles = (pl_role*)calloc(5, sizeof(pl_role));
    for (i = 0; i < 5; i++) {
        p->roles[i].def = &roles[i];
        p->roles[i].rig = yrig_find(&g_rig_p, roles[i].name);
        p->roles[i].trigger = roles[i].direction ? (i == 0 ? 0 : 1) : -1;
        p->roles[i].stream = -1;
    }
    eye = &p->roles[0];
    mouse = &p->roles[1];
    vpx = &p->roles[3];
    cam = &p->roles[4];

    fake_el_s.now = host_now;
    fake_el_reset();
    fake_el_fill(&g_fns);
    p->test_eyelink_fns = &g_fns;
    ydpxfake_reset();
    p->test_dpx_fill = fill_dpx;

    /* before the screen: the VPixx output opens (its channel's offset is
     * half its video period), the eye output is memory only */
    CHECK(pl_xdev_open(p, vpx, false) == 0);
    CHECK(pl_xdev_open(p, eye, false) == 0);
    CHECK(vpx->x && vpx->device > 0 && ydpx_state((ydpx_dev*)pl_xdev_instance(vpx)) == YDPX_RUNNING);
    CHECK(eye->x && eye->device > 0 && eye->device != vpx->device);
    CHECK(yeye_state((yeye_tracker*)pl_xdev_instance(eye)) == YEYE_CLOSED);
    tv = pl_xdev_trigger(p, vpx);
    te = pl_xdev_trigger(p, eye);
    CHECK(tv.offset_ns == -8333333 / 2 && tv.ctx == pl_xdev_instance(vpx) && strcmp(tv.name, "vpx") == 0);
    CHECK(te.offset_ns == 0 && te.ctx == pl_xdev_instance(eye) && strcmp(te.name, "eye") == 0);
    /* after the screen: the tracker connects and records */
    CHECK(pl_xdev_open(p, eye, true) == 0);
    CHECK(yeye_state((yeye_tracker*)pl_xdev_instance(eye)) == YEYE_RUNNING);
    CHECK(yeye_record_state((yeye_tracker*)pl_xdev_instance(eye)) == YEYE_RECORD_ON);
    if (p->failed) printf("  %s\n", p->error);

    /* a code at a flip on each output */
    memset(&info, 0, sizeof info);
    info.code = 12;
    info.deadline_ns = yrt_now_ns() + YRT_MS(5) + tv.offset_ns;
    tv.fn(tv.ctx, &info);
    w.device = vpx->device; w.code = 12; w.flags = YDPX_OUT_FLIP | YDPX_OUT_PULSE; w.deadline = info.deadline_ns - tv.offset_ns;
    {
        /* the OUT record waits for its MARK, then has the device's time */
        const yrt_event* out = find_rec(is_dpx_out, &w);
        const yrt_event* mark;
        yrt_event ready;
        seq_want sw;
        CHECK(out != NULL);
        if (out) {
            sw.device = vpx->device;
            sw.seq = out->u.u16[19];
            mark = find_rec(is_dpx_mark, &sw);
            CHECK(mark != NULL);
            CHECK(pl_xdev_out_hold(p, out, &ready) == 0);
            if (mark) {
                /* another output's marker is not this one's */
                yrt_event other = *mark;
                other.u.u16[15] = (uint16_t)(other.u.u16[15] + 1u);
                CHECK(pl_xdev_out_hold(p, &other, &ready) == 0);
            }
            if (mark) {
                CHECK(pl_xdev_out_hold(p, mark, &ready) == 1);
                CHECK((ready.u.u16[18] & PL_OUT_MARKED) && ready.u.i64[0] == mark->u.i64[1] && ready.u.i64[2] == mark->u.i64[0]);
                CHECK(ready.u.u32[8] == 12 && ready.u.i64[3] == out->u.i64[3]);
            }
            /* a record whose MARK never comes goes as it is, at the end */
            CHECK(pl_xdev_out_hold(p, out, &ready) == 0);
            CHECK(!pl_xdev_out_stale(p, out->t_ns, &ready));
            CHECK(pl_xdev_out_stale(p, INT64_MAX, &ready) && !(ready.u.u16[18] & PL_OUT_MARKED) && ready.u.i64[0] == out->u.i64[0]);
            CHECK(!pl_xdev_out_stale(p, INT64_MAX, &ready));
            {
                /* a failed write has no marker: taken at once */
                yrt_event failed = *out;
                failed.u.u16[18] = (uint16_t)(failed.u.u16[18] | YDPX_OUT_FAILED);
                CHECK(pl_xdev_out_hold(p, &failed, &ready) == -1);
                CHECK(!pl_xdev_out_stale(p, INT64_MAX, &ready));
            }
        }
    }
    info.code = 7;
    info.deadline_ns = yrt_now_ns() + YRT_MS(5);
    te.fn(te.ctx, &info);
    w.device = eye->device; w.deadline = info.deadline_ns;
    CHECK(find_rec(is_mark, &w) != NULL);

    /* a code from the frame loop: a DOUT pulse at once, a mark at a press */
    CHECK(pl_xdev_out_now(p, vpx, 5, 0) == YDPX_OK);
    w.device = vpx->device; w.code = 5; w.flags = YDPX_OUT_PULSE; w.deadline = 0;
    CHECK(find_rec(is_dpx_out, &w) != NULL);
    {
        int64_t press = yrt_now_ns() - YRT_MS(3);
        CHECK(pl_xdev_out_now(p, eye, 9, press) > 0);
        w.device = eye->device; w.deadline = press;
        CHECK(find_rec(is_mark, &w) != NULL);
    }

    /* inputs: a RESPONSEPixx press (DIN 0, active low) and the tracker's
     * own events, with each role's index */
    {
        din_ctx c;
        ydpx_dev* d = (ydpx_dev*)pl_xdev_instance(vpx);
        ydpx_ident id;
        ydpx_identity(d, &id);
        c.datum = 0x1F;
        CHECK(ydpx_with(d, id.devsel, din_set, &c) == YDPX_OK);
        yrt_sleep_ns(YRT_MS(20));
        c.datum = 0x1E;
        CHECK(ydpx_with(d, id.devsel, din_set, &c) == YDPX_OK);
    }
    iw.device = vpx->device; iw.kind = YIN_KIND_BOX; iw.type = YIN_PRESS; iw.control = 1;
    CHECK(find_rec(is_input, &iw) != NULL);
    iw.device = eye->device; iw.kind = YIN_KIND_EYE; iw.type = -1; iw.control = -1;
    CHECK(find_rec(is_input, &iw) != NULL);

    /* the samples leave the stream each frame */
    {
        yjs_arena a;
        const yjs_value* arr, *o;
        yrt_sleep_ns(YRT_MS(100));
        CHECK(pl_xdev_frame(p) == 0);
        yjs_arena_init_heap(&a, 0);
        arr = pl_xdev_session_end(p, &a);
        CHECK(arr && arr->n == 2);
        o = arr ? yjs_at(arr, 0) : NULL;   /* role order: eye first */
        CHECK(o && json_int(o, "rows") >= 50 && json_int(o, "dropped") == 0 && json_int(o, "record_restarts") == 0);
        yjs_arena_free(&a);
    }

    /* a lost link ends the recording; after the reconnect the frame loop
     * asks for it again */
    {
        yeye_tracker* e = (yeye_tracker*)pl_xdev_instance(eye);
        int64_t end;
        FAKE_ST(&fake_el_s.link_down, 1);
        end = yrt_now_ns() + YRT_S(3);
        while (yeye_state(e) == YEYE_RUNNING && yrt_now_ns() < end) yrt_sleep_ns(YRT_MS(5));
        CHECK(yeye_state(e) != YEYE_RUNNING);
        FAKE_ST(&fake_el_s.link_down, 0);
        end = yrt_now_ns() + YRT_S(10);
        while (yeye_record_state(e) != YEYE_RECORD_ON && yrt_now_ns() < end) {
            CHECK(pl_xdev_frame(p) == 0);
            yrt_sleep_ns(YRT_MS(16));
        }
        CHECK(yeye_record_state(e) == YEYE_RECORD_ON);
        CHECK(pl_xdev_frame(p) == 0);   /* sees it on */

        /* a recording stopped on the tracker (the operator), with no
         * reconnect, stays stopped past the retry interval */
        CHECK(yeye_record_stop(e, YRT_S(2)) == YEYE_OK && yeye_record_state(e) == YEYE_RECORD_OFF);
        end = yrt_now_ns() + YRT_MS(1300);
        while (yrt_now_ns() < end) {
            CHECK(pl_xdev_frame(p) == 0);
            yrt_sleep_ns(YRT_MS(16));
        }
        CHECK(yeye_record_state(e) == YEYE_RECORD_OFF);
        CHECK(yeye_record_start(e, YRT_S(2)) == YEYE_OK);
    }

    /* the mouse family: the rig's "mouse:" role opens ysp/eye.h's MOUSE
     * backend through yrig_eye_desc(), and the screen's mouse positions are
     * its gaze */
    {
        yeye_sample s;
        yeye_info ei;
        yin_event m;
        int64_t end;
        CHECK(pl_xdev_open(p, mouse, false) == 0);   /* its memory */
        CHECK(yeye_state((yeye_tracker*)pl_xdev_instance(mouse)) == YEYE_CLOSED);
        CHECK(pl_xdev_open(p, mouse, true) == 0);
        if (p->failed) printf("  %s\n", p->error);
        CHECK(yeye_state((yeye_tracker*)pl_xdev_instance(mouse)) == YEYE_RUNNING);
        yeye_info_get((yeye_tracker*)pl_xdev_instance(mouse), &ei);
        CHECK(ei.backend == YEYE_BACKEND_MOUSE);
        CHECK(p->xdev_feeds);
        memset(&m, 0, sizeof m);
        m.kind = YIN_KIND_MOUSE;
        m.type = YIN_SAMPLE;
        m.control = YIN_AXIS_POSITION;
        m.x = 123.0f;
        m.y = 45.0f;
        m.t = yrt_now_ns();
        pl_xdev_input(p, &m);
        end = yrt_now_ns() + YRT_S(1);
        memset(&s, 0, sizeof s);
        while (yrt_now_ns() < end && !(yeye_newest((yeye_tracker*)pl_xdev_instance(mouse), &s) && (s.flags & YEYE_LEFT) && s.x[0] == 123.0f))
            yrt_sleep_ns(YRT_MS(2));
        CHECK((s.flags & YEYE_LEFT) && s.x[0] == 123.0f && s.y[0] == 45.0f);
    }

    /* the webcam family: refused by name before any memory or the screen */
    CHECK(pl_xdev_open(p, cam, false) == -1 && p->failed && strstr(p->error, "'cam'") && strstr(p->error, "webcam"));
    CHECK(!cam->x);
    p->failed = false;
    p->error[0] = '\0';

    /* the end: recordings stopped, the last samples read, every instance
     * closed */
    CHECK(pl_xdev_end(p) == 0);
    CHECK(yeye_record_state((yeye_tracker*)pl_xdev_instance(eye)) == YEYE_RECORD_OFF);
    {
        yjs_arena a;
        const yjs_value* arr;
        yjs_arena_init_heap(&a, 0);
        arr = pl_xdev_session_end(p, &a);
        CHECK(arr && arr->n == 3);
        if (arr && arr->n == 3) {
            const yjs_value* o = yjs_at(arr, 2);   /* vpx */
            CHECK(json_int(o, "outs") >= 2 && json_int(o, "outs_failed") == 0 && json_int(o, "events") >= 1);
            CHECK(json_int(yjs_at(arr, 0), "record_restarts") >= 1);
        }
        yjs_arena_free(&a);
    }
    for (i = 0; i < 5; i++) pl_xdev_close(p, &p->roles[i]);
    CHECK(yeye_state((yeye_tracker*)pl_xdev_instance(eye)) == YEYE_CLOSED);
    CHECK(ydpxfake_g.opens >= 1 && ydpxfake_g.closes == ydpxfake_g.opens);
    CHECK(fake_el_s.closes >= 1);
    yrt_ring_close(&p->ring);
    if (p->failed) printf("  player: %s\n", p->error);
    /* the player's blocks (pl_alloc()) */
    {
        void* b = p->blocks;
        while (b) {
            void* n = *(void**)b;
            free(b);
            b = n;
        }
    }
    free(p->roles);
    printf("%s: %d failure%s\n", g_fail ? "FAIL" : "ok", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
