# ysp/input.h

ysp/input.h is the input event that every device shares: types and inline
functions only, nothing to link. The header's manual (its comment block)
is the reference for each field and constant. This page records why the
header exists, why the event looks the way it does, and what was measured.

Where the stamps were measured, through `ysp/screen.h`:

- Windows 11 (the laptop): keys sent with `SendInput` through SDL 3.4.
- An Apple M2 Mac mini, macOS 27.0.1: keys, the left shift key and the
  left button posted with `CGEventPost` and `CGEventPostToPid`, and one
  Dell MS116 mouse ([macOS: NSEvent stamps](#macos-nsevent-stamps)).
- The Linux desktop (Debian 12, SDL 3.4.18 on X11): clicks through XTEST,
  keys and a mouse through uinput ([Linux sources](#linux-sources)).

No run timed a key from the key itself (a photodiode or a line-in), and
no tablet or touch screen was tested.

## Why a header of its own

The input event was defined in `ysp/response.h`. A producer, such as a
serial box reader, `ysp/screen.h`'s raw mice or an eye-tracker reader,
then had to include the response collector to make events, and a data
logger or the player's `input.key` had to include it to read them. So the
event has a header of its own:

| Part | Header |
|---|---|
| The 48-byte event, its kinds, types, flags, controls and axes | `ysp/input.h` |
| The source entry and the tier scale | `ysp/input.h` |
| The SDL3 adapter (`yin_from_sdl`, inline, when SDL3 came first) | `ysp/input.h` |
| The raw mouse report and its adapter (`yin_mouse_report`, `YIN_MOUSE_*`, `yin_from_mouse`, inline) | `ysp/input.h` |
| The collector, the window, the result, key names, the cursor | `ysp/response.h` |

`ysp/response.h` requires `ysp/input.h` beside it and includes it, in the
same way that `ysp/gfx.h` requires `ysp/color.h`. Every `yrsp_` and
`YRSP_` name of the event is an alias (`yrsp_input` is `yin_event`), so
code written against `ysp/response.h`'s names builds unchanged.
`ysp/screen.h` requires `ysp/input.h` too: its input bridge stores and
delivers `yin_event`s, and its `yscr_mouse_event` and `YSCR_MOUSE_*` are
aliases of the raw mouse report, so `yin_from_mouse()` needs no other
header.

The SDL3 adapter sits outside the include guard, behind its own guard: a
file that includes SDL3 after `ysp/input.h` includes `ysp/input.h` again
and gets the adapter. `ysp/screen.h`'s implementation does this for
`yscr_event_input()`.

## How the event works

### Fields for devices

Specialized devices (`docs/devices_spec.md`, section 7 and section 16)
need four things in the event, and the 48 bytes hold them:

- `YIN_KIND_SYNC` (7): a scanner pulse, a TTL input, a photodiode or
  sound-key edge is a timing event, not a participant's response.
  `ysp/response.h` keeps it out of ALL mode.
- `uint16_t unc_us` at offset 26: this event's own uncertainty, such as a
  device clock fit's spread at the time, a bracket's width or a known
  quantizer. 0 is the source entry's bound; `YIN_UNC_MAX` (65535) is
  65.5 ms or more.
- `uint32_t ticks` at offset 44: the device clock's raw count, low 32
  bits, valid with `YIN_DEVTICKS` (0x10). The analysis can map the event
  again with an offline fit of the clock pairs in the log; 32 bits suffice
  because the pairs carry the whole count.
- Eye events in the existing types: a gaze SAMPLE, a blink as a press and
  release of the BLINK control, PROXIMITY for track lost and found, with
  `YIN_EYE_GAZE` (0), `_FIXATION` (1), `_SACCADE` (2), `_BLINK` (3) and
  `YIN_EYE_LEFT` (0), `_RIGHT` (1), `_BOTH` (2) in `code`.

A producer that leaves `unc_us` and `ticks` zero (the adapters `memset`
the event) says "the source entry's bounds" and "no device ticks".

### Bounds in ns, and why `unc_us` stays

The repository conventions (README.md, Conventions) make every time in a
C API an `int64_t` count of nanoseconds, with the unit in the name.

- **`yin_source`'s bounds are `int64_t lo_ns` and `hi_ns`.** The entry is
  32 bytes. It is written once per source, so the size does not matter.
  `ysp/response.h`'s result copies them as `stamp_lo_ns` and
  `stamp_hi_ns`, and `ysp/rigfile.h` copies its bounds in ns, with no
  rounding to us.
- **`yin_event.unc_us` stays a `uint16_t` in us.** This is the one time
  in ysp that is not `int64_t` ns. The event is 48 bytes, and the only
  free bytes were the 2 bytes at offset 26 where `unc_us` sits. An
  `int64_t unc_ns` must go at the end, which makes the event 56 bytes and
  `ysp/screen.h`'s input slot 72, past one 64-byte cache line
  ([Decisions](#decisions)). The field's name says its unit, so code that
  reads it cannot take it for ns.

The event's `t` keeps its name: it is `int64_t` ns, and every producer
header writes it.

### macOS: NSEvent stamps

SDL 3.4 stamps a Cocoa key or mouse event with `NSEvent.timestamp` plus
a static offset (`Cocoa_GetEventTimestamp`,
`src/video/cocoa/SDL_cocoaevents.m`). The process's first such event sets
the offset to its own read delay; later events only lower it, when it
would put a stamp after the read. So every stamp is late by the shortest
read delay seen so far in the process: 3773 us on the first key, then
501, 316 and down to 207 us in the probe's run
([screen_macos_probe.md](screen_macos_probe.md), 6.9). The same function
stamps mouse buttons, motion and the wheel, touch, pinches and pens. A
modifier key (shift, control, option, command) has no stamp: SDL stamps
it when it reads it. `NSEvent.timestamp` has no offset: its clock is mach
time, the ysp_rt clock on macOS.

`ysp/screen.h` reads `NSEvent.timestamp` for keys, modifier keys and
mouse buttons and gives it to this header's adapter (docs/screen.md,
"Keys and mouse buttons: NSEvent.timestamp"). The adapter takes it
through the context, as it takes `raw_keyboard`:

- `ctx.t_os`, when not 0, is the event's own OS time on the ysp_rt
  clock, and replaces `t_rt`.
- `ctx.os_stamps` says that the caller gives such times where it has
  them (`ysp/screen.h`'s `caps.os_input_stamps`). A key or mouse button
  without one then carries SDL's stamp, and gets tier 3, so a consumer
  sees which events kept the offset.

`yin_sdl_source()` on macOS:

| Kind | `ctx.os_stamps` | Tier | Bounds (stamp minus post) | From |
|---|---|---|---|---|
| keyboard, mouse | true | unknown (host part only) | 49.3 us to 46.591 ms | [the run](#macos-key-and-button-stamps); the maximum of three runs |
| keyboard, mouse | false | 3 | 262 us to 67.962 ms | SDL's own stamp: the probe's minimum, the maximum of the three runs |
| touch, pen | either | 3 | none | SDL's source, not measured |

The bounds are the host part for synthetic events: they leave out the
keyboard's scan, debounce and USB poll, and a real key's path into the
window server.

### Raw mice

`yin_mouse_report` is the raw mouse report of every platform.

- **Windows**: Raw Input; `t` is the time the reader read the report.
  `yin_raw_mouse_source()` says "stamped at read, 0.15 to 0.40 ms",
  measured with `SendInput` (injected).
- **macOS**: `ysp/screen.h` reads raw mice with an `IOHIDManager` on a
  thread of its own. Two fields mean other things there: `t` is the HID
  driver's stamp (`IOHIDValueGetTimeStamp`), not the time the reader read
  the report, and `device` is the low 32 bits of the device's IORegistry
  entry id, not a Raw Input handle. The note gives the host part to the
  read ([Raw mice on macOS](#raw-mice-on-macos)): "the HID driver's stamp;
  host part to the read 55 us min, 122 us median, 266 us p99, 486 us max
  (one Dell MS116, 125 Hz); USB poll not in it".
- **Linux**: the evdev reader; the note says "the kernel's evdev stamp of
  the report; inside the uinput write() in 20 of 20 (injected); USB poll
  not in it".

Every raw mouse entry has tier UNKNOWN, `partial` and no bounds: one
machine per platform, and only macOS used a mouse. A report's press comes
before its movement: both have the report's time, but a cursor summed
from the samples must still be at the report's start when the press
arrives.

### Linux sources

`yin_sdl_source()` on Linux (X11, SDL 3.4.18; Wayland is not built):

| Kind | Tier | Bounds (stamp minus event) | From |
|---|---|---|---|
| mouse | 3, host part | 1.498 to 16.646 ms | SDL stamps X11 buttons and motion with `SDL_GetTicksNS()` at its pump (read in its source). `ysp/screen.h`'s `test_screen_glx` clicked through XTEST, one poll per 60 Hz frame: 100 clicks in five runs (docs/screen.md, "Input from the task examples"). The upper bound is a frame: a loop that polls less often stamps later |
| touch, pen | 3 | none | the same pump time (read in SDL's source); no tablet or touch screen here |
| keyboard | by the stamp, below | by the stamp | through `ysp/screen.h` (docs/screen.md, "Kernel key times") |

Tier 3 is the tier rule's "a tick-quantized OS time, a poll": the pump
runs once a frame in a frame loop, and the measured stamps sit up to a
frame after the click. XTEST's buttons come with `which` 0, so the
adapter marks them tier 3 on the event (`yin_sdl_mouse_stamp()`); the
entry covers buttons that come with a device's id.

`ysp/screen.h` gives a key one of three times (docs/screen.md, "Linux key
tiers by stamp"), and the tier follows the stamp, as on macOS:

| Stamp | `ctx` from `ysp/screen.h` | Tier on the event | Entry: tier, bounds (stamp minus event) |
|---|---|---|---|
| the kernel's evdev time, us | `os_stamps` on, `t_os` the kernel's time | 0: the entry's | UNKNOWN, host part, 101 to 18183 ns (`YIN__X11_KERNEL_*`) |
| the X server's time, ms | `os_stamps` on, `t_os` 0; or `os_stamps` off | 3 | 3, host part, -1.99 to -0.96 ms (`YIN__X11_SERVER_*`) |
| SDL's pump time | as the X server's | 3 | as the X server's |

`os_stamps` follows `ysp/screen.h`'s `caps.os_input_stamps`, true while
its X11 hook reads at least one keyboard's evdev node. With it off,
`yin_sdl_source()` gives the X server's entry, the stamp most keys then
have. The kernel's stamp gets UNKNOWN, not tier 1 or 2: no device clock
is fit (tier 1), and no run from a key press to the stamp was made with a
photodiode or a line-in (tier 2). It covers the host part only, after
the keyboard's scan and USB poll. The bounds of the kernel's entry are
`ysp/screen.h`'s `test_screen_glx` part 11: the stamp minus the start of
the `write()` to uinput, 100 keys in five runs. The X server's are
`ysp/screen.h`'s: its time minus the kernel's, with uinput and with a
wireless keyboard pressed by hand.

On Linux `ctx.os_stamps` and `t_os` apply to keys only. A mouse button
with `os_stamps` on gets tier 3, as without it: SDL stamps X11 buttons at
its pump.

## Drawing tablets (pens)

Reference for pen input: what arrives, how it is stamped, and what is
not verified. No tablet has been tested with ysp. Everything below comes
from this header's adapter and from SDL 3.4.18's source
(`src/events/SDL_pen.c` and the video backends). Nothing here is
measured.

### The path

SDL 3 sends pen events. `yscr_poll()` delivers them, and
`yscr_event_input()` converts them with `yin_from_sdl()` to `yin_event`s
of kind `YIN_KIND_PEN`. `device` is SDL's pen id (`which`). SDL keeps
the id while the pen stays connected, and gives a new id in a new
process.

| SDL event | `type` | `control` | `x`, `y` | `value` | `flags` |
|---|---|---|---|---|---|
| `PEN_PROXIMITY_IN`, `_OUT` | `PROXIMITY` | 0 | 0 (SDL gives no position) | 1 in, 0 out | `YIN_ERASER` (SDL 3.4.16 or later) |
| `PEN_DOWN`, `PEN_UP` | `PRESS`, `RELEASE` | 0, the tip | window px | 1, 0 | `YIN_ERASER` |
| `PEN_BUTTON_DOWN`, `_UP` | `PRESS`, `RELEASE` | the barrel button, 1 to 5 | window px | 1, 0 | `YIN_ERASER` |
| `PEN_MOTION` | `SAMPLE` | `YIN_AXIS_POSITION` (0) | window px | 0 | `YIN_ERASER` |
| `PEN_AXIS` | `SAMPLE` | `YIN_AXIS_PEN` + `SDL_PenAxis`: 16 pressure, 17 x tilt, 18 y tilt, 19 distance, 20 rotation, 21 slider, 22 tangential pressure | window px, the pen's position | the axis: pressure 0 to 1, tilt -90 to 90 deg, rotation -180 to 180 deg | `YIN_ERASER` |

Every pen event has SDL's `pen_state` (`SDL_PenInputFlags`:
`SDL_PEN_INPUT_DOWN`, `_BUTTON_1` to `_5`, `_ERASER_TIP`,
`_IN_PROXIMITY`) in `code`, and `YIN_ERASER` when its eraser bit is set.
A proximity event has them from SDL 3.4.16, which added `pen_state` to
it; built against older headers its `code` stays 0. SDL sets the eraser
bit when the eraser end touches and clears it when the tip touches, so
hover before the first touch is not flagged, and hover after an eraser
stroke is.

Rules for a consumer:

- Pressure and tilt are separate `SAMPLE` events, not fields of the
  position sample: tilt is in `value`, and `x`, `y` are the pen's
  position. In SDL 3.4 every backend (Windows, X11, Wayland,
  Cocoa) sends the motion of one report first and its axes after it. So
  give an axis value to the position sample before it.
- SDL sends a motion or an axis event only when the value changes.
- A position sample can come while the pen is in range but does not
  touch. Use `PRESS` and `RELEASE` with control 0 to know when the pen
  draws.
- `code & SDL_PEN_INPUT_DOWN` says on every sample whether the pen
  touches. The adapter does not copy `device_type` (direct or indirect,
  SDL 3.4.18): it is the device's, the same on every event, so ask SDL for
  it once (`SDL_GetPenDeviceType(which)`).
- By default SDL also makes mouse events (`which` `SDL_PEN_MOUSEID`) and
  touch events (`SDL_PEN_TOUCHID`) from pen input. `yin_from_sdl()`
  drops them unless `ctx.keep_synthetic`. `yscr_event_input()` drops
  them unless the screen's `desc.keep_synthetic`. So a program that reads
  only `YIN_KIND_MOUSE` gets nothing from a tablet by default. Read
  `YIN_KIND_PEN`, or set the flag and read the events flagged
  `YIN_SYNTHETIC`.
- `desc.raw_mice` does not read tablets on Linux (the evdev reader takes
  relative mice only). On Windows, Raw Input gives a tablet in mouse mode
  as `YIN_AXIS_ABSOLUTE` samples (0 to 1), with no pressure.
- With `desc.ring`, `ysp/screen.h` writes a `YSCR_EV_DEVICE` record
  (`YSCR_DEV_PEN`) when a pen comes into range for the first time.

### Stamps and tiers by platform

`yin_sdl_source(ctx, YIN_KIND_PEN)` gives the source entry. No pen
stamp is measured on any platform.

| Platform | SDL 3.4 backend | Stamp | Tier from `yin_sdl_source()` |
|---|---|---|---|
| Windows | Windows Ink pointer messages (`WM_POINTER`, `GetPointerPenInfo`); pressure is `pressure / 1024` | the window message's time, a ms tick | 3 |
| macOS | Cocoa tablet events | `NSEvent.timestamp` plus SDL's offset for the process ([macOS: NSEvent stamps](#macos-nsevent-stamps)); `ysp/screen.h` does not correct pen events | 3 |
| Linux X11 | XInput 2; a device with an absolute pressure valuator is a pen | the time SDL queues the event (SDL passes 0, so `SDL_GetTicksNS()` at the queue), not the X server's time | 3: SDL's pump, as for its X11 buttons, which `ysp/screen.h` measured with XTEST |
| Linux Wayland | `zwp_tablet_tool_v2` (tablet protocol, unstable v2) | the compositor's frame time, ms | 0; `ysp/screen.h`'s Wayland backend is a stub |

SDL 3 does not read Wintab. A tablet whose driver gives Wintab only, and
not Windows Ink, sends no pen events to SDL on Windows.

### Use it

- Pen down as a response: a `ysp/response.h` choice with `kind`
  `YRSP_KIND_PEN` and `control` 0 (a `PRESS`).
- Pressure onset: a `RISING` crossing on `YRSP_AXIS_PEN_PRESSURE`.
- A drawing trace: `desc.trace` with `trace_kinds`
  `YRSP_KIND_BIT(YRSP_KIND_PEN)`.

`examples/response/trial_copying.c` uses all three paths of input
(`--input mouse`, `raw`, `pen`). With `--input pen` the ink follows the
pen while it touches, and the sample file has the pressure of each
sample. `trial_copying --sim --input pen` sends SDL pen events made in
the program (in range, a hover, down, motion each followed by a pressure
axis, up, a hover) through `yin_from_sdl()`. It checks that hover input
makes no ink and that each sample has the pressure of the axis event
after it. It calls `yin_from_sdl()` itself, not `yscr_event_input()`:
that call takes its time from the screen's clock map, which a simulated
screen does not have (`yscr_restamp()` returns 0 there).
`yscr_event_input_at()` is the same conversion with the caller's time,
for such events.

### Not verified

- Any tablet with ysp: events, positions, pressure range, tilt, the
  eraser, rates and stamps (docs/rig_spec.md, 15.6).
- The stamps in the table above. They are read from SDL's source.
- `pen_state` and `YIN_ERASER` from a real eraser: SDL's rule above is
  read in its source.

## Decisions

Each row names the option, what was measured (with the machine) or why
nothing was, and the decision.

### Decisions: the header and the event

| Option | Measured | Decision |
|---|---|---|
| Prefix | Not measured: one prefix per header | `yin_`, `YIN_`; the `ysp/response.h` names stay as aliases |
| Implementation section | Not measured: types and inline functions only, nothing to link | None |
| Flag names | Not measured: `YRSP_IN_REPEAT` read as "input repeat" in the collector; in the input header the `IN_` is redundant | `YIN_REPEAT`, `YIN_SYNTHETIC`, `YIN_ERASER`, `YIN_UNLISTED` |
| Values | Not measured: kinds, types, axes and tiers are in data files, so the test pins their numbers | Unchanged from `ysp/response.h`'s |
| Key names (`yrsp_scancode`, `yrsp_key_name`) | Not measured: they resolve choices; a producer does not need them | Stay in `ysp/response.h` |
| The cursor (`yrsp_cursor`) | Not measured: a consumer's integration of events, with the design's gain | Stays in `ysp/response.h` |
| `YIN_KIND_SYNC` (7) | Not measured: a scanner pulse, a TTL input, a photodiode or sound-key edge is a timing event, not a participant's response. Kind 7 was free | The kind; `ysp/response.h` keeps it out of ALL mode |
| `uint16_t unc_us` | Not measured: ioHub (`confidence_interval`) and Presentation (`unc_dms`) carry an uncertainty per event; a source entry has one bound for a whole session | At offset 26, the 2 bytes that were `reserved_`; 0 = the source entry's; `YIN_UNC_MAX` (65535) = 65.5 ms or more |
| `uint32_t ticks` | Not measured: the pairs in the log carry the whole count, so 32 bits suffice for an offline refit | At offset 44, the 4 bytes of tail padding, valid with `YIN_DEVTICKS` (0x10) |
| Eye events: new types or the existing ones | Not measured: the existing types carry them (a gaze SAMPLE, a blink as a press and release of the BLINK control, PROXIMITY for track lost and found) | `YIN_EYE_GAZE` (0, as `YIN_AXIS_POSITION`), `_FIXATION` (1), `_SACCADE` (2), `_BLINK` (3); `YIN_EYE_LEFT` (0), `_RIGHT` (1), `_BOTH` (2) in `code` |
| `unc_us` as `int64_t unc_ns` | MinGW-w64 gcc 16.1, x64: an `int64_t` at the end makes the event 56 bytes and `ysp/screen.h`'s input slot (16 bytes of state and the event) 72, past one 64-byte cache line ([Bounds in ns](#bounds-in-ns-and-why-unc_us-stays)) | Rejected: `unc_us` stays a `uint16_t` in us |
| Tilt in a pen event | Not measured: SDL sends tilt as an axis | An axis sample's `value`; `x`, `y` are the pen's position |
| A pen event's `code` and the eraser | Not measured: `trial_copying` needs to know on every sample whether the pen draws and with which end | `code` is SDL's `pen_state`; `YIN_ERASER` on every pen event while the eraser end touched last |

### Decisions: stamps and source entries

| Option | Measured | Decision |
|---|---|---|
| macOS keys and buttons: SDL's stamp or `NSEvent.timestamp` | Apple M2 Mac mini, macOS 27.0.1: SDL 3.4's stamp is late by the shortest read delay of the process, 3.8 ms on a first key, then down to 0.2 ms. The corrected stamp matched `NSEvent.timestamp` to the ns in 1600 of 1600 ([macOS: key and button stamps](#macos-key-and-button-stamps)) | `NSEvent.timestamp` through `ctx.t_os`; SDL's stamp gets tier 3 |
| Raw mouse entries: bounds | macOS (one Dell MS116, 125 Hz): 55 us to 486 us from the HID stamp to the read (1159 values); Linux: inside the uinput `write()` in 20 of 20. One machine per platform, and only macOS used a mouse; Windows used `SendInput` and Linux `uinput` ([Raw mice](#raw-mice)) | None stated, tier UNKNOWN, `partial` |
| `yin_raw_mouse_source()`'s note on Linux and macOS | The numbers of the row above | Each platform's own note, not Windows' ("stamped at read, 0.15 to 0.40 ms") |
| Raw mice: a report's press, or its movement first | Not measured: both have the report's time, but a cursor summed from the samples is still at the report's start when the press arrives | The press first |
| `yin_sdl_source()` on Linux | Debian 12 desktop, SDL 3.4.18 on X11 (rows below) | An entry per kind ([Linux sources](#linux-sources)), not tier 0 "not measured on this platform" |
| Linux X11 mouse entry | Debian 12 desktop, SDL 3.4.18: SDL stamps at its pump; 100 XTEST clicks in five runs, one poll per 60 Hz frame, stamped 1.498 to 16.646 ms after the click ([Linux sources](#linux-sources)) | Tier 3, 1.498 to 16.646 ms |
| Linux X11 keys: one entry or one per stamp | Debian 12 desktop: the kernel's stamp is within 18.2 us of the uinput `write()` (100 keys, five runs); the X server's ms clock runs about 1 ms behind it. One entry for both gave tier 3 to the better stamp ([Linux sources](#linux-sources)) | One per stamp: kernel evdev time UNKNOWN, 101 to 18183 ns; X server time tier 3, -1.99 to -0.96 ms |
| The kernel's key stamp as tier 1 or 2 | Not measured: no device clock is fit (tier 1), and no run from a key press to the stamp with a photodiode or line-in was made (tier 2) | Rejected: UNKNOWN, host part |

## Measurements

### macOS: key and button stamps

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

- The pairs are exact: the corrected stamp equals the test monitor's
  `NSEvent.timestamp` to the nanosecond (1600 of 1600; `os_stamps=1600/1600`
  in the describe line). The header and the test round the double to ns
  in different ways; no difference reached 1 ns.
- The corrected stamp came 49 to 136 us after the post at the median, and
  up to 3.8 ms at p99 in both passes. Two process-posted keys came 15 and
  44.6 ms after the post (the two runs before this one: 46.6 and 45.4 ms
  at most). The probe saw such a delay once on the HID path (40 ms, during
  a 26 ms post call). It is the event's own time, so the stamp keeps it.
- SDL's own stamps came 0.5 to 0.8 ms later at the median: its offset in
  this process (516 us at the end of the run). Its modifier keys came 8.4
  to 9.0 ms after the post at the median, up to 17 ms: the time of the
  frame's read, which is a frame long.
- SDL 3.4 delivered no mouse button posted with `CGEventPostToPid` (0 of
  200 down and up; both monitors saw all 200). These are events the
  pairing must pass over; the keys that followed them kept their exact
  stamps.

### Raw mice on macOS

On one Dell MS116 at 125 Hz the reader's callback came 55 us after the
HID stamp at the least, 122 us at the median, 266 us at p99 and 486 us at
most (1159 values; [screen.md, "Raw mice"](screen.md#raw-mice)). The
bounds stay unstated: one mouse on one machine.

### Linux X11 stamps

The Linux numbers are `ysp/screen.h`'s, from `test_screen_glx` on the
Debian 12 desktop with SDL 3.4.18: clicks through XTEST stamped 1.498 to
16.646 ms after the injection (100 clicks in five runs, one poll per
60 Hz frame); uinput keys with the kernel's time, 101 to 18183 ns after
the start of the `write()` (100 keys in five runs); the X server's time
-1.99 to -0.96 ms against the kernel's. docs/screen.md, "Input from the
task examples" and "Kernel key times", has the runs.

## What the tests do not reach

- The Linux source entries, the keys by their stamp and the pen changes
  were built on the Linux desktop (GCC 12.2) only, against SDL 3.4.18's
  headers and, without the proximity state, SDL 3.4.0's. They were not
  built with MSVC or clang, or on Windows or macOS.
- The macOS context fields (`t_os`, `os_stamps`) and source entries were
  built with Apple clang 21 on the M2 Mac mini.
- Mouse, touch and pen stamps on Windows, and touch and pen stamps on
  macOS and Linux, come from SDL's source, not from a measurement.
