# ysp/dpx.h

`ysp/dpx.h` is the device side of VPixx hardware (DATAPixx 1, 2 and 3,
VIEWPixx, the PROPixx and its controller, the TRACKPixx host device) on
the ysp_rt clock, with VPixx's libdpx loaded at run time. Its plan is
`docs/devices_spec.md`, section 10 (the VPixx rows) and section 14.1. The
header's manual is the reference; this page has the how-to guides, the
design, the decisions, the sources and the measurements. ysp/gfx.h and
ysp/screen.h draw and time the PROPixx's sub-frames from this header's
layout ([Sub-frames in ysp/gfx.h](#sub-frames-in-yspgfxh)).

The machine for every number on this page, unless a row says otherwise,
is the Linux desktop: an i5-14500 (20 CPUs; P-cores 0 to 11, E-cores 12
to 19), Debian 12, kernel 6.11.5 liquorix, gcc 12.2, with the `libdpx.so`
of VPixx Software Tools of 2024-10-23 (`vpixx-device-server` release_9.1)
and its server running. The GPU numbers come from its RX 6600 and UHD 770.
No VPixx device was attached. Each claim on this page says whether it was
measured, read in a VPixx source, or is an assumption.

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
1 ms pulse on DOUT once each second, for a scope or a loopback. `--pulse`
refuses `--seconds` below 2 (exit 2): the first pulse is 1 s in.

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
`vpixxds`), which owns the USB device. Read on the Linux desktop:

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

The server itself adds about 9 us to each call
([The device server's round trip](#the-device-servers-round-trip)); the
USB transfer behind it is the larger part, and it is not measured. The
server runs at normal priority, so under load its scheduling adds to each
round trip. That is one reason the clock fit keeps the tightest pair of
each bucket.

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

## Capabilities

`ydpx_cap(ident, feat, &why)` gives YES, NO (with the reason) or TRY
(VPixx says nothing for that model: the read back decides). The source
of each row is libdpx.h's comment on the function, and for `PIXEL`,
`PIXEL_GB` and `PIXEL_B` also libdpx's code
([Pixel Mode and the device selection](#pixel-mode-and-the-device-selection)).
libdpx.h gives rev 28 for `DPxDisableDoutPixelModeB` and 27 for the other
two; the header uses 27 for all three.

| Feature | libdpx functions | YES | TRY | NO |
|---|---|---|---|---|
| `PIXEL` (Pixel Mode, RGB) | `DPxEnableDoutPixelMode` | VIEWPixx rev 31 and later | DATAPixx2, DATAPixx3, PROPixx controller | the DATAPixx (libdpx's RGB and GB functions take devsel 20 to 59 only and fail with -1012 on it); the PROPixx, TRACKPixx and IO-Hub (no video processor with DOUT) |
| `PIXEL_GB` | `DPxEnableDoutPixelModeGB` | VIEWPixx rev 48 and later | DATAPixx2, DATAPixx3, PROPixx controller | as `PIXEL` |
| `PIXEL_B` | `DPxEnableDoutPixelModeB` | DATAPixx3 rev 27 and later | | every other device: libdpx's B functions select a DATAPixx3 themselves and fail with -1012 without one |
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
The M16 encoder writes four pixels as three 32-bit words in the host's
byte order, which a run-time test picks
([Decisions: the header](#decisions-the-header)). No big-endian machine
was available, so the big-endian order is not tested.

## TRACKPixx

The gaze stream belongs to `ysp/eye.h`. A TRACKPixx backend there sits on
`ysp/dpx.h`: it opens the system with `ydpx_open()`, finds the `TPx*`
functions with `ydpx_lib_sym()`, calls them inside `ydpx_with(dev,
YDPX_DEVSEL_TPX, fn, ctx)` (the libdpx lock held, the TRACKPixx
selected), and maps the tracker's device-clock times with `ydpx_map()`.
`ysp/dpx.h` adds no gaze types.

## How the header works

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

Open is synchronous: `ydpx_open()` returns false with the reason when no
device answers. A reconnect runs on the reader thread.

### Loading libdpx

libdpx exports its own copies of 39 libusb functions
(`libusb_get_device_list` among them) but not `libusb_init`. A host that
already has the system libusb-1.0 in its global scope (Octave 7.3 loads
it; MATLAB ships its own) takes libdpx's calls to those functions, and
`DPxOpen()` ends the process in `libusb_get_device_list`. So on glibc the
header loads libdpx with `RTLD_DEEPBIND`, which binds libdpx to its own
symbols first. The sanitizer runtimes (AddressSanitizer, ThreadSanitizer,
MemorySanitizer) refuse the flag, so a sanitizer build loads without it;
`YDPX_NO_DEEPBIND` also turns it off. macOS (two-level namespaces) and
Windows bind a library to its own symbols already.

### One instance per library

libdpx keeps one selected device, one register cache and one last error
for the process. The table (`ydpx_lib`) holds one lock that every libdpx
call takes, and one instance can use a table at a time. Every entry
point selects the device it needs first and restores nothing: a restore
is useless when every caller selects.

`DPxSelectDevice()` is a local call: the disassembly of the libdpx build
shows a look-up in libdpx's device table and no socket call. But it has
side effects when the device is absent: it prints "ERROR: Invalid device
for current operation" to stderr, sets libdpx's error to -1012, keeps the
absent device as the user's selection and sets the system selection to
-2. `DPxDetectDevice()` is the same table check with no side effect. So
every select in the header comes after a detect: the identification,
`ydpx_list()`, `ydpx_with()` and each entry point's select. A device gone
from the table makes the poll's detect fail: the instance goes LOST at
once, with no ERROR line. The fake libdpx models these side effects and
counts the lines the real one would print; the tests require 0, on a
DATAPixx3 rig and on a VIEWPixx alone (three absent models probed before
it).

`DPxGetSerialNumber()` is exported, but it is not in libdpx.h, so
`ydpx_cap()` gives TRY for it. It indexes the table by the system
selection with no check. `DPxSelectDevice()` and each register getter set
that selection from the user's, and set it to -2 when the device is
absent, so the header reads the serial only right after a select that
succeeded.

The device table of libdpx (`stDeviceTableForPython`) is not used. The
header in libdpx.h has 15 ints, pypixxlib's copy 14: the ABI is not
known. Identification detects each device class in turn instead.

An output, a configuration call or `ydpx_with()` on a LOST instance
returns `YDPX_ERR_STATE` under the state lock only, without the libdpx
lock, which a reconnect holds through `DPxOpen()` and the setup. A failed
setup's message goes to a TEXT record ("setup"), not to `ydpx_error()`,
which the reader thread does not write.

### Pixel Mode and the device selection

Read in the disassembly of the libdpx build's 70 functions that the
header loads:

- `DPxEnableDoutPixelModeB`, `DPxDisableDoutPixelModeB` and
  `DPxIsDoutPixelModeB` select the DATAPixx3 themselves (devsel 30).
  Without one they print "Invalid device for current operation" and set
  error -1012, whatever device the program selected.
- The six RGB and GB functions act on the selected device only when its
  devsel is 20 to 59 (DATAPixx2, DATAPixx3, VIEWPixx, PROPixx
  controller), or with devsel -1 on the first present of 50, 20, 30 and
  40. The range test is a `paddd` of {-30, -20, -50, -40}, then an
  unsigned compare below 10. On a DATAPixx (devsel 10) they print the
  same line and set -1012.
- The PROPixx sequencer and orientation functions select devsel 60. The
  DIN and DOUT functions call `DPxSelectSysDevice(-4)`, which takes devsel
  10 to 59 and 80 to 89 (every I/O device). The video getters and setters
  (`DPxSetVidMode`, `DPxSetVidPsyncRasterLine`, `DPxSetVidClut` among
  them) branch by device type but take any present device. None of these
  refuses an I/O device that `ydpx_open()` selects.

So Pixel Mode calls only the variants whose `ydpx_cap()` is not NO: a
variant that is NO is not enabled, disabled or read back. On a DATAPixx3
with B left in its register, off clears it. `yrig_dpx_setup()` in
`ysp/rigfile.h` refuses B off a DATAPixx3, and RGB on a DATAPixx, naming
`options.pixel_mode`. On the models where the table gives TRY, the header
keeps them to libdpx.h's table: a write to an undocumented register bit
is not a read-back test. The fake libdpx models both rules (B without a
DATAPixx3, RGB and GB outside 20 to 59) and counts RGB and GB calls
outside the table.

### The clock: continuous pairs

Each poll is a BRACKET pair: the ysp_rt time after `DPxUpdateRegCache()`
returns, and `DPxGetNanoTime()` from the registers it read back. The width
is the round trip. One `yrt_fit` keeps the tightest pair of each 200 ms
bucket and refuses pairs wider than 1.3 ms. The map is late by at most
the width; in practice by the read leg
([The header against the fake libdpx](#the-header-against-the-fake-libdpx)).

PsychDataPixx's `syncClocks` also brackets a register write
(`DPxSetMarker()`, then `DPxUpdateRegCache()` with `GetSecs` before and
after). It runs in bursts of up to 0.5 s, keeps the smallest offset, and
fits a line over all samples after the session. Here the pairs cost
nothing more: the poll reads the registers anyway. The map is online, and
the fit's CLOCK records allow the same offline refit.

Open: where the device samples its clock inside `DPxUpdateRegCache()`.
If it is not near the end of the round trip, the map has a fixed bias
that only a loopback can find.

### The DIN log

The DIN log is read as raw 10-byte records (a uint64 ns timetag and a
uint16 datum, little-endian, from VPixx's `dpxdemo_simon.c`), not through
libdpx's `DinLog` structs, to keep the struct ABI out. A read takes whole
records only, as pypixxlib does: a write address inside a record (one
being written) waits for the next poll, and `ydpx_stats.din_torn` counts
it. A read takes at most 400 records (4000 bytes) and stops at the ring's
end; a larger backlog takes more polls.

### Configuration

Configuration is stored only when the device took it (the read back
agrees; for the CLUT, which has no read back, when libdpx reports no
error). A refused value is not written again by later calls or a
reconnect. The CLUT is stored and written again after a reconnect: a
power cycle resets it, and the failure would be a silent luminance
error.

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
change it ([Decisions: the header](#decisions-the-header)). Keep levels
on DOUT 23:16 when pulses share the port.

### A vsync write from the caller

`ydpx_out_vsync()` writes from the calling thread, not through a queue.
The device holds the write until the sync, so the call returns at once,
but the next round trip waits up to one frame. The reader's poll can then
be one frame late. With `ysp/screen.h`, `ydpx_trigger_channel()` makes a
trigger channel that calls it; an offset of about minus half a frame puts
the write before the vblank it is for. Open: whether the device server
blocks the next round trip on real hardware, as libdpx.h implies.

### A failed flip-locked output

`ydpx_trigger_fn()` runs on the screen's trigger worker and drops the
result of `ydpx_out_flip()`: `ysp/screen.h`'s trigger callback returns
nothing. A flip can fail in libdpx, or be refused before libdpx (the
instance LOST, a code too wide for a pulse, a width out of range). So
every output call on an open instance, refused or not, writes one OUT
record, FAILED when it failed, and counts in `outs` and `outs_failed`.
`ydpx_stats.out_err` holds the last failure's `YDPX_ERR_*` and
`out_err_seq` that output's sequence number; a good output after it keeps
both. The trigger channel's calls (`YDPX_OUT_FLIP`) also count in `flips`
and `flips_failed`. `ydpx_open()` refuses a nonzero `desc.trigger_width_ns`
outside 100 ns to 4.29 s. The reasons are in
[Decisions: a failed flip-locked output](#decisions-a-failed-flip-locked-output).

## Sub-frames in ysp/gfx.h

ysp/gfx.h draws the PROPixx's sub-frames, and ysp/screen.h times them,
from the layout of [Sub-frames](#sub-frames). The design notes and
measurements are in [gfx.md](gfx.md#sub-frames) and
[screen.md](screen.md#sub-frames). In short:

- The layout reaches screen.h as `yscr_subframes`, the caller's data.
  gfx.h does not include this header; it has a copy of the QUAD table
  (`ygfx_subframes_quad()`), checked against it by `test_gfx`.
- gfx.h draws each sub-frame into its rectangle of the one scene, with a
  scissor and the rectangle's offset added to each stimulus's placement.
  At QUAD12X a color write mask keeps one channel. The output stage runs
  once a frame over the full input frame.
- M16 takes an R32F scene, C48 an RGBA32F one: half floats hold 11 bits
  near 1. C48 keeps a full-size scene, and the output stage takes the mean
  of each column pair in linear light.
- A stimulus that does not change between sub-frames goes into a render
  target once and is drawn as an image in each sub-frame: PsychProPixx's
  reuse without its n textures.
- T is checked against screen.h's measured period, not
  `DPxGetVidVPeriod()` (screen.h does not read the device): over 1%
  refused, over 200 ppm a warning. Pass `ydpx_video()`'s measured period
  to the layout.
- The GPU budget is the 120 Hz input frame, 8.33 ms, for all n
  sub-frames. On the RX 6600, gabors x 1000 at QUAD12X miss it at p99;
  everything else measured fits
  ([The sub-frames' GPU cost](#the-sub-frames-gpu-cost)).

### Time: sub-frame onsets

Sub-frame k of an input frame shows at

    t_k = f.onset + latency_ns + onset_ns[k]     (onset_ns[k] = k * T / n)

where f.onset is screen.h's predicted onset and T is the measured period.
A stimulus drawn for sub-frame k takes its phase from t_k.
`ygfx_subframe(k, &fk)` gives t_k and the sub-frame index
f.index * n + k. "Nothing reads a clock" holds in gfx.h: t_k is a function
of the `yscr_frame` and the layout.

A sub-frame is T / n: 2.08 ms at QUAD4X and 0.69 ms at QUAD12X
(T = 8.33 ms). A response can change the stimulus only from the next
input frame: the decision step stays T, plus the latency.

### What screen.h must report

- The sub-frame layout: n, `latency_ns`, the slot onsets. screen.h stays
  device-free; the caller gives it the `ydpx_subframes` values, and each
  flip record then has t_k for each k.
- T from its own flip records, checked against the period the caller
  gives.
- Pixel Mode: the device reads the top-left pixel of the input frame,
  which is Q1's top-left pixel. So one code per input frame, tied to
  sub-frame 0. No code can mark sub-frames 1 to n - 1. At QUAD12X the
  pixel's R, G and B are in sub-frames 0, 4 and 8, so the code shows in
  3 sub-frames. The slot is the same as without sub-frames.
- Pixel sync: scanline 0 is in Q1 and Q2, so the line shows in sub-frames
  0 and 1 (and 4, 5, 8, 9 at 12x).
- The flip hooks fire once per input frame. A DOUT edge at sub-frame k
  needs the DOUT schedule started at the vsync with a delay of
  `latency_ns + onset_ns[k]`. That output is not built.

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
  in all sub-frames. NOISE takes the channel into its key with
  one-channel sub-frames, so the R, G and B sub-frames of one pixel get
  different offsets.
- M16 and C48 are `YGFX_OUT_MONO_PP` and `YGFX_OUT_COLOR_PP` (the byte
  layout of Bits# Mono++ and Color++). They quantize to 16 bits, and the
  reference encoders of [Sub-frames](#sub-frames) are the test oracle.
  gfx.h refuses one-channel sub-frames with M16 or C48. Open: whether the
  PROPixx accepts M16 or C48 input with QUAD4X or QUAD12X. No VPixx
  source says so; `ydpx_cap()` does not cover it.

### The 500 Hz target

The 500 Hz target is a 2 ms frame. QUAD4X gives 480 Hz, slots of 2.08 ms,
the nearest VPixx rate; 500 Hz exactly is not possible with it. But the
GPU frame stays the 120 Hz input frame: the frame loop has 8.33 ms for 4
sub-frames, not 2 ms for one. Stimuli inside an input frame are planned
ahead. A gaze-contingent change at 480 Hz is not possible this way.

## Bindings

Python `ysp.dpx` (distribution `ysp-dpx`,
[bindings/python/ysp_dpx/](../bindings/python/ysp_dpx/)) and the MEX
function `ysp_dpx` ([bindings/mex/ysp_dpx.c](../bindings/mex/ysp_dpx.c)).
`stats()` has `flips`, `flips_failed`, `out_err` (an `ErrorCode`; MEX: its
name) and `out_err_out` (the failed output's sequence number, the
header's `out_err_seq`). The decisions and their reasons are in
[bindings.md](bindings.md#vpixx-yspdpx-ysp_dpx). Both compile the fake
libdpx of `tests/adapt/dpx_fake.h` as a simulated system: a DATAPixx3
(rev 30, serial DP3-123456) with a PROPixx controller, a PROPixx (rev 60)
and a TRACKPixx, on the real clock.

### Enums

One table in
[ysp_dpx_bind.h](../bindings/python/ysp_dpx/ysp_dpx_bind.h) gives the
names to both bindings
([bindings.md](bindings.md), "One way: enums").

- Python: each set is a class of `ysp.dpx`. `IntEnum`: `ErrorCode`,
  `State`, `Why`, `RecordKind`, `Model`, `Cap`, `PixelMode`, `VidMode`,
  `Seq`, `Config`, `Channel`, `View`. `IntFlag`: `OutFlag`, `Has`,
  `Feature`, `SubframeFlag`. An argument takes a member of its class
  only: a name, a bare int or a member of another class gives
  `TypeError`. A result is the member. `Kind` and `Tier` are
  `ysp.input`'s classes; `ysp-dpx` depends on `ysp-input`. An `Event`'s
  fields stay plain ints.
- MEX: an enum argument is its lower-case name, in any case (`'rgb'`,
  `'m16'`, `'quad4x'`, `'propixx'`). A number gives `ysp_dpx:arg`. A
  result is the name (`''` for "not known", for example `video.seq`
  without a PROPixx). A set of flags is a 1 x n cell of names.
  `'constants'` has only the sets whose numbers the events carry (`Kind`,
  `EventType`, `EventFlag`, `Tier`) and `MAX_SUBFRAMES`.
- The bindings have no flat int constants (`SEQ_QUAD4X`, ...) and no name
  functions (`strerror`, `seq_name`, ...): the enum members carry the
  names. `video()` gives `rear` and `ceiling`, and a record's kind is one
  `RecordKind`.
- `Sim(accept_pixel=, accept_vid=)` and `Sim.accept()` take iterables of
  `PixelMode` (not `OFF`, which the device always takes) and `VidMode`
  members, not bit masks. MEX `'sim_accept'` takes cells of names.
- A config record's `asked` and `got` are a `PixelMode`, `VidMode` or
  `Seq` for those settings, else the register value.
- Python refuses a `bool` for an int or seconds argument, so `True` does
  not become 1 s. An out-of-range int raises `OverflowError` and does not
  wrap (`subframes` `w` and `h`, `psync` `line`, `poll` `max`).

### The calls

Python first, then MEX. Times are seconds, with exact ns beside them.

| Python | MEX | What |
|---|---|---|
| `Dpx(role, *, key, device, lib, box_bits, sync_bits, active_low, debounce, no_din, poll, retry, stall, din_base, din_bytes, dout_base, no_elevate, queue, records)` | `h = ysp_dpx('open', struct(...))` | `ydpx_open()`; `lib` `None`, a path or `'@sim'` |
| `close()`, `with` | `'close'` | `ydpx_close()` |
| `poll(max)`, `wait(timeout, max)`, `clear()`, `pending` | `'poll'`, `'wait'`, `'clear'`, `'pending'` | the events, from a C ring |
| `set(value, mask)`, `pulse(code, width)`, `vsync(code, width, deadline)` | `'set'`, `'pulse'`, `'vsync'` | the outputs |
| `pixel_mode(m)`, `psync(line, *, single_line, blank_line)`, `din_drive(dir, value)`, `vid_mode(m)`, `vid_clut(clut)`, `seq_set(p)`, `seq_get()`, `orient(rear, ceiling)`, `video()` | the same names | configuration |
| `identity()`, `cap(feat)`, `caps()` | `'identity'`, `'cap'`, `'caps'` | identity, `ydpx_cap()` |
| `map(device_ns)`, `map_ns(device_ns)` | `[t, t_ns] = ysp_dpx('map', h, device_ns)` | `ydpx_map()`; `None` (NaN, `int64(-1)`) before the fit has a map |
| `stats()`, `source()`, `records(max)` | `'stats'`, `'source'`, `'records'` | stats, the source entry, the record ring |
| `state`, `error`, `is_open`, `role`, `key`, `device`, `lib_path`, `simulated` | `'state'`, `'error'`, `'info'` | status |
| `devices(lib)` | `[list, why] = ysp_dpx('devices', lib)` | `ydpx_list()` |
| `cap(identity, feat)`, `caps(identity)` | `'cap'`, `'caps'` with a struct | the table without a device |
| `subframes(prog, w, h, period, *, period_ns, rear, ceiling)` | `ysp_dpx('subframes', prog, w, h, period, rear, ceiling)` | `ydpx_subframes_get()` as plain data |
| `m16_encode(values, overlay, *, out)`, `m16_decode(rgb)`, `c48_encode(rgb16, *, out)`, `c48_decode(rgb)`, `u16_from_unit(x)` | the same names | the encodings |
| `now()`, `lib_info()`, `seq_min_rev(prog)`, `__version__`, `HEADER_VERSION`, `MAX_SUBFRAMES` | `'now'`, `'lib_info'`, `'seq_min_rev'`, `'constants'`, `'version'` | the module |
| `Sim(*, ppm, write, read, jitter, period, models, firmware, serial, accept_pixel, accept_vid)` | `'sim_reset'` | reset the simulated system |
| `Sim.din(datum, t)`, `unplug()`, `replug()`, `server`, `frozen`, `accept(pixel, vid)`, `dout()`, `registers()`, `counts()`, `clut()`, `device_ns(t)` | `'sim_din'`, `'sim_unplug'`, `'sim_replug'`, `'sim_server'`, `'sim_frozen'`, `'sim_accept'`, `'sim_dout'`, `'sim_registers'`, `'sim_clut'`, `'sim_device_ns'` | drive and read the simulated system |

Not bound: `ydpx_with()` and `ydpx_lib_sym()` (for a TRACKPixx backend in
ysp/eye.h, not for scripts); `desc.manual` with `ydpx_poll()` and the
`desc.now` hook (a host loop in C); `ydpx_din_record()`; `ydpx_out_flip()`,
`desc.trigger_width_ns` and the screen glue (the trigger channel, below).

### Flip-locked outputs: the plan

A DOUT code on the vblank of a flip needs `ydpx_trigger_channel()` (the
glue above) in the screen's `desc.triggers`, and `ysp/screen.h` copies
that array at open. The two bindings live in different modules, so the
channel must cross modules as data:

1. Python: `Dpx.trigger_channel(offset=-0.004)` returns a capsule named
   `ysp.trigger_channel`. It holds a versioned struct (`abi`, `size`, then
   a `yscr_trigger_desc`: `fn` = `ydpx_trigger_fn`, `ctx` = the instance,
   `offset_ns`, `name` = the role) and `acquire`/`release` functions. The
   capsule holds a reference to the `Dpx`.
2. `ysp.screen.Screen(..., triggers=[ch, ...])` checks the name, `abi`
   and `size`, calls `acquire`, copies each desc into `desc.triggers` and
   calls `release` after its close. The callback runs on the screen's
   trigger worker and calls `ydpx_out_flip()`, an output that any thread
   may call; it never takes the GIL.
3. While a screen holds a channel, `Dpx.close()` raises `Error`: the
   callback must not run on a closed instance. The `atexit` order of two
   modules depends on their import order, so at interpreter exit
   `_close_all` skips a held instance, and the last `release` closes it.
4. MEX: `ysp_dpx('trigger_channel', h, offset)` returns a token, and
   `ysp_screen('open', struct(..., 'triggers', {tok}))` finds
   `ysp_dpx_api_table` (exported, as `ysp_audio_api_table` is) and asks
   it for the desc, with the same `acquire`/`release` and the same
   refusal of `'close'`.
5. Tests: on the simulated display and the simulated VPixx system, a code
   at each flip appears in `Sim.dout()` as a vsync edge, with a MARK
   record whose map is within one frame of the flip's onset.

The producer (steps 1, 3 and 4 in ysp-dpx) is about 80 lines. It is not
built because nothing can test it: ysp-vis binds no trigger channel and
no codes. Build it with step 2.

## What a loopback must measure

A VPixx source gets a tier from a loopback on the rig, not from this page.
The tier is UNKNOWN until then.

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

## Decisions

### Decisions: the header

| Option | Measured | Decision |
|---|---|---|
| A `ydev_transport` for libdpx | Not measured: it would carry no bytes, and every output would need a back channel to the instance | A standalone header that copies `ysp/device.h`'s model ([A standalone header, like ysp/net.h](#a-standalone-header-like-yspneth)) |
| Load libdpx without `RTLD_DEEPBIND` on glibc | With the system libusb-1.0 loaded first (as Octave 7.3 does), `DPxOpen()` ended the process with a segfault in `libusb_get_device_list`: seen from `ysp_dpx('open')` in Octave, and reproduced in C. With the flag the open failed cleanly with "no VPixx device", 3 of 3 (Linux desktop, i5-14500, Debian 12, VPixx Software Tools 2024-10-23, no device). A test checks the binding with a host library (`tests/adapt/dpx_host_lib.c`) that defines a symbol the fake libdpx calls itself | `RTLD_DEEPBIND`, except under the sanitizers or `YDPX_NO_DEEPBIND` ([Loading libdpx](#loading-libdpx)) |
| Disable and read back all three Pixel Mode variants before each mode | The B functions select a DATAPixx3 themselves (disassembled): without one, off, RGB and GB failed with -1012 on a VIEWPixx, DATAPixx, DATAPixx2 or PROPixx controller, and `yrig_dpx_setup()` failed on those devices even with no Pixel Mode in the profile. RGB and GB refuse a DATAPixx (devsel 10) (Linux desktop, the libdpx build's disassembly; the fake libdpx with that rule) | Call only the variants whose `ydpx_cap()` is not NO; B is NO off the DATAPixx3, RGB and GB are NO on a DATAPixx ([Pixel Mode and the device selection](#pixel-mode-and-the-device-selection)) |
| The M16 encoder as a byte loop | GCC 12 -O3 vectorized it through the stack: 13.9 ms a 1920 x 1080 frame on an i5-14500 E-core, 2.27 ms on a P-core. Four pixels as three 32-bit words: 0.87 and 0.55 ms. No-tree-vectorize (0.90 to 1.17 ms, GCC only), `restrict` (no change) and a 12-byte local (27 ms) measured worse (Linux desktop) | Three words for four pixels ([The M16 encoder](#the-m16-encoder)) |
| A refusal while LOST under the libdpx lock | A reconnect holds the lock through `DPxOpen()`. Under the state lock only, a refusal took at most 0.3 us on the fake libdpx with a 40 ms `DPxOpen()` (Linux desktop) | The state lock only ([One instance per library](#one-instance-per-library)) |
| Restore the device selection after each entry point | Not measured: a mutant without the restore survived. Every entry point selects first, so the restore was dead code | Removed ([One instance per library](#one-instance-per-library)) |
| The marker method of PsychDataPixx for the clock pairs | Not measured: no device. It needs two round trips a pair; the poll's pairs need none more | Continuous pairs from the poll. Measure the marker method against them on a device before adding it ([The clock: continuous pairs](#the-clock-continuous-pairs)) |
| An idle code for DOUT 15:0 equal to the last `ydpx_out_set()` value, so a pulse's end does not undo a set | Not measured: it needs a `DPxWriteRam()` round trip for each pulse, or a 1 KB table write for each set. A pulse overwrites bits 15:0 at its start anyway, so set levels and pulses on the same bits have no clear meaning | A pulse ends at 0; the manual says so. Keep levels on DOUT 23:16 ([Pulses from the DOUT schedule](#pulses-from-the-dout-schedule)) |
| Read the DIN log through libdpx's `DinLog` structs | Not measured: the structs bring libdpx's struct ABI into the header | Raw 10-byte records, whole records only ([The DIN log](#the-din-log)) |
| Use libdpx's device table (`stDeviceTableForPython`) | Not measured: libdpx.h's copy has 15 ints, pypixxlib's 14, so the ABI is not known | Not used; identification detects each device class in turn ([One instance per library](#one-instance-per-library)) |

### Decisions: a failed flip-locked output

| Option | Measured | Decision |
|---|---|---|
| What a caller sees of a refused or failed output | Not measured: as in `ysp/device.h`, the log must show a trigger that was not sent. The record carries the code, width, deadline and flags, so the data file can say which flip lost its code | Every output call on an open instance, refused or not, is one OUT record, FAILED when it failed, and counts in `outs` and `outs_failed` |
| Where the error code goes | Not measured: the OUT record's 40-byte payload has no free field. `ysp/device.h` keeps its last result in the stats too (`last_out.result`). The sequence number joins the code to its record | `ydpx_stats.out_err` (the last failure's `YDPX_ERR_*`) and `out_err_seq` (that output's sequence number, the record's) |
| The trigger channel's own counts | Not measured: a program checks them after a block; a nonzero `flips_failed` is a block whose codes are incomplete, without a scan of the records | `flips` and `flips_failed`, for the calls with `YDPX_OUT_FLIP` |
| Where a refused call's number is taken | A reconnect holds the libdpx lock through `DPxOpen()`; a refusal while LOST must still return at once: at most 0.3 us under the state lock on the fake libdpx with a 40 ms `DPxOpen()` (Linux desktop) | Under the state lock, not the libdpx lock |
| A call on a closed instance | Not measured: there is no ring to write to | No record; the call returns its code |
| `desc.trigger_width_ns` checked at the flip only | Not measured: every flip would fail at the pulse with that width, and the trigger channel drops the result | `ydpx_open()` refuses a nonzero width outside 100 ns to 4.29 s; the open's message names the field |

### Decisions: sub-frames in ysp/gfx.h

The decisions of the gfx.h build (a scissor, not a viewport; the 32-bit
scenes; a second output program; the NOISE key) are in
[gfx.md](gfx.md#decisions-sub-frames-and-the-output-stage) and its
[How sub-frames fit](gfx.md#how-sub-frames-fit).

| Option | Measured | Decision |
|---|---|---|
| n separate targets and a packing pass, as PsychProPixx does | Not measured: it costs the same draws, plus n textures (12 x RGBA16F at 960 x 540 is 50 MB) and a pass that reads 1 (4x) or 3 (12x) full frames more | Draw each sub-frame into its rectangle of the one scene; static content in a render target |
| A C48 scene of w/2 x h | Not measured: a w/2 scene needs non-square coordinates in every stimulus | A full-size scene; the output stage takes the mean of each column pair in linear light |
| Check T against `DPxGetVidVPeriod()` in screen.h | Not measured: screen.h does not read the device | screen.h checks the caller's T against its own measured period (over 1% refused, over 200 ppm a warning) |

## Measurements

### The device server's round trip

A raw request to the server (4 bytes out, a 6-byte reply, after the
hello) over 5000 round trips. Linux desktop, load 0.07, no device:

| Socket | p50 | p90 | p99 | max |
|---|---|---|---|---|
| default (libdpx does not set TCP_NODELAY) | 8.8 to 8.9 us | 8.9 to 9.4 us | 11.0 to 11.2 us | 59 to 65 us |
| TCP_NODELAY | 8.8 to 8.9 us | 9.0 us | 14.1 us | 41 us |

### The header against the fake libdpx

2026-12-13, Linux desktop, `tests/adapt/dpx_test.c` at -O2 against the
fake libdpx (`tests/adapt/dpx_fake.h`). The fake has no socket, so the
reader's cost is the header's own, not libdpx's.

| What | Conditions | Result |
|---|---|---|
| The clock map | 20 s, the device clock at +50 ppm, a 150 us read leg, 0 to 60 us of jitter a leg | Map minus truth 150.0 to 150.1 us (the read leg); the fit at -50.003 ppm |
| The reader's cost | 2101 polls in 2.10 s at 1 ms, 4 runs | 1.2 to 5.2 us of CPU a poll (0.1 to 0.5 % of a core); the longest poll 3 to 16 us |
| A refusal while LOST | A 40 ms `DPxOpen()` in a reconnect | At most 0.3 us |
| The real libdpx under AddressSanitizer | `setarch -R` | libdpx leaks 424 bytes in `getaddrinfo`, so the test skips the real-libdpx part under ASan |

### dpx_info against the fake library

`dpx_info --pulse` with `--lib` or `YSP_DPX_PATH` set to the fake
library (`tests/adapt/dpx_fake_lib.c`). Linux desktop. Each marker line has the device time and its ysp_rt map:

| Date | Setup | Result |
|---|---|---|
| 2026-12-17 | `--seconds 4`; the simulated DATAPixx3 set up by a preload | 3 marker lines, one a second; mapped minus write +0.2 to +0.3 us (the fake latches at the write); exit 0 |
| 2026-12-18 | `--seconds 3`; the fake library sets the system up when it loads (a DATAPixx3, a clock 50 ppm fast) | 2 marker lines; mapped minus write +0.6 us; fit -49.978 ppm over 16 points in 2.8 s; exit 0 in 3.0 s |

Not run on a device, or on Windows or macOS.

### The M16 encoder

2026-12-13, Linux desktop, gcc 12.2. The C function alone, 1920 x 1080,
median of 40, on a P-core and on an E-core. "Byte loop" is the encoder that wrote one byte at a time;
"three words" writes four pixels as three 32-bit words. At -O3 GCC 12
vectorized the byte loop by building 16-byte vectors on the stack and
reading them back a byte at a time, and the E-core (Gracemont) cannot
forward those stores to the loads.

| Build | Byte loop, P-core | Byte loop, E-core | Three words, P-core | Three words, E-core |
|---|---|---|---|---|
| -O2 | 0.83 ms | 1.78 ms | 0.53 ms | 0.86 ms |
| -O3 | 2.27 ms | 13.9 ms | 0.55 ms | 0.87 ms |
| -O2, with an overlay | 0.91 ms | 1.48 ms | 0.85 ms | 1.26 ms |
| -O3, with an overlay | 2.35 ms | 14.3 ms | 0.84 ms | 1.26 ms |

Options that measured worse: the byte loop with
`__attribute__((optimize("no-tree-vectorize")))` (0.90 ms and 1.17 ms at
-O3, and GCC only), `restrict` (no change), and a 12-byte local copied
out (27 ms on the E-core at -O3). The output of the three-word encoder is
byte for byte that of the byte loop.

### The bindings' costs

2026-12-13, Linux desktop, gcc 12.2 -O3, CPython 3.12.14, NumPy 2.5.5.
`python bench.py`, pinned with `taskset` to a P-core (CPU 0) and to an
E-core (CPU 19), medians. Load average 0.8 with one other compiler
process; the M16 rows with load average below 1.6 and nothing else
running.

| Call | P-core | E-core |
|---|---|---|
| `m16_encode`, 1920 x 1080 uint16, new buffer | 0.68 ms | 1.07 ms |
| `m16_encode`, `out=` | 0.68 ms | 1.07 ms |
| `m16_encode` with an overlay, `out=` | 1.04 ms | 1.58 ms |
| `m16_encode`, float32 in 0..1, `out=` | 4.58 ms | 8.70 ms |
| NumPy expression for M16, into an array | 1.76 ms | 2.38 ms |
| `c48_encode`, 960 x 1080 x 3 to 1920 x 1080, new buffer | 3.36 ms | 4.65 ms |
| `c48_encode`, `out=` | 1.23 ms | 1.58 ms |
| NumPy expression for C48, into an array | 6.60 ms | 9.99 ms |
| a list of 1920 x 1080 to `array.array('H')` | 18.6 ms | 36.4 ms |
| `now()` | 0.057 us | 0.096 us |
| `poll()`, nothing waiting | 0.068 us | 0.108 us |
| `pulse()` on the simulated system (0 s round trip) | 0.29 us | 0.40 us |
| `stats()` | 3.5 us | 6.5 us |
| `subframes('QUAD12X')` | 6.5 us | 10.7 us |

With the byte-loop encoder, `m16_encode` took 2.43 ms and 15.5 ms
(float32: 4.65 ms and 19.8 ms). The binding adds about 0.13 ms (P-core)
and 0.2 ms (E-core) to an M16 frame. A new buffer costs C48 2.1 ms (the
first touch of 6 MB); `out=` avoids it. 3000 iterations of every
allocating call grew the RSS by 0 KB.

On the simulated system, an event's time was 22 ns from the injected
time in the run checked. With the real libdpx and no device, the open
fails with the reason in 0.2 ms.

### The sub-frames' GPU cost

The tables are in [gfx.md](gfx.md#sub-frames-cost). On the RX 6600,
against the 120 Hz input frame (8.33 ms for all n sub-frames), gabors
x 1000 at QUAD12X take 8.5 to 8.7 ms of GPU time at p99 and miss it;
every other workload measured fits.

### The instance's size

The `ydpx` instance is about 61 KB, most of it ysp/rt.h's clock fit
(machine not recorded).

## Not built

- Analog input (the ADC): a stub in the manual.
- PsychDataPixx's marker method for the clock pairs
  ([The clock: continuous pairs](#the-clock-continuous-pairs)).
- `DPxWriteRegCacheAfterPixelSync` outputs.
- The L48 encoder.
- The GREY3X and GREY720 layouts.
- A DOUT edge at sub-frame k.
- A sub-frame layout of the caller's own in the Python and MEX bindings
  (they take n 4 or 12). Render targets are not bound, so a binding
  draws static content again in each sub-frame.
- A parameter table. The rig-profile family is `dpx` in `ysp/rigfile.h`
  (`yrig_dpx_desc()`, `yrig_dpx_setup()`; docs/device.md, "How-to: name
  an eye tracker and a VPixx device in the rig profile"); no loopback
  tool for a role's DOUT latency or DIN bounds. The player opens the
  role: codes at a flip through `ydpx_trigger_channel()`, the marker's
  time in `events.csv`, DIN buttons as responses (docs/player.md,
  "How-to: use an eye tracker or a VPixx device").
- An expected model in `ydpx_desc`. `yrig_dpx_setup()` checks the rig
  profile's model after `ydpx_open()`, which has already written the DIN
  log, the DOUT table and the debounce: with a `dpx:` key, a wrong device
  gets them before the refusal.
- The trigger channel of the bindings for ysp-vis
  ([Flip-locked outputs: the plan](#flip-locked-outputs-the-plan)).

## Open questions

- Where the device samples its clock inside `DPxUpdateRegCache()` (the
  fit's bias).
- The ABI of libdpx's device table.
- Whether the ceiling and rear flips change the quadrant order.
- Whether the vsync write blocks the next round trip on real hardware.
- Pixel Mode RGB and GB on the DATAPixx2, DATAPixx3 and PROPixx
  controller (TRY), and B on a
  DATAPixx3 below rev 28 (libdpx.h's two revisions for B disagree).
- The value of `GREY_480`.
