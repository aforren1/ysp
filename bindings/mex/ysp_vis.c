/* ysp_vis.c - the ysp-vis core for MATLAB and Octave: ysp/screen.h, ysp/gfx.h, ysp/video.h
 *
 * One library holds the implementation and the one handle table; the thin
 * MEX files ysp_screen, ysp_gfx and ysp_video load it and pass their calls
 * here (ysp_vis_mex.h: the layout and the LIFETIME rule). Windows (MATLAB,
 * Octave) and macOS on arm64 (MATLAB; MAIN THREAD below).
 *
 *     h = ysp_screen('open', 'windowed', true);          % settles: 0.5 to 2.5 s
 *     g = ysp_gfx('open', h, 0.5);                      % background gray
 *     while true
 *         [f, quit] = ysp_screen('begin', h);           % quit: Shift+Esc and the like
 *         if ~isempty(quit), break; end
 *         ysp_gfx('begin', g);
 *         ysp_gfx('rect', g, [0 0 200 100], [1 1 1]);   % center x, y from the screen's center
 *         ysp_gfx('end', g);
 *         ysp_screen('flip', h);                        % at f.onset
 *     end
 *     r = ysp_screen('records', h);                     % every flip record, seconds and int64 ns
 *     ysp_screen('close', h);
 *
 * TIMES: seconds (double); rounded to the nearest ns for the C call; a
 * negative or NaN time is refused. Records, frames and events carry the
 * exact ns beside the seconds as int64.
 *
 * THREADS: on Windows the window belongs to ysp/screen.h's window thread,
 * so pause() between trials does not hang it (in Octave too). No MATLAB
 * callback runs on a C thread. On macOS every call runs on the process's
 * main thread (MAIN THREAD below).
 *
 * SHARING: ysp/audio.h and ysp/timeline.h are declarations here; their calls
 * go through the tables of ysp_audio and ysp_timeline, loaded from this
 * file's directory when first needed ('shared' loads them now).
 *
 * NATIVES: SDL3 is linked statically; ANGLE's libEGL and libGLESv2 (.dll on
 * Windows, .dylib on macOS) sit beside this file, and desc.angle_dir is
 * always this file's directory.
 *
 * MAIN THREAD (macOS). MATLAB runs a MEX function on its own thread, never
 * on the process's main thread: measured with pthread_main_np() in R2026b
 * on an M2 Mac mini (macOS 27.0.1) in the desktop, with -nodesktop, with
 * -nojvm and with -batch, 0 in each. Cocoa's windows, SDL's video, the GL
 * context and ysp/screen.h's METAL backend need the main thread, and
 * open() refuses another. MATLAB's main thread runs its NSApplication's run
 * loop, which serves the main dispatch queue in each of the four modes: a
 * block sent from a MEX function ran there 16 to 31 us later, and a
 * dispatch_sync round trip took 5 to 8 us at best and 9 to 11 us on
 * average (20 each). So on macOS each ysp_screen, ysp_gfx and ysp_video
 * call runs whole on the main queue while the MATLAB thread waits
 * (vx_hop). The calls stay in order, and one at a time: the queue is
 * serial and MATLAB's thread blocks. An error there leaves through
 * vx_err's longjmp back to the hop, on the main thread, and the MATLAB
 * thread raises it. A call that the main thread has not started after
 * VX_HOP_WAIT_S is withdrawn and raises <name>:main_thread, so a main
 * thread that never serves the queue cannot hang MATLAB. A call that has
 * started runs to its end.
 */
/* glibc declares dladdr(), which finds this file's directory
 * (ysp_share_mex_load), only with _GNU_SOURCE, before the first include. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "mex.h"

#define YSP_SHARE_MEX
#include "ysp_vis_core.h"
#include "ysp_vis_mex.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <setjmp.h>
#endif

/* ---- the module of the call ------------------------------------------------- */

static const char* vx_mod = "ysp_vis";   /* the error ids' prefix: the thin MEX called */

/* An error's text: room for find_display's list of every display (8192
 * bytes), which a shorter buffer cut. */
#define VX_MSG_CAP 8448

#if defined(__APPLE__)
/* The call that runs on the main thread now (vx_hop), or NULL. */
typedef struct vx_hop_call {
    int            which, nlhs, nrhs;
    void         (*fn)(void);   /* vx_on_main: a function instead of a command */
    mxArray**      plhs;
    const mxArray** prhs;
    jmp_buf        jb;
    int            failed;
    char           id[64], msg[VX_MSG_CAP];
    volatile int   state;   /* VX_HOP_*, changed with __atomic CAS */
    dispatch_semaphore_t done;
} vx_hop_call;
static vx_hop_call* vx_hop_now;
#endif

static void vx_err(const char* code, const char* fmt, ...) {
    char id[64], msg[VX_MSG_CAP];
    va_list ap;
    snprintf(id, sizeof id, "%s:%s", vx_mod, code);
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
#if defined(__APPLE__)
    if (vx_hop_now && pthread_main_np()) {
        /* on the main thread: mexErrMsgIdAndTxt must not unwind it, so the
         * error goes back to the hop and the MATLAB thread raises it */
        vx_hop_call* c = vx_hop_now;
        snprintf(c->id, sizeof c->id, "%s", id);
        snprintf(c->msg, sizeof c->msg, "%s", msg);
        c->failed = 1;
        longjmp(c->jb, 1);
    }
#endif
    mexErrMsgIdAndTxt(id, "%s", msg);
}

/* The enum names (bindings/share/ysp_vis_enums.h) through ysp_mex_enum.h,
 * which raises with pm_err and reads with pm_string: here they go through
 * vx_err, for the module of the call and the main-thread hop on macOS. */
#define YSP_MEX_UTIL_H
#if defined(__GNUC__) || defined(__clang__)
#define PM_FN static __attribute__((unused))
#else
#define PM_FN static
#endif
#define pm_err vx_err
PM_FN char* pm_string(const mxArray* a, const char* what) {
    if (!mxIsChar(a)) vx_err("arg", "%s must be a string", what);
    return mxArrayToString(a);
}
#include "ysp_mex_enum.h"

static const char* vx_code(int code) {
    switch (code) {
    case YSCR_ERR_ARG: return "arg";
    case YSCR_ERR_CLOSED: return "closed";
    case YSCR_ERR_TIMEOUT: return "timeout";
    case YSCR_ERR_LOST: return "lost";
    case YSCR_ERR_ORDER: return "order";
    case YSCR_ERR_NOT_IMPLEMENTED: return "not_implemented";
    case YSCR_ERR_REFUSED: return "refused";
    default: return "error";
    }
}

static const char* vx_gfx_code(int code) {
    switch (code) {
    case YGFX_ERR_ARG: case YGFX_ERR_RANGE: case YGFX_ERR_FORMAT: return "arg";
    case YGFX_ERR_CLOSED: return "closed";
    case YGFX_ERR_ORDER: return "order";
    case YGFX_ERR_LOST: return "lost";
    case YGFX_ERR_NOT_IMPLEMENTED: return "not_implemented";
    case YGFX_ERR_REFUSED: return "refused";
    default: return "error";
    }
}

/* ---- the handle table --------------------------------------------------------- */
/* A handle is a counter, never reused, starting at a number of this module's
 * own ('VS' x 2^32 + 1), so a handle of another ysp MEX is not taken. */

enum { VX_SCREEN = 1, VX_GFX = 2 };

typedef struct vx_node {
    uint64_t        id;
    int             kind;
    void*           obj;
    struct vx_node* next;
} vx_node;

static vx_node* vx_list = NULL;
static uint64_t vx_next_id = ((uint64_t)0x5653 << 32) + 1;
static int      vx_users = 0;

static uint64_t vx_register(int kind, void* obj) {
    vx_node* n = (vx_node*)malloc(sizeof *n);
    if (!n) return 0;
    n->id = vx_next_id++;
    n->kind = kind;
    n->obj = obj;
    n->next = vx_list;
    vx_list = n;
    return n->id;
}

static void vx_unregister(void* obj) {
    vx_node** p = &vx_list;
    while (*p) {
        if ((*p)->obj == obj) { vx_node* d = *p; *p = d->next; free(d); return; }
        p = &(*p)->next;
    }
}

static void* vx_lookup(const mxArray* a, int kind, const char* what) {
    uint64_t id = 0;
    vx_node* n;
    if (mxIsUint64(a) && mxGetNumberOfElements(a) == 1) id = *(const uint64_t*)mxGetData(a);
    else vx_err("handle", "%s: a handle (uint64) from %s('open')", what, kind == VX_SCREEN ? "ysp_screen" : "ysp_gfx");
    for (n = vx_list; n; n = n->next)
        if (n->id == id) {
            if (n->kind != kind) vx_err("handle", "%s: a %s handle is needed here", what, kind == VX_SCREEN ? "screen" : "gfx");
            return n->obj;
        }
    vx_err("handle", "%s: invalid or closed handle", what);
    return NULL;
}

static mxArray* vx_handle_out(uint64_t id) {
    mxArray* h = mxCreateNumericMatrix(1, 1, mxUINT64_CLASS, mxREAL);
    *(uint64_t*)mxGetData(h) = id;
    return h;
}

static void vx_gfx_drop(struct yv_gfx* g);   /* ysp_vis_gfx.inc */
static void vx_video_close_all(void);       /* ysp_vis_video.inc */

/* Closes and frees every object: movies first, then each gfx (its GL
 * objects before the context), then screens. */
static void vx_close_all(void) {
    int pass;
    vx_node* g;
    vx_video_close_all();
    /* each gfx with its stimuli, lists, groups and textures (and their
     * handles), and its timeline pins */
    for (g = vx_list; g;) {
        if (g->kind == VX_GFX) { vx_gfx_drop((yv_gfx*)g->obj); g = vx_list; }
        else g = g->next;
    }
    for (pass = 0; pass < 2; pass++) {
        vx_node** p = &vx_list;
        while (*p) {
            vx_node* n = *p;
            if ((pass == 0 && n->kind == VX_GFX) || (pass == 1 && n->kind == VX_SCREEN)) {
                *p = n->next;
                if (n->kind == VX_GFX) { yv_gfx_close((yv_gfx*)n->obj); yv_gfx_free_fonts((yv_gfx*)n->obj); free(n->obj); }
                else yv_free((yv_screen*)n->obj);
                free(n);
            } else {
                p = &n->next;
            }
        }
    }
}

static void vx_attach(void) { vx_users++; }

static int vx_on_main(void (*fn)(void));

static void vx_detach(void) {
    if (vx_users > 0) vx_users--;
    if (vx_users > 0) return;
    /* macOS: the windows and GL objects close on the main thread. A main
     * thread that does not take the call leaves them, and the owners'
     * modules they pin, to the process's end. */
    if (!vx_on_main(vx_close_all)) return;
    /* The movies and the gfx gave back their pins above; now the owners' modules. */
    ysp_share_mex_unload(ysp_audio_api_module);
    ysp_share_mex_unload(ysp_timeline_api_module);
    ysp_audio_api_module = ysp_timeline_api_module = NULL;
    ysp_audio_api_ptr = NULL;
    ysp_timeline_api_ptr = NULL;
}

/* ---- arguments --------------------------------------------------------------- */

static void vx_nargs(int nrhs, int need, const char* usage) {
    if (nrhs < need) vx_err("usage", "usage: %s", usage);
}

static double vx_scalar(const mxArray* a, const char* what) {
    if ((!mxIsNumeric(a) && !mxIsLogical(a)) || mxIsComplex(a) || mxGetNumberOfElements(a) != 1)
        vx_err("arg", "%s: a real scalar", what);
    return mxGetScalar(a);
}

static int64_t vx_seconds(const mxArray* a, const char* what, int negative) {
    int64_t ns = 0;
    if (yv_s_to_ns(vx_scalar(a, what), negative, &ns) < 0)
        vx_err("arg", "%s: seconds%s (NaN and Inf are refused)", what, negative ? "" : ", >= 0");
    return ns;
}

static void vx_string(const mxArray* a, char* buf, size_t cap, const char* what) {
    if (!mxIsChar(a) || mxGetString(a, buf, (mwSize)cap) != 0) vx_err("arg", "%s: a string (at most %d characters)", what, (int)cap - 1);
}

static int vx_bool(const mxArray* a, const char* what) { return vx_scalar(a, what) != 0.0; }

static mxArray* vx_i64(int64_t v) {
    mxArray* a = mxCreateNumericMatrix(1, 1, mxINT64_CLASS, mxREAL);
    *(int64_t*)mxGetData(a) = v;
    return a;
}

static mxArray* vx_d(double v) { return mxCreateDoubleScalar(v); }

/* ---- conversions ---------------------------------------------------------------- */

static const char* vx_record_f[] = { "index", "target", "target_ns", "planned", "planned_ns", "onset", "onset_ns",
                                     "residual", "residual_ns", "dropped", "missed", "late", "path", "tier", "flags",
                                     "phases", "code_risk", "subframes_ns" };
#define VX_REC_FIELDS 18

/* scr: the screen whose sub-frame layout the record may carry (NULL: none).
 * subframes_ns stays [] without one: no array made per record. */
static void vx_record_set(mxArray* s, size_t k, const yscr_record* r, const yscr_screen* scr) {
    mxArray* ph = mxCreateDoubleMatrix(1, YSCR_N_PHASES, mxREAL);
    double* p = mxGetPr(ph);
    int i;
    for (i = 0; i < YSCR_N_PHASES; i++) p[i] = r->phase_ns[i] == YSCR_PHASE_UNKNOWN ? mxGetNaN() : (double)r->phase_ns[i] / 1e9;
    mxSetFieldByNumber(s, k, 0, vx_d((double)r->index));
    mxSetFieldByNumber(s, k, 1, vx_d(yv_s(r->target)));
    mxSetFieldByNumber(s, k, 2, vx_i64(r->target));
    mxSetFieldByNumber(s, k, 3, vx_d(yv_s(r->planned)));
    mxSetFieldByNumber(s, k, 4, vx_i64(r->planned));
    mxSetFieldByNumber(s, k, 5, vx_d(yv_s(r->onset)));
    mxSetFieldByNumber(s, k, 6, vx_i64(r->onset));
    mxSetFieldByNumber(s, k, 7, vx_d(yv_s(r->residual)));
    mxSetFieldByNumber(s, k, 8, vx_i64(r->residual));
    mxSetFieldByNumber(s, k, 9, vx_d(r->dropped));
    mxSetFieldByNumber(s, k, 10, mxCreateLogicalScalar(r->dropped > 0));
    mxSetFieldByNumber(s, k, 11, mxCreateLogicalScalar((r->flags & YSCR_FLIP_LATE_TARGET) != 0));
    mxSetFieldByNumber(s, k, 12, vx_d(r->path));
    mxSetFieldByNumber(s, k, 13, vx_d(r->tier));
    mxSetFieldByNumber(s, k, 14, vx_d(r->flags));
    mxSetFieldByNumber(s, k, 15, ph);
    mxSetFieldByNumber(s, k, 16, vx_d(r->code_risk));
    if (scr && yscr_subframe_onset(scr, r, 0)) {
        mxArray* t = mxCreateNumericMatrix(1, r->subframes, mxINT64_CLASS, mxREAL);
        int64_t* q = (int64_t*)mxGetData(t);
        for (i = 0; i < r->subframes; i++) q[i] = yscr_subframe_onset(scr, r, i);
        mxSetFieldByNumber(s, k, 17, t);
    }
}

static mxArray* vx_records(const yscr_record* r, int n, const yscr_screen* scr) {
    mxArray* s = mxCreateStructMatrix(1, (size_t)(n > 0 ? n : 0), VX_REC_FIELDS, vx_record_f);
    int i;
    for (i = 0; i < n; i++) vx_record_set(s, (size_t)i, &r[i], scr);
    return s;
}

/* Records as one n x 16 double matrix (the open option frame='row'): index,
 * target, planned, onset, residual (s), dropped, path, tier, flags, then the
 * seven phases (s; NaN unknown; 1.5.0 added the extension phase). One array: a struct of records cost 3.5 us
 * a record in MATLAB and 94 us in Octave (bench_frame.m, 2026-10-27). */
#define VX_REC_COLS (9 + YSCR_N_PHASES)
static mxArray* vx_records_matrix(const yscr_record* r, int n) {
    mxArray* m = mxCreateDoubleMatrix((size_t)(n > 0 ? n : 0), VX_REC_COLS, mxREAL);
    double* p = mxGetPr(m);
    size_t N = (size_t)(n > 0 ? n : 0), i;
    int k;
    for (i = 0; i < N; i++) {
        const yscr_record* x = &r[i];
        p[i] = (double)x->index;
        p[i + N] = yv_s(x->target);
        p[i + 2 * N] = yv_s(x->planned);
        p[i + 3 * N] = yv_s(x->onset);
        p[i + 4 * N] = yv_s(x->residual);
        p[i + 5 * N] = x->dropped;
        p[i + 6 * N] = x->path;
        p[i + 7 * N] = x->tier;
        p[i + 8 * N] = x->flags;
        for (k = 0; k < YSCR_N_PHASES; k++)
            p[i + (size_t)(9 + k) * N] = x->phase_ns[k] == YSCR_PHASE_UNKNOWN ? mxGetNaN() : (double)x->phase_ns[k] / 1e9;
    }
    return m;
}

static mxArray* vx_frame(const yscr_frame* f, const yscr_screen* scr) {
    static const char* fn[] = { "onset", "onset_ns", "period", "period_ns", "index", "vblank", "done", "last",
                                "done_lost" };
    mxArray* s = mxCreateStructMatrix(1, 1, 9, fn);
    mxSetFieldByNumber(s, 0, 0, vx_d(yv_s(f->onset)));
    mxSetFieldByNumber(s, 0, 1, vx_i64(f->onset));
    mxSetFieldByNumber(s, 0, 2, vx_d(yv_s(f->period)));
    mxSetFieldByNumber(s, 0, 3, vx_i64(f->period));
    mxSetFieldByNumber(s, 0, 4, vx_d((double)f->index));
    mxSetFieldByNumber(s, 0, 5, vx_d((double)f->vblank));
    mxSetFieldByNumber(s, 0, 6, vx_records(f->done, f->n_done, scr));
    mxSetFieldByNumber(s, 0, 7, f->last ? vx_records(f->last, 1, scr) : mxCreateDoubleMatrix(0, 0, mxREAL));
    mxSetFieldByNumber(s, 0, 8, vx_d(f->done_lost));
    return s;
}

/* The frame without its records: one mxArray per scalar field. */
static mxArray* vx_frame_slim(const yscr_frame* f) {
    static const char* fn[] = { "onset", "onset_ns", "period", "period_ns", "index", "vblank", "n_done", "done_lost" };
    mxArray* s = mxCreateStructMatrix(1, 1, 8, fn);
    mxSetFieldByNumber(s, 0, 0, vx_d(yv_s(f->onset)));
    mxSetFieldByNumber(s, 0, 1, vx_i64(f->onset));
    mxSetFieldByNumber(s, 0, 2, vx_d(yv_s(f->period)));
    mxSetFieldByNumber(s, 0, 3, vx_i64(f->period));
    mxSetFieldByNumber(s, 0, 4, vx_d((double)f->index));
    mxSetFieldByNumber(s, 0, 5, vx_d((double)f->vblank));
    mxSetFieldByNumber(s, 0, 6, vx_d(f->n_done));
    mxSetFieldByNumber(s, 0, 7, vx_d(f->done_lost));
    return s;
}

/* The frame as one row: [onset period index vblank n_done done_lost]. */
static mxArray* vx_frame_row(const yscr_frame* f) {
    mxArray* r = mxCreateDoubleMatrix(1, 6, mxREAL);
    double* p = mxGetPr(r);
    p[0] = yv_s(f->onset);
    p[1] = yv_s(f->period);
    p[2] = (double)f->index;
    p[3] = (double)f->vblank;
    p[4] = f->n_done;
    p[5] = f->done_lost;
    return r;
}

static mxArray* vx_events(const yin_event* ev, int n) {
    static const char* f[] = { "t", "t_ns", "device", "control", "code", "mods", "kind", "type", "flags", "stamp",
                               "unc", "x", "y", "value", "aux", "ticks" };
    mxArray* s = mxCreateStructMatrix(1, (size_t)(n > 0 ? n : 0), 16, f);
    int i;
    for (i = 0; i < n; i++) {
        const yin_event* e = &ev[i];
        size_t k = (size_t)i;
        mxSetFieldByNumber(s, k, 0, vx_d(yv_s(e->t)));
        mxSetFieldByNumber(s, k, 1, vx_i64(e->t));
        mxSetFieldByNumber(s, k, 2, vx_d(e->device));
        mxSetFieldByNumber(s, k, 3, vx_d(e->control));
        mxSetFieldByNumber(s, k, 4, vx_d(e->code));
        mxSetFieldByNumber(s, k, 5, vx_d(e->mods));
        mxSetFieldByNumber(s, k, 6, vx_d(e->kind));
        mxSetFieldByNumber(s, k, 7, vx_d(e->type));
        mxSetFieldByNumber(s, k, 8, vx_d(e->flags));
        mxSetFieldByNumber(s, k, 9, vx_d(e->stamp));
        mxSetFieldByNumber(s, k, 10, vx_d((double)e->unc_us * 1e-6));
        mxSetFieldByNumber(s, k, 11, vx_d(e->x));
        mxSetFieldByNumber(s, k, 12, vx_d(e->y));
        mxSetFieldByNumber(s, k, 13, vx_d(e->value));
        mxSetFieldByNumber(s, k, 14, vx_d(e->aux));
        mxSetFieldByNumber(s, k, 15, vx_d(e->ticks));
    }
    return s;
}

static const char* vx_mode_f[] = { "w", "h", "refresh_num", "refresh_den", "refresh", "period", "period_ns", "format",
                                   "density" };

static void vx_mode_set(mxArray* s, size_t k, const yscr_mode* m) {
    mxSetFieldByNumber(s, k, 0, vx_d(m->w));
    mxSetFieldByNumber(s, k, 1, vx_d(m->h));
    mxSetFieldByNumber(s, k, 2, vx_d(m->refresh_num));
    mxSetFieldByNumber(s, k, 3, vx_d(m->refresh_den));
    mxSetFieldByNumber(s, k, 4, vx_d(m->refresh_den ? (double)m->refresh_num / m->refresh_den : 0.0));
    mxSetFieldByNumber(s, k, 5, vx_d(yv_s(m->period_ns)));
    mxSetFieldByNumber(s, k, 6, vx_i64(m->period_ns));
    mxSetFieldByNumber(s, k, 7, vx_d(m->format));
    mxSetFieldByNumber(s, k, 8, vx_d(m->density));
}

static mxArray* vx_mode(const yscr_mode* m) {
    mxArray* s = mxCreateStructMatrix(1, 1, 9, vx_mode_f);
    vx_mode_set(s, 0, m);
    return s;
}

static const char* vx_display_f[] = { "id", "name", "x", "y", "w", "h", "primary", "desktop", "x_display" };
#define VX_DISPLAY_NF 9

static void vx_display_set(mxArray* s, size_t k, const yscr_display_info* d) {
    mxSetFieldByNumber(s, k, 0, vx_d(d->id));
    mxSetFieldByNumber(s, k, 1, mxCreateString(d->name));
    mxSetFieldByNumber(s, k, 2, vx_d(d->x));
    mxSetFieldByNumber(s, k, 3, vx_d(d->y));
    mxSetFieldByNumber(s, k, 4, vx_d(d->w));
    mxSetFieldByNumber(s, k, 5, vx_d(d->h));
    mxSetFieldByNumber(s, k, 6, mxCreateLogicalScalar(d->primary));
    mxSetFieldByNumber(s, k, 7, vx_mode(&d->desktop));
    mxSetFieldByNumber(s, k, 8, mxCreateString(d->x_display));
}

/* An int32 pixel position: a whole real number in range. */
static int32_t vx_i32(const mxArray* a, const char* what) {
    double x = vx_scalar(a, what);
    if (!(x >= -2147483648.0 && x <= 2147483647.0) || x != (double)(int64_t)x) vx_err("arg", "%s: a whole number of pixels", what);
    return (int32_t)x;
}

/* Refuses a char(0) in a string: the C string would stop there, and a
 * name cut short could match another display. */
static void vx_no_nul(const mxArray* a, const char* what) {
    const mxChar* c = mxIsChar(a) ? mxGetChars(a) : NULL;
    size_t i, n = mxGetNumberOfElements(a);
    for (i = 0; c && i < n; i++)
        if (!c[i]) vx_err("arg", "%s: char(0) is refused", what);
}

/* A string field of a display row into buf whole: a name cut to fit could
 * match another display. A missing field is "". */
static void vx_display_str(const mxArray* s, size_t k, const char* field, char* buf, size_t cap) {
    const mxArray* f = mxGetField(s, (mwIndex)k, field);
    char what[64];
    buf[0] = 0;
    if (!f || mxIsEmpty(f)) return;
    if (!mxIsChar(f) || mxGetString(f, buf, (mwSize)cap) != 0)
        vx_err("arg", "find_display: a display's %s is a string of at most %d characters", field, (int)cap - 1);
    snprintf(what, sizeof what, "find_display: a display's %s", field);
    vx_no_nul(f, what);
}

/* A row of ysp_screen('displays') (or a struct with name, x, y, w, h and
 * optionally id, primary, x_display) in the header's struct: the fields the
 * rule matches and the message lists. */
static void vx_display_in(const mxArray* s, size_t k, yscr_display_info* d) {
    static const char* need[] = { "x", "y", "w", "h" };
    int32_t* to[4];
    const mxArray* f;
    int j;
    memset(d, 0, sizeof *d);
    to[0] = &d->x;
    to[1] = &d->y;
    to[2] = &d->w;
    to[3] = &d->h;
    vx_display_str(s, k, "name", d->name, sizeof d->name);
    for (j = 0; j < 4; j++) {
        if (!(f = mxGetField(s, (mwIndex)k, need[j])))
            vx_err("arg", "find_display: a display has no %s (ysp_screen('displays') gives the rows)", need[j]);
        *to[j] = vx_i32(f, need[j]);
    }
    if ((f = mxGetField(s, (mwIndex)k, "id")) && !mxIsEmpty(f)) {
        double id = vx_scalar(f, "id");
        if (!(id >= 0 && id <= 4294967295.0) || id != floor(id))
            vx_err("arg", "find_display: a display's id is a whole number, 0 to 2^32-1");
        d->id = (uint32_t)id;
    }
    if ((f = mxGetField(s, (mwIndex)k, "primary")) && !mxIsEmpty(f)) d->primary = vx_bool(f, "primary");
    vx_display_str(s, k, "x_display", d->x_display, sizeof d->x_display);
}

/* ---- open options ------------------------------------------------------------ */

static void vx_option(yscr_desc* d, const char* name, const mxArray* v) {
    const yv_opt* o = yv_find_opt(name);
    char err[256];
    if (!o) vx_err("arg", "open: unknown option '%s' (ysp_screen('options') lists them)", name);
    if (mxIsEmpty(v)) return;   /* [] is the default, as 0 in the C desc */
    if (o->type == YV_ENUM) {
        if (yv_opt_enum(d, o, pm_enum_arg(v, o->e, name), err, sizeof err) < 0) vx_err("arg", "%s", err);
        return;
    }
    if (o->type == YV_STR) {
        char s[512];
        vx_string(v, s, sizeof s, name);
        if (yv_opt_str(d, o, s, err, sizeof err) < 0) vx_err("arg", "%s", err);
        return;
    }
    if (o->type == YV_SIZE || o->type == YV_MODE) {
        double n[4] = { 0, 0, 0, 0 };
        size_t k, want = o->type == YV_SIZE ? 2 : 4;
        if (o->type == YV_MODE && mxIsStruct(v)) {
            static const char* f[] = { "w", "h", "refresh_num", "refresh_den" };
            for (k = 0; k < 4; k++) {
                const mxArray* x = mxGetField(v, 0, f[k]);
                if (!x) vx_err("arg", "mode: a struct from ysp_screen('modes') (w, h, refresh_num, refresh_den)");
                n[k] = vx_scalar(x, f[k]);
            }
        } else {
            if (!mxIsDouble(v) || mxIsComplex(v) || mxGetNumberOfElements(v) != want)
                vx_err("arg", o->type == YV_SIZE ? "%s: [w h] in pixels" : "%s: a mode struct, or [w h refresh_num refresh_den]", name);
            for (k = 0; k < want; k++) n[k] = mxGetPr(v)[k];
        }
        for (k = 0; k < want; k++)
            if (n[k] != floor(n[k]) || n[k] < 0 || n[k] > 2147483647.0) vx_err("arg", "%s: whole numbers, >= 0", name);
        if (o->type == YV_SIZE) { d->window_w = (int32_t)n[0]; d->window_h = (int32_t)n[1]; }
        else {
            d->mode.w = (int32_t)n[0];
            d->mode.h = (int32_t)n[1];
            d->mode.refresh_num = (int32_t)n[2];
            d->mode.refresh_den = (int32_t)n[3];
        }
        return;
    }
    if (yv_opt_num(d, o, vx_scalar(v, name), err, sizeof err) < 0) vx_err("arg", "%s", err);
}

/* The open options that are not screen desc fields: gfx (the gfx options;
 * its programs compile while the screen settles) and frame ('struct' or
 * 'row': what begin returns). 1 when name is one of them. */
static int vx_option_extra(const char* name, const mxArray* v, const mxArray** gfx, int* row) {
    if (!strcmp(name, "gfx")) { *gfx = v; return 1; }
    if (!strcmp(name, "frame")) {
        char s[16];
        vx_string(v, s, sizeof s, "frame");
        if (!strcmp(s, "row")) *row = 1;
        else if (!strcmp(s, "struct")) *row = 0;
        else vx_err("arg", "frame: 'struct' (the default) or 'row' ([onset period index vblank n_done done_lost])");
        return 1;
    }
    return 0;
}

/* A struct, or name-value pairs, from prhs[first] (vx_option_extra). */
static void vx_options(yscr_desc* d, int nrhs, const mxArray* prhs[], int first, const mxArray** gfx, int* row) {
    char name[64];
    int i, k;
    *gfx = NULL;
    *row = 0;
    if (nrhs > first && mxIsStruct(prhs[first])) {
        if (mxGetNumberOfElements(prhs[first]) != 1) vx_err("arg", "open: a 1x1 struct of options");
        if (nrhs > first + 1) vx_err("usage", "open: a struct, or name-value pairs, not both");
        for (k = 0; k < mxGetNumberOfFields(prhs[first]); k++) {
            const char* fn = mxGetFieldNameByNumber(prhs[first], k);
            if (vx_option_extra(fn, mxGetFieldByNumber(prhs[first], 0, k), gfx, row)) continue;
            vx_option(d, fn, mxGetFieldByNumber(prhs[first], 0, k));
        }
        return;
    }
    if ((nrhs - first) % 2) vx_err("usage", "open: name-value pairs");
    for (i = first; i < nrhs; i += 2) {
        vx_string(prhs[i], name, sizeof name, "an option name");
        if (vx_option_extra(name, prhs[i + 1], gfx, row)) continue;
        vx_option(d, name, prhs[i + 1]);
    }
}

static struct yv_gfx* vx_gstart(const mxArray* opts);   /* ysp_vis_gfx.inc */

/* ---- screen commands -------------------------------------------------------------- */

static yv_screen* vx_scr(const mxArray* a) {
    yv_screen* v = (yv_screen*)vx_lookup(a, VX_SCREEN, "screen");
    if (!v->open) vx_err("closed", "the screen is closed");
    return v;
}

static void vx_fail(yv_screen* v, int rc) {
    const char* m = yscr_error(&v->s);
    vx_err(vx_code(rc), "%s", m && m[0] ? m : yscr_strerror(rc));
}

static mxArray* vx_abort(const yscr_frame* f) {
    static const char* fn[] = { "reasons", "presses", "t", "t_ns", "panic" };
    mxArray* s = mxCreateStructMatrix(1, 1, 5, fn);
    mxSetFieldByNumber(s, 0, 0, pm_flags_out(&yv_e_abort, (int)f->abort));
    mxSetFieldByNumber(s, 0, 1, vx_d(f->abort_presses));
    mxSetFieldByNumber(s, 0, 2, vx_d(yv_s(f->abort_ns)));
    mxSetFieldByNumber(s, 0, 3, vx_i64(f->abort_ns));
    mxSetFieldByNumber(s, 0, 4, mxCreateLogicalScalar((f->abort & YSCR_ABORT_PANIC) != 0));
    return s;
}

/* 'constants': the sets whose values come in numeric arrays (a record's
 * path, tier, flags, code_risk and phases; an event's kind, type, flags and
 * stamp), and the panic's exit code. */
static const ysp_enum* const vx_screen_sets[] = { &yv_e_phase, &yv_e_path, &yv_e_flip_flag, &yv_e_code_risk,
                                                  &ysp_input_kind, &ysp_input_event_type, &ysp_input_event_flag,
                                                  &ysp_input_tier };

static void vx_window(yv_screen* v, void (*fn)(void*), const char* text, int on) {
    int rc = yv_window(v, fn, text, on);
    if (rc == YSCR_ERR_NOT_IMPLEMENTED) vx_err("not_implemented", "this screen has no window (sim backend)");
    if (rc == YSCR_ERR_LOST) vx_err("lost", "SDL refused: %s", SDL_GetError());
    if (rc < 0) vx_fail(v, rc);
}

static void vx_screen_cmd(const char* cmd, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    (void)nlhs;
    if (!strcmp(cmd, "version")) {
        plhs[0] = mxCreateString(YV_MEX_VERSION);
        if (nlhs > 1) plhs[1] = mxCreateString(YSCR_VERSION_STRING);
    } else if (!strcmp(cmd, "open")) {
        yscr_desc d;
        yv_screen* v;
        uint64_t id;
        const mxArray* gfx;
        struct yv_gfx* gs = NULL;
        int row;
        memset(&d, 0, sizeof d);
        vx_options(&d, nrhs, prhs, 1, &gfx, &row);
        if (gfx && !mxIsEmpty(gfx) && !(mxIsLogical(gfx) && !mxIsLogicalScalarTrue(gfx))) gs = vx_gstart(gfx);
        v = (yv_screen*)calloc(1, sizeof *v);
        if (!v) { free(gs); vx_err("memory", "out of memory"); }
        v->gstart = gs;
        v->frame_row = row;
        if (!yv_open(v, &d)) {
            char msg[1024];
            snprintf(msg, sizeof msg, "%s", v->rec ? yscr_error(&v->s) : "out of memory");
            yv_free(v);
            vx_err("open", "%s", msg);
        }
        id = vx_register(VX_SCREEN, v);
        if (!id) { yv_free(v); vx_err("memory", "out of memory"); }
        plhs[0] = vx_handle_out(id);
    } else if (!strcmp(cmd, "close")) {
        yv_screen* v;
        vx_nargs(nrhs, 2, "ysp_screen('close', h)");
        v = (yv_screen*)vx_lookup(prhs[1], VX_SCREEN, "screen");
        /* the gfx on it closes with it; its handle and its objects' go too */
        if (v->gfx) vx_gfx_drop(v->gfx);
        yv_close(v);
        /* The records not read yet, with those close() completed. */
        if (nlhs > 0) {
            int n = (int)v->rec_n, k = 0;
            plhs[0] = mxCreateStructMatrix(1, (size_t)n, VX_REC_FIELDS, vx_record_f);
            while (k < n) {
                yscr_record r;
                yv_records(v, &r, 1);
                vx_record_set(plhs[0], (size_t)k++, &r, &v->s);
            }
        }
        vx_unregister(v);
        yv_free(v);
    } else if (!strcmp(cmd, "begin")) {
        yv_screen* v;
        int rc;
        /* [f, quit, done] = ysp_screen('begin', h): f without records (a
         * record cost 4.5 us in MATLAB and 45 us in Octave in phase A's
         * frame); done, the records completed since the last begin, only
         * when asked (a third output). */
        vx_nargs(nrhs, 2, "[f, quit, done] = ysp_screen('begin', h)");
        v = vx_scr(prhs[1]);
        rc = yv_begin(v);
        if (rc == YSCR_QUIT) {
            if (nlhs < 2)
                vx_err("abort", "abort 0x%x (%d press%s)%s; [f, quit] = ysp_screen('begin', h) returns it instead",
                       (unsigned)v->f.abort, (int)v->f.abort_presses, v->f.abort_presses == 1 ? "" : "es",
                       (v->f.abort & YSCR_ABORT_PANIC) ? ": the panic released the display, only 'close' is left" : "");
            plhs[0] = mxCreateDoubleMatrix(0, 0, mxREAL);
            plhs[1] = vx_abort(&v->f);
            if (nlhs > 2) plhs[2] = v->frame_row ? vx_records_matrix(v->f.done, v->f.n_done) : vx_records(v->f.done, v->f.n_done, &v->s);
            return;
        }
        if (rc < 0) vx_fail(v, rc);
        plhs[0] = v->frame_row ? vx_frame_row(&v->f) : vx_frame_slim(&v->f);
        if (nlhs > 1) plhs[1] = mxCreateDoubleMatrix(0, 0, mxREAL);
        if (nlhs > 2) plhs[2] = v->frame_row ? vx_records_matrix(v->f.done, v->f.n_done) : vx_records(v->f.done, v->f.n_done, &v->s);
    } else if (!strcmp(cmd, "_frame")) {
        /* test: the last frame converted as form k, with no begin: what
         * each form of the result costs (0 phase A's struct with done and
         * last, 1 the struct without records, 2 a row, 3 the records, 4 the
         * records as a matrix) */
        yv_screen* v;
        int k;
        vx_nargs(nrhs, 3, "f = ysp_screen('_frame', h, k)");
        v = vx_scr(prhs[1]);
        k = (int)vx_scalar(prhs[2], "k");
        plhs[0] = k == 0   ? vx_frame(&v->f, &v->s)
                  : k == 1 ? vx_frame_slim(&v->f)
                  : k == 2 ? vx_frame_row(&v->f)
                  : k == 4 ? vx_records_matrix(v->f.done, v->f.n_done)
                  : vx_records(v->f.done, v->f.n_done, &v->s);
    } else if (!strcmp(cmd, "flip") || !strcmp(cmd, "flip_at")) {
        yv_screen* v;
        int at = cmd[4] == '_', rc;
        int64_t t = 0;
        vx_nargs(nrhs, at ? 3 : 2, at ? "ysp_screen('flip_at', h, t)" : "ysp_screen('flip', h)");
        v = vx_scr(prhs[1]);
        if (at) t = vx_seconds(prhs[2], "flip_at: t", 0);
        if (v->gfx && v->gfx->in_frame) vx_err("order", "ysp_gfx('end', g) before the flip");
        rc = yv_flip_at(v, t, at);
        if (rc < 0) vx_fail(v, rc);
    } else if (!strcmp(cmd, "wait_flip")) {
        yv_screen* v;
        yscr_record r;
        int rc;
        vx_nargs(nrhs, 2, "r = ysp_screen('wait_flip', h)");
        v = vx_scr(prhs[1]);
        rc = yscr_wait_flip(&v->s, &r);
        if (rc < 0) vx_fail(v, rc);
        plhs[0] = vx_records(&r, 1, &v->s);
    } else if (!strcmp(cmd, "mark")) {
        yv_screen* v;
        int p;
        vx_nargs(nrhs, 3, "ysp_screen('mark', h, 'evaluate' | 'script' | 'draw' | 'upload' | 'extension')");
        v = vx_scr(prhs[1]);
        p = pm_enum_arg(prhs[2], &yv_e_phase, "mark: the phase");
        if ((p < YSCR_PHASE_EVALUATE || p > YSCR_PHASE_UPLOAD) && p != YSCR_PHASE_EXTENSION)
            vx_err("arg", "mark: 'evaluate', 'script', 'draw', 'upload' or 'extension' (the screen times swap and gpu)");
        yscr_mark(&v->s, p);
    } else if (!strcmp(cmd, "records")) {
        yv_screen* v;
        mxArray* s;
        int n, k = 0;
        vx_nargs(nrhs, 2, "r = ysp_screen('records', h)");
        v = (yv_screen*)vx_lookup(prhs[1], VX_SCREEN, "screen");
        n = (int)v->rec_n;
        if (v->frame_row) {
            /* a frame='row' screen: the records as one matrix */
            yscr_record* buf = (yscr_record*)mxMalloc(sizeof(yscr_record) * (size_t)(n > 0 ? n : 1));
            yv_records(v, buf, n);
            plhs[0] = vx_records_matrix(buf, n);
            mxFree(buf);
            if (nlhs > 1) plhs[1] = vx_d((double)v->rec_lost);
            return;
        }
        s = mxCreateStructMatrix(1, (size_t)n, VX_REC_FIELDS, vx_record_f);
        while (k < n) {
            yscr_record r;
            yv_records(v, &r, 1);
            vx_record_set(s, (size_t)k++, &r, &v->s);
        }
        plhs[0] = s;
        if (nlhs > 1) plhs[1] = vx_d((double)v->rec_lost);
    } else if (!strcmp(cmd, "poll")) {
        static yin_event buf[YV_EVENTS];   /* one MATLAB thread: no allocation per poll */
        yv_screen* v;
        int n, max = YV_EVENTS;
        vx_nargs(nrhs, 2, "e = ysp_screen('poll', h)");
        v = vx_scr(prhs[1]);
        if (nrhs > 2) {
            double m = vx_scalar(prhs[2], "poll: max");
            if (m >= 1 && m < YV_EVENTS) max = (int)m;
        }
        yv_drain(v);
        n = yv_events(v, buf, max);
        plhs[0] = vx_events(buf, n);
        if (nlhs > 1) plhs[1] = vx_d((double)v->ev_lost);
    } else if (!strcmp(cmd, "title")) {
        char t[512];
        vx_nargs(nrhs, 3, "ysp_screen('title', h, text)");
        vx_string(prhs[2], t, sizeof t, "title");
        vx_window(vx_scr(prhs[1]), yv_w_title, t, 0);
    } else if (!strcmp(cmd, "cursor")) {
        vx_nargs(nrhs, 3, "ysp_screen('cursor', h, show)");
        vx_window(vx_scr(prhs[1]), yv_w_cursor, NULL, vx_bool(prhs[2], "cursor: show"));
    } else if (!strcmp(cmd, "grab")) {
        vx_nargs(nrhs, 3, "ysp_screen('grab', h, on)");
        vx_window(vx_scr(prhs[1]), yv_w_grab, NULL, vx_bool(prhs[2], "grab: on"));
    } else if (!strcmp(cmd, "describe")) {
        char line[2048];
        vx_nargs(nrhs, 2, "s = ysp_screen('describe', h)");
        yscr_describe(&vx_scr(prhs[1])->s, line, sizeof line);
        plhs[0] = mxCreateString(line);
    } else if (!strcmp(cmd, "caps")) {
        static const char* f[] = { "kind", "backend", "period", "period_ns", "mode", "native_target", "hw_onset",
                                   "vrr_capable", "max_in_flight", "worst_tier", "raw_keyboard", "os_input_stamps",
                                   "margin", "margin_ns" };
        yscr_caps c;
        mxArray* s;
        vx_nargs(nrhs, 2, "c = ysp_screen('caps', h)");
        yscr_get_caps(&vx_scr(prhs[1])->s, &c);
        s = mxCreateStructMatrix(1, 1, 14, f);
        mxSetFieldByNumber(s, 0, 0, pm_enum_out(&yv_e_timing, c.kind));
        mxSetFieldByNumber(s, 0, 1, pm_enum_out(&yv_e_backend, c.backend));
        mxSetFieldByNumber(s, 0, 2, vx_d(yv_s(c.period_ns)));
        mxSetFieldByNumber(s, 0, 3, vx_i64(c.period_ns));
        mxSetFieldByNumber(s, 0, 4, vx_mode(&c.mode));
        mxSetFieldByNumber(s, 0, 5, mxCreateLogicalScalar(c.native_target));
        mxSetFieldByNumber(s, 0, 6, mxCreateLogicalScalar(c.hw_onset));
        mxSetFieldByNumber(s, 0, 7, mxCreateLogicalScalar(c.vrr_capable));
        mxSetFieldByNumber(s, 0, 8, vx_d(c.max_in_flight));
        mxSetFieldByNumber(s, 0, 9, pm_enum_out(&ysp_input_tier, c.worst_tier));
        mxSetFieldByNumber(s, 0, 10, mxCreateLogicalScalar(c.raw_keyboard));
        mxSetFieldByNumber(s, 0, 11, mxCreateLogicalScalar(c.os_input_stamps));
        mxSetFieldByNumber(s, 0, 12, vx_d(yv_s(c.margin_ns)));
        mxSetFieldByNumber(s, 0, 13, vx_i64(c.margin_ns));
        plhs[0] = s;
    } else if (!strcmp(cmd, "settle")) {
        static const char* f[] = { "result", "mode", "source", "condition", "time", "flips", "run", "need",
                                   "foreground", "min", "max", "spread_sd_ns", "spread_mean_ns", "hook", "message" };
        yscr_settle_info i;
        mxArray* s;
        vx_nargs(nrhs, 2, "s = ysp_screen('settle', h)");
        yscr_settle_check(&vx_scr(prhs[1])->s, &i);
        s = mxCreateStructMatrix(1, 1, 15, f);
        mxSetFieldByNumber(s, 0, 0, pm_enum_out(&yv_e_settle_result, i.result));
        mxSetFieldByNumber(s, 0, 1, pm_enum_out(&yv_e_settle, i.mode));
        mxSetFieldByNumber(s, 0, 2, pm_enum_out(&yv_e_settle_source, i.source));
        mxSetFieldByNumber(s, 0, 3, pm_enum_out(&yv_e_settle_condition, i.condition));
        mxSetFieldByNumber(s, 0, 4, vx_d(yv_s(i.ns)));
        mxSetFieldByNumber(s, 0, 5, vx_d(i.flips));
        mxSetFieldByNumber(s, 0, 6, vx_d(i.run));
        mxSetFieldByNumber(s, 0, 7, vx_d(i.need));
        mxSetFieldByNumber(s, 0, 8, pm_enum_out(&yv_e_foreground_result, i.foreground));
        mxSetFieldByNumber(s, 0, 9, vx_d(yv_s(i.min_ns)));
        mxSetFieldByNumber(s, 0, 10, vx_d(yv_s(i.max_ns)));
        mxSetFieldByNumber(s, 0, 11, vx_i64(i.spread_sd_ns));
        mxSetFieldByNumber(s, 0, 12, vx_i64(i.spread_mean_ns));
        mxSetFieldByNumber(s, 0, 13, vx_d(yv_s(i.hook_ns)));
        mxSetFieldByNumber(s, 0, 14, mxCreateString(i.message));
        plhs[0] = s;
    } else if (!strcmp(cmd, "sync")) {
        static const char* f[] = { "untimed", "rule", "fired_index", "window", "evidence", "peak", "observed", "message" };
        yscr_sync_info i;
        mxArray* s;
        vx_nargs(nrhs, 2, "s = ysp_screen('sync', h)");
        yscr_sync_check(&vx_scr(prhs[1])->s, &i);
        s = mxCreateStructMatrix(1, 1, 8, f);
        mxSetFieldByNumber(s, 0, 0, mxCreateLogicalScalar(i.untimed != 0));
        mxSetFieldByNumber(s, 0, 1, pm_enum_out(&yv_e_sync_rule, i.rule));   /* '' when none fired */
        mxSetFieldByNumber(s, 0, 2, vx_d((double)i.fired_index));
        mxSetFieldByNumber(s, 0, 3, vx_d(i.window));
        mxSetFieldByNumber(s, 0, 4, vx_d(i.evidence));
        mxSetFieldByNumber(s, 0, 5, vx_d(i.peak));
        mxSetFieldByNumber(s, 0, 6, vx_d(i.observed));
        mxSetFieldByNumber(s, 0, 7, mxCreateString(i.message));
        plhs[0] = s;
    } else if (!strcmp(cmd, "set_patch")) {
        double x;
        vx_nargs(nrhs, 3, "ysp_screen('set_patch', h, v)");
        x = vx_scalar(prhs[2], "set_patch: v");
        if (!(x == x)) vx_err("arg", "set_patch: 0..1, not NaN");
        yscr_set_patch(&vx_scr(prhs[1])->s, (float)x);
    } else if (!strcmp(cmd, "displays")) {
        yscr_display_info d[16];
        int n = yscr_displays(d, 16), i;
        mxArray* s;
        if (n < 0) vx_err(vx_code(n), "%s", yscr_strerror(n));
        if (n > 16) n = 16;
        s = mxCreateStructMatrix(1, (size_t)n, VX_DISPLAY_NF, vx_display_f);
        for (i = 0; i < n; i++) vx_display_set(s, (size_t)i, &d[i]);
        plhs[0] = s;
    } else if (!strcmp(cmd, "find_display")) {
        /* d = ysp_screen('find_display', name, bounds [, list]): NAMING A
         * DISPLAY. '' or [] leaves a field out. With list (rows of
         * 'displays'), the match is in that list: no SDL call, no X screen
         * step, and d is the list's own row. A list of [] is no list, as
         * name and bounds take it; struct([]) is an empty list. */
        static char err[8192];
        char* name = NULL;
        int32_t b[4];
        int has_b = 0, rc, k;
        yscr_display_info out;
        vx_nargs(nrhs, 3, "d = ysp_screen('find_display', name, [x y w h] [, displays])");
        if (!mxIsEmpty(prhs[1])) {
            name = pm_string(prhs[1], "find_display: name");
            vx_no_nul(prhs[1], "find_display: name");
        }
        if (!mxIsEmpty(prhs[2])) {
            const double* bp;
            if (!mxIsDouble(prhs[2]) || mxIsComplex(prhs[2]) || mxGetNumberOfDimensions(prhs[2]) != 2 ||
                mxGetM(prhs[2]) != 1 || mxGetN(prhs[2]) != 4)
                vx_err("arg", "find_display: bounds is [x y w h] (1x4 double) or []");
            bp = mxGetPr(prhs[2]);
            for (k = 0; k < 4; k++) {
                if (!(bp[k] >= -2147483648.0 && bp[k] <= 2147483647.0) || bp[k] != (double)(int64_t)bp[k])
                    vx_err("arg", "find_display: bounds are whole numbers of pixels");
                b[k] = (int32_t)bp[k];
            }
            has_b = 1;
        }
        err[0] = 0;
        if (nrhs < 4 || (mxIsEmpty(prhs[3]) && !mxIsStruct(prhs[3]))) {
            rc = yscr_find_display(name, has_b ? b : NULL, &out, err, sizeof err);
            if (rc < 0) vx_err(vx_code(rc), "%s", err[0] ? err : yscr_strerror(rc));
            plhs[0] = mxCreateStructMatrix(1, 1, VX_DISPLAY_NF, vx_display_f);
            vx_display_set(plhs[0], 0, &out);
        } else {
            const mxArray* L = prhs[3];
            size_t n, i;
            int f, nf;
            const char** names;
            yscr_display_info* list;
            if (!mxIsStruct(L)) vx_err("arg", "find_display: displays is a struct row (ysp_screen('displays')) or []");
            n = mxGetNumberOfElements(L);
            if (n > 0x7fffffff) vx_err("arg", "find_display: too many displays");
            list = (yscr_display_info*)mxCalloc(n ? n : 1, sizeof *list);   /* freed by MATLAB on an error */
            for (i = 0; i < n; i++) vx_display_in(L, i, &list[i]);
            rc = yscr_find_display_in(list, (int)n, name, has_b ? b : NULL, &out, err, sizeof err);
            if (rc < 0) vx_err(vx_code(rc), "%s", err[0] ? err : yscr_strerror(rc));
            /* *out copies the one row that matched: give the caller's row.
             * Field by field: a struct copy need not copy the padding. */
            for (i = 0; i < n; i++) {
                const yscr_display_info* e = &list[i];
                if (e->id == out.id && e->x == out.x && e->y == out.y && e->w == out.w && e->h == out.h &&
                    e->primary == out.primary && !strcmp(e->name, out.name) && !strcmp(e->x_display, out.x_display))
                    break;
            }
            if (i == n) vx_err("error", "find_display: the match is not in the list");
            nf = mxGetNumberOfFields(L);
            names = (const char**)mxCalloc((size_t)nf, sizeof *names);
            for (f = 0; f < nf; f++) names[f] = mxGetFieldNameByNumber(L, f);
            plhs[0] = mxCreateStructMatrix(1, 1, nf, names);
            for (f = 0; f < nf; f++) {
                const mxArray* v = mxGetFieldByNumber(L, (mwIndex)i, f);
                mxSetFieldByNumber(plhs[0], 0, f, v ? mxDuplicateArray(v) : mxCreateDoubleMatrix(0, 0, mxREAL));
            }
            mxFree((void*)names);
            mxFree(list);
        }
    } else if (!strcmp(cmd, "display")) {
        /* the display the window is on, read after open() made it; a 1 x 0
         * struct on 'sim' (no window) */
        yscr_display_info d;
        vx_nargs(nrhs, 2, "d = ysp_screen('display', h)");
        yscr_get_display(&vx_scr(prhs[1])->s, &d);
        plhs[0] = mxCreateStructMatrix(1, d.id ? 1 : 0, VX_DISPLAY_NF, vx_display_f);
        if (d.id) vx_display_set(plhs[0], 0, &d);
    } else if (!strcmp(cmd, "modes")) {
        yscr_mode* md = (yscr_mode*)mxMalloc(sizeof(yscr_mode) * 256);
        uint32_t disp = nrhs > 1 ? (uint32_t)vx_scalar(prhs[1], "modes: display") : 0;
        int n = yscr_modes(disp, md, 256), i;
        mxArray* s;
        if (n < 0) vx_err(vx_code(n), "%s", yscr_strerror(n));
        if (n > 256) n = 256;
        s = mxCreateStructMatrix(1, (size_t)n, 9, vx_mode_f);
        for (i = 0; i < n; i++) vx_mode_set(s, (size_t)i, &md[i]);
        mxFree(md);
        plhs[0] = s;
    } else if (!strcmp(cmd, "mode_multiple")) {
        yscr_mode out;
        double err = 0.0, wh[2] = { 0, 0 };
        int32_t num, den = 1;
        double tol = 0.0;
        uint32_t disp = 0;
        int k;
        vx_nargs(nrhs, 2, "[k, mode, err_ppm] = ysp_screen('mode_multiple', num, den, [w h], tol_ppm, display)");
        num = (int32_t)vx_scalar(prhs[1], "num");
        if (nrhs > 2) den = (int32_t)vx_scalar(prhs[2], "den");
        if (nrhs > 3 && mxGetNumberOfElements(prhs[3]) == 2 && mxIsDouble(prhs[3])) { wh[0] = mxGetPr(prhs[3])[0]; wh[1] = mxGetPr(prhs[3])[1]; }
        if (nrhs > 4) tol = vx_scalar(prhs[4], "tol_ppm");
        if (nrhs > 5) disp = (uint32_t)vx_scalar(prhs[5], "display");
        memset(&out, 0, sizeof out);
        k = yscr_mode_multiple(disp, num, den, (int32_t)wh[0], (int32_t)wh[1], tol, &out, &err);
        if (k < 0 && k != YSCR_ERR_REFUSED) vx_err(vx_code(k), "%s", yscr_strerror(k));
        plhs[0] = vx_d(k < 0 ? 0 : k);
        if (nlhs > 1) plhs[1] = vx_mode(&out);
        if (nlhs > 2) plhs[2] = vx_d(err);
    } else if (!strcmp(cmd, "options")) {
        int n = 0, i;
        const char* names[64];
        mxArray* s;
        for (i = 0; yv_opts[i].name && n < 64; i++) names[n++] = yv_opts[i].name;
        s = mxCreateStructMatrix(1, 1, n, names);
        for (i = 0; i < n; i++) mxSetFieldByNumber(s, 0, i, mxCreateString(yv_opts[i].doc));
        plhs[0] = s;
    } else if (!strcmp(cmd, "constants")) {
        mxArray* s = pm_enum_constants(vx_screen_sets, (int)(sizeof vx_screen_sets / sizeof vx_screen_sets[0]));
        mxSetFieldByNumber(s, 0, mxAddField(s, "PANIC_EXIT_CODE"), vx_d(YSCR_PANIC_EXIT_CODE));
        plhs[0] = s;
    } else if (!strcmp(cmd, "request_abort")) {
        yscr_request_abort();
    } else if (!strcmp(cmd, "input_stats")) {
        static const char* f[] = { "stored", "overwritten", "refused", "pending", "lost", "key_doubles", "key_double_ups" };
        yscr_input_stats st;
        mxArray* s = mxCreateStructMatrix(1, 1, 7, f);
        yscr_get_input_stats(&st);
        mxSetFieldByNumber(s, 0, 0, vx_d(st.stored));
        mxSetFieldByNumber(s, 0, 1, vx_d(st.overwritten));
        mxSetFieldByNumber(s, 0, 2, vx_d(st.refused));
        mxSetFieldByNumber(s, 0, 3, vx_d(st.pending));
        mxSetFieldByNumber(s, 0, 4, vx_d(st.lost));
        mxSetFieldByNumber(s, 0, 5, vx_d(st.key_doubles));
        mxSetFieldByNumber(s, 0, 6, vx_d(st.key_double_ups));
        plhs[0] = s;
    } else if (!strcmp(cmd, "now")) {
        plhs[0] = vx_d(yv_s(yrt_now_ns()));
    } else if (!strcmp(cmd, "now_ns")) {
        plhs[0] = vx_i64(yrt_now_ns());
    } else {
        vx_err("usage", "unknown command '%s'", cmd);
    }
}

/* ---- gfx commands: stimuli, lists, groups, textures, bindings (ysp_vis_gfx.inc) ---------- */

#include "ysp_vis_gfx.inc"
#include "ysp_vis_text.inc"    /* ysp_gfx's text: fonts, texts, glyph and word boxes */

/* ---- video commands -------------------------------------------------------------------- */

static mxArray* vx_shared(void) {
    static const char* f[] = { "abi", "audio", "audio_built", "timeline", "timeline_built", "channels" };
    char err[512];
    mxArray* s;
    if (ysp_audio_api_import_mex(err, sizeof err) < 0) vx_err("shared", "%s", err);
    if (ysp_timeline_api_import_mex(err, sizeof err) < 0) vx_err("shared", "%s", err);
    s = mxCreateStructMatrix(1, 1, 6, f);
    mxSetFieldByNumber(s, 0, 0, vx_d(ysp_audio_api_ptr->head.abi));
    mxSetFieldByNumber(s, 0, 1, mxCreateString(yau_version()));
    mxSetFieldByNumber(s, 0, 2, mxCreateString(YAU_VERSION_STRING));
    mxSetFieldByNumber(s, 0, 3, mxCreateString(ytl_version()));
    mxSetFieldByNumber(s, 0, 4, mxCreateString(YTL_VERSION_STRING));
    mxSetFieldByNumber(s, 0, 5, vx_d(ysp_timeline_api_ptr->max_channels));
    return s;
}

#include "ysp_vis_video.inc"   /* ysp_video: movies, the index maker, frame sequences */

/* ---- the core itself ------------------------------------------------------------- */

static void vx_vis_cmd(const char* cmd, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    (void)nrhs;
    (void)prhs;
    if (!strcmp(cmd, "version")) {
        plhs[0] = mxCreateString(YV_MEX_VERSION);
        if (nlhs > 1) plhs[1] = mxCreateString(YSCR_VERSION_STRING);
    } else if (!strcmp(cmd, "info")) {
        static const char* f[] = { "version", "users", "screens", "gfx", "module_dir", "audio", "timeline",
                                   "screen_h", "gfx_h", "video_h", "sdl" };
        mxArray* s = mxCreateStructMatrix(1, 1, 11, f);
        vx_node* n;
        int ns = 0, ng = 0, v = SDL_GetVersion();
        char sdl[32];
        for (n = vx_list; n; n = n->next) { if (n->kind == VX_SCREEN) ns++; else if (n->kind == VX_GFX) ng++; }
        snprintf(sdl, sizeof sdl, "%d.%d.%d", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
        mxSetFieldByNumber(s, 0, 0, mxCreateString(YV_MEX_VERSION));
        mxSetFieldByNumber(s, 0, 1, vx_d(vx_users));
        mxSetFieldByNumber(s, 0, 2, vx_d(ns));
        mxSetFieldByNumber(s, 0, 3, vx_d(ng));
        mxSetFieldByNumber(s, 0, 4, mxCreateString(yv_module_dir()));
        mxSetFieldByNumber(s, 0, 5, mxCreateString(ysp_audio_api_ptr ? ysp_audio_api_ptr->head.version : ""));
        mxSetFieldByNumber(s, 0, 6, mxCreateString(ysp_timeline_api_ptr ? ysp_timeline_api_ptr->head.version : ""));
        mxSetFieldByNumber(s, 0, 7, mxCreateString(YSCR_VERSION_STRING));
        mxSetFieldByNumber(s, 0, 8, mxCreateString(YGFX_VERSION_STRING));
        mxSetFieldByNumber(s, 0, 9, mxCreateString(YVID_VERSION_STRING));
        mxSetFieldByNumber(s, 0, 10, mxCreateString(sdl));
        plhs[0] = s;
    } else {
        vx_err("usage", "ysp_vis is the core of ysp_screen, ysp_gfx and ysp_video: 'version' and 'info' only");
    }
}

static void vx_run(int which, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    char cmd[32];
    static const char* mods[] = { "ysp_vis", "ysp_screen", "ysp_gfx", "ysp_video" };
    vx_mod = which >= 0 && which <= 3 ? mods[which] : "ysp_vis";
    if (nrhs < 1 || !mxIsChar(prhs[0]) || mxGetString(prhs[0], cmd, sizeof cmd) != 0)
        vx_err("usage", "%s(command, ...): the first argument is a command", vx_mod);
    switch (which) {
    case YV_WHICH_SCREEN: vx_screen_cmd(cmd, nlhs, plhs, nrhs, prhs); break;
    case YV_WHICH_GFX: vx_gfx_cmd(cmd, nlhs, plhs, nrhs, prhs); break;
    case YV_WHICH_VIDEO: vx_video_cmd(cmd, nlhs, plhs, nrhs, prhs); break;
    default: vx_vis_cmd(cmd, nlhs, plhs, nrhs, prhs); break;
    }
}

/* ---- MAIN THREAD (macOS) ------------------------------------------------------------ */

#if defined(__APPLE__)
#define VX_HOP_WAIT_S 10   /* the main thread takes a call in 16 to 31 us when it serves its queue */
enum { VX_HOP_PENDING = 0, VX_HOP_RUNNING = 1, VX_HOP_DONE = 2, VX_HOP_WITHDRAWN = 3 };

static int vx_hop_cas(vx_hop_call* c, int from, int to) {
    int f = from;
    return __atomic_compare_exchange_n(&c->state, &f, to, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static void vx_hop_free(vx_hop_call* c) {
    dispatch_release(c->done);
    free(c);
}

/* On the main thread. A withdrawn call is the block's to free. */
static void vx_hop_block(void* p) {
    vx_hop_call* c = (vx_hop_call*)p;
    if (!vx_hop_cas(c, VX_HOP_PENDING, VX_HOP_RUNNING)) { vx_hop_free(c); return; }
    vx_hop_now = c;
    if (setjmp(c->jb) == 0) {
        if (c->fn) c->fn();
        else vx_run(c->which, c->nlhs, c->plhs, c->nrhs, c->prhs);
    }
    vx_hop_now = NULL;
    __atomic_store_n(&c->state, VX_HOP_DONE, __ATOMIC_RELEASE);
    dispatch_semaphore_signal(c->done);
}

/* Runs the call on the main queue and waits for it. 0 when it ran (failed
 * says how), -1 when the main thread did not start it in time. */
static int vx_hop(vx_hop_call* c) {
    c->done = dispatch_semaphore_create(0);
    c->state = VX_HOP_PENDING;
    dispatch_async_f(dispatch_get_main_queue(), c, vx_hop_block);
    if (dispatch_semaphore_wait(c->done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)VX_HOP_WAIT_S * 1000000000)) != 0) {
        if (vx_hop_cas(c, VX_HOP_PENDING, VX_HOP_WITHDRAWN)) return -1;   /* the block frees it */
        dispatch_semaphore_wait(c->done, DISPATCH_TIME_FOREVER);         /* it started: it ends */
    }
    return 0;
}

static int vx_on_main(void (*fn)(void)) {
    vx_hop_call* c;
    if (pthread_main_np()) { fn(); return 1; }
    c = (vx_hop_call*)calloc(1, sizeof *c);
    if (!c) return 0;
    c->fn = fn;
    if (vx_hop(c) < 0) return 0;
    vx_hop_free(c);
    return 1;
}

static void vx_dispatch(int which, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    static const char* mods[] = { "ysp_vis", "ysp_screen", "ysp_gfx", "ysp_video" };
    vx_hop_call* c;
    char id[64], msg[VX_MSG_CAP];   /* the hop's whole message */
    if (pthread_main_np()) { vx_run(which, nlhs, plhs, nrhs, prhs); return; }
    c = (vx_hop_call*)calloc(1, sizeof *c);
    if (!c) mexErrMsgIdAndTxt("ysp_vis:memory", "out of memory");
    c->which = which;
    c->nlhs = nlhs;
    c->plhs = plhs;
    c->nrhs = nrhs;
    c->prhs = prhs;
    if (vx_hop(c) < 0) {
        const char* m = which >= 0 && which <= 3 ? mods[which] : "ysp_vis";
        snprintf(id, sizeof id, "%s:main_thread", m);
        mexErrMsgIdAndTxt(id, "%s: the process's main thread did not take the call in %d s. On macOS ysp_screen, "
                          "ysp_gfx and ysp_video run on the main thread (Cocoa, SDL's video, the METAL backend), "
                          "which MATLAB's run loop serves; something holds it now.", m, VX_HOP_WAIT_S);
    }
    if (c->failed) {
        snprintf(id, sizeof id, "%s", c->id);
        snprintf(msg, sizeof msg, "%s", c->msg);
        vx_hop_free(c);
        mexErrMsgIdAndTxt(id, "%s", msg);
    }
    vx_hop_free(c);
}
#else
static int vx_on_main(void (*fn)(void)) { fn(); return 1; }

static void vx_dispatch(int which, int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    vx_run(which, nlhs, plhs, nrhs, prhs);
}
#endif

static const yv_core vx_core = { YV_CORE_ABI, sizeof(yv_core), YV_MEX_VERSION, vx_attach, vx_detach, vx_dispatch };

YSP_SHARE_EXPORT const yv_core* ysp_vis_core(void) { return &vx_core; }

/* Called itself: 'version' and 'info'. No exit hook here: the thin files'
 * hooks own the lifetime (ysp_vis_mex.h). */
YSP_SHARE_MEX_ENTRY void mexFunction(int nlhs, mxArray* plhs[], int nrhs, const mxArray* prhs[]) {
    vx_dispatch(YV_WHICH_VIS, nlhs, plhs, nrhs, prhs);
}
