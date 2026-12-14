# ysp/dpx.h

Status: v0.1.0, 2026-12-13. The device side of VPixx hardware (DATAPixx 1,
2 and 3, VIEWPixx, the PROPixx and its controller, the TRACKPixx host
device) on the ysp_rt clock, with VPixx's libdpx loaded at run time. This
is rank 8 of `docs/devices_spec.md` section 14.1 and its VPixx rows in
section 10. The header's manual is the reference; this page has the
how-to guides, the decisions, the sources and the measurements. Section
"Sub-frames in ysp/gfx.h" was the design; ysp/gfx.h 0.23.0 and
ysp/screen.h 0.21.0 built it (2026-12-13), with the changes that section
lists.

No VPixx device was attached during this work. Each claim on this page
says whether it was measured, read in a VPixx source, or is an
assumption.

## Tutorial: list the devices and read the clock

1. Install VPixx Software Tools. On Linux it installs `libdpx.so` and the
   `vpixx-device-server` service, which owns the USB device.
2. Build the example: `cmake --preset linux` and
   `cmake --build --preset linux --target dpx_info`.
3. Connect the device and run `dpx_info --seconds 10`.

The program prints the devices that libdpx finds, the identity of the
I/O device (model, firmware, RAM, serial), the video state (mode, size,
measured frame period, sequencer program), the sub-frame layout of that
program, each input event, the round-trip counts and times by kind, the
clock fit (offset, ppm, width) and the CPU time of the reader thread.

| Exit | Meaning |
|---|---|
| 0 | The device opened and the run completed |
| 1 | libdpx loaded, but no device answered (the reason is printed) |
| 2 | libdpx was not found, or the arguments are wrong |

`--key dpx:<serial>` opens one device by its serial. `--pulse` sends a
1 ms pulse on DOUT once each second, for a scope or a loopback.

## How-to: get libdpx

`ysp/dpx.h` does not link libdpx and includes no VPixx header. It loads
the library when `ydpx_lib_open()` runs:

| Platform | Names it tries, in order |
|---|---|
| Windows | the `path` argument, `%YSP_DPX_PATH%`, `libdpx.dll` |
| Linux | the `path` argument, `$YSP_DPX_PATH`, `libdpx.so`, `/usr/local/share/VPixx Software Tools/Software Tools/libdpx/lib/libdpx.so` |
| macOS | the `path` argument, `$YSP_DPX_PATH`, `libdpx.dylib` |

`"@self"` (`YDPX_LIB_SELF`) takes the functions from the program, for a
program that links libdpx. The tested build is the `libdpx.so` of VPixx
Software Tools of 2024-10-23 (`vpixx-device-server` release_9.1). libdpx
has no version function, so the header requires that build's symbols: 37
required functions, and 33 optional ones in feature groups. All 70 are in
that build. The Windows and macOS names were not checked against a
VPixx install.

## How-to: measure a device

Run these on the rig, one at a time, with nothing else running:

1. `dpx_info --seconds 60`. Record the `UPDATE` round trip (p50, max),
   the fit's width and ppm, and the reader's CPU time.
2. `dpx_info --seconds 60 --pulse` with DOUT 0 on a scope channel and a
   RESPONSEPixx button wired to the same scope. Compare the pulse width
   to 1 ms, and the time of each pulse's MARK record to the scope.
3. For a tier, see [What a loopback must measure](#what-a-loopback-must-measure).

## The transport

On Linux, libdpx does not talk USB. Each register call is a request over
TCP to `vpixxdeviceserver` (service `vpixx-device-server`, user
`vpixxds`), which owns the USB device. Read on the development desktop:

- The library's ELF file has no libusb dependency. It has its own
  `libusb_*` functions over a socket (`libusb_init_socket`,
  `libusb_bulk_write_read`).
- The server listens on `0.0.0.0:9827`, so any host on the network can
  reach it. A rig on a shared network should block that port.
- In a network namespace with no server (`unshare -rn`), libdpx prints
  "Unable to connect to server!" to stdout and `DPxOpen()` returns -2.
  There is no direct-USB fallback. `ydpx_open()` reports "no VPixx device
  server".
- With the server and no device, `DPxOpen()` returns -2 (no device) in
  1.0 to 1.1 ms (3.3 ms the first time), and `DPxGetError()` stays 0. So
  the header checks the return value and `DPxIsReady()`, not only the
  error.

The cost of a register call, from libdpx.h's own comments (a Mac Pro, not
measured here): `DPxWriteRegCache()` about 125 us (one USB microframe),
`DPxUpdateRegCache()` (write and read back) about 250 us. The
`*AfterVideoSync` variants are held by the device until the leading edge
of the next vertical sync.

Measured: the server's own floor. A raw request to the server (4 bytes
out, a 6-byte reply, after the hello) over 5000 round trips, i5-14500 (20
CPUs), Debian 12, kernel 6.11.5 liquorix, load 0.07, no device:

| Socket | p50 | p90 | p99 | max |
|---|---|---|---|---|
| default (libdpx does not set TCP_NODELAY) | 8.8 to 8.9 us | 8.9 to 9.4 us | 11.0 to 11.2 us | 59 to 65 us |
| TCP_NODELAY | 8.8 to 8.9 us | 9.0 us | 14.1 us | 41 us |

So the server adds about 9 us to each call; the USB transfer behind it is
the larger part, and it is not measured. The server runs at normal
priority, so under load its scheduling adds to each round trip. That is
one reason the clock fit keeps the tightest pair of each bucket.

What each call of the header costs, in round trips:

| Call | Round trips |
|---|---|
| a poll (reader thread, 1 ms) | 1 `DPxUpdateRegCache()`; 1 `DPxReadRam()` more when the DIN log has new records (up to 4000 bytes) |
| `ydpx_out_set()` | 1 `DPxWriteRegCache()` |
| `ydpx_out_pulse()` | 1 `DPxWriteRegCache()`; 1 `DPxWriteRam()` more for a code of 256 or more |
| `ydpx_out_vsync()`, `ydpx_out_flip()` | 1 `DPxWriteRegCacheAfterVideoSync()`. The next round trip of any caller waits for the sync, up to one frame |
| a configuration call | 1 `DPxUpdateRegCache()` (write and read back); `DPxSetPPxDlpSeqPgrm()` contains 1 more |
| `ydpx_open()`, a reconnect | `DPxOpen()`, identification, and the setup in one batch |

`ydpx_stats_get()` counts each kind (`YDPX_RT_*`) with its total and
maximum time, so `dpx_info` shows the real cost on a rig.

## Decisions

### A standalone header, like ysp/net.h

`ysp/device.h` is built for byte streams: a transport, a decoder in
`ysp/box.h`, a reader that parses bytes. libdpx is a register API with
its own global state, so it does not fit `ydev_desc`. `ysp/dpx.h` copies
the parts of the model that apply (the states and their numbers, the
match key, the reader thread or manual polling, the BRACKET fit, the
sink, the records) and changes nothing in `ysp/device.h`. Its records use
`YRT_SRC_DEVICE` with aux = the role's index, so they sit with
`ysp/device.h`'s records of the same rig. Kinds 1, 2, 3 and 5 have the
layouts of `YDEV_REC_STATE`, `_GAP`, `_TEXT` and `_OUT`; kinds 64 and up
are this header's. With `ysp/device.h` included first, `ydpx_role()`
finds a role's index, as `ynet_role()` does.

Rejected: a `ydev_transport` for libdpx. It would carry no bytes, and
every output would need a back channel to the instance.

### One instance per library

libdpx keeps one selected device, one register cache and one last error
for the process. The table (`ydpx_lib`) holds one lock that every libdpx
call takes, and one instance can use a table at a time. Every entry
point selects the device it needs first and restores nothing: a restore
is useless when every caller selects. The mutation `dpx-46` (no select
in the poll) is killed by a test that selects another device between
calls.

`DPxSelectDevice()` is a local call: the disassembly of the 2024-10-23
build shows a look-up in libdpx's device table and no socket call. But
it has side effects when the device is absent: it prints "ERROR: Invalid
device for current operation" to stderr, sets libdpx's error to -1012,
keeps the absent device as the user's selection and sets the system
selection to -2. `DPxDetectDevice()` is the same table check with no side
effect. So every select in the header comes after a detect: the
identification, `ydpx_list()`, `ydpx_with()` and each entry point's
select. A device gone from the table makes the poll's detect fail: the
instance goes LOST at once, with no ERROR line. The fake libdpx models
these side effects and counts the lines the real one would print; the
tests require 0, on a DATAPixx3 rig and on a VIEWPixx alone (three absent
models probed before it).

`DPxGetSerialNumber()` indexes the table by the system selection with no
check. `DPxSelectDevice()` and each register getter set that selection
from the user's, and set it to -2 when the device is absent, so the
header reads the serial only right after a select that succeeded.

### The clock: continuous pairs

Each poll is a BRACKET pair: the ysp_rt time after `DPxUpdateRegCache()`
returns, and `DPxGetNanoTime()` from the registers it read back. The width
is the round trip. One `yrt_fit` keeps the tightest pair of each 200 ms
bucket and refuses pairs wider than 1.3 ms. The map is late by at most
the width; in practice by the read leg.

PsychDataPixx's `syncClocks` also brackets a register write
(`DPxSetMarker()`, then `DPxUpdateRegCache()` with `GetSecs` before and
after). It runs in bursts of up to 0.5 s, keeps the smallest offset, and
fits a line over all samples after the session. Here the pairs cost
nothing more: the poll reads the registers anyway. The map is online, and
the fit's CLOCK records allow the same offline refit. Rejected for now:
the marker method of PsychDataPixx, which needs two round trips a pair.
Measure it against the continuous pairs on a device before adding it.

Open: where the device samples its clock inside `DPxUpdateRegCache()`.
If it is not near the end of the round trip, the map has a fixed bias
that only a loopback can find.

### Every output has a device time

Each output also calls `DPxSetMarker()` in the same register write. The
device latches its clock when the write takes effect. The next poll reads
the marker and writes a MARK record with the device time and its ysp_rt
map. A vsync output's marker is the time of the sync. One marker
register exists: a second output before the poll takes it over, and
`marks_lost` counts it.

### Pulses from the DOUT schedule

`ydpx_out_pulse()` times both edges on the device: the DOUT schedule
plays the pair [code, 0] from RAM at a rate equal to the width (NANO
units, 100 ns to 4.29 s). A table of codes 0 to 255 is written at open,
so a pulse is one register write. The schedule drives DOUT 15:0 only, all
16 bits (libdpx.h). `ydpx_out_set()` drives any of the 24 bits.

A pulse ends at 0, so a `ydpx_out_set()` of bits 15:0 while a pulse runs
is undone at the pulse's end. The header documents this and does not
change it: an idle code equal to the current set value would need a
`DPxWriteRam()` round trip for each pulse, or a 1 KB table write for
each set, and a pulse overwrites bits 15:0 at its start anyway, so set
levels and pulses on the same bits have no clear meaning. Keep levels on
DOUT 23:16 when pulses share the port.

### A vsync write from the caller

`ydpx_out_vsync()` writes from the calling thread, not through a queue.
The device holds the write until the sync, so the call returns at once,
but the next round trip waits up to one frame. The reader's poll can then
be one frame late. With `ysp/screen.h`, `ydpx_trigger_channel()` makes a
trigger channel that calls it; an offset of about minus half a frame puts
the write before the vblank it is for. Open: whether the device server
blocks the next round trip on real hardware, as libdpx.h implies.

### Other decisions

- Open is synchronous. `ydpx_open()` returns false with the reason when no
  device answers. A reconnect runs on the reader thread.
- The DIN log is read as raw 10-byte records (a uint64 ns timetag and a
  uint16 datum, little-endian, from VPixx's `dpxdemo_simon.c`), not
  through libdpx's `DinLog` structs, to keep the struct ABI out. A read
  takes whole records only, as pypixxlib does: a write address inside a
  record (one being written) waits for the next poll, and
  `ydpx_stats.din_torn` counts it. A read takes at most 400 records
  (4000 bytes) and stops at the ring's end; a larger backlog takes more
  polls.
- Configuration is stored only when the device took it (the read back
  agrees; for the CLUT, which has no read back, when libdpx reports no
  error). A refused value is not written again by later calls or a
  reconnect. The CLUT is stored and written again after a reconnect: a
  power cycle resets it, and the failure would be a silent luminance
  error.
- An output, a configuration call or `ydpx_with()` on a LOST instance
  returns `YDPX_ERR_STATE` without the libdpx lock, which a reconnect
  holds through `DPxOpen()` and the setup. Measured on the fake with a
  40 ms `DPxOpen()`: at most 0.3 us. A failed setup's message goes to a
  TEXT record ("setup"), not to `ydpx_error()`, which the reader thread
  does not write.
- The device table of libdpx (`stDeviceTableForPython`) is not used. The
  header in libdpx.h has 15 ints, pypixxlib's copy 14: the ABI is not
  known. Identification detects each device class in turn instead.
- `DPxGetSerialNumber()` is exported, but it is not in libdpx.h. It reads
  a table indexed by the selected device, so the header calls it only
  with a device selected. `ydpx_cap()` gives TRY for it.
- Analog input (the ADC) is not built. It is a stub in the manual.
- No Python binding. The tier is UNKNOWN until a loopback.

## Capabilities

`ydpx_cap(ident, feat, &why)` gives YES, NO (with the reason) or TRY
(VPixx says nothing for that model: the read back decides). The source
of each row is libdpx.h's comment on the function.

| Feature | libdpx functions | YES | TRY | NO |
|---|---|---|---|---|
| `PIXEL` (Pixel Mode, RGB) | `DPxEnableDoutPixelMode` | VIEWPixx rev 31 and later | DATAPixx, DATAPixx2, DATAPixx3, PROPixx controller | the PROPixx, TRACKPixx and IO-Hub (no video processor with DOUT) |
| `PIXEL_GB` | `DPxEnableDoutPixelModeGB` | VIEWPixx rev 48 and later | DATAPixx, DATAPixx2, DATAPixx3, PROPixx controller | as `PIXEL` |
| `PIXEL_B` | `DPxEnableDoutPixelModeB` | DATAPixx3 rev 27 and later | DATAPixx, DATAPixx2, VIEWPixx, PROPixx controller | as `PIXEL` |
| `PSYNC` | `DPxSetVidPsyncRasterLine`, `DPxEnableVidPsyncSingleLine`, `DPxEnableVidPsyncBlankLine` | the video processors: DATAPixx 1 to 3, VIEWPixx, PROPixx controller | | others |
| `VIDEO` | `DPxSetVidMode`, `DPxSetVidClut`, `DPxGetVidVPeriod` | as `PSYNC` | | others |
| `SEQ` | `DPxSetPPxDlpSeqPgrm`, `DPxGetPPxDlpSeqPgrm`, `DPxEnablePPxRearProjection`, `DPxEnablePPxCeilingMount` | a PROPixx, rev 6 and later; each program has its own floor (`ydpx_seq_min_rev()`) | | no PROPixx |
| `SERIAL` | `DPxGetSerialNumber` | | all | |
| `DIN_LOG`, `DOUT_SCHED` | `DPxSetDinBuff`, `DPxEnableDinLogTimetags`, `DPxSetDoutSched`, ... | the I/O devices | | others |

`GREY_480` (PROPixx rev 58) has no value in libdpx.h or pypixxlib, so the
header does not offer it.

## Sub-frames

`ydpx_subframes_get(prog, w, h, period_ns, orient, &sf)` describes what the
PROPixx shows of one input frame. It is pure: no libdpx, no GL. The onsets
come from the period the caller gives, which should be the device's
measurement (`ydpx_video()`, `DPxGetVidVPeriod()`), never a nominal rate.

| Program | n | Layout | Source |
|---|---|---|---|
| QUAD4X | 4 | Q1 top left, Q2 top right, Q3 bottom left, Q4 bottom right, each w/2 x h/2, shown in that order, each full screen. Onset k * T / 4 | PsychProPixx.m (`quadrants`, `mod(phaseid, 4)`); VPixx PTB demo 2.20 |
| QUAD12X | 12 | The red channel of Q1 to Q4, then green, then blue; each shown as grey. Onset k * T / 12 | PsychProPixx.m (`dstColorMask`); VPixx PTB demo 2.21 |
| RGB, RGB2, RGB_CAL_HBD | 1 | the full frame | |
| RGB240, RGB180 | 1 | the full frame, lit for 1/2 or 2/3 of the frame (`PARTIAL`) | pypixxlib, said of 120 Hz only (`DOC_120HZ`) |
| RB3D | 3 | blue (left eye) 1.2 ms, red (right eye) 2.4 ms, blue 1.2 ms, then dark | the Application Guide, for 120 Hz only |
| GREY3X, GREY720, CUSTOM | | `YDPX_ERR_UNSUPPORTED` | VPixx gives the input size and rate, not the layout |

`latency_ns` is one period, an upper bound. VPixx's Application Guide
states that the PROPixx waits for a complete frame before it shows it.
A frame is complete when its last active line arrives, about
VActive / VTotal of a period after its first line, not a full period:
at 1080 of 1125 lines and 8.33 ms that is 0.33 ms less, half a QUAD12X
slot. Where the device starts to show inside that interval is not
known, so the header gives the bound and `ydpx_video()` gives `vtotal`;
a photodiode gives the offset.

Unverified, each an assumption the header marks with a flag:

- **Equal slots** (`EQUAL_SLOTS`). k * T / n is the even split. No VPixx
  source gives the slot times, and DLP bit planes may not split evenly.
- **Flips** (`FLIP_X`, `FLIP_Y`). Rear projection mirrors left to right.
  The sources disagree on the ceiling mount: libdpx.h and pypixxlib say
  "upside down" (both axes); the Application Guide says vertical only.
  The header sets both. The header assumes that a flip mirrors each
  sub-frame's image and does not change which quadrant shows when.
- **RGB240, RGB180 and RB3D at other rates.** Their times are given for
  120 Hz only. At another period the onsets and lengths are -1.

The encoders are the CPU references for the video modes:

| Mode | Layout | Encoder | Checked against |
|---|---|---|---|
| M16 | red the high byte, green the low byte, blue an overlay index | `ydpx_m16_encode()`, `_decode()` | Psychtoolbox's Mono++ shader (r = floor(index / 256), g = mod(index, 256)) |
| C48 | two input pixels per color: the even pixel holds the three high bytes, the odd pixel the low bytes; half the width | `ydpx_c48_encode()`, `_decode()` | Psychtoolbox's Color++ shader (`floor(x * 65535 + 0.5)`) |

`ydpx_u16_from_unit()` is the C48 rounding. The L48 encoder (red indexes
a 256-entry 16-bit CLUT) is not built; `ydpx_vid_clut()` loads the CLUT.

## TRACKPixx

The gaze stream belongs to `ysp/eye.h`. A TRACKPixx backend there sits on
`ysp/dpx.h`: it opens the system with `ydpx_open()`, finds the `TPx*`
functions with `ydpx_lib_sym()`, calls them inside `ydpx_with(dev,
YDPX_DEVSEL_TPX, fn, ctx)` (the libdpx lock held, the TRACKPixx
selected), and maps the tracker's device-clock times with `ydpx_map()`.
`ysp/dpx.h` adds no gaze types.

## Sub-frames in ysp/gfx.h

Built in ysp/gfx.h 0.23.0 and ysp/screen.h 0.21.0 (2026-12-13; design
notes and measurements in [gfx.md](gfx.md#v0230-sub-frames-propixx-quad4x-and-quad12x)
and [screen.md](screen.md#sub-frames-v0210)). What the build changed
from the plan below:

- A scissor and an offset in each stimulus's placement, not a viewport:
  the stimulus programs compute local coordinates from `gl_FragCoord`,
  which a viewport does not move, so a viewport would change every
  program.
- C48 keeps a full-size scene; the output stage takes the mean of each
  column pair in linear light. A w/2 scene would need non-square
  coordinates in every stimulus.
- M16 and C48 take an RGBA32F scene, not the RGBA16F one this section's
  plan assumed: half floats hold 11 bits near 1. It costs 2 to 3 times
  the GPU time on blend-heavy frames (gfx.md, v0.23.0).
- The NOISE key takes the channel only with one-channel sub-frames, in a
  second output program: the extra branches in the 8-bit program cost
  GPU time on the RX 6600 (measured).
- The layout reaches screen.h as `yscr_subframes`, the caller's data;
  gfx.h has a copy of this header's QUAD table
  (`ygfx_subframes_quad()`), checked against it by `test_gfx`.
- T is checked against screen.h's measured period, not
  `DPxGetVidVPeriod()` (screen.h does not read the device): over 1%
  refused, over 200 ppm a warning. Pass `ydpx_video()`'s measured period
  to the layout.
- The GPU cost was measured on the desktop's RX 6600 and UHD 770; the
  estimates below are superseded. On the RX 6600, gabors x 1000 at
  QUAD12X miss 8.33 ms at p99 (8.5 to 8.7 ms); everything else measured
  fits.

The plan as it was approved follows. It was based on the gfx.h v0.9
output stage (`docs/gfx.md`, "Frame cost" and "Render targets") and the
`ysp/screen.h` flip hooks (`docs/screen.md`, "Flip hooks (v0.3.0)" and
"What VPixx devices read from the frame").

### What exists

- gfx.h draws stimuli into an RGBA16F scene in linear device RGB. One
  output stage reads each scene pixel once, applies a per-channel CLUT,
  an optional dither (NONE, ORDERED, NOISE), quantizes to 8 bits and
  writes the back buffer. Only `YGFX_OUT_8` opens; `OUT_10`, `MONO_PP`
  and `COLOR_PP` are refused.
- "Nothing reads a clock": a frame is a function of the `yscr_frame`
  given to `begin()` (onset, period, index, vblank).
- Render targets hold scene-space linear values. The CLUT and dither run
  once, in the output stage.
- screen.h's slots write the Pixel Mode code into the top-left pixel and
  the pixel sync line on scanline 0 from x = 10. Its trigger channels
  fire a callback before a flip's deadline, once per flip.

### PsychProPixx, the reference

The user draws each sub-frame into an offscreen window of w/2 x h/2.
`QueueImage` blits it 1:1 into its quadrant (no filtering) and, at 12x,
with a color mask that writes one channel. After n images it flips. That
is n targets plus a packing pass.

### Composition: viewport draws into the scene

Proposed: gfx.h draws each sub-frame straight into its quadrant of the
existing scene target, with a viewport (and at 12x a color write mask),
then runs the output stage once. The PROPixx shows a quadrant at w/2 x
h/2, so drawing at that size needs no resample.

- QUAD4X: 4 viewports. The fill equals one full frame. The CPU work per
  stimulus is 4 times larger (one `draw()` per sub-frame).
- QUAD12X: each quadrant 3 times, with the color mask on R, G or B, and
  alpha masked. The fill equals 3 full frames. The CPU work is 12 times
  larger. The scene's alpha is never read, so a shared alpha is safe.
- The output stage is unchanged: one pass over w x h.
- A stimulus that does not change between sub-frames goes into a render
  target once and is drawn as an image in each sub-frame. That gives
  PsychProPixx's reuse with no new pass.

Rejected: n separate targets and a packing pass, as PsychProPixx does.
It costs the same draws, plus n textures (12 x RGBA16F at 960 x 540 is
50 MB) and a pass that reads 1 (4x) or 3 (12x) full frames more. It has
no gain over viewports plus render targets.

GPU cost, an estimate from `docs/gfx.md` (Iris Xe, 1920 x 1200, not a
sub-frame run): the empty frame (scene clear and output stage) is 0.46 to
1.15 ms, and it does not change with n. At QUAD4X the draws cost about
one frame's fill; at QUAD12X about 3. The budget is the input frame at
120 Hz, 8.33 ms, for all n sub-frames. "gabors x 100" is 1.33 to 1.72 ms
a frame, so it adds about 0.6 to 0.9 ms over the empty frame; at QUAD12X
the estimate is about 3 ms. "gabors x 1000" (9.3 to 11.2 ms) misses the
8.33 ms budget at any n. These are estimates, not measurements. Measure:

1. `examples/gfx/bench.c` with a sub-frame mode, n = 1, 4 and 12, at
   1920 x 1080 on the rig's GPU: GPU and CPU time per input frame for the
   empty frame, gabors x 10, x 100 and x 1000, and dots x 10000.
2. The same with the static part in a render target.
3. A photodiode on each quadrant at QUAD4X and QUAD12X: the onset of each
   sub-frame against k * T / n plus the latency, and each slot's length.

### Time: sub-frame onsets

Sub-frame k of an input frame shows at

    t_k = f.onset + latency_ns + onset_ns[k]     (onset_ns[k] = k * T / n)

where f.onset is screen.h's predicted onset and T is the measured period.
A stimulus drawn for sub-frame k takes its phase from t_k, as a drifting
carrier now takes it from f.onset. gfx.h gets a sub-frame call, for
example `ygfx_subframe(g, k)`, that sets the viewport, the mask and the
coordinate transform of quadrant k, and gives t_k and the sub-frame index
f.index * n + k.

Frame-counted windows shrink: a window of m sub-frames is m * T / n,
2.08 ms per count at QUAD4X and 0.69 ms at QUAD12X (T = 8.33 ms). The
timeline converts durations in seconds to sub-frame counts at T / n. A
response can change the stimulus only from the next input frame: the
decision step stays T, plus the latency.

### What screen.h must report

- The sub-frame layout: n, `latency_ns`, the slot onsets. screen.h stays
  device-free; the caller gives it the `ydpx_subframes` values (a
  proposed `yscr_set_subframes()`), and each flip record then has t_k for
  each k.
- T from its own flip records, checked against `DPxGetVidVPeriod()`. A
  difference of more than a few ppm is a log entry.
- Pixel Mode: the device reads the top-left pixel of the input frame,
  which is Q1's top-left pixel. So one code per input frame, tied to
  sub-frame 0. No code can mark sub-frames 1 to n - 1. At QUAD12X the
  pixel's R, G and B are in sub-frames 0, 4 and 8, so the code shows in
  3 sub-frames. The slot is unchanged.
- Pixel sync: scanline 0 is in Q1 and Q2, so the line shows in sub-frames
  0 and 1 (and 4, 5, 8, 9 at 12x). Unchanged.
- The flip hooks fire once per input frame; that does not change. A DOUT
  edge at sub-frame k needs the DOUT schedule started at the vsync with a
  delay of `latency_ns + onset_ns[k]`. That is a later `ysp/dpx.h`
  output, not built.

### Gamma, the CLUT and dither

- QUAD12X shows each channel's value as grey (white light), so the
  transfer function is the grey mode's, not a gun's. The output stage
  uses one grey CLUT for all three channels. Calibrate in QUAD12X, with
  the photometer reading one slot at a time (the other 11 at 0) or all
  slots at one value; check with a photodiode that the 12 slots give the
  same light for one code. Each slot has fewer DLP bit planes than a
  120 Hz frame, so the grey depth at 1440 Hz may be less than 8 bits.
  Measure it before a CLUT claims more.
- The dither runs per channel, per pixel. ORDERED gives the same pattern
  in all sub-frames. NOISE: check that its key includes the channel, or
  the R, G and B sub-frames of one pixel get the same offset.
- M16 and C48 are the existing `YGFX_OUT_MONO_PP` and `YGFX_OUT_COLOR_PP`
  (same byte layout as Bits# Mono++ and Color++). They quantize to 16
  bits: `code = floor(v * 65535 + t)`, with the CLUT in R32F. C48 halves
  the width: the scene is w/2 x h and the output stage writes 2 pixels
  for each scene pixel. The reference encoders above are the test oracle.
  Open: whether the PROPixx accepts M16 or C48 input with QUAD4X or
  QUAD12X. No VPixx source says so; `ydpx_cap()` does not cover it.

### The 500 Hz target

The 500 Hz target is a 2 ms frame. QUAD4X gives 480 Hz, slots of 2.08 ms,
the nearest VPixx rate; 500 Hz exactly is not possible with it. But the
GPU frame stays the 120 Hz input frame: the frame loop has 8.33 ms for 4
sub-frames, not 2 ms for one. Stimuli inside an input frame are planned
ahead. A gaze-contingent change at 480 Hz is not possible this way.

### What the plan changes

- gfx.md output stage: a grey CLUT mode, `MONO_PP` and `COLOR_PP` open,
  16-bit quantization, the channel in the NOISE dither's key. The pass
  stays one pass.
- gfx.h frame model: a sub-frame call with viewport, mask, transform and
  t_k. "Nothing reads a clock" stays true: t_k is a function of the
  `yscr_frame` and the layout.
- screen.md flip hooks: none. The records gain sub-frame onsets; Pixel
  Mode and pixel sync stay once per input frame.

## What a loopback must measure

A VPixx source gets a tier from a loopback on the rig, not from this page:

- **Clock.** A RESPONSEPixx button or a TTL edge into DIN, also into a
  reference (a photodiode board or a scope on the ysp_rt clock): the
  event's t against the reference. That gives the fit's bias and spread.
- **Outputs.** `ydpx_out_pulse()` into a reference: the edge against the
  MARK record's map, and the width against the asked width.
- **Vsync outputs and Pixel Mode.** The DOUT edge against a photodiode on
  the screen: the per-rig offset (`docs/devices_spec.md` gives one frame
  on the PROPixx at 120 Hz, from VPixx).
- **Sub-frames.** A photodiode at each quadrant at QUAD4X and QUAD12X
  (the next section).

## What a PROPixx and a photodiode must measure

The sub-frame code ran without a PROPixx. Its timing tier is UNKNOWN
until these are measured on the rig, one at a time, with `gfx_subframes`
or a script like it (one code in one sub-frame at a time):

1. Each sub-frame's onset against t_k = f.onset + latency_ns +
   onset_ns[k], at QUAD4X and QUAD12X. The projector shows every
   quadrant on the whole screen, so one photodiode position sees every
   slot. This gives latency_ns (the layout's default is one period, an
   upper bound) and whether onset_ns[k] = k T / n holds.
2. Each slot's length, whether the slots are equal, and the dark time
   between them.
3. At QUAD12X, the light of each of the 12 slots for one code: one grey
   CLUT is right only if they match.
4. The grey bit depth at 1440 Hz: the steps of one code near black and
   near white, before a CLUT claims 8 bits.
5. The quadrant order with the rear and ceiling flips (Open questions).
6. Whether the PROPixx takes M16 or C48 input in QUAD4X or QUAD12X.
7. Pixel Mode's code and the pixel sync line at QUAD4X and QUAD12X: the
   code is in sub-frame 0's quadrant (at QUAD12X in sub-frames 0, 4 and
   8).
8. T from `ydpx_video()` against screen.h's measured period over a
   session: the ppm that the warning's 200 ppm bound should be.

## Results

On 2026-12-13, the Linux desktop: i5-14500 (20 CPUs), Debian 12, kernel
6.11.5 liquorix, gcc 12.2. libdpx of VPixx Software Tools 2024-10-23
with its server running, no VPixx device.

| Check | Result |
|---|---|
| `tests/adapt/dpx_test.c` | 935 checks pass as C11, -O2. Against a fake libdpx (`tests/adapt/dpx_fake.h`): a device clock 50 ppm fast with round-trip jitter, the DIN log (a write address inside a record; a backlog of 1000 records across the ring's end), the DOUT schedule, Pixel Mode, pixel sync, video and sequencer registers, a refused value not stored, the CLUT after a power cycle, unplug and replug, a wrong serial, libdpx's select side effects (0 ERROR lines on a DATAPixx3 rig and on a VIEWPixx alone), the reader thread for 2 s, 300 outputs from a second thread during the polls (no overlapping round trips), an output while a reconnect holds the lock. The loader against the fake built as a module, with and without a required function. The real libdpx: the open fails with the reason |
| The fake's clock | 20 s at +50 ppm, a 150 us read leg, 0 to 60 us of jitter a leg: the map minus truth 150.0 to 150.1 us (the read leg, as the design says), the fit at -50.003 ppm |
| The reader on the fake | 2101 polls in 2.10 s at 1 ms: 1.2 to 5.2 us of CPU a poll over 4 runs (0.1 to 0.5 % of a core), the longest poll 3 to 16 us. The fake has no socket, so this is the header's own cost, not libdpx's |
| ASan and UBSan; ThreadSanitizer | Clean, both under `setarch -R` (932 and 935 checks; TSan 3 runs). The real-libdpx part is skipped under ASan: libdpx leaks 424 bytes in `getaddrinfo` |
| Compile checks | `tests/compile/dpx.c` as C99 and C11, `dpx.cpp` as C++17, `-Werror` |
| Mutants (`tests/mutate/dpx.toml`) | 57 of 57 killed. The first run left `dpx-09` (a second error check) and `dpx-46` (selection restores) alive: both were dead code, now removed. `dpx-47` to `dpx-57` (2026-12-13, after a review) cover the detect before each select, the serial read, whole DIN records, a read across the ring's end, the CLUT after a reconnect, a refused value, an output outside the lock and an output while LOST |
| `dpx_info` | Exit 1 here (no device), exit 2 in CI (no libdpx) |

## Not built

- Analog input (the ADC): a stub.
- `DPxWriteRegCacheAfterPixelSync` outputs.
- The L48 encoder.
- The GREY3X and GREY720 layouts.
- A DOUT edge at sub-frame k.
- A sub-frame layout of the caller's own in the Python and MEX bindings
  (they take n 4 or 12). Render targets are not bound, so a binding
  draws static content again in each sub-frame.
- A Python binding, a parameter table, a rig-profile family.

## Open questions

- Where the device samples its clock inside `DPxUpdateRegCache()` (the
  fit's bias).
- The ABI of libdpx's device table.
- Whether the ceiling and rear flips change the quadrant order.
- Whether the vsync write blocks the next round trip on real hardware.
- Pixel Mode on models other than VIEWPixx and DATAPixx3 (TRY).
- The value of `GREY_480`.
