/* ysp/screen.h - v0.24.2 - public domain single-header display library
 *
 *   The window, the GL ES 3.0 context, the display mode and the swap path
 *   of a stimulus display, with flip at a time: each frame learns the
 *   predicted onset of the flip it draws for, presents for a target time
 *   on the ysp/rt.h clock, and gets a record of the vblank it was shown on,
 *   the residual, the drops, the composition path and where the frame's
 *   time went. Also: display and mode lists, the mode whose refresh is a
 *   multiple of a video's rate, a photodiode patch, input timestamps on
 *   the ysp/rt.h clock, and several displays.
 *
 *   REQUIRES ysp/rt.h beside it (the clock, the waits, the event ring, the
 *   instrumentation macros), ysp/input.h (the input event, v0.4.0), and
 *   SDL3 (3.2 or later) to link. On Windows it
 *   also needs ANGLE's libEGL.dll and libGLESv2.dll at run time; nothing
 *   ANGLE or Khronos is needed to compile. Under Emscripten, SDL3's port
 *   and ASYNCIFY or JSPI (BACKENDS, WEB). Copy ysp/screen.h and ysp/rt.h.
 *
 *   Written in the single-header style of the stb / sokol libraries. C99 is
 *   the floor: it builds as C99, C11 and C++17, and in the C dialect MSVC
 *   compiles by default.
 *
 *   ---------------------------------------------------------------------
 *   USAGE
 *   ---------------------------------------------------------------------
 *   Do this:
 *
 *       #define YSP_SCREEN_IMPLEMENTATION
 *
 *   in *one* C or C++ file before including this header to create the
 *   implementation. Every other file just includes the header normally.
 *   ysp/rt.h's implementation comes with it, once, as with the other ysp
 *   headers. Link SDL3.
 *
 *   A trial of ysp/timeline.h on the display (examples/screen/hello.c runs
 *   it):
 *
 *       #define YSP_SCREEN_IMPLEMENTATION
 *       #include "ysp/screen.h"
 *
 *       static yscr_screen scr;                 // zeroed
 *       yscr_desc d = { 0 };                    // fullscreen, primary display
 *       d.ring = &ring;
 *       if (!yscr_open(&scr, &d)) die(yscr_error(&scr));
 *       yscr_frame f;
 *       int rc;
 *       while ((rc = yscr_begin(&scr, &f)) == YSCR_OK) {   // Shift+Esc ends it
 *           if (f.index == 0) ytl_anchor(&tl, TRIAL, f.onset, 0);
 *           ytl_frame tf = { f.onset, f.period, f.index };
 *           int n = ytl_evaluate(&tl, &tf, fired, 8);
 *           draw(ytl_values(&tl), n);
 *           if (yscr_flip(&scr) < 0) die(yscr_error(&scr));   // at f.onset
 *       }
 *       if (rc < 0) die(yscr_error(&scr));      // else YSCR_QUIT: an abort
 *       yscr_close(&scr);
 *
 *   The timeline evaluates at f.onset, the predicted onset of the flip the
 *   frame draws for, so what a frame shows is a function of when it
 *   appears. The measured record of each flip arrives one frame later, in
 *   f.last and in the ring. Every call that fails writes yscr_error()
 *   before it returns its code. In C99 and C++20 a compound literal does
 *   the desc in one line: yscr_open(&scr, &(yscr_desc){ .ring = &ring }).
 *
 *   Psychtoolbox and PsychoPy, for comparison:
 *
 *       vbl = Screen('Flip', win);                % PTB
 *       for i = 1:n
 *           Screen('FillRect', win, contrast(i) * 255, rect);
 *           [vbl, onset, ~, missed] = Screen('Flip', win, vbl + 0.5 * ifi);
 *       end
 *
 *       for frame in range(n):                    # PsychoPy
 *           grating.contrast = contrast[frame]
 *           grating.draw()
 *           win.flip()
 *
 *   Both draw frame i for "the next flip" and leave the caller to work out
 *   when that is. PTB's Flip blocks until the vblank and returns its time;
 *   yscr_wait_flip() does the same here, at the cost of one frame of
 *   pipelining.
 *
 *   SDL calls on the window go through yscr_window_call(), because on
 *   Windows a thread of the header's own owns the window (WINDOW THREAD):
 *
 *       static void title(void* t) { SDL_SetWindowTitle(yscr_window(&scr), (const char*)t); }
 *       static char text[] = "block 2";
 *       yscr_window_call(&scr, title, text);
 *
 *   Present at a later time, and mark the phases of a frame:
 *
 *       yscr_begin(&scr, &f);
 *       ytl_evaluate(...);
 *       yscr_mark(&scr, YSCR_PHASE_EVALUATE);
 *       upload_textures();
 *       yscr_mark(&scr, YSCR_PHASE_UPLOAD);
 *       draw(...);
 *       yscr_flip_at(&scr, f.onset + 3 * f.period, NULL);   // 3 frames later
 *
 *   ---------------------------------------------------------------------
 *   MODEL
 *   ---------------------------------------------------------------------
 *   TIME
 *     Every time is an int64_t count of nanoseconds on the ysp/rt.h clock
 *     (yrt_now_ns()), the unit ysp/timeline.h takes. A backend that
 *     stamps on another clock converts at the boundary: DXGI's vblank times
 *     are QueryPerformanceCounter values, the counter yrt_now_ns() reads,
 *     and yrt_ticks_to_ns() converts them with no correlation. X11's
 *     Present UST is CLOCK_MONOTONIC in microseconds, the clock
 *     yrt_now_ns() reads on Linux: times 1000, no correlation.
 *
 *   THE GRID
 *     A fixed-refresh display flips on a grid of vblanks. The header keeps
 *     the newest vblank the OS reported (time and count) and the period:
 *     the mode's rational period at first, then the period fitted from the
 *     OS's vblank times over at least 64 vblanks. The describe line shows
 *     the fitted refresh and its difference from the mode's (this laptop's
 *     panel: 60.0008 Hz). A flip's vblank is the grid's nearest to the
 *     OS's time, not the OS's count: on this laptop's DXGI_FLIP, while
 *     frames were held, the count lost about 1 vblank in 25, and 15% of
 *     the times were up to half a period off the vblanks, which the
 *     scanout (D3DKMTGetScanLine) showed steady on the grid; each frame
 *     flipped on the vblank nearest its time. An OS time more than 1% of a
 *     period off the grid sets YSCR_FLIP_GRID_UNSTABLE on its record, the
 *     record's onset is then the grid's vblank time, and the grid does not
 *     move to it: a grid moved there woke the next hold before the real
 *     vblank, and that frame was shown a vblank early (v0.4.2 and before).
 *     The grid moves to a new phase when 16 off-grid times in a row agree
 *     on it, as a changed display timing gives (DXGI's off-grid times
 *     agreed on at most 5 in a row). When 48 of the last 64 times are off
 *     the grid, the vblanks themselves move, or no grid fits: then the
 *     grid follows each time and takes the OS's count, as before v0.4.3,
 *     until 16 of 64 or fewer are off it (DXGI's held frames: at most 34
 *     of 64).
 *     After a gap (v0.10.1): when no OS time came for 0.5 s (the host
 *     waited between trials), the first begin() reads DWM's vblank time
 *     (DwmGetCompositionTimingInfo) and anchors the grid there, as an OS
 *     time, when it is within 1% of a period plus 100 ppm of the gap of
 *     the grid's vblank (at most a quarter period). Why: the OS's vblank
 *     times wander by tens of us over seconds, so a period fitted over the
 *     first seconds of a run was 1 to 41 ppm off, and across a gap of 10
 *     to 60 s the grid ended 0.2 to 2 ms off the vblanks; the next 17
 *     records were GRID_UNSTABLE with onsets that late. DWM's time sat
 *     within 4 us of the flip statistics' and is never older than a
 *     period (measured; docs/screen.md, "The grid after a gap"). The
 *     primary display only, at the screen's refresh: elsewhere the grid
 *     extrapolates as before. The describe line says
 *     gap_anchors=N(max move, refused M).
 *
 *   DEPTH
 *     The depth is the number of vblanks from a present call to the flip
 *     that shows it: 1 on an overlay or independent-flip path, 2 when the
 *     compositor copies the frame (measured, docs/screen.md). It comes
 *     from the path, never from misses (decided 2026-10-09: a depth that
 *     rises after misses adds a vblank of latency in the middle of a
 *     task):
 *       - open(), DXGI_FLIP: measured. Black frames until three flips in
 *         a row agree, at least 6 and at most 40, because a window that
 *         has just gone fullscreen is composed for a few frames.
 *       - open(), COMPOSITION: the path's. A present there waits for its
 *         target, so an on-time flip shows only that the depth was enough.
 *       - a path change (YSCR_EV_PATH): the new path's, at once. That is
 *         the depth open() measured on that path, else 1 for independent
 *         flip and a DXGI overlay, 2 for composed and for COMPOSITION's
 *         overlay frames (they come with the compositor's statistics and
 *         showed on the vblank after next). An unknown path keeps it.
 *       - a miss: none. It is a drop, flagged and counted; its tier is as
 *         before.
 *     desc.depth = N (1 to 8) pins it: no measurement, no path following.
 *     On a path that needs more, every flip shows a vblank late (each
 *     record dropped 1, and f.onset a period early); on a path that needs
 *     less, every frame waits the extra vblanks and shows on time (on
 *     DXGI_FLIP the hold wakes at the path's depth, not the pin). A loop
 *     whose GPU work per frame is close to a period can pin 2.
 *     desc.depth_learn (opt-in, not with a pin) is v0.4.3's rule: on
 *     DXGI_FLIP three flips in a row at a new depth change it, and one
 *     flip after a path change; on COMPOSITION three misses in a row
 *     raise it, and it falls only on evidence: per path, the slack of each
 *     flip (the planned vblank's time minus the return of the present
 *     call), on time and missed, must show on 4 flips in a row that one
 *     depth less would have been on time 8 times as often as a miss with
 *     that slack or more; a miss within 4 flips of a lowering clears that
 *     path's on-time counts. Measured (docs/screen.md, "Depth from the
 *     path"): with steady GPU work near a period it dropped 1 to 6 frames
 *     in 600 where the default dropped 3 to 57; after each short run of
 *     misses it moved the depth twice, and the frames after showed early
 *     (DXGI_FLIP) or a vblank apart (COMPOSITION).
 *     Every change writes a YSCR_EV_DEPTH ring record (old, new, reason,
 *     path, frame), and the describe line reads depth=2(path,3 changes).
 *     When the depth falls (composed to overlay), a flip planned at the
 *     old depth can show a vblank early (EARLY). The next frame is planned
 *     a vblank after the early one's plan, never on it, so the early frame
 *     stays on the screen two vblanks; f.onset and f.vblank always rise
 *     from one frame to the next. When the depth rises, a flip planned at
 *     the old depth is shown late (a drop), and the next frame's f.vblank
 *     is 2 on: begin() runs before that drop's record completes.
 *     When open() gets no OS time (a window covered at open, or
 *     COMPOSITION's first statistics late), the grid is a guess and onsets
 *     are tier 3; the first OS time replaces the guess.
 *
 *   SETTLE
 *     The start of a run is not settled when open's depth is measured:
 *     a window moves from the composed path to an overlay plane after
 *     0.5 to 0.7 s (1.7 to 1.9 s under decode load), a window covered at
 *     open gets off-grid times for seconds, and the first flips can be
 *     early, late or without a statistic (docs/screen.md, "Settling at
 *     open"). So open() presents black frames after the depth until all
 *     of these hold at once, like Psychtoolbox's sync tests:
 *       - an OS vblank time (no guessed grid);
 *       - desc.settle_flips (default 6) flips in a row, each with an OS
 *         statistic, on the grid, not early, not late, tier 1 (2 in a
 *         window), on one path and one depth;
 *       - the last 20 vblank intervals: SD at most 50 us and mean within
 *         10 us of the mode's period (120 opens in front: at most 13.5
 *         and 6.7 us; settled, about 1 us);
 *       - the minimum time from the open() call: 2.5 s in a window, none
 *         fullscreen (desc.settle_min_ns; < 0 removes it).
 *     The cap (desc.settle_max_ns) is 3 s fullscreen and 4 s in a window,
 *     from the open() call. At the cap, desc.settle decides: STRICT makes
 *     open() fail with an error that names the condition, WARN opens and
 *     reports it, AUTO (the default) is STRICT fullscreen and WARN in a
 *     window, OFF skips settling. The environment variable YSP_SETTLE
 *     (off, warn or strict) overrides desc.settle, so a developer can turn
 *     it off without a rebuild; any other value fails open(). The SIM
 *     backend and a presenter without OS vblank times skip it. An abort
 *     during settling ends it; the first begin() reports the abort.
 *     Every outcome is recorded, overrides and skips too: the describe
 *     line says settle=0.66s(24 flips), settle=FAILED(grid,flip41,2/6-
 *     clean,warn), settle=SKIPPED(env YSP_SETTLE=off) or ABORTED; a
 *     failure adds WARNING=not-settled; the ring gets one YSCR_EV_SETTLE
 *     record; yscr_settle_check() gives the numbers and a message.
 *     Settle frames are not records: they reach neither f.done nor the
 *     ring's flip records, and the first frame after open() is frame 0.
 *     A statistic for a present that already completed (COMPOSITION in a
 *     window repeated each flip as an overlay frame) changes no path.
 *     open() returns holding a free back buffer, so GL work before the
 *     first begin() (ygfx_prime) draws into a buffer no present holds.
 *
 *   FOREGROUND
 *     Windows gives the foreground (the keyboard) only to a program that
 *     the foreground program started or that had the last input. A
 *     program started by a scheduler, a remote shell, a test runner or
 *     any process in the background does not get it: measured, the OS
 *     refused 20 of 21 such opens, open() settled anyway, the window
 *     showed under the other program's window and the taskbar in the
 *     z-order, and the keys went to the other program (docs/screen.md,
 *     "The foreground"). desc.foreground decides what open() does:
 *       AUTO   (0, default) FORCE fullscreen, HONOR in a window.
 *       HONOR  ask once; take what the OS gives.
 *       FORCE  ask once; if the OS refuses, raise again with SDL's
 *              SDL_HINT_FORCE_RAISEWINDOW (it attaches to the foreground
 *              thread's input), then put the hint back as it was.
 *     The describe line says foreground=granted, forced or refused
 *     (refused adds WARNING=not-foreground), and so do YSCR_EV_SETTLE's
 *     u.u32[8] and yscr_settle_info.foreground (YSCR_FG_*). Measured, a
 *     forced raise left the program that had the foreground without it
 *     after close (9 of 9); so close() gives it back to that window when
 *     the raise was forced and the screen still has the foreground. A
 *     refused foreground does not fail open(); settling decides that.
 *     Other platforms and a screen without a window report n/a.
 *     The next screen of the process (v0.10.2): a close() while the
 *     screen has the foreground keeps the right for the process
 *     (AllowSetForegroundWindow), so the next open() gets the foreground
 *     as this one did. With the window thread each run of screens has a
 *     new thread, and Windows had refused the raise of every screen after
 *     the first one in a window (docs/screen.md, "The next screen's
 *     raise").
 *
 *   CONTEXT HOOK (v0.5.2)
 *     open() settles for 0.5 to 0.8 s fullscreen and 2.5 s in a window.
 *     desc.on_context lets other work use that time: open() calls it
 *     once, when the GL context exists (current on the calling thread),
 *     before the warm-up's first present. Give it work that runs on other
 *     threads, such as ysp/gfx.h's ygfx_open_start() (ANGLE compiles the
 *     programs on its own threads while open() settles), and let open()
 *     go on; finish the work after open() returns (ygfx_open()). Do not
 *     present, call begin() or close the screen in the hook. Work that
 *     holds the thread delays the warm-up and settling: open() adds the
 *     hook's time to the cap, so a slow hook cannot fail settling, but
 *     the minimum (2.5 s in a window) stays from the open() call. After
 *     the hook, open() binds the default framebuffer, so its black frames
 *     clear the back buffer whatever the hook bound. Every open that gets
 *     a context calls it, also SIM and settle OFF; an open refused before
 *     that does not. If open() fails after the hook, the context is gone:
 *     ygfx_close() then frees the gfx and deletes nothing. The describe
 *     line adds the hook's time to the settle token
 *     (settle=0.78s(25 flips,hook=0.015s)); yscr_settle_info.hook_ns
 *     has it. Measured on the Iris Xe, 160 opens (docs/screen.md,
 *     "Compiles during settling"): settling took the same time and the
 *     same presents with ysp/gfx.h's compiles running, and every open
 *     settled; the hook before the warm-up gave the compiles 0.2 s more
 *     than one after it.
 *
 *   PREDICTION
 *     yscr_begin() predicts the first vblank a present made now can
 *     reach: the vblank at or before now plus a margin (an eighth of a
 *     period, at most 1 ms), plus the depth, and never one at or before
 *     the last flip. f.onset is that vblank's time plus desc.onset_offset_ns.
 *
 *   FLIP AT A TIME
 *     yscr_flip_at(t) snaps t to a vblank with ysp/timeline.h's rule: the
 *     first vblank at or after t - lead x period (lead x period truncated to
 *     whole ns). The default lead is 0.5, the nearest vblank, because a
 *     predicted onset carries noise: with "at or after", a t one
 *     microsecond past a vblank goes a whole frame late. A flip and a
 *     timeline event at the same time land on the same frame.
 *     YSCR_LEAD_NONE is never early: the first vblank at or after t.
 *     When the snapped vblank is before the first one the present can
 *     still make, the flip goes to that one and its record has
 *     YSCR_FLIP_LATE_TARGET: the caller was late. When it is later, the
 *     header sleeps on the ysp_rt clock until just after vblank
 *     (planned - depth), and presents then; DXGI shows a frame at the first
 *     vblank it can, so this is what puts it on the planned one. The same
 *     wait applies when the call comes within the margin before a vblank,
 *     which the plan already put the flip after. (DXGI's
 *     own SyncInterval was measured as the other way to hold a frame and
 *     put 795 of 1800 held frames early; see docs/screen.md.)
 *
 *   THE RECORD (yscr_record)
 *     index     the frame number
 *     target    t as given to flip_at
 *     planned   the vblank time the flip was planned for, + offset
 *     onset     the time of the vblank it was shown on, + offset: the OS's
 *               vblank timestamp on DXGI, or the grid's vblank nearest
 *               it when it is off the grid (GRID_UNSTABLE), not a
 *               photon. The photodiode
 *               test (tests/loopback/) measures the difference, which goes
 *               in desc.onset_offset_ns.
 *     residual  onset - target
 *     dropped   vblanks between planned and shown: the system's lateness,
 *               not the caller's (that is LATE_TARGET)
 *     path      YSCR_PATH_COMPOSED, _OVERLAY or _INDEPENDENT on Windows,
 *               _BROWSER in a browser
 *     tier      how far the onset can be trusted (TIERS)
 *     flags     PENDING (not shown yet), ESTIMATED (no OS time for this
 *               present; onset is the planned vblank), LATE_TARGET,
 *               OCCLUDED (no statistic came: the window was covered),
 *               GRID_UNSTABLE (the OS's time was off the vblank grid;
 *               onset is the grid's vblank nearest it), EARLY (shown
 *               before the planned vblank), SKIPPED and CANCELED (never
 *               shown: a later present took the vblank; onset 0, residual
 *               0), ONSET_PLANNED (the onset is the vblank the system
 *               planned the frame for, not one it observed), BELOW_TIER
 *               (tier worse than desc.min_tier)
 *     phase_ns  where the frame's time went, below
 *     A record completes when the OS reports its flip, normally in the next
 *     begin(). DXGI reports only the newest flip, so the header reads the
 *     statistics again before a present and once per vblank while it holds
 *     a frame; a flip that is never reported still gets a record, flagged
 *     ESTIMATED. yscr_wait_flip() waits for all of them.
 *     f.last is the newest completed record. f.done and f.n_done list
 *     every record completed since the begin() before, in completion
 *     order (the ring's), whether it completed in begin(), in flip_at()
 *     while a frame was held, or in wait_flip(); the last one is f.last.
 *     The list is valid until the next begin(), and holds at most
 *     YSCR_MAX_DONE (16; f.done_lost counts any that did not fit). A
 *     record completed in close() reaches the ring and on_flip only.
 *
 *   PHASES
 *     phase_ns[YSCR_PHASE_EVALUATE, _SCRIPT, _DRAW, _UPLOAD, _EXTENSION]
 *     is the time charged by yscr_mark(); the time not marked before
 *     flip_at() goes to _DRAW. _EXTENSION (v0.20) is a renderer
 *     extension's work on the frame thread (its render and its wait for
 *     the renderer's fence), apart from the host's own script and draw. _SWAP is begin()'s wait for a slot plus the present call,
 *     not flip_at()'s planned wait for a later vblank. _GPU is
 *     YSCR_PHASE_UNKNOWN in v0.1: a GL_EXT_disjoint_timer_query per frame
 *     was built and measured, and it tracked the GPU work but cost about
 *     250 us of CPU per frame through ANGLE, so it was taken out
 *     (docs/screen.md). A frame that was late shows which phase took
 *     the time, with no tool attached.
 *
 *   THE RING
 *     With desc.ring set, each completed record is one yrt_event:
 *       source  YRT_SRC_SCREEN        kind  YSCR_EV_FLIP
 *       t_ns    onset                   aux   desc.display_index
 *       u.i64[0]  target
 *       u.u16[4]  dropped, at most 65535
 *       u.u16[5]  path in bits 0..2, flags in bits 3..12, tier in bits
 *                 13..15: YSCR_EV_PATH_OF(), _FLAGS_OF(), _TIER_OF()
 *       u.u32[3..8]  phase_ns[0..5]; not _EXTENSION (6): the payload
 *                 is full. The record (f.done, on_flip) has it
 *       u.u32[9]  the frame index, low 32 bits (ytl_event.frame)
 *     Residual is t_ns - u.i64[0]. A flip never shown carries its planned
 *     vblank in t_ns, because the ring reads 0 as "now". Also
 *     YSCR_EV_PATH when the path
 *     changes (u.u16[0] old, u.u16[1] new) and YSCR_EV_MODE at open
 *     (u.i32[0..5] w, h, refresh_num, refresh_den, backend, and how AUTO
 *     chose it: YSCR_AUTO_*). Records arrive in completion order, which is
 *     not always frame order. YSCR_EV_DEPTH at open and at each change of
 *     depth (DEPTH). YSCR_EV_TEXT_INPUT, YSCR_EV_DEVICE, YSCR_EV_RAW_MICE
 *     and YSCR_EV_INPUT_LOST: INPUT. YSCR_EV_UNSYNCED: SYNC GUARD.
 *     YSCR_EV_VISIBILITY: a page hidden or shown (BACKENDS, WEB).
 *     YSCR_EV_SUBFRAMES (v0.21) at each yscr_set_subframes(): u.i64[0]
 *     the layout's period_ns, [1] latency_ns, [2] the screen's period in
 *     ns, u.i32[6] the difference in ppm, u.u16[14] n (0: none), u.u16[15]
 *     the generation's low 8 bits, with 0x100 set over 200 ppm.
 *
 *   SUB-FRAMES
 *     (v0.21; docs/dpx.md). A device that shows each input frame as n
 *     sub-frames, such as the PROPixx in QUAD4X (480 Hz) and QUAD12X
 *     (1440 Hz), makes a flip's onset the first sub-frame's input frame,
 *     not each image's light. yscr_set_subframes() takes the layout from
 *     the caller (ysp/gfx.h's ygfx_set_subframes() passes it on; the
 *     screen does not include ysp/dpx.h): for each sub-frame a rectangle,
 *     a channel, its onset after the frame's and its length; the period
 *     the onsets were computed for; the latency to the first sub-frame's
 *     light. The onsets are only as good as that period: one more than 1%
 *     from the measured period is refused, and over 200 ppm the describe
 *     line says WARNING=subframe-period. Both are computed at the call,
 *     and the measured period is the mode's nominal one until 64 vblanks
 *     have been fitted after open or a restart (0.53 s at 120 Hz): set the
 *     layout after that for a ppm against the display's own rate.
 *     Records from the next flip carry
 *     n and the layout's generation; yscr_subframe_onset(s, r, k) gives
 *     sub-frame k's onset, r->onset + latency_ns + onset_ns[k], and 0 for
 *     a record of another layout (the generation wraps at 256 calls). The
 *     flip hooks, triggers and codes are unchanged: they act at the input
 *     frame's onset. Frame-counted windows count input frames.
 *
 *   ONE FRAME IN FLIGHT
 *     begin() waits until the swap path takes a frame, so the frame drawn
 *     is never more than one present behind the screen. DXGI: a frame
 *     latency waitable object with SetMaximumFrameLatency(1) and 2 buffers.
 *     COMPOSITION: the previous present has a statistic that settles it
 *     (shown, skipped or canceled) and one of 3 buffers is free. Present at
 *     a time could queue several future frames; that is not done, so each
 *     frame is drawn against a fresh prediction and fresh input.
 *
 *   GL STATE (what a renderer on this header, such as ysp/gfx.h, relies on)
 *     begin() makes the context current on the calling thread with the back
 *     buffer as framebuffer 0. caps.mode.w and caps.mode.h are the back
 *     buffer's size in pixels, in a window too. On DXGI_FLIP and
 *     COMPOSITION, framebuffer 0 is ANGLE's pbuffer on a D3D11 texture, and
 *     its row 0 is the top row of the screen, not the bottom as in GL
 *     (measured, docs/gfx.md); a renderer that writes rows in screen
 *     order must flip them. flip_at() on DXGI_FLIP and COMPOSITION changes
 *     no GL state (the patch is a ClearView after ANGLE's flush); on a
 *     presenter without draws_patch, the GL patch puts back what it changes
 *     (PHOTODIODE PATCH). Nothing else here touches GL state, so a renderer
 *     sets what it needs once per frame, except the present callback:
 *     yscr_on_present(fn) calls fn inside flip_at(), after your drawing
 *     and before the header's flush and present, with the context current
 *     and framebuffer 0 bound. fn may draw with GL and change any state;
 *     the header puts nothing back for it. Two counters tell a renderer
 *     that caches GL state what happened behind its back:
 *       yscr_gl_epoch()       changes after every present callback: GL
 *                               state may differ from your cache. Drop the
 *                               cache and set state again.
 *       yscr_gl_generation()  changes when the context is new: every GL
 *                               object made before is gone (0 while
 *                               closed). Today only open() makes a context,
 *                               and a lost device ends the screen with
 *                               YSCR_ERR_LOST, so it is constant from
 *                               open to close.
 *     YSCR_HAS_GL_EPOCH is defined when both exist.
 *     Between flip() and the next begin() (v0.10.3), framebuffer 0 is a
 *     buffer that no present holds: GL work there (ygfx_prime(), uploads,
 *     a clear) does not wait for the screen, and shows nothing until a
 *     frame draws it. Read framebuffer 0 after your drawing and before
 *     flip() (ygfx_read_output()); after flip() what it holds is not
 *     defined. On COMPOSITION, when no buffer is free at the flip, no surface
 *     is current until bind() or begin() finds one: draws to framebuffer
 *     0 then do nothing (measured: a buffer was free at every present;
 *     docs/screen.md, "Between frames"; the case without one is tested
 *     through a hook since v0.10.4).
 *
 *   TIERS (yscr_tier, record.tier, caps.worst_tier, desc.min_tier)
 *     Each flip gets a tier from its backend, its path and the source of its
 *     onset, as measured on the machines of STATUS:
 *       1  the OS observed the flip: DXGI_FLIP on the overlay or
 *          independent-flip path, COMPOSITION on independent flip
 *          (IndependentFlipFrame's displayed time sat within 0.1 ms of the
 *          scanout's own vblank, and moved with a late frame), GLX_OML on
 *          a Present flip (the UST, the same as OML's, sat within 0.7 us
 *          p99 of the vblank grid and moved with a late frame)
 *       2  good under conditions: DXGI_FLIP composed (DWM's vblank, one
 *          display), GLX_OML on a Present copy with no compositing manager,
 *          and any flip whose OS time was off the vblank grid
 *          (GRID_UNSTABLE: its onset is the grid's vblank)
 *       3  for task development only: an ESTIMATED or ONSET_PLANNED onset,
 *          such as every composed or overlay frame of COMPOSITION, whose
 *          time is DWM's plan for a vblank about 15 ms ahead
 *       YSCR_TIER_SIM  the simulated display
 *       YSCR_TIER_WEB  a browser (BACKENDS, WEB): the time a frame callback
 *          began, not an observed flip; the lowest tier
 *     A custom presenter may set the tier in each yscr_vblank; 0 takes the
 *     path's default. caps.worst_tier and the describe line give the worst
 *     tier since open. desc.min_tier (1 to 3) sets BELOW_TIER on each flip
 *     worse than it; the run goes on, and the caller decides what to do
 *     with those trials.
 *
 *   ---------------------------------------------------------------------
 *   BACKENDS
 *   ---------------------------------------------------------------------
 *   YSCR_BACKEND_AUTO (desc.backend 0)
 *     Under Emscripten, WEB. On Windows, COMPOSITION where it opens and the presentation factory reports
 *     independent flip for the window's output (Windows 11 x64), else
 *     DXGI_FLIP. Decided 2026-10-09 on 10-minute runs that showed
 *     COMPOSITION no worse (docs/screen.md, "AUTO"). The describe line
 *     says backend=composition(auto), or backend=dxgi_flip(auto,
 *     composition-refused:"why"), and YSCR_EV_MODE's u.i32[5] is
 *     YSCR_AUTO_NAMED, _COMPOSITION or _FALLBACK. A backend named in
 *     desc.backend is opened or fails, as before.
 *   YSCR_BACKEND_DXGI_FLIP (Windows 10 and 11)
 *     SDL3 makes the window, on the window thread (WINDOW THREAD). The
 *     header makes a D3D11 device on the adapter
 *     whose output shows the window (on a laptop with two GPUs, the one
 *     wired to the panel; any other means a copy between adapters and a
 *     composed path), a DXGI_SWAP_EFFECT_FLIP_DISCARD swapchain on the
 *     window, and an ANGLE display on that device
 *     (EGL_ANGLE_device_creation_d3d11). ANGLE renders into swapchain
 *     buffer 0 through a pbuffer (EGL_ANGLE_d3d_texture_client_buffer); in
 *     D3D11's flip model buffer 0 always names the current back buffer.
 *     The header does not use SDL's GL path on Windows: through it ANGLE
 *     makes a blt-model swapchain, which gives no vblank statistics, no
 *     frame latency control and no independent flip (docs/screen.md).
 *     libEGL.dll is loaded at run time from desc.angle_dir, else from the
 *     directory in the YSCR_ANGLE_DIR environment variable, else from the
 *     program's directory and the DLL search path; with a directory, the
 *     libGLESv2.dll beside it is the one used. The context is GL ES 3.0
 *     with an RGBA8 back buffer and no depth buffer. DXGI discards the back
 *     buffer at each present, so draw every pixel of every frame.
 *     A fullscreen screen is a borderless window over the display in its
 *     current mode, which DXGI promotes to an overlay plane or to
 *     independent flip; the record's path says which. A window is composed.
 *   YSCR_BACKEND_COMPOSITION (Windows 11, x64; open fails elsewhere)
 *     The same device, adapter choice and ANGLE context as DXGI_FLIP, but
 *     no swapchain: a presentation manager (IPresentationManager) shows our
 *     own 3 textures, each a client-buffer pbuffer for ANGLE, through a
 *     DirectComposition visual on the window. Each present carries a target
 *     time, so flip_at() never waits: measured, the system shows the frame
 *     on the vblank nearest the target, ties to the earlier one, which is
 *     ysp/timeline.h's rule, and the header passes the planned vblank's
 *     time itself. On independent flip the shortest lead that met its
 *     vblank was the next vblank; on the composed path, the one after. The
 *     target is QPC time in 100 ns units, not interrupt time, which is 20
 *     ms away from it on this machine (STATUS). Statistics: an independent
 *     flip reports its displayed time (tier 1); a composed or overlay frame
 *     reports a CompositionFrame, whose time the header reads from
 *     DComp's target statistics and flags ONSET_PLANNED (tier 3). A window
 *     that another window covers gets no statistic at all: such a flip
 *     completes after 3 periods as ESTIMATED and OCCLUDED. Without
 *     IPresentationSurface::SetSourceRect nothing showed; the header sets
 *     it. The header declares the COM interfaces itself, because dcomp.h
 *     is C++ only, MinGW-w64 has no presentation.h, and presentation.h's C
 *     declarations return SystemInterruptTime and LUID by value where the
 *     C++ methods return them through a hidden pointer;
 *     tests/compile/screen_com.cpp checks every slot against the SDK.
 *     AUTO picks it where it opens with independent flip.
 *     IDLE WAKE: measured, the first present after 67 ms or more without
 *     one (4 vblanks; 50 ms was fine) showed one vblank after its target,
 *     on independent flip, also with the CPU or the GPU busy and
 *     no present. A thread that waits on the display's vblank event
 *     (D3DKMTWaitForVerticalBlankEvent) while the screen is open removed
 *     it, so the header runs one; the describe line says idle_wake=on.
 *   YSCR_BACKEND_SIM
 *     No window, no GL: a vblank grid on the ysp_rt clock with
 *     desc.sim_period_ns (default 1/60 s), which shows every frame on the
 *     vblank it was planned for. For tests, CI and dry runs of a timeline.
 *     On the real clock it sleeps to each vblank, so a loaded host drops
 *     frames as a real display does. On ysp/rt.h's virtual clock
 *     (yrt_virtual_begin(), v0.8.0) the sleep jumps the clock to the
 *     vblank: no frame drops, the records are the same on every run, and a
 *     run takes the CPU time of its frames, not their display time. The
 *     describe line then says clock=virtual. Only SIM and CUSTOM open on
 *     the virtual clock; a real backend is refused.
 *   YSCR_BACKEND_CUSTOM
 *     desc.presenter and desc.presenter_ctx: your swap path (PRESENTER).
 *     AUTO leaves the window thread off for it; with desc.window_thread
 *     ON its window belongs to the window thread, and the presenter calls
 *     SDL on it only through yscr_window_call() (WINDOW THREAD).
 *   YSCR_BACKEND_WEB (Emscripten, v0.7.0; docs/web.md)
 *     SDL3's Emscripten port makes the window: a canvas, "#canvas" unless
 *     SDL's hint or window property names another. The header makes the
 *     WebGL2 context on it: no alpha, depth, stencil or multisampling, the
 *     drawing buffer not preserved, the high-performance GPU. Setting
 *     Module.yscrDesynchronized = true in the page asks for a
 *     desynchronized context (not measured; off by default).
 *     The frame loop stays a blocking loop. begin() awaits the next
 *     requestAnimationFrame callback, so build with -sASYNCIFY or -sJSPI;
 *     the frame is drawn in that callback's task and composited with that
 *     browser frame. A callback that ran more than half a period ago (the
 *     program set up after open(), or the browser ran it late) is not used:
 *     begin() waits for the next (late= in the describe line), because a
 *     draw there was replaced by the next callback's draw before it showed
 *     (measured in headless Chrome after a 17 ms setup).
 *     Timing. A browser reports when it began a frame, never when the
 *     display showed it. A record's onset is the first callback time after
 *     both the callback that drew the frame and the present call: the
 *     earliest vsync the frame can show at. Its flags have ONSET_PLANNED,
 *     its path is BROWSER and its tier YSCR_TIER_WEB. The compositor's delay
 *     after that vsync is in every onset and is not known here (one to
 *     three frames is usual; nothing here measured it). Callback times are
 *     performance.now() times, correlated to the ysp_rt clock at open, and
 *     the browser coarsens them: 100 us in Chrome and 1 ms in Firefox on a
 *     page that is not cross-origin isolated, 5 us and 20 us on one that
 *     is (measured, docs/web.md). They also jitter about the vsync grid, so
 *     the onsets are the grid's (GRID_UNSTABLE), and the describe line
 *     does not warn about off-grid times or about the period.
 *     caps.kind is YSCR_CALLBACK, caps.period_ns and the mode's refresh are
 *     the period measured at open, and caps.mode.w and h are the canvas's
 *     drawing buffer in device pixels. caps.native_target is set, so the
 *     core never sleeps: a wait on the browser's main thread is a busy
 *     loop that stops rendering.
 *     Settling. open() counts callbacks until the last 20 intervals are
 *     steady (none over 1.5 times their median, which is a skipped
 *     callback; SD at most 0.5 ms), for at least 0.25 s and at most 2 s,
 *     and takes their mean as the period. It never fails, whatever
 *     desc.settle says: a browser gives nothing to wait for. At the cap the
 *     describe line says settle=FAILED(spread,...,warn) and
 *     WARNING=not-settled. desc.settle OFF records SKIPPED; the period is
 *     measured all the same.
 *     Holds. flip_at() cannot hold a drawn frame, because the drawing
 *     buffer is not preserved: a frame shows at the next frame the browser
 *     composites, and a later target is recorded EARLY. Draw a frame in the
 *     begin() whose f.onset is its time, as ysp/timeline.h does. After a
 *     frame planned late shows on time all the same, the next frame is
 *     planned from begin()'s own prediction, not a vblank after the late
 *     plan.
 *     Fullscreen. A page enters fullscreen only from a user gesture, so the
 *     header never asks. desc.windowed false gives a canvas the size of the
 *     page's viewport at open; the page may enter fullscreen before
 *     (examples/web/site). desc.mode must stay zero. From v0.7.2 the header
 *     also keeps SDL from leaving the page's fullscreen: SDL's port applies
 *     a window's flags (not fullscreen) at SDL_CreateWindow, at
 *     SDL_DestroyWindow and when the page is shown again, and that called
 *     document.exitFullscreen() whenever the document was fullscreen. So
 *     the document's exitFullscreen does nothing during the create and the
 *     destroy, and SDL's visibilitychange handler is removed after the
 *     create (the header has its own; SDL sends no WINDOW_SHOWN or
 *     WINDOW_HIDDEN for the page on this backend). A browser's own exit
 *     (Esc, a switch of tab) is the page's to handle (docs/web.md).
 *     A hidden page gets no callbacks. begin() waits until the page is
 *     shown again (hidden= in the describe line); the frame in flight
 *     completes OCCLUDED, with no time; each change writes a
 *     YSCR_EV_VISIBILITY ring record at the next begin().
 *     Input: SDL's Emscripten events. SDL stamps an event when the page's
 *     handler ran (SDL_GetTicksNS), so a key pressed while a frame is drawn
 *     is stamped when that task ends. From v0.7.1 yscr_event_input() gives
 *     a key, mouse button, touch (finger) or pen press or release the DOM
 *     event's own time (Event.timeStamp, on the performance.now() clock;
 *     for input, when the OS gave it to the browser) where it finds it: a
 *     capture listener on the window keeps the newest 64 keydown, keyup
 *     and pointer events with the time their listener ran, which is in the
 *     same task as SDL's handler and just before it, and an SDL event takes
 *     the newest of its class (and pointer id, for a finger) whose listener
 *     ran at most 1 ms after SDL's stamp and 50 ms before it. Where none
 *     matches, SDL's stamp stays; dom_stamps=found/tried in the describe
 *     line counts them. yscr_poll()'s time and SDL's own events keep SDL's
 *     stamp. Touch comes as SDL's finger events from pointer events on the
 *     canvas (SDL 3.4.2 sets its touch-action to none): x and y 0..1 of
 *     the canvas's CSS box, finger id the pointerId + 1; SDL's mouse events
 *     made from touch are dropped by ysp/input.h as before. Not measured
 *     against a physical key or touch (docs/web.md).
 *     Not for a browser: triggers (they need -pthread and an isolated
 *     page; not tested), codes (drawn through GL, always at risk:
 *     CODE_RISK_COMPOSED), the gamma ramp, raw mice and the panic watchdog
 *     (panic=n/a).
 *   YSCR_BACKEND_METAL (v0.11.0, measured in v0.12.0; macOS 14 and later,
 *     the project's floor: open() refuses an older system; AUTO there): SDL makes the
 *     window; the header makes its CAMetalLayer (SDL_Metal_CreateView) on
 *     the MTLDevice that ANGLE's Metal display reports. ANGLE draws each
 *     frame straight into the drawable, through a pbuffer on the drawable's
 *     IOSurface (EGL_ANGLE_iosurface_client_buffer), one per IOSurface,
 *     kept. At the present, ANGLE's frame signals an MTLSharedEvent with
 *     the present id (EGL_ANGLE_metal_shared_event_sync), and the header's
 *     command buffer waits on it, draws the patch and the codes as blits,
 *     reads codes back, and presents with presentDrawable:atTime:. The
 *     flip's onset is MTLDrawable.presentedTime from the presented handler
 *     (mach time: ysp/rt.h's clock from v0.10.0, an offset correlated at
 *     open and every 10 s before it). A presentedTime of 0 means the
 *     drawable was not shown: the record is estimated, and OCCLUDED when
 *     the window was hidden or the session locked (locked= in the describe
 *     line). caps.period_ns comes from CADisplayLink's timestamps at
 *     open (the step of the callbacks after the first, which lie on
 *     presentedTime's grid: 16.680375 ms on a "60 Hz" HDMI mode, where the
 *     link's duration and CVDisplayLink's nominal period say 16.680417 ms;
 *     the first callback's timestamp is off the grid in a process's first
 *     windowed open). With no callback in 250 ms (a display asleep gives
 *     none) it is CVDisplayLink's nominal period, the one source measured
 *     right with the display asleep; then the mode; never the mode's
 *     rounded rate. The describe line names the source and why
 *     (period=...ns(cadisplaylink), (cvdisplaylink-no-callback),
 *     (cvdisplaylink-link-off-grid)). The flips refine it. nextDrawable gives up after its
 *     own 1 s timeout; a frame without a drawable draws into a 1 x 1
 *     pbuffer and is estimated (no_drawable= in the describe line). A
 *     presented handler that has not come 1 s after its target is given up
 *     (late_handler=): its frame is estimated, and the frames after it
 *     complete; a hidden window's handlers came late or not at all
 *     (measured, docs/screen_macos_probe.md). GL's
 *     row 0 is the top of the screen, as on Windows
 *     (yscr_present_info.rows_top_down).
 *     ANGLE: libEGL.dylib from desc.angle_dir, YSCR_ANGLE_DIR, or the
 *     loader's search path; the Metal back end is asked for by name, because
 *     ANGLE's default on macOS can be OpenGL (measured: Electron 43.8.3's).
 *     It needs EGL_ANGLE_iosurface_client_buffer, EGL_ANGLE_device_metal
 *     and EGL_ANGLE_metal_shared_event_sync; open() names what is missing.
 *     Threads: open(), the frame loop and close() run on the process's
 *     main thread (Cocoa's windows and SDL's video live there); open()
 *     refuses another thread. There is no window thread on macOS
 *     (window_thread=off(auto,platform)). The presented handlers run on
 *     Metal's threads and touch only a process-wide table of 64 slots.
 *     Measured (v0.12.0, checked again in v0.14.1; the probe's timing
 *     sessions, docs/screen_macos_probe.md section 6; one machine, with
 *     and without a Screen Sharing session), each constant beside its
 *     rows: (a) a drawable shows at the first presentedTime vblank at or
 *     after its target (less 0 to 0.6 ms), so the target is the planned
 *     vblank minus half a period (YSCR__MTL_TARGET_LEAD), the middle of
 *     the window that showed on it; (b) a commit needs a period plus up to
 *     1.6 ms before its vblank and the presented handler comes 0.3 to 0.8
 *     ms after it, so the depth is 2 with two frames in flight
 *     (caps.max_in_flight 2: begin() waits for the frame two before) and a
 *     margin of 2 ms (caps.margin_ns); one in flight showed every other
 *     vblank. The same depth in every window kind: a fullscreen space kept
 *     one drawable fewer queued than a window (the probe's three-deep
 *     loop: 2 periods from commit to presentedTime against 3), which two
 *     frames in flight never reach, and its commit deadline was a
 *     window's; (c) tier 2 for a shown flip in
 *     every window kind (window, fullscreen, space in the describe line):
 *     presentedTime moved with every late frame and comes before its
 *     handler, so it is an OS time for the vblank shown, as DXGI_FLIP's
 *     composed onset; tier 1 waits for a photodiode, because CVDisplayLink
 *     puts the vblank 0.40 to 0.45 period before presentedTime and macOS
 *     has no public call that says a window goes direct to the display.
 *     Every flip's path is COMPOSED. A target more than 0.5 s ahead is
 *     held by a sleep in flip_at() until it is 0.5 s ahead (held_far= in
 *     the describe line): 2 and 5 s ahead did not show and broke the
 *     layer's presents for about 6.5 s. A frame loop faster than the
 *     display while no frame is shown (a hidden window: handlers at once)
 *     is held there too, because flip_at() plans one frame a vblank.
 *     desc.color_depth 10 gives a BGR10A2Unorm layer and 'l10r' IOSurfaces
 *     (ANGLE's Metal display has no 10-bit config; the pbuffer takes the
 *     IOSurface's format); 8-bit code values are spread over 10 bits
 *     (v << 2 | v >> 6). Whether 10 bits reach the panel is not measured.
 *     From v0.16.0 the layer's colorspace is nil, so ColorSync does not
 *     convert the frame: SDL's layer came tagged sRGB, and every value was
 *     converted to the display's profile before (CODES). The panic
 *     watchdog (PANIC), raw mice (INPUT), the OS gamma ramp (OS GAMMA) and
 *     the code risk state (CODES) work on macOS from v0.16.0. A display in
 *     a variable refresh mode is refused (VARIABLE REFRESH). Keys and
 *     mouse buttons get NSEvent.timestamp (INPUT, v0.15.0).

 *   YSCR_BACKEND_GLX_OML (Linux X11; AUTO picks it when DISPLAY is set and
 *   XDG_SESSION_TYPE is not wayland)
 *     SDL3 makes the window, on its x11 video driver (the header sets
 *     SDL_HINT_VIDEO_DRIVER to x11 at default priority; open() fails when
 *     SDL took another). The header opens its own connection to the same
 *     X display and makes a GL ES 3.0 context there
 *     (GLX_EXT_create_context_es2_profile) on a GLXWindow over SDL's
 *     window, with an RGBA8 double-buffered FBConfig of the window's visual
 *     and no depth buffer. framebuffer 0's row 0 is the bottom row, as in
 *     GL (yscr_present_info.rows_top_down is 0). Each present is
 *     glXSwapBuffersMscOML with the planned vblank as its target MSC, so
 *     flip_at() never waits (native_target): measured, the target held
 *     every frame 1, 2 and 3 vblanks ahead. Each flip completes from the
 *     Present extension's CompleteNotify event for that swap (Mesa's serial
 *     is the swap count), read on a second X connection that selects the
 *     window's events: the vblank count is the event's MSC, the onset its
 *     UST, which is CLOCK_MONOTONIC in microseconds, the ysp_rt clock with
 *     no correlation (open() checks it on one swap and refuses otherwise).
 *     The UST is the start of scanout of the frame, about the vblank
 *     interval after the vblank begins (0.4 ms here); the event arrives
 *     about then, so a record completes at about its onset. The path is the
 *     event's mode: a flip is YSCR_PATH_INDEPENDENT (tier 1), a copy or a
 *     suboptimal copy YSCR_PATH_COMPOSED (tier 2; tier 3 when a compositing
 *     manager owned the screen at open, and on XWayland), a skip SKIPPED.
 *     Fullscreen measured flip on every frame, a window copy. A swap with
 *     no event 4 periods past its target completes OCCLUDED (an unmapped
 *     window gets none). open() refuses: a driver without
 *     GLX_OML_sync_control, GLX_ARB_create_context,
 *     GLX_EXT_create_context_es2_profile or GLX_EXT_swap_control; an X
 *     server without Present; a swap with no Present event (DRI2,
 *     LIBGL_DRI3_DISABLE); a swap interval that reads back other than 1
 *     (vblank_mode=0 in the environment or driconf, under which Present
 *     flips without the vblank). Mesa sets _VARIABLE_REFRESH = 1 on the
 *     window at its first swap (its adaptive_sync default); open() sets it
 *     to 0 after that swap, and the describe line reads it back
 *     (vrr_prop=). The describe line also counts the Present modes
 *     (present=flip:...,copy:...,skip:...,none:...), names the renderer and
 *     says whether a compositing manager ran. A compositing manager can
 *     keep SDL's fullscreen window redirected (Xfwm4 did), so every frame
 *     is a copy, tier 3, and strict settling refuses the screen.
 *     desc.x11_override_redirect (opt-in, fullscreen only) makes this
 *     screen's window override-redirect, which Xfwm4 leaves unredirected
 *     (measured: flips, tier 1, with the compositor on), and gives it the
 *     keyboard focus with XSetInputFocus, because no window manager does:
 *     a program that takes the focus later takes the keys, the abort keys
 *     too. The describe line says window=override-redirect or managed.
 *     libxcb allocates each event
 *     it returns; the header frees it at once: one malloc and free per
 *     flip that are not the header's own.

 *   Not implemented; open() refuses it with a message:
 *     YSCR_BACKEND_WAYLAND (presentation-time).
 *
 *   ---------------------------------------------------------------------
 *   PRESENTER (the swap-path interface)
 *   ---------------------------------------------------------------------
 *   A yscr_presenter is a table of functions, the Presenter extension
 *   of the rig: open, close, acquire (wait for a slot, bind the context),
 *   present (queue the frame for a vblank count and time), completions
 *   (the flips since the last call, oldest first, each with its present id,
 *   vblank time on the ysp_rt clock, vblank count, path, tier and flags;
 *   a time of 0 means "none", and SKIPPED or CANCELED means "never
 *   shown"), gl_proc, bind
 *   and describe. The core owns the window, the prediction, the snap, the
 *   decision when to present, the patch (unless the presenter sets
 *   draws_patch and paints the rectangle in present), drops, records and
 *   the ring. The presenter owns its OS objects and converts its times to
 *   the ysp_rt clock. Version 2 adds: yscr_present_req.codes, n_codes and
 *   verify (drawn after the patch by a presenter with draws_patch); in the
 *   open struct n_codes, want_gpu_done and three counters a presenter that
 *   reads codes back writes; and gpu_done(), the highest present id whose
 *   GPU work has finished, called from the trigger worker thread. The core calls a presenter from the thread that calls
 *   begin and flip, never from two threads at once; acquire may block,
 *   present and completions must not block past their OS call. A presenter
 *   with native_target in its caps shows a frame on req->target_count
 *   itself; otherwise the core waits before present. The header's timing
 *   statements end at this boundary for a presenter that is not its own.
 *   tests/adapt/screen_test.c has a complete one.
 *
 *   ---------------------------------------------------------------------
 *   PHOTODIODE PATCH
 *   ---------------------------------------------------------------------
 *   desc.patch.on draws a square (desc.patch.size pixels, default 32) in
 *   desc.patch.corner, at the gray level yscr_set_patch() last set, on
 *   every frame, last, so it is on top. It is a scissored clear, never a
 *   draw call. On DXGI_FLIP and COMPOSITION it is
 *   ID3D11DeviceContext1::ClearView with one rectangle on the back buffer,
 *   after ANGLE's flush, and flip_at()
 *   changes no GL state at all. On a presenter without draws_patch the core
 *   clears through GL and changes, then restores, the draw framebuffer
 *   binding, GL_SCISSOR_TEST, the scissor box, the clear color, the color
 *   write mask and GL_RASTERIZER_DISCARD; nothing else. The patch is for
 *   the loopback test: toggle it with the stimulus, and a photodiode on
 *   that corner measures when the frame appeared.
 *
 *   ---------------------------------------------------------------------
 *   CODES (desc.codes, yscr_code, yscr_code_frames, yscr_code_row)
 *   ---------------------------------------------------------------------
 *   A code is a pixel value a device reads from the video signal, so the
 *   display itself times the trigger. desc.codes declares up to
 *   YSCR_MAX_CODES slots at open: a SOLID rectangle of one value, or a
 *   ROW of w pixels each with its own value (YSCR_CODE_ROW_PIXELS in all
 *   ROW slots together). Values are 0xBBGGRR, red in bits 0 to 7, exact
 *   device values (8 bits per channel). Each slot shows its rest value
 *   until you set it: yscr_code() for the next flip only,
 *   yscr_code_frames() for n flips or YSCR_CODE_HOLD, and
 *   yscr_code_row() for a ROW. Codes are drawn last, after your frame
 *   and after the patch, on every flip.
 *     Pixel Mode (VPixx VIEWPixx, VIEWPixx /EEG and /3D, DATAPixx and
 *       DATAPixx3, PROPixx): the device sets its digital outputs from the
 *       top-left pixel of each frame, bits 0 to 7 from red, 8 to 15 from
 *       green, 16 to 23 from blue, and holds them while the pixel stays.
 *       yscr_slot_pixel_mode() is that pixel; yscr_pixel_mode_bits()
 *       gives the value for 24 output bits. Turn the mode on with VPixx's
 *       own tools (Datapixx('EnablePixelMode') in Psychtoolbox).
 *     Pixel sync (VPixx): a register write on the device waits for a
 *       sequence of pixels on a chosen raster line (VPixx recommends at
 *       least 8). yscr_slot_psync() is where Psychtoolbox's PsychDataPixx
 *       draws it, 8 pixels on scanline 0 from x = 10, and
 *       yscr_psync_pattern() its values. The USB register side is not in
 *       this header.
 *     Bits# T-Lock packets fit a ROW slot; this header builds no packet.
 *   Drawing. DXGI_FLIP and COMPOSITION: a SOLID slot is one
 *   ID3D11DeviceContext1::ClearView; a ROW of up to 8 pixels is one
 *   ClearView per pixel, a longer one an UpdateSubresource (CODES in
 *   STATUS has the costs); after ANGLE's flush, so no GL state changes. On
 *   a presenter without draws_patch the core clears through GL, one
 *   scissored clear per SOLID slot and per ROW pixel, with the patch's
 *   save-and-restore list. open() refuses slots that overlap each other or
 *   the patch (the default top-left patch is on the Pixel Mode pixel: move
 *   it with desc.patch.corner), slots outside the display, and codes on a
 *   windowed screen, which is not at the display's origin.
 *   Exactness. At open, DXGI_FLIP, COMPOSITION and METAL draw all 256
 *   values of each channel through the drawing paths into a test texture
 *   and read them back (selftest= in the describe line). desc.verify_codes = N
 *   copies the first row of each code to a staging texture every N flips
 *   and compares it one flip later (yscr_code_verify()). Both check the
 *   back buffer only. What happens after it, the header reports where it
 *   can, in record.code_risk (and YSCR_FLIP_CODE_AT_RISK in the flags):
 *     COMPOSED        this flip went through DWM
 *     ADVANCED_COLOR  HDR or auto color management is on (Windows
 *                     DisplayConfig); DWM and the display kernel convert
 *                     colors then. macOS: the display can show EDR now or
 *                     at all (NSScreen's EDR values above 1: an HDR mode,
 *                     an XDR panel), the layer asks for EDR, or the layer
 *                     is tagged with a colorspace that is not the
 *                     display's (ColorSync converts it)
 *     GAMMA           the OS gamma ramp is not identity (OS GAMMA)
 *     SCALED          the mode is not the panel's preferred mode (macOS:
 *                     the mode's pixels are not those of a mode with the
 *                     native flag, or the window's pixels are not the
 *                     mode's); fullscreen only
 *     UNVERIFIED      the self test did not run (SIM, a custom presenter)
 *     VERIFY_FAILED   a read-back differed (sticky)
 *     STATE_UNKNOWN   the display state could not be read
 *   On macOS (METAL, v0.16.0) open() reads the window's NSScreen, the
 *   layer, the CGDisplayMode and the transfer table; STATE_UNKNOWN stays
 *   only when one of them could not be read. The describe line says
 *   display=<CGDirectDisplayID> color=sdr|edr-or-matched(edr now/potential)
 *   layer_cs=untagged|display|other(name) panel=WxH mode_px=WxH os_gamma=
 *   nightshift=unknown. The self test reads the drawable back, before the
 *   compositor: it sees the blits and the pixel format (8 bits, 10 bits),
 *   and not ColorSync, the gamma table, scaling, EDR mapping, Night Shift,
 *   True Tone, accessibility filters (invert, color filters) or the
 *   display's own processing.
 *   It cannot see Night Light, accessibility color filters, the MHC
 *   calibration pipeline (matrix and LUT at scanout), GPU dithering, or the
 *   display's own processing; the describe line says mhc=unknown and
 *   nightlight=unknown. Check on the rig with the device's own read-back
 *   (VPixx: the top line through vline). desc.codes_strict makes open()
 *   fail when a display-wide risk is set.
 *   The ring gets one YSCR_EV_CODE record per flip on a screen with
 *   codes: t_ns the onset, u.u32[0] the frame index, u.u16[2] code_risk,
 *   u.u16[3] the slot count, u.u32[2..9] the value of each slot (a ROW's
 *   first pixel).
 *
 *   ---------------------------------------------------------------------
 *   OS GAMMA (desc.keep_os_gamma)
 *   ---------------------------------------------------------------------
 *   A device value is only exact if nothing changes it after the back
 *   buffer. A fullscreen screen on Windows reads the display's gamma ramp
 *   at open (GetDeviceGammaRamp). If it is not the 8-bit identity, it sets
 *   the identity (SetDeviceGammaRamp) and reads it back. At close, at
 *   exit() (atexit) and when SDL posts its quit event, it puts back the
 *   ramp it read. A crash leaves the identity ramp until the next mode
 *   change, logoff or another program sets one. A window never touches
 *   the ramp; desc.keep_os_gamma = true leaves a fullscreen screen's ramp
 *   alone too. The panic watchdog puts the ramp back before it ends a hung
 *   process (PANIC). The describe line says os_gamma=identity (it was),
 *   set, refused (Windows did not take it), unreadable, or the same with
 *   (kept); anything but identity or set sets CODE_RISK_GAMMA.
 *   Microsoft documents limits on these calls: SetDeviceGammaRamp may
 *   return success and not set a ramp, other programs and the OS may
 *   overwrite it at any time, a display event resets it, and its behavior
 *   is undefined in HDR. The ramp is checked at open only: one read costs
 *   0.8 ms (measured), too much for the frame loop. Whether the ramp acts
 *   on frames shown by independent flip or on an overlay plane, and
 *   whether Night Light replaces it, was not measured (it needs light or
 *   a capture card); do not rely on it there. Out of reach of this header:
 *   the MHC calibration pipeline, Night Light, HDR and auto color
 *   management.
 *   X11 (GLX_OML): the same rule on the RandR CRTC under most of the
 *   window, through libxcb-randr (loaded at run time): identity is
 *   i * 65535 / (n - 1), what xrandr --gamma 1:1:1 sets. Measured on X11:
 *   a ramp a client sets stays after it exits, and so does a RandR mode,
 *   even after SIGKILL, and a mode set resets the CRTC's ramp to identity
 *   about a frame after it returns. So before a desc.mode switch the
 *   header takes a snapshot of every active CRTC's mode and ramp; close,
 *   exit(), SDL's quit event (ramps only) and the panic put the modes back
 *   and then, after the reset has landed, the ramps, and read them back.
 *   After a switch, os_gamma says identity: the switch reset the ramp, and
 *   close puts the user's back. The describe line says
 *   display=<RandR output> os_gamma=... Later work:
 *   wlr-gamma-control on wlroots compositors (Wayland has no general
 *   protocol).
 *   macOS (METAL, v0.16.0): the same rule with the display's transfer
 *   table, read at up to 1024 entries a channel
 *   (CGGetDisplayTransferByTable; the M27Q's capacity is 1024) and set
 *   with CGSetDisplayTransferByTable. Identity is the 8-bit identity: each
 *   entry rounds to its index at 8 bits. The words and CODE_RISK_GAMMA are
 *   Windows'. The header puts the table it read back at close, at exit,
 *   on SDL's quit event and in a panic; the window server also puts back
 *   the table of a process that ends, by _exit or by SIGKILL (measured:
 *   back when waitpid returned). Measured on the M27Q (HDMI): a read of
 *   1024 entries 31 to 222 us (p50 126 us), a set 42 to 60 us (p99; one
 *   of 50 took 3.0 ms), a set and read-back 87 to 104 us. Not known:
 *   whether the panel shows the table on HDMI. A read-back says macOS
 *   kept it, not that the light changed; no light was measured.
 *
 *   ---------------------------------------------------------------------
 *   TRIGGERS (desc.triggers, yscr_trigger, yscr_trigger_at)
 *   ---------------------------------------------------------------------
 *   desc.triggers declares up to YSCR_MAX_TRIGGERS channels: a callback,
 *   its context and an offset. yscr_trigger(s, channel, code), between
 *   begin() and flip_at(), runs that callback at this flip's planned
 *   vblank + desc.onset_offset_ns + the channel's offset, on a deadline
 *   worker (ysp/rt.h WORKER) that open() starts when desc.n_triggers > 0.
 *   The callback runs on that thread, elevated; keep it to a port write:
 *       static void ttl(void* port, const yscr_trigger_info* i) {
 *           ypar_pulse_async((ypar_port*)port, (uint8_t)i->code, YRT_MS(2));
 *       }
 *   ypar_pulse_async() writes the leading edge on the calling thread, here
 *   the worker at the deadline. yscr_trigger_at(s, channel, code, t)
 *   fires at time t, tied to no flip.
 *   When the header learns that a flip will be late, its triggers move:
 *     the caller was late    flip_at() planned a later vblank before the
 *                            trigger was armed (LATE_TARGET); no move
 *     the present returned   past the planned vblank's latch: the trigger
 *                            is armed for the vblank the frame can still
 *                            make (YSCR_TRIG_MOVED)
 *     the record completes   before the trigger fired, on another vblank:
 *                            it moves to that vblank (COMPOSITION's
 *                            composed path reports before the vblank)
 *     desc.trigger_fence     the worker checks a D3D11 fence 1 ms before
 *                            the deadline; GPU work not done means the
 *                            frame will miss, and the trigger moves one
 *                            vblank (YSCR_TRIG_GPU_MOVED). Off by
 *                            default (TRIGGERS in STATUS)
 *   A miss learned only from the statistic, after the trigger fired, is a
 *   mismatch: the result says FIRED_EARLY and by how many vblanks. A move
 *   never fires a trigger twice: a trigger the worker has taken cannot
 *   move, under one lock. close() stops the worker, which runs anything
 *   still armed at once with YSCR_TRIG_FLUSHED: a callback should not
 *   pulse then. A frame takes at most YSCR_MAX_JOBS triggers, and as
 *   many can be pending (YSCR_ERR_REFUSED beyond).
 *   Where the worker runs (desc.trigger_cpu). The rule: keep the worker
 *   off the CPUs that service the display's vblank DPC. A DPC runs ahead
 *   of every thread, at any priority, so a worker spinning on that CPU at
 *   the vblank waits for it. Which CPUs those are depends on the machine:
 *   the GPU, its driver, the interrupt affinity policy, the core types.
 *   This header knows one machine. On the laptop of STATUS (i7-1360P,
 *   Iris Xe) the DPC took 50 to 400 us from about 75 us before the vblank,
 *   2 to 3% of one P-core, on the P-core the worker spun on, and made
 *   about 1 trigger in 30 over 20 us late; on the E-cores it did not reach
 *   the worker (p99 1 to 3 us). So the default, on Windows on a hybrid
 *   CPU, is a hard affinity mask of the E-cores (with a soft E-core
 *   preference Windows still ran the worker on P-cores). That is this
 *   machine's answer, not a rule: on a CPU of one core type there are no
 *   E-cores and the default is ysp/rt.h's placement, and on another GPU or
 *   interrupt policy the E-cores may be the busy ones. Check it: run
 *   examples/screen/flipstats.c --trigger, which prints the late triggers
 *   per CPU, and read "% DPC Time" per processor (typeperf) during a run.
 *   k > 0 pins the worker to logical CPU k - 1 (a pinned worker cannot
 *   leave a busy CPU: measured up to 48 ms late); -1 leaves it where
 *   ysp/rt.h puts it (the P-cores of a hybrid CPU). The describe line
 *   says where: worker=TIME_CRITICAL/E-cores:cpus=0xff00, .../pinned:
 *   cpus=0x..., or .../ysp_rt. Later: at open, sample the DPC count of
 *   each CPU for about 0.5 s and place the worker away from the busiest.
 *   desc.trigger_spin_ns is the worker's spin window (ysp/rt.h WAITS).
 *   After a flip trigger fires, the worker arms itself 50 us before the
 *   next vblank's deadline, so the next frame's trigger needs no wake-up
 *   from the frame thread; when no trigger comes, that costs the worker
 *   one spin window for nothing.
 *   The ring gets one YSCR_EV_TRIGGER record per trigger when its flip
 *   has completed and it fired or was canceled: t_ns the fired time (the
 *   deadline if not fired), u.i64[0] the deadline, u.i64[1] the flip's
 *   onset, u.u32[4] the code, u.u32[5] the frame index, u.u16[12] the
 *   channel, u.u16[13] the flags, u.i32[7] the mismatch in vblanks,
 *   u.i32[8] fired minus deadline in ns.
 *
 *   ---------------------------------------------------------------------
 *   AFTER FLIP (yscr_on_flip)
 *   ---------------------------------------------------------------------
 *   yscr_on_flip(s, fn, ctx) calls fn with each completed record, oldest
 *   first, and the results of its triggers, on the frame thread, wherever
 *   records complete: begin(), wait_flip(), close(). For network markers
 *   (stamp them with the record's onset, not with "now"), logs, and
 *   trigger mismatches. It is late by design, by how long the record takes
 *   to complete (TRIGGERS in STATUS); on COMPOSITION's composed path it
 *   runs before the frame is on the screen, because the statistic is DWM's
 *   plan (ONSET_PLANNED). A trigger not fired yet when its record
 *   completes has YSCR_TRIG_PENDING. fn's time counts in begin().
 *
 *   ---------------------------------------------------------------------
 *   NATIVE HANDLES (yscr_native)
 *   ---------------------------------------------------------------------
 *   yscr_native(s, &out) gives a DXGI_FLIP or COMPOSITION screen's
 *   D3D11 device, its immediate context, ANGLE's EGL display and the LUID
 *   of the adapter the device is on, for a library that shares textures
 *   with the screen (ysp/video.h's GPU path). Any other backend or
 *   platform: YSCR_ERR_NOT_IMPLEMENTED and zeros.
 *     Lifetime  the pointers are borrowed: no reference is added. They are
 *               valid from open() to close(); keep none past close(), and
 *               release any object you made on the device before it.
 *     Threads   the device is free-threaded (created without
 *               D3D11_CREATE_DEVICE_SINGLETHREADED): another thread may
 *               create resources on it. The immediate context is the frame
 *               thread's, shared with ANGLE: use it only on the frame
 *               thread, between begin() and flip_at(), and leave no state
 *               bound in it, because ANGLE caches the context's state and
 *               does not know of your calls.
 *     Video     desc.d3d11_video makes the device with
 *               D3D11_CREATE_DEVICE_VIDEO_SUPPORT and turns on multithread
 *               protection (ID3D11Multithread::SetMultithreadProtected), so
 *               a decoder thread can use the device's video interfaces and
 *               its calls on the immediate context take turns with the
 *               frame thread's and ANGLE's. out.video and out.mt_protected
 *               say what the device has, read from the device. An adapter
 *               without D3D11 video support makes open() fail with a
 *               message; there is no fallback. The frame thread may queue
 *               ID3D11DeviceContext4::Wait() on a fence the decoder
 *               signals, between begin() and flip_at(): it holds back the
 *               GPU queue, not the thread. Cost, measured with no decoder
 *               on the device: no difference in the header's CPU time per
 *               frame (STATUS). With a decoder, each immediate-context call
 *               takes a lock the decoder may hold; ysp/video.h measures
 *               that. Off by default.
 *
 *   ---------------------------------------------------------------------
 *   WINDOW THREAD (desc.window_thread, yscr_window_call; v0.10.0)
 *   ---------------------------------------------------------------------
 *   On Windows a thread of the header's own makes every window, reads its
 *   messages and makes every SDL video call. The frame thread (the one that
 *   calls begin() and flip_at()) keeps the D3D11 device, the swap path and
 *   ANGLE. Why: Windows marks a window hung when its thread reads no
 *   message for 4.2 to 4.6 s (measured), and puts a "Ghost" window in
 *   front of it. A host that waits between trials (Python's time.sleep()
 *   or input(), Octave's pause, C's Sleep()) did that, and the first 2 to
 *   20 frames after the wait went wrong. With the window thread no window
 *   was marked hung and the first frame after a wait of 5 to 30 s was on
 *   time; the frame loop's misses, residuals, paths and tiers did not
 *   change (measured; docs/screen.md, "The window thread").
 *   desc.window_thread:
 *     AUTO  (0, default) ON for DXGI_FLIP and COMPOSITION. OFF on the web,
 *           with YRT_NO_THREADS, for a custom presenter, and when the
 *           program started SDL's video on its own thread before the first
 *           open() (SDL made that thread its main thread).
 *     ON    the window thread, or open() fails with a message.
 *     OFF   the frame thread owns the window, as in v0.9.0.
 *   One mode per process, because SDL has one main thread: while screens
 *   with a window are open, open() refuses ON or OFF when it differs from
 *   theirs, and AUTO takes theirs (a custom presenter's AUTO beside the
 *   window thread fails). The describe line says window_thread=on(auto),
 *   on, off, off(auto,backend), off(auto,platform), off(auto,other-screen),
 *   off(auto,sdl-video-up), or n/a for a screen with no window.
 *   The thread: one per process, started by the first open() that needs
 *   it and stopped by the last close(); every screen's window is on it.
 *   It waits in MsgWaitForMultipleObjectsEx for a command or a message, at
 *   most 100 ms (4 ms while a screen has gamepads: SDL polls XInput in its
 *   pump), then calls SDL_PumpEvents(). The 100 ms wake is the heartbeat
 *   that tells the panic watchdog the thread answers (PANIC).
 *   What changes for the program:
 *     - SDL calls on yscr_window() go through yscr_window_call(s, fn,
 *       ctx): fn(ctx) runs on the window thread and the call returns when
 *       fn returns (an empty call: 6.5 to 11.4 us median, 27 to 44 us p99,
 *       measured).
 *       Without the window thread fn runs at once on the calling thread,
 *       so the same code runs either way. Do not call SDL on the window
 *       from your own thread: SDL's video calls belong to SDL's main
 *       thread, which is the window thread. That includes the title, the
 *       cursor, the mouse grab, text input, more SDL windows (make them in
 *       a window call, so the window thread reads their messages), Win32
 *       windows of your own, SDL_PumpEvents(), SDL_PollEvent() and Dear
 *       ImGui's SDL3 backend (docs/screen.md, "Dear ImGui"). Inside fn a
 *       yscr_window_call() runs at once. fn must not wait for the frame
 *       thread, which waits for fn.
 *     - Read events with yscr_poll(). begin() no longer pumps; the window
 *       thread pumps as messages come, so mouse, focus and close events
 *       reach SDL's queue while the host waits.
 *     - SDL keeps the string of a text, IME, drop or clipboard event in the
 *       memory of the thread that takes the event, and frees it at that
 *       thread's next pump. The frame thread does not pump, so after
 *       yscr_poll() returned such an event, the next begin() or close()
 *       calls SDL_CleanupTLS() on the calling thread (without it each typed
 *       character held 2 SDL allocations, measured). That also frees the
 *       strings SDL returned earlier on that thread (SDL_GetKeyName() and
 *       the like): copy one you keep.
 *     - The panic releases the display, and the process lives, while the
 *       window thread answers (PANIC).
 *   Commands and their time limit. The frame thread waits for the window
 *   thread only for a command (open, close, text input, a gamepad plugged
 *   in or out, the display lists, a window call), never in a frame. A
 *   command the window thread does not take within 5 s is withdrawn
 *   before it runs, and the call fails (YSCR_ERR_TIMEOUT; open() with a
 *   message): Windows calls a window hung after 5 s without a message
 *   read, so the thread is hung. Once taken, open()'s command and a window
 *   call run to their end, because they use the caller's memory (open()
 *   waits as long as v0.9.0's open() did on the same driver call).
 *   close()'s command works on a copy of what it needs: close() waits at
 *   most 5 s more, then returns with "the window thread did not answer" in
 *   yscr_error() and the window left until the process ends, so close()
 *   never hangs the host. After that open() refuses a window, because
 *   SDL's video belongs to the stuck thread. yscr_displays(), yscr_modes()
 *   and yscr_mode_multiple() run on the window thread while it runs (they
 *   are SDL video calls), else on the calling thread, as before.
 *   What stays on other threads: the frame thread reads two window flags
 *   each frame (SDL_TextInputActive(), SDL_GetWindowRelativeMouseMode():
 *   plain reads in SDL 3.4.0) and the HWND. DXGI and DirectComposition
 *   present from the frame thread to the window another thread of the
 *   process owns (measured at tier 1 on the overlay and independent-flip
 *   paths). SDL's raw keyboard thread stamps keys as before. DXGI's rule
 *   "never have the message-pump thread wait on the render thread" holds:
 *   the window thread never waits on the frame thread, and the header
 *   makes no exclusive fullscreen swapchain.
 *   Other platforms: macOS keeps Cocoa windows on the process's main thread
 *   (not planned here); X11 keeps the frame thread's path (GLX_OML, AUTO is
 *   off: the thread has not been measured there); Wayland is a stub; the web
 *   has one thread.
 *
 *   ---------------------------------------------------------------------
 *   INPUT
 *   ---------------------------------------------------------------------
 *   yscr_poll() is the next SDL event plus its time on the ysp_rt clock.
 *   It takes the event with SDL_PollEvent(), or, with the window thread,
 *   with SDL_PeepEvents(), which does not pump (WINDOW THREAD). The time:
 *   SDL's event timestamp (SDL_GetTicksNS() units) moved onto the ysp_rt
 *   clock through a yrt_correlate() made at open and again every 10 s.
 *   The correlation is exact to its width (0.1 us here); the event's
 *   own timestamp is what SDL gives.
 *   On Windows the header turns on SDL's raw keyboard path
 *   (SDL_HINT_WINDOWS_RAW_KEYBOARD, at default priority, so your own setting
 *   of the hint wins) and stops SDL text input, which would route keys
 *   through the message path. On the raw path SDL reads Raw Input on its
 *   own thread and stamps a key when it arrives: measured, keys sent with
 *   SendInput() were stamped 0.18 to 0.67 ms after the call. That
 *   stamp does not include the keyboard's scan, its USB polling interval
 *   (1 to 8 ms on common keyboards) or the HID stack, which were not
 *   measured. With the raw path off, SDL uses the message time, which
 *   counts in the system tick: measured, keys came out stamped from 6.2 ms
 *   before to 12.1 ms after the call. On Wayland the compositor's time
 *   (not built). Keyboards are not response boxes; use ysp/serial.h for
 *   reaction times.
 *   X11 key times (GLX_OML, v0.17.0). SDL stamps an X11 key when it reads
 *   the X socket, which is in begin()'s pump, once per frame: measured,
 *   keys injected through XTEST at a random point in the frame were
 *   stamped 8.6 to 16.6 ms after the injection (mean 12.7, 199 keys). The
 *   X event carries the X server's own time, in ms of CLOCK_MONOTONIC on
 *   Xorg. The header sets SDL's X11 event hook while a GLX_OML screen is
 *   open, queues each KeyPress and KeyRelease with its server time, and
 *   yscr_poll() gives each SDL key event the time of its X event (in
 *   ev.common.timestamp too, so yscr_event_input() and ysp/response.h get
 *   it). Measured: 0.99 to 1.96 ms before the XTEST call (mean 1.47, 200
 *   keys): the server's clock runs about 1 ms behind and the ms truncates.
 *   A server time more than 1 s from now (a server on another clock) is not
 *   used. SDL has one X11 hook per process: setting your own replaces this
 *   one, and keys then keep SDL's stamps. Mouse buttons, motion, touch and
 *   pens keep SDL's stamps: SDL 3.4.18 stamps every X11 event of these
 *   with SDL_GetTicksNS() when its pump reads it (read in its source;
 *   ysp/input.h gives them tier 3 on Linux). Measured (v0.18.0): 20 left
 *   clicks through XTEST, one poll per 60 Hz frame, stamped 1.50 to 16.65
 *   ms after the injection (means 9.23 to 9.26, five runs); XTEST's
 *   buttons came with which 0 (the core pointer's).
 *   Kernel key times (v0.17.0). Xorg stamps a keyboard's key the same way,
 *   with its own clock when it reads the key, not with the kernel's time:
 *   measured with a uinput keyboard, 0.97 to 1.99 ms before the kernel's
 *   time. When the user can read the keyboards' evdev nodes, the hook
 *   reads them (no thread: the kernel keeps each event's time until it is
 *   read) and gives the key the kernel's microsecond time of the newest
 *   press or release of that key from 100 ms before to 3 ms after the
 *   server's stamp. Measured: inside the write() to uinput, 20 of 20; a
 *   wireless keyboard pressed by hand (300 keys): the server's time 0.96 to
 *   1.98 ms before the kernel's, as with uinput. Nodes are opened
 *   read-only, not grabbed, at the first GLX_OML open, and by inotify when
 *   plugged in later. Without access (the default: root and
 *   the input group) keys keep the server's time; tools/linux/
 *   70-ysp-input.rules gives the user at the seat an ACL on keyboards
 *   only (docs/screen.md, "Kernel key times"). The describe line counts
 *   them: key_time=kernel:n,x-server:n,unmatched:n,off-clock:n
 *   evdev_keyboards=n (the nodes open now).
 *   The tier follows the stamp (v0.19.0). caps.os_input_stamps is true
 *   while the hook reads a keyboard's node; yscr_event_input() then gives a
 *   key with the kernel's time ysp/input.h's kernel entry (stamp 0: no
 *   tier, host part 0.10 to 18.2 us after the write() to uinput, 100 keys)
 *   and a key with the X server's or SDL's time tier 3 on the event. Pass
 *   caps.os_input_stamps to yin_sdl_ctx.os_stamps for the source entry.
 *   Mouse buttons keep SDL's stamps, tier 3.
 *   Fast clicks (v0.19.0). Xorg's libinput driver debounces buttons
 *   before an X client sees them. libinput 1.22.1 (src/evdev-debounce.c)
 *   takes two more changes of a button within 25 ms of a change for
 *   contact bounce: it drops them and starts its 25 ms timer again at
 *   each, so a series of fast clicks gives one press and one release.
 *   Measured with a uinput mouse, 20 clicks with the press and the release
 *   written together: 20 of 20 reached the kernel; 1 press and 1 release
 *   reached libinput (its own context on the node), the X server's raw
 *   events and SDL when the next press came 5 to 24 ms after the release;
 *   20 of 20 at 26 ms and more, or with the button held 50 ms. A hand on
 *   a mouse rarely clicks that fast, a script does. desc.raw_mice reads
 *   evdev and gets every click. XTEST is not debounced.
 *   On macOS (METAL, v0.15.0) SDL 3.4 stamps a key or mouse event with
 *   NSEvent.timestamp plus a process-wide offset, the shortest read delay
 *   seen so far (3.8 ms on a process's first key, then down to 0.2 ms),
 *   and a modifier key when it reads it. yscr_event_input() gives keys,
 *   modifier keys and mouse buttons NSEvent.timestamp itself, from a local
 *   NSEvent monitor that the first METAL open adds and the last close
 *   removes (it returns every event, so SDL still gets it). It pairs an
 *   SDL event with its NSEvent by SDL's own arithmetic: SDL's stamp minus
 *   the NSEvent's time is SDL's offset, which never grows, so an NSEvent
 *   SDL did not deliver is passed over; an SDL event with no NSEvent keeps
 *   SDL's stamp, tier 3. caps.os_input_stamps says the monitor was made;
 *   pass it to yin_sdl_ctx.os_stamps for the source entry. Measured with
 *   CGEventPost and CGEventPostToPid through this path (one Apple M2 Mac
 *   mini, macOS 27.0.1; docs/screen.md): the stamp equal to
 *   NSEvent.timestamp in 1600 of 1600, 49 us to 46.6 ms after the post
 *   (p50 112 to 136 us). os_stamps=found/tried(passed n, bias us) in the
 *   describe line. From v0.16.0 yscr_poll()'s time is the same NSEvent
 *   time for those events (the pair is made once and kept for
 *   yscr_event_input()); motion, the wheel, touch and pens keep SDL's
 *   stamps.
 *   With the raw path on, SDL 3.4 also sends a key from the window message
 *   when the message carries no scan code (read in SDL 3.4.0's source):
 *   keys injected by virtual-key code (SendInput with wVk only), keys with
 *   no scan code (some media keys), some on-screen keyboards and remote
 *   tools. Measured with SendInput (examples/screen/input.c --reports, 518
 *   taps): a virtual-key tap gave two press-release pairs, the second
 *   -0.1 to 34.2 ms after the first; a 100 ms virtual-key hold gave one
 *   press and a repeat; scan-code injection gave one report, tapped or
 *   held. Keys from a keyboard carry scan codes, so they most likely
 *   report once; screen_input --hand checks keys pressed by hand.
 *   yscr_event_input() drops the second reports (v0.4.1, "Second key
 *   reports" below); SDL's own event stream keeps them.
 *   caps.raw_keyboard says whether keys come on the raw path now: on
 *   Windows, with a window, the hint on and text input off.
 *   Devices (v0.3.4). Keyboards on the raw path are per device: a key
 *   event's `which` is the keyboard's Raw Input handle, so two keyboards
 *   give two ids (ysp/response.h keeps them apart). Keys on the message
 *   path (text input on, the hint off, keys with no scan code) and keys
 *   from SendInput have which 0. Mice: SDL reads Raw Input for mice only in
 *   relative mode; in its absolute mode, the one ysp/screen.h uses, every
 *   mouse comes as one pointer, which 0, stamped with the message time
 *   (tier 3 in ysp/response.h). The abort and panic keys count every
 *   keyboard on purpose: the watchdog's low-level hook sees the system's
 *   keys, not a device. A screen with a window and desc.ring writes a
 *   YSCR_EV_DEVICE record for each device: t_ns the time it was logged,
 *   aux desc.display_index, u.u32[0] YSCR_DEV_KEYBOARD, _MOUSE, _GAMEPAD,
 *   _TOUCH or _PEN, u.u32[1] YSCR_DEV_PRESENT (listed at open), _ADDED
 *   or _REMOVED, u.u64[1] the id (SDL's: the keyboard's or mouse's `which`,
 *   a gamepad's instance id, a touch device's touchID, a pen's id), and its
 *   name in u.bytes[16..39] (YSCR_DEV_NAME_OF(e): NUL-terminated, cut at
 *   23 bytes; empty for a removal). Keyboards, mice and touch devices are
 *   listed at open, gamepads too with desc.gamepads; hot-plug comes from
 *   SDL's ADDED and REMOVED events as they pass through yscr_poll();
 *   pens and touch devices SDL did not list get a record when first used.
 *   One record per change: a table of 32 devices per screen drops SDL's
 *   ADDED events for devices it listed already (a full table logs every
 *   report). The ids are Windows handles on Windows: a keyboard unplugged
 *   and plugged in again gets a new id, and ids are not stable across
 *   sessions; map them through the names in the same log.
 *   Raw mice (desc.raw_mice, v0.3.5, Windows). One thread per process
 *   registers Raw Input for mice (usage page 1, usage 2) for a message-only
 *   window of its own, at time-critical priority, as SDL's thread does for
 *   the keyboard, and stamps each report when GetRawInputBuffer() returns
 *   (the reports of one call share the stamp). From v0.4.0 each report
 *   goes over the input bridge as ysp/input.h events (yin_from_mouse():
 *   presses, releases, a movement, a wheel; device the Raw Input handle,
 *   SDL's mouse id and the YSCR_EV_DEVICE id, 0 for injected input), so
 *   yscr_poll() and yscr_event_input() deliver them with everything
 *   else; a mouse SDL does not list gets YIN_UNLISTED. Movement is in
 *   counts, unaccelerated (no pointer ballistics: the system cursor moves
 *   by other rules). A tablet, remote desktop or a VM sends positions
 *   instead (YIN_AXIS_ABSOLUTE, 0..1 of the primary display or the
 *   virtual desktop). yscr_poll_mouse() is DEPRECATED (v0.4.0, goes in
 *   v0.5): it reads the raw mouse records straight from the bridge's
 *   store, one event of a report per call (v0.3.5 gave a whole report),
 *   and their doorbells then decode as already taken. u.u32[1] of the
 *   YSCR_EV_RAW_MICE records counts the bridge's overwritten records.
 *   SDL keeps its own mouse events: the system cursor,
 *   clicks on other windows, the focus, Dear ImGui and an operator console
 *   work as before.
 *   Focus: registered without RIDEV_INPUTSINK, so reports come only while
 *   this process is in front. A participant's clicks while another program
 *   has the focus are not taken; an operator window of this process (an
 *   ImGui panel included) keeps the process in front. RIDEV_INPUTSINK was
 *   measured working and is not used: it would take every click on the
 *   desktop.
 *   Devices: SDL lists the mice it recognizes; Windows listed the same 3
 *   here. A precision touchpad's cursor, injected input and remote desktop
 *   come with no device handle: device 0, which cannot be told apart from
 *   each other (a touchpad is a digitizer; its fingers are a touch source,
 *   not a mouse). A report from a device SDL does not list gets
 *   YSCR_MOUSE_UNLISTED and, the first time, a YSCR_EV_DEVICE record
 *   (added, named "raw, not in SDL's list"); filter on the flag.
 *   Relative mode: Raw Input registration is per process and per usage.
 *   SDL's relative mode takes the mice while on and removes the
 *   registration for the whole process when it ends (measured). open()
 *   refuses raw_mice while any SDL window is in relative mode. Later, a
 *   guard in begin() reads the window's relative mode every frame (23 ns
 *   measured) and the registration when that changes and every 30th frame
 *   (GetRegisteredRawInputDevices, 0.4 to 11 us measured; 291 ns per frame
 *   on average): while relative mode is on, no raw reports come (SDL's
 *   mouse events carry the device then) and a YSCR_EV_RAW_MICE record
 *   says SUSPENDED; when it ends, or when other code took the mice, the
 *   reader registers again and the record says REGISTERED. Each screen with
 *   raw_mice shares the one reader; the last to close stops it. On the web
 *   and with no window, open() refuses raw_mice (Linux X11 and macOS have
 *   readers of their own, below). Measured with
 *   injected input only (examples/screen/input.c --mice is the hand test
 *   for two physical mice): reports stamped 0.15 to 0.40 ms after
 *   SendInput (means of three runs), no report lost or doubled with SDL's
 *   raw keyboard running.
 *   Raw mice on Linux X11 (GLX_OML, v0.17.0). One thread per process
 *   (started SCHED_OTHER) reads every mouse's evdev node the user can read
 *   (relative X and Y and a left button; tablets and touchpads are not
 *   read), the uaccess rule's mouse line (tools/linux/70-ysp-input.rules),
 *   and new ones by inotify. A report is what the kernel sends up to a
 *   SYN_REPORT, stamped with the kernel's time of it, so the reader's own
 *   scheduling is in no stamp: injected through uinput, 20 of 20 presses
 *   came back inside the write(). Its device is SDL's mouse id, which on
 *   X11 is the XInput 2 device id, matched by the device's "Device Node"
 *   property (pipelined over ids 2 to 127 at a node's arrival); a node X
 *   does not list gets 0x45560000 plus its node number and
 *   YSCR_MOUSE_UNLISTED. Focus: evdev gives every mouse's input whatever
 *   has the focus, so begin() passes the reader whether SDL's keyboard
 *   focus is in one of this process's windows, and reports are dropped
 *   while it is not (Windows' rule; 0 of 10 events got through with the
 *   focus on the root window). The change takes effect at the next
 *   begin(). SDL's relative mode does not touch evdev, so there is no
 *   guard. Wheel notches are REL_WHEEL's (120 each; the _HI_RES events
 *   repeat them); a SYN_DROPPED (the kernel's buffer overflowed) drops up
 *   to the next report. open() refuses raw_mice when no mouse node is
 *   readable, and with no window. The describe line counts (v0.18.0)
 *   raw_mice=reports(nodes n, unfocused n, syn_dropped n): reports sent
 *   over the bridge, the nodes open now, reports dropped without the
 *   focus, and the kernel's overflows (each drops up to its next report).
 *   Raw mice on macOS (METAL, v0.16.0). One thread per process runs an
 *   IOHIDManager for mice (usage page 1, usage 2) on its own run loop.
 *   IOKit parses each report and calls back once per element that
 *   changed; the reader joins the values that share a device and a time
 *   stamp into one report and sends it over the input bridge as on
 *   Windows (yin_from_mouse()). The stamp is IOHIDValueGetTimeStamp, the
 *   time the HID driver took the report, in mach time: the ysp_rt clock.
 *   The device id is the low 32 bits of the device's IORegistry entry id
 *   (unique while it stays plugged in). Each mouse gets a YSCR_EV_DEVICE
 *   record (present at open, added and removed at the next begin()), so
 *   its reports carry no YIN_UNLISTED. Buttons 1 to 5, X and Y (counts,
 *   relative; an absolute pointer gives 0..65535 of its logical range and
 *   YSCR_MOUSE_ABSOLUTE), the wheel and AC Pan (120 per detent). The mice
 *   are not seized: the cursor moves as before. Reports count only while
 *   the process is the active app (NSRunningApplication.isActive), as on
 *   Windows. SDL's relative mode reads NSEvent deltas, not the HID
 *   manager, so there is no guard and no SUSPENDED record. Permission:
 *   Input Monitoring for the program, or the terminal or app that runs it
 *   (open() names it when IOHIDManagerOpen is refused). Empty and stale
 *   values (v0.16.1): IOKit calls back with a relative element's 0 after
 *   a report that moved it, dated the element's last change (hand runs:
 *   the wheel's 0 with every report, 12 to 44 s old; X's and Y's 0 dated
 *   the report before). The reader drops a relative 0 (empty: it adds
 *   nothing), then a value dated before its start or before the newest
 *   stamp it took from that device (stale), and counts both:
 *   raw_mice=reports(inactive n, stale n, empty n) in the describe line.
 *   Measured (v0.16.1's reader, one Dell MS116 behind a USB hub, moved by
 *   hand for 5 s, 2026-11-05 17:19, unlocked, a quiet machine): 626
 *   reports, one every 8.000 ms at the median (7.926 to 8.074 ms; 125
 *   Hz), none unlisted, no event earlier than the one before; the value
 *   callback 55 us after the stamp at the least, 122 us at the median,
 *   266 us at p99 and 486 us at most (1159 values kept, 719 empty, 0
 *   stale). The USB poll (up to 8 ms here) comes before the stamp and is
 *   in no number above. The runs of v0.16.0's reader: docs/screen.md.
 *   The input bridge (v0.4.0). One loop for every input: a producer on any
 *   thread (desc.raw_mice's reader, a response-box reader, an eye tracker)
 *   calls yscr_push_input(&e) with a ysp/input.h event stamped on the
 *   ysp_rt clock. The header stores it (a store of YSCR_INPUT_STORE
 *   records, 4096 unless defined before the implementation, one per
 *   process) and pushes one SDL event of type yscr_input_event_type()
 *   (registered at the first open with SDL), its user.code the record's
 *   sequence number: a doorbell. yscr_poll() returns doorbells in SDL's
 *   stream like any event; ImGui and other SDL consumers see the stream
 *   unchanged (they ignore an event type they do not know). Then
 *       while (yscr_poll(&scr, &ev, &t)) {
 *           ImGui_ImplSDL3_ProcessEvent(&ev);                  // optional
 *           if (yscr_event_input(&scr, &ev, &in)) yrsp_feed(&rsp, &in);
 *       }
 *   yscr_event_input() gives a doorbell's own record (keyed by the
 *   sequence, so a doorbell decoded late, out of order or never does not
 *   shift any other) and converts SDL's keyboard, mouse, touch, pen and
 *   gamepad events through ysp/input.h's adapter, with the screen's raw
 *   keyboard state and the ysp_rt time. A bridged event keeps the
 *   producer's stamp; SDL's push time is never used for it.
 *   Synthetic events (v0.18.0). SDL makes mouse events from a pen or
 *   touch (which SDL_PEN_MOUSEID, SDL_TOUCH_MOUSEID) and touch events from
 *   a pen or mouse. yscr_event_input() drops them, so each physical
 *   action reaches a consumer once; desc.keep_synthetic keeps them,
 *   flagged YIN_SYNTHETIC, for a program that reads a tablet as a mouse.
 *   yscr_event_input_at(s, ev, t, out) converts an SDL event with the
 *   caller's time t in place of its stamp: a program's own SDL events (a
 *   simulated participant) take the same path as SDL's, on SIM too, where
 *   yscr_restamp() gives 0 and yscr_event_input() gives such events t 0.
 *   Order: one producer's events come in its push order. Against SDL's own
 *   events, a doorbell sits where SDL queued it, so the stream is arrival
 *   order to within one pump of SDL's queue; every event carries its
 *   time, and ysp/response.h reads times, not order.
 *   Overflow: a record nobody decodes stays until the store wraps; then the
 *   newest overwrites it (counted), and its doorbell, if decoded later,
 *   returns false and counts as lost. Overwriting the oldest, not refusing
 *   the newest, keeps a skipped doorbell from holding its slot forever.
 *   SDL's queue takes 65,535 events (measured); a doorbell it refuses is
 *   counted, its record kept, and yscr_poll() pushes it again, oldest
 *   first, when SDL's queue is empty, so it arrives late but arrives.
 *   begin() writes a YSCR_EV_INPUT_LOST ring record when the counts of
 *   overwritten records, refused doorbells or lost decodes move (u.u32[0]
 *   to [3]: overwritten, refused, lost, still waiting; totals);
 *   yscr_get_input_stats() reads them. yscr_push_input() is for any
 *   thread; yscr_poll() and yscr_event_input() for one thread.
 *   The gate (v0.22.0). A push reaches SDL only while a screen has SDL's
 *   video up: from the window part of open() to the last such close().
 *   Outside that, yscr_push_input() returns YSCR_ERR_CLOSED and stores
 *   nothing; yscr_input_stats.closed counts those. SDL's quit destroys
 *   the locks of its event queue and event watches, so the last close
 *   waits for the pushes in progress before SDL quits. A push reads the
 *   gate, counts itself busy, then reads the gate again before it enters
 *   SDL; only the second read admits it. A failed open closes the same
 *   way, so a device reader may push while open() runs.
 *   After the bound. The wait is at most 1 s (a push stuck in a caller's
 *   event watch must not hang close). When it runs out, SDL's quit would
 *   free the lock and the watch list the push still holds, so close
 *   leaves SDL's video up to the process's end: SDL is never quit again,
 *   no later close waits, yscr_input_stats.sdl_kept counts it and
 *   yscr_error() says so (after an earlier message, such as a failed
 *   open's reason or a refused close, cut at 255 characters). The next
 *   first screen up then drops every event in SDL's queue (the last
 *   session's), and an open with another desc.x_display is refused (SDL's
 *   video is up on the first one). That flush is once, and it also drops
 *   events pending for the caller's own SDL windows. On Windows the
 *   thread that started SDL stays SDL's main thread: after a close with
 *   the window thread kept SDL, that thread has ended, later opens with
 *   desc.window_thread AUTO take the window thread off
 *   (off(auto,sdl-video-up)), and ON is refused with a message that
 *   names the kept SDL. Not measured on Windows.
 *   Unsupported: close() from inside an SDL callback (an event watch or
 *   filter). The supported caller is the thread that owns the screen,
 *   outside any SDL callback. SDL runs a watch with its watch list's lock
 *   held, and a close there would quit SDL or destroy the window under
 *   that lock. Refused at entry, before close changes anything: a close
 *   on a thread inside a push (yscr_push_input() or the raw mouse
 *   reader's, a thread-local depth; the reader runs the caller's code
 *   only there). The screen stays open and valid, yscr_error() says so (it
 *   replaces any earlier message), yscr_input_stats.close_refused counts
 *   it, and a close on the owning thread later closes it. open() refuses
 *   the same threads (its failure closes): it clears the caller's handle,
 *   writes the error and returns false; nothing global changes. Not
 *   detected: a watch run by
 *   SDL_PumpEvents(), by a refused doorbell rung again from yscr_poll(),
 *   or by SDL's own events (depth 0). A close there is undefined.
 *   The first screen up drops the records and refused doorbells an
 *   earlier session left, which would else come back as this session's
 *   events, unless SDL was kept and a push is still inside. A push that
 *   finds no screen up is refused before it counts itself busy, so it
 *   does not look like one still inside.
 *   Measured (AC, the timing guard, a 320 x 200 window): 4 producer
 *   threads at about 1 kHz each, 8000 events, every one decoded once and
 *   in each producer's order, none lost; yscr_push_input() 1.9 to 2.6 us
 *   with a window (SDL_PushEvent calls the event watches and wakes the
 *   queue), yscr_event_input() on a doorbell 74 to 81 ns, the doorbell's
 *   whole poll and decode 410 to 424 ns (SDL_PollEvent pumps the window's
 *   messages). 70,000 pushes with no poll: SDL refused 4465 doorbells, the
 *   store kept the newest 4096 records, all decoded over the next 3
 *   frames, and 65,535 doorbells of overwritten records counted lost. Raw
 *   mice through the bridge: 30 of 30 injected moves, with SDL's keys in
 *   the same loop.
 *   Second key reports (v0.4.1). yscr_event_input() returns false for a
 *   second report of a key press, so every consumer of the loop above
 *   gets one press per key, not only ysp/response.h's collector. The rule,
 *   on keyboard events from SDL (either path) and from doorbells alike:
 *     - a key-down that is not an OS repeat, of the same key (scancode)
 *       as a key-down kept less than desc.key_dedup_ns (0 = 50 ms) before
 *       or after it, from the same keyboard or with either device 0 (the
 *       message path and injected input have device 0), is dropped;
 *     - after such a drop, the first key-up of that key that finds no
 *       kept key-down still down is dropped too, so the consumer sees one
 *       down and one up; the kept press's own key-up passes, whichever
 *       comes first, and a key-up is paired with a kept key-down of its
 *       own device before one with device 0;
 *     - a key-up with device 0 is dropped first where a press kept with a
 *       keyboard's id has a dropped report pending (v0.4.2): the kept
 *       press's own key-up has that id, so this one is the second
 *       report's, also while another keyboard holds the same key;
 *     - an OS repeat (YIN_REPEAT) passes: SDL's key state marks the second
 *       report of a held key so, and a consumer's held-key rule reads it;
 *     - a key-down with the same time, device and key as the one kept is
 *       that report decoded again and passes, so two calls on one SDL
 *       event give the event twice.
 *   Why 50 ms: the largest measured gap was 34.2 ms (518 virtual-key
 *   taps), and one finger does not press one key twice within 50 ms
 *   (stated, not measured here). The first report to arrive is kept, not
 *   the earliest stamp: SDL queues the raw report first, and the message
 *   report's stamp is tick-quantized (-0.1 ms is in the table). Each drop
 *   counts in yscr_get_input_stats() (key_doubles, key_double_ups) and,
 *   on a screen with desc.ring, writes a YSCR_EV_KEY_DOUBLE record for a
 *   dropped key-down: t_ns the dropped report's time, aux
 *   desc.display_index, u.i64[0] its time minus the kept report's (ns),
 *   u.u32[2] the scancode, u.u32[3] its device, u.u32[4] the kept
 *   report's device. The table holds the 16 keys pressed last, for the
 *   process (SDL's queue is one stream for every window); s NULL uses 50
 *   ms. desc.key_dedup_ns < 0 turns it off for that screen's calls:
 *   every report, as SDL gives it. yscr_key_filter() applies the same
 *   rule, and the same table, to an event that did not come from
 *   yscr_event_input() (your own adapter, a simulated participant); never
 *   call it on an event yscr_event_input() returned. SDL's own events,
 *   read by Dear ImGui or by SDL_PollEvent(), are not changed. Measured
 *   with the core test only: no key was injected through it in a window.
 *   Gamepads (desc.gamepads): open() starts SDL_INIT_GAMEPAD and opens each
 *   gamepad; yscr_poll() opens one on SDL_EVENT_GAMEPAD_ADDED and closes
 *   it on SDL_EVENT_GAMEPAD_REMOVED (so read events with yscr_poll(), not
 *   SDL_PollEvent()); close() closes them and stops the subsystem. Up to 8
 *   gamepads. A screen with no window (SIM) does not start it. The stamps
 *   of gamepad events depend on SDL's driver for the pad (XInput is
 *   polled; Raw Input, HIDAPI and GameInput are not) and were not
 *   measured. Off by default: open() starts SDL's video subsystem only.
 *   Text input (yscr_text_input): a text box needs SDL text input
 *   (SDL_EVENT_TEXT_INPUT, and SDL_EVENT_TEXT_EDITING for an input method's
 *   composition), which open() stops. yscr_text_input(s, true, x, y, w,
 *   h) starts it on the screen's window and puts the IME candidate window
 *   by the rectangle x, y, w, h (window pixels, the caret's line); false
 *   stops it. Call it again while on to move the rectangle with the caret.
 *   While it is on, keys go through the message path: their times are not
 *   the raw path's (see above), so a typed response is untimed. Each change
 *   of on or off writes a YSCR_EV_TEXT_INPUT ring record (t_ns the call,
 *   aux desc.display_index, u.u32[0] 1 on or 0 off, u.i32[1..4] x, y, w, h,
 *   u.u32[5] 0), and every flip planned while it is on has
 *   YSCR_FLIP_TEXT_INPUT in its record (not in the ring's mode word,
 *   which holds 10 flag bits). On a screen with no window (SIM) only the
 *   record and the flag change.
 *   The state is observed, not only commanded: another library can start
 *   text input on the window (Dear ImGui's SDL3 backend does, on whichever
 *   window has the focus; docs/imgui_probe.md measured its keys 11.4 ms
 *   late). flip_at() reads SDL_TextInputActive() and, when it differs from
 *   the last logged state, writes the same record with u.u32[5] 1
 *   (external; t_ns when flip_at() saw it, the rectangle 0) before it sets
 *   the flip's flag. A change between two flips is seen at the next one,
 *   so the flag can be a frame late; caps.raw_keyboard reads the state at
 *   once.
 *
 *   ---------------------------------------------------------------------
 *   ABORT (desc.abort_keys, yscr_request_abort, f.abort)
 *   ---------------------------------------------------------------------
 *   An abort asks the frame loop to stop; the header never stops it. Each
 *   abort is reported once: the next begin() returns YSCR_QUIT with
 *   f.abort (the reasons, ORed), f.abort_presses and f.abort_ns (the first
 *   one's time), and every other field of f 0. The begin() after that
 *   starts a frame again. The caller decides: save and close, or ask the
 *   operator and go on. The header calls no exit() and closes no window.
 *     YSCR_ABORT_KEY      the abort combination, Shift+Esc by default.
 *                           Esc alone does nothing, so a participant who
 *                           hits Esc does not end the session. A held key
 *                           is one press: repeats do not count
 *     YSCR_ABORT_CLOSE    a close request for a screen's window: the
 *                           close button, the taskbar, Task Manager's "End
 *                           task"
 *     YSCR_ABORT_ALT_F4   Alt+F4. The header sets
 *                           SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4 to "0" (at
 *                           default priority), so it is not a close request
 *     YSCR_ABORT_QUIT     SDL's quit event: Ctrl+C in the console, a
 *                           logoff, the last window closed (with CLOSE)
 *     YSCR_ABORT_REQUEST  yscr_request_abort(), from any thread: an
 *                           operator console, a response-box button
 *     YSCR_ABORT_PANIC    the panic released the display (PANIC, with
 *                           the window thread): from then on every
 *                           begin() reports it, and the program may only
 *                           close
 *   desc.abort_keys sets the combination: .key is an SDL keycode (0 =
 *   Esc); .mods are the YSCR_MOD_* that must be held (0 = Shift;
 *   YSCR_MOD_NONE = the key alone, for development; more modifiers held
 *   still count); .off turns the key off (the other reasons stay). There is
 *   one combination per process: open() refuses a desc that differs from
 *   an open screen's. The describe line says abort=shift+esc.
 *   The header sees each event as SDL queues it (SDL_AddEventWatch), so
 *   an abort counts although your code read the event first with
 *   yscr_poll() or SDL_PollEvent(). An SDL event filter that drops the
 *   event hides it. Reports of one press within 50 ms (SDL's two, INPUT,
 *   and the panic watchdog's) are one press. The aborts wait in a log of
 *   16 per process; a screen opened later does not see the earlier ones.
 *   A group reports an abort in every f[i], and no member begins a frame.
 *   The ring gets one YSCR_EV_ABORT record per abort, when begin()
 *   reports it: t_ns the press (or the request), aux desc.display_index,
 *   u.u32[0] the reason, u.u32[1] who saw it (1 the watchdog's hook, 2
 *   injected input, 4 SDL), u.u32[2] the key, u.u32[3] the modifiers,
 *   u.i64[2] when begin() reported it.
 *
 *   ---------------------------------------------------------------------
 *   PANIC (desc.panic): Shift+Esc 3 times when the program hangs
 *   ---------------------------------------------------------------------
 *   An abort works only while the frame loop calls begin(). A program that
 *   hangs in fullscreen leaves a fullscreen window, a switched display
 *   mode and the OS gamma ramp the header set. desc.panic arms a watchdog
 *   for that: a thread with a low-level keyboard hook (WH_KEYBOARD_LL),
 *   which sees the abort combination whatever the frame thread does. The
 *   hook passes every key on, so SDL still sees the same keys, and press 1
 *   is an abort either way.
 *   The rule: desc.panic_presses (0 = 3) presses within
 *   desc.panic_window_ns (0 = 2 s), with a window of this process in
 *   front (or the "Ghost" window Windows puts in front of a hung one after
 *   about 5 s, measured), and no abort reported by a begin() for
 *   desc.panic_grace_ns (0 = 10 s). A responsive loop reports press 1
 *   within a frame, so presses 2 and 3 are more aborts, and a program that
 *   saves after press 1 is not killed. A program outside its frame loop
 *   (loading, saving) for longer than the grace time looks hung.
 *   With the window thread (v0.10.0), the panic depends on who answers.
 *   While the window thread answers (its heartbeat is newer than 1 s),
 *   the panic releases the display and the process lives: the window
 *   thread minimizes every screen's window (SDL leaves fullscreen, which
 *   puts back a switched mode) and shows the cursor; the watchdog puts
 *   back the gamma ramps, writes YSCR_EV_PANIC with u.u32[1] 1 (released)
 *   and adds an abort with YSCR_ABORT_PANIC. The next begin() reports it
 *   with the presses (f.abort 0x21), and every begin() after that returns
 *   YSCR_QUIT with f.abort YSCR_ABORT_PANIC (WARNING=panic-released in
 *   the describe line): the program may only close. No call gets the
 *   session back, and open() refuses a window until every screen has
 *   closed. panic_fn does not run: the program saves after its next
 *   begin(). Why (decided 2026-10-26): the frame thread may only be
 *   waiting (MATLAB's pause, Python's input()), the window, the cursor,
 *   the mode and the gamma are what the operator needs back, and a false
 *   release costs a minimized window and an abort, not a session. Measured
 *   (examples/screen/abort.c): the release took 7.7 ms on the window
 *   thread, the program lived, and its next begin() reported 0x21 with 3
 *   presses. When the window thread does not answer (no heartbeat for 1
 *   s, or the release not begun within 1 s or not done within 5 s), the panic ends the process as
 *   follows; tests/adapt/screen_window_test.c and abort.c's "kill" case
 *   block the window thread to run that path.
 *   The end of the process, on the watchdog thread: it removes the hook,
 *   so no key of the session waits on it; writes a YSCR_EV_PANIC record
 *   to each armed screen's ring (t_ns the panic, u.u32[0] the presses
 *   needed, u.u32[1] 0, u.i64[1] the last report); puts back each gamma ramp the header set; calls
 *   desc.panic_fn(desc.panic_ctx) on a thread of its own, at most 1 s; and
 *   ends the process with TerminateProcess(YSCR_PANIC_EXIT_CODE = 99).
 *   Without the window thread (OFF) every panic ends the process so.
 *   Windows puts back a display mode the screen switched as the process
 *   ends (measured: 1.2 s after press 3, teardown included).
 *   ChangeDisplaySettingsExW from the watchdog was measured too: it waited
 *   over 1 s on the hung window and brought the mode back no sooner, so
 *   the watchdog does not call it.
 *   Not exit(): exit runs atexit handlers and DLL detach, which can wait
 *   on locks the hung thread holds, and only the end of the process takes
 *   down a window and a swapchain that a hung thread owns.
 *   What another thread can put back: the gamma ramps (GDI, by the
 *   display's name) and ring records. What it cannot: the window,
 *   fullscreen and the display mode (a call on a window, or a display
 *   change, waits for the hung thread; the end of the process ends them);
 *   the D3D11 device, ANGLE and
 *   SDL (not safe while the frame thread is inside them); data not yet
 *   written (panic_fn may save some, but runs while the frame thread holds
 *   what it holds, so it must take no lock the frame loop uses); hardware
 *   a trigger left set (panic_fn may reset it).
 *   When it is armed: DXGI_FLIP and COMPOSITION in fullscreen, on
 *   Windows; GLX_OML in fullscreen, on X11; METAL in fullscreen, on macOS
 *   (v0.16.0). A window has no ramp or mode to put back and its user has
 *   the desktop: the describe line says panic=idle(windowed); on SIM,
 *   CUSTOM and other platforms, panic=n/a. open() refuses desc.panic with
 *   abort_keys.off and with a key the hook cannot name (it takes Esc, F1
 *   to F12, a letter or a digit). The first armed screen's numbers hold
 *   until the last armed screen closes.
 *   Cost: while it is armed, every key of the session goes through the
 *   watchdog thread, which otherwise sleeps in GetMessage. Windows skips a
 *   hook that takes longer than LowLevelHooksTimeout (at most 1 s); this
 *   hook does a few compares and takes no lock the frame thread holds. A
 *   test hook that stalled for 1.5 s once was still called afterwards, so
 *   the header does not install it again. Keys on SDL's raw path were not
 *   stamped later with the hook armed (STATUS).
 *   Measured (examples/screen/abort.c; a window armed through a test
 *   seam, and fullscreen in a switched mode): see STATUS.
 *   X11 (GLX_OML, v0.17.0): the watchdog is a thread with its own X
 *   connection that selects XInput 2's raw key events (libxcb-xinput,
 *   loaded at run time) on X screen 0's root: they come whatever window
 *   has the focus, are not taken from it, and come while the frame thread
 *   hangs. They carry no modifier state, so the thread keeps its own from
 *   the modifier keys' presses and releases. A press counts while the
 *   input focus is one of the armed screens' windows (X has no ghost
 *   window). The panic writes the same ring records, puts back each ramp
 *   and mode the header changed (OS GAMMA: X keeps both after the process
 *   ends), calls panic_fn for at most 1 s, and ends with
 *   _exit(YSCR_PANIC_EXIT_CODE). Measured: 0.34 to 0.95 s from the third
 *   press to the end of the process with a mode to put back. Same rule,
 *   numbers and refusals as on Windows; with YRT_NO_THREADS open() refuses
 *   desc.panic. Wayland has no global key events: no panic there; the
 *   compositor undoes a dead client's fullscreen.
 *   macOS (METAL, v0.16.0). The frame loop owns the main thread, so a
 *   hung loop also stops the process's events: an NSEvent monitor needs
 *   the main thread and sees nothing then. The watchdog is a thread with
 *   its own run loop and a listen-only event tap (CGEventTapCreate at
 *   kCGAnnotatedSessionEventTap, key down and key up). It takes no key:
 *   SDL still gets each one. It counts a press only when the window server
 *   routes the key to this process (kCGEventTargetUnixProcessID), the
 *   counterpart of Windows' foreground check. The key is compared by its
 *   macOS key code (a position: the layout's scan code for a letter or a
 *   digit, from SDL at open). The main run loop takes the window thread's
 *   part: an observer on it stamps a heartbeat each time it runs (SDL's
 *   pump runs it), and a release is a function on the main queue
 *   (dispatch_async_f), which runs only when the main thread pumps. While
 *   the heartbeat is newer than 1 s, the panic asks for a release and
 *   waits up to 1 s for it to begin and 5 s for it to end, as on Windows:
 *   each METAL window leaves fullscreen and is minimized, the cursor
 *   shows, the gamma tables go back, YSCR_EV_PANIC u.u32[1] 1, and the
 *   next begin() reports 0x21, every later one 0x20. Else the process
 *   ends: the tap is turned off, YSCR_EV_PANIC u.u32[1] 0, the gamma
 *   tables go back, panic_fn gets up to 1 s on its own thread, and
 *   _exit(YSCR_PANIC_EXIT_CODE = 99), not exit() (atexit handlers can
 *   wait on locks the hung thread holds). The window server takes down
 *   the windows and the space of a process that ended. Permission: Input
 *   Monitoring for the program, or the terminal or app that runs it;
 *   open() fails with a message that names it when the tap is refused.
 *   Measured (tests/adapt/screen_metal_test.c panic and panic-post; M2
 *   Mac mini, macOS 27.0.1, 2026-11-05, unlocked): Shift+Esc posted to
 *   the HID tap 3 times, 300 ms apart, to a child whose main thread
 *   sleeps: exit code 99 17.0 to 25.5 ms after press 3 in a window (6
 *   runs), 24.1 to 29.6 ms in a fullscreen space (6 runs), and 23.4 to
 *   29.6 ms after a 7 s hang (the beach ball; 3 runs each); panic_fn ran
 *   each time. With the main thread pumping outside begin(), the release
 *   took 1.7 to 10.6 ms and the child lived; the window was minimized at
 *   the first ask in every run but one (a fullscreen space, in a locked
 *   session; begin() asks again). Presses routed to another
 *   process do not count. Not measured: keys pressed by hand (posted keys
 *   only), a switched display mode (METAL opens in the desktop's mode
 *   unless desc.mode names one).

 *
 *   ---------------------------------------------------------------------
 *   WINDOW ICON (desc.icon_rgba, desc.icon_sdl)
 *   ---------------------------------------------------------------------
 *   open() gives each window the header's own icon, Escher's impossible
 *   cube, drawn for this header (public domain, like the rest), at 16, 32
 *   and 48 pixels: SDL_SetWindowIcon with alternate images, so Windows
 *   takes the size its display scale needs. It is stored as a 5-color
 *   palette and runs of 4-bit indices (1312 bytes in all), decoded at
 *   open. desc.icon_rgba (icon_w x icon_h RGBA, top row first, 1 to 256 a
 *   side) sets yours; desc.icon_sdl keeps SDL's.
 *
 *   ---------------------------------------------------------------------
 *   DISPLAYS AND MODES
 *   ---------------------------------------------------------------------
 *   yscr_displays() and yscr_modes() list what SDL reports, the
 *   refresh as a rational (refresh_num / refresh_den Hz) and as a period.
 *   desc.mode all zero opens in the desktop mode and never switches. A
 *   desc.mode with any field set must match a mode yscr_modes() lists
 *   (a refresh is compared as a rational), or open() fails: there is no
 *   nearest-mode fallback. A matching mode other than the desktop's
 *   switches the display for the life of the screen. yscr_caps.mode is
 *   the mode read back from the OS after the switch. For a video at 23.976
 *   or 59.94 Hz, yscr_mode_multiple() finds the mode whose refresh is a
 *   multiple of it, and its error in ppm.
 *
 *   DISPLAY IDS (v0.24.0). SDL numbers the displays anew at each start of
 *   its video, and yscr_displays() without a screen starts it for the
 *   call. The header gives each display one id for the process: the id
 *   SDL gave it when a list first had it. yscr_displays(),
 *   yscr_get_display() and yscr_find_display() give that id, and
 *   open(), yscr_modes() and yscr_mode_multiple() take it. These ids are
 *   the header's: once SDL's video has started again, SDL refuses most of
 *   them, so give them to these calls, not to SDL. A current SDL id is
 *   taken too.
 *   The header remembers 32 displays (name and bounds each), not ids or
 *   lists. A list matches a display first by SDL's id of the moment, so a
 *   display whose bounds change while SDL's video runs keeps its id, and
 *   the header keeps the name and bounds of its last list; then, in a new
 *   start of SDL's video, by those (when two entries have them, the one
 *   seen last). open() lists the displays before a mode switch (display 0
 *   and a current SDL id too), and while any screen is open no list moves
 *   any display's remembered bounds: the switch, and the OS moving the
 *   other displays for it (Windows, macOS), end at close, so the displays
 *   keep their ids after the close and the next start. So a display keeps
 *   its id from list to list, except: a display whose name or bounds
 *   changed after its last list made while no screen was open, listed
 *   next in a new start of SDL's video (a desktop rearranged between
 *   experiments, or while a screen was open), gets a new id, and so does a
 *   display unplugged and plugged in again at other bounds; two displays
 *   with one name and one set of bounds (one model on two X screens) are
 *   told apart only by their order in SDL's list, so with one of them gone
 *   the other gets the first one's id; and a full table drops the display
 *   listed longest ago (never one a screen is open on).
 *   An id that is not current names only: the display a list in this
 *   start of SDL's video gave it to; else the display with exactly its
 *   name, bounds and order among such at its last list, when no other
 *   entry has that display (two entries at one key: the one a list gives,
 *   at every start). Everything else is refused: exact or refuse
 *   (the user's choice; earlier builds took a display by its name alone or
 *   by its bounds alone, and named the wrong monitor or relabeled one). So
 *   a display moved or resized between starts, a monitor replaced by
 *   another model, and a renamed display are refused; yscr_find_display()
 *   finds the display by its name (NAMING A DISPLAY), or list the displays
 *   again. A limit, not solved: with two displays of one name (two
 *   monitors of one model, or two unnamed displays of one size), an id
 *   follows the position, not the monitor. Two "DELL P2419H" at 0,0 (id
 *   1) and 1920,0 (id 2), and the operator makes the right one primary:
 *   at the next start open(1) opens the right monitor with no error and
 *   open(2) is refused. SDL gives no serial number, and a list then
 *   open(id) is always a new start, so a refusal for shared names would
 *   refuse every open by id on such a rig. After you rearrange such
 *   displays in the OS, list them again and choose by position.
 *   The refusal says which: the id's name and bounds, whether
 *   displays of that name are there now (then not "gone"), and the
 *   displays now. A resolve writes nothing. An id never given, or given
 *   before 32 other displays, fails with a message that says to list the
 *   displays again. yscr_modes() gives YSCR_ERR_ARG for both; no display
 *   is picked in an id's place. SDL names a display its driver gave no
 *   name by its id (the dummy driver's), a name that changes at each
 *   start: the header gives such a display the name "". The table has no
 *   lock: call yscr_displays(), yscr_find_display(), yscr_modes(),
 *   yscr_mode_multiple(), yscr_open() and yscr_close() (which lets go of
 *   the display's entry) on one thread at a time, as SDL's video asks
 *   (with the window thread, the header runs them there). A close whose
 *   window thread took the command and never finished it still lets go
 *   (the first step of the command); one that never reached the thread
 *   lets go on the caller's thread.

 *   NAMING A DISPLAY (v0.23.0). An SDL display id holds for one process
 *   only (SDL numbers the displays anew at each start of its video), so a
 *   file that says which display a rig uses (ysp/rigfile.h's monitor)
 *   holds its name, its desktop bounds, or both. yscr_find_display()
 *   gives the one display that has every field given, name exactly and
 *   all four bounds; no display or several is YSCR_ERR_ARG, with the
 *   displays listed in the message. A near match (the name at other
 *   bounds) is refused, not taken: the operator corrects the file or the
 *   arrangement. The name alone holds when the displays are of other
 *   models; the bounds alone tell two of one model apart on one X screen
 *   or desktop. Each X screen's displays start at 0,0: on the Linux
 *   desktop here, with two X screens of one 1920x1080 monitor each, both
 *   displays are at 0,0 1920x1080, so the bounds alone match two. On X11
 *   (the GLX build), when the fields match more than one display, the
 *   matches on $DISPLAY's X screen are tried alone: one there is taken,
 *   because a process opens only on that screen (MULTIPLE DISPLAYS). So
 *   the bounds alone, or two monitors of one model on two X screens, name
 *   the one on $DISPLAY's screen. That needs the RandR walk to give SDL's
 *   list (below); without it, several matches are refused. More than 64
 *   displays are refused, not cut, so a match past the cut cannot hide.
 *   On X11, yscr_displays() gives each display's X screen as
 *   yscr_display_info.x_display (":0.1"), and the refusal lists it ("on
 *   :0.1"), when the walk gives SDL's list.
 *   THE DISPLAY USED (v0.23.0). After the window is made, open() reads the
 *   display it is on: yscr_get_display() gives it (id, name, bounds,
 *   desktop mode, primary, and on GLX_OML x_display), and the describe
 *   line says sdl_display='<name>'(id=<id>,<x>,<y>,<w>x<h>), with
 *   ,x_display=<host:N.k> before the ")" on GLX_OML, so a log or a data
 *   file says which display ran, not only the id asked for; two monitors
 *   of one model at one set of bounds on two X screens differ only by
 *   x_display ("" where the RandR walk does not give SDL's list, as in
 *   yscr_displays()). A fullscreen
 *   window on another display than the one asked for fails open(); a
 *   window (desc.windowed) that the window manager put on another one
 *   opens, and the describe line says WARNING=window-on-other-display.
 *   Where the check can fail: on GLX_OML, open() takes the display on
 *   the window's X screen (from the RandR walk) that holds the window's
 *   center (the one asked for first, for clones), the center read from
 *   the X server (xcb_translate_coordinates() to the root, on a
 *   connection of the header's own to SDL's display string, so a $DISPLAY
 *   changed after SDL's video started does not matter). open() waits for
 *   the window to be mapped (SDL_SyncWindow), a window too, so it has a
 *   place to read. SDL_GetWindowPosition() is no source
 *   for it: SDL 3.4 gives a fullscreen window the origin of
 *   SDL_GetDisplayForWindow()'s display, the answer being checked. On the
 *   other backends it is
 *   SDL_GetDisplayForWindow(): with a mode switch, SDL gives the mode's
 *   display, which is the one asked for, so the check cannot fail; in the
 *   desktop mode, SDL gives the first display in its list that holds the
 *   window's position. SDL's answer on X11 was wrong: every X screen's
 *   root starts at 0,0, and from :0.1 with no primary output on screen 1,
 *   SDL named screen 0's display for a window on screen 1, and open()
 *   failed (docs/screen.md, "The display a run used").
 *
 *   ---------------------------------------------------------------------
 *   MULTIPLE DISPLAYS
 *   ---------------------------------------------------------------------
 *   One yscr_screen per display (desc.display), each with its own device,
 *   context, swap path, grid and records; desc.display_index tells their
 *   records apart. yscr_begin_group() and yscr_flip_group_at() run a
 *   frame on all of them from one thread: a DXGI wait is a kernel object,
 *   so waiting on each in turn costs the longest wait, not the sum. Two
 *   displays that flip together is a claim about hardware: only genlock
 *   on a workstation GPU makes it, and two photodiodes measure it. The
 *   group calls do not synchronize anything; each record has its own onset.
 *   On X11 (GLX_OML), separate X screens (Zaphod, one output each: the
 *   setup rig_spec.md 4.2 recommends for a stimulus display beside an
 *   operator display) take one process per X screen: SDL 3 opens $DISPLAY
 *   and puts every window on that screen, even for a display it lists on
 *   another (measured). desc.x_display (":0.1") sets DISPLAY before SDL's
 *   video starts; a second screen in the process asking for another X
 *   screen is refused. v0.23.0: SDL does not say which X screen a display
 *   is on, so open() walks RandR in SDL's own order (the default screen's
 *   primary output, then each screen's outputs that are not disconnected
 *   and have a CRTC) and takes the walk only when it gives SDL's list,
 *   display for display by bounds. A desc.display on another X screen
 *   than $DISPLAY's is then refused before the window is made, and the
 *   message names the desc.x_display for it (":0.0"); before, the window
 *   opened on $DISPLAY's screen while SDL reported, and switched the mode
 *   of, the display asked for. desc.display 0 is the first display on
 *   $DISPLAY's screen (SDL's primary may be on another when that screen
 *   has no primary output), and open() fails when $DISPLAY's screen has
 *   none that SDL lists (its output disconnected). Without RandR, or with
 *   SDL_VIDEO_DISPLAY_PRIORITY set (it reorders SDL's list), open() goes
 *   on as before. Measured with two processes, one per X screen: both
 *   1200 of 1200 tier 1 at once; a GL program opening or closing on the
 *   other X screen cost the running one a frame (open 1, close 2
 *   vblanks), so start the operator program first. One window per output
 *   of one X screen was not measured.
 *
 *   ---------------------------------------------------------------------
 *   VARIABLE REFRESH
 *   ---------------------------------------------------------------------
 *   A capability, never a default. yscr_caps.vrr_capable reports whether
 *   DXGI allows tearing presents, which a variable-refresh panel needs and
 *   which does not prove the panel has it. desc.vrr makes open() fail:
 *   v0.1 does not run variable refresh, which needs the photodiode
 *   interval sweep and the luminance-versus-interval sweep on that panel
 *   first. The header always presents with a sync interval of 1 and never
 *   with tearing. A driver that varies the refresh on its own shows up as
 *   off-grid times (YSCR_FLIP_GRID_UNSTABLE) and as a warning in the
 *   describe line; once most times are off the grid, the grid follows
 *   them (THE GRID).
 *   METAL (v0.13.0) refuses to open on a display in a variable refresh
 *   mode (ProMotion, Adaptive-Sync), for the reason it refuses desc.vrr:
 *   the core's fixed grid would be wrong for every flip, and on macOS the
 *   panel varies the interval without being asked. It reads the window's
 *   NSScreen minimumRefreshInterval and maximumRefreshInterval at open;
 *   more than 0.1% apart is a variable mode, and the
 *   message says how to set a fixed rate (System Settings > Displays >
 *   Refresh Rate). Both are in the describe line (refresh_interval=). A
 *   mode change or a move to another screen while open is not watched.
 *   caps.vrr_capable stays false on METAL. No ProMotion or variable-mode
 *   display has been tested: the refusal is checked through a test seam.
 *
 *   ---------------------------------------------------------------------
 *   SYNC GUARD
 *   ---------------------------------------------------------------------
 *   A driver panel can force vsync off for every program: AMD Software
 *   "Wait for Vertical Refresh: Always off", NVIDIA Control Panel
 *   "Vertical sync: Off", Intel Graphics "Vertical Sync: Speed", and on
 *   Linux Mesa's vblank_mode=0. Whether a panel overrides a flip-model
 *   Present(1) is not measured (docs/screen.md, "Driver-forced vsync
 *   off"). If one does, frames tear or are discarded, and the onsets are
 *   not measurements. The guard looks at every flip that has an OS time
 *   (after open's black frames, and not while the window is occluded) for
 *   evidence that is impossible under vsync:
 *     - same refresh: its vblank count is not after the previous flip's,
 *       or its time is less than half a period after it;
 *     - no wait: it flipped in the refresh its present call was made in
 *       (the count is not after the count at the call, and the time is
 *       before the call: DXGI's count lost vblanks while frames were
 *       held, so it can be one behind the grid's count at the call);
 *     - torn: its time is more than a quarter period before the vblank
 *       its count names, on the grid it was planned with.
 *   It fires when 32 of the last 64 such flips have evidence (FLIPS), or
 *   when, over a block of at least 64 refreshes between such flips, more
 *   presents completed (shown, estimated or skipped) than the refreshes
 *   plus 8, the frames that can be in flight (RATE). The rate catches a
 *   driver that discards frames without tearing: their statistics are
 *   missing, so they complete as ESTIMATED and look shown.
 *   Legitimate cases give no evidence: a held frame or a drop shows fewer
 *   frames than refreshes; COMPOSITION's present at a time and the SIM
 *   backend show each frame on a vblank of its own after its present;
 *   DXGI's off-grid times of held frames (GRID_UNSTABLE) gave a torn
 *   flip now and then, never many in a row. One stale count or
 *   jittered time is one flip of 32. tests/adapt/screen_test.c plays a
 *   forced-off driver four ways (each fires) and the legitimate paths
 *   (none fires). On this laptop's DXGI_FLIP, with load, misses and held
 *   frames, at most 3 of 64 flips had evidence; on COMPOSITION, none
 *   (docs/screen.md, "Driver-forced vsync off").
 *   When it fires, once per open: the screen is untimed. Every record
 *   from the flip that fired it on carries YSCR_FLIP_UNSYNCED and tier 3
 *   (so desc.min_tier flags it, and caps.worst_tier is 3). The ring gets
 *   one YSCR_EV_UNSYNCED record; the describe line says
 *   WARNING=not-vsynced(driver-setting?); yscr_sync_check() returns the
 *   rule, the frame, the evidence counts and a message to show the
 *   operator. The run goes on: only the caller knows what to do with its
 *   trials. Limit: a driver that tears but reports the next vblank's
 *   count and time gives no evidence; examples/screen/sync_check.c shows
 *   tearing to the eye.
 *
 *   ---------------------------------------------------------------------
 *   PARAMETERS
 *   ---------------------------------------------------------------------
 *   yscr_params() returns a table of the desc fields a designer sets:
 *   name, type, range, the value a zero field means, unit, one line of
 *   text and, for an enum, its values: "name=value" pairs joined by ',',
 *   in value order. A name is the C constant's suffix in lower case
 *   ("dxgi_flip" is YSCR_BACKEND_DXGI_FLIP, "top_left" YSCR_TOP_LEFT).
 *   backend lists every yscr_backend; open() refuses the stubs (BACKENDS).
 *
 *   ---------------------------------------------------------------------
 *   MEMORY AND THREADS
 *   ---------------------------------------------------------------------
 *   The handle holds everything; nothing is allocated after open(), and
 *   the frame loop makes no allocation of its own (measured: 0 C runtime
 *   heap calls from the header in a debug build). The handle is about 22
 *   KB, most of it the code rows and the depth evidence. One thread calls
 *   begin, flip and the rest for a screen, so every call on a screen that
 *   fails writes yscr_error() before it returns its code. The calls for
 *   any thread take no screen (yscr_push_input(), yscr_request_abort()). open() and close() of different
 *   screens must not run at the same time, because ANGLE's libEGL is
 *   loaded once per process and never unloaded, and the window thread
 *   takes one command at a time. The threads open() starts: once per
 *   process, the window thread (WINDOW THREAD) for the first screen with a
 *   window, which the last such close() stops; the trigger worker
 *   (TRIGGERS) when desc.n_triggers > 0, which close() stops; on
 *   COMPOSITION the idle-wake waiter (BACKENDS), which close() stops; once
 *   per process, the raw mouse reader (INPUT) and the panic watchdog
 *   (PANIC), which the last screen that uses them stops. The abort state
 *   is one per process (ABORT). Raise the frame thread with
 *   yrt_thread_elevate() before open. On Linux the threads the GL driver
 *   makes in open() then inherit its SCHED_FIFO (measured: Mesa's
 *   command-submission, shader compiler and driver threads; ysp/rt.h,
 *   INHERITED POLICY), which cost no frame in the runs of STATUS.
 *
 *   ---------------------------------------------------------------------
 *   BUILDING
 *   ---------------------------------------------------------------------
 *   Link SDL3 (3.2 or later; on X11, 3.4.18 or later, BACKENDS); with
 *   CMake, find_package(SDL3) and link SDL3::SDL3. The implementation
 *   includes <SDL3/SDL.h>, and on Windows <d3d11_1.h> and <dxgi1_5.h> from
 *   the Windows SDK or MinGW-w64. It links nothing else: d3d11.dll,
 *   dxgi.dll, user32.dll and libEGL.dll are loaded at run time, and on
 *   Linux libX11.so.6, libGL.so.1, libxcb.so.1 and libxcb-present.so.0
 *   (dlopen; link -ldl on glibc before 2.34), and when a fullscreen screen
 *   takes the ramp or arms the panic, libxcb-randr.so.0 and
 *   libxcb-xinput.so.0 (without them the describe line says
 *   os_gamma=unreadable(...) and open() refuses desc.panic). No X11, GL
 *   or xcb header is needed to compile. It does not include SDL_main.h, so your main() is
 *   yours. Put libEGL.dll and libGLESv2.dll from an ANGLE build beside the
 *   program, or name their directory in desc.angle_dir or YSCR_ANGLE_DIR.
 *   Link libm on Linux, and include ysp/screen.h (or ysp/rt.h) before any
 *   system header in the implementation file: ysp/rt.h sets the
 *   feature-test macro that glibc reads at the first one.
 *   Under Emscripten link SDL3's port and suspend the frame loop:
 *       emcc -O2 -sUSE_SDL=3 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 \
 *            -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536 -DYRT_NO_THREADS ...
 *   (-sJSPI in place of -sASYNCIFY where every target browser has JSPI;
 *   examples/web/build.sh has the demos' flags and docs/web.md the sizes).
 *   Define YSCR_NO_SDL to build without SDL: the core, SIM and CUSTOM
 *   only, with no window, no input and no GL. tests/adapt/screen_test.c
 *   builds this way.
 *   Define YSCR_API to change the linkage of every function.
 *   Hot paths carry ysp/rt.h's instrumentation macros: zones yscr.begin,
 *   yscr.wait, yscr.pump, yscr.stats, yscr.flip, yscr.patch,
 *   yscr.present and yscr.hold; a frame mark when a flip's record
 *   completes; plots of the residual and the depth.
 *
 *   LICENSE: public domain / MIT-0, see end of file.
 *
 *   ---------------------------------------------------------------------
 *   CHANGELOG
 *   ---------------------------------------------------------------------
 *   v0.24.2 - The waits read the clock before the look that decides
 *          (ysp/eye.h 0.10.0's rule; docs/screen.md, "The clock before the
 *          look"). Each looked, then read the clock, so a caller stalled
 *          between the two gave up on what came in the stall:
 *          yscr_wait_flip() and close() estimated flips that completed in
 *          the stall; GLX_OML's open refused with "no Present event for a
 *          swap" (and its UST check failed by the stall), and its frame
 *          wait called a shown flip OCCLUDED; the last close of the input
 *          bridge kept SDL up for a push that left in the stall; the
 *          settle at open failed past st_max (and a strict open with it)
 *          on a run that the flips in the stall settled (now a run whose
 *          last statistics come just after st_max settles, with st_ns
 *          past st_max, and a failed run's condition can come from flips
 *          drained after the cap; a strict settle that fails after the
 *          late look's slot wait timed out does not wait again); on
 *          Windows, COMPOSITION's wait called a present OCCLUDED and gave
 *          YSCR_ERR_TIMEOUT for a buffer freed in the stall (not built
 *          here). A clock past the end now gets one more look: no clock
 *          read is added where the first look finds the result, so the
 *          frame loop's cost is the same (SIM, 200,000 frames: wait_flip
 *          116 ns median before and after; a GLX_OML fullscreen open,
 *          463 to 500 ms before and after). No API or layout change.
 *   v0.24.1 - The list of displays in a refusal message bounds the
 *          name's length in its format, so MinGW GCC at -O2 -Werror
 *          (-Wformat-truncation) builds the header. No change in
 *          behavior: a name is at most 63 bytes.
 *   v0.24.0 - Display ids (DISPLAY IDS): one id per display for the
 *          process, the one SDL gave it at the first list that had it, in
 *          yscr_displays(), yscr_find_display() and yscr_get_display(),
 *          also while a screen is open and after a mode switch at open
 *          (open() lists the display before the switch, for display 0 and
 *          a current SDL id too). These are the header's ids: SDL refuses
 *          most of them after its video starts again, so they are not for
 *          SDL calls. v0.23.0 gave new ids at each list without a screen
 *          and kept the last 16: on 2 displays an id from 8 lists back
 *          named nothing, and open() failed with SDL's "Invalid display".
 *          The header keeps up to 32 displays by name and bounds (those of
 *          the last list that had each, made while no screen was open),
 *          not one entry per id. An id that is not current names the
 *          display a list in this start gave it to, or the one with exactly
 *          its name, bounds and order that no other entry has; else it is
 *          refused (exact or refuse): a display moved or resized between
 *          starts, a replaced monitor and a renamed display are refused,
 *          and yscr_find_display() finds them by name. The v0.10.4 rule
 *          took the one display at an id's bounds, then by name: a swap of
 *          two displays or a new primary at 0,0 moved an id to the other
 *          monitor. Now that holds only for displays of one name (two of
 *          one model): an id follows the position, not the monitor, a
 *          limit (DISPLAY IDS). The refusal names the id's display, says whether
 *          displays of that name are there now, and lists the displays. A
 *          display SDL names by its id (no name from its driver) has the
 *          name "". yscr_presenter_open.display is SDL's id of the display
 *          asked for, resolved before the window is made. GLX_OML's
 *          refusal of a display on another X screen names the id given.
 *          Messages and names cut to their buffers end at a UTF-8
 *          character's end (ysp-vis raised UnicodeDecodeError on a cut
 *          one). No
 *          public struct changes; yscr_screen gains a 4-byte field
 *          (disp_held): 26,736 bytes on x86-64, arm64 and Windows x64 (in
 *          padding; measured here on x86-64, GCC 12.2), +4 bytes on i386.
 *   v0.23.0 - Which display (DISPLAYS AND MODES): yscr_find_display() and
 *          yscr_find_display_in() find the one display with a name, desktop
 *          bounds or both (NAMING A DISPLAY; ysp/rigfile.h 0.13.0's
 *          monitor); yscr_get_display() and the describe line's
 *          sdl_display= say which display the window is on (THE DISPLAY
 *          USED). A fullscreen window on another display than the one
 *          asked for fails open(); a window opens with
 *          WARNING=window-on-other-display. On X11, several matches are
 *          narrowed to $DISPLAY's X screen; GLX_OML finds the window's
 *          display from the RandR walk and the window's center as the X
 *          server gives it, not SDL_GetDisplayForWindow();
 *          yscr_display_info.x_display (appended) and the describe line's
 *          x_display= say the X screen.
 *          GLX_OML (MULTIPLE DISPLAYS): a
 *          desc.display on another X screen than $DISPLAY's is refused,
 *          the message naming the desc.x_display for it (v0.22.0 opened
 *          on $DISPLAY's screen and reported the other); desc.display 0 is
 *          the first display on $DISPLAY's screen, and open() fails when
 *          that screen has none that SDL lists. yscr_screen grows (disp,
 *          disp_other). The describe line has one more field after mode=.
 *   v0.22.0 - The input bridge's gate (INPUT, "The input bridge";
 *          docs/screen.md, v0.22.0): yscr_push_input() reaches SDL only
 *          while a screen has SDL's video up, else YSCR_ERR_CLOSED with
 *          nothing stored, and the last such screen's close waits up to
 *          1 s for a push in progress before SDL quits. SDL's quit
 *          destroys the locks of its queue and event watches, and a
 *          failed open closes too: a device reader that pushed during
 *          a failed open (the player opens its VPixx and box devices
 *          before the screen) met that quit. The first screen up drops
 *          the records and refused doorbells an earlier session left.
 *          When the wait runs out, SDL's video stays up to the process's
 *          end, yscr_error() says so, and the next session's first open
 *          flushes SDL's queue once. close() inside an SDL callback is
 *          unsupported; inside a push (yscr_push_input() or the raw
 *          mouse reader's) close() refuses at entry and changes nothing,
 *          and open() clears the handle and returns false. A kept SDL's
 *          message follows any earlier one in yscr_error(); on Windows a
 *          later open with desc.window_thread ON is refused, naming the
 *          kept SDL. yscr_input_stats grows by closed (pushes refused
 *          YSCR_ERR_CLOSED), sdl_kept (closes that kept SDL up) and
 *          close_refused: a minor version. A push costs 7.9 ns more
 *          (27.5 against 35.3 to 35.4 ns on the seam).
 *   v0.21.0 - SUB-FRAMES (docs/dpx.md; docs/screen.md, v0.21.0): the
 *          caller's sub-frame layout, yscr_subframes (n up to
 *          YSCR_MAX_SUBFRAMES 12, a rectangle, channel, onset and length
 *          each, the period and the latency), by yscr_set_subframes(),
 *          read by yscr_subframes_get(); yscr_subframe_onset() gives a
 *          record's sub-frame onsets. The period is checked against the
 *          measured one: over 1% refused, over 200 ppm a describe
 *          warning and a flag in YSCR_EV_SUBFRAMES (18). yscr_record's
 *          reserved_ becomes subframes and subframes_gen (the size stays
 *          80 on x86-64). Flip hooks unchanged.
 *   v0.20.0 - An extension phase (docs/filly_probe.md, section 5):
 *          YSCR_PHASE_EXTENSION (6) for a renderer extension's CPU time
 *          on the frame thread, which yscr_mark() takes; the filly probe
 *          had to charge it to _SCRIPT. YSCR_N_PHASES is 7: the
 *          indices 0 to 5 are unchanged; yscr_record.code_risk moves 4
 *          bytes and the size stays 80 on x86-64 (the phase takes what
 *          was tail padding). The ring's FLIP event has no room for it and
 *          carries phases 0 to 5 as before. yscr_mark() still ignores
 *          _GPU and phases out of range.
 *   v0.19.0 - Linux X11 key tiers by stamp (docs/examples_findings.md,
 *          B7): caps.os_input_stamps is true while the X11 hook reads a
 *          keyboard's evdev node, and yscr_event_input() then sets
 *          yin_sdl_ctx.os_stamps and gives a key with the kernel's time
 *          that time in t_os, so it takes ysp/input.h v0.7.0's kernel
 *          entry; keys with the X server's or SDL's time get tier 3 on the
 *          event. All keys got tier 3 before. yscr_poll() gives a key with
 *          the kernel's time exactly (it rounded to 1 us through SDL's
 *          ticks). INPUT: why fast uinput clicks did not reach SDL
 *          (B8): Xorg's libinput debounces them, measured. Needs
 *          ysp/input.h v0.7.0.
 *   v0.18.0 - Input, from the task examples (docs/examples_findings.md):
 *          desc.keep_synthetic: yscr_event_input() keeps the events SDL
 *          makes from another device (a tablet's mouse events), flagged
 *          YIN_SYNTHETIC; it dropped them with no switch.
 *          yscr_event_input_at(s, ev, t, out): the same conversion with
 *          the caller's time, so a program's own SDL events take the
 *          screen's path on SIM too (yscr_restamp() is 0 there). The
 *          describe line on Linux X11 counts the raw mouse reader:
 *          raw_mice=reports(nodes n, unfocused n, syn_dropped n). The
 *          comments that said raw mice are Windows only (INPUT, the desc,
 *          the parameter table) name Linux X11 and macOS too; INPUT gives
 *          SDL's X11 button stamps as measured with XTEST. A new desc
 *          field (in padding: the size and the other offsets stay) and a
 *          new field in yscr_screen.
 *   v0.17.0 - Linux X11, numbered v0.8.0 on its branch and v0.11.0
 *          after its merge over v0.8.0 to v0.10.4, measured there, and
 *          merged over v0.11.0 to v0.16.1 (STATUS):
 *          YSCR_BACKEND_GLX_OML (BACKENDS), and AUTO picks it
 *          in an X session. SDL3 makes the window; the header makes a GL ES
 *          3.0 GLX context on its own X connection, holds each frame with
 *          glXSwapBuffersMscOML's target vblank (native_target), and takes
 *          each flip's vblank, time and path from the Present extension's
 *          CompleteNotify events on a second connection. It clears Mesa's
 *          _VARIABLE_REFRESH and refuses a swap interval that is not 1
 *          (vblank_mode=0). Key events take the kernel's evdev time when
 *          the keyboard's node is readable, else the X server's (INPUT,
 *          "X11 key times"), not SDL's, which is the next frame's pump.
 *          libX11, libGL and libxcb are loaded at run time; nothing X11 or
 *          GL is needed to compile. The describe line warns on SDL older
 *          than 3.4.18 (an X error race in SDL that ends the process,
 *          docs/screen.md). desc.x11_override_redirect (opt-in): a
 *          fullscreen window a compositor leaves alone, with the focus.
 *          OS GAMMA and PANIC on X11: the CRTC ramp to identity at open,
 *          the user's ramp and a desc.mode switch put back at close, at
 *          exit() and by the panic watchdog (XInput 2 raw keys on its own
 *          connection), because X keeps both after the process ends.
 *          desc.x_display: the X screen of a process's screens (one per
 *          process: SDL 3 drives one X screen). desc.raw_mice on Linux
 *          X11: evdev mice with kernel times and SDL's ids (INPUT).
 *          On GLX_OML the copy path (a window) is depth
 *          1: X11's Present copies on the next vblank (DEPTH's table gave
 *          it DWM's 2). New enum values and desc fields; nothing changes on Windows,
 *          macOS or the web.
 *   v0.16.1 - METAL's raw mouse reader drops empty and stale values:
 *          IOKit called back with relative elements at 0 dated their last
 *          change (the wheel's 12 to 44 s back), and the reader made
 *          reports of the past of them, or kept one dated the last report
 *          before a pause (up to 72 ms late). A relative 0 is dropped as
 *          empty; a value dated before the reader's start, or before the
 *          newest stamp taken from its device, as stale; both counted
 *          (raw_mice= in the describe line). The report rate and the
 *          stamp, measured: INPUT.
 *   v0.16.0 - METAL gets the four features that were Windows only: the
 *          panic watchdog (PANIC: a listen-only event tap on a thread of its
 *          own, the main run loop's heartbeat, the release on the main
 *          queue, else _exit(99)), raw mice (INPUT: an IOHIDManager on a
 *          thread of its own, IOHIDValue time stamps), the OS gamma ramp
 *          (OS GAMMA: the display's transfer table) and the code risk state
 *          (CODES: EDR, the layer's colorspace, the mode against the
 *          panel's native pixels; STATE_UNKNOWN cleared when each was
 *          read). The layer's colorspace is set to nil: SDL's came tagged
 *          sRGB, so ColorSync converted every value to the display's
 *          profile. yscr_poll()'s time on METAL is the NSEvent time
 *          yscr_event_input() gives. Both need Input Monitoring. No struct
 *          or table changes; the minor bump is for the colorspace, which
 *          changes the values shown.
 *   v0.15.0 - METAL: yscr_event_input() gives keys, modifier keys and
 *          mouse buttons NSEvent.timestamp in place of SDL 3.4's Cocoa
 *          stamp, which is late by a per-process offset (INPUT). A local
 *          NSEvent monitor, one per process, writes a ring of 64 entries
 *          (no allocation per event); SDL events pair with their NSEvents
 *          by SDL's own offset arithmetic, and keep SDL's stamp, tier 3,
 *          where none fits. yscr_caps gains os_input_stamps (a bool in the
 *          padding after raw_keyboard: no offset or size changes, a layout
 *          change all the same); the describe line adds os_stamps=. Needs
 *          ysp/input.h v0.5.0 (yin_sdl_ctx.os_stamps, t_os).
 *   v0.14.1 - METAL's first open in a process takes its period from
 *          CADisplayLink as the later opens do: the first callback's
 *          timestamp, off the grid in a process's first windowed open (15.8
 *          to 25.2 ms before the second, 5 of 5 processes), is left out, so
 *          the open no longer fell back to CVDisplayLink with callbacks in
 *          hand. A CADisplayLink whose steps are off its duration is named
 *          (cvdisplaylink-link-off-grid). The constants' comments rest on
 *          the clean timing session (no Screen Sharing); no constant
 *          changed: a fullscreen space's shorter queue does not reach two
 *          frames in flight.
 *   v0.14.0 - METAL needs macOS 14 (Sonoma) or later, ysp's floor: on an
 *          older system open() fails with a message that names the floor
 *          (NSProcessInfo isOperatingSystemAtLeastVersion:, read once),
 *          where an open on macOS 12 or 13 succeeded before. The guards for
 *          older systems are gone (respondsToSelector: before CADisplayLink
 *          and NSScreen's refresh intervals). CVDisplayLink stays, only for
 *          a CADisplayLink that gives no callback in 250 ms, as with the
 *          display asleep: measured asleep, it is the one source with the
 *          display's period. The describe line names the source and why:
 *          period=...ns(cadisplaylink), (cvdisplaylink-no-callback) or
 *          (mode-no-display-link).
 *   v0.13.1 - METAL's period at open comes from CADisplayLink's
 *          timestamps (macOS 14 and later), not CVDisplayLink's nominal
 *          period, which stays as the fallback; caps.mode's refresh is then
 *          1e9 / period. The describe line names the source.
 *   v0.13.0 - METAL refuses to open on a display in a variable refresh
 *          mode (NSScreen's minimum and maximum refresh intervals more
 *          than 0.1% apart): an open that succeeded before now fails, with
 *          a message that names the fix. The intervals are in the describe
 *          line (VARIABLE REFRESH).
 *   v0.12.0 - METAL's constants from the probe's timing session: target
 *          the planned vblank minus half a period (was a quarter); two
 *          frames in flight (one showed every other vblank); a 2 ms margin
 *          before a vblank, through the new caps.margin_ns (yscr_caps'
 *          layout changes; the core takes the larger of its own and the
 *          presenter's); tier 2 for a shown flip (was 3); a target more
 *          than 0.5 s ahead held until it is near. The last frame's code
 *          read-back is checked at close.
 *   v0.11.0 - YSCR_BACKEND_METAL (macOS; AUTO there): a header-owned
 *          CAMetalLayer, ANGLE drawing into the drawable's IOSurface, an
 *          MTLSharedEvent between ANGLE's queue and the header's, onsets
 *          from presentedTime (BACKENDS). desc.color_depth (0, 8 or 10;
 *          10 on METAL only) and yscr_presenter_open.color_depth: struct
 *          layouts change. The target lead, the depth and the tier are
 *          unmeasured constants (tier 3). Objective-C through objc_msgSend
 *          from C, nothing linked, as ysp/video.h's AVFoundation backend.
 *   v0.10.4 - COMPOSITION closes the 5 events its open got (the
 *          presentation manager's statistics and lost events, the 3
 *          buffers' available events): each open and close left 5 handles.
 *          An id from yscr_displays() names its display after SDL's video
 *          starts again (SDL numbers the displays anew each time, so an id
 *          listed with no screen open was invalid at the next call or
 *          open). x86: the 64-bit atomic stores use compare-exchange
 *          (MSVC x86 has no InterlockedExchange64), and COMPOSITION
 *          refuses x86 as it refuses ARM64. A test hook makes the case of
 *          no free buffer after a present happen (YSCR__COMP_IS_AVAILABLE).
 *   v0.10.3 - GL STATE between frames, COMPOSITION: after a present the
 *          shown buffer stayed framebuffer 0, and a draw into it between
 *          flip() and the next begin() (ygfx_prime()) waited until a newer
 *          present or a covered window released it: more than 90 s in
 *          front. flip() now leaves a buffer that no present holds bound
 *          (one that is free; none free: no surface). See STATUS.
 *   v0.10.2 - FOREGROUND, the next screen: with the window thread, the
 *          second and later screens that one process opened after a
 *          close got no foreground in a window (refused: the window opened
 *          behind, and where another window covered it every record was
 *          OCCLUDED at tier 3), and fullscreen only by a forced raise.
 *          Windows let the thread that had the foreground window raise
 *          the next one, and the window thread ends at the last close.
 *          close() now calls AllowSetForegroundWindow for its own process
 *          while the screen has the foreground. Measured: STATUS.
 *          Found by the ysp-vis real-window tests.
 *   v0.10.1 - THE GRID after a gap: when no OS time came for 0.5 s, the
 *          first begin() anchors the grid on DWM's vblank time, so the
 *          records after a wait between trials are not GRID_UNSTABLE.
 *          Measured (docs/screen.md, "The grid after a gap"): gaps of 5 to
 *          60 s, COMPOSITION and DXGI_FLIP, window thread ON and OFF: 17
 *          GRID_UNSTABLE records with onsets up to 1.98 ms late in 29 of 40
 *          runs before, none in 20 of 20 after, the first OS time after
 *          the gap within 2 us of the grid. The describe line's
 *          gap_anchors=. Fixed (PANIC, with the window thread): a release
 *          in a switched display mode ended the process, because
 *          minimizing put the desktop mode back first (1.2 to 1.4 s,
 *          measured) and the watchdog waited 1 s; it now waits 1 s for the
 *          release to begin and 5 s for it to end, reading the hook's
 *          messages meanwhile.
 *   v0.10.0 - The window thread (WINDOW THREAD; decided 2026-10-26 on
 *          docs/winthread_probe.md): on Windows a thread of the header's own
 *          makes the windows, reads their messages and makes every SDL
 *          video call, so a host that waits between frames no longer
 *          leaves a hung window and a ghost in front of it.
 *          desc.window_thread (AUTO, ON, OFF; AUTO is on for DXGI_FLIP and
 *          COMPOSITION, OFF is v0.9.0's path); yscr_window_call() runs SDL
 *          calls on the window there; the describe line's window_thread=.
 *          begin() no longer pumps and yscr_poll() takes events without a
 *          pump; yscr_displays() and yscr_modes() run on the window thread
 *          while it runs; a command not taken in 5 s is withdrawn, and
 *          close() returns after 5 s more. The panic releases the display
 *          (the windows minimized, the gamma put back, the process alive)
 *          while the window thread answers, and ends the process only when
 *          it does not: the new abort reason YSCR_ABORT_PANIC (0x20), from
 *          every begin() after a release; YSCR_EV_PANIC's u.u32[1] 1 for a
 *          release. Text and drop strings SDL keeps for the frame thread
 *          are freed at the next begin(). Breaking: SDL calls on
 *          yscr_window() from the program's own thread (the examples' title
 *          and cursor calls, Dear ImGui's SDL3 backend) must go through
 *          yscr_window_call(), or set desc.window_thread OFF.
 *   v0.9.0 - PARAMETERS: yscr_param gains a last field, values: for an
 *          enum row the names and values of its C enum or YSCR_ macro set
 *          ("top_left=0,top_right=1,..."), NULL for every other row.
 *          backend, patch.corner and settle list them, and backend lists
 *          every yscr_backend (min and max cannot say which values exist).
 *          The doc text no longer lists them. key_dedup_ns's default
 *          is 5e7 (50 ms, what a zero field means; was 0). ysp/gfx.h's and
 *          ysp/video.h's tables are yscr_param too. A positional
 *          initializer of a yscr_param gets values NULL.
 *   v0.8.0 - BACKENDS, SIM on ysp/rt.h's virtual clock (rt.h v0.9.0): the
 *          presenter's sleep to a vblank jumps the clock there, so a
 *          --sim run drops no frame and gives the same records on every
 *          run. The describe line says clock=virtual. open() refuses
 *          every backend but SIM and CUSTOM on the virtual clock. The
 *          examples' --sim checks that allowed whole-frame slips on a
 *          loaded CI runner are exact again. A record's phases are costs
 *          and read yrt_real_ns(), so they stay real on the virtual clock
 *          (they read 0 for DRAW and the jump for SWAP through
 *          yrt_now_ns()). The real clock: no change.
 *   v0.7.2 - BACKENDS, WEB: open() and close() no longer leave a
 *          fullscreen the page entered (Fullscreen, in BACKENDS, WEB). A
 *          program that yielded between the page's request and open() (the
 *          sound demo: its sound's open awaits callbacks) lost fullscreen
 *          when SDL made the window, 2.2 to 3.7 s into the run in Chrome 154
 *          and Firefox 157, and every demo lost it when the page was shown
 *          again after hidden. Nothing changes on the other backends.
 *   v0.7.1 - BACKENDS, WEB: yscr_event_input() stamps a key, mouse
 *          button, touch or pen press or release with the DOM event's own
 *          time where it finds it (Input, in BACKENDS, WEB); the describe
 *          line adds dpr= and dom_stamps=found/tried. Nothing changes on
 *          the other backends.
 *   v0.7.0 - YSCR_BACKEND_WEB (BACKENDS, WEB; docs/web.md): under
 *          Emscripten, SDL3's canvas and the header's WebGL2 context,
 *          frames paced by requestAnimationFrame through an awaited
 *          callback (ASYNCIFY or JSPI), records from the callback times as
 *          estimates (YSCR_TIER_WEB, YSCR_PATH_BROWSER, ONSET_PLANNED),
 *          the period measured at open, settling that warns and never
 *          fails, YSCR_EV_VISIBILITY ring records. AUTO picks it there.
 *          New enum values only; nothing changes on Windows.
 *   v0.6.0 - The ysp conventions (README.md, Conventions); breaks the API.
 *          Every call on a screen that returns a negative code writes
 *          yscr_error() first: yscr_begin(), yscr_flip_at(), yscr_flip(),
 *          yscr_wait_flip(), the code and trigger calls, yscr_native(),
 *          yscr_text_input(), and yscr_begin_group() and
 *          yscr_flip_group_at() into the screen at fault (the first when
 *          none). A specific message stays; a call that wrote none gets
 *          "ysp_screen: <call>: <code's text>". Before, a timeout or a
 *          lost device in begin() left the message empty. yscr_native()
 *          takes a non-const screen, so it can write the message.
 *          desc.panic_window_ms and panic_grace_ms are int64_t
 *          panic_window_ns and panic_grace_ns; desc.trigger_spin_ns is
 *          int64_t. yscr_params() names the new fields. The time
 *          parameters of flip_at, trigger_at and flip_group_at are t_ns
 *          (a name only: they were int64_t ns). USAGE builds as
 *          C99 and C++17. Nothing else changed.
 *   v0.5.2 - desc.on_context (CONTEXT HOOK; decided 2026-10-10): open()
 *          calls it once when the GL context exists, before the warm-up
 *          and settling, so the caller's work on other threads overlaps
 *          them; ysp/gfx.h v0.11.1's ygfx_open_start() submits its
 *          programs there. Its time is added to the settle cap; the
 *          describe line (settle=...,hook=0.015s) and
 *          yscr_settle_info.hook_ns report it. Measured on the Iris Xe
 *          (docs/screen.md, "Compiles during settling"), cold program
 *          cache, on AC: gfx ready 2.57 s after the open() call in a
 *          window (4.79 to 4.83 s without), 2.46 to 2.47 s fullscreen
 *          (2.87 to 2.91 s); on battery 3.41 s (5.37 to 5.40) and 3.46
 *          to 3.47 s (3.85 to 3.89); a warm cache 24 to 51 ms earlier.
 *          Settling took the same time and presents with the compiles
 *          running; every one of 260 opens settled.
 *   v0.5.1 - The foreground (FOREGROUND; decided 2026-10-10): desc.foreground
 *          AUTO forces the raise fullscreen (SDL_HINT_FORCE_RAISEWINDOW)
 *          and honors the OS policy in a window; HONOR and FORCE. The
 *          describe line (foreground=granted, forced or refused, and
 *          WARNING=not-foreground), YSCR_EV_SETTLE's u.u32[8] and
 *          yscr_settle_info.foreground say how the window got it. A
 *          forced raise gives the foreground back at close to the window
 *          that had it. Measured from a background launch (docs/screen.md,
 *          "The foreground"): the OS refused 20 of 21, open() still
 *          settled, and the keys went to the other program; forced,
 *          25 of 25 got it. Fixed
 *          (IDLE WAKE): on COMPOSITION the first frame after 67 ms or
 *          more without a present showed one vblank late (72 of 72 after
 *          a gap); a thread now waits on the display's vblank event
 *          while the screen is open: 0 of 36. DXGI_FLIP was not
 *          affected (0 of 54). Fixed: open() returned with the back
 *          buffer it had just presented bound, so a draw before the
 *          first begin() (ygfx_prime) waited forever on COMPOSITION;
 *          open() now holds a free slot, as the warm-up did.
 *   v0.5.0 - open() settles the start of the run (SETTLE; decided
 *          2026-10-09): black frames until an OS time, 6 clean flips on
 *          one path and depth, the spread of the last 20 vblank intervals
 *          and, in a window, 2.5 s; capped at 3 s (4 s in a window). At
 *          the cap AUTO fails open() fullscreen and warns in a window;
 *          desc.settle, settle_flips, settle_min_ns, settle_max_ns and the
 *          YSP_SETTLE variable change it. Every outcome is in the describe
 *          line, a YSCR_EV_SETTLE ring record and yscr_settle_check().
 *          Measured before (docs/screen.md, "Settling at open"): every bad
 *          record, path and depth change of 120 opens came in the first
 *          0.66 s. Fixed: COMPOSITION in a window reported each flip a
 *          second time as an overlay frame, and the path and depth flapped
 *          on frames 0 to 5 (9 to 13 depth changes per open); a statistic
 *          for a completed present now changes no path.
 *   v0.4.4 - The depth comes from the path, never from misses (DEPTH;
 *          decided 2026-10-09): measured at open on DXGI_FLIP (never above
 *          the smallest depth 2 of open's flips showed), the path's on
 *          COMPOSITION (independent flip 1, composed and overlay 2), the
 *          new path's at each path change. A miss is a drop and nothing
 *          more. On DXGI_FLIP a flip that was not held and showed early
 *          lowers it to what it showed, since only that proves it too high.
 *          desc.depth pins it; desc.depth_learn keeps v0.4.3's rule
 *          (opt-in: with steady GPU work near a period it dropped 1 to 6
 *          frames in 600 where the default dropped 3 to 57). Each change
 *          writes a YSCR_EV_DEPTH ring record and the describe line counts
 *          them. Measured on v0.4.3's stress runs: no early flip after
 *          heavy frames (3 per run before); every early flip and depth
 *          change left is in a run's first 6 frames.
 *          AUTO picks COMPOSITION where it opens with independent flip,
 *          else DXGI_FLIP (BACKENDS; decided 2026-10-09 on 10-minute runs:
 *          equal prediction p99, drops and tiers, no early flip); the
 *          describe line and YSCR_EV_MODE's u.i32[5] say what AUTO did.
 *          Fixed: when open() got no OS time (a window covered at open;
 *          COMPOSITION after a session unlock), the guessed grid stayed:
 *          every record tier 3 and the sync guard fired on on-time flips.
 *          The first OS time now replaces the guess.
 *   v0.4.3 - Fixed: held frames shown a vblank early on DXGI_FLIP (THE
 *          GRID; docs/screen.md, "Held frames a vblank early"). While
 *          frames were held, DXGI's refresh count lost about 1 vblank in
 *          25 and 15% of its vblank times were up to half a period off
 *          the vblanks, which D3DKMTGetScanLine showed steady. The grid
 *          moved to those times, so the next hold woke before the real
 *          vblank: 26 to 72 of 1200 held frames were shown a vblank
 *          early in fullscreen, idle, in every version since v0.2.0, and
 *          the lost counts flagged about 145 more EARLY that were on time.
 *          Now a flip's vblank is the grid's nearest to the OS's time;
 *          only times on the grid move it, or 16 in a row that agree on a
 *          new phase; when 48 of 64 times are off it, it follows them as
 *          before. A record whose OS time is off the grid has the grid's
 *          vblank time as onset (GRID_UNSTABLE, tier 2). Measured: 0 early
 *          in 1200 held frames fullscreen; with load, misses and holds,
 *          3 of 3600 (from the depth rule, not the grid).
 *   v0.4.2 - The sync guard (SYNC GUARD): a driver setting that forces
 *          vsync off is detected from the flips. When 32 of the last 64
 *          flips with an OS time came two in one refresh, flipped with no
 *          vblank after their present, or tore, or a block of 64 or more
 *          refreshes saw more presents complete than its refreshes plus
 *          8, the screen is untimed: from that flip
 *          on every record is tier 3 with the new flag YSCR_FLIP_UNSYNCED,
 *          a YSCR_EV_UNSYNCED ring record marks the flip, the describe
 *          line warns, and yscr_sync_check() gives the evidence and a
 *          message that names the AMD, NVIDIA, Intel and Mesa settings.
 *          Fixed (INPUT, "Second key reports"): a device-0 key-up of a
 *          dropped report could take another keyboard's held key, so
 *          key_double_ups missed it and that keyboard's own key-up passed
 *          too; a device-0 key-up now goes first to a press kept with a
 *          keyboard's id that has a dropped report pending, and a key-up
 *          pairs with its own device's press before one with device 0.
 *   v0.4.1 - yscr_event_input() drops SDL 3.4's second key reports (INPUT,
 *          "Second key reports"): a key-down of the same key within 50 ms
 *          of the last one kept, from the same keyboard or with either
 *          device 0, and that report's key-up. It was ysp/response.h's
 *          rule R3, which only its collector got. Counted in
 *          yscr_input_stats (key_doubles, key_double_ups) and logged as a
 *          YSCR_EV_KEY_DOUBLE ring record each; desc.key_dedup_ns sets
 *          the window or turns the filter off; yscr_key_filter() applies
 *          it to events from elsewhere.
 *   v0.4.0 - The input bridge (INPUT, "The input bridge"): any thread hands
 *          ysp/input.h events to yscr_push_input(); each one is stored
 *          and announced by an SDL event (a doorbell) in SDL's queue, so
 *          yscr_poll() returns keyboard, mouse, raw mice, response boxes
 *          and eye trackers in one stream, and yscr_event_input() turns
 *          any input event of that stream (a doorbell or SDL's own) into a
 *          yin_event. Raw mice go over the bridge; yscr_poll_mouse()
 *          is deprecated and reads them back for one more version.
 *          Breaking: ysp/screen.h requires ysp/input.h beside it (types and
 *          inline adapters only); yscr_mouse_event is ysp/input.h's
 *          yin_mouse_report. Defaults unchanged: no producer, no doorbell.
 *   v0.3.5 - Raw mice (INPUT, "Raw mice"): desc.raw_mice reads every
 *          mouse's Raw Input on a thread of its own, per device and
 *          stamped when read, and yscr_poll_mouse() hands the reports
 *          out (buttons, wheel, unaccelerated deltas). A guard registers
 *          again after SDL's relative mode took the mice, and logs it.
 *          Off by default: mice come through SDL as before.
 *   v0.3.4 - The input devices in the ring (INPUT, "Devices"): a
 *          YSCR_EV_DEVICE record for each keyboard, mouse, touch device
 *          and (with desc.gamepads) gamepad SDL lists at open, and for each
 *          one added or removed later (seen in yscr_poll()), and for a
 *          pen or touch device the first time it is used: kind, id and
 *          name, so a data file's device column maps to a device.
 *   v0.3.3 - Input for ysp/response.h (INPUT): desc.gamepads starts SDL's
 *          gamepad subsystem and opens each gamepad, so its events come
 *          through yscr_poll() (off by default, as before);
 *          caps.raw_keyboard says whether keys come on SDL's raw path. The
 *          Text input is observed, not only commanded: flip_at() reads
 *          SDL_TextInputActive(), so text input that another library
 *          started (Dear ImGui's SDL3 backend) gets the ring record (with
 *          u.u32[5] 1, external) and the flip flag too. The
 *          INPUT text on SDL 3.4's double key report is narrowed to what
 *          was measured: it comes from keys whose window message has no
 *          scan code (virtual-key injection), not from every key. Reports
 *          of one abort press within 50 ms (was 30) are one press: the
 *          second report came up to 34.2 ms later, and a tool that injects
 *          by virtual key could otherwise turn two presses into a panic.
 *   v0.3.2 - yscr_text_input() (INPUT, "Text input"): starts or stops SDL
 *          text input on a screen's window and sets the IME area, for a
 *          text box. Each change writes a YSCR_EV_TEXT_INPUT ring record,
 *          and every flip planned while it is on carries
 *          YSCR_FLIP_TEXT_INPUT, so analysis sees when keys were off the
 *          raw timed path. Off at open, as before.
 *   v0.3.1 - Aborts (ABORT): Shift+Esc, a close request, Alt+F4, SDL's
 *          quit event and yscr_request_abort() each make one begin()
 *          return YSCR_QUIT with f.abort, f.abort_presses and f.abort_ns,
 *          and a YSCR_EV_ABORT ring record; the header sees them through
 *          an SDL event watch, also when the caller reads the events first.
 *          The panic watchdog (PANIC, desc.panic, off by default): Shift+Esc
 *          3 times in 2 s while the frame loop reports no abort puts back
 *          the gamma ramps and ends the process (exit code 99); Windows
 *          puts back a switched mode as it ends. The window icon
 *          (WINDOW ICON): Escher's impossible cube at 16, 32 and 48
 *          pixels; desc.icon_rgba, desc.icon_sdl.
 *          desc.d3d11_video (NATIVE HANDLES): a D3D11 device with video
 *          support and multithread protection; yscr_native_info gains
 *          video and mt_protected. yscr_begin_group() reports an abort on
 *          every member and begins none. close(), exit and the watchdog
 *          claim a gamma entry atomically, so one of them puts it back.
 *          Breaking: Esc alone no longer
 *          ends the loop; desc.no_esc_quit is gone (desc.abort_keys);
 *          yscr_frame gains abort, abort_presses and abort_ns;
 *          yscr_presenter_open gains d3d11_video (the presenter version
 *          stays 2).
 *   v0.3.0 - Flip hooks for triggers. Codes (CODES): exact device values in
 *          the frame, per flip or held, as rectangles or rows, drawn last,
 *          with presets for VPixx Pixel Mode and pixel sync, a self test at
 *          open, an optional read-back, record.code_risk and a CODE ring
 *          record. Triggers (TRIGGERS): callbacks on a deadline worker at
 *          a flip's planned vblank, armed when the present returns, moved
 *          when the header learns the flip will be late, a TRIGGER ring
 *          record, and an optional GPU fence check; the worker runs on the
 *          E-cores of a hybrid CPU on Windows and arms itself for the next
 *          vblank after a flip trigger. After flip (AFTER
 *          FLIP): yscr_on_flip(); yscr_frame.done lists every
 *          record completed since the last begin(). yscr_native()
 *          (NATIVE HANDLES). Fixed: after a flip shown early when the
 *          depth fell, begin() planned the next frame for the same vblank
 *          (DEPTH). Before present (GL STATE):
 *          yscr_on_present(), yscr_gl_epoch(), yscr_gl_generation().
 *          OS GAMMA: a fullscreen screen on Windows takes the OS gamma ramp
 *          to identity and gives it back at close and at exit. Breaking:
 *          yscr_record gains code_risk; yscr_frame gains done, n_done
 *          and done_lost; yscr_present_req, the presenter
 *          and its open struct gain fields (YSCR_PRESENTER_VERSION 2).
 *   v0.2.0 - The Windows 11 composition swapchain (YSCR_BACKEND_COMPOSITION)
 *          with present at a target time. Tiers: each flip record carries
 *          yscr_tier, caps.worst_tier and the describe line report the
 *          worst since open, and desc.min_tier flags flips below it. New
 *          flags SKIPPED, CANCELED, ONSET_PLANNED and BELOW_TIER. Breaking:
 *          yscr_record.path and yscr_vblank.path are uint8_t and a tier
 *          byte follows each; the ring's mode word is path in bits 0..2,
 *          flags in bits 3..12 and the tier in bits 13..15 (read it with
 *          YSCR_EV_PATH_OF, _FLAGS_OF and _TIER_OF). On Windows the raw
 *          keyboard path is on (SDL_HINT_WINDOWS_RAW_KEYBOARD, at default
 *          priority) and SDL text input is stopped. AUTO stays DXGI_FLIP.
 *          The depth on a backend that holds frames to their target is
 *          raised by misses and lowered only on slack evidence, per path,
 *          never by a try (DEPTH); begin() never predicts a vblank a flip
 *          in flight already has. Fixed: on DXGI_FLIP a flip_at() call
 *          within the margin before a vblank presented at once, and the
 *          frame showed a vblank before the one planned (EARLY set); it now
 *          waits for that vblank.
 *   v0.1.0 - first release: the DXGI flip swap path (Windows 10 and 11)
 *          through ANGLE, the simulated display, the presenter interface,
 *          prediction, the snap, the per-flip record, phases, the patch,
 *          groups, input restamping, mode lists and the parameter table.
 *          The other swap paths are stubs that refuse to open.
 *
 *   STATUS: v0.24.2 (2026-12-21, the Linux desktop, SDL 3.4.18, GCC
 *   12.2): screen_test.c's test_wait_stall() stalls the caller 300 ms at
 *   a clock read inside yscr_wait_flip(), close() and the input bridge's
 *   last close (the test's clock seam), and test_settle_stall() stalls
 *   an open's settle past st_max after the flip before the last;
 *   test_screen_glx part 15 stalls the GLX_OML open's probe and a
 *   frame's acquire on X screen 0. Each test also checks that the stall
 *   came at the read it means (the settle: one present short of a clean
 *   open; part 15: the next Present call is the late read). Both pass,
 *   test_screen also under ASan and UBSan; test_screen_displays and the
 *   compile checks pass. Mutants wst-01 to wst-04, glx-58 and glx-60
 *   restore the old order, and glx-59 the old UST check: 7 of 7 killed;
 *   bg-01 and fg-07, their anchors moved, killed. The COMPOSITION
 *   waits (Windows) are not built or run. The settle's skipped second
 *   slot wait is built, not run: the scripted display's slot wait never
 *   times out.
 *
 *   v0.24.0 (2026-12-21, the Linux desktop, SDL 3.4.18, GCC
 *   12.2): screen_test.c's test_display_ids() (lists the test makes, no
 *   SDL): lists across starts, twins, a desktop size changed with the
 *   video up, open(id), open(0) and open(SDL's id) with a mode, the other
 *   displays moved for a switch, refusals of moved, resized, renamed,
 *   swapped and replaced displays with their messages and the same answer
 *   at each try, two entries at one key (the id a list gives resolves at
 *   every start), one model twice with one gone, a full table; names of
 *   3-byte characters cut at every byte (test_utf8_cuts); and
 *   test_display_ids_fuzz(), 3,000 random seeds of 120 steps (starts,
 *   hotplugs, moves, lists, resolves, opens with a mode switch and the
 *   others moved, plugs and moves during an open) checking seven
 *   invariants after every step, 0.25 s CPU; 100,000 seeds passed (docs/screen.md,
 *   "What holds for display ids").
 *   tests/adapt/screen_displays_test.c (ctest test_screen_displays on
 *   Linux; SDL's dummy driver, x11 with 2 displays, no DISPLAY): 41 lists
 *   give the first list's ids, open() and yscr_modes() take them,
 *   yscr_get_display() and a list while the screen is open give the same
 *   id; open(the first id), open(0) and open(SDL's id now) with a mode
 *   switch as the table sees it (two seams) keep the first ids through
 *   the close and the next start; a moved entry is refused twice with one
 *   message; the presenter gets SDL's id; an unknown id and a display
 *   that went are refused with the message. Before the fix 6 (dummy) and
 *   7 (x11) of its checks failed: an id from the first list named nothing
 *   after list 17 (dummy) or 9 (x11). Also under ASan and UBSan.
 *   test_screen_glx passed on X screen 0 (71 s, under other jobs' load;
 *   two runs before it timed out, as c28e392c's build and main's did:
 *   docs/screen.md). Mutants ds-01 and dk-01 to dk-37 less 8
 *   removed with the fallbacks, 30 of 30 killed. Not run:
 *   the window thread's stuck close (Windows).
 *   STATUS: v0.22.0 (2026-12-17, the Linux desktop, SDL 3.4.18):
 *   screen_test.c's gate and refusal cases (a push after the last close,
 *   the next session's store, two screens, the close's wait for a push
 *   inside, the one flush, 2000 opens against a refused pusher; a close
 *   inside a push refused, the screen still running);
 *   test_screen_glx part 5, a failed open (vblank_mode=0) with a thread
 *   pushing every 200 us: its held push saw SDL's events still up 20 ms
 *   after the gate shut, and 118 to 152 later pushes returned
 *   YSCR_ERR_CLOSED, 4 of 4 runs. With the wait removed, SDL quit under
 *   the held push. Part 13: a close from an event watch refused, the
 *   window running 5 more frames, then the owner's close took SDL's
 *   video down; a push held 1.5 s past the owner's close kept SDL up
 *   (the close 1.0 s; yscr_error() the refused close's message, then the
 *   kept SDL's), the next open flushed an old event, the open after did
 *   not. Part 12: a close in a watch on the raw mouse reader's thread
 *   refused, the reader kept until the owner's close. Mutants bg-00 to
 *   bg-19, 20 of 20 killed. Not built here: the Windows window-thread
 *   rule after a kept SDL (yscr__wt_decide() is checked on the seam).
 *   Part 10 (":0.1") fails here with and without this change: its window
 *   opens on X screen 0.
 *   STATUS: v0.20.0 (2026-11-18, the Linux desktop): tests/adapt/
 *   screen_test.c's phase test puts 250 us marked to _EXTENSION there and
 *   none in _SCRIPT, ignores marks of _GPU, 7 and -1; the compile checks;
 *   test_screen_glx on the display; mutants ex-01 to ex-03 killed. The
 *   filly probe built against it: filly's CPU time in _EXTENSION, 0.130 /
 *   0.183 ms (p50 / p99) over 3,600 GLX_OML frames, none dropped
 *   (docs/gfx.md, "The filly probe again").
 *   STATUS: v0.19.0 (2026-11-06, the Linux desktop, under a lock on the
 *   display): tests/adapt/screen_glx_test.c part 11 gives 20 of 20 uinput
 *   keys stamp 0 and the kernel's time from yscr_event_input(), equal to
 *   yscr_poll()'s, and part 4 20 of 20 XTEST keys tier 3, in five runs
 *   (the keys are now 60 ms apart: the key filter takes a press within 50
 *   ms for a second report). The libinput measurement:
 *   tests/probe/input_evdev/click_debounce.c (docs/screen.md, "Fast clicks
 *   on Linux X11"). Mutants glx-37 to glx-39 killed (3 of 3). Not built
 *   here: Windows, macOS, the web.
 *   STATUS: v0.18.0 (2026-11-06, the Linux desktop of v0.17.0's STATUS,
 *   other builds running beside it): tests/adapt/screen_glx_test.c with
 *   its new checks (SDL's X11 button stamps through XTEST; the raw_mice
 *   counts in the describe line) under a lock on the display;
 *   tests/compile/screen.c converts a pen-made SDL button with
 *   yscr_event_input_at() on SIM with and without desc.keep_synthetic.
 *   Mutants glx-31 to glx-36 and glx-25 (its anchor moved) killed, 7 of 7.
 *   Not built here: Windows, macOS, the web.
 *   STATUS: v0.17.0 (GLX_OML, at the end of this block).
 *   STATUS: v0.16.1 (METAL, raw mice, 2026-11-05, unlocked, a quiet
 *   machine): v0.16.0's reader, moved by hand, gave values 12 to 44 s
 *   old (relative 0s dated their last change); the fix drops them as
 *   empty or stale. The hand run of the fix (17:19, the Dell MS116, 5 s):
 *   6 of 6 checks, 626 reports at 125 Hz (8.000 ms p50, 7.926 to 8.074
 *   ms), no event earlier than the one before, the callback 55 / 122 /
 *   266 / 486 us after the stamp (min / p50 / p99 / max, 1159 values).
 *   tests/adapt/screen_metal_test.c's rawmice case also checks the rules
 *   with injected values, through an accumulator of its own; the whole
 *   test 74 of 74 (17:21, unlocked).
 *   STATUS: v0.16.0 (METAL, 2026-11-05, M2 Mac mini, macOS 27.0.1, the
 *   M27Q on HDMI in its 1920 x 1080 mode at "60 Hz", AC, load average 0.8
 *   to 1.4): tests/adapt/screen_metal_test.c 73 of 73 unlocked, and its
 *   v0.16.0 cases (state, gamma, rawmice, panic) also locked. The layer
 *   read sRGB-tagged before the fix and untagged after it; the code risk
 *   SCALED (1920 x 1080 on a 2560 x 1440 panel) with STATE_UNKNOWN clear;
 *   the gamma set path on hardware (a table one entry off, set to
 *   identity, read back, put back at close); the panic's times in PANIC.
 *   Not measured: the raw mouse report rate and stamp (a person must move
 *   the mouse; done for v0.16.1), the light (whether the table and the untagged layer reach
 *   the panel unchanged: no Screen Recording permission for a capture, no
 *   photodiode), keys by hand.
 *   STATUS: v0.15.0 (METAL, input, 2026-11-05, unlocked, no Screen
 *   Sharing, AC; Accessibility granted): tests/adapt/screen_metal_test.c
 *   42 of 42. Its input case, run with 200 events per kind: F19, the
 *   left shift key and the left button posted with CGEventPostToPid and
 *   CGEventPost(kCGHIDEventTap) while a frame loop read them through
 *   yscr_poll() and yscr_event_input(): 1600 of 1600 stamps equal to the
 *   test's own NSEvent monitor's to the ns, none left with SDL's; stamp
 *   minus post 49 us to 44.6 ms (p50 112 to 136 us, p99 up to 3.8 ms);
 *   SDL's own stamps 0.5 to 0.8 ms later at the median, its modifier keys
 *   8 to 9 ms (the frame's read). SDL delivered no button posted to the
 *   process (0 of 200); the pairing passed over those entries. Not
 *   measured: real keys and mice, IME, two windows.
 *   STATUS: v0.14.1 (METAL, 2026-11-05, unlocked, no Screen Sharing, AC,
 *   the M27Q at "60 Hz"): tests/adapt/screen_metal_test.c 33 of 33, the
 *   process's first open now period=16680375ns(cadisplaylink) (before:
 *   cvdisplaylink-no-callback in every process); a fullscreen space ran
 *   119 of 119 shown flips a vblank apart, 0 dropped, at depth 2. The
 *   probe's clean session (docs/screen_macos_probe.md section 6) set no
 *   new constant: depth, target and margin held in every kind.
 *   STATUS: v0.14.0 (METAL, the macOS 14 floor): no system older than 14
 *   was at hand; tests/adapt/screen_metal_test.c acts as one through a seam
 *   (YSCR__MTL_OS_14) and checks the refusal and its message. The asleep
 *   measurement behind the CVDisplayLink case (2026-11-05, Apple M2, M27Q
 *   over HDMI at "60 Hz", the display asleep, a 320 x 240 window, 1 s
 *   each): CADisplayLink 0 callbacks; CAMetalDisplayLink 59 updates with
 *   its drawables dropped, its targetPresentationTimestamp stepping exactly
 *   16666667 ns (a 60.000 Hz grid, not the display's 16680375, so 0.8 ms
 *   a second off), and 3 updates with them presented; CVDisplayLink's
 *   nominal period 16680417 ns (2.5 ppm off).
 *   STATUS: v0.13.1 (METAL, the period): CADisplayLink's timestamps
 *   stepped by 16680375 ns (+-1) on the M27Q's "60 Hz", on presentedTime's
 *   grid, where its duration said 16680417 (the probe, 2026-11-05). The
 *   header's own read did not get a callback here: the display was asleep
 *   (the session locked), so every real open took the CVDisplayLink
 *   fallback (16680417 ns); the CADisplayLink path ran only with its
 *   timestamps injected through a test seam. 2 of 2 new mutants killed.
 *   STATUS: v0.13.0 (METAL, variable refresh): no ProMotion or variable-
 *   mode display was attached. tests/adapt/screen_metal_test.c injects the
 *   two intervals through a seam (YSCR__MTL_SCREEN_INTERVALS): 8.333 and
 *   33.333 ms are refused with the message, 8.333 and 8.333 ms open; the
 *   M27Q's own read 16680416 ns for both (a fixed mode). 3 of 3 new
 *   mutants killed.
 *   v0.12.0 (METAL; docs/screen_macos_probe.md section 6, timing
 *   session of 2026-11-05 on the probe, not on this header): Apple M2, M27Q
 *   over HDMI at 59.9505 Hz (also 120 and 144 Hz), AC, a Screen Sharing
 *   session open (screensharingd about 11% CPU), unlocked. presentedTime
 *   sat on its own grid to 0.64 us (max over every run) and moved with 30
 *   of 30 late frames per kind and rate; presentAtTime 2 to 5 vblanks
 *   ahead showed on the planned vblank from 0.9 or 0.95 period before it
 *   up to it (2155 of 2160); a frame loop waiting for the frame before
 *   showed every other vblank (1701 of 1896 steps of 2). This header's own
 *   frame loop afterwards (tests/adapt/screen_metal_test.c, unlocked, 800
 *   x 600 window at 59.95 Hz, about 4.5 ms of GPU time a frame): 120 of 120
 *   shown, 119 of 119 a vblank after the one before, 0 dropped, tier 2; 10
 *   bits 30 of 30 and 29 of 29. No timing run of the header's own.
 *   v0.11.0 (METAL; docs/screen.md, "macOS: the header owns the
 *   CAMetalLayer"): built and run on an Apple M2 Mac mini, macOS 27.0.1,
 *   ANGLE from Electron 43.8.3, SDL 3.4.0, with the console session locked
 *   the whole time, so no frame was shown: every presentedTime was 0, and
 *   every record OCCLUDED, estimated and tier 3. What ran without a shown
 *   frame: tests/adapt/screen_metal_test.c read every frame's center pixel
 *   back after the wait on ANGLE's signal, under a 400-iteration fragment
 *   loop, 120 of 120 frames its own (8 bits) and 30 of 30 (10 bits); with
 *   the wait removed (mutant mt-08), 21 of 120 and 2 of 30 read the frame
 *   two before; the code self test passed and 150 to 158 codes read back
 *   in each 60-frame run with none differing; 2 pbuffers per run. A
 *   gfx on a METAL screen has its origin at the top. Not measured: anything about a shown frame, so the
 *   target lead, the depth, the tier, presentAtTime's rule, direct against
 *   composed, other refresh rates, the panel's 10 bits, input timestamps
 *   on macOS.
 *   v0.10.4 (docs/screen.md, "Handles, no free buffer, display
 *   ids"): on the laptop below, 10 opens and closes a backend gained 40
 *   handles (Event 40) on COMPOSITION before, ON and OFF, and 0 after on
 *   COMPOSITION and DXGI_FLIP; the no-free-buffer case (a hook) in front:
 *   no surface, a draw and a read return at once and do nothing, the next
 *   begin() runs (16 of 16 checks); an id listed with no screen opens its
 *   display after SDL's video restarted (one display). MSVC x86 compile
 *   checks and the core test pass; no x86 window was opened.
 *   v0.10.3 (GL between frames; docs/screen.md, "Between
 *   frames"): on the laptop below, AC, COMPOSITION in front, a prime or a
 *   clear and read of framebuffer 0 after flip() waited more than 90 s
 *   before (4 of 4 C runs, 3 of 3 Python) and took 0.7 to 102 ms after
 *   (7 of 7 primes, 24 of 24 window-test checks; Python 9 of 9). The park
 *   costs 13 to 16 us at p50, 97 us at p99, after the present call; no
 *   drop and every record tier 1 in 1800-frame runs before and after.
 *   tests/adapt/screen_window_test.c --only between; 1 new mutant, killed.
 *   v0.10.2 (the next screen's raise; docs/screen.md, "The next
 *   screen's raise"): on the laptop below, AC, screens one after another
 *   in one process with the window thread ON, every screen after the first
 *   was refused in a window before (7 of 7 in C, every record OCCLUDED; 4
 *   of 4 in Python) and granted after (8 of 8 in C, 6 of 6 in Python, no
 *   OCCLUDED or PATH_UNKNOWN record); OFF was granted before and after.
 *   tests/adapt/screen_window_test.c --only sequence: 17 checks (windowed,
 *   fullscreen, two at once); 1 new mutant, killed (11 checks fail).
 *   v0.10.1 (the grid after a gap; docs/screen.md, "The grid
 *   after a gap"): 60 runs with a gap of 5 to 60 s on the laptop below,
 *   AC, both backends, window thread ON and OFF; the core test plays a
 *   0.5 ms move during a 30 s gap with and without the system's vblank,
 *   a vblank too far off, and a short gap; 4 new mutants, all killed.
 *   examples/screen/abort.c --mode-test released a switched mode with the
 *   window thread (1.4 to 1.5 s, the process alive).
 *   v0.10.0 (the window thread; docs/screen.md, "The window
 *   thread"): measured on the laptop below, AC, no photodiode; the numbers
 *   and their conditions are in docs/screen.md. tests/adapt/screen_test.c
 *   checks the mode rule and a released screen without SDL;
 *   tests/adapt/screen_window_test.c runs the thread on real windows (a
 *   host that sleeps, window calls from 3 threads, the display lists, text
 *   input and its memory, the release, a blocked window thread ended by
 *   the panic, two screens, open and close cycles, a fullscreen change
 *   while open, gamepads (none attached), raw mice, triggers, and a mode
 *   switch); examples/screen/abort.c sends the keys for the release and
 *   the end; 19 new mutants, all killed.
 *   v0.7.2 (WEB fullscreen; docs/web.md): every demo of
 *   examples/web ran with fullscreen asked in headed Chrome 154 and
 *   Firefox 157, isolated and not; each page stayed fullscreen until it
 *   left fullscreen itself at the end (before: av.html lost it when SDL
 *   made the window in all four runs). A page shown again after a scripted
 *   hidden state kept fullscreen (before: it left). JavaScript only: no
 *   native test or mutant.
 *   v0.7.1 (WEB input; docs/web.md): scripted keys (desktop) and
 *   taps (Pixel 7 emulation) in Chrome 154 got the DOM's time in
 *   yscr_event_input() (dom_stamps in the describe line, the self-test's
 *   table); a run of av_sync_mt opened this backend with -pthread. No
 *   physical key or touch measured; the matching is JavaScript, with no
 *   native test or mutant.
 *   v0.7.0 (WEB; docs/web.md): built with emsdk 6.0.12 and SDL3's
 *   port 3.4.2, ASYNCIFY, YRT_NO_THREADS; the demos of examples/web ran in
 *   Chrome 154 (headless and headed), Edge 155 (headless) and Firefox 154
 *   to 157 (headless) on the laptop below. Chrome headed on its 60 Hz
 *   panel, isolated, 5 runs of 600 frames: callback intervals SD 47 to 99
 *   us, p1 16.51 to 16.55 ms, p99 16.78 to 16.84 ms, no frame dropped, the
 *   program's time per frame 35 us p50. The browser's clock step: 100 us
 *   (Chrome) and 1 ms (Firefox) not isolated, 5 us and 20 us isolated, also
 *   when a service worker isolated the page. JSPI against ASYNCIFY: 27 %
 *   less wasm and 15 to 20 us less per frame. No light was measured: the
 *   compositor's delay after a web onset is unknown. tests/adapt/
 *   screen_test.c checks the presenter's two pure rules (the onset after a
 *   late task, settling); the presenter itself runs only in a page.
 *   v0.6.0: tests/adapt/screen_test.c checks a message after each
 *   failing call on a screen and the ns panic fields; the rest below is
 *   v0.4.4's and the later versions' as stated. v0.4.4 (the depth from the path, AUTO = COMPOSITION;
 *   docs/screen.md, "Depth from the path" and "AUTO, decided"). Two swap paths run, DXGI_FLIP and COMPOSITION, on one
 *   machine: a Windows 11 25H2 laptop whose Intel Iris Xe drives a 1920 x
 *   1200 panel at 60.0008 Hz (60 Hz is its only rate), with the ANGLE that
 *   ships in Docker Desktop's Electron front end (2.1.23876, git
 *   fffbc739779a; not a pinned build) and SDL3 3.4.0. Built with MSVC 19.4
 *   under /W4 /WX as C11 and C++17 and with MinGW-w64 gcc 16.1 under
 *   -Werror, and run from the MSVC build. No photodiode has been attached:
 *   tests/loopback/screen_loopback.c is built and has never run, so the
 *   delay from a reported vblank to light is UNMEASURED, and
 *   desc.onset_offset_ns stays 0 until it is.
 *   DXGI_FLIP (v0.1.0, unchanged; docs/screen.md has the tables):
 *   fullscreen on the overlay path, the onset was within 2.3 us of the
 *   prediction at p99 over 7200 frames, no frame dropped or late; in a
 *   plain window (composed) for 10 minutes, 5.7 us p99, no drop. In v0.2
 *   runs a window kept on top moved between the overlay and the composed
 *   path every 5 to 11 s; per minute that gave 27 to 67 drops, 9 to 15
 *   flips a vblank early (each flagged EARLY) and 13 to 96 flips with no
 *   statistic, and twice the waitable object freed no slot for 333 ms
 *   (begin() returned YSCR_ERR_TIMEOUT). The cause was not found.
 *   COMPOSITION (new; Windows 11, x64): in a window kept on top every flip
 *   but 2 to 9 per run was an independent flip, tier 1 (the rest were
 *   overlay frames, tier 3). For 10 minutes (36000 frames): 2.3 us
 *   p99 and 8.1 us max from the prediction, 12 drops, no flip without a
 *   statistic. Six 1-minute runs that alternated with DXGI_FLIP: 0 to 24
 *   drops for COMPOSITION against 27 to 67, 0 to 15 flips without a
 *   statistic against 13 to 96, no early flip against 9 to 15, 2.1 to 2.5
 *   us p99 against 4.5 to 5.4 us (the two DXGI_FLIP runs without a
 *   timeout). These window runs, and the 10-minute run, came before the
 *   depth rule that lowers only on evidence and before the fix for a flip
 *   called inside the margin before a vblank, which showed one vblank
 *   early on DXGI_FLIP. That fault may explain some of DXGI_FLIP's early
 *   flips above. None of them was run again.
 *   Fullscreen on AC, 1 minute each on the quiet machine: v0.2
 *   DXGI_FLIP 2.33 us p99, COMPOSITION 2.36 us, a v0.1 control 2.32 us, no
 *   drop. (While another program ran load threads on the machine, both
 *   backends gave 75 to 110 us p99 and 21 to 29 drops in fullscreen.) From
 *   the present call's return to the reported onset (scanout start, not
 *   light): 15.96 ms p50 on DXGI_FLIP overlay, 15.63 ms on COMPOSITION
 *   independent flip, every frame on the next vblank; a composed DXGI_FLIP
 *   frame took a vblank more (32.6 ms). Holds 0 to 4 vblanks ahead: 1800
 *   of 1800 fullscreen and 2979 of 2998 in a window on the vblank asked for,
 *   19 late, 0 early. Overruns of 17 and 20 ms: 84 of 84 flagged
 *   LATE_TARGET with the draw phase charged, no miss without a flag. The
 *   header's CPU time per frame in the 10-minute window run: begin() 21.8
 *   us mean (SDL_PumpEvents() 11.0 us, statistics 7.9 us), flip_at() 1.8
 *   us; that misses the 20 us bar, on the OS calls. The present call costs
 *   more than on DXGI_FLIP: 530 to 1230 us mean against 380 to 730 us
 *   in the alternating runs. No C runtime heap call per frame in a debug
 *   build (2 once per run, made by the runtime for an OS component's C++
 *   exception on the frame thread). With one frame in flight, the next
 *   frame waits for the last one's statistic, and the loop used about 99%
 *   of vblanks
 *   in a window (16.85 ms mean frame time).
 *   AUTO (v0.4.4) picks COMPOSITION where it opens with independent
 *   flip. 10 minutes each, idle, AC: fullscreen 1.92 us p99 against
 *   DXGI_FLIP's 1.88, in a window 1.82 against 1.78; 0 and 1 drops on
 *   both; no early flip against 4 (DXGI_FLIP's window, at the start).
 *   Against it: its present call costs about twice as much (463 against
 *   222 us mean), it needs Windows 11 x64, its composed onset is tier 3
 *   where DXGI_FLIP's is tier 2, and a covered window gets no statistic.
 *   What the onset is (measured against the scanout's own vblank entry,
 *   polled with D3DKMTGetScanLine): an independent flip's DisplayedTime
 *   was 13 us after it at p50 and 77 us at p99, came 0.3 ms later, and
 *   moved with a late frame: an observation, tier 1. A composed frame's
 *   time from DComp's target statistics also sat on the vblank (26 us p50)
 *   and moved with a late frame, but came about 15 ms BEFORE that vblank:
 *   it is DWM's plan, so it carries YSCR_FLIP_ONSET_PLANNED and tier 3.
 *   A second window loading the GPU did not make DWM miss a frame (its own
 *   counters stayed 0), so whether a DWM miss shows in the record is
 *   UNMEASURED: on COMPOSITION, a composed onset is DWM's claim. Present
 *   targets and displayed times are QPC time in 100 ns units here (QPC
 *   runs at 10 MHz); interrupt time is 20.03 ms away and was wrong. On a
 *   machine whose QPC runs at another rate this is unverified.
 *   Tiers, from these runs: DXGI_FLIP overlay and COMPOSITION independent
 *   flip are tier 1; DXGI_FLIP composed is tier 2 (DWM's vblank, measured
 *   against nothing else); a flip whose OS time is off the grid (up to
 *   half a period; the scanout's vblanks stayed on it) is tier 2, with the
 *   grid's vblank time as onset; COMPOSITION composed or
 *   overlay frames and every ESTIMATED flip are tier 3.
 *   Input: SDL's tick clock correlates to the ysp_rt clock within 0.1 us.
 *   Keys sent with SendInput(): on the raw path, stamped 0.18 to 0.67 ms
 *   after the call (mean 0.39 ms, 199 keys); through the message loop,
 *   from 6.2 ms before to 12.1 ms after it.
 *   The core (prediction, snap, drops, depth, estimated, skipped and
 *   canceled records, tiers, the ring record, phases, groups, errors, the
 *   mode picker, preemption, codes, triggers and their moves, the
 *   after-flip and present callbacks, aborts, the panic rule, the icon
 *   data) is checked without SDL or a display by
 *   tests/adapt/screen_test.c against a scripted swap path on a
 *   virtual clock, so the host's load cannot change a result, on MSVC,
 *   MinGW gcc 16.1, gcc 11.4 (WSL2; also as C99 at -O3, as C++17, and
 *   under ASan and UBSan, and 8 of 8 runs with a busy loop on its CPU) and
 *   clang (emcc, run in node); 43 deliberate mutations of the header
 *   each make it fail (v0.3.1's 12 and v0.3.2's 2 checked with MinGW
 *   only), and the 9 of v0.4.3 (eg- in tests/mutate/screen.toml). v0.3.2's text input: its records and flag on the scripted path
 *   (MSVC, MinGW); its SDL calls by hand in examples/layout/gfx_layout.c.
 *   CODES and TRIGGERS (v0.3.0, measured on battery, Balanced plan; the
 *   tables are in docs/screen.md): the open-time self test passed on
 *   DXGI_FLIP and COMPOSITION, and 1800 code read-backs in fullscreen
 *   differed 0 times. Drawing a 1-pixel and an 8-pixel code cost 3.8 us
 *   mean on the GPU context with one ClearView per pixel, 5.3 us with
 *   UpdateSubresource, so rows of up to 8 pixels use ClearView. This
 *   laptop runs auto color management (color=wcg in the describe line),
 *   so every code here is at risk (CODE_RISK_ADVANCED_COLOR); no device
 *   has read one. A trigger fired p50 1.0 to 2.1 us, p99 59 to 300 us and
 *   at most 0.6 to 7.9 ms after its deadline (TIME_CRITICAL worker; the
 *   larger numbers in a window), on the P-cores where ysp/rt.h puts the
 *   worker. The cause, measured: the display's vblank DPC, 50 to 400 us
 *   from about 75 us before the vblank, ran on the P-core the worker spun
 *   on; the trigger lock and the spin window were not the cause. The
 *   worker now runs on the E-cores of a hybrid CPU: this machine's way
 *   to keep it off the vblank DPC's CPU, not a rule (TRIGGERS). On AC, 1
 *   minute each: fullscreen p99 1.6 to 2.6 us on both backends (31 and 29
 *   us before); in a window 1.0 to 3.2 us (32 to 169 us before). The
 *   tail is the OS's and stays: 1 to 15 triggers a minute fired over 200
 *   us late (1 to 22 before), the largest 0.35 to 43 ms (0.37 to 12.6 ms
 *   before), so the 200 us bar for the largest is missed. Without a
 *   display, examples/rt/jitter.c on the same cores woke up to 2.6 and
 *   32.6 ms late with the same 1.2 ms spin window (on the P-cores, 3.0
 *   ms and 20 us). With 3 frames of 25 ms GPU work every
 *   300 frames: without the GPU check 72 of 72 triggers fired a frame
 *   early; with desc.trigger_fence 140 of 142 moved in time and 0 moved
 *   in error, and no move in 10800 idle frames. The fence stays off by
 *   default until it runs on more than one GPU. Arming a trigger cost the
 *   frame thread about 8 us on battery and 3.8 us on AC in flip_at(), most
 *   of it the worker's wake-up; the worker now arms itself for the next
 *   vblank after each flip trigger, so a trigger every frame arms with no
 *   wake-up: 0.6 to 0.9 us mean on AC, flip_at() 1.7 to 2.6 us in all.
 *   The OS gamma ramp: this laptop's is the identity, so
 *   open() set nothing; setting the same ramp again and reading it back
 *   was exact; one GetDeviceGammaRamp costs 0.8 ms, so it is read at open
 *   only. Whether the ramp acts on independent-flip and overlay frames,
 *   and under Night Light, was not measured.
 *   ABORT, PANIC, ICON and d3d11_video (v0.3.1, AC, keys sent with
 *   SendInput; docs/screen.md has the tables): Shift+Esc gave one
 *   abort per press, stamped 0.12 to 0.70 ms after the call, also when the
 *   loop read its events before begin(); Esc alone gave none; a held
 *   Shift+Esc gave one. SDL 3.4 reports a key injected by virtual-key code
 *   twice on the raw path (INPUT); the header counts one. A hung program ended 28 to 85 ms after
 *   the third press, after its panic_fn ran and a gamma entry was put
 *   back; after a 7 s hang, with Windows' ghost window in front, too; a
 *   held Shift+Esc did not panic; a responsive loop got 5 aborts for 5
 *   presses and no panic. Fullscreen at 1680 x 1050 on the 1920 x 1200
 *   desktop, hung: the desktop mode was back 1.2 s after press 3, as the
 *   process ended. With the watchdog's hook armed, keys on the raw path
 *   were stamped no later (p50 0.30 to
 *   0.31 ms against 0.35 to 0.46 ms, 3 interleaved runs of 199 keys). The
 *   header's CPU time per frame, begin() without its wait, 3 interleaved
 *   rounds of 1800 frames in a window on top: 22.5 to 25.2 us mean with
 *   d3d11_video off, 19.6 to 26.3 us with it on, 20.0 to 29.5 us for the
 *   v0.3.0 header; flip_at() 1.5 to 2.2 us in all. No difference shows
 *   beyond the spread between rounds. Alt+F4 was not sent (if the focus
 *   moved, it would close another program); the core test checks it
 *   through the feed. The icons reach the window at 16 and 32 pixels as
 *   drawn (read back, 96 dpi).
 *   tests/compile/screen_com.cpp checks every COM slot and struct the
 *   header declares against the Windows SDK (MSVC; MinGW for DComp only).
 *   GLX_OML (v0.17.0, v0.11.0 before the merge over v0.16.1; measured as v0.8.0 on its branch, on the same code
 *   before the v0.6 to v0.10.4 changes came in; after v0.7.2, on 2026-10-13, test_screen_glx passed and
 *   its 31 glx- mutants gave the expected results, 30 killed and glx-21
 *   survived as listed, with SDL 3.4.18; after v0.10.4, on 2026-11-04,
 *   test_screen_glx passed and its 31 glx- mutants gave the expected results,
 *   30 killed and 1 survived as listed, with the window thread off; after
 *   v0.16.1, on 2026-11-05, the same, 30 killed and glx-21 survived): one machine, Debian 12, kernel
 *   6.11.5-liquorix,
 *   Xorg 21.1 with the amdgpu DDX, Mesa 22.3.6 radeonsi on an AMD RX 6600,
 *   one 1920 x 1080 output at 60.000000 Hz (dot clock), Xfwm4 with its
 *   compositor off, SDL 3.4.18 (with 3.4.0 an X error race in SDL ended
 *   7 of 14 short runs, docs/screen.md), gcc 12.2, frame thread
 *   at normal priority, no photodiode. Fullscreen through SDL's window
 *   (the window manager's fullscreen): every flip a Present flip, tier 1.
 *   1 minute idle, 3600 frames: no drop, late or early flip, every onset
 *   observed, 0.15 us p50, 2.15 us p99 and 17.15 us max from the
 *   prediction; the same with 20 spinning threads, 1.16 us p99. Held 0 to
 *   4 vblanks (600 frames): all on the vblank asked for. 17 caller
 *   overruns of 20 ms: all flagged LATE_TARGET, nothing else late. A
 *   window is the Present copy path, tier 2: 600 of 600 on time, 2.86 us
 *   p99. The header's own time: begin() without its wait 4.5 us p50 and
 *   14.8 us p99, flip_at() without the swap call 5.5 and 17.0 us; the
 *   swap call 36 us p50. The probe (docs/screen_x11_probe.md) gave the
 *   basis: OML's target held 1100 of 1100 frames, UST is CLOCK_MONOTONIC
 *   in us and equals Present's, a late frame moves it. vblank_mode=0 is
 *   refused at open. Keys injected through XTEST: SDL's stamp 8.6 to 16.6
 *   ms late, the X server's time 1.0 to 2.0 ms early (INPUT); through a
 *   uinput keyboard, the kernel's time, inside the write() (INPUT); raw
 *   mice through a uinput mouse, the kernel's time and SDL's id, none
 *   without the focus (INPUT).
 *   tests/adapt/screen_glx_test.c checks these on a
 *   display (not in ctest); tests/compile/screen_glx.cpp checks the
 *   header's own X11, GLX and xcb declarations against the system's.
 *   NOT done: any rate but 60 Hz, any other GPU, Windows 10 (COMPOSITION
 *   needs 11), ARM64 and x86 (COMPOSITION refuses them: the hidden-pointer returns
 *   are checked only on x64), two physical displays, variable refresh
 *   (refused), the Wayland swap path (a stub), a shown frame on macOS
 *   (METAL ran only with the session locked). On X11: a
 *   compositing manager other than Xfwm4's, two X screens in one process
 *   (SDL 3 cannot), XWayland, NVIDIA's driver, the delay from a key or a
 *   click to its kernel time (the device's scan and polling are in no
 *   host stamp), two physical mice by hand, a panic or ramp on a second X screen, and a ramp the panic must
 *   put back that light or a capture card can see (the checks read RandR).
 *   Outside this STATUS block and docs/screen.md, a number in this
 *   header is a measurement only where the text says "measured".
 */
#ifndef YSP_SCREEN_H_INCLUDED
#define YSP_SCREEN_H_INCLUDED

#define YSCR_VERSION_MAJOR 0
#define YSCR_VERSION_MINOR 24
#define YSCR_VERSION_PATCH 2
#define YSCR_VERSION_STRING "0.24.2"

#include "ysp/rt.h"
#include "ysp/input.h"

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef YSCR_API
#define YSCR_API extern
#endif

/* SDL types appear only behind pointers, so a translation unit that calls
 * the API needs no SDL include path. */
struct SDL_Window;
union SDL_Event;

/* --- codes -------------------------------------------------------------- */

#define YSCR_OK                    0
#define YSCR_QUIT                  1  /* yscr_begin: an abort; f.abort says why (ABORT) */
#define YSCR_ERR_ARG             (-1)
#define YSCR_ERR_CLOSED          (-2)  /* the screen is not open           */
#define YSCR_ERR_TIMEOUT         (-3)  /* the swap path freed no slot      */
#define YSCR_ERR_LOST            (-4)  /* the device or window was lost    */
#define YSCR_ERR_ORDER           (-5)  /* begin and flip out of turn       */
#define YSCR_ERR_NOT_IMPLEMENTED (-6)
#define YSCR_ERR_REFUSED         (-7)  /* a request done only on purpose   */

#define YSCR_LEAD_NONE (-1.0)   /* desc.lead: never before the target     */

/* Phases of a frame, for yscr_mark() and yscr_record.phase_ns[]. */
#define YSCR_PHASE_EVALUATE 0   /* timeline evaluate                      */
#define YSCR_PHASE_SCRIPT   1   /* script callback                        */
#define YSCR_PHASE_DRAW     2   /* draw submission; unmarked time too     */
#define YSCR_PHASE_UPLOAD   3   /* texture upload                         */
#define YSCR_PHASE_SWAP     4   /* begin's wait for a slot + present call */
#define YSCR_PHASE_GPU      5   /* GPU time: always UNKNOWN in v0.1       */
#define YSCR_PHASE_EXTENSION 6  /* v0.20: a renderer extension's CPU time
                                 * on the frame thread (rig_spec.md 12)   */
#define YSCR_N_PHASES       7
#define YSCR_PHASE_UNKNOWN  0xFFFFFFFFu

/* Flip record flags. */
#define YSCR_FLIP_PENDING       0x001u /* not shown yet                    */
#define YSCR_FLIP_ESTIMATED     0x002u /* no OS statistic for this present;
                                          * onset = the planned vblank      */
#define YSCR_FLIP_LATE_TARGET   0x004u /* t was behind the next reachable
                                          * vblank when flip_at ran         */
#define YSCR_FLIP_OCCLUDED      0x008u /* the OS said the window is hidden */
#define YSCR_FLIP_GRID_UNSTABLE 0x010u /* this vblank was off the grid     */
#define YSCR_FLIP_EARLY         0x020u /* shown before the planned vblank  */
#define YSCR_FLIP_SKIPPED       0x040u /* never shown: a later present took
                                          * its vblank; onset 0             */
#define YSCR_FLIP_CANCELED      0x080u /* never shown: canceled; onset 0  */
#define YSCR_FLIP_ONSET_PLANNED 0x100u /* onset is the vblank the system
                                          * planned, not one it observed    */
#define YSCR_FLIP_BELOW_TIER    0x200u /* tier worse than desc.min_tier   */
#define YSCR_FLIP_CODE_AT_RISK  0x400u /* record.code_risk is not 0; not in
                                          * the ring's mode word (CODES)    */
#define YSCR_FLIP_TEXT_INPUT    0x800u /* planned while text input was on:
                                          * keys were off the raw path; not
                                          * in the ring's mode word (INPUT) */
#define YSCR_FLIP_UNSYNCED     0x1000u /* the sync guard fired: flips are not
                                          * synced to the vblank, the screen
                                          * is untimed (tier 3); not in the
                                          * ring's mode word (SYNC GUARD)   */

/* How far a flip's onset can be trusted, from its backend, path and the
 * source of its time (TIERS in the manual). Lower is better. */
typedef enum yscr_tier {
    YSCR_TIER_UNKNOWN = 0,
    YSCR_TIER_1       = 1,  /* an OS vblank time for a flip it observed   */
    YSCR_TIER_2       = 2,  /* good under stated conditions only          */
    YSCR_TIER_3       = 3,  /* runs for development; onset not a measurement */
    YSCR_TIER_SIM     = 4,  /* the simulated display                      */
    YSCR_TIER_WEB     = 5   /* a browser's frame callback: an estimate with
                             * the compositor's delay unknown; the lowest  */
} yscr_tier;

/* The ring record's mode word, u.u16[5]. */
#define YSCR_EV_PATH_OF(w)  ((unsigned)(w) & 0x7u)
#define YSCR_EV_FLAGS_OF(w) (((unsigned)(w) >> 3) & 0x3FFu)
#define YSCR_EV_TIER_OF(w)  ((unsigned)(w) >> 13)

/* Ring record kinds under YRT_SRC_SCREEN. */
#define YSCR_EV_FLIP      1u
#define YSCR_EV_PATH      2u
#define YSCR_EV_MODE      3u
#define YSCR_EV_REPRESENT 4u   /* reserved for variable refresh           */
#define YSCR_EV_TRIGGER   5u   /* one at-onset trigger (TRIGGERS)         */
#define YSCR_EV_CODE      6u   /* the codes in one flip (CODES)           */
#define YSCR_EV_ABORT     7u   /* one abort, as begin() reports it (ABORT) */
#define YSCR_EV_PANIC     8u   /* the watchdog ends the process, or releases
                                * the display (u.u32[1] 1; PANIC)           */
#define YSCR_EV_TEXT_INPUT 9u  /* text input on or off (INPUT)            */
#define YSCR_EV_DEVICE    10u  /* an input device present, added, removed (INPUT) */
#define YSCR_EV_SUBFRAMES 18u  /* yscr_set_subframes() (SUB-FRAMES)        */

/* YSCR_EV_DEVICE: u.u32[0] the kind, u.u32[1] the change. */
#define YSCR_DEV_KEYBOARD 1u
#define YSCR_DEV_MOUSE    2u
#define YSCR_DEV_GAMEPAD  3u
#define YSCR_DEV_TOUCH    4u
#define YSCR_DEV_PEN      5u
#define YSCR_DEV_PRESENT  0u   /* there at open                            */
#define YSCR_DEV_ADDED    1u
#define YSCR_DEV_REMOVED  2u
#define YSCR_DEV_NAME_OF(e) ((const char*)(e)->u.bytes + 16)   /* NUL-terminated, at most 23 */

/* YSCR_EV_RAW_MICE: the raw mouse reader's state changed (INPUT, "Raw
 * mice"). u.u32[0] one of these, u.u32[1] the events lost so far. */
#define YSCR_EV_RAW_MICE        11u
#define YSCR_RAW_MICE_ON         1u   /* registered at open                 */
#define YSCR_RAW_MICE_REGISTERED 2u   /* registered again after a loss     */
#define YSCR_RAW_MICE_SUSPENDED  3u   /* SDL relative mode holds the mice  */

/* desc.raw_mice's report is ysp/input.h's yin_mouse_report (v0.4.0). */
#define YSCR_MOUSE_LEFT            YIN_MOUSE_LEFT
#define YSCR_MOUSE_RIGHT           YIN_MOUSE_RIGHT
#define YSCR_MOUSE_MIDDLE          YIN_MOUSE_MIDDLE
#define YSCR_MOUSE_X1              YIN_MOUSE_X1
#define YSCR_MOUSE_X2              YIN_MOUSE_X2
#define YSCR_MOUSE_ABSOLUTE        YIN_MOUSE_ABSOLUTE
#define YSCR_MOUSE_VIRTUAL_DESKTOP YIN_MOUSE_VIRTUAL_DESKTOP
#define YSCR_MOUSE_UNLISTED        YIN_MOUSE_UNLISTED
typedef yin_mouse_report yscr_mouse_event;

/* YSCR_EV_INPUT_LOST: the input bridge lost or delayed events since the
 * last record (INPUT, "The input bridge"). u.u32[0] records overwritten
 * before they were decoded, [1] doorbells SDL refused, [2] decodes that
 * found no record, [3] doorbells waiting to be pushed again; all totals. */
#define YSCR_EV_INPUT_LOST 12u

/* YSCR_EV_KEY_DOUBLE: one dropped second report of a key press (INPUT,
 * "Second key reports"). t_ns the report's time, u.i64[0] its time minus
 * the kept report's (ns), u.u32[2] the scancode, u.u32[3] its device,
 * u.u32[4] the kept report's device. */
#define YSCR_EV_KEY_DOUBLE 13u

/* YSCR_EV_UNSYNCED: the sync guard fired, once per open (SYNC GUARD).
 * t_ns the onset of the flip that fired it, aux desc.display_index,
 * u.u32[0] the rule (YSCR_SYNC_RULE_*), u.u32[1] flips with evidence in
 * the window, u.u32[2] the window's flips, u.u32[3] presents and u.u32[4]
 * refreshes of the rate block (0 for the flip rule), u.i64[3] the frame
 * index of that flip. */
#define YSCR_EV_UNSYNCED 14u
#define YSCR_SYNC_RULE_FLIPS 1u   /* at least 32 of the last 64 flips     */
#define YSCR_SYNC_RULE_RATE  2u   /* more presents than refreshes + 8     */

/* YSCR_EV_DEPTH: the depth changed (DEPTH). t_ns when, aux
 * desc.display_index, u.u16[0] the old depth (0 at open), u.u16[1] the new,
 * u.u16[2] the reason (YSCR_DEPTH_*), u.u16[3] the path, u.i64[1] the
 * frame whose flip record brought the change (-1 at open). */
#define YSCR_EV_DEPTH 15u

/* YSCR_EV_MODE's u.i32[5]: how the backend was chosen (BACKENDS). */
#define YSCR_AUTO_NAMED       0   /* desc.backend named it                 */
#define YSCR_AUTO_COMPOSITION 1   /* AUTO, and COMPOSITION opened          */
#define YSCR_AUTO_FALLBACK    2   /* AUTO, COMPOSITION refused: DXGI_FLIP  */
#define YSCR_DEPTH_OPEN    1u   /* measured at open, or the path's at open */
#define YSCR_DEPTH_PATH    2u   /* the path changed                       */
#define YSCR_DEPTH_PIN     3u   /* desc.depth, at open                    */
#define YSCR_DEPTH_LEARNER 4u   /* desc.depth_learn: misses or evidence   */
#define YSCR_DEPTH_EARLY   5u   /* DXGI_FLIP: a flip not held showed early */

/* --- settling at open (SETTLE) ------------------------------------------- */

/* desc.settle, and the YSP_SETTLE environment variable (off, warn,
 * strict), which overrides it. */
#define YSCR_SETTLE_AUTO   0   /* strict fullscreen; warn in a window      */
#define YSCR_SETTLE_STRICT 1   /* open() fails and names the condition     */
#define YSCR_SETTLE_WARN   2   /* open() succeeds; describe and ring say so */
#define YSCR_SETTLE_OFF    3   /* no settling; recorded as SKIPPED          */

/* yscr_settle_info.result; YSCR_EV_SETTLE's u.u16[0]. */
#define YSCR_SETTLED        1u
#define YSCR_SETTLE_FAILED  2u   /* the cap came first                       */
#define YSCR_SETTLE_SKIPPED 3u   /* off, SIM, or no OS vblank times          */
#define YSCR_SETTLE_ABORTED 4u   /* an abort came; begin() reports it         */

/* Where the mode came from: u.u16[2]. */
#define YSCR_SETTLE_SRC_DEFAULT 0u   /* desc.settle AUTO                     */
#define YSCR_SETTLE_SRC_DESC    1u   /* desc.settle named it                 */
#define YSCR_SETTLE_SRC_ENV     2u   /* YSP_SETTLE                           */
#define YSCR_SETTLE_SRC_BACKEND 3u   /* SIM, or a presenter without OS times */

/* The condition not met at the cap, or the last that broke a run of clean
 * flips: u.u16[3]. */
#define YSCR_SETTLE_C_NONE     0u
#define YSCR_SETTLE_C_ANCHOR   1u   /* no OS vblank time yet: a guessed grid */
#define YSCR_SETTLE_C_STATS    2u   /* no OS statistic, or occluded          */
#define YSCR_SETTLE_C_EARLY    3u
#define YSCR_SETTLE_C_LATE     4u   /* dropped, or a late target            */
#define YSCR_SETTLE_C_GRID     5u   /* an OS time off the grid               */
#define YSCR_SETTLE_C_TIER     6u   /* above 1 fullscreen, above 2 a window  */
#define YSCR_SETTLE_C_PATH     7u
#define YSCR_SETTLE_C_DEPTH    8u
#define YSCR_SETTLE_C_SPREAD   9u   /* the last 20 vblank intervals          */
#define YSCR_SETTLE_C_UNSYNCED 10u  /* the sync guard fired                  */

/* YSCR_EV_SETTLE: open's settling, once per open, at its end (also when
 * skipped). t_ns then, aux desc.display_index, u.u16[0] the result, [1]
 * the mode applied (STRICT, WARN or OFF), [2] the source, [3] the
 * condition, u.i64[1] ns from the open() call, u.u32[4] presents since the
 * open() call, [5] clean flips in a row at the end, [6] the spread's SD in
 * ns (0xFFFFFFFF: fewer than 20 intervals), u.i32[7] the mean interval
 * minus the mode's period, ns, u.u32[8] how the window got the foreground
 * (YSCR_FG_*, FOREGROUND), [9] desc.foreground as applied (HONOR or
 * FORCE; 0 without a window). */
#define YSCR_EV_SETTLE 16u

/* YSCR_EV_VISIBILITY: the page was hidden or shown (BACKENDS, WEB). t_ns
 * the DOM event's time, aux desc.display_index, u.u32[0] 1 visible, 0
 * hidden; written by the begin() after the change. */
#define YSCR_EV_VISIBILITY 17u

/* desc.window_thread (WINDOW THREAD, v0.10.0). */
#define YSCR_WINDOW_THREAD_AUTO 0  /* on for DXGI_FLIP and COMPOSITION         */
#define YSCR_WINDOW_THREAD_ON   1  /* on, or open() fails                      */
#define YSCR_WINDOW_THREAD_OFF  2  /* the frame thread owns the window (0.9.0) */

/* desc.foreground (FOREGROUND). */
#define YSCR_FOREGROUND_AUTO  0   /* FORCE fullscreen, HONOR in a window */
#define YSCR_FOREGROUND_HONOR 1   /* take what the OS policy gives       */
#define YSCR_FOREGROUND_FORCE 2   /* raise again with SDL's force hint   */

/* How the window got the foreground: yscr_settle_info.foreground and
 * YSCR_EV_SETTLE's u.u32[8]. */
#define YSCR_FG_NA      0u   /* no window (SIM, CUSTOM), or not Windows      */
#define YSCR_FG_GRANTED 1u   /* the OS gave it at the first raise            */
#define YSCR_FG_FORCED  2u   /* the OS refused; the forced raise took it     */
#define YSCR_FG_REFUSED 3u   /* another window has it: keys go there         */

/* What open's settling did (SETTLE), from yscr_settle_check(). */
typedef struct yscr_settle_info {
    uint32_t result;          /* YSCR_SETTLED ...; 0 when not open          */
    uint32_t mode;            /* applied: STRICT, WARN or OFF               */
    uint32_t source;          /* YSCR_SETTLE_SRC_*                          */
    uint32_t condition;       /* YSCR_SETTLE_C_*                            */
    int64_t  ns;              /* from the open() call to the result         */
    int32_t  flips;           /* presents since the open() call             */
    int32_t  run;             /* clean flips in a row at the end            */
    int32_t  need;            /* the run asked for (desc.settle_flips)      */
    uint32_t foreground;      /* YSCR_FG_* (FOREGROUND)                     */
    int64_t  min_ns, max_ns;  /* the minimum and the cap applied            */
    int64_t  spread_sd_ns;    /* -1: fewer than 20 intervals                */
    int64_t  spread_mean_ns;  /* mean interval minus the mode's period      */
    int64_t  hook_ns;         /* desc.on_context's time; added to the cap  */
    char     message[256];    /* what happened, for the operator            */
} yscr_settle_info;

/* What the sync guard saw (SYNC GUARD), from yscr_sync_check(). Counts are
 * of flips with an OS time since open, after open's own black frames. */
typedef struct yscr_sync_info {
    int32_t  untimed;        /* 1: the guard fired; stays until close       */
    uint32_t rule;           /* YSCR_SYNC_RULE_* that fired it; 0           */
    int64_t  fired_index;    /* frame index of the flip that fired it; -1   */
    int32_t  window;         /* flips in the window, at most 64             */
    int32_t  evidence;       /* of them, flips with evidence of no sync     */
    int32_t  peak;           /* the most evidence one window held since
                              * open: the margin to 32                      */
    uint32_t observed;       /* flips with an OS time, total                */
    uint32_t same_refresh;   /* evidence: two flips in one refresh          */
    uint32_t no_wait;        /* evidence: shown in the refresh it was
                              * presented in, with no vblank between        */
    uint32_t torn;           /* evidence: over a quarter period before the
                              * vblank its count names                      */
    uint32_t block_presents; /* the rate block so far: presents completed   */
    uint32_t block_refreshes;/* ... and refreshes between its flips         */
    char     message[512];   /* "" until it fires; then the reason and the
                              * driver settings that force vsync off        */
} yscr_sync_info;

/* The bridge's counters, totals since the process started. */
typedef struct yscr_input_stats {
    uint32_t stored;        /* events stored by yscr_push_input() and raw mice */
    uint32_t overwritten;   /* records overwritten before anyone decoded them  */
    uint32_t refused;       /* doorbells SDL refused (its queue full)          */
    uint32_t pending;       /* refused doorbells not pushed again yet          */
    uint32_t lost;          /* doorbells decoded after their record was gone   */
    uint32_t key_doubles;   /* second key-downs dropped (v0.4.1)               */
    uint32_t key_double_ups;/* their key-ups dropped                           */
    uint32_t closed;        /* pushes refused, YSCR_ERR_CLOSED (v0.22.0)       */
    uint32_t sdl_kept;      /* closes that left SDL's video up: a push still
                             * inside after 1 s (v0.22.0; INPUT, "The gate") */
    uint32_t close_refused; /* yscr_close() calls refused inside a push's
                             * SDL event watch (v0.22.0)                    */
} yscr_input_stats;

/* --- abort and panic (ABORT, PANIC) --------------------------------------- */

/* yscr_frame.abort: why begin() returned YSCR_QUIT. Several can be set. */
#define YSCR_ABORT_KEY     0x01u /* the abort combination (desc.abort_keys)  */
#define YSCR_ABORT_CLOSE   0x02u /* the window's close request: close button,
                                    * taskbar, Task Manager's "End task"     */
#define YSCR_ABORT_ALT_F4  0x04u /* Alt+F4                                   */
#define YSCR_ABORT_QUIT    0x08u /* SDL's quit event: Ctrl+C in the console,
                                    * logoff, the last window closed          */
#define YSCR_ABORT_REQUEST 0x10u /* yscr_request_abort()                   */
#define YSCR_ABORT_PANIC   0x20u /* the panic released the display: close
                                    * the screen (PANIC; v0.10.0)             */

/* yscr_abort_keys.mods. Either side's key counts. */
#define YSCR_MOD_SHIFT 0x01u
#define YSCR_MOD_CTRL  0x02u
#define YSCR_MOD_ALT   0x04u
#define YSCR_MOD_GUI   0x08u
#define YSCR_MOD_NONE  0x80u     /* the key alone: no modifier needed        */

#define YSCR_KEY_ESCAPE 0x1Bu    /* SDLK_ESCAPE, so this header needs no SDL */

/* The exit code of a process the panic watchdog ends. */
#define YSCR_PANIC_EXIT_CODE 99

/* The abort combination. Zero: Shift+Esc. */
typedef struct yscr_abort_keys {
    bool     off;   /* no key aborts; close, Alt+F4, quit and requests still do */
    uint32_t key;   /* an SDL keycode (SDL_Keycode); 0 = YSCR_KEY_ESCAPE      */
    uint32_t mods;  /* YSCR_MOD_* that must all be held; 0 = YSCR_MOD_SHIFT */
} yscr_abort_keys;

typedef void (*yscr_panic_fn)(void* ctx);

/* desc.on_context (CONTEXT HOOK): once per open, when the GL context
 * exists, before the warm-up and settling. */
struct yscr_screen;
typedef void (*yscr_context_fn)(void* ctx, struct yscr_screen* s);

/* Patch corners. */
#define YSCR_TOP_LEFT     0
#define YSCR_TOP_RIGHT    1
#define YSCR_BOTTOM_LEFT  2
#define YSCR_BOTTOM_RIGHT 3
#define YSCR_PATCH_DEFAULT_SIZE 32

typedef enum yscr_backend {
    YSCR_BACKEND_AUTO = 0,       /* COMPOSITION where it runs, else DXGI_FLIP */
    YSCR_BACKEND_DXGI_FLIP,      /* Windows 10 and 11                      */
    YSCR_BACKEND_COMPOSITION,    /* Windows 11 composition swapchain       */
    YSCR_BACKEND_GLX_OML,        /* Linux X11                              */
    YSCR_BACKEND_WAYLAND,        /* stub                                   */
    YSCR_BACKEND_METAL,          /* macOS: CAMetalLayer, ANGLE's Metal back end */
    YSCR_BACKEND_WEB,            /* Emscripten: WebGL2, requestAnimationFrame */
    YSCR_BACKEND_SIM,            /* no window, a vblank grid on ysp_rt     */
    YSCR_BACKEND_CUSTOM          /* desc.presenter                         */
} yscr_backend;

typedef enum yscr_kind {
    YSCR_FIXED_GRID = 1,
    YSCR_CONTINUOUS = 2,
    YSCR_CALLBACK   = 3
} yscr_kind;

typedef enum yscr_path {
    YSCR_PATH_UNKNOWN     = 0,
    YSCR_PATH_COMPOSED    = 1,
    YSCR_PATH_OVERLAY     = 2,
    YSCR_PATH_INDEPENDENT = 3,
    YSCR_PATH_SIMULATED   = 4,
    YSCR_PATH_BROWSER     = 5   /* the browser's compositor (BACKENDS, WEB) */
} yscr_path;

/* A display mode. The refresh is a rational in Hz. */
typedef struct yscr_mode {
    int32_t  w, h;           /* pixels                                      */
    int32_t  refresh_num;    /* 0 = unknown                                  */
    int32_t  refresh_den;
    int64_t  period_ns;      /* refresh_den * 1e9 / refresh_num, rounded     */
    uint32_t format;         /* SDL pixel format                             */
    float    density;
} yscr_mode;

typedef struct yscr_display_info {
    uint32_t    id;          /* the header's id (DISPLAY IDS): SDL's id of the
                              * display at its first list; for the header's
                              * calls, not SDL's                             */
    char        name[64];
    int32_t     x, y, w, h;  /* desktop bounds                               */
    yscr_mode desktop;
    bool        primary;
    char        x_display[64];/* X11 (GLX build): the X display and screen the
                               * display is on, ":0.1"; "" elsewhere or when
                               * the RandR walk does not give SDL's list.
                               * Two monitors of one model at one set of
                               * bounds on two X screens differ only here.
                               * 64 holds a host name, ":10.0" and more. */
} yscr_display_info;

typedef struct yscr_caps {
    yscr_kind    kind;
    yscr_backend backend;
    int64_t  period_ns;        /* FIXED_GRID, CALLBACK: the mode's period     */
    int64_t  min_interval_ns;  /* CONTINUOUS                                  */
    int64_t  max_interval_ns;
    bool     native_target;    /* the OS takes a target vblank or time        */
    bool     hw_onset;         /* onsets are OS vblank timestamps             */
    bool     vrr_capable;      /* necessary, not sufficient                   */
    int32_t  max_in_flight;    /* 1; METAL 2                                  */
    yscr_mode mode;          /* the mode obtained, read back from the OS    */
    yscr_tier worst_tier;    /* the worst tier of any flip since open       */
    bool     raw_keyboard;     /* keys come on SDL's raw path now (INPUT)     */
    bool     os_input_stamps;  /* yscr_event_input() gives keys and mouse
                                * buttons their OS event's time (macOS:
                                * NSEvent.timestamp; Linux X11: the kernel's
                                * evdev time, keys only; INPUT); set
                                * yin_sdl_ctx.os_stamps from it            */
    int64_t  margin_ns;        /* the presenter's: the least time before a
                                * vblank at which a present can still make
                                * it; 0 = the core's (P/8, at most 1 ms)    */
} yscr_caps;

typedef struct yscr_patch {
    bool    on;
    int32_t size;              /* pixels, square; 0 = YSCR_PATCH_DEFAULT_SIZE */
    int32_t corner;            /* YSCR_TOP_LEFT .. YSCR_BOTTOM_RIGHT        */
} yscr_patch;

/* --- codes: exact device values in the frame (CODES) ---------------------- */

#define YSCR_MAX_CODES        8
#define YSCR_CODE_ROW_PIXELS  1024   /* all ROW slots together             */
#define YSCR_CODE_HOLD        (-1)   /* frames: until changed              */

typedef enum yscr_code_kind {
    YSCR_CODE_SOLID = 0,     /* a rectangle of one value                     */
    YSCR_CODE_ROW   = 1      /* w pixels of one row, each its own value      */
} yscr_code_kind;

/* A code slot, declared at open. Values are 0xBBGGRR: red in bits 0 to 7. */
typedef struct yscr_code_slot {
    int32_t  kind;             /* yscr_code_kind                             */
    int32_t  x, y;             /* display pixels, top-left origin              */
    int32_t  w, h;             /* ROW: w pixels; h is taken as 1               */
    uint32_t rest;             /* the value between codes, every pixel         */
} yscr_code_slot;

/* One code as the swap path draws it this flip. */
typedef struct yscr_code_draw {
    int32_t         x, y, w, h;
    uint32_t        value;     /* SOLID                                        */
    const uint32_t* px;        /* ROW: w values; NULL for SOLID                */
} yscr_code_draw;

/* record.code_risk: why a code pixel may not reach the display exactly. */
#define YSCR_CODE_RISK_COMPOSED       0x0001u /* this flip went through DWM */
#define YSCR_CODE_RISK_ADVANCED_COLOR 0x0002u /* HDR or auto color management */
#define YSCR_CODE_RISK_GAMMA          0x0004u /* the OS ramp is not identity  */
#define YSCR_CODE_RISK_SCALED         0x0008u /* mode is not the panel's own  */
#define YSCR_CODE_RISK_UNVERIFIED     0x0010u /* the open-time self test did not run */
#define YSCR_CODE_RISK_VERIFY_FAILED  0x0020u /* a read-back differed (sticky) */
#define YSCR_CODE_RISK_STATE_UNKNOWN  0x0040u /* the display state was not readable */

/* --- triggers at onset (TRIGGERS) ----------------------------------------- */

#define YSCR_MAX_TRIGGERS 8
#define YSCR_MAX_JOBS     16

/* yscr_trigger_info.flags and yscr_trigger_result.flags */
#define YSCR_TRIG_MOVED       0x0001u /* armed for a later vblank than planned */
#define YSCR_TRIG_FIRED_EARLY 0x0002u /* fired, then the frame was shown later */
#define YSCR_TRIG_FIRED_LATE  0x0004u /* fired, then the frame was shown earlier */
#define YSCR_TRIG_WORKER_LATE 0x0008u /* fired over 1 ms after its deadline    */
#define YSCR_TRIG_CANCELED    0x0010u /* never fired: its flip was not shown   */
#define YSCR_TRIG_FLUSHED     0x0020u /* run early by close()                  */
#define YSCR_TRIG_NOT_SHOWN   0x0040u /* its flip was skipped or canceled      */
#define YSCR_TRIG_PENDING     0x0080u /* not fired yet when reported           */
#define YSCR_TRIG_GPU_MOVED   0x0100u /* moved: the GPU had not finished       */
#define YSCR_TRIG_ESTIMATED   0x0200u /* its flip has no OS time               */

typedef struct yscr_trigger_info {
    int64_t  deadline_ns;      /* planned vblank + onset offset + channel offset */
    int64_t  fired_ns;         /* the clock as the callback starts            */
    int64_t  woke_ns;          /* the clock as ysp/rt.h's worker entered the
                                * job, after its spin: woke_ns - deadline_ns
                                * is ysp/rt.h's own lateness                */
    int64_t  lock_ns;          /* then the wait for the trigger lock         */
    int64_t  frame;            /* flip index; -1 for yscr_trigger_at()      */
    uint32_t code;
    uint16_t channel;
    uint16_t flags;            /* MOVED, GPU_MOVED, FLUSHED                   */
} yscr_trigger_info;

typedef void (*yscr_trigger_fn)(void* ctx, const yscr_trigger_info* info);

typedef struct yscr_trigger_desc {
    yscr_trigger_fn fn;
    void*       ctx;
    int64_t     offset_ns;     /* added to the planned vblank + onset offset  */
    const char* name;
} yscr_trigger_desc;

typedef struct yscr_trigger_result {
    int64_t  deadline_ns;
    int64_t  fired_ns;         /* 0 = not fired                               */
    int64_t  onset_ns;         /* the flip's onset; 0 = not shown             */
    int64_t  frame;
    uint32_t code;
    uint16_t channel;
    uint16_t flags;
    int32_t  mismatch;         /* vblank shown minus vblank fired for         */
    int32_t  reserved_;
} yscr_trigger_result;

/* What yscr_on_present()'s callback gets. */
typedef struct yscr_present_info {
    int64_t index;             /* frame number                                */
    int64_t onset;             /* begin()'s predicted onset                   */
    int32_t w, h;              /* drawable pixels                             */
    int32_t rows_top_down;     /* 1: GL row 0 is the top of the screen        */
    int32_t reserved_;
} yscr_present_info;

/* The record of one flip. */
typedef struct yscr_record {
    int64_t  index;      /* frame number                                      */
    int64_t  target;     /* t passed to flip_at, RT ns                         */
    int64_t  planned;    /* the vblank time the flip was planned for (+offset) */
    int64_t  onset;      /* estimated onset, RT ns (+offset); 0 while pending */
    int64_t  residual;   /* onset - target                                    */
    uint32_t dropped;    /* vblanks between planned and actual                */
    uint8_t  path;       /* yscr_path                                       */
    uint8_t  tier;       /* yscr_tier                                       */
    uint16_t flags;      /* YSCR_FLIP_*                                     */
    uint32_t phase_ns[YSCR_N_PHASES];
    uint16_t code_risk;  /* YSCR_CODE_RISK_*; 0 on a screen with no codes   */
    uint8_t  subframes;  /* v0.21: n of the sub-frame layout at this flip; 0
                          * = none (SUB-FRAMES)                            */
    uint8_t  subframes_gen; /* which layout: yscr_set_subframes() calls, mod 256 */
} yscr_record;

/* --- sub-frames (SUB-FRAMES, v0.21) ----------------------------------- */

#define YSCR_MAX_SUBFRAMES 12

/* yscr_subframe.channel: the values of ysp/dpx.h's YDPX_CH_*. */
#define YSCR_SUB_RGB 0     /* all three channels, in color                  */
#define YSCR_SUB_R   1     /* the red channel, shown as grey                */
#define YSCR_SUB_G   2
#define YSCR_SUB_B   3

/* One sub-frame: the part of the input frame a device shows in one slot
 * of it, and when. The fields of ysp/dpx.h's ydpx_subframe, less view. */
typedef struct yscr_subframe {
    int32_t x, y, w, h;   /* the rectangle in the frame, pixels, origin top left */
    int32_t channel;      /* YSCR_SUB_*                                    */
    int32_t reserved_;
    int64_t onset_ns;     /* from the start of the input frame's display   */
    int64_t dur_ns;       /* how long the slot lasts                       */
} yscr_subframe;

/* What a device shows of one input frame: ydpx_subframes_get()'s values,
 * copied by the caller (this header includes no device header). */
typedef struct yscr_subframes {
    int32_t       n;            /* sub-frames per input frame; 0 = none     */
    int32_t       reserved_;
    int64_t       period_ns;    /* the input period the onsets come from: the
                                 * device's measurement                     */
    int64_t       latency_ns;   /* from the flip's onset to the display of
                                 * the frame's first slot; ysp/dpx.h gives an
                                 * upper bound                              */
    yscr_subframe s[YSCR_MAX_SUBFRAMES];
} yscr_subframes;

typedef void (*yscr_flip_fn)(void* ctx, const yscr_record* r,
                               const yscr_trigger_result* trig, int n_trig);
typedef void (*yscr_present_fn)(void* ctx, const yscr_present_info* info);

/* What the frame loop draws for. */
typedef struct yscr_frame {
    int64_t onset;       /* predicted onset of this frame's flip, RT ns       */
    int64_t period;      /* ns; 0 when there is no fixed period                */
    int64_t index;       /* frame number, 0 for the first                     */
    int64_t vblank;      /* the vblank count it is planned for                */
    const yscr_record* last; /* newest completed flip record; NULL before one */
    /* Every flip record completed since the begin() before this one, in
     * completion order (records complete in begin(), flip_at(),
     * wait_flip()); last is the final one. Valid until the next begin(). */
    const yscr_record* done;
    int32_t  n_done;
    uint32_t done_lost;  /* records that did not fit (YSCR_MAX_DONE), since open */
    /* Set only when begin() returns YSCR_QUIT (every other field is then
     * 0): the aborts since the last report (ABORT). */
    uint32_t abort;          /* YSCR_ABORT_*                               */
    int32_t  abort_presses;  /* presses of the abort combination in it       */
    int64_t  abort_ns;       /* the first one's time, RT ns                  */
} yscr_frame;

/* The records one yscr_frame can carry in done. One frame in flight
 * completes at most a few per begin(); more means begin() was not called
 * while many flips completed. */
#define YSCR_MAX_DONE 16

/* Native handles of a swap path on Windows (yscr_native()). */
typedef struct yscr_native_info {
    void*    d3d11_device;   /* ID3D11Device*, the device ANGLE renders with  */
    void*    d3d11_context;  /* its immediate ID3D11DeviceContext*            */
    void*    egl_display;    /* ANGLE's EGLDisplay                            */
    uint32_t luid_low;       /* the adapter's LUID (DXGI_ADAPTER_DESC.AdapterLuid) */
    int32_t  luid_high;
    int32_t  video;          /* 1: made with D3D11_CREATE_DEVICE_VIDEO_SUPPORT */
    int32_t  mt_protected;   /* 1: multithread protection is on               */
} yscr_native_info;

/* --- presenter (the swap-path interface) ------------------------------- */

/* A GL or EGL entry point. Cast it to the function's own type to call it;
 * ISO C converts between function pointer types, not to and from void*. */
typedef void (*yscr_proc)(void);

#define YSCR_PRESENTER_VERSION 2

typedef struct yscr_vblank {
    uint64_t present_id;     /* the present it completes; 0 = a bare vblank */
    int64_t  t_ns;           /* vblank time on the ysp_rt clock              */
    int64_t  count;          /* vblank counter                               */
    uint8_t  path;           /* yscr_path                                  */
    uint8_t  tier;           /* yscr_tier; 0 = from the path               */
    uint16_t flags;          /* OCCLUDED, SKIPPED, CANCELED, ONSET_PLANNED;
                              * t_ns 0 = no time (the core estimates)       */
    uint32_t reserved_;
} yscr_vblank;

typedef struct yscr_present_req {
    uint64_t present_id;     /* from the core, increasing                    */
    int64_t  target_count;   /* the vblank to show on; 0 = the next one      */
    int64_t  target_ns;      /* the same vblank as a time                    */
    int32_t  hold;           /* 1                                            */
    int32_t  patch_on;       /* paint the patch, when draws_patch            */
    int32_t  patch_x, patch_y, patch_w, patch_h;   /* pixels, top-left origin */
    float    patch_value;    /* gray, 0..1                                   */
    int32_t  verify;         /* 1: read the codes back (draws_patch)         */
    const yscr_code_draw* codes;      /* drawn after the patch, when draws_patch */
    int32_t  n_codes;
    int32_t  reserved_;
} yscr_present_req;

typedef struct yscr_presenter_open {
    struct SDL_Window*  window;    /* NULL when the presenter needs none     */
    uint32_t            display;   /* needs_window: SDL's id of the display
                                    * asked for, as resolved before the
                                    * window is made (the window may land
                                    * elsewhere: yscr_get_display()); else
                                    * desc.display as given                */
    const yscr_mode*  mode;
    const char*         angle_dir;
    int64_t             sim_period_ns;
    int32_t             n_codes;   /* code slots: run the code self test      */
    int32_t             want_gpu_done;  /* desc.trigger_fence: set up gpu_done */
    /* Written by a presenter that draws codes and reads them back: */
    uint32_t*           code_checked;  /* codes compared                     */
    uint32_t*           code_failed;   /* codes that differed                */
    int32_t*            code_selftest; /* 1 passed, -1 failed, 0 not run     */
    int32_t             d3d11_video;   /* desc.d3d11_video                   */
    int32_t             color_depth;   /* desc.color_depth: 0 or 8, or 10    */
} yscr_presenter_open;

typedef struct yscr_presenter {
    uint32_t    version;           /* YSCR_PRESENTER_VERSION               */
    const char* name;
    bool        needs_window;      /* the core creates the SDL window        */
    bool        waits_block;       /* acquire() blocks the thread            */
    bool        draws_patch;       /* present() paints the patch itself      */
    int   (*open)(void* ctx, const yscr_presenter_open* in, yscr_caps* caps,
                  char* err, size_t err_cap);
    void  (*close)(void* ctx);
    int   (*acquire)(void* ctx, int64_t deadline_ns, yscr_vblank* newest);
    int   (*present)(void* ctx, const yscr_present_req* req);
    int   (*completions)(void* ctx, yscr_vblank* out, int cap);
    yscr_proc (*gl_proc)(void* ctx, const char* name); /* may be NULL        */
    void  (*bind)(void* ctx);                         /* may be NULL           */
    int   (*describe)(void* ctx, char* buf, size_t cap); /* may be NULL        */
    /* The highest present_id whose GPU work has finished, or 0 if unknown.
     * Called from the trigger worker thread; may be NULL. */
    uint64_t (*gpu_done)(void* ctx);
} yscr_presenter;

/* --- open ---------------------------------------------------------------- */

typedef struct yscr_desc {
    uint32_t       display;          /* an id from yscr_displays() (DISPLAY IDS); 0 = primary (GLX_OML: of $DISPLAY's X screen) */
    yscr_mode    mode;             /* zero = the desktop mode                */
    bool           windowed;
    int32_t        window_w, window_h;  /* windowed; 0 = 800 x 600            */
    yscr_backend backend;          /* 0 = AUTO                               */
    double         lead;             /* 0 = 0.5; YSCR_LEAD_NONE              */
    yrt_ring*    ring;             /* flip records; NULL = none              */
    uint32_t       display_index;    /* aux of every record                    */
    yscr_patch   patch;
    bool           show_cursor;
    yscr_abort_keys abort_keys;    /* zero: Shift+Esc (ABORT)                */
    bool           vrr;              /* refused                                */
    int32_t        min_tier;         /* 0 = off; else flag flips worse than it */
    int64_t        onset_offset_ns;
    int64_t        sim_period_ns;    /* BACKEND_SIM; 0 = 1e9 / 60              */
    const char*    angle_dir;
    const yscr_presenter* presenter;   /* BACKEND_CUSTOM                     */
    void*          presenter_ctx;
    /* codes (CODES) */
    yscr_code_slot codes[YSCR_MAX_CODES];
    int32_t        n_codes;
    int32_t        verify_codes;     /* read the codes back every N flips; 0 = off */
    bool           codes_strict;     /* open() fails when codes are at risk   */
    /* the OS gamma ramp (OS GAMMA) */
    bool           keep_os_gamma;    /* fullscreen: leave the OS ramp alone   */
    /* triggers at onset (TRIGGERS) */
    bool           trigger_fence;    /* move a trigger when the GPU is late   */
    int32_t        trigger_cpu;      /* 0 = default: E-cores on a hybrid CPU (TRIGGERS);
                                      * k > 0 = logical CPU k - 1; -1 = ysp/rt.h's */
    int64_t        trigger_spin_ns;  /* the worker's spin window, ns; 0 = ysp_rt's default */
    const yscr_trigger_desc* triggers;  /* copied at open                   */
    int32_t        n_triggers;
    /* the panic watchdog (PANIC); Windows, fullscreen */
    bool           panic;            /* arm it; off by default                 */
    int32_t        panic_presses;    /* abort presses that panic; 0 = 3        */
    int64_t        panic_window_ns;  /* ... within this time; 0 = 2 s          */
    int64_t        panic_grace_ns;   /* no panic this long after begin()
                                      * reported an abort; 0 = 10 s           */
    yscr_panic_fn panic_fn;        /* last words, on another thread; NULL = none */
    void*          panic_ctx;
    /* the window icon (WINDOW ICON) */
    const uint8_t* icon_rgba;        /* icon_w x icon_h RGBA, top row first;
                                      * NULL = the header's impossible cube   */
    int32_t        icon_w, icon_h;   /* 1 to 256                               */
    bool           icon_sdl;         /* keep SDL's own icon                    */
    /* the D3D11 device for a video decoder (NATIVE HANDLES) */
    bool           d3d11_video;      /* VIDEO_SUPPORT and multithread protection */
    /* input (INPUT) */
    bool           gamepads;         /* start SDL's gamepad subsystem and open
                                      * every gamepad                         */
    bool           raw_mice;         /* read every mouse's reports on a thread:
                                      * per device, raw-timed (Windows, macOS,
                                      * Linux X11) */
    bool           keep_synthetic;   /* yscr_event_input() keeps the events SDL
                                      * makes from another device (a tablet's
                                      * mouse events), flagged YIN_SYNTHETIC */
    int64_t        key_dedup_ns;     /* yscr_event_input() drops a key's second
                                      * report within this time; 0 = 50 ms,
                                      * < 0 = off, at most 1 s (INPUT)       */
    /* the depth (DEPTH) */
    int32_t        depth;            /* 0 = from the path; 1 to 8 pins it    */
    bool           depth_learn;      /* misses raise it (opt-in; not with a pin) */
    /* settling at open (SETTLE) */
    int32_t        settle;           /* YSCR_SETTLE_*; 0 = AUTO; YSP_SETTLE overrides */
    int32_t        settle_flips;     /* clean flips in a row; 0 = 6; at most 64 */
    int64_t        settle_min_ns;    /* from the open() call; 0 = 2.5 s in a
                                      * window, none fullscreen; < 0 = none   */
    int64_t        settle_max_ns;    /* the cap from the open() call; 0 = 3 s
                                      * fullscreen, 4 s in a window; <= 60 s  */
    /* the foreground (FOREGROUND) */
    int32_t        foreground;       /* YSCR_FOREGROUND_*; 0 = AUTO          */
    /* Linux X11 (BACKENDS, GLX_OML) */
    const char*    x_display;        /* the X display and screen, ":0.1"; NULL
                                      * = $DISPLAY. SDL 3 drives one X screen
                                      * per process (BACKENDS)              */
    bool           x11_override_redirect; /* fullscreen: a window the window
                                      * manager does not manage, which a
                                      * compositor leaves unredirected; the
                                      * header gives it the keyboard focus */
    /* work that overlaps settling (CONTEXT HOOK) */
    yscr_context_fn on_context;     /* once, before the warm-up; NULL = none */
    void*          on_context_ctx;
    /* the window's own thread (WINDOW THREAD) */
    int32_t        window_thread;    /* YSCR_WINDOW_THREAD_*; 0 = AUTO         */
    /* bits per channel of the frame (BACKENDS, METAL) */
    int32_t        color_depth;      /* 0 or 8 = 8 bits; 10 = 10 bits (METAL) */
} yscr_desc;

/* Private. One flip between flip_at() and its completion. */
typedef struct yscr__pend {
    yscr_record rec;
    uint64_t    id;
    int64_t     planned_count;
    int64_t     count_at_present;
    int64_t     t_ret;            /* when the present call returned         */
    int64_t     t_call;           /* when it was made                       */
    uint32_t    code_vals[YSCR_MAX_CODES];  /* for the CODE record        */
    int32_t     asap;
    int32_t     held;             /* planned after the first vblank it could make */
    int32_t     used;
} yscr__pend;

#define YSCR__MAX_PEND 8
#define YSCR__MAX_PADS 8
#define YSCR__MAX_DEVS 32
/* Slack: the planned vblank's time minus the present call's return, in
 * bins of a 32nd of a period over 4 periods, per path. */
#define YSCR__SLACK_BINS  128
#define YSCR__SLACK_PATHS 5
#define YSCR__SLACK_DECAY 4096   /* flips between halvings of the counts  */
/* Off-grid OS times in a row that agree with the first of them on a new
 * phase, and so move the grid there. DXGI's off-grid times agreed so on
 * at most 5 in a row (docs/screen.md, "Held frames a vblank early"). */
#define YSCR__REGRID_N 16
#define YSCR__BACKEND_WORDS 192

/* Private. One at-onset trigger job. */
typedef struct yscr__job {
    int32_t  state;            /* 0 free, 1 armed, 2 firing, 3 fired, 4 canceled */
    uint16_t channel, flags;
    uint32_t code;
    int32_t  mismatch;
    uint64_t pend_id;          /* the flip's present id; 0 = trigger_at        */
    int64_t  frame;
    int64_t  count;            /* the vblank it fires for                      */
    int64_t  deadline;
    int64_t  wake;             /* deadline, or the GPU check before it         */
    int64_t  fired;
    int64_t  onset;
    int64_t  period;           /* for a move the worker makes                  */
    int32_t  flip_done;
    int32_t  check;            /* 1: check the GPU at wake, then fire          */
} yscr__job;

/* The screen. Caller-allocated and zeroed; every field is private. */
typedef struct yscr_screen {
    int                     open;
    int                     begun;
    int                     slot_held;
    int                     warming;
    int                     pr_open;
    int                     polled;
    yscr_backend          backend;
    const yscr_presenter* pr;
    void*                   pr_ctx;
    struct SDL_Window*      window;
    int                     sdl_video;
    int                     cursor_hidden;
    int                     text_input;   /* text input on, as last logged    */
    int                     sdl_gamepad;  /* desc.gamepads: the subsystem is up */
    void*                   pads[YSCR__MAX_PADS];   /* SDL_Gamepad*, opened here */
    uint64_t                dev_id[YSCR__MAX_DEVS]; /* the devices logged, for
                                                       * one record per change */
    uint8_t                 dev_kind[YSCR__MAX_DEVS];
    uint32_t                rm_unlisted[16];          /* raw mice SDL does not list */
    int32_t                 raw_mice;                 /* desc.raw_mice: a reader user */
    int32_t                 rm_state;                 /* 1 while relative mode holds the mice */
    int32_t                 rm_rel, rm_frames;        /* the guard's last relative mode, frames */
    int32_t                 keep_synthetic;           /* desc.keep_synthetic */
    int64_t                 key_dedup_ns;             /* desc.key_dedup_ns: 0 = 50 ms, < 0 off */
    yscr_caps             caps;
    yrt_ring*             ring;
    uint32_t                display_index;
    yscr_display_info       disp;         /* the window's display at open (v0.23.0) */
    int32_t                 disp_other;   /* a window not on the display asked for */
    uint32_t                disp_held;    /* the id whose entry this screen holds (DISPLAY IDS) */
    double                  lead;
    int64_t                 lead_ns;
    int64_t                 offset;
    yscr_patch            patch;
    float                   patch_value;
    /* abort and panic */
    int32_t                 abort_seen;   /* the last abort log entry reported */
    int32_t                 abort_user;   /* holds the process's abort state   */
    int32_t                 abort_slot;   /* + 1: in the window and panic table */
    int32_t                 panic_armed;
    void*                   hwnd;         /* the window's HWND, for the watchdog */
    void*                   win_icon[2];  /* HICONs the header set: small, big */
    /* the grid */
    int                     have_anchor;
    int64_t                 vb_t, vb_count;
    int64_t                 ref_t, ref_count;
    int64_t                 count_bias;   /* the grid's vblank number minus the OS's count */
    int64_t                 cand_t;       /* an off-grid time: a new phase may start there */
    int32_t                 cand_n;       /* off-grid times since that agree with it */
    uint64_t                grid_hist;    /* a bit per OS time, newest in bit 0: 1 = off the grid */
    int32_t                 grid_n;       /* bits in grid_hist, at most 64 */
    int32_t                 grid_follow;  /* 1: most times are off it, so it follows them */
    double                  period_f;
    double                  nominal_f;
    int64_t                 margin_ns;
    int32_t                 depth, depth_cand, depth_votes, depth_need;
    int32_t                 show_depth;   /* where a present on this path shows; = depth unless pinned */
    int32_t                 depth_pin;    /* desc.depth; 0 = from the path */
    int32_t                 depth_learn;  /* desc.depth_learn */
    uint32_t                depth_changes;   /* after open's */
    int32_t                 adopt_left;   /* queued flips a path change's window survives */
    int32_t                 last_obs, obs_streak;
    uint8_t                 warm_seen[9]; /* open's flips per depth shown, on the last path */
    int32_t                 depth_of[YSCR__SLACK_PATHS];   /* 0 = not known yet */
    int32_t                 lower_streak, fresh_lower;
    uint32_t                slack_n;
    uint16_t                slack_ok[YSCR__SLACK_PATHS][YSCR__SLACK_BINS];
    uint16_t                slack_miss[YSCR__SLACK_PATHS][YSCR__SLACK_BINS];
    uint8_t                 path;
    uint32_t                unstable;
    int32_t                 anchor_guessed;   /* open() got no OS time: the grid is a guess */
    bool                    hw_onset_pr;      /* the presenter's caps.hw_onset */
    /* the sync guard (SYNC GUARD) */
    uint64_t                sync_hist;    /* a bit per observed flip, newest
                                           * in bit 0: 1 = evidence        */
    int32_t                 sync_win;     /* bits in sync_hist, at most 64 */
    int32_t                 sync_peak;    /* the most bits set at once     */
    int32_t                 sync_off;     /* 1: fired                      */
    uint32_t                sync_rule;
    uint32_t                sync_obs, sync_same, sync_nowait, sync_torn;
    uint32_t                sync_p, sync_r;   /* the rate block            */
    int32_t                 sync_have_prev;
    int64_t                 sync_prev_count, sync_prev_t;
    int64_t                 sync_index;
    uint32_t                sync_fire[3]; /* evidence, presents, refreshes
                                           * when it fired                 */
    int32_t                 min_tier;
    int32_t                 worst_tier;
    int64_t                 prev_shown;
    int64_t                 last_planned; /* the vblank flip_at() last planned */
    yscr_record           fin[YSCR_MAX_DONE];   /* completed since begin() returned */
    yscr_record           fin_out[YSCR_MAX_DONE]; /* the list the frame shows */
    int32_t                 n_fin, n_fin_out;
    uint32_t                fin_lost;
    /* this frame */
    int64_t                 index;
    int64_t                 pred_count;
    int64_t                 mark_t;
    uint32_t                acc[YSCR_N_PHASES];
    uint64_t                next_id;
    yscr__pend            pend[YSCR__MAX_PEND];
    yscr_record           last;
    int                     have_last;
    /* input */
    int64_t                 sdl_rt, sdl_ticks, sdl_corr_t;
    uint64_t                sdl_width;
    /* GL, through the presenter */
    yscr_proc             gl[16];
    /* hooks */
    yscr_flip_fn          on_flip;
    void*                   on_flip_ctx;
    yscr_present_fn       on_present;
    void*                   on_present_ctx;
    uint32_t                gl_epoch;
    uint32_t                gl_generation;
    /* codes */
    int32_t                 n_codes;
    yscr_code_slot        code_slot[YSCR_MAX_CODES];
    uint32_t                code_val[YSCR_MAX_CODES];
    int32_t                 code_left[YSCR_MAX_CODES];  /* flips; -1 hold; 0 rest */
    int32_t                 code_off[YSCR_MAX_CODES];   /* ROW: start in code_px */
    int32_t                 code_buf;                     /* which frame buffer   */
    uint32_t                code_px[YSCR_CODE_ROW_PIXELS];
    uint32_t                code_frame_px[2][YSCR_CODE_ROW_PIXELS];
    yscr_code_draw        code_draw[2][YSCR_MAX_CODES];
    int32_t                 verify_every, code_selftest;
    uint32_t                code_checked, code_failed;
    uint16_t                code_risk;    /* display-wide part                  */
    char                    os_color[160]; /* for the describe line             */
    int32_t                 gamma_owned;
    int32_t                 x11_mode_taken;  /* a RandR snapshot before a mode switch */
    /* triggers */
    int32_t                 n_trig, trig_on, trig_fence, worker_on, trig_cpu;
    char                    trig_cores;   /* 'E' E-cores, 'N' pinned, 0 ysp/rt.h's choice */
    uint64_t                trig_mask;    /* the worker's CPUs when trig_cores is set */
    int64_t                 trig_spin;
    yscr_trigger_desc     trig[YSCR_MAX_TRIGGERS];
    yscr__job             job[YSCR_MAX_JOBS];
    int32_t                 n_req;
    uint32_t                req_code[YSCR_MAX_JOBS];
    uint16_t                req_ch[YSCR_MAX_JOBS];
    int64_t                 armed_wake;
    int64_t                 woke;           /* the worker's wake, for its callback */
    uint32_t                trig_lost;      /* no free job at arm time         */
    uint64_t                lock_mem[16];   /* a CRITICAL_SECTION or a mutex   */
    int32_t                 lock_ok;
#if !defined(YRT_NO_THREADS)
    yrt_worker            worker;
#endif
    yscr_subframes        sub;            /* SUB-FRAMES; sub.n 0 = none     */
    uint8_t                 sub_gen;
    double                  sub_ppm;        /* the screen's period minus sub's  */
    char                    error[256];
    uint64_t                backend_mem[YSCR__BACKEND_WORDS];
    int32_t                 auto_pick;    /* YSCR_AUTO_*: what AUTO did */
    char                    auto_why[96]; /* why AUTO fell back to DXGI_FLIP */
    /* settling at open (SETTLE) */
    uint64_t                done_id;      /* the newest present completed: a
                                           * statistic for an older one is stale */
    int32_t                 settling;     /* 1 while open() presents settle frames */
    uint32_t                st_result, st_mode, st_src, st_cond;
    int32_t                 st_need, st_run, st_tier, st_window, st_have, st_depth, st_flips, st_nts;
    int32_t                 st_bad;       /* the present whose flip set st_cond  */
    uint8_t                 st_path;
    int64_t                 st_t0, st_min, st_max, st_ns, st_sd, st_mean;
    int64_t                 st_ts[21];    /* the newest OS vblank times, oldest first */
    char                    st_env[16];   /* YSP_SETTLE as read                  */
    /* the foreground (FOREGROUND) and the vblank waiter (IDLE WAKE) */
    uint32_t                fg, fg_mode;  /* YSCR_FG_*; HONOR or FORCE applied  */
    void*                   fg_prev;      /* the foreground window before open  */
    void*                   wake;         /* the waiter's state; NULL = none     */
    int32_t                 hooked;       /* desc.on_context ran (CONTEXT HOOK)  */
    int64_t                 hook_ns;      /* ... for this long                   */
    /* the window thread (WINDOW THREAD) */
    int32_t                 wt;           /* 1: the window thread owns the window */
    int32_t                 wt_mode;      /* YSCR_WINDOW_THREAD_ON or _OFF as applied */
    int32_t                 wt_why;       /* AUTO's reason for off: YSCR__WT_WHY_* */
    int32_t                 wt_user;      /* holds the process's window-thread mode */
    /* the grid after a gap (THE GRID) */
    uint32_t                gap_anchors;  /* gaps the system's vblank closed */
    uint32_t                gap_refused;  /* ... it was too far off the grid */
    int64_t                 gap_shift_max;/* the largest move, ns            */
    int64_t                 gap_asked;    /* vb_t when the system was asked  */
} yscr_screen;

/* --- API ----------------------------------------------------------------- */

/* YSCR_VERSION_STRING of the implementation that was compiled. */
YSCR_API const char* yscr_version(void);

/* Static text for a YSCR_* code ("ok" for 0 and other positive values). */
YSCR_API const char* yscr_strerror(int code);

/* The connected displays: fills up to cap entries and returns the count, or
 * a negative code. Starts SDL's video subsystem for the call when no screen
 * holds it, which takes about 0.1 s: call it at setup, not in a trial. A
 * display keeps its id from list to list, except after a change of its
 * name or bounds between starts of SDL's video, a replug at other bounds,
 * or when 32 other displays came after it (DISPLAY IDS). One thread at a
 * time. */
YSCR_API int yscr_displays(yscr_display_info* out, int cap);

/* The fullscreen modes of a display (0 = primary), in SDL's order: largest
 * and fastest first. Returns the count, which can be larger than cap. */
YSCR_API int yscr_modes(uint32_t display, yscr_mode* out, int cap);

/* The mode whose refresh is an integer multiple of num/den Hz (24000/1001
 * for NTSC film), at w x h (0 x 0 = the desktop size). Of the modes within
 * tol_ppm (0 = 200 ppm) of a multiple, the one with the highest refresh.
 * Returns the multiple (>= 1) and fills *out and *err_ppm (the refresh's
 * error against the exact multiple). Returns YSCR_ERR_REFUSED when no
 * mode qualifies, with the nearest mode and its error in *out and *err_ppm.
 * Nothing switches mode: open with desc.mode = *out to do that. */
YSCR_API int yscr_mode_multiple(uint32_t display, int32_t num, int32_t den,
                                    int32_t w, int32_t h, double tol_ppm,
                                    yscr_mode* out, double* err_ppm);

/* The same rule on a list you give (w or h 0 = any size). For a designer
 * that has no display, and for tests. */
YSCR_API int yscr_mode_multiple_in(const yscr_mode* modes, int n,
                                       int32_t num, int32_t den, int32_t w, int32_t h,
                                       double tol_ppm, yscr_mode* out, double* err_ppm);

/* The display a rig names (v0.23.0, NAMING A DISPLAY): every field given
 * must match, name exactly (SDL's name, yscr_display_info.name) and bounds
 * as x, y, w, h (the desktop bounds), and exactly one display must.
 * name NULL or "": the bounds alone; bounds NULL: the name alone. YSCR_OK
 * with *out the display (out->id for desc.display); YSCR_ERR_ARG with
 * the reason and the displays in err for none, several, neither field
 * given, or more than 64 displays. On X11, several matches with one on
 * $DISPLAY's X screen give that one. Lists the displays as
 * yscr_displays() does. */
YSCR_API int yscr_find_display(const char* name, const int32_t* bounds, yscr_display_info* out,
                               char* err, size_t err_cap);
/* The same rule on a list you give, without the X screen step (the list
 * has no screens), for a program without a display and for tests. */
YSCR_API int yscr_find_display_in(const yscr_display_info* list, int n, const char* name, const int32_t* bounds,
                                  yscr_display_info* out, char* err, size_t err_cap);

/* Opens the window, the context and the swap path, presents black frames
 * to find the vblank grid and the depth and to settle the display (SETTLE:
 * 0.5 to 0.8 s fullscreen, 2.5 s in a window), and returns true. Calls
 * desc.on_context once before it settles (CONTEXT HOOK). On false, yscr_error() says why. The handle must be zeroed
 * or closed. Refuses desc.vrr, a desc.mode that is not a listed mode of the
 * display, a lead outside 0, (0, 1) or YSCR_LEAD_NONE, and a backend that
 * v0.1 does not have. desc.display is an id from yscr_displays(): one
 * that names no display exactly now (moved, resized, renamed, replaced,
 * gone) is refused, and the message says to find it by name
 * (yscr_find_display) or list again (DISPLAY IDS). Not at the same time
 * as another thread's yscr_displays(), open() or close(). */
YSCR_API bool        yscr_open(yscr_screen* s, const yscr_desc* desc);

/* Lets the last flip complete (its record reaches the ring), then closes
 * everything open() opened. Safe on a closed or zeroed handle. Call it on
 * the thread that owns the screen, outside any SDL callback: a close from
 * an SDL event watch or event filter is unsupported (INPUT, "The gate").
 * Inside a push (a watch that yscr_push_input() or the header's raw mouse
 * reader runs, on any thread), close does nothing: the screen
 * stays open, yscr_error() says why and yscr_input_stats.close_refused
 * counts it, and a close on the owning thread later closes it. A close
 * from any other SDL callback is undefined. open() refuses the same
 * threads: it clears the handle and returns false with the error, and
 * nothing global changes. It writes the display table (DISPLAY IDS): not
 * at the same time as another thread's yscr_displays() or open(). */
YSCR_API void        yscr_close(yscr_screen* s);

/* The message of the last call on s that failed (open() clears it):
 * every call that returns a negative code writes it first. "" after a
 * successful open. */
YSCR_API const char* yscr_error(const yscr_screen* s);
YSCR_API bool        yscr_is_open(const yscr_screen* s);

/* The capability kind, period, mode obtained and the rest; zeroes when the
 * screen is not open. */
YSCR_API void        yscr_get_caps(const yscr_screen* s, yscr_caps* out);

/* The display the window is on, read after open() made it (v0.23.0): its
 * id (valid in this process only), name, desktop bounds, desktop mode and
 * whether it is the primary. A fullscreen screen is on the display asked
 * for, or open() failed; a window may not be (describe says so). Zeroes
 * when the screen is not open or has no window (SIM). */
YSCR_API void        yscr_get_display(const yscr_screen* s, yscr_display_info* out);

/* One line for the log: backend, adapter, ANGLE version, mode, measured
 * refresh, path, depth, lead, and warnings. Returns snprintf's count. */
YSCR_API int         yscr_describe(const yscr_screen* s, char* buf, size_t cap);

/* The sync guard's state (SYNC GUARD): whether flips have shown that they
 * are not synced to the vblank (a driver setting that forces vsync off),
 * the evidence, and a message for the operator. Zeroes (fired_index -1)
 * when the screen is not open. */
YSCR_API void        yscr_sync_check(const yscr_screen* s, yscr_sync_info* out);

/* What open's settling did (SETTLE): the result, the condition, the times
 * and a message for the operator. Zeroes when the screen is not open. */
YSCR_API void        yscr_settle_check(const yscr_screen* s, yscr_settle_info* out);

/* Starts a frame. Without the window thread, pumps SDL's events (read
 * them with yscr_poll(); WINDOW THREAD). Waits
 * until the swap path takes a frame (at most one is in flight), completes
 * the records of the flips that happened, binds the context and its back
 * buffer, and fills *f with the predicted onset of the first vblank this
 * frame can make. Returns YSCR_OK; YSCR_QUIT, without starting a frame,
 * once for each abort since the last report (ABORT): the abort
 * combination (Shift+Esc unless desc.abort_keys), a close request, Alt+F4,
 * SDL's quit event or yscr_request_abort(). f.abort says which; every
 * other field of *f is 0. The next begin() starts a frame: you decide how
 * to stop. Aborts read with yscr_poll() or SDL_PollEvent() before begin()
 * count too. YSCR_ERR_ORDER after a begin without a flip;
 * YSCR_ERR_TIMEOUT or YSCR_ERR_LOST from the swap path. */
YSCR_API int  yscr_begin(yscr_screen* s, yscr_frame* f);

/* Ends a phase of this frame (YSCR_PHASE_EVALUATE .. _UPLOAD, or
 * _EXTENSION): the time since begin() or the previous mark goes to that
 * phase. Optional; ignored outside a frame and for _GPU. */
YSCR_API void yscr_mark(yscr_screen* s, int phase);

/* Ends the frame: draws the patch, and presents the frame for the vblank
 * t_ns (the ysp_rt clock) snaps to (see FLIP AT A TIME), never before the
 * first one it can make. Waits on the ysp_rt clock first when that vblank is later. Does not wait
 * for the flip: *out (may be NULL) gets index, target, planned, phases and
 * YSCR_FLIP_PENDING, and the complete record arrives with a later
 * begin() (f.last), with yscr_wait_flip(), and in desc.ring. Returns
 * YSCR_OK, YSCR_ERR_ORDER without a begin, or the swap path's error. */
YSCR_API int  yscr_flip_at(yscr_screen* s, int64_t t_ns, yscr_record* out);

/* yscr_flip_at() at the onset begin() predicted for this frame. */
YSCR_API int  yscr_flip(yscr_screen* s);

/* SUB-FRAMES (v0.21). Sets the layout of what the device shows of each
 * input frame (n 0 or sf NULL: none); records from the next flip carry its
 * n and generation. Checks: n at most YSCR_MAX_SUBFRAMES; each rectangle
 * at x, y >= 0 with w, h > 0; channel a YSCR_SUB_*; onsets >= 0 and in
 * order, each slot's dur_ns > 0; latency_ns >= 0; period_ns more than 1%
 * from the screen's period (or no fixed period) is refused, YSCR_ERR_ARG
 * with the reason. Over 200 ppm from it: YSCR_OK, with the difference in
 * the describe line and the ring record. Not between begin() and flip:
 * YSCR_ERR_ORDER. */
YSCR_API int  yscr_set_subframes(yscr_screen* s, const yscr_subframes* sf);
/* The layout in force (n 0: none) and the screen's period minus its
 * period_ns in ppm, when the layout was set (0 for none). */
YSCR_API int  yscr_subframes_get(const yscr_screen* s, yscr_subframes* out, double* ppm);
/* Sub-frame k's onset for a completed record: r->onset + latency_ns +
 * onset_ns[k], RT ns. 0 when the record has no onset, k is out of range,
 * or the record's layout is not the one in force (r->subframes_gen). */
YSCR_API int64_t yscr_subframe_onset(const yscr_screen* s, const yscr_record* r, int k);

/* Blocks until every flip so far has its record, as Psychtoolbox's Flip
 * does, and copies the newest into *out (may be NULL). Call it between
 * frames, not between begin() and flip. YSCR_ERR_ORDER when no frame was
 * flipped yet. */
YSCR_API int  yscr_wait_flip(yscr_screen* s, yscr_record* out);

/* The patch's gray level for this and the next frames, clamped to 0..1. */
YSCR_API void yscr_set_patch(yscr_screen* s, float v);

/* --- codes (CODES) ---------------------------------------------------------
 * A value for code slot `slot` (desc.codes[slot]), 0xBBGGRR, drawn on the
 * next `frames` flips and then the slot's rest value. yscr_code() is one
 * flip; YSCR_CODE_HOLD holds it until the next call; 0 returns to rest
 * now. yscr_code_row() sets the n pixels of a ROW slot (the rest of the
 * row takes the rest value). They return YSCR_OK or YSCR_ERR_ARG. */
YSCR_API int yscr_code(yscr_screen* s, int slot, uint32_t rgb);
YSCR_API int yscr_code_frames(yscr_screen* s, int slot, uint32_t rgb, int frames);
YSCR_API int yscr_code_row(yscr_screen* s, int slot, const uint32_t* px, int n, int frames);
/* VPixx Pixel Mode: the display's top-left pixel; digital out bits 0 to 7
 * are red, 8 to 15 green, 16 to 23 blue, so the code is the 24-bit value. */
YSCR_API yscr_code_slot yscr_slot_pixel_mode(void);
YSCR_API uint32_t yscr_pixel_mode_bits(uint32_t ttl24);   /* the code for 24 output bits */
/* VPixx pixel sync as Psychtoolbox's PsychDataPixx draws it: 8 pixels on
 * scanline 0 from x = 10. yscr_psync_pattern() fills its 8 values. */
YSCR_API yscr_code_slot yscr_slot_psync(void);
YSCR_API void yscr_psync_pattern(uint32_t out[8], uint8_t counter);
/* The display-wide code risk (YSCR_CODE_RISK_*) and the read-back counts. */
YSCR_API uint16_t yscr_code_risk(const yscr_screen* s);
YSCR_API void yscr_code_verify(const yscr_screen* s, uint32_t* checked, uint32_t* failed);

/* --- triggers (TRIGGERS) ---------------------------------------------------
 * Fires desc.triggers[channel] for this frame's flip, at its planned vblank
 * + desc.onset_offset_ns + the channel's offset, on the screen's deadline
 * worker. Call between begin() and flip_at(). YSCR_ERR_REFUSED when the
 * frame already has YSCR_MAX_JOBS triggers or the queue is full. */
YSCR_API int yscr_trigger(yscr_screen* s, int channel, uint32_t code);
/* The same at time t_ns on the ysp_rt clock, not tied to a flip. */
YSCR_API int yscr_trigger_at(yscr_screen* s, int channel, uint32_t code, int64_t t_ns);

/* --- hooks -----------------------------------------------------------------
 * After flip: fn gets each completed record, oldest first, with the results
 * of its triggers, on the frame thread (AFTER FLIP). NULL removes it. */
YSCR_API void yscr_on_flip(yscr_screen* s, yscr_flip_fn fn, void* ctx);
/* Before present: fn may draw into the back buffer with GL (PRESENT
 * CALLBACK). NULL removes it. */
YSCR_API void yscr_on_present(yscr_screen* s, yscr_present_fn fn, void* ctx);
/* Changes after every yscr_on_present() callback, so a renderer that
 * caches GL state knows to drop it. */
YSCR_API uint32_t yscr_gl_epoch(const yscr_screen* s);
/* Changes when the GL context is new: every GL object made before is gone.
 * 0 while closed. Today only open() makes a context, so it is constant
 * from open to close (a lost device ends the screen: YSCR_ERR_LOST). */
YSCR_API uint32_t yscr_gl_generation(const yscr_screen* s);
#define YSCR_HAS_GL_EPOCH 1

/* --- native handles ---------------------------------------------------------
 * The D3D11 device and immediate context, ANGLE's EGL display and the
 * adapter LUID of a DXGI_FLIP or COMPOSITION screen (NATIVE HANDLES).
 * YSCR_OK; YSCR_ERR_NOT_IMPLEMENTED on any other backend and platform,
 * YSCR_ERR_CLOSED on a closed screen; out is zeroed then. */
YSCR_API int yscr_native(yscr_screen* s, yscr_native_info* out);

/* begin() and flip_at() on n screens. Each screen keeps its own grid, so
 * f[i].onset differ unless the displays are genlocked; flip_group_at snaps
 * t_ns (the ysp_rt clock) on each grid. YSCR_ERR_NOT_IMPLEMENTED for a swap path whose wait
 * blocks a thread (none in v0.1). An abort pending is reported in every
 * f[i] with YSCR_QUIT, and no member begins a frame. */
YSCR_API int  yscr_begin_group(yscr_screen* const* s, int n, yscr_frame* f);
YSCR_API int  yscr_flip_group_at(yscr_screen* const* s, int n, int64_t t_ns);

/* A GL ES 3.0 or EGL entry point of this screen's context; NULL on SIM.
 * Cast it to the function's type. */
YSCR_API yscr_proc yscr_gl_proc(const yscr_screen* s, const char* name);

/* The SDL window; NULL on SIM and on presenters that need none. With the
 * window thread (WINDOW THREAD), call SDL on it only inside
 * yscr_window_call(). */
YSCR_API struct SDL_Window* yscr_window(const yscr_screen* s);

/* Runs fn(ctx) on the thread that owns the screens' windows and waits for
 * it to return (WINDOW THREAD): the one door for SDL video calls (title,
 * cursor, mouse grab, more windows, Dear ImGui's SDL3 backend). Without a
 * window thread it runs fn here. s may be NULL: the process's window
 * thread. Any thread; calls run one at a time. YSCR_OK; YSCR_ERR_ARG for
 * a NULL fn; YSCR_ERR_TIMEOUT when the window thread took no call for
 * 5 s (fn did not run). */
typedef void (*yscr_window_fn)(void* ctx);
YSCR_API int yscr_window_call(yscr_screen* s, yscr_window_fn fn, void* ctx);

/* Makes this screen's context current on this thread, with its back
 * buffer. begin() does it; call it to draw to one screen of a group. */
YSCR_API void  yscr_bind(yscr_screen* s);

/* The next SDL event, and its time on the ysp_rt clock in *t_rt (may be
 * NULL): SDL_PollEvent(), or with the window thread SDL_PeepEvents(),
 * which does not pump (WINDOW THREAD). See INPUT for what the time is
 * worth. */
YSCR_API bool    yscr_poll(yscr_screen* s, union SDL_Event* ev, int64_t* t_rt);

/* The next raw mouse report (desc.raw_mice), oldest first: true and *out,
 * or false when none is waiting. Any screen drains the one process-wide
 * queue; call it from one thread, once a frame until false (INPUT, "Raw
 * mice"). A device SDL does not list gets YSCR_MOUSE_UNLISTED and, the
 * first time, a YSCR_EV_DEVICE record. */
YSCR_API bool    yscr_poll_mouse(yscr_screen* s, yscr_mouse_event* out);

/* The input bridge (INPUT, "The input bridge"). Any thread: store *e (its
 * t, the producer's ysp_rt stamp, is kept as given) and push one doorbell,
 * an SDL event of type yscr_input_event_type(), into SDL's queue.
 * YSCR_OK (also when SDL refused the doorbell: it is pushed again
 * later), YSCR_ERR_ARG, YSCR_ERR_CLOSED (nothing stored, counted in
 * yscr_input_stats.closed) while no screen has SDL's video up: before the
 * window part of the first open and after the last such screen's close
 * (v0.22.0). */
YSCR_API int      yscr_push_input(const yin_event* e);

/* The doorbell's SDL event type; 0 before the first screen with SDL. */
YSCR_API uint32_t yscr_input_event_type(void);

/* One SDL event from yscr_poll() as a yin_event: a doorbell gives its
 * stored event (keyed by the doorbell's sequence number, user.code); SDL's
 * keyboard, mouse, touch, pen and gamepad events go through ysp/input.h's
 * adapter, with this screen's raw-keyboard state and the ysp_rt time.
 * false for any other event, a doorbell already decoded, a doorbell
 * whose record was overwritten (counted as lost), a second report of a
 * key press or its key-up (counted; INPUT, "Second key reports"), or an
 * event SDL made from another device without desc.keep_synthetic. s may
 * be NULL. */
YSCR_API bool     yscr_event_input(yscr_screen* s, const union SDL_Event* ev, yin_event* out);

/* yscr_event_input() with t_rt as the time of an SDL event, in place of
 * its own stamp moved onto the ysp_rt clock: for SDL events a program
 * makes (a simulated participant, on SIM too, where the screen has no
 * clock map and yscr_restamp() gives 0). The rest is yscr_event_input()'s:
 * the key filter, desc.keep_synthetic; no OS stamp pairing (macOS). A
 * doorbell keeps its producer's stamp. s may be NULL. */
YSCR_API bool     yscr_event_input_at(yscr_screen* s, const union SDL_Event* ev, int64_t t_rt, yin_event* out);

/* The same key filter on an event that did not come from
 * yscr_event_input(), which applies it already: your own SDL adapter, a
 * simulated participant. false: drop it. Counted and logged like the
 * bridge's drops. s may be NULL (a 50 ms window, no ring record). */
YSCR_API bool     yscr_key_filter(yscr_screen* s, const yin_event* e);

/* The bridge's counters. */
YSCR_API void     yscr_get_input_stats(yscr_input_stats* out);

/* An SDL_GetTicksNS() value on the ysp_rt clock; 0 on a screen with no
 * window. */
YSCR_API int64_t yscr_restamp(const yscr_screen* s, uint64_t sdl_ticks_ns);

/* Starts (on) or stops SDL text input on the screen's window, with the IME
 * area at x, y, w, h (window pixels); a ring record on each change and
 * YSCR_FLIP_TEXT_INPUT on the flips planned while on (INPUT, "Text
 * input"). Off at open. YSCR_OK, YSCR_ERR_ARG, YSCR_ERR_CLOSED, or
 * YSCR_ERR_LOST when SDL refuses (yscr_error() says why). */
YSCR_API int     yscr_text_input(yscr_screen* s, bool on, int x, int y, int w, int h);

/* Asks every open screen to abort: the next begin() of each returns
 * YSCR_QUIT with YSCR_ABORT_REQUEST. Any thread; no screen needed (a
 * network command, a response box button). Not a panic. */
YSCR_API void    yscr_request_abort(void);

/* One desc field a designer sets. */
typedef struct yscr_param {
    const char* name;     /* the desc field, dotted for nested fields       */
    const char* type;     /* "u32", "i32", "i64", "f64", "bool", "enum"      */
    double      min, max; /* inclusive                                      */
    double      def;      /* the value a zero field means                   */
    const char* unit;     /* "", "px", "ns", "ms", "Hz", "frame"            */
    const char* doc;      /* one line                                       */
    const char* values;   /* v0.9, "enum": "name=value" pairs joined by ',',
                           * in value order; NULL for the other types       */
} yscr_param;

/* The table of desc fields a designer sets; *n gets the count. The pointer,
 * the presenter and the ANGLE path are not in it. */
YSCR_API const yscr_param* yscr_params(int* n);

#ifdef __cplusplus
}
#endif

#endif /* YSP_SCREEN_H_INCLUDED */

/* ======================================================================= *
 *                            IMPLEMENTATION                               *
 * ======================================================================= */
#ifdef YSP_SCREEN_IMPLEMENTATION
#ifndef YSP_SCREEN_IMPLEMENTATION_GUARD
#define YSP_SCREEN_IMPLEMENTATION_GUARD

#ifndef YSP_RT_IMPLEMENTATION_GUARD
    #define YSP_RT_IMPLEMENTATION
    #include "ysp/rt.h"
#endif
#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#elif !defined(YRT_NO_THREADS)
    #include <pthread.h>
#endif

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>

#if !defined(YSCR_NO_SDL)
    #include <SDL3/SDL.h>
    #include "ysp/input.h"   /* again, now with SDL: yin_from_sdl */
#endif

#if defined(__EMSCRIPTEN__) && !defined(YSCR_NO_SDL)
    #define YSCR__WEB 1
    #include <emscripten.h>
    #include <emscripten/html5.h>
#endif

#if defined(_WIN32) && !defined(YSCR_NO_SDL)
    #define YSCR__DXGI 1
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <d3d11_4.h>
    #include <dxgi1_5.h>
    #include <dwmapi.h>   /* the types only: dwmapi.dll is loaded at run time */
    #if !defined(YRT_NO_THREADS)
        #define YSCR__WT 1   /* the window thread (WINDOW THREAD) */
    #endif
#endif

/* Linux X11: libX11, libGL and libxcb are loaded at run time and declared
 * below, so no X11 or GL development package is needed to compile, and a
 * machine without them still runs SIM and Wayland. */
#if defined(__linux__) && !defined(YSCR_NO_SDL)
    #define YSCR__GLX 1
    #include <dlfcn.h>
    #include <dirent.h>
    #include <errno.h>
    #include <fcntl.h>
    #include <poll.h>
    #include <unistd.h>
    #include <sys/inotify.h>
    #include <sys/ioctl.h>
    #include <sys/stat.h>
    #include <linux/input.h>
    #if !defined(YRT_NO_THREADS)
        #include <pthread.h>
    #endif
#endif

/* macOS: the Metal presenter. No Apple header beyond these plain system
 * ones: the frameworks are loaded at run time (BACKENDS, METAL). */
#if defined(__APPLE__) && !defined(YSCR_NO_SDL)
    #include <TargetConditionals.h>
    #if TARGET_OS_OSX
        #define YSCR__METAL 1
        #include <dlfcn.h>
        #include <mach/mach_time.h>
        #include <unistd.h>          /* getpid, _exit: the panic watchdog */
        #include <pthread/qos.h>     /* the watchdog's and the mouse reader's QoS */
    #endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque GL and EGL handles, so no Khronos header is needed. */
typedef void*        yscr__EGLDisplay;
typedef void*        yscr__EGLContext;
typedef void*        yscr__EGLSurface;
typedef void*        yscr__EGLConfig;
typedef int32_t      yscr__EGLint;
typedef unsigned int yscr__GLenum;

#if defined(_WIN32)
    #define YSCR__APIENTRY __stdcall
#else
    #define YSCR__APIENTRY
#endif

typedef void (YSCR__APIENTRY *yscr__glClearColor_fn)(float, float, float, float);
typedef void (YSCR__APIENTRY *yscr__glClear_fn)(unsigned int);
typedef void (YSCR__APIENTRY *yscr__glScissor_fn)(int, int, int, int);
typedef void (YSCR__APIENTRY *yscr__glEnable_fn)(yscr__GLenum);
typedef unsigned char (YSCR__APIENTRY *yscr__glIsEnabled_fn)(yscr__GLenum);
typedef void (YSCR__APIENTRY *yscr__glGetIntegerv_fn)(yscr__GLenum, int*);
typedef void (YSCR__APIENTRY *yscr__glGetFloatv_fn)(yscr__GLenum, float*);
typedef void (YSCR__APIENTRY *yscr__glGetBooleanv_fn)(yscr__GLenum, unsigned char*);
typedef void (YSCR__APIENTRY *yscr__glColorMask_fn)(unsigned char, unsigned char, unsigned char, unsigned char);
typedef void (YSCR__APIENTRY *yscr__glBindFramebuffer_fn)(yscr__GLenum, unsigned int);
typedef const unsigned char* (YSCR__APIENTRY *yscr__glGetString_fn)(yscr__GLenum);
typedef void (YSCR__APIENTRY *yscr__glFlush_fn)(void);

enum {
    YSCR__GL_CLEARCOLOR, YSCR__GL_CLEAR, YSCR__GL_SCISSOR, YSCR__GL_ENABLE,
    YSCR__GL_DISABLE, YSCR__GL_ISENABLED, YSCR__GL_GETINTEGERV,
    YSCR__GL_GETFLOATV, YSCR__GL_GETBOOLEANV, YSCR__GL_COLORMASK,
    YSCR__GL_BINDFRAMEBUFFER
};

#define YSCR__GL_COLOR_BUFFER_BIT     0x4000u
#define YSCR__GL_SCISSOR_TEST         0x0C11u
#define YSCR__GL_SCISSOR_BOX          0x0C10u
#define YSCR__GL_COLOR_CLEAR_VALUE    0x0C22u
#define YSCR__GL_COLOR_WRITEMASK      0x0C23u
#define YSCR__GL_RASTERIZER_DISCARD   0x8C89u
#define YSCR__GL_DRAW_FRAMEBUFFER     0x8CA9u
#define YSCR__GL_DRAW_FB_BINDING      0x8CA6u
#define YSCR__GL_VERSION              0x1F02u

/* --- small helpers ------------------------------------------------------- */

/* Test-only seam, not API: tests/adapt/screen_test.c defines these
 * before the implementation to run the core on a virtual clock, so no
 * check there depends on how the host schedules the test. */
#ifndef YSCR__NOW
#define YSCR__NOW() (yrt_now_ns())
#endif
#ifndef YSCR__SLEEP_UNTIL
#define YSCR__SLEEP_UNTIL(t, spin) yrt_sleep_until((int64_t)(t), (spin))
#endif
/* The phases are costs: the real clock, also on ysp/rt.h's virtual clock,
 * where a draw read with yrt_now_ns() takes 0 and a wait is the jump. */
#ifndef YSCR__COST_NOW
#define YSCR__COST_NOW() (yrt_real_ns())
#endif
/* Whether SDL text input is on for the screen's window now: another
 * library (a GUI) can start it, so the header reads it instead of trusting
 * its own calls. With no window, the state yscr_text_input() set. */
#ifndef YSCR__TEXT_INPUT_ACTIVE
#if !defined(YSCR_NO_SDL)
#define YSCR__TEXT_INPUT_ACTIVE(s) ((s)->window ? (SDL_TextInputActive((s)->window) ? 1 : 0) : (s)->text_input)
#else
#define YSCR__TEXT_INPUT_ACTIVE(s) ((s)->text_input)
#endif
#endif
static void yscr__text_input_set(yscr_screen* s, int on, int external, int x, int y, int w, int h);
/* Called once when the sync guard fires; a test counts the fires. */
#ifndef YSCR__ON_UNSYNCED
#define YSCR__ON_UNSYNCED(s) ((void)(s))
#endif

/* One YSCR_EV_DEVICE record per change of a device: present at open,
 * added, removed. The table makes a device that SDL reports twice (its
 * ADDED events for devices already there) one record; a full table still
 * logs. Pure: tests/adapt/screen_test.c calls it without SDL. */
static void yscr__device_log(yscr_screen* s, uint32_t kind, uint32_t change, uint64_t id, const char* name);
/* examples/screen/abort.c sets it to 1 to arm the panic watchdog in a
 * window, so its test needs no fullscreen. */
#ifndef YSCR__PANIC_WINDOWED
#define YSCR__PANIC_WINDOWED 0
#endif
static int64_t yscr__now(void) { return YSCR__NOW(); }

static void yscr__device_log(yscr_screen* s, uint32_t kind, uint32_t change, uint64_t id, const char* name) {
    yrt_event ev;
    int i, at = -1, free_i = -1;
    size_t n;
    for (i = 0; i < YSCR__MAX_DEVS; i++) {
        if (s->dev_kind[i] == kind && s->dev_id[i] == id) at = i;
        else if (!s->dev_kind[i] && free_i < 0) free_i = i;
    }
    if (change == YSCR_DEV_REMOVED) {
        if (at < 0) return;
        s->dev_kind[at] = 0;
        s->dev_id[at] = 0;
    } else {
        if (at >= 0) return;
        if (free_i >= 0) { s->dev_kind[free_i] = (uint8_t)kind; s->dev_id[free_i] = id; }
    }
    if (!s->ring) return;
    memset(&ev, 0, sizeof ev);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_DEVICE;
    ev.t_ns = (uint64_t)yscr__now();
    ev.aux = s->display_index;
    ev.u.u32[0] = kind;
    ev.u.u32[1] = change;
    ev.u.u64[1] = id;
    n = name ? strlen(name) : 0;
    if (n > 23) n = 23;
    if (n) memcpy(ev.u.bytes + 16, name, n);
    yrt_ring_push(s->ring, &ev);
}


static void yscr__push_code(yscr_screen* s, const yscr__pend* p);
static void yscr__trig_flip_done(yscr_screen* s, const yscr__pend* p, int64_t shown);
static void yscr__trig_emit(yscr_screen* s);

/* The trigger lock: frame thread and trigger worker. Stored in the handle's
 * lock_mem, so the public header needs no OS type. */
#if defined(YRT_NO_THREADS)
static int  yscr__lock_init(yscr_screen* s) { (void)s; return 1; }
static void yscr__lock_free(yscr_screen* s) { (void)s; }
static void yscr__lock(yscr_screen* s) { (void)s; }
static void yscr__unlock(yscr_screen* s) { (void)s; }
#elif defined(_WIN32)
typedef char yscr__cs_fits[sizeof(CRITICAL_SECTION) <= sizeof(((yscr_screen*)0)->lock_mem) ? 1 : -1];
static int  yscr__lock_init(yscr_screen* s) { InitializeCriticalSection((CRITICAL_SECTION*)(void*)s->lock_mem); return 1; }
static void yscr__lock_free(yscr_screen* s) { DeleteCriticalSection((CRITICAL_SECTION*)(void*)s->lock_mem); }
/* A wait for the lock is a zone, so a trace shows who held whom up. */
static void yscr__lock(yscr_screen* s) {
    CRITICAL_SECTION* cs = (CRITICAL_SECTION*)(void*)s->lock_mem;
    if (!s->lock_ok || TryEnterCriticalSection(cs)) return;
    {
        YRT_ZONE(z_wait, "yscr.lockwait");
        EnterCriticalSection(cs);
        YRT_ZONE_END(z_wait);
    }
}
static void yscr__unlock(yscr_screen* s) { if (s->lock_ok) LeaveCriticalSection((CRITICAL_SECTION*)(void*)s->lock_mem); }
#else
typedef char yscr__mx_fits[sizeof(pthread_mutex_t) <= sizeof(((yscr_screen*)0)->lock_mem) ? 1 : -1];
static int  yscr__lock_init(yscr_screen* s) { return pthread_mutex_init((pthread_mutex_t*)(void*)s->lock_mem, NULL) == 0; }
static void yscr__lock_free(yscr_screen* s) { pthread_mutex_destroy((pthread_mutex_t*)(void*)s->lock_mem); }
static void yscr__lock(yscr_screen* s) {
    pthread_mutex_t* m = (pthread_mutex_t*)(void*)s->lock_mem;
    if (!s->lock_ok || pthread_mutex_trylock(m) == 0) return;
    {
        YRT_ZONE(z_wait, "yscr.lockwait");
        pthread_mutex_lock(m);
        YRT_ZONE_END(z_wait);
    }
}
static void yscr__unlock(yscr_screen* s) { if (s->lock_ok) pthread_mutex_unlock((pthread_mutex_t*)(void*)s->lock_mem); }
#endif

/* Drops a UTF-8 character that a cut left incomplete at the end of s. A
 * message cut inside a display's name (60 bytes of a 3-byte character)
 * was not UTF-8: ysp-vis's PyErr_SetString then raised an empty message
 * (CPython 3.11) or UnicodeDecodeError (3.12, 3.13) in place of the error
 * (review of c28e392c). */
static void yscr__utf8_end(char* s) {
    size_t n = strlen(s), i, want;
    unsigned char lead;
    if (!n) return;
    i = n - 1;
    while (i > 0 && n - i < 4 && ((unsigned char)s[i] & 0xC0) == 0x80) i--;
    lead = (unsigned char)s[i];
    want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - i < want) s[i] = '\0';
}

static void yscr__set_error(char* buf, size_t cap, const char* fmt, ...) {
    va_list ap;
    if (!buf || cap == 0) return;
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    yscr__utf8_end(buf);
}

static void yscr__copy(char* dst, size_t cap, const char* src) {
    size_t n;
    if (!dst || cap == 0) return;
    if (!src) src = "";
    n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
    if (n < strlen(src)) yscr__utf8_end(dst);   /* cut: a name in 64 bytes */
}

static uint32_t yscr__sat32(int64_t v) {
    if (v < 0) return 0;
    if (v > (int64_t)0xFFFFFFFEu) return 0xFFFFFFFEu;
    return (uint32_t)v;
}

/* --- abort (ABORT) ---------------------------------------------------------
 * One state per process: SDL's event watch (on the frame thread or on SDL's
 * raw-input thread), the panic watchdog's keyboard hook and
 * yscr_request_abort() write it from any thread, and each screen's begin()
 * reads it. */
#if defined(_WIN32)
static int32_t yscr__a_inc(volatile int32_t* p) { return (int32_t)InterlockedIncrement((volatile LONG*)p); }
static int32_t yscr__a_load(volatile int32_t* p) { return (int32_t)InterlockedCompareExchange((volatile LONG*)p, 0, 0); }
static void yscr__a_store(volatile int32_t* p, int32_t v) { (void)InterlockedExchange((volatile LONG*)p, (LONG)v); }
static int yscr__a_cas(volatile int32_t* p, int32_t want, int32_t v) {
    return InterlockedCompareExchange((volatile LONG*)p, (LONG)v, (LONG)want) == (LONG)want;
}
static int64_t yscr__a_load64(volatile int64_t* p) { return (int64_t)InterlockedCompareExchange64((volatile LONG64*)p, 0, 0); }
/* x86 MSVC has no InterlockedExchange64 (CI's 32-bit build, v0.10.4);
 * its 64-bit compare-exchange (cmpxchg8b) is the one 64-bit atomic there. */
static void yscr__a_store64(volatile int64_t* p, int64_t v) {
#if defined(_M_IX86) || defined(__i386__)
    LONG64 old = *(volatile LONG64*)p;
    for (;;) {
        LONG64 seen = InterlockedCompareExchange64((volatile LONG64*)p, (LONG64)v, old);
        if (seen == old) break;
        old = seen;
    }
#else
    (void)InterlockedExchange64((volatile LONG64*)p, (LONG64)v);
#endif
}
#else
static int32_t yscr__a_inc(volatile int32_t* p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static int32_t yscr__a_load(volatile int32_t* p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
static void yscr__a_store(volatile int32_t* p, int32_t v) { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
static int yscr__a_cas(volatile int32_t* p, int32_t want, int32_t v) {
    return __atomic_compare_exchange_n(p, &want, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
static int64_t yscr__a_load64(volatile int64_t* p) { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
static void yscr__a_store64(volatile int64_t* p, int64_t v) { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
#endif

/* yscr__abort_entry.flags: who saw it */
#define YSCR__AB_HOOK     0x1u   /* the panic watchdog's keyboard hook         */
#define YSCR__AB_INJECTED 0x2u   /* the key came from SendInput or the like    */
#define YSCR__AB_SDL      0x4u   /* SDL's event watch                          */
#define YSCR__ABORT_LOG   16
/* Reports of one key press: the hook sees it as Windows reads it, SDL's
 * raw path 0.1 to 0.7 ms later, and SDL's message path, which with the raw
 * keyboard on reports a key with no scan code a second time (INPUT): up to
 * 17.1 ms later in 517 of 518 virtual-key taps, 34.2 ms in one. Remote
 * desktop and assistive tools inject by virtual key, so at 30 ms two
 * presses through one could count as four and meet the panic rule. A
 * person cannot press twice within 50 ms. */
#define YSCR__AB_SAME_NS  50000000

typedef struct yscr__abort_entry {
    volatile int32_t seq;      /* the entry's number, written last; 0 while written */
    uint32_t reason, flags, key, mods;
    int64_t  t;                /* RT ns                                          */
} yscr__abort_entry;

static struct {
    yscr__abort_entry log[YSCR__ABORT_LOG];
    volatile int32_t seq;      /* the last entry's number                        */
    volatile int32_t lock;     /* writers of last_t and press[]                  */
    volatile int64_t ack;      /* when a begin() last reported an abort          */
    volatile int64_t sdl_off;  /* RT ns minus SDL ticks                          */
    int32_t  users;            /* open screens                                   */
    int32_t  off;
    uint32_t key, mods;        /* the combination; mods 0 = the key alone        */
    int64_t  last_t;           /* the last press counted                         */
    int64_t  press[8];         /* the last presses, for the panic rule           */
    int32_t  n_press;
    int32_t  sdl_held;         /* the abort key, as SDL's events say          */
    int32_t  presses;          /* the panic rule; 0 = no watchdog armed          */
    int64_t  window_ns, grace_ns;
} yscr__ab;

/* The panic released the display (PANIC, v0.10.0): every later begin() of a
 * screen whose window the window thread owns returns YSCR_QUIT with
 * YSCR_ABORT_PANIC, until the last such screen closes. */
static volatile int32_t yscr__released;
/* The panic released the display of this screen: begin() returns
 * YSCR_QUIT from now on. On macOS the main run loop is the window
 * thread's counterpart (PANIC). */
static int yscr__released_on(const yscr_screen* s) {
    return (s->wt || s->backend == YSCR_BACKEND_METAL) && yscr__a_load(&yscr__released);
}

/* With the window thread, SDL keeps the string of a text, IME, drop or
 * clipboard event in the memory of the thread that takes the event, and
 * frees it at that thread's next pump (SDL_FreeTemporaryMemory, SDL 3.4.0's
 * SDL_events.c). The frame thread never pumps, so yscr_poll() notes such
 * an event and the next begin() or close() frees the thread's SDL memory. */
static int yscr__tls_dirty;
/* Test seam: 0 keeps the strings, to measure what they cost
 * (examples/screen/window_thread.c --text). */
#ifndef YSCR__TLS_CLEANUP
#define YSCR__TLS_CLEANUP 1
#endif

/* The window thread's mode (WINDOW THREAD): one per process while screens
 * with a window are open, because SDL has one main thread. */
#define YSCR__WT_WHY_NONE     0   /* AUTO chose on                              */
#define YSCR__WT_WHY_NAMED    1   /* desc.window_thread ON or OFF               */
#define YSCR__WT_WHY_BACKEND  2   /* AUTO: not DXGI_FLIP or COMPOSITION         */
#define YSCR__WT_WHY_PLATFORM 3   /* AUTO: not Windows, or YRT_NO_THREADS       */
#define YSCR__WT_WHY_PROCESS  4   /* AUTO: the mode of the screens already open */
#define YSCR__WT_WHY_SDL      5   /* AUTO: SDL video was up on another thread   */
static int32_t yscr__wt_mode_now;    /* YSCR_WINDOW_THREAD_ON or _OFF; 0 = none open */
static int32_t yscr__wt_mode_users;  /* open screens with a window                  */

/* The mode for a screen with a window: YSCR_WINDOW_THREAD_ON or _OFF and
 * *why, or 0 with *err when open() must fail. want is desc.window_thread;
 * native: DXGI_FLIP or COMPOSITION; available: the build has the window
 * thread; process: the open screens' mode (0 none); sdl_elsewhere: SDL's
 * video is up and no screen holds it, so another thread is SDL's main
 * thread (2: an earlier close kept it up, INPUT "The gate"). Pure:
 * tests/adapt/screen_test.c calls it. */
static int32_t yscr__wt_decide(int32_t want, int native, int available, int32_t process, int sdl_elsewhere,
                               int32_t* why, const char** err) {
    int32_t natural, nwhy;
    *err = NULL;
    *why = YSCR__WT_WHY_NAMED;
    if (want == YSCR_WINDOW_THREAD_ON) {
        if (!available) *err = "desc.window_thread ON needs Windows and threads (not the web, not YRT_NO_THREADS)";
        else if (process == YSCR_WINDOW_THREAD_OFF) *err = "desc.window_thread differs from another open screen's: one mode per process";
        else if (sdl_elsewhere == 2)
            *err = "desc.window_thread ON: an earlier close kept SDL's video up (a push into the input bridge was still "
                   "inside after 1 s; yscr_input_stats.sdl_kept), and its thread stays SDL's main thread: leave "
                   "desc.window_thread AUTO or OFF";
        else if (sdl_elsewhere) *err = "desc.window_thread ON: SDL's video is up on another thread, which SDL made its main thread";
        return *err ? 0 : YSCR_WINDOW_THREAD_ON;
    }
    if (want == YSCR_WINDOW_THREAD_OFF) {
        if (process == YSCR_WINDOW_THREAD_ON) *err = "desc.window_thread differs from another open screen's: one mode per process";
        return *err ? 0 : YSCR_WINDOW_THREAD_OFF;
    }
    natural = YSCR_WINDOW_THREAD_ON;
    nwhy = YSCR__WT_WHY_NONE;
    if (!available) { natural = YSCR_WINDOW_THREAD_OFF; nwhy = YSCR__WT_WHY_PLATFORM; }
    else if (!native) { natural = YSCR_WINDOW_THREAD_OFF; nwhy = YSCR__WT_WHY_BACKEND; }
    else if (sdl_elsewhere) { natural = YSCR_WINDOW_THREAD_OFF; nwhy = YSCR__WT_WHY_SDL; }
    *why = nwhy;
    if (process == 0 || process == natural) return natural;
    if (process == YSCR_WINDOW_THREAD_OFF) { *why = YSCR__WT_WHY_PROCESS; return YSCR_WINDOW_THREAD_OFF; }
    /* the window thread runs, and AUTO would leave this window off it */
    *err = nwhy == YSCR__WT_WHY_BACKEND
         ? "desc.window_thread AUTO is off for this backend, and another open screen has the window thread: "
           "set desc.window_thread ON (call SDL on the window only through yscr_window_call) or close that screen"
         : "desc.window_thread AUTO cannot join the window thread of the open screens";
    return 0;
}

static int yscr__win_call(yscr_screen* s, yscr_window_fn fn, void* ctx);
#if defined(YSCR__WT)
static int yscr__wt_running(void);
static int yscr__wt_call(yscr_window_fn fn, void* ctx);
#else
/* No window thread in this build: everything runs on the caller's thread. */
static int yscr__wt_running(void) { return 0; }
static int yscr__wt_call(yscr_window_fn fn, void* ctx) { fn(ctx); return YSCR_OK; }
#endif


static int32_t yscr__abort_push(uint32_t reason, uint32_t flags, uint32_t key, uint32_t mods, int64_t t) {
    int32_t n = yscr__a_inc(&yscr__ab.seq);
    yscr__abort_entry* e = &yscr__ab.log[(uint32_t)n % YSCR__ABORT_LOG];
    yscr__a_store(&e->seq, 0);
    e->reason = reason;
    e->flags = flags;
    e->key = key;
    e->mods = mods;
    e->t = t;
    yscr__a_store(&e->seq, n);
    return n;
}

/* The panic rule on a press at t: enough presses within the window, and no
 * begin() has reported an abort for the grace time, so the frame loop looks
 * hung. A loop that reported press 1 is saving, and must not be killed. */
static int yscr__panic_due(int64_t t) {
    int i, n = 0;
    int64_t ack = yscr__a_load64(&yscr__ab.ack);
    yscr__ab.press[(uint32_t)yscr__ab.n_press++ % 8u] = t;
    if (yscr__ab.presses <= 0) return 0;
    for (i = 0; i < 8; i++)
        if (yscr__ab.press[i] && yscr__ab.press[i] <= t && t - yscr__ab.press[i] < yscr__ab.window_ns) n++;
    return n >= yscr__ab.presses && (ack == 0 || t - ack > yscr__ab.grace_ns);
}

/* A press is a key-down after an up: Windows repeats key-downs while a key
 * is held, and a held combination must not count as several presses. */
/* --- raw mice: the queue, the decoder, the guard (pure; INPUT, "Raw mice") ------- */

/* The input bridge's store (INPUT, "The input bridge"). Many producers,
 * one decoder: a record goes in slot seq % size, and its doorbell carries
 * seq, so a doorbell finds its own record or learns it is gone; a record
 * whose doorbell nobody decodes is overwritten when the store wraps,
 * instead of holding its slot forever. */
#ifndef YSCR_INPUT_STORE
#define YSCR_INPUT_STORE 4096   /* records, a power of two */
#endif
#define YSCR__IN_MASK ((uint32_t)YSCR_INPUT_STORE - 1u)
#define YSCR__IN_SEQ  0x7FFFFFFFu   /* sequences stay positive: -1 marks a write */
typedef struct yscr__in_slot {
    volatile int32_t seq;     /* the record's sequence, written last; -1 while written */
    volatile int32_t state;   /* 0 empty, 1 stored, 2 decoded                 */
    volatile int32_t bell;    /* 1: SDL refused its doorbell                   */
    int32_t          origin;  /* 1: desc.raw_mice's reader                     */
    yin_event      e;
} yscr__in_slot;
/* One key of the second-report filter (INPUT, "Second key reports"). */
#define YSCR__KEYS          16
#define YSCR__KEY_DEDUP_NS  50000000
typedef struct yscr__key {
    int64_t  t;               /* the kept key-down's time                      */
    uint32_t device, control;
    uint8_t  used, down;      /* down: the kept key-down's key-up not seen yet */
    uint8_t  dropped;         /* dropped key-downs whose key-up is to drop     */
    uint8_t  reserved_;
} yscr__key;
static struct {
    volatile int32_t next;    /* the next sequence, unmasked                   */
    volatile int32_t overwritten, refused, pending, lost;
    volatile int32_t key_doubles, key_double_ups;
    uint32_t type;            /* the doorbell's SDL type; 0 = no SDL yet       */
    volatile int32_t up;      /* screens with SDL's video up (yscr__in_up())   */
    volatile int32_t busy;    /* pushes inside the gate (yscr__in_enter())     */
    volatile int32_t closed;  /* pushes refused: no screen's SDL up            */
    volatile int32_t keep;    /* 1: a close left SDL's video up (in_close())   */
    volatile int32_t kept;    /* closes that did                               */
    volatile int32_t flush;   /* 1: the next first screen up flushes SDL's queue */
    volatile int32_t close_refused; /* closes refused at entry (yscr_close())   */
    uint32_t mouse_next;      /* yscr_poll_mouse()'s scan; the frame thread  */
    uint32_t logged[4];       /* the counters the last record showed           */
    yscr__key key[YSCR__KEYS];/* the key filter's table; the frame thread      */
    uint32_t key_next;        /* the slot the next new key takes               */
    yscr__in_slot slot[YSCR_INPUT_STORE];
} yscr__in;

static void yscr__a_dec(volatile int32_t* p) {
    int32_t v;
    do { v = yscr__a_load(p); } while (!yscr__a_cas(p, v, v - 1));
}

/* Any thread. Returns the record's sequence. */
static int32_t yscr__in_store(const yin_event* e, int32_t origin) {
    uint32_t raw = (uint32_t)yscr__a_inc(&yscr__in.next) - 1u;
    int32_t seq = (int32_t)(raw & YSCR__IN_SEQ);
    yscr__in_slot* sl = &yscr__in.slot[raw & YSCR__IN_MASK];
    if (yscr__a_load(&sl->state) == 1) yscr__a_inc(&yscr__in.overwritten);
    if (yscr__a_cas(&sl->bell, 1, 0)) yscr__a_dec(&yscr__in.pending);
    yscr__a_store(&sl->seq, -1);
    sl->e = *e;
    sl->origin = origin;
    yscr__a_store(&sl->state, 1);
    yscr__a_store(&sl->seq, seq);
    return seq;
}

/* Test-only seam, not API: tests/adapt/screen_test.c rings its own
 * doorbells. 1 when SDL took the doorbell. */
#ifndef YSCR__DOORBELL
#define YSCR__OWN_DOORBELL 1
#if !defined(YSCR_NO_SDL)
static int yscr__doorbell(int32_t seq) {
    SDL_Event ev;
    if (!yscr__in.type) return 0;
    memset(&ev, 0, sizeof ev);
    ev.type = yscr__in.type;
    ev.user.code = seq;
    return SDL_PushEvent(&ev) ? 1 : 0;
}
#define YSCR__DOORBELL(seq) yscr__doorbell(seq)
#else
#define YSCR__DOORBELL(seq) ((void)(seq), 0)
#endif
#endif

/* The gate (v0.22.0). SDL's quit destroys its queue's and its event
 * watches' locks while a producer thread may be inside SDL_PushEvent()
 * (SDL 3.4.18, SDL_StopEventLoop()): a push then blocked for ever or
 * touched freed memory. A push reads up, counts itself busy, then reads
 * up again before it enters SDL; only the second read admits it. The
 * last screen's close lowers up before it reads busy (both seq_cst), so
 * the close sees the push in progress or the push sees the close. */
#ifndef YSCR__THREAD_LOCAL
#if defined(__cplusplus)
#define YSCR__THREAD_LOCAL thread_local
#elif defined(_MSC_VER)
#define YSCR__THREAD_LOCAL __declspec(thread)
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define YSCR__THREAD_LOCAL _Thread_local
#else
#define YSCR__THREAD_LOCAL __thread
#endif
#endif
/* The pushes this thread is inside: close() and open() refuse to run
 * there (yscr__in_refuse()). */
static YSCR__THREAD_LOCAL int32_t yscr__in_depth;

/* A close inside an SDL event watch (SDL_PushEvent() runs it with the
 * watch list's lock held) would quit SDL or destroy the window under that
 * lock, wait for producers blocked on it, or join the raw mouse reader it
 * runs on. Refused whole, before anything changes, so the screen stays
 * valid. The reader threads run the caller's code only inside a push, so
 * the depth covers them too. */
static int yscr__in_refuse(void) { return yscr__in_depth > 0; }

static int yscr__in_enter(void) {
    /* A push that sees no screen up stays out of busy: else the next first
     * screen up after a kept close would read it as a push still inside
     * and skip the store's reset. The check after the count is the gate. */
    if (yscr__a_load(&yscr__in.up) <= 0) {
        yscr__a_inc(&yscr__in.closed);
        return 0;
    }
    yscr__a_inc(&yscr__in.busy);
    if (yscr__a_load(&yscr__in.up) > 0 && yscr__in.type) {
        yscr__in_depth++;
        return 1;
    }
    yscr__a_dec(&yscr__in.busy);
    yscr__a_inc(&yscr__in.closed);
    return 0;
}

static void yscr__in_leave(void) {
    yscr__in_depth--;
    yscr__a_dec(&yscr__in.busy);
}

/* Test-only seam, not API: screen_test.c counts the flushes. */
#ifndef YSCR__IN_FLUSH
#if !defined(YSCR_NO_SDL)
#define YSCR__IN_FLUSH() SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST)
#else
#define YSCR__IN_FLUSH() ((void)0)
#endif
#endif

/* Only SDL's window part raises and lowers the gate; the seam's test
 * (a YSCR__DOORBELL of its own) calls them too. */
#if !defined(YSCR_NO_SDL) || !defined(YSCR__OWN_DOORBELL)
/* A screen's SDL video is up. The first one drops what a session before
 * left in the store, and a refused doorbell of that session would else
 * be rung again in this one, a stale record counted as overwritten. Not
 * while a push is still inside (a close that kept SDL up after its wait):
 * that push writes its slot. */
static void yscr__in_up(void) {
    int first = yscr__a_load(&yscr__in.up) == 0, kept = yscr__a_load(&yscr__in.keep) != 0;
    /* busy can also count a push being refused that read up before the
     * last close lowered it, so it decides only after a kept close: only
     * then can a push still be inside */
    if (first && (!kept || yscr__a_load(&yscr__in.busy) == 0)) {
        uint32_t i;
        for (i = 0; i < (uint32_t)YSCR_INPUT_STORE; i++) {
            yscr__a_store(&yscr__in.slot[i].bell, 0);
            yscr__a_store(&yscr__in.slot[i].state, 0);
        }
        yscr__a_store(&yscr__in.pending, 0);
    }
    /* SDL kept up: its queue still holds the last session's events. Once:
     * later sessions start from a queue their own close emptied, and the
     * flush also drops the caller's events for other SDL windows. */
    if (first && yscr__a_cas(&yscr__in.flush, 1, 0)) YSCR__IN_FLUSH();
    yscr__a_inc(&yscr__in.up);
}

/* Before a screen takes SDL's video down. The last one shuts the gate and
 * waits for the pushes in progress, at most YSCR__IN_QUIET_NS: a producer
 * stuck in SDL (a caller's event watch that blocks) must not hang close.
 * 1: none is inside, SDL may quit. 0: the wait ran out. Never on a
 * thread inside a push (yscr__in_refuse()). Once a close kept SDL up,
 * SDL never quits again, so no later close waits. */
#ifndef YSCR__IN_QUIET_NS
#define YSCR__IN_QUIET_NS 1000000000LL
#endif
static int yscr__in_down(void) {
    int32_t v;
    int64_t end;
    do { v = yscr__a_load(&yscr__in.up); } while (v > 0 && !yscr__a_cas(&yscr__in.up, v, v - 1));
    if (v != 1 || yscr__a_load(&yscr__in.keep)) return 1;
    end = yscr__now() + YSCR__IN_QUIET_NS;
    for (;;) {
        /* the clock before the look (v0.24.2): a close stalled past the
         * end after a look kept SDL up for a push that left in the stall */
        int64_t now = yscr__now();
        if (yscr__a_load(&yscr__in.busy) <= 0) return 1;
        if (now >= end) return 0;
        YSCR__SLEEP_UNTIL(now + 100000, 0);
    }
}

/* The window part of close(): 1 when SDL's video may go down. Else SDL
 * stays up to the process's end (its quit would free the lock and the
 * watch list a push still holds: SDL_DispatchEventWatchList() calls the
 * watches with the list's lock held), counted in sdl_kept. */
static int yscr__in_close(void) {
    if (yscr__in_down()) return 1;
    yscr__a_store(&yscr__in.keep, 1);
    yscr__a_store(&yscr__in.flush, 1);
    yscr__a_inc(&yscr__in.kept);
    return 0;
}
#endif

static int yscr__in_push(const yin_event* e, int32_t origin) {
    int32_t seq;
    if (!yscr__in_enter()) return YSCR_ERR_CLOSED;
    seq = yscr__in_store(e, origin);
    if (!YSCR__DOORBELL(seq)) {
        yscr__in_slot* sl = &yscr__in.slot[(uint32_t)seq & YSCR__IN_MASK];
        yscr__a_inc(&yscr__in.refused);
        if (yscr__a_load(&sl->seq) == seq && yscr__a_cas(&sl->bell, 0, 1)) yscr__a_inc(&yscr__in.pending);
    }
    yscr__in_leave();
    return 0;
}

/* The frame thread: the record of doorbell seq. 1 found (and marked
 * decoded), 0 gone (overwritten), -1 decoded already. */
static int yscr__in_take(int32_t seq, yin_event* out, int32_t* origin) {
    yscr__in_slot* sl;
    yin_event copy;
    int32_t o;
    if (seq < 0) return 0;
    sl = &yscr__in.slot[(uint32_t)seq & YSCR__IN_MASK];
    if (yscr__a_load(&sl->seq) != seq) return 0;
    copy = sl->e;
    o = sl->origin;
    if (yscr__a_load(&sl->seq) != seq) return 0;           /* torn: rewritten meanwhile */
    if (!yscr__a_cas(&sl->state, 1, 2)) return yscr__a_load(&sl->seq) == seq ? -1 : 0;
    if (yscr__a_load(&sl->seq) != seq) return 0;
    if (yscr__a_cas(&sl->bell, 1, 0)) yscr__a_dec(&yscr__in.pending);
    *out = copy;
    if (origin) *origin = o;
    return 1;
}

/* The frame thread, when SDL's queue is empty: push the doorbells SDL
 * refused again, oldest first. Returns how many SDL took. */
static int yscr__in_rebell(void) {
    uint32_t raw, i, start;
    int pushed = 0, waiting = 0;
    if (yscr__a_load(&yscr__in.pending) <= 0) return 0;
    raw = (uint32_t)yscr__a_load(&yscr__in.next);
    start = raw > YSCR_INPUT_STORE ? raw - YSCR_INPUT_STORE : 0;
    for (i = start; i != raw; i++) {
        yscr__in_slot* sl = &yscr__in.slot[i & YSCR__IN_MASK];
        int32_t seq = (int32_t)(i & YSCR__IN_SEQ);
        if (!yscr__a_load(&sl->bell) || yscr__a_load(&sl->state) != 1 || yscr__a_load(&sl->seq) != seq) continue;
        if (!YSCR__DOORBELL(seq)) { waiting = 1; break; }
        if (yscr__a_cas(&sl->bell, 1, 0)) yscr__a_dec(&yscr__in.pending);
        pushed++;
    }
    if (!pushed && !waiting) yscr__a_store(&yscr__in.pending, 0);   /* nothing left */
    return pushed;
}

/* A mouse SDL does not list: say so on every event, log it the first time. */
static int yscr__unlisted(yscr_screen* s, uint32_t device, int64_t t) {
    int i, free_i = -1;
    if (!s || !device) return 0;
    for (i = 0; i < YSCR__MAX_DEVS; i++)
        if (s->dev_kind[i] == YSCR_DEV_MOUSE && s->dev_id[i] == device) return 0;
    for (i = 0; i < 16; i++) {
        if (s->rm_unlisted[i] == device) return 1;
        if (!s->rm_unlisted[i] && free_i < 0) free_i = i;
    }
    if (free_i >= 0) s->rm_unlisted[free_i] = device;
    if (s->ring) {
        yrt_event ev;
        memset(&ev, 0, sizeof ev);
        ev.source = (uint16_t)YRT_SRC_SCREEN;
        ev.kind = (uint16_t)YSCR_EV_DEVICE;
        ev.t_ns = (uint64_t)t;
        ev.aux = s->display_index;
        ev.u.u32[0] = YSCR_DEV_MOUSE;
        ev.u.u32[1] = YSCR_DEV_ADDED;
        ev.u.u64[1] = device;
        memcpy(ev.u.bytes + 16, "raw, not in SDL's list", 22);
        yrt_ring_push(s->ring, &ev);
    }
    return 1;
}

/* A decoded doorbell: the record, with the unlisted flag on a raw mouse. */
static int yscr__in_decode(yscr_screen* s, int32_t seq, yin_event* out) {
    int r = yscr__in_take(seq, out, NULL);
    if (r == 0) yscr__a_inc(&yscr__in.lost);
    if (r <= 0) return 0;
    if (out->kind == YIN_KIND_MOUSE && yscr__unlisted(s, out->device, out->t)) out->flags |= YIN_UNLISTED;
    return 1;
}

/* Two reports can be of one press when their devices are equal or one is
 * 0: SDL gives the raw path the keyboard's handle, the message path and
 * injected input 0. Two keyboards are two presses. */
static int yscr__key_dev(uint32_t a, uint32_t b) { return a == b || a == 0 || b == 0; }

/* The second-report filter (INPUT, "Second key reports"): 1 keeps e, 0
 * drops it (counted, and logged on s's ring). Keyboard presses and
 * releases only. The frame thread. */
static int yscr__key_keep(yscr_screen* s, const yin_event* e) {
    int64_t win = s && s->key_dedup_ns ? s->key_dedup_ns : YSCR__KEY_DEDUP_NS;
    yscr__key* k;
    int i;
    if (e->kind != YIN_KIND_KEYBOARD || win <= 0) return 1;
    if (e->type == YIN_RELEASE) {
        yscr__key* any = NULL;
        /* A device-0 key-up cannot be the key-up of a press kept with a
         * keyboard's id, so where such a press has a dropped report
         * pending, it is that report's. Else it could take another
         * keyboard's held key, and that keyboard's own key-up would pass
         * too (found by examples/response/trial_two_keyboards.c, v0.4.2). */
        if (e->device == 0)
            for (i = 0; i < YSCR__KEYS; i++) {
                k = &yscr__in.key[i];
                if (!k->used || !k->dropped || !k->device || k->control != e->control) continue;
                k->dropped--;
                yscr__a_inc(&yscr__in.key_double_ups);
                return 0;
            }
        /* the kept press's key-up first, whichever report it came from;
         * the same device before device 0, so table order cannot pair a
         * key-up with another keyboard's press */
        for (i = 0; i < YSCR__KEYS; i++) {
            k = &yscr__in.key[i];
            if (!k->used || !k->down || k->control != e->control || !yscr__key_dev(k->device, e->device)) continue;
            if (k->device == e->device) { any = k; break; }
            if (!any) any = k;
        }
        if (any) {
            any->down = 0;
            return 1;
        }
        for (i = 0; i < YSCR__KEYS; i++) {
            k = &yscr__in.key[i];
            if (!k->used || !k->dropped || k->control != e->control || !yscr__key_dev(k->device, e->device)) continue;
            k->dropped--;
            yscr__a_inc(&yscr__in.key_double_ups);
            return 0;
        }
        return 1;
    }
    if (e->type != YIN_PRESS || (e->flags & YIN_REPEAT)) return 1;
    for (i = 0; i < YSCR__KEYS; i++) {
        int64_t dt;
        k = &yscr__in.key[i];
        if (!k->used || k->control != e->control || !yscr__key_dev(k->device, e->device)) continue;
        dt = e->t - k->t;
        if (dt == 0 && k->device == e->device) return 1;      /* the kept report again */
        if (dt >= win || dt <= -win) continue;
        if (k->dropped < 255) k->dropped++;
        yscr__a_inc(&yscr__in.key_doubles);
        if (s && s->ring) {
            yrt_event ev;
            memset(&ev, 0, sizeof ev);
            ev.source = (uint16_t)YRT_SRC_SCREEN;
            ev.kind = (uint16_t)YSCR_EV_KEY_DOUBLE;
            ev.t_ns = (uint64_t)e->t;
            ev.aux = s->display_index;
            ev.u.i64[0] = dt;
            ev.u.u32[2] = e->control;
            ev.u.u32[3] = e->device;
            ev.u.u32[4] = k->device;
            yrt_ring_push(s->ring, &ev);
        }
        return 0;
    }
    /* kept: this keyboard's slot for the key, else the oldest */
    k = NULL;
    for (i = 0; i < YSCR__KEYS && !k; i++)
        if (yscr__in.key[i].used && yscr__in.key[i].control == e->control && yscr__in.key[i].device == e->device)
            k = &yscr__in.key[i];
    if (!k) {
        k = &yscr__in.key[yscr__in.key_next];
        yscr__in.key_next = (yscr__in.key_next + 1u) % YSCR__KEYS;
    }
    k->t = e->t;
    k->device = e->device;
    k->control = e->control;
    k->used = k->down = 1;
    k->dropped = 0;
    return 1;
}

/* At begin(): one YSCR_EV_INPUT_LOST record when a counter moved. */
static void yscr__in_log(yscr_screen* s) {
    uint32_t v[4];
    yrt_event ev;
    v[0] = (uint32_t)yscr__a_load(&yscr__in.overwritten);
    v[1] = (uint32_t)yscr__a_load(&yscr__in.refused);
    v[2] = (uint32_t)yscr__a_load(&yscr__in.lost);
    v[3] = (uint32_t)yscr__a_load(&yscr__in.pending);
    if (v[0] == yscr__in.logged[0] && v[1] == yscr__in.logged[1] && v[2] == yscr__in.logged[2]) {
        yscr__in.logged[3] = v[3];   /* only the waiting count fell */
        return;
    }
    memcpy(yscr__in.logged, v, sizeof v);
    if (!s->ring) return;
    memset(&ev, 0, sizeof ev);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_INPUT_LOST;
    ev.t_ns = (uint64_t)YSCR__NOW();
    ev.aux = s->display_index;
    memcpy(&ev.u.u32[0], v, sizeof v);
    yrt_ring_push(s->ring, &ev);
}

/* RAWMOUSE's flags and button flags, as winuser.h defines them; repeated
 * here so the decoder and its test need no Windows header. */
#define YSCR__RI_MOVE_ABSOLUTE   0x0001u
#define YSCR__RI_VIRTUAL_DESKTOP 0x0002u
#define YSCR__RI_WHEEL           0x0400u
#define YSCR__RI_HWHEEL          0x0800u

/* One RAWMOUSE (usFlags, usButtonFlags, usButtonData, lLastX, lLastY). */
static void yscr__mouse_decode(uint16_t flags, uint16_t bflags, uint16_t bdata, int32_t lx, int32_t ly,
                                 uint32_t device, int64_t t, yscr_mouse_event* e) {
    /* down, up bit pairs: left, right, middle, button 4, button 5 */
    static const uint8_t button[5] = { YSCR_MOUSE_LEFT, YSCR_MOUSE_RIGHT, YSCR_MOUSE_MIDDLE,
                                       YSCR_MOUSE_X1, YSCR_MOUSE_X2 };
    int i;
    memset(e, 0, sizeof *e);
    e->t = t;
    e->device = device;
    e->dx = lx;
    e->dy = ly;
    for (i = 0; i < 5; i++) {
        if (bflags & (1u << (2 * i))) e->down |= button[i];
        if (bflags & (2u << (2 * i))) e->up |= button[i];
    }
    if (bflags & YSCR__RI_WHEEL) e->wheel = (int16_t)bdata;
    if (bflags & YSCR__RI_HWHEEL) e->hwheel = (int16_t)bdata;
    if (flags & YSCR__RI_MOVE_ABSOLUTE) e->flags |= YSCR_MOUSE_ABSOLUTE;
    if (flags & YSCR__RI_VIRTUAL_DESKTOP) e->flags |= YSCR_MOUSE_VIRTUAL_DESKTOP;
}

/* The registration guard, once a frame: SDL's relative mode takes the
 * mouse registration while it is on, and removes it for the process when
 * it ends (measured). Returns 0, YSCR_RAW_MICE_SUSPENDED when relative
 * mode took the mice, or YSCR_RAW_MICE_REGISTERED when the reader must
 * register again. *suspended is the screen's state. */
static int yscr__rm_guard(int32_t* suspended, int relative, int registered) {
    if (relative) {
        if (*suspended) return 0;
        *suspended = 1;
        return (int)YSCR_RAW_MICE_SUSPENDED;
    }
    *suspended = 0;
    return registered ? 0 : (int)YSCR_RAW_MICE_REGISTERED;
}

static void yscr__rm_log(yscr_screen* s, uint32_t what) {
    yrt_event ev;
    if (!s->ring) return;
    memset(&ev, 0, sizeof ev);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_RAW_MICE;
    ev.t_ns = (uint64_t)YSCR__NOW();
    ev.aux = s->display_index;
    ev.u.u32[0] = what;
    ev.u.u32[1] = (uint32_t)yscr__a_load(&yscr__in.overwritten);
    yrt_ring_push(s->ring, &ev);
}

static int yscr__abort_edge(int32_t* held, int down) {
    int press = down && !*held;
    *held = down ? 1 : 0;
    return press;
}

/* A key-down that is not a repeat, at RT time t, with mods (YSCR_MOD_*)
 * held, from the source in flags. Returns 1 when the panic rule is met. */
static int yscr__abort_key(uint32_t key, uint32_t mods, int64_t t, uint32_t flags) {
    int panic = 0;
    if (yscr__ab.users <= 0 || yscr__ab.off || key != yscr__ab.key) return 0;
    if ((mods & yscr__ab.mods) != yscr__ab.mods) return 0;
    while (!yscr__a_cas(&yscr__ab.lock, 0, 1)) { }
    if (!(yscr__ab.last_t && t - yscr__ab.last_t < YSCR__AB_SAME_NS && yscr__ab.last_t - t < YSCR__AB_SAME_NS)) {
        yscr__ab.last_t = t;
        yscr__abort_push(YSCR_ABORT_KEY, flags, key, mods, t);
        panic = yscr__panic_due(t);
    }
    yscr__a_store(&yscr__ab.lock, 0);
    return panic;
}

/* The panic rule's numbers (desc.panic_*); presses 0 turns it off. */
static void yscr__panic_config(int32_t presses, int64_t window_ns, int64_t grace_ns) {
    yscr__ab.presses = presses;
    yscr__ab.window_ns = window_ns;
    yscr__ab.grace_ns = grace_ns;
    memset(yscr__ab.press, 0, sizeof yscr__ab.press);
}

static const char* yscr__abort_open(yscr_screen* s, const yscr_desc* d) {
    uint32_t key = d->abort_keys.key ? d->abort_keys.key : YSCR_KEY_ESCAPE;
    uint32_t m = d->abort_keys.mods;
    int32_t off = d->abort_keys.off ? 1 : 0;
    if (m & ~(YSCR_MOD_SHIFT | YSCR_MOD_CTRL | YSCR_MOD_ALT | YSCR_MOD_GUI | YSCR_MOD_NONE))
        return "desc.abort_keys.mods has bits that are not YSCR_MOD_*";
    m = m == 0 ? YSCR_MOD_SHIFT : (m & YSCR_MOD_NONE) ? 0u : m;
    if (yscr__ab.users > 0 && (yscr__ab.key != key || yscr__ab.mods != m || yscr__ab.off != off))
        return "desc.abort_keys differs from another open screen's: there is one combination per process";
    yscr__ab.key = key;
    yscr__ab.mods = m;
    yscr__ab.off = off;
    yscr__ab.users++;
    s->abort_user = 1;
    s->abort_seen = yscr__a_load(&yscr__ab.seq);   /* not the aborts of before */
    return NULL;
}

/* Keys the panic watchdog's hook can name from an SDL keycode: Esc, F1 to
 * F12 (SDLK_F1 is 0x4000003A), a letter, a digit. */
static int yscr__vk_known(uint32_t key) {
    return key == YSCR_KEY_ESCAPE || (key >= 0x4000003Au && key <= 0x40000045u) ||
           (key >= 'a' && key <= 'z') || (key >= '0' && key <= '9');
}

static void yscr__abort_close(yscr_screen* s) {
    if (s->abort_user && --yscr__ab.users == 0) yscr__panic_config(0, 0, 0);
    s->abort_user = 0;
}

static int yscr__abort_pending(const yscr_screen* s) {
    return yscr__a_load(&yscr__ab.seq) != s->abort_seen;
}

/* Reports the log entries after the screen's last one: f gets the reasons,
 * the ring one YSCR_EV_ABORT record each. Returns 1 if there were any. */
static int yscr__abort_take(yscr_screen* s, yscr_frame* f) {
    int32_t cur = yscr__a_load(&yscr__ab.seq), k;
    uint32_t mask = 0;
    int32_t presses = 0;
    int64_t first = 0, now;
    if (cur == s->abort_seen) return 0;
    now = yscr__now();
    for (k = s->abort_seen + 1; k - cur <= 0; k++) {
        yscr__abort_entry* e = &yscr__ab.log[(uint32_t)k % YSCR__ABORT_LOG];
        yscr__abort_entry c;
        int32_t s1 = yscr__a_load(&e->seq);
        if (s1 - k < 0) break;              /* still being written: the next begin() */
        c.reason = e->reason; c.flags = e->flags; c.key = e->key; c.mods = e->mods; c.t = e->t;
        if (s1 != k || yscr__a_load(&e->seq) != k) continue;   /* written over: lost */
        mask |= c.reason;
        if (c.reason & YSCR_ABORT_KEY) presses++;
        if (!first) first = c.t ? c.t : now;
        if (s->ring) {
            yrt_event ev;
            memset(&ev, 0, sizeof ev);
            ev.source = (uint16_t)YRT_SRC_SCREEN;
            ev.kind = (uint16_t)YSCR_EV_ABORT;
            ev.t_ns = (uint64_t)(c.t ? c.t : now);
            ev.aux = s->display_index;
            ev.u.u32[0] = c.reason;
            ev.u.u32[1] = c.flags;
            ev.u.u32[2] = c.key;
            ev.u.u32[3] = c.mods;
            ev.u.i64[2] = now;
            yrt_ring_push(s->ring, &ev);
        }
    }
    s->abort_seen = k - 1;
    if (!mask) return 0;
    yscr__a_store64(&yscr__ab.ack, now);
    memset(f, 0, sizeof *f);
    f->abort = mask;
    f->abort_presses = presses;
    f->abort_ns = first;
    return 1;
}

/* Open screens with a window, for the close request's window id and for
 * the panic watchdog. Written by open() and close(), read on other threads
 * only to compare ids and, in a panic, to find rings and switched modes. */
#define YSCR__SLOTS 8
static struct { yscr_screen* s; uint32_t win; } yscr__slot[YSCR__SLOTS];

static void yscr__slot_take(yscr_screen* s, uint32_t win) {
    int i;
    for (i = 0; i < YSCR__SLOTS; i++)
        if (!yscr__slot[i].s) { yscr__slot[i].win = win; yscr__slot[i].s = s; s->abort_slot = i + 1; return; }
}

static void yscr__slot_free(yscr_screen* s) {
    if (s->abort_slot) { yscr__slot[s->abort_slot - 1].s = NULL; yscr__slot[s->abort_slot - 1].win = 0; }
    s->abort_slot = 0;
}

YSCR_API void yscr_request_abort(void) {
    yscr__abort_push(YSCR_ABORT_REQUEST, 0, 0, 0, yscr__now());
}

/* YSCR_EV_PANIC on each armed screen's ring (PANIC): from the watchdog's
 * thread, as the release or the end of the process begins. */
static void yscr__panic_records(int64_t now, uint32_t released) {
    int i;
    for (i = 0; i < YSCR__SLOTS; i++) {
        yscr_screen* s = yscr__slot[i].s;
        if (s && s->panic_armed == 1 && s->ring) {
            yrt_event ev;
            memset(&ev, 0, sizeof ev);
            ev.source = (uint16_t)YRT_SRC_SCREEN;
            ev.kind = (uint16_t)YSCR_EV_PANIC;
            ev.t_ns = (uint64_t)now;
            ev.aux = s->display_index;
            ev.u.u32[0] = (uint32_t)yscr__ab.presses;
            ev.u.u32[1] = released;
            ev.u.i64[1] = yscr__a_load64(&yscr__ab.ack);
            yrt_ring_push(s->ring, &ev);
        }
    }
}

/* --- the default window icon (WINDOW ICON) ---------------------------------
 * Escher's impossible cube, drawn for this header: public domain like the
 * rest. Each byte is a run, (length - 1) << 4 | palette index; index 0 is
 * transparent. */
static const uint8_t yscr__icon_pal[5][4] = {
    {0,0,0,0}, {38,42,56,255}, {232,234,240,255}, {150,162,186,255}, {84,96,126,255}
};
static const uint8_t yscr__icon_rle[1292] = {
    0x40,0x03,0x01,0x13,0x90,0x23,0x11,0x43,0x40,0x13,0x01,0x03,0x01,0x00,0x41,0x13,0x01,0x00,0x13,0x01,0x00,0x03,0x01,0x50,
    0x03,0x11,0x00,0x23,0x00,0x03,0x01,0x30,0x13,0x01,0x03,0x01,0x00,0x21,0x00,0x03,0x01,0x00,0x33,0x01,0x00,0x03,0x01,0x00,
    0x03,0x01,0x10,0x03,0x01,0x00,0x01,0x13,0x01,0x10,0x03,0x01,0x00,0x03,0x01,0x10,0x03,0x01,0x10,0x01,0x03,0x01,0x10,0x03,
    0x01,0x00,0x03,0x01,0x10,0x03,0x01,0x20,0x03,0x01,0x10,0x03,0x01,0x00,0x03,0x01,0x10,0x03,0x01,0x20,0x03,0x01,0x10,0x03,
    0x01,0x00,0x03,0x01,0x00,0x43,0x00,0x03,0x01,0x10,0x03,0x01,0x00,0x03,0x01,0x03,0x41,0x00,0x03,0x01,0x00,0x13,0x01,0x00,
    0x03,0x11,0x50,0x03,0x01,0x00,0x13,0x10,0x13,0x60,0x03,0x01,0x13,0x01,0x10,0x11,0x43,0x10,0x03,0x01,0x03,0x01,0x40,0x31,
    0x33,0x11,0x20,0xa0,0x21,0xf0,0xb0,0x01,0x02,0x03,0x51,0xf0,0x40,0x21,0x02,0x03,0x01,0x42,0x41,0xe0,0x01,0x12,0x01,0x02,
    0x03,0x01,0x43,0x42,0x41,0x80,0x01,0x02,0x13,0x01,0x02,0x03,0x41,0x53,0x32,0x11,0x60,0x01,0x02,0x13,0x11,0x02,0x03,0x01,
    0x30,0x41,0x33,0x01,0x12,0x03,0x01,0x20,0x11,0x02,0x13,0x01,0x00,0x01,0x02,0x03,0x01,0x80,0x31,0x02,0x23,0x01,0x10,0x11,
    0x02,0x03,0x11,0x10,0x01,0x02,0x03,0x01,0x90,0x01,0x12,0x03,0x11,0x03,0x01,0x00,0x01,0x12,0x41,0x00,0x01,0x02,0x03,0x01,
    0x80,0x01,0x02,0x13,0x11,0x02,0x03,0x01,0x00,0x01,0x13,0x42,0x00,0x01,0x02,0x03,0x01,0x70,0x01,0x02,0x13,0x01,0x00,0x01,
    0x02,0x03,0x01,0x00,0x21,0x43,0x00,0x01,0x02,0x03,0x01,0x00,0x31,0x00,0x11,0x02,0x13,0x01,0x10,0x01,0x02,0x03,0x01,0x00,
    0x01,0x02,0x03,0x41,0x00,0x01,0x02,0x03,0x01,0x00,0x32,0x11,0x02,0x03,0x11,0x20,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,
    0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x33,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x40,0x01,
    0x02,0x03,0x01,0x00,0x21,0x03,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,
    0x01,0x30,0x11,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,0x02,
    0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,
    0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,
    0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,
    0x40,0x01,0x02,0x03,0x41,0x00,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x30,0x01,0x02,0x23,
    0x32,0x00,0x01,0x02,0x03,0x01,0x40,0x01,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x10,0x11,0x02,0x13,0x01,0x43,0x00,0x01,
    0x02,0x03,0x01,0x00,0x41,0x02,0x03,0x01,0x00,0x01,0x02,0x03,0x01,0x00,0x01,0x12,0x03,0x11,0x00,0x41,0x00,0x01,0x02,0x03,
    0x01,0x00,0x32,0x11,0x03,0x01,0x00,0x01,0x02,0x03,0x11,0x02,0x13,0x01,0x80,0x01,0x02,0x03,0x01,0x00,0x23,0x01,0x12,0x03,
    0x01,0x00,0x01,0x02,0x03,0x01,0x02,0x13,0x01,0x90,0x01,0x02,0x03,0x01,0x00,0x21,0x02,0x13,0x20,0x31,0x13,0x01,0xa0,0x01,
    0x02,0x03,0x01,0x00,0x11,0x02,0x13,0x01,0x20,0x01,0x12,0x41,0x90,0x01,0x02,0x03,0x11,0x12,0x03,0x11,0x40,0x13,0x42,0x41,
    0x40,0x01,0x02,0x03,0x01,0x02,0x13,0x01,0x60,0x01,0x53,0x42,0x31,0x00,0x01,0x02,0x03,0x01,0x13,0x01,0x80,0x41,0x53,0x32,
    0x11,0x02,0x03,0x01,0x03,0x01,0xe0,0x41,0x43,0x02,0x01,0x02,0x03,0x11,0xf0,0x40,0x41,0x23,0x01,0x90,0xf0,0xf0,0xf0,0xf0,
    0x00,0x01,0xf0,0xf0,0xd0,0x01,0x02,0x41,0xf0,0xf0,0x60,0x11,0x62,0x41,0xf0,0xf0,0x00,0x01,0x32,0x04,0x33,0x42,0x41,0xf0,
    0xa0,0x01,0x32,0x14,0x83,0x42,0x41,0xf0,0x40,0x01,0x32,0x24,0xd3,0x42,0x41,0xd0,0x11,0x22,0x44,0x31,0xe3,0x42,0x11,0xa0,
    0x01,0x32,0x34,0x11,0x04,0x01,0x10,0x41,0x83,0x11,0x32,0x04,0x01,0x90,0x01,0x32,0x34,0x11,0x03,0x04,0x01,0x60,0x41,0x23,
    0x11,0x32,0x14,0x01,0x80,0x01,0x32,0x24,0x11,0x23,0x04,0x01,0xb0,0x31,0x32,0x24,0x01,0x70,0x01,0x32,0x01,0x14,0x01,0x00,
    0x01,0x23,0x04,0x01,0xc0,0x11,0x22,0x44,0x01,0x50,0x11,0x32,0x31,0x10,0x01,0x23,0x04,0x01,0xb0,0x01,0x32,0x54,0x01,0x50,
    0x01,0x23,0x52,0x11,0x33,0x04,0x01,0xa0,0x01,0x32,0x34,0x11,0x04,0x01,0x50,0x01,0x73,0x22,0x33,0x04,0x11,0x80,0x01,0x32,
    0x24,0x11,0x13,0x04,0x01,0x50,0x01,0xe3,0x14,0x02,0x41,0x20,0x01,0x22,0x34,0x11,0x23,0x04,0x01,0x50,0x01,0xe3,0x14,0x03,
    0x42,0x21,0x22,0x34,0x01,0x00,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x41,0x63,0x14,0x53,0x42,0x34,0x01,0x10,0x01,0x23,0x04,
    0x01,0x50,0x01,0x23,0x04,0x01,0x20,0x21,0x33,0x14,0x93,0x24,0x11,0x20,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,
    0x01,0x23,0x14,0x01,0x83,0x14,0x01,0x40,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x00,0x41,
    0x33,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,
    0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,
    0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,
    0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,
    0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,
    0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x02,0x41,0x00,0x01,0x23,0x04,0x01,
    0x50,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x40,0x01,0x22,0x04,0x13,0x42,0x11,0x23,0x04,0x01,0x50,0x01,0x23,0x04,
    0x01,0x50,0x01,0x23,0x04,0x01,0x20,0x11,0x22,0x14,0x63,0x11,0x23,0x04,0x31,0x20,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,
    0x01,0x10,0x01,0x32,0x24,0x63,0x11,0x23,0x04,0x11,0x12,0x31,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x01,0x00,0x01,0x32,0x24,
    0x21,0x43,0x11,0x23,0x04,0x11,0x13,0x22,0x01,0x23,0x04,0x01,0x50,0x01,0x23,0x04,0x11,0x32,0x24,0x01,0x20,0x61,0x23,0x04,
    0x11,0x33,0x01,0x12,0x13,0x04,0x01,0x50,0x01,0x23,0x04,0x11,0x12,0x34,0x01,0x80,0x11,0x23,0x04,0x11,0x13,0x11,0x32,0x14,
    0x01,0x50,0x01,0x23,0x04,0x11,0x02,0x34,0x01,0xa0,0x01,0x23,0x04,0x41,0x32,0x24,0x01,0x50,0x01,0x23,0x04,0x11,0x34,0x01,
    0xb0,0x01,0x23,0x04,0x01,0x10,0x01,0x32,0x24,0x11,0x50,0x01,0x23,0x14,0x41,0xc0,0x01,0x23,0x04,0x01,0x00,0x01,0x32,0x24,
    0x01,0x70,0x01,0x23,0x32,0x31,0xb0,0x01,0x23,0x04,0x11,0x22,0x34,0x01,0x80,0x01,0x53,0x42,0x41,0x60,0x01,0x23,0x04,0x11,
    0x12,0x34,0x01,0x90,0x01,0xa3,0x42,0x41,0x10,0x01,0x23,0x04,0x11,0x02,0x34,0x01,0xa0,0x11,0xe3,0x42,0x21,0x23,0x04,0x01,
    0x02,0x24,0x11,0xd0,0x41,0xe3,0x12,0x33,0x44,0x01,0xf0,0x40,0x41,0xf3,0x34,0x01,0xf0,0xa0,0x41,0xa3,0x24,0x01,0xf0,0xf0,
    0x00,0x41,0x53,0x04,0x11,0xf0,0xf0,0x60,0x41,0x03,0x01,0xf0,0xf0,0xd0,0x01,0xf0,0xf0,0xf0,0xf0,0x00
};
/* side, offset and length of each size in yscr__icon_rle */
static const uint16_t yscr__icon_size[3][3] = { { 16, 0, 147 }, { 32, 147, 497 }, { 48, 644, 648 } };

/* Size k of the icon (0: 16, 1: 32, 2: 48 pixels) as RGBA rows of pitch
 * bytes. Returns 1 when the runs fill the square exactly. */
static int yscr__icon_decode(int k, uint8_t* px, int pitch) {
    int side = yscr__icon_size[k][0], i, n = 0;
    const uint8_t* r = yscr__icon_rle + yscr__icon_size[k][1];
    for (i = 0; i < yscr__icon_size[k][2]; i++) {
        int run = (r[i] >> 4) + 1, j;
        const uint8_t* c = yscr__icon_pal[r[i] & 15u];
        if ((r[i] & 15u) >= sizeof yscr__icon_pal / sizeof yscr__icon_pal[0] || n + run > side * side) return 0;
        for (j = 0; j < run; j++, n++) memcpy(px + (n / side) * pitch + (n % side) * 4, c, 4);
    }
    return n == side * side;
}

YSCR_API const char* yscr_version(void) { return YSCR_VERSION_STRING; }

YSCR_API const char* yscr_strerror(int code) {
    switch (code) {
    case YSCR_OK:                  return "ok";
    case YSCR_QUIT:                return "quit";
    case YSCR_ERR_ARG:             return "bad argument";
    case YSCR_ERR_CLOSED:          return "screen not open";
    case YSCR_ERR_TIMEOUT:         return "the swap path freed no slot in time";
    case YSCR_ERR_LOST:            return "device or window lost";
    case YSCR_ERR_ORDER:           return "begin and flip out of turn";
    case YSCR_ERR_NOT_IMPLEMENTED: return "not implemented";
    case YSCR_ERR_REFUSED:         return "refused";
    default:                         return code > 0 ? "ok" : "unknown error";
    }
}

/* --- modes ----------------------------------------------------------------- */

YSCR_API int yscr_mode_multiple_in(const yscr_mode* modes, int n,
                                       int32_t num, int32_t den, int32_t w, int32_t h,
                                       double tol_ppm, yscr_mode* out, double* err_ppm) {
    int i, best = -1, nearest = -1, best_k = 0;
    double rate, best_f = 0.0, nearest_err = 1e300;
    if (!modes || n < 0 || num <= 0 || den <= 0 || tol_ppm < 0) return YSCR_ERR_ARG;
    if (tol_ppm == 0) tol_ppm = 200.0;
    rate = (double)num / (double)den;
    for (i = 0; i < n; i++) {
        const yscr_mode* m = &modes[i];
        double f, k, e;
        if (m->refresh_num <= 0 || m->refresh_den <= 0) continue;
        if ((w && m->w != w) || (h && m->h != h)) continue;
        f = (double)m->refresh_num / (double)m->refresh_den;
        k = floor(f / rate + 0.5);
        if (k < 1) k = 1;
        e = (f / (k * rate) - 1.0) * 1e6;
        if (fabs(e) < nearest_err) { nearest_err = fabs(e); nearest = i; }
        if (fabs(e) <= tol_ppm && f > best_f) { best_f = f; best = i; best_k = (int)k; }
    }
    if (best >= 0) {
        double f = (double)modes[best].refresh_num / (double)modes[best].refresh_den;
        if (out) *out = modes[best];
        if (err_ppm) *err_ppm = (f / (best_k * rate) - 1.0) * 1e6;
        return best_k;
    }
    if (nearest >= 0) {
        double f = (double)modes[nearest].refresh_num / (double)modes[nearest].refresh_den;
        double k = floor(f / rate + 0.5);
        if (k < 1) k = 1;
        if (out) *out = modes[nearest];
        if (err_ppm) *err_ppm = (f / (k * rate) - 1.0) * 1e6;
    }
    return YSCR_ERR_REFUSED;
}

/* The most displays yscr_find_display() matches among; more is refused,
 * not cut, so a duplicate past the cut cannot hide. */
#define YSCR__FIND_MAX 64

/* NAMING A DISPLAY: the fields given, all of them, and one display. A
 * near match (the name at other bounds) is refused, not taken: a profile
 * whose monitor moved is the operator's to correct, and the message lists
 * what is there. */
YSCR_API int yscr_find_display_in(const yscr_display_info* list, int n, const char* name, const int32_t* bounds,
                                  yscr_display_info* out, char* err, size_t err_cap) {
    int i, hits = 0, hit = -1;
    size_t at = 0;
    char want[128];
    int by_name = name && name[0];
    if (err && err_cap) err[0] = 0;
    if (out) memset(out, 0, sizeof *out);
    if ((!by_name && !bounds) || n < 0 || (n > 0 && !list)) {
        if (err && err_cap) snprintf(err, err_cap, "ysp_screen: a display is named by its name, its bounds or both");
        return YSCR_ERR_ARG;
    }
    for (i = 0; i < n; i++) {
        const yscr_display_info* d = &list[i];
        if (by_name && strcmp(d->name, name) != 0) continue;
        if (bounds && (d->x != bounds[0] || d->y != bounds[1] || d->w != bounds[2] || d->h != bounds[3])) continue;
        if (hit < 0) hit = i;
        hits++;
    }
    if (hits == 1) {
        if (out) *out = list[hit];
        return YSCR_OK;
    }
    if (!err || !err_cap) return YSCR_ERR_ARG;
    if (bounds)
        snprintf(want, sizeof want, "%s%.*s%sat %d,%d %dx%d", by_name ? "named '" : "", by_name ? 60 : 0,
                 by_name ? name : "", by_name ? "' " : "", (int)bounds[0], (int)bounds[1], (int)bounds[2], (int)bounds[3]);
    else
        snprintf(want, sizeof want, "named '%.60s'", name);
    at = (size_t)snprintf(err, err_cap, "ysp_screen: %s display is %s%s; the displays:", hits ? "more than one" : "no",
                          want, hits ? " (give bounds too, or name and bounds)" : "");
    for (i = 0; i < n && at < err_cap; i++)
        at += (size_t)snprintf(err + at, err_cap - at, " '%s' at %d,%d %dx%d%s%s%s;", list[i].name, (int)list[i].x,
                               (int)list[i].y, (int)list[i].w, (int)list[i].h, list[i].primary ? " (primary)" : "",
                               list[i].x_display[0] ? " on " : "", list[i].x_display);
    if (n == 0 && at < err_cap) snprintf(err + at, err_cap - at, " none");
    yscr__utf8_end(err);
    return YSCR_ERR_ARG;
}

/* DISPLAY IDS (v0.24.0). SDL numbers the displays anew at each start of
 * its video, and yscr_displays() without a screen starts and stops it for
 * the call. Before v0.24.0 each list gave new ids, and the header kept
 * the last 16 it gave: on 2 displays an id from a list 8 lists back named
 * nothing. Now the header gives one id per display, the id SDL gave it
 * the first time it was listed, so the memory is one entry per display
 * (name, bounds and which of several with both), not one per list. SDL
 * never gives an id out twice in a process (SDL_GetNextObjectID), so an
 * id given once cannot name another display by accident, and SDL's id of
 * the moment (raw) names one display for as long as its video runs.
 * Only a list (yscr__known_ids) ties an entry to a display. A resolve
 * reads the entries and writes none, and takes only SDL's id or an exact
 * match: a guess named the wrong display or relabeled one (reviews of
 * d3a99882, 803ad466 and 8701e9aa), so anything else is refused.
 * The entries have no lock: SDL video calls run on one thread (WINDOW
 * THREAD), and the API asks the same of a caller of yscr_displays(),
 * yscr_find_display(), yscr_modes(), yscr_open() and yscr_close()
 * (DISPLAY IDS).
 * Pure (cur[] comes from SDL), so the core test checks it without SDL. */
#define YSCR__KNOWN_MAX 32
typedef struct { uint32_t id; char name[64]; int32_t x, y, w, h; } yscr__dkey;
/* k.id: the id given; k's name and bounds, nth (its place among displays
 * with both) and raw (SDL's id): the display at the last list that had it,
 * so that the next start of SDL's video finds it where it was last seen;
 * held: screens open on it. While any screen is open, no list moves any
 * entry: a mode switch is the screen's and ends at close, and the OS may
 * move the other displays for it (Windows, macOS). */
typedef struct { yscr__dkey k; uint32_t nth, seen, raw, held; } yscr__known_display;
static yscr__known_display yscr__known[YSCR__KNOWN_MAX];
static uint32_t yscr__known_calls;
#define YSCR__DID_UNKNOWN 1   /* not current, and not an id this header gave */
#define YSCR__DID_GONE    2   /* given, and no one current display is it now */

static int yscr__dkey_same(const yscr__dkey* a, const yscr__dkey* b) {
    return a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h && !strcmp(a->name, b->name);
}

/* The ids to give for cur[0..n), SDL's list now (SDL's ids, its order),
 * in out[]. Two displays with one name and one set of bounds (one model on
 * two X screens) are told apart only by their place among such in SDL's
 * list: with one of them left, it gets the first one's id. */
static void yscr__known_ids(yscr__dkey* cur, int n, uint32_t* out) {
    uint32_t call = ++yscr__known_calls, nth[YSCR__FIND_MAX];
    yscr__known_display* got[YSCR__FIND_MAX];
    int i, j, k, frozen = 0;
    if (n > YSCR__FIND_MAX) n = YSCR__FIND_MAX;
    for (k = 0; k < YSCR__KNOWN_MAX; k++) if (yscr__known[k].held) frozen = 1;   /* a screen is open */
    /* SDL's id first: it names one display while the video runs, so a
     * display whose bounds changed since (a mode switch at open) keeps its
     * id. Only a list writes raw, one entry per SDL id. */
    for (i = 0; i < n; i++) {
        nth[i] = 0;
        for (j = 0; j < i; j++) nth[i] += (uint32_t)yscr__dkey_same(&cur[j], &cur[i]);
        out[i] = 0;
        got[i] = NULL;
        for (k = 0; k < YSCR__KNOWN_MAX && !got[i]; k++)
            if (yscr__known[k].k.id && yscr__known[k].raw == cur[i].id && yscr__known[k].seen != call)
                got[i] = &yscr__known[k];
        if (got[i]) {
            got[i]->seen = call;
            out[i] = got[i]->k.id;
            if (!frozen) { got[i]->k = cur[i]; got[i]->k.id = out[i]; got[i]->nth = nth[i]; }
        }
    }
    /* then name and bounds, before any new entry, so that a new one cannot
     * push out an entry that a later display in this list is about to use */
    for (i = 0; i < n; i++) {
        yscr__known_display* e = NULL;
        if (out[i]) continue;
        /* the one seen last: a display that came back to where it was
         * before it got another id is the later one (two entries, one key) */
        for (k = 0; k < YSCR__KNOWN_MAX; k++) {
            yscr__known_display* f = &yscr__known[k];
            if (f->k.id && f->seen != call && f->nth == nth[i] && yscr__dkey_same(&f->k, &cur[i]) &&
                (!e || f->seen > e->seen))
                e = f;
        }
        if (e) {
            e->seen = call;
            e->raw = cur[i].id;
            out[i] = e->k.id;
            got[i] = e;
        }
    }
    for (i = 0; i < n; i++) {
        yscr__known_display* e = NULL;
        if (out[i]) continue;
        for (k = 0; k < YSCR__KNOWN_MAX && !e; k++) if (!yscr__known[k].k.id) e = &yscr__known[k];
        if (!e)   /* full: the one listed longest ago, never one in this list or under a screen */
            for (k = 0; k < YSCR__KNOWN_MAX; k++)
                if (yscr__known[k].seen != call && !yscr__known[k].held && (!e || yscr__known[k].seen < e->seen))
                    e = &yscr__known[k];
        if (!e) { out[i] = cur[i].id; continue; }   /* more displays now than entries */
        e->k = cur[i];
        e->nth = nth[i];
        e->seen = call;
        e->raw = cur[i].id;
        e->held = 0;
        out[i] = cur[i].id;
        got[i] = e;
    }
}

/* The entry other than e that has cur[c]: a list in this start of SDL's
 * video gave it that entry's id (raw), or that entry has its name, bounds
 * and place and a list would pick it over e (seen later, or as late and
 * earlier in the table: yscr__known_ids). So of two entries at one key,
 * the id a list gives resolves and the other is refused, in every start;
 * c28e392c refused both for good (review of c28e392c). NULL: none. */
static const yscr__known_display* yscr__known_claimer(const yscr__known_display* e, const yscr__dkey* cur, int c) {
    int k, j;
    uint32_t nth = 0;
    for (j = 0; j < c; j++) nth += (uint32_t)yscr__dkey_same(&cur[j], &cur[c]);
    for (k = 0; k < YSCR__KNOWN_MAX; k++) {
        const yscr__known_display* f = &yscr__known[k];
        if (f == e || !f->k.id) continue;
        if (f->raw == cur[c].id) return f;
        if (f->nth == nth && yscr__dkey_same(&f->k, &cur[c]) && (f->seen > e->seen || (f->seen == e->seen && f < e)))
            return f;
    }
    return NULL;
}

/* The display in cur[] (SDL's list now) that id names, as SDL's id; else
 * id itself, which SDL refuses, and *why. Writes no entry. An id names
 * only: a current display with that SDL id; the display a list in this
 * start of SDL's video gave it to (raw); the display with the name, the
 * bounds and the place among such of its entry, when no other entry has
 * it. Nothing else: no name alone, no bounds alone (exact or refuse; the
 * user's choice after the review of 8701e9aa). A display moved, resized,
 * renamed or replaced between starts is refused; yscr_find_display()
 * finds it by name. */
static uint32_t yscr__known_resolve(uint32_t id, const yscr__dkey* cur, int n, int* why) {
    const yscr__known_display* e = NULL;
    uint32_t n_full = 0;
    int i, k, at_full = -1;
    *why = 0;
    for (i = 0; i < n; i++) if (cur[i].id == id) return id;
    for (k = 0; k < YSCR__KNOWN_MAX && !e; k++) if (yscr__known[k].k.id == id) e = &yscr__known[k];
    if (!e) { *why = YSCR__DID_UNKNOWN; return id; }
    for (i = 0; i < n; i++) if (cur[i].id == e->raw) return e->raw;
    for (i = 0; i < n; i++)
        if (yscr__dkey_same(&cur[i], &e->k) && n_full++ == e->nth) at_full = i;
    if (at_full >= 0 && !yscr__known_claimer(e, cur, at_full)) return cur[at_full].id;
    *why = YSCR__DID_GONE;
    return id;
}

/* A screen opens on the display a list just gave SDL's id raw (open()):
 * its bounds stay those before the open until yscr__known_release(the id
 * returned). 0: past the table. */
static uint32_t yscr__known_hold(uint32_t raw) {
    int k;
    for (k = 0; k < YSCR__KNOWN_MAX; k++)
        if (yscr__known[k].k.id && yscr__known[k].raw == raw && yscr__known[k].seen == yscr__known_calls) {
            yscr__known[k].held++;
            return yscr__known[k].k.id;
        }
    return 0;
}
static void yscr__known_release(uint32_t id) {
    int k;
    for (k = 0; id && k < YSCR__KNOWN_MAX; k++)
        if (yscr__known[k].k.id == id && yscr__known[k].held) {
            yscr__known[k].held--;
            return;
        }
}

/* open()'s message for an id that names no display now (why from above;
 * cur[] as there). It says what to do first, as the buffer may cut the
 * list of displays after it. It never says "gone" while a display of the
 * name is there. */
static void yscr__known_why(uint32_t id, int why, const yscr__dkey* cur, int n, char* err, size_t cap) {
    const yscr__known_display* e = NULL;
    const yscr__known_display* f = NULL;
    int i, k, n_name = 0;
    size_t at;
    for (k = 0; k < YSCR__KNOWN_MAX && !e; k++) if (yscr__known[k].k.id == id) e = &yscr__known[k];
    if (!err || !cap) return;
    if (why != YSCR__DID_GONE || !e) {
        yscr__set_error(err, cap, "ysp_screen: display %u is no display now, and no list in this process gave it "
                        "(or one did before %d other displays): list the displays again (yscr_displays)",
                        (unsigned)id, YSCR__KNOWN_MAX);
        return;
    }
    for (i = 0; i < n; i++)
        if (!strcmp(cur[i].name, e->k.name)) {
            n_name++;
            if (!f && yscr__dkey_same(&cur[i], &e->k)) f = yscr__known_claimer(e, cur, i);
        }
    if (f)
        yscr__set_error(err, cap, "ysp_screen: display %u ('%s' at %d,%d %dx%d) has id %u now: list the displays "
                        "again (yscr_displays)", (unsigned)id, e->k.name, (int)e->k.x, (int)e->k.y, (int)e->k.w,
                        (int)e->k.h, (unsigned)f->k.id);
    else if (n_name)
        yscr__set_error(err, cap, "ysp_screen: display %u was '%s' at %d,%d %dx%d; displays of that name now: %d, "
                        "none with those bounds and order: find it by %s (yscr_find_display) or list again "
                        "(yscr_displays). Now:", (unsigned)id, e->k.name, (int)e->k.x, (int)e->k.y, (int)e->k.w,
                        (int)e->k.h, n_name, e->k.name[0] ? "name" : "its new bounds");
    else
        yscr__set_error(err, cap, "ysp_screen: display %u was '%s' at %d,%d %dx%d; no display has that name now: "
                        "find one by name (yscr_find_display) or list again (yscr_displays). Now:", (unsigned)id,
                        e->k.name, (int)e->k.x, (int)e->k.y, (int)e->k.w, (int)e->k.h);
    if (f) return;
    at = strlen(err);
    for (i = 0; i < n && at + 1 < cap; i++) {
        /* the precision bounds the name for gcc's -Wformat-truncation
         * (MinGW gcc failed -Werror on this line at -O2 without it) */
        int w = snprintf(err + at, cap - at, " '%.*s' at %d,%d %dx%d;", (int)(sizeof cur[i].name - 1), cur[i].name,
                         (int)cur[i].x, (int)cur[i].y, (int)cur[i].w, (int)cur[i].h);
        if (w < 0) break;
        at += (size_t)w;
    }
    if (n == 0 && at + 1 < cap) snprintf(err + at, cap - at, " none");
    yscr__utf8_end(err);
}

#if !defined(YSCR_NO_SDL)

static int64_t yscr__period_of(int32_t num, int32_t den) {
    if (num <= 0 || den <= 0) return 0;
    return ((int64_t)den * 1000000000 + num / 2) / num;
}

static void yscr__mode_from_sdl(const SDL_DisplayMode* m, yscr_mode* out) {
    memset(out, 0, sizeof *out);
    out->w = m->w;
    out->h = m->h;
    out->refresh_num = m->refresh_rate_numerator;
    out->refresh_den = m->refresh_rate_denominator;
    if (out->refresh_num <= 0 && m->refresh_rate > 0) {
        out->refresh_num = (int32_t)(m->refresh_rate * 1000.0f + 0.5f);
        out->refresh_den = 1000;
    }
    out->period_ns = yscr__period_of(out->refresh_num, out->refresh_den);
    out->format = (uint32_t)m->format;
    out->density = m->pixel_density;
}

/* SDL's video subsystem is reference counted, so a call that needs it holds
 * it only for its own duration. */
static bool yscr__video_up(void) { return SDL_InitSubSystem(SDL_INIT_VIDEO); }
static void yscr__video_down(void) { SDL_QuitSubSystem(SDL_INIT_VIDEO); }
static void yscr__pad_open(yscr_screen* s, SDL_JoystickID id);
static void yscr__pad_close(yscr_screen* s, SDL_JoystickID id, bool all);
static void yscr__devices_at_open(yscr_screen* s);
static void yscr__device_event(yscr_screen* s, const SDL_Event* ev);

/* Test seams: after open() lists the display it opens on (SDL's id id),
 * where a mode switch would start; and on each display's name and bounds
 * as read from SDL, so a test can show a switch to the table. */
#if !defined(YSCR__TEST_DISPLAY_LISTED)
#define YSCR__TEST_DISPLAY_LISTED(id) ((void)0)
#endif
#if !defined(YSCR__TEST_DKEY)
#define YSCR__TEST_DKEY(k) ((void)0)
#endif

/* DISPLAY IDS (above) on SDL's list now. SDL video calls run on one
 * thread (WINDOW THREAD), so the entries need no lock. */
/* SDL names a display its driver gave no name by its id (the dummy
 * driver's), a name that changes at each start: "", as no name. */
static void yscr__display_name(SDL_DisplayID id, char* out, size_t cap) {
    char own[16];
    yscr__copy(out, cap, SDL_GetDisplayName(id));
    snprintf(own, sizeof own, "%u", (unsigned)id);
    if (!strcmp(out, own)) out[0] = 0;
}
static void yscr__dkey_of(SDL_DisplayID id, yscr__dkey* k) {
    SDL_Rect r;
    memset(k, 0, sizeof *k);
    k->id = (uint32_t)id;
    yscr__display_name(id, k->name, sizeof k->name);
    if (SDL_GetDisplayBounds(id, &r)) { k->x = r.x; k->y = r.y; k->w = r.w; k->h = r.h; }
    YSCR__TEST_DKEY(k);
}
static int yscr__dkeys_now(const SDL_DisplayID* ids, int n, yscr__dkey* cur) {
    int i;
    if (n > YSCR__FIND_MAX) n = YSCR__FIND_MAX;
    for (i = 0; i < n; i++) yscr__dkey_of(ids[i], &cur[i]);
    return n;
}
/* The id to give for a display SDL lists now (open()'s display). */
static uint32_t yscr__display_given(SDL_DisplayID raw) {
    yscr__dkey cur[YSCR__FIND_MAX];
    uint32_t out[YSCR__FIND_MAX];
    int i, n = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&n);
    uint32_t given = (uint32_t)raw;
    n = ids ? yscr__dkeys_now(ids, n, cur) : 0;
    yscr__known_ids(cur, n, out);
    for (i = 0; i < n; i++) if (cur[i].id == (uint32_t)raw) given = out[i];
    SDL_free(ids);
    return given;
}
/* open()'s message for display, which yscr__display_id() refused with why. */
static void yscr__display_why(uint32_t display, int why, char* err, size_t cap) {
    yscr__dkey cur[YSCR__FIND_MAX];
    int n = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&n);
    n = ids ? yscr__dkeys_now(ids, n, cur) : 0;
    yscr__known_why(display, why, cur, n, err, cap);
    SDL_free(ids);
}
/* SDL's id now for an id from yscr_displays(), a current one or 0; else
 * the id as given, which SDL refuses, and *why (YSCR__DID_*). */
static SDL_DisplayID yscr__display_id(uint32_t display, int* why) {
    yscr__dkey cur[YSCR__FIND_MAX];
    SDL_DisplayID* ids;
    uint32_t out;
    int i, n = 0, w = 0;
    if (why) *why = 0;
    if (!display) return SDL_GetPrimaryDisplay();
    ids = SDL_GetDisplays(&n);
    for (i = 0; ids && i < n; i++) if (ids[i] == (SDL_DisplayID)display) { SDL_free(ids); return (SDL_DisplayID)display; }
    n = ids ? yscr__dkeys_now(ids, n, cur) : 0;
    out = yscr__known_resolve(display, cur, n, &w);
    SDL_free(ids);
    if (why) *why = w;
    return (SDL_DisplayID)out;
}

/* yscr_displays(), yscr_modes() and the desktop size for
 * yscr_mode_multiple(): SDL video calls, so on the window thread while it
 * runs (WINDOW THREAD); else here, with SDL's video up for the call. */
typedef struct { int what; yscr_display_info* d; yscr_mode* m; int cap; uint32_t display; int32_t w, h; int rc; } yscr__dmcall;
static int yscr__displays_here(yscr_display_info* out, int cap);
static int yscr__modes_here(uint32_t display, yscr_mode* out, int cap);
static void yscr__dm_cb(void* p) {
    yscr__dmcall* a = (yscr__dmcall*)p;
    if (a->what == 0) a->rc = yscr__displays_here(a->d, a->cap);
    else if (a->what == 1) a->rc = yscr__modes_here(a->display, a->m, a->cap);
    else if (!yscr__video_up()) a->rc = YSCR_ERR_LOST;
    else {
        const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(yscr__display_id(a->display, NULL));
        if (dm) { a->w = dm->w; a->h = dm->h; }
        yscr__video_down();
        a->rc = YSCR_OK;
    }
}
static int yscr__dm(yscr__dmcall* a) {
    int rc = yscr__wt_call(yscr__dm_cb, a);
    return rc < 0 ? rc : a->rc;
}

YSCR_API int yscr_displays(yscr_display_info* out, int cap) {
    yscr__dmcall a;
    if (cap < 0 || (cap > 0 && !out)) return YSCR_ERR_ARG;
    memset(&a, 0, sizeof a);
    a.what = 0; a.d = out; a.cap = cap;
    return yscr__dm(&a);
}

YSCR_API int yscr_modes(uint32_t display, yscr_mode* out, int cap) {
    yscr__dmcall a;
    if (cap < 0 || (cap > 0 && !out)) return YSCR_ERR_ARG;
    memset(&a, 0, sizeof a);
    a.what = 1; a.m = out; a.cap = cap; a.display = display;
    return yscr__dm(&a);
}

/* One display's entry, as yscr_displays() gives it; zeroes for id 0. */
static void yscr__display_info_of(SDL_DisplayID id, yscr_display_info* d) {
    SDL_Rect r;
    const SDL_DisplayMode* dm = id ? SDL_GetDesktopDisplayMode(id) : NULL;
    memset(d, 0, sizeof *d);
    if (!id) return;
    d->id = (uint32_t)id;
    yscr__display_name(id, d->name, sizeof d->name);
    if (SDL_GetDisplayBounds(id, &r)) { d->x = r.x; d->y = r.y; d->w = r.w; d->h = r.h; }
    if (dm) yscr__mode_from_sdl(dm, &d->desktop);
    d->primary = id == SDL_GetPrimaryDisplay();
}

#if defined(YSCR__GLX)
static void yscr__x_display_of(const char* dstr, int screen, char* out, size_t cap);
static int yscr__xo_screens(const yscr_display_info* list, int n, int* screen, int* def);
#endif

static int yscr__displays_here(yscr_display_info* out, int cap) {
    int i, n = 0, nk, count = 0;
    SDL_DisplayID* ids;
    yscr__dkey cur[YSCR__FIND_MAX];
    uint32_t given[YSCR__FIND_MAX];
    if (!yscr__video_up()) return YSCR_ERR_LOST;
    ids = SDL_GetDisplays(&n);
    nk = ids ? yscr__dkeys_now(ids, n, cur) : 0;
    yscr__known_ids(cur, nk, given);
    for (i = 0; ids && i < n; i++) {
        if (count < cap) {
            yscr__display_info_of(ids[i], &out[count]);
            if (i < nk) out[count].id = given[i];   /* past 64, SDL's id, current until its video stops */
        }
        count++;
    }
    SDL_free(ids);
    yscr__video_down();
#if defined(YSCR__GLX)
    if (count <= cap && count <= YSCR__FIND_MAX) {   /* each display's X screen, where the walk is SDL's list */
        int screen[YSCR__FIND_MAX], def = 0;
        if (yscr__xo_screens(out, count, screen, &def))
            for (i = 0; i < count; i++) yscr__x_display_of(NULL, screen[i], out[i].x_display, sizeof out[i].x_display);
    }
#endif
    return count;
}

static int yscr__modes_here(uint32_t display, yscr_mode* out, int cap) {
    int i, n = 0;
    SDL_DisplayMode** modes;
    if (!yscr__video_up()) return YSCR_ERR_LOST;
    modes = SDL_GetFullscreenDisplayModes(yscr__display_id(display, NULL), &n);
    if (!modes) { yscr__video_down(); return YSCR_ERR_ARG; }
    for (i = 0; i < n && i < cap; i++) yscr__mode_from_sdl(modes[i], &out[i]);
    SDL_free(modes);
    yscr__video_down();
    return n;
}

YSCR_API int yscr_mode_multiple(uint32_t display, int32_t num, int32_t den,
                                    int32_t w, int32_t h, double tol_ppm,
                                    yscr_mode* out, double* err_ppm) {
    yscr_mode list[256];
    int n = yscr_modes(display, list, 256), rc;
    if (n < 0) return n;
    if (n > 256) n = 256;
    if (w == 0 && h == 0) {
        yscr__dmcall a;
        memset(&a, 0, sizeof a);
        a.what = 2; a.display = display;
        if ((rc = yscr__dm(&a)) < 0) return rc;
        w = a.w; h = a.h;
    }
    rc = yscr_mode_multiple_in(list, n, num, den, w, h, tol_ppm, out, err_ppm);
    return rc;
}

YSCR_API int yscr_find_display(const char* name, const int32_t* bounds, yscr_display_info* out,
                               char* err, size_t err_cap) {
    yscr_display_info list[YSCR__FIND_MAX];
    int n = yscr_displays(list, YSCR__FIND_MAX), rc;
    if (n < 0 || n > YSCR__FIND_MAX) {
        if (out) memset(out, 0, sizeof *out);
        if (err && err_cap) {
            if (n < 0) snprintf(err, err_cap, "ysp_screen: the displays could not be listed (%s)", yscr_strerror(n));
            else snprintf(err, err_cap, "ysp_screen: %d displays, more than the %d a name is matched among", n, YSCR__FIND_MAX);
        }
        return n < 0 ? n : YSCR_ERR_ARG;
    }
    rc = yscr_find_display_in(list, n, name, bounds, out, err, err_cap);
#if defined(YSCR__GLX)
    if (rc == YSCR_ERR_ARG && (bounds || (name && name[0]))) {
        /* Several matches: each X screen's displays start at 0,0, and two
         * monitors of one model have one name, so name and bounds can
         * match one display on each screen. This process opens only
         * $DISPLAY's screen (MULTIPLE DISPLAYS), so the matches there are
         * the ones it can mean. */
        int screen[YSCR__FIND_MAX], def = 0, i, k = 0;
        if (yscr__xo_screens(list, n, screen, &def)) {
            yscr_display_info here[YSCR__FIND_MAX];
            char err2[8];
            for (i = 0; i < n; i++) if (screen[i] == def) here[k++] = list[i];
            if (k < n && yscr_find_display_in(here, k, name, bounds, out, err2, sizeof err2) == YSCR_OK) {
                if (err && err_cap) err[0] = 0;
                return YSCR_OK;
            }
        }
        if (out) memset(out, 0, sizeof *out);
    }
#endif
    return rc;
}

#else /* YSCR_NO_SDL */

YSCR_API int yscr_displays(yscr_display_info* out, int cap) {
    (void)out; (void)cap; return YSCR_ERR_NOT_IMPLEMENTED;
}
YSCR_API int yscr_find_display(const char* name, const int32_t* bounds, yscr_display_info* out,
                               char* err, size_t err_cap) {
    (void)name; (void)bounds;
    if (out) memset(out, 0, sizeof *out);
    if (err && err_cap) snprintf(err, err_cap, "ysp_screen: built without SDL: no displays");
    return YSCR_ERR_NOT_IMPLEMENTED;
}
YSCR_API int yscr_modes(uint32_t display, yscr_mode* out, int cap) {
    (void)display; (void)out; (void)cap; return YSCR_ERR_NOT_IMPLEMENTED;
}
YSCR_API int yscr_mode_multiple(uint32_t display, int32_t num, int32_t den,
                                    int32_t w, int32_t h, double tol_ppm,
                                    yscr_mode* out, double* err_ppm) {
    (void)display; (void)num; (void)den; (void)w; (void)h; (void)tol_ppm;
    (void)out; (void)err_ppm;
    return YSCR_ERR_NOT_IMPLEMENTED;
}

#endif /* YSCR_NO_SDL */

/* --- SIM presenter --------------------------------------------------------- */

typedef struct yscr__sim {
    int64_t       t0, period;
    uint64_t      pend_id;
    int64_t       pend_count;
    int           has_pend;
    yscr_vblank done;
    int           has_done;
} yscr__sim;

typedef char yscr__sim_fits[sizeof(yscr__sim) <= sizeof(((yscr_screen*)0)->backend_mem) ? 1 : -1];

static int64_t yscr__sim_count(const yscr__sim* m, int64_t t) {
    int64_t d = t - m->t0;
    return d >= 0 ? d / m->period : -((-d + m->period - 1) / m->period);
}

static int yscr__sim_open(void* ctx, const yscr_presenter_open* in, yscr_caps* caps,
                            char* err, size_t err_cap) {
    yscr__sim* m = (yscr__sim*)ctx;
    (void)err; (void)err_cap;
    memset(m, 0, sizeof *m);
    m->period = in->sim_period_ns > 0 ? in->sim_period_ns : 16666667;
    m->t0 = yscr__now();
    caps->kind = YSCR_FIXED_GRID;
    caps->period_ns = m->period;
    caps->native_target = true;
    caps->hw_onset = true;
    caps->max_in_flight = 1;
    caps->mode.refresh_num = 1000000000;
    caps->mode.refresh_den = (int32_t)(m->period > 0x7fffffff ? 0x7fffffff : m->period);
    caps->mode.period_ns = m->period;
    return YSCR_OK;
}

static void yscr__sim_close(void* ctx) { (void)ctx; }

static int yscr__sim_acquire(void* ctx, int64_t deadline_ns, yscr_vblank* newest) {
    yscr__sim* m = (yscr__sim*)ctx;
    int64_t c;
    (void)deadline_ns;
    if (m->has_pend) {
        int64_t t = m->t0 + m->pend_count * m->period;
        if (t > yscr__now()) YSCR__SLEEP_UNTIL((int64_t)t, YRT_DEFAULT_SPIN_NS);
        m->done.present_id = m->pend_id;
        m->done.t_ns = t;
        m->done.count = m->pend_count;
        m->done.path = YSCR_PATH_SIMULATED;
        m->done.flags = 0;
        m->has_done = 1;
        m->has_pend = 0;
    }
    c = yscr__sim_count(m, yscr__now());
    newest->present_id = 0;
    newest->count = c;
    newest->t_ns = m->t0 + c * m->period;
    newest->path = YSCR_PATH_SIMULATED;
    newest->flags = 0;
    return YSCR_OK;
}

static int yscr__sim_present(void* ctx, const yscr_present_req* req) {
    yscr__sim* m = (yscr__sim*)ctx;
    int64_t next = yscr__sim_count(m, yscr__now()) + 1;
    m->pend_id = req->present_id;
    m->pend_count = req->target_count > next ? req->target_count : next;
    m->has_pend = 1;
    return YSCR_OK;
}

static int yscr__sim_completions(void* ctx, yscr_vblank* out, int cap) {
    yscr__sim* m = (yscr__sim*)ctx;
    if (!m->has_done || cap < 1) return 0;
    out[0] = m->done;
    m->has_done = 0;
    return 1;
}

static int yscr__sim_describe(void* ctx, char* buf, size_t cap) {
    yscr__sim* m = (yscr__sim*)ctx;
    return snprintf(buf, cap, "sim_period=%lldns", (long long)m->period);
}

static const yscr_presenter yscr__sim_presenter = {
    YSCR_PRESENTER_VERSION, "sim", false, false, false,
    yscr__sim_open, yscr__sim_close, yscr__sim_acquire, yscr__sim_present,
    yscr__sim_completions, NULL, NULL, yscr__sim_describe, NULL
};

/* --- web presenter (Emscripten: WebGL2, requestAnimationFrame) ------------ */

/* The state and the two rules below compile everywhere, so the core test
 * checks them without a browser; the presenter itself is Emscripten's. */

/* Settling on the frame callbacks (BACKENDS, WEB): the last 20 intervals
 * between callback times, none over 1.5 times their median (a skipped
 * callback), SD at most 0.5 ms; at least 0.25 s, at most 2 s. Never a
 * failure: a browser gives no control to wait for. */
#define YSCR__WEB_N        20
#define YSCR__WEB_SD_NS    500000.0
#define YSCR__WEB_MIN_NS   250000000LL
#define YSCR__WEB_MAX_NS   2000000000LL
#define YSCR__WEB_WAIT_MS  250   /* a callback wait; a hidden page has none */

typedef struct yscr__web {
    int32_t     ctx;              /* EMSCRIPTEN_WEBGL_CONTEXT_HANDLE         */
    int32_t     fresh;            /* in a frame callback, nothing presented  */
    int32_t     has_pend, has_done, desync, coi, settled;
    int32_t     n_iv, settle_frames;
    uint64_t    pend_id;
    int64_t     off_ns;           /* ysp_rt ns minus performance.now() in ns */
    int64_t     corr_ns;          /* that correlation's width                */
    int64_t     period;           /* measured, ns                            */
    int64_t     t_last, c_last;   /* the newest frame callback               */
    int64_t     settle_ns, sd_ns, t_open;
    int64_t     hidden_ns;
    int64_t     pend_t;           /* when the pending present was made      */
    uint32_t    callbacks, hidden_waits, skipped, late;
    uint32_t    dom_found, dom_tried; /* input stamped with the DOM's time   */
    int64_t     iv[YSCR__WEB_N];
    yscr_vblank done;
    char        canvas[64];
} yscr__web;

typedef char yscr__web_fits[sizeof(yscr__web) <= sizeof(((yscr_screen*)0)->backend_mem) ? 1 : -1];

/* The vblank a present shows on: the first after both the frame callback
 * that completed it and the present call. A task that ran past a vsync
 * delays the next callback, whose time is then the vsync it missed, before
 * the present (measured in headless Chrome: 1.3 ms before it after a 17 ms
 * setup), so the frame cannot have shown there. c_cb and t_cb are that
 * callback's count and time. */
static int64_t yscr__web_shown(int64_t c_cb, int64_t t_cb, int64_t pend_t, int64_t period) {
    int64_t c_pres = c_cb + (int64_t)floor((double)(pend_t - t_cb) / (double)period);
    return c_pres + 1 > c_cb ? c_pres + 1 : c_cb;
}

/* The intervals of open's callbacks: 1 when the last YSCR__WEB_N are
 * steady (SETTLE's rule for the web, above); sets the period and the SD. */
static int yscr__web_steady(yscr__web* w) {
    int64_t sorted[YSCR__WEB_N], med;
    double m = 0, v = 0;
    int i, j;
    if (w->n_iv < YSCR__WEB_N) return 0;
    memcpy(sorted, w->iv, sizeof sorted);
    for (i = 1; i < YSCR__WEB_N; i++)
        for (j = i; j > 0 && sorted[j - 1] > sorted[j]; j--) { int64_t x = sorted[j]; sorted[j] = sorted[j - 1]; sorted[j - 1] = x; }
    med = sorted[YSCR__WEB_N / 2];
    for (i = 0; i < YSCR__WEB_N; i++) m += (double)w->iv[i];
    m /= YSCR__WEB_N;
    for (i = 0; i < YSCR__WEB_N; i++) v += ((double)w->iv[i] - m) * ((double)w->iv[i] - m);
    v = sqrt(v / YSCR__WEB_N);
    w->sd_ns = (int64_t)llround(v);
    if (sorted[YSCR__WEB_N - 1] * 2 > med * 3) {   /* a skipped callback: the median is the period */
        w->period = med;
        return 0;
    }
    w->period = (int64_t)llround(m);
    return v <= YSCR__WEB_SD_NS;
}

#if defined(YSCR__WEB)

EM_JS_DEPS(yscr__web_deps, "$UTF8ToString,$GL")

/* The next frame callback's time (performance.now() ms), or -1 when none
 * came in timeout_ms: the page is hidden. The await suspends the program
 * (JSPI or ASYNCIFY), so the blocking frame loop runs in the callback's
 * task: what it draws is composited with that frame. */
EM_ASYNC_JS(double, yscr__web_raf, (int timeout_ms), {
    return await new Promise(function(resolve) {
        var done = false, to = 0, id = 0;
        id = requestAnimationFrame(function(t) {
            /* its time and when it ran, for a page's own statistics */
            if (!done) { done = true; clearTimeout(to); Module['yscrRafRun'] = performance.now(); Module['yscrRafT'] = t; resolve(t); }
        });
        to = setTimeout(function() { if (!done) { done = true; cancelAnimationFrame(id); resolve(-1); } }, timeout_ms);
    });
})

EM_JS(double, yscr__web_perf_ms, (void), { return performance.now(); })

/* A WebGL2 context on the canvas. Created here, not through SDL, so the
 * attributes are the header's: no alpha, depth, stencil or multisampling
 * (gfx.h draws to its own targets), the drawing buffer not preserved (the
 * compositor takes it at each frame), the high-performance GPU. desync is
 * Module.yscrDesynchronized, off by default (BACKENDS, WEB). */
EM_JS(int, yscr__web_gl_create, (const char* sel, int desync), {
    var c = document.querySelector(UTF8ToString(sel));
    if (!c) return 0;
    var a = { alpha: false, depth: false, stencil: false, antialias: false, premultipliedAlpha: true,
              preserveDrawingBuffer: false, powerPreference: 'high-performance',
              failIfMajorPerformanceCaveat: false, majorVersion: 2, minorVersion: 0,
              enableExtensionsByDefault: 1, desynchronized: !!desync };
    var h = GL.createContext(c, a);
    if (h) GL.makeContextCurrent(h);
    return h;
})

/* 0 crossOriginIsolated, 1 visible now, 2 Module.yscrDesynchronized,
 * 3 visibility changes so far (the listener counts from the first open),
 * 4 and 5 the viewport's width and height in CSS pixels, 6 the
 * devicePixelRatio times 100. */
EM_JS(int, yscr__web_query, (int what), {
    if (!Module['yscrVis']) {
        Module['yscrVis'] = { changes: 0, log: [] };
        document.addEventListener('visibilitychange', function(e) {
            var v = Module['yscrVis'];
            v.changes++;
            if (v.log.length < 64) v.log.push([e.timeStamp, document.visibilityState === 'visible' ? 1 : 0]);
        });
    }
    if (what === 0) return (typeof crossOriginIsolated !== 'undefined' && crossOriginIsolated) ? 1 : 0;
    if (what === 1) return document.visibilityState === 'visible' ? 1 : 0;
    if (what === 2) return Module['yscrDesynchronized'] ? 1 : 0;
    if (what === 4) return window.innerWidth;
    if (what === 5) return window.innerHeight;
    if (what === 6) return Math.round((window.devicePixelRatio || 1) * 100);
    return Module['yscrVis'].changes;
})

/* The page's fullscreen is the page's (BACKENDS, WEB). SDL's port leaves
 * it when it applies a window's flags: at SDL_CreateWindow and at
 * SDL_DestroyWindow whenever the document is fullscreen, which it is when
 * the program yielded between the page's request and open() (av_sync: the
 * sound's open awaits its callbacks; Chrome 154 and Firefox 157 left
 * fullscreen 1.4 to 3 s into the run). While on is 1, the document's
 * exitFullscreen does nothing; 0 gives the browser's back. */
EM_JS(void, yscr__web_fs_hold, (int on), {
    var d = document, h = Module['yscrFsHold'];
    if (on && !h) {
        var no = function() { return Promise.resolve(); };
        h = Module['yscrFsHold'] = { exit: d.hasOwnProperty('exitFullscreen'), wexit: d.hasOwnProperty('webkitExitFullscreen') };
        if (!h.exit) Object.defineProperty(d, 'exitFullscreen', { value: no, configurable: true, writable: true });
        if (!h.wexit) Object.defineProperty(d, 'webkitExitFullscreen', { value: no, configurable: true, writable: true });
    } else if (!on && h) {
        if (!h.exit) delete d.exitFullscreen;
        if (!h.wexit) delete d.webkitExitFullscreen;
        Module['yscrFsHold'] = null;
    }
})

/* The DOM's own times of the input events SDL turns into events (INPUT,
 * BACKENDS WEB). SDL's Emscripten port stamps an event when its handler
 * runs; Event.timeStamp is when the browser made the event, on the
 * performance.now() clock, and for input it is the time the OS gave the
 * browser. These capture listeners on the window run in the same task as
 * SDL's handler, before it, so the record whose run time is just before an
 * SDL event's stamp is that event's. A record: class (1 key down, 2 key
 * up, 3 pointer down, 4 pointer up or cancel), the pointer id or -1, the
 * DOM's time, the time the listener ran. The newest 64 are kept. */
EM_JS(void, yscr__web_in_init, (void), {
    if (Module['yscrIn']) return;
    var r = Module['yscrIn'] = { log: [], head: 0 };
    function add(cls, id, e) {
        var x = [cls, id, e.timeStamp, performance.now()];
        if (r.log.length < 64) r.log.push(x); else { r.log[r.head] = x; r.head = (r.head + 1) & 63; }
    }
    window.addEventListener('keydown', function(e) { add(1, -1, e); }, true);
    window.addEventListener('keyup', function(e) { add(2, -1, e); }, true);
    window.addEventListener('pointerdown', function(e) { add(3, e.pointerId, e); }, true);
    window.addEventListener('pointerup', function(e) { add(4, e.pointerId, e); }, true);
    window.addEventListener('pointercancel', function(e) { add(4, e.pointerId, e); }, true);
    /* a second mouse button while one is held comes as a move */
    window.addEventListener('pointermove', function(e) {
        var bit = [1, 4, 2, 8, 16][e.button];
        if (e.button >= 0 && bit) add((e.buttons & bit) ? 3 : 4, e.pointerId, e);
    }, true);
})

/* The DOM time (ms) of the newest record of class cls (and pointer id, when
 * id >= 0) whose listener ran at most 1 ms after t_ms and at most 50 ms
 * before it, or -1. A time that is not a performance.now() time (more than
 * 1 s before the listener ran, or after it) is not used. */
EM_JS(double, yscr__web_in_find, (int cls, int id, double t_ms), {
    var r = Module['yscrIn'], best = null, i, x;
    if (!r) return -1;
    for (i = 0; i < r.log.length; i++) {
        x = r.log[i];
        if (x[0] !== cls || (id >= 0 && x[1] !== id) || x[3] > t_ms + 1 || t_ms - x[3] > 50) continue;
        if (!best || x[3] > best[3]) best = x;
    }
    if (!best || !(best[2] <= best[3] + 0.001) || best[3] - best[2] > 1000) return -1;
    return best[2];
})

/* The oldest visibility change not taken yet: its DOM time (ms) in *t and
 * 1 visible or 0 hidden, or -1 when there is none. */
EM_JS(int, yscr__web_vis_take, (double* t), {
    var v = Module['yscrVis'];
    if (!v || !v.log.length) return -1;
    var e = v.log.shift();
    HEAPF64[t >> 3] = e[0];
    return e[1];
})

static uint64_t yscr__web_perf_ns(void) { return (uint64_t)(yscr__web_perf_ms() * 1e6); }

static int64_t yscr__web_to_rt(const yscr__web* w, double ms) { return (int64_t)llround(ms * 1e6) + w->off_ns; }

/* A press or release from SDL gets the DOM event's own time in place of
 * SDL's handler time, when its record is found (yscr__web_in_find). */
static void yscr__web_dom_stamp(yscr__web* w, const SDL_Event* ev, yin_event* out) {
    int cls, id = -1;
    double ms;
    switch (ev->type) {
    case SDL_EVENT_KEY_DOWN:            cls = 1; break;
    case SDL_EVENT_KEY_UP:              cls = 2; break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_PEN_DOWN:            cls = 3; break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_PEN_UP:              cls = 4; break;
    case SDL_EVENT_FINGER_DOWN:         cls = 3; id = (int)ev->tfinger.fingerID - 1; break;   /* SDL: pointerId + 1 */
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED:     cls = 4; id = (int)ev->tfinger.fingerID - 1; break;
    default: return;
    }
    w->dom_tried++;
    ms = yscr__web_in_find(cls, id, (double)(out->t - w->off_ns) * 1e-6);
    if (ms < 0) return;
    out->t = yscr__web_to_rt(w, ms);
    w->dom_found++;
}

/* Waits for the next frame callback. While the page is hidden none come:
 * the pending present completes with no time (OCCLUDED), and the wait goes
 * on until the page is shown again, so a hidden page pauses the loop. */
static void yscr__web_next(yscr__web* w) {
    double ms;
    int64_t t, k, t_hide = 0;
    for (;;) {
        ms = yscr__web_raf(YSCR__WEB_WAIT_MS);
        if (ms >= 0) break;
        if (!t_hide) t_hide = yscr__now();
        w->hidden_waits++;
        if (w->has_pend) {
            memset(&w->done, 0, sizeof w->done);
            w->done.present_id = w->pend_id;
            w->done.path = YSCR_PATH_BROWSER;
            w->done.flags = YSCR_FLIP_OCCLUDED;
            w->has_done = 1;
            w->has_pend = 0;
        }
    }
    if (t_hide) w->hidden_ns += yscr__now() - t_hide;
    t = yscr__web_to_rt(w, ms);
    k = w->period > 0 && w->callbacks ? (int64_t)llround((double)(t - w->t_last) / (double)w->period) : 1;
    if (k < 1) k = 1;
    if (k > 1 && !t_hide) w->skipped += (uint32_t)(k - 1);
    w->c_last += k;
    w->t_last = t;
    w->callbacks++;
    w->fresh = 1;
    if (w->has_pend) {
        int64_t shown = yscr__web_shown(w->c_last, w->t_last, w->pend_t, w->period);
        memset(&w->done, 0, sizeof w->done);
        w->done.present_id = w->pend_id;
        w->done.t_ns = t + (shown - w->c_last) * w->period;
        w->done.count = shown;
        w->done.path = YSCR_PATH_BROWSER;
        w->done.tier = YSCR_TIER_WEB;
        w->done.flags = YSCR_FLIP_ONSET_PLANNED;
        w->has_done = 1;
        w->has_pend = 0;
    }
}

static int yscr__web_open(void* ctx, const yscr_presenter_open* in, yscr_caps* caps, char* err, size_t err_cap) {
    yscr__web* w = (yscr__web*)ctx;
    yrt_corr_desc cd;
    yrt_corr c;
    int cw = 0, ch = 0;
    const char* sel;
    memset(w, 0, sizeof *w);
    w->t_open = yscr__now();
    if (!in->window) { yscr__set_error(err, err_cap, "ysp_screen: web: no window"); return YSCR_ERR_ARG; }
    sel = SDL_GetStringProperty(SDL_GetWindowProperties(in->window), SDL_PROP_WINDOW_EMSCRIPTEN_CANVAS_ID_STRING, "#canvas");
    yscr__copy(w->canvas, sizeof w->canvas, sel);
    w->coi = yscr__web_query(0);
    w->desync = yscr__web_query(2);
    yscr__web_in_init();
    w->ctx = yscr__web_gl_create(w->canvas, w->desync);
    if (w->ctx <= 0) {
        yscr__set_error(err, err_cap, "ysp_screen: web: no WebGL2 context on %s (the browser or its GPU has no WebGL2)", w->canvas);
        return YSCR_ERR_LOST;
    }
    /* performance.now() is the frame callbacks' clock; yrt_now_ns() is
     * Emscripten's clock_gettime, which may count from another origin */
    memset(&cd, 0, sizeof cd);
    cd.read = yscr__web_perf_ns;
    if (yrt_correlate(&cd, &c) > 0) {
        w->off_ns = c.rt_ns - (int64_t)c.other;
        w->corr_ns = c.width_ns;
    }
    /* Settle: count callbacks until their intervals are steady. */
    for (;;) {
        int64_t prev = w->t_last, el;
        yscr__web_next(w);
        if (w->callbacks > 1) {
            if (w->n_iv == YSCR__WEB_N) memmove(w->iv, w->iv + 1, sizeof(int64_t) * (YSCR__WEB_N - 1));
            else w->n_iv++;
            w->iv[w->n_iv - 1] = w->t_last - prev;
        }
        el = yscr__now() - w->t_open;
        w->settled = yscr__web_steady(w);
        if ((w->settled && el >= YSCR__WEB_MIN_NS) || el >= YSCR__WEB_MAX_NS) break;
    }
    w->settle_ns = yscr__now() - w->t_open;
    w->settle_frames = (int32_t)w->callbacks;
    if (w->period <= 0) w->period = 16666667;
    w->skipped = 0;
    w->c_last = 0;   /* the grid's count starts here */
    emscripten_get_canvas_element_size(w->canvas, &cw, &ch);
    caps->kind = YSCR_CALLBACK;
    caps->period_ns = w->period;
    caps->native_target = true;   /* the core never sleeps: the main thread must not block */
    caps->hw_onset = false;
    caps->max_in_flight = 1;
    caps->mode.w = cw;
    caps->mode.h = ch;
    caps->mode.refresh_num = (int32_t)llround(1e12 / (double)w->period);
    caps->mode.refresh_den = 1000;
    caps->mode.period_ns = w->period;
    return YSCR_OK;
}

static void yscr__web_close(void* ctx) {
    yscr__web* w = (yscr__web*)ctx;
    if (w->ctx > 0) emscripten_webgl_destroy_context((EMSCRIPTEN_WEBGL_CONTEXT_HANDLE)w->ctx);
    w->ctx = 0;
}

/* A frame is drawn early in a frame callback's task, so it is composited
 * with that frame. A callback that has run more than half a period ago
 * (open() held it while the program set up, or the browser ran the
 * callback late) is not used: a draw there was replaced before it showed,
 * by the next frame's draw in the next callback (measured in headless
 * Chrome after a 17 ms setup). So the wait goes on, at most 4 callbacks. */
static void yscr__web_sync(yscr__web* w) {
    int i;
    if (w->fresh && yscr__now() - w->t_last <= w->period / 2) return;
    for (i = 0; i < 4; i++) {
        yscr__web_next(w);
        if (yscr__now() - w->t_last <= w->period / 2) return;
        w->late++;
    }
}

static int yscr__web_acquire(void* ctx, int64_t deadline_ns, yscr_vblank* newest) {
    yscr__web* w = (yscr__web*)ctx;
    (void)deadline_ns;   /* a hidden page waits past it: see yscr__web_next */
    yscr__web_sync(w);
    emscripten_webgl_make_context_current((EMSCRIPTEN_WEBGL_CONTEXT_HANDLE)w->ctx);
    memset(newest, 0, sizeof *newest);
    newest->t_ns = w->t_last;
    newest->count = w->c_last;
    newest->path = YSCR_PATH_BROWSER;
    return YSCR_OK;
}

/* The browser shows what was drawn at the next frame it composites, after
 * the program yields. A target later than that cannot be held: the drawing
 * buffer is not preserved, so the record says EARLY (BACKENDS, WEB). */
static int yscr__web_present(void* ctx, const yscr_present_req* req) {
    yscr__web* w = (yscr__web*)ctx;
    w->pend_id = req->present_id;
    w->pend_t = yscr__now();
    w->has_pend = 1;
    w->fresh = 0;
    return YSCR_OK;
}

static int yscr__web_completions(void* ctx, yscr_vblank* out, int cap) {
    yscr__web* w = (yscr__web*)ctx;
    if (!w->has_done || cap < 1) return 0;
    out[0] = w->done;
    w->has_done = 0;
    return 1;
}

static yscr_proc yscr__web_gl_proc(void* ctx, const char* name) {
    (void)ctx;
    return (yscr_proc)emscripten_webgl_get_proc_address(name);
}

static void yscr__web_bind(void* ctx) {
    yscr__web* w = (yscr__web*)ctx;
    yscr__web_sync(w);
    emscripten_webgl_make_context_current((EMSCRIPTEN_WEBGL_CONTEXT_HANDLE)w->ctx);
}

static int yscr__web_describe(void* ctx, char* buf, size_t cap) {
    yscr__web* w = (yscr__web*)ctx;
    yrt_clock_info ci;
    yrt_get_clock_info(&ci);
    return snprintf(buf, cap, "raf_period=%.4fms raf_settle=%s%.2fs(%d callbacks,sd=%.0fus) coi=%d clock_step=%lldns "
                    "corr=%lldns desync=%d skipped=%u late=%u hidden=%u(%.1fs) vis_changes=%d canvas=%s dpr=%.2f "
                    "dom_stamps=%u/%u",
                    (double)w->period * 1e-6, w->settled ? "" : "UNSTEADY,", (double)w->settle_ns * 1e-9,
                    (int)w->settle_frames, (double)w->sd_ns * 1e-3, w->coi, (long long)ci.resolution_ns,
                    (long long)w->corr_ns, w->desync, (unsigned)w->skipped, (unsigned)w->late, (unsigned)w->hidden_waits,
                    (double)w->hidden_ns * 1e-9, yscr__web_query(3), w->canvas, (double)yscr__web_query(6) * 0.01,
                    (unsigned)w->dom_found, (unsigned)w->dom_tried);
}

static const yscr_presenter yscr__web_presenter = {
    YSCR_PRESENTER_VERSION, "web", true, true, false,
    yscr__web_open, yscr__web_close, yscr__web_acquire, yscr__web_present,
    yscr__web_completions, yscr__web_gl_proc, yscr__web_bind, yscr__web_describe, NULL
};

#endif /* YSCR__WEB */

/* --- Metal presenter (macOS): the rules, which compile everywhere ----------
 * The macOS swap path (BACKENDS, METAL; docs/screen.md, "macOS: the header
 * owns the CAMetalLayer"). These few rules compile on every platform, so the
 * core test checks them without a Mac; the presenter itself is macOS's.
 *
 * The constants come from the probe's timing sessions of 2026-11-05
 * (docs/screen_macos_probe.md, section 6; Apple M2, M27Q over HDMI at
 * 59.9505, 120 and 144 Hz): set from the first, with a Screen Sharing
 * session open, and checked on the clean one (no Screen Sharing), each
 * with the rows it rests on (clean first). The grid is presentedTime's:
 * Core Animation's presentedTime and CADisplayLink's timestamp lie on one
 * computed grid (residual under 1 us), 0.31 to 0.45 period after
 * CVDisplayLink's inNow (by rate and run), which jitters by up to 0.9 ms. */

/* (a) The target is the planned vblank minus half a period. Measured: a
 * drawable shows at the first presentedTime vblank at or after its target
 * less 0 to 0.6 ms. Clean: presentAtTime 2, 3 or 5 vblanks ahead, from
 * 0.92 to 0.17 period before a vblank, showed on it, 1200 of 1200 at 59.95
 * Hz (window, borderless, space, fullscreen); 0.81 to 0.06 period before
 * it, 300 of 300 at 120 and at 144 Hz. 0.03 period (0.56 ms) after it
 * showed on it in 91 of 240 at 59.95 Hz, a vblank late in the rest; 0.08
 * period and more after it, a vblank late, 240 of 240 (59.95 Hz) and 120
 * of 120 per rate. With Screen Sharing: 0.95 period before up to the
 * vblank, 2155 of 2160. Half a period is the middle of the window that
 * shows on the vblank, so the grid may be off by close to half a period
 * either way. */
#define YSCR__MTL_TARGET_LEAD 0.5
/* (b) Two frames in flight, three drawables, depth 2 (the composed path's
 * table depth) in every window kind. Measured (asap, one frame in flight,
 * frames 4 on): a commit under a period plus 0.3 ms before a vblank never
 * showed on it; the latest that missed it came a period plus 0.53 to 1.17
 * ms before it by kind at 59.95 Hz, 1.03 at 120 Hz and 1.00 at 144 Hz
 * (clean), up to 1.56 ms at 120 Hz with Screen Sharing; every earlier
 * commit showed on it. A fullscreen space's deadline was a
 * window's (1.02 against 0.80 ms). The presented handler comes 0.3 to 0.8
 * ms after presentedTime. So a frame loop that waits for the frame before
 * to be shown runs at half rate (links, clean: 1819 frames in 60 s, 1777
 * steps of 2 vblanks), and one that waits for the frame two before runs at
 * full rate. A space kept one drawable fewer queued than a window: three
 * frames queued showed 2 periods after their commit in a space and 3 in a
 * window (pipe, clean; 3 in both with Screen Sharing). Two in flight never
 * fill the queue, and the header's loop in a space showed 119 of 119
 * frames a vblank apart (tests/adapt/screen_metal_test.c), so the depth
 * does not follow the kind. With 2 drawables instead of 3 nothing changed
 * with one frame in flight; three leave one free while two are in
 * flight. */
#define YSCR__MTL_IN_FLIGHT 2
#define YSCR__MTL_DRAWABLES 3
/* The core's margin before a planned vblank, at least this on METAL: the
 * commit's deadline (one period plus up to 1.56 ms, above) plus the
 * present call (encode and commit: p99 0.28 to 0.35 ms clean, 0.45 ms
 * with Screen Sharing; max 0.72 to 1.0 ms). Clean, 1.17 + 0.35 = 1.52 ms;
 * with Screen Sharing the worst of each together is 2.01 ms. */
#define YSCR__MTL_MARGIN_NS 2000000
/* A target more than this far ahead is held by a sleep until it is this
 * far: targets 0.1 to 1.0 s ahead showed on their vblank (1 of 1 each, in
 * both sessions), 2 and 5 s ahead did not show, and every present of the
 * layer after them was dropped for about 6.5 s (presentedTime 0; the
 * window's late run, 0 of 300 shown, in both sessions). */
#define YSCR__MTL_AHEAD_MAX_NS 500000000
/* Window kinds: macOS has no public call that says a window is shown
 * direct to the display, so the kind is what the header can see. */
#define YSCR__MTL_KIND_WINDOW     0
#define YSCR__MTL_KIND_FULLSCREEN 1   /* SDL fullscreen without a space    */
#define YSCR__MTL_KIND_SPACE      2   /* a fullscreen space                 */

static int64_t yscr__mtl_target(int64_t vblank_ns, int64_t period_ns) {
    return vblank_ns - (int64_t)llround(YSCR__MTL_TARGET_LEAD * (double)period_ns);
}

/* (c) Tier 2 on every kind: presentedTime is an OS time for the vblank a
 * frame showed on, not a plan: it moved with every late frame (30 of 30
 * per kind and rate, both sessions), its handler comes after it (0.3 to
 * 0.8 ms), and it sits on its grid to 1 us. That is DXGI_FLIP's composed
 * onset (TIERS): good under the condition that the window is shown (else
 * presentedTime is 0 and the flip estimated, tier 3). Not tier 1: no
 * photodiode run says where the light is against presentedTime
 * (CVDisplayLink puts the vblank 0.31 to 0.45 period earlier), and no
 * public call says whether a window goes direct to the display. A
 * fullscreen space's shorter queue (b) is the one sign of a direct path;
 * the HUD's log was not captured. */
static uint8_t yscr__mtl_tier(int kind) {
    (void)kind;
    return (uint8_t)YSCR_TIER_2;
}

static const char* yscr__mtl_kind_name(int kind) {
    return kind == YSCR__MTL_KIND_SPACE ? "space" : kind == YSCR__MTL_KIND_FULLSCREEN ? "fullscreen" : "window";
}

/* Variable refresh (VARIABLE REFRESH): the window's screen in a variable
 * mode (ProMotion, Adaptive-Sync) has NSScreen.minimumRefreshInterval below
 * maximumRefreshInterval; a fixed mode has them equal (the M27Q at its
 * "60 Hz": 16.680416 ms both, measured). The intervals in ns, 0 when not
 * read (no screen). Returns 1 for a variable mode: more
 * than 0.1% apart, so rounding never makes a fixed mode variable. */
static int yscr__mtl_variable(int64_t min_ns, int64_t max_ns) {
    if (min_ns <= 0 || max_ns <= 0) return 0;
    return (double)(max_ns - min_ns) > 0.001 * (double)min_ns;
}

/* open()'s message for a variable mode: the header runs only a fixed grid,
 * as it refuses desc.vrr, and says how to get one. */
static int yscr__mtl_vrr_message(char* err, size_t cap, int64_t min_ns, int64_t max_ns) {
    /* the screen's error holds 255 characters: kept under that */
    return snprintf(err, cap, "ysp_screen: METAL: the display is in a variable refresh mode (%.3f to %.3f ms a "
                    "frame), refused as desc.vrr is. Set a fixed rate: System Settings > Displays > Refresh Rate, "
                    "not ProMotion; on an external display, its variable refresh off",
                    (double)min_ns / 1e6, (double)max_ns / 1e6);
}

/* CVDisplayLink's nominal period, value / scale seconds, in ns; 0 when it
 * has none. The mode's refresh rate is a rounded label (60.000 for a
 * 59.9505 Hz HDMI mode, measured), never the period. Used only when
 * CADisplayLink gives no callback (yscr__mtl_link_period is the source). */
static int64_t yscr__mtl_period(int64_t value, int32_t scale) {
    if (value <= 0 || scale <= 0) return 0;
    return (int64_t)llround((double)value * 1e9 / (double)scale);
}

/* The period from CADisplayLink's timestamps at open: the span of the
 * callbacks after the first over the whole periods in it, counted on the
 * link's duration. The timestamps lie on presentedTime's grid (0.1 us
 * apart, fit residual 0.00 us) and step by the display's real period,
 * 16680375 ns on the M27Q's "60 Hz"; duration and targetTimestamp -
 * timestamp give the nominal timing, 16680417 ns, 2.5 ppm off it
 * (measured, docs/screen_macos_probe.md 6.4). The first callback's
 * timestamp is not on the grid in a process's first windowed open: it came
 * 15.8 to 25.2 ms before the second, then every step was 16680375 ns (5 of
 * 5 processes, 2026-11-05; the second open and fullscreen opens were on
 * the grid), so it is left out. A missed callback (a gap of two periods)
 * keeps its count. 0 with fewer than 3 callbacks, or when the timestamps
 * do not span a period within 1% of the duration's. */
static int64_t yscr__mtl_link_period(const int64_t* ts, int n, int64_t duration_ns) {
    int64_t span, k, per;
    if (n < 3 || duration_ns <= 0) return 0;
    span = ts[n - 1] - ts[1];
    k = (int64_t)llround((double)span / (double)duration_ns);
    if (k < 1) return 0;
    per = (int64_t)llround((double)span / (double)k);
    if ((double)(per > duration_ns ? per - duration_ns : duration_ns - per) > 0.01 * (double)duration_ns) return 0;
    return per;
}

/* --- NSEvent stamps for keys and mouse buttons (INPUT, macOS) --------------
 * SDL 3.4 stamps a Cocoa key or mouse event with NSEvent.timestamp plus a
 * process-wide offset (Cocoa_GetEventTimestamp): the first event's read
 * delay, lowered only when it would put a stamp after the read. Measured:
 * 3773 us on a process's first key, then 501, 316 and down to 207 us
 * (docs/screen_macos_probe.md 6.9). It stamps a modifier key at the read
 * (no NSEvent time). NSEvent.timestamp is mach time with no offset. On
 * METAL a local NSEvent monitor keeps the newest YSCR__NSM_N key and mouse
 * button stamps, and yscr_event_input() gives an SDL event its NSEvent's.
 *
 * The pairing key is SDL's own arithmetic, not a field of the event: SDL's
 * stamp minus trunc(NSEvent.timestamp x 1e9) is SDL's offset, the same for
 * every event until SDL lowers it, so it holds a pair to the nanosecond. A
 * field would not do: a key's scan code needs SDL's private keyCode table,
 * and a button misses SDL's remapping (with SDL's hint, a control-click is
 * the right button).
 * Entries are taken in order within their class (key down, key up, button
 * down, button up, and each of the 8 modifiers): an SDL event takes the
 * oldest entry not taken whose NSEvent came at most YSCR__NSM_EPS_NS after
 * SDL's stamp and at most YSCR__NSM_WINDOW_NS before it, and, once an
 * offset is known, whose offset is no larger than the last match's (SDL's
 * offset never grows). An older entry that fails is an event SDL did not
 * deliver (a click on the title bar, a key IME consumed, another window's)
 * and is passed over; an SDL event with no entry (SDL's own key-ups at a
 * focus loss, a release outside the window) keeps SDL's stamp, tier 3. A
 * modifier, stamped at the read, takes the oldest entry of its key within
 * the window, with no offset test. */
#define YSCR__NSM_N         64           /* entries kept, a power of 2     */
#define YSCR__NSM_KEY_DOWN  0
#define YSCR__NSM_KEY_UP    1
#define YSCR__NSM_BTN_DOWN  2
#define YSCR__NSM_BTN_UP    3
#define YSCR__NSM_MOD       4            /* + 0..7: SDL's LCTRL .. RGUI     */
#define YSCR__NSM_CLASSES   12
#define YSCR__NSM_WINDOW_NS 1000000000   /* an NSEvent this much older is not the pair */
#define YSCR__NSM_EPS_NS    50000        /* the restamp's bracket (42 to 125 ns) many times over */
#define YSCR__NSM_D_TOL_NS  1000         /* the offset test: SDL's sum is exact; 1 us of rounding */

typedef struct yscr__nsev {
    int64_t          t_ns;    /* trunc(NSEvent.timestamp x 1e9), SDL's rounding: mach ns */
    volatile int32_t seq;     /* written last; 0 = empty                    */
    uint8_t          cls, reserved_[3];
} yscr__nsev;

typedef struct yscr__nsm_state {
    uint32_t next[YSCR__NSM_CLASSES];   /* per class, the first seq not taken */
    int32_t  have_d;
    int64_t  d_last;    /* SDL's stamp minus t_ns at the last offset match, SDL ns */
    int64_t  b_last;    /* SDL's lateness then, ysp_rt ns: the describe line's os_bias */
    uint32_t found, tried, passed;
} yscr__nsm_state;

/* The ysp_rt time of the NSEvent that an SDL event of class cls came from,
 * or 0 when no entry fits. ring: the entries, written in seq order, head
 * the newest seq; s_ticks: SDL's stamp; s_rt: it on the ysp_rt clock;
 * mach_off: ysp_rt minus mach ns. Takes the entry. */
static int64_t yscr__nsm_pick(const yscr__nsev* ring, uint32_t head, yscr__nsm_state* st, int cls,
                              uint64_t s_ticks, int64_t s_rt, int64_t mach_off) {
    uint32_t seq, first = head >= YSCR__NSM_N ? head - YSCR__NSM_N + 1 : 1;
    if (cls < 0 || cls >= YSCR__NSM_CLASSES) return 0;
    st->tried++;
    seq = st->next[cls] < first ? first : st->next[cls];
    for (; seq <= head; seq++) {
        const yscr__nsev* e = &ring[seq & (YSCR__NSM_N - 1)];
        int64_t b, d;
        if ((uint32_t)e->seq != seq || e->cls != (uint8_t)cls) continue;
        b = s_rt - (e->t_ns + mach_off);
        if (b < -YSCR__NSM_EPS_NS) break;   /* this and the later ones came after SDL's stamp */
        if (b > YSCR__NSM_WINDOW_NS) { st->passed++; continue; }
        if (cls < YSCR__NSM_MOD) {
            d = (int64_t)(s_ticks - (uint64_t)e->t_ns);
            if (st->have_d && d > st->d_last + YSCR__NSM_D_TOL_NS) { st->passed++; continue; }
            st->have_d = 1;
            st->d_last = d;
            st->b_last = b;
        }
        st->next[cls] = seq + 1;
        st->found++;
        return e->t_ns + mach_off;
    }
    return 0;
}

/* The class of an NSEvent: its type, and for flagsChanged the key code of
 * the modifier; -1 for the rest (caps lock, fn: SDL sends no key for
 * them as a modifier). */
static int yscr__nsm_ns_class(unsigned long type, unsigned key_code) {
    /* macOS key codes of LCTRL, LSHIFT, LALT, LGUI, RCTRL, RSHIFT, RALT,
     * RGUI: SDL's modifier scan codes 224 to 231 in order */
    static const unsigned short mods[8] = { 0x3B, 0x38, 0x3A, 0x37, 0x3E, 0x3C, 0x3D, 0x36 };
    int k;
    switch (type) {
    case 10: return YSCR__NSM_KEY_DOWN;                        /* NSEventTypeKeyDown      */
    case 11: return YSCR__NSM_KEY_UP;                          /* NSEventTypeKeyUp        */
    case 1: case 3: case 25: return YSCR__NSM_BTN_DOWN;        /* left, right, other down */
    case 2: case 4: case 26: return YSCR__NSM_BTN_UP;
    case 12:                                                   /* NSEventTypeFlagsChanged */
        for (k = 0; k < 8; k++) if (mods[k] == key_code) return YSCR__NSM_MOD + k;
        return -1;
    default: return -1;
    }
}

/* One presented handler's report as a completion. presented_ns is
 * presentedTime on the ysp_rt clock, 0 when the drawable was not shown;
 * then the core estimates the flip, OCCLUDED when the window was hidden or
 * the session locked. count is the presenter's own vblank number of the
 * time, counted on the period from t0. */
static void yscr__mtl_vblank(uint64_t present_id, int64_t presented_ns, int hidden, int kind, int64_t t0,
                             int64_t period_ns, yscr_vblank* v) {
    memset(v, 0, sizeof *v);
    v->present_id = present_id;
    v->path = YSCR_PATH_COMPOSED;
    v->tier = yscr__mtl_tier(kind);
    if (presented_ns > 0) {
        v->t_ns = presented_ns;
        v->count = period_ns > 0 ? (int64_t)llround((double)(presented_ns - t0) / (double)period_ns) : 0;
    } else if (hidden) {
        v->flags = YSCR_FLIP_OCCLUDED;
    }
}

/* A code value (0xBBGGRR) or a gray as the drawable's 32-bit pixel:
 * BGRA8Unorm, or BGR10A2Unorm with each 8-bit value spread over 10 bits
 * (v << 2 | v >> 6, so v10 >> 2 gives v back). */
static uint32_t yscr__mtl_pixel(uint32_t rgb, int bits10) {
    uint32_t r = rgb & 0xFFu, g = (rgb >> 8) & 0xFFu, b = (rgb >> 16) & 0xFFu;
    if (!bits10) return 0xFF000000u | (r << 16) | (g << 8) | b;
    return 0xC0000000u | (((r << 2) | (r >> 6)) << 20) | (((g << 2) | (g >> 6)) << 10) | ((b << 2) | (b >> 6));
}

/* The code value back from a drawable pixel. */
static uint32_t yscr__mtl_code_of(uint32_t px, int bits10) {
    if (!bits10) return ((px >> 16) & 0xFFu) | (px & 0xFF00u) | ((px & 0xFFu) << 16);
    return (((px >> 20) & 0x3FFu) >> 2) | ((((px >> 10) & 0x3FFu) >> 2) << 8) | (((px & 0x3FFu) >> 2) << 16);
}

/* --- the macOS panic, gamma, code risk and raw mice: the rules (v0.16.0) ---
 * Pure, so the core test checks them without a Mac; the system calls are
 * in the METAL block below. */

/* The macOS virtual key code of an SDL scan code (USB HID usage), for the
 * keys the panic takes: Esc, F1 to F12, a letter or a digit; -1 for the
 * rest. A scan code is a key's position; macOS's codes are positions too
 * (Events.h, kVK_*), so the table holds on every layout. */
static int yscr__kvk_of(uint32_t scancode) {
    static const uint8_t letter[26] = { 0, 11, 8, 2, 14, 3, 5, 4, 34, 38, 40, 37, 46, 45, 31, 35, 12, 15, 1, 17, 32,
                                        9, 13, 7, 16, 6 };            /* a .. z: scan codes 4 .. 29   */
    static const uint8_t digit[10] = { 18, 19, 20, 21, 23, 22, 26, 28, 25, 29 };   /* 1 .. 9, 0: 30 .. 39 */
    static const uint8_t fkey[12] = { 122, 120, 99, 118, 96, 97, 98, 100, 101, 109, 103, 111 };   /* F1 .. F12: 58 .. 69 */
    if (scancode >= 4 && scancode <= 29) return letter[scancode - 4];
    if (scancode >= 30 && scancode <= 39) return digit[scancode - 30];
    if (scancode == 41) return 53;                                    /* Esc */
    if (scancode >= 58 && scancode <= 69) return fkey[scancode - 58];
    return -1;
}

/* The scan code of a key the panic takes (yscr__vk_known), on a US layout.
 * On macOS open() asks SDL for the scan code under the current layout
 * (SDL_GetScancodeFromKey), and this is the fallback. 0 = none. */
static uint32_t yscr__scancode_us(uint32_t key) {
    if (key == YSCR_KEY_ESCAPE) return 41;
    if (key >= 0x4000003Au && key <= 0x40000045u) return key & 0xFFu;   /* SDLK_F1..F12 carry their scan code */
    if (key >= 'a' && key <= 'z') return 4 + (key - 'a');
    if (key >= '1' && key <= '9') return 30 + (key - '1');
    if (key == '0') return 39;
    return 0;
}

/* CGEventFlags as YSCR_MOD_*: shift, control, option, command
 * (kCGEventFlagMask*, CGEventTypes.h). */
static uint32_t yscr__cg_mods(uint64_t flags) {
    uint32_t m = 0;
    if (flags & 0x00020000u) m |= YSCR_MOD_SHIFT;
    if (flags & 0x00040000u) m |= YSCR_MOD_CTRL;
    if (flags & 0x00080000u) m |= YSCR_MOD_ALT;
    if (flags & 0x00100000u) m |= YSCR_MOD_GUI;
    return m;
}

/* A float transfer table (CGGetDisplayTransferByTable) of n entries is the
 * 8-bit identity: each entry at 8 bits is its index's. The same test as
 * Windows' ramp, so a table the panel shows unchanged at 8 bits passes. */
static int yscr__table_identity(const float* t, uint32_t n) {
    uint32_t i;
    if (n < 2) return 0;
    for (i = 0; i < n; i++)
        if (lrint((double)t[i] * 255.0) != lrint((double)i * 255.0 / (double)(n - 1))) return 0;
    return 1;
}

/* What open() reads of a METAL screen's display: the code risk from it. */
#define YSCR__CS_UNTAGGED 0   /* layer.colorspace nil: no color matching (CAMetalLayer.h) */
#define YSCR__CS_DISPLAY  1   /* tagged with the display's own space                     */
#define YSCR__CS_OTHER    2   /* tagged with another space: matched to the display's     */
typedef struct yscr__mac_color {
    int    have_screen;            /* NSScreen and its EDR values were read          */
    double edr, edr_potential;     /* maximum(Potential)ExtendedDynamicRangeColorComponentValue */
    int    wants_edr;              /* layer.wantsExtendedDynamicRangeContent          */
    int    colorspace;             /* YSCR__CS_*                                      */
    int    mode_w, mode_h;         /* the display mode's pixels; 0 = not read         */
    int    native_w, native_h;     /* the panel's: a mode with the native flag; 0 = none */
    int    win_w, win_h;           /* the window's pixels (caps.mode)                 */
    int    windowed;
    int    gamma_ok;               /* os_gamma identity, set or identity(kept)        */
} yscr__mac_color;

/* ADVANCED_COLOR: the display can show EDR or shows it now (an HDR mode,
 * an XDR panel: macOS maps SDR values into its range), the layer asks for
 * EDR, or the layer is tagged with a space that is not the display's
 * (ColorSync converts it). SCALED, fullscreen only as on Windows: the mode
 * is not the panel's own pixels, or the window's pixels are not the
 * mode's (the compositor scales them). STATE_UNKNOWN when either could
 * not be read. */
static uint16_t yscr__mac_risk(const yscr__mac_color* c) {
    uint16_t r = 0;
    if (!c->have_screen) r |= YSCR_CODE_RISK_STATE_UNKNOWN;
    else if (c->edr > 1.0 + 1e-6 || c->edr_potential > 1.0 + 1e-6 || c->wants_edr || c->colorspace == YSCR__CS_OTHER)
        r |= YSCR_CODE_RISK_ADVANCED_COLOR;
    if (!c->mode_w || !c->native_w) r |= YSCR_CODE_RISK_STATE_UNKNOWN;
    else if (!c->windowed && (c->mode_w != c->native_w || c->mode_h != c->native_h ||
                              (c->win_w && (c->win_w != c->mode_w || c->win_h != c->mode_h))))
        r |= YSCR_CODE_RISK_SCALED;
    if (!c->gamma_ok) r |= YSCR_CODE_RISK_GAMMA;
    return r;
}

/* IOHIDValues into raw mouse reports (INPUT, "Raw mice", macOS). IOKit
 * parses the device's reports and calls back once per element that
 * changed, each value with its report's time stamp, so the values of one
 * report share (device, time): a value with another device or time
 * closes the report before it, and the reader closes the last one when
 * its run loop goes idle. */
typedef struct yscr__hid_acc {
    int              have;
    uint32_t         device;
    int64_t          t;
    yscr_mouse_event e;
} yscr__hid_acc;

static int32_t yscr__sat_add32(int32_t a, int64_t b) {
    int64_t s = (int64_t)a + b;
    return (int32_t)(s > 2147483647LL ? 2147483647LL : s < -2147483647LL ? -2147483647LL : s);
}

static int16_t yscr__sat_add16(int16_t a, int64_t b) {
    int64_t s = (int64_t)a + b;
    return (int16_t)(s > 32767 ? 32767 : s < -32767 ? -32767 : s);
}

/* An absolute axis's value as 0..65535 of its logical range. */
static int32_t yscr__hid_abs(int64_t v, int64_t lmin, int64_t lmax) {
    double x;
    if (lmax <= lmin) return 0;
    x = (double)(v - lmin) * 65535.0 / (double)(lmax - lmin);
    return (int32_t)(x < 0 ? 0 : x > 65535.0 ? 65535 : x + 0.5);
}

/* One value. Returns 1 when *done holds the report the value closed. */
static int yscr__hid_add(yscr__hid_acc* a, uint32_t device, int64_t t, uint32_t page, uint32_t usage, int64_t v,
                         int relative, int64_t lmin, int64_t lmax, yscr_mouse_event* done) {
    static const uint8_t button[5] = { YSCR_MOUSE_LEFT, YSCR_MOUSE_RIGHT, YSCR_MOUSE_MIDDLE, YSCR_MOUSE_X1,
                                       YSCR_MOUSE_X2 };
    int closed = 0, used = 1;
    yscr_mouse_event* e = &a->e;
    if (a->have && (a->device != device || a->t != t)) {
        *done = a->e;
        a->have = 0;
        closed = 1;
    }
    if (!a->have) {
        memset(e, 0, sizeof *e);
        e->t = t;
        e->device = device;
    }
    if (page == 1 && (usage == 0x30 || usage == 0x31)) {          /* X, Y */
        int32_t* axis = usage == 0x30 ? &e->dx : &e->dy;
        if (relative) *axis = yscr__sat_add32(*axis, v);
        else { *axis = yscr__hid_abs(v, lmin, lmax); e->flags |= YSCR_MOUSE_ABSOLUTE; }
    } else if (page == 1 && usage == 0x38) {                       /* the wheel, away from the user positive */
        e->wheel = yscr__sat_add16(e->wheel, v * 120);
    } else if (page == 0x0C && usage == 0x238) {                   /* AC Pan, the horizontal wheel */
        e->hwheel = yscr__sat_add16(e->hwheel, v * 120);
    } else if (page == 9 && usage >= 1 && usage <= 5) {            /* buttons: 1 left, 2 right, 3 middle */
        if (v) e->down |= button[usage - 1];
        else e->up |= button[usage - 1];
    } else {
        used = 0;
    }
    if (used && !a->have) {
        a->have = 1;
        a->device = device;
        a->t = t;
    }
    return closed;
}

/* A value that is not from a report read since the reader started (v0.16.1).
 * IOKit keeps each element's last value with the stamp of the report that
 * set it, and the value callback gave some of those cached values after
 * the open, dated before it: a hand run got values 43.5 to 44.0 s old,
 * and the reader made a report of them. Such a value is stale when its
 * stamp is before the reader's start (t_start), or before the newest
 * stamp already taken from its device (newest; 0 = none yet): the values
 * of one report share a stamp and a device's reports come in order. */
static int yscr__hid_stale(int64_t t, int64_t t_start, int64_t newest) {
    return t < t_start || (newest && t < newest);
}

/* A value that says nothing (v0.16.1): a relative element at 0. The hand
 * runs showed IOKit calls back with a relative element's 0 after a report
 * that moved it, dated with the element's last change: the wheel's 0 with
 * every report of a move, 12 to 44 s old, and X's or Y's 0 with the stamp
 * of the report before (8 to 32 ms old). A relative 0 adds nothing to a
 * report, but its stamp would open a report of its own, or one dated the
 * last report before a pause. An absolute axis at 0 is a position: kept. */
static int yscr__hid_empty(int relative, int64_t v) { return relative && v == 0; }

/* The report still open, when the reader goes idle. */
static int yscr__hid_flush(yscr__hid_acc* a, yscr_mouse_event* done) {
    if (!a->have) return 0;
    *done = a->e;
    a->have = 0;
    return 1;
}

#if defined(YSCR__METAL)

/* --- Metal presenter (macOS) ------------------------------------------------
 * SDL makes the window; the header owns the CAMetalLayer (SDL_Metal_CreateView)
 * on the MTLDevice ANGLE's Metal display reports. ANGLE draws each frame
 * straight into the drawable through a pbuffer on the drawable's IOSurface
 * (EGL_ANGLE_iosurface_client_buffer), one per IOSurface, cached. ANGLE's
 * queue and the header's are two: ANGLE signals an MTLSharedEvent with the
 * present id at the end of the frame (EGL_ANGLE_metal_shared_event_sync),
 * and the header's command buffer waits on it before it draws the patch and
 * the codes, reads codes back, and presents. Without the wait, 2 to 5 of 120
 * frames were read unfinished under GPU load (docs/screen_macos_probe.md).
 *
 * The onset is MTLDrawable.presentedTime from the presented handler: mach
 * time, which is ysp/rt.h's clock from v0.10.0 on, and an offset correlated
 * at open (and every 10 s) before. 0 means not shown.
 *
 * Nothing is linked and no Apple header is included, as in ysp/video.h's
 * AVFoundation backend: libobjc and the frameworks are loaded at run time,
 * and every Objective-C call is objc_msgSend cast to the method's exact
 * prototype, so the header stays C99 and C++ (docs/screen.md). The presented
 * handler is a Block: a global Block literal built by hand to the Block ABI,
 * one per handler slot, so Metal's copy of it is a no-op and it outlives any
 * screen. */

/* Test seam, not API: tests/adapt/screen_metal_test.c defines
 * YSCR__MTL_SYNC_PIXEL(id, px) to get the center pixel of every frame as
 * the header's command buffer read it, after its wait on ANGLE's signal. */
#if defined(YSCR__MTL_SYNC_PIXEL)
#define YSCR__MTL_SYNC_PIXEL_ON 1
#else
#define YSCR__MTL_SYNC_PIXEL_ON 0
#endif

typedef void* yscr__id;
typedef struct yscr__mtl_size { unsigned long w, h, d; } yscr__mtl_size;     /* MTLSize   */
typedef struct yscr__mtl_origin { unsigned long x, y, z; } yscr__mtl_origin; /* MTLOrigin */
typedef struct yscr__cvtime { int64_t value; int32_t scale; int32_t flags; } yscr__cvtime; /* CVTime */
typedef struct yscr__cgpoint { double x, y; } yscr__cgpoint;                  /* CGPoint   */

#define YSCR__MTL_BGRA8       80u          /* MTLPixelFormatBGRA8Unorm          */
#define YSCR__MTL_BGR10A2     94u          /* MTLPixelFormatBGR10A2Unorm        */
#define YSCR__MTL_CB_DONE     4ul          /* MTLCommandBufferStatusCompleted   */
#define YSCR__NS_VISIBLE      2ul          /* NSWindowOcclusionStateVisible     */
#define YSCR__NS_FULLSCREEN   (1ul << 14)  /* NSWindowStyleMaskFullScreen       */
#define YSCR__EGL_PLATFORM_ANGLE       0x3202
#define YSCR__EGL_PLATFORM_ANGLE_TYPE  0x3203
#define YSCR__EGL_PLATFORM_METAL       0x3489
#define YSCR__EGL_DEVICE_EXT           0x322C
#define YSCR__EGL_METAL_DEVICE         0x34A6
#define YSCR__EGL_IOSURFACE            0x3454
#define YSCR__EGL_IOSURFACE_PLANE      0x345A
#define YSCR__EGL_TEXTURE_TYPE         0x345C
#define YSCR__EGL_TEXTURE_INTERNAL_FMT 0x345D
#define YSCR__EGL_BIND_TARGET          0x348D
#define YSCR__EGL_TEXTURE_FORMAT       0x3080
#define YSCR__EGL_TEXTURE_TARGET       0x3081
#define YSCR__EGL_TEXTURE_RGBA         0x305E
#define YSCR__EGL_TEXTURE_2D           0x305F
#define YSCR__EGL_WIDTH                0x3057
#define YSCR__EGL_HEIGHT               0x3056
#define YSCR__EGL_EXTENSIONS           0x3055
#define YSCR__EGL_SYNC_SHARED_EVENT    0x34D8
#define YSCR__EGL_SYNC_EVENT_OBJECT    0x34D9
#define YSCR__EGL_SYNC_EVENT_LO        0x34DA
#define YSCR__EGL_SYNC_EVENT_HI        0x34DB
#define YSCR__EGL_NONE                 0x3038
#define YSCR__EGL_RED_SIZE             0x3024
#define YSCR__EGL_GREEN_SIZE           0x3023
#define YSCR__EGL_BLUE_SIZE            0x3022
#define YSCR__EGL_ALPHA_SIZE           0x3021
#define YSCR__EGL_SURFACE_TYPE         0x3033
#define YSCR__EGL_PBUFFER_BIT          0x0001
#define YSCR__EGL_RENDERABLE_TYPE      0x3040
#define YSCR__EGL_OPENGL_ES3_BIT       0x0040
#define YSCR__EGL_CONTEXT_MAJOR        0x3098
#define YSCR__EGL_CONTEXT_MINOR        0x30FB
#define YSCR__GL_BGRA_EXT              0x80E1
#define YSCR__GL_RGB10_A2              0x8059
#define YSCR__GL_UNSIGNED_BYTE         0x1401
#define YSCR__GL_UINT_2_10_10_10_REV   0x8368

/* Process-wide: the libraries are loaded once and never unloaded. Screens
 * open and close on the main thread (Cocoa's rule), so a plain state is
 * enough for the loader; the handler slots are atomics. */
static struct {
    int    state;                          /* 0 not tried, 1 loaded, -1 failed */
    char   why[160];
    void*  lib[5];                         /* libobjc, CF, CG, CV, libEGL      */
    yscr_proc msg;                         /* objc_msgSend                     */
    void* (*sel)(const char*);
    yscr__id (*cls)(const char*);          /* objc_getClass                    */
    yscr__id (*allocClass)(yscr__id, const char*, size_t);
    unsigned char (*addMethod)(yscr__id, void*, yscr_proc, const char*);
    void  (*registerClass)(yscr__id);
    int32_t (*CFRunLoopRunInMode)(const void*, double, unsigned char);
    const void* cfDefaultMode;             /* kCFRunLoopDefaultMode            */
    const void* cfCommonModes;             /* kCFRunLoopCommonModes            */
    void* (*pool_push)(void);
    void  (*pool_pop)(void*);
    void*  global_block;                   /* _NSConcreteGlobalBlock           */
    int   (*main_np)(void);                /* pthread_main_np                  */
    void  (*CFRelease)(const void*);
    const void* (*CFDictionaryGetValue)(const void*, const void*);
    unsigned char (*CFBooleanGetValue)(const void*);
    const void* (*CFStringCreateWithCString)(const void*, const char*, uint32_t);
    const void* (*CGSessionCopyCurrentDictionary)(void);
    int32_t (*CGGetDisplaysWithPoint)(yscr__cgpoint, uint32_t, uint32_t*, uint32_t*);
    int32_t (*CVDisplayLinkCreateWithCGDisplay)(uint32_t, void**);
    yscr__cvtime (*CVDisplayLinkGetNominalOutputVideoRefreshPeriod)(void*);
    void  (*CVDisplayLinkRelease)(void*);
    const void* locked_key;                /* CFSTR("CGSSessionScreenIsLocked") */
    /* EGL, ANGLE's */
    yscr_proc (*eglGetProcAddress)(const char*);
    void* (*eglGetPlatformDisplayEXT)(unsigned, void*, const int32_t*);
    unsigned (*eglInitialize)(void*, int32_t*, int32_t*);
    unsigned (*eglTerminate)(void*);
    const char* (*eglQueryString)(void*, int32_t);
    unsigned (*eglChooseConfig)(void*, const int32_t*, void**, int32_t, int32_t*);
    unsigned (*eglGetConfigAttrib)(void*, void*, int32_t, int32_t*);
    void* (*eglCreateContext)(void*, void*, void*, const int32_t*);
    unsigned (*eglDestroyContext)(void*, void*);
    void* (*eglCreatePbufferSurface)(void*, void*, const int32_t*);
    void* (*eglCreatePbufferFromClientBuffer)(void*, unsigned, void*, void*, const int32_t*);
    unsigned (*eglDestroySurface)(void*, void*);
    unsigned (*eglMakeCurrent)(void*, void*, void*, void*);
    int32_t (*eglGetError)(void);
    unsigned (*eglQueryDisplayAttribEXT)(void*, int32_t, intptr_t*);
    unsigned (*eglQueryDeviceAttribEXT)(void*, int32_t, intptr_t*);
    void* (*eglCreateSync)(void*, unsigned, const intptr_t*);
    unsigned (*eglDestroySync)(void*, void*);
    /* selectors */
    void *retain, *release, *setDevice, *setPixelFormat, *setFramebufferOnly, *setMaxDrawables, *setDisplaySync;
    void *nextDrawable, *texture, *iosurface, *width, *height, *newCommandQueue, *commandBuffer, *encodeWait;
    void *blitEncoder, *copyBufToTex, *copyTexToBuf, *endEncoding, *presentDrawable, *presentAtTime;
    void *addPresented, *presentedTime, *commit, *status, *newSharedEvent, *signaledValue, *newBuffer;
    void *contents, *occlusionState, *styleMask, *waitUntilCompleted, *newTexture, *texDesc;
    void *setUsage, *setStorageMode, *setTimeout;
    void *screen_, *minRefresh, *maxRefresh;
    void *linkWithTarget, *addToRunLoop, *currentRunLoop, *invalidate, *timestamp, *duration, *alloc, *init, *tick;
    yscr__id cls_runloop, cls_target;
    yscr__id cls_texdesc;
    int os14;   /* macOS 14 or later: the project's floor */
} yscr__mac;

/* NSOperatingSystemVersion: three NSIntegers, long on 64-bit macOS */
typedef struct { long major, minor, patch; } yscr__osver;

#define YSCR__MSG(ret, ...) ((ret (*)(__VA_ARGS__))yscr__mac.msg)
static yscr__id yscr__o0(yscr__id o, void* s) { return YSCR__MSG(yscr__id, yscr__id, void*)(o, s); }
static void yscr__v0(yscr__id o, void* s) { YSCR__MSG(void, yscr__id, void*)(o, s); }
static void yscr__vo(yscr__id o, void* s, yscr__id a) { YSCR__MSG(void, yscr__id, void*, yscr__id)(o, s, a); }
static void yscr__vu(yscr__id o, void* s, unsigned long a) { YSCR__MSG(void, yscr__id, void*, unsigned long)(o, s, a); }
static void yscr__vb(yscr__id o, void* s, int a) { YSCR__MSG(void, yscr__id, void*, signed char)(o, s, (signed char)a); }
static unsigned long yscr__u0(yscr__id o, void* s) { return YSCR__MSG(unsigned long, yscr__id, void*)(o, s); }
#define YSCR__MRELEASE(o) do { if (o) { yscr__v0((o), yscr__mac.release); (o) = NULL; } } while (0)

static yscr_proc yscr__mac_sym(void* lib, const char* name) {
    void* p = lib ? dlsym(lib, name) : NULL;
    yscr_proc f;
    memcpy(&f, &p, sizeof f);
    return f;
}

static int yscr__mac_load(const char* angle_dir, char* err, size_t cap) {
    static const char* const libs[4] = {
        "/usr/lib/libobjc.A.dylib",
        "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
        "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics",
        "/System/Library/Frameworks/CoreVideo.framework/CoreVideo" };
    const char* miss = NULL;
    int k;
    if (yscr__mac.state < 0) { yscr__set_error(err, cap, "ysp_screen: %s", yscr__mac.why); return YSCR_ERR_NOT_IMPLEMENTED; }
    if (yscr__mac.state == 0) {
        for (k = 0; k < 4; k++) {
            yscr__mac.lib[k] = dlopen(libs[k], RTLD_LAZY | RTLD_LOCAL);
            if (!yscr__mac.lib[k] && !miss) miss = libs[k];
        }
#define YSCR__F(l, f, n) do { yscr_proc p_ = yscr__mac_sym(yscr__mac.lib[l], n); \
        if (!p_ && !miss) miss = n; memcpy((void*)&yscr__mac.f, &p_, sizeof p_); } while (0)
        yscr__mac.msg = yscr__mac_sym(yscr__mac.lib[0], "objc_msgSend");
        if (!yscr__mac.msg && !miss) miss = "objc_msgSend";
        YSCR__F(0, sel, "sel_registerName");
        YSCR__F(0, cls, "objc_getClass");
        YSCR__F(0, allocClass, "objc_allocateClassPair");
        YSCR__F(0, addMethod, "class_addMethod");
        YSCR__F(0, registerClass, "objc_registerClassPair");
        YSCR__F(1, CFRunLoopRunInMode, "CFRunLoopRunInMode");
        YSCR__F(0, pool_push, "objc_autoreleasePoolPush");
        YSCR__F(0, pool_pop, "objc_autoreleasePoolPop");
        YSCR__F(1, CFRelease, "CFRelease");
        YSCR__F(1, CFDictionaryGetValue, "CFDictionaryGetValue");
        YSCR__F(1, CFBooleanGetValue, "CFBooleanGetValue");
        YSCR__F(1, CFStringCreateWithCString, "CFStringCreateWithCString");
        YSCR__F(2, CGSessionCopyCurrentDictionary, "CGSessionCopyCurrentDictionary");
        YSCR__F(2, CGGetDisplaysWithPoint, "CGGetDisplaysWithPoint");
        YSCR__F(3, CVDisplayLinkCreateWithCGDisplay, "CVDisplayLinkCreateWithCGDisplay");
        YSCR__F(3, CVDisplayLinkGetNominalOutputVideoRefreshPeriod, "CVDisplayLinkGetNominalOutputVideoRefreshPeriod");
        YSCR__F(3, CVDisplayLinkRelease, "CVDisplayLinkRelease");
        {   /* a CFStringRef constant: the value at the symbol */
            void* p = yscr__mac.lib[1] ? dlsym(yscr__mac.lib[1], "kCFRunLoopDefaultMode") : NULL;
            if (p) memcpy((void*)&yscr__mac.cfDefaultMode, p, sizeof(void*));
            else if (!miss) miss = "kCFRunLoopDefaultMode";
            p = yscr__mac.lib[1] ? dlsym(yscr__mac.lib[1], "kCFRunLoopCommonModes") : NULL;
            if (p) memcpy((void*)&yscr__mac.cfCommonModes, p, sizeof(void*));
            else if (!miss) miss = "kCFRunLoopCommonModes";
        }
#undef YSCR__F
        yscr__mac.global_block = dlsym(RTLD_DEFAULT, "_NSConcreteGlobalBlock");
        {
            void* p = dlsym(RTLD_DEFAULT, "pthread_main_np");
            memcpy((void*)&yscr__mac.main_np, &p, sizeof p);
        }
        if (!yscr__mac.global_block && !miss) miss = "_NSConcreteGlobalBlock";
        if (!yscr__mac.main_np && !miss) miss = "pthread_main_np";
        if (miss) {
            yscr__set_error(yscr__mac.why, sizeof yscr__mac.why, "macOS's %s is missing", miss);
            yscr__mac.state = -1;
            yscr__set_error(err, cap, "ysp_screen: %s", yscr__mac.why);
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
#define YSCR__S(f, n) yscr__mac.f = yscr__mac.sel(n)
        YSCR__S(retain, "retain"); YSCR__S(release, "release"); YSCR__S(setDevice, "setDevice:");
        YSCR__S(setPixelFormat, "setPixelFormat:"); YSCR__S(setFramebufferOnly, "setFramebufferOnly:");
        YSCR__S(setMaxDrawables, "setMaximumDrawableCount:"); YSCR__S(setDisplaySync, "setDisplaySyncEnabled:");
        YSCR__S(nextDrawable, "nextDrawable"); YSCR__S(texture, "texture"); YSCR__S(iosurface, "iosurface");
        YSCR__S(width, "width"); YSCR__S(height, "height"); YSCR__S(newCommandQueue, "newCommandQueue");
        YSCR__S(commandBuffer, "commandBuffer"); YSCR__S(encodeWait, "encodeWaitForEvent:value:");
        YSCR__S(blitEncoder, "blitCommandEncoder");
        YSCR__S(copyBufToTex, "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:"
                              "toTexture:destinationSlice:destinationLevel:destinationOrigin:");
        YSCR__S(copyTexToBuf, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
                              "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:");
        YSCR__S(endEncoding, "endEncoding"); YSCR__S(presentDrawable, "presentDrawable:");
        YSCR__S(presentAtTime, "presentDrawable:atTime:"); YSCR__S(addPresented, "addPresentedHandler:");
        YSCR__S(presentedTime, "presentedTime"); YSCR__S(commit, "commit"); YSCR__S(status, "status");
        YSCR__S(newSharedEvent, "newSharedEvent"); YSCR__S(signaledValue, "signaledValue");
        YSCR__S(newBuffer, "newBufferWithLength:options:"); YSCR__S(contents, "contents");
        YSCR__S(occlusionState, "occlusionState"); YSCR__S(styleMask, "styleMask");
        YSCR__S(waitUntilCompleted, "waitUntilCompleted"); YSCR__S(newTexture, "newTextureWithDescriptor:");
        YSCR__S(texDesc, "texture2DDescriptorWithPixelFormat:width:height:mipmapped:");
        YSCR__S(setUsage, "setUsage:"); YSCR__S(setStorageMode, "setStorageMode:");
        YSCR__S(setTimeout, "setAllowsNextDrawableTimeout:");
        YSCR__S(screen_, "screen");
        YSCR__S(minRefresh, "minimumRefreshInterval"); YSCR__S(maxRefresh, "maximumRefreshInterval");
        YSCR__S(linkWithTarget, "displayLinkWithTarget:selector:"); YSCR__S(addToRunLoop, "addToRunLoop:forMode:");
        YSCR__S(currentRunLoop, "currentRunLoop"); YSCR__S(invalidate, "invalidate");
        YSCR__S(timestamp, "timestamp"); YSCR__S(duration, "duration");
        YSCR__S(alloc, "alloc"); YSCR__S(init, "init"); YSCR__S(tick, "yscrTick:");
        yscr__mac.cls_runloop = yscr__mac.cls("NSRunLoop");
#undef YSCR__S
        yscr__mac.cls_texdesc = yscr__mac.cls("MTLTextureDescriptor");
        yscr__mac.locked_key = yscr__mac.CFStringCreateWithCString(NULL, "CGSSessionScreenIsLocked", 0x08000100u);
        {   /* one Foundation call; it reports the real version to a binary
             * built with any SDK, where the ProductVersion plist can say 10.16 */
            yscr__osver v14 = { 14, 0, 0 };
            yscr__id info = yscr__o0(yscr__mac.cls("NSProcessInfo"), yscr__mac.sel("processInfo"));
            yscr__mac.os14 = info && YSCR__MSG(signed char, yscr__id, void*, yscr__osver)(
                                         info, yscr__mac.sel("isOperatingSystemAtLeastVersion:"), v14);
        }
        yscr__mac.state = 1;
    }
    {   /* Test seam, not API: tests/adapt/screen_metal_test.c defines
         * YSCR__MTL_OS_14(&ok) to act as an older system. Checked before
         * ANGLE loads, so an older system gets this message first. */
        int ok = yscr__mac.os14;
#if defined(YSCR__MTL_OS_14)
        YSCR__MTL_OS_14(&ok);
#endif
        if (!ok) {
            yscr__copy(err, cap, "ysp_screen: METAL needs macOS 14 (Sonoma) or later, ysp's floor; "
                       "this system is older. Update macOS.");
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
    }
    if (!yscr__mac.lib[4]) {   /* ANGLE: desc.angle_dir, YSCR_ANGLE_DIR, then the loader's search */
        char path[1024];
        const char* dir = angle_dir && angle_dir[0] ? angle_dir : getenv("YSCR_ANGLE_DIR");
        void* lib = NULL;
        if (dir && dir[0]) {
            snprintf(path, sizeof path, "%s/libEGL.dylib", dir);
            lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        }
        if (!lib && !(angle_dir && angle_dir[0])) lib = dlopen("libEGL.dylib", RTLD_NOW | RTLD_LOCAL);
        if (!lib) {
            yscr__set_error(err, cap, "ysp_screen: ANGLE's libEGL.dylib not found (desc.angle_dir, YSCR_ANGLE_DIR, "
                            "the loader's search path): %s", dlerror());
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
        yscr__mac.lib[4] = lib;
        {
            yscr_proc p = yscr__mac_sym(lib, "eglGetProcAddress");
            memcpy((void*)&yscr__mac.eglGetProcAddress, &p, sizeof p);
        }
        miss = NULL;
#define YSCR__E(f) do { yscr_proc p_ = yscr__mac.eglGetProcAddress ? yscr__mac.eglGetProcAddress(#f) : NULL; \
        if (!p_) p_ = yscr__mac_sym(yscr__mac.lib[4], #f); \
        if (!p_ && !miss) miss = #f; memcpy((void*)&yscr__mac.f, &p_, sizeof p_); } while (0)
        YSCR__E(eglGetPlatformDisplayEXT); YSCR__E(eglInitialize); YSCR__E(eglTerminate); YSCR__E(eglQueryString);
        YSCR__E(eglChooseConfig); YSCR__E(eglGetConfigAttrib); YSCR__E(eglCreateContext); YSCR__E(eglDestroyContext);
        YSCR__E(eglCreatePbufferSurface); YSCR__E(eglCreatePbufferFromClientBuffer); YSCR__E(eglDestroySurface);
        YSCR__E(eglMakeCurrent); YSCR__E(eglGetError); YSCR__E(eglQueryDisplayAttribEXT);
        YSCR__E(eglQueryDeviceAttribEXT); YSCR__E(eglCreateSync); YSCR__E(eglDestroySync);
#undef YSCR__E
        if (miss) {
            yscr__set_error(err, cap, "ysp_screen: the libEGL.dylib found is not ANGLE with EGL 1.5 and the "
                            "device query (%s is missing)", miss);
            yscr__mac.lib[4] = NULL;
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
    }
    return YSCR_OK;
}

/* --- presented handlers: global Blocks over a process-wide slot table ----- */
#define YSCR__MTL_SLOTS   64
#define YSCR__SLOT_FREE   0
#define YSCR__SLOT_ARMED  1
#define YSCR__SLOT_FIRED  2
#define YSCR__SLOT_ORPHAN 3   /* armed when its screen closed               */

typedef struct yscr__mtl_slot {
    volatile int32_t state;
    int32_t          reserved_;
    volatile int64_t presented;   /* mach ns; 0 = not shown                  */
} yscr__mtl_slot;

/* The Block ABI's literal and descriptor (clang's Block-ABI-Apple), with
 * the slot number after the standard fields. IS_GLOBAL (1 << 28) makes
 * Block_copy and Block_release no-ops; HAS_SIGNATURE (1 << 30) carries
 * the type, void (^)(id<MTLDrawable>). */
typedef struct yscr__mtl_block {
    void*       isa;
    int32_t     flags, reserved;
    void      (*invoke)(void*, yscr__id);
    const void* descriptor;
    int32_t     slot;
} yscr__mtl_block;

typedef struct yscr__mtl_block_desc {
    unsigned long reserved, size;
    const char*   signature;
} yscr__mtl_block_desc;

static yscr__mtl_slot  yscr__mtl_tab[YSCR__MTL_SLOTS];
static yscr__mtl_block yscr__mtl_blk[YSCR__MTL_SLOTS];
static const yscr__mtl_block_desc yscr__mtl_bdesc = { 0, sizeof(yscr__mtl_block), "v16@?0@8" };

/* Metal's thread, after the drawable was shown or dropped: the time, then
 * the state; a slot whose screen closed goes back to the table. Touches no
 * screen. */
static void yscr__mtl_presented(void* blk, yscr__id drawable) {
    int32_t k = ((yscr__mtl_block*)blk)->slot;
    yscr__mtl_slot* sl = &yscr__mtl_tab[k];
    double t = YSCR__MSG(double, yscr__id, void*)(drawable, yscr__mac.presentedTime);
    yscr__a_store64(&sl->presented, t > 0 ? (int64_t)llround(t * 1e9) : 0);
    if (!yscr__a_cas(&sl->state, YSCR__SLOT_ARMED, YSCR__SLOT_FIRED)) yscr__a_store(&sl->state, YSCR__SLOT_FREE);
}

static int yscr__mtl_slot_take(void) {
    int k;
    for (k = 0; k < YSCR__MTL_SLOTS; k++) {
        if (yscr__a_cas(&yscr__mtl_tab[k].state, YSCR__SLOT_FREE, YSCR__SLOT_ARMED)) {
            yscr__mtl_block* b = &yscr__mtl_blk[k];
            yscr__a_store64(&yscr__mtl_tab[k].presented, 0);
            b->isa = yscr__mac.global_block;
            b->flags = (int32_t)((1u << 28) | (1u << 30));
            b->reserved = 0;
            b->invoke = yscr__mtl_presented;
            b->descriptor = &yscr__mtl_bdesc;
            b->slot = k;
            return k;
        }
    }
    return -1;
}

/* --- the NSEvent monitor (INPUT, macOS) --------------------------------------
 * One local monitor for the process, installed by the first METAL open and
 * removed by the last close. Its handler runs on the main thread inside
 * SDL's pump, before or after SDL takes the same event, and only writes a
 * fixed ring: no allocation per event. It returns the event, so SDL still
 * gets it. yscr_event_input() can run on another thread: it copies an entry
 * and takes it only when its seq was the same before and after. */
#define YSCR__NSM_MASK ((1ull << 1) | (1ull << 2) | (1ull << 3) | (1ull << 4) | (1ull << 10) | (1ull << 11) | \
                        (1ull << 12) | (1ull << 25) | (1ull << 26))   /* buttons, keys, flags changed */

typedef struct yscr__nsm_block {
    void*       isa;
    int32_t     flags, reserved;
    yscr__id  (*invoke)(void*, yscr__id);
    const void* descriptor;
} yscr__nsm_block;

/* NSEvent* (^)(NSEvent*): a global Block, as the presented handler's */
static const yscr__mtl_block_desc yscr__nsm_bdesc = { 0, sizeof(yscr__nsm_block), "@16@?0@8" };

static struct {
    yscr__nsev      ring[YSCR__NSM_N];
    volatile int32_t head;          /* the newest seq written             */
    uint32_t        written;        /* the writer's count (main thread)   */
    int32_t         users;          /* METAL screens open                 */
    yscr__id        monitor;        /* +[NSEvent addLocalMonitor...]'s    */
    yscr__nsm_block block;          /* static: alive as long as the process */
    void           *sel_type, *sel_timestamp, *sel_key_code;
    int64_t         mach_off;       /* ysp_rt minus mach ns, at install   */
    yscr__nsm_state st;             /* the reader's                       */
} yscr__nsm;

static yscr__id yscr__nsm_handler(void* blk, yscr__id event) {
    unsigned long type;
    int cls;
    (void)blk;
    if (!event) return event;
    type = yscr__u0(event, yscr__nsm.sel_type);
    cls = yscr__nsm_ns_class(type, type == 12 ? (unsigned)YSCR__MSG(unsigned short, yscr__id, void*)(
                                                    event, yscr__nsm.sel_key_code) : 0u);
    if (cls >= 0) {
        uint32_t seq = ++yscr__nsm.written;
        yscr__nsev* e = &yscr__nsm.ring[seq & (YSCR__NSM_N - 1)];
        double t = YSCR__MSG(double, yscr__id, void*)(event, yscr__nsm.sel_timestamp);
        yscr__a_store(&e->seq, 0);
        e->t_ns = (int64_t)(uint64_t)(t * 1000000000.0);   /* as SDL rounds it */
        e->cls = (uint8_t)cls;
        yscr__a_store(&e->seq, (int32_t)seq);
        yscr__a_store(&yscr__nsm.head, (int32_t)seq);
    }
    return event;
}

/* On the main thread, in open(); 0 when the monitor could not be made
 * (then keys and buttons keep SDL's stamps, caps.os_input_stamps false). */
static int yscr__nsm_hold(int64_t mach_off) {
    yscr__id cls;
    void* pool;
    if (yscr__nsm.users++ > 0) return 1;
    cls = yscr__mac.cls("NSEvent");
    if (!cls || !yscr__mac.global_block) { yscr__nsm.users = 0; return 0; }
    yscr__nsm.sel_type = yscr__mac.sel("type");
    yscr__nsm.sel_timestamp = yscr__mac.sel("timestamp");
    yscr__nsm.sel_key_code = yscr__mac.sel("keyCode");
    yscr__nsm.block.isa = yscr__mac.global_block;
    yscr__nsm.block.flags = (int32_t)((1u << 28) | (1u << 30));   /* IS_GLOBAL, HAS_SIGNATURE */
    yscr__nsm.block.reserved = 0;
    yscr__nsm.block.invoke = yscr__nsm_handler;
    yscr__nsm.block.descriptor = &yscr__nsm_bdesc;
    /* ysp/rt.h reads mach time from v0.10.0, converted as here: an offset
     * from the correlation would only add its noise (20 ns, bracket 42 ns) */
#if YRT_VERSION_MAJOR > 0 || YRT_VERSION_MINOR >= 10
    (void)mach_off;
    yscr__nsm.mach_off = 0;
#else
    yscr__nsm.mach_off = mach_off;
#endif
    memset(&yscr__nsm.st, 0, sizeof yscr__nsm.st);
    pool = yscr__mac.pool_push();
    yscr__nsm.monitor = YSCR__MSG(yscr__id, yscr__id, void*, unsigned long long, void*)(
        cls, yscr__mac.sel("addLocalMonitorForEventsMatchingMask:handler:"), YSCR__NSM_MASK, &yscr__nsm.block);
    if (yscr__nsm.monitor) yscr__v0(yscr__nsm.monitor, yscr__mac.retain);
    yscr__mac.pool_pop(pool);
    if (!yscr__nsm.monitor) { yscr__nsm.users = 0; return 0; }
    return 1;
}

static void yscr__nsm_release(void) {
    void* pool;
    if (yscr__nsm.users <= 0 || --yscr__nsm.users > 0) return;
    pool = yscr__mac.pool_push();
    if (yscr__nsm.monitor)
        yscr__vo(yscr__mac.cls("NSEvent"), yscr__mac.sel("removeMonitor:"), yscr__nsm.monitor);
    YSCR__MRELEASE(yscr__nsm.monitor);
    yscr__mac.pool_pop(pool);
}

/* --- the presenter's state --------------------------------------------------- */
#define YSCR__MTL_CACHE   6     /* pbuffers, one per drawable IOSurface      */
#define YSCR__MTL_ARMED   8
#define YSCR__MTL_REGIONS 3     /* staging regions: more than frames in flight */
#define YSCR__MTL_STAGE   65536 /* 32-bit pixels per staging region          */
#define YSCR__MTL_RB      8192  /* 32-bit pixels read back per present       */

typedef struct yscr__mtl {
    void*     win;               /* SDL_Window*                               */
    void*     view;              /* SDL_MetalView                             */
    yscr__id  nswin, layer, device, queue, event, staging, readback;
    yscr__id  drawable, tex;     /* acquire() to present()                    */
    yscr__id  rb_cb;             /* the command buffer of the pending read-back */
    void     *dpy, *ctx, *cfg, *dummy, *surf;
    void*     key[YSCR__MTL_CACHE];
    void*     pb[YSCR__MTL_CACHE];
    int64_t   used[YSCR__MTL_CACHE];
    yscr__glFlush_fn flush;
    int32_t   slot[YSCR__MTL_ARMED];
    uint64_t  slot_id[YSCR__MTL_ARMED];
    int64_t   slot_target[YSCR__MTL_ARMED];
    int32_t   n_slot;
    uint64_t  lost_id[4];        /* presents with no handler: not shown or not known */
    int32_t   lost_hidden[4];
    int32_t   n_lost;
    uint64_t  rb_id;             /* the present whose codes were copied        */
    const yscr_code_draw* rb_codes;
    int32_t   rb_n, rb_region;
    uint32_t* checked;
    uint32_t* failed;
    int64_t   period_ns, mach_off, corr_t, corr_w, t0, use;
    int32_t   w, h, bits10, region, bind_target;
    int32_t   kind, locked, hidden;
    int64_t   min_iv_ns, max_iv_ns; /* NSScreen's refresh intervals at open; 0 = n/a */
    int32_t   period_src;          /* YSCR__MTL_SRC_*                         */
    int64_t   hidden_t;
    uint32_t  not_shown, no_drawable, no_slot, sync_failed, pbuffers, late_handlers, held_far;
    int32_t   nsm_held;            /* this screen holds the NSEvent monitor   */
    char      angle[48];
} yscr__mtl;

typedef char yscr__mtl_fits[sizeof(yscr__mtl) <= sizeof(((yscr_screen*)0)->backend_mem) ? 1 : -1];

static int64_t yscr__mtl_secs(double t) { return t > 0 ? (int64_t)llround(t * 1e9) : 0; }

/* mach ticks in ns (IOHIDValueGetTimeStamp gives ticks) */
static uint64_t yscr__mach_ns(uint64_t t) {
    static uint32_t num, den;
    if (!den) {
        mach_timebase_info_data_t tb;
        mach_timebase_info(&tb);
        num = tb.numer; den = tb.denom;
    }
    return (t / den) * num + (t % den) * num / den;
}

static uint64_t yscr__mach_read(void) { return yscr__mach_ns(mach_absolute_time()); }

/* The ysp_rt time of mach ns: identical from ysp/rt.h v0.10.0 on (the
 * offset is then 0 to the bracket); before, CLOCK_MONOTONIC, which counts
 * sleep and is slewed, so the offset is measured again every 10 s. */
static void yscr__mtl_correlate(yscr__mtl* m) {
    yrt_corr_desc d;
    yrt_corr c;
    memset(&d, 0, sizeof d);
    d.read = yscr__mach_read;
    if (yrt_correlate(&d, &c) > 0) {
        m->mach_off = c.rt_ns - (int64_t)c.other;
        m->corr_w = c.width_ns;
    }
    m->corr_t = yscr__now();
}

/* The window can be seen: not hidden, and the session not locked. */
static int yscr__mtl_hidden(yscr__mtl* m) {
    int hidden = 0;
    int64_t now = yscr__now();
    if (now - m->hidden_t < 500000000 && m->hidden_t) return m->hidden;   /* asked at most twice a second */
    if (m->nswin && !(yscr__u0(m->nswin, yscr__mac.occlusionState) & YSCR__NS_VISIBLE)) hidden = 1;
    if (yscr__mac.CGSessionCopyCurrentDictionary) {
        const void* d = yscr__mac.CGSessionCopyCurrentDictionary();
        if (d) {
            const void* v = yscr__mac.locked_key ? yscr__mac.CFDictionaryGetValue(d, yscr__mac.locked_key) : NULL;
            m->locked = v && yscr__mac.CFBooleanGetValue(v);
            yscr__mac.CFRelease(d);
            if (m->locked) hidden = 1;
        }
    }
    m->hidden = hidden;
    m->hidden_t = now;
    return hidden;
}

static int yscr__mtl_kind_now(yscr__mtl* m) {
    if (m->nswin && (yscr__u0(m->nswin, yscr__mac.styleMask) & YSCR__NS_FULLSCREEN)) return YSCR__MTL_KIND_SPACE;
    if (m->win && (SDL_GetWindowFlags((SDL_Window*)m->win) & SDL_WINDOW_FULLSCREEN)) return YSCR__MTL_KIND_FULLSCREEN;
    return YSCR__MTL_KIND_WINDOW;
}

/* A pbuffer on the drawable's IOSurface, made once per IOSurface: the layer
 * cycles 3 or 4 of them (measured). */
static void* yscr__mtl_pbuffer(yscr__mtl* m, void* ios, int w, int h) {
    int k, old = 0;
    int32_t a[16];
    for (k = 0; k < YSCR__MTL_CACHE; k++)
        if (m->key[k] == ios && m->pb[k]) { m->used[k] = ++m->use; return m->pb[k]; }
    for (k = 1; k < YSCR__MTL_CACHE; k++) if (m->used[k] < m->used[old]) old = k;
    if (m->pb[old]) {
        if (m->surf == m->pb[old]) {
            yscr__mac.eglMakeCurrent(m->dpy, m->dummy, m->dummy, m->ctx);
            m->surf = m->dummy;
        }
        yscr__mac.eglDestroySurface(m->dpy, m->pb[old]);
    }
    a[0] = YSCR__EGL_WIDTH; a[1] = w; a[2] = YSCR__EGL_HEIGHT; a[3] = h;
    a[4] = YSCR__EGL_IOSURFACE_PLANE; a[5] = 0;
    a[6] = YSCR__EGL_TEXTURE_TARGET; a[7] = m->bind_target;
    a[8] = YSCR__EGL_TEXTURE_INTERNAL_FMT; a[9] = m->bits10 ? YSCR__GL_RGB10_A2 : YSCR__GL_BGRA_EXT;
    a[10] = YSCR__EGL_TEXTURE_FORMAT; a[11] = YSCR__EGL_TEXTURE_RGBA;
    a[12] = YSCR__EGL_TEXTURE_TYPE; a[13] = m->bits10 ? YSCR__GL_UINT_2_10_10_10_REV : YSCR__GL_UNSIGNED_BYTE;
    a[14] = YSCR__EGL_NONE;
    m->pb[old] = yscr__mac.eglCreatePbufferFromClientBuffer(m->dpy, YSCR__EGL_IOSURFACE, ios, m->cfg, a);
    m->key[old] = m->pb[old] ? ios : NULL;
    m->used[old] = ++m->use;
    if (m->pb[old]) m->pbuffers++;
    return m->pb[old];
}

static void yscr__mtl_close(void* vctx);
static void yscr__mtl_rb_check(yscr__mtl* m);

/* The code self test: every value of every channel, in the layer's format,
 * through the blits a present makes, into a 256 x 2 texture and back. */
static int yscr__mtl_selftest(yscr__mtl* m) {
    yscr__id desc, tex, cb, blit;
    yscr__mtl_size sz;
    yscr__mtl_origin o;
    uint32_t* src;
    const uint32_t* back;
    void* pool = yscr__mac.pool_push();
    int i, bad = 0;
    unsigned long fmt = m->bits10 ? YSCR__MTL_BGR10A2 : YSCR__MTL_BGRA8;
    desc = yscr__mac.cls_texdesc ? YSCR__MSG(yscr__id, yscr__id, void*, unsigned long, unsigned long, unsigned long, signed char)(
               yscr__mac.cls_texdesc, yscr__mac.texDesc, fmt, 256ul, 2ul, (signed char)0) : NULL;
    if (!desc) { yscr__mac.pool_pop(pool); return -1; }
    yscr__vu(desc, yscr__mac.setUsage, 5ul);        /* ShaderRead | RenderTarget */
    yscr__vu(desc, yscr__mac.setStorageMode, 2ul);  /* Private                   */
    tex = YSCR__MSG(yscr__id, yscr__id, void*, yscr__id)(m->device, yscr__mac.newTexture, desc);
    if (!tex) { yscr__mac.pool_pop(pool); return -1; }
    src = (uint32_t*)yscr__o0(m->staging, yscr__mac.contents);
    for (i = 0; i < 256; i++) {
        uint32_t v = (uint32_t)i | ((uint32_t)(255 - i) << 8) | ((uint32_t)((i * 37 + 11) & 255) << 16);
        src[i] = src[256 + i] = yscr__mtl_pixel(v, m->bits10);
    }
    cb = yscr__o0(m->queue, yscr__mac.commandBuffer);
    blit = yscr__o0(cb, yscr__mac.blitEncoder);
    sz.w = 256; sz.h = 2; sz.d = 1;
    o.x = 0; o.y = 0; o.z = 0;
    YSCR__MSG(void, yscr__id, void*, yscr__id, unsigned long, unsigned long, unsigned long, yscr__mtl_size, yscr__id,
              unsigned long, unsigned long, yscr__mtl_origin)(blit, yscr__mac.copyBufToTex, m->staging, 0ul, 1024ul, 2048ul,
              sz, tex, 0ul, 0ul, o);
    YSCR__MSG(void, yscr__id, void*, yscr__id, unsigned long, unsigned long, yscr__mtl_origin, yscr__mtl_size, yscr__id,
              unsigned long, unsigned long, unsigned long)(blit, yscr__mac.copyTexToBuf, tex, 0ul, 0ul, o, sz, m->readback,
              0ul, 1024ul, 2048ul);
    yscr__v0(blit, yscr__mac.endEncoding);
    yscr__v0(cb, yscr__mac.commit);
    yscr__v0(cb, yscr__mac.waitUntilCompleted);
    back = (const uint32_t*)yscr__o0(m->readback, yscr__mac.contents);
    for (i = 0; i < 512; i++) {
        uint32_t v = (uint32_t)(i & 255) | ((uint32_t)(255 - (i & 255)) << 8) | ((uint32_t)(((i & 255) * 37 + 11) & 255) << 16);
        if (yscr__mtl_code_of(back[i], m->bits10) != v) bad++;
    }
    yscr__v0(tex, yscr__mac.release);
    yscr__mac.pool_pop(pool);
    return bad ? -1 : 1;
}

/* The period's source, for the describe line. */
#define YSCR__MTL_SRC_LINK  1   /* CADisplayLink's timestamps                     */
#define YSCR__MTL_SRC_CV    2   /* CVDisplayLink's nominal period: no CADisplayLink callback */
#define YSCR__MTL_SRC_MODE  3   /* the mode's rate, a rounded label: no display link at all */
#define YSCR__MTL_SRC_CV_GRID 4 /* CVDisplayLink's: CADisplayLink's steps off its duration */
static const char* const yscr__mtl_src_name[5] = { "default", "cadisplaylink", "cvdisplaylink-no-callback",
                                                   "mode-no-display-link", "cvdisplaylink-link-off-grid" };

/* CADisplayLink's callbacks at open: open() runs on the main thread, and
 * nothing else reads these, so a plain state is enough. */
#define YSCR__MTL_LINK_N 6
static int64_t yscr__mtl_link_ts[YSCR__MTL_LINK_N];
static int     yscr__mtl_link_n;
static double  yscr__mtl_link_dur;

static void yscr__mtl_link_tick(yscr__id self, void* cmd, yscr__id link) {
    (void)self; (void)cmd;
    if (yscr__mtl_link_n < YSCR__MTL_LINK_N) {
        yscr__mtl_link_ts[yscr__mtl_link_n++] = yscr__mtl_secs(YSCR__MSG(double, yscr__id, void*)(link, yscr__mac.timestamp));
        yscr__mtl_link_dur = YSCR__MSG(double, yscr__id, void*)(link, yscr__mac.duration);
    }
}

/* The period from CADisplayLink, or 0. There is no
 * read without a callback: before its first callback the link's duration,
 * timestamp and targetTimestamp are 0, and duration alone is the nominal
 * timing (above). The callbacks come through the main run loop, and open()
 * runs on the main thread, so it adds the link in the common modes (as the
 * probe did when it measured them) and runs the run loop in its default
 * mode in 10 ms steps, pumping SDL's events as the probe's loop did (they
 * stay in SDL's queue for begin()), for up to YSCR__MTL_LINK_N callbacks or
 * 250 ms, then invalidates the link. Nothing waits on another thread, so it
 * cannot deadlock against SDL's pump: SDL's pump is this thread. The 6
 * callbacks came within 86 to 141 ms of the link's start (first and second
 * opens, 2026-11-05). With fewer than 3 callbacks in 250 ms the caller
 * falls back to CVDisplayLink:
 * a display asleep gave CADisplayLink no callback at all (0 in 2 s, while
 * CVDisplayLink went on, 2026-11-05). Test seam, not API:
 * tests/adapt/screen_metal_test.c defines YSCR__MTL_LINK_TIMESTAMPS(ts, n,
 * duration) to replace the callbacks' timestamps (mach ns), their count
 * and the duration (s). */
static int64_t yscr__mtl_link_read(yscr__mtl* m) {
    yscr__id target, link, loop;
    int64_t end;
    void* pool;
    yscr__mtl_link_n = 0;
    yscr__mtl_link_dur = 0;
    if (!m->view || !yscr__mac.allocClass || !yscr__mac.CFRunLoopRunInMode || !yscr__mac.cfDefaultMode ||
        !yscr__mac.cfCommonModes)
        return 0;
    if (!yscr__mac.cls_target) {   /* the callback's object: a class made once per process */
        yscr__id c = yscr__mac.cls("YSCRLinkTarget");
        if (!c) {
            yscr_proc imp;
            void (*f)(yscr__id, void*, yscr__id) = yscr__mtl_link_tick;
            memcpy(&imp, &f, sizeof imp);
            c = yscr__mac.allocClass(yscr__mac.cls("NSObject"), "YSCRLinkTarget", 0);
            if (!c) return 0;
            yscr__mac.addMethod(c, yscr__mac.tick, imp, "v@:@");
            yscr__mac.registerClass(c);
        }
        yscr__mac.cls_target = c;
    }
    pool = yscr__mac.pool_push();
    target = yscr__o0(yscr__o0(yscr__mac.cls_target, yscr__mac.alloc), yscr__mac.init);
    link = YSCR__MSG(yscr__id, yscr__id, void*, yscr__id, void*)((yscr__id)m->view, yscr__mac.linkWithTarget, target,
                                                                    yscr__mac.tick);
    loop = yscr__o0(yscr__mac.cls_runloop, yscr__mac.currentRunLoop);
    if (link && loop) {
        YSCR__MSG(void, yscr__id, void*, yscr__id, const void*)(link, yscr__mac.addToRunLoop, loop, yscr__mac.cfCommonModes);
        end = yscr__now() + 250000000;
        while (yscr__mtl_link_n < YSCR__MTL_LINK_N && yscr__now() < end) {
            SDL_PumpEvents();
            yscr__mac.CFRunLoopRunInMode(yscr__mac.cfDefaultMode, 0.01, 1);
        }
        yscr__v0(link, yscr__mac.invalidate);
    }
    if (target) yscr__v0(target, yscr__mac.release);
    yscr__mac.pool_pop(pool);
#if defined(YSCR__MTL_LINK_TIMESTAMPS)
    YSCR__MTL_LINK_TIMESTAMPS(yscr__mtl_link_ts, &yscr__mtl_link_n, &yscr__mtl_link_dur);
#endif
    return yscr__mtl_link_period(yscr__mtl_link_ts, yscr__mtl_link_n, yscr__mtl_secs(yscr__mtl_link_dur));
}

/* NSScreen's refresh intervals for the window's screen. Test seam, not API:
 * tests/adapt/screen_metal_test.c defines YSCR__MTL_SCREEN_INTERVALS(m,
 * min, max) to set them, as a ProMotion panel in its variable mode would. */
static void yscr__mtl_intervals(yscr__mtl* m, int64_t* min_ns, int64_t* max_ns) {
    yscr__id screen = m->nswin ? yscr__o0(m->nswin, yscr__mac.screen_) : NULL;
    *min_ns = *max_ns = 0;
    if (screen) {
        *min_ns = yscr__mtl_secs(YSCR__MSG(double, yscr__id, void*)(screen, yscr__mac.minRefresh));
        *max_ns = yscr__mtl_secs(YSCR__MSG(double, yscr__id, void*)(screen, yscr__mac.maxRefresh));
    }
#if defined(YSCR__MTL_SCREEN_INTERVALS)
    YSCR__MTL_SCREEN_INTERVALS(m, min_ns, max_ns);
#endif
}

static int yscr__mtl_open(void* vctx, const yscr_presenter_open* in, yscr_caps* caps, char* err, size_t err_cap) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    int32_t a[16];
    intptr_t edev = 0, emtl = 0;
    int32_t maj = 0, min = 0, n = 0;
    const char* ext;
    int rc;
    memset(m, 0, sizeof *m);
    if ((rc = yscr__mac_load(in->angle_dir, err, err_cap)) < 0) return rc;
    if (!yscr__mac.main_np()) {
        yscr__set_error(err, err_cap, "ysp_screen: METAL: open() and the frame loop run on the process's main "
                        "thread on macOS (Cocoa's windows, SDL's video)");
        return YSCR_ERR_ARG;
    }
    if (!in->window) { yscr__copy(err, err_cap, "ysp_screen: METAL needs a window"); return YSCR_ERR_ARG; }
    m->win = in->window;
    m->bits10 = in->color_depth == 10;
    m->checked = in->code_checked;
    m->failed = in->code_failed;
    m->nswin = (yscr__id)SDL_GetPointerProperty(SDL_GetWindowProperties((SDL_Window*)m->win),
                                                SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
    /* A variable mode is refused, as desc.vrr is (VARIABLE REFRESH): the
     * core's grid would be wrong for every flip and nothing would flag it
     * (a ProMotion panel varies the interval itself; Psychtoolbox's users
     * on 120 Hz ProMotion MacBooks missed 341 to 401 of 600 deadlines). */
    yscr__mtl_intervals(m, &m->min_iv_ns, &m->max_iv_ns);
    if (yscr__mtl_variable(m->min_iv_ns, m->max_iv_ns)) {
        yscr__mtl_vrr_message(err, err_cap, m->min_iv_ns, m->max_iv_ns);
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    /* ANGLE's Metal display: asked by name, because this ANGLE's default
     * back end on macOS is OpenGL (measured) */
    a[0] = YSCR__EGL_PLATFORM_ANGLE_TYPE; a[1] = YSCR__EGL_PLATFORM_METAL; a[2] = YSCR__EGL_NONE;
    m->dpy = yscr__mac.eglGetPlatformDisplayEXT(YSCR__EGL_PLATFORM_ANGLE, NULL, a);
    if (!m->dpy || !yscr__mac.eglInitialize(m->dpy, &maj, &min)) {
        yscr__set_error(err, err_cap, "ysp_screen: ANGLE's Metal display did not initialize (EGL 0x%x)",
                        yscr__mac.eglGetError());
        m->dpy = NULL;
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    ext = yscr__mac.eglQueryString(m->dpy, YSCR__EGL_EXTENSIONS);
    if (!ext || !strstr(ext, "EGL_ANGLE_iosurface_client_buffer") || !strstr(ext, "EGL_ANGLE_metal_shared_event_sync")) {
        yscr__copy(err, err_cap, "ysp_screen: this ANGLE's Metal display lacks EGL_ANGLE_iosurface_client_buffer "
                   "or EGL_ANGLE_metal_shared_event_sync");
        yscr__mtl_close(m);
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    if (!yscr__mac.eglQueryDisplayAttribEXT(m->dpy, YSCR__EGL_DEVICE_EXT, &edev) || !edev ||
        !yscr__mac.eglQueryDeviceAttribEXT((void*)edev, YSCR__EGL_METAL_DEVICE, &emtl) || !emtl) {
        yscr__copy(err, err_cap, "ysp_screen: ANGLE did not give its MTLDevice (EGL_ANGLE_device_metal)");
        yscr__mtl_close(m);
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    m->device = (yscr__id)emtl;
    yscr__v0(m->device, yscr__mac.retain);
    /* the layer: on ANGLE's device, so one device serves both queues */
    m->view = SDL_Metal_CreateView((SDL_Window*)m->win);
    m->layer = m->view ? (yscr__id)SDL_Metal_GetLayer(m->view) : NULL;
    if (!m->layer) {
        yscr__set_error(err, err_cap, "ysp_screen: SDL_Metal_CreateView: %s", SDL_GetError());
        yscr__mtl_close(m);
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    yscr__vo(m->layer, yscr__mac.setDevice, m->device);
    yscr__vu(m->layer, yscr__mac.setPixelFormat, m->bits10 ? YSCR__MTL_BGR10A2 : YSCR__MTL_BGRA8);
    yscr__vb(m->layer, yscr__mac.setFramebufferOnly, 0);   /* the patch, codes and read-back are blits */
    /* No color matching (v0.16.0): the layer came tagged sRGB (read at
     * open on the M27Q, SDL 3.4.0), so ColorSync converted every value from
     * sRGB to the display's profile; nil means "no colormatching occurs"
     * (CAMetalLayer.h), so a code value and a stimulus value reach the
     * display as drawn, as on Windows' SDR path. */
    YSCR__MSG(void, yscr__id, void*, void*)(m->layer, yscr__mac.sel("setColorspace:"), NULL);
    yscr__vu(m->layer, yscr__mac.setMaxDrawables, YSCR__MTL_DRAWABLES);
    yscr__vb(m->layer, yscr__mac.setDisplaySync, 1);
    yscr__vb(m->layer, yscr__mac.setTimeout, 1);   /* nextDrawable gives up after 1 s */
    m->queue = yscr__o0(m->device, yscr__mac.newCommandQueue);
    m->event = yscr__o0(m->device, yscr__mac.newSharedEvent);
    m->staging = YSCR__MSG(yscr__id, yscr__id, void*, unsigned long, unsigned long)(
        m->device, yscr__mac.newBuffer, (unsigned long)YSCR__MTL_REGIONS * YSCR__MTL_STAGE * 4ul, 0ul);
    m->readback = YSCR__MSG(yscr__id, yscr__id, void*, unsigned long, unsigned long)(
        m->device, yscr__mac.newBuffer, (unsigned long)YSCR__MTL_RB * 4ul, 0ul);
    if (!m->queue || !m->event || !m->staging || !m->readback) {
        yscr__copy(err, err_cap, "ysp_screen: Metal: the command queue, shared event or buffers were not made");
        yscr__mtl_close(m);
        return YSCR_ERR_LOST;
    }
    /* GL ES 3.0 on an RGBA8 config: a pbuffer's format is the IOSurface's,
     * so 10 bits need no 10-bit config (ANGLE's Metal display has none) */
    a[0] = YSCR__EGL_RED_SIZE; a[1] = 8; a[2] = YSCR__EGL_GREEN_SIZE; a[3] = 8; a[4] = YSCR__EGL_BLUE_SIZE; a[5] = 8;
    a[6] = YSCR__EGL_ALPHA_SIZE; a[7] = 8; a[8] = YSCR__EGL_SURFACE_TYPE; a[9] = YSCR__EGL_PBUFFER_BIT;
    a[10] = YSCR__EGL_RENDERABLE_TYPE; a[11] = YSCR__EGL_OPENGL_ES3_BIT; a[12] = YSCR__EGL_NONE;
    if (!yscr__mac.eglChooseConfig(m->dpy, a, &m->cfg, 1, &n) || n < 1) {
        yscr__copy(err, err_cap, "ysp_screen: ANGLE's Metal display has no RGBA8 ES 3 pbuffer config");
        yscr__mtl_close(m);
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    m->bind_target = YSCR__EGL_TEXTURE_2D;
    yscr__mac.eglGetConfigAttrib(m->dpy, m->cfg, YSCR__EGL_BIND_TARGET, &m->bind_target);
    a[0] = YSCR__EGL_CONTEXT_MAJOR; a[1] = 3; a[2] = YSCR__EGL_CONTEXT_MINOR; a[3] = 0; a[4] = YSCR__EGL_NONE;
    m->ctx = yscr__mac.eglCreateContext(m->dpy, m->cfg, NULL, a);
    a[0] = YSCR__EGL_WIDTH; a[1] = 1; a[2] = YSCR__EGL_HEIGHT; a[3] = 1; a[4] = YSCR__EGL_NONE;
    m->dummy = m->ctx ? yscr__mac.eglCreatePbufferSurface(m->dpy, m->cfg, a) : NULL;
    if (!m->ctx || !m->dummy || !yscr__mac.eglMakeCurrent(m->dpy, m->dummy, m->dummy, m->ctx)) {
        yscr__set_error(err, err_cap, "ysp_screen: ES 3.0 context on ANGLE's Metal display failed (EGL 0x%x)",
                        yscr__mac.eglGetError());
        yscr__mtl_close(m);
        return YSCR_ERR_LOST;
    }
    m->surf = m->dummy;
    {
        yscr_proc p = yscr__mac.eglGetProcAddress("glFlush");
        yscr__glGetString_fn gs;
        yscr_proc q = yscr__mac.eglGetProcAddress("glGetString");
        memcpy((void*)&m->flush, &p, sizeof p);
        memcpy((void*)&gs, &q, sizeof q);
        if (gs) {
            const char* v = (const char*)gs(YSCR__GL_VERSION);
            const char* an = v ? strstr(v, "ANGLE ") : NULL;
            yscr__copy(m->angle, sizeof m->angle, an ? an + 6 : (v ? v : "?"));
            {   /* "2.1 git hash: unknown hash)" to "2.1/unknown hash", as on Windows */
                char* x = strstr(m->angle, " git hash: ");
                if (x) { memmove(x + 1, x + 11, strlen(x + 11) + 1); *x = '/'; }
                x = strchr(m->angle, ')');
                if (x) *x = '\0';
                for (x = m->angle; *x; x++) if (*x == ' ') *x = '-';   /* one word in the describe line */
            }
        }
    }
    /* the period: CADisplayLink's timestamps; with no callback, which a
     * display asleep gives, CVDisplayLink's nominal timing. CVDisplayLink is
     * deprecated in macOS 15 and kept for that case only, because it is the
     * one source measured right asleep (2026-11-05, the M27Q asleep:
     * CADisplayLink 0 callbacks in 1 s; CAMetalDisplayLink 59 updates in 1 s
     * on a 16666667 ns grid, a 60 Hz default unrelated to the display's
     * 16680375, 0.8 ms/s off; CVDisplayLink's nominal 16680417 ns, 2.5 ppm
     * off). Then the mode's rate. The flips then refine it. */
    m->period_ns = yscr__mtl_link_read(m);
    if (m->period_ns > 0) {
        m->period_src = YSCR__MTL_SRC_LINK;
        caps->mode.refresh_num = 1000000000;
        caps->mode.refresh_den = (int32_t)(m->period_ns > 0x7fffffff ? 0x7fffffff : m->period_ns);
    } else {
        int x = 0, y = 0, w = 0, h = 0;
        uint32_t ids[4], nd = 0;
        yscr__cgpoint c;
        void* link = NULL;
        SDL_GetWindowPosition((SDL_Window*)m->win, &x, &y);
        SDL_GetWindowSize((SDL_Window*)m->win, &w, &h);
        c.x = x + w / 2.0; c.y = y + h / 2.0;
        if (yscr__mac.CGGetDisplaysWithPoint(c, 4, ids, &nd) == 0 && nd > 0 &&
            yscr__mac.CVDisplayLinkCreateWithCGDisplay(ids[0], &link) == 0 && link) {
            yscr__cvtime t = yscr__mac.CVDisplayLinkGetNominalOutputVideoRefreshPeriod(link);
            m->period_ns = yscr__mtl_period(t.value, t.scale);
            if (m->period_ns > 0) m->period_src = yscr__mtl_link_n >= 3 ? YSCR__MTL_SRC_CV_GRID : YSCR__MTL_SRC_CV;
            if (m->period_ns > 0 && t.value <= 0x7fffffff && t.scale > 0) {
                caps->mode.refresh_num = t.scale;
                caps->mode.refresh_den = (int32_t)t.value;
            }
            yscr__mac.CVDisplayLinkRelease(link);
        }
    }
    if (m->period_ns <= 0 && in->mode && in->mode->period_ns > 0) {
        m->period_ns = in->mode->period_ns;
        m->period_src = YSCR__MTL_SRC_MODE;
    }
    if (m->period_ns <= 0) m->period_ns = 16666667;
    if (in->mode) {
        caps->mode.w = in->mode->w;
        caps->mode.h = in->mode->h;
        caps->mode.format = in->mode->format;
        caps->mode.density = in->mode->density;
        if (!caps->mode.refresh_num) { caps->mode.refresh_num = in->mode->refresh_num; caps->mode.refresh_den = in->mode->refresh_den; }
    }
    caps->mode.period_ns = m->period_ns;
    caps->period_ns = m->period_ns;
    caps->kind = YSCR_FIXED_GRID;
    caps->hw_onset = true;
    caps->native_target = true;
    caps->max_in_flight = YSCR__MTL_IN_FLIGHT;
    caps->margin_ns = YSCR__MTL_MARGIN_NS;
    yscr__mtl_correlate(m);
    m->kind = yscr__mtl_kind_now(m);
    (void)yscr__mtl_hidden(m);
    if (in->code_selftest && in->n_codes > 0) *in->code_selftest = yscr__mtl_selftest(m);
    m->nsm_held = yscr__nsm_hold(m->mach_off);
    return YSCR_OK;
}

static void yscr__mtl_close(void* vctx) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    int k;
    /* handlers still to come find their slots orphaned and free them */
    for (k = 0; k < m->n_slot; k++) {
        yscr__mtl_slot* sl = &yscr__mtl_tab[m->slot[k]];
        if (!yscr__a_cas(&sl->state, YSCR__SLOT_ARMED, YSCR__SLOT_ORPHAN)) yscr__a_store(&sl->state, YSCR__SLOT_FREE);
    }
    m->n_slot = 0;
    YSCR__MRELEASE(m->drawable);
    if (m->rb_cb) {   /* the last frame's read-back: done at once, or soon */
        yscr__v0(m->rb_cb, yscr__mac.waitUntilCompleted);
        yscr__mtl_rb_check(m);
    }
    YSCR__MRELEASE(m->rb_cb);
    m->tex = NULL;
    if (m->dpy) {
        yscr__mac.eglMakeCurrent(m->dpy, NULL, NULL, NULL);
        for (k = 0; k < YSCR__MTL_CACHE; k++) if (m->pb[k]) yscr__mac.eglDestroySurface(m->dpy, m->pb[k]);
        if (m->dummy) yscr__mac.eglDestroySurface(m->dpy, m->dummy);
        if (m->ctx) yscr__mac.eglDestroyContext(m->dpy, m->ctx);
        yscr__mac.eglTerminate(m->dpy);
    }
    YSCR__MRELEASE(m->readback);
    YSCR__MRELEASE(m->staging);
    YSCR__MRELEASE(m->event);
    YSCR__MRELEASE(m->queue);
    YSCR__MRELEASE(m->device);
    if (m->view) SDL_Metal_DestroyView(m->view);
    m->view = NULL;
    m->layer = NULL;
    m->dpy = NULL;
    if (m->nsm_held) yscr__nsm_release();
    m->nsm_held = 0;
}

static void yscr__mtl_bind(void* vctx) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    yscr__mac.eglMakeCurrent(m->dpy, m->surf, m->surf, m->ctx);
}

/* YSCR__MTL_IN_FLIGHT frames in flight: wait for the handler of the frame
 * that many before, up to its target plus 3 periods (a hidden window's
 * handlers can come late or not at all, measured), then take the next
 * drawable. The handler comes about 0.5 ms after its vblank and a commit
 * needs a period and about 1 ms before its own, so waiting for the frame
 * before would show every other vblank (measured). nextDrawable blocks for
 * at most its own timeout (allowsNextDrawableTimeout, 1 s); without a
 * drawable the frame draws into a 1 x 1 pbuffer and its record is
 * estimated. */
static int yscr__mtl_acquire(void* vctx, int64_t deadline_ns, yscr_vblank* newest) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    void* pool;
    newest->t_ns = 0;
    if (m->n_slot >= YSCR__MTL_IN_FLIGHT) {
        int last = m->n_slot - YSCR__MTL_IN_FLIGHT;
        int64_t limit = m->slot_target[last] + 3 * m->period_ns;
        if (limit < yscr__now() + m->period_ns) limit = yscr__now() + m->period_ns;
        if (limit > deadline_ns) limit = deadline_ns;
        while (yscr__a_load(&yscr__mtl_tab[m->slot[last]].state) == YSCR__SLOT_ARMED && yscr__now() < limit)
            YSCR__SLEEP_UNTIL((int64_t)(yscr__now() + 250000), 0);
    }
    if (yscr__now() - m->corr_t > 10000000000LL) yscr__mtl_correlate(m);
    if (m->drawable) { yscr__mtl_bind(m); return YSCR_OK; }   /* not presented since */
    pool = yscr__mac.pool_push();
    m->drawable = yscr__o0(m->layer, yscr__mac.nextDrawable);
    if (m->drawable) yscr__v0(m->drawable, yscr__mac.retain);
    yscr__mac.pool_pop(pool);
    m->surf = m->dummy;
    if (m->drawable) {
        void* ios;
        m->tex = yscr__o0(m->drawable, yscr__mac.texture);
        ios = m->tex ? (void*)yscr__o0(m->tex, yscr__mac.iosurface) : NULL;
        m->w = m->tex ? (int32_t)yscr__u0(m->tex, yscr__mac.width) : 0;
        m->h = m->tex ? (int32_t)yscr__u0(m->tex, yscr__mac.height) : 0;
        if (ios) {
            void* pb = yscr__mtl_pbuffer(m, ios, m->w, m->h);
            if (pb) m->surf = pb;
        }
        if (m->surf == m->dummy) {   /* no IOSurface, or no pbuffer on it: drop this drawable */
            YSCR__MRELEASE(m->drawable);
            m->tex = NULL;
            m->no_drawable++;
        }
    } else {
        m->no_drawable++;
    }
    yscr__mtl_bind(m);
    return YSCR_OK;
}

static void yscr__mtl_lost(yscr__mtl* m, uint64_t id, int hidden) {
    if (m->n_lost == 4) { memmove(m->lost_id, m->lost_id + 1, 3 * sizeof m->lost_id[0]); memmove(m->lost_hidden, m->lost_hidden + 1, 3 * sizeof m->lost_hidden[0]); m->n_lost = 3; }
    m->lost_id[m->n_lost] = id;
    m->lost_hidden[m->n_lost] = hidden;
    m->n_lost++;
}

/* A rectangle of one 32-bit value into the drawable, from a staging region:
 * as many rows at a time as the region holds. */
static void yscr__mtl_fill(yscr__mtl* m, yscr__id blit, uint32_t* stage, unsigned long off, int x, int y, int w, int h,
                           uint32_t px) {
    int rows, k, done;
    yscr__mtl_size sz;
    yscr__mtl_origin o;
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > m->w || y + h > m->h) return;
    rows = YSCR__MTL_STAGE / w;
    if (rows < 1) return;
    if (rows > h) rows = h;
    for (k = 0; k < w * rows; k++) stage[k] = px;
    for (done = 0; done < h; done += rows) {
        int r = h - done < rows ? h - done : rows;
        sz.w = (unsigned long)w; sz.h = (unsigned long)r; sz.d = 1;
        o.x = (unsigned long)x; o.y = (unsigned long)(y + done); o.z = 0;
        YSCR__MSG(void, yscr__id, void*, yscr__id, unsigned long, unsigned long, unsigned long, yscr__mtl_size, yscr__id,
                  unsigned long, unsigned long, yscr__mtl_origin)(blit, yscr__mac.copyBufToTex, m->staging, off,
                  (unsigned long)w * 4ul, (unsigned long)w * 4ul * (unsigned long)r, sz, m->tex, 0ul, 0ul, o);
    }
}

/* Codes one row each, read back from the drawable after the patch and the
 * codes are drawn, into the read-back buffer: checked once the frame's
 * handler came (the GPU is done then), as on DXGI. */
static void yscr__mtl_rb_check(yscr__mtl* m) {
    const uint32_t* row = (const uint32_t*)yscr__o0(m->readback, yscr__mac.contents);
    int i, k, x = 0;
    if (!m->rb_cb) return;
    if (yscr__u0(m->rb_cb, yscr__mac.status) != YSCR__MTL_CB_DONE) return;
    for (i = 0; m->rb_codes && i < m->rb_n; i++) {
        const yscr_code_draw* c = &m->rb_codes[i];
        int w = c->px ? c->w : (c->w < 64 ? c->w : 64), bad = 0;
        for (k = 0; k < w && x + k < YSCR__MTL_RB - 1; k++) {
            uint32_t want = (c->px ? c->px[k] : c->value) & 0xFFFFFFu;
            if (yscr__mtl_code_of(row[x + k], m->bits10) != want) bad = 1;
        }
        x += w;
        if (m->checked) (*m->checked)++;
        if (bad && m->failed) (*m->failed)++;
    }
#if defined(YSCR__MTL_SYNC_PIXEL)
    YSCR__MTL_SYNC_PIXEL(m->rb_id, row[YSCR__MTL_RB - 1]);
#endif
    m->rb_codes = NULL;
    m->rb_n = 0;
    YSCR__MRELEASE(m->rb_cb);
}

static int yscr__mtl_present(void* vctx, const yscr_present_req* req) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    yscr__id cb, blit, d;
    uint32_t* base;
    unsigned long off;
    int slot = -1, i, rb = 0;
    void* pool;
    if (!m->drawable) {   /* nothing to show this frame */
        if (m->flush) m->flush();
        yscr__mtl_lost(m, req->present_id, yscr__mtl_hidden(m));
        return YSCR_OK;
    }
    /* The test seam reads every frame back, so it waits for the frame
     * before; a header without it checks a read-back once it is done and
     * skips one still running at the next verify. */
    if (m->rb_cb && YSCR__MTL_SYNC_PIXEL_ON) yscr__v0(m->rb_cb, yscr__mac.waitUntilCompleted);
    /* A target far ahead broke the layer for seconds (measured): hold the
     * frame here, before ANGLE's frame is ended, until it is near. A loop
     * that runs faster than the display (no frame shown: its handlers come
     * at once) plans one frame a vblank and so is held here too. */
    if (req->target_ns > 0) {
        int64_t t = yscr__mtl_target(req->target_ns, m->period_ns);
        if (t - yscr__now() > YSCR__MTL_AHEAD_MAX_NS) {
            m->held_far++;
            YSCR__SLEEP_UNTIL((int64_t)(t - YSCR__MTL_AHEAD_MAX_NS), YRT_DEFAULT_SPIN_NS);
        }
    }
    if (m->rb_cb) yscr__mtl_rb_check(m);
    pool = yscr__mac.pool_push();
    /* ANGLE's frame signals the event with the present id, after its work */
    {
        intptr_t sa[7];
        void* sync;
        sa[0] = YSCR__EGL_SYNC_EVENT_OBJECT; sa[1] = (intptr_t)m->event;
        sa[2] = YSCR__EGL_SYNC_EVENT_LO; sa[3] = (intptr_t)(req->present_id & 0xFFFFFFFFu);
        sa[4] = YSCR__EGL_SYNC_EVENT_HI; sa[5] = (intptr_t)(req->present_id >> 32);
        sa[6] = YSCR__EGL_NONE;
        sync = yscr__mac.eglCreateSync(m->dpy, YSCR__EGL_SYNC_SHARED_EVENT, sa);
        if (m->flush) m->flush();
        if (sync) yscr__mac.eglDestroySync(m->dpy, sync);
        else {   /* no signal: wait on the CPU instead */
            yscr_proc fin = yscr__mac.eglGetProcAddress("glFinish");
            m->sync_failed++;
            if (fin) fin();
        }
        cb = yscr__o0(m->queue, yscr__mac.commandBuffer);
        if (sync) YSCR__MSG(void, yscr__id, void*, yscr__id, uint64_t)(cb, yscr__mac.encodeWait, m->event, req->present_id);
    }
    m->region = (m->region + 1) % YSCR__MTL_REGIONS;
    off = (unsigned long)m->region * YSCR__MTL_STAGE * 4ul;
    base = (uint32_t*)((unsigned char*)yscr__o0(m->staging, yscr__mac.contents) + off);
    blit = yscr__o0(cb, yscr__mac.blitEncoder);
    if (req->patch_on) {
        uint32_t g = (uint32_t)lrintf(req->patch_value * 255.0f);
        yscr__mtl_fill(m, blit, base, off, req->patch_x, req->patch_y, req->patch_w, req->patch_h,
                       yscr__mtl_pixel(g | (g << 8) | (g << 16), m->bits10));
    }
    /* codes after the patch, each from its own part of the region */
    {
        unsigned long used = 0;
        for (i = 0; i < req->n_codes; i++) {
            const yscr_code_draw* c = &req->codes[i];
            if (!c->px) {
                int rows = c->w > 0 ? (int)((YSCR__MTL_STAGE - used) / (unsigned long)c->w) : 0;
                if (rows < 1) continue;
                yscr__mtl_fill(m, blit, base + used, off + used * 4ul, c->x, c->y, c->w, c->h,
                               yscr__mtl_pixel(c->value, m->bits10));
                used += (unsigned long)c->w * (unsigned long)(rows < c->h ? rows : c->h);
            } else if (used + (unsigned long)c->w <= YSCR__MTL_STAGE && c->x + c->w <= m->w && c->y < m->h) {
                yscr__mtl_size sz;
                yscr__mtl_origin o;
                int k;
                for (k = 0; k < c->w; k++) base[used + (unsigned long)k] = yscr__mtl_pixel(c->px[k], m->bits10);
                sz.w = (unsigned long)c->w; sz.h = 1; sz.d = 1;
                o.x = (unsigned long)c->x; o.y = (unsigned long)c->y; o.z = 0;
                YSCR__MSG(void, yscr__id, void*, yscr__id, unsigned long, unsigned long, unsigned long, yscr__mtl_size,
                          yscr__id, unsigned long, unsigned long, yscr__mtl_origin)(blit, yscr__mac.copyBufToTex, m->staging,
                          off + used * 4ul, (unsigned long)c->w * 4ul, (unsigned long)c->w * 4ul, sz, m->tex, 0ul, 0ul, o);
                used += (unsigned long)c->w;
            }
        }
    }
    if ((req->verify && req->n_codes > 0) || YSCR__MTL_SYNC_PIXEL_ON) {
        unsigned long x = 0;
        for (i = 0; req->verify && i < req->n_codes; i++) {
            const yscr_code_draw* c = &req->codes[i];
            unsigned long w = (unsigned long)(c->px ? c->w : (c->w < 64 ? c->w : 64));
            yscr__mtl_size sz;
            yscr__mtl_origin o;
            if (x + w > YSCR__MTL_RB - 1) w = YSCR__MTL_RB - 1 - x;
            if (w == 0 || c->x + (int)w > m->w || c->y >= m->h) break;
            sz.w = w; sz.h = 1; sz.d = 1;
            o.x = (unsigned long)c->x; o.y = (unsigned long)c->y; o.z = 0;
            YSCR__MSG(void, yscr__id, void*, yscr__id, unsigned long, unsigned long, yscr__mtl_origin, yscr__mtl_size,
                      yscr__id, unsigned long, unsigned long, unsigned long)(blit, yscr__mac.copyTexToBuf, m->tex, 0ul, 0ul,
                      o, sz, m->readback, x * 4ul, w * 4ul, w * 4ul);
            x += w;
        }
        if (YSCR__MTL_SYNC_PIXEL_ON && m->w > 0 && m->h > 0) {   /* a pixel ANGLE drew: the sync's own check */
            yscr__mtl_size sz;
            yscr__mtl_origin o;
            sz.w = 1; sz.h = 1; sz.d = 1;
            o.x = (unsigned long)(m->w / 2); o.y = (unsigned long)(m->h / 2); o.z = 0;
            YSCR__MSG(void, yscr__id, void*, yscr__id, unsigned long, unsigned long, yscr__mtl_origin, yscr__mtl_size,
                      yscr__id, unsigned long, unsigned long, unsigned long)(blit, yscr__mac.copyTexToBuf, m->tex, 0ul, 0ul,
                      o, sz, m->readback, (YSCR__MTL_RB - 1) * 4ul, 4ul, 4ul);
        }
        rb = 1;
    }
    yscr__v0(blit, yscr__mac.endEncoding);
    d = m->drawable;
    if (m->n_slot < YSCR__MTL_ARMED) slot = yscr__mtl_slot_take();
    if (slot >= 0) {
        yscr__vo(d, yscr__mac.addPresented, (yscr__id)&yscr__mtl_blk[slot]);
        m->slot[m->n_slot] = slot;
        m->slot_id[m->n_slot] = req->present_id;
        m->slot_target[m->n_slot] = req->target_ns > 0 ? req->target_ns : yscr__now();
        m->n_slot++;
    } else {
        m->no_slot++;
        yscr__mtl_lost(m, req->present_id, 0);
    }
    {
        int64_t t = req->target_ns > 0 ? yscr__mtl_target(req->target_ns, m->period_ns) : 0;
        if (t > yscr__now()) YSCR__MSG(void, yscr__id, void*, yscr__id, double)(cb, yscr__mac.presentAtTime, d,
                                                                               (double)(t - m->mach_off) * 1e-9);
        else yscr__vo(cb, yscr__mac.presentDrawable, d);
    }
    if (rb) {
        YSCR__MRELEASE(m->rb_cb);   /* one still pending is not checked */
        yscr__v0(cb, yscr__mac.retain);
        m->rb_cb = cb;
        m->rb_id = req->present_id;
        m->rb_codes = req->verify ? req->codes : NULL;
        m->rb_n = req->verify ? req->n_codes : 0;
    }
    yscr__v0(cb, yscr__mac.commit);
    yscr__mac.pool_pop(pool);
    YSCR__MRELEASE(m->drawable);
    m->tex = NULL;
    m->surf = m->dummy;
    yscr__mac.eglMakeCurrent(m->dpy, m->dummy, m->dummy, m->ctx);
    return YSCR_OK;
}

static int yscr__mtl_completions(void* vctx, yscr_vblank* out, int cap) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    int n = 0;
    while (n < cap && m->n_lost > 0) {   /* presents with no handler: estimated */
        yscr__mtl_vblank(m->lost_id[0], 0, m->lost_hidden[0], m->kind, m->t0, m->period_ns, &out[n++]);
        memmove(m->lost_id, m->lost_id + 1, sizeof m->lost_id[0] * (size_t)(m->n_lost - 1));
        memmove(m->lost_hidden, m->lost_hidden + 1, sizeof m->lost_hidden[0] * (size_t)(m->n_lost - 1));
        m->n_lost--;
    }
    while (n < cap && m->n_slot > 0) {
        yscr__mtl_slot* sl = &yscr__mtl_tab[m->slot[0]];
        int64_t t;
        if (yscr__a_load(&sl->state) != YSCR__SLOT_FIRED) {   /* in order */
            /* A handler a second past its target may never come (a hidden
             * window's): give its slot up, so the frames after it complete */
            if (yscr__now() - m->slot_target[0] < 1000000000LL ||
                !yscr__a_cas(&sl->state, YSCR__SLOT_ARMED, YSCR__SLOT_ORPHAN)) break;
            m->not_shown++;
            m->late_handlers++;
            yscr__mtl_vblank(m->slot_id[0], 0, yscr__mtl_hidden(m), m->kind, m->t0, m->period_ns, &out[n++]);
            m->n_slot--;
            memmove(m->slot, m->slot + 1, sizeof m->slot[0] * (size_t)m->n_slot);
            memmove(m->slot_id, m->slot_id + 1, sizeof m->slot_id[0] * (size_t)m->n_slot);
            memmove(m->slot_target, m->slot_target + 1, sizeof m->slot_target[0] * (size_t)m->n_slot);
            continue;
        }
        t = yscr__a_load64(&sl->presented);
        if (t > 0) {
            t += m->mach_off;
            if (!m->t0) m->t0 = t;
        } else {
            m->not_shown++;
        }
        yscr__mtl_vblank(m->slot_id[0], t, t > 0 ? 0 : yscr__mtl_hidden(m), m->kind, m->t0, m->period_ns, &out[n++]);
        yscr__a_store(&sl->state, YSCR__SLOT_FREE);
        if (m->rb_cb && m->rb_id <= m->slot_id[0]) yscr__mtl_rb_check(m);
        m->n_slot--;
        memmove(m->slot, m->slot + 1, sizeof m->slot[0] * (size_t)m->n_slot);
        memmove(m->slot_id, m->slot_id + 1, sizeof m->slot_id[0] * (size_t)m->n_slot);
        memmove(m->slot_target, m->slot_target + 1, sizeof m->slot_target[0] * (size_t)m->n_slot);
    }
    return n;
}

static int yscr__mtl_describe(void* vctx, char* buf, size_t cap) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    m->kind = yscr__mtl_kind_now(m);
    return snprintf(buf, cap, "angle=%s kind=%s layer=%s period=%lldns(%s) refresh_interval=%lld..%lldns locked=%d not_shown=%u no_drawable=%u "
                    "no_handler=%u late_handler=%u held_far=%u sync_failed=%u pbuffers=%u mach_off=%lldns(%lldns) target_lead=%.2f "
                    "tier=%d(no photodiode) os_stamps=%u/%u(passed %u, bias %lldus)",
                    m->angle, yscr__mtl_kind_name(m->kind), m->bits10 ? "bgr10a2" : "bgra8", (long long)m->period_ns,
                    yscr__mtl_src_name[m->period_src >= 0 && m->period_src <= 4 ? m->period_src : 0],
                    (long long)m->min_iv_ns, (long long)m->max_iv_ns, m->locked, m->not_shown, m->no_drawable, m->no_slot, m->late_handlers, m->held_far, m->sync_failed, m->pbuffers,
                    (long long)m->mach_off, (long long)m->corr_w, YSCR__MTL_TARGET_LEAD, (int)yscr__mtl_tier(m->kind),
                    yscr__nsm.st.found, yscr__nsm.st.tried, yscr__nsm.st.passed, (long long)(yscr__nsm.st.b_last / 1000));
}

/* The NSEvent time of an SDL key or mouse-button event (ysp_rt ns), or 0:
 * not such an event, no monitor, or no entry fits (yscr__nsm_pick). */
static int64_t yscr__nsm_stamp(const SDL_Event* ev, int64_t s_rt) {
    yscr__nsev snap[YSCR__NSM_N];
    uint32_t head;
    int cls, k;
    if (yscr__nsm.users <= 0) return 0;
    switch (ev->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if (ev->key.scancode >= SDL_SCANCODE_LCTRL && ev->key.scancode <= SDL_SCANCODE_RGUI)
            cls = YSCR__NSM_MOD + (int)(ev->key.scancode - SDL_SCANCODE_LCTRL);
        else cls = ev->key.down ? YSCR__NSM_KEY_DOWN : YSCR__NSM_KEY_UP;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (ev->button.which == SDL_TOUCH_MOUSEID || ev->button.which == SDL_PEN_MOUSEID) return 0;
        cls = ev->button.down ? YSCR__NSM_BTN_DOWN : YSCR__NSM_BTN_UP;
        break;
    default:
        return 0;
    }
    head = (uint32_t)yscr__a_load(&yscr__nsm.head);
    for (k = 0; k < YSCR__NSM_N; k++) {   /* a copy the handler cannot change under the pick */
        int32_t q = yscr__a_load(&yscr__nsm.ring[k].seq);
        snap[k].t_ns = yscr__nsm.ring[k].t_ns;
        snap[k].cls = yscr__nsm.ring[k].cls;
        snap[k].seq = yscr__a_load(&yscr__nsm.ring[k].seq) == q ? q : 0;
    }
    return yscr__nsm_pick(snap, head, &yscr__nsm.st, cls, ev->common.timestamp, s_rt, yscr__nsm.mach_off);
}

/* The pick takes its entry, so an SDL event is paired once: yscr_poll()
 * pairs it and yscr_event_input() on the same event finds the result
 * here (v0.16.0). The last 16 events paired, keyed by SDL's stamp, type
 * and key or button; the thread that polls. */
#define YSCR__NSM_MEMO 16
static struct { uint64_t ticks; uint32_t type, code; int64_t t_os; } yscr__nsm_memo[YSCR__NSM_MEMO];
static uint32_t yscr__nsm_memo_next;

static int64_t yscr__nsm_stamp_once(const SDL_Event* ev, int64_t s_rt) {
    uint32_t code, i;
    int64_t t;
    if (ev->type != SDL_EVENT_KEY_DOWN && ev->type != SDL_EVENT_KEY_UP && ev->type != SDL_EVENT_MOUSE_BUTTON_DOWN &&
        ev->type != SDL_EVENT_MOUSE_BUTTON_UP)
        return 0;
    code = ev->type == SDL_EVENT_KEY_DOWN || ev->type == SDL_EVENT_KEY_UP ? (uint32_t)ev->key.scancode
                                                                          : (uint32_t)ev->button.button;
    for (i = 0; i < YSCR__NSM_MEMO; i++)
        if (yscr__nsm_memo[i].ticks == ev->common.timestamp && yscr__nsm_memo[i].type == ev->type &&
            yscr__nsm_memo[i].code == code && yscr__nsm_memo[i].ticks)
            return yscr__nsm_memo[i].t_os;
    t = yscr__nsm_stamp(ev, s_rt);
    i = yscr__nsm_memo_next++ % YSCR__NSM_MEMO;
    yscr__nsm_memo[i].ticks = ev->common.timestamp;
    yscr__nsm_memo[i].type = ev->type;
    yscr__nsm_memo[i].code = code;
    yscr__nsm_memo[i].t_os = t;
    return t;
}

static yscr_proc yscr__mtl_gl_proc(void* vctx, const char* name) {
    (void)vctx;
    return yscr__mac.eglGetProcAddress ? yscr__mac.eglGetProcAddress(name) : NULL;
}

/* ANGLE's signal for a present is its GPU work done (the header's blits
 * after it are a few microseconds). Any thread. */
static uint64_t yscr__mtl_gpu_done(void* vctx) {
    yscr__mtl* m = (yscr__mtl*)vctx;
    return m->event ? YSCR__MSG(uint64_t, yscr__id, void*)(m->event, yscr__mac.signaledValue) : 0;
}

static const yscr_presenter yscr__mtl_presenter = {
    YSCR_PRESENTER_VERSION, "metal", true, false, true,
    yscr__mtl_open, yscr__mtl_close, yscr__mtl_acquire, yscr__mtl_present,
    yscr__mtl_completions, yscr__mtl_gl_proc, yscr__mtl_bind, yscr__mtl_describe,
    yscr__mtl_gpu_done
};

/* --- macOS: the panic watchdog, the OS gamma ramp, the code risk state and
 * raw mice (v0.16.0) ------------------------------------------------------
 * The calls the Windows side makes through user32 and gdi32, made through
 * CoreGraphics, CoreFoundation, IOKit and libdispatch, loaded at run time
 * as the presenter's are. The rules are the pure functions above. */

typedef void* yscr__cf;   /* any CFTypeRef */
typedef void (*yscr__cf_observer_fn)(yscr__cf, unsigned long, void*);
typedef void* (*yscr__cg_tap_fn)(void*, uint32_t, void*, void*);
typedef void (*yscr__hid_value_fn)(void*, int32_t, void*, void*);
typedef void (*yscr__hid_device_fn)(void*, int32_t, void*, void*);

static struct {
    int   state;                       /* 0 not tried, 1 loaded, -1 failed  */
    char  why[96];
    void* iokit;
    /* CoreFoundation */
    yscr__cf (*CFRunLoopGetCurrent)(void);
    yscr__cf (*CFRunLoopGetMain)(void);
    void (*CFRunLoopStop)(yscr__cf);
    void (*CFRunLoopWakeUp)(yscr__cf);
    void (*CFRunLoopAddSource)(yscr__cf, yscr__cf, const void*);
    void (*CFRunLoopAddObserver)(yscr__cf, yscr__cf, const void*);
    void (*CFRunLoopRemoveObserver)(yscr__cf, yscr__cf, const void*);
    yscr__cf (*CFRunLoopObserverCreate)(const void*, unsigned long, unsigned char, long, yscr__cf_observer_fn, void*);
    yscr__cf (*CFMachPortCreateRunLoopSource)(const void*, yscr__cf, long);
    void (*CFMachPortInvalidate)(yscr__cf);
    yscr__cf (*CFNumberCreate)(const void*, long, const void*);
    unsigned char (*CFNumberGetValue)(yscr__cf, long, void*);
    yscr__cf (*CFDictionaryCreate)(const void*, const void**, const void**, long, const void*, const void*);
    unsigned char (*CFStringGetCString)(yscr__cf, char*, long, uint32_t);
    unsigned long (*CFGetTypeID)(yscr__cf);
    unsigned long (*CFStringGetTypeID)(void);
    long (*CFSetGetCount)(yscr__cf);
    void (*CFSetGetValues)(yscr__cf, const void**);
    long (*CFArrayGetCount)(yscr__cf);
    const void* (*CFArrayGetValueAtIndex)(yscr__cf, long);
    unsigned char (*CFEqual)(yscr__cf, yscr__cf);
    const void* dict_keys;             /* &kCFTypeDictionaryKeyCallBacks    */
    const void* dict_values;           /* &kCFTypeDictionaryValueCallBacks  */
    const void* cf_true;               /* kCFBooleanTrue                    */
    /* CoreGraphics */
    yscr__cf (*CGEventTapCreate)(uint32_t, uint32_t, uint32_t, uint64_t, yscr__cg_tap_fn, void*);
    void (*CGEventTapEnable)(yscr__cf, unsigned char);
    int64_t (*CGEventGetIntegerValueField)(yscr__cf, uint32_t);
    uint64_t (*CGEventGetFlags)(yscr__cf);
    int32_t (*CGGetDisplayTransferByTable)(uint32_t, uint32_t, float*, float*, float*, uint32_t*);
    int32_t (*CGSetDisplayTransferByTable)(uint32_t, uint32_t, const float*, const float*, const float*);
    uint32_t (*CGDisplayGammaTableCapacity)(uint32_t);
    yscr__cf (*CGDisplayCopyDisplayMode)(uint32_t);
    yscr__cf (*CGDisplayCopyAllDisplayModes)(uint32_t, yscr__cf);
    size_t (*CGDisplayModeGetPixelWidth)(yscr__cf);
    size_t (*CGDisplayModeGetPixelHeight)(yscr__cf);
    uint32_t (*CGDisplayModeGetIOFlags)(yscr__cf);
    void (*CGDisplayModeRelease)(yscr__cf);
    yscr__cf (*CGColorSpaceCopyName)(yscr__cf);
    const void* dup_low_res;           /* kCGDisplayShowDuplicateLowResolutionModes */
    /* IOKit */
    yscr__cf (*IOHIDManagerCreate)(const void*, uint32_t);
    void (*IOHIDManagerSetDeviceMatching)(yscr__cf, yscr__cf);
    void (*IOHIDManagerRegisterDeviceMatchingCallback)(yscr__cf, yscr__hid_device_fn, void*);
    void (*IOHIDManagerRegisterDeviceRemovalCallback)(yscr__cf, yscr__hid_device_fn, void*);
    void (*IOHIDManagerRegisterInputValueCallback)(yscr__cf, yscr__hid_value_fn, void*);
    void (*IOHIDManagerScheduleWithRunLoop)(yscr__cf, yscr__cf, const void*);
    void (*IOHIDManagerUnscheduleFromRunLoop)(yscr__cf, yscr__cf, const void*);
    int32_t (*IOHIDManagerOpen)(yscr__cf, uint32_t);
    int32_t (*IOHIDManagerClose)(yscr__cf, uint32_t);
    yscr__cf (*IOHIDManagerCopyDevices)(yscr__cf);
    yscr__cf (*IOHIDValueGetElement)(yscr__cf);
    long (*IOHIDValueGetIntegerValue)(yscr__cf);
    uint64_t (*IOHIDValueGetTimeStamp)(yscr__cf);
    uint32_t (*IOHIDElementGetUsagePage)(yscr__cf);
    uint32_t (*IOHIDElementGetUsage)(yscr__cf);
    unsigned char (*IOHIDElementIsRelative)(yscr__cf);
    long (*IOHIDElementGetLogicalMin)(yscr__cf);
    long (*IOHIDElementGetLogicalMax)(yscr__cf);
    yscr__cf (*IOHIDElementGetDevice)(yscr__cf);
    yscr__cf (*IOHIDDeviceGetProperty)(yscr__cf, yscr__cf);
    uint32_t (*IOHIDDeviceGetService)(yscr__cf);
    int32_t (*IORegistryEntryGetRegistryEntryID)(uint32_t, uint64_t*);
    uint32_t (*IOHIDCheckAccess)(uint32_t);   /* optional: macOS 10.15 */
    /* libdispatch */
    void (*dispatch_async_f)(void*, void*, void (*)(void*));
    void* main_q;                      /* &_dispatch_main_q: dispatch_get_main_queue() */
    yscr__cf product;                  /* CFSTR("Product"), kIOHIDProductKey */
} yscr__mx;

static const char* yscr__mx_load(void) {
    const char* miss = NULL;
    if (yscr__mx.state > 0) return NULL;
    if (yscr__mx.state < 0) return yscr__mx.why;
    if (yscr__mac.state <= 0) return "macOS's frameworks were not loaded (open a METAL screen)";
    yscr__mx.iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY | RTLD_LOCAL);
#define YSCR__X(lib, f) do { yscr_proc p_ = yscr__mac_sym((lib), #f); \
        if (!p_ && !miss) miss = #f; memcpy((void*)&yscr__mx.f, &p_, sizeof p_); } while (0)
#define YSCR__XD(lib, f, n) do { void* p_ = (lib) ? dlsym((lib), n) : NULL; \
        if (!p_ && !miss) miss = n; yscr__mx.f = p_; } while (0)
    YSCR__X(yscr__mac.lib[1], CFRunLoopGetCurrent); YSCR__X(yscr__mac.lib[1], CFRunLoopGetMain);
    YSCR__X(yscr__mac.lib[1], CFRunLoopStop); YSCR__X(yscr__mac.lib[1], CFRunLoopWakeUp);
    YSCR__X(yscr__mac.lib[1], CFRunLoopAddSource); YSCR__X(yscr__mac.lib[1], CFRunLoopAddObserver);
    YSCR__X(yscr__mac.lib[1], CFRunLoopRemoveObserver); YSCR__X(yscr__mac.lib[1], CFRunLoopObserverCreate);
    YSCR__X(yscr__mac.lib[1], CFMachPortCreateRunLoopSource); YSCR__X(yscr__mac.lib[1], CFMachPortInvalidate);
    YSCR__X(yscr__mac.lib[1], CFNumberCreate); YSCR__X(yscr__mac.lib[1], CFNumberGetValue);
    YSCR__X(yscr__mac.lib[1], CFDictionaryCreate); YSCR__X(yscr__mac.lib[1], CFStringGetCString);
    YSCR__X(yscr__mac.lib[1], CFGetTypeID); YSCR__X(yscr__mac.lib[1], CFStringGetTypeID);
    YSCR__X(yscr__mac.lib[1], CFSetGetCount); YSCR__X(yscr__mac.lib[1], CFSetGetValues);
    YSCR__X(yscr__mac.lib[1], CFArrayGetCount); YSCR__X(yscr__mac.lib[1], CFArrayGetValueAtIndex);
    YSCR__X(yscr__mac.lib[1], CFEqual);
    YSCR__XD(yscr__mac.lib[1], dict_keys, "kCFTypeDictionaryKeyCallBacks");
    YSCR__XD(yscr__mac.lib[1], dict_values, "kCFTypeDictionaryValueCallBacks");
    {   /* CFBooleanRef and CFStringRef constants: the value at the symbol */
        void* p = yscr__mac.lib[1] ? dlsym(yscr__mac.lib[1], "kCFBooleanTrue") : NULL;
        if (p) memcpy((void*)&yscr__mx.cf_true, p, sizeof(void*)); else if (!miss) miss = "kCFBooleanTrue";
        p = yscr__mac.lib[2] ? dlsym(yscr__mac.lib[2], "kCGDisplayShowDuplicateLowResolutionModes") : NULL;
        if (p) memcpy((void*)&yscr__mx.dup_low_res, p, sizeof(void*));
        else if (!miss) miss = "kCGDisplayShowDuplicateLowResolutionModes";
    }
    YSCR__X(yscr__mac.lib[2], CGEventTapCreate); YSCR__X(yscr__mac.lib[2], CGEventTapEnable);
    YSCR__X(yscr__mac.lib[2], CGEventGetIntegerValueField); YSCR__X(yscr__mac.lib[2], CGEventGetFlags);
    YSCR__X(yscr__mac.lib[2], CGGetDisplayTransferByTable); YSCR__X(yscr__mac.lib[2], CGSetDisplayTransferByTable);
    YSCR__X(yscr__mac.lib[2], CGDisplayGammaTableCapacity); YSCR__X(yscr__mac.lib[2], CGDisplayCopyDisplayMode);
    YSCR__X(yscr__mac.lib[2], CGDisplayCopyAllDisplayModes); YSCR__X(yscr__mac.lib[2], CGDisplayModeGetPixelWidth);
    YSCR__X(yscr__mac.lib[2], CGDisplayModeGetPixelHeight); YSCR__X(yscr__mac.lib[2], CGDisplayModeGetIOFlags);
    YSCR__X(yscr__mac.lib[2], CGDisplayModeRelease); YSCR__X(yscr__mac.lib[2], CGColorSpaceCopyName);
    YSCR__X(yscr__mx.iokit, IOHIDManagerCreate); YSCR__X(yscr__mx.iokit, IOHIDManagerSetDeviceMatching);
    YSCR__X(yscr__mx.iokit, IOHIDManagerRegisterDeviceMatchingCallback);
    YSCR__X(yscr__mx.iokit, IOHIDManagerRegisterDeviceRemovalCallback);
    YSCR__X(yscr__mx.iokit, IOHIDManagerRegisterInputValueCallback);
    YSCR__X(yscr__mx.iokit, IOHIDManagerScheduleWithRunLoop); YSCR__X(yscr__mx.iokit, IOHIDManagerUnscheduleFromRunLoop);
    YSCR__X(yscr__mx.iokit, IOHIDManagerOpen); YSCR__X(yscr__mx.iokit, IOHIDManagerClose);
    YSCR__X(yscr__mx.iokit, IOHIDManagerCopyDevices); YSCR__X(yscr__mx.iokit, IOHIDValueGetElement);
    YSCR__X(yscr__mx.iokit, IOHIDValueGetIntegerValue); YSCR__X(yscr__mx.iokit, IOHIDValueGetTimeStamp);
    YSCR__X(yscr__mx.iokit, IOHIDElementGetUsagePage); YSCR__X(yscr__mx.iokit, IOHIDElementGetUsage);
    YSCR__X(yscr__mx.iokit, IOHIDElementIsRelative); YSCR__X(yscr__mx.iokit, IOHIDElementGetLogicalMin);
    YSCR__X(yscr__mx.iokit, IOHIDElementGetLogicalMax); YSCR__X(yscr__mx.iokit, IOHIDElementGetDevice);
    YSCR__X(yscr__mx.iokit, IOHIDDeviceGetProperty); YSCR__X(yscr__mx.iokit, IOHIDDeviceGetService);
    YSCR__X(yscr__mx.iokit, IORegistryEntryGetRegistryEntryID);
    YSCR__X(RTLD_DEFAULT, dispatch_async_f);
    yscr__mx.main_q = dlsym(RTLD_DEFAULT, "_dispatch_main_q");
    if (!yscr__mx.main_q && !miss) miss = "_dispatch_main_q";
#undef YSCR__X
#undef YSCR__XD
    {
        yscr_proc p = yscr__mac_sym(yscr__mx.iokit, "IOHIDCheckAccess");
        memcpy((void*)&yscr__mx.IOHIDCheckAccess, &p, sizeof p);
    }
    yscr__mx.product = (yscr__cf)yscr__mac.CFStringCreateWithCString(NULL, "Product", 0x08000100u);
    if (!yscr__mx.product && !miss) miss = "a CFString";
    if (miss) {
        yscr__set_error(yscr__mx.why, sizeof yscr__mx.why, "macOS's %s is missing", miss);
        yscr__mx.state = -1;
        return yscr__mx.why;
    }
    yscr__mx.state = 1;
    return NULL;
}

/* A CFString of a C string; the caller releases it. */
static yscr__cf yscr__mx_str(const char* s) {
    return (yscr__cf)yscr__mac.CFStringCreateWithCString(NULL, s, 0x08000100u);
}

/* The CGDirectDisplayID of the screen's window: NSScreen's NSScreenNumber,
 * else the display under the window's center. 0 = none. */
static uint32_t yscr__mx_display(yscr__mtl* m) {
    yscr__id screen = m->nswin ? yscr__o0(m->nswin, yscr__mac.screen_) : NULL;
    uint32_t id = 0;
    if (screen) {
        yscr__id dd = yscr__o0(screen, yscr__mac.sel("deviceDescription"));
        yscr__cf key = yscr__mx_str("NSScreenNumber");
        yscr__id num = dd && key ? YSCR__MSG(yscr__id, yscr__id, void*, yscr__cf)(dd, yscr__mac.sel("objectForKey:"), key) : NULL;
        if (num) id = (uint32_t)YSCR__MSG(unsigned int, yscr__id, void*)(num, yscr__mac.sel("unsignedIntValue"));
        if (key) yscr__mac.CFRelease(key);
    }
    if (!id && m->win) {
        int x = 0, y = 0, w = 0, h = 0;
        uint32_t ids[4], nd = 0;
        yscr__cgpoint c;
        SDL_GetWindowPosition((SDL_Window*)m->win, &x, &y);
        SDL_GetWindowSize((SDL_Window*)m->win, &w, &h);
        c.x = x + w / 2.0; c.y = y + h / 2.0;
        if (yscr__mac.CGGetDisplaysWithPoint(c, 4, ids, &nd) == 0 && nd > 0) id = ids[0];
    }
    return id;
}

/* --- the OS gamma ramp (OS GAMMA), macOS ---------------------------------
 * Tables this process set, to put back at close, at exit, on SDL's quit
 * and in a panic. The window server also puts a process's table back when
 * the process ends, even by SIGKILL (measured, docs/screen.md). */
#define YSCR__GAMMA_MAX 8
#define YSCR__GAMMA_N   1024   /* the M27Q's capacity; a larger table is read at 1024 */
static struct yscr__gamma_entry {
    volatile int32_t used;
    uint32_t display, n;
    float    saved[3][YSCR__GAMMA_N];
} yscr__gamma[YSCR__GAMMA_MAX];
static int yscr__gamma_atexit, yscr__gamma_watch;

/* close(), exit and the panic watchdog's thread can each get here: the
 * exchange lets one of them restore an entry. CGSetDisplayTransferByTable
 * talks to the window server and needs no thread of its own. */
static void yscr__gamma_restore(int k) {
    if (k < 0 || k >= YSCR__GAMMA_MAX) return;
    if (!yscr__a_cas(&yscr__gamma[k].used, 1, 0)) return;
    if (yscr__mx.CGSetDisplayTransferByTable)
        yscr__mx.CGSetDisplayTransferByTable(yscr__gamma[k].display, yscr__gamma[k].n, yscr__gamma[k].saved[0],
                                             yscr__gamma[k].saved[1], yscr__gamma[k].saved[2]);
}

static void yscr__gamma_restore_all(void) {
    int k;
    for (k = 0; k < YSCR__GAMMA_MAX; k++) yscr__gamma_restore(k);
}

static bool SDLCALL yscr__gamma_quit_watch(void* ud, SDL_Event* e) {
    (void)ud;
    if (e && e->type == SDL_EVENT_QUIT) yscr__gamma_restore_all();
    return true;
}

/* Test seam, not API: tests/adapt/screen_metal_test.c defines
 * YSCR__MAC_GAMMA_SET(display, n, r, g, b) to refuse a set, as a display
 * that takes no table would. */
#ifndef YSCR__MAC_GAMMA_SET
#define YSCR__MAC_GAMMA_SET(d, n, r, g, b) yscr__mx.CGSetDisplayTransferByTable((d), (n), (r), (g), (b))
#endif

/* The table: identity (it was), set (the header set the identity and read
 * it back), refused (macOS did not keep it), unreadable; the same with
 * (kept) when the header may not change it. 1 when the word is identity,
 * set or identity(kept). */
static int yscr__mx_gamma(yscr_screen* s, const yscr_desc* desc, uint32_t did, const char** word) {
    static float cur[3][YSCR__GAMMA_N], id[3][YSCR__GAMMA_N], back[3][YSCR__GAMMA_N];   /* main thread: open() */
    uint32_t cap = did ? yscr__mx.CGDisplayGammaTableCapacity(did) : 0, n = 0, nb = 0, i;
    int k, c;
    if (cap > YSCR__GAMMA_N) cap = YSCR__GAMMA_N;
    if (cap < 2 || yscr__mx.CGGetDisplayTransferByTable(did, cap, cur[0], cur[1], cur[2], &n) != 0 || n < 2) {
        *word = desc->windowed || desc->keep_os_gamma ? "unreadable(kept)" : "unreadable";
        return 0;
    }
    if (yscr__table_identity(cur[0], n) && yscr__table_identity(cur[1], n) && yscr__table_identity(cur[2], n)) {
        *word = desc->windowed || desc->keep_os_gamma ? "identity(kept)" : "identity";
        return 1;
    }
    /* a window never touches the table, which the whole display shares */
    if (desc->windowed || desc->keep_os_gamma) { *word = "not-identity(kept)"; return 0; }
    *word = "refused";
    for (k = 0; k < YSCR__GAMMA_MAX && yscr__a_load(&yscr__gamma[k].used); k++) { }
    if (k == YSCR__GAMMA_MAX) return 0;
    for (c = 0; c < 3; c++) for (i = 0; i < n; i++) id[c][i] = (float)i / (float)(n - 1);
    /* registered before the set, so an exit at any point puts the user's
     * table back */
    yscr__gamma[k].display = did;
    yscr__gamma[k].n = n;
    memcpy(yscr__gamma[k].saved, cur, sizeof cur);
    yscr__a_store(&yscr__gamma[k].used, 1);
    if (!yscr__gamma_atexit) { yscr__gamma_atexit = 1; atexit(yscr__gamma_restore_all); }
    if (!yscr__gamma_watch) yscr__gamma_watch = SDL_AddEventWatch(yscr__gamma_quit_watch, NULL) ? 1 : 0;
    if (YSCR__MAC_GAMMA_SET(did, n, id[0], id[1], id[2]) == 0 &&
        yscr__mx.CGGetDisplayTransferByTable(did, cap, back[0], back[1], back[2], &nb) == 0 &&
        yscr__table_identity(back[0], nb) && yscr__table_identity(back[1], nb) && yscr__table_identity(back[2], nb)) {
        s->gamma_owned = k + 1;
        *word = "set";
        return 1;
    }
    yscr__gamma_restore(k);   /* a display may take a table and not keep it */
    return 0;
}

static void yscr__mtl_gamma_release(yscr_screen* s) {
    int k, any = 0;
    if (s->gamma_owned) yscr__gamma_restore(s->gamma_owned - 1);
    s->gamma_owned = 0;
    for (k = 0; k < YSCR__GAMMA_MAX; k++) any |= yscr__a_load(&yscr__gamma[k].used);
    if (!any && yscr__gamma_watch) { SDL_RemoveEventWatch(yscr__gamma_quit_watch, NULL); yscr__gamma_watch = 0; }
}

/* The panel's own pixels: the display modes with the native flag
 * (kDisplayModeNativeFlag, 0x02000000), largest first. 0 when none has it. */
static void yscr__mx_native(uint32_t did, int* w, int* h) {
    const void* k[1];
    const void* v[1];
    yscr__cf opts, all;
    long i, n;
    *w = *h = 0;
    k[0] = yscr__mx.dup_low_res;
    v[0] = yscr__mx.cf_true;
    opts = yscr__mx.CFDictionaryCreate(NULL, k, v, 1, yscr__mx.dict_keys, yscr__mx.dict_values);
    all = yscr__mx.CGDisplayCopyAllDisplayModes(did, opts);
    n = all ? yscr__mx.CFArrayGetCount(all) : 0;
    for (i = 0; i < n; i++) {
        yscr__cf md = (yscr__cf)yscr__mx.CFArrayGetValueAtIndex(all, i);
        int mw = (int)yscr__mx.CGDisplayModeGetPixelWidth(md), mh = (int)yscr__mx.CGDisplayModeGetPixelHeight(md);
        if ((yscr__mx.CGDisplayModeGetIOFlags(md) & 0x02000000u) && (int64_t)mw * mh > (int64_t)*w * *h) { *w = mw; *h = mh; }
    }
    if (all) yscr__mac.CFRelease(all);
    if (opts) yscr__mac.CFRelease(opts);
}

/* Test seam, not API: tests/adapt/screen_metal_test.c defines
 * YSCR__MAC_COLOR(c) to change what open() read (an HDR display, a
 * tagged layer), as no such display was attached. */
#ifndef YSCR__MAC_COLOR
#define YSCR__MAC_COLOR(c) ((void)(c))
#endif

/* open(): what the header can read of the display's color path (CODES:
 * code_risk), and the OS gamma ramp for a fullscreen screen unless
 * desc.keep_os_gamma (OS GAMMA). On the main thread, after the presenter's
 * open. */
static void yscr__mtl_display_state(yscr_screen* s, const yscr_desc* desc) {
    yscr__mtl* m = (yscr__mtl*)(void*)s->backend_mem;
    yscr__mac_color c;
    const char* gamma = "unreadable";
    char csname[48] = "";
    uint32_t did;
    yscr__id screen;
    void* pool;
    memset(&c, 0, sizeof c);
    c.windowed = desc->windowed ? 1 : 0;
    c.win_w = s->caps.mode.w;
    c.win_h = s->caps.mode.h;
    s->code_risk = 0;
    if (yscr__mx_load()) {
        s->code_risk = YSCR_CODE_RISK_STATE_UNKNOWN | YSCR_CODE_RISK_GAMMA;
        snprintf(s->os_color, sizeof s->os_color, "os_color=unknown(%s)", yscr__mx.why);
        return;
    }
    pool = yscr__mac.pool_push();
    did = yscr__mx_display(m);
    screen = m->nswin ? yscr__o0(m->nswin, yscr__mac.screen_) : NULL;
    if (screen) {
        c.have_screen = 1;
        c.edr = YSCR__MSG(double, yscr__id, void*)(screen, yscr__mac.sel("maximumExtendedDynamicRangeColorComponentValue"));
        c.edr_potential = YSCR__MSG(double, yscr__id, void*)(
            screen, yscr__mac.sel("maximumPotentialExtendedDynamicRangeColorComponentValue"));
    }
    if (m->layer) {
        yscr__cf cs = YSCR__MSG(yscr__cf, yscr__id, void*)(m->layer, yscr__mac.sel("colorspace"));
        c.wants_edr = YSCR__MSG(signed char, yscr__id, void*)(m->layer, yscr__mac.sel("wantsExtendedDynamicRangeContent")) != 0;
        c.colorspace = YSCR__CS_UNTAGGED;
        if (cs) {
            yscr__id ns = screen ? yscr__o0(screen, yscr__mac.sel("colorSpace")) : NULL;
            yscr__cf dcs = ns ? YSCR__MSG(yscr__cf, yscr__id, void*)(ns, yscr__mac.sel("CGColorSpace")) : NULL;
            yscr__cf nm = yscr__mx.CGColorSpaceCopyName(cs);   /* NULL for an ICC profile's space */
            c.colorspace = dcs && yscr__mx.CFEqual(cs, dcs) ? YSCR__CS_DISPLAY : YSCR__CS_OTHER;
            if (nm) {
                char full[96];
                const char* k;
                if (yscr__mx.CFStringGetCString(nm, full, (long)sizeof full, 0x08000100u)) {
                    k = strncmp(full, "kCGColorSpace", 13) == 0 ? full + 13 : full;
                    snprintf(csname, sizeof csname, "(%s)", k);
                }
                yscr__mac.CFRelease(nm);
            } else {
                yscr__copy(csname, sizeof csname, "(icc)");
            }
        }
    } else {
        c.have_screen = 0;
    }
    if (did) {
        yscr__cf md = yscr__mx.CGDisplayCopyDisplayMode(did);
        if (md) {
            c.mode_w = (int)yscr__mx.CGDisplayModeGetPixelWidth(md);
            c.mode_h = (int)yscr__mx.CGDisplayModeGetPixelHeight(md);
            yscr__mx.CGDisplayModeRelease(md);
        }
        yscr__mx_native(did, &c.native_w, &c.native_h);
        c.gamma_ok = yscr__mx_gamma(s, desc, did, &gamma);
    }
    yscr__mac.pool_pop(pool);
    YSCR__MAC_COLOR(&c);
    s->code_risk = yscr__mac_risk(&c);
    snprintf(s->os_color, sizeof s->os_color, "display=%u color=%s(edr %.2f/%.2f) layer_cs=%s%s panel=%dx%d "
             "mode_px=%dx%d os_gamma=%s nightshift=unknown", (unsigned)did,
             !c.have_screen ? "unknown" : (s->code_risk & YSCR_CODE_RISK_ADVANCED_COLOR) ? "edr-or-matched" : "sdr",
             c.edr, c.edr_potential,
             c.colorspace == YSCR__CS_UNTAGGED ? "untagged" : c.colorspace == YSCR__CS_DISPLAY ? "display" : "other",
             csname, c.native_w, c.native_h, c.mode_w, c.mode_h, gamma);
}

/* --- the panic watchdog (PANIC), macOS -----------------------------------
 * The frame loop owns the main thread, so a hung loop also stops the
 * process's events. A listen-only event tap (CGEventTapCreate at
 * kCGAnnotatedSessionEventTap, on a thread of its own with its own run
 * loop) sees each key as the window server routes it, with the process it
 * goes to (kCGEventTargetUnixProcessID), whatever the main thread does. It
 * takes nothing: SDL still gets every key. The "window thread" of
 * Windows is the main run loop here: an observer on it stamps a
 * heartbeat each time it runs (SDL's pump runs it), and a release is a
 * function on the main queue (dispatch_async_f), which runs only when the
 * main thread pumps. */
#define YSCR__MX_ALIVE_NS 1000000000LL
static struct {
    pthread_t        thread;
    int              have_thread;
    yscr__cf         loop;          /* the watchdog's run loop                 */
    yscr__cf         tap, source;
    yscr__cf         observer;      /* on the main run loop: the heartbeat     */
    volatile int32_t ready, quit, due, panicking, ended;
    int              armed;         /* screens armed                           */
    int32_t          kvk;           /* the key's macOS virtual key code        */
    int32_t          key_down;      /* the tap's own state of the key: repeats */
    yscr_panic_fn    fn;
    void*            ctx;
    volatile int32_t fn_done;
    volatile int64_t beat;          /* the main run loop's last pass, rt ns   */
    volatile int32_t release_req, release_start, release_done;
    volatile int64_t t_panic, t_release;
} yscr__wd;

static void yscr__wd_beat(yscr__cf obs, unsigned long activity, void* info) {
    (void)obs; (void)activity; (void)info;
    yscr__a_store64(&yscr__wd.beat, yscr__now());
}

/* The main thread answered within the last second. */
static int yscr__wd_alive(void) { return yscr__now() - yscr__a_load64(&yscr__wd.beat) < YSCR__MX_ALIVE_NS; }

/* On the main thread, from the main queue: the display goes back to the
 * operator and the process lives. A fullscreen window leaves fullscreen
 * (which puts back a switched mode) and every window is minimized. */
static void yscr__wd_release_main(void* arg) {
    int32_t req = (int32_t)(intptr_t)arg;
    int i;
    yscr__a_store(&yscr__wd.release_start, req);
    for (i = 0; i < YSCR__SLOTS; i++) {
        yscr_screen* s = yscr__slot[i].s;
        if (!s || !s->window || s->backend != YSCR_BACKEND_METAL) continue;
        if (SDL_GetWindowFlags(s->window) & SDL_WINDOW_FULLSCREEN) SDL_SetWindowFullscreen(s->window, false);
        SDL_MinimizeWindow(s->window);
    }
    SDL_ShowCursor();
    yscr__a_store64(&yscr__wd.t_release, yscr__now());
    yscr__a_store(&yscr__wd.release_done, req);
}

static void* yscr__wd_last_words(void* arg) {
    (void)arg;
    if (yscr__wd.fn) yscr__wd.fn(yscr__wd.ctx);
    yscr__a_store(&yscr__wd.fn_done, 1);
    return NULL;
}

/* Test seam, not API: tests/adapt/screen_metal_test.c defines
 * YSCR__WD_END(code) to see the end without it (default _exit). */
#ifndef YSCR__WD_END
#define YSCR__WD_END(code) _exit(code)
#endif

/* The frame loop looks hung: release while the main thread answers, else
 * put back the gamma tables, give panic_fn up to 1 s, and end the process.
 * _exit, not exit(): exit runs atexit handlers, which can wait on locks
 * the hung thread holds. The window server takes down the windows and
 * puts back the tables of a process that ended (measured). */
static void yscr__panic(void) {
    int64_t now = yscr__now();
    int k;
    if (!yscr__a_cas(&yscr__wd.panicking, 0, 1)) return;
    yscr__a_store64(&yscr__wd.t_panic, now);
    if (yscr__wd_alive() && yscr__mx.dispatch_async_f && yscr__mx.main_q) {
        int32_t req = yscr__a_inc(&yscr__wd.release_req);
        yscr__mx.dispatch_async_f(yscr__mx.main_q, (void*)(intptr_t)req, yscr__wd_release_main);
        if (yscr__mx.CFRunLoopWakeUp && yscr__mx.CFRunLoopGetMain) yscr__mx.CFRunLoopWakeUp(yscr__mx.CFRunLoopGetMain());
        /* 1 s for the main thread to begin, 5 s for it to end (Windows'
         * numbers: leaving fullscreen in a switched mode takes over 1 s) */
        for (k = 0; k < 500 && yscr__a_load(&yscr__wd.release_done) != req &&
                    (k < 100 || yscr__a_load(&yscr__wd.release_start) == req); k++)
            yrt_sleep_until(yscr__now() + 10000000, 0);
        if (yscr__a_load(&yscr__wd.release_done) == req) {
            yscr__gamma_restore_all();
            yscr__panic_records(now, 1);
            yscr__abort_push(YSCR_ABORT_PANIC, YSCR__AB_HOOK, 0, 0, now);
            yscr__a_store(&yscr__released, 1);
            yscr__a_store(&yscr__wd.panicking, 0);
            return;
        }
    }
    if (yscr__wd.tap) yscr__mx.CGEventTapEnable(yscr__wd.tap, 0);
    yscr__panic_records(now, 0);
    yscr__gamma_restore_all();
    if (yscr__wd.fn) {
        pthread_t th;
        yscr__a_store(&yscr__wd.fn_done, 0);
        if (pthread_create(&th, NULL, yscr__wd_last_words, NULL) == 0) {
            pthread_detach(th);
            for (k = 0; k < 100 && !yscr__a_load(&yscr__wd.fn_done); k++) yrt_sleep_until(yscr__now() + 10000000, 0);
        }
    }
    YSCR__WD_END(YSCR_PANIC_EXIT_CODE);
    yscr__a_store(&yscr__wd.panicking, 0);   /* the test seam returned */
}

/* One key from the tap: its virtual key code, down or up, the flags, the
 * process it goes to and whether a process posted it. Returns 1 when the
 * panic rule is met. The tap's thread; the core test calls it too. */
static int yscr__wd_key(int32_t kvk, int down, uint64_t flags, int64_t target_pid, int injected) {
    if (kvk != yscr__wd.kvk) return 0;
    if (!yscr__abort_edge(&yscr__wd.key_down, down)) return 0;
    /* a key for this process only: another program in front takes its own keys */
    if (target_pid != (int64_t)getpid()) return 0;
    return yscr__abort_key(yscr__ab.key, yscr__cg_mods(flags), yscr__now(),
                           YSCR__AB_HOOK | (injected ? YSCR__AB_INJECTED : 0u));
}

/* A key as the tap reads it; a panic due runs on the watchdog's thread,
 * after the callback. tests/adapt/screen_metal_test.c calls it from a
 * thread of its own, as a tap would, when no key can be posted. */
static void yscr__wd_feed(int32_t kvk, int down, uint64_t flags, int64_t target_pid, int injected) {
    if (yscr__wd_key(kvk, down, flags, target_pid, injected) && yscr__wd.loop) {
        yscr__a_store(&yscr__wd.due, 1);
        yscr__mx.CFRunLoopStop(yscr__wd.loop);
    }
}

/* Every key of the session passes here while the watchdog is armed. The
 * tap only listens, so a slow callback delays no key; it does a few
 * compares and leaves the panic to its thread's loop. */
static void* yscr__wd_tap(void* proxy, uint32_t type, void* event, void* info) {
    (void)proxy; (void)info;
    if (type == 0xFFFFFFFEu || type == 0xFFFFFFFFu) {   /* disabled by timeout or by user input: on again */
        if (yscr__wd.tap) yscr__mx.CGEventTapEnable(yscr__wd.tap, 1);
        return event;
    }
    if ((type == 10u || type == 11u) && event) {        /* kCGEventKeyDown, kCGEventKeyUp */
        int32_t kvk = (int32_t)yscr__mx.CGEventGetIntegerValueField(event, 9);   /* kCGKeyboardEventKeycode */
        if (kvk == yscr__wd.kvk)
            yscr__wd_feed(kvk, type == 10u, yscr__mx.CGEventGetFlags(event),
                          yscr__mx.CGEventGetIntegerValueField(event, 40),          /* kCGEventTargetUnixProcessID */
                          yscr__mx.CGEventGetIntegerValueField(event, 41) != 0);    /* kCGEventSourceUnixProcessID */
    }
    return event;
}

static void* yscr__wd_main(void* arg) {
    (void)arg;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);   /* a busy frame thread must not hold it up */
    yscr__wd.loop = yscr__mx.CFRunLoopGetCurrent();
    yscr__wd.tap = yscr__mx.CGEventTapCreate(2u /* kCGAnnotatedSessionEventTap */, 0u /* head */,
                                             1u /* kCGEventTapOptionListenOnly */, (1ull << 10) | (1ull << 11),
                                             yscr__wd_tap, NULL);
    yscr__wd.source = yscr__wd.tap ? yscr__mx.CFMachPortCreateRunLoopSource(NULL, yscr__wd.tap, 0) : NULL;
    if (yscr__wd.source) yscr__mx.CFRunLoopAddSource(yscr__wd.loop, yscr__wd.source, yscr__mac.cfDefaultMode);
    yscr__a_store(&yscr__wd.ready, yscr__wd.source ? 1 : -1);
    if (!yscr__wd.source) return NULL;
    while (!yscr__a_load(&yscr__wd.quit)) {
        yscr__mac.CFRunLoopRunInMode(yscr__mac.cfDefaultMode, 0.5, 0);
        if (yscr__a_cas(&yscr__wd.due, 1, 0)) yscr__panic();
    }
    yscr__mx.CFMachPortInvalidate(yscr__wd.tap);
    yscr__mac.CFRelease(yscr__wd.source);
    yscr__mac.CFRelease(yscr__wd.tap);
    yscr__wd.source = yscr__wd.tap = NULL;
    yscr__a_store(&yscr__wd.ended, 1);
    return NULL;
}

/* The first armed screen starts the watchdog, with its desc's numbers. On
 * the main thread (open()). */
static const char* yscr__wd_arm(yscr_screen* s, const yscr_desc* d) {
    if (yscr__wd.armed == 0) {
        const char* e = yscr__mx_load();
        uint32_t key = yscr__ab.key, sc = 0;
        int k;
        if (e) return e;
        if (key >= 'a' && key <= 'z') sc = (uint32_t)SDL_GetScancodeFromKey((SDL_Keycode)key, NULL);
        else if (key >= '0' && key <= '9') sc = (uint32_t)SDL_GetScancodeFromKey((SDL_Keycode)key, NULL);
        if (!sc) sc = yscr__scancode_us(key);
        yscr__wd.kvk = yscr__kvk_of(sc);
        if (yscr__wd.kvk < 0) return "desc.panic: the abort key has no macOS key code";
        yscr__wd.key_down = 0;
        yscr__wd.fn = d->panic_fn;
        yscr__wd.ctx = d->panic_ctx;
        yscr__wd.panicking = yscr__wd.due = yscr__wd.quit = yscr__wd.ready = yscr__wd.ended = 0;
        yscr__a_store64(&yscr__wd.beat, yscr__now());
        if (pthread_create(&yscr__wd.thread, NULL, yscr__wd_main, NULL) != 0) return "desc.panic: no watchdog thread";
        yscr__wd.have_thread = 1;
        for (k = 0; k < 200 && !yscr__a_load(&yscr__wd.ready); k++) yrt_sleep_until(yscr__now() + 10000000, 0);
        if (yscr__a_load(&yscr__wd.ready) != 1) {
            yscr__a_store(&yscr__wd.quit, 1);
            if (yscr__a_load(&yscr__wd.ready) == 0 && yscr__wd.loop) yscr__mx.CFRunLoopStop(yscr__wd.loop);
            pthread_join(yscr__wd.thread, NULL);
            yscr__wd.have_thread = 0;
            yscr__wd.loop = NULL;
            return "desc.panic: macOS refused the keyboard event tap: allow this program (or the terminal or app "
                   "that runs it) in System Settings > Privacy & Security > Input Monitoring";
        }
        yscr__wd.observer = yscr__mx.CFRunLoopObserverCreate(NULL, 1ul | 32ul | 128ul /* entry, before waiting, exit */,
                                                             1, 0, yscr__wd_beat, NULL);
        if (yscr__wd.observer)
            yscr__mx.CFRunLoopAddObserver(yscr__mx.CFRunLoopGetMain(), yscr__wd.observer, yscr__mac.cfCommonModes);
        yscr__panic_config(d->panic_presses ? d->panic_presses : 3, d->panic_window_ns ? d->panic_window_ns : YRT_S(2),
                           d->panic_grace_ns ? d->panic_grace_ns : YRT_S(10));
    }
    yscr__wd.armed++;
    s->panic_armed = 1;
    return NULL;
}

static void yscr__wd_disarm(yscr_screen* s) {
    if (s->panic_armed != 1) return;
    s->panic_armed = 0;
    if (--yscr__wd.armed > 0) return;
    yscr__panic_config(0, 0, 0);
    if (yscr__wd.observer) {
        yscr__mx.CFRunLoopRemoveObserver(yscr__mx.CFRunLoopGetMain(), yscr__wd.observer, yscr__mac.cfCommonModes);
        yscr__mac.CFRelease(yscr__wd.observer);
        yscr__wd.observer = NULL;
    }
    yscr__a_store(&yscr__wd.quit, 1);
    if (yscr__wd.loop) { yscr__mx.CFRunLoopStop(yscr__wd.loop); yscr__mx.CFRunLoopWakeUp(yscr__wd.loop); }
    /* A panic in progress may wait for a release on the main queue, and
     * this is the main thread: run its loop until the watchdog ends, or
     * the release would never run and the panic would end the process. */
    if (yscr__wd.have_thread) {
        int k;
        for (k = 0; k < 800 && !yscr__a_load(&yscr__wd.ended); k++)
            yscr__mac.CFRunLoopRunInMode(yscr__mac.cfDefaultMode, 0.01, 1);
        pthread_join(yscr__wd.thread, NULL);
    }
    yscr__wd.have_thread = 0;
    yscr__wd.loop = NULL;
}

/* --- the raw mouse reader (desc.raw_mice; INPUT, "Raw mice"), macOS --------
 * One per process: an IOHIDManager for mice (usage page 1, usage 2) on a
 * thread of its own, its run loop on that thread. IOKit parses each
 * report and calls back per element (yscr__hid_add groups them again);
 * each report carries the time the HID driver took it
 * (IOHIDValueGetTimeStamp, mach time: the ysp_rt clock from ysp/rt.h
 * v0.10.0). The devices are not seized: the cursor moves as before. As on
 * Windows, reports count only while this process is the active app. */
#define YSCR__RM_DEVS 16
static struct {
    volatile int32_t users;
    pthread_t        thread;
    yscr__cf         loop, mgr, observer;
    volatile int32_t ready, quit;
    int32_t          open_rc;                /* IOHIDManagerOpen's IOReturn       */
    int64_t          mach_off;               /* ysp_rt minus mach ns              */
    yscr__id         app;                    /* NSRunningApplication.currentApplication */
    yscr__hid_acc    acc;
    volatile int32_t reports, dropped;       /* pushed; dropped while not active  */
    volatile int32_t stale, empty;           /* values: yscr__hid_stale, _empty   */
    int64_t          t_start;                /* ysp_rt ns just before IOHIDManagerOpen */
    /* the devices, for the frame thread's YSCR_EV_DEVICE records */
    volatile int32_t dev_lock, dev_gen;
    struct { uint32_t id; int32_t present; void* ref; int64_t newest; char name[24]; } dev[YSCR__RM_DEVS];
} yscr__rm;

static uint32_t yscr__rm_dev_id(yscr__cf dev) {
    uint64_t rid = 0;
    uint32_t svc = dev ? yscr__mx.IOHIDDeviceGetService(dev) : 0;
    if (svc) yscr__mx.IORegistryEntryGetRegistryEntryID(svc, &rid);
    return (uint32_t)rid ? (uint32_t)rid : (uint32_t)(uintptr_t)dev;
}

static void yscr__rm_dev_set(yscr__cf dev, int present) {
    uint32_t id = yscr__rm_dev_id(dev);
    int i, at = -1;
    while (!yscr__a_cas(&yscr__rm.dev_lock, 0, 1)) { }
    for (i = 0; i < YSCR__RM_DEVS; i++) if (yscr__rm.dev[i].id == id) at = i;
    if (at < 0 && present)
        for (i = 0; i < YSCR__RM_DEVS && at < 0; i++) if (!yscr__rm.dev[i].id) at = i;
    if (at >= 0 && yscr__rm.dev[at].present != present) {
        yscr__cf name = present ? yscr__mx.IOHIDDeviceGetProperty(dev, yscr__mx.product) : NULL;
        yscr__rm.dev[at].id = id;
        yscr__rm.dev[at].present = present;
        yscr__rm.dev[at].ref = present ? dev : NULL;
        yscr__rm.dev[at].newest = 0;
        if (present) {
            yscr__rm.dev[at].name[0] = 0;
            char full[128];   /* CFStringGetCString writes nothing when the name does not fit */
            if (name && yscr__mx.CFGetTypeID(name) == yscr__mx.CFStringGetTypeID() &&
                yscr__mx.CFStringGetCString(name, full, (long)sizeof full, 0x08000100u))
                yscr__copy(yscr__rm.dev[at].name, sizeof yscr__rm.dev[at].name, full);
        }
        yscr__a_inc(&yscr__rm.dev_gen);
    }
    yscr__a_store(&yscr__rm.dev_lock, 0);
}

/* The reader's thread: a device's id by its IOHIDDeviceRef, from the
 * table its own callbacks keep (one IORegistry call per device, not per
 * value). */
static uint32_t yscr__rm_id_of(yscr__cf dev, int64_t** newest) {
    int i;
    *newest = NULL;
    for (i = 0; i < YSCR__RM_DEVS; i++)
        if (yscr__rm.dev[i].ref == dev && dev) { *newest = &yscr__rm.dev[i].newest; return yscr__rm.dev[i].id; }
    return yscr__rm_dev_id(dev);
}

static void yscr__rm_matched(void* ctx, int32_t rc, void* sender, void* dev) { (void)ctx; (void)rc; (void)sender; yscr__rm_dev_set(dev, 1); }
static void yscr__rm_removed(void* ctx, int32_t rc, void* sender, void* dev) { (void)ctx; (void)rc; (void)sender; yscr__rm_dev_set(dev, 0); }

/* Test seams, not API: tests/adapt/screen_metal_test.c defines
 * YSCR__RM_ARRIVAL(t) to compare each kept value's stamp with its arrival,
 * and YSCR__RM_VALUE(page, usage, v, t, stale) to log every value. */
#ifndef YSCR__RM_ARRIVAL
#define YSCR__RM_ARRIVAL(t) ((void)(t))
#endif
#ifndef YSCR__RM_VALUE
#define YSCR__RM_VALUE(page, usage, v, t, stale) ((void)0)
#endif

/* A report onto the input bridge, as Windows' reader does: only while the
 * process is the active app (NSRunningApplication's state, which the main
 * run loop updates). */
static void yscr__rm_push(const yscr_mouse_event* e) {
    yin_event ev[12];
    int k, n;
    if (yscr__rm.app && !YSCR__MSG(signed char, yscr__id, void*)(yscr__rm.app, yscr__mac.sel("isActive"))) {
        yscr__a_inc(&yscr__rm.dropped);
        return;
    }
    n = yin_from_mouse(e, ev, 12);
    if (n > 0) yscr__a_inc(&yscr__rm.reports);
    for (k = 0; k < n; k++) yscr__in_push(&ev[k], 1);
}

/* One value: the empty and stale rules, then the report it belongs to, in
 * acc (the reader's; the Metal test passes its own). The reader's thread,
 * and the Metal test's with its own acc and newest. */
#define YSCR__RM_KEPT  0
#define YSCR__RM_STALE 1
#define YSCR__RM_EMPTY 2
static void yscr__rm_take(yscr__hid_acc* acc, uint32_t device, int64_t* newest, int64_t t, uint32_t page,
                          uint32_t usage, int64_t v, int relative, int64_t lmin, int64_t lmax) {
    yscr_mouse_event done;
    if (yscr__hid_empty(relative, v)) {
        YSCR__RM_VALUE(page, usage, v, t, YSCR__RM_EMPTY);
        yscr__a_inc(&yscr__rm.empty);
        return;
    }
    if (yscr__hid_stale(t, yscr__rm.t_start, newest ? *newest : 0)) {
        YSCR__RM_VALUE(page, usage, v, t, YSCR__RM_STALE);
        yscr__a_inc(&yscr__rm.stale);
        return;
    }
    YSCR__RM_VALUE(page, usage, v, t, YSCR__RM_KEPT);
    if (newest && t > *newest) *newest = t;
    YSCR__RM_ARRIVAL(t);
    if (yscr__hid_add(acc, device, t, page, usage, v, relative, lmin, lmax, &done)) yscr__rm_push(&done);
}

static void yscr__rm_value(void* ctx, int32_t rc, void* sender, void* value) {
    yscr__cf el;
    int64_t* newest;
    uint32_t device;
    (void)ctx; (void)rc; (void)sender;
    if (!value) return;
    el = yscr__mx.IOHIDValueGetElement(value);
    if (!el) return;
    device = yscr__rm_id_of(yscr__mx.IOHIDElementGetDevice(el), &newest);
    yscr__rm_take(&yscr__rm.acc, device, newest, (int64_t)yscr__mach_ns(yscr__mx.IOHIDValueGetTimeStamp(value)) + yscr__rm.mach_off,
                  yscr__mx.IOHIDElementGetUsagePage(el), yscr__mx.IOHIDElementGetUsage(el),
                  (int64_t)yscr__mx.IOHIDValueGetIntegerValue(value), yscr__mx.IOHIDElementIsRelative(el) != 0,
                  (int64_t)yscr__mx.IOHIDElementGetLogicalMin(el), (int64_t)yscr__mx.IOHIDElementGetLogicalMax(el));
}

/* The run loop goes idle: every value of the last report has come. */
static void yscr__rm_idle(yscr__cf obs, unsigned long activity, void* info) {
    yscr_mouse_event done;
    (void)obs; (void)activity; (void)info;
    if (yscr__hid_flush(&yscr__rm.acc, &done)) yscr__rm_push(&done);
}

static void* yscr__rm_main(void* arg) {
    const void* k[2];
    const void* v[2];
    int32_t page = 1, usage = 2;
    yscr__cf match = NULL, devs;
    void* pool;
    (void)arg;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);   /* SDL's raw keyboard thread's rank on Windows */
    pool = yscr__mac.pool_push();
    yscr__rm.loop = yscr__mx.CFRunLoopGetCurrent();
    k[0] = yscr__mx_str("DeviceUsagePage");
    k[1] = yscr__mx_str("DeviceUsage");
    v[0] = yscr__mx.CFNumberCreate(NULL, 3 /* kCFNumberSInt32Type */, &page);
    v[1] = yscr__mx.CFNumberCreate(NULL, 3, &usage);
    if (k[0] && k[1] && v[0] && v[1]) match = yscr__mx.CFDictionaryCreate(NULL, k, v, 2, yscr__mx.dict_keys, yscr__mx.dict_values);
    yscr__rm.mgr = yscr__mx.IOHIDManagerCreate(NULL, 0);
    yscr__rm.open_rc = -1;
    if (yscr__rm.mgr && match) {
        yscr__mx.IOHIDManagerSetDeviceMatching(yscr__rm.mgr, match);
        yscr__mx.IOHIDManagerRegisterDeviceMatchingCallback(yscr__rm.mgr, yscr__rm_matched, NULL);
        yscr__mx.IOHIDManagerRegisterDeviceRemovalCallback(yscr__rm.mgr, yscr__rm_removed, NULL);
        yscr__mx.IOHIDManagerRegisterInputValueCallback(yscr__rm.mgr, yscr__rm_value, NULL);
        yscr__mx.IOHIDManagerScheduleWithRunLoop(yscr__rm.mgr, yscr__rm.loop, yscr__mac.cfDefaultMode);
        yscr__rm.t_start = yscr__now();
        yscr__rm.open_rc = yscr__mx.IOHIDManagerOpen(yscr__rm.mgr, 0);
    }
    for (page = 0; page < 2; page++) {
        if (k[page]) yscr__mac.CFRelease(k[page]);
        if (v[page]) yscr__mac.CFRelease(v[page]);
    }
    if (match) yscr__mac.CFRelease(match);
    if (yscr__rm.open_rc == 0) {   /* the mice there now, before the frame thread reads the list */
        devs = yscr__mx.IOHIDManagerCopyDevices(yscr__rm.mgr);
        if (devs) {
            const void* list[YSCR__RM_DEVS];
            long i, n = yscr__mx.CFSetGetCount(devs);
            if (n > YSCR__RM_DEVS) n = YSCR__RM_DEVS;
            if (n > 0) { yscr__mx.CFSetGetValues(devs, list); for (i = 0; i < n; i++) yscr__rm_dev_set((yscr__cf)list[i], 1); }
            yscr__mac.CFRelease(devs);
        }
        yscr__rm.observer = yscr__mx.CFRunLoopObserverCreate(NULL, 32ul /* before waiting */, 1, 0, yscr__rm_idle, NULL);
        if (yscr__rm.observer) yscr__mx.CFRunLoopAddObserver(yscr__rm.loop, yscr__rm.observer, yscr__mac.cfDefaultMode);
    }
    yscr__mac.pool_pop(pool);
    yscr__a_store(&yscr__rm.ready, yscr__rm.open_rc == 0 ? 1 : -1);
    if (yscr__rm.open_rc == 0)
        while (!yscr__a_load(&yscr__rm.quit)) yscr__mac.CFRunLoopRunInMode(yscr__mac.cfDefaultMode, 0.5, 0);
    if (yscr__rm.observer) {
        yscr__mx.CFRunLoopRemoveObserver(yscr__rm.loop, yscr__rm.observer, yscr__mac.cfDefaultMode);
        yscr__mac.CFRelease(yscr__rm.observer);
        yscr__rm.observer = NULL;
    }
    if (yscr__rm.mgr) {
        if (yscr__rm.open_rc == 0) yscr__mx.IOHIDManagerClose(yscr__rm.mgr, 0);
        yscr__mx.IOHIDManagerUnscheduleFromRunLoop(yscr__rm.mgr, yscr__rm.loop, yscr__mac.cfDefaultMode);
        yscr__mac.CFRelease(yscr__rm.mgr);
        yscr__rm.mgr = NULL;
    }
    return NULL;
}

/* The first raw_mice screen starts the reader; on the main thread. */
static const char* yscr__rm_start(int64_t mach_off) {
    static char why[200];
    const char* e;
    int k;
    if (yscr__a_inc(&yscr__rm.users) > 1) return NULL;
    e = yscr__mx_load();
    if (e) { yscr__a_store(&yscr__rm.users, 0); return e; }
#if YRT_VERSION_MAJOR > 0 || YRT_VERSION_MINOR >= 10
    (void)mach_off;
    yscr__rm.mach_off = 0;   /* ysp/rt.h reads mach time */
#else
    yscr__rm.mach_off = mach_off;
#endif
    memset(&yscr__rm.acc, 0, sizeof yscr__rm.acc);
    memset(yscr__rm.dev, 0, sizeof yscr__rm.dev);
    yscr__rm.reports = yscr__rm.dropped = yscr__rm.stale = yscr__rm.empty = 0;
    yscr__rm.ready = yscr__rm.quit = 0;
    {
        void* pool = yscr__mac.pool_push();
        yscr__id cls = yscr__mac.cls("NSRunningApplication");
        yscr__rm.app = cls ? yscr__o0(cls, yscr__mac.sel("currentApplication")) : NULL;
        if (yscr__rm.app) yscr__v0(yscr__rm.app, yscr__mac.retain);
        yscr__mac.pool_pop(pool);
    }
    if (pthread_create(&yscr__rm.thread, NULL, yscr__rm_main, NULL) != 0) {
        YSCR__MRELEASE(yscr__rm.app);
        yscr__a_store(&yscr__rm.users, 0);
        return "desc.raw_mice: no reader thread";
    }
    for (k = 0; k < 200 && !yscr__a_load(&yscr__rm.ready); k++) yrt_sleep_until(yscr__now() + 10000000, 0);
    if (yscr__a_load(&yscr__rm.ready) != 1) {
        uint32_t access = yscr__mx.IOHIDCheckAccess ? yscr__mx.IOHIDCheckAccess(1u /* listen event */) : 2u;
        yscr__a_store(&yscr__rm.quit, 1);
        if (yscr__rm.loop) yscr__mx.CFRunLoopStop(yscr__rm.loop);
        pthread_join(yscr__rm.thread, NULL);
        YSCR__MRELEASE(yscr__rm.app);
        yscr__a_store(&yscr__rm.users, 0);
        snprintf(why, sizeof why, "desc.raw_mice: IOHIDManagerOpen for mice failed (IOReturn 0x%x, Input Monitoring "
                 "%s): allow this program in System Settings > Privacy & Security > Input Monitoring",
                 (unsigned)yscr__rm.open_rc, access == 0 ? "granted" : access == 1 ? "denied" : "not decided");
        return why;
    }
    return NULL;
}

static void yscr__rm_stop(void) {
    if (yscr__a_load(&yscr__rm.users) <= 0) return;
    yscr__a_dec(&yscr__rm.users);
    if (yscr__a_load(&yscr__rm.users) > 0) return;
    yscr__a_store(&yscr__rm.quit, 1);
    if (yscr__rm.loop) { yscr__mx.CFRunLoopStop(yscr__rm.loop); yscr__mx.CFRunLoopWakeUp(yscr__rm.loop); }
    pthread_join(yscr__rm.thread, NULL);
    yscr__rm.loop = NULL;
    YSCR__MRELEASE(yscr__rm.app);
}

/* Once a frame (begin()): the reader's devices as YSCR_EV_DEVICE records,
 * so its reports carry no YIN_UNLISTED: present at open, added and
 * removed later. seen: the device generation the screen logged. */
static void yscr__rm_devices(yscr_screen* s, int32_t* seen, uint32_t change) {
    int i, gen = yscr__a_load(&yscr__rm.dev_gen);
    if (gen == *seen) return;
    while (!yscr__a_cas(&yscr__rm.dev_lock, 0, 1)) { }
    for (i = 0; i < YSCR__RM_DEVS; i++) {
        if (!yscr__rm.dev[i].id) continue;
        yscr__device_log(s, YSCR_DEV_MOUSE, yscr__rm.dev[i].present ? change : YSCR_DEV_REMOVED, yscr__rm.dev[i].id,
                         yscr__rm.dev[i].present ? yscr__rm.dev[i].name : NULL);
    }
    yscr__a_store(&yscr__rm.dev_lock, 0);
    *seen = gen;
}

#endif /* YSCR__METAL */

/* --- DXGI flip presenter (Windows 10 and 11) ------------------------------ */

#if defined(YSCR__DXGI)

/* COM from C and from C++ without CINTERFACE, so the implementation file
 * may include other COM headers in either language. */
#ifdef __cplusplus
    #define YSCR__CALL(o, m, ...) ((o)->m(__VA_ARGS__))
    #define YSCR__CALL0(o, m)     ((o)->m())
    #define YSCR__IID(x)          (x)
#else
    #define YSCR__CALL(o, m, ...) ((o)->lpVtbl->m((o), __VA_ARGS__))
    #define YSCR__CALL0(o, m)     ((o)->lpVtbl->m(o))
    #define YSCR__IID(x)          (&(x))
#endif
#define YSCR__RELEASE(o) do { if (o) { YSCR__CALL0((o), Release); (o) = NULL; } } while (0)

/* Own copies of the IIDs, so nothing links dxguid. */
static const IID yscr__IID_IDXGIFactory1 = {0x770aae78,0xf26f,0x4dba,{0xa8,0x29,0x25,0x3c,0x83,0xd1,0xb3,0x87}};
static const IID yscr__IID_IDXGIFactory2 = {0x50c83a1c,0xe072,0x4c48,{0x87,0xb0,0x36,0x30,0xfa,0x36,0xa6,0xd0}};
static const IID yscr__IID_IDXGIFactory5 = {0x7632e1f5,0xee65,0x4dca,{0x87,0xfd,0x84,0xcd,0x75,0xf8,0x83,0x8d}};
static const IID yscr__IID_IDXGIDevice   = {0x54ec77fa,0x1377,0x44e6,{0x8c,0x32,0x88,0xfd,0x5f,0x44,0xc8,0x4c}};
static const IID yscr__IID_IDXGISwapChain2 = {0xa8be2ac4,0x199f,0x4946,{0xb3,0x31,0x79,0x59,0x9f,0xb9,0x8d,0xe7}};
static const IID yscr__IID_IDXGISwapChainMedia = {0xdd95b90b,0xf05f,0x4f6a,{0xbd,0x65,0x25,0xbf,0xb2,0x64,0xbd,0x84}};
static const IID yscr__IID_ID3D11DeviceContext1 = {0xbb2c6faa,0xb5fb,0x4082,{0x8e,0x6b,0x38,0x8b,0x8c,0xfa,0x90,0xe1}};
static const IID yscr__IID_ID3D11Texture2D = {0x6f15aaf2,0xd208,0x4e89,{0x9a,0xb4,0x48,0x95,0x35,0xd3,0x4f,0x9c}};

static const IID yscr__IID_ID3D11Device5 = {0x8ffde202,0xa0e7,0x45df,{0x9e,0x01,0xe8,0x37,0x80,0x1b,0x5e,0xa0}};
static const IID yscr__IID_ID3D11DeviceContext4 = {0x917600da,0xf58c,0x4c33,{0x98,0xd8,0x3e,0x15,0xb3,0x90,0xfa,0x24}};
static const IID yscr__IID_ID3D11Fence = {0xaffde9d1,0x1df7,0x4bb7,{0x8a,0x34,0x0f,0x46,0x25,0x1d,0xab,0x80}};
/* ID3D10Multithread has the same IID and the same slots. */
static const IID yscr__IID_ID3D11Multithread = {0x9b7e4e00,0x342c,0x4106,{0xa1,0x9f,0x4f,0x27,0x04,0xf6,0x89,0xf0}};

/* desc.d3d11_video: a device a decoder can share (NATIVE HANDLES). */
static UINT yscr__device_flags(const yscr_presenter_open* in) {
    return (UINT)D3D11_CREATE_DEVICE_BGRA_SUPPORT | (in->d3d11_video ? (UINT)D3D11_CREATE_DEVICE_VIDEO_SUPPORT : 0u);
}

static void yscr__device_error(const yscr_presenter_open* in, HRESULT hr, char* err, size_t err_cap) {
    if (in->d3d11_video)
        yscr__set_error(err, err_cap, "ysp_screen: desc.d3d11_video: D3D11CreateDevice with VIDEO_SUPPORT failed "
                          "0x%08lx; the adapter may have no D3D11 video support", (unsigned long)hr);
    else
        yscr__set_error(err, err_cap, "ysp_screen: D3D11CreateDevice 0x%08lx", (unsigned long)hr);
}

/* A decoder thread then shares the immediate context with the frame
 * thread; protection takes a lock on each call of either. */
static void yscr__device_protect(const yscr_presenter_open* in, ID3D11Device* dev) {
    ID3D11Multithread* mt = NULL;
    if (!in->d3d11_video) return;
    if (SUCCEEDED(YSCR__CALL(dev, QueryInterface, YSCR__IID(yscr__IID_ID3D11Multithread), (void**)&mt)) && mt) {
        YSCR__CALL(mt, SetMultithreadProtected, TRUE);
        YSCR__RELEASE(mt);
    }
}

/* Codes, the read-back and the GPU fence: the same on both Windows swap
 * paths, so one copy. */
#define YSCR__STAGE_W 8192
typedef struct yscr__d3dcodes {
    ID3D11DeviceContext4*   dctx4;
    ID3D11Fence*            fence;
    ID3D11Texture2D*        staging;         /* YSCR__STAGE_W x 1, read back */
    const yscr_code_draw* staged;          /* what was copied last present   */
    int32_t                 n_staged;
    uint32_t*               checked;
    uint32_t*               failed;
} yscr__d3dcodes;

/* Rows of up to this many pixels are drawn one ClearView per pixel; longer
 * ones with one UpdateSubresource (measured: see CODES in STATUS). */
static int yscr__row_clear_max = 8;

static void yscr__d3d_color(uint32_t v, float c[4]) {
    /* code / 255 in double, rounded once to float: the conversion back to
     * UNORM8 rounds to the code (checked at open by the self test) */
    c[0] = (float)((double)(v & 0xFFu) / 255.0);
    c[1] = (float)((double)((v >> 8) & 0xFFu) / 255.0);
    c[2] = (float)((double)((v >> 16) & 0xFFu) / 255.0);
    c[3] = 1.0f;
}

static void yscr__d3d_draw_codes(ID3D11DeviceContext* dc, ID3D11DeviceContext1* dc1, ID3D11RenderTargetView* rtv,
                                   ID3D11Resource* tex, const yscr_code_draw* codes, int n) {
    int i, k;
    for (i = 0; i < n; i++) {
        const yscr_code_draw* c = &codes[i];
        D3D11_RECT r;
        float col[4];
        if (!c->px) {
            r.left = c->x; r.top = c->y; r.right = c->x + c->w; r.bottom = c->y + c->h;
            yscr__d3d_color(c->value, col);
            YSCR__CALL(dc1, ClearView, (ID3D11View*)rtv, col, &r, 1);
        } else if (c->w <= yscr__row_clear_max || !tex) {
            for (k = 0; k < c->w; k++) {
                r.left = c->x + k; r.top = c->y; r.right = c->x + k + 1; r.bottom = c->y + 1;
                yscr__d3d_color(c->px[k], col);
                YSCR__CALL(dc1, ClearView, (ID3D11View*)rtv, col, &r, 1);
            }
        } else {
            uint32_t row[YSCR_CODE_ROW_PIXELS];
            D3D11_BOX b;
            int w = c->w < YSCR_CODE_ROW_PIXELS ? c->w : YSCR_CODE_ROW_PIXELS;
            for (k = 0; k < w; k++) row[k] = 0xFF000000u | (c->px[k] & 0xFFFFFFu);   /* RGBA8 in memory */
            b.left = (UINT)c->x; b.right = (UINT)(c->x + w); b.top = (UINT)c->y; b.bottom = (UINT)(c->y + 1);
            b.front = 0; b.back = 1;
            YSCR__CALL(dc, UpdateSubresource, tex, 0, &b, row, (UINT)(w * 4), 0);
        }
    }
}

/* The read-back: the first row of each code is copied to a staging texture
 * on one present and mapped on the next, when the GPU has long finished,
 * so the frame loop never waits on it. */
static void yscr__d3d_verify_check(ID3D11DeviceContext* dc, yscr__d3dcodes* q) {
    D3D11_MAPPED_SUBRESOURCE m;
    int i, k, x = 0;
    if (!q->staged || !q->staging) return;
    if (SUCCEEDED(YSCR__CALL(dc, Map, (ID3D11Resource*)q->staging, 0, D3D11_MAP_READ, 0, &m))) {
        const uint32_t* row = (const uint32_t*)m.pData;
        for (i = 0; i < q->n_staged; i++) {
            const yscr_code_draw* c = &q->staged[i];
            int w = c->px ? c->w : (c->w < 64 ? c->w : 64), bad = 0;
            for (k = 0; k < w && x + k < YSCR__STAGE_W; k++) {
                uint32_t want = c->px ? c->px[k] : c->value;
                if ((row[x + k] & 0xFFFFFFu) != (want & 0xFFFFFFu)) bad = 1;
            }
            x += w;
            if (q->checked) (*q->checked)++;
            if (bad && q->failed) (*q->failed)++;
        }
        YSCR__CALL(dc, Unmap, (ID3D11Resource*)q->staging, 0);
    }
    q->staged = NULL;
}

static void yscr__d3d_verify_copy(ID3D11DeviceContext* dc, yscr__d3dcodes* q, ID3D11Resource* tex,
                                    const yscr_code_draw* codes, int n) {
    int i, x = 0;
    if (!q->staging || !tex || n < 1) return;
    for (i = 0; i < n; i++) {
        const yscr_code_draw* c = &codes[i];
        int w = c->px ? c->w : (c->w < 64 ? c->w : 64);
        D3D11_BOX b;
        if (x + w > YSCR__STAGE_W) w = YSCR__STAGE_W - x;
        if (w <= 0) break;
        b.left = (UINT)c->x; b.right = (UINT)(c->x + w); b.top = (UINT)c->y; b.bottom = (UINT)(c->y + 1);
        b.front = 0; b.back = 1;
        YSCR__CALL(dc, CopySubresourceRegion, (ID3D11Resource*)q->staging, 0, (UINT)x, 0, 0, tex, 0, &b);
        x += w;
    }
    q->staged = codes;
    q->n_staged = n;
}

/* Open: the fence, the staging texture, and the self test: every value of
 * every channel through both drawing paths, read back. */
static void yscr__d3d_codes_open(ID3D11Device* dev, ID3D11DeviceContext* dc, ID3D11DeviceContext1* dc1,
                                   const yscr_presenter_open* in, yscr__d3dcodes* q) {
    ID3D11Device5* dev5 = NULL;
    memset(q, 0, sizeof *q);
    q->checked = in->code_checked;
    q->failed = in->code_failed;
    if (in->want_gpu_done) {
        YSCR__CALL(dev, QueryInterface, YSCR__IID(yscr__IID_ID3D11Device5), (void**)&dev5);
        YSCR__CALL(dc, QueryInterface, YSCR__IID(yscr__IID_ID3D11DeviceContext4), (void**)&q->dctx4);
        if (dev5 && q->dctx4)
            YSCR__CALL(dev5, CreateFence, 0, D3D11_FENCE_FLAG_NONE, YSCR__IID(yscr__IID_ID3D11Fence), (void**)&q->fence);
        YSCR__RELEASE(dev5);
        if (!q->fence) YSCR__RELEASE(q->dctx4);
    }
    if (in->n_codes > 0 && dc1) {
        D3D11_TEXTURE2D_DESC td;
        ID3D11Texture2D *t = NULL, *st = NULL;
        ID3D11RenderTargetView* rv = NULL;
        memset(&td, 0, sizeof td);
        td.Width = YSCR__STAGE_W; td.Height = 1; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        YSCR__CALL(dev, CreateTexture2D, &td, NULL, &q->staging);
        /* self test on a 256 x 2 target: row 0 by ClearView, row 1 by
         * UpdateSubresource, each pixel a different value per channel */
        td.Width = 256; td.Height = 2; td.Usage = D3D11_USAGE_DEFAULT; td.CPUAccessFlags = 0;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        YSCR__CALL(dev, CreateTexture2D, &td, NULL, &t);
        td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ; td.BindFlags = 0;
        YSCR__CALL(dev, CreateTexture2D, &td, NULL, &st);
        if (t) YSCR__CALL(dev, CreateRenderTargetView, (ID3D11Resource*)t, NULL, &rv);
        if (t && st && rv && in->code_selftest) {
            uint32_t px[256];
            yscr_code_draw d[2];
            D3D11_MAPPED_SUBRESOURCE m;
            int i, bad = 0, keep = yscr__row_clear_max;
            for (i = 0; i < 256; i++)
                px[i] = (uint32_t)i | ((uint32_t)(255 - i) << 8) | ((uint32_t)((i * 37 + 11) & 255) << 16);
            d[0].x = 0; d[0].y = 0; d[0].w = 256; d[0].h = 1; d[0].value = 0; d[0].px = px;
            d[1] = d[0]; d[1].y = 1;
            yscr__row_clear_max = 256;   /* row 0 by ClearView           */
            yscr__d3d_draw_codes(dc, dc1, rv, (ID3D11Resource*)t, &d[0], 1);
            yscr__row_clear_max = 0;     /* row 1 by UpdateSubresource   */
            yscr__d3d_draw_codes(dc, dc1, rv, (ID3D11Resource*)t, &d[1], 1);
            yscr__row_clear_max = keep;
            YSCR__CALL(dc, CopyResource, (ID3D11Resource*)st, (ID3D11Resource*)t);
            if (SUCCEEDED(YSCR__CALL(dc, Map, (ID3D11Resource*)st, 0, D3D11_MAP_READ, 0, &m))) {
                const unsigned char* b = (const unsigned char*)m.pData;
                int y;
                for (y = 0; y < 2; y++) {
                    const uint32_t* row = (const uint32_t*)(b + (size_t)y * m.RowPitch);
                    for (i = 0; i < 256; i++) if ((row[i] & 0xFFFFFFu) != px[i]) bad++;
                }
                YSCR__CALL(dc, Unmap, (ID3D11Resource*)st, 0);
                *in->code_selftest = bad ? -1 : 1;
            } else {
                *in->code_selftest = -1;
            }
        }
        YSCR__RELEASE(rv);
        YSCR__RELEASE(st);
        YSCR__RELEASE(t);
    }
}

static void yscr__d3d_codes_close(yscr__d3dcodes* q) {
    YSCR__RELEASE(q->staging);
    YSCR__RELEASE(q->fence);
    YSCR__RELEASE(q->dctx4);
    q->staged = NULL;
}

/* After ANGLE's flush: the patch, then the codes, the read-back, and the
 * fence that tells the trigger worker this present's GPU work is done. */
static void yscr__d3d_finish_frame(ID3D11DeviceContext* dc, ID3D11DeviceContext1* dc1, ID3D11RenderTargetView* rtv,
                                     ID3D11Resource* tex, yscr__d3dcodes* q, const yscr_present_req* req) {
    yscr__d3d_verify_check(dc, q);
    if (req->patch_on && dc1 && rtv) {
        D3D11_RECT r;
        float c[4];
        r.left = req->patch_x; r.top = req->patch_y;
        r.right = req->patch_x + req->patch_w; r.bottom = req->patch_y + req->patch_h;
        c[0] = c[1] = c[2] = req->patch_value; c[3] = 1.0f;
        YSCR__CALL(dc1, ClearView, (ID3D11View*)rtv, c, &r, 1);
    }
    if (req->n_codes > 0 && dc1 && rtv) {
        YRT_ZONE(z_codes, "yscr.codes");
        yscr__d3d_draw_codes(dc, dc1, rtv, tex, req->codes, req->n_codes);
        if (req->verify) yscr__d3d_verify_copy(dc, q, tex, req->codes, req->n_codes);
        YRT_ZONE_END(z_codes);
    }
    if (q->fence) YSCR__CALL(q->dctx4, Signal, q->fence, req->present_id);
}

static uint64_t yscr__d3d_gpu_done(yscr__d3dcodes* q) {
    return q->fence ? (uint64_t)YSCR__CALL0(q->fence, GetCompletedValue) : 0;
}

typedef HRESULT (WINAPI *yscr__D3D11CreateDevice_fn)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
typedef HRESULT (WINAPI *yscr__CreateDXGIFactory1_fn)(REFIID, void**);
typedef HMONITOR (WINAPI *yscr__MonitorFromWindow_fn)(HWND, DWORD);

/* EGL entry points, loaded once per process from ANGLE's libEGL. */
typedef yscr_proc (YSCR__APIENTRY *yscr__eglGetProcAddress_fn)(const char*);
typedef void* (YSCR__APIENTRY *yscr__eglCreateDeviceANGLE_fn)(yscr__EGLint, void*, const intptr_t*);
typedef unsigned (YSCR__APIENTRY *yscr__eglReleaseDeviceANGLE_fn)(void*);
typedef yscr__EGLDisplay (YSCR__APIENTRY *yscr__eglGetPlatformDisplayEXT_fn)(unsigned, void*, const yscr__EGLint*);
typedef unsigned (YSCR__APIENTRY *yscr__eglInitialize_fn)(yscr__EGLDisplay, yscr__EGLint*, yscr__EGLint*);
typedef unsigned (YSCR__APIENTRY *yscr__eglTerminate_fn)(yscr__EGLDisplay);
typedef unsigned (YSCR__APIENTRY *yscr__eglChooseConfig_fn)(yscr__EGLDisplay, const yscr__EGLint*, yscr__EGLConfig*, yscr__EGLint, yscr__EGLint*);
typedef yscr__EGLContext (YSCR__APIENTRY *yscr__eglCreateContext_fn)(yscr__EGLDisplay, yscr__EGLConfig, yscr__EGLContext, const yscr__EGLint*);
typedef unsigned (YSCR__APIENTRY *yscr__eglDestroyContext_fn)(yscr__EGLDisplay, yscr__EGLContext);
typedef yscr__EGLSurface (YSCR__APIENTRY *yscr__eglCreatePbufferFromClientBuffer_fn)(yscr__EGLDisplay, unsigned, void*, yscr__EGLConfig, const yscr__EGLint*);
typedef unsigned (YSCR__APIENTRY *yscr__eglDestroySurface_fn)(yscr__EGLDisplay, yscr__EGLSurface);
typedef unsigned (YSCR__APIENTRY *yscr__eglMakeCurrent_fn)(yscr__EGLDisplay, yscr__EGLSurface, yscr__EGLSurface, yscr__EGLContext);
typedef yscr__EGLint (YSCR__APIENTRY *yscr__eglGetError_fn)(void);

#define YSCR__EGL_NONE                 0x3038
#define YSCR__EGL_RED_SIZE             0x3024
#define YSCR__EGL_GREEN_SIZE           0x3023
#define YSCR__EGL_BLUE_SIZE            0x3022
#define YSCR__EGL_ALPHA_SIZE           0x3021
#define YSCR__EGL_SURFACE_TYPE         0x3033
#define YSCR__EGL_PBUFFER_BIT          0x0001
#define YSCR__EGL_RENDERABLE_TYPE      0x3040
#define YSCR__EGL_OPENGL_ES3_BIT       0x0040
#define YSCR__EGL_CONTEXT_MAJOR        0x3098
#define YSCR__EGL_CONTEXT_MINOR        0x30FB
#define YSCR__EGL_D3D11_DEVICE_ANGLE   0x33A1
#define YSCR__EGL_D3D_TEXTURE_ANGLE    0x33A3
#define YSCR__EGL_PLATFORM_DEVICE_EXT  0x313F

typedef struct yscr__egl_api {
    HMODULE lib;
    int     tried;
    yscr__eglGetProcAddress_fn               GetProcAddress;
    yscr__eglCreateDeviceANGLE_fn            CreateDeviceANGLE;
    yscr__eglReleaseDeviceANGLE_fn           ReleaseDeviceANGLE;
    yscr__eglGetPlatformDisplayEXT_fn        GetPlatformDisplayEXT;
    yscr__eglInitialize_fn                   Initialize;
    yscr__eglTerminate_fn                    Terminate;
    yscr__eglChooseConfig_fn                 ChooseConfig;
    yscr__eglCreateContext_fn                CreateContext;
    yscr__eglDestroyContext_fn               DestroyContext;
    yscr__eglCreatePbufferFromClientBuffer_fn CreatePbufferFromClientBuffer;
    yscr__eglDestroySurface_fn               DestroySurface;
    yscr__eglMakeCurrent_fn                  MakeCurrent;
    yscr__eglGetError_fn                     GetError;
} yscr__egl_api;

/* Process-wide: libEGL is loaded once and never unloaded, because ANGLE
 * keeps per-process state that a reload would not restore. Open screens
 * from one thread. */
static yscr__egl_api yscr__egl;

static yscr_proc yscr__egl_sym(const char* name) {
    yscr_proc p = yscr__egl.GetProcAddress ? yscr__egl.GetProcAddress(name) : NULL;
    if (!p && yscr__egl.lib) p = (yscr_proc)GetProcAddress(yscr__egl.lib, name);
    return p;
}

static bool yscr__egl_load(const char* dir, char* err, size_t cap) {
    if (yscr__egl.lib) return true;
    {
        wchar_t path[MAX_PATH];
        HMODULE lib = NULL;
        int n = 0;
        if (dir && dir[0]) n = MultiByteToWideChar(CP_UTF8, 0, dir, -1, path, MAX_PATH - 16) - 1;
        else n = (int)GetEnvironmentVariableW(L"YSCR_ANGLE_DIR", path, MAX_PATH - 16);
        if (n > 0 && n < MAX_PATH - 16) {
            static const wchar_t name[] = L"\\libEGL.dll";
            memcpy(path + n, name, sizeof name);
            /* The libGLESv2.dll beside it, not one from PATH. */
            lib = LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }
        if (!lib && !(dir && dir[0])) lib = LoadLibraryW(L"libEGL.dll");
        if (!lib) {
            yscr__set_error(err, cap, "ysp_screen: ANGLE's libEGL.dll not found (desc.angle_dir, "
                              "YSCR_ANGLE_DIR, the program's directory); error %lu",
                              (unsigned long)GetLastError());
            return false;
        }
        yscr__egl.lib = lib;
    }
    yscr__egl.GetProcAddress = (yscr__eglGetProcAddress_fn)(yscr_proc)GetProcAddress(yscr__egl.lib, "eglGetProcAddress");
    yscr__egl.CreateDeviceANGLE = (yscr__eglCreateDeviceANGLE_fn)yscr__egl_sym("eglCreateDeviceANGLE");
    yscr__egl.ReleaseDeviceANGLE = (yscr__eglReleaseDeviceANGLE_fn)yscr__egl_sym("eglReleaseDeviceANGLE");
    yscr__egl.GetPlatformDisplayEXT = (yscr__eglGetPlatformDisplayEXT_fn)yscr__egl_sym("eglGetPlatformDisplayEXT");
    yscr__egl.Initialize = (yscr__eglInitialize_fn)yscr__egl_sym("eglInitialize");
    yscr__egl.Terminate = (yscr__eglTerminate_fn)yscr__egl_sym("eglTerminate");
    yscr__egl.ChooseConfig = (yscr__eglChooseConfig_fn)yscr__egl_sym("eglChooseConfig");
    yscr__egl.CreateContext = (yscr__eglCreateContext_fn)yscr__egl_sym("eglCreateContext");
    yscr__egl.DestroyContext = (yscr__eglDestroyContext_fn)yscr__egl_sym("eglDestroyContext");
    yscr__egl.CreatePbufferFromClientBuffer = (yscr__eglCreatePbufferFromClientBuffer_fn)yscr__egl_sym("eglCreatePbufferFromClientBuffer");
    yscr__egl.DestroySurface = (yscr__eglDestroySurface_fn)yscr__egl_sym("eglDestroySurface");
    yscr__egl.MakeCurrent = (yscr__eglMakeCurrent_fn)yscr__egl_sym("eglMakeCurrent");
    yscr__egl.GetError = (yscr__eglGetError_fn)yscr__egl_sym("eglGetError");
    if (!yscr__egl.CreateDeviceANGLE || !yscr__egl.GetPlatformDisplayEXT || !yscr__egl.Initialize ||
        !yscr__egl.ChooseConfig || !yscr__egl.CreateContext || !yscr__egl.MakeCurrent ||
        !yscr__egl.CreatePbufferFromClientBuffer || !yscr__egl.GetError) {
        yscr__set_error(err, cap, "ysp_screen: the libEGL.dll found is not ANGLE with "
                          "EGL_ANGLE_device_creation_d3d11 and EGL_ANGLE_d3d_texture_client_buffer");
        yscr__egl.lib = NULL;
        return false;
    }
    return true;
}

typedef struct yscr__dxgi {
    HWND                 hwnd;
    ID3D11Device*        dev;
    ID3D11DeviceContext* dctx;
    ID3D11DeviceContext1* dctx1;
    ID3D11RenderTargetView* rtv;
    ID3D11Texture2D*     tex;      /* buffer 0: the current back buffer      */
    yscr__d3dcodes     q;
    IDXGISwapChain1*     sc;
    IDXGISwapChainMedia* media;
    HANDLE               waitable;
    void*                edev;
    yscr__EGLDisplay   dpy;
    yscr__EGLContext   ctx;
    yscr__EGLSurface   pb;
    yscr__glFlush_fn   flush;
    UINT                 last_reported;
    UINT                 map_dxgi[8];
    uint64_t             map_id[8];
    int                  map_next;
    int64_t              period_ns;
    uint8_t              path;
    uint16_t             occluded;
    int                  w, h;
    char                 adapter[64];
    char                 angle[64];
} yscr__dxgi;

typedef char yscr__dxgi_fits[sizeof(yscr__dxgi) <= sizeof(((yscr_screen*)0)->backend_mem) ? 1 : -1];

static void yscr__dxgi_close(void* ctx);

static int yscr__dxgi_open(void* vctx, const yscr_presenter_open* in, yscr_caps* caps,
                             char* err, size_t err_cap) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    HMODULE d3d11 = NULL, dxgi = NULL, user32 = NULL;
    yscr__D3D11CreateDevice_fn create_device;
    yscr__CreateDXGIFactory1_fn create_factory;
    yscr__MonitorFromWindow_fn monitor_from_window;
    IDXGIFactory1* fac1 = NULL;
    IDXGIFactory2* fac2 = NULL;
    IDXGIFactory5* fac5 = NULL;
    IDXGIAdapter1* pick = NULL;
    IDXGISwapChain2* sc2 = NULL;
    ID3D11Texture2D* tex = NULL;
    HMONITOR mon;
    HRESULT hr;
    UINT i, j;
    DXGI_SWAP_CHAIN_DESC1 sd;
    D3D_FEATURE_LEVEL levels[4];
    yscr__EGLint attrs[16], n_cfg = 0, egl_major = 0, egl_minor = 0;
    yscr__EGLConfig cfg = NULL;
    yscr__glGetString_fn get_string;

    memset(d, 0, sizeof *d);
    if (!in->window) { yscr__set_error(err, err_cap, "ysp_screen: no window"); return YSCR_ERR_ARG; }
    d->hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(in->window),
                                           SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    if (!d->hwnd) { yscr__set_error(err, err_cap, "ysp_screen: SDL gave no HWND"); return YSCR_ERR_LOST; }
    SDL_GetWindowSizeInPixels(in->window, &d->w, &d->h);
    d->period_ns = in->mode && in->mode->period_ns > 0 ? in->mode->period_ns : 16666667;


    d3d11 = LoadLibraryW(L"d3d11.dll");
    dxgi = LoadLibraryW(L"dxgi.dll");
    user32 = LoadLibraryW(L"user32.dll");
    create_device = d3d11 ? (yscr__D3D11CreateDevice_fn)(yscr_proc)GetProcAddress(d3d11, "D3D11CreateDevice") : NULL;
    create_factory = dxgi ? (yscr__CreateDXGIFactory1_fn)(yscr_proc)GetProcAddress(dxgi, "CreateDXGIFactory1") : NULL;
    monitor_from_window = user32 ? (yscr__MonitorFromWindow_fn)(yscr_proc)GetProcAddress(user32, "MonitorFromWindow") : NULL;
    if (!create_device || !create_factory || !monitor_from_window) {
        yscr__set_error(err, err_cap, "ysp_screen: d3d11.dll or dxgi.dll missing");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    hr = create_factory(YSCR__IID(yscr__IID_IDXGIFactory1), (void**)&fac1);
    if (FAILED(hr)) { yscr__set_error(err, err_cap, "ysp_screen: CreateDXGIFactory1 0x%08lx", (unsigned long)hr); return YSCR_ERR_LOST; }

    /* The adapter whose output holds the window: on a hybrid laptop that is
     * the one wired to the panel, and any other forces a cross-adapter copy
     * and composition. */
    mon = monitor_from_window(d->hwnd, 1 /* MONITOR_DEFAULTTOPRIMARY */);
    for (i = 0; !pick; i++) {
        IDXGIAdapter1* ad = NULL;
        if (YSCR__CALL(fac1, EnumAdapters1, i, &ad) != S_OK) break;
        for (j = 0; ; j++) {
            IDXGIOutput* o = NULL;
            DXGI_OUTPUT_DESC od;
            if (YSCR__CALL(ad, EnumOutputs, j, &o) != S_OK) break;
            YSCR__CALL(o, GetDesc, &od);
            YSCR__RELEASE(o);
            if (od.Monitor == mon) { pick = ad; break; }
        }
        if (pick != ad) YSCR__RELEASE(ad);
    }
    if (pick) {
        DXGI_ADAPTER_DESC1 ad;
        YSCR__CALL(pick, GetDesc1, &ad);
        WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, d->adapter, (int)sizeof d->adapter - 1, NULL, NULL);
    }
    levels[0] = D3D_FEATURE_LEVEL_11_1; levels[1] = D3D_FEATURE_LEVEL_11_0;
    levels[2] = D3D_FEATURE_LEVEL_10_1; levels[3] = D3D_FEATURE_LEVEL_10_0;
    hr = create_device((IDXGIAdapter*)pick, pick ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL,
                       yscr__device_flags(in), levels, 4, D3D11_SDK_VERSION, &d->dev, NULL, &d->dctx);
    if (hr == E_INVALIDARG)   /* 11.1 unknown to the runtime */
        hr = create_device((IDXGIAdapter*)pick, pick ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL,
                           yscr__device_flags(in), levels + 1, 3, D3D11_SDK_VERSION, &d->dev, NULL, &d->dctx);
    YSCR__RELEASE(pick);
    if (FAILED(hr)) {
        YSCR__RELEASE(fac1);
        yscr__device_error(in, hr, err, err_cap);
        return YSCR_ERR_LOST;
    }
    yscr__device_protect(in, d->dev);
    {   /* the factory that owns the device's adapter */
        IDXGIDevice* dd = NULL;
        IDXGIAdapter* a = NULL;
        YSCR__CALL(d->dev, QueryInterface, YSCR__IID(yscr__IID_IDXGIDevice), (void**)&dd);
        if (dd) YSCR__CALL(dd, GetAdapter, &a);
        if (a) YSCR__CALL(a, GetParent, YSCR__IID(yscr__IID_IDXGIFactory2), (void**)&fac2);
        YSCR__RELEASE(a);
        YSCR__RELEASE(dd);
    }
    YSCR__RELEASE(fac1);
    if (!fac2) {
        yscr__dxgi_close(d);
        yscr__set_error(err, err_cap, "ysp_screen: no DXGI 1.2 factory (Windows 8 or later needed)");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    if (SUCCEEDED(YSCR__CALL(fac2, QueryInterface, YSCR__IID(yscr__IID_IDXGIFactory5), (void**)&fac5)) && fac5) {
        BOOL tearing = FALSE;
        if (SUCCEEDED(YSCR__CALL(fac5, CheckFeatureSupport, DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, (UINT)sizeof tearing)))
            caps->vrr_capable = tearing != FALSE;
        YSCR__RELEASE(fac5);
    }

    memset(&sd, 0, sizeof sd);
    sd.Width = (UINT)d->w;
    sd.Height = (UINT)d->h;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.Scaling = DXGI_SCALING_NONE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    hr = YSCR__CALL(fac2, CreateSwapChainForHwnd, (IUnknown*)d->dev, d->hwnd, &sd, NULL, NULL, &d->sc);
    if (SUCCEEDED(hr)) YSCR__CALL(fac2, MakeWindowAssociation, d->hwnd, DXGI_MWA_NO_ALT_ENTER);
    YSCR__RELEASE(fac2);
    if (FAILED(hr)) {
        yscr__dxgi_close(d);
        yscr__set_error(err, err_cap, "ysp_screen: CreateSwapChainForHwnd (flip discard) 0x%08lx", (unsigned long)hr);
        return YSCR_ERR_LOST;
    }
    YSCR__CALL(d->sc, QueryInterface, YSCR__IID(yscr__IID_IDXGISwapChain2), (void**)&sc2);
    if (!sc2) {
        yscr__dxgi_close(d);
        yscr__set_error(err, err_cap, "ysp_screen: no IDXGISwapChain2 (Windows 8.1 or later needed)");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    /* One frame in flight: the waitable object signals when a slot frees. */
    YSCR__CALL(sc2, SetMaximumFrameLatency, 1);
    d->waitable = YSCR__CALL0(sc2, GetFrameLatencyWaitableObject);
    YSCR__RELEASE(sc2);
    YSCR__CALL(d->sc, QueryInterface, YSCR__IID(yscr__IID_IDXGISwapChainMedia), (void**)&d->media);

    if (!yscr__egl_load(in->angle_dir, err, err_cap)) { yscr__dxgi_close(d); return YSCR_ERR_NOT_IMPLEMENTED; }
    d->edev = yscr__egl.CreateDeviceANGLE(YSCR__EGL_D3D11_DEVICE_ANGLE, d->dev, NULL);
    d->dpy = d->edev ? yscr__egl.GetPlatformDisplayEXT(YSCR__EGL_PLATFORM_DEVICE_EXT, d->edev, NULL) : NULL;
    if (!d->dpy || !yscr__egl.Initialize(d->dpy, &egl_major, &egl_minor)) {
        int e = yscr__egl.GetError();
        yscr__dxgi_close(d);
        yscr__set_error(err, err_cap, "ysp_screen: ANGLE display on the D3D11 device failed (EGL 0x%x)", e);
        return YSCR_ERR_LOST;
    }
    attrs[0] = YSCR__EGL_RED_SIZE; attrs[1] = 8; attrs[2] = YSCR__EGL_GREEN_SIZE; attrs[3] = 8;
    attrs[4] = YSCR__EGL_BLUE_SIZE; attrs[5] = 8; attrs[6] = YSCR__EGL_ALPHA_SIZE; attrs[7] = 8;
    attrs[8] = YSCR__EGL_SURFACE_TYPE; attrs[9] = YSCR__EGL_PBUFFER_BIT;
    attrs[10] = YSCR__EGL_RENDERABLE_TYPE; attrs[11] = YSCR__EGL_OPENGL_ES3_BIT;
    attrs[12] = YSCR__EGL_NONE;
    if (!yscr__egl.ChooseConfig(d->dpy, attrs, &cfg, 1, &n_cfg) || n_cfg < 1) {
        yscr__dxgi_close(d);
        yscr__set_error(err, err_cap, "ysp_screen: no RGBA8 ES 3.0 pbuffer config");
        return YSCR_ERR_LOST;
    }
    attrs[0] = YSCR__EGL_CONTEXT_MAJOR; attrs[1] = 3; attrs[2] = YSCR__EGL_CONTEXT_MINOR; attrs[3] = 0;
    attrs[4] = YSCR__EGL_NONE;
    d->ctx = yscr__egl.CreateContext(d->dpy, cfg, NULL, attrs);
    /* D3D11 flip model exposes only buffer 0, and it always names the
     * current back buffer, so one pbuffer follows the rotation. */
    YSCR__CALL(d->sc, GetBuffer, 0, YSCR__IID(yscr__IID_ID3D11Texture2D), (void**)&tex);
    /* The patch is a ClearView with a rectangle on the same buffer, after
     * ANGLE's flush: a scissored clear that never touches GL state. */
    YSCR__CALL(d->dctx, QueryInterface, YSCR__IID(yscr__IID_ID3D11DeviceContext1), (void**)&d->dctx1);
    if (tex && d->dctx1) YSCR__CALL(d->dev, CreateRenderTargetView, (ID3D11Resource*)tex, NULL, &d->rtv);
    attrs[0] = YSCR__EGL_NONE;
    d->pb = (d->ctx && tex) ? yscr__egl.CreatePbufferFromClientBuffer(d->dpy, YSCR__EGL_D3D_TEXTURE_ANGLE, tex, cfg, attrs) : NULL;
    d->tex = tex;   /* kept: a ROW code is an UpdateSubresource on it */
    tex = NULL;
    if (!d->ctx || !d->pb || !yscr__egl.MakeCurrent(d->dpy, d->pb, d->pb, d->ctx)) {
        int e = yscr__egl.GetError();
        yscr__dxgi_close(d);
        yscr__set_error(err, err_cap, "ysp_screen: ES 3.0 context on the swapchain buffer failed (EGL 0x%x)", e);
        return YSCR_ERR_LOST;
    }
    d->flush = (yscr__glFlush_fn)yscr__egl_sym("glFlush");
    get_string = (yscr__glGetString_fn)yscr__egl_sym("glGetString");
    if (get_string) {
        const char* v = (const char*)get_string(YSCR__GL_VERSION);
        const char* a = v ? strstr(v, "ANGLE ") : NULL;
        yscr__copy(d->angle, sizeof d->angle, a ? a + 6 : (v ? v : "?"));
        {   /* "2.1.23876 git hash: fffbc739779a)" to "2.1.23876/fffbc739779a" */
            char* p = strstr(d->angle, " git hash: ");
            if (p) { memmove(p + 1, p + 11, strlen(p + 11) + 1); *p = '/'; }
            p = strchr(d->angle, ')');
            if (p) *p = '\0';
        }
    }
    caps->kind = YSCR_FIXED_GRID;
    caps->hw_onset = true;
    caps->native_target = false;
    caps->max_in_flight = 1;
    d->path = YSCR_PATH_UNKNOWN;
    yscr__d3d_codes_open(d->dev, d->dctx, d->dctx1, in, &d->q);
    return YSCR_OK;
}

static void yscr__dxgi_close(void* vctx) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    if (d->dpy) {
        yscr__egl.MakeCurrent(d->dpy, NULL, NULL, NULL);
        if (d->pb) yscr__egl.DestroySurface(d->dpy, d->pb);
        if (d->ctx) yscr__egl.DestroyContext(d->dpy, d->ctx);
        if (yscr__egl.Terminate) yscr__egl.Terminate(d->dpy);
    }
    if (d->edev && yscr__egl.ReleaseDeviceANGLE) yscr__egl.ReleaseDeviceANGLE(d->edev);
    if (d->waitable) CloseHandle(d->waitable);
    yscr__d3d_codes_close(&d->q);
    YSCR__RELEASE(d->tex);
    YSCR__RELEASE(d->rtv);
    YSCR__RELEASE(d->dctx1);
    YSCR__RELEASE(d->media);
    YSCR__RELEASE(d->sc);
    YSCR__RELEASE(d->dctx);
    YSCR__RELEASE(d->dev);
    d->dpy = NULL; d->pb = NULL; d->ctx = NULL; d->edev = NULL; d->waitable = NULL;
}

static void yscr__dxgi_bind(void* vctx) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    yscr__egl.MakeCurrent(d->dpy, d->pb, d->pb, d->ctx);
}

static int yscr__dxgi_acquire(void* vctx, int64_t deadline_ns, yscr_vblank* newest) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    int64_t left = deadline_ns - yscr__now();
    DWORD ms = left <= 0 ? 0 : (DWORD)((left + 999999) / 1000000);
    DWORD rc = WaitForSingleObjectEx(d->waitable, ms, FALSE);
    newest->t_ns = 0;
    yscr__dxgi_bind(d);
    return rc == WAIT_OBJECT_0 ? YSCR_OK : YSCR_ERR_TIMEOUT;
}

static int yscr__dxgi_present(void* vctx, const yscr_present_req* req) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    UINT count = 0, hold = req->hold < 1 ? 1u : (req->hold > 4 ? 4u : (UINT)req->hold);
    HRESULT hr;
    if (d->flush) d->flush();
    yscr__d3d_finish_frame(d->dctx, d->dctx1, d->rtv, (ID3D11Resource*)d->tex, &d->q, req);
    hr = YSCR__CALL(d->sc, Present, hold, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) return YSCR_ERR_LOST;
    d->occluded = hr == DXGI_STATUS_OCCLUDED;
    if (FAILED(hr)) return YSCR_ERR_LOST;
    YSCR__CALL(d->sc, GetLastPresentCount, &count);
    d->map_dxgi[d->map_next & 7] = count;
    d->map_id[d->map_next & 7] = req->present_id;
    d->map_next++;
    return YSCR_OK;
}

static int yscr__dxgi_completions(void* vctx, yscr_vblank* out, int cap) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    DXGI_FRAME_STATISTICS st;
    UINT present_count, present_refresh, sync_refresh;
    int64_t sync_qpc;
    int k;
    uint8_t path = d->path;
    if (cap < 1) return 0;
    if (d->media) {
        DXGI_FRAME_STATISTICS_MEDIA sm;
        if (FAILED(YSCR__CALL(d->media, GetFrameStatisticsMedia, &sm))) return 0;
        present_count = sm.PresentCount;
        present_refresh = sm.PresentRefreshCount;
        sync_refresh = sm.SyncRefreshCount;
        sync_qpc = (int64_t)sm.SyncQPCTime.QuadPart;
        switch (sm.CompositionMode) {
        case DXGI_FRAME_PRESENTATION_MODE_COMPOSED: path = YSCR_PATH_COMPOSED; break;
        case DXGI_FRAME_PRESENTATION_MODE_OVERLAY:  path = YSCR_PATH_OVERLAY; break;
        case DXGI_FRAME_PRESENTATION_MODE_NONE:     path = YSCR_PATH_INDEPENDENT; break;
        default:                                    path = YSCR_PATH_UNKNOWN; break;
        }
    } else {
        if (FAILED(YSCR__CALL(d->sc, GetFrameStatistics, &st))) return 0;
        present_count = st.PresentCount;
        present_refresh = st.PresentRefreshCount;
        sync_refresh = st.SyncRefreshCount;
        sync_qpc = (int64_t)st.SyncQPCTime.QuadPart;
    }
    if (present_count == 0 || present_count == d->last_reported) return 0;
    d->last_reported = present_count;
    d->path = path;
    out[0].present_id = 0;
    for (k = 0; k < 8; k++)
        if (d->map_dxgi[k] == present_count && d->map_id[k]) { out[0].present_id = d->map_id[k]; break; }
    /* SyncQPCTime is the vblank of SyncRefreshCount. The present's own
     * vblank is the same one unless the statistic was read late; then the
     * mode's period backs it out, and the core's grid check bounds it. */
    out[0].count = (int64_t)present_refresh;
    /* SyncQPCTime is QPC, the counter yrt_now_ns() reads: the same clock,
     * converted by the same arithmetic, with no correlation. */
    out[0].t_ns = yrt_ticks_to_ns(sync_qpc) -
                  (int64_t)(int32_t)(sync_refresh - present_refresh) * d->period_ns;
    out[0].flags = 0;
    out[0].path = path;
    if (d->occluded) out[0].flags |= YSCR_FLIP_OCCLUDED;
    out[0].reserved_ = 0;
    return 1;
}

static int yscr__dxgi_describe(void* vctx, char* buf, size_t cap) {
    yscr__dxgi* d = (yscr__dxgi*)vctx;
    return snprintf(buf, cap, "adapter=\"%s\" angle=%s", d->adapter, d->angle);
}

static yscr_proc yscr__dxgi_gl_proc(void* vctx, const char* name) {
    (void)vctx;
    return yscr__egl_sym(name);
}

static uint64_t yscr__dxgi_gpu_done(void* vctx) { return yscr__d3d_gpu_done(&((yscr__dxgi*)vctx)->q); }

static const yscr_presenter yscr__dxgi_presenter = {
    YSCR_PRESENTER_VERSION, "dxgi_flip", true, false, true,
    yscr__dxgi_open, yscr__dxgi_close, yscr__dxgi_acquire, yscr__dxgi_present,
    yscr__dxgi_completions, yscr__dxgi_gl_proc, yscr__dxgi_bind, yscr__dxgi_describe,
    yscr__dxgi_gpu_done
};

/* --- composition swapchain presenter (Windows 11) ------------------------- */

/* Our own declarations of the presentation and DirectComposition
 * interfaces: dcomp.h is C++ only, MinGW-w64 has no presentation.h, and the
 * SDK's C declarations return SystemInterruptTime and LUID by value, which
 * is not how a C++ method returns an aggregate on x64 (a hidden pointer
 * after `this`). Each table holds every slot in the SDK's order up to the
 * last one called; tests/compile/screen_com.cpp checks them against
 * the SDK with spy objects. */
typedef struct yscr__SIT { uint64_t value; } yscr__SIT;
typedef struct yscr__PT { float M11, M12, M21, M22, M31, M32; } yscr__PT;
typedef struct yscr__CFDI {               /* CompositionFrameDisplayInstance */
    LUID     displayAdapterLUID;
    UINT     displayVidPnSourceId;
    UINT     displayUniqueId;
    LUID     renderAdapterLUID;
    int      instanceKind;                  /* 0 composed, 1 scanout, 2 intermediate */
    yscr__PT finalTransform;
    unsigned char requiredCrossAdapterCopy;
    int      colorSpace;
} yscr__CFDI;

/* DirectComposition's frame statistics (dcomptypes.h), Windows 11. */
typedef struct yscr__CFStats { uint64_t startTime, targetTime, framePeriod; } yscr__CFStats;
typedef struct yscr__CTargetId {
    LUID displayAdapterLuid;
    LUID renderAdapterLuid;
    UINT vidPnSourceId, vidPnTargetId, uniqueId;
} yscr__CTargetId;
typedef struct yscr__CStats { UINT presentCount, refreshCount, virtualRefreshCount; uint64_t time; } yscr__CStats;
typedef struct yscr__CTargetStats {
    UINT outstandingPresents;
    uint64_t presentTime;
    uint64_t vblankDuration;
    yscr__CStats presentedStats;
    yscr__CStats completedStats;
} yscr__CTargetStats;
typedef HRESULT (WINAPI *yscr__DCompositionGetStatistics_fn)(uint64_t frame, yscr__CFStats* fs, UINT n,
                                                              yscr__CTargetId* ids, UINT* actual);
typedef HRESULT (WINAPI *yscr__DCompositionGetTargetStatistics_fn)(uint64_t frame, const yscr__CTargetId* id,
                                                                    yscr__CTargetStats* ts);

#define YSCR__IUNK_SLOTS \
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(void* self, const IID* iid, void** out); \
    ULONG   (STDMETHODCALLTYPE *AddRef)(void* self); \
    ULONG   (STDMETHODCALLTYPE *Release)(void* self)

typedef struct yscr__PFactoryV {          /* IPresentationFactory */
    YSCR__IUNK_SLOTS;
    unsigned char (STDMETHODCALLTYPE *IsPresentationSupported)(void* self);                     /* 3 */
    unsigned char (STDMETHODCALLTYPE *IsPresentationSupportedWithIndependentFlip)(void* self);  /* 4 */
    HRESULT (STDMETHODCALLTYPE *CreatePresentationManager)(void* self, void** manager);         /* 5 */
} yscr__PFactoryV;

typedef struct yscr__PManagerV {          /* IPresentationManager */
    YSCR__IUNK_SLOTS;
    HRESULT  (STDMETHODCALLTYPE *AddBufferFromResource)(void* self, void* resource, void** buffer);  /* 3 */
    HRESULT  (STDMETHODCALLTYPE *CreatePresentationSurface)(void* self, HANDLE h, void** surface);   /* 4 */
    uint64_t (STDMETHODCALLTYPE *GetNextPresentId)(void* self);                                      /* 5 */
    HRESULT  (STDMETHODCALLTYPE *SetTargetTime)(void* self, yscr__SIT target);                     /* 6 */
    HRESULT  (STDMETHODCALLTYPE *SetPreferredPresentDuration)(void* self, yscr__SIT d, yscr__SIT tol); /* 7 */
    HRESULT  (STDMETHODCALLTYPE *ForceVSyncInterrupt)(void* self, unsigned char force);              /* 8 */
    HRESULT  (STDMETHODCALLTYPE *Present)(void* self);                                               /* 9 */
    HRESULT  (STDMETHODCALLTYPE *GetPresentRetiringFence)(void* self, const IID* iid, void** fence);/* 10 */
    HRESULT  (STDMETHODCALLTYPE *CancelPresentsFrom)(void* self, uint64_t id);                       /* 11 */
    HRESULT  (STDMETHODCALLTYPE *GetLostEvent)(void* self, HANDLE* h);                               /* 12 */
    HRESULT  (STDMETHODCALLTYPE *GetPresentStatisticsAvailableEvent)(void* self, HANDLE* h);         /* 13 */
    HRESULT  (STDMETHODCALLTYPE *EnablePresentStatisticsKind)(void* self, int kind, unsigned char on);/* 14 */
    HRESULT  (STDMETHODCALLTYPE *GetNextPresentStatistics)(void* self, void** stats);                /* 15 */
} yscr__PManagerV;

typedef struct yscr__PBufferV {           /* IPresentationBuffer */
    YSCR__IUNK_SLOTS;
    HRESULT (STDMETHODCALLTYPE *GetAvailableEvent)(void* self, HANDLE* h);                      /* 3 */
    HRESULT (STDMETHODCALLTYPE *IsAvailable)(void* self, unsigned char* available);             /* 4 */
} yscr__PBufferV;

typedef struct yscr__PSurfaceV {          /* IPresentationSurface : IPresentationContent */
    YSCR__IUNK_SLOTS;
    void    (STDMETHODCALLTYPE *SetTag)(void* self, UINT_PTR tag);                               /* 3 */
    HRESULT (STDMETHODCALLTYPE *SetBuffer)(void* self, void* buffer);                            /* 4 */
    HRESULT (STDMETHODCALLTYPE *SetColorSpace)(void* self, int color_space);                     /* 5 */
    HRESULT (STDMETHODCALLTYPE *SetAlphaMode)(void* self, int alpha_mode);                       /* 6 */
    HRESULT (STDMETHODCALLTYPE *SetSourceRect)(void* self, const RECT* r);                       /* 7 */
} yscr__PSurfaceV;

#define YSCR__STATS_SLOTS \
    YSCR__IUNK_SLOTS; \
    uint64_t (STDMETHODCALLTYPE *GetPresentId)(void* self);                                       /* 3 */ \
    int      (STDMETHODCALLTYPE *GetKind)(void* self)                                             /* 4 */

typedef struct yscr__PStatsV { YSCR__STATS_SLOTS; } yscr__PStatsV;

typedef struct yscr__PStatusStatsV {      /* IPresentStatusPresentStatistics */
    YSCR__STATS_SLOTS;
    uint64_t (STDMETHODCALLTYPE *GetCompositionFrameId)(void* self);                              /* 5 */
    int      (STDMETHODCALLTYPE *GetPresentStatus)(void* self);                                   /* 6 */
} yscr__PStatusStatsV;

typedef struct yscr__CompStatsV {         /* ICompositionFramePresentStatistics */
    YSCR__STATS_SLOTS;
    UINT_PTR (STDMETHODCALLTYPE *GetContentTag)(void* self);                                      /* 5 */
    uint64_t (STDMETHODCALLTYPE *GetCompositionFrameId)(void* self);                              /* 6 */
    void     (STDMETHODCALLTYPE *GetDisplayInstanceArray)(void* self, UINT* n, const yscr__CFDI** a); /* 7 */
} yscr__CompStatsV;

typedef struct yscr__IFlipStatsV {        /* IIndependentFlipFramePresentStatistics */
    YSCR__STATS_SLOTS;
    LUID*        (STDMETHODCALLTYPE *GetOutputAdapterLUID)(void* self, LUID* ret);                /* 5 */
    UINT         (STDMETHODCALLTYPE *GetOutputVidPnSourceId)(void* self);                         /* 6 */
    UINT_PTR     (STDMETHODCALLTYPE *GetContentTag)(void* self);                                  /* 7 */
    yscr__SIT* (STDMETHODCALLTYPE *GetDisplayedTime)(void* self, yscr__SIT* ret);             /* 8 */
    yscr__SIT* (STDMETHODCALLTYPE *GetPresentDuration)(void* self, yscr__SIT* ret);           /* 9 */
} yscr__IFlipStatsV;

typedef struct yscr__DCDeviceV {          /* IDCompositionDevice */
    YSCR__IUNK_SLOTS;
    HRESULT (STDMETHODCALLTYPE *Commit)(void* self);                                             /* 3 */
    void*   unused_4_;                      /* WaitForCommitCompletion */
    void*   unused_5_;                      /* GetFrameStatistics */
    HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(void* self, HWND h, BOOL topmost, void** target); /* 6 */
    HRESULT (STDMETHODCALLTYPE *CreateVisual)(void* self, void** visual);                        /* 7 */
    void*   unused_8_;                      /* CreateSurface */
    void*   unused_9_;                      /* CreateVirtualSurface */
    HRESULT (STDMETHODCALLTYPE *CreateSurfaceFromHandle)(void* self, HANDLE h, void** surface);  /* 10 */
} yscr__DCDeviceV;

typedef struct yscr__DCTargetV {          /* IDCompositionTarget */
    YSCR__IUNK_SLOTS;
    HRESULT (STDMETHODCALLTYPE *SetRoot)(void* self, void* visual);                              /* 3 */
} yscr__DCTargetV;

typedef struct yscr__DCVisualV {          /* IDCompositionVisual */
    YSCR__IUNK_SLOTS;
    /* 3..14: SetOffsetX x2, SetOffsetY x2, SetTransform x2, SetTransformParent,
     * SetEffect, SetBitmapInterpolationMode, SetBorderMode, SetClip x2. Two
     * slots per overload pair whatever the compiler's order within it. */
    void*   unused_3_14_[12];
    HRESULT (STDMETHODCALLTYPE *SetContent)(void* self, void* content);                          /* 15 */
} yscr__DCVisualV;

/* A COM object as C sees it: a pointer to its table. */
#define YSCR__OBJ(T) struct { const T* lpVtbl; }
typedef YSCR__OBJ(yscr__PFactoryV)     yscr__PFactory;
typedef YSCR__OBJ(yscr__PManagerV)     yscr__PManager;
typedef YSCR__OBJ(yscr__PBufferV)      yscr__PBuffer;
typedef YSCR__OBJ(yscr__PSurfaceV)     yscr__PSurface;
typedef YSCR__OBJ(yscr__PStatsV)       yscr__PStats;
typedef YSCR__OBJ(yscr__PStatusStatsV) yscr__PStatusStats;
typedef YSCR__OBJ(yscr__CompStatsV)    yscr__CompStats;
typedef YSCR__OBJ(yscr__IFlipStatsV)   yscr__IFlipStats;
typedef YSCR__OBJ(yscr__DCDeviceV)     yscr__DCDevice;
typedef YSCR__OBJ(yscr__DCTargetV)     yscr__DCTarget;
typedef YSCR__OBJ(yscr__DCVisualV)     yscr__DCVisual;
typedef YSCR__OBJ(yscr__PStatsV)       yscr__Unknown;   /* Release only */

#define YSCR__C(o, m, ...) ((o)->lpVtbl->m((o), __VA_ARGS__))
#define YSCR__C0(o, m)     ((o)->lpVtbl->m(o))
#define YSCR__CREL(o)      do { if (o) { (o)->lpVtbl->Release(o); (o) = NULL; } } while (0)

static const IID yscr__IID_IPresentationFactory = {0x8fb37b58,0x1d74,0x4f64,{0xa4,0x9c,0x1f,0x97,0xa8,0x0a,0x2e,0xc0}};
static const IID yscr__IID_IPresentStatusPresentStatistics = {0xc9ed2a41,0x79cb,0x435e,{0x96,0x4e,0xc8,0x55,0x30,0x55,0x42,0x0c}};
static const IID yscr__IID_ICompositionFramePresentStatistics = {0xab41d127,0xc101,0x4c0a,{0x91,0x1d,0xf9,0xf2,0xe9,0xd0,0x8e,0x64}};
static const IID yscr__IID_IIndependentFlipFramePresentStatistics = {0x8c93be27,0xad94,0x4da0,{0x8f,0xd4,0x24,0x13,0x13,0x2d,0x12,0x4e}};
static const IID yscr__IID_IDCompositionDevice = {0xc37ea93a,0xe7aa,0x450d,{0xb1,0x6f,0x97,0x46,0xcb,0x04,0x07,0xf3}};

#define YSCR__KIND_STATUS 1
#define YSCR__KIND_COMPOSITION 2
#define YSCR__KIND_IFLIP 3
#define YSCR__STATUS_QUEUED 0
#define YSCR__STATUS_SKIPPED 1
#define YSCR__STATUS_CANCELED 2

typedef HRESULT (WINAPI *yscr__CreatePresentationFactory_fn)(void* d3d_device, const IID* iid, void** out);
typedef HRESULT (WINAPI *yscr__DCompositionCreateDevice_fn)(void* dxgi_device, const IID* iid, void** out);
typedef HRESULT (WINAPI *yscr__DCompositionCreateSurfaceHandle_fn)(DWORD access, void* security, HANDLE* out);

#define YSCR__COMP_BUFFERS 3
#define YSCR__COMP_DONE 8

typedef struct yscr__comp {
    HWND                  hwnd;
    ID3D11Device*         dev;
    ID3D11DeviceContext*  dctx;
    ID3D11DeviceContext1* dctx1;
    yscr__PFactory*     pf;
    yscr__PManager*     pm;
    yscr__PSurface*     ps;
    HANDLE                surface_handle;
    yscr__DCDevice*     dc;
    yscr__DCTarget*     target;
    yscr__DCVisual*     visual;
    yscr__Unknown*      dsurf;
    HANDLE                stat_event, lost_event;
    yscr__DCompositionGetStatistics_fn       get_stats;
    yscr__DCompositionGetTargetStatistics_fn get_target_stats;
    ID3D11Texture2D*      tex[YSCR__COMP_BUFFERS];
    yscr__PBuffer*      buf[YSCR__COMP_BUFFERS];
    HANDLE                avail[YSCR__COMP_BUFFERS];
    ID3D11RenderTargetView* rtv[YSCR__COMP_BUFFERS];
    yscr__EGLSurface    pb[YSCR__COMP_BUFFERS];
    int                   cur;
    int                   parked;           /* between frames: 1 a free buffer bound, -1 none */
    void*                 edev;
    yscr__EGLDisplay    dpy;
    yscr__EGLContext    ctx;
    yscr__glFlush_fn    flush;
    uint64_t              sys_id[8], core_id[8];
    int                   map_next;
    uint64_t              last_sys_id;      /* the newest present */
    int                   last_resolved;    /* it has a statistic that settles it */
    int64_t               last_target_ns;
    yscr_vblank         done[YSCR__COMP_DONE];
    int                   n_done;
    int64_t               ref_t, ref_count; /* vblank count from times */
    int                   have_ref;
    int64_t               period_ns;
    uint8_t               path;
    int                   w, h;
    yscr__d3dcodes      q;
    char                  adapter[64];
    char                  angle[64];
} yscr__comp;

typedef char yscr__comp_fits[sizeof(yscr__comp) <= sizeof(((yscr_screen*)0)->backend_mem) ? 1 : -1];

static uint64_t yscr__comp_core_id(const yscr__comp* c, uint64_t sys) {
    int k;
    for (k = 0; k < 8; k++) if (c->sys_id[k] == sys && c->core_id[k]) return c->core_id[k];
    return 0;
}

static int64_t yscr__comp_count(yscr__comp* c, int64_t t) {
    int64_t k;
    if (!c->have_ref) { c->ref_t = t; c->ref_count = 1000; c->have_ref = 1; return c->ref_count; }
    k = c->ref_count + (int64_t)llround((double)(t - c->ref_t) / (double)c->period_ns);
    c->ref_t = t;
    c->ref_count = k;
    return k;
}

static void yscr__comp_push(yscr__comp* c, const yscr_vblank* v) {
    if (c->n_done == YSCR__COMP_DONE) {   /* never with one present in flight */
        memmove(c->done, c->done + 1, sizeof c->done[0] * (YSCR__COMP_DONE - 1));
        c->n_done--;
    }
    c->done[c->n_done++] = *v;
}

/* Read every statistic waiting. The two time sources differ in what they
 * are (docs/screen.md): an independent flip's DisplayedTime is the
 * vblank of the flip, a composed frame has only DWM's frame target. */
static void yscr__comp_drain(yscr__comp* c) {
    for (;;) {
        yscr__PStats* st = NULL;
        yscr_vblank v;
        uint64_t sys;
        int kind;
        if (FAILED(YSCR__C(c->pm, GetNextPresentStatistics, (void**)&st)) || !st) break;
        sys = YSCR__C0(st, GetPresentId);
        kind = YSCR__C0(st, GetKind);
        memset(&v, 0, sizeof v);
        v.present_id = yscr__comp_core_id(c, sys);
        if (kind == YSCR__KIND_STATUS) {
            yscr__PStatusStats* s2 = NULL;
            YSCR__C(st, QueryInterface, &yscr__IID_IPresentStatusPresentStatistics, (void**)&s2);
            if (s2) {
                int status = YSCR__C0(s2, GetPresentStatus);
                if (status == YSCR__STATUS_SKIPPED || status == YSCR__STATUS_CANCELED) {
                    v.flags = (uint16_t)(status == YSCR__STATUS_SKIPPED ? YSCR_FLIP_SKIPPED : YSCR_FLIP_CANCELED);
                    v.path = c->path;
                    yscr__comp_push(c, &v);
                    if (sys == c->last_sys_id) c->last_resolved = 1;
                }
                YSCR__CREL(s2);
            }
        } else if (kind == YSCR__KIND_IFLIP) {
            yscr__IFlipStats* s3 = NULL;
            YSCR__C(st, QueryInterface, &yscr__IID_IIndependentFlipFramePresentStatistics, (void**)&s3);
            if (s3) {
                yscr__SIT shown;
                shown.value = 0;
                s3->lpVtbl->GetDisplayedTime(s3, &shown);
                /* QPC in 100 ns units, measured, not interrupt time: the
                 * value sits on the D3DKMT vblank, 20 ms from
                 * QueryInterruptTimePrecise on this machine. */
                v.t_ns = (int64_t)shown.value * 100;
                v.count = yscr__comp_count(c, v.t_ns);
                v.path = (uint8_t)YSCR_PATH_INDEPENDENT;
                v.tier = (uint8_t)YSCR_TIER_1;
                c->path = v.path;
                yscr__comp_push(c, &v);
                if (sys == c->last_sys_id) c->last_resolved = 1;
                YSCR__CREL(s3);
            }
        } else if (kind == YSCR__KIND_COMPOSITION) {
            yscr__CompStats* s4 = NULL;
            YSCR__C(st, QueryInterface, &yscr__IID_ICompositionFramePresentStatistics, (void**)&s4);
            if (s4) {
                UINT n = 0;
                const yscr__CFDI* inst = NULL;
                s4->lpVtbl->GetDisplayInstanceArray(s4, &n, &inst);
                v.path = (uint8_t)((n && inst[0].instanceKind == 1) ? YSCR_PATH_OVERLAY : YSCR_PATH_COMPOSED);
                /* DWM's own time for the vblank it composed this frame for:
                 * it sits on the hardware vblank and follows a late frame to
                 * the vblank used, but it is reported about 15 ms before
                 * that vblank, so it is DWM's plan, not an observation
                 * (docs/screen.md). */
                v.t_ns = 0;
                if (n && c->get_stats && c->get_target_stats) {
                    uint64_t frame = YSCR__C0(s4, GetCompositionFrameId);
                    yscr__CFStats fs;
                    yscr__CTargetId ids[8];
                    UINT k, nid = 0;
                    if (SUCCEEDED(c->get_stats(frame, &fs, 8, ids, &nid))) {
                        for (k = 0; k < nid && k < 8; k++) {
                            yscr__CTargetStats ts;
                            if (ids[k].displayAdapterLuid.LowPart != inst[0].displayAdapterLUID.LowPart ||
                                ids[k].displayAdapterLuid.HighPart != inst[0].displayAdapterLUID.HighPart ||
                                ids[k].vidPnSourceId != inst[0].displayVidPnSourceId) continue;
                            if (SUCCEEDED(c->get_target_stats(frame, &ids[k], &ts)) && ts.presentedStats.time)
                                v.t_ns = yrt_ticks_to_ns((int64_t)ts.presentedStats.time);
                            break;
                        }
                    }
                }
                v.flags = YSCR_FLIP_ONSET_PLANNED;
                v.tier = (uint8_t)YSCR_TIER_3;
                if (v.t_ns) v.count = yscr__comp_count(c, v.t_ns);
                c->path = v.path;
                yscr__comp_push(c, &v);
                if (sys == c->last_sys_id) c->last_resolved = 1;
                YSCR__CREL(s4);
            }
        }
        YSCR__CREL(st);
    }
}

static void yscr__comp_close(void* vctx);

/* Set by open() around AUTO's try of COMPOSITION; open() calls are never
 * concurrent (MEMORY AND THREADS). */
static int yscr__comp_auto;

#if defined(_M_ARM64) || defined(__aarch64__) || defined(_M_IX86) || defined(__i386__)
static int yscr__comp_open(void* vctx, const yscr_presenter_open* in, yscr_caps* caps,
                             char* err, size_t err_cap) {
    memset(vctx, 0, sizeof(yscr__comp));
    (void)in; (void)caps;
    yscr__set_error(err, err_cap, "ysp_screen: COMPOSITION is x64 only: the struct-return ABI it depends on "
                      "differs on ARM64 and x86 and has not been tested there");
    return YSCR_ERR_NOT_IMPLEMENTED;
}
#else
static int yscr__comp_open(void* vctx, const yscr_presenter_open* in, yscr_caps* caps,
                             char* err, size_t err_cap) {
    yscr__comp* c = (yscr__comp*)vctx;
    HMODULE d3d11, dcomp, user32;
    yscr__D3D11CreateDevice_fn create_device;
    yscr__CreatePresentationFactory_fn create_pf;
    yscr__DCompositionCreateDevice_fn create_dc;
    yscr__DCompositionCreateSurfaceHandle_fn create_sh;
    yscr__CreateDXGIFactory1_fn create_factory;
    yscr__MonitorFromWindow_fn monitor_from_window;
    IDXGIFactory1* fac1 = NULL;
    IDXGIAdapter1* pick = NULL;
    IDXGIDevice* dxdev = NULL;
    D3D_FEATURE_LEVEL levels[2];
    HRESULT hr;
    UINT i, j;
    yscr__EGLint attrs[16], n_cfg = 0, egl_major = 0, egl_minor = 0;
    yscr__EGLConfig cfg = NULL;
    RECT src;

    memset(c, 0, sizeof *c);
    if (!in->window) { yscr__set_error(err, err_cap, "ysp_screen: no window"); return YSCR_ERR_ARG; }
    c->hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(in->window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    SDL_GetWindowSizeInPixels(in->window, &c->w, &c->h);
    c->period_ns = in->mode && in->mode->period_ns > 0 ? in->mode->period_ns : 16666667;
    d3d11 = LoadLibraryW(L"d3d11.dll");
    dcomp = LoadLibraryW(L"dcomp.dll");
    user32 = LoadLibraryW(L"user32.dll");
    create_device = d3d11 ? (yscr__D3D11CreateDevice_fn)(yscr_proc)GetProcAddress(d3d11, "D3D11CreateDevice") : NULL;
    create_pf = dcomp ? (yscr__CreatePresentationFactory_fn)(yscr_proc)GetProcAddress(dcomp, "CreatePresentationFactory") : NULL;
    create_dc = dcomp ? (yscr__DCompositionCreateDevice_fn)(yscr_proc)GetProcAddress(dcomp, "DCompositionCreateDevice") : NULL;
    create_sh = dcomp ? (yscr__DCompositionCreateSurfaceHandle_fn)(yscr_proc)GetProcAddress(dcomp, "DCompositionCreateSurfaceHandle") : NULL;
    c->get_stats = dcomp ? (yscr__DCompositionGetStatistics_fn)(yscr_proc)GetProcAddress(dcomp, "DCompositionGetStatistics") : NULL;
    c->get_target_stats = dcomp ? (yscr__DCompositionGetTargetStatistics_fn)(yscr_proc)GetProcAddress(dcomp, "DCompositionGetTargetStatistics") : NULL;
    create_factory = (yscr__CreateDXGIFactory1_fn)(yscr_proc)GetProcAddress(LoadLibraryW(L"dxgi.dll"), "CreateDXGIFactory1");
    monitor_from_window = user32 ? (yscr__MonitorFromWindow_fn)(yscr_proc)GetProcAddress(user32, "MonitorFromWindow") : NULL;
    if (!c->hwnd || !create_device || !create_pf || !create_dc || !create_sh || !create_factory || !monitor_from_window) {
        yscr__set_error(err, err_cap, "ysp_screen: the composition swapchain needs Windows 11 (dcomp.dll "
                          "CreatePresentationFactory)");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    if (SUCCEEDED(create_factory(YSCR__IID(yscr__IID_IDXGIFactory1), (void**)&fac1))) {
        HMONITOR mon = monitor_from_window(c->hwnd, 1);
        for (i = 0; !pick; i++) {
            IDXGIAdapter1* ad = NULL;
            if (YSCR__CALL(fac1, EnumAdapters1, i, &ad) != S_OK) break;
            for (j = 0; ; j++) {
                IDXGIOutput* o = NULL;
                DXGI_OUTPUT_DESC od;
                if (YSCR__CALL(ad, EnumOutputs, j, &o) != S_OK) break;
                YSCR__CALL(o, GetDesc, &od);
                YSCR__RELEASE(o);
                if (od.Monitor == mon) { pick = ad; break; }
            }
            if (pick != ad) YSCR__RELEASE(ad);
        }
        YSCR__RELEASE(fac1);
    }
    if (pick) {
        DXGI_ADAPTER_DESC1 ad;
        YSCR__CALL(pick, GetDesc1, &ad);
        WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, c->adapter, (int)sizeof c->adapter - 1, NULL, NULL);
    }
    levels[0] = D3D_FEATURE_LEVEL_11_1; levels[1] = D3D_FEATURE_LEVEL_11_0;
    hr = create_device((IDXGIAdapter*)pick, pick ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, NULL,
                       yscr__device_flags(in), levels, 2, D3D11_SDK_VERSION, &c->dev, NULL, &c->dctx);
    YSCR__RELEASE(pick);
    if (FAILED(hr)) { yscr__device_error(in, hr, err, err_cap); return YSCR_ERR_LOST; }
    yscr__device_protect(in, c->dev);
    YSCR__CALL(c->dctx, QueryInterface, YSCR__IID(yscr__IID_ID3D11DeviceContext1), (void**)&c->dctx1);

    hr = create_pf(c->dev, &yscr__IID_IPresentationFactory, (void**)&c->pf);
    if (FAILED(hr) || !YSCR__C0(c->pf, IsPresentationSupported)) {
        yscr__comp_close(c);
        yscr__set_error(err, err_cap, "ysp_screen: this GPU and driver do not support the composition swapchain");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    /* AUTO takes COMPOSITION only where its frames can reach the tier 1
     * path; a composed onset there is DWM's plan (tier 3). */
    if (yscr__comp_auto && !YSCR__C0(c->pf, IsPresentationSupportedWithIndependentFlip)) {
        yscr__comp_close(c);
        yscr__set_error(err, err_cap, "ysp_screen: no independent flip for the composition swapchain on this output");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    caps->vrr_capable = false;
    if (FAILED(YSCR__C(c->pf, CreatePresentationManager, (void**)&c->pm)) ||
        FAILED(create_sh(0x0003 /* COMPOSITIONOBJECT_ALL_ACCESS */, NULL, &c->surface_handle)) ||
        FAILED(YSCR__C(c->pm, CreatePresentationSurface, c->surface_handle, (void**)&c->ps))) {
        yscr__comp_close(c);
        yscr__set_error(err, err_cap, "ysp_screen: presentation manager or surface failed");
        return YSCR_ERR_LOST;
    }
    YSCR__CALL(c->dev, QueryInterface, YSCR__IID(yscr__IID_IDXGIDevice), (void**)&dxdev);
    hr = dxdev ? create_dc(dxdev, &yscr__IID_IDCompositionDevice, (void**)&c->dc) : E_FAIL;
    YSCR__RELEASE(dxdev);
    if (FAILED(hr) ||
        FAILED(YSCR__C(c->dc, CreateTargetForHwnd, c->hwnd, TRUE, (void**)&c->target)) ||
        FAILED(YSCR__C(c->dc, CreateVisual, (void**)&c->visual)) ||
        FAILED(YSCR__C(c->dc, CreateSurfaceFromHandle, c->surface_handle, (void**)&c->dsurf)) ||
        FAILED(YSCR__C(c->visual, SetContent, (void*)c->dsurf)) ||
        FAILED(YSCR__C(c->target, SetRoot, (void*)c->visual)) ||
        FAILED(YSCR__C0(c->dc, Commit))) {
        yscr__comp_close(c);
        yscr__set_error(err, err_cap, "ysp_screen: DirectComposition target or visual failed");
        return YSCR_ERR_LOST;
    }
    YSCR__C(c->pm, EnablePresentStatisticsKind, YSCR__KIND_STATUS, 1);
    YSCR__C(c->pm, EnablePresentStatisticsKind, YSCR__KIND_COMPOSITION, 1);
    YSCR__C(c->pm, EnablePresentStatisticsKind, YSCR__KIND_IFLIP, 1);
    YSCR__C(c->pm, GetPresentStatisticsAvailableEvent, &c->stat_event);
    YSCR__C(c->pm, GetLostEvent, &c->lost_event);
    YSCR__C(c->ps, SetAlphaMode, (int)DXGI_ALPHA_MODE_IGNORE);
    YSCR__C(c->ps, SetColorSpace, (int)DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
    /* Without a source rectangle nothing shows and every other present is
     * skipped (measured; ntrviewer-hr and StreamLight found the same). */
    src.left = 0; src.top = 0; src.right = c->w; src.bottom = c->h;
    YSCR__C(c->ps, SetSourceRect, &src);

    if (!yscr__egl_load(in->angle_dir, err, err_cap)) { yscr__comp_close(c); return YSCR_ERR_NOT_IMPLEMENTED; }
    c->edev = yscr__egl.CreateDeviceANGLE(YSCR__EGL_D3D11_DEVICE_ANGLE, c->dev, NULL);
    c->dpy = c->edev ? yscr__egl.GetPlatformDisplayEXT(YSCR__EGL_PLATFORM_DEVICE_EXT, c->edev, NULL) : NULL;
    if (!c->dpy || !yscr__egl.Initialize(c->dpy, &egl_major, &egl_minor)) {
        yscr__comp_close(c);
        yscr__set_error(err, err_cap, "ysp_screen: ANGLE display on the D3D11 device failed");
        return YSCR_ERR_LOST;
    }
    attrs[0] = YSCR__EGL_RED_SIZE; attrs[1] = 8; attrs[2] = YSCR__EGL_GREEN_SIZE; attrs[3] = 8;
    attrs[4] = YSCR__EGL_BLUE_SIZE; attrs[5] = 8; attrs[6] = YSCR__EGL_ALPHA_SIZE; attrs[7] = 8;
    attrs[8] = YSCR__EGL_SURFACE_TYPE; attrs[9] = YSCR__EGL_PBUFFER_BIT;
    attrs[10] = YSCR__EGL_RENDERABLE_TYPE; attrs[11] = YSCR__EGL_OPENGL_ES3_BIT;
    attrs[12] = YSCR__EGL_NONE;
    if (!yscr__egl.ChooseConfig(c->dpy, attrs, &cfg, 1, &n_cfg) || n_cfg < 1) {
        yscr__comp_close(c);
        yscr__set_error(err, err_cap, "ysp_screen: no RGBA8 ES 3.0 pbuffer config");
        return YSCR_ERR_LOST;
    }
    attrs[0] = YSCR__EGL_CONTEXT_MAJOR; attrs[1] = 3; attrs[2] = YSCR__EGL_CONTEXT_MINOR; attrs[3] = 0;
    attrs[4] = YSCR__EGL_NONE;
    c->ctx = yscr__egl.CreateContext(c->dpy, cfg, NULL, attrs);
    for (i = 0; i < YSCR__COMP_BUFFERS; i++) {
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = (UINT)c->w; td.Height = (UINT)c->h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        /* what AddBufferFromResource takes: displayable, shared by NT handle */
        td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE | 0x100000 /* SHARED_DISPLAYABLE */;
        attrs[0] = YSCR__EGL_NONE;
        if (FAILED(YSCR__CALL(c->dev, CreateTexture2D, &td, NULL, &c->tex[i])) ||
            FAILED(YSCR__C(c->pm, AddBufferFromResource, (void*)c->tex[i], (void**)&c->buf[i])) ||
            FAILED(YSCR__C(c->buf[i], GetAvailableEvent, &c->avail[i])) ||
            !c->ctx ||
            !(c->pb[i] = yscr__egl.CreatePbufferFromClientBuffer(c->dpy, YSCR__EGL_D3D_TEXTURE_ANGLE, c->tex[i], cfg, attrs))) {
            yscr__comp_close(c);
            yscr__set_error(err, err_cap, "ysp_screen: composition buffer %u failed", i);
            return YSCR_ERR_LOST;
        }
        if (c->dctx1) YSCR__CALL(c->dev, CreateRenderTargetView, (ID3D11Resource*)c->tex[i], NULL, &c->rtv[i]);
    }
    c->flush = (yscr__glFlush_fn)yscr__egl_sym("glFlush");
    {
        yscr__glGetString_fn gs = (yscr__glGetString_fn)yscr__egl_sym("glGetString");
        const char* v;
        yscr__egl.MakeCurrent(c->dpy, c->pb[0], c->pb[0], c->ctx);
        v = gs ? (const char*)gs(YSCR__GL_VERSION) : NULL;
        if (v) {
            const char* a = strstr(v, "ANGLE ");
            char* p;
            yscr__copy(c->angle, sizeof c->angle, a ? a + 6 : v);
            p = strstr(c->angle, " git hash: ");
            if (p) { memmove(p + 1, p + 11, strlen(p + 11) + 1); *p = '/'; }
            p = strchr(c->angle, ')');
            if (p) *p = '\0';
        }
    }
    caps->kind = YSCR_FIXED_GRID;
    caps->native_target = true;
    caps->hw_onset = true;
    caps->max_in_flight = 1;
    c->last_resolved = 1;
    yscr__d3d_codes_open(c->dev, c->dctx, c->dctx1, in, &c->q);
    return YSCR_OK;
}
#endif

static void yscr__comp_close(void* vctx) {
    yscr__comp* c = (yscr__comp*)vctx;
    int i;
    if (c->pm && c->last_sys_id) YSCR__C(c->pm, CancelPresentsFrom, c->last_sys_id + 1);
    yscr__d3d_codes_close(&c->q);
    if (c->dpy) {
        yscr__egl.MakeCurrent(c->dpy, NULL, NULL, NULL);
        for (i = 0; i < YSCR__COMP_BUFFERS; i++) if (c->pb[i]) yscr__egl.DestroySurface(c->dpy, c->pb[i]);
        if (c->ctx) yscr__egl.DestroyContext(c->dpy, c->ctx);
        if (yscr__egl.Terminate) yscr__egl.Terminate(c->dpy);
    }
    if (c->edev && yscr__egl.ReleaseDeviceANGLE) yscr__egl.ReleaseDeviceANGLE(c->edev);
    for (i = 0; i < YSCR__COMP_BUFFERS; i++) {
        YSCR__RELEASE(c->rtv[i]);
        YSCR__CREL(c->buf[i]);
        YSCR__RELEASE(c->tex[i]);
    }
    YSCR__CREL(c->dsurf);
    YSCR__CREL(c->visual);
    YSCR__CREL(c->target);
    YSCR__CREL(c->dc);
    YSCR__CREL(c->ps);
    YSCR__CREL(c->pm);
    YSCR__CREL(c->pf);
    if (c->surface_handle) CloseHandle(c->surface_handle);
    /* The Get*Event calls return a new handle each; releasing the manager
     * and the buffers does not close them (5 handles an open before
     * v0.10.4, measured). */
    for (i = 0; i < YSCR__COMP_BUFFERS; i++) if (c->avail[i]) CloseHandle(c->avail[i]);
    if (c->stat_event) CloseHandle(c->stat_event);
    if (c->lost_event) CloseHandle(c->lost_event);
    YSCR__RELEASE(c->dctx1);
    YSCR__RELEASE(c->dctx);
    YSCR__RELEASE(c->dev);
    memset(c, 0, sizeof *c);
}

/* Whether buffer k is free. A free buffer was found at every present in
 * testing, so the window test replaces this to make the case without one
 * happen (tests/adapt/screen_window_test.c, "nofree"). */
#ifndef YSCR__COMP_IS_AVAILABLE
#define YSCR__COMP_IS_AVAILABLE(c, k, ok) YSCR__C((c)->buf[k], IsAvailable, (ok))
#endif

/* Between frames no presented buffer stays bound (v0.10.3). A shown
 * buffer is released only by a newer present or a covered window, and a
 * draw into it waited until then: ygfx_prime() between flip() and begin()
 * in front, more than 90 s (docs/screen.md, "Between frames"). So after a
 * present framebuffer 0 is a buffer no present holds; with none free,
 * no surface (draws to framebuffer 0 do nothing; reads of it fail). */
static void yscr__comp_park(yscr__comp* c) {
    int i;
    for (i = 1; i < YSCR__COMP_BUFFERS; i++) {
        unsigned char ok = 0;
        int k = (c->cur + i) % YSCR__COMP_BUFFERS;
        if (SUCCEEDED(YSCR__COMP_IS_AVAILABLE(c, k, &ok)) && ok) {
            c->cur = k;
            c->parked = 1;
            yscr__egl.MakeCurrent(c->dpy, c->pb[k], c->pb[k], c->ctx);
            return;
        }
    }
    c->parked = -1;
    yscr__egl.MakeCurrent(c->dpy, NULL, NULL, c->ctx);
}

static void yscr__comp_bind(void* vctx) {
    yscr__comp* c = (yscr__comp*)vctx;
    if (c->parked < 0) yscr__comp_park(c);   /* a buffer may be free now */
    else yscr__egl.MakeCurrent(c->dpy, c->pb[c->cur], c->pb[c->cur], c->ctx);
}

/* One frame in flight: wait until the newest present is settled by a
 * statistic, then for a free buffer. A present that gets no statistic in
 * time was not shown (the window was covered, measured): it completes as
 * OCCLUDED and the frame loop goes on. */
static int yscr__comp_acquire(void* vctx, int64_t deadline_ns, yscr_vblank* newest) {
    yscr__comp* c = (yscr__comp*)vctx;
    HANDLE h[2];
    int i, late = 0;
    newest->t_ns = 0;
    yscr__comp_drain(c);
    if (!c->last_resolved) {
        int64_t give_up = c->last_target_ns ? c->last_target_ns + 3 * c->period_ns : yscr__now() + 3 * c->period_ns;
        if (give_up > deadline_ns) give_up = deadline_ns;
        h[0] = c->stat_event; h[1] = c->lost_event;
        while (!c->last_resolved) {
            int64_t left = give_up - yscr__now();
            DWORD rc;
            /* The clock before the look (v0.24.2): a caller stalled past
             * give_up after a drain called a present whose statistic came
             * in the stall OCCLUDED. A clock past give_up drains again. */
            if (left <= 0) {
                yscr_vblank v;
                yscr__comp_drain(c);
                if (c->last_resolved) break;
                memset(&v, 0, sizeof v);
                v.present_id = yscr__comp_core_id(c, c->last_sys_id);
                v.flags = YSCR_FLIP_OCCLUDED;
                v.path = c->path;
                yscr__comp_push(c, &v);
                c->last_resolved = 1;
                break;
            }
            rc = WaitForMultipleObjects(2, h, FALSE, (DWORD)((left + 999999) / 1000000));
            if (rc == WAIT_OBJECT_0 + 1) return YSCR_ERR_LOST;
            yscr__comp_drain(c);
        }
    }
    for (;;) {
        DWORD rc;
        int64_t left;
        /* the parked buffer first: it is current already */
        for (i = 0; i < YSCR__COMP_BUFFERS; i++) {
            unsigned char ok = 0;
            int k = (c->cur + (c->parked > 0 ? 0 : 1) + i) % YSCR__COMP_BUFFERS;
            if (SUCCEEDED(YSCR__COMP_IS_AVAILABLE(c, k, &ok)) && ok) {
                c->cur = k;
                c->parked = 0;
                yscr__comp_bind(c);
                return YSCR_OK;
            }
        }
        /* The clock before the look (v0.24.2): a caller stalled past the
         * deadline after a look got TIMEOUT for a buffer freed in the
         * stall. A clock past the deadline gets one more look. */
        if (late) return YSCR_ERR_TIMEOUT;
        left = deadline_ns - yscr__now();
        if (left <= 0) { late = 1; continue; }
        rc = WaitForMultipleObjects(YSCR__COMP_BUFFERS, c->avail, FALSE, (DWORD)((left + 999999) / 1000000));
        if (rc == WAIT_FAILED) return YSCR_ERR_LOST;
    }
}

static int yscr__comp_present(void* vctx, const yscr_present_req* req) {
    yscr__comp* c = (yscr__comp*)vctx;
    yscr__SIT target;
    uint64_t sys;
    if (c->flush) c->flush();
    yscr__d3d_finish_frame(c->dctx, c->dctx1, c->rtv[c->cur], (ID3D11Resource*)c->tex[c->cur], &c->q, req);
    if (FAILED(YSCR__C(c->ps, SetBuffer, (void*)c->buf[c->cur]))) return YSCR_ERR_LOST;
    /* QPC time in 100 ns units (measured: interrupt time is 20 ms off on
     * this machine and puts every frame 1.2 periods early). The target
     * persists across presents, so it is set on every one. */
    target.value = req->target_count ? (uint64_t)(req->target_ns / 100) : 0;
    if (FAILED(YSCR__C(c->pm, SetTargetTime, target))) return YSCR_ERR_LOST;
    sys = YSCR__C0(c->pm, GetNextPresentId);
    if (FAILED(YSCR__C0(c->pm, Present))) return YSCR_ERR_LOST;
    c->sys_id[c->map_next & 7] = sys;
    c->core_id[c->map_next & 7] = req->present_id;
    c->map_next++;
    c->last_sys_id = sys;
    c->last_resolved = 0;
    c->last_target_ns = req->target_count ? req->target_ns : 0;
    yscr__comp_park(c);
    return YSCR_OK;
}

static int yscr__comp_completions(void* vctx, yscr_vblank* out, int cap) {
    yscr__comp* c = (yscr__comp*)vctx;
    int n;
    yscr__comp_drain(c);
    n = c->n_done < cap ? c->n_done : cap;
    memcpy(out, c->done, sizeof out[0] * (size_t)n);
    memmove(c->done, c->done + n, sizeof c->done[0] * (size_t)(c->n_done - n));
    c->n_done -= n;
    return n;
}

static int yscr__comp_describe(void* vctx, char* buf, size_t cap) {
    yscr__comp* c = (yscr__comp*)vctx;
    return snprintf(buf, cap, "adapter=\"%s\" angle=%s", c->adapter, c->angle);
}

static uint64_t yscr__comp_gpu_done(void* vctx) { return yscr__d3d_gpu_done(&((yscr__comp*)vctx)->q); }

static const yscr_presenter yscr__comp_presenter = {
    YSCR_PRESENTER_VERSION, "composition", true, false, true,
    yscr__comp_open, yscr__comp_close, yscr__comp_acquire, yscr__comp_present,
    yscr__comp_completions, yscr__dxgi_gl_proc, yscr__comp_bind, yscr__comp_describe,
    yscr__comp_gpu_done
};


/* --- the display's color state and the OS gamma ramp (Windows) ------------ */

/* Own layouts of the display config structs (wingdi.h, Windows 7 and
 * later), so neither the SDK version nor a _WIN32_WINNT another header set
 * decides whether this compiles. tests/compile/screen_com.cpp checks
 * them against the SDK. */
typedef struct yscr__dci_header {
    UINT32 type, size;
    LUID   adapterId;
    UINT32 id;
} yscr__dci_header;
typedef struct yscr__dc_path {      /* DISPLAYCONFIG_PATH_INFO           */
    LUID   src_adapter;
    UINT32 src_id, src_mode, src_status;
    LUID   tgt_adapter;
    UINT32 tgt_id;
    UINT32 tgt_rest[9];
    UINT32 flags;
} yscr__dc_path;
typedef struct yscr__dc_mode {      /* DISPLAYCONFIG_MODE_INFO           */
    UINT32 bytes[16];
} yscr__dc_mode;
typedef struct yscr__dc_source_name {
    yscr__dci_header header;
    WCHAR  viewGdiDeviceName[32];
} yscr__dc_source_name;
typedef struct yscr__dc_preferred {
    yscr__dci_header header;
    UINT32 width, height;
    UINT32 pad_;           /* targetMode holds a UINT64: 8-byte aligned */
    UINT32 targetMode[12];
} yscr__dc_preferred;
typedef struct yscr__aci {
    yscr__dci_header header;
    UINT32 value;                /* bit 1: advanced color enabled; bit 2: wide color enforced */
    UINT32 colorEncoding;
    UINT32 bitsPerColorChannel;
} yscr__aci;
typedef struct yscr__aci2 {
    yscr__dci_header header;
    UINT32 value;
    UINT32 colorEncoding;
    UINT32 bitsPerColorChannel;
    UINT32 activeColorMode;      /* 0 SDR, 1 WCG (auto color management), 2 HDR */
} yscr__aci2;
#define YSCR__DCI_SOURCE_NAME      1
#define YSCR__DCI_PREFERRED_MODE   3
#define YSCR__DCI_ADVANCED_COLOR   9
#define YSCR__DCI_ADVANCED_COLOR_2 15

typedef LONG (WINAPI *yscr__GetDisplayConfigBufferSizes_fn)(UINT32, UINT32*, UINT32*);
typedef LONG (WINAPI *yscr__QueryDisplayConfig_fn)(UINT32, UINT32*, yscr__dc_path*, UINT32*,
                                                     yscr__dc_mode*, void*);
typedef LONG (WINAPI *yscr__DisplayConfigGetDeviceInfo_fn)(yscr__dci_header*);
typedef BOOL (WINAPI *yscr__GetMonitorInfoW_fn)(HMONITOR, LPMONITORINFO);
typedef BOOL (WINAPI *yscr__GammaRamp_fn)(HDC, LPVOID);
typedef HDC  (WINAPI *yscr__CreateDCW_fn)(LPCWSTR, LPCWSTR, LPCWSTR, const DEVMODEW*);
typedef BOOL (WINAPI *yscr__DeleteDC_fn)(HDC);
typedef HHOOK (WINAPI *yscr__SetWindowsHookExW_fn)(int, HOOKPROC, HINSTANCE, DWORD);
typedef BOOL (WINAPI *yscr__UnhookWindowsHookEx_fn)(HHOOK);
typedef LRESULT (WINAPI *yscr__CallNextHookEx_fn)(HHOOK, int, WPARAM, LPARAM);
typedef BOOL (WINAPI *yscr__GetMessageW_fn)(LPMSG, HWND, UINT, UINT);
typedef BOOL (WINAPI *yscr__PeekMessageW_fn)(LPMSG, HWND, UINT, UINT, UINT);
typedef BOOL (WINAPI *yscr__RegisterRawInputDevices_fn)(PCRAWINPUTDEVICE, UINT, UINT);
typedef UINT (WINAPI *yscr__GetRegisteredRawInputDevices_fn)(PRAWINPUTDEVICE, PUINT, UINT);
typedef UINT (WINAPI *yscr__GetRawInputBuffer_fn)(PRAWINPUT, PUINT, UINT);
typedef ATOM (WINAPI *yscr__RegisterClassW_fn)(const WNDCLASSW*);
typedef HWND (WINAPI *yscr__CreateWindowExW_fn)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU,
                                                   HINSTANCE, LPVOID);
typedef BOOL (WINAPI *yscr__DestroyWindow_fn)(HWND);
typedef LRESULT (WINAPI *yscr__DefWindowProcW_fn)(HWND, UINT, WPARAM, LPARAM);
typedef DWORD (WINAPI *yscr__MsgWaitForMultipleObjects_fn)(DWORD, const HANDLE*, BOOL, DWORD, DWORD);
typedef DWORD (WINAPI *yscr__MsgWaitForMultipleObjectsEx_fn)(DWORD, const HANDLE*, DWORD, DWORD, DWORD);
typedef BOOL (WINAPI *yscr__PostMessageW_fn)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL (WINAPI *yscr__PostThreadMessageW_fn)(DWORD, UINT, WPARAM, LPARAM);
typedef SHORT (WINAPI *yscr__GetAsyncKeyState_fn)(int);
typedef HWND (WINAPI *yscr__GetForegroundWindow_fn)(void);
typedef BOOL (WINAPI *yscr__SetForegroundWindow_fn)(HWND);
typedef BOOL (WINAPI *yscr__AllowSetForegroundWindow_fn)(DWORD);
typedef BOOL (WINAPI *yscr__IsWindow_fn)(HWND);
typedef DWORD (WINAPI *yscr__GetWindowThreadProcessId_fn)(HWND, LPDWORD);
typedef BOOL (WINAPI *yscr__IsHungAppWindow_fn)(HWND);
typedef HICON (WINAPI *yscr__CreateIconIndirect_fn)(PICONINFO);
typedef BOOL (WINAPI *yscr__DestroyIcon_fn)(HICON);
typedef LRESULT (WINAPI *yscr__SendMessageW_fn)(HWND, UINT, WPARAM, LPARAM);
typedef UINT (WINAPI *yscr__GetDpiForWindow_fn)(HWND);
typedef int (WINAPI *yscr__GetSystemMetricsForDpi_fn)(int, UINT);
typedef HBITMAP (WINAPI *yscr__CreateDIBSection_fn)(HDC, const BITMAPINFO*, UINT, void**, HANDLE, DWORD);
typedef HBITMAP (WINAPI *yscr__CreateBitmap_fn)(int, int, UINT, UINT, const void*);
typedef BOOL (WINAPI *yscr__DeleteObject_fn)(HGDIOBJ);
typedef int (WINAPI *yscr__GetClassNameW_fn)(HWND, LPWSTR, int);

/* gdi32 and user32 by name, so nothing extra is linked (MinGW links no
 * gdi32 by default). */
static struct yscr__winapi {
    int tried;
    yscr__GetDisplayConfigBufferSizes_fn sizes;
    yscr__QueryDisplayConfig_fn          query;
    yscr__DisplayConfigGetDeviceInfo_fn  info;
    yscr__GetMonitorInfoW_fn             monitor_info;
    yscr__MonitorFromWindow_fn           monitor_from_window;
    yscr__GammaRamp_fn                   get_ramp, set_ramp;
    yscr__CreateDCW_fn                   create_dc;
    yscr__DeleteDC_fn                    delete_dc;
    /* the panic watchdog */
    yscr__SetWindowsHookExW_fn           set_hook;
    yscr__UnhookWindowsHookEx_fn         unhook;
    yscr__CallNextHookEx_fn              next_hook;
    yscr__GetMessageW_fn                 get_message;
    yscr__PeekMessageW_fn                peek_message;
    yscr__PostThreadMessageW_fn          post_thread;
    yscr__GetAsyncKeyState_fn            key_state;
    yscr__GetForegroundWindow_fn         foreground;
    yscr__SetForegroundWindow_fn         set_foreground;
    yscr__AllowSetForegroundWindow_fn    allow_foreground;
    yscr__IsWindow_fn                    is_window;
    yscr__GetWindowThreadProcessId_fn    window_pid;
    yscr__IsHungAppWindow_fn             is_hung;
    yscr__GetClassNameW_fn               class_name;
    /* the window icons */
    yscr__CreateIconIndirect_fn          create_icon;
    yscr__DestroyIcon_fn                 destroy_icon;
    yscr__SendMessageW_fn                send_message;
    yscr__GetDpiForWindow_fn             window_dpi;
    yscr__GetSystemMetricsForDpi_fn      metrics_dpi;
    yscr__CreateDIBSection_fn            create_dib;
    yscr__CreateBitmap_fn                create_bitmap;
    yscr__DeleteObject_fn                delete_object;
    /* the raw mouse reader */
    yscr__RegisterRawInputDevices_fn     raw_register;
    yscr__GetRegisteredRawInputDevices_fn raw_registered;
    yscr__GetRawInputBuffer_fn           raw_buffer;
    yscr__RegisterClassW_fn              register_class;
    yscr__CreateWindowExW_fn             create_window;
    yscr__DestroyWindow_fn               destroy_window;
    yscr__DefWindowProcW_fn              def_proc;
    yscr__MsgWaitForMultipleObjects_fn   msg_wait;
    yscr__MsgWaitForMultipleObjectsEx_fn msg_wait_ex;
    yscr__PostMessageW_fn                post_message;
} yscr__win;

static void yscr__win_load(void) {
    HMODULE u, g;
    if (yscr__win.tried) return;
    yscr__win.tried = 1;
    u = LoadLibraryW(L"user32.dll");
    g = LoadLibraryW(L"gdi32.dll");
    if (u) {
        yscr__win.sizes = (yscr__GetDisplayConfigBufferSizes_fn)(yscr_proc)GetProcAddress(u, "GetDisplayConfigBufferSizes");
        yscr__win.query = (yscr__QueryDisplayConfig_fn)(yscr_proc)GetProcAddress(u, "QueryDisplayConfig");
        yscr__win.info = (yscr__DisplayConfigGetDeviceInfo_fn)(yscr_proc)GetProcAddress(u, "DisplayConfigGetDeviceInfo");
        yscr__win.monitor_info = (yscr__GetMonitorInfoW_fn)(yscr_proc)GetProcAddress(u, "GetMonitorInfoW");
        yscr__win.monitor_from_window = (yscr__MonitorFromWindow_fn)(yscr_proc)GetProcAddress(u, "MonitorFromWindow");
        yscr__win.set_hook = (yscr__SetWindowsHookExW_fn)(yscr_proc)GetProcAddress(u, "SetWindowsHookExW");
        yscr__win.unhook = (yscr__UnhookWindowsHookEx_fn)(yscr_proc)GetProcAddress(u, "UnhookWindowsHookEx");
        yscr__win.next_hook = (yscr__CallNextHookEx_fn)(yscr_proc)GetProcAddress(u, "CallNextHookEx");
        yscr__win.get_message = (yscr__GetMessageW_fn)(yscr_proc)GetProcAddress(u, "GetMessageW");
        yscr__win.peek_message = (yscr__PeekMessageW_fn)(yscr_proc)GetProcAddress(u, "PeekMessageW");
        yscr__win.post_thread = (yscr__PostThreadMessageW_fn)(yscr_proc)GetProcAddress(u, "PostThreadMessageW");
        yscr__win.key_state = (yscr__GetAsyncKeyState_fn)(yscr_proc)GetProcAddress(u, "GetAsyncKeyState");
        yscr__win.foreground = (yscr__GetForegroundWindow_fn)(yscr_proc)GetProcAddress(u, "GetForegroundWindow");
        yscr__win.set_foreground = (yscr__SetForegroundWindow_fn)(yscr_proc)GetProcAddress(u, "SetForegroundWindow");
        yscr__win.allow_foreground = (yscr__AllowSetForegroundWindow_fn)(yscr_proc)GetProcAddress(u, "AllowSetForegroundWindow");
        yscr__win.is_window = (yscr__IsWindow_fn)(yscr_proc)GetProcAddress(u, "IsWindow");
        yscr__win.window_pid = (yscr__GetWindowThreadProcessId_fn)(yscr_proc)GetProcAddress(u, "GetWindowThreadProcessId");
        yscr__win.is_hung = (yscr__IsHungAppWindow_fn)(yscr_proc)GetProcAddress(u, "IsHungAppWindow");
        yscr__win.class_name = (yscr__GetClassNameW_fn)(yscr_proc)GetProcAddress(u, "GetClassNameW");
        yscr__win.create_icon = (yscr__CreateIconIndirect_fn)(yscr_proc)GetProcAddress(u, "CreateIconIndirect");
        yscr__win.destroy_icon = (yscr__DestroyIcon_fn)(yscr_proc)GetProcAddress(u, "DestroyIcon");
        yscr__win.send_message = (yscr__SendMessageW_fn)(yscr_proc)GetProcAddress(u, "SendMessageW");
        yscr__win.window_dpi = (yscr__GetDpiForWindow_fn)(yscr_proc)GetProcAddress(u, "GetDpiForWindow");
        yscr__win.metrics_dpi = (yscr__GetSystemMetricsForDpi_fn)(yscr_proc)GetProcAddress(u, "GetSystemMetricsForDpi");
        yscr__win.raw_register = (yscr__RegisterRawInputDevices_fn)(yscr_proc)GetProcAddress(u, "RegisterRawInputDevices");
        yscr__win.raw_registered = (yscr__GetRegisteredRawInputDevices_fn)(yscr_proc)GetProcAddress(u, "GetRegisteredRawInputDevices");
        yscr__win.raw_buffer = (yscr__GetRawInputBuffer_fn)(yscr_proc)GetProcAddress(u, "GetRawInputBuffer");
        yscr__win.register_class = (yscr__RegisterClassW_fn)(yscr_proc)GetProcAddress(u, "RegisterClassW");
        yscr__win.create_window = (yscr__CreateWindowExW_fn)(yscr_proc)GetProcAddress(u, "CreateWindowExW");
        yscr__win.destroy_window = (yscr__DestroyWindow_fn)(yscr_proc)GetProcAddress(u, "DestroyWindow");
        yscr__win.def_proc = (yscr__DefWindowProcW_fn)(yscr_proc)GetProcAddress(u, "DefWindowProcW");
        yscr__win.msg_wait = (yscr__MsgWaitForMultipleObjects_fn)(yscr_proc)GetProcAddress(u, "MsgWaitForMultipleObjects");
        yscr__win.msg_wait_ex = (yscr__MsgWaitForMultipleObjectsEx_fn)(yscr_proc)GetProcAddress(u, "MsgWaitForMultipleObjectsEx");
        yscr__win.post_message = (yscr__PostMessageW_fn)(yscr_proc)GetProcAddress(u, "PostMessageW");
    }
    if (g) {
        yscr__win.get_ramp = (yscr__GammaRamp_fn)(yscr_proc)GetProcAddress(g, "GetDeviceGammaRamp");
        yscr__win.set_ramp = (yscr__GammaRamp_fn)(yscr_proc)GetProcAddress(g, "SetDeviceGammaRamp");
        yscr__win.create_dc = (yscr__CreateDCW_fn)(yscr_proc)GetProcAddress(g, "CreateDCW");
        yscr__win.delete_dc = (yscr__DeleteDC_fn)(yscr_proc)GetProcAddress(g, "DeleteDC");
        yscr__win.create_dib = (yscr__CreateDIBSection_fn)(yscr_proc)GetProcAddress(g, "CreateDIBSection");
        yscr__win.create_bitmap = (yscr__CreateBitmap_fn)(yscr_proc)GetProcAddress(g, "CreateBitmap");
        yscr__win.delete_object = (yscr__DeleteObject_fn)(yscr_proc)GetProcAddress(g, "DeleteObject");
    }
}

/* An 8-bit identity: every entry's high byte is its index. */
static int yscr__ramp_identity(const WORD* r) {   /* 3 x 256, red first */
    int i;
    for (i = 0; i < 768; i++) if ((r[i] >> 8) != (i & 255)) return 0;
    return 1;
}

/* Ramps this process set, to restore at close, at exit and on SDL's quit. */
#define YSCR__GAMMA_MAX 8
static struct yscr__gamma_entry {
    volatile int32_t used;
    WCHAR dev[32];
    WORD  saved[3][256];
} yscr__gamma[YSCR__GAMMA_MAX];
static int yscr__gamma_atexit, yscr__gamma_watch;

/* close(), exit and the panic watchdog's thread can each get here: the
 * exchange lets one of them restore an entry. */
static void yscr__gamma_restore(int k) {
    HDC dc;
    if (k < 0 || k >= YSCR__GAMMA_MAX) return;
    if (InterlockedExchange((volatile LONG*)&yscr__gamma[k].used, 0) == 0) return;
    if (!yscr__win.create_dc || !yscr__win.set_ramp) return;
    dc = yscr__win.create_dc(yscr__gamma[k].dev, NULL, NULL, NULL);
    if (!dc) return;
    yscr__win.set_ramp(dc, yscr__gamma[k].saved);
    yscr__win.delete_dc(dc);
}

static void yscr__gamma_restore_all(void) {
    int k;
    for (k = 0; k < YSCR__GAMMA_MAX; k++) yscr__gamma_restore(k);
}

static bool SDLCALL yscr__gamma_quit_watch(void* ud, SDL_Event* e) {
    (void)ud;
    if (e && e->type == SDL_EVENT_QUIT) yscr__gamma_restore_all();
    return true;
}

static void yscr__copy_w(char* dst, size_t cap, const WCHAR* w) {
    size_t i;
    for (i = 0; i + 1 < cap && w[i]; i++) dst[i] = (char)(w[i] < 128 ? w[i] : '?');
    dst[i] = '\0';
}

/* Read what the header can of the display's color path, and take the OS
 * gamma ramp for a fullscreen screen unless desc.keep_os_gamma. */
static void yscr__win_display_state(yscr_screen* s, const yscr_desc* desc) {
    HWND hwnd;
    HMONITOR mon;
    MONITORINFOEXW mi;
    yscr__dc_path paths[32];
    yscr__dc_mode modes[64];
    UINT32 np = 32, nm = 64, i;
    int found = 0, cm = -1, bpc = 0, pw = 0, ph = 0;
    const char* gamma = "kept";
    char dev[40];
    s->code_risk = 0;
    yscr__win_load();
    hwnd = s->window ? (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(s->window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL) : NULL;
    mon = (hwnd && yscr__win.monitor_from_window) ? yscr__win.monitor_from_window(hwnd, MONITOR_DEFAULTTONEAREST) : NULL;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!mon || !yscr__win.monitor_info || !yscr__win.monitor_info(mon, (LPMONITORINFO)&mi)) {
        s->code_risk |= YSCR_CODE_RISK_STATE_UNKNOWN;
        yscr__copy(s->os_color, sizeof s->os_color, "os_color=unknown");
        return;
    }
    yscr__copy_w(dev, sizeof dev, mi.szDevice);
    /* advanced color and the panel's own mode, through the display config */
    if (yscr__win.query && yscr__win.info &&
        yscr__win.query(2u /* QDC_ONLY_ACTIVE_PATHS */, &np, paths, &nm, modes, NULL) == ERROR_SUCCESS) {
        for (i = 0; i < np && !found; i++) {
            yscr__dc_source_name src;
            memset(&src, 0, sizeof src);
            src.header.type = YSCR__DCI_SOURCE_NAME;
            src.header.size = sizeof src;
            src.header.adapterId = paths[i].src_adapter;
            src.header.id = paths[i].src_id;
            if (yscr__win.info(&src.header) != ERROR_SUCCESS || wcscmp(src.viewGdiDeviceName, mi.szDevice) != 0) continue;
            found = 1;
            {
                yscr__aci2 a2;
                yscr__aci a1;
                yscr__dc_preferred pm;
                memset(&a2, 0, sizeof a2);
                a2.header.type = YSCR__DCI_ADVANCED_COLOR_2;
                a2.header.size = sizeof a2;
                a2.header.adapterId = paths[i].tgt_adapter;
                a2.header.id = paths[i].tgt_id;
                if (yscr__win.info(&a2.header) == ERROR_SUCCESS) {
                    cm = (int)a2.activeColorMode;
                    bpc = (int)a2.bitsPerColorChannel;
                } else {
                    memset(&a1, 0, sizeof a1);
                    a1.header.type = YSCR__DCI_ADVANCED_COLOR;
                    a1.header.size = sizeof a1;
                    a1.header.adapterId = paths[i].tgt_adapter;
                    a1.header.id = paths[i].tgt_id;
                    if (yscr__win.info(&a1.header) == ERROR_SUCCESS) {
                        cm = (a1.value & 2u) ? 2 : ((a1.value & 4u) ? 1 : 0);
                        bpc = (int)a1.bitsPerColorChannel;
                    }
                }
                memset(&pm, 0, sizeof pm);
                pm.header.type = YSCR__DCI_PREFERRED_MODE;
                pm.header.size = sizeof pm;
                pm.header.adapterId = paths[i].tgt_adapter;
                pm.header.id = paths[i].tgt_id;
                if (yscr__win.info(&pm.header) == ERROR_SUCCESS) { pw = (int)pm.width; ph = (int)pm.height; }
            }
        }
    }
    if (cm < 0) s->code_risk |= YSCR_CODE_RISK_STATE_UNKNOWN;
    if (cm > 0) s->code_risk |= YSCR_CODE_RISK_ADVANCED_COLOR;
    if (!desc->windowed && pw && ph && (pw != s->caps.mode.w || ph != s->caps.mode.h)) s->code_risk |= YSCR_CODE_RISK_SCALED;
    /* the OS ramp: fullscreen only, never a window's, which shares the
     * display with everything else */
    if (!desc->windowed && !desc->keep_os_gamma) {
        HDC dc = yscr__win.create_dc ? yscr__win.create_dc(mi.szDevice, NULL, NULL, NULL) : NULL;
        WORD cur[3][256], id[3][256], back[3][256];
        int k, c;
        gamma = "unreadable";
        if (dc && yscr__win.get_ramp && yscr__win.get_ramp(dc, cur)) {
            if (yscr__ramp_identity(&cur[0][0])) {
                gamma = "identity";
            } else {
                for (c = 0; c < 3; c++) for (k = 0; k < 256; k++) id[c][k] = (WORD)(k * 257);
                for (k = 0; k < YSCR__GAMMA_MAX && yscr__gamma[k].used; k++) { }
                gamma = "refused";
                if (k < YSCR__GAMMA_MAX && yscr__win.set_ramp) {
                    /* registered before the set, so an exit at any point
                     * puts the user's ramp back */
                    memcpy(yscr__gamma[k].saved, cur, sizeof cur);
                    memcpy(yscr__gamma[k].dev, mi.szDevice, sizeof yscr__gamma[k].dev);
                    (void)InterlockedExchange((volatile LONG*)&yscr__gamma[k].used, 1);
                    if (!yscr__gamma_atexit) { yscr__gamma_atexit = 1; atexit(yscr__gamma_restore_all); }
                    if (!yscr__gamma_watch) { yscr__gamma_watch = SDL_AddEventWatch(yscr__gamma_quit_watch, NULL) ? 1 : 0; }
                    if (yscr__win.set_ramp(dc, id) && yscr__win.get_ramp(dc, back) && yscr__ramp_identity(&back[0][0])) {
                        s->gamma_owned = k + 1;
                        gamma = "set";
                    } else {
                        yscr__gamma_restore(k);   /* Windows may accept and ignore a ramp */
                    }
                }
            }
        }
        if (dc) yscr__win.delete_dc(dc);
        if (strcmp(gamma, "identity") != 0 && strcmp(gamma, "set") != 0) s->code_risk |= YSCR_CODE_RISK_GAMMA;
    } else {
        /* not ours to change: report it */
        HDC dc = yscr__win.create_dc ? yscr__win.create_dc(mi.szDevice, NULL, NULL, NULL) : NULL;
        WORD cur[3][256];
        if (dc && yscr__win.get_ramp && yscr__win.get_ramp(dc, cur)) {
            gamma = yscr__ramp_identity(&cur[0][0]) ? "identity(kept)" : "not-identity(kept)";
            if (!yscr__ramp_identity(&cur[0][0])) s->code_risk |= YSCR_CODE_RISK_GAMMA;
        } else {
            gamma = "unreadable(kept)";
            s->code_risk |= YSCR_CODE_RISK_GAMMA;
        }
        if (dc) yscr__win.delete_dc(dc);
    }
    snprintf(s->os_color, sizeof s->os_color, "display=%s color=%s wire_bpc=%d panel=%dx%d os_gamma=%s mhc=unknown "
             "nightlight=unknown", dev, cm == 0 ? "sdr" : cm == 1 ? "wcg" : cm == 2 ? "hdr" : "unknown", bpc, pw, ph, gamma);
}

static void yscr__win_gamma_release(yscr_screen* s) {
    int k, any = 0;
    if (s->gamma_owned) yscr__gamma_restore(s->gamma_owned - 1);
    s->gamma_owned = 0;
    for (k = 0; k < YSCR__GAMMA_MAX; k++) any |= yscr__gamma[k].used;
    if (!any && yscr__gamma_watch) { SDL_RemoveEventWatch(yscr__gamma_quit_watch, NULL); yscr__gamma_watch = 0; }
}

/* Size k of the header's icon as an HICON, or NULL. */
static HICON yscr__win_icon(int k) {
    int side = yscr__icon_size[k][0], i;
    BITMAPINFO bi;
    void* bits = NULL;
    HBITMAP color, mask;
    ICONINFO ii;
    HICON ic = NULL;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = side;
    bi.bmiHeader.biHeight = -side;   /* top row first */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    color = yscr__win.create_dib(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    mask = yscr__win.create_bitmap(side, side, 1, 1, NULL);
    if (color && mask && bits && yscr__icon_decode(k, (uint8_t*)bits, side * 4)) {
        uint8_t* p = (uint8_t*)bits;
        for (i = 0; i < side * side; i++) { uint8_t t = p[i * 4]; p[i * 4] = p[i * 4 + 2]; p[i * 4 + 2] = t; }   /* BGRA */
        memset(&ii, 0, sizeof ii);
        ii.fIcon = TRUE;
        ii.hbmColor = color;
        ii.hbmMask = mask;
        ic = yscr__win.create_icon(&ii);
    }
    if (color) yscr__win.delete_object(color);
    if (mask) yscr__win.delete_object(mask);
    return ic;
}

/* SDL gives a window one icon at its base size, 32 pixels, for the title
 * bar too, where Windows shrinks it (measured, docs/screen.md); the
 * header's icon has a size drawn for each. The smallest size at least as
 * large as the window's icon metric. */
static void yscr__win_icons(yscr_screen* s) {
    HWND hwnd = (HWND)s->hwnd;
    UINT dpi;
    int which, k;
    yscr__win_load();
    if (!hwnd || !yscr__win.create_icon || !yscr__win.send_message || !yscr__win.create_dib ||
        !yscr__win.create_bitmap || !yscr__win.delete_object) return;
    dpi = yscr__win.window_dpi ? yscr__win.window_dpi(hwnd) : 96;
    for (which = 0; which < 2; which++) {
        int metric = which == 0 ? SM_CXSMICON : SM_CXICON;
        int want = yscr__win.metrics_dpi ? yscr__win.metrics_dpi(metric, dpi) : (which == 0 ? 16 : 32);
        HICON ic;
        for (k = 0; k < 2 && yscr__icon_size[k][0] < want; k++) { }
        ic = yscr__win_icon(k);
        if (!ic) continue;
        yscr__win.send_message(hwnd, WM_SETICON, which == 0 ? ICON_SMALL : ICON_BIG, (LPARAM)ic);
        s->win_icon[which] = ic;
    }
}

/* --- the window thread (WINDOW THREAD) -------------------------------------
 * One thread per process makes every window, runs its messages and makes
 * every SDL video call, so a host that idles between frames (time.sleep,
 * input(), Octave's pause) never leaves a window without a pump: Windows
 * marks a window hung after about 4.2 s without one and puts a ghost in
 * front (docs/winthread_probe.md). The frame thread keeps the D3D11 device,
 * the swap path and ANGLE. What keeps the two free of deadlocks (DXGI
 * overview, "Multithread considerations"): the window thread never waits on
 * the frame thread; the frame thread waits on it only for a command, never
 * in a frame. SDL makes the thread that starts its video subsystem its main
 * thread (SDL.c, SDL_InitSubSystem), so this thread starts and stops it. */
#if defined(YSCR__WT)
/* A command the thread has not taken in 5 s is withdrawn before it runs:
 * by the OS's own rule a window whose thread reads no message for 5 s is
 * hung. */
#define YSCR__WT_TAKE_MS  5000u
/* close()'s command, once taken: the destroy of a fullscreen window in a
 * switched mode put the desktop mode back in 1.2 s (measured). */
#define YSCR__WT_CLOSE_MS 5000u
/* The heartbeat: the thread wakes at least this often, so the panic tells a
 * live thread (a beat within 1 s) from a hung one. 4 ms while gamepads are
 * open: SDL polls XInput in its pump. */
#define YSCR__WT_BEAT_MS  100u
#define YSCR__WT_PADS_MS  4u
#define YSCR__WT_ALIVE_NS 1000000000LL

enum { YSCR__WTC_IDLE = 0, YSCR__WTC_POSTED, YSCR__WTC_RUNNING, YSCR__WTC_DONE, YSCR__WTC_CANCELED };

static struct {
    HANDLE           thread;
    DWORD            tid;
    HANDLE           cmd_ev;        /* auto-reset: a command, a release, the stop */
    HANDLE           done_ev;       /* auto-reset: the command ran                */
    CRITICAL_SECTION lock;          /* one command at a time; never deleted       */
    int              lock_ok;
    yscr_window_fn   fn;
    void*            ctx;
    volatile LONG    state;         /* YSCR__WTC_*                                */
    volatile LONG    quit;
    volatile LONG    video;         /* screens whose SDL video it holds: it pumps */
    volatile LONG    pads;          /* screens with gamepads                      */
    volatile int64_t beat;          /* the loop's last pass, rt ns                */
    volatile LONG    release_req;   /* panics that asked for a release            */
    volatile LONG    release_start; /* ... the last one it began                  */
    volatile LONG    release_done;  /* ... the last one it served                 */
    volatile int64_t t_release;     /* when the last release ran, rt ns           */
    volatile LONG    stuck;         /* a command or the stop timed out            */
    int              users;         /* screens whose window it owns               */
    SDL_Window*      wins[YSCR__SLOTS];   /* its windows; this thread only        */
} yscr__wt;

static int yscr__wt_on_thread(void) { return yscr__wt.thread && GetCurrentThreadId() == yscr__wt.tid; }

/* The panic's release (PANIC): the display goes back to the operator and
 * the process lives. Minimized, not destroyed: the frame thread still holds
 * a swap path on each window. SDL leaves fullscreen when a fullscreen
 * window is minimized, which puts back a switched mode. */
static void yscr__wt_do_release(LONG req) {
    int i;
    InterlockedExchange(&yscr__wt.release_start, req);
    for (i = 0; i < YSCR__SLOTS; i++) if (yscr__wt.wins[i]) SDL_MinimizeWindow(yscr__wt.wins[i]);
    SDL_ShowCursor();
    yscr__a_store64(&yscr__wt.t_release, yscr__now());
    InterlockedExchange(&yscr__wt.release_done, req);
}

static DWORD WINAPI yscr__wt_main(LPVOID arg) {
    MSG m;
    (void)arg;
    yscr__win.peek_message(&m, NULL, WM_USER, WM_USER, PM_NOREMOVE);   /* the queue, before ready */
    yscr__a_store64(&yscr__wt.beat, yscr__now());
    SetEvent(yscr__wt.done_ev);
    while (!yscr__wt.quit) {
        LONG req;
        DWORD r = yscr__win.msg_wait_ex(1, &yscr__wt.cmd_ev, yscr__wt.pads ? YSCR__WT_PADS_MS : YSCR__WT_BEAT_MS,
                                        QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r == WAIT_OBJECT_0 &&
            InterlockedCompareExchange(&yscr__wt.state, YSCR__WTC_RUNNING, YSCR__WTC_POSTED) == YSCR__WTC_POSTED) {
            yscr__wt.fn(yscr__wt.ctx);
            InterlockedExchange(&yscr__wt.state, YSCR__WTC_DONE);
            SetEvent(yscr__wt.done_ev);
        }
        req = InterlockedCompareExchange(&yscr__wt.release_req, 0, 0);
        if (req != yscr__wt.release_done) yscr__wt_do_release(req);
        if (yscr__wt.video > 0) SDL_PumpEvents();
        yscr__a_store64(&yscr__wt.beat, yscr__now());
    }
    SDL_CleanupTLS();   /* SDL's per-thread memory of this thread */
    return 0;
}

/* Runs fn(ctx) on the window thread and waits; on that thread, or with no
 * thread, runs it here. A command not taken in 5 s is withdrawn
 * (YSCR_ERR_TIMEOUT; fn did not run). Once taken: run_ms 0 waits as long as
 * fn runs, because fn uses the caller's memory; else at most run_ms, then
 * the thread is left behind (stuck) and YSCR_ERR_TIMEOUT. */
static int yscr__wt_run(yscr_window_fn fn, void* ctx, DWORD run_ms) {
    if (!yscr__wt.thread || yscr__wt_on_thread()) { fn(ctx); return YSCR_OK; }
    if (yscr__wt.stuck) return YSCR_ERR_LOST;
    EnterCriticalSection(&yscr__wt.lock);
    yscr__wt.fn = fn;
    yscr__wt.ctx = ctx;
    InterlockedExchange(&yscr__wt.state, YSCR__WTC_POSTED);
    SetEvent(yscr__wt.cmd_ev);
    if (WaitForSingleObject(yscr__wt.done_ev, YSCR__WT_TAKE_MS) != WAIT_OBJECT_0) {
        if (InterlockedCompareExchange(&yscr__wt.state, YSCR__WTC_CANCELED, YSCR__WTC_POSTED) == YSCR__WTC_POSTED) {
            LeaveCriticalSection(&yscr__wt.lock);
            return YSCR_ERR_TIMEOUT;
        }
        if (WaitForSingleObject(yscr__wt.done_ev, run_ms ? run_ms : INFINITE) != WAIT_OBJECT_0) {
            InterlockedExchange(&yscr__wt.stuck, 1);
            LeaveCriticalSection(&yscr__wt.lock);
            return YSCR_ERR_TIMEOUT;
        }
    }
    InterlockedExchange(&yscr__wt.state, YSCR__WTC_IDLE);
    LeaveCriticalSection(&yscr__wt.lock);
    return YSCR_OK;
}

/* A screen that uses the thread; the first starts it. NULL or why not. */
static const char* yscr__wt_acquire(void) {
    if (yscr__wt.stuck)
        return "the window thread did not answer at an earlier close; SDL's video belongs to it until the process ends";
    if (yscr__wt.users > 0) { yscr__wt.users++; return NULL; }
    yscr__win_load();
    if (!yscr__win.msg_wait_ex || !yscr__win.peek_message) return "window thread: user32.dll lacks MsgWaitForMultipleObjectsEx";
    if (!yscr__wt.lock_ok) { InitializeCriticalSection(&yscr__wt.lock); yscr__wt.lock_ok = 1; }
    yscr__wt.cmd_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    yscr__wt.done_ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    yscr__wt.quit = 0;
    yscr__wt.state = YSCR__WTC_IDLE;
    yscr__wt.video = yscr__wt.pads = 0;
    yscr__wt.release_req = yscr__wt.release_start = yscr__wt.release_done = 0;
    memset(yscr__wt.wins, 0, sizeof yscr__wt.wins);
    yscr__wt.thread = yscr__wt.cmd_ev && yscr__wt.done_ev ? CreateThread(NULL, 0, yscr__wt_main, NULL, 0, &yscr__wt.tid) : NULL;
    if (!yscr__wt.thread || WaitForSingleObject(yscr__wt.done_ev, YSCR__WT_TAKE_MS) != WAIT_OBJECT_0) {
        if (yscr__wt.thread) {   /* its loop never ran: nothing of SDL's is on it */
            InterlockedExchange(&yscr__wt.quit, 1);
            SetEvent(yscr__wt.cmd_ev);
            WaitForSingleObject(yscr__wt.thread, YSCR__WT_TAKE_MS);
            CloseHandle(yscr__wt.thread);
        }
        if (yscr__wt.cmd_ev) CloseHandle(yscr__wt.cmd_ev);
        if (yscr__wt.done_ev) CloseHandle(yscr__wt.done_ev);
        yscr__wt.thread = yscr__wt.cmd_ev = yscr__wt.done_ev = NULL;
        yscr__wt.tid = 0;
        return "window thread: CreateThread failed, or the thread did not start in 5 s";
    }
    yscr__wt.users = 1;
    return NULL;
}

/* The last screen stops the thread. One that does not stop in 5 s is left
 * behind with its handles (stuck), and close() returns. */
static void yscr__wt_release(void) {
    if (yscr__wt.users <= 0 || --yscr__wt.users > 0) return;
    if (yscr__wt.stuck) return;
    InterlockedExchange(&yscr__wt.quit, 1);
    SetEvent(yscr__wt.cmd_ev);
    if (WaitForSingleObject(yscr__wt.thread, YSCR__WT_CLOSE_MS) != WAIT_OBJECT_0) {
        InterlockedExchange(&yscr__wt.stuck, 1);
        return;
    }
    CloseHandle(yscr__wt.thread);
    CloseHandle(yscr__wt.cmd_ev);
    CloseHandle(yscr__wt.done_ev);
    yscr__wt.thread = yscr__wt.cmd_ev = yscr__wt.done_ev = NULL;
    yscr__wt.tid = 0;
    yscr__a_store(&yscr__released, 0);   /* the next open is a new session */
}

/* The thread answered within the last second: its heartbeat is newer. */
static int yscr__wt_alive(void) {
    return yscr__wt.thread && !yscr__wt.stuck &&
           yscr__now() - yscr__a_load64(&yscr__wt.beat) < YSCR__WT_ALIVE_NS;
}

static int yscr__wt_running(void) { return yscr__wt.thread != NULL; }
static int yscr__wt_call(yscr_window_fn fn, void* ctx) { return yscr__wt_run(fn, ctx, 0); }
#endif /* YSCR__WT */

/* --- the panic watchdog (PANIC) ------------------------------------------- */

static struct {
    HANDLE          thread;
    DWORD           tid;
    HHOOK           hook;
    HANDLE          ready;
    volatile LONG   panicking;
    int             armed;          /* screens armed                           */
    UINT            vk;
    int32_t         key_down;       /* the hook's own state of the key: repeats */
    yscr_panic_fn fn;
    void*           ctx;
    volatile int64_t t_panic;       /* when the panic began, for a test        */
} yscr__wd;

/* A key the hook can name: Esc, F1 to F12, a letter or a digit. */
static UINT yscr__vk_of(uint32_t key) {
    if (!yscr__vk_known(key)) return 0;
    if (key == YSCR_KEY_ESCAPE) return VK_ESCAPE;
    if (key >= 0x4000003Au && key <= 0x40000045u) return VK_F1 + (key - 0x4000003Au);   /* SDLK_F1..F12 */
    if (key >= 'a' && key <= 'z') return 'A' + (key - 'a');
    if (key >= '0' && key <= '9') return key;
    return 0;
}

/* Is the foreground window this process's? About 5 s into a hang Windows
 * puts a "Ghost" window of another process in front of a hung one
 * (measured, docs/screen.md), so a ghost counts while one of the
 * screens' windows is hung. */
static int yscr__wd_ours(void) {
    HWND h = yscr__win.foreground();
    DWORD pid = 0;
    WCHAR cls[8];
    int i;
    if (!h) return 0;
    yscr__win.window_pid(h, &pid);
    if (pid == GetCurrentProcessId()) return 1;
    if (!yscr__win.class_name || !yscr__win.is_hung || yscr__win.class_name(h, cls, 8) != 5 ||
        wcscmp(cls, L"Ghost") != 0) return 0;
    for (i = 0; i < YSCR__SLOTS; i++) {
        yscr_screen* s = yscr__slot[i].s;
        if (s && s->hwnd && yscr__win.is_hung((HWND)s->hwnd)) return 1;
    }
    return 0;
}

/* Every key of the session passes through here while the watchdog is
 * armed, and Windows skips a hook that takes longer than
 * LowLevelHooksTimeout: no lock but the abort state's, no I/O, no wait. */
static LRESULT CALLBACK yscr__wd_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && lp) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
        if (k->vkCode == yscr__wd.vk) {
            if (yscr__abort_edge(&yscr__wd.key_down, wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN) && yscr__wd_ours()) {
                uint32_t m = 0;
                if (yscr__win.key_state(VK_SHIFT) < 0) m |= YSCR_MOD_SHIFT;
                if (yscr__win.key_state(VK_CONTROL) < 0) m |= YSCR_MOD_CTRL;
                if (yscr__win.key_state(VK_MENU) < 0) m |= YSCR_MOD_ALT;
                if (yscr__win.key_state(VK_LWIN) < 0 || yscr__win.key_state(VK_RWIN) < 0) m |= YSCR_MOD_GUI;
                if (yscr__abort_key(yscr__ab.key, m, yscr__now(),
                                      YSCR__AB_HOOK | ((k->flags & LLKHF_INJECTED) ? YSCR__AB_INJECTED : 0u)))
                    yscr__win.post_thread(yscr__wd.tid, WM_APP, 0, 0);
            }
        }
    }
    return yscr__win.next_hook(NULL, code, wp, lp);
}

static DWORD WINAPI yscr__wd_last_words(LPVOID arg) {
    (void)arg;
    if (yscr__wd.fn) yscr__wd.fn(yscr__wd.ctx);
    return 0;
}

/* The caller's last words run on their own thread, for at most 1 s: they
 * may wait on something the hung thread holds. */
static void yscr__wd_bounded(LPTHREAD_START_ROUTINE fn) {
    HANDLE h = CreateThread(NULL, 0, fn, NULL, 0, NULL);
    if (h) { WaitForSingleObject(h, 1000); CloseHandle(h); }
}

/* The frame loop looks hung: put back the gamma ramps, then end the
 * process. TerminateProcess, not exit(): exit runs atexit handlers and DLL
 * detach, which can wait on locks the hung thread holds, and only the end
 * of the process takes down a window and a swapchain that another thread
 * owns. Windows puts back a switched display mode as the process ends
 * (measured: ChangeDisplaySettingsExW from here blocked over 1 s on the
 * hung window and the mode came back no sooner). */
static void yscr__panic(void) {
    int64_t now = yscr__now();
    if (InterlockedCompareExchange(&yscr__wd.panicking, 1, 0) != 0) return;
    yscr__wd.t_panic = now;
#if defined(YSCR__WT)
    /* Release, not end, while the window thread answers (decided
     * 2026-10-26): the frame thread may only be idle (MATLAB's pause,
     * Python's input()), and only the windows, the cursor, the mode and the
     * gamma ramps are the operator's to get back. The program learns it at
     * its next begin() and may only close. */
    if (yscr__wt_alive()) {
        LONG req = InterlockedIncrement(&yscr__wt.release_req);
        int k, quit = 0;
        SetEvent(yscr__wt.cmd_ev);
        /* 1 s for the window thread to begin the release, then up to 5 s
         * for it to end: minimizing a fullscreen window in a switched mode
         * puts the desktop mode back first, which took 1.2 to 1.4 s
         * (measured; v0.10.0's 1 s in all ended the process). The hook
         * runs on this thread, so its messages are read meanwhile; a later
         * press is the same panic. */
        for (k = 0; k < 500 && yscr__wt.release_done != req && (k < 100 || yscr__wt.release_start == req); k++) {
            MSG m;
            while (yscr__win.peek_message(&m, NULL, 0, 0, PM_REMOVE)) if (m.message == WM_QUIT) quit = 1;
            Sleep(10);
        }
        if (quit) yscr__win.post_thread(yscr__wd.tid, WM_QUIT, 0, 0);
        if (yscr__wt.release_done == req) {
            yscr__gamma_restore_all();
            yscr__panic_records(now, 1);
            yscr__abort_push(YSCR_ABORT_PANIC, YSCR__AB_HOOK, 0, 0, now);
            yscr__a_store(&yscr__released, 1);
            InterlockedExchange(&yscr__wd.panicking, 0);
            return;
        }
    }
#endif
    /* no key of the session waits on this thread from here */
    if (yscr__wd.hook) { yscr__win.unhook(yscr__wd.hook); yscr__wd.hook = NULL; }
    yscr__panic_records(now, 0);
    yscr__gamma_restore_all();
    if (yscr__wd.fn) yscr__wd_bounded(yscr__wd_last_words);
    TerminateProcess(GetCurrentProcess(), YSCR_PANIC_EXIT_CODE);
}

static DWORD WINAPI yscr__wd_main(LPVOID arg) {
    MSG m;
    HMODULE self = NULL;
    (void)arg;
    yscr__win.peek_message(&m, NULL, WM_USER, WM_USER, PM_NOREMOVE);   /* the queue, before ready */
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(void*)&yscr__wd, &self);
    yscr__wd.hook = yscr__win.set_hook(WH_KEYBOARD_LL, yscr__wd_hook, self, 0);
    SetEvent(yscr__wd.ready);
    if (!yscr__wd.hook) return 1;
    while (yscr__win.get_message(&m, NULL, 0, 0) > 0)
        if (m.message == WM_APP) yscr__panic();
    if (yscr__wd.hook) { yscr__win.unhook(yscr__wd.hook); yscr__wd.hook = NULL; }
    return 0;
}


/* --- the raw mouse reader (desc.raw_mice; INPUT, "Raw mice") ------------------------
 * One per process: Raw Input registration is per process and per usage, so
 * a second registration for mice would take the first one's. SDL's own
 * thread keeps the keyboard (usage 6); this one takes mice (usage 2), flags
 * 0: input only while this process is in front (a participant's clicks are
 * not taken while another program has the focus; an operator window in
 * this process, ImGui's included, keeps the focus in the process). */
#define YSCR__RM_REGISTER (WM_APP + 0x51)
static int yscr__rm_still_ours(void);
static struct {
    volatile int32_t users;
    volatile int32_t registered;   /* the reader's registration is in place */
    HANDLE thread, quit, ready;
    HWND   hwnd;
    UINT   offset;                 /* RAWINPUTHEADER as GetRawInputBuffer lays it */
    uint64_t buf[2048];            /* 16 KB, 8-byte aligned for GetRawInputBuffer */
} yscr__rm;

static LRESULT CALLBACK yscr__rm_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    return yscr__win.def_proc(h, msg, w, l);
}

static int yscr__rm_register(void) {
    RAWINPUTDEVICE rid;
    rid.usUsagePage = 1;
    rid.usUsage = 2;
    rid.dwFlags = 0;
    rid.hwndTarget = yscr__rm.hwnd;
    return yscr__win.raw_register(&rid, 1, sizeof rid) ? 1 : 0;
}

/* Every report waiting, stamped when GetRawInputBuffer() returned: the
 * reports of one call share a stamp (SDL interpolates mouse times across a
 * call; an interpolated time would be a guess). */
static void yscr__rm_drain(void) {
    for (;;) {
        UINT size = (UINT)sizeof yscr__rm.buf, count, i;
        RAWINPUT* in = (RAWINPUT*)(void*)yscr__rm.buf;
        int64_t t;
        count = yscr__win.raw_buffer(in, &size, sizeof(RAWINPUTHEADER));
        t = YSCR__NOW();
        if (count == 0 || count == (UINT)-1) return;
        for (i = 0; i < count; i++) {
            if (in->header.dwType == RIM_TYPEMOUSE) {
                const RAWMOUSE* m = (const RAWMOUSE*)(const void*)((const BYTE*)in + yscr__rm.offset);
                yscr_mouse_event e;
                yin_event ev[12];
                int k, n;
                yscr__mouse_decode(m->usFlags, m->usButtonFlags, m->usButtonData, m->lLastX, m->lLastY,
                                     (uint32_t)(uintptr_t)in->header.hDevice, t, &e);
                /* onto the bridge: one doorbell per event */
                n = yin_from_mouse(&e, ev, 12);
                for (k = 0; k < n; k++) yscr__in_push(&ev[k], 1);
            }
            /* NEXTRAWINPUTBLOCK, which MinGW's headers lack (no QWORD) */
            in = (RAWINPUT*)(void*)(((uintptr_t)in + in->header.dwSize + 7u) & ~(uintptr_t)7u);
        }
    }
}

static DWORD WINAPI yscr__rm_main(LPVOID arg) {
    WNDCLASSW wc;
    MSG m;
    (void)arg;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = yscr__rm_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ysp_screen_raw_mice";
    yscr__win.register_class(&wc);   /* fails harmlessly when a reader ran before */
    yscr__rm.hwnd = yscr__win.create_window(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                                 wc.hInstance, NULL);
    if (yscr__rm.hwnd && yscr__rm_register()) yscr__a_store(&yscr__rm.registered, 1);
    /* the raw keyboard's thread runs at this priority too (SDL) */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    SetEvent(yscr__rm.ready);
    if (!yscr__a_load(&yscr__rm.registered)) return 1;
    for (;;) {
        DWORD w = yscr__win.msg_wait(1, &yscr__rm.quit, FALSE, INFINITE, QS_RAWINPUT | QS_POSTMESSAGE);
        if (w != WAIT_OBJECT_0 + 1) break;
        yscr__rm_drain();
        /* only the reader's own requests: WM_INPUT stays for the buffer */
        while (yscr__win.peek_message(&m, NULL, YSCR__RM_REGISTER, YSCR__RM_REGISTER, PM_REMOVE))
            yscr__a_store(&yscr__rm.registered, yscr__rm_register());
    }
    {
        RAWINPUTDEVICE rid;
        rid.usUsagePage = 1;
        rid.usUsage = 2;
        rid.dwFlags = RIDEV_REMOVE;
        rid.hwndTarget = NULL;
        if (yscr__rm_still_ours()) yscr__win.raw_register(&rid, 1, sizeof rid);
    }
    yscr__win.destroy_window(yscr__rm.hwnd);
    yscr__rm.hwnd = NULL;
    return 0;
}

/* Whether the process's mouse registration still targets the reader's
 * window (relative mode and other code can take it). */
static int yscr__rm_still_ours(void) {
    RAWINPUTDEVICE list[16];
    UINT n = 16, i, got;
    if (!yscr__rm.hwnd) return 0;
    got = yscr__win.raw_registered(list, &n, sizeof list[0]);
    if (got == (UINT)-1) return 1;   /* more than 16 registrations: do not guess */
    for (i = 0; i < got; i++)
        if (list[i].usUsagePage == 1 && list[i].usUsage == 2) return list[i].hwndTarget == yscr__rm.hwnd;
    return 0;
}

static const char* yscr__rm_start(void) {
    BOOL wow = FALSE;
    if (yscr__a_inc(&yscr__rm.users) > 1) return NULL;
    yscr__win_load();
    if (!yscr__win.raw_register || !yscr__win.raw_registered || !yscr__win.raw_buffer ||
        !yscr__win.register_class || !yscr__win.create_window || !yscr__win.destroy_window ||
        !yscr__win.def_proc || !yscr__win.msg_wait || !yscr__win.peek_message || !yscr__win.post_message) {
        yscr__a_store(&yscr__rm.users, 0);
        return "desc.raw_mice: user32.dll lacks the Raw Input calls";
    }
    /* a 32-bit process on 64-bit Windows gets 64-bit headers (SDL does the same) */
    yscr__rm.offset = (UINT)sizeof(RAWINPUTHEADER);
    if (IsWow64Process(GetCurrentProcess(), &wow) && wow) yscr__rm.offset += 8;
    yscr__a_store(&yscr__rm.registered, 0);
    yscr__rm.quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    yscr__rm.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    yscr__rm.thread = (yscr__rm.quit && yscr__rm.ready) ? CreateThread(NULL, 0, yscr__rm_main, NULL, 0, NULL) : NULL;
    if (!yscr__rm.thread || WaitForSingleObject(yscr__rm.ready, 2000) != WAIT_OBJECT_0 ||
        !yscr__a_load(&yscr__rm.registered)) {
        if (yscr__rm.thread) {
            SetEvent(yscr__rm.quit);
            WaitForSingleObject(yscr__rm.thread, 2000);
            CloseHandle(yscr__rm.thread);
        }
        if (yscr__rm.quit) CloseHandle(yscr__rm.quit);
        if (yscr__rm.ready) CloseHandle(yscr__rm.ready);
        yscr__rm.thread = yscr__rm.quit = yscr__rm.ready = NULL;
        yscr__a_store(&yscr__rm.users, 0);
        return "desc.raw_mice: Raw Input registration for mice was refused";
    }
    return NULL;
}

static void yscr__rm_stop(void) {
    if (yscr__a_load(&yscr__rm.users) <= 0) return;
    if (InterlockedDecrement((volatile LONG*)&yscr__rm.users) > 0) return;
    SetEvent(yscr__rm.quit);
    WaitForSingleObject(yscr__rm.thread, 2000);
    CloseHandle(yscr__rm.thread);
    CloseHandle(yscr__rm.quit);
    CloseHandle(yscr__rm.ready);
    yscr__rm.thread = yscr__rm.quit = yscr__rm.ready = NULL;
}

/* The guard's Windows side: is the registration still the reader's, and
 * a request to register again. */
static int yscr__rm_check_registered(void) { return yscr__rm_still_ours(); }
static void yscr__rm_request(void) {
    if (yscr__rm.hwnd) yscr__win.post_message(yscr__rm.hwnd, YSCR__RM_REGISTER, 0, 0);
}

/* The first armed screen starts the watchdog, with its desc's numbers. */
static const char* yscr__wd_arm(yscr_screen* s, const yscr_desc* d) {
    if (yscr__wd.armed == 0) {
        yscr__win_load();
        if (!yscr__win.set_hook || !yscr__win.unhook || !yscr__win.next_hook || !yscr__win.get_message ||
            !yscr__win.peek_message || !yscr__win.post_thread || !yscr__win.key_state ||
            !yscr__win.foreground || !yscr__win.window_pid)
            return "desc.panic: user32.dll lacks the keyboard hook calls";
        yscr__wd.vk = yscr__vk_of(yscr__ab.key);
        yscr__wd.key_down = 0;
        yscr__wd.fn = d->panic_fn;
        yscr__wd.ctx = d->panic_ctx;
        yscr__wd.panicking = 0;
        yscr__wd.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
        yscr__wd.thread = yscr__wd.ready ? CreateThread(NULL, 0, yscr__wd_main, NULL, 0, &yscr__wd.tid) : NULL;
        if (!yscr__wd.thread || WaitForSingleObject(yscr__wd.ready, 2000) != WAIT_OBJECT_0 || !yscr__wd.hook) {
            if (yscr__wd.thread) { WaitForSingleObject(yscr__wd.thread, 2000); CloseHandle(yscr__wd.thread); }
            if (yscr__wd.ready) CloseHandle(yscr__wd.ready);
            yscr__wd.thread = yscr__wd.ready = NULL;
            return "desc.panic: the low-level keyboard hook was refused";
        }
        CloseHandle(yscr__wd.ready);
        yscr__wd.ready = NULL;
        /* it sleeps in GetMessage; raised so a busy frame thread cannot hold
         * up the session's keys behind it */
        SetThreadPriority(yscr__wd.thread, THREAD_PRIORITY_HIGHEST);
        yscr__panic_config(d->panic_presses ? d->panic_presses : 3, d->panic_window_ns ? d->panic_window_ns : YRT_S(2),
                             d->panic_grace_ns ? d->panic_grace_ns : YRT_S(10));
    }
    yscr__wd.armed++;
    s->panic_armed = 1;
    return NULL;
}

static void yscr__wd_disarm(yscr_screen* s) {
    if (s->panic_armed != 1) return;
    s->panic_armed = 0;
    if (--yscr__wd.armed > 0) return;
    yscr__panic_config(0, 0, 0);
    yscr__win.post_thread(yscr__wd.tid, WM_QUIT, 0, 0);
    WaitForSingleObject(yscr__wd.thread, 2000);
    CloseHandle(yscr__wd.thread);
    yscr__wd.thread = NULL;
}

#endif /* YSCR__DXGI */

/* --- GLX presenter (Linux X11) ---------------------------------------------- */

#if defined(YSCR__GLX)

/* The few Xlib, GLX and xcb types the presenter touches. Handles are
 * opaque; the cookie is xcb's one-member struct, so it returns the same
 * way. tests/compile/screen_glx.c checks the constants and the event
 * offsets against the system headers where they exist. */
typedef unsigned long yscr__XID;
typedef struct yscr__xcb_cookie { unsigned int sequence; } yscr__xcb_cookie;
typedef int (*yscr__XErrorHandler)(void* dpy, void* ev);

#define YSCR__GLX_DOUBLEBUFFER          5
#define YSCR__GLX_RED_SIZE              8
#define YSCR__GLX_GREEN_SIZE            9
#define YSCR__GLX_BLUE_SIZE             10
#define YSCR__GLX_DEPTH_SIZE            12
#define YSCR__GLX_STENCIL_SIZE          13
#define YSCR__GLX_SAMPLES               100001
#define YSCR__GLX_VISUAL_ID             0x800B
#define YSCR__GLX_DRAWABLE_TYPE         0x8010
#define YSCR__GLX_RENDER_TYPE           0x8011
#define YSCR__GLX_WINDOW_BIT            0x1
#define YSCR__GLX_RGBA_BIT              0x1
#define YSCR__GLX_CONTEXT_MAJOR_VERSION 0x2091
#define YSCR__GLX_CONTEXT_MINOR_VERSION 0x2092
#define YSCR__GLX_CONTEXT_PROFILE_MASK  0x9126
#define YSCR__GLX_CONTEXT_ES2_PROFILE   0x4
#define YSCR__GLX_SWAP_INTERVAL         0x20F1
#define YSCR__GL_RENDERER               0x1F01u

#define YSCR__PRESENT_MASK_COMPLETE     2u
#define YSCR__PRESENT_COMPLETE_NOTIFY   1
#define YSCR__PRESENT_KIND_PIXMAP       0
#define YSCR__PRESENT_MODE_COPY         0
#define YSCR__PRESENT_MODE_FLIP         1
#define YSCR__PRESENT_MODE_SKIP         2
#define YSCR__XCB_ATOM_CARDINAL         6u
/* xcb_present_complete_notify_event_t is packed, and xcb puts its
 * full_sequence before msc, so the fields are read by offset. */
#define YSCR__PEV_TYPE   8
#define YSCR__PEV_KIND   10
#define YSCR__PEV_MODE   11
#define YSCR__PEV_SERIAL 20
#define YSCR__PEV_UST    24
#define YSCR__PEV_MSC    36

static struct {
    int   tried, ok;
    char  why[160];
    void *x11, *gl, *xcb, *xcbp;
    /* libX11 */
    void* (*OpenDisplay)(const char*);
    int   (*CloseDisplay)(void*);
    char* (*DisplayString)(void*);
    int   (*Sync)(void*, int);
    int   (*Free)(void*);
    int   (*SetInputFocus)(void*, yscr__XID, int, yscr__XID);
    yscr__XErrorHandler (*SetErrorHandler)(yscr__XErrorHandler);
    /* libGL */
    yscr_proc (*GetProcAddress)(const unsigned char*);
    const char* (*QueryExtensionsString)(void*, int);
    void** (*GetFBConfigs)(void*, int, int*);
    int   (*GetFBConfigAttrib)(void*, void*, int, int*);
    yscr__XID (*CreateWindow)(void*, void*, yscr__XID, const int*);
    void  (*DestroyWindow)(void*, yscr__XID);
    int   (*MakeContextCurrent)(void*, yscr__XID, yscr__XID, void*);
    void* (*GetCurrentContext)(void);
    void  (*DestroyContext)(void*, void*);
    void  (*QueryDrawable)(void*, yscr__XID, int, unsigned int*);
    void* (*CreateContextAttribs)(void*, void*, void*, int, const int*);
    int64_t (*SwapBuffersMsc)(void*, yscr__XID, int64_t, int64_t, int64_t);
    int   (*GetSyncValues)(void*, yscr__XID, int64_t*, int64_t*, int64_t*);
    void  (*SwapInterval)(void*, yscr__XID, int);
    /* libxcb, libxcb-present */
    void* (*connect)(const char*, int*);
    void  (*disconnect)(void*);
    int   (*has_error)(void*);
    const uint8_t* (*get_extension_data)(void*, void*);
    uint32_t (*generate_id)(void*);
    void* (*register_xge)(void*, void*, uint32_t, uint32_t*);
    void  (*unregister_xge)(void*, void*);
    void* (*poll_special)(void*, void*);
    void* (*poll_event)(void*);
    void* (*request_check)(void*, yscr__xcb_cookie);
    int   (*get_fd)(void*);
    int   (*flush)(void*);
    yscr__xcb_cookie (*intern_atom)(void*, uint8_t, uint16_t, const char*);
    uint8_t* (*intern_atom_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*change_property)(void*, uint8_t, uint32_t, uint32_t, uint32_t, uint8_t, uint32_t, const void*);
    yscr__xcb_cookie (*get_property)(void*, uint8_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    uint8_t* (*get_property_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*get_selection_owner)(void*, uint32_t);
    uint8_t* (*get_selection_owner_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*get_window_attributes)(void*, uint32_t);
    uint8_t* (*get_window_attributes_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*query_extension)(void*, uint16_t, const char*);
    uint8_t* (*query_extension_reply)(void*, yscr__xcb_cookie, void**);
    void* present_id;   /* xcb_extension_t xcb_present_id */
    yscr__xcb_cookie (*present_select_input_checked)(void*, uint32_t, uint32_t, uint32_t);
} yscr__x;

/* dlsym gives a void*; ISO C converts only between function pointer types,
 * so the copy goes through memcpy. */
static int yscr__x_sym(void* lib, const char* name, void* slot) {
    void* p = lib ? dlsym(lib, name) : NULL;
    memcpy(slot, &p, sizeof p);
    return p != NULL;
}

/* Once per process; never unloaded, as libEGL on Windows: Mesa keeps
 * per-display state that outlives a screen. */
static bool yscr__x_load(void) {
    int ok = 1;
    if (yscr__x.tried) return yscr__x.ok != 0;
    yscr__x.tried = 1;
    yscr__x.x11 = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL);
    yscr__x.gl = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    yscr__x.xcb = dlopen("libxcb.so.1", RTLD_NOW | RTLD_GLOBAL);
    yscr__x.xcbp = dlopen("libxcb-present.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!yscr__x.x11 || !yscr__x.gl || !yscr__x.xcb || !yscr__x.xcbp) {
        snprintf(yscr__x.why, sizeof yscr__x.why, "cannot load %s",
                 !yscr__x.x11 ? "libX11.so.6" : !yscr__x.gl ? "libGL.so.1" : !yscr__x.xcb ? "libxcb.so.1" : "libxcb-present.so.0");
        return false;
    }
    ok &= yscr__x_sym(yscr__x.x11, "XOpenDisplay", &yscr__x.OpenDisplay);
    ok &= yscr__x_sym(yscr__x.x11, "XCloseDisplay", &yscr__x.CloseDisplay);
    ok &= yscr__x_sym(yscr__x.x11, "XDisplayString", &yscr__x.DisplayString);
    ok &= yscr__x_sym(yscr__x.x11, "XSync", &yscr__x.Sync);
    ok &= yscr__x_sym(yscr__x.x11, "XFree", &yscr__x.Free);
    ok &= yscr__x_sym(yscr__x.x11, "XSetErrorHandler", &yscr__x.SetErrorHandler);
    ok &= yscr__x_sym(yscr__x.x11, "XSetInputFocus", &yscr__x.SetInputFocus);
    ok &= yscr__x_sym(yscr__x.gl, "glXGetProcAddressARB", &yscr__x.GetProcAddress);
    ok &= yscr__x_sym(yscr__x.gl, "glXQueryExtensionsString", &yscr__x.QueryExtensionsString);
    ok &= yscr__x_sym(yscr__x.gl, "glXGetFBConfigs", &yscr__x.GetFBConfigs);
    ok &= yscr__x_sym(yscr__x.gl, "glXGetFBConfigAttrib", &yscr__x.GetFBConfigAttrib);
    ok &= yscr__x_sym(yscr__x.gl, "glXCreateWindow", &yscr__x.CreateWindow);
    ok &= yscr__x_sym(yscr__x.gl, "glXDestroyWindow", &yscr__x.DestroyWindow);
    ok &= yscr__x_sym(yscr__x.gl, "glXMakeContextCurrent", &yscr__x.MakeContextCurrent);
    ok &= yscr__x_sym(yscr__x.gl, "glXGetCurrentContext", &yscr__x.GetCurrentContext);
    ok &= yscr__x_sym(yscr__x.gl, "glXDestroyContext", &yscr__x.DestroyContext);
    ok &= yscr__x_sym(yscr__x.gl, "glXQueryDrawable", &yscr__x.QueryDrawable);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_connect", &yscr__x.connect);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_disconnect", &yscr__x.disconnect);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_connection_has_error", &yscr__x.has_error);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_extension_data", &yscr__x.get_extension_data);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_generate_id", &yscr__x.generate_id);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_register_for_special_xge", &yscr__x.register_xge);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_unregister_for_special_event", &yscr__x.unregister_xge);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_poll_for_special_event", &yscr__x.poll_special);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_poll_for_event", &yscr__x.poll_event);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_request_check", &yscr__x.request_check);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_file_descriptor", &yscr__x.get_fd);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_flush", &yscr__x.flush);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_intern_atom", &yscr__x.intern_atom);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_intern_atom_reply", &yscr__x.intern_atom_reply);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_change_property", &yscr__x.change_property);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_property", &yscr__x.get_property);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_property_reply", &yscr__x.get_property_reply);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_selection_owner", &yscr__x.get_selection_owner);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_selection_owner_reply", &yscr__x.get_selection_owner_reply);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_window_attributes", &yscr__x.get_window_attributes);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_window_attributes_reply", &yscr__x.get_window_attributes_reply);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_query_extension", &yscr__x.query_extension);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_query_extension_reply", &yscr__x.query_extension_reply);
    yscr__x.present_id = dlsym(yscr__x.xcbp, "xcb_present_id");
    ok &= yscr__x.present_id != NULL;
    ok &= yscr__x_sym(yscr__x.xcbp, "xcb_present_select_input_checked", &yscr__x.present_select_input_checked);
    if (!ok) {
        snprintf(yscr__x.why, sizeof yscr__x.why, "an entry point is missing from libX11, libGL or libxcb");
        return false;
    }
    /* Extension entry points come through glXGetProcAddressARB; they are
     * checked against the extension string at open. */
    {
        yscr_proc p;
        p = yscr__x.GetProcAddress((const unsigned char*)"glXCreateContextAttribsARB"); memcpy(&yscr__x.CreateContextAttribs, &p, sizeof p);
        p = yscr__x.GetProcAddress((const unsigned char*)"glXSwapBuffersMscOML"); memcpy(&yscr__x.SwapBuffersMsc, &p, sizeof p);
        p = yscr__x.GetProcAddress((const unsigned char*)"glXGetSyncValuesOML"); memcpy(&yscr__x.GetSyncValues, &p, sizeof p);
        p = yscr__x.GetProcAddress((const unsigned char*)"glXSwapIntervalEXT"); memcpy(&yscr__x.SwapInterval, &p, sizeof p);
    }
    yscr__x.ok = 1;
    return true;
}

#define YSCR__GLX_DONE 8

typedef struct yscr__glx {
    void*       dpy;          /* our own Display: SDL's stays SDL's      */
    void*       xc;           /* the Present observer's connection       */
    void*       se;           /* its special event queue                 */
    void*       ctx;          /* GLXContext                              */
    yscr__XID   gwin;         /* GLXWindow on SDL's window               */
    uint32_t    win;          /* SDL's X window                          */
    uint32_t    vrr_atom;
    int         screen;
    int         composited;   /* a compositing manager owned the screen at open */
    int         xwayland;
    int         lost;
    int         hooked;       /* holds SDL's X11 event hook (key times)    */
    int         override;     /* the window is override-redirect           */
    int64_t     period_ns;
    int64_t     sent_sbc;     /* the newest swap made                    */
    int64_t     done_sbc;     /* the newest swap with a completion       */
    int64_t     last_target_ns;
    int64_t     map_sbc[8];
    uint64_t    map_id[8];
    uint32_t    map_next;
    yscr_vblank done[YSCR__GLX_DONE];
    int         n_done;
    uint32_t    n_mode[4];    /* copy, flip, skip, suboptimal copy       */
    uint32_t    n_timeout;    /* swaps that got no event in time         */
    uint32_t    n_lost_done;  /* completions dropped from a full queue   */
    char        renderer[96];
} yscr__glx;

typedef char yscr__glx_fits[sizeof(yscr__glx) <= sizeof(((yscr_screen*)0)->backend_mem) ? 1 : -1];

/* A whole word of a space-separated extension list. */
static int yscr__has_ext(const char* list, const char* name) {
    size_t n = strlen(name);
    const char* p = list;
    while ((p = strstr(p, name)) != NULL) {
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) return 1;
        p += n;
    }
    return 0;
}

static volatile int yscr__glx_xerr;
static int yscr__glx_on_xerr(void* dpy, void* ev) { (void)dpy; (void)ev; yscr__glx_xerr = 1; return 0; }

static uint32_t yscr__glx_atom(void* xc, const char* name, int only_if_exists) {
    yscr__xcb_cookie ck = yscr__x.intern_atom(xc, (uint8_t)only_if_exists, (uint16_t)strlen(name), name);
    uint8_t* r = yscr__x.intern_atom_reply(xc, ck, NULL);
    uint32_t a = 0;
    if (r) { memcpy(&a, r + 8, 4); free(r); }
    return a;
}

static void yscr__glx_push(yscr__glx* g, const yscr_vblank* v) {
    if (g->n_done == YSCR__GLX_DONE) {   /* the core estimates the one lost */
        memmove(g->done, g->done + 1, sizeof g->done[0] * (YSCR__GLX_DONE - 1));
        g->n_done--;
        g->n_lost_done++;
    }
    g->done[g->n_done++] = *v;
}

/* One PresentCompleteNotify. Mesa's serial is the swap's SBC (low 32 bits;
 * the probe matched 600 of 600). Mesa's own NotifyMSC completions arrive on
 * this selection too and are ignored. */
static void yscr__glx_take(yscr__glx* g, const uint8_t* ev) {
    uint16_t type;
    uint32_t serial;
    uint64_t ust, msc;
    yscr_vblank v;
    int k;
    memcpy(&type, ev + YSCR__PEV_TYPE, 2);
    if (type != YSCR__PRESENT_COMPLETE_NOTIFY || ev[YSCR__PEV_KIND] != YSCR__PRESENT_KIND_PIXMAP) return;
    memcpy(&serial, ev + YSCR__PEV_SERIAL, 4);
    memcpy(&ust, ev + YSCR__PEV_UST, 8);
    memcpy(&msc, ev + YSCR__PEV_MSC, 8);
    memset(&v, 0, sizeof v);
    for (k = 0; k < 8; k++)
        if (g->map_sbc[k] && (uint32_t)g->map_sbc[k] == serial) {
            v.present_id = g->map_id[k];
            if (g->map_sbc[k] > g->done_sbc) g->done_sbc = g->map_sbc[k];
            break;
        }
    if (ev[YSCR__PEV_MODE] < 4) g->n_mode[ev[YSCR__PEV_MODE]]++;
    /* UST is CLOCK_MONOTONIC in microseconds, the ysp_rt clock (open()
     * checks it): no correlation. */
    v.t_ns = (int64_t)ust * 1000;
    v.count = (int64_t)msc;
    v.path = ev[YSCR__PEV_MODE] == YSCR__PRESENT_MODE_FLIP ? YSCR_PATH_INDEPENDENT : YSCR_PATH_COMPOSED;
    if (ev[YSCR__PEV_MODE] == YSCR__PRESENT_MODE_SKIP) { v.flags = YSCR_FLIP_SKIPPED; v.t_ns = 0; }
    /* A copy under a compositing manager lands in a redirected pixmap; the
     * screen shows it when the compositor composes, at a time no event
     * gives. XWayland was not measured. */
    if (g->xwayland || (g->composited && v.path == YSCR_PATH_COMPOSED)) v.tier = YSCR_TIER_3;
    yscr__glx_push(g, &v);
}

/* Reads the socket without waiting and takes the events. */
static int yscr__glx_read(yscr__glx* g) {
    int n = 0;
    void* ev;
    /* Makes libxcb read the socket; this connection selects no ordinary
     * events, so the queue is only Present's. */
    free(yscr__x.poll_event(g->xc));
    while ((ev = yscr__x.poll_special(g->xc, g->se)) != NULL) { yscr__glx_take(g, (const uint8_t*)ev); free(ev); n++; }
    if (yscr__x.has_error(g->xc)) g->lost = 1;
    return n;
}

/* Takes the events that have arrived; with timeout_ms > 0, waits up to that
 * long for the first. */
static int yscr__glx_pump(yscr__glx* g, int timeout_ms) {
    int n = 0;
    void* ev;
    while ((ev = yscr__x.poll_special(g->xc, g->se)) != NULL) { yscr__glx_take(g, (const uint8_t*)ev); free(ev); n++; }
    if (n || timeout_ms <= 0) return n;
    {
        struct pollfd pf;
        pf.fd = yscr__x.get_fd(g->xc);
        pf.events = POLLIN;
        pf.revents = 0;
        if (poll(&pf, 1, timeout_ms) <= 0) return 0;
    }
    return yscr__glx_read(g);
}

/* Key times from the X server (INPUT, "X11 key times"). SDL stamps a key
 * when it reads the X socket, which is once per frame in begin(): measured,
 * 8.6 to 16.6 ms after an XTEST key reached the server. The X event carries
 * the server's own time, in ms of CLOCK_MONOTONIC on Xorg (measured: 1.0 to
 * 2.0 ms before the XTEST call). SDL's X11 hook sees each event just before
 * SDL turns it into its own, so the hook queues (keycode, press, time) and
 * yscr_poll() gives each SDL key event the time of its X event. One process,
 * one SDL event thread: no lock. */
#define YSCR__XK_RING 64
static struct {
    int64_t  t[YSCR__XK_RING];       /* ns on the ysp_rt clock; 0 = off clock */
    uint8_t  code[YSCR__XK_RING], down[YSCR__XK_RING], kernel[YSCR__XK_RING];
    uint32_t head, tail;
    int      users;          /* open GLX screens: the hook's holders       */
    uint32_t used, used_kernel, unmatched, off_clock;
} yscr__xk;

/* Kernel key times (INPUT, "X11 key times"). Xorg stamps a key with its own
 * millisecond clock when it reads the key from evdev, not with the kernel's
 * time: measured with a uinput keyboard, 0.97 to 1.99 ms before the kernel's
 * stamp (its clock runs about 1 ms behind, and the ms truncates). Each
 * reader of an evdev node gets every event with the kernel's microsecond
 * time, buffered until it reads, and the kernel queues it for every reader before
 * Xorg can read it. So the hook reads the keyboards' nodes when an X key
 * comes and takes the newest kernel event of that key and direction. No
 * thread: the time does not depend on when it is read. Nodes the user cannot
 * read (no uaccess rule, docs/screen.md "Kernel key times") are skipped, and
 * their keys keep the X server's time. */
#define YSCR__XE_MAX  16
#define YSCR__XE_RING 128
static struct {
    int      fd[YSCR__XE_MAX];
    dev_t    dev[YSCR__XE_MAX];
    int      n, ino;                 /* ino: inotify on /dev/input, or -1  */
    int64_t  t[YSCR__XE_RING];       /* 0 = taken or empty                 */
    uint8_t  code[YSCR__XE_RING], down[YSCR__XE_RING];   /* X keycode     */
    uint32_t head;
} yscr__xe;

static void yscr__xe_add(const char* path) {
    unsigned long bits[256 / (8 * sizeof(unsigned long))], evb = 0;
    struct stat st;
    int fd, i, keys = 0, clk = CLOCK_MONOTONIC;   /* the ysp_rt clock */
    if (yscr__xe.n == YSCR__XE_MAX) return;
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    if (fstat(fd, &st) != 0) { close(fd); return; }
    for (i = 0; i < yscr__xe.n; i++)
        if (yscr__xe.dev[i] == st.st_rdev) { close(fd); return; }   /* IN_ATTRIB after IN_CREATE */
    memset(bits, 0, sizeof bits);
    /* keys below BTN_MISC (0x100); a mouse has buttons only */
    if (ioctl(fd, EVIOCGBIT(0, sizeof evb), &evb) >= 0 && (evb & (1ul << EV_KEY)) &&
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) >= 0)
        for (i = 0; i < (int)(sizeof bits / sizeof bits[0]); i++) if (bits[i]) keys = 1;
    if (!keys || ioctl(fd, EVIOCSCLOCKID, &clk) < 0) { close(fd); return; }
    yscr__xe.fd[yscr__xe.n] = fd;
    yscr__xe.dev[yscr__xe.n++] = st.st_rdev;
}

static void yscr__xe_open(void) {
    DIR* d;
    struct dirent* de;
    char path[64];
    yscr__xe.n = 0;
    yscr__xe.head = 0;
    memset(yscr__xe.t, 0, sizeof yscr__xe.t);
    /* IN_ATTRIB: udev's ACL comes after the node (the uaccess rule) */
    yscr__xe.ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (yscr__xe.ino >= 0 && inotify_add_watch(yscr__xe.ino, "/dev/input", IN_CREATE | IN_ATTRIB) < 0) {
        close(yscr__xe.ino);
        yscr__xe.ino = -1;
    }
    if (!(d = opendir("/dev/input"))) return;
    while ((de = readdir(d)) != NULL)
        if (strncmp(de->d_name, "event", 5) == 0) {
            snprintf(path, sizeof path, "/dev/input/%.40s", de->d_name);
            yscr__xe_add(path);
        }
    closedir(d);
}

static void yscr__xe_close(void) {
    int i;
    for (i = 0; i < yscr__xe.n; i++) close(yscr__xe.fd[i]);
    yscr__xe.n = 0;
    if (yscr__xe.ino >= 0) close(yscr__xe.ino);
    yscr__xe.ino = -1;
}

/* Opens keyboards added to /dev/input since. Called on every X event: Xorg
 * adds a keyboard about a second after its node appears, and the hierarchy
 * events SDL selects come then, so a new keyboard's first key is read. */
static void yscr__xe_hotplug(void) {
    if (yscr__xe.ino >= 0) {
        union { struct inotify_event e; char c[1024]; } u;
        ssize_t r;
        while ((r = read(yscr__xe.ino, &u, sizeof u)) > 0) {
            const char* p = u.c;
            while (p < u.c + r) {
                const struct inotify_event* e = (const struct inotify_event*)(const void*)p;
                if (e->len && strncmp(e->name, "event", 5) == 0) {
                    char path[64];
                    snprintf(path, sizeof path, "/dev/input/%.40s", e->name);
                    yscr__xe_add(path);
                }
                p += sizeof *e + e->len;
            }
        }
    }
}

static void yscr__xe_drain(void) {
    struct input_event b[32];
    int i, j;
    for (i = 0; i < yscr__xe.n; i++) {
        ssize_t r;
        while ((r = read(yscr__xe.fd[i], b, sizeof b)) > 0)
            for (j = 0; j < (int)(r / (ssize_t)sizeof b[0]); j++) {
                uint32_t k;
                /* value 2 is the kernel's repeat; Xorg makes its own */
                if (b[j].type != EV_KEY || b[j].value == 2 || b[j].code > 247) continue;
                k = yscr__xe.head++ % YSCR__XE_RING;
                yscr__xe.t[k] = (int64_t)b[j].input_event_sec * 1000000000 + (int64_t)b[j].input_event_usec * 1000;
                yscr__xe.code[k] = (uint8_t)(b[j].code + 8);   /* Xorg's keycode */
                yscr__xe.down[k] = (uint8_t)(b[j].value != 0);
            }
        if (r < 0 && errno == ENODEV) {   /* unplugged */
            close(yscr__xe.fd[i]);
            yscr__xe.fd[i] = yscr__xe.fd[--yscr__xe.n];
            yscr__xe.dev[i--] = yscr__xe.dev[yscr__xe.n];
        }
    }
}

/* The kernel's time of the X key (code, down) the server stamped at x
 * (ns), or 0. The newest such key up to 3 ms after the server's stamp
 * (measured up to 1.99 ms after it); older ones of the same key are keys this window never got
 * (another window had the focus) and are dropped. Keys more than 100 ms
 * before the stamp are not used: the server was that late, or the key came
 * from elsewhere (XTEST). */
static int64_t yscr__xe_match(uint8_t code, uint8_t down, int64_t x) {
    int64_t best = 0;
    uint32_t i;
    for (i = 0; i < YSCR__XE_RING; i++)
        if (yscr__xe.t[i] && yscr__xe.code[i] == code && yscr__xe.down[i] == down &&
            yscr__xe.t[i] <= x + 3000000 && yscr__xe.t[i] >= x - 100000000 && yscr__xe.t[i] > best)
            best = yscr__xe.t[i];
    if (best)
        for (i = 0; i < YSCR__XE_RING; i++)
            if (yscr__xe.code[i] == code && yscr__xe.down[i] == down && yscr__xe.t[i] <= best) yscr__xe.t[i] = 0;
    return best;
}

static bool SDLCALL yscr__xk_hook(void* ud, XEvent* xev) {
    /* XKeyEvent on LP64: type at 0, time (ms, 32 bits) at 56, keycode at
     * 84; tests/compile/screen_glx.cpp checks them against <X11/Xlib.h> */
    const unsigned char* e = (const unsigned char*)xev;
    int type;
    unsigned int code;
    unsigned long ms;
    int64_t now_ms, t, k = 0;
    uint32_t i;
    (void)ud;
    if (!e) return true;
    yscr__xe_hotplug();
    memcpy(&type, e, sizeof type);
    if (type != 2 && type != 3) return true;   /* KeyPress, KeyRelease */
    memcpy(&code, e + 84, sizeof code);
    memcpy(&ms, e + 56, sizeof ms);
    now_ms = yscr__now() / 1000000;
    t = (now_ms & ~(int64_t)0xffffffff) | (uint32_t)ms;
    if (t > now_ms + 0x80000000LL) t -= 0x100000000LL;
    else if (t < now_ms - 0x80000000LL) t += 0x100000000LL;
    /* a server on another clock: keep SDL's stamp */
    t = t > now_ms + 1000 || t < now_ms - 1000 ? 0 : t * 1000000;
    if (t && yscr__xe.n) {
        yscr__xe_drain();
        k = yscr__xe_match((uint8_t)code, (uint8_t)(type == 2), t);
    }
    if (yscr__xk.head - yscr__xk.tail == YSCR__XK_RING) yscr__xk.tail++;   /* oldest goes */
    i = yscr__xk.head++ % YSCR__XK_RING;
    yscr__xk.t[i] = k ? k : t;
    yscr__xk.kernel[i] = (uint8_t)(k != 0);
    yscr__xk.code[i] = (uint8_t)code;
    yscr__xk.down[i] = (uint8_t)(type == 2);
    return true;
}

/* The time of an SDL key event, on the ysp_rt clock, or 0; *kernel says
 * whether it is the kernel's. Entries before the match are X events SDL
 * folded or dropped (a held key's release and press become one repeat). */
static int64_t yscr__xk_take(uint16_t raw, int down, int* kernel) {
    *kernel = 0;
    while (yscr__xk.tail != yscr__xk.head) {
        uint32_t i = yscr__xk.tail++ % YSCR__XK_RING;
        if (yscr__xk.code[i] == (uint8_t)raw && yscr__xk.down[i] == (uint8_t)down) {
            if (!yscr__xk.t[i]) { yscr__xk.off_clock++; return 0; }
            if (yscr__xk.kernel[i]) yscr__xk.used_kernel++;
            else yscr__xk.used++;
            *kernel = yscr__xk.kernel[i];
            return yscr__xk.t[i];
        }
    }
    yscr__xk.unmatched++;
    return 0;
}

/* The keys yscr_poll() gave the kernel's time, for yscr_event_input() on
 * the same event: only the kernel's time has the source entry's tier, the
 * X server's and SDL's get tier 3 (v0.19.0). The last 16, keyed by the
 * stamp yscr_poll() wrote, the key and the direction; the thread that
 * polls. */
#define YSCR__XK_MEMO 16
static struct { uint64_t ticks; int64_t t; uint16_t raw; uint8_t down; } yscr__xk_memo[YSCR__XK_MEMO];
static uint32_t yscr__xk_memo_next;

static void yscr__xk_memo_put(const SDL_Event* ev, int64_t t) {
    uint32_t i = yscr__xk_memo_next++ % YSCR__XK_MEMO;
    yscr__xk_memo[i].ticks = ev->common.timestamp;
    yscr__xk_memo[i].t = t;
    yscr__xk_memo[i].raw = ev->key.raw;
    yscr__xk_memo[i].down = (uint8_t)(ev->type == SDL_EVENT_KEY_DOWN);
}

/* The kernel's time of an SDL key event that yscr_poll() gave it, or 0. */
static int64_t yscr__xk_kernel_time(const SDL_Event* ev) {
    uint32_t i;
    if (ev->type != SDL_EVENT_KEY_DOWN && ev->type != SDL_EVENT_KEY_UP) return 0;
    for (i = 0; i < YSCR__XK_MEMO; i++)
        if (yscr__xk_memo[i].t && yscr__xk_memo[i].ticks == ev->common.timestamp &&
            yscr__xk_memo[i].raw == ev->key.raw && yscr__xk_memo[i].down == (uint8_t)(ev->type == SDL_EVENT_KEY_DOWN))
            return yscr__xk_memo[i].t;
    return 0;
}

static void yscr__glx_close(void* vctx);

static int yscr__glx_open(void* vctx, const yscr_presenter_open* in, yscr_caps* caps, char* err, size_t err_cap) {
    yscr__glx* g = (yscr__glx*)vctx;
    SDL_PropertiesID props;
    void* sdl_dpy;
    const char* name;
    const char* exts;
    uint32_t visual = 0;
    void** cfgs;
    void* fbc = NULL;
    int i, n = 0, best = 1 << 30;
    memset(g, 0, sizeof *g);
    if (!yscr__x_load()) { yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: %s", yscr__x.why); return YSCR_ERR_NOT_IMPLEMENTED; }
    props = SDL_GetWindowProperties(in->window);
    sdl_dpy = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    g->win = (uint32_t)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    g->screen = (int)SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_SCREEN_NUMBER, 0);
    if (!sdl_dpy || !g->win) {
        yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: SDL's video driver is \"%s\", not x11",
                        SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "none");
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    g->period_ns = in->mode && in->mode->period_ns > 0 ? in->mode->period_ns : 16666667;
    /* Our own connections: SDL pumps its Display on its own terms, and the
     * Present observer must not share Mesa's queue. */
    name = yscr__x.DisplayString(sdl_dpy);
    g->dpy = yscr__x.OpenDisplay(name);
    g->xc = yscr__x.connect(name, NULL);
    if (!g->dpy || !g->xc || yscr__x.has_error(g->xc)) {
        yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: cannot connect to X display %s", name ? name : "(null)");
        yscr__glx_close(g);
        return YSCR_ERR_LOST;
    }
    exts = yscr__x.QueryExtensionsString(g->dpy, g->screen);
    {
        static const char* const need[] = { "GLX_OML_sync_control", "GLX_ARB_create_context",
                                            "GLX_EXT_create_context_es2_profile", "GLX_EXT_swap_control" };
        for (i = 0; i < 4; i++)
            if (!exts || !yscr__has_ext(exts, need[i])) {
                yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: the GL driver lacks %s (Mesa has it)", need[i]);
                yscr__glx_close(g);
                return YSCR_ERR_NOT_IMPLEMENTED;
            }
        if (!yscr__x.CreateContextAttribs || !yscr__x.SwapBuffersMsc || !yscr__x.GetSyncValues || !yscr__x.SwapInterval) {
            yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: an advertised GLX entry point is missing");
            yscr__glx_close(g);
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
    }
    {   /* The window's visual, which the FBConfig must share, and whether
         * it is override-redirect (desc.x11_override_redirect) */
        uint8_t* r = yscr__x.get_window_attributes_reply(g->xc, yscr__x.get_window_attributes(g->xc, g->win), NULL);
        if (r) { memcpy(&visual, r + 8, 4); g->override = r[27] != 0; free(r); }
    }
    /* RGBA8, double-buffered, no depth, stencil or samples, on the window's
     * visual: the back buffer DXGI_FLIP has. */
    cfgs = yscr__x.GetFBConfigs(g->dpy, g->screen, &n);
    for (i = 0; cfgs && i < n; i++) {
        int vid = 0, db = 0, rt = 0, dt = 0, r = 0, gr = 0, b = 0, d = 0, st = 0, ms = 0, cost;
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_VISUAL_ID, &vid);
        if ((uint32_t)vid != visual) continue;
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_DOUBLEBUFFER, &db);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_RENDER_TYPE, &rt);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_DRAWABLE_TYPE, &dt);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_RED_SIZE, &r);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_GREEN_SIZE, &gr);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_BLUE_SIZE, &b);
        if (!db || !(rt & YSCR__GLX_RGBA_BIT) || !(dt & YSCR__GLX_WINDOW_BIT) || r != 8 || gr != 8 || b != 8) continue;
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_DEPTH_SIZE, &d);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_STENCIL_SIZE, &st);
        yscr__x.GetFBConfigAttrib(g->dpy, cfgs[i], YSCR__GLX_SAMPLES, &ms);
        cost = d + st + 64 * ms;
        if (cost < best) { best = cost; fbc = cfgs[i]; }
    }
    if (cfgs) yscr__x.Free(cfgs);
    if (!fbc) {
        yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: no double-buffered RGBA8 FBConfig on the window's visual 0x%x",
                        (unsigned)visual);
        yscr__glx_close(g);
        return YSCR_ERR_NOT_IMPLEMENTED;
    }
    {   /* GL ES 3.0. Xlib's default handler would end the process on the
         * BadMatch a driver without ES gives. */
        static const int attr[] = { YSCR__GLX_CONTEXT_MAJOR_VERSION, 3, YSCR__GLX_CONTEXT_MINOR_VERSION, 0,
                                    YSCR__GLX_CONTEXT_PROFILE_MASK, YSCR__GLX_CONTEXT_ES2_PROFILE, 0 };
        yscr__XErrorHandler old = yscr__x.SetErrorHandler(yscr__glx_on_xerr);
        yscr__glx_xerr = 0;
        g->ctx = yscr__x.CreateContextAttribs(g->dpy, fbc, NULL, 1, attr);
        yscr__x.Sync(g->dpy, 0);
        if (g->ctx) g->gwin = yscr__x.CreateWindow(g->dpy, fbc, g->win, NULL);
        yscr__x.Sync(g->dpy, 0);
        yscr__x.SetErrorHandler(old);
        if (!g->ctx || !g->gwin || yscr__glx_xerr) {
            yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: no GL ES 3.0 context on the window");
            yscr__glx_close(g);
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
    }
    if (!yscr__x.MakeContextCurrent(g->dpy, g->gwin, g->gwin, g->ctx)) {
        yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: glXMakeContextCurrent failed");
        yscr__glx_close(g);
        return YSCR_ERR_LOST;
    }
    {   /* vblank_mode=0 in the environment or driconf turns swap interval 1
         * into 0, and Present then flips without waiting for the vblank. */
        unsigned int iv = 0;
        yscr__x.SwapInterval(g->dpy, g->gwin, 1);
        yscr__x.QueryDrawable(g->dpy, g->gwin, YSCR__GLX_SWAP_INTERVAL, &iv);
        if (iv != 1) {
            yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: swap interval is %u after asking for 1; vblank_mode "
                            "in the environment or a driconf file overrides it", iv);
            yscr__glx_close(g);
            return YSCR_ERR_REFUSED;
        }
    }
    {
        yscr_proc p = yscr__x.GetProcAddress((const unsigned char*)"glGetString");
        yscr__glGetString_fn gs;
        const unsigned char* s;
        memcpy(&gs, &p, sizeof p);
        s = gs ? gs(YSCR__GL_RENDERER) : NULL;
        yscr__copy(g->renderer, sizeof g->renderer, s ? (const char*)s : "?");
    }
    {
        char cm[32];
        uint32_t a, owner = 0;
        snprintf(cm, sizeof cm, "_NET_WM_CM_S%d", g->screen);
        a = yscr__glx_atom(g->xc, cm, 0);
        if (a) {
            uint8_t* r = yscr__x.get_selection_owner_reply(g->xc, yscr__x.get_selection_owner(g->xc, a), NULL);
            if (r) { memcpy(&owner, r + 8, 4); free(r); }
        }
        g->composited = owner != 0;
    }
    {
        uint8_t* r = yscr__x.query_extension_reply(g->xc, yscr__x.query_extension(g->xc, 8, "XWAYLAND"), NULL);
        if (r) { g->xwayland = r[8] != 0; free(r); }
    }
    {   /* The per-swap report: PresentCompleteNotify on a second client's
         * selection; the server sends each selecting client its copy. */
        const uint8_t* ext = yscr__x.get_extension_data(g->xc, yscr__x.present_id);
        void* e;
        uint32_t eid;
        if (!ext || !ext[8]) {
            yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: the X server has no Present extension");
            yscr__glx_close(g);
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
        eid = yscr__x.generate_id(g->xc);
        g->se = yscr__x.register_xge(g->xc, yscr__x.present_id, eid, NULL);
        e = yscr__x.request_check(g->xc, yscr__x.present_select_input_checked(g->xc, eid, g->win, YSCR__PRESENT_MASK_COMPLETE));
        if (e || !g->se) {
            free(e);
            yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: cannot select Present events on the window");
            yscr__glx_close(g);
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
    }
    {   /* One swap, to see that Mesa presents through Present (DRI3; DRI2
         * gives no event) and that its UST is CLOCK_MONOTONIC in us. */
        int64_t ust = 0, msc = 0, sbc = 0, end, now, t0 = yscr__now();
        yscr__x.GetSyncValues(g->dpy, g->gwin, &ust, &msc, &sbc);
        g->sent_sbc = g->done_sbc = sbc;
        g->sent_sbc = yscr__x.SwapBuffersMsc(g->dpy, g->gwin, 0, 0, 0);
        g->map_sbc[0] = g->sent_sbc;
        g->map_id[0] = 0;
        g->map_next = 1;
        end = yscr__now() + 4 * g->period_ns + 100000000;
        /* The clock before the look (v0.24.2): the probe stalled past the
         * end after a look refused a driver whose event came in the stall.
         * A clock past the end gets one more read of the socket. */
        for (;;) {
            now = yscr__now();
            if (g->done_sbc >= g->sent_sbc || g->lost) break;
            if (now >= end) {
                yscr__glx_read(g);
                break;
            }
            yscr__glx_pump(g, (int)((end - now) / 1000000) + 1);
        }
        now = yscr__now();
        if (g->done_sbc < g->sent_sbc || g->n_done == 0) {
            yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: no Present event for a swap; the driver presents "
                            "without DRI3 (LIBGL_DRI3_DISABLE?)");
            yscr__glx_close(g);
            return YSCR_ERR_NOT_IMPLEMENTED;
        }
        {
            /* The swap's UST is between the clock before the swap and the
             * clock after its event: a stall widens that bracket, it cannot
             * fail it, where "now less the UST" grew by the stall. */
            int64_t u = g->done[g->n_done - 1].t_ns;
            if (u < t0 - 4 * g->period_ns - 100000000 || u > now + 2 * g->period_ns) {
                int64_t d = now - u;
                yscr__set_error(err, err_cap, "ysp_screen: GLX_OML: the Present UST is %lld ms from CLOCK_MONOTONIC "
                                "(not that clock in microseconds)", (long long)(d / 1000000));
                yscr__glx_close(g);
                return YSCR_ERR_NOT_IMPLEMENTED;
            }
        }
        g->n_done = 0;
        memset(g->n_mode, 0, sizeof g->n_mode);
    }
    {   /* Mesa sets _VARIABLE_REFRESH = 1 on the window at its first swap
         * when its driconf adaptive_sync is on, the default, and not again
         * (measured: set before that swap, it was 1 again after). The
         * header never runs variable refresh. */
        uint32_t zero = 0;
        g->vrr_atom = yscr__glx_atom(g->xc, "_VARIABLE_REFRESH", 0);
        if (g->vrr_atom) yscr__x.change_property(g->xc, 0, g->win, g->vrr_atom, YSCR__XCB_ATOM_CARDINAL, 32, 1, &zero);
        yscr__x.flush(g->xc);
    }
    if (g->override) {
        /* No window manager gives an override-redirect window the focus
         * (measured: no injected key reached it); RevertToParent (2), now
         * (CurrentTime, 0). Taken again by any program that sets focus. */
        yscr__x.SetInputFocus(g->dpy, (yscr__XID)g->win, 2, 0);
        yscr__x.Sync(g->dpy, 0);
    }
    caps->kind = YSCR_FIXED_GRID;
    caps->native_target = true;
    caps->hw_onset = true;
    caps->max_in_flight = 1;
    caps->vrr_capable = false;
    /* SDL has one X11 hook per process: an application's own replaces this
     * one, and its keys keep SDL's stamps (counted as unmatched) */
    if (yscr__xk.users++ == 0) {
        yscr__xk.head = yscr__xk.tail = 0;
        yscr__xe_open();
        SDL_SetX11EventHook(yscr__xk_hook, NULL);
    }
    g->hooked = 1;
    return YSCR_OK;
}

static void yscr__glx_close(void* vctx) {
    yscr__glx* g = (yscr__glx*)vctx;
    if (g->hooked && --yscr__xk.users == 0) {
        SDL_SetX11EventHook(NULL, NULL);
        yscr__xe_close();
    }
    if (g->dpy) {
        if (g->ctx) yscr__x.MakeContextCurrent(g->dpy, 0, 0, NULL);
        if (g->gwin) yscr__x.DestroyWindow(g->dpy, g->gwin);
        if (g->ctx) yscr__x.DestroyContext(g->dpy, g->ctx);
        yscr__x.CloseDisplay(g->dpy);
    }
    if (g->xc) {
        if (g->se) yscr__x.unregister_xge(g->xc, g->se);
        yscr__x.disconnect(g->xc);
    }
    memset(g, 0, sizeof *g);
}

static void yscr__glx_bind(void* vctx) {
    yscr__glx* g = (yscr__glx*)vctx;
    if (yscr__x.GetCurrentContext() != g->ctx) yscr__x.MakeContextCurrent(g->dpy, g->gwin, g->gwin, g->ctx);
}

/* One frame in flight: wait for the newest swap's event. One that gets
 * none in 4 periods past its target completes with no time (OCCLUDED: an
 * unmapped window gets none), and the frame loop goes on. */
static int yscr__glx_acquire(void* vctx, int64_t deadline_ns, yscr_vblank* newest) {
    yscr__glx* g = (yscr__glx*)vctx;
    int idle;
    newest->t_ns = 0;
    yscr__glx_pump(g, 0);
    idle = g->done_sbc >= g->sent_sbc;
    if (!idle) {
        int64_t give_up = (g->last_target_ns ? g->last_target_ns : yscr__now()) + 4 * g->period_ns;
        if (give_up > deadline_ns) give_up = deadline_ns;
        while (g->done_sbc < g->sent_sbc && !g->lost) {
            int64_t left = give_up - yscr__now();
            /* The clock before the look (v0.24.2): a caller stalled past
             * give_up after a pump called a swap whose event came in the
             * stall OCCLUDED. A clock past give_up reads the socket again. */
            if (left <= 0) {
                yscr_vblank v;
                yscr__glx_read(g);
                if (g->done_sbc >= g->sent_sbc || g->lost) break;
                memset(&v, 0, sizeof v);
                v.present_id = g->map_id[(g->map_next - 1) & 7];
                v.flags = YSCR_FLIP_OCCLUDED;
                yscr__glx_push(g, &v);
                g->done_sbc = g->sent_sbc;
                g->n_timeout++;
                break;
            }
            yscr__glx_pump(g, (int)(left / 1000000) + 1);
        }
        if (g->lost) return YSCR_ERR_LOST;
    } else {
        /* Nothing in flight (open, after wait_flip): the server's newest
         * vblank for the anchor, one round trip (55 us p50, 92 us p99 in
         * the probe). */
        int64_t ust = 0, msc = 0, sbc = 0;
        if (yscr__x.GetSyncValues(g->dpy, g->gwin, &ust, &msc, &sbc) && ust > 0) {
            newest->t_ns = ust * 1000;
            newest->count = msc;
        }
    }
    yscr__glx_bind(g);
    return YSCR_OK;
}

static int yscr__glx_present(void* vctx, const yscr_present_req* req) {
    yscr__glx* g = (yscr__glx*)vctx;
    int64_t sbc;
    if (g->lost) return YSCR_ERR_LOST;
    /* target 0 is "the next vblank" in OML too (swap interval 1) */
    sbc = yscr__x.SwapBuffersMsc(g->dpy, g->gwin, req->target_count > 0 ? req->target_count : 0, 0, 0);
    if (sbc <= 0) return YSCR_ERR_LOST;
    g->sent_sbc = sbc;
    g->map_sbc[g->map_next & 7] = sbc;
    g->map_id[g->map_next & 7] = req->present_id;
    g->map_next++;
    g->last_target_ns = req->target_count > 0 ? req->target_ns : yscr__now() + g->period_ns;
    return YSCR_OK;
}

static int yscr__glx_completions(void* vctx, yscr_vblank* out, int cap) {
    yscr__glx* g = (yscr__glx*)vctx;
    int n;
    yscr__glx_pump(g, 0);
    n = g->n_done < cap ? g->n_done : cap;
    memcpy(out, g->done, sizeof out[0] * (size_t)n);
    memmove(g->done, g->done + n, sizeof g->done[0] * (size_t)(g->n_done - n));
    g->n_done -= n;
    return n;
}

static int yscr__glx_describe(void* vctx, char* buf, size_t cap) {
    yscr__glx* g = (yscr__glx*)vctx;
    char vrr[16] = "unset";
    if (g->vrr_atom) {   /* read back: whether Mesa set it again */
        uint8_t* r = yscr__x.get_property_reply(g->xc, yscr__x.get_property(g->xc, 0, g->win, g->vrr_atom,
                                                                             YSCR__XCB_ATOM_CARDINAL, 0, 1), NULL);
        uint32_t len = 0, v = 0;
        if (r) {
            memcpy(&len, r + 16, 4);
            if (len >= 1) { memcpy(&v, r + 32, 4); snprintf(vrr, sizeof vrr, "%u", (unsigned)v); }
            free(r);
        }
    }
    /* SDL before 3.4.18 translates a ConfigureNotify against the window's
     * parent with no error handler; when the window manager destroys the
     * frame between its two calls, Xlib ends the process (measured on Xfwm4
     * with SDL 3.4.0: 2 of 10 runs of a bare SDL fullscreen window). */
    return snprintf(buf, cap, "renderer=\"%s\" present=flip:%u,copy:%u,suboptimal:%u,skip:%u,none:%u "
                    "compositor=%s%s window=%s vrr_prop=%s key_time=kernel:%u,x-server:%u,unmatched:%u,off-clock:%u "
                    "evdev_keyboards=%d%s%s",
                    g->renderer, (unsigned)g->n_mode[YSCR__PRESENT_MODE_FLIP], (unsigned)g->n_mode[YSCR__PRESENT_MODE_COPY],
                    (unsigned)g->n_mode[3], (unsigned)g->n_mode[YSCR__PRESENT_MODE_SKIP], (unsigned)g->n_timeout,
                    g->composited ? "yes" : "none", g->xwayland ? " xwayland=yes" : "",
                    g->override ? "override-redirect" : "managed", vrr,
                    (unsigned)yscr__xk.used_kernel, (unsigned)yscr__xk.used, (unsigned)yscr__xk.unmatched,
                    (unsigned)yscr__xk.off_clock, yscr__xe.n,
                    strcmp(vrr, "1") == 0 ? " WARNING=variable-refresh-requested" : "",
                    SDL_GetVersion() < SDL_VERSIONNUM(3, 4, 18) ? " WARNING=sdl-before-3.4.18-x11-race" : "");
}

static yscr_proc yscr__glx_gl_proc(void* vctx, const char* name) {
    (void)vctx;
    return yscr__x.GetProcAddress((const unsigned char*)name);
}

static const yscr_presenter yscr__glx_presenter = {
    YSCR_PRESENTER_VERSION, "glx_oml", true, false, false,
    yscr__glx_open, yscr__glx_close, yscr__glx_acquire, yscr__glx_present,
    yscr__glx_completions, yscr__glx_gl_proc, yscr__glx_bind, yscr__glx_describe, NULL
};


/* --- X11: the gamma ramp, the mode and the panic watchdog -------------------
 * Measured on the Linux rig (docs/screen.md, "X11: gamma, mode and panic"):
 * a CRTC gamma ramp a client sets stays after the client exits, and so
 * does a RandR mode, even after SIGKILL. So the header puts back what it
 * changed at close, at exit() and in a panic, on a connection of its own:
 * the frame thread's may be the one that hangs. RandR and XInput2 come
 * from libxcb-randr and libxcb-xinput, loaded when first needed; without
 * them the presenter works and these features say why they are off. */

typedef struct yscr__xcb_screen_it { void* data; int rem; int index; } yscr__xcb_screen_it;

static struct {
    int  tried, ok;
    void *randr, *xinput;
    void* randr_id;
    void* input_id;
    const uint8_t* (*get_setup)(void*);
    yscr__xcb_screen_it (*roots)(const uint8_t*);
    void (*screen_next)(yscr__xcb_screen_it*);
    yscr__xcb_cookie (*get_input_focus)(void*);
    uint8_t* (*get_input_focus_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*get_keyboard_mapping)(void*, uint8_t, uint8_t);
    uint8_t* (*get_keyboard_mapping_reply)(void*, yscr__xcb_cookie, void**);
    uint32_t* (*get_keyboard_mapping_keysyms)(const void*);
    int (*get_keyboard_mapping_keysyms_length)(const void*);
    void* (*poll_event)(void*);
    yscr__xcb_cookie (*res_current)(void*, uint32_t);
    uint8_t* (*res_current_reply)(void*, yscr__xcb_cookie, void**);
    uint32_t* (*res_current_crtcs)(const void*);
    int (*res_current_crtcs_length)(const void*);
    yscr__xcb_cookie (*crtc_info)(void*, uint32_t, uint32_t);
    uint8_t* (*crtc_info_reply)(void*, yscr__xcb_cookie, void**);
    uint32_t* (*crtc_info_outputs)(const void*);
    int (*crtc_info_outputs_length)(const void*);
    yscr__xcb_cookie (*crtc_gamma)(void*, uint32_t);
    uint8_t* (*crtc_gamma_reply)(void*, yscr__xcb_cookie, void**);
    uint16_t* (*crtc_gamma_red)(const void*);
    uint16_t* (*crtc_gamma_green)(const void*);
    uint16_t* (*crtc_gamma_blue)(const void*);
    yscr__xcb_cookie (*set_crtc_gamma_checked)(void*, uint32_t, uint16_t, const uint16_t*, const uint16_t*, const uint16_t*);
    yscr__xcb_cookie (*set_crtc_config)(void*, uint32_t, uint32_t, uint32_t, int16_t, int16_t, uint32_t, uint16_t,
                                        uint32_t, const uint32_t*);
    uint8_t* (*set_crtc_config_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*output_info)(void*, uint32_t, uint32_t);
    uint8_t* (*output_info_reply)(void*, yscr__xcb_cookie, void**);
    uint8_t* (*output_info_name)(const void*);
    int (*output_info_name_length)(const void*);
    yscr__xcb_cookie (*xi_query_version)(void*, uint16_t, uint16_t);
    uint8_t* (*xi_query_version_reply)(void*, yscr__xcb_cookie, void**);
    yscr__xcb_cookie (*xi_select_events_checked)(void*, uint32_t, uint16_t, const void*);
    yscr__xcb_cookie (*xi_get_property)(void*, uint16_t, uint8_t, uint32_t, uint32_t, uint32_t, uint32_t);
    uint8_t* (*xi_get_property_reply)(void*, yscr__xcb_cookie, void**);
    char why[96];
} yscr__xx;

static bool yscr__xx_load(void) {
    int ok = 1;
    if (yscr__xx.tried) return yscr__xx.ok != 0;
    yscr__xx.tried = 1;
    if (!yscr__x_load()) { yscr__copy(yscr__xx.why, sizeof yscr__xx.why, "no libX11, libGL or libxcb"); return false; }
    yscr__xx.randr = dlopen("libxcb-randr.so.0", RTLD_NOW | RTLD_GLOBAL);
    yscr__xx.xinput = dlopen("libxcb-xinput.so.0", RTLD_NOW | RTLD_GLOBAL);
    if (!yscr__xx.randr || !yscr__xx.xinput) {
        yscr__copy(yscr__xx.why, sizeof yscr__xx.why, !yscr__xx.randr ? "no libxcb-randr.so.0" : "no libxcb-xinput.so.0");
        return false;
    }
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_setup", &yscr__xx.get_setup);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_setup_roots_iterator", &yscr__xx.roots);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_screen_next", &yscr__xx.screen_next);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_input_focus", &yscr__xx.get_input_focus);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_input_focus_reply", &yscr__xx.get_input_focus_reply);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_keyboard_mapping", &yscr__xx.get_keyboard_mapping);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_keyboard_mapping_reply", &yscr__xx.get_keyboard_mapping_reply);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_keyboard_mapping_keysyms", &yscr__xx.get_keyboard_mapping_keysyms);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_get_keyboard_mapping_keysyms_length", &yscr__xx.get_keyboard_mapping_keysyms_length);
    ok &= yscr__x_sym(yscr__x.xcb, "xcb_poll_for_event", &yscr__xx.poll_event);
    yscr__xx.randr_id = dlsym(yscr__xx.randr, "xcb_randr_id");
    ok &= yscr__xx.randr_id != NULL;
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_screen_resources_current", &yscr__xx.res_current);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_screen_resources_current_reply", &yscr__xx.res_current_reply);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_screen_resources_current_crtcs", &yscr__xx.res_current_crtcs);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_screen_resources_current_crtcs_length", &yscr__xx.res_current_crtcs_length);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_info", &yscr__xx.crtc_info);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_info_reply", &yscr__xx.crtc_info_reply);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_info_outputs", &yscr__xx.crtc_info_outputs);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_info_outputs_length", &yscr__xx.crtc_info_outputs_length);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_gamma", &yscr__xx.crtc_gamma);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_gamma_reply", &yscr__xx.crtc_gamma_reply);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_gamma_red", &yscr__xx.crtc_gamma_red);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_gamma_green", &yscr__xx.crtc_gamma_green);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_crtc_gamma_blue", &yscr__xx.crtc_gamma_blue);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_set_crtc_gamma_checked", &yscr__xx.set_crtc_gamma_checked);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_set_crtc_config", &yscr__xx.set_crtc_config);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_set_crtc_config_reply", &yscr__xx.set_crtc_config_reply);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_output_info", &yscr__xx.output_info);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_output_info_reply", &yscr__xx.output_info_reply);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_output_info_name", &yscr__xx.output_info_name);
    ok &= yscr__x_sym(yscr__xx.randr, "xcb_randr_get_output_info_name_length", &yscr__xx.output_info_name_length);
    yscr__xx.input_id = dlsym(yscr__xx.xinput, "xcb_input_id");
    ok &= yscr__xx.input_id != NULL;
    ok &= yscr__x_sym(yscr__xx.xinput, "xcb_input_xi_query_version", &yscr__xx.xi_query_version);
    ok &= yscr__x_sym(yscr__xx.xinput, "xcb_input_xi_query_version_reply", &yscr__xx.xi_query_version_reply);
    ok &= yscr__x_sym(yscr__xx.xinput, "xcb_input_xi_select_events_checked", &yscr__xx.xi_select_events_checked);
    ok &= yscr__x_sym(yscr__xx.xinput, "xcb_input_xi_get_property", &yscr__xx.xi_get_property);
    ok &= yscr__x_sym(yscr__xx.xinput, "xcb_input_xi_get_property_reply", &yscr__xx.xi_get_property_reply);
    if (!ok) { yscr__copy(yscr__xx.why, sizeof yscr__xx.why, "an entry point is missing from libxcb-randr or libxcb-xinput"); return false; }
    yscr__xx.ok = 1;
    return true;
}

/* The root window of X screen n, or 0. */
static uint32_t yscr__xx_root(void* xc, int n) {
    /* xcb's iterator index is a byte offset, not the screen's number */
    yscr__xcb_screen_it it = yscr__xx.roots(yscr__xx.get_setup(xc));
    int k;
    for (k = 0; it.rem > 0; yscr__xx.screen_next(&it), k++)
        if (k == n) { uint32_t r; memcpy(&r, it.data, 4); return r; }
    return 0;
}

/* --- X11: which X screen a display is on (MULTIPLE DISPLAYS, v0.23.0) -------
 * SDL 3 lists the displays of every X screen but puts each window on
 * $DISPLAY's screen (measured: docs/screen.md, "Two X screens"), and says
 * nothing of a display's screen. Its list has a fixed order
 * (X11_InitModes_XRandR in SDL 3.4): the default screen's primary output,
 * then each screen in turn with its outputs that are not disconnected and
 * have a CRTC, the default screen's primary not twice. The same walk over
 * RandR gives each list place its screen; the walk is taken only when
 * its length and every display's bounds are SDL's. */
#define YSCR__XO_MAX YSCR__FIND_MAX
typedef struct yscr__xo { int screen; int32_t x, y, w, h; } yscr__xo;

/* One screen's usable outputs into out[*n...]; the primary only (pass 1)
 * or all but it (pass 2, skip). */
static void yscr__xo_add(void* xc, uint32_t root, int screen, uint32_t primary, int only, uint32_t skip,
                         yscr__xo* out, int* n) {
    typedef uint32_t* (*outs_fn)(const void*);
    typedef int (*len_fn)(const void*);
    outs_fn outs = NULL;
    len_fn outs_len = NULL;
    uint8_t* res;
    uint32_t cts = 0;
    int k, no;
    if (!yscr__x_sym(yscr__xx.randr, "xcb_randr_get_screen_resources_current_outputs", &outs)
        || !yscr__x_sym(yscr__xx.randr, "xcb_randr_get_screen_resources_current_outputs_length", &outs_len))
        return;
    res = root ? yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL) : NULL;
    if (!res) return;
    memcpy(&cts, res + 12, 4);
    no = outs_len(res);
    for (k = 0; k < no && *n < YSCR__XO_MAX; k++) {
        uint32_t o = outs(res)[k], crtc = 0;
        uint8_t *oi, *ci;
        if ((only && o != primary) || (!only && skip && o == skip)) continue;
        oi = yscr__xx.output_info_reply(xc, yscr__xx.output_info(xc, o, cts), NULL);
        if (!oi) continue;
        memcpy(&crtc, oi + 12, 4);
        if (!crtc || oi[24] == 1 /* RR_Disconnected */) { free(oi); continue; }
        free(oi);
        ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, crtc, cts), NULL);
        if (!ci) continue;
        {
            int16_t x, y;
            uint16_t w, h;
            memcpy(&x, ci + 12, 2); memcpy(&y, ci + 14, 2); memcpy(&w, ci + 16, 2); memcpy(&h, ci + 18, 2);
            out[*n].screen = screen;
            out[*n].x = x; out[*n].y = y; out[*n].w = w; out[*n].h = h;
            (*n)++;
        }
        free(ci);
    }
    free(res);
}

/* SDL's display list as X screens: out[i].screen for SDL's i-th display;
 * the count, or -1 when it cannot be read. *def gets dstr's screen. dstr
 * is SDL's own display string where a window has one; NULL is $DISPLAY,
 * which SDL's XOpenDisplay(NULL) also reads. */
static int yscr__xo_list(const char* dstr, yscr__xo* out, int* def) {
    typedef yscr__xcb_cookie (*prim_fn)(void*, uint32_t);
    typedef uint8_t* (*prim_reply_fn)(void*, yscr__xcb_cookie, void**);
    prim_fn prim = NULL;
    prim_reply_fn prim_reply = NULL;
    void* xc;
    uint32_t primary = 0, root_def;
    int n = 0, screens = 0, s;
    if (!yscr__xx_load()
        || !yscr__x_sym(yscr__xx.randr, "xcb_randr_get_output_primary", &prim)
        || !yscr__x_sym(yscr__xx.randr, "xcb_randr_get_output_primary_reply", &prim_reply))
        return -1;
    *def = 0;
    xc = yscr__x.connect(dstr, def);
    if (!xc || yscr__x.has_error(xc)) { if (xc) yscr__x.disconnect(xc); return -1; }
    { yscr__xcb_screen_it it = yscr__xx.roots(yscr__xx.get_setup(xc)); for (; it.rem > 0; yscr__xx.screen_next(&it)) screens++; }
    root_def = yscr__xx_root(xc, *def);
    if (root_def) {
        uint8_t* r = prim_reply(xc, prim(xc, root_def), NULL);
        if (r) { memcpy(&primary, r + 8, 4); free(r); }
    }
    if (primary) yscr__xo_add(xc, root_def, *def, primary, 1, 0, out, &n);
    for (s = 0; s < screens; s++)
        yscr__xo_add(xc, yscr__xx_root(xc, s), s, primary, 0, s == *def ? primary : 0, out, &n);
    yscr__x.disconnect(xc);
    return n;
}

/* Each listed display's X screen (screen[i] for list[i], SDL's order), and
 * $DISPLAY's in *def: 1 when the walk gives the list's length and every
 * display's bounds, else 0 (no RandR, SDL_VIDEO_DISPLAY_PRIORITY, another
 * order). Needs no SDL video. */
static int yscr__xo_screens(const yscr_display_info* list, int n, int* screen, int* def) {
    yscr__xo xo[YSCR__XO_MAX];
    const char* pri = SDL_GetHint("SDL_VIDEO_DISPLAY_PRIORITY");
    int nx, i;
    if ((pri && pri[0]) || n <= 0 || n > YSCR__XO_MAX) return 0;
    nx = yscr__xo_list(NULL, xo, def);
    if (nx != n) return 0;
    for (i = 0; i < n; i++) {
        if (list[i].x != xo[i].x || list[i].y != xo[i].y || list[i].w != xo[i].w || list[i].h != xo[i].h) return 0;
        screen[i] = xo[i].screen;
    }
    return 1;
}

/* An X window's rectangle in its root's pixels, from the X server on a
 * connection of the header's own: 1, or 0 when it cannot be read.
 * SDL_GetWindowPosition() is no source for a fullscreen window: SDL 3.4
 * gives the origin of SDL_GetDisplayForWindow()'s display, the answer
 * this is here to check. */
static int yscr__x_window_rect(const char* dstr, uint32_t win, int* x, int* y, int* w, int* h) {
    typedef yscr__xcb_cookie (*geo_fn)(void*, uint32_t);
    typedef yscr__xcb_cookie (*tr_fn)(void*, uint32_t, uint32_t, int16_t, int16_t);
    typedef uint8_t* (*reply_fn)(void*, yscr__xcb_cookie, void**);
    geo_fn geo = NULL;
    tr_fn tr = NULL;
    reply_fn geo_reply = NULL, tr_reply = NULL;
    void* xc;
    uint8_t *g, *t = NULL;
    uint32_t root = 0;
    int ok = 0;
    if (!win || !yscr__x_load()
        || !yscr__x_sym(yscr__x.xcb, "xcb_get_geometry", &geo) || !yscr__x_sym(yscr__x.xcb, "xcb_get_geometry_reply", &geo_reply)
        || !yscr__x_sym(yscr__x.xcb, "xcb_translate_coordinates", &tr)
        || !yscr__x_sym(yscr__x.xcb, "xcb_translate_coordinates_reply", &tr_reply))
        return 0;
    xc = yscr__x.connect(dstr, NULL);
    if (!xc || yscr__x.has_error(xc)) { if (xc) yscr__x.disconnect(xc); return 0; }
    /* xcb_get_geometry_reply_t: root at 8, width and height at 16 and 18;
     * xcb_translate_coordinates_reply_t: dst_x and dst_y at 12 and 14 */
    g = geo_reply(xc, geo(xc, win), NULL);
    if (g) {
        uint16_t gw, gh;
        memcpy(&root, g + 8, 4);
        memcpy(&gw, g + 16, 2);
        memcpy(&gh, g + 18, 2);
        *w = gw;
        *h = gh;
        free(g);
        t = root ? tr_reply(xc, tr(xc, win, root, 0, 0), NULL) : NULL;
    }
    if (t) {
        int16_t tx, ty;
        memcpy(&tx, t + 12, 2);
        memcpy(&ty, t + 14, 2);
        *x = tx;
        *y = ty;
        ok = 1;
        free(t);
    }
    yscr__x.disconnect(xc);
    return ok;
}

/* The X display string of SDL's connection for a window (what
 * XDisplayString gives), NULL when there is none: the header's own
 * connections go to the server and screen SDL opened, whatever $DISPLAY
 * says by now. */
static const char* yscr__glx_dstr(SDL_Window* w) {
    void* xd = SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
    return xd && yscr__x_load() ? yscr__x.DisplayString(xd) : NULL;
}

/* A window's center in its X root's pixels, from the X server: 1, or 0
 * when it cannot be read. */
static int yscr__glx_window_center(SDL_Window* w, int* cx, int* cy) {
    uint32_t xw = (uint32_t)SDL_GetNumberProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    int x = 0, y = 0, ww = 0, hh = 0;
    if (!yscr__x_window_rect(yscr__glx_dstr(w), xw, &x, &y, &ww, &hh)) return 0;
    *cx = x + ww / 2;
    *cy = y + hh / 2;
    return 1;
}

/* Of the displays on X screen def, the one holding the point cx,cy; the
 * one asked for first when several do (clones); 0 for none. Apart from X
 * and SDL, so the test gives it arrangements this desktop does not have. */
static SDL_DisplayID yscr__xo_pick(const yscr__xo* xo, const SDL_DisplayID* ids, int n, int def, SDL_DisplayID asked,
                                   int cx, int cy) {
    SDL_DisplayID got = 0;
    int i;
    for (i = 0; i < n; i++) {
        if (xo[i].screen != def || cx < xo[i].x || cy < xo[i].y || cx >= xo[i].x + xo[i].w || cy >= xo[i].y + xo[i].h)
            continue;
        if (ids[i] == asked) return asked;
        if (!got) got = ids[i];
    }
    return got;
}

/* The display a GLX_OML window is on: of the displays on the window's X
 * screen, the one holding the window's center, read from the X server.
 * SDL_GetDisplayForWindow() takes the first display in its list that
 * holds the window's position, and every X screen's root starts at 0,0:
 * from :0.1 with no primary output on screen 1, SDL lists screen 0's
 * output first and names it for a window on screen 1. With a mode set,
 * SDL names the mode's display, which says nothing of where the window
 * is. SDL's answer when the walk does not give SDL's list or the window's
 * rectangle cannot be read. xd gets the window's X screen as an
 * x_display, "" when the walk does not give SDL's list (the same rule as
 * yscr_get_displays()). */
static SDL_DisplayID yscr__glx_window_display(SDL_Window* w, SDL_DisplayID asked, char* xd, size_t xd_cap) {
    yscr__xo xo[YSCR__XO_MAX];
    SDL_DisplayID* ids;
    SDL_DisplayID got = 0;
    const char* pri = SDL_GetHint("SDL_VIDEO_DISPLAY_PRIORITY");
    const char* dstr = yscr__glx_dstr(w);
    int n = 0, nx, i, ok = 1, cx = 0, cy = 0, def = 0;
    if (xd_cap) xd[0] = 0;
    if (pri && pri[0]) return SDL_GetDisplayForWindow(w);
    nx = yscr__xo_list(dstr, xo, &def);
    ids = SDL_GetDisplays(&n);
    if (nx < 0 || !ids || nx != n) { SDL_free(ids); return SDL_GetDisplayForWindow(w); }
    for (i = 0; i < n && ok; i++) {
        SDL_Rect r;
        if (!SDL_GetDisplayBounds(ids[i], &r) || r.x != xo[i].x || r.y != xo[i].y || r.w != xo[i].w || r.h != xo[i].h) ok = 0;
    }
    if (ok) yscr__x_display_of(dstr, def, xd, xd_cap);
    if (ok && yscr__glx_window_center(w, &cx, &cy)) got = yscr__xo_pick(xo, ids, n, def, asked, cx, cy);
    SDL_free(ids);
    return got ? got : SDL_GetDisplayForWindow(w);
}

/* "host:N.k" for X screen k of dstr's server (NULL: $DISPLAY), into out
 * ("" with neither). */
static void yscr__x_display_of(const char* dstr, int screen, char* out, size_t cap) {
    const char* colon;
    if (!dstr) dstr = getenv("DISPLAY");
    colon = dstr ? strrchr(dstr, ':') : NULL;
    int len;
    if (!colon || screen < 0) { if (cap) out[0] = 0; return; }
    len = (int)(colon - dstr) + (int)strcspn(colon, ".");
    if (len > 80) len = 80;
    snprintf(out, cap, "%.*s.%d", len, dstr, screen);
}

/* The display GLX_OML opens on, before the window: a desc.display on
 * another X screen than $DISPLAY's is refused, because the window would
 * open on $DISPLAY's screen (and its mode switch act on the wrong output)
 * while SDL reports the display asked for. desc.display 0 is the first
 * display on $DISPLAY's screen, which is SDL's primary unless that
 * screen has no primary output set. When the screens cannot be told
 * apart (no RandR, SDL_VIDEO_DISPLAY_PRIORITY reorders the list, or the
 * walk does not give SDL's list) open() goes on as before v0.23.0. */
static bool yscr__glx_display(yscr_screen* s, uint32_t asked, SDL_DisplayID* id) {
    yscr__xo xo[YSCR__XO_MAX];
    SDL_DisplayID* ids;
    const char* pri = SDL_GetHint("SDL_VIDEO_DISPLAY_PRIORITY");
    const char* dstr = getenv("DISPLAY");
    char want[96];
    int n = 0, i, at = -1, def = 0, nx, first = -1, ok = 1;
    if (pri && pri[0]) return true;
    nx = yscr__xo_list(NULL, xo, &def);
    ids = SDL_GetDisplays(&n);
    if (nx < 0 || !ids || nx != n) { SDL_free(ids); return true; }
    for (i = 0; i < n; i++) {
        SDL_Rect r;
        if (!SDL_GetDisplayBounds(ids[i], &r) || r.x != xo[i].x || r.y != xo[i].y || r.w != xo[i].w || r.h != xo[i].h) ok = 0;
        if (ids[i] == *id) at = i;
        if (first < 0 && xo[i].screen == def) first = i;
    }
    if (!ok || at < 0) { SDL_free(ids); return true; }
    yscr__x_display_of(NULL, xo[at].screen, want, sizeof want);   /* the x_display that names screen k */
    if (xo[at].screen != def && !asked && first >= 0) {
        *id = ids[first];   /* 0: the primary of the screen the window goes to */
    } else if (xo[at].screen != def) {
        if (asked)
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: desc.display %u ('%s') is on X screen %d, and SDL 3 "
                            "puts the window on $DISPLAY's screen (%s, X screen %d): open it from a process with "
                            "desc.x_display \"%s\" (one X screen per process; MULTIPLE DISPLAYS)", (unsigned)asked,
                            SDL_GetDisplayName(*id) ? SDL_GetDisplayName(*id) : "?", xo[at].screen,
                            dstr ? dstr : "(unset)", def, want);
        else
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: X screen %d ($DISPLAY %s) has no display SDL "
                            "lists (an output that is off or disconnected; xrandr shows them), so the window would "
                            "open on no display SDL can switch or measure", def, dstr ? dstr : "(unset)");
        SDL_free(ids);
        return false;
    }
    SDL_free(ids);
    return true;
}

/* Ramps the header set (3 x n entries each), and the display to restore them on. */
#define YSCR__XG_MAX 4
#define YSCR__XG_N   4096
static struct {
    volatile int32_t used;
    uint32_t crtc, n;
    uint16_t saved[3][YSCR__XG_N];
} yscr__xg[YSCR__XG_MAX];
static char yscr__xg_dpy[128];
static int yscr__xg_atexit, yscr__xg_watch;

/* CRTC configurations, and their ramps, before the header switched a mode
 * (desc.mode): a RandR mode set also put the CRTC's ramp back to identity
 * (measured: a ramp set before the switch read identity after it), so the
 * ramps go back after the modes. */
#define YSCR__XM_MAX 4
static struct {
    volatile int32_t users;   /* screens that switched a mode */
    int32_t n;
    struct {
        uint32_t crtc, mode; int16_t x, y; uint16_t rot, n_out; uint32_t out[4];
        uint32_t n_ramp; uint16_t ramp[3][YSCR__XG_N];
    } c[YSCR__XM_MAX];
} yscr__xm;

/* The identity a RandR ramp of n entries has: xrandr --gamma 1:1:1 gives
 * exactly i * 65535 / (n - 1) (measured, both CRTCs of the rig). */
static int yscr__xg_is_identity(const uint16_t* r, const uint16_t* g, const uint16_t* b, uint32_t n) {
    uint32_t i;
    for (i = 0; i < n; i++) {
        uint32_t id = (uint32_t)((uint64_t)i * 65535u / (n - 1));
        if (r[i] != id || g[i] != id || b[i] != id) return 0;
    }
    return 1;
}

static void yscr__xg_set(void* xc, uint32_t crtc, uint32_t n, const uint16_t* r, const uint16_t* g, const uint16_t* b) {
    void* e = yscr__x.request_check(xc, yscr__xx.set_crtc_gamma_checked(xc, crtc, (uint16_t)n, r, g, b));
    free(e);
}

/* Each RandR mode the header switched, back as it was (a CRTC already
 * there, as SDL leaves it at close, is left alone), then each CRTC's ramp
 * as it was before. A mode set resets the ramp to identity a frame after
 * it returns (measured: a ramp set 10 ms after the set was gone 50 ms
 * later; one set 20 ms or more after stayed), so the ramps wait 150 ms
 * after a mode changed, are read back, and are set again if lost. */
static int yscr__xm_ramp_is(void* xc, int i) {
    uint8_t* g = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, yscr__xm.c[i].crtc), NULL);
    uint32_t n = yscr__xm.c[i].n_ramp;
    int same = 0;
    if (g) {
        same = !memcmp(yscr__xx.crtc_gamma_red(g), yscr__xm.c[i].ramp[0], n * 2u) &&
               !memcmp(yscr__xx.crtc_gamma_green(g), yscr__xm.c[i].ramp[1], n * 2u) &&
               !memcmp(yscr__xx.crtc_gamma_blue(g), yscr__xm.c[i].ramp[2], n * 2u);
        free(g);
    }
    return same;
}

/* set_elsewhere: a mode set the header did not make has just happened
 * (SDL's own at close), so its ramp reset is still to come. */
static void yscr__xm_restore(void* xc, int set_elsewhere) {
    int i, sn, changed = set_elsewhere, tries;
    if (yscr__xm.users <= 0 && yscr__xm.n == 0) return;
    for (sn = 0; sn < 8; sn++) {
        uint32_t root = yscr__xx_root(xc, sn), cts = 0;
        uint8_t* res;
        if (!root) break;
        res = yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL);
        if (!res) continue;
        memcpy(&cts, res + 12, 4);
        for (i = 0; i < yscr__xm.n; i++) {
            uint32_t* crtcs = yscr__xx.res_current_crtcs(res);
            int k, nc = yscr__xx.res_current_crtcs_length(res), here = 0;
            for (k = 0; k < nc; k++) if (crtcs[k] == yscr__xm.c[i].crtc) here = 1;
            if (!here) continue;
            {
                uint8_t* ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, yscr__xm.c[i].crtc, cts), NULL);
                uint32_t mode = 0;
                if (ci) { memcpy(&mode, ci + 20, 4); free(ci); }
                if (mode != yscr__xm.c[i].mode) {
                    uint8_t* r = yscr__xx.set_crtc_config_reply(xc, yscr__xx.set_crtc_config(xc, yscr__xm.c[i].crtc, 0, cts,
                        yscr__xm.c[i].x, yscr__xm.c[i].y, yscr__xm.c[i].mode, yscr__xm.c[i].rot, yscr__xm.c[i].n_out,
                        yscr__xm.c[i].out), NULL);
                    free(r);
                    changed = 1;
                }
            }
        }
        free(res);
    }
    if (changed) YSCR__SLEEP_UNTIL(yscr__now() + YRT_MS(150), 0);
    /* a ramp reads back right at once and is reset later, so each check
     * comes 60 ms after the sets */
    for (tries = 0; tries < 3; tries++) {
        int set = 0;
        for (i = 0; i < yscr__xm.n; i++)
            if (yscr__xm.c[i].n_ramp && !yscr__xm_ramp_is(xc, i)) {
                yscr__xg_set(xc, yscr__xm.c[i].crtc, yscr__xm.c[i].n_ramp, yscr__xm.c[i].ramp[0], yscr__xm.c[i].ramp[1],
                             yscr__xm.c[i].ramp[2]);
                set = 1;
            }
        if (!set) break;
        YSCR__SLEEP_UNTIL(yscr__now() + YRT_MS(60), 0);
    }
}

/* close(), exit(), SDL's quit event and the panic watchdog can each get
 * here: the exchange lets one of them restore an entry. A connection of
 * its own, so a hung frame thread holding SDL's or Mesa's lock cannot stop
 * it. xc NULL: connect here. */
static void yscr__xg_restore(void* xc, int k) {
    int own = 0;
    if (k < 0 || k >= YSCR__XG_MAX) return;
    if (!yscr__a_cas(&yscr__xg[k].used, 1, 0)) return;
    if (!xc) { xc = yscr__x.connect(yscr__xg_dpy, NULL); own = 1; }
    if (xc && !yscr__x.has_error(xc))
        yscr__xg_set(xc, yscr__xg[k].crtc, yscr__xg[k].n, yscr__xg[k].saved[0], yscr__xg[k].saved[1], yscr__xg[k].saved[2]);
    if (own && xc) yscr__x.disconnect(xc);
}

static void yscr__x11_restore_all(void* xc) {
    int k, own = 0;
    int any = yscr__xm.n > 0;
    for (k = 0; k < YSCR__XG_MAX; k++) any |= yscr__xg[k].used;
    if (!any || !yscr__xx.ok) return;
    if (!xc) { xc = yscr__x.connect(yscr__xg_dpy, NULL); own = 1; }
    if (!xc || yscr__x.has_error(xc)) { if (own && xc) yscr__x.disconnect(xc); return; }
    for (k = 0; k < YSCR__XG_MAX; k++) yscr__xg_restore(xc, k);
    yscr__xm_restore(xc, 0);
    if (own) yscr__x.disconnect(xc);
}

static void yscr__x11_atexit(void) { yscr__x11_restore_all(NULL); }

static bool SDLCALL yscr__xg_quit_watch(void* ud, SDL_Event* e) {
    int k;
    (void)ud;
    if (e && e->type == SDL_EVENT_QUIT)
        for (k = 0; k < YSCR__XG_MAX; k++) yscr__xg_restore(NULL, k);
    return true;
}

/* Every active CRTC of every X screen, before SDL switches a mode: which
 * CRTC SDL's display is cannot be told from SDL with Zaphod screens (both
 * at 0,0), and a restore leaves a CRTC alone that is already as it was. */
static void yscr__xm_take(yscr_screen* s, const char* dpy_name) {
    void* xc;
    int sn;
    if (!yscr__xx_load()) return;
    if (yscr__xm.users++ > 0) { s->x11_mode_taken = 1; return; }
    yscr__copy(yscr__xg_dpy, sizeof yscr__xg_dpy, dpy_name ? dpy_name : "");
    xc = yscr__x.connect(yscr__xg_dpy, NULL);
    yscr__xm.n = 0;
    if (xc && !yscr__x.has_error(xc)) {
        for (sn = 0; sn < 8; sn++) {
            uint32_t root = yscr__xx_root(xc, sn), cts = 0;
            uint8_t* res;
            int k, nc;
            uint32_t* crtcs;
            if (!root) break;
            res = yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL);
            if (!res) continue;
            memcpy(&cts, res + 12, 4);
            crtcs = yscr__xx.res_current_crtcs(res);
            nc = yscr__xx.res_current_crtcs_length(res);
            for (k = 0; k < nc && yscr__xm.n < YSCR__XM_MAX; k++) {
                uint8_t* ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, crtcs[k], cts), NULL);
                uint32_t mode = 0;
                if (ci) {
                    memcpy(&mode, ci + 20, 4);
                    if (mode) {
                        int no = yscr__xx.crtc_info_outputs_length(ci), j;
                        uint32_t* out = yscr__xx.crtc_info_outputs(ci);
                        yscr__xm.c[yscr__xm.n].crtc = crtcs[k];
                        yscr__xm.c[yscr__xm.n].mode = mode;
                        memcpy(&yscr__xm.c[yscr__xm.n].x, ci + 12, 2);
                        memcpy(&yscr__xm.c[yscr__xm.n].y, ci + 14, 2);
                        memcpy(&yscr__xm.c[yscr__xm.n].rot, ci + 24, 2);
                        if (no > 4) no = 4;
                        for (j = 0; j < no; j++) yscr__xm.c[yscr__xm.n].out[j] = out[j];
                        yscr__xm.c[yscr__xm.n].n_out = (uint16_t)no;
                        yscr__xm.c[yscr__xm.n].n_ramp = 0;
                        {
                            uint8_t* gr = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, crtcs[k]), NULL);
                            uint16_t gn = 0;
                            if (gr) memcpy(&gn, gr + 8, 2);
                            if (gr && gn >= 2 && gn <= YSCR__XG_N) {
                                memcpy(yscr__xm.c[yscr__xm.n].ramp[0], yscr__xx.crtc_gamma_red(gr), gn * 2u);
                                memcpy(yscr__xm.c[yscr__xm.n].ramp[1], yscr__xx.crtc_gamma_green(gr), gn * 2u);
                                memcpy(yscr__xm.c[yscr__xm.n].ramp[2], yscr__xx.crtc_gamma_blue(gr), gn * 2u);
                                yscr__xm.c[yscr__xm.n].n_ramp = gn;
                            }
                            free(gr);
                        }
                        yscr__xm.n++;
                    }
                    free(ci);
                }
            }
            free(res);
        }
        yscr__x.disconnect(xc);
    }
    if (!yscr__xg_atexit) { yscr__xg_atexit = 1; atexit(yscr__x11_atexit); }
    s->x11_mode_taken = 1;
}

/* After SDL_DestroyWindow, which puts the desktop mode back itself, and so
 * resets the ramp a frame later: make sure of the mode, put the ramps back
 * after that reset, then forget the snapshot when no screen holds one. */
static void yscr__xm_release(yscr_screen* s) {
    if (!s->x11_mode_taken) return;
    s->x11_mode_taken = 0;
    if (--yscr__xm.users > 0) return;
    {
        void* xc = yscr__x.connect(yscr__xg_dpy, NULL);
        if (xc && !yscr__x.has_error(xc)) yscr__xm_restore(xc, 1);
        if (xc) yscr__x.disconnect(xc);
    }
    yscr__xm.n = 0;
}

/* The fullscreen window's CRTC ramp, as on Windows (OS GAMMA): identity
 * kept, else set to identity and read back, unless desc.keep_os_gamma. */
static void yscr__x11_display_state(yscr_screen* s, const yscr_desc* desc) {
    const yscr__glx* g = (const yscr__glx*)(const void*)s->backend_mem;
    void* xc;
    uint32_t root, cts = 0, best = 0, out0 = 0;
    long best_area = 0;
    int wx = 0, wy = 0, ww = 0, wh = 0;
    const char* gamma = "kept";
    char name[40] = "unknown";
    s->code_risk = 0;
    if (!yscr__xx_load()) {
        s->code_risk |= YSCR_CODE_RISK_STATE_UNKNOWN | YSCR_CODE_RISK_GAMMA;
        snprintf(s->os_color, sizeof s->os_color, "os_gamma=unreadable(%s)", yscr__xx.why);
        return;
    }
    if (!yscr__xg_dpy[0]) yscr__copy(yscr__xg_dpy, sizeof yscr__xg_dpy, yscr__x.DisplayString(g->dpy));
    xc = yscr__x.connect(yscr__xg_dpy, NULL);
    if (!xc || yscr__x.has_error(xc)) {
        if (xc) yscr__x.disconnect(xc);
        s->code_risk |= YSCR_CODE_RISK_STATE_UNKNOWN | YSCR_CODE_RISK_GAMMA;
        yscr__copy(s->os_color, sizeof s->os_color, "os_gamma=unreadable(no connection)");
        return;
    }
    SDL_GetWindowPosition(s->window, &wx, &wy);
    SDL_GetWindowSizeInPixels(s->window, &ww, &wh);
    root = yscr__xx_root(xc, g->screen);
    {   /* the CRTC that holds most of the window */
        uint8_t* res = root ? yscr__xx.res_current_reply(xc, yscr__xx.res_current(xc, root), NULL) : NULL;
        if (res) {
            uint32_t* crtcs = yscr__xx.res_current_crtcs(res);
            int k, nc = yscr__xx.res_current_crtcs_length(res);
            memcpy(&cts, res + 12, 4);
            for (k = 0; k < nc; k++) {
                uint8_t* ci = yscr__xx.crtc_info_reply(xc, yscr__xx.crtc_info(xc, crtcs[k], cts), NULL);
                int16_t x, y;
                uint16_t w, h;
                uint32_t mode;
                if (!ci) continue;
                memcpy(&x, ci + 12, 2); memcpy(&y, ci + 14, 2); memcpy(&w, ci + 16, 2); memcpy(&h, ci + 18, 2);
                memcpy(&mode, ci + 20, 4);
                if (mode) {
                    long ix = (long)(wx + ww < x + w ? wx + ww : x + w) - (wx > x ? wx : x);
                    long iy = (long)(wy + wh < y + h ? wy + wh : y + h) - (wy > y ? wy : y);
                    if (ix > 0 && iy > 0 && ix * iy > best_area) {
                        best_area = ix * iy;
                        best = crtcs[k];
                        out0 = yscr__xx.crtc_info_outputs_length(ci) > 0 ? yscr__xx.crtc_info_outputs(ci)[0] : 0;
                    }
                }
                free(ci);
            }
            free(res);
        }
    }
    if (out0) {
        uint8_t* oi = yscr__xx.output_info_reply(xc, yscr__xx.output_info(xc, out0, cts), NULL);
        if (oi) {
            int n = yscr__xx.output_info_name_length(oi);
            if (n > (int)sizeof name - 1) n = (int)sizeof name - 1;
            if (n > 0) { memcpy(name, yscr__xx.output_info_name(oi), (size_t)n); name[n] = '\0'; }
            free(oi);
        }
    }
    if (!best) {
        gamma = "unreadable";
        s->code_risk |= YSCR_CODE_RISK_STATE_UNKNOWN | YSCR_CODE_RISK_GAMMA;
    } else {
        uint8_t* gr = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, best), NULL);
        uint16_t n = 0;
        if (gr) memcpy(&n, gr + 8, 2);
        if (!gr || n < 2 || n > YSCR__XG_N) {
            gamma = desc->windowed || desc->keep_os_gamma ? "unreadable(kept)" : "unreadable";
            s->code_risk |= YSCR_CODE_RISK_GAMMA;
        } else {
            const uint16_t *r = yscr__xx.crtc_gamma_red(gr), *gg = yscr__xx.crtc_gamma_green(gr), *b = yscr__xx.crtc_gamma_blue(gr);
            int ident = yscr__xg_is_identity(r, gg, b, n);
            if (desc->windowed || desc->keep_os_gamma) {
                /* a window shares the display; not ours to change */
                gamma = ident ? "identity(kept)" : "not-identity(kept)";
                if (!ident) s->code_risk |= YSCR_CODE_RISK_GAMMA;
            } else if (ident) {
                gamma = "identity";
            } else {
                int k;
                gamma = "refused";
                for (k = 0; k < YSCR__XG_MAX && yscr__xg[k].used; k++) { }
                if (k < YSCR__XG_MAX) {
                    static uint16_t id[YSCR__XG_N];
                    uint32_t i;
                    /* registered before the set, so an exit at any point
                     * puts the user's ramp back */
                    memcpy(yscr__xg[k].saved[0], r, sizeof(uint16_t) * n);
                    memcpy(yscr__xg[k].saved[1], gg, sizeof(uint16_t) * n);
                    memcpy(yscr__xg[k].saved[2], b, sizeof(uint16_t) * n);
                    yscr__xg[k].crtc = best;
                    yscr__xg[k].n = n;
                    yscr__a_store(&yscr__xg[k].used, 1);
                    if (!yscr__xg_atexit) { yscr__xg_atexit = 1; atexit(yscr__x11_atexit); }
                    if (!yscr__xg_watch) yscr__xg_watch = SDL_AddEventWatch(yscr__xg_quit_watch, NULL) ? 1 : 0;
                    for (i = 0; i < n; i++) id[i] = (uint16_t)((uint64_t)i * 65535u / (n - 1u));
                    yscr__xg_set(xc, best, n, id, id, id);
                    {
                        uint8_t* back = yscr__xx.crtc_gamma_reply(xc, yscr__xx.crtc_gamma(xc, best), NULL);
                        if (back && yscr__xg_is_identity(yscr__xx.crtc_gamma_red(back), yscr__xx.crtc_gamma_green(back),
                                                          yscr__xx.crtc_gamma_blue(back), n)) {
                            s->gamma_owned = k + 1;
                            gamma = "set";
                        } else {
                            yscr__xg_restore(xc, k);
                        }
                        free(back);
                    }
                }
                if (strcmp(gamma, "set") != 0) s->code_risk |= YSCR_CODE_RISK_GAMMA;
            }
        }
        free(gr);
    }
    yscr__x.disconnect(xc);
    snprintf(s->os_color, sizeof s->os_color, "display=%s os_gamma=%s", name, gamma);
}

static void yscr__x11_gamma_release(yscr_screen* s) {
    int k, any = 0;
    if (s->gamma_owned) yscr__xg_restore(NULL, s->gamma_owned - 1);
    s->gamma_owned = 0;
    for (k = 0; k < YSCR__XG_MAX; k++) any |= yscr__xg[k].used;
    if (!any && yscr__xg_watch) { SDL_RemoveEventWatch(yscr__xg_quit_watch, NULL); yscr__xg_watch = 0; }
}

#if !defined(YRT_NO_THREADS)
/* The panic watchdog on X11 (PANIC): a thread with its own connection that
 * selects XInput2's raw key events on every root window. Raw events come
 * whatever window has the focus and are not taken from it, so SDL still
 * sees the same keys, and they come while the frame thread hangs. They
 * carry no modifier state, so the thread keeps its own. */
#define YSCR__XI_RAW_KEY_PRESS   13
#define YSCR__XI_RAW_KEY_RELEASE 14
static struct {
    pthread_t th;
    int  running;
    int  pipe_fd[2];
    int  armed;
    volatile int32_t panicking;
    void* xc;
    uint8_t xi_op;
    uint8_t key[256];        /* 1: the abort key; 2..5: shift, ctrl, alt, gui */
    uint8_t down[256];
    int32_t key_down;
    pthread_mutex_t mu;
    uint32_t win[YSCR__SLOTS];  /* the armed screens' X windows */
    yscr_panic_fn fn;
    void* ctx;
    volatile int32_t words_done;
    volatile int64_t t_panic;
} yscr__xwd = { 0, 0, { -1, -1 }, 0, 0, NULL, 0, { 0 }, { 0 }, 0, PTHREAD_MUTEX_INITIALIZER, { 0 }, NULL, NULL, 0, 0 };

/* The X keysym of the abort key (yscr__vk_known: Esc, F1 to F12, a letter,
 * a digit), and the modifiers' keysyms. */
static uint32_t yscr__xks_of(uint32_t key) {
    if (key == YSCR_KEY_ESCAPE) return 0xff1bu;
    if (key >= 0x4000003Au && key <= 0x40000045u) return 0xffbeu + (key - 0x4000003Au);
    if ((key >= 'a' && key <= 'z') || (key >= '0' && key <= '9')) return key;
    return 0;
}

static void yscr__xwd_keymap(void* xc) {
    const uint8_t* setup = yscr__xx.get_setup(xc);
    uint8_t lo = setup[34], hi = setup[35];
    uint8_t* r = yscr__xx.get_keyboard_mapping_reply(xc, yscr__xx.get_keyboard_mapping(xc, lo, (uint8_t)(hi - lo + 1)), NULL);
    uint32_t want = yscr__xks_of(yscr__ab.key);
    memset(yscr__xwd.key, 0, sizeof yscr__xwd.key);
    if (r) {
        int per = r[1], n = yscr__xx.get_keyboard_mapping_keysyms_length(r), i;
        const uint32_t* ks = yscr__xx.get_keyboard_mapping_keysyms(r);
        for (i = 0; per > 0 && i < n; i++) {
            uint32_t k = ks[i];
            int code = lo + i / per;
            if (code > 255) break;
            if (want && (k == want || (want >= 'a' && want <= 'z' && k == want - 32u))) yscr__xwd.key[code] = 1;
            else if (k == 0xffe1u || k == 0xffe2u) yscr__xwd.key[code] = 2;               /* Shift */
            else if (k == 0xffe3u || k == 0xffe4u) yscr__xwd.key[code] = 3;               /* Control */
            else if (k == 0xffe9u || k == 0xffeau || k == 0xffe7u || k == 0xffe8u) yscr__xwd.key[code] = 4;   /* Alt, Meta */
            else if (k == 0xffebu || k == 0xffecu) yscr__xwd.key[code] = 5;               /* Super */
        }
        free(r);
    }
}

/* Is the window with the input focus one of the armed screens'? */
static int yscr__xwd_ours(void* xc) {
    uint8_t* r = yscr__xx.get_input_focus_reply(xc, yscr__xx.get_input_focus(xc), NULL);
    uint32_t f = 0;
    int i, ours = 0;
    if (r) { memcpy(&f, r + 8, 4); free(r); }
    pthread_mutex_lock(&yscr__xwd.mu);
    for (i = 0; i < YSCR__SLOTS; i++) if (f && yscr__xwd.win[i] == f) ours = 1;
    pthread_mutex_unlock(&yscr__xwd.mu);
    return ours;
}

static void* yscr__xwd_last_words(void* arg) {
    (void)arg;
    if (yscr__xwd.fn) yscr__xwd.fn(yscr__xwd.ctx);
    yscr__a_store(&yscr__xwd.words_done, 1);
    return NULL;
}

/* The frame loop looks hung: ring records, the ramps and modes back, the
 * caller's last words for at most 1 s, then _exit(): exit() runs atexit
 * handlers, which can wait on locks the hung thread holds. */
static void yscr__xwd_panic(void) {
    int i;
    int64_t now = yscr__now(), end;
    if (!yscr__a_cas(&yscr__xwd.panicking, 0, 1)) return;
    yscr__xwd.t_panic = now;
    for (i = 0; i < YSCR__SLOTS; i++) {
        yscr_screen* s = yscr__slot[i].s;
        if (s && s->panic_armed == 1 && s->ring) {
            yrt_event ev;
            memset(&ev, 0, sizeof ev);
            ev.source = (uint16_t)YRT_SRC_SCREEN;
            ev.kind = (uint16_t)YSCR_EV_PANIC;
            ev.t_ns = (uint64_t)now;
            ev.aux = s->display_index;
            ev.u.u32[0] = (uint32_t)yscr__ab.presses;
            ev.u.i64[1] = yscr__a_load64(&yscr__ab.ack);
            yrt_ring_push(s->ring, &ev);
        }
    }
    yscr__x11_restore_all(yscr__xwd.xc);
    if (yscr__xwd.fn) {
        pthread_t t;
        if (pthread_create(&t, NULL, yscr__xwd_last_words, NULL) == 0) {
            pthread_detach(t);
            end = yscr__now() + YRT_S(1);
            while (!yscr__a_load(&yscr__xwd.words_done) && yscr__now() < end) YSCR__SLEEP_UNTIL(yscr__now() + YRT_MS(1), 0);
        }
    }
    _exit(YSCR_PANIC_EXIT_CODE);
}

static void yscr__xwd_take(const uint8_t* ev) {
    uint16_t type;
    uint32_t code;
    int down;
    memcpy(&type, ev + 8, 2);
    if (type != YSCR__XI_RAW_KEY_PRESS && type != YSCR__XI_RAW_KEY_RELEASE) return;
    memcpy(&code, ev + 16, 4);   /* detail; the server time is at 12 */
    if (code > 255 || !yscr__xwd.key[code]) return;
    down = type == YSCR__XI_RAW_KEY_PRESS;
    yscr__xwd.down[code] = (uint8_t)down;
    if (yscr__xwd.key[code] == 1 && yscr__abort_edge(&yscr__xwd.key_down, down) && yscr__xwd_ours(yscr__xwd.xc)) {
        uint32_t m = 0;
        int c;
        for (c = 0; c < 256; c++) {
            if (!yscr__xwd.down[c]) continue;
            if (yscr__xwd.key[c] == 2) m |= YSCR_MOD_SHIFT;
            if (yscr__xwd.key[c] == 3) m |= YSCR_MOD_CTRL;
            if (yscr__xwd.key[c] == 4) m |= YSCR_MOD_ALT;
            if (yscr__xwd.key[c] == 5) m |= YSCR_MOD_GUI;
        }
        if (yscr__abort_key(yscr__ab.key, m, yscr__now(), YSCR__AB_HOOK)) yscr__xwd_panic();
    }
}

static void* yscr__xwd_main(void* arg) {
    (void)arg;
    for (;;) {
        struct pollfd pf[2];
        void* ev;
        pf[0].fd = yscr__x.get_fd(yscr__xwd.xc); pf[0].events = POLLIN; pf[0].revents = 0;
        pf[1].fd = yscr__xwd.pipe_fd[0];       pf[1].events = POLLIN; pf[1].revents = 0;
        if (poll(pf, 2, -1) < 0) continue;
        if (pf[1].revents) break;
        while ((ev = yscr__xx.poll_event(yscr__xwd.xc)) != NULL) {
            const uint8_t* e = (const uint8_t*)ev;
            if ((e[0] & 0x7f) == 35 && e[1] == yscr__xwd.xi_op) yscr__xwd_take(e);
            free(ev);
        }
        if (yscr__x.has_error(yscr__xwd.xc)) break;
    }
    return NULL;
}

/* The first armed screen starts the watchdog, with its desc's numbers. */
static const char* yscr__xwd_arm(yscr_screen* s, const yscr_desc* d) {
    const yscr__glx* g = (const yscr__glx*)(const void*)s->backend_mem;
    int i;
    if (yscr__xwd.armed == 0) {
        const uint8_t* ext;
        uint8_t* v;
        int sn;
        if (!yscr__xx_load()) return yscr__xx.why[0] ? "desc.panic: libxcb-randr or libxcb-xinput is missing" : "desc.panic: X11 libraries";
        if (!yscr__xg_dpy[0]) yscr__copy(yscr__xg_dpy, sizeof yscr__xg_dpy, yscr__x.DisplayString(g->dpy));
        yscr__xwd.xc = yscr__x.connect(yscr__xg_dpy, NULL);
        if (!yscr__xwd.xc || yscr__x.has_error(yscr__xwd.xc)) return "desc.panic: no X connection for the watchdog";
        ext = yscr__x.get_extension_data(yscr__xwd.xc, yscr__xx.input_id);
        v = ext && ext[8] ? yscr__xx.xi_query_version_reply(yscr__xwd.xc, yscr__xx.xi_query_version(yscr__xwd.xc, 2, 0), NULL) : NULL;
        if (!v) {
            yscr__x.disconnect(yscr__xwd.xc);
            yscr__xwd.xc = NULL;
            return "desc.panic: the X server has no XInput 2";
        }
        free(v);
        yscr__xwd.xi_op = ext[9];
        {   /* raw events are not per screen: one root gets each key once
             * (on every root, each came once per screen) */
            uint32_t root = yscr__xx_root(yscr__xwd.xc, 0);
            struct { uint16_t dev, len; uint32_t mask; } m;
            m.dev = 1;   /* XIAllMasterDevices: each key once */
            m.len = 1;
            m.mask = (1u << YSCR__XI_RAW_KEY_PRESS) | (1u << YSCR__XI_RAW_KEY_RELEASE);
            if (root) free(yscr__x.request_check(yscr__xwd.xc, yscr__xx.xi_select_events_checked(yscr__xwd.xc, root, 1, &m)));
            (void)sn;
        }
        yscr__xwd_keymap(yscr__xwd.xc);
        memset(yscr__xwd.down, 0, sizeof yscr__xwd.down);
        yscr__xwd.key_down = 0;
        yscr__xwd.fn = d->panic_fn;
        yscr__xwd.ctx = d->panic_ctx;
        yscr__xwd.panicking = 0;
        yscr__xwd.words_done = 0;
        if (pipe(yscr__xwd.pipe_fd) != 0) {
            yscr__x.disconnect(yscr__xwd.xc);
            yscr__xwd.xc = NULL;
            return "desc.panic: pipe";
        }
        /* inherits the frame thread's policy on purpose: it sleeps in
         * poll(), and a FIFO frame thread must not hold up its wake */
        if (pthread_create(&yscr__xwd.th, NULL, yscr__xwd_main, NULL) != 0) {
            close(yscr__xwd.pipe_fd[0]); close(yscr__xwd.pipe_fd[1]);
            yscr__x.disconnect(yscr__xwd.xc);
            yscr__xwd.xc = NULL;
            return "desc.panic: the watchdog thread did not start";
        }
        yscr__xwd.running = 1;
        yscr__panic_config(d->panic_presses ? d->panic_presses : 3, d->panic_window_ns ? d->panic_window_ns : YRT_S(2),
                             d->panic_grace_ns ? d->panic_grace_ns : YRT_S(10));
    }
    pthread_mutex_lock(&yscr__xwd.mu);
    for (i = 0; i < YSCR__SLOTS && yscr__xwd.win[i]; i++) { }
    if (i < YSCR__SLOTS) yscr__xwd.win[i] = g->win;
    pthread_mutex_unlock(&yscr__xwd.mu);
    yscr__xwd.armed++;
    s->panic_armed = 1;
    return NULL;
}

static void yscr__xwd_disarm(yscr_screen* s) {
    const yscr__glx* g = (const yscr__glx*)(const void*)s->backend_mem;
    int i;
    char b = 0;
    if (s->panic_armed != 1) return;
    s->panic_armed = 0;
    pthread_mutex_lock(&yscr__xwd.mu);
    for (i = 0; i < YSCR__SLOTS; i++) if (yscr__xwd.win[i] == g->win) { yscr__xwd.win[i] = 0; break; }
    pthread_mutex_unlock(&yscr__xwd.mu);
    if (--yscr__xwd.armed > 0) return;
    yscr__panic_config(0, 0, 0);
    if (yscr__xwd.running) {
        if (write(yscr__xwd.pipe_fd[1], &b, 1) != 1) { }
        pthread_join(yscr__xwd.th, NULL);
        yscr__xwd.running = 0;
    }
    close(yscr__xwd.pipe_fd[0]); close(yscr__xwd.pipe_fd[1]);
    yscr__xwd.pipe_fd[0] = yscr__xwd.pipe_fd[1] = -1;
    if (yscr__xwd.xc) { yscr__x.disconnect(yscr__xwd.xc); yscr__xwd.xc = NULL; }
}
#else
static const char* yscr__xwd_arm(yscr_screen* s, const yscr_desc* d) {
    (void)s; (void)d;
    return "desc.panic needs threads (built with YRT_NO_THREADS)";
}
static void yscr__xwd_disarm(yscr_screen* s) { (void)s; }
#endif

/* --- the raw mouse reader on Linux (desc.raw_mice; INPUT, "Raw mice") -----
 * evdev, as the kernel key times are: every mouse node the user can read
 * (tools/linux/70-ysp-input.rules), each report stamped with the kernel's
 * time of its SYN_REPORT, so the reader's own scheduling is in no stamp.
 * One thread per process, started SCHED_OTHER: its priority moves when a
 * report reaches the bridge, not its time. evdev hands over every mouse's
 * input whichever window has the focus; begin() passes on whether one of
 * this process's windows has the keyboard focus, and the reader drops
 * reports while none has, as Windows' registration without
 * RIDEV_INPUTSINK does. A report's device is SDL's mouse id on X11, the
 * XInput 2 device id, found by the device's "Device Node" property; a node
 * X does not list gets an id SDL cannot have, which the bridge flags
 * YSCR_MOUSE_UNLISTED. */
#if !defined(YRT_NO_THREADS)
#define YSCR__LM_MAX      16
#define YSCR__LM_UNLISTED 0x45560000u   /* "EV" and the node's number */
static struct {
    volatile int32_t users, focused;
    /* the describe line's counts, read on the frame's thread: reports
     * sent, dropped without the focus, the kernel's buffer overflows, the
     * nodes open (n is the reader's own) */
    volatile int32_t reports, unfocused, syn_dropped, nodes;
    pthread_t th;
    int      stop[2], ino, n;
    int      fd[YSCR__LM_MAX];
    dev_t    dev[YSCR__LM_MAX];
    uint32_t id[YSCR__LM_MAX];
    yscr_mouse_event acc[YSCR__LM_MAX];
    uint8_t  dirty[YSCR__LM_MAX], dropped[YSCR__LM_MAX];
    void*    xc;                   /* the reader's own X connection         */
    uint32_t node_atom;            /* "Device Node"                         */
} yscr__lm;

/* SDL's mouse id of the node at path: the XInput 2 device whose "Device
 * Node" is path, asked of device ids 2 to 127 at once. */
static uint32_t yscr__lm_xid(const char* path, dev_t rdev) {
    yscr__xcb_cookie ck[126];
    uint32_t found = 0;
    int i;
    if (yscr__lm.xc && yscr__lm.node_atom) {
        /* AnyPropertyType (0); 64 four-byte units hold any node path */
        for (i = 0; i < 126; i++)
            ck[i] = yscr__xx.xi_get_property(yscr__lm.xc, (uint16_t)(i + 2), 0, yscr__lm.node_atom, 0, 0, 64);
        for (i = 0; i < 126; i++) {
            void* err = NULL;
            uint8_t* r = yscr__xx.xi_get_property_reply(yscr__lm.xc, ck[i], &err);
            uint32_t items;
            free(err);   /* a device id with no device */
            if (!r) continue;
            /* xcb_input_xi_get_property_reply_t: num_items at 16, format
             * at 20, the items at 32 (tests/compile/screen_glx.cpp) */
            memcpy(&items, r + 16, 4);
            if (!found && r[20] == 8 && items > 0 && items < 200 && strlen(path) == items &&
                memcmp(r + 32, path, items) == 0)
                found = (uint32_t)(i + 2);
            free(r);
        }
    }
    return found ? found : (YSCR__LM_UNLISTED | (uint32_t)(rdev & 0xffff));
}

/* A mouse: relative X and Y and a left button. Tablets and touchpads (EV_ABS)
 * are not read. */
static void yscr__lm_add(const char* path) {
    unsigned long evb = 0, rel = 0, keys[(BTN_LEFT / (8 * sizeof(unsigned long))) + 1];
    struct stat st;
    int fd, i, clk = CLOCK_MONOTONIC;   /* the ysp_rt clock */
    if (yscr__lm.n == YSCR__LM_MAX) return;
    fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    if (fstat(fd, &st) != 0) { close(fd); return; }
    for (i = 0; i < yscr__lm.n; i++)
        if (yscr__lm.dev[i] == st.st_rdev) { close(fd); return; }
    memset(keys, 0, sizeof keys);
    if (ioctl(fd, EVIOCGBIT(0, sizeof evb), &evb) < 0 || !(evb & (1ul << EV_REL)) || !(evb & (1ul << EV_KEY)) ||
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), &rel) < 0 ||
        (rel & ((1ul << REL_X) | (1ul << REL_Y))) != ((1ul << REL_X) | (1ul << REL_Y)) ||
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 ||
        !(keys[BTN_LEFT / (8 * sizeof(unsigned long))] & (1ul << (BTN_LEFT % (8 * sizeof(unsigned long))))) ||
        ioctl(fd, EVIOCSCLOCKID, &clk) < 0) {
        close(fd);
        return;
    }
    i = yscr__lm.n++;
    yscr__a_store(&yscr__lm.nodes, yscr__lm.n);
    yscr__lm.fd[i] = fd;
    yscr__lm.dev[i] = st.st_rdev;
    yscr__lm.id[i] = yscr__lm_xid(path, st.st_rdev);
    memset(&yscr__lm.acc[i], 0, sizeof yscr__lm.acc[i]);
    yscr__lm.dirty[i] = yscr__lm.dropped[i] = 0;
}

static void yscr__lm_scan(void) {
    DIR* d = opendir("/dev/input");
    struct dirent* de;
    char path[64];
    if (!d) return;
    while ((de = readdir(d)) != NULL)
        if (strncmp(de->d_name, "event", 5) == 0) {
            snprintf(path, sizeof path, "/dev/input/%.40s", de->d_name);
            yscr__lm_add(path);
        }
    closedir(d);
}

/* inotify: nodes made since, and nodes whose ACL came after them */
static void yscr__lm_hotplug(void) {
    union { struct inotify_event e; char c[1024]; } u;
    ssize_t r;
    while ((r = read(yscr__lm.ino, &u, sizeof u)) > 0) {
        const char* p = u.c;
        while (p < u.c + r) {
            const struct inotify_event* e = (const struct inotify_event*)(const void*)p;
            if (e->len && strncmp(e->name, "event", 5) == 0) {
                char path[64];
                snprintf(path, sizeof path, "/dev/input/%.40s", e->name);
                yscr__lm_add(path);
            }
            p += sizeof *e + e->len;
        }
    }
}

static uint8_t yscr__lm_button(uint16_t code) {
    switch (code) {
    case BTN_LEFT:   return YSCR_MOUSE_LEFT;
    case BTN_RIGHT:  return YSCR_MOUSE_RIGHT;
    case BTN_MIDDLE: return YSCR_MOUSE_MIDDLE;
    case BTN_SIDE:   return YSCR_MOUSE_X1;
    case BTN_EXTRA:  return YSCR_MOUSE_X2;
    default:         return 0;
    }
}

/* Device i's waiting events. Returns 0 when the device is gone. */
static int yscr__lm_read(int i) {
    struct input_event b[64];
    ssize_t r;
    int j;
    yscr_mouse_event* a = &yscr__lm.acc[i];
    while ((r = read(yscr__lm.fd[i], b, sizeof b)) > 0)
        for (j = 0; j < (int)(r / (ssize_t)sizeof b[0]); j++) {
            const struct input_event* e = &b[j];
            if (e->type == EV_REL) {
                if (e->code == REL_X) a->dx += e->value;
                else if (e->code == REL_Y) a->dy += e->value;
                else if (e->code == REL_WHEEL) a->wheel = (int16_t)(a->wheel + e->value * 120);
                else if (e->code == REL_HWHEEL) a->hwheel = (int16_t)(a->hwheel + e->value * 120);
                else continue;   /* the _HI_RES wheels repeat REL_WHEEL's notches */
                yscr__lm.dirty[i] = 1;
            } else if (e->type == EV_KEY) {
                uint8_t bit = yscr__lm_button(e->code);
                if (!bit || e->value == 2) continue;
                if (e->value) a->down |= bit; else a->up |= bit;
                yscr__lm.dirty[i] = 1;
            } else if (e->type == EV_SYN && e->code == SYN_DROPPED) {
                /* the kernel's buffer overflowed: drop up to the next report */
                yscr__lm.dropped[i] = 1;
                yscr__a_inc(&yscr__lm.syn_dropped);
            } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
                if (yscr__lm.dirty[i] && !yscr__lm.dropped[i] && !yscr__a_load(&yscr__lm.focused)) {
                    yscr__a_inc(&yscr__lm.unfocused);
                } else if (yscr__lm.dirty[i] && !yscr__lm.dropped[i]) {
                    yin_event ev[12];
                    int k, n;
                    a->t = (int64_t)e->input_event_sec * 1000000000 + (int64_t)e->input_event_usec * 1000;
                    a->device = yscr__lm.id[i];
                    n = yin_from_mouse(a, ev, 12);
                    for (k = 0; k < n; k++) yscr__in_push(&ev[k], 1);
                    yscr__a_inc(&yscr__lm.reports);
                }
                memset(a, 0, sizeof *a);
                yscr__lm.dirty[i] = yscr__lm.dropped[i] = 0;
            }
        }
    return !(r < 0 && errno == ENODEV);
}

static void* yscr__lm_main(void* arg) {
    struct pollfd pf[YSCR__LM_MAX + 2];
    (void)arg;
    for (;;) {
        int i, n = yscr__lm.n, np = 0, base;
        pf[np].fd = yscr__lm.stop[0]; pf[np].events = POLLIN; pf[np++].revents = 0;
        if (yscr__lm.ino >= 0) { pf[np].fd = yscr__lm.ino; pf[np].events = POLLIN; pf[np++].revents = 0; }
        base = np;
        for (i = 0; i < n; i++) { pf[np].fd = yscr__lm.fd[i]; pf[np].events = POLLIN; pf[np++].revents = 0; }
        if (poll(pf, (nfds_t)np, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pf[0].revents) break;
        for (i = n - 1; i >= 0; i--)
            if (pf[base + i].revents && !yscr__lm_read(i)) {   /* unplugged */
                close(yscr__lm.fd[i]);
                yscr__lm.n--;
                yscr__a_store(&yscr__lm.nodes, yscr__lm.n);
                yscr__lm.fd[i] = yscr__lm.fd[yscr__lm.n];
                yscr__lm.dev[i] = yscr__lm.dev[yscr__lm.n];
                yscr__lm.id[i] = yscr__lm.id[yscr__lm.n];
                yscr__lm.acc[i] = yscr__lm.acc[yscr__lm.n];
                yscr__lm.dirty[i] = yscr__lm.dirty[yscr__lm.n];
                yscr__lm.dropped[i] = yscr__lm.dropped[yscr__lm.n];
            }
        if (yscr__lm.ino >= 0 && pf[1].revents) yscr__lm_hotplug();
    }
    return NULL;
}

static void yscr__lm_free(void) {
    int i;
    for (i = 0; i < yscr__lm.n; i++) close(yscr__lm.fd[i]);
    yscr__lm.n = 0;
    if (yscr__lm.ino >= 0) close(yscr__lm.ino);
    yscr__lm.ino = -1;
    if (yscr__lm.stop[0] >= 0) { close(yscr__lm.stop[0]); close(yscr__lm.stop[1]); }
    yscr__lm.stop[0] = yscr__lm.stop[1] = -1;
    if (yscr__lm.xc) { yscr__x.disconnect(yscr__lm.xc); yscr__lm.xc = NULL; }
}

static const char* yscr__lm_start(void) {
    pthread_attr_t at;
    struct sched_param sp;
    int ok;
    if (yscr__a_inc(&yscr__lm.users) > 1) return NULL;
    yscr__lm.n = 0;
    yscr__lm.stop[0] = yscr__lm.stop[1] = -1;
    yscr__a_store(&yscr__lm.focused, 0);
    yscr__a_store(&yscr__lm.reports, 0);
    yscr__a_store(&yscr__lm.unfocused, 0);
    yscr__a_store(&yscr__lm.syn_dropped, 0);
    yscr__a_store(&yscr__lm.nodes, 0);
    yscr__lm.ino = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (yscr__lm.ino >= 0 && inotify_add_watch(yscr__lm.ino, "/dev/input", IN_CREATE | IN_ATTRIB) < 0) {
        close(yscr__lm.ino);
        yscr__lm.ino = -1;
    }
    /* $DISPLAY, which open() set from desc.x_display before SDL's video */
    yscr__lm.xc = yscr__xx_load() ? yscr__x.connect(NULL, NULL) : NULL;
    if (yscr__lm.xc && yscr__x.has_error(yscr__lm.xc)) { yscr__x.disconnect(yscr__lm.xc); yscr__lm.xc = NULL; }
    yscr__lm.node_atom = 0;
    if (yscr__lm.xc) {
        uint8_t* r = yscr__x.intern_atom_reply(yscr__lm.xc, yscr__x.intern_atom(yscr__lm.xc, 1, 11, "Device Node"), NULL);
        if (r) { memcpy(&yscr__lm.node_atom, r + 8, 4); free(r); }
    }
    yscr__lm_scan();
    if (yscr__lm.n == 0 || pipe(yscr__lm.stop) != 0) {
        yscr__lm_free();
        yscr__a_store(&yscr__lm.users, 0);
        return "desc.raw_mice: no mouse's evdev node is readable (tools/linux/70-ysp-input.rules)";
    }
    pthread_attr_init(&at);
    memset(&sp, 0, sizeof sp);
    ok = pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED) == 0 &&
         pthread_attr_setschedpolicy(&at, SCHED_OTHER) == 0 && pthread_attr_setschedparam(&at, &sp) == 0 &&
         pthread_create(&yscr__lm.th, &at, yscr__lm_main, NULL) == 0;
    pthread_attr_destroy(&at);
    if (!ok) {
        yscr__lm_free();
        yscr__a_store(&yscr__lm.users, 0);
        return "desc.raw_mice: the reader thread did not start";
    }
    return NULL;
}

static void yscr__lm_stop(void) {
    char b = 0;
    if (yscr__a_load(&yscr__lm.users) <= 0) return;
    yscr__a_dec(&yscr__lm.users);
    if (yscr__a_load(&yscr__lm.users) > 0) return;
    if (write(yscr__lm.stop[1], &b, 1) != 1) { }
    pthread_join(yscr__lm.th, NULL);
    yscr__lm_free();
}
#else
static const char* yscr__lm_start(void) { return "desc.raw_mice needs threads (built with YRT_NO_THREADS)"; }
static void yscr__lm_stop(void) { }
#endif

#endif /* YSCR__GLX */

/* --- the core -------------------------------------------------------------- */

static int64_t yscr__time_of(const yscr_screen* s, int64_t c) {
    return s->vb_t + (int64_t)llround((double)(c - s->vb_count) * s->period_f);
}

/* The count of the last vblank at or before t. */
static int64_t yscr__count_at(const yscr_screen* s, int64_t t) {
    int64_t c = s->vb_count + (int64_t)floor((double)(t - s->vb_t) / s->period_f);
    while (yscr__time_of(s, c + 1) <= t) c++;
    while (yscr__time_of(s, c) > t) c--;
    return c;
}

/* The vblank t lands on: the first one at or after t - lead x period, the
 * timeline's rule, so a flip and an event at one time land together. */
static int64_t yscr__snap(const yscr_screen* s, int64_t t) {
    int64_t edge = t - s->lead_ns;
    int64_t c = yscr__count_at(s, edge);
    if (yscr__time_of(s, c) < edge) c++;
    return c;
}

static void yscr__update_lead(yscr_screen* s) {
    s->lead_ns = s->lead < 0 ? 0 : (int64_t)(s->lead * s->period_f);
    s->margin_ns = (int64_t)(s->period_f / 8);
    if (s->margin_ns > 1000000) s->margin_ns = 1000000;
    /* a presenter's own (METAL: Core Animation needs a commit a period and
     * up to 1.2 ms before its vblank, measured) */
    if (s->caps.margin_ns > s->margin_ns) s->margin_ns = s->caps.margin_ns;
}

static void yscr__push(yscr_screen* s, const yrt_event* ev) {
    if (s->ring) yrt_ring_push(s->ring, ev);
}

static void yscr__push_flip(yscr_screen* s, const yscr_record* r) {
    yrt_event ev;
    int i;
    if (!s->ring) return;
    memset(&ev, 0, sizeof ev);
    /* A flip never shown has no onset; the ring takes 0 for "now", so the
     * record carries the planned vblank and its SKIPPED or CANCELED flag. */
    ev.t_ns = (uint64_t)(r->onset ? r->onset : r->planned);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_FLIP;
    ev.aux = s->display_index;
    ev.u.i64[0] = r->target;
    ev.u.u16[4] = (uint16_t)(r->dropped > 65535u ? 65535u : r->dropped);
    ev.u.u16[5] = (uint16_t)((r->path & 0x7u) | ((uint32_t)(r->flags & 0x3FFu) << 3) |
                             ((uint32_t)(r->tier & 0x7u) << 13));
    for (i = 0; i < YSCR_N_PHASES; i++) ev.u.u32[3 + i] = r->phase_ns[i];
    ev.u.u32[9] = (uint32_t)(r->index & 0xFFFFFFFF);
    yscr__push(s, &ev);
}

/* --- the foreground (FOREGROUND) and the vblank waiter (IDLE WAKE) ------- */

#if defined(YSCR__DXGI)
typedef struct { WCHAR DeviceName[32]; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; } yscr__kmt_open;
typedef struct { UINT hAdapter; UINT hDevice; UINT VidPnSourceId; } yscr__kmt_wait;
typedef struct { UINT hAdapter; } yscr__kmt_close;
typedef LONG (APIENTRY *yscr__kmt_open_fn)(yscr__kmt_open*);
typedef LONG (APIENTRY *yscr__kmt_wait_fn)(const yscr__kmt_wait*);
typedef LONG (APIENTRY *yscr__kmt_close_fn)(const yscr__kmt_close*);
typedef struct yscr__wake_t {
    volatile int32_t   stop;
    yscr__kmt_wait     w;
    yscr__kmt_wait_fn  wait;
    yscr__kmt_close_fn close;
    HANDLE             thread;
} yscr__wake_t;

static DWORD WINAPI yscr__wake_main(LPVOID p) {
    yscr__wake_t* k = (yscr__wake_t*)p;
    /* A failed wait (the display off) would spin: back off instead. */
    while (!yscr__a_load(&k->stop)) if (k->wait(&k->w) != 0) Sleep(4);
    return 0;
}

/* COMPOSITION showed the first present after 4 idle vblanks one vblank
 * late; a waiter on the vblank event keeps that from happening (IDLE
 * WAKE). Without the entry points or the adapter the screen runs as
 * before, and the describe line says idle_wake=off. */
static void yscr__wake_start(yscr_screen* s) {
    HMODULE g = GetModuleHandleW(L"gdi32.dll");
    yscr__kmt_open_fn op = g ? (yscr__kmt_open_fn)(yscr_proc)GetProcAddress(g, "D3DKMTOpenAdapterFromGdiDisplayName") : NULL;
    yscr__kmt_wait_fn wt = g ? (yscr__kmt_wait_fn)(yscr_proc)GetProcAddress(g, "D3DKMTWaitForVerticalBlankEvent") : NULL;
    yscr__kmt_close_fn cl = g ? (yscr__kmt_close_fn)(yscr_proc)GetProcAddress(g, "D3DKMTCloseAdapter") : NULL;
    HMONITOR mon;
    MONITORINFOEXW mi;
    yscr__kmt_open o;
    yscr__wake_t* k;
    yscr__win_load();
    if (!op || !wt || !cl || !s->hwnd || !yscr__win.monitor_from_window || !yscr__win.monitor_info) return;
    mon = yscr__win.monitor_from_window((HWND)s->hwnd, MONITOR_DEFAULTTONEAREST);
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!mon || !yscr__win.monitor_info(mon, (LPMONITORINFO)&mi)) return;
    memset(&o, 0, sizeof o);
    memcpy(o.DeviceName, mi.szDevice, sizeof o.DeviceName);
    if (op(&o) != 0) return;
    k = (yscr__wake_t*)calloc(1, sizeof *k);
    if (k) {
        k->w.hAdapter = o.hAdapter;
        k->w.VidPnSourceId = o.VidPnSourceId;
        k->wait = wt;
        k->close = cl;
        k->thread = CreateThread(NULL, 0, yscr__wake_main, k, 0, NULL);
    }
    if (!k || !k->thread) {
        yscr__kmt_close c;
        c.hAdapter = o.hAdapter;
        cl(&c);
        free(k);
        return;
    }
    s->wake = k;
}

static void yscr__wake_stop(yscr_screen* s) {
    yscr__wake_t* k = (yscr__wake_t*)s->wake;
    if (!k) return;
    s->wake = NULL;
    yscr__a_store(&k->stop, 1);
    /* The wait returns at the next vblank. With the display off it may
     * not return: then the thread keeps its state and the adapter. */
    if (WaitForSingleObject(k->thread, 250) == WAIT_OBJECT_0) {
        yscr__kmt_close c;
        c.hAdapter = k->w.hAdapter;
        k->close(&c);
        CloseHandle(k->thread);
        free(k);
    } else {
        CloseHandle(k->thread);
    }
}
#endif

/* How the window got the foreground (FOREGROUND); raises it again with
 * SDL's force hint when the mode is FORCE and the OS refused. */
static uint32_t yscr__foreground(yscr_screen* s) {
#if defined(YSCR__DXGI)
    HWND h = (HWND)s->hwnd;
    if (!s->window || !h || !yscr__win.foreground) return YSCR_FG_NA;
    if (yscr__win.foreground() == h) return YSCR_FG_GRANTED;
    if (s->fg_mode != YSCR_FOREGROUND_FORCE) return YSCR_FG_REFUSED;
    {   /* SDL reads the hint at the raise; the caller's value goes back */
        const char* v = SDL_GetHint(SDL_HINT_FORCE_RAISEWINDOW);
        char keep[16];
        int had = v != NULL;
        if (had) yscr__copy(keep, sizeof keep, v);
        SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "1");
        SDL_RaiseWindow(s->window);
        if (had) SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, keep);
        else SDL_ResetHint(SDL_HINT_FORCE_RAISEWINDOW);
    }
    return yscr__win.foreground() == h ? YSCR_FG_FORCED : YSCR_FG_REFUSED;
#else
    (void)s;
    return YSCR_FG_NA;
#endif
}
/* The core test replaces it. */
#ifndef YSCR__FOREGROUND
#define YSCR__FOREGROUND(s) yscr__foreground(s)
#endif

/* --- settling at open (SETTLE) -------------------------------------------- */

/* The spread rule's numbers (docs/screen.md, "Settling at open"): over the
 * first 20 intervals from open's first OS time the SD was at most 13.5 us
 * and the mean at most 6.7 us off the period in 120 opens with the window
 * in front; once settled the SD is about 1 us. The drift after a covered
 * COMPOSITION open gave 170 to 1800 us. */
#define YSCR__SETTLE_N       20
#define YSCR__SETTLE_SD_NS   50000.0
#define YSCR__SETTLE_MEAN_NS 10000.0

static const char* const yscr__settle_cname[11] = {
    "none", "anchor", "statistics", "early", "late", "grid", "tier", "path", "depth", "spread", "unsynced"
};

/* An OS vblank time from open's black frames, for the spread. */
static void yscr__settle_time(yscr_screen* s, int64_t t) {
    if (s->st_nts == 21) {
        memmove(s->st_ts, s->st_ts + 1, sizeof(int64_t) * 20);
        s->st_nts = 20;
    }
    s->st_ts[s->st_nts++] = t;
}

/* The last 20 intervals between OS times, each divided by the vblanks it
 * spans: 1 when their SD and the mean's distance from the mode's period
 * are within the rule. Sets st_sd (-1: too few) and st_mean. */
static int yscr__settle_spread(yscr_screen* s) {
    double iv[YSCR__SETTLE_N], m = 0, v = 0;
    int i, n = 0;
    s->st_sd = -1;
    s->st_mean = 0;
    for (i = 1; i < s->st_nts && n < YSCR__SETTLE_N; i++) {
        int64_t d = s->st_ts[i] - s->st_ts[i - 1];
        int64_t k = (int64_t)llround((double)d / s->nominal_f);
        if (k >= 1) iv[n++] = (double)d / (double)k;
    }
    if (n < YSCR__SETTLE_N) return 0;
    for (i = 0; i < n; i++) m += iv[i];
    m /= n;
    for (i = 0; i < n; i++) v += (iv[i] - m) * (iv[i] - m);
    v = sqrt(v / n);
    s->st_sd = (int64_t)llround(v);
    s->st_mean = (int64_t)llround(m - s->nominal_f);
    return v <= YSCR__SETTLE_SD_NS && fabs(m - s->nominal_f) <= YSCR__SETTLE_MEAN_NS;
}

/* One settle frame's record: clean, or the condition it breaks. A run of
 * st_need clean flips on one path and one depth is half the rule; the
 * spread and the minimum time are the rest (yscr__settle). */
static void yscr__settle_flip(yscr_screen* s, const yscr__pend* p, const yscr_record* r) {
    uint32_t c = YSCR_SETTLE_C_NONE;
    uint16_t f = r->flags;
    if (s->sync_off || (f & YSCR_FLIP_UNSYNCED)) c = YSCR_SETTLE_C_UNSYNCED;
    else if (f & (YSCR_FLIP_ESTIMATED | YSCR_FLIP_OCCLUDED | YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED)) c = YSCR_SETTLE_C_STATS;
    else if (s->anchor_guessed) c = YSCR_SETTLE_C_ANCHOR;
    else if (f & YSCR_FLIP_EARLY) c = YSCR_SETTLE_C_EARLY;
    else if (r->dropped || (f & YSCR_FLIP_LATE_TARGET)) c = YSCR_SETTLE_C_LATE;
    else if (f & YSCR_FLIP_GRID_UNSTABLE) c = YSCR_SETTLE_C_GRID;
    else if (r->tier < YSCR_TIER_1 || r->tier > s->st_tier) c = YSCR_SETTLE_C_TIER;
    else if (s->st_have && r->path != s->st_path) c = YSCR_SETTLE_C_PATH;
    else if (s->st_have && s->depth != s->st_depth) c = YSCR_SETTLE_C_DEPTH;
    if (c != YSCR_SETTLE_C_STATS) {   /* a flip with no statistic has no path */
        s->st_path = r->path;
        s->st_depth = s->depth;
        s->st_have = 1;
    }
    if (c) {
        s->st_run = 0;
        s->st_cond = c;
        s->st_bad = (int32_t)p->id;
    } else {
        s->st_run++;
    }
}

/* The tier of a flip: the presenter's, else its path's, and never 1 for a
 * time that is an estimate or a plan (TIERS in the manual). */
static uint8_t yscr__tier(const yscr_screen* s, const yscr_record* r) {
    int t = r->tier;
    if (s->backend == YSCR_BACKEND_SIM) return YSCR_TIER_SIM;
    /* no flip in a browser is observed: the frame callback's time is not
     * the scanout's, and the compositor's delay after it is unknown */
    if (s->backend == YSCR_BACKEND_WEB) return YSCR_TIER_WEB;
    if (!t) {
        switch (r->path) {
        case YSCR_PATH_OVERLAY:
        case YSCR_PATH_INDEPENDENT: t = s->caps.hw_onset ? YSCR_TIER_1 : YSCR_TIER_3; break;
        case YSCR_PATH_COMPOSED:    t = s->caps.hw_onset ? YSCR_TIER_2 : YSCR_TIER_3; break;
        case YSCR_PATH_SIMULATED:   t = YSCR_TIER_SIM; break;
        default:                      t = YSCR_TIER_3; break;
        }
    }
    if ((r->flags & (YSCR_FLIP_ESTIMATED | YSCR_FLIP_ONSET_PLANNED)) && t < YSCR_TIER_3) t = YSCR_TIER_3;
    /* not synced to the vblank: no onset is a measurement (SYNC GUARD) */
    if (s->sync_off && t < YSCR_TIER_3) t = YSCR_TIER_3;
    /* the OS's time was off the vblank grid (measured on this laptop's
     * held frames, while the scanout's vblanks stayed on it): the onset
     * is the grid's vblank, not an OS observation of it */
    if ((r->flags & YSCR_FLIP_GRID_UNSTABLE) && t < YSCR_TIER_2) t = YSCR_TIER_2;
    return (uint8_t)t;
}

static void yscr__finish(yscr_screen* s, yscr__pend* p, int64_t shown) {
    yscr_record* r = &p->rec;
    r->flags = (uint16_t)(r->flags & ~YSCR_FLIP_PENDING);
    r->residual = (r->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED)) ? 0 : r->onset - r->target;
    if (shown > s->prev_shown) s->prev_shown = shown;
    if (p->id > s->done_id) s->done_id = p->id;
    p->used = 0;
    if (s->warming) return;
    /* the rate block counts every present that completed, shown or not,
     * from its first flip with a time on; a hidden window's presents may
     * not be paced, so it starts again */
    if (r->flags & YSCR_FLIP_OCCLUDED) {
        s->sync_p = s->sync_r = 0;
        s->sync_have_prev = 0;
    } else if (s->sync_have_prev) {
        s->sync_p++;
    }
    if (s->sync_off) r->flags |= YSCR_FLIP_UNSYNCED;
    if (r->index < 0) {   /* open's settle frames: judged, never reported */
        if (!(r->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED))) r->tier = yscr__tier(s, r);
        if (s->settling) yscr__settle_flip(s, p, r);
        return;
    }
    if (!(r->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED))) {
        r->tier = yscr__tier(s, r);
        if (r->tier > s->worst_tier) s->worst_tier = r->tier;
        if (s->min_tier && r->tier > s->min_tier) r->flags |= YSCR_FLIP_BELOW_TIER;
    }
    if (s->n_codes > 0) {
        r->code_risk = yscr_code_risk(s);
        if (r->path == YSCR_PATH_COMPOSED || r->path == YSCR_PATH_BROWSER) r->code_risk |= YSCR_CODE_RISK_COMPOSED;
        if (r->code_risk) r->flags |= YSCR_FLIP_CODE_AT_RISK;
    }
    yscr__push_flip(s, r);
    yscr__push_code(s, p);
    if (s->trig_on || s->on_flip) yscr__trig_flip_done(s, p, shown);
    YRT_FRAME_MARK();
    YRT_PLOT("yscr residual us", (double)r->residual / 1000.0);
    s->last = *r;
    s->have_last = 1;
    if (s->n_fin < YSCR_MAX_DONE) s->fin[s->n_fin++] = *r;
    else {   /* keep the newest */
        memmove(s->fin, s->fin + 1, sizeof(yscr_record) * (YSCR_MAX_DONE - 1));
        s->fin[YSCR_MAX_DONE - 1] = *r;
        s->fin_lost++;
    }
}

static void yscr__estimate(yscr_screen* s, yscr__pend* p) {
    p->rec.onset = yscr__time_of(s, p->planned_count) + s->offset;
    p->rec.flags |= YSCR_FLIP_ESTIMATED;
    p->rec.dropped = 0;
    yscr__finish(s, p, p->planned_count);
}

/* How far d is from a whole number of periods, in ns. */
static double yscr__phase_off(const yscr_screen* s, int64_t d) {
    double r = (double)d - (double)llround((double)d / s->period_f) * s->period_f;
    return r < 0 ? -r : r;
}

/* The grid's vblank nearest t, and whether t is within 1% of a period of
 * it: an OS time on the grid. */
static int yscr__on_grid(const yscr_screen* s, int64_t t, int64_t* nc) {
    *nc = s->vb_count + (int64_t)llround((double)(t - s->vb_t) / s->period_f);
    return yscr__phase_off(s, t - yscr__time_of(s, *nc)) <= s->period_f / 100;
}

/* restart: the display's timing changed, so the fit starts again. */
static void yscr__anchor(yscr_screen* s, int64_t t, int64_t count, int restart) {
    if (!s->have_anchor || restart) {
        s->vb_t = t; s->vb_count = count;
        s->ref_t = t; s->ref_count = count;
        if (restart) {
            s->period_f = s->nominal_f;
            yscr__update_lead(s);
        }
        s->have_anchor = 1;
        return;
    }
    if (count < s->vb_count) return;
    s->vb_t = t; s->vb_count = count;
    if (count - s->ref_count >= 64) {
        s->period_f = (double)(t - s->ref_t) / (double)(count - s->ref_count);
        yscr__update_lead(s);
    }
}

/* --- the grid after a gap (THE GRID, v0.10.1) ---------------------------------
 * With no OS time for a while (the host waited between trials) the grid
 * extrapolates its period across the gap. Measured on this laptop's panel
 * (docs/screen.md, "The grid after a gap"): the period fitted over the
 * first 2 s of a run was 1 to 41 ppm off the long-run rate, because the
 * OS's vblank times wander by tens of us over seconds, so after a gap of
 * 10 to 60 s the grid was 0.2 to 2 ms off the vblanks and the next 17
 * records had GRID_UNSTABLE. DWM's vblank time (DwmGetCompositionTimingInfo)
 * sat within 4 us of the flip statistics' times, before, during and after
 * a gap, and is never older than a period. So the first begin() after a
 * gap reads it and anchors the grid there, as an OS time: the phase
 * follows the vblanks, and the period gains the gap as baseline. */
#define YSCR__GAP_NS 500000000   /* no OS time for 0.5 s: a gap */

/* DWM's last vblank, for the screen's display: 1 and *t, else 0. DWM's
 * timing is the primary display's, so a screen elsewhere gets none, nor
 * one whose display refreshes at another rate. */
#if defined(YSCR__DXGI)
typedef HRESULT (WINAPI *yscr__DwmGetCompositionTimingInfo_fn)(HWND, DWM_TIMING_INFO*);
static int yscr__dwm_vblank(const yscr_screen* s, int64_t* t) {
    static yscr__DwmGetCompositionTimingInfo_fn get;
    static int tried;
    DWM_TIMING_INFO ti;
    MONITORINFO mi;
    HMONITOR mon;
    double p;
    if (!tried) {
        HMODULE m = LoadLibraryW(L"dwmapi.dll");
        tried = 1;
        get = m ? (yscr__DwmGetCompositionTimingInfo_fn)(yscr_proc)GetProcAddress(m, "DwmGetCompositionTimingInfo") : NULL;
    }
    yscr__win_load();
    if (!get || !s->hwnd || !yscr__win.monitor_from_window || !yscr__win.monitor_info) return 0;
    mon = yscr__win.monitor_from_window((HWND)s->hwnd, MONITOR_DEFAULTTONEAREST);
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    if (!mon || !yscr__win.monitor_info(mon, &mi) || !(mi.dwFlags & MONITORINFOF_PRIMARY)) return 0;
    memset(&ti, 0, sizeof ti);
    ti.cbSize = sizeof ti;
    if (get(NULL, &ti) != S_OK || !ti.qpcVBlank || !ti.qpcRefreshPeriod) return 0;
    p = (double)yrt_ticks_to_ns((int64_t)ti.qpcRefreshPeriod);
    if (p < s->period_f * 0.995 || p > s->period_f * 1.005) return 0;
    /* qpcVBlank is the next vblank's time, up to a period ahead (measured):
     * the last one is a period before it */
    *t = yrt_ticks_to_ns((int64_t)ti.qpcVBlank);
    if (*t > yscr__now()) *t -= (int64_t)llround(p);
    return 1;
}
#endif
/* The system's last vblank time for the screen: 1 and *t, else 0. The core
 * test replaces it. */
#ifndef YSCR__SYS_VBLANK
#if defined(YSCR__DXGI)
#define YSCR__SYS_VBLANK(s, t) yscr__dwm_vblank((s), (t))
#else
#define YSCR__SYS_VBLANK(s, t) ((void)(s), (void)(t), 0)
#endif
#endif

/* After a gap, before the prediction, once per gap: the system's vblank,
 * when it is newer than the grid's, fresh (within 2 periods of now), and
 * within what the period's error and the times' wander can explain (1% of
 * a period, plus 100 ppm of the time since the grid's last OS time, at
 * most a quarter period), becomes the grid's newest OS time. */
static void yscr__gap_anchor(yscr_screen* s, int64_t now) {
    int64_t t = 0, nc, off, span;
    double bound;
    if (!s->have_anchor || s->anchor_guessed || s->grid_follow || now - s->vb_t < YSCR__GAP_NS) return;
    if (s->gap_asked == s->vb_t) return;   /* once per gap: a refusal stands */
    s->gap_asked = s->vb_t;
    if (!YSCR__SYS_VBLANK(s, &t) || t <= s->vb_t || t > now || now - t > (int64_t)(2 * s->period_f)) return;
    span = t - s->vb_t;
    nc = s->vb_count + (int64_t)llround((double)span / s->period_f);
    off = t - yscr__time_of(s, nc);
    bound = s->period_f / 100 + (double)span * 1e-4;
    if (bound > s->period_f / 4) bound = s->period_f / 4;
    if ((double)(off < 0 ? -off : off) > bound) { s->gap_refused++; return; }
    s->gap_anchors++;
    if ((off < 0 ? -off : off) > s->gap_shift_max) s->gap_shift_max = off < 0 ? -off : off;
    yscr__anchor(s, t, nc, 0);
}

static int yscr__slack_bin(const yscr_screen* s, int64_t slack) {
    double b = (double)slack * 32.0 / s->period_f;
    if (b < 0) return 0;
    if (b >= YSCR__SLACK_BINS - 1) return YSCR__SLACK_BINS - 1;
    return (int)b;
}

/* The depth a path shows at when open() did not measure it there: 1 where
 * the scanout reads the frame itself, 2 where the compositor copies it
 * (docs/screen.md, "Depth"). COMPOSITION's overlay frames come with the
 * compositor's statistics and showed on the vblank after next (2 of 2);
 * on a backend that holds frames, a depth too large costs latency only,
 * where one too small drops every frame. Unknown: no change. */
static int32_t yscr__path_table(const yscr_screen* s, int path) {
    switch (path) {
    /* X11's Present copies a window's frame at the vblank it was queued
     * for, with no compositor in between: the copy showed on the next
     * vblank (the X11 probe's window runs, MSC step 1 on 600 of 600). At
     * 2 a GLX window ran 33.7 ms from present to onset for nothing. */
    case YSCR_PATH_COMPOSED:    return s->backend == YSCR_BACKEND_GLX_OML ? 1 : 2;
    case YSCR_PATH_OVERLAY:     return s->caps.native_target ? 2 : 1;
    case YSCR_PATH_INDEPENDENT:
    case YSCR_PATH_SIMULATED:   return 1;
    default:                    return 0;
    }
}

static int32_t yscr__path_depth(const yscr_screen* s, int path) {
    int32_t d;
    if (path < YSCR__SLACK_PATHS && s->depth_of[path]) return s->depth_of[path];
    d = yscr__path_table(s, path);
    return d ? d : s->show_depth;
}

/* A change of depth changes the time from a present to its flip, so the
 * ring gets one record per change and the describe line counts them: a
 * task can see where its latency moved. show is where a present shows on
 * the path; a pin holds the planned depth, and a DXGI hold still wakes at
 * show (FLIP AT A TIME). */
static void yscr__depth_set(yscr_screen* s, int32_t show, uint16_t why, int64_t t, int64_t frame) {
    int32_t old = s->depth, d;
    yrt_event ev;
    if (show < 1) show = 1;
    if (show > 8) show = 8;
    s->show_depth = show;
    d = s->depth_pin ? s->depth_pin : show;
    if (d == old) return;   /* open() sets old to 0, so its record always comes */
    s->depth = d;
    if (old) s->depth_changes++;
    YRT_PLOT("yscr depth", (double)d);
    memset(&ev, 0, sizeof ev);
    ev.t_ns = (uint64_t)t;
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_DEPTH;
    ev.aux = s->display_index;
    ev.u.u16[0] = (uint16_t)old;
    ev.u.u16[1] = (uint16_t)d;
    ev.u.u16[2] = why;
    ev.u.u16[3] = s->path;
    ev.u.i64[1] = frame;
    yscr__push(s, &ev);
}

/* A present with a target waits for it, so an on-time flip shows only that
 * the depth it was given was enough: at depth 2 every flip "measured" 2,
 * and COMPOSITION ran at half rate after one miss. A try at one less drops
 * a frame whenever it fails. So the depth is lowered only on evidence: the
 * slack a present at one less would have had (this flip's slack minus a
 * period) has been seen on time, on this path, at least 8 times as often
 * as a miss was seen with as much slack or more, on 4 flips in a row. A
 * miss soon after a lowering refutes that evidence: the counts of on-time
 * flips on that path are cleared, so the same evidence cannot drop a
 * second frame. Three misses in a row raise the depth by one. */
static void yscr__native_depth(yscr_screen* s, yscr__pend* p, int64_t count) {
    int path = p->rec.path < YSCR__SLACK_PATHS ? p->rec.path : 0;
    int64_t slack = yscr__time_of(s, p->planned_count) - p->t_ret;
    int bin = yscr__slack_bin(s, slack);
    int k;
    if (count < p->planned_count) return;   /* early: says nothing */
    if (++s->slack_n >= YSCR__SLACK_DECAY) {   /* old evidence fades */
        int q;
        s->slack_n = 0;
        for (q = 0; q < YSCR__SLACK_PATHS; q++)
            for (k = 0; k < YSCR__SLACK_BINS; k++) { s->slack_ok[q][k] >>= 1; s->slack_miss[q][k] >>= 1; }
    }
    if (count > p->planned_count) {
        if (s->slack_miss[path][bin] < 0xFFFF) s->slack_miss[path][bin]++;
        s->lower_streak = 0;
        if (!p->asap) return;   /* a held flip says nothing about the depth */
        if (s->fresh_lower > 0) {   /* the evidence was wrong: back at once */
            memset(s->slack_ok[path], 0, sizeof s->slack_ok[path]);
            s->fresh_lower = 0;
            s->depth_votes = 0;
            yscr__depth_set(s, s->depth + 1, YSCR_DEPTH_LEARNER, p->rec.onset, p->rec.index);
        } else if (++s->depth_votes >= 3) {
            s->depth_votes = 0;
            if (s->depth < 8) yscr__depth_set(s, s->depth + 1, YSCR_DEPTH_LEARNER, p->rec.onset, p->rec.index);
        } else {
            return;
        }
        s->depth_of[path] = s->depth;
        return;
    }
    if (s->slack_ok[path][bin] < 0xFFFF) s->slack_ok[path][bin]++;
    s->depth_votes = 0;
    if (s->fresh_lower > 0) s->fresh_lower--;
    if (!p->asap || s->depth <= 1 || p->planned_count - p->count_at_present < s->depth) return;
    {
        int lb = yscr__slack_bin(s, slack - (int64_t)s->period_f);
        uint32_t ok = 0, miss = 0;
        for (k = 0; k <= lb; k++) ok += s->slack_ok[path][k];
        for (k = lb; k < YSCR__SLACK_BINS; k++) miss += s->slack_miss[path][k];
        if (slack - (int64_t)s->period_f > 0 && ok >= 8u * (1u + miss)) s->lower_streak++;
        else s->lower_streak = 0;
    }
    if (s->lower_streak >= 4) {
        s->lower_streak = 0;
        yscr__depth_set(s, s->depth - 1, YSCR_DEPTH_LEARNER, p->rec.onset, p->rec.index);
        s->depth_of[path] = s->depth;
        s->fresh_lower = 4;
    }
}

static int yscr__popcount64(uint64_t x) {
    int n = 0;
    for (; x; x &= x - 1) n++;
    return n;
}

static void yscr__sync_fire(yscr_screen* s, uint32_t rule, const yscr__pend* p, int64_t t, int ev) {
    yrt_event e;
    int k;
    s->sync_off = 1;
    s->sync_rule = rule;
    /* a completion with no record left: the oldest record still to come
     * is the first one flagged */
    s->sync_index = s->index;
    if (p) s->sync_index = p->rec.index;
    else
        for (k = 0; k < YSCR__MAX_PEND; k++)
            if (s->pend[k].used && s->pend[k].rec.index < s->sync_index) s->sync_index = s->pend[k].rec.index;
    s->sync_fire[0] = (uint32_t)ev;
    s->sync_fire[1] = s->sync_p;
    s->sync_fire[2] = s->sync_r;
    memset(&e, 0, sizeof e);
    e.t_ns = (uint64_t)(t + s->offset);
    e.source = (uint16_t)YRT_SRC_SCREEN;
    e.kind = (uint16_t)YSCR_EV_UNSYNCED;
    e.aux = s->display_index;
    e.u.u32[0] = rule;
    e.u.u32[1] = (uint32_t)ev;
    e.u.u32[2] = (uint32_t)s->sync_win;
    if (rule == YSCR_SYNC_RULE_RATE) { e.u.u32[3] = s->sync_p; e.u.u32[4] = s->sync_r; }
    e.u.i64[3] = s->sync_index;
    yscr__push(s, &e);
    YSCR__ON_UNSYNCED(s);
}

/* The sync guard (SYNC GUARD), on a flip with an OS time. Under vsync a
 * vblank shows at most one new frame, and a frame presented in one
 * refresh flips at a vblank after it, so each piece of evidence below is
 * impossible there; one can still come from a stale count or a jittered
 * time, so the guard wants half of 64 flips, or a rate over 64 refreshes.
 * DXGI's held frames on this laptop had times off the grid (docs/screen.md,
 * "Held frames a vblank early"), a quarter period early on a few flips,
 * never on many in a row. */
static void yscr__sync_flip(yscr_screen* s, const yscr__pend* p, int64_t count, int64_t t, uint16_t vflags) {
    int ev = 0, n;
    if (s->warming) return;
    if (vflags & YSCR_FLIP_OCCLUDED) {   /* a hidden window may not be paced */
        s->sync_p = s->sync_r = 0;
        s->sync_have_prev = 0;
        return;
    }
    s->sync_obs++;
    if (s->sync_have_prev) {
        if (count <= s->sync_prev_count || (double)(t - s->sync_prev_t) < s->period_f / 2) {
            ev = 1;
            s->sync_same++;
        }
        if (count > s->sync_prev_count) s->sync_r += (uint32_t)(count - s->sync_prev_count);
    }
    /* a completion whose present was estimated already has no plan. Both
     * the count and the time: DXGI's count can be a vblank behind the
     * grid's, and the time alone cannot tell a vblank during the call from
     * one before it */
    if (p && count <= p->count_at_present && t < p->t_call) {
        ev = 1;
        s->sync_nowait++;
    }
    /* torn: before the vblank its count names, on the grid it was planned
     * with (a grid that follows the flips, as when most times are off
     * it, moves with a steady tear) */
    if (p && (double)(p->rec.planned - s->offset - t) + (double)(count - p->planned_count) * s->period_f > s->period_f / 4) {
        ev = 1;
        s->sync_torn++;
    }
    if (!s->sync_have_prev || count > s->sync_prev_count) s->sync_prev_count = count;
    s->sync_prev_t = t;
    s->sync_have_prev = 1;
    s->sync_hist = (s->sync_hist << 1) | (uint64_t)ev;
    if (s->sync_win < 64) s->sync_win++;
    n = yscr__popcount64(s->sync_hist);
    if (n > s->sync_peak) s->sync_peak = n;
    if (!s->sync_off && n >= 32) yscr__sync_fire(s, YSCR_SYNC_RULE_FLIPS, p, t, n);
    if (s->sync_r >= 64) {
        /* presents that completed between the block's flips, against the
         * refreshes: queued and estimated presents shift a few across the
         * block's edges, at most the frames in flight (8) */
        if (!s->sync_off && s->sync_p > s->sync_r + YSCR__MAX_PEND) yscr__sync_fire(s, YSCR_SYNC_RULE_RATE, p, t, n);
        s->sync_p = s->sync_r = 0;
    }
}

static void yscr__complete(yscr_screen* s, const yscr_vblank* v) {
    int i;
    yscr__pend* p = NULL;
    int64_t count = v->count, t = v->t_ns, onset;
    bool unstable = false, guessed = false, stale;
    for (i = 0; i < YSCR__MAX_PEND; i++) {
        yscr__pend* q = &s->pend[i];
        if (!q->used) continue;
        if (q->id == v->present_id) p = q;
    }
    /* Older presents the statistics skipped: estimate them, oldest first. */
    for (;;) {
        yscr__pend* oldest = NULL;
        for (i = 0; i < YSCR__MAX_PEND; i++) {
            yscr__pend* q = &s->pend[i];
            if (q->used && v->present_id && q->id < v->present_id && (!oldest || q->id < oldest->id)) oldest = q;
        }
        if (!oldest) break;
        yscr__estimate(s, oldest);
    }
    /* A statistic for a present that already completed is stale: in a
     * window, COMPOSITION reported each independent flip a second time,
     * as an overlay frame planned for the next vblank, and the path and
     * the depth flapped 1, 2, 1 on 6 frames of every open (9 to 13 depth
     * changes; docs/screen.md, "Settling at open"). It moves no path. */
    stale = !p && v->present_id && v->present_id <= s->done_id;
    if (t && !stale && (s->warming || s->settling)) yscr__settle_time(s, t);
    if (v->path != s->path && !stale) {
        yrt_event ev;
        memset(&ev, 0, sizeof ev);
        ev.t_ns = (uint64_t)t;
        ev.source = (uint16_t)YRT_SRC_SCREEN;
        ev.kind = (uint16_t)YSCR_EV_PATH;
        ev.aux = s->display_index;
        ev.u.u16[0] = s->path;
        ev.u.u16[1] = v->path;
        yscr__push(s, &ev);
        s->path = v->path;
        if (!s->warming && !s->depth_learn) {
            /* the path sets the depth, and only the path: a miss never
             * does (DEPTH) */
            yscr__depth_set(s, yscr__path_depth(s, v->path), YSCR_DEPTH_PATH, t ? t : yscr__now(), p ? p->rec.index : -1);
        } else if (s->caps.native_target) {
            /* the depth this path had last time; a path seen first keeps
             * the current one until misses show otherwise */
            if (v->path < YSCR__SLACK_PATHS && s->depth_of[v->path])
                yscr__depth_set(s, s->depth_of[v->path], YSCR_DEPTH_PATH, t ? t : yscr__now(), p ? p->rec.index : -1);
            s->depth_votes = 0;
            s->lower_streak = 0;
            s->fresh_lower = 0;
        } else {
            s->depth_need = 1;   /* a new path may have a new depth: adopt it */
            s->adopt_left = 3;
            memset(s->warm_seen, 0, sizeof s->warm_seen);
        }
    }
    if (v->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED)) {
        /* never shown: no onset, no anchor, no drop */
        if (!p) return;
        p->rec.onset = 0;
        p->rec.path = v->path;
        p->rec.flags |= (uint16_t)(v->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED));
        p->rec.dropped = 0;
        yscr__finish(s, p, s->prev_shown);
        return;
    }
    if (t == 0) {   /* no time for this flip */
        if (!p) return;
        p->rec.flags |= (uint16_t)(v->flags & YSCR_FLIP_OCCLUDED);
        p->rec.path = v->path;
        yscr__estimate(s, p);
        return;
    }
    /* The vblank is the grid's nearest to the OS's time, not the OS's
     * count: on this laptop's DXGI_FLIP, while frames were held, the
     * refresh count lost about 1 vblank in 25 and 15% of the times were
     * up to half a period off the vblanks, which D3DKMTGetScanLine showed
     * steady on the grid. Each frame still flipped on the vblank nearest
     * its time. A grid moved to such a time woke the next hold early, and
     * that frame did show a vblank early (docs/screen.md, "Held frames a
     * vblank early"). So only times on the grid move it, or 16 in a row
     * that agree on a new phase, as a changed display timing gives. When
     * 48 of the last 64 times are off the grid, the vblanks themselves
     * move (or the grid is wrong): the grid then follows each time and
     * takes the OS's count, as before v0.4.3, until 16 of 64 or fewer
     * are off it. DXGI's held frames put at most 34 of 64 off it. */
    if (s->anchor_guessed) {
        /* open() got no OS time, so the grid is a guess: a window covered
         * at open, or COMPOSITION's first statistics late (seen for about
         * 0.7 s after a session unlock), made every record tier 3 and fired
         * the sync guard. The first OS time replaces the guess, numbered
         * as its nearest guessed vblank, so the flips planned on the guess
         * keep their numbers. */
        int64_t nc = s->vb_count + (int64_t)llround((double)(t - s->vb_t) / s->period_f);
        s->anchor_guessed = 0;
        guessed = true;   /* its plan was made on the guess: no evidence */
        s->caps.hw_onset = s->hw_onset_pr;
        s->count_bias = nc - v->count;
        s->cand_n = 0;
        s->grid_hist = 0;
        s->grid_n = 0;
        s->grid_follow = 0;
        yscr__anchor(s, t, nc, 1);
    }
    onset = t;
    if (!s->have_anchor) {
        yscr__anchor(s, t, count, 0);
    } else {
        int64_t nc;
        int on = yscr__on_grid(s, t, &nc), n_off;
        s->grid_hist = (s->grid_hist << 1) | (uint64_t)!on;
        if (s->grid_n < 64) s->grid_n++;
        n_off = yscr__popcount64(s->grid_hist);
        if (!s->grid_follow && s->grid_n >= 64 && n_off >= 48) s->grid_follow = 1;
        else if (s->grid_follow && n_off <= 16) s->grid_follow = 0;
        if (!on) {
            unstable = true;
            s->unstable++;
        }
        if (s->grid_follow) {
            int64_t d = t - yscr__time_of(s, v->count + s->count_bias);
            count = v->count + s->count_bias;
            s->cand_n = 0;
            yscr__anchor(s, t, count, (double)(d < 0 ? -d : d) > s->period_f / 4);   /* a jump: fit again */
        } else if (on) {
            s->count_bias = nc - v->count;
            s->cand_n = 0;
            count = nc;
            yscr__anchor(s, t, count, 0);
        } else {
            if (s->cand_n > 0 && yscr__phase_off(s, t - s->cand_t) <= s->period_f / 100) s->cand_n++;
            else { s->cand_t = t; s->cand_n = 1; }
            count = nc;
            if (s->cand_n > YSCR__REGRID_N) {
                s->count_bias = nc - v->count;
                s->cand_n = 0;
                yscr__anchor(s, t, count, 1);
            } else {
                onset = yscr__time_of(s, nc);
            }
        }
    }
    /* the guard reads the OS's own time, and its count in the grid's numbers */
    if (!guessed) yscr__sync_flip(s, p, v->count + s->count_bias, t, v->flags);
    if (!p) return;
    p->rec.onset = onset + s->offset;
    p->rec.path = v->path;
    p->rec.tier = v->tier;
    p->rec.flags |= (uint16_t)(v->flags & YSCR_FLIP_ONSET_PLANNED);
    if (unstable) p->rec.flags |= YSCR_FLIP_GRID_UNSTABLE;
    if (v->flags & YSCR_FLIP_OCCLUDED) p->rec.flags |= YSCR_FLIP_OCCLUDED;
    if (count < p->planned_count) {
        p->rec.flags |= YSCR_FLIP_EARLY;
        p->rec.dropped = 0;
    } else {
        p->rec.dropped = (uint32_t)(count - p->planned_count);
    }
    /* DXGI shows a present at the first vblank it can, so a flip that was
     * not held and showed early, at a time on the grid, proves the depth
     * too high: the depth falls to what it showed. The video worker's
     * windowed runs: the path moved from composed to overlay 5 flips
     * before DXGI reported it, and open() learned 3 on the composed path
     * in 3 of 9 runs (108 to 116 early flips). Only a lower depth comes
     * from it, so no latency is added. The path keeps at least its table
     * depth: the report may lag the flip that showed early. */
    if (!s->caps.native_target && !s->warming && !s->depth_learn && count < p->planned_count && !unstable &&
        !p->held) {
        int32_t obs = (int32_t)(count - p->count_at_present);
        if (obs >= 1 && obs < s->show_depth) {
            int path = s->path < YSCR__SLACK_PATHS ? s->path : 0;
            int32_t keep = yscr__path_table(s, path);
            if (keep < obs) keep = obs;
            yscr__depth_set(s, obs, YSCR_DEPTH_EARLY, onset, p->rec.index);
            if (s->depth_of[path] > keep) s->depth_of[path] = keep;
        }
    }
    /* Depth: vblanks from the present call to the flip. */
    if (s->caps.native_target) {
        int32_t obs = (int32_t)(count - p->count_at_present);
        if (obs == s->last_obs) s->obs_streak++;
        else { s->last_obs = obs; s->obs_streak = 1; }
        if (!s->warming && s->depth_learn) yscr__native_depth(s, p, count);
    } else if (p->asap && (s->warming || s->depth_learn)) {
        /* open() measures the depth here; after it only the learner does */
        int32_t obs = (int32_t)(count - p->count_at_present);
        if (obs == s->last_obs) s->obs_streak++;
        else { s->last_obs = obs; s->obs_streak = 1; }
        if (s->warming && obs >= 1 && obs <= 8 && s->warm_seen[obs] < 255) s->warm_seen[obs]++;
        if (obs >= 1 && obs <= 8 && obs != s->depth) {
            if (obs == s->depth_cand) s->depth_votes++;
            else { s->depth_cand = obs; s->depth_votes = 1; }
            if (s->depth_votes >= s->depth_need) {
                if (s->warming) s->depth = s->show_depth = obs;
                else yscr__depth_set(s, obs, s->depth_need == 1 ? YSCR_DEPTH_PATH : YSCR_DEPTH_LEARNER, onset, p->rec.index);
                s->depth_votes = 0;
                s->depth_need = 3;
            }
        } else if (obs == s->depth) {
            /* Shown on the vblank after the flip before it, it may have
             * waited behind that flip: then its obs says "this depth or
             * less", and must not close a path change's one-vote window
             * (at a fall from 2 to 1 it did, and 3 flips showed early). */
            if (s->depth_need == 1 && s->adopt_left > 0 && count == s->prev_shown + 1) {
                if (--s->adopt_left == 0) s->depth_need = 3;
            } else {
                s->depth_votes = 0;
                s->depth_need = 3;
            }
        }
    }
    yscr__finish(s, p, count);
}

static void yscr__drain(yscr_screen* s) {
    yscr_vblank v[4];
    int i, n;
    memset(v, 0, sizeof v);   /* a presenter that leaves a field unset means 0 */
    n = s->pr->completions(s->pr_ctx, v, 4);
    for (i = 0; i < n; i++) yscr__complete(s, &v[i]);
}

/* DXGI reports only the newest flip, so a flip that happened since the
 * last read must be read before the next present can hide it. Only then,
 * because each read is an OS call. */
static int yscr__overdue(const yscr_screen* s, int64_t now) {
    int i;
    for (i = 0; i < YSCR__MAX_PEND; i++)
        if (s->pend[i].used && yscr__time_of(s, s->pend[i].planned_count) <= now) return 1;
    return 0;
}

static void yscr__drain_overdue(yscr_screen* s) {
    if (yscr__overdue(s, yscr__now())) yscr__drain(s);
}

static int yscr__pending(const yscr_screen* s) {
    int i, n = 0;
    for (i = 0; i < YSCR__MAX_PEND; i++) n += s->pend[i].used != 0;
    return n;
}

static void yscr__gl_load(yscr_screen* s) {
    static const char* const names[11] = {
        "glClearColor", "glClear", "glScissor", "glEnable", "glDisable", "glIsEnabled",
        "glGetIntegerv", "glGetFloatv", "glGetBooleanv", "glColorMask", "glBindFramebuffer"
    };
    int i;
    memset(s->gl, 0, sizeof s->gl);
    if (!s->pr->gl_proc) return;
    for (i = 0; i < 11; i++) s->gl[i] = s->pr->gl_proc(s->pr_ctx, names[i]);
    for (i = 0; i <= YSCR__GL_BINDFRAMEBUFFER; i++)
        if (!s->gl[i]) { memset(s->gl, 0, sizeof s->gl); return; }
}

static void yscr__clear_black(yscr_screen* s) {
    if (!s->gl[YSCR__GL_CLEAR]) return;
    ((yscr__glClearColor_fn)s->gl[YSCR__GL_CLEARCOLOR])(0.0f, 0.0f, 0.0f, 1.0f);
    ((yscr__glClear_fn)s->gl[YSCR__GL_CLEAR])(YSCR__GL_COLOR_BUFFER_BIT);
}

/* The patch square in pixels, top-left origin. */
static void yscr__patch_rect(const yscr_screen* s, int* x, int* y, int* size) {
    int w = s->caps.mode.w, h = s->caps.mode.h;
    *size = s->patch.size > 0 ? s->patch.size : YSCR_PATCH_DEFAULT_SIZE;
    *x = (s->patch.corner == YSCR_TOP_RIGHT || s->patch.corner == YSCR_BOTTOM_RIGHT) ? w - *size : 0;
    *y = (s->patch.corner == YSCR_BOTTOM_LEFT || s->patch.corner == YSCR_BOTTOM_RIGHT) ? h - *size : 0;
}

/* A scissored clear on the default framebuffer, so the patch costs no draw
 * call and leaves the caller's pipeline alone; the five pieces of state it
 * touches are put back. */
static void yscr__draw_patch(yscr_screen* s) {
    int box[4], fb = 0, size, x, y;
    float cc[4];
    unsigned char mask[4], scissor, discard;
    yscr__glEnable_fn en = (yscr__glEnable_fn)s->gl[YSCR__GL_ENABLE];
    yscr__glEnable_fn dis = (yscr__glEnable_fn)s->gl[YSCR__GL_DISABLE];
    yscr__glIsEnabled_fn is = (yscr__glIsEnabled_fn)s->gl[YSCR__GL_ISENABLED];
    yscr__glGetIntegerv_fn geti = (yscr__glGetIntegerv_fn)s->gl[YSCR__GL_GETINTEGERV];
    yscr__glBindFramebuffer_fn bind = (yscr__glBindFramebuffer_fn)s->gl[YSCR__GL_BINDFRAMEBUFFER];
    yscr__glColorMask_fn cmask = (yscr__glColorMask_fn)s->gl[YSCR__GL_COLORMASK];
    float v = s->patch_value;
    if (!s->patch.on || !s->gl[YSCR__GL_CLEAR]) return;
    yscr__patch_rect(s, &x, &y, &size);
    y = s->caps.mode.h - y - size;   /* GL's origin is the bottom left */
    scissor = is(YSCR__GL_SCISSOR_TEST);
    discard = is(YSCR__GL_RASTERIZER_DISCARD);
    geti(YSCR__GL_SCISSOR_BOX, box);
    geti(YSCR__GL_DRAW_FB_BINDING, &fb);
    ((yscr__glGetFloatv_fn)s->gl[YSCR__GL_GETFLOATV])(YSCR__GL_COLOR_CLEAR_VALUE, cc);
    ((yscr__glGetBooleanv_fn)s->gl[YSCR__GL_GETBOOLEANV])(YSCR__GL_COLOR_WRITEMASK, mask);
    if (fb) bind(YSCR__GL_DRAW_FRAMEBUFFER, 0);
    if (!scissor) en(YSCR__GL_SCISSOR_TEST);
    if (discard) dis(YSCR__GL_RASTERIZER_DISCARD);
    cmask(1, 1, 1, 1);
    ((yscr__glScissor_fn)s->gl[YSCR__GL_SCISSOR])(x, y, size, size);
    ((yscr__glClearColor_fn)s->gl[YSCR__GL_CLEARCOLOR])(v, v, v, 1.0f);
    ((yscr__glClear_fn)s->gl[YSCR__GL_CLEAR])(YSCR__GL_COLOR_BUFFER_BIT);
    ((yscr__glClearColor_fn)s->gl[YSCR__GL_CLEARCOLOR])(cc[0], cc[1], cc[2], cc[3]);
    ((yscr__glScissor_fn)s->gl[YSCR__GL_SCISSOR])(box[0], box[1], box[2], box[3]);
    cmask(mask[0], mask[1], mask[2], mask[3]);
    if (discard) en(YSCR__GL_RASTERIZER_DISCARD);
    if (!scissor) dis(YSCR__GL_SCISSOR_TEST);
    if (fb) bind(YSCR__GL_DRAW_FRAMEBUFFER, (unsigned int)fb);
}


/* --- codes ------------------------------------------------------------------ */

static int yscr__rects_meet(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

/* Checks and copies desc.codes once the mode is known. 0, or a message. */
static const char* yscr__codes_open(yscr_screen* s, const yscr_desc* desc) {
    int i, k, off = 0;
    if (desc->n_codes < 0 || desc->n_codes > YSCR_MAX_CODES) return "desc.n_codes must be 0 to YSCR_MAX_CODES";
    if (desc->n_codes == 0) return NULL;
    if (desc->windowed && s->pr->needs_window)
        return "codes need a fullscreen screen: a device reads display pixels, and a window is not at the display origin";
    for (i = 0; i < desc->n_codes; i++) {
        yscr_code_slot c = desc->codes[i];
        if (c.kind == YSCR_CODE_ROW) c.h = 1;
        if ((c.kind != YSCR_CODE_SOLID && c.kind != YSCR_CODE_ROW) || c.w < 1 || c.h < 1 || c.x < 0 || c.y < 0 ||
            (s->caps.mode.w > 0 && (c.x + c.w > s->caps.mode.w || c.y + c.h > s->caps.mode.h)))   /* SIM has no pixels */
            return "a code slot is empty, of an unknown kind, or outside the display";
        if (c.kind == YSCR_CODE_ROW) {
            if (off + c.w > YSCR_CODE_ROW_PIXELS) return "ROW code slots hold more than YSCR_CODE_ROW_PIXELS pixels";
            s->code_off[i] = off;
            for (k = 0; k < c.w; k++) s->code_px[off + k] = c.rest & 0xFFFFFFu;
            off += c.w;
        }
        for (k = 0; k < i; k++) {
            const yscr_code_slot* o = &s->code_slot[k];
            if (yscr__rects_meet(c.x, c.y, c.w, c.h, o->x, o->y, o->w, o->h)) return "two code slots overlap";
        }
        if (desc->patch.on) {
            int px, py, ps;
            yscr__patch_rect(s, &px, &py, &ps);
            if (yscr__rects_meet(c.x, c.y, c.w, c.h, px, py, ps, ps))
                return "a code slot overlaps the photodiode patch (move the patch: desc.patch.corner)";
        }
        s->code_slot[i] = c;
        s->code_val[i] = c.rest & 0xFFFFFFu;
        s->code_left[i] = 0;
    }
    s->n_codes = desc->n_codes;
    s->verify_every = desc->verify_codes > 0 ? desc->verify_codes : 0;
    return NULL;
}

/* This flip's code list, in one of two buffers, so the list the swap path
 * read back on the previous present is still whole on this one. */
static const yscr_code_draw* yscr__codes_build(yscr_screen* s, uint32_t* vals) {
    int i, b = s->code_buf;
    yscr_code_draw* d = s->code_draw[b];
    uint32_t* px = s->code_frame_px[b];
    for (i = 0; i < s->n_codes; i++) {
        const yscr_code_slot* c = &s->code_slot[i];
        int active = s->code_left[i] != 0;
        d[i].x = c->x; d[i].y = c->y; d[i].w = c->w; d[i].h = c->h;
        if (c->kind == YSCR_CODE_ROW) {
            int k, off = s->code_off[i];
            for (k = 0; k < c->w; k++) px[off + k] = active ? s->code_px[off + k] : (c->rest & 0xFFFFFFu);
            d[i].px = px + off;
            d[i].value = 0;
            vals[i] = px[off];
        } else {
            d[i].px = NULL;
            d[i].value = active ? s->code_val[i] : (c->rest & 0xFFFFFFu);
            vals[i] = d[i].value;
        }
    }
    return d;
}

/* After a present that went out: one flip less for each timed code. */
static void yscr__codes_advance(yscr_screen* s) {
    int i;
    for (i = 0; i < s->n_codes; i++) if (s->code_left[i] > 0) s->code_left[i]--;
    s->code_buf ^= 1;
}

/* Codes through GL, for a presenter that does not draw them: one
 * scissored clear per SOLID slot and per ROW pixel, with the patch's
 * save-and-restore list. glClearColor's float converts to the code. */
static void yscr__gl_codes(yscr_screen* s, const yscr_code_draw* d, int n) {
    int box[4], fb = 0, i, k, h = s->caps.mode.h;
    float cc[4];
    unsigned char mask[4], scissor, discard;
    yscr__glEnable_fn en = (yscr__glEnable_fn)s->gl[YSCR__GL_ENABLE];
    yscr__glEnable_fn dis = (yscr__glEnable_fn)s->gl[YSCR__GL_DISABLE];
    yscr__glIsEnabled_fn is = (yscr__glIsEnabled_fn)s->gl[YSCR__GL_ISENABLED];
    yscr__glGetIntegerv_fn geti = (yscr__glGetIntegerv_fn)s->gl[YSCR__GL_GETINTEGERV];
    yscr__glBindFramebuffer_fn bind = (yscr__glBindFramebuffer_fn)s->gl[YSCR__GL_BINDFRAMEBUFFER];
    yscr__glColorMask_fn cmask = (yscr__glColorMask_fn)s->gl[YSCR__GL_COLORMASK];
    yscr__glScissor_fn sc = (yscr__glScissor_fn)s->gl[YSCR__GL_SCISSOR];
    yscr__glClearColor_fn ccol = (yscr__glClearColor_fn)s->gl[YSCR__GL_CLEARCOLOR];
    yscr__glClear_fn clr = (yscr__glClear_fn)s->gl[YSCR__GL_CLEAR];
    if (n < 1 || !clr) return;
    scissor = is(YSCR__GL_SCISSOR_TEST);
    discard = is(YSCR__GL_RASTERIZER_DISCARD);
    geti(YSCR__GL_SCISSOR_BOX, box);
    geti(YSCR__GL_DRAW_FB_BINDING, &fb);
    ((yscr__glGetFloatv_fn)s->gl[YSCR__GL_GETFLOATV])(YSCR__GL_COLOR_CLEAR_VALUE, cc);
    ((yscr__glGetBooleanv_fn)s->gl[YSCR__GL_GETBOOLEANV])(YSCR__GL_COLOR_WRITEMASK, mask);
    if (fb) bind(YSCR__GL_DRAW_FRAMEBUFFER, 0);
    if (!scissor) en(YSCR__GL_SCISSOR_TEST);
    if (discard) dis(YSCR__GL_RASTERIZER_DISCARD);
    cmask(1, 1, 1, 1);
    for (i = 0; i < n; i++) {
        int cnt = d[i].px ? d[i].w : 1;
        for (k = 0; k < cnt; k++) {
            uint32_t v = d[i].px ? d[i].px[k] : d[i].value;
            if (d[i].px) sc(d[i].x + k, h - d[i].y - 1, 1, 1);
            else sc(d[i].x, h - d[i].y - d[i].h, d[i].w, d[i].h);   /* GL's origin is the bottom left */
            ccol((float)((double)(v & 0xFFu) / 255.0), (float)((double)((v >> 8) & 0xFFu) / 255.0),
                 (float)((double)((v >> 16) & 0xFFu) / 255.0), 1.0f);
            clr(YSCR__GL_COLOR_BUFFER_BIT);
        }
    }
    ccol(cc[0], cc[1], cc[2], cc[3]);
    sc(box[0], box[1], box[2], box[3]);
    cmask(mask[0], mask[1], mask[2], mask[3]);
    if (discard) en(YSCR__GL_RASTERIZER_DISCARD);
    if (!scissor) dis(YSCR__GL_SCISSOR_TEST);
    if (fb) bind(YSCR__GL_DRAW_FRAMEBUFFER, (unsigned int)fb);
}

/* One CODE record per flip on a screen with codes: what was in the frame. */
static void yscr__push_code(yscr_screen* s, const yscr__pend* p) {
    yrt_event ev;
    int i;
    if (!s->ring || s->n_codes < 1) return;
    memset(&ev, 0, sizeof ev);
    ev.t_ns = (uint64_t)(p->rec.onset ? p->rec.onset : p->rec.planned);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_CODE;
    ev.aux = s->display_index;
    ev.u.u32[0] = (uint32_t)(p->rec.index & 0xFFFFFFFF);
    ev.u.u16[2] = p->rec.code_risk;
    ev.u.u16[3] = (uint16_t)s->n_codes;
    for (i = 0; i < s->n_codes && i < 8; i++) ev.u.u32[2 + i] = p->code_vals[i];
    yscr__push(s, &ev);
}

/* --- triggers ---------------------------------------------------------------- */

#define YSCR__J_FREE     0
#define YSCR__J_ARMED    1
#define YSCR__J_FIRING   2
#define YSCR__J_FIRED    3
#define YSCR__J_CANCELED 4
#define YSCR__FENCE_GUARD_NS 1000000   /* the GPU check runs this long before */
#define YSCR__WORKER_LATE_NS 1000000
/* The worker re-arms itself this long before the next vblank's deadline
 * after a flip trigger fires, so the frame thread's arm for that vblank
 * finds the worker armed early enough and needs no submit (TRIGGERS in
 * STATUS: the submit was most of the arming cost). Wider than the drift
 * of the grid from one frame to the next. */
#define YSCR__SPEC_EARLY_NS 50000

static void yscr__trig_run(yscr_screen* s, int64_t now, int flushed);

#if !defined(YRT_NO_THREADS) && !defined(YSCR__ARM)
#define YSCR__REAL_WORKER 1
static void yscr__trig_job(void* ctx, const yrt_job_info* info) {
    yscr_screen* s = (yscr_screen*)ctx;
    s->woke = (int64_t)info->at_ns;
    yscr__trig_run(s, yscr__now(), info->flushed ? 1 : 0);
}
#if defined(_WIN32)
/* The logical CPUs of group 0 below the highest efficiency class: the
 * E-cores of a hybrid CPU. 0 on a CPU with one class, or without CPU sets. */
static DWORD_PTR yscr__ecore_mask(void) {
    typedef BOOL (WINAPI *info_fn)(void*, ULONG, PULONG, HANDLE, ULONG);
    unsigned char buf[256 * 32];   /* SYSTEM_CPU_SET_INFORMATION is 32 bytes */
    ULONG len = (ULONG)sizeof buf, off;
    BYTE top = 0, eff;
    DWORD_PTR mask = 0;
    HMODULE k = GetModuleHandleW(L"kernel32.dll");
    info_fn info = k ? (info_fn)(void (*)(void))GetProcAddress(k, "GetSystemCpuSetInformation") : NULL;
    if (!info || !info(buf, len, &len, GetCurrentProcess(), 0)) return 0;
    for (off = 0; off + 32 <= len && *(DWORD*)(void*)(buf + off) >= 32; off += *(DWORD*)(void*)(buf + off))
        if (*(DWORD*)(void*)(buf + off + 4) == 0 && buf[off + 18] > top) top = buf[off + 18];
    for (off = 0; off + 32 <= len && *(DWORD*)(void*)(buf + off) >= 32; off += *(DWORD*)(void*)(buf + off)) {
        eff = buf[off + 18];
        if (*(DWORD*)(void*)(buf + off + 4) == 0 && *(WORD*)(void*)(buf + off + 12) == 0 &&
            buf[off + 14] < 8 * sizeof(DWORD_PTR) && eff < top)
            mask |= (DWORD_PTR)1 << buf[off + 14];
    }
    return mask;
}
#endif
static bool yscr__worker_on_start(void* ctx, char* err, size_t cap) {
    yscr_screen* s = (yscr_screen*)ctx;
    if (s->trig_cpu > 0) {
        if (yrt_thread_pin(s->trig_cpu - 1) < 0) {
            snprintf(err, cap, "ysp_screen: the trigger worker could not be pinned to CPU %d", s->trig_cpu - 1);
            return false;
        }
        s->trig_cores = 'N';
        s->trig_mask = (uint64_t)1 << ((s->trig_cpu - 1) & 63);
        return true;
    }
#if defined(_WIN32)
    /* Off the P-cores: there the display's vblank DPC took the CPU the
     * worker spun on, 50 to 400 us at the deadline (TRIGGERS in STATUS).
     * A hard mask, because Windows ran the worker on P-cores with E-core
     * CPU sets selected; a set of cores, not one, so a busy core does not
     * hold it. */
    if (s->trig_cpu == 0) {
        typedef BOOL (WINAPI *sel_fn)(HANDLE, const ULONG*, ULONG);
        HMODULE k = GetModuleHandleW(L"kernel32.dll");
        sel_fn sel = k ? (sel_fn)(void (*)(void))GetProcAddress(k, "SetThreadSelectedCpuSets") : NULL;
        DWORD_PTR m = yscr__ecore_mask();
        if (m && SetThreadAffinityMask(GetCurrentThread(), m)) {
            /* ysp/rt.h's P-core preference must not compete with the mask */
            if (sel) (void)sel(GetCurrentThread(), NULL, 0);
            s->trig_cores = 'E';
            s->trig_mask = (uint64_t)m;
        }
    }
#endif
    return true;
}
static int yscr__worker_start(yscr_screen* s) {
    yrt_worker_desc wd;
    memset(&wd, 0, sizeof wd);
    wd.on_start = yscr__worker_on_start;
    wd.start_ctx = s;
    wd.spin_ns = s->trig_spin;
    memset(&s->worker, 0, sizeof s->worker);
    return yrt_worker_open(&s->worker, &wd) ? 1 : 0;
}
static void yscr__worker_stop(yscr_screen* s) { yrt_worker_close(&s->worker); }
static void yscr__worker_arm(yscr_screen* s, int64_t t) {
    yrt_worker_submit(&s->worker, (int64_t)(t > 0 ? t : 0), yscr__trig_job, s);
}
#define YSCR__ARM(s, t)        yscr__worker_arm((s), (t))
#define YSCR__WORKER_START(s)  yscr__worker_start(s)
#define YSCR__WORKER_STOP(s)   yscr__worker_stop(s)
#elif !defined(YSCR__ARM)
#define YSCR__ARM(s, t)        ((void)(s), (void)(t))
#define YSCR__WORKER_START(s)  ((void)(s), 0)
#define YSCR__WORKER_STOP(s)   ((void)(s))
#endif

/* Under the lock: keep the worker armed no later than the earliest wake.
 * An earlier wake is enough: the worker then fires nothing and re-arms for
 * the real one itself, off the frame thread. spec is a wake to arm when no
 * job is armed (0 for none). */
static void yscr__trig_rearm_spec(yscr_screen* s, int64_t spec) {
    int64_t w = INT64_MAX;
    int i;
    for (i = 0; i < YSCR_MAX_JOBS; i++)
        if (s->job[i].state == YSCR__J_ARMED && s->job[i].wake < w) w = s->job[i].wake;
    if (w == INT64_MAX && spec > 0) w = spec;
    if (w != INT64_MAX && w < s->armed_wake) {
        YRT_ZONE(z_sub, "yscr.trigsubmit");
        s->armed_wake = w;
        YSCR__ARM(s, w);
        YRT_ZONE_END(z_sub);
    }
}
static void yscr__trig_rearm(yscr_screen* s) { yscr__trig_rearm_spec(s, 0); }

static void yscr__trig_set_count(yscr_screen* s, yscr__job* j, int64_t count) {
    j->count = count;
    j->deadline = yscr__time_of(s, count) + s->offset + s->trig[j->channel].offset_ns;
    j->wake = j->check ? j->deadline - YSCR__FENCE_GUARD_NS : j->deadline;
}

/* The worker's callback, and the test's: fire what is due. A job chosen
 * here is FIRING under the lock, so a move from the frame thread cannot
 * touch it; the callbacks run with the lock released. */
static void yscr__trig_run(yscr_screen* s, int64_t now, int flushed) {
    int idx[YSCR_MAX_JOBS], n = 0, i, k;
    yscr_trigger_info info[YSCR_MAX_JOBS];
    int64_t fired[YSCR_MAX_JOBS], woke = s->woke ? s->woke : now, t_lock, spec = 0;
    s->woke = 0;
    yscr__lock(s);
    t_lock = yscr__now() - now;
    s->armed_wake = INT64_MAX;
    for (i = 0; i < YSCR_MAX_JOBS; i++) {
        yscr__job* j = &s->job[i];
        if (j->state != YSCR__J_ARMED) continue;
        if (!flushed && j->wake > now) continue;
        if (j->check && !flushed) {
            uint64_t done = s->pr && s->pr->gpu_done ? s->pr->gpu_done(s->pr_ctx) : UINT64_MAX;
            if (done < j->pend_id) {   /* not finished: the frame will miss */
                j->count++;
                j->deadline += j->period;
                j->wake = j->deadline - YSCR__FENCE_GUARD_NS;
                j->flags |= (uint16_t)(YSCR_TRIG_MOVED | YSCR_TRIG_GPU_MOVED);
                continue;
            }
            j->check = 0;
            j->wake = j->deadline;
            if (j->wake > now) continue;
        }
        j->state = YSCR__J_FIRING;
        if (flushed) j->flags |= YSCR_TRIG_FLUSHED;
        k = n++;
        while (k > 0 && s->job[idx[k - 1]].deadline > j->deadline) { idx[k] = idx[k - 1]; k--; }
        idx[k] = i;
    }
    for (k = 0; k < n; k++) {
        const yscr__job* j = &s->job[idx[k]];
        info[k].deadline_ns = j->deadline;
        info[k].fired_ns = 0;
        info[k].woke_ns = woke;
        info[k].lock_ns = t_lock;
        info[k].frame = j->frame;
        info[k].code = j->code;
        info[k].channel = j->channel;
        info[k].flags = j->flags;
    }
    yscr__unlock(s);
    for (k = 0; k < n; k++) {
        const yscr_trigger_desc* t = &s->trig[info[k].channel];
        fired[k] = yscr__now();
        info[k].fired_ns = fired[k];
        if (t->fn) t->fn(t->ctx, &info[k]);
    }
    yscr__lock(s);
    for (k = 0; k < n; k++) {
        yscr__job* j = &s->job[idx[k]];
        j->fired = fired[k];
        j->state = YSCR__J_FIRED;
        if (!flushed && fired[k] - j->deadline > YSCR__WORKER_LATE_NS) j->flags |= YSCR_TRIG_WORKER_LATE;
        /* a flip trigger: the next frame's trigger is likely one period on */
        if (!flushed && j->pend_id) {
            int64_t w = j->deadline + j->period - YSCR__SPEC_EARLY_NS;
            if (s->trig_fence && s->pr && s->pr->gpu_done) w -= YSCR__FENCE_GUARD_NS;
            if (w > spec) spec = w;
        }
    }
    yscr__trig_rearm_spec(s, spec);
    yscr__unlock(s);
}

/* After the present returned: arm this frame's triggers. A present that
 * returned past the planned vblank's latch cannot be shown on it, so its
 * triggers go to the first vblank it can still make (MOVED). */
static void yscr__trig_arm_flip(yscr_screen* s, const yscr__pend* p) {
    int64_t c = p->planned_count, e;
    uint16_t moved = 0;
    int r, i;
    if (s->n_req < 1) return;
    e = yscr__count_at(s, p->t_ret + s->margin_ns) + s->show_depth;
    if (e > c) { c = e; moved = YSCR_TRIG_MOVED; }
    yscr__lock(s);
    for (r = 0; r < s->n_req; r++) {
        yscr__job* j = NULL;
        for (i = 0; i < YSCR_MAX_JOBS; i++) if (s->job[i].state == YSCR__J_FREE) { j = &s->job[i]; break; }
        if (!j) { s->trig_lost++; continue; }
        memset(j, 0, sizeof *j);
        j->state = YSCR__J_ARMED;
        j->channel = s->req_ch[r];
        j->code = s->req_code[r];
        j->pend_id = p->id;
        j->frame = p->rec.index;
        j->period = (int64_t)llround(s->period_f);
        j->flags = moved;
        j->check = s->trig_fence && s->pr->gpu_done != NULL;
        yscr__trig_set_count(s, j, c);
    }
    s->n_req = 0;
    yscr__trig_rearm(s);
    yscr__unlock(s);
}

/* Final jobs (fired or canceled, and their flip known) go to the ring and
 * free their slot. */
static void yscr__trig_emit(yscr_screen* s) {
    yscr__job out[YSCR_MAX_JOBS];
    int i, n = 0;
    if (!s->trig_on) return;
    yscr__lock(s);
    for (i = 0; i < YSCR_MAX_JOBS; i++) {
        yscr__job* j = &s->job[i];
        if ((j->state == YSCR__J_FIRED || j->state == YSCR__J_CANCELED) && j->flip_done) {
            out[n++] = *j;
            j->state = YSCR__J_FREE;
        }
    }
    yscr__unlock(s);
    for (i = 0; i < n; i++) {
        yrt_event ev;
        if (!s->ring) break;
        memset(&ev, 0, sizeof ev);
        ev.t_ns = (uint64_t)(out[i].fired ? out[i].fired : out[i].deadline);
        ev.source = (uint16_t)YRT_SRC_SCREEN;
        ev.kind = (uint16_t)YSCR_EV_TRIGGER;
        ev.aux = s->display_index;
        ev.u.i64[0] = out[i].deadline;
        ev.u.i64[1] = out[i].onset;
        ev.u.u32[4] = out[i].code;
        ev.u.u32[5] = (uint32_t)(out[i].frame & 0xFFFFFFFF);
        ev.u.u16[12] = out[i].channel;
        ev.u.u16[13] = out[i].flags;
        ev.u.i32[7] = out[i].mismatch;
        ev.u.i32[8] = out[i].fired ? (int32_t)yscr__sat32(out[i].fired - out[i].deadline) : 0;
        yscr__push(s, &ev);
    }
}

/* A flip's record is complete: settle its triggers against the vblank it
 * was shown on, then the after-flip callback. A trigger not fired yet moves
 * to that vblank; one already fired is a mismatch. */
static void yscr__trig_flip_done(yscr_screen* s, const yscr__pend* p, int64_t shown) {
    yscr_trigger_result res[YSCR_MAX_JOBS];
    const yscr_record* r = &p->rec;
    int i, n = 0, moved = 0;
    if (s->trig_on) {
        yscr__lock(s);
        for (i = 0; i < YSCR_MAX_JOBS; i++) {
            yscr__job* j = &s->job[i];
            if (j->state == YSCR__J_FREE || j->pend_id != p->id || j->flip_done) continue;
            j->flip_done = 1;
            if (r->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED)) {
                j->flags |= YSCR_TRIG_NOT_SHOWN;
                if (j->state == YSCR__J_ARMED) { j->state = YSCR__J_CANCELED; j->flags |= YSCR_TRIG_CANCELED; }
            } else {
                j->onset = r->onset;
                if (r->flags & YSCR_FLIP_ESTIMATED) {
                    j->flags |= YSCR_TRIG_ESTIMATED;
                } else if (shown != j->count) {
                    if (j->state == YSCR__J_ARMED) {
                        yscr__trig_set_count(s, j, shown);
                        j->flags |= YSCR_TRIG_MOVED;
                        moved = 1;
                    } else {
                        j->mismatch = (int32_t)(shown - j->count);
                        j->flags |= (uint16_t)(shown > j->count ? YSCR_TRIG_FIRED_EARLY : YSCR_TRIG_FIRED_LATE);
                    }
                }
            }
            res[n].deadline_ns = j->deadline;
            res[n].fired_ns = j->state == YSCR__J_FIRED ? j->fired : 0;
            res[n].onset_ns = (r->flags & (YSCR_FLIP_SKIPPED | YSCR_FLIP_CANCELED)) ? 0 : r->onset;
            res[n].frame = j->frame;
            res[n].code = j->code;
            res[n].channel = j->channel;
            res[n].flags = (uint16_t)(j->flags | ((j->state == YSCR__J_ARMED || j->state == YSCR__J_FIRING)
                                                  ? YSCR_TRIG_PENDING : 0));
            res[n].mismatch = j->mismatch;
            res[n].reserved_ = 0;
            n++;
        }
        if (moved) yscr__trig_rearm(s);
        yscr__unlock(s);
    }
    if (s->on_flip) s->on_flip(s->on_flip_ctx, r, res, n);
    yscr__trig_emit(s);
}

/* Present a few black frames at open, so the first begin() has a vblank
 * anchor and a measured depth, not a guess. */
static void yscr__warmup(yscr_screen* s) {
    int i;
    s->warming = 1;
    /* At least 6 frames, and on until three flips in a row agree with the
     * depth: a window that has just gone fullscreen is composed for a few
     * frames before it gets an overlay or independent flip. */
    for (i = 0; i < 40; i++) {
        /* a backend that holds a frame to its target learns its depth from
         * misses after open, so only the anchor and a steady path matter */
        if (i >= 6 && s->obs_streak >= 3 && (s->caps.native_target || s->last_obs == s->depth)) break;
        yscr_present_req req;
        yscr_vblank newest;
        int64_t now = yscr__now();
        newest.t_ns = 0;
        if (s->pr->acquire(s->pr_ctx, now + 200000000, &newest) < 0) break;
        yscr__drain(s);
        if (newest.t_ns && !s->have_anchor) yscr__anchor(s, newest.t_ns, newest.count, 0);
        yscr__clear_black(s);
        memset(&req, 0, sizeof req);
        req.present_id = ++s->next_id;
        req.hold = 1;
        {
            yscr__pend* p = &s->pend[i % YSCR__MAX_PEND];
            if (p->used) yscr__estimate(s, p);
            memset(p, 0, sizeof *p);
            p->used = 1;
            p->id = req.present_id;
            p->rec.index = -1 - i;
            p->rec.flags = YSCR_FLIP_PENDING;
            if (s->have_anchor) {
                p->count_at_present = yscr__count_at(s, yscr__now());
                p->planned_count = p->count_at_present + s->depth;
                p->asap = 1;
            } else {
                p->planned_count = 0;
            }
            req.target_count = s->have_anchor ? p->planned_count : 0;
        }
        if (s->pr->present(s->pr_ctx, &req) < 0) break;
    }
    /* Wait for the last statistics, as a frame loop would. */
    {
        int64_t end = yscr__now() + (int64_t)(4 * s->period_f) + 50000000;
        yscr_vblank newest;
        newest.t_ns = 0;
        if (s->pr->acquire(s->pr_ctx, end, &newest) == YSCR_OK) s->slot_held = 1;
        while (yscr__pending(s) > 0 && yscr__now() < end) {
            yscr__drain(s);
            if (yscr__pending(s) == 0) break;
            YSCR__SLEEP_UNTIL((int64_t)(yscr__now() + 200000), 0);
        }
    }
    for (i = 0; i < YSCR__MAX_PEND; i++) s->pend[i].used = 0;
    s->warming = 0;
    s->have_last = 0;
    memset(&s->last, 0, sizeof s->last);
    if (!s->have_anchor) {   /* the presenter gives no vblank times */
        s->vb_t = yscr__now();
        s->vb_count = 0;
        s->ref_t = s->vb_t;
        s->ref_count = 0;
        s->have_anchor = 1;
        s->anchor_guessed = 1;
        s->hw_onset_pr = s->caps.hw_onset;
        s->caps.hw_onset = false;
    }
    {   /* The depth at open: measured where a present shows at the first
         * vblank it can; the path's where the system holds it to its
         * target, since an on-time flip there shows only that the depth
         * was enough (DEPTH). */
        int32_t d = s->depth, k;
        /* A flip that waited behind the one before it shows "this depth or
         * less"; three such in a row gave 3 on the composed path (the video
         * worker, 3 of 9 windowed runs). So never more than the smallest
         * depth 2 of open's flips on this path showed. */
        for (k = 1; k < d && !s->caps.native_target && !s->depth_learn; k++)
            if (s->warm_seen[k] >= 2) { d = k; break; }
        if (s->caps.native_target && !s->depth_learn) d = yscr__path_depth(s, s->path);
        else if (!s->caps.native_target && s->path < YSCR__SLACK_PATHS) s->depth_of[s->path] = d;
        s->depth = 0;
        yscr__depth_set(s, d, s->depth_pin ? YSCR_DEPTH_PIN : YSCR_DEPTH_OPEN, yscr__now(), -1);
    }
}

/* The settle= token of the describe line (SETTLE). */
static void yscr__settle_token(const yscr_screen* s, char* b, size_t cap) {
    const char* mode = s->st_mode == YSCR_SETTLE_STRICT ? "strict" : s->st_mode == YSCR_SETTLE_WARN ? "warn" : "off";
    const char* src = s->st_src == YSCR_SETTLE_SRC_ENV ? ":env" : s->st_src == YSCR_SETTLE_SRC_DESC ? ":desc" : "";
    char why[64], hk[32] = "";
    if (s->hooked) snprintf(hk, sizeof hk, ",hook=%.3fs", (double)s->hook_ns * 1e-9);
    if (s->st_cond == YSCR_SETTLE_C_SPREAD && s->st_sd >= 0)
        snprintf(why, sizeof why, "spread,sd=%.1fus,mean%+.1fus", (double)s->st_sd * 1e-3, (double)s->st_mean * 1e-3);
    else if (s->st_cond == YSCR_SETTLE_C_SPREAD)
        snprintf(why, sizeof why, "spread,fewer-than-%d-intervals", YSCR__SETTLE_N);
    else
        snprintf(why, sizeof why, "%s,flip%d,%d/%d-clean", yscr__settle_cname[s->st_cond < 11 ? s->st_cond : 0],
                 (int)s->st_bad, (int)s->st_run, (int)s->st_need);
    switch (s->st_result) {
    case YSCR_SETTLED:
        snprintf(b, cap, "%.2fs(%d flips%s%s%s%s)", (double)s->st_ns * 1e-9, (int)s->st_flips,
                 s->st_src ? "," : "", s->st_src ? mode : "", src, hk);
        break;
    case YSCR_SETTLE_FAILED:
        snprintf(b, cap, "FAILED(%s,%s%s)", why, mode, src);
        break;
    case YSCR_SETTLE_ABORTED:
        snprintf(b, cap, "ABORTED(%.2fs)", (double)s->st_ns * 1e-9);
        break;
    case YSCR_SETTLE_SKIPPED:
        if (s->st_src == YSCR_SETTLE_SRC_ENV) snprintf(b, cap, "SKIPPED(env YSP_SETTLE=%s)", s->st_env);
        else if (s->st_src == YSCR_SETTLE_SRC_DESC) snprintf(b, cap, "SKIPPED(desc)");
        else snprintf(b, cap, "SKIPPED(%s)", s->backend == YSCR_BACKEND_SIM ? "sim" : "no-os-vblank-times");
        break;
    default:
        snprintf(b, cap, "none");
        break;
    }
}

/* The sentence for the operator (yscr_settle_check, and open()'s error). */
static void yscr__settle_message(const yscr_screen* s, char* b, size_t cap) {
    char tok[96];
    yscr__settle_token(s, tok, sizeof tok);
    if (s->st_result != YSCR_SETTLE_FAILED) {
        snprintf(b, cap, "settle=%s", tok);
    } else if (s->backend == YSCR_BACKEND_WEB) {
        snprintf(b, cap, "the browser's frame callbacks did not settle in %.1f s (warn): the last %d intervals had an "
                 "SD of %.1f us (limit 500), or a callback was skipped; the run goes on", (double)s->st_ns * 1e-9,
                 YSCR__SETTLE_N, (double)s->st_sd * 1e-3);
    } else if (s->st_cond == YSCR_SETTLE_C_SPREAD) {
        snprintf(b, cap, "the display did not settle in %.1f s (%s, %s): spread: the last %d vblank intervals had an SD of "
                 "%.1f us (limit %.0f) and a mean %+.1f us from the mode's period (limit %.0f)",
                 (double)s->st_max * 1e-9, s->st_window ? "window" : "fullscreen",
                 s->st_mode == YSCR_SETTLE_STRICT ? "strict" : "warn", YSCR__SETTLE_N, (double)s->st_sd * 1e-3,
                 YSCR__SETTLE_SD_NS * 1e-3, (double)s->st_mean * 1e-3, YSCR__SETTLE_MEAN_NS * 1e-3);
    } else {
        snprintf(b, cap, "the display did not settle in %.1f s (%s, %s): %s at present %d; %d of %d clean flips "
                 "in a row at the cap%s",
                 (double)s->st_max * 1e-9, s->st_window ? "window" : "fullscreen",
                 s->st_mode == YSCR_SETTLE_STRICT ? "strict" : "warn",
                 yscr__settle_cname[s->st_cond < 11 ? s->st_cond : 0], (int)s->st_bad, (int)s->st_run, (int)s->st_need,
                 /* COMPOSITION gives a covered window no statistic */
                 s->st_cond == YSCR_SETTLE_C_STATS || s->st_cond == YSCR_SETTLE_C_ANCHOR
                     ? " (is the window covered, or the program in the background?)" : "");
#if defined(YSCR__GLX)
        /* Xfwm4 kept SDL's fullscreen window composited: every frame a copy,
         * tier 3 (docs/screen.md, "A compositing manager") */
        if (s->backend == YSCR_BACKEND_GLX_OML && ((const yscr__glx*)(const void*)s->backend_mem)->composited &&
            !((const yscr__glx*)(const void*)s->backend_mem)->override) {
            size_t n = strlen(b);
            if (n < cap)
                snprintf(b + n, cap - n, " A compositing manager composites this window; "
                         "desc.x11_override_redirect asks it to leave the window alone.");
        }
#endif
    }
}

static void yscr__settle_push(yscr_screen* s) {
    yrt_event ev;
    memset(&ev, 0, sizeof ev);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_SETTLE;
    ev.aux = s->display_index;
    ev.u.u16[0] = (uint16_t)s->st_result;
    ev.u.u16[1] = (uint16_t)s->st_mode;
    ev.u.u16[2] = (uint16_t)s->st_src;
    ev.u.u16[3] = (uint16_t)s->st_cond;
    ev.u.i64[1] = s->st_ns;
    ev.u.u32[4] = (uint32_t)s->st_flips;
    ev.u.u32[5] = (uint32_t)s->st_run;
    ev.u.u32[6] = s->st_sd < 0 ? 0xFFFFFFFFu : (uint32_t)(s->st_sd > 0xFFFFFFFELL ? 0xFFFFFFFELL : s->st_sd);
    ev.u.i32[7] = (int32_t)(s->st_mean > INT32_MAX ? INT32_MAX : s->st_mean < -INT32_MAX ? -INT32_MAX : s->st_mean);
    ev.u.u32[8] = s->fg;
    ev.u.u32[9] = s->fg ? s->fg_mode : 0u;
    yscr__push(s, &ev);
}

/* Black frames after the warm-up until the start of the run has settled
 * (SETTLE): st_need clean flips in a row on one path and one depth, the
 * spread of the last 20 intervals, and the minimum time; or the cap. An
 * abort ends it at once and stays pending, so the caller's first begin()
 * reports it. Returns 0, or < 0 when the swap path failed. */
static int yscr__settle(yscr_screen* s) {
    yscr_frame f;
    int rc = 0, late = 0, late_acq = 0;
    s->settling = 1;
    s->index = -1;
    for (;;) {
        int64_t el = yscr__now() - s->st_t0;
        int spread = yscr__settle_spread(s);
        if (yscr__a_load(&yscr__ab.seq) != s->abort_seen) { s->st_result = YSCR_SETTLE_ABORTED; break; }
        if (s->st_run >= s->st_need && spread && el >= s->st_min) {
            s->st_result = YSCR_SETTLED;
            s->st_cond = YSCR_SETTLE_C_NONE;
            break;
        }
        if (el >= s->st_max) {
            /* The clock before the look (v0.24.2): the last look was the
             * drain in the last begin(), so a stall past st_max after it
             * failed a run that the flips in the stall settled (and a
             * strict open). A clock past st_max gets one more look. */
            if (!late) {
                yscr_vblank nv;
                late = 1;
                nv.t_ns = 0;
                if (!s->slot_held) {
                    late_acq = 1;
                    if (s->pr->acquire(s->pr_ctx, yscr__now() + (int64_t)(8 * s->period_f) + 200000000, &nv) == YSCR_OK)
                        s->slot_held = 1;
                }
                yscr__drain(s);
                continue;
            }
            s->st_result = YSCR_SETTLE_FAILED;
            if (s->st_run >= s->st_need) s->st_cond = YSCR_SETTLE_C_SPREAD;
            else if (!s->st_cond) s->st_cond = s->anchor_guessed ? YSCR_SETTLE_C_ANCHOR : YSCR_SETTLE_C_STATS;
            break;
        }
        rc = yscr_begin(s, &f);
        if (rc == YSCR_QUIT) { s->st_result = YSCR_SETTLE_ABORTED; rc = 0; break; }
        if (rc < 0) break;
        yscr__clear_black(s);
        rc = yscr_flip_at(s, f.onset, NULL);
        s->index = -1;
        if (rc < 0) break;
    }
    /* Hold a slot, as the warm-up does: after the last settle flip the bound
     * back buffer is the one just presented, and a draw into it before the
     * first begin() (ygfx_prime()) waited forever on COMPOSITION. Not
     * when the late look's wait timed out and a strict settle failed: a
     * second wait added its 8 periods and 200 ms to an open that fails
     * anyway. A WARN open goes on, so it still tries for the slot. */
    if (rc >= 0 && !s->slot_held &&
        !(late_acq && s->st_result == YSCR_SETTLE_FAILED && s->st_mode == YSCR_SETTLE_STRICT)) {
        yscr_vblank newest;
        newest.t_ns = 0;
        if (s->pr->acquire(s->pr_ctx, yscr__now() + (int64_t)(8 * s->period_f) + 200000000, &newest) == YSCR_OK)
            s->slot_held = 1;
    }
    s->settling = 0;
    s->index = 0;
    s->st_ns = yscr__now() - s->st_t0;
    s->st_flips = (int32_t)s->next_id;
    s->depth_changes = 0;   /* the describe line counts the run's */
    return rc < 0 ? rc : 0;
}

/* YSP_SETTLE, read once per open; 0 when unset. The core test replaces it. */
#ifndef YSCR__GETENV
static int yscr__getenv(const char* name, char* out, size_t cap) {
#if defined(_WIN32)
    DWORD n = GetEnvironmentVariableA(name, out, (DWORD)cap);
    if (n == 0 || n >= cap) { out[0] = 0; return n >= cap ? -1 : 0; }
    return 1;
#else
    const char* v = getenv(name);
    if (!v) { out[0] = 0; return 0; }
    if (strlen(v) >= cap) { out[0] = 0; return -1; }
    memcpy(out, v, strlen(v) + 1);
    return 1;
#endif
}
#define YSCR__GETENV(name, out, cap) yscr__getenv((name), (out), (cap))
#endif

/* desc.settle and its fields, YSP_SETTLE over them; the error, or NULL. */
static const char* yscr__settle_desc(yscr_screen* s, const yscr_desc* d) {
    int env, mode = d->settle;
    if (d->settle < 0 || d->settle > YSCR_SETTLE_OFF) return "ysp_screen: desc.settle must be a YSCR_SETTLE_* value";
    if (d->settle_flips < 0 || d->settle_flips > 64) return "ysp_screen: desc.settle_flips must be 0 (6) to 64";
    if (d->settle_max_ns < 0 || d->settle_max_ns > 60000000000LL || d->settle_min_ns > 60000000000LL)
        return "ysp_screen: desc.settle_max_ns must be 0 (the default) to 60 s, and settle_min_ns at most 60 s";
    if (d->foreground < 0 || d->foreground > YSCR_FOREGROUND_FORCE)
        return "ysp_screen: desc.foreground must be a YSCR_FOREGROUND_* value";
    s->fg_mode = (uint32_t)(d->foreground ? d->foreground : d->windowed ? YSCR_FOREGROUND_HONOR : YSCR_FOREGROUND_FORCE);
    s->st_src = d->settle ? YSCR_SETTLE_SRC_DESC : YSCR_SETTLE_SRC_DEFAULT;
    env = YSCR__GETENV("YSP_SETTLE", s->st_env, sizeof s->st_env);
    if (env) {
        if (env > 0 && !strcmp(s->st_env, "off")) mode = YSCR_SETTLE_OFF;
        else if (env > 0 && !strcmp(s->st_env, "warn")) mode = YSCR_SETTLE_WARN;
        else if (env > 0 && !strcmp(s->st_env, "strict")) mode = YSCR_SETTLE_STRICT;
        else return "ysp_screen: the environment variable YSP_SETTLE must be off, warn or strict";
        s->st_src = YSCR_SETTLE_SRC_ENV;
    }
    if (mode == YSCR_SETTLE_AUTO) mode = d->windowed ? YSCR_SETTLE_WARN : YSCR_SETTLE_STRICT;
    s->st_mode = (uint32_t)mode;
    s->st_window = d->windowed ? 1 : 0;
    s->st_tier = d->windowed ? YSCR_TIER_2 : YSCR_TIER_1;
    s->st_need = d->settle_flips ? d->settle_flips : 6;
    /* A window: the system moved one from the composed path to an overlay
     * plane 1.7 to 1.9 s after open under decode load (docs/video.md), so
     * 2.5 s. The cap: every fullscreen open with the window in front settled
     * by 0.8 s; a window's cap is 1.5 s past its minimum, above the slowest
     * window seen (2.95 s, covered at open). */
    s->st_min = d->settle_min_ns < 0 ? 0 : d->settle_min_ns ? d->settle_min_ns : d->windowed ? 2500000000LL : 0;
    s->st_max = d->settle_max_ns ? d->settle_max_ns : d->windowed ? 4000000000LL : 3000000000LL;
    if (mode != YSCR_SETTLE_OFF && s->st_min >= s->st_max)
        return "ysp_screen: the settle minimum must be below the cap (a window's minimum is 2.5 s, "
               "desc.settle_min_ns < 0 removes it)";
    return NULL;
}

#if !defined(YSCR_NO_SDL)
static void yscr__restamp_correlate(yscr_screen* s) {
    yrt_corr_desc d;
    yrt_corr c;
    memset(&d, 0, sizeof d);
    d.read = SDL_GetTicksNS;
    if (yrt_correlate(&d, &c) > 0 && (s->sdl_width == 0 || (uint64_t)c.width_ns <= 2 * s->sdl_width)) {
        s->sdl_rt = (int64_t)c.rt_ns;
        s->sdl_ticks = (int64_t)c.other;
        s->sdl_width = c.width_ns;
        yscr__a_store64(&yscr__ab.sdl_off, s->sdl_rt - s->sdl_ticks);
    }
    s->sdl_corr_t = yscr__now();
}

static uint32_t yscr__mods_of(SDL_Keymod m) {
    return ((m & SDL_KMOD_SHIFT) ? YSCR_MOD_SHIFT : 0u) | ((m & SDL_KMOD_CTRL) ? YSCR_MOD_CTRL : 0u) |
           ((m & SDL_KMOD_ALT) ? YSCR_MOD_ALT : 0u) | ((m & SDL_KMOD_GUI) ? YSCR_MOD_GUI : 0u);
}

/* SDL calls this as it queues each event, on the thread that queues it, so
 * the header sees every abort even when the caller reads the events before
 * begin(). It may run on SDL's raw-input thread: atomics only. */
static bool SDLCALL yscr__abort_watch(void* ud, SDL_Event* e) {
    int64_t t;
    int i;
    (void)ud;
    if (!e) return true;
    t = (int64_t)e->common.timestamp + yscr__a_load64(&yscr__ab.sdl_off);
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        if ((uint32_t)e->key.key == yscr__ab.key) {
            if (yscr__abort_edge(&yscr__ab.sdl_held, e->type == SDL_EVENT_KEY_DOWN) &&
                yscr__abort_key((uint32_t)e->key.key, yscr__mods_of(e->key.mod), t, YSCR__AB_SDL)) {
#if defined(YSCR__DXGI)
                if (yscr__wd.thread) yscr__win.post_thread(yscr__wd.tid, WM_APP, 0, 0);
#elif defined(YSCR__METAL)
                if (yscr__wd.have_thread && yscr__wd.loop) {
                    yscr__a_store(&yscr__wd.due, 1);
                    yscr__mx.CFRunLoopStop(yscr__wd.loop);
                }
#endif
            }
        } else if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && e->key.key == SDLK_F4 && (e->key.mod & SDL_KMOD_ALT)) {
            yscr__abort_push(YSCR_ABORT_ALT_F4, YSCR__AB_SDL, (uint32_t)e->key.key, yscr__mods_of(e->key.mod), t);
        }
        break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        for (i = 0; i < YSCR__SLOTS; i++)
            if (yscr__slot[i].s && yscr__slot[i].win == (uint32_t)e->window.windowID) {
                yscr__abort_push(YSCR_ABORT_CLOSE, YSCR__AB_SDL, 0, 0, t);
                break;
            }
        break;
    case SDL_EVENT_QUIT:
        yscr__abort_push(YSCR_ABORT_QUIT, YSCR__AB_SDL, 0, 0, t);
        break;
    default:
        break;
    }
    return true;
}
static int yscr__abort_windows;   /* open screens with a window: the watch's users */

/* The window icon: desc.icon_rgba, or the header's at 32 pixels with 16 and
 * 48 for other scales. SDL copies the surfaces. */
static const char* yscr__set_icon(yscr_screen* s, const yscr_desc* d) {
    SDL_Surface* base = NULL;
    int k, ok = 1;
    if (d->icon_sdl) return NULL;
    if (d->icon_rgba) {
        base = SDL_CreateSurfaceFrom(d->icon_w, d->icon_h, SDL_PIXELFORMAT_RGBA32, (void*)(uintptr_t)d->icon_rgba, d->icon_w * 4);
        ok = base != NULL;
    } else {
        SDL_Surface* alt[3] = { NULL, NULL, NULL };
        for (k = 0; k < 3; k++) {
            alt[k] = SDL_CreateSurface(yscr__icon_size[k][0], yscr__icon_size[k][0], SDL_PIXELFORMAT_RGBA32);
            ok = ok && alt[k] && yscr__icon_decode(k, (uint8_t*)alt[k]->pixels, alt[k]->pitch);
        }
        base = alt[1];
        if (ok) ok = SDL_AddSurfaceAlternateImage(base, alt[0]) && SDL_AddSurfaceAlternateImage(base, alt[2]);
        if (alt[0]) SDL_DestroySurface(alt[0]);
        if (alt[2]) SDL_DestroySurface(alt[2]);
    }
    if (ok) ok = SDL_SetWindowIcon(s->window, base);
    if (base) SDL_DestroySurface(base);
    return ok ? NULL : "the window icon";
}
#endif

/* desc.raw_mice at open: a window on Windows, no SDL relative mode on any
 * window (it would take the registration), then the process's reader. */
#if defined(YSCR__DXGI) && !defined(YSCR_NO_SDL)
/* 1 when any SDL window is in relative mouse mode. SDL's window list is
 * its main thread's (WINDOW THREAD). */
static void yscr__rel_any_cb(void* p) {
    int i, n = 0;
    SDL_Window** wins = SDL_GetWindows(&n);
    *(int*)p = 0;
    for (i = 0; wins && i < n; i++) if (SDL_GetWindowRelativeMouseMode(wins[i])) *(int*)p = 1;
    SDL_free(wins);
}
#endif

static const char* yscr__rm_open(yscr_screen* s) {
#if defined(YSCR__DXGI) && !defined(YSCR_NO_SDL)
    const char* why;
    int rel = 0;
    if (!s->window) return "desc.raw_mice needs a window";
    if (yscr__win_call(s, yscr__rel_any_cb, &rel) < 0) return "desc.raw_mice: the window thread did not answer";
    if (rel)
        return "desc.raw_mice: SDL relative mouse mode is on for a window; both read mice through one "
               "Raw Input registration";
    why = yscr__rm_start();
    if (why) return why;
    s->raw_mice = 1;
    s->rm_state = 0;
    yscr__rm_log(s, YSCR_RAW_MICE_ON);
    return NULL;
#elif defined(YSCR__GLX)
    /* evdev, not X: SDL's relative mode takes nothing from it, so there is
     * no registration to guard */
    const char* why;
    if (!s->window || s->backend != YSCR_BACKEND_GLX_OML) return "desc.raw_mice needs a window (Windows, or Linux X11 on GLX_OML)";
    why = yscr__lm_start();
    if (why) return why;
    s->raw_mice = 1;
    s->rm_state = 0;
    yscr__rm_log(s, YSCR_RAW_MICE_ON);
    return NULL;
#elif defined(YSCR__METAL)
    /* SDL's relative mode on macOS reads NSEvent deltas, not the HID
     * manager, so the two do not take each other's mice: no guard */
    const char* why;
    if (!s->window) return "desc.raw_mice needs a window";
    if (s->backend != YSCR_BACKEND_METAL) return "desc.raw_mice on macOS needs BACKEND_METAL";
    why = yscr__rm_start(((const yscr__mtl*)(const void*)s->backend_mem)->mach_off);
    if (why) return why;
    s->raw_mice = 1;
    s->rm_state = 0;
    s->rm_frames = -1;
    yscr__rm_devices(s, &s->rm_frames, YSCR_DEV_PRESENT);
    yscr__rm_log(s, YSCR_RAW_MICE_ON);
    return NULL;
#else
#if defined(YSCR__DXGI)
    (void)&yscr__rm_start; (void)&yscr__rm_check_registered; (void)&yscr__rm_request;
#endif
    (void)s;
    return "desc.raw_mice is for Windows, macOS (METAL) and Linux X11 (GLX_OML), with a window";
#endif
}

/* Once a frame (begin()): the registration guard (INPUT, "Raw mice"). Relative
 * mode is read every frame (23 ns measured); the registration (0.4 to 11
 * us measured, GetRegisteredRawInputDevices) when relative mode changes
 * and every 30th frame, which also catches other code taking the mice. */
static void yscr__rm_check(yscr_screen* s) {
#if defined(YSCR__DXGI) && !defined(YSCR_NO_SDL)
    int rel = s->window && SDL_GetWindowRelativeMouseMode(s->window) ? 1 : 0;
    int act, due = rel != s->rm_rel || ++s->rm_frames >= 30;
    s->rm_rel = rel;
    if (!due) return;
    s->rm_frames = 0;
    act = yscr__rm_guard(&s->rm_state, rel, rel ? 1 : yscr__rm_check_registered());
    if (act == (int)YSCR_RAW_MICE_REGISTERED) yscr__rm_request();
    if (act) yscr__rm_log(s, (uint32_t)act);
#elif defined(YSCR__GLX) && !defined(YRT_NO_THREADS)
    /* the reader drops reports while no window of this process has the
     * keyboard focus (23 ns a frame on Windows' relative-mode read; this
     * is SDL's own variable) */
    yscr__a_store(&yscr__lm.focused, SDL_GetKeyboardFocus() != NULL);
    (void)&yscr__rm_guard; (void)&yscr__mouse_decode;
    (void)s;
#elif defined(YSCR__METAL)
    /* rm_frames holds the reader's device generation logged (one int read
     * a frame); the guard and the decoder are Windows' */
    yscr__rm_devices(s, &s->rm_frames, YSCR_DEV_ADDED);
    (void)&yscr__rm_guard; (void)&yscr__mouse_decode;
#else
    /* the reader and its guard run on Windows with SDL only; the core
     * test calls these directly */
    (void)&yscr__rm_guard; (void)&yscr__mouse_decode; (void)&yscr__rm_log;
    (void)s;
#endif
}

/* desc.on_context (CONTEXT HOOK), before the warm-up: the caller submits
 * work that runs on other threads (ANGLE's compiles) while open() settles;
 * before the warm-up it had 0.2 s more (measured, docs/screen.md). The
 * hook's own time is added to the cap, so a slow hook cannot fail
 * settling; the minimum stays from the open() call, as the window's move
 * to an overlay counts from its creation. */
static void yscr__context_hook(yscr_screen* s, const yscr_desc* desc) {
    int64_t t;
    if (!desc->on_context) return;
    t = yscr__now();
    desc->on_context(desc->on_context_ctx, s);
    s->hook_ns = yscr__now() - t;
    s->hooked = 1;
    s->st_max += s->hook_ns;
    /* settle frames clear the back buffer: the hook may have bound a target */
    if (s->gl[YSCR__GL_BINDFRAMEBUFFER])
        ((yscr__glBindFramebuffer_fn)s->gl[YSCR__GL_BINDFRAMEBUFFER])(YSCR__GL_DRAW_FRAMEBUFFER, 0);
}

#if !defined(YSCR_NO_SDL)
/* What the window part of close() needs, taken from the screen by value, so
 * close() can return while the window thread still runs it (WINDOW THREAD:
 * close must not hang the host). */
typedef struct yscr__wclose {
    SDL_Window* window;
    void*       icon[2];
    void*       pads[YSCR__MAX_PADS];
    int32_t     cursor_hidden, gamepad, video, on_wt;
    int32_t     kept;       /* out: 1 SDL kept up, the gate's wait ran out   */
    uint32_t    held;       /* the display entry open() held */
} yscr__wclose;

static void yscr__wclose_take(yscr_screen* s, yscr__wclose* c) {
    int k;
    memset(c, 0, sizeof *c);
    c->window = s->window;
    for (k = 0; k < 2; k++) { c->icon[k] = s->win_icon[k]; s->win_icon[k] = NULL; }
    for (k = 0; k < YSCR__MAX_PADS; k++) { c->pads[k] = s->pads[k]; s->pads[k] = NULL; }
    c->cursor_hidden = s->cursor_hidden;
    c->gamepad = s->sdl_gamepad;
    c->video = s->sdl_video;
    c->on_wt = s->wt;
    c->held = s->disp_held;
    s->sdl_gamepad = 0;
    s->disp_held = 0;
}

/* The window part of close(), on the thread that made the window. */
static void yscr__window_close(void* p) {
    yscr__wclose* c = (yscr__wclose*)p;
    int k;
    /* first, before any call that can hang: a close the window thread
     * took and did not finish then still lets go of the entry */
    yscr__known_release(c->held);   /* the mode switch ends with the window */
    if (c->cursor_hidden) SDL_ShowCursor();
#if defined(YSCR__WEB)
    if (c->window) {   /* the page leaves its fullscreen itself */
        yscr__web_fs_hold(1);
        SDL_DestroyWindow(c->window);
        yscr__web_fs_hold(0);
    }
#else
    if (c->window) SDL_DestroyWindow(c->window);
#endif
#if defined(YSCR__DXGI)
    /* after the window that showed them */
    for (k = 0; k < 2; k++) if (c->icon[k] && yscr__win.destroy_icon) yscr__win.destroy_icon((HICON)c->icon[k]);
#endif
    if (c->gamepad) {
        for (k = 0; k < YSCR__MAX_PADS; k++) if (c->pads[k]) SDL_CloseGamepad((SDL_Gamepad*)c->pads[k]);
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
    if (c->video) {
        /* no producer inside SDL as it quits; else SDL stays up */
        if (yscr__in_close()) yscr__video_down();
        else c->kept = 1;
    }
    (void)k;
}
#endif

#if !defined(YSCR_NO_SDL)
/* The window part of open(): on the window thread when there is one
 * (WINDOW THREAD), else on the caller's. A failure leaves the message in
 * s->error; the caller closes, never this function, which may run on the
 * thread that close() would wait for. */
static bool yscr__window_open(yscr_screen* s, const yscr_desc* desc, yscr_mode* want, yscr_presenter_open* in) {
    SDL_DisplayID id;
    int why;
    const SDL_DisplayMode* dm;
    SDL_DisplayMode match;
    bool explicit_mode = desc->mode.w || desc->mode.h || desc->mode.refresh_num;
    SDL_PropertiesID props;
    /* The raw-input keyboard: stamped when Raw Input delivers the key,
     * not with the message time, which counts in the system tick and was
     * measured up to 15.7 ms early. Default priority, so a caller's own
     * setting of the hint wins. */
    SDL_SetHintWithPriority(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1", SDL_HINT_DEFAULT);
    /* SDL would turn Alt+F4 into a close request; the header reports it
     * as its own reason (ABORT). */
    SDL_SetHintWithPriority(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0", SDL_HINT_DEFAULT);
    /* GLX draws into SDL's X window; SDL 3 may pick Wayland when both
     * run. Default priority, so the caller's setting wins (and open()
     * then says which driver SDL took). */
    if (s->backend == YSCR_BACKEND_GLX_OML) SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "x11", SDL_HINT_DEFAULT);
#if defined(YSCR__GLX)
    /* SDL 3 opens $DISPLAY and puts every window on its screen
     * (measured: a display of the other X screen still got a window on
     * the default one); naming ":0.1" there before SDL's video starts
     * is what puts the window, its events and mode switches on screen 1 */
    if (desc->x_display && desc->x_display[0]) {
        const char* cur = getenv("DISPLAY");
        if (SDL_WasInit(SDL_INIT_VIDEO) && !(cur && strcmp(cur, desc->x_display) == 0)) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: desc.x_display %s: SDL's video is already up on "
                            "%s; SDL 3 drives one X screen per process", desc->x_display, cur ? cur : "(unset)");
            return false;
        }
        setenv("DISPLAY", desc->x_display, 1);
    }
#endif
    if (!yscr__video_up()) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: SDL video: %s", SDL_GetError());
        return false;
    }
    s->sdl_video = 1;
    /* the input bridge's doorbell, once per process: SDL never reuses a
     * registered number, also after its quit (SDL 3.4.18's counter is not
     * reset), so the type stays valid; the gate (yscr__in_up()) says
     * whether SDL is up */
    if (!yscr__in.type) {
        Uint32 type = SDL_RegisterEvents(1);
        if (type) yscr__in.type = type;
    }
    yscr__in_up();
    if (desc->gamepads) {
        int k, n_pads = 0;
        SDL_JoystickID* ids;
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: SDL gamepads: %s", SDL_GetError());
            return false;
        }
        s->sdl_gamepad = 1;
        ids = SDL_GetGamepads(&n_pads);
        for (k = 0; ids && k < n_pads; k++) yscr__pad_open(s, ids[k]);
        SDL_free(ids);
    }
    id = yscr__display_id(desc->display, &why);
    if (why) {   /* SDL's message would say "Invalid display", not what to do */
        yscr__display_why(desc->display, why, s->error, sizeof s->error);
        return false;
    }
#if defined(YSCR__GLX)
    if (s->backend == YSCR_BACKEND_GLX_OML && !yscr__glx_display(s, desc->display, &id)) return false;
#endif
    in->display = (uint32_t)id;   /* SDL's id now: a presenter may call SDL with it */
    /* a list's match of the display now, before a mode switch moves its
     * bounds, so that the window's display keeps the id (0 and a current
     * SDL id included; review of 803ad466) */
    (void)yscr__display_given(id);
    s->disp_held = yscr__known_hold((uint32_t)id);
    YSCR__TEST_DISPLAY_LISTED(id);
    dm = SDL_GetDesktopDisplayMode(id);
    if (!dm) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: display %u: %s", (unsigned)desc->display, SDL_GetError());
        return false;
    }
    match = *dm;
    if (explicit_mode) {
        /* An exact listed mode or nothing: no implicit conversion. */
        int i, n = 0, found = 0;
        SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(id, &n);
        for (i = 0; modes && i < n; i++) {
            const SDL_DisplayMode* m = modes[i];
            if ((desc->mode.w && m->w != desc->mode.w) || (desc->mode.h && m->h != desc->mode.h)) continue;
            if (desc->mode.refresh_num &&
                (int64_t)m->refresh_rate_numerator * (desc->mode.refresh_den ? desc->mode.refresh_den : 1) !=
                (int64_t)desc->mode.refresh_num * m->refresh_rate_denominator) continue;
            match = *m; found = 1; break;
        }
        SDL_free(modes);
        if (!found) {
            yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.mode is not a mode of this display "
                         "(yscr_modes lists them)");
            return false;
        }
    }
#if defined(YSCR__DXGI)
    yscr__win_load();   /* the window a forced raise gives the foreground back to */
    s->fg_prev = yscr__win.foreground ? (void*)yscr__win.foreground() : NULL;
#endif
#if defined(YSCR__WEB)
    /* A page goes fullscreen only from a user gesture (a button), so
     * the header never asks: a "fullscreen" screen is a canvas the size
     * of the page's viewport at open, which the page may have made
     * fullscreen before (BACKENDS, WEB). */
    if (!desc->windowed) {
        match.w = yscr__web_query(4);
        match.h = yscr__web_query(5);
    }
#endif
    props = SDL_CreateProperties();
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, "ysp_screen");
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, (Sint64)SDL_WINDOWPOS_CENTERED_DISPLAY(id));
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, (Sint64)SDL_WINDOWPOS_CENTERED_DISPLAY(id));
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER,
                          desc->windowed ? (desc->window_w ? desc->window_w : 800) : match.w);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER,
                          desc->windowed ? (desc->window_h ? desc->window_h : 600) : match.h);
#if defined(YSCR__WEB)
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, false);
#else
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, !desc->windowed);
#endif
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
#if defined(YSCR__METAL)
    /* the header makes the window's CAMetalLayer (BACKENDS, METAL) */
    if (s->backend == YSCR_BACKEND_METAL) SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_METAL_BOOLEAN, true);
#endif
#if defined(YSCR__WEB)
    yscr__web_fs_hold(1);
    s->window = SDL_CreateWindowWithProperties(props);
    yscr__web_fs_hold(0);
    /* SDL's visibility handler re-applies the window's flags when the
     * page is shown again, which leaves the page's fullscreen; the
     * header has its own listener (yscr__web_query) */
    if (s->window) emscripten_set_visibilitychange_callback(NULL, 0, NULL);
#else
    {   /* SDL's hint is process-wide: set for this window only, then
         * put back, so an operator window made later is managed */
        char or_prev[16] = "";
        const char* h;
        int or_set = s->backend == YSCR_BACKEND_GLX_OML && desc->x11_override_redirect, had = 0;
        if (or_set) {
            h = SDL_GetHint(SDL_HINT_X11_FORCE_OVERRIDE_REDIRECT);
            if (h) { yscr__copy(or_prev, sizeof or_prev, h); had = 1; }
            SDL_SetHint(SDL_HINT_X11_FORCE_OVERRIDE_REDIRECT, "1");
        }
        s->window = SDL_CreateWindowWithProperties(props);
        if (or_set) {
            if (had) SDL_SetHint(SDL_HINT_X11_FORCE_OVERRIDE_REDIRECT, or_prev);
            else SDL_ResetHint(SDL_HINT_X11_FORCE_OVERRIDE_REDIRECT);
        }
    }
#endif
    SDL_DestroyProperties(props);
    if (!s->window) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: window: %s", SDL_GetError());
        return false;
    }
    if (!desc->windowed && explicit_mode &&
        (match.w != dm->w || match.h != dm->h || match.refresh_rate_numerator != dm->refresh_rate_numerator)) {
#if defined(YSCR__GLX)
        /* the X server keeps a switched mode after the process dies
         * (measured): a snapshot for exit() and the panic */
        if (s->backend == YSCR_BACKEND_GLX_OML && yscr__x_load()) {
            void* xd = SDL_GetPointerProperty(SDL_GetWindowProperties(s->window), SDL_PROP_WINDOW_X11_DISPLAY_POINTER, NULL);
            yscr__xm_take(s, xd ? yscr__x.DisplayString(xd) : NULL);
        }
#endif
        if (!SDL_SetWindowFullscreenMode(s->window, &match)) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: mode switch: %s", SDL_GetError());
            return false;
        }
    }
    {
        const char* e = yscr__set_icon(s, desc);
        if (e) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s: %s", e, SDL_GetError());
            return false;
        }
#if defined(YSCR__DXGI)
        if (!desc->icon_sdl && !desc->icon_rgba) {
            s->hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(s->window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
            yscr__win_icons(s);
        }
#endif
    }
    /* windowed too: the display check below reads the window's place from
     * the X server, and an unmapped window has none yet */
    SDL_SyncWindow(s->window);
    SDL_RaiseWindow(s->window);
    /* the display the window is on, for describe and the data: a window
     * manager may put a window elsewhere than asked, and an id says
     * nothing on the next run */
    {
        SDL_DisplayID on = SDL_GetDisplayForWindow(s->window);
#if defined(YSCR__GLX)
        char xd[sizeof s->disp.x_display] = "";
        if (s->backend == YSCR_BACKEND_GLX_OML) on = yscr__glx_window_display(s->window, id, xd, sizeof xd);
#endif
        yscr__display_info_of(on, &s->disp);
#if defined(YSCR__GLX)
        memcpy(s->disp.x_display, xd, sizeof xd);
#endif
        /* the id yscr_displays() gives the display (DISPLAY IDS), so that
         * the two compare, and so that it names the display after close */
        if (on) s->disp.id = yscr__display_given(on);
        if (on != id) {
            yscr_display_info a;
            yscr__display_info_of(id, &a);
            a.id = yscr__display_given(id);
            if (!desc->windowed) {
                yscr__set_error(s->error, sizeof s->error, "ysp_screen: the window is on display %u ('%s' at %d,%d "
                                "%dx%d), not on the display asked for, %u ('%s' at %d,%d %dx%d)", (unsigned)s->disp.id,
                                s->disp.name, (int)s->disp.x, (int)s->disp.y, (int)s->disp.w, (int)s->disp.h,
                                (unsigned)a.id, a.name, (int)a.x, (int)a.y, (int)a.w, (int)a.h);
                return false;
            }
            s->disp_other = 1;   /* a window: said in describe, not refused */
        }
    }
    /* SDL routes keys through the message path while text input runs. */
    SDL_StopTextInput(s->window);
    if (!desc->windowed && !desc->show_cursor) { SDL_HideCursor(); s->cursor_hidden = 1; }
    {   /* the mode obtained, from the OS, not from the request */
        const SDL_DisplayMode* got = desc->windowed ? SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(s->window))
                                                    : SDL_GetWindowFullscreenMode(s->window);
        if (!got) got = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(s->window));
        if (got) yscr__mode_from_sdl(got, want);
        {
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(s->window, &pw, &ph);
            want->w = pw; want->h = ph;
        }
    }
    in->window = s->window;
    yscr__restamp_correlate(s);
    s->hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(s->window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    yscr__slot_take(s, (uint32_t)SDL_GetWindowID(s->window));
    if (s->abort_slot && yscr__abort_windows++ == 0 && !SDL_AddEventWatch(yscr__abort_watch, NULL)) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: SDL_AddEventWatch: %s", SDL_GetError());
        return false;
    }
    return true;
}
#endif

/* Runs fn(ctx) on the thread that owns the screen's window (WINDOW THREAD). */
static int yscr__win_call(yscr_screen* s, yscr_window_fn fn, void* ctx) {
#if defined(YSCR__WT)
    if (s && s->wt) return yscr__wt_run(fn, ctx, 0);
#else
    (void)s;
#endif
    fn(ctx);
    return YSCR_OK;
}

#if !defined(YSCR_NO_SDL)
typedef struct { yscr_screen* s; const yscr_desc* d; yscr_mode* want; yscr_presenter_open* in; bool ok; } yscr__wopen;

static void yscr__window_open_cb(void* p) {
    yscr__wopen* w = (yscr__wopen*)p;
    w->ok = yscr__window_open(w->s, w->d, w->want, w->in);
#if defined(YSCR__WT)
    if (yscr__wt_on_thread()) {   /* what the thread's loop and a release need */
        yscr_screen* s = w->s;
        int i;
        if (s->sdl_video) InterlockedIncrement(&yscr__wt.video);
        if (s->sdl_gamepad) InterlockedIncrement(&yscr__wt.pads);
        for (i = 0; s->window && i < YSCR__SLOTS; i++)
            if (!yscr__wt.wins[i]) { yscr__wt.wins[i] = s->window; break; }
    }
#endif
}

/* The window part of close(), as a command: on the window thread it also
 * takes the window off the thread's lists. */
static void yscr__window_close_cb(void* p) {
#if defined(YSCR__WT)
    yscr__wclose* c = (yscr__wclose*)p;
    if (yscr__wt_on_thread()) {
        int i;
        for (i = 0; c->window && i < YSCR__SLOTS; i++) if (yscr__wt.wins[i] == c->window) yscr__wt.wins[i] = NULL;
        if (c->gamepad) InterlockedDecrement(&yscr__wt.pads);
        if (c->video) InterlockedDecrement(&yscr__wt.video);
    }
#endif
    yscr__window_close(p);
}

/* open()'s window: the window thread's mode, the thread for the first
 * screen that uses it, and the window, made there or here. NULL, or why
 * not (s->error may hold SDL's message already). */
static const char* yscr__wt_open(yscr_screen* s, const yscr_desc* desc, yscr_mode* want, yscr_presenter_open* in) {
    yscr__wopen w;
    const char* e;
    int native = s->backend == YSCR_BACKEND_DXGI_FLIP || s->backend == YSCR_BACKEND_COMPOSITION;
    int avail = 0, elsewhere;
#if defined(YSCR__WT)
    avail = 1;
#endif
    if (yscr__a_load(&yscr__released) && yscr__wt_mode_users > 0)
        return "the panic released the display (PANIC): close every screen before the next open";
    elsewhere = yscr__wt_mode_users == 0 && SDL_WasInit(SDL_INIT_VIDEO) != 0
              ? (yscr__a_load(&yscr__in.keep) ? 2 : 1) : 0;
    s->wt_mode = yscr__wt_decide(desc->window_thread, native, avail, yscr__wt_mode_users ? yscr__wt_mode_now : 0,
                                 elsewhere, &s->wt_why, &e);
    if (e) return e;
    yscr__wt_mode_now = s->wt_mode;
    yscr__wt_mode_users++;
    s->wt_user = 1;
    w.s = s; w.d = desc; w.want = want; w.in = in; w.ok = false;
#if defined(YSCR__WT)
    if (s->wt_mode == YSCR_WINDOW_THREAD_ON) {
        e = yscr__wt_acquire();
        if (e) return e;
        s->wt = 1;
        if (yscr__wt_run(yscr__window_open_cb, &w, 0) < 0) return "window thread: it took no command in 5 s";
        return w.ok ? NULL : "the window";
    }
#endif
    yscr__window_open_cb(&w);
    return w.ok ? NULL : "the window";
}

/* close()'s window, on the thread that made it. With the window thread
 * close() waits at most 5 s for the command to be taken and 5 s for it to
 * run, then returns with the thread left behind: close must not hang the
 * host (a driver call that never returns). The command works on a copy,
 * so the screen may be freed while it runs. */
static void yscr__wt_close(yscr_screen* s) {
    yscr__wclose c;
    yscr__wclose_take(s, &c);
#if defined(YSCR__WT)
    if (s->wt) {
        static yscr__wclose held;   /* one close at a time (MEMORY AND THREADS) */
        int rc = YSCR_ERR_LOST;
        if (!yscr__wt.stuck) {
            held = c;
            rc = yscr__wt_run(yscr__window_close_cb, &held, YSCR__WT_CLOSE_MS);
        }
        /* the command never ran (a thread stuck before, or not taken in
         * 5 s): its first step, the entry's release, here; else the
         * entry stayed held for the process */
        if (rc == YSCR_ERR_LOST || (rc == YSCR_ERR_TIMEOUT && !yscr__wt.stuck)) yscr__known_release(c.held);
        if (rc < 0)
            yscr__copy(s->error, sizeof s->error, "ysp_screen: close: the window thread did not answer in 5 s; "
                       "its window stays until the process ends");
        else c.kept = held.kept;
        yscr__wt_release();
        s->wt = 0;
    } else
#endif
    yscr__window_close_cb(&c);
    /* after an earlier message (a failed open's reason, a refused close),
     * not instead of it */
    if (c.kept) {
        size_t n = strlen(s->error);
        if (!n)
            yscr__copy(s->error, sizeof s->error,
                       "ysp_screen: close: a push into the input bridge was still inside SDL after 1 s; SDL's video "
                       "stays up until the process ends (yscr_input_stats.sdl_kept)");
        else
            yscr__copy(s->error + n, sizeof s->error - n, "; then close: a push still inside SDL after 1 s kept "
                       "SDL's video up (yscr_input_stats.sdl_kept)");
    }
    if (s->wt_user) {
        s->wt_user = 0;
        if (--yscr__wt_mode_users == 0) {
            yscr__wt_mode_now = 0;
            yscr__a_store(&yscr__released, 0);   /* the next open is a new session (macOS's release) */
        }
    }
}

static void yscr__fg_cb(void* p) { yscr_screen* s = (yscr_screen*)p; s->fg = YSCR__FOREGROUND(s); }
static void yscr__devices_cb(void* p) { yscr__devices_at_open((yscr_screen*)p); }
#endif

YSCR_API bool yscr_open(yscr_screen* s, const yscr_desc* desc) {
    yscr_presenter_open in;
    yscr_mode want;
    int rc, hw_onset;
    int64_t t_open = yscr__now();
    if (!s) return false;
    if (s->open) { yscr__copy(s->error, sizeof s->error, "ysp_screen: already open"); return false; }
    memset(s, 0, sizeof *s);
    s->st_t0 = t_open;
    if (!desc) { yscr__copy(s->error, sizeof s->error, "ysp_screen: NULL desc"); return false; }
    if (yscr__in_refuse()) {   /* its failure would close there */
        yscr__copy(s->error, sizeof s->error, "ysp_screen: open: refused inside an SDL event watch run by a push "
                   "(unsupported)");
        return false;
    }
    {
        const char* e = yscr__settle_desc(s, desc);
        if (e) { yscr__copy(s->error, sizeof s->error, e); return false; }
    }
    if (desc->vrr) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: variable refresh is refused until the panel "
                     "has passed the photodiode interval sweep and the luminance-versus-interval sweep");
        return false;
    }
    if (!(desc->lead == 0 || desc->lead == YSCR_LEAD_NONE || (desc->lead > 0 && desc->lead < 1))) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.lead must be 0, in (0, 1) or YSCR_LEAD_NONE");
        return false;
    }
    if (desc->depth < 0 || desc->depth > 8 || (desc->depth && desc->depth_learn)) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.depth must be 0 (from the path) or 1 to 8, "
                     "and not set with desc.depth_learn");
        return false;
    }
    if (desc->min_tier < 0 || desc->min_tier > YSCR_TIER_3) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.min_tier must be 0 (off) or 1 to 3");
        return false;
    }
    if (desc->patch.size < 0 || desc->patch.corner < 0 || desc->patch.corner > 3 ||
        desc->sim_period_ns < 0 || desc->window_w < 0 || desc->window_h < 0) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: a negative size, period or corner in desc");
        return false;
    }
    if (desc->icon_rgba && (desc->icon_w < 1 || desc->icon_w > 256 || desc->icon_h < 1 || desc->icon_h > 256)) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.icon_w and icon_h must be 1 to 256 with desc.icon_rgba");
        return false;
    }
    if (desc->panic && (desc->panic_presses < 0 || desc->panic_window_ns < 0 || desc->panic_grace_ns < 0)) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: a negative desc.panic_presses, panic_window_ns or panic_grace_ns");
        return false;
    }
    if (desc->key_dedup_ns > 1000000000) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.key_dedup_ns must be at most 1 s (< 0 turns the key filter off)");
        return false;
    }
    if (desc->window_thread < YSCR_WINDOW_THREAD_AUTO || desc->window_thread > YSCR_WINDOW_THREAD_OFF) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.window_thread must be 0 (AUTO), 1 (ON) or 2 (OFF)");
        return false;
    }
    if (desc->panic && desc->abort_keys.off) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.panic needs the abort combination (desc.abort_keys.off is set)");
        return false;
    }
    if (desc->panic && !yscr__vk_known(desc->abort_keys.key ? desc->abort_keys.key : YSCR_KEY_ESCAPE)) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.panic takes Esc, F1 to F12, a letter or a digit "
                     "as desc.abort_keys.key");
        return false;
    }
#if !defined(YSCR__WEB)
    (void)&yscr__web_shown; (void)&yscr__web_steady;   /* the core test calls them */
#endif
#if defined(YSCR_NO_SDL)
    (void)&yscr__known_ids; (void)&yscr__known_resolve; (void)&yscr__known_why;   /* the core test calls them */
    (void)&yscr__known_hold; (void)&yscr__known_release;
#endif
#if !defined(YSCR__METAL)
    (void)&yscr__mtl_target; (void)&yscr__mtl_vblank; (void)&yscr__mtl_period;   /* the core test calls them */
    (void)&yscr__mtl_pixel; (void)&yscr__mtl_code_of; (void)&yscr__mtl_kind_name;
    (void)&yscr__mtl_variable; (void)&yscr__mtl_vrr_message; (void)&yscr__mtl_link_period;
    (void)&yscr__nsm_pick; (void)&yscr__nsm_ns_class;
    (void)&yscr__kvk_of; (void)&yscr__scancode_us; (void)&yscr__cg_mods; (void)&yscr__table_identity;
    (void)&yscr__mac_risk; (void)&yscr__hid_add; (void)&yscr__hid_flush; (void)&yscr__hid_stale;
    (void)&yscr__hid_empty;
#endif
#if !defined(YSCR__DXGI) && !defined(YSCR__METAL)
    (void)&yscr__panic_records;   /* the core test calls it */
#endif
    if (desc->color_depth != 0 && desc->color_depth != 8 && desc->color_depth != 10) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.color_depth must be 0, 8 or 10");
        return false;
    }
    s->backend = desc->backend;
    s->auto_pick = YSCR_AUTO_NAMED;
    if (s->backend == YSCR_BACKEND_AUTO) {
#if defined(YSCR__DXGI)
        /* COMPOSITION, decided 2026-10-09 on the 10-minute runs (BACKENDS,
         * docs/screen.md "AUTO"); DXGI_FLIP where it does not open */
        s->backend = YSCR_BACKEND_COMPOSITION;
        s->auto_pick = YSCR_AUTO_COMPOSITION;
#elif defined(YSCR__WEB)
        s->backend = YSCR_BACKEND_WEB;
#elif defined(YSCR__GLX)
        {   /* an X session; XWayland under a Wayland session was not measured */
            const char* dsp = getenv("DISPLAY");
            const char* st = getenv("XDG_SESSION_TYPE");
            if (dsp && dsp[0] && !(st && strcmp(st, "wayland") == 0)) s->backend = YSCR_BACKEND_GLX_OML;
        }
        if (s->backend == YSCR_BACKEND_AUTO) {
            yscr__copy(s->error, sizeof s->error, "ysp_screen: no display backend for this session (Wayland is a "
                         "stub; GLX_OML needs an X session); BACKEND_SIM runs without a display");
            return false;
        }
#elif defined(YSCR__METAL)
        s->backend = YSCR_BACKEND_METAL;
#else
        yscr__copy(s->error, sizeof s->error, "ysp_screen: no display backend on this platform "
                     "(Wayland is a stub); BACKEND_SIM runs without a display");
        return false;
#endif
    }
    /* VIRTUAL CLOCK: a display's flips happen on real time, so a frame
     * loop on virtual time would predict and record nonsense */
    if (yrt_is_virtual() && s->backend != YSCR_BACKEND_SIM && s->backend != YSCR_BACKEND_CUSTOM) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: the clock is virtual (yrt_virtual_begin); only "
                     "BACKEND_SIM and BACKEND_CUSTOM run on it");
        return false;
    }
    switch (s->backend) {
    case YSCR_BACKEND_SIM:
        s->pr = &yscr__sim_presenter;
        s->pr_ctx = s->backend_mem;
        break;
#if defined(YSCR__DXGI)
    case YSCR_BACKEND_DXGI_FLIP:
        s->pr = &yscr__dxgi_presenter;
        s->pr_ctx = s->backend_mem;
        break;
    case YSCR_BACKEND_COMPOSITION:
        s->pr = &yscr__comp_presenter;
        s->pr_ctx = s->backend_mem;
        break;
#endif
#if defined(YSCR__WEB)
    case YSCR_BACKEND_WEB:
        s->pr = &yscr__web_presenter;
        s->pr_ctx = s->backend_mem;
        break;
#endif
#if defined(YSCR__GLX)
    case YSCR_BACKEND_GLX_OML:
        s->pr = &yscr__glx_presenter;
        s->pr_ctx = s->backend_mem;
        break;
#endif
#if defined(YSCR__METAL)
    case YSCR_BACKEND_METAL:
        s->pr = &yscr__mtl_presenter;
        s->pr_ctx = s->backend_mem;
        break;
#endif
    case YSCR_BACKEND_CUSTOM:
        if (!desc->presenter || desc->presenter->version != YSCR_PRESENTER_VERSION ||
            !desc->presenter->open || !desc->presenter->acquire || !desc->presenter->present ||
            !desc->presenter->completions) {
            yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.presenter missing, of another version, "
                         "or without open, acquire, present or completions");
            return false;
        }
        s->pr = desc->presenter;
        s->pr_ctx = desc->presenter_ctx;
        break;
    default:
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: backend %d is not implemented on this platform "
                          "(DXGI_FLIP and COMPOSITION on Windows, METAL on macOS, GLX_OML on Linux X11, WEB under Emscripten, SIM and CUSTOM are)",
                          (int)s->backend);
        return false;
    }
    if (desc->color_depth == 10 && s->backend != YSCR_BACKEND_METAL && s->backend != YSCR_BACKEND_CUSTOM) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.color_depth 10 is METAL's (BACKENDS); "
                     "the other backends draw 8 bits");
        s->pr = NULL;
        return false;
    }

    if (desc->x_display && desc->x_display[0] && s->backend != YSCR_BACKEND_GLX_OML) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.x_display is for GLX_OML (Linux X11)");
        s->pr = NULL;
        return false;
    }
    if (desc->x11_override_redirect && (s->backend != YSCR_BACKEND_GLX_OML || desc->windowed)) {
        yscr__copy(s->error, sizeof s->error, "ysp_screen: desc.x11_override_redirect is for a fullscreen "
                     "GLX_OML screen (Linux X11)");
        s->pr = NULL;
        return false;
    }
    {
        const char* e = yscr__abort_open(s, desc);
        if (e) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s", e);
            s->pr = NULL;
            return false;
        }
    }
    memset(&want, 0, sizeof want);
    memset(&in, 0, sizeof in);
    in.d3d11_video = desc->d3d11_video ? 1 : 0;
    in.color_depth = desc->color_depth;
    in.display = desc->display;
    in.angle_dir = desc->angle_dir;
    in.sim_period_ns = desc->sim_period_ns;
    in.mode = &want;
    in.n_codes = desc->n_codes;
    in.want_gpu_done = desc->trigger_fence ? 1 : 0;
    in.code_checked = &s->code_checked;
    in.code_failed = &s->code_failed;
    in.code_selftest = &s->code_selftest;
    s->caps.backend = s->backend;

#if !defined(YSCR_NO_SDL)
    if (s->pr->needs_window) {
        const char* e = yscr__wt_open(s, desc, &want, &in);
        if (e) {
            if (!s->error[0]) yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s", e);
            yscr_close(s);
            return false;
        }
    }
#endif
    if (!s->abort_slot) yscr__slot_take(s, 0);

#if defined(YSCR__DXGI)
    yscr__comp_auto = s->auto_pick == YSCR_AUTO_COMPOSITION;
#endif
    rc = s->pr->open(s->pr_ctx, &in, &s->caps, s->error, sizeof s->error);
#if defined(YSCR__DXGI)
    yscr__comp_auto = 0;
    if (rc == YSCR_ERR_NOT_IMPLEMENTED && s->auto_pick == YSCR_AUTO_COMPOSITION) {
        /* not Windows 11 x64, or no support on this GPU or output */
        const char* why = strncmp(s->error, "ysp_screen: ", 12) ? s->error : s->error + 12;
        yscr__copy(s->auto_why, sizeof s->auto_why, why);
        s->error[0] = 0;
        s->backend = YSCR_BACKEND_DXGI_FLIP;
        s->auto_pick = YSCR_AUTO_FALLBACK;
        s->pr = &yscr__dxgi_presenter;
        memset(s->backend_mem, 0, sizeof s->backend_mem);
        rc = s->pr->open(s->pr_ctx, &in, &s->caps, s->error, sizeof s->error);
    }
#endif
    s->pr_open = rc >= 0;
    if (rc < 0) {
        if (!s->error[0]) yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s open: %s", s->pr->name, yscr_strerror(rc));
        s->pr = NULL;
        yscr_close(s);
        return false;
    }
    s->caps.backend = s->backend;
    hw_onset = s->caps.hw_onset;
#if !defined(YSCR_NO_SDL)
    yscr__win_call(s, yscr__fg_cb, s);
#else
    s->fg = YSCR__FOREGROUND(s);
#endif
#if defined(YSCR__DXGI)
    if (s->backend == YSCR_BACKEND_COMPOSITION) yscr__wake_start(s);
#endif
    if (s->caps.mode.period_ns == 0) s->caps.mode = want;
    if (s->caps.period_ns == 0) s->caps.period_ns = s->caps.mode.period_ns;
    if (s->caps.period_ns <= 0) s->caps.period_ns = 16666667;
    if (s->caps.kind == 0) s->caps.kind = YSCR_FIXED_GRID;
    s->open = 1;
    s->ring = desc->ring;
    s->display_index = desc->display_index;
#if !defined(YSCR_NO_SDL)
    if (s->window) yscr__win_call(s, yscr__devices_cb, s);
#endif
    if (desc->raw_mice) {
        const char* why = yscr__rm_open(s);
        if (why) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s", why);
            yscr_close(s);
            return false;
        }
    }
    s->lead = desc->lead == 0 ? 0.5 : desc->lead;
    s->offset = desc->onset_offset_ns;
    s->key_dedup_ns = desc->key_dedup_ns;
    s->keep_synthetic = desc->keep_synthetic ? 1 : 0;
    s->patch = desc->patch;
    s->nominal_f = (double)s->caps.period_ns;
    s->period_f = s->nominal_f;
    s->depth = 1;
    s->show_depth = 1;
    s->depth_pin = desc->depth;
    s->depth_learn = desc->depth_learn;
    s->sync_index = -1;
    s->depth_need = 1;
    s->path = YSCR_PATH_UNKNOWN;
    s->min_tier = desc->min_tier;
    yscr__update_lead(s);
    yscr__gl_load(s);
    {
        static uint32_t generation;
        s->gl_generation = ++generation;
    }
    s->lock_ok = yscr__lock_init(s);
    s->armed_wake = INT64_MAX;
    {
        const char* e = yscr__codes_open(s, desc);
        if (!e && (desc->n_triggers < 0 || desc->n_triggers > YSCR_MAX_TRIGGERS || (desc->n_triggers && !desc->triggers)))
            e = "desc.n_triggers must be 0 to YSCR_MAX_TRIGGERS, with desc.triggers";
        if (!e && desc->n_triggers > 0) {
            int i;
            for (i = 0; i < desc->n_triggers; i++) s->trig[i] = desc->triggers[i];
            s->n_trig = desc->n_triggers;
            s->trig_fence = desc->trigger_fence ? 1 : 0;
            s->trig_cpu = desc->trigger_cpu > 0 ? desc->trigger_cpu : desc->trigger_cpu < 0 ? -1 : 0;
            s->trig_spin = desc->trigger_spin_ns;
            s->worker_on = YSCR__WORKER_START(s);
            if (!s->worker_on) e = "the trigger worker did not start (built with YRT_NO_THREADS?)";
            s->trig_on = s->worker_on;
        }
#if defined(YSCR__DXGI)
        if (!e && (s->backend == YSCR_BACKEND_DXGI_FLIP || s->backend == YSCR_BACKEND_COMPOSITION)) {
            yscr__win_display_state(s, desc);
            if (desc->codes_strict && s->n_codes &&
                (yscr_code_risk(s) & ~(uint16_t)YSCR_CODE_RISK_COMPOSED))
                e = "desc.codes_strict: the display may change code pixels (see the describe line)";
        }
        /* Armed after the gamma ramp is taken, so a panic finds it. A
         * window has no ramp or mode to put back, and its user has the
         * desktop. */
        if (!e && desc->panic && (s->backend == YSCR_BACKEND_DXGI_FLIP || s->backend == YSCR_BACKEND_COMPOSITION)) {
            if (!desc->windowed || YSCR__PANIC_WINDOWED) e = yscr__wd_arm(s, desc);
            else s->panic_armed = 2;
        }
#endif
#if defined(YSCR__GLX)
        if (!e && s->backend == YSCR_BACKEND_GLX_OML) {
            yscr__x11_display_state(s, desc);
            if (desc->codes_strict && s->n_codes &&
                (yscr_code_risk(s) & ~(uint16_t)YSCR_CODE_RISK_COMPOSED))
                e = "desc.codes_strict: the display may change code pixels (see the describe line)";
        }
        /* armed after the ramp is taken, so a panic finds it */
        if (!e && desc->panic && s->backend == YSCR_BACKEND_GLX_OML) {
            if (!desc->windowed || YSCR__PANIC_WINDOWED) e = yscr__xwd_arm(s, desc);
            else s->panic_armed = 2;
        }
#endif
#if defined(YSCR__METAL)
        if (!e && s->backend == YSCR_BACKEND_METAL) {
            yscr__mtl_display_state(s, desc);
            if (desc->codes_strict && s->n_codes &&
                (yscr_code_risk(s) & ~(uint16_t)YSCR_CODE_RISK_COMPOSED))
                e = "desc.codes_strict: the display may change code pixels (see the describe line)";
        }
        if (!e && desc->panic && s->backend == YSCR_BACKEND_METAL) {
            if (!desc->windowed || YSCR__PANIC_WINDOWED) e = yscr__wd_arm(s, desc);
            else s->panic_armed = 2;
        }
#endif
        if (!e && desc->panic && !s->panic_armed) s->panic_armed = 3;
        if (e) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s", e);
            yscr_close(s);
            return false;
        }
    }
    {
        yrt_event ev;
        memset(&ev, 0, sizeof ev);
        ev.source = (uint16_t)YRT_SRC_SCREEN;
        ev.kind = (uint16_t)YSCR_EV_MODE;
        ev.aux = s->display_index;
        ev.u.i32[0] = s->caps.mode.w;
        ev.u.i32[1] = s->caps.mode.h;
        ev.u.i32[2] = s->caps.mode.refresh_num;
        ev.u.i32[3] = s->caps.mode.refresh_den;
        ev.u.i32[4] = (int32_t)s->backend;
        ev.u.i32[5] = s->auto_pick;
        yscr__push(s, &ev);
    }
    yscr__context_hook(s, desc);
    yscr__warmup(s);
    /* Settling (SETTLE): skipped where it cannot run or was turned off,
     * and recorded either way. */
#if defined(YSCR__WEB)
    if (s->backend == YSCR_BACKEND_WEB && s->st_mode != YSCR_SETTLE_OFF) {
        /* the presenter's own rule, on the frame callbacks at open: a
         * browser gives nothing to wait for, so it warns, never fails */
        const yscr__web* w = (const yscr__web*)(const void*)s->backend_mem;
        s->st_result = w->settled ? YSCR_SETTLED : YSCR_SETTLE_FAILED;
        s->st_mode = YSCR_SETTLE_WARN;
        s->st_src = YSCR_SETTLE_SRC_BACKEND;
        s->st_cond = w->settled ? YSCR_SETTLE_C_NONE : YSCR_SETTLE_C_SPREAD;
        s->st_sd = w->sd_ns;
        s->st_mean = 0;
        s->st_ns = w->settle_ns;
        s->st_flips = w->settle_frames;
        s->st_run = w->settled ? YSCR__WEB_N : 0;
        s->st_need = YSCR__WEB_N;
    } else
#endif
    if (s->backend == YSCR_BACKEND_SIM || !hw_onset) {
        s->st_result = YSCR_SETTLE_SKIPPED;
        s->st_src = YSCR_SETTLE_SRC_BACKEND;
    } else if (s->st_mode == YSCR_SETTLE_OFF) {
        s->st_result = YSCR_SETTLE_SKIPPED;
    } else if ((rc = yscr__settle(s)) < 0) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s present during settling: %s", s->pr->name,
                        yscr_strerror(rc));
        yscr_close(s);
        return false;
    }
    if (s->st_result == YSCR_SETTLE_SKIPPED) {
        s->st_ns = yscr__now() - s->st_t0;
        s->st_flips = (int32_t)s->next_id;
    }
    yscr__settle_push(s);
    if (s->st_result == YSCR_SETTLE_FAILED && s->st_mode == YSCR_SETTLE_STRICT) {
        char m[224];
        yscr__settle_message(s, m, sizeof m);
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s. YSP_SETTLE=warn opens anyway.", m);
        yscr_close(s);
        return false;
    }
    return true;
}

YSCR_API void yscr_close(yscr_screen* s) {
    if (!s) return;
    if (yscr__in_refuse()) {
        yscr__a_inc(&yscr__in.close_refused);
        yscr__copy(s->error, sizeof s->error, "ysp_screen: close: refused inside an SDL event watch run by a push "
                   "(unsupported); the screen stays open: close it on its own thread "
                   "(yscr_input_stats.close_refused)");
        return;
    }
    if (s->raw_mice) {
#if defined(YSCR__DXGI) || defined(YSCR__METAL)
        yscr__rm_stop();
#elif defined(YSCR__GLX)
        yscr__lm_stop();
#endif
        s->raw_mice = 0;
    }
    if (s->pr && s->pr_open && s->open) {
        int64_t end = yscr__now() + 100000000;
        int late = 0;
        yscr_vblank newest;
        /* Let the last flip complete, so its record reaches the ring. The
         * clock before the last look (v0.24.2): a close stalled past the
         * end after a look estimated a flip that completed in the stall. */
        while (yscr__pending(s) > 0) {
            int64_t now;
            if (!s->slot_held && s->pr->acquire(s->pr_ctx, end, &newest) == YSCR_OK) s->slot_held = 1;
            yscr__drain(s);
            if (yscr__pending(s) == 0 || late) break;
            now = yscr__now();
            if (now >= end) late = 1;
            else YSCR__SLEEP_UNTIL((int64_t)(now + 500000), 0);
        }
        {
            int i;
            for (i = 0; i < YSCR__MAX_PEND; i++) if (s->pend[i].used) yscr__estimate(s, &s->pend[i]);
        }
    }
    if (s->worker_on) {
        YSCR__WORKER_STOP(s);
        yscr__trig_run(s, yscr__now(), 1);   /* anything still armed */
        s->worker_on = 0;
    }
    if (s->trig_on) {
        int i;
        for (i = 0; i < YSCR_MAX_JOBS; i++) s->job[i].flip_done = 1;
        yscr__trig_emit(s);
        s->trig_on = 0;
    }
    if (s->lock_ok) { yscr__lock_free(s); s->lock_ok = 0; }
#if defined(YSCR__DXGI)
    yscr__wd_disarm(s);
    yscr__win_gamma_release(s);
    yscr__wake_stop(s);
    /* The next screen's raise (v0.10.2): Windows let the thread that had the
     * foreground window raise the next one, and with the window thread the
     * next open's window belongs to a new thread, so its raise was refused
     * and the window opened behind (runs 2 and 3 of 3 in a window: every
     * record OCCLUDED, tier 3). While this window has the foreground, the
     * process keeps the right for its next window; as before, input
     * the user gives another program takes it away. */
    if (s->hwnd && yscr__win.foreground && yscr__win.allow_foreground && yscr__win.foreground() == (HWND)s->hwnd)
        yscr__win.allow_foreground(GetCurrentProcessId());
    /* A forced raise took the foreground from another window: give it back
     * while this one still has it (measured: else the system picked a
     * third program in 9 of 9 forced opens). */
    if (s->fg == YSCR_FG_FORCED && s->fg_prev && s->hwnd && yscr__win.foreground && yscr__win.is_window &&
        yscr__win.set_foreground && yscr__win.foreground() == (HWND)s->hwnd && yscr__win.is_window((HWND)s->fg_prev))
        yscr__win.set_foreground((HWND)s->fg_prev);
#endif
#if defined(YSCR__GLX)
    if (s->backend == YSCR_BACKEND_GLX_OML && s->pr_open) {
        yscr__xwd_disarm(s);
        yscr__x11_gamma_release(s);
    }
#endif
#if defined(YSCR__METAL)
    yscr__wd_disarm(s);
    yscr__mtl_gamma_release(s);
#endif
    s->fg = 0;
    s->fg_prev = NULL;
    s->panic_armed = 0;
#if !defined(YSCR_NO_SDL)
    if (s->abort_slot && yscr__slot[s->abort_slot - 1].win && --yscr__abort_windows == 0)
        SDL_RemoveEventWatch(yscr__abort_watch, NULL);
#endif
    yscr__slot_free(s);
    yscr__abort_close(s);
    if (s->pr && s->pr_open && s->pr->close) s->pr->close(s->pr_ctx);
    s->pr = NULL;
    s->pr_open = 0;
#if !defined(YSCR_NO_SDL)
    yscr__wt_close(s);
#if defined(YSCR__GLX)
    yscr__xm_release(s);   /* after SDL put the desktop mode back */
#endif
    if (yscr__tls_dirty && YSCR__TLS_CLEANUP) {
        yscr__tls_dirty = 0;
        SDL_CleanupTLS();
    }
#endif
    s->window = NULL;
    s->sdl_video = 0;
    s->cursor_hidden = 0;
    s->open = 0;
    s->begun = 0;
}

YSCR_API const char* yscr_error(const yscr_screen* s) { return s ? s->error : "ysp_screen: NULL screen"; }
YSCR_API bool yscr_is_open(const yscr_screen* s) { return s && s->open; }

/* Whether yscr_event_input() gives keys and mouse buttons their OS
 * event's time: a METAL screen whose NSEvent monitor was made; a GLX_OML
 * screen whose X11 hook reads a keyboard's evdev node (keys only). */
static bool yscr__os_input_stamps(const yscr_screen* s) {
#if defined(YSCR__METAL)
    return s->open && s->backend == YSCR_BACKEND_METAL && ((const yscr__mtl*)(const void*)s->backend_mem)->nsm_held;
#elif defined(YSCR__GLX)
    return s->open && s->backend == YSCR_BACKEND_GLX_OML && yscr__xk.users > 0 && yscr__xe.n > 0;
#else
    (void)s;
    return false;
#endif
}

/* Whether keys come on SDL's raw path now: the hint can change at any
 * time, and text input routes keys through the message path (INPUT). */
static bool yscr__raw_keyboard(const yscr_screen* s) {
#if !defined(YSCR_NO_SDL) && defined(_WIN32)
    return s->window && !YSCR__TEXT_INPUT_ACTIVE(s) && SDL_GetHintBoolean(SDL_HINT_WINDOWS_RAW_KEYBOARD, false);
#else
    (void)s;
    return false;
#endif
}

YSCR_API void yscr_get_display(const yscr_screen* s, yscr_display_info* out) {
    if (!out) return;
    if (!s || !s->open) { memset(out, 0, sizeof *out); return; }
    *out = s->disp;
}

YSCR_API void yscr_get_caps(const yscr_screen* s, yscr_caps* out) {
    if (!out) return;
    if (!s || !s->open) { memset(out, 0, sizeof *out); return; }
    *out = s->caps;
    out->worst_tier = (yscr_tier)s->worst_tier;
    out->raw_keyboard = yscr__raw_keyboard(s);
    out->os_input_stamps = yscr__os_input_stamps(s);
}

static const char* yscr__path_name(uint16_t p) {
    switch (p) {
    case YSCR_PATH_COMPOSED: return "composed";
    case YSCR_PATH_OVERLAY: return "overlay";
    case YSCR_PATH_INDEPENDENT: return "independent";
    case YSCR_PATH_SIMULATED: return "simulated";
    case YSCR_PATH_BROWSER: return "browser";
    default: return "unknown";
    }
}

YSCR_API void yscr_sync_check(const yscr_screen* s, yscr_sync_info* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->fired_index = -1;
    if (!s || !s->open) return;
    out->untimed = s->sync_off;
    out->rule = s->sync_rule;
    out->fired_index = s->sync_index;
    out->window = s->sync_win;
    out->evidence = yscr__popcount64(s->sync_hist);
    out->peak = s->sync_peak;
    out->observed = s->sync_obs;
    out->same_refresh = s->sync_same;
    out->no_wait = s->sync_nowait;
    out->torn = s->sync_torn;
    out->block_presents = s->sync_p;
    out->block_refreshes = s->sync_r;
    if (!s->sync_off) return;
    {
        char why[96];
        if (s->sync_rule == YSCR_SYNC_RULE_RATE)
            snprintf(why, sizeof why, "%u presents completed in %u refreshes", (unsigned)s->sync_fire[1],
                     (unsigned)s->sync_fire[2]);
        else
            snprintf(why, sizeof why, "%u of 64 flips came two in one refresh, without a vblank wait, or torn",
                     (unsigned)s->sync_fire[0]);
        snprintf(out->message, sizeof out->message,
                 "ysp_screen: flips are not synced to the vblank (%s), so from frame %lld the screen is untimed "
                 "(tier 3, YSCR_FLIP_UNSYNCED). A driver setting may force vsync off: AMD \"Wait for Vertical "
                 "Refresh: Always off\", NVIDIA \"Vertical sync: Off\", Intel \"Vertical Sync: Speed\", Mesa "
                 "vblank_mode=0. Set it to the application's choice.",
                 why, (long long)s->sync_index);
    }
}

/* The describe line's window_thread token (WINDOW THREAD). */
static const char* yscr__wt_name(const yscr_screen* s) {
    if (s->wt_mode == YSCR_WINDOW_THREAD_ON) return s->wt_why == YSCR__WT_WHY_NAMED ? "on" : "on(auto)";
    if (s->wt_mode != YSCR_WINDOW_THREAD_OFF) return "n/a";
    switch (s->wt_why) {
    case YSCR__WT_WHY_NAMED: return "off";
    case YSCR__WT_WHY_BACKEND: return "off(auto,backend)";
    case YSCR__WT_WHY_PLATFORM: return "off(auto,platform)";
    case YSCR__WT_WHY_PROCESS: return "off(auto,other-screen)";
    case YSCR__WT_WHY_SDL: return "off(auto,sdl-video-up)";
    default: return "off(auto)";
    }
}

static const char* yscr__fg_name(uint32_t fg) {
    return fg == YSCR_FG_GRANTED ? "granted" : fg == YSCR_FG_FORCED ? "forced" : fg == YSCR_FG_REFUSED ? "refused" : "n/a";
}

/* SUB-FRAMES. The layout's period must be the display's: a layout made
 * for another rate puts every t_k in the wrong place. The screen's period
 * is the fitted one once there are 64 vblanks (THE GRID); a fit over the
 * first seconds was 1 to 41 ppm off (docs/screen.md) and the device's
 * crystal is not the host's, so 200 ppm is a note, not an error. */
#define YSCR__SUB_WARN_PPM 200.0
#define YSCR__SUB_REFUSE 0.01

YSCR_API int yscr_describe(const yscr_screen* s, char* buf, size_t cap) {
    char extra[640], abort_s[40], settle_s[96], disp_s[256];   /* disp_s: two 63-char names and five ints */
    double hz, ppm;
    if (!s || !buf || cap == 0) return YSCR_ERR_ARG;
    if (!s->open) return snprintf(buf, cap, "ysp_screen: closed");
    yscr__settle_token(s, settle_s, sizeof settle_s);
    extra[0] = '\0';
    if (s->pr->describe) s->pr->describe(s->pr_ctx, extra, sizeof extra);
    hz = s->period_f > 0 ? 1e9 / s->period_f : 0;
    ppm = (s->period_f / s->nominal_f - 1.0) * 1e6;
    if (s->n_codes > 0 || s->n_trig > 0 || s->os_color[0]) {
        size_t n = strlen(extra);
        uint16_t risk = yscr_code_risk(s);
        if (s->os_color[0]) n += (size_t)snprintf(extra + n, n < sizeof extra ? sizeof extra - n : 0, " %s", s->os_color);
        if (s->n_codes > 0 && n < sizeof extra)
            n += (size_t)snprintf(extra + n, sizeof extra - n, " codes=%d selftest=%s%s", s->n_codes,
                                  s->code_selftest > 0 ? "pass" : s->code_selftest < 0 ? "FAIL" : "not-run",
                                  risk ? " WARNING=codes-at-risk" : "");
        if (s->n_trig > 0 && n < sizeof extra) {
            char cpus[32] = "";
            /* chosen before the call: a directive inside macro arguments is undefined (clang) */
#if defined(YSCR__REAL_WORKER)
            const char* wpol = yrt_policy_name(yrt_worker_policy(&s->worker));
#else
            const char* wpol = "test";
#endif
            if (s->trig_cores) snprintf(cpus, sizeof cpus, ":cpus=0x%llx", (unsigned long long)s->trig_mask);
            snprintf(extra + n, sizeof extra - n, " triggers=%d worker=%s%s%s fence=%s", s->n_trig, wpol,
                     s->trig_cores == 'E' ? "/E-cores" : s->trig_cores == 'N' ? "/pinned" : "/ysp_rt",
                     cpus, !s->trig_fence ? "off" : (s->pr->gpu_done ? "on" : "unavailable"));
        }
    }
    if (s->sub.n > 0) {
        size_t n = strlen(extra);
        if (n < sizeof extra)
            snprintf(extra + n, sizeof extra - n, " subframes=%d(period=%lldns,latency=%lldns,%+.0fppm%s)", s->sub.n,
                     (long long)s->sub.period_ns, (long long)s->sub.latency_ns, s->sub_ppm,
                     fabs(s->sub_ppm) > YSCR__SUB_WARN_PPM ? " WARNING=subframe-period" : "");
    }
    if (s->gap_anchors || s->gap_refused) {   /* THE GRID: gaps the system's vblank closed */
        size_t n = strlen(extra);
        if (n < sizeof extra)
            snprintf(extra + n, sizeof extra - n, " gap_anchors=%u(max %.0fus, refused %u)", (unsigned)s->gap_anchors,
                     (double)s->gap_shift_max / 1e3, (unsigned)s->gap_refused);
    }
#if defined(YSCR__METAL)
    if (s->raw_mice) {   /* the macOS reader's counts (INPUT, "Raw mice on macOS") */
        size_t n = strlen(extra);
        if (n < sizeof extra)
            snprintf(extra + n, sizeof extra - n, " raw_mice=%u(inactive %u, stale %u, empty %u)",
                     (unsigned)yscr__rm.reports, (unsigned)yscr__rm.dropped, (unsigned)yscr__rm.stale,
                     (unsigned)yscr__rm.empty);
    }
#endif
#if defined(YSCR__GLX) && !defined(YRT_NO_THREADS)
    if (s->raw_mice) {   /* the evdev reader's counts (INPUT, "Raw mice on Linux X11") */
        size_t n = strlen(extra);
        if (n < sizeof extra)
            snprintf(extra + n, sizeof extra - n, " raw_mice=%u(nodes %d, unfocused %u, syn_dropped %u)",
                     (unsigned)yscr__a_load(&yscr__lm.reports), (int)yscr__a_load(&yscr__lm.nodes),
                     (unsigned)yscr__a_load(&yscr__lm.unfocused),
                     (unsigned)yscr__a_load(&yscr__lm.syn_dropped));
    }
#endif
    {   /* the abort combination, as an operator reads it */
        uint32_t k = yscr__ab.key;
        size_t n = 0;
        if (yscr__ab.off) n = (size_t)snprintf(abort_s, sizeof abort_s, "off");
        else {
            n += (size_t)snprintf(abort_s + n, sizeof abort_s - n, "%s%s%s%s",
                                  (yscr__ab.mods & YSCR_MOD_CTRL) ? "ctrl+" : "", (yscr__ab.mods & YSCR_MOD_ALT) ? "alt+" : "",
                                  (yscr__ab.mods & YSCR_MOD_SHIFT) ? "shift+" : "", (yscr__ab.mods & YSCR_MOD_GUI) ? "gui+" : "");
            if (k == YSCR_KEY_ESCAPE) snprintf(abort_s + n, sizeof abort_s - n, "esc");
            else if (k >= 0x4000003Au && k <= 0x40000045u) snprintf(abort_s + n, sizeof abort_s - n, "f%u", (unsigned)(k - 0x4000003Au + 1));
            else if (k > 32 && k < 127) snprintf(abort_s + n, sizeof abort_s - n, "%c", (char)k);
            else snprintf(abort_s + n, sizeof abort_s - n, "key0x%x", (unsigned)k);
        }
    }
    if (s->disp.id)
        snprintf(disp_s, sizeof disp_s, "'%s'(id=%u,%d,%d,%dx%d%s%s)", s->disp.name, (unsigned)s->disp.id, (int)s->disp.x,
                 (int)s->disp.y, (int)s->disp.w, (int)s->disp.h, s->disp.x_display[0] ? ",x_display=" : "",
                 s->disp.x_display);
    else
        snprintf(disp_s, sizeof disp_s, "none");
    return snprintf(buf, cap, "ysp_screen %s: backend=%s%s%s%s %s%s mode=%dx%d@%d/%d sdl_display=%s measured=%.4fHz(%+.0fppm) "
                    "path=%s depth=%d(%s,%u changes) settle=%s foreground=%s%s window_thread=%s lead=%.2f worst_tier=%d abort=%s "
                    "panic=%s%s%s%s%s%s%s%s",
                    YSCR_VERSION_STRING, s->pr->name,
                    s->auto_pick == YSCR_AUTO_COMPOSITION ? "(auto)"
                        : s->auto_pick == YSCR_AUTO_FALLBACK ? "(auto,composition-refused:\"" : "",
                    s->auto_pick == YSCR_AUTO_FALLBACK ? s->auto_why : "",
                    s->auto_pick == YSCR_AUTO_FALLBACK ? "\")" : "", extra,
                    yrt_is_virtual() ? " clock=virtual" : "", s->caps.mode.w, s->caps.mode.h,
                    s->caps.mode.refresh_num, s->caps.mode.refresh_den, disp_s, hz, ppm,
                    yscr__path_name(s->path), s->depth,
                    s->depth_pin ? "pin" : s->depth_learn ? "learner" : "path", (unsigned)s->depth_changes,
                    settle_s, yscr__fg_name(s->fg),
                    s->backend != YSCR_BACKEND_COMPOSITION ? "" : s->wake ? " idle_wake=on" : " idle_wake=off",
                    yscr__wt_name(s), s->lead < 0 ? -1.0 : s->lead, s->worst_tier, abort_s,
                    s->panic_armed == 1 ? "armed" : s->panic_armed == 2 ? "idle(windowed)" : s->panic_armed == 3 ? "n/a" : "off",
                    s->sync_off ? " WARNING=not-vsynced(driver-setting?)" : "",
                    /* a browser's callback times jitter about the grid, and its
                     * "mode" is the period open() measured (BACKENDS, WEB) */
                    s->unstable && s->backend != YSCR_BACKEND_WEB ? " WARNING=off-grid-vblanks" : "",
                    (ppm > 200 || ppm < -200) && s->backend != YSCR_BACKEND_WEB ? " WARNING=period-differs-from-mode" : "",
                    s->st_result == YSCR_SETTLE_FAILED ? " WARNING=not-settled" : "",
                    s->fg == YSCR_FG_REFUSED ? " WARNING=not-foreground" : "",
                    yscr__released_on(s) ? " WARNING=panic-released" : "",
                    s->disp_other ? " WARNING=window-on-other-display" : "");
}

YSCR_API void yscr_settle_check(const yscr_screen* s, yscr_settle_info* out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!s || !s->open) return;
    out->result = s->st_result;
    out->mode = s->st_mode;
    out->source = s->st_src;
    out->condition = s->st_cond;
    out->ns = s->st_ns;
    out->flips = s->st_flips;
    out->run = s->st_run;
    out->need = s->st_need;
    out->foreground = s->fg;
    out->min_ns = s->st_min;
    out->max_ns = s->st_max;
    out->spread_sd_ns = s->st_sd;
    out->spread_mean_ns = s->st_mean;
    out->hook_ns = s->hook_ns;
    yscr__settle_message(s, out->message, sizeof out->message);
}

static void yscr__pump(yscr_screen* s) {
#if !defined(YSCR_NO_SDL)
    if (yscr__tls_dirty && YSCR__TLS_CLEANUP) {
        yscr__tls_dirty = 0;
        SDL_CleanupTLS();
    }
    /* The window thread pumps: SDL_PumpEvents belongs to SDL's main thread
     * (SDL_events.c asserts it), which that thread is. */
    if (s->window && !s->polled && !s->wt) {   /* yscr_poll() pumped already this frame */
        YRT_ZONE(z_pump, "yscr.pump");
        SDL_PumpEvents();
        YRT_ZONE_END(z_pump);
    }
#endif
    s->polled = 0;
}

static int yscr__begin(yscr_screen* s, yscr_frame* f) {
    int64_t t0, now, wait, prev_pred, c0;
    int rc;
    YRT_ZONE(z_begin, "yscr.begin");
    if (!s || !f) { YRT_ZONE_END(z_begin); return YSCR_ERR_ARG; }
    if (!s->open) { YRT_ZONE_END(z_begin); return YSCR_ERR_CLOSED; }
    if (s->begun) { YRT_ZONE_END(z_begin); return YSCR_ERR_ORDER; }
    yscr__pump(s);
#if defined(YSCR__WEB)
    if (s->backend == YSCR_BACKEND_WEB) {
        double ms;
        int vis;
        while ((vis = yscr__web_vis_take(&ms)) >= 0) {
            yrt_event ev;
            memset(&ev, 0, sizeof ev);
            ev.source = (uint16_t)YRT_SRC_SCREEN;
            ev.kind = (uint16_t)YSCR_EV_VISIBILITY;
            ev.t_ns = (uint64_t)yscr__web_to_rt((const yscr__web*)(const void*)s->backend_mem, ms);
            ev.aux = s->display_index;
            ev.u.u32[0] = (uint32_t)vis;
            yscr__push(s, &ev);
        }
    }
#endif
    if (s->raw_mice) yscr__rm_check(s);
    yscr__in_log(s);
    if (yscr__abort_take(s, f)) { YRT_ZONE_END(z_begin); return YSCR_QUIT; }
    if (yscr__released_on(s)) {   /* only close() is left */
#if defined(YSCR__METAL)
        /* a minimize asked during a fullscreen space's exit can be dropped
         * (1 of 5 runs, a locked session): ask again until it holds */
        if (s->window && !(SDL_GetWindowFlags(s->window) & SDL_WINDOW_MINIMIZED)) SDL_MinimizeWindow(s->window);
#endif
        memset(f, 0, sizeof *f);
        f->abort = YSCR_ABORT_PANIC;
        YRT_ZONE_END(z_begin);
        return YSCR_QUIT;
    }
    t0 = yscr__now();
    c0 = YSCR__COST_NOW();
    if (!s->slot_held) {
        yscr_vblank newest;
        YRT_ZONE(z_wait, "yscr.wait");
        newest.t_ns = 0;
        rc = s->pr->acquire(s->pr_ctx, t0 + (int64_t)(8 * s->period_f) + 200000000, &newest);
        YRT_ZONE_END(z_wait);
        if (rc < 0) { YRT_ZONE_END(z_begin); return rc; }
        if (newest.t_ns) {   /* on the grid only, in its numbers (yscr__complete) */
            int64_t nc;
            if (!s->have_anchor) yscr__anchor(s, newest.t_ns, newest.count, 0);
            else if (yscr__on_grid(s, newest.t_ns, &nc) && nc > s->vb_count) {
                s->count_bias = nc - newest.count;
                yscr__anchor(s, newest.t_ns, nc, 0);
            }
        }
    } else if (s->pr->bind) {
        s->pr->bind(s->pr_ctx);
    }
    s->slot_held = 0;
    wait = YSCR__COST_NOW() - c0;
    {
        YRT_ZONE(z_stats, "yscr.stats");
        yscr__drain(s);
        YRT_ZONE_END(z_stats);
    }
    if (yscr__pending(s) >= 3) {   /* statistics stopped coming */
        int i;
        for (i = 0; i < YSCR__MAX_PEND; i++) if (s->pend[i].used) yscr__estimate(s, &s->pend[i]);
    }
    yscr__trig_emit(s);
#if !defined(YSCR_NO_SDL)
    if (s->window && t0 - s->sdl_corr_t > 10000000000LL) yscr__restamp_correlate(s);
#endif
    now = yscr__now();
    yscr__gap_anchor(s, now);
    prev_pred = s->pred_count;
    s->pred_count = yscr__count_at(s, now + s->margin_ns) + s->depth;
    if (s->pred_count <= s->prev_shown) s->pred_count = s->prev_shown + 1;
    /* Never the vblank the last frame was planned for, even when that
     * frame is done: one shown a vblank early (EARLY, when the composed
     * path's depth falls) has left its planned vblank, and the next frame
     * planned there got the same onset (docs/screen.md). In a browser a
     * frame planned late shows at the next frame all the same, so that
     * rule planned every later frame a vblank ahead of where it showed
     * (measured, headless Chrome); there the onsets rise from begin to
     * begin instead. */
    if (s->backend == YSCR_BACKEND_WEB) {
        if (s->pred_count <= prev_pred) s->pred_count = prev_pred + 1;
    } else if (s->pred_count <= s->last_planned) {
        s->pred_count = s->last_planned + 1;
    }
    {   /* one frame per vblank, as flip_at() plans it */
        int i;
        for (i = 0; i < YSCR__MAX_PEND; i++)
            if (s->pend[i].used && s->pend[i].planned_count >= s->pred_count) s->pred_count = s->pend[i].planned_count + 1;
    }
    f->onset = yscr__time_of(s, s->pred_count) + s->offset;
    f->period = (int64_t)llround(s->period_f);
    f->index = s->index;
    f->vblank = s->pred_count;
    f->last = s->have_last ? &s->last : NULL;
    memcpy(s->fin_out, s->fin, sizeof(yscr_record) * (size_t)s->n_fin);
    s->n_fin_out = s->n_fin;
    s->n_fin = 0;
    f->done = s->fin_out;
    f->n_done = s->n_fin_out;
    f->done_lost = s->fin_lost;
    memset(s->acc, 0, sizeof s->acc);
    s->acc[YSCR_PHASE_SWAP] = yscr__sat32(wait);
    s->acc[YSCR_PHASE_GPU] = YSCR_PHASE_UNKNOWN;
    s->mark_t = YSCR__COST_NOW();
    s->begun = 1;
    YRT_ZONE_END(z_begin);
    return YSCR_OK;
}

YSCR_API void yscr_mark(yscr_screen* s, int phase) {
    int64_t now;
    if (!s || !s->begun || phase < 0 || phase >= YSCR_N_PHASES || phase == YSCR_PHASE_GPU) return;
    now = YSCR__COST_NOW();
    s->acc[phase] = yscr__sat32((int64_t)s->acc[phase] + (now - s->mark_t));
    s->mark_t = now;
}

static int yscr__flip_at(yscr_screen* s, int64_t t, yscr_record* out) {
    int64_t now, tg, count_t, earliest, planned, t_call, c_call;
    yscr__pend* p = NULL;
    yscr_present_req req;
    const yscr_code_draw* codes = NULL;
    uint32_t code_vals[YSCR_MAX_CODES];
    int i, rc;
    uint16_t flags = YSCR_FLIP_PENDING;
    YRT_ZONE(z_flip, "yscr.flip");
    if (!s) { YRT_ZONE_END(z_flip); return YSCR_ERR_ARG; }
    if (!s->open) { YRT_ZONE_END(z_flip); return YSCR_ERR_CLOSED; }
    if (!s->begun) { YRT_ZONE_END(z_flip); return YSCR_ERR_ORDER; }
    now = YSCR__COST_NOW();
    s->acc[YSCR_PHASE_DRAW] = yscr__sat32((int64_t)s->acc[YSCR_PHASE_DRAW] + (now - s->mark_t));
    now = yscr__now();
    if (s->on_present) {
        yscr_present_info pi;
        memset(&pi, 0, sizeof pi);
        pi.index = s->index;
        pi.onset = yscr__time_of(s, s->pred_count) + s->offset;
        pi.w = s->caps.mode.w;
        pi.h = s->caps.mode.h;
        pi.rows_top_down = s->backend == YSCR_BACKEND_DXGI_FLIP || s->backend == YSCR_BACKEND_COMPOSITION ||
                           s->backend == YSCR_BACKEND_METAL;
        s->on_present(s->on_present_ctx, &pi);
        s->gl_epoch++;
    }
    {
        YRT_ZONE(z_patch, "yscr.patch");
        if (s->n_codes > 0) codes = yscr__codes_build(s, code_vals);
        if (!s->pr->draws_patch) {
            yscr__draw_patch(s);
            if (codes) yscr__gl_codes(s, codes, s->n_codes);
        }
        YRT_ZONE_END(z_patch);
    }

    tg = t - s->offset;
    count_t = yscr__snap(s, tg);
    earliest = yscr__count_at(s, yscr__now() + s->margin_ns) + s->depth;
    if (earliest <= s->prev_shown) earliest = s->prev_shown + 1;
    if (earliest <= s->last_planned && s->backend != YSCR_BACKEND_WEB) earliest = s->last_planned + 1;
    for (i = 0; i < YSCR__MAX_PEND; i++)   /* one frame per vblank */
        if (s->pend[i].used && s->pend[i].planned_count >= earliest) earliest = s->pend[i].planned_count + 1;
    planned = count_t;
    if (count_t < earliest) { planned = earliest; flags |= YSCR_FLIP_LATE_TARGET; }

    /* Wait until the present can no longer show early: DXGI shows a frame
     * at the first vblank it can. That covers a later vblank asked for, and
     * also a call within the margin before a vblank: the margin planned the
     * flip after that vblank, and a present made before it showed a vblank
     * early (EARLY set; a preempted frame loop hit this). */
    if (!s->caps.native_target) {
        int64_t guard = (int64_t)(s->period_f / 8);
        int64_t wake;
        if (guard > 500000) guard = 500000;
        wake = yscr__time_of(s, planned - s->show_depth) + guard;
        if (wake > yscr__now()) {
            YRT_ZONE(z_hold, "yscr.hold");
            /* DXGI keeps only the newest flip's statistic, and it lags the
             * vblank by up to about 2 ms on a composed path, so a long wait
             * reads it once per vblank or the next present would hide it. */
            for (;;) {
                int64_t now2 = yscr__now();
                int64_t poll = yscr__time_of(s, yscr__count_at(s, now2)) + 2500000;
                if (poll <= now2) poll = yscr__time_of(s, yscr__count_at(s, now2) + 1) + 2500000;
                if (poll + 1000000 >= wake) break;
                YSCR__SLEEP_UNTIL((int64_t)poll, 0);
                yscr__drain_overdue(s);
            }
            YSCR__SLEEP_UNTIL((int64_t)wake, YRT_DEFAULT_SPIN_NS);
            YRT_ZONE_END(z_hold);
        }
    }

    for (i = 0; i < YSCR__MAX_PEND; i++) if (!s->pend[i].used) { p = &s->pend[i]; break; }
    if (!p) {   /* never with one frame in flight; keep the newest */
        yscr__pend* oldest = &s->pend[0];
        for (i = 1; i < YSCR__MAX_PEND; i++) if (s->pend[i].id < oldest->id) oldest = &s->pend[i];
        yscr__estimate(s, oldest);
        p = oldest;
    }
    memset(p, 0, sizeof *p);
    p->used = 1;
    p->id = ++s->next_id;
    p->planned_count = planned;
    s->last_planned = planned;
    p->rec.index = s->index;
    p->rec.target = t;
    p->rec.planned = yscr__time_of(s, planned) + s->offset;
    p->rec.subframes = (uint8_t)s->sub.n;
    p->rec.subframes_gen = s->sub_gen;
    {   /* observed, not only commanded: a GUI library may have started
         * it. SDL_TextInputActive() measured 21 ns a call. */
        int ti = YSCR__TEXT_INPUT_ACTIVE(s);
        if (ti != s->text_input) yscr__text_input_set(s, ti, 1, 0, 0, 0, 0);
    }
    if (s->text_input) flags |= YSCR_FLIP_TEXT_INPUT;
    p->rec.flags = flags;
    /* A present without a target shows at the first vblank it can, held
     * or not, so every one measures the depth; one with a target only
     * when the target was the first vblank it could make. */
    p->asap = planned == earliest || !s->caps.native_target;
    p->held = planned > earliest;

    memset(&req, 0, sizeof req);
    req.present_id = p->id;
    req.target_count = planned;
    req.target_ns = yscr__time_of(s, planned);
    req.hold = 1;
    if (s->patch.on && s->pr->draws_patch) {
        int px, py, ps;
        yscr__patch_rect(s, &px, &py, &ps);
        req.patch_on = 1;
        req.patch_x = px; req.patch_y = py; req.patch_w = ps; req.patch_h = ps;
        req.patch_value = s->patch_value;
    }
    if (codes && s->pr->draws_patch) {
        req.codes = codes;
        req.n_codes = s->n_codes;
        req.verify = s->verify_every > 0 && (s->index % s->verify_every) == 0;
    }
    if (codes) memcpy(p->code_vals, code_vals, sizeof(uint32_t) * (size_t)s->n_codes);
    yscr__drain_overdue(s);
    c_call = YSCR__COST_NOW();
    t_call = yscr__now();
    p->t_call = t_call;
    p->count_at_present = yscr__count_at(s, t_call);
    {
        YRT_ZONE(z_present, "yscr.present");
        rc = s->pr->present(s->pr_ctx, &req);
        YRT_ZONE_END(z_present);
    }
    p->t_ret = yscr__now();
    s->acc[YSCR_PHASE_SWAP] = yscr__sat32((int64_t)s->acc[YSCR_PHASE_SWAP] + (YSCR__COST_NOW() - c_call));
    memcpy(p->rec.phase_ns, s->acc, sizeof s->acc);
    if (rc < 0) {
        p->used = 0;
        s->begun = 0;
        s->n_req = 0;
        s->index++;
        YRT_ZONE_END(z_flip);
        return rc;
    }
    if (s->n_codes > 0) yscr__codes_advance(s);
    if (s->n_req > 0) {
        YRT_ZONE(z_arm, "yscr.trigarm");
        yscr__trig_arm_flip(s, p);
        YRT_ZONE_END(z_arm);
    }
    if (out) *out = p->rec;
    s->begun = 0;
    s->index++;
    YRT_ZONE_END(z_flip);
    return YSCR_OK;
}

static int yscr__flip(yscr_screen* s) {
    if (!s) return YSCR_ERR_ARG;
    if (!s->open) return YSCR_ERR_CLOSED;
    if (!s->begun) return YSCR_ERR_ORDER;
    return yscr_flip_at(s, yscr__time_of(s, s->pred_count) + s->offset, NULL);
}

static int yscr__wait_flip(yscr_screen* s, yscr_record* out) {
    int64_t end;
    int late = 0;
    if (!s) return YSCR_ERR_ARG;
    if (!s->open) return YSCR_ERR_CLOSED;
    if (s->begun) return YSCR_ERR_ORDER;
    end = yscr__now() + (int64_t)(8 * s->period_f) + 200000000;
    while (yscr__pending(s) > 0) {
        int64_t now;
        if (!s->slot_held) {
            yscr_vblank newest;
            int rc;
            newest.t_ns = 0;
            rc = s->pr->acquire(s->pr_ctx, end, &newest);
            if (rc < 0) return rc;
            s->slot_held = 1;
        }
        yscr__drain(s);
        if (yscr__pending(s) == 0) break;
        if (late) {
            int i;
            for (i = 0; i < YSCR__MAX_PEND; i++) if (s->pend[i].used) yscr__estimate(s, &s->pend[i]);
            break;
        }
        /* The clock before the look that decides (v0.24.2): a caller
         * stalled past the end after a look estimated the flips that
         * completed in the stall. A clock past the end gets one more
         * drain; the frame loop's first drain needs no clock read. */
        now = yscr__now();
        if (now >= end) late = 1;
        else YSCR__SLEEP_UNTIL((int64_t)(now + 100000), 0);
    }
    if (out) {
        if (!s->have_last) return YSCR_ERR_ORDER;
        *out = s->last;
    }
    return YSCR_OK;
}

YSCR_API void yscr_set_patch(yscr_screen* s, float v) {
    if (!s) return;
    s->patch_value = v < 0 ? 0.0f : (v > 1 ? 1.0f : v);
}

/* --- codes, triggers and hooks: the API -------------------------------------- */

static int yscr__code_frames(yscr_screen* s, int slot, uint32_t rgb, int frames) {
    if (!s || !s->open || slot < 0 || slot >= s->n_codes || frames < YSCR_CODE_HOLD) return YSCR_ERR_ARG;
    if (s->code_slot[slot].kind == YSCR_CODE_ROW) {
        int k, off = s->code_off[slot];
        for (k = 0; k < s->code_slot[slot].w; k++) s->code_px[off + k] = rgb & 0xFFFFFFu;
    }
    s->code_val[slot] = rgb & 0xFFFFFFu;
    s->code_left[slot] = frames;
    return YSCR_OK;
}

static int yscr__code(yscr_screen* s, int slot, uint32_t rgb) {
    return yscr_code_frames(s, slot, rgb, 1);
}

static int yscr__code_row(yscr_screen* s, int slot, const uint32_t* px, int n, int frames) {
    int k, off;
    const yscr_code_slot* c;
    if (!s || !s->open || slot < 0 || slot >= s->n_codes || !px || n < 0 || frames < YSCR_CODE_HOLD) return YSCR_ERR_ARG;
    c = &s->code_slot[slot];
    if (c->kind != YSCR_CODE_ROW || n > c->w) return YSCR_ERR_ARG;
    off = s->code_off[slot];
    for (k = 0; k < c->w; k++) s->code_px[off + k] = (k < n ? px[k] : c->rest) & 0xFFFFFFu;
    s->code_left[slot] = frames;
    return YSCR_OK;
}

YSCR_API yscr_code_slot yscr_slot_pixel_mode(void) {
    yscr_code_slot c;
    memset(&c, 0, sizeof c);
    c.kind = YSCR_CODE_SOLID;
    c.w = 1; c.h = 1;
    return c;
}

YSCR_API uint32_t yscr_pixel_mode_bits(uint32_t ttl24) { return ttl24 & 0xFFFFFFu; }

YSCR_API yscr_code_slot yscr_slot_psync(void) {
    yscr_code_slot c;
    memset(&c, 0, sizeof c);
    c.kind = YSCR_CODE_ROW;
    c.x = 10; c.y = 0; c.w = 8; c.h = 1;
    return c;
}

YSCR_API void yscr_psync_pattern(uint32_t out[8], uint8_t counter) {
    /* red, green, blue, yellow, magenta, cyan, white, then the counter in
     * green: Psychtoolbox's PsychDataPixx sequence */
    static const uint32_t seq[7] = { 0x0000FFu, 0x00FF00u, 0xFF0000u, 0x00FFFFu, 0xFF00FFu, 0xFFFF00u, 0xFFFFFFu };
    int i;
    if (!out) return;
    for (i = 0; i < 7; i++) out[i] = seq[i];
    out[7] = (uint32_t)counter << 8;
}

YSCR_API uint16_t yscr_code_risk(const yscr_screen* s) {
    uint16_t r;
    if (!s || !s->open) return 0;
    r = s->code_risk;
    if (s->code_selftest <= 0) r |= YSCR_CODE_RISK_UNVERIFIED;
    if (s->code_failed) r |= YSCR_CODE_RISK_VERIFY_FAILED;
    return r;
}

YSCR_API void yscr_code_verify(const yscr_screen* s, uint32_t* checked, uint32_t* failed) {
    if (checked) *checked = s ? s->code_checked : 0;
    if (failed) *failed = s ? s->code_failed : 0;
}

static int yscr__trigger(yscr_screen* s, int channel, uint32_t code) {
    if (!s || !s->open || channel < 0 || channel >= s->n_trig) return YSCR_ERR_ARG;
    if (!s->begun) return YSCR_ERR_ORDER;
    if (s->n_req >= YSCR_MAX_JOBS) return YSCR_ERR_REFUSED;
    s->req_ch[s->n_req] = (uint16_t)channel;
    s->req_code[s->n_req] = code;
    s->n_req++;
    return YSCR_OK;
}

static int yscr__trigger_at(yscr_screen* s, int channel, uint32_t code, int64_t t) {
    yscr__job* j = NULL;
    int i;
    if (!s || !s->open || channel < 0 || channel >= s->n_trig) return YSCR_ERR_ARG;
    yscr__lock(s);
    for (i = 0; i < YSCR_MAX_JOBS; i++) if (s->job[i].state == YSCR__J_FREE) { j = &s->job[i]; break; }
    if (!j) { yscr__unlock(s); return YSCR_ERR_REFUSED; }
    memset(j, 0, sizeof *j);
    j->state = YSCR__J_ARMED;
    j->channel = (uint16_t)channel;
    j->code = code;
    j->frame = -1;
    j->flip_done = 1;   /* no flip to wait for */
    j->deadline = t + s->trig[channel].offset_ns;
    j->wake = j->deadline;
    yscr__trig_rearm(s);
    yscr__unlock(s);
    return YSCR_OK;
}

YSCR_API void yscr_on_flip(yscr_screen* s, yscr_flip_fn fn, void* ctx) {
    if (!s) return;
    s->on_flip = fn;
    s->on_flip_ctx = ctx;
}

YSCR_API void yscr_on_present(yscr_screen* s, yscr_present_fn fn, void* ctx) {
    if (!s) return;
    s->on_present = fn;
    s->on_present_ctx = ctx;
}

YSCR_API uint32_t yscr_gl_epoch(const yscr_screen* s) { return s ? s->gl_epoch : 0; }
YSCR_API uint32_t yscr_gl_generation(const yscr_screen* s) { return s && s->open ? s->gl_generation : 0; }

static int yscr__native(const yscr_screen* s, yscr_native_info* out) {
    if (!out) return YSCR_ERR_ARG;
    memset(out, 0, sizeof *out);
    if (!s || !s->open) return YSCR_ERR_CLOSED;
#if defined(YSCR__DXGI)
    if (s->backend == YSCR_BACKEND_DXGI_FLIP || s->backend == YSCR_BACKEND_COMPOSITION) {
        ID3D11Device* dev;
        IDXGIDevice* xd = NULL;
        IDXGIAdapter* ad = NULL;
        if (s->backend == YSCR_BACKEND_DXGI_FLIP) {
            const yscr__dxgi* d = (const yscr__dxgi*)(const void*)s->backend_mem;
            dev = d->dev;
            out->d3d11_context = d->dctx;
            out->egl_display = d->dpy;
        } else {
            const yscr__comp* c = (const yscr__comp*)(const void*)s->backend_mem;
            dev = c->dev;
            out->d3d11_context = c->dctx;
            out->egl_display = c->dpy;
        }
        out->d3d11_device = dev;
        if (dev) {   /* asked of the device, not of the desc */
            ID3D11Multithread* mt = NULL;
            out->video = (YSCR__CALL0(dev, GetCreationFlags) & (UINT)D3D11_CREATE_DEVICE_VIDEO_SUPPORT) ? 1 : 0;
            if (out->d3d11_context &&
                SUCCEEDED(YSCR__CALL((ID3D11DeviceContext*)out->d3d11_context, QueryInterface,
                                       YSCR__IID(yscr__IID_ID3D11Multithread), (void**)&mt)) && mt) {
                out->mt_protected = YSCR__CALL0(mt, GetMultithreadProtected) ? 1 : 0;
                YSCR__RELEASE(mt);
            }
        }
        /* asked of the device, so it is the adapter the device is on even
         * when open() found no adapter for the monitor */
        if (dev && SUCCEEDED(YSCR__CALL(dev, QueryInterface, YSCR__IID(yscr__IID_IDXGIDevice), (void**)&xd))) {
            if (SUCCEEDED(YSCR__CALL(xd, GetAdapter, &ad))) {
                DXGI_ADAPTER_DESC desc;
                if (SUCCEEDED(YSCR__CALL(ad, GetDesc, &desc))) {
                    out->luid_low = (uint32_t)desc.AdapterLuid.LowPart;
                    out->luid_high = (int32_t)desc.AdapterLuid.HighPart;
                }
                YSCR__RELEASE(ad);
            }
            YSCR__RELEASE(xd);
        }
        return YSCR_OK;
    }
#endif
    return YSCR_ERR_NOT_IMPLEMENTED;
}

/* A group's failure, in the screen it names (the first when none). */
static int yscr__group_fail(yscr_screen* const* s, int n, int i, int rc, const char* what) {
    if (s && i < n && s[i]) yscr__set_error(s[i]->error, sizeof s[i]->error, "ysp_screen: %s: screen %d of the group: %s",
                                            what, i, yscr_strerror(rc));
    return rc;
}

YSCR_API int yscr_begin_group(yscr_screen* const* s, int n, yscr_frame* f) {
    int i, rc;
    if (!s || !f || n < 1) return yscr__group_fail(s, n, 0, YSCR_ERR_ARG, "begin_group");
    for (i = 0; i < n; i++) {
        if (!s[i]) return yscr__group_fail(s, n, 0, YSCR_ERR_ARG, "begin_group");
        if (!s[i]->open) return yscr__group_fail(s, n, i, YSCR_ERR_CLOSED, "begin_group");
        if (s[i]->pr->waits_block) return yscr__group_fail(s, n, i, YSCR_ERR_NOT_IMPLEMENTED, "begin_group");
        if (s[i]->begun) return yscr__group_fail(s, n, i, YSCR_ERR_ORDER, "begin_group");
    }
    /* SDL's pump is the process's: once for the group, then every member
     * sees the same aborts before any of them begins a frame. */
    for (i = 0; i < n && !s[i]->window; i++) { }
    if (i < n) yscr__pump(s[i]);
    for (i = 0; i < n; i++) s[i]->polled = 1;
    for (i = 0; i < n && !yscr__abort_pending(s[i]) && !yscr__released_on(s[i]); i++) { }
    if (i < n) {
        for (i = 0; i < n; i++)
            if (!yscr__abort_take(s[i], &f[i])) {
                memset(&f[i], 0, sizeof f[i]);
                if (yscr__released_on(s[i])) f[i].abort = YSCR_ABORT_PANIC;
            }
        return YSCR_QUIT;
    }
    /* Each wait is on its own kernel object, so waiting in turn costs the
     * longest wait, not their sum. */
    for (i = 0; i < n; i++) {
        rc = yscr_begin(s[i], &f[i]);
        if (rc != YSCR_OK) return rc;
    }
    return YSCR_OK;
}

YSCR_API int yscr_flip_group_at(yscr_screen* const* s, int n, int64_t t) {
    int i, rc, first = YSCR_OK;
    if (!s || n < 1) return yscr__group_fail(s, n, 0, YSCR_ERR_ARG, "flip_group_at");
    for (i = 0; i < n; i++) {
        if (!s[i]) return yscr__group_fail(s, n, 0, YSCR_ERR_ARG, "flip_group_at");
        if (s[i]->pr && s[i]->pr->bind) s[i]->pr->bind(s[i]->pr_ctx);
        rc = yscr_flip_at(s[i], t, NULL);
        if (rc < 0 && first == YSCR_OK) first = rc;
    }
    return first;
}

YSCR_API yscr_proc yscr_gl_proc(const yscr_screen* s, const char* name) {
    if (!s || !s->open || !name || !s->pr->gl_proc) return NULL;
    return s->pr->gl_proc(s->pr_ctx, name);
}

YSCR_API struct SDL_Window* yscr_window(const yscr_screen* s) { return s ? s->window : NULL; }

YSCR_API void yscr_bind(yscr_screen* s) {
    if (s && s->open && s->pr->bind) s->pr->bind(s->pr_ctx);
}

#if !defined(YSCR_NO_SDL)
YSCR_API int64_t yscr_restamp(const yscr_screen* s, uint64_t sdl_ticks_ns) {
    if (!s || !s->sdl_width) return 0;
    return s->sdl_rt + ((int64_t)sdl_ticks_ns - s->sdl_ticks);
}

/* The input devices SDL lists at open (YSCR_EV_DEVICE). SDL's lists are
 * its allocations, made once here, not in the frame loop. */
static void yscr__devices_at_open(yscr_screen* s) {
    int i, n = 0;
    SDL_KeyboardID* kb = SDL_GetKeyboards(&n);
    for (i = 0; kb && i < n; i++)
        yscr__device_log(s, YSCR_DEV_KEYBOARD, YSCR_DEV_PRESENT, kb[i], SDL_GetKeyboardNameForID(kb[i]));
    SDL_free(kb);
    {
        SDL_MouseID* m = SDL_GetMice(&n);
        for (i = 0; m && i < n; i++)
            yscr__device_log(s, YSCR_DEV_MOUSE, YSCR_DEV_PRESENT, m[i], SDL_GetMouseNameForID(m[i]));
        SDL_free(m);
    }
    {
        SDL_TouchID* tch = SDL_GetTouchDevices(&n);
        for (i = 0; tch && i < n; i++)
            yscr__device_log(s, YSCR_DEV_TOUCH, YSCR_DEV_PRESENT, tch[i], SDL_GetTouchDeviceName(tch[i]));
        SDL_free(tch);
    }
    if (s->sdl_gamepad) {
        SDL_JoystickID* g = SDL_GetGamepads(&n);
        for (i = 0; g && i < n; i++)
            yscr__device_log(s, YSCR_DEV_GAMEPAD, YSCR_DEV_PRESENT, g[i], SDL_GetGamepadNameForID(g[i]));
        SDL_free(g);
    }
}

/* Hot-plug, and devices SDL does not list (pens, touch devices it sees
 * first in an event): a record the first time. Names are SDL's pointers. */
static void yscr__device_event(yscr_screen* s, const SDL_Event* ev) {
    switch (ev->type) {
    case SDL_EVENT_KEYBOARD_ADDED:
        yscr__device_log(s, YSCR_DEV_KEYBOARD, YSCR_DEV_ADDED, ev->kdevice.which,
                           SDL_GetKeyboardNameForID(ev->kdevice.which));
        break;
    case SDL_EVENT_KEYBOARD_REMOVED:
        yscr__device_log(s, YSCR_DEV_KEYBOARD, YSCR_DEV_REMOVED, ev->kdevice.which, NULL);
        break;
    case SDL_EVENT_MOUSE_ADDED:
        yscr__device_log(s, YSCR_DEV_MOUSE, YSCR_DEV_ADDED, ev->mdevice.which,
                           SDL_GetMouseNameForID(ev->mdevice.which));
        break;
    case SDL_EVENT_MOUSE_REMOVED:
        yscr__device_log(s, YSCR_DEV_MOUSE, YSCR_DEV_REMOVED, ev->mdevice.which, NULL);
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        yscr__device_log(s, YSCR_DEV_GAMEPAD, YSCR_DEV_ADDED, ev->gdevice.which,
                           SDL_GetGamepadNameForID(ev->gdevice.which));
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        yscr__device_log(s, YSCR_DEV_GAMEPAD, YSCR_DEV_REMOVED, ev->gdevice.which, NULL);
        break;
    case SDL_EVENT_PEN_PROXIMITY_IN:
        yscr__device_log(s, YSCR_DEV_PEN, YSCR_DEV_ADDED, ev->pproximity.which, "pen");
        break;
    case SDL_EVENT_FINGER_DOWN:
        yscr__device_log(s, YSCR_DEV_TOUCH, YSCR_DEV_ADDED, ev->tfinger.touchID,
                           SDL_GetTouchDeviceName(ev->tfinger.touchID));
        break;
    default:
        break;
    }
}

/* desc.gamepads: SDL sends a gamepad's events only while it is open. */
static void yscr__pad_open(yscr_screen* s, SDL_JoystickID id) {
    int i, free_i = -1;
    SDL_Gamepad* g;
    for (i = 0; i < YSCR__MAX_PADS; i++) {
        if (s->pads[i] && SDL_GetGamepadID((SDL_Gamepad*)s->pads[i]) == id) return;
        if (!s->pads[i] && free_i < 0) free_i = i;
    }
    if (free_i < 0) return;
    g = SDL_OpenGamepad(id);
    if (g) s->pads[free_i] = g;
}

static void yscr__pad_close(yscr_screen* s, SDL_JoystickID id, bool all) {
    int i;
    for (i = 0; i < YSCR__MAX_PADS; i++)
        if (s->pads[i] && (all || SDL_GetGamepadID((SDL_Gamepad*)s->pads[i]) == id)) {
            SDL_CloseGamepad((SDL_Gamepad*)s->pads[i]);
            s->pads[i] = NULL;
        }
}

typedef struct { yscr_screen* s; const SDL_Event* ev; } yscr__padev;
/* Gamepads open and close on SDL's main thread: the window thread's. */
static void yscr__pad_event_cb(void* p) {
    yscr__padev* a = (yscr__padev*)p;
    if (a->ev->type == SDL_EVENT_GAMEPAD_ADDED) yscr__pad_open(a->s, a->ev->gdevice.which);
    else yscr__pad_close(a->s, a->ev->gdevice.which, false);
}

static void yscr__device_event_cb(void* p) {
    yscr__padev* a = (yscr__padev*)p;
    yscr__device_event(a->s, a->ev);
}

/* One event from SDL's queue without a pump (WINDOW THREAD): any thread may
 * take events; SDL_PollEvent pumps, which belongs to SDL's main thread. */
static bool yscr__take(SDL_Event* ev) {
    if (SDL_PeepEvents(ev, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) <= 0) return false;
    if ((ev->type >= SDL_EVENT_TEXT_EDITING && ev->type <= SDL_EVENT_TEXT_INPUT) ||
        ev->type == SDL_EVENT_TEXT_EDITING_CANDIDATES || ev->type == SDL_EVENT_CLIPBOARD_UPDATE ||
        (ev->type >= SDL_EVENT_DROP_FILE && ev->type <= SDL_EVENT_DROP_POSITION))
        yscr__tls_dirty = 1;
    return true;
}

YSCR_API bool yscr_poll(yscr_screen* s, union SDL_Event* ev, int64_t* t_rt) {
    if (!ev) return false;
    if (s) s->polled = 1;
    /* doorbells SDL refused go in again once its queue is empty */
    if (yscr__wt_running()) {
        if (!yscr__take(ev) && (!yscr__in_rebell() || !yscr__take(ev))) return false;
    } else if (!SDL_PollEvent(ev) && (!yscr__in_rebell() || !SDL_PollEvent(ev))) return false;
#if defined(YSCR__GLX)
    int64_t t_kernel = 0;
    /* the X server's or the kernel's time of a key, in SDL's units, so every
     * consumer of the event (yscr_event_input(), ysp/response.h) gets it */
    if (yscr__xk.users > 0 && s && s->sdl_width &&
        (ev->type == SDL_EVENT_KEY_DOWN || ev->type == SDL_EVENT_KEY_UP)) {
        int kernel;
        int64_t t = yscr__xk_take(ev->key.raw, ev->type == SDL_EVENT_KEY_DOWN, &kernel);
        if (t) ev->common.timestamp = (Uint64)(t - s->sdl_rt + s->sdl_ticks);
        if (t && kernel) {
            t_kernel = t;
            yscr__xk_memo_put(ev, t);
        }
    }
#endif
    if (t_rt) {
        *t_rt = yscr_restamp(s, ev->common.timestamp);
#if defined(YSCR__GLX)
        /* exact, as yscr_event_input() gives it: the round trip through
         * SDL's ticks rounds to 1 us */
        if (t_kernel) *t_rt = t_kernel;
#endif
#if defined(YSCR__METAL)
        /* a key or mouse button gets its NSEvent's time, as in
         * yscr_event_input() (INPUT, macOS) */
        if (s && yscr__os_input_stamps(s)) {
            int64_t t_os = yscr__nsm_stamp_once(ev, *t_rt);
            if (t_os) *t_rt = t_os;
        }
#endif
    }
    if (s && s->sdl_gamepad && (ev->type == SDL_EVENT_GAMEPAD_ADDED || ev->type == SDL_EVENT_GAMEPAD_REMOVED)) {
        yscr__padev a;
        a.s = s;
        a.ev = ev;
        yscr__win_call(s, yscr__pad_event_cb, &a);
    }
    if (s && s->window) {
        if (s->wt && (ev->type == SDL_EVENT_KEYBOARD_ADDED || ev->type == SDL_EVENT_MOUSE_ADDED ||
                      ev->type == SDL_EVENT_GAMEPAD_ADDED || ev->type == SDL_EVENT_FINGER_DOWN)) {
            yscr__padev a;   /* the names are SDL's main thread's */
            a.s = s;
            a.ev = ev;
            yscr__win_call(s, yscr__device_event_cb, &a);
        } else yscr__device_event(s, ev);
    }
    return true;
}
#else
YSCR_API int64_t yscr_restamp(const yscr_screen* s, uint64_t sdl_ticks_ns) {
    (void)s; (void)sdl_ticks_ns; return 0;
}
YSCR_API bool yscr_poll(yscr_screen* s, union SDL_Event* ev, int64_t* t_rt) {
    /* the key feed and the icon serve SDL's event watch and its window;
     * without SDL only tests/adapt/screen_test.c calls them */
    (void)&yscr__abort_key; (void)&yscr__icon_decode; (void)&yscr__abort_edge;
    (void)&yscr__device_log; (void)&yscr__in_rebell;
    /* the window thread's rule; no window without SDL */
    (void)&yscr__wt_decide; (void)&yscr__wt_running; (void)yscr__wt_mode_now; (void)yscr__wt_mode_users;
    (void)yscr__tls_dirty;
    (void)s; (void)ev; (void)t_rt; return false;
}
#endif

/* One YSCR_EV_TEXT_INPUT record per change of on or off, not per caret
 * move: the log needs the intervals. external: the change was observed
 * (another library started or stopped text input), not made here. */
static void yscr__text_input_set(yscr_screen* s, int on, int external, int x, int y, int w, int h) {
    yrt_event ev;
    if (s->text_input == on) return;
    s->text_input = on;
    if (!s->ring) return;
    memset(&ev, 0, sizeof ev);
    ev.source = (uint16_t)YRT_SRC_SCREEN;
    ev.kind = (uint16_t)YSCR_EV_TEXT_INPUT;
    ev.t_ns = (uint64_t)yscr__now();
    ev.aux = s->display_index;
    ev.u.u32[0] = (uint32_t)on;
    ev.u.i32[1] = x; ev.u.i32[2] = y; ev.u.i32[3] = w; ev.u.i32[4] = h;
    ev.u.u32[5] = (uint32_t)external;
    yrt_ring_push(s->ring, &ev);
}

/* Deprecated (v0.4.0): raw mice come through the bridge. This reads the
 * raw mouse records straight from the store, oldest first, one event of a
 * report at a time, so their doorbells then decode as taken. */
YSCR_API bool yscr_poll_mouse(yscr_screen* s, yscr_mouse_event* out) {
    static const uint8_t button[6] = { 0, YSCR_MOUSE_LEFT, YSCR_MOUSE_MIDDLE, YSCR_MOUSE_RIGHT,
                                       YSCR_MOUSE_X1, YSCR_MOUSE_X2 };
    uint32_t raw, i;
    if (!out) return false;
    raw = (uint32_t)yscr__a_load(&yscr__in.next);
    i = yscr__in.mouse_next;
    if (raw - i > YSCR_INPUT_STORE) i = raw - YSCR_INPUT_STORE;
    for (; i != raw; i++) {
        yscr__in_slot* sl = &yscr__in.slot[i & YSCR__IN_MASK];
        int32_t seq = (int32_t)(i & YSCR__IN_SEQ), origin = 0;
        yin_event e;
        if (sl->origin != 1 || yscr__a_load(&sl->state) != 1 || yscr__a_load(&sl->seq) != seq) continue;
        if (yscr__in_take(seq, &e, &origin) != 1 || origin != 1) continue;
        yscr__in.mouse_next = i + 1;
        memset(out, 0, sizeof *out);
        out->t = e.t;
        out->device = e.device;
        if (e.type == YIN_PRESS && e.control <= 5) out->down = button[e.control];
        else if (e.type == YIN_RELEASE && e.control <= 5) out->up = button[e.control];
        else if (e.control == YIN_AXIS_DELTA) { out->dx = (int32_t)e.x; out->dy = (int32_t)e.y; }
        else if (e.control == YIN_AXIS_ABSOLUTE) {
            out->dx = (int32_t)(e.x * 65535.0f + 0.5f);
            out->dy = (int32_t)(e.y * 65535.0f + 0.5f);
            out->flags |= YSCR_MOUSE_ABSOLUTE;
        } else if (e.control == YIN_AXIS_WHEEL) {
            out->wheel = (int16_t)(e.value * 120.0f);
            out->hwheel = (int16_t)(e.x * 120.0f);
        }
        if (yscr__unlisted(s, out->device, out->t)) out->flags |= YSCR_MOUSE_UNLISTED;
        return true;
    }
    yscr__in.mouse_next = raw;
    return false;
}

YSCR_API int yscr_push_input(const yin_event* e) {
    if (!e) return YSCR_ERR_ARG;
    return yscr__in_push(e, 0);
}

YSCR_API uint32_t yscr_input_event_type(void) { return yscr__in.type; }

YSCR_API void yscr_get_input_stats(yscr_input_stats* out) {
    if (!out) return;
    out->stored = (uint32_t)yscr__a_load(&yscr__in.next);
    out->overwritten = (uint32_t)yscr__a_load(&yscr__in.overwritten);
    out->refused = (uint32_t)yscr__a_load(&yscr__in.refused);
    out->pending = (uint32_t)yscr__a_load(&yscr__in.pending);
    out->lost = (uint32_t)yscr__a_load(&yscr__in.lost);
    out->key_doubles = (uint32_t)yscr__a_load(&yscr__in.key_doubles);
    out->key_double_ups = (uint32_t)yscr__a_load(&yscr__in.key_double_ups);
    out->closed = (uint32_t)yscr__a_load(&yscr__in.closed);
    out->sdl_kept = (uint32_t)yscr__a_load(&yscr__in.kept);
    out->close_refused = (uint32_t)yscr__a_load(&yscr__in.close_refused);
}

YSCR_API bool yscr_key_filter(yscr_screen* s, const yin_event* e) {
    return e && yscr__key_keep(s, e) != 0;
}

/* given: t_rt is the caller's time for the event (yscr_event_input_at) */
static bool yscr__event_input(yscr_screen* s, const union SDL_Event* ev, int given, int64_t t_rt, yin_event* out) {
    if (!ev || !out) return false;
#if !defined(YSCR_NO_SDL)
    if (yscr__in.type && ev->type == yscr__in.type)
        return yscr__in_decode(s, ev->user.code, out) != 0 && yscr__key_keep(s, out);
    {
        yin_sdl_ctx ctx;
        int64_t t = given ? t_rt : yscr_restamp(s, ev->common.timestamp);
        memset(&ctx, 0, sizeof ctx);
        ctx.raw_keyboard = s ? yscr__raw_keyboard(s) : true;
        ctx.keep_synthetic = s && s->keep_synthetic;
#if defined(YSCR__METAL)
        /* the pairing reads SDL's own stamp; a given time has no NSEvent */
        if (!given && s && yscr__os_input_stamps(s)) {
            ctx.os_stamps = true;
            ctx.t_os = yscr__nsm_stamp_once(ev, t);
        }
#elif defined(YSCR__GLX)
        /* a key with the kernel's time has the source entry's tier; one
         * with the X server's or SDL's, tier 3 (INPUT, "X11 key times") */
        if (!given && s && yscr__os_input_stamps(s)) {
            ctx.os_stamps = true;
            ctx.t_os = yscr__xk_kernel_time(ev);
        }
#endif
        if (!yin_from_sdl(ev, t, &ctx, out)) return false;
#if defined(YSCR__WEB)
        if (s && s->open && s->backend == YSCR_BACKEND_WEB)
            yscr__web_dom_stamp((yscr__web*)(void*)s->backend_mem, ev, out);
#endif
        return yscr__key_keep(s, out);
    }
#else
    (void)s; (void)given; (void)t_rt;
    (void)&yscr__in_decode;
    return false;
#endif
}

YSCR_API bool yscr_event_input(yscr_screen* s, const union SDL_Event* ev, yin_event* out) {
    return yscr__event_input(s, ev, 0, 0, out);
}

YSCR_API bool yscr_event_input_at(yscr_screen* s, const union SDL_Event* ev, int64_t t_rt, yin_event* out) {
    return yscr__event_input(s, ev, 1, t_rt, out);
}

#if !defined(YSCR_NO_SDL)
typedef struct { yscr_screen* s; bool on; SDL_Rect r; int rc; } yscr__ti;
/* SDL's text input calls belong to its main thread (WINDOW THREAD). */
static void yscr__text_input_cb(void* p) {
    yscr__ti* a = (yscr__ti*)p;
    yscr_screen* s = a->s;
    a->rc = YSCR_OK;
    if (a->on) {
        if (!SDL_SetTextInputArea(s->window, &a->r, 0) || (!SDL_TextInputActive(s->window) && !SDL_StartTextInput(s->window))) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: text input: %s", SDL_GetError());
            a->rc = YSCR_ERR_LOST;
        }
    } else if (SDL_TextInputActive(s->window) && !SDL_StopTextInput(s->window)) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: text input: %s", SDL_GetError());
        a->rc = YSCR_ERR_LOST;
    }
}
#endif

static int yscr__text_input(yscr_screen* s, bool on, int x, int y, int w, int h) {
    if (!s) return YSCR_ERR_ARG;
    if (!s->open) return YSCR_ERR_CLOSED;
    if (w < 0 || h < 0) return YSCR_ERR_ARG;
#if !defined(YSCR_NO_SDL)
    if (s->window) {
        yscr__ti a;
        int rc;
        a.s = s; a.on = on; a.r.x = x; a.r.y = y; a.r.w = w; a.r.h = h; a.rc = YSCR_OK;
        rc = yscr__win_call(s, yscr__text_input_cb, &a);
        if (rc < 0) return rc;
        if (a.rc != YSCR_OK) return a.rc;
    }
#endif
    yscr__text_input_set(s, on ? 1 : 0, 0, x, y, w, h);
    return YSCR_OK;
}

/* --- the calls on a screen: a failure always leaves a message --------------- */

/* Hides the message during a call, so yscr__done() can tell whether the
 * call wrote one; one byte each way, in the frame loop too. */
static char yscr__hold(yscr_screen* s) {
    char c0 = 0;
    if (s) { c0 = s->error[0]; s->error[0] = '\0'; }
    return c0;
}

/* A failure that wrote nothing gets the call's name and the code's text;
 * a success leaves the message of the last failure as it was. */
static int yscr__done(yscr_screen* s, char c0, int rc, const char* what) {
    if (!s) return rc;
    if (rc < 0) {
        if (!s->error[0]) yscr__set_error(s->error, sizeof s->error, "ysp_screen: %s: %s", what, yscr_strerror(rc));
    } else if (!s->error[0]) {
        s->error[0] = c0;
    }
    return rc;
}

YSCR_API int yscr_begin(yscr_screen* s, yscr_frame* f) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__begin(s, f), "begin");
}

YSCR_API int yscr_flip_at(yscr_screen* s, int64_t t, yscr_record* out) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__flip_at(s, t, out), "flip_at");
}

YSCR_API int yscr_flip(yscr_screen* s) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__flip(s), "flip");
}

static int yscr__set_subframes(yscr_screen* s, const yscr_subframes* sf) {
    yrt_event ev;
    double per, ppm = 0.0;
    int k;
    if (!s || !s->open) return YSCR_ERR_CLOSED;
    if (s->begun) {
        yscr__set_error(s->error, sizeof s->error, "ysp_screen: set_subframes inside a frame: call it before begin() or after flip");
        return YSCR_ERR_ORDER;
    }
    if (sf && sf->n != 0) {
        if (sf->n < 0 || sf->n > YSCR_MAX_SUBFRAMES) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: subframes: n %d outside 0..%d", sf->n, YSCR_MAX_SUBFRAMES);
            return YSCR_ERR_ARG;
        }
        if (sf->period_ns <= 0 || sf->latency_ns < 0) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: subframes: period_ns must be > 0 and latency_ns >= 0");
            return YSCR_ERR_ARG;
        }
        for (k = 0; k < sf->n; k++) {
            const yscr_subframe* q = &sf->s[k];
            const char* why = NULL;
            if (q->x < 0 || q->y < 0 || q->w <= 0 || q->h <= 0) why = "a rectangle needs x, y >= 0 and w, h > 0";
            else if (q->channel < YSCR_SUB_RGB || q->channel > YSCR_SUB_B) why = "channel is not a YSCR_SUB_*";
            else if (q->onset_ns < 0) why = "the onset is not known (ysp/dpx.h gives -1 at a period it has no times for)";
            else if (q->dur_ns <= 0) why = "dur_ns must be > 0";
            else if (k > 0 && q->onset_ns < sf->s[k - 1].onset_ns) why = "onsets out of order";
            if (why) {
                yscr__set_error(s->error, sizeof s->error, "ysp_screen: subframes: sub-frame %d: %s", k, why);
                return YSCR_ERR_ARG;
            }
        }
        per = s->period_f;
        if (!(per > 0.0) || s->caps.kind == YSCR_CALLBACK) {
            yscr__set_error(s->error, sizeof s->error, "ysp_screen: subframes need a display with a fixed period");
            return YSCR_ERR_ARG;
        }
        ppm = (per - (double)sf->period_ns) / (double)sf->period_ns * 1e6;
        if (fabs(ppm) > YSCR__SUB_REFUSE * 1e6) {
            yscr__set_error(s->error, sizeof s->error,
                            "ysp_screen: subframes: period_ns %lld is %.2f%% from the screen's period %.0f ns: a layout for "
                            "another rate", (long long)sf->period_ns, ppm * 1e-4, per);
            return YSCR_ERR_ARG;
        }
        s->sub = *sf;
    } else {
        memset(&s->sub, 0, sizeof s->sub);
    }
    s->sub_ppm = ppm;
    s->sub_gen++;
    if (s->ring) {
        memset(&ev, 0, sizeof ev);
        ev.t_ns = (uint64_t)yrt_now_ns();
        ev.source = (uint16_t)YRT_SRC_SCREEN;
        ev.kind = (uint16_t)YSCR_EV_SUBFRAMES;
        ev.aux = s->display_index;
        ev.u.i64[0] = s->sub.period_ns;
        ev.u.i64[1] = s->sub.latency_ns;
        ev.u.i64[2] = (int64_t)llround(s->period_f);
        ev.u.i32[6] = (int32_t)llround(ppm);
        ev.u.u16[14] = (uint16_t)s->sub.n;
        ev.u.u16[15] = (uint16_t)((s->sub_gen) | (fabs(ppm) > YSCR__SUB_WARN_PPM ? 0x100u : 0u));
        yscr__push(s, &ev);
    }
    return YSCR_OK;
}

YSCR_API int yscr_set_subframes(yscr_screen* s, const yscr_subframes* sf) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__set_subframes(s, sf), "set_subframes");
}

YSCR_API int yscr_subframes_get(const yscr_screen* s, yscr_subframes* out, double* ppm) {
    if (out) memset(out, 0, sizeof *out);
    if (ppm) *ppm = 0.0;
    if (!s || !s->open) return YSCR_ERR_CLOSED;
    if (out) *out = s->sub;
    if (ppm) *ppm = s->sub_ppm;
    return YSCR_OK;
}

YSCR_API int64_t yscr_subframe_onset(const yscr_screen* s, const yscr_record* r, int k) {
    if (!s || !r || !r->onset || k < 0 || k >= s->sub.n || r->subframes != (uint8_t)s->sub.n ||
        r->subframes_gen != s->sub_gen)
        return 0;
    return r->onset + s->sub.latency_ns + s->sub.s[k].onset_ns;
}

YSCR_API int yscr_wait_flip(yscr_screen* s, yscr_record* out) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__wait_flip(s, out), "wait_flip");
}

YSCR_API int yscr_code_frames(yscr_screen* s, int slot, uint32_t rgb, int frames) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__code_frames(s, slot, rgb, frames), "code");
}

YSCR_API int yscr_code(yscr_screen* s, int slot, uint32_t rgb) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__code(s, slot, rgb), "code");
}

YSCR_API int yscr_code_row(yscr_screen* s, int slot, const uint32_t* px, int n, int frames) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__code_row(s, slot, px, n, frames), "code_row");
}

YSCR_API int yscr_trigger(yscr_screen* s, int channel, uint32_t code) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__trigger(s, channel, code), "trigger");
}

YSCR_API int yscr_trigger_at(yscr_screen* s, int channel, uint32_t code, int64_t t) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__trigger_at(s, channel, code, t), "trigger_at");
}

YSCR_API int yscr_native(yscr_screen* s, yscr_native_info* out) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__native(s, out), "native");
}

YSCR_API int yscr_window_call(yscr_screen* s, yscr_window_fn fn, void* ctx) {
    char c0 = yscr__hold(s);
    int rc;
    if (!fn) rc = YSCR_ERR_ARG;
    else if (s) rc = yscr__win_call(s, fn, ctx);
    else rc = yscr__wt_call(fn, ctx);
    return yscr__done(s, c0, rc, "window_call");
}

YSCR_API int yscr_text_input(yscr_screen* s, bool on, int x, int y, int w, int h) {
    char c0 = yscr__hold(s);
    return yscr__done(s, c0, yscr__text_input(s, on, x, y, w, h), "text_input");
}

YSCR_API const yscr_param* yscr_params(int* n) {
    static const yscr_param table[] = {
        { "display",         "u32",  0, 4294967295.0, 0, "",      "SDL display id; 0 = the primary display", NULL },
        { "mode.w",          "i32",  0, 65535, 0, "px",           "mode width; 0 = the desktop mode", NULL },
        { "mode.h",          "i32",  0, 65535, 0, "px",           "mode height; 0 = the desktop mode", NULL },
        { "mode.refresh_num","i32",  0, 2147483647.0, 0, "Hz",    "refresh numerator; 0 = the desktop mode", NULL },
        { "mode.refresh_den","i32",  0, 2147483647.0, 1, "",      "refresh denominator", NULL },
        { "windowed",        "bool", 0, 1, 0, "",                 "a window instead of borderless fullscreen", NULL },
        { "window_w",        "i32",  0, 65535, 800, "px",         "window width", NULL },
        { "window_h",        "i32",  0, 65535, 600, "px",         "window height", NULL },
        { "backend",         "enum", 0, 8, 0, "",                 "the presenting path; open() refuses the stub wayland",
          "auto=0,dxgi_flip=1,composition=2,glx_oml=3,wayland=4,metal=5,web=6,sim=7,custom=8" },
        { "lead",            "f64", -1, 0.999, 0.5, "frame",      "snap window; -1 = never before the target", NULL },
        { "display_index",   "u32",  0, 4294967295.0, 0, "",      "display number in the flip records", NULL },
        { "patch.on",        "bool", 0, 1, 0, "",                 "draw the photodiode patch", NULL },
        { "patch.size",      "i32",  0, 4096, YSCR_PATCH_DEFAULT_SIZE, "px", "patch side", NULL },
        { "patch.corner",    "enum", 0, 3, 0, "",                 "the patch's corner", "top_left=0,top_right=1,bottom_left=2,bottom_right=3" },
        { "show_cursor",     "bool", 0, 1, 0, "",                 "keep the cursor visible in fullscreen", NULL },
        { "abort_keys.off",  "bool", 0, 1, 0, "",                 "no key combination aborts the frame loop", NULL },
        { "abort_keys.key",  "u32",  0, 4294967295.0, 27, "",     "SDL keycode of the abort combination; 0 = Esc", NULL },
        { "abort_keys.mods", "u32",  0, 255, 1, "",               "modifiers held: 1 shift, 2 ctrl, 4 alt, 8 gui, 128 none; 0 = shift", NULL },
        { "panic",           "bool", 0, 1, 0, "",                 "arm the panic watchdog in fullscreen (Windows, macOS)", NULL },
        { "panic_presses",   "i32",  0, 16, 3, "",                "abort presses that end a hung program", NULL },
        { "panic_window_ns", "i64",  0, 6e10, 2e9, "ns",          "the time those presses must fall in", NULL },
        { "panic_grace_ns",  "i64",  0, 6e11, 1e10, "ns",         "no panic this long after the frame loop reported an abort", NULL },
        { "icon_sdl",        "bool", 0, 1, 0, "",                 "keep SDL's window icon instead of the header's", NULL },
        { "d3d11_video",     "bool", 0, 1, 0, "",                 "D3D11 device with video support and multithread protection", NULL },
        { "gamepads",        "bool", 0, 1, 0, "",                 "start SDL's gamepad subsystem and open every gamepad", NULL },
        { "raw_mice",        "bool", 0, 1, 0, "",                 "read each mouse's reports on a thread: per device, raw-timed (Windows, macOS, Linux X11)", NULL },
        { "keep_synthetic",  "bool", 0, 1, 0, "",                 "yscr_event_input() keeps the events SDL makes from another device (a pen's mouse events), flagged", NULL },
        { "key_dedup_ns",    "i64", -1, 1e9, 5e7, "ns",           "drop a key's second report within this time; 0 = 50 ms, -1 = off", NULL },
        { "onset_offset_ns", "i64", -1e9, 1e9, 0, "ns",           "added to every onset; from the photodiode test", NULL },
        { "min_tier",        "i32",  0, 3, 0, "",                 "flag flips whose tier is worse; 0 = off", NULL },
        { "depth",           "i32",  0, 8, 0, "vblank",           "vblanks from a present to its flip; 0 = from the path, else pinned", NULL },
        { "depth_learn",     "bool", 0, 1, 0, "",                 "let misses raise the depth (adds latency; not with a pin)", NULL },
        { "settle",          "enum", 0, 3, 0, "",                 "settling at open; auto: strict fullscreen, warn in a window",
          "auto=0,strict=1,warn=2,off=3" },
        { "settle_flips",    "i32",  0, 64, 6, "frame",           "clean flips in a row that settle the start", NULL },
        { "settle_min_ns",   "i64", -1, 6e10, 0, "ns",            "settle no sooner; 0 = 2.5 s in a window, none fullscreen; -1 = none", NULL },
        { "settle_max_ns",   "i64",  0, 6e10, 3000000000.0, "ns", "the settle cap from the open() call; 0 = 3 s fullscreen, 4 s window", NULL },
        { "x11_override_redirect", "bool", 0, 1, 0, "",           "Linux X11 fullscreen: an override-redirect window with the keyboard focus (flips under a compositor)", NULL },
        { "sim_period_ns",   "i64",  0, 1e10, 16666667, "ns",     "frame period of the simulated display", NULL },
        { "color_depth",     "i32",  0, 10, 0, "bit",             "bits per channel: 0 or 8, or 10 (METAL)", NULL }
    };
    if (n) *n = (int)(sizeof table / sizeof table[0]);
    return table;
}

#ifdef __cplusplus
}
#endif

#endif /* YSP_SCREEN_IMPLEMENTATION_GUARD */
#endif /* YSP_SCREEN_IMPLEMENTATION */

/* ------------------------------------------------------------------------
 * This software is available under the MIT-0 (MIT No Attribution) license.
 *
 * Copyright (c) 2026 ysp contributors
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY.
 * ------------------------------------------------------------------------ */
