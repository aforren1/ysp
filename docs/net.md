# ysp/net.h

Status: v0.4.3, 2026-12-21 (a FAILED inlet's snapshot has the reader's whole stats, see "A FAILED inlet's snapshot (v0.4.3)"); v0.4.2, 2026-12-21 (a wait that ends after FAILED gives the reader's reason); v0.4.1, 2026-12-21 (the waits read the clock before they look); v0.4.0, 2026-12-16 (match key escapes); v0.3.0, 2026-10-10 (v0.1.0, 2026-10-09, for the measurements). Lab Streaming Layer (LSL) outlets and inlets on
the ysp_rt clock, with liblsl loaded at run time. This is step 4 of
`docs/devices_spec.md` section 14.2 and the LSL part of `docs/rig_spec.md`
4.7. The header's manual is the reference; this page has the decisions,
the LabStreamer notes, the how-to guides and the measurements.

The UDP triggers and the clock offset between two ysp machines of
rig_spec 4.7 are not in this version.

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

It downloads liblsl v1.17.7 (the newest release GitHub does not mark as a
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
rig's reference instrument. The commands are in "LabStreamer hand test"
below.

## Decisions

| Question | Decision | Why |
|---|---|---|
| Prefix | `ynet_`, `YNET_` | rig_spec 4.7 named it; the README has no other `ynet_` |
| Dependencies | `ysp/rt.h` and `ysp/input.h`. Glue for `ysp/screen.h` (a trigger channel that sends a marker at the flip) and `ysp/device.h` (a role index from `ydev_roles`) when those come first | An LSL rig need not build `ysp/serial.h` and `ysp/box.h`; the glue pattern is `ysp/device.h`'s |
| liblsl | Loaded at run time (`LoadLibraryExA` without the current folder, as `ysp/parallel.h` loads InpOut; `dlopen`), 28 functions declared in the header from liblsl's `lsl_c.h` (read at `sccn/liblsl` `main` on 2026-10-09; the same names resolved in liblsl 1.17.5); the table is a struct the caller can fill (tests fill it with a fake) | devices_spec principle 4 and decision 7. A fake table runs every path of the header in CI without liblsl and without a network |
| Instance type | Two new instance types, `ynet_outlet` and `ynet_inlet`, not a family of `ysp/device.h` | `ysp/device.h`'s instance is a byte transport with a `ysp/box.h` decoder, timer queries and encoders. LSL moves typed samples with the sender's stamps, and liblsl owns the connection, so none of that applies. What the device model needs is kept: the lifecycle and its state numbers, roles, the record layouts, the sink, the source entry and a stream ring |
| Records | Source `YRT_SRC_NET` (10, reserved in `ysp/rt.h`); kinds 1, 2, 3 and 5 have the layouts of `YDEV_REC_STATE`, `_GAP`, `_TEXT` and `_OUT`; kinds 32 and up are this header's; `aux` is the role index | One reader for device and LSL records; the role index joins them, as for devices. `ysp/device.h` is not changed |
| Roles in the rig profile | `ysp/rigfile.h` takes family `lsl` with a key `lsl:<name>:<type>:<source_id>:<hostname>`; `yrig_open_device()` refuses it with a message that names `ysp/net.h`; `yrig_source_role()` gives tier 1 to a checked `lsl` input as to the other device-clock families | The profile names a stream as it names a port; the player starts the instance with this header |
| Match key | `lsl:<name>:<type>:<source_id>:<hostname>`; an empty field matches anything; `%XX` escapes, and a field with `'` goes into the predicate in double quotes ([Match key escapes](#match-key-escapes-v040)) | The form of the serial keys. More than one match: the inlet stays OPENING and logs "ambiguous", as two FTDI cables with blank EEPROMs would. Add the source_id or the hostname |
| Identify | A stream whose format or channel count is not `desc.format` / `desc.channels` is FAILED | A key that finds the wrong stream must fail before the session (devices_spec 4.6) |
| Reconnect | liblsl's own recovery is off (`recover` 0). Lost error or silence: LOST, the inlet destroyed, resolved again every `retry_ns`; a GAP record when it runs again; both fits restart | The lifecycle and the gap must be in the log (devices_spec 4.7). liblsl's silent recovery hides both. A restarted outlet can be on another clock |
| Silence | LOST after `silent_ns` (1 s) without a sample for a regular stream; never for an irregular one (markers), which goes LOST only on liblsl's lost error | A marker stream is silent by nature |
| Clock: local | A BRACKET fit (`ysp/rt.h`) of `lsl_local_clock()` against the ysp_rt clock: the tightest of 8 brackets every second | liblsl's clock is `std::chrono::steady_clock`. On Windows that is QPC as ysp_rt is, on Linux `CLOCK_MONOTONIC`, but neither is a documented promise. A fit costs 0.1 us a pair and states its width |
| Clock: remote | `lsl_time_correction_ex()` asked every second (liblsl answers from its cache and probes again on its own schedule); each new estimate is a pair of an UNBIASED (least squares) fit: the remote time, and the ysp_rt time of remote time plus offset; round trips over `max_unc_ns` (5 ms) refused | liblsl's offset is the midpoint of its best of several probes (`time_receiver.cpp`, "as in NTP"), off either way by the path's asymmetry. Measured ("Remote fit" below): least squares beat a lower envelope of bracket ends by 1.7 to 3.0 times and the newest offset alone by 1.2 to 3.6 times (max error after 10 s); BRACKET was the first build and is deleted. This is the XDF practice (raw stamps, offsets beside them, refit later) done online, with drift. No liblsl post-processing (`proc_clocksync`, `proc_dejitter`): the raw stamps and the offsets go in the log, so the analysis can refit |
| Event times | The remote fit's map of the sample's stamp; before it has a pair, the local map of stamp plus the newest offset; clamped to the read time (counted) | As `ysp/device.h`: an event cannot happen after it arrived |
| `unc_us` | Half the newest round trip or the remote fit's spread, whichever is larger, plus the local fit's widest bracket; 65535 before any correction | Half the round trip bounds an asymmetric path's error. A bound from the fits' own evidence, not a measurement |
| `ticks` | The remote stamp in microseconds, low 32 bits, with `YIN_DEVTICKS` | The OFFSET records carry the whole stamps for an offline refit |
| Stamp tier | `YIN_TIER_UNKNOWN`, stamp source SDK | No loopback has checked an LSL source. Kothe et al. 2025 measured 6 to 20 ms per-device offsets that LSL cannot see |
| Markers in | One event per sample: kind `desc.kind` (SYNC by default), PRESS, `code` the integer marker or the decimal value of a string marker (0 when it is not one); the text to `desc.text_sink` and to TEXT records | `yin_event` has no room for text |
| Numbers in | Every sample to `desc.stream` (a ring in the caller's memory); threshold crossings on up to 8 channels as PRESS (up) and RELEASE (down) events, hysteresis per edge | devices_spec 4.8: samples to the stream, events to the bridge. The edge detector is the analog edge detector of devices_spec 10.1, in its simplest form |
| Stream ring | Single producer (the reader), single consumer; fixed records (ysp_rt ns, the LSL stamp, the channels); full means the new sample is dropped and counted, with a DROP record at most once a second; a newest-sample slot behind a try-lock: the reader skips the update when a display holds it, and the next chunk updates it | A drop must never overwrite what the writer has not read; a newest-sample reader must never block the reader. A sequence lock was the draft; its copy of racing bytes is a data race in C11, which ThreadSanitizer would report |
| Gaps in a regular stream | A step between stamps above 1.5 periods is a STREAM_GAP record with the samples missing | The data file must say where samples are missing |
| Outlet timestamps | `lsl_local_clock()` read inside a ysp_rt bracket at each push; the record holds the bracket and the LSL stamp; `ynet_out_mark_at()` stamps a ysp_rt time mapped back through the local fit | The push and its LSL time are both in the log; a marker stamped with the flip's onset lets a receiver measure light minus onset directly |
| Markers at the flip | `ynet_trigger_channel()` for `ysp/screen.h`: the marker goes at the planned vblank, stamped with the deadline | No second scheduler, as `ysp/device.h` |
| Threads | One reader thread per inlet, elevated; `desc.manual` and `ynet_inlet_poll()` for none; outlets have no thread (liblsl sends). At open the reader waits in the first time correction (liblsl probes for it); samples queue in liblsl meanwhile and are mapped correctly after | devices_spec 4.8. Not waiting would give the first events the read time and unc_us 65535. The loopback's first run showed the wait as a 90 ms tail in marker latency when markers came during it |
| Same-host offset | Not assumed 0: liblsl's estimate is used for a stream of this machine too | Measured: liblsl's offset for a same-host stream was -7 to -16 us, not 0, and the mapping error followed it. A rule "hostname equal, offset 0" would remove it; not done, because the hostname is the sender's claim |
| Allocation | None after start, except what liblsl does inside | devices_spec principle 5. liblsl allocates each string sample; the header frees it with `lsl_destroy_string()` |
| Key and role storage | Copied into the handle (`YNET_KEY_MAX` 668, `YNET_ROLE_MAX` 32); longer fails the open | The reader resolves the key again after every loss; through the caller's pointer it read memory the caller may have reused ([Open, close](#open-close-nanoseconds-and-lsls-own-values-v020)) |
| liblsl's time correction: truncate or round to ns | `llround()` at the `lsl_time_correction_ex()` call, once; the stats and the OFFSET record carry the same value | Truncation put a negative offset up to 1 ns toward 0. The rounded value moves a mapped time by at most 0.5 ns, below the fit's 1 ns step ([Time correction in ns](#liblsls-time-correction-in-nanoseconds-v030)) |
| A TEXT record's step: 34 characters, or what `"<what> "` leaves | What the record holds; text copied with `memcpy`, not `snprintf` | A fixed step lost 1 to 5 characters a record for a `what` longer than "mark". gcc 15.2 (Ubuntu 26.04) reported the cut as `-Wformat-truncation`, which failed the `-Werror` build ([TEXT records](#text-records-keep-every-character-v032)) |
| A time near `INT64_MAX` (a wait, `retry_ns`, `correct_ns`) | Now plus the time saturates at `INT64_MAX`: "forever", "never" | The plain sum overflowed into a past time: the wait timed out at once, and a resolve or a correction came at every poll ([Times without end](#times-without-end-v031)) |
| Match key escapes, quotes and case | ysp/device.h's `%XX` set; `'` and `"` not escaped; a field with `'` in double quotes in the predicate; both quotes or a control byte refused; exact case | A `:` in a stream name moved the fields; a decoded `'` could end the XPath literal and add terms (`or` binds after `and`, so the session check went too). liblsl's `=` compares bytes. Checked against liblsl 1.16.2 and 20,000,000 fuzz inputs ([Match key escapes](#match-key-escapes-v040)) |
| `ynet_inlet_wait_running()`: the clock after the look, or before it | Before it; the wait can end one look past its deadline (manual mode: up to a whole open, about 4 s with the defaults) | A caller stalled between the look and a later clock read gave TIMEOUT for a stream that ran in the stall ([The clock before the look](#the-clock-before-the-look-v041)) |
| Silence: the clock after an empty pull, or before it | Before it; LOST comes up to one pull timeout later | A reader stalled after the pull made a sending stream LOST |
| A FAILED inlet: message, state and stats | Written in one hold of the lock (`ynet__fail()`); a wait's message goes by the published state | A wait that looked between the reader's message and its state wrote TIMEOUT over the reason, and the snapshot had no stream name ([A FAILED inlet's reason](#a-failed-inlets-reason-v042), [snapshot](#a-failed-inlets-snapshot-v043)) |

### Open, close, nanoseconds and LSL's own values (v0.2.0)

v0.2.0 applies the repository conventions (README.md, Conventions). It
breaks the API.

| Question | Decision | Why |
|---|---|---|
| The library | `bool ynet_lsl_open(lib, path)`, `void ynet_lsl_close(lib)`, `ynet_lsl_error(lib)`; were `ynet_lsl_load()` returning `YNET_ERR_NOLIB` or `YNET_ERR_SYMBOL`, and `ynet_lsl_unload()` | Loading the library fills a handle: an open. The two codes told apart only what the message already says (where it looked, or which function is missing), and no caller acted on the difference. The codes stay defined for `ynet_strerror()` |
| Outlets and inlets | `ynet_outlet_open/close()`, `ynet_inlet_open/close()` | They take a desc and make liblsl objects and a thread: an open |
| The first sample | `ynet_inlet_wait_running(in, timeout_ns)` and `YNET_ERR_TIMEOUT`, as `ydev_wait_running()` | `ynet_inlet_open()` returns while the key resolves. The caller had to poll the state itself |
| Key and role | Copied into the handle: `YNET_KEY_MAX` 240 (the size of `ynet_found.key`), `YNET_ROLE_MAX` 32; longer fails the open | The reader resolved `desc.key` again after every loss through the caller's pointer |
| Times | `ynet_resolve_all(..., wait_ns)`, `ynet_inlet_poll(in, timeout_ns)`, `desc.read_timeout_ns` | Every C time is `int64_t` ns. liblsl takes seconds; the header converts at the call |
| LSL's values | `desc.lsl_max_buflen` (was `buffer_s`), `ynet_stats.lsl_offset_s` and `lsl_rtt_s` (were `offset_s`, `rtt_s`) | They are liblsl's numbers in liblsl's units: `max_buflen` is seconds, or hundreds of samples for an irregular stream, and the time correction is in seconds on the LSL clocks. The `lsl_` prefix says so, as on the stamps (`lsl_s`), which stay double seconds |
| `ynet_stream_init()` | Returns 0 or `YNET_ERR_ARG` | It is an init that checks its arguments |

Checked on 2026-10-10 on Windows 11, MSVC 19.44 (/W4 /WX) and MinGW-w64
gcc 16.1 (-Werror): `tests/adapt/net_test.c` with new checks (the loader's
messages and a close on a zeroed lib, after a failed open and twice; the
copied key and role; the role limit; the wait reaching RUNNING, on a closed
inlet, on a wrong stream at once with its reason, and a timeout with nobody
sending). `tests/compile/net.c` names every entry point by type. Mutants
`net-18` (the inlet keeps the caller's key) and `net-19` (a FAILED wait
waits out its timeout) are new; both were caught.

### liblsl's time correction in nanoseconds (v0.3.0)

The user decided on 2026-10-10 that `ynet_stats.lsl_offset_s` and
`lsl_rtt_s` become `int64_t` ns, as every other time in a C API
(conventions.md, Units). It breaks the API; the struct keeps its size and
layout (two 8-byte fields).

| Question | Decision | Why |
|---|---|---|
| Names | `lsl_offset_ns`, `lsl_rtt_ns` | `lsl_` still says whose numbers they are: a difference between two LSL clocks and liblsl's round trip, not ysp_rt times. `_ns` says the unit |
| Rounding | `llround(s * 1e9)` at the `lsl_time_correction_ex()` call, once | To nearest, and symmetric for a negative offset. The old record payload truncated (`(int64_t)(off * 1e9)`), so a negative offset was off by up to 1 ns toward 0; the YNET_REC_OFFSET record now carries the same rounded value as the stats |
| The maps | The stamp plus `lsl_offset_ns * 1e-9` | The local map read the double before; the rounded value moves a mapped time by at most 0.5 ns, below the fit's own step (1 ns ticks) |
| The stamps and `lsl_max_buflen` | Unchanged: double seconds, liblsl's units | They are values on liblsl's clock and liblsl's own parameter (conventions.md keeps them as the exception) |

Checked on 2026-10-10: `tests/adapt/net_test.c` compares both fields with
`llround()` of the fake liblsl's last estimate (362 checks); the compile
check takes their addresses as `const int64_t*`, an error for a `double`.
The readers (`examples/net/stream_view.c`, `labstreamer_flip.c`,
`tests/loopback/net_loopback.c`) print them as before, from ns.
`tests/loopback/net_loopback.c --two --seconds 10` against liblsl 1.17.7
(Windows 11, MSVC 19.44 Release, on the guard) passed: offset -23.0 and
-16.4 us, round trip 100.0 and 92.9 us (one and two processes), mapping
error -35.1 to +6.9 us (v0.1.0: -39 to +68 us). Mutant `net-20`
(truncation, not rounding) is caught, and `net-16`, whose anchor moved,
still is.

### TEXT records keep every character (v0.3.2)

A TEXT record is `"<what> <text>"` in the 40-byte payload: 39 characters
and a NUL. Each record took 34 characters of text and the next record
started 34 characters on. That fits for "mark" (5 + 34) and "in" (3 + 34),
but not for a longer `what`: "<what> " left fewer than 34 characters, and
the characters past the payload were lost.

| `what` | Text characters a record | Lost a record before v0.3.2 |
|---|---|---|
| "in", "uid" | 34 (the cap) | 0 |
| "mark", "role", "name", "type", "host" | 34 | 0 |
| "inlet", "wrong" | 33 | 1 |
| "outlet", "source" | 32 | 2 |
| "ambiguous" | 29 | 5 |

| Question | Decision | Why |
|---|---|---|
| The step | What the record holds: 34 characters, or the room `"<what> "` leaves | The next record starts where this one stopped; a reader that joins the records gets the text whole |
| The cap of 34 | Kept | The manual says "34 characters each" for "mark" and "in" records; those records do not change |
| `snprintf` | Replaced by two `memcpy` calls | gcc 15.2 (Ubuntu 26.04) reported the truncation as `-Wformat-truncation` in a Release build, which failed the `-Werror` build of `compile_net_c`, `compile_net_cxx` and `test_net` |

Checked on 2026-11-06 on the M2 Mac mini (macOS 27.0.1, Apple clang):
`tests/adapt/net_test.c` (391 checks) opens an outlet with a 60-character
key and reads it back whole from 2 "outlet" records of at most 32
characters. Mutants `txt-01` (the step of 34) and `txt-02` (the room
ignored) are caught. In an Ubuntu 26.04 arm64 container (gcc 15.2), the
net targets build with `-Werror` and their tests pass.

### Times without end (v0.3.1)

The sum that ysp/audio.h 0.7.2 fixed (a clock reading plus a duration,
which overflows for `INT64_MAX`) was here too. `ynet__after()` saturates
it at `INT64_MAX`, as in ysp/device.h 0.5.1:

| Sum | What `INT64_MAX` did | Now |
|---|---|---|
| `ynet_inlet_wait_running()`: now + timeout | Timed out at the first look | Waits |
| A resolve: now + `desc.retry_ns` (after a failed resolve, and after a loss) | A resolve at every poll | Never |
| A correction: now + `desc.correct_ns` (at the open, and on the reader) | A correction at every poll | The open's correction, then none |

Checked on 2026-10-27: `tests/adapt/net_test.c` (386 checks) waits with
`INT64_MAX` and `INT64_MAX - 1 ms` on a stream the fake liblsl hides for
300 ms, runs `retry_ns` of `INT64_MAX` after a failed resolve and after a
loss (the outlet back before the next poll), `correct_ns` of `INT64_MAX`,
and a caller's clock moved to 10 s before its end, where the reader's
correction is due and the next one must not be (the fake gives a new
estimate at every call for these). MSVC 19.44 Release, MinGW-w64 gcc
16.1, WSL2 gcc 11.4 at -O2 and with ASan and UBSan. Mutants `ovf-01` to
`ovf-06`: 6 of 6 killed (`ovf-05` and `ovf-06` survived until the fake
gave a new estimate at every call: liblsl's cached estimate is not
counted).

### Match key escapes (v0.4.0)

LSL stream names, types, source ids and host names are free text, set by
the program that makes the stream, on any machine of the network. Before
v0.4.0 a field ended at each `:`. A stream named `EEG:1` moved the fields
of its key, so the key matched the wrong stream or none, and
`ynet_resolve_all()` listed it as `EEG_1`, a key that named no stream.
v0.4.0 uses the escapes of ysp/device.h 0.6.0, so every ysp key reads one
way.

| Rule | Detail |
|---|---|
| Escapes | `%` and two hex digits is one byte. `ynet_key_format()` writes `%`, `:`, a space, control bytes and bytes above 0x7E of every field as `%XX`, upper case |
| Decoding | `ynet_key_parse()` decodes. Hex digits can be upper or lower case. A `%` without two hex digits is itself. `%00` is refused |
| Fields | Each field ends at its `:`, the hostname too. Decoded, a name, source_id and hostname hold at most 63 bytes, a type 31 |
| Empty fields | An empty or missing field in the pattern matches every value |
| Case | Exact, after decoding |
| The predicate | A field with `'` goes in double quotes. A field with both quotes or a control byte is refused |
| Length | A key has at most `YNET_KEY_MAX - 1` (667) characters: every byte of every field escaped. `ynet_key_format()` refuses a key that does not fit its buffer: -1 and an empty string |
| Found streams | `ynet_found.key` is empty when a field is longer than `ynet_key` holds. `ynet_stats.found` holds the fields as they are; the inlet's TEXT records spell them escaped |
| Unchanged keys | A key without the escaped bytes is the same as in v0.3.2 |

| Question | Decision | Why |
|---|---|---|
| Which escape | ysp/device.h's: percent-encoding of the same bytes | One rule for every ysp key. A listing separates columns with spaces, a control byte cannot be seen, and invalid UTF-8 is not a JSON or Python string |
| `'` and `"` | Not escaped in the key | They are not in device.h's set. A JSON writer escapes `"` |
| The last field (hostname) | Ends at `:` and is escaped as the other fields; no "runs to the end" rule as device.h's location has | device.h needs the rule because every Linux location has a `:` and keys on disk have it. No lsl key on disk has one: v0.3.2 refused a fifth field. liblsl's hostname is the sender's `gethostname()` (`asio::ip::host_name()`), not an address, so an IPv6 literal does not appear. Linux `sethostname()` takes any bytes, and a peer can send any hostname in its stream info, so a `:` can still appear: it is escaped. With the rule, `lsl:a:b:c:d:` would name host `d:` and not `d` |
| Case | Exact, as before | The inlet resolves through liblsl's XPath predicate, whose `=` compares bytes. A case-insensitive `ynet_key_match()` would say that a key matches a stream that the inlet cannot find, and a key that matched one stream could become ambiguous |
| Compare encoded or decoded | Decoded, both keys | `%3a`, `%3A` and a needless `%41` name the same stream |
| `%00` | Refused | A field is a C string; liblsl gives no field with a NUL |
| `'` in a field | Double quotes in the predicate | v0.3.2 refused `'`, as XPath 1.0 has no escape. With decoding, `%27` passed the rig profile's raw check of `'` and reached the predicate. Two quote kinds let a stream named `o'brien` be resolved |
| Both quotes, control bytes | Refused at the inlet's open; control bytes also at an outlet's open | No XPath 1.0 literal holds both quotes; `concat()` could, but is not tested against liblsl. liblsl sends the query as one line of a UDP packet (`resolve_attempt_udp.cpp`), so a line end cuts it. A control byte is not valid XML in the stream's info |
| Key buffer | `YNET_KEY_MAX` 668 (was 240), for `desc.key`, the handles and `ynet_found.key` | Every key that the listing writes can be an inlet's key. The handles grow by 428 bytes each (an inlet is about 190 KB) |
| A found field too long for `ynet_key` | No key (empty), not a cut key | A cut name resolves no stream, or another one with that prefix |
| Version | Minor (0.4.0) | `ynet_found`, `ynet_outlet` and `ynet_inlet` change size, a function is new, and the key of some streams changes |

The injection risk. liblsl builds the query `session_id='<id>' and
<predicate>` and sends it to every outlet on the network, which
evaluates it with pugixml (`resolver_impl.cpp`, `stream_info_impl.cpp`,
liblsl 1.16.2). A field that ends its literal adds terms: in single
quotes, the decoded name `x' or source_id='s` gives `name='x' or
source_id='s'`, and `or` binds after `and`, so the session check goes
too. In v0.4.0 that name is `name="x' or source_id='s"`, one literal.

Checked on 2026-12-16 on the Linux desktop (Debian 12, GCC 12.2):

| Check | Result |
|---|---|
| `tests/adapt/net_test.c` (`test_key_escapes()`, `test_key_streams()`) | 4616 checks pass, also under ASan and UBSan (`setarch -R`). Fields with `:`, `%`, `'`, `"`, a space, control and high bytes; lower-case hex, needless and bad escapes, `%00`; empty fields as wildcards; plain keys byte for byte as v0.3.2; each byte 1 to 255 alone in each field; the longest key (667), refused at 666 and at each field's last byte; decoded field limits. Through the fake liblsl: the listed keys of streams named `a:b`, `o'brien`, `say "hi"`, `50%`, `café` and one of 100 bytes (no key); each found by its key and by its name alone; two injection keys find nothing; the longest key opens an inlet |
| `tests/fuzz/net_key_fuzz.c` (new; ctest `net_key_fuzz_seeds`) | Any fields and any pattern. Each key fits `YNET_KEY_MAX`, holds bytes 0x21 to 0x7E and three separators, parses back to its fields; a parsed pattern writes a key that parses back the same; each predicate is refused exactly when a field has a control byte or both quotes, and otherwise reads back, literal by literal, as one term per set field. Self-driven under ASan and UBSan: 20,000,000 inputs (seeds 1 and 2, 88 s and 98 s), no report. A predicate always in single quotes, and one that takes both quotes, each fail it within 100,000 inputs. No libFuzzer run: no clang on this machine |
| `tests/loopback/net_loopback.c` (part "keys") against liblsl 1.16.2 | Three outlets named `ysp-loop o'k:1`, `ysp-loop say "hi" 50%` and `ysp-loop café` are listed as `lsl:ysp-loop%20o'k%3A1:...`, `lsl:ysp-loop%20say%20"hi"%2050%25:...` and `lsl:ysp-loop%20caf%C3%A9:...`, and each listed key opens an inlet on its stream. The term `source_id='ysp-loop-keys'` alone matches the 3 streams; the keys `lsl:x%27 or source_id=%27ysp-loop-keys` and `lsl:x%27 or %27%27=%27` stay OPENING for 2 s with no "ambiguous": the quotes hold |
| Mutants (`tests/mutate/net.toml`) | `key-01` to `key-13`: 13 of 13 killed. The full list: 40 killed, `net-17` survives as expected |

### The clock before the look (v0.4.1)

ysp/eye.h 0.10.0 and ysp/device.h 0.9.1 have the same change
(docs/device.md, "The clock before the look"). `ynet_inlet_wait_running()`
read the state, then the clock. A caller preempted between the two reads
returned YNET_ERR_TIMEOUT for a stream that became RUNNING in the stall.

| Question | Decision | Why |
|---|---|---|
| `ynet_inlet_wait_running()` | The clock before each look at the state; TIMEOUT when that clock was at or past the end and the look found no final state | A stall after the look moves only the next clock read. The wait can end one look after its deadline. With the reader thread that look is a `ynet_inlet_state()`. In manual mode it is a `ynet_inlet_poll()`, which can be a whole open when `retry_ns` has passed: a resolve (`resolve_ns`, 500 ms), the stream's open (`resolve_ns` + 1 s) and the first time correction (up to 2 s), about 4 s with the defaults |
| `desc.now` | Unchanged: a poll that does not move the caller's clock gives TIMEOUT | A stall moves that clock, so it does not give a false TIMEOUT |
| Silence | A regular stream is SILENT when no sample came for `silent_ns` before the start of an empty pull | The clock after the pull included a stall, so a stream that sent in the stall was LOST. LOST now comes up to one pull timeout later |
| `ynet_resolve_all()` | Unchanged | One liblsl call with the wait; no loop of its own |
| Version | Patch (0.4.1) | No API or layout change |

### A FAILED inlet's reason (v0.4.2)

ysp/device.h 0.9.2 has the same fix (docs/device.md, "A FAILED device's
reason"). The reader wrote its message ("has format", "edge reads
channel") under the lock, then published FAILED at the end of its step. A
`ynet_inlet_wait_running()` that looked between the two saw OPENING; when
its deadline had passed, it wrote its TIMEOUT message over the reason. The
next wait saw FAILED and kept that message. From v0.2.0.

| Question | Decision | Why |
|---|---|---|
| The reader | Writes its message and the published state (`snap.state`) in one hold of the lock, after the FAILED record; both wrong-stream paths | A wait sees the reason and FAILED together, or neither |
| The wait's message | Goes by the published state, read under the lock when the message is written. A wait that ends after FAILED returns `YNET_ERR_STATE` and keeps the reason, also on its TIMEOUT path | A wait that looked before FAILED and wrote its message after it put TIMEOUT over the reason |
| Version | Patch (0.4.2) | No API or layout change |

### A FAILED inlet's snapshot (v0.4.3)

v0.4.2 published only `snap.state` with the message (ysp/device.h 0.9.3
has the same fix). Until the step's publish, `ynet_inlet_stats()` gave
FAILED with the stats of the last publish: no stream name, uid or
resolve count, while `ynet_inlet_error()` named the stream.

| Question | Decision | Why |
|---|---|---|
| The FAILED snapshot | `ynet__fail()` refreshes the stats and copies them whole, with the clock origins, in the hold of the lock that writes the message; both wrong-stream paths call it | The stats agree with the message and the state |
| The edge check | A boundary test: an edge on channel 2 of a 2-channel stream is FAILED with "edge 0 reads channel 2 of 2", also through the wait; channel 1 runs | `test_resolve` had channel 3 of a 1-channel stream, which `>` for `>=` passes, and no check of the message |
| Version | Patch (0.4.3) | No API or layout change |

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

## LabStreamer hand test

On the stimulus computer (this laptop), with the LabStreamer on the same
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

## Results

On 2026-10-09. Windows: the development laptop (Windows 11, Iris Xe,
on AC), MSVC 19.44 (Release) and MinGW-w64 gcc 16.1 (-O2). Linux: WSL2
(kernel 6.18, 8 CPUs) on the same laptop, gcc 11.4 (-O2), with the
liblsl 1.17.5 installed there (it came with the LabRecorder 1.17.0 `.deb`,
dpkg package `labrecorder`, installed 2026-06-11, which ships
`/usr/lib/liblsl.so.1.17.5`). On Windows, liblsl 1.17.7 from
`tools/vendor_lsl.py`. The vendored 1.17.7 `jammy_amd64` build passed the
quick loopback on WSL2 too. Timings ran under the measurement lock
(`psy-guard.sh time`, load 10 to 17 %).

### Tests

| Check | Result |
|---|---|
| `tests/adapt/net_test.c` | 340 checks pass on MSVC (Release) and MinGW (-O1, -O2); 339 on WSL2 gcc as C11 and C++17, where liblsl is installed, so the loader's no-library branch is not taken. Also under ASan with UBSan and under ThreadSanitizer (WSL2): clean once the test's own stop flag used the header's atomics |
| Compile checks | `tests/compile/net.c` as C99, C11, C++17 and with `YRT_NO_THREADS`, warnings as errors, on MSVC, MinGW and WSL2 gcc |
| The loader | A path that does not exist: NOLIB, the message names the paths tried and `YSP_LSL_PATH`. A library that is not liblsl (`kernel32.dll`, `libm.so.6`): SYMBOL, naming `lsl_library_version`, the library closed |
| Keys | 14 checks: fields, a fifth field, a quote, a tab, 63 and 64 bytes, the predicate, exact matching |
| Markers, one process, virtual clock | 20 string markers with text up to 43 bytes: each event within its `unc_us` of the push; a number as text gives its code; text to the sink and to TEXT records; `mark_at` 12.3 ms back lands within `unc_us`; a mark stamped 50 ms ahead is clamped to its read time and counted; int32 markers; OUT records with both clocks; nothing left allocated (stream infos, inlets, strings) |
| A remote 10 kHz, 6-channel stream, virtual clock | Another clock 987.654321 s away and 50 ppm fast; corrections every 2 s with round trips of 0.2 to 0.6 ms and an offset error uniform within half the round trip (a pessimistic model of liblsl's): 200000 samples, none dropped, no gaps; the map within 150 us after 10 s (all samples -108 to +184 us); the fit at -53.6 ppm against -50.0; 1999 edges, each at its sample |
| Lifecycle, virtual clock | No correction yet: read times, `unc_us` 65535. 5 missing samples: one STREAM_GAP of 5. A 256-sample ring given 300: 44 dropped, one DROP record. 1 s of silence: LOST (SILENT). Back: RUNNING, a GAP record. The outlet gone: LOST (DISCONNECTED) at once. Made again on a clock 5 s away: RUNNING, and the map is the new clock's at the first sample |
| Resolve | No stream: OPENING, one resolve a second, the resolve's wait as set. Two streams for one key: OPENING, "ambiguous 2 streams match" logged once; the source_id tells them apart. Wrong format, wrong channel count, an edge on a missing channel: FAILED after one resolve |
| Hysteresis, refusals | A noisy ramp through the level: one PRESS. Corrections with 8 to 24 ms round trips: all refused, the remote fit empty, `unc_us` at least 4 ms |
| A LabStreamer-like stream, one process | An outlet named Data, 6 float32 channels at 10 kHz, a `ysp-flips` marker outlet as the trigger channel, a Latencies-style string inlet: 10 markers at their deadlines with their names; 10 light edges 5.3 to 5.4 ms after their deadlines; no gaps; the trigger channel's FLUSHED call sends nothing |
| Mutants (`tests/mutate/net.toml`) | 16 of 16 caught, and the control `net-17` (BRACKET for the remote fit) survives as expected: the test's 400 us bound holds for both on its fake. The first run missed `net-08` (the remote fit kept across a reconnect): the fit's own restart rule recovered within 2.5 s, so the test now checks the map at the first sample after the reopen |
| `examples/net/*` without liblsl | Exit 2 with the paths tried (Windows) |
| `tests/loopback/net_loopback.c` without liblsl | Exit 77, a skip (Windows) |
| `tests/compile/lsl_abi.cpp` | The 28 declarations equal `lsl_c.h`'s 1.17.7 (Windows and Linux headers), allowing only pointer as `void*` and enum as `int`; a `float` put in place of a `double` parameter fails the build |
| `net_loopback --two --quick --seconds 3` (CI's run) | Passes on Windows (MSVC, liblsl 1.17.7) and WSL2 (liblsl 1.17.7 jammy); 29 to 30 s |

### A FAILED inlet's snapshot (v0.4.3)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-21. The fake
liblsl only.

| Check | Result |
|---|---|
| `tests/adapt/net_test.c` (`test_fail_snapshot()`) | 4652 checks pass (15 new), also under ASan with UBSan and under ThreadSanitizer (`setarch -R`). Manual mode; the test calls the reader's open step directly and reads `ynet_inlet_stats()` before the step's publish: on a stream of the wrong format, FAILED, the stream's name and uid, 1 resolve, "has format" in the message; an edge past the last channel, FAILED with "edge 0 reads channel 2 of 2", also through `ynet_inlet_wait_running()`; an edge on channel 1 runs |
| One CPU under an `rtprio` grant | The test's inlets on a reader thread set `desc.no_elevate`. Before, with a hard `RLIMIT_RTPRIO` of 50, `taskset -c 0` and a 30 or 60 s limit: the test hung in `test_wait_stall` (killed). The reader ran SCHED_FIFO and, with `desc.now`, steps without a sleep while OPENING or FAILED, so it held the only CPU from the main thread that opens its gates. After: 3 of 3 runs pass, about 5.5 s each. The test's 10 kHz producer thread still elevates; these runs passed with it |
| Compile checks | `tests/compile/net.c` and `net.cpp`: C99, C11, C++17, and C++17 with `YNET_NO_THREADS` or `YRT_NO_THREADS`, with `-Werror` |
| Mutants (`tests/mutate/net.toml`) | `fsn-01` (only the state published) and `edge-01` (`>` for `>=` in the edge check, which the older test of channel 3 of 1 did not catch): 2 of 2 killed. `fmg-01` re-anchored, killed; `fmg-02` killed. `--check`: 0 mismatches |

### A FAILED inlet's reason (v0.4.2)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-21 (load average
1.5 to 3). The fake liblsl only.

| Check | Result |
|---|---|
| `tests/adapt/net_test.c` (`test_fail_message()`) | 4637 checks pass (12 new), also under ASan with UBSan and under ThreadSanitizer (`setarch -R`); 6 runs in a row pass. A stream of the wrong format, the inlet thread on the real clock. The reader's first clock read after it drops the stream (the FAILED record) waits at a gate. A wait of 0 then gives TIMEOUT. A second wait looks (OPENING); its clock read after the look opens the gate, waits for FAILED, and returns the clock value of the look, so the wait ends on its TIMEOUT path: `YNET_ERR_STATE` with "has format". A third wait gives the same at once (under 500 ms of its 1 s). With the v0.4.1 header, 3 checks fail: "not running in time (state opening)" |
| Compile checks | ctest `compile_net_c`, `compile_net_cxx` and `net_key_fuzz_seeds` pass |
| Mutants (`tests/mutate/net.toml`) | `fmg-01` (the reader's old order on the format path) and `fmg-02` (the wait's message by the state of its look): 2 of 2 killed. `net-19` (a FAILED wait waits out its timeout) now ends with the reason either way; the new under-500 ms check kills it. All 45: as expected (`net-17` survives as before). The edge-channel path has the same change and no test of its message (v0.4.3 adds one) |

### The clock before the look (v0.4.1)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-21, beside other
jobs (load average 8 to 10). The fake liblsl only.

| Check | Result |
|---|---|
| `tests/adapt/net_test.c` | 4625 checks pass (9 new in `test_wait_stall`), also under ASan with UBSan and under ThreadSanitizer (`setarch -R`); 6 runs in a row pass. The wait: an inlet thread on the real clock whose resolve waits at a gate; `desc.now`'s third read in the wait opens the gate and holds the caller until the inlet reports RUNNING and the wait's 200 ms end has passed: RUNNING. Silence: a 1 kHz stream that pauses 50 ms; the first `desc.now` read after an empty pull moves the virtual clock 1.5 s: RUNNING with 1 open |
| Compile checks | ctest `compile_net_c`, `compile_net_cxx` and `net_key_fuzz_seeds` pass |
| Mutants (`tests/mutate/net.toml`) | `wst-01` (the wait's clock after the look) and `wst-02` (silence from the clock after the pull): 2 of 2 killed. `net-04` re-anchored. All 43: as expected (`net-17` survives as before) |

### Real liblsl: Windows and WSL2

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

### Windows, the fake liblsl

`test_net` (MSVC, Release), the reader thread at 10 kHz x 4 channels for
10 s, three runs under the measurement lock: 100010 to 100040 samples, 0
dropped, 0 gaps; reader 28 to 37 ns a sample with 10 samples a chunk
(the fake's 1 ms pushes); ring lag up to 12 to 20 ms. This is the
header's own cost; liblsl's is not in it.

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
  target on Windows. It has not run on GitHub's runners yet; its checks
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
- **macOS**: compiled nowhere here; CI builds it.
- **rig_spec 4.7's UDP triggers and the clock offset between two ysp
  machines**: not in v0.1.0.
- **Outlets as ysp/device.h outputs**: `ydev_out_mark()` on a box does not
  also send an LSL marker; a player that wants both calls both.
- **The same-host offset**: liblsl's -7 to -16 us error for a stream of
  this machine is kept (see the decision).
- **A latency table for the rig profile**: no tool stores an LSL role's
  `bounds` yet; `net_labstreamer_flip` prints the numbers a future
  `--store` would write.
