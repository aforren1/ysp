# ysp/eye.h

Status: v0.1.0, 2026-12-13. One header for eye trackers, with backends.
The EyeLink backend is built. The Pupil Labs Neon and Pupil Labs Core
backends are declared: their open fails with "not built". This is the
EyeLink part of step 6 of `docs/devices_spec.md` section 14.2 (rank 4 of
section 14.1). The header's manual is the reference. This page has the
how-to guides, the backend contract, the decisions, the library's
measured behavior and the results.

No tracker was attached. Every number below comes from a fake
libeyelink_core or from the real library's simulation mode.

There is no Python binding in v0.1.0.

## How-to: get libeyelink_core

`ysp/eye.h` does not link libeyelink_core. `yeye_open()` loads it:

| Platform | Names it tries, in order |
|---|---|
| Windows | `desc.lib_path`, `%YSP_EYELINK_PATH%`, `eyelink_core64.dll` (`eyelink_core.dll` in a 32-bit program) by the safe search, then the same name in `C:\Program Files (x86)\SR Research\EyeLink\libs\x64\` and `C:\Program Files\SR Research\EyeLink\libs\x64\` |
| Linux | `desc.lib_path`, `$YSP_EYELINK_PATH`, `libeyelink_core.so`, `libeyelink_core-2.0.so.0`, `libeyelink_core-1.9.so.58`, `libeyelink_core.so.0` |
| macOS | `desc.lib_path`, `$YSP_EYELINK_PATH`, `/Library/Frameworks/eyelink_core.framework/eyelink_core` |

1. Get the EyeLink Developers Kit from SR Research's support site (it
   needs a free account). On Debian and Ubuntu, SR Research's apt
   repository installs it; the library goes to
   `/usr/lib/x86_64-linux-gnu/`.
2. Use version 2.0 or later. The header uses 33 functions
   (`YEYE_EYELINK_SYMBOLS`). If one is missing, the open fails and the
   message names it.
3. Check the installation without a tracker: `eye_check --dummy`. It
   prints the library's version and path. Without the library it prints
   the names it tried and exits 2.

On the Linux desktop, `libeyelink_core.so` 2.0.0.548 loaded by its
default name. The Windows and macOS names come from SR Research's
installers' documented folders and were not checked here.

## How-to: record a session

```c
static yeye_tracker eye;
static unsigned char mem[YEYE_STREAM_BYTES(16384)];
static yeye_stream samples;
yeye_desc d = { 0 };

yeye_stream_init(&samples, mem, sizeof mem);
d.backend = YEYE_BACKEND_EYELINK;   /* address NULL: 100.1.1.1 */
d.device = 5;                       /* the role's index */
d.screen_w = 1920;                  /* gaze in display pixels */
d.screen_h = 1080;
d.stream = &samples;
d.ring = &log_ring;
if (!yeye_open(&eye, &d)) die(yeye_error(&eye));
if (yeye_wait_running(&eye, YRT_S(10)) < 0) die(yeye_error(&eye));
yeye_file_open(&eye, "S01.edf", YRT_S(5));
yeye_record_start(&eye, YRT_S(2));
/* trials: yeye_mark(&eye, "TARGET_ON", flip_ns) at each event */
yeye_record_stop(&eye, YRT_S(2));
yeye_file_close(&eye, YRT_S(5));
yeye_file_receive(&eye, "S01.edf", "data/S01.edf", YRT_S(120));
yeye_close(&eye);
```

- `yeye_mark()` is safe on the frame thread. It copies the text and
  returns. Give it the event's ysp_rt time (a flip's onset), not the
  time of the call. The reader sends the message after that time with the
  delay, so Data Viewer places it at the event.
- After a LOST, the recording is off. Watch `yeye_state()` and call
  `yeye_record_start()` again when it is RUNNING.
- `yeye_file_receive()` holds the reader during the transfer. Call it
  after the recording.

## How-to: calibrate from the frame loop

The frame loop draws the targets. Nothing blocks.

```c
uint32_t seen = 0;
yeye_cal c;
yeye_cal_start(&eye, YEYE_CAL_CALIBRATE, 0, 0);
for (;;) {                                /* one pass per frame */
    yeye_cal_poll(&eye, &c);
    if (c.state >= YEYE_CAL_DONE) break;  /* DONE, FAILED, ABORTED */
    if (c.visible) draw_target(c.x, c.y);
    if (c.visible && c.target_seq != seen && fixated(c.x, c.y)) {
        seen = c.target_seq;
        yeye_cal_accept(&eye);
    }
    if (key_escape()) yeye_cal_stop(&eye);
    flip();
}
```

`YEYE_CAL_VALIDATE` is the same loop; `c.err_mean` and `c.err_max` are
the tracker's errors in degrees. For a drift check, give the target's
position: `yeye_cal_start(&eye, YEYE_CAL_DRIFT, 960, 540)`. A drift check
that succeeds is applied. To let the operator drive the Host PC's
calibration instead, send keys with `yeye_cal_key()`.

## How-to: use gaze in a gaze-contingent display

```c
yeye_sample s;
if (yeye_newest(&eye, &s) && (s.flags & YEYE_LEFT))
    place_window(s.x[0], s.y[0]);
```

`yeye_newest()` costs 6 to 8 ns and never blocks the reader. `s.t` is the
sample's time on the ysp_rt clock; the frame's onset minus `s.t` is the
gaze's age at the flip.

For a tracker whose gaze is not in display pixels (a scene camera), set
`desc.map` to a function that maps a point in place, for example a
homography to the display surface. It runs on the reader thread for each
valid point and each calibration target.

## The backend contract

A backend is a table of functions, `yeye__backend`, and a block of
`YEYE_BACKEND_BYTES` (262144) bytes in the instance, `e->bmem`, for its
state. A new backend adds no field to a public struct. Its internal names
start with `yeye__<tag>_` (EyeLink: `yeye__el_`; Pupil Labs: `yeye__pl_`).
To add one, replace the stub table (`yeye__pupil_neon`,
`yeye__pupil_core`) and check the state's size at compile time, as
`yeye__el_fits` does.

All times are int64 ns. A device time (`dev_ns`) is the device's own
clock in ns, unwrapped and never decreasing for samples: EyeLink's ms
times 10^6 (plus 0.5 ms for the second sample of a 2 kHz pair), Neon's
Unix ns as they are, Core's float seconds as `llround(s * 1e9)`. Both
clock fits use 1 ns per tick.

| Entry | Required | Thread | Contract |
|---|---|---|---|
| `name` | yes | | The backend's name for the log. |
| `quantum_ns` | yes | | The resolution of the device time a BRACKET reply carries (EyeLink: 1 ms; 0 when finer than 1 us). `unc_us` adds it while the map has fewer than 8 points. |
| `load(e)` | yes | the caller of `yeye_open()` | Find and load the vendor library, or take the caller's table. On failure, write `e->err` and return `YEYE_ERR_NOLIB`, `_SYMBOL`, `_STATE` or `_NOT_BUILT`. No allocation. |
| `unload(e)` | yes (EyeLink) | the caller of `yeye_close()` | Release what `load` took. Safe after a failed `load`. |
| `connect(e, info)` | yes | the reader (or `yeye_poll()`'s caller) | Connect and identify: fill `kind`, `eyes`, `rate_hz` (0 when not yet known), `units`, `pupil_unit`, `calibration`, `dummy`, `model`, `lib`. Return `YEYE_OK`, a negative `YEYE_ERR_*` to try again after `retry_ns`, or `YEYE__FATAL` with `e->err` set for FAILED. It may block (EyeLink: up to 2.8 s with no tracker). The core drops the thread to SCHED_OTHER before it and elevates after it. |
| `disconnect(e, recording)` | yes | the reader, or `yeye_close()`'s caller after the reader ended | Stop a recording when `recording` is nonzero, close a file the session opened (`e->file_open`), close the link. Safe when not connected. |
| `alive(e)` | yes | the reader | 1 while the link is up. Polled every 50 ms. 0 makes the state LOST (`YEYE_WHY_DISCONNECTED`). |
| `probe(e, bracket, ...)` | yes | the reader | One clock probe, every `probe_ns` plus 0 to 10 ms while RUNNING, never in `desc.dummy`. With `bracket` nonzero: ask the device for its time and spin at most 5 ms for the reply; return `YEYE__PROBE_BRACKET` with the device time and the ysp_rt times before the request and after the reply, or `YEYE__PROBE_TIMEOUT` (the core then asks again only after 1 s). Then, when the vendor library has its own estimate of the device clock: `YEYE__PROBE_SDK` with that estimate and the midpoint and width of the two ysp_rt reads around it. |
| `read(e, items, cap)` | yes | the reader | Return at once with at most `cap` items, 0 when none: SAMPLE (raw `x`, `y`, `pupil`, `q`, `ppd` in the backend's units, NaN when invalid; `s.flags` the valid eyes; `tracked` the eyes the tracker sends, for PROXIMITY), EVENT (`control`, `type`, `eye`, `x`, `y`, `value`, and `dev_ns` the event's own time, not its arrival), GAP (the tracker's own gap mark, `dev_ns` its time). The core maps, clamps, numbers and pushes them. |
| `record(e, on)`, `record_poll(e)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start or stop the recording and return at once; `record_poll` returns 1 in the record mode, 0 out of it. |
| `message(e, text, late_ns, flags, sent_ms)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a message about an event `late_ns` ago; put the delay sent (ms) in `sent_ms` and `YEYE_MARK_PREFIX` or `YEYE_MARK_EXECTIME` in `flags`. |
| `command(e, text)`, `command_poll(e, reply, cap)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a raw command; poll for its answer: `YEYE__PENDING` (1), `YEYE_OK` or `YEYE_ERR_TRACKER`, with the tracker's text in `reply`. |
| `file(e, op, a, b, bytes)` | no (NULL: `YEYE_ERR_NA`) | the reader | `YEYE_FILE_OPEN` (name `a`), `_CLOSE`, `_RECEIVE` (source `a`, "" for the last file, to the local path `b`; the size in `bytes`). |
| `cal(e, op, arg, x, y)`, `cal_poll(e, c)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start (`arg` the `YEYE_CAL_*` procedure, `x`, `y` the drift target), accept, stop, or send a key (`arg`). `cal_poll` updates `c`: the state, the target in raw units (the core's map is applied by the backend through `yeye__map_point`), `target_seq`, the result, the message and the errors. |

What the core does, so that no backend repeats it: the lifecycle and its
records, the two fits and their records, the time map with the clamp and
`unc_us`, the stream ring and the newest slot, PROXIMITY and gaze events,
the sink, the mark queue and its records, the request slot, the
publication of the stats under a lock, and the reader thread.

## Decisions

| Question | Decision | Why |
|---|---|---|
| One header or one per vendor | One header, `ysp/eye.h`, prefix `yeye_`, with a backend table; EyeLink first; Pupil Labs Neon and Core declared | The user's decision of 2026-12-13 (devices_spec section 5). The caller's code (samples, events, marks, calibration) is the same for every tracker. A second worker builds the Pupil backends under `yeye__pl_` on branch `eye-pupil` |
| Instance type | `yeye_tracker`, beside `ysp/device.h`'s and `ysp/net.h`'s instances, with their lifecycle numbers, record layouts for kinds 1, 2, 3 and 5, roles (`desc.device`) and sink | A tracker is not a byte transport; what the device model needs is kept, as `ysp/net.h` did |
| Records | Source `YRT_SRC_EYE` (13), new in `ysp/rt.h` v0.10.3 | One number per header; 12 is `YRT_SRC_DEVICE` |
| Vendor library | Loaded at run time, 33 functions declared from the kit's headers, a table the caller can fill; `tests/compile/eyelink_abi.cpp` checks the declarations, the two structs the backend reads and 18 constants against the kit's headers | devices_spec principle 4; no SDK header in `include/ysp` |
| Threads | One reader per instance; every library call on it; the frame thread queues | The kit documents no thread safety. Its open starts its own thread (strace) |
| Scheduling | The reader starts SCHED_OTHER (explicit attributes), drops to SCHED_OTHER before each connect, and elevates after | libeyelink_core's open asks for SCHED_RR 99 on the calling thread and sets it to SCHED_OTHER afterward (measured below). A SCHED_DEADLINE thread cannot create the library's thread. The CLAUDE.md rule: start threads before elevating |
| Clock | Two fits, both logged: BRACKET (`eyelink_request_time()` and `eyelink_read_time()`, spun) stamps by default; SDK (`eyelink_tracker_double_usec()`, UNBIASED) beside it; a CLOCKS record each second with their difference | devices_spec 10.1 names both. BRACKET's error is one-sided and bounded by what the log shows (the bracket); the SDK's estimate carries the library's own offset, which no one here has measured. The CLOCKS record lets a loopback run choose |
| Probe period | 20 ms plus a random 0 to 10 ms | Measured on the fake, two runs (Results): 100 ms left the map late by 95 to 124 us at p99, 20 ms by 41 to 44 us. The reply is whole ms, so more pairs cover its phase sooner. 10 ms was not clearly better (p99 +8 to +26 us, but early by up to 53 us in one run) and doubles the probes' spin |
| Unanswered time requests | The next request after 1 s; no probes in the simulation | Each spins 5 ms: at 40 a second the simulation took 16 % of a core in the first build |
| Reader sleep | `yrt_sleep_until(now + poll_ns, 0)`, no spin | `yrt_sleep_ns()` spins its last 200 us: at a 500 us poll that was 40 % of a core (measured) |
| Device time | ns for every backend (`dev_ns`); EyeLink's 32-bit ms unwrapped in the backend; `yin_event.ticks` the low 32 bits of us | One fit and one map for all backends. The wrap is tested (a Host PC up 49.7 days) |
| `unc_us` | BRACKET: the widest bracket plus the spread, plus 1 ms while the map has fewer than 8 points; SDK: the spread | A map from a few 1 ms replies was 1.02 to 1.07 ms late while it claimed 0.39 ms (the first build's test) |
| Marks | A queue of 32 under a short lock; held until their time; sent in order; the delay as a leading `<ms> ` (Data Viewer's convention) by default, or as `eyelink_send_message_ex()`'s exectime; a MARK record with the tracker's time of the event | EyeLink stamps a message at its arrival. Which sign exectime takes is not documented beyond one example in the kit's header, so the text form is the default: Data Viewer reads it, and the MARK record keeps the exact time either way |
| Requests | One slot: commands, recording, files, calibration start and stop. Timeout 0 queues and returns; `YEYE_ERR_BUSY` while one runs | The frame thread must not wait on the library; one slot is enough for a session's sequence |
| Calibration | The library's low-level calls (`eyelink_start_setup`, `eyelink_target_check`, `eyelink_accept_trigger`, `eyelink_cal_result`, `eyelink_driftcorr_start`), not `do_tracker_setup()` | `do_tracker_setup()` blocks in its own loop and draws through a graphics hook. The caller draws (devices_spec section 13) |
| Coordinates | `desc.screen_w` and `screen_h` set `screen_pixel_coords` and write `DISPLAY_COORDS` at each connect; `desc.map` for any other mapping | The gaze then is in display pixels, and the EDF says so for Data Viewer |
| Pupil | `YEYE_PUPIL_ARBITRARY` for EyeLink | EyeLink's area or diameter is in camera units that depend on the setup |
| Newest sample | A sequence lock: 8 relaxed atomic 64-bit words, the count made odd before and even after, a reader that copies between two equal even counts | No lock in either direction. Every shared word is an atomic access, so it is not a C11 data race (`ysp/net.h` rejected a byte-copy sequence lock for that reason) |
| Stream ring | Single producer, single consumer, 64-byte samples; full refuses the new sample, counts it, and writes one DROP record a second at most | As `ysp/net.h` |
| Loss | LOST ends a recording (RECORD record, reason LOST), closes the link, restarts both fits at the next connect, writes a GAP record | A restarted Host PC has a new clock; the test moves the clock 5 s back across a reconnect |
| One instance | One EyeLink instance per process (an atomic claim) | The library keeps one global connection |
| Default sink | `yscr_push_input()` when `ysp/screen.h` came first | As `ysp/device.h` |

## The library's behavior

Measured on the Linux desktop (Intel Core i5-14500, Debian 12, kernel
6.11 Liquorix, gcc 12) with libeyelink_core 2.0.0.548 from SR Research's
apt repository, by small programs and by strace.

| What | Measured |
|---|---|
| Scheduling | `open_eyelink_connection()` in any mode calls `sched_setscheduler(0, SCHED_RR, 99)`. Under an `rtprio` 50 grant it got EPERM and printed "displayAPI: failed to set process priority to realtime". It then binds UDP port 4000, starts a thread, and sets the calling thread to SCHED_OTHER |
| Output | The library prints to stdout ("displayAPI: ...", "Connection timed out") |
| Simulation (`open_eyelink_connection(1)`) | Opens in 0.1 to 1.2 ms. `eyelink_is_connected()` is -1, the tracker version 0 with an empty string, `eyelink_request_time()` gets no reply, `eyelink_tracker_double_usec()` is -1, `eyelink_data_start()` gives record mode with no samples, `eyelink_eye_available()` 2, `eyelink_cal_result()` 1000, the file calls return 0, `receive_data_file()` returns 0 |
| No tracker at 100.1.1.1 | The connect blocks 2.1 s (`open_eyelink_connection(0)`) to 2.8 s (`eyelink_open()`). `yeye_close()` after 1 s of OPENING waited 1.87 s for it |
| Symbols | All 33 resolve in 2.0.0.548; every `.so` name on the machine links to it |

## What a loopback must measure

`yeye_source()` says tier UNKNOWN. The fake shows that the code maps a
device time as designed; it cannot show what the tracker's time of a
sample means. A run with a real tracker must measure:

1. **Sample time against light.** An artificial eye or an LED in the
   camera's view, switched by a photodiode-checked display change or by a
   TTL whose time is on the ysp_rt clock (`ysp/device.h`). The sample
   where the pupil appears, minus the switch, on the ysp_rt clock, through
   `s.t`. That is the end-to-end offset of `s.t`, which neither fit can
   see (the tracker's camera exposure and its filter delay are before its
   clock stamp).
2. **BRACKET against SDK.** The CLOCKS records of a session of 30 minutes
   or more: the difference, its drift, and the bracket widths on the
   rig's network. If the SDK map is closer to step 1's truth, make it the
   default.
3. **Messages.** A mark with a known delay, sent as text and as
   exectime, read back from the EDF: which field Data Viewer uses, and
   the sign of exectime.
4. **Link latency.** `latency_ns` (arrival minus `t`) at 500, 1000 and
   2000 Hz, and the PROXIMITY events' delay after a blink.

Until then the stamps carry the fits' evidence (`unc_us`), not an
error bound.

## Results

On 2026-12-13, the Linux desktop (Intel Core i5-14500, 20 threads,
Debian 12, kernel 6.11 Liquorix, gcc 12.2, Release -O3 for the CMake
targets, -O2 for the mutants). Timings ran with nothing else measuring.

### Tests

| Check | Result |
|---|---|
| `tests/adapt/eye_test.c` (ctest `test_eye`) | All checks pass on the fake as a shared library loaded by the header's loader, and on the fake compiled in through `desc.eyelink_fns` (as the mutants build it). About 18 s. 20 runs in a row passed after the last fix (two earlier flakes were the test's: a mark sent 0.5 ms late carries a `1 ` prefix) |
| The fake | `tests/adapt/eye_fake_eyelink.h`: a tracker clock with an offset and a drift (+50 and -20 ppm in the test), 500, 1000 and 2000 Hz with the half-ms flag, gaze that encodes its own time (a torn copy shows), fixations and saccades reported 5 to 30 ms after their own times, track loss of one eye, time replies 150 to 450 us after the request with the tracker's read inside, an SDK estimate with a bias and a jitter, link loss and return, a silent link, a wrong link version, the simulation, a 32-bit ms wrap, commands with answers, messages logged, EDF receive into a file, a 5-point calibration, a validation, a drift check, and a check that no two calls overlap |
| Samples | 1 kHz for 6 s with two `yeye_newest()` readers: no gap, no drop, no torn sample in the stream, `t` never decreasing, the BRACKET map stamps every sample of the last 10 s. 500 Hz and 2 kHz steps exact |
| Map error | See "Measurements". Checked: p1 above -100 us, p99 below 600 us |
| Newest slot | 2 readers, about 150 to 400 million reads each in 6 s: 0 torn, 0 out of order |
| Events | Fixation and saccade starts and ends at their own times (not their arrival), each within its `unc_us` of the truth; PROXIMITY off and on for every lost sample of the right eye; gaze events only when asked |
| Clamp | An SDK estimate 3 ms behind, stamping: more than half the samples clamped, none after its arrival |
| Wrap | The tracker's ms wraps 0.6 s into a 500 Hz recording: no gap in `dev_ns`, every sample within 1 ms of the truth |
| Lifecycle | Link down: LOST (DISCONNECTED) within 50 ms, recording OFF (reason LOST), requests refused; retries fail while down; back: RUNNING, a GAP record, the samples on the new clock (5 s back) from the first one. Silent while recording: LOST (SILENT). Wrong link version: FAILED, no retry. No tracker: OPENING, then RUNNING when it comes. Simulation: RUNNING, no probes, never SILENT. No time replies: one request a second, the SDK map stamps |
| Marks and commands | A mark now, 10 ms back (prefix `10 ` to `12 `), 300 ms ahead (sent after its time, within 20 ms); MARK records with the tracker's time; a refused command gives `YEYE_ERR_TRACKER` and the tracker's text; close sends the due marks and drops the later ones |
| Files | Bad names refused; receive refused while the file is open; 4096 bytes received after close; close during a recording stops it, closes the file and the link |
| Calibration | 5 targets, accepted; validation 0.35 and 0.81 degrees parsed; a drift check through `desc.map` (target 481, 271), applied; a stop at the second target: ABORTED; CAL records |
| Loader | A missing path: NOLIB with the paths tried; `libm.so.6`: SYMBOL, "has no open_eyelink_connection", the kit version named; a table with a hole names the function; a second instance refused, then allowed after close |
| `tests/adapt/eye_sdk_test.c` (ctest `test_eye_sdk`, registered when CMake finds libeyelink_core) | Passes against libeyelink_core 2.0.0.548 in its simulation: every symbol resolved, RUNNING in 1.2 ms, record mode, a mark, a file, close. `--no-tracker` gives the connect time-out above |
| Compile checks | `tests/compile/eye.c` as C99, C11 and C++17 with warnings as errors (ctest `compile_eye_c99`, `_c`, `_cxx`); `tests/compile/eyelink_abi.cpp` against the kit's headers (ctest `compile_eyelink_abi`, registered when CMake finds `core_expt.h`) |
| `eye_check` | Without the library: exit 2 with the paths tried; `--dummy --seconds 2`: runs, no samples, exit 0 (1 with `--edf`, because the simulation receives nothing) |

### Measurements

The fake as a shared library, gaze events on (2 pushes a sample), into a
sink that counts:

| What | Result |
|---|---|
| Reader CPU at 2 kHz, poll 500 us, 10 s | 2.2 to 2.3 % of one core (process CPU, the main thread asleep); the reader's steps 1.5 %, most of it the probes' spin (40 requests a second, replies 150 to 450 us) |
| Reader CPU at 2 kHz, poll 1 ms | 1.7 to 1.8 %; steps 1.3 to 1.4 % |
| Latency (arrival minus `t`) | at most 0.9 ms (poll 500 us) and 1.4 ms (poll 1 ms) |
| The first build, `yrt_sleep_ns()` as the sleep | 39.7 % (500 us) and 20.1 % (1 ms) |
| `yeye_newest()` | 6.1 to 7.6 ns a call, with or without the reader writing at 2 kHz |
| A sample with gaze events (the header's part) | 7.8 to 16 ns, 3.9 to 8 ns a push |
| Map error, 1 kHz, +50 ppm, the last 10 to 20 s of 30 s, two runs | probes every 100 ms: mean +40 and +73 us, p99 +124 and +95 us; 20 ms: mean +33 and +5, p1 +5 and -25, p99 +44 and +41; 10 ms: mean -18 and +22, p1 -52 and +5, p99 +8 and +26 |
| Map error, the first 6 s (20 ms probes), four runs | mean +76 to +126 us, p1 -45 to +6 us, p99 +277 to +310 us, max +476 us |
| BRACKET minus SDK, 2 kHz, the SDK estimate biased +300 us | +358 to +475 us (BRACKET's own lateness on top) |

### Mutants

`tests/mutate/eye.toml`, 34 mutants, `-j 2`, 353 s, the core dumps off
(an `LD_PRELOAD` shim calling `prctl(PR_SET_DUMPABLE, 0)`): 33 killed.
`eye-31` (the last calibration's result published over a queued start)
survives as expected: the window is the few microseconds between the
reader's look at the request slot and its publish in the same step, and
no test places a start there on demand. The three newest-slot mutants
(`eye-02` to `eye-04`) are killed by torn copies the two readers find,
which also shows that the readers can see a tear.

### Sanitizers

`test_eye` built with `-fsanitize=address,undefined` (gcc 12, -O1, the
fake as a shared library, run under `setarch -R`): all checks pass, no
report. Not run under ThreadSanitizer.

## Not done

- **A tracker.** None was attached. Every behavior of the link, the
  clock, messages and calibration on a real Host PC is untested; see
  "What a loopback must measure".
- **Pupil Labs Neon and Core.** Declared; the other worker's branch
  `eye-pupil` builds them under `yeye__pl_`.
- **Windows and macOS.** Compiled nowhere here. CI builds and runs the
  fake test on Windows (MSVC) and macOS; the default DLL folders are from
  SR Research's documentation.
- **A Python binding.** None in v0.1.0.
- **`ysp/rigfile.h`.** No family `eyelink` yet: a role cannot name a
  tracker in the rig profile.
- **The SDK's thread under an `rtprio` 99 grant.** Here the library's
  SCHED_RR 99 request failed. With a grant of 99 its thread would run
  SCHED_RR 99; on the rig's PDS kernel without RT throttling a busy
  SCHED_FIFO thread froze the machine once (CLAUDE.md).
- **Close during a connect** waits for the library's time-out (up to
  2.8 s).
