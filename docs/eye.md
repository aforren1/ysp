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
| `load(e)` | yes | the caller of `yeye_open()` | Find and load the vendor library, or take the caller's table. On failure, write `e->err` and return `YEYE_ERR_NOLIB`, `_SYMBOL`, `_STATE` or `_NOT_BUILT`. No allocation. |
| `unload(e)` | yes (EyeLink) | the caller of `yeye_close()` | Release what `load` took. Safe after a failed `load`. |
| `connect(e, info)` | yes | the reader (or `yeye_poll()`'s caller) | Connect and identify: fill `kind`, `eyes`, `rate_hz` (0 when not yet known), `units`, `pupil_unit`, `calibration`, `dummy`, `model`, `lib`. Return `YEYE_OK`, a negative `YEYE_ERR_*` to try again after `retry_ns`, or `YEYE__FATAL` with `e->err` set for FAILED. It may block (EyeLink: up to 2.8 s with no tracker). The core drops the thread to SCHED_OTHER before it and elevates after it. |
| `disconnect(e, recording)` | yes | the reader, or `yeye_close()`'s caller after the reader ended | Stop a recording when `recording` is nonzero, close a file the session opened (`e->file_open`), close the link. Safe when not connected. |
| `alive(e)` | yes | the reader | 1 while the link is up. Polled every 50 ms. 0 makes the state LOST (`YEYE_WHY_DISCONNECTED`). |
| `probe(e, bracket, ...)` | yes | the reader | One clock probe, every `probe_ns` plus 0 to 10 ms while RUNNING, never in `desc.dummy`. With `bracket` nonzero: ask the device for its time and wait at most a bounded time for the reply (EyeLink: spin 5 ms; Core: `max_width_ns`); return `YEYE__PROBE_BRACKET` with the device time and the ysp_rt times before the request and after the reply, or `YEYE__PROBE_TIMEOUT` (the core then asks again only after 1 s). A backend may answer the previous request's pair and send the next request (Neon), so it never waits. Then, when the vendor library has its own estimate of the device clock: `YEYE__PROBE_SDK` with that estimate and the midpoint and width of the two ysp_rt reads around it. |
| `read(e, items, cap)` | yes | the reader | Return at once with at most `cap` items, 0 when none: SAMPLE (raw `x`, `y`, `pupil`, `q`, `ppd` in the backend's units, NaN when invalid; `s.flags` the valid eyes; `tracked` the eyes the tracker sends, for PROXIMITY), EVENT (`control`, `type`, `eye`, `x`, `y`, `value`, `evflags` for `yin_event.mods`, and `dev_ns` the event's own time, not its arrival), GAP (the tracker's own gap mark, `dev_ns` its time). The core maps, clamps, numbers and pushes them. |
| `record(e, on)`, `record_poll(e)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start or stop the recording and return at once; `record_poll` returns 1 in the record mode, 0 out of it. |
| `message(e, text, t_ns, late_ns, dev, flags, sent_ms)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a message about an event at the ysp_rt time `t_ns`, `late_ns` ago. `*dev` holds the core's device time for `t_ns`. A backend that sends a delay puts it (ms) in `sent_ms` and `YEYE_MARK_PREFIX` or `YEYE_MARK_EXECTIME` in `flags`; one that sends the device time itself puts that time in `*dev` and `YEYE_MARK_DEVTIME` in `flags`, so the MARK record holds what the device has. |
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
| One header or one per vendor | One header, `ysp/eye.h`, prefix `yeye_`, with a backend table: EyeLink, Pupil Labs Neon, Pupil Labs Core | The user's decision of 2026-12-13 (devices_spec section 5). The caller's code (samples, events, marks, calibration) is the same for every tracker |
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
| RLIMIT_RTPRIO | On Linux the soft limit goes to 0 around `open_eyelink_connection()` and back after; `desc.keep_rtprio` leaves it | Under an `rtprio` 99 grant the open's SCHED_RR 99 succeeds and the library's own thread inherits it; a busy inherited real-time thread froze the PDS-kernel rig (CLAUDE.md). Dropping the reader to SCHED_OTHER first does not help: the open raises it again. The limit is per process: for the open's duration (0.1 to 1.3 ms in the simulation, up to 2.8 s with no tracker) any thread that raises its priority gets EPERM (`test_rtprio` checks it from inside the fake's open); threads already real-time keep theirs; CAP_SYS_NICE ignores the limit. Another ysp thread that elevates in that window gets what `yrt_thread_elevate()`'s ladder allows without RLIMIT_RTPRIO, and the returned policy says so |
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
| Scheduling | `open_eyelink_connection()` in any mode calls `sched_setscheduler(0, SCHED_RR, 99)`. Under an `rtprio` 50 grant it got EPERM and printed "displayAPI: failed to set process priority to realtime". It then binds UDP port 4000, starts a thread, and sets the calling thread to SCHED_OTHER |
| Output | The library prints to stdout ("displayAPI: ...", "Connection timed out") |
| Simulation (`open_eyelink_connection(1)`) | Opens in 0.1 to 1.2 ms. `eyelink_is_connected()` is -1, the tracker version 0 with an empty string, `eyelink_request_time()` gets no reply, `eyelink_tracker_double_usec()` is -1, `eyelink_data_start()` gives record mode with no samples, `eyelink_eye_available()` 2, `eyelink_cal_result()` 1000, the file calls return 0, `receive_data_file()` returns 0 |
| No tracker at 100.1.1.1 | The connect blocks 2.1 s (`open_eyelink_connection(0)`) to 2.8 s (`eyelink_open()`). `yeye_close()` after 1 s of OPENING waited 1.87 s for it |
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
| RLIMIT_RTPRIO (`test_rtprio` in `test_eye`, needs a hard limit above 0; here 50) | Inside the fake's open: the soft limit 0, and `sched_setscheduler(SCHED_RR, 1)` EPERM; after it: 50 again. `keep_rtprio`: 50 inside, SCHED_RR granted. The real library in `test_eye_sdk` printed "failed to set process priority to realtime" |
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

`tests/mutate/eye.toml`, 56 mutants, the core dumps off (an `LD_PRELOAD`
shim calling `prctl(PR_SET_DUMPABLE, 0)`): 54 killed, 2 survive as
expected.

The EyeLink part, 34 mutants, `-j 2`, 353 s: 33 killed.
`eye-31` (the last calibration's result published over a queued start)
survives as expected: the window is the few microseconds between the
reader's look at the request slot and its publish in the same step, and
no test places a start there on demand. The three newest-slot mutants
(`eye-02` to `eye-04`) are killed by torn copies the two readers find,
which also shows that the readers can see a tear. `eye-13` and `eye-27`
were run again after the tick bias changed their lines: killed. `eye-35`
(RLIMIT_RTPRIO left as it is) is killed by `test_rtprio`; it needs a hard
limit above 0 (here 50), else that test skips and it survives.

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
checks pass, `test_rtprio` too, no report. `eye_pupil_test` the same way:
601 unit checks, then the full mock run (`run_pupil_tests.py`, every
scenario on both transports, 88 s): no report, every comparison equal.
Not run under ThreadSanitizer.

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
- **A Python binding.** None in v0.1.0.
- **`ysp/rigfile.h`.** No family `eyelink` yet: a role cannot name a
  tracker in the rig profile.
- **The SDK's thread under an `rtprio` 99 grant.** The soft limit is 0
  during the open now, so the request fails as it did here under a grant
  of 50. With `keep_rtprio` and a grant of 99 its thread would run
  SCHED_RR 99; that was not run, because on the rig's PDS kernel without
  RT throttling a busy SCHED_FIFO thread froze the machine once
  (CLAUDE.md).
- **Close during a connect** waits for the library's time-out (up to
  2.8 s).
