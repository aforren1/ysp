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
 *   eye_cam_test
 *       unit, then fixtures and node when their inputs are there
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
    CHECK(yeye__cam_strip(rgb, 64, 48, 64 * 3, lm, gray, &cm, out, &b, &mean, &sd) == 1);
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
        CHECK(yeye__cam_strip(rgb, 64, 48, 64 * 3, lm, gray, &cm, out, &b, NULL, NULL) == 1);
        CHECK(yeye__cam_strip(padded, 64, 48, 64 * 3 + 8, lm, gray, &cm, out2, &b, NULL, NULL) == 1);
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
            CHECK(yeye__cam_strip(frame, w, h, w * 3, lm, gray, &cm, q, &b, NULL, NULL) == 1);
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
            got = yeye__cam_strip(rgb, (int)w, (int)h, (int)w * 3, lm, gray, &cm, q, &b, &mean, &sd);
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

int main(int argc, char** argv) {
    const char* mode = argc >= 2 ? argv[1] : "";
    const char* dir = data_dir(argc, argv);
    if (argc < 2 || strcmp(mode, "unit") == 0) {
        unit_round();
        unit_ridge();
        unit_strip();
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
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
