/* ort_web.h - an ONNX Runtime C API table that forwards to onnxruntime-web,
 * for ysp/eye.h's webcam backend in a browser (docs/web.md, "Inference in
 * the browser"). Hand wort_api_base() to the backend in
 * yeye_cam_desc.ort_api_base (ysp/eye.h v0.3.0).
 *
 * The table fills only the OrtApi slots ysp/eye.h calls (docs/eye.md,
 * "Decisions: the webcam"; indices from onnxruntime_c_api.h, which only grows).
 * Sessions and runs go to onnxruntime-web, whose API returns Promises: the
 * calling thread (the backend's worker, a pthread) proxies each call to
 * the page's main thread and blocks until the Promise settles there. The
 * main thread runs the ysp/screen.h frame loop, which yields to the
 * browser between frames, so the Promises settle between frames.
 * onnxruntime-web itself runs in its own worker (ort.env.wasm.proxy), not
 * on the main thread.
 *
 * One onnxruntime-web instance runs one model at a time (its proxy answers
 * runs in order of arrival, and its WebGPU builds yield during a run), so
 * the runs of an instance wait in a lane. The page may load the bundle
 * twice and put the face models on one instance and the embedding on the
 * other, so that ysp/eye.h's two workers (v0.4.0) overlap: Module.wort.create
 * (u8, index), when set, makes each session and may mark it with .lane (runs
 * of different lanes overlap) and .ort (the instance whose Tensor it takes;
 * else Module.wort.ort).
 *
 * Requires -pthread, a cross-origin isolated page, and the page's
 * Module.wort = { ort } set before the first session (ort-web's global).
 * Export _wort_done (the build's EXPORTED_FUNCTIONS).
 *
 * Never call a session's Run or creation from the main thread: it would
 * wait for a Promise that only the main thread can settle. Close the
 * tracker only when no run is in flight (wort_busy() is 0): the close
 * joins the worker on the main thread.
 */
#ifndef ORT_WEB_H
#define ORT_WEB_H

#include <emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* OrtApi slots by index (onnxruntime_c_api.h; tests/compile/onnxruntime_abi.cpp
 * checks ysp/eye.h's copy of these against the real header) */
enum {
    WORT_GET_ERROR_MESSAGE = 2, WORT_CREATE_ENV = 3, WORT_CREATE_SESSION_FROM_ARRAY = 8, WORT_RUN = 9,
    WORT_CREATE_SESSION_OPTIONS = 10, WORT_SET_SESSION_EXECUTION_MODE = 13, WORT_SET_SESSION_LOG_SEVERITY_LEVEL = 22,
    WORT_SET_SESSION_GRAPH_OPTIMIZATION_LEVEL = 23, WORT_SET_INTRA_OP_NUM_THREADS = 24, WORT_SET_INTER_OP_NUM_THREADS = 25,
    WORT_CREATE_TENSOR_WITH_DATA_AS_ORT_VALUE = 49, WORT_CREATE_CPU_MEMORY_INFO = 69, WORT_RELEASE_ENV = 92,
    WORT_RELEASE_STATUS = 93, WORT_RELEASE_MEMORY_INFO = 94, WORT_RELEASE_SESSION = 95, WORT_RELEASE_VALUE = 96,
    WORT_RELEASE_SESSION_OPTIONS = 100, WORT_ADD_SESSION_CONFIG_ENTRY = 130, WORT_NFN = 131
};

#define WORT_MAX_OUT 4
#define WORT_HIST 1024   /* the newest runs kept per session, for p50 and p99 */
#define WORT_SESSIONS 8

typedef struct wort_status { char msg[256]; } wort_status;
typedef struct wort_value {
    float*  data;
    size_t  bytes;
    int32_t shape[8];
    int     rank;
} wort_value;
typedef struct wort_session { int id; } wort_session;

/* One proxied call; it lives on the calling thread's stack. */
typedef struct wort_call {
    int         op;          /* 1 create, 2 run */
    int         session;     /* create: out; run: in */
    const void* bytes;       /* create */
    size_t      len;
    const char* in_name;     /* run */
    const float* in;
    int32_t     in_count;
    const int32_t* in_shape;
    int32_t     in_rank;
    int32_t     nout;
    const char* out_names[WORT_MAX_OUT];
    float*      out_data[WORT_MAX_OUT];
    int32_t     out_count[WORT_MAX_OUT];
    int32_t     rc;
    double      t_call, t_main, t_done, run_ms;   /* emscripten_get_now(), ms */
    double      pre_ms;      /* run: the main thread's JavaScript before the run (input copy, lane wait) */
    char        err[200];
} wort_call;

/* Per session: the newest WORT_HIST runs, each as the queue to the main
 * thread, onnxruntime-web's own run (its Promise), the return to the
 * caller, and the whole call; ms. js: the rest of the call, on the main
 * thread around the run (the input's copy and Tensor, the wait for the
 * lane, the outputs' copy), and pre, its part before the run (the input
 * and the lane). sum: each of the six over every run, so that
 * a mean pairs with ysp/eye.h's stage means, which also cover every frame
 * (docs/web.md, "The landmarks stage, split"). */
typedef struct wort_hist {
    float    queue[WORT_HIST], run[WORT_HIST], back[WORT_HIST], total[WORT_HIST], js[WORT_HIST], pre[WORT_HIST];
    uint32_t n;
    char     name[32];
    double   create_ms;
    double   sum_queue, sum_run, sum_back, sum_total, sum_js, sum_pre;
} wort_hist;

static wort_hist g_wort_hist[WORT_SESSIONS];
static pthread_mutex_t g_wort_mx = PTHREAD_MUTEX_INITIALIZER;
static volatile int32_t g_wort_busy;
static char g_wort_version[48] = "web";

static void* wort_status_new(const char* msg) {
    wort_status* s = (wort_status*)malloc(sizeof *s);
    if (s) snprintf(s->msg, sizeof s->msg, "%s", msg);
    return s;
}

/* The JavaScript half. Module.wort holds ort and the sessions. */
EM_JS(void, wort_js_call, (void* ctx, wort_call* c, int op, int session, const void* bytes, int len, const char* in_name,
                           const float* inp, int in_count, const int32_t* in_shape, int in_rank, int nout,
                           const char* const* out_names, float* const* out_data, const int32_t* out_count), {
    const W = Module['wort'];
    const tIn = performance.now();
    const done = (rc, msg, runMs, value, preMs) =>
        Module['_wort_done'](ctx, c, rc, msg ? stringToNewUTF8(String(msg).slice(0, 190)) : 0, runMs || 0, value || 0, preMs || 0);
    if (!W || !W.ort) { done(1, 'onnxruntime-web is not loaded (Module.wort.ort)'); return; }
    W.sessions = W.sessions || [];
    if (op === 1) {
        const t0 = performance.now(), index = W.sessions.length;
        const u8 = HEAPU8.slice(bytes, bytes + len);
        W.sessions.push(null);   /* the slot, so a second creation gets the next index */
        const made = W.create ? W.create(u8, index)
                              : W.ort.InferenceSession.create(u8, W.sessionOptions || { executionProviders: ['wasm'], graphOptimizationLevel: 'all' });
        Promise.resolve(made)
            .then((s) => {
                W.sessions[index] = s;
                done(0, null, performance.now() - t0, index);
            })
            .catch((e) => done(2, 'onnxruntime-web: ' + (e && e.message ? e.message : e)));
        return;
    }
    const s = W.sessions[session];
    if (!s) { done(3, 'no such session'); return; }
    const dims = [];
    for (let i = 0; i < in_rank; i++) dims.push(HEAP32[(in_shape >> 2) + i]);
    const feeds = {};
    feeds[UTF8ToString(in_name)] = new (s.ort || W.ort).Tensor('float32', HEAPF32.slice(inp >> 2, (inp >> 2) + in_count), dims);
    const names = [];
    for (let i = 0; i < nout; i++) names.push(UTF8ToString(HEAPU32[(out_names >> 2) + i]));
    /* One run at a time per instance: onnxruntime-web's proxy answers its
     * runs in order of arrival, and a run of its WebGPU builds yields while
     * the GPU works, so a second run would get the first's answer. A
     * session made by W.create may name its instance's lane. */
    const lane = s.lane || 0;
    W.lanes = W.lanes || [];
    let t0 = 0;
    const p = (W.lanes[lane] || Promise.resolve()).then(() => { t0 = performance.now(); return s.run(feeds, names); });
    W.lanes[lane] = p.catch(() => {});
    p.then((r) => {
        const t1 = performance.now();
        for (let i = 0; i < nout; i++) {
            const t = r[names[i]], want = HEAP32[(out_count >> 2) + i];
            if (!t || t.data.length !== want) {
                done(4, 'output ' + names[i] + ': ' + (t ? t.data.length : 'none') + ' values, expected ' + want, t1 - t0, 0, t0 - tIn);
                return;
            }
            HEAPF32.set(t.data, HEAPU32[(out_data >> 2) + i] >> 2);
            if (t.dispose) t.dispose();
        }
        done(0, null, t1 - t0, 0, t0 - tIn);
    }).catch((e) => done(5, 'onnxruntime-web: ' + (e && e.message ? e.message : e)));
})

EM_JS(void, wort_js_release, (int session), {
    const W = Module['wort'];
    if (W && W.sessions && W.sessions[session]) {
        const s = W.sessions[session];
        W.sessions[session] = null;
        s.release().catch(() => {});   /* not awaited: nothing waits for it */
    }
})

/* onnxruntime-web's version and what runs it, for yeye_info.lib and the page. */
EM_JS(void, wort_js_version, (char* out, int n), {
    const W = Module['wort'];
    const v = W && W.ort && W.ort.env && W.ort.env.versions ? (W.ort.env.versions.web || '?') : '?';
    stringToUTF8('web ' + v, out, n);
})

EM_JS_DEPS(wort_deps, "$stringToUTF8,$stringToNewUTF8,$UTF8ToString")

/* The main thread: the Promise settled. msg: malloc'd by stringToNewUTF8. */
EMSCRIPTEN_KEEPALIVE void wort_done(em_proxying_ctx* ctx, wort_call* c, int rc, char* msg, double run_ms, int value,
                                    double pre_ms) {
    c->rc = rc;
    if (c->op == 1) c->session = value;
    c->run_ms = run_ms;
    c->pre_ms = pre_ms;
    c->t_done = emscripten_get_now();
    if (msg) {
        snprintf(c->err, sizeof c->err, "%s", msg);
        free(msg);
    }
    emscripten_proxy_finish(ctx);
}

static void wort_main(em_proxying_ctx* ctx, void* arg) {
    wort_call* c = (wort_call*)arg;
    c->t_main = emscripten_get_now();
    wort_js_call(ctx, c, c->op, c->session, c->bytes, (int)c->len, c->in_name, c->in, c->in_count, c->in_shape, c->in_rank,
                 c->nout, c->out_names, c->out_data, c->out_count);
}

/* Blocks the calling thread (never the main one) until the call settles. */
static int wort_proxy(wort_call* c) {
    if (emscripten_is_main_runtime_thread()) {
        snprintf(c->err, sizeof c->err, "ort_web: a session call on the main thread would never settle");
        return -1;
    }
    c->t_call = emscripten_get_now();
    c->rc = -1;
    c->err[0] = '\0';
    __atomic_fetch_add(&g_wort_busy, 1, __ATOMIC_ACQ_REL);
    if (!emscripten_proxy_sync_with_ctx(emscripten_proxy_get_system_queue(), emscripten_main_runtime_thread_id(), wort_main, c)) {
        snprintf(c->err, sizeof c->err, "ort_web: the call could not reach the main thread");
        c->rc = -1;
    }
    __atomic_fetch_sub(&g_wort_busy, 1, __ATOMIC_ACQ_REL);
    return c->rc;
}

/* --- the table's functions --- */

static const char* wort_errmsg(const void* st) { return st ? ((const wort_status*)st)->msg : ""; }
static void wort_release_status(void* st) { free(st); }
static void* wort_create_env(int level, const char* id, void** out) { (void)level; (void)id; *out = malloc(1); return NULL; }
static void* wort_create_meminfo(int a, int b, void** out) { (void)a; (void)b; *out = malloc(1); return NULL; }
static void* wort_create_options(void** out) { *out = malloc(1); return NULL; }
/* Threads and spinning are onnxruntime-web's (ort.env.wasm.numThreads,
 * set by the page): one setting for every session. */
static void* wort_opt_int(void* o, int v) { (void)o; (void)v; return NULL; }
static void* wort_config(void* o, const char* k, const char* v) { (void)o; (void)k; (void)v; return NULL; }
static void wort_release_plain(void* p) { free(p); }

static void* wort_create_session(const void* env, const void* bytes, size_t len, const void* opt, void** out) {
    wort_call c;
    wort_session* s;
    (void)env; (void)opt;
    *out = NULL;
    memset(&c, 0, sizeof c);
    c.op = 1;
    c.bytes = bytes;
    c.len = len;
    if (wort_proxy(&c) != 0) return wort_status_new(c.err[0] ? c.err : "ort_web: session creation failed");
    s = (wort_session*)malloc(sizeof *s);
    if (!s) return wort_status_new("ort_web: no memory");
    s->id = c.session;
    if (c.session >= 0 && c.session < WORT_SESSIONS) {
        pthread_mutex_lock(&g_wort_mx);
        g_wort_hist[c.session].create_ms = c.run_ms;
        pthread_mutex_unlock(&g_wort_mx);
    }
    *out = s;
    return NULL;
}

static void wort_release_main(void* p) { wort_js_release(((wort_session*)p)->id); }

/* The release is synchronous in JavaScript (its Promise is not awaited),
 * so a main thread blocked in a join still runs it from its queue. */
static void wort_release_session(void* p) {
    wort_session* s = (wort_session*)p;
    if (!s) return;
    if (emscripten_is_main_runtime_thread()) wort_js_release(s->id);
    else emscripten_proxy_sync(emscripten_proxy_get_system_queue(), emscripten_main_runtime_thread_id(), wort_release_main, s);
    free(s);
}

static void* wort_create_tensor(const void* mem, void* data, size_t bytes, const int64_t* shape, size_t rank, int type,
                                void** out) {
    wort_value* v;
    size_t i;
    (void)mem;
    *out = NULL;
    if (type != 1 /* FLOAT */ || rank > 8) return wort_status_new("ort_web: float tensors of rank 8 or less only");
    v = (wort_value*)calloc(1, sizeof *v);
    if (!v) return wort_status_new("ort_web: no memory");
    v->data = (float*)data;
    v->bytes = bytes;
    v->rank = (int)rank;
    for (i = 0; i < rank; i++) v->shape[i] = (int32_t)shape[i];
    *out = v;
    return NULL;
}

static void* wort_run(void* session, const void* run_opt, const char* const* in_names, const void* const* ins, size_t n_in,
                      const char* const* out_names, size_t n_out, void** outs) {
    const wort_session* s = (const wort_session*)session;
    const wort_value* in = (const wort_value*)ins[0];
    wort_call c;
    size_t i;
    (void)run_opt;
    if (n_in != 1 || n_out > WORT_MAX_OUT || !s || !in) return wort_status_new("ort_web: one input, at most 4 outputs");
    memset(&c, 0, sizeof c);
    c.op = 2;
    c.session = s->id;
    c.in_name = in_names[0];
    c.in = in->data;
    c.in_count = (int32_t)(in->bytes / sizeof(float));
    c.in_shape = in->shape;
    c.in_rank = in->rank;
    c.nout = (int32_t)n_out;
    for (i = 0; i < n_out; i++) {
        const wort_value* o = (const wort_value*)outs[i];
        if (!o) return wort_status_new("ort_web: the outputs must be bound");
        c.out_names[i] = out_names[i];
        c.out_data[i] = o->data;
        c.out_count[i] = (int32_t)(o->bytes / sizeof(float));
    }
    if (wort_proxy(&c) != 0) return wort_status_new(c.err[0] ? c.err : "ort_web: run failed");
    if (s->id >= 0 && s->id < WORT_SESSIONS) {
        double back = emscripten_get_now();
        double q = c.t_main - c.t_call, bk = back - c.t_done, tot = back - c.t_call;
        double js = (c.t_done - c.t_main) - c.run_ms;   /* the main thread's part around the run */
        wort_hist* h = &g_wort_hist[s->id];
        uint32_t k;
        pthread_mutex_lock(&g_wort_mx);
        k = h->n % WORT_HIST;
        h->queue[k] = (float)q;
        h->run[k] = (float)c.run_ms;
        h->back[k] = (float)bk;
        h->total[k] = (float)tot;
        h->js[k] = (float)js;
        h->pre[k] = (float)c.pre_ms;
        h->sum_pre += c.pre_ms;
        h->sum_queue += q;
        h->sum_run += c.run_ms;
        h->sum_back += bk;
        h->sum_total += tot;
        h->sum_js += js;
        if (!h->name[0]) snprintf(h->name, sizeof h->name, "%s", in_names[0]);
        h->n++;
        pthread_mutex_unlock(&g_wort_mx);
    }
    return NULL;
}

typedef struct wort_base_t {
    const void* (*get_api)(uint32_t version);
    const char* (*get_version)(void);
} wort_base_t;

static void (*g_wort_tab[WORT_NFN])(void);

static const void* wort_get_api(uint32_t version) { return version >= 1 && version <= 16 ? (const void*)g_wort_tab : NULL; }
static const char* wort_get_version(void) { return g_wort_version; }
static const wort_base_t g_wort_base = { wort_get_api, wort_get_version };

#define WORT_SET(slot, f) do { void (*fp_)(void); memcpy(&fp_, &(f), sizeof fp_); g_wort_tab[WORT_##slot] = fp_; } while (0)

/* Once, on the main thread, after the page set Module.wort.ort. */
static const void* wort_api_base(void) {
    const char* (*f_msg)(const void*) = wort_errmsg;
    void (*r_status)(void*) = wort_release_status, (*r_plain)(void*) = wort_release_plain, (*r_ses)(void*) = wort_release_session;
    void* (*f_env)(int, const char*, void**) = wort_create_env;
    void* (*f_mem)(int, int, void**) = wort_create_meminfo;
    void* (*f_opt)(void**) = wort_create_options;
    void* (*f_int)(void*, int) = wort_opt_int;
    void* (*f_cfg)(void*, const char*, const char*) = wort_config;
    void* (*f_ses)(const void*, const void*, size_t, const void*, void**) = wort_create_session;
    void* (*f_ten)(const void*, void*, size_t, const int64_t*, size_t, int, void**) = wort_create_tensor;
    void* (*f_run)(void*, const void*, const char* const*, const void* const*, size_t, const char* const*, size_t, void**) = wort_run;
    WORT_SET(GET_ERROR_MESSAGE, f_msg);
    WORT_SET(CREATE_ENV, f_env);
    WORT_SET(CREATE_SESSION_FROM_ARRAY, f_ses);
    WORT_SET(RUN, f_run);
    WORT_SET(CREATE_SESSION_OPTIONS, f_opt);
    WORT_SET(SET_SESSION_EXECUTION_MODE, f_int);
    WORT_SET(SET_SESSION_LOG_SEVERITY_LEVEL, f_int);
    WORT_SET(SET_SESSION_GRAPH_OPTIMIZATION_LEVEL, f_int);
    WORT_SET(SET_INTRA_OP_NUM_THREADS, f_int);
    WORT_SET(SET_INTER_OP_NUM_THREADS, f_int);
    WORT_SET(CREATE_TENSOR_WITH_DATA_AS_ORT_VALUE, f_ten);
    WORT_SET(CREATE_CPU_MEMORY_INFO, f_mem);
    WORT_SET(RELEASE_ENV, r_plain);
    WORT_SET(RELEASE_STATUS, r_status);
    WORT_SET(RELEASE_MEMORY_INFO, r_plain);
    WORT_SET(RELEASE_SESSION, r_ses);
    WORT_SET(RELEASE_VALUE, r_plain);
    WORT_SET(RELEASE_SESSION_OPTIONS, r_plain);
    WORT_SET(ADD_SESSION_CONFIG_ENTRY, f_cfg);
    wort_js_version(g_wort_version, (int)sizeof g_wort_version);
    return &g_wort_base;
}

/* Calls in flight: the tracker may close only at 0. */
static int wort_busy(void) { return __atomic_load_n(&g_wort_busy, __ATOMIC_ACQUIRE); }

#endif /* ORT_WEB_H */
