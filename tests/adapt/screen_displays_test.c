/* screen_displays_test.c - ysp/screen.h's display ids (DISPLAY IDS,
 * v0.23.1) on SDL: self-checking, no display needed.
 *
 * SDL numbers the displays anew at each start of its video, and
 * yscr_displays() without a screen starts and stops it for the call.
 * Before v0.23.1 each list gave new ids and the header kept the last 16:
 * an id from a list 16 lists back (8 on two displays) named nothing, and
 * open() failed with SDL's "Invalid display". This test lists 40 times,
 * then uses the first list's id with yscr_modes() and open(), compares it
 * with yscr_get_display() and with a list made while the screen is open,
 * and checks the message for an id that names no display.
 *
 * SDL's dummy video driver by default (one display, 1024x768, named by
 * its id); YSCR_DISPLAYS_TEST_DRIVER names another (x11 on a desktop, to
 * see more displays; a small window opens for about a second). The
 * screen is BACKEND_CUSTOM: the SIM presenter with a window, since the
 * dummy driver has no GL. Returns 0 when every check passed, 1 otherwise.
 *
 * Build: CMake's test_screen_displays (with SDL3), or
 * gcc -std=c11 -Iinclude -I<SDL3>/include tests/adapt/screen_displays_test.c
 * -L<SDL3>/lib -lSDL3 -lm -lpthread -ldl
 */
#define YSP_SCREEN_IMPLEMENTATION
#include "ysp/screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;
static void check(const char* what, int ok) {
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) g_fail = 1;
}

static uint64_t g_ctx[YSCR__BACKEND_WORDS];
static yscr_presenter g_pr;

static bool open_on(yscr_screen* s, uint32_t display) {
    yscr_desc d;
    memset(s, 0, sizeof *s);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_CUSTOM;
    d.presenter = &g_pr;
    d.presenter_ctx = g_ctx;
    d.windowed = true;
    d.window_w = 160;
    d.window_h = 120;
    d.icon_sdl = true;   /* the dummy driver has no window icon */
    d.display = display;
    return yscr_open(s, &d);
}

static int same_list(const yscr_display_info* a, int na, const yscr_display_info* b, int nb) {
    int i;
    if (na != nb) return 0;
    /* not the names: the dummy driver's is its id, new at each start */
    for (i = 0; i < na; i++)
        if (a[i].id != b[i].id || a[i].x != b[i].x || a[i].y != b[i].y || a[i].w != b[i].w || a[i].h != b[i].h) return 0;
    return 1;
}

int main(void) {
    static yscr_screen s;
    yscr_display_info first[8], now[8], open_list[8], got;
    yscr_mode modes[256];
    const char* drv = getenv("YSCR_DISPLAYS_TEST_DRIVER");
    int n0, n, i, k0, k, all_same = 1, all_modes = 1, last = 0;
    uint32_t bogus = 0x7ffffff0u;
    memset(&got, 0, sizeof got);

    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, drv && drv[0] ? drv : "dummy");
    g_pr = yscr__sim_presenter;
    g_pr.needs_window = true;
    printf("screen_displays_test: ysp/screen.h %s, SDL video driver %s\n", yscr_version(), drv && drv[0] ? drv : "dummy");

    n0 = yscr_displays(first, 8);
    if (n0 < 1) { printf("  FAIL no display listed (%d): %s\n", n0, SDL_GetError()); return 1; }
    if (n0 > 8) n0 = 8;
    for (i = 0; i < n0; i++)
        printf("  list 1: id %u '%s' at %d,%d %dx%d%s\n", (unsigned)first[i].id, first[i].name, (int)first[i].x,
               (int)first[i].y, (int)first[i].w, (int)first[i].h, first[i].primary ? " (primary)" : "");
    k0 = yscr_modes(first[0].id, modes, 256);
    check("yscr_modes() on the first list's id", k0 >= 0 && k0 == yscr_modes(0, modes, 256));

    /* 40 lists: each starts SDL's video, which numbers the displays anew */
    for (i = 2; i <= 41; i++) {
        n = yscr_displays(now, 8);
        if (n > 8) n = 8;
        if (!same_list(first, n0, now, n)) {
            if (all_same) printf("  list %d: id %u (list 1: %u)\n", i, n > 0 ? (unsigned)now[0].id : 0u, (unsigned)first[0].id);
            all_same = 0;
        }
        k = yscr_modes(first[0].id, modes, 256);
        if (k != k0) {
            if (all_modes) printf("  after list %d: yscr_modes(%u) = %d (%s)\n", i, (unsigned)first[0].id, k, yscr_strerror(k));
            all_modes = 0;
        }
        last = i;
    }
    printf("  %d lists made\n", last);
    check("40 more lists give the first list's ids", all_same);
    check("yscr_modes() on the first list's ids after each of them", all_modes);
    for (i = 0; i < n0; i++) check("... and on each display's", yscr_modes(first[i].id, modes, 256) >= 0);

    /* open on the first list's id, 40 starts of SDL's video later */
    if (!open_on(&s, first[0].id)) {
        printf("  open(%u): %s\n", (unsigned)first[0].id, yscr_error(&s));
        check("open() on the first list's id", 0);
    } else {
        yscr_frame f;
        check("open() on the first list's id", 1);
        yscr_get_display(&s, &got);
        printf("  open: yscr_get_display() id %u '%s'\n", (unsigned)got.id, got.name);
        check("yscr_get_display() gives the listed id", got.id == first[0].id);
        n = yscr_displays(open_list, 8);
        if (n > 8) n = 8;
        check("a list while the screen is open gives the same ids", same_list(first, n0, open_list, n));
        check("yscr_modes() on it with the screen open", yscr_modes(first[0].id, modes, 256) == k0);
        check("a frame", yscr_begin(&s, &f) == YSCR_OK && yscr_flip(&s) == YSCR_OK);
        yscr_close(&s);
    }
    /* yscr_get_display()'s id after the close (Screen.display() in ysp-vis) */
    if (!got.id) {
        check("open() again on yscr_get_display()'s id", 0);
    } else if (!open_on(&s, got.id)) {
        printf("  open(%u): %s\n", (unsigned)got.id, yscr_error(&s));
        check("open() again on yscr_get_display()'s id", 0);
    } else {
        check("open() again on yscr_get_display()'s id", 1);
        yscr_close(&s);
    }

    /* an id that names no display: refused with what to do, not SDL's
     * "Invalid display" */
    check("yscr_modes() on an id never given: YSCR_ERR_ARG", yscr_modes(bogus, modes, 256) == YSCR_ERR_ARG);
    if (open_on(&s, bogus)) {
        check("open() on an id never given is refused", 0);
        yscr_close(&s);
    } else {
        printf("  open(%u): %s\n", (unsigned)bogus, yscr_error(&s));
        check("open() on an id never given is refused, and says to list again",
              strstr(yscr_error(&s), "is no display now") != NULL &&
              strstr(yscr_error(&s), "list the displays again") != NULL);
    }
#if defined(YSCR__KNOWN_MAX)   /* before v0.23.1 the entries were another table */
    /* a display that went: its entry moved where no display is */
    {
        int e;
        for (e = 0; e < YSCR__KNOWN_MAX; e++) {
            if (yscr__known[e].k.id != first[0].id) continue;
            snprintf(yscr__known[e].k.name, sizeof yscr__known[e].k.name, "gone");
            yscr__known[e].k.x = -99999;
            break;
        }
        check("the first display's entry", e < YSCR__KNOWN_MAX);
        if (open_on(&s, first[0].id)) {
            check("open() on a display that went is refused", 0);
            yscr_close(&s);
        } else {
            printf("  open(%u): %s\n", (unsigned)first[0].id, yscr_error(&s));
            check("open() on a display that went is refused, and says to list again",
                  strstr(yscr_error(&s), "('gone' at -99999,") != NULL &&
                  strstr(yscr_error(&s), "list the displays again") != NULL);
        }
        check("yscr_modes() on it: YSCR_ERR_ARG", yscr_modes(first[0].id, modes, 256) == YSCR_ERR_ARG);
    }
#endif
    printf("screen_displays_test: %s\n", g_fail ? "FAILED" : "all checks passed");
    return g_fail;
}
