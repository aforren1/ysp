# ysp/net.h

ysp/net.h gives Lab Streaming Layer (LSL) outlets and inlets on the ysp_rt
clock, with liblsl loaded at run time. It is step 4 of
`docs/devices_spec.md` section 14.2 and the LSL part of `docs/rig_spec.md`
4.7. The header's manual is the reference; this page has the how-to
guides, the design, the decisions, the LabStreamer notes and the
measurements.

Where it ran:

- The real liblsl: the Windows 11 laptop (Intel Iris Xe, liblsl 1.17.7)
  and WSL2 on it (liblsl 1.17.5 and the vendored 1.17.7 `jammy_amd64`
  build), over local loopback ([Real liblsl: Windows and
  WSL2](#real-liblsl-windows-and-wsl2)). The match keys also ran against
  liblsl 1.16.2 on the Linux desktop (Debian 12, Intel Core i5-14500).
- The fake liblsl (`tests/adapt/net_test.c`): those machines and the M2
  Mac mini (macOS 27.0.1).

No LSL device ran, and no real liblsl ran on macOS. The UDP triggers and
the clock offset between two ysp machines of rig_spec 4.7 are not in the
header.

## How-to: get liblsl

`ysp/net.h` does not link liblsl. It loads it when `ynet_lsl_open()` runs:

| Platform | Names it tries, in order |
|---|---|
| Windows | the `path` argument, `%YSP_LSL_PATH%`, `lsl.dll`, `liblsl.dll` |
| Linux | the `path` argument, `$YSP_LSL_PATH`, `liblsl.so`, `liblsl.so.2`, `liblsl.so.1` |
| macOS | the `path` argument, `$YSP_LSL_PATH`, `liblsl.dylib`, `liblsl.2.dylib` |

1. Get a liblsl release (MIT license) from
   <https://github.com/sccn/liblsl/releases>: on Windows
   `liblsl-<version>-Win_amd64.zip`, which holds `bin/lsl.dll`; on Ubuntu
   the `.deb` or `.tar.gz` for your release (`lib/liblsl.so.<version>`).
2. Put the library beside the program, or set `YSP_LSL_PATH` to its full
   path.
3. Check it: `net_stream_view --list`. It prints the library's version
   and the streams on the network, or the reason the load failed.

For this repository's tests, `tools/vendor_lsl.py` does steps 1 and 2:

```sh
uv run --no-project python tools/vendor_lsl.py --write
```

It downloads liblsl v1.17.7 (a release that GitHub does not mark as a
pre-release; the v1.18.0 tags are betas) for this platform (`win_amd64`,
or `noble_amd64` or `jammy_amd64` by `/etc/os-release`), checks the
archive's SHA-256 (the value GitHub's release API states) and the SHA-256
of each file it takes out, and writes only the library and the C headers
to `third_party/liblsl/<platform>/`, which git ignores. CMake then builds
`compile_lsl_abi` (the header's 28 declarations checked against that
`lsl_c.h`) and points `net_loopback` at the library. Without it, configure
says how to fetch it, and only the fake-liblsl test runs. `YSP_LSL_DIR`
names another folder. The macOS build is a `.pkg` installer, which the
script does not open.

On Windows `lsl.dll` and on WSL2 `liblsl.so` loaded by the default names.
The macOS names were not checked against a release.

## How-to: send markers

```c
static ynet_lsl lib;
static ynet_outlet out;
ynet_outlet_desc d = { 0 };
if (!ynet_lsl_open(&lib, NULL)) die(ynet_lsl_error(&lib));
d.lib = &lib;
d.role = "marks";
d.key = "lsl:ysp-markers:Markers:booth2-ysp";   /* name:type:source_id */
d.device = 3;                                   /* the role's index */
d.format = YNET_STRING;
d.ring = &log_ring;
if (!ynet_outlet_open(&out, &d)) die(ynet_outlet_error(&out));
int rc = ynet_out_mark(&out, 12, "target_on");  /* now */
if (rc < 0) fprintf(stderr, "marker: %s\n", ynet_strerror(rc));
rc = ynet_out_mark_at(&out, 12, "white", flip_onset_ns);   /* a past or future ysp_rt time */
```

The output calls return a code and never write `ynet_outlet_error()`:
several threads may call them at once.

`examples/net/marker_send.c` does this and prints the cost of each call.

## How-to: read a stream

```c
static ynet_inlet in;
static unsigned char mem[YNET_STREAM_BYTES(65536, 6)];
static ynet_stream ring;
if (ynet_stream_init(&ring, mem, sizeof mem, 6) < 0) die("stream ring");
ynet_inlet_desc d = { 0 };
d.lib = &lib;
d.role = "ref";
d.key = "lsl:Data::";              /* any stream named Data */
d.device = 4;
d.format = YNET_FLOAT32;
d.channels = 6;
d.stream = &ring;                  /* every sample */
d.edges[0].channel = 0;            /* channel A: a photodiode */
d.edges[0].level = 1.0f;
d.edges[0].hysteresis = 0.2f;
d.n_edges = 1;                     /* edges as SYNC events to the sink */
d.sink = to_bridge;                /* yscr_push_input() */
d.ring = &log_ring;
if (!ynet_inlet_open(&in, &d)) die(ynet_inlet_error(&in));
/* open returns while the inlet resolves its key */
if (ynet_inlet_wait_running(&in, YRT_S(5)) < 0) die(ynet_inlet_error(&in));
```

The data writer drains `ynet_stream_read()`; a gaze-contingent display reads
`ynet_stream_newest()`. `examples/net/stream_view.c` prints the rate, gaps,
the clock offset and the fit of any stream once a second.

## How-to: write a match key by hand

1. List the streams: `net_stream_view --list`, or `ynet_resolve_all()`.
   Copy the key of the stream. Do not type it again from the stream's
   name: the listing gives the escapes.
2. To match more streams, make fields empty. `lsl:Data::` is any stream
   named Data. Add the source_id or the hostname when two streams match.
3. If you must type a field, write each of these bytes as `%` and two hex
   digits: `%` as `%25`, `:` as `%3A`, a space as `%20`, and each
   control byte and byte above 0x7E. Stream `EEG:1` of host `lab pc` is
   `lsl:EEG%3A1:::lab%20pc`. A space typed as it is still works.
4. Check the key: `ynet_key_match(key, listed_key)` must be true.

A field that holds a control byte, or both `'` and `"`, cannot be
resolved: the inlet's open refuses the key.

## How-to: check display onsets with the LabStreamer

This is the hand test of the Neurobehavioral Systems LabStreamer as the
rig's reference instrument. The commands are in [LabStreamer hand
test](#labstreamer-hand-test).

## LabStreamer hand test

On the stimulus computer (the Windows laptop), with the LabStreamer on the same
wired subnet (the manual: disconnect Wi-Fi when the cable is in) and its
phototransistor taped over the top-left corner of the display.

1. `uv run --no-project python tools/vendor_lsl.py --write`, then
   `set YSP_LSL_PATH=%CD%\third_party\liblsl\win_amd64\lsl.dll` (or put
   `lsl.dll` beside the programs; How-to: get liblsl).
2. Build: `cmake --preset msvc-full` (SDL3), then
   `cmake --build build/msvc-full --config Release --target net_stream_view net_labstreamer_flip`.
   The programs are in `build/msvc-full/Release/`.
3. `net_stream_view --list`. The LabStreamer's streams must be listed.
   Note their keys: the manual does not give the stream names, so
   "Data" and "Latencies" below are guesses. Give the real keys with
   `--data` and `--lat`.
4. `net_stream_view --key "lsl:Data::" --seconds 20 --edge 0:1.0:0.2`.
   Expect about 10000 samples a second, no gaps, an offset and a round
   trip. Cover and uncover the phototransistor: channel 0 changes and the
   event count goes up. Read the channel's dark and light values; the
   level is between them.
5. In the LabStreamer web client: Trigger stream `ysp-flips;...` (it
   appears when step 6 runs; restart the program after you select it),
   Trigger oscilloscope checked, Tab A: Channel Phototransistor, Event
   Filter `white`, Threshold at the level of step 4, Direction Up,
   Pre-time 10 ms, Post-time 500 ms.
6. `net_labstreamer_flip --frames 1200 --level <level> --csv ls_flip.csv`
   (WARNING: up to 5 Hz flicker). It waits up to 10 s for both inlets and
   for the LabStreamer to subscribe, runs 20 s of black and white runs of
   6 to 20 frames, and prints, per change and as distributions: onset
   minus stamp, edge minus onset, edge minus stamp, the LabStreamer's
   latency, and edge-minus-stamp minus latency (the cross-check). Exit 0
   when every change got an edge and a latency.
7. Run step 6 again with `--mark record` (the marker sent after the flip
   record, stamped with the measured onset). If the LabStreamer still
   matches every change, it buffers its input over Pre-time, which the
   manual does not say.

The cross-check is the last line. Both numbers measure light minus the
marker's stamp: the LabStreamer through its own clock and LSL's
conversion of the stamp, ysp through LSL's conversion of the Data
stream's stamps. Their difference is the error of the two clock paths
together; its median is a bias, its spread the two paths' jitter.

## The LabStreamer

Read on 2026-10-09 from the vendor's manual,
<https://www.neurobs.com/manager/content/docs/labstreamer/index.html>
(sections Overview, Setup, Hardware Ports, Web Client, Timing Validation,
Stream Specifications, Troubleshooting). Quotes are the manual's.

### What the manual says

- It is a networked box (wired, or 2.4 GHz wireless), with its own clock:
  it "timestamps those hardware events in LabStreamer computer time", and
  "LSL provides tools to convert stimulus computer time to LabStreamer
  computer time". The web client shows a "Network Induced Uncertainty"
  plot, "the uncertainty in the conversion between the stimulus computer
  clock and the LabStreamer clock". The manual recommends a wired network.
- Inputs: four channels A to D, each one of "Phototransistor, Audio Left,
  Audio Right, Touch generator, or general analog inputs (-5 to 5V)", and
  an External channel that takes a float32 LSL stream of no more than
  10 kHz.
- It listens to one trigger stream, chosen in the web client ("The
  displayed name follows the format StreamName;SourceComputerID;StreamGUID").
  For each channel, an event filter (a substring, or a regular expression
  in `<ecode>...</ecode>`) selects the trigger events. Around each
  selected event it searches from Pre-time before to Post-time after "the
  LSL event" for a threshold crossing with a set level and direction.
- Streams it sends:
  - Data: "Sent at 10 kHz. 6 channels of timestamped float32s. Channels
    0, 1, 2, and 3 correspond to A, B, C, and D in the interface. Channel
    4 corresponds to the specified external channel, resampled to 10 kHz.
    Channel 5 corresponds to the digital output (with a range of 0 - 255)".
  - Latencies: "Sent on each event. JSON string containing event_time (s),
    trigger_string, channel (number from 0-3 corresponds to A-D, 4
    corresponds to digital), latency (s), and uncertainty (network
    uncertainty, s)".
  - Messages: "Sent on event or error, string".
- Digital outputs: "8 general digital outputs (0 or 5 V)". Threshold
  Crossing mode: "Only D0-D3 are used. These put out a hardware voltage
  transition (from 0 to 5 V) when channels A, B, C, or D are triggered",
  with "less than one sample (< 0.1 ms) latency"; Min Active and Min
  Inactive debounce them. On-Demand mode: "arbitrary digital values (from
  0-255) are output, controlled by an LSL stream", with a Desired Latency
  "between the LSL timestamp on the received event and when the digital
  voltages are output". Pulse mode: a value and 0 with set active and
  inactive times. The timing validation selects "Digital;LabStreamer" as a
  trigger stream, so its own digital stream is named "Digital" (unverified
  beyond that one line).
- It claims "0.1 ms measurement accuracy".

### What the manual does not say (not read, or not there)

- The LSL names, types and source IDs of the Data, Latencies and Messages
  streams. The section names are used as the names here; unverified.
- The units of the Data channels (volts, or raw counts), and how the
  Data stream's stamps relate to the sampling clock (per-sample stamps, or
  deduced from the rate).
- Whether latency is "hardware event minus LSL stamp" (positive when the
  light is late). The timing validation implies it; the manual gives no
  formula.
- Whether a trigger event that arrives after the hardware event is still
  matched (Pre-time suggests the device keeps a buffer; not stated).
- The device's clock source and its drift.

### How it binds

The LabStreamer is the reference, not a response device, so it gets three
roles, each an inlet or outlet of this header:

| Role | Stream | ysp side | Gives |
|---|---|---|---|
| `marks` (outlet) | a string marker stream, ysp's | `ynet_trigger_channel()`: "white" or "black" (or a code) at the planned vblank, stamped with the deadline | the LabStreamer's trigger stream; select it in the web client |
| `ref` (inlet) | Data, float32, 6 channels, 10 kHz | stream ring; edges on channel 0 (A, the phototransistor) as SYNC events | ysp's own light times, through LSL's clock mapping: an independent check of the LabStreamer's |
| `lat` (inlet) | Latencies, string | `text_sink` gives the JSON; the example parses it with `ysp/json.h` | the LabStreamer's light minus marker stamp, per event, with its network uncertainty |

Because the marker's stamp is the planned vblank, the LabStreamer's
latency is the display's onset offset as the LabStreamer sees it. The
example compares it per flip with ysp's flip record (onset minus planned
vblank) and with ysp's edge on the Data stream minus the onset. Two
estimates of one quantity that use different clock paths: their
difference is the cross-check.

## How the header works

### Open, close and units

The header follows the repository conventions (README.md, Conventions).
Loading the library fills a handle, so it is an open:
`ynet_lsl_open(lib, path)` returns `bool`, `ynet_lsl_close(lib)` undoes
it, and `ynet_lsl_error(lib)` has the message: where it looked, or which
function is missing. `YNET_ERR_NOLIB` and `YNET_ERR_SYMBOL` stay defined
for `ynet_strerror()`; no call returns them, because no caller acts on the
difference. Outlets and inlets take a desc and make liblsl objects and a
thread, so they open and close too (`ynet_outlet_open/close()`,
`ynet_inlet_open/close()`). `ynet_inlet_open()` returns while the key
resolves; `ynet_inlet_wait_running(in, timeout_ns)` waits for the first
sample or gives `YNET_ERR_TIMEOUT`, as `ydev_wait_running()` does. The
key and the role are copied into the handle (`YNET_KEY_MAX` 668,
`YNET_ROLE_MAX` 32), because the reader resolves the key again after
every loss and the caller's pointer may point at reused memory.

Every C time is `int64_t` ns (`ynet_resolve_all(..., wait_ns)`,
`ynet_inlet_poll(in, timeout_ns)`, `desc.read_timeout_ns`); liblsl takes
seconds, and the header converts at the call. liblsl's own values keep
liblsl's units and say so with an `lsl_` prefix: `desc.lsl_max_buflen` is
seconds, or hundreds of samples for an irregular stream, and the stamps
(`lsl_s`) are double seconds on liblsl's clock (conventions.md keeps them
as the exception). liblsl's time correction is a difference between two
LSL clocks, not a ysp_rt time, so its fields keep the prefix but take the
C unit: `ynet_stats.lsl_offset_ns` and `lsl_rtt_ns` are `int64_t` ns,
rounded with `llround(s * 1e9)` once at the `lsl_time_correction_ex()`
call. Rounding to nearest is symmetric for a negative offset, where
truncation put the value up to 1 ns toward 0. The OFFSET record carries
the same value as the stats, and the maps use the stamp plus
`lsl_offset_ns * 1e-9`: the rounding moves a mapped time by at most
0.5 ns, below the fit's own 1 ns step. `ynet_stream_init()` checks its
arguments and returns 0 or `YNET_ERR_ARG`.

### TEXT records

A TEXT record is `"<what> <text>"` in the 40-byte payload: 39 characters
and a NUL. Each record takes what `"<what> "` leaves, at most 34
characters, and the next record starts where this one stopped, so a reader
that joins the records gets the text whole. For "mark" (5 + 34) and "in"
(3 + 34) that is the cap of 34 that the manual states; a longer `what`
leaves less:

| `what` | Text characters a record |
|---|---|
| "in", "uid" | 34 (the cap) |
| "mark", "role", "name", "type", "host" | 34 |
| "inlet", "wrong" | 33 |
| "outlet", "source" | 32 |
| "ambiguous" | 29 |

A fixed step of 34 loses the difference, 1 to 5 characters a record. The
text is copied with two `memcpy` calls, not `snprintf`: gcc 15.2
(Ubuntu 26.04) reports a cut `snprintf` as `-Wformat-truncation`, which
fails the `-Werror` build.

### Times without end

A clock reading plus a duration overflows for `INT64_MAX`; ysp/audio.h
and ysp/device.h had the same sum. `ynet__after()` saturates it at
`INT64_MAX`:

| Sum | The plain sum | Saturated |
|---|---|---|
| `ynet_inlet_wait_running()`: now + timeout | Timed out at the first look | Waits |
| A resolve: now + `desc.retry_ns` (after a failed resolve, and after a loss) | A resolve at every poll | Never |
| A correction: now + `desc.correct_ns` (at the open, and on the reader) | A correction at every poll | The open's correction, then none |

### Match key escapes

LSL stream names, types, source ids and host names are free text, set by
the program that makes the stream, on any machine of the network. If a
field ended at each `:`, a stream named `EEG:1` would move the fields of
its key, so the key would match the wrong stream or none, and a listing
would have to spell it some other way (`EEG_1`) that names no stream. The
keys use the escapes of ysp/device.h, so every ysp key reads one way:
`%` and two hex digits is one byte, and `ynet_key_format()` writes `%`,
`:`, a space, control bytes and bytes above 0x7E of every field as `%XX`.
A key without those bytes reads as it always did. [How-to: write a match
key by hand](#how-to-write-a-match-key-by-hand) shows the use, and
[Decisions](#match-key-escapes-1) has each rule.

The injection risk. liblsl builds the query `session_id='<id>' and
<predicate>` and sends it to every outlet on the network, which
evaluates it with pugixml (`resolver_impl.cpp`, `stream_info_impl.cpp`,
liblsl 1.16.2). A field that ends its literal adds terms: in single
quotes, the decoded name `x' or source_id='s` gives `name='x' or
source_id='s'`, and `or` binds after `and`, so the session check goes
too. The header puts a field with `'` in double quotes:
`name="x' or source_id='s"`, one literal. A field with both quotes, or a
control byte, is refused.

### The clock before the look

`ynet_inlet_wait_running()` reads the clock before each look at the
state, and gives TIMEOUT when that clock was at or past the end and the
look found no final state. With the look first, a caller preempted
between the look and the clock read returned TIMEOUT for a stream that
became RUNNING in the stall. ysp/eye.h and ysp/device.h have the same
rule (docs/device.md, "Open, close and waits"). The wait can end one look
after its deadline: with the reader thread that look is a
`ynet_inlet_state()`; in manual mode it is a `ynet_inlet_poll()`, which
can be a whole open when `retry_ns` has passed (a resolve, `resolve_ns`,
500 ms; the stream's open, `resolve_ns` + 1 s; the first time
correction, up to 2 s): about 4 s with the defaults.

The reader's silence test is the same: a regular stream is SILENT when no
sample came for `silent_ns` before the start of an empty pull. The clock
after the pull included a stall, so a stream that sent in the stall went
LOST. LOST comes up to one pull timeout later.

### A FAILED inlet

The reader writes a FAILED inlet's message, its published state and its
stats in one hold of the lock (`ynet__fail()`), after the FAILED record,
on both wrong-stream paths ("has format", "edge reads channel"). A wait
then sees the reason and FAILED together, or neither. A wait's message
goes by the published state, read under the lock when the message is
written: a wait that ends after FAILED returns `YNET_ERR_STATE` and keeps
the reason, also on its TIMEOUT path. With the message written first and
the state at the end of the step, a wait that looked between the two saw
OPENING and, past its deadline, wrote its TIMEOUT message over the
reason. The stats are refreshed and copied whole with the clock origins,
so `ynet_inlet_stats()` of a FAILED inlet has the stream name, the uid
and the resolve count that `ynet_inlet_error()` names. ysp/device.h has
the same rule (docs/device.md, "Open, close and waits").

## Decisions

Each row names the option, what was measured (with the machine) or why
nothing was, and the decision. "The Windows laptop" is Windows 11 with
Intel Iris Xe; "WSL2" runs on it; "the Linux desktop" is Debian 12,
Intel Core i5-14500.

### Design

| Option | Measured | Decision |
|---|---|---|
| Prefix | Not measured: rig_spec 4.7 named it; the README has no other `ynet_` | `ynet_`, `YNET_` |
| Dependencies | Not measured: An LSL rig need not build `ysp/serial.h` and `ysp/box.h`; the glue pattern is `ysp/device.h`'s | `ysp/rt.h` and `ysp/input.h`. Glue for `ysp/screen.h` (a trigger channel that sends a marker at the flip) and `ysp/device.h` (a role index from `ydev_roles`) when those come first |
| liblsl | Not measured: devices_spec principle 4 and decision 7. A fake table runs every path of the header in CI without liblsl and without a network | Loaded at run time (`LoadLibraryExA` without the current folder, as `ysp/parallel.h` loads InpOut; `dlopen`), 28 functions declared in the header from liblsl's `lsl_c.h` (from `sccn/liblsl` `main`; the same names resolve in liblsl 1.17.5 and 1.17.7); the table is a struct the caller can fill (tests fill it with a fake) |
| Instance type | Not measured: `ysp/device.h`'s instance is a byte transport with a `ysp/box.h` decoder, timer queries and encoders. LSL moves typed samples with the sender's stamps, and liblsl owns the connection, so none of that applies. What the device model needs is kept: the lifecycle and its state numbers, roles, the record layouts, the sink, the source entry and a stream ring | Two new instance types, `ynet_outlet` and `ynet_inlet`, not a family of `ysp/device.h` |
| Records | Not measured: One reader for device and LSL records; the role index joins them, as for devices. `ysp/device.h` is not changed | Source `YRT_SRC_NET` (10, reserved in `ysp/rt.h`); kinds 1, 2, 3 and 5 have the layouts of `YDEV_REC_STATE`, `_GAP`, `_TEXT` and `_OUT`; kinds 32 and up are this header's; `aux` is the role index |
| Roles in the rig profile | Not measured: The profile names a stream as it names a port; the player starts the instance with this header | `ysp/rigfile.h` takes family `lsl` with a key `lsl:<name>:<type>:<source_id>:<hostname>`; `yrig_open_device()` refuses it with a message that names `ysp/net.h`; `yrig_source_role()` gives tier 1 to a checked `lsl` input as to the other device-clock families |
| Match key | Not measured: The form of the serial keys. More than one match: the inlet stays OPENING and logs "ambiguous", as two FTDI cables with blank EEPROMs would. Add the source_id or the hostname | `lsl:<name>:<type>:<source_id>:<hostname>`; an empty field matches anything; `%XX` escapes, and a field with `'` goes into the predicate in double quotes ([Match key escapes](#match-key-escapes)) |
| Identify | Not measured: A key that finds the wrong stream must fail before the session (devices_spec 4.6) | A stream whose format or channel count is not `desc.format` / `desc.channels` is FAILED |
| Reconnect | Not measured: The lifecycle and the gap must be in the log (devices_spec 4.7). liblsl's silent recovery hides both. A restarted outlet can be on another clock | liblsl's own recovery is off (`recover` 0). Lost error or silence: LOST, the inlet destroyed, resolved again every `retry_ns`; a GAP record when it runs again; both fits restart |
| Silence | Not measured: A marker stream is silent by nature | LOST after `silent_ns` (1 s) without a sample for a regular stream; never for an irregular one (markers), which goes LOST only on liblsl's lost error |
| Clock: local | Windows laptop and WSL2, real liblsl: a bracket pair takes 0.1 us (p50). Not measured as a promise: liblsl's clock is `std::chrono::steady_clock`; on Windows that is QPC as ysp_rt is, on Linux `CLOCK_MONOTONIC`, but neither is documented. A fit states its width | A BRACKET fit (`ysp/rt.h`) of `lsl_local_clock()` against the ysp_rt clock: the tightest of 8 brackets every second |
| Clock: remote | A simulation of liblsl-like corrections (20 seeds, 60 s; [Remote fit](#remote-fit-least-squares-or-a-lower-envelope)): least squares beat a lower envelope of bracket ends by 1.7 to 3.0 times and the newest offset alone by 1.2 to 3.6 times (max error after 10 s). liblsl's offset is the midpoint of its best of several probes (`time_receiver.cpp`, "as in NTP"), off either way by the path's asymmetry | `lsl_time_correction_ex()` asked every second (liblsl answers from its cache and probes again on its own schedule); each new estimate is a pair of an UNBIASED (least squares) fit: the remote time, and the ysp_rt time of remote time plus offset; round trips over `max_unc_ns` (5 ms) refused. Rejected: the BRACKET fit. This is the XDF practice (raw stamps, offsets beside them, refit later) done online, with drift. No liblsl post-processing (`proc_clocksync`, `proc_dejitter`): the raw stamps and the offsets go in the log, so the analysis can refit |
| Event times | Not measured: As `ysp/device.h`: an event cannot happen after it arrived | The remote fit's map of the sample's stamp; before it has a pair, the local map of stamp plus the newest offset; clamped to the read time (counted) |
| `unc_us` | Not measured: Half the round trip bounds an asymmetric path's error. A bound from the fits' own evidence, not a measurement | Half the newest round trip or the remote fit's spread, whichever is larger, plus the local fit's widest bracket; 65535 before any correction |
| `ticks` | Not measured: The OFFSET records carry the whole stamps for an offline refit | The remote stamp in microseconds, low 32 bits, with `YIN_DEVTICKS` |
| Stamp tier | Not measured: No loopback has checked an LSL source. Kothe et al. 2025 measured 6 to 20 ms per-device offsets that LSL cannot see | `YIN_TIER_UNKNOWN`, stamp source SDK |
| Markers in | Not measured: `yin_event` has no room for text | One event per sample: kind `desc.kind` (SYNC by default), PRESS, `code` the integer marker or the decimal value of a string marker (0 when it is not one); the text to `desc.text_sink` and to TEXT records |
| Numbers in | Not measured: devices_spec 4.8: samples to the stream, events to the bridge. The edge detector is the analog edge detector of devices_spec 10.1, in its simplest form | Every sample to `desc.stream` (a ring in the caller's memory); threshold crossings on up to 8 channels as PRESS (up) and RELEASE (down) events, hysteresis per edge |
| Stream ring | Not measured: A drop must never overwrite what the writer has not read; a newest-sample reader must never block the reader. A sequence lock copies racing bytes, a data race in C11, which ThreadSanitizer would report | Single producer (the reader), single consumer; fixed records (ysp_rt ns, the LSL stamp, the channels); full means the new sample is dropped and counted, with a DROP record at most once a second; a newest-sample slot behind a try-lock: the reader skips the update when a display holds it, and the next chunk updates it |
| Gaps in a regular stream | Not measured: The data file must say where samples are missing | A step between stamps above 1.5 periods is a STREAM_GAP record with the samples missing |
| Outlet timestamps | Not measured: The push and its LSL time are both in the log; a marker stamped with the flip's onset lets a receiver measure light minus onset directly | `lsl_local_clock()` read inside a ysp_rt bracket at each push; the record holds the bracket and the LSL stamp; `ynet_out_mark_at()` stamps a ysp_rt time mapped back through the local fit |
| Markers at the flip | Not measured: No second scheduler, as `ysp/device.h` | `ynet_trigger_channel()` for `ysp/screen.h`: the marker goes at the planned vblank, stamped with the deadline |
| Threads | `net_loopback` on the Windows laptop: the open's wait for the first time correction showed as a 90 ms tail in marker latency when markers came during it. Not waiting would give the first events the read time and unc_us 65535 (devices_spec 4.8) | One reader thread per inlet, elevated; `desc.manual` and `ynet_inlet_poll()` for none; outlets have no thread (liblsl sends). At open the reader waits in the first time correction (liblsl probes for it); samples queue in liblsl meanwhile and are mapped correctly after |
| Same-host offset | WSL2 on the Windows laptop, liblsl 1.17.5: liblsl's offset for a same-host stream was -7 to -16 us, not 0 (Windows, liblsl 1.17.7: -14 to -26 us), and the mapping error followed it ([Real liblsl](#real-liblsl-windows-and-wsl2)). A rule "hostname equal, offset 0" would remove it, but the hostname is the sender's claim | Not assumed 0: liblsl's estimate is used for a stream of this machine too |
| Allocation | Not measured: devices_spec principle 5. liblsl allocates each string sample; the header frees it with `lsl_destroy_string()` | None after start, except what liblsl does inside |
| Key and role storage | Not measured: The reader resolves the key again after every loss; through the caller's pointer it read memory the caller may have reused ([Open, close and units](#open-close-and-units)) | Copied into the handle (`YNET_KEY_MAX` 668, `YNET_ROLE_MAX` 32); longer fails the open |
| liblsl's time correction: truncate or round to ns | Not measured: Truncation put a negative offset up to 1 ns toward 0. The rounded value moves a mapped time by at most 0.5 ns, below the fit's 1 ns step ([Open, close and units](#open-close-and-units)) | `llround()` at the `lsl_time_correction_ex()` call, once; the stats and the OFFSET record carry the same value |
| A TEXT record's step: 34 characters, or what `"<what> "` leaves | Not measured: A fixed step lost 1 to 5 characters a record for a `what` longer than "mark". gcc 15.2 (Ubuntu 26.04) reported the cut as `-Wformat-truncation`, which failed the `-Werror` build ([TEXT records](#text-records)) | What the record holds; text copied with `memcpy`, not `snprintf` |
| A time near `INT64_MAX` (a wait, `retry_ns`, `correct_ns`) | Not measured: The plain sum overflowed into a past time: the wait timed out at once, and a resolve or a correction came at every poll ([Times without end](#times-without-end)) | Now plus the time saturates at `INT64_MAX`: "forever", "never" |
| Match key escapes, quotes and case | Linux desktop: against liblsl 1.16.2 the listed keys of streams with `'`, `:`, `"`, `%` and `é` open their streams, and two injection keys find nothing; 20,000,000 fuzz inputs, no report. A `:` in a stream name moved the fields; a decoded `'` could end the XPath literal and add terms (`or` binds after `and`, so the session check went too). liblsl's `=` compares bytes ([Match key escapes](#match-key-escapes)) | ysp/device.h's `%XX` set; `'` and `"` not escaped; a field with `'` in double quotes in the predicate; both quotes or a control byte refused; exact case |
| `ynet_inlet_wait_running()`: the clock after the look, or before it | Not measured: A caller stalled between the look and a later clock read gave TIMEOUT for a stream that ran in the stall ([The clock before the look](#the-clock-before-the-look)) | Before it; the wait can end one look past its deadline (manual mode: up to a whole open, about 4 s with the defaults) |
| Silence: the clock after an empty pull, or before it | Not measured: A reader stalled after the pull made a sending stream LOST | Before it; LOST comes up to one pull timeout later |
| A FAILED inlet: message, state and stats | Not measured: A wait that looked between the reader's message and its state wrote TIMEOUT over the reason, and the snapshot had no stream name ([A FAILED inlet](#a-failed-inlet)) | Written in one hold of the lock (`ynet__fail()`); a wait's message goes by the published state |

### Open, close and units

| Option | Measured | Decision |
|---|---|---|
| The library | Not measured: loading the library fills a handle, an open. `YNET_ERR_NOLIB` and `YNET_ERR_SYMBOL` tell apart only what the message says (where it looked, or which function is missing), and no caller acts on the difference | `bool ynet_lsl_open(lib, path)`, `void ynet_lsl_close(lib)`, `ynet_lsl_error(lib)`. The two codes stay defined for `ynet_strerror()` |
| Outlets and inlets | Not measured: they take a desc and make liblsl objects and a thread, an open | `ynet_outlet_open/close()`, `ynet_inlet_open/close()` |
| The first sample | Not measured: `ynet_inlet_open()` returns while the key resolves, and a caller would poll the state itself | `ynet_inlet_wait_running(in, timeout_ns)` and `YNET_ERR_TIMEOUT`, as `ydev_wait_running()` |
| Key and role | Not measured: the reader resolves `desc.key` again after every loss, and the caller's pointer can point at reused memory | Copied into the handle: `YNET_KEY_MAX` 668 (the size of `ynet_found.key`), `YNET_ROLE_MAX` 32; longer fails the open |
| Times | Not measured: every C time is `int64_t` ns. liblsl takes seconds; the header converts at the call | `ynet_resolve_all(..., wait_ns)`, `ynet_inlet_poll(in, timeout_ns)`, `desc.read_timeout_ns` |
| LSL's values | Not measured: they are liblsl's numbers in liblsl's units. `max_buflen` is seconds, or hundreds of samples for an irregular stream, and the time correction is a difference on the LSL clocks. The `lsl_` prefix says so, as on the stamps (`lsl_s`), which stay double seconds | `desc.lsl_max_buflen`, `ynet_stats.lsl_offset_ns` and `lsl_rtt_ns` |
| `ynet_stream_init()` | Not measured: it is an init that checks its arguments | Returns 0 or `YNET_ERR_ARG` |
| Names of the time correction | Not measured: `lsl_` says whose numbers they are, a difference between two LSL clocks and liblsl's round trip, not ysp_rt times; `_ns` says the unit | `lsl_offset_ns`, `lsl_rtt_ns`, `int64_t` (two 8-byte fields: the struct's size and layout are those of two doubles) |
| Rounding | Not measured: to nearest is symmetric for a negative offset; a truncating record payload (`(int64_t)(off * 1e9)`) put a negative offset up to 1 ns toward 0 | `llround(s * 1e9)` at the `lsl_time_correction_ex()` call, once; the YNET_REC_OFFSET record carries the same rounded value as the stats |
| The maps | Not measured: the rounded value moves a mapped time by at most 0.5 ns, below the fit's own step (1 ns ticks) | The stamp plus `lsl_offset_ns * 1e-9` |
| The stamps and `lsl_max_buflen` | Not measured: they are values on liblsl's clock and liblsl's own parameter (conventions.md keeps them as the exception) | Double seconds, liblsl's units |

### TEXT records

| Option | Measured | Decision |
|---|---|---|
| Text characters a record for "in", "uid" | Not measured: counted, `"<what> "` leaves 35 or 36, above the cap | 34 (the cap); a fixed step of 34 lost 0 |
| Text characters a record for "mark", "role", "name", "type", "host" | Not measured: counted, `"<what> "` leaves 34 | 34; a fixed step of 34 lost 0 |
| Text characters a record for "inlet", "wrong" | Not measured: counted | 33; a fixed step of 34 lost 1 a record |
| Text characters a record for "outlet", "source" | Not measured: counted | 32; a fixed step of 34 lost 2 a record |
| Text characters a record for "ambiguous" | Not measured: counted | 29; a fixed step of 34 lost 5 a record |
| The step | Not measured: the next record starts where this one stopped; a reader that joins the records gets the text whole | What the record holds: 34 characters, or the room `"<what> "` leaves |
| The cap of 34 | Not measured: the manual says "34 characters each" for "mark" and "in" records | Kept; those records keep their layout |
| `snprintf` | gcc 15.2 (Ubuntu 26.04 arm64 container) reported the truncation as `-Wformat-truncation` in a Release build, which failed the `-Werror` build of `compile_net_c`, `compile_net_cxx` and `test_net` | Replaced by two `memcpy` calls |

### Times without end

| Option | Measured | Decision |
|---|---|---|
| `ynet_inlet_wait_running()`: now + timeout | Not measured: the plain sum of `INT64_MAX` overflowed, and the wait timed out at the first look | Saturate: waits |
| A resolve: now + `desc.retry_ns` (after a failed resolve, and after a loss) | Not measured: the plain sum gave a resolve at every poll | Saturate: never |
| A correction: now + `desc.correct_ns` (at the open, and on the reader) | Not measured: the plain sum gave a correction at every poll | Saturate: the open's correction, then none |

### Match key escapes

| Option | Measured | Decision |
|---|---|---|
| Escapes | Not measured: a key rule | `%` and two hex digits is one byte. `ynet_key_format()` writes `%`, `:`, a space, control bytes and bytes above 0x7E of every field as `%XX`, upper case |
| Decoding | Not measured: a key rule | `ynet_key_parse()` decodes. Hex digits can be upper or lower case. A `%` without two hex digits is itself. `%00` is refused |
| Fields | Not measured: a key rule | Each field ends at its `:`, the hostname too. Decoded, a name, source_id and hostname hold at most 63 bytes, a type 31 |
| Empty fields | Not measured: a key rule | An empty or missing field in the pattern matches every value |
| Case | Not measured: a key rule | Exact, after decoding |
| The predicate | Linux desktop, `tests/fuzz/net_key_fuzz.c` under ASan and UBSan: each predicate is refused exactly when a field has a control byte or both quotes, and otherwise reads back, literal by literal, as one term per set field; 20,000,000 inputs, no report. A predicate always in single quotes, and one that takes both quotes, each fail it within 100,000 inputs | A field with `'` goes in double quotes. A field with both quotes or a control byte is refused |
| Length | Not measured: every byte of every field escaped | A key has at most `YNET_KEY_MAX - 1` (667) characters. `ynet_key_format()` refuses a key that does not fit its buffer: -1 and an empty string |
| Found streams | Not measured: a cut name resolves no stream | `ynet_found.key` is empty when a field is longer than `ynet_key` holds. `ynet_stats.found` holds the fields as they are; the inlet's TEXT records spell them escaped |
| Plain keys | Not measured: a key without the escaped bytes has nothing to decode | The same as without escapes |
| Which escape | Not measured: one rule for every ysp key. A listing separates columns with spaces, a control byte cannot be seen, and invalid UTF-8 is not a JSON or Python string | ysp/device.h's: percent-encoding of the same bytes |
| `'` and `"` | Not measured: they are not in device.h's set. A JSON writer escapes `"` | Not escaped in the key |
| The last field (hostname) | Not measured: device.h needs a "runs to the end" rule because every Linux location has a `:` and keys on disk have it. No lsl key on disk has a fifth field. liblsl's hostname is the sender's `gethostname()` (`asio::ip::host_name()`), not an address, so an IPv6 literal does not appear. Linux `sethostname()` takes any bytes, and a peer can send any hostname in its stream info, so a `:` can still appear. With the rule, `lsl:a:b:c:d:` would name host `d:` and not `d` | Ends at `:` and is escaped as the other fields; no "runs to the end" rule |
| Case of the match | Not measured: the inlet resolves through liblsl's XPath predicate, whose `=` compares bytes. A case-insensitive `ynet_key_match()` would say that a key matches a stream that the inlet cannot find, and a key that matched one stream could become ambiguous | Exact |
| Compare encoded or decoded | Not measured: `%3a`, `%3A` and a needless `%41` name the same stream | Decoded, both keys |
| `%00` | Not measured: a field is a C string; liblsl gives no field with a NUL | Refused |
| `'` in a field | Linux desktop, `tests/loopback/net_loopback.c` against liblsl 1.16.2: outlets named `ysp-loop o'k:1`, `ysp-loop say "hi" 50%` and `ysp-loop café` are listed as `lsl:ysp-loop%20o'k%3A1:...`, `lsl:ysp-loop%20say%20"hi"%2050%25:...` and `lsl:ysp-loop%20caf%C3%A9:...`, and each listed key opens an inlet on its stream. The term `source_id='ysp-loop-keys'` alone matches the 3 streams; the keys `lsl:x%27 or source_id=%27ysp-loop-keys` and `lsl:x%27 or %27%27=%27` stay OPENING for 2 s with no "ambiguous": the quotes hold. XPath 1.0 has no escape, and a refused `'` let `%27` pass the rig profile's raw check of `'` and reach the predicate | Double quotes in the predicate; a stream named `o'brien` resolves |
| Both quotes, control bytes | Not measured: no XPath 1.0 literal holds both quotes; `concat()` could, but is not tested against liblsl. liblsl sends the query as one line of a UDP packet (`resolve_attempt_udp.cpp`), so a line end cuts it. A control byte is not valid XML in the stream's info | Refused at the inlet's open; control bytes also at an outlet's open |
| Key buffer | Not measured: every key that the listing writes can be an inlet's key | `YNET_KEY_MAX` 668, for `desc.key`, the handles and `ynet_found.key`. The handles hold 428 bytes more than with 240 (an inlet is about 190 KB) |
| A found field too long for `ynet_key` | Not measured: a cut name resolves no stream, or another one with that prefix | No key (empty), not a cut key |

### The clock before the look

| Option | Measured | Decision |
|---|---|---|
| `ynet_inlet_wait_running()` | Not measured: a stall after the look moves only the next clock read | The clock before each look at the state; TIMEOUT when that clock was at or past the end and the look found no final state. The wait can end one look after its deadline: a `ynet_inlet_state()` with the reader thread; in manual mode a `ynet_inlet_poll()`, which can be a whole open when `retry_ns` has passed (a resolve, `resolve_ns`, 500 ms; the stream's open, `resolve_ns` + 1 s; the first time correction, up to 2 s), about 4 s with the defaults |
| `desc.now` | Not measured: a stall moves that clock, so it does not give a false TIMEOUT | A poll that does not move the caller's clock gives TIMEOUT |
| Silence | Not measured: the clock after the pull included a stall, so a stream that sent in the stall was LOST | A regular stream is SILENT when no sample came for `silent_ns` before the start of an empty pull. LOST comes up to one pull timeout later |
| `ynet_resolve_all()` | Not measured: one liblsl call with the wait; no loop of its own | No clock of its own |

### A FAILED inlet

| Option | Measured | Decision |
|---|---|---|
| The reader | Not measured: a wait sees the reason and FAILED together, or neither | Writes its message and the published state (`snap.state`) in one hold of the lock, after the FAILED record; both wrong-stream paths |
| The wait's message | Linux desktop, fake liblsl: a wait that looked before FAILED and wrote its message after it put TIMEOUT ("not running in time (state opening)") over the reason | Goes by the published state, read under the lock when the message is written. A wait that ends after FAILED returns `YNET_ERR_STATE` and keeps the reason, also on its TIMEOUT path |
| The FAILED snapshot | Not measured: with only the state published, `ynet_inlet_stats()` gave FAILED with the stats of the last publish (no stream name, uid or resolve count) while `ynet_inlet_error()` named the stream | `ynet__fail()` refreshes the stats and copies them whole, with the clock origins, in the hold of the lock that writes the message; both wrong-stream paths call it. The stats agree with the message and the state |
| The edge check | Not measured: a test of channel 3 of a 1-channel stream passes with `>` for `>=`, and did not check the message | A boundary test: an edge on channel 2 of a 2-channel stream is FAILED with "edge 0 reads channel 2 of 2", also through the wait; channel 1 runs |

### Version steps

| Option | Measured | Decision |
|---|---|---|
| Match key escapes | Not measured: `ynet_found`, `ynet_outlet` and `ynet_inlet` change size, a function is new, and the key of some streams changes | Minor |
| The clock before the look | Not measured: no API or layout change | Patch |
| A FAILED inlet's reason | Not measured: no API or layout change | Patch |
| A FAILED inlet's snapshot | Not measured: no API or layout change | Patch |

## Measurements

### Real liblsl: Windows and WSL2

2026-10-09. Windows: the development laptop (Windows 11, Iris Xe, on AC),
MSVC 19.44 (Release) and MinGW-w64 gcc 16.1 (-O2), liblsl 1.17.7 from
`tools/vendor_lsl.py`. Linux: WSL2 (kernel 6.18, 8 CPUs) on the same
laptop, gcc 11.4 (-O2), with the liblsl 1.17.5 installed there (it came
with the LabRecorder 1.17.0 `.deb`, dpkg package `labrecorder`, installed
2026-06-11, which ships `/usr/lib/liblsl.so.1.17.5`). The vendored 1.17.7
`jammy_amd64` build passed the quick loopback on WSL2 too. Timings ran
under the measurement lock (`psy-guard.sh time`, load 10 to 17 %).
`net_loopback --two --seconds 10`, three runs on each, under the
measurement lock. "Push" is the ysp_rt time just before `ynet_out_mark()`;
the sender wrote it into the marker. Ranges are over the three runs.

| Measure | Windows, liblsl 1.17.7, one process | Windows, two processes | WSL2, liblsl 1.17.5, one process | WSL2, two processes |
|---|---|---|---|---|
| `lsl_local_clock()` minus ysp_rt | 0 at the first bracket (under 0.5 us); 10000 brackets in 2 s within -8 to +18 us of it, p1 to p99 within 0.8 us; bracket p50 0.1 us, p99 0.6 to 1.3 us | the same clock | -1 us at the first bracket; within -28 to +10 us, p1 to p99 within 1.8 us; bracket p50 0.1 us, p99 1.3 us | the same clock |
| Marker latency: the sink's call minus the push | p50 89 to 121 us, p99 269 to 299 us, max 319 to 727 us | p50 96 to 119 us, p99 282 to 411 us, max 340 to 440 us | p50 158 to 194 us, p99 396 to 532 us, max 574 to 596 us | p50 140 to 153 us, p99 472 to 809 us, max 661 to 1173 us |
| Mapping error: the event's t minus the push | p50 -15 to -23 us; all within -39 to +68 us | p50 -12 to -15 us; all within -24 to +10 us | p50 -5.5 to -15 us; all within -31 to +52 us | p50 -4.5 to -13 us; all within -18 to +12 us |
| liblsl's offset for a same-machine stream (truly 0) | -14 to -25 us, round trip 89 to 107 us | -16 to -26 us, round trip 87 to 116 us | -7 to -16 us, round trip 82 to 90 us | -10 to -14 us, round trip 77 to 89 us |
| 10 kHz x 4 channels, float32, 10 s | 100020 to 100030 samples, 0 dropped, 0 gaps, 0 clamped; reader 46 to 51 ns a sample (about 104 a chunk); ring lag up to 22 ms | 100000 samples, 0 dropped, 0 gaps; reader 16 to 24 ns a sample | 100020 to 100060 samples, 0 dropped, 0 gaps, 0 clamped; reader 71 to 114 ns a sample (about 100 a chunk); ring lag up to 21 ms | 100000 to 100010 samples, 0 dropped, 0 gaps; reader 44 to 62 ns a sample |
| Fits after 10 s | local 0.000 ppm, bracket 0.00 us; remote +0.35 to +0.88 ppm (truly 0), spread 5 to 11 us | remote +0.11 to +0.50 ppm, spread 4 to 6 us | local 0.000 ppm, bracket 0.04 us; remote -0.13 to +1.10 ppm, spread 4 to 14 us | as one process |
| Resolve for a missing key | OPENING, 3 resolves in 3 s | | the same | |
| Disappear and return | LOST within 3 s; RUNNING 2.1 s after the outlet was made again; one GAP record (from 0.22 s before the outlet went to 5.14 s after) | | the same, to 10 ms | |

The ring lag is the 10 ms pull plus the test's 10 ms drain. The mapping
error follows liblsl's same-host offset error (see the decision
"Same-host offset"). The reader's cost at 10 kHz is under 0.12 % of one
CPU on both.

**Under load, not diagnosed.** Two Windows runs outside the measurement
lock, while other workers' builds ran (the guard saw 43 to 75 % load
minutes later), delivered the 10 kHz stream at 218 and 1050 Hz with up
to 9.2 s of lag, and markers at a p50 of 42 and 685 ms. liblsl alone, with
none of this header's code (a scratch program: one outlet, one inlet, the
same pushes), did the same then: 0.97 to 1.41 kHz with 4.2 to 4.5 s of
lag. Minutes later, quiet, it delivered 9990 Hz with 2.9 ms of lag. The
machine runs Cisco AnyConnect, Tailscale and four Hyper-V adapters; which
of them, or the load itself, slows liblsl's local TCP was not found. A rig
should run nothing else, and the check is this loopback before a
session.

On 2026-10-10, with the time correction in ns, one run of
`tests/loopback/net_loopback.c --two --seconds 10` against liblsl 1.17.7
(Windows 11, MSVC 19.44 Release, under the measurement lock) gave offsets
of -23.0 and -16.4 us, round trips of 100.0 and 92.9 us (one and two
processes), and a mapping error of -35.1 to +6.9 us.
### Windows, the fake liblsl
`test_net` (MSVC, Release), the reader thread at 10 kHz x 4 channels for
10 s, three runs under the measurement lock: 100010 to 100040 samples, 0
dropped, 0 gaps; reader 28 to 37 ns a sample with 10 samples a chunk
(the fake's 1 ms pushes); ring lag up to 12 to 20 ms. This is the
header's own cost; liblsl's is not in it.

### Simulated streams on the fake liblsl

`tests/adapt/net_test.c` on a virtual clock, 2026-10-09, the Windows
laptop and WSL2:

- A remote 10 kHz, 6-channel stream on another clock 987.654321 s away
  and 50 ppm fast, corrections every 2 s with round trips of 0.2 to
  0.6 ms and an offset error uniform within half the round trip (a
  pessimistic model of liblsl's): 200000 samples, none dropped, no gaps;
  the map within 150 us after 10 s (all samples -108 to +184 us); the fit
  at -53.6 ppm against -50.0; 1999 edges, each at its sample.
- Markers in one process: 20 string markers with text up to 43 bytes,
  each event within its `unc_us` of the push; `mark_at` 12.3 ms back
  lands within `unc_us`; a mark stamped 50 ms ahead is clamped to its read
  time and counted.
- A LabStreamer-like stream in one process (an outlet named Data, 6
  float32 channels at 10 kHz, a `ysp-flips` marker outlet as the trigger
  channel, a Latencies-style string inlet): 10 markers at their deadlines
  with their names; 10 light edges 5.3 to 5.4 ms after their deadlines;
  no gaps.
- Corrections with 8 to 24 ms round trips: all refused, the remote fit
  empty, `unc_us` at least 4 ms.
- The lifecycle: 5 missing samples give one STREAM_GAP of 5; a
  256-sample ring given 300 drops 44 with one DROP record; 1 s of silence
  gives LOST (SILENT); the outlet gone gives LOST (DISCONNECTED) at once;
  an outlet made again on a clock 5 s away runs with the new clock's map
  at the first sample.
### Remote fit: least squares or a lower envelope

A simulation (a scratch program on `ysp/rt.h`'s fit, not in the
repository) of liblsl-like corrections: a remote clock at a rate error,
corrections every 1 to 5 s with round trips drawn uniformly from 0.5 to
1.5 times a nominal value and the offset off by a uniform error within
half the round trip; 20 seeds, 60 s, the map's largest error after 10 s:

| Rate, round trip, interval | UNBIASED (least squares) | BRACKET (lower envelope of mid + rtt/2) | Newest offset |
|---|---|---|---|
| 50 ppm, 400 us, 2 s | 185 us | 546 us | 375 us |
| 50 ppm, 400 us, 1 s | 158 us | 300 us | 335 us |
| 0 ppm, 400 us, 2 s | 185 us | 546 us | 286 us |
| 50 ppm, 100 us, 2 s | 46 us | 137 us | 165 us |
| 10 ppm, 1 ms, 2 s | 462 us | 1365 us | 719 us |
| 50 ppm, 400 us, 5 s | 406 us | 701 us | 499 us |

liblsl keeps the best of several probes, so its offsets scatter less than
this model's; the order of the three did not change across the rows.

## Not done

- **CI's loopback** runs on Windows and Linux after `tools/vendor_lsl.py`
  (cached by `actions/cache`): about 30 s each, plus a configure and one
  target on Windows. It has not run on GitHub's runners; its checks
  (no drops, no gaps at 10 kHz) may need slack there if a runner is as
  slow as the loaded laptop above. macOS has no fetch and runs only the
  fake-liblsl test.
- **The LabStreamer.** Not attached. Its stream names, the Data channels'
  units and the meaning of `event_time` are not in its manual; the
  example's defaults are guesses that `net_stream_view --list` corrects.
  Whether it matches a trigger event that arrives after the light
  (`--mark record`) is unknown.
- **`net_labstreamer_flip`** was built (MSVC with SDL3) but not run: it
  needs liblsl and the device.
- **macOS**: the fake-liblsl test ran on the M2 Mac mini; no real liblsl
  ran on macOS, and the macOS library names were not checked against a
  release. `tools/vendor_lsl.py` does not open the macOS `.pkg`.
- **rig_spec 4.7's UDP triggers and the clock offset between two ysp
  machines**: not in the header.
- **Outlets as ysp/device.h outputs**: `ydev_out_mark()` on a box does not
  also send an LSL marker; a player that wants both calls both.
- **The same-host offset**: liblsl's -7 to -16 us error for a stream of
  this machine is kept (see the decision).
- **A latency table for the rig profile**: no tool stores an LSL role's
  `bounds`; `net_labstreamer_flip` prints the numbers a `--store` would
  write.
- **One CPU under an `rtprio` grant**: an inlet whose reader thread runs
  SCHED_FIFO steps without a sleep while OPENING or FAILED when it uses
  `desc.now`. On the Linux desktop with a hard `RLIMIT_RTPRIO` of 50 and
  `taskset -c 0`, such a reader held the only CPU from the main thread
  that opens the test's gates, and `tests/adapt/net_test.c` hung. The
  test's inlets on a reader thread set `desc.no_elevate`; its 10 kHz
  producer thread still elevates.
