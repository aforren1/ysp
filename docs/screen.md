# ysp/screen.h design notes

This note explains why `ysp/screen.h` has its current form and records
what was measured. The manual in the header tells you how to use it. The
plan that asked for the header is section 4.2 of
[rig_spec.md](rig_spec.md). The sections explain the design by topic:
the Windows swap paths, the grid, the depth, settling, the foreground,
flip hooks, the sync guard, aborts, input, the window thread, display
ids, the other backends and the bindings. [Decisions](#decisions) lists
the options that a measurement chose or reversed, and
[Measurements](#measurements) has the runs.

The numbers come from three machines:

- **The Iris Xe laptop (Windows).** A Windows 11 25H2 laptop (build 26200,
  i7-1360P) with an Intel Iris Xe that drives the internal 1920 x 1200
  panel and an NVIDIA RTX A500 with no outputs. The panel has only 60 Hz
  modes; SDL3 reports the refresh as 15413000/256880 Hz, 60.0008 Hz, and
  the vblank times agree with that to 1 ppm. ANGLE is the copy that ships
  with Docker Desktop's Electron front end, `2.1.23876 git hash:
  fffbc739779a`, not a pinned build. SDL3 is 3.4.0. The frame thread ran
  at `THREAD_PRIORITY_TIME_CRITICAL`.
- **The Linux desktop.** Described in
  [Linux X11: GLX_OML](#linux-x11-glx_oml).
- **The M2.** An Apple M2 Mac mini with the M27Q over HDMI, described in
  [macOS: the header owns the CAMetalLayer](#macos-the-header-owns-the-cametallayer).

No photodiode was attached to any of them, so every onset here is a
software timestamp: the vblank time the OS reports, not light on the
panel. The web backend's numbers are in [web.md](web.md).

## Windows: the header owns the swapchain

The spec first said "EGL through ANGLE via SDL3". That path was measured
and rejected.

With `SDL_HINT_OPENGL_ES_DRIVER` and `SDL_HINT_VIDEO_FORCE_EGL`, SDL3 makes
an ES 3.0 context through ANGLE on the window. ANGLE then makes the
window surface's swapchain itself, and its source (`NativeWindow11Win32.cpp`)
shows that an HWND surface is `DXGI_SWAP_EFFECT_SEQUENTIAL` with one
buffer, a blt-model swapchain. A blt-model swapchain has no frame
statistics in a window, no frame latency control, and can never get an
overlay plane or independent flip. Measured, fullscreen:

| | Result |
|---|---|
| `eglGetSyncValuesCHROMIUM` (advertised) | failed on 180 of 180 frames |
| 180 swaps, swap interval 1 | 3.6 s, about 50 Hz |
| one swap call | 0.4 to 54 ms |

So on Windows SDL3 makes only the window. The header makes a D3D11 device
on the adapter whose output shows the window, a
`DXGI_SWAP_EFFECT_FLIP_DISCARD` swapchain with two buffers, a frame latency
waitable object and `SetMaximumFrameLatency(1)`, and an ANGLE display on
that device (`EGL_ANGLE_device_creation_d3d11`). ANGLE draws into a pbuffer
made from swapchain buffer 0 (`EGL_ANGLE_d3d_texture_client_buffer`). In
D3D11's flip model only buffer 0 can be named, and it always aliases the
current back buffer; asking for buffer 1 gives `EGL_BAD_PARAMETER`. A
readback of the composed desktop with GDI after each flip found the frame's
own colors and the patch's own state on 40 of 40 frames, so the pbuffer
follows the rotation. (GDI read the levels scaled by about 0.55 by the
desktop's color path; the check compares states, not levels.)

The adapter matters on this laptop: the NVIDIA part has no output, so a
device on it would mean a copy between adapters and a composed path. The
header picks the adapter whose output holds the window's monitor.

DXGI's vblank time, `SyncQPCTime`, is a QueryPerformanceCounter value, the
counter `yrt_now_ns()` reads. `yrt_ticks_to_ns()` converts it with the
same arithmetic, so a flip's onset is on the ysp_rt clock with no
correlation.

The Windows 11 composition swapchain, the one native present-at-a-time
path, reports `IsPresentationSupported() = 1` and
`IsPresentationSupportedWithIndependentFlip() = 1` on this GPU. The
header has it as `YSCR_BACKEND_COMPOSITION`; see
[The composition swapchain](#the-composition-swapchain).

## flip_at does not wait for the flip

A flip's onset is known only after its vblank. Psychtoolbox's Flip blocks
until then, which puts the CPU work of the next frame after the scanout of
this one. `yscr_flip_at()` returns after the present call, and the record
completes in a later `yscr_begin()`, with `f.last` and the ring.
`yscr_wait_flip()` is the blocking form.

## The snap is the timeline's

`yscr_flip_at(t)` snaps `t` to the first vblank at or after
`t - lead x period`, with lead 0.5 by default: the nearest vblank. The frame
loop passes the predicted onset as `t`, and a predicted onset carries
noise. Under "the first vblank at or after `t`", a `t` one microsecond
after a vblank goes a frame late; [timeline.md](timeline.md)
measured 12% of frame-aligned targets a frame late at 2 us of noise for the
same rule, which is why the timeline dropped it. With one rule in both
headers, a flip and a timeline event at one time land on one frame.

## Holding a frame for a later vblank

Two ways were built and measured, the same frame loop asking for a vblank
0 to 4 frames ahead with the target up to 0.45 frame off the grid:

| Method | Path | Held frames checked | On the vblank asked | Early | Late | Header CPU in flip_at, p50 |
|---|---|---|---|---|---|---|
| Sleep on ysp_rt until just after vblank (planned - depth), then `Present(1)` | composed (window) | 2998 | 2998 | 0 | 0 | 3.3 us |
| same | overlay (fullscreen) | 1200 | 1200 | 0 | 0 | 2.8 us |
| `Present(SyncInterval = planned - last shown)` at once | composed | 2906 | 2711 | 143 | 52 | 2.7 us |
| same | overlay | 1800 | 605 | 795 | 400 | 1.8 us |

DXGI's sync interval holds the frame being presented, not the one on the
screen, so it cannot move a frame later. The sleep is the one kept; the
other was deleted. The sleep wakes on the grid, so the grid must stay on
the scanout's vblanks when DXGI reports times off them; see
[Held frames a vblank early](#held-frames-a-vblank-early).

## DXGI reports only the newest flip

`GetFrameStatistics` returns the statistics of the newest flip only, and
on the composed path it lags the vblank by about 1.8 ms. A flip that is
followed by another before the next read is never reported. In a hold run
in a window this left 358 of 3000 records without a statistic (12%). The
header reads the statistics before each present when a flip is due,
and once per vblank, 2.5 ms after it, while it waits to hold a frame. That
brought the hold run to 2 of 3000. A frame the caller made late by 20 ms
or more still hides the flip before it on the composed path (23 of 900
records in those runs); on the overlay path none was lost. Such a record
is flagged `YSCR_FLIP_ESTIMATED` and gets its planned vblank as onset.

## The patch is a ClearView

A scissored `glClear` through ANGLE, with the GL state it touches read
and restored, measured 6.3 us p50 for the reads and 8.5 us for the clear,
15.2 us per frame. On DXGI the patch is
`ID3D11DeviceContext1::ClearView` with one rectangle on the back buffer,
after ANGLE's flush, inside the present: 0.1 us of header time, no GL
state touched. The GL path stays for presenters that do not paint the
patch themselves.

## The composition swapchain

`YSCR_BACKEND_COMPOSITION` presents through the Windows 11
presentation manager (`IPresentationManager`) and a DirectComposition
visual. Each present carries a target time. The measurements in this
section come from two programs:

- a scratch probe in C++ with the SDK headers, which logs every present
  and every statistic;
- `examples/screen/flipstats.c` on the header's own C implementation.

All runs used the machine described at the top of this note. Most of
them ran in a 640 x 480 or 800 x 600 window kept on top, because a
window gets independent flip here too.

### Prior art

Two projects were read before the probe runs:

- [xzn/ntrviewer-hr](https://github.com/xzn/ntrviewer-hr),
  `ui_compositor_csc.c`. It is MIT-licensed: its practices were read and
  no code was copied. The headers are MIT-0, and MIT asks for its notice
  in every copy.
- FoggyBytes/StreamLight, `d3d11composition.cpp`. It is GPL-3.0: only
  notes on it were read, not its code.

Four of their practices agree with what the probe found, and the header
does the same:

- set the surface's source rectangle;
- wait for a buffer through its available event;
- call `SetTargetTime` before every present (the target persists across
  presents);
- read a displayed time only from an independent-flip statistic.

ntrviewer-hr also declares `GetDisplayedTime` with an output pointer, as
the header does. Neither project checked a target time against the
hardware.

### Canceled, skipped and missing presents

A first probe found three anomalies. Each has a measured cause.

| Anomaly | Cause | Evidence |
|---|---|---|
| 217 of 630 presents CANCELED | Two queued presents whose targets were the same vblank. The older one is canceled on the independent-flip path and SKIPPED on the composed path. In the first probe, a counter that counted a present twice let two presents be in flight | Pairs of presents aimed at one vblank, 150 pairs: the older present was canceled in 147 and skipped in 3 (independent path), and skipped in 150 of 150 (composed path). The newer present was shown in all 300 pairs |
| 215 of 630 presents with no statistic in one run, 0 in the next | The window was covered: a program started from the background does not get the foreground, and a covered window gets PresentStatus Queued but no display statistic | 300 asap presents with one in flight: 266 had only a Queued status when the window was behind others (34 shown), and 300 of 300 were shown with the window on top |
| Half the presents SKIPPED with target 0 and 3 buffers | With no throttle, the loop presented every 13.9 ms, so some vblanks had two presents ready, and the system skips all but the latest | 136 of 300 presents skipped |

So the header keeps one present in flight. It also completes a present
that gets no statistic within 3 periods as ESTIMATED and OCCLUDED, so a
covered window cannot stall the frame loop.

### Clock

The SDK calls the target time and the displayed time `SystemInterruptTime`.
On this machine both are QPC time in 100 ns units, not
`QueryInterruptTimePrecise()`. Interrupt time (biased or unbiased) was a
constant 20.03 ms behind QPC, and QPC runs at 10 MHz here.

- Targets passed as interrupt time put every frame 1.2 periods early:
  the 20 ms difference.
- Displayed times read as interrupt time sat 3.4 ms off the vblank. Read
  as QPC, they sit on it.

The header therefore passes `yrt_now_ns()` time divided by 100. On a
machine whose QPC does not run at 10 MHz this is unverified; the manual
says so in STATUS.

### The independent vblank source

D3DKMTWaitForVerticalBlankEvent returned early now and then, which put
extra wakes in the record. The probe instead polls `D3DKMTGetScanLine` on
a time-critical thread and stamps QPC when the scanout enters vertical
blank. Two numbers show how steady that stamp is:

- the median wake comes 0.5 to 2 us after the 10th-percentile wake;
- 4910 of 4910 stamps sat on a 16666.425 us grid.

### Quantization

Each cell targets vblank V + frac x period, with V at least `lead`
periods ahead, one present in flight, and 20 presents per cell. The
table gives where the frame was shown.

| Path, lead | frac -0.50 | -0.45 to +0.45 | +0.50 |
|---|---|---|---|
| independent, lead 0 | V 19/19 | V, 380 of 380 | V 18/20 |
| independent, leads 1, 2, 3, 5 | V-1 in 70 of 78 | V, 1520 of 1520 | V in 72 of 80 |
| composed, lead 0 | V+1 20/20 | V+1, 380 of 380 | V+1 20/20 |
| composed, leads 1, 2, 3, 5 | V-1 in 52 of 60 (lead 1: V) | V, 1520 of 1520 | V in 72 of 80 |

So the system shows a frame on the vblank nearest its target, and a
tie goes to the earlier vblank. That is ysp/timeline.h's lead-0.5 rule.
The quarter-period offset proposed in the design is therefore not used:
the header passes the planned vblank's own time.

The shortest lead that still met the target:

- on independent flip, the next vblank;
- on the composed path, the vblank after next.

### Queue depth

With 1, 2, 4 and 7 presents in flight, each aimed at the next free
vblank, 120 of 120 frames were shown on their target at every depth.
The queue accepts presents several frames ahead. The header keeps one in
flight anyway, and no `queue_ahead` mode was added: one in flight
dropped nothing in these runs, so queueing showed no benefit to measure.

### Is the onset an observation? (condition C)

| Path | Reported time minus the scanline vblank | Statistic arrival minus reported time | Late present (0.3 period after its target vblank) |
|---|---|---|---|
| independent flip: DisplayedTime | p50 +12.7 us, p99 +76.7 us (sweep, 2097 frames) | p50 +270 us, p99 +577 us | shown 1 or 2 vblanks late, 60 of 60, and the reported time moved with it |
| composed: DComp presentedStats.time | p50 +25.8 us, p99 +92.6 us (2100 frames) | p50 -15.3 ms, p99 -13.9 ms | shown 1 to 2 vblanks late, 60 of 60, and the reported time moved with it |

- **Independent flip.** The displayed time sits on the scanout's own
  vblank. It arrives a quarter of a millisecond after it and follows a
  late frame. It is an observation: tier 1.
- **Composed path.** The time also sits on a hardware vblank and follows
  a late frame. But it is reported about 15 ms before that vblank comes,
  so it is DWM's plan for the vblank it composed the frame for. It is not
  an observation of the scanout.
- **DWM load.** A second window cleared a 4096 x 4096 float target 8 and
  then 40 times per frame. DWM's own counters (`cFramesMissed`,
  `cFramesDropped`, `cFramesLate`) stayed at 0, so no DWM miss could be
  produced to see whether the record shows one.
- **Result.** A composed onset on COMPOSITION is DWM's claim. It is
  recorded with YSCR_FLIP_ONSET_PLANNED, tier 3.

### Reported times off the grid after a late frame

On the independent-flip path, a frame presented late was followed by
frames whose PresentDuration was 20.0, 19.4, 18.8 and so on, down to 16.67
ms over about ten frames. Over those frames the displayed time moved up
to 4.9 ms off the vblank grid, while the scanline's vblank entries stayed
on it. So what moved was the reported time, not a vblank of the
scanout; it looks like a panel that holds the vblank longer, as variable
refresh does, which the header does not enable. The probe of
[Held frames a vblank early](#held-frames-a-vblank-early) found the same
on DXGI_FLIP: times up to half a period off, the scanout's vblanks
steady, each frame flipped on the vblank nearest its time. The record
flags these flips GRID_UNSTABLE, and their tier is 2. Whether the panel's
light moves is not known without a photodiode.

### Path reports on DXGI_FLIP

`IDXGISwapChainMedia::GetFrameStatisticsMedia` is documented for media
swapchains, but the header calls it on an ordinary flip swapchain. Two
observations support its answer there:

- The path it reports changes when the conditions change. A window in
  the background was composed, and the same window taken to the
  foreground went to an overlay plane.
- The depth the header learns independently agrees with it: 2 vblanks
  on composed, 1 on overlay in fullscreen.

A small window put over ours did not force composition: the system kept
our frames on an overlay plane and composed only the other window. So
the forced-composed runs of COMPOSITION use the probe's own controls
instead, a premultiplied-alpha or rotated surface, which DWM composes.

## The grid

The core keeps a grid of vblanks per screen: a phase anchored on an OS
vblank time and a period fitted from the OS's times since the anchor
(THE GRID in the header). Every plan, snap and hold is on the grid, and
every record's vblank number is the grid's. The rules below keep the
grid on the scanout's vblanks when the OS reports times off them, and
across a gap without presents.

### Held frames a vblank early

Held frames on DXGI_FLIP showed off the grid and a vblank early when the
grid moved to every time DXGI reported. A probe found why. All runs
below: this laptop, fullscreen unless stated, AC power,
`screen_flipstats --hold` (0 to 4 vblanks ahead, targets up to 0.45
period off the grid), 1200 frames, idle unless stated, 2026-10-09.

The probe was a copy of the header that logged every DXGI statistic,
every present (the planned vblank, the depth, the wake time, the call
and return times, the grid at the wake) and every completion, and a
thread that polled `D3DKMTGetScanLine` and stamped each entry into
vertical blank (the independent vblank source of the COMPOSITION probe).
Results of one idle hold run (3730 scanout vblanks, 1200 flips):

- The scanout's vblanks were steady: intervals 16.608 to 16.725 ms, none
  more than 1% of a period off. No refresh was stretched.
- DXGI's `SyncQPCTime` was more than 0.5 ms off the nearest scanout
  vblank on 177 of 1199 statistics, by up to 8.3 ms (half a period),
  either way, in runs of 1 to 14 flips. Some were later than the time
  the statistic was read. In a run they sometimes drift back to the grid
  in small steps (4.89, 4.88, 4.81, 4.51 ms and so on), which looks like
  a stretched refresh but is not one.
- DXGI's `SyncRefreshCount` lost 146 of 3730 vblanks (about 1 in 25),
  always across a held frame.
- On all 1199, the scanout vblank nearest DXGI's time was the first one
  after the present call returned: the frame flipped where expected.

So the off-grid times and the lost counts are DXGI's errors, not the
display's. A grid anchored on every reported time and count moved to
the off-grid times: against the header's own plan (its planned vblank,
mapped to the nearest scanout vblank), 990 flips showed on the planned
vblank unflagged, 145 on the planned vblank flagged EARLY (the count had
lost a vblank), and 63 a vblank early, flagged EARLY; none early without
a flag. On all 63 early flips the grid at the wake was more than 0.45 ms
before the scanout's vblank (planned - depth): the hold woke before the
real vblank, and the present made it. The header's planning put them
early, not DXGI's presentation.

Every probe run logged the console display state
(`GUID_CONSOLE_DISPLAY_STATE`) and the session lock
(`WTSRegisterSessionNotification` and `WTSQuerySessionInformation`). The
display was on and the session unlocked from the start to the end of
every logged run, and the early flips came all the same. `--topmost`
sends one zero-size mouse move at the start to take the foreground.

The rule: a flip's vblank is the grid's nearest to the OS's time, not
the OS's count. A time within 1% of a period of the grid moves it; a
time off it is flagged GRID_UNSTABLE (tier 2), its onset is the grid's
vblank time, and the grid stays. 16 off-grid times in a row that agree
on a new phase move the grid there (DXGI's agreed on at most 5 in a row
in five runs), so a display whose timing changes is followed. When 48 of
the last 64 times are off the grid, the grid follows each time with the
OS's count (DXGI's held frames: at most 34 of 64). The sync guard gets
the OS's count in the grid's numbers. The stress runs with this rule are
in [Measurements](#windows-held-frames-under-stress).

### The grid after a gap

A grid that extrapolates its fitted period across a gap without
presents drifts off the vblanks. The window-thread probe
(`docs/winthread_probe.md` section 3.2) found, with the window thread on
and off and with the av probe's pump: after a gap of 10 s or more, the
first 16 records carried `YSCR_FLIP_GRID_UNSTABLE` at tier 2, the 17th
showed the grid moving to the OS's vblank times, and the onsets of the
flagged records were up to 1 ms late against the OS's times. On Windows
the header therefore anchors the grid on DWM's vblank after a gap (below).

#### The cause of the drift after a gap

`gapdiag.c` ([tests/probe/screen_gap/](../tests/probe/screen_gap/); its
README says how to build and run it and make these tables) wraps a
screen's presenter, so each OS vblank time is logged with the
grid's state before the core used it. It runs frames for a time, sleeps
the gap with no call, and runs 120 frames. COMPOSITION, fullscreen,
window thread ON, the laptop of this note, AC, 2026-10-26 23:2x to
2026-10-27 01:0x, through the timing guard:

| Frames before the gap | Gap | The grid's period before the gap, against the mode | The first OS time after the gap, off the grid | GRID_UNSTABLE after |
|---|---|---|---|---|
| 2 s | 30 s | -17.1 ppm | +530 us | 17 |
| 2 s | 10 s | +14.4 ppm | -154 us | 0 (within 1% of a period) |
| 60 s | 30 s | -0.4 ppm | +3 us | 0 |
| 2 s, DXGI_FLIP | 30 s | -12.0 ppm | +336 us | 17 |
| 60 s, DXGI_FLIP | 30 s | -0.2 ppm | -16 us | 0 |

The offset after the gap is the period's error times the gap. The grid
fits its period from the OS's times since its anchor (THE GRID); over the
first 2 s that fit was 1 to 41 ppm off the long-run rate, of either sign,
in 60 runs. The OS's times themselves wander: least-squares periods over
windows of the 60 s run (residuals 2 to 5 us within 1 s windows, 37 to 56
us within 10 s windows):

| Window of the run | Period against the mode |
|---|---|
| 0.0 to 1.0 s | -35.5 ppm |
| 1.0 to 2.0 s | -5.2 ppm |
| 2.0 to 3.0 s | +2.6 ppm |
| 3.0 to 4.0 s | +50.7 ppm |
| 4.0 to 5.0 s | +20.2 ppm |
| 5.0 to 7.5 s | -14.9 ppm |
| 7.5 to 10.0 s | +6.4 ppm |
| 10.0 to 20.0 s | -3.1 ppm |
| 20.0 to 30.0 s | -0.1 ppm |
| 30.0 to 40.0 s | +4.0 ppm |
| 40.0 to 50.0 s | +6.7 ppm |
| 50.0 to 60.0 s | +3.2 ppm |

So no fit over a few seconds predicts the vblanks 30 s later to the 1%
of a period (167 us) that keeps a time on the grid, and the rule that
protects the grid from DXGI's off-grid times (16 in a row before it
moves) then flags 16 records and moves on the 17th.

#### What the system knows during a gap

The same runs logged two other vblank sources every 20 ms or at each
vblank, from threads of the probe:

- The idle-wake waiter's wakes (COMPOSITION's `D3DKMTWaitForVerticalBlankEvent`):
  they track the vblanks through the gap, but each wake comes 7 to 173 us
  after the vblank (p10 to p90 in frames) and with a different spread
  while the host idles; a phase from them would need a latency model.
- DWM's vblank time (`DwmGetCompositionTimingInfo(NULL)`, `qpcVBlank`):
  within 4 us of the flip statistics' times before and after the gap on
  both backends (p10 to p90: -4.3 to +4.7 us fullscreen, -19 to +20 us in
  a window while the window was still composed, -8 to +7 us after), never
  older than 2 periods in 6,682 samples, and moving with the vblanks
  through the gap (the last sample of a gap within 1 to 19 us of the line
  of the OS's times after it). `qpcVBlank` is the next vblank, up to a
  period after the call (measured: 1 to 16 ms ahead), so the header takes
  it back one `qpcRefreshPeriod`.

#### The anchor on DWM's vblank

The candidate (feed the idle-wake waiter's times into the grid during the
gap) was not taken: the wakes carry a latency of tens of us that varies
with the CPU's load, they exist on COMPOSITION only, and the grid would
need a lock with the waiter's thread. DWM's time has no latency, works on
both backends, and is read once, on the frame thread:

- In `begin()`, after the completions and before the prediction, when the
  grid's newest OS time is 0.5 s old or more (a gap: within 0.5 s the
  grid holds to tens of us), the header reads DWM's vblank once for that
  gap.
- It takes it as an OS time (the anchor moves there, and the period's fit
  gains the gap as baseline) when it is newer than the grid's newest,
  at most 2 periods old, and within 1% of a period plus 100 ppm of the
  gap of the grid's vblank, at most a quarter period. Else it counts as
  refused and the grid extrapolates.
- DWM's timing is the primary display's: a screen on another display, or
  a refresh 0.5% off DWM's, does not ask. Two displays were not tried.
- `gap_anchors=N(max ...us, refused M)` in the describe line.

### No OS time at open

When open() gets no OS time during its black frames, it guesses the
grid. A guess that stays makes every record tier 3, and the sync guard
fires on flips that are on time: in runs started right after the session
was unlocked, every COMPOSITION run got no statistic during open's black
frames (0.7 s), and a kept guess gave same-refresh evidence 334 to 968
times; the same binary 10 minutes later gave tier 1 and no evidence. So
the first OS time replaces the guess, numbered as the guessed vblank
nearest it: frames planned on the guess keep their numbers, and that one
flip gives the guard no evidence. Settling needs an OS time
([Settling at open](#settling-at-open)), so a guessed grid fails it.

## Depth

A present shows `depth` vblanks after the vblank before the call. Measured:
1 on the overlay path (fullscreen), 2 on the composed path (a window). On
DXGI_FLIP, open() measures it: every present without a target counts
(DXGI shows a frame at the first vblank it can, held or not), and open()
presents black frames until three flips in a row agree, up to 40. A
window that has just gone fullscreen is composed for its first frames,
so a depth learned only from presents that went out at once was 2, and
the first held frames on the overlay path showed a vblank early (2 to 5
of the first frames of a run). After open the depth comes from the path,
never from misses; the miss-driven learner is opt-in.

### Depth from the path

A depth that rises after misses adds a vblank of latency from input to
photon in the middle of a task, and the task did not ask for it. So the
depth comes from the path, never from misses. All runs below: this
laptop, AC, fullscreen unless stated, the console display on and the
session unlocked from start to end of every run (logged with
`GUID_CONSOLE_DISPLAY_STATE` and the WTS session state), 2026-10-09.

| Case | Depth |
|---|---|
| open, DXGI_FLIP | measured: black frames until three flips in a row agree, but never above the smallest depth that 2 of them showed on the last path |
| open, COMPOSITION | the path's |
| a path change | the new path's: the depth measured at open on that path, else independent flip 1, DXGI overlay 1, COMPOSITION overlay 2, composed 2; an unknown path keeps it |
| a miss | none: a drop, flagged and counted, with its tier |
| DXGI_FLIP: a flip not held, on the grid, shown early | the depth it showed (lower only); the path keeps at least its table depth |
| `desc.depth = N` | N from open on: no measurement, no path following |
| `desc.depth_learn` | the miss-driven learner (opt-in, not with a pin): see [The learner](#the-learner-kept-opt-in) |

Each change writes a `YSCR_EV_DEPTH` ring record (old, new, reason: open,
path, pin, learner or early; the path; the frame whose record brought it), and
the describe line reads `depth=2(path,3 changes)`.

**A pin on a path that needs more.** Every flip shows a vblank after the
one planned: each record has `dropped` 1 and `f.onset` is a period early,
so the timeline is a frame off until the pin changes. On DXGI_FLIP the
loop still runs at one frame per vblank; on COMPOSITION, where the slot
frees at the flip, it can run at half rate. **A
pin above the path's depth** adds that latency and shows every frame on
time: on DXGI_FLIP the hold wakes at the path's depth, not the pin, and a
trigger is armed by the path's depth.

**COMPOSITION.** A depth that three misses raised to 2 on the
independent-flip path ran the loop at half rate until slack evidence
lowered it (see [The learner](#the-learner-kept-opt-in)). By default no
miss changes the depth and the independent-flip path is always 1, so
that cannot happen. On the composed path (2) the loop runs at
full rate, because DWM's statistic for a composed frame arrives about
15 ms before its vblank (see
[Is the onset an observation?](#is-the-onset-an-observation-condition-c)).
The overlay entry (2) rests on 2 of 2 COMPOSITION overlay frames that
showed on the vblank after next at depth 1 (see [Windows: latency](#windows-latency)). On
a backend that holds frames a depth too large costs latency only and one
too small drops every frame, so 2 is the safe side. In the windowed
COMPOSITION runs of
[Windows: held frames under stress](#windows-held-frames-under-stress)
(Iris Xe laptop, 2026-10-09), the path went to overlay for 2 or 3
frames at the start and came back, and the depth followed it both ways
(4 depth changes per run). Those runs dropped 1 frame (holds, idle) and
16 (holds with load, overruns and heavy frames; the fullscreen run of
that kind, with no depth change, dropped 17). The records do not say
which frames dropped, so a drop at a depth change is not ruled out.

### Early flips lower the depth (DXGI_FLIP)

ysp/video.h ran the path rule without this step in 39 runs
(docs/video.md, "Rerun: the early flips"), scanout as reference. In a
window in the foreground the system moved the window from the composed
path to an overlay plane 1.7 to 1.9 s after open; presents then showed
at depth 1, but `GetFrameStatisticsMedia` reported "composed" for 5 more
flips, so the path rule waited for the report: 6 early flips per run (a
vote of three flips in a row gave 3). In 3 of 9 windowed runs open()
learned 3 on the composed path, and nothing lowered it until the path
changed: 108 to 116 early flips.

DXGI shows a present at the first vblank it can, so a flip that was not
held and showed early proves the depth too high. Such a flip, at an OS
time on the grid (an off-grid DXGI time can map to the vblank before),
lowers the depth to what it showed. It only lowers, so it adds no
latency. The path's remembered depth keeps at least its table depth,
because the report may lag the flip. open() takes the smallest depth that
2 of its flips showed on the last path: a flip that waited behind the one
before it shows "this depth or less", and three such in a row gave 3.

Windowed DXGI_FLIP with this step, kept on top, scanout as reference:

| Run | Runs | Open's depth | Flips flagged EARLY per run | Where |
|---|---|---|---|---|
| no holds, 600 frames | 6 | 2 in 6 | 1, 1, 1, 1, 0, 1 | frames 6 to 8, the first after the move; then the depth fell |
| holds, 1200 frames | 3 | 2 in 3 | 2, 2, 0 | frames 3 and 4 (held flips do not lower it) |
| holds, load, overruns, heavy frames, 3600 frames | 1 | 2 | 3 | frames 3 to 5 |

open() did not learn 3 in these 10 runs, so the open rule is checked
only on the virtual clock, where an open at 3 on a display at 2 gives 1
or 2 early flips, not one per frame. The
scanout analysis also marks frames 0 to 6 early without a flag while the
window is still composed; it assumes a frame shows on the first vblank
after its present, which a composed frame does not.

### Two frames planned for one vblank

The screen keeps the vblank flip_at() last planned, and begin() and
flip_at() never plan at or before it. A flip shown on the vblank right
after the flip before it does not close a path change's window (for up
to 3 such flips). Two cases need these rules, both on a path whose depth
moves (a window that flaps between composed and overlay on DXGI_FLIP):

1. A flip planned at depth 2 when the depth has fallen to 1 shows a
   vblank early and completes. A begin() that kept "one frame per vblank"
   only against flips still in flight and the newest vblank shown would
   plan the next frame for the vblank the early frame had been planned
   for: two frames for one vblank, their predicted onsets 136 ns apart
   (the grid's period refit between the two begin() calls, not a
   different vblank).
2. After a path change the header adopts a new depth on one flip. The
   first flip on the new path can show on the vblank after the flip
   before it: it waited behind that flip in the queue, so its count
   matches the old depth (2). If that match closed the one-flip window,
   three flips in a row would have to vote the depth down: 3 early flips
   per fall.

On the virtual clock (a DXGI-like scripted presenter whose path moves
between composed and overlay every 9 presents, a random wait of up to a
third of a period per frame, 300 frames), the rules give 0 frames on the
vblank of the frame before and 16 early flips, each alone; without them,
16 frames on the vblank of the frame before and 48 early flips in runs
of 3. The price: the early frame stays on the screen for the vblank it
was planned for, so that vblank shows it a second time, where a second
frame would have been planned. The prediction stays monotone, which
ysp/timeline.h and ysp/video.h assume.

The rise by 2 is not a fault. When the depth rises, the flip planned at
the old depth shows late (a drop), and the frame after it is planned 2
vblanks on; its begin() runs before the drop's record completes, because
one frame is in flight. On the virtual clock every vblank that no frame
was planned for followed an early flip or preceded a late one.

A windowed DXGI_FLIP run (`--windowed --topmost`, AC, Docker Desktop
running; flipstats counts frames planned at or before the vblank of the
frame before) gave 0 such frames in 5400, 3 early and 4 dropped. The
window stayed on the overlay path except at start (6 to 8 composed
frames), so it saw few depth falls; the virtual clock is the evidence,
the window run only shows that nothing else broke.

### The learner: kept, opt-in

The miss-driven learner runs only with `desc.depth_learn` (see
[Depth from the path](#depth-from-the-path)).

On a backend that holds frames to their target, misses alone cannot
learn the depth. A present with a target waits for that target, so a
flip that is on time shows only that the depth it was given was enough.
When one miss raised the depth to 2, every flip "measured" 2, and with
one frame in flight the loop ran at half rate: 21.0 ms mean frame time
in a window, and 27.4 ms after overruns, where 16.7 ms was possible.
DXGI_FLIP has no such fault, because a DXGI present shows at the first
vblank it can. A try at one less after a run of on-time flips was
measured and replaced ([Decisions](#decisions)).

**The learner's rule: lower only on evidence.** For each path the header
counts the slack of every flip, on time and missed, in bins of a 32nd of
a period. The slack is the planned vblank's time minus the return of the
present call. A present at one depth less would have had one period less
slack. The header lowers the depth when, on 4 flips in a row, that
slack has been seen on time at least 8 times as often as a miss was
seen with as much slack or more. Three misses in a row raise the depth
by one. So a short run of system misses (the case that caused the half
rate) is undone in about 4 flips, from the evidence of the flips before
it, and no frame is put at risk to find out.

The evidence can be wrong in one case: the system's deadline grew after
the evidence was taken, at the same time as the misses that raised the
depth. Then the first flip at the lower depth misses. A miss within 4
flips of a lowering clears that path's on-time counts, so the same
evidence cannot cost a second frame, and the depth stays up until new
on-time evidence at that slack comes in. Counts halve every 4096 flips.
Each path keeps its last depth, so a window that moves between composed
and independent flip does not learn it again. On these backends open()
does not learn the depth: it starts at 1.

On a scripted display that holds frames to their target (a virtual
clock, a seeded random wait of up to a quarter period before each
flip): 3 system misses at depth 1, then the same display, gives 0
drops after the misses; a display that needs depth 2 from the misses on
gives 1 drop (the miss that cleared the evidence).

On the panel, `screen_flipstats --miss 300` gives 3 frames in a row
about 25 ms of GPU work every 300 frames: they miss their vblank with
the present on time, which is the system's lateness that raises the
depth. COMPOSITION, window kept on top, 7200 frames, on battery, with
the evidence rule: 72 of 72 heavy frames dropped, 1 other frame dropped,
69 other frames 2 or more vblanks after the one before. The heavy frames
drop by design. Each of the 24 episodes cost about 3 slow frames, not
60, and no frame outside them dropped because of the rule.

The learner is kept because a measurement showed a case where it beats
the default. `screen_flipstats --gpu N`
gives every frame N full-screen clears (steady GPU work); 900 and 1100
clears put the work near one period here. 600 frames per run, 3 runs per
cell (1 for 700), interleaved:

| Backend | GPU work | Default: dropped | Learner: dropped (+ early) | `desc.depth = 2`: dropped |
|---|---|---|---|---|
| DXGI_FLIP | 700 clears | 4 | 5 (+5) | 2 |
| DXGI_FLIP | 900 clears | 11, 46, 3 | 2 (+4), 4 (+3), 1 (+6) | 2, 0, 5 |
| DXGI_FLIP | 1100 clears | 5, 8, 4 (+4) | 3 (+4), 4 (+4), 2 (+4) | 1, 2, 2 |
| COMPOSITION | 700 clears | 3 | 3 | 0 |
| COMPOSITION | 900 clears | 6, 57, 49 | 3, 2, 3 | 46, 0, 0 |
| COMPOSITION | 1100 clears | 50, 28, 5 | 3, 6, 3 | 0, 36, 2 |

So it does beat the default there: with GPU work close to a period, the
default dropped up to 1 frame in 10 and the learner, at depth 2, 1 in 100
or fewer. A pin of 2 did as well in 12 of 14 runs, but dropped 36 and 46
in two COMPOSITION runs, where the learner (at 2) dropped at most 6. On
DXGI_FLIP the learner's early flips are at the start: after the window's
path change, it adopted 3 or 4 from one flip.

Where it costs: short runs of misses. `--miss 120` (3 frames of about
25 ms of GPU work every 120), 1200 frames, and the stress run
(holds, 4 load threads, a 25 ms overrun in 1 of 30, `--miss 120`), 3600
frames:

| Run | Backend | Rule | Heavy frames dropped | Other frames dropped | Early | Depth changes | Other frames 2 or more vblanks after the one before |
|---|---|---|---|---|---|---|---|
| misses | DXGI_FLIP | default | 26 of 30 | 0 | 0 | 0 | 0 |
| misses | DXGI_FLIP | learner | 30 of 30 | 0 | 30 | 20 | 10 |
| misses | COMPOSITION | default | 28 of 30 | 0 | 0 | 0 | 0 |
| misses | COMPOSITION | learner | 30 of 30 | 0 | 0 | 19 | 29 |
| stress | DXGI_FLIP | default | 42 of 90 | 0 | 0 | 0 | (holds) |
| stress | DXGI_FLIP | learner | 42 of 90 | 0 | 4 | 3 | (holds) |
| stress | COMPOSITION | default | 16 of 90 | 0 | 0 | 0 | (holds) |
| stress | COMPOSITION | learner | 17 of 90 | 0 | 0 | 0 | (holds) |

The learner is kept as `desc.depth_learn`, off by default: it is the
choice for a loop whose GPU work per frame is close to a period and that
accepts a depth (and latency) that moves; a loop that knows it needs 2
can pin it, with the two COMPOSITION outliers above as the caveat.

## AUTO and the tiers

### AUTO

AUTO picks COMPOSITION where it opens and the presentation factory
reports independent flip for the window's output, else DXGI_FLIP.

COMPOSITION was better in a window on every measure but the cost of the
present call: fewer drops, no early flips, fewer flips without a
statistic, a lower p99. In fullscreen on the quiet machine it did as
well, not better (2.36 against 2.33 us p99, no drop on either, the same
latency to the next vblank). In fullscreen with load, misses and holds,
COMPOSITION dropped fewer heavy frames, showed none early and had no
off-grid time. The condition for the choice was that 10-minute runs of
both show COMPOSITION no worse on prediction p99, drops, early or late
flips, or tiers; they did not show it worse
([AUTO's 10-minute runs](#windows-autos-10-minute-runs)). A task can
still ask for either backend by name.

The caveats:

- The present call costs about twice as much (463 against 222 us mean),
  from the frame's 16.7 ms.
- Windows 11 x64 only; elsewhere AUTO is DXGI_FLIP, and the describe
  line says why.
- On COMPOSITION a composed or overlay frame's onset is DWM's plan (tier
  3), where DXGI_FLIP's composed onset is tier 2. AUTO takes COMPOSITION
  only where independent flip is supported, but the path can still move.
- A covered window gets no statistic on COMPOSITION (ESTIMATED,
  OCCLUDED, tier 3).
- One machine: the Iris Xe at 60 Hz. No photodiode run: every onset here
  is the OS's time, not light.

### Tiers

| Tier | Backend and path | Why, from the measurements |
|---|---|---|
| 1 | DXGI_FLIP overlay or independent flip | DXGI's vblank time on a flip the OS made; prediction p99 2.3 us |
| 1 | COMPOSITION independent flip | DisplayedTime 13 us after the scanline vblank at p50, 77 us at p99, and it moves with a late frame |
| 2 | DXGI_FLIP composed | DWM's vblank time; not checked against another source |
| 2 | any flip whose OS time is off the vblank grid (GRID_UNSTABLE); its onset is the grid's vblank | DXGI's times of held frames up to half a period off the scanout's vblanks, which stayed on the grid |
| 3 | COMPOSITION composed or overlay frame (ONSET_PLANNED) | DWM reports the time about 15 ms before the vblank |
| 3 | any ESTIMATED flip | no OS time at all: the planned vblank |
| SIM | the simulated display | no display |

Where the scheme does not fit: tier 1 on COMPOSITION rests on 2097
frames against the scanline on one machine, and its p99 of 77 us is
larger than DXGI_FLIP's prediction error, so "tier 1" does not mean the
same error bound on both backends. `desc.min_tier` flags flips; it does
not stop a run, because a path can change in the middle of a trial and
only the caller knows what to do with that trial.

### Display off and a locked session

Not measured: what DXGI_FLIP and COMPOSITION do while the display is off
or the session is locked (presents shown or not, vblank times simulated,
OCCLUDED). A rig can blank its display in the middle of a session. A
design was weighed and not built: the header would register for
`GUID_CONSOLE_DISPLAY_STATE` and session lock notices on its window,
write a ring record at each change, and give the flips planned meanwhile
a flag and tier 3. A rig runs a session on an awake machine; the case
matters only to unattended measurement runs like the ones here, which
log the display and lock state themselves.

### Hand test: display off and lock

1. Set the display to turn off after 1 minute on AC.
2. Run `screen_flipstats --backend dxgi --frames 7200 --hold --csv a.csv`
   and do not touch the machine; the display turns off after 1 minute.
3. Run it again and lock the session (Windows+L) after 30 s, unlock after
   30 s.
4. Record the paths, flags, tiers and drops of the records over the off
   or locked interval, against the time of the change.

## Settling at open

Psychtoolbox's `OpenWindow` collects at least 50 valid flip intervals (up
to 5 s) and requires a small spread before it trusts the refresh.
`yscr_open()` settles the display, as SETTLE in the header describes: it
presents black frames until the conditions below hold. The warm-up alone
(black frames until three flips agree on the depth, at most 40) does not
settle the start of a run, as the measurements below show.

### What the start of a run does

All runs: this laptop, AC, the guard held, the console display on and the
session unlocked in every run (logged per run), 2026-10-09. The probe
(`C:\tmp\psy-work\settle\settle.c`, not in the repository) is the header
with the warm-up only (no settling) and two log hooks. It logs every OS
statistic, every completed present with
its plan, every record, the grid at each `yscr_begin()`, the ring's path
and depth records, and the scanout's vblanks (`D3DKMTGetScanLine` on its
own thread). One open per process, then 5 s of frames at `f.onset`, idle,
no holds. "In front": the program sent one input event before the open, so
the window was in the foreground from its creation (20 opens per
configuration, interleaved; 5 more per configuration not kept on top gave
the same results). "Covered": started from the background, so the window
was under another window during open and came to the front after it (9
opens per configuration).

Time from the `yscr_open()` call to the moment each condition starts and
stays true to the end of the 5 s, in front, ms, median / p95 / max:

| Configuration | `yscr_open()` | Depth fixed | Path fixed | All flips tier 1 | No early, late or estimated record |
|---|---|---|---|---|---|
| DXGI_FLIP fullscreen | 322 / 419 / 469 | at the end of open | 205 / 302 / 352 | 255 / 352 / 402 | at the end of open |
| DXGI_FLIP window 800 x 600 | 306 / 456 / 562 | 504 / 582 / 627 | 554 / 631 / 661 | 554 / 631 / 661 | 537 / 615 / 661 |
| COMPOSITION fullscreen | 395 / 505 / 538 | at the end of open | 328 / 438 / 470 | 328 / 438 / 470 | 328 / 438 / 470 |
| COMPOSITION window | 460 / 531 / 532 | 566 / 647 / 648 | 566 / 647 / 648 | 477 / 564 / 565 | 469 / 547 / 548 |
| AUTO fullscreen (COMPOSITION) | 394 / 438 / 505 | at the end of open | 327 / 371 / 438 | 327 / 371 / 438 | 327 / 371 / 438 |

- The grid was anchored on an OS time during open in every run, within
  about 0.1 ms of the scanout (the scanout poll's own noise).
- DXGI_FLIP in a window: the system moved the window from the composed
  path to an overlay plane at 0.50 to 0.66 s. Each run had 1 EARLY, 1
  dropped and 3 ESTIMATED records in its first frames. The move at 1.7 to
  1.9 s of docs/video.md (decode load) did not come in 34 idle window
  opens.
- COMPOSITION in a window: after each independent-flip statistic, a
  second statistic for the same present came, as an overlay frame planned
  for the next vblank. Taken as new, each changed the path and the depth:
  9 to 13 depth changes and 13 to 17 path changes per open, on frames 0
  to 5. The records stayed clean. So a statistic for a present that
  already completed is stale and changes no path (below).
- Covered, COMPOSITION: no statistic during open, so open presented its
  cap of 40 black frames (2.2 s). Then the OS times were up to 7.6 ms off
  the scanout's vblanks and stayed GRID_UNSTABLE past 7 s in 4 of 9
  fullscreen runs. DXGI_FLIP gets statistics for a covered window: its
  covered runs settled as the ones in front did.

The spread of the vblank intervals (OS times, each interval divided by the
vblanks it spans), from the first OS time, over 100 opens in front:

| Intervals | SD, us, median / p95 / max | Mean minus the scanout's period, us, median / max |
|---|---|---|
| 5 | 4.1 / 13.1 / 16.6 | 2.09 / 14.36 |
| 10 | 6.0 / 12.6 / 16.6 | 1.48 / 9.62 |
| 20 | 5.5 / 10.1 / 12.6 | 1.64 / 5.36 |
| 50 | 4.6 / 7.2 / 8.4 | 0.80 / 2.74 |
| 200 | 2.7 / 3.9 / 4.4 | 0.29 / 0.60 |

Once settled, the SD of 50 intervals is about 1 us (p99 1.1 us). The 20
opens not kept on top had at most 13.5 us and 6.7 us at 20 intervals.
After a covered COMPOSITION open the SD of 50 intervals reached 170 to
1800 us. Psychtoolbox's default limit, 1 ms, would pass all of these; the
interval count is what costs time. So the rule takes 20 intervals (about
0.33 s at 60 Hz) and limits of 50 us and 10 us.

### The settling rule

| Condition | Value | Why |
|---|---|---|
| An OS vblank time | the grid is not a guess | A guessed grid made every record tier 3 ([No OS time at open](#no-os-time-at-open)). |
| Clean flips in a row | 6 (`desc.settle_flips`): an OS statistic, on the grid, not early, not late, tier 1 fullscreen or 2 in a window, one path, one depth | Simulated on every run: 3 in a row settled 14 of 20 COMPOSITION window opens before a path flap; 6 or more never settled before a bad flip. |
| Spread | the last 20 intervals: SD at most 50 us, mean within 10 us of the mode's period | The table above: 4 times the largest SD in front, and well under the drift after a covered open. The mean catches a mode whose period is not the panel's. |
| Minimum time | 2.5 s in a window, none fullscreen (`desc.settle_min_ns`) | The move to an overlay at 1.7 to 1.9 s under decode load (docs/video.md). |
| Cap | 3 s fullscreen, 4 s in a window (`desc.settle_max_ns`), from the `yscr_open()` call | Fullscreen settled by 0.8 s in every simulated open in front. A window's cap is 1.5 s above its minimum, and above the slowest window seen (2.95 s, covered). |
| At the cap | AUTO: open fails fullscreen (STRICT), opens with a warning in a window (WARN); `desc.settle`, `YSP_SETTLE` | A fullscreen screen is the measured run, and its onsets on an unsettled display are not measurements; a window is a development run. Not measured. |

Every outcome is recorded, so a skipped or failed settling cannot pass
unseen (Psychtoolbox's `SkipSyncTests` is easy to leave on): the
describe line (`settle=0.66s(24 flips)`, `settle=SKIPPED(env
YSP_SETTLE=off)`, `settle=FAILED(grid,flip41,2/6-clean,warn)` with
`WARNING=not-settled`, `settle=ABORTED(...)`), one `YSCR_EV_SETTLE` ring
record, and `yscr_settle_check()`. The describe line goes into the header
of each example's data file. Settle frames are not records. The SIM
backend and a presenter without OS vblank times skip settling.

A statistic for a present that already completed is stale and changes no
path, so the second statistics of a COMPOSITION window change nothing.

Simulated on the 120 opens in front, the rule settled every one and no
bad flip came after it: fullscreen DXGI_FLIP 555 / 652 / 702 ms (median /
p95 / max), COMPOSITION 661 / 772 / 804 ms, windows 1.01 s with a 1 s
minimum in the simulation. Covered, COMPOSITION: 21 of 27 settled at 2.7
to 3.0 s, 6 reached the cap, and the rule named the spread or the grid.
The opens of the header itself are in
[Measurements](#windows-settling-at-open).

### Compiles during settling

`yscr_open()` settles for 0.5 to 0.8 s fullscreen and 2.5 s in a window;
then `ygfx_open()` compiles its 14 programs (2.2 s with a cold cache on
AC, 2.8 to 3.2 s on battery). ANGLE exposes `GL_KHR_parallel_shader_compile`
here and compiles on its own threads: `ygfx_open()` submits every program
before it asks for a status. A probe (not in the
repository) submitted gfx's programs at the first
settle frame, let settling go on, and asked for the statuses after
`yscr_open()`. No program cache, 10 opens each, interleaved, AC, ms from
the `yscr_open()` call:

| | Settled | gfx ready, median (range) |
|---|---|---|
| Fullscreen, one after the other | 667 to 782 | 2900 (2854 to 3022; 1 run 5404) |
| Fullscreen, compiles during settling | 648 to 808 | 2700 (2604 to 3523; 1 run 5257) |
| Window, one after the other | 2503 to 2516 | 4683 (4628 to 4702; 1 run 7148) |
| Window, compiles during settling | 2505 to 2516 | 2730 (2662 to 3361; 1 run 5237) |

So the compiles run during settling, fullscreen and in a window: the
median time to gfx ready was 200 ms shorter fullscreen and 1.95 s shorter
in a window.

#### The hook

`desc.on_context` (a function and its context pointer) is the whole API in
this header. `yscr_open()` calls it once, when the GL context exists and
before the warm-up's first present. ysp/gfx.h's
`ygfx_open_start()` goes in it: it submits every program and returns, and
`ygfx_open()` after `yscr_open()` waits for the statuses.

- A callback in each settle frame was the other candidate. Nothing has to
  run per frame (the compiles run on ANGLE's threads), so a call once is
  enough, and a per-frame call would let a caller's work change the load
  that settling measures.
- Settling as a state (the sketch below) would also give the time, but it
  moves the strict failure into the frame loop and every example must wait
  for it. The hook keeps "`yscr_open()` returned, so the display is
  settled".
- The hook's time is added to the cap. Without that, a hook that holds the
  thread (a compile without parallel compile, 2 s or more) would fail a
  strict fullscreen open on time it did not spend settling. The minimum
  stays from the `yscr_open()` call: the move of a window to an overlay
  counts from the window's creation.
- After the hook, `yscr_open()` binds the default framebuffer:
  `ygfx_open_start()` leaves its scene target bound, and the black frames
  of the warm-up and settling would clear that target and present a back
  buffer that nobody cleared.
- `yscr_open()` can fail after the hook (strict settling). Then the
  context is gone with every object the hook made: ysp/gfx.h's
  `ygfx_close()` frees its memory and deletes nothing, and `ygfx_open()`
  on the started handle fails and says so.

#### Before or after the warm-up

The warm-up (6 or more black frames, about 0.2 s) measures the depth and
anchors the grid. All runs in this section: this laptop (Iris Xe, Docker's
ANGLE 2.1.23876), on battery (the guard logged it; AC was not available),
the guard held, the session unlocked and the console display on in every
run (logged by the probe), the window in front (one input event before the
open), 2026-10-10. The probe (`C:\tmp\psy-work\pc\ovl.c`, not in the
repository) opens a screen with the given backend, opens the gfx one after
the other or through the hook, primes it, and draws 120 to 180 frames of a
drifting gabor, counting records that are early, late, estimated, off the
grid or dropped. Cold cache: an empty file cache folder before each open.

Hook before against after the warm-up, cold cache, 5 opens each, ms from
the `yscr_open()` call, median (range):

| Configuration | Hook at, before / after | gfx ready, before | gfx ready, after |
|---|---|---|---|
| COMPOSITION fullscreen | 225 to 256 / 464 to 596 | 3484 (3297 to 3576) | 3703 (3563 to 3883) |
| COMPOSITION window | 212 to 333 / 438 to 463 | 3423 (3366 to 4042) | 3778 (3589 to 3929) |
| DXGI_FLIP fullscreen | 229 to 323 / 399 to 430 | 3645 (3357 to 3811) | 3537 (3494 to 3705) |
| DXGI_FLIP window | 214 to 263 / 368 to 563 | 3432 (3321 to 3647) | 3696 (3548 to 3758) |

All 40 settled; each configuration ended on one path (independent flip on
COMPOSITION, overlay on DXGI_FLIP) at depth 1, before as after. So the
hook runs before the warm-up (0.2 s more for the compiles; DXGI_FLIP
fullscreen's difference is within its spread). The times with and
without the hook are in
[Measurements](#windows-compiles-during-settling).

#### Without parallel compile

`ygfx_open_start()` submits only when the backend reports
`caps.parallel_compile` (the extension in the GL context's list).
Otherwise it makes nothing, and `ygfx_open()` does the whole open after
settling. A test seam hides the extension; COMPOSITION, cold cache, 5
opens each, ms from the `yscr_open()` call, median (range):

| | gfx ready, one after the other | gfx ready, hook without the extension |
|---|---|---|
| Fullscreen | 3802 (3735 to 3871) | 4073 (3752 to 4256) |
| Window | 5348 (5270 to 5583) | 5297 (5278 to 5354) |

The ranges overlap. The describe line says
`open_start=serial(no GL_KHR_parallel_shader_compile)`, and the settle
token shows `hook=0.000s`.

### Settling as a state (not built)

`yscr_open()` would return after the warm-up; `yscr_begin()` would hand
out frames with `f.settling` set until the rule holds, and then report the
outcome (a strict failure as an error from `yscr_begin()`). The caller
compiles, uploads and loads the pack, and may draw a loading screen,
meanwhile.

- For callers: every loop must check `f.settling` and not start a trial;
  `yscr_open()` would not prove the display fit; the strict failure would
  move from open to the frame loop; the describe line is final only after
  settling. Settle frames are not records, so `f.index` must not count
  them, and `f.done` must hide them, as it hides them in open.
- For the examples: each one's first trial must wait for settling, and
  the data header written at open must be written after it.
- Risks: content drawn during settling changes the GPU load that settling
  measures (a heavy loading screen could fail it or pass it under load
  that the trials do not have); a caller that ignores the flag runs trials
  on an unsettled display; ysp/timeline.h anchors must not use settle
  frames; the abort path and the panic watchdog run in a new state.

## The foreground

Windows gives the foreground, and with it the keyboard, only to some
programs: the foreground program and the programs it starts, the program
that got the last input, and a few more cases. A single
`SDL_RaiseWindow()` whose result nobody checks leaves a refused window
behind other programs, with the keys going to them. So
`desc.foreground` AUTO forces the raise in fullscreen and honors the OS
policy in a window; HONOR and FORCE set it. The describe line and the
settle record say how the window got the foreground.

### Launches measured

All runs: this laptop, AC, the guard held, the session unlocked and the
display on in every run, the user idle for 0.6 to 1.3 s (the probe's own
input). The probe (not in the repository)
opens a fullscreen screen with the default settling, runs 150 frames and
closes. A second program (`victim.c`) has the foreground and a text box
with the keyboard focus before each open. 1 s after the open, one F24 key
goes to the foreground window, and one more after the close. "Forced" is
`SDL_HINT_FORCE_RAISEWINDOW`, set by the probe or by the header. The
foreground lock time-out is the system's (2147483647 ms).

| Launch | Default policy | Forced |
|---|---|---|
| A program in front starts it (a terminal) | granted 5 of 5 | granted 5 of 5 |
| A background process starts it (the shell of a tool) | refused 6 of 7 | foreground 9 of 9 |
| A detached process (parent gone) starts it | refused 7 of 7 | foreground 9 of 9 |
| Task Scheduler, `/it`, a program without a console | refused 7 of 7 | foreground 7 of 7 |
| Task Scheduler, a console program, or a `.cmd` file | granted 10 of 10 | granted 10 of 10 |

The scheduler's console window took the foreground first, so the program
it started was granted. Over all launches from the background without a
console: refused 20 of 21 (the probe's default and HONOR), and forcing
got the foreground 25 of 25.

When the OS refused:

- Settling passed in every run (0.49 to 0.57 s, 22 presents), every flip
  was an independent flip, tier 1, and no record was bad. So settling does
  not detect it.
- The other program's window and the taskbar were above the screen's
  window in the z-order.
- The F24 key went to the other program in all 20. The screen got no key
  event, so Shift+Esc would not reach it either.

When the raise was forced:

- The key went to the screen.
- After the close, the foreground went to a third program (here the code
  editor), not to the program that had it, in 9 of 9 runs from the
  background without a hand-back. That program's text box kept no focus.
- With `SetForegroundWindow()` to the previous window at the close, while
  the screen still had the foreground, it went back in 15 of 15 runs, and
  the key reached it.

A window of 800 x 600 behaved the same (2 runs per cell): refused from
the background, settled at 2.5 s, the key to the other program.

### The foreground rule

- AUTO: FORCE fullscreen, HONOR in a window. A fullscreen screen is the
  participant's whole display; a program that started it from a scheduler
  or a remote tool wants it in front. A window shares the desktop with
  the operator, so the OS policy stands.
- The header asks once with SDL's default. If the OS refuses and the mode
  is FORCE, it sets the hint, raises again and puts the hint back as it
  was (the caller's value, or unset). So "forced" in the record means the
  OS refused first.
- `close()` gives the foreground back to the window that had it before the
  open, but only after a forced raise, while the screen still has it, and
  while that window exists.
- A refused foreground does not fail `yscr_open()`. The describe line adds
  `WARNING=not-foreground`; settling decides whether the display is fit.

With the rule, 24 launches of the matrix above with
`desc.foreground` HONOR and FORCE: every record said granted, forced or
refused as the OS did, and the foreground went back to the previous
window 24 of 24. AUTO from the background: 3 forced, 1 granted
fullscreen; refused in a window.

### Hand tests

1. Start `screen_flipstats` from a terminal in front: `foreground=granted`.
2. Start it with `schtasks /create /tn t /tr "<path>\screen_flipstats.exe
   --frames 300" /sc once /st 23:59 /it` and `schtasks /run /tn t` while
   another window is in front: `foreground=granted` (its console takes the
   foreground first).
3. Start it from a background process, for example
   `Start-Process -WindowStyle Hidden` in a script that a scheduler runs, or
   over a remote shell into the console session: `foreground=forced`; at
   the end the window that was in front has the keyboard again.
4. The same with `--windowed`: `foreground=refused` and
   `WARNING=not-foreground`.

### The next screen's raise

`close()` calls `AllowSetForegroundWindow` for its own process while its
window has the foreground, so the next screen in that process gets the
foreground as the first did.

Windows lets a thread that has the foreground window give the foreground
to its next window. With the window thread OFF, the caller's thread
makes every window, so the right goes from one screen to the next. With
ON, the window thread ends at the last close, and the next open's window
belongs to a new thread, which has no right of its own. Without the
call, the raise was refused, the window opened behind the other
programs, and DWM gave its flips no statistics because another window
covered it: one Python process (ysp-vis) that opened a 1280 x 720 window
three times, one after another, got `foreground=granted` for the first
and `foreground=refused` for the second and the third, each of their 120
records `PATH_UNKNOWN`, `ESTIMATED|OCCLUDED`, tier 3. With OFF, all three
were granted. Fullscreen (AUTO is FORCE there) the second and the third
raise were refused too, and the forced raise took the foreground:
`foreground=forced`, the records good.

The other option measured, a window thread that lives on after the last
close, also granted every screen ([Decisions](#decisions)). It keeps a
thread and a hidden window after the last screen, and a MEX file that a
host unloads would have to stop it; the call keeps no state, and the
right belongs to the process, so it holds across a module unload. The
right goes only from a screen that has the foreground: when the user
gave input to another program, or a forced raise gave the foreground
back at close (FOREGROUND), the next screen in a window is refused. The
runs are in [Measurements](#windows-the-next-screens-raise).

## The first frame after a gap

ysp/gfx.h found the first frame after a setup of 2 s or more late or
dropped in 21 of 22 runs (docs/gfx.md). The cause is not the program or
the GPU. It is the composition swapchain after a time without a present.

### The probe

A probe (not in the repository) opens a fullscreen
screen (settled), then repeats items in a random order: 30 frames, a gap
of G seconds without a present, then frame M0 and 9 more. The scanout's
own vblanks are polled with `D3DKMTGetScanLine` on a thread. Modes of the
gap: sleep; the frame thread busy (as a shader compile); GPU work into an
offscreen target with `glFinish()` every 4 ms; black frames on every
vblank; one black frame every 100 or 250 ms; 1 or 2 black frames just
before M0; M0 targeted one vblank later; a thread in
`D3DKMTWaitForVerticalBlankEvent` during the gap. This laptop, AC,
2026-10-09 and 10, 4 to 6 repetitions per item.

M0 late or dropped:

| Gap, sleep | COMPOSITION | DXGI_FLIP |
|---|---|---|
| 0 to 50 ms | 0 of 26 | 0 of 17 |
| 67 ms | 6 of 6 | 0 of 3 |
| 83 ms to 3 s | 66 of 66 | 0 of 51 |

Other modes, COMPOSITION, gap 0.5 and 2.5 s:

| During the gap | M0 late or dropped |
|---|---|
| frame thread busy | 7 of 8 |
| GPU work, no present | 8 of 8 |
| a black frame every 250 ms / 100 ms | 7 of 8 / 8 of 8 |
| a black frame on every vblank | 0 of 8 |
| 1 or 2 black frames before M0 | 0 of 22 (the first black frame dropped instead) |
| M0 targeted one vblank later | 0 of 12 |
| a thread waiting on the vblank event | 0 of 12 |

Every late M0 was one vblank late (dropped 1), on independent flip, tier
1, with 10 to 16 ms between the present call's return and the planned
vblank; the present call took 0.4 to 0.9 ms, as on other frames. The
scanout's vblank intervals stayed within 1 to 50 us of the period through
every gap, and the vblanks after a gap were within 4 us of the grid of
those before it: the panel did not stop or shift (no self-refresh exit, no
refresh change), and the grid needs no new anchor. CPU and GPU load do not
matter; only the time without a present does, from about 4 vblanks. A
waiter on the display's vblank event during the gap removes it; so the
likely cause is that the vblank event (its interrupt) goes idle when
nothing waits on it, and the first present after that misses its target.
That cause is inferred, not observed. DXGI_FLIP waits on its own
frame-latency object, which may explain why it is not affected.

### The mitigation

The header keeps the waiter, on COMPOSITION only (IDLE WAKE in the
header): keep-alive frames, a warm frame and a later plan also worked,
at a cost to the caller ([Decisions](#decisions)). The waiter changes no
frame and no prediction. With it: 0 of 36 M0 late or dropped after gaps
of 67 ms to 2 s, 0 of 30 with the other modes. A failed wait (display
off) backs off 4 ms; `close()` waits 250 ms for the thread and otherwise
leaves it its state.

## Between frames

GL from the caller between `flip()` and the next `begin()` must not
wait on a buffer that is on the screen. With the shown buffer left
bound, `ygfx_prime()` called after `flip()` and before the next
`begin()` or `wait_flip()` blocked for 18 s to more than 5 minutes.

### The cause of the wait on a shown buffer

On COMPOSITION, `begin()` binds a free presentation buffer as
framebuffer 0, and `flip()` presents it. A buffer on the screen is
released only when a newer present replaces it or when another window
covers ours. `ygfx_prime()` draws its output pass into framebuffer 0 and
then reads a pixel, so with the shown buffer still bound the GPU waited
for the release. A read alone did not wait; a write did. DXGI_FLIP draws
into its own texture and copies it at the present, so it did not wait.
Not the foreground: a window that was refused and covered did not wait,
and a window in front did.

With the shown buffer left bound, this laptop, AC, `prime_c.c` (not in
the repository: one frame, then the prime; 800 x 600 or fullscreen; in
front means raised with FORCE and still in front at the prime):

| Before the prime | In front, COMPOSITION | Other |
|---|---|---|
| nothing (at once), 1 s of sleep, or 60 more frames | more than 90 s in 4 of 4 (window and fullscreen, window thread ON and OFF); 47 and 56 s in 2 more, until another window covered ours | covered: 45 ms to 1.8 s (40 runs); DXGI_FLIP: 100 and 137 ms |
| `yscr_wait_flip()` | 64 ms | |

`ygfx_read_scene()`, `ygfx_read_output()` and `glFinish()` at the same
point took 1.4 to 2.8 ms. A Python repro through ysp-vis: more than
90 s in 3 of 3 runs in front, 4 to 6 ms in 5 covered ones.

### The park

`flip()` binds a buffer that no present holds right after the present:
the first free one of the other two, by `IsAvailable`, as `begin()`
does. `begin()` takes that buffer first when it is still free, so it is
current already. When no buffer is free, no surface is current until
`yscr_bind()` or `begin()` finds one, and draws into framebuffer 0 then
do nothing. Over 7200 presents in front (4 runs of 1800 frames) and all
the runs below, a buffer was free at every present.

- **What a draw between frames shows:** nothing. The buffer is not
  presented until a `begin()` takes it, and a frame draws every pixel.
- **The reads.** `ygfx_read_output()` reads framebuffer 0 after `end()`
  and before `flip()`, as documented; after `flip()` it reads the parked
  buffer, which holds an older frame on COMPOSITION and the last frame on
  DXGI_FLIP. GL STATE says that framebuffer 0 holds nothing defined
  after `flip()`. `ygfx_read_scene()` reads the gfx's own target, and
  `ygfx_prime()` draws into the parked buffer and reads its own target.
  Capture copies in `end()`, before the flip.
- **Not changed:** DXGI_FLIP, the web backend and SIM. The code is in the
  COMPOSITION presenter only.

Rejected: binding a free buffer only in `yscr_bind()`, which
`ygfx_prime()` calls. That costs nothing in the frame, but GL from the
caller between frames without `yscr_bind()` would still wait for
minutes.

### Cost

The park, timed with QPC around it (`flipstats --backend composition`,
1800 frames a run): p50 13.2 to 16.2 us, p99 42 to 97 us, max 165 to
252 us, in 4 runs in a window in front, 4 fullscreen and 2 covered. It
runs after the present call has returned, so the frame is queued
already. In 4 runs of 1800 frames each, without and with the park: no
drop, every record tier 1; the present zone p50 554 to 632 us without
and 588 to 616 us with it; the header's own cost at p50 inside the
run-to-run spread (in `begin()` 10.5 to 12.3 us without, 10.3 to 11.7
with; in `flip()` 5.3 to 6.2 without, 5.1 to 5.9 with).

### With the park

The same machine:

- C, `prime_c.c` in front: 38.7 to 101.7 ms in 7 of 7 primes after a
  flip (window and fullscreen, ON and OFF; at once and after 60 frames).
- A clear and a pixel read of framebuffer 0 between `flip()` and
  `begin()` in front, at once, after 1 s and after `wait_flip()`, window
  and fullscreen, ON and OFF (`screen_window_test --only between`): 0.7
  to 1.8 ms in 24 of 24 on COMPOSITION, 0.9 to 17.0 ms in 12 of 12 on
  DXGI_FLIP (two runs). Without the park the first one did not return in
  10 s.
- Python through ysp-vis, CPython 3.14.3, in front: a prime right after
  a flip took 1 to 3 ms (window and fullscreen, ON and OFF, 9 runs), with
  no `yscr_wait_flip()` before it.
- MATLAB R2023a (`test_mex_vis_window.m`): a prime right after a flip in
  front, with no `wait_flip`, took under 1 s.

### No free buffer after a present

With no buffer free after a present, no surface is current until
`yscr_bind()` or `begin()` finds one. That case never came in the runs.
A test seam makes it come: `YSCR__COMP_IS_AVAILABLE(c, k, ok)` is the
buffer query (by default `IsAvailable`), and a test can define it before
it includes the header to report every buffer busy.

`screen_window_test --only nofree`, COMPOSITION in front, window thread
OFF and ON: a frame whose present finds no buffer free (the flag is set
after `begin()`: set before it, `begin()` itself finds none and waits),
then:

- framebuffer 0 is `GL_FRAMEBUFFER_UNDEFINED`: no surface is current;
- a clear and a pixel read return at once (0.0 ms; a 10 s watchdog ends
  the test with a FAIL line otherwise), the read sets
  `GL_INVALID_FRAMEBUFFER_OPERATION`, and the pixel buffer is unchanged;
- `yscr_bind()` while every buffer is busy leaves no surface current;
  with the flag cleared, `yscr_bind()` binds a buffer
  (`GL_FRAMEBUFFER_COMPLETE`);
- a `begin()` right after a present with none free returns `YSCR_OK`
  with a complete framebuffer 0, and 30 more frames and `wait_flip()`
  run.

With the shown buffer left bound when none is free, the draw between
frames waited until the test's 10 s watchdog ended it: the case the
fallback exists for.

### At the end of settling

Settling ends after a flip. If the back buffer bound at the end of
`yscr_open()` were the one just presented, a `ygfx_prime()` right after
`ygfx_open()` would draw into it, and the GPU would wait for the
presentation to release it, which no later present does: every such
program hung in its `glReadPixels()` on COMPOSITION (gfx_hello,
gfx_trial and a probe; 20 of 20). So `yscr_open()` holds a free slot at
the end of settling, as at the end of the warm-up. With it, the case of
[The first frame after a gap](#the-first-frame-after-a-gap) (a cold
program cache, 2.2 s of compiles after `yscr_open()`): frame 0 late or
dropped in 0 of 8 gfxwarm runs with and without the prime, and in 2 of
25 runs of the compile probe (1 dropped, 1 a late target; with and
without the waiter alike, 1 of 12 each).

## Flip hooks

Codes (pixels the header writes into the frame for a device to read),
triggers (callbacks on a worker at a flip's onset) and the after-flip
hooks. All runs in the first three subsections: the Iris Xe laptop, on
battery, Balanced power plan, `screen_flipstats` built with MSVC 19.4
/O2, 2026-10-05, under the shared measurement lock.

### What VPixx devices read from the frame

| Code | Pixels | Where | Bits | Source |
|---|---|---|---|---|
| Pixel Mode | 1 | the top-left pixel of each frame | digital out 0 to 7 from red, 8 to 15 green, 16 to 23 blue; modes RGB, GB, B | [VPixx, Sending Triggers with Pixel Mode](https://docs.vpixx.com/vocal/sending-triggers-with-pixel-mode), [Datapixx('EnablePixelMode')](http://psychtoolbox.org/docs/Datapixx-EnablePixelMode) |
| Pixel sync | "at least 8" recommended, caller-defined RGB | a raster line set with `DPxSetVidPsyncRasterLine`; Psychtoolbox draws it on scanline 0 from x = 10 and blanks that line | all 24 bits of each pixel compared | [VPixx, Example: sending a digital trigger on Pixel Sync](https://docs.vpixx.com/vocal/example-sending-a-digital-trigger-on-pixel-sync), [libdpx](https://www.vpixx.com/manuals/libdpx/html/libdpx.html), [PsychDataPixx.m](https://raw.githubusercontent.com/Psychtoolbox-3/Psychtoolbox-3/beta/Psychtoolbox/PsychHardware/DatapixxToolbox/DatapixxBasic/PsychDataPixx.m) |

VPixx also documents a "stereo blue line" for the VIEWPixx /3D
([Setting up a 3D display](https://docs.vpixx.com/matlab/setting-up-a-3d-display));
its pixels were not found in the pages read, so there is no preset. The
pages read do not say in which DATAPixx video modes Pixel Mode works or
whether pixel sync searches a whole line. Both presets
(`yscr_slot_pixel_mode`, `yscr_slot_psync`) follow the sources above.

### Codes

| Run | Backend, path | Frames | Self test | Read back | Differed | Codes zone, mean / p50 / p99 us | Code risk |
|---|---|---|---|---|---|---|---|
| ROW by ClearView per pixel, fullscreen, 1 min | DXGI_FLIP, overlay | 3600 | pass | 720 | 0 | 3.82 / 3.10 / 18.3 | 0x0002 (advanced color) |
| same | COMPOSITION, independent | 3600 | pass | 720 | 0 | 4.24 / 3.20 / 14.8 | 0x0002 |
| ROW by UpdateSubresource, fullscreen, 30 s | DXGI_FLIP, overlay | 1800 | pass | 360 | 0 | 5.31 / 3.90 / 22.5 | 0x0002 |

Each frame drew a 1-pixel Pixel Mode code and an 8-pixel pixel-sync row,
and read them back every 10 flips. The zone is the CPU time of the D3D11
calls, including the staging copy on read-back frames. One ClearView per
pixel was cheaper for 8 pixels, so rows of up to 8 pixels use it and
longer ones use UpdateSubresource; the longer case was not timed.

The read-back and the self test see the back buffer only. The describe
line on this laptop says `color=wcg`: Windows runs auto color management
on the internal panel, so DWM and the display kernel convert colors, and
every code here carries `CODE_RISK_ADVANCED_COLOR`. No device has read a
code from this laptop.

### Triggers

One trigger per frame on a TIME_CRITICAL worker; the callback did
nothing. "Moved" counts triggers armed or re-armed for another vblank;
"GPU moved" those moved by the fence check, with how many of those
frames were in fact late.

| Run | Backend, path | Frames | Moved | GPU moved (frame late) | Fired early | Fired late |
|---|---|---|---|---|---|---|
| fullscreen, codes, 1 min | DXGI_FLIP, overlay | 3600 | 0 | off | 0 | 0 |
| fullscreen, codes, 1 min | COMPOSITION, independent | 3600 | 0 | off | 0 | 0 |
| window, `--miss 300`, no fence | DXGI_FLIP | 7200 | 62 | off | 72 | 0 |
| window, `--miss 300`, fence | DXGI_FLIP | 7200 | 137 | 71 (70) | 0 | 0 |
| window, `--miss 300`, fence | COMPOSITION | 7200 | 70 | 70 (70) | 1 | 0 |
| window, idle, fence | COMPOSITION | 7200 | 0 | 0 | 1 | 0 |
| fullscreen, idle, fence, 1 min | DXGI_FLIP, overlay | 3600 | 0 | 0 | 0 | 0 |

- `--miss 300` gives 3 frames in a row 25 ms of GPU work every 300
  frames. Without the fence every one of their triggers fired a frame
  early (72 of 72); the after-flip hook and the ring said so. With the
  fence, 140 of 142 were moved before they fired; the other 2 were frames
  whose drop the fence could not see.
- The 62 moves on DXGI_FLIP without the fence are the window's path
  changes: a flip shown a vblank early (EARLY) completes before its
  trigger fires, and the trigger moves to it.
- No false move: no trigger fired after its frame (fired late 0), and no
  GPU move in 10800 idle frames. The fence stays off by default because
  this is one GPU.
- The flip cost is 4.5 us with codes and no triggers. A trigger's cost
  is its arming; see [The trigger tail](#the-trigger-tail).
- A trigger whose record completed before it fired is reported PENDING
  by the after-flip hook: 0 to 3 in 3600 fullscreen frames, up to 131 in
  7200 windowed frames with path changes.
- "Fired late" in the table is a mismatch (YSCR_TRIG_FIRED_LATE: the
  trigger fired, then its frame was shown a vblank EARLIER), not the
  worker's lateness, which is "fired minus deadline" in
  [Measurements](#windows-triggers).

### The trigger tail

The trigger worker's lateness at the vblank, and the cost of arming a
trigger, set where the worker runs and how it is armed. All runs on AC
power (`power: AC` in the flipstats output), Balanced plan, the laptop
panel only, 800 x 600 window unless the row says fullscreen. "Late"
here means fired minus deadline over 20 us.

The split. `yscr_trigger_info` has `woke_ns` (the clock as ysp/rt.h's
worker entered the job, after its spin) and `lock_ns` (the wait for the
trigger lock). Fired minus deadline = wake (ysp/rt.h's own lateness) +
lock + dispatch.

| Run (DXGI_FLIP, window, 1200 frames) | Fired - deadline p50 / p99 / max us | Wake p99 / max | Lock p99 / max | Dispatch p99 / max |
|---|---|---|---|---|
| default | 0.76 / 18.4 / 356 | 17.7 / 356 | 0.4 / 1.2 | 1.4 / 7.8 |
| channel offset 4 ms (deadline off the vblank) | 0.52 / 1.74 / 32.6 | 0.40 / 31.7 | 0.3 / 9.9 | 0.8 / 8.7 |
| spin window 3 ms (default 1.2 ms) | 1.10 / 48.7 / 215 | 47.3 / 215 | 0.5 / 2.4 | 1.6 / 4.8 |

- The lock is not the cause: its wait is at most 13 us in every run.
  The whole tail is in the wake.
- The spin window is not the cause: 3 ms does no better than 1.2 ms.
- The tail is tied to the vblank: with the deadline 4 ms after it, p99
  falls from 18 to 50 us to 1.7 us.
- Repeated default runs vary widely: p99 18 to 240 us, max 0.36 to 23
  ms, in 20 to 30 s windows minutes apart.

Where the time goes. A probe (not kept) armed ysp/rt.h's worker 300
us early and spun to the deadline inside the job, logging every gap over
5 us between two clock reads, with the CPU before and after and the
thread's cycle count (QueryThreadCycleTime) across the gap. In 1800
frames: 962 gaps over 20 us, 740 of them starting 50 to 100 us before
the vblank time, 643 crossing the deadline, 50 to 400 us long. Across a
gap the thread ran almost no cycles and stayed on its CPU (2 of 962
moved). The thread was stopped on its CPU while something else ran
there: an interrupt or a DPC, or a thread of higher priority.

- Not a thread of priority 16 (dwm.exe has 3, csrss.exe 2): with the
  worker raised to 18 by MMCSS ("Pro Audio", critical), the tail stayed
  (p99 166 and 241 us against 108 and 223 us without, alternated).
- A DPC: `% DPC Time` per CPU (typeperf, 1 s samples) shows 2 to 3% of
  one P-core (330 to 500 us per frame at 60 Hz) during a run, on the CPU
  the worker spun on (CPUs 0 to 2 in that run). Pinned to E-core 10, the
  DPC ran on P-cores 2 and 4 and the worker fired at p99 5.4 us.
- Pinned per CPU (900 frames each): CPU 0 p50 31 us, CPU 1 p50 35 us
  (the same core), CPU 2 p99 292 us, CPU 3 p99 206 us, CPU 4 p99 120 us,
  CPU 6 p99 4.2 us, CPU 10 p99 6.1 us, CPU 15 p99 7.2 us. A pinned
  thread cannot move off a CPU that is taken: max 0.4 to 48 ms.

So the cause: ysp/rt.h's worker prefers the P-cores, and on this laptop
the display's vblank DPC runs on a P-core, often the one the worker is
spinning on. Raising the priority cannot help against a DPC.

Placement trials (window, 1200 frames each, with the self-arming below):

- A soft CPU set (SetThreadSelectedCpuSets) of the E-cores did not keep
  the worker there: Windows still ran it on P-cores 0 to 6, p99 37 and
  132 us.
- A hard mask of the 8 E-cores: p99 2.1 and 2.6 us, 6 and 7 triggers over
  20 us late. A mask of 4 E-cores did as well (1.3 and 2.9 us); CPUs
  12 to 15 once gave p99 2.8 ms. The gap probe with the 8 E-core mask: 4
  and 0 gaps over 20 us before the deadline, none crossing it.
- Pinned to E-core 10: p99 1.0 and 1.7 us, but a pin cannot leave its CPU.

So on Windows on a hybrid CPU, the worker's on_start sets a hard
affinity mask of the E-cores (all logical CPUs below the highest
EfficiencyClass) and drops ysp/rt.h's P-core CPU sets. `trigger_cpu = -1`
keeps ysp/rt.h's placement; `k > 0` pins.

Arming cost. With a submit per trigger, `yscr.trigarm` was 3.8 us mean
on AC (8 us on battery), of which `yscr.trigsubmit` (yrt_worker_submit:
the worker's lock, an event and a condition variable) was 3.3 us. The
trigger lock itself was uncontended. So the arming cost is the wake-up,
not the lock, and a lock-free job slot would not remove it. So after a
flip trigger fires, the worker arms itself 50 us before the next
vblank's deadline (`YSCR__SPEC_EARLY_NS`), and the frame thread submits
only when its wake is earlier than the one armed. In steady state the
frame thread never submits; the worker wakes 50 us early, finds nothing
due, and re-arms itself for the real deadline. With no trigger in the
next frame the worker spins one window for nothing. Every state change
is under the one lock, and a FIRING job cannot move.

Lock waits. `yscr__lock` tries the lock first and records a
`yscr.lockwait` zone only when it has to wait: 0 to 15 waits in 1200 to
3600 frames, at most 2.1 us. The runs with both changes are in
[Measurements](#windows-triggers).

### Where the trigger worker runs: the rule and this machine

The rule is: keep the trigger worker off the CPUs that service the
display's vblank DPC. A DPC preempts every thread at any priority, so a
worker that spins on that CPU at the vblank waits until the DPC ends.

The E-cores are this machine's answer to that rule, not the rule. The
measurements that justify it here (i7-1360P, Iris Xe, Windows 11,
Balanced, AC; all above):

- The gap probe: in 1800 frames, 740 gaps over 20 us started 50 to 100
  us before the vblank, 643 crossed the deadline, 50 to 400 us long, with
  the worker's thread running almost no cycles and not changing CPU.
- `% DPC Time` per processor during a run: 2 to 3% of one P-core (330
  to 500 us per frame), on the P-cores the worker ran on; with the worker
  pinned to E-core 10, the DPC ran on P-cores 2 and 4 and the worker
  fired at p99 5.4 us.
- MMCSS priority 18 did not remove the tail, so it is not a thread.
- A hard mask of the E-cores: p99 1 to 3 us in every run with it.

On another machine this can differ. A CPU of one core type has no
E-cores; the default is then ysp/rt.h's placement, which can share a CPU
with the DPC. Another GPU or driver can route its interrupt elsewhere, an
administrator can set the device's MSI interrupt affinity policy, and
Windows can steer the interrupt toward a CPU that is awake. On such a
machine the E-cores may be the busy ones. To check a rig: run
`screen_flipstats --trigger` (it prints the triggers over 20 us late per
CPU) and `typeperf "\Processor(*)\% DPC Time"` during the run, and set
`desc.trigger_cpu` from what they show.

Not built: a diagnostic at open that samples the DPC count or DPC
time of each CPU for about 0.5 s while the swap path flips, and places
the worker on the CPUs with the least. The documented way is PDH (the
counters `\Processor(*)\DPCs Queued/sec` and `% DPC Time`, as typeperf
reads them), which needs no privilege. The undocumented ways are
NtQuerySystemInformation with SystemProcessorPerformanceInformation
(per-CPU DPC and interrupt time in fields the SDK calls Reserved1) or
SystemInterruptInformation (per-CPU DPC counts). The cost of the sample
at open, and whether 0.5 s finds the vblank DPC's CPU every time, are
not measured.

### The OS gamma ramp

`examples/screen/gamma.c`, without changing what is shown: the laptop's
ramp is the 8-bit identity; setting the same ramp again and reading it
back was exact; GetDeviceGammaRamp took 0.8 to 20 ms (the first call is
slow), SetDeviceGammaRamp 4.6 to 18 ms. Because the ramp was already the
identity, no fullscreen run set one, and the identity path of
`yscr_open` did not run on hardware. Microsoft documents that
SetDeviceGammaRamp can report success without setting a ramp, that other
programs and the OS may overwrite it, that display events reset it, and
that it is undefined under HDR
([SetDeviceGammaRamp](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-setdevicegammaramp)).
No primary source says whether it acts on independent-flip or overlay
frames, or how it combines with Night Light, which uses the GPU color
pipeline ([display calibration pipeline](https://learn.microsoft.com/en-us/windows/win32/wcs/display-calibration-mhc));
that needs a capture card or light, and is not claimed.

### ysp/video.h's requests

- `yscr_frame.done`, `n_done`, `done_lost`: every record completed
  since the begin() before, in ring order, including those completed in
  flip_at() during a hold and the ESTIMATED ones. In two windowed
  DXGI_FLIP runs, f.done carried 3599 of 3600 and 5399 of 5400 records
  (the last completes in close()).
- `yscr_native()`: the D3D11 device and immediate context, ANGLE's EGL
  display, the adapter LUID. Borrowed pointers, valid until close(); the
  device is free-threaded, the context is the frame thread's and ANGLE's.
  In the windowed runs all three were set and the LUID was
  00000000:0001e8e6. `desc.d3d11_video` gives the device VIDEO_SUPPORT
  and multithread protection ([The video device](#the-video-device)).

## Driver-forced vsync off: the sync guard

A driver panel can force vsync off for every program: AMD Software "Wait
for Vertical Refresh: Always off", NVIDIA Control Panel "Vertical sync:
Off", Intel Graphics "Vertical Sync: Speed", and Mesa's `vblank_mode=0`
on Linux. If such a setting overrides the header's flip-model
`Present(1)`, frames tear or are discarded, and the flip records still
look like measurements. `docs/rig_spec.md` section 13 asked for a guard.
Prior art: the SDL frame pacing sample (TylerGlaiel/SDL-Frame-Pacing-Sample)
detects "not actually vsynced" from the drift between measured and
snapped frame times. Read for the idea only; no code is copied. The
header has a record per flip with an OS time and count, so the guard
reads those. The rule's parts and their reasons are in
[Decisions](#the-sync-guards-rule).

The flags field of the ring's mode word has 10 bits, so YSCR_FLIP_UNSYNCED
(0x1000) is not in it, as for CODE_AT_RISK and TEXT_INPUT; the tier
there is 3, and the YSCR_EV_UNSYNCED record marks the flip.

### The cases the rule separates

On the virtual clock (the core test), a driver with vsync forced off,
played four ways, fires the guard once each, by the rule its evidence
feeds:

| Scripted driver | Fires | Evidence |
|---|---|---|
| 1: each present flips at once, reported at the vblank of its own refresh (DXGI's vblank-stamped statistics) | FLIPS at frame 31 | no wait on every flip |
| 2: each present flips 0 to 3/4 of a period after the call, as the GPU finishes, reported at that time with the next vblank's count | FLIPS | torn, then same refresh and no wait as the grid follows the tears |
| 3: a backend that holds frames to their target, with the target ignored: 3 presents a refresh, each reported | FLIPS | same refresh |
| 4: as 3, only the newest present of a refresh reported (the others discarded) | RATE | under 32 of 64 per flip |

Then the legitimate paths, each 600 frames: reported times that stretch
after each late frame; a composed path with drops, held frames,
preemption and missing statistics; a backend that holds frames to their
target, with planned onsets, skipped presents and a path and depth that
flap; vblanks that themselves stretch, with held frames; a timestamp 30%
of a period early on one flip in 3 (evidence on a third of the flips,
under the threshold; a threshold of 16 fires); two flips in flight with
a statistic for one present in 3. None fires, and all but the jittered
one give no evidence at all. The SIM backend in real time gives none.

### On this laptop

Windows 11, Iris Xe, 60 Hz, AC, no driver setting changed, 2026-10-09.
`screen_flipstats --frames 3600 --load 4 --overrun 25 --miss 120 --hold`
(load threads, overruns in 1 frame of 30, heavy GPU frames, held frames
0 to 4 vblanks ahead), 3600 flips each:

| Backend and window | Path | Drops | Off grid | Evidence: same refresh, no wait, torn | Most in one window of 64 |
|---|---|---|---|---|---|
| DXGI_FLIP fullscreen | overlay | 42 | 409 | 0, 3, 8 | 2 |
| DXGI_FLIP window (kept on top: overlay) | overlay | 40 | 433 | 0, 5, 13 | 3 |
| DXGI_FLIP fullscreen, a small window over a corner from frame 300 | overlay | 41 | 429 | 0, 2, 18 | 3 |
| COMPOSITION fullscreen | independent flip | 17 | 0 | 0, 0, 0 | 0 |
| COMPOSITION window | independent flip | 16 | 0 | 0, 0, 0 | 0 |
| COMPOSITION, covered corner, on top | independent flip | 16 | 0 | 0, 0, 0 | 0 |

`screen_sync_check --no-flicker --seconds 5`: DXGI_FLIP windowed
(composed, 11 path changes, 165 estimated flips), DXGI_FLIP fullscreen
(overlay) and COMPOSITION fullscreen (independent flip): 1.00 flips per
refresh, no evidence. The guard never fired on this machine. In these
runs the grid moved to every DXGI time, so the held frames on DXGI_FLIP
were recorded off the grid and a vblank early (EARLY on 285 to 313 flips
a run), and the evidence came with them. The vblanks were not off the
grid; DXGI's times were. With the grid rule of
[Held frames a vblank early](#held-frames-a-vblank-early) the same
stress runs gave no guard evidence.

### Not known

- Whether any driver panel overrides a flip-model `Present(1)`, on
  DXGI_FLIP or COMPOSITION. No panel setting was changed: the Intel
  setting is a hand test (below); AMD and NVIDIA need their hardware
  (the RTX A500 here has no output); Mesa needs the X11 backend.
- A driver that tears but reports the next vblank's count and time gives
  no evidence. `examples/screen/sync_check.c` shows the tear to the eye.
- Whether the Intel "Speed" mode (application-unaware triple buffering)
  discards frames under the header's paced loop. On DXGI_FLIP the core
  holds each present until its vblank's slot, so no two presents meet in
  one refresh, and nothing is lost.

### Hand test: the Intel setting

1. Run `screen_sync_check --no-flicker` (or without `--no-flicker` if no
   one with photosensitive epilepsy can see the screen). Expect "verdict:
   synced", an even pattern and a bar in one piece.
2. In Intel Graphics Software, set Vertical Sync for
   `screen_sync_check.exe` (or globally) to Off, then to Speed. Run step 1
   again for each, also with `--backend composition` and `--windowed`.
3. Record: the verdict and the guard's evidence, and whether the bar
   broke or bands crossed the screen. A torn screen with "verdict: synced"
   is the limit above.
4. Set Vertical Sync back to the application's choice.

## Aborts and the panic

The abort is the caller's edge to end a run from the keyboard; the
panic ends or releases a program that does not answer. Measured on
2026-10-06, the Iris Xe laptop, on AC, unless a subsection says
otherwise. Keys were sent with SendInput only while the test's own
window (or its ghost) was the foreground window.

### The abort combination

Psychtoolbox has no abort key by default. PsychoPy ends on Esc alone,
which participants press by accident. The default here is Shift+Esc: an
operator presses
it with one hand, and a participant does not press it by accident. The
other reserved Esc combinations are taken by Windows: Ctrl+Esc opens
Start, Alt+Esc switches windows, and Ctrl+Shift+Esc opens Task Manager.

An abort is reported once (an edge), not while it lasts. The caller can
ask the operator and then continue, and `while (yscr_begin(...) ==
YSCR_OK)` still ends at the first abort.

begin() does not peek at SDL's queue: a loop that reads its events with
`yscr_poll()` before begin() would remove the Esc before begin() saw it.
The header uses `SDL_AddEventWatch`, which SDL calls for each event as it
is queued, so the header sees every event. The watch can run on SDL's
raw-input thread, so the abort state is a lock-free log of 16 entries
with atomic sequence numbers. begin() reads it with one atomic load when
nothing is new.

With `SDL_HINT_WINDOWS_RAW_KEYBOARD` on, SDL 3.4 can report a key twice:
once from its raw-input thread and once from the message loop, 0.1 to
11 ms apart. A probe with 8 F24 keys gave 8 key-downs from each thread
and 16 from `SDL_PollEvent`; with the hint off, it gave 8. Only keys sent
by virtual-key code (no scan code) come twice (see "The double key report
has one cause"). The abort counts a press only after a key-up of the same
key, and treats reports within 50 ms as one press.

`examples/screen/abort.c` (a child process with a 320 x 200 window that
reads its events with `yscr_poll()` before begin()):

| Case | Result |
|---|---|
| Esc alone | no abort |
| Shift+Esc | one abort; stamped 0.12 to 0.70 ms after SendInput (5 runs) |
| Shift+Esc held with 8 repeats | one abort |
| 3 presses after the loop reported press 1 | 3 more aborts, 1 press each; no panic; exit 0 |

Alt+F4 was not sent: if the focus moved, it would close another program.
The core test checks it through the feed. The header sets
`SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4` to "0", so SDL does not turn Alt+F4
into a close request. The header reports it as its own reason, and the
caller can ignore it.

### The panic watchdog

The gesture is Shift+Esc three times within 2 s, which is
what people do when a program seems stuck. The abort and the panic use
one combination.

The watchdog uses a low-level keyboard hook (`WH_KEYBOARD_LL`) on its
own thread, not `RegisterHotKey`. RegisterHotKey takes the combination
for the whole system, hides it from SDL (so press 1 would not be an
abort), fails when another program holds it, and fires whatever window
has the focus. The hook sees every key, passes every key on, and
consumes nothing. It counts a press only while a window of this process
is in front. The thread sleeps in GetMessage; the hook does a few
compares and posts the panic to its own thread.

Two questions were decided by measurement (a probe, not kept in the
tree):

- **Ghost windows.** A window that pumps no messages for 4.5 s is
  marked hung. At 5.0 s the foreground window became a window of class
  "Ghost" owned by another process (dwm). A foreground check by process
  alone would then miss every press. The hook also accepts a "Ghost"
  window while one of the screens' windows is hung. The header does not
  call `DisableProcessWindowsGhosting()`, which would change the process
  for its whole life.
- **Hook removal.** `LowLevelHooksTimeout` is not set on this machine
  (the default applies). A test hook that stalled for 1.5 s on one key
  was still called for the next two keys. The header does not reinstall
  the hook.

The rule against data loss: no panic while a begin() has reported an
abort within the last 10 s. A begin() heartbeat was considered: it would
kill a program that is outside its frame loop (loading, saving) at the
wrong moment, and that program is not hung. The acknowledgement shows
whether the program answers the abort itself.

The display mode: ChangeDisplaySettingsExW from the watchdog thread
blocked for more than 1 s. A display change sends to every window, and
the hung window does not answer. The desktop mode came back 1.21 s
after press 3 with that call, and 1.16 and 1.18 s after press 3 without
it. In both cases Windows put the mode back while the process was ending
(the end itself takes about 1.2 s with a D3D11 device). The call was
taken out.

| Case (`screen_abort.c`) | Result |
|---|---|
| hung window, 3 presses 300 ms apart | exit code 99, 28 to 85 ms after press 3 (5 runs); panic_fn ran; the gamma entry was put back |
| hung 7 s (ghost window in front), 3 presses | the same, 35 to 79 ms (4 runs) |
| hung, Shift+Esc held with 8 repeats | no panic; then 3 presses: exit 99 |
| fullscreen 1680 x 1050 on the 1920 x 1200 desktop, hung, 3 presses | exit 99; desktop mode back 1.16 and 1.18 s after press 3 (2 runs of this build, 1.21 s with the removed call; about 3 s of a dark gray screen each) |

The gamma entry was the display's current ramp (the identity), so the
restore changed nothing that could be seen. The ramp of a real switch
was not set on hardware (see "The OS gamma ramp").

Keys on SDL's raw path with the hook armed and not armed, interleaved,
`screen_input.c --panic`, 199 F24 keys each (restamped minus sent, ms):

| Run | Hook | mean | p50 | p99 | max |
|---|---|---|---|---|---|
| 1 | off | 0.492 | 0.459 | 1.019 | 2.441 |
| 1 | armed | 0.310 | 0.303 | 0.696 | 0.730 |
| 2 | off | 0.365 | 0.347 | 1.074 | 1.075 |
| 2 | armed | 0.326 | 0.311 | 0.555 | 0.625 |
| 3 | off | 0.464 | 0.367 | 1.826 | 3.197 |
| 3 | armed | 0.327 | 0.305 | 0.669 | 0.851 |

The hook did not make keys later. They were earlier and tighter with it,
which this test cannot explain; the hook thread may keep the input path
busy.

### The panic's release

Ending the process on three presses with no abort reported for the grace
time does not suit the window thread: a host that only waits never hangs
its window, so the rule would end a MATLAB session in `pause` (the av
probe saw it). So the trigger stays, and what it does depends on who
answers.

- **The window thread answers** (its heartbeat is newer than 1 s): the
  watchdog asks it for a release. It waits 1 s for the window thread to
  begin the release and 5 s for it to end, and reads the hook's messages
  meanwhile (the hook runs on the watchdog's thread). The window thread
  minimizes every window it owns and shows the cursor; the watchdog puts
  back the gamma ramps, writes `YSCR_EV_PANIC` with `u.u32[1]` 1 and adds
  an abort with the new reason `YSCR_ABORT_PANIC` (0x20). The next
  `begin()` reports it with the presses (0x21), and every `begin()` after
  that returns `YSCR_QUIT` with `YSCR_ABORT_PANIC`. The program may only
  close; `open()` refuses a window until every screen has closed.
  `panic_fn` does not run: the process lives and saves after its next
  `begin()`.
- **The window thread does not answer** (no heartbeat for 1 s, or the
  release not begun in 1 s or not done in 5 s): the process ends with
  exit code 99.

No call gets a released session back: a released
window would have to be restored, made fullscreen again and settled, and
a program that wants that can close and open.

Measured (`examples/screen/abort.c`, keys by `SendInput`, a 320 x 200
window with the watchdog armed through its test seam, AC): with the
window thread ON and the host in `Sleep(4000)`, the release ran 7.7 ms
after the panic began, the window was minimized, the child lived, its
next `begin()` returned 0x21 with 3 presses and the following ones 0x20,
and it exited 0 after close. With the window thread blocked by an 8 s
window call, the third press ended the child (exit code 99) after 1.1 s:
the heartbeat was 0.9 s old at the panic, so the watchdog asked for a
release, waited the 1 s and then ended the process. With the thread OFF,
"hang" and "ghost" ended the child 51 to 52 ms after the third press.
The core test calls the panic as the watchdog does: release 9.9 ms, and a
child whose window thread is blocked ended with exit code 99 after 2.4 s.

In a switched mode, minimizing a fullscreen window puts the desktop mode
back first, which takes 1.2 to 1.4 s. That is why the release may take
5 s. `examples/screen/abort.c --mode-test` (fullscreen at 1680 x 1050 on
the 1920 x 1200 desktop, the window thread ON, the host in `Sleep()`),
two runs: the release took 1.43 and 1.49 s on the window thread, the
child lived and exited 0, and the desktop mode was back 1.23 and 1.29 s
after the third press. The `kill` case (a blocked window thread) ended
the process 1.1 s after the third press: the blocked thread never began
the release.

## Input

Measured on 2026-10-07, on AC, with `examples/screen/input.c --reports`:
F24 sent with SendInput while the test's window had the keyboard focus,
on SDL's raw keyboard path. Five runs (20, 50, 50, 199 and 199 presses
per row, 518 taps in all).

### Input timestamps

`SDL_GetTicksNS()` against `yrt_now_ns()`: the tightest of 16 reads has a
width of 0.1 us (the QPC tick) in 1000 of 1000 calls, 0.9 us per call. SDL3
counts in QPC on Windows, so the restamp is exact to 0.1 us.

The event's own timestamp is not exact. SendInput reaches only the
foreground window, and Windows does not give the foreground to a program
started from the background. It does after the program sends one input
event, so `examples/screen/input.c` first sends a zero-size mouse move
(the pointer does not move) and calls `SetForegroundWindow()`. Then it
sends F24 with SendInput at known ysp_rt times, first through SDL's
message loop and then on SDL's raw keyboard path:

| Path | Keys | Restamped minus sent, ms: mean | p50 | p99 | min | max |
|---|---|---|---|---|---|---|
| raw input | 199 of 200 | +0.39 | +0.37 | +0.65 | +0.18 | +0.67 |
| raw input, `timeBeginPeriod(1)` | 199 of 200 | +0.50 | +0.43 | +1.21 | +0.21 | +2.86 |
| message loop | 199 of 200 | +2.77 | +2.97 | +10.99 | -6.16 | +12.05 |
| message loop, `timeBeginPeriod(1)` | 199 of 200 | +2.42 | +2.24 | +11.13 | -6.91 | +11.14 |
| posted `WM_KEYDOWN` | 199 of 200 | -6.98 | | | -14.84 | +0.49 |

SDL takes a message event's time from the message time, which counts in
the system tick (about 15.6 ms), so a key can be stamped before it was
sent. On the raw path SDL reads Raw Input on its own thread and stamps
each key as it reads it; its sub-millisecond parts spread over the whole
millisecond, so the stamp is not tick-bound. So the header turns on the
raw keyboard path (`SDL_HINT_WINDOWS_RAW_KEYBOARD`, at default priority,
so the caller's own setting wins) and stops SDL text input. The times
above leave out the keyboard itself. Use `ysp/serial.h` response boxes
for reaction times.

### Text input

A text box (a typed response, the designer's editor in the player) needs
SDL text input: `SDL_EVENT_TEXT_INPUT` for committed text and
`SDL_EVENT_TEXT_EDITING` for an input method's composition. Open stops it,
because SDL routes keys through the message path while it runs, and keys
on that path carry message times (the table above). `yscr_text_input()`
turns it on and off for one screen and sets the IME area. The header does
not hide the cost; it records it:

- each change of on or off is a `YSCR_EV_TEXT_INPUT` ring record (the
  call's time, on or off, the rectangle);
- each flip planned while it is on has `YSCR_FLIP_TEXT_INPUT` in its
  record, so an analysis can drop or mark the key times of those frames.

A caret move calls it again with the new rectangle and writes no record:
the log needs the intervals, not every keystroke. The flag is not in the
ring's mode word, which holds 10 flag bits; the ring records give the same
intervals. Default: off at open.

Not measured: how much later keys are stamped with text input on than on
the raw path, beyond the message-loop rows above.

Another library can start SDL text input too. Dear ImGui's stock SDL3
backend starts it on whichever window has the focus (`docs/imgui_probe.md`,
finding 3). On the stimulus window, keys then left the raw path and were
stamped 11.4 ms after they were sent (p50). So the header observes the
state, not only its own calls. `flip_at()` reads `SDL_TextInputActive()`
for the window, and when it differs from the last logged state, writes the
same `YSCR_EV_TEXT_INPUT` record with `u.u32[5]` = 1 (external; the
rectangle 0) before it sets `YSCR_FLIP_TEXT_INPUT`. Records from
`yscr_text_input()` have `u.u32[5]` = 0. A change between two flips is
seen at the next flip, so the flag can be one frame late.
`caps.raw_keyboard` reads the state when it is called.

Measured on 2026-10-07 (AC, measurement lock, a 320 x 200 window on
DXGI_FLIP), with `SDL_StartTextInput()` called directly at frame 30 and
`SDL_StopTextInput()` at frame 80 of 120:

| Check | Result |
|---|---|
| Flips with `YSCR_FLIP_TEXT_INPUT` | 50: frames 30 to 79 |
| Ring records | on, external; off, external |
| `caps.raw_keyboard` | 0 while on, 1 after off |
| `SDL_TextInputActive()` | 21.1 ns a call (best of 21 rounds of 100,000) |
| `yscr_get_caps()` | 182.1 ns a call (it reads the raw-keyboard hint) |

### The double key report has one cause

With the raw path on, SDL 3.4 can report a key twice. The probe that
showed it injected keys by virtual-key code only (`wVk`, scan code 0).
SDL 3.4.0's source (`SDL_windowsevents.c`) sends a key from `WM_KEYDOWN`
only when the raw keyboard is off, text input is on, or the message has
no scan code. So the second report belongs to keys without a scan code.

| Injection | Hold | Key-downs per press | Second report after the first |
|---|---|---|---|
| Virtual key (`wVk`, scan code 0) | tap (down and up back to back) | 2, each with its key-up | -0.1 to 34.2 ms; 517 of 518 within 17.1 ms |
| Virtual key | 100 ms | 1, then 1 marked as a repeat | |
| Scan code (`KEYEVENTF_SCANCODE`) | tap | 1 | |
| Scan code | 100 ms | 1 | |

For the 100 ms hold, SDL's own key state marks the second down as a
repeat and drops the second up, because both paths report as hardware
keys. Only a press shorter than the gap gives two full presses.

Keys from a keyboard carry scan codes, so they most likely report once.
That was not measured: no key was pressed by hand here.
`screen_input --hand [s]` logs keys pressed by hand for s seconds (30 by
default): the reports of each press and their path (`which` is the
keyboard's device id on the raw path and 0 on the message path). It
prints `RESULT: one report per press` or `RESULT: some keys reported
twice`.

The abort merges reports of one press within 50 ms, as `ysp/response.h`
does. A 30 ms merge is shorter than the longest measured gap (34.2 ms, 1
of 518). Remote-desktop and assistive tools inject by virtual key, so two
deliberate presses of Shift+Esc through such a tool could count as four
and meet the panic rule (3 presses), which ends the program. Two presses
by hand cannot fall within 50 ms, so no press is lost.

`yscr_event_input()` drops the second reports for every consumer
("Second key reports").

### caps.raw_keyboard

`yscr_get_caps()` reads it at each call: true on Windows with a window,
`SDL_HINT_WINDOWS_RAW_KEYBOARD` on and text input off. `ysp/response.h`
uses it to label key stamps: the raw path's host part was measured (0.16
to 0.67 ms after SendInput); the message path's is tick-quantized (-6.2
to +12.1 ms).

### Devices

SDL 3.4 on Windows: a key on the raw path carries the Raw Input handle of
its keyboard (`which`), so keyboards are told apart. A key on the message
path, and a key from SendInput, carries 0. Raw mouse input is on only in
SDL's relative mode (`WIN_SetRelativeMouseMode`); in the absolute mode
that `ysp/screen.h` uses, every mouse arrives as mouse 0 through window
messages, with the message time. The abort and panic keys count every
keyboard on purpose: the watchdog's low-level hook sees the system's
keys, not devices.

With `desc.ring`, a screen with a window writes a `YSCR_EV_DEVICE`
record for each keyboard, mouse and touch device SDL lists at open (and
each gamepad with `desc.gamepads`), and one for each later ADDED or
REMOVED event that passes through `yscr_poll()`. Pens, and touch
devices SDL did not list, get a record when first used. A table of 32
devices per screen keeps it to one record per change. Names are cut at
23 bytes in the record. The ids are Windows handles: a device that is
plugged in again gets a new id.

`screen_input --devices` on this laptop (no keys pressed):

| Kind | Change | Id | Name in the record |
|---|---|---|---|
| keyboard | present | 65659 | Computer Corp Dell Univ (a USB receiver) |
| keyboard | present | 65601 | Standard PS/2 Keyboard (the built-in one) |
| keyboard | present | 65599 | HID Keyboard Device (0x |
| mouse | present | 65661 | Computer Corp Dell Univ |
| mouse | present | 65610 | TrackPoint Device |
| mouse | present | 65608 | Microsoft HIDI2C Device |
| touch | present | 18446744073709551614 | pen_input (SDL's touch device for the pen, `SDL_PEN_TOUCHID`) |

It also prints SDL's full names, and the device of each key and click
pressed in its window.

### The input bridge

One loop for every input. A producer on any thread (the raw mouse
reader, a response-box reader, an eye tracker) calls
`yscr_push_input(&e)` with a `ysp/input.h` event stamped on the ysp_rt
clock. The header stores the event and pushes one SDL event of a
registered type, a doorbell, whose `user.code` is the record's sequence
number. `yscr_poll()` returns doorbells in SDL's stream; ImGui and
other consumers see the stream unchanged. `yscr_event_input()` turns a
doorbell into its record and SDL's own keyboard, mouse, touch, pen and
gamepad events into `yin_event`s through `ysp/input.h`'s adapter.

The choices of the bridge and their reasons are rows in "Decisions",
"Input".

Measured on 2026-10-08 (AC, the timing guard, a 320 x 200 window, two
runs; `yscr_push_input()` timed one call at a time):

| Check | Result |
|---|---|
| 4 producer threads at about 1 kHz each, 8000 events | each decoded once, in each producer's order; none overwritten, refused or lost |
| `yscr_push_input()` with a window | 1.9 to 2.6 us (SDL_PushEvent runs the event watches and wakes the queue); 184 to 345 ns in the prototype without a window |
| `yscr_event_input()` on a doorbell | 74 to 81 ns |
| A doorbell's poll and decode | 410 to 424 ns (SDL_PollEvent pumps the window's messages) |
| 70,000 pushes without a poll | SDL refused 4465 doorbells; the store kept the newest 4096 records, all decoded over the next 3 frames; 65,535 doorbells of overwritten records counted as lost |
| Doorbells decoded out of order and twice | each gave its own record; the second decode gave nothing |
| Raw mice through the bridge | 30 of 30 injected moves, with SDL's keys in the same loop |

### The gate around SDL's quit

The problem. SDL's quit destroys the locks of its event queue and of
its event watches (SDL 3.4.18, `SDL_StopEventLoop()`). A producer thread
inside `SDL_PushEvent()` at that time blocks on a destroyed lock or
touches freed memory. The player's stall test saw a reader block for
ever, and the player shut its own gate before `yscr_close()`. A
failed `yscr_open()` also closes, and so quits SDL, inside the call:
the player opens its VPixx and box devices before the screen, so their
readers can push while an open fails, and no gate of the caller can
close in time.

The decision. The header gates its own pushes:

| Rule | Why |
|---|---|
| A push reaches SDL only while a screen has SDL's video up, from the window part of `yscr_open()` to the last such `yscr_close()` | Outside that, SDL may be down or going down. |
| Outside that, `yscr_push_input()` returns `YSCR_ERR_CLOSED`, stores nothing and counts it (`yscr_input_stats.closed`) | A stored record with no SDL would be rung in the next session. Callers ignore the return, so the count is the trace of drops during a close. |
| A push reads the gate (`up`), counts itself busy, then reads the gate again before it enters SDL; only the second read admits it. The last close shuts the gate before it reads the count (both sequentially consistent) | The close sees the push in progress, or the push sees the shut gate. The first read keeps a push that finds no screen up out of the count. |
| The last close waits up to 1 s for pushes in progress, then quits SDL | A push takes 2 us; a push stuck in a caller's event watch must not hang the close. |
| When the wait runs out, SDL's video stays up to the process's end: SDL is never quit again, no later close waits, `yscr_input_stats.sdl_kept` counts it, and `yscr_error()` says so | SDL 3.4.18 calls the watches with the watch list's lock held (`SDL_DispatchEventWatchList()`), and its quit destroys that lock and frees the list (`SDL_QuitEventWatchList()`): quitting would turn the hang the bound avoids into a use-after-free. A leaked SDL costs memory, not correctness. |
| The supported caller of `yscr_close()` is the thread that owns the screen, outside any SDL callback. A close from an SDL event watch or filter is unsupported | SDL calls a watch with its watch list's lock held. A close there would quit SDL or destroy the window under that lock, wait for producers blocked on it, or (on the raw mouse reader's thread) join the thread it runs on. |
| A close on a thread inside a push (`yscr_push_input()` or the raw mouse reader's; a thread-local depth) is refused at entry, before it changes anything: the screen stays open and valid, `yscr_error()` says so (it replaces any earlier message), and `yscr_input_stats.close_refused` counts it. A later close on the owning thread closes it. `yscr_open()` refuses the same threads: it clears the caller's handle, writes the error and returns false; nothing global changes | All or nothing: a partial close left half-closed states (a window thread without its window, a reader without its users). The reader runs the caller's code only inside a push, so the depth covers its thread. An open's failure closes, and that close would be refused. |
| Not detected: a close from a watch that `SDL_PumpEvents()`, a refused doorbell rung again from `yscr_poll()`, or SDL's own events run. The depth there is 0 | Undefined. Detecting it would need SDL's own state. |
| The kept SDL's message follows any earlier message in `yscr_error()` (a failed open's reason, a refused close), cut at 255 characters | The earlier reason is the one the caller needs first, and the caller must also learn that SDL stays up; `sdl_kept` counts it either way. |
| On Windows, after a close with the window thread kept SDL up, a later open with `desc.window_thread` ON is refused with a message that names the kept SDL; AUTO takes the window thread off (`off(auto,sdl-video-up)`) | SDL's main thread stays the thread that started SDL's video, and that window thread has ended. Stopping the kept SDL at the next open would quit it under the push that kept it. Not measured on Windows; the rule is checked on the seam (`yscr__wt_decide()`). |
| The first screen up drops what an earlier session left in the store, unless SDL was kept and a push is still inside | Its refused doorbells would come back as this session's events, and its undecoded records would count as overwritten. A push that finds no screen up is refused before it counts itself busy; one that read the gate just before the last close can still be counted, so `busy` decides only after a kept close. |
| After a kept close, the next first screen up drops every event in SDL's queue, once; an open with another `desc.x_display` is refused | The queue holds the last session's events, and SDL's video stays up on the first X display. The flush also drops events pending for the caller's own SDL windows. Later sessions start from a queue their own close emptied. |
| The doorbell type stays registered | SDL never reuses a registered number, also after its quit (3.4.18's counter is not reset). |

Measured (the Linux desktop, i5-14500, SDL 3.4.18, 2026-12-17):

| Check | Result |
|---|---|
| The gate's cost (the seam's doorbell, 10^6 pushes, best of 15, CPU 4, 3 runs) | 27.5 ns without, 35.3 to 35.4 ns with: 7.9 ns a push |
| `test_screen_glx` part 5: a failed open (`vblank_mode=0`) with a thread pushing every 200 us | The first push that got in was held inside the doorbell until the gate shut, then 20 ms more: SDL's events were still up. 118 to 152 later pushes returned `YSCR_ERR_CLOSED`; a push after the close stored nothing |
| The same with the close's wait removed | SDL quit under the held push |
| `test_screen_glx` part 13: an SDL event watch closes a 320 x 200 window when a doorbell passes (unsupported) | Refused in under 0.01 ms; the window stayed open and showed 5 of 5 frames, `close_refused` 1, `yscr_error()` named the refused close. The owner's close then took SDL's video down, `sdl_kept` unchanged |
| `test_screen_glx` part 13, then: a refused close, then another thread's push held 1.5 s inside the doorbell while the owner closes | The close took 1001.8 to 1003.3 ms, `sdl_kept` 1, SDL's events up; `yscr_error()` held the refused close's message, then the kept SDL's, cut at 255 characters. An event pushed before the next open was not seen (flushed); one pushed before the open after that was seen once (no second flush); both closes 18.7 to 19.5 ms |
| `test_screen_glx` part 12: an SDL event watch closes the screen on the raw mouse reader's push, on the reader's thread | Refused; the screen open, the reader's users 1; the owner's close then stopped the reader (users 0) |

### Second key reports

SDL 3.4 reports a key with no scan code two times ("The double key report
has one cause"). `yscr_event_input()` drops the second report, so every
consumer of the input bridge gets one press per key. A filter in
`ysp/response.h`'s collector alone (its rule R3) is not enough: a program
that reads keys for any other purpose gets both, and
`examples/response/trial_adjustment.c` stepped its bar two times for one
virtual-key tap.

Reports of one key within 50 ms are one press. `desc.key_dedup_ns` sets
the time: 0 gives 50 ms, a negative value turns the filter off, and a
value over 1 s is refused.

Two keyboards can press one key at the same time, and device 0 (the
message path) matches every keyboard. So the filter pairs a key-up with
care:

- A key-up with device 0 first goes to a press kept with a keyboard's id
  that has a dropped report pending. The kept press's own key-up has
  that id, so a device-0 key-up there is the second report's, and it is
  dropped. Where the kept report itself has device 0, its key-up passes.
- A key-up pairs with a kept press of its own device before one with
  device 0. If the first match in the table won, the table's order could
  give a device-0 key-up to another keyboard's older press.

Without these two rules, `examples/response/trial_two_keyboards.c --sim`
failed: player 1's press came twice (the raw report with the keyboard's
id, then a second report with device 0), and player 2 held the same key.
The second report's key-up found player 2's press still down and passed;
then player 2's own key-up found no press down and passed too. So
`key_double_ups` stayed 0, and the consumer saw two key-ups for player 2.

Measured (MinGW-w64 gcc 16.1 `-O2`, AC, under the timing guard): 9.6 ns
per keyboard event at p50 (9.1 to 11.0 ns, 15 runs of 1,000,000 events,
each key-down scanning a full table). Other events pay one compare.

Not measured: keys injected through the filter in a window, and keys
pressed by hand.

### Raw mice

`desc.raw_mice` (off by default, Windows, a window needed) starts one
reader thread per process. It registers Raw Input for mice (usage page 1,
usage 2) for a message-only window of its own, flags 0, runs at
time-critical priority, and stamps each report when
`GetRawInputBuffer()` returns. `yscr_poll_mouse()` hands the reports
out from a queue of 1024 (single producer, single consumer, no lock;
reports that do not fit are dropped and counted).

Measured on 2026-10-08 with injected input (SendInput moves of +3 and -3
pixels while the window had the focus, a scratch probe, three runs on
battery and AC):

| Check | Result |
|---|---|
| Delivery, raw mice on | every injected move, in order (40 of 40, net 0, in the run with the focus held) |
| Stamp - SendInput | means 0.15 to 0.40 ms |
| SDL relative mode on | no raw reports; one SUSPENDED record |
| Relative mode off | REGISTERED record; reports again, 40 of 40 |
| SDL's raw keyboard meanwhile | every injected key (6 of 6 per phase) |
| A second screen with raw_mice | opens and shares the reader |
| raw_mice while a window is in relative mode | refused with a message |

Not verified: two physical mice coming apart (injected input has device
0). `screen_input --mice` is the hand test: it prints each click and
wheel notch with its mouse and ends with one line per mouse. Not
measured: a physical mouse's stamp, its USB poll.

### desc.gamepads

Off by default. On a screen with a window, open() starts
`SDL_INIT_GAMEPAD` and opens each connected gamepad; `yscr_poll()`
opens a gamepad on `SDL_EVENT_GAMEPAD_ADDED` and closes it on
`SDL_EVENT_GAMEPAD_REMOVED`; close() closes them and stops the
subsystem. At most 8. Not run with a gamepad: none was attached. The
stamps of gamepad events depend on SDL's driver for the pad and were not
measured.

### Synthetic events and the caller's time

Four example programs (`examples/response/trial_posner.c`,
`trial_visuomotor.c`, `trial_timed_response.c`, `trial_copying.c`) showed
the need for these parts of the input path
([examples_findings.md](examples_findings.md), F13, F15, D1). The
machine is the Linux desktop of
[Linux X11: GLX_OML](#linux-x11-glx_oml), 2026-11-06, with other
builds running beside the tests.

| Feature | Why |
|---|---|
| `desc.keep_synthetic` | SDL makes mouse events from a pen or touch (`which` `SDL_PEN_MOUSEID`, `SDL_TOUCH_MOUSEID`) and touch events from a pen or mouse. Without the flag, `yscr_event_input()` drops them, so a program that reads a tablet as a mouse gets nothing through the screen. With the flag it keeps them, flagged `YIN_SYNTHETIC` (`ysp/input.h`'s `ctx.keep_synthetic`). Off by default: each physical action then reaches a consumer once. The field sits in padding of `yscr_desc` |
| `yscr_event_input_at(s, ev, t, out)` | `yscr_event_input()` takes an SDL event's time from the screen's clock map, which a SIM screen does not have (`yscr_restamp()` returns 0). Without this call, a program that makes SDL events for a simulated participant must call `yin_from_sdl()` itself and loses the screen's key filter and `keep_synthetic`. The call is `yscr_event_input()` with the caller's time. It skips macOS's NSEvent pairing, which reads SDL's own stamp |
| `raw_mice=reports(nodes n, unfocused n, syn_dropped n)` in the describe line on Linux X11 | A run with no raw mouse events then shows why: no readable node, the focus gate, or the kernel's overflows. The macOS reader has its counts there too |

## The window thread

A host that waits between trials leaves the window without a message
pump: Python's `time.sleep()` and `input()`, Octave's `pause`, C's
`Sleep()`. Windows marks such a window hung after 4.2 to 4.6 s and puts a
"Ghost" window in front of it 50 ms later, and the first 2 to 20 frames
after the wait go wrong (`docs/av_probe.md`). The window-thread probe
(`docs/winthread_probe.md`) gave the window, its
messages and every SDL video call to a thread of the header's own, kept
the D3D11 device, the swap path and ANGLE on the frame thread, and found
no hung window, no ghost, and no cost in the frame loop. The header has
three parts for it: a desc field with AUTO on, a public window call, and a
panic that releases the display while the window thread answers.

### What the window thread owns

| On the window thread | On the frame thread | Any thread |
|---|---|---|
| `SDL_InitSubSystem(VIDEO)` and its quit, gamepads, the window, the mode switch, the icon, the raise, the cursor, text input, the device lists at open, gamepad hot-plug, `yscr_displays()` and `yscr_modes()` | the D3D11 device, DXGI_FLIP's swapchain or COMPOSITION's target on the window's HWND, ANGLE, `begin()`, `flip_at()`, settling, records, the grid | SDL's queue (`SDL_PeepEvents`, `SDL_PushEvent`), the abort watch (it runs on the thread that queues the event), the panic watchdog, the raw mouse reader, the idle-wake waiter, the trigger worker, SDL's raw keyboard thread |
| the pump: `SDL_PumpEvents()` | `yscr_poll()` with `SDL_PeepEvents()`: no pump | the gamma ramp (GDI, by the display's name) |
| the program's window calls (`yscr_window_call()`) | two window flags read each frame (below) | |

The thread waits in `MsgWaitForMultipleObjectsEx` on its command event
and on any message for its windows (`QS_ALLINPUT`), at most 100 ms (4 ms
while a screen has gamepads, because SDL polls XInput in its pump), then
runs a waiting command, a waiting release, and `SDL_PumpEvents()`. The
100 ms wake is the heartbeat the panic reads. When the thread ends it
calls `SDL_CleanupTLS()`, so a thread per session leaves no SDL memory.

### Rules and their reasons

Each rule has the reason that decided it.

1. **`desc.window_thread`: AUTO (0), ON, OFF.** AUTO is ON for DXGI_FLIP
   and COMPOSITION: the bindings need it, and C programs route their few
   SDL calls. AUTO is OFF where the thread
   cannot run or should not: the web and `YRT_NO_THREADS` (one thread), a
   custom presenter (it may call SDL on the window from the frame
   thread), and a program that started SDL's video on its own thread
   before the first open (SDL made that thread its main thread, and
   `SDL_IsMainThread()` would be false on ours). ON fails `open()` with a
   message where it cannot run. OFF runs the window code on the caller's
   thread: the window code is in two functions that both paths call.
2. **One mode per process, while screens with a window are open.** SDL
   has one main thread. An OFF window beside the window thread would be
   pumped by no thread, and an ON window beside an OFF one would put SDL's
   video calls on two threads. So `open()` refuses an ON or OFF that
   differs from the open screens', and AUTO takes theirs, except that a
   custom presenter's AUTO beside the window thread fails (AUTO would be
   OFF for it; the message says to set ON and route its SDL calls).
3. **`yscr_window_call(s, fn, ctx)` is public.** It is
   the one door for SDL calls on `yscr_window()`, so the header does not
   grow a wrapper per SDL call (title, cursor, grab, a console window,
   Dear ImGui). Without a window thread it runs `fn` at once, so code
   written for the thread runs on every backend and platform. A call
   from inside `fn` runs at once (the window thread would wait on
   itself). Any thread may call it; calls run one at a time under one
   lock.
4. **The time limit on a command.** A command the window thread has not
   taken in 5 s is withdrawn before it runs, and the call fails
   (`YSCR_ERR_TIMEOUT`). Why 5 s: Windows calls a window hung after 5 s
   without a message read, so a window thread that takes no command in
   that time is hung by the OS's own rule. Once taken:
   - `open()`'s command and a window call run to their end. Both use the
     caller's memory (the desc, the handle, `ctx`); returning while the
     window thread still writes there would corrupt it. A driver call
     that never returns hangs an `open()` without a window thread the
     same way.
   - `close()`'s command works on a copy of what it needs (the window,
     the icons, the gamepads, the flags), held by the header. `close()`
     waits at most 5 s more and then returns: the window stays until the
     process ends, `yscr_error()` says "the window thread did not answer
     in 5 s", and the thread is left behind. Why 5 s: the destroy of a
     fullscreen window in a switched mode put the desktop mode back in 1.2
     s (measured, "The panic watchdog"). Close must not hang the host.
   - After a thread is left behind, `open()` refuses a window: SDL's
     video belongs to that thread, and no other thread may take it.
5. **The display lists run on the window thread while it runs.**
   `yscr_displays()`, `yscr_modes()` and `yscr_mode_multiple()` call
   SDL's video functions; without a window thread they bring SDL's video
   up for the call on the calling thread. Measured with the
   thread: the same displays and modes as before the open.
6. **`begin()` does not pump; `yscr_poll()` takes events with
   `SDL_PeepEvents()`**, which any thread may call. `SDL_PollEvent()`
   pumps, and SDL 3.4.0 asserts in debug builds that the pump runs on
   its main thread (`SDL_PumpEventsInternal`). Events come into SDL's
   queue as the window thread reads messages, also while the host waits.
7. **SDL's strings for the frame thread.** SDL keeps the string of a
   text, IME, drop or clipboard event in the memory of the thread that
   takes the event, and frees it at that thread's next pump
   (`SDL_FreeTemporaryMemory()` in `SDL_PumpEventsInternal`, SDL 3.4.0
   `src/events/SDL_events.c`). The frame thread never pumps, so nothing
   would free them. Measured with `tests/adapt/screen_window_test.c --only
   text` (500 characters typed with `SendInput` as UTF-16 into a window
   with text input on, each polled; SDL's allocations counted through
   `SDL_SetMemoryFunctions`): without the cleanup 2.00 SDL allocations
   stayed per character (the string and its list entry), with it 0.01.
   So `yscr_poll()` notes when it returned such an event, and the
   next `begin()` or `close()` calls `SDL_CleanupTLS()` on that thread.
   It also frees the strings SDL returned earlier on that thread
   (`SDL_GetKeyName()` and the like); the manual says to copy them. A
   rewrite of the event's pointer in an event watch, to a copy the
   header holds, was considered and not taken: it relies on SDL linking
   the memory by pointer value, and a full copy store needs a size limit
   that a long drop of files can exceed.
8. **One window thread per process, with a user count.** The first
   `open()` that needs it starts it, the last `close()` stops it; each
   screen's window is on it. A per-screen thread would put SDL's video
   calls on several threads.
9. **Two flags stay on the frame thread.** `flip_at()` reads
   `SDL_TextInputActive()` and the raw mouse guard reads
   `SDL_GetWindowRelativeMouseMode()` on every frame. Both are field
   reads after SDL's object check in SDL 3.4.0 (`SDL_video.c`); a window
   call cost 6.5 and 11.4 us at the median and 27 and 44 us at p99 in two
   runs of 1000 (`screen_window_test --only call`, a 480 x 300 window),
   too much for each frame. The HWND and the window's pixel size (read
   at open with `GetClientRect` inside SDL) also stay. Everything that
   changes a window goes to the window thread.

### Dear ImGui

Dear ImGui's SDL3 backend calls SDL's window, mouse, cursor, gamepad,
text input and clipboard functions from the thread that runs it, and
ImGui calls the backend's platform callbacks (`Platform_SetImeDataFn`,
the clipboard, `Platform_OpenInShellFn`) from `ImGui::EndFrame()` and its
text widgets. With the window thread all of them must run there. The
pattern, in C through cimgui:

```c
static yscr_screen scr;
static SDL_Event im_ev[256];
static int im_n;

/* the frame's events and NewFrame, in one call per frame */
static void im_frame(void* u) {
    (void)u;
    for (int i = 0; i < im_n; i++) ImGui_ImplSDL3_ProcessEvent(&im_ev[i]);
    im_n = 0;
    ImGui_ImplSDL3_NewFrame();
}

/* each platform callback through the window call */
static void (*ime_fn)(ImGuiContext*, ImGuiViewport*, ImGuiPlatformImeData*);
typedef struct { ImGuiContext* c; ImGuiViewport* v; ImGuiPlatformImeData* d; } ime_arg;
static void ime_cb(void* p) { ime_arg* a = p; ime_fn(a->c, a->v, a->d); }
static void ime_routed(ImGuiContext* c, ImGuiViewport* v, ImGuiPlatformImeData* d) {
    ime_arg a = { c, v, d };
    yscr_window_call(&scr, ime_cb, &a);
}
/* the same for Platform_GetClipboardTextFn, _SetClipboardTextFn, _OpenInShellFn */

/* at setup, after ImGui_ImplSDL3_InitForOther() ran in a window call: */
ImGuiPlatformIO* pio = igGetPlatformIO_Nil();
ime_fn = pio->Platform_SetImeDataFn;
pio->Platform_SetImeDataFn = ime_routed;

/* each frame */
while (yscr_poll(&scr, &ev, NULL)) if (im_n < 256) im_ev[im_n++] = ev;
ImGui_ImplOpenGL3_NewFrame();          /* GL: the frame thread */
yscr_window_call(&scr, im_frame, NULL);
igNewFrame();
/* ... the panels ... */
igRender();                            /* may call ime_routed */
```

`ImGui_ImplSDL3_InitForOther()` and `ImGui_ImplSDL3_Shutdown()` go
through the window call too. An operator console in a second SDL window
(docs/imgui_probe.md, configuration a) is made and destroyed in a window
call, so the window thread reads its messages; its D3D11 device,
swapchain and ANGLE context stay on the frame thread. The GL renderer
(`ImGui_ImplOpenGL3_*`) stays on the frame thread with the context.

The ImGui probe of docs/imgui_probe.md (not in the repository) was ported
to the ysp names and routed this way. On the Iris Xe laptop, COMPOSITION,
a 800 x 600 timed window, AC, 2026-10-27, each run through the timing
guard (ON first in each pair):

| Mode | Window thread | Frames | Long intervals | ImGui frame on the frame thread, mean / p99 us | Window calls |
|---|---|---|---|---|---|
| console, 12 s | ON | 839 | 0 of 718 | 275 / 712 | 843 |
| console, 12 s | OFF | 839 | 0 of 718 | 217 / 522 | 843 (inline) |
| overlay, 8 s | ON | 599 | 0 of 478 | 288 / 645 | 604 |
| overlay, 8 s | OFF | 599 | 0 of 478 | 256 / 533 | 604 (inline) |

The ImGui frame (events, NewFrame, the panels, Render) took 32 to 58 us
more at the mean with the window thread: two window calls a frame (`im_frame` and
the IME callback in `Render()`), each a wake of the window thread. One
call a frame, with the IME data applied at the next frame's call, would
save one. The probe's input test (console mode, F24 by `SendInput`)
gave this routing: with the stock IME callback, an
active ImGui text field turned on text input on the timed window once it
had the focus (keys off the raw path); with the probe's routed IME
callback it stayed off. Both with the window thread ON and OFF.

## Display ids

SDL numbers the displays anew at each start of its video, and
`yscr_displays()` without a screen starts SDL's video for the call and
stops it after (here id 1, then 4 with the window thread). ysp-vis
(`displays()`, `find_display()`, `Screen.display()`) and the MEX
`ysp_screen` give the ids to scripts, and a script can keep one for the
whole session. So an id from a list must still name its display at the
next `yscr_modes()` or `open()`. To document 0 (the primary display) as
the only stable id does not let a program pick a second display by a
list, which is what the list is for.

SDL never gives an id out twice in one process (`SDL_GetNextObjectID`),
so an old id cannot be the current SDL id of another display.

Keeping the name and bounds of the last 16 ids given was not enough:
each list used one entry per display, so an id from an earlier list fell
out after 16 entries (numbers in "Decisions"). An id that fell out went
to SDL, which refuses an id it does not know, with a message that does
not say what to do.

### The design

The header gives each display one id for the process: the id that SDL
gave it at the first list that had it. It remembers displays, not ids or
lists. The ids are the header's: once SDL's video has started again, SDL
refuses most of them. Give them to `open()`, `yscr_modes()` and
`yscr_mode_multiple()`, not to SDL.

An old id names a display only when the header knows which display it
is: exact or refuse. Each rule that took a display by its name alone or
by its bounds alone named the wrong monitor or gave a display another
display's id in a test case.

| Choice | Why |
|---|---|
| One entry per display: the id given; the display's name, bounds and place among displays with the same name and bounds at the last list that had it while no screen was open; its SDL id at that list; the screens open on it | A list of the same displays finds every entry and adds none, so the memory does not grow per call |
| `yscr_displays()`, `yscr_find_display()` and `yscr_get_display()` give that id, also while a screen is open | The three give the same id for a display, so they compare |
| A list matches each display first by SDL's id of the moment, then by name, bounds and place; when two entries have those, the one seen last | SDL's id names one display for as long as its video runs, so a display whose bounds change while the video runs keeps its id. The entry then takes the new bounds, so that the next start finds the display where it was last seen. A display that got a new id at new bounds and came back has two entries with one key: the later one is its id now |
| `open()` lists the displays before a mode switch, for display 0 and a current SDL id too, and holds the entry of the display it opens on until `close()`. While any screen is open, no list moves any entry | `open(id)` with `desc.mode` starts the video again (a new SDL id) and switches the mode, which changes the bounds (SDL's X11 and Windows bounds follow the mode). Windows and macOS may also move the other displays for the switch (Linux X11 does not). The window's display keeps its id by SDL's id; after the close, the next start sees the desktop as it was before the open, which the entries still have. If `open(0)` and `open(SDL's id now)` returned before the list, their window's display would get a new id at a switch. A full table never drops a held entry |
| An id that is not current names only: the display a list in this start gave it to (its SDL id then); else the display with exactly its name, bounds and place, when no other entry has that display (by SDL's id in this start, or at the same name, bounds and place, seen later or as late and earlier in the table: the entry a list would pick). Everything else is refused | A rule that took the one display at an id's bounds before the one with its name gave the id to the other display with no error, with two displays of other names swapped or a new primary at 0,0 (Windows moves the primary there). For displays of other names, exact or refuse ends this. A rule where any other entry at the same key refused the match refused both ids in every later start when two entries had one key (a display that came back to where it was, or one plugged in while a screen was open), though the lists gave one of them. Name before bounds gave a gone display's id to another of its model, and the next list relabeled that display. With claims and a mark on names seen twice, the replaced-monitor rule still took a monitor without an error, a moved display was taken at the first open and refused at the second, and an unnamed display could still be taken by its empty name |
| A resolve writes nothing; only a list ties an entry to a display | When a resolve noted SDL's id of the display it picked, the next list gave that display the resolved id, a relabel by a guess |
| The refusal says what to do first, then what is there: the id's display (name and bounds at its last list), how many displays of that name are there now (then it does not say "gone"), to find it with `yscr_find_display()` (by name, or by its new bounds for a display with no name) or to list again, and the displays now. An exact match that another id has: that id | `yscr_find_display_in()` has the same rule ("a near match is refused, not taken") and lists the displays the same way. The message is cut at 255 bytes, so the advice comes before the list |
| Two displays with one name and one set of bounds (one model on two X screens, both at 0,0) are told apart only by their order in SDL's list | Their name and bounds are the same. With one of the two left, it gets the first one's id in a list, and the second one's id is refused: which one is left is unknown |
| A limit, not solved: with two displays of one name (two monitors of one model, or two unnamed displays of one size), an id follows the position, not the monitor. Two "DELL P2419H" at 0,0 (id 1) and 1920,0 (id 2); the operator makes the right one primary, so it is at 0,0 now: at the next start, `open(1)` opens the right monitor with no error, and `open(2)` is refused. After you rearrange such displays in the OS, list them again and choose by position | SDL gives no serial number (EDID), so the name and the bounds are all the header has, and they are the same for the two monitors. A refusal for names that two displays share would refuse every `open()` by id on a rig with two monitors of one model: `yscr_displays()` and then `open(id)` is always a new start of SDL's video (the list starts and stops it), so the match is never by SDL's id |
| A message cut at its 255 bytes, and a display's name cut at 63, end at a character's end (UTF-8) | A cut inside a 3-byte character left a message that is not UTF-8: ysp-vis passes it to `PyErr_SetString()`, and CPython 3.11 raised an empty message, 3.12 and 3.13 a `UnicodeDecodeError` in place of `ysp.screen.Error` (25 of 59 cases with 60-byte names of "€"). One helper, in `yscr__set_error()`, `yscr__copy()` (the names), the refusal and `yscr_find_display_in()`'s list |
| A display with no name from its driver has the name `""` | SDL then names it by its id (`SDL_AddVideoDisplay()`), a name that changes at each start: the dummy driver's display got a new entry at each list |
| 32 entries; a full table takes the entry listed longest ago, never one in the list being made or held by a screen | A list refreshes every display it has, so a display that is connected keeps its entry. Only a display that has not been listed while 32 other names and bounds came loses its entry. More than 64 displays at once: those past 64 get SDL's id, current until the video stops |
| `yscr_presenter_open.display` is, for a presenter that needs a window, SDL's id of the display asked for, as resolved before the window is made; else `desc.display` as given | A presenter may call SDL with it, and SDL refuses the header's ids. The window may land on another display: `yscr_get_display()` says which |
| The table has no lock: `yscr_displays()`, `yscr_find_display()`, `yscr_modes()`, `yscr_mode_multiple()`, `open()` and `close()` (which lets go of the entry) run on one thread at a time | SDL's video asks the same. With the window thread (Windows), the header runs them on that thread; on Linux and macOS it is the caller's contract (ysp-vis takes its video lock around all six) |
| A close whose window-thread command never ran (the thread stuck at an earlier close, or the command not taken in 5 s) lets go of the entry on the caller's thread. The command lets go first, before any call that can hang | Else a stuck window thread would keep the entry held, and so every entry frozen, for the rest of the process. Not run: the window thread is Windows only |

What exact or refuse gives up, each refused with the message, each found
again by `yscr_find_display()` or a new list:

- A display moved or resized between starts of SDL's video (a desktop
  rearranged between scripts, or while a screen was open).
- A monitor replaced by another model at the same place.
- A renamed display (a driver update that changes the name).
- A display unplugged and plugged in again at other bounds.
- The second of two twins when only one is left.

What it does not give: with two displays of one name, an id follows the
position, not the monitor. A swap of two monitors of one model, or a new
primary among them, moves each id to the other monitor with no error
(the limit row above). After you rearrange such displays in the OS, list
them again and choose by position.

The messages (the dummy driver's display, its entry moved 5 pixels by
the test; then the entry renamed and moved where no display is; then an
id never given):

```text
ysp_screen: display 1 was '' at 5,0 1024x768; displays of that name now: 1, none with those bounds and order: find it by its new bounds (yscr_find_display) or list again (yscr_displays). Now: '' at 0,0 1024x768;
ysp_screen: display 1 was 'gone' at -99999,0 1024x768; no display has that name now: find one by name (yscr_find_display) or list again (yscr_displays). Now: '' at 0,0 1024x768;
ysp_screen: display 2147483632 is no display now, and no list in this process gave it (or one did before 32 other displays): list the displays again (yscr_displays)
```

### What holds for display ids

A random test (`test_display_ids_fuzz()` in `tests/adapt/screen_test.c`)
runs 4 displays with names from `A`, `B`, `C`, `D` and `""` through
starts of SDL's video (SDL's order shuffled), hotplugs, moves, new
desktop sizes, lists, resolves of given, current and unknown ids, and
`open()` with a mode switch and `close()`. Hotplugs and moves happen
while a screen is open too, and half of the opens move the other
displays 640 pixels for the switch, as the OS may, until the close. It
checks these after every step:

| | Invariant | Holds |
|---|---|---|
| (a) | No id appears twice in one list | For every display |
| (b) | No id in a list is the current SDL id of another current display | For every display |
| (c) | An id given to display X never resolves to another display while X is present | For a display whose name no other display has, while the table has its entry |
| (d) | A display keeps its id from list to list, except: in a new start of SDL's video, when its name or bounds differ from those at its last list made while no screen was open (so a desktop move while a screen is open gives a new id at the next start); after a replug (a replug in the same start at other bounds gives a new id; one plugged in while a screen is open may get its old id back at the next start). No list gives it an id that another display had | For a display whose name no other display has, while the table has its entry |
| (e) | A resolve never gives a display that a list in this start gave another id; the window's display keeps the id that `open()` listed, and `open()`'s hold is on that id | For every display |
| (f) | An id that is not current names only the display a list in this start gave it to, or one with exactly the name and bounds of its entry; never a display of another name than the display it was last given to | For every display |
| (g) | A list made right after a resolve that took an id by name and bounds gives that display that id: resolve and list agree | For every display |

Displays that share a name can trade ids: twins by their order in SDL's
list, and two of one model that trade places by their bounds (the limit
above). A display with no name is no exception: it is matched by its
bounds and order like any other, never by its empty name alone. The test
runs 3,000 seeds of 120 steps (360,000 steps) in about 0.25 s of CPU on
the Linux desktop (GCC 12.2, `-O1`); `YSCR_IDS_FUZZ_SEEDS` sets the
count, and 100,000 seeds passed (3.0 s of CPU).

Other designs considered:

- An id range per display. SDL takes its ids from one counter for
  displays, windows and other objects, so the ids of two displays
  interleave, and a range does not tell them apart.
- The set of ids given per display. It grows with each list.
- Ids of the header's own (1, 2, 3 for the displays as first seen). A
  program that has an SDL id from SDL itself (the GLX test does) could
  not pass it. The ids given are SDL's first ids, so a current SDL id
  still works.
- The desktop mode's size as the key instead of the bounds. It does not
  change with a mode switch, but it is in pixels where the bounds are
  not (macOS, Windows scaling), and `yscr_find_display()` takes bounds.
- The bounds of the first list only. A display whose desktop size or
  place changed while SDL's video ran got a new id at the next start,
  though nothing changed between the starts: the random test counted 925
  failures of (d) in 3,000 seeds.
- Two keys per entry, the first list's bounds and the last list's,
  instead of the hold. A list while a screen with a mode switch was open
  moved the last key to the mode's bounds, and a display that had moved
  before the open lost its id after the close: (d) still failed in the
  random test.
- A freeze of the held display's entry only. Another display that the OS
  moved for the switch got a new id after the close and the next start.
- Fallbacks by name alone and by bounds alone, with claims. See the
  design table.

The table is 3,200 bytes of static memory (32 entries of 100 bytes).
`yscr_screen` is 26,736 bytes on x86-64 (measured, GCC 12.2); the
table's 4-byte field in it sits in padding on x86-64, arm64 and Windows
x64, and adds 4 bytes on i386 (arm64, Windows x64 and i386 from the
layout, not measured). A call that
takes an id builds the current list on the stack, 64 entries of 84
bytes (5,376 bytes), with one `SDL_GetDisplayName()` and
`SDL_GetDisplayBounds()` per display. These calls are setup calls
(`yscr_displays()` itself takes about 0.1 s to start SDL's video); none
is on a frame's path.

### The display a run used

An SDL display id holds for one process: SDL numbers the displays again
each time its video starts. So a rig profile (ysp/rigfile.h, `monitor`)
cannot keep an id, and a data file that keeps only the id asked for does
not say which monitor ran.

| Feature | Why |
|---|---|
| `yscr_find_display(name, bounds)` and `yscr_find_display_in(list, ...)`: the one display that has every field given (the name exactly, all four bounds) | A profile names a monitor by its name, its desktop bounds or both. No match, or more than one, is `YSCR_ERR_ARG`, and the message lists the displays. A near match (the name at other bounds) is refused, not taken: the operator corrects the file or the arrangement |
| On X11 (the GLX build), several matches with exactly one on $DISPLAY's X screen give that one; more than 64 displays are refused | Each X screen's displays start at 0,0, so the bounds alone, or two monitors of one model on two X screens, match one display on each screen. A process opens only on $DISPLAY's screen, so a match on another screen cannot be the one meant. The step needs the RandR walk (below); without it, several matches are refused. The 64 is the list's size: a display past it is refused, not cut, so a second match cannot hide there |
| `yscr_get_display()` and the describe line's `sdl_display='<name>'(id=<id>,<x>,<y>,<w>x<h>)`, read after the window is made | The data says which display ran, by a name and bounds that hold on the next run. The field is `sdl_display`, because the GLX presenter's `display=` already names the RandR output |
| X11: `yscr_display_info.x_display` (`":0.1"`), in `yscr_displays()` and in `yscr_get_display()` on GLX_OML, each only where the walk gives SDL's list (else `""`, also with `SDL_VIDEO_DISPLAY_PRIORITY` set); `,x_display=:0.1` in `sdl_display=`; `on :0.1` in the refusal's list; the player's `session.json` `display.x_display` | Two monitors of one model at one set of bounds on two X screens have the same name and bounds. $DISPLAY picks one (above), so the data must say which ran |
| GLX_OML: after the window is made, the header's own X connections (the walk, the window's rectangle, `x_display`) go to SDL's display string (`XDisplayString()` of the window's `SDL_PROP_WINDOW_X11_DISPLAY_POINTER`), as the mode snapshot's do | SDL opened $DISPLAY when its video started; a program that changes $DISPLAY after that would have the header ask another server or screen than the window's |
| open() calls `SDL_SyncWindow()` for a window too, not only for fullscreen | The display check reads the window's place from the X server; an unmapped window has none yet, and `WARNING=window-on-other-display` could not fire |
| A fullscreen window on another display than the one asked for fails open(); a window (`desc.windowed`) there opens with `WARNING=window-on-other-display` | A fullscreen run on the wrong monitor has the wrong mode, grid and calibration. A window manager may place a window where it likes, and a windowed run is a development run |
| GLX_OML: the window's display is the one on $DISPLAY's X screen (from the RandR walk) that holds the window's center (the one asked for first, for clones), the center read from the X server: `xcb_get_geometry()` and `xcb_translate_coordinates()` to the root, on a connection of the header's own. SDL's `SDL_GetDisplayForWindow()` when the walk does not give SDL's list or the X server does not answer | `SDL_GetDisplayForWindow()` takes the first display in SDL's list that holds the window's position. Every X screen's root starts at 0,0: from `:0.1` with no RandR primary on screen 1, SDL lists screen 0's output first and named it for a window on screen 1, and open() refused a correct run (below). `SDL_GetWindowPosition()` is no source either: SDL 3.4 gives a fullscreen window the origin of `SDL_GetDisplayForWindow()`'s display (`SDL_video.c`, `SDL_GetWindowPosition()`). It would hold here only because both X screens' displays are at 0,0 at one size. With screen 0's display at 0,0 2560x1440 and screen 1's two at 0,0 and 1920,0, a window on screen 1's second display would have had SDL's origin 0,0, a center on the first, and a refused open |
| GLX_OML: a `desc.display` on another X screen than $DISPLAY's is refused before the window, naming the `desc.x_display` for it | SDL 3 puts every window on $DISPLAY's screen (Two X screens). SDL does not say which X screen a display is on, so open() walks RandR in SDL's order (the default screen's primary output, then each screen's outputs that are not disconnected and have a CRTC) and uses the walk only when it gives SDL's list, display by display, by bounds. Without RandR, with `SDL_VIDEO_DISPLAY_PRIORITY` set, or when the walk differs, open() goes on without the walk |
| GLX_OML: `desc.display` 0 is the first display on $DISPLAY's screen; with no display SDL lists on that screen, open() is refused | SDL's primary is the default screen's primary output. With that output disconnected (its CRTC still on), SDL listed only screen 0's display, and a window opened from `:0.1` went to screen 1 with screen 0's mode and bounds |

The screen holds a `yscr_display_info` and a flag for the display a run
used. `yscr_display_info` is 192 bytes; its `x_display` is 64 bytes: a
host name and a display number, as `workstation.lab.example.org:10.0`,
fit; 32 bytes cut them. The describe
line's display field has room for a 63-byte name and a 63-byte
`x_display`.

Measured on the Linux desktop (two X screens, ZaphodHeads; SDL
3.4.18), 2026-12-18:

- Screen 1's monitor off (DisplayPort-5 reported disconnected, its CRTC
  still on): SDL listed 1 display from `:0.1`, the RandR walk 1.
  `desc.display` 0 from `:0.1` is refused ("X screen 1 ($DISPLAY :0.1)
  has no display SDL lists"); `test_screen_glx` part 10, which opens on
  `:0.1`, fails at that refusal (without the refusal, its window had
  screen 0's display).
- Screen 1's monitor on: SDL listed 2 displays from each X screen, the
  walk 2. Both are at 0,0 1920x1080, because each X screen's displays
  start at 0,0, so the bounds alone match two. The bounds alone give the
  display on $DISPLAY's screen, from `:0.0` and from `:0.1`. Asked for
  screen 0's display from `:0.1`, open() refused with `desc.x_display
  ":0.0"` in the message; part 10 passes.
- The player with a rig profile that names screen 1's monitor, from
  `:0.0`: refused before a data folder; with `DISPLAY=:0.1`, it ran on
  that monitor, and session.json's `display` names it.
- No RandR primary on screen 1 (`xrandr -d :0.1 --noprimary`; put back
  with `xrandr --screen 1 --output DisplayPort-5 --primary`): SDL lists
  screen 0's display first from `:0.1`. With `SDL_GetDisplayForWindow()`
  (without the walk), a fullscreen open of screen 1's display from `:0.1`
  failed: "the window is on display 1 ('MD-2402 24"' ...), not on the
  display asked for, 2 ('PHL 278B1 27"' ...)". With the walk, it opens,
  and `yscr_get_display()` names 'PHL 278B1 27"'. The primary was put
  back after each run.

Where the check of the window's display can fail: on GLX_OML, always
(the X server gives the window's center). On the other backends it reads
`SDL_GetDisplayForWindow()`. When open() switches the mode, SDL gives the
mode's display, which is the display asked for, so the check cannot fail.
In the desktop mode, SDL gives the first display in its list that holds
the window's position, so the check fails only when the window is
outside the display asked for. Neither case was seen outside X11.

## The clock before the look

A wait reads the clock before it looks at the result. A wait that looks
at a result first and then reads the clock can give up on a result that
came in time: if the OS stops the caller between the two, the clock read
comes after the deadline, and the wait gives up on a result that came
during the stall. ysp/eye.h, ysp/device.h, ysp/net.h, ysp/rt.h and
ysp/audio.h follow the same order. These loops of this header read the
clock first; with the look first, a stall after the look did this:

| Where | What a stall after the look did |
|---|---|
| `yscr_wait_flip()` | Estimated the flips that completed in the stall (`YSCR_FLIP_ESTIMATED`, tier 3) where it could measure them |
| `yscr_close()`'s wait for the last flip | Put an estimated record in the ring for a flip that completed in the stall |
| GLX_OML's probe at open | Refused the open: "no Present event for a swap", for an event that came in the stall. Its UST check read the clock after the event, so a stall longer than 4 periods and 100 ms also failed it: "the Present UST is N ms from CLOCK_MONOTONIC" |
| GLX_OML's acquire (each frame) | Called a flip whose Present event came in the stall `YSCR_FLIP_OCCLUDED` |
| The input bridge's last close | Kept SDL up to the process's end (`sdl_kept`) for a push that left in the stall |
| The settle at open | Gave `YSCR_SETTLE_FAILED` past `st_max` (and failed a strict open) on a run that the flips in the stall settled. Its last look was the drain in the last `yscr_begin()`, before the clock read at the loop's top |
| COMPOSITION's acquire (Windows) | Called a present whose statistic came in the stall `YSCR_FLIP_OCCLUDED`, and gave `YSCR_ERR_TIMEOUT` for a buffer freed in the stall |

The clock read first costs nothing in the frame loop. Measured on the Linux desktop
(i5-14500, GCC 12.2 `-O2`, load average 1.7 from other jobs): the SIM
backend on ysp/rt.h's virtual clock, so a wait is a jump and the real
clock around a call is its CPU cost; `yscr_begin()`, `yscr_flip_at()`
and `yscr_wait_flip()` each frame, 200,000 frames a run, 5 runs of each
build, alternated:

| | `yscr_wait_flip()` median | p99 | Frame median | p99 |
|---|---|---|---|---|
| Look first | 115 to 126 ns (one run 74) | 128 to 134 ns | 380 to 395 ns (one run 245) | 399 to 411 ns |
| Clock first | 116 ns | 127 to 132 ns | 382 to 400 ns | 406 to 413 ns |

On GLX_OML, the acquire adds no clock read and no system call when the
event comes before the deadline. Not measured on a display.

The settle at open did not change in time either: its extra look runs
only past `st_max`. A GLX_OML fullscreen open on X screen 0 (DisplayPort,
1920 x 1080 at 60 Hz, load average 0.5), 10 opens of each build,
alternated in groups of 5: 463 to 500 ms with the look first (median
479.6 ms), 463 to 496 ms with the clock first (median 477.5 ms), 22
settle flips each. The times are
whole frames apart.

## A message for every failure, ns in the desc

The header follows the repository conventions (README.md, Conventions).
Three decisions:

- **Every failing call on a screen writes `yscr_error()`.** `yscr_begin()`
  can return `YSCR_ERR_TIMEOUT` or `YSCR_ERR_LOST` from the swap path, and
  about 10 examples print `yscr_error()` after a failed begin: an empty
  message tells them nothing. Each public call runs inside a wrapper: it
  hides the first byte of the message, runs the call, and then either
  keeps the message the call wrote, writes "ysp_screen: <call>: <code's
  text>", or puts the byte back after a success. The cost is two byte
  writes per call, also in the frame loop; `snprintf()` runs only on
  failure. The group calls write into the screen at fault, or into the
  first screen when no screen is at fault. `yscr_native()` takes a
  non-const screen so that it can write. No call on a screen is for
  another thread (MEMORY AND THREADS), so no call is an exception to the
  rule.
- **The panic times are `int64_t` ns**: `desc.panic_window_ns` and
  `panic_grace_ns`. The names end in `_ns`, so code written for `int32_t`
  ms fields (`panic_window_ms`) fails to compile and does not wait a
  million times shorter. `desc.trigger_spin_ns` is `int64_t`, as
  `yrt_worker_desc.spin_ns` is.
- **Kept.** `yscr_restamp()`'s `sdl_ticks_ns` is SDL's clock, not the
  ysp_rt clock, and keeps its `uint64_t`. `yscr_record.phase_ns` is a
  `uint32_t` that the caller only reads (a phase of one frame, with
  `YSCR_PHASE_UNKNOWN` as its sentinel): changing it would change the
  record's size and the ring's layout for no caller benefit.
  `desc.lead` is a fraction of a period, not a time.

## Enum values in the parameter table

Every ysp parameter table has one row shape: `name`, `type`, `min`, `max`, `def`, `unit`, `doc`, `values` ([conventions.md](conventions.md), "Parameter tables"; gap G6 of [experiment_format.md](experiment_format.md)). `values` is `yscr_param`'s last field. ysp/gfx.h's
`ygfx_desc_params()` and ysp/video.h's `yvid_params()` return
`yscr_param` too, so their enum rows have values.

| Row | values |
|---|---|
| `backend` | `auto=0,dxgi_flip=1,composition=2,glx_oml=3,wayland=4,metal=5,web=6,sim=7,custom=8` |
| `patch.corner` | `top_left=0,top_right=1,bottom_left=2,bottom_right=3` |
| `settle` | `auto=0,strict=1,warn=2,off=3` |

A range of 0 to 8 with a doc text that names only some values does not
tell a reader whether the others exist. `values` lists the C enum, not
what opens here; the doc says which are stubs (`open()` refuses the
WAYLAND stub with a message, and WEB outside Emscripten).
`patch.corner` and `settle` are `YSCR_` macros, not a C enum, so the
test's names of them need a case by review when a macro is added.

`key_dedup_ns`'s default is 5e7, not 0: a zero field filters a key's
second report within 50 ms, and a designer that showed 0 suggested no
filter. The other zero defaults are the zero itself or a sentinel the
doc names (`display` 0 is the primary display, `depth` 0 the path's).

A test opens a SIM screen with a zero desc and compares each default
with what the screen holds (`lead`, the patch size, the abort key and
modifiers, the settle flips, minimum and cap, the SIM period) or with the
constant open puts in where the screen keeps none (`window_w` 800,
`window_h` 600, `refresh_den` 1, the panic presses, window and grace, the
key filter's `YSCR__KEY_DEDUP_NS`). `tests/adapt/param_tables_test.c`
checks across headers that no table names a row twice and that each
default is one of its values.

## SIM on a virtual clock

On the real clock, `--sim` self-checks failed on loaded CI runners
(macOS most often): the SIM presenter sleeps to a vblank grid on the real
clock, so a slow host dropped whole frames, and a check that compared
with the script failed or had to allow the drop. Ten examples allowed
it: `trial_adjustment`, `trial_srt`, `trial_stroop`, `trial_rdk`,
`trial_same_different`, `trial_sternberg`, `trial_mouse_tracking`,
`web_av_sync`, `audio_av_sync` and `audio_schedule`.

The core reads its clock at about 60 places through one compile-time
macro, and three examples compare audio onsets from miniaudio's real-time
null device with flip onsets. The design does not touch those 60 places.
It moves the clock under them:

- **ysp/rt.h owns the virtual clock.** `yrt_virtual_begin()` makes
  `yrt_now_ns()` virtual for the whole process. The thread that called it
  is the driver: its `yrt_sleep_until()` jumps the clock to the deadline
  at once. Other threads wait in real time until the driver gets there.
  Virtual timers run on the driver, in time order, inside its waits.
  rt.h's VIRTUAL CLOCK has the rules.
- **The SIM presenter needs nothing of its own.** Its sleep to the vblank
  is a `yrt_sleep_until()`, which on the virtual clock is the jump. So
  the core's prediction, `flip_at()`, the waits and the ring stamps all
  read one clock, and no frame can drop. A CUSTOM presenter that times
  itself with `yrt_now_ns()` (`screen_sync_check --sim-vsync-off`) runs on
  it too.
- **The screen refuses a real backend on the virtual clock.** A display
  flips on real time; its records against a virtual prediction would be
  nonsense. The describe line says `clock=virtual`, so a log of a dry run
  cannot pass for a measurement.
- **The audio null device is virtual too** (ysp/audio.h). On the virtual
  clock `YAU_BACKEND_NULL` is the header's own device: a virtual timer
  renders one block a period at the block's own time. The fit is exact,
  and an onset is on its plan within half a sample.
- **Video decodes inline** (ysp/video.h). A decode thread on real time
  could not keep up with a frame loop that never waits: `video_play
  --sim` showed 6 frames and dropped 54, a different count each run.
- **Costs stay real.** A record's phases (DRAW, UPLOAD, SWAP) are costs:
  they read `yrt_real_ns()`, the real counter on either clock, through
  the seam `YSCR__COST_NOW()`. Through `yrt_now_ns()` they read 0 for
  DRAW and the 16.7 ms jump for SWAP. The instrumentation zones are real
  too, so `screen_flipstats --sim` reports the header's CPU cost and the
  draw phase in real microseconds. Times that feed a plan or a record
  (onsets, the prediction, the flip's call and return) stay on
  `yrt_now_ns()`.

The examples call `yrt_virtual_begin(0)` right after they parse `--sim`.
Their checks are exact: an onset is the plan, an RT is the script's to
the nanosecond (or within 1 us where the script times from a plan that is
off the 16666667 ns grid), and an audio onset is on its plan within half
a sample. `trial_mouse_tracking --raw-mice` gives the init of the sample
that passes 10 px, exactly, with and without raw counts (on the real
clock, CI run 38410242460 gave an init of 0.2247 s with `--raw-mice`
against 0.2913 s without).

Determinism, measured on 2026-10-14 on the Iris Xe laptop (Windows 11,
16 logical CPUs): the CI list of 49 `--sim` and `--null` runs.

| Build | Runs | Exit codes as CI expects | Output of the virtual-clock runs |
|---|---|---|---|
| MSVC 19.44 Release | 2 idle, 1 beside 24 CPU-bound processes (`burn.exe`) | 49 of 49 in each | data files and standard output identical in all 3 |
| MinGW-w64 gcc 16.1 Release | 1 idle | 49 of 49 | data files and standard output the same as MSVC's (paths aside) |
| WSL2 Ubuntu 22.04, gcc 11.4, SDL 3.4.0 console | 2 idle | 49 of 49 in each | identical between the 2 (paths aside) |

The lines that differ between runs print a real cost (the phases and
header costs of `screen_flipstats`, the build, draw, decode and upload
times of the gfx and video examples, the battery level), and the frames
of `gfx_capture`, which stays on the real clock: its writer thread is
real, and on the virtual clock the frame loop outran it (6 of 21 chosen
frames read, against 21 of 21 on the real clock). Every other run but
`trials_save_rows` (it reads no clock) is on the virtual clock. The MSVC
list took 25 s idle and 29 s under the load.

## The web backend

`YSCR_BACKEND_WEB` is the presenter for a browser: SDL3's Emscripten
canvas, a WebGL2 context the header makes, frames paced by awaited
`requestAnimationFrame` callbacks. [web.md](web.md) has the how-to guides,
the measurements and what a browser can claim; this section has the
design decisions that touch the core.

- **Tier and path.** A browser observes no flip, so every web record is
  `YSCR_TIER_WEB` (5), below the simulated display, with
  `YSCR_PATH_BROWSER` and `ONSET_PLANNED`. The record has no other field
  for the web.
- **The onset.** The first callback time after both the callback that
  drew the frame and the present call (`yscr__web_shown()`). The callback
  time alone was 1.3 ms before the present call after a task that ran past
  a vsync (headless Chrome 154).
- **No sleeps.** The presenter sets `native_target`, so `flip_at()` never
  waits; a wait on the browser's main thread is a busy loop that stops
  rendering. It cannot hold a drawn frame either (the drawing buffer is not
  preserved), so a later target is recorded `EARLY`.
- **Planning.** On the web the next frame is planned from `yscr_begin()`'s
  own prediction, not a vblank after the last plan: a frame planned late
  shows at the next browser frame all the same, and the rule "never the
  vblank the last frame was planned for" then kept every later frame a
  vblank ahead (598 of 600 records `EARLY` in one headless run).
- **Stale callbacks.** `acquire()` and `bind()` skip a callback that ran
  more than half a period ago: a frame drawn there was replaced by the next
  callback's draw before it was composited.
- **Settling.** The presenter's own rule on the callback intervals, warn
  only; the core's rule needs OS vblank statistics, which a browser has
  none of.
- **Where it runs.** `yscr__web_shown()` and `yscr__web_steady()` compile
  on every platform, so the core test checks them. The presenter itself
  runs only in a page: the demos ran in Chrome 154 (headless and headed),
  Edge 155 and Firefox 154 to 157 (headless).
- **Input stamps.** `yscr_event_input()` on the web backend replaces
  SDL's handler time of a key, mouse button, touch or pen press or
  release with the DOM event's `timeStamp` where a capture listener
  recorded it. The match is by the time the listener ran, which is in the
  same task as SDL's handler and just before it, so it needs no key or
  button mapping between the DOM and SDL. `yscr_poll()`'s time stays
  SDL's: a program that reads SDL's events itself (the gallery) keeps what
  SDL gives. The matching is JavaScript and has no native test;
  `selftest.html` reports, per run, how many events got the DOM's time
  ([web.md](web.md), "Input: touch, the mouse and the DOM's time").
- **Fullscreen.** The page owns fullscreen; the header never asks and
  keeps SDL from leaving it. SDL 3.4.2's port applies a window's flags at
  create, destroy and a show, and its driver calls
  `emscripten_exit_fullscreen()` whenever the document is fullscreen and
  the window is not flagged fullscreen. Flagging the window fullscreen was
  not tried: SDL's resize handler sizes a fullscreen window's canvas to
  the page (`Emscripten_HandleResize()`), and the demos keep the drawing
  buffer they opened with. So the document's `exitFullscreen` is a no-op
  during `SDL_CreateWindowWithProperties()` and `SDL_DestroyWindow()`, and
  SDL's `visibilitychange` handler is removed after the create. Evidence
  and the page's side are in [web.md](web.md#fullscreen).

## An extension phase

A renderer extension's CPU time on the frame thread (its render and its
wait for the renderer's fence) has a phase of its own. The filly renderer
probe ([filly_probe.md](filly_probe.md), section 5) had none and charged
the time to `YSCR_PHASE_SCRIPT`; a late frame then could not say whether
the script or the renderer took its time.

| Part | Why |
|---|---|
| `YSCR_PHASE_EXTENSION` (6), `YSCR_N_PHASES` 7 | rig_spec.md section 12: a Renderer's frame time is a phase in the flip record. The indices 0 to 5 are those of the other phases, so code that names them needs no change |
| `yscr_mark()` takes it | It ignores `_GPU` (5) (a CPU mark would replace "unknown" with a time) and indices out of range |
| `yscr_record.phase_ns` has 7 entries | The record is 80 bytes on x86-64: the 7th entry takes what was tail padding, and `code_risk` sits 4 bytes later. A binding or a share table that carries the record must be built with this layout |
| The ring's FLIP event carries phases 0 to 5 only | Its 40-byte payload is full (`u.u32[9]` is the frame index). The record (`f.done`, `on_flip`, `yscr_wait_flip()`) and the data set (ysp/dataset.h, frames.csv's `extension_s`) have it. A reader that takes `u.u32[3 + k]` for `k < YSCR_N_PHASES` would read the frame index as phase 6, so `examples/screen/flipstats.c` reads 6 phases |

Users of the phase: ysp/dataset.h (`yds_frame.extension_ns`, the last
column of frames.csv); the player (`--sim` empties it with the other
costs); ysp-vis (Python `PHASE_EXTENSION`, `mark()` takes it, a
`Record`'s `phases` has 7 entries); the MEX files (`'mark'` takes
`'extension'`, `phases` 1 x 7, the record row n x 16); `bindings/share`
carries the record by pointer and is built with it.

## Sub-frames

A PROPixx in QUAD4X or QUAD12X shows each 120 Hz input frame as 4 or 12
sub-frames ([dpx.md](dpx.md#sub-frames)). A flip record's onset is then
the input frame's, not each image's light. The design is
[dpx.md](dpx.md#what-screenh-must-report); ysp/gfx.h draws the
sub-frames ([gfx.md](gfx.md#v0230-sub-frames-propixx-quad4x-and-quad12x)).

| Part | Why |
|---|---|
| `yscr_subframes` from the caller, by `yscr_set_subframes()` | screen.h stays device-free: it does not include ysp/dpx.h. ygfx_set_subframes() passes its layout on, so one call sets both |
| `yscr_record.subframes` (n) and `subframes_gen` (the layout's generation, mod 256) in 2 bytes of the record | The record is 80 bytes on x86-64. A record keeps 2 bytes, not 12 onsets: `yscr_subframe_onset(s, r, k)` computes t_k = onset + latency_ns + onset_ns[k] from the layout in force, and gives 0 for a record of another generation. The generation wraps at 256 calls, so a record read more than 255 layouts later can be misread |
| The period is checked against the measured one: over 1% refused, over 200 ppm kept with `WARNING=subframe-period` in the describe line and bit 0x100 in `YSCR_EV_SUBFRAMES` | The onsets are k T / n of the period the caller computed them for. 1% is another mode. 200 ppm is 1.5 us of error at the last sub-frame of a 120 Hz QUAD12X frame, and it grows across a trial if a caller extrapolates; the design asked for a log entry past "a few ppm", and a display's period measures within tens of ppm here (59.9993 Hz, +12 ppm on the desktop). The bound is a choice, not a measurement: a PROPixx run should set it. The check is made at the call against the fitted period, which is the mode's nominal period until 64 vblanks have been fitted after open or a restart (0.53 s at 120 Hz); a layout set before that is checked against the nominal period |
| Refused inside a frame | The frame between begin and flip was planned with the layout in force at begin |
| Flip hooks, triggers and codes act per input frame | Pixel Mode's code is sub-frame 0's top-left pixel (and at QUAD12X it shows in sub-frames 0, 4 and 8); a DOUT edge at sub-frame k is a later ysp/dpx.h output (dpx.md) |

Not measured: any sub-frame's light. What a photodiode run must measure
is in [dpx.md](dpx.md#what-a-propixx-and-a-photodiode-must-measure).

## Other Windows details

### The video device

`desc.d3d11_video` follows ysp/video.h's design:
`D3D11_CREATE_DEVICE_VIDEO_SUPPORT` on both device creations, and
`SetMultithreadProtected(TRUE)` through `ID3D11Multithread`
(ID3D10Multithread has the same IID). `yscr_native()` reads
`video` and `mt_protected` from the device, not from the desc. With the
flag, both were 1 on DXGI_FLIP and on COMPOSITION; without it, both were
0.

The header's CPU time per frame on the Iris Xe laptop, under the
measurement lock, `screen_flipstats --windowed --topmost --frames 1800`,
AC. Three rounds, interleaved, flag off and on. "begin" is begin() minus
its wait; the window was on the overlay path:

| Round | Build | begin mean us | p50 | p99 | flip mean us | pump zone mean us |
|---|---|---|---|---|---|---|
| 1 | off | 25.2 | 23.8 | 62.8 | 1.96 | 9.2 |
| 1 | on | 26.3 | 23.8 | 51.6 | 2.01 | 10.2 |
| 2 | off | 22.5 | 20.3 | 92.5 | 1.71 | 8.9 |
| 2 | on | 24.5 | 19.2 | 38.3 | 1.54 | 12.0 |
| 3 | off | 23.5 | 21.7 | 41.9 | 1.72 | 9.2 |
| 3 | on | 19.6 | 18.5 | 37.8 | 1.54 | 7.2 |

Other compilers ran during round 1 (each run waited for none to be
running at its start). No difference shows beyond the spread between
rounds. Interleaved runs for ysp/video.h agree: begin 21.0 to 22.0 us off
against 21.2 to 21.9 us on, p99 43 to 45 us both. With no decoder on the
device, the protection costs nothing measurable. The header misses its
20 us bar in these runs, on the OS calls. The case with a decoder on the
device belongs to ysp/video.h's measurements.

### The window icon

The icon is Escher's impossible cube (a brain and a Penrose tribar were
the other candidates). The 48 pixel size is ray-cast from 3D square beams
with three face shades, and one pair of beams overlaps the wrong way
round. The 16 and 32 pixel sizes are drawn as line art, because the
ray-cast was a dark blob at 16. The palette has 5 colors, stored as runs
of 4-bit indices: 1292 bytes of runs and 20 of palette.

SDL 3.4's `SDL_SetWindowIcon` with alternate images gave the window one
32 pixel icon for both ICON_SMALL and ICON_BIG (read back with
WM_GETICON at 96 dpi), so Windows would shrink it for the title bar. On
Windows the header sets ICON_SMALL and ICON_BIG itself: the smallest of
its sizes at least as large as the window's icon metric at its dpi. Read
back, ICON_SMALL was the 16 pixel art and ICON_BIG the 32, every pixel
equal to the header's.

### Event handles

COMPOSITION's `open()` gets 5 event handles from DComp's presentation
API: `GetPresentStatisticsAvailableEvent` and `GetLostEvent` of the
presentation manager, and `GetAvailableEvent` of each of the 3 buffers.
Each call returns a new handle that the caller owns, and the release of
the manager and the buffers does not close them. So `close()` closes the
5 events after it releases the objects. DXGI_FLIP closes its one
waitable object.

`screen_window_test --only cycles` lists the process's handles by type
(`NtQueryInformationProcess`, ProcessHandleInformation, and
`NtQueryObject` for the type name) after the second cycle and after the
tenth, and prints the new ones. 10 opens and closes of a 480 x 300 window
a backend, settling off, on the Iris Xe laptop: no new handle in cycles 2
to 10 on COMPOSITION and on DXGI_FLIP, with the window thread ON and OFF.
Without the close of the 5 events, COMPOSITION gained 40 handles (Event
40) in cycles 2 to 10. With the window thread OFF, the thread count of
the process was 1 higher once at the end (COMPOSITION), with no thread
handle among the new ones: that is the OS's thread pool, not the header.

### 32-bit Windows

MSVC has no `InterlockedExchange64` for x86. So the 64-bit stores (the
abort state, the window thread's heartbeat and release time) go through
one helper that uses `InterlockedCompareExchange64` in a loop on x86 and
`InterlockedExchange64` elsewhere. COMPOSITION refuses x86 as it refuses
ARM64: its C declarations of the COM methods that return a struct by a
hidden pointer were checked on x64 only (`tests/compile/screen_com.cpp`),
and AUTO falls back to DXGI_FLIP. The x86 build compiles with MSVC 19.51
(vcvars32, `/W4 /WX`; C11, C11 with `YRT_NO_THREADS`, and C++17), and the
core test passes on it. No x86 program opened a window: there is no x86
ANGLE here.

## macOS: the header owns the CAMetalLayer

`YSCR_BACKEND_METAL` is the macOS swap path, and AUTO there. It needs
macOS 14 (Sonoma) or later, ysp's floor ([The macOS 14
floor](#the-macos-14-floor)). The probe of
[screen_macos_probe.md](screen_macos_probe.md) chose its shape; this
section says what was built from the probe's results and why the header
calls Objective-C as it does.

The runs in "The path", "The sync, checked by read-back" and
"Objective-C from C": Apple M2 Mac mini, macOS 27.0.1, SDL 3.4.0, ANGLE
from Electron 43.8.3 (`EGL_VERSION` "1.5 (ANGLE 2.1 git hash: unknown
hash)"), 2026-11-05. **The console session was locked for every run**,
so no frame reached the panel: every `presentedTime` was 0. Other builds
ran on the machine at the same time. These runs are not timing results.

### The path

SDL's EGL path on Cocoa gives a context, but ANGLE then owns the layer and
exposes no flip time, no present time and no depth control (probe,
section 5.5). So, as on Windows, SDL makes only the window:

1. The window has `SDL_PROP_WINDOW_CREATE_METAL_BOOLEAN`, and the header
   makes its CAMetalLayer with `SDL_Metal_CreateView`.
2. ANGLE's display is asked for the Metal back end by name
   (`EGL_PLATFORM_ANGLE_TYPE_METAL_ANGLE`): this ANGLE's default on macOS
   is OpenGL. The layer's device is the one `EGL_METAL_DEVICE_ANGLE`
   reports, so one device serves ANGLE's queue and the header's. ANGLE
   does not take a caller's device (`eglCreateDeviceANGLE` gives
   `EGL_BAD_ACCESS`) or queue.
3. Each frame, `acquire()` takes the next drawable and makes current a
   pbuffer on the drawable's own IOSurface
   (`EGL_ANGLE_iosurface_client_buffer`), one per IOSurface, kept in a
   cache of 6. The layer cycled 2 IOSurfaces per run here, and 3 or 4 in
   the probe's `share` runs.
4. `present()` ends ANGLE's frame with an `eglCreateSync` of type
   `EGL_SYNC_METAL_SHARED_EVENT_ANGLE` on the header's MTLSharedEvent, with
   the present id as the value, and `glFlush`. The header's command buffer
   waits on that value (`encodeWaitForEvent:value:`), draws the patch and
   the codes as blits from a staging buffer, copies code rows to a
   read-back buffer when asked, and presents with
   `presentDrawable:atTime:`.
5. The presented handler reports `presentedTime`. A time of 0 is a
   drawable not shown: the core estimates the flip, and it is OCCLUDED when
   the window's `occlusionState` lacks Visible or the session is locked.

GL's row 0 lands on IOSurface row 0, the top of the screen (checked with a
scissored clear read back from the IOSurface; ANGLE's Metal display has no
`EGL_ANGLE_surface_orientation`). So `rows_top_down` is 1 on METAL, as on
DXGI_FLIP and COMPOSITION, and ysp/gfx.h takes its origin from it.

### The sync, checked by read-back

`tests/adapt/screen_metal_test.c` draws each frame with a GL clear and a
400-iteration fragment loop over the window, both writing the frame's
own value, and the header's command buffer copies the center pixel after
its wait (a test seam, `YSCR__MTL_SYNC_PIXEL`). The read-back needs no
shown frame, so it ran on the locked screen:

| Run | Frames read back | Not their own frame's |
|---|---|---|
| 8 bits, 800 x 600 window | 120 of 120 | 0 |
| 10 bits (`desc.color_depth` 10) | 30 of 30 | 0 |
| 8 bits, the wait removed | 120 of 120 | 21, each the frame two before |
| 10 bits, the wait removed | 30 of 30 | 2, each the frame two before |

The seam waits for the frame before at each present, so every frame is
read; without the seam, a read-back still running at the next verify is
skipped, never waited for.

The code self test (all 256 values of each channel through the blits, in
the layer's format, into a texture and back) passed; 150 to 158 codes read
back in a 60-frame fullscreen run, none differing.

### Objective-C from C

The header must compile as C99 and as C++ on every platform, and its
implementation is one translation unit the caller picks. Two ways were
open: require that translation unit to be Objective-C on macOS, or call
the Objective-C runtime from C. The header calls the runtime from C:
`objc_msgSend` cast to each method's exact prototype (the ABI needs the
exact one: a `double` return, `MTLSize` and `MTLOrigin` passed by value),
with libobjc, CoreFoundation, CoreGraphics, CoreVideo and ANGLE loaded at
run time and no Apple header but `TargetConditionals.h`, `dlfcn.h` and
`mach/mach_time.h`. Reasons:

- ysp/video.h's AVFoundation backend makes the same choice
  (`include/ysp/video.h`, "AVFoundation backend"): one rule for every
  Apple backend, and a caller builds every ysp header the same way.
- An Objective-C translation unit would change how the caller builds, and
  the bindings (`ysp-vis`, MEX) compile the headers as C.
- Apple's framework headers bring ApplicationServices and CarbonCore's
  globals into the caller's translation unit (ysp/video.h found `pi` and
  `Rect` there).

The cost is a Block: Metal's presented handler takes one. The header
builds global Block literals by hand to the Block ABI (`isa`
`_NSConcreteGlobalBlock`, flags IS_GLOBAL and HAS_SIGNATURE, signature
`v16@?0@8`), one per slot of a process-wide table of 64, so Metal's
`Block_copy` is a no-op and a handler that comes after its screen closed
finds its slot orphaned and frees it. A handler touches only that table.
Nothing measured contradicts the choice; the read-backs above and the
code self test went through it.

### The constants, measured

The probe's timing session of 2026-11-05
([screen_macos_probe.md](screen_macos_probe.md), section 6: the M27Q at
59.9505, 120 and 144 Hz, unlocked, AC, **a Screen Sharing session open**)
set the presenter's constants. The numbers below are the
probe's, on its own CAMetalLayer. This header's own frame loop then ran
in `tests/adapt/screen_metal_test.c` on the unlocked screen (800 x 600
window at 59.95 Hz, about 4.5 ms of GPU time a frame): 120 of 120 frames
shown, 119 of 119 a vblank after the one before, 0 dropped, tier 2; at 10
bits 30 of 30 and 29 of 29. That is a functional test, not a timing run.

| Item | Where | Value | The rows |
|---|---|---|---|
| (a) the target passed to `presentDrawable:atTime:` | `YSCR__MTL_TARGET_LEAD` | planned vblank minus 0.5 period | A drawable shows at the first presentedTime vblank at or after its target, less about 0.4 ms, not at the nearest: targets from 0.9 or 0.95 period before a vblank up to it showed on it (2155 of 2160, every kind and rate), 0.05 to 0.1 period after it a vblank late (360 of 360). Half a period is that window's middle. The tie that made "minus half a period" a risk is a rule of COMPOSITION's, not Core Animation's |
| (b) frames in flight | `YSCR__MTL_IN_FLIGHT`, `caps.max_in_flight` | 2 | The presented handler comes 0.30 to 0.76 ms after presentedTime, and a commit needs a period plus 0.65 to 1.18 ms before its vblank. So waiting for the frame before showed every other vblank (the probe's `links`: 1896 frames in 60 s, 1701 of 1896 steps of 2 vblanks); `begin()` waits for the frame two before |
| (b) depth | `yscr__path_table` (COMPOSED) | 2 | Every commit up to phase 0.907 to 0.940 of a period showed two vblanks later, every kind and rate |
| (b) margin before a vblank | `YSCR__MTL_MARGIN_NS`, `caps.margin_ns` | 2 ms | The deadline's excess over a period (up to 1.18 ms) plus the present call (encode and commit p99 0.45 ms, max 0.93 ms). With `caps.margin_ns` a presenter states its own, and the core takes the larger |
| (b) drawables | `YSCR__MTL_DRAWABLES` | 3 | 2 or 3 changed nothing with one frame in flight (300 of 300 shown both); with two in flight and one drawn, 3 keep one free |
| a target far ahead | `YSCR__MTL_AHEAD_MAX_NS` | held until 0.5 s ahead | 0.1 to 1.0 s ahead showed on target (1 of 1 each); 2 and 5 s ahead did not show, and every later present in that layer was dropped for 6.5 s. `flip_at()` sleeps until such a target is 0.5 s ahead (`held_far=`) |
| (c) the tier | `yscr__mtl_tier()` | 2 for a shown flip, every kind | presentedTime moved with every late frame (30 of 30 per kind and rate), always came before its handler, and sits on its own grid to under 1 us (0.64 us max): an OS time for the vblank the frame showed on, not a plan. That is DXGI_FLIP's composed tier ([Tiers](#tiers)). Not tier 1: no photodiode has run, CVDisplayLink's `inNow` puts the vblank 0.40 to 0.45 period earlier (one of the two is not the scanout's vblank, or neither is), and the window kinds measured alike, so no path is known. An estimated flip (presentedTime 0) stays tier 3 |

The clean session (no Screen Sharing) checked every row and changed none
([Window kinds and Screen Sharing](#window-kinds-and-screen-sharing)).

A planned vblank is on presentedTime's grid: the header's grid comes from
the onsets it records, which are presentedTime. CADisplayLink's timestamp
lies on the same grid (0.1 us apart); CVDisplayLink's `inNow` does not.

macOS has no public call that says a window goes direct to the display,
so every Metal flip's path is COMPOSED and the describe line names the
window kind instead. The probe's runs decide each row: `present`'s
`quant`, `asap` and `late` runs per kind, and the photodiode for the tier
(probe, sections 6 and 8).

### Other choices

- **The period.** Never the mode's rate, which is a rounded label: the
  "60 Hz" HDMI mode measured 16.680417 ms nominal, 59.9505 Hz, where
  CoreGraphics and SDL say 60.000. The period at open comes from
  CADisplayLink ([below](#the-period-from-cadisplaylink)). The flips
  refine it as on Windows.
- **The clock.** `presentedTime` is mach time, and ysp/rt.h counts mach
  time on macOS. `CLOCK_MONOTONIC` counts sleep and is slewed (+0.58 ppm
  against mach time, measured). The presenter correlates the two clocks
  at open and every 10 s, so it is right with either; with ysp/rt.h's
  mach time the offset is 0 to the bracket.
- **Threads.** Cocoa keeps windows on the main thread and SDL's video
  lives there, so open(), the frame loop and close() run on the main
  thread; open() refuses another. There is no window thread on macOS.
- **nextDrawable** gives up after its 1 s timeout
  (`allowsNextDrawableTimeout`, set explicitly). A frame without a drawable
  draws into a 1 x 1 pbuffer and is estimated. With the screen locked the
  first probe run waited the full second on most frames in a window at
  normal level; in these runs every drawable came at once.
- **10 bits.** ANGLE's Metal display has no 10-bit or half-float config, so
  `desc.color_depth` 10 gives a BGR10A2Unorm layer and pbuffers on its
  'l10r' IOSurfaces with an RGBA8 config: a pbuffer's format is the
  IOSurface's. 8-bit codes are spread over 10 bits (`v << 2 | v >> 6`).
  `color_depth` 10 on another backend is refused, not drawn in 8 bits.
- **Input.** SDL's event times are restamped onto ysp_rt as on the other
  backends (SDL's ticks are mach time plus a constant, measured). SDL 3.4's
  Cocoa key and button times are late by a per-process offset;
  `yscr_event_input()` gives them `NSEvent.timestamp` (see "Keys and
  mouse buttons: NSEvent.timestamp").

### The period from CADisplayLink

CVDisplayLink is deprecated in macOS 15 and does not exist on iOS. METAL
needs a period only at open, and takes it from `CADisplayLink`
(`-[NSView displayLinkWithTarget:selector:]`). CVDisplayLink stays only
for a CADisplayLink that gives no callback ([The macOS 14
floor](#the-macos-14-floor)).

Which number: the probe's `links` run gave three candidates for the M27Q
at its "60 Hz" (docs/screen_macos_probe.md, 6.4):

| Source | Value | Note |
|---|---|---|
| CADisplayLink `duration`, `targetTimestamp - timestamp` | 16680417 ns (+-1) | the nominal timing, as CVDisplayLink's nominal period |
| CADisplayLink `timestamp` step | 16680375 ns (+-1) | 3597 steps; on presentedTime's grid, 0.1 us apart |
| presentedTime fit | 16680370 to 16680380 ns | what the flips show |

So the period is the step of the timestamps: the span of the callbacks
after the first (at least 3 callbacks, up to 6) over the whole periods in
it, counted on the duration, so a missed callback keeps its count. There
is no read without a callback: before its first callback the link's
numbers are 0. Waiting for callbacks inside open(), which runs on the
main thread: the link is added to the main run loop's common modes, and
open() runs the run loop in its default mode in 10 ms steps, pumping
SDL's events (the events stay in SDL's queue), for up to 6 callbacks or
250 ms. Nothing waits on another thread, so it cannot deadlock against
SDL's pump. Without a period from the link it falls back to
CVDisplayLink: with the display asleep (the session locked),
CADisplayLink gave no callback in 2 s while CVDisplayLink went on.

The describe line names the source and why:
`period=16680375ns(cadisplaylink)`, `(cvdisplaylink-no-callback)`,
`(cvdisplaylink-link-off-grid)` (callbacks came, but their steps are off
the duration) or `(mode-no-display-link)`.

**The first timestamp is left out.** In a process's first windowed open,
the first callback's timestamp was off the grid. Measured with a copy of
the header that logged each callback of the open's CADisplayLink
(2026-11-05, the Mac of the sessions, unlocked, no Screen Sharing, the
M27Q at "60 Hz"; 7 processes, two opens each). The first open did get
its 6 callbacks, within 124 to 141 ms of the link's start in the three
processes that logged it; the window was visible and the app not yet
active.

| Open | Step from the first timestamp to the second | Steps after it | Source with the first timestamp in the span |
|---|---|---|---|
| A process's first, windowed (5 processes) | 15.8, 19.8, 24.9, 21.1, 25.2 ms | 16680375 ns (+-1), every one | cvdisplaylink (5 of 5) |
| A process's second, windowed (5) | 16680375 ns | 16680375 ns | cadisplaylink (5 of 5) |
| A process's first and second, fullscreen (2 processes) | 16680375 ns | 16680375 ns | cadisplaylink (4 of 4) |

With the first step 1 to 5 ms off, the span of the 6 timestamps was no
whole number of periods within 1%, so the rule returned no period, and
the open fell back as if no callback had come. Of the other options:

- Wait after the window is shown and pumped: the callbacks already came
  in time (6 in 141 ms); the timing of the window was not the fault.
- Keep the link alive and read it once frames run: a second run-loop
  source for the life of the screen, for a number that 5 timestamps give
  at open.
- Take the period from presentedTime and drop the open's source: the
  flips refine the period already (`measured=` in the describe line), but
  the open needs a period before the first flip.

Leaving one timestamp out costs nothing and adds no thread or wait. On
the same screen, `tests/adapt/screen_metal_test.c`'s first check, the
process's first open, gave `period=16680375ns(cadisplaylink)`.

**The phase.** CADisplayLink's timestamps also lie on presentedTime's
grid, so they could anchor the grid at open, before the first flip, where
the backend takes it from the first presentedTimes. Not built.

### The macOS 14 floor

macOS 14 (Sonoma) is ysp's macOS floor ([rig_spec.md, section
9](rig_spec.md#9-platform-matrix)). METAL has no branches for older
systems: it calls CADisplayLink (macOS 14) and NSScreen's refresh
intervals (macOS 12) without asking `respondsToSelector:`. `open()` asks
`-[NSProcessInfo isOperatingSystemAtLeastVersion:]` for 14.0, once per
process and before ANGLE loads, and on an older system fails with:

```
ysp_screen: METAL needs macOS 14 (Sonoma) or later, ysp's floor; this system is older. Update macOS.
```

That call reports the real version to a binary built with any SDK, where
the system's version file can say 10.16 to an old one. No system older
than 14 was at hand; `tests/adapt/screen_metal_test.c` acts as one
through a seam (`YSCR__MTL_OS_14`).

**The case with no callback.** CADisplayLink gives no callback with the
display asleep, so a period source is still needed for it. The candidates
were measured with the display asleep (2026-11-05, Apple M2 Mac mini,
macOS 27.0.1, the M27Q on HDMI at its "60 Hz", whose period is 16680375
ns; the session locked; a 320 x 240 SDL window; 1 s each):

| Source | Asleep | Period it gives |
|---|---|---|
| CADisplayLink | 0 callbacks | none |
| CAMetalDisplayLink, drawables dropped | 59 updates | `targetPresentationTimestamp` steps exactly 16666667 ns: a 60.000 Hz grid, not the display's, 0.8 ms a second off |
| CAMetalDisplayLink, drawables presented | 3 updates | too few to read |
| CVDisplayLink | callbacks go on | nominal 16680417 ns, 2.5 ppm off |

CAMetalDisplayLink would remove the deprecated API, but asleep it gives a
period that is wrong by 0.08%, and nothing in its updates says so. So
CVDisplayLink stays, only for this case, and the header's comment says
why. The mode's rate stays the last resort, when neither link exists.

### Window kinds and Screen Sharing

The probe's clean session (docs/screen_macos_probe.md, section 6; the
Mac above, unlocked, AC, no Screen Sharing) repeated the first session,
which had a Screen Sharing session open. Per kind, on presentedTime's
grid:

| Kind | One commit: the latest that missed its vblank, a period plus | Three queued: commit to presentedTime p50 | Same, with Screen Sharing |
|---|---|---|---|
| window | 0.80 ms | 48.2 ms (3 periods) | 47.4 ms |
| borderless | 1.17 ms | 48.7 ms (3) | 48.1 ms |
| fullscreen space | 1.02 ms | **32.6 ms (2)** | 48.4 ms |
| fullscreen (a space too) | 0.53 ms | **32.6 ms (2)** | 48.5 ms |
| exclusive 120 Hz | 1.03 ms | 23.7 ms (2.84) | 23.8 ms |
| exclusive 144 Hz | 1.00 ms | 19.5 ms (2.81) | 19.6 ms |

The depth stays 2 in every kind, from the kind of evidence each option
needs:

- **Depth 1 in a space would plan wrong.** A depth of 1 says that a frame
  committed less than a period before a vblank shows on it. In a space,
  as in a window, no commit under a period plus 0.3 ms before a vblank
  showed on it, and `presentAtTime` one vblank ahead showed a vblank late
  in 140 of 140 per kind.
- **The space's shorter queue is the queue, not the deadline.** With three
  drawables queued, a space showed each frame two periods after its
  commit and a window three; with two drawables both showed two. The
  header keeps two frames in flight (`begin()` waits for the frame two
  before), so its queue never holds three. Its own loop in a space
  (`tests/adapt/screen_metal_test.c`, `fullscreen`, 1920 x 1080, `kind=space`):
  120 of 120 shown, 119 of 119 a vblank apart, 0 dropped, at depth 2.
  The first try, with the window's per-pixel load at 4.3 times the
  pixels, dropped 24: the GPU's load, not the depth.
- **No learning from presentedTime.** The core already corrects the grid
  from the flips, and a frame shown early cannot happen with a target
  half a period before its vblank. A learner would add a state with
  nothing measured for it to find.

The space's shorter queue is the one sign of a direct path: a display
that holds the drawable on screen while the compositor holds no copy
would give it. Nothing public says so, and the Metal HUD's present mode
was not recorded (`log stream` needs an administrator here). The tier
stays 2.

**Screen Sharing changes the queue.** With a Screen Sharing session open,
a space queued as a window (three periods), and SDL3's EGL path showed
48.6 ms in a space against 32.8 ms without it. The one-commit deadline
and the `presentAtTime` rule did not change. A window opened right after
another process left a fullscreen space showed no frame with Screen
Sharing (3 of 3) and every frame but the first 6 without it (1 of 1).
For timing work, close Screen Sharing. The header does not detect it: no
public call that says the screen is being captured was found.

### Keys and mouse buttons: NSEvent.timestamp

SDL 3.4 on Cocoa stamps a key or mouse event with `NSEvent.timestamp`
plus a process-wide offset: the shortest read delay seen so far (3.8 ms
on a process's first key, then down to 0.2 ms; probe, 6.9). It stamps a
modifier key when it reads it. Its `Cocoa_GetEventTimestamp` stamps keys
(also the key IME holds), mouse buttons, motion and the wheel, touch,
pinches and pen events. The header corrects keys, modifier keys and
mouse buttons: the presses and releases a response collector reads.

**The monitor.** The first METAL open in a process adds a local NSEvent
monitor (`+[NSEvent addLocalMonitorForEventsMatchingMask:handler:]`) for
key down and up, flags changed and the mouse buttons; the last close
removes it. The handler is a global Block built by hand in C, as the
presented handler is (`isa` `_NSConcreteGlobalBlock`, flags IS_GLOBAL and
HAS_SIGNATURE, signature `@16@?0@8` for `NSEvent* (^)(NSEvent*)`), in
static storage, so it lives as long as the process. It returns the event,
so SDL still gets it. It writes the event's class and
`trunc(NSEvent.timestamp x 1e9)` into a ring of 64 entries of 16 bytes:
no allocation per event. It runs on the main thread inside SDL's pump.
`yscr_event_input()` may run on another thread, so it copies the ring and
keeps an entry only when the entry's sequence number was the same before
and after the copy.

**The pairing key: SDL's own arithmetic.** SDL's stamp minus
`trunc(NSEvent.timestamp x 1e9)` is SDL's offset, the same for every key
and button until SDL lowers it. So the right entry gives that offset to
the nanosecond, and an entry SDL did not deliver gives a larger one (it
is older). A field of the event would not do: a key's scan code comes
from SDL's private key-code table, and a button misses SDL's remapping (with
SDL's hint, a control-click is the right button). The rule
(`yscr__nsm_pick`):

- An entry pairs only within its class: key down, key up, button down,
  button up, and each of the 8 modifier keys apart.
- Within a class an SDL event takes the oldest entry not taken whose
  NSEvent came at most 50 us after SDL's stamp (on the ysp_rt clock) and
  at most 1 s before it.
- Once an offset is known, the entry's offset must be no larger than the
  last match's plus 1 us: SDL's offset never grows. An older entry that
  fails is an event SDL did not deliver (a click on the title bar, a key
  IME took, an event posted to the process that SDL drops) and is passed
  over.
- A modifier key has no offset (SDL stamps it at the read): it takes the
  oldest entry of its own key within the window.
- An SDL event with no entry keeps SDL's stamp, and the adapter gives it
  tier 3: SDL's own key-ups at a focus loss, a release outside the window.

Key repeats have NSEvents of their own and pair as key downs. A second
METAL screen shares the monitor; the ring is per process, as SDL's queue
is. The describe line has `os_stamps=found/tried(passed n, bias us)`, the
bias being SDL's lateness at the last match. `caps.os_input_stamps` says
whether the monitor was made; pass it to `yin_sdl_ctx.os_stamps` for the
source entry (ysp/input.h).

**Measured** through the rig's path, `tests/adapt/screen_metal_test.c`'s
`input` case with `YSCR_TEST_INPUT_N=200`:

Conditions: 2026-11-05 11:58, Apple M2 Mac mini, macOS 27.0.1, the M27Q
on HDMI at "60 Hz", AC, the session unlocked, no Screen Sharing, nothing
else running; Accessibility granted to the terminal's app. An 800 x 600
METAL window ran a frame loop that read its events once a frame with
`yscr_poll()` and `yscr_event_input()`, the path a rig uses. A thread
posted F19, the left button at the window's center, and (to the process
only) the left shift key, 40 to 50 ms apart at a random phase to the
frames, 200 of each per pass. "post" is the mach time just before the
post call. The test's own local NSEvent monitor gave the reference
NSEvent.timestamp. Times in us.

| Pass, kind | n | SDL's stamp kept | \|stamp - NSEvent\| max | stamp - post: min / p50 / p99 / max | SDL's stamp - post: min / p50 / p99 / max |
|---|---|---|---|---|---|
| `CGEventPostToPid`, key down | 200 | 0 | 0 | 68.8 / 113.7 / 3781 / 44567 | 585.5 / 782.4 / 6598 / 52827 |
| `CGEventPostToPid`, key up | 200 | 0 | 0 | 49.3 / 115.3 / 3139 / 15397 | 566.0 / 772.1 / 4311 / 23657 |
| `CGEventPostToPid`, left shift down | 200 | 0 | 0 | 68.1 / 113.6 / 2578 / 2803 | 546.0 / 8411 / 16940 / 17150 |
| `CGEventPostToPid`, left shift up | 200 | 0 | 0 | 50.7 / 112.3 / 2788 / 3211 | 499.5 / 8996 / 16837 / 17049 |
| `CGEventPostToPid`, left button down and up | 200 each | SDL delivered none | | | |
| `CGEventPost(kCGHIDEventTap)`, key down | 200 | 0 | 0 | 75.8 / 135.7 / 3724 / 3743 | 592.4 / 652.4 / 4240 / 4259 |
| `CGEventPost(kCGHIDEventTap)`, key up | 200 | 0 | 0 | 73.2 / 125.8 / 2933 / 3531 | 589.9 / 642.4 / 3450 / 4048 |
| `CGEventPost(kCGHIDEventTap)`, left button down | 200 | 0 | 0 | 74.4 / 136.0 / 2917 / 3582 | 591.0 / 652.6 / 3433 / 4099 |
| `CGEventPost(kCGHIDEventTap)`, left button up | 200 | 0 | 0 | 64.2 / 122.5 / 3194 / 3725 | 580.9 / 639.1 / 3711 / 4242 |

Every pair was exact (1600 of 1600). The details are in
[input.md](input.md#macos-nsevent-stamps-v050).

**Not verified:** real keys and mice (scan, debounce, USB poll, and a
real event's path to the window server); IME composition; a second
window or screen open at the same time; events while another library's
NSEvent monitor eats events; touch, pinch, pen, motion and wheel times
(SDL's stamps, unchanged).

`yscr_poll()` gives a key, a modifier key or a mouse button the same
NSEvent time as `yscr_event_input()`. The pairing takes its entry, so
the pair is made once: the last 16 events are kept with their result
(keyed by SDL's stamp, type and key or button), and
`yscr_event_input()` on the same event finds it there. In the input
case, 160 of 160 events had `yscr_poll()`'s time equal to the event's.

### Variable refresh refused

A ProMotion MacBook, or an external display in an Adaptive-Sync mode,
varies the time between frames on its own. The core's grid assumes a
fixed period, so every planned onset, every snap and every record would
be wrong, and no flag would say so; Psychtoolbox's users on 120 Hz
ProMotion MacBooks missed 341 to 401 of 600 deadlines
(psychtoolbox.discourse.group, thread 5767).

The header refuses variable refresh (VARIABLE REFRESH):
`desc.vrr` fails the open until the panel has passed the photodiode
interval sweep and the luminance-versus-interval sweep. A display that is
in a variable mode is that same variable refresh, chosen by the system
instead of the caller, so METAL refuses it the same way. The other
options were weighed against the header's rules:

- Open with every record flagged and tier 3: the header does that only for
  what it finds while running (the sync guard, off-grid times), never for a
  condition it knows at open; and a run whose every onset is wrong in a
  known way is not a run to make.
- Report `caps.vrr_capable` and open: the field says what a panel could
  do; it does not make the fixed grid right.

So `open()` reads the window's `NSScreen.minimumRefreshInterval` and
`maximumRefreshInterval`, and when they are more than 0.1% apart it fails
with:

```
ysp_screen: METAL: the display is in a variable refresh mode (8.333 to 33.333 ms a frame), refused as desc.vrr is. Set a fixed rate: System Settings > Displays > Refresh Rate, not ProMotion; on an external display, its variable refresh off
```

The intervals are in the describe line as `refresh_interval=min..maxns`;
the M27Q at its "60 Hz" reads `refresh_interval=16680416..16680416ns`
(measured, 2026-11-05). The display link's nominal period is no help: it
is a single number. A mode change or a move to another screen while the
screen is open is not watched (the backend tracks neither).

**Not tested on a variable display.** No ProMotion or variable-mode display
was attached. `tests/adapt/screen_metal_test.c` injects the intervals
through a test seam (`YSCR__MTL_SCREEN_INTERVALS`): 8.333 to 33.333 ms is
refused with the message above, 8.333 and 8.333 ms (ProMotion set to a
fixed 120 Hz) opens, and the real screen's intervals are equal. The
message fits the screen's error buffer (255 characters) at the widest
numbers. Whether a ProMotion panel at a fixed rate in System Settings
reports equal intervals is how Apple documents the properties, not
something measured here.

### Permissions

Conditions of every run below: Apple M2 Mac mini, macOS 27.0.1, SDL
3.4.0, ANGLE from Electron 43.8.3, the Dell M27Q on HDMI in its 1920 x
1080 mode at "60 Hz", AC, 2026-11-05. The load average before each run
was 0.7 to 1.4. The session
was locked for the first runs and unlocked for the rest; each table says
which.

Read with a probe, not in the tree (`CGPreflight*`,
`IOHIDCheckAccess`), with Accessibility and Input Monitoring granted to
VS Code, which runs the shell:

| Call | Result | What it needs |
|---|---|---|
| `CGEventTapCreate`, listen-only, `kCGAnnotatedSessionEventTap` | made | Input Monitoring (`CGPreflightListenEventAccess` 1) |
| `IOHIDManagerOpen`, mice | `kIOReturnSuccess`, the Dell MS116 listed | Input Monitoring (`IOHIDCheckAccess` granted) |
| `CGGetDisplayTransferByTable`, `CGSetDisplayTransferByTable` | read and set | none |
| a screen capture (`CGPreflightScreenCaptureAccess`) | 0 | Screen Recording, not granted |

Both permissions were granted here, so which one Apple checks for the tap
was not separated: Apple documents listen-only taps under
`CGPreflightListenEventAccess` (Input Monitoring). `open()` names Input
Monitoring when the tap or the HID manager is refused. No run was made
without the permission.

### The panic on macOS

The frame loop owns the main thread on macOS, so a hung loop stops the
process's events. The watchdog reads keys with a listen-only event tap
on its own thread; the other candidates are rows in "Decisions", "macOS".

The tap sees each key after the window server chose its target, and
`kCGEventTargetUnixProcessID` says which process gets it. That is the
counterpart of Windows' foreground check: a key that another program in
front takes does not count. Measured: posted presses reached the tap
with the hung child's pid, after 1.5 s and after 7 s of a hang (the
beach ball). macOS has no "Ghost" window: the hung app keeps its keys.

"Release the display" on macOS. The main thread owns every window, so no
other thread can order a window out or leave fullscreen safely. Windows'
rule is kept with the main run loop in the window thread's place: an
observer on the main run loop (entry, before waiting, exit) stamps a
heartbeat, and the release is a function on the main queue
(`dispatch_async_f`), which the main thread runs only while it pumps.
While the heartbeat is newer than 1 s the watchdog asks for a release
(each METAL window leaves fullscreen and is minimized; the cursor
shows), else the process ends. A host that waits on the main thread
(`input()`, MATLAB's `pause`) does not pump, so on macOS a panic there
ends the process; on Windows the window thread keeps answering. The
gamma tables and the display mode need no release: the window server
puts back the tables and takes down the windows of a process that ends.

`_exit(99)`, not `exit()`: atexit handlers can wait on locks the hung
thread holds. `panic_fn` runs on its own thread for at most 1 s first.

`tests/adapt/screen_metal_test.c` runs a child that opens a screen with
`desc.panic` (a window through the test seam `YSCR__PANIC_WINDOWED`, or
a fullscreen space), runs 60 frames, then sleeps on its main thread. The
parent waits on the child's exit with `kqueue` (`NOTE_EXIT`). "post":
Shift+Esc posted with `CGEventPost(kCGHIDEventTap)`, 3 presses 300 ms
apart. "seam": the same presses given to the tap's function
(`yscr__wd_feed`). Unlocked; ms from press 3 to the child's exit:

| Case | Runs | Exit code | Press 3 to exit, ms |
|---|---|---|---|
| post, window, hang 1.5 s | 6 | 99, panic_fn ran | 17.0 to 25.5 |
| post, fullscreen space, hang 1.5 s | 6 | 99, panic_fn ran | 24.1 to 29.6 |
| post, window, hang 7 s | 3 | 99 | 23.4 to 25.1 |
| post, fullscreen space, hang 7 s | 3 | 99 | 26.8 to 29.6 |
| seam, window (locked and unlocked) | 3 | 99 | 17.8 to 23.9 |
| seam, fullscreen space (locked and unlocked) | 7 | 99 | 23.4 to 30.6 |
| seam, presses for another pid | 2 | 3 (lived) | no panic |

Windows' table for comparison: 28 to 85 ms in a window, and 1.16 s for a
switched mode to come back.

Release, the child pumping SDL (`SDL_PumpEvents()` every 10 ms) without
`begin()` and `panic_grace_ns` 1 s: the release ran 1.7 to 10.6 ms after
the panic began (the 9 runs that printed it, window and space, locked and unlocked), the
child's next `begin()` returned `YSCR_QUIT` with 0x21 and the one after
with 0x20, and it exited 0 after close. In one locked run the fullscreen
window was not minimized at the first ask (a minimize during the space's
exit); `begin()` on a released METAL screen asks again.

Not measured: keys pressed by hand (posted keys only), the injected flag
on a hardware key (`kCGEventSourceUnixProcessID` 0 is assumed), a
switched display mode (METAL opens in the desktop's mode unless
`desc.mode` names one).

### Raw mice on macOS

The header uses `IOHIDManager`. IOKit parses each report, so the header
parses no device bytes (no fuzz target): it groups the values that share
a device and `IOHIDValueGetTimeStamp` into one report, and closes the
last one when its run loop goes idle (an observer, before waiting). The
stamp is the time the HID driver took the report, in mach time, which is
the ysp_rt clock (ysp/rt.h). The device id is the low 32 bits
of the IORegistry entry id; a `YSCR_EV_DEVICE` record per mouse (present
at open, added and removed at the next `begin()`), so the reports carry
no `YIN_UNLISTED`. Measured (locked and unlocked): `open()` with
`desc.raw_mice` made one `YSCR_EV_RAW_MICE` ON record and a
`YSCR_EV_DEVICE` record for "Dell MS116 USB Optical Mouse" (the name cut
at 23 bytes).

Measured with a hand run (`YSCR_TEST_MOUSE_S=5 test_screen_metal
rawmice`, 2026-11-05, a person moving the Dell MS116 behind a USB hub,
unlocked, a quiet machine):

| Quantity | min | p50 | p99 | max |
|---|---|---|---|---|
| Report interval, ms (626 reports) | 7.926 | 8.000 | 8.055 | 8.074 |
| Callback minus the value's stamp, us (1159 values kept) | 55.3 | 122.3 | 266.2 | 485.7 |

The mouse reports at 125 Hz. The reader's callback comes 55 us after
the HID driver's stamp at the least, 122 us at the median, 266 us at p99
and 486 us at most. Of 1878 values, 1159 were kept, 719 were empty (a
relative 0) and none stale; no report was unlisted and no event was
earlier than the one before from its device. The USB poll comes before
the stamp and is in none of these numbers.

**Stale and empty values.** IOKit keeps each input element's last value
with the stamp of the report that set it (`IOHIDDeviceGetValue` on the
MS116 at rest: X and Y 95 s old, button 1 130 s, the wheel 155 s,
buttons 2 and 3 hours), and the old values come with real reports: with
no hand on the mouse a probe got no value at all in 2 s after
`IOHIDManagerOpen`. IOKit also calls back with a relative element's 0
after a report that moved it, with the element's previous stamp: the
wheel's 0 with every report of a move, dated the wheel's last real
change (12.6 to 30.1 s back), and X's or Y's 0 dated the report before
(8 to 192 ms back). Grouped by their stamps, such values make reports of
the past. So the reader drops two kinds of value:

- **Empty values.** A relative element at 0 (X, Y, the wheel, AC Pan) is
  dropped before any other rule and counted as empty: it adds nothing to
  a report. An absolute axis at 0 is a position and is kept.
- **Stale values.** A value dated before the reader's start (taken just
  before `IOHIDManagerOpen`) or before the newest stamp the reader took
  from its device is dropped and counted (the values of one report share
  a stamp, and a device's reports come in order). With the empty rule
  first, this catches a cached button value.

The stamp rule alone is not enough: a 0 whose stamp was the newest taken
(the last report before a pause) was kept and arrived up to a pause
later. It opened a report of its own with no event in it and closed the
report it arrived in early (numbers in "Decisions").

The describe line says `raw_mice=reports(inactive n, stale n, empty n)`.
The other option was `IOHIDDeviceRegisterInputReportWithTimeStampCallback`,
which gives each report once with its time. It was not taken: the header
would then parse the report bytes against the device's report descriptor
itself, a parser of untrusted input that needs a fuzz target, where
IOKit parses them here. The rules are three compares a value.

In the hand run above, no event of a device was earlier than the one
before, and every kept value came within 8 ms (one report) of its stamp.
Its describe line said `raw_mice=946(inactive 0, stale 2, empty 1082)`;
the 2 stale are values the test injects. To run it again:

```
YSCR_ANGLE_DIR=/Users/brainworks/ysp-deps/angle-electron-43.8.3 YSCR_TEST_MOUSE_S=5 ./build/macos/test_screen_metal rawmice
```

### The gamma table

A probe (not in the tree), the M27Q, 1024 entries a channel (its capacity):

| Call | Locked: min / p50 / p99 / max, us | Unlocked |
|---|---|---|
| `CGGetDisplayTransferByTable`, 1024 (200) | 36.4 / 137.9 / 250.6 / 866.1 | 30.8 / 125.8 / 221.3 / 222.0 |
| the same, 256 (200) | 36.2 / 38.5 / 59.1 / 1593.2 | 31.7 / 43.2 / 64.4 / 64.9 |
| `CGSetDisplayTransferByTable`, the same table (50) | 37.5 / 41.1 / 47.7 / 3276.4 | 42.3 / 49.0 / 60.2 / 3048.8 |
| set and read back (50) | 71.7 / 77.3 / 104.7 / 284.1 | 86.5 / 92.2 / 100.6 / 103.7 |
| `CGDisplayRestoreColorSyncSettings` (20) | 23.1 / 24.9 / 26.2 / 37.4 | 27.6 / 29.3 / 30.3 / 46.6 |

The first read of a process took 221 to 243 us. A read at open is cheap
next to Windows' 0.8 ms, but the table is still read at open only.

A child that set a table one entry off the identity and ended with
`_exit` or with SIGKILL: the parent read the identity again as soon as
`waitpid` returned (2 of 2). So a crash does not leave the table set on
macOS, unlike Windows' ramp.

`tests/adapt/screen_metal_test.c gamma` runs the set path on hardware:
a table one entry off (0.5 to 0.52 at entry 512 of 1024) before a
fullscreen open gives `os_gamma=set`, the identity read back while open,
and the table of before after close; a refused set (test seam
`YSCR__MAC_GAMMA_SET`) gives `refused` and `CODE_RISK_GAMMA`;
`keep_os_gamma` gives `not-identity(kept)`. Passed locked and unlocked.

Whether macOS applies the table on HDMI to the light was not measured. A
read-back says the window server kept the table, not that the panel
shows it. A capture needs Screen Recording, and a capture is before the
table in any case; the proof is a photodiode on a gray step.

### The code risk state

What the layer used: SDL 3.4.0's `CAMetalLayer` read
`colorspace` = sRGB (`kCGColorSpaceSRGB`) at open, on a display whose
profile is "M27Q colorspace". With that tag, ColorSync converts every
frame from sRGB to the display's profile. A bare
`[CAMetalLayer layer]` reads nil, so the tag comes from SDL's view or
AppKit, not from the class. `CAMetalLayer.h` says: "If nil, no
colormatching occurs. If non-nil, the rendered content will be
colormatched to the colorspace of the context containing this layer
(typically the display's colorspace)." The header sets it to nil at open
and reads it back for the risk (`layer_cs=untagged`). The display's own
colorspace would also mean no conversion, but it changes with the
profile the user picks; nil does not. Not verified with light or a
capture (no Screen Recording permission).

EDR. `NSScreen.maximumExtendedDynamicRangeColorComponentValue` (current) and
`maximumPotentialExtendedDynamicRangeColorComponentValue` (the display
can) read 1.00 and 1.00 on the M27Q; the layer's
`wantsExtendedDynamicRangeContent` is NO. Either value above 1 sets
`CODE_RISK_ADVANCED_COLOR`: an HDR mode or an XDR panel maps SDR values
into its range. No such display was attached; the test seam
`YSCR__MAC_COLOR` gives 16.0 and checks the flag.

Scaled. The current `CGDisplayMode` is 1920 x 1080 pixels; the modes
with the native flag (`kDisplayModeNativeFlag`, 0x02000000) are 2560 x
1440 (1x and HiDPI "looks like 1280 x 720", at 60, 120 and 144 Hz). So a
fullscreen screen on this display is `CODE_RISK_SCALED`: the panel
scales 1920 x 1080 up. The window's pixels are compared with the mode's
too: the compositor scales a window whose pixels differ. A window is not
checked, as on Windows. `STATE_UNKNOWN` is set only when the screen, the
layer, the mode or a native mode could not be read; on the M27Q every
check ran (window and fullscreen).

What the self test sees: the drawable as the header's blits wrote it,
read back on the GPU, so the pixel format (BGRA8, BGR10A2) and the
blits. It does not see what comes after the drawable: ColorSync, the
gamma table, scaling, EDR mapping, Night Shift and True Tone (no public
call reads them; `nightshift=unknown`), accessibility filters, and the
panel.

## Linux X11: GLX_OML

The design comes from the X11 probe ([screen_x11_probe.md](screen_x11_probe.md),
section 5.6). This section records what the backend itself does and
what was measured with it. The window thread is off on X11.

The machine: an i5-14500 with Debian 12, kernel 6.11.5-liquorix, Xorg 21.1 with the
amdgpu DDX, Mesa 22.3.6 (radeonsi) on an AMD RX 6600, one 1920 x 1080
output at 60.000000 Hz (dot clock), Xfwm4 with its compositor off,
SDL 3.4.18, gcc 12.2. The frame thread ran at normal priority
(`yrt_thread_elevate()` was not granted). No photodiode was attached.

### SDL makes the window, the header makes the context

As on Windows, SDL3 owns the window, and the header owns the swap path.
SDL's own GL context would work, but the header needs GL ES 3.0, a
GLXWindow and the OML entry points on a display connection that SDL's
event pump does not read. So the header opens a second Xlib connection
to the same display, makes the context there on a GLXWindow over SDL's
window, and opens a third connection, through xcb, that selects the
window's PresentCompleteNotify events. The X server sends a copy of each
event to every client that selects it, so Mesa's own queue is not
touched. The probe had verified this with its own window; the backend
does it on SDL's.

The window is SDL's fullscreen window, which the window manager makes
fullscreen (`_NET_WM_STATE_FULLSCREEN`). The probe measured only an
override-redirect window. With Xfwm4, every frame of the SDL window was
a Present flip.

### SDL before 3.4.18 ends the process on an X error

With SDL 3.4.0, CI's version, 7 of 14 short GLX runs ended at open with
an X error: `BadWindow` on `X_TranslateCoords`, for a window of another
client. A bare SDL program with no ysp code, a fullscreen window open for
0.6 s, ended the same way in 2 of 10 runs. SDL's ConfigureNotify handler
asks the server for the window's parent (`XQueryTree`) and then
translates coordinates against it (`XTranslateCoordinates`), with no X
error handler. When the window manager destroys its frame window between
the two calls, Xlib's default handler ends the process. SDL 3.4.18 puts
a handler around the calls (3.4.16 does not): 0 of 20 bare runs and 0 of
20 GLX runs failed. The describe line warns when SDL is older than
3.4.18. CI pins 3.4.18.

### Mesa sets _VARIABLE_REFRESH at the first swap

The probe found `_VARIABLE_REFRESH = 1` on each fullscreen window. Mesa
sets it when its driconf option `adaptive_sync` is on, which is the
default. Mesa sets it at the first swap, not at drawable creation: set
to 0 after the context was made current, it read 1 at the end of the
run. So the backend sets it to 0 after open's test swap; it read 0 at
the end of every run. On this monitor (`vrr_capable` 0) the property changes
nothing; on a variable-refresh monitor with the DDX's `VariableRefresh`
option on, it would let the refresh vary.

### X11 key times

SDL 3 stamps an X11 key event when it reads the event from the X
socket, inside `SDL_PumpEvents()`. A frame loop pumps once per frame,
in `yscr_begin()`, so a key's stamp is the next pump, not the key.
`examples/screen/input.c` on Linux injects keycode 192 through XTEST
(the X server's test extension, the analog of SendInput) at a random
point in each frame, in a 400 x 300 window with the focus, and compares
the stamp with the injection time:

| Stamp | Keys | Stamp minus injection, ms: min / mean / max |
|---|---|---|
| SDL's (`SDL_GetTicksNS()` at the pump) | 199 | 8.59 / 12.67 / 16.63 |
| The X event's server time, as ms of CLOCK_MONOTONIC | 199 | -1.97 / -1.40 / -0.97 |
| `yscr_poll()` (the server time) | 200 | -1.96 / -1.47 / -0.99 |

The server time sits 1 to 2 ms before the injection, always: Xorg's
millisecond clock lags by up to a tick (HZ=1000 here) and the
milliseconds truncate. If the server counted another clock, the second
row would be off by years. So the header takes SDL's X11 event hook,
queues each KeyPress and KeyRelease with its server time, and
`yscr_poll()` writes that time into the SDL key event it returns. A held
key's release and press, which SDL folds into one repeat, are skipped in
the queue. A time more than 1 s from now is not used.

XTEST keys do not come from a device, so they keep the server's time.
Keys from a keyboard get the kernel's time when the user can read the
keyboard's evdev node (next section).

### Kernel key times

The server's time is not the kernel's. `tests/probe/input_evdev/keys_probe.c`
makes a keyboard through uinput, sends 300 presses of F24 at random gaps
of 20 to 50 ms, and records for each press: the time before and after
the `write()` to uinput, the kernel's evdev time (asked for on
CLOCK_MONOTONIC), when a reader thread's `read()` returned it, and the
X server's time of the XInput 2 raw event. Same machine, idle, then with
20 spinning threads (one for each hardware thread) at normal priority:

| Interval, ms: min / mean / p99 / max | Idle | 20 spinning threads |
|---|---|---|
| Kernel's time minus the start of `write()` | 0.001 / 0.009 / 0.023 / 0.029 | 0.000 / 0.002 / 0.006 / 0.007 |
| evdev `read()` returned, minus the kernel's time | 0.006 / 0.021 / 0.038 / 0.042 | 0.005 / 0.021 / 0.039 / 0.058 |
| X server's time minus the kernel's time | -1.979 / -1.453 / -0.980 / -0.973 | -1.989 / -1.491 / -1.005 / -1.000 |
| Xlib returned the event, minus the kernel's time | 0.025 / 0.080 / 0.137 / 0.320 | 0.017 / 0.034 / 0.071 / 2.080 |

Xorg read each key within 0.3 ms (2.1 ms once under load), but it
stamps the key with its own millisecond clock, not with the kernel's time:
0.97 to 1.99 ms before the kernel's time, so that clock runs about 1 ms
behind CLOCK_MONOTONIC before the ms truncates (a coarse clock one tick
behind would do that, and this kernel's tick is 1 ms; Xorg's source was
not checked). A keyboard's key gets the same 1 to 2 ms early stamp as an
XTEST key, and the kernel's microsecond time is lost. With the reader on SCHED_FIFO 1 under the same
load the X column was -1.990 / -1.460 / -0.637 / -0.334.

So the X11 key hook reads the keyboards' evdev nodes itself.
Every reader of a node gets every event with the kernel's time, buffered
until it reads, and the kernel queues an event for all readers before
Xorg can read it. So when SDL's X11 hook sees a KeyPress or KeyRelease,
the header reads its nodes (non-blocking; nothing to wait for) and takes
the newest kernel event of that key (keycode minus 8) and direction from
3 ms after the server's stamp to 100 ms before it. Older events of the
key are keys another window had and are dropped. No thread: the kernel's
time does not change with when the header reads it. With no match (an
XTEST key, a node the user cannot read, the server more than 100 ms
late) the key keeps the server's time.

The nodes are opened at the first GLX_OML open: every readable
`/dev/input/event*` with keys below `BTN_MISC` (mice have buttons only),
up to 16, read-only and not grabbed, so the desktop and other programs
keep their keys. inotify on `/dev/input` (IN_CREATE, and IN_ATTRIB
because udev sets the ACL after it makes the node) opens keyboards
plugged in later, checked on every X event: Xorg adds a new keyboard
about a second after its node appears, and SDL then gets the hierarchy
events. The describe line counts what came from where:
`key_time=kernel:n,x-server:n,unmatched:n,off-clock:n evdev_keyboards=n`.

Access. By default only root and the `input` group read evdev nodes.
Membership in `input` gives every program of that user every key, at all
times, from any session. The rule in `tools/linux/70-ysp-input.rules`
adds the `uaccess` tag to keyboards instead, so systemd-logind gives the
user at the seat (the one logged in at the rig's screen, not over SSH) an
ACL on keyboard nodes only, removed at logout:

```sh
sudo cp tools/linux/70-ysp-input.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger
getfacl /dev/input/by-id/*-event-kbd   # user:<you>:rw- on each keyboard
```

Without it, nothing fails: keys keep the server's time, and the describe
line says `evdev_keyboards=0`. The rule's second line lets the same user
make uinput devices, which only `test_screen_glx` needs (with
`sudo modprobe uinput`).

`test_screen_glx` part 11: two uinput keyboards, one made before open and
one while the screen is open, send keycode 192 (KEY_F14) 10 times each.
Each press came back from `yscr_poll()` with a time inside the `write()`
to uinput, which the server's time never is: 10 of 10 and 10 of 10, in 9
runs. udev finished a new node about 4 ms after the kernel made it
(`udevadm monitor`), and the hook reads inotify only on X events, which
for a new keyboard come about a second later. So IN_ATTRIB matters only
when some other X event falls in those 4 ms.

A keyboard pressed by hand: a Dell wireless keyboard on its USB receiver
(`usbhid`, full speed), 300 presses, `keys_probe --keyboard
/dev/input/by-id/usb-Dell_Computer_Corp_Dell_Universal_Receiver-event-kbd
--hand --n 300`, same machine, idle:

| Interval, ms: min / mean / p50 / p99 / max | Dell receiver, by hand |
|---|---|
| evdev `read()` returned, minus the kernel's time | 0.007 / 0.023 / 0.022 / 0.042 / 0.046 |
| X server's time minus the kernel's time | -1.976 / -1.537 / -1.931 / -0.963 / -0.956 |
| Xlib returned the event, minus the kernel's time | 0.039 / 0.108 / 0.103 / 0.205 / 0.222 |

The same 1 to 2 ms early stamp as the uinput keyboard, so the kernel's
time corrects a real keyboard's keys too. The median sits near the -2 ms
end, unlike the uinput run's: most likely the receiver's 1 ms polling held
a phase against the kernel's tick (not checked).

Not measured: the delay from the key to the kernel's time, which is when
the USB host controller's interrupt delivered the report: the keyboard's
scan and debounce, the receiver's radio link and its polling interval. No
host stamp sees it; a photodiode, a microphone on the key or a solenoid
does.

### Key tiers by stamp

On Linux X11 a key's tier follows its stamp, not `caps.raw_keyboard`,
which is false on Linux (`ysp/input.h` gives tier 3 to each key without
`ctx.raw_keyboard`, so a key with the kernel's evdev time got tier 3 too;
[examples_findings.md](examples_findings.md) B7). A key's time on
GLX_OML comes from one of three sources
([Kernel key times](#kernel-key-times)):

| Stamp | When | Tier on the event | Source entry (`ysp/input.h`) |
|---|---|---|---|
| The kernel's evdev time (us) | The hook reads the keyboard's node | 0: the entry's | UNKNOWN, host part, 101 to 18183 ns after the start of the `write()` to uinput |
| The X server's time (ms) | No readable node, XTEST, a key the kernel ring does not hold | 3 | 3, host part, -1.99 to -0.96 ms from the kernel's time |
| SDL's pump time | Another X11 hook replaced the header's, or the server's time was off clock | 3 | as the X server's |

The rule follows macOS's NSEvent stamps.
`caps.os_input_stamps` is true while the hook reads at least one
keyboard's node. `yscr_event_input()` then sets `yin_sdl_ctx.os_stamps`
and puts the kernel's time of the key in `ctx.t_os` when `yscr_poll()`
gave it one. A key without it is the fallback: tier 3 on the event. The
pairing is a memo of the last 16 keys that `yscr_poll()` gave the
kernel's time, keyed by the stamp it wrote, the key and the direction, as
macOS's. `yscr_poll()` gives such a key the kernel's time exactly; a
round trip through SDL's ticks would round it to 1 us.

Why UNKNOWN and not a better tier. The tiers of `ysp/input.h` SOURCES
cover the chain from the finger to the stamp. Tier 1 needs a device
clock fit to `ysp_rt` and checked by a loopback; a keyboard has none.
Tier 2 needs a measurement of that chain under stated conditions: a key
pressed by an actuator and seen by a photodiode or a line-in, on this
platform. That run was not made. The kernel's time covers the host part
only: the keyboard's scan, its debounce and the USB poll (1 to 8 ms on
common keyboards) come before it. It is not tier 3: it is neither a
tick-quantized time nor a poll. The same rule gives Windows' raw keyboard
path and macOS's NSEvent stamps UNKNOWN with host-part bounds.

The bounds. `test_screen_glx` part 11, 5 runs of 20 uinput keys (the
Linux desktop, under a lock on the display, other builds running): the
kernel's time minus the start of the `write()`, 101 ns to 18183 ns (per
run: 101 to 13351, 2599 to 18183, 1233 to 15895, 867 to 14174, 3849 to
16789). Each key was inside its `write()` (to the kernel's 1 us
truncation). The X server's bounds are those of "Kernel key times": its time is
0.97 to 1.99 ms before the kernel's with uinput, 0.96 to 1.98 ms with a
wireless keyboard pressed by hand (300 keys).

### X11 mouse button stamps

Mouse buttons keep SDL's stamps on X11. SDL 3.4.18's X11 backend stamps buttons, motion, touch and
pens with `SDL_GetTicksNS()` when its pump reads the X event
(`X11_GetEventTimestamp()` in `src/video/x11/SDL_x11events.c`, which has
a FIXME to use the X time; pens pass 0, which SDL also turns into its
current tick). `test_screen_glx` part 4 clicks the left button 20
times through XTEST at the window's center, at phases 0 to 15 ms after
the frame's poll, in the fullscreen window (one poll per 60 Hz frame):

| Run | Received | Stamp minus injection, ms: min / mean / max |
|---|---|---|
| 1 | 20 of 20 | 1.546 / 9.236 / 16.606 |
| 2 | 20 of 20 | 1.498 / 9.238 / 16.635 |
| 3 | 20 of 20 | 1.556 / 9.263 / 16.607 |
| 4 | 20 of 20 | 1.512 / 9.230 / 16.593 |
| 5 | 20 of 20 | 1.532 / 9.230 / 16.646 |

No stamp came before its injection, and every XTEST button came with
`which` 0, the core pointer's, so `ysp/input.h` gives it tier 3 on the
event. `ysp/input.h`'s Linux entry for SDL mice is tier 3 with
these bounds (1.498 to 16.646 ms, host part). The upper bound is about a
frame: it moved by 11 us in the fifth run, and a loop that polls less
often than once a 60 Hz frame stamps later.

Read in SDL's source, not measured, and not used by the header: SDL
3.4.18 passes the X server's millisecond time as a nanosecond stamp for
two kinds of X11 event, the wheel from XInput 2 scroll valuators and
relative-mode motion (`SDL_SendMouseWheel(xev->time, ...)`,
`SDL_SendMouseMotion(rawev->time, ...)` in `SDL_x11xinput2.c`). Such an
event's `yscr_poll()` time is far from its real time. `ysp/input.h` does
not convert wheel events, and the header does not use SDL's relative
mode.

In part 12, the uinput mouse's 20 clicks gave 20 raw reports through
the bridge, but SDL's own stream had 21 motion events, 1 button press
(with `which` 0) and no release. The cause is Xorg's libinput driver,
which debounces fast clicks ([Fast clicks on Linux X11](#fast-clicks-on-linux-x11)).
In the same part the describe line counted `raw_mice=40(nodes 3,
unfocused 10, syn_dropped 0)`: the 40 reports of 20 clicks and the 10 of
the 5 clicks without the focus. A SYN_DROPPED was not made: that count
is not tested.

### Fast clicks on Linux X11

[examples_findings.md](examples_findings.md) B8: 20 clicks from a
uinput mouse gave SDL's event stream 1 press and no release; XTEST clicks
gave 20 of 20. The cause is not SDL or this header: Xorg's libinput
driver debounces the buttons before an X client sees them.

`tests/probe/input_evdev/click_debounce.c` clicks a uinput mouse 20 times
and counts each click at the kernel (an evdev reader), at libinput (its
own context on the node, libinput 1.22.1, as Xorg's
`xserver-xorg-input-libinput` 1.2.1 uses), at the X server (XI2 raw
button events, through SDL's X11 hook) and in SDL's stream. The Linux
desktop, a fullscreen GLX_OML window, press and release written
together unless held:

| Release to next press | Hold | Kernel | libinput | X raw | SDL |
|---|---|---|---|---|---|
| 5 ms | 0 | 20 / 20 | 1 / 1 | 1 / 1 | 1 / 1 |
| 16 ms | 0 | 20 / 20 | 1 / 1 | 1 / 1 | 1 / 1 |
| 24 ms | 0 | 20 / 20 | 1 / 1 | 1 / 1 | 1 / 1 |
| 26 ms | 0 | 20 / 20 | 20 / 20 | 20 / 20 | 20 / 20 |
| 30 ms | 0 | 20 / 20 | 20 / 20 | 20 / 20 | 20 / 20 |
| 40 ms | 0 | 20 / 20 | 20 / 20 | 20 / 20 | 20 / 20 |
| 16 ms | 50 ms | 20 / 20 | 20 / 20 | 20 / 20 | 20 / 20 |
| 40 ms | 5 ms | 20 / 20 | 20 / 20 | 20 / 20 | 20 / 20 |
| 30 ms | 50 ms | 20 / 20 | 20 / 20 | 20 / 20 | 20 / 20 |

(press / release counts of the left button.) libinput loses the clicks
by itself, without X. Its `src/evdev-debounce.c` (1.22.1) says why: two
more changes of a button within 25 ms of a change are contact bounce
(its cases 5 to 8). It drops them and starts its 25 ms timer again at
each, so a series of such clicks gives one press and one release. A press
or a release alone within 25 ms is delayed, not dropped (its cases 3
and 4). Part 12 clicked once a frame with press and release together:
every click was a bounce.

Workarounds:

- Read the clicks with `desc.raw_mice` (evdev, before libinput): part 12
  got 20 of 20 from the same clicks.
- In a script, hold a click at least 25 ms or leave at least 26 ms from
  a release to the next press.
- libinput's quirk `ModelBouncingKeys=1` turns its debouncing off for a
  device (`src/evdev-debounce.c`, `fallback_init_debounce`), in a file
  such as `/etc/libinput/local-overrides.quirks`. Not tried here: it
  needs root.

A person rarely clicks this fast; a script, a button box read as a mouse,
or a worn switch that bounces can. Not measured: a real mouse.

### GPU-late frames and the depth

`examples/gfx/stress.c --kind noise` on this machine: full-screen layers
of gradient noise, 120 frames a level, doubled from 16, then bisected.

A depth that rises after three misses in a row and falls only on slack
evidence does not come down. Run on this backend before the depth came
from the path ("Depth from the path"): at 64 layers the GPU missed, the
depth went to 2, and it never came down: 16 layers, which had run at one
frame per vblank, then ran at half the rate for the rest of the run,
with no frame counted as dropped. Slack measures when the present call
returns, not when the GPU finishes, so at depth 2 the evidence for depth
1 never came.

With the depth from the path:

| Layers | Dropped | Slow frames (2+ vblanks after the one before) | Depth |
|---|---|---|---|
| 16, 32 | 0 | 0 | 1 |
| 64 | 120 | 119 | 1 |
| 48 | 120 | 119 | 1 |
| 40 | 97 | 96 | 1 |
| 36, 38, 39 | 0 | 0 | 1 |
| 16 again, 600 frames | 0 | 0 | 1 |

A GPU-late frame is a drop and nothing more, the screen is back to one
frame per vblank as soon as the load is, and the knee is real: 39 layers
in 120 frames dropped nothing, 40 dropped 97.

A window is the copy path. X11's copy shows on the next vblank (the
probe's window runs), so GLX_OML's copy path is depth 1: 17.0 ms from
present to onset, 600 of 600 on time. At depth 2, the value of DWM's
composed path on Windows, a GLX window ran 33.7 ms with no drop.

### A compositing manager

Xfwm4's compositor switched on (`use_compositing`, with
`unredirect_overlays` on, its default), 600 frames each, then switched
off again:

| Window | Present path | Tier | Dropped |
|---|---|---|---|
| SDL fullscreen (the window manager's fullscreen) | copy 600 | 3 on all 600 | 0 |
| 800 x 600 window | copy 600 | 3 on all 600 | 0 |
| SDL fullscreen as an override-redirect window (`SDL_X11_FORCE_OVERRIDE_REDIRECT=1`) | flip 600 | 1 on all 600 | 0 |

Xfwm4 kept SDL's fullscreen window redirected, although SDL sets
`_NET_WM_BYPASS_COMPOSITOR`: it unredirects override-redirect windows
only. A copy into a redirected window completes when the server copies,
not when the compositor shows the frame, so the backend gives every
frame tier 3 when a compositing manager owned the screen at open. The
records were right; the timing claim was not available.

An override-redirect window gets no keyboard focus from the window
manager: in `test_screen_glx` no injected key reached it. With an
explicit `XSetInputFocus()` on the window after open, all 20 keys
arrived with the X server's time.

Settling (SETTLE) is strict in fullscreen and needs tier 1, so the
default fullscreen window under Xfwm4's compositor does
not open: "the display did not settle in 3.0 s (fullscreen, strict):
tier ...". `desc.x11_override_redirect` (opt-in) asks SDL for an
override-redirect window for this screen only (SDL's hint is set around
the window's creation and put back) and gives it the keyboard focus. With
the compositor on: 300 of 300 frames Present flips, tier 1, settled in
0.61 s. The cost is the window manager's help: it neither stacks nor
focuses the window, so another program that takes the focus (a dialog, a
notification that asks for input) takes the keys, the abort keys too.

### X11: gamma, mode and panic

Measured on the Linux rig, both X screens, with `xrandr` and scratch
xcb programs:

- Both CRTCs' ramps (1024 entries) were exactly i * 65535 / (n - 1),
  which `xrandr --gamma 1:1:1` also sets: that is the identity.
- A ramp `xrandr` set stayed after `xrandr` exited (5369 counts from
  identity).
- A RandR mode an SDL program switched to (59.94 Hz) stayed after the
  program was killed with SIGKILL. On Windows the system puts a mode back
  when the process ends (PANIC); X does not.
- A mode set resets the CRTC's ramp to identity, but after it returns: a
  ramp set at once read back right, and was identity 50 ms later. Set 10
  ms after the mode set, it was lost; set 20, 34, 50 or 100 ms after, it
  stayed. SDL's fullscreen window in the desktop mode did not reset it.

So on GLX_OML the header does what OS GAMMA does on Windows,
through RandR on a short-lived connection of its own, and more: before a
`desc.mode` switch it keeps every active CRTC's mode and ramp; close,
`exit()` and the panic put the modes back, wait 150 ms, put the ramps
back and read them back 60 ms after each set. The panic watchdog reads
XInput 2's raw key events on X screen 0's root window on its own
connection, keeps its own modifier state, and counts a press while one of
the armed screens' windows has the input focus.

`test_screen_glx`:

| Part | What | Result |
|---|---|---|
| 8 | A child opens fullscreen with `desc.panic` and a 59.94 Hz mode over a dimmed ramp, then stops calling `begin()`; Shift+Esc x 3 through XTEST | exit 99, 0.34 to 0.95 s after the third press (5 runs); the dimmed ramp and 60 Hz back |
| 9 | A clean close over a dimmed ramp, in the desktop mode and after a 59.94 Hz switch | `os_gamma=set`, then identity after the switch; the dimmed ramp and the mode back after both closes |

A ramp set right after its mode set and checked at once reads back
right and is then reset, so the user's ramp would be lost: hence the
wait before the set and the read-back. A test leaves the CRTC as it
found it, so that a failed run does not change the next one's start.

### Two X screens

The rig's two monitors as two X screens (ZaphodHeads, `:0.0` and `:0.1`,
one output each). The probe's two-screen phases (each screen's own
connection and thread, `oml_k1`, 600 swaps a phase): each screen alone,
both timed at once, and screen 0 timed beside screen 1 swapping as fast
as it goes (28,410 swaps a second) all gave 600 of 600 on target with no
late frame; beside the untimed screen, screen 0's grid residual rose to
8.9 us max (1.9 alone). Its cross-screen offset line (p50 0.0 us, min
-50,000 us, drift -99.6 ppm) is not explained.

SDL 3.4.18 lists the displays of both X screens, but puts every window on
$DISPLAY's screen: asked for the display on screen 1 from `:0.0`, the
window was on screen 0 (GLX and EGL). With `DISPLAY=:0.1` the window and
its context were on screen 1. So `desc.x_display` (":0.1") sets DISPLAY
before SDL's video starts, and one process drives one X screen; a second
screen asking for another X screen in that process is refused.

Not taken, measured: a window the header makes on screen 1, wrapped by
SDL on screen 0 (`SDL_PROP_WINDOW_CREATE_X11_WINDOW_NUMBER`). SDL
delivered its keys, 19 of 20 (the first key after the wrap was lost, 3
runs of 3), but reported the window on screen 0's display, and SDL's mode
switching would act on the wrong output. It is the way to an operator
window in the same process, if one is needed.

`examples/screen/flipstats.c --x-display :0.1` from a process on `:0.0`:
600 of 600 tier 1 on DisplayPort-5. Two processes, one per X screen,
1200 frames each at once, three times: tier 1 on every frame; one frame
dropped per run, on whichever process was running when the other opened.
Timed: the running screen dropped a frame when a GL program opened on the
other X screen (1 vblank) and when it closed (2 vblanks). Between those,
no drop. So start the operator program before the run.

open() refuses a `desc.display` on another X screen than $DISPLAY's,
before it makes the window, and the message names the `desc.x_display`
for it. Without the refusal, the window opened on $DISPLAY's screen
while SDL reported, and switched the mode of, the display asked for
([The display a run used](#the-display-a-run-used)).

### vblank_mode=0

Under `vblank_mode=0`, Mesa makes the swap interval 0, and Present then
flips without waiting for the vblank. The backend asks for interval 1 and
reads it back: with `vblank_mode=0` in the environment it read 0, and
open() refused with a message that names the variable. This answers the
X11 part of the open question in [rig_spec.md](rig_spec.md) section 13
for the environment variable. A driconf file setting was not tried.

### Raw mice on Linux

On Linux X11 the `desc.raw_mice` reader is evdev, as the kernel key
times are: one thread per process, started
SCHED_OTHER, reading every mouse node the user can read (the uaccess
rule's mouse line, `tools/linux/70-ysp-input.rules`) and new ones by
inotify. A report is everything the kernel sent up to a `SYN_REPORT`,
stamped with the kernel's time of it. The reports go over the input
bridge as on Windows (`yin_from_mouse()`), so `yscr_poll()` and
`yscr_event_input()` deliver them.

Three things differ from Raw Input:

- The device id. SDL 3's mouse ids on X11 are XInput 2 device ids (SDL
  3.4.18 listed ids 2, 4, 9, 10, 12 and 13 here, as `xinput list` does).
  The reader asks X for each device's "Device Node" property and gives a
  report the id of the device whose node it read, so a raw report and
  SDL's event name a mouse the same way; a node X does not list gets
  `0x45560000` plus its node number and `YSCR_MOUSE_UNLISTED`.
- The focus. Raw Input without RIDEV_INPUTSINK gives a process its mice
  only while it is in front; evdev gives everything. `begin()` passes the
  reader whether SDL's keyboard focus is in a window of this process, and
  the reader drops reports while it is not. A focus change takes effect at
  the next `begin()`.
- No guard: SDL's relative mode does not take evdev.

`test_screen_glx` part 12: a uinput mouse, made before open so X has
added it, sends 20 clicks with a move of (3, -2) while the window has the
focus: 20 presses, each with a time inside the `write()` (the kernel's),
SDL's id of that mouse (21) and the move, none flagged unlisted. With the
X focus moved to the root window and one frame later, 5 more clicks gave
0 events. Injected in the same frame as the focus change, before a
`begin()` had passed it on, 10 events got through: the gate lags the
focus by up to a frame.
A screen with no window is refused.

Not measured: two physical mice by hand (`examples/screen/input.c
--mice`), the delay from a click to the kernel, tablets and touchpads
(absolute devices are not read).

### Compared with Psychtoolbox

On this machine, Psychtoolbox 3.0.19.14 under Octave beside
`screen_flipstats`, both checked against every vblank the kernel reported
for the output (`drmWaitVBlank` in a separate process).
`tests/compare/ptb_linux/README.md` has the method, the tables and the
commands.

- Flips: 9600, 4800 each, for the next vblank and held 1 to 5 frames,
  idle and with 20 spinning processes. Both landed every flip on the
  vblank asked for, and both report the kernel's vblank time: ysp's
  records exactly, PTB's within 2 us (its seconds are a double of
  CLOCK_REALTIME). On this driver the two tie on flip timing.
- The kernel's vblank time is the end of the vertical blank: PTB's Flip
  returned 0.15 to 0.41 ms before the time it reported (the blank is 45
  lines, 0.67 ms), so an onset stamp here is the start of the new frame's
  scanout.
- Open: PTB's OpenWindow 1.5 s with its default sync tests, 0.65 s
  without; a whole `flipstats` process 0.55 s, its settle 0.48 s.
- Keys, 200 uinput taps: PTB's KbQueue stamped them 0.03 to 0.40 ms after
  the kernel's time idle, with a tail to 2.0 ms under load; ysp gives the
  kernel's time ("Kernel key times").

### The display test's guard

The test runs in a child under a guard process. At SIGINT, SIGTERM or
SIGHUP, the guard sends SIGTERM to the child's process group. One thread
of each test process takes it and calls `exit()`, so the header's
`atexit()` handler puts back the mode and the exact ramps, and the
test's handlers put back screen 1's primary and the CRTC that parts 8
and 9 change. The guard kills the group 3 s later if it has not exited,
or at a second signal. After the child ends by a signal, or after a
signal to the guard, the guard compares each X screen's outputs with
what `xrandr` read at the start and puts back what differs: the modes
and the primary first, then the gamma. That is the fallback only: a
gamma that `xrandr --gamma` sets is a curve, not a calibration's table.
Ctrl-Z stops the guard and the child's group, and `fg` continues both.
SIGCHLD ignored on entry is set back to the default, so the wait ends.

The order at a timeout of `mutate.py`, or at a signal to it: SIGTERM to
the test's group; the child's `exit()` (the panic child waits at most
2 s for its own child), or the guard's kill at 3 s; the guard's
put-back; the guard's exit. `mutate.py` sends SIGKILL to the session
10 s after its SIGTERM. The guard's put-back took at most 0.56 s (546
to 556 ms with the mode switched, 217 ms with only the primary cleared;
the line `the guard checked 2 outputs and put back N settings in M ms`),
so it ends about 3.6 s after the SIGTERM, before the SIGKILL.

Measured on the Linux desktop, 2026-12-18, with a ramp on
DisplayPort-4 that no gamma curve gives (steps, blue at 3/4; set with
`XRRSetCrtcGamma()`), read back by its SHA-256:

| Case | Result |
|---|---|
| A full run | The ramp as at the start. Parts 8 and 9 change the ramp, and `xrandr -d :0.1 --noprimary` (part 14) sets screen 0's ramp to identity: the test takes every lit CRTC's ramp before them and puts them back after (1 of 2 was off) |
| SIGINT to the guard at 0.4 s, at the panic child's mode switch (15.4 s), and with screen 1's primary cleared (23.8 s) | The ramp as at the start, the mode and the primary back; the guard put back 0 settings; exit 130 in 0.10 to 0.64 s |
| Ctrl-Z (SIGTSTP) at 15.4 s, then SIGCONT, then SIGINT | Both stopped (`T`), both ran again, then as above |
| SIGKILL to the child at 15.4 s | The guard put back 2 settings (the mode, the gamma as a curve): the mode back, the ramp not as it was |
| The child's signal thread stopped (ptrace), then SIGINT | Killed after 3 s; exit in 3.57 s; the guard put back the mode and the gamma as a curve |
| SIGCHLD ignored on entry | All checks passed (with SIGCHLD left ignored, the guard's `system()` fails and the test runs without the guard) |
| `mutate.py` timeout at 16 s (the panic child's mode) | The ramp as at the start, the mode back |
| `mutate.py --run-one 16`, the child's signal thread stopped (ptrace) at the mode switch (15.4 s) | The guard killed the child at 3 s and put back 1 setting in 546 ms; the runner ended 4.26 s after the stop began (19.6 s), exit 124; the mode, the gamma and screen 1's primary back |
| SIGTERM to `mutate.py --run-one 100` at the mode switch, the signal thread stopped | The guard killed the child at 3 s and put back 1 setting in 549 ms; the runner ended 3.57 s after the SIGTERM, exit 143; as above |

No test process was left in any case.

Not tested: a fullscreen window that lands on another display, and a
window placed on another one (one window manager, no such placement
here); two displays on one X screen (the display of a point is tested
on a list the test makes, not on a desktop); the remap of `desc.display` 0 when $DISPLAY's screen has a
display that SDL does not list first; the walk's skip of a disconnected
output (with screen 1's monitor on, no output is disconnected with a
CRTC, and no run was made with the monitor off).
`SDL_SyncWindow()` before the display check of a windowed open: without
it the check could read a window that is not mapped yet, but whether it
does depends on the window manager's timing, so no check fails every
time. The display string that `yscr__x_window_rect()` connects to: a
connection to `NULL` ($DISPLAY) reaches the same X server, and the
window's geometry reads the same from any screen's connection, so no
check tells the two apart.

## Bindings

`ysp/screen.h` is bound in `ysp-vis` with `ysp/gfx.h` and `ysp/video.h`:
Python `ysp.screen` (one extension, `ysp._vis`) and the MEX `ysp_screen`
on the core `ysp_vis` ([bindings.md](bindings.md#display-stimuli-movies-ysp-vis)
has the packaging, the natives, the platforms and the lifetime rule).

Bound: the display and mode lists, `yscr_mode_multiple()`, open with every
desc field a host sets (the option table of `bindings/share/ysp_vis_core.h`,
one for both hosts, times in seconds), begin (the frame with its completed
records), flip, flip at a time, wait_flip, marks, a ring of the last 4096
records (`records()`), the input events of `yscr_event_input()` in the
shared event layout (drained into a ring of 1024 at each begin, so a loop
that never polls does not fill SDL's queue), aborts (Python `Abort`, MEX
`ysp_screen:abort` or `[f, quit]`), the window's title, cursor and mouse
grab through `yscr_window_call()`, describe, caps, settle, sync, the patch,
`yscr_request_abort()`, the input bridge's counters. The window thread is
on (AUTO). `desc.angle_dir` is always the module's own directory.

Not bound, and why: triggers, `yscr_on_flip()`, `yscr_on_present()` and
`desc.panic_fn` run a callback on a C thread or inside the header's frame,
and no binding runs a host function there (rig_spec.md, section 12);
codes, text input, raw mice, groups, the native handles and
`desc.abort_keys`: not needed by the bound frame loop. `desc.on_context`
is not a host callback either: the binding sets it itself,
to a C hook that starts the gfx while the screen settles (the open option
`gfx`; [gfx.md](gfx.md#bindings)). `yscr_find_display()` and
`yscr_find_display_in()` are `find_display()` (its `displays=` list is
`_in`; MEX `'find_display'`, its fourth argument), `yscr_get_display()`
is `Screen.display()` (MEX `'display'`), and `yscr_display_info.x_display`
is a `Display`'s `x_display`
([bindings.md](bindings.md#the-rigs-sound-device-and-display)). An id of 0
(SIM, or a window whose display SDL or the GLX_OML X lookup did not give)
is `None` in Python and a 1 x 0 struct in MEX.

Enums: one spelling each
([bindings.md](bindings.md#one-way-enums)). Python takes and gives the
members of `ysp.screen`'s classes (`Backend`, `Settle`, `Foreground`,
`WindowThread`, `Corner`, `Phase`; in results `TimingKind`,
`SettleResult`, `SettleSource`, `SettleCondition`, `ForegroundResult`,
`SyncRule` and the flag set `AbortReason`) and `ysp.input.Tier`; MEX takes
and gives the lower-case names. A record's `path`, `tier`, `flags` and
`code_risk` and an event's fields stay numbers: Python compares them with
`Path`, `FlipFlag`, `CodeRisk` and the `ysp.input` classes, MEX with the
structs of `ysp_screen('constants')`. One table per set, in
`bindings/share/ysp_vis_enums.h`.

### The frame in MATLAB and Octave

A record is a struct of 17 fields, and each field is an array that
MATLAB and Octave allocate. So `'begin'` returns the frame without the
fields `done` (the records) and `last` (the newest record again); the
records come as
a third output when asked for (`[f, quit, done] = ...`) or from
`'records'` once per trial. A screen opened with `'frame', 'row'` gives
the frame as one row, `[onset period index vblank n_done done_lost]`, and
the records (the third output and `'records'`) as one n x 15 double
matrix. The exact ns are then not in the row or the matrix; seconds as
doubles hold every ns below 2^53 ns (104 days of a clock that counts from
boot).

Measured per call with the hidden command `'_frame'` (the last frame
converted by each form, no begin), a frame with one record, on the
simulated display: the i7-1360P laptop, Windows 11, AC, the measurement
lock held, 2026-10-27; best of 5 rounds of 20000 calls, the median of 3
runs. `'now'` is a bare call for the scale.

| us per call | `'now'` | frame with records (`done`, `last`) | frame struct | frame row | records struct | records matrix |
|---|---|---|---|---|---|---|
| MATLAB R2023a | 3.7 | 22.5 | 9.3 | 3.8 | 13.6 | 4.1 |
| Octave 10.1 | 3.6 | 191.0 | 55.0 | 13.5 | 104.3 | 13.1 |

So the default frame costs 2.4 (MATLAB) and 3.5 (Octave) times less than
the frame with its records, with one record a frame, and the row costs
about a bare call in MATLAB and 10 us more in Octave. A first run the
same day, under the lock too, gave MATLAB numbers 3.3 to 5.8 times
smaller (`'now'` 0.67 us, the frame with records 6.3, the struct 2.8, the
row 0.65) and Octave numbers 1.1 to 2.7 times smaller (the frame with
records 120, the struct 22, the row 5.1); the order of the forms held.
The cause of the difference between the runs was not found. Python's
`Frame` has its records: a record costs it 0.35 us ("Measurements").

## Left out on purpose

- **RegisterHotKey for the panic**: it takes the combination
  for the whole system and hides it from SDL. The low-level hook
  observes it instead (see above).
- **Escape held for a time as the abort**: slow for an operator under
  stress, and it needs state polled every frame. The abort is Shift+Esc.
- **The watchdog's own display-mode restore**: measured, it blocked for
  more than 1 s and the mode came back no sooner (see above).
- **Reinstalling the keyboard hook** and **DisableProcessWindowsGhosting**:
  measured, neither is needed on this machine (see above).

- **Partial presents** (EGL_KHR_swap_buffers_with_damage,
  EGL_KHR_partial_update, DXGI Present1 dirty rectangles). The Windows backends do not swap through EGL, so the EGL
  extensions do not apply there. Dirty rectangles reduce only the
  compositor's work on a composed path; a fullscreen independent flip or
  overlay frame gains nothing, and onset timing does not change. ysp_gfx
  redraws every pixel every frame (the output stage and its noise dither
  run on the full screen), so there is no small damage region to report.
  A partial update also needs the previous frame's pixels to survive, and
  the swapchains here are flip-discard. One wrong rectangle would leave
  stale stimulus pixels on the screen with no error and no record. A
  Wayland backend would report the full frame as damaged, which equals a
  plain swap.

## Decisions

Options that a measurement chose, kept or reversed. "Iris Xe laptop" is
the Windows machine above; "Linux desktop" is the GLX_OML machine
([Linux X11: GLX_OML](#linux-x11-glx_oml)); "M2" is the Apple M2
Mac mini with the M27Q over HDMI
([macOS: the header owns the CAMetalLayer](#macos-the-header-owns-the-cametallayer)).
The sections linked give the full runs.

| Option | Measured | Decision |
|---|---|---|
| SDL3's GL path through ANGLE on Windows (a blt-model swapchain) | Iris Xe laptop, fullscreen: `eglGetSyncValuesCHROMIUM` failed on 180 of 180 frames; 180 swaps took 3.6 s (about 50 Hz); one swap 0.4 to 54 ms ([Windows: the header owns the swapchain](#windows-the-header-owns-the-swapchain)) | Rejected. SDL3 makes only the window; the header makes the D3D11 device, the flip-model swapchain and the ANGLE display |
| Hold a frame with `Present(SyncInterval = planned - last shown)` | Iris Xe laptop, targets 0 to 4 vblanks ahead: 795 of 1800 early and 400 late on the overlay path, 143 of 2906 early and 52 late composed. A sleep on the ysp_rt clock to just after vblank (planned - depth), then `Present(1)`: 0 early and 0 late in 4198 ([Holding a frame for a later vblank](#holding-a-frame-for-a-later-vblank)) | Deleted. `yscr_flip_at()` sleeps, then presents |
| The photodiode patch as a scissored `glClear` through ANGLE | Iris Xe laptop: 15.2 us per frame (6.3 us p50 to read and restore the GL state, 8.5 us to clear); `ClearView` after ANGLE's flush: 0.1 us ([The patch is a ClearView](#the-patch-is-a-clearview)) | `ClearView` on DXGI_FLIP and COMPOSITION. The GL path stays for a presenter without `draws_patch` |
| Read DXGI's statistics once per `begin()` | Iris Xe laptop, a hold run in a window: 358 of 3000 records without a statistic. Read before each due present and once per vblank during a hold: 2 of 3000 ([DXGI reports only the newest flip](#dxgi-reports-only-the-newest-flip)) | Replaced by the extra reads |
| GPU time per frame by `GL_EXT_disjoint_timer_query` | Iris Xe laptop through ANGLE: 140 us more in `begin()` and 115 us more in `flip_at()` at p50, against a bar of 5 us ([Measurements](#measurements)) | Taken out. `YSCR_PHASE_GPU` is always unknown |
| Use the OS's vblank count for a flip's vblank | Iris Xe laptop, DXGI_FLIP, held frames: the count lost 146 of 3730 vblanks (about 1 in 25); 177 of 1199 vblank times were more than 0.5 ms (up to half a period) off the scanout's vblanks (`D3DKMTGetScanLine`), which stayed steady ([Held frames a vblank early](#held-frames-a-vblank-early)) | Rejected. A flip's vblank is the grid's vblank nearest the OS's time |
| Move the grid to every OS time | Iris Xe laptop, fullscreen, idle, holds: the next hold woke before the real vblank, and 26 to 72 of 1200 held frames showed a vblank early. With the grid kept: 0 of 1200. DXGI's off-grid times agreed on at most 5 in a row; held frames put at most 34 of 64 times off the grid ([Held frames a vblank early](#held-frames-a-vblank-early)) | Rejected. An off-grid time sets GRID_UNSTABLE and leaves the grid; 16 agreeing times move its phase; with 48 of 64 off, the grid follows each time |
| Extrapolate the fitted period across a gap | Iris Xe laptop, gaps of 5 to 60 s, both Windows backends: the period fitted over the first seconds was 1 to 41 ppm off, the grid ended 0.2 to 2 ms off the vblanks, and the next 17 records were GRID_UNSTABLE in 29 of 40 runs. Anchored on DWM's vblank time (within 4 us of the flip statistics): none in 20 of 20 ([The grid after a gap](#the-grid-after-a-gap)) | Replaced on Windows, on the primary display: the first `begin()` after 0.5 s anchors the grid on DWM's vblank. Other platforms extrapolate |
| The depth from misses (three misses in a row raise it) | Iris Xe laptop: after a short run of misses it moved the depth twice, and the frames after showed early (DXGI_FLIP: 30 early in 1200) or a vblank apart (COMPOSITION: 29); with GPU work near a period it dropped 1 to 6 frames in 600 where the path rule dropped 3 to 57 ([The learner: kept, opt-in](#the-learner-kept-opt-in)). Linux desktop: a depth raised by misses never came down, and the loop ran at half rate ([GPU-late frames and the depth](#gpu-late-frames-and-the-depth)) | The depth comes from the path; a miss is a drop. The miss rule stays opt-in as `desc.depth_learn` |
| Depth 2 on GLX_OML's copy path (DWM's composed depth) | Linux desktop, a window: 33.7 ms from present to onset at depth 2; at depth 1, 17.0 ms and 600 of 600 on time ([GPU-late frames and the depth](#gpu-late-frames-and-the-depth)) | Depth 1: X11's Present copies on the next vblank |
| AUTO stays DXGI_FLIP | Iris Xe laptop, 10 minutes per run, idle, AC: prediction p99 1.92 against 1.88 us fullscreen and 1.82 against 1.78 us in a window; 0 and 1 drops on both; no early flip against 4. COMPOSITION's present call: 463 against 222 us mean ([AUTO](#auto)) | AUTO picks COMPOSITION where it opens with independent flip, else DXGI_FLIP |
| The depth rules, and ysp/rt.h's P-core steering, EcoQoS and timer opt-outs, against the prediction | Iris Xe laptop, AC, quiet, fullscreen, DXGI_FLIP, 3600 frames: prediction p99 2.33 us against 2.32 us for a control build without them; on a loaded machine the fullscreen p99 was 75 to 110 us ([Windows: the prediction under load](#windows-the-prediction-under-load)) | Kept: they do not move the prediction. Prediction runs are made on a quiet machine |
| COMPOSITION's targets and times as interrupt time | Iris Xe laptop: interrupt time ran 20.03 ms behind QPC; targets in it put every frame 1.2 periods early, and displayed times read as it sat 3.4 ms off the vblank ([Clock](#clock)) | QPC time in 100 ns units |
| No waiter on the vblank event (COMPOSITION) | Iris Xe laptop: the first present after 67 ms or more without one showed a vblank late, 72 of 72 (DXGI_FLIP: 0 of 54). With a thread in `D3DKMTWaitForVerticalBlankEvent`: 0 of 36. Keep-alive frames, a warm frame or a later plan also worked, at a cost to the caller ([The mitigation](#the-mitigation)) | A waiter thread on COMPOSITION (IDLE WAKE) |
| Settle on 3 clean flips | 120 opens in front on the Iris Xe laptop, simulated: 3 in a row settled 14 of 20 COMPOSITION window opens before a path flap; 6 or more never settled before a bad flip. The interval spread in front: SD at most 13.5 us, mean within 6.7 us. A window moves to an overlay plane at 1.7 to 1.9 s under decode load ([The settling rule](#the-settling-rule)) | 6 clean flips; SD at most 50 us and mean within 10 us; 2.5 s minimum in a window |
| Settling as a state in `begin()` (`f.settling`) | Not measured: a sketch. Every loop would have to check the flag, and content drawn while settling changes the load that settling measures ([Settling as a state](#settling-as-a-state-not-built)) | Not built. `yscr_open()` returns settled |
| The context hook after the warm-up | Iris Xe laptop, battery, cold program cache, 5 opens per configuration: ysp/gfx.h ready about 0.2 s sooner with the hook before the warm-up; all 40 opens settled on one path at depth 1 ([Before or after the warm-up](#before-or-after-the-warm-up)) | The hook runs before the warm-up |
| Honor the OS's foreground policy fullscreen | Iris Xe laptop, launches from the background: the OS refused 20 of 21, `open()` settled anyway, and the keys went to the other program; a forced raise got the foreground 25 of 25. After close, the program that had it lost it in 9 of 9 forced runs ([The foreground](#the-foreground)) | AUTO forces the raise fullscreen and honors the OS in a window; `close()` gives the foreground back after a forced raise |
| No `AllowSetForegroundWindow` at close | Iris Xe laptop, window thread ON, screens one after another in one process: every screen after the first refused in a window (7 of 7 in C, 4 of 4 in Python); with the call, granted (8 of 8, 6 of 6) ([The next screen's raise](#the-next-screens-raise)) | `close()` keeps the right for the process while the screen has the foreground |
| The frame thread owns the window on Windows | Iris Xe laptop: a host that waited between trials had its window marked hung after 4.2 to 4.6 s, and 2 to 20 frames after the wait went wrong. With a window thread no window was marked hung, the first frame after 5 to 30 s was on time, and the frame loop's misses, residuals, paths and tiers did not change ([The window thread](#the-window-thread)) | A window thread of the header's own (AUTO: ON for DXGI_FLIP and COMPOSITION). OFF stays |
| `SDL_PollEvent()` and SDL's strings on the frame thread | Iris Xe laptop, 500 characters typed into a window: 2.00 SDL allocations stayed per character; with `SDL_CleanupTLS()` at the next `begin()`: 0.01 ([Rules and their reasons](#rules-and-their-reasons), item 7) | `yscr_poll()` uses `SDL_PeepEvents()`; the next `begin()` or `close()` frees SDL's strings |
| A window call for the two flags the frame thread reads per frame | Iris Xe laptop: a window call cost 6.5 and 11.4 us median, 27 and 44 us p99 ([Rules and their reasons](#rules-and-their-reasons), item 9) | The frame thread reads `SDL_TextInputActive()` and the relative mouse mode itself |
| The panic ends the process also when the window thread answers | Iris Xe laptop: the release (windows minimized, cursor shown, gamma ramps back) took 7.7 ms, the process lived, and its next `begin()` reported 0x21 with 3 presses ([The panic's release](#the-panics-release)) | Release the display while the window thread answers; end the process only when it does not |
| The panic waits 1 s for its release | Iris Xe laptop: in a switched mode, minimizing put the desktop mode back first, 1.2 to 1.4 s, so the release did not end in 1 s and the process was ended ([The panic's release](#the-panics-release)) | Wait 1 s for the release to begin and 5 s for it to end |
| The watchdog puts back the display mode (`ChangeDisplaySettingsExW`) | Iris Xe laptop: it waited more than 1 s on the hung window, and the mode came back no sooner; Windows puts it back as the process ends, 1.2 s after press 3 ([The panic watchdog](#the-panic-watchdog)) | Not called ([Left out on purpose](#left-out-on-purpose)) |
| Reinstall the keyboard hook; `DisableProcessWindowsGhosting()` | Iris Xe laptop: a hook stalled for 1.5 s was still called after; the hook accepts the "Ghost" window's presses ([The panic watchdog](#the-panic-watchdog)) | Neither ([Left out on purpose](#left-out-on-purpose)) |
| `RegisterHotKey` for the panic | Not measured: it takes the combination for the whole system and hides it from SDL | Not used; a low-level hook observes the keys ([Left out on purpose](#left-out-on-purpose)) |
| Escape held for a time as the abort | Not measured: slow for an operator under stress, and needs state polled every frame | Shift+Esc: the operator presses it with one hand, and a participant does not press it by accident ([The abort combination](#the-abort-combination), [Left out on purpose](#left-out-on-purpose)) |
| Partial presents (damage regions, dirty rectangles) | Not measured: the Windows backends do not swap through EGL; a fullscreen flip gains nothing; ysp/gfx.h redraws every pixel; the swapchains are flip-discard; one wrong rectangle leaves stale stimulus pixels with no record | Left out ([Left out on purpose](#left-out-on-purpose)) |
| 30 ms between two reports of one abort press | Iris Xe laptop, keys injected by virtual-key code: SDL 3.4's second report came up to 34.2 ms after the first (518 taps) ([The double key report has one cause](#the-double-key-report-has-one-cause)) | 50 ms, for abort presses and as `desc.key_dedup_ns`'s default |
| SDL's message path for keys on Windows | Iris Xe laptop, keys by `SendInput`: the message path stamped them from 6.2 ms before to 12.1 ms after the call, the raw path 0.18 to 0.67 ms after ([Input timestamps](#input-timestamps)) | The header turns on SDL's raw keyboard path and stops text input |
| SDL's stamp for X11 keys | Linux desktop, keys by XTEST: SDL's stamp 8.6 to 16.6 ms after the injection (the next pump); the X server's time 1.0 to 2.0 ms before it; through uinput, the kernel's time inside the `write()` ([X11 key times](#x11-key-times), [Kernel key times](#kernel-key-times)) | The kernel's time where the evdev node is readable, else the X server's |
| SDL's stamp for macOS keys and buttons | M2: SDL 3.4 adds a per-process offset to `NSEvent.timestamp` (3.8 ms on a process's first key); the monitor's stamp equaled `NSEvent.timestamp` in 1600 of 1600 ([Keys and mouse buttons: NSEvent.timestamp](#keys-and-mouse-buttons-nseventtimestamp)) | `NSEvent.timestamp` from a local monitor |
| Every IOKit value callback as a raw mouse report (macOS) | M2, a Dell MS116 by hand: relative elements' 0s came dated their last change, up to 44 s old ([Raw mice on macOS](#raw-mice-on-macos)) | Drop relative 0s (empty) and values dated before the newest stamp from the device (stale); count both |
| The sync guard's threshold | Iris Xe laptop, DXGI_FLIP with load, misses and held frames: at most 3 of 64 flips had evidence; COMPOSITION none; a forced-off driver gives evidence on nearly every flip ([On this laptop](#on-this-laptop)) | Fire at 32 of the last 64 flips, or more presents than refreshes plus 8 |
| A ROW code by `UpdateSubresource` | Iris Xe laptop, fullscreen, 8 pixels: 5.31 us mean against 3.82 us with one `ClearView` per pixel ([Codes](#codes)) | `ClearView` per pixel up to 8 pixels, `UpdateSubresource` above |
| Read the OS gamma ramp every frame | Iris Xe laptop: one `GetDeviceGammaRamp` 0.8 ms ([The OS gamma ramp](#the-os-gamma-ramp)) | Read at open only |
| The trigger worker where ysp/rt.h puts it (P-cores) | Iris Xe laptop (i7-1360P), AC: the vblank DPC, 50 to 400 us from about 75 us before the vblank, ran on the worker's P-core; trigger p99 29 and 31 us fullscreen, 32 to 169 us in a window. A hard E-core mask: 1.6 to 2.6 us fullscreen, 1.0 to 3.2 us in a window. A soft E-core preference still ran on P-cores; a pinned worker was up to 48 ms late ([Where the trigger worker runs](#where-the-trigger-worker-runs-the-rule-and-this-machine)) | Windows, hybrid CPU: a hard mask of the E-cores by default. This machine's answer, not a rule |
| A submit to the trigger worker for each trigger | Iris Xe laptop, AC, fullscreen, one trigger a frame, 3600 frames: `yscr.trigarm` 3.83 us mean (DXGI_FLIP) and 4.08 us (COMPOSITION), 3.3 us of it the submit's wake-up; with the worker re-armed 50 us early (and on the E-cores), 0.73 to 0.94 us and 0.64 to 1.16 us. In a window (COMPOSITION's kept on top), quiet machine, 3600 frames: 7.88 to 11.7 us (DXGI_FLIP) and 4.03 to 10.7 us (COMPOSITION) with the submit; 1.17 to 1.46 us and 0.62 to 0.69 us re-armed ([The trigger tail](#the-trigger-tail)) | The worker re-arms itself 50 us before the next deadline (`YSCR__SPEC_EARLY_NS`); the frame thread submits only for an earlier wake |
| `desc.trigger_fence` on by default | Iris Xe laptop, 3 frames of 25 ms GPU work every 300: without it 72 of 72 triggers fired a frame early; with it 140 of 142 moved in time, 0 in error, no move in 10800 idle frames ([Triggers](#triggers)) | Off by default until it runs on more than one GPU |
| Leave the shown buffer bound after a COMPOSITION present | Iris Xe laptop, in front: a prime or a clear and read of framebuffer 0 after `flip()` waited more than 90 s (4 of 4); with a free buffer bound, 0.7 to 102 ms; the bind costs 13 to 16 us p50 after the present call ([Between frames](#between-frames)) | `flip()` binds a buffer no present holds. A bind in `yscr_bind()` only: rejected, GL between frames without it still waits |
| METAL: target a quarter period before the planned vblank | M2, the probe at 59.9505, 120 and 144 Hz: a drawable shows at the first `presentedTime` vblank at or after its target; targets 0.9 to 0.95 period before a vblank up to it showed on it, 2155 of 2160 ([The constants, measured](#the-constants-measured)) | The planned vblank minus half a period |
| METAL: one frame in flight | M2, the probe: waiting for the frame before showed every other vblank (1701 of 1896 steps of 2) ([The constants, measured](#the-constants-measured)) | Two frames in flight, depth 2, a 2 ms margin |
| METAL: depth 1 in a fullscreen space; a learner on `presentedTime` | M2, the clean session: no commit less than a period plus 0.3 ms before a vblank showed on it, and `presentAtTime` one vblank ahead showed a vblank late in 140 of 140 per kind ([Window kinds and Screen Sharing](#window-kinds-and-screen-sharing)) | Depth 2 in every window kind; no learner |
| METAL: no limit on how far ahead a target is | M2, the probe: targets 2 and 5 s ahead did not show, and the layer dropped every present for 6.5 s ([The constants, measured](#the-constants-measured)) | `flip_at()` holds a target until it is 0.5 s ahead |
| METAL: tier 3 for a shown flip | M2: `presentedTime` moved with 30 of 30 late frames per kind and rate and sat on its grid to 0.64 us. Not tier 1: no photodiode, and CVDisplayLink puts the vblank 0.40 to 0.45 period earlier ([The constants, measured](#the-constants-measured)) | Tier 2 |
| METAL's period from the mode or from CVDisplayLink's nominal period | M2, the M27Q's "60 Hz" mode: CADisplayLink stepped 16680375 ns on `presentedTime`'s grid; CVDisplayLink's nominal period 16680417 ns; the mode says 60.000 Hz. With the display asleep, CADisplayLink gave no callback and CAMetalDisplayLink a 60.000 Hz grid (0.8 ms a second off) ([The period from CADisplayLink](#the-period-from-cadisplaylink), [The macOS 14 floor](#the-macos-14-floor)) | CADisplayLink at open; CVDisplayLink only after 250 ms with no callback; never the mode's rate |
| METAL: the first CADisplayLink timestamp in the period | M2, the M27Q at "60 Hz", 7 processes, two opens each: in a process's first windowed open the first step was 15.8 to 25.2 ms (5 of 5), so the span was no whole number of periods and the open fell back to CVDisplayLink; every later step 16680375 ns (+-1) ([The period from CADisplayLink](#the-period-from-cadisplaylink)) | Leave the first timestamp out: the period is the span of the callbacks after it (at least 3) |
| METAL: the layer's colorspace as SDL sets it | M2, the M27Q: SDL 3.4.0's `CAMetalLayer` read sRGB at open, so ColorSync converted every frame to the display's profile; Apple's header says nil means no color matching. Not checked with light or a capture ([The code risk state](#the-code-risk-state)) | Set it to nil at open and read it back for the code risk (`layer_cs=untagged`); the display's own colorspace changes with the profile the user picks |
| SDL 3.4.0 on X11 | Linux desktop: 7 of 14 short GLX runs ended at open on an X error (`BadWindow`), a bare SDL program 2 of 10; SDL 3.4.18: 0 of 20 each ([SDL before 3.4.18 ends the process on an X error](#sdl-before-3418-ends-the-process-on-an-x-error)) | SDL 3.4.18 or later on X11; the describe line warns on an older one |
| SDL's fullscreen window under a compositing manager | Linux desktop, Xfwm4's compositor on: SDL's fullscreen window was a copy, 600 of 600 tier 3; as an override-redirect window, 600 of 600 flips, tier 1; without `XSetInputFocus()` no key reached it ([A compositing manager](#a-compositing-manager)) | `desc.x11_override_redirect`, opt-in, with the focus set |
| One process on two X screens, through a window SDL wraps | Linux desktop: SDL delivered 19 of 20 keys but reported the window on screen 0's display, so its mode switch would act on the wrong output ([Two X screens](#two-x-screens)) | One process per X screen (`desc.x_display`) |
| `SDL_GetDisplayForWindow()` on X11 | Linux desktop, two X screens: from `:0.1` with no primary output on screen 1, SDL named screen 0's display for a window on screen 1 ([The display a run used](#the-display-a-run-used)) | GLX_OML takes the display from the RandR walk and the window's center from the X server |
| New display ids at each list, the last 16 kept | Linux desktop, `test_screen_displays`: an id from the first list named nothing after list 9 (x11, 2 displays) or list 17 (dummy) ([Display ids](#display-ids)) | One id per display for the process; 32 displays remembered |
| Match an old display id by its bounds alone or its name alone | Cases the tests build: two displays of other names swapped, or a new primary at 0,0, moved an id to the other monitor with no error; name first gave a gone display's id to another of its model ([The design](#the-design)) | Exact or refuse. With two monitors of one model, an id follows the position (a limit) |
| A wait that looks, then reads the clock | Linux desktop (i5-14500, GCC 12.2 `-O2`), SIM on the virtual clock, 200,000 frames, 5 runs: `yscr_wait_flip()` median 115 to 126 ns with the look first, 116 ns with the clock first; a GLX_OML fullscreen open 463 to 500 ms against 463 to 496 ms ([The clock before the look](#the-clock-before-the-look)) | Read the clock, then look; one more look when the clock is past the end. A stall cannot make a wait give up on what came in it |
| Draw in a web frame callback that ran more than half a period ago | Headless Chrome, after a 17 ms setup: the draw was replaced by the next callback's draw before it showed ([web.md](web.md)) | `begin()` waits for the next callback (`late=` in the describe line) |
| A try at one less for the learner: after 60 on-time flips lower the depth by one, put it back on a miss and double the wait, up to 3840 flips | Iris Xe laptop, COMPOSITION, window kept on top, battery, `--miss 300`, 7200 frames: 70 of 72 heavy frames dropped and 1355 other frames 2 or more vblanks after the one before (the evidence rule: 72 of 72 and 69). In two runs with a CSV (2 and 10 minutes) 7 tries, 0 failed, 0 of 54 drops; the slow phases before each try cost 123 and 468 vblanks; a display that needs depth 2 loses a frame at every try (2 in 280 flips on the virtual clock); the 10-minute run opened at depth 4 | Replaced by lower-on-evidence ([The learner](#the-learner-kept-opt-in)) |
| Plan the next frame only against flips in flight and the newest vblank shown | Virtual clock, a DXGI-like path that flaps between composed and overlay every 9 presents, 300 frames: 16 frames planned on the vblank of the frame before and 48 early flips in runs of 3; with the rules, 0 and 16, each alone ([Two frames planned for one vblank](#two-frames-planned-for-one-vblank)) | Never plan at or before the vblank flip_at() last planned; a flip on the vblank right after the one before does not close a path change's window |
| A ring record, a flag and tier 3 for flips while the display is off or the session is locked (`GUID_CONSOLE_DISPLAY_STATE`, session lock notices) | Not measured: what the backends do then is unknown; the measurement runs log the display and lock state themselves | Not built: a rig runs a session on an awake machine ([Display off and a locked session](#display-off-and-a-locked-session)) |
| ysp/gfx.h's compiles after `yscr_open()` returns (one after the other) | Iris Xe laptop, AC, no program cache, 10 opens each: gfx ready at 2900 ms median fullscreen and 4683 ms in a window; with the compiles submitted during settling, 2700 and 2730 ms ([Compiles during settling](#compiles-during-settling)) | `desc.on_context`: the compiles run during settling |
| The window thread lives on after the last close, so the next screen's window has the foreground right | Iris Xe laptop, AC, `seq.c` (three 1280 x 720 windows, 120 frames each, window thread ON), two runs: screens 2 and 3 granted, 0 OCCLUDED, as with `AllowSetForegroundWindow` at close; without either, refused, 119 of 119 records OCCLUDED and PATH_UNKNOWN ([The next screen's raise](#the-next-screens-raise)) | Not taken: it keeps a thread and a hidden window, and a MEX file that a host unloads would have to stop it. `close()` calls `AllowSetForegroundWindow` |
| Key a display entry by the bounds of its first list only | Random display-id test, Linux desktop (GCC 12.2): 925 failures of invariant (d) in 3,000 seeds | Rejected: the entry takes the bounds of its last list made while no screen was open, and `open()` holds its entry |
| Two keys per display entry (the first list's bounds and the last list's) instead of the hold | Random display-id test, Linux desktop (GCC 12.2), 3,000 seeds: invariant (d) still failed; a list made while a screen with a mode switch was open moved the last key to the mode's bounds | Rejected: `open()` holds the entry |
| Freeze only the held display's entry during a mode switch | Random display-id test, Linux desktop (GCC 12.2), 3,000 seeds: a display that the OS moved for the switch got a new id after the close and the next start | Rejected: while any screen is open, no list moves any entry |
| METAL: the core's margin before a vblank, at most 1 ms | M2, the probe: a commit needs a period plus 0.65 to 1.18 ms before its vblank; the present call (encode and commit) p99 0.45 ms, max 0.93 ms | 2 ms (`YSCR__MTL_MARGIN_NS`, stated in `caps.margin_ns`) |
| macOS raw mice: the stale rule alone | M2, a Dell MS116 moved by hand, two runs of 5 s each: a relative 0 with the newest stamp was kept and arrived up to a pause later (kept values' callback minus stamp p99 8.16 ms, max 72.2 ms) | Also drop a relative element's 0 first, as empty |
| MEX `'begin'` returns the frame with its records (`done`) and the newest record again (`last`) | Iris Xe laptop, Windows 11, AC, the measurement lock, 2026-10-27, one record a frame, us per call: MATLAB R2023a 22.5 (frame struct without records 9.3, frame row 3.8); Octave 10.1 191.0 (55.0, 13.5) | The frame without records; the records as a third output or from `'records'`; `'frame', 'row'` for one row |
| Open without settling | Iris Xe laptop, 2026-10-09, 20 opens in front per configuration: `yscr_open()` returned at a median of 306 to 460 ms (max 562 ms), but after open DXGI_FLIP windows gave 96 bad records in 20 opens and 1 path and 1 depth change per open, and COMPOSITION windows 8 to 12 path and depth changes per open ([Windows: settling at open](#windows-settling-at-open)) | Settle at open: 0 of 6020 bad records after open in every configuration; open takes a median of 562 to 2508 ms |

### Input: the bridge

| Option | Measured | Decision |
|---|---|---|
| One poll call or two | Not measured: ImGui and the rest must see one stream | One: `yscr_poll()` plus a decode call |
| How a doorbell finds its record | Not measured: a doorbell decoded late, out of order or never must not shift any other | The sequence in `user.code`; the record in slot `seq % size`, checked on decode |
| A full store | Not measured: a doorbell the caller never decodes would otherwise hold its slot for ever | The newest record overwrites the oldest; counted; its doorbell then decodes as lost |
| SDL's queue full | Iris Xe laptop, AC, a 320 x 200 window, 2026-10-08: SDL's queue holds 65,535 events; 70,000 pushes without a poll: SDL refused 4465 doorbells | The doorbell is counted and pushed again, oldest first, when SDL's queue is empty: the event arrives late, but it arrives |
| Timestamps | Not measured: SDL's push time says when an event was queued, not when it happened | The producer's ysp_rt stamp, kept as given |
| Raw mice over the bridge | Not measured: one loop for every input | Over the bridge; `yscr_poll_mouse()` is deprecated and reads the store |
| ysp/screen.h requires ysp/input.h | Not measured: the store holds `yin_event`s | Yes |

### Input: second key reports

| Option | Measured | Decision |
|---|---|---|
| Where to drop a key's second report | Not measured: `yscr_event_input()` is the one call that every consumer of the bridge makes. SDL's own event stream stays as it is: Dear ImGui and the abort watch read it | In `yscr_event_input()`, on keyboard events from SDL (raw and message paths) and from doorbells |
| The rule | Iris Xe laptop, AC, keys injected by virtual-key code with `SendInput`, 2026-10-07: the largest gap was 34.2 ms in 518 taps, and the message path's stamp can come first (-0.1 ms) | A key-down of the same scancode within 50 ms of the last key-down kept, before or after it, from the same keyboard or with either device 0 (the rule R3 of `ysp/response.h`) |
| The key-up | Not measured: a consumer must see one key-down and one key-up per press | After a drop, the first key-up that finds no kept key-down still down is dropped too. The kept press's key-up passes, whichever report comes first |
| OS repeats | Iris Xe laptop, AC, a virtual key held 100 ms, 2026-10-07: SDL marks the second report as a repeat; a consumer's held-key rule reads the flag | Pass |
| One event decoded twice | Not measured: two calls on one SDL event must not drop the event as its own second report | Passes (same time, device and key) |
| State | Not measured: SDL's queue is one stream for every window, like the bridge's store | One table of the 16 keys pressed last, for the process |
| What shows that the filter acted | Not measured: the data shows how often the filter acted, and the gaps show whether 50 ms still covers them | `yscr_input_stats.key_doubles` and `key_double_ups`; a `YSCR_EV_KEY_DOUBLE` ring record per dropped key-down, with the gap and both devices |
| Opt-out | Not measured: a program that studies the reports themselves through the bridge needs them all (`screen_input --reports` reads SDL's events, so it needs no opt-out) | `desc.key_dedup_ns`: 0 is 50 ms, < 0 is off for that screen's calls, at most 1 s |
| Events from elsewhere | Not measured: a simulated participant, or a program's own SDL adapter | `yscr_key_filter()` applies the same rule and table |

### Input: raw mice on Windows

| Option | Measured | Decision |
|---|---|---|
| Own reader or SDL's relative mode | Not measured: relative mode hides the cursor and keeps it in the window, which traps the operator's mouse and ImGui | Own reader |
| `RIDEV_INPUTSINK` | Iris Xe laptop (the doc's only Windows machine), the prototype reader with the flag: it worked, but it took clicks made on other programs ([Raw mice](#raw-mice)) | Not used. Reports come only while this process is in front; an operator window of this process keeps it in front |
| Device filter | Windows lists 3 mice on the Iris Xe laptop, the same 3 SDL lists (a count of 31 came from a probe bug). Device 0 is system-synthesized: a precision touchpad's cursor, injected input, remote desktop | SDL's list; others flagged: a report from an unlisted device gets `YSCR_MOUSE_UNLISTED` and one `YSCR_EV_DEVICE` record ("raw, not in SDL's list") |
| Relative mode | Iris Xe laptop, injected moves, 2026-10-08: relative mode takes the registration, and its end removes it for the process | Refused at open; suspended and renewed later |
| Guard cost | Iris Xe laptop: `SDL_GetWindowRelativeMouseMode()` 23 ns; `GetRegisteredRawInputDevices()` 0.4 to 11 us; 291 ns per frame on average | Relative mode every frame, the registration on a change and every 30th frame |
| Stamp | Not measured: SDL interpolates across a call; an interpolated time is a guess | One stamp per `GetRawInputBuffer()` call |

### The sync guard's rule

| Option | Measured | Decision |
|---|---|---|
| Input | Not measured: an estimate has no time to test. A hidden window's presents may not be paced. open() may run composed while a window goes fullscreen | Each flip completion with an OS time, after open's black frames; not while the window is occluded |
| Evidence | Not measured: under vsync each is impossible: a vblank shows one new frame, and a frame presented in a refresh flips at a later vblank | Same refresh: the count is not after the previous flip's, or the time is less than half a period after it. No wait: the count is not after the count at the present call, and the time is before the call. Torn: the time is more than a quarter period before the vblank its count names, on the grid the flip was planned with |
| Every off-grid flip as evidence | Iris Xe laptop, DXGI_FLIP: legitimate OS times go off the grid. DXGI's times of held frames are up to half a period either way, with the scanout's vblanks on the grid (409 of 3600 flips in the stress run; see [Held frames a vblank early](#held-frames-a-vblank-early)) | Only flips a quarter period early |
| No wait on the count alone | Iris Xe laptop, `screen_flipstats --hold` on DXGI_FLIP fullscreen, 2026-10-09: 165 hits in 899 flips, because while the vblanks stretch, the grid's count at the call is one too high. With the time as well: 8 in 1800 | Count and time |
| Fire (FLIPS) | Not measured: a stale count or a jittered stamp is one flip; a forced-off driver gives evidence on nearly every flip | 32 of the last 64 flips with evidence |
| Fire (RATE) | Not measured: a driver that discards frames without tearing leaves their statistics missing, so they complete as ESTIMATED and look shown. 8 is the frames in flight that begin() can estimate before they show | Over a block of at least 64 refreshes between flips with a time, more presents completed (shown, estimated or skipped) than the refreshes plus 8 |
| Effect | Not measured: the onsets are not measurements. The run goes on, as for `desc.min_tier`: only the caller knows what to do with its trials | Once per open, until close: every record from the firing flip on gets YSCR_FLIP_UNSYNCED and tier 3; a YSCR_EV_UNSYNCED ring record; WARNING=not-vsynced in the describe line; `yscr_sync_check()` returns the rule, the frame, the evidence and a message that names the settings |
| Opt-out | Not measured: the header never presents with vsync off on purpose, and a legitimate path gives no evidence | None |

### The first frame after a gap: the options

| Option | Measured | Decision |
|---|---|---|
| Keep-alive frames | Iris Xe laptop, AC, COMPOSITION fullscreen, gaps of 0.5 and 2.5 s: with a black frame on every vblank, 0 of 8 first frames late; with one every 250 or 100 ms, 7 of 8 and 8 of 8 | Not taken: the caller's frame loop must run through setup |
| A warm frame before the first real one | Iris Xe laptop, the same probe: with 1 or 2 black frames just before M0, 0 of 22 late; the first black frame dropped instead | Not taken: a frame of black, and the header cannot know the content |
| Plan the first frame after a gap one vblank later | Iris Xe laptop, the same probe: M0 targeted one vblank later, 0 of 12 late | Not taken: a frame of latency after each gap, and a threshold that may differ elsewhere |
| A thread waiting on the vblank event | Iris Xe laptop, AC, COMPOSITION fullscreen: 0 of 36 M0 late or dropped after gaps of 67 ms to 2 s, 0 of 30 with the other modes ([The mitigation](#the-mitigation)) | Taken, on COMPOSITION only (IDLE WAKE). Its cost: a thread that wakes 60 times a second while the screen is open |

### macOS: the panic's keys and raw mice

| Option | Measured | Decision |
|---|---|---|
| The panic's keys from an `NSEvent` global or local monitor (main thread; Accessibility for a global one) | Not measured: it needs the main thread, which a hung frame loop holds | No |
| The panic's keys from `IOHIDManager` on the keyboards (its own thread; Input Monitoring) | Not measured: it does not say which process the key goes to | No |
| The panic's keys from a listen-only `CGEventTap` at the annotated session tap (its own thread; Input Monitoring) | M2: posted presses reached the tap with the hung child's pid after 1.5 s and after 7 s of a hang ([The panic on macOS](#the-panic-on-macos)) | Yes |
| Raw mice from `NSEvent` deltas (no permission) | Not measured: one pointer, not one per device; `deltaX` is after acceleration; coalesced to the run loop, not at the device's rate | No |
| Raw mice from `IOHIDManager` values on a thread of its own (Input Monitoring) | M2, a Dell MS116 moved by hand for 5 s, 2026-11-05: per device (one `IOHIDDevice` each), the report's counts, one callback per report; the callbacks came 55 to 486 us after the driver's stamp ([Raw mice on macOS](#raw-mice-on-macos)) | Yes |

### The clock before the look: the rule

| Option | Measured | Decision |
|---|---|---|
| The order in a wait | Not measured: with the clock read first, a stall after the look moves only the next clock read, and the next look sees what came in the stall | Read the clock, then look. The deadline test uses the clock read before the look |
| The shape of each loop | Not measured: the look that decides follows the clock read. In the frame loop the first look usually finds the result, and then no clock read is added | `yscr_wait_flip()`, the close and COMPOSITION's acquire look first. When the look does not find the result, they read the clock; when that clock is past the end, they look once more and decide from that look. The other loops read the clock at their top, then look; GLX_OML's acquire and COMPOSITION's statistic wait look once more when that clock is past the end. The settle, past `st_max`, looks once more (the slot wait and the drain that `yscr_begin()` does, with no new frame) and decides on the next pass. So also in a run with no stall, a run whose last statistics come just after `st_max` gives `YSCR_SETTLED` with `st_ns` past `st_max`, and a failed run's condition and bad flips can come from flips drained after the cap. When the late look's slot wait times out (DXGI, COMPOSITION) and a strict settle fails, open does not wait for a slot again: that wait would add 8 periods and 200 ms (333 ms at 60 Hz) to an open that fails |
| The look in GLX_OML | libxcb 1.15 (on the Linux desktop) also reads the socket in `xcb_poll_for_special_event()` when its queue is empty: a stall before the acquire's first look did not fail without a read of the header's own. That is not in libxcb's documentation | A read of the X socket without a wait (`xcb_poll_for_event()`, then the Present queue). The probe's look was the swap count in memory, which changes only when the header reads the socket |
| The probe's UST check | Not measured: a stall widens the bracket; it cannot fail it. A check of "now less the UST" grows with the stall. Without a stall the bounds are the same or wider | The UST must be between the clock before the swap (less 4 periods and 100 ms) and the clock after the event (plus 2 periods) |
| The warm-up's last wait at open | Not measured: after it, the warm-up drops its pending flips. A statistic that comes later matches no present, with either order | Look first, then the clock, as it is |
| METAL's display link wait at open, its acquire's wait for a slot, and the panic's last-words wait | Not measured: the display link wait's look is the run loop call, which runs the link's callbacks; the count it then reads changes only in that call. A display link does not replay the ticks it missed during a stall, so a look after the stall finds no more ticks than the clock-first order would. The acquire's wait and the last-words wait decide nothing from how they end: the acquire goes on, and the panic ends the process | Kept as they are |
| A switch for the order (a desc field or a call) | Not measured: the order changes no API, no struct layout and nothing a caller can count, so a caller has no reason to pick the other order | No switch: every wait reads the clock, then looks |

## Measurements

### Windows: the frame loop

`examples/screen/flipstats.c` made every table here, on the Iris Xe
laptop, built with MSVC 19.4 /O2 in Release. It defines
`YRT_TRACE_RING`, so the header's zones give the cost breakdown. Every
run here except the last row of the first table was measured on a build
that converted DXGI times by a correlation with a 0.1 us width instead
of `yrt_ticks_to_ns()`, ran a second event pump after `yscr_poll()` and
read a GPU timer query. The last row of the first table is a fullscreen
run of the current code and checks the runs above it.

Prediction: the onset DXGI reported minus the onset `yscr_begin()`
predicted, for frames the caller did not make late. Bar: 50 us at p99.

| Run | Path | Frames | p50 us | p99 us | max us | Dropped | Late target | Estimated |
|---|---|---|---|---|---|---|---|---|
| fullscreen, idle, patch on, 2 min | overlay | 7200 | 0.46 | 2.33 | 3.69 | 0 | 0 | 0 |
| fullscreen, 8 threads spinning, 1 min | overlay | 3600 | 0.68 | 2.04 | 6.08 | 0 | 0 | 0 |
| window 800 x 600, idle, 10 min | composed | 36000 | 1.30 | 5.72 | 22.52 | 0 | 0 | 1 |
| fullscreen, current code, 30 s | overlay | 1800 | 0.32 | 2.56 | 6.58 | 0 | 1 | 0 |

The one late target in the last run was the frame loop's own: a
`SDL_PumpEvents()` call took 2.7 ms on that frame.

Holds ([Holding a frame for a later vblank](#holding-a-frame-for-a-later-vblank)):
every held frame on the vblank asked for, 1200 of 1200 fullscreen and
2998 of 2998 in a window.

Overruns: a busy wait of the given length before the flip in a random 1 of
30 frames. Bar: every overrun past the deadline flagged on its own frame,
with the right phase charged; no false flag.

| Overrun | Path | Frames | Injected | Flagged late target | Draw phase charged | Missed without a flag | Other frames flagged |
|---|---|---|---|---|---|---|---|
| 16 ms | composed | 900 | 24 | 24 | 24 | 0 | 0 |
| 16.5 ms | composed | 900 | 24 | 24 | 24 | 0 | 0 |
| 17 ms | composed | 900 | 24 | 24 | 24 | 0 | 0 |
| 20 ms | composed | 900 | 24 | 24 | 24 | 0 | 0 |
| 40 ms | composed | 900 | 24 | 24 | 24 | 0 | 0 |
| 20 ms | overlay | 900 | 24 | 24 | 24 | 0 | 0 |

A first 20 ms run in a window had one dropped flip and one more late
target on frames with no overrun; the rerun had none. Those were the
machine's, and the record named them.

The header's CPU time per frame, fullscreen, idle, 7200 frames. "begin" is
`yscr_begin()` minus its wait for the swap path; "flip" is
`yscr_flip_at()` minus the present call. Bar: 20 us mean and 50 us p99
for the two together.

| Part | mean us | p50 us | p99 us |
|---|---|---|---|
| begin, all | 22.2 | 20.3 | 60.4 |
| of which `SDL_PumpEvents()` | 7.8 | 7.0 | 24.7 |
| of which the statistics read and record completion | 11.8 | 10.7 | 39.8 |
| flip, all | 1.8 | 1.8 | 4.1 |
| of which the patch | 0.1 | 0.1 | 0.2 |
| the present call itself (DXGI and the driver, not counted) | 341.5 | 325.3 | 705.7 |

The bar is missed: 24 us mean and about 64 us p99. The header's own work
is about 4.5 us; the rest is the two OS calls. A repeated
`GetFrameStatisticsMedia()` costs 0.5 us, so the 11 us is the first read
after a flip. A frame that reads its events with `yscr_poll()` skips
the second pump.

GPU time: a `GL_EXT_disjoint_timer_query` around each frame tracked the
GPU work (54 us for a clear, 3067 us p50 with 50 full-window clears) but
added about 140 us to begin and 115 us to flip at p50 through ANGLE,
against a bar of 5 us. So the header has no GPU timer: `_GPU` is always
unknown.

Allocations: no C runtime heap call in 570 frames of an MSVC debug build
(`_CrtSetAllocHook`); with one `malloc` per frame added as a control, the
hook counted 90 of 90.

Two windows as a group, 3 minutes: 10800 flips on each, one late target
on each (the same moment), one drop and three estimated records on the
second. Both windows are on one panel, so their onsets were equal on
10799 of 10800 frames.

### Windows: COMPOSITION against DXGI_FLIP

The Iris Xe laptop. Prediction is the reported onset minus the predicted
onset, for flips the caller did not make late. In a window, "kept on top"
means `HWND_TOPMOST` and the foreground.

| Run | Backend | Frames | Paths | p50 us | p99 us | max us | Dropped | Late target | Early | No statistic |
|---|---|---|---|---|---|---|---|---|---|---|
| window on top, idle, 10 min | COMPOSITION | 36000 | independent 36000 | 0.53 | 2.27 | 8.07 | 12 | 0 | 0 | 0 |
| window on top, patch, 2 min | COMPOSITION | 7200 | independent 7200 | 0.43 | 2.57 | 19.37 | 42 | 1 | 0 | 4 |
| window on top, patch, 1 min, pair 1 | DXGI_FLIP | 3600 | composed 1943, overlay 1560 | (1) | (1) | (1) | 67 | 10 | 15 | 96 |
| same, pair 1 | COMPOSITION | 3600 | independent 3600 | 0.33 | 2.12 | 10.68 | 24 | 0 | 0 | 15 |
| same, pair 2 | DXGI_FLIP | 3600 | composed 1824, overlay 1743 | 0.60 | 5.35 | 16668 | 38 | 9 | 14 | 33 |
| same, pair 2 | COMPOSITION | 3600 | independent 3600 | 0.61 | 2.49 | 4.95 | 5 | 0 | 0 | 0 |
| same, pair 3 | DXGI_FLIP | 3600 | composed 552, overlay 3035 | 0.66 | 4.50 | 16667 | 27 | 1 | 9 | 13 |
| same, pair 3 | COMPOSITION | 3600 | independent 3600 | 0.64 | 2.20 | 4.48 | 0 | 0 | 0 | 0 |
| fullscreen, patch, 2 min (2) | COMPOSITION | 7200 | independent 7200 | 0.54 | 82.07 | 135.88 | 29 | 0 | 0 | 5 |
| fullscreen, patch, 2 min (2) | DXGI_FLIP | 7200 | overlay 7200 | 0.65 | 75.31 | 16668 | 21 | 6 | 4 | 0 |
| fullscreen, patch, 1 min | COMPOSITION | 3600 | independent 3600 | 1.73 | 110.19 | 260.50 | 16 | 0 | 0 | 8 |

(1) A swap-path timeout in this run put the example's prediction table
one frame out of step after it, so the run gives no prediction. The
counts are right.
(2) With an earlier depth rule, while another program was building on
the machine. Both runs ended at depth 1.

The windowed DXGI_FLIP runs moved between the composed and the overlay
path every 5 to 11 s. Each change to the overlay path showed a few flips
a vblank early, at the depth learned on the composed path, and each is
flagged EARLY. Windowed runs not kept on top stayed composed. Why the
path moved was not found. Twice in these runs DXGI's waitable object
freed no slot for 333 ms, and `yscr_begin()` returned
`YSCR_ERR_TIMEOUT`; `screen_flipstats` counts that and goes on.

The fullscreen rows were 30 to 50 times worse at p99 than quiet
fullscreen runs (2.3 us): another program ran load on the laptop. On the
quiet machine both backends are at 2.3 us (see
[Windows: the prediction under load](#windows-the-prediction-under-load)).

Holds and overruns on COMPOSITION:

| Run | Frames | Result |
|---|---|---|
| hold 0 to 4 vblanks, window on top | 3000 | 2979 of 2998 on the vblank asked for, 19 late, 0 early |
| hold 0 to 4 vblanks, fullscreen, 30 s (2) | 1800 | 1800 of 1800 on the vblank asked for |
| overrun 20 ms in 1 of 30, window on top | 1800 | 60 of 60 flagged LATE_TARGET, draw phase charged on 60, 0 missed without a flag; 14 other flips dropped or late |
| overrun 17 ms in 1 of 30, window on top (2) | 900 | 24 of 24 flagged, 0 missed without a flag |

The header's CPU time per frame on COMPOSITION, window on top, 10 min:
`yscr_begin()` without its wait 21.8 us mean and 75.1 us p99, of which
`SDL_PumpEvents()` 11.0 us and the statistics 7.9 us; `yscr_flip_at()`
without the present call 1.8 us. That misses the 20 us bar, as on
DXGI_FLIP, on the two OS calls. The present call (flush, patch,
`SetBuffer`, `SetTargetTime`, `Present`) took 530 to 1230 us mean in the
alternating runs, against 380 to 730 us for DXGI_FLIP's flush, patch and
`Present`.

Allocations, MSVC debug build, window on top: the C runtime heap hook
counted 2 calls in the frame loop, in runs of 270 and of 570 frames, so
they do not repeat per frame. Both came from the debug runtime making its
per-thread data while an OS component on the frame thread raised and
caught a C++ exception (the stacks end in `RtlRaiseException` and
`_CxxFrameHandler3`). DXGI_FLIP had 0 in 570 frames. The control run
with one `malloc` per frame counted 572.

With one frame in flight the next frame waits for the statistic of the
last one, which comes about 0.3 ms after its vblank on independent flip.
In the 10-minute window run the loop used about 99% of the vblanks
(16.85 ms mean frame time).

### Windows: latency

Latency here is from the return of the present call to the onset the
system reports: the start of scanout of the frame's vblank, NOT light.
The panel's own delay to light is not measured (no photodiode). "First
vblank" is the share of frames shown on the first vblank after the
present call returned. `screen_flipstats` takes the return time just
after `yscr_flip_at()` returns, a few us later than the call itself.
The Iris Xe laptop; fullscreen runs: 1 minute each, idle, patch on,
Balanced power plan.

| Power | Backend | Path | Frames | First vblank | p50 ms | p99 ms | max ms |
|---|---|---|---|---|---|---|---|
| AC | DXGI_FLIP | overlay | 3600 | 100% | 15.96 | 16.38 | 16.53 |
| AC | COMPOSITION | independent | 3600 | 100% | 15.63 | 16.19 | 16.39 |
| battery, window on top | DXGI_FLIP | overlay | 7192 | 100% | 16.02 | 16.32 | 16.45 |
| battery, window on top | DXGI_FLIP | composed | 5 | 3 of 5 | 15.68 | 45.39 | 45.39 |
| battery, window on top | COMPOSITION | independent | 7198 | 99.99% | 15.54 | 16.01 | 27.33 |
| battery, window on top | COMPOSITION | overlay | 2 | 0 of 2 | 26.85 | 26.85 | 26.85 |

So on the overlay and independent-flip paths both backends show a frame
on the next vblank after the present, and the time to it is set by when
in the frame the present comes, not by the backend. COMPOSITION's p50 is
0.3 to 0.5 ms lower only because its present call returns later (it
costs more). The composed path costs a vblank more: DXGI_FLIP composed
fullscreen (a window over ours, in a battery run) took 32.61 ms p50, 0 of
251 frames on the first vblank. The windowed runs of the COMPOSITION
table did not record the return time, so they give no latency.

Two fullscreen runs on battery did not hold the foreground: DXGI_FLIP
ran on the composed path with 3349 of 3600 flips without a statistic, and
COMPOSITION had no statistic on any flip (OCCLUDED). What covered the
window was not found. The fullscreen limit for that power state was used
up, so the AC set takes the foreground (`--topmost`).

### Windows: the prediction under load

The fullscreen p99 of 75 to 110 us in the COMPOSITION table was the
machine's load, not the header. The same binaries on the quiet machine,
the Iris Xe laptop, fullscreen, beside a control build:

| Power | Build | Backend | Path | Frames | p50 us | p99 us | max us | Dropped |
|---|---|---|---|---|---|---|---|---|
| AC | control | DXGI_FLIP | overlay | 3600 | 0.39 | 2.32 | 3.65 | 0 |
| AC | header | DXGI_FLIP | overlay | 3600 | 0.48 | 2.33 | 4.15 | 0 |
| AC | header | COMPOSITION | independent | 3600 | 0.45 | 2.36 | 8.36 | 0 |
| battery | control | DXGI_FLIP | overlay | 3600 | 0.51 | 3.13 | 12.85 | 0 |
| not recorded | header | DXGI_FLIP | overlay | 3600 | 0.63 | 3.55 | 25.85 | 0 |
| not recorded | header | COMPOSITION | independent | 3600 | 0.56 | 2.29 | 4.09 | 0 |

The control build is `screen_flipstats.c` with the tier lines taken
out, built on a header without the depth rules of [Depth](#depth) and
on a ysp/rt.h without the P-core steering and the EcoQoS and timer
opt-outs. On AC the three agree to 0.04 us at p99, so neither the depth
rules nor those ysp/rt.h features moved the prediction.

The loaded runs ran beside spinning load threads and throttle probes on
this laptop. Both the vblank time and the prediction come from the OS's
vblank times, so load can move the error only by delaying the vblank
timestamp itself (interrupt and DPC latency under load); that was not
measured separately. The "not recorded" rows ran before the power state
was logged, on the quiet machine.

### Windows: triggers

The Iris Xe laptop, 2026-10-05, the header with the worker on the E-cores and armed
50 us early ([Where the trigger worker runs](#where-the-trigger-worker-runs-the-rule-and-this-machine),
[The trigger tail](#the-trigger-tail)). One trigger per frame, a no-op
callback, the laptop panel, Balanced plan, `power: AC` on every run.
"Over 20" and "over 200" count triggers that fired that many us or more
after their deadline. The numbers with the worker on the P-cores and a
submit per trigger are in "Decisions".

Fullscreen, 3600 frames each:

| Run | Fired - deadline p50 / p99 / max us | Over 20 / over 200 | Wake p99 | trigarm mean us | flip_at mean us | Drops |
|---|---|---|---|---|---|---|
| DXGI_FLIP | 0.46 / 1.66 / 406 | 4 / 1 | 0.56 | 0.94 | 2.56 | 0 |
| DXGI_FLIP, again | 0.45 / 2.55 / 2108 | 11 / 4 | 0.35 | 0.73 | 2.01 | 0 |
| COMPOSITION | 0.47 / 1.76 / 9239 | 6 / 6 | 0.59 | 1.16 | 3.04 | 3 |
| COMPOSITION, again | 0.48 / 1.60 / 703 | 7 / 3 | 0.45 | 0.64 | 1.84 | 5 |

The fullscreen runs used the 6-minute budget. They ran in an hour in
which another program ran GPU pixel tests and Docker Desktop started and
stopped outside the measurement lock, so their tails may carry that
load. They were not repeated in fullscreen.

Window, on a quiet machine (no docker, cl, gcc or gfx test process in
`tasklist` before each run, GPU 3D engine at 0.2%, under the lock),
3600 frames each:

| Run | Fired - deadline p50 / p99 / max us | Over 20 / over 200 | trigarm mean us | flip_at mean us | Drops |
|---|---|---|---|---|---|
| DXGI_FLIP | 0.66 / 3.15 / 4460 | 18 / 8 | 1.46 | 4.34 | 1 |
| DXGI_FLIP | 0.48 / 2.40 / 31268 | 18 / 15 | 1.17 | 3.49 | 1 |
| COMPOSITION on top | 0.46 / 1.08 / 861 | 12 / 2 | 0.62 | 1.71 | 0 |
| COMPOSITION on top | 0.46 / 0.96 / 347 | 6 / 1 | 0.69 | 1.87 | 0 |

An earlier window batch, possibly under the other program's load,
agreed: p99 1.3 to 3.0 us; maxima 0.55 to 43 ms.

The OS tail. examples/rt/jitter.c, 1800 waits of 16.667 ms per spin
window, no display involved, AC, under the lock:

| Placement | Spin 1.2 ms (default): p50 / p99 / max us | Spin 0: p50 / p99 / max us |
|---|---|---|
| E-cores (`start /affinity FF00`) | 0.0 / 0.2 / 2603 | 448 / 902 / 2646 |
| P-cores (default) | 0.0 / 21.2 / 2996 | 377 / 844 / 3689 |
| E-cores, quiet | 0.0 / 0.1 / 32559 | 338 / 663 / 1049 |
| P-cores, quiet | 0.0 / 0.0 / 20.5 | 319 / 634 / 746 |

On the simulated display (no GPU, no window), 7200 triggers on the
E-cores: p99 1.68 us, max 2232 us, 2 over 200 us.

What this says:

- The p99 target (20 us) is met in every run; with the worker on the
  P-cores it was missed in every run, by the vblank DPC.
- The max target (200 us) is missed in every run, also with the worker
  on the P-cores. The waits that make it are rare (1 to 15 a minute; 1 to
  22 on the P-cores) and come from the OS: rt_jitter without a display,
  on the same cores and the same spin window, woke 2.6 ms and 32.6 ms
  late in two of four runs. A wider spin window covers a late timer
  (spin 0 shows the timer alone up to 3.7 ms late), not a thread kept off
  its CPU, at the cost of a spinning core.
- The E-cores carry their own rare stall: the 32.6 ms rt_jitter wake and
  the 31 and 43 ms trigger waits were on E-cores. P-cores had stalls of
  12 to 48 ms in the pinned and default runs. The data do not show which
  placement has fewer such stalls; they do show the E-cores remove the
  DPC tail. `trigger_cpu = -1` puts the worker back on the P-cores.
- begin() cost the frame thread 16 to 32 us mean in some runs, against
  14 to 24 us with the worker on the P-cores, in runs minutes apart; with
  the worker pinned to E-core 10 and on the P-cores in the same minutes it
  was the same, and lock waits were at most 2.1 us, so the difference is
  not the header's; whether the DPC moved to the frame thread's CPU was
  not measured.
- COMPOSITION fullscreen dropped 3 and 5 frames a minute (0 with the
  worker on the P-cores), in the window of possible outside load; in the
  quiet window batch the runs dropped 0 and 0. Not resolved with these
  few runs.

### Windows: AUTO's 10-minute runs

The Iris Xe laptop, 10 minutes each (36000 frames), idle, no holds, kept
on top, AC, the depth from the path, the console display on and the
session unlocked from start to end, one after the other in one quiet
session, 2026-10-09. Prediction is the reported onset minus the
predicted one, for frames not late and not dropped. "Present call" is
the `yscr.present` zone (flush, patch and the present).

| Run | Backend | Paths | Prediction p50 / p99 / max, us | Dropped | Early | Late targets | Tier 1 / 2 / 3 | Present call mean / p99, us | Path changes after the first report | Depth changes after open |
|---|---|---|---|---|---|---|---|---|---|---|
| fullscreen | DXGI_FLIP | overlay 36000 | 0.62 / 1.88 / 14.05 | 0 | 0 | 0 | 36000 / 0 / 0 | 222 / 603 | 0 | 0 |
| fullscreen | COMPOSITION | independent 35998, none 2 | 0.62 / 1.92 / 4849.6 | 0 | 0 | 0 | 35998 / 0 / 2 | 463 / 1286 | 0 | 0 |
| window 800 x 600 | DXGI_FLIP | overlay 35991, composed 6, none 3 | 0.67 / 1.78 / 16666.8 | 1 | 4 | 0 | 35991 / 6 / 3 | 218 / 587 | 1 | 1 |
| window 800 x 600 | COMPOSITION | independent 35998, overlay 2 | 0.68 / 1.82 / 23.25 | 1 | 0 | 0 | 35998 / 0 / 2 | 464 / 1195 | 3 | 4 |

- Every record worse than tier 1, every early flip and every path change
  is in the first 10 frames of its run. COMPOSITION's 2 fullscreen
  records with no statistic are frames 0 and 1, while another window
  covered ours (the example takes the foreground after open); DXGI_FLIP
  gets statistics for a covered window, COMPOSITION does not.
  COMPOSITION's 4.85 ms maximum is one frame of 35998.
- The p99 differs by 0.04 us, as much as two runs of one backend do
  ([Windows: the prediction under load](#windows-the-prediction-under-load)).
- The present call costs COMPOSITION twice as much: 463 against 222 us
  mean, 1.2 to 1.3 ms against 0.6 ms at p99.

The DXGI_FLIP window run was made without the early-flip rule of
[Depth from the path](#depth-from-the-path); its 4 early flips are the
window's move to the overlay at the start.

### Windows: held frames under stress

The runs of [Held frames a vblank early](#held-frames-a-vblank-early)
with the depth from the path, without its early-flip rule (the windowed
DXGI_FLIP runs with it are in
[Early flips lower the depth (DXGI_FLIP)](#early-flips-lower-the-depth-dxgi_flip)),
the same probe build with
the scanout source, on the Iris Xe laptop, 2026-10-09. "Early" is by the scanout's
own vblanks (D3DKMTGetScanLine) on DXGI_FLIP and by the records on
COMPOSITION, whose present waits for its target. "Window" is 800 x 600
kept on top.

| Run | Backend | Frames | On the vblank asked | Early | Dropped | Off-grid (tier 2) | Depth changes after open |
|---|---|---|---|---|---|---|---|
| holds, idle | DXGI_FLIP | 1200 | 1200 | 0 | 0 | 171 | 0 |
| holds, window | DXGI_FLIP | 1200 | 1195 | 4 | 0 | 265 | 1 |
| holds, load, overruns, heavy frames | DXGI_FLIP | 3600 | 3537 | 1 | 43 | 186 | 1 |
| same, window | DXGI_FLIP | 3600 | 3534 | 4 | 42 | 120 | 1 |
| holds, idle | COMPOSITION | 1200 | 1198 of 1198 | 0 | 0 | 65 | 0 |
| holds, load, overruns, heavy frames | COMPOSITION | 3600 | 3563 | 0 | 17 | 64 | 0 |
| holds, window | COMPOSITION | 1200 | 1199 | 0 | 1 | 16 | 4 |
| holds, load, overruns, heavy frames, window | COMPOSITION | 3600 | 3565 | 0 | 16 | 0 | 4 |

- Every early flip is in the first 6 frames, while the window moves from
  the composed path to the overlay (open's path change). One record in
  the windowed DXGI stress run was flagged EARLY on an off-grid DXGI time
  where the scanout shows it on time.
- Every depth change after open is a path change at the start (DXGI:
  composed to overlay; COMPOSITION in a window: independent flip to
  overlay and back, twice).
- The off-grid records on COMPOSITION fullscreen are frames 3 to 66. The
  window was covered at open in these runs (the program takes the
  foreground after open), the first 2 statistics did not come, and the
  displayed times that followed were 4.7 ms after the scanout's vblank,
  coming back to it over about 3 s. The header flagged them; see
  [No OS time at open](#no-os-time-at-open).

### Windows: settling at open

The same probe with the settling rule (the log hooks copied into it
again), the same loop, the Iris Xe laptop, 2026-10-09. 20 opens in front
and 5 covered per configuration, interleaved. "After open" counts the
caller's records and the ring's path and depth records from the end of
`yscr_open()` to 5 s later. Open without settling is a row in
"Decisions".

| Configuration | `yscr_open()` in front, ms, median / p95 / max | Settled | After open: records early, late, estimated or off the grid | Path and depth changes after open |
|---|---|---|---|---|
| DXGI_FLIP fullscreen | 562 / 664 / 684 | 20 of 20, 24 presents | 0 of 6020 | 0 |
| DXGI_FLIP window | 2508 / 2515 / 2516 | 20 of 20, 128 to 139 presents | 0 of 6020 | 0 |
| COMPOSITION fullscreen | 673 / 826 / 845 | 20 of 20, 25 presents | 0 of 6020 | 0 |
| COMPOSITION window | 2508 / 2516 / 2516 | 20 of 20, 127 to 143 presents | 0 of 6020 | 0 |
| AUTO fullscreen | 671 / 755 / 791 | 20 of 20, 25 presents | 0 of 6020 | 0 |

Covered at open (started from the background; the window came to the
front only after `yscr_open()` returned):

| Configuration | Result |
|---|---|
| DXGI_FLIP fullscreen | 5 of 5 failed: "statistics", no flip had a statistic in 3 s |
| COMPOSITION and AUTO fullscreen | 8 of 8 covered opens failed: "statistics"; the 2 opens that were in front settled at 0.65 s |
| DXGI_FLIP window | 5 of 5 settled at 2.5 s (DXGI reports a covered window); when the window came to the front, 1 path and 1 depth change and 2 bad records per open |
| COMPOSITION window | 4 of 4 covered opens reached the 4 s cap (WARN, "statistics") and opened |

So a fullscreen program that starts with its window covered fails
`yscr_open()` with an error that names the missing statistics and asks
whether the window is covered. Without settling it opened and gave
seconds of onsets off the grid (COMPOSITION) or without statistics. A
program started by a person from a terminal in front gets the
foreground; a scheduler, a remote shell or a test runner does not. Such a
launcher can give it with one input event and
`AllowSetForegroundWindow(ASFW_ANY)` before it starts the program, as
the examples with `--topmost` do for themselves; or set
`YSP_SETTLE=warn`. The header forces the foreground of a fullscreen
screen by default ([The foreground](#the-foreground)).

### Windows: compiles during settling

10 opens per row, interleaved; "one after the other" is `yscr_open()` then
`ygfx_open()`; "hook" is `ygfx_open_start()` in `desc.on_context`. Warm
cache: the folder a cold open filled. ms from the `yscr_open()` call,
median (range):

| Configuration | Cache | Settled at, one after the other | Settled at, hook | gfx ready, one after the other | gfx ready, hook |
|---|---|---|---|---|---|
| COMPOSITION fullscreen | cold | 782 (743 to 870) | 798 (760 to 844) | 3852 (3794 to 3971) | 3468 (3335 to 3636) |
| COMPOSITION fullscreen | warm | 781 (741 to 876) | 781 (762 to 828) | 805 (759 to 905) | 781 (762 to 828) |
| COMPOSITION window | cold | 2525 (2519 to 2527) | 2520 (2516 to 2532) | 5374 (5184 to 5614) | 3405 (3266 to 3588) |
| COMPOSITION window | warm | 2521 (2517 to 2530) | 2520 (2517 to 2530) | 2546 (2540 to 2554) | 2520 (2517 to 2530) |
| DXGI_FLIP fullscreen | cold | 708 (652 to 756) | 664 (653 to 750) | 3887 (3629 to 4145) | 3459 (3241 to 3626) |
| DXGI_FLIP fullscreen | warm | 695 (641 to 813) | 666 (648 to 741) | 717 (671 to 853) | 666 (648 to 741) |
| DXGI_FLIP window | cold | 2527 (2518 to 2532) | 2526 (2517 to 2530) | 5396 (5263 to 5609) | 3407 (3301 to 3685) |
| DXGI_FLIP window | warm | 2528 (2523 to 2532) | 2524 (2517 to 2532) | 2553 (2549 to 2560) | 2524 (2517 to 2532) |

- Settling: 160 of 160 settled. The presents per open were the same with
  and without the compiles (fullscreen 25 on COMPOSITION and 24 on
  DXGI_FLIP in every open; windows 126 to 138), so were the clean flips in
  a row at the end (16 and 14 fullscreen; 115 to 125 in a window), the
  path and the depth (one per configuration, depth 1). The spread's SD at
  the end: at most 11.3 us one after the other and 25.1 us with the
  compiles (1 DXGI_FLIP fullscreen open; the next largest 16.7 us); the
  limit is 50 us.
- Cold cache: the compiles take 3.1 s on battery, so in a window they end
  0.9 s after the 2.5 s minimum (2.0 s gained) and fullscreen 0.4 s is
  hidden. On AC (below) they end within 0.04 s of the minimum.
- Warm cache: the 14 loads (16 to 40 ms) run in the hook, before the
  warm-up; `ygfx_open()` then returns at once. 24 to 51 ms gained.
- `ygfx_prime()` after it: 49 to 107 ms in every condition.
- After the open: frame 0 was dropped (one vblank late) in 3 of 80 hook
  opens and 8 of 80 opens one after the other, on both backends, with a
  cold and a warm cache; these 11 were the only bad records of 28640.
  Not studied further here.

On AC (the laptop was plugged in later the same morning), cold cache, 5
opens per row, interleaved, the same probe:

| Configuration | Settled at, one after the other | Settled at, hook | gfx ready, one after the other | gfx ready, hook |
|---|---|---|---|---|
| COMPOSITION fullscreen | 662 (651 to 696) | 680 (668 to 685) | 2908 (2901 to 3257) | 2466 (2447 to 2638) |
| COMPOSITION window | 2524 (2516 to 2525) | 2528 (2517 to 2531) | 4832 (4712 to 5027) | 2567 (2561 to 2572) |
| DXGI_FLIP fullscreen | 570 (550 to 610) | 568 (564 to 584) | 2865 (2774 to 2989) | 2459 (2383 to 2619) |
| DXGI_FLIP window | 2527 (2522 to 2532) | 2528 (2520 to 2532) | 4787 (4733 to 4815) | 2567 (2561 to 2572) |

All 40 settled, with the same presents per configuration (24 or 25
fullscreen, 135 to 143 in a window). After the open: frame 0 dropped or
late in 1 hook open and 2 opens one after the other; in 1 DXGI_FLIP window
open one after the other, frames 0 to 16 were off the grid (tier 2) after
the 2.3 s without a present. With the hook, a window's `ygfx_open()`
returns 34 to 52 ms after `yscr_open()`, so that gap is gone.

### Windows: the window thread against OFF

The harness is [tests/probe/screen_winthread/](../tests/probe/screen_winthread/)
(its README says how to build, run and make these tables): the
window-thread probe's `probe_c`, abi3 module for CPython 3.12.11 and MEX
file, built against this header in place of the probe's copy, with
`desc.window_thread` from `YSCR_WINDOW_THREAD` in the environment, so
each comparison is one binary per host; static SDL3 3.4.0 (MSVC 19.51
`/MD` for C, Python and MATLAB; Octave 10.1's MinGW gcc 14.2 for
Octave). The laptop and panel of the top of this note (Iris Xe, 1920 x
1200 at 60.0008 Hz, one display), AUTO backend (COMPOSITION in every
run), AC (the battery status read 2 at the start and end of the series),
the Balanced plan. Every run went through `psy-guard.sh time`, one at a
time; other builds ran between runs. No photodiode: every tier is the
record's. The scene is the av probe's: N stimuli, one parameter set and
one draw each per frame. OFF ran first in each pair.

**The frame loop, 10 minutes per run** (2026-10-26 21:55 to 2026-10-27
02:39, and the four reruns of 05:11 to 05:53). Columns as in
`docs/winthread_probe.md` section 3.1.

| Host | N | Window | Design | Frames | Missed (vblanks) | Late target | Occluded | Residual us p50 / p99 | Work ms p50 / p99 / max | Path, tier | Window thread CPU |
|---|---|---|---|---|---|---|---|---|---|---|---|
| C | 10 | fullscreen | OFF | 36002 | 0 (0) | 0 | 0 | 0.7 / 2.5 | 0.24 / 0.61 / 1.0 | independent 36002; t1 36002 | - |
| C | 10 | fullscreen | ON | 36002 | 0 (0) | 0 | 0 | 0.8 / 2.1 | 0.21 / 0.59 / 2.2 | independent 36002; t1 36002 | 266 ms in 600 s |
| C | 100 | fullscreen | OFF | 35929 | 16 (20) | 0 | 18 | 0.7 / 60.1 | 0.47 / 1.69 / 2.8 | independent 35926, overlay 3; t1 35906, t2 2, t3 21 | - |
| C | 100 | fullscreen | ON | 36001 | 1 (1) | 0 | 0 | 0.7 / 25.5 | 0.42 / 1.33 / 3.3 | independent 36001; t1 36001 | 297 ms in 600 s |
| C | 10 | 1280 x 720 | OFF | 36002 | 0 (0) | 0 | 0 | 0.7 / 1.9 | 0.20 / 0.53 / 1.3 | independent 36002; t1 36002 | - |
| C | 10 | 1280 x 720 | ON | 36001 | 1 (1) | 0 | 0 | 0.7 / 2.2 | 0.23 / 0.59 / 2.4 | independent 36001; t1 36001 | 359 ms in 600 s |
| C | 100 | 1280 x 720 | OFF | 36000 | 2 (2) | 0 | 0 | 0.7 / 2.2 | 0.49 / 1.55 / 3.1 | independent 36000; t1 36000 | - |
| C | 100 | 1280 x 720 | ON | 36002 | 0 (0) | 0 | 0 | 0.7 / 2.5 | 0.66 / 1.79 / 3.4 | independent 36002; t1 36002 | 484 ms in 600 s |
| Python 3.12 | 10 | fullscreen | OFF | 35998 | 1 (1) | 0 | 1 | 0.7 / 2.2 | 0.28 / 0.71 / 2.3 | independent 35998; t1 35997, t3 1 | - |
| Python 3.12 | 10 | fullscreen | ON | 36003 | 0 (0) | 0 | 0 | 1.0 / 86.3 | 0.28 / 0.74 / 1.3 | independent 36003; t1 35995, t2 8 | 406 ms in 600 s |
| Python 3.12 | 100 | fullscreen | OFF | 36000 | 3 (3) | 0 | 0 | 0.7 / 2.0 | 0.73 / 2.34 / 6.0 | independent 36000; t1 36000 | - |
| Python 3.12 | 100 | fullscreen | ON | 35939 | 44 (64) | 0 | 0 | 0.6 / 2.2 | 0.77 / 2.38 / 3.6 | independent 35939; t1 35939 | 469 ms in 600 s |
| Python 3.12 | 10 | 1280 x 720 | OFF | 36000 | 2 (2) | 0 | 0 | 0.6 / 2.1 | 0.29 / 0.75 / 2.1 | independent 36000; t1 36000 | - |
| Python 3.12 | 10 | 1280 x 720 | ON | 35999 | 3 (3) | 0 | 0 | 0.7 / 2.1 | 0.29 / 0.74 / 2.5 | independent 35999; t1 35999 | 391 ms in 600 s |
| Python 3.12 | 100 | 1280 x 720 | OFF | 36002 | 0 (0) | 0 | 0 | 0.8 / 2.4 | 1.24 / 2.67 / 5.1 | independent 36002; t1 36002 | - |
| Python 3.12 | 100 | 1280 x 720 | ON | 36002 | 0 (0) | 1 | 0 | 0.7 / 2.4 | 1.29 / 2.65 / 5.7 | independent 36002; t1 36002 | 531 ms in 600 s |
| MATLAB R2023a | 10 | fullscreen | OFF | 36002 | 0 (0) | 0 | 0 | 1.0 / 95.8 | 0.51 / 1.00 / 5.8 | independent 36002; t1 35990, t2 12 | - |
| MATLAB R2023a | 10 | fullscreen | ON | 36002 | 0 (0) | 1 | 0 | 1.2 / 104.2 | 0.50 / 0.99 / 3.2 | independent 36002; t1 35979, t2 23 | - |
| Octave 10.1 | 10 | fullscreen | OFF | 36002 | 0 (0) | 1 | 0 | 1.4 / 106.1 | 0.79 / 1.59 / 3.4 | independent 36002; t1 35944, t2 58 | - |
| Octave 10.1 | 10 | fullscreen | ON | 36002 | 0 (0) | 0 | 0 | 1.2 / 104.1 | 0.84 / 1.60 / 4.4 | independent 36002; t1 35973, t2 29 | - |

Reruns of the fullscreen N = 100 pairs: the first C OFF run had 18
OCCLUDED records (another window over ours for a while) and the first
Python ON run 37 of its 44 misses between 529 and 578 s, with the work per
frame up from 0.8 to 1.2 to 1.7 ms in the same stretch (the machine, not
the screen). Again, 05:11 to 05:53:

| C | 100 | fullscreen | OFF | 36001 | 1 (1) | 0 | 0 | 1.2 / 103.7 | 0.68 / 1.57 / 2.8 | independent 36001; t1 35962, t2 39 | - |
| C | 100 | fullscreen | ON | 36003 | 0 (0) | 0 | 0 | 1.0 / 95.2 | 0.77 / 1.58 / 2.8 | independent 36003; t1 35972, t2 31 | - |
| Python 3.12 | 100 | fullscreen | OFF | 36002 | 0 (0) | 0 | 0 | 0.9 / 88.0 | 1.22 / 2.61 / 7.1 | independent 36002; t1 35978, t2 24 | - |
| Python 3.12 | 100 | fullscreen | ON | 36001 | 1 (1) | 1 | 0 | 1.3 / 108.0 | 1.33 / 2.63 / 5.4 | independent 36001; t1 35954, t2 47 | - |

(Window thread CPU in the reruns: 328 and 344 ms in 600 s.) Reading the
tables: no difference follows the design. Away from the two disturbed
runs, 0 to 3 missed frames per 36,000 in either design; residual p99 2 to
2.5 us in a window and 2 to 108 us fullscreen in both (the fullscreen
tails are the grid-jitter stretches the probe described); every frame on
independent flip; the host's work per frame within 0.2 ms at p50 and p99
between the designs of a pair. MATLAB and Octave, 10 minutes each: no
missed frame in either design. The window thread used 0.27 to 0.53 s of
CPU in 600 s.

**Idle gaps with no pump** (2026-10-27 03:24 to 04:57): 120
frames, then no call for the gap (C `Sleep()`, Python `time.sleep()`),
then 120 frames; N = 10; a thread polled `IsHungAppWindow()` and the
foreground every 50 ms. "Bad" frames are those before the first 10 in a
row with tier 1, no drop and no flag.

| Gap | Window | Host | OFF: hung, ghost | OFF: frame 120; bad frames | ON: hung, ghost | ON: frame 120; bad frames |
|---|---|---|---|---|---|---|
| 5 s | fullscreen | C | 4.21 s, 4.26 s | frame 120: drop 1, overlay, tier 3, flags 0x100; bad 3 (133 ms), max begin wait 81.1 ms, flags 0x10a, drops 1 | never, never | frame 120: drop 0, independent, tier 1, flags 0x4; bad 1 (17 ms), max begin wait 0.1 ms, flags 0x4, drops 0 |
| 5 s | fullscreen | Python | 4.26 s, 4.31 s | frame 120: drop 1, overlay, tier 3, flags 0x100; bad 3 (133 ms), max begin wait 80.1 ms, flags 0x10a, drops 1 | never, never | frame 120: drop 0, independent, tier 1, flags 0x0; bad 0 (0 ms), max begin wait 0.0 ms, flags 0x0, drops 0 |
| 5 s | 1280 x 720 | C | 4.05 s, 4.10 s | frame 120: drop 1, overlay, tier 3, flags 0x100; bad 2 (50 ms), max begin wait 14.2 ms, flags 0x100, drops 1 | never, never | frame 120: drop 0, independent, tier 1, flags 0x0; bad 0 (0 ms), max begin wait 0.0 ms, flags 0x0, drops 0 |
| 5 s | 1280 x 720 | Python | 4.46 s, 4.51 s | frame 120: drop 1, overlay, tier 3, flags 0x100; bad 3 (67 ms), max begin wait 16.7 ms, flags 0x100, drops 1 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 15.8 ms, flags 0x10, drops 0 |
| 10 s | fullscreen | C | 4.30 s, 4.36 s | frame 120: drop 1, overlay, tier 3, flags 0x100; bad 3 (133 ms), max begin wait 80.0 ms, flags 0x10a, drops 1 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 16.3 ms, flags 0x10, drops 0 |
| 10 s | fullscreen | Python | 4.26 s, 4.31 s | frame 120: drop 0, composed, tier 3, flags 0xe; bad 19 (467 ms), max begin wait 83.0 ms, flags 0x1e, drops 0 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 16.8 ms, flags 0x10, drops 0 |
| 10 s | 1280 x 720 | C | 4.04 s, 4.09 s | frame 120: drop 1, overlay, tier 3, flags 0x100; bad 3 (67 ms), max begin wait 17.7 ms, flags 0x100, drops 1 | never, never | frame 120: drop 0, independent, tier 1, flags 0x0; bad 0 (0 ms), max begin wait 0.0 ms, flags 0x0, drops 0 |
| 10 s | 1280 x 720 | Python | 4.21 s, 4.26 s | frame 120: drop 1, overlay, tier 3, flags 0x110; bad 10 (183 ms), max begin wait 30.9 ms, flags 0x110, drops 1 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 16.4 ms, flags 0x10, drops 0 |
| 30 s | fullscreen | C | 4.31 s, 4.36 s | frame 120: drop 1, overlay, tier 3, flags 0x110; bad 19 (467 ms), max begin wait 81.8 ms, flags 0x11a, drops 1 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 16.5 ms, flags 0x10, drops 0 |
| 30 s | fullscreen | Python | 4.31 s, 4.36 s | frame 120: drop 0, composed, tier 3, flags 0xa; bad 19 (450 ms), max begin wait 81.5 ms, flags 0x1a, drops 0 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 16.2 ms, flags 0x10, drops 0 |
| 30 s | 1280 x 720 | C | 4.46 s, 4.51 s | frame 120: drop 1, overlay, tier 3, flags 0x110; bad 15 (267 ms), max begin wait 29.9 ms, flags 0x110, drops 1 | never, never | frame 120: drop 1, independent, tier 2, flags 0x10; bad 17 (300 ms), max begin wait 17.0 ms, flags 0x10, drops 1 |
| 30 s | 1280 x 720 | Python | 4.41 s, 4.46 s | frame 120: drop 1, overlay, tier 3, flags 0x114; bad 16 (300 ms), max begin wait 28.7 ms, flags 0x114, drops 1 | never, never | frame 120: drop 0, independent, tier 2, flags 0x10; bad 17 (283 ms), max begin wait 16.5 ms, flags 0x10, drops 0 |

With the thread OFF every window was marked hung after 4.04 to 4.46 s
and a ghost took the foreground 50 ms later; the first frame after the
gap dropped a vblank or went composed at tier 3, and `begin()` waited up
to 82 ms. With the thread ON: never hung, no ghost, the first frame on
independent flip with no drop (one 30 s window run dropped one vblank).
The 17 bad frames ON after gaps of 10 s and more are GRID_UNSTABLE only:
these runs were made without the anchor after a gap ([The grid after a
gap](#the-grid-after-a-gap)).

**MATLAB R2023a and Octave 10.1** (MEX, static SDL3; `pause(30)` with no
pump):

| Case | MATLAB OFF | MATLAB ON | Octave OFF | Octave ON |
|---|---|---|---|---|
| hung, ghost (fullscreen; window) | never; never | never; never | 4.21 s, 4.26 s; 4.41 s, 4.46 s | never; never |
| frame 120, fullscreen | dropped 1, independent, GRID_UNSTABLE | on time, independent, GRID_UNSTABLE | composed, tier 3, `begin()` waits up to 82 ms | on time, independent, GRID_UNSTABLE |
| frame 120, window | dropped 1, independent | on time, independent | 2 dropped, overlay, tier 3 | on time, independent |
| Shift+Esc in frames | | QUIT, 0x1 | | QUIT, 0x1 |
| 3 presses during `pause(10)` | | lives; minimized; release 8.1 ms; next `begin()` 0x21, 3 presses | | lives; minimized; release 10.7 ms; 0x21, 3 presses |
| open, 1 s of frames, close, 3 times in one session | | done, exit 0 | | done, exit 0 |

MATLAB's `pause` pumps its main thread, so OFF did not hang there either
(as the av probe found). C and Python with the thread ON: Shift+Esc in
frames gave QUIT 0x1 with 1 press in both designs; 3 presses while the host
slept 10 s released the display (8.7 and 9.5 ms) and the next `begin()`
returned 0x21 with 3 presses.

**Input and the command cost** (C, fullscreen, ON): 50 keys by scan
code while the frame thread spun on `yscr_poll()`: available 0.48 ms
after `SendInput()` at p50 and 0.90 ms at p99, stamped 0.48 and 0.89 ms;
an empty window call: 6.3 us median, 30 us max over 1000.

### Windows: the grid after a gap

`gapdiag` again, on the Iris Xe laptop: 2 s of frames, then the gap, then
120 frames; fullscreen unless stated; 2026-10-27, through the timing
guard, AC. The runs that extrapolated the fitted period across the gap
are evidence in "Decisions".

| Backend | Window | Gap s | Window thread | Period before the gap, ppm | First OS time after the gap, us off the grid | GRID_UNSTABLE records after | Largest onset error, us | Gap anchors (move) |
|---|---|---|---|---|---|---|---|---|
| COMPOSITION | fullscreen | 5 | OFF | +41.04 | -0 | 0 | 0 | 1 (334 us) |
| COMPOSITION | fullscreen | 5 | ON | +24.96 | -0 | 0 | 0 | 1 (227 us) |
| COMPOSITION | fullscreen | 10 | OFF | +18.66 | -1 | 0 | 0 | 1 (201 us) |
| COMPOSITION | fullscreen | 10 | ON | +21.98 | -1 | 0 | 0 | 1 (220 us) |
| COMPOSITION | fullscreen | 30 | OFF | +28.44 | -0 | 0 | 0 | 1 (895 us) |
| COMPOSITION | fullscreen | 30 | ON | +15.64 | -1 | 0 | 0 | 1 (480 us) |
| COMPOSITION | fullscreen | 30 (again) | ON | +22.28 | 2 | 0 | 0 | 1 (726 us) |
| COMPOSITION | fullscreen | 60 | OFF | +16.02 | -0 | 0 | 0 | 1 (1036 us) |
| COMPOSITION | fullscreen | 60 | ON | +15.04 | 0 | 0 | 0 | 1 (991 us) |
| COMPOSITION | 1280 x 720 | 30 | ON | +5.93 | -0 | 0 | 0 | 1 (208 us) |
| DXGI_FLIP | fullscreen | 5 | OFF | +19.35 | 1 | 0 | 0 | 1 (125 us) |
| DXGI_FLIP | fullscreen | 5 | ON | +15.85 | 1 | 0 | 0 | 1 (89 us) |
| DXGI_FLIP | fullscreen | 10 | OFF | +13.10 | -1 | 0 | 0 | 1 (153 us) |
| DXGI_FLIP | fullscreen | 10 | ON | +28.78 | 0 | 0 | 0 | 1 (286 us) |
| DXGI_FLIP | fullscreen | 30 | OFF | +12.04 | 1 | 0 | 0 | 1 (412 us) |
| DXGI_FLIP | fullscreen | 30 | ON | +25.86 | -0 | 0 | 0 | 1 (766 us) |
| DXGI_FLIP | fullscreen | 30 (again) | ON | +30.89 | -1 | 0 | 0 | 1 (968 us) |
| DXGI_FLIP | fullscreen | 60 | OFF | +29.49 | -1 | 0 | 0 | 1 (1864 us) |
| DXGI_FLIP | fullscreen | 60 | ON | +23.58 | -2 | 0 | 0 | 1 (1431 us) |
| DXGI_FLIP | 1280 x 720 | 30 | ON | +8.61 | 1 | 0 | 0 | 1 (282 us) |

No GRID_UNSTABLE record after the gap in 20 of 20 runs; the first OS
time after the gap 0 to 2 us off the grid; DWM's time moved the grid 89
us to 1.86 ms. Without the anchor, 17 GRID_UNSTABLE records followed the
gap in 29 of 40 runs, each run whose drift passed 167 us (3 of 8 at 5 s,
6 of 8 at 10 s, 12 of 16 at 30 s, 8 of 8 at 60 s), with onsets up to 1.98
ms late.

### Windows: the next screen's raise

All runs on the Iris Xe laptop, AC, through the timing guard. Only runs
whose first screen got the foreground count: the process has the right
only when a program in front started it and no input went to another
program since. Some runs came from the shell of the tool, which had it;
the others from a launcher (not in the repository) that took the
foreground and then started the program, as a terminal in front does. C:
`seq.c` (three 1280 x 720 windows, 120 frames each) and `fgdbg.c` (four,
60 frames each). Python: the ysp-vis repro (three 1280 x 720 windows with
a gfx, 120 frames each), CPython 3.14.3. The runs without the right kept
at close are in "Decisions".

| Program | Window thread | Runs | Screens 2 and later |
|---|---|---|---|
| C | ON | 3 | granted in 8 of 8; no OCCLUDED record |
| C | OFF | 2 | granted in 5 of 5 (13 of 59 records OCCLUDED in one screen, which lost the foreground to another program's window during the run) |
| Python | ON | 3 | granted in 6 of 6; no PATH_UNKNOWN record |
| Python | OFF | 6 | granted in 8 of 12; refused, with no PATH_UNKNOWN record, in the other 4 (2 runs) |

The two Python runs with OFF and refusals ran while other window tests
ran outside the guard; the three later runs, two from the launcher and
one from the shell, and one before them were granted in every screen.
The C runs with OFF do not show it.

In MATLAB R2023a (`test_mex_vis_window.m`, from the launcher) the second
window got `foreground=granted` and its records path 3, tier 1.
Fullscreen, screens 2 and 3 were `granted`; without the right kept at
close they were `forced`, the records good.

### Linux X11: the frame loop

The Linux desktop (i5-14500, RX 6600, Debian 12; the machine of
[Linux X11: GLX_OML](#linux-x11-glx_oml)), `examples/screen/flipstats.c
--backend glx`, one run at a time, nothing else on the machine. These
runs, and the GLX_OML timing numbers that have no date of their own,
ran on the backend's code without settling, the foreground, the
messages, the web backend, the window thread and macOS in the header.
No timing run was repeated with them; `test_screen_glx` passed with
them.

| Run | Frames | Path | Late target | Dropped | Early | Estimated | Prediction p50 / p99 / max, us |
|---|---|---|---|---|---|---|---|
| fullscreen, patch, idle | 3600 | flip 3600 | 0 | 0 | 0 | 0 | 0.15 / 2.15 / 17.15 |
| fullscreen, patch, 20 spinning threads | 3600 | flip 3600 | 0 | 0 | 0 | 0 | 0.15 / 1.16 / 16.15 |
| fullscreen, patch, `--miss 300` | 3600 | flip 3600 | 0 | 0 | 0 | 0 | 0.15 / 1.85 / 17.15 |
| fullscreen, `--hold` (0 to 4 vblanks ahead) | 600 | flip 600 | 0 | 0 | 0 | 0 | 600 of 600 on the vblank asked for |
| fullscreen, `--overrun 20` | 600 | flip 600 | 17 | 0 | 0 | 0 | 0.15 / 2.15 / 2.86 |
| 800 x 600 window | 600 | copy 600 | 0 | 0 | 0 | 0 | 0.15 / 2.86 / 3.15 |

- Every flip of the fullscreen runs is tier 1; every copy of the window
  run is tier 2.
- The 17 overruns of 20 ms were all flagged LATE_TARGET and charged to
  the draw phase; no other frame was late.
- `--miss 300` adds 1500 clears to 3 frames in 300. That was not enough
  to make this GPU miss a vblank, so no frame dropped, and the path that
  raises the depth after misses did not run.
- The header's own CPU time per frame (idle run): `yscr_begin()` without
  its wait 4.5 us p50, 14.8 us p99; `yscr_flip_at()` without the swap
  call 5.5 us p50, 17.0 us p99. The swap call itself
  (`glXSwapBuffersMscOML`) took 36 us p50.
- The present return to onset was 17.0 ms p50: one frame in flight, the
  record of a flip completes as its vblank begins, and the next frame is
  planned for the vblank after. flipstats' "on the first vblank after
  the return" counted 1 of 3600 idle: the event of the flip that just
  completed comes about 0.4 ms before that flip's UST, the next present
  returns within that time, so the UST of the flip already on the screen
  counts as the first vblank after the return. Under load the frame
  thread woke later, after that UST, in 21.9% of frames.

### Bindings: the minimal frame for 10 minutes

The laptop of [av_probe.md](av_probe.md) (i7-1360P, Iris Xe, internal
panel 1920 x 1200 at 60 Hz, Windows 11 26200), AUTO (COMPOSITION),
fullscreen, ANGLE 2.1.25848 from the wheel or the MEX directory, static
SDL3 3.4.0; every run through the timing guard; no photodiode, so every
tier is the record's. Each frame: begin, gfx begin, one rect, gfx end,
flip, and the frame's records kept as a script keeps its data
(`tests/probe/vis/`). Work is the DRAW phase: from the return of
`yscr_begin()` to the call of `yscr_flip()`, everything the host does in
the frame through the binding. 2026-10-27, 07:34 to 08:30.

| Host | Records | Missed (vblanks) | Late target | Occluded | Residual us p50 / p99 | Work ms p50 / p99 / max | Work > 8 ms | Path; tier |
|---|---|---|---|---|---|---|---|---|
| Python 3.12, AC | 36001 | 0 (0) | 1 | 0 | 3.9 / 116.4 | 0.25 / 0.57 / 4.78 | 0 | independent 36001; t1 35940, t2 61 |
| Python 3.12, battery, final build | 35997 | 2 (3) | 2 | 0 | 0.8 / 79.7 | 0.24 / 0.69 / 22.42 | 1 | independent 35997; t1 35986, t2 11 |
| MATLAB R2023a, AC | 36001 | 1 (1) | 0 | 0 | 2.0 / 113.0 | 0.49 / 1.01 / 6.25 | 0 | independent 36001; t1 35951, t2 50 |
| Octave 10.1, AC | 36002 | 0 (0) | 0 | 0 | 0.8 / 85.1 | 0.98 / 1.92 / 5.36 | 0 | independent 36002; t1 35988, t2 14 |

- **Against the probe** (av_probe.md, fullscreen, N = 1: work p50 / p99
  0.14 to 0.24 / 0.31 to 0.58 ms in Python 3.12, 0.24 / 0.57 ms in MATLAB,
  0.45 / 1.15 ms in Octave): Python's work is the probe's, MATLAB's and
  Octave's about twice it, all under 2 ms at p99 against a 16.7 ms frame.
  The difference is the frame the binding returned in these runs: a
  struct with its records (`done` and `last`), where the probe returned
  two numbers (MATLAB and Octave return the frame without its records by
  default; see [The frame in MATLAB and Octave](#the-frame-in-matlab-and-octave)).
  Measured per call on the simulated display (battery, guard): a record
  costs 0.35 us more than a bare call in Python (0.42 against 0.07 us), 4.5
  us in MATLAB (6.1 against 1.7) and 45 us in Octave (49 against 4.4).
- **Misses.** MATLAB's one miss was frame 0 (work 6.3 ms: first-use costs
  while its planned vblank is the nearest, as in the probe); Python's late
  target on AC was frame 0 too. The battery run (the laptop was off AC
  for it) had 2 misses with work under 0.7 ms (the system's)
  and one frame of 22.4 ms host work at 105 s (`gc.freeze()` was on; the
  cause was not traced), flagged LATE_TARGET with no vblank dropped.
- **Residual p99 of 80 to 116 us** come from stretches flagged
  GRID_UNSTABLE (11 to 61 records a run), the OS's vblank jitter that the
  probes saw too; the p50 differed by the hour (0.8 to 3.9 us).
- The two Python rows differ by the power source and by one Record
  object per frame (frame.last shared with done's last); the work did not
  change beyond the run-to-run spread.

### Bindings: 30 s without a call

Windows only: the laptop of
[Bindings: the minimal frame for 10 minutes](#bindings-the-minimal-frame-for-10-minutes)
(the Iris Xe laptop), 2026-10-27. 120 frames fullscreen, then 30 s with no call into the module (Python
`time.sleep`, MATLAB and Octave `pause`), then 120 frames; a watcher process
polled `IsHungAppWindow()` and the foreground window's class every 50 ms
(about 674 polls a run).

| Host | Hung | Ghost | Frame 120 (the first after the gap) | The 20 frames after it |
|---|---|---|---|---|
| Python 3.12 | never | never | on time, independent, tier 1, no flag | the same |
| Octave 10.1 | never | never | on time, independent, tier 1, no flag | the same |
| MATLAB R2023a | never | never | on time, independent, tier 1, no flag | the same |

With the window thread no host needs a pumping wait, and with the anchor
after a gap no record after it carried GRID_UNSTABLE ([The grid after a
gap](#the-grid-after-a-gap)).

## Not measured

- The display-id match on hardware after a display is added, removed or
  moved between the list and the open (the tests play these cases;
  `test_screen_displays` ran on two displays on X11). Also not tested: a
  real mode switch at open with an id from a list made in an earlier
  start of SDL's video (`test_screen_glx` opens on SDL's current ids; the
  seams stand in for the switch); the OS moving other displays at a real
  switch (Windows, macOS); displays plugged in or out between lists on a
  real machine; twins on a real desktop (the desktop here has two
  models); the window thread's stuck close (Windows); display ids on
  Windows and macOS.
- The window thread with two displays, a display that turns off while a
  screen is open, MATLAB's desktop (only `-batch` ran), a MEX file
  cleared with `clear mex` while a screen is open, a static SDL3 beside
  another package's SDL3 in one process, a gamepad (none was attached), a
  custom presenter with ON, and Windows 10.
- The grid after a gap: a second display (DWM's timing is the
  primary's), another refresh, a gap longer than 60 s (at 30 ppm the
  drift passes a quarter period after about 140 s and the anchor is
  refused), a display that turned off during the gap.
- Light. No photodiode was attached. `tests/loopback/screen_loopback.c`
  is built, not run. Every onset here is DXGI's vblank time.
- On Windows: any refresh other than 60 Hz, any GPU other than the Iris
  Xe, Windows 10.
- Wayland: a stub. The web: no light measured (web.md).
- On macOS (METAL): its constants come from the probe's timing sessions;
  the header's own loop ran functional checks (120 of 120 frames shown,
  unlocked), not a timing run; see
  [macOS: the header owns the CAMetalLayer](#macos-the-header-owns-the-cametallayer).
  Also not measured there: the light (tier 1), direct against composed
  (one sign only: the space's shorter queue), the panel's 10 bits, keys
  pressed by hand (only posted keys were timed), and a run that switches
  only Screen Sharing to show that it causes the blank windows of the
  probe's 6.3. Not exercised by a test: a presented handler given up 1 s
  after its target (`late_handler=`; no way to withhold one was found), a
  frame with no drawable (`no_drawable=`; every drawable came at once
  here), a failed shared-event sync (the `glFinish` fallback), a window
  resized while open (new IOSurfaces, the cache's eviction), and the
  handler table full (64 slots across screens).
- On X11: a compositing manager other than Xfwm4's, one window per
  output of one X screen, two X screens in one process, XWayland,
  NVIDIA's driver, a real keyboard's key times, and whether a ramp RandR
  reads back is the one the panel shows (no light or capture card).
- A DWM miss on the composed path of COMPOSITION: a second window loading
  the GPU did not cause one, so whether the record shows it is unknown.
- COMPOSITION on a machine whose QPC does not run at 10 MHz, on ARM64
  (refused), and on Windows 10 (not available).
- Variable refresh: refused (`desc.vrr`; on METAL also a display in a
  variable mode, checked only through a test seam).
- Two physical displays on Windows. The group calls ran on two windows on
  one display. On Linux two X screens ran, one process each
  ([Two X screens](#two-x-screens)).
- The keyboard itself: its scan, USB polling and the HID stack are not in
  the input times above.
- Any code read by a device (VPixx or Bits#), and codes on a display
  without auto color management.
- The OS gamma ramp set to identity on hardware (the ramp here was
  identity), and its effect on independent-flip and overlay frames.
- How late the after-flip hook runs, per backend (derived only, in the
  design note).
- Alt+F4 sent to a screen's window (not sent: it would close another
  program if the focus moved).
- The panic on COMPOSITION in fullscreen, on Windows 10, and with a real
  non-identity gamma ramp set.
- `desc.d3d11_video` with a decoder on the device (ysp/video.h measures
  it).
- The icons at a display scale above 100%.
- Early flips on DXGI_FLIP when a window leaves the composed path, under
  decode load and by light. ysp/video.h's runs found them (docs/video.md,
  "Rerun: the early flips"): at 1.7 to 1.9 s the system moves a
  foreground window from the composed path to an overlay plane; presents
  then show at depth 1, but `GetFrameStatisticsMedia` reports the
  composed path for 5 more flips, so no path change opens the one-flip
  window of DEPTH. The early-flip rule
  ([Early flips lower the depth](#early-flips-lower-the-depth-dxgi_flip))
  and settling ([Settling at open](#settling-at-open); its 2.5 s minimum
  in a window covers the move) handle it: in 20 idle DXGI_FLIP window
  opens no early flip, path change or depth change came after open. A
  depth of 3 learned on the composed path (about 105 early flips) was not
  seen with the rule and is checked only on the virtual clock. A window
  in the background got no statistic for 93% of its flips on DXGI_FLIP,
  and none on COMPOSITION, where it ran one frame each 4 vblanks. Every
  count is by DXGI's times and the scanout (`D3DKMTGetScanLine`), not by
  a photodiode.
- The clock before the look: COMPOSITION's acquire and statistic wait
  in this order (Windows code) are not compiled or run; no Windows build
  was made with them. They have the shape of the other loops: one more
  drain, or one more look at the buffers, after a clock past the end. The settle's skipped second
  slot wait is built but not run: it needs a slot wait that times out
  (DXGI, COMPOSITION), and the scripted display has none.
