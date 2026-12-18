/* player/impl.c - every header's implementation, once for the player.
 * Order matters: ysp/gfx.h implements ysp/screen.h and ysp/color.h; ysp/
 * response.h needs ysp/trials.h before it for YRSP_DATA_COLS; ysp/device.h
 * comes first where a glue needs it. */
#define YSP_GFX_IMPLEMENTATION
#include "ysp/gfx.h"
#define YSP_TIMELINE_IMPLEMENTATION
#include "ysp/timeline.h"
#define YSP_TRIALS_IMPLEMENTATION
#include "ysp/trials.h"
#define YSP_STAIR_IMPLEMENTATION
#include "ysp/stair.h"
#define YSP_QUEST_IMPLEMENTATION
#include "ysp/quest.h"
#define YSP_AEP_IMPLEMENTATION
#include "ysp/aep.h"
#define YSP_AUDIO_IMPLEMENTATION
#include "ysp/audio.h"
#define YSP_RESPONSE_IMPLEMENTATION
#include "ysp/response.h"
#define YSP_RDK_IMPLEMENTATION
#include "ysp/rdk.h"
#if defined(_WIN32) || defined(__linux__)
/* before ysp/rigfile.h, which implements ysp/device.h: device.h builds its
 * parallel transport only when it sees ysp/parallel.h first, and a role of
 * family parallel needs it (lower.c). ysp/parallel.h has no macOS port. */
#define YSP_PARALLEL_IMPLEMENTATION
#include "ysp/parallel.h"
#endif
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"
/* after ysp/gfx.h, as examples/eye/mouse_gaze.c builds them: eye trackers
 * and VPixx devices as roles (devices.c) */
#define YSP_EYE_IMPLEMENTATION
#include "ysp/eye.h"
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#define YSP_DATASET_IMPLEMENTATION
#include "ysp/dataset.h"
#define YSP_PACK_IMPLEMENTATION
#include "ysp/pack.h"
#define YSP_SIG_IMPLEMENTATION
#include "ysp/sig.h"
#define YSP_EXPERIMENT_IMPLEMENTATION
#include "ysp/experiment.h"

/* pl_check()'s gfx (lower.c): ysp/gfx.h's null backend, static in the
 * implementation above, which makes every object and uploads and draws
 * nothing. ygfx_open() wants a screen or a GL loader; the null backend
 * never calls the loader given here. */
static yscr_proc pl_no_gl(void* ctx, const char* name) {
    (void)ctx;
    (void)name;
    return NULL;
}
bool pl_gfx_open_null(ygfx_gfx* g, ygfx_desc* d);
bool pl_gfx_open_null(ygfx_gfx* g, ygfx_desc* d) {
    d->screen = NULL;
    d->gl_proc = pl_no_gl;
    d->backend = &ygfx__null_backend;
    d->backend_ctx = g->backend_mem;
    return ygfx_open(g, d);
}
