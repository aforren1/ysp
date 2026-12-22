/* eye_cam_test.c - ysp/eye.h's webcam backend (YEYE_BACKEND_WEBCAM).
 *
 *   eye_cam_test unit
 *       the ridge on synthetic data and the strip's invariants (no files)
 *   eye_cam_test fixtures [DIR]
 *       the strip, bit for bit, against saccade.js's preprocessing fixtures
 *       (OpenCV's output) and the ridge against its numpy case; DIR, else
 *       $YSP_EYE_CAM_DATA, else the build's third_party/eye_cam/testdata
 *       (tools/vendor_eye_cam.py --write --test-data); exits 77 without it
 *   eye_cam_test node [DIR]
 *       the strip against saccade.js's crop.ts itself on random inputs
 *       (tests/eye/cam_crop_diff.mjs; Node 22.6 or later); 77 without node
 *       or the data
 *   eye_cam_test ort [DIR [THREADS [REPS]]]
 *       ONNX Runtime and the models: the embedding against Python
 *       onnxruntime's, the landmarks, strips and embeddings of the face
 *       clips against MediaPipe's (tests/eye/cam_reference.py writes the
 *       references), each stage's time per frame, the bundle against the
 *       folder, and the published and float16 embeddings against the
 *       folder's float16-storage one. The library: the
 *       build's YEYE_CAM_ORT, else $YSP_ONNXRUNTIME_PATH, else the system's;
 *       the models: $YSP_EYE_CAM_MODELS, else the build's. 77 without them,
 *       the clips or the references
 *   eye_cam_test api [DIR [THREADS]]
 *       the backend through the public API (THREADS 2 by default): feeds
 *       the clip in real time, from an opener pinned to one CPU; stalls,
 *       calibrates across a stall, validates, discards, stops; the stats,
 *       the records, the pools' CPU time, a feeder across a close (about
 *       50 s); 77 without the runtime, the models or the clip
 *   eye_cam_test
 *       unit, then fixtures, node, ort and api when their inputs are there
 *
 * Build (repository root):
 *     gcc -std=c99 -O2 -Iinclude tests/adapt/eye_cam_test.c -o eye_cam_test -lm -ldl -lpthread
 */
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#define YEYE__CAM_DEVNULL "NUL"
#else
#include <sys/stat.h>
#include <unistd.h>
#define YEYE__CAM_DEVNULL "/dev/null"
#endif

#if !defined(YEYE_CAM_DATA)
#define YEYE_CAM_DATA "third_party/eye_cam/testdata"
#endif
#if !defined(YEYE_CAM_SCRIPTS)
#define YEYE_CAM_SCRIPTS "tests/eye"
#endif

static int g_fail = 0, g_checks = 0;

#if !defined(_WIN32)
static int write_file(const char* path, const char* text) {
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    fputs(text, f);
    fclose(f);
    return 1;
}
#endif

#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t g_rng = 12345u;
static uint32_t rnd32(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}
static double rndu(void) { return (rnd32() >> 8) / 16777216.0; }
static double rndn(void) {
    double u = rndu() + 1e-12, v = rndu();
    return sqrt(-2.0 * log(u)) * cos(6.283185307179586 * v);
}

/* ------------------------------------------------------------------ files */

static uint8_t* read_file(const char* path, size_t* n) {
    FILE* f = fopen(path, "rb");
    uint8_t* p;
    long k;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (k = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    p = (uint8_t*)malloc((size_t)k + 1);
    if (p && fread(p, 1, (size_t)k, f) != (size_t)k) { free(p); p = NULL; }
    fclose(f);
    if (p) { p[k] = 0; if (n) *n = (size_t)k; }
    return p;
}

/* P5 or P6 with maxval 255, as tools/vendor_eye_cam.py writes them. */
static uint8_t* read_pnm(const char* dir, const char* name, int* w, int* h, int* ch) {
    char path[1024];
    size_t n = 0, need;
    uint8_t *f, *out;
    int mv, used = 0;
    char magic[3];
    snprintf(path, sizeof path, "%s/preproc/%s", dir, name);
    f = read_file(path, &n);
    if (!f) { printf("missing %s\n", path); return NULL; }
    if (sscanf((const char*)f, "%2s %d %d %d%n", magic, w, h, &mv, &used) != 4 || mv != 255 ||
        (strcmp(magic, "P5") != 0 && strcmp(magic, "P6") != 0)) {
        free(f);
        return NULL;
    }
    *ch = magic[1] == '5' ? 1 : 3;
    used++;
    need = (size_t)*w * (size_t)*h * (size_t)*ch;
    if ((size_t)used + need > n) { free(f); return NULL; }
    out = (uint8_t*)malloc(need);
    memcpy(out, f + used, need);
    free(f);
    return out;
}

static int same(const uint8_t* a, const uint8_t* b, size_t n, const char* what) {
    size_t i, bad = 0, first = 0;
    for (i = 0; i < n; i++)
        if (a[i] != b[i]) { if (!bad) first = i; bad++; }
    if (bad) printf("  %s: %zu of %zu differ (first at %zu: %d vs %d)\n", what, bad, n, first, a[first], b[first]);
    return bad == 0;
}

/* ------------------------------------------------------------------ unit */

/* A dense weighted ridge by Gauss-Jordan on the normal equations, written
 * apart from the port, to check it on systems it has not seen. */
static void ridge_ref(const float* e, const float* tx, const float* ty, const double* w, int n, int d, double lambda,
                      double* k) {
    double* a = (double*)calloc((size_t)d * (size_t)(d + 2), sizeof(double));
    int r, i, j, c;
    for (r = 0; r < n; r++) {
        double ww = w[r] + 1e-7;
        for (i = 0; i < d; i++) {
            for (j = 0; j < d; j++) a[i * (d + 2) + j] += ww * e[r * d + i] * e[r * d + j];
            a[i * (d + 2) + d] += ww * e[r * d + i] * (tx[r] - 0.5);
            a[i * (d + 2) + d + 1] += ww * e[r * d + i] * (ty[r] - 0.5);
        }
    }
    for (i = 0; i < d; i++) a[i * (d + 2) + i] += lambda;
    for (c = 0; c < d; c++) {
        int p = c;
        for (r = c + 1; r < d; r++) if (fabs(a[r * (d + 2) + c]) > fabs(a[p * (d + 2) + c])) p = r;
        for (j = 0; j < d + 2; j++) { double t = a[c * (d + 2) + j]; a[c * (d + 2) + j] = a[p * (d + 2) + j]; a[p * (d + 2) + j] = t; }
        for (r = 0; r < d; r++) {
            double f;
            if (r == c) continue;
            f = a[r * (d + 2) + c] / a[c * (d + 2) + c];
            for (j = c; j < d + 2; j++) a[r * (d + 2) + j] -= f * a[c * (d + 2) + j];
        }
    }
    for (i = 0; i < d; i++) {
        k[2 * i] = a[i * (d + 2) + d] / a[i * (d + 2) + i];
        k[2 * i + 1] = a[i * (d + 2) + d + 1] / a[i * (d + 2) + i];
    }
    free(a);
}

static void unit_ridge(void) {
    enum { D = 24, N = 300 };
    static float e[N * D], tx[N], ty[N], kernel[2 * D];
    static double w[N], truth[2 * D], ref[2 * D], scratch[D * D + 5 * D], psum[13];
    static int point[N];
    float wr[N];
    double maxd, px, py;
    int i, r;
    /* noiseless targets, a tiny lambda: the fit gives the kernel back */
    for (i = 0; i < 2 * D; i++) truth[i] = rndn() * 0.05;
    for (r = 0; r < N; r++) {
        double sx = 0.0, sy = 0.0;
        for (i = 0; i < D; i++) {
            e[r * D + i] = (float)rndn();
            sx += e[r * D + i] * truth[2 * i];
            sy += e[r * D + i] * truth[2 * i + 1];
        }
        tx[r] = (float)(sx + 0.5);
        ty[r] = (float)(sy + 0.5);
        w[r] = 1.0;
    }
    CHECK(yeye__cam_ridge(e, tx, ty, w, N, D, 1e-9, 0.5, scratch, kernel) == 0);
    maxd = 0.0;
    for (i = 0; i < 2 * D; i++) maxd = fmax(maxd, fabs(kernel[i] - truth[i]));
    CHECK(maxd < 1e-5);
    yeye__cam_predict(e, kernel, D, 0.5, &px, &py);
    CHECK(fabs(px - tx[0]) < 1e-4 && fabs(py - ty[0]) < 1e-4);

    /* weighted and shrunk: the same as the normal equations solved apart */
    for (r = 0; r < N; r++) {
        w[r] = rndu() * 3.0;
        tx[r] += (float)(rndn() * 0.02);
    }
    w[7] = 0.0;
    CHECK(yeye__cam_ridge(e, tx, ty, w, N, D, 3.0, 0.5, scratch, kernel) == 0);
    ridge_ref(e, tx, ty, w, N, D, 3.0, ref);
    maxd = 0.0;
    for (i = 0; i < 2 * D; i++) maxd = fmax(maxd, fabs(kernel[i] - ref[i]) / (fabs(ref[i]) + 1e-3));
    CHECK(maxd < 1e-5);

    /* lambda moves the kernel toward 0 */
    {
        double n1 = 0.0, n2 = 0.0;
        static float k2[2 * D];
        CHECK(yeye__cam_ridge(e, tx, ty, w, N, D, 300.0, 0.5, scratch, k2) == 0);
        for (i = 0; i < 2 * D; i++) { n1 += kernel[i] * kernel[i]; n2 += k2[i] * k2[i]; }
        CHECK(n2 < n1);
    }

    /* fewer rows than dimensions: lambda 0 is singular, refused; lambda > 0 solves */
    CHECK(yeye__cam_ridge(e, tx, ty, w, 5, D, 0.0, 0.5, scratch, kernel) == -1);
    CHECK(yeye__cam_ridge(e, tx, ty, w, 5, D, 1.0, 0.5, scratch, kernel) == 0);
    /* a NaN in an embedding never reaches the kernel (Cholesky refuses it) */
    e[3] = NAN;
    CHECK(yeye__cam_ridge(e, tx, ty, w, N, D, 3.0, 0.5, scratch, kernel) == -1);
    e[3] = 0.0f;
    /* nor does a NaN target, which only the right-hand side sees */
    tx[9] = NAN;
    CHECK(yeye__cam_ridge(e, tx, ty, w, N, D, 3.0, 0.5, scratch, kernel) == -1);
    tx[9] = 0.5f;

    /* row weights: means 1; a point whose weights are all 0 weighs its rows 1 */
    for (r = 0; r < 26; r++) { point[r] = r / 2; wr[r] = (float)(0.1 + 0.05 * r); }
    wr[4] = wr[5] = 0.0f;
    yeye__cam_row_weights(wr, point, 26, 13, psum, w);
    {
        double mean = 0.0, scale;
        for (r = 0; r < 26; r++) mean += w[r];
        CHECK(fabs(mean / 26 - 1.0) < 1e-12);
        scale = w[0] / wr[0];
        CHECK(fabs(w[4] - scale) < 1e-12 && fabs(w[5] - scale) < 1e-12);
        CHECK(fabs(w[9] / w[8] - (double)wr[9] / wr[8]) < 1e-12);
    }
    yeye__cam_row_weights(NULL, point, 26, 13, psum, w);
    for (r = 0; r < 26; r++) CHECK(w[r] == 1.0);
}

static void unit_round(void) {
    CHECK(yeye__cam_round(0.5) == 0 && yeye__cam_round(1.5) == 2 && yeye__cam_round(2.5) == 2);
    CHECK(yeye__cam_round(-0.5) == 0 && yeye__cam_round(-1.5) == -2 && yeye__cam_round(-2.5) == -2);
    CHECK(yeye__cam_round(2.4999) == 2 && yeye__cam_round(2.5001) == 3);
    CHECK(yeye__cam_sat8(-3.0) == 0 && yeye__cam_sat8(255.5) == 255 && yeye__cam_sat8(254.5) == 254);
}

static yeye__cam_img img_of(const uint8_t* p, int w, int h, int pitch, int bpp, int r, int g, int b) {
    yeye__cam_img im;
    im.p = p; im.w = w; im.h = h; im.pitch = pitch; im.bpp = bpp; im.r = r; im.g = g; im.b = b;
    return im;
}

static int strip_rgb(const uint8_t* p, int w, int h, int pitch, const float* lm, uint8_t* gray, yeye__cam_clahe_mem* cm,
                     uint8_t* out, yeye__cam_box* b, float* mean, float* sd) {
    yeye__cam_img im = img_of(p, w, h, pitch, 3, 0, 1, 2);
    return yeye__cam_strip(&im, lm, gray, cm, out, b, mean, sd);
}

static void lm_box(float* lm, float l, float r, float t, float b) {
    int i;
    for (i = 0; i < 2 * YEYE__CAM_NLM; i++) lm[i] = 0.5f;
    lm[2 * 226] = l;
    lm[2 * 446] = r;
    lm[2 * 27 + 1] = t;
    lm[2 * 257 + 1] = t + 0.01f;
    lm[2 * 23 + 1] = b - 0.01f;
    lm[2 * 253 + 1] = b;
}

static void unit_strip(void) {
    static float lm[2 * YEYE__CAM_NLM];
    static uint8_t rgb[64 * 48 * 3], gray[64 * 48], out[YEYE__CAM_STRIP], flat[YEYE__CAM_STRIP];
    static yeye__cam_clahe_mem cm;
    yeye__cam_box b;
    float mean, sd;
    int i;
    /* the box: 0.01 of padding, truncated, clamped */
    lm_box(lm, 0.25f, 0.75f, 0.25f, 0.5f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 1);
    CHECK(b.left == 15 && b.right == 48 && b.top == 11 && b.bottom == 24);
    lm_box(lm, -0.5f, 0.2f, -0.3f, 0.1f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 1 && b.left == 0 && b.top == 0);
    lm_box(lm, 0.5f, 1.5f, 0.6f, 1.4f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 1 && b.right == 64 && b.bottom == 48);
    lm_box(lm, 0.6f, 0.4f, 0.25f, 0.5f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 0);
    lm_box(lm, 1.2f, 1.5f, 0.25f, 0.5f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 0);
    lm_box(lm, NAN, 0.5f, 0.25f, 0.5f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 0);
    lm_box(lm, 0.1f, 1e30f, 0.25f, 0.5f);
    CHECK(yeye__cam_bbox(lm, 64, 48, &b) == 0);
    /* a flat gray frame gives a flat strip, its level and no spread */
    for (i = 0; i < 64 * 48 * 3; i++) rgb[i] = 100;
    lm_box(lm, 0.25f, 0.75f, 0.25f, 0.5f);
    CHECK(strip_rgb(rgb, 64, 48, 64 * 3, lm, gray, &cm, out, &b, &mean, &sd) == 1);
    CHECK(mean == 100.0f && sd == 0.0f);
    memset(flat, out[0], sizeof flat);
    CHECK(memcmp(out, flat, sizeof flat) == 0);
    /* the pitch is honored: a frame with 8 bytes of padding per row */
    {
        static uint8_t padded[48 * (64 * 3 + 8)], out2[YEYE__CAM_STRIP];
        int y;
        for (i = 0; i < 64 * 48 * 3; i++) rgb[i] = (uint8_t)(rnd32() >> 24);
        memset(padded, 0xEE, sizeof padded);
        for (y = 0; y < 48; y++) memcpy(padded + y * (64 * 3 + 8), rgb + y * 64 * 3, 64 * 3);
        CHECK(strip_rgb(rgb, 64, 48, 64 * 3, lm, gray, &cm, out, &b, NULL, NULL) == 1);
        CHECK(strip_rgb(padded, 64, 48, 64 * 3 + 8, lm, gray, &cm, out2, &b, NULL, NULL) == 1);
        CHECK(memcmp(out, out2, sizeof out) == 0);
    }
    /* BGRA gives what RGB gives */
    {
        static uint8_t bgra[64 * 48 * 4], out2[YEYE__CAM_STRIP];
        yeye__cam_img im = img_of(bgra, 64, 48, 64 * 4, 4, 2, 1, 0);
        for (i = 0; i < 64 * 48; i++) {
            bgra[4 * i] = rgb[3 * i + 2]; bgra[4 * i + 1] = rgb[3 * i + 1]; bgra[4 * i + 2] = rgb[3 * i]; bgra[4 * i + 3] = 7;
        }
        CHECK(strip_rgb(rgb, 64, 48, 64 * 3, lm, gray, &cm, out, &b, NULL, NULL) == 1);
        CHECK(yeye__cam_strip(&im, lm, gray, &cm, out2, &b, NULL, NULL) == 1);
        CHECK(memcmp(out, out2, sizeof out) == 0);
    }
    /* CLAHE refuses sizes past its scratch */
    CHECK(yeye__cam_clahe(out, 161, 1, flat, &cm) == -1 && yeye__cam_clahe(out, 1, 49, flat, &cm) == -1);
    CHECK(yeye__cam_clahe(out, 0, 1, flat, &cm) == -1);
    CHECK(yeye__cam_clahe(out, 1, 1, flat, &cm) == 0);
}

/* ------------------------------------------------------------- fixtures */

/* The numbers after "key": in cases.json, which tools/vendor_eye_cam.py
 * pins by hash: enough of JSON for that one file. */
static const char* json_key(const char* s, const char* key) {
    char k[64];
    const char* p;
    snprintf(k, sizeof k, "\"%s\":", key);
    p = strstr(s, k);
    return p ? p + strlen(k) : NULL;
}

static int json_int(const char* s, const char* key) {
    const char* p = json_key(s, key);
    return p ? (int)strtol(p, NULL, 10) : -1;
}

static int fixture_strip(const char* dir) {
    static const char* const resize[] = { "odd_small", "upscale", "identity", "downscale", "wide_flat", "tiny" };
    static const char* const cl[] = { "clahe_37x151", "clahe_40x144", "clahe_13x29" };
    static yeye__cam_clahe_mem cm;
    uint8_t r[YEYE__CAM_STRIP], q[YEYE__CAM_STRIP];
    int i, w, h, ch, w2, h2, ch2;
    for (i = 0; i < 6; i++) {
        char name[64];
        uint8_t *src, *want;
        snprintf(name, sizeof name, "%s_src.pgm", resize[i]);
        if (!(src = read_pnm(dir, name, &w, &h, &ch))) return -1;
        yeye__cam_resize(src, w, h, r);
        snprintf(name, sizeof name, "%s_resized.pgm", resize[i]);
        want = read_pnm(dir, name, &w2, &h2, &ch2);
        CHECK(want && w2 == 144 && h2 == 36 && same(r, want, sizeof r, name));
        free(want);
        CHECK(yeye__cam_clahe(r, 144, 36, q, &cm) == 0);
        snprintf(name, sizeof name, "%s_clahe.pgm", resize[i]);
        want = read_pnm(dir, name, &w2, &h2, &ch2);
        CHECK(want && w2 == 144 && h2 == 36 && same(q, want, sizeof q, name));
        free(want);
        free(src);
    }
    for (i = 0; i < 3; i++) {
        char name[64];
        uint8_t *src, *want, *out;
        snprintf(name, sizeof name, "%s_src.pgm", cl[i]);
        if (!(src = read_pnm(dir, name, &w, &h, &ch))) return -1;
        out = (uint8_t*)malloc((size_t)w * h);
        CHECK(yeye__cam_clahe(src, w, h, out, &cm) == 0);
        snprintf(name, sizeof name, "%s_out.pgm", cl[i]);
        want = read_pnm(dir, name, &w2, &h2, &ch2);
        CHECK(want && w2 == w && h2 == h && same(out, want, (size_t)w * h, name));
        free(want);
        free(out);
        free(src);
    }
    /* the whole pipeline on a frame and its landmarks */
    {
        char path[1024];
        char* js;
        const char* p;
        static float lm[2 * YEYE__CAM_NLM];
        uint8_t *frame, *want, *gray;
        yeye__cam_box b;
        int k;
        snprintf(path, sizeof path, "%s/preproc/cases.json", dir);
        if (!(js = (char*)read_file(path, NULL))) return -1;
        p = json_key(js, "landmarks");
        CHECK(p != NULL);
        for (k = 0; p && k < YEYE__CAM_NLM; k++) {
            char* end;
            p = strchr(p, '[');
            if (k == 0) p = strchr(p + 1, '[');
            if (!p) break;
            lm[2 * k] = (float)strtod(p + 1, &end);
            lm[2 * k + 1] = (float)strtod(end + 1, &end);
            p = end;
        }
        CHECK(k == YEYE__CAM_NLM);
        frame = read_pnm(dir, "pipe_frame.ppm", &w, &h, &ch);
        CHECK(frame && ch == 3 && w == json_int(js, "W") && h == json_int(js, "H"));
        if (frame) {
            gray = (uint8_t*)malloc((size_t)w * h);
            CHECK(strip_rgb(frame, w, h, w * 3, lm, gray, &cm, q, &b, NULL, NULL) == 1);
            CHECK(b.left == json_int(js, "left") && b.top == json_int(js, "top"));
            CHECK(b.right == json_int(js, "right") && b.bottom == json_int(js, "bottom"));
            want = read_pnm(dir, "pipe_crop_gray.pgm", &w2, &h2, &ch2);
            CHECK(want && w2 == b.right - b.left && h2 == b.bottom - b.top &&
                  same(gray, want, (size_t)w2 * h2, "pipe_crop_gray"));
            free(want);
            want = read_pnm(dir, "pipe_clahe.pgm", &w2, &h2, &ch2);
            CHECK(want && same(q, want, sizeof q, "pipe_clahe"));
            free(want);
            free(gray);
            free(frame);
        }
        free(js);
    }
    return 0;
}

/* ridge_case.txt: "key n v1 ... vn" lines, from saccade.js's numpy case. */
static double* txt_values(const char* s, const char* key, int* n) {
    char k[64];
    const char* p;
    char* end;
    double* v;
    int i;
    snprintf(k, sizeof k, "\n%s ", key);
    p = strstr(s, k);
    if (!p && strncmp(s, k + 1, strlen(k + 1)) == 0) p = s - 1;
    if (!p) return NULL;
    p += strlen(k);
    *n = (int)strtol(p, &end, 10);
    v = (double*)malloc(sizeof(double) * (size_t)(*n > 0 ? *n : 1));
    for (i = 0; i < *n; i++) v[i] = strtod(end, &end);
    return v;
}

static int fixture_ridge(const char* dir) {
    char path[1024];
    char* s;
    double *lam, *emb, *coords, *wts, *kern, *probes, *pred;
    int nl, ne, nc, nw, nk, np, npr, d, n, i;
    snprintf(path, sizeof path, "%s/preproc/ridge_case.txt", dir);
    if (!(s = (char*)read_file(path, NULL))) return -1;
    lam = txt_values(s, "lambda", &nl);
    emb = txt_values(s, "embeddings", &ne);
    coords = txt_values(s, "coords", &nc);
    wts = txt_values(s, "weights", &nw);
    kern = txt_values(s, "kernel", &nk);
    probes = txt_values(s, "probes", &np);
    pred = txt_values(s, "predictions", &npr);
    CHECK(lam && emb && coords && wts && kern && probes && pred);
    if (lam && emb && coords && wts && kern && probes && pred) {
        float *e, *tx, *ty, *k;
        double *w, *scratch, maxd = 0.0, maxp = 0.0;
        n = nw;
        d = nk / 2;
        CHECK(ne == n * d && nc == 2 * n && np % d == 0 && npr == 2 * (np / d));
        e = (float*)malloc(sizeof(float) * (size_t)ne);
        tx = (float*)malloc(sizeof(float) * (size_t)n);
        ty = (float*)malloc(sizeof(float) * (size_t)n);
        k = (float*)malloc(sizeof(float) * (size_t)nk);
        w = (double*)malloc(sizeof(double) * (size_t)n);
        scratch = (double*)malloc(sizeof(double) * (size_t)(d * d + 5 * d));
        for (i = 0; i < ne; i++) e[i] = (float)emb[i];
        for (i = 0; i < n; i++) { tx[i] = (float)coords[2 * i]; ty[i] = (float)coords[2 * i + 1]; w[i] = wts[i]; }
        CHECK(yeye__cam_ridge(e, tx, ty, w, n, d, lam[0], 0.5, scratch, k) == 0);
        for (i = 0; i < nk; i++) maxd = fmax(maxd, fabs(k[i] - kern[i]));
        for (i = 0; i < np / d; i++) {
            float pe[1024];
            double px, py;
            int j;
            for (j = 0; j < d && j < 1024; j++) pe[j] = (float)probes[i * d + j];
            yeye__cam_predict(pe, k, d, 0.5, &px, &py);
            maxp = fmax(maxp, fmax(fabs(px - pred[2 * i]), fabs(py - pred[2 * i + 1])));
        }
        printf("  ridge vs numpy: kernel max |diff| %.3g, prediction max |diff| %.3g (n %d, d %d)\n", maxd, maxp, n, d);
        CHECK(maxd < 1e-5 && maxp < 1e-5);
        free(e); free(tx); free(ty); free(k); free(w); free(scratch);
    }
    free(lam); free(emb); free(coords); free(wts); free(kern); free(probes); free(pred);
    free(s);
    return 0;
}

static const char* data_dir(int argc, char** argv) {
    const char* d = argc >= 3 ? argv[2] : getenv("YSP_EYE_CAM_DATA");
    return d && *d ? d : YEYE_CAM_DATA;
}

static int have_data(const char* dir) {
    char path[1024];
    FILE* f;
    snprintf(path, sizeof path, "%s/preproc/cases.json", dir);
    f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

/* ----------------------------------------------------------------- node */

static int read_u32(const uint8_t** p, const uint8_t* end, uint32_t* v) {
    if (end - *p < 4) return 0;
    *v = (uint32_t)(*p)[0] | (uint32_t)(*p)[1] << 8 | (uint32_t)(*p)[2] << 16 | (uint32_t)(*p)[3] << 24;
    *p += 4;
    return 1;
}

static int node_diff(const char* dir) {
    char cmd[4096], bin[1100], work[1024];
    const char* tmp = getenv("TMPDIR");
    uint8_t* buf;
    const uint8_t *p, *end;
    size_t n = 0;
    int cases = 0, bad = 0, crops = 0;
    static yeye__cam_clahe_mem cm;
    if (system("node --version > " YEYE__CAM_DEVNULL " 2>&1") != 0) { printf("node: not found, skipped\n"); return 77; }
    if (!tmp || !*tmp) tmp = "/tmp";
    snprintf(work, sizeof work, "%s/ysp_eye_cam_node_%d", tmp, (int)(rnd32() & 0xFFFF));
    snprintf(bin, sizeof bin, "%s/cases.bin", work);
    snprintf(cmd, sizeof cmd, "node \"%s/cam_crop_diff.mjs\" \"%s/saccadejs\" \"%s\" \"%s\" 600 7", YEYE_CAM_SCRIPTS, dir,
             work, bin);
    if (system(cmd) != 0) { printf("node: cam_crop_diff.mjs failed\n"); return 1; }
    buf = read_file(bin, &n);
    if (!buf) return 1;
    p = buf;
    end = buf + n;
    while (p < end) {
        uint32_t w, h;
        int kind = *p++;
        if (!read_u32(&p, end, &w) || !read_u32(&p, end, &h)) { bad++; break; }
        cases++;
        if (kind == 1) {
            uint8_t r[YEYE__CAM_STRIP], q[YEYE__CAM_STRIP];
            const uint8_t* src = p;
            p += (size_t)w * h;
            yeye__cam_resize(src, (int)w, (int)h, r);
            yeye__cam_clahe(r, 144, 36, q, &cm);
            if (!same(r, p, sizeof r, "resize") || !same(q, p + sizeof r, sizeof q, "clahe")) {
                printf("  case %d: resize %ux%u\n", cases, w, h);
                bad++;
            }
            p += 2 * sizeof r;
        } else if (kind == 2) {
            uint8_t q[160 * 48];
            yeye__cam_clahe(p, (int)w, (int)h, q, &cm);
            if (!same(q, p + (size_t)w * h, (size_t)w * h, "clahe")) { printf("  case %d: clahe %ux%u\n", cases, w, h); bad++; }
            p += 2 * (size_t)w * h;
        } else if (kind == 3) {
            const uint8_t* rgb = p;
            static float lm[2 * YEYE__CAM_NLM];
            uint8_t q[YEYE__CAM_STRIP], *gray = (uint8_t*)malloc((size_t)w * h);
            yeye__cam_box b;
            float mean = 0, sd = 0;
            int ok, got;
            p += (size_t)w * h * 3;
            memcpy(lm, p, sizeof lm);  /* little endian, as this test's hosts are */
            p += sizeof lm;
            ok = *p++;
            got = strip_rgb(rgb, (int)w, (int)h, (int)w * 3, lm, gray, &cm, q, &b, &mean, &sd);
            if (got != ok) { printf("  case %d: crop %d, crop.ts %d\n", cases, got, ok); bad++; }
            if (ok) {
                int32_t bx[4];
                double m2[2];
                crops++;
                memcpy(bx, p, 16);
                memcpy(m2, p + 16, 16);
                if (got && (b.left != bx[0] || b.top != bx[1] || b.right != bx[2] || b.bottom != bx[3] ||
                            fabs(mean - m2[0]) > 1e-4 || fabs(sd - m2[1]) > 1e-3 || !same(q, p + 32, sizeof q, "strip"))) {
                    printf("  case %d: pipeline %ux%u\n", cases, w, h);
                    bad++;
                }
                p += 32 + sizeof q;
            }
            free(gray);
        } else {
            bad++;
            break;
        }
    }
    free(buf);
    remove(bin);
    snprintf(cmd, sizeof cmd, "%s/crop.ts", work); remove(cmd);
    snprintf(cmd, sizeof cmd, "%s/types.ts", work); remove(cmd);
#if defined(_WIN32)
    _rmdir(work);
#else
    rmdir(work);
#endif
    printf("node: %d cases (%d with a strip), %d differ from crop.ts\n", cases, crops, bad);
    CHECK(bad == 0 && cases == 600);
    return 0;
}

/* ------------------------------------------------------------------ ort */

#if !defined(YEYE_CAM_MODELS)
#define YEYE_CAM_MODELS "third_party/eye_cam/models"
#endif
#if !defined(YEYE_CAM_ORT)
#define YEYE_CAM_ORT ""
#endif

static const char* models_dir(void) {
    const char* m = getenv("YSP_EYE_CAM_MODELS");
    return m && *m ? m : YEYE_CAM_MODELS;
}

static const char* ort_path(void) {
    const char* p = getenv("YSP_ONNXRUNTIME_PATH");
    return p && *p ? p : YEYE_CAM_ORT;
}

static int file_exists(const char* path) {
    FILE* f = fopen(path, "rb");
    if (f) fclose(f);
    return f != NULL;
}

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

/* median, 95th percentile and max of n times, in ms */
static void times_line(const char* what, int64_t* t, int n) {
    if (n <= 0) { printf("    %-10s (did not run)\n", what); return; }
    qsort(t, (size_t)n, sizeof *t, cmp_i64);
    printf("    %-10s n %4d  median %6.2f ms  p95 %6.2f  max %6.2f\n", what, n, t[n / 2] / 1e6,
           t[(int)(0.95 * (n - 1))] / 1e6, t[n - 1] / 1e6);
}

static float* read_lm(const char* dir, const char* clip, const char* mode, int n) {
    char path[1024];
    size_t sz = 0;
    uint8_t* b;
    snprintf(path, sizeof path, "%s/ref/%s_%s.lm", dir, clip, mode);
    b = read_file(path, &sz);
    if (b && sz != (size_t)n * (1 + 3 * YEYE__CAM_NLM) * sizeof(float)) { free(b); b = NULL; }
    return (float*)b;
}

static uint8_t* read_clip(const char* dir, const char* clip, int* w, int* h, int* n, int64_t* dt) {
    char path[1024];
    char* txt;
    uint8_t* rgb;
    size_t sz = 0;
    long long d = 0;
    snprintf(path, sizeof path, "%s/%s.txt", dir, clip);
    if (!(txt = (char*)read_file(path, NULL))) return NULL;
    if (sscanf(txt, "%d %d %d %lld", w, h, n, &d) != 4) { free(txt); return NULL; }
    free(txt);
    *dt = d;
    snprintf(path, sizeof path, "%s/%s.rgb", dir, clip);
    rgb = read_file(path, &sz);
    if (rgb && sz < (size_t)*w * *h * 3 * *n) { free(rgb); return NULL; }
    return rgb;
}

typedef struct cam_ctx {
    yeye__cam_net*      net;
    yeye__cam_track     tr;
    yeye__cam_clahe_mem cm;
    yeye__cam_out       out;
    char                err[512];
} cam_ctx;

static void lm_xy(const float* lm3, float* lm2) {
    int k;
    for (k = 0; k < YEYE__CAM_NLM; k++) { lm2[2 * k] = lm3[3 * k]; lm2[2 * k + 1] = lm3[3 * k + 1]; }
}

static double dist_px(const float* a, const float* b, int k, int w, int h) {
    double dx = ((double)a[3 * k] - b[3 * k]) * w, dy = ((double)a[3 * k + 1] - b[3 * k + 1]) * h;
    return sqrt(dx * dx + dy * dy);
}

static double emb_rel(const float* a, const float* b) {
    double num = 0.0, den = 0.0;
    int i;
    for (i = 0; i < 128; i++) { num += ((double)a[i] - b[i]) * ((double)a[i] - b[i]); den += (double)b[i] * b[i]; }
    return sqrt(num / (den > 0.0 ? den : 1.0));
}

/* One clip through the pipeline, compared with MediaPipe's landmarks in the
 * same mode and with legacy FaceMesh's, and the strips and embeddings their
 * landmarks give. */
static void ort_clip(cam_ctx* c, const char* dir, const char* clip, int stream, int reps) {
    static const int boxlm[6] = { 226, 446, 27, 257, 23, 253 };
    int w, h, n, i, k, r, faces = 0, nt[YEYE__CAM_T_N], both = 0, refs = 0;
    int64_t dt, *ts[YEYE__CAM_T_N];
    uint8_t* rgb = read_clip(dir, clip, &w, &h, &n, &dt);
    float *ref, *leg;
    double lm_sum = 0.0, lm_max = 0.0, bx_sum = 0.0, bx_max = 0.0, edge_max = 0.0, strip_mad = 0.0, emb_max = 0.0, emb_sum = 0.0;
    double leg_emb_sum = 0.0, leg_emb_max = 0.0, leg_bx_sum = 0.0;
    long lm_n = 0, bx_n = 0;
    uint8_t* gray;
    static const char* const names[YEYE__CAM_T_N] = { "detector", "landmarks", "strip", "embedding" };
    if (!rgb) { printf("  %s: no frames, skipped\n", clip); return; }
    ref = read_lm(dir, clip, stream ? "video" : "image", n);
    leg = read_lm(dir, clip, "legacy", n);
    gray = (uint8_t*)malloc((size_t)w * h);
    for (k = 0; k < YEYE__CAM_T_N; k++) { ts[k] = (int64_t*)malloc(sizeof(int64_t) * (size_t)(n * reps)); nt[k] = 0; }
    memset(&c->tr, 0, sizeof c->tr);
    yeye__cam_smooth_reset(&c->tr.sm);
    for (r = 0; r < reps; r++) {
        for (i = 0; i < n; i++) {
            yeye__cam_img im = img_of(rgb + (size_t)i * w * h * 3, w, h, w * 3, 3, 0, 1, 2);
            int rc = yeye__cam_frame(c->net, &c->tr, &im, (int64_t)(r * n + i) * dt, stream, gray, &c->cm, &c->out, c->err,
                                     sizeof c->err);
            if (rc < 0) { printf("  %s\n", c->err); CHECK(rc == 0); break; }
            for (k = 0; k < YEYE__CAM_T_N; k++) if (c->out.t_stage[k] >= 0) ts[k][nt[k]++] = c->out.t_stage[k];
            if (r > 0) continue;
            faces += c->out.face && c->out.strip_ok;
            if (ref && c->out.face && ref[(size_t)i * (1 + 3 * YEYE__CAM_NLM)] > 0.0f) {
                const float* m = ref + (size_t)i * (1 + 3 * YEYE__CAM_NLM) + 1;
                float lm2[2 * YEYE__CAM_NLM], e2[128], w2;
                uint8_t s2[YEYE__CAM_STRIP];
                yeye__cam_box b2;
                both++;
                for (k = 0; k < YEYE__CAM_NLM; k++) {
                    double d = dist_px(c->out.lm, m, k, w, h);
                    lm_sum += d; lm_n++;
                    if (d > lm_max) lm_max = d;
                }
                for (k = 0; k < 6; k++) {
                    double d = dist_px(c->out.lm, m, boxlm[k], w, h);
                    bx_sum += d; bx_n++;
                    if (d > bx_max) bx_max = d;
                }
                lm_xy(m, lm2);
                if (c->out.strip_ok && yeye__cam_strip(&im, lm2, gray, &c->cm, s2, &b2, NULL, NULL) &&
                    yeye__cam_embed(c->net, s2, e2, &w2, c->err, sizeof c->err) == 0) {
                    double mad = 0.0, er;
                    int ed = abs(b2.left - c->out.box.left);
                    if (abs(b2.right - c->out.box.right) > ed) ed = abs(b2.right - c->out.box.right);
                    if (abs(b2.top - c->out.box.top) > ed) ed = abs(b2.top - c->out.box.top);
                    if (abs(b2.bottom - c->out.box.bottom) > ed) ed = abs(b2.bottom - c->out.box.bottom);
                    if (ed > edge_max) edge_max = ed;
                    for (k = 0; k < YEYE__CAM_STRIP; k++) mad += abs((int)s2[k] - (int)c->out.strip[k]);
                    strip_mad += mad / YEYE__CAM_STRIP;
                    er = emb_rel(c->out.emb, e2);
                    emb_sum += er;
                    if (er > emb_max) emb_max = er;
                    refs++;
                }
            }
            if (leg && c->out.face && c->out.strip_ok && leg[(size_t)i * (1 + 3 * YEYE__CAM_NLM)] > 0.0f) {
                const float* m = leg + (size_t)i * (1 + 3 * YEYE__CAM_NLM) + 1;
                float lm2[2 * YEYE__CAM_NLM], e2[128], w2;
                uint8_t s2[YEYE__CAM_STRIP];
                yeye__cam_box b2;
                double er;
                for (k = 0; k < 6; k++) leg_bx_sum += dist_px(c->out.lm, m, boxlm[k], w, h) / 6.0;
                lm_xy(m, lm2);
                if (yeye__cam_strip(&im, lm2, gray, &c->cm, s2, &b2, NULL, NULL) &&
                    yeye__cam_embed(c->net, s2, e2, &w2, c->err, sizeof c->err) == 0) {
                    er = emb_rel(c->out.emb, e2);
                    leg_emb_sum += er;
                    if (er > leg_emb_max) leg_emb_max = er;
                }
            }
        }
    }
    printf("  %s %dx%d, %s mode, %d frames: a face and a strip in %d\n", clip, w, h, stream ? "video" : "image", n, faces);
    CHECK(faces == n);
    if (both) {
        printf("    vs MediaPipe %s: all landmarks mean %.2f px, max %.2f; the box's 6 mean %.2f px, max %.2f\n",
               stream ? "VIDEO" : "IMAGE", lm_sum / lm_n, lm_max, bx_sum / bx_n, bx_max);
        if (refs)
            printf("    strips from MediaPipe's landmarks: box edges differ by <= %.0f px, strip mean |diff| %.2f levels; "
                   "embedding |diff|/|e| mean %.4f, max %.4f\n", edge_max, strip_mad / refs, emb_sum / refs, emb_max);
        /* the bounds docs/eye.md states, about twice this machine's: a step
         * that differs from MediaPipe's moves landmarks by more */
        CHECK(both == n);
        CHECK(lm_sum / lm_n < (stream ? 0.03 : 0.01) && lm_max < (stream ? 0.3 : 0.05));
    } else {
        printf("    no MediaPipe reference (tests/eye/cam_reference.py), not compared\n");
    }
    if (leg && faces)
        printf("    vs legacy FaceMesh (the training pipeline): the box's 6 mean %.2f px; embedding |diff|/|e| mean %.4f, "
               "max %.4f\n", leg_bx_sum / faces, leg_emb_sum / faces, leg_emb_max);
    printf("    stage times, %d run%s of the clip:\n", reps, reps > 1 ? "s" : "");
    for (k = 0; k < YEYE__CAM_T_N; k++) times_line(names[k], ts[k], nt[k]);
    for (k = 0; k < YEYE__CAM_T_N; k++) free(ts[k]);
    free(gray);
    free(ref);
    free(leg);
    free(rgb);
}

/* The embedding of fixed strips against Python onnxruntime's (ref/emb.txt). */
static void ort_emb(cam_ctx* c, const char* dir) {
    char path[1024];
    char *txt, *p;
    int lines = 0;
    double worst = 0.0, worst_w = 0.0;
    snprintf(path, sizeof path, "%s/ref/emb.txt", dir);
    if (!(txt = (char*)read_file(path, NULL))) { printf("  no %s, embedding not compared\n", path); return; }
    for (p = txt; *p;) {
        char name[32];
        int used = 0, i, x, y;
        double wref, e[128];
        uint8_t st[YEYE__CAM_STRIP];
        float got[128], gw;
        if (sscanf(p, "%31s %lf%n", name, &wref, &used) != 2) break;
        p += used;
        for (i = 0; i < 128; i++) e[i] = strtod(p, &p);
        while (*p == '\n' || *p == '\r' || *p == ' ') p++;
        if (strcmp(name, "pipe_clahe") == 0) {
            int w2, h2, ch2;
            uint8_t* s2 = read_pnm(dir, "pipe_clahe.pgm", &w2, &h2, &ch2);
            if (!s2) break;
            memcpy(st, s2, sizeof st);
            free(s2);
        } else {
            int kk = name[7] - '0';
            for (y = 0; y < 36; y++)
                for (x = 0; x < 144; x++) st[y * 144 + x] = (uint8_t)((x * (kk + 3) + y * (2 * kk + 5) + 37 * kk) % 256);
        }
        CHECK(yeye__cam_embed(c->net, st, got, &gw, c->err, sizeof c->err) == 0);
        for (i = 0; i < 128; i++) if (fabs(got[i] - e[i]) > worst) worst = fabs(got[i] - e[i]);
        if (fabs(gw - wref) > worst_w) worst_w = fabs(gw - wref);
        lines++;
    }
    free(txt);
    printf("  embedding vs Python onnxruntime, %d strips: max |diff| %.3g, cal_weight max |diff| %.3g\n", lines, worst, worst_w);
    /* the same library on the same strips: docs/eye.md states this bound */
    CHECK(lines == 7 && worst < 1e-6 && worst_w < 1e-7);
}

/* The strips of the two clips (75 frames of face384, 25 of face768, each
 * with a face) through the models folder, with its cal_weight and
 * embedding per strip (129 floats). Returns the count. */
static int clip_strips(cam_ctx* c, const char* dir, uint8_t** strips_out, float** ref_out) {
    static const char* const clips[2] = { "face384", "face768" };
    uint8_t *strips = NULL, *gray;
    float* ref = NULL;
    int ns = 0, cap = 0, q, i;
    for (q = 0; q < 2; q++) {
        int w, h, n;
        int64_t dt;
        uint8_t* rgb = read_clip(dir, clips[q], &w, &h, &n, &dt);
        if (!rgb) continue;
        gray = (uint8_t*)malloc((size_t)w * h);
        memset(&c->tr, 0, sizeof c->tr);
        yeye__cam_smooth_reset(&c->tr.sm);
        for (i = 0; i < n; i++) {
            yeye__cam_img im = img_of(rgb + (size_t)i * w * h * 3, w, h, w * 3, 3, 0, 1, 2);
            if (yeye__cam_frame(c->net, &c->tr, &im, (int64_t)i * dt, 1, gray, &c->cm, &c->out, c->err, sizeof c->err) < 0) break;
            if (!c->out.face || !c->out.strip_ok) continue;
            if (ns == cap) {
                cap = cap ? 2 * cap : 128;
                strips = (uint8_t*)realloc(strips, (size_t)cap * YEYE__CAM_STRIP);
                ref = (float*)realloc(ref, sizeof(float) * 129 * (size_t)cap);
            }
            memcpy(strips + (size_t)ns * YEYE__CAM_STRIP, c->out.strip, YEYE__CAM_STRIP);
            ref[129 * ns] = c->out.cal_weight;
            memcpy(ref + 129 * ns + 1, c->out.emb, sizeof c->out.emb);
            ns++;
        }
        free(gray);
        free(rgb);
    }
    *strips_out = strips;
    *ref_out = ref;
    return ns;
}

/* Another copy of the embedding (a file of the test data) in place of the
 * folder's: ysp/eye.h names it by its hash, and its embeddings of the
 * clips' strips stay near the folder's. The folder holds the float16-storage
 * copy (v0.5.0, the vendor script's default). Against it: the published
 * float32 file (815 strips of the whole clip: 0.0013 max,
 * docs/eye_cam_models.md), and the float16-compute copy examples/web serves
 * to WebGPU (v0.4.1; against float32 0.0019 max). ONNX Runtime's CPU
 * provider runs float32 kernels between casts, so the drift is the weights'
 * rounding. A GPU that computes in float16 drifts more (0.013, docs/web.md);
 * that is not this check. Ends with the copy's session in nt->s_emb. */
static void ort_variant(cam_ctx* c, const char* dir, const char* file, const char* want, int threads, const uint8_t* strips,
                        const float* ref, int ns) {
    char path[1024], name[32];
    int i, k;
    double emax = 0.0, wmax = 0.0, rel_sum = 0.0, rel_max = 0.0;
    YEYE__ORT(&c->net->ort, yeye__ort_release_t, RELEASE_SESSION)(c->net->s_emb);
    c->net->s_emb = NULL;
    snprintf(path, sizeof path, "%s/%s", dir, file);
    if (yeye__ort_session(&c->net->ort, path, threads, &c->net->s_emb, c->net->sha[2], c->err, sizeof c->err) != YEYE_OK) {
        printf("  %s: %s\n", file, c->err);
        CHECK(0);
        return;
    }
    yeye__cam_model_name(c->net->sha[2], name, sizeof name);
    CHECK(strcmp(name, want) == 0);
    for (i = 0; i < ns; i++) {
        float e[128], wt;
        double num = 0.0, den = 0.0, r;
        CHECK(yeye__cam_embed(c->net, strips + (size_t)i * YEYE__CAM_STRIP, e, &wt, c->err, sizeof c->err) == 0);
        if (fabs(wt - ref[129 * i]) > wmax) wmax = fabs(wt - ref[129 * i]);
        for (k = 0; k < 128; k++) {
            double d = (double)e[k] - ref[129 * i + 1 + k];
            if (fabs(d) > emax) emax = fabs(d);
            num += d * d;
            den += (double)ref[129 * i + 1 + k] * ref[129 * i + 1 + k];
        }
        r = sqrt(num / (den > 0.0 ? den : 1.0));
        rel_sum += r;
        if (r > rel_max) rel_max = r;
    }
    printf("  %s (%s) vs the folder's, %d strips of the clips: max |diff| %.3g, |diff|/|e| mean %.4f max %.4f, "
           "cal_weight max |diff| %.3g\n", file, name, ns, emax, ns ? rel_sum / ns : 0.0, rel_max, wmax);
    /* about 3 times the largest of the two copies' drifts: float16 weights,
     * float32 compute */
    CHECK(ns > 0 && emax < 0.005 && rel_sum / ns < 0.002 && wmax < 0.001);
}

/* v0.5.0: the bundle of the test data (the default models in one file)
 * opens through yeye__cam_net_open, holds the folder's three models (their
 * hashes), and its sessions give the folder's embeddings bit for bit. */
static void ort_bundle(cam_ctx* c, const char* dir, int threads, const uint8_t* strips, int ns) {
    char path[1024];
    yeye__cam_net* nb = (yeye__cam_net*)calloc(1, sizeof *nb);
    int i, same = 0, rc;
    int64_t t0;
    nb->ort = c->net->ort;
    snprintf(path, sizeof path, "%s/eye_cam_models.zip", dir);
    t0 = yrt_now_ns();
    rc = yeye__cam_net_open(nb, path, threads, c->err, sizeof c->err);
    if (rc != YEYE_OK) printf("  bundle: %s\n", c->err);
    CHECK(rc == YEYE_OK);
    if (rc == YEYE_OK) {
        CHECK(memcmp(nb->sha, c->net->sha, sizeof nb->sha) == 0);
        for (i = 0; i < ns && i < 20; i++) {
            float e1[128], e2[128], w1, w2;
            CHECK(yeye__cam_embed(c->net, strips + (size_t)i * YEYE__CAM_STRIP, e1, &w1, c->err, sizeof c->err) == 0);
            CHECK(yeye__cam_embed(nb, strips + (size_t)i * YEYE__CAM_STRIP, e2, &w2, c->err, sizeof c->err) == 0);
            same += memcmp(e1, e2, sizeof e1) == 0 && memcmp(&w1, &w2, sizeof w1) == 0;
        }
        printf("  bundle %s: opened in %.0f ms, the folder's 3 hashes, %d of %d strips' embeddings equal bit for bit\n", path,
               (yrt_now_ns() - t0) / 1e6, same, i);
        CHECK(same == i && i == 20);
    }
    yeye__cam_net_close(nb);
    free(nb);
}

static int ort_mode(const char* dir, int threads, int reps) {
    char path[1024], lib[512], name[32];
    cam_ctx* c;
    int rc;
    snprintf(path, sizeof path, "%s/eye_embedding.onnx", models_dir());
    if (!file_exists(path)) { printf("ort: no models in %s, skipped\n", models_dir()); return 77; }
    /* without the clips and the references the run would check almost
     * nothing: a skip, not a pass */
    {
        static const char* const need[] = { "face384.txt", "face768.txt", "ref/emb.txt", "ref/face384_video.lm",
                                            "ref/face384_image.lm", "ref/face768_video.lm", "ref/face768_image.lm",
                                            "eye_embedding_fp16.onnx", "eye_embedding_fp32.onnx", "eye_cam_models.zip" };
        size_t q;
        for (q = 0; q < sizeof need / sizeof need[0]; q++) {
            snprintf(path, sizeof path, "%s/%s", dir, need[q]);
            if (!file_exists(path)) {
                printf("ort: no %s (tools/vendor_eye_cam.py --test-data, tests/eye/cam_reference.py), skipped\n", path);
                return 77;
            }
        }
    }
    c = (cam_ctx*)calloc(1, sizeof *c);
    c->net = (yeye__cam_net*)calloc(1, sizeof *c->net);
    rc = yeye__ort_load(&c->net->ort, NULL, ort_path(), lib, sizeof lib, c->err, sizeof c->err);
    if (rc != YEYE_OK) {
        printf("ort: %s, skipped\n", c->err);
        free(c->net);
        free(c);
        return 77;
    }
    printf("ort: ONNX Runtime %s from %s, %d intra-op thread%s\n", c->net->ort.version, lib, threads, threads > 1 ? "s" : "");
    rc = yeye__ort_env_open(&c->net->ort, c->err, sizeof c->err);
    if (rc == YEYE_OK) rc = yeye__cam_net_open(c->net, models_dir(), threads, c->err, sizeof c->err);
    if (rc != YEYE_OK) printf("  %s\n", c->err);
    CHECK(rc == YEYE_OK);
    if (rc == YEYE_OK) {
        uint8_t* strips = NULL;
        float* ref = NULL;
        int ns;
        /* the vendor script's default (v0.5.0): float16 storage */
        yeye__cam_model_name(c->net->sha[2], name, sizeof name);
        printf("  the folder's embedding: %s\n", name);
        CHECK(strcmp(name, "eye-embedding@1.0.0+fp16w") == 0);
        ort_emb(c, dir);
        ort_clip(c, dir, "face384", 1, reps);
        ort_clip(c, dir, "face384", 0, 1);
        ort_clip(c, dir, "face768", 1, reps);
        ort_clip(c, dir, "face768", 0, 1);
        ns = clip_strips(c, dir, &strips, &ref);
        CHECK(ns == 100);
        ort_bundle(c, dir, threads, strips, ns);
        ort_variant(c, dir, "eye_embedding_fp32.onnx", "eye-embedding@1.0.0", threads, strips, ref, ns);
        ort_variant(c, dir, "eye_embedding_fp16.onnx", "eye-embedding@1.0.0+fp16", threads, strips, ref, ns);
        free(strips);
        free(ref);
    }
    yeye__cam_net_close(c->net);
    yeye__ort_env_close(&c->net->ort);
    free(c->net);
    free(c);
    printf("ort: %d checks, %d failed\n", g_checks, g_fail);
    return 0;
}

/* ------------------------------------------------------------------ api */

static unsigned char g_ring_mem[YRT_RING_BYTES(1 << 15)];
static yrt_ring g_ring;
static yeye_tracker g_eye;

/* Seccomp: 2 in /proc/self/task/<tid>/status: threads under the connect
 * helper's filter (the worker and the runtime's pool threads it made). */
static int filtered_threads(void) {
#if defined(__linux__)
    int32_t tids[256];
    int n = yeye__tids(tids, 256), i, k = 0;
    for (i = 0; i < n; i++) {
        char path[64], buf[4096];
        FILE* f;
        size_t m;
        const char* q;
        snprintf(path, sizeof path, "/proc/self/task/%d/status", (int)tids[i]);
        if (!(f = fopen(path, "r"))) continue;
        m = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[m] = '\0';
        q = strstr(buf, "\nSeccomp:");
        if (q && atoi(q + 9) == 2) k++;
    }
    return k;
#else
    return -1;
#endif
}

/* The CPU time, ns, of the threads under the filter (schedstat): the
 * newest nw ones' (the workers: the connect makes them after the sessions
 * and their pools) and the rest's. 0 off Linux. */
static int filtered_cpu_ns(double* worker, double* pools, int nw) {
    *worker = *pools = 0.0;
    (void)nw;   /* Linux only */
#if defined(__linux__)
    {
        int32_t tids[256];
        int n = yeye__tids(tids, 256), i, newest = -1, r;
        double ns[256];
        int32_t floor_tid = 0;
        for (i = 0; i < n && i < 256; i++) {
            char path[64], buf[4096];
            FILE* f;
            size_t m;
            const char* q;
            ns[i] = -1.0;
            snprintf(path, sizeof path, "/proc/self/task/%d/status", (int)tids[i]);
            if (!(f = fopen(path, "r"))) continue;
            m = fread(buf, 1, sizeof buf - 1, f);
            fclose(f);
            buf[m] = '\0';
            q = strstr(buf, "\nSeccomp:");
            if (!q || atoi(q + 9) != 2) continue;
            snprintf(path, sizeof path, "/proc/self/task/%d/schedstat", (int)tids[i]);
            if (!(f = fopen(path, "r"))) continue;
            m = fread(buf, 1, sizeof buf - 1, f);
            fclose(f);
            buf[m] = '\0';
            ns[i] = strtod(buf, NULL);
            newest = i;
        }
        /* the nw-th newest tid among them: it and the newer are workers */
        for (r = 0; r < nw && newest >= 0; r++) {
            int32_t best = 0;
            for (i = 0; i < n && i < 256; i++)
                if (ns[i] >= 0.0 && (r == 0 || tids[i] < floor_tid) && tids[i] > best) best = tids[i];
            if (best) floor_tid = best;
        }
        for (i = 0; i < n && i < 256; i++)
            if (ns[i] >= 0.0) *(tids[i] >= floor_tid ? worker : pools) += ns[i];
        return newest >= 0;
    }
#else
    return 0;
#endif
}

/* Feeds the clip's frames at its rate, captured "now", for dur_ns; between
 * frames, the calibration's frame loop: polls, and at RESULT keeps or
 * discards. Returns the last cal state seen. */
#if !defined(_WIN32)
#include <pthread.h>
static volatile uint32_t g_api_feed_stop;   /* yeye__st, yeye__ld: the sanitizers see them */
static volatile long g_api_fed, g_api_closed;
static const uint8_t* g_api_rgb;
static int g_api_w, g_api_h;

/* A thread with the launch mask, idle until told: a program's other
 * threads, whose CPUs the worker may take when the opener is pinned. Without
 * one, the process's threads are the pinned opener alone, and the worker
 * keeps its CPU by design (docs/eye.md, "CPU affinity"); a runner whose
 * earlier opens left no thread showed exactly that. */
#if defined(__linux__)
static volatile uint32_t g_api_idle_stop;
static void* api_idle(void* arg) {
    (void)arg;
    while (!yeye__ld(&g_api_idle_stop)) yeye__nap(YRT_MS(5));
    return NULL;
}
#endif

static void* api_feeder(void* arg) {
    yeye_frame f;
    int rc;
    (void)arg;
    memset(&f, 0, sizeof f);
    f.pixels = g_api_rgb; f.w = g_api_w; f.h = g_api_h; f.pitch = g_api_w * 3; f.format = YEYE_PIX_RGB24;
    while (!yeye__ld(&g_api_feed_stop)) {
        rc = yeye_cam_feed(&g_eye, &f);
        if (rc == YEYE_OK) g_api_fed++;
        else if (rc == YEYE_ERR_STATE) g_api_closed++;
        else if (rc != YEYE_ERR_BUSY) return (void*)1;
        yrt_sleep_ns(YRT_MS(5));
    }
    return NULL;
}
#endif

/* a stalled camera: no frame between these ysp_rt times */
static int64_t g_pause_from, g_pause_to;

#if defined(__linux__)
/* The CPUs a thread may run on (Cpus_allowed_list of its status). */
static int cpu_allowed(const char* status, int cpu) {
    const char* q = strstr(status, "\nCpus_allowed_list:");
    if (!q) return -1;
    q += 20;
    while (*q == ' ' || *q == '\t') q++;
    while (*q >= '0' && *q <= '9') {
        long a = strtol(q, (char**)&q, 10), z = a;
        if (*q == '-') z = strtol(q + 1, (char**)&q, 10);
        if (cpu >= a && cpu <= z) return 1;
        if (*q == ',') q++;
    }
    return 0;
}

/* Threads under the connect helper's filter (the worker and the runtime's
 * pools) that are not in old[0..nold), and how many of them may run on
 * cpu. old NULL: the filtered threads' ids into keep (up to 64). */
static int filtered_on(int cpu, int* on, const int32_t* old, int nold, int32_t* keep) {
    int32_t tids[256];
    int n = yeye__tids(tids, 256), i, k = 0, j, seen;
    *on = 0;
    for (i = 0; i < n; i++) {
        for (j = 0, seen = 0; old && j < nold; j++) seen |= old[j] == tids[i];
        if (seen) continue;
        char path[64], buf[4096];
        FILE* f;
        size_t m;
        const char* q;
        snprintf(path, sizeof path, "/proc/self/task/%d/status", (int)tids[i]);
        if (!(f = fopen(path, "r"))) continue;
        m = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[m] = '\0';
        q = strstr(buf, "\nSeccomp:");
        if (!(q && atoi(q + 9) == 2)) continue;
        if (keep && k < 64) keep[k] = tids[i];
        k++;
        if (cpu_allowed(buf, cpu) != 0) (*on)++;
    }
    return k;
}
#endif

/* What a run fed and what came through: the bounds of the checks that
 * depend on the machine's speed come from these, not from the wall clock
 * (a loaded machine runs the pipeline at a few frames a second: docs/eye.md,
 * "Webcam: the API test under load"). */
static struct {
    int     fed;                /* frames fed in the last run               */
    double  through;            /* the frames processed over the frames fed */
    int64_t t_first, t_last;    /* the run's first and last capture times   */
    char    msg[256];           /* the last RESULT's message (yeye_cal.message) */
} g_run;
/* The feed's gaps longer than the stall threshold (desc.silent_ns, 1 s), by
 * the capture times fed, across runs: a GAP record each (exact), and a
 * stall each, which the reader sees by its own clock (within 20 ms of the
 * threshold either way). The loop pauses on purpose, and may fall behind
 * on a loaded machine. */
static int64_t g_fed_last;
static int g_gaps, g_gaps_sure, g_gaps_maybe;
/* v0.6.0: the targets api_run saw, and with g_api_shown set, the onsets it
 * gave (the poll's time: no display here) that yeye_cal_shown() took. A
 * procedure can span two api_run calls (a stop between them): the last seq
 * counted stays until the state leaves TARGET */
static int g_api_targets, g_api_shown, g_api_shown_ok;
static uint32_t g_api_seen;

static int api_run(const uint8_t* rgb, int w, int h, int n, int64_t dt, int64_t dur_ns, int* frame_i, yeye_cal* last,
                   uint32_t* targets, int accept_result) {
    int64_t t_end = yrt_now_ns() + dur_ns, next = yrt_now_ns();
    uint32_t seen = 0;
    int state = -1;
    yeye_cam_stats c0 = {0}, c1 = {0};
    (void)yeye_cam_stats_get(&g_eye, &c0);
    *targets = 0;
    g_run.fed = 0;
    g_run.t_first = g_run.t_last = 0;
    while (yrt_now_ns() < t_end) {
        yeye_frame f;
        yeye_cal c;
        f.pixels = rgb + (size_t)(*frame_i % n) * w * h * 3;
        f.w = w;
        f.h = h;
        f.pitch = w * 3;
        f.format = YEYE_PIX_RGB24;
        f.t_ns = yrt_now_ns();
        if (!(f.t_ns >= g_pause_from && f.t_ns < g_pause_to)) {
            int ok = yeye_cam_feed(&g_eye, &f) == YEYE_OK;
            CHECK(ok);
            if (ok) {
                if (g_fed_last > 0) {
                    int64_t gap = f.t_ns - g_fed_last;
                    g_gaps += gap > YRT_S(1);
                    g_gaps_sure += gap > YRT_S(1) + YRT_MS(20);
                    g_gaps_maybe += gap > YRT_S(1) - YRT_MS(20);
                }
                g_fed_last = f.t_ns;
                if (!g_run.t_first) g_run.t_first = f.t_ns;
                g_run.t_last = f.t_ns;
                g_run.fed++;
            }
            (*frame_i)++;
        }
        if (yeye_cal_poll(&g_eye, &c) == YEYE_OK) {
            if (c.state != YEYE_CAL_TARGET) g_api_seen = 0;
            if (c.state == YEYE_CAL_TARGET && c.visible && c.target_seq != seen) {
                seen = c.target_seq;
                (*targets)++;
            }
            if (c.state == YEYE_CAL_TARGET && c.visible && c.target_seq != g_api_seen) {
                g_api_seen = c.target_seq;
                g_api_targets++;
                if (g_api_shown) {
                    int rc = yeye_cal_shown(&g_eye, c.target_seq, yrt_now_ns());
                    CHECK(rc == YEYE_OK);
                    g_api_shown_ok += rc == YEYE_OK;
                }
            }
            if (c.state == YEYE_CAL_RESULT && state != YEYE_CAL_RESULT) {
                printf("    RESULT: result %d, err_mean %.2f deg, err_max %.2f deg: %s\n", c.result, (double)c.err_mean,
                       (double)c.err_max, c.message);
                snprintf(g_run.msg, sizeof g_run.msg, "%s", c.message);
                if (accept_result) (void)yeye_cal_accept(&g_eye);
                else (void)yeye_cal_stop(&g_eye);
            }
            state = c.state;
            *last = c;
            if (accept_result >= 0 && (c.state == YEYE_CAL_DONE || c.state == YEYE_CAL_FAILED || c.state == YEYE_CAL_ABORTED) &&
                dur_ns > YRT_S(2))
                break;
        }
        next += dt;
        (void)yrt_sleep_until(next, 0);
    }
    (void)yeye_cam_stats_get(&g_eye, &c1);
    g_run.through = g_run.fed > 0 ? (double)(c1.processed - c0.processed) / g_run.fed : 0.0;
    return state;
}

/* The share of the frames fed that the pipeline must process for a
 * procedure's outcome to be judged: at the test's 25 fps and 300 ms
 * captures, 0.5 is 3.75 frames a target. */
#define API_THROUGH 0.5

/* A procedure's end: DONE, or, when the pipeline processed less than
 * API_THROUGH of the frames fed, FAILED for too few frames (said, not a
 * failure of the test). Anything else fails. 1 when DONE. */
static int api_judged(const char* what, int state, const yeye_cal* c) {
    if (state == YEYE_CAL_DONE) return 1;
    if (g_run.through < API_THROUGH && state == YEYE_CAL_FAILED && c->result == -1 &&
        (strstr(g_run.msg, "too few frames") != NULL || strstr(g_run.msg, "no frame with a face") != NULL)) {
        printf("api: %s not judged: the pipeline processed %.0f %% of the %d frames fed (%s)\n", what,
               100.0 * g_run.through, g_run.fed, g_run.msg);
        return 0;
    }
    printf("api: %s: state %d, result %d, %.0f %% of %d frames processed: %s\n", what, state, c->result,
           100.0 * g_run.through, g_run.fed, g_run.msg);
    CHECK(state == YEYE_CAL_DONE);
    return 0;
}

static int api_mode(const char* dir, int threads) {
    char lib[512];
    yeye__ort probe;
    yeye_desc d;
    yeye_cam_desc cd;
    yeye_cam_stats cs = {0}; /* MinGW's GCC: maybe-uninitialized after a failed get */
    yeye_stats st;
    yeye_info info;
    yeye_cal c;
    yeye_sample smp;
    yrt_ring_desc rd;
    int w, h, n, fi = 0, k, state, have_map = 0;
    uint32_t targets;
    int64_t dt;
    uint8_t* rgb;
    char err[512];
#if defined(__linux__)
    int pin_cpu = -1, n_old = 0;
    int32_t old_tids[64];
    unsigned long pin_mask[16];
    pthread_t idle_th;
    int idle_up = 0;
#endif
    /* the arguments, before any runtime: no screen size, not a webcam */
    memset(&d, 0, sizeof d);
    d.backend = YEYE_BACKEND_WEBCAM;
    d.device = 1;
    CHECK(!yeye_open(&g_eye, &d));
    CHECK(strstr(yeye_error(&g_eye), "screen_w") != NULL);
    yeye_close(&g_eye);
    CHECK(yeye_cam_feed(NULL, NULL) == YEYE_ERR_STATE && yeye_cam_stats_get(NULL, NULL) == YEYE_ERR_STATE);
    CHECK(yeye_cam_feed(&g_eye, NULL) == YEYE_ERR_STATE);
    CHECK(yeye_cam_stats_get(&g_eye, &cs) == YEYE_ERR_STATE);
    CHECK(strcmp(yeye_backend_name(YEYE_BACKEND_WEBCAM), "webcam") == 0);
    if (yeye__ort_load(&probe, NULL, ort_path(), lib, sizeof lib, err, sizeof err) != YEYE_OK) {
        printf("api: %s, skipped\n", err);
        return 77;
    }
    if (!(rgb = read_clip(dir, "face384", &w, &h, &n, &dt))) { printf("api: no clip, skipped\n"); return 77; }
    /* a model folder without models: FAILED at the connect, with the reason */
    memset(&cd, 0, sizeof cd);
    cd.model_dir = dir;   /* the test data: no .onnx there */
    d.screen_w = 1920;
    d.screen_h = 1080;
    d.lib_path = ort_path();
    d.cam = &cd;
    CHECK(yeye_open(&g_eye, &d));
    CHECK(yeye_wait_running(&g_eye, YRT_S(10)) == YEYE_ERR_STATE);
    CHECK(yeye_state(&g_eye) == YEYE_FAILED);
    CHECK(strstr(yeye_error(&g_eye), "face_detector.onnx") != NULL);
    printf("api: no models: %s\n", yeye_error(&g_eye));
    yeye_close(&g_eye);
#if !defined(_WIN32)
    /* models that are not ONNX: ONNX Runtime refuses the first; FAILED
     * with its message (its status released: LeakSanitizer's runs) */
    {
        static const char* const names[3] = { "face_detector.onnx", "face_landmarks.onnx", "eye_embedding.onnx" };
        char bad[96], file[160];
        int i;
        snprintf(bad, sizeof bad, "/tmp/ysp_eye_cam_bad_%d", (int)getpid());
        CHECK(mkdir(bad, 0700) == 0);
        for (i = 0; i < 3; i++) {
            snprintf(file, sizeof file, "%s/%s", bad, names[i]);
            CHECK(write_file(file, "not a model, not protobuf either\n"));
        }
        cd.model_dir = bad;
        CHECK(yeye_open(&g_eye, &d));
        CHECK(yeye_wait_running(&g_eye, YRT_S(10)) == YEYE_ERR_STATE && yeye_state(&g_eye) == YEYE_FAILED);
        printf("api: models that are not ONNX: %s\n", yeye_error(&g_eye));
        CHECK(strstr(yeye_error(&g_eye), "ONNX Runtime: loading") != NULL);
        yeye_close(&g_eye);
        for (i = 0; i < 3; i++) {
            snprintf(file, sizeof file, "%s/%s", bad, names[i]);
            remove(file);
        }
        rmdir(bad);
        cd.model_dir = dir;
    }
#endif
    /* the bounds of desc.cam */
    cd.model_dir = models_dir();
    cd.threads = 65;
    CHECK(!yeye_open(&g_eye, &d));
    yeye_close(&g_eye);
    /* the session */
    memset(&rd, 0, sizeof rd);
    rd.memory = g_ring_mem;
    rd.bytes = sizeof g_ring_mem;
    CHECK(yrt_ring_open(&g_ring, &rd));
    cd.threads = threads;
    cd.settle_ns = YRT_MS(150);
    cd.capture_ns = YRT_MS(300);
    cd.ppd = 40.0f;
    cd.max_w = 640;
    cd.max_h = 480;
    d.ring = &g_ring;
#if defined(__linux__)
    /* the opener pinned to one CPU, as a frame thread is (yrt_thread_pin):
     * the worker and the runtime's pools must not inherit it */
    {
        int cpu, on0;
        pin_cpu = -1;
        if (syscall(SYS_sched_getaffinity, 0, sizeof pin_mask, pin_mask) > 0)
            for (cpu = 0; cpu < 1024 && pin_cpu < 0; cpu++)
                if (pin_mask[cpu / (8 * sizeof(long))] & (1ul << (cpu % (8 * sizeof(long))))) pin_cpu = cpu;
        yeye__st(&g_api_idle_stop, 0u);
        idle_up = pin_cpu >= 0 && pthread_create(&idle_th, NULL, api_idle, NULL) == 0;
        if (pin_cpu >= 0 && yrt_thread_pin(pin_cpu) != 0) pin_cpu = -1;
        /* the runtime's threads left by the earlier opens are not this one's */
        n_old = filtered_on(0, &on0, NULL, 0, old_tids);
        if (n_old > 64) n_old = 64;
    }
#endif
    CHECK(yeye_open(&g_eye, &d));
    k = yeye_wait_running(&g_eye, YRT_S(20));
    CHECK(k == YEYE_RUNNING);
    if (k != YEYE_RUNNING) { printf("api: %s\n", yeye_error(&g_eye)); yeye_close(&g_eye); free(rgb); return 0; }
    yeye_info_get(&g_eye, &info);
    printf("api: running: model %s, %s, %d thread%s; threads under the filter: %d\n", info.model, info.lib, threads,
           threads > 1 ? "s" : "", filtered_threads());
    /* the vendor script's default embedding (v0.5.0) */
    CHECK(strcmp(info.model, "eye-embedding@1.0.0+fp16w") == 0 && info.units == YEYE_UNITS_SCREEN_PX && !info.calibration);
#if defined(__linux__)
    yeye_stats_get(&g_eye, &st);
    /* the worker, and the runtime's pool threads with threads > 1 */
    CHECK(!st.rt_filter || filtered_threads() >= threads);
    if (pin_cpu >= 0) {
        int on = 0, nf = filtered_on(pin_cpu, &on, old_tids, n_old < 0 ? 0 : n_old, NULL);
        printf("api: the opener pinned to CPU %d: %d threads under the filter, %d of them may run there\n", pin_cpu, nf, on);
        CHECK(!st.rt_filter || (nf >= threads && on == 0));
        (void)syscall(SYS_sched_setaffinity, 0, sizeof pin_mask, pin_mask);
        /* The reader keeps the pinned opener's CPU (docs/eye.md, "CPU
         * affinity": left open), and every ysp thread elevated under this
         * machine's rtprio grant is SCHED_FIFO 1, which does not preempt
         * another FIFO 1 thread. Beside ctest -j8, test_net's FIFO 1
         * thread ran on CPU 0 for 5 s with this reader waiting there: 55
         * results lost and a stall not seen while it lasted. The rest of
         * the session opens from the launch mask, as the frame thread's
         * CPU is not what it tests */
        yeye_close(&g_eye);
        CHECK(yeye_open(&g_eye, &d));
        k = yeye_wait_running(&g_eye, YRT_S(20));
        CHECK(k == YEYE_RUNNING);
        if (k != YEYE_RUNNING) { printf("api: %s\n", yeye_error(&g_eye)); yeye_close(&g_eye); free(rgb); return 0; }
    }
    if (idle_up) {
        yeye__st(&g_api_idle_stop, 1u);
        pthread_join(idle_th, NULL);
    }
#endif
    /* feed checks: a frame too large, a bad format, a short pitch */
    {
        yeye_frame f;
        memset(&f, 0, sizeof f);
        f.pixels = rgb;
        f.w = 641; f.h = 10; f.pitch = 641 * 3; f.format = YEYE_PIX_RGB24;
        CHECK(yeye_cam_feed(&g_eye, &f) == YEYE_ERR_ARG);
        f.w = 10; f.format = 9;
        CHECK(yeye_cam_feed(&g_eye, &f) == YEYE_ERR_ARG);
        f.format = YEYE_PIX_RGBA32; f.pitch = 39;
        CHECK(yeye_cam_feed(&g_eye, &f) == YEYE_ERR_ARG);
    }
    /* uncalibrated: samples, no gaze; the CPU time of the worker and of
     * the pools over it: a pool thread that spins takes a CPU while the
     * worker runs another session (the ratio holds under load, the times
     * grow) */
    {
        double w0, p0, w1, p1;
        int have = filtered_cpu_ns(&w0, &p0, 2);
        g_fed_last = 0;
        g_gaps = g_gaps_sure = g_gaps_maybe = 0;
        state = api_run(rgb, w, h, n, dt, YRT_S(2), &fi, &c, &targets, -1);
        have = filtered_cpu_ns(&w1, &p1, 2) && have;
        printf("api: CPU time in 2 s of frames at 25 fps: the 2 workers %.0f ms, the pools %.0f ms\n", (w1 - w0) / 1e6,
               (p1 - p0) / 1e6);
        /* measured (i5-14500, 2 threads, 1 to 6 runs at once): the pools
         * 0.71 to 0.82 of the worker; 2.2 with spinning on */
        CHECK(!have || threads == 1 || p1 - p0 < 1.5 * (w1 - w0));
    }
    CHECK(yeye_newest(&g_eye, &smp));
    CHECK(!(smp.flags & (YEYE_LEFT | YEYE_RIGHT)) && smp.q[0] > 0.0f && smp.q[0] < 1.0f);
    /* the newest sample is of a frame this run fed (its age is the
     * pipeline's latency: 40 ms alone, seconds on a loaded machine) */
    CHECK(smp.t >= g_run.t_first && smp.t <= g_run.t_last);
    /* a stalled camera (2 s) while recording: a GAP, not LOST; the
     * recording stays on and the models stay loaded */
    CHECK(yeye_record_start(&g_eye, YRT_S(2)) == YEYE_OK && yeye_record_state(&g_eye) == YEYE_RECORD_ON);
    g_pause_from = yrt_now_ns() + YRT_MS(300);
    g_pause_to = g_pause_from + YRT_S(2);
    api_run(rgb, w, h, n, dt, YRT_MS(3000), &fi, &c, &targets, -1);
    yeye_stats_get(&g_eye, &st);
    CHECK(yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK);
    printf("api: a 2 s stall: state %s, opens %u, record %d, stalls %llu\n", yeye_state_name(yeye_state(&g_eye)), st.opens,
           yeye_record_state(&g_eye), (unsigned long long)cs.stalls);
    /* one stall for the pause, and one for each time the loop fell 1 s
     * behind (none seen in measurements) */
    CHECK(yeye_state(&g_eye) == YEYE_RUNNING && st.opens == 1 && yeye_record_state(&g_eye) == YEYE_RECORD_ON);
    CHECK(g_gaps_sure >= 1 && cs.stalls >= (uint64_t)g_gaps_sure && cs.stalls <= (uint64_t)g_gaps_maybe);
    CHECK(cs.stalled_since == 0);
    /* frames that stop and do not come back: seen while it lasts */
    {
        int64_t t_stop = yrt_now_ns();
        yrt_sleep_ns(YRT_MS(1600));
        CHECK(yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK);
        printf("api: frames stopped 1.6 s ago: stalled since %.2f s before the stop, stalls %llu\n",
               (double)(t_stop - cs.stalled_since) / 1e9, (unsigned long long)cs.stalls);
        CHECK(cs.stalls >= (uint64_t)g_gaps_sure + 1 && cs.stalls <= (uint64_t)g_gaps_maybe + 1);
        CHECK(cs.stalled_since > 0 && cs.stalled_since <= t_stop && t_stop - cs.stalled_since < YRT_MS(100));
        CHECK(yeye_state(&g_eye) == YEYE_RUNNING);
        api_run(rgb, w, h, n, dt, YRT_MS(1000), &fi, &c, &targets, -1);
        CHECK(yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK && cs.stalled_since == 0);
        CHECK(g_gaps_sure >= 2 && cs.stalls >= (uint64_t)g_gaps_sure && cs.stalls <= (uint64_t)g_gaps_maybe);
    }
    /* validation and a drift check (v0.6.0) need a map: both end FAILED,
     * with the backend's answer as the request's result */
    CHECK(yeye_cal_start(&g_eye, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
    state = api_run(rgb, w, h, n, dt, YRT_S(3), &fi, &c, &targets, 1);
    yeye_stats_get(&g_eye, &st);
    CHECK(state == YEYE_CAL_FAILED && st.last_result == YEYE_ERR_STATE);
    CHECK(yeye_cal_start(&g_eye, YEYE_CAL_DRIFT, 960, 540) == YEYE_OK);
    state = api_run(rgb, w, h, n, dt, YRT_S(3), &fi, &c, &targets, 1);
    yeye_stats_get(&g_eye, &st);
    CHECK(state == YEYE_CAL_FAILED && st.last_result == YEYE_ERR_STATE);
    /* calibrate: 13 targets, RESULT, kept; with every target's frames when
     * the pipeline keeps up. A try that got too few frames on a machine too
     * loaded to process half of them is said and made again, 3 tries; the
     * checks that need the map need one. Each target's onset goes to
     * yeye_cal_shown() (v0.6.0) */
    g_api_shown = 1;
    for (k = 0, have_map = 0; k < 3 && !have_map; k++) {
        CHECK(yeye_cal_start(&g_eye, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
        state = api_run(rgb, w, h, n, dt, YRT_S(15), &fi, &c, &targets, 1);
        printf("api: calibration: %u targets shown, final state %d, %.0f %% of %d frames processed\n", targets, state,
               100.0 * g_run.through, g_run.fed);
        CHECK(targets == 13);
        have_map = api_judged("the calibration", state, &c);
        if (have_map && g_run.through >= 0.9) CHECK(c.result == 0);
        yeye_info_get(&g_eye, &info);
        CHECK(info.calibration == (have_map != 0));
    }
    if (have_map) {
        api_run(rgb, w, h, n, dt, YRT_MS(500), &fi, &c, &targets, -1);
        CHECK(yeye_newest(&g_eye, &smp));
        CHECK((smp.flags & (YEYE_LEFT | YEYE_RIGHT)) == (YEYE_LEFT | YEYE_RIGHT) && smp.x[0] == smp.x[1] &&
              smp.x[0] == smp.x[0]);
        printf("api: gaze after the calibration (a still face): %.0f, %.0f px\n", (double)smp.x[0], (double)smp.y[0]);
        /* validate: 9 targets, RESULT with errors in degrees, kept */
        CHECK(yeye_cal_start(&g_eye, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
        state = api_run(rgb, w, h, n, dt, YRT_S(12), &fi, &c, &targets, 1);
        CHECK(targets == 9);
        if (api_judged("the validation", state, &c)) CHECK(c.err_mean == c.err_mean && c.err_max >= c.err_mean);
        /* a drift check (v0.6.0): one target at the point given, the error
         * of the mean gaze, the new offset in the message; kept */
        CHECK(yeye_cal_start(&g_eye, YEYE_CAL_DRIFT, 960, 540) == YEYE_OK);
        state = api_run(rgb, w, h, n, dt, YRT_S(4), &fi, &c, &targets, 1);
        CHECK(targets == 1);
        if (api_judged("the drift check", state, &c)) {
            CHECK(c.err_mean == c.err_mean && c.err_max != c.err_max && strstr(g_run.msg, "drift check") != NULL);
            /* the next samples carry the offset: their gaze moved by it */
            api_run(rgb, w, h, n, dt, YRT_MS(500), &fi, &c, &targets, -1);
            CHECK(yeye_newest(&g_eye, &smp) && (smp.flags & YEYE_LEFT));
            printf("api: gaze after the drift check: %.0f, %.0f px\n", (double)smp.x[0], (double)smp.y[0]);
        }
    } else {
        printf("api: no map in 3 tries: the gaze and the validation not checked\n");
    }
    /* a calibration across a 2 s stall: the targets in it get no frames,
     * the rest fit; nothing reconnects. From here, no onsets */
    g_api_shown = 0;
    CHECK(yeye_cal_start(&g_eye, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    g_pause_from = yrt_now_ns() + YRT_MS(1500);
    g_pause_to = g_pause_from + YRT_S(2);
    state = api_run(rgb, w, h, n, dt, YRT_S(15), &fi, &c, &targets, 1);
    yeye_stats_get(&g_eye, &st);
    printf("api: a calibration across a stall: %u targets, state %d, result %d, opens %u\n", targets, state, c.result,
           st.opens);
    CHECK(targets == 13 && st.opens == 1);
    /* the targets in the pause have no frames: result 1 */
    if (api_judged("the calibration across a stall", state, &c)) {
        CHECK(c.result == 1);
        have_map = 1;
    }
    CHECK(yeye_record_state(&g_eye) == YEYE_RECORD_ON);
    /* a calibration discarded at RESULT keeps the map */
    CHECK(yeye_cal_start(&g_eye, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    state = api_run(rgb, w, h, n, dt, YRT_S(15), &fi, &c, &targets, 0);
    CHECK(state == YEYE_CAL_ABORTED);
    yeye_info_get(&g_eye, &info);
    CHECK(info.calibration == (have_map != 0));
    /* a calibration stopped on a target */
    CHECK(yeye_cal_start(&g_eye, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    api_run(rgb, w, h, n, dt, YRT_MS(400), &fi, &c, &targets, -1);
    CHECK(yeye_cal_stop(&g_eye) == YEYE_OK);
    api_run(rgb, w, h, n, dt, YRT_MS(200), &fi, &c, &targets, -1);
    CHECK(c.state == YEYE_CAL_ABORTED);
    CHECK(yeye_cal_poll(&g_eye, &c) == YEYE_OK && c.state == YEYE_CAL_ABORTED);
    /* the counts and the stage times, once the last frame is through (a
     * sanitizer's run is slow; a loaded machine's latency reached 3 s) */
    {
        int64_t until = yrt_now_ns() + YRT_S(30);
        do {
            if (yeye_cam_stats_get(&g_eye, &cs) != YEYE_OK || cs.fed == cs.processed + cs.dropped + cs.lost) break;
            yrt_sleep_ns(YRT_MS(5));
        } while (yrt_now_ns() < until);
    }
    CHECK(yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK);
    printf("api: fed %llu, dropped %llu, refused %llu, processed %llu, with a strip %llu, lost %llu; latency %.1f ms\n",
           (unsigned long long)cs.fed, (unsigned long long)cs.dropped, (unsigned long long)cs.refused,
           (unsigned long long)cs.processed, (unsigned long long)cs.faces, (unsigned long long)cs.lost, cs.latency_ns / 1e6);
    {
        static const char* const sn[YEYE_CAM_STAGES] = { "wait", "detector", "landmarks", "strip", "embedding", "total", "queue" };
        for (k = 0; k < YEYE_CAM_STAGES; k++)
            printf("    %-10s n %5llu  mean %6.2f ms  p50 %6.1f  p99 %6.1f  max %6.2f\n", sn[k],
                   (unsigned long long)cs.stage[k].n, cs.stage[k].mean_ms, cs.stage[k].p50_ms, cs.stage[k].p99_ms,
                   cs.stage[k].max_ms);
    }
    CHECK(cs.fed == (uint64_t)fi && cs.refused == 3 && cs.processed > 0 && cs.faces == cs.processed);
    CHECK(cs.fed == cs.processed + cs.dropped + cs.lost);
    CHECK(cs.stage[YEYE_CAM_DETECTOR].n >= 1 && cs.stage[YEYE_CAM_LANDMARKS].n == cs.processed);
    CHECK(cs.calibrated == (have_map != 0));
    /* v0.4.0, two workers: every strip waited in the hand-over, the
     * embedding ran on each, and the total covers the face stages, the
     * wait and the embedding */
    CHECK(cs.stage[YEYE_CAM_QUEUE].n == cs.faces && cs.stage[YEYE_CAM_EMBEDDING].n == cs.faces);
    CHECK(cs.stage[YEYE_CAM_TOTAL].mean_ms + 0.2 >=
          cs.stage[YEYE_CAM_LANDMARKS].mean_ms + cs.stage[YEYE_CAM_QUEUE].mean_ms + cs.stage[YEYE_CAM_EMBEDDING].mean_ms);
    yeye_close(&g_eye);
    {
        CHECK(yeye_cam_feed(&g_eye, NULL) == YEYE_ERR_STATE);
    }
    /* the records: a CAM record per frame, the models' hashes */
    {
        static yrt_event ev[4096];
        static char mtext[2048];
        size_t mt = 0;
        int m, i, cams = 0, models = 0, cals = 0, gaps = 0, cpus = 0, stalls = 0, queued = 0;
        int tgts = 0, tshown = 0, tmoved = 0, tkept = 0, tcut = 0, tbad = 0;
        uint64_t last_seq = 0;
        int64_t last_t = 0;
        while ((m = yrt_ring_drain(&g_ring, ev, 4096)) > 0)
            for (i = 0; i < m; i++) {
                if (ev[i].source != YRT_SRC_EYE) continue;
                if (ev[i].kind == YEYE_REC_CAM) {
                    cams++;
                    CHECK(ev[i].u.u32[0] > last_seq && ev[i].u.i64[4] <= ev[i].t_ns);
                    /* in capture order across the two workers */
                    CHECK(ev[i].u.i64[4] > last_t);
                    last_seq = ev[i].u.u32[0];
                    last_t = ev[i].u.i64[4];
                    if (ev[i].u.u32[1] >> 16) queued++;
                }
                if (ev[i].kind == YEYE_REC_TEXT && strncmp(ev[i].u.text, "model ", 6) == 0) {
                    size_t tk = strnlen(ev[i].u.text + 6, sizeof ev[i].u.text - 6);
                    if (mt + tk < sizeof mtext) { memcpy(mtext + mt, ev[i].u.text + 6, tk); mt += tk; }
                    models++;
                }
                if (ev[i].kind == YEYE_REC_TEXT && strncmp(ev[i].u.text, "cpus ", 5) == 0) cpus++;
                if (ev[i].kind == YEYE_REC_TEXT && strncmp(ev[i].u.text, "stall ", 6) == 0) stalls++;
                if (ev[i].kind == YEYE_REC_GAP && ev[i].u.i64[1] - ev[i].u.i64[0] > YRT_S(1)) gaps++;
                if (ev[i].kind == YEYE_REC_CAL) cals++;
                if (ev[i].kind == YEYE_REC_CAL_TARGET) {
                    uint16_t fl = ev[i].u.u16[19];
                    tgts++;
                    tshown += (fl & YEYE_TGT_SHOWN) != 0;
                    tmoved += (fl & YEYE_TGT_MOVED) != 0;
                    tkept += (fl & YEYE_TGT_KEPT) != 0;
                    tcut += (fl & YEYE_TGT_CUT) != 0;
                    /* a window of capture_ns; a moved one starts settle_ns
                     * after the onset */
                    tbad += ev[i].u.i64[2] - ev[i].u.i64[1] != YRT_MS(300) ||
                            ((fl & YEYE_TGT_MOVED) && ev[i].u.i64[1] != ev[i].u.i64[0] + YRT_MS(150));
                }
            }
        printf("api: records: %d CAM (%d with a queue time), %d model text, %d CAL, %d GAP, %d stall text\n", cams, queued,
               models, cals, gaps, stalls);
        /* a GAP for each gap in the capture times fed, whatever the
         * pipeline processed (v0.4.2); a "stall" text for each stall the
         * reader saw while it lasted */
        CHECK((uint64_t)cams == cs.processed && models >= 3 && cals >= 5 && cpus >= 1);
        /* v0.6.0: a CAL_TARGET record for each target shown; one onset
         * each that the reader took; each moved a window or kept it */
        printf("api: %d CAL_TARGET records for %d targets seen: %d with an onset (%d given), %d moved, %d kept, %d cut\n",
               tgts, g_api_targets, tshown, g_api_shown_ok, tmoved, tkept, tcut);
        CHECK(tgts == g_api_targets && tshown == g_api_shown_ok && tmoved + tkept == tshown && tmoved > 0);
        CHECK(tcut >= 1 && tbad == 0);
        CHECK(gaps == g_gaps && g_gaps >= 3 && stalls >= 1 && (uint64_t)stalls <= cs.stalls);
        /* the queue's time is 10 us units: most waits are longer */
        CHECK(queued > 0 && queued <= cams);
        /* each model's full SHA-256, as the test computes it from the file */
        {
            static const char* const files[3] = { "face_detector.onnx", "face_landmarks.onnx", "eye_embedding.onnx" };
            int q;
            mtext[mt] = '\0';
            for (q = 0; q < 3; q++) {
                char fp[1024], want[160], hx[65];
                size_t sz = 0;
                uint8_t* bytes, dg[32];
                snprintf(fp, sizeof fp, "%s/%s", models_dir(), files[q]);
                bytes = read_file(fp, &sz);
                CHECK(bytes != NULL);
                if (!bytes) continue;
                yeye__sha256_of(bytes, sz, dg);
                free(bytes);
                yeye__cam_hex(dg, 32, hx);
                snprintf(want, sizeof want, "%s sha256:%s", files[q], hx);
                CHECK(strstr(mtext, want) != NULL);
            }
        }
    }
    yrt_ring_close(&g_ring);
    /* v0.3.0: the runtime's own OrtApiBase handed in (desc.cam.ort_api_base),
     * as a program that links ONNX Runtime statically does: nothing loaded,
     * desc.lib_path not read, the same pipeline; here with a camera faster
     * than the pipeline, on one worker (desc.cam.workers 1, v0.4.0: no
     * hand-over) and on two (paced: the face worker starts a frame so that
     * its strip is ready about when the embedder frees; unpaced, a strip
     * waits about an embedding minus the face stages) */
    {
        void* lib_h = yeye__dlopen(ort_path());
        void* sym = lib_h ? yeye__dlsym(lib_h, "OrtGetApiBase") : NULL;
        yeye__ort_get_base_t gb;
        yeye_desc gd = d;
        yeye_cam_desc gc = cd;
        CHECK(sym != NULL);
        if (sym) {
            int64_t until;
            memcpy(&gb, &sym, sizeof gb);
            gc.ort_api_base = gb();
            gc.workers = 3;
            gd.cam = &gc;
            gd.lib_path = "/nonexistent/libonnxruntime.so";
            CHECK(!yeye_open(&g_eye, &gd) && strstr(yeye_error(&g_eye), "workers 0 to 2") != NULL);
            yeye_close(&g_eye);
            gd.ring = NULL;
            /* a camera faster than the pipeline (4 times the clip's rate):
             * one worker, then two */
            for (k = 1; k <= 2; k++) {
                gc.workers = k;
                CHECK(yeye_open(&g_eye, &gd) && yeye_wait_running(&g_eye, YRT_S(20)) == YEYE_RUNNING);
                yeye_info_get(&g_eye, &info);
                /* two workers: until 40 strips, for a median of the
                 * queue (a loaded machine processes a few a second) */
                until = yrt_now_ns() + YRT_S(15);
                do {
                    api_run(rgb, w, h, n, dt / 4, YRT_MS(1500), &fi, &c, &targets, -1);
                } while (k == 2 && yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK && cs.faces < 40 && yrt_now_ns() < until);
                until = yrt_now_ns() + YRT_S(30);
                do {
                    if (yeye_cam_stats_get(&g_eye, &cs) != YEYE_OK || cs.fed == cs.processed + cs.dropped + cs.lost) break;
                    yrt_sleep_ns(YRT_MS(5));
                } while (yrt_now_ns() < until);
                CHECK(yeye_cam_stats_get(&g_eye, &cs) == YEYE_OK);
                printf("api: the runtime's OrtApiBase handed in: %s, %s; workers %d: fed %llu, processed %llu, with a "
                       "strip %llu; p50 ms: landmarks %.1f, queue %.1f, embedding %.1f\n",
                       info.lib, info.lib_path, k, (unsigned long long)cs.fed, (unsigned long long)cs.processed,
                       (unsigned long long)cs.faces, cs.stage[YEYE_CAM_LANDMARKS].p50_ms, cs.stage[YEYE_CAM_QUEUE].p50_ms,
                       cs.stage[YEYE_CAM_EMBEDDING].p50_ms);
                CHECK(strcmp(info.lib_path, "(desc.cam.ort_api_base)") == 0 && strncmp(info.lib, "onnxruntime 1.", 14) == 0);
                CHECK(cs.processed > 0 && cs.faces == cs.processed && cs.dropped > 0);
                CHECK(cs.stage[YEYE_CAM_EMBEDDING].n == cs.faces);
                if (k == 1) CHECK(cs.stage[YEYE_CAM_QUEUE].n == 0);
                /* paced: a strip waits far less than unpaced, though a
                 * frame is always there to take. Unpaced, the face worker
                 * starts as the embedder takes the last strip, and the
                 * strip waits an embedding minus the face stages */
                if (k == 2) {
                    double unpaced = cs.stage[YEYE_CAM_EMBEDDING].p50_ms - cs.stage[YEYE_CAM_LANDMARKS].p50_ms;
                    CHECK(cs.stage[YEYE_CAM_QUEUE].n == cs.faces);
                    if (cs.faces >= 40)
                        CHECK(cs.stage[YEYE_CAM_QUEUE].p50_ms < 0.5 * (unpaced > 2.0 ? unpaced : 2.0));
                    else
                        printf("api: the pacing not judged: %llu strips\n", (unsigned long long)cs.faces);
                }
                yeye_close(&g_eye);
            }
        }
        /* lib_h stays loaded: the runtime's statics outlive its sessions */
    }
#if !defined(_WIN32)
    /* a feeder running across a close and a reopen (the sanitizers' runs
     * check the memory) */
    {
        pthread_t th;
        void* ret;
        yeye__st(&g_api_feed_stop, 0u);
        g_api_rgb = rgb;
        g_api_w = w;
        g_api_h = h;
        d.ring = NULL;
        CHECK(yeye_open(&g_eye, &d) && yeye_wait_running(&g_eye, YRT_S(20)) == YEYE_RUNNING);
        pthread_create(&th, NULL, api_feeder, NULL);
        yrt_sleep_ns(YRT_MS(300));
        yeye_close(&g_eye);
        yrt_sleep_ns(YRT_MS(50));
        CHECK(yeye_open(&g_eye, &d) && yeye_wait_running(&g_eye, YRT_S(20)) == YEYE_RUNNING);
        yrt_sleep_ns(YRT_MS(300));
        /* the reader held (it takes the lock each step) until the worker
         * has lost a result, at most 20 s: its 32 results fill, the next
         * ones count as lost, none overwrite */
        {
            yeye_cam_stats hs;
            int64_t held = yrt_now_ns(), until = held + YRT_S(60);
            uint32_t waiting;
            yeye__lock(yeye__mx(&g_eye));
            while (yeye__ld(&yeye__camb(&g_eye)->r_lost) == 0 && yrt_now_ns() < until) yrt_sleep_ns(YRT_MS(10));
            held = yrt_now_ns() - held;
            waiting = yeye__ld(&yeye__camb(&g_eye)->r_head) - yeye__ld(&yeye__camb(&g_eye)->r_tail);
            yeye__unlock(yeye__mx(&g_eye));
            yrt_sleep_ns(YRT_MS(300));
            CHECK(yeye_cam_stats_get(&g_eye, &hs) == YEYE_OK);
            printf("api: the reader held %.1f s: processed %llu, lost %llu\n", held / 1e9, (unsigned long long)hs.processed,
                   (unsigned long long)hs.lost);
            /* none lost only if the 32 results never filled (a worker
             * starved for a minute) */
            if (hs.lost > 0) CHECK(hs.processed >= 32);
            else CHECK(waiting < 32);
        }
        /* the camera gone for good, the feeder still running: LOST at once,
         * FAILED at the next try with the reason, no reload */
        {
            int64_t t0 = yrt_now_ns(), t_lost = 0;
            int saw_lost = 0, sv;
            yeye_stats gs;
            CHECK(yeye_cam_lost(&g_eye, "test: unplugged") == YEYE_OK);
            /* LOST once the workers have stopped (their frame in progress:
             * 27 to 318 ms with 40 busy threads), FAILED retry_ns later */
            while ((sv = yeye_state(&g_eye)) != YEYE_FAILED && yrt_now_ns() - t0 < YRT_S(30)) {
                if (sv == YEYE_LOST && !saw_lost) t_lost = yrt_now_ns();
                if (sv == YEYE_LOST) saw_lost = 1;
                yrt_sleep_ns(YRT_MS(2));
            }
            yeye_stats_get(&g_eye, &gs);
            printf("api: the camera gone: %s after %.0f ms (LOST after %.0f ms), opens %u: %s\n", yeye_state_name(sv),
                   (yrt_now_ns() - t0) / 1e6, saw_lost ? (t_lost - t0) / 1e6 : -1.0, gs.opens, yeye_error(&g_eye));
            CHECK(sv == YEYE_FAILED && saw_lost && gs.opens == 1 && strstr(yeye_error(&g_eye), "test: unplugged") != NULL);
            CHECK(yrt_now_ns() - t_lost > YRT_MS(500));
        }
        yeye_close(&g_eye);
        yeye__st(&g_api_feed_stop, 1u);
        pthread_join(th, &ret);
        printf("api: a feeder across a close and a reopen: %ld frames in, %ld refused as closed\n", g_api_fed, g_api_closed);
        CHECK(ret == NULL && g_api_fed > 0 && g_api_closed > 0);
    }
#endif
    free(rgb);
    printf("api: %d checks, %d failed\n", g_checks, g_fail);
    return 0;
}

static void unit_sha(void) {
    static const uint8_t abc[32] = { 0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
                                     0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad };
    static const uint8_t two[32] = { 0x24, 0x8d, 0x6a, 0x61, 0xd2, 0x06, 0x38, 0xb8, 0xe5, 0xc0, 0x26, 0x93, 0x0c, 0x3e, 0x60, 0x39,
                                     0xa3, 0x3c, 0xe4, 0x59, 0x64, 0xff, 0x21, 0x67, 0xf6, 0xec, 0xed, 0xd4, 0x19, 0xdb, 0x06, 0xc1 };
    static const uint8_t empty[4] = { 0xe3, 0xb0, 0xc4, 0x42 };
    uint8_t d[32];
    yeye__sha256_of("abc", 3, d);
    CHECK(memcmp(d, abc, 32) == 0);
    yeye__sha256_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, d);
    CHECK(memcmp(d, two, 32) == 0);
    yeye__sha256_of("", 0, d);
    CHECK(memcmp(d, empty, 4) == 0);
    {
        /* yeye_info.model (v0.4.1): the published embedding, the float16
         * copy tools/eye_cam_fp16.py writes, and any other file */
        static const uint8_t pub[32] = { 0x5a, 0x1a, 0x11, 0x1e, 0x37, 0xf9, 0x7b, 0xd5, 0x0f, 0xcf, 0xfc,
                                         0xcb, 0xf6, 0x49, 0x8b, 0xf3, 0x77, 0x70, 0x0d, 0x27, 0xcd, 0x4e,
                                         0x3e, 0xa5, 0xbc, 0x5d, 0x23, 0x75, 0x41, 0xa3, 0xc7, 0x3a };
        static const uint8_t f16[32] = { 0x53, 0x34, 0x1c, 0x53, 0x2f, 0x61, 0x73, 0x7b, 0xbd, 0xd3, 0x31,
                                         0xa3, 0xec, 0x4e, 0x84, 0xb0, 0xd5, 0xa5, 0xdf, 0xd7, 0x81, 0xa9,
                                         0x1a, 0x80, 0x9a, 0x89, 0x3e, 0x66, 0xa4, 0x3b, 0x7b, 0x63 };
        /* v0.5.0: the float16-storage copy, the rigs' default */
        static const uint8_t f16w[32] = { 0x46, 0x32, 0x8f, 0x2b, 0xc9, 0x53, 0xe8, 0x70, 0xd7, 0x17, 0x59,
                                          0x18, 0x76, 0xa4, 0x57, 0x76, 0xfc, 0x4c, 0x55, 0x2c, 0xee, 0x4c,
                                          0xf0, 0xc1, 0x00, 0x83, 0xf2, 0x18, 0xa7, 0xe6, 0x51, 0x8c };
        yeye_info info;
        yeye__cam_model_name(pub, info.model, sizeof info.model);
        CHECK(strcmp(info.model, "eye-embedding@1.0.0") == 0);
        yeye__cam_model_name(f16, info.model, sizeof info.model);
        CHECK(strcmp(info.model, "eye-embedding@1.0.0+fp16") == 0);
        yeye__cam_model_name(f16w, info.model, sizeof info.model);
        CHECK(strcmp(info.model, "eye-embedding@1.0.0+fp16w") == 0);
        yeye__cam_model_name(abc, info.model, sizeof info.model);
        CHECK(strcmp(info.model, "sha256:ba7816bf8f01") == 0);
    }
}

/* --- the model bundle (v0.5.0) --- */

/* A ZIP archive of the members, laid out as tools/vendor_eye_cam.py's
 * (stored, no extra fields, 1980-01-01); method and flags as given, so a
 * test can make a member the reader must refuse. The CRCs are 0: the
 * reader checks SHA-256s, not CRCs. The caller frees it. */
typedef struct zb_mem { const char* name; const void* data; size_t len; unsigned method, flags; } zb_mem;
static void zb_put16(uint8_t* p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void zb_put32(uint8_t* p, uint32_t v) { zb_put16(p, v & 0xffffu); zb_put16(p + 2, v >> 16); }
static uint8_t* zb_build(const zb_mem* m, int n, const char* comment, size_t* out_len) {
    size_t total = 22 + (comment ? strlen(comment) : 0), off = 0, cd;
    size_t* lho = (size_t*)calloc((size_t)n + 1, sizeof *lho);
    uint8_t* p;
    int i;
    for (i = 0; i < n; i++) total += 30 + 46 + 2 * strlen(m[i].name) + m[i].len;
    p = (uint8_t*)calloc(1, total);
    for (i = 0; i < n; i++) {
        size_t nl = strlen(m[i].name);
        lho[i] = off;
        zb_put32(p + off, 0x04034b50u);
        zb_put16(p + off + 4, 20);
        zb_put16(p + off + 6, m[i].flags);
        zb_put16(p + off + 8, m[i].method);
        zb_put16(p + off + 12, 0x21);
        zb_put32(p + off + 18, (uint32_t)m[i].len);
        zb_put32(p + off + 22, (uint32_t)m[i].len);
        zb_put16(p + off + 26, (unsigned)nl);
        memcpy(p + off + 30, m[i].name, nl);
        if (m[i].len) memcpy(p + off + 30 + nl, m[i].data, m[i].len);
        off += 30 + nl + m[i].len;
    }
    cd = off;
    for (i = 0; i < n; i++) {
        size_t nl = strlen(m[i].name);
        zb_put32(p + off, 0x02014b50u);
        zb_put16(p + off + 4, 0x031e);
        zb_put16(p + off + 6, 20);
        zb_put16(p + off + 8, m[i].flags);
        zb_put16(p + off + 10, m[i].method);
        zb_put16(p + off + 14, 0x21);
        zb_put32(p + off + 20, (uint32_t)m[i].len);
        zb_put32(p + off + 24, (uint32_t)m[i].len);
        zb_put16(p + off + 28, (unsigned)nl);
        zb_put32(p + off + 38, 0x81a40000u);
        zb_put32(p + off + 42, (uint32_t)lho[i]);
        memcpy(p + off + 46, m[i].name, nl);
        off += 46 + nl;
    }
    zb_put32(p + off, 0x06054b50u);
    zb_put16(p + off + 8, (unsigned)n);
    zb_put16(p + off + 10, (unsigned)n);
    zb_put32(p + off + 12, (uint32_t)(off - cd));
    zb_put32(p + off + 16, (uint32_t)cd);
    if (comment) {
        zb_put16(p + off + 20, (unsigned)strlen(comment));
        memcpy(p + off + 22, comment, strlen(comment));
    }
    *out_len = total;
    free(lho);
    return p;
}

/* One manifest entry: its fields as JSON, the hash and size of data. */
static int mf_entry(char* out, size_t cap, const char* name, const char* role, const void* data, size_t len) {
    uint8_t d[32];
    char hx[65];
    yeye__sha256_of(data, len, d);
    yeye__cam_hex(d, 32, hx);
    if (role)
        return snprintf(out, cap, "{\"name\": \"%s\", \"role\": \"%s\", \"bytes\": %u, \"sha256\": \"%s\"}", name, role,
                        (unsigned)len, hx);
    return snprintf(out, cap, "{\"name\": \"%s\", \"bytes\": %u, \"sha256\": \"%s\"}", name, (unsigned)len, hx);
}

static const char g_fdet[] = "DET: a fake face detector", g_flm[] = "LM: a fake landmark model, longer",
                  g_femb[] = "EMB: a fake embedding", g_flic[] = "LICENSE: the text";

/* The standard test bundle: the manifest (with extra after its entries,
 * before the closing brackets) and the three fake models and a license;
 * patch, when given, edits the manifest text first. */
static uint8_t* bundle_std(const char* format, const char* extra, size_t* n) {
    char mf[4096], e[4][256];
    zb_mem m[5];
    mf_entry(e[0], sizeof e[0], "face_detector.onnx", "face_detector", g_fdet, sizeof g_fdet - 1);
    mf_entry(e[1], sizeof e[1], "face_landmarks.onnx", "face_landmarks", g_flm, sizeof g_flm - 1);
    mf_entry(e[2], sizeof e[2], "eye_embedding.onnx", "eye_embedding", g_femb, sizeof g_femb - 1);
    mf_entry(e[3], sizeof e[3], "LICENSE.txt", NULL, g_flic, sizeof g_flic - 1);
    snprintf(mf, sizeof mf, "{\"format\": \"%s\", \"name\": \"test\", \"files\": [%s, %s, %s, %s%s]}\n", format, e[0], e[1],
             e[2], e[3], extra ? extra : "");
    memset(m, 0, sizeof m);
    m[0].name = "manifest.json"; m[0].data = mf; m[0].len = strlen(mf);
    m[1].name = "face_detector.onnx"; m[1].data = g_fdet; m[1].len = sizeof g_fdet - 1;
    m[2].name = "face_landmarks.onnx"; m[2].data = g_flm; m[2].len = sizeof g_flm - 1;
    m[3].name = "eye_embedding.onnx"; m[3].data = g_femb; m[3].len = sizeof g_femb - 1;
    m[4].name = "LICENSE.txt"; m[4].data = g_flic; m[4].len = sizeof g_flic - 1;
    return zb_build(m, 5, NULL, n);
}

/* yeye__cam_bundle's verdict: "" when it takes the bundle, else its why. */
static const char* bundle_why(const uint8_t* p, size_t n) {
    static char why[256];
    size_t off[3], len[3];
    uint8_t sha[3][32];
    if (yeye__cam_bundle(p, n, off, len, sha, why, sizeof why) == 0) why[0] = '\0';
    return why;
}

/* An archive with these members, the manifest given whole. */
static const char* bundle_why_of(const char* manifest, const zb_mem* extra, int nx) {
    zb_mem m[8];
    size_t n;
    uint8_t* p;
    const char* w;
    int i;
    memset(m, 0, sizeof m);
    m[0].name = "manifest.json"; m[0].data = manifest; m[0].len = strlen(manifest);
    for (i = 0; i < nx; i++) m[1 + i] = extra[i];
    p = zb_build(m, 1 + nx, NULL, &n);
    w = bundle_why(p, n);
    free(p);
    return w;
}

static void unit_bundle(void) {
    size_t n, off[3], len[3], i, fo, fl;
    uint8_t sha[3][32], d[32], *p;
    char why[256], mf[8192], e[3][256];
    const char* w;
    zb_mem m[4];
    int k, ok_flips = 0;
    /* the standard bundle: each role's span and hash; a file without a
     * role (the license) checked and not used; an unknown role too */
    p = bundle_std(YEYE__CAM_BUNDLE_FORMAT, NULL, &n);
    CHECK(yeye__cam_bundle(p, n, off, len, sha, why, sizeof why) == 0);
    CHECK(len[0] == sizeof g_fdet - 1 && memcmp(p + off[0], g_fdet, len[0]) == 0);
    CHECK(len[1] == sizeof g_flm - 1 && memcmp(p + off[1], g_flm, len[1]) == 0);
    CHECK(len[2] == sizeof g_femb - 1 && memcmp(p + off[2], g_femb, len[2]) == 0);
    yeye__sha256_of(g_flm, sizeof g_flm - 1, d);
    CHECK(memcmp(sha[1], d, 32) == 0);
    CHECK(yeye__zip_find(p, n, "LICENSE.txt", &fo, &fl) == 0 && fl == sizeof g_flic - 1);
    CHECK(yeye__zip_find(p, n, "LICENSE", &fo, &fl) == 1);
    CHECK(yeye__zip_find(p, n, "LICENSE.txt.", &fo, &fl) == 1);
    /* every cut of it is refused, and no cut reads past its end (ASan) */
    for (i = 0; i < n; i++) CHECK(yeye__cam_bundle(p, i, off, len, sha, why, sizeof why) != 0);
    /* a flipped byte anywhere: refused, or taken with every span inside */
    for (i = 0; i < n; i++) {
        p[i] ^= 0x41;
        if (yeye__cam_bundle(p, n, off, len, sha, why, sizeof why) == 0) {
            ok_flips++;
            for (k = 0; k < 3; k++) CHECK(off[k] <= n && len[k] <= n - off[k]);
        }
        p[i] ^= 0x41;
    }
    printf("unit: bundle of %u bytes: every cut refused; %d of %u single flips still taken (fields it does not read)\n",
           (unsigned)n, ok_flips, (unsigned)n);
    free(p);
    p = bundle_std(YEYE__CAM_BUNDLE_FORMAT, ", {\"name\": \"LICENSE.txt\", \"role\": \"eye_embedding_fast\", \"bytes\": 17, "
                                            "\"sha256\": \"ef7a3e5cbd6a1ce7b9b1e20b4dbe0c2b02fd0e5d0fb5fd2bd7ef0b3ec4c3fc2a\"}",
                   &n);
    w = bundle_why(p, n);
    CHECK(strstr(w, "LICENSE.txt: its SHA-256 is not the manifest's") != NULL);
    free(p);
    {
        char ent[256];
        mf_entry(ent + 2, sizeof ent - 2, "LICENSE.txt", "eye_embedding_fast", g_flic, sizeof g_flic - 1);
        ent[0] = ',';
        ent[1] = ' ';
        p = bundle_std(YEYE__CAM_BUNDLE_FORMAT, ent, &n);
        CHECK(*bundle_why(p, n) == '\0');
        free(p);
        /* a second file of a role */
        mf_entry(ent + 2, sizeof ent - 2, "LICENSE.txt", "eye_embedding", g_flic, sizeof g_flic - 1);
        p = bundle_std(YEYE__CAM_BUNDLE_FORMAT, ent, &n);
        CHECK(strstr(bundle_why(p, n), "two files of role eye_embedding") != NULL);
        free(p);
    }
    /* another format, and a comment after the end record (taken) */
    p = bundle_std("ysp-eye-cam-models 2", NULL, &n);
    CHECK(strstr(bundle_why(p, n), "the format is not") != NULL);
    free(p);
    {
        zb_mem c[5];
        char mfs[4096], ee[4][256];
        mf_entry(ee[0], sizeof ee[0], "face_detector.onnx", "face_detector", g_fdet, sizeof g_fdet - 1);
        mf_entry(ee[1], sizeof ee[1], "face_landmarks.onnx", "face_landmarks", g_flm, sizeof g_flm - 1);
        mf_entry(ee[2], sizeof ee[2], "eye_embedding.onnx", "eye_embedding", g_femb, sizeof g_femb - 1);
        snprintf(mfs, sizeof mfs, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [%s, %s, %s]}", ee[0], ee[1], ee[2]);
        memset(c, 0, sizeof c);
        c[0].name = "manifest.json"; c[0].data = mfs; c[0].len = strlen(mfs);
        c[1].name = "face_detector.onnx"; c[1].data = g_fdet; c[1].len = sizeof g_fdet - 1;
        c[2].name = "face_landmarks.onnx"; c[2].data = g_flm; c[2].len = sizeof g_flm - 1;
        c[3].name = "eye_embedding.onnx"; c[3].data = g_femb; c[3].len = sizeof g_femb - 1;
        p = zb_build(c, 4, "a comment after the end record", &n);
        CHECK(*bundle_why(p, n) == '\0');
        free(p);
        /* compressed, encrypted: refused by name */
        c[3].method = 8;
        p = zb_build(c, 4, NULL, &n);
        CHECK(strstr(bundle_why(p, n), "eye_embedding.onnx: not a stored member") != NULL);
        free(p);
        c[3].method = 0;
        c[2].flags = 1;
        p = zb_build(c, 4, NULL, &n);
        CHECK(strstr(bundle_why(p, n), "face_landmarks.onnx: not a stored member") != NULL);
        free(p);
        c[2].flags = 0;
        /* a member the manifest names is missing */
        p = zb_build(c, 3, NULL, &n);
        CHECK(strstr(bundle_why(p, n), "eye_embedding.onnx: not a stored member") != NULL);
        free(p);
        /* no manifest */
        p = zb_build(c + 1, 3, NULL, &n);
        CHECK(strcmp(bundle_why(p, n), "no manifest.json") == 0);
        free(p);
        /* a model changed after its hash was written */
        c[1].data = "DET: a fake face detectoR";
        p = zb_build(c, 4, NULL, &n);
        CHECK(strstr(bundle_why(p, n), "face_detector.onnx: its SHA-256 is not the manifest's") != NULL);
        free(p);
        c[1].data = g_fdet;
        c[1].len--;
        p = zb_build(c, 4, NULL, &n);
        CHECK(strstr(bundle_why(p, n), "face_detector.onnx: 24 bytes, the manifest says 25") != NULL);
        free(p);
        c[1].len++;
        /* the local header's name differs from the central directory's */
        p = zb_build(c, 4, NULL, &n);
        CHECK(yeye__zip_find(p, n, "manifest.json", &fo, &fl) == 0);
        p[fo + fl + 30] = 'F';   /* face_detector.onnx's local name */
        CHECK(strstr(bundle_why(p, n), "face_detector.onnx: not a stored member") != NULL);
        free(p);
        /* not an archive at all; too short for an end record */
        CHECK(strcmp(bundle_why((const uint8_t*)mfs, strlen(mfs)), "not a ZIP archive of stored members") == 0);
        CHECK(strcmp(bundle_why((const uint8_t*)"PK\x05\x06", 4), "not a ZIP archive of stored members") == 0);
    }
    /* the manifest's fields, one fault each */
    memset(m, 0, sizeof m);
    m[0].name = "face_detector.onnx"; m[0].data = g_fdet; m[0].len = sizeof g_fdet - 1;
    m[1].name = "face_landmarks.onnx"; m[1].data = g_flm; m[1].len = sizeof g_flm - 1;
    m[2].name = "eye_embedding.onnx"; m[2].data = g_femb; m[2].len = sizeof g_femb - 1;
    mf_entry(e[0], sizeof e[0], "face_detector.onnx", "face_detector", g_fdet, sizeof g_fdet - 1);
    mf_entry(e[1], sizeof e[1], "face_landmarks.onnx", "face_landmarks", g_flm, sizeof g_flm - 1);
    mf_entry(e[2], sizeof e[2], "eye_embedding.onnx", "eye_embedding", g_femb, sizeof g_femb - 1);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [%s, %s]}", e[0], e[1]);
    CHECK(strcmp(bundle_why_of(mf, m, 3), "manifest.json: no file of role eye_embedding") == 0);
    CHECK(strcmp(bundle_why_of("{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\"}", m, 3), "manifest.json: no files") == 0);
    CHECK(strstr(bundle_why_of("{\"files\": []}", m, 3), "the format is not") != NULL);
    CHECK(strstr(bundle_why_of("{\"format\": 1, \"files\": []}", m, 3), "the format is not") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [%s, %s, %s", e[0], e[1], e[2]);
    CHECK(strcmp(bundle_why_of(mf, m, 3), "manifest.json: malformed JSON") == 0);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [%s, 7]}", e[0]);
    CHECK(strstr(bundle_why_of(mf, m, 3), "file 2 has no name") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"\", \"bytes\": 1}]}");
    CHECK(strstr(bundle_why_of(mf, m, 3), "file 1 has no name") != NULL);
    {
        /* a name of 128 characters would be cut to the 127 the reader
         * holds: refused, not matched against a shorter member */
        char longn[160];
        memset(longn, 'a', 128);
        longn[128] = '\0';
        snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"%s\"}]}", longn);
        CHECK(strstr(bundle_why_of(mf, m, 3), "file 1 has no name") != NULL);
        longn[127] = '\0';
        snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"%s\"}]}", longn);
        CHECK(strstr(bundle_why_of(mf, m, 3), "has no sha256") != NULL);
    }
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"x\", \"bytes\": 1, "
                            "\"sha256\": \"%064d\"}]}", 7);
    CHECK(strstr(bundle_why_of(mf, m, 3), "x: not a stored member") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"x\", \"bytes\": 1, "
                            "\"sha256\": \"%063d\"}]}", 7);
    CHECK(strstr(bundle_why_of(mf, m, 3), "x has no sha256 of 64 hex digits") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"x\", \"bytes\": 1, "
                            "\"sha256\": \"%065d\"}]}", 7);
    CHECK(strstr(bundle_why_of(mf, m, 3), "x has no sha256 of 64 hex digits") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"x\", \"bytes\": 1, "
                            "\"sha256\": \"%063dg\"}]}", 7);
    CHECK(strstr(bundle_why_of(mf, m, 3), "x has no sha256 of 64 hex digits") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"x\", \"bytes\": -1, "
                            "\"sha256\": \"%064d\"}]}", 7);
    CHECK(strstr(bundle_why_of(mf, m, 3), "x has no bytes") != NULL);
    snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [{\"name\": \"x\", "
                            "\"sha256\": \"%064d\"}]}", 7);
    CHECK(strstr(bundle_why_of(mf, m, 3), "x has no bytes") != NULL);
    {
        /* 33 entries (without a role, so none is a second of its role) */
        char nr[256];
        size_t q = (size_t)snprintf(mf, sizeof mf, "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": [");
        mf_entry(nr, sizeof nr, "face_detector.onnx", NULL, g_fdet, sizeof g_fdet - 1);
        for (k = 0; k < 33; k++) q += (size_t)snprintf(mf + q, sizeof mf - q, "%s%s", k ? ", " : "", nr);
        snprintf(mf + q, sizeof mf - q, "]}");
        CHECK(strcmp(bundle_why_of(mf, m, 3), "manifest.json: over 32 files") == 0);
    }
    {
        /* a manifest over 64 KB */
        char* big = (char*)malloc(70000);
        memset(big, ' ', 69999);
        big[69999] = '\0';
        {
            static const char head[] = "{\"format\": \"" YEYE__CAM_BUNDLE_FORMAT "\", \"files\": []}";
            memcpy(big, head, sizeof head - 1);
        }
        CHECK(strcmp(bundle_why_of(big, m, 3), "manifest.json is over 64 KB") == 0);
        free(big);
    }
    /* the archive's own structure: the end record's counts and offsets */
    p = bundle_std(YEYE__CAM_BUNDLE_FORMAT, NULL, &n);
    {
        uint8_t* q = p + n - 22;
        uint8_t keep[22];
        memcpy(keep, q, 22);
        zb_put16(q + 4, 1);   /* another disk */
        CHECK(strcmp(bundle_why(p, n), "not a ZIP archive of stored members") == 0);
        memcpy(q, keep, 22);
        zb_put16(q + 8, 4);   /* entries on this disk differ from the total */
        CHECK(strcmp(bundle_why(p, n), "not a ZIP archive of stored members") == 0);
        memcpy(q, keep, 22);
        zb_put32(q + 16, (uint32_t)n);   /* the central directory after the end */
        CHECK(strcmp(bundle_why(p, n), "not a ZIP archive of stored members") == 0);
        memcpy(q, keep, 22);
        zb_put32(q + 12, yeye__zle32(keep + 12) + 1);   /* one byte too long */
        CHECK(strcmp(bundle_why(p, n), "not a ZIP archive of stored members") == 0);
        memcpy(q, keep, 22);
        zb_put16(q + 20, 1);   /* a comment the file does not have */
        CHECK(strcmp(bundle_why(p, n), "not a ZIP archive of stored members") == 0);
        memcpy(q, keep, 22);
        CHECK(*bundle_why(p, n) == '\0');
    }
    free(p);
    {
        /* the last member's sizes run 4 bytes into the central directory
         * (its signature), and the manifest names those bytes and their
         * hash: the data must end before the directory */
        char lic4[64], ent[256];
        uint32_t cdo;
        memcpy(lic4, g_flic, sizeof g_flic - 1);
        memcpy(lic4 + sizeof g_flic - 1, "PK\x01\x02", 4);
        mf_entry(ent + 2, sizeof ent - 2, "LICENSE.txt", NULL, lic4, sizeof g_flic - 1 + 4);
        ent[0] = ',';
        ent[1] = ' ';
        p = bundle_std(YEYE__CAM_BUNDLE_FORMAT, ent, &n);
        CHECK(strstr(bundle_why(p, n), "LICENSE.txt: 17 bytes, the manifest says 21") != NULL);
        cdo = yeye__zle32(p + n - 22 + 16);
        for (i = cdo; i + 46 <= n - 22; i += 46 + yeye__zle16(p + i + 28)) {
            if (yeye__zle16(p + i + 28) == 11 && memcmp(p + i + 46, "LICENSE.txt", 11) == 0) {
                zb_put32(p + i + 20, (uint32_t)(sizeof g_flic - 1 + 4));
                zb_put32(p + i + 24, (uint32_t)(sizeof g_flic - 1 + 4));
            }
        }
        CHECK(strstr(bundle_why(p, n), "LICENSE.txt: not a stored member") != NULL);
        free(p);
    }
}

/* The face pipeline's geometry with no model: anchors, the decode of a
 * planted box, the landmark rectangle and the projection's inverse. */
static void unit_face(void) {
    static yeye__cam_net nt;
    yeye__cam_rect r;
    float sc, lm[3 * YEYE__CAM_NLM], raw[3 * YEYE__CAM_NLM];
    int i;
    yeye__cam_anchors(nt.anchors);
    CHECK(nt.anchors[0] == 1.0f / 32 && nt.anchors[1] == 1.0f / 32 && nt.anchors[2 * 511] == 31.0f / 32);
    CHECK(nt.anchors[2 * 512] == 1.0f / 16 && nt.anchors[2 * 895] == 15.0f / 16 && nt.anchors[2 * 895 + 1] == 15.0f / 16);
    /* no score over 0.5: no face */
    for (i = 0; i < YEYE__CAM_DET_N; i++) nt.det_score[i] = -3.0f;
    memset(nt.det_box, 0, sizeof nt.det_box);
    CHECK(yeye__cam_decode(&nt, 640, 480, &r, &sc) == 0);
    /* one box at anchor 600 (the 8 x 8 grid), 32 tensor pixels square, the
     * eyes level: a square face in the letterbox, upright */
    nt.det_score[600] = 4.0f;
    nt.det_box[16 * 600 + 2] = 32.0f;
    nt.det_box[16 * 600 + 3] = 32.0f;
    nt.det_box[16 * 600 + 4] = -8.0f;  /* eye 0 */
    nt.det_box[16 * 600 + 6] = 8.0f;   /* eye 1 */
    CHECK(yeye__cam_decode(&nt, 640, 480, &r, &sc) == 1);
    CHECK(fabsf(sc - 1.0f / (1.0f + expf(-4.0f))) < 1e-6f);
    {
        /* the anchor's center in the tensor, letterboxed 640 x 480 in 640 x 640 */
        float ax = nt.anchors[1200], ay = nt.anchors[1201];
        CHECK(fabsf(r.cx - ax) < 1e-5f);
        CHECK(fabsf(r.cy - ((ay - 0.5f) * 640.0f + 240.0f) / 480.0f) < 1e-5f);
        CHECK(fabsf(r.w - 0.25f * 1.5f) < 1e-5f && fabsf(r.h - 0.25f * 1.5f * 640.0f / 480.0f) < 1e-5f);
        CHECK(fabsf(r.rot) < 1e-6f);
    }
    /* a second, weaker box over it pulls the average by its score */
    nt.det_score[601] = 0.0f;  /* 0.5: kept */
    nt.det_box[16 * 601 + 0] = 4.0f;
    nt.det_box[16 * 601 + 2] = 32.0f;
    nt.det_box[16 * 601 + 3] = 32.0f;
    {
        yeye__cam_rect r2;
        float w0 = 1.0f / (1.0f + expf(-4.0f)), w1 = 0.5f;
        CHECK(yeye__cam_decode(&nt, 640, 480, &r2, &sc) == 1);
        CHECK(fabsf(r2.cx - (r.cx + 4.0f / 128.0f * w1 / (w0 + w1))) < 1e-5f);
    }
    /* the eyes tilted 45 degrees (eye 1 lower in the frame; the letterbox
     * keeps pixels square): rotation +45 */
    nt.det_score[601] = -9.0f;
    nt.det_box[16 * 600 + 7] = 16.0f;
    CHECK(yeye__cam_decode(&nt, 640, 480, &r, &sc) == 1);
    CHECK(fabsf(r.rot - (float)YEYE__CAM_PI / 4) < 1e-4f);
    /* a best box of no width, or NaN, is no face (its rectangle would be NaN) */
    nt.det_box[16 * 600 + 2] = -32.0f;
    CHECK(yeye__cam_decode(&nt, 640, 480, &r, &sc) == 0);
    nt.det_box[16 * 600 + 2] = NAN;
    CHECK(yeye__cam_decode(&nt, 640, 480, &r, &sc) == 0);
    nt.det_box[16 * 600 + 2] = 32.0f;
    nt.det_box[16 * 600 + 7] = NAN;
    CHECK(yeye__cam_decode(&nt, 640, 480, &r, &sc) == 0);
    nt.det_box[16 * 600 + 7] = 16.0f;
    /* the projection: a rotated rectangle's corners in model pixels land on
     * its corners in the frame */
    r.cx = 0.5f; r.cy = 0.4f; r.w = 0.3f; r.h = 0.4f; r.rot = 0.0f;
    for (i = 0; i < YEYE__CAM_NLM; i++) { raw[3 * i] = 128.0f; raw[3 * i + 1] = 128.0f; raw[3 * i + 2] = 0.0f; }
    raw[0] = 0.0f; raw[1] = 0.0f;
    raw[3] = 256.0f; raw[4] = 256.0f;
    yeye__cam_project(raw, &r, lm);
    CHECK(fabsf(lm[0] - 0.35f) < 1e-6f && fabsf(lm[1] - 0.2f) < 1e-6f && fabsf(lm[3] - 0.65f) < 1e-6f && fabsf(lm[4] - 0.6f) < 1e-6f);
    CHECK(fabsf(lm[6] - 0.5f) < 1e-6f && fabsf(lm[7] - 0.4f) < 1e-6f);
    /* turned a quarter: the model's top left lands at the rectangle's top right */
    r.rot = (float)YEYE__CAM_PI / 2;
    yeye__cam_project(raw, &r, lm);
    CHECK(fabsf(lm[0] - 0.65f) < 1e-6f && fabsf(lm[1] - 0.2f) < 1e-6f);
    r.rot = 0.0f;
    /* the next rectangle: the landmarks' box, square in pixels, 1.5 times */
    for (i = 0; i < YEYE__CAM_NLM; i++) { lm[3 * i] = 0.5f; lm[3 * i + 1] = 0.5f; }
    lm[3 * 10] = 0.4f; lm[3 * 11] = 0.6f;          /* x from 0.4 to 0.6: 128 px of 640 */
    lm[3 * 12 + 1] = 0.45f; lm[3 * 13 + 1] = 0.55f; /* y: 48 px of 480 */
    lm[3 * 33] = 0.45f; lm[3 * 263] = 0.55f;        /* level eyes */
    yeye__cam_lm_rect(lm, 640, 480, &r);
    CHECK(fabsf(r.cx - 0.5f) < 1e-6f && fabsf(r.cy - 0.5f) < 1e-6f && fabsf(r.rot) < 1e-6f);
    CHECK(fabsf(r.w - 0.3f) < 1e-6f && fabsf(r.h - 0.4f) < 1e-6f);
}

/* The warp against a direct bilinear sample on the 1/32 grid, and its two
 * borders. */
static void unit_warp(void) {
    static uint8_t rgb[40 * 30 * 3];
    static float out[3 * 16 * 16];
    yeye__cam_img im = img_of(rgb, 40, 30, 40 * 3, 3, 0, 1, 2);
    int i, x, y;
    for (y = 0; y < 30; y++)
        for (x = 0; x < 40; x++) { rgb[3 * (y * 40 + x)] = (uint8_t)(x * 6); rgb[3 * (y * 40 + x) + 1] = (uint8_t)(y * 8); rgb[3 * (y * 40 + x) + 2] = 200; }
    /* identity: 16 x 16 out of the 16 x 16 at (8, 4), no rotation */
    yeye__cam_warp(&im, 16.0, 12.0, 16.0, 16.0, 0.0, 16, 0, 1.0f, 0.0f, out);
    for (y = 0; y < 16; y++)
        for (x = 0; x < 16; x++) {
            CHECK(out[y * 16 + x] == (float)((8 + x) * 6));
            CHECK(out[256 + y * 16 + x] == (float)((4 + y) * 8));
        }
    /* half a pixel right: the mean of two neighbors, rounded half up */
    yeye__cam_warp(&im, 16.5, 12.0, 16.0, 16.0, 0.0, 16, 0, 1.0f, 0.0f, out);
    CHECK(out[0] == (float)(8 * 6 + 3));
    /* out of the frame: zeros, or the edge's value */
    yeye__cam_warp(&im, -100.0, 12.0, 16.0, 16.0, 0.0, 16, 0, 1.0f, 0.0f, out);
    for (i = 0; i < 3 * 256; i++) CHECK(out[i] == 0.0f);
    yeye__cam_warp(&im, -100.0, 12.0, 16.0, 16.0, 0.0, 16, 1, 1.0f, 0.0f, out);
    CHECK(out[0] == 0.0f && out[512] == 200.0f && out[256 + 5 * 16] == (float)(9 * 8));
    /* a NaN or huge center is out of the frame too, not pixel (0, 0) */
    yeye__cam_warp(&im, NAN, 12.0, 16.0, 16.0, 0.0, 16, 0, 1.0f, 0.0f, out);
    for (i = 0; i < 3 * 256; i++) CHECK(out[i] == 0.0f);
    yeye__cam_warp(&im, 16.0, 1e300, 16.0, 16.0, 0.0, 16, 0, 1.0f, 0.0f, out);
    for (i = 0; i < 3 * 256; i++) CHECK(out[i] == 0.0f);
    /* a rotation by 90 degrees: the frame's y ramp runs along the output's
     * x, and its x ramp backward along the output's y */
    yeye__cam_warp(&im, 20.0, 15.0, 16.0, 16.0, YEYE__CAM_PI / 2, 16, 0, 1.0f, 0.0f, out);
    CHECK(out[256 + 0 * 16 + 3] == out[256 + 15 * 16 + 3] && out[256 + 3 * 16 + 0] < out[256 + 3 * 16 + 15]);
    CHECK(out[0 * 16 + 3] > out[15 * 16 + 3] && out[3 * 16 + 0] == out[3 * 16 + 15]);
    /* the scale and offset */
    yeye__cam_warp(&im, 16.0, 12.0, 16.0, 16.0, 0.0, 16, 0, 2.0f / 255.0f, -1.0f, out);
    CHECK(fabsf(out[512] - (200.0f * 2.0f / 255.0f - 1.0f)) < 1e-6f);
}

static float max_diff(const float* a, const float* b) {
    float m = 0.0f;
    int i;
    for (i = 0; i < 3 * YEYE__CAM_NLM; i++) if (fabsf(a[i] - b[i]) > m) m = fabsf(a[i] - b[i]);
    return m;
}

/* The smoothing filter: a still face stays put; the first frame passes as
 * it is; a reset forgets. */
static void unit_smooth(void) {
    static yeye__cam_smooth sm;
    static float lm[3 * YEYE__CAM_NLM], base[3 * YEYE__CAM_NLM];
    int i, f;
    for (i = 0; i < YEYE__CAM_NLM; i++) { base[3 * i] = 0.3f + 0.4f * (i % 20) / 20.0f; base[3 * i + 1] = 0.3f + 0.4f * (i / 20) / 24.0f; base[3 * i + 2] = 0.0f; }
    yeye__cam_smooth_reset(&sm);
    memcpy(lm, base, sizeof lm);
    yeye__cam_smooth_apply(&sm, lm, 640, 480, 1000000);
    CHECK(max_diff(lm, base) < 1e-6f);
    /* a 1-pixel jitter at 30 Hz is damped: the output moves less than the input */
    for (f = 1; f < 30; f++) {
        memcpy(lm, base, sizeof lm);
        lm[0] += (f & 1 ? 1.0f : -1.0f) / 640.0f;
        yeye__cam_smooth_apply(&sm, lm, 640, 480, 1000000 + (int64_t)f * 33333333);
        CHECK(fabsf(lm[0] - base[0]) * 640.0f < 0.5f);
    }
    /* a step of 40 pixels is followed fast (beta 80): most of it in a frame */
    memcpy(lm, base, sizeof lm);
    for (i = 0; i < YEYE__CAM_NLM; i++) lm[3 * i] += 40.0f / 640.0f;
    yeye__cam_smooth_apply(&sm, lm, 640, 480, 1000000 + 30LL * 33333333);
    CHECK((lm[0] - base[0]) * 640.0f > 20.0f);
    /* a time that does not advance gives the input back */
    memcpy(lm, base, sizeof lm);
    yeye__cam_smooth_apply(&sm, lm, 640, 480, 1000000 + 30LL * 33333333);
    CHECK(memcmp(lm, base, sizeof lm) == 0);
    /* a new frame size resets */
    memcpy(lm, base, sizeof lm);
    lm[0] += 0.1f;
    yeye__cam_smooth_apply(&sm, lm, 320, 240, 1000000 + 31LL * 33333333);
    CHECK(fabsf(lm[0] - (base[0] + 0.1f)) < 1e-6f);
}

/* --- the reader's side without a runtime: the calibration on a fake clock,
 *     the mailbox, the histograms, the probe --- */

/* A feed as the reader sees it: the feeder's gap check, then fed. */
static void cam_feed_at(yeye__camb_t* b, int64_t t) {
    yeye__cam_feed_gap(b, t);
    b->fed++;
}

/* The GAP records in g_ring since the last call; the newest's two times. */
static int gap_records(int64_t* gw) {
    static yrt_event ev[256];
    int m, i, k = 0;
    while ((m = yrt_ring_drain(&g_ring, ev, 256)) > 0)
        for (i = 0; i < m; i++)
            if (ev[i].source == YRT_SRC_EYE && ev[i].kind == YEYE_REC_GAP) {
                gw[0] = ev[i].u.i64[0];
                gw[1] = ev[i].u.i64[1];
                k++;
            }
    return k;
}

static int64_t g_fake_t;
static int64_t fake_now(void* ctx) { (void)ctx; return g_fake_t; }
static yeye_tracker g_ce;
static float g_dir[2][128];   /* the embedding's directions for x and y */

/* A fake subject: the embedding encodes the gaze (gx, gy in 0..1). */
static void cal_emb(float gx, float gy, uint32_t* rng, float* emb) {
    int j;
    for (j = 0; j < 128; j++) {
        *rng = *rng * 1664525u + 1013904223u;
        emb[j] = 4.0f * (gx - 0.5f) * g_dir[0][j] + 4.0f * (gy - 0.5f) * g_dir[1][j] +
                 0.01f * ((float)(*rng >> 8) / 16777216.0f - 0.5f);
    }
}

typedef struct cal_log { int64_t t; int ok; } cal_log;
static int g_nan_emb, g_nan_w;   /* every n-th frame: a NaN embedding, a NaN weight */
/* v0.6.0: the display shows each target g_onset_ns after the poll that saw
 * it; with g_report, its onset goes to yeye__cam_cal_shown() 10 ms later
 * (the flip record), and g_shown_fl keeps what it answered. Before each
 * new target, g_pend counts the last target's record still waiting for its
 * frames. g_cal_x, g_cal_y: the drift check's point; g_aim_dx: where the
 * subject looks, px right of the target */
static int64_t g_onset_ns, g_onset_at[YEYE__CAM_PTS];
static int g_report, g_pend;
static uint32_t g_shown_fl[YEYE__CAM_PTS];
static float g_cal_x, g_cal_y, g_aim_dx;

/* Runs one procedure at 100 frames a second with a 30 ms camera latency;
 * the subject looks at the shown target from 20 ms after it appears (and,
 * with bad >= 0, at the screen's center for that target). Frames without a
 * face on targets >= faces_from (by index). Returns the RESULT's cal. */
static int cal_run(yeye_tracker* e, int what, int faces_upto, int bad, yeye_cal* res, cal_log* lg, int* nlog,
                   uint32_t* shown) {
    yeye__camb_t* b = yeye__camb(e);
    yeye__item items[YEYE__CAM_RING];
    float hx[64], hy[64];
    int64_t ht[64];
    int nh = 0, step, idx_shown = -1;
    uint32_t rng = 12345u, seq = 0, report_seq = 0;
    *shown = 0;
    *nlog = 0;
    g_pend = 0;
    if (yeye__cam_cal(e, YEYE__CAL_START, what, g_cal_x, g_cal_y) != YEYE_OK) return -1;
    for (step = 0; step < 4000; step++) {
        yeye_cal c;
        int64_t tc;
        memset(&c, 0, sizeof c);
        g_fake_t += YRT_MS(10);
        yeye__cam_cal_poll(e, &c);
        if (c.state == YEYE_CAL_RESULT) {
            /* the frame captured after the last window ends the wait */
            CHECK(g_fake_t <= b->proc.cap0[b->proc.n - 1] + b->cd.capture_ns + YRT_MS(60));
            *res = c;
            return 0;
        }
        if (c.state == YEYE_CAL_TARGET && c.visible && c.target_seq != seq) {
            int64_t w0 = 0, w1 = 0;
            uint32_t fr = 0;
            if (seq > 0 && yeye__cam_cal_target(e, seq, &w0, &w1, &fr) == YEYE__PENDING) g_pend++;
            seq = c.target_seq;
            (*shown)++;
            idx_shown++;
            if (idx_shown < YEYE__CAM_PTS) g_onset_at[idx_shown] = g_fake_t + g_onset_ns;
            report_seq = seq;
            if (nh < 64) {
                ht[nh] = g_fake_t + g_onset_ns + YRT_MS(20);
                hx[nh] = (c.x + g_aim_dx) / e->d.screen_w;
                hy[nh] = c.y / e->d.screen_h;
                nh++;
            }
        }
        if (g_report && report_seq && idx_shown < YEYE__CAM_PTS && g_fake_t >= g_onset_at[idx_shown] + YRT_MS(10)) {
            g_shown_fl[idx_shown] = yeye__cam_cal_shown(e, report_seq, g_onset_at[idx_shown]);
            report_seq = 0;
        }
        /* the frame captured 30 ms ago, done now */
        tc = g_fake_t - YRT_MS(30);
        {
            uint32_t head = b->r_head;
            yeye__cam_res* r = &b->ring[head % YEYE__CAM_RING];
            int k, at = -1;
            float gx = 0.5f, gy = 0.5f;
            for (k = 0; k < nh; k++)
                if (ht[k] <= tc) at = k;
            if (at >= 0 && at != bad) { gx = hx[at]; gy = hy[at]; }
            memset(r, 0, sizeof *r);
            r->t_ns = tc;
            r->fed_ns = r->taken_ns = tc + YRT_MS(5);
            r->done_ns = g_fake_t;
            r->seq = ++b->wseq;
            r->face = 1;
            r->strip_ok = at < faces_upto;
            r->presence = 0.9f;
            r->cal_weight = r->strip_ok ? 0.5f + 0.4f * (float)((step * 7) % 10) / 10.0f : NAN;
            cal_emb(gx, gy, &rng, r->emb);
            if (g_nan_emb && step % g_nan_emb == 0) r->emb[step % 128] = NAN;
            if (g_nan_w && step % g_nan_w == 0) r->cal_weight = NAN;
            b->r_head = head + 1u;
            if (*nlog < 4000) {
                lg[*nlog].t = tc;
                lg[*nlog].ok = r->strip_ok && !(g_nan_emb && step % g_nan_emb == 0);
                (*nlog)++;
            }
        }
        if (yeye__cam_read(e, items, YEYE__CAM_RING) != 1) return -2;
        /* the worker, between frames */
        yeye__cam_fit_run(e);
    }
    return -3;
}

/* v0.6.0: the windows from the onset. The display shows a target 30 ms
 * after the poll that saw it and the subject looks there 20 ms later; with
 * settle_ns 20 ms, a window from the reader's move takes 3 frames of the
 * subject still on the last target, one from the onset none. */
static void unit_onset(yeye_tracker* e) {
    static cal_log lg[4000];
    yeye__camb_t* b = yeye__camb(e);
    yeye_cal res;
    int nlog, k;
    uint32_t shown;
    float err_reader;
    b->cd.settle_ns = YRT_MS(20);
    g_onset_ns = YRT_MS(30);
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    err_reader = res.err_mean;
    for (k = 0; k < 9; k++) CHECK((k == 0 || b->proc.cap0[k] == g_onset_at[k] - g_onset_ns + YRT_MS(20)) && b->proc.pt_rows[k] == 20);
    /* each target's record waited for the frames still in the pipeline */
    CHECK(g_pend == 8);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    g_report = 1;
    memset(g_shown_fl, 0, sizeof g_shown_fl);
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: onsets 30 ms after the poll, settle 20 ms: validation %.2f deg from the reader's move, %.2f from the "
           "onset\n", (double)err_reader, (double)res.err_mean);
    CHECK(shown == 9 && res.result == 0 && err_reader > 0.5f && res.err_mean < 0.2f);
    for (k = 0; k < 9; k++) {
        int64_t w0 = 0, w1 = 0;
        uint32_t fr = 0;
        CHECK(g_shown_fl[k] == YEYE_TGT_MOVED && b->proc.cap0[k] == g_onset_at[k] + YRT_MS(20) && b->proc.pt_rows[k] == 20);
        /* the record's window and frames, final once the procedure ended */
        CHECK(yeye__cam_cal_target(e, (uint32_t)k + 1, &w0, &w1, &fr) == YEYE_OK);
        CHECK(w0 == b->proc.cap0[k] && w1 == w0 + b->cd.capture_ns && fr == 20u);
    }
    {
        int64_t w0 = -1, w1 = -1;
        uint32_t fr = 7;
        CHECK(yeye__cam_cal_target(e, 10, &w0, &w1, &fr) == YEYE_OK && w0 == -1 && w1 == -1 && fr == 7);
        CHECK(yeye__cam_cal_target(e, 0, &w0, &w1, &fr) == YEYE_OK && w0 == -1);
    }
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    /* settle 0: the window took a frame before the onset came: kept */
    b->cd.settle_ns = 0;
    memset(g_shown_fl, 0, sizeof g_shown_fl);
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    for (k = 0; k < 9; k++) CHECK(g_shown_fl[k] == YEYE_TGT_KEPT && b->proc.cap0[k] < g_onset_at[k]);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    g_report = 0;
    g_onset_ns = 0;
    b->cd.settle_ns = YRT_MS(100);
    /* an accept started the capture: kept; another target, or none: kept */
    {
        yeye_cal c;
        int64_t cap;
        memset(&c, 0, sizeof c);
        CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_VALIDATE, 0, 0) == YEYE_OK);
        yeye__cam_cal_poll(e, &c);
        CHECK(c.state == YEYE_CAL_TARGET && c.target_seq == 1);
        CHECK(yeye__cam_cal_shown(e, 2, g_fake_t) == YEYE_TGT_KEPT);
        CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_OK && b->proc.cap0[0] == g_fake_t);
        cap = b->proc.cap0[0];
        CHECK(yeye__cam_cal_shown(e, 1, g_fake_t + YRT_MS(5)) == YEYE_TGT_KEPT && b->proc.cap0[0] == cap);
        yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
        CHECK(yeye__cam_cal_shown(e, 1, g_fake_t) == YEYE_TGT_KEPT);
    }
}

/* v0.6.0: the drift check, on the map unit_cal kept. */
static void unit_drift(yeye_tracker* e) {
    static cal_log lg[4000];
    yeye__camb_t* b = yeye__camb(e);
    yeye__item items[YEYE__CAM_RING];
    yeye_cal res;
    int nlog;
    uint32_t shown, rng = 5u;
    float gx0;
    /* the point: finite, within 1e7 px */
    CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_DRIFT, NAN, 0) == YEYE_ERR_ARG);
    CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_DRIFT, 0, 2e7f) == YEYE_ERR_ARG);
    /* the subject looks 40 px right of (600, 200): 0.8 degree at 50 px a
     * degree; an offset of -40 px */
    g_cal_x = 600.0f;
    g_cal_y = 200.0f;
    g_aim_dx = 40.0f;
    CHECK(cal_run(e, YEYE_CAL_DRIFT, 99, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: drift check, 40 px right: %s\n", res.message);
    CHECK(shown == 1 && b->proc.n == 1 && b->proc.tx[0] == 600.0f && b->proc.ty[0] == 200.0f && b->proc.grid == NULL);
    CHECK(res.state == YEYE_CAL_RESULT && res.result == 0 && fabsf(res.err_mean - 0.8f) < 0.2f && res.err_max != res.err_max);
    CHECK(strstr(res.message, "drift check: 20 frames") != NULL && b->proc.pt_rows[0] == 20);
    CHECK(fabsf(b->proc.new_dx + 40.0f) < 8.0f && fabsf(b->proc.new_dy) < 8.0f);
    /* RESULT: not in use yet */
    {
        yeye__cam_res* r = &b->ring[b->r_head % YEYE__CAM_RING];
        memset(r, 0, sizeof *r);
        r->t_ns = g_fake_t;
        r->strip_ok = 1;
        r->cal_weight = 0.7f;
        cal_emb(0.6f, 0.4f, &rng, r->emb);
        b->r_head++;
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 1);
        gx0 = items[0].s.x[0];
        CHECK(b->off_x == 0.0f && fabsf(gx0 - 600.0f) < 10.0f);
    }
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_OK);
    CHECK(b->off_x == b->proc.new_dx && b->off_y == b->proc.new_dy);
    {
        yeye__cam_res* r = &b->ring[b->r_head % YEYE__CAM_RING];
        uint32_t rng2 = 5u;
        memset(r, 0, sizeof *r);
        r->t_ns = g_fake_t;
        r->strip_ok = 1;
        r->cal_weight = 0.7f;
        cal_emb(0.6f, 0.4f, &rng2, r->emb);
        b->r_head++;
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 1);
        printf("unit: the gaze at (600, 200) before the drift check's offset %.1f px, after %.1f px\n", (double)gx0,
               (double)items[0].s.x[0]);
        CHECK(fabsf(items[0].s.x[0] - (gx0 + b->off_x)) < 0.01f);
    }
    /* a second check on the same gaze: the error under the offset is small
     * now, and its offset replaces the first (it does not add) */
    CHECK(cal_run(e, YEYE_CAL_DRIFT, 99, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: drift check again: %s\n", res.message);
    CHECK(res.result == 0 && res.err_mean < 0.2f && fabsf(b->proc.new_dx - b->off_x) < 1.0f);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    /* a check with another offset, discarded: the offset in use stays */
    {
        float ox = b->off_x, oy = b->off_y;
        g_aim_dx = 0.0f;
        CHECK(cal_run(e, YEYE_CAL_DRIFT, 99, -1, &res, lg, &nlog, &shown) == 0);
        CHECK(res.result == 0 && fabsf(b->proc.new_dx) < 8.0f);
        CHECK(yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0) == YEYE_OK && b->off_x == ox && b->off_y == oy);
        g_aim_dx = 40.0f;
    }
    /* no frame with gaze: result -1, not kept, the offset stays */
    {
        float ox = b->off_x;
        CHECK(cal_run(e, YEYE_CAL_DRIFT, 0, -1, &res, lg, &nlog, &shown) == 0);
        CHECK(res.result == -1 && strstr(res.message, "no frame with gaze") != NULL);
        CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_ERR_TRACKER && b->off_x == ox);
    }
    /* a validation runs under the offset: the subject 40 px right of each
     * target reads as on it */
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: validation 40 px right, under the offset: %s\n", res.message);
    CHECK(res.result == 0 && res.err_mean < 0.2f);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    g_aim_dx = 0.0f;
    g_cal_x = g_cal_y = 0.0f;
    /* a kept calibration clears it */
    CHECK(cal_run(e, YEYE_CAL_CALIBRATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    CHECK(res.result == 0 && b->off_x != 0.0f);
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_OK && b->off_x == 0.0f && b->off_y == 0.0f);
}

/* v0.12.1: a stall from a look at the feed count after the clock read,
 * and a feed timed by a clock read after the look that saw it. Until
 * v0.12.0 the reader looked, then read the clock: a reader stalled between
 * the two, while the caller fed frames, counted a stall and wrote a
 * "stall" text. The first fix read the clock, then looked, and timed a
 * moved count by that clock: a stall between the two put the feeds at the
 * old time, and the next step counted the stall. so_now's modes: 1 feeds
 * a frame and moves the clock 2 s, past the 1 s threshold, before it
 * returns (the first half, cam-166); 2 returns the time, then feeds 60
 * frames and moves the clock 2 s (the second half, cam-167); 3 returns a
 * time 2 s on, past the threshold, then feeds a frame and moves the clock
 * 2 s more (the second look's feed timed by the clock before it,
 * cam-168); 0 moves it 1 ms. A stall with no frame is still a stall. */
static yeye_tracker g_so;
static int g_so_mode;
static int64_t so_now(void* ctx) {
    yeye__camb_t* b = yeye__camb(&g_so);
    int64_t t;
    (void)ctx;
    if (g_so_mode == 1) {
        g_so_mode = 0;
        yeye__st(&b->fed, yeye__ld(&b->fed) + 1u);
        g_fake_t += YRT_S(2);
        return g_fake_t;
    }
    if (g_so_mode == 3) {
        g_so_mode = 0;
        t = g_fake_t + YRT_S(2);
        yeye__st(&b->fed, yeye__ld(&b->fed) + 1u);
        g_fake_t += YRT_S(4);
        return t;
    }
    if (g_so_mode == 2) {
        g_so_mode = 0;
        t = g_fake_t;
        yeye__st(&b->fed, yeye__ld(&b->fed) + 60u);
        g_fake_t += YRT_S(2);
        return t;
    }
    g_fake_t += YRT_MS(1);
    return g_fake_t;
}

static void unit_stall_order(void) {
    yeye_tracker* e = &g_so;
    yeye__camb_t* b;
    yeye__item items[4];
    memset(e, 0, sizeof *e);
    e->be = &yeye__webcam;
    e->d.now = so_now;
    yeye__lock_init(yeye__mx(e));
    b = yeye__camb(e);
    b->stall_ns = YRT_S(1);
    g_fake_t = YRT_S(10);
    b->fed = b->seen_fed = 5u;
    b->seen_fed_t = g_fake_t;
    /* a frame fed in the reader's clock read */
    g_so_mode = 1;
    CHECK(yeye__cam_read(e, items, 4) == 0);
    printf("unit: a frame fed in the reader's clock read: stalls %llu, seen %u of %u fed\n",
           (unsigned long long)b->stalls, b->seen_fed, b->fed);
    CHECK(b->stalls == 0 && b->stalled_since == 0 && b->seen_fed == 6u);
    CHECK(yeye__cam_read(e, items, 4) == 0);
    CHECK(b->stalls == 0 && b->stalled_since == 0);
    /* 60 frames fed after the reader's clock read, the next step 1 ms
     * after them */
    g_so_mode = 2;
    CHECK(yeye__cam_read(e, items, 4) == 0);
    CHECK(yeye__cam_read(e, items, 4) == 0);
    printf("unit: 60 frames fed after the reader's clock read: stalls %llu, seen %u of %u fed\n",
           (unsigned long long)b->stalls, b->seen_fed, b->fed);
    CHECK(b->stalls == 0 && b->stalled_since == 0 && b->seen_fed == 66u);
    /* a clock read that says stalled, a frame fed after it: the second
     * look sees it, and the next step 1 ms on finds no stall */
    g_so_mode = 3;
    CHECK(yeye__cam_read(e, items, 4) == 0);
    CHECK(yeye__cam_read(e, items, 4) == 0);
    printf("unit: a frame fed after a clock read that says stalled: stalls %llu, seen %u of %u fed\n",
           (unsigned long long)b->stalls, b->seen_fed, b->fed);
    CHECK(b->stalls == 0 && b->stalled_since == 0 && b->seen_fed == 67u);
    /* no frame for 2 s: a stall */
    g_fake_t += YRT_S(2);
    CHECK(yeye__cam_read(e, items, 4) == 0);
    CHECK(b->stalls == 1 && b->stalled_since > 0);
    yeye__lock_free(yeye__mx(e));
}

/* v0.12.3: the wait for the last target's frames (phase 2) ends at a
 * clock read after the reader's read of the results. A reader stalled
 * between the two ended it without the frames that the worker put in the
 * ring in the stall. The worker here is slow on the last target: its
 * frames come only in the stall, at the clock read of the poll that finds
 * the wait's second gone (round 1). With the old order the target has no
 * rows. The same stall with nothing in the ring ends the wait at that poll
 * (round 2). A worker that puts one frame in the ring at every clock read
 * from the stall on, so that each poll finds one unread, delays the end by
 * one step only (round 3). */
static yeye_tracker g_cw;
static int g_cw_mode, g_cw_left;
static void cw_push(yeye__camb_t* b, int64_t tc, float gx, float gy, uint32_t* rng) {
    yeye__cam_res* r = &b->ring[b->r_head % YEYE__CAM_RING];
    memset(r, 0, sizeof *r);
    r->t_ns = tc;
    r->fed_ns = r->taken_ns = tc + YRT_MS(5);
    r->done_ns = g_fake_t;
    r->seq = ++b->wseq;
    r->face = 1;
    r->strip_ok = 1;
    r->presence = 0.9f;
    r->cal_weight = 0.8f;
    cal_emb(gx, gy, rng, r->emb);
    yeye__st(&b->r_head, b->r_head + 1u);
}
static int64_t cw_now(void* ctx) {
    yeye__camb_t* b = yeye__camb(&g_cw);
    const yeye__cam_proc* p = &b->proc;
    float gx = p->grid ? p->grid[2 * (p->n - 1)] : 0.5f, gy = p->grid ? p->grid[2 * (p->n - 1) + 1] : 0.5f;
    uint32_t rng = 777u;
    (void)ctx;
    if (g_cw_mode == 1 || g_cw_mode == 2) {
        /* the last window's 20 frames, 10 ms apart, or none */
        if (g_cw_mode == 1)
            for (g_cw_left = 0; g_cw_left < 20; g_cw_left++)
                cw_push(b, p->cap0[p->n - 1] + (int64_t)g_cw_left * YRT_MS(10), gx, gy, &rng);
        g_cw_left = 0;
        g_cw_mode = 0;
        g_fake_t += YRT_S(2);
    } else if (g_cw_mode == 3) {
        /* the first call: the stall; then one frame a call */
        if (g_cw_left == 20) g_fake_t += YRT_S(2);
        cw_push(b, p->cap0[p->n - 1] + (int64_t)(20 - g_cw_left) * YRT_MS(10), gx, gy, &rng);
        if (--g_cw_left == 0) g_cw_mode = 0;
    }
    return g_fake_t;
}

static void unit_cal_wait_order(void) {
    yeye_tracker* e = &g_cw;
    yeye__camb_t* b;
    yeye__item items[YEYE__CAM_RING];
    uint32_t rng = 4321u;
    int round, i, k, step;
    memset(e, 0, sizeof *e);
    e->be = &yeye__webcam;
    e->d.now = cw_now;
    e->d.screen_w = 1000;
    e->d.screen_h = 500;
    yeye__lock_init(yeye__mx(e));
    b = yeye__camb(e);
    b->cd.settle_ns = YRT_MS(100);
    b->cd.capture_ns = YRT_MS(200);
    b->cd.lambda = 3.0f;
    b->cd.max_rows = 512;
    b->mem = (unsigned char*)calloc(1, 512 * (128 + 4) * sizeof(float) + 512 * (sizeof(int) + sizeof(double)) +
                                           (128 * 128 + 5 * 128) * sizeof(double));
    b->row_e = (float*)(void*)b->mem;
    b->row_w = b->row_e + 512 * 128;
    b->row_tx = b->row_w + 512;
    b->row_ty = b->row_tx + 512;
    b->scratch = (double*)(void*)(b->row_ty + 512);
    b->row_wd = b->scratch + 128 * 128 + 5 * 128;
    b->row_pt = (int*)(void*)(b->row_wd + 512);
    g_fake_t = YRT_S(100);
    for (round = 1; round <= 3; round++) {
        static const char* const what[4] = { "", "the last target's frames in the reader's stall",
                                              "no frame in the reader's stall", "a frame at every clock read" };
        yeye__cam_proc* p = &b->proc;
        int stalled = 0, polls_after = 0;
        yeye_cal c;
        CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
        for (step = 0; step < 1000 && (p->phase == 1 || p->phase == 2); step++) {
            int64_t tc = g_fake_t - YRT_MS(30);
            memset(&c, 0, sizeof c);
            /* the reader's read, then its poll */
            (void)yeye__cam_read(e, items, YEYE__CAM_RING);
            if (p->phase == 2) {
                if (!stalled) {
                    g_cw_mode = round;
                    g_cw_left = 20;
                }
                polls_after += stalled;
                stalled = 1;
                (void)yeye__cam_cal_poll(e, &c);
                continue;
            }
            (void)yeye__cam_cal_poll(e, &c);
            g_fake_t += YRT_MS(10);
            /* the frame captured 30 ms ago; none from the last target's
             * window on (the stall brings that window's) */
            k = yeye__cam_point_of(b, tc);
            if (p->phase == 1 && !(p->idx == p->n - 1 && tc >= p->cap0[p->n - 1]))
                cw_push(b, tc, k >= 0 ? p->grid[2 * k] : 0.5f, k >= 0 ? p->grid[2 * k + 1] : 0.5f, &rng);
        }
        for (i = 0, k = 0; i < 12; i++) k += p->pt_rows[i] == 20;
        printf("unit: %s: the last target's rows %d, the wait ended %d polls after the stall's\n", what[round],
               p->pt_rows[12], polls_after);
        CHECK(stalled && p->phase == 4 && k == 12);
        if (round == 1) {
            /* the frames that came in the stall are the last target's rows */
            CHECK(polls_after == 1 && p->pt_rows[12] == 20 && p->rows == 13 * 20);
        } else if (round == 2) {
            /* nothing in the ring: the stall ends the wait at once */
            CHECK(polls_after == 0 && p->pt_rows[12] == 0 && p->rows == 12 * 20);
        } else {
            /* the stall's frame, read in the next step, whose poll ends
             * the wait though the read's and the poll's own clock reads
             * each brought one more */
            CHECK(polls_after == 1 && p->pt_rows[12] == 1);
        }
        g_cw_mode = 0;
        yeye__cam_fit_run(e);
        memset(&c, 0, sizeof c);
        (void)yeye__cam_cal_poll(e, &c);
        CHECK(c.state == YEYE_CAL_RESULT);
        CHECK(yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0) == YEYE_OK);
        /* what the worker put in the ring after the end */
        (void)yeye__cam_read(e, items, YEYE__CAM_RING);
    }
    free(b->mem);
    yeye__lock_free(yeye__mx(e));
}

static void unit_cal(void) {
    static cal_log lg[4000];
    yeye_tracker* e = &g_ce;
    yeye__camb_t* b;
    yeye__item items[YEYE__CAM_RING];
    yeye_cal res;
    int nlog, i, k, rows_want[YEYE__CAM_PTS], rows;
    uint32_t shown, rng = 99u;
    float kernel_kept[256];
    memset(e, 0, sizeof *e);
    e->be = &yeye__webcam;
    e->d.now = fake_now;
    e->d.screen_w = 1000;
    e->d.screen_h = 500;
    yeye__lock_init(yeye__mx(e));
    b = yeye__camb(e);
    b->cd.settle_ns = YRT_MS(100);
    b->cd.capture_ns = YRT_MS(200);
    b->cd.lambda = 3.0f;
    b->cd.max_rows = 512;
    b->cd.ppd = 50.0f;
    b->stall_ns = YRT_S(1);
    b->mem = (unsigned char*)calloc(1, 512 * (128 + 4) * sizeof(float) + 512 * (sizeof(int) + sizeof(double)) +
                                           (128 * 128 + 5 * 128) * sizeof(double));
    b->row_e = (float*)(void*)b->mem;
    b->row_w = b->row_e + 512 * 128;
    b->row_tx = b->row_w + 512;
    b->row_ty = b->row_tx + 512;
    b->scratch = (double*)(void*)(b->row_ty + 512);
    b->row_wd = b->scratch + 128 * 128 + 5 * 128;
    b->row_pt = (int*)(void*)(b->row_wd + 512);
    for (k = 0; k < 2; k++)
        for (i = 0; i < 128; i++) { rng = rng * 1664525u + 1013904223u; g_dir[k][i] = (float)(rng >> 8) / 16777216.0f - 0.5f; }
    g_fake_t = YRT_S(1);
    /* the probe: the clock is ysp_rt itself */
    {
        int64_t d0 = 0, t0 = 1, t1 = 2;
        CHECK(yeye__cam_probe(e, 1, &d0, &t0, &t1, NULL, NULL, NULL) == YEYE__PROBE_BRACKET);
        CHECK(d0 == g_fake_t && t0 == g_fake_t && t1 == g_fake_t);
        CHECK(yeye__cam_probe(e, 0, &d0, &t0, &t1, NULL, NULL, NULL) == 0);
    }
    /* before a map: validation refused, a drift check not this backend's;
     * samples carry no gaze and no tracked eye */
    CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_VALIDATE, 0, 0) == YEYE_ERR_STATE);
    CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_DRIFT, 0, 0) == YEYE_ERR_STATE);
    CHECK(yeye__cam_cal(e, YEYE__CAL_START, 9, 0, 0) == YEYE_ERR_ARG);
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_ERR_STATE);
    {
        yeye__cam_res* r = &b->ring[b->r_head % YEYE__CAM_RING];
        memset(r, 0, sizeof *r);
        r->t_ns = g_fake_t;
        r->strip_ok = 1;
        r->cal_weight = 0.7f;
        b->r_head++;
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 1);
        CHECK(items[0].s.flags == 0 && items[0].tracked == 0 && items[0].s.x[0] != items[0].s.x[0]);
        CHECK(items[0].s.q[0] == 0.7f && items[0].s.q[1] == 0.7f && items[0].dev_ns == g_fake_t);
        CHECK(items[0].s.ppd_x == 50.0f);
    }
    /* calibrate: 13 targets; the rows are the frames captured in the
     * windows, the last target's too (they arrive after its window) */
    CHECK(cal_run(e, YEYE_CAL_CALIBRATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    CHECK(shown == 13 && res.result == 0 && b->proc.n == 13);
    for (k = 0; k < 13; k++) rows_want[k] = 0;
    for (i = 0; i < nlog; i++)
        for (k = 0; k < 13; k++)
            if (lg[i].ok && lg[i].t >= b->proc.cap0[k] && lg[i].t < b->proc.cap0[k] + b->cd.capture_ns) rows_want[k]++;
    for (k = 0, rows = 0; k < 13; k++) { CHECK(b->proc.pt_rows[k] == rows_want[k] && rows_want[k] == 20); rows += rows_want[k]; }
    CHECK(b->proc.rows == rows);
    /* each window starts settle_ns after the previous one ends */
    for (k = 1; k < 13; k++) CHECK(b->proc.cap0[k] - b->proc.cap0[k - 1] >= YRT_MS(300) && b->proc.cap0[k] - b->proc.cap0[k - 1] < YRT_MS(320));
    printf("unit: calibration: %s\n", res.message);
    CHECK(res.err_mean == res.err_mean && res.err_mean < 0.2f && res.err_max >= res.err_mean);
    CHECK(strstr(res.message, "13 of 13") != NULL);
    CHECK(!b->have_kernel && b->have_new && !e->info.calibration);
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_OK);
    CHECK(b->have_kernel && e->info.calibration);
    /* gaze from the map, in both slots, tracked */
    {
        yeye__cam_res* r = &b->ring[b->r_head % YEYE__CAM_RING];
        memset(r, 0, sizeof *r);
        r->t_ns = g_fake_t;
        r->strip_ok = 1;
        r->cal_weight = 0.7f;
        cal_emb(0.25f, 0.75f, &rng, r->emb);
        b->r_head++;
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 1);
        CHECK(items[0].s.flags == (YEYE_LEFT | YEYE_RIGHT) && items[0].tracked == (YEYE_LEFT | YEYE_RIGHT));
        printf("unit: gaze at (250, 375): %.1f, %.1f\n", (double)items[0].s.x[0], (double)items[0].s.y[0]);
        CHECK(fabsf(items[0].s.x[0] - 250.0f) < 10.0f && fabsf(items[0].s.y[0] - 375.0f) < 10.0f);
        CHECK(items[0].s.x[1] == items[0].s.x[0] && items[0].s.y[1] == items[0].s.y[0]);
        /* no strip: no gaze, still tracked */
        r = &b->ring[b->r_head % YEYE__CAM_RING];
        memset(r, 0, sizeof *r);
        r->cal_weight = NAN;
        b->r_head++;
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 1);
        CHECK(items[0].s.flags == 0 && items[0].tracked == (YEYE_LEFT | YEYE_RIGHT));
    }
    /* validate: 9 targets, the error of each target's mean gaze */
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: validation: %s\n", res.message);
    CHECK(shown == 9 && res.result == 0 && b->proc.n == 9 && res.err_mean < 0.2f);
    for (k = 0; k < 9; k++) CHECK(b->proc.pt_rows[k] == 20);
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_OK && b->have_kernel);
    /* one target looked past: its error is the distance to the center */
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, 0, &res, lg, &nlog, &shown) == 0);
    {
        double dx = (0.5 - b->proc.grid[0]) * 1000.0, dy = (0.5 - b->proc.grid[1]) * 500.0;
        double want = sqrt(dx * dx + dy * dy) / 50.0;
        printf("unit: one target looked past: max %.2f deg, want %.2f\n", (double)res.err_max, want);
        CHECK(fabs(res.err_max - want) < 0.3 && res.err_mean > want / 9.0 - 0.1 && res.err_mean < want / 9.0 + 0.3);
    }
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    /* degrees need ppd */
    b->cd.ppd = 0.0f;
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    CHECK(res.err_mean != res.err_mean && res.err_max != res.err_max && res.result == 0);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    b->cd.ppd = 50.0f;
    /* a calibration with faces on 7 of 13 targets fits (result 1); on 6 it
     * fails; a discarded or failed one keeps the map in use */
    memcpy(kernel_kept, b->kernel, sizeof kernel_kept);
    CHECK(cal_run(e, YEYE_CAL_CALIBRATE, 7, -1, &res, lg, &nlog, &shown) == 0);
    CHECK(res.result == 1 && strstr(res.message, "7 of 13") != NULL);
    CHECK(yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0) == YEYE_OK);
    CHECK(memcmp(kernel_kept, b->kernel, sizeof kernel_kept) == 0 && !b->have_new);
    CHECK(cal_run(e, YEYE_CAL_CALIBRATE, 6, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: faces on 6 of 13: %s\n", res.message);
    CHECK(res.result < 0 && strstr(res.message, "too few") != NULL);
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_ERR_TRACKER);
    CHECK(memcmp(kernel_kept, b->kernel, sizeof kernel_kept) == 0 && b->have_kernel);
    /* no face at all: a validation fails */
    CHECK(cal_run(e, YEYE_CAL_VALIDATE, 0, -1, &res, lg, &nlog, &shown) == 0);
    CHECK(res.result < 0 && res.err_mean != res.err_mean);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    /* max_rows bounds the rows */
    b->cd.max_rows = 160;   /* 8 of 13 targets fill it */
    CHECK(cal_run(e, YEYE_CAL_CALIBRATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    CHECK(b->proc.rows == 160 && res.result == 1);
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    b->cd.max_rows = 512;
    /* a NaN embedding drops its frame, a NaN weight counts 0 for its own:
     * the fit stands */
    g_nan_emb = 5;
    g_nan_w = 7;
    CHECK(cal_run(e, YEYE_CAL_CALIBRATE, 99, -1, &res, lg, &nlog, &shown) == 0);
    printf("unit: calibration with NaN frames: %s\n", res.message);
    CHECK(res.result == 0 && res.err_mean < 0.2f);
    for (k = 0; k < 13; k++) rows_want[k] = 0;
    for (i = 0; i < nlog; i++)
        for (k = 0; k < 13; k++)
            if (lg[i].ok && lg[i].t >= b->proc.cap0[k] && lg[i].t < b->proc.cap0[k] + b->cd.capture_ns) rows_want[k]++;
    for (k = 0, rows = 0; k < 13; k++) { CHECK(b->proc.pt_rows[k] == rows_want[k] && rows_want[k] >= 15); rows += rows_want[k]; }
    CHECK(b->proc.rows == rows && rows < 260);
    for (i = 0; i < b->proc.rows; i++) CHECK(b->row_w[i] >= 0.0f && b->row_w[i] <= 1.0f);
    g_nan_emb = g_nan_w = 0;
    yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
    unit_onset(e);
    unit_drift(e);
    /* the fit is the worker's: the reader waits in phase 4, and a new
     * procedure waits for the fit */
    {
        yeye_cal c;
        int k2;
        CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
        for (k2 = 0; k2 < 13; k2++) b->proc.pt_rows[k2] = 1;
        for (i = 0; i < 13; i++) {
            b->row_pt[i] = i;
            b->row_w[i] = 1.0f;
            cal_emb(b->proc.grid[2 * i], b->proc.grid[2 * i + 1], &rng, b->row_e + (size_t)i * 128);
        }
        b->proc.rows = 13;
        b->proc.idx = 12;
        b->proc.cap0[12] = g_fake_t - YRT_MS(300);
        b->proc.phase = 2;
        b->proc.last_t = g_fake_t;
        memset(&c, 0, sizeof c);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 4 && c.state == YEYE_CAL_TARGET && !c.visible && b->fit_req != b->fit_done);
        CHECK(b->fit.rows == 13 && b->fit.n == 13 && b->fit.screen_w == 1000);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 4);
        CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_ERR_BUSY);
        yeye__cam_fit_run(e);
        CHECK(b->fit_req == b->fit_done && b->fit.rc == 0);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 3 && c.state == YEYE_CAL_RESULT && b->have_new && strstr(c.message, "the fit") != NULL);
        yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
        CHECK(!b->have_new);
        /* a fit that fails (NaN rows reach it only through this test) */
        CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
        for (k2 = 0; k2 < 13; k2++) b->proc.pt_rows[k2] = 1;
        b->row_e[5] = NAN;
        b->proc.rows = 13;
        b->proc.idx = 12;
        b->proc.cap0[12] = g_fake_t - YRT_MS(300);
        b->proc.phase = 2;
        b->proc.last_t = g_fake_t;
        yeye__cam_cal_poll(e, &c);
        yeye__cam_fit_run(e);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 3 && c.result < 0 && strstr(c.message, "the fit failed") != NULL && !b->have_new);
        yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
        /* the fit's time at the most rows, on this thread (the worker's) */
        {
            int64_t t0;
            uint32_t r2 = 7u;
            int nr = YEYE__CAM_MAX_ROWS, ok = 1;
            float* re = (float*)malloc((size_t)nr * 128 * sizeof(float));
            float* rw = (float*)malloc((size_t)nr * 4 * sizeof(float));
            int* rp = (int*)malloc((size_t)nr * sizeof(int));
            double* rwd = (double*)malloc((size_t)nr * sizeof(double));
            float *se = b->row_e, *sw = b->row_w, *stx = b->row_tx, *sty = b->row_ty;
            int* sp = b->row_pt;
            double* swd = b->row_wd;
            if (re && rw && rp && rwd) {
                for (i = 0; i < nr; i++) {
                    rp[i] = i % 13;
                    rw[i] = 0.8f;
                    cal_emb(yeye__cam_grid13[2 * (i % 13)], yeye__cam_grid13[2 * (i % 13) + 1], &r2, re + (size_t)i * 128);
                }
                b->row_e = re; b->row_w = rw; b->row_tx = rw + nr; b->row_ty = rw + 2 * nr; b->row_pt = rp; b->row_wd = rwd;
                b->fit.rows = nr; b->fit.n = 13; b->fit.grid = yeye__cam_grid13; b->fit.lambda = 3.0f;
                b->fit.screen_w = 1000; b->fit.screen_h = 500;
                /* on ysp/rt.h's virtual clock, which stands still here: the
                 * fit's own time is a cost, on the real counter (v0.6.3) */
                CHECK(yrt_virtual_begin(0) == 0);
                t0 = yrt_real_ns();
                yeye__st(&b->fit_req, b->fit_req + 1u);
                yeye__cam_fit_run(e);
                yrt_virtual_end();
                ok = b->fit.rc == 0 && b->fit_req == b->fit_done;
                printf("unit: the fit at %d rows: %.1f ms on this thread, %.1f ms by its own time (the virtual clock)\n", nr,
                       (yrt_real_ns() - t0) / 1e6, b->fit.ns / 1e6);
                CHECK(b->fit.ns > 0 && b->fit.ns <= yrt_real_ns() - t0);
                b->row_e = se; b->row_w = sw; b->row_tx = stx; b->row_ty = sty; b->row_pt = sp; b->row_wd = swd;
            }
            CHECK(ok);
            free(re); free(rw); free(rp); free(rwd);
        }
    }
    /* a stall: a gap in the capture times fed longer than stall_ns (the
     * feeder's, v0.4.2), one GAP record and one count; a hole in the results
     * while frames are fed (a worker starved of CPU, results lost) is neither */
    {
        uint64_t st0;
        int64_t t1 = g_fake_t, tl, gw[2];
        uint32_t s;
        yrt_ring_desc rd;
        memset(&rd, 0, sizeof rd);
        rd.memory = g_ring_mem;
        rd.bytes = sizeof g_ring_mem;
        CHECK(yrt_ring_open(&g_ring, &rd));
        e->d.ring = &g_ring;
        cam_feed_at(b, t1);
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalled_since == 0 && b->seen_fed_t == g_fake_t);
        st0 = b->stalls;
        /* frames fed every 33 ms; the results jump 1.5 s (before v0.4.2: a
         * GAP and a stall) */
        for (i = 1; i <= 47; i++) cam_feed_at(b, t1 + i * YRT_MS(33));
        for (i = 0; i < 3; i++) {
            yeye__cam_res* r = &b->ring[b->r_head % YEYE__CAM_RING];
            memset(r, 0, sizeof *r);
            r->t_ns = i < 2 ? t1 + i * YRT_MS(33) : t1 + YRT_MS(33) + YRT_MS(1500);
            r->cal_weight = NAN;
            b->r_head++;
        }
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 3);
        CHECK(b->stalls == st0 && gap_records(gw) == 0);
        /* a gap the reader did not see while it lasted (the fake clock
         * stood): its two capture times, one count */
        tl = b->feed_last_t;
        cam_feed_at(b, tl + YRT_MS(1500));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 1);
        CHECK(gap_records(gw) == 1 && gw[0] == tl && gw[1] == tl + YRT_MS(1500));
        /* stall_ns itself is no gap; nor is any gap with stall_ns 0 */
        cam_feed_at(b, b->feed_last_t + YRT_S(1));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 1 && gap_records(gw) == 0);
        b->stall_ns = 0;
        cam_feed_at(b, b->feed_last_t + YRT_S(10));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 1 && gap_records(gw) == 0);
        b->stall_ns = YRT_S(1);
        /* a capture time that goes back: no gap, the newest stays */
        tl = b->feed_last_t;
        cam_feed_at(b, tl - YRT_S(5));
        CHECK(b->feed_last_t == tl && b->gap_seq == b->gap_seen);
        /* two gaps between two reader steps (the reader held off): both
         * count, the newest has the record */
        cam_feed_at(b, tl + YRT_S(2));
        cam_feed_at(b, tl + YRT_S(4));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 3);
        CHECK(gap_records(gw) == 1 && gw[0] == tl + YRT_S(2) && gw[1] == tl + YRT_S(4));
        /* a gap being written (gap_seq odd) waits for the next step */
        s = b->gap_seq;
        b->gap_seq = s + 1u;
        b->gap_w[0] = (uint64_t)(tl + YRT_S(5));
        b->gap_w[1] = (uint64_t)(tl + YRT_S(7));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 3 && gap_records(gw) == 0);
        b->gap_seq = s + 2u;
        b->feed_last_t = tl + YRT_S(7);
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 4);
        CHECK(gap_records(gw) == 1 && gw[0] == tl + YRT_S(5) && gw[1] == tl + YRT_S(7));
        /* seen while it lasts: no feed for more than stall_ns is a stall at
         * once, in the stats too; the feed that ends it adds a GAP and no
         * second count */
        st0 = b->stalls;
        cam_feed_at(b, b->feed_last_t + YRT_MS(33));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0);
        g_fake_t += YRT_MS(900);
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalled_since == 0 && b->stalls == st0);
        g_fake_t += YRT_MS(200);
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalled_since == g_fake_t - YRT_MS(1100) &&
              b->stalls == st0 + 1 && b->snap.stalled_since == b->stalled_since && b->snap.stalls == st0 + 1);
        g_fake_t += YRT_S(5);
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 1);
        tl = b->feed_last_t;
        cam_feed_at(b, tl + YRT_MS(6100));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalled_since == 0 && b->snap.stalled_since == 0 &&
              b->stalls == st0 + 1 && b->gap_counted == 0);
        CHECK(gap_records(gw) == 1 && gw[0] == tl && gw[1] == tl + YRT_MS(6100));
        /* a stall seen whose frames come back with no gap by capture time
         * (the camera queued them): counted once, and the next gap is new */
        g_fake_t += YRT_MS(1200);
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 2 && b->gap_counted == 1);
        cam_feed_at(b, b->feed_last_t + YRT_MS(33));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalled_since == 0 && b->stalls == st0 + 2 &&
              b->gap_counted == 0 && gap_records(gw) == 0);
        cam_feed_at(b, b->feed_last_t + YRT_S(2));
        CHECK(yeye__cam_read(e, items, YEYE__CAM_RING) == 0 && b->stalls == st0 + 3 && gap_records(gw) == 1);
        e->d.ring = NULL;
        yrt_ring_close(&g_ring);
        b->fed = 0;   /* the mailbox's checks count from 0 */
    }
    /* accept on a target starts its capture now */
    CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
    CHECK(b->proc.cap0[0] == g_fake_t + YRT_MS(100));
    g_fake_t += YRT_MS(40);
    CHECK(yeye__cam_cal(e, YEYE__CAL_ACCEPT, 0, 0, 0) == YEYE_OK && b->proc.cap0[0] == g_fake_t);
    CHECK(yeye__cam_point_of(b, g_fake_t - 1) == -1 && yeye__cam_point_of(b, g_fake_t) == 0);
    CHECK(yeye__cam_point_of(b, g_fake_t + YRT_MS(200) - 1) == 0 && yeye__cam_point_of(b, g_fake_t + YRT_MS(200)) == -1);
    /* the last target: RESULT waits for a frame captured after its window,
     * or one second */
    {
        yeye_cal c;
        b->proc.idx = 12;
        b->proc.cap0[12] = g_fake_t;
        g_fake_t += YRT_MS(200);
        memset(&c, 0, sizeof c);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 2 && c.state == YEYE_CAL_TARGET && !c.visible);
        b->proc.last_t = g_fake_t - 1;
        g_fake_t += YRT_MS(999);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 2);
        b->proc.last_t = b->proc.cap0[12] + YRT_MS(200);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 3 && c.state == YEYE_CAL_RESULT);
        yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0);
        CHECK(yeye__cam_cal(e, YEYE__CAL_START, YEYE_CAL_CALIBRATE, 0, 0) == YEYE_OK);
        b->proc.idx = 12;
        b->proc.cap0[12] = g_fake_t;
        g_fake_t += YRT_MS(200);
        yeye__cam_cal_poll(e, &c);
        g_fake_t += YRT_MS(1000);
        yeye__cam_cal_poll(e, &c);
        CHECK(b->proc.phase == 3);
        CHECK(yeye__cam_cal(e, YEYE__CAL_STOP, 0, 0, 0) == YEYE_OK && b->proc.phase == 0);
    }
    /* the stage histograms: 0.1 ms buckets to 51.2 ms, 1 ms to 562.2 ms,
     * the quantile's bucket top, never above the largest time */
    {
        yeye__cam_hist* h = (yeye__cam_hist*)calloc(1, sizeof *h);
        CHECK(yeye__cam_hist_q(h, 0.5) != yeye__cam_hist_q(h, 0.5));
        for (i = 0; i < 98; i++) yeye__cam_hist_add(h, YRT_US(50));
        yeye__cam_hist_add(h, YRT_US(1050));
        yeye__cam_hist_add(h, YRT_MS(500));
        yeye__cam_hist_add(h, -1);
        CHECK(h->n == 100 && h->max_ns == YRT_MS(500));
        CHECK(fabs(yeye__cam_hist_q(h, 0.5) - 0.1) < 1e-9 && fabs(yeye__cam_hist_q(h, 0.98) - 0.1) < 1e-9);
        /* 500 ms is in the 1 ms bucket [499.2, 500.2): its top is above
         * the largest time, which bounds it */
        CHECK(fabs(yeye__cam_hist_q(h, 0.99) - 1.1) < 1e-9 && fabs(yeye__cam_hist_q(h, 1.0) - 500.0) < 1e-9);
        CHECK(fabs(h->sum_ms - (98 * 0.05 + 1.05 + 500.0)) < 1e-9);
        free(h);
    }
    /* v0.4.0: times past the old 102.4 ms top (a browser's embedding,
     * 88 ms mean): p99 above the mean, at most max; past 562.2 ms, max */
    {
        yeye__cam_hist* h = (yeye__cam_hist*)calloc(1, sizeof *h);
        for (i = 0; i < 90; i++) yeye__cam_hist_add(h, YRT_US(88000));
        for (i = 0; i < 10; i++) yeye__cam_hist_add(h, YRT_US(130400));
        CHECK(fabs(yeye__cam_hist_q(h, 0.5) - 88.2) < 1e-9);
        CHECK(fabs(yeye__cam_hist_q(h, 0.99) - 130.4) < 1e-9 && yeye__cam_hist_q(h, 0.99) > h->sum_ms / (double)h->n);
        yeye__cam_hist_add(h, YRT_US(51150));
        CHECK(fabs(yeye__cam_hist_q(h, 0.0) - 51.2) < 1e-9);
        memset(h, 0, sizeof *h);
        yeye__cam_hist_add(h, YRT_US(51250));
        yeye__cam_hist_add(h, YRT_US(51300));
        CHECK(h->b[YEYE__CAM_HIST_FINE] == 2 && fabs(yeye__cam_hist_q(h, 0.5) - 51.3) < 1e-9);
        memset(h, 0, sizeof *h);
        yeye__cam_hist_add(h, YRT_US(561500));
        yeye__cam_hist_add(h, YRT_MS(3000));
        CHECK(h->b[YEYE__CAM_HIST - 2] == 1 && h->b[YEYE__CAM_HIST - 1] == 1);
        CHECK(fabs(yeye__cam_hist_q(h, 0.5) - 562.2) < 1e-9 && fabs(yeye__cam_hist_q(h, 0.99) - 3000.0) < 1e-9);
        free(h);
    }
    /* the mailbox without a worker: the newest frame wins, each replaced
     * frame counted; a refused frame changes nothing */
    {
        static uint8_t px[3][16 * 16 * 4];
        static uint8_t src[16 * 20 * 3];
        yeye_frame f;
        int m;
        for (i = 0; i < 3; i++) b->slot[i].px = px[i];
        b->back = 0; b->mid = 1; b->front = 2;
        b->cd.max_w = 16; b->cd.max_h = 16;
        e->feed_gate = 3;
        for (i = 0; i < (int)sizeof src; i++) src[i] = (uint8_t)i;
        memset(&f, 0, sizeof f);
        f.pixels = src; f.w = 16; f.h = 16; f.pitch = 20 * 3; f.format = YEYE_PIX_BGR24;
        for (i = 1; i <= 3; i++) { f.t_ns = i * 1000; CHECK(yeye_cam_feed(e, &f) == YEYE_OK); }
        CHECK(b->fed == 3 && b->dropped == 2);
        f.w = 17;
        CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_ARG && b->refused == 1 && b->fed == 3);
        f.w = 16; f.pitch = 16 * 3 - 1;
        CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_ARG && b->refused == 2);
        f.pitch = 20 * 3; f.h = 17;
        CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_ARG && b->refused == 3);
        f.h = 16; f.format = 9;
        CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_ARG && b->refused == 4);
        f.format = 0;
        CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_ARG && b->refused == 5);
        f.format = YEYE_PIX_BGR24;
        CHECK(yeye_cam_feed(e, NULL) == YEYE_ERR_ARG && b->refused == 6 && b->fed == 3);
        m = yeye__xchg(&b->mid, b->front);
        CHECK(m & YEYE__CAM_FRESH);
        b->front = m & 3;
        CHECK(b->slot[b->front].t_ns == 3000 && b->slot[b->front].pitch == 16 * 3 && b->slot[b->front].format == YEYE_PIX_BGR24);
        CHECK(memcmp(b->slot[b->front].px + 15 * 48, src + 15 * 60, 48) == 0);
        CHECK(((b->back ^ b->front) & 3) && ((b->mid & 3) != b->back) && ((b->mid & 3) != b->front));
        /* a frame without a time takes the feed's on desc.now; the feed's
         * own stamp, for the worker's wait (a cost), the real counter
         * (v0.6.3) */
        f.pitch = 16 * 3; f.t_ns = 0;
        {
            int64_t r0 = yrt_real_ns(), r1;
            CHECK(yeye_cam_feed(e, &f) == YEYE_OK && b->dropped == 2);
            r1 = yrt_real_ns();
            m = yeye__xchg(&b->mid, b->front);
            b->front = m & 3;
            CHECK(b->slot[b->front].t_ns == g_fake_t && b->slot[b->front].fed_ns >= r0 && b->slot[b->front].fed_ns <= r1);
        }
        {
            yeye_cam_stats cs;
            CHECK(yeye_cam_stats_get(e, &cs) == YEYE_OK && cs.fed == 4 && cs.dropped == 2 && cs.refused == 6);
            /* another backend open (a feedless one, the mouse): not the
             * webcam's state; closed */
            e->feed_gate = 2;
            CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_NA && yeye_cam_stats_get(e, &cs) == YEYE_ERR_NA);
            e->feed_gate = 1;
            CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_NA && yeye_cam_stats_get(e, &cs) == YEYE_ERR_NA);
            CHECK(yeye_cam_stats_get(e, NULL) == YEYE_ERR_ARG);
            e->feed_gate = 0;
            CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_STATE && yeye_cam_stats_get(e, &cs) == YEYE_ERR_STATE);
            CHECK(b->fed == 4 && b->refused == 6 && e->feed_claim == 0);
            /* a claim held elsewhere: the feed gives up, the claim stays */
            e->feed_gate = 3;
            e->feed_claim = 1;
            CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_BUSY && e->feed_claim == 1 && b->fed == 4);
            e->feed_claim = 0;
            /* the camera gone: no more feeds, the link dead, no reload */
            CHECK(yeye_cam_lost(NULL, "x") == YEYE_ERR_STATE);
            CHECK(yeye_cam_lost(e, "unplugged") == YEYE_OK && b->gone && e->feed_claim == 0);
            CHECK(yeye_cam_lost(e, "again") == YEYE_OK && strcmp(b->gone_why, "unplugged") == 0);
            CHECK(yeye_cam_feed(e, &f) == YEYE_ERR_STATE && b->fed == 4 && b->refused == 6);
            CHECK(yeye__cam_alive(e) == 0 && b->told_gone == 1);
            {
                yeye_info inf;
                memset(&inf, 0, sizeof inf);
                CHECK(yeye__cam_connect(e, &inf) == YEYE__FATAL && strstr(e->conn_err, "the camera is gone: unplugged") != NULL);
            }
            b->gone = 0;
            b->told_gone = 0;
            e->feed_gate = 0;
            CHECK(yeye_cam_lost(e, "x") == YEYE_ERR_STATE && !b->gone);
        }
        for (i = 0; i < 3; i++) b->slot[i].px = NULL;
    }
    free(b->mem);
    b->mem = NULL;
    yeye__lock_free(yeye__mx(e));
}

/* --- the feed gate across a close (POSIX threads) --- */

#if !defined(_WIN32)
#include <pthread.h>
static yeye_tracker g_pe;
static volatile uint32_t g_park_go;
static volatile long g_park_feeds;

static int32_t claim_of(yeye_tracker* e) { return (int32_t)yeye__ld((volatile uint32_t*)(void*)&e->feed_claim); }

static void* park_hold(void* arg) {
    /* a feed in progress: the claim held for 50 ms */
    (void)arg;
    while (yeye__xchg(&g_pe.feed_claim, 1) != 0) {}
    yeye__st(&g_park_go, 1u);
    yrt_sleep_ns(YRT_MS(50));
    (void)yeye__xchg(&g_pe.feed_claim, 0);
    return NULL;
}

static void* park_feed(void* arg) {
    static uint8_t src[16 * 16 * 3];
    yeye_frame f;
    int rc;
    (void)arg;
    memset(&f, 0, sizeof f);
    f.pixels = src; f.w = 16; f.h = 16; f.pitch = 48; f.format = YEYE_PIX_RGB24;
    yeye__st(&g_park_go, 1u);
    while ((rc = yeye_cam_feed(&g_pe, &f)) == YEYE_OK || rc == YEYE_ERR_BUSY) g_park_feeds++;
    return (void*)(intptr_t)rc;
}

static void* park_long(void* arg) {
    (void)arg;
    while (yeye__xchg(&g_pe.feed_claim, 1) != 0) {}
    yeye__st(&g_park_go, 1u);
    yrt_sleep_ns(YRT_MS(200));
    (void)yeye__xchg(&g_pe.feed_claim, 0);
    return NULL;
}

#if defined(__linux__)
/* The worker made by an elevated thread: its policy, or -1 when this
 * process may not take SCHED_FIFO (no rtprio grant). */
static void* park_elevated(void* arg) {
    struct sched_param sp;
    int32_t before[256], now[256];
    int nb, n, i, j, pol = -2;
    (void)arg;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = 1;
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0) return (void*)(intptr_t)-1;
    nb = yeye__tids(before, 256);
    if (yeye__cam_start(&g_pe)) {
        yrt_sleep_ns(YRT_MS(20));
        n = yeye__tids(now, 256);
        for (i = 0; i < n; i++) {
            for (j = 0; j < nb && before[j] != now[i]; j++) {}
            if (j == nb) pol = sched_getscheduler((pid_t)now[i]) & ~SCHED_RESET_ON_FORK;
        }
        yeye__cam_join(&g_pe);
    }
    memset(&sp, 0, sizeof sp);
    (void)pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
    return (void*)(intptr_t)pol;
}
#endif

static void park_setup(void) {
    yeye__camb_t* b = yeye__camb(&g_pe);
    int i;
    memset(&g_pe, 0, sizeof g_pe);
    g_pe.be = &yeye__webcam;
    b->cd.max_w = 16;
    b->cd.max_h = 16;
    b->mem = (unsigned char*)malloc(3 * 16 * 16 * 4);
    for (i = 0; i < 3; i++) b->slot[i].px = b->mem + i * 16 * 16 * 4;
    b->back = 0; b->mid = 1; b->front = 2;
    g_pe.feed_gate = 3;
    yeye__st(&g_park_go, 0u);
    g_park_feeds = 0;
}
#endif

#if defined(__linux__)
#include <sys/wait.h>
/* The affinity rule in a child process, so its masks do not touch this one:
 * the helper thread (made by the opener, with its mask) runs it. */
static uint64_t g_aff_want[16];
static unsigned long g_aff_got[1024 / (8 * sizeof(unsigned long))];
static int g_aff_rc;
static char g_aff_txt[160];
static volatile uint32_t g_aff_stop;

static void* aff_helper(void* arg) {
    (void)arg;
    g_aff_rc = yeye__cam_affinity(g_aff_want, g_aff_txt, sizeof g_aff_txt);
    memset(g_aff_got, 0, sizeof g_aff_got);
    (void)syscall(SYS_sched_getaffinity, 0, sizeof g_aff_got, g_aff_got);
    return NULL;
}

static void* aff_bystander(void* arg) {
    (void)arg;
    while (!yeye__ld(&g_aff_stop)) yrt_sleep_ns(YRT_MS(1));
    return NULL;
}

static void aff_set(unsigned long* m, const int* cpus, int n) {
    int i;
    memset(m, 0, sizeof g_aff_got);
    for (i = 0; i < n; i++) m[cpus[i] / (8 * sizeof(unsigned long))] |= 1ul << (cpus[i] % (8 * sizeof(unsigned long)));
}

/* proc: the process's (the main thread's) CPUs at launch; pin: main's own
 * after the bystander thread starts (none: -1); want: desc.cam.cpus, or
 * -1. The child exits 0 when the helper ends on expect (rc 0), 2 when the
 * rule refused (rc -1), else 1. */
static int aff_child(const int* proc, int nproc, int pin, int want, const int* expect, int nexp) {
    pid_t pid;
    int st = 0;
    fflush(stdout); /* else the child prints the parent's buffer again */
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        unsigned long m[1024 / (8 * sizeof(unsigned long))];
        int32_t tids[64];
        int nt, i;
        pthread_t by, h;
        aff_set(m, proc, nproc);
        /* every thread, as taskset's exec gives: a sanitizer's own thread
         * (TSan restarts one in the child) is one of the process's */
        nt = yeye__tids(tids, 64);
        if (nt < 1) _exit(3);
        for (i = 0; i < nt; i++)
            if (syscall(SYS_sched_setaffinity, (pid_t)tids[i], sizeof m, m) < 0) _exit(3);
        pthread_create(&by, NULL, aff_bystander, NULL);
        if (pin >= 0) {
            aff_set(m, &pin, 1);
            if (syscall(SYS_sched_setaffinity, 0, sizeof m, m) < 0) _exit(3);
        }
        memset(g_aff_want, 0, sizeof g_aff_want);
        if (want >= 0) g_aff_want[want / 64] = 1ull << (want % 64);
        pthread_create(&h, NULL, aff_helper, NULL);
        pthread_join(h, NULL);
        yeye__st(&g_aff_stop, 1u);
        pthread_join(by, NULL);
        printf("unit: affinity, the process on");
        for (i = 0; i < nproc; i++) printf(" %d", proc[i]);
        printf(", main pinned %d, want %d: %s\n", pin, want, g_aff_txt);
        fflush(stdout);
        if (g_aff_rc != 0) _exit(2);
        aff_set(m, expect, nexp);
        _exit(memcmp(m, g_aff_got, sizeof m) == 0 ? 0 : 1);
    }
    while (waitpid(pid, &st, 0) < 0) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

#endif

/* ONNX Runtime's table, faked: the status of a failed call released once;
 * a runtime older than 1.16 refused by its GetApi's NULL. */
static int g_rel;
static yeye__ort_fn g_tab[YEYE__ORT_NFN];
static const char* YEYE__ORTCALL fake_msg(const void* st) { (void)st; return "fake failure"; }
static void YEYE__ORTCALL fake_release(void* st) { (void)st; g_rel++; }
static const void* YEYE__ORTCALL fake_api_old(uint32_t v) { (void)v; return NULL; }
static const void* YEYE__ORTCALL fake_api_new(uint32_t v) { return v == YEYE__ORT_API_VERSION ? (const void*)g_tab : NULL; }
static const char* YEYE__ORTCALL fake_ver_old(void) { return "1.15.1"; }
static const char* YEYE__ORTCALL fake_ver_new(void) { return "1.99.0"; }
static const yeye__ort_base g_base_old = { fake_api_old, fake_ver_old };
static const yeye__ort_base g_base_new = { fake_api_new, fake_ver_new };
static const yeye__ort_base* YEYE__ORTCALL fake_base_old(void) { return &g_base_old; }
static const yeye__ort_base* YEYE__ORTCALL fake_base_new(void) { return &g_base_new; }
static const yeye__ort_base* YEYE__ORTCALL fake_base_none(void) { return NULL; }

static void unit_ort_fakes(void) {
    yeye__ort o;
    yeye__ort_errmsg_t m = fake_msg;
    yeye__ort_release_t r = fake_release;
    char err[256];
    memset(&o, 0, sizeof o);
    memcpy(&o.fn[YEYE__ORT_GET_ERROR_MESSAGE], &m, sizeof m);
    memcpy(&o.fn[YEYE__ORT_RELEASE_STATUS], &r, sizeof r);
    g_rel = 0;
    CHECK(yeye__ort_ok(&o, NULL, "x", err, sizeof err) == 1 && g_rel == 0);
    CHECK(yeye__ort_ok(&o, (void*)&o, "loading", err, sizeof err) == 0 && g_rel == 1);
    CHECK(strstr(err, "ONNX Runtime: loading: fake failure") != NULL);
    memset(&o, 0, sizeof o);
    err[0] = '\0';
    CHECK(yeye__ort_take(&o, fake_base_old, err, sizeof err) == YEYE_ERR_SYMBOL);
    CHECK(strstr(err, "1.15.1 is older than 1.16") != NULL && o.fn[0] == NULL);
    CHECK(yeye__ort_take(&o, fake_base_none, err, sizeof err) == YEYE_ERR_SYMBOL);
    memcpy(&g_tab[YEYE__ORT_RELEASE_STATUS], &r, sizeof r);
    CHECK(yeye__ort_take(&o, fake_base_new, err, sizeof err) == YEYE_OK && strcmp(o.version, "1.99.0") == 0 &&
          memcmp(&o.fn[YEYE__ORT_RELEASE_STATUS], &r, sizeof r) == 0);
}

#if !defined(_WIN32)
/* A whole runtime faked and handed in through desc.cam.ort_api_base
 * (v0.3.0): every slot the backend calls, each handle its own allocation
 * (a double release shows under ASan), creates and releases counted. Run
 * writes -100 to every output: no face. */
enum { GV_ENV, GV_MEM, GV_OPT, GV_SES, GV_VAL, GV_N };
static int g_gv_made[GV_N], g_gv_freed[GV_N], g_gv_runs;
static yeye_tracker g_eye_given;
static yeye__ort_fn g_gtab[YEYE__ORT_NFN];
typedef struct gv_obj { int kind; void* data; size_t bytes; } gv_obj;
static void* gv_new(int kind) {
    gv_obj* o = (gv_obj*)calloc(1, sizeof *o);
    o->kind = kind;
    __atomic_fetch_add(&g_gv_made[kind], 1, __ATOMIC_RELAXED);
    return o;
}
static void gv_free(void* p, int kind) {
    gv_obj* o = (gv_obj*)p;
    if (!o || o->kind != kind) { g_fail++; printf("FAIL: a fake handle released as another kind\n"); return; }
    __atomic_fetch_add(&g_gv_freed[kind], 1, __ATOMIC_RELAXED);
    free(o);
}
static yeye__ort_st YEYE__ORTCALL gv_env(int lv, const char* id, void** out) { (void)lv; (void)id; *out = gv_new(GV_ENV); return NULL; }
static yeye__ort_st YEYE__ORTCALL gv_mem(int a, int b, void** out) { (void)a; (void)b; *out = gv_new(GV_MEM); return NULL; }
static yeye__ort_st YEYE__ORTCALL gv_opt(void** out) { *out = gv_new(GV_OPT); return NULL; }
static yeye__ort_st YEYE__ORTCALL gv_opt_int(void* o, int v) { (void)o; (void)v; return NULL; }
static yeye__ort_st YEYE__ORTCALL gv_cfg(void* o, const char* k, const char* v) { (void)o; (void)k; (void)v; return NULL; }
/* the first bytes of each model the sessions got, in the order made */
static char g_gv_seen[3][8];
static int g_gv_nseen;
static yeye__ort_st YEYE__ORTCALL gv_ses(const void* env, const void* bytes, size_t n, const void* opt, void** out) {
    (void)env; (void)opt;
    if (g_gv_nseen < 3) {
        memset(g_gv_seen[g_gv_nseen], 0, 8);
        memcpy(g_gv_seen[g_gv_nseen], bytes, n < 7 ? n : 7);
        g_gv_nseen++;
    }
    *out = gv_new(GV_SES);
    return NULL;
}
static yeye__ort_st YEYE__ORTCALL gv_tensor(const void* mem, void* data, size_t bytes, const int64_t* shape, size_t rank,
                                            int type, void** out) {
    gv_obj* o = (gv_obj*)gv_new(GV_VAL);
    (void)mem; (void)shape; (void)rank; (void)type;
    o->data = data;
    o->bytes = bytes;
    *out = o;
    return NULL;
}
static yeye__ort_st YEYE__ORTCALL gv_run(void* s, const void* ro, const char* const* in_names, const void* const* ins,
                                         size_t n_in, const char* const* out_names, size_t n_out, void** outs) {
    size_t i, k;
    (void)s; (void)ro; (void)in_names; (void)ins; (void)n_in; (void)out_names;
    for (i = 0; i < n_out; i++) {
        gv_obj* o = (gv_obj*)outs[i];
        for (k = 0; k < o->bytes / sizeof(float); k++) ((float*)o->data)[k] = -100.0f;
    }
    __atomic_fetch_add(&g_gv_runs, 1, __ATOMIC_RELAXED);
    return NULL;
}
static void YEYE__ORTCALL gv_rel_env(void* p) { gv_free(p, GV_ENV); }
static void YEYE__ORTCALL gv_rel_mem(void* p) { gv_free(p, GV_MEM); }
static void YEYE__ORTCALL gv_rel_opt(void* p) { gv_free(p, GV_OPT); }
static void YEYE__ORTCALL gv_rel_ses(void* p) { gv_free(p, GV_SES); }
static void YEYE__ORTCALL gv_rel_val(void* p) { gv_free(p, GV_VAL); }
static const void* YEYE__ORTCALL gv_api(uint32_t v) { return v <= YEYE__ORT_API_VERSION ? (const void*)g_gtab : NULL; }

/* v0.6.3, ysp/rt.h's virtual clock: until v0.6.2 the workers slept on it,
 * so they waited for the driver to move the clock and a close joined them
 * forever, and the stage times read it, 0. A hang ends the process here:
 * a watchdog on OS sleeps (a yrt sleep off the driver waits for it) */
static volatile int g_vwd_stop;
static void* vclock_watchdog(void* arg) {
    int64_t end = yrt_real_ns() + YRT_S(20);
    (void)arg;
    while (!__atomic_load_n(&g_vwd_stop, __ATOMIC_ACQUIRE)) {
        struct timespec ts = { 0, 20000000L };
        if (yrt_real_ns() > end) {
            printf("FAIL: the webcam on the virtual clock still waits after 20 s of real time\n");
            fflush(stdout);
            _exit(1);
        }
        nanosleep(&ts, NULL);
    }
    return NULL;
}
static int64_t vclock_now(void* ctx) { (void)ctx; return yrt_now_ns(); }
static const char* YEYE__ORTCALL gv_ver(void) { return "1.99.0-fake"; }
static const yeye__ort_base g_gv_base = { gv_api, gv_ver };
#define GV_SET(slot, f) do { void (*fp_)(void); memcpy(&fp_, &(f), sizeof fp_); g_gtab[YEYE__ORT_##slot] = fp_; } while (0)

static void unit_ort_given(void) {
    static const char* const names[3] = { "face_detector.onnx", "face_landmarks.onnx", "eye_embedding.onnx" };
    yeye__ort_create_env_t f_env = gv_env;
    yeye__ort_meminfo_t f_mem = gv_mem;
    yeye__ort_out_t f_opt = gv_opt;
    yeye__ort_opt_int_t f_int = gv_opt_int;
    yeye__ort_config_t f_cfg = gv_cfg;
    yeye__ort_session_array_t f_ses = gv_ses;
    yeye__ort_tensor_t f_ten = gv_tensor;
    yeye__ort_run_t f_run = gv_run;
    yeye__ort_errmsg_t f_msg = fake_msg;
    yeye__ort_release_t r_st = fake_release, r_env = gv_rel_env, r_mem = gv_rel_mem, r_opt = gv_rel_opt, r_ses = gv_rel_ses,
                        r_val = gv_rel_val;
    static uint8_t px[64 * 48 * 3];
    yeye_desc d;
    yeye_cam_desc cd;
    yeye_info info;
    yeye_cam_stats cs;
    yeye_frame f;
    char dir[96], file[160];
    int i, k;
    int64_t until;
    GV_SET(GET_ERROR_MESSAGE, f_msg);
    GV_SET(CREATE_ENV, f_env);
    GV_SET(CREATE_SESSION_FROM_ARRAY, f_ses);
    GV_SET(RUN, f_run);
    GV_SET(CREATE_SESSION_OPTIONS, f_opt);
    GV_SET(SET_SESSION_EXECUTION_MODE, f_int);
    GV_SET(SET_SESSION_LOG_SEVERITY_LEVEL, f_int);
    GV_SET(SET_SESSION_GRAPH_OPTIMIZATION_LEVEL, f_int);
    GV_SET(SET_INTRA_OP_NUM_THREADS, f_int);
    GV_SET(SET_INTER_OP_NUM_THREADS, f_int);
    GV_SET(CREATE_TENSOR_WITH_DATA_AS_ORT_VALUE, f_ten);
    GV_SET(CREATE_CPU_MEMORY_INFO, f_mem);
    GV_SET(RELEASE_ENV, r_env);
    GV_SET(RELEASE_STATUS, r_st);
    GV_SET(RELEASE_MEMORY_INFO, r_mem);
    GV_SET(RELEASE_SESSION, r_ses);
    GV_SET(RELEASE_VALUE, r_val);
    GV_SET(RELEASE_SESSION_OPTIONS, r_opt);
    GV_SET(ADD_SESSION_CONFIG_ENTRY, f_cfg);
    /* the backend reads the model files itself; their bytes go to the table */
    snprintf(dir, sizeof dir, "/tmp/ysp_eye_cam_given_%d", (int)getpid());
    CHECK(mkdir(dir, 0700) == 0);
    for (i = 0; i < 3; i++) {
        snprintf(file, sizeof file, "%s/%s", dir, names[i]);
        CHECK(write_file(file, "the fake runtime reads nothing of this\n"));
    }
    memset(&d, 0, sizeof d);
    memset(&cd, 0, sizeof cd);
    cd.model_dir = dir;
    cd.max_w = 64;
    cd.max_h = 48;
    d.backend = YEYE_BACKEND_WEBCAM;
    d.device = 1;
    d.screen_w = 800;
    d.screen_h = 600;
    d.cam = &cd;
    /* a table older than 1.16 handed in: the open fails at once, as a
     * loaded one would */
    {
        static const yeye__ort_base old = { fake_api_old, fake_ver_old };
        cd.ort_api_base = &old;
        CHECK(!yeye_open(&g_eye_given, &d) && strstr(yeye_error(&g_eye_given), "1.15.1 is older than 1.16") != NULL);
        yeye_close(&g_eye_given);
    }
    /* a base with no GetApi: refused, never called */
    {
        static const yeye__ort_base none = { NULL, fake_ver_old };
        cd.ort_api_base = &none;
        CHECK(!yeye_open(&g_eye_given, &d) && strstr(yeye_error(&g_eye_given), "without GetApi") != NULL);
        yeye_close(&g_eye_given);
    }
    cd.ort_api_base = &g_gv_base;
    d.lib_path = "/nonexistent/libonnxruntime.so";   /* not read */
    memset(g_gv_made, 0, sizeof g_gv_made);
    memset(g_gv_freed, 0, sizeof g_gv_freed);
    g_gv_runs = 0;
    CHECK(yeye_open(&g_eye_given, &d));
    k = yeye_wait_running(&g_eye_given, YRT_S(10));
    CHECK(k == YEYE_RUNNING);
    yeye_info_get(&g_eye_given, &info);
    printf("unit: a table handed in: %s, %s, %s\n", yeye_state_name(k), info.lib, info.lib_path);
    CHECK(strcmp(info.lib, "onnxruntime 1.99.0-fake") == 0 && strcmp(info.lib_path, "(desc.cam.ort_api_base)") == 0);
    memset(&f, 0, sizeof f);
    memset(px, 128, sizeof px);
    memset(&cs, 0, sizeof cs);
    f.pixels = px;
    f.w = 64;
    f.h = 48;
    f.pitch = 64 * 3;
    f.format = YEYE_PIX_RGB24;
    until = yrt_now_ns() + YRT_S(5);
    do {
        CHECK(yeye_cam_feed(&g_eye_given, &f) == YEYE_OK);
        yrt_sleep_ns(YRT_MS(20));
        CHECK(yeye_cam_stats_get(&g_eye_given, &cs) == YEYE_OK);
    } while (cs.processed < 5 && yrt_now_ns() < until);
    printf("unit: a table handed in: %llu frames processed, %llu with a face, %d runs\n", (unsigned long long)cs.processed,
           (unsigned long long)cs.faces, __atomic_load_n(&g_gv_runs, __ATOMIC_RELAXED));
    CHECK(cs.processed >= 5 && cs.faces == 0 && __atomic_load_n(&g_gv_runs, __ATOMIC_RELAXED) >= 5);
    yeye_close(&g_eye_given);
    /* every handle made through the table went back through it, once */
    printf("unit: a table handed in: made env %d mem %d opt %d ses %d val %d; freed %d %d %d %d %d\n", g_gv_made[GV_ENV],
           g_gv_made[GV_MEM], g_gv_made[GV_OPT], g_gv_made[GV_SES], g_gv_made[GV_VAL], g_gv_freed[GV_ENV],
           g_gv_freed[GV_MEM], g_gv_freed[GV_OPT], g_gv_freed[GV_SES], g_gv_freed[GV_VAL]);
    CHECK(g_gv_made[GV_SES] == 3 && g_gv_made[GV_VAL] == 10 && g_gv_made[GV_ENV] == 1);
    for (i = 0; i < GV_N; i++) CHECK(g_gv_made[i] == g_gv_freed[i]);
    /* the same on the virtual clock, manual with desc.now (a --sim run's
     * setup): the driver waits on OS sleeps, so the clock stands still. The
     * workers take frames on their real sleeps, the stage times are real,
     * and the close ends */
    {
        pthread_t wd;
        int64_t v0, t0;
        struct timespec ts = { 0, 2000000L };
        __atomic_store_n(&g_vwd_stop, 0, __ATOMIC_RELEASE);
        CHECK(pthread_create(&wd, NULL, vclock_watchdog, NULL) == 0);
        CHECK(yrt_virtual_begin(0) == 0);
        d.manual = true;
        d.now = vclock_now;
        CHECK(yeye_open(&g_eye_given, &d));
        CHECK(yeye_wait_running(&g_eye_given, YRT_S(10)) == YEYE_RUNNING);
        v0 = yrt_now_ns();
        t0 = yrt_real_ns();
        memset(&cs, 0, sizeof cs);
        do {
            CHECK(yeye_cam_feed(&g_eye_given, &f) == YEYE_OK);
            for (k = 0; k < 10; k++) {
                (void)yeye_poll(&g_eye_given);
                nanosleep(&ts, NULL);
            }
            CHECK(yeye_cam_stats_get(&g_eye_given, &cs) == YEYE_OK);
        } while (cs.processed < 5 && yrt_real_ns() - t0 < YRT_S(5));
        printf("unit: the virtual clock: %llu frames processed in %.1f ms of real time; detector mean %.4f ms, wait "
               "%.4f ms, total %.4f ms\n", (unsigned long long)cs.processed, (double)(yrt_real_ns() - t0) / 1e6,
               cs.stage[YEYE_CAM_DETECTOR].mean_ms, cs.stage[YEYE_CAM_WAIT].mean_ms, cs.stage[YEYE_CAM_TOTAL].mean_ms);
        CHECK(cs.processed >= 5 && yrt_now_ns() == v0);
        /* above 0, and below a second: a stage timed from a virtual read
         * to a real one is the host's uptime */
        CHECK(cs.stage[YEYE_CAM_DETECTOR].n >= 5 && cs.stage[YEYE_CAM_DETECTOR].mean_ms > 0.0);
        CHECK(cs.stage[YEYE_CAM_WAIT].mean_ms > 0.0 && cs.stage[YEYE_CAM_TOTAL].mean_ms > 0.0);
        for (k = 0; k < YEYE_CAM_STAGES; k++)
            if (cs.stage[k].n) CHECK(cs.stage[k].mean_ms >= 0.0 && cs.stage[k].max_ms < 1000.0);
        t0 = yrt_real_ns();
        yeye_close(&g_eye_given);
        printf("unit: the virtual clock: yeye_close in %.3f ms of real time\n", (double)(yrt_real_ns() - t0) / 1e6);
        CHECK(yrt_real_ns() - t0 < YRT_S(1));
        yrt_virtual_end();
        d.manual = false;
        d.now = NULL;
        __atomic_store_n(&g_vwd_stop, 1, __ATOMIC_RELEASE);
        pthread_join(wd, NULL);
    }
    for (i = 0; i < 3; i++) {
        snprintf(file, sizeof file, "%s/%s", dir, names[i]);
        remove(file);
    }
    /* v0.5.0: cam.model_dir naming a bundle file. Each session gets its
     * role's member, the TEXT records carry each member's hash, and a
     * bundle whose hash does not match fails the connect with the reason */
    {
        size_t bn = 0;
        uint8_t* b = bundle_std(YEYE__CAM_BUNDLE_FORMAT, NULL, &bn);
        uint8_t dg[32];
        char hx[65], want[160];
        yrt_ring_desc rd;
        yrt_ring ring;
        static unsigned char ring_mem[YRT_RING_BYTES(1 << 10)];
        static yrt_event ev[256];
        char mtext[2048];
        size_t mt = 0;
        int m, q;
        FILE* fp;
        snprintf(file, sizeof file, "%s/models.zip", dir);
        fp = fopen(file, "wb");
        CHECK(fp && fwrite(b, 1, bn, fp) == bn);
        if (fp) fclose(fp);
        memset(&rd, 0, sizeof rd);
        rd.memory = ring_mem;
        rd.bytes = sizeof ring_mem;
        CHECK(yrt_ring_open(&ring, &rd));
        d.ring = &ring;
        cd.model_dir = file;
        g_gv_nseen = 0;
        memset(g_gv_made, 0, sizeof g_gv_made);
        memset(g_gv_freed, 0, sizeof g_gv_freed);
        CHECK(yeye_open(&g_eye_given, &d));
        k = yeye_wait_running(&g_eye_given, YRT_S(10));
        CHECK(k == YEYE_RUNNING);
        CHECK(g_gv_nseen == 3);
        printf("unit: a bundle: %s, sessions got \"%s\", \"%s\", \"%s\"\n", yeye_state_name(k), g_gv_seen[0], g_gv_seen[1],
               g_gv_seen[2]);
        CHECK(strcmp(g_gv_seen[0], "DET: a ") == 0 && strcmp(g_gv_seen[1], "LM: a f") == 0 &&
              strcmp(g_gv_seen[2], "EMB: a ") == 0);
        yeye_close(&g_eye_given);
        CHECK(g_gv_made[GV_SES] == 3 && g_gv_freed[GV_SES] == 3);
        while ((m = yrt_ring_drain(&ring, ev, 256)) > 0)
            for (q = 0; q < m; q++)
                if (ev[q].source == YRT_SRC_EYE && ev[q].kind == YEYE_REC_TEXT && strncmp(ev[q].u.text, "model ", 6) == 0) {
                    size_t tk = strnlen(ev[q].u.text + 6, sizeof ev[q].u.text - 6);
                    if (mt + tk < sizeof mtext) { memcpy(mtext + mt, ev[q].u.text + 6, tk); mt += tk; }
                }
        mtext[mt] = '\0';
        yeye__sha256_of(g_femb, sizeof g_femb - 1, dg);
        yeye__cam_hex(dg, 32, hx);
        snprintf(want, sizeof want, "eye_embedding.onnx sha256:%s", hx);
        CHECK(strstr(mtext, want) != NULL);
        yrt_ring_close(&ring);
        d.ring = NULL;
        /* the embedding member changed after the manifest was written */
        free(b);
        b = bundle_std(YEYE__CAM_BUNDLE_FORMAT, NULL, &bn);
        {
            size_t fo, fl;
            CHECK(yeye__zip_find(b, bn, "eye_embedding.onnx", &fo, &fl) == 0);
            b[fo] ^= 0x20;
        }
        fp = fopen(file, "wb");
        CHECK(fp && fwrite(b, 1, bn, fp) == bn);
        if (fp) fclose(fp);
        g_gv_nseen = 0;
        CHECK(yeye_open(&g_eye_given, &d));
        CHECK(yeye_wait_running(&g_eye_given, YRT_S(10)) == YEYE_ERR_STATE && yeye_state(&g_eye_given) == YEYE_FAILED);
        printf("unit: a damaged bundle: %s\n", yeye_error(&g_eye_given));
        CHECK(strstr(yeye_error(&g_eye_given), "the model bundle") != NULL &&
              strstr(yeye_error(&g_eye_given), "eye_embedding.onnx: its SHA-256 is not the manifest's") != NULL);
        CHECK(g_gv_nseen == 0);
        yeye_close(&g_eye_given);
        free(b);
        remove(file);
        cd.model_dir = dir;
    }
    rmdir(dir);
}
#endif

static void unit_affinity(void) {
#if defined(__linux__)
    enum { W = 1024 / (8 * sizeof(unsigned long)) };
    const int bits = 8 * (int)sizeof(unsigned long);
    unsigned long m[W];
    char path[64], big[4096];
    size_t k = 0;
    int i, ok = 1;
    /* the list parser: ranges, a number at the end not cut, a list longer
     * than any buffer, bad input */
    snprintf(path, sizeof path, "/tmp/ysp_eye_cam_cpulist_%d", (int)getpid());
    CHECK(write_file(path, "0-3,8\n"));
    memset(m, 0, sizeof m);
    CHECK(yeye__cam_cpulist(path, m, W) == 1 && m[0] == 0x10Ful);
    CHECK(write_file(path, "12"));
    memset(m, 0, sizeof m);
    CHECK(yeye__cam_cpulist(path, m, W) == 1 && m[0] == 1ul << 12);
    for (i = 0; i < 1024; i += 2) k += (size_t)snprintf(big + k, sizeof big - k, i ? ",%d" : "%d", i);
    snprintf(big + k, sizeof big - k, "\n");
    CHECK(k > 2000 && write_file(path, big));
    memset(m, 0, sizeof m);
    CHECK(yeye__cam_cpulist(path, m, W) == 1);
    for (i = 0; i < 1024; i++) ok = ok && ((m[i / bits] >> (i % bits) & 1ul) == (unsigned long)(i % 2 == 0));
    CHECK(ok);
    CHECK(write_file(path, "1020-1030\n"));
    memset(m, 0, sizeof m);
    CHECK(yeye__cam_cpulist(path, m, W) == 1 && m[W - 1] == 0xFul << (bits - 4));
    CHECK(write_file(path, "\n"));
    memset(m, 0, sizeof m);
    CHECK(yeye__cam_cpulist(path, m, W) == 1 && m[0] == 0);
    CHECK(write_file(path, "3-,x"));
    CHECK(yeye__cam_cpulist(path, m, W) == 0);
    remove(path);
    CHECK(yeye__cam_cpulist(path, m, W) == 0);
    /* the rule, taskset-style */
    if (sysconf(_SC_NPROCESSORS_ONLN) < 6) {
        printf("unit: fewer than 6 CPUs online; the affinity cases skipped\n");
    } else {
        static const int p5[1] = { 5 }, p23[2] = { 2, 3 }, p2[1] = { 2 }, p3[1] = { 3 }, p4[1] = { 4 };
        /* the process on CPU 5 alone: nothing else to take, the mask stays */
        CHECK(aff_child(p5, 1, -1, -1, p5, 1) == 0);
        /* the process on 2 and 3, main pinned to 2, another thread on both:
         * 3, and never a CPU outside the two */
        CHECK(aff_child(p23, 2, 2, -1, p3, 1) == 0);
        /* launched on 2 and 3, every thread pinned to 2 before the open: 3
         * cannot be seen any more; the mask stays */
        CHECK(aff_child(p2, 1, -1, -1, p2, 1) == 0);
        /* desc.cam.cpus wins: CPU 4, outside the process's threads' */
        CHECK(aff_child(p23, 2, 2, 4, p4, 1) == 0);
        /* a CPU this machine lacks: refused, and said so */
        CHECK(aff_child(p23, 2, 2, 1000, p23, 2) == 2);
    }
#endif
}

static void unit_park(void) {
#if !defined(_WIN32)
    pthread_t th;
    void* ret;
    int64_t t0, waited;
    /* a close waits for the feed in progress, then no feed gets in */
    park_setup();
    pthread_create(&th, NULL, park_hold, NULL);
    while (!yeye__ld(&g_park_go)) {}
    t0 = yrt_now_ns();
    yeye__cam_unload(&g_pe);
    waited = yrt_now_ns() - t0;
    pthread_join(th, NULL);
    printf("unit: the close waited %.1f ms for a parked feed\n", waited / 1e6);
    CHECK(waited >= YRT_MS(40) && g_pe.feed_gate == 0 && claim_of(&g_pe) == 0 && yeye__camb(&g_pe)->mem == NULL);
    CHECK(yeye_cam_feed(&g_pe, NULL) == YEYE_ERR_STATE);
    /* feeds racing the close: every copy ends before the memory goes (the
     * sanitizers' runs check it), the last feed sees the gate shut */
    park_setup();
    pthread_create(&th, NULL, park_feed, NULL);
    while (!yeye__ld(&g_park_go)) {}
    yrt_sleep_ns(YRT_MS(10));
    yeye__cam_unload(&g_pe);
    pthread_join(th, &ret);
    printf("unit: %ld feeds raced the close\n", g_park_feeds);
    CHECK((int)(intptr_t)ret == YEYE_ERR_STATE && g_park_feeds > 0);
    /* an open never writes the claim and does not wait for it: refused
     * before a load, it returns at once with the claim still the
     * feeder's; a WEBCAM load that fails unloads, and the unload waits for
     * the holder (rule 4) */
    {
        yeye_desc d;
        yeye_cam_desc cd;
        park_setup();
        free(yeye__camb(&g_pe)->mem);
        pthread_create(&th, NULL, park_long, NULL);
        while (!yeye__ld(&g_park_go)) {}
        memset(&d, 0, sizeof d);
        memset(&cd, 0, sizeof cd);
        cd.model_dir = "/nonexistent";
        d.backend = YEYE_BACKEND_WEBCAM;
        d.device = 1;
        d.cam = &cd;
        d.screen_w = -1;   /* the core refuses it, before any load */
        t0 = yrt_now_ns();
        CHECK(!yeye_open(&g_pe, &d) && strstr(yeye_error(&g_pe), "screen_w") != NULL);
        waited = yrt_now_ns() - t0;
        CHECK(claim_of(&g_pe) == 1 && g_pe.feed_gate == 0 && waited < YRT_MS(100));
        d.screen_w = 100;
        d.screen_h = 100;
        /* no runtime at this path, whatever the environment names */
        d.lib_path = "/nonexistent/libonnxruntime.so";
        CHECK(!yeye_open(&g_pe, &d));
        waited = yrt_now_ns() - t0;
        printf("unit: a failed load's unload waited %.1f ms for a held claim\n", waited / 1e6);
        CHECK(waited >= YRT_MS(150) && claim_of(&g_pe) == 0 && g_pe.feed_gate == 0);
        pthread_join(th, NULL);
        /* the bounds of desc.cam come before the runtime */
        cd.max_rows = 8193;
        CHECK(!yeye_open(&g_pe, &d) && strstr(yeye_error(&g_pe), "max_rows 16 to 8192") != NULL);
        cd.max_rows = 8192;
        CHECK(!yeye_open(&g_pe, &d) && strstr(yeye_error(&g_pe), "max_rows") == NULL);
        CHECK(claim_of(&g_pe) == 0 && g_pe.feed_gate == 0);
    }
#endif
#if defined(__linux__)
    /* the worker never takes its creator's SCHED_FIFO: an elevated creator
     * would put the models' inference ahead of the frame loop */
    {
        park_setup();
        pthread_create(&th, NULL, park_elevated, NULL);
        pthread_join(th, &ret);
        if ((int)(intptr_t)ret == -1) {
            printf("unit: no SCHED_FIFO here (no rtprio grant); the worker's policy check skipped\n");
        } else {
            printf("unit: the worker of an elevated creator runs policy %d\n", (int)(intptr_t)ret);
            CHECK((int)(intptr_t)ret == SCHED_OTHER);
        }
        yeye__cam_unload(&g_pe);
    }
#endif
}

int main(int argc, char** argv) {
    /* the mutants' runs name one mode here, without arguments */
    char* only[3];
    const char* mode;
    if (argc < 2 && getenv("YSP_EYE_CAM_ONLY")) {
        only[0] = argv[0];
        only[1] = getenv("YSP_EYE_CAM_ONLY");
        only[2] = NULL;
        argc = 2;
        argv = only;
    }
    mode = argc >= 2 ? argv[1] : "";
    const char* dir = data_dir(argc, argv);
    if (argc < 2 || strcmp(mode, "unit") == 0) {
        unit_round();
        unit_ridge();
        unit_strip();
        unit_sha();
        unit_bundle();
        unit_face();
        unit_warp();
        unit_smooth();
        unit_stall_order();
        unit_cal();
        unit_cal_wait_order();
        unit_park();
        unit_affinity();
        unit_ort_fakes();
#if !defined(_WIN32)
        unit_ort_given();
#endif
        printf("unit: %d checks, %d failed\n", g_checks, g_fail);
    }
    if (argc < 2 || strcmp(mode, "fixtures") == 0) {
        if (!have_data(dir)) {
            printf("fixtures: no %s/preproc, skipped\n", dir);
            if (argc >= 2) return 77;
        } else {
            CHECK(fixture_strip(dir) == 0);
            CHECK(fixture_ridge(dir) == 0);
            printf("fixtures: %d checks, %d failed\n", g_checks, g_fail);
        }
    }
    if (argc < 2 || strcmp(mode, "node") == 0) {
        if (!have_data(dir)) {
            if (argc >= 2) return 77;
        } else {
            int rc = node_diff(dir);
            if (rc == 77 && argc >= 2) return 77;
        }
    }
    if (argc < 2 || strcmp(mode, "ort") == 0) {
        int threads = argc >= 4 ? atoi(argv[3]) : 1, reps = argc >= 5 ? atoi(argv[4]) : 1;
        if (!have_data(dir)) {
            if (argc >= 2) return 77;
        } else {
            int rc = ort_mode(dir, threads < 1 ? 1 : threads, reps < 1 ? 1 : reps);
            if (rc == 77 && argc >= 2) return 77;
        }
    }
    /* the "cam" mutants' run: the api has its own (cam_api) */
    if ((argc < 2 && !getenv("YSP_EYE_CAM_NO_API")) || strcmp(mode, "api") == 0) {
        /* 2 by default: a pool thread, so its spinning shows */
        int threads = argc >= 4 ? atoi(argv[3]) : 2;
        if (!have_data(dir)) {
            if (argc >= 2) return 77;
        } else {
            int rc = api_mode(dir, threads < 1 ? 1 : threads);
            if (rc == 77 && argc >= 2) return 77;
        }
    }
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
