# Status of each header

This page is reference. It lists, for each header, the platforms, what
ran on real hardware and what ran only in simulation or CI. It also lists
the files to copy for each header. The [README](../README.md) has the
short table, and `docs/<name>.md` has each header's design and
measurements.

A header needs the OS, the C standard library and the ysp headers in its
row of [Files to copy](#files-to-copy); a few also need an outside
library (SDL3, miniaudio, liblsl).

## Verified on hardware

Three machines have run these headers on real devices:

- A Windows 11 laptop: i7-1360P, Intel Iris Xe driving its internal
  1920x1200 60 Hz panel, Realtek speakers.
- A Linux desktop: Debian 12, liquorix 6.11 kernel with the PDS
  scheduler, i5-14500, AMD RX 6600 on 1920x1080 60 Hz monitors as two X
  screens, Mesa 22.3.6, PulseAudio 16 on Intel HDA. The screen, rt,
  audio, serial and device rows say what ran there.
- An Apple M2 Mac mini: macOS 27.0.1, Apple clang 21, arm64, APFS.

No photodiode, photometer, loopback cable, external monitor, parallel
port, response box, trigger box or LabStreamer was attached
(docs/screen.md, docs/audio.md, docs/device.md). The one serial device
was a Teensy 4.0 echo board on native USB (the serial and device rows),
on all three machines. "Sim" below means simulated displays, fake
transports, virtual serial pairs, null audio devices or software
renderers, in tests and CI.
[How-to: run each device header on its hardware](hardware_runs.md)
gives the first run of each header that has not run on its device.

The Mac ran the tests of every header with the `macos` and
`macos-sanitizers` presets. Without SDL3, miniaudio or liblsl,
ysp/screen.h, ysp/gfx.h, ysp/video.h and ysp/audio.h run only their
simulated and null paths there, and ysp/net.h only its fake liblsl. The
serial and device loopbacks ran on a pseudo-terminal pair. Runs with
SDL3 3.4.0, miniaudio 0.11.25 and ANGLE from Electron 43.8.3 give the
screen, gfx, audio and video rows. The macOS timings are ysp/rt.h's clock,
waits and ring, the sync costs of ysp/dataset.h and ysp/trials.h,
ysp/video.h's AVFoundation decode, ysp/audio.h on the built-in speakers
and HDMI, ysp/screen.h's display probe on the M27Q (with a Screen
Sharing session open, and again without it), and ysp/serial.h and
ysp/device.h on the Teensy 4.0 echo board (other work stopped). Every
other macOS result in this page is functional.

| Header | Ran on real hardware | Only in sim or CI | Source |
|---|---|---|---|
| screen | Windows 11, Iris Xe, internal panel, 60 Hz: flip records from software timestamps (both swap paths); the web backend's callback times in Chrome, Edge and Firefox. Linux desktop, RX 6600, Mesa 22.3.6, Xorg with Xfwm4, 60 Hz: GLX_OML flip records (Present's times; flips fullscreen, copies in a window), X11 key times and SDL's button stamps through XTEST, kernel key times and raw mice through uinput. macOS (Apple M2, the M27Q at 59.95, 120 and 144 Hz): the display probe's presentedTime runs with and without Screen Sharing, and the METAL backend's own loop on an unlocked screen, functional checks only (window and fullscreen space: 120 of 120 frames shown, one a vblank, tier 2) | Light (no photodiode); another GPU, rate or display; separate X screens; a timing run of the METAL loop itself; Wayland (simulated display only); light in a browser | screen.h LIMITS; docs/screen.md, "macOS: the header owns the CAMetalLayer"; docs/screen_x11_probe.md; docs/web.md |
| gfx | Windows 11, Iris Xe through ANGLE (D3D11). Linux desktop, RX 6600, Mesa 22.3.6, Xorg, GLX_OML: `gfx_load`, and every movie run of the video row (the planar upload and its video program); the Intel UHD 770 through Mesa, headless. macOS (METAL), the M2 Mac mini: row order, and the bindings' window tests (Python and MATLAB) draw frames; no timing run | Light (no photometer or photodiode); WARP, SwiftShader and Mesa llvmpipe are software | gfx.h LIMITS; docs/gfx.md |
| video | Windows 11, Iris Xe, Media Foundation with DXVA, a 640x360 window, and 60 s movies with sound fullscreen through the bindings; soundtrack on the real WASAPI device. macOS (M2): AVFoundation decode, open and seek timed. Linux desktop, RX 6600, GLX_OML: frame sequence, pl_mpeg and FFmpeg (software, VAAPI on the RX 6600 and the Intel UHD) in a window and fullscreen; soundtrack on ALSA exclusive and PulseAudio. Software records only | Light and sound (no tier claimed); macOS frame thread; a Media Foundation or AVFoundation index played on Linux | video.h LIMITS; docs/video.md, "Linux" and "Measured on the binding: 60 s movies with sound, fullscreen" |
| audio | Windows 11, WASAPI on the Realtek speakers (shared 48 kHz, exclusive), placement checked by WASAPI loopback capture; capture from the SST microphone array (shared, exclusive, duplex with the speakers); Web Audio in Chrome 154 on the same speakers (the browser's estimates). Linux desktop: ALSA and PulseAudio on the Intel HDA analog output, 16-bit projects; PulseAudio's stream timing info as the position (fit spread 3 to 4 us); ALSA exclusive on hw: with snd_pcm_status() positions, 64-frame periods; capture from hw:0,0 (status positions, overrun restarts counted, a watchdog), from PulseAudio sources (timing info), duplex on one card; a digital loopback through the sink's monitor (no tier); tier 3 (no line-in). macOS 27 on an M2 Mac mini, CoreAudio on HDMI and the built-in speakers (timed: 48 kHz; IO buffers of 480 and 128 frames, and 32 frames and hog mode on the speakers) | Sound at the speaker and capture times against a reference (no loopback cable or line-in: no delay to sound or from it is measured); ALSA shared positions; PipeWire; capture in a browser (compiled, never run); sound at a Mac's outputs (the HDMI claim ends at the link) and CoreAudio capture; Web Audio on a phone | audio.h LIMITS; docs/audio.md |
| rt | Windows 11: clock, waits, worker, event ring. Linux desktop: SCHED_FIFO under an `rtprio` grant (FIFO 1), the frame loop under 20 spinning threads. M2 Mac mini, macOS 27.0.1: the tests, the Mach time-constraint rung obtained without privilege; yrt_now_ns() 12.3 ns, 2 ms waits 0.0 us late at p99 with the default spin (time-constraint threads), the ring's bars met; an unprivileged thread's waits 30 to 41 us late without a spin, 0.1 to 0.2 us with it, on an ordinary thread and on the main thread of an SDL window | The device clock fit: no real device has fed it | rt.h LIMITS; docs/rt.md, "Linux real-time priority", "macOS" and "The wait on macOS" |
| input, response | Windows 11: keys sent with SendInput through SDL 3.4. macOS 27.0.1 (Apple M2): keys, the left shift key and the left button posted with CGEventPost and CGEventPostToPid through ysp/screen.h's NSEvent stamps. Linux desktop, SDL 3.4.18 on X11: left clicks through XTEST stamped at SDL's pump, 1.5 to 16.6 ms after the click (ysp/screen.h's test_screen_glx); raw mice from a uinput mouse with the kernel's time; uinput keys with the kernel's time, 0.10 to 18.2 us after the write | A key pressed by hand; touch, pen, gamepad timing; mouse timing on Windows; a real mouse on Linux; response boxes | input.h LIMITS; docs/response.md; docs/input.md |
| net | Windows 11 and WSL2: the real liblsl (1.17.5, 1.17.7) over local loopback | No LabStreamer or other LSL device; macOS | net.h LIMITS; docs/net.md |
| eye | Linux desktop: the real libeyelink_core 2.0.0.548 in its simulation (load, every symbol, open, record, mark, file, close); the Pupil backends against mocks that the vendors' clients check; the mouse emulation on a test clock and with real threads, and `eye_mouse_gaze --sim`; the webcam pipeline on stills against saccade.js's crop.ts, MediaPipe 0.10.21 and Python's ONNX Runtime; the same pipeline in headless Firefox 128 on onnxruntime-web 1.31.1 (a clip of a face) | No tracker, no Neon, no Pupil Core, no camera; the emulation's example in a window with a real mouse; Windows and macOS | eye.h LIMITS; docs/eye.md |
| dpx | Linux desktop, i5-14500: the real libdpx (VPixx Software Tools 2024-10-23) and its device server, with no device: the open fails with the reason; a raw request to the server 8.8 us at p50 | Every VPixx device: the clock fit, DIN, DOUT, Pixel Mode, the sequencer and the sub-frame layouts ran on a fake libdpx only; Windows and macOS | dpx.h LIMITS; docs/dpx.md |
| serial | Windows 11, i7-1360P: the Windows backend on a Teensy 4.0 echo board over native USB CDC (usbser), through the MATLAB MEX binding. Round trip 172 to 288 us median, 279 to 424 us p99, against a raw Win32 floor of 167 to 229 us; IOPort with BlockingBackgroundRead=1 PollLatency=0 matches it. Linux desktop, i5-14500: the same board over cdc_acm, C and Python. Round trip 85 to 88 us median against a raw floor of 81 to 85 us; pulse widths 0.0 to 0.2 us median off the request, p99 +31 us, 0 of 14400 missed; the async worker on SCHED_FIFO 1. M2 Mac mini, macOS 27.0.1: the same board on `AppleUSBACMData`; round trip 131 to 135 us median in C, 132 us through the MEX, against a termios floor of 122 to 125 us; `yser_pulse_async()` widths -14 to -9 us median; `yser_pulse()` -31 to -7 us | USB-serial bridges (FTDI) and RS-232 never ran; SCHED_DEADLINE never granted | docs/serial.md, "Results with the Teensy 4.0 echo board", "Results on Linux", "Pulses on Linux", "macOS on a pseudo-terminal pair", "macOS with the Teensy 4.0 echo board" and "Pulses on macOS" |
| parallel | none: no port was opened on any platform | Every backend on a port (ppdev, direct I/O, InpOut); the Windows base lookup | docs/parallel.md, "A pulse without end", "Fields each backend reads" and "The only port listed" |
| box | none | Pure protocol code; no byte from or to a vendor device; the firmware never ran on a board | box.h LIMITS; docs/box.md |
| device | Windows 11, i7-1360P: host-timed outputs (the TriggerBox byte path, DTR, RTS) into a Teensy 4.0 echo board over native USB CDC (usbser); width error -65 to -16 us median. M2 Mac mini, macOS 27.0.1: the same outputs into the same board on `AppleUSBACMData`; width error -23 to -8 us median, p99 at most +15 us. Linux desktop, i5-14500: the same outputs into the same board on `cdc_acm`; width error -1.0 to +0.1 us median, p99 within +39 us | Inputs from a real board; every vendor box, the line board, the parallel port; FTDI bridges | docs/device.md, "Host-timed pulses on a Teensy 4.0", "Host-timed pulses on macOS" and "Host-timed pulses on Linux" |
| rigfile | none | Binds through a fake transport | docs/device.md |
| color | not applicable (pure computation) | No number is a measurement of light | color.h; docs/color.md |
| stair, quest, aep, trials, table, json, experiment, pack, timeline, rdk, outline, sig | not applicable (pure computation) | | |
| dataset | not applicable (files only): NTFS on Windows 11, ext4 on WSL2, APFS on macOS 27.0.1, Emscripten's in-memory file system | A power cut | docs/dataset.md |

## Files to copy

The `#include` lines of the headers give these sets. Copy
every file in the row into one `ysp/` folder on your include path. Where a
row has more than one header, define each implementation macro once
([Quick start](../README.md#quick-start), step 2); a header compiles the implementations it includes
unless your file already did.

| Header | Includes | Copy these files | Outside dependencies |
|---|---|---|---|
| rt | | rt.h | Tracy (opt-in) |
| stair, table, json, pack, timeline, input, color, rdk, outline | | the header | none |
| quest, aep | rt.h with `YQST_ASYNC`, `YAEP_ASYNC` only | the header (+ rt.h for the async layer) | none |
| experiment | json.h | experiment.h, json.h | none |
| trials | table.h | trials.h, table.h | none |
| dataset | trials.h, json.h | dataset.h, trials.h, table.h, json.h | none |
| parallel | rt.h | parallel.h, rt.h | InpOut driver on Windows |
| serial | rt.h | serial.h, rt.h | none |
| response | input.h | response.h, input.h | none |
| sig | input.h | sig.h, input.h | none |
| box | input.h | box.h, input.h | none |
| device | rt.h, input.h, box.h, serial.h | device.h, rt.h, input.h, box.h, serial.h (+ parallel.h for `YBOX_PARALLEL`) | none |
| rigfile | device.h, json.h | rigfile.h, json.h, device.h, rt.h, input.h, box.h, serial.h | none |
| net | rt.h, input.h | net.h, rt.h, input.h | liblsl, loaded at run time |
| eye | rt.h, input.h | eye.h, rt.h, input.h | libeyelink_core (EyeLink Developers Kit 2.0 or later), loaded at run time, for EyeLink only; ONNX Runtime 1.16 or later, loaded at run time or handed in as an `OrtApiBase`, and the models of `tools/vendor_eye_cam.py`, for the webcam only; ws2_32 on Windows |
| dpx | rt.h, input.h | dpx.h, rt.h, input.h | libdpx (VPixx Software Tools), loaded at run time |
| screen | rt.h, input.h | screen.h, rt.h, input.h | SDL3 (3.4.18 or later on X11); ANGLE's DLLs at run time on Windows; libX11, libGL and libxcb at run time on Linux |
| audio | rt.h | audio.h, rt.h | miniaudio 0.11.25 (`YAU_NO_MINIAUDIO`: none) |
| gfx | screen.h, color.h | gfx.h, screen.h, color.h, rt.h, input.h (+ outline.h for `ygfx_text_make()`) | as screen |
| video | gfx.h, timeline.h | video.h, gfx.h, timeline.h, screen.h, color.h, rt.h, input.h | as screen; pl_mpeg for MPEG-1 (optional); with `YVID_FFMPEG` on Linux, FFmpeg's headers at build time and its libraries at run time |

ysp/response.h also has adapters for ysp/screen.h, ysp/audio.h,
ysp/timeline.h and ysp/trials.h; they exist when you include those headers
before it. ysp/gfx.h has `ygfx_text_make()` when you include ysp/outline.h
before it.

## Headers

Each entry gives the prefix, the platforms, what the header needs, its
purpose, its status word from the README, and its bindings.

All Python bindings need CPython 3.11 or later (`Py_LIMITED_API`
0x030B0000, `cp311-abi3` wheels) and read buffer arguments in place
through `PyObject_GetBuffer` (`bindings/share/ysp_buf_py.h`; a view that
is not C-contiguous is copied once). [bindings.md](bindings.md) has
their conventions ([Versions](bindings.md#versions),
[Reading buffers](bindings.md#reading-buffers)).

### ysp/rt.h

- Header: [ysp/rt.h](../include/ysp/rt.h)
- Prefix: `yrt_`, `YRT_`
- Platforms: Windows, Linux, macOS, WebAssembly (Emscripten, no scheduling ladder)
- Needs: OS only; Tracy, opt-in

Purpose: The shared base: monotonic clock, deadline waits, thread elevation, a one-shot deadline worker, a background pump for inference between trials, a wait-free event ring for the rig's log, clock correlation, a device clock fit (a box's or a board's own clock mapped to the rig's: lower envelope, bracketed reads or least squares, with unwrap and restart), per-user cache and config folders with ownership checks, and instrumentation macros (nothing, Tracy, or the ring). The transport headers and the async layers of the adaptive headers use it.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [rt.md](rt.md). Bindings: `ysp-rt` (Python) and the MEX `ysp_rt`.

### ysp/parallel.h

- Header: [ysp/parallel.h](../include/ysp/parallel.h)
- Prefix: `ypar_`, `YPAR_`
- Platforms: Windows, Linux
- Needs: ysp/rt.h; InpOut driver on Windows

Purpose: Parallel port (LPT) trigger output and line input, blocking and async pulses.

Status: **no device** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [parallel.md](parallel.md). Bindings: `ysp-parallel` (Python) and the MEX `ysp_parallel`.

### ysp/serial.h

- Header: [ysp/serial.h](../include/ysp/serial.h)
- Prefix: `yser_`, `YSER_`
- Platforms: Windows, Linux, macOS
- Needs: ysp/rt.h

Purpose: Serial port (RS-232, USB-serial, USB-CDC) byte I/O for trigger and response boxes, blocking and async pulses.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [serial.md](serial.md). Bindings: `ysp-serial` (Python) and the MEX `ysp_serial`.

### ysp/trials.h

- Header: [ysp/trials.h](../include/ysp/trials.h)
- Prefix: `ytr_`, `YTR_`
- Platforms: any
- Needs: ysp/table.h

Purpose: Trial sequencing above the adaptive methods: conditions and repetitions (constant stimuli), sequential, random and constrained-random orders, interleaved adaptive tracks, blocks, practice and catch trials, re-queues, tallies, a replayable history. Conditions files and trial lists as tables, order lists, draws with replacement, subsets, blocked and alternating groups in Latin-square order, units ("b always follows a"), exact first-order transition balance, Latin and Williams squares by participant, and a rules text with one statement per C call. Jitter, a duration per trial (uniform, a list, or a non-aging truncated exponential, optionally whole frames) drawn in a fixed order, logged and replayed. A data writer, one CSV row per trial with the session's columns and the caller's (a struct or values set per row; times in int64 ns written as seconds), flushed to the OS per row, read back as written by ysp/table.h. No heap; no I/O but the data writer's file.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [trials.md](trials.md). Bindings: `ysp-trials` (Python) and the MEX `ysp_trials`.

### ysp/dataset.h

- Header: [ysp/dataset.h](../include/ysp/dataset.h)
- Prefix: `yds_`, `YDS_`
- Platforms: Windows, Linux, macOS, Emscripten (its in-memory file system)
- Needs: ysp/trials.h (and so ysp/table.h), ysp/json.h

Purpose: A session's data set (experiment_format.md D9 and 2.10, gap G13): a folder with `session.json` (canonical JSON, format "ysp-session" 1, `"closed": false` until the finish, every rewrite atomic: a synced temporary file renamed over), `trials.csv` (the caller's columns), `frames.csv` (flip records), `events.csv` (landings, inputs, responses, outputs), `clock.csv` (clock pairs and fits) and `streams/<name>.csv`, each row in the OS when its write returns, through ysp/trials.h's writer. Inline adapters from `yscr_record`, `yin_event`, `ytl_event` and `yrt_fit_info`. A stored zip of the finished folder for the web. A folder that exists is refused.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [dataset.md](dataset.md). Bindings: `ysp-dataset` (Python) and the MEX `ysp_dataset`.

### ysp/table.h

- Header: [ysp/table.h](../include/ysp/table.h)
- Prefix: `ytb_`, `YTB_`
- Platforms: any
- Needs: nothing

Purpose: Typed tables as one position-independent, hashed block: an RFC 4180 CSV parser with hard bounds (32767 rows, 256 columns, 4096-byte fields), errors that name the line, row and column, int32, number and string columns with levels, and a correctly rounded number syntax no locale can change. The pack stores the same block, and a view checks it in place. No heap; file I/O only with `YTB_STDIO`.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [table.md](table.md). Bindings: none.

### ysp/pack.h

- Header: [ysp/pack.h](../include/ysp/pack.h)
- Prefix: `ypak_`, `YPAK_`
- Platforms: Windows, Linux, macOS (the tests, the mapped file included), WebAssembly
- Needs: OS file mapping (`YPAK_NO_FILE`: nothing)

Purpose: Reads a ysp pack (a store-only zip, entries aligned to 4096, a JSON manifest, XXH64 over 1 MiB chunks, the pack ID in the comment): from a mapped file, memory, a range reader, or bytes a browser fetched; lookups by name, zero-copy entries verified on first use, cursors that verify each chunk as it streams; views of the pack's own forms (curve sets, artwork, glyph runs, shaders, textures with QOI). Hostile input is checked before any pointer leaves it. The pack tool (`pack/ysp/pack_tool.h`, the `ypak` CLI; `YSP_BUILD_PACK`) builds, verifies, rebuilds and appends packs; it needs lodepng, stb_image, pl_mpeg and libsamplerate (all fetched by `tools/vendor_pack.py`), and glyph runs also need the layout library (`YSP_BUILD_LAYOUT`, HarfBuzz and Skribidi)

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [pack.md](pack.md), [layout.md](layout.md) (the pack tool's text layout). Bindings: `ysp-pack` (Python) and the MEX `ysp_pack`.

### ysp/json.h

- Header: [ysp/json.h](../include/ysp/json.h)
- Prefix: `yjs_`, `YJS_`
- Platforms: any
- Needs: nothing

Purpose: The strict JSON reader and canonical writer of the repository (RFC 8259 and nothing more: no comments, trailing commas, duplicate keys, invalid UTF-8 or lone surrogates), with a depth and a size limit and errors that give the line and column. Numbers keep their text, with exact int64 and fixed-point accessors (seconds read as nanoseconds) and a correctly rounded, locale-free double; the writer gives each value one spelling, and a double's text is its shortest round-trip decimal, the same bytes on every platform. Objects are sorted once, so lookups are binary searches and the writer needs no sort; values live in the caller's memory or one heap arena. The pack tool and ysp/rigfile.h read through it.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [json.md](json.md). Bindings: none.

### ysp/experiment.h

- Header: [ysp/experiment.h](../include/ysp/experiment.h)
- Prefix: `yexp_`, `YEXP_`
- Platforms: any
- Needs: ysp/json.h

Purpose: Reads an experiment definition of format version 1 or 2 into a checked, fully defaulted form in the caller's arena: session, display, roles, stimuli, methods, templates and the tree of nodes, and for version 2 signal roles, controls, states and exits, flags and the value forms, with every default from one table of the format's per version (D2, D41). Each refusal names the element and the key, with the line and the column. Checks that need something outside the file (pack entries, table columns and levels, the rig's roles, parameter tables, `ytr_rules()`, `ytl_check_ops()`) go through a caller-supplied host; a missing function is recorded as skipped. Writes the canonical bytes with defaults left out and gives the experiment ID. It lowers nothing and runs nothing.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [experiment.md](experiment.md). Bindings: none.

### ysp/stair.h

- Header: [ysp/stair.h](../include/ysp/stair.h)
- Prefix: `yst_`, `YST_`
- Platforms: any
- Needs: nothing

Purpose: Adaptive staircases: transformed and weighted up/down, accelerated stochastic approximation. No heap, no threads.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [adapt.md](adapt.md), [adapt_comparison.md](adapt_comparison.md). Bindings: `ysp-stair` (Python) and the MEX `ysp_stair`.

### ysp/quest.h

- Header: [ysp/quest.h](../include/ysp/quest.h)
- Prefix: `yqst_`, `YQST_`
- Platforms: any
- Needs: nothing; ysp/rt.h for the async layer

Purpose: QUEST+ on a grid, with QUEST, Psi and Psi-marginal as configurations; built-in psychometric functions, per-cell and batch callbacks for custom models (quick CSF); optional async layer on ysp/rt.h.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [adapt.md](adapt.md), [adapt_comparison.md](adapt_comparison.md). Bindings: `ysp-quest` (Python) and the MEX `ysp_quest`.

### ysp/aep.h

- Header: [ysp/aep.h](../include/ysp/aep.h)
- Prefix: `yaep_`, `YAEP_`
- Platforms: any
- Needs: nothing; ysp/rt.h for the async layer

Purpose: Gaussian-process adaptive estimation (the AEPsych feature set and Keeley et al.'s psychometric model): Laplace GP with binary, ordinal, categorical, pairwise or continuous outcomes, RBF and semiparametric kernels, a two-latent threshold-and-slope model, integer and categorical dimensions, look-ahead level-set and global acquisitions on a candidate set, priors on the hyperparameters; optional async layer on ysp/rt.h.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [adapt.md](adapt.md), [adapt_comparison.md](adapt_comparison.md). Bindings: `ysp-aep` (Python) and the MEX `ysp_aep`.

### ysp/timeline.h

- Header: [ysp/timeline.h](../include/ysp/timeline.h)
- Prefix: `ytl_`, `YTL_`
- Platforms: any
- Needs: nothing

Purpose: Events and tracks on the clock: onsets, offsets, value changes, triggers and annotations on a trial, movie or RT time base; float channels driven by keyframes with easing (Bezier included), by sampled trajectories (a 10-minute sum-of-sines target in 288 KB), by repeating tracks (flicker), by periodic segments (frequency tags, read at sub-frame slots) or by tweens; tweens that write the caller's own fields (a stimulus's x, contrast or color) as GSAP's to(), from() and set() do, with stagger, repeats, yoyo and callbacks; and one call per frame that takes the frame's predicted onset, fills the channel values and reports which events landed on the frame and their residuals. Rewind, late events, a seek that skips what it passes over instead of firing it late, a pure look-ahead of the events due in an RT window (for sound), exact rational base rates (slow motion for a movie base), the frame window as a query, a record of where every event landed. A sequence builder that reads like a GSAP timeline, and the same trial as a table of ops, checked all or none, with a parameter table per op kind for a loader and a designer. No heap, no I/O, no clock.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [timeline.md](timeline.md). Bindings: `ysp-timeline` (Python) and the MEX `ysp_timeline`.

### ysp/input.h

- Header: [ysp/input.h](../include/ysp/input.h)
- Prefix: `yin_`, `YIN_`
- Platforms: any
- Needs: nothing

Purpose: The input event every device shares: one 48-byte record (time on the ysp_rt clock, kind, device, control, type, value) for keyboards, mice, touch, pens, gamepads, response boxes, eye trackers and sync inputs (scanner pulses, photodiode edges), with a per-event uncertainty and the device clock's raw ticks, the source's timing tier and bounds, and inline adapters from SDL3 events and ysp/screen.h's raw mice. Producers and consumers depend on it alone. No implementation, nothing to link.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [input.md](input.md). Bindings: `ysp-input` (Python `ysp.input`), which owns the input sets the other bindings share ([Shared sets](bindings.md#shared-sets)); the MEX functions read the same table.

### ysp/response.h

- Header: [ysp/response.h](../include/ysp/response.h)
- Prefix: `yrsp_`, `YRSP_`
- Platforms: any
- Needs: ysp/input.h

Purpose: The response of a trial from any input device: a device-neutral event (keyboard, mouse, touch, pen, gamepad, response box, eye tracker) with its timing quality; choices by physical key (key names resolve to US-layout positions), keycode, ALL or NONE, and threshold crossings on analog channels (a trigger, pen pressure, movement onset); a window bound to the stimulus's flip onset or a sound's onset, refined when the flip record arrives; minimum RT (anticipations logged, not dropped), deadline, first-response or several responses, key release and hold duration, jsPsych's allow_held_key; a trace buffer; a result with RT in seconds beside the onset's tier and residual and the response stamp's tier. An SDL3 adapter; SDL 3.4's second key reports are dropped by ysp/screen.h's input bridge. No heap, no I/O, no clock. Keyboards and, with ysp/screen.h's raw mice, mice are told apart by device (two participants); a per-participant cursor with a stated gain.

Status: **1 machine** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [response.md](response.md). Bindings: `ysp-response` (Python) and the MEX `ysp_response`.

### ysp/sig.h

- Header: [ysp/sig.h](../include/ysp/sig.h)
- Prefix: `ysig_`, `YSIG_`
- Platforms: any
- Needs: ysp/input.h

Purpose: The signal path ([signal_spec.md](signal_spec.md)): a small graph, fixed at open and checked before a session, from input sources (raw mouse counts, positions, pen, gamepad, eye, box lines) through per-sample transforms (an exact int64 count sum, low-pass, velocity, speed, delay, deadzone), maps (affine with a rotation input, scale, offset, clamp) and combinations (select, join, sum, mean, diff) to stimulus channels (`bind`), detectors with holds (`detect`), derived events for the response collector (`emit`) and records; generators (sines at the frame's base time, noise, timeline channels). Every value carries its newest and oldest input time and the worst stamp tier of its inputs. Roles and adapters: one task graph reads a typed, unit-tagged role, and the rig's adapter makes it from a device, checked at open. Custom ops through a vtable. A journal replays a run bit for bit. No heap, no I/O, no clock: the caller's arena.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [sig.md](sig.md). Bindings: none.

### ysp/box.h

- Header: [ysp/box.h](../include/ysp/box.h)
- Prefix: `ybox_`, `YBOX_`
- Platforms: Windows, Linux, macOS
- Needs: ysp/input.h

Purpose: Box protocols, pure: bytes in, ysp/input.h events and device-clock pairs out, and the bytes of timer and identity queries and of output codes. Cedrus XID (key frames, StimTracker 2 frames, the `_e5` timer answer; `mp` and `mh` outputs), the ysp line protocol v1 (text lines from a microcontroller board: syncs, edges, samples, query answers, identity, output reports; `o` and `p` outputs), the 6-byte photodiode frame, and the trigger interfaces that take one byte (Brain Products TriggerBox, BioSemi USB trigger interface, Neurospec MMBT-S, the parallel port) and a serial port's DTR and RTS lines. No I/O, no clock, no heap.

Status: **no device** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [box.md](box.md). Bindings: `ysp-box` (Python) and the MEX `ysp_box`.

### ysp/device.h

- Header: [ysp/device.h](../include/ysp/device.h)
- Prefix: `ydev_`, `YDEV_`
- Platforms: Windows, Linux, macOS (the tests, `device_loopback` on a pseudo-terminal pair, and the Teensy 4.0 echo board)
- Needs: ysp/rt.h, ysp/input.h, ysp/box.h, ysp/serial.h; ysp/parallel.h for the parallel port

Purpose: A response box, a trigger interface or a microcontroller board on the ysp_rt clock: one instance per device with its own reader thread (or manual polling), a ysp/box.h decoder and encoders, a ysp/rt.h clock fit fed by timer queries (bracketed pairs), match keys that find the device again after a replug, identify, LOST and reconnect with the fit restarted and the gap logged, records in a ysp/rt.h ring. Outputs: `ydev_out_set`, `_pulse`, `_mark`, each write a record with the times before and after it; pulses timed by the device (XID, line boards, the fixed 8 ms of BioSemi and MMBT-S) or by the instance's own worker; the callback for a ysp/screen.h trigger channel; response rules, which write a response's code on the input's reader thread; roles by index. The sink is the caller's: ysp/screen.h's input bridge in the example.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [device.md](device.md). Bindings: `ysp-device` (Python) and the MEX `ysp_device`.

### ysp/rigfile.h

- Header: [ysp/rigfile.h](../include/ysp/rigfile.h)
- Prefix: `yrig_`, `YRIG_`
- Platforms: Windows, Linux, macOS
- Needs: ysp/device.h, ysp/json.h

Purpose: The rig profile ("ysp-rig 1", docs/devices_spec.md 11.2): which device plays each role and what the rig's loopbacks measured, in the user's config folder (refused when other users can write it). Load with errors that name the field, a SHA-256 check of each loopback and calibration file it names (a missing or changed file gives that role tier UNKNOWN, with a note), canonical bytes and their hash for the data file header, a role's desc and start on ysp/device.h, a binding (also of a Lab Streaming Layer stream, family `lsl`, for ysp/net.h; of an eye tracker, `eyelink`, `pupil_neon` or `pupil_core`, of ysp/eye.h's mouse emulation, `mouse`, or its webcam tracker, `webcam`, for ysp/eye.h; of a VPixx device, `dpx`, for ysp/dpx.h, with glue that fills their descs), a stored loopback result, the rig's viewing geometry for sizes in degrees, and one adapter per signal role (a raw mouse's units, scale, bounds and device).

Status: **no device** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [device.md](device.md#how-to-keep-a-rigs-devices-and-latencies-in-its-rig-profile). Bindings: `ysp-rigfile` (Python) and the MEX `ysp_rigfile`.

### ysp/net.h

- Header: [ysp/net.h](../include/ysp/net.h)
- Prefix: `ynet_`, `YNET_`
- Platforms: Windows, Linux; macOS: the fake-liblsl test only, no real liblsl
- Needs: ysp/rt.h, ysp/input.h; liblsl at run time

Purpose: Lab Streaming Layer on the ysp_rt clock, with liblsl (MIT) loaded at run time: marker outlets (string or int32, stamped now or with any ysp_rt time, and a ysp/screen.h trigger channel that sends one at the flip), numeric outlets, and inlets that find a stream by its match key, pull it on their own thread, map the sender's stamps to ysp_rt (a fit of the LSL clock and a fit of liblsl's time corrections), and give markers and threshold crossings as ysp/input.h events and every numeric sample to a stream ring with a newest-sample slot; LOST, reconnect and gaps in the log, as ysp/device.h. The LabStreamer binds as three roles (docs/net.md).

Status: **no device** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [net.md](net.md). Bindings: none.

### ysp/eye.h

- Header: [ysp/eye.h](../include/ysp/eye.h)
- Prefix: `yeye_`, `YEYE_`
- Platforms: Linux (the fake, the real library's simulation, the Pupil mocks, the webcam pipeline on stills); headless Firefox 128 (the webcam pipeline on onnxruntime-web) and headless Chrome 159 (WebGPU on Vulkan); Windows and macOS: CI's builds and the fake test only
- Needs: ysp/rt.h, ysp/input.h; libeyelink_core at run time (EyeLink); ONNX Runtime at run time or handed in, and the vendored models (webcam); ws2_32 on Windows

Purpose: eye trackers on the ysp_rt clock, one header with a backend per vendor, a webcam backend and a mouse emulation: SR Research EyeLink, Pupil Labs Neon (the Companion app's real-time API: HTTP, RTSP, RTP, Time Echo) and Pupil Labs Core (Pupil Capture's network API, ZMTP written in the header), and a webcam (saccade.js's pipeline natively: MediaPipe's face landmarks, its eye strip, its eye-embedding model and a ridge map, on ONNX Runtime loaded at run time; the caller feeds frames, SDL3 glue included). One reader thread per tracker connects, identifies, and runs ysp/device.h's lifecycle with reconnect; samples go to a stream ring in caller memory and a lock-free newest slot, the tracker's fixations, saccades, blinks and track loss to the sink as ysp/input.h events; marks carry a ysp_rt time; recording, the EDF and a calibration the frame loop draws run without a blocking call. Two clock fits (BRACKET by default, the SDK's estimate beside it) and their difference are in the log.

Status: **no device** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [eye.md](eye.md). Bindings: `ysp-eye` (Python) and the MEX `ysp_eye`.

### ysp/dpx.h

- Header: [ysp/dpx.h](../include/ysp/dpx.h)
- Prefix: `ydpx_`, `YDPX_`
- Platforms: Linux (the real libdpx without a device; the fake libdpx); Windows and macOS: compiled in CI only
- Needs: ysp/rt.h, ysp/input.h; libdpx at run time

Purpose: VPixx devices (DATAPixx 1 to 3, VIEWPixx, the PROPixx and its controller, the TRACKPixx host device) on the ysp_rt clock, with libdpx loaded at run time and no VPixx header: the device clock mapped by a BRACKET fit of each poll's round trip, the DIN log (RESPONSEPixx buttons, TTL inputs) as ysp/input.h events from a reader thread, DOUT set, pulsed by the device's schedule or written at the next vertical sync, each with a device time from the marker, Pixel Mode and pixel sync, video modes and CLUT, the PROPixx sequencer and orientation, a capability table per model; pure sub-frame layouts (QUAD4X, QUAD12X and the 120 Hz programs) and M16 and C48 reference encoders; LOST, reconnect and gaps in the log, as ysp/device.h. A ysp/screen.h trigger channel and sink, a ysp/device.h role. Analog input is not built.

Status: **no device** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [dpx.md](dpx.md). Bindings: `ysp-dpx` (Python) and the MEX `ysp_dpx`.

### ysp/color.h

- Header: [ysp/color.h](../include/ysp/color.h)
- Prefix: `ycol_`, `YCOL_`
- Platforms: any
- Needs: nothing

Purpose: Color on a calibrated display: the display calibration (photometer readings and spectra in, a lookup table and the matrices into CIE 1931 XYZ and Stockman-Sharpe 2 or 10 degree cone space out, the canonical .yspcal file), a conversion context, values tagged with their space, and conversions both ways between linear device RGB, device codes, XYZ, xyY, CIELAB, CIELUV, Oklab, OkLCh, sRGB, Display P3, Rec. 2020, LMS, cone contrast, DKL (spherical and Cartesian) and MacLeod-Boynton. A conversion the calibration cannot support is refused with the reason; a color outside the gamut comes back unclipped with its distance. Gamut questions (the largest contrast along a direction, the boundary in a plane), gamut mapping by a stated method, a Michelson contrast in light as ysp/gfx.h's contrast and as the output codes show it, and a participant's luminance from flicker photometry for the DKL isoluminant plane. No heap, no I/O.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [color.md](color.md). Bindings: `ysp-color` (Python) and the MEX `ysp_color`.

### ysp/rdk.h

- Header: [ysp/rdk.h](../include/ysp/rdk.h)
- Prefix: `yrdk_`, `YRDK_`
- Platforms: any
- Needs: nothing

Purpose: Random dot kinematograms: coherence, direction, speed, density, dot lifetime, the noise rule (random position, random walk, random direction: Scase, Braddick and Raymond 1996) and the signal rule (same, different, least recent), the presets of Pilly and Seitz 2009 (white noise, Movshon/Newsome with 3 interleaved sets, limited lifetime, Brownian); circular or rectangular apertures with a wrap that keeps the density uniform (a dot moves modulo its own chord); motion by the predicted onset of each frame or by a fixed step per frame; transparent motion as two fields. The state is integers and every draw is Philox4x32-10 of (seed, stream, dot, update, slot), so a trial regenerates bit for bit on any platform and the noise is frozen across coherence levels. Output into ysp/gfx.h's dot buffers or straight into its instance records (gabor arrays). No I/O; one allocation at open, or none.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [rdk.md](rdk.md). Bindings: `ysp-rdk` (Python) and the MEX `ysp_rdk`.

### ysp/outline.h

- Header: [ysp/outline.h](../include/ysp/outline.h)
- Prefix: `yol_`, `YOL_`
- Platforms: any
- Needs: nothing

Purpose: The outline builder, the CPU side of text and artwork: paths of quadratic Bezier curves from C calls (move, line, quadratic, cubic, SVG arcs, rectangles, ellipses, transforms, nonzero and even-odd), glyph outlines from a bounds-checked TrueType and CFF (CID-keyed included) reader for fonts from untrusted packs, an SVG subset reader (paths, basic shapes, transforms, solid fills and strokes; everything else refused by name), overlap removal (winding 0 or 1, every vertex shared), strokes expanded to fills with Nehab's evolute elements so curves tighter than the half width do not fold (round, miter, bevel; butt, round, square; faux bold and inset), exact box-filter alpha per pixel in double, and curve sets for ysp/gfx.h's Slug runs (format v1, the RESOLVED flag). No heap after warm-up, or a fixed arena; no I/O.

Status: **tested** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [outline.md](outline.md). Bindings: none.

### ysp/screen.h

- Header: [ysp/screen.h](../include/ysp/screen.h)
- Prefix: `yscr_`, `YSCR_`
- Platforms: Windows 10 and 11 (DXGI flip through ANGLE), Windows 11 x64 (the composition swapchain, present at a target time); macOS (a CAMetalLayer through ANGLE's Metal back end; shown flips tier 2, set from the probe's timing session; the header's own loop ran functional checks only, on an unlocked screen); Linux X11 (GLX_OML: Present flips and copies, AUTO in an X session; one machine); browsers through Emscripten (WebGL2, requestAnimationFrame; the lowest tier); Wayland: the simulated display only
- Needs: ysp/rt.h, ysp/input.h, SDL3 (3.4.18 or later on X11); ANGLE at run time on Windows and macOS; SDL3's Emscripten port and ASYNCIFY or JSPI in a browser

Purpose: The stimulus display: window, GL ES 3.0 context, display modes and the swap path, with flip at a time. Each frame gets the predicted onset of its flip for the timeline, presents for a target time on the ysp/rt.h clock, and gets a record of the vblank it was shown on, the drops, the composition path and where its time went, in ysp/rt.h's event ring. Also the mode whose refresh is a multiple of a video's rate, a photodiode patch, input restamping and several displays.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [screen.md](screen.md). Bindings: `ysp-vis` (Python `ysp.screen`) and the MEX `ysp_screen`, on the core `ysp_vis`.

### ysp/audio.h

- Header: [ysp/audio.h](../include/ysp/audio.h)
- Prefix: `yau_`, `YAU_`
- Platforms: Windows (WASAPI shared; exclusive runs but this laptop's driver buffers about 100 ms); macOS (CoreAudio with the HAL's time stamps, hog mode; one Mac, the built-in speakers and HDMI timed); Linux (ALSA exclusive on a card's hw: device, AUTO there; PulseAudio with its stream timing info; output and capture, duplex on one card; tier 3); Web Audio in Chrome and Firefox (AudioWorklet and ScriptProcessorNode, the browser's estimates only)
- Needs: ysp/rt.h, miniaudio 0.11.25

Purpose: Sound at a time, and its capture, on the ysp/rt.h clock: `yau_play_at(buf, t)` plans the first sample on the device frame t falls on, through a fit of the device clock against the ysp_rt clock, and records where it landed (stream frame, its time from that fit, residual, tier) in the handle and in the event ring. The time is the fit's, confirmed by position reports, never observed: tier 2 at best. A strict open that refuses any rate, channel or format conversion; cancel, stop and gain at a time; loops, routing, clipping flags; tones, noise and clicks at the project rate; the OS's latency claim, kept out of every onset; the Audio device and Audio source extension interfaces. Never resamples, never inserts frames. `yau_capture`, an input whose every frame has a capture frame number and a time from a fit of the input's own clock, alone or as one duplex device with the output; a lock-free ring to one or two readers; drops and device losses as gaps that keep the frame numbers; a voice key and a click finder; a WAV writer.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [audio.md](audio.md). Bindings: `ysp-audio` (Python) and the MEX `ysp_audio`.

### ysp/gfx.h

- Header: [ysp/gfx.h](../include/ysp/gfx.h)
- Prefix: `ygfx_`, `YGFX_`
- Platforms: Windows 11 through ysp/screen.h (DXGI flip, composition swapchain); Linux X11 through ysp/screen.h's GLX_OML backend (RX 6600, Mesa); macOS through ysp/screen.h's METAL backend (row order and the bindings' tests, no timing run); headless on any GL ES 3.0 context (tested: ANGLE, Mesa); WebGL in desktop Chrome and Firefox (the web demos)
- Needs: ysp/screen.h, ysp/color.h (SDL3; ANGLE at run time on Windows and macOS)

Purpose: Stimuli on GL ES 3.0 over ysp/screen.h: signed-distance shapes with a stated edge profile (hard, raised cosine, Gaussian), gratings, gabors, dot fields, image textures and sprites with tint, and hash noise, drawn in linear light into a float scene, then one output stage (a lookup table per channel, ordered or noise dithering, 8-bit codes). Strokes on every shape (inside, centered or outside; round or mitered joins), shapes from signed-distance textures, flat groups and render targets. Vector shapes from closed-form distance functions: rounded rects, arcs, pies, capsules, regular polygons, stars, ellipses, Bezier and polyline paths, compounds of up to 56 primitives with smooth merges, drop shadows, glows and outlines in one pass, dashes and trim, gradients in RGB, Oklab or DKL, add and multiply blends, MSDF atlases and instanced glyph runs; text and artwork from Slug curve sets (exact area per pixel on resolved glyphs), a separable Gaussian blur pass for glow, soft shadows and blurred letters; MIT notices for the SDF functions (Inigo Quilez, 0xfaded). Screen coordinates from the top-left corner, a place and an anchor per stimulus, hit tests by the shader's own SDF. The calibration, its file and the color math are ysp/color.h's; `ygfx_color()` gives the context PAINT uses; a user shader contract; timeline bindings; capture of chosen frames to files during a trial; a 24-call backend interface.

Status: **2 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [gfx.md](gfx.md). Bindings: `ysp-vis` (Python `ysp.gfx`) and the MEX `ysp_gfx`, on the core `ysp_vis`.

### ysp/video.h

- Header: [ysp/video.h](../include/ysp/video.h)
- Prefix: `yvid_`, `YVID_`
- Platforms: Windows and Linux X11 (GLX_OML) through ysp/gfx.h; MP4 through Media Foundation on Windows, AVFoundation on macOS and FFmpeg on Linux (opt-in; FFmpeg 5.1 ran); any platform on the simulated display and CPU decode
- Needs: ysp/gfx.h, ysp/timeline.h; pl_mpeg (optional); FFmpeg's headers and, at run time, libraries (optional, Linux)

Purpose: A movie as a stimulus: on each display frame the frame due at the predicted onset by ysp/timeline.h's lead rule, never by counting frames; a cadence that judders (3:2) is shown and named, slips against the display grid are found and named, and every display frame gets a record (frame, due time, flip onset, decision and reason). The movie clock is a ysp_timeline base, so annotations fire on the frame that shows them; it can follow the audio fit. Decode-ahead on a ysp/rt.h pump, upload into a ysp/gfx.h IMAGE; seek, loop, pause, manual frame index. A frame sequence container (raw or QOI, value-exact, read and write), MPEG-1 through pl_mpeg with a hashed index, and the Video decoder extension interface.

Status: **3 machines** ([Verified on hardware](#verified-on-hardware)). Design and measurements: [video.md](video.md). Bindings: `ysp-vis` (Python `ysp.video`) and the MEX `ysp_video`, on the core `ysp_vis`.

## Formats

### The experiment definition

- Design: [experiment_format.md](experiment_format.md)
- Read by: [ysp/experiment.h](#yspexperimenth) and the player ([player.md](player.md))

Purpose: The pack's EXPERIMENT entry: a JSON file, read by ysp/json.h, that names stimuli, trial templates, adaptive methods, device roles and a tree of nodes, each lowered to ysp/trials.h, ysp/timeline.h, ysp/response.h, ysp/gfx.h and the method headers; and the data set the player writes.

Status: format versions 1 and 2 are decided (D1 to D15 and part 3).
ysp/experiment.h reads both, and the pack tool stores a definition's
canonical bytes. The player lowers both and runs them in a real window
(measured on the Linux X11 desktop only) and on the simulated display;
a version 2 signal role takes its adapter from the rig profile.
ysp/dataset.h writes the data set. The designer ([designer.md](designer.md))
edits a project's definition and tables; its Status paragraph says which
steps are built.
