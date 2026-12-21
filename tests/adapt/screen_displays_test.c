/* screen_displays_test.c - ysp/screen.h's display ids (DISPLAY IDS,
 * v0.24.0) on SDL: self-checking, no display needed.
 *
 * SDL numbers the displays anew at each start of its video, and
 * yscr_displays() without a screen starts and stops it for the call.
 * Before v0.24.0 each list gave new ids and the header kept the last 16:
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
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS   /* getenv */
#endif
/* A mode switch at open, as the table sees it: from the moment open()
 * has listed the display it opens on, SDL reports that display 7 pixels
 * wider, until the test ends the switch after close. */
static unsigned g_switched;   /* SDL's id of the display "switched", 0 = none (no system header before the header's) */
static int g_switch_on_open;
#define YSCR__TEST_DISPLAY_LISTED(id) (g_switched = g_switch_on_open ? (unsigned)(id) : g_switched)
#define YSCR__TEST_DKEY(k) ((k)->w += g_switched && (k)->id == g_switched ? 7 : 0)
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
static int g_pr_display_current;   /* yscr_presenter_open.display is SDL's now */

static int pr_open(void* ctx, const yscr_presenter_open* in, yscr_caps* caps, char* err, size_t err_cap) {
    int i, n = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&n);
    g_pr_display_current = 0;
    for (i = 0; ids && i < n; i++) if (ids[i] == (SDL_DisplayID)in->display) g_pr_display_current = 1;
    SDL_free(ids);
    return yscr__sim_presenter.open(ctx, in, caps, err, err_cap);
}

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

static int same_ids(const yscr_display_info* a, int na, const yscr_display_info* b, int nb) {
    int i;
    if (na != nb) return 0;
    for (i = 0; i < na; i++) if (a[i].id != b[i].id) return 0;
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
    g_pr.open = pr_open;
    printf("screen_displays_test: ysp/screen.h %s, SDL video driver %s\n", yscr_version(), drv && drv[0] ? drv : "dummy");

    n0 = yscr_displays(first, 8);
    if (n0 < 1) { printf("  FAIL no display listed (%d): %s\n", n0, SDL_GetError()); return 1; }
    if (n0 > 8) n0 = 8;
    if (!(drv && drv[0])) check("the dummy display, which SDL names by its id, has the name \"\"", first[0].name[0] == 0);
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
        check("yscr_presenter_open.display is SDL's id now", g_pr_display_current);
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

#if defined(YSCR__KNOWN_MAX)
    /* a mode switch at open (review of 803ad466): open(the first list's
     * id), open(0) and open(SDL's id now, with the test holding SDL's
     * video up so that the id holds). The window's display, a list while
     * the screen is open, and the lists after the close and the next start
     * of SDL's video give the first list's id. */
    {
        static const char* how[3] = { "open(the first list's id)", "open(0)", "open(SDL's id now)" };
        uint32_t want0 = first[0].id;
        int m;
        for (i = 0; i < n0; i++) if (first[i].primary) want0 = first[i].id;
        for (m = 0; m < 3; m++) {
            uint32_t ask = m == 0 ? first[0].id : 0, want = m == 1 ? want0 : first[0].id;
            int held_video = 0, e;
            char what[160];
            if (m == 2) {
                held_video = SDL_InitSubSystem(SDL_INIT_VIDEO);
                n = yscr_displays(now, 8);   /* the entries' SDL ids of this start */
                for (e = 0; e < YSCR__KNOWN_MAX; e++) if (yscr__known[e].k.id == first[0].id) ask = yscr__known[e].raw;
                printf("  %s: SDL's id %u\n", how[m], (unsigned)ask);
            }
            g_switch_on_open = 1;
            if (!open_on(&s, ask)) {
                printf("  %s: %s\n", how[m], yscr_error(&s));
                snprintf(what, sizeof what, "%s with a mode switch", how[m]);
                check(what, 0);
            } else {
                yscr_display_info on;
                yscr_get_display(&s, &on);
                printf("  %s with a mode switch: yscr_get_display() id %u\n", how[m], (unsigned)on.id);
                snprintf(what, sizeof what, "%s with a mode switch: yscr_get_display() gives the listed id", how[m]);
                check(what, g_switched != 0 && on.id == want);
                n = yscr_displays(open_list, 8);
                if (n > 8) n = 8;
                check("... and a list while it is open gives the first ids", same_ids(first, n0, open_list, n));
                yscr_close(&s);
            }
            for (e = 0, k = 0; e < YSCR__KNOWN_MAX; e++) k += (int)yscr__known[e].held;
            check("... and close() lets go of the display's entry", k == 0);
            g_switch_on_open = 0;
            g_switched = 0;   /* the switch ends with the window */
            if (held_video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
            n = yscr_displays(now, 8);
            if (n > 8) n = 8;
            check("... and after the close and a new start, the lists give the first ids", same_list(first, n0, now, n));
        }
    }
#endif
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
#if defined(YSCR__KNOWN_MAX)   /* before v0.24.0 the entries were another table */
    /* a display moved between starts (its entry 5 pixels off): refused,
     * not taken by its name, with what to do, and the same at the second
     * open as at the first (review of 8701e9aa, M3) */
    {
        int e, m;
        char first_err[256];
        first_err[0] = 0;
        for (e = 0; e < YSCR__KNOWN_MAX && yscr__known[e].k.id != first[0].id; e++) { }
        check("the first display's entry", e < YSCR__KNOWN_MAX);
        if (e < YSCR__KNOWN_MAX) {
            yscr__known[e].k.x += 5;
            for (m = 0; m < 2; m++) {
                if (open_on(&s, first[0].id)) {
                    check("open() on a display moved since its list is refused", 0);
                    yscr_close(&s);
                    continue;
                }
                printf("  open(%u), try %d: %s\n", (unsigned)first[0].id, m + 1, yscr_error(&s));
                if (m == 0) {
                    snprintf(first_err, sizeof first_err, "%s", yscr_error(&s));
                    check("open() on a display moved since its list is refused: find it by name, not \"gone\"",
                          strstr(first_err, "displays of that name now: 1,") != NULL &&
                          strstr(first_err, "yscr_find_display") != NULL && strstr(first_err, "gone") == NULL);
                } else {
                    check("... and so is the second open, with the same message", !strcmp(first_err, yscr_error(&s)));
                }
            }
            yscr__known[e].k.x -= 5;
            if (!open_on(&s, first[0].id)) {
                printf("  open(%u): %s\n", (unsigned)first[0].id, yscr_error(&s));
                check("... and with the entry back, open() takes the id", 0);
            } else {
                check("... and with the entry back, open() takes the id", 1);
                yscr_close(&s);
            }
        }
    }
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
            check("open() on a display that went is refused, and says what to do",
                  strstr(yscr_error(&s), "was 'gone' at -99999,") != NULL &&
                  strstr(yscr_error(&s), "no display has that name now: find one by name (yscr_find_display) or list "
                                         "again (yscr_displays)") != NULL);
        }
        check("yscr_modes() on it: YSCR_ERR_ARG", yscr_modes(first[0].id, modes, 256) == YSCR_ERR_ARG);
    }
#endif
    printf("screen_displays_test: %s\n", g_fail ? "FAILED" : "all checks passed");
    return g_fail;
}
