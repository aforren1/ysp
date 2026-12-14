# ysp/eye.h

Status: v0.1.0, 2026-12-13. One header for eye trackers, with three
backends: SR Research EyeLink, Pupil Labs Neon and Pupil Labs Core. This
is step 6 of `docs/devices_spec.md` section 14.2 (rank 4 of section
14.1). The header's manual is the reference. This page has the how-to
guides, the backend contract, the decisions, the Pupil Labs protocols,
the library's measured behavior and the results.

No tracker was attached. Every EyeLink number below comes from a fake
libeyelink_core or from the real library's simulation mode. Every Pupil
number comes from the mocks in `tests/eye`, which the vendors' own
clients check.

The bindings are `ysp-eye` (Python, `import ysp.eye`) and the MEX
function `ysp_eye` (MATLAB and Octave), of 2026-12-13 ("Bindings",
below).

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

## How-to: connect a Pupil Labs tracker

```c
yeye_desc d = { 0 };
d.backend = YEYE_BACKEND_PUPIL_NEON;
d.address = "192.168.1.23";   /* the phone's IP, as the Companion app shows it */
d.device = 5;
d.stream = &samples;
d.ring = &log_ring;
if (!yeye_open(&eye, &d)) die(yeye_error(&eye));
if (yeye_wait_running(&eye, YRT_S(10)) < 0) die(yeye_error(&eye));
yeye_record_start(&eye, YRT_S(2));   /* the recording is on the phone */
```

- For Pupil Core, set `d.backend = YEYE_BACKEND_PUPIL_CORE`. The address
  is Pupil Capture's host (NULL: 127.0.0.1) and `d.port` is Pupil
  Remote's port (0: 50020).
- The gaze is in scene-camera coordinates, not display pixels: Neon in
  pixels of a 1600 x 1200 camera (`yeye_info.scene_w`, `scene_h`), Core
  normalized 0 to 1 with the origin at the bottom left. To get display
  pixels, set `desc.map` to a homography from the scene camera to the
  display (screen markers, for example). ysp has no such map.
- Neon has no screen calibration. Core's `yeye_cal_start()` starts
  Capture's own calibration, which draws its own targets.
- If the phone's network blocks UDP, set `d.neon_tcp = true`. It is not
  known if the Companion app accepts this (see "What a device run must
  verify").
- After a LOST the state goes back to RUNNING when the device answers
  again. Start the recording again then, as for EyeLink.

## How-to: calibrate from the frame loop

The frame loop draws the targets. Nothing blocks. The procedure ends in
`YEYE_CAL_RESULT`: the tracker has a result, but it is not yet in use.
Keep it with `yeye_cal_accept()` or discard it with `yeye_cal_stop()`.

```c
uint32_t seen = 0;
yeye_cal c;
yeye_cal_start(&eye, YEYE_CAL_CALIBRATE, 0, 0);
for (;;) {                                /* one pass per frame */
    yeye_cal_poll(&eye, &c);
    if (c.state == YEYE_CAL_RESULT) {     /* the procedure ended */
        if (c.result == 0) yeye_cal_accept(&eye);   /* keep: DONE */
        else yeye_cal_stop(&eye);                   /* discard: ABORTED */
    }
    if (c.state == YEYE_CAL_DONE || c.state == YEYE_CAL_FAILED ||
        c.state == YEYE_CAL_ABORTED) break;
    if (c.visible) draw_target(c.x, c.y);
    if (c.visible && c.target_seq != seen && fixated(c.x, c.y)) {
        seen = c.target_seq;
        yeye_cal_accept(&eye);            /* the fixation on this target */
    }
    if (key_escape()) yeye_cal_stop(&eye);
    flip();
}
```

`YEYE_CAL_VALIDATE` is the same loop. At RESULT, `c.err_mean` and
`c.err_max` are the tracker's errors in degrees; keep the validation only
when they are small enough for the experiment. `c.result` 1 means a poor
calibration or a large validation error. For a drift check, give the
target's position in the tracker's coordinates (display pixels when
`desc.screen_w` is set; `desc.map` is not applied to it):
`yeye_cal_start(&eye, YEYE_CAL_DRIFT, 960, 540)`. A drift check's offset
is applied only when you keep it. To let the operator drive the Host PC's
calibration instead, send keys with `yeye_cal_key()`; Enter sent that way
reaches the tracker, but the state stays RESULT.

Pupil Core has no RESULT: Capture applies a calibration that succeeded,
so the state goes to DONE at once.

## How-to: use gaze in a gaze-contingent display

```c
yeye_sample s;
if (yeye_newest(&eye, &s) && (s.flags & YEYE_LEFT))
    place_window(s.x[0], s.y[0]);
```

`yeye_newest()` costs 6 to 8 ns and never blocks the reader. It returns
false when the reader thread holds the slot for more than 50 us (it was
preempted inside its write): keep the last sample for that frame. `s.t` is the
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
start with `yeye__<tag>_` (EyeLink: `yeye__el_`; Pupil Labs: `yeye__pl_`
for the protocols, `yeye__plb_` for the backend functions). To add one,
add a table beside `yeye__eyelink`, `yeye__pupil_neon` and
`yeye__pupil_core`, and check the state's size at compile time, as
`yeye__el_fits` and `yeye__pl_fits` do.

All times are int64 ns. A device time (`dev_ns`) is the device's own
clock in ns, unwrapped and never decreasing for samples: EyeLink's ms
times 10^6 (plus 0.5 ms for the second sample of a 2 kHz pair), Neon's
Unix ns as they are, Core's float seconds rounded half away from zero
(negative too). Both clock fits use 1 ns per tick; the core adds 2^62 to
a device time before it goes to a fit (`yeye__ticks()`), so a negative
time is not a wrapped uint64.

| Entry | Required | Thread | Contract |
|---|---|---|---|
| `name` | yes | | The backend's name for the log. |
| `quantum_ns` | yes | | The resolution of the device time a BRACKET reply carries (EyeLink and Neon: 1 ms; 0 when finer than 1 us). `unc_us` adds it while the map has fewer than 8 points. |
| `width_ns` | yes | | The default BRACKET width limit, for `desc.max_width_ns` 0 (EyeLink 2 ms, Neon 20 ms, Core 5 ms). |
| `load(e)` | yes | the caller of `yeye_open()` | Find and load the vendor library, or take the caller's table. On failure, write `e->err` and return `YEYE_ERR_NOLIB`, `_SYMBOL` or `_STATE`. No allocation. |
| `unload(e)` | yes (EyeLink) | the caller of `yeye_close()` | Release what `load` took. Safe after a failed `load`. EyeLink keeps the vendor library loaded ("Decisions"). |
| `connect(e, info)` | yes | the connect helper, a short-lived SCHED_OTHER thread (Linux: under the no-real-time filter); no other entry runs meanwhile | Connect and identify: fill `kind`, `eyes`, `rate_hz` (0 when not yet known), `units`, `pupil_unit`, `calibration`, `dummy`, `model`, `lib`. Return `YEYE_OK`, a negative `YEYE_ERR_*` to try again (after `retry_ns` from the try's end, doubling to 8 times), or `YEYE__FATAL` with `e->err` set for FAILED. A failed connect leaves nothing open (EyeLink: `close_eyelink_connection()` after every failed open). It may block (EyeLink: up to 2.8 s with no tracker); the reader and `yeye_poll()` do not wait for it. It may write records. |
| `disconnect(e, recording)` | yes | the reader, or `yeye_close()`'s caller after the reader ended | Stop a recording when `recording` is nonzero, close a file the session opened (`e->file_open`), close the link. Safe when not connected. |
| `alive(e)` | yes | the reader | 1 while the link is up. Polled every 50 ms. 0 makes the state LOST (`YEYE_WHY_DISCONNECTED`). |
| `probe(e, bracket, ...)` | yes | the reader | One clock probe, every `probe_ns` plus 0 to 10 ms while RUNNING, never in `desc.dummy`. With `bracket` nonzero: ask the device for its time and wait at most a bounded time for the reply (EyeLink: spin 5 ms; Core: `max_width_ns`); return `YEYE__PROBE_BRACKET` with the device time and the ysp_rt times before the request and after the reply, or `YEYE__PROBE_TIMEOUT` (the core then asks again only after 1 s). A backend may answer the previous request's pair and send the next request (Neon), so it never waits. Then, when the vendor library has its own estimate of the device clock: `YEYE__PROBE_SDK` with that estimate, the ysp_rt time after the read, and the read's width. The core fits these pairs LATE, so the estimate must never be ahead of the device (EyeLink's is behind by the link's delay). |
| `read(e, items, cap)` | yes | the reader | Return at once with at most `cap` items, 0 when none: SAMPLE (raw `x`, `y`, `pupil`, `q`, `ppd` in the backend's units, NaN when invalid; `s.flags` the valid eyes; `tracked` the eyes the tracker sends, for PROXIMITY), EVENT (`control`, `type`, `eye`, `x`, `y`, `value`, `evflags` for `yin_event.mods`, and `dev_ns` the event's own time, not its arrival), GAP (the tracker's own gap mark, `dev_ns` its time). The core maps, clamps, numbers and pushes them. |
| `record(e, on)`, `record_poll(e)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start or stop the recording and return at once; `record_poll` returns 1 in the record mode, 0 out of it. |
| `message(e, text, t_ns, late_ns, dev, flags, sent_ms)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a message about an event at the ysp_rt time `t_ns`, `late_ns` ago. `*dev` holds the core's device time for `t_ns`. A backend that sends a delay puts it (ms) in `sent_ms` and `YEYE_MARK_PREFIX` or `YEYE_MARK_EXECTIME` in `flags`; one that sends the device time itself puts that time in `*dev` and `YEYE_MARK_DEVTIME` in `flags`, so the MARK record holds what the device has. |
| `command(e, text)`, `command_poll(e, reply, cap)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a raw command; poll for its answer: `YEYE__PENDING` (1), `YEYE_OK` or `YEYE_ERR_TRACKER`, with the tracker's text in `reply`. |
| `file(e, op, a, b, bytes)` | no (NULL: `YEYE_ERR_NA`) | the reader | `YEYE_FILE_OPEN` (name `a`), `_CLOSE`, `_RECEIVE` (source `a`, "" for the last file, to the local path `b`; the size in `bytes`). |
| `cal(e, op, arg, x, y)`, `cal_poll(e, c)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start (`arg` the `YEYE_CAL_*` procedure, `x`, `y` the drift target), accept (a target's fixation, or at RESULT the result kept), stop (at RESULT: the result discarded), or send a key (`arg`). `cal_poll` updates `c`: the state, the target in raw units (the core's map is applied by the backend through `yeye__map_point`), `target_seq`, the result, the message and the errors. A backend whose tracker waits for the caller's decision sets RESULT; the core turns it into DONE when the accept returns `YEYE_OK`. One that applies a result by itself sets DONE (Core). |

What the core does, so that no backend repeats it: the lifecycle and its
records, the two fits and their records, the time map with the clamp and
`unc_us`, the stream ring and the newest slot, PROXIMITY and gaze events,
the sink, the mark queue and its records, the request slot, the
publication of the stats under a lock, the reader thread and the connect
helper with its scheduling guard.

## Decisions

| Question | Decision | Why |
|---|---|---|
| One header or one per vendor | One header, `ysp/eye.h`, prefix `yeye_`, with a backend table: EyeLink, Pupil Labs Neon, Pupil Labs Core | The user's decision of 2026-12-13 (devices_spec section 5). The caller's code (samples, events, marks, calibration) is the same for every tracker |
| Instance type | `yeye_tracker`, beside `ysp/device.h`'s and `ysp/net.h`'s instances, with their lifecycle numbers, record layouts for kinds 1, 2, 3 and 5, roles (`desc.device`) and sink | A tracker is not a byte transport; what the device model needs is kept, as `ysp/net.h` did |
| Records | Source `YRT_SRC_EYE` (13), new in `ysp/rt.h` v0.10.3 | One number per header; 12 is `YRT_SRC_DEVICE` |
| Vendor library | Loaded at run time, 33 functions declared from the kit's headers, a table the caller can fill; `tests/compile/eyelink_abi.cpp` checks the declarations, the two structs the backend reads and 18 constants against the kit's headers | devices_spec principle 4; no SDK header in `include/ysp` |
| Threads | One reader per instance; library calls one at a time; each connect on a short-lived helper thread while the reader calls nothing else in the library; the frame thread queues | The kit documents no thread safety, so the calls are serialized (the helper's end is joined before the reader goes on). Its open starts its own thread (strace) |
| Scheduling | The connect helper is made with explicit SCHED_OTHER attributes, in manual mode too; the reader (explicit SCHED_OTHER at its start) elevates at once | libeyelink_core's open asks for SCHED_RR 99 on its calling thread, starts a thread that inherits that thread's policy, and sets the calling thread to SCHED_OTHER (measured below). The first build dropped the reader to SCHED_OTHER around the connect, but not in manual mode, where the open ran on the caller: a SCHED_BATCH caller ended SCHED_OTHER and the library's thread SCHED_BATCH (the review's measurement), so an elevated frame thread would lose SCHED_FIFO at each connect and hand it to the library. Rejected: saving and restoring the caller's policy around the open (the library's thread still inherits the caller's, and `yeye_poll()` would still block 2 to 3 s) |
| Real-time guard (Linux) | The helper takes a seccomp filter that makes `sched_setscheduler()` to SCHED_FIFO or SCHED_RR, and any `sched_setattr()`, fail with EPERM; the library's thread inherits it. Without seccomp (`stats.rt_filter` false), a thread the connect started on SCHED_RR or SCHED_FIFO goes back to SCHED_OTHER when the open returns (`stats.demoted`) | Under an `rtprio` 99 grant or as root, the open's SCHED_RR 99 would succeed and the library's thread would inherit it; a busy inherited real-time thread froze the PDS-kernel rig (CLAUDE.md). The filter is per thread, so the frame and audio threads keep their grant, and it holds for root. Rejected: RLIMIT_RTPRIO 0 around the open (the first build): the limit is the process's, and each try without a tracker held it at 0 for 2.2 to 3.0 s, with the next try 70 to 80 us after the restore (the review's measurement), so no thread could elevate for most of an OPENING; root ignores it. Rejected: SCHED_RESET_ON_FORK on the helper, which an unprivileged thread cannot clear: the Liquorix PDS kernel ignores the flag (`sched_getscheduler()` does not report it, and a reset-on-fork thread got SCHED_RR 1) |
| Windows priority | A process priority class the connect changed is put back (a TEXT record "sched") | The library's realtime mode on Windows is a priority class, the whole process's (`begin_realtime_mode()`: "Run as Administrator"; the Linux build prints "failed to set process priority to realtime"). Whether its open changes the class was not measured: no Windows run |
| Retries | The next try `retry_ns` after the last one ended, doubling at each failure to 8 times `retry_ns` (1, 2, 4, 8 s by default) | The first build timed `retry_ns` from a try's start; a try without a tracker takes 2.1 to 3.0 s, so the next one followed at once |
| Vendor library | Loaded at the first open, never unloaded | A failed open left the library's thread running, and the unload under it ended the process (SIGSEGV, 2 of 2 in the review; `test_eye_sdk_noconnect` reproduces it with the old code). Every failed open is closed now, and `close_eyelink_connection()` was measured to wait for its thread (1.3 and 122 ms), but an unload gains a session nothing, and any thread or handler a library version leaves would end the process. `ysp/net.h` unloads liblsl at `ynet_lsl_close()`, which the caller calls after every instance closed |
| Clock | Two fits, both logged: BRACKET (`eyelink_request_time()` and `eyelink_read_time()`, spun) stamps by default; SDK (`eyelink_tracker_double_usec()`, LATE) beside it; a CLOCKS record each second with their difference | devices_spec 10.1 names both. BRACKET's error is one-sided and bounded by what the log shows (the bracket); the SDK's estimate carries the library's own offset, which no one here has measured. The CLOCKS record lets a loopback run choose |
| SDK fit mode | LATE (the lower envelope), the pair's host time after the read | eyelink.h: the estimate "is perturbed by link delays, but will never decrease, but may jump forwards sometimes or 'freeze' for a few milliseconds". It is behind the tracker, never ahead, so the pairs are late ones. The first build cited the offset function's "may jiggle by 50 usec or more" and fitted UNBIASED, which puts the map late by the mean lag: on the fake with a lag of 0 to 1 ms, LATE was +30 us from the truth on average (mutant `eye-49`, UNBIASED, is killed by that check) |
| Probe period | 20 ms plus a random 0 to 10 ms | Measured on the fake, two runs (Results): 100 ms left the map late by 95 to 124 us at p99, 20 ms by 41 to 44 us. The reply is whole ms, so more pairs cover its phase sooner. 10 ms was not clearly better (p99 +8 to +26 us, but early by up to 53 us in one run) and doubles the probes' spin |
| Unanswered time requests | The next request after 1 s; no probes in the simulation | Each spins 5 ms: at 40 a second the simulation took 16 % of a core in the first build |
| Reader sleep | `yrt_sleep_until(now + poll_ns, 0)`, no spin | `yrt_sleep_ns()` spins its last 200 us: at a 500 us poll that was 40 % of a core (measured) |
| Device time | ns for every backend (`dev_ns`); EyeLink's 32-bit ms unwrapped in the backend; `yin_event.ticks` = `(uint32_t)(dev_ns / 1000)`, us, while the fits' CLOCK records count `dev_ns + 2^62` in ns (the header's TIME says how to map an event offline) | One fit and one map for all backends. The wrap is tested (a Host PC up 49.7 days). ysp/input.h asks for the source's unit; us, not the fits' ns, so that the 32 bits outlast a gap in the pairs (ns wrap every 4.3 s, us every 71.6 minutes) |
| `unc_us` | BRACKET: the widest bracket plus the spread, plus 1 ms while the map has fewer than 8 points; SDK: the spread | A map from a few 1 ms replies was 1.02 to 1.07 ms late while it claimed 0.39 ms (the first build's test) |
| Marks | A queue of 32 under a short lock (priority inheritance on POSIX); held until their time; sent in order; the delay as a leading `<ms> ` (Data Viewer's convention) by default, or as `eyelink_send_message_ex()`'s exectime; a MARK record with the tracker's time of the event | EyeLink stamps a message at its arrival. Which sign exectime takes is not documented beyond one example in the kit's header, so the text form is the default: Data Viewer reads it, and the MARK record keeps the exact time either way |
| A mark that starts with a number | Sent with a `0 ` prefix (`12 apples` as `0 12 apples`) | Data Viewer takes a message's leading number for its delay |
| Mark length | 240 characters; EyeLink 232 (`YEYE_ERR_ARG` past it) | The library trims a message past 243 characters (core_expt.h); the longest prefix is 11 (`2147483647 `) |
| Locks | Both instance locks with `PTHREAD_PRIO_INHERIT` where POSIX has it; a critical section on Windows | `yeye_mark()` takes the queue's lock from an elevated frame thread or the rt.h worker; the reader holding it at a lower priority would make them wait behind any middle-priority thread. Windows has no priority-inheriting lock; the locks are held for a copy (the stats, the info, the calibration: under 2 KB) |
| Requests | One slot: commands, recording, files, calibration start and stop. Timeout 0 queues and returns; `YEYE_ERR_BUSY` while one runs | The frame thread must not wait on the library; one slot is enough for a session's sequence |
| Calibration | The library's low-level calls (`eyelink_start_setup`, `eyelink_target_check`, `eyelink_accept_trigger`, `eyelink_cal_result`, `eyelink_driftcorr_start`), not `do_tracker_setup()` | `do_tracker_setup()` blocks in its own loop and draws through a graphics hook. The caller draws (devices_spec section 13) |
| The procedure's end | `YEYE_CAL_RESULT` with the result, the message and the errors; the caller keeps it (`yeye_cal_accept()`: Enter at the result screen, or `eyelink_apply_driftcorr()` for a drift check; DONE) or discards it (`yeye_cal_stop()`: Escape, then off line; ABORTED with the numbers kept). Results 0 (OK) and 1 (poor) go to RESULT, 27 to ABORTED, others to FAILED. A CAL record at RESULT and at the end (`i32[4]` the state) | `eyelink_cal_result()` reports the end of the procedure, not an acceptance: the tracker then waits at its result screen, Enter accepts and Escape discards (EyeLink 1000 Plus manual, pp. 52 and 100), and going off line or starting a recording may leave the old calibration in use. The first build called the end DONE and applied every drift check that passed |
| Drift target | In the tracker's coordinates, not through `desc.map` | The map goes from the tracker's coordinates to the caller's and has no inverse; with `desc.screen_w` set the two are the same display pixels |
| The calibration's snapshot at a start | STARTING written in the request slot's lock, the reader's publish skips it while that request waits | The first build wrote it in a lock section of its own: a publish between the two put the last procedure's end back over it |
| Coordinates | `desc.screen_w` and `screen_h` set `screen_pixel_coords` and write `DISPLAY_COORDS` at each connect; `desc.map` for any other mapping | The gaze then is in display pixels, and the EDF says so for Data Viewer |
| Pupil | `YEYE_PUPIL_ARBITRARY` for EyeLink | EyeLink's area or diameter is in camera units that depend on the setup |
| Newest sample | A sequence lock: 8 relaxed atomic 64-bit words, the count made odd before and even after, a reader that copies between two equal even counts; false after 50 us of tries | No lock in either direction. Every shared word is an atomic access, so it is not a C11 data race (`ysp/net.h` rejected a byte-copy sequence lock for that reason). A write is 8 stores; only a reader thread preempted inside one holds the slot longer than an interrupt, and the frame thread must not spin until it runs again (1024 tries without a clock took 0.3 us, shorter than an interrupt, so the bound is a time) |
| Stream ring | Single producer, single consumer, 64-byte samples; full refuses the new sample, counts it, and writes one DROP record a second at most | As `ysp/net.h` |
| Loss | LOST ends a recording (RECORD record, reason LOST), closes the link, restarts both fits at the next connect, writes a GAP record | A restarted Host PC has a new clock; the test moves the clock 5 s back across a reconnect |
| One instance | One EyeLink instance per process (an atomic claim) | The library keeps one global connection |
| Default sink | `yscr_push_input()` when `ysp/screen.h` came first | As `ysp/device.h` |
| Pupil transports | Core: ZMTP 3.0 written here (REQ to Pupil Remote, SUB and PUB on the backbone), not libzmq loaded at run time. Neon: HTTP/1.1, RTSP, RTP and RTCP, Time Echo, written here | Capture uses plain TCP with the NULL mechanism only, so the subset is small (greeting, READY, PING and PONG, frames). Nothing to install or find on three platforms, and the framing is in C that the fuzz target reaches. The Core mock is real libzmq 4.3 through pyzmq, so every Core run tests the subset against libzmq. Cost: no ZMTP 3.1 commands and no heartbeats; a broken link is LOST and the core connects again |
| Neon RTP | UDP by default, as the official client; TCP interleaved with `desc.neon_tcp` | UDP is the path known to work. TCP passes firewalls and loses nothing, but retransmission on Wi-Fi delays samples, and it is not known if the app accepts it |
| BRACKET width limit | Per backend (`width_ns`), for `desc.max_width_ns` 0: EyeLink 2 ms, Neon 20 ms, Core 5 ms | `yrt_fit`'s 1.3 ms default would refuse most pairs over Wi-Fi, where round trips of several ms are common. Neon's phone is on Wi-Fi. 20 ms is sized for that, not measured: no Neon was attached. The fit keeps the least late pair per 200 ms bucket, so a generous limit costs little while narrow pairs come; the refused pairs are counted (`stats.bracket.rejected`). Each Time Echo pair is also wider by up to one `poll_ns` (the reply is taken by a later poll): 0.51 to 0.54 ms on loopback, within Time Echo's own 1 ms resolution. Core is usually on the same host or a wired network; Capture answers `t` in Python (20 to 180 us widths against the mock). A device run on the rig's network sets the final values (`stats.bracket.width_ns`, "What a device run must verify") |
| Negative device times | The core adds 2^62 to `dev_ns` before a fit and takes it off after | Core's pupil time can be negative after `T -5`. A plain cast hands `yrt_fit_add()` a uint64 that falls by 2^64 where the time crosses 0. Any time within 146 years of 0 stays in range (Unix ns are 1.8e18). The unit test fits pairs across 0 (worst error 0 ns), and the mock's `--timebase -1.5` run crosses 0 with a straight map (host minus device spread 0.19 to 0.20 ms, the same as a positive run) |
| Online events | `YEYE_EV_ONLINE` (0x0001) in `yin_event.mods` of Core's fixations and blinks | Capture's online detectors are approximations (a fixation's start moves with its window; Pupil Player's offline detector finds other ones). `mods` is unused for eye events, so the flag needs no layout change |
| Core fixations | PRESS at an id's first update, RELEASE at the latest start plus duration, when a new id comes or the gaze passes the end by 250 ms | Capture sends one fixation many times (one message per world frame, same id). The first id seen may have begun before the subscription: its PRESS is its first update seen |
| Units and slots | Neon: SCENE_PX, `scene_w` and `scene_h` 1600 x 1200; the binocular point in both slots, the 17-byte format's monocular points each in its own; both eyes valid while worn. Core: SCENE_NORM; eye0 (the right eye) in slot 1; `tracked` only the slots a datum fills | The gaze keeps the device's own coordinates (as EyeLink's): a scene camera has no fixed relation to the display, and `desc.map` is where one goes. Core's monocular gaze between binocular gaze is not a lost eye, so it must not make PROXIMITY events |
| Pupil marks | The device time goes with the mark: Neon's event at the phone's Unix ns, Core's annotation at pupil time; MARK has `YEYE_MARK_DEVTIME` and that time | Neither device places a message by an arrival time and a delay. The time comes from the BRACKET map, else from the newest pair at slope 1; Core with neither refuses the mark (Capture would stamp nothing). The test checks the time in the mock's log equals the MARK record's |
| Neon Time Echo | Asynchronous: `probe()` sends a request; a later `read()` takes the reply; the next `probe()` returns the pair | A synchronous probe would hold the reader for a Wi-Fi round trip (up to 20 ms) 40 times a second. The cost is a pair wider by up to one `poll_ns` |
| Core probe | Synchronous, at most `max_width_ns`; a timeout opens a new REQ socket | Pupil Remote is REQ and REP: no second request before the reply. A wider reply would be refused by the fit anyway |
| Silence | The Pupil transports report no data for `silent_ns` as an error, which `alive()` turns into LOST | A frozen phone or Capture keeps the TCP link up; the core's own check runs only while recording, and Pupil devices send data without a recording |
| Core calibration | Capture's own: `should_start` notifications out, `started`, `successful`, `failed` (with the reason) and `stopped` in | Capture draws its targets on its own screen; the reader follows its notifications so `yeye_cal_poll()` works the same. Capture announces no validation result (it logs the accuracy), so validation is DONE at `validation.stopped` |
| Blocking HTTP | Neon's recording and event calls hold the reader for one HTTP round trip | They are rare (a mark per trial event, two recording calls). An asynchronous HTTP client would add a state machine for no measured need. A device run must measure the round trip; if it costs samples, make it asynchronous |
| Device time range | Every Pupil device time and end is inside +-2^62 ns (146 years); a datum outside is refused (decoders) or dropped and counted (`range_n`, one TEXT record "dropped") | Hostile payloads made signed overflow (a fixation at 9e9 s with a duration of 1e12 ms). With the bound, the difference of any two times and a time plus the core's 2^62 tick bias fit an int64 |
| Close during a connect | The connect's steps check the reader's stop flag between them (`YEYE__PL_E_CANCEL`) | Each step waits up to 2 s (`YEYE__PL_OPEN_NS`), and a close waited for every step. Measured against mocks that answer each step after 1.5 s, the close 0.3 s into the connect: without the check 5.2 s (Core) and 11.7 s (Neon); with it 1.2 s for both. What remains: a close waits for the step in progress, up to 2 s (a connect or a reply); a wait inside a step is not cut short |
| Neon eye events | A failed eye-event stream leaves gaze running | Gaze is what an experiment needs; before, the whole open failed and the state stayed OPENING while gaze worked |
| Core message size | 192 KB; a larger message is skipped and counted (`dropped`) | A blink carries its pupil history: 15 KB for the mock's 40 data (half of them 3D). Real data and plugins' messages may be larger (a device run checks). The state must fit the 256 KB backend block with the other buffers |

## The Pupil Labs protocols

Sources read as data, not run: Pupil Capture (`pupil-labs/pupil` at
commit 7a3cd9e, 2025-05-30: `zmq_tools.py`, `pupil_remote.py`,
`fixation_detector.py`, `blink_detection.py`, `annotations.py`, the gaze
mappers, and for the notifications `notification.py`, `base_plugin.py` and
`gazer_base.py`), `pupil-labs/pupil-helpers` at
commit 21dee56, and `pupil-labs/realtime-python-api` v1.9.1 with the
`aiortsp` it vendors.

### Pupil Core (Pupil Capture 2.x and 3.x)

Capture has an IPC backbone (an XSUB and an XPUB socket joined by a
proxy) and Pupil Remote (a REP socket, TCP port 50020). Pupil Remote
requests are one-frame strings, and the replies are strings:

| Request | Reply |
|---|---|
| `SUB_PORT`, `PUB_PORT` | The backbone's XPUB and XSUB ports, as decimal text |
| `v` | The Capture version, for example `3.5.1` |
| `t` | Pupil time: Python's `repr()` of a float, in seconds |
| `T <s>` | Sets pupil time |
| `R [name]`, `r` | Starts or stops a recording |
| `notify.<subject>` and a msgpack frame | `Message forwarded.` (`pupil_remote_controller.py`) |

The backend copies a reply into a fixed buffer (64 bytes for `t`,
`SUB_PORT` and `PUB_PORT`). A reply that does not fit is refused as an
unexpected answer, not cut: the REQ cycle is complete, so the socket
stays in use.

Data messages have two frames or more: the topic, the msgpack payload,
and raw frames that the payload names. The backend subscribes to these
topics:

| Topic | Fields read | Becomes |
|---|---|---|
| `gaze.3d.01.`, `gaze.3d.0.`, `gaze.2d.1.` and similar | `norm_pos`, `confidence`, `timestamp` | a sample |
| `pupil.0.3d`, `pupil.1.2d` and similar | `diameter_3d` (mm), `timestamp` | the eye's pupil in the next samples |
| `fixations` | `id`, `timestamp`, `duration` (ms), `norm_pos` | FIXATION PRESS and RELEASE, ONLINE |
| `blinks` | `type` (`onset`, `offset`), `timestamp` | BLINK PRESS and RELEASE, ONLINE |
| `notify.recording.*`, `notify.calibration.*`, `notify.validation.*` | the subject (the topic's tail), `reason` | the record state and the calibration state |

Capture before 2.0 used other topics and keys; it is not supported.
Annotations go to the backbone's XSUB port: topic `annotation`, with
`topic`, `label`, `timestamp` (pupil time) and `duration`. Capture
records them only while its `Annotation_Capture` plugin runs, so each
connect starts it with `notify.start_plugin`.

### Neon (the Companion app's real-time API)

- HTTP/1.1 on port 8080, JSON. `GET /api/status` returns the models
  `Phone` (device id, name, IP, `time_echo_port`), `Hardware`, `Sensor`
  (`sensor`, `conn_type`, `connected`, `ip`, `port`, `protocol`,
  `params`) and `Recording`. The backend uses the `DIRECT` gaze and
  eye-events sensors. A gaze sensor that is not connected keeps the state
  OPENING (TEXT record "connect": "stream not available").
- `POST /api/recording:start`, `:stop_and_save`; `POST /api/event` with
  `{"name", "timestamp"}` in Unix ns. A POST without a body sends
  `Content-Length: 0`, as aiohttp does.
- The HTTP calls share one kept-alive connection, as the official
  client's aiohttp session does. The backend uses it again while it is
  idle for less than 15 s (aiohttp's `keepalive_timeout`) and the server
  has not closed it. On a new connection a mark costs a TCP handshake and
  the request: 2 round trips or more on the reader thread, up to the 1 s
  request timeout. On a kept connection it costs 1 round trip. A request
  is not sent again if the server closes the connection before its
  reply, so an event is never sent twice.
- RTSP 1.0 per sensor at `rtsp://ip:port/?params`: OPTIONS, DESCRIBE,
  SETUP, PLAY, and GET_PARAMETER as a keepalive at 0.9 times the session
  timeout. The SDP gives the payload type and the clock rate. The primary
  media is the first video, audio or application m-line, as
  `get_primary_media()`. As aiortsp's parser, the last valid `rtpmap` of
  that media and the last session-level `a=control` are used, and an
  `a=control` after any m-line is not the session's. An SDP without an
  `rtpmap` in the primary media, or with a clock rate of 0, is refused:
  the official client fails there too (KeyError, ZeroDivisionError).
- Over UDP, as aiortsp: SETUP's `server_port` is read; after SETUP, 5
  datagrams of 200 random bytes go to each server port (a NAT or a
  firewall between then lets the stream in); receiver reports with a
  CNAME go to the RTCP port about 2 s after the first sender report, then
  every 4 s (aiortsp: 1 to 3 s, then 2 to 6 s; its jitter field is its
  estimate, here 0). Over TCP the receiver reports go on interleaved
  channel 1.
- RTCP sender reports give one (NTP time, RTP time) pair each. A new SSRC
  (the phone restarted the stream) drops the old report: no sample leaves
  until the new sender's first report. The official client keeps the old
  report.
- If the eye-event stream fails to open, the backend goes on with gaze
  only: `yeye_info.lib` ends with "no eye events", and a TEXT record
  "no eye events" gives the reason.
- Time Echo (TCP, the port from the status): 8 bytes out (a token,
  big-endian uint64), 16 bytes back (the token and the phone's Unix time
  in ms).

| Gaze payload, bytes | Content (big-endian float32, worn a uint8, 255 = worn) |
|---|---|
| 9 | x, y, worn |
| 17 | left x, y, worn, right x, y |
| 25 | x, y, worn, left x, y, right x, y |
| 65 | the 9 bytes, then per eye: pupil diameter (mm), eyeball center xyz, optical axis xyz |
| 89 | the 65 bytes, then per eye: eyelid top angle, bottom angle, aperture |
| 105 | the 89 bytes, then left x, y, right x, y |

| Eye event type (int32) | Content | Bytes |
|---|---|---|
| 0 saccade, 1 fixation | start and end ns (int64), then 10 float32: start xy, end xy, mean xy, amplitude px, amplitude deg, mean and peak velocity (px/s) | 60 |
| 2 saccade onset, 3 fixation onset | start ns | 12 |
| 4 blink | start and end ns | 20 |
| 5 keepalive | ignored | any |

An unknown gaze length is counted as malformed and skipped (the official
client stops its stream with KeyError).

### Clock chains

Neon's gaze time is the RTP time stamp through the newest sender report
(`sr_unix_ns + (ts - sr_rtp) * 10^9 / rate`, integer arithmetic, the
difference signed 32-bit). That is phone Unix ns, the device clock. Eye
events carry their own start and end ns. Time Echo gives the BRACKET
pairs on the same phone clock, in whole ms (`quantum_ns` 1 ms). The error
sources: one RTP tick (11.1 us at 90 kHz); the phone's NTP-disciplined
clock, whose steps the fit sees as a restart; Time Echo's ms, which may be
truncated (pairs up to 1 ms early, which the least-late selection removes)
or rounded (plus or minus 0.5 ms, which it does not). The official client
also assumes that the RTP and Time Echo chains share one clock.

Core's gaze time is pupil time, Capture's monotonic clock in float
seconds; binocular gaze has the mean of its two eye frames' times.
`yeye__pl_parse_seconds` converts `t`'s decimal text to ns from the
digits, without strtod (whose decimal point follows the locale). `T` and
the Time Sync plugin step pupil time; the fit sees a step as a restart.

### What a device run must verify

1. Neon: the gaze and eye-event streams' SDP clock rate and encoding name
   (the mock's 90000 and `com.pupillabs.gaze1` are guesses; the backend
   reads them from the SDP), each sensor's `params` and RTSP URL.
2. Neon: SETUP with TCP interleaved. If the app refuses it, keep UDP only.
3. Neon: Time Echo truncates or rounds the ms.
4. Neon: the RTP gaze time, the eye events' times and Time Echo's on one
   clock, against a photodiode event.
5. Neon: which gaze lengths each app version sends.
6. Neon: the sender-report interval and the delay before the first one
   (no sample leaves before it).
7. Neon: the HTTP round trip of a mark on the rig's Wi-Fi, and that the
   Companion app keeps the connection alive (else every mark pays a TCP
   handshake too).
8. Core: the largest messages (blinks with a long history, plugins'
   frames) against the 192 KB limit.
9. Both: the BRACKET widths over Wi-Fi and wired networks
   (`stats.bracket.width_ns`), to set `width_ns`.
10. Both: the end-to-end latency (arrival minus `t`) and the timing tier
    from a photodiode run.
11. Neon over UDP: SETUP's reply has `server_port`; the warm-up datagrams
    reach the phone; the app accepts the receiver reports (and if it
    stops a stream without them).
12. Neon: the sender reports' SSRC equals the RTP packets' SSRC, and the
    RTSP session timeout the app gives.

## The library's behavior

Measured on the Linux desktop (Intel Core i5-14500, Debian 12, kernel
6.11 Liquorix, gcc 12) with libeyelink_core 2.0.0.548 from SR Research's
apt repository, by small programs and by strace.

| What | Measured |
|---|---|
| Scheduling | `open_eyelink_connection()` in any mode, the simulation too, calls `sched_setscheduler(0, SCHED_RR, 99)`. Under an `rtprio` 50 grant it got EPERM and printed "displayAPI: failed to set process priority to realtime". It then binds UDP port 4000, starts a thread (which inherits the calling thread's policy: a SCHED_BATCH caller's thread ran SCHED_BATCH), and sets the calling thread to SCHED_OTHER. With the connect helper, a SCHED_BATCH manual caller stays SCHED_BATCH and no thread of the library runs SCHED_BATCH (`test_eye_sdk`) |
| A failed open | Leaves the library's thread running (2 threads); `close_eyelink_connection()` ends it (1 thread), and it had ended when close returned: close took 1.3 ms after a 2.1 s time-out and 122 ms after a 3.0 s one (127.0.0.2, no tracker). Without that close, unloading the library ended the process with SIGSEGV within 2 s (the review, 2 of 2; `test_eye_sdk_noconnect` against the old code: exit 139) |
| SCHED_RESET_ON_FORK | Ignored by this kernel (6.11 Liquorix, PDS): `sched_getscheduler()` returns the policy without the flag, and the thread then got SCHED_RR 1 under the grant. A seccomp filter on a thread refused SCHED_RR (EPERM) on it and on the thread it made, and not on the main thread |
| Output | The library prints to stdout ("displayAPI: ...", "Connection timed out") |
| Simulation (`open_eyelink_connection(1)`) | Opens in 0.1 to 1.2 ms. `eyelink_is_connected()` is -1, the tracker version 0 with an empty string, `eyelink_request_time()` gets no reply, `eyelink_tracker_double_usec()` is -1, `eyelink_data_start()` gives record mode with no samples, `eyelink_eye_available()` 2, `eyelink_cal_result()` 1000, the file calls return 0, `receive_data_file()` returns 0 |
| No tracker at 100.1.1.1 | The connect blocks 2.1 s (`open_eyelink_connection(0)`) to 2.8 s (`eyelink_open()`). `yeye_close()` after 1 s of OPENING waited 1.87 s for it |
| No tracker at 127.0.0.2 | Tries of 2.1 and 3.0 s; two failed in 6.0 s (`retry_ns` 100 ms, timed from each try's end); `yeye_close()` then waited 20 ms; the thread count back to 1 |
| Symbols | All 33 resolve in 2.0.0.548; every `.so` name on the machine links to it |

## What a loopback must measure

`yeye_source()` says tier UNKNOWN. This section is for EyeLink; the
Pupil trackers' list is above. The fake shows that the code maps a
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
5. **The result screen.** After `YEYE_CAL_RESULT`: that Enter
   (`yeye_cal_accept()`) puts the new calibration in use and Escape
   (`yeye_cal_stop()`) keeps the old one, read back from the EDF's
   calibration messages; what the tracker does when the caller only goes
   off line or starts a recording.
6. **The library's thread on the rig.** Under the rig's `rtprio` grant
   (99, if it has one): the policy of every thread of the process after
   a connect (`/proc/self/task/*/sched` or `ps -eLo tid,cls,rtprio`),
   with `stats.rt_filter` true.

Until then the stamps carry the fits' evidence (`unc_us`), not an
error bound.

## Bindings

`ysp-eye` and `ysp_eye` wrap the whole surface except manual mode, a
custom sink, the record ring, `desc.map` and a test clock. Calls are in
the [Python README](../bindings/python/ysp_eye/README.md) and the
[MEX README](../bindings/mex/README.md#ysp_eye); the decisions, the
measurements and the plan for a share table with ysp-vis are in
[docs/bindings.md](bindings.md#eye-trackers-yspeye-ysp_eye). In short:

- Every time is seconds; `t_ns` and `dev_ns` are the exact ns beside.
- `newest()` costs 126.9 ns from CPython 3.12 (i5-14500, Linux; the C
  call is 6.6 ns), so the frame loop calls it each frame. MEX has a
  1 x 14 row (`'newest_row'`) for the frame loop and a struct.
- `samples()` drains the stream into `array.array` columns (MEX: a struct
  of columns). No NumPy dependency; NumPy views the columns without a
  copy.
- Events come in the shared `yin_event` layout, so `ysp.response` and
  `ysp.dataset` take them.
- Calibration is the same poll loop as in C. The reader never calls into
  Python, MATLAB or Octave.
- Interpreter exit, garbage collection and `clear ysp_eye` close the
  tracker: the recording stops, and the file and the link close.
- The fake libeyelink_core is compiled into both, so their tests run on
  CI with no tracker and no vendor kit. The Python tests also run the
  Neon and Core mocks of `tests/eye`.

## Results

On 2026-12-13, the Linux desktop (Intel Core i5-14500, 20 threads,
Debian 12, kernel 6.11 Liquorix, gcc 12.2, Release -O3 for the CMake
targets, -O2 for the mutants). Timings ran with nothing else measuring.
The review's fixes (the connect helper, the guard, RESULT, the LATE SDK
fit) were checked the same day on the same machine.

### Tests

| Check | Result |
|---|---|
| `tests/adapt/eye_test.c` (ctest `test_eye`) | All checks pass on the fake as a shared library loaded by the header's loader, and on the fake compiled in through `desc.eyelink_fns` (as the mutants build it). About 23 s. After the review's fixes, 6 runs in a row passed |
| The fake | `tests/adapt/eye_fake_eyelink.h`: a tracker clock with an offset and a drift (+50 and -20 ppm in the test), 500, 1000 and 2000 Hz with the half-ms flag, gaze that encodes its own time (a torn copy shows), fixations and saccades reported 5 to 30 ms after their own times, track loss of one eye, time replies 150 to 450 us after the request with the tracker's read inside, an SDK estimate with a bias, behind the tracker by a random lag and never decreasing, link loss and return, a silent link, a wrong link version, the simulation, a 32-bit ms wrap, commands with answers, messages logged, EDF receive into a file, a 5-point calibration, a validation, a drift check, a result screen that waits for Enter or Escape, `eyelink_cal_result()` reset when read, a library thread that each open starts (a failed one too) and only close ends, the open's SCHED_RR request on its caller (priority 1) and its thread's policy, and a check that no two calls overlap |
| Samples | 1 kHz for 6 s with two `yeye_newest()` readers: no gap, no drop, no torn sample in the stream, `t` never decreasing, the BRACKET map stamps every sample of the last 10 s. 500 Hz and 2 kHz steps exact |
| Map error | See "Measurements". Checked: p1 above -100 us, p99 below 600 us |
| Newest slot | 2 readers, about 150 to 400 million reads each in 6 s: 0 torn, 0 out of order |
| Events | Fixation and saccade starts and ends at their own times (not their arrival), each within its `unc_us` of the truth; PROXIMITY off and on for every lost sample of the right eye; gaze events only when asked |
| Clamp | An SDK estimate 3 ms behind, stamping: more than half the samples clamped, none after its arrival |
| Wrap | The tracker's ms wraps 0.6 s into a 500 Hz recording: no gap in `dev_ns`, every sample within 1 ms of the truth |
| Lifecycle | Link down: LOST (DISCONNECTED) within 50 ms, recording OFF (reason LOST), requests refused; retries fail while down; back: RUNNING, a GAP record, the samples on the new clock (5 s back) from the first one. Silent while recording: LOST (SILENT). Wrong link version: FAILED, no retry. No tracker: OPENING, then RUNNING when it comes. Simulation: RUNNING, no probes, never SILENT. No time replies: one request a second, the SDK map stamps. After every close, no library thread runs |
| Connect (`test_connect`) | Opens of 150 ms that fail, `retry_ns` 100 ms, 1.6 s: every failed open closed (opens equal closes), the library's thread gone; each try 100, 200, 400, 800 ms after the last one ended (within 1 ms early and 40 ms late). A refused link version: closed. Manual mode with an open of 300 ms: the longest `yeye_poll()` while OPENING 0.007 to 0.1 ms. Close 50 ms into an open: it waits for the open, then closes the link it made |
| Scheduling (`test_sched`; the grant half needs a hard RLIMIT_RTPRIO above 0, here 50) | A SCHED_BATCH manual caller stays SCHED_BATCH; the open's caller is SCHED_OTHER, its thread SCHED_OTHER, `stats.rt_filter` true. Under the grant: the open's SCHED_RR request EPERM, its thread SCHED_OTHER, RLIMIT_RTPRIO untouched (50); a library thread that asks for SCHED_RR itself: EPERM. The fallback walk: a thread made SCHED_RR after the list goes to SCHED_OTHER, one SCHED_RR before it keeps SCHED_RR, the caller's SCHED_BATCH stays |
| The calibration's start (`test_cal_race`) | 150 starts, each at a random 0 to 2 ms, the reader's clock 200 us a read: every poll right after a start shows that start. With the publish's guard removed (`eye-31`), 14 to 16 of 150 showed the last procedure's end |
| Marks and commands | A mark now, 10 ms back (prefix `10 ` to `12 `), 300 ms ahead (sent after its time, within 20 ms); MARK records with the tracker's time; a refused command gives `YEYE_ERR_TRACKER` and the tracker's text; close sends the due marks and drops the later ones. `12 apples` and `-5 pears` go with a `0 ` prefix; 233 characters refused, 232 with a 4-digit delay sent in 237. `yeye_newest()` on a write that never ends: false after 50.2 us |
| Files | Bad names refused; receive refused while the file is open; 4096 bytes received after close; close during a recording stops it, closes the file and the link |
| Calibration | 5 targets, accepted, RESULT (nothing applied yet), kept: DONE, Enter at the tracker; validation 0.35 and 0.81 degrees parsed at RESULT, discarded: ABORTED with the numbers, Escape at the tracker; a drift check through `desc.map` (target 481, 271), not applied at RESULT, applied when kept; a stop at the second target: ABORTED (27); 7 CAL records (RESULT and the end) |
| Loader | A missing path: NOLIB with the paths tried; `libm.so.6`: SYMBOL, "has no open_eyelink_connection", the kit version named; a table with a hole names the function; a second instance refused, then allowed after close |
| `tests/adapt/eye_sdk_test.c` (ctest `test_eye_sdk`, registered when CMake finds libeyelink_core) | Passes against libeyelink_core 2.0.0.548 in its simulation: every symbol resolved, RUNNING in 1.2 to 2.2 ms, record mode, a mark, a file, close; a manual-mode open from a SCHED_BATCH caller: the caller stays SCHED_BATCH, no other thread on SCHED_BATCH, the filter on. `--no-tracker` gives the connect time-out above |
| `eye_sdk_test --failed-connect` (ctest `test_eye_sdk_noconnect`, 8 s) | 127.0.0.2: two tries fail, close, 2 s later the thread count is what it was before the open (1) and the process lives. Against the old code (no close after a failed open, the library unloaded at close): SIGSEGV, exit 139 |
| Compile checks | `tests/compile/eye.c` as C99, C11 and C++17 with warnings as errors (ctest `compile_eye_c99`, `_c`, `_cxx`); `tests/compile/eyelink_abi.cpp` against the kit's headers (ctest `compile_eyelink_abi`, registered when CMake finds `core_expt.h`) |
| `eye_check` | Without the library: exit 2 with the paths tried; `--dummy --seconds 2`: runs, no samples, exit 0 (1 with `--edf`, because the simulation receives nothing) |
| `tests/adapt/eye_pupil_test.c` (ctest `test_eye_pupil`) | 601 checks of the Pupil decoders and writers on fixed vectors: msgpack, ZMTP framing (whole and in pieces), HTTP and chunked bodies, SDP and the SETUP URL, RTP, RTCP and the NTP eras, the six gaze formats and the eye events, Time Echo, the status JSON, Capture's `t` reply, fixation tracking, notifications, and a BRACKET fit across device time 0 (worst error 0 ns). From the review: a REP peer that answers `t` with 200 digits, then exactly 64 (refused, the socket kept), the device-time bounds (a fixation at 9e9 s with 1e12 ms, an end past 2^62, `t` of `5e9`, Neon events past the bound or ending before their start, an RTP time past it dropped), SDP levels and a missing or zero-clock `rtpmap`, a new SSRC, a receiver report's bytes, and an HTTP peer on a thread (3 requests on 1 kept connection, `Content-Length: 0` on the body-less POST, a server's `Connection: close` obeyed). Under a second |
| The Pupil backends (ctest `test_eye_pupil_mocks`: `--quick`, 33 s; skips without uv) | `tests/eye/run_pupil_tests.py` runs the mocks and `eye_pupil_test` through the public API and compares its samples, events and MARK records with the mock's log. Core: 561 of 561 samples equal (slots, confidence, the 3D pupil of 528), the device times to the ns; fixation PRESS 8 of 8 and RELEASE 7 of 7 at their times and positions, blinks 4 of 4, all ONLINE; no PROXIMITY; the mark's annotation at the MARK record's time to the ns; record, `v`, a refused command, CALIBRATE to DONE, VALIDATE to DONE, DRIFT refused. Neon, formats 105 (UDP) and 17 (TCP): 661 of 661 samples equal, times within one RTP tick (worst 10.4 us at 90 kHz), 40 of 40 eye events (positions, the saccade's deg/s), PROXIMITY at each change of the worn flag, the mark's event at the MARK record's time. From the review: Core with `t` answered by 200 digits goes LOST (2.5 ms after the last arrival); a close 0.3 s into a connect whose every step the mock answers after 1.5 s takes 1.2 s (Core and Neon); Neon over UDP sends 5 warm-up datagrams to each server port and a receiver report on each stream, over TCP a report on channel 1; a mock that ends a session 2 s after its last request keeps it (GET_PARAMETER at 1.8 s); an eye-event stream whose SETUP fails leaves gaze RUNNING (401 samples in 2 s, `yeye_info.lib` "...; no eye events") |
| The full run (`run_pupil_tests.py --official`, 100 s) | Also: the official clients decode the mocks' streams to the mocks' logs (Core: 1114 messages through pyzmq and msgpack; Neon: 50 gaze, 6 eye events, Time Echo and an event per format through `pupil-labs-realtime-api`); all six Neon formats on UDP and TCP; Core with 600 KB messages (2 skipped and counted, the rest equal) and pupil time from -1.5 s across 0 (the map straight: host minus device spread 0.19 ms); Neon and Core die and freeze on both transports; the review's Neon scenarios on both transports. The official client's own warm-up reaches the mock too (5 datagrams a port, as ysp's) |
| Loss | A mock that dies: LOST 22 to 33 ms after the last arrival (alive() is polled every 50 ms). A mock that freezes, `silent_ns` 500 ms: LOST 519 to 534 ms after. Neon with the glasses unplugged: OPENING, and a TEXT record "connect" with "stream not available" |
| Fuzz (`tests/fuzz/eye_fuzz.c`) | Every parser of network bytes, 10 targets (the review added a REP peer's replies as `yeye__pl_core_request` and `_time` take them, and decoded data into backend items through `yeye__plb_take`); 160 seeds as ctest `eye_fuzz_seeds`; a bounded run under ASan and UBSan in CI (1,000,000 inputs a target). Here, gcc 12 -O1, ASan and UBSan, `setarch -R`: 2,000,000 inputs a target, 20 million in 43 s, no report; the parsers accepted 5.8 % (REP replies) to 64 % (Neon payloads) of them |

### Measurements

The fake as a shared library, gaze events on (2 pushes a sample), into a
sink that counts:

| What | Result |
|---|---|
| Reader CPU at 2 kHz, poll 500 us, 10 s | 2.66 to 2.70 % of one core (process CPU, the main thread asleep); the reader's steps 1.49 %, most of it the probes' spin (40 requests a second, replies 150 to 450 us). Before the fake had a library thread: 2.2 to 2.3 %; the difference is that thread, which wakes every 1 ms |
| Reader CPU at 2 kHz, poll 1 ms | 2.11 to 2.12 %; steps 1.35 to 1.37 % (before the fake's library thread: 1.7 to 1.8 %, steps 1.3 to 1.4 %) |
| Latency (arrival minus `t`) | at most 0.9 ms (poll 500 us) and 1.4 ms (poll 1 ms) |
| The first build, `yrt_sleep_ns()` as the sleep | 39.7 % (500 us) and 20.1 % (1 ms) |
| `yeye_newest()` | 6.6 ns a call, with or without the reader writing at 2 kHz (2026-12-13, after the bound; 6.1 to 7.8 ns in earlier runs) |
| A sample with gaze events (the header's part) | 7.8 to 16 ns, 3.9 to 8 ns a push |
| Map error, 1 kHz, +50 ppm, the last 10 to 20 s of 30 s, two runs | probes every 100 ms: mean +40 and +73 us, p99 +124 and +95 us; 20 ms: mean +33 and +5, p1 +5 and -25, p99 +44 and +41; 10 ms: mean -18 and +22, p1 -52 and +5, p99 +8 and +26 |
| Map error, the first 6 s (20 ms probes), four runs | mean +76 to +126 us, p1 -45 to +6 us, p99 +277 to +310 us, max +476 us |
| BRACKET minus SDK, 2 kHz, the SDK estimate biased +300 us | +358 to +475 us (BRACKET's own lateness on top) |

### Mutants

`tests/mutate/eye.toml`, the core dumps off (an `LD_PRELOAD` shim calling
`prctl(PR_SET_DUMPABLE, 0)`).

The EyeLink part, 51 mutants, `-j 2`, 861 s (2026-12-13, after the
review's fixes): 50 killed, `eye-51` (`yeye_newest()` without its bound)
ends in the harness's 180 s timeout, as expected. A Pupil mutation run
shared the machine, so the 19 kills that came from timing checks (`eye-01`,
`08` to `15`, `17`, `24`, `27`, `30` to `32`, `34`, `40`, `41`, `49`) were
run again alone, `-j 1`, 520 s: 19 killed. `eye-31` (the last
calibration's result published over a queued start) is now killed:
`test_cal_race` starts a procedure 150 times, each after a random 0 to
2 ms, on a clock that sleeps 200 us on the reader's thread; with the
mutant 14 to 16 of 150 starts show the last procedure's end. The three
newest-slot mutants (`eye-02` to `eye-04`) are killed by torn copies the
two readers find, which also shows that the readers can see a tear.

`eye-36` to `eye-51` cover the review's fixes: a failed open not closed,
a close that leaves the link a connect in progress made, the connect on
the calling thread, a helper that inherits its creator's policy, no
back-off, retries not timed from a try's end, the fallback walk demoting
old threads or leaving SCHED_RR, a procedure's end taken as accepted, no
Enter for a kept result, no Escape for a discarded one, a kept result
left at RESULT, no STARTING snapshot in the request, the SDK estimate
fitted as unbiased, no `0 ` prefix, and an unbounded `yeye_newest()`.
`eye-35` (no real-time filter), `eye-42` and `eye-43` need a hard
`rtprio` limit above 0 (here 50); without one, `test_sched` skips those
parts and they survive.

The Pupil part, 38 mutants, `-j 1`, 779 s: 37 killed. `pupil-01` to
`pupil-08` (`pupil`: the decoders and writers, under a second a run)
cover rounding, ZMTP long frames, RTP padding, the RTP tick difference's
sign, the NTP era, the Time Echo token, a fixation's latest end and the
tick bias. Three of them survived the first run (truncated seconds, a
padding count of 0, an earlier fixation end): the unit test had no check
that told them apart; with checks added, all three are killed.
`pupil-09` to `pupil-21` (`pupil_live`: the unit checks, then the
`--quick` mock run, about 33 s a run) cover Core's slots, its 3D pupil,
the ONLINE flag, monocular gaze and PROXIMITY, Neon's worn flag, the
17-byte format, the saccade's deg/s, event times, Neon's silence check,
Core's calibration and validation notifications, and the BRACKET width
limit. `pupil-22` to `pupil-38` are the review's fixes: unit (a reply
longer than its buffer, the 2^62 bounds in `t`, fixation ends, seconds
and Neon events, an RTP time past the bound, SDP levels and a missing
`rtpmap`, a new SSRC, `Content-Length: 0`, the kept connection) and live
(a close during a slow connect, a failed eye-event stream, the UDP
warm-up, receiver reports, the RTSP keepalive). `pupil-17` (the MARK
record's device time not the one the backend sent) survives as expected:
the BRACKET fit is ready from its first pair (measured: pairs 1, ready 1
with a 4 s probe period), so the core and the backend take the same map
at the same `t_ns`; the newest-pair fallback runs only in the step that
took the first pair, before the fit is published, which no test reaches
on demand. The run shared the machine with another mutant run, so the
live kills that could come from a timing check (`pupil-18`, `21`, `34`
to `38`) were run again alone on a quiet machine: all 7 killed (309 s).

### Sanitizers

`test_eye` built with `-fsanitize=address,undefined` (gcc 12, -O1, the
fake as a shared library, run under `setarch -R`): all checks pass, no
report. After the Pupil merge, again with the fake compiled in: all
checks pass, the RLIMIT_RTPRIO test of that build too (since replaced by the seccomp filter), no report. `eye_pupil_test` the same way:
601 unit checks, then the full mock run (`run_pupil_tests.py`, every
scenario on both transports, 88 s): no report, every comparison equal.
`eye_pupil_test` was not run under ThreadSanitizer.

After the review's fixes, all under `setarch -R`, gcc 12, -O1:
`test_eye` with ASan and UBSan (the fake as a shared library) and
`test_eye_sdk` with and without `--failed-connect`: all checks pass, no
report. ThreadSanitizer: `test_eye`, the fake as a shared library and
compiled in, no report and all checks pass; the first TSan run (the
review's) had 12 reports, all in the test and the fake (the message log,
the readers' stop flag, the sink's buffer, the fake's knobs), now atomics.
`test_eye_sdk` under TSan: all checks pass, 1 report, inside
libeyelink_core (`stop_threads()` closes the socket that its receive
thread reads in `recvfrom()`; the library is not instrumented). The
seqlock's fences are not modeled by TSan (gcc's `-Wtsan`); no report came
from the newest slot.

## The webcam backend

`YEYE_BACKEND_WEBCAM` estimates gaze from an ordinary camera. It follows
saccade.js (jsPsych's browser webcam tracker, MIT,
https://github.com/jspsych/saccadejs, read at commit `ab632f9e`,
2026-12-13) and runs its models natively. Per camera frame:

1. MediaPipe's face detector (BlazeFace short range) finds the face when
   no face is tracked. MediaPipe's face landmark model gives 478
   landmarks. As MediaPipe's FaceLandmarker in its VIDEO mode, the next
   frame's region comes from these landmarks, and a one-euro filter
   smooths them.
2. The eye strip: a box from landmarks 226 and 446 (x), 27 and 257 (top),
   23 and 253 (bottom), padded by 0.01; BT.601 gray; OpenCV's bilinear
   resize to 144 x 36; OpenCV's CLAHE (clip 2, 8 x 8 tiles). saccade.js's
   `crop.ts`, ported line by line.
3. saccade.js's eye-embedding model 1.0.0: a 128-value embedding and a
   per-frame weight (`cal_weight`, 0 to 1).
4. A per-participant ridge map from the embedding to the screen.

No camera was attached to the machine this was built on. No gaze accuracy
is claimed. What ran is in "Webcam: results"; what a camera run must
measure is in "Webcam: what a camera run must measure".

### How-to: get the runtime and the models

`ysp/eye.h` does not link ONNX Runtime and contains no model. Fetch them
once:

```sh
uv run --no-project python tools/vendor_eye_cam.py --write
```

The script writes the runtime to `third_party/onnxruntime/<platform>/` and
the three models to `third_party/eye_cam/models/`. It checks the SHA-256
of every download and of every converted model. Nothing it writes is
committed.

| File | Source | License |
|---|---|---|
| `libonnxruntime.so`, `onnxruntime.dll`, `libonnxruntime.dylib` | ONNX Runtime 1.32.0, the release archive for the platform | MIT (Microsoft) |
| `face_detector.onnx`, `face_landmarks.onnx` | MediaPipe `face_landmarker.task` (float16, version 1), converted by `tools/eye_cam_convert.py` | Apache-2.0 (Google; the model card at huggingface.co/litert-community/MediaPipe-FaceLandmarker) |
| `eye_embedding.onnx` | saccade.js eye-embedding 1.0.0, https://saccade.jspsych.org/models/eye-embedding/1.0.0/eye_embedding.onnx | MIT by inclusion, with no statement of its own. The same bytes (SHA-256 `5a1a111e...c73a`, 20,626,568 bytes) are `packages/core/models/eye_embedding.onnx` in the saccade.js repository, whose `LICENSE` is MIT, and the npm package `@saccadejs/core` declares `"license": "MIT"` and ships `models/`. The site's `model.json` and the repository's `releases.json` have no license field, and there is no model card. The training data is not named ("a large collection of webcam images"; `model.json` gives only a W&B run and a checkpoint name). Checked 2026-12-14 |

At open, the backend loads the runtime from `desc.lib_path`, else
`$YSP_ONNXRUNTIME_PATH`, else the platform's names (`libonnxruntime.so.1`,
`libonnxruntime.so`; `libonnxruntime.dylib`). On Windows the name is only
tried in the program's own folder, by its full path: System32 has Windows
ML's own `onnxruntime.dll`, another build of another version, which a
search by name finds. Windows paths (`desc.lib_path`,
`$YSP_ONNXRUNTIME_PATH`, `cam.model_dir`) are UTF-8 and go through the W
functions; the program's folder comes from `GetModuleFileNameW()` with a
buffer that grows. A DLL path longer than `MAX_PATH` still loads only in
a long-path-aware program. This code compiles in CI only; no Windows
machine ran it. It reads the models from `cam.model_dir`, else
`$YSP_EYE_CAM_MODELS`. The runtime must be 1.16 or later (the backend asks
for API version 16; `GetApi(16)` refuses an older library). A later one is
accepted: the `OrtApi` table only grows and keeps every slot, and the
models' operators (opset 17 and the converted MediaPipe models) are older
than 1.16. Only 1.32.0 ran. The version goes into `yeye_info.lib`.

### Webcam: decisions

| Question | Decision | Why |
|---|---|---|
| The runtime | ONNX Runtime, loaded at run time; the backend reads 21 functions from the `OrtApi` table by their index and declares their types itself. `tests/compile/onnxruntime_abi.cpp` (C++17, as the vendored header needs) checks every index, type and constant against the vendored `onnxruntime_c_api.h` | The header stays dependency-free (devices_spec principle 4). The C API is one exported symbol, `OrtGetApiBase`, and the table only grows at its end, so an index stays valid in later versions |
| The face landmarker | MediaPipe's own TFLite models, converted to ONNX when they are fetched, by a converter of about 480 lines in the standard library (`tools/eye_cam_convert.py`) that knows the 11 operators these two models use. The output is deterministic, so the script pins its SHA-256 | One runtime for the three models. The converted models match the TFLite interpreter (LiteRT 2.x, XNNPACK) on random inputs: the detector's outputs within 4.6e-5 (relative 1.5e-6), the landmarks within 6.3e-4 px of the 256 px input (relative 2.9e-6), the face score within 3.1e-5 |
| Rejected: tf2onnx | | It needs TensorFlow (a download of hundreds of MB) at vendor time; its output depends on the TensorFlow and tf2onnx versions, so a hash pin breaks on an upgrade |
| Rejected: tflite2onnx | | Not maintained since 2021; not tried |
| Rejected: a published ONNX conversion (PINTO0309's model zoo and others) | | Third-party conversions of the Apache-2.0 models, served from a personal bucket, of a FaceMesh version that their pages do not always name. Converting MediaPipe's own file keeps the provenance one step long |
| Rejected: a TFLite interpreter in the header | | A parser of model files and 11 kernels in `ysp/eye.h`, all of it fuzz surface, to save one conversion at vendor time |
| Which landmarker | The FaceLandmarker of MediaPipe Tasks (`face_landmarker.task`), as saccade.js uses in the browser | saccade.js's model was trained on crops from the legacy `mp.solutions` FaceMesh with `refine_landmarks` (its export manifest: "Indices match but coordinates differ slightly"). The browser, and so every published saccade.js result, uses the Tasks model |
| The landmark pipeline | MediaPipe's FaceLandmarker graph in VIDEO mode, ported from its source (google-ai-edge/mediapipe at `d9471982`): the detector only when no face is tracked; the next region from the landmarks (rotation from landmarks 33 to 263, square, scale 1.5); a face score below 0.5 drops the track; the one-euro filter (min cutoff 0.05, beta 80, derivative cutoff 1, values in pixels scaled by the face's size) on the frames' capture times, reset when the face is lost and when the frame size changes (MediaPipe's `LandmarksSmoothingCalculator` resets on an empty input) | The crop depends on the landmarks, and the embedding on the crop. The closer the landmarks are to the browser's, the closer the input is to what the published results used. `cam.image_mode` runs MediaPipe's IMAGE mode instead (the detector on each frame, no filter), for comparisons with a still-image reference |
| The camera | The caller feeds frames (`yeye_cam_feed()`): RGB or BGR, 24 or 32 bits, with the capture time on the ysp_rt clock. Glue for SDL3's camera, `static inline` outside the include guard, when `SDL3/SDL_camera.h` came first | No SDL in the header. A frame source the caller already has (a video file, another camera library, a test) uses the same call |
| The frame queue | Three buffers in the instance (a triple buffer): a frame the worker has not taken when the next one comes is replaced and counted (`dropped`). The worker always takes the newest frame | Gaze from an old frame is worth less than gaze from the newest one, and a queue that grows when inference is slower than the camera only adds latency. saccade.js drops the same way (a busy pipeline skips frames) |
| The clock | The capture time is on the ysp_rt clock. The SDL glue converts SDL's `timestampNS` with one offset: the narrowest of 32 bracketed reads of `SDL_GetTicksNS()` against `yrt_now_ns()`, which `yeye_sdl_camera_sync()` takes once after `SDL_OpenCamera()` | SDL 3.4.18 (`src/camera/SDL_camera.c`, `SDL_CameraThreadIterate`) rebases every device time on its own tick: `timestampNS = (device_time - base) + adjust`, where `adjust` is `SDL_GetTicksNS()` when the first frame was acquired and `base` that frame's device time. On Linux the device time is V4L2's `buf.timestamp` (CLOCK_MONOTONIC for uvcvideo), and `SDL_GetTicksNS()` reads CLOCK_MONOTONIC_RAW (`src/timer/unix/SDL_systimer.c`); ysp_rt reads CLOCK_MONOTONIC. The differences between frames are on CLOCK_MONOTONIC, so the glue converts only the base, once. Windows (Media Foundation's sample time in 100 ns) and macOS (CoreMedia's presentation time) go through the same rebase |
| What the clock does not see | Every SDL time stamp is late by the first frame's delivery delay (its acquisition minus its V4L2 time), a constant per open | SDL keeps no other copy of the device time. The flash loopback measures the sum of this, the camera's exposure and transfer, and the display's lag, per open. The constant includes how long the first frame sat in V4L2's queue before SDL took it |
| Where SDL stamps at acquisition | Three paths have no device time: V4L2's read() I/O fallback (`SDL_camera_v4l2.c`:153, "oh well, close enough"), PipeWire before 1.0.5 (`SDL_camera_pipewire.c`:600-602) and a disconnected camera's zombie frames (`SDL_camera.c`:207). There every stamp is `SDL_GetTicksNS()` when SDL took the frame (the rebase is then the identity), so each frame carries its own delivery jitter, and the stamps are on CLOCK_MONOTONIC_RAW. The glue's one offset then drifts against ysp_rt (CLOCK_MONOTONIC) by NTP's frequency correction: 10 ppm is 36 ms an hour | Not fixed in the glue: on the usual path (V4L2 with mmap) the differences are on CLOCK_MONOTONIC, and a second sync would add the drift it removes elsewhere. A run on such a path calls `yeye_sdl_camera_sync()` again at each block, or reopens the camera |
| A stalled feed | No frame fed for longer than `desc.silent_ns` (1 s) is a stall, seen while it lasts: the reader counts it in `yeye_cam_stats.stalls`, sets `yeye_cam_stats.stalled_since` (the time of the last frame fed) and writes a "stall" TEXT record at once; when frames come back it writes a GAP record (i64[0] the last frame's capture time, i64[1] the next one's) and clears `stalled_since`, with no second count. The state stays RUNNING: no LOST, no reconnect, the models stay loaded, the recording stays on, and a calibration goes on. A stall during a calibration costs targets: those whose windows fell in it get fewer frames or none, and the caller sees only RESULT's result 1 and its message ("too few frames with a face: 7 of 13 targets" when the fit fails under 7). LOST is left for the worker's failure (an ONNX Runtime error) and for a camera that is gone (next row) | The frames stop when the caller's loop or camera does, not a link. As v0.2.0 first had it, a 2 s pause reloaded the three sessions (about a second), aborted the calibration and left the recording off. The first fix wrote the GAP only when the next frame came, so a camera that never came back left RUNNING with 0 stalls: the stall is now seen from the feed count, not from the next frame |
| A camera that is gone | `yeye_cam_lost(e, why)` from any thread (the caller, or the SDL glue's `yeye_sdl_camera_event()` on `SDL_EVENT_CAMERA_DEVICE_REMOVED` or `_DENIED` for its camera's ID): feeds return `YEYE_ERR_STATE`, the state goes LOST at the next reader step (a "camera" TEXT record with why) and FAILED at the next connect try (`desc.retry_ns`, 1 s; measured 1016 ms), with why in `yeye_error()`. The connect refuses at once, so the models are not loaded again. A new `yeye_open()` clears it. After a removal, the glue feeds nothing more: SDL hands out black zombie frames at the requested rate, stamped with `SDL_GetTicksNS()` (SDL 3.4.18 `SDL_camera.c`, `ZombieAcquireFrame`) | SDL keeps a removed camera alive with zombie frames so an app that ignores the event keeps running; fed to the backend, they would read as a camera with no face, and no stall would show. A stall alone cannot tell a camera that is gone from one that pauses |
| Threads | One worker thread per instance runs the four stages. The connect helper (SCHED_OTHER, under the no-real-time filter on Linux) creates the ONNX Runtime environment and sessions and starts the worker with explicit SCHED_OTHER attributes. Each session has 2 intra-op threads by default (`cam.threads`; with 1 a frame takes 46 ms, over a 30 fps camera's 33 ms: "Webcam: results"), inter-op 1, and `session.intra_op.allow_spinning` 0 | `read()` must return at once, so inference cannot run on the reader. ONNX Runtime starts its pool threads when it creates a session; they inherit the creator's policy, and a busy inherited SCHED_FIFO thread froze the Linux rig once (CLAUDE.md). On the helper they inherit SCHED_OTHER and the filter. The worker never elevates: inference is throughput work, and on an elevated worker the runtime's pool threads would compete with the frame thread. Spinning off: a spinning pool thread holds a core between frames |
| CPU affinity | Linux: the connect helper sets its own CPUs before it makes the runtime's pools and the worker, which inherit them. `cam.cpus` (a CPU set) wins when it names a CPU; a set the kernel refuses (no CPU of it allowed) fails the connect. Else the default: the union of the CPUs of the process's threads (`/proc/self/task`), without the opener's and the isolated ones (`/sys/devices/system/cpu/isolated`). None left: the opener's CPUs stay. A TEXT record "cpus" says which, and says so when the isolated list cannot be read; cgroup-v2 isolated partitions are not in that list and are not checked. The reader keeps the opener's CPUs (it did before; every backend's reader does). Windows: a new thread gets the process's mask, not its creator's, so nothing is done; macOS pins nothing; `cam.cpus` is ignored there | `PTHREAD_EXPLICIT_SCHED` sets the policy, not the CPUs: before this, a pinned opener put the worker and both pools on the frame thread's core. The first fix took every online CPU when the main thread was pinned to one, which left a launch-time restriction: `taskset -c 5` put the pools on 0-4,6-19, and `taskset -c 2,3` with main pinned to 2 on 0-1,3-19. Once main is pinned, the header cannot see the launch mask; the threads' masks are the CPUs it knows the process may use. So the default never leaves the process's set, and `cam.cpus` is there for the caller who knows better. A thread pinned to a CPU for other work (an audio thread) adds that CPU to the union. Tested in child processes: the process on {5}: {5} kept; on {2,3} with main pinned to 2 and another thread on both: {3}; every thread on {2}: {2} kept; `cam.cpus` {4}: {4}; a CPU the machine lacks: refused. Left open: the reader on the frame thread's CPU. It is elevated and runs a few microseconds per 500 us poll (with the fit moved off it); moving it is a change for every backend, so it waits for a measurement on the rig |
| Memory | The frame buffers (three of `cam.max_w` x `max_h` x 4 bytes: 11 MB at the default 1280 x 720), the tensors, the calibration rows and the model bytes come from one allocation at `yeye_open()` (load) and one at each connect (the runtime's sessions); nothing allocates per frame in the header. ONNX Runtime's CPU arena reuses its buffers after the first run; the inputs and outputs are bound to the backend's own buffers | Minimize allocations in the hot loop. The 256 KB backend block cannot hold three frames |
| Profiling | Each frame's stage times (wait, detector, landmarks, strip, embedding, and the worker's total) go into a `YEYE_REC_CAM` record and into per-stage histograms (`yeye_cam_stats_get()`: mean, p50, p99, max) | The pipeline's cost decides the frame rate, and the frame budget is measured, not assumed |
| Calibration | Through the `yeye_cal` API, no drawing here. CALIBRATE shows saccade.js's 13 targets (a 3 x 3 grid at 5, 50 and 95 % and four at 27.5 and 72.5 %) in display pixels of `desc.screen_w` x `screen_h`; each target 1 s to settle and 0.5 s to capture (`cam.settle_ns`, `cam.capture_ns`). A frame belongs to a target by its capture time. At the end the ridge is fitted (every frame a row, the weights rescaled to mean 1, targets centered, lambda 3) on the worker, between frames, and the state is RESULT; a new procedure asked for while a fit runs is refused by the backend with `YEYE_ERR_BUSY`, which the core turns into a FAILED procedure (`yeye_cal.state` FAILED, result -1, `yeye_stats.last_result` `YEYE_ERR_BUSY`); `yeye_cal_start()` itself returned `YEYE_OK`, as it only queues the request. `cam.max_rows` is at most 8192: the fit is 128 x 128 / 2 multiply-adds a row, 21.2 to 22.3 ms at 8192 rows on an i5-14500 (unit test, -O2, 8 runs, load average 2): the worker's one pause, about one frame at 30 fps. A frame whose embedding is not finite is left out; a weight that is not finite counts 0 for its frame; `yeye_cal_accept()` puts the map in use (DONE), `yeye_cal_stop()` keeps the old one | saccade.js's defaults (`grids.ts`: `defaultGrid13`, `FRAME_LAMBDA`, `fitRidge`). The capture time, not the arrival, places a frame: the camera's latency would otherwise put a saccade's frames on the next target. The fit ran on the elevated reader first: at the old bound of a million rows, seconds of SCHED_FIFO compute on a kernel without RT throttling. A NaN weight that reset its target's weights would let one bad frame change how the others count |
| Validation | VALIDATE shows saccade.js's separate 9-point grid (15, 50 and 85 %) with the same timing, and reports at RESULT the error of each target's mean gaze: `err_mean` and `err_max` in degrees when `cam.ppd` (display pixels per degree) is set, the pixels in the message | `yeye_cal` has the fields. saccade.js reports the error of the mean gaze too (`scorePoint`) |
| Gaze | One point per frame, in both eye slots, display pixels (`YEYE_UNITS_SCREEN_PX`), `q` the frame's weight, `t` the capture time; NaN with the eye flags clear when there is no face or no map | The strip spans both eyes; the model gives one point. A sample per frame with or without gaze keeps the frame rate and the face's loss visible in the stream |
| `desc` | One new field, `desc.cam`, a pointer to a `yeye_cam_desc`; NULL takes its defaults | The contract says a backend adds no field to a public struct. The webcam needs a model folder, a frame size bound and calibration timing, which no other backend has; one pointer keeps the rest out of `yeye_desc` |
| Model identity | At each connect the backend computes each model's SHA-256 and writes all three in TEXT records ("model face_detector.onnx sha256:<64 hex>", split over records of 34 characters; `test_eye_cam api` checks them against the files); `yeye_info.model` is `eye-embedding@1.0.0` when the embedding model's hash is the published one, else `sha256:` and its first 12 hex digits | saccade.js records the same (`formatModelIdentity`). The model is the part of the method to name exactly |

### The feed gate

`yeye_cam_feed()`, `yeye_cam_stats_get()` and `yeye_cam_lost()` reach into
the backend's state from the caller's threads, across `yeye_close()` and a
reopen. They follow the rules the mouse backend (branch `eye-mouse`) uses,
in the same code shape, so the two share one mechanism when the branches
merge:

1. Two fields outside `bmem`, last in `yeye_tracker`: `feed_claim` (an
   `int32_t`, taken with an atomic exchange) and `feed_gate` (a
   `uint32_t`: 0 closed, 1 open as MOUSE, 2 open as a backend without a
   feed, 3 open as WEBCAM).
2. The caller takes the claim first (64 tries, then 50 us naps, about 5 ms
   in all, then `YEYE_ERR_BUSY`: a feed holds it for its copy), then reads
   the gate. It reads nothing else of the instance before the gate has its
   own value, 3 (not `e->be` either). On any other value it gives the
   claim back and returns (`YEYE_ERR_STATE` for 0, `YEYE_ERR_NA` else).
   A NULL handle is `YEYE_ERR_STATE`, as for the mouse.
3. The core, not the backend's load, sets the gate (`yeye__gate_of()`)
   once the instance is whole: after the load and after its locks are
   made. `yeye_cam_stats_get()` takes `yeye__mx` under the claim, so a
   gate set before the lock existed would let it lock a mutex that
   `pthread_mutex_init()` is still writing (on Windows, a zeroed
   CRITICAL_SECTION reads as held).
4. The unload sets the gate to 0, then takes the claim (spinning, then
   50 us naps, with no time-out) and gives it back, then frees the
   frames. The core sets 0 after every unload, and frees the locks only
   after it: on the reader-thread failure path too.
5. `yeye_open()` sets the gate to 0 and clears the instance up to
   `feed_claim`. It never writes the claim and does not wait for it: a
   feeder that holds the claim reads only the gate, which stays 0 until
   the open has finished, and a feeder that then reads 3 holds the claim
   alone, with the open's stores visible (release on the gate, acquire on
   the claim and the gate).
6. The handle is zeroed before its first open (static storage, calloc)
   or was closed. Only then is the claim 0 with no feeder. An open
   cannot tell uninitialized memory from a held claim, so it does not
   try; on a handle that was never zeroed, feeds may return
   `YEYE_ERR_BUSY` forever, no state is written, and a WEBCAM close (rule
   4) spins forever on the garbage claim.
7. The close waits for a feed in progress without a limit (rule 4).

A feed that saw 3 under the claim is done before the unload holds the
claim, and any later feed sees 0: the claim's exchanges are in one total
order. `test_eye_cam` parks a feed across a close (the close waits 50 ms
for it), races about 200,000 feeds against a close under ASan, holds the
claim across an open (an open refused before the load returns at once
and leaves the claim to its holder; a failed WEBCAM load's unload waits
200 ms for the holder, rule 4), and runs a feeder across a close and a
reopen on ONNX Runtime. Earlier versions: rule 5 first held the claim
while it cleared the instance and failed after 1 s on a claim it could
not get; the WEBCAM load set the gate (to 1) itself, before the core made
the locks; and the feed checked `e->be` beside the gate. The re-checks of
eye-mouse and of this branch replaced all three.

### How-to: run the example

`examples/eye/webcam.c` (CMake target `eye_webcam`, built when SDL3 is
found) opens the first camera with SDL3, picks the format nearest
1280 x 720 at 30 fps or more, and draws in a full-screen window.

```sh
build/linux/eye_webcam --lib third_party/onnxruntime/linux_x64/libonnxruntime.so \
    --models third_party/eye_cam/models --ppd 40
```

1. Wait for the counters in the top-left corner to move. `face` must
   grow with `processed`.
2. Push C. Look at each dot until it moves (1.5 s each, 13 dots). The
   result prints; the example keeps a calibration that fitted.
3. Push V. Look at the 9 dots. The validation's error prints, in degrees
   when `--ppd` is set.
4. Push Esc to stop a procedure, and again to quit. The frame counts and
   the stage times print.
5. If the camera is unplugged, the example prints "camera: removed" and
   quits; the tracker has gone LOST (then FAILED, "A camera that is
   gone").

In C, the same steps are `yeye_sdl_camera_sync(&c, cam)` once after
`SDL_OpenCamera()`, `yeye_sdl_camera_event()` for each event (true: the
camera is gone), `yeye_sdl_camera_feed()` for each frame from
`SDL_AcquireCameraFrame()`, and the `yeye_cal` poll loop of "How-to:
calibrate from the frame loop". Include `SDL3/SDL.h` before including
`ysp/eye.h` a second time; the glue is outside the include guard.

### Webcam: results

On 2026-12-14, the Linux desktop (Intel Core i5-14500, Debian 12, kernel
6.11 Liquorix, gcc 12.2), ONNX Runtime 1.32.0 (the release archive),
the models of `tools/vendor_eye_cam.py`. No camera: the inputs are the
saccade.js fixtures and two clips of a face (384 and 768 px wide) that
`tools/vendor_eye_cam.py --test-data` writes.

| Check | Result |
|---|---|
| The eye strip against saccade.js's `crop.ts` | Bit-exact: `tests/eye/cam_crop_diff.mjs` runs `crop.ts` under Node on 600 generated cases (seed 7) and on the fixtures; every pixel equal. Also with `-O3 -march=native -ffp-contract=fast` (the CLAHE code turns contraction off) |
| The ridge against NumPy | Kernel within 2.7e-9 |
| The landmarks against MediaPipe 0.10.21 (`tests/eye/cam_reference.py`) | IMAGE mode: mean 0.00 px, max 0.01 px (the test's bounds: mean 0.01, max 0.05). VIDEO mode (the default, with the filter): mean 0.01 to 0.02 px, max 0.12 to 0.14 px, with 1, 2 and 4 threads (bounds: mean 0.03, max 0.3) |
| The embedding against Python's ONNX Runtime | max 4.98e-10 on 7 strips, `cal_weight` 4.98e-11 (bounds: 1e-6 and 1e-7) |
| Strips from MediaPipe's landmarks against ours | box edges within 1 px; strip mean 0.26 levels; embedding relative difference mean 0.002, max 0.089 |
| The legacy FaceMesh's indices against the Tasks model | Landmarks 0 to 467 lie 0.76 px apart on average (face 384 px wide), against 1.83 px from each point to its nearest other landmark; 79.8 % are nearest their own index. The indices match, as saccade.js's export notes say |
| `test_eye_cam` (unit) | 3356 checks, no runtime, 0.3 s (Release): the strip, the ridge, SHA-256, the face geometry (a box of no width and NaN keypoints refused), the warp (NaN and huge centers), the filter, and the reader's side on a fake clock (13 and 9 targets, the frames each window takes, the wait for the last target, the thresholds, keep and discard, NaN embeddings and weights, the fit on the worker and `YEYE_ERR_BUSY` while it runs, a stall's GAP, a stall seen while it lasts (one count, a "stall" record, `stalled_since`), `yeye_cam_lost`, the mailbox, the histograms, the probe). The feed gate: a close waited 50.0 ms for a feed parked on the claim; about 160,000 feeds raced a close and the last one got `YEYE_ERR_STATE`; an open refused before the load returned at once on a held claim and left it to its holder; a failed load's unload waited 200 ms for the holder. `max_rows` 8193 refused. Affinity, in forked children with taskset-style masks on every thread: the process on {5} keeps {5} (inherited, said in the record); on {2,3} with the opener pinned to 2, the pools get {3}; on {2}, {2}; `desc.cam.cpus` {4} wins; {1000} is refused and the connect fails. The CPU-list parser on a list of over 2,000 characters, a range past 1023, an empty and a malformed list. ONNX Runtime's table faked: a failed call's status released once; GetApi's NULL (a runtime older than 1.16) refused. A worker made by a SCHED_FIFO thread runs SCHED_OTHER (needs an `rtprio` grant; it skips without one) |
| `test_eye_cam_api` | About 1,000 to 1,350 checks (the count follows the frames fed), 34 s, 2 threads: open, the refused arguments, FAILED without models, FAILED with models that are not ONNX ("Failed to load model because protobuf parsing failed"; the error status released, LeakSanitizer clean), the feed's checks, uncalibrated samples, calibration, validation, a discarded result, a stop on a target, the counts, a CAM record per frame, the three models' hashes in TEXT records, the threads under the filter. The opener pinned to CPU 0: 4 threads under the filter, none may run on CPU 0, one `cpus` record. The pools' CPU time 0.71 to 0.82 of the worker's (1 to 6 runs at once; 2.2 with spinning on). A 2 s stall while recording: RUNNING, 1 open, the recording on, 1 GAP. Frames stopped for 1.6 s: `stalled_since` 0.04 s before the stop while no frame comes, cleared by the next frame; 3 GAP and 3 "stall" records in the run. `yeye_cam_lost`: LOST, then FAILED after 1,016 to 1,056 ms (`retry_ns` 1 s), 1 open, the reason in the message. A calibration across a 2 s stall: 13 targets, DONE, result 1, 1 open. The reader held until the worker lost a result (2.4 s under ThreadSanitizer): the loss counted. A feeder thread across a close and a reopen |
| Compile checks | `tests/compile/eye.c` as C99, C11 and C++17; `tests/compile/eye_sdl_camera.c` (the SDL glue); `tests/compile/onnxruntime_abi.cpp` |
| Sanitizers | `setarch -R`. ASan with UBSan and LeakSanitizer: unit, fixtures, node, ort and api clean. ThreadSanitizer: unit clean; api with 2 threads clean with these suppressions: `called_from_lib`, `race`, `mutex` and `thread` for `libonnxruntime.so`, and `mutex` for `libstdc++.so` (10 reports: `std::condition_variable::wait` on ONNX Runtime's threads, its mutex locked in uninstrumented code) and `libc.so.6` (1 report: an ONNX Runtime global unlocked by libc at exit). None on the header's memory |
| Fuzz (`tests/fuzz/eye_cam_fuzz.c`) | 6 targets (the strip, the decode, the geometry, the frame check, the ridge, the resize and CLAHE), 220,000 inputs each under ASan and UBSan, then 50,000 each after each review's fixes, no report. `eye_fuzz` (the core's parsers): 100,000 each, no report |
| Mutants | 101, all through `mutate.py`: 100 killed (`cam-74` and `cam-75` by the time-out), 1 survives as expected: `cam-89` (the locks freed before the unload on a failed thread start; `pthread_create` cannot be made to fail on demand). `cam-69` and `cam-70` are killed by the faked runtime table. The `cam` test's run leaves out the api part (`YSP_EYE_CAM_NO_API`; the `cam_api` mutants run it), so a run takes about 43 s and none reaches the 300 s time-out. Times: 57 `cam_unit` 77 s at `-j 12`; 10 `cam_api` 191 s at `-j 5`; 34 `cam` and `cam_native` 360 s at `-j 5` to `-j 11` |
| Release `ctest -j8` | 143 of 143 passed, 62.7 s, with the runtime, the models, the clips and the references vendored |

Stage times per frame, from `test_eye_cam ort DIR THREADS 30` on the
face clips (2,250 frames a run; the detector runs once per clip in VIDEO
mode), pinned with `taskset` to one thread of separate P-cores, machine
load average 0.4 to 1.6 (other agents' builds started during the 4-thread run):

| Intra-op threads | Detector | Landmarks | Strip | Embedding | A tracked frame (landmarks, strip, embedding; medians) |
|---|---|---|---|---|---|
| 1 | 1.5 ms | 9.8 ms (p95 10.0) | 0.18 ms | 36.1 ms (p95 36.5) | 46.0 ms |
| 2 | 1.5 ms | 7.6 ms (p95 7.8) | 0.18 ms | 19.8 ms (p95 20.1) | 27.6 ms |
| 4 | 1.5 ms | 7.5 ms (p95 9.2) | 0.18 ms | 13.9 ms (p95 17.0) | 21.6 ms |

The detector is only on the first frame and after a loss, so a tracked
frame costs landmarks, strip and embedding. With 1 thread a frame takes
46 ms (`test_eye_cam api`, the worker's total, mean 46.1 ms, p99
47.0 ms): a 30 fps camera loses about 3 frames in 10. With 2 threads it
takes 27.6 ms, inside 33 ms with 5 ms to spare; that is the default. The E-cores were not
measured on a quiet machine.

### Webcam: what a camera run must measure

None of this ran. On the rig, with the example:

1. **The frame rate and the drops.** Run for 5 minutes with a face in
   view. From the printed stats: `fed` divided by the run's time is the
   camera's rate; `dropped` over `fed` is the drop rate; `processed`
   and `faces` must agree within the frames without a face. Run it with
   `--threads 1`, 2 and 4. Repeat with the camera at 60 fps if it has
   that mode.
2. **The latency, as `runLoopback`.** Point the camera at the display.
   Flash a full-screen white field after a dark one at a known flip time
   (`yscr_present()`'s record), and find the first frame whose mean level
   crosses the midpoint. That frame's capture time (`yeye_frame.t_ns`
   after the glue's conversion) minus the flip time is the latency the
   clock does not see; its spread across 100 flashes is the jitter.
   A photodiode on the display gives the display's own lag to subtract.
   The capture time must never come before the flip: if it does, the
   glue's offset or SDL's base is wrong.
3. **A 9-point validation.** After a calibration, run V three times and
   write down `err_mean` and `err_max` in degrees (`--ppd` from the
   display's size and distance). saccade.js's own numbers are the
   comparison; this header claims no accuracy.
4. **The CAM records.** Save the ring and check that the stage times
   match those above for that machine, and that `u32[7]` (drops in all)
   grows as `dropped` does.
5. **An unplug.** Pull the camera's cable while the example runs. SDL's
   `SDL_EVENT_CAMERA_DEVICE_REMOVED` must come, the glue must stop
   feeding (no zombie frame in the CAM records), and the state must go
   LOST, then FAILED with "SDL: the camera was removed". Also cover the
   lens for 2 s (a stall only if the driver stops sending frames; a dark
   frame is a frame).

## Not done

- **A tracker.** None was attached. Every behavior of the link, the
  clock, messages and calibration on a real Host PC is untested; see
  "What a loopback must measure".
- **A Neon or a Pupil Core.** None was attached. The mocks follow the
  vendors' sources and their clients decode the mocks' streams, but the
  clock rate, TCP interleaved, Time Echo's rounding, the BRACKET widths
  on Wi-Fi and the HTTP round trip of a mark are guesses until a device
  run ("What a device run must verify").
- **Windows and macOS.** Compiled nowhere here. CI builds and runs the
  fake test on Windows (MSVC) and macOS; the default DLL folders are from
  SR Research's documentation. The Pupil sockets' Windows path (Winsock)
  is compiled by CI only; the mock runs skip on Windows.
- **Pupil Capture's world camera size.** Core's gaze stays normalized;
  `scene_w` and `scene_h` are 0, because Pupil Remote does not report the
  world camera's resolution.
- **Core's 2D pupil.** Only `diameter_3d` (mm) goes into samples; the 2D
  detector's diameter in eye-image pixels is decoded and not passed on.
- **The MEX binding.** Syntax-checked with gcc against MATLAB R2024a's
  headers only; no MEX build runs on the Linux desktop. CI builds it and
  runs `test_mex_eye.m` in MATLAB and Octave.
- **`ysp/rigfile.h`.** No family `eyelink` yet: a role cannot name a
  tracker in the rig profile.
- **The SDK's thread under an `rtprio` 99 grant or as root.** The
  seccomp filter refused SCHED_RR here (priority 1, under a grant of 50,
  as the fake asks), so the library's own 99 request must fail the same
  way; that was not run with a grant of 99 or as root, because on the
  rig's PDS kernel without RT throttling a busy SCHED_FIFO thread froze the
  machine once (CLAUDE.md). The fallback walk (no seccomp) was run only
  on threads the test made.
- **Windows' priority class.** Whether the Windows library's open changes
  the process's priority class is not known; the helper puts a changed
  class back, unmeasured.
- **Close during a connect** waits for the library's time-out (up to
  3.0 s).
- **A webcam.** None was attached; "Webcam: what a camera run must
  measure" lists the run. No gaze accuracy is claimed.
- **The webcam on Windows and macOS.** The backend and the glue compile
  there in CI only; Media Foundation's and CoreMedia's time stamps go
  through SDL's rebase unmeasured. The Windows load rule (the program's
  folder or `desc.lib_path`, never System32) did not run.
- **The webcam's CI job.** `eye-webcam` in `.github/workflows/ci.yml`
  vendors the runtime, the models and the clips, makes the references and
  runs the ABI check, the Node strip check, the pipeline and the API run.
  Its steps ran here one by one, not as a GitHub job.
- **The reader's CPUs.** A pinned opener's reader stays on the opener's
  CPU (see "CPU affinity"); not measured on the rig.
- **The webcam's pipeline on two threads.** The worker runs the models
  one after another; running the landmarks of frame n + 1 beside the
  embedding of frame n would cut the latency on a machine where one
  thread per model is too slow. Not built.
- **Bindings for the webcam.** `ysp-eye` and `ysp_eye` do not expose
  `yeye_desc.cam`, `yeye_cam_feed()` or `yeye_cam_stats_get()`. A
  binding would need: a `cam` argument to open (a dict or struct of the
  `yeye_cam_desc` fields); a feed that takes a buffer (Python: the buffer
  protocol, so a NumPy array or an OpenCV frame goes in without a copy;
  MEX: a uint8 H x W x 3 array, which is column-major and must be
  transposed to rows or passed with a pitch); the stats as a dict or
  struct; and the runtime and the models found as in C. The frame source
  stays the caller's (OpenCV, PsychoPy, MATLAB's webcam).
