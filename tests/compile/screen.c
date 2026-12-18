/* Compile check: ysp/screen.h as a C translation unit with the
 * implementation enabled. CMake and CI build this as C11 with warnings as
 * errors when SDL3 is found; screen.cpp builds the same source as C++17.
 * It runs three frames on the simulated display, which needs no window, so
 * it passes on a machine with no display and no ANGLE. */
#define YSP_SCREEN_IMPLEMENTATION
#include "ysp/screen.h"

/* v0.5.2: desc.on_context runs once, before settling (skipped on SIM) */
static void on_context(void* ctx, yscr_screen* s) {
    if (yscr_is_open(s)) ++*(int*)ctx;
}

/* v0.6.0: the calls that write yscr_error() on failure, by type, so a
 * changed signature is a compile error here rather than a surprise in a
 * caller. */
typedef struct screen_api {
    int (*begin)(yscr_screen*, yscr_frame*);
    int (*flip_at)(yscr_screen*, int64_t, yscr_record*);
    int (*flip)(yscr_screen*);
    int (*wait_flip)(yscr_screen*, yscr_record*);
    int (*code)(yscr_screen*, int, uint32_t);
    int (*code_frames)(yscr_screen*, int, uint32_t, int);
    int (*code_row)(yscr_screen*, int, const uint32_t*, int, int);
    int (*trigger)(yscr_screen*, int, uint32_t);
    int (*trigger_at)(yscr_screen*, int, uint32_t, int64_t);
    int (*native)(yscr_screen*, yscr_native_info*);
    int (*begin_group)(yscr_screen* const*, int, yscr_frame*);
    int (*flip_group_at)(yscr_screen* const*, int, int64_t);
    int (*text_input)(yscr_screen*, bool, int, int, int, int);
    const char* (*error)(const yscr_screen*);
} screen_api;

static const screen_api g_api = {
    yscr_begin, yscr_flip_at, yscr_flip, yscr_wait_flip, yscr_code, yscr_code_frames,
    yscr_code_row, yscr_trigger, yscr_trigger_at, yscr_native, yscr_begin_group,
    yscr_flip_group_at, yscr_text_input, yscr_error
};

/* v0.7.0: the web tier is the lowest, and it and the browser path fit the
 * ring's 3-bit fields; checked at compile time. */
typedef char web_values_fit[(YSCR_TIER_WEB > YSCR_TIER_SIM && YSCR_TIER_WEB <= 7 && YSCR_PATH_BROWSER <= 7 &&
                             YSCR_EV_VISIBILITY == 17u) ? 1 : -1];

int main(void) {
    yscr_screen s;
    yscr_desc d;
    yscr_frame f;
    yscr_sync_info si;
    yscr_settle_info st;
    char line[1024];
    int i, n = 0, hooked = 0;
    memset(&s, 0, sizeof s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    d.sim_period_ns = 2000000;
    d.depth = 2;   /* v0.4.4: a pinned depth */
    d.settle = YSCR_SETTLE_STRICT;   /* v0.5.0: SIM skips settling, recorded */
    d.settle_flips = 6;
    d.foreground = YSCR_FOREGROUND_FORCE;   /* v0.5.1: no window, n/a */
    d.on_context = on_context;
    d.on_context_ctx = &hooked;
    d.panic_window_ns = YRT_S(2);   /* v0.6.0: int64 ns */
    d.panic_grace_ns = YRT_S(10);
    d.trigger_spin_ns = YRT_US(50);
    if (!yscr_open(&s, &d)) return 1;
    for (i = 0; i < 3; i++) {
        if (yscr_begin(&s, &f) != YSCR_OK) return 2;
        if (yscr_flip(&s) != YSCR_OK) return 3;
    }
    yscr_sync_check(&s, &si);   /* v0.4.2: the simulated display is synced */
    if (si.untimed || si.fired_index != -1) return 5;
    yscr_describe(&s, line, sizeof line);
    if (!strstr(line, "depth=2(pin,0 changes)")) return 6;
    yscr_settle_check(&s, &st);
    if (st.result != YSCR_SETTLE_SKIPPED || !strstr(line, "settle=SKIPPED(sim)")) return 7;
    if (st.foreground != YSCR_FG_NA || !strstr(line, "foreground=n/a")) return 8;
    if (hooked != 1 || st.hook_ns < 0) return 9;
    if (g_api.wait_flip(&s, NULL) != YSCR_OK || g_api.begin(&s, &f) != YSCR_OK) return 10;
    if (g_api.begin(&s, &f) != YSCR_ERR_ORDER || !strstr(g_api.error(&s), "begin")) return 11;
    if (g_api.flip(&s) != YSCR_OK) return 12;
    {   /* v0.18.0: a program's own SDL events at its time on SIM, where
         * yscr_event_input() has no clock map; a pen's mouse button only
         * with desc.keep_synthetic */
        SDL_Event ev;
        yin_event in;
        yscr_screen k;
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_EVENT_PEN_MOTION;
        ev.pmotion.which = 7;
        ev.pmotion.x = 10.0f;
        if (!yscr_event_input_at(&s, &ev, 12345, &in) || in.t != 12345 || in.kind != YIN_KIND_PEN) return 16;
        if (!yscr_event_input(&s, &ev, &in) || in.t != 0) return 17;
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        ev.button.which = SDL_PEN_MOUSEID;
        ev.button.button = 1;
        ev.button.down = true;
        if (yscr_event_input_at(&s, &ev, 12345, &in) || yscr_event_input(&s, &ev, &in)) return 18;
        memset(&k, 0, sizeof k);
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_SIM;
        d.keep_synthetic = true;
        if (!yscr_open(&k, &d)) return 19;
        if (!yscr_event_input_at(&k, &ev, 12345, &in) || in.t != 12345 || !(in.flags & YIN_SYNTHETIC) ||
            in.kind != YIN_KIND_MOUSE || in.type != YIN_PRESS)
            return 20;
        yscr_close(&k);
    }
    {   /* v0.23.0: the simulated display has no window, so no display */
        yscr_display_info di, list[1], out;
        const int32_t b[4] = { 0, 0, 1920, 1080 };
        char err[256];
        di.id = 7;
        yscr_get_display(&s, &di);
        if (di.id != 0) return 25;
        memset(list, 0, sizeof list);
        list[0].id = 3; list[0].w = 1920; list[0].h = 1080;
        if (yscr_find_display_in(list, 1, NULL, b, &out, err, sizeof err) != YSCR_OK || out.id != 3) return 26;
        if (yscr_find_display_in(list, 1, "x", b, &out, err, sizeof err) != YSCR_ERR_ARG || !err[0]) return 27;
    }
    yscr_close(&s);
#if !defined(__EMSCRIPTEN__)
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_WEB;   /* Emscripten only: refused with a message */
    if (yscr_open(&s, &d) || !strstr(yscr_error(&s), "not implemented")) return 14;
#endif
    {   /* v0.9.0: values, the last field; set on the enum rows only */
        const yscr_param* t = yscr_params(&n);
        int r, k = 0;
        for (r = 0; t && r < n; r++) k += (t[r].values != NULL) == !strcmp(t[r].type, "enum");
        if (!t || k != n) return 15;
    }
    {   /* v0.20.0: the extension phase, after the GPU's; the record holds 7 */
        yscr_record rr;
        if (YSCR_PHASE_EXTENSION != 6 || YSCR_N_PHASES != 7 || sizeof rr.phase_ns != 7 * sizeof(uint32_t)) return 21;
        yscr_mark(NULL, YSCR_PHASE_EXTENSION);
    }
    {   /* v0.21.0: sub-frames; the record keeps its size (the layout's n and
         * generation take its last two bytes) */
        yscr_subframes q;
        yscr_record rr;
        double ppm;
        memset(&q, 0, sizeof q);
        memset(&rr, 0, sizeof rr);
        if (YSCR_MAX_SUBFRAMES != 12 || YSCR_SUB_RGB != 0 || YSCR_SUB_B != 3 || YSCR_EV_SUBFRAMES != 18u) return 22;
        if (yscr_set_subframes(NULL, &q) != YSCR_ERR_CLOSED || yscr_subframes_get(NULL, &q, &ppm) != YSCR_ERR_CLOSED ||
            yscr_subframe_onset(NULL, &rr, 0) != 0) return 23;
        if (rr.subframes != 0 || rr.subframes_gen != 0) return 24;
    }
    return yscr_params(&n) && n > 0 ? 0 : 4;
}
