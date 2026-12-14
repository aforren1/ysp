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
 *       references), and each stage's time per frame. The library: the
 *       build's YEYE_CAM_ORT, else $YSP_ONNXRUNTIME_PATH, else the system's;
 *       the models: $YSP_EYE_CAM_MODELS, else the build's. 77 without them
 *   eye_cam_test
 *       unit, then fixtures, node and ort when their inputs are there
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
        /* bounds about 5 times this machine's (docs/eye.md): a step that
         * differs from MediaPipe's moves landmarks by more */
        CHECK(both == n);
        CHECK(lm_sum / lm_n < (stream ? 0.05 : 0.02) && lm_max < (stream ? 0.7 : 0.1));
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
    CHECK(lines == 7 && worst < 1e-4 && worst_w < 1e-5);
}

static int ort_mode(const char* dir, int threads, int reps) {
    static const uint8_t emb_sha[32] = { 0x5a, 0x1a, 0x11, 0x1e, 0x37, 0xf9, 0x7b, 0xd5, 0x0f, 0xcf, 0xfc, 0xcb, 0xf6, 0x49, 0x8b, 0xf3,
                                         0x77, 0x70, 0x0d, 0x27, 0xcd, 0x4e, 0x3e, 0xa5, 0xbc, 0x5d, 0x23, 0x75, 0x41, 0xa3, 0xc7, 0x3a };
    char path[1024], lib[512];
    cam_ctx* c;
    int rc;
    snprintf(path, sizeof path, "%s/eye_embedding.onnx", models_dir());
    if (!file_exists(path)) { printf("ort: no models in %s, skipped\n", models_dir()); return 77; }
    c = (cam_ctx*)calloc(1, sizeof *c);
    c->net = (yeye__cam_net*)calloc(1, sizeof *c->net);
    rc = yeye__ort_load(&c->net->ort, ort_path(), lib, sizeof lib, c->err, sizeof c->err);
    if (rc != YEYE_OK) {
        printf("ort: %s, skipped\n", c->err);
        free(c->net);
        free(c);
        return 77;
    }
    printf("ort: ONNX Runtime %s from %s, %d intra-op thread%s\n", c->net->ort.version, lib, threads, threads > 1 ? "s" : "");
    rc = yeye__cam_net_open(c->net, models_dir(), threads, c->err, sizeof c->err);
    if (rc != YEYE_OK) printf("  %s\n", c->err);
    CHECK(rc == YEYE_OK);
    if (rc == YEYE_OK) {
        CHECK(memcmp(c->net->sha[2], emb_sha, 32) == 0);
        ort_emb(c, dir);
        ort_clip(c, dir, "face384", 1, reps);
        ort_clip(c, dir, "face384", 0, 1);
        ort_clip(c, dir, "face768", 1, reps);
        ort_clip(c, dir, "face768", 0, 1);
    }
    yeye__cam_net_close(c->net);
    yeye__ort_unload(&c->net->ort);
    free(c->net);
    free(c);
    printf("ort: %d checks, %d failed\n", g_checks, g_fail);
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

int main(int argc, char** argv) {
    const char* mode = argc >= 2 ? argv[1] : "";
    const char* dir = data_dir(argc, argv);
    if (argc < 2 || strcmp(mode, "unit") == 0) {
        unit_round();
        unit_ridge();
        unit_strip();
        unit_sha();
        unit_face();
        unit_warp();
        unit_smooth();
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
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
