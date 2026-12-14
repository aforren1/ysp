/* eye_cam_fuzz.c - fuzz target for ysp/eye.h's webcam backend: every path
 * that takes a camera frame, the caller's frame description, or a model's
 * output (the runtime's floats are untrusted: a changed or damaged model
 * gives any values, NaN too). The first input byte picks the target (its
 * value mod 6), the rest is its input:
 *   0  the eye strip (yeye__cam_strip) on a frame of input-chosen size,
 *      format and pitch, its pixels and its 478 landmarks from the input
 *   1  the detector's decode (yeye__cam_decode): scores and boxes from the
 *      input, an input-chosen frame size
 *   2  the face geometry: the landmark projection, the next rectangle, the
 *      smoothing at input-chosen times, and the warp of a rectangle from the
 *      input (NaN and huge values included) out of a small frame
 *   3  yeye__cam_frame_check on an input-made yeye_frame
 *   4  the ridge and its prediction on input values, sizes from the input
 *   5  the resize and CLAHE on gray images of input-chosen size
 * Every input must return without a sanitizer report.
 *
 * libFuzzer, clang:
 *     clang -O1 -g -fsanitize=fuzzer,address,undefined -Iinclude tests/fuzz/eye_cam_fuzz.c -o eye_cam_fuzz
 * Self-driven (gcc; random inputs, N per target; N = 0 runs the built-in
 * seeds once, as ctest's eye_cam_fuzz_seeds does; on this kernel ASan needs
 * setarch -R):
 *     gcc -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DYSP_FUZZ_SELF \
 *         -Iinclude tests/fuzz/eye_cam_fuzz.c -o eye_cam_self -lm -ldl -lpthread && setarch -R ./eye_cam_self 100000
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NT 6

static volatile unsigned g_sink;

typedef struct rd { const uint8_t* p; size_t n, i; } rd;

static unsigned rd_u8(rd* r) { return r->i < r->n ? r->p[r->i++] : 0u; }
static unsigned rd_u16(rd* r) { unsigned a = rd_u8(r); return a | rd_u8(r) << 8; }
static float rd_f32(rd* r) {
    uint32_t u = rd_u16(r);
    float f;
    u |= (uint32_t)rd_u16(r) << 16;
    memcpy(&f, &u, sizeof f);
    return f;
}
/* a float that is usually in range, sometimes anything */
static float rd_val(rd* r, float scale) {
    unsigned k = rd_u8(r);
    if (k < 200) return ((float)rd_u16(r) / 65535.0f - 0.25f) * scale;
    return rd_f32(r);
}

static uint8_t g_px[320 * 240 * 4 + 64];
static uint8_t g_gray[320 * 240];
static yeye__cam_clahe_mem g_cm;
static yeye__cam_net g_net;
static yeye__cam_smooth g_sm;
static float g_lm[3 * YEYE__CAM_NLM];

static void t_strip(rd* r) {
    static const int bpps[4][4] = { { 3, 0, 1, 2 }, { 3, 2, 1, 0 }, { 4, 0, 1, 2 }, { 4, 2, 1, 0 } };
    float lm2[2 * YEYE__CAM_NLM];
    uint8_t out[YEYE__CAM_STRIP];
    yeye__cam_img im;
    yeye__cam_box b;
    float mean, sd;
    int f = (int)(rd_u8(r) & 3), i, pad = (int)(rd_u8(r) % 9);
    size_t k;
    im.w = 1 + (int)(rd_u16(r) % 300);
    im.h = 1 + (int)(rd_u16(r) % 220);
    im.bpp = bpps[f][0];
    im.r = bpps[f][1];
    im.g = bpps[f][2];
    im.b = bpps[f][3];
    im.pitch = im.w * im.bpp + pad;
    im.p = g_px;
    for (i = 0; i < 2 * YEYE__CAM_NLM; i++) lm2[i] = 0.5f;
    /* the box's six landmarks from the input; the rest of the input fills the pixels */
    lm2[2 * 226] = rd_val(r, 1.5f);
    lm2[2 * 446] = rd_val(r, 1.5f);
    lm2[2 * 27 + 1] = rd_val(r, 1.5f);
    lm2[2 * 257 + 1] = rd_val(r, 1.5f);
    lm2[2 * 23 + 1] = rd_val(r, 1.5f);
    lm2[2 * 253 + 1] = rd_val(r, 1.5f);
    for (k = 0; k < (size_t)im.pitch * (size_t)im.h; k++) g_px[k] = r->n ? r->p[(r->i + k) % r->n] : 0;
    if (yeye__cam_strip(&im, lm2, g_gray, &g_cm, out, &b, &mean, &sd)) {
        if (b.left < 0 || b.top < 0 || b.right > im.w || b.bottom > im.h || b.right <= b.left || b.bottom <= b.top) abort();
        g_sink += out[0] + out[YEYE__CAM_STRIP - 1] + (unsigned)mean;
    }
}

static void t_decode(rd* r) {
    yeye__cam_rect rc;
    float sc;
    int i, W = 1 + (int)(rd_u16(r) % 4096), H = 1 + (int)(rd_u16(r) % 4096);
    for (i = 0; i < YEYE__CAM_DET_N; i++) g_net.det_score[i] = rd_u8(r) < 250 ? -5.0f : rd_val(r, 40.0f);
    for (i = 0; i < 16 * YEYE__CAM_DET_N; i++) g_net.det_box[i] = r->i < r->n ? rd_val(r, 200.0f) : 0.0f;
    if (yeye__cam_decode(&g_net, W, H, &rc, &sc)) g_sink += (unsigned)(sc * 100.0f);
}

static void t_geometry(rd* r) {
    yeye__cam_rect rc;
    yeye__cam_img im;
    float raw[3 * YEYE__CAM_NLM];
    static float out[3 * 16 * 16];
    int i, W = 1 + (int)(rd_u16(r) % 4096), H = 1 + (int)(rd_u16(r) % 4096), f;
    rc.cx = rd_val(r, 2.0f);
    rc.cy = rd_val(r, 2.0f);
    rc.w = rd_val(r, 2.0f);
    rc.h = rd_val(r, 2.0f);
    rc.rot = rd_val(r, 8.0f);
    for (i = 0; i < 3 * YEYE__CAM_NLM; i++) raw[i] = r->i < r->n ? rd_val(r, 300.0f) : 128.0f;
    yeye__cam_project(raw, &rc, g_lm);
    yeye__cam_lm_rect(g_lm, W, H, &rc);
    if (rd_u8(r) & 1) yeye__cam_smooth_reset(&g_sm);
    for (f = 0; f < 3; f++) {
        int64_t t = (int64_t)rd_u16(r) * 1000000 * (rd_u8(r) & 1 ? 1 : -1);
        yeye__cam_smooth_apply(&g_sm, g_lm, W, H, t);
    }
    im.p = g_px;
    im.w = 1 + (int)(rd_u8(r) % 40);
    im.h = 1 + (int)(rd_u8(r) % 40);
    im.bpp = 3;
    im.pitch = im.w * 3;
    im.r = 0; im.g = 1; im.b = 2;
    yeye__cam_warp(&im, rc.cx * im.w, rc.cy * im.h, rc.w * im.w, rc.h * im.h, rc.rot, 16, (int)(rd_u8(r) & 1), 1.0f / 255.0f,
                   0.0f, out);
    g_sink += (unsigned)(out[0] * 255.0f) + (unsigned)(g_lm[0] == g_lm[0]);
}

static void t_frame(rd* r) {
    yeye_frame f;
    f.pixels = rd_u8(r) ? g_px : NULL;
    f.w = (int)(int16_t)rd_u16(r);
    f.h = (int)(int16_t)rd_u16(r);
    f.pitch = (int)(int16_t)rd_u16(r);
    f.format = (int)(rd_u8(r) % 7) - 1;
    f.t_ns = (int64_t)rd_u16(r);
    if (yeye__cam_frame_check(&f, 1280, 720) == YEYE_OK) {
        int rr, gg, bb, bpp = yeye__cam_fmt(f.format, &rr, &gg, &bb);
        if (f.w < 1 || f.h < 1 || f.w > 1280 || f.h > 720 || !bpp || f.pitch < f.w * bpp || !f.pixels) abort();
    }
}

static void t_ridge(rd* r) {
    static float e[64 * 16], tx[64], ty[64], kernel[32], wr[64];
    static double w[64], psum[13], scratch[16 * 16 + 5 * 16];
    static int pt[64];
    int n = 1 + (int)(rd_u8(r) % 64), d = 1 + (int)(rd_u8(r) % 16), i;
    double x, y;
    for (i = 0; i < n * d; i++) e[i] = rd_val(r, 4.0f);
    for (i = 0; i < n; i++) {
        tx[i] = rd_val(r, 1.0f);
        ty[i] = rd_val(r, 1.0f);
        wr[i] = rd_val(r, 1.0f);
        pt[i] = (int)(rd_u8(r) % 13);
    }
    yeye__cam_row_weights(rd_u8(r) & 1 ? wr : NULL, pt, n, 13, psum, w);
    if (yeye__cam_ridge(e, tx, ty, w, n, d, (double)rd_val(r, 10.0f), 0.5, scratch, kernel) == 0) {
        for (i = 0; i < 2 * d; i++)
            if (!(kernel[i] == kernel[i])) abort();
        yeye__cam_predict(e, kernel, d, 0.5, &x, &y);
        g_sink += (unsigned)(x == x);
    }
}

static void t_resize(rd* r) {
    uint8_t a[YEYE__CAM_STRIP], q[160 * 48];
    int sw = 1 + (int)(rd_u16(r) % 2000), sh = 1 + (int)(rd_u16(r) % 300), cw = 1 + (int)(rd_u8(r) % 170),
        ch = 1 + (int)(rd_u8(r) % 60), rc;
    size_t k;
    uint8_t* src;
    if ((size_t)sw * (size_t)sh > sizeof g_px) sh = (int)(sizeof g_px / (size_t)sw);
    if (sh < 1) sh = 1;
    src = g_px;
    for (k = 0; k < (size_t)sw * (size_t)sh; k++) src[k] = r->n ? r->p[(r->i + k * 7) % r->n] : 0;
    yeye__cam_resize(src, sw, sh, a);
    rc = yeye__cam_clahe(src, cw, ch, q, &g_cm);
    if ((rc == 0) != (cw <= YEYE__CAM_CLAHE_MAXW && ch <= YEYE__CAM_CLAHE_MAXH)) abort();
    g_sink += a[0] + (rc == 0 ? q[0] : 0u);
}

static void run_one(const uint8_t* data, size_t size) {
    rd r;
    if (size < 1) return;
    r.p = data + 1;
    r.n = size - 1;
    r.i = 0;
    switch (data[0] % NT) {
    case 0: t_strip(&r); break;
    case 1: t_decode(&r); break;
    case 2: t_geometry(&r); break;
    case 3: t_frame(&r); break;
    case 4: t_ridge(&r); break;
    default: t_resize(&r); break;
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static int init;
    if (!init) { yeye__cam_anchors(g_net.anchors); yeye__cam_smooth_reset(&g_sm); init = 1; }
    run_one(data, size);
    return 0;
}

#if defined(YSP_FUZZ_SELF)
static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint64_t mix(void) {
    uint64_t z = (g_rng += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

/* Seeds: in-range inputs of each target's size; the mutations below turn
 * some bytes into anything. */
static size_t seed(int t, uint8_t* o, size_t cap, int variant) {
    size_t n = cap < 20000 ? cap : 20000, i;
    for (i = 0; i < n; i++) o[i] = (uint8_t)(i * 37 + (size_t)variant * 11);
    o[0] = (uint8_t)t;
    if (t == 0) {
        /* a 64 x 48 RGB frame, a box well inside */
        o[1] = 0; o[2] = 0; o[3] = 63; o[4] = 0; o[5] = 47; o[6] = 0;
        for (i = 0; i < 6; i++) {
            static const uint16_t v[6] = { 30000, 45000, 30000, 31000, 40000, 41000 };
            o[7 + 3 * i] = 10;
            o[8 + 3 * i] = (uint8_t)(v[i] & 255);
            o[9 + 3 * i] = (uint8_t)(v[i] >> 8);
        }
    }
    if (t == 1 && variant) o[5 + 600] = 255;  /* one score from the input's floats */
    return n;
}

int main(int argc, char** argv) {
    static uint8_t buf[1 << 15];
    static const char* const name[NT] = { "strip", "decode", "geometry", "frame", "ridge", "resize" };
    long long per = argc > 1 ? atoll(argv[1]) : 10000, it;
    int t, v;
    yeye__cam_anchors(g_net.anchors);
    yeye__cam_smooth_reset(&g_sm);
    if (argc > 2) g_rng = (uint64_t)strtoull(argv[2], NULL, 10);
    for (t = 0; t < NT; t++)
        for (v = 0; v < 4; v++) run_one(buf, seed(t, buf, sizeof buf, v));
    if (per == 0) {
        printf("eye_cam_fuzz: seeds ran (%d)\n", NT * 4);
        return 0;
    }
    for (t = 0; t < NT; t++) {
        for (it = 0; it < per; it++) {
            size_t n = seed(t, buf, sizeof buf, (int)(it & 3)), k, m;
            if (it & 1) {
                /* random bytes over the whole input */
                n = 1 + (size_t)(mix() % (sizeof buf - 1));
                for (k = 1; k < n; k++) buf[k] = (uint8_t)mix();
            } else {
                m = 1 + (size_t)(mix() % 64);
                for (k = 0; k < m; k++) buf[1 + mix() % (n - 1)] = (uint8_t)mix();
            }
            buf[0] = (uint8_t)t;
            run_one(buf, n);
        }
        printf("eye_cam_fuzz: %-9s %lld inputs\n", name[t], per);
    }
    return 0;
}
#endif
