/* dpx_test.c - self-checking test for ysp/dpx.h. No framework: it returns 0
 * when every check passed and 1 after printing each failure.
 *
 * libdpx is replaced by tests/adapt/dpx_fake.h: a simulated VPixx system
 * (a DATAPixx3 with a PROPixx and a TRACKPixx) whose device clock runs
 * from its own origin with a drift, whose round trips have a write and a
 * read leg with jitter, and which keeps a log of every DOUT edge on the
 * device clock. Most of the test runs the instance in manual mode on a
 * virtual clock: each leg advances it, so 30 s of polls take milliseconds
 * and every run is the same. The reference for each event and marker is
 * the true host time of its device time. One part runs the reader thread
 * on the real clock and measures its CPU time.
 *
 * The pure functions (sub-frame layouts, M16 and C48) are checked against
 * the facts they come from: PsychProPixx.m (Psychtoolbox 3.0.19), VPixx's
 * PTB DATAPixx toolbox demos 2.20 and 2.21, the Application Guide for
 * VPixx Products (RB3D), pypixxlib (RGB240, RGB180) and PTB's Mono++ and
 * Color++ shaders.
 *
 * The loader runs against a missing library, against the program itself
 * (which exports no DPx function), against the fake built as a shared
 * library ($YDPX_FAKE_LIB) and without DPxGetNanoTime
 * ($YDPX_FAKE_MISSING), and against the real libdpx when it is
 * installed: with no VPixx device attached the open must fail and say why.
 * ysp/screen.h (declarations only) and ysp/device.h come first, so the
 * trigger channel, the screen sink and the role glue are built and called;
 * yscr_push_input() is a stub here.
 *
 *     gcc -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror -Iinclude \
 *         -o dpx_test tests/adapt/dpx_test.c -ldl -lm -pthread
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS   /* getenv() */
#endif
#include "ysp/screen.h"
#define YSP_DEVICE_IMPLEMENTATION
#include "ysp/device.h"
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#include "dpx_fake.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond) do { g_checks++; if (!(cond)) { \
    fprintf(stderr, "dpx_test: FAIL at line %d: %s\n", __LINE__, #cond); g_failures++; } } while (0)
#define CHECK_I(got, want) do { long long g_ = (long long)(got), w_ = (long long)(want); g_checks++; \
    if (g_ != w_) { fprintf(stderr, "dpx_test: FAIL at line %d: %s (got %lld, want %lld)\n", \
                            __LINE__, #got, g_, w_); g_failures++; } } while (0)

/* --- the screen stub ---------------------------------------------------------------- */

static int g_pushed;
int yscr_push_input(const yin_event* e) { (void)e; g_pushed++; return 0; }

/* --- clocks ------------------------------------------------------------------------- */

static int64_t g_now = 1000000000000LL;   /* the host clock reads 1000 s           */
static int     g_real;                    /* the thread part: the real clock       */
static int64_t now_fn(void* ctx) { (void)ctx; return g_real ? yrt_now_ns() : g_now; }
static void advance_fn(void* ctx, int64_t ns) { (void)ctx; if (!g_real) g_now += ns; }

/* --- events and records -------------------------------------------------------------- */

#define MAXEV 8192
static yin_event g_ev[MAXEV];
static int       g_nev;
static void sink(void* ctx, const yin_event* e) { (void)ctx; if (g_nev < MAXEV) g_ev[g_nev++] = *e; }

static unsigned char g_ring_mem[YRT_RING_BYTES(1 << 15)];
static yrt_ring g_ring;
static yrt_event g_rec[1 << 15];
static int g_nrec;
static void ring_open(void) {
    yrt_ring_desc rd;
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    memset(&g_ring, 0, sizeof g_ring);
    (void)yrt_ring_open(&g_ring, &rd);
    g_nrec = 0;
}
static void ring_drain(void) {
    int n;
    while ((n = yrt_ring_drain(&g_ring, g_rec + g_nrec, (1 << 15) - g_nrec)) > 0) g_nrec += n;
}
static int count_rec(uint16_t kind) {
    int i, n = 0;
    for (i = 0; i < g_nrec; i++) n += g_rec[i].source == YRT_SRC_DEVICE && g_rec[i].kind == kind;
    return n;
}
static const yrt_event* find_rec(uint16_t kind, int nth) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_DEVICE && g_rec[i].kind == kind && nth-- == 0) return &g_rec[i];
    return NULL;
}
static const yrt_event* last_rec(uint16_t kind) {
    int i;
    for (i = g_nrec - 1; i >= 0; i--)
        if (g_rec[i].source == YRT_SRC_DEVICE && g_rec[i].kind == kind) return &g_rec[i];
    return NULL;
}
static bool has_text(const char* s) {
    int i;
    for (i = 0; i < g_nrec; i++)
        if (g_rec[i].source == YRT_SRC_DEVICE && g_rec[i].kind == YDPX_REC_TEXT &&
            strstr(g_rec[i].u.text, s))
            return true;
    return false;
}

/* --- setup ---------------------------------------------------------------------------- */

static ydpx_lib g_lib;
static ydpx_dev g_dev;

/* The fake, the table, and a manual desc on the virtual clock. */
static void fake_setup(void) {
    ydpxfake* f = ydpxfake_ctl();
    ydpxfake_reset();
    f->host_now = now_fn;
    f->advance = advance_fn;
    f->boot_host = g_now - 5000000000LL;   /* powered up 5 s ago            */
    f->write_ns = 100000;
    f->read_ns = 150000;
    f->jitter_ns = 60000;
    f->ppm = 50.0;
    ydpx_lib_close(&g_lib);
    CHECK(ydpxfake_fill(&g_lib));
}

static ydpx_desc base_desc(void) {
    ydpx_desc d;
    memset(&d, 0, sizeof d);
    d.lib = &g_lib;
    d.role = "vpixx";
    d.key = "dpx:";
    d.device = 3;
    d.sink = sink;
    d.ring = &g_ring;
    d.manual = true;
    d.now = now_fn;
    return d;
}

/* Poll for dur ns of virtual time, one poll per ms. */
static void run(ydpx_dev* dev, int64_t dur) {
    int64_t end = g_now + dur;
    while (g_now < end) {
        (void)ydpx_poll(dev);
        g_now += 1000000;
    }
}

/* --- pure functions ------------------------------------------------------------------- */

static void test_names(void) {
    CHECK(strcmp(ydpx_version(), YDPX_VERSION_STRING) == 0);
    CHECK(strcmp(ydpx_strerror(YDPX_ERR_READBACK), "the device did not take the value") == 0);
    CHECK(strcmp(ydpx_strerror(12345), "?") == 0);
    CHECK(strcmp(ydpx_state_name(YDPX_LOST), "lost") == 0);
    CHECK(strcmp(ydpx_model_name(YDPX_MODEL_DATAPIXX3), "DATAPixx3") == 0);
    /* the values are libdpx's (libdpx.h, pypixxlib _libdpx.py) */
    CHECK_I(YDPX_DEVSEL(YDPX_MODEL_PROPIXX), 60);
    CHECK(strcmp(ydpx_seq_name(0x20), "QUAD4X") == 0);
    CHECK(strcmp(ydpx_seq_name(0x50), "QUAD12X") == 0);
    CHECK(strcmp(ydpx_vid_mode_name(2), "M16") == 0);
    CHECK(strcmp(ydpx_vid_mode_name(3), "C48") == 0);
    CHECK(strcmp(ydpx_vid_mode_name(4), "?") == 0);
    /* libdpx.h, DPxSetPPxDlpSeqPgrm(): the revision each program needs */
    CHECK_I(ydpx_seq_min_rev(YDPX_SEQ_QUAD4X), 9);
    CHECK_I(ydpx_seq_min_rev(YDPX_SEQ_QUAD12X), 11);
    CHECK_I(ydpx_seq_min_rev(YDPX_SEQ_RGB240), 10);
    CHECK_I(ydpx_seq_min_rev(YDPX_SEQ_GREY3X), 26);
    CHECK_I(ydpx_seq_min_rev(YDPX_SEQ_RB3D), 6);
    CHECK_I(ydpx_seq_min_rev(YDPX_SEQ_CUSTOM), 0);
    CHECK_I(ydpx_seq_min_rev(0x70), 0);
}

static void test_caps(void) {
    ydpx_ident id;
    const char* why = NULL;
    memset(&id, 0, sizeof id);
    id.model = YDPX_MODEL_VIEWPIXX;
    id.firmware = 31;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL, &why), YDPX_CAP_YES);
    CHECK(why && strstr(why, "31"));
    id.firmware = 30;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL, NULL), YDPX_CAP_NO);
    id.firmware = 47;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_GB, NULL), YDPX_CAP_NO);
    id.firmware = 48;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_GB, NULL), YDPX_CAP_YES);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, &why), YDPX_CAP_NO);   /* libdpx selects a DATAPixx3 */
    CHECK(why && strstr(why, "DATAPixx3 only"));
    id.model = YDPX_MODEL_DATAPIXX3;
    id.firmware = 26;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, NULL), YDPX_CAP_NO);
    id.firmware = 27;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, NULL), YDPX_CAP_YES);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL, NULL), YDPX_CAP_TRY);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_DIN_LOG, NULL), YDPX_CAP_YES);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_VIDEO, NULL), YDPX_CAP_YES);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_SEQ, NULL), YDPX_CAP_NO);   /* no PROPixx */
    id.has = YDPX_HAS_PROPIXX;
    id.ppx_firmware = 5;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_SEQ, NULL), YDPX_CAP_NO);
    id.ppx_firmware = 6;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_SEQ, NULL), YDPX_CAP_YES);
    id.model = YDPX_MODEL_DATAPIXX;   /* libdpx's RGB and GB functions refuse devsel 10 */
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL, &why), YDPX_CAP_NO);
    CHECK(why && strstr(why, "refuse a DATAPixx"));
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_GB, &why), YDPX_CAP_NO);
    CHECK(why && strstr(why, "refuse a DATAPixx"));
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_VIDEO, NULL), YDPX_CAP_YES);
    id.model = YDPX_MODEL_DATAPIXX2;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL, NULL), YDPX_CAP_TRY);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, NULL), YDPX_CAP_NO);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_GB, NULL), YDPX_CAP_TRY);
    id.model = YDPX_MODEL_PROPIXX_CTRL;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, NULL), YDPX_CAP_NO);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_GB, NULL), YDPX_CAP_TRY);
    id.model = YDPX_MODEL_DATAPIXX;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, NULL), YDPX_CAP_NO);
    id.model = YDPX_MODEL_PROPIXX;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_PIXEL_B, NULL), YDPX_CAP_NO);
    id.model = YDPX_MODEL_TRACKPIXX;
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_DOUT_SCHED, NULL), YDPX_CAP_NO);
    CHECK_I(ydpx_cap(&id, YDPX_FEAT_VIDEO, NULL), YDPX_CAP_NO);
    CHECK_I(ydpx_cap(&id, 0x8000u, NULL), YDPX_CAP_NO);
    CHECK_I(ydpx_cap(NULL, YDPX_FEAT_PIXEL, NULL), YDPX_CAP_NO);
}

static void test_subframes(void) {
    ydpx_subframes sf;
    const int64_t T = 8333333;   /* a measured 120 Hz period, ns */
    int k;
    /* QUAD4X, PsychProPixx.m SetupFastDisplayMode: hw = w/2, hh = h/2;
     * quadrants(1) = [0 0 hw hh], (2) offset (hw, 0), (3) (0, hh),
     * (4) (hw, hh); sub-frame k shows quadrants(mod(k, 4) + 1). The
     * VPixx demo 2.20: "in the order Q1-Q2-Q3-Q4", Q1 top left. */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD4X, 1920, 1080, T, 0, &sf), YDPX_OK);
    CHECK_I(sf.n, 4);
    CHECK(sf.flags & YDPX_SF_EQUAL_SLOTS);
    CHECK(!(sf.flags & (YDPX_SF_FLIP_X | YDPX_SF_FLIP_Y)));
    CHECK_I(sf.s[0].x, 0);   CHECK_I(sf.s[0].y, 0);
    CHECK_I(sf.s[1].x, 960); CHECK_I(sf.s[1].y, 0);
    CHECK_I(sf.s[2].x, 0);   CHECK_I(sf.s[2].y, 540);
    CHECK_I(sf.s[3].x, 960); CHECK_I(sf.s[3].y, 540);
    for (k = 0; k < 4; k++) {
        CHECK_I(sf.s[k].w, 960);
        CHECK_I(sf.s[k].h, 540);
        CHECK_I(sf.s[k].channel, YDPX_CH_RGB);
        /* onsets k * T / 4 from the period given, rounded per sub-frame */
        CHECK_I(sf.s[k].onset_ns, ((int64_t)k * T + 2) / 4);
    }
    CHECK_I(sf.s[0].dur_ns + sf.s[1].dur_ns + sf.s[2].dur_ns + sf.s[3].dur_ns, T);
    CHECK_I(sf.latency_ns, T);
    /* QUAD12X, dstColorMask rows 1-4 [1 0 0 0], 5-8 [0 1 0 0], 9-12
     * [0 0 1 0]; demo 2.21: Q1 red, Q2 red, Q3 red, Q4 red, then green,
     * then blue */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD12X, 1920, 1080, T, 0, &sf), YDPX_OK);
    CHECK_I(sf.n, 12);
    for (k = 0; k < 12; k++) {
        int want_ch = k < 4 ? YDPX_CH_R : k < 8 ? YDPX_CH_G : YDPX_CH_B;
        CHECK_I(sf.s[k].channel, want_ch);
        CHECK_I(sf.s[k].x, (k % 4 == 1 || k % 4 == 3) ? 960 : 0);
        CHECK_I(sf.s[k].y, (k % 4 >= 2) ? 540 : 0);
        CHECK_I(sf.s[k].onset_ns, ((int64_t)k * T + 6) / 12);
    }
    CHECK_I(sf.s[11].onset_ns + sf.s[11].dur_ns, T);
    /* a measured 119.96 Hz: the onsets follow the period, not 120 Hz */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD4X, 1920, 1080, 8336112, 0, &sf), YDPX_OK);
    CHECK_I(sf.s[3].onset_ns, 6252084);
    /* the orientation flips the projected image, not the layout */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD4X, 1920, 1080, T, YDPX_ORIENT_REAR, &sf), YDPX_OK);
    CHECK((sf.flags & YDPX_SF_FLIP_X) && !(sf.flags & YDPX_SF_FLIP_Y));
    CHECK_I(sf.s[1].x, 960);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD4X, 1920, 1080, T, YDPX_ORIENT_CEILING, &sf), YDPX_OK);
    CHECK((sf.flags & YDPX_SF_FLIP_X) && (sf.flags & YDPX_SF_FLIP_Y));
    /* odd sizes, a bad period, unknown layouts */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD4X, 1921, 1080, T, 0, &sf), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD12X, 1920, 1081, T, 0, &sf), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB, 1920, 1080, 0, 0, &sf), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB, 0, 1080, T, 0, &sf), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB, 1920, 1080, T, 0, NULL), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_GREY3X, 640, 1080, 2777778, 0, &sf), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_GREY720, 1280, 720, 4166667, 0, &sf), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_CUSTOM, 1920, 1080, T, 0, &sf), YDPX_ERR_UNSUPPORTED);
    CHECK_I(sf.n, 0);
    /* v0.1.1: (k + 1) * period overflowed int64 for a huge period */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD12X, 1920, 1080, INT64_C(1) << 62, 0, &sf), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB, 1920, 1080, INT64_MAX, 0, &sf), YDPX_ERR_ARG);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_QUAD12X, 1920, 1080, INT64_MAX / 13, 0, &sf), YDPX_OK);
    CHECK(sf.s[11].onset_ns + sf.s[11].dur_ns == INT64_MAX / 13);
    CHECK(sf.s[11].onset_ns == (11 * (INT64_MAX / 13) + 6) / 12);
    /* RGB: one full frame */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB, 1920, 1080, T, 0, &sf), YDPX_OK);
    CHECK_I(sf.n, 1);
    CHECK_I(sf.s[0].w, 1920);
    CHECK_I(sf.s[0].dur_ns, T);
    CHECK_I(sf.s[0].channel, YDPX_CH_RGB);
    /* RGB240 and RGB180, pypixxlib: lit for 1/2 and 2/3 of a 120 Hz frame */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB240, 1920, 1080, T, 0, &sf), YDPX_OK);
    CHECK_I(sf.s[0].dur_ns, (T + 1) / 2);
    CHECK(sf.flags & YDPX_SF_PARTIAL);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB180, 1920, 1080, T, 0, &sf), YDPX_OK);
    CHECK_I(sf.s[0].dur_ns, (2 * T + 1) / 3);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RGB180, 1920, 1080, 16666667, 0, &sf), YDPX_OK);
    CHECK_I(sf.s[0].dur_ns, -1);   /* said of 120 Hz only */
    /* RB3D, Application Guide: left (blue) 1.2 ms, right (red) 2.4 ms,
     * left 1.2 ms, at 120 Hz */
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RB3D, 1920, 1080, T, 0, &sf), YDPX_OK);
    CHECK_I(sf.n, 3);
    CHECK_I(sf.s[0].view, YDPX_VIEW_LEFT);  CHECK_I(sf.s[0].channel, YDPX_CH_B);
    CHECK_I(sf.s[1].view, YDPX_VIEW_RIGHT); CHECK_I(sf.s[1].channel, YDPX_CH_R);
    CHECK_I(sf.s[2].view, YDPX_VIEW_LEFT);  CHECK_I(sf.s[2].channel, YDPX_CH_B);
    CHECK_I(sf.s[1].onset_ns, 1200000);
    CHECK_I(sf.s[1].dur_ns, 2400000);
    CHECK_I(sf.s[2].onset_ns, 3600000);
    CHECK_I(ydpx_subframes_get(YDPX_SEQ_RB3D, 1920, 1080, 16666667, 0, &sf), YDPX_OK);
    CHECK_I(sf.s[1].onset_ns, -1);
}

static void test_encodings(void) {
    uint16_t v[4] = { 0x0000, 0x1234, 0xFFFF, 0x8001 }, back[4];
    uint8_t ov[4] = { 0, 1, 2, 255 }, ovb[4], rgb[12];
    uint16_t c[6] = { 0x0102, 0x0304, 0x0506, 0xFFFF, 0x0000, 0x8080 }, cb[6];
    uint8_t px[12];
    unsigned char rec[10] = { 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0xCD, 0xAB };
    uint64_t ns = 0;
    uint16_t datum = 0;
    int i;
    /* libdpx.h M16: red the 8 MSBs, green the 8 LSBs, blue the overlay;
     * the Mono++ shader: r = floor(index / 256), g = mod(index, 256) */
    ydpx_m16_encode(v, 4, ov, rgb);
    CHECK_I(rgb[3], 0x12); CHECK_I(rgb[4], 0x34); CHECK_I(rgb[5], 1);
    CHECK_I(rgb[6], 0xFF); CHECK_I(rgb[7], 0xFF);
    CHECK_I(rgb[9], 0x80); CHECK_I(rgb[10], 0x01); CHECK_I(rgb[11], 255);
    ydpx_m16_decode(rgb, 4, back, ovb);
    for (i = 0; i < 4; i++) { CHECK_I(back[i], v[i]); CHECK_I(ovb[i], ov[i]); }
    ydpx_m16_encode(v, 2, NULL, rgb);
    CHECK_I(rgb[5], 0);
    ydpx_m16_decode(rgb, 2, back, NULL);
    CHECK_I(back[1], 0x1234);
    /* v0.1.1 writes four pixels as three words: every length 0 to 13, with
     * and without an overlay, against the byte layout, and nothing past
     * 3n bytes */
    {
        uint16_t lv[13];
        uint8_t lo[13], out[3 * 13 + 1];
        int n, k, use;
        for (k = 0; k < 13; k++) { lv[k] = (uint16_t)(0x0102u * (unsigned)(k + 1) + 0x8000u * (unsigned)(k & 1)); lo[k] = (uint8_t)(200 + k); }
        for (use = 0; use < 2; use++)
            for (n = 0; n <= 13; n++) {
                int ok = 1;
                memset(out, 0xEE, sizeof out);
                ydpx_m16_encode(lv, (size_t)n, use ? lo : NULL, out);
                for (k = 0; k < n; k++)
                    ok &= out[3 * k] == (lv[k] >> 8) && out[3 * k + 1] == (lv[k] & 0xFF) && out[3 * k + 2] == (use ? lo[k] : 0);
                ok &= out[3 * n] == 0xEE;
                CHECK(ok);
            }
    }
    /* C48, the Color++ shader: an even output pixel gets the high bytes of
     * R, G, B, the odd one the low bytes */
    ydpx_c48_encode(c, 2, px);
    CHECK_I(px[0], 0x01); CHECK_I(px[1], 0x03); CHECK_I(px[2], 0x05);
    CHECK_I(px[3], 0x02); CHECK_I(px[4], 0x04); CHECK_I(px[5], 0x06);
    CHECK_I(px[6], 0xFF); CHECK_I(px[8], 0x80); CHECK_I(px[9], 0xFF); CHECK_I(px[11], 0x80);
    ydpx_c48_decode(px, 2, cb);
    for (i = 0; i < 6; i++) CHECK_I(cb[i], c[i]);
    /* Color++: floor(x * 65535 + 0.5) */
    CHECK_I(ydpx_u16_from_unit(0.5), 32768);
    CHECK_I(ydpx_u16_from_unit(0.0), 0);
    CHECK_I(ydpx_u16_from_unit(1.0), 65535);
    CHECK_I(ydpx_u16_from_unit(-0.1), 0);
    CHECK_I(ydpx_u16_from_unit(1.5), 65535);
    CHECK_I(ydpx_u16_from_unit(NAN), 0);
    CHECK_I(ydpx_u16_from_unit(1.0 / 65535.0), 1);
    CHECK_I(ydpx_u16_from_unit(0.4999 / 65535.0), 0);
    /* a DIN log record: uint64 timetag, uint16 datum, little-endian
     * (VPixx dpxdemo_simon.c) */
    ydpx_din_record(rec, &ns, &datum);
    CHECK(ns == 0x1122334455667788ull);
    CHECK_I(datum, 0xABCD);
}

/* --- the loader ---------------------------------------------------------------------- */

static void test_loader(void) {
    ydpx_lib lib;
    const char* p;
    memset(&lib, 0, sizeof lib);
    CHECK(!ydpx_lib_open(&lib, "ysp_no_such_libdpx.so"));
    CHECK(strstr(ydpx_lib_error(&lib), "not found") != NULL);
    CHECK(strstr(ydpx_lib_error(&lib), "YSP_DPX_PATH") != NULL);
    ydpx_lib_close(&lib);
    ydpx_lib_close(&lib);   /* twice */
    /* the program itself exports no DPx function: the first is named */
    CHECK(!ydpx_lib_open(&lib, YDPX_LIB_SELF));
    CHECK(strstr(ydpx_lib_error(&lib), "has no DPxOpen") != NULL);
    CHECK(!ydpx_lib_init(NULL));
    CHECK(!ydpx_lib_open(NULL, NULL));
    CHECK(strcmp(ydpx_lib_error(NULL), "ysp_dpx: NULL lib") == 0);
    CHECK(ydpx_lib_sym(&lib, "DPxOpen") == NULL);
    /* a filled table without a required function */
    ydpxfake_reset();
    CHECK(ydpxfake_fill(&lib));
    ydpx_lib_close(&lib);
    memset(&lib, 0, sizeof lib);
    {
        ydpx_lib t;
        CHECK(ydpxfake_fill(&t));
        ydpx_lib_close(&t);
        memset(&t, 0, sizeof t);
        t.Open = DPxOpen;
        CHECK(!ydpx_lib_init(&t));
        CHECK(strstr(ydpx_lib_error(&t), "has no DPxClose") != NULL);
    }

    p = getenv("YDPX_FAKE_LIB");
    if (p && p[0]) {
        typedef void (*setup_fn)(void);
        typedef ydpxfake* (*ctl_fn)(void);
        setup_fn setup;
        ctl_fn ctl;
        void* sym;
        CHECK(ydpx_lib_open(&lib, p));
        CHECK_I(lib.missing, 0);
        sym = ydpx_lib_sym(&lib, "ydpxfake_setup");
        CHECK(sym != NULL);
        memcpy(&setup, &sym, sizeof sym);
        sym = ydpx_lib_sym(&lib, "ydpxfake_ctl");
        CHECK(sym != NULL);
        memcpy(&ctl, &sym, sizeof sym);
        if (setup && ctl) {
            ydpx_desc d;
            ydpx_dev* dev = &g_dev;
            setup();
            memset(&d, 0, sizeof d);
            d.lib = &lib;
            d.role = "vpixx";
            d.key = "dpx:DP3-123456";
            d.device = 1;
            d.manual = true;
            CHECK(ydpx_open(dev, &d));
            CHECK_I(ydpx_poll(dev), YDPX_RUNNING);
            CHECK_I(ydpx_out_pulse(dev, 5, 2000), YDPX_OK);
            CHECK_I(ctl()->n_dout, 2);
            CHECK_I(ctl()->dout[0].value, 5);
            CHECK_I(ctl()->dout[1].device_ns - ctl()->dout[0].device_ns, 2000);
            ydpx_close(dev);
            CHECK_I(ctl()->open, 0);
        }
        ydpx_lib_close(&lib);
    } else {
        printf("dpx_test: YDPX_FAKE_LIB not set, the shared-library fake is skipped\n");
    }
    p = getenv("YDPX_FAKE_MISSING");
    if (p && p[0]) {
        CHECK(!ydpx_lib_open(&lib, p));
        CHECK(strstr(ydpx_lib_error(&lib), "has no DPxGetNanoTime") != NULL);
        CHECK(lib.handle == NULL);
        ydpx_lib_close(&lib);
    }
#if defined(__GLIBC__)
    /* v0.1.3: a host library in the global scope defines a symbol the fake
     * calls itself, as Octave's libusb-1.0 does libdpx's. With
     * RTLD_DEEPBIND the fake's call stays in the fake (1); without it, the
     * host's copy runs (2). Last in this part: the host stays loaded. */
    {
        const char* host = getenv("YDPX_HOST_LIB");
        p = getenv("YDPX_FAKE_LIB");
        if (host && host[0] && p && p[0]) {
            typedef int (*bind_fn)(void);
            bind_fn bind = NULL;
            void* sym;
            CHECK(dlopen(host, RTLD_NOW | RTLD_GLOBAL) != NULL);
            CHECK(ydpx_lib_open(&lib, p));
            sym = ydpx_lib_sym(&lib, "ydpxfake_bind");
            CHECK(sym != NULL);
            memcpy(&bind, &sym, sizeof sym);
            if (bind) CHECK_I(bind(), YDPX__DEEPBIND ? 1 : 2);
            printf("dpx_test: a host's symbol beside the fake's: the fake's copy %s (RTLD_DEEPBIND %s)\n",
                   bind && bind() == 1 ? "ran" : "lost", YDPX__DEEPBIND ? "on" : "off: a sanitizer build");
            ydpx_lib_close(&lib);
        }
    }
#endif
}

/* The installed libdpx, if any: with no device attached the open fails
 * and says why. */
#if defined(__SANITIZE_ADDRESS__)
#define DPX_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define DPX_TEST_ASAN 1
#endif
#endif
static void test_real_libdpx(void) {
    ydpx_lib lib;
    ydpx_desc d;
    ydpx_ident ids[8];
    char err[160];
    int n;
    int64_t t0, t1;
#if defined(DPX_TEST_ASAN)
    /* libdpx 2024-10-23 leaks 424 bytes from getaddrinfo() at DPxOpen(),
     * which fails a LeakSanitizer run that is not this header's */
    printf("dpx_test: real libdpx skipped under AddressSanitizer (libdpx's own leak)\n");
    return;
#endif
#if defined(__GLIBC__)
    /* the system libusb-1.0 in the global scope first, as Octave 7.3 has
     * it: without RTLD_DEEPBIND, DPxOpen then ends the process (v0.1.3) */
    if (YDPX__DEEPBIND && dlopen("libusb-1.0.so.0", RTLD_NOW | RTLD_GLOBAL))
        printf("dpx_test: real libdpx with the system libusb-1.0 loaded first\n");
#endif
    if (!ydpx_lib_open(&lib, NULL)) {
        printf("dpx_test: real libdpx skipped: %s\n", ydpx_lib_error(&lib));
        CHECK(strstr(ydpx_lib_error(&lib), "not found") || strstr(ydpx_lib_error(&lib), "has no"));
        return;
    }
    printf("dpx_test: real libdpx %s (optional groups missing: 0x%x)\n", lib.path, lib.missing);
    n = ydpx_list(&lib, ids, 8, err);
    printf("dpx_test: real libdpx lists %d device(s)%s%s\n", n, n ? "" : ": ", n ? "" : err);
    CHECK(n >= 0);
    memset(&d, 0, sizeof d);
    d.lib = &lib;
    d.role = "vpixx";
    d.device = 1;
    d.manual = true;
    d.ring = &g_ring;
    t0 = yrt_now_ns();
    if (ydpx_open(&g_dev, &d)) {
        ydpx_ident id;
        ydpx_identity(&g_dev, &id);
        printf("dpx_test: real device %s rev %u serial %s\n", ydpx_model_name(id.model), id.firmware, id.serial);
        ydpx_close(&g_dev);
    } else {
        t1 = yrt_now_ns();
        printf("dpx_test: real libdpx open: %s (%.2f ms)\n", ydpx_error(&g_dev), (double)(t1 - t0) / 1e6);
        CHECK(strstr(ydpx_error(&g_dev), "no VPixx device") != NULL);
        CHECK(lib.owner == NULL);
    }
    ydpx_lib_close(&lib);
}

/* --- open ---------------------------------------------------------------------------- */

static void test_open(void) {
    ydpx_desc d;
    ydpx_ident id;
    ydpxfake* f = ydpxfake_ctl();
    ring_open();
    fake_setup();
    /* desc checks */
    d = base_desc(); d.role = NULL;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "role") != NULL);
    d = base_desc(); d.key = "lsl:x";
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.device = 0;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.din_custom = true; d.box_bits = 0x10000;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.din_custom = true; d.box_bits = 3; d.sync_bits = 2;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.din_bytes = 25;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.din_bytes = 30;   /* even and a multiple of 10 */
    CHECK(ydpx_open(&g_dev, &d));
    ydpx_close(&g_dev);
    d = base_desc(); d.din_base = 0x1001;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.din_base = 0x100000; d.dout_base = 0x100100;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "overlap") != NULL);
    d = base_desc(); d.lib = NULL;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(!ydpx_open(&g_dev, NULL));
    CHECK(!ydpx_open(NULL, &d));
    d = base_desc(); d.poll_ns = -1;
    CHECK(!ydpx_open(&g_dev, &d));
    /* a trigger width the schedule cannot give: every flip would fail */
    d = base_desc(); d.trigger_width_ns = 99;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "trigger_width_ns") != NULL);
    d = base_desc(); d.trigger_width_ns = (int64_t)UINT32_MAX + 1;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.trigger_width_ns = -1;
    CHECK(!ydpx_open(&g_dev, &d));
    d = base_desc(); d.trigger_width_ns = 100;
    CHECK(ydpx_open(&g_dev, &d));
    ydpx_close(&g_dev);
    d = base_desc(); d.trigger_width_ns = (int64_t)UINT32_MAX;
    CHECK(ydpx_open(&g_dev, &d));
    ydpx_close(&g_dev);
    /* the RAM too small for the buffers */
    f->ram_size = 0x00900000u;
    d = base_desc();
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "RAM") != NULL);
    CHECK(g_lib.owner == NULL);
    f->ram_size = YDPXFAKE_RAM;
    /* no server, no device */
    f->server = 0;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "no VPixx device server") != NULL);
    f->server = 1;
    f->present = 0;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "no VPixx device (DPxOpen returned -2)") != NULL);
    f->present = 1;
    /* only devices without I/O */
    f->models = 1u << 7;
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "no DATAPixx") != NULL);
    CHECK_I(f->open, 0);
    f->models = (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7);
    /* the wrong serial */
    d.key = "dpx:XYZ";
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "serial is DP3-123456") != NULL);
    CHECK_I(f->open, 0);
    /* the right one */
    d.key = "dpx:DP3-123456";
    g_nrec = 0;
    ring_open();
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
    ydpx_identity(&g_dev, &id);
    CHECK_I(id.model, YDPX_MODEL_DATAPIXX3);
    CHECK_I(id.devsel, 30);
    CHECK_I(id.firmware, 30);
    CHECK_I(id.part, 3000);
    CHECK_I(id.ppx_firmware, 60);
    CHECK_I(id.has, YDPX_HAS_PROPIXX | YDPX_HAS_TRACKPIXX);
    CHECK(strcmp(id.serial, "DP3-123456") == 0);
    CHECK_I(f->din_log_events, 1);
    CHECK_I(f->din_log_timetags, 1);
    CHECK_I(f->din_base, 0x00800000);
    CHECK_I(f->din_size, 640000);
    CHECK_I(f->din_debounce, 0);
    /* the pulse table: [code, 0] for 0..255 */
    CHECK_I(f->ram[0x00A00000 + 4 * 200], 200);
    CHECK_I(f->ram[0x00A00000 + 4 * 200 + 2], 0);
    /* one instance per lib */
    {
        static ydpx_dev other;
        ydpx_desc d2 = base_desc();
        CHECK(!ydpx_open(&other, &d2));
        CHECK(strstr(ydpx_error(&other), "another instance") != NULL);
    }
    {
        ydpx_ident ids[4];
        char err[160];
        CHECK_I(ydpx_list(&g_lib, ids, 4, err), YDPX_ERR_STATE);
    }
    ring_drain();
    CHECK_I(count_rec(YDPX_REC_IDENT), 1);
    CHECK_I(find_rec(YDPX_REC_IDENT, 0)->u.u32[0], YDPX_MODEL_DATAPIXX3);
    CHECK_I(find_rec(YDPX_REC_IDENT, 0)->u.u32[4], 60);
    CHECK_I(find_rec(YDPX_REC_IDENT, 0)->aux, 3);
    CHECK(has_text("model DATAPixx3 rev 30"));
    CHECK(has_text("serial DP3-123456"));
    CHECK(has_text("key dpx:DP3-123456"));
    CHECK_I(count_rec(YDPX_REC_STATE), 2);
    CHECK_I(find_rec(YDPX_REC_STATE, 1)->u.u32[1], YDPX_RUNNING);
    CHECK_I(find_rec(YDPX_REC_STATE, 1)->u.u32[2], YDPX_WHY_IDENTIFIED);
    ydpx_close(&g_dev);
    CHECK_I(f->open, 0);
    CHECK_I(f->din_log_events, 0);
    CHECK_I(ydpx_state(&g_dev), YDPX_CLOSED);
    ydpx_close(&g_dev);   /* twice */
    {
        ydpx_ident ids[4];
        char err[160];
        int n = ydpx_list(&g_lib, ids, 4, err);
        CHECK_I(n, 4);
        CHECK_I(ids[0].model, YDPX_MODEL_DATAPIXX3);
        CHECK_I(ids[1].model, YDPX_MODEL_PROPIXX_CTRL);
        CHECK_I(ids[2].model, YDPX_MODEL_PROPIXX);
        CHECK(strcmp(ids[2].serial, "PPX-6") == 0);
        CHECK_I(ids[2].firmware, 60);
        CHECK_I(ydpx_list(&g_lib, ids, 2, err), 2);
        f->present = 0;
        CHECK_I(ydpx_list(&g_lib, ids, 4, err), 0);
        CHECK(strstr(err, "no VPixx device") != NULL);
        f->present = 1;
        CHECK_I(ydpx_list(&g_lib, NULL, 4, err), YDPX_ERR_ARG);
        CHECK_I(f->open, 0);
    }
}

/* --- the clock ------------------------------------------------------------------------- */

static void test_clock(void) {
    ydpx_desc d;
    ydpx_stats st;
    ydpxfake* f = ydpxfake_ctl();
    int64_t start, worst_lo = INT64_MAX, worst_hi = INT64_MIN;
    int k;
    ring_open();
    fake_setup();
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    start = g_now;
    run(&g_dev, 30000000000LL);
    ydpx_stats_get(&g_dev, &st);
    CHECK(st.fit.ready);
    CHECK(st.fit.slope);
    /* a device clock 50 ppm fast: its tick is 50 ppm short of 1 ns */
    CHECK(fabs(st.fit.ppm + 50.0) < 0.5);
    /* the map is late by the read leg (the device time is read back
     * after it is taken): 150 us plus the least jitter of a bucket */
    for (k = 0; k < 200; k++) {
        int64_t host = start + 10000000000LL + (int64_t)k * 100000000LL;
        uint64_t dn = ydpxfake_device_ns(host);
        int64_t err = ydpx_map(&g_dev, dn) - ydpxfake_host_of(dn);
        if (err < worst_lo) worst_lo = err;
        if (err > worst_hi) worst_hi = err;
    }
    printf("dpx_test: clock map minus truth over the last 20 s: %.1f to %.1f us (read leg 150 us, "
           "jitter 0-60 us per leg, +50 ppm); fit ppm %.3f, width %lld ns, spread %lld ns\n",
           (double)worst_lo / 1e3, (double)worst_hi / 1e3, st.fit.ppm, (long long)st.fit.width_ns,
           (long long)st.fit.spread_ns);
    CHECK(worst_lo >= 145000);
    CHECK(worst_hi <= 160000);
    /* one round trip a poll with no DIN data */
    CHECK(st.polls >= 22000);   /* 1 ms apart plus the legs */
    CHECK_I(st.rt[YDPX_RT_READ], 0);
    CHECK(st.rt[YDPX_RT_UPDATE] == st.polls + 1);   /* + the setup's */
    CHECK(f->rt_update == st.rt[YDPX_RT_UPDATE]);
    CHECK(st.rt_max_ns[YDPX_RT_UPDATE] <= 370000);
    CHECK(st.rt_ns[YDPX_RT_UPDATE] / (int64_t)st.rt[YDPX_RT_UPDATE] >= 250000);
    CHECK(st.poll_max_ns >= 250000);
    CHECK(st.last_device_ns == f->c_nano);
    /* before any pair the map is 0 */
    CHECK_I(ydpx_map(NULL, 5), 0);
    ring_drain();
    {
        int i, clocks = 0;
        for (i = 0; i < g_nrec; i++) clocks += g_rec[i].source == YRT_SRC_RT;
        CHECK(clocks > 0);   /* the fit's CLOCK and FIT records */
    }
    ydpx_close(&g_dev);
    CHECK_I(ydpx_map(&g_dev, 5), 0);
}

/* --- inputs ------------------------------------------------------------------------------ */

static void test_din(void) {
    ydpx_desc d;
    ydpx_stats st;
    ydpxfake* f = ydpxfake_ctl();
    int64_t t_press, t_rel, t_sync;
    yin_source src;
    ring_open();
    fake_setup();
    f->din_value = 0x1F;   /* a RESPONSEPixx at rest: active low */
    d = base_desc();
    d.debounce = true;
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(f->din_debounce, 1);
    run(&g_dev, 2000000000LL);
    g_nev = 0;
    /* red pressed (bit 0 low), then released */
    t_press = g_now - 300000;
    ydpxfake_din_at(t_press, 0x1E);
    run(&g_dev, 5000000);
    t_rel = g_now - 200000;
    ydpxfake_din_at(t_rel, 0x1F);
    run(&g_dev, 5000000);
    CHECK_I(g_nev, 2);
    CHECK_I(g_ev[0].kind, YIN_KIND_BOX);
    CHECK_I(g_ev[0].type, YIN_PRESS);
    CHECK_I(g_ev[0].control, 1);
    CHECK_I(g_ev[0].device, 3);
    CHECK(g_ev[0].value == 1.0f);
    CHECK(g_ev[0].x == 30.0f);
    CHECK_I(g_ev[0].flags, YIN_DEVTICKS);
    CHECK_I(g_ev[0].ticks, (uint32_t)(ydpxfake_device_ns(t_press) & 0xFFFFFFFFu));
    CHECK(g_ev[0].t - t_press >= 145000 && g_ev[0].t - t_press <= 160000);
    CHECK(g_ev[0].unc_us > 0 && g_ev[0].unc_us < 1000);
    {   /* the widest bracket plus the spread: at least the legs' 250 us */
        ydpx_stats s0;
        ydpx_stats_get(&g_dev, &s0);
        CHECK(g_ev[0].unc_us >= (s0.fit.width_ns + s0.fit.spread_ns) / 1000);
        CHECK(g_ev[0].unc_us >= 250);
    }
    CHECK_I(g_ev[1].type, YIN_RELEASE);
    CHECK(g_ev[1].value == 0.0f);
    CHECK(g_ev[1].t - t_rel >= 145000 && g_ev[1].t - t_rel <= 160000);
    /* yellow and blue together: two events, one record */
    g_nev = 0;
    ydpxfake_din_at(g_now - 100000, 0x1F & ~0x0Au);
    /* a bit outside the masks: no event */
    ydpxfake_din_at(g_now - 90000, (0x1F & ~0x0Au) | 0x400u);
    run(&g_dev, 3000000);
    CHECK_I(g_nev, 2);
    CHECK_I(g_ev[0].control, 2);
    CHECK_I(g_ev[1].control, 4);
    CHECK_I(g_ev[1].type, YIN_PRESS);
    /* a timetag later than the read: clamped to the read */
    g_nev = 0;
    ydpxfake_din_at(g_now + 50000000, 0x1F);
    run(&g_dev, 1000000);
    CHECK_I(g_nev, 2);
    CHECK(g_ev[0].t <= g_now);
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.clamped, 1);
    CHECK_I(st.din_records, 5);
    CHECK_I(st.events, 6);
    /* with data: one update and one read */
    CHECK_I(st.rt[YDPX_RT_READ], 4);
    CHECK_I(f->rt_read, 4);
    src = ydpx_source(&g_dev, YIN_KIND_BOX);
    CHECK_I(src.tier, YIN_TIER_UNKNOWN);
    CHECK_I(src.device, 3);
    CHECK(strstr(src.note, "no loopback") != NULL);
    ydpx_close(&g_dev);

    /* TTL inputs: sync bits, active high */
    fake_setup();
    f->din_value = 0;
    d = base_desc();
    d.din_custom = true;
    d.sync_bits = 0x0100;
    d.box_bits = 0x0001;
    d.active_low = 0;
    CHECK(ydpx_open(&g_dev, &d));
    run(&g_dev, 100000000LL);
    g_nev = 0;
    t_sync = g_now - 100000;
    ydpxfake_din_at(t_sync, 0x0101);
    run(&g_dev, 2000000);
    CHECK_I(g_nev, 2);
    CHECK_I(g_ev[0].kind, YIN_KIND_BOX);
    CHECK_I(g_ev[0].type, YIN_PRESS);
    CHECK_I(g_ev[1].kind, YIN_KIND_SYNC);
    CHECK_I(g_ev[1].control, 9);
    CHECK_I(g_ev[1].type, YIN_PRESS);
    ydpx_close(&g_dev);

    /* a ring of 3 records wraps; DIN off */
    fake_setup();
    f->din_value = 0x1F;
    d = base_desc();
    d.din_bytes = 30;
    CHECK(ydpx_open(&g_dev, &d));
    run(&g_dev, 10000000);
    g_nev = 0;
    {
        int k;
        for (k = 0; k < 8; k++) {
            ydpxfake_din_at(g_now - 10000, (k & 1) ? 0x1Fu : 0x1Eu);
            run(&g_dev, 1000000);
        }
    }
    CHECK_I(g_nev, 8);
    CHECK_I(g_ev[7].type, YIN_RELEASE);
    ydpx_close(&g_dev);
    fake_setup();
    d = base_desc();
    d.no_din = true;
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(f->din_log_events, 0);
    ydpxfake_din_at(g_now, 0x1E);
    run(&g_dev, 10000000);
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.din_records, 0);
    ydpx_close(&g_dev);

    /* the write address read back inside a record (one being written):
     * whole records only, and the read address stays on a boundary */
    fake_setup();
    f->din_value = 0x1F;
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    run(&g_dev, 10000000);
    g_nev = 0;
    ydpxfake_din_at(g_now - 30000, 0x1E);
    ydpxfake_din_at(g_now - 20000, 0x1F);
    ydpxfake_din_at(g_now - 10000, 0x1E);
    f->din_torn = 6;
    run(&g_dev, 2000000);
    CHECK_I(g_nev, 3);
    ydpx_stats_get(&g_dev, &st);
    CHECK(st.din_torn >= 1);
    CHECK_I(st.din_records, 3);
    f->din_torn = 0;
    ydpxfake_din_at(g_now - 10000, 0x1F);
    ydpxfake_din_at(g_now - 5000, 0x1E);
    run(&g_dev, 2000000);
    CHECK_I(g_nev, 5);
    if (g_nev == 5) {
        CHECK_I(g_ev[3].type, YIN_RELEASE);
        CHECK_I(g_ev[4].type, YIN_PRESS);
        CHECK(g_ev[4].t <= g_now && g_ev[4].t > g_now - 3000000);
    }
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.din_records, 5);
    ydpx_close(&g_dev);

    /* a backlog of 1000 records (2.5 reads of 400) that crosses the end of
     * a 1200-record ring: every record once, in order */
    fake_setup();
    f->din_value = 0x1F;
    d = base_desc();
    d.din_bytes = 12000;
    CHECK(ydpx_open(&g_dev, &d));
    run(&g_dev, 10000000);
    {
        int k, order_ok = 1;
        uint32_t prev = 0;
        uint64_t r0;
        for (k = 0; k < 700; k++) ydpxfake_din_at(g_now - 10000, (k & 1) ? 0x1Fu : 0x1Eu);
        run(&g_dev, 5000000);
        g_nev = 0;
        for (k = 0; k < 1000; k++) ydpxfake_din_at(g_now - 2000000 + 1000 * k, (k & 1) ? 0x1Fu : 0x1Eu);
        r0 = f->rt_read;
        (void)ydpx_poll(&g_dev);
        g_now += 1000000;
        CHECK_I(g_nev, 400);          /* one read: the 4000-byte chunk */
        CHECK_I(f->rt_read - r0, 1);
        run(&g_dev, 10000000);
        CHECK_I(g_nev, 1000);
        /* in order by the device's timetag (the map may move between polls) */
        for (k = 0; k < g_nev && k < 1000; k++) {
            uint32_t step = g_ev[k].ticks - prev;
            if (g_ev[k].type != ((k & 1) ? YIN_RELEASE : YIN_PRESS) || (k && (step < 999u || step > 1002u)))
                order_ok = 0;
            prev = g_ev[k].ticks;
        }
        CHECK(order_ok);
        CHECK(f->rt_read - r0 >= 4);  /* 400 + 100 to the end, then 400 + 100 */
    }
    ydpx_close(&g_dev);

    /* the default sink with ysp/screen.h first: yscr_push_input() */
    fake_setup();
    f->din_value = 0x1F;
    d = base_desc();
    d.sink = NULL;
    CHECK(ydpx_open(&g_dev, &d));
    run(&g_dev, 10000000);
    g_pushed = 0;
    ydpxfake_din_at(g_now - 10000, 0x1E);
    run(&g_dev, 2000000);
    CHECK_I(g_pushed, 1);
    ydpx_close(&g_dev);
}

/* --- outputs -------------------------------------------------------------------------------- */

static void test_outputs(void) {
    ydpx_desc d;
    ydpx_stats st;
    ydpxfake* f = ydpxfake_ctl();
    const yrt_event* r;
    int n0;
    ring_open();
    fake_setup();
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    run(&g_dev, 6000000000LL);
    /* a set: one write, the marker read by the next poll */
    n0 = f->n_dout;
    CHECK_I(ydpx_out_set(&g_dev, 0x123456, 0xFFFFFF), YDPX_OK);
    CHECK_I(f->n_dout, n0 + 1);
    CHECK_I(f->dout[n0].value, 0x123456);
    CHECK_I(f->dout[n0].sched, 0);
    CHECK_I(ydpx_out_set(&g_dev, 0x000001, 0x0000FF), YDPX_OK);
    CHECK_I(f->dout[n0 + 1].value, 0x123401);
    run(&g_dev, 2000000);
    ring_drain();
    r = last_rec(YDPX_REC_OUT);
    CHECK(r != NULL);
    if (r) {
        CHECK_I(r->u.u32[8], 0x01);
        CHECK_I(r->u.u16[19], 2);
        CHECK(r->u.i64[1] > r->u.i64[0]);
        CHECK_I(r->u.i64[2], 0);
    }
    r = last_rec(YDPX_REC_MARK);
    CHECK(r != NULL);
    if (r) {
        CHECK(r->u.i64[0] == (int64_t)f->dout[n0 + 1].device_ns);
        /* mapped: late by the read leg, as every map */
        CHECK(r->u.i64[1] - ydpxfake_host_of(f->dout[n0 + 1].device_ns) >= 145000);
        CHECK(r->u.i64[1] - ydpxfake_host_of(f->dout[n0 + 1].device_ns) <= 160000);
        CHECK_I(r->u.u16[15], 2);
        CHECK_I(r->u.u32[6], 0x01);
    }
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.marks_lost, 1);   /* the second set took the first's marker */
    CHECK_I(st.marks, 1);
    CHECK_I(st.outs, 2);
    CHECK_I(st.rt[YDPX_RT_WRITE], 2);
    /* a pulse: the schedule times both edges on the device */
    n0 = f->n_dout;
    CHECK_I(ydpx_out_pulse(&g_dev, 12, 1000000), YDPX_OK);
    CHECK_I(f->n_dout, n0 + 2);
    CHECK_I(f->dout[n0].value, 0x12000C);
    CHECK_I(f->dout[n0].sched, 1);
    CHECK_I(f->dout[n0 + 1].value, 0x120000);
    CHECK(f->dout[n0 + 1].device_ns - f->dout[n0].device_ns == 1000000);
    CHECK_I(f->c_sched_units, 0x20);
    CHECK_I(f->c_sched_count, 2);
    CHECK_I(f->c_dout_size, 4);
    CHECK_I(f->c_dout_base, 0x00A00000 + 4 * 12);
    CHECK_I(f->rt_wram, 1);   /* the table at open only */
    /* a code from 256: the scratch pair, one RAM write more */
    run(&g_dev, 3000000);
    n0 = f->n_dout;
    CHECK_I(ydpx_out_pulse(&g_dev, 300, 500), YDPX_OK);
    CHECK_I(f->rt_wram, 2);
    CHECK_I(f->c_dout_base, 0x00A00000 + 1024);
    CHECK_I(f->dout[n0].value, 0x12012C);
    CHECK_I(f->dout[n0 + 1].value, 0x120000);
    /* a second pulse inside the first: REPLACED */
    CHECK_I(ydpx_out_pulse(&g_dev, 7, 100000000), YDPX_OK);
    CHECK_I(ydpx_out_pulse(&g_dev, 8, 1000), YDPX_OK);
    ring_drain();
    r = last_rec(YDPX_REC_OUT);
    CHECK(r && (r->u.u16[18] & YDPX_OUT_REPLACED));
    CHECK(r && (r->u.u16[18] & YDPX_OUT_PULSE) && (r->u.u16[18] & YDPX_OUT_DEVICE_TIMED));
    CHECK(r && r->u.i64[2] == 1000);
    /* bad arguments: refused, yet each is a FAILED record and counted */
    ydpx_stats_get(&g_dev, &st);
    n0 = (int)st.outs_failed;
    CHECK_I(st.out_err, 0);
    CHECK_I(ydpx_out_pulse(&g_dev, 1, 99), YDPX_ERR_ARG);
    ring_drain();
    r = last_rec(YDPX_REC_OUT);
    CHECK(r && (r->u.u16[18] & YDPX_OUT_FAILED) && !(r->u.u16[18] & YDPX_OUT_FLIP));
    CHECK(r && r->u.i64[1] == r->u.i64[0] && r->u.i64[2] == 99 && r->u.u32[8] == 1);
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.outs_failed, n0 + 1);
    CHECK_I(st.out_err, YDPX_ERR_ARG);
    CHECK(r && st.out_err_seq == r->u.u16[19]);
    CHECK_I(st.flips_failed, 0);
    CHECK_I(ydpx_out_pulse(&g_dev, 1, 0), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_pulse(&g_dev, 0x10000, 1000), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_pulse(&g_dev, 1, (int64_t)UINT32_MAX + 1), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_pulse(&g_dev, 1, (int64_t)UINT32_MAX), YDPX_OK);
    CHECK_I(ydpx_out_set(&g_dev, 0x1000000, 0xFFFFFF), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_set(&g_dev, 1, 0x1000000), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_vsync(&g_dev, 0x1000000, 0, 0), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_vsync(&g_dev, 1, -1, 0), YDPX_ERR_ARG);
    CHECK_I(ydpx_out_set(NULL, 1, 1), YDPX_ERR_STATE);
    /* a vsync set: applied at the next sync; the next round trip waits */
    run(&g_dev, 2000000);
    n0 = f->n_dout;
    {
        int64_t before = g_now, deadline = g_now + 5000000;
        uint64_t vs;
        CHECK_I(ydpx_out_vsync(&g_dev, 0x00ABCD, 0, deadline), YDPX_OK);
        CHECK_I(f->n_dout, n0 + 1);
        CHECK_I(f->dout[n0].value, 0x00ABCD);
        vs = f->last_vsync_ns;
        CHECK(f->dout[n0].device_ns == vs);
        CHECK(g_now - before < 1000000);   /* the call returned after the write leg */
        (void)ydpx_poll(&g_dev);
        CHECK(g_now >= ydpxfake_host_of(vs));   /* the poll waited for the sync */
        ring_drain();
        r = last_rec(YDPX_REC_MARK);
        CHECK(r && r->u.i64[0] == (int64_t)vs);
        CHECK(r && (r->u.u16[14] & YDPX_OUT_VSYNC));
        r = last_rec(YDPX_REC_OUT);
        CHECK(r && r->u.i64[3] == deadline);
        CHECK(r && (r->u.u16[18] & YDPX_OUT_VSYNC) && !(r->u.u16[18] & YDPX_OUT_FLIP));
        CHECK(r && !(r->u.u16[18] & YDPX_OUT_PULSE));
    }
    /* a vsync pulse: the schedule starts at the sync */
    run(&g_dev, 20000000);
    n0 = f->n_dout;
    CHECK_I(ydpx_out_vsync(&g_dev, 3, 2000000, 0), YDPX_OK);
    CHECK_I(f->n_dout, n0 + 2);
    CHECK(f->dout[n0].device_ns == f->last_vsync_ns);
    CHECK(f->dout[n0 + 1].device_ns == f->last_vsync_ns + 2000000);
    CHECK_I(f->dout[n0].value & 0xFFFF, 3);
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.rt[YDPX_RT_VSYNC], 2);
    CHECK_I(f->rt_vsync, 2);
    /* the trigger channel: deadline minus offset, flag FLIP */
    {
        yscr_trigger_desc t = ydpx_trigger_channel(&g_dev, -4000000);
        yscr_trigger_info info;
        CHECK(t.fn == ydpx_trigger_fn);
        CHECK(t.ctx == &g_dev);
        CHECK_I(t.offset_ns, -4000000);
        CHECK(strcmp(t.name, "vpixx") == 0);
        run(&g_dev, 20000000);
        memset(&info, 0, sizeof info);
        info.deadline_ns = g_now + 4000000 - 4000000;
        info.code = 9;
        n0 = f->n_dout;
        t.fn(t.ctx, &info);
        CHECK_I(f->n_dout, n0 + 1);
        CHECK_I(f->dout[n0].value, 9);
        ring_drain();
        r = last_rec(YDPX_REC_OUT);
        CHECK(r && (r->u.u16[18] & YDPX_OUT_FLIP) && (r->u.u16[18] & YDPX_OUT_VSYNC));
        CHECK(r && r->u.i64[3] == info.deadline_ns + 4000000);
        info.flags = YSCR_TRIG_FLUSHED;
        t.fn(t.ctx, &info);
        CHECK_I(f->n_dout, n0 + 1);
        run(&g_dev, 20000000);
        ydpx_stats_get(&g_dev, &st);
        CHECK_I(st.flips, 1);   /* the flush wrote nothing */
        CHECK_I(st.flips_failed, 0);
        /* a code wider than DOUT: nothing written, yet the screen's
         * worker drops the result, so the stats and the log say it */
        info.flags = 0;
        info.code = 0x1000000;
        t.fn(t.ctx, &info);
        CHECK_I(f->n_dout, n0 + 1);
        ydpx_stats_get(&g_dev, &st);
        CHECK_I(st.flips, 2);
        CHECK_I(st.flips_failed, 1);
        CHECK_I(st.out_err, YDPX_ERR_ARG);
        ring_drain();
        r = last_rec(YDPX_REC_OUT);
        CHECK(r && (r->u.u16[18] & YDPX_OUT_FLIP) && (r->u.u16[18] & YDPX_OUT_FAILED));
        CHECK(r && r->u.u32[8] == 0x1000000 && r->u.i64[3] == info.deadline_ns + 4000000);
        CHECK(r && st.out_err_seq == r->u.u16[19]);
        /* libdpx fails the write */
        info.code = 5;
        f->present = 0;
        t.fn(t.ctx, &info);
        f->present = 1;
        ydpx_stats_get(&g_dev, &st);
        CHECK_I(st.flips, 3);
        CHECK_I(st.flips_failed, 2);
        CHECK_I(st.out_err, YDPX_ERR_DPX);
        ring_drain();
        r = last_rec(YDPX_REC_OUT);
        CHECK(r && (r->u.u16[18] & YDPX_OUT_FLIP) && (r->u.u16[18] & YDPX_OUT_FAILED));
        CHECK(r && st.out_err_seq == r->u.u16[19]);
        f->error = 0;
        run(&g_dev, 20000000);
        CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
        /* a good flip clears nothing: out_err is the last failure */
        info.code = 6;
        t.fn(t.ctx, &info);
        ydpx_stats_get(&g_dev, &st);
        CHECK_I(st.flips, 4);
        CHECK_I(st.flips_failed, 2);
        CHECK_I(st.out_err, YDPX_ERR_DPX);
        run(&g_dev, 20000000);
    }
    /* a failed write */
    f->error = 0;
    {
        int before = (int)f->rt_write;
        ydpx_stats_get(&g_dev, &st);
        n0 = (int)st.outs_failed;
        f->present = 0;
        CHECK_I(ydpx_out_set(&g_dev, 1, 1), YDPX_ERR_DPX);
        f->present = 1;
        CHECK_I((int)f->rt_write, before);
        ydpx_stats_get(&g_dev, &st);
        CHECK_I(st.outs_failed, n0 + 1);
        CHECK_I(st.flips_failed, 2);
        ring_drain();
        r = last_rec(YDPX_REC_OUT);
        CHECK(r && (r->u.u16[18] & YDPX_OUT_FAILED));
    }
    ydpx_close(&g_dev);
    CHECK_I(ydpx_out_set(&g_dev, 1, 1), YDPX_ERR_STATE);
}

/* --- configuration ------------------------------------------------------------------------ */

static void test_config(void) {
    ydpx_desc d;
    ydpx_video_info vi;
    ydpxfake* f = ydpxfake_ctl();
    const yrt_event* r;
    uint16_t clut[768];
    int i;
    ring_open();
    fake_setup();
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    /* Pixel Mode */
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_OK);
    CHECK_I(f->d_pixel, 1);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_B), YDPX_OK);   /* DATAPixx3 rev 30 >= 27 */
    CHECK_I(f->d_pixel, 4);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_GB), YDPX_OK);  /* TRY: the read back */
    CHECK_I(f->d_pixel, 2);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_OFF), YDPX_OK);
    CHECK_I(f->d_pixel, 0);
    f->accept_pixel = 0;
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_ERR_READBACK);
    CHECK(strstr(ydpx_error(&g_dev), "Pixel Mode: asked 0x1, the device has 0x0") != NULL);
    f->accept_pixel = 7;
    CHECK_I(ydpx_pixel_mode(&g_dev, 4), YDPX_ERR_ARG);
    CHECK_I(ydpx_pixel_mode(&g_dev, -1), YDPX_ERR_ARG);
    ring_drain();
    r = last_rec(YDPX_REC_CONFIG);
    CHECK(r && r->u.u32[0] == YDPX_CFG_PIXEL && r->u.u32[1] == 1 && r->u.u32[2] == 0 &&
          r->u.i32[3] == YDPX_ERR_READBACK);
    /* pixel sync */
    CHECK_I(ydpx_psync(&g_dev, 0, YDPX_PSYNC_SINGLE_LINE | YDPX_PSYNC_BLANK_LINE), YDPX_OK);
    /* the refused RGB was not stored: the device now takes it, but the
     * configuration written with pixel sync is the stored OFF */
    CHECK_I(f->d_pixel, 0);
    CHECK_I(f->d_psync_single, 1);
    CHECK_I(f->d_psync_blank, 1);
    CHECK_I(ydpx_psync(&g_dev, 1079, 0), YDPX_OK);
    CHECK_I(f->d_psync_line, 1079);
    CHECK_I(f->d_psync_single, 0);
    CHECK_I(ydpx_psync(&g_dev, -1, 0), YDPX_ERR_ARG);
    CHECK_I(ydpx_psync(&g_dev, 0, 4), YDPX_ERR_ARG);
    /* DIN drive: the RESPONSEPixx lights */
    CHECK_I(ydpx_din_drive(&g_dev, 0x1F0000, 0x050000), YDPX_OK);
    CHECK_I(f->d_din_dir, 0x1F0000);
    CHECK_I(f->d_din_out, 0x050000);
    CHECK_I(ydpx_din_drive(&g_dev, 0x1000000, 0), YDPX_ERR_ARG);
    /* video mode */
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_M16), YDPX_OK);
    CHECK_I(f->d_vid, YDPX_VID_M16);
    f->accept_vid = ~(1u << YDPX_VID_C48);
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_C48), YDPX_ERR_READBACK);
    CHECK_I(f->d_vid, YDPX_VID_M16);
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_M16G), YDPX_OK);   /* a DATAPixx3 */
    CHECK_I(ydpx_vid_mode(&g_dev, 4), YDPX_ERR_ARG);
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_C24), YDPX_OK);
    /* the CLUT */
    for (i = 0; i < 768; i++) clut[i] = (uint16_t)(i * 85);
    CHECK_I(ydpx_vid_clut(&g_dev, clut), YDPX_OK);
    CHECK_I(f->clut_writes, 1);
    CHECK_I(f->clut[767], (uint16_t)(767 * 85));
    CHECK_I(ydpx_vid_clut(&g_dev, NULL), YDPX_ERR_ARG);
    /* the sequencer */
    CHECK_I(ydpx_seq_set(&g_dev, YDPX_SEQ_QUAD12X), YDPX_OK);
    CHECK_I(f->d_seq, YDPX_SEQ_QUAD12X);
    CHECK_I(ydpx_seq_get(&g_dev), YDPX_SEQ_QUAD12X);
    CHECK_I(f->selected, 60);
    (void)ydpx_poll(&g_dev);
    CHECK_I(f->selected, 30);   /* the poll selects the I/O device first */
    CHECK_I(ydpx_seq_set(&g_dev, 0x70), YDPX_ERR_ARG);
    CHECK_I(ydpx_seq_set(&g_dev, YDPX_SEQ_QUAD4X), YDPX_OK);
    ring_drain();
    r = last_rec(YDPX_REC_CONFIG);
    CHECK(r && r->u.u32[0] == YDPX_CFG_SEQ && r->u.u32[1] == 0x20 && r->u.u32[2] == 0x20 && r->u.i32[3] == 0);
    /* the orientation */
    CHECK_I(ydpx_ppx_orient(&g_dev, YDPX_ORIENT_REAR | YDPX_ORIENT_CEILING), YDPX_OK);
    CHECK_I(f->d_rear, 1);
    CHECK_I(f->d_ceiling, 1);
    CHECK_I(ydpx_ppx_orient(&g_dev, YDPX_ORIENT_CEILING), YDPX_OK);
    CHECK_I(f->d_rear, 0);
    CHECK_I(ydpx_ppx_orient(&g_dev, 4), YDPX_ERR_ARG);
    /* the video, as the device measures it */
    CHECK_I(ydpx_video(&g_dev, &vi), YDPX_OK);
    CHECK_I(vi.period_ns, 8333333);
    CHECK_I(vi.w, 1920);
    CHECK_I(vi.h, 1080);
    CHECK_I(vi.mode, YDPX_VID_C24);
    CHECK_I(vi.seq, YDPX_SEQ_QUAD4X);
    CHECK_I(vi.orient, YDPX_ORIENT_CEILING);
    CHECK_I(ydpx_video(&g_dev, NULL), YDPX_ERR_ARG);
    /* with ydpx_subframes_get() */
    {
        ydpx_subframes sf;
        CHECK_I(ydpx_subframes_get(vi.seq, vi.w, vi.h, vi.period_ns, vi.orient, &sf), YDPX_OK);
        CHECK_I(sf.n, 4);
        CHECK(sf.flags & YDPX_SF_FLIP_Y);
    }
    /* ydpx_with: a TRACKPixx backend's hook */
    {
        int seen = 0;
        struct ctx { int* seen; int sel; } c;
        c.seen = &seen;
        c.sel = 0;
        CHECK_I(ydpx_with(&g_dev, YDPX_DEVSEL(YDPX_MODEL_IOHUB), NULL, &c), YDPX_ERR_ARG);
        (void)seen;
    }
    ydpx_close(&g_dev);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_ERR_STATE);
    CHECK_I(ydpx_seq_get(&g_dev), YDPX_ERR_STATE);

    /* firmware too old, no PROPixx, a missing optional function */
    fake_setup();
    f->fw[6] = 10;
    f->fw[3] = 20;
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(ydpx_seq_set(&g_dev, YDPX_SEQ_QUAD12X), YDPX_ERR_UNSUPPORTED);
    CHECK(strstr(ydpx_error(&g_dev), "needs PROPixx rev 11; this one is rev 10") != NULL);
    CHECK_I(ydpx_seq_set(&g_dev, YDPX_SEQ_QUAD4X), YDPX_OK);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_B), YDPX_ERR_UNSUPPORTED);
    CHECK(strstr(ydpx_error(&g_dev), "rev >= 27") != NULL);
    ydpx_close(&g_dev);
    fake_setup();
    f->models = 1u << 4;   /* a VIEWPixx */
    f->fw[4] = 40;
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(ydpx_seq_set(&g_dev, YDPX_SEQ_QUAD4X), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_seq_get(&g_dev), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_ppx_orient(&g_dev, 0), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_GB), YDPX_ERR_UNSUPPORTED);   /* VIEWPixx rev < 48 */
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_OK);
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_M16G), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_video(&g_dev, &vi), YDPX_OK);
    CHECK_I(vi.seq, -1);
    ydpx_close(&g_dev);
    fake_setup();
    g_lib.EnableDoutPixelModeGB = NULL;
    g_lib.DisableDoutPixelModeGB = NULL;   /* a group with one missing is not called at all */
    g_lib.GetVidVActive = NULL;
    g_lib.ready = 0;
    ydpx__lock_free(ydpx__lmx(&g_lib));
    CHECK(ydpx_lib_init(&g_lib));
    CHECK_I(g_lib.missing, YDPX_FEAT_PIXEL_GB | YDPX_FEAT_VIDEO);
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_GB), YDPX_ERR_SYMBOL);
    CHECK(strstr(ydpx_error(&g_dev), "DPxEnableDoutPixelModeGB") != NULL);
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_M16), YDPX_ERR_SYMBOL);
    CHECK(strstr(ydpx_error(&g_dev), "DPxGetVidVActive") != NULL);
    CHECK_I(ydpx_video(&g_dev, &vi), YDPX_ERR_SYMBOL);
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_OK);
    ydpx_close(&g_dev);
    /* a key with a serial needs DPxGetSerialNumber */
    fake_setup();
    g_lib.GetSerialNumber = NULL;
    g_lib.ready = 0;
    ydpx__lock_free(ydpx__lmx(&g_lib));
    CHECK(ydpx_lib_init(&g_lib));
    d = base_desc();
    d.key = "dpx:DP3-123456";
    CHECK(!ydpx_open(&g_dev, &d));
    CHECK(strstr(ydpx_error(&g_dev), "DPxGetSerialNumber") != NULL);
    d.key = "dpx";
    CHECK(ydpx_open(&g_dev, &d));
    {
        ydpx_ident id;
        ydpx_identity(&g_dev, &id);
        CHECK(id.serial[0] == '\0');
    }
    ydpx_close(&g_dev);
}

static void with_fn(void* ctx, const ydpx_lib* lib) {
    int* sel = (int*)ctx;
    (void)lib;
    *sel = ydpxfake_ctl()->selected;
}

/* --- the lifecycle ----------------------------------------------------------------------------- */

static void test_lifecycle(void) {
    ydpx_desc d;
    ydpx_stats st;
    ydpxfake* f = ydpxfake_ctl();
    const yrt_event* r;
    int sel = 0;
    int64_t lost_at;
    ring_open();
    fake_setup();
    f->din_value = 0x1F;
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_OK);
    CHECK_I(ydpx_seq_set(&g_dev, YDPX_SEQ_QUAD4X), YDPX_OK);
    CHECK_I(ydpx_ppx_orient(&g_dev, YDPX_ORIENT_REAR), YDPX_OK);
    CHECK_I(ydpx_psync(&g_dev, 7, YDPX_PSYNC_BLANK_LINE), YDPX_OK);
    CHECK_I(ydpx_din_drive(&g_dev, 0x1F0000, 0x010000), YDPX_OK);
    CHECK_I(ydpx_vid_mode(&g_dev, YDPX_VID_M16), YDPX_OK);
    {
        uint16_t clut[768];
        int i;
        for (i = 0; i < 768; i++) clut[i] = (uint16_t)(65535 - 77 * i);
        CHECK_I(ydpx_vid_clut(&g_dev, clut), YDPX_OK);
    }
    CHECK_I(ydpx_with(&g_dev, YDPX_DEVSEL(YDPX_MODEL_TRACKPIXX), with_fn, &sel), YDPX_OK);
    CHECK_I(sel, 70);
    CHECK_I(ydpx_out_set(&g_dev, 0, 1), YDPX_OK);
    CHECK_I(f->selected, 30);   /* an output selects the I/O device first */
    CHECK_I(ydpx_with(&g_dev, YDPX_DEVSEL(YDPX_MODEL_IOHUB), with_fn, &sel), YDPX_ERR_UNSUPPORTED);
    run(&g_dev, 6000000000LL);
    /* unplugged: libdpx reports an error */
    lost_at = g_now;
    f->present = 0;
    run(&g_dev, 3000000);
    CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
    CHECK_I(ydpx_out_set(&g_dev, 1, 1), YDPX_ERR_STATE);
    {   /* a flip while LOST: refused without the libdpx lock, and shown */
        yscr_trigger_desc t = ydpx_trigger_channel(&g_dev, 0);
        yscr_trigger_info info;
        memset(&info, 0, sizeof info);
        info.code = 4;
        info.deadline_ns = g_now + 8000000;
        t.fn(t.ctx, &info);
        ydpx_stats_get(&g_dev, &st);
        CHECK_I(st.flips, 1);
        CHECK_I(st.flips_failed, 1);
        CHECK_I(st.out_err, YDPX_ERR_STATE);
        CHECK_I(st.outs_failed, 2);   /* the set above and the flip */
        ring_drain();
        r = last_rec(YDPX_REC_OUT);
        CHECK(r && (r->u.u16[18] & YDPX_OUT_FLIP) && (r->u.u16[18] & YDPX_OUT_FAILED));
        CHECK(r && r->u.u32[8] == 4 && r->u.i64[3] == info.deadline_ns && r->u.i64[1] == r->u.i64[0]);
        CHECK(r && st.out_err_seq == r->u.u16[19] && r->u.u16[19] != 0);
    }
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), YDPX_ERR_STATE);
    CHECK(strstr(ydpx_error(&g_dev), "the device is lost") != NULL);
    CHECK_I(ydpx_with(&g_dev, 30, with_fn, &sel), YDPX_ERR_STATE);
    ring_drain();
    r = last_rec(YDPX_REC_STATE);
    CHECK(r && r->u.u32[1] == YDPX_LOST && r->u.u32[2] == YDPX_WHY_DISCONNECTED);
    run(&g_dev, 2500000000LL);   /* retries fail: no device */
    CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
    CHECK(f->rt_open >= 3);
    /* replugged after a power cycle: the clock and the registers reset */
    f->present = 1;
    f->boot_host = g_now;
    f->dev_start_ns = 0;
    f->d_pixel = 0; f->c_pixel = 0; f->d_seq = 0; f->c_seq = 0; f->d_rear = 0; f->c_rear = 0;
    f->d_psync_line = 0; f->c_psync_line = 0; f->d_vid = 0; f->c_vid = 0; f->d_din_dir = 0; f->c_din_dir = 0;
    f->din_log_events = 0;
    memset(f->clut, 0, sizeof f->clut);
    f->clut_writes = 0;
    run(&g_dev, 1100000000LL);
    CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
    /* the CLUT too: a power cycle lost it */
    CHECK_I(f->clut_writes, 1);
    CHECK_I(f->clut[0], 65535);
    CHECK_I(f->clut[767], (uint16_t)(65535 - 77 * 767));
    {   /* at once: the new clock's map, not the old one's */
        int64_t th = g_now - 20000;
        g_nev = 0;
        ydpxfake_din_at(th, 0x1E);
        run(&g_dev, 2000000);
        ydpxfake_din_at(g_now - 20000, 0x1F);
        run(&g_dev, 2000000);
        CHECK_I(g_nev, 2);
        CHECK(g_ev[0].t - th >= 140000 && g_ev[0].t - th <= 170000);
    }
    CHECK_I(f->d_pixel, 1);
    CHECK_I(f->d_seq, YDPX_SEQ_QUAD4X);
    CHECK_I(f->d_rear, 1);
    CHECK_I(f->d_psync_line, 7);
    CHECK_I(f->d_psync_blank, 1);
    CHECK_I(f->d_din_dir, 0x1F0000);
    CHECK_I(f->d_vid, YDPX_VID_M16);
    CHECK_I(f->din_log_events, 1);
    ring_drain();
    r = last_rec(YDPX_REC_GAP);
    CHECK(r != NULL);
    if (r) {
        CHECK(r->u.i64[0] <= lost_at && r->u.i64[0] > lost_at - 3000000);
        CHECK(r->u.i64[1] > r->u.i64[0] + 2500000000LL);
    }
    r = last_rec(YDPX_REC_STATE);
    CHECK(r && r->u.u32[1] == YDPX_RUNNING && r->u.u32[3] == 2);
    CHECK_I(count_rec(YDPX_REC_IDENT), 2);
    /* the fit started again on the new clock */
    run(&g_dev, 2000000000LL);
    {
        /* near the newest point: the slope stays nominal for 5 s, and the
         * clock is 50 ppm off */
        uint64_t dn = ydpxfake_device_ns(g_now - 50000000);
        int64_t err = ydpx_map(&g_dev, dn) - ydpxfake_host_of(dn);
        CHECK(err >= 145000 && err <= 160000);
    }
    g_nev = 0;
    ydpxfake_din_at(g_now - 10000, 0x1E);
    run(&g_dev, 2000000);
    CHECK_I(g_nev, 1);
    /* not ready without an error, the device still in libdpx's table */
    f->not_ready = 1;
    run(&g_dev, 2000000);
    CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
    f->not_ready = 0;
    run(&g_dev, 1100000000LL);
    CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
    /* the clock stands still: SILENT after stall_ns */
    f->frozen_ns = ydpxfake_device_ns(g_now);
    f->frozen = 1;
    run(&g_dev, 50000000);
    CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
    run(&g_dev, 60000000);
    CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
    ring_drain();
    r = last_rec(YDPX_REC_STATE);
    CHECK(r && r->u.u32[2] == YDPX_WHY_SILENT);
    f->frozen = 0;
    /* another device comes back: FAILED */
    memcpy(f->serial[3], "OTHER", 6);
    run(&g_dev, 1100000000LL);
    CHECK_I(ydpx_state(&g_dev), YDPX_FAILED);
    ring_drain();
    r = last_rec(YDPX_REC_STATE);
    CHECK(r && r->u.u32[2] == YDPX_WHY_WRONG_DEVICE);
    CHECK(has_text("wrong another device came back"));
    CHECK_I(f->open, 0);
    ydpx_stats_get(&g_dev, &st);
    CHECK_I(st.state, YDPX_FAILED);
    CHECK_I(st.opens, 3);
    CHECK_I(f->select_errors, 0);
    CHECK_I(f->serial_oob, 0);
    ydpx_close(&g_dev);
    CHECK_I(ydpx_state(&g_dev), YDPX_CLOSED);
}

/* --- libdpx's selection ---------------------------------------------------------------------- */

static void test_select(void) {
    ydpx_desc d;
    ydpx_ident id, list[8];
    ydpxfake* f = ydpxfake_ctl();
    char err[160];
    int sel = 0, n;
    ring_open();
    /* the fake keeps libdpx's side effects of a failed select */
    fake_setup();
    CHECK_I(g_lib.Open(), 0);
    CHECK_I(g_lib.SelectDevice(YDPX_DEVSEL(YDPX_MODEL_VIEWPIXX)), 0);
    CHECK_I(f->select_errors, 1);
    CHECK_I(g_lib.GetError(), -1012);
    (void)g_lib.GetSerialNumber();
    CHECK_I(f->serial_oob, 1);
    CHECK(g_lib.DetectDevice(YDPX_DEVSEL(YDPX_MODEL_DATAPIXX3)));
    CHECK(!g_lib.DetectDevice(YDPX_DEVSEL(YDPX_MODEL_VIEWPIXX)));
    CHECK_I(f->select_errors, 1);
    g_lib.Close();

    /* the default rig: no select of an absent device */
    fake_setup();
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    CHECK_I(ydpx_with(&g_dev, YDPX_DEVSEL(YDPX_MODEL_IOHUB), with_fn, &sel), YDPX_ERR_UNSUPPORTED);
    CHECK_I(ydpx_with(&g_dev, 95, with_fn, &sel), YDPX_ERR_UNSUPPORTED);
    CHECK_I(f->select_errors, 0);
    ydpx_close(&g_dev);

    /* a VIEWPixx alone: the three DATAPixx models probed before it are
     * absent, and so are the PROPixx and the TRACKPixx */
    fake_setup();
    f->models = 1u << YDPX_MODEL_VIEWPIXX;
    f->fw[4] = 50;
    f->part[4] = 4000;
    memcpy(f->serial[4], "VPX-4", 6);
    d = base_desc();
    d.key = "dpx:VPX-4";
    CHECK(ydpx_open(&g_dev, &d));
    ydpx_identity(&g_dev, &id);
    CHECK_I(id.model, YDPX_MODEL_VIEWPIXX);
    CHECK(strcmp(id.serial, "VPX-4") == 0);
    CHECK_I(id.firmware, 50);
    CHECK_I(id.part, 4000);
    CHECK_I(id.has, 0);
    run(&g_dev, 10000000);
    f->open = 0;               /* lost, then back: identified again */
    run(&g_dev, 2000000);
    CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
    run(&g_dev, 1100000000LL);
    CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
    CHECK_I(f->select_errors, 0);
    CHECK_I(f->serial_oob, 0);
    ydpx_close(&g_dev);
    n = ydpx_list(&g_lib, list, 8, err);
    CHECK_I(n, 1);
    if (n == 1) CHECK(strcmp(list[0].serial, "VPX-4") == 0);
    CHECK_I(f->select_errors, 0);
    CHECK_I(f->serial_oob, 0);
}

/* --- the reader thread ------------------------------------------------------------------------ */

static void push_fn(void* ctx, const ydpx_lib* lib) {
    uint32_t* datum = (uint32_t*)ctx;
    (void)lib;
    ydpxfake_din_at(yrt_now_ns(), *datum);
}

static void test_thread(void) {
    ydpx_desc d;
    ydpx_stats st;
    ydpxfake* f = ydpxfake_ctl();
    int64_t t_push[200], t0;
    int k, n = 0, bad = 0;
    int64_t worst = 0;
    g_real = 1;
    ring_open();
    fake_setup();
    f->write_ns = f->read_ns = f->jitter_ns = 0;   /* the legs take no time */
    f->boot_host = yrt_now_ns() - 1000000000LL;
    f->din_value = 0x1F;
    d = base_desc();
    d.manual = false;
    d.now = NULL;
    g_nev = 0;
    CHECK(ydpx_open(&g_dev, &d));
    t0 = yrt_now_ns();
    (void)yrt_sleep_ns(200000000);
    for (k = 0; k < 200; k++) {
        uint32_t datum = (k & 1) ? 0x1Fu : 0x1Eu;
        t_push[k] = yrt_now_ns();
        CHECK_I(ydpx_with(&g_dev, 30, push_fn, &datum), YDPX_OK);
        (void)yrt_sleep_ns(9000000);
    }
    (void)yrt_sleep_ns(100000000);
    ydpx_stats_get(&g_dev, &st);
    ydpx_close(&g_dev);
    g_real = 0;
    CHECK_I(g_nev, 200);
    for (k = 0; k < g_nev && k < 200; k++) {
        int64_t e = g_ev[k].t - t_push[k];
        if (e < 0) e = -e;
        if (e > worst) worst = e;
        if (e > 200000) bad++;
        n++;
    }
    CHECK_I(bad, 0);
    {
        double secs = (double)(st.last_poll_ns - t0) / 1e9;
        printf("dpx_test: reader thread, poll 1 ms: %llu polls in %.2f s, CPU %.1f ms (%.2f us a poll, "
               "%.2f%% of a core), longest poll %.1f us; %d events, worst |t - push| %.1f us\n",
               (unsigned long long)st.polls, secs, (double)st.reader_cpu_ns / 1e6,
               st.polls ? (double)st.reader_cpu_ns / 1e3 / (double)st.polls : 0.0,
               secs > 0 ? 100.0 * (double)st.reader_cpu_ns / 1e9 / secs : 0.0, (double)st.poll_max_ns / 1e3, n,
               (double)worst / 1e3);
        CHECK(st.polls > 1000);
#if defined(_WIN32)
        /* GetThreadTimes() charges whole scheduler ticks (15.6 ms) to the
         * thread running at the tick: a reader of a few us a poll can show
         * 0 for seconds (windows-latest CI: 0.0 ms over 2.1 s) */
        CHECK(st.reader_cpu_ns >= 0);
#else
        CHECK(st.reader_cpu_ns > 0);
#endif
    }
}

/* Outputs from a second thread while the reader polls: every libdpx call
 * under the one lock (the fake counts legs of two callers at once), and
 * clean under ThreadSanitizer. */
typedef struct out_job {
    ydpx_dev* dev;
    int n, ok;
} out_job;

static void out_job_fn(void* ctx, const yrt_job_info* info) {
    out_job* j = (out_job*)ctx;
    int k;
    (void)info;
    for (k = 0; k < j->n; k++) {
        int rc = (k & 1) ? ydpx_out_set(j->dev, ((uint32_t)k & 0xFFu) << 16, 0xFF0000u)
                         : ydpx_out_pulse(j->dev, (uint32_t)(k & 0x1FF), 100000);
        if (rc == YDPX_OK) j->ok++;
        (void)yrt_sleep_ns(700000);
    }
}

static void unplug_slow_fn(void* ctx, const ydpx_lib* lib) {
    ydpxfake* f = ydpxfake_ctl();
    (void)ctx;
    (void)lib;
    f->open_ns = 40000000;   /* ten slow opens: a lock-waiting output ends */
    f->open_slow = 10;
    f->present = 0;
}

static void real_wait(void* ctx, int64_t ns) {
    int64_t end = yrt_now_ns() + ns;
    (void)ctx;
    while (yrt_now_ns() < end) { }
}

static void test_thread_outputs(void) {
    ydpx_desc d;
    ydpx_stats st;
    ydpxfake* f = ydpxfake_ctl();
    yrt_worker w;
    yrt_worker_desc wd;
    out_job job;
    int k, mapped = 0;
    g_real = 1;
    ring_open();
    fake_setup();
    f->advance = real_wait;          /* legs take real time: 30 us each */
    f->write_ns = f->read_ns = 30000;
    f->jitter_ns = 0;
    f->boot_host = yrt_now_ns() - 1000000000LL;
    f->din_value = 0x1F;
    d = base_desc();
    d.manual = false;
    d.now = NULL;
    d.no_elevate = true;
    CHECK(ydpx_open(&g_dev, &d));
    (void)yrt_sleep_ns(300000000);   /* a map first */
    memset(&w, 0, sizeof w);
    memset(&wd, 0, sizeof wd);
    wd.no_elevate = true;
    job.dev = &g_dev;
    job.n = 300;
    job.ok = 0;
    CHECK(yrt_worker_open(&w, &wd));
    CHECK(yrt_worker_submit(&w, yrt_now_ns(), out_job_fn, &job) > 0);
    for (k = 0; k < 200; k++) {      /* and this thread reads */
        ydpx_stats_get(&g_dev, &st);
        if (ydpx_map(&g_dev, ydpxfake_device_ns(yrt_now_ns())) != 0) mapped++;
        (void)yrt_sleep_ns(1000000);
    }
    yrt_worker_close(&w);            /* joins: the job is done */
    (void)yrt_sleep_ns(20000000);
    ydpx_stats_get(&g_dev, &st);
    ydpx_close(&g_dev);
    g_real = 0;
    CHECK_I(job.ok, 300);
    CHECK_I(st.outs, 300);
    CHECK_I(st.outs_failed, 0);
    CHECK_I(f->overlaps, 0);
    CHECK(st.polls > 200);
    CHECK_I(mapped, 200);
    CHECK_I(st.marks + st.marks_lost, 300);

    /* LOST, and the reader's reconnect holds the libdpx lock 40 ms of
     * every 50 (a slow DPxOpen): an output answers at once */
    fake_setup();
    f->advance = real_wait;
    f->write_ns = f->read_ns = 0;
    f->boot_host = yrt_now_ns() - 1000000000LL;
    d = base_desc();
    d.manual = false;
    d.now = NULL;
    d.no_elevate = true;
    d.retry_ns = 10000000;
    g_real = 1;
    CHECK(ydpx_open(&g_dev, &d));
    /* the fake's state under the libdpx lock, as the reader reads it */
    CHECK_I(ydpx_with(&g_dev, 30, unplug_slow_fn, NULL), YDPX_OK);
    (void)yrt_sleep_ns(100000000);
    CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
    {
        int64_t worst = 0;
        for (k = 0; k < 40; k++) {
            int64_t a = yrt_now_ns();
            CHECK_I(ydpx_out_set(&g_dev, 1, 1), YDPX_ERR_STATE);
            a = yrt_now_ns() - a;
            if (a > worst) worst = a;
            (void)yrt_sleep_ns(3000000);
        }
        printf("dpx_test: an output while LOST, during a 40 ms DPxOpen: at most %.1f us\n", (double)worst / 1e3);
        CHECK(worst < 5000000);
    }
    ydpx_close(&g_dev);
    g_real = 0;
}

/* --- the role glue --------------------------------------------------------------------------- */

static void test_glue(void) {
    static ydev_roles roles;
    memset(&roles, 0, sizeof roles);
    CHECK_I(ydpx_role(&roles, "vpixx"), 1);
    CHECK_I(ydpx_role(&roles, "vpixx"), 1);
    CHECK_I(ydpx_role(&roles, "box"), 2);
    CHECK_I(ydpx_role(&roles, "a_role_name_longer_than_31_chars"), 0);
    CHECK_I(ydpx_role(&roles, ""), 0);
    CHECK_I(ydpx_role(NULL, "x"), 0);
}

/* --- Pixel Mode on each I/O device ---------------------------------------------------------- */

/* libdpx's Pixel Mode B functions select the DATAPixx3 themselves, so on a
 * device without one they fail with -1012; its RGB and GB functions do
 * the same outside devsel 20 to 59, so on a DATAPixx (the fake models
 * both). Off, and each mode, on each kind of I/O device alone: no call
 * libdpx refuses, and no call of a mode the device lacks. */
static void test_pixel_models(void) {
    static const struct { int model; unsigned fw; int rgb, gb, b; } k[] = {
        { YDPX_MODEL_DATAPIXX, 20, YDPX_ERR_UNSUPPORTED, YDPX_ERR_UNSUPPORTED, YDPX_ERR_UNSUPPORTED },
        { YDPX_MODEL_DATAPIXX2, 20, YDPX_OK, YDPX_OK, YDPX_ERR_UNSUPPORTED },
        { YDPX_MODEL_DATAPIXX3, 30, YDPX_OK, YDPX_OK, YDPX_OK },
        { YDPX_MODEL_DATAPIXX3, 26, YDPX_OK, YDPX_OK, YDPX_ERR_UNSUPPORTED },
        { YDPX_MODEL_VIEWPIXX, 30, YDPX_ERR_UNSUPPORTED, YDPX_ERR_UNSUPPORTED, YDPX_ERR_UNSUPPORTED },
        { YDPX_MODEL_VIEWPIXX, 40, YDPX_OK, YDPX_ERR_UNSUPPORTED, YDPX_ERR_UNSUPPORTED },
        { YDPX_MODEL_VIEWPIXX, 50, YDPX_OK, YDPX_OK, YDPX_ERR_UNSUPPORTED },
        { YDPX_MODEL_PROPIXX_CTRL, 20, YDPX_OK, YDPX_OK, YDPX_ERR_UNSUPPORTED },
    };
    ydpxfake* f = ydpxfake_ctl();
    ydpx_desc d;
    size_t i;
    ring_open();
    for (i = 0; i < sizeof k / sizeof k[0]; i++) {
        int line_fail = g_failures;
        fake_setup();
        f->models = 1u << k[i].model;
        if (k[i].model == YDPX_MODEL_PROPIXX_CTRL) f->models |= 1u << YDPX_MODEL_PROPIXX;
        f->fw[k[i].model] = k[i].fw;
        d = base_desc();
        CHECK(ydpx_open(&g_dev, &d));
        CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_OFF), YDPX_OK);
        CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_RGB), k[i].rgb);
        if (k[i].rgb == YDPX_OK) CHECK_I(f->d_pixel, 1);
        CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_GB), k[i].gb);
        if (k[i].gb == YDPX_OK) CHECK_I(f->d_pixel, 2);
        CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_B), k[i].b);
        if (k[i].b == YDPX_OK) CHECK_I(f->d_pixel, 4);
        CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_OFF), YDPX_OK);
        CHECK_I(f->d_pixel, 0);
        /* a reconnect writes the stored off again, on the same variants */
        f->present = 0;
        run(&g_dev, 3000000000LL);
        CHECK_I(ydpx_state(&g_dev), YDPX_LOST);
        f->present = 1;
        run(&g_dev, 2000000000LL);
        CHECK_I(ydpx_state(&g_dev), YDPX_RUNNING);
        CHECK_I(f->pixel_b_refused, 0);
        CHECK_I(f->pixel_refused, 0);
        CHECK_I(f->pixel_undocumented, 0);
        CHECK_I(f->select_errors, 0);
        ydpx_close(&g_dev);
        if (g_failures != line_fail) fprintf(stderr, "dpx_test: Pixel Mode on %s rev %u\n", ydpx_model_name(k[i].model), k[i].fw);
    }
    /* a DATAPixx3 with B left in its register by another program: off clears it */
    fake_setup();
    d = base_desc();
    CHECK(ydpx_open(&g_dev, &d));
    f->c_pixel = f->d_pixel = 4;
    CHECK_I(ydpx_pixel_mode(&g_dev, YDPX_PIXEL_OFF), YDPX_OK);
    CHECK_I(f->d_pixel, 0);
    ydpx_close(&g_dev);
    /* the fake's rule itself: a B call with no DATAPixx3 is libdpx's -1012 */
    fake_setup();
    f->models = 1u << YDPX_MODEL_VIEWPIXX;
    CHECK_I(g_lib.Open(), 0);
    g_lib.DisableDoutPixelModeB();
    CHECK_I(g_lib.GetError(), -1012);
    CHECK_I(f->pixel_b_refused, 1);
    g_lib.Close();
    /* and an RGB or GB call outside devsel 20 to 59: a DATAPixx refused,
     * a VIEWPixx (40) and devsel -1 on it taken */
    fake_setup();
    f->models = 1u << YDPX_MODEL_DATAPIXX | 1u << YDPX_MODEL_VIEWPIXX;
    f->fw[YDPX_MODEL_VIEWPIXX] = 50;
    CHECK_I(g_lib.Open(), 0);
    g_lib.SelectDevice(10);
    g_lib.DisableDoutPixelMode();
    CHECK_I(g_lib.GetError(), -1012);
    g_lib.ClearError();
    CHECK_I(g_lib.IsDoutPixelModeGB(), 0);
    CHECK_I(g_lib.GetError(), -1012);
    CHECK_I(f->pixel_refused, 2);
    g_lib.ClearError();
    g_lib.SelectDevice(40);
    g_lib.EnableDoutPixelModeGB();
    CHECK_I(g_lib.GetError(), 0);
    CHECK_I(f->c_pixel, 2);
    g_lib.SelectDevice(-1);
    CHECK_I(g_lib.IsDoutPixelModeGB(), 1);
    CHECK_I(f->pixel_refused, 2);
    g_lib.Close();
    printf("  Pixel Mode on each I/O device: ok\n");
}

int main(void) {
    test_names();
    test_caps();
    test_subframes();
    test_encodings();
    test_loader();
    test_real_libdpx();
    test_open();
    test_clock();
    test_din();
    test_outputs();
    test_config();
    test_lifecycle();
    test_select();
    test_pixel_models();
    test_thread();
    test_thread_outputs();
    test_glue();
    ydpx_lib_close(&g_lib);
    if (g_failures) {
        fprintf(stderr, "dpx_test: %d of %d checks failed\n", g_failures, g_checks);
        return 1;
    }
    printf("dpx_test: all %d checks passed\n", g_checks);
    return 0;
}
