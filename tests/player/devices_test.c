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
 * fails, and an early end through pl_close() with a data set open (from
 * 0.21.0 with the close's log rows in events.csv).
 *
 * A box's identity and log (0.23.0, box_cases()): session.json's port,
 * port key, serial number, location and pin of a box role, and its TEXT
 * records joined into device_text rows, from a ysp/device.h instance on
 * a pseudo-terminal (Linux) and from made records.
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1   /* the fakes' clock_gettime() and nanosleep() under -std=c11 */
#endif
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#if defined(PL_DEVICES_MUT)
/* the mutation runner (tests/mutate/player_devices.toml) and ctest's
 * test_player_devices_seam: the player's sources compiled in, devices.c
 * the mutated copy. ysp/device.h's port listing is the test's (its test
 * seam, YDEV__LIST_PORTS, as tests/adapt/device_test.c uses it), so a
 * pseudo-terminal can be a listed USB port: seam_cases(). */
struct yser_port_info;
static int dt_list_ports(struct yser_port_info* out, int max);
#define YDEV__LIST_PORTS(out, max) dt_list_ports(out, max)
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
#if defined(__linux__)
#include <fcntl.h>
#include <sys/ioctl.h>
#endif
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
    p->roles[0].clock_stream = -1;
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

static const char g_rig_early[] =
    "{\"format\": \"ysp-rig 1\", \"rig\": \"r\", \"written\": \"2026-12-18T10:00:00Z\", \"roles\": {\n"
    " \"eye\": {\"family\": \"eyelink\", \"key\": \"eyelink:100.1.1.1\", \"options\": {\n"
    "   \"commands\": [\"bad_setting = 1\", \"sample_rate = 1000\"], \"restore\": [\"sample_rate\", \"no_such_variable\"]}}}}\n";

typedef struct log_row log_row;
static int log_rows(const char* dir, log_row* out, int cap);
static void edf_early_log(const char* ds);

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
     * file, with the recording on, and puts devices_end in session.json.
     * From 0.21.0 it also closes the tracker before the data set, after
     * devices_end, and writes the close's log rows: the RESTORE and the
     * closed state (edf_early_log()) */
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
        r = edf_setup(g_rig_early, ds);
        CHECK(r && yeye_record_state((yeye_tracker*)pl_xdev_instance(r)) == YEYE_RECORD_ON);
        memset(&d, 0, sizeof d);
        d.dir = ds;
        d.trial_cols = cols;
        d.n_trial_cols = 1;
        CHECK(yds_open(&p->ds, &d));
        p->ds_open = true;
        /* the drain's buffer is pl_outputs_open()'s; pl_close() makes the
         * event queue that pl_run() did not */
        p->dev_recs = (yrt_event*)calloc(PL_DEV_DRAIN, sizeof(yrt_event));
        yrt_sleep_ns(YRT_MS(150));   /* the reader reads EyeLink's mode every 50 ms */
        pl_close(p);   /* the error path's close: frees the blocks, closes the role */
        free(p->dev_recs);
        p->dev_recs = NULL;
        /* the instance is freed: the fake says what happened */
        CHECK(fake_el_s.receives == 1 && !fake_el_s.recording && fake_el_s.file_closes == 1);
        CHECK(fake_el_s.connected == 0);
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
        /* written before the close: the tracker still running, the
         * connect's one refused command */
        CHECK(e && strcmp(json_str(e, "state"), "running") == 0 && json_int(e, "commands_failed") == 1);
        CHECK(e && json_int(e, "eyelink_mode") == YEYE_EL_MODE_RECORD);   /* taken before the recording stopped */
        /* the recording's stop read its last samples (pl_xdev_end()) */
        CHECK(e && json_int(e, "rows") > 0 && json_int(e, "rows") == json_int(e, "samples"));
        CHECK(root && yjs_get(root, "device_ring_lost") && json_int(root, "device_ring_lost") == 0);
        yjs_arena_free(&ja);
        edf_early_log(ds);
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

    /* the early end's close (0.21.0) with a push in progress into the
     * bridge: it waits PL_GATE_WAIT_NS, then leaves the tracker open, as
     * yeye_close() would join a reader stuck in that push, and the screen's
     * close (pl_xdev_quiet()) does not wait for it again; with the push
     * done it closes the tracker */
    {
        pl_gate* g;
        int64_t t0, dt;
        r = edf_setup(g_rig_eye, g_dir);
        g = r ? pl_xdev_gate(r) : NULL;
        CHECK(g && pl_gate_enter(g));
        t0 = yrt_now_ns();
        CHECK(pl_xdev_close_eyes_early(p) == 0 && pl_xdev_eyes_open(p));
        dt = yrt_now_ns() - t0;
        CHECK(dt >= PL_GATE_WAIT_NS && dt < PL_GATE_WAIT_NS + YRT_MS(500));
        CHECK(r && yeye_state((yeye_tracker*)pl_xdev_instance(r)) == YEYE_RUNNING);
        /* the screen's close: no second full wait for that push */
        t0 = yrt_now_ns();
        pl_xdev_quiet(p);
        CHECK(yrt_now_ns() - t0 < YRT_MS(100));
        if (g) pl_gate_leave(g);
        CHECK(pl_xdev_close_eyes_early(p) == 1 && !pl_xdev_eyes_open(p));
        CHECK(r && yeye_state((yeye_tracker*)pl_xdev_instance(r)) == YEYE_CLOSED);
        CHECK(g && !pl_gate_enter(g));   /* the gate stays off */
        edf_teardown();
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

/* --- the tracker's log (0.20.0) --------------------------------------------- */

/* Every record in the role's ring so far through pl_xdev_log(), as the
 * frame loop's drain gives it: the inputs and marks are the drain's. */
static int log_drain(pl_player* p) {
    static yrt_event recs[512];
    int n, i, k = 0;
    while ((n = yrt_ring_drain(&p->ring, recs, 512)) > 0)
        for (i = 0; i < n; i++)
            if (pl_xdev_log(p, &recs[i]) == 1) k++;
    return k;
}

/* The made eye texts' next number: after the instance's own, as
 * ysp/eye.h numbers an instance's texts from 0, one by one. */
static unsigned char g_eye_no;

/* A text as ysp/eye.h v0.11.0 writes it (yeye__text()): "<what> <piece>",
 * a piece of 36 minus the what's length characters, the text's number at
 * YEYE_TEXT_NO and the record's index at YEYE_TEXT_PIECE; a full piece
 * continues, a shorter one (empty if need be) ends the text; every record
 * at the text's time. Into the ring, for log_drain(); drop has a bit for
 * each index the ring does not get. tests/adapt/eye_test.c checks the
 * rule against eye.h itself. */
static void eye_text(yrt_ring* ring, uint32_t device, int64_t t, const char* what, const char* text, unsigned drop) {
    size_t n = strlen(text), i = 0, w = strlen(what), room = 36 - w, k;
    int pieces = 0;
    do {
        yrt_event e;
        memset(&e, 0, sizeof e);
        e.source = YRT_SRC_EYE;
        e.kind = YEYE_REC_TEXT;
        e.aux = device;
        e.t_ns = t;
        k = n - i < room ? n - i : room;
        memcpy(e.u.text, what, w);
        e.u.text[w] = ' ';
        memcpy(e.u.text + w + 1, text + i, k);
        e.u.bytes[YEYE_TEXT_NO] = g_eye_no;
        e.u.bytes[YEYE_TEXT_PIECE] = (unsigned char)pieces;
        if (pieces >= 32 || !(drop >> pieces & 1u)) CHECK(yrt_ring_push(ring, &e) == 0);
        i += k;
        pieces++;
    } while (k == room);
    g_eye_no++;
}

/* One TEXT record "<what> <piece>" of the role with its number and index,
 * pushed as it is: the ring's return (YRT_ERR_FULL when it refuses it). */
static int eye_rec(yrt_ring* ring, uint32_t device, int64_t t, const char* text, unsigned no, unsigned piece) {
    yrt_event e;
    memset(&e, 0, sizeof e);
    e.source = YRT_SRC_EYE;
    e.kind = YEYE_REC_TEXT;
    e.aux = device;
    e.t_ns = t;
    {
        size_t k = strlen(text);
        CHECK(k < YEYE_TEXT_NO);
        if (k >= YEYE_TEXT_NO) k = YEYE_TEXT_NO - 1;
        memcpy(e.u.text, text, k);   /* the memset's zero ends it */
    }
    e.u.bytes[YEYE_TEXT_NO] = (unsigned char)no;
    e.u.bytes[YEYE_TEXT_PIECE] = (unsigned char)piece;
    return yrt_ring_push(ring, &e);
}

/* s into out, cut to cap; not snprintf, which GCC 15 warns may cut */
static void cut(char* out, size_t cap, const char* s) {
    size_t n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

/* events.csv's eye_ rows of the data set, in order: kind, code and text
 * (the last column; no text here has a comma). */
struct log_row { char t[24]; char kind[24]; char role[16]; char code[24]; char flags[8]; char trial[16]; char text[300]; };
static int log_rows_of(const char* dir, const char* prefix, log_row* out, int cap) {
    char path[256], line[1024];
    FILE* f;
    int n = 0;
    snprintf(path, sizeof path, "%s/events.csv", dir);
    if (!(f = fopen(path, "rb"))) return -1;
    while (n < cap && fgets(line, sizeof line, f)) {
        char* col[20];
        char* c = line;
        int k = 0;
        line[strcspn(line, "\r\n")] = '\0';
        while (k < 19) {
            col[k++] = c;
            c = strchr(c, ',');
            if (!c) break;
            *c++ = '\0';
        }
        if (k < 19 || !c) continue;
        col[19] = c;
        if (strncmp(col[2], prefix, strlen(prefix)) != 0) continue;
        cut(out[n].t, sizeof out[n].t, col[0]);
        cut(out[n].kind, sizeof out[n].kind, col[2]);
        cut(out[n].role, sizeof out[n].role, col[3]);
        cut(out[n].trial, sizeof out[n].trial, col[1]);
        cut(out[n].code, sizeof out[n].code, col[8]);
        cut(out[n].flags, sizeof out[n].flags, col[17]);
        {
            /* a text with a comma or a quote is quoted, its quotes doubled */
            const char* q = col[19];
            size_t len = strlen(q), at = 0, j;
            if (len >= 2 && q[0] == '"' && q[len - 1] == '"') {
                for (j = 1; j + 1 < len && at + 1 < sizeof out[n].text; j++) {
                    out[n].text[at++] = q[j];
                    if (q[j] == '"') j++;
                }
                out[n].text[at] = '\0';
            } else {
                cut(out[n].text, sizeof out[n].text, q);
            }
        }
        n++;
    }
    fclose(f);
    return n;
}
static int log_rows(const char* dir, log_row* out, int cap) { return log_rows_of(dir, "eye_", out, cap); }

/* events.csv of pl_close()'s early end (edf_cases()): the connect's rows,
 * the recording off and the file's copy (the copy stops the recording),
 * then the close's rows: the RESTORE of the one saved value with its
 * texts, and the state closed as the last row. */
static void edf_early_log(const char* ds) {
    static log_row rows[128];
    int n = log_rows(ds, rows, 128), i, connect = -1, receive = -1, restore = -1, off = -1, closed = -1, restores = 0;
    CHECK(n > 0);
    for (i = 0; i < n; i++) {
        if (strcmp(rows[i].kind, "eye_command") == 0 && strcmp(rows[i].text, "connect") == 0) connect = i;
        if (strcmp(rows[i].kind, "eye_file") == 0 && strcmp(rows[i].text, "receive") == 0) receive = i;
        if (strcmp(rows[i].kind, "eye_command") == 0 && strcmp(rows[i].text, "restore") == 0) {
            restore = i;
            restores++;
        }
        if (strcmp(rows[i].kind, "eye_record") == 0 && strcmp(rows[i].text, "off") == 0) off = i;
        if (strcmp(rows[i].kind, "eye_state") == 0 && strcmp(rows[i].text, "closed") == 0) closed = i;
    }
    CHECK(connect >= 0 && receive > connect && restore > receive && restores == 1);
    CHECK(restore >= 0 && restore + 2 < n && strcmp(rows[restore].code, "0") == 0 && strcmp(rows[restore + 1].text, "cmd sample_rate = 1000") == 0 &&
          strcmp(rows[restore + 2].text, "reply ok sample_rate = 1000") == 0);
    CHECK(off > connect && off < receive && closed > restore && closed == n - 1);
    if (restore < 0 || closed < 0)
        for (i = 0; i < n; i++) printf("  row %d: %s %s '%s'\n", i, rows[i].kind, rows[i].code, rows[i].text);
}

static long count_lines(const char* path) {
    char line[512];
    long n = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) n++;
    fclose(f);
    return n;
}

static const char g_rig_log[] =
    "{\"format\": \"ysp-rig 1\", \"rig\": \"r\", \"written\": \"2026-12-17T10:00:00Z\", \"roles\": {\n"
    " \"eye\": {\"family\": \"eyelink\", \"key\": \"eyelink:100.1.1.1\", \"options\": {\"edf\": false,\n"
    "   \"commands\": [\"bad_setting = 1\", \"sample_rate = 1000\"], \"restore\": [\"sample_rate\", \"no_such_variable\"]}}}}\n";

/* A session's log into a data set: the connect's SAVE and CONNECT records
 * with their texts, CLOCKS once a second into streams/eye_clocks.csv, the
 * end's counts (commands_failed, eyelink_mode) before the close, then the
 * close's RESTORE after pl_xdev_close_eyes(). Then made TEXT records at the
 * joining's edges: a text of whole pieces waits for the role's next
 * record; one past the side buffer's slot is cut and flagged; a mark's
 * text makes no row; two texts of one what at two times are two rows. */
static void log_cases(void) {
    static const ytr_col cols[] = { YTR_COL_TEXT("participant", "1") };
    static log_row rows[512];
    pl_player* p = &g_p2;
    pl_role* r;
    yds_desc d;
    char ds[96], path[256];
    int n, i, k;
    yjs_arena a;
    const yjs_value* arr;
    snprintf(ds, sizeof ds, "%s/log", g_dir);
    r = edf_setup(g_rig_log, ds);
    if (!r) return;
    memset(&d, 0, sizeof d);
    d.dir = ds;
    d.trial_cols = cols;
    d.n_trial_cols = 1;
    CHECK(yds_open(&p->ds, &d));
    p->ds_open = true;
    p->events = (yds_event*)calloc(PL_EVENT_QUEUE, sizeof(yds_event));
    CHECK(pl_xdev_streams(p) == 0 && r->stream >= 0 && r->clock_stream >= 0);
    /* two CLOCKS records: one a second from the connect */
    yrt_sleep_ns(YRT_MS(2300));
    CHECK(log_drain(p) > 0);
    CHECK(pl_xdev_end(p) == 0);
    /* the reader reads the mode every 50 ms: after this the stats say idle */
    yrt_sleep_ns(YRT_MS(150));
    /* session.json's end fields, then the close (pl_run()'s order) */
    yjs_arena_init_heap(&a, 0);
    arr = pl_xdev_session_end(p, &a);
    CHECK(arr && arr->n == 1);
    if (arr && arr->n == 1) {
        CHECK(json_int(yjs_at(arr, 0), "commands_failed") == 1);
        CHECK(json_int(yjs_at(arr, 0), "texts_lost") == 0);   /* 0.24.0 */
        CHECK(json_int(yjs_at(arr, 0), "eyelink_mode") == YEYE_EL_MODE_RECORD);   /* the fake's mode while it records */
        CHECK(strcmp(json_str(yjs_at(arr, 0), "state"), "running") == 0);
    }
    CHECK(arr && yds_session_set(&p->ds, "devices_end", arr) == 0);
    yjs_arena_free(&a);
    pl_xdev_close_eyes(p);
    CHECK(yeye_state((yeye_tracker*)pl_xdev_instance(r)) == YEYE_CLOSED);
    CHECK(log_drain(p) > 0);
    {
        /* made records, after the session's: the role is closed, its
         * instance and index stay, and its texts so far all came */
        static const char a33[] = "0123456789012345678901234567890123456789", *b33 = "abcdefghijabcdefghijabcdefghijabc";
        static char lng[400], rep[100];
        int64_t t = yrt_now_ns();
        yrt_event e;
        char txt[64];
        unsigned no;
        uint32_t lost0;
        CHECK(pl_xdev_texts_lost(r) == 0);
        g_eye_no = (unsigned char)((yeye_tracker*)pl_xdev_instance(r))->text_no;
        {
            /* a number that comes 100 texts late: not lost, and the text
             * that skipped it has flags 4 */
            no = g_eye_no;
            g_eye_no++;
            eye_text(&p->ring, r->device, t, "read", "skip", 0);
            for (k = 0; k < 99; k++) {
                snprintf(txt, sizeof txt, "a%d", k);
                eye_text(&p->ring, r->device, t, "read", txt, 0);
            }
            CHECK(eye_rec(&p->ring, r->device, t, "read late", no, 0) == 0);
            log_drain(p);
            CHECK(pl_xdev_texts_lost(r) == 0);
            /* a number lost, then 128 texts: it can no longer come (128
             * behind would read as a new number) and stays counted */
            g_eye_no++;
            for (k = 0; k < 128; k++) {
                snprintf(txt, sizeof txt, "b%d", k);
                eye_text(&p->ring, r->device, t, "read", txt, 0);
            }
            log_drain(p);
            CHECK(pl_xdev_texts_lost(r) == 1);
            lost0 = pl_xdev_texts_lost(r);
        }
        /* a text across another record of the role, which does not end it
         * (another thread writes it): 33, 33 and an empty end record */
        no = g_eye_no++;
        snprintf(txt, sizeof txt, "cmd %.33s", a33);
        CHECK(eye_rec(&p->ring, r->device, t, txt, no, 0) == 0);
        memset(&e, 0, sizeof e);
        e.source = YRT_SRC_EYE;
        e.kind = YEYE_REC_DROP;
        e.aux = r->device;
        e.t_ns = t + 1;
        e.u.u64[0] = 7;
        CHECK(yrt_ring_push(&p->ring, &e) == 0);
        e.source = YRT_SRC_DEVICE;   /* another source's: not the role's */
        CHECK(yrt_ring_push(&p->ring, &e) == 0);
        snprintf(txt, sizeof txt, "cmd %s", b33);
        CHECK(eye_rec(&p->ring, r->device, t, txt, no, 1) == 0);
        CHECK(eye_rec(&p->ring, r->device, t, "cmd ", no, 2) == 0);
        eye_text(&p->ring, r->device, t + 2, "mark", "TRIG 5", 0);   /* its number taken, no row */
        for (k = 0; k < 12; k++) memcpy(lng + 32 * k, a33, 32);   /* 32: full for "path" */
        memcpy(lng + 32 * 12, "end", 4);
        eye_text(&p->ring, r->device, t + 3, "path", lng, 0);   /* cut at the slot */
        eye_text(&p->ring, r->device, t + 4, "lost", "a", 0);
        eye_text(&p->ring, r->device, t + 5, "lost", "b", 0);
        eye_text(&p->ring, r->device, t + 6, "connect", "01234567890123456789012345678", 0);   /* 29: full */
        eye_text(&p->ring, r->device, t + 7, "connect", "x", 0);
        /* a label with a space (ysp/eye.h's "no eye events"): 23 is full */
        eye_text(&p->ring, r->device, t + 9, "no eye events", "01234567890123456789012xyz", 0);
        /* a middle record lost: 31, 31 (lost), 31, 2 */
        snprintf(rep, sizeof rep, "%.31s%.31s%.31s!?", a33, b33, a33);
        eye_text(&p->ring, r->device, t + 10, "reply", rep, 2u);
        /* the last record lost: the text waits until the text 8 numbers
         * on starts */
        snprintf(rep, sizeof rep, "%.33send", b33);
        eye_text(&p->ring, r->device, t + 11, "cmd", rep, 2u);
        for (k = 0; k < 8; k++) {
            snprintf(txt, sizeof txt, "r%d", k);
            eye_text(&p->ring, r->device, t + 12 + k, "read", txt, 0);
        }
        log_drain(p);
        CHECK(pl_xdev_texts_lost(r) == lost0);
        /* a text lost whole: the next one says so, and it counts */
        eye_text(&p->ring, r->device, t + 20, "lost", "gone", ~0u);
        eye_text(&p->ring, r->device, t + 21, "lost", "after", 0);
        /* a text whose first record is lost */
        snprintf(rep, sizeof rep, "%stail", b33);
        eye_text(&p->ring, r->device, t + 22, "cmd", rep, 1u);
        log_drain(p);
        CHECK(pl_xdev_texts_lost(r) == lost0 + 1);
        /* two texts interleaved, the reader's and the helper's: each whole */
        no = g_eye_no;
        g_eye_no = (unsigned char)(g_eye_no + 2u);
        snprintf(txt, sizeof txt, "cmd %.33s", a33);
        CHECK(eye_rec(&p->ring, r->device, t + 30, txt, no, 0) == 0);
        CHECK(eye_rec(&p->ring, r->device, t + 31, "reply 0123456789012345678901234567890", no + 1u, 0) == 0);
        CHECK(eye_rec(&p->ring, r->device, t + 30, "cmd A", no, 1) == 0);
        CHECK(eye_rec(&p->ring, r->device, t + 31, "reply B", no + 1u, 1) == 0);
        /* a number that comes after the next one: a writer took it and
         * pushed later. The later text gets flags 4 when it comes; the
         * late one is whole and not lost */
        no = g_eye_no;
        g_eye_no = (unsigned char)(g_eye_no + 2u);
        CHECK(eye_rec(&p->ring, r->device, t + 41, "reply late second", no + 1u, 0) == 0);
        CHECK(eye_rec(&p->ring, r->device, t + 40, "cmd late first", no, 0) == 0);
        log_drain(p);
        CHECK(pl_xdev_texts_lost(r) == lost0 + 1);
        {
            /* the ring refuses records when it is full: a text's middle
             * record and a whole text */
            yrt_event f;
            int pushed = 0;
            no = g_eye_no;
            g_eye_no = (unsigned char)(g_eye_no + 2u);
            snprintf(txt, sizeof txt, "cmd %.33s", b33);
            CHECK(eye_rec(&p->ring, r->device, t + 50, txt, no, 0) == 0);
            memset(&f, 0, sizeof f);
            f.source = YRT_SRC_DEVICE;   /* not the role's: pl_xdev_log() drops it */
            f.kind = YDEV_REC_STATE;
            f.aux = 99;
            while (yrt_ring_push(&p->ring, &f) == 0) pushed++;
            CHECK(pushed > 0);
            CHECK(eye_rec(&p->ring, r->device, t + 50, txt, no, 1) != 0);
            CHECK(eye_rec(&p->ring, r->device, t + 51, "lost full", no + 1u, 0) != 0);
            log_drain(p);
            CHECK(eye_rec(&p->ring, r->device, t + 50, "cmd end", no, 2) == 0);
            eye_text(&p->ring, r->device, t + 52, "lost", "next", 0);
            log_drain(p);
            CHECK(pl_xdev_texts_lost(r) == lost0 + 2);
        }
        {
            /* a text past 256 records (ysp/eye.h cuts it to end in its
             * 256th): one row, cut at the slot */
            static char huge[256 * 33];
            memset(huge, 'h', sizeof huge - 1);
            huge[sizeof huge - 1] = '\0';
            eye_text(&p->ring, r->device, t + 55, "cmd", huge, 0);
            log_drain(p);
        }
        /* a text whose end is lost, then a record of its number and another
         * what (the text 256 on): the first ends there. Then a text whose
         * end is lost, still joining at the end */
        no = g_eye_no;
        eye_text(&p->ring, r->device, t + 60, "file", "0123456789012345678901234567890123", 2u);
        CHECK(eye_rec(&p->ring, r->device, t + 61, "lost wrap", no, 0) == 0);
        eye_text(&p->ring, r->device, t + 62, "file", "abcdefghijabcdefghijabcdefghijabcd", 2u);
        log_drain(p);
        CHECK(pl_xdev_log_flush(p) == 0);   /* the end: the last text */
        CHECK(pl_xdev_texts_lost(r) == lost0 + 2);
        /* devices_end was written before the close and these records, as
         * pl_run() writes it: its texts_lost again after the last drain */
        CHECK(json_int(yjs_at(yjs_get(yds_session(&p->ds), "devices_end"), 0), "texts_lost") == 0);
        CHECK(pl_xdev_session_texts(p) == 0);
        CHECK(json_int(yjs_at(yjs_get(yds_session(&p->ds), "devices_end"), 0), "texts_lost") == (int64_t)lost0 + 2);
        CHECK(strcmp(json_str(yjs_at(yjs_get(yds_session(&p->ds), "devices_end"), 0), "role"), "eye") == 0);
    }
    {
        /* a full ring (0.20.0): the drain counts what it refused, from
         * the LOSS record that heads its next output */
        yrt_event e;
        memset(&e, 0, sizeof e);
        e.source = YRT_SRC_DEVICE;   /* a record the drain takes and drops */
        e.kind = YDEV_REC_STATE;
        e.aux = 99;
        p->dev_recs = (yrt_event*)calloc(PL_DEV_DRAIN, sizeof(yrt_event));
        p->ring_lost = 0;
        for (k = 0; k < 4096 + 10; k++) (void)yrt_ring_push(&p->ring, &e);
        CHECK(pl_devices_drain(p) == 0 && p->ring_lost == 10);
        for (k = 0; k < 4096 + 3; k++) (void)yrt_ring_push(&p->ring, &e);
        CHECK(pl_devices_drain(p) == 0 && p->ring_lost == 13);
        free(p->dev_recs);
        p->dev_recs = NULL;
    }
    CHECK(pl_events_flush(p, true) == 0);
    CHECK(yds_finish(&p->ds) == 0);
    yds_close(&p->ds);
    p->ds_open = false;
    n = log_rows(ds, rows, 512);
    CHECK(n > 0 && n < 512);
    {
        /* the commands, each with its texts after it */
        static const char* const want[][3] = {
            { "eye_command", "0", "save" },      { "eye_text", "", "read sample_rate" },      { "eye_text", "", "reply 1000" },
            { "eye_command", "-5", "save" },     { "eye_text", "", "read no_such_variable" }, { "eye_text", "", "reply Unknown Variable Name" },
            { "eye_command", "-5", "connect" },  { "eye_text", "", "cmd bad_setting = 1" },   { "eye_text", "", "reply error: bad_setting = 1" },
            { "eye_command", "0", "connect" },   { "eye_text", "", "cmd sample_rate = 1000" }, { "eye_text", "", "reply ok sample_rate = 1000" },
        };
        int at = -1, restore = -1, state_closed = -1;
        for (i = 0; i < n && at < 0; i++)
            if (strcmp(rows[i].kind, "eye_command") == 0) at = i;
        CHECK(at >= 0 && at + 12 <= n);
        for (k = 0; at >= 0 && k < 12 && at + k < n; k++) {
            CHECK(strcmp(rows[at + k].kind, want[k][0]) == 0 && strcmp(rows[at + k].code, want[k][1]) == 0 && strcmp(rows[at + k].text, want[k][2]) == 0);
            if (strcmp(rows[at + k].text, want[k][2]) != 0) printf("  row %d: %s %s '%s'\n", at + k, rows[at + k].kind, rows[at + k].code, rows[at + k].text);
        }
        for (i = 0; i < n; i++) {
            if (strcmp(rows[i].kind, "eye_command") == 0 && strcmp(rows[i].text, "restore") == 0) restore = i;
            if (strcmp(rows[i].kind, "eye_state") == 0 && strcmp(rows[i].text, "closed") == 0) state_closed = i;
        }
        /* the close: the restore's command, then the closed state */
        CHECK(restore > at && restore + 2 < n && strcmp(rows[restore].code, "0") == 0 && strcmp(rows[restore + 1].text, "cmd sample_rate = 1000") == 0);
        CHECK(state_closed > restore);
        /* the made records, in order, at the end. Before them, no text
         * misses a record or is cut; flags 4 only where a number came
         * late (the design's false alarm) or was lost: the made "read"
         * texts below */
        CHECK(n >= 30);
        for (i = 0; i + 30 < n; i++)
            if (strcmp(rows[i].kind, "eye_text") == 0) CHECK(strcmp(rows[i].flags, "0") == 0 || strcmp(rows[i].flags, "4") == 0);
        for (i = 0, k = 0; i < n; i++) {
            if (strcmp(rows[i].kind, "eye_text") != 0 || strncmp(rows[i].text, "read ", 5) != 0) continue;
            if (strcmp(rows[i].flags, "4") == 0) {
                /* the text after the late number, and after the lost one */
                CHECK(strcmp(rows[i].text, "read skip") == 0 || strcmp(rows[i].text, "read b0") == 0);
                k++;
            }
            if (strcmp(rows[i].text, "read late") == 0) CHECK(strcmp(rows[i].flags, "0") == 0);
        }
        CHECK(k == 2);
        if (n >= 30) {
            static const char* const made[][3] = {
                { "eye_drop", "", "" },
                { "eye_text", "0", "cmd 012345678901234567890123456789012abcdefghijabcdefghijabcdefghijabc" },
                { "eye_text", "1", "path 0123" },   /* cut: its first 9 */
                { "eye_text", "0", "lost a" },
                { "eye_text", "0", "lost b" },
                { "eye_text", "0", "connect 01234567890123456789012345678" },
                { "eye_text", "0", "connect x" },
                { "eye_text", "0", "no eye events 01234567890123456789012xyz" },
                { "eye_text", "2", "reply 01234567890123456789012345678900123456789012345678901234567890!?" },
                { "eye_text", "0", "read r0" }, { "eye_text", "0", "read r1" }, { "eye_text", "0", "read r2" },
                { "eye_text", "0", "read r3" }, { "eye_text", "0", "read r4" }, { "eye_text", "0", "read r5" },
                { "eye_text", "0", "read r6" },
                { "eye_text", "2", "cmd abcdefghijabcdefghijabcdefghijabc" },   /* ended by r7 */
                { "eye_text", "0", "read r7" },
                { "eye_text", "4", "lost after" },
                { "eye_text", "2", "cmd tail" },
                { "eye_text", "0", "cmd 012345678901234567890123456789012A" },
                { "eye_text", "0", "reply 0123456789012345678901234567890B" },
                { "eye_text", "4", "reply late second" },
                { "eye_text", "0", "cmd late first" },
                { "eye_text", "2", "cmd abcdefghijabcdefghijabcdefghijabcend" },
                { "eye_text", "4", "lost next" },
                { "eye_text", "1", "cmd hhhhhhhhh" },   /* cut: its first 13 */
                { "eye_text", "2", "file 01234567890123456789012345678901" },
                { "eye_text", "0", "lost wrap" },
                { "eye_text", "2", "file abcdefghijabcdefghijabcdefghijab" },
            };
            const log_row* m = &rows[n - 30];
            for (k = 0; k < 30; k++) {
                /* a cut text: the slot's 295 bytes, its first ones given */
                bool cut_row = strcmp(made[k][1], "1") == 0;
                bool text_ok = cut_row ? strlen(m[k].text) == (size_t)PL_WQ_ROW_BYTES - 1 && strncmp(m[k].text, made[k][2], strlen(made[k][2])) == 0
                             : k == 0 ? true : strcmp(m[k].text, made[k][2]) == 0;
                bool ok = strcmp(m[k].kind, made[k][0]) == 0 && (k == 0 || strcmp(m[k].flags, made[k][1]) == 0) && text_ok;
                CHECK(ok);
                if (!ok) printf("  made row %d: %s flags %s '%s'\n", k, m[k].kind, m[k].flags, m[k].text);
            }
        }
    }
    snprintf(path, sizeof path, "%s/streams/eye_clocks.csv", ds);
    CHECK(count_lines(path) >= 3);   /* the header and 2 seconds */
    edf_teardown();
    free(p->events);
    p->events = NULL;
    {
        static const char* const files[] = { "session.json", "trials.csv", "frames.csv", "events.csv", "clock.csv", "streams/eye.csv",
                                             "streams/eye_clocks.csv" };
        size_t f;
        for (f = 0; f < sizeof files / sizeof files[0]; f++) {
            snprintf(path, sizeof path, "%s/%s", ds, files[f]);
            (void)remove(path);
        }
        snprintf(path, sizeof path, "%s/streams", ds);
        (void)dt_rmdir(path);
        CHECK(dt_rmdir(ds) == 0);
    }
}

/* --- a box's log and identity (0.23.0) ----------------------------------- */

/* Each made box's next text number, as device.h's instance keeps it. */
static unsigned char g_box_no[8];

/* A TEXT as ysp/device.h v0.9.0 writes it (ydev__text()): "<what> <piece>",
 * a piece of 36 minus the what's length characters, the text's number at
 * YDEV_TEXT_NO and the record's index at YDEV_TEXT_PIECE; a full piece
 * continues, a shorter one (empty if need be) ends the text. drop has a
 * bit for each index the ring does not get. The real instance below and
 * tests/adapt/device_test.c check the rule against device.h itself. */
static void box_text(yrt_ring* ring, uint32_t device, int64_t t, const char* what, const char* text, unsigned drop) {
    size_t n = strlen(text), i = 0, w = strlen(what), room = 36 - w, k;
    int pieces = 0, total = (int)(n / room) + 1;
    do {
        yrt_event e;
        memset(&e, 0, sizeof e);
        e.source = YRT_SRC_DEVICE;
        e.kind = YDEV_REC_TEXT;
        e.aux = device;
        e.t_ns = t + pieces;   /* each record its own time, as device.h's */
        k = n - i < room ? n - i : room;
        memcpy(e.u.text, what, w);
        e.u.text[w] = ' ';
        memcpy(e.u.text + w + 1, text + i, k);
        e.u.bytes[YDEV_TEXT_NO] = g_box_no[device & 7];
        e.u.bytes[YDEV_TEXT_PIECE] = (unsigned char)pieces;
        if (pieces >= 32 || !(drop >> pieces & 1u)) CHECK(yrt_ring_push(ring, &e) == 0);
        i += k;
        pieces++;
    } while (k == room);
    CHECK(pieces == total);
    g_box_no[device & 7]++;
}

static void box_drain(pl_player* p) {
    CHECK(pl_devices_drain(p) == 0);
}

/* One TEXT record "<what> <piece>" of a box with its number and index,
 * pushed as it is: the ring's return (YRT_ERR_FULL when it refuses it). */
static int box_rec(yrt_ring* ring, uint32_t device, int64_t t, const char* text, unsigned no, unsigned piece) {
    yrt_event e;
    memset(&e, 0, sizeof e);
    e.source = YRT_SRC_DEVICE;
    e.kind = YDEV_REC_TEXT;
    e.aux = device;
    e.t_ns = t;
    cut(e.u.text, YDEV_TEXT_NO, text);
    e.u.bytes[YDEV_TEXT_NO] = (unsigned char)no;
    e.u.bytes[YDEV_TEXT_PIECE] = (unsigned char)piece;
    return yrt_ring_push(ring, &e);
}

/* Another record of a box: STATE, GAP or OUT. */
static int box_other(yrt_ring* ring, uint32_t device, int64_t t, uint16_t kind) {
    yrt_event e;
    memset(&e, 0, sizeof e);
    e.source = YRT_SRC_DEVICE;
    e.kind = kind;
    e.aux = device;
    e.t_ns = t;
    return yrt_ring_push(ring, &e);
}

/* A producer descheduled inside its push: a ticket claimed and not written,
 * which stops the drain there (ysp/rt.h, "A STALLED PRODUCER STALLS THE
 * DRAIN"), and its write later. One thread here: plain stores do. */
static uint32_t box_stall(yrt_ring* ring) {
    ring->used++;
    return ring->head++;
}

static void box_publish(yrt_ring* ring, uint32_t ticket, const yrt_event* e) {
    unsigned char* s = ring->slots + (size_t)(ticket & ring->mask) * 64u;
    uint32_t seq = ticket + 1u;
    memcpy(s + 4, (const unsigned char*)e + 4, 60);
    memcpy(s, &seq, sizeof seq);
}

static pl_player g_p3;
static ydev_device g_box_real;   /* about 70 KB: static */
static ydev_device g_box_fake;
static unsigned char g_ring3[YRT_RING_BYTES(1024)];
static unsigned char g_ring_small[YRT_RING_BYTES(16)];

/* session.json's row and events.csv's device_text rows of two box roles:
 * "resp", a ysp/device.h instance on a pseudo-terminal through a symbolic
 * link whose name is 68 characters (Linux; two full "port" records and an
 * empty one, as device.h writes them), and "trig", an instance never
 * started, with the identity of a listed USB port in its stats and made
 * TEXT records: a key in two records, a pin, refusals at their own room,
 * a mark between a key's records, another role's text between them, a
 * key cut at the side buffer's slot, texts with a record missing at the
 * start, the middle and the end (PL_DEV_TEXT_LOSS), a stalled ticket and
 * a ring loss counted late. */
static void box_cases(void) {
    static const ytr_col cols[] = { YTR_COL_TEXT("participant", "1") };
    static const char* const fam[] = { "triggerbox" };
    static yexp_role roles[2];
    static yexp_def def;
    static log_row rows[64];
    static const char key39[] = "serial:16C0:0483:12345:1-1.4:1.0abcdef";
    static const char pin33[] = "serial:16C0:0483:123456789012345:";
    static const char pin34[] = "serial:16C0:0483:1234567890123456:";
    static const char ref29[] = "the key matches 2 listed USB;";
    static const char ref40[] = "the device that ran first is not listed.";
    static const char full[] = "012345678901234567890123456789012";   /* 33: full for "key" */
    pl_player* p = &g_p3;
    yrt_ring_desc rd;
    yds_desc d;
    yjs_arena a;
    yjs_value* o;
    char ds[96], path[256], port[160] = "", key300[301];
    int n, i, k, real = 0;
    int64_t t = 1000000000;
#if defined(__linux__)
    int master = -1;
#endif
    snprintf(ds, sizeof ds, "%s/box", g_dir);
    memset(roles, 0, sizeof roles);
    roles[0].name = "resp"; roles[0].direction = 2; roles[0].family = fam; roles[0].n_family = 1;
    roles[1].name = "trig"; roles[1].direction = 1; roles[1].family = fam; roles[1].n_family = 1;
    memset(&def, 0, sizeof def);
    def.roles = roles;
    def.n_roles = 2;
    memset(p, 0, sizeof *p);
    p->def = &def;
    p->args.out_dir = ds;
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring3;
    rd.bytes = sizeof g_ring3;
    CHECK(yrt_ring_open(&p->ring, &rd));
    p->ring_open = true;
    p->roles = (pl_role*)calloc(2, sizeof(pl_role));
    p->dev_recs = (yrt_event*)calloc(PL_DEV_DRAIN, sizeof(yrt_event));
    p->events = (yds_event*)calloc(PL_EVENT_QUEUE, sizeof(yds_event));
    for (i = 0; i < 2; i++) {
        p->roles[i].def = &roles[i];
        p->roles[i].trigger = -1;
        p->roles[i].stream = p->roles[i].clock_stream = -1;
    }
    memset(&d, 0, sizeof d);
    d.dir = ds;
    d.trial_cols = cols;
    d.n_trial_cols = 1;
    CHECK(yds_open(&p->ds, &d));
    p->ds_open = true;
#if defined(__linux__)
    {
        /* a pseudo-terminal by a long name: the port: key opens it as it
         * is, and the OS lists no such port, so the identity is "" */
        int ptn = -1, unlock = 0;
        char slave[64];
        size_t at;
        master = open("/dev/ptmx", O_RDWR | O_NOCTTY);
        if (master >= 0 && ioctl(master, TIOCSPTLCK, &unlock) == 0 && ioctl(master, TIOCGPTN, &ptn) == 0) {
            snprintf(slave, sizeof slave, "/dev/pts/%d", ptn);
            snprintf(port, sizeof port, "%s/", ds);
            for (at = strlen(port); at < 68; at++) port[at] = 'p';
            port[68] = '\0';
            if (symlink(slave, port) == 0) {
                ydev_desc dd;
                char kb[176];
                snprintf(kb, sizeof kb, "port:%s", port);
                memset(&dd, 0, sizeof dd);
                dd.role = "resp";
                dd.family = YBOX_TRIGGERBOX;
                dd.key = kb;
                dd.device = 3;
                dd.ring = &p->ring;
                dd.manual = true;
                dd.no_identify = true;
                dd.no_elevate = true;
                CHECK(ydev_open(&g_box_real, &dd));
                CHECK(ydev_wait_running(&g_box_real, YRT_S(1)) == YDEV_RUNNING);
                if (ydev_state(&g_box_real) != YDEV_RUNNING) printf("  %s\n", ydev_error(&g_box_real));
                p->roles[0].dev = &g_box_real;
                p->roles[0].device = 3;
                real = 1;
            } else {
                printf("FAIL: symlink %s: the case needs it\n", port);
                g_fail++;
            }
        }
        CHECK(master >= 0 && ptn >= 0);
    }
#endif
    /* the second role: a listed USB port's identity, set by hand */
    memset(&g_box_fake, 0, sizeof g_box_fake);
    snprintf(g_box_fake.snap.found, sizeof g_box_fake.snap.found, "/dev/ttyACM0");
    snprintf(g_box_fake.snap.ident, sizeof g_box_fake.snap.ident, "TriggerBox");
    snprintf(g_box_fake.snap.port_key, sizeof g_box_fake.snap.port_key, "serial:16C0:0483:12345:1-1.4:1.0");
    snprintf(g_box_fake.snap.serial_number, sizeof g_box_fake.snap.serial_number, "12345");
    snprintf(g_box_fake.snap.location, sizeof g_box_fake.snap.location, "1-1.4:1.0");
    snprintf(g_box_fake.snap.pin, sizeof g_box_fake.snap.pin, "serial:16C0:0483:12345:");
    p->roles[1].dev = &g_box_fake;
    p->roles[1].device = 4;
    if (!real) {
        /* no pseudo-terminal here: "resp" takes the made records only */
        p->roles[0].dev = &g_box_fake;
        p->roles[0].device = 3;
    }
    /* session.json's rows */
    yjs_arena_init_heap(&a, 0);
    o = yjs_new(&a, YJS_OBJECT);
    pl_dev_session(&p->roles[1], &a, o);
    CHECK(strcmp(json_str(o, "port"), "/dev/ttyACM0") == 0 && strcmp(json_str(o, "ident"), "TriggerBox") == 0);
    CHECK(strcmp(json_str(o, "port_key"), "serial:16C0:0483:12345:1-1.4:1.0") == 0);
    CHECK(strcmp(json_str(o, "serial_number"), "12345") == 0 && strcmp(json_str(o, "location"), "1-1.4:1.0") == 0);
    CHECK(strcmp(json_str(o, "pin"), "serial:16C0:0483:12345:") == 0);
    if (real) {
        o = yjs_new(&a, YJS_OBJECT);
        pl_dev_session(&p->roles[0], &a, o);
        CHECK(strcmp(json_str(o, "port"), port) == 0);
        CHECK(yjs_get(o, "port_key") && strcmp(json_str(o, "port_key"), "") == 0 && strcmp(json_str(o, "serial_number"), "") == 0);
        CHECK(yjs_get(o, "pin") && strcmp(json_str(o, "location"), "") == 0 && strcmp(json_str(o, "pin"), "") == 0);
    }
    o = yjs_new(&a, YJS_OBJECT);
    {
        /* a role with no box: nothing */
        pl_role none;
        memset(&none, 0, sizeof none);
        pl_dev_session(&none, &a, o);
        CHECK(o->n == 0);
    }
    yjs_arena_free(&a);
    /* the real instance's records: role, state, port in three, state */
    box_drain(p);
    /* "resp"'s made texts take the numbers after the real instance's,
     * which are consecutive per instance (a skip is a lost text) */
    g_box_no[3] = real ? g_box_real.text_no : 0;
    /* made records of "trig" */
    CHECK(strlen(pin33) == 33 && strlen(ref29) == 29 && strlen(full) == 33);
    box_text(&p->ring, 4, t, "key", key39, 0);          /* 33 + 5 */
    box_text(&p->ring, 4, t + 10, "pin", pin33, 0);     /* 33 + an empty one */
    box_text(&p->ring, 4, t + 20, "refused", ref29, 0); /* 29: full for "refused", + an empty one */
    box_text(&p->ring, 4, t + 30, "refused", ref40, 0); /* 29 + 11 */
    box_text(&p->ring, 4, t + 40, "refused", "", 0);    /* one empty record */
    box_text(&p->ring, 4, t + 50, "ident", "1234567890123456789012345678901", 0);   /* 31: full for "ident" */
    box_text(&p->ring, 4, t + 60, "xid mode", "switched to 0", 0);
    box_text(&p->ring, 4, t + 65, "xid mode", "1234567890123456789012345678", 0);   /* 28: full for "xid mode" */
    box_drain(p);
    {
        /* a mark and another role's text between a key's records */
        yrt_event e;
        char txt[64];
        snprintf(txt, sizeof txt, "key %s", full);
        CHECK(g_box_no[4] == 8 && box_rec(&p->ring, 4, t + 70, txt, 8, 0) == 0);
        memset(&e, 0, sizeof e);
        e.source = YRT_SRC_DEVICE;
        e.kind = YDEV_REC_TEXT;
        e.aux = 4;
        e.t_ns = t + 71;
        snprintf(e.u.text, sizeof e.u.text, "mark TRIG 5");
        CHECK(yrt_ring_push(&p->ring, &e) == 0);
        CHECK(box_rec(&p->ring, 3, t + 72, "port /dev/ttyUSB1", g_box_no[3], 0) == 0);
        CHECK(box_rec(&p->ring, 4, t + 73, "key abc", 8, 1) == 0);
        g_box_no[3]++;
        g_box_no[4]++;
        /* a record of no role, and another source's: not taken */
        e.aux = 9;
        CHECK(pl_dev_log(p, &e) == 0);
        e.aux = 4;
        e.source = YRT_SRC_EYE;
        CHECK(pl_dev_log(p, &e) == 0);
        e.source = YRT_SRC_DEVICE;
        e.kind = YDEV_REC_STATE;
        CHECK(pl_dev_log(p, &e) == 0);
    }
    box_drain(p);
    /* the longest key: 300 characters, cut at the slot */
    for (k = 0; k < 300; k++) key300[k] = (char)('a' + k % 26);
    key300[300] = '\0';
    box_text(&p->ring, 4, t + 80, "key", key300, 0);
    /* a key whose last record the ring lost, then a pin: the key's row
     * first; then a pin whose last record is lost, for the end */
    box_text(&p->ring, 4, t + 90, "key", pin34, 2u);
    box_text(&p->ring, 4, t + 100, "pin", "short", 0);
    box_text(&p->ring, 4, t + 110, "pin", pin34, 2u);
    box_drain(p);
    CHECK(p->roles[1].dev_text.n > 0);   /* the last pin waits */
    CHECK(pl_xdev_log_flush(p) == 0);
    CHECK(p->roles[1].dev_text.n == 0);
    {
        /* an OUT record between a key's records does not end it (another
         * thread writes it); the role's STATE ends it (the reader writes
         * it between texts), as GAP does: both halves miss a record. A
         * record of the next number does not join, nor one past a gap in
         * the index */
        char txt[64];
        snprintf(txt, sizeof txt, "key %s", full);
        CHECK(g_box_no[4] == 13 && box_rec(&p->ring, 4, t + 120, txt, 13, 0) == 0);
        CHECK(box_other(&p->ring, 4, t + 121, YDEV_REC_OUT) == 0);
        CHECK(box_rec(&p->ring, 4, t + 122, "key abc", 13, 1) == 0);
        CHECK(box_rec(&p->ring, 4, t + 130, txt, 14, 0) == 0);
        CHECK(box_other(&p->ring, 4, t + 131, YDEV_REC_STATE) == 0);
        CHECK(box_rec(&p->ring, 4, t + 132, "key def", 14, 1) == 0);
        CHECK(box_rec(&p->ring, 4, t + 140, txt, 15, 0) == 0);
        CHECK(box_other(&p->ring, 4, t + 141, YDEV_REC_GAP) == 0);
        CHECK(box_rec(&p->ring, 4, t + 142, "key ghi", 15, 1) == 0);
        CHECK(box_rec(&p->ring, 4, t + 150, txt, 16, 0) == 0);
        CHECK(box_rec(&p->ring, 4, t + 151, "key xyz", 17, 1) == 0);
        CHECK(box_rec(&p->ring, 4, t + 160, txt, 18, 0) == 0);
        CHECK(box_rec(&p->ring, 4, t + 161, txt, 18, 2) == 0);
        CHECK(box_rec(&p->ring, 4, t + 162, "key end", 18, 3) == 0);
        box_drain(p);
    }
    {
        /* a 16-record ring. A stalled ticket: the drain stops at it with
         * the key's first record only, and the ring, full behind it,
         * refuses the key's third. The records after the LOSS, the key's
         * second among them, come in a later drain; only the key misses a
         * record (flags 2), the texts around it are whole (flags 0) */
        yrt_ring_desc sd;
        yrt_event e;
        char txt[64];
        uint32_t ticket;
        uint64_t lost0 = p->ring_lost;
        yrt_ring_close(&p->ring);
        memset(&sd, 0, sizeof sd);
        sd.memory = g_ring_small;
        sd.bytes = sizeof g_ring_small;
        CHECK(yrt_ring_open(&p->ring, &sd));
        CHECK(box_rec(&p->ring, 4, t + 180, "key AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", 19, 0) == 0);
        ticket = box_stall(&p->ring);
        CHECK(box_rec(&p->ring, 4, t + 182, "key BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB", 19, 1) == 0);
        for (k = 0; k < 13; k++) {
            snprintf(txt, sizeof txt, "port q%d", k);
            CHECK(box_rec(&p->ring, 3, t + 183 + k, txt, g_box_no[3] + 1u + (unsigned)k, 0) == 0);
        }
        CHECK(box_rec(&p->ring, 4, t + 197, "key CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC", 19, 2) != 0);
        box_drain(p);
        CHECK(p->ring_lost == lost0 + 1 && p->roles[1].dev_text.n == 4 + 33);
        memset(&e, 0, sizeof e);
        e.source = YRT_SRC_DEVICE;
        e.kind = YDEV_REC_TEXT;
        e.aux = 3;
        e.t_ns = t + 181;
        snprintf(e.u.text, sizeof e.u.text, "port s");
        e.u.bytes[YDEV_TEXT_NO] = g_box_no[3];   /* claimed before the 13 above */
        box_publish(&p->ring, ticket, &e);
        box_drain(p);
        CHECK(p->roles[1].dev_text.n == 4 + 66);
        CHECK(box_rec(&p->ring, 4, t + 198, "key end", 19, 3) == 0);
        CHECK(box_rec(&p->ring, 4, t + 199, "pin whole", 20, 0) == 0);
        box_drain(p);
        CHECK(p->ring_lost == lost0 + 1 && p->roles[1].dev_text.n == 0);
        /* a refused push counted after a drain that already took the
         * records pushed after it (the refusal undoes its claim before it
         * adds to the count): no LOSS in that drain, and the key still
         * misses its second record (flags 2) */
        CHECK(box_rec(&p->ring, 4, t + 200, "key DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD", 21, 0) == 0);
        CHECK(box_rec(&p->ring, 4, t + 202, "key end2", 21, 2) == 0);
        CHECK(box_rec(&p->ring, 4, t + 203, "pin p2", 22, 0) == 0);
        box_drain(p);
        CHECK(p->ring_lost == lost0 + 1);
        p->ring.dropped++;
        /* text 23 lost whole (a one-record pin): no row, but "key
         * after", 24, says so (flags 4) and texts_lost counts it */
        CHECK(box_rec(&p->ring, 4, t + 210, "key after", 24, 0) == 0);
        box_drain(p);
        CHECK(p->ring_lost == lost0 + 2);
    }
    {
        /* devices_end: each box role's whole texts lost */
        yjs_arena a3;
        const yjs_value* xs;
        yjs_arena_init_heap(&a3, 0);
        xs = pl_xdev_session_end(p, &a3);
        CHECK(xs && xs->type == YJS_ARRAY && xs->n == 2);
        if (xs && xs->type == YJS_ARRAY && xs->n == 2) {
            CHECK(strcmp(json_str(xs->u.items[0], "role"), "resp") == 0 && json_int(xs->u.items[0], "texts_lost") == 0);
            CHECK(strcmp(json_str(xs->u.items[1], "role"), "trig") == 0 && json_int(xs->u.items[1], "texts_lost") == 1);
        }
        /* written before the close's drain, as pl_run() does; a text the
         * drain finds lost whole (25) counts after it (0.24.0) */
        CHECK(xs && yds_session_set(&p->ds, "devices_end", xs) == 0);
        yjs_arena_free(&a3);
        CHECK(box_rec(&p->ring, 4, t + 220, "pin closing", 26, 0) == 0);
        box_drain(p);
        CHECK(json_int(yjs_at(yjs_get(yds_session(&p->ds), "devices_end"), 1), "texts_lost") == 1);
        CHECK(pl_xdev_session_texts(p) == 0);
        xs = yjs_get(yds_session(&p->ds), "devices_end");
        CHECK(json_int(yjs_at(xs, 1), "texts_lost") == 2 && json_int(yjs_at(xs, 0), "texts_lost") == 0);
    }
    {
        /* session.json's fields from bytes JSON cannot hold: escaped as
         * the key escapes, never missing */
        yjs_arena a2;
        yjs_value* o2;
        snprintf(g_box_fake.snap.serial_number, sizeof g_box_fake.snap.serial_number, "ab\xff" "c%%d e");
        snprintf(g_box_fake.snap.ident, sizeof g_box_fake.snap.ident, "box\x01" "1");
        snprintf(g_box_fake.snap.location, sizeof g_box_fake.snap.location, "\xc3\xa9");
        yjs_arena_init_heap(&a2, 0);
        o2 = yjs_new(&a2, YJS_OBJECT);
        pl_dev_session(&p->roles[1], &a2, o2);
        CHECK(strcmp(json_str(o2, "serial_number"), "ab%FFc%25d e") == 0);
        CHECK(strcmp(json_str(o2, "ident"), "box%011") == 0 && strcmp(json_str(o2, "location"), "%C3%A9") == 0);
        CHECK(strcmp(json_str(o2, "port_key"), "serial:16C0:0483:12345:1-1.4:1.0") == 0);
        yjs_arena_free(&a2);
    }
    CHECK(pl_events_flush(p, true) == 0);
    CHECK(yds_finish(&p->ds) == 0);
    yds_close(&p->ds);
    p->ds_open = false;
    n = log_rows_of(ds, "device_", rows, 64);
    {
        int at = 0;
        char want[400];
        if (real) {
            CHECK(n >= 2 && strcmp(rows[0].role, "resp") == 0 && strcmp(rows[0].text, "role resp") == 0);
            snprintf(want, sizeof want, "port %s", port);
            CHECK(n >= 2 && strcmp(rows[1].role, "resp") == 0 && strcmp(rows[1].text, want) == 0);
            if (n >= 2 && strcmp(rows[1].text, want) != 0) printf("  row 1: '%s'\n", rows[1].text);
            at = 2;
        }
        CHECK(n == at + 42);
        for (i = 0; i < n; i++) {
            /* 1: the cut key; 2: the texts with a record missing */
            /* 1 cut, 2 a record missing, 4 whole texts before it missing */
            static const char flags[] = "000000000012020222222200000000000000202044";
            char f[2] = { i < at ? '0' : flags[i - at], '\0' };
            CHECK(strcmp(rows[i].kind, "device_text") == 0 && strcmp(rows[i].trial, "") == 0);
            CHECK(strcmp(rows[i].flags, f) == 0);
            if (strcmp(rows[i].flags, f) != 0) printf("  row %d: flags %s, not %s\n", i, rows[i].flags, f);
        }
        if (n == at + 42) {
            const log_row* m = &rows[at];
            char full2[80];
            snprintf(want, sizeof want, "key %s", key39);
            /* the first record's time, not the last's */
            CHECK(strcmp(m[0].role, "trig") == 0 && strcmp(m[0].text, want) == 0 && strcmp(m[0].t, "1.000000000") == 0);
            CHECK(strcmp(m[1].t, "1.000000010") == 0);
            snprintf(want, sizeof want, "pin %s", pin33);
            CHECK(strcmp(m[1].text, want) == 0);
            snprintf(want, sizeof want, "refused %s", ref29);
            CHECK(strcmp(m[2].text, want) == 0);
            snprintf(want, sizeof want, "refused %s", ref40);
            CHECK(strcmp(m[3].text, want) == 0);
            CHECK(strcmp(m[4].text, "refused ") == 0);
            CHECK(strcmp(m[5].text, "ident 1234567890123456789012345678901") == 0);
            CHECK(strcmp(m[6].text, "xid mode switched to 0") == 0);
            /* "xid mode" is one what: 28 characters fill its record */
            CHECK(strcmp(m[7].text, "xid mode 1234567890123456789012345678") == 0);
            /* the other role's text, then the key whole: no mark row */
            CHECK(strcmp(m[8].role, "resp") == 0 && strcmp(m[8].text, "port /dev/ttyUSB1") == 0);
            snprintf(want, sizeof want, "key %sabc", full);
            CHECK(strcmp(m[9].role, "trig") == 0 && strcmp(m[9].text, want) == 0);
            /* the 300-character key: 295 bytes, flags 1 (the loop above) */
            CHECK(strlen(m[10].text) == (size_t)PL_WQ_ROW_BYTES - 1 && strncmp(m[10].text, "key abcdefghij", 14) == 0);
            snprintf(want, sizeof want, "key %.33s", pin34);
            CHECK(strcmp(m[11].text, want) == 0);
            CHECK(strcmp(m[12].text, "pin short") == 0);
            snprintf(want, sizeof want, "pin %.33s", pin34);
            CHECK(strcmp(m[13].text, want) == 0);
            snprintf(want, sizeof want, "key %sabc", full);
            CHECK(strcmp(m[14].text, want) == 0);
            snprintf(want, sizeof want, "key %s", full);
            CHECK(strcmp(m[15].text, want) == 0 && strcmp(m[16].text, "key def") == 0);
            CHECK(strcmp(m[17].text, want) == 0 && strcmp(m[18].text, "key ghi") == 0);
            CHECK(strcmp(m[19].text, want) == 0 && strcmp(m[20].text, "key xyz") == 0);
            snprintf(full2, sizeof full2, "key %s%send", full, full);
            CHECK(strcmp(m[21].text, full2) == 0);
            /* the stalled ticket: its record, the 13 others, the key, the pin */
            CHECK(strcmp(m[22].role, "resp") == 0 && strcmp(m[22].text, "port s") == 0);
            for (k = 0; k < 13; k++) {
                snprintf(want, sizeof want, "port q%d", k);
                CHECK(strcmp(m[23 + k].role, "resp") == 0 && strcmp(m[23 + k].text, want) == 0);
            }
            CHECK(strcmp(m[36].role, "trig") == 0 && strcmp(m[36].text, "key AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAABBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBend") == 0);
            CHECK(strcmp(m[36].t, "1.000000180") == 0 && strcmp(m[37].text, "pin whole") == 0);
            /* the late count */
            CHECK(strcmp(m[38].text, "key DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDend2") == 0);
            CHECK(strcmp(m[39].text, "pin p2") == 0 && strcmp(m[40].text, "key after") == 0);
            CHECK(strcmp(m[41].text, "pin closing") == 0);
        }
        if (n != at + 42)
            for (i = 0; i < n; i++) printf("  row %d: %s %s %s '%s'\n", i, rows[i].kind, rows[i].role, rows[i].flags, rows[i].text);
    }
    if (real) ydev_close(&g_box_real);
#if defined(__linux__)
    if (port[0]) (void)remove(port);
    if (master >= 0) close(master);
#endif
    yrt_ring_close(&p->ring);
    free(p->dev_recs);
    free(p->events);
    free(p->roles);
    {
        static const char* const files[] = { "session.json", "trials.csv", "frames.csv", "events.csv", "clock.csv" };
        size_t f;
        for (f = 0; f < sizeof files / sizeof files[0]; f++) {
            snprintf(path, sizeof path, "%s/%s", ds, files[f]);
            (void)remove(path);
        }
        snprintf(path, sizeof path, "%s/streams", ds);
        (void)dt_rmdir(path);
        CHECK(dt_rmdir(ds) == 0);
    }
}

/* --- the early end's session fields (0.23.0) ----------------------------- */

static pl_player g_p5;
static ydev_device g_box_close;   /* never started: its records are made */
static unsigned char g_ring5[YRT_RING_BYTES(64)];

/* session.json of a data set, into buf. */
static void read_session(const char* ds, char* buf, size_t cap) {
    char path[256];
    size_t got;
    FILE* f;
    snprintf(path, sizeof path, "%s/session.json", ds);
    f = fopen(path, "rb");
    got = f ? fread(buf, 1, cap - 1, f) : 0;
    if (f) fclose(f);
    buf[got] = '\0';
}

/* pl_close()'s early end with no tracker, twice. First with events.csv
 * failing (a closed table): the drain fails, and devices_end and
 * device_ring_lost are in session.json anyway. Then after pl_run()'s end
 * wrote devices_end (devices_end_set): it is kept, not written again with
 * the closed devices' state. */
static void close_cases(void) {
    static const ytr_col cols[] = { YTR_COL_TEXT("participant", "1") };
    static const char* const fam[] = { "triggerbox" };
    static yexp_role role;
    static yexp_def def;
    pl_player* p = &g_p5;
    char ds[96], path[256], buf[8192];
    int run;
    snprintf(ds, sizeof ds, "%s/close", g_dir);
    memset(&role, 0, sizeof role);
    role.name = "trig"; role.direction = 1; role.family = fam; role.n_family = 1;
    memset(&def, 0, sizeof def);
    def.roles = &role;
    def.n_roles = 1;
    for (run = 0; run < 2; run++) {
        yrt_ring_desc rd;
        yds_desc d;
        ytr_data keep;
        memset(p, 0, sizeof *p);
        memset(&g_box_close, 0, sizeof g_box_close);
        p->def = &def;
        p->args.out_dir = ds;
        memset(&rd, 0, sizeof rd);
        rd.memory = g_ring5;
        rd.bytes = sizeof g_ring5;
        CHECK(yrt_ring_open(&p->ring, &rd));
        p->ring_open = true;
        p->roles = (pl_role*)calloc(1, sizeof(pl_role));
        p->roles[0].def = &role;
        p->roles[0].trigger = -1;
        p->roles[0].stream = p->roles[0].clock_stream = -1;
        p->roles[0].dev = &g_box_close;
        p->roles[0].device = 4;
        p->dev_recs = (yrt_event*)calloc(PL_DEV_DRAIN, sizeof(yrt_event));
        memset(&d, 0, sizeof d);
        d.dir = ds;
        d.trial_cols = cols;
        d.n_trial_cols = 1;
        CHECK(yds_open(&p->ds, &d));
        p->ds_open = true;
        /* a text the drain writes, after a lost one (number 1, not 0) */
        CHECK(box_rec(&p->ring, 4, 1000, "pin serial:16C0:0483:12345:", 1, 0) == 0);
        memset(&keep, 0, sizeof keep);
        if (run == 0) {
            keep = p->ds.events;
            memset(&p->ds.events, 0, sizeof p->ds.events);
        } else {
            yjs_arena a;
            yjs_value* arr;
            yjs_value* o;
            yjs_arena_init_heap(&a, 0);
            arr = yjs_new(&a, YJS_ARRAY);
            o = yjs_new(&a, YJS_OBJECT);
            yjs_set(&a, o, "role", yjs_new_stringz(&a, "kept"));
            yjs_push(&a, arr, o);
            CHECK(yds_session_set(&p->ds, "devices_end", arr) == 0);
            yjs_arena_free(&a);
            p->devices_end_set = true;
        }
        pl_close(p);
        ytr_data_close(&keep);
        read_session(ds, buf, sizeof buf);
        CHECK(strstr(buf, "\"device_ring_lost\": 0") != NULL);
        if (run == 0) {
            /* written before the drain, which failed: texts_lost 0 */
            CHECK(strstr(buf, "\"devices_end\"") != NULL && strstr(buf, "\"texts_lost\": 0") != NULL);
        } else {
            /* kept; the drain went, and texts_lost 1 is not written */
            CHECK(strstr(buf, "\"kept\"") != NULL && strstr(buf, "\"texts_lost\"") == NULL);
        }
        free(p->dev_recs);
        p->events = NULL;   /* pl_close()'s, from pl_alloc(): freed with its blocks */
        free(p->roles);
        {
            static const char* const files[] = { "session.json", "trials.csv", "frames.csv", "events.csv", "clock.csv" };
            size_t f;
            for (f = 0; f < sizeof files / sizeof files[0]; f++) {
                snprintf(path, sizeof path, "%s/%s", ds, files[f]);
                (void)remove(path);
            }
            snprintf(path, sizeof path, "%s/streams", ds);
            (void)dt_rmdir(path);
            CHECK(dt_rmdir(ds) == 0);
        }
    }
}

#if defined(PL_DEVICES_MUT)
/* --- a listed USB port through the seam (0.23.0) --------------------------- */

static yser_port_info g_list[4];
static int g_nlist = -1;   /* -1: the OS's listing */

static int dt_list_ports(yser_port_info* out, int max) {
    int i;
    if (g_nlist < 0) return yser_list_ports(out, max);
    for (i = 0; i < g_nlist && i < max; i++) out[i] = g_list[i];
    return g_nlist;
}

#if defined(__linux__)
static int pty_open(char* slave, size_t cap) {
    int ptn = -1, unlock = 0, m = open("/dev/ptmx", O_RDWR | O_NOCTTY);
    if (m < 0) return -1;
    if (ioctl(m, TIOCSPTLCK, &unlock) != 0 || ioctl(m, TIOCGPTN, &ptn) != 0) {
        close(m);
        return -1;
    }
    snprintf(slave, cap, "/dev/pts/%d", ptn);
    return m;
}

static void list_set(int i, const char* name, const char* ser, const char* loc) {
    memset(&g_list[i], 0, sizeof g_list[i]);
    cut(g_list[i].name, sizeof g_list[i].name, name);
    cut(g_list[i].serial_number, sizeof g_list[i].serial_number, ser);
    cut(g_list[i].location, sizeof g_list[i].location, loc);
    g_list[i].vid = 0x16C0;
    g_list[i].pid = 0x0483;
}

static pl_player g_p4;
static ydev_device g_seam_dev;
static unsigned char g_ring4[YRT_RING_BYTES(1024)];

/* A box role whose key, serial:16C0:0483::, matches two listed ports at
 * its first open (refused), then one (it runs: port, key and pin), then,
 * LOST, only another board that matches the key and not the pin (refused
 * again). session.json's row while it runs; then pl_close()'s early end
 * with no tracker writes the rows (0.23.0) and device_ring_lost. */
static void seam_cases(void) {
    static const ytr_col cols[] = { YTR_COL_TEXT("participant", "1") };
    static const char* const fam[] = { "line" };
    static yexp_role role;
    static yexp_def def;
    static log_row rows[32];
    pl_player* p = &g_p4;
    yrt_ring_desc rd;
    yds_desc d;
    ydev_desc dd;
    yjs_arena a;
    yjs_value* o;
    char ds[96], path[256], sa[64], sb[64], want[300];
    int ma, mb, n, i, s = -1;
    int64_t end;
    snprintf(ds, sizeof ds, "%s/seam", g_dir);
    ma = pty_open(sa, sizeof sa);
    mb = pty_open(sb, sizeof sb);
    CHECK(ma >= 0 && mb >= 0);
    if (ma < 0 || mb < 0) return;
    memset(&role, 0, sizeof role);
    role.name = "box"; role.direction = 0; role.family = fam; role.n_family = 1;
    memset(&def, 0, sizeof def);
    def.roles = &role;
    def.n_roles = 1;
    memset(p, 0, sizeof *p);
    p->def = &def;
    p->args.out_dir = ds;
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring4;
    rd.bytes = sizeof g_ring4;
    CHECK(yrt_ring_open(&p->ring, &rd));
    p->ring_open = true;
    p->roles = (pl_role*)calloc(1, sizeof(pl_role));
    p->roles[0].def = &role;
    p->roles[0].trigger = -1;
    p->roles[0].stream = p->roles[0].clock_stream = -1;
    p->dev_recs = (yrt_event*)calloc(PL_DEV_DRAIN, sizeof(yrt_event));
    memset(&d, 0, sizeof d);
    d.dir = ds;
    d.trial_cols = cols;
    d.n_trial_cols = 1;
    CHECK(yds_open(&p->ds, &d));
    p->ds_open = true;
    /* two boards of the key */
    list_set(0, sa, "12345", "1-1.4:1.0");
    list_set(1, sb, "67890", "1-1.3:1.0");
    g_nlist = 2;
    memset(&dd, 0, sizeof dd);
    dd.role = "box";
    dd.family = YBOX_LINE;
    dd.key = "serial:16C0:0483::";
    dd.device = 3;
    dd.ring = &p->ring;
    dd.manual = true;
    dd.no_identify = true;
    dd.no_elevate = true;
    dd.probe_ns = -1;
    dd.retry_ns = YRT_MS(5);
    CHECK(ydev_open(&g_seam_dev, &dd));
    p->roles[0].dev = &g_seam_dev;
    p->roles[0].device = 3;
    CHECK(ydev_wait_running(&g_seam_dev, YRT_MS(30)) == YDEV_ERR_TIMEOUT);
    /* one */
    g_nlist = 1;
    CHECK(ydev_wait_running(&g_seam_dev, YRT_S(1)) == YDEV_RUNNING);
    yjs_arena_init_heap(&a, 0);
    o = yjs_new(&a, YJS_OBJECT);
    pl_dev_session(&p->roles[0], &a, o);
    CHECK(strcmp(json_str(o, "port"), sa) == 0);
    CHECK(strcmp(json_str(o, "port_key"), "serial:16C0:0483:12345:1-1.4:1.0") == 0);
    CHECK(strcmp(json_str(o, "serial_number"), "12345") == 0 && strcmp(json_str(o, "location"), "1-1.4:1.0") == 0);
    CHECK(strcmp(json_str(o, "pin"), "serial:16C0:0483:12345:") == 0);
    yjs_arena_free(&a);
    /* the board goes: its pseudo-terminal hangs up, and another board of
     * the key is listed in its place */
    close(ma);
    list_set(0, sb, "67890", "1-1.4:1.0");
    end = yrt_now_ns() + YRT_S(2);
    while (yrt_now_ns() < end && (s = ydev_poll(&g_seam_dev, YRT_MS(5))) != YDEV_LOST) {}
    CHECK(s == YDEV_LOST);
    end = yrt_now_ns() + YRT_MS(60);
    while (yrt_now_ns() < end) (void)ydev_poll(&g_seam_dev, YRT_MS(5));
    CHECK(ydev_state(&g_seam_dev) == YDEV_LOST);
    /* the early end: the data set open, no tracker, the writer closed */
    pl_close(p);
    g_nlist = -1;
    n = log_rows_of(ds, "device_", rows, 32);
    CHECK(n == 6);
    if (n == 6) {
        for (i = 0; i < n; i++) CHECK(strcmp(rows[i].role, "box") == 0 && strcmp(rows[i].flags, "0") == 0);
        CHECK(strcmp(rows[0].text, "role box") == 0);
        static const char amb[] = "refused the key matches 2 listed ports, give one of their keys: ";
        static const char gone[] = "refused the device that ran first (serial:16C0:0483:12345:) is not listed; other ports match the key, not taken: ";
        CHECK(strncmp(rows[1].text, amb, sizeof amb - 1) == 0);
        CHECK(strstr(rows[1].text, "serial:16C0:0483:12345:1-1.4:1.0") && strstr(rows[1].text, "serial:16C0:0483:67890:1-1.3:1.0"));
        snprintf(want, sizeof want, "port %s", sa);
        CHECK(strcmp(rows[2].text, want) == 0);
        CHECK(strcmp(rows[3].text, "key serial:16C0:0483:12345:1-1.4:1.0") == 0);
        CHECK(strcmp(rows[4].text, "pin serial:16C0:0483:12345:") == 0);
        CHECK(strncmp(rows[5].text, gone, sizeof gone - 1) == 0);
        CHECK(strstr(rows[5].text, "serial:16C0:0483:67890:1-1.4:1.0") != NULL);
    }
    if (n != 6)
        for (i = 0; i < n; i++) printf("  row %d: %s %s '%s'\n", i, rows[i].role, rows[i].flags, rows[i].text);
    {
        /* pl_close()'s early end wrote device_ring_lost and devices_end */
        char buf[8192];
        size_t got;
        FILE* f;
        snprintf(path, sizeof path, "%s/session.json", ds);
        f = fopen(path, "rb");
        got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[got] = '\0';
        CHECK(strstr(buf, "\"device_ring_lost\": 0") != NULL);
        /* and devices_end: the instance's texts came with no number skipped */
        CHECK(strstr(buf, "\"texts_lost\": 0") != NULL);
    }
    close(mb);
    free(p->dev_recs);
    p->events = NULL;   /* pl_close()'s, from pl_alloc(): freed with its blocks */
    free(p->roles);
    {
        static const char* const files[] = { "session.json", "trials.csv", "frames.csv", "events.csv", "clock.csv" };
        size_t f;
        for (f = 0; f < sizeof files / sizeof files[0]; f++) {
            snprintf(path, sizeof path, "%s/%s", ds, files[f]);
            (void)remove(path);
        }
        snprintf(path, sizeof path, "%s/streams", ds);
        (void)dt_rmdir(path);
        CHECK(dt_rmdir(ds) == 0);
    }
}
#else
static void seam_cases(void) {}
#endif
#endif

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
        p->roles[i].clock_stream = -1;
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
    /* the rig's display onset offset (0.20.0) comes out of a VPixx
     * channel's: its write still starts half a period before the vblank */
    p->onset_offset_ns = 5000000;
    tv = pl_xdev_trigger(p, vpx);
    CHECK(tv.offset_ns == -8333333 / 2 - 5000000);
    p->onset_offset_ns = 0;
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
    log_cases();
    box_cases();
    close_cases();
#if defined(PL_DEVICES_MUT)
    seam_cases();
#endif
    CHECK(dt_rmdir(g_dir) == 0);
    printf("%s: %d failure%s\n", g_fail ? "FAIL" : "ok", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
