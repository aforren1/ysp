/* cam_run.c - ysp/eye.h's webcam pipeline on raw frames, for the model size
 * study (docs/eye_cam_models.md). Not a test; a measuring tool.
 *
 *   cam_run frames MODELS RGB W H N OUT THREADS REPS video|image
 *       every frame of RGB (N frames of W x H RGB24, 40 ms apart) through
 *       yeye__cam_frame() with the three models in MODELS; writes OUT, one
 *       record per frame of the first run (REC_FLOATS below), and prints each
 *       stage's time over REPS runs
 *       CAM_RUN_DUMP=PREFIX also writes PREFIX_det.f32 and PREFIX_lm.f32, the
 *       detector and landmark input tensors of every 4th frame where both ran
 *   cam_run strips MODELS STRIPS OUT THREADS REPS
 *       the embedding model alone on fixed strips (STRIPS: 144 x 36 bytes
 *       each, as eye.h feeds them); writes OUT, 129 floats per strip
 *       (cal_weight, then the embedding), and prints the time per strip
 *   cam_run load MODELS THREADS REPS
 *       yeye__cam_net_open() REPS times on one runtime environment: what a
 *       connect pays to read MODELS (a folder or a bundle), hash the
 *       models and create the three sessions; prints the median and range
 *
 * The runtime: $YSP_ONNXRUNTIME_PATH. The session settings are eye.h's own
 * (yeye__ort_session: THREADS intra-op, 1 inter-op, no spinning, all graph
 * optimizations), so the times are what the backend's worker sees.
 *
 * Build (repository root):
 *     gcc -std=c99 -O2 -Iinclude tools/eye_cam_shrink/cam_run.c -o cam_run -lm -ldl -lpthread
 */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* per frame: face, presence, 478 x 3 landmarks (frame fractions), the box
 * (left, top, right, bottom), strip_ok, cal_weight, 128 embedding, as
 * float32, then the 5184 strip bytes */
#define REC_FLOATS (2 + 3 * YEYE__CAM_NLM + 4 + 2 + 128)

static int cmp_i64(const void* a, const void* b) {
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

static void times_line(const char* what, int64_t* t, int n) {
    if (n <= 0) { printf("%-10s n 0\n", what); return; }
    qsort(t, (size_t)n, sizeof *t, cmp_i64);
    printf("%-10s n %5d median %7.3f ms p99 %7.3f min %7.3f max %7.3f\n", what, n, t[n / 2] / 1e6,
           t[(int)(0.99 * (n - 1))] / 1e6, t[0] / 1e6, t[n - 1] / 1e6);
}

static uint8_t* slurp(const char* path, size_t* n) {
    FILE* f = fopen(path, "rb");
    uint8_t* p;
    long k;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (k = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return NULL; }
    p = (uint8_t*)malloc((size_t)k + 1);
    if (p && fread(p, 1, (size_t)k, f) != (size_t)k) { free(p); p = NULL; }
    fclose(f);
    if (p && n) *n = (size_t)k;
    return p;
}

static yeye__cam_net* open_net(const char* models, int threads) {
    static char err[512];
    char lib[512];
    yeye__cam_net* nt = (yeye__cam_net*)calloc(1, sizeof *nt);
    const char* path = getenv("YSP_ONNXRUNTIME_PATH");
    if (yeye__ort_load(&nt->ort, NULL, path ? path : "", lib, sizeof lib, err, sizeof err) != YEYE_OK ||
        yeye__ort_env_open(&nt->ort, err, sizeof err) != YEYE_OK ||
        yeye__cam_net_open(nt, models, threads, err, sizeof err) != YEYE_OK) {
        fprintf(stderr, "%s\n", err);
        exit(1);
    }
    fprintf(stderr, "ONNX Runtime %s, %d intra-op threads, models %s\n", nt->ort.version, threads, models);
    return nt;
}

static void close_net(yeye__cam_net* nt) {
    yeye__cam_net_close(nt);
    yeye__ort_env_close(&nt->ort);
    free(nt);
}

static int run_frames(char** a) {
    const char *models = a[0], *rgbp = a[1], *outp = a[5];
    int w = atoi(a[2]), h = atoi(a[3]), n = atoi(a[4]), threads = atoi(a[6]), reps = atoi(a[7]);
    int stream = strcmp(a[8], "video") == 0, i, k, r, nt_[YEYE__CAM_T_N] = { 0 }, faces = 0;
    static const char* const names[YEYE__CAM_T_N] = { "detector", "landmarks", "strip", "embedding" };
    int64_t* ts[YEYE__CAM_T_N + 1];
    int ntot = 0;
    size_t sz = 0;
    uint8_t* rgb = slurp(rgbp, &sz);
    uint8_t* gray = (uint8_t*)malloc((size_t)w * h);
    yeye__cam_net* nt;
    yeye__cam_track tr;
    yeye__cam_clahe_mem* cm = (yeye__cam_clahe_mem*)calloc(1, sizeof *cm);
    yeye__cam_out* out = (yeye__cam_out*)calloc(1, sizeof *out);
    char err[512];
    FILE* fo;
    const char* dump = getenv("CAM_RUN_DUMP");
    FILE *dump_det = NULL, *dump_lm = NULL;
    int every = 4, dumped = 0;
    if (!rgb || sz < (size_t)w * h * 3 * n) { fprintf(stderr, "short %s\n", rgbp); return 1; }
    if (dump && *dump) {
        char p[1024];
        snprintf(p, sizeof p, "%s_det.f32", dump);
        dump_det = fopen(p, "wb");
        snprintf(p, sizeof p, "%s_lm.f32", dump);
        dump_lm = fopen(p, "wb");
        if (!dump_det || !dump_lm) { fprintf(stderr, "cannot write %s_*\n", dump); return 1; }
    }
    nt = open_net(models, threads);
    fo = fopen(outp, "wb");
    for (k = 0; k <= YEYE__CAM_T_N; k++) ts[k] = (int64_t*)malloc(sizeof(int64_t) * (size_t)n * reps);
    for (r = 0; r < reps; r++) {
        memset(&tr, 0, sizeof tr);
        yeye__cam_smooth_reset(&tr.sm);
        for (i = 0; i < n; i++) {
            yeye__cam_img im;
            float rec[REC_FLOATS];
            int64_t tot = 0;
            im.p = rgb + (size_t)i * w * h * 3; im.w = w; im.h = h; im.pitch = w * 3; im.bpp = 3; im.r = 0; im.g = 1; im.b = 2;
            if (yeye__cam_frame(nt, &tr, &im, (int64_t)(r * n + i) * 40000000, stream, gray, cm, out, err, sizeof err) < 0) {
                fprintf(stderr, "%s\n", err);
                return 1;
            }
            for (k = 0; k < YEYE__CAM_T_N; k++)
                if (out->t_stage[k] >= 0) { ts[k][nt_[k]++] = out->t_stage[k]; if (k != YEYE__CAM_T_DET) tot += out->t_stage[k]; }
            if (out->face && out->strip_ok && out->t_stage[YEYE__CAM_T_DET] < 0) ts[YEYE__CAM_T_N][ntot++] = tot;
            if (r > 0) continue;
            /* the face models' input tensors, for drift checks of their
             * variants on real crops (image mode runs both on a frame) */
            if (dump_det && i % every == 0 && out->t_stage[YEYE__CAM_T_DET] >= 0 && out->t_stage[YEYE__CAM_T_LM] >= 0) {
                fwrite(nt->det_in, sizeof nt->det_in, 1, dump_det);
                fwrite(nt->lm_in, sizeof nt->lm_in, 1, dump_lm);
                dumped++;
            }
            faces += out->face && out->strip_ok;
            memset(rec, 0, sizeof rec);
            rec[0] = (float)out->face;
            rec[1] = out->presence;
            if (out->face) memcpy(rec + 2, out->lm, sizeof out->lm);
            k = 2 + 3 * YEYE__CAM_NLM;
            rec[k] = (float)out->box.left; rec[k + 1] = (float)out->box.top;
            rec[k + 2] = (float)out->box.right; rec[k + 3] = (float)out->box.bottom;
            rec[k + 4] = (float)out->strip_ok;
            rec[k + 5] = out->cal_weight;
            if (out->strip_ok) memcpy(rec + k + 6, out->emb, sizeof out->emb);
            fwrite(rec, sizeof rec, 1, fo);
            if (out->strip_ok) fwrite(out->strip, YEYE__CAM_STRIP, 1, fo);
            else { static const uint8_t z[YEYE__CAM_STRIP]; fwrite(z, YEYE__CAM_STRIP, 1, fo); }
        }
    }
    fclose(fo);
    if (dump_det) { fclose(dump_det); fclose(dump_lm); printf("dumped the face models' inputs of %d frames\n", dumped); }
    printf("frames %d, a face and a strip in %d, %s mode, %d runs\n", n, faces, stream ? "video" : "image", reps);
    for (k = 0; k < YEYE__CAM_T_N; k++) times_line(names[k], ts[k], nt_[k]);
    times_line("tracked", ts[YEYE__CAM_T_N], ntot);
    close_net(nt);
    return 0;
}

static int run_strips(char** a) {
    const char *models = a[0], *sp = a[1], *outp = a[2];
    int threads = atoi(a[3]), reps = atoi(a[4]), i, r, n, cnt = 0;
    size_t sz = 0;
    uint8_t* s = slurp(sp, &sz);
    int64_t* ts;
    yeye__cam_net* nt;
    char err[512];
    FILE* fo;
    if (!s) { fprintf(stderr, "no %s\n", sp); return 1; }
    n = (int)(sz / YEYE__CAM_STRIP);
    nt = open_net(models, threads);
    ts = (int64_t*)malloc(sizeof(int64_t) * (size_t)n * reps);
    fo = fopen(outp, "wb");
    /* one run before the clock: the arena's first allocations */
    {
        float e[128], wv;
        yeye__cam_embed(nt, s, e, &wv, err, sizeof err);
    }
    for (r = 0; r < reps; r++) {
        for (i = 0; i < n; i++) {
            float rec[129];
            int64_t t0 = yrt_now_ns();
            if (yeye__cam_embed(nt, s + (size_t)i * YEYE__CAM_STRIP, rec + 1, rec, err, sizeof err) < 0) {
                fprintf(stderr, "%s\n", err);
                return 1;
            }
            ts[cnt++] = yrt_now_ns() - t0;
            if (r == 0) fwrite(rec, sizeof rec, 1, fo);
        }
    }
    fclose(fo);
    printf("strips %d, %d runs\n", n, reps);
    times_line("embedding", ts, cnt);
    close_net(nt);
    return 0;
}

/* each open on a fresh net: a connect makes a new one too */
static int run_load(char** a) {
    const char* models = a[0];
    int threads = atoi(a[1]), reps = atoi(a[2]), r;
    yeye__cam_net* base = open_net(models, threads);
    int64_t* ts = (int64_t*)malloc(sizeof(int64_t) * (size_t)reps);
    char err[512];
    for (r = 0; r < reps; r++) {
        yeye__cam_net* nt = (yeye__cam_net*)calloc(1, sizeof *nt);
        int64_t t0;
        nt->ort = base->ort;
        t0 = yrt_now_ns();
        if (yeye__cam_net_open(nt, models, threads, err, sizeof err) != YEYE_OK) { fprintf(stderr, "%s\n", err); return 1; }
        ts[r] = yrt_now_ns() - t0;
        yeye__cam_net_close(nt);
        free(nt);
    }
    times_line("load", ts, reps);
    free(ts);
    close_net(base);
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 5 && strcmp(argv[1], "load") == 0) return run_load(argv + 2);
    if (argc == 11 && strcmp(argv[1], "frames") == 0) return run_frames(argv + 2);
    if (argc == 7 && strcmp(argv[1], "strips") == 0) return run_strips(argv + 2);
    fprintf(stderr, "usage: cam_run frames MODELS RGB W H N OUT THREADS REPS video|image\n"
                    "       cam_run strips MODELS STRIPS OUT THREADS REPS\n"
                    "       cam_run load MODELS THREADS REPS\n");
    return 2;
}
