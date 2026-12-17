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
 * takes the screen's mouse positions (with no gaze role, not its buttons);
 * the session's end stops the
 * recording; every instance closes. The frame loop's part (events.csv, the
 * rows' output counts, streams/<role>.csv) runs in a real window
 * (tests/player/real_test.py, case devices).
 *
 * The close's gate (0.19.0): a sink's push into the input bridge stops
 * when the gate is off, and the close waits for a push in progress up to
 * PL_GATE_WAIT_NS (gate_cases(), and a held box push through
 * pl_xdev_quiet()).
 *
 * The tracker's file (0.18.0): the EyeLink role opens one on the Host PC
 * with a name from the time, before its recording; the end copies it into
 * the data set's folder with its size and SHA-256 (the main run, whose
 * link was lost, so the file is not complete), and edf_cases() runs four
 * more sessions: a whole one, the rig's "edf": false, a transfer that
 * fails, and an early end through pl_close() with a data set open.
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
#include <time.h>
#if defined(_WIN32)
#include <direct.h>
#include <process.h>
#define dt_mkdir(d) _mkdir(d)
#define dt_rmdir(d) _rmdir(d)
#define dt_pid() _getpid()
#else
#include <sys/stat.h>
#include <unistd.h>
#define dt_mkdir(d) mkdir((d), 0700)
#define dt_rmdir(d) rmdir(d)
#define dt_pid() getpid()
#endif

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

static const char* json_str(const yjs_value* o, const char* key) {
    const yjs_value* v = o ? yjs_get(o, key) : NULL;
    return v && v->type == YJS_STRING ? v->u.s : "";
}

/* --- the tracker's file ---------------------------------------------------- */

static char g_dir[64];   /* the runs' data set folder, in the working one */

/* The name the player gives a file: Y, 7 base-36 digits of the open's
 * time in seconds, .EDF. -1 when it is not that. */
static int64_t edf_time(const char* name) {
    int64_t v = 0;
    int i;
    if (strlen(name) != 12 || name[0] != 'Y' || strcmp(name + 8, ".EDF") != 0) return -1;
    for (i = 1; i < 8; i++) {
        char c = name[i];
        if (c >= '0' && c <= '9') v = v * 36 + (c - '0');
        else if (c >= 'A' && c <= 'Z') v = v * 36 + (c - 'A' + 10);
        else return -1;
    }
    return v;
}

/* The fake's bytes (eye_fake_eyelink.h, receive_data_file()) and their
 * SHA-256, computed here, not by the player's code. */
static void fake_sha(int n, char hex[65]) {
    ypak_sha256_state st;
    uint8_t d[32];
    int i;
    ypak_sha256_init(&st);
    for (i = 0; i < n; i++) {
        unsigned char b = (unsigned char)(i * 7);
        ypak_sha256_update(&st, &b, 1);
    }
    ypak_sha256_final(&st, d);
    for (i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
}

/* The file's size, -1 when it is not there. */
static long file_size(const char* path) {
    FILE* f = fopen(path, "rb");
    long n;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fclose(f);
    return n;
}

static bool exists(const char* dir, const char* name) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    return file_size(path) >= 0;
}

/* A copy that happened: the file in the folder, its bytes and SHA-256 the
 * fake's, no .part, and session.json's object says so. */
static void check_copied(const yjs_value* edf, const char* dir, const char* role, bool complete) {
    char path[256], want[65];
    snprintf(path, sizeof path, "%s/%s.edf", dir, role);
    fake_sha(fake_el_s.edf_bytes, want);
    CHECK(edf != NULL);
    CHECK(file_size(path) == fake_el_s.edf_bytes);
    snprintf(path, sizeof path, "%s.edf.part", role);
    CHECK(!exists(dir, path));
    if (!edf) return;
    CHECK(edf_time(json_str(edf, "host_file")) > 0);
    CHECK(strcmp(json_str(edf, "sha256"), want) == 0);
    CHECK(json_int(edf, "bytes") == fake_el_s.edf_bytes);
    snprintf(path, sizeof path, "%s.edf", role);
    CHECK(strcmp(json_str(edf, "file"), path) == 0);
    CHECK(yjs_get(edf, "complete") && yjs_get(edf, "complete")->type == (complete ? YJS_TRUE : YJS_FALSE));
    CHECK(yjs_get(edf, "error") == NULL);
    /* the transfer asked for the file the open named */
    CHECK(strcmp(fake_el_s.received_src, json_str(edf, "host_file")) == 0);
}

/* One eyelink role "eye" alone, as a run binds it, on a player of its own. */
static pl_player g_p2;
static yrig_profile g_rig2;
static yexp_role g_role2;
static yexp_def g_def2;
static unsigned char g_ring2[YRT_RING_BYTES(4096)];
static const char* const g_fam2[] = { "eyelink" };

static pl_role* edf_setup(const char* rig, const char* out) {
    pl_player* p = &g_p2;
    yrt_ring_desc rd;
    char err[400];
    memset(&g_role2, 0, sizeof g_role2);
    g_role2.name = "eye";
    g_role2.direction = 2;
    g_role2.family = g_fam2;
    g_role2.n_family = 1;
    memset(&g_def2, 0, sizeof g_def2);
    g_def2.roles = &g_role2;
    g_def2.n_roles = 1;
    if (yrig_parse(&g_rig2, rig, strlen(rig), NULL, err, sizeof err) != YRIG_OK) {
        printf("FAIL: the profile: %s\n", err);
        g_fail++;
        return NULL;
    }
    memset(p, 0, sizeof *p);
    p->def = &g_def2;
    p->rig = &g_rig2;
    p->have_rig = true;
    p->args.out_dir = out;
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring2;
    rd.bytes = sizeof g_ring2;
    CHECK(yrt_ring_open(&p->ring, &rd));
    p->ring_open = true;
    p->roles = (pl_role*)calloc(1, sizeof(pl_role));
    p->roles[0].def = &g_role2;
    p->roles[0].rig = yrig_find(&g_rig2, "eye");
    p->roles[0].trigger = 0;
    p->roles[0].stream = -1;
    p->test_eyelink_fns = &g_fns;
    fake_el_reset();
    fake_el_s.edf_check_src = 1;
    CHECK(pl_xdev_open(p, &p->roles[0], true) == 0);
    if (p->failed) printf("  %s\n", p->error);
    return &p->roles[0];
}

static void edf_teardown(void) {
    pl_player* p = &g_p2;
    void* b = p->blocks;
    pl_xdev_close(p, &p->roles[0]);
    if (p->ring_open) yrt_ring_close(&p->ring);
    while (b) {
        void* n = *(void**)b;
        free(b);
        b = n;
    }
    p->blocks = NULL;
    free(p->roles);
    p->roles = NULL;
}

/* session.json's start row and end row of the role */
static void edf_rows(pl_player* p, pl_role* r, yjs_arena* a, yjs_value** start, const yjs_value** end) {
    const yjs_value* arr;
    *start = yjs_new(a, YJS_OBJECT);
    pl_xdev_session(p, r, a, *start);
    arr = pl_xdev_session_end(p, a);
    *end = arr && arr->n == 1 ? yjs_at(arr, 0) : NULL;
}

static const char g_rig_eye[] =
    "{\"format\": \"ysp-rig 1\", \"rig\": \"r\", \"written\": \"2026-12-15T10:00:00Z\", \"roles\": {\n"
    " \"eye\": {\"family\": \"eyelink\", \"key\": \"eyelink:100.1.1.1\"}}}\n";
static const char g_rig_off[] =
    "{\"format\": \"ysp-rig 1\", \"rig\": \"r\", \"written\": \"2026-12-15T10:00:00Z\", \"roles\": {\n"
    " \"eye\": {\"family\": \"eyelink\", \"key\": \"eyelink:100.1.1.1\", \"options\": {\"edf\": false}}}}\n";

static void edf_cases(void) {
    pl_player* p = &g_p2;
    pl_role* r;
    yjs_arena a;
    yjs_value* start;
    const yjs_value* end;
    char path[256];

    /* a whole session: opened before the recording, closed, copied */
    {
        int64_t t0 = (int64_t)time(NULL), t1, t;
        int closes;
        r = edf_setup(g_rig_eye, g_dir);
        t1 = (int64_t)time(NULL);
        CHECK(r && fake_el_s.file_open && fake_el_s.data_starts >= 1);
        t = edf_time(fake_el_s.file_name);
        CHECK(t >= t0 && t <= t1);
        CHECK(pl_xdev_edf_pending(p));
        yrt_sleep_ns(YRT_MS(50));
        CHECK(pl_xdev_end(p) == 0);
        closes = fake_el_s.file_closes;
        CHECK(pl_xdev_edf(p) == 0 && !p->failed);
        if (p->failed) printf("  %s\n", p->error);
        CHECK(fake_el_s.file_closes == closes + 1 && !fake_el_s.file_open);
        CHECK(!pl_xdev_edf_pending(p));
        CHECK(pl_xdev_edf(p) == 0 && fake_el_s.receives == 1);   /* once */
        yjs_arena_init_heap(&a, 0);
        edf_rows(p, r, &a, &start, &end);
        CHECK(strcmp(json_str(start, "edf_host_file"), fake_el_s.file_name) == 0);
        CHECK(yjs_get(start, "edf_off") == NULL);
        check_copied(end ? yjs_get(end, "edf") : NULL, g_dir, "eye", true);
        yjs_arena_free(&a);
        edf_teardown();
        snprintf(path, sizeof path, "%s/eye.edf", g_dir);
        CHECK(remove(path) == 0);
    }

    /* the rig profile's "edf": false: no file opened, none copied */
    {
        r = edf_setup(g_rig_off, g_dir);
        CHECK(r && !fake_el_s.file_ever && fake_el_s.data_starts >= 1);
        CHECK(!pl_xdev_edf_pending(p));
        CHECK(pl_xdev_end(p) == 0);
        CHECK(pl_xdev_edf(p) == 0 && !p->failed);
        CHECK(fake_el_s.receives == 0 && fake_el_s.file_closes == 0);
        CHECK(!exists(g_dir, "eye.edf"));
        yjs_arena_init_heap(&a, 0);
        edf_rows(p, r, &a, &start, &end);
        CHECK(yjs_get(start, "edf_off") && yjs_get(start, "edf_off")->type == YJS_TRUE);
        CHECK(yjs_get(start, "edf_host_file") == NULL);
        CHECK(end && yjs_get(end, "edf") == NULL);
        yjs_arena_free(&a);
        edf_teardown();
    }

    /* a transfer that fails: reported, never silent, no part file left */
    {
        const yjs_value* f;
        r = edf_setup(g_rig_eye, g_dir);
        FAKE_ST(&fake_el_s.edf_fail, 1);
        CHECK(pl_xdev_end(p) == 0);
        CHECK(pl_xdev_edf(p) == 1);
        CHECK(p->failed && strstr(p->error, "'eye'") && strstr(p->error, fake_el_s.file_name) && strstr(p->error, "not copied") &&
              strstr(p->error, "Host PC"));
        CHECK(!exists(g_dir, "eye.edf") && !exists(g_dir, "eye.edf.part"));
        yjs_arena_init_heap(&a, 0);
        edf_rows(p, r, &a, &start, &end);
        f = end ? yjs_get(end, "edf") : NULL;
        CHECK(f && strcmp(json_str(f, "host_file"), fake_el_s.file_name) == 0 && json_str(f, "error")[0] && !yjs_get(f, "sha256") &&
              !yjs_get(f, "file"));
        yjs_arena_free(&a);
        edf_teardown();
    }

    /* an early end (an error in the run): pl_close() still copies the
     * file, with the recording on, and puts devices_end in session.json */
    {
        static const ytr_col cols[] = { YTR_COL_TEXT("participant", "1") };
        static char text[1 << 16];
        char ds[96];
        yds_desc d;
        FILE* f;
        size_t n;
        yjs_arena ja;
        yjs_value* root = NULL;
        yjs_error je;
        const yjs_value* arr, *e;
        snprintf(ds, sizeof ds, "%s/ds", g_dir);
        r = edf_setup(g_rig_eye, ds);
        CHECK(r && yeye_record_state((yeye_tracker*)pl_xdev_instance(r)) == YEYE_RECORD_ON);
        memset(&d, 0, sizeof d);
        d.dir = ds;
        d.trial_cols = cols;
        d.n_trial_cols = 1;
        CHECK(yds_open(&p->ds, &d));
        p->ds_open = true;
        pl_close(p);   /* the error path's close: frees the blocks, closes the role */
        /* the instance is freed: the fake says what happened */
        CHECK(fake_el_s.receives == 1 && !fake_el_s.recording && fake_el_s.file_closes == 1);
        snprintf(path, sizeof path, "%s/session.json", ds);
        f = fopen(path, "rb");
        n = f ? fread(text, 1, sizeof text - 1, f) : 0;
        if (f) fclose(f);
        yjs_arena_init_heap(&ja, 0);
        CHECK(n > 0 && yjs_parse(&ja, text, n, NULL, &root, &je) == YJS_OK);
        arr = root ? yjs_get(root, "devices_end") : NULL;
        e = arr && arr->n == 1 ? yjs_at(arr, 0) : NULL;
        CHECK(e && strcmp(json_str(e, "role"), "eye") == 0);
        check_copied(e ? yjs_get(e, "edf") : NULL, ds, "eye", true);
        yjs_arena_free(&ja);
        p->blocks = NULL;
        free(p->roles);
        p->roles = NULL;
        {
            static const char* const files[] = { "eye.edf", "session.json", "trials.csv", "frames.csv", "events.csv", "clock.csv" };
            size_t k;
            for (k = 0; k < sizeof files / sizeof files[0]; k++) {
                snprintf(path, sizeof path, "%s/%s", ds, files[k]);
                (void)remove(path);
            }
            snprintf(path, sizeof path, "%s/streams", ds);
            (void)dt_rmdir(path);
            CHECK(dt_rmdir(ds) == 0);
        }
    }

    /* a start that fails before the data set: the name to stderr, done */
    {
        r = edf_setup(g_rig_eye, g_dir);
        CHECK(pl_xdev_edf_pending(p));
        pl_xdev_edf_left(p);
        CHECK(!pl_xdev_edf_pending(p) && fake_el_s.receives == 0);
        edf_teardown();
    }
}

/* A sink's gate into the input bridge (pl_gate_*, devices.c), with no
 * thread: a push in progress is an enter with no leave yet */
static void gate_cases(void) {
    pl_gate g;
    int64_t t0, dt;
    memset(&g, 0, sizeof g);
    CHECK(pl_gate_enter(&g));   /* open: the push goes */
    pl_gate_leave(&g);
    CHECK(pl_gate_wait(&g, 0));
    CHECK(pl_gate_enter(&g));   /* a push in progress ... */
    pl_gate_off(&g);
    CHECK(!pl_gate_enter(&g));   /* ... the gate off: no new one */
    t0 = yrt_now_ns();
    CHECK(!pl_gate_wait(&g, YRT_MS(100)));   /* waits for it, then gives up */
    dt = yrt_now_ns() - t0;
    CHECK(dt >= YRT_MS(100) && dt < YRT_MS(600));
    pl_gate_leave(&g);   /* it ends */
    t0 = yrt_now_ns();
    CHECK(pl_gate_wait(&g, YRT_S(1)));
    CHECK(yrt_now_ns() - t0 < YRT_MS(50));
    CHECK(!pl_gate_enter(&g) && g.busy == 0);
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

    snprintf(g_dir, sizeof g_dir, "devices_test_edf.%d", (int)dt_pid());
    CHECK(dt_mkdir(g_dir) == 0);
    p->args.out_dir = g_dir;
    fake_el_s.now = host_now;
    fake_el_reset();
    fake_el_s.edf_check_src = 1;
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
    /* its file, opened before the recording */
    CHECK(fake_el_s.file_open && edf_time(fake_el_s.file_name) > 0);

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
        /* no gaze role reads it (0.19.0): the right button held is a
         * response, not a blink, so the gaze goes on */
        m.type = YIN_PRESS;
        m.control = 3;
        m.t = yrt_now_ns();
        pl_xdev_input(p, &m);
        m.type = YIN_SAMPLE;
        m.control = YIN_AXIS_POSITION;
        m.x = 77.0f;
        m.t = yrt_now_ns();
        pl_xdev_input(p, &m);
        end = yrt_now_ns() + YRT_S(1);
        memset(&s, 0, sizeof s);
        while (yrt_now_ns() < end && !(yeye_newest((yeye_tracker*)pl_xdev_instance(mouse), &s) && s.t >= m.t))
            yrt_sleep_ns(YRT_MS(2));
        CHECK(s.t >= m.t && (s.flags & YEYE_LEFT) && s.x[0] == 77.0f);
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
    /* the file: the lost link closed it, so no close; copied, not complete */
    {
        int closes = fake_el_s.file_closes;
        CHECK(pl_xdev_edf(p) == 0);
        CHECK(fake_el_s.file_closes == closes);
    }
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
            check_copied(yjs_get(yjs_at(arr, 0), "edf"), g_dir, "eye", false);
            CHECK(yjs_get(yjs_at(arr, 1), "edf") == NULL);   /* the mouse: no file */
        }
        yjs_arena_free(&a);
    }
    /* the close's quiet (0.19.0): a box reader held inside a push; the
     * quiet waits PL_GATE_WAIT_NS for it, then goes on */
    {
        int64_t t0 = yrt_now_ns(), dt;
        CHECK(pl_gate_enter(&p->dev_gate));
        pl_xdev_quiet(p);
        dt = yrt_now_ns() - t0;
        CHECK(dt >= PL_GATE_WAIT_NS && dt < PL_GATE_WAIT_NS + YRT_S(1));
        CHECK(!pl_gate_enter(&p->dev_gate));   /* off: no push after it */
        pl_gate_leave(&p->dev_gate);
        CHECK(pl_gate_wait(&p->dev_gate, 0));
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
    {
        char path[256];
        snprintf(path, sizeof path, "%s/eye.edf", g_dir);
        CHECK(remove(path) == 0);
    }
    gate_cases();
    edf_cases();
    CHECK(dt_rmdir(g_dir) == 0);
    printf("%s: %d failure%s\n", g_fail ? "FAIL" : "ok", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
