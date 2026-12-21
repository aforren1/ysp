/* screen_glx_test.c - ysp/screen.h's GLX_OML backend on a real X display.
 *
 * Self-checking, like screen_test.c, but it needs an X session with Mesa
 * (DRI3 and Present) and takes the screen for about 6 s, so ctest does not
 * run it. CMake builds it as test_screen_glx on Linux with SDL3; the
 * mutation list (tests/mutate/screen.toml, glx-*) runs it.
 *
 *   1. 120 frames fullscreen, each for the next vblank: every record has an
 *      observed onset (not ESTIMATED or OCCLUDED), on the planned vblank,
 *      path independent (Present flip), tier 1, and the onset is on the
 *      ysp_rt clock (within a second before the record completes).
 *   2. 120 frames held 0 to 3 vblanks past the prediction: each is shown
 *      on the vblank asked for, never early.
 *   3. The describe line reads _VARIABLE_REFRESH back as 0.
 *   4. 20 keys injected through XTEST (keycode 192, which Xfce's keymap
 *      gives XF86Launch5 and nothing binds) while the window has the focus:
 *      each comes back from yscr_poll() with the X server's time, 3 ms
 *      before to 1 ms after the injection (SDL's own stamp is the next
 *      frame's pump, 8 to 17 ms later); one of 20 may be late (the server
 *      handled the request late in 2 of 10 runs). Skipped without libXtst
 *      or focus. Then 20 left clicks through XTEST at the window's center
 *      (v0.18.0): each comes back with SDL's stamp, its pump's time, not
 *      before the injection, and with the per-event tier ysp/input.h gives
 *      its `which` (XTEST's are 0, the core pointer's: tier 3); the
 *      stamps' spread is printed (ysp/input.h's Linux mouse bounds).
 *   5. With vblank_mode=0 in the environment, open() refuses. A thread
 *      pushes into the input bridge all the while, as a device's reader
 *      does (v0.22.0): its first push that gets in is held inside the
 *      doorbell until the failed open's close shuts the gate, then 20 ms
 *      more, and SDL's events must still be up then (the close waits for
 *      it before SDL quits). After the close, pushes return
 *      YSCR_ERR_CLOSED and store nothing.
 *  13. Last (v0.22.0): an SDL event watch closes a 320 x 200 window when
 *      a doorbell passes, so the close runs inside yscr_push_input(). That
 *      is unsupported and refused at entry: the window stays open and
 *      shows frames, yscr_error() says so, close_refused counts it, and
 *      the owner's close then quits SDL's video. Then, after another
 *      refused close, another thread's push is held 1.5 s inside while
 *      the owner closes (yscr_error() keeps both messages): the close
 *      waits the 1 s bound and keeps SDL up (sdl_kept 1). An event pushed
 *      into the kept SDL's queue is gone after the next open (the first
 *      screen up flushes it); one pushed after that session is seen in
 *      the next (the flush is once).
 *   6. In an 800 x 600 window (the Present copy path): depth 1, so 60
 *      frames each show on the next vblank, tier 2.
 *   7. desc.x11_override_redirect: the fullscreen window is
 *      override-redirect, its flips are Present flips, and it has the
 *      keyboard focus (20 of 20 XTEST keys; no window manager gives it).
 *   8. The panic (PANIC), in a child that runs this program again: the
 *      parent sets a ramp that is not identity on X screen 0's CRTC; the
 *      child opens fullscreen with desc.panic and, if the display lists
 *      one, a 59.94 Hz mode (which resets the ramp), and stops calling begin();
 *      the parent sends Shift+Esc three times through XTEST. The child
 *      must end with YSCR_PANIC_EXIT_CODE and leave the parent's ramp and
 *      the CRTC's mode as they were. The parent puts the identity back.
 *  10. desc.x_display ":0.1", in a child (it sets DISPLAY before SDL's
 *      video starts): SDL's window is on X screen 1 and its 120 flips are
 *      tier 1; a second screen asking for ":0.0" in that process is
 *      refused (SDL 3 drives one X screen per process). Skipped with one
 *      X screen.
 *   9. A clean close with a ramp that is not identity: fullscreen in the
 *      desktop mode says os_gamma=set and puts the ramp back at close; in
 *      a 59.94 Hz mode (the switch resets the ramp), close puts back the
 *      mode and then the ramp.
 *  11. Kernel key times: two uinput keyboards send keycode 192 (KEY_F14),
 *      one made before open() (found in /dev/input), one while the screen
 *      is open (found by inotify). Each key comes back from yscr_poll()
 *      with the kernel's time, inside the write() to uinput (the X
 *      server's time is 0.3 to 2 ms before it). Skipped when /dev/uinput
 *      cannot be opened or this process cannot read the new keyboard's
 *      node (no uaccess rule; docs/screen.md, "Kernel key times").
 *  12. desc.raw_mice on Linux: a uinput mouse (made before open, so X has
 *      added it) sends 20 clicks with a move while the window has the
 *      focus: each press comes from yscr_event_input() with the kernel's
 *      time (inside the write()), SDL's id of that mouse (not UNLISTED),
 *      the left button, and the move. With the focus moved to the root
 *      window, 5 more clicks give nothing. The describe line's raw_mice=
 *      counts at least the 40 reports, 10 dropped without the focus and
 *      no SYN_DROPPED (v0.18.0). Then (v0.22.0) an SDL event watch
 *      closes the screen on the reader's push, on the reader's thread:
 *      refused, the screen and the reader stay, and the owner's close
 *      stops the reader. Skipped like part 11.
 *
 *  14. The display used (v0.23.0), in the run of parts 1 to 4: the
 *      fullscreen window's yscr_get_display() is SDL's primary, by id,
 *      name and bounds; the describe line has sdl_display='<name>'(id=...);
 *      yscr_find_display() finds it by name and bounds, and by each alone
 *      where no other display on $DISPLAY's X screen has it (each X
 *      screen's displays start at 0,0, so with two X screens bounds alone
 *      match two, and the one on $DISPLAY's screen is taken), and
 *      refuses a name no display has, listing the displays. Then, with
 *      two X screens, in a child on ":0.1": a desc.display that SDL lists
 *      on X screen 0 is refused before any window, the message naming
 *      desc.x_display ":0.0" (SDL would put the window on screen 1 and
 *      report screen 0's display); and, when no display SDL lists is on
 *      X screen 1 (its output disconnected, as on this desktop with the
 *      second monitor off), desc.display 0 is refused, the message saying
 *      so (before v0.23.0 it opened on screen 1 with screen 0's mode and
 *      bounds); when screen 1 has one, the bounds it shares with screen
 *      0's give screen 1's from ":0.1". Then a second child on ":0.1"
 *      with screen 1's primary output cleared (put back after it and at
 *      exit; by hand: xrandr -d :0.1 --output <out> --primary):
 *      desc.display 0 opens on screen 1's display and yscr_get_display()
 *      names it, though SDL lists screen 0's first and names that one
 *      for the window.
 *  15. A stall at the clock (v0.24.2), in a 320 x 200 window: the main
 *      thread sleeps 300 ms at one of the header's clock reads, so a
 *      swap's Present event waits in the socket past the wait's end. The
 *      open's probe, the stall at the first read after its swap: open()
 *      succeeds (before, it gave "no Present event for a swap", and the
 *      UST check failed by the stall). A frame 3 vblanks on, the stall at
 *      the read after the acquire's first look at the events: the record
 *      is measured, not OCCLUDED (before, the acquire gave up on the
 *      clock read after that look).
 *   0. With no display (v0.18.0): on SIM, yscr_event_input_at() gives an
 *      SDL event the caller's time, and desc.keep_synthetic keeps a pen's
 *      mouse button, flagged YIN_SYNTHETIC; without it, it is dropped.
 *
 * With DISPLAY set, the test runs in a child under a guard process (see
 * guard()): Ctrl-C ends it through exit(), so the header puts the mode
 * and ramps back, and the guard puts back what is still off; Ctrl-Z
 * stops both.
 *
 * Exit 0 on pass, 1 on a failed check; 0 with "SKIP" when there is no X
 * display or the backend does not open (no SDL X11 driver, no DRI3). With
 * YSCR_GLX_TEST_REQUIRE=1 (the mutation list sets it), a backend that does
 * not open is a failure: open() refuses on purpose when Present's events
 * or clock are not what it measured, and a fault there looks the same.
 */
/* Part 5's doorbell: the header's own, but with g_hold set the first
 * push holds inside it (see part 5) */
static volatile int g_hold, g_held, g_down_inside, g_hold_long;
static int test_bell(int seq);
#define YSCR__DOORBELL(seq) test_bell(seq)
/* Part 15's clock: the header's reads, one of which can stall */
static long long stall_now(void);
#define YSCR__NOW() ((int64_t)stall_now())
#define YSP_SCREEN_IMPLEMENTATION
#include "ysp/screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <linux/uinput.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <sys/prctl.h>
#include <unistd.h>

static volatile pid_t g_kid;   /* a child that runs this program again, while it runs */
static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "screen_glx_test: FAIL line %d: %s\n", __LINE__, #c); g_failures++; } } while (0)

typedef struct seen {
    int n, observed, on_plan, early, independent, tier1, on_clock;
} seen;

static void on_flip(void* ctx, const yscr_record* r, const yscr_trigger_result* trig, int n_trig) {
    seen* s = (seen*)ctx;
    int64_t now = (int64_t)yrt_now_ns();
    (void)trig; (void)n_trig;
    if (r->index < 0) return;
    s->n++;
    if (!(r->flags & (YSCR_FLIP_ESTIMATED | YSCR_FLIP_OCCLUDED | YSCR_FLIP_SKIPPED))) s->observed++;
    if (r->dropped == 0 && !(r->flags & YSCR_FLIP_EARLY)) s->on_plan++;
    if (r->flags & YSCR_FLIP_EARLY) s->early++;
    if (r->path == YSCR_PATH_INDEPENDENT) s->independent++;
    if (r->tier == YSCR_TIER_1) s->tier1++;
    if (r->onset > now - 1000000000LL && r->onset <= now + 2000000LL) s->on_clock++;
}

static int test_bell(int seq) {
    SDL_Event ev;
    if (!yscr__in.type) return 0;
    if (__atomic_exchange_n(&g_hold_long, 0, __ATOMIC_SEQ_CST)) {
        /* part 13: a push held 1.5 s inside (a caller's watch that blocks,
         * here before SDL's lock, so the close's window events pass) */
        __atomic_store_n(&g_held, 1, __ATOMIC_SEQ_CST);
        yrt_sleep_ns(YRT_MS(1500));
    }
    if (__atomic_exchange_n(&g_hold, 0, __ATOMIC_SEQ_CST)) {
        int64_t end = (int64_t)yrt_now_ns() + YRT_S(3);
        g_held = 1;
        while (__atomic_load_n(&yscr__in.up, __ATOMIC_SEQ_CST) > 0 && (int64_t)yrt_now_ns() < end) yrt_sleep_ns(YRT_US(100));
        yrt_sleep_ns(YRT_MS(20));
        if (!SDL_WasInit(SDL_INIT_EVENTS)) {   /* SDL quit under this push */
            g_down_inside = 1;
            return 0;
        }
    }
    memset(&ev, 0, sizeof ev);
    ev.type = yscr__in.type;
    ev.user.code = seq;
    return SDL_PushEvent(&ev) ? 1 : 0;
}

static volatile int g_push_stop, g_push_ok, g_push_closed;

/* Part 13: an SDL event watch that closes the screen when a doorbell
 * passes, from inside yscr_push_input() */
static yscr_screen* volatile g_close_in_watch;
static volatile int g_watch_closed, g_watch_off_main;
static pthread_t g_main_thread;

/* Part 15: armed, the swap (g_stall_on_swap) or a look at Present's
 * events that finds none (g_stall_on_look) arms the stall; the main
 * thread's g_stall_next-th clock read in the header after it then sleeps
 * g_stall_ns first: the 2nd after the swap (the 1st sets the probe's
 * end), the 1st after the look. Other threads' reads (the input readers)
 * do not stall. */
static volatile int g_stall_on_swap, g_stall_on_look, g_stall_next, g_stall_hits;
/* The pin: the first Present call after the stall, 1 a look at the queue
 * (a pump), 2 xcb_poll_for_event() (the late read of the socket). A stall
 * at another clock read than the one before the late read gives 1, and
 * the mutants it is there to kill could pass. */
static volatile int g_after_stall, g_first_after;
static long long g_stall_ns;
static int64_t (*g_real_swap)(void*, yscr__XID, int64_t, int64_t, int64_t);
static void* (*g_real_poll_special)(void*, void*);
static void* (*g_real_poll_event)(void*);
static void* stall_poll_event(void* xc) {
    if (g_after_stall && pthread_equal(pthread_self(), g_main_thread)) { g_after_stall = 0; g_first_after = 2; }
    return g_real_poll_event(xc);
}
static void* stall_poll_special(void* xc, void* se) {
    void* ev;
    if (g_after_stall && pthread_equal(pthread_self(), g_main_thread)) { g_after_stall = 0; g_first_after = 1; }
    ev = g_real_poll_special(xc, se);
    if (!ev && g_stall_on_look && pthread_equal(pthread_self(), g_main_thread)) { g_stall_on_look = 0; g_stall_next = 1; }
    return ev;
}
static long long stall_now(void) {
    if (g_stall_next && pthread_equal(pthread_self(), g_main_thread) && --g_stall_next == 0) {
        g_stall_hits++;
        yrt_sleep_ns(g_stall_ns);
        g_first_after = 0;
        g_after_stall = 1;
    }
    return (long long)yrt_now_ns();
}
static int64_t stall_swap(void* dpy, yscr__XID w, int64_t target, int64_t div, int64_t rem) {
    int64_t sbc = g_real_swap(dpy, w, target, div, rem);
    if (g_stall_on_swap) { g_stall_on_swap = 0; g_stall_next = 2; }
    return sbc;
}

/* ud non-NULL: only on another thread than main (part 12's reader) */
static bool SDLCALL close_watch(void* ud, SDL_Event* ev) {
    int off_main = !pthread_equal(pthread_self(), g_main_thread);
    if (ud && !off_main) return true;
    if (g_close_in_watch && ev->type == yscr_input_event_type()) {
        yscr_screen* sc = g_close_in_watch;
        g_close_in_watch = NULL;
        yscr_close(sc);
        g_watch_off_main = off_main;
        __atomic_store_n(&g_watch_closed, 1, __ATOMIC_SEQ_CST);
    }
    return true;
}

static void* push_once(void* arg) {
    yin_event e;
    (void)arg;
    memset(&e, 0, sizeof e);
    e.kind = YIN_KIND_BOX;
    (void)yscr_push_input(&e);
    return NULL;
}

static void* pusher(void* arg) {
    (void)arg;
    while (!__atomic_load_n(&g_push_stop, __ATOMIC_SEQ_CST)) {
        yin_event e;
        int rc;
        memset(&e, 0, sizeof e);
        e.t = (int64_t)yrt_now_ns();
        e.kind = YIN_KIND_BOX;
        e.type = YIN_PRESS;
        e.control = 1;
        rc = yscr_push_input(&e);
        if (rc == YSCR_OK) g_push_ok++;
        else if (rc == YSCR_ERR_CLOSED) g_push_closed++;
        yrt_sleep_ns(YRT_US(200));
    }
    return NULL;
}

static int open_glx(yscr_screen* s) {
    yscr_desc d;
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    return yscr_open(s, &d);
}

static void clear(yscr_screen* s) {
    typedef void (*clear_color_fn)(float, float, float, float);
    typedef void (*clear_fn)(unsigned int);
    clear_color_fn cc = (clear_color_fn)yscr_gl_proc(s, "glClearColor");
    clear_fn cl = (clear_fn)yscr_gl_proc(s, "glClear");
    if (cc && cl) { cc(0.2f, 0.2f, 0.2f, 1.0f); cl(0x4000u); }
}

static int g_xtest_tier3;

/* Part 4. Returns the keys that came back within the window, or -1 when
 * XTEST or the focus is missing. */
static int xtest_keys(yscr_screen* s, int* received) {
    void* (*open_display)(const char*) = NULL;
    int (*close_display)(void*) = NULL;
    int (*flush)(void*) = NULL;
    int (*fake_key)(void*, unsigned int, int, unsigned long) = NULL;
    void *x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL), *xtst = dlopen("libXtst.so.6", RTLD_NOW), *p, *dpy;
    int injected = 0, ok = 0, waiting = 0;
    int64_t t_inj = 0, give_up = 0, end = (int64_t)yrt_now_ns() + 10000000000LL;
    *received = 0;
    if (!x11 || !xtst) return -1;
    p = dlsym(x11, "XOpenDisplay");  memcpy(&open_display, &p, sizeof p);
    p = dlsym(x11, "XCloseDisplay"); memcpy(&close_display, &p, sizeof p);
    p = dlsym(x11, "XFlush");        memcpy(&flush, &p, sizeof p);
    p = dlsym(xtst, "XTestFakeKeyEvent"); memcpy(&fake_key, &p, sizeof p);
    if (!open_display || !close_display || !flush || !fake_key || !(dpy = open_display(NULL))) return -1;
    while ((injected < 20 || waiting) && (int64_t)yrt_now_ns() < end) {
        yscr_frame f;
        SDL_Event ev;
        int64_t t_ev;
        if (yscr_begin(s, &f) != YSCR_OK) break;
        while (yscr_poll(s, &ev, &t_ev)) {
            yin_event in;
            /* every key, so the key filter sees each press's release */
            bool have = yscr_event_input(s, &ev, &in);
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.raw == 192 && waiting) {
                (*received)++;
                /* the X server's time (XTEST has no evdev node): tier 3 on
                 * the event, with kernel key times on or off (v0.19.0) */
                if (have && in.stamp == YIN_TIER_3) g_xtest_tier3++;
                if (t_ev >= t_inj - 3000000 && t_ev <= t_inj + 1000000) ok++;
                else printf("  key %d: stamp %+.3f ms from the injection, outside -3 to +1\n", *received,
                            (double)(t_ev - t_inj) / 1e6);
                waiting = 0;
            }
        }
        if (waiting && (int64_t)yrt_now_ns() > give_up) waiting = 0;
        /* 60 ms apart: yscr_event_input() takes a press of the same key
         * within 50 ms for a second report (INPUT) */
        if (!waiting && injected < 20 && SDL_GetKeyboardFocus() == yscr_window(s) &&
            (int64_t)yrt_now_ns() - t_inj >= 60000000) {
            yrt_sleep_until(yrt_now_ns() + 2000000u * (uint64_t)(injected % 4), 0);
            t_inj = (int64_t)yrt_now_ns();
            fake_key(dpy, 192, 1, 0);
            fake_key(dpy, 192, 0, 0);
            flush(dpy);
            give_up = t_inj + 500000000;
            waiting = 1;
            injected++;
        }
        clear(s);
        yscr_flip(s);
    }
    close_display(dpy);
    return injected == 0 ? -1 : ok;
}

/* Part 4, mouse buttons. SDL 3.4.18 stamps an X11 button with
 * SDL_GetTicksNS() when its pump reads it (X11_GetEventTimestamp() in
 * src/video/x11/SDL_x11events.c), and the header keeps that stamp. 20 left
 * clicks through XTEST at the window's center, at phases 0 to 15 ms after
 * the frame's poll. Returns the presses whose stamp is not before the
 * injection, or -1 when XTEST or the focus is missing; lo, hi, sum: stamp
 * minus injection, ns, over the presses received. */
static int xtest_buttons(yscr_screen* s, int* received, int64_t* lo, int64_t* hi, int64_t* sum, int* stamp0,
                         int* which0) {
    void* (*open_display)(const char*) = NULL;
    int (*close_display)(void*) = NULL;
    int (*flush)(void*) = NULL;
    int (*fake_button)(void*, unsigned int, int, unsigned long) = NULL;
    int (*fake_motion)(void*, int, int, int, unsigned long) = NULL;
    void *x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL), *xtst = dlopen("libXtst.so.6", RTLD_NOW), *p, *dpy;
    int injected = 0, ok = 0, waiting = 0, w = 0, h = 0, moved = 0;
    int64_t t_inj = 0, give_up = 0, end = (int64_t)yrt_now_ns() + 10000000000LL;
    *received = 0;
    *lo = INT64_MAX; *hi = INT64_MIN; *sum = 0; *stamp0 = *which0 = 0;
    if (!x11 || !xtst) return -1;
    p = dlsym(x11, "XOpenDisplay");  memcpy(&open_display, &p, sizeof p);
    p = dlsym(x11, "XCloseDisplay"); memcpy(&close_display, &p, sizeof p);
    p = dlsym(x11, "XFlush");        memcpy(&flush, &p, sizeof p);
    p = dlsym(xtst, "XTestFakeButtonEvent"); memcpy(&fake_button, &p, sizeof p);
    p = dlsym(xtst, "XTestFakeMotionEvent"); memcpy(&fake_motion, &p, sizeof p);
    if (!open_display || !close_display || !flush || !fake_button || !fake_motion || !(dpy = open_display(NULL)))
        return -1;
    SDL_GetWindowSize(yscr_window(s), &w, &h);
    while ((injected < 20 || waiting) && (int64_t)yrt_now_ns() < end) {
        yscr_frame f;
        SDL_Event ev;
        int64_t t_ev;
        if (yscr_begin(s, &f) != YSCR_OK) break;
        while (yscr_poll(s, &ev, &t_ev)) {
            yin_event in;
            if (ev.type != SDL_EVENT_MOUSE_BUTTON_DOWN || ev.button.button != 1 || !waiting) continue;
            (*received)++;
            if (t_ev - t_inj < *lo) *lo = t_ev - t_inj;
            if (t_ev - t_inj > *hi) *hi = t_ev - t_inj;
            *sum += t_ev - t_inj;
            if (t_ev >= t_inj) ok++;
            else printf("  button %d: stamp %+.3f ms from the injection, before it\n", *received,
                        (double)(t_ev - t_inj) / 1e6);
            /* XTEST's buttons come as the core pointer's (which 0): tier 3
             * on the event; a device's id: the source table's tier */
            if (yscr_event_input(s, &ev, &in) && in.t == t_ev &&
                in.stamp == (ev.button.which ? 0 : YIN_TIER_3)) (*stamp0)++;
            if (ev.button.which == 0) (*which0)++;
            waiting = 0;
        }
        if (waiting && (int64_t)yrt_now_ns() > give_up) waiting = 0;
        if (!moved && SDL_GetKeyboardFocus() == yscr_window(s)) {
            fake_motion(dpy, -1, w / 2, h / 2, 0);
            flush(dpy);
            moved = 1;
        } else if (moved && !waiting && injected < 20 && SDL_GetMouseFocus() == yscr_window(s)) {
            yrt_sleep_until(yrt_now_ns() + 1000000u * (uint64_t)((injected * 7) % 16), 0);
            t_inj = (int64_t)yrt_now_ns();
            fake_button(dpy, 1, 1, 0);
            fake_button(dpy, 1, 0, 0);
            flush(dpy);
            give_up = t_inj + 500000000;
            waiting = 1;
            injected++;
        }
        clear(s);
        yscr_flip(s);
    }
    close_display(dpy);
    return injected == 0 ? -1 : ok;
}


/* Part 11: a keyboard made through uinput, or -1. *readable says whether
 * this process can read its event node (udev's ACL; waits up to 1 s). */
static int uinput_kbd(int* readable) {
    struct uinput_setup us;
    int k, fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    /* udev calls it a keyboard, which the uaccess rule needs, only with
     * all of KEY_ESC to KEY_S */
    for (k = KEY_ESC; k < 32; k++) ioctl(fd, UI_SET_KEYBIT, k);
    ioctl(fd, UI_SET_KEYBIT, KEY_F14);
    memset(&us, 0, sizeof us);
    us.id.bustype = BUS_USB;
    us.id.vendor = 0x1209;
    us.id.product = 0x0001;
    snprintf(us.name, sizeof us.name, "ysp screen_glx_test");
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) { close(fd); return -1; }
    *readable = 0;
    {
        char sys[64] = {0}, path[160];
        int t, e;
        ioctl(fd, UI_GET_SYSNAME(sizeof sys), sys);
        for (t = 0; t < 100 && !*readable; t++) {
            for (e = 0; e < 256 && !*readable; e++) {
                snprintf(path, sizeof path, "/sys/devices/virtual/input/%s/event%d", sys, e);
                if (access(path, F_OK) == 0) {
                    snprintf(path, sizeof path, "/dev/input/event%d", e);
                    *readable = access(path, R_OK) == 0;
                }
            }
            if (!*readable) yrt_sleep_ns(YRT_MS(10));
        }
    }
    return fd;
}

static void uinput_key(int fd, int down) {
    struct input_event e[2];
    memset(e, 0, sizeof e);
    e[0].type = EV_KEY;
    e[0].code = KEY_F14;
    e[0].value = down;
    e[1].type = EV_SYN;
    e[1].code = SYN_REPORT;
    if (write(fd, e, sizeof e) != (ssize_t)sizeof e) perror("uinput");
}

/* Part 11 (v0.19.0): keys with the kernel's time from yscr_event_input():
 * the stamp equal to yscr_poll()'s, stamp 0 (the source entry's tier, not
 * tier 3), and the stamp minus the write()'s start, min and max (ysp/input.h's
 * YIN__X11_KERNEL bounds). */
static int g_kernel_tier_ok, g_kernel_n;
static int64_t g_kernel_lo = INT64_MAX, g_kernel_hi = INT64_MIN;

/* Sends n keys after the first that comes back (Xorg adds a new keyboard
 * about a second after it appears). Returns the keys whose press came back
 * with a time inside the write(), or -1 when none came back. */
static int uinput_keys(yscr_screen* s, int fd, int n, int* received) {
    int injected = 0, ok = 0, waiting = 0, warm = 0;
    int64_t w0 = 0, w1 = 0, give_up = 0, end = (int64_t)yrt_now_ns() + 10000000000LL;
    *received = 0;
    while ((injected < n || waiting) && (int64_t)yrt_now_ns() < end) {
        yscr_frame f;
        SDL_Event ev;
        int64_t t_ev;
        if (yscr_begin(s, &f) != YSCR_OK) break;
        while (yscr_poll(s, &ev, &t_ev)) {
            yin_event in;
            bool have = yscr_event_input(s, &ev, &in);   /* every key: the filter pairs releases */
            if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.raw == 192 && waiting) {
                waiting = 0;
                if (!warm) { warm = 1; continue; }
                (*received)++;
                /* the kernel's us truncates: up to 1 us before the call */
                if (t_ev >= w0 - 1000 && t_ev <= w1) ok++;
                else printf("  key %d: stamp %+.3f ms from the write\n", *received, (double)(t_ev - w0) / 1e6);
                {
                    yscr_caps c;
                    yscr_get_caps(s, &c);
                    if (c.os_input_stamps && have && in.stamp == 0 && in.t == t_ev) g_kernel_tier_ok++;
                    g_kernel_n++;
                    if (t_ev - w0 < g_kernel_lo) g_kernel_lo = t_ev - w0;
                    if (t_ev - w0 > g_kernel_hi) g_kernel_hi = t_ev - w0;
                }
            }
        }
        if (waiting && (int64_t)yrt_now_ns() > give_up) waiting = 0;
        if (!waiting && injected < n && SDL_GetKeyboardFocus() == yscr_window(s) &&
            (int64_t)yrt_now_ns() - w0 >= 60000000) {   /* as in part 4 */
            yrt_sleep_until(yrt_now_ns() + 2000000u * (uint64_t)(injected % 4), 0);
            w0 = (int64_t)yrt_now_ns();
            uinput_key(fd, 1);
            w1 = (int64_t)yrt_now_ns();
            uinput_key(fd, 0);
            give_up = w0 + (warm ? 500000000 : 200000000);
            waiting = 1;
            if (warm) injected++;
        }
        clear(s);
        yscr_flip(s);
    }
    return *received == 0 ? -1 : ok;
}

static void part11(void) {
    static yscr_screen scr;
    char line[1024];
    int readable = 0, a = uinput_kbd(&readable), b, got_a = 0, got_b = 0, ok_a, ok_b;
    if (a < 0) { printf("kernel key times: skipped (/dev/uinput: %s)\n", strerror(errno)); return; }
    if (!readable) {
        printf("kernel key times: skipped (the keyboard's node is not readable; the uaccess rule)\n");
        close(a);
        return;
    }
    if (!open_glx(&scr)) { CHECK(0); close(a); return; }
    ok_a = uinput_keys(&scr, a, 10, &got_a);
    b = uinput_kbd(&readable);
    CHECK(b >= 0 && readable);
    ok_b = b < 0 ? 0 : uinput_keys(&scr, b, 10, &got_b);
    yscr_describe(&scr, line, sizeof line);
    yscr_close(&scr);
    ioctl(a, UI_DEV_DESTROY);
    close(a);
    if (b >= 0) { ioctl(b, UI_DEV_DESTROY); close(b); }
    printf("kernel key times: before open %d of %d, plugged in while open %d of %d; %s\n", ok_a, got_a, ok_b, got_b,
           strstr(line, "key_time=") ? strstr(line, "key_time=") : "?");
    printf("kernel key times: %d of %d with stamp 0 from yscr_event_input(); stamp minus the write's start "
           "%lld to %lld ns\n", g_kernel_tier_ok, g_kernel_n, (long long)g_kernel_lo, (long long)g_kernel_hi);
    CHECK(got_a == 10 && ok_a == 10);
    CHECK(got_b == 10 && ok_b == 10);
    CHECK(g_kernel_n == 20 && g_kernel_tier_ok == 20);
    {   /* the entry such a key gets (ysp/input.h v0.7.0), and the bounds */
        yin_sdl_ctx ctx;
        yin_source k, x;
        memset(&ctx, 0, sizeof ctx);
        x = yin_sdl_source(&ctx, YIN_KIND_KEYBOARD);
        ctx.os_stamps = true;
        k = yin_sdl_source(&ctx, YIN_KIND_KEYBOARD);
        CHECK(k.tier == YIN_TIER_UNKNOWN && k.partial && x.tier == YIN_TIER_3);
        /* bounds from five runs; a run's own spread is printed above, and
         * each key is checked inside its write() */
        CHECK(k.lo_ns >= 0 && k.hi_ns > k.lo_ns && x.hi_ns < 0);
        printf("kernel key times: ysp/input.h's entry %lld to %lld ns\n", (long long)k.lo_ns, (long long)k.hi_ns);
    }
}

/* Part 12: a mouse made through uinput, or -1; *readable as uinput_kbd. */
static int uinput_mouse(int* readable) {
    struct uinput_setup us;
    char sys[64] = {0}, path[160];
    int t, e, fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_EVBIT, EV_REL);
    ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
    ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
    ioctl(fd, UI_SET_KEYBIT, BTN_MIDDLE);
    ioctl(fd, UI_SET_RELBIT, REL_X);
    ioctl(fd, UI_SET_RELBIT, REL_Y);
    ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
    memset(&us, 0, sizeof us);
    us.id.bustype = BUS_USB;
    us.id.vendor = 0x1209;
    us.id.product = 0x0002;
    snprintf(us.name, sizeof us.name, "ysp screen_glx_test mouse");
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) { close(fd); return -1; }
    *readable = 0;
    ioctl(fd, UI_GET_SYSNAME(sizeof sys), sys);
    for (t = 0; t < 100 && !*readable; t++) {
        for (e = 0; e < 256 && !*readable; e++) {
            snprintf(path, sizeof path, "/sys/devices/virtual/input/%s/event%d", sys, e);
            if (access(path, F_OK) == 0) {
                snprintf(path, sizeof path, "/dev/input/event%d", e);
                *readable = access(path, R_OK) == 0;
            }
        }
        if (!*readable) yrt_sleep_ns(YRT_MS(10));
    }
    return fd;
}

static void uinput_ev(int fd, int type, int code, int value) {
    struct input_event e;
    memset(&e, 0, sizeof e);
    e.type = (unsigned short)type;
    e.code = (unsigned short)code;
    e.value = value;
    if (write(fd, &e, sizeof e) != (ssize_t)sizeof e) perror("uinput");
}

/* The X input focus to the window (or PointerRoot with win 0). */
static void x_focus(unsigned long win) {
    void* x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL), *p, *dpy;
    void* (*open_display)(const char*) = NULL;
    int (*close_display)(void*) = NULL;
    int (*set_focus)(void*, unsigned long, int, unsigned long) = NULL;
    int (*sync)(void*, int) = NULL;
    if (!x11) return;
    p = dlsym(x11, "XOpenDisplay");   memcpy(&open_display, &p, sizeof p);
    p = dlsym(x11, "XCloseDisplay");  memcpy(&close_display, &p, sizeof p);
    p = dlsym(x11, "XSetInputFocus"); memcpy(&set_focus, &p, sizeof p);
    p = dlsym(x11, "XSync");          memcpy(&sync, &p, sizeof p);
    if (!open_display || !close_display || !set_focus || !sync || !(dpy = open_display(NULL))) return;
    set_focus(dpy, win ? win : 1ul /* PointerRoot */, 2 /* RevertToParent */, 0);
    sync(dpy, 0);
    close_display(dpy);
}

static void part12(void) {
    static yscr_screen scr;
    yscr_desc d;
    SDL_MouseID want = 0;
    int readable = 0, m = uinput_mouse(&readable), i, injected = 0, got = 0, ok_t = 0, ok_id = 0, ok_move = 0;
    int unlisted = 0, phase = 0, stray = 0, n_ids = 0;
    int64_t w0 = 0, w1 = 0, end;
    SDL_MouseID* ids;
    {   /* refused with no window: SDL's mouse ids and the focus gate need one */
        static yscr_screen sim;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_SIM;
        d.raw_mice = true;
        CHECK(!yscr_open(&sim, &d));
        CHECK(strstr(yscr_error(&sim), "raw_mice") != NULL);
    }
    if (m < 0) { printf("raw mice: skipped (/dev/uinput: %s)\n", strerror(errno)); return; }
    if (!readable) {
        printf("raw mice: skipped (the mouse's node is not readable; the uaccess rule's mouse line)\n");
        close(m);
        return;
    }
    yrt_sleep_ns(YRT_MS(1500));   /* Xorg adds the device (and SDL lists it) */
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    d.raw_mice = true;
    if (!yscr_open(&scr, &d)) {
        printf("raw mice: open: %s\n", yscr_error(&scr));
        CHECK(0);
        ioctl(m, UI_DEV_DESTROY);
        close(m);
        return;
    }
    ids = SDL_GetMice(&n_ids);
    for (i = 0; ids && i < n_ids; i++)
        if (SDL_GetMouseNameForID(ids[i]) && !strcmp(SDL_GetMouseNameForID(ids[i]), "ysp screen_glx_test mouse")) want = ids[i];
    SDL_free(ids);
    end = (int64_t)yrt_now_ns() + 15000000000LL;
    while ((int64_t)yrt_now_ns() < end && (phase < 3 || phase == 15)) {
        yscr_frame f;
        SDL_Event ev;
        int64_t t_ev;
        if (yscr_begin(&scr, &f) != YSCR_OK) break;
        while (yscr_poll(&scr, &ev, &t_ev)) {
            yin_event in;
            if (!yscr_event_input(&scr, &ev, &in) || in.kind != YIN_KIND_MOUSE) continue;
            if (in.device != (uint32_t)want && !(in.flags & YIN_UNLISTED)) continue;   /* another mouse */
            if (phase == 2) {
                stray++;
                if (getenv("GLX_TEST_DEBUG"))
                    printf("  stray: sdl type 0x%x (doorbell 0x%x) device %u flags 0x%x type %d control %u\n", (unsigned)ev.type,
                           (unsigned)yscr_input_event_type(), (unsigned)in.device, (unsigned)in.flags, (int)in.type, (unsigned)in.control);
                continue;
            }
            if (in.type == YIN_PRESS && in.control == 1) {
                got++;
                if (in.t >= w0 - 2000 && in.t <= w1 + 2000) ok_t++;
                else printf("  click %d: stamp %+.3f ms from the write\n", got, (double)(in.t - w0) / 1e6);
                if (in.device == (uint32_t)want && want) ok_id++;
                if (in.flags & YIN_UNLISTED) unlisted++;
            } else if (in.type == YIN_SAMPLE && in.control == YIN_AXIS_DELTA && in.x == 3.0f && in.y == -2.0f) {
                ok_move++;
            }
        }
        if (phase == 0 && SDL_GetKeyboardFocus() == yscr_window(&scr)) {
            if (injected < 20) {
                yrt_sleep_until(yrt_now_ns() + 2000000u * (uint64_t)(injected % 4), 0);
                w0 = (int64_t)yrt_now_ns();
                uinput_ev(m, EV_REL, REL_X, 3);
                uinput_ev(m, EV_REL, REL_Y, -2);
                uinput_ev(m, EV_KEY, BTN_LEFT, 1);
                uinput_ev(m, EV_SYN, SYN_REPORT, 0);
                w1 = (int64_t)yrt_now_ns();
                uinput_ev(m, EV_KEY, BTN_LEFT, 0);
                uinput_ev(m, EV_SYN, SYN_REPORT, 0);
                injected++;
            } else if (got >= 20 || (int64_t)yrt_now_ns() > end - 8000000000LL) {
                phase = 1;
                x_focus(0);
            }
        } else if (phase == 1 && SDL_GetKeyboardFocus() == NULL) {
            phase = 15;   /* the next frame's begin() tells the reader */
        } else if (phase == 15) {
            int k;
            for (k = 0; k < 5; k++) {
                uinput_ev(m, EV_KEY, BTN_LEFT, 1);
                uinput_ev(m, EV_SYN, SYN_REPORT, 0);
                uinput_ev(m, EV_KEY, BTN_LEFT, 0);
                uinput_ev(m, EV_SYN, SYN_REPORT, 0);
                yrt_sleep_ns(YRT_MS(10));
            }
            phase = 2;
            end = (int64_t)yrt_now_ns() + 300000000LL;   /* time for strays to arrive */
        }
        clear(&scr);
        yscr_flip(&scr);
    }
    {
        unsigned long win = (unsigned long)SDL_GetNumberProperty(SDL_GetWindowProperties(yscr_window(&scr)),
                                                                SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
        if (win) x_focus(win);
    }
    {   /* v0.18.0: the reader's counts. Each click is two reports (the
         * press with the move, the release); the 5 without the focus are
         * dropped as unfocused */
        char line[1024];
        unsigned rep_n = 0, unf = 0, syn = 0;
        int nodes = 0;
        const char* r;
        yscr_describe(&scr, line, sizeof line);
        r = strstr(line, " raw_mice=");
        if (r) sscanf(r, " raw_mice=%u(nodes %d, unfocused %u, syn_dropped %u)", &rep_n, &nodes, &unf, &syn);
        printf("raw mice: %s\n", r ? r + 1 : "(no raw_mice= in the describe line)");
        CHECK(r != NULL);
        CHECK(rep_n >= 40 && nodes >= 1 && unf >= 10 && syn == 0);
    }
    {   /* v0.22.0: a watch closes the screen on the reader's push, on the
         * reader's thread (unsupported): refused, the screen and the reader
         * stay, then the owner's close stops the reader */
        yscr_input_stats st0, st1;
        int k;
        yscr_get_input_stats(&st0);
        g_watch_closed = 0;
        g_close_in_watch = &scr;
        CHECK(SDL_AddEventWatch(close_watch, (void*)1));
        for (k = 0; k < 100 && !__atomic_load_n(&g_watch_closed, __ATOMIC_SEQ_CST); k++) {
            yscr_frame f;
            SDL_Event ev;
            int64_t t_ev;
            if (k % 10 == 0) {
                uinput_ev(m, EV_REL, REL_X, 1);
                uinput_ev(m, EV_SYN, SYN_REPORT, 0);
            }
            if (yscr_begin(&scr, &f) != YSCR_OK) break;
            while (yscr_poll(&scr, &ev, &t_ev)) { }
            clear(&scr);
            yscr_flip(&scr);
        }
        SDL_RemoveEventWatch(close_watch, (void*)1);
        g_close_in_watch = NULL;
        yscr_get_input_stats(&st1);
        printf("raw mice: a close on the reader's thread: %s, %s, the screen %s, reader users %d; \"%s\"\n",
               g_watch_closed ? "ran" : "did not run", g_watch_off_main ? "off main" : "on main",
               yscr_is_open(&scr) ? "open" : "closed", (int)yscr__lm.users, yscr_error(&scr));
        CHECK(g_watch_closed == 1 && g_watch_off_main == 1);
        CHECK(yscr_is_open(&scr));
        CHECK(yscr__lm.users == 1);
        CHECK(st1.close_refused == st0.close_refused + 1);
        CHECK(strstr(yscr_error(&scr), "close: refused") != NULL);
    }
    yscr_close(&scr);
    CHECK(yscr__lm.users == 0);
    ioctl(m, UI_DEV_DESTROY);
    close(m);
    printf("raw mice: %d clicks injected, %d presses, %d with the kernel's time, %d with SDL's id %u, %d moves, "
           "%d unlisted; %d strays without the focus\n", injected, got, ok_t, ok_id, (unsigned)want, ok_move, unlisted, stray);
    CHECK(want != 0);
    CHECK(injected == 20 && got == 20);
    CHECK(ok_t == 20);
    CHECK(ok_id == 20);
    CHECK(ok_move == 20);
    CHECK(stray == 0);
}

/* Part 0 (v0.18.0), no display: on SIM, yscr_event_input_at() gives an
 * SDL event the caller's time (yscr_event_input() gives 0, no clock map),
 * and a pen's mouse button passes only with desc.keep_synthetic, flagged. */
static void part0(void) {
    static yscr_screen a, b;
    yscr_desc d;
    SDL_Event ev;
    yin_event in;
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_SIM;
    CHECK(yscr_open(&a, &d));
    d.keep_synthetic = true;
    CHECK(yscr_open(&b, &d));
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_PEN_MOTION;
    ev.pmotion.which = 7;
    ev.pmotion.pen_state = SDL_PEN_INPUT_DOWN;
    CHECK(yscr_event_input_at(&a, &ev, 12345, &in) && in.t == 12345 && in.kind == YIN_KIND_PEN &&
          in.code == SDL_PEN_INPUT_DOWN);
    CHECK(yscr_event_input(&a, &ev, &in) && in.t == 0);
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.which = SDL_PEN_MOUSEID;
    ev.button.button = 1;
    ev.button.down = true;
    CHECK(!yscr_event_input_at(&a, &ev, 12345, &in));
    CHECK(!yscr_event_input(&a, &ev, &in));
    CHECK(yscr_event_input_at(&b, &ev, 12345, &in) && in.t == 12345 && (in.flags & YIN_SYNTHETIC) &&
          in.kind == YIN_KIND_MOUSE && in.type == YIN_PRESS);
    CHECK(yscr_event_input(&b, &ev, &in) && (in.flags & YIN_SYNTHETIC));
    yscr_close(&b);
    yscr_close(&a);
}

/* Part 10's child: exit 0 when every check holds. */
static int screen1_child(void) {
    static yscr_screen a, b;
    yscr_desc d;
    seen run;
    yscr_frame f;
    int i, scr_no, fail = 0;
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    d.x_display = ":0.1";
    if (!yscr_open(&a, &d)) { fprintf(stderr, "screen 1 child: %s\n", yscr_error(&a)); return 2; }
    scr_no = (int)SDL_GetNumberProperty(SDL_GetWindowProperties(yscr_window(&a)), SDL_PROP_WINDOW_X11_SCREEN_NUMBER, -1);
    memset(&run, 0, sizeof run);
    yscr_on_flip(&a, on_flip, &run);
    for (i = 0; i < 120; i++) { if (yscr_begin(&a, &f) != YSCR_OK) break; clear(&a); yscr_flip(&a); }
    yscr_wait_flip(&a, NULL);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    d.windowed = true;
    d.x_display = ":0.0";
    fail |= yscr_open(&b, &d) ? 4 : 0;
    fail |= strstr(yscr_error(&b), "one X screen per process") ? 0 : 8;
    if (yscr_is_open(&b)) yscr_close(&b);
    yscr_close(&a);
    printf("screen 1 child: X screen %d, %d records, tier 1 %d; second display %s\n", scr_no, run.n, run.tier1,
           (fail & 12) ? "NOT refused" : "refused");
    fflush(stdout);
    if (scr_no != 1) fail |= 16;
    if (run.n != 120 || run.tier1 != 120) fail |= 32;
    return fail;
}

static void part10(const char* self) {
    void* xc = yscr__x_load() ? yscr__x.connect(":0", NULL) : NULL;
    int screens = 0, status = 0;
    pid_t pid;
    if (xc && yscr__xx_load()) {
        yscr__xcb_screen_it it = yscr__xx.roots(yscr__xx.get_setup(xc));
        for (; it.rem > 0; yscr__xx.screen_next(&it)) screens++;
    }
    if (xc) yscr__x.disconnect(xc);
    if (screens < 2) { printf("x_display: skipped (%d X screen)\n", screens); return; }
    pid = fork();
    if (pid == 0) { prctl(PR_SET_PDEATHSIG, SIGKILL); execl(self, self, "--screen1-child", (char*)NULL); _exit(5); }
    g_kid = pid;
    waitpid(pid, &status, 0);
    g_kid = 0;
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/* Part 14's child, on ":0.1": exit 0 when every check holds. */
static int other_screen_child(void) {
    static yscr_screen a;
    yscr_desc d;
    yscr__xo xo[YSCR__XO_MAX];
    SDL_DisplayID* ids;
    int n = 0, nx, def = -1, i, on1 = 0, fail = 0, tried = 0;
    setenv("DISPLAY", ":0.1", 1);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) { fprintf(stderr, "other screen child: %s\n", SDL_GetError()); return 2; }
    ids = SDL_GetDisplays(&n);
    nx = yscr__xo_list(NULL, xo, &def);
    printf("other screen child: SDL lists %d displays, the RandR walk %d, $DISPLAY's screen %d\n", n, nx, def);
    if (nx != n || def != 1) fail |= 4;
    for (i = 0; i < n && i < nx; i++) {
        SDL_Rect r;
        SDL_GetDisplayBounds(ids[i], &r);
        printf("  %u '%s' at %d,%d %dx%d: X screen %d\n", (unsigned)ids[i], SDL_GetDisplayName(ids[i]), r.x, r.y, r.w,
               r.h, xo[i].screen);
        if (xo[i].screen == 1) on1++;
    }
    for (i = 0; i < n && i < nx && !tried; i++) {
        if (xo[i].screen == 1) continue;
        tried = 1;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.x_display = ":0.1";
        d.display = (uint32_t)ids[i];
        if (yscr_open(&a, &d)) { fail |= 8; yscr_close(&a); }
        else {
            printf("  display %u: %s\n", (unsigned)ids[i], yscr_error(&a));
            if (!strstr(yscr_error(&a), "desc.x_display \":0.0\"")) fail |= 16;
        }
    }
    for (i = 0; i < n && i < nx; i++) {
        /* the bounds of screen 1's display, which a screen 0 display may
         * share: the match on $DISPLAY's screen is taken (v0.23.0 review) */
        yscr_display_info f;
        char err[1024];
        int32_t b[4];
        if (xo[i].screen != 1) continue;
        b[0] = xo[i].x; b[1] = xo[i].y; b[2] = xo[i].w; b[3] = xo[i].h;
        if (yscr_find_display(NULL, b, &f, err, sizeof err) != YSCR_OK || strcmp(f.name, SDL_GetDisplayName(ids[i])) != 0) {
            printf("  bounds of '%s': %s\n", SDL_GetDisplayName(ids[i]), err);
            fail |= 128;
        } else {
            printf("  bounds %d,%d %dx%d from :0.1: '%s'\n", (int)b[0], (int)b[1], (int)b[2], (int)b[3], f.name);
        }
        break;
    }
    if (!on1) printf("  bounds from :0.1: SKIP (X screen 1 has no display SDL lists)\n");
    SDL_free(ids);
    if (!on1) {
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.x_display = ":0.1";
        if (yscr_open(&a, &d)) { fail |= 32; yscr_close(&a); }
        else {
            printf("  display 0: %s\n", yscr_error(&a));
            if (!strstr(yscr_error(&a), "has no display SDL lists")) fail |= 64;
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    fflush(stdout);
    return fail;
}

/* Part 14's second child, on ":0.1" with no primary output on screen 1
 * (RandR's default; the parent clears it and puts it back): SDL then lists
 * screen 0's display first, and its SDL_GetDisplayForWindow() names that
 * display for a fullscreen window on screen 1, since both roots start at
 * 0,0. desc.display 0 must open on screen 1's display and say so. */
static int no_primary_child(void) {
    static yscr_screen a;
    yscr_desc d;
    yscr_display_info di;
    yscr_frame f;
    yscr__xo xo[YSCR__XO_MAX];
    SDL_DisplayID* ids;
    char name1[64] = "";
    int n = 0, nx, def = -1, i, fail = 0;
    setenv("DISPLAY", ":0.1", 1);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) { fprintf(stderr, "no primary child: %s\n", SDL_GetError()); return 2; }
    ids = SDL_GetDisplays(&n);
    nx = yscr__xo_list(NULL, xo, &def);
    for (i = 0; i < n && i < nx; i++)
        if (xo[i].screen == 1 && !name1[0]) snprintf(name1, sizeof name1, "%s", SDL_GetDisplayName(ids[i]));
    printf("no primary child: SDL lists %d displays, the first on X screen %d; screen 1's '%s'\n", n,
           nx > 0 ? xo[0].screen : -1, name1);
    SDL_free(ids);
    if (!name1[0]) printf("  no primary child: SKIP (X screen 1 has no display SDL lists)\n");
    if (!name1[0] || nx != n) { SDL_QuitSubSystem(SDL_INIT_VIDEO); fflush(stdout); return name1[0] ? 4 : 0; }
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    d.x_display = ":0.1";
    if (!yscr_open(&a, &d)) {
        printf("  display 0: %s\n", yscr_error(&a));
        fail |= 8;
    } else {
        for (i = 0; i < 10; i++) { if (yscr_begin(&a, &f) != YSCR_OK) break; yscr_flip(&a); }
        yscr_get_display(&a, &di);
        printf("  display 0 opened on '%s', x_display '%s'\n", di.name, di.x_display);
        if (strcmp(di.name, name1) != 0) fail |= 16;
        if (strcmp(di.x_display, ":0.1") != 0) fail |= 32;   /* the DISPLAY this child set */
        yscr_close(&a);
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    fflush(stdout);
    return fail;
}

/* Part 14's third child: SDL's video up on ":0.1", then $DISPLAY set to
 * ":0.0". A window opened after that is on SDL's server and screen, and
 * the header's connections for it must go there too (SDL's display
 * string, not $DISPLAY): x_display ":0.1". With SDL_VIDEO_DISPLAY_PRIORITY
 * set the walk is not used, so x_display is "" in the list and for the
 * window. Exit 0 when every check holds. */
static int dstr_child(void) {
    static yscr_screen a;
    yscr_desc d;
    yscr_display_info di, list[16];
    yscr_frame f;
    int fail = 0, i, k, n;
    setenv("DISPLAY", ":0.1", 1);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) { fprintf(stderr, "dstr child: %s\n", SDL_GetError()); return 2; }
    setenv("DISPLAY", ":0.0", 1);
    for (k = 0; k < 2; k++) {
        if (k == 1) SDL_SetHint("SDL_VIDEO_DISPLAY_PRIORITY", "ysp-test");
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.windowed = true;
        if (!yscr_open(&a, &d)) {
            printf("  dstr child%s: %s\n", k ? " (priority)" : "", yscr_error(&a));
            fail |= 4 << k;
            continue;
        }
        for (i = 0; i < 5; i++) { if (yscr_begin(&a, &f) != YSCR_OK) break; yscr_flip(&a); }
        yscr_get_display(&a, &di);
        printf("  a window from :0.1 with $DISPLAY :0.0%s: '%s', x_display '%s'\n", k ? ", the priority hint set" : "",
               di.name, di.x_display);
        if (strcmp(di.x_display, k ? "" : ":0.1") != 0) fail |= 16 << k;
        yscr_close(&a);
    }
    n = yscr_displays(list, 16);
    for (i = 0; i < n && i < 16; i++) if (list[i].x_display[0]) fail |= 64;
    printf("  the list with the priority hint set: %d displays, x_display %s\n", n, (fail & 64) ? "SET" : "empty");
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    fflush(stdout);
    return fail;
}

/* Screen 1's primary output, put back at every exit once cleared. */
static char g_prim1[64];
static void restore_prim1(void) {
    char cmd[160];
    if (!g_prim1[0]) return;
    snprintf(cmd, sizeof cmd, "xrandr -d :0.1 --output '%s' --primary", g_prim1);
    if (system(cmd) != 0) fprintf(stderr, "screen_glx_test: could not put back the primary: %s\n", cmd);
    g_prim1[0] = 0;
}

/* Every lit CRTC's ramp on every X screen of ":0", put back after part
 * 14 changes screen 1's primary: "xrandr -d :0.1 --noprimary" set screen
 * 0's ramp to identity here (measured: a calibration's table on
 * DisplayPort-4 was gone after it). */
static struct { uint32_t crtc; uint16_t n; uint16_t r[3][4096]; } g_ramps[8];
static int g_n_ramps;
static void ramps_take(void) {
    void* xc = yscr__x.connect(":0", NULL);
    int s = 0, screens = 0, k, nc;
    g_n_ramps = 0;
    if (!xc) return;
    { yscr__xcb_screen_it it = yscr__xx.roots(yscr__xx.get_setup(xc)); for (; it.rem > 0; yscr__xx.screen_next(&it)) screens++; }
    for (s = 0; s < screens; s++) {
        uint32_t root = yscr__xx_root(xc, s);
        uint8_t* res = root ? yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL) : NULL;
        if (!res) continue;
        nc = yscr__xx.res_current_crtcs_length(res);
        for (k = 0; k < nc; k++) {
            uint32_t c = yscr__xx.res_current_crtcs(res)[k], md = 0;
            uint8_t* ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, c, 0), NULL);
            uint8_t* g;
            uint16_t n = 0;
            if (ci) { memcpy(&md, ci + 20, 4); free(ci); }
            if (!md) continue;
            if (g_n_ramps == 8) {
                fprintf(stderr, "screen_glx_test: more than 8 lit CRTCs: part 14 does not put back CRTC %u's ramp\n",
                        (unsigned)c);
                continue;
            }
            g = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, c), NULL);
            if (g) memcpy(&n, g + 8, 2);
            if (g && n >= 2 && n <= 4096) {
                g_ramps[g_n_ramps].crtc = c;
                g_ramps[g_n_ramps].n = n;
                memcpy(g_ramps[g_n_ramps].r[0], yscr__xx.crtc_gamma_red(g), n * 2u);
                memcpy(g_ramps[g_n_ramps].r[1], yscr__xx.crtc_gamma_green(g), n * 2u);
                memcpy(g_ramps[g_n_ramps].r[2], yscr__xx.crtc_gamma_blue(g), n * 2u);
                g_n_ramps++;
            }
            free(g);
        }
        free(res);
    }
    yscr__x.disconnect(xc);
}
/* The ramps found off and put back; -1 when one stays off. */
static int ramps_put_back(void) {
    void* xc;
    int k, pass, off = 0, bad = 0;
    if (!g_n_ramps) return 0;
    xc = yscr__x.connect(":0", NULL);
    if (!xc) return -1;
    yrt_sleep_ns(YRT_MS(150));   /* a mode set resets a ramp a frame after it returns (screen.h) */
    for (pass = 0; pass < 3; pass++) {
        bad = 0;
        for (k = 0; k < g_n_ramps; k++) {
            uint8_t* g = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, g_ramps[k].crtc), NULL);
            int same = g && !memcmp(yscr__xx.crtc_gamma_red(g), g_ramps[k].r[0], g_ramps[k].n * 2u)
                       && !memcmp(yscr__xx.crtc_gamma_green(g), g_ramps[k].r[1], g_ramps[k].n * 2u)
                       && !memcmp(yscr__xx.crtc_gamma_blue(g), g_ramps[k].r[2], g_ramps[k].n * 2u);
            free(g);
            if (same) continue;
            bad++;
            if (pass < 2) yscr__xg_set(xc, g_ramps[k].crtc, g_ramps[k].n, g_ramps[k].r[0], g_ramps[k].r[1], g_ramps[k].r[2]);
        }
        if (pass == 0) off = bad;
        if (!bad) break;
        yrt_sleep_ns(YRT_MS(50));
    }
    yscr__x.disconnect(xc);
    g_n_ramps = 0;
    return bad ? -1 : off;
}
static void ramps_at_exit(void) { (void)ramps_put_back(); }

static void part14_child(const char* self) {
    void* xc = yscr__x_load() ? yscr__x.connect(":0", NULL) : NULL;
    int screens = 0, status = 0;
    pid_t pid;
    if (xc && yscr__xx_load()) {
        yscr__xcb_screen_it it = yscr__xx.roots(yscr__xx.get_setup(xc));
        for (; it.rem > 0; yscr__xx.screen_next(&it)) screens++;
    }
    if (xc) yscr__x.disconnect(xc);
    if (screens < 2) { printf("other X screen: skipped (%d X screen)\n", screens); return; }
    pid = fork();
    if (pid == 0) { prctl(PR_SET_PDEATHSIG, SIGKILL); execl(self, self, "--other-screen-child", (char*)NULL); _exit(5); }
    g_kid = pid;
    waitpid(pid, &status, 0);
    g_kid = 0;
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    status = 0;
    pid = fork();
    if (pid == 0) { prctl(PR_SET_PDEATHSIG, SIGKILL); execl(self, self, "--dstr-child", (char*)NULL); _exit(5); }
    g_kid = pid;
    waitpid(pid, &status, 0);
    g_kid = 0;
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    {   /* the second child with screen 1's primary cleared, then put back */
        FILE* f = popen("xrandr -d :0.1 --current 2>/dev/null | awk '/ connected primary/{print $1; exit}'", "r");
        char prim[64] = "";
        if (f) { if (!fgets(prim, sizeof prim, f)) prim[0] = 0; pclose(f); }
        prim[strcspn(prim, "\r\n")] = 0;
        if (prim[0]) {
            ramps_take();
            atexit(ramps_at_exit);   /* after restore_prim1: atexit runs in reverse */
            snprintf(g_prim1, sizeof g_prim1, "%s", prim);
            atexit(restore_prim1);
            CHECK(system("xrandr -d :0.1 --noprimary") == 0);
        }
        status = 0;
        pid = fork();
        if (pid == 0) { prctl(PR_SET_PDEATHSIG, SIGKILL); execl(self, self, "--no-primary-child", (char*)NULL); _exit(5); }
        g_kid = pid;
        waitpid(pid, &status, 0);
        g_kid = 0;
        restore_prim1();
        {
            int n = g_n_ramps, r = ramps_put_back();
            printf("  ramps after the primary was put back: %d taken, %d off and put back%s\n", n, r < 0 ? 0 : r,
                   r < 0 ? ", one STILL OFF" : "");
            CHECK(r >= 0);
        }
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
}

/* Part 14 on the open fullscreen screen: the display it is on. */
static void part14(yscr_screen* scr, const char* line) {
    yscr_display_info di, list[16], found;
    char want[256], err[1024];
    int32_t b[4];
    int n = yscr_displays(list, 16), i, primary = -1;
    yscr_get_display(scr, &di);
    for (i = 0; i < n && i < 16; i++) if (list[i].primary) primary = i;
    printf("display: %u '%s' at %d,%d %dx%d%s\n", (unsigned)di.id, di.name, (int)di.x, (int)di.y, (int)di.w, (int)di.h,
           di.primary ? " (primary)" : "");
    CHECK(primary >= 0);
    if (primary < 0) return;
    CHECK(di.id == list[primary].id && di.primary);
    CHECK(!strcmp(di.name, list[primary].name));
    CHECK(di.x == list[primary].x && di.y == list[primary].y && di.w == list[primary].w && di.h == list[primary].h);
    {   /* the X screen it is on: $DISPLAY's, said in the info, the list and describe */
        /* from the test's own $DISPLAY: X's default screen is the one
         * after the ".", 0 with none */
        const char* env = getenv("DISPLAY");
        const char* colon = env ? strrchr(env, ':') : NULL;
        char xd[80] = "";
        int k2;
        if (colon) snprintf(xd, sizeof xd, "%s%s", env, strchr(colon, '.') ? "" : ".0");
        printf("  x_display '%s', in the list '%s', from $DISPLAY '%s'\n", di.x_display, list[primary].x_display, xd);
        CHECK(xd[0] && strcmp(di.x_display, xd) == 0);
        CHECK(strcmp(list[primary].x_display, di.x_display) == 0);
        for (k2 = 0; k2 < n && k2 < 16; k2++) CHECK(strchr(list[k2].x_display, ':') != NULL);   /* the walk is SDL's list here */
    }
    snprintf(want, sizeof want, " sdl_display='%s'(id=%u,%d,%d,%dx%d,x_display=%s) ", di.name, (unsigned)di.id, (int)di.x,
             (int)di.y, (int)di.w, (int)di.h, di.x_display);
    CHECK(strstr(line, want) != NULL);
    CHECK(strstr(line, "window-on-other-display") == NULL);
    {   /* the display of a point (v0.23.0 review): on :0.1, screen 0 has P
         * at 0,0 2560x1440, screen 1 A at 0,0 and B at 1920,0, 1920x1080
         * each. A window on B has its center at 2880,540; SDL gives a
         * fullscreen window its display's origin (P's 0,0), whose center
         * would land in A. */
        static const yscr__xo arr[3] = { { 0, 0, 0, 2560, 1440 }, { 1, 0, 0, 1920, 1080 }, { 1, 1920, 0, 1920, 1080 } };
        static const SDL_DisplayID pids[3] = { 10, 11, 12 };
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 12, 2880, 540) == 12);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 12, 960, 540) == 11);
        CHECK(yscr__xo_pick(arr, pids, 3, 0, 12, 960, 540) == 10);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 12, 4000, 540) == 0);
        /* the edges: a display holds its x and y, not x + w or y + h */
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 1919, 540) == 11);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 1920, 540) == 12);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 3840, 540) == 0);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, -1, 540) == 0);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 960, 0) == 11);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 960, 1079) == 11);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 960, 1080) == 0);
        CHECK(yscr__xo_pick(arr, pids, 3, 1, 0, 960, -1) == 0);
        /* clones: the one asked for */
        {
            static const yscr__xo cl[2] = { { 0, 0, 0, 1920, 1080 }, { 0, 0, 0, 1920, 1080 } };
            CHECK(yscr__xo_pick(cl, pids, 2, 0, 11, 960, 540) == 11);
            CHECK(yscr__xo_pick(cl, pids, 2, 0, 12, 960, 540) == 10);
        }
    }
    {   /* the window's center from the X server, not from SDL: a window
         * moved behind SDL's back (no events pumped) has a new center, and
         * SDL's position is the old one. (SDL gives a fullscreen window its
         * display's origin whatever X says; xfwm4 keeps a managed
         * fullscreen window in place, so a plain window stands in.) */
        typedef yscr__xcb_cookie (*cfg_fn)(void*, uint32_t, uint16_t, const uint32_t*);
        cfg_fn cfg = NULL;
        SDL_Window* tw = SDL_CreateWindow("ysp center test", 400, 300, 0);
        uint32_t xw = tw ? (uint32_t)SDL_GetNumberProperty(SDL_GetWindowProperties(tw), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0) : 0;
        void* xc = yscr__x.connect(NULL, NULL);
        int cx0 = 0, cy0 = 0, cx = 0, cy = 0, sx0 = 0, sy0 = 0, sx = 0, sy = 0, k3;
        if (tw) SDL_SyncWindow(tw);
        {   /* the header's connections go where SDL's went */
            const char* ds = tw ? yscr__glx_dstr(tw) : NULL;
            printf("  SDL's X display for a window: '%s'\n", ds ? ds : "(none)");
            CHECK(ds && getenv("DISPLAY") && strcmp(ds, getenv("DISPLAY")) == 0);
        }
        if (tw && xc && xw && yscr__x_sym(yscr__x.xcb, "xcb_configure_window", &cfg)
            && yscr__glx_window_center(tw, &cx0, &cy0)) {
            const uint32_t to[2] = { 100, 100 };
            SDL_GetWindowPosition(tw, &sx0, &sy0);
            cfg(xc, xw, 1 | 2 /* XCB_CONFIG_WINDOW_X | _Y */, to);
            yscr__x.flush(xc);
            for (k3 = 0; k3 < 100; k3++) {
                if (yscr__glx_window_center(tw, &cx, &cy) && cx != cx0) break;
                yrt_sleep_ns(YRT_MS(10));
            }
            SDL_GetWindowPosition(tw, &sx, &sy);
            printf("  a plain window's center from X %d,%d, after X moved it to 100,100: %d,%d; SDL's position %d,%d "
                   "then %d,%d\n", cx0, cy0, cx, cy, sx0, sy0, sx, sy);
            /* within a frame's border of 100 + 200, 100 + 150 */
            CHECK(cx >= 300 && cx < 364 && cy >= 250 && cy < 314);
            CHECK(sx == sx0 && sy == sy0);   /* the case stands: SDL did not see the move */
        } else {
            printf("  center moved by X: SKIP (no window, X connection or xcb_configure_window)\n");
        }
        if (xc) yscr__x.disconnect(xc);
        if (tw) SDL_DestroyWindow(tw);
    }
    b[0] = di.x; b[1] = di.y; b[2] = di.w; b[3] = di.h;
    {   /* each X screen's displays start at 0,0: bounds alone can name two
         * (this desktop with its second monitor on) */
        int same_b = 0, same_n = 0;
        for (i = 0; i < n && i < 16; i++) {
            if (list[i].x == di.x && list[i].y == di.y && list[i].w == di.w && list[i].h == di.h) same_b++;
            if (!strcmp(list[i].name, di.name)) same_n++;
        }
        printf("  displays %d, with its bounds %d, with its name %d\n", n, same_b, same_n);
        int xs[64], def = 0, here = 0;
        if (same_b > 1 && yscr__xo_screens(list, n, xs, &def))
            for (i = 0; i < n; i++)
                if (xs[i] == def && list[i].x == di.x && list[i].y == di.y && list[i].w == di.w && list[i].h == di.h) here++;
        printf("  of those on $DISPLAY's X screen: %d\n", here);
        /* several with its bounds, one of them on $DISPLAY's screen: that
         * one (v0.23.0 review: the only screen this process opens) */
        if (same_b == 1 || here == 1) CHECK(yscr_find_display(NULL, b, &found, err, sizeof err) == YSCR_OK && found.id == di.id);
        else CHECK(yscr_find_display(NULL, b, &found, err, sizeof err) == YSCR_ERR_ARG && strstr(err, "more than one") != NULL);
        if (same_n == 1) CHECK(yscr_find_display(di.name, NULL, &found, err, sizeof err) == YSCR_OK && found.id == di.id);
    }
    CHECK(yscr_find_display(di.name, b, &found, err, sizeof err) == YSCR_OK && found.id == di.id);
    CHECK(yscr_find_display("no such display", NULL, &found, err, sizeof err) == YSCR_ERR_ARG);
    printf("  a name no display has: %s\n", err);
    snprintf(want, sizeof want, "'%s' at %d,%d %dx%d", di.name, (int)di.x, (int)di.y, (int)di.w, (int)di.h);
    CHECK(strstr(err, want) != NULL);
}

/* Part 8's child: open, report, hang. */
static int panic_child(int fd) {
    static yscr_screen sc;
    yscr_desc d;
    yscr_frame f;
    yscr_mode m[64];
    char line[1024], ok;
    int i, n;
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    d.panic = true;
    n = yscr_modes(0, m, 64);
    for (i = 0; i < n; i++)
        if (m[i].w == 1920 && m[i].h == 1080 && m[i].period_ns > 16683000 && m[i].period_ns < 16684500) { d.mode = m[i]; break; }
    if (!yscr_open(&sc, &d)) { fprintf(stderr, "panic child: %s\n", yscr_error(&sc)); return 3; }
    for (i = 0; i < 30; i++) { if (yscr_begin(&sc, &f) != YSCR_OK) break; clear(&sc); yscr_flip(&sc); }
    yscr_describe(&sc, line, sizeof line);
    /* the mode switch put the ramp back to identity, so os_gamma is
     * identity here; the mode snapshot holds the parent's ramp */
    ok = (char)(strstr(line, "panic=armed") ? 'y' : 'n');
    if (write(fd, &ok, 1) != 1) return 4;
    printf("panic child: %s\n", strstr(line, "os_gamma="));
    fflush(stdout);
    for (;;) yrt_sleep_ns(YRT_S(1));   /* hung: no more begin() */
}

/* The ramp and mode of X screen 0's first active CRTC. */
static int crtc0(void* xc, uint32_t* crtc, uint32_t* mode, uint16_t* n) {
    uint32_t root = yscr__xx_root(xc, 0);
    uint8_t* res = root ? yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL) : NULL;
    int k, nc, found = 0;
    if (!res) return 0;
    nc = yscr__xx.res_current_crtcs_length(res);
    for (k = 0; k < nc && !found; k++) {
        uint32_t c = yscr__xx.res_current_crtcs(res)[k], md = 0;
        uint8_t* ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, c, 0), NULL);
        if (ci) { memcpy(&md, ci + 20, 4); free(ci); }
        if (md) {
            uint8_t* g = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, c), NULL);
            if (g) { memcpy(n, g + 8, 2); free(g); }
            *crtc = c; *mode = md; found = 1;
        }
    }
    free(res);
    return found;
}

/* The CRTC as it was, to put back after a part whatever happened in it, so
 * a failed run (a mutant's) does not leave the next run in another mode,
 * and the user's ramp (a calibration's table, not identity) is put back
 * as it was. */
typedef struct crtc_cfg {
    uint32_t crtc, mode;
    int16_t x, y;
    uint16_t rot, n_out, n_ramp;
    uint32_t out[4];
    uint16_t ramp[3][4096];
} crtc_cfg;

static void cfg_take(void* xc, uint32_t crtc, crtc_cfg* c) {
    uint8_t* ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, crtc, 0), NULL);
    uint8_t* g = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, crtc), NULL);
    int j, no;
    memset(c, 0, sizeof *c);
    c->crtc = crtc;
    if (g) {
        uint16_t gn = 0;
        memcpy(&gn, g + 8, 2);
        if (gn >= 2 && gn <= 4096) {
            c->n_ramp = gn;
            memcpy(c->ramp[0], yscr__xx.crtc_gamma_red(g), gn * 2u);
            memcpy(c->ramp[1], yscr__xx.crtc_gamma_green(g), gn * 2u);
            memcpy(c->ramp[2], yscr__xx.crtc_gamma_blue(g), gn * 2u);
        }
        free(g);
    }
    if (!ci) return;
    memcpy(&c->x, ci + 12, 2); memcpy(&c->y, ci + 14, 2); memcpy(&c->mode, ci + 20, 4); memcpy(&c->rot, ci + 24, 2);
    no = yscr__xx.crtc_info_outputs_length(ci);
    if (no > 4) no = 4;
    for (j = 0; j < no; j++) c->out[j] = yscr__xx.crtc_info_outputs(ci)[j];
    c->n_out = (uint16_t)no;
    free(ci);
}

static void cfg_put_back(void* xc, const crtc_cfg* c, const uint16_t* id, uint16_t n) {
    uint32_t root = yscr__xx_root(xc, 0), cts = 0, mode = 0;
    uint8_t* res = root ? yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL) : NULL;
    uint8_t* ci;
    if (res) { memcpy(&cts, res + 12, 4); free(res); }
    ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, c->crtc, cts), NULL);
    if (ci) { memcpy(&mode, ci + 20, 4); free(ci); }
    if (mode != c->mode && c->mode) {
        free(yscr__xx.set_crtc_config_reply(xc, yscr__xx.set_crtc_config(xc, c->crtc, 0, cts, c->x, c->y, c->mode, c->rot,
                                                                          c->n_out, c->out), NULL));
        yrt_sleep_ns(YRT_MS(150));
    }
    if (n && c->n_ramp == n) yscr__xg_set(xc, c->crtc, n, c->ramp[0], c->ramp[1], c->ramp[2]);
    else if (n && id) yscr__xg_set(xc, c->crtc, n, id, id, id);
}

/* Parts 8 and 9's CRTC while they change it, put back by exit() too (the
 * guard's SIGTERM ends the test through exit()). */
static crtc_cfg g_live;
static volatile int g_live_on;
static void live_put_back(void) {
    void* xc;
    if (!g_live_on) return;
    g_live_on = 0;
    xc = yscr__x.connect(NULL, NULL);
    if (!xc) return;
    cfg_put_back(xc, &g_live, NULL, g_live.n_ramp);   /* the mode; the ramp taken, not identity, when it was read */
    yscr__x.disconnect(xc);
}
static void live_take(void* xc, uint32_t crtc) {
    static int registered;
    cfg_take(xc, crtc, &g_live);
    g_live_on = 1;
    if (!registered) { registered = 1; atexit(live_put_back); }
}

static int ramp_is(void* xc, uint32_t crtc, const uint16_t* want, uint16_t n) {
    uint8_t* g = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, crtc), NULL);
    int same = 0;
    if (g) {
        same = !memcmp(yscr__xx.crtc_gamma_red(g), want, n * 2u) && !memcmp(yscr__xx.crtc_gamma_green(g), want, n * 2u) &&
               !memcmp(yscr__xx.crtc_gamma_blue(g), want, n * 2u);
        free(g);
    }
    return same;
}

static void part8_run(const char* self, void* xc, void* dpy, void* (*open_display)(const char*), int (*flush)(void*),
                      int (*fake_key)(void*, unsigned int, int, unsigned long), unsigned char (*kc_of)(void*, unsigned long),
                      uint32_t crtc, uint32_t mode, uint16_t n, const uint16_t* dim);

static void part8(const char* self) {
    static uint16_t dim[4096], id[4096];
    void *xc, *x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL), *xtst = dlopen("libXtst.so.6", RTLD_NOW), *p, *dpy;
    void* (*open_display)(const char*) = NULL;
    int (*flush)(void*) = NULL, (*fake_key)(void*, unsigned int, int, unsigned long) = NULL;
    unsigned char (*kc_of)(void*, unsigned long) = NULL;
    uint32_t crtc = 0, mode = 0;
    uint16_t n = 0;
    int i;
    if (!yscr__xx_load() || !x11 || !xtst) { printf("panic: skipped (%s)\n", yscr__xx.why); return; }
    p = dlsym(x11, "XOpenDisplay"); memcpy(&open_display, &p, sizeof p);
    p = dlsym(x11, "XFlush"); memcpy(&flush, &p, sizeof p);
    p = dlsym(x11, "XKeysymToKeycode"); memcpy(&kc_of, &p, sizeof p);
    p = dlsym(xtst, "XTestFakeKeyEvent"); memcpy(&fake_key, &p, sizeof p);
    xc = yscr__x.connect(NULL, NULL);
    dpy = open_display ? open_display(NULL) : NULL;
    if (!xc || !dpy || !fake_key || !kc_of || !crtc0(xc, &crtc, &mode, &n) || n < 2 || n > 4096) {
        printf("panic: skipped (no X connection, XTEST or CRTC)\n");
        return;
    }
    for (i = 0; i < n; i++) { id[i] = (uint16_t)((uint64_t)i * 65535u / (n - 1u)); dim[i] = (uint16_t)(id[i] * 9u / 10u); }
    live_take(xc, crtc);
    part8_run(self, xc, dpy, open_display, flush, fake_key, kc_of, crtc, mode, n, dim);
    cfg_put_back(xc, &g_live, id, n);
    g_live_on = 0;
    yscr__x.disconnect(xc);
}

static void part8_run(const char* self, void* xc, void* dpy, void* (*open_display)(const char*), int (*flush)(void*),
                      int (*fake_key)(void*, unsigned int, int, unsigned long), unsigned char (*kc_of)(void*, unsigned long),
                      uint32_t crtc, uint32_t mode, uint16_t n, const uint16_t* dim) {
    uint32_t mode_after = 0;
    uint16_t n2 = 0;
    int fds[2], status = 0, i, code = -1;
    pid_t pid;
    char ok = 0;
    int64_t t3 = 0, t_end = 0;
    (void)open_display;
    yscr__xg_set(xc, crtc, n, dim, dim, dim);
    CHECK(pipe(fds) == 0);
    pid = fork();
    if (pid == 0) {
        char fdarg[16];
        snprintf(fdarg, sizeof fdarg, "%d", fds[1]);
        prctl(PR_SET_PDEATHSIG, SIGKILL);   /* the test killed: no child left on the display */
        execl(self, self, "--panic-child", fdarg, (char*)NULL);
        _exit(5);
    }
    g_kid = pid;
    close(fds[1]);
    CHECK(read(fds[0], &ok, 1) == 1 && ok == 'y');
    if (ok == 'y') {
        unsigned int shift = kc_of(dpy, 0xffe1u), esc = kc_of(dpy, 0xff1bu);
        fake_key(dpy, shift, 1, 0);
        for (i = 0; i < 3; i++) {
            fake_key(dpy, esc, 1, 0);
            fake_key(dpy, esc, 0, 0);
            flush(dpy);
            t3 = (int64_t)yrt_now_ns();
            yrt_sleep_ns(YRT_MS(150));
        }
        fake_key(dpy, shift, 0, 0);
        flush(dpy);
    }
    for (i = 0; i < 500 && waitpid(pid, &status, WNOHANG) == 0; i++) yrt_sleep_ns(YRT_MS(10));
    t_end = (int64_t)yrt_now_ns();
    if (i == 500) { kill(pid, SIGKILL); waitpid(pid, &status, 0); }
    g_kid = 0;
    code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    yrt_sleep_ns(YRT_MS(500));   /* a mode set settles */
    crtc0(xc, &crtc, &mode_after, &n2);
    printf("panic: child exit %d, %.0f ms after the third press; ramp %s; mode %s\n", code, (double)(t_end - t3) / 1e6,
           ramp_is(xc, crtc, dim, n) ? "the parent's" : "NOT the parent's", mode_after == mode ? "as before" : "CHANGED");
    CHECK(code == YSCR_PANIC_EXIT_CODE);
    CHECK(ramp_is(xc, crtc, dim, n));
    CHECK(mode_after == mode);
}

static void part9(void) {
    static uint16_t dim[4096], id[4096];
    static yscr_screen sc;
    void* xc;
    uint32_t crtc = 0, mode = 0, mode_after = 0;
    uint16_t n = 0, n2 = 0;
    int i, pass;
    char line[1024];
    if (!yscr__xx_load() || !(xc = yscr__x.connect(NULL, NULL)) || !crtc0(xc, &crtc, &mode, &n) || n < 2 || n > 4096) {
        printf("close: skipped\n");
        return;
    }
    for (i = 0; i < n; i++) { id[i] = (uint16_t)((uint64_t)i * 65535u / (n - 1u)); dim[i] = (uint16_t)(id[i] * 9u / 10u); }
    live_take(xc, crtc);
    for (pass = 0; pass < 2; pass++) {
        yscr_desc d;
        yscr_frame f;
        yscr_mode m[64];
        int k, nm = yscr_modes(0, m, 64), switched = 0;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        if (pass == 1)
            for (k = 0; k < nm; k++)
                if (m[k].w == 1920 && m[k].h == 1080 && m[k].period_ns > 16683000 && m[k].period_ns < 16684500) {
                    d.mode = m[k];
                    switched = 1;
                    break;
                }
        if (pass == 1 && !switched) { printf("close: no 59.94 Hz mode, pass 2 skipped\n"); break; }
        yscr__xg_set(xc, crtc, n, dim, dim, dim);
        memset(&sc, 0, sizeof sc);
        CHECK(yscr_open(&sc, &d));
        if (!yscr_is_open(&sc)) continue;
        for (k = 0; k < 30; k++) { if (yscr_begin(&sc, &f) != YSCR_OK) break; clear(&sc); yscr_flip(&sc); }
        yscr_describe(&sc, line, sizeof line);
        yscr_close(&sc);
        yrt_sleep_ns(YRT_MS(300));
        crtc0(xc, &crtc, &mode_after, &n2);
        printf("close %s: %s; after close ramp %s, mode %s\n", pass ? "after a mode switch" : "in the desktop mode",
               strstr(line, "os_gamma=") ? strstr(line, "os_gamma=") : "?", ramp_is(xc, crtc, dim, n) ? "the user's" : "NOT the user's",
               mode_after == mode ? "as before" : "CHANGED");
        if (pass == 0) CHECK(strstr(line, "os_gamma=set") != NULL);
        CHECK(ramp_is(xc, crtc, dim, n));
        CHECK(mode_after == mode);
    }
    cfg_put_back(xc, &g_live, id, n);
    g_live_on = 0;
    yscr__x.disconnect(xc);
}

/* The guard. The test runs in a child in its own process group, and
 * this process, which starts no thread, waits for it with SIGINT, SIGTERM
 * and SIGHUP blocked. A signal here goes on to the child as SIGTERM, which
 * one thread of the child takes and exits on, so screen.h's atexit()
 * handler puts back the mode and the exact ramps (4096 entries; xrandr's
 * --gamma below makes a curve, not a calibration's table) and the test's
 * puts back screen 1's primary; the group is killed if it is not gone 3 s
 * later. Then, and when the child dies by a signal of its own, this
 * process compares each X screen's outputs with what xrandr read at the
 * start and puts back what differs: the mode and rate, the gamma, the
 * primary. A handler on every thread cannot do this: SDL's threads take
 * signals too, and two exit() calls at once split the atexit() handlers. */
typedef struct { char d[64], out[64], mode[32], rate[16], gamma[48]; int primary; } guard_out;
static guard_out g_gout[16];
static int g_n_gout;

/* Each connected output of X screen d ("host:N.k"): its mode, rate, gamma, primary. */
static int guard_read(const char* d, guard_out* o, int cap) {
    char cmd[160], row[512], name[64] = "";
    int n = 0, k;
    FILE* f;
    snprintf(cmd, sizeof cmd, "xrandr -d '%s' --current 2>/dev/null", d);
    f = popen(cmd, "r");
    if (!f) return 0;
    while (fgets(row, sizeof row, f)) {
        char a[64], b[64];
        if (row[0] != ' ' && sscanf(row, "%63s %63s", a, b) == 2) {
            name[0] = 0;
            if (strcmp(b, "connected") == 0 && n < cap) {
                memset(&o[n], 0, sizeof o[n]);
                snprintf(o[n].d, sizeof o[n].d, "%s", d);
                snprintf(o[n].out, sizeof o[n].out, "%s", a);
                o[n].primary = strstr(row, " connected primary ") != NULL;
                snprintf(name, sizeof name, "%s", a);
                n++;
            }
        } else if (name[0] && row[0] == ' ' && strchr(row, '*')) {
            /* "   1920x1080     60.00*+  59.94": the mode and the rate marked current */
            char* tok = strtok(row, " \t\n");
            if (tok) snprintf(o[n - 1].mode, sizeof o[n - 1].mode, "%s", tok);
            while ((tok = strtok(NULL, " \t\n")) != NULL)
                if (strchr(tok, '*')) { snprintf(o[n - 1].rate, sizeof o[n - 1].rate, "%.*s", (int)strcspn(tok, "*+"), tok); break; }
        }
    }
    pclose(f);
    snprintf(cmd, sizeof cmd, "xrandr -d '%s' --current --verbose 2>/dev/null", d);
    f = popen(cmd, "r");
    k = -1;
    while (f && fgets(row, sizeof row, f)) {
        char a[64], b[64], g[48];
        if (row[0] != ' ' && row[0] != '\t' && sscanf(row, "%63s %63s", a, b) == 2) {
            int j;
            k = -1;
            for (j = 0; j < n; j++) if (!strcmp(o[j].out, a)) k = j;
        } else if (k >= 0 && sscanf(row, " Gamma: %47s", g) == 1) {
            snprintf(o[k].gamma, sizeof o[k].gamma, "%s", g);
        }
    }
    if (f) pclose(f);
    return n;
}

static void guard_snapshot(void) {
    const char* dsp = getenv("DISPLAY");
    const char* colon = dsp ? strrchr(dsp, ':') : NULL;
    char d[96], cmd[160];
    int len, k;
    if (!colon) return;
    len = (int)(colon - dsp) + (int)strcspn(colon, ".");   /* "host:N" of "host:N.k" */
    for (k = 0; k < 4 && g_n_gout < 16; k++) {
        snprintf(d, sizeof d, "%.*s.%d", len, dsp, k);
        snprintf(cmd, sizeof cmd, "xrandr -d '%s' --current > /dev/null 2>&1", d);
        if (system(cmd) != 0) break;   /* no X screen k */
        g_n_gout += guard_read(d, g_gout + g_n_gout, 16 - g_n_gout);
    }
}

static void guard_restore(void) {
    guard_out now[16];
    char cmd[400];
    int k, j, n = 0, done = 0, pass;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    /* the modes and the primary first: a mode set, and xrandr's
     * --primary, reset ramps (measured; see ramps_take()), so the gamma
     * comes after them */
    for (pass = 0; pass < 2; pass++) {
        if (pass == 1) usleep(200000);
        for (k = 0; k < g_n_gout; k++) {
            if (k == 0 || strcmp(g_gout[k].d, g_gout[k - 1].d) != 0) n = guard_read(g_gout[k].d, now, 16);
            for (j = 0; j < n; j++) {
                if (strcmp(now[j].out, g_gout[k].out) != 0) continue;
                if (pass == 0 && (strcmp(now[j].mode, g_gout[k].mode) || strcmp(now[j].rate, g_gout[k].rate))) {
                    snprintf(cmd, sizeof cmd, "xrandr -d '%.63s' --output '%.63s' --mode '%.31s' --rate '%.15s'",
                             g_gout[k].d, g_gout[k].out, g_gout[k].mode, g_gout[k].rate);
                    (void)!system(cmd);
                    done++;
                }
                if (pass == 0 && g_gout[k].primary && !now[j].primary) {
                    snprintf(cmd, sizeof cmd, "xrandr -d '%.63s' --output '%.63s' --primary", g_gout[k].d, g_gout[k].out);
                    (void)!system(cmd);
                    done++;
                }
                if (pass == 1 && g_gout[k].gamma[0] && strcmp(now[j].gamma, g_gout[k].gamma)) {
                    snprintf(cmd, sizeof cmd, "xrandr -d '%.63s' --output '%.63s' --gamma '%.47s'", g_gout[k].d,
                             g_gout[k].out, g_gout[k].gamma);
                    (void)!system(cmd);
                    done++;
                }
            }
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    fprintf(stderr, "screen_glx_test: the guard checked %d outputs and put back %d settings in %.0f ms\n", g_n_gout, done,
            (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6);
}

#define GUARD_NAME "screen_glx_test"
/* The child's end: INT, TERM and HUP stay blocked in every thread the
 * test starts, and this thread alone takes them and calls exit(), so the
 * headers' atexit() handlers run once, on one thread. */
static sigset_t g_term_set;
static void* guard_child_watch(void* arg) {
    int sig = 0, k;
    (void)arg;
    while (sigwait(&g_term_set, &sig) != 0) {}
    fprintf(stderr, "%s: signal %d: exit() so the headers put back what they changed\n", GUARD_NAME, sig);
    /* the child (its group took the TERM too) puts its mode and ramps
     * back first; this process's exit() would kill it (PDEATHSIG) */
    for (k = 0; k < 200 && g_kid > 0 && kill(g_kid, 0) == 0; k++) usleep(10000);
    exit(128 + sig);
    return NULL;
}
static void guard_watch_start(void) {
    pthread_t t;
    sigemptyset(&g_term_set);
    sigaddset(&g_term_set, SIGINT);
    sigaddset(&g_term_set, SIGTERM);
    sigaddset(&g_term_set, SIGHUP);
    pthread_sigmask(SIG_BLOCK, &g_term_set, NULL);
    if (pthread_create(&t, NULL, guard_child_watch, NULL) == 0) pthread_detach(t);
}

/* Waits for the child; the first INT, TERM or HUP is sent on as TERM, and
 * the child's group is killed GUARD_GRACE_S later, or at a second signal.
 * Ctrl-Z (TSTP) stops the child's group and then this process; CONT goes
 * on to the group. The signal that stopped the test, 0 for none. */
#define GUARD_GRACE_S 3
static int guard_wait(pid_t pid, const sigset_t* set, int* st) {
    struct timespec dl = { 0, 0 };
    int got = 0, armed = 0, sig = 0;
    for (;;) {
        if (armed) {
            struct timespec now, left;
            clock_gettime(CLOCK_MONOTONIC, &now);
            left.tv_sec = dl.tv_sec - now.tv_sec;
            left.tv_nsec = dl.tv_nsec - now.tv_nsec;
            if (left.tv_nsec < 0) { left.tv_sec--; left.tv_nsec += 1000000000L; }
            if (left.tv_sec < 0) {
                fprintf(stderr, "%s: the test did not exit in %d s: killed\n", GUARD_NAME, GUARD_GRACE_S);
                kill(-pid, SIGKILL);
                armed = 0;
                continue;
            }
            sig = sigtimedwait(set, NULL, &left);
            if (sig < 0) continue;
        } else if (sigwait(set, &sig) != 0) {
            continue;
        }
        if (sig == SIGCHLD) {
            if (waitpid(pid, st, WNOHANG) == pid) return got;
        } else if (sig == SIGTSTP) {
            kill(-pid, SIGSTOP);
            raise(SIGSTOP);
        } else if (sig == SIGCONT) {
            kill(-pid, SIGCONT);
        } else if (!got) {
            got = sig;
            kill(-pid, SIGTERM);
            kill(-pid, SIGCONT);   /* a stopped test takes the TERM only when it runs */
            clock_gettime(CLOCK_MONOTONIC, &dl);
            dl.tv_sec += GUARD_GRACE_S;
            armed = 1;
        } else {
            kill(-pid, SIGKILL);
            armed = 0;
        }
    }
}

/* 0 in the child, which runs the test; in this process, the exit status
 * to return. */
static int guard(int* is_child) {
    sigset_t set, old;
    pid_t pid, parent = getpid();
    int st = 0, got = 0, k;
    *is_child = 0;
    /* SIG_IGN, inherited, would reap the child unseen, and the wait below
     * would never end; system() and pclose() fail under it too */
    signal(SIGCHLD, SIG_DFL);
    guard_snapshot();
    if (!g_n_gout) { *is_child = 1; return 0; }
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGHUP);
    sigaddset(&set, SIGCHLD);
    sigaddset(&set, SIGTSTP);
    sigaddset(&set, SIGCONT);
    sigprocmask(SIG_BLOCK, &set, &old);
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0) { sigprocmask(SIG_SETMASK, &old, NULL); *is_child = 1; return 0; }
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);   /* this process killed: the test stops too */
        if (getppid() != parent) _exit(1);
        sigprocmask(SIG_SETMASK, &old, NULL);
        guard_watch_start();
        *is_child = 1;
        return 0;
    }
    setpgid(pid, pid);
    got = guard_wait(pid, &set, &st);
    /* what is left of the group: the test's own children (the other-screen children) */
    kill(-pid, SIGKILL);
    for (k = 0; k < 200 && kill(-pid, 0) == 0; k++) usleep(10000);
    /* after the child's atexit() too: a handler may not have run, or not
     * to the end */
    if (got || WIFSIGNALED(st)) guard_restore();
    if (got) return 128 + got;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

#if YSCR_VERSION_MINOR > 24 || (YSCR_VERSION_MINOR == 24 && YSCR_VERSION_PATCH >= 2)
/* Part 15. The stall is 300 ms: past the probe's end (4 periods and
 * 100 ms) and past an acquire's (4 periods after the target). */
static void part15(void) {
    static yscr_screen sc;
    yscr_desc d;
    yscr_frame fr;
    yscr_record r;
    int i, hit, rc;
    if (!yscr__x_load() || !yscr__x.SwapBuffersMsc || !yscr__x.poll_special || !yscr__x.poll_event) { CHECK(0); return; }
    g_real_swap = yscr__x.SwapBuffersMsc;
    yscr__x.SwapBuffersMsc = stall_swap;
    g_real_poll_special = yscr__x.poll_special;
    yscr__x.poll_special = stall_poll_special;
    g_real_poll_event = yscr__x.poll_event;
    yscr__x.poll_event = stall_poll_event;
    g_stall_ns = YRT_MS(300);
    memset(&d, 0, sizeof d);
    d.backend = YSCR_BACKEND_GLX_OML;
    d.windowed = true;
    d.window_w = 320;
    d.window_h = 200;
    memset(&sc, 0, sizeof sc);
    g_stall_hits = 0;
    g_stall_on_swap = 1;
    rc = yscr_open(&sc, &d);
    hit = g_stall_hits;
    g_stall_on_swap = 0;
    g_stall_next = 0;
    g_after_stall = 0;
    printf("stall at the clock: open %s (%s), stall %d, then %s\n", rc ? "ok" : "refused", rc ? "" : yscr_error(&sc), hit,
           g_first_after == 2 ? "the late read" : g_first_after == 1 ? "a pump" : "no Present call");
    CHECK(rc);
    CHECK(hit == 1);
    CHECK(g_first_after == 2);
    if (yscr_is_open(&sc)) {
        int flags = -1;
        for (i = 0; i < 10; i++) {
            CHECK(yscr_begin(&sc, &fr) == YSCR_OK);
            clear(&sc);
            CHECK(yscr_flip(&sc) == YSCR_OK);
        }
        CHECK(yscr_wait_flip(&sc, NULL) == YSCR_OK);
        CHECK(yscr_begin(&sc, &fr) == YSCR_OK);
        clear(&sc);
        /* 3 vblanks on, so the acquire's first look finds no event */
        CHECK(yscr_flip_at(&sc, fr.onset + 3 * fr.period, NULL) == YSCR_OK);
        g_stall_hits = 0;
        g_stall_on_look = 1;
        CHECK(yscr_wait_flip(&sc, &r) == YSCR_OK);
        hit = g_stall_hits;
        g_stall_on_look = 0;
        g_stall_next = 0;
        g_after_stall = 0;
        flags = r.flags;
        printf("  a frame 3 vblanks on: record %lld, flags 0x%x, stall %d, then %s\n", (long long)r.index, (unsigned)flags,
               hit, g_first_after == 2 ? "the late read" : g_first_after == 1 ? "a pump" : "no Present call");
        CHECK(hit == 1);
        CHECK(g_first_after == 2);
        CHECK(r.index == fr.index);
        CHECK(!(flags & (YSCR_FLIP_OCCLUDED | YSCR_FLIP_ESTIMATED)));
        yscr_close(&sc);
    }
    yscr__x.SwapBuffersMsc = g_real_swap;
    yscr__x.poll_special = g_real_poll_special;
    yscr__x.poll_event = g_real_poll_event;
}
#endif

int main(int argc, char** argv) {
    static yscr_screen scr;
    yscr_frame f;
    seen run1, run2;
    char line[1024];
    int i;
    const char* dsp = getenv("DISPLAY");
    /* the children that run this program again end through exit() at the
     * guard's TERM too, so their headers put back what they changed */
    if (argc >= 2 && !strncmp(argv[1], "--", 2)) guard_watch_start();
    if (argc == 3 && !strcmp(argv[1], "--panic-child")) return panic_child(atoi(argv[2]));
    if (argc == 2 && !strcmp(argv[1], "--screen1-child")) return screen1_child();
    if (argc == 2 && !strcmp(argv[1], "--other-screen-child")) return other_screen_child();
    if (argc == 2 && !strcmp(argv[1], "--no-primary-child")) return no_primary_child();
    if (argc == 2 && !strcmp(argv[1], "--dstr-child")) return dstr_child();
    if (dsp && dsp[0]) {
        int is_child = 0, rc = guard(&is_child);
        if (!is_child) return rc;
    }
    g_main_thread = pthread_self();
    part0();
    if (!dsp || !dsp[0]) {
        printf("screen_glx_test: SKIP (no DISPLAY)%s\n", g_failures ? "; part 0 FAILED" : "");
        return g_failures ? 1 : 0;
    }
    if (!open_glx(&scr)) {
        const char* req = getenv("YSCR_GLX_TEST_REQUIRE");
        if (req && req[0] == '1') {
            fprintf(stderr, "screen_glx_test: FAIL line %d: open: %s\n", __LINE__, yscr_error(&scr));
            return 1;
        }
        printf("screen_glx_test: SKIP (%s)\n", yscr_error(&scr));
        return 0;
    }

    memset(&run1, 0, sizeof run1);
    yscr_on_flip(&scr, on_flip, &run1);
    for (i = 0; i < 120; i++) {
        CHECK(yscr_begin(&scr, &f) == YSCR_OK);
        clear(&scr);
        CHECK(yscr_flip(&scr) == YSCR_OK);
    }
    CHECK(yscr_wait_flip(&scr, NULL) == YSCR_OK);

    memset(&run2, 0, sizeof run2);
    yscr_on_flip(&scr, on_flip, &run2);
    for (i = 0; i < 120; i++) {
        CHECK(yscr_begin(&scr, &f) == YSCR_OK);
        clear(&scr);
        CHECK(yscr_flip_at(&scr, f.onset + (int64_t)(i % 4) * f.period, NULL) == YSCR_OK);
    }
    CHECK(yscr_wait_flip(&scr, NULL) == YSCR_OK);
    yscr_on_flip(&scr, NULL, NULL);
    {
        int got = 0, ok = xtest_keys(&scr, &got);
        if (ok < 0) printf("keys: skipped (no libXtst, or the window never had the focus)\n");
        else {
            printf("keys: 20 injected, %d received, %d with the X server's time, %d tier 3 from yscr_event_input()\n",
                   got, ok, g_xtest_tier3);
            CHECK(got == 20);
            CHECK(g_xtest_tier3 == 20);
            /* one key of 20 was late in 2 of 10 runs (7.3 ms, the one
             * printed): the server handled the XTEST request late */
            CHECK(ok >= 19);
        }
    }
    {
        int got = 0, st0 = 0, w0 = 0, ok;
        int64_t lo, hi, sum;
        ok = xtest_buttons(&scr, &got, &lo, &hi, &sum, &st0, &w0);
        if (ok < 0) printf("buttons: skipped (no libXtst, or the window never had the focus)\n");
        else {
            printf("buttons: 20 injected, %d received, %d not before the injection, %d with which 0, %d with the "
                   "adapter's tier for it; SDL's stamp minus the injection %.3f / %.3f / %.3f ms (min / mean / max)\n",
                   got, ok, w0, st0, (double)lo / 1e6, got ? (double)sum / got / 1e6 : 0.0, (double)hi / 1e6);
            CHECK(got == 20);
            CHECK(ok == 20);
            CHECK(st0 == 20);
        }
    }
    yscr_describe(&scr, line, sizeof line);
    printf("%s\n", line);
    part14(&scr, line);
    yscr_close(&scr);

    printf("run 1: %d records, observed %d, on plan %d, independent %d, tier 1 %d, on the clock %d\n",
           run1.n, run1.observed, run1.on_plan, run1.independent, run1.tier1, run1.on_clock);
    printf("run 2 (held 0 to 3): %d records, observed %d, on plan %d, early %d\n",
           run2.n, run2.observed, run2.on_plan, run2.early);
    CHECK(run1.n == 120);
    CHECK(run1.observed == run1.n);
    CHECK(run1.on_plan == run1.n);
    CHECK(run1.independent == run1.n);
    CHECK(run1.tier1 == run1.n);
    CHECK(run1.on_clock == run1.n);
    CHECK(run2.n == 120);
    CHECK(run2.observed == run2.n);
    CHECK(run2.on_plan == run2.n);
    CHECK(run2.early == 0);
    CHECK(strstr(line, " vrr_prop=0") != NULL);

    {   /* part 6: a window */
        yscr_desc d;
        seen run3;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.windowed = true;
        memset(&scr, 0, sizeof scr);
        CHECK(yscr_open(&scr, &d));
        if (yscr_is_open(&scr)) {
            memset(&run3, 0, sizeof run3);
            yscr_on_flip(&scr, on_flip, &run3);
            for (i = 0; i < 60; i++) {
                CHECK(yscr_begin(&scr, &f) == YSCR_OK);
                clear(&scr);
                CHECK(yscr_flip(&scr) == YSCR_OK);
            }
            CHECK(yscr_wait_flip(&scr, NULL) == YSCR_OK);
            yscr_describe(&scr, line, sizeof line);
            yscr_close(&scr);
            printf("run 3 (window): %d records, on plan %d, tier 1 %d; %s\n", run3.n, run3.on_plan, run3.tier1,
                   strstr(line, " depth=1") ? "depth 1" : "depth not 1");
            CHECK(run3.n == 60);
            CHECK(run3.on_plan == 60);
            CHECK(strstr(line, " depth=1") != NULL);
            CHECK(strstr(line, " path=composed") != NULL);
        }
    }

    {   /* part 7: override-redirect fullscreen */
        yscr_desc d;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.x11_override_redirect = true;
        memset(&scr, 0, sizeof scr);
        CHECK(yscr_open(&scr, &d));
        if (yscr_is_open(&scr)) {
            int got = 0, ok = xtest_keys(&scr, &got);
            yscr_describe(&scr, line, sizeof line);
            yscr_close(&scr);
            printf("override-redirect: %s, keys %d received, %d with the X server's time\n",
                   strstr(line, " window=override-redirect") ? "yes" : "no", got, ok < 0 ? 0 : ok);
            CHECK(strstr(line, " window=override-redirect") != NULL);
            CHECK(strstr(line, " path=independent") != NULL);
            CHECK(ok >= 19);   /* as part 4 */
        }
    }

#if YSCR_VERSION_MINOR > 24 || (YSCR_VERSION_MINOR == 24 && YSCR_VERSION_PATCH >= 2)
    part15();
#endif
    part8(argv[0]);
    part9();
    part10(argv[0]);
    part14_child(argv[0]);
    part11();
    part12();

    /* Mesa reads vblank_mode when a display's driver screen is made, and
     * open() makes its own display connection. */
    setenv("vblank_mode", "0", 1);
    {
        pthread_t th;
        yscr_input_stats st0, st1;
        yin_event e;
        /* the open's SDL is the only one, so its close quits SDL's events */
        CHECK(SDL_WasInit(SDL_INIT_EVENTS) == 0);
        g_hold = 1;
        CHECK(pthread_create(&th, NULL, pusher, NULL) == 0);
        yrt_sleep_ns(YRT_MS(5));
        memset(&scr, 0, sizeof scr);
        CHECK(!open_glx(&scr));
        CHECK(strstr(yscr_error(&scr), "swap interval") != NULL);
        if (yscr_is_open(&scr)) yscr_close(&scr);
        yrt_sleep_ns(YRT_MS(5));
        __atomic_store_n(&g_push_stop, 1, __ATOMIC_SEQ_CST);
        pthread_join(th, NULL);
        yscr_get_input_stats(&st0);
        memset(&e, 0, sizeof e);
        e.kind = YIN_KIND_BOX;
        CHECK(yscr_push_input(&e) == YSCR_ERR_CLOSED);
        yscr_get_input_stats(&st1);
        printf("failed open with a pusher: %d pushes in, %d refused closed, one held %s, SDL %s under it\n",
               g_push_ok, g_push_closed, g_held ? "yes" : "no", g_down_inside ? "quit" : "did not quit");
        CHECK(g_held == 1);
        CHECK(g_down_inside == 0);
        CHECK(g_push_ok >= 1);
        CHECK(g_push_closed >= 2);
        CHECK(st1.stored == st0.stored);
    }
    unsetenv("vblank_mode");

    {   /* part 13: a close from inside a push (an event watch): refused,
         * the screen stays */
        static yscr_screen sc;
        yscr_desc d;
        yscr_input_stats st0, st;
        yin_event e;
        int64_t t0, took;
        int k, frames = 0;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.windowed = true;
        d.window_w = 320;
        d.window_h = 200;
        memset(&sc, 0, sizeof sc);
        yscr_get_input_stats(&st0);
        CHECK(yscr_open(&sc, &d));
        if (yscr_is_open(&sc)) {
            CHECK(SDL_AddEventWatch(close_watch, NULL));
            g_watch_closed = 0;
            g_close_in_watch = &sc;
            memset(&e, 0, sizeof e);
            e.kind = YIN_KIND_BOX;
            t0 = (int64_t)yrt_now_ns();
            CHECK(yscr_push_input(&e) == YSCR_OK);
            took = (int64_t)yrt_now_ns() - t0;
            SDL_RemoveEventWatch(close_watch, NULL);
            yscr_get_input_stats(&st);
            for (k = 0; k < 5; k++) {
                yscr_frame fr;
                SDL_Event ev;
                int64_t t_ev;
                if (yscr_begin(&sc, &fr) != YSCR_OK) break;
                while (yscr_poll(&sc, &ev, &t_ev)) { }
                clear(&sc);
                if (yscr_flip(&sc) == YSCR_OK) frames++;
            }
            printf("close from inside a push: refused in %.3f ms, the screen %s, %d of 5 frames after, "
                   "close_refused %u; \"%s\"\n", (double)took / 1e6, yscr_is_open(&sc) ? "open" : "closed", frames,
                   st.close_refused - st0.close_refused, yscr_error(&sc));
            CHECK(g_watch_closed == 1);
            CHECK(yscr_is_open(&sc));
            CHECK(frames == 5);
            CHECK(st.close_refused == st0.close_refused + 1);
            CHECK(strstr(yscr_error(&sc), "close: refused") != NULL);
            yscr_close(&sc);
            yscr_get_input_stats(&st);
            printf("  the owner's close: the screen %s, SDL's video %s, sdl_kept %u\n",
                   yscr_is_open(&sc) ? "open" : "closed", SDL_WasInit(SDL_INIT_VIDEO) ? "up" : "down", st.sdl_kept);
            CHECK(!yscr_is_open(&sc));
            CHECK(SDL_WasInit(SDL_INIT_VIDEO) == 0);
            CHECK(st.sdl_kept == st0.sdl_kept);
            CHECK(yscr_push_input(&e) == YSCR_ERR_CLOSED);
        }
    }

    {   /* part 13, then: a push held 1.5 s inside while the owner closes.
         * Last: SDL stays up to the process's end after it */
        static yscr_screen sc;
        yscr_desc d;
        yscr_input_stats st0, st;
        pthread_t th;
        int64_t t0, took;
        memset(&d, 0, sizeof d);
        d.backend = YSCR_BACKEND_GLX_OML;
        d.windowed = true;
        d.window_w = 320;
        d.window_h = 200;
        memset(&sc, 0, sizeof sc);
        yscr_get_input_stats(&st0);
        CHECK(yscr_open(&sc, &d));
        if (yscr_is_open(&sc)) {
            yin_event e;
            /* first a refused close (its message must stay ahead of the
             * kept SDL's) */
            memset(&e, 0, sizeof e);
            e.kind = YIN_KIND_BOX;
            CHECK(SDL_AddEventWatch(close_watch, NULL));
            g_watch_closed = 0;
            g_close_in_watch = &sc;
            CHECK(yscr_push_input(&e) == YSCR_OK);
            SDL_RemoveEventWatch(close_watch, NULL);
            CHECK(g_watch_closed == 1 && yscr_is_open(&sc));
            g_held = 0;
            g_hold_long = 1;
            CHECK(pthread_create(&th, NULL, push_once, NULL) == 0);
            t0 = (int64_t)yrt_now_ns();
            while (__atomic_load_n(&g_held, __ATOMIC_SEQ_CST) == 0 && (int64_t)yrt_now_ns() - t0 < YRT_S(3))
                yrt_sleep_ns(YRT_MS(1));
            CHECK(g_held == 1);   /* the push got in */
            t0 = (int64_t)yrt_now_ns();
            yscr_close(&sc);
            took = (int64_t)yrt_now_ns() - t0;
            pthread_join(th, NULL);
            yscr_get_input_stats(&st);
            printf("a push held inside: the close took %.1f ms, sdl_kept %u, SDL's events %s; \"%s\"\n",
                   (double)took / 1e6, st.sdl_kept - st0.sdl_kept, SDL_WasInit(SDL_INIT_EVENTS) ? "up" : "down",
                   yscr_error(&sc));
            CHECK(took >= YRT_MS(1000) && took < YRT_MS(1500));
            CHECK(st.sdl_kept == st0.sdl_kept + 1);
            CHECK(SDL_WasInit(SDL_INIT_EVENTS) != 0);
            CHECK(strstr(yscr_error(&sc), "close: refused") != NULL);
            CHECK(strstr(yscr_error(&sc), "after 1 s") != NULL);
        } else CHECK(0);
        if (SDL_WasInit(SDL_INIT_EVENTS)) {   /* SDL kept: its queue at the next two opens */
            Uint32 type = SDL_RegisterEvents(1);
            int n_seen[2] = { 0, 0 }, k, round;
            CHECK(type != 0);
            for (round = 0; round < 2; round++) {
                SDL_Event mark;
                memset(&mark, 0, sizeof mark);
                mark.type = type;
                CHECK(SDL_PushEvent(&mark));
                memset(&sc, 0, sizeof sc);
                CHECK(yscr_open(&sc, &d));
                if (!yscr_is_open(&sc)) break;
                for (k = 0; k < 10; k++) {
                    yscr_frame fr;
                    SDL_Event ev;
                    int64_t t_ev;
                    if (yscr_begin(&sc, &fr) != YSCR_OK) break;
                    while (yscr_poll(&sc, &ev, &t_ev)) if (ev.type == type) n_seen[round]++;
                    clear(&sc);
                    yscr_flip(&sc);
                }
                t0 = (int64_t)yrt_now_ns();
                yscr_close(&sc);
                took = (int64_t)yrt_now_ns() - t0;
                printf("after the kept SDL, session %d: an event pushed before its open seen %d times; the close "
                       "took %.1f ms\n", round + 1, n_seen[round], (double)took / 1e6);
                CHECK(took < YRT_MS(500));
            }
            CHECK(n_seen[0] == 0);   /* flushed: the last session's */
            CHECK(n_seen[1] == 1);   /* the flush is once */
        }
    }

    if (g_failures) return 1;
    printf("screen_glx_test: all checks passed\n");
    return 0;
}
