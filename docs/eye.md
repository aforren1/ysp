# ysp/eye.h

One header for eye trackers, with five backends: SR Research EyeLink,
Pupil Labs Neon, Pupil Labs Core, a webcam (also in a browser, see
[web.md](web.md#inference-in-the-browser)), and a mouse emulation that
needs no device. This is step 6 of `docs/devices_spec.md` section 14.2
(rank 4 of section 14.1). The header's manual is the reference. This page
has the how-to guides, the backend contract and the protocols, the design
by topic, the decisions, the measurements and what is not done.

Where the numbers come from:

- **The Linux desktop**: Debian 12 on an Intel Core i5-14500 (20
  threads), kernel 6.11 Liquorix, gcc 12.2, with libeyelink_core
  2.0.0.548 from SR Research's apt repository and ONNX Runtime 1.32.0.
  Every number names this machine unless it says otherwise.
- **GitHub's runners** (ubuntu-latest, windows-latest, macos-latest): CI
  runs of the tests, named where a number comes from one.

No tracker, Pupil device or camera was attached. Every EyeLink number
comes from a fake libeyelink_core (`tests/adapt/eye_fake_eyelink.h`, "the
fake") or from the real library's simulation mode. Every Pupil number
comes from the mocks in `tests/eye`, which the vendors' own clients
check. Every webcam number comes from recorded clips of a face.

The bindings are `ysp-eye` (Python, `import ysp.eye`) and the MEX
function `ysp_eye` (MATLAB and Octave) ("Bindings", below).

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
2. Use version 2.0 or later. The header uses 35 functions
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
- `yeye_record_start()` also starts a recording on the device: in the
  Companion app on the phone (Neon) or in Pupil Capture (Core). That
  recording stays on the device. Nothing in ysp copies it, the player
  too. To keep it, export it from the Companion app (or Pupil Cloud) or
  from Capture's recordings folder after the session. The samples that
  the stream receives are a separate copy.
- After a LOST the state goes back to RUNNING when the device answers
  again. Start the recording again then, as for EyeLink.
- To accept only one Neon unit, set `d.serial` to its module serial
  (`yeye_info.serial` of an earlier run). If another unit answers at the
  address, at the first connect or after a LOST, the state goes to
  FAILED (`YEYE_WHY_WRONG_DEVICE`) before a sample. EyeLink and Core
  report no serial, so `yeye_open()` refuses `d.serial` on them.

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

Tell the tracker when a target appeared on the display.
Give `yeye_cal_shown()` the flip record's onset of the first frame that
drew the target:

```c
if (c.visible && c.target_seq != drawn) {
    drawn = c.target_seq;
    pending_seq = c.target_seq;           /* drawn in this frame */
}
flip();
if (pending_seq) {
    yeye_cal_shown(&eye, pending_seq, flip_onset_ns());
    pending_seq = 0;
}
```

The webcam then starts the target's capture window `cam.settle_ns`
after that onset, not after the reader's step that put the target up.
EyeLink and the mouse emulation write the onset into the target's
record only. Core and Neon return `YEYE_ERR_NA`. A call for a target
that `yeye_cal_poll()` has moved past returns `YEYE_ERR_STATE`. Each
target the procedure shows gets a `YEYE_REC_CAL_TARGET` record in the
ring (the header's RECORDS section has the layout).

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

For a fixation check before a trial (a region and a hold, a retry on a
break), send the gaze events (`desc.gaze_events`) to a ysp/sig.h graph:
see [sig.md](sig.md), "Check fixation before a trial", and
`examples/eye/trial_fixation_check.c`.

## How-to: run a program without a tracker

The mouse emulation gives the program a tracker that follows a position
you feed. Samples, events, the clock fits, marks, recording and the
calibration all work, so the program does not change when the real
tracker comes back.

1. Open with `YEYE_BACKEND_MOUSE` and the display's size:

   ```c
   yeye_mouse_desc m = { 0 };      /* every realism knob off */
   m.offset_x = 30;                /* a gaze error for the calibration to find */
   d.backend = YEYE_BACKEND_MOUSE;
   d.screen_w = 1920; d.screen_h = 1080;
   d.mouse = &m;                   /* copied at open */
   ```

2. Feed each mouse position with its time. With ysp/screen.h:

   ```c
   if (yscr_event_input(&scr, &ev, &in) && in.kind == YIN_KIND_MOUSE &&
       in.type == YIN_SAMPLE && in.control == YIN_AXIS_POSITION)
       yeye_mouse_feed(&eye, in.x, in.y, in.t, 0);
   ```

   For a blink, feed `YEYE_FEED_BLINK` (x and y may be NaN) until the
   eyes open again; `YEYE_FEED_LOST` is out of view.

3. Run the program as for a tracker. The calibration's targets are where
   the frame loop draws them; the procedure accepts a target when you
   call `yeye_cal_accept()`, so the fixation test of the calibration
   how-to works with the mouse on the target.

On any other backend `yeye_mouse_feed()` returns `YEYE_ERR_NA` and does
nothing, so a program may feed the mouse always. `examples/eye/mouse_gaze.c`
is a whole program: a window, the feed, a calibration and a gaze dot
(`eye_mouse_gaze --sim` runs it headless).

## How-to: run a tracker on the virtual clock

ysp/rt.h's virtual clock ([rt.md](rt.md#virtual-clock-v090)) makes a
`--sim` run a function of its seed. To get the same samples, events and
records in each run:

1. Start the clock before you open the tracker:

   ```c
   if (sim) yrt_virtual_begin(0);
   ```

2. Open in manual mode, with `desc.now` reading the clock:

   ```c
   static int64_t sim_now(void* ctx) { (void)ctx; return yrt_now_ns(); }

   d.manual = true;
   d.now = sim_now;
   ```

3. Call `yeye_wait_running()` once, then `yeye_poll()` once a frame. The
   wait does not move the clock, so the tracker is RUNNING at the same
   virtual time in each run.

`examples/eye/trial_fixation_check.c` does this with the mouse emulation.

Threaded mode (no `desc.manual`) also opens, runs and closes on the
virtual clock, but its samples are stamped when the OS runs the
reader, so a run does not repeat. Use it to try a script's flow only.

## How-to: get the runtime and the models

`ysp/eye.h` does not link ONNX Runtime and contains no model. Fetch them
once:

```sh
uv run --no-project python tools/vendor_eye_cam.py --write
```

The script writes the runtime to `third_party/onnxruntime/<platform>/` and
the three models to `third_party/eye_cam/models/`. It checks the SHA-256
of every download and of every converted model. Nothing it writes is
committed. The models store their weights as float16 and
compute in float32 (13.1 MB in place of 25.9 MB; see "Model storage"
in [Decisions: the webcam](#decisions-the-webcam)). Options:

- `--bundle [PATH]` also writes the three models as one file,
  `third_party/eye_cam/eye_cam_models.zip` by default ("How-to: use the
  model bundle").
- `--embedding fp32` writes the published embedding file in place of the
  float16-storage copy (for example, to compare the two).
- `--web-fp16` also writes `eye_embedding_fp16.onnx` beside the models,
  the embedding as float16 compute for a browser's GPU (`examples/web`,
  [eye_cam_models.md](eye_cam_models.md#the-float16-embedding-for-webgpu)).
  A rig uses the float32-compute files.

| File | Source | License |
|---|---|---|
| `libonnxruntime.so`, `onnxruntime.dll`, `libonnxruntime.dylib` | ONNX Runtime 1.32.0, the release archive for the platform | MIT (Microsoft) |
| `face_detector.onnx`, `face_landmarks.onnx` | MediaPipe `face_landmarker.task` (float16, version 1), converted by `tools/eye_cam_convert.py`; the weights stay float16 behind a `Cast` (`--fp32` gives float32 files) | Apache-2.0 (Google; the model card at huggingface.co/litert-community/MediaPipe-FaceLandmarker) |
| `eye_embedding.onnx` | saccade.js eye-embedding 1.0.0, https://saccade.jspsych.org/models/eye-embedding/1.0.0/eye_embedding.onnx, its weights stored as float16 by `tools/eye_cam_fp16.py --storage` (SHA-256 `46328f2b...518c`, 10,398,528 bytes) | MIT by inclusion, with no statement of its own. The published bytes (SHA-256 `5a1a111e...c73a`, 20,626,568 bytes) are `packages/core/models/eye_embedding.onnx` in the saccade.js repository, whose `LICENSE` is MIT, and the npm package `@saccadejs/core` declares `"license": "MIT"` and ships `models/`. The site's `model.json` and the repository's `releases.json` have no license field, and there is no model card. The training data is not named ("a large collection of webcam images"; `model.json` gives only a W&B run and a checkpoint name). Checked 2026-12-14 |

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
`$YSP_EYE_CAM_MODELS`: a folder, or a bundle file. The runtime must be 1.16 or later (the backend asks
for API version 16; `GetApi(16)` refuses an older library). A later one is
accepted: the `OrtApi` table only grows and keeps every slot, and the
models' operators (opset 17 and the converted MediaPipe models) are older
than 1.16. Only 1.32.0 ran. The version goes into `yeye_info.lib`.

## How-to: use the model bundle

`cam.model_dir` (or `$YSP_EYE_CAM_MODELS`) can name one
bundle file in place of the folder. Copy one file to a rig, and the
manifest in it says which models a run used.

1. Make the bundle:

   ```sh
   uv run --no-project python tools/vendor_eye_cam.py --write --bundle
   ```

   The script writes `third_party/eye_cam/eye_cam_models.zip` (13,069,430
   bytes) and checks its SHA-256. The bytes are the same on each run and
   on Python 3.10 to 3.13. Without `--write`, `--bundle` checks an
   existing file against the pinned hash.
2. Set `cam.model_dir` to the file's path, for example
   `third_party/eye_cam/eye_cam_models.zip`. No field is new.
3. Open and connect as usual. A bundle that fails a check ("The model
   bundle") fails the connect with the reason in `yeye_error()`, for
   example `ysp_eye: the model bundle eye_cam_models.zip:
   eye_embedding.onnx: its SHA-256 is not the manifest's`.

The TEXT records and `yeye_info.model` are the same as from a folder: the
records still name the files `face_detector.onnx`, `face_landmarks.onnx`
and `eye_embedding.onnx`, with the hash of the bytes the runtime got.

## How-to: run the example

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

## How-to: hand in the runtime

`desc.cam.ort_api_base` takes an `OrtApiBase*`. The backend
then uses that table and does not load a library. Use it when ONNX
Runtime is linked into the program, or when the program forwards the
calls to another runtime.

1. Get the base: `OrtGetApiBase()` from a linked runtime, or a table of
   your own whose `GetApi(16)` returns an `OrtApi` with the 19 entries the
   backend calls (`examples/web/ort_web.h` fills the same 19; the other 2
   of the 21 it names, the input and output counts, are not called).
2. Set `cam.ort_api_base` to it before `yeye_open()`. Keep it valid until
   `yeye_close()`. `desc.lib_path` and `$YSP_ONNXRUNTIME_PATH` are not
   read.
3. Open and connect as usual. `yeye_info.lib_path` is
   `(desc.cam.ort_api_base)`; `yeye_info.lib` names the version that the
   table's `GetVersionString` gives.

A base without `GetApi`, or a runtime older than 1.16 (`GetApi(16)`
returns NULL), fails the connect with the reason in `yeye_error()`.

In a browser, `examples/web/ort_web.h` is such a table: it forwards each
call to onnxruntime-web on the page's main thread. The web demo
`webcam.html` uses it ([web.md](web.md#inference-in-the-browser)).

## The backend contract

A backend is a table of functions, `yeye__backend`, and a block of
`YEYE_BACKEND_BYTES` (262144) bytes in the instance, `e->bmem`, for its
state. A new backend adds no field to a public struct, with two
exceptions: a pointer to its own options struct, last in
`yeye_desc` (`desc.mouse`), because knobs for one backend do not belong
in every caller's desc; and the feed's claim and gate, last in
`yeye_tracker` after `bmem` (`feed_claim`, `feed_gate`), because a
feeder on another thread must know whose state `bmem` holds before it
touches it (see "The mouse emulation"). Its internal names start with `yeye__<tag>_`
(EyeLink: `yeye__el_`; Pupil Labs: `yeye__pl_` for the protocols,
`yeye__plb_` for the backend functions; the mouse emulation: `yeye__mb_`).
To add one, add a table beside `yeye__eyelink`, `yeye__pupil_neon`,
`yeye__pupil_core` and `yeye__mouse`, and check the state's size at
compile time, as `yeye__el_fits`, `yeye__pl_fits` and `yeye__mb_fits`
do.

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
| `connect(e, info)` | yes | the connect helper, a short-lived SCHED_OTHER thread (Linux: under the no-real-time filter); no other entry runs meanwhile | Connect and identify: fill `kind`, `eyes`, `rate_hz` (0 when not yet known), `units`, `pupil_unit`, `calibration`, `dummy`, `model`, `lib`. Return `YEYE_OK`, a negative `YEYE_ERR_*` to try again (after `retry_ns` from the try's end, doubling to 8 times), or `YEYE__FATAL` with the reason in `e->conn_err` for FAILED (`e->err` is the caller's text). A failed connect leaves nothing open (EyeLink: `close_eyelink_connection()` after every failed open). It may block (EyeLink: up to 2.8 s with no tracker); the reader and `yeye_poll()` do not wait for it. It may write records. |
| `disconnect(e, recording)` | yes | the reader, or `yeye_close()`'s caller after the reader ended | Stop a recording when `recording` is nonzero, close a file the session opened (`e->file_open`), close the link. Safe when not connected. |
| `alive(e)` | yes | the reader | 1 while the link is up. Polled every 50 ms. 0 makes the state LOST (`YEYE_WHY_DISCONNECTED`). |
| `probe(e, bracket, ...)` | yes | the reader | One clock probe, every `probe_ns` plus 0 to 10 ms while RUNNING, never in `desc.dummy`. With `bracket` nonzero: ask the device for its time and wait at most a bounded time for the reply (EyeLink: spin 5 ms; Core: `max_width_ns`); return `YEYE__PROBE_BRACKET` with the device time and the ysp_rt times before the request and after the reply, or `YEYE__PROBE_TIMEOUT` (the core then asks again only after 1 s). A backend may answer the previous request's pair and send the next request (Neon), so it never waits. Then, when the vendor library has its own estimate of the device clock: `YEYE__PROBE_SDK` with that estimate, the ysp_rt time after the read, and the read's width. The core fits these pairs LATE, so the estimate must never be ahead of the device (EyeLink's is behind by the link's delay). |
| `read(e, items, cap)` | yes | the reader | Return at once with at most `cap` items, 0 when none: SAMPLE (raw `x`, `y`, `pupil`, `q`, `ppd` in the backend's units, NaN when invalid; `s.flags` the valid eyes; `tracked` the eyes the tracker sends, for PROXIMITY), EVENT (`control`, `type`, `eye`, `x`, `y`, `value`, `evflags` for `yin_event.mods`, and `dev_ns` the event's own time, not its arrival), GAP (the tracker's own gap mark, `dev_ns` its time). The core maps, clamps, numbers and pushes them. |
| `record(e, on)`, `record_poll(e)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start or stop the recording and return at once; `record_poll` returns 1 in the record mode, 0 out of it. |
| `message(e, text, t_ns, late_ns, dev, flags, sent_ms)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a message about an event at the ysp_rt time `t_ns`, `late_ns` ago. `*dev` holds the core's device time for `t_ns`. A backend that sends a delay puts it (ms) in `sent_ms` and `YEYE_MARK_PREFIX` or `YEYE_MARK_EXECTIME` in `flags`; one that sends the device time itself puts that time in `*dev` and `YEYE_MARK_DEVTIME` in `flags`, so the MARK record holds what the device has. |
| `command(e, text)`, `command_poll(e, reply, cap)` | no (NULL: `YEYE_ERR_NA`) | the reader | Send a raw command; poll for its answer: `YEYE__PENDING` (1), `YEYE_OK` or `YEYE_ERR_TRACKER`, with the tracker's text in `reply`. |
| `var(e, name)`, `var_poll(e, reply, cap)` | no (NULL: `yeye_eyelink_read()` is `YEYE_ERR_NA`) | the reader | Ask for a variable's value; poll for it: `YEYE__PENDING`, `YEYE_OK` with the value in `reply`, or `YEYE_ERR_TRACKER` (the tracker does not know the name; its text in `reply`). `var` may return `YEYE_ERR_NA` (EyeLink's simulation). A late answer to an earlier request must not count for this one. |
| `mode(e)` | no (NULL: `eyelink_mode` -1) | the reader | The tracker's mode bits for `yeye_stats.eyelink_mode`, read at RUNNING and every 50 ms after. |
| `notify(e, subject, payload, n)` | no (NULL: `yeye_pupil_core_notify()` is `YEYE_ERR_NA`) | the reader | Send a notification whose payload (a msgpack map) already holds the subject; `command_poll` takes the answer. |
| `file(e, op, a, b, bytes)` | no (NULL: `YEYE_ERR_NA`) | the reader | `YEYE_FILE_OPEN` (name `a`), `_CLOSE`, `_RECEIVE` (source `a`, "" for the last file, to the local path `b`; the size in `bytes`). |
| `cal(e, op, arg, x, y)`, `cal_poll(e, c)` | no (NULL: `YEYE_ERR_NA`) | the reader | Start (`arg` the `YEYE_CAL_*` procedure, `x`, `y` the drift target), accept (a target's fixation, or at RESULT the result kept), stop (at RESULT: the result discarded), or send a key (`arg`). `cal_poll` updates `c`: the state, the target in raw units (the core's map is applied by the backend through `yeye__map_point`), `target_seq`, the result, the message and the errors. A backend whose tracker waits for the caller's decision sets RESULT; the core turns it into DONE when the accept returns `YEYE_OK`. One that applies a result by itself sets DONE (Core). |

| `cal_shown(e, seq, onset)` | no (NULL: `yeye_cal_shown()` is `YEYE_ERR_NA`) | the reader | Target `seq`, which the core checked is the current one, appeared at the ysp_rt time `onset`. Return the `YEYE_TGT_*` bits it adds (`MOVED` when the onset moved the capture window, `KEPT` when the window stayed), 0 when the backend only records it (EyeLink, the mouse). |
| `cal_target(e, seq, w0, w1, frames)` | no (NULL: the record has no window) | the reader | The capture window and the frames (samples) of target `seq`, which ended. Return `YEYE__PENDING` while frames for it may still come (the webcam's pipeline), else `YEYE_OK`. |

What the core does, so that no backend repeats it: the lifecycle and its
records, the two fits and their records, the time map with the clamp and
`unc_us`, the stream ring and the newest slot, PROXIMITY and gaze events,
the sink, the mark queue and its records, the request slot, the
publication of the stats under a lock, the reader thread and the connect
helper with its scheduling guard.

## Fields each backend reads

`yeye_open()` refuses a `yeye_desc` field that the chosen backend does not
read, as ysp/parallel.h does. A field dropped in silence misleads:
`dummy` on Neon or Core would connect to the real phone or to Pupil
Capture when the caller asked for a simulation, and a `port` that nothing
reads would name a service that is never used.

| Field | Read by | Refused on | The message says |
|---|---|---|---|
| `dummy` | EyeLink | Neon, Core, the mouse, the webcam | Neon: use `tests/eye/mock_neon.py`; Core: use `tests/eye/mock_pupil_core.py` (give its address and port); the mouse: it is an emulation already; the webcam: feed recorded frames (`yeye_cam_feed()`) |
| `port` (not 0) | Neon, Core | EyeLink, the mouse, the webcam | leave it 0 |

The rig profile gives port 0 for EyeLink, the mouse and the webcam
(`yrig_eye_desc()`), so the player opens these roles.

The mouse and the webcam have no address. They write no `address` TEXT
record at the open, and their `yeye_tracker` address (`addr_buf`, which
the bindings return as `address`) is `""`. `desc.address` on these two is
ignored, not refused: the rig profile gives them `NULL`.

## The model bundle

A bundle is a ZIP archive whose members are stored, not compressed (ZIP
method 0). `ysp/eye.h` then needs no inflater, and the models are already
compressed about as much as deflate can (11.9 MB gzip against 13.1 MB).
The backend takes a path as a bundle when the file's first 4 bytes are a
ZIP local header (`PK\3\4`); otherwise it takes it as a folder.

`tools/vendor_eye_cam.py --bundle` writes these members, in this order:

| Member | Content |
|---|---|
| `manifest.json` | The format, the bundle's name, the embedding variant, the tool that made it, and an entry for each other member |
| `face_detector.onnx`, `face_landmarks.onnx`, `eye_embedding.onnx` | The three models, as the folder has them |
| `LICENSE-MediaPipe.txt`, `LICENSE-saccadejs.txt` | The license texts, fetched at pinned commits and hash-checked |
| `README.txt` | What the bundle is, the changes made to the models, and how to remake it |

Each entry of the manifest's `files` has `name`, `bytes` and `sha256`; a
model also has `role` (`face_detector`, `face_landmarks` or
`eye_embedding`), `model` (for example `eye-embedding@1.0.0+fp16w`), its
`source` (URL, SHA-256, and the archive member and its SHA-256 where the
model came from one), `changes`, `license` and `license_file`. The
backend reads only `format`, and `name`, `bytes`, `sha256` and `role` of
each entry; the rest is for people.

The backend checks, before any byte reaches the runtime:

| Check | Bound or rule |
|---|---|
| The file | At most 256 MB, read whole |
| The archive | An end record at the end, after its comment; one disk; the directory inside the file and before the end record; every directory entry, local header, name and data span inside the bytes read and before the directory. A member that is compressed, encrypted or ZIP64 is refused |
| `manifest.json` | Present; at most 64 KB; `format` is `ysp-eye-cam-models 1`; a `files` array of at most 32 entries |
| Each entry | A name of 1 to 127 characters, `sha256` of 64 hex digits, `bytes` an integer of 0 or more; the member is in the archive with that many bytes and that SHA-256. Every entry is checked, with a role or not |
| The roles | Each of the three named once; other roles and entries without one are checked and not used |

A failed check's message echoes at most 48 characters of a member's
name, so it is never cut at the error buffer's end (GCC's
format-truncation check). The parser is `yeye__zip_find()` and
`yeye__cam_bundle()`, on the core's JSON reader. `tests/fuzz/eye_cam_fuzz.c` target `bundle` feeds it; the
unit test checks each rule, every cut of a valid bundle, and every
single-byte change of one (225 of 1,280 changes still read, as they hit
bytes no check covers).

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
| `notify.<subject>` and a msgpack frame | `Message forwarded.` (`pupil_remote_controller.py`); `yeye_pupil_core_notify()` sends these ("Notifications (Pupil Core)") |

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

## How the header works

### Backends, threads and scheduling

Each instance has one reader thread (or none in manual mode, where
`yeye_poll()` does its work). The reader makes the library calls one at a
time; the frame thread only queues. A connect runs on a short-lived
helper thread, made with explicit SCHED_OTHER attributes and, on Linux,
under a seccomp filter that refuses real-time policies, because
libeyelink_core's open asks for SCHED_RR 99 and starts a thread that
inherits its caller's policy ([The library's behavior](#the-librarys-behavior)).
A failed try waits `retry_ns` from its end, doubling to 8 times.
libeyelink_core is loaded at the first open and never unloaded. The rows
are in [Decisions: threads and scheduling](#decisions-threads-and-scheduling).

### The clock fits

Every backend gives its device time in ns (`dev_ns`). Two fits map it to
the ysp_rt clock and both are logged: BRACKET, from time requests with
the ysp_rt time before the request and after the reply, stamps by
default; SDK, from the vendor library's own estimate of the device clock
(EyeLink), runs beside it as a LATE fit. A CLOCKS record each second
holds their difference, so a loopback run can choose. Each backend
declares the quantum of its replies (`quantum_ns`: whole ms for EyeLink
and Neon) and its default bracket width limit (`width_ns`). `unc_us` is
the fit's evidence, not an error bound. The rows are in
[Decisions: the clock fits](#decisions-the-clock-fits); the numbers in
[The map's error](#the-maps-error).

### Waits and the clock order

A wait, a silence check or a stall check decides from a look at the data
and a clock read. A thread can be stalled between the two. When the
clock is read after the look, the decision uses a clock after the stall
for data that came in it, and a tracker that answered or sent goes
TIMEOUT, LOST or stalled. So every check follows one rule: when a look
finds nothing, read the clock; when the clock is past the limit, look
once more without a wait and decide from that look.

The checks that follow the rule:

| Check | The look after the clock |
|---|---|
| A request's wait (`yeye_command()` and the calls through it), `yeye_wait_running()` | The answer, after the clocks; a request reads them outside the lock |
| EyeLink's command wait on the connect helper (`yeye__wait_poll()`: `desc.eyelink_restore`'s reads, `screen_pixel_coords` and `desc.commands`) | The poll, after the clocks |
| Pupil Core's poll | One more `zconn_next()` with timeout 0 after a timeout that the clock calls silent |
| Pupil Neon's poll, two checks (an empty wait, and a look that found only RTCP or an event) | The next pass waits 0 and drains; SILENT when no gaze came in it |
| The reader's `silent_ns` check | The step's first clock read comes before the backend's read |
| The webcam's stall count | `r_head` and `fed`, then the clock; when the clock says stalled, a second look at `fed` |
| `yeye_newest()` | The real counter every 64 tries, before the look; a late read that meets a write in progress returns `false` |
| The Pupil socket calls: a send, ZMTP READY, an HTTP reply, an RTSP reply | One more send or read with timeout 0 past the deadline; ZMTP READY reads the clock only when it has no bytes in hand |
| The webcam calibration's wait for the last target's frames (phase 2 of `yeye__cam_cal_poll()`) | One more look at the ring past the end; results there end the wait at the next step's poll, once |

Some waits keep their order because they are not deadlines: the face
worker's pacing, the workers' naps, the embedder's wait for `job_full`,
the unload's wait for the feed claim and the feed's try count. The test
seams `YEYE__PL_REAL()`, `YEYE__PL_NOW()`, `YEYE__NEWEST_STALL()` and
`YEYE__NEWEST_COPY()` and `desc.now` stall the code at a clock read, so
the tests send data in the stall. The rows are in
[Decisions: waits and the clock order](#decisions-waits-and-the-clock-order).

### The virtual clock

On ysp/rt.h's virtual clock, `yrt_now_ns()` stands still until the
driver thread waits. Every wait and sleep in the header therefore reads
the real counter, `yrt_real_ns()`, for its end and its pacing, and every
cost reads it too. Samples, events, records and files still read
`desc.now`, else `yrt_now_ns()`. A run in manual mode with `desc.now` on
the virtual clock repeats; a threaded run opens, runs and closes in
bounded real time but does not repeat. The rows are in
[Decisions: the virtual clock](#decisions-the-virtual-clock).

### Text numbers

A full ring refuses a record and counts it, and the next drain puts a
LOSS record first. The LOSS record's place does not say which record was
lost (docs/device.md, "TEXT records"). So each TEXT record carries the
number of its text and its index in that text, as ysp/device.h's TEXT
records do, and a reader sees a lost middle or last piece. The player
joins box texts and eye texts by one rule (docs/player.md, "The tracker's
log"). The connect helper and the reader both write texts, so the number
is an atomic fetch-add. A number repeats after 256 texts, and with two
writers it can come again while its text is still open, so a reader must
key an open text by its number and its what, not by the number alone. In
a loop of two threads that write texts of two records (the Linux desktop),
one thread was held off between a text's two records while the other
started 258 to 488 texts: 6 of 10,000 and 15 to 36 of 5,000 loops quiet
(load average under 1.1), 470 of 3,000 and 1,078 of 6,000 loaded (load
average 6.7). Keyed by the number and the what, the same records join
correctly (0 of 10,000 quiet, 0 of 9,000 loaded). The rows are in
[Decisions: text numbers](#decisions-text-numbers).

### A failed connect's reason

`yeye_tracker.err`, the buffer that `yeye_error()` hands out, has one
writer: the caller's calls. The connect helper writes its reason into
`conn_err`, which the reader takes after the join. The reader keeps the
last failed try's reason in `why`, under the lock, and publishes FAILED
after it. `yeye_error()` gives `why` while the published state is FAILED,
and `yeye_close()` of a FAILED tracker copies `why` into `err`. So a
wait that times out as the tracker fails cannot write its TIMEOUT
message over the reason, and no thread writes the buffer while a caller
reads it. The rows are in
[Decisions: a failed connect's reason](#decisions-a-failed-connects-reason).

### One poll() entry per socket

Neon's poll waits on six slots: for each stream, the control connection,
RTP and RTCP. Over TCP, RTP and RTCP come on the control connection, so
that connection fills three slots. `yeye__pl_wait()` gives `poll()` each
socket once and copies the entry's result to each slot that names it.

macOS needs this. XNU's `poll_nocancel()` (bsd/kern/sys_generic.c,
xnu-12377.1.9) makes a kqueue and registers each entry with `EV_ADD` and
`.udata = i`, the entry's index. `kevent_register()`
(bsd/kern/kern_event.c) finds a knote by socket and filter. For a second
entry with the same socket, it updates that knote's `kn_udata` to the new
index. `poll_callback()` writes `revents` at `fds[kevp->udata]`. Thus only
the last entry of a socket gets `revents`. Neon's drain reads the control
connection on slot 0 only, and over TCP it clears slots 1 and 2. With a
socket in three entries, the connection stayed readable and unread: with
`silent_ns` set, the reader got SILENT, then LOST; with `silent_ns` 0,
the poll found a ready slot on each look and did not return. CI's three
Neon checks of `unit_neon_silence` on macos-latest got
`YEYE__PL_E_SILENT` where a sample came. Linux's `poll()` gives `revents`
to each entry. On macos-latest, ctest skips the mock runs (exit 77), and
the Python tests' Neon runs use UDP. The rows are in
[Decisions: one poll() entry per socket](#decisions-one-poll-entry-per-socket).

### Reading a variable

`yeye_eyelink_read(e, name, reply, cap, timeout_ns)` calls
`eyelink_read_request(name)` and polls `eyelink_read_reply(buf)` on the
reader, as `yeye_command()` polls `eyelink_command_result()`. The
results, the timeout and the request slot are `yeye_command()`'s.

No tracker was attached. What the library does comes from its
disassembly (`objdump -d`) on the Linux desktop; what the tracker
answers comes from SR Research's header and from a third-party client.
Neither is checked on a tracker.

| Question | Found | Source |
|---|---|---|
| The reply's size | `eyelink_read_reply()` takes no size and copies the reply with `strcpy()` from `last_sysvread_message`, a 200-byte buffer (`nm -S`: 0xc8) that the status handler fills with at most 199 characters (`copy_statmsg_text(..., 0xc7, ...)`). The same in 1.7, 1.9 and 2.0. The headers state no bound for this reply: `eye_data.h` has 255 characters for a link message (`IMESSAGE`, `text[260]`) and 420 bytes for a remote-to-remote message (`ELREMBUFSIZE`) | disassembly of the three Linux libraries; `/usr/include/EyeLink` |
| The buffer eye.h gives it | 1024 bytes in the backend's state (`YEYE__EL_REPLY_BUF`), zeroed before each call and cut at its last byte; the caller gets at most `cap` - 1 characters (the request slot holds 255) | five times the measured 200, for a Windows or macOS library, which was not disassembled |
| A late reply | `eyelink_read_request()` sets the reply to NO_REPLY (1000) and keeps the request's serial number; the status handler takes a reply only when its serial number matches. So the answer to a read that timed out does not count for the next read. eye.h also calls `eyelink_read_reply()` once before each request and drops what it gets, for a library that keeps a late reply until it is read (as eye.h does with `eyelink_read_time()`) | disassembly of 2.0 (`eyelink_read_request`, `eyelink_status_proc`); the fake models both libraries (`var_naive`) |
| A reply stays | After a reply, every `eyelink_read_reply()` returns it with OK_RESULT until the next request | disassembly of 2.0 |
| The simulation | `eyelink_read_request()` returns 0 and `eyelink_read_reply()` returns NO_REPLY while `dummy_connected` is set. eye.h returns `YEYE_ERR_NA` at once (a COMMAND record) and does not wait for the timeout | disassembly of 2.0 |
| A name's length | `eyelink_read_request()` refuses a name of 244 bytes or more with its NUL; `yeye_eyelink_read()` takes 1 to 240 characters with no space, no `=` and no control byte | disassembly of 2.0 |
| An unknown name | The tracker answers with the text `Unknown Variable Name`; eye.h gives `YEYE_ERR_TRACKER` with that text | PsychoPy's SR Research plugin (`psychopy_eyetracker_sr_research`, `eyetracker.py`, `read_mode_list`) compares the reply with it; not seen on a tracker |
| The format | `screen_pixel_coords` comes back as `0.000000,0.000000,1023.000000,767.000000`; `sample_rate` as an integer (`1000`) | the example in `eyelink.h` at `eyelink_read_request()`; PsychoPy's plugin parses `sample_rate` with `int()` |

The tracker's mode: `yeye_stats.eyelink_mode` holds
`eyelink_current_mode()` (the `YEYE_EL_MODE_*` bits, which
`tests/compile/eyelink_abi.cpp` checks against `eyelink.h`'s `IN_*_MODE`),
read at each connect and every 50 ms while RUNNING (the reader's
`alive()` check), -1 when not RUNNING and for the other backends. The cost is one library call every 50 ms and one
`int` in `yeye_stats`; the Host PC's operator can change the mode (setup,
camera image, offline), and a program that drives the tracker by commands
needs to see that.

### Save and restore

A tracker keeps its settings after a session: the next program on the
rig starts with this session's `sample_rate`, `screen_pixel_coords` and
others. `desc.eyelink_restore` (up to `YEYE_EYELINK_RESTORE_MAX`, 16,
names of 1 to 63 letters, digits or underscores, one a line, as
`desc.commands` in "Connect commands") names the EyeLink variables to put
back. The first connect reads each one; `yeye_eyelink_saved(e, k, value,
cap)` gives the result; `yeye_close()` writes each value back as
`<name> = <value>` before the link closes.

What a tracker takes back is not checked: no tracker was attached. What
was found, from third-party code and SR Research's headers only:

- `screen_pixel_coords`: readable, and a command
  (`screen_pixel_coords = <left> <top> <right> <bottom>`, "Useful
  EyeLink Commands" in the Programmer's Guide). The guide's section 22.2.2
  says a read gives "a series of numbers in a text string" and parses it
  with `"%f,%f,%f,%f"`; it waits 500 ms for the reply. The write uses
  spaces (above).
- `sample_rate`: readable (PsychoPy's plugin reads it and parses it with
  `int()`), and a command (`sample_rate = 1000`).
- `use_ellipse_fitter`: readable; PsychoPy's plugin compares the reply
  with `0`, but sends `use_ellipse_fitter = YES` and `= NO`. A read can
  give a number where the command takes a word; whether the tracker takes
  `use_ellipse_fitter = 0` is not known.
- `read_mode_list`: readable (PsychoPy's plugin), not a setting. Do not
  name it in `desc.eyelink_restore`.
- An unknown name answers `Unknown Variable Name` (PsychoPy's plugin).

Neither the SDK's headers (`/usr/include/EyeLink`), the EyeLink
Programmer's Guide (2023-05-28) nor the EyeLink 1000 Plus User Manual
installed with it on the Linux desktop lists the readable variables. The
guide says older trackers may refuse a read through a broadcast
connection. A rig run must check each name in
`desc.eyelink_restore`: read it, change it, close, and read it again.

### Connect commands

`desc.commands` holds the settings a program needs on the tracker for the
whole session, one command a line. eye.h sends them at every connect,
after its own commands and before RUNNING. A program that sends them
with `yeye_command()` after RUNNING loses them at a reconnect (a tracker
that restarted, a cable pulled and put back) for the rest of the
session.

A rig profile keeps the list per role: the option `commands` on an
`eyelink` or `pupil_core` role (`ysp/rigfile.h`; docs/device.md,
"Reference: eye tracker and VPixx roles"), and `restore` on an `eyelink`
role.

Pupil Core's `T <s>` sets pupil time. As a connect command it would move
pupil time at each connect; eye.h's clock map starts again at each
connect, so the map stays right, but Capture's recordings would hold
the jump. eye.h does not refuse it.

### Notifications (Pupil Core)

`yeye_pupil_core_notify(e, subject, payload, n, timeout_ns)` sends
Capture a notification through Pupil Remote, as Capture's plugins send them to one
another: for example `start_plugin` with a plugin's `name` and `args`, or
a subject of the caller's own for a custom plugin. The request slot, the
timeout and the COMMAND record are `yeye_command()`'s (`YEYE_CMD_NOTIFY`,
TEXT `notify` the subject, then `reply`).

What Capture does, from its source (pupil-labs/pupil, `pupil_src/shared_modules`,
read on 2026-12-16):

- `network_api/controller/pupil_remote_controller.py`, `__on_recv()`: a
  request of more than one frame goes to the backbone as it came (the
  first frame as the topic, the others as they are), and the reply is
  `Message forwarded.`. Pupil Remote does not decode the payload and does
  not check the topic or a subject.
- `zmq_tools.py`, `Msg_Dispatcher.notify()`: a plugin's notification has
  the topic `notify.` + `notification["subject"]` (`remote_notify.` or
  `delayed_notify.` when the notification asks for it), and the payload is
  `msgpack.packb(notification, use_bin_type=True)`.
- The plugins dispatch on `notification["subject"]`.

This ran against the mock only (`tests/eye/mock_pupil_core.py`, which
copies `__on_recv()`), not Capture. The mock logs, for each notification,
whether its payload decodes to a map whose `subject` is the topic's tail
(`subject_ok`), eye.h's own (`start_plugin`, `calibration.should_start`)
included.

## The mouse emulation

`YEYE_BACKEND_MOUSE` is a tracker without a device: the caller
feeds a position, and the backend makes everything a tracker gives from
it. The header's MOUSE section is the reference. The goal: a program
written against `ysp/eye.h` runs unchanged on it, for development
without a tracker, for the CI runs of an experiment, and for the
analysis code's tests (the knobs make data with known errors).

### The feed gate

A function that another thread calls into a backend's state, as
`yeye_mouse_feed()` does, follows these rules. A second such function
reuses the two fields; it does not add its own.

1. Two fields outside `bmem`, last in `yeye_tracker`: `feed_claim` (an
   `int32_t`, taken with an atomic exchange) and `feed_gate` (a
   `uint32_t`). Its values: 0 closed, 1 open as MOUSE, 2 open as a
   backend without a feed function, 3 open as WEBCAM. A backend with a
   feed function has a value of its own.
2. The caller takes the claim first (64 tries, then `YEYE_ERR_BUSY`),
   then reads the gate. It checks only its own backend's value, and it
   reads nothing else of the instance before the gate has that value
   (`desc.now` too). On any other value it gives the claim back and
   returns: `YEYE_ERR_STATE` for 0, `YEYE_ERR_NA` for any other.
3. The core sets the gate, never the backend's load: `yeye_open()`
   stores `yeye__gate_of(backend)` once the instance is whole, after
   its locks are made (`yeye__lock_init`) and the load has ended. A feed
   function may then take the core's locks.
4. The backend's unload sets the gate to 0, then takes the claim
   (spinning, then 50 us naps, with no time-out) and gives it back. The
   core sets 0 after every unload, and frees the locks only after the
   unload (the close, and an open whose reader thread did not start).
5. `yeye_open()` sets the gate to 0 and clears the instance up to
   `feed_claim`. It never writes the claim and does not wait for it: a
   feeder that holds the claim reads only the gate, which stays 0 until
   the open has made the instance whole, and a feeder that then reads
   its value holds the claim alone, with the open's stores visible (release on the gate, acquire
   on the claim and the gate).
6. The handle is zeroed before its first open (static storage, calloc)
   or was closed. Only then is the claim 0 with no feeder. An open
   cannot tell uninitialized memory from a held claim, so it does not
   try; on a handle that was never zeroed, feeds may return
   `YEYE_ERR_BUSY` forever, and no state is written.
7. The close waits for a feed in progress without a limit (rule 4). A
   `desc.now` that blocks on the closing thread deadlocks the close.

It is a gate, not a generation counter: a feed never compares two
reads, so no count can wrap. Rule 4 makes it sufficient. The claim's
exchanges are in one total order, so a feed that saw 1 under the claim
is done before the unload holds the claim, and any later feed sees 0.
Rule 3 keeps the gate at 1 under no other backend. Rule 5 adds no
second way in: only a feeder that holds the claim reads the gate, and
nothing but the holder clears the claim.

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
is claimed. What ran is in [The webcam against its
references](#the-webcam-against-its-references) and the sections after
it; what a camera run must measure is in "Webcam: what a camera run must
measure".

### The webcam's feed gate

`yeye_cam_feed()`, `yeye_cam_stats_get()` and `yeye_cam_lost()` reach into
the backend's state from the caller's threads, across `yeye_close()` and a
reopen. They follow the rules of "The feed gate" under the mouse
emulation, with the same two fields and the same code shape:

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
reopen on ONNX Runtime. Rejected: an open that holds the claim while it
clears the instance (it failed after 1 s on a claim it could not get); a
WEBCAM load that sets the gate (to 1) itself, before the core makes the
locks; and a feed that checks `e->be` beside the gate.

## Bindings

`ysp-eye` and `ysp_eye` wrap the whole surface except manual mode, a
custom sink, the record ring, `desc.map`, a test clock and
`desc.cam.ort_api_base`. Calls are in
the [Python README](../bindings/python/ysp_eye/README.md) and the
[MEX README](../bindings/mex/README.md#ysp_eye); the decisions, the
measurements and the plan for a share table with ysp-vis are in
[docs/bindings.md](bindings.md#eye-trackers-yspeye-ysp_eye). In short:

- Every time is seconds; `t_ns` and `dev_ns` are the exact ns beside.
- An enum has one spelling ([bindings.md](bindings.md#one-way-enums),
  "One way"). Python: an `enum.IntEnum` or `IntFlag` member in
  (`Tracker(ye.Backend.EYELINK)`; a name or a bare int raises
  `TypeError`) and out (`eye.state is ye.State.RUNNING`). MEX: the
  lower-case name in and out (`'eyelink'`, `'running'`). Both come from
  one table in `ysp_eye_bind.h`. The numeric columns and the event fields
  stay numbers. The Python wheel ships a type stub
  (`ysp-stubs/eye.pyi`); MATLAB gets tab completion from
  `bindings/mex/functionSignatures.json`.
- `newest()` costs about 127 to 201 ns from CPython 3.12 (the C call is
  6.6 ns; [The bindings' newest()](#the-bindings-newest)), so the frame
  loop calls it each frame. MEX has a 1 x 14 row (`'newest_row'`) for the
  frame loop and a struct.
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
- The mouse emulation: `Backend.MOUSE` (MEX `'mouse'`), its knobs as one
  `mouse=` dict (MEX: a `mouse` struct; times in seconds), and
  `mouse_feed(x, y, t, blink=, lost=)` (MEX: `'mouse_feed'`).
- The webcam: `Backend.WEBCAM` (MEX `'webcam'`), the `yeye_cam_desc`
  fields as one `cam=` dict (MEX: a `cam` struct; times in seconds),
  `cam_feed(frame, t, format=)`, `cam_lost(why)` and `cam_stats()`. Python
  takes any buffer of H x W x 3 or 4 `uint8` and copies it in C order, as
  the other bindings do (200 us at 1280 x 720 with the header's copy, the
  Linux desktop). MEX takes H x W x 3 `uint8` RGB and puts it in rows in C
  (0.6 to 0.9 ms at 1280 x 720 in MATLAB R2024a, with the header's copy).
  `ort_api_base` is not bound; the runtime loads by path. The frame source
  stays the caller's. `test_eye_webcam.py` and `test_mex_eye_webcam.m` run
  the face clip of `tools/vendor_eye_cam.py --test-data` and skip without
  it; the `eye-webcam` CI job runs them with it.
- Target onsets: `cal_shown(target_seq, onset)` (MEX: `'cal_shown', h,
  seq, onset`), the onset in seconds on the ysp_rt clock. The
  `YEYE_REC_CAL_TARGET` records are not bound: the bindings do not expose
  the ring.
- Reads (the names of a call that works on one backend start with the
  backend, as in the header): `eyelink_read(name, timeout=1.0)` (MEX:
  `'eyelink_read', h, name, [timeout]`) returns the value as text;
  `stats()` has `eyelink_mode` (an `int` of `YEYE_EL_MODE_*` bits, -1 off
  EyeLink). Save and restore: `Tracker(..., eyelink_restore=[names])` and
  `eyelink_saved()`, a dict of name to value (`None` for a name not read);
  MEX: the open's `eyelink_restore` (a cell of names) and `[values, names]
  = ysp_eye('eyelink_saved', h)`. Notifications:
  `pupil_core_notify(subject, payload=None, timeout=1.0)`, `payload` the
  other keys as msgpack bytes (`msgpack.packb({...}, use_bin_type=True)`);
  MEX: `ysp_eye('pupil_core_notify', h, subject, [payload], [timeout])`,
  `payload` a `uint8` row. Connect commands: `Tracker(...,
  commands=[...])`, `stats()['commands_failed']`; MEX: the open's
  `commands` (a cell), `stats.commands_failed`. The bindings join a list
  into the header's lines and refuse an empty entry or one with a line
  break, which would shift the header's numbering.
- Time-request pauses: `stats()['probe_backoffs']` (MEX:
  `stats.probe_backoffs`), the 1 s pauses after 20 EyeLink time replies in
  a row wider than `max_width_ns`.
- A failed connect's reason: `wait_running()` raises with the reason, and
  `error` (MEX: `'error'`) gives it while the tracker is FAILED, through
  `yeye_error()`. Neither reads the state before `yeye_error()`: the
  header orders the reason, so the bindings need not.
- The last slice: `wait_running()` waits in 50 ms slices and takes the
  GIL back after each. It picks the last slice by the clock before the
  slice: the clock after counts the wait for the GIL, so a thread that
  held the GIL past the wait's end made it return `False` for a tracker
  that ran meanwhile.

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

## What a device run must verify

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

## Webcam: what a camera run must measure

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

## Decisions

Each row names the option, what was measured (with the machine and the
conditions) or why nothing was, and the decision. "The Linux desktop" is
Debian 12 on an Intel Core i5-14500 (20 threads), kernel 6.11 Liquorix,
gcc 12.2, with libeyelink_core 2.0.0.548 from SR Research's apt
repository. "The fake" is `tests/adapt/eye_fake_eyelink.h`, a model of
libeyelink_core and a tracker. No tracker, Pupil device or camera was
attached for any row.

### Decisions: the header and its backends

| Option | Measured | Decision |
|---|---|---|
| One header or one per vendor | Not measured: devices_spec section 5 decided it. The caller's code (samples, events, marks, calibration) is the same for every tracker | One header, `ysp/eye.h`, prefix `yeye_`, with a backend table: EyeLink, Pupil Labs Neon, Pupil Labs Core, the webcam and the mouse emulation |
| Instance type | Not measured: a tracker is not a byte transport; what the device model needs is kept, as `ysp/net.h` did | `yeye_tracker`, beside `ysp/device.h`'s and `ysp/net.h`'s instances, with their lifecycle numbers, record layouts for kinds 1, 2, 3 and 5, roles (`desc.device`) and sink |
| Records | Not measured: one number per header; 12 is `YRT_SRC_DEVICE` | Source `YRT_SRC_EYE` (13; `ysp/rt.h` 0.10.3 or later) |
| Names of one backend's calls | Not measured: a generic name tells the reader of a program that the call works on every tracker. The record values are data, not calls: no program calls them on the wrong tracker, and the log's IDENT record names the backend | A call, desc field, stats field or limit that only one backend uses has the backend in its name: `yeye_mouse_feed()`, `yeye_cam_feed()`, `yeye_eyelink_read()`, `yeye_eyelink_saved()`, `yeye_pupil_core_notify()`, `desc.eyelink_restore`, `yeye_stats.eyelink_mode`, `YEYE_EYELINK_VALUE_MAX`, `YEYE_PUPIL_CORE_NOTIFY_MAX`. Calls that more than one backend takes keep a generic name (`yeye_command()`, `desc.commands`: EyeLink and Core). The COMMAND record's values (`YEYE_CMD_READ`, `_SAVE`, `_RESTORE`, `_NOTIFY`) keep theirs |
| Vendor library | Not measured: devices_spec principle 4; no SDK header in `include/ysp` | Loaded at run time, 35 functions declared from the kit's headers, a table the caller can fill; `tests/compile/eyelink_abi.cpp` checks the declarations, the two structs the backend reads and 18 constants against the kit's headers |
| Vendor library: unload | The Linux desktop, 127.0.0.2 with no tracker: a failed open left the library's thread running, and the unload under it ended the process (SIGSEGV in 2 of 2 runs of `test_eye_sdk_noconnect` without the close after a failed open). `close_eyelink_connection()` waited for its thread (1.3 and 122 ms). An unload gains a session nothing, and any thread or handler a library version leaves would end the process. `ysp/net.h` unloads liblsl at `ynet_lsl_close()`, which the caller calls after every instance closed | Loaded at the first open, never unloaded; every failed open is closed |
| One instance | Not measured: the library keeps one global connection | One EyeLink instance per process (an atomic claim) |
| Default sink | Not measured: as `ysp/device.h` | `yscr_push_input()` when `ysp/screen.h` came first |
| Coordinates | Not measured: the gaze then is in display pixels, and the EDF says so for Data Viewer | `desc.screen_w` and `screen_h` set `screen_pixel_coords` and write `DISPLAY_COORDS` at each connect; `desc.map` for any other mapping |
| Pupil | Not measured: EyeLink's area or diameter is in camera units that depend on the setup | `YEYE_PUPIL_ARBITRARY` for EyeLink |
| The webcam backend | Not measured: its decisions are its own | Its own table: [Decisions: the webcam](#decisions-the-webcam) |

### Decisions: threads and scheduling

| Option | Measured | Decision |
|---|---|---|
| Threads | The Linux desktop, strace: libeyelink_core's open starts its own thread. Not measured otherwise: the kit documents no thread safety, so the calls are serialized (the helper's end is joined before the reader goes on) | One reader per instance; library calls one at a time; each connect on a short-lived helper thread while the reader calls nothing else in the library; the frame thread queues |
| Scheduling | The Linux desktop: libeyelink_core's open asks for SCHED_RR 99 on its calling thread, starts a thread that inherits that thread's policy, and sets the calling thread to SCHED_OTHER ([The library's behavior](#the-librarys-behavior)). In manual mode, where the open runs on the caller, a SCHED_BATCH caller ended SCHED_OTHER and the library's thread SCHED_BATCH, so an elevated frame thread would lose SCHED_FIFO at each connect and hand it to the library | The connect helper is made with explicit SCHED_OTHER attributes, in manual mode too; the reader (explicit SCHED_OTHER at its start) elevates at once. Rejected: dropping the reader to SCHED_OTHER around the connect, which misses manual mode. Rejected: saving and restoring the caller's policy around the open (the library's thread still inherits the caller's, and `yeye_poll()` would still block 2 to 3 s) |
| Real-time guard (Linux) | The Linux desktop, no tracker: RLIMIT_RTPRIO 0 around the open held the process's limit at 0 for 2.2 to 3.0 s each try, with the next try 70 to 80 us after the restore, so no thread could elevate for most of an OPENING; root ignores it. The Liquorix PDS kernel ignores SCHED_RESET_ON_FORK (`sched_getscheduler()` does not report it, and a reset-on-fork thread got SCHED_RR 1). Under an `rtprio` 99 grant or as root, the open's SCHED_RR 99 would succeed and the library's thread would inherit it; a busy inherited real-time thread froze the PDS-kernel rig ([rt.md](rt.md#inherited-policy)) | The helper takes a seccomp filter that makes `sched_setscheduler()` to SCHED_FIFO or SCHED_RR, and any `sched_setattr()`, fail with EPERM; the library's thread inherits it. The filter is per thread, so the frame and audio threads keep their grant, and it holds for root. Without seccomp (`stats.rt_filter` false), a thread the connect started on SCHED_RR or SCHED_FIFO goes back to SCHED_OTHER when the open returns (`stats.demoted`). Rejected: RLIMIT_RTPRIO 0 around the open. Rejected: SCHED_RESET_ON_FORK on the helper, which an unprivileged thread cannot clear |
| Windows priority | Not measured: no Windows run. The library's realtime mode on Windows is a priority class, the whole process's (`begin_realtime_mode()`: "Run as Administrator"; the Linux build prints "failed to set process priority to realtime"). Whether its open changes the class is not known | A process priority class the connect changed is put back (a TEXT record "sched") |
| Retries | The Linux desktop, no tracker: a try takes 2.1 to 3.0 s, so with `retry_ns` from a try's start the next one followed at once | The next try `retry_ns` after the last one ended, doubling at each failure to 8 times `retry_ns` (1, 2, 4, 8 s by default). Rejected: `retry_ns` from a try's start |
| Locks | Not measured: `yeye_mark()` takes the queue's lock from an elevated frame thread or the rt.h worker; the reader holding it at a lower priority would make them wait behind any middle-priority thread. Windows has no priority-inheriting lock; the locks are held for a copy (the stats, the info, the calibration: under 2 KB) | Both instance locks with `PTHREAD_PRIO_INHERIT` where POSIX has it; a critical section on Windows |
| Newest sample | The Linux desktop: 1024 tries without a clock took 0.3 us, shorter than an interrupt, so the bound is a time. Not measured otherwise: every shared word is an atomic access, so it is not a C11 data race (`ysp/net.h` rejected a byte-copy sequence lock for that reason). A write is 8 stores; only a reader thread preempted inside one holds the slot longer than an interrupt, and the frame thread must not spin until it runs again | A sequence lock: 8 relaxed atomic 64-bit words, the count made odd before and even after, a reader that copies between two equal even counts; false after 50 us of tries. No lock in either direction |
| Stream ring | Not measured: as `ysp/net.h` | Single producer, single consumer, 64-byte samples; full refuses the new sample, counts it, and writes one DROP record a second at most |
| Loss | Not measured: a restarted Host PC has a new clock; the test moves the clock 5 s back across a reconnect | LOST ends a recording (RECORD record, reason LOST), closes the link, restarts both fits at the next connect, writes a GAP record |

### Decisions: the clock fits

| Option | Measured | Decision |
|---|---|---|
| Clock | Not measured: devices_spec 10.1 names both. BRACKET's error is one-sided and bounded by what the log shows (the bracket); the SDK's estimate carries the library's own offset, which no one here has measured. The CLOCKS record lets a loopback run choose. Without the quantum, the slope from the hull edge of whole-ms replies could be tens of ppm off and run early past the newest point ([rt.md](rt.md#quantized-replies-v0120)) | Two fits, both logged: BRACKET (`eyelink_request_time()` and `eyelink_read_time()`, spun) stamps by default, with the backend's reply quantum (`quantum_ns`, 1 ms for EyeLink and Neon) as the fit's `quantum_ns`; SDK (`eyelink_tracker_double_usec()`, LATE) beside it; a CLOCKS record each second with their difference |
| SDK fit mode | The Linux desktop, the fake with a lag of 0 to 1 ms: LATE was +30 us from the truth on average. eyelink.h: the estimate "is perturbed by link delays, but will never decrease, but may jump forwards sometimes or 'freeze' for a few milliseconds". It is behind the tracker, never ahead, so the pairs are late ones | LATE (the lower envelope), the pair's host time after the read. Rejected: UNBIASED, after the offset function's "may jiggle by 50 usec or more": it puts the map late by the mean lag |
| Probe period | The Linux desktop, the fake, two runs on a build whose BRACKET fit took no reply quantum ([The map's error](#the-maps-error)): 100 ms left the map late by 95 to 124 us at p99, 20 ms by 41 to 44 us. The reply is whole ms, so more pairs cover its phase sooner. 10 ms was not clearly better (p99 +8 to +26 us, but early by up to 53 us in one run) and doubles the probes' spin | 20 ms plus a random 0 to 10 ms |
| Unanswered time requests | The Linux desktop: each probe spins 5 ms, and at 40 a second the simulation took 16 % of a core. `test_eye` beside 8 busy threads on 4 CPUs, the fake answering in 0.45 ms or less: without the read after the spin, timeouts in 5 of 8 `test_run` calls, up to 5 in one 6 s call, the map 447 us off; with the read, none in 16 calls. A reader preempted between a read that found no reply and its clock read passed the spin's end while the reply came: a timeout, and an answering tracker lost its BRACKET requests for a second. The late pair is at least 5 ms wide: the fit refuses it under the 2 ms default and takes it, honestly bracketed, under a `desc.max_width_ns` of 5 ms or more. Neon's Time Echo has the same race | The next request after 1 s; no probes in the simulation. After the 5 ms spin, EyeLink's probe reads the reply once more, and only a request still without a reply is a timeout. Neon's probe reads the socket once more at its deadline |
| Time replies too wide | The Linux desktop, `test_eye --measure probe_cpu` on the fake, load average under 1.3, 10 s each, four columns: no pause, a pause after 5, after 20, after 40 wide replies. Replies in 4 ms: 14.6, 2.6, 5.8 and 8.2 % of a core. Reads stalled 6 ms: the reader's steps 19.4, 2.8, 7.6 and 11.2 % of the time. Usable pairs a second with 50 % of replies in 4 ms: 16.9, 10.0, 17.4 and 17.3; with 80 %, 6.0, 1.9, 6.3 and 5.9; with 90 %, 3.2, 0.6, 1.9 and 3.2. A pause after 5 costs most narrow pairs on a link of mixed widths. A pause after 20 keeps the pairs of a link up to 80 % wide and cuts the all-wide cost by 60 %. Without a pause, some probes spin up to 5 ms every 20 to 30 ms for no usable pair, on a reader that can run SCHED_FIFO. This occurs when a tracker answers later than `max_width_ns` and before the 5 ms end, or when the reader is preempted in each probe | 20 EyeLink replies in a row wider than `max_width_ns` put the next request 1 s later, as a timeout does. `stats.probe_backoffs` counts these pauses. The first pause of a connection writes a `probe` TEXT record. It gives the limit, the narrowest of the 20 replies and the remedy: a larger `desc.max_width_ns`. A link whose replies take a little more than 2 ms gets a sparse BRACKET map, or none and the SDK map, until `desc.max_width_ns` is raised; the TEXT record and `stats.bracket.rejected` show it |
| Reader sleep | The Linux desktop, the fake at 2 kHz: `yrt_sleep_ns()` spins its last 200 us, and at a 500 us poll that was 39.7 % of a core (20.1 % at a 1 ms poll), against 2.66 to 2.70 % with the sleep chosen ([The reader's cost](#the-readers-cost)) | `yrt_real_sleep_until(yrt_real_ns() + poll_ns, 0)` (ysp/rt.h 0.11.0 or later), no spin: on the real clock the wait `yrt_sleep_until(now + poll_ns, 0)` makes; on the virtual clock it does not wait for the driver |
| Device time | Not measured: one fit and one map for all backends. The wrap is tested (a Host PC up 49.7 days). ysp/input.h asks for the source's unit; us, not the fits' ns, so that the 32 bits outlast a gap in the pairs (ns wrap every 4.3 s, us every 71.6 minutes) | ns for every backend (`dev_ns`); EyeLink's 32-bit ms unwrapped in the backend; `yin_event.ticks` = `(uint32_t)(dev_ns / 1000)`, us, while the fits' CLOCK records count `dev_ns + 2^62` in ns (the header's TIME says how to map an event offline) |
| `unc_us` | The Linux desktop, the fake: without the 1 ms, a map from a few 1 ms replies was 1.02 to 1.07 ms late while it claimed 0.39 ms | BRACKET: the widest bracket plus the spread, plus 1 ms while the map has fewer than 8 points; SDK: the spread |
| Negative device times | The unit test fits pairs across 0 (worst error 0 ns), and the mock's `--timebase -1.5` run crosses 0 with a straight map (host minus device spread 0.19 to 0.20 ms, the same as a positive run; the Linux desktop). Core's pupil time can be negative after `T -5`. A plain cast hands `yrt_fit_add()` a uint64 that falls by 2^64 where the time crosses 0. Any time within 146 years of 0 stays in range (Unix ns are 1.8e18) | The core adds 2^62 to `dev_ns` before a fit and takes it off after |
| BRACKET width limit | Against the Core mock on the Linux desktop, Capture's `t` answered in Python: widths of 20 to 180 us. Each Time Echo pair is wider by up to one `poll_ns` (the reply is taken by a later poll): 0.51 to 0.54 ms on loopback, within Time Echo's own 1 ms resolution. Not measured on a device: no Neon was attached, so 20 ms is sized for Wi-Fi, where round trips of several ms are common, and `yrt_fit`'s 1.3 ms default would refuse most pairs. The fit keeps the least late pair per 200 ms bucket, so a generous limit costs little while narrow pairs come; the refused pairs are counted (`stats.bracket.rejected`). Core is usually on the same host or a wired network. A device run on the rig's network sets the final values (`stats.bracket.width_ns`, "What a device run must verify") | Per backend (`width_ns`), for `desc.max_width_ns` 0: EyeLink 2 ms, Neon 20 ms, Core 5 ms |

### Decisions: waits and the clock order

| Option | Measured | Decision |
|---|---|---|
| A wait's clock order | Not measured: read after the look, a caller stalled between the two reported `YEYE_ERR_TIMEOUT` for an answer that came in the stall. A request that read the clock in the lock also held the reader off the slot during the stall. ysp/device.h and ysp/net.h have the same order in their waits | A request's wait (`yeye_command()` and the others through it), `yeye_wait_running()` and EyeLink's command wait on the connect helper read their clocks before they look for the answer, and a request reads them outside the lock |
| A silence's clock order | The Linux desktop, gcc 12.2 -O2, pinned ([The polls' cost](#the-polls-cost)): Core's poll with a `quiet` flag across the loop cost 1.2 to 1.8 ns a sample, the inline look 0.4 ns. The webcam: `r_head`, the clock, then `fed` only moved the false stall; the fast path costs 13.3 to 13.6 ns a read against 13.3 to 13.5 with the clock after the look. `yeye_newest()` reads the clock every 64 tries: 6.8 ns a call either way. With the clock after the look, a thread stalled between the two decided on a clock after the stall while the data came in it: a sending Capture or phone went LOST, the webcam counted a stall | The silence and stall checks read the clock before the look that decides: Core's and Neon's polls, the reader's `silent_ns` check, the webcam's stall count and `yeye_newest()`. The Pupil socket calls past their deadline make one more send or read that does not wait ([Waits and the clock order](#waits-and-the-clock-order)) |
| The rule | Not measured: a look after the clock read sees what came before that read. The fast path, a look that finds data, reads no extra clock | When a look finds nothing, read the clock. When the clock is past the limit, look once more without a wait and decide from that look |
| Core's poll | The Linux desktop, a scratch bench on loopback, pinned: a `quiet` flag kept across the loop cost 1.2 to 1.8 ns a sample. The inline look costs 0.4 ns, within the noise | After a timeout that the clock calls silent, one more `zconn_next()` with timeout 0. No new variable. Rejected: a `quiet` flag kept across the loop |
| Neon's poll | Not measured: Neon's look is a wait on up to 6 sockets and two drains. One more pass of the loop reuses them | A clock that says silent sets a flag and keeps `last_rx_ns`; the next look waits 0 and drains. SILENT when no gaze came in it |
| The reader | Not measured: a sample that the read took has a later `last_rx_ns`. LOST can come up to one step later: the step's probe and reads, and in manual mode the caller's interval between polls | The silence check takes the step's first clock read, before the backend's read |
| The webcam | The Linux desktop, a scratch bench of 10^7 `yeye__cam_read()` calls, pinned: the fast path reads one clock, 13.3 to 13.6 ns a read against 13.3 to 13.5 with the clock after the look. A result's latency stays not negative (`r_head` before the clock). A moved `fed` is timed by a clock read after the look that saw it. Rejected: `r_head`, the clock, then `fed`, which only moved the false stall: a stall between the clock and the look at `fed`, while frames came, timed them at the old clock, and the next step counted a stall | `r_head` and `fed`, then the clock. When the clock says stalled, a second look at `fed`; a feed it sees is timed by a second clock read |
| `yeye_newest()` | The Linux desktop, pinned: 6.8 ns a call with the clock before the look and with it after. The clock stays off the fast path | The real counter every 64 tries, before the look; a look after a late read that finds a write in progress, or a count that moved during its copy, returns `false` |
| The socket calls | Not measured: the same rule as the waits. ZMTP READY reads the clock only when it has no bytes in hand | Past the deadline, one more send or read with timeout 0 |
| Not changed | Not measured: each already decides from a look after its clock read, or decides nothing | `zconn_next()` reads the clock before its timed read; the connect is one timed wait; the polls' deadlines are the timed wait's own; the restore's `record_poll()` wait, whose outcome no code reads |
| The webcam calibration's wait for the last target's frames | Not measured: a reader stalled between its read (`yeye__read_all()`) and the poll's clock read ended the wait without the frames that the worker put in the ring in the stall. A result read after the end counts for no target, so the last target lost those rows. One step only (the flag `late` in the procedure): a worker that puts a result in the ring between each read and poll cannot hold the procedure in phase 2 | Past its end (a frame captured after the last window, or 1 s after the window), one more look at the ring; when it holds results the wait ends one step later, at the next step's poll, after that step's read took them; once |
| The face worker's pacing (two workers): it takes a frame when the embedder is free about when the frame's strip is ready | Not measured: it is not a deadline, and a stall cannot make the worker take a frame early. While `job_full` is 0 only the worker can start the embedder, so in a stall `emb_free_us` can only change from the current embedding's estimate to its end. A stale estimate or an early clock read makes the worker wait one more 500 us nap | Not changed: it loads `job_full`, then compares `emb_free_us` with the real clock (the two operands in either order) |
| The workers' naps, the embedder's wait for `job_full`, the unload's wait for the feed claim, the feed's try count | Not measured: no deadline | Not changed: a look, then a nap or a count; no clock |
| EyeLink's command wait on the connect helper (`yeye__wait_poll()`: `desc.eyelink_restore`'s reads, `screen_pixel_coords` and `desc.commands`) | Not measured: the order was already right; `test_cmd_wait_order` holds it (`eye-148`) | The clocks, then the poll |

### Decisions: the virtual clock

| Option | Measured | Decision |
|---|---|---|
| Waits on the virtual clock | The Linux desktop: on ysp/rt.h's virtual clock `yrt_now_ns()` stands still until the driver thread waits, so a driver that spins in one of these waits never reaches its end: `test_virtual_clock` hung in `yeye_wait_running()` on a connect that never completed, and a send to a peer that reads nothing retried its OS wait forever. `yrt_real_ns()` is the same counter on the real clock ([rt.md](rt.md#virtual-clock-v090), "Costs read the real clock") | A wait with `desc.now` set gives up on a clock that does not move after its time on `yrt_real_ns()`, not `yrt_now_ns()`: `yeye_wait_running()`, a request's wait, EyeLink's command wait and time probe. `yeye_newest()`'s 50 us and the Pupil backends' socket deadlines read it too |
| Sleeps on the virtual clock | The Linux desktop, a scratch driver on the fake, threaded and manual without `desc.now`: a sleep that waited for the driver to move the clock made a `yeye_close()` on the driver wait forever while the reader or the connect helper slept (3 of 3 runs each). A sleep on the driver jumped the clock, so `yeye_wait_running()` without `desc.now` ran its time out in no real time, before the connect ended. On the real clock the three `trial_fixation_check --sim` lines of CI wrote the same CSV bytes with either sleep (3 runs each). A sleep is pacing, not a time that a record holds: samples, events, records and files still read `desc.now`, else `yrt_now_ns()` | Every sleep of the header (`yeye__nap()`: the reader, the connect helper, the webcam's workers, a feed's close, the naps of the waits) is ysp/rt.h's wait on the real counter, `yrt_real_sleep_until()` (ysp/rt.h 0.11.0 or later). Without `desc.now` every wait also gives up after its time on `yrt_real_ns()`, and so does EyeLink's time probe. A wait in this header does not move the virtual clock. On the real clock the wait is the one `yrt_sleep_until()` makes |
| A `desc.now` that does not move: end the wait at two equal reads | CI's MinGW and MSVC builds, `test_cal_race`: Windows' clock steps 100 ns, so two quick reads of a clock that moves can match, and with that rule the open's wait failed at once | Rejected. The real counter, `yrt_real_ns()`, ends the wait after its time |
| The sleep's call | Not measured: only the translation unit that holds ysp/rt.h's implementation can reach the internal wait. The public call makes the same wait on either clock | `yrt_real_sleep_until()`, ysp/rt.h's public wait on the real counter. Rejected: ysp/rt.h's internal wait |
| Threaded mode on the virtual clock | Not measured as a cost: each mode opens, runs and closes in bounded real time (`test_virtual_clock`), so no mode hangs. The stamps depend on when the OS runs the reader, so a threaded run does not repeat: the how-to says to use manual mode with `desc.now` for a run that must repeat. Refusing threaded mode would also refuse a script that opens the tracker from a rig profile (`yrig_eye_desc()` gives a threaded desc) and tries its flow on `--sim` | Runs; not refused. The reader steps on its real `poll_ns` sleeps and stamps with the virtual time it reads then. A retry after a failed connect waits for the driver to move the clock |
| Costs on the virtual clock | The Linux desktop, a scratch driver with the runtime and the models on the virtual clock, the face clip, 75 frames, load average 2 to 4: every stage above 0 (landmarks 14.0 ms, strip 0.26 ms, embedding 40.2 ms mean); read on the virtual clock, the detector, landmarks and strip read 0 and the wait, total and queue whole 40 ms steps of the driver's clock. Between the driver's waits the virtual clock stands still, so a cost read on it is 0 ([rt.md](rt.md#virtual-clock-v090), "Costs read the real clock") | `yeye_stats.busy_ns`, the webcam's stage times (`yeye_cam_stats`, the CAM records), its fit time (the RESULT message) and its workers' pacing read `yrt_real_ns()`. A frame fed without a capture time takes `desc.now`, else `yrt_now_ns()` |

### Decisions: marks and commands

| Option | Measured | Decision |
|---|---|---|
| Marks | Not measured: EyeLink stamps a message at its arrival. Which sign exectime takes is not documented beyond one example in the kit's header, so the text form is the default: Data Viewer reads it, and the MARK record keeps the exact time either way | A queue of 32 under a short lock (priority inheritance on POSIX); held until their time; sent in order; the delay as a leading `<ms> ` (Data Viewer's convention) by default, or as `eyelink_send_message_ex()`'s exectime; a MARK record with the tracker's time of the event |
| A mark that starts with a number | Not measured: Data Viewer takes a message's leading number for its delay | Sent with a `0 ` prefix (`12 apples` as `0 12 apples`) |
| Mark length | Not measured: the library trims a message past 243 characters (core_expt.h); the longest prefix is 11 (`2147483647 `) | 240 characters; EyeLink 232 (`YEYE_ERR_ARG` past it) |
| A text for the tracker: joined from parts | Not measured: a text cut to fit is another command. GCC 15 and 16 report `-Wformat-truncation` on the `snprintf()` where they cannot see the callers' length checks, and the build uses `-Werror` | `memcpy`, and a refusal (-1) when the parts do not fit. The callers refuse the command. Rejected: `snprintf()` |
| Requests | Not measured: the frame thread must not wait on the library; one slot is enough for a session's sequence | One slot: commands, reads and notifications, recording, files, calibration start and stop. Timeout 0 queues and returns; `YEYE_ERR_BUSY` while one runs |
| The state after a request | CI, Linux `nothreads-cxx`: published only at the step's end, after the caller could return, `yeye_record_state()` right after a start that returned `YEYE_OK` gave STARTING. The Linux desktop, hot cache, -O2: the extra copy is 1,108 bytes, 61 ns, once per request | The reader publishes `yeye_stats`, `yeye_info` and `yeye_cal` in the lock that ends the request, before the caller can see the result, and again at the end of the step |

### Decisions: calibration

| Option | Measured | Decision |
|---|---|---|
| Calibration | Not measured: `do_tracker_setup()` blocks in its own loop and draws through a graphics hook. The caller draws (devices_spec section 13) | The library's low-level calls (`eyelink_start_setup`, `eyelink_target_check`, `eyelink_accept_trigger`, `eyelink_cal_result`, `eyelink_driftcorr_start`), not `do_tracker_setup()` |
| The procedure's end | Not measured on a tracker: `eyelink_cal_result()` reports the end of the procedure, not an acceptance: the tracker then waits at its result screen, Enter accepts and Escape discards (EyeLink 1000 Plus manual, pp. 52 and 100), and going off line or starting a recording may leave the old calibration in use | `YEYE_CAL_RESULT` with the result, the message and the errors; the caller keeps it (`yeye_cal_accept()`: Enter at the result screen, or `eyelink_apply_driftcorr()` for a drift check; DONE) or discards it (`yeye_cal_stop()`: Escape, then off line; ABORTED with the numbers kept). Results 0 (OK) and 1 (poor) go to RESULT, 27 to ABORTED, others to FAILED. A CAL record at RESULT and at the end (`i32[4]` the state). Rejected: calling the end DONE and applying every drift check that passed |
| Drift target | Not measured: the map goes from the tracker's coordinates to the caller's and has no inverse; with `desc.screen_w` set the two are the same display pixels | In the tracker's coordinates, not through `desc.map` |
| Target onsets | Not measured: the reader puts a target up at its step; the display shows it one or two frames later, more when a frame drops. Only the caller knows the flip. EyeLink sends no message for it: the tracker takes no display time, and whether a message during setup reaches the EDF is not known | `yeye_cal_shown(e, target_seq, onset_ns)`: queued, as an accept is; the reader gives it to the backend. The webcam moves its capture window; EyeLink and the mouse record it; Core and Neon `YEYE_ERR_NA` (they draw their own targets or have none) |
| A stale onset | Not measured: an onset for the wrong target would move the wrong window. The call cannot see the reader's state between its check and the reader's step, so the reader checks again. The 1 s bound is a sanity check against a wrong clock, not a measured limit | Refused twice. The call returns `YEYE_ERR_STATE` when the published `yeye_cal` does not show that target now. The reader ignores, with a TEXT record "shown", a call whose target moved on before it took it, a second onset for a target (the first wins), an onset before the reader put the target up, and one more than 1 s after the reader's time |
| Target records | Not measured: one record per target, so an analysis sees which frames each target took. The webcam's frames come 30 to 100 ms after their capture times, so a record at the target change would not have them. The record's time is the write time: the 40-byte payload has no room for the time the reader put the target up | `YEYE_REC_CAL_TARGET` (41), one per target, written when the target ended and its frames are in: the onset, the capture window, the position, `target_seq`, the frames, `YEYE_TGT_*` flags and the procedure in `u16[19]`'s top 4 bits. A queue of 16 holds targets whose frames are in flight; when it is full the oldest is written with `YEYE_TGT_PARTIAL`. A stop, a loss, a new procedure or `yeye_close()` ends the current target with `YEYE_TGT_CUT` and writes every queued target at once |
| The calibration's snapshot at a start | The Linux desktop, `test_cal_race` (150 starts, each at a random 0 to 2 ms, the reader's clock 200 us a read): with the snapshot in a lock section of its own, 14 to 16 of 150 starts showed the last procedure's end, as a publish between the two put it back over the start | STARTING written in the request slot's lock, the reader's publish skips it while that request waits |

### Decisions: text numbers

| Option | Measured | Decision |
|---|---|---|
| TEXT records | The Linux desktop, `test_eye`: two threads at once (3,000 texts each) took each number once. Not measured: the cost; a TEXT record never comes per sample. A full ring refuses a record, and the LOSS record's place does not say which one; with the numbers a reader sees a lost middle or last piece. The connect helper and the reader both write texts, so the number is atomic ([Text numbers](#text-numbers)) | ysp/device.h's TEXT layout: the text's number (an atomic fetch-add, from 0 at the open, modulo 256) and the record's index in its last two bytes; 36 minus the what's length characters a record; a full record continues the text, a shorter one ends it |
| The layout | Not measured: the header says that kinds 1, 2 and 3 have device.h's layouts. One reader rule serves both: the player joins box texts and eye texts the same way | ysp/device.h's TEXT: the string and its NUL in `u.text[0]` to `[37]`; `u.bytes[YEYE_TEXT_NO]` (38) the text's number, the instance's count of texts since `yeye_open()`, modulo 256, from 0; `u.bytes[YEYE_TEXT_PIECE]` (39) the record's index in its text, from 0 |
| The room | Not measured: two payload bytes are the smallest change: every header field of the record is in use. A `desc.lib_path` of 259 characters takes 9 `path` records, not 8 | 36 minus the what's length characters a record: `cmd`, `lib` and `cal` 33, `read`, `path` and `mark` 32, `reply` and `model` 31, `connect` 29, `no eye events` 23. Rejected: 38 minus the what's length, at most 34, which runs into the two bytes |
| The end | Not measured: without an empty record, a reader could not tell a text whose last record was lost from a whole one. A flag bit in the index byte would save the empty record, but device.h's readers take the short record as the end, and one rule for both is simpler than a record saved now and then | A full record continues the text and a shorter one ends it, so a text whose length is a multiple of the room gets an empty last record |
| Which threads | The Linux desktop, `test_eye`: two threads at once (3,000 texts each), each number once. The connect helper writes `model`, `cpus` (the webcam) and `connect` (Pupil) while the reader runs. device.h has one text writer at a time and a plain byte; here two writers could take one number | `yeye_open()`, the reader (or the `yeye_poll()` caller), the connect helper and `yeye_close()` write texts. The number is an atomic fetch-add on `yeye_tracker.text_no` |
| The order | Not measured: a writer takes its number, then pushes. A reader joins records by number, not by place, and does not count a skipped number as lost until it is far behind (the player: 128 numbers, or the end) | Two texts can interleave in the ring, and a higher number can come before a lower one |
| `mark` texts | Not measured: they come from the reader's mark queue, as the other texts do; a mark's text of 240 characters takes 8 records, and its numbers show a lost one | Numbered as every text |
| 8 bits each | Not measured: the longest texts are `path` (`desc.lib_path`, 259 characters) and `failed` and `error` (255): 9 records each. A number repeats after 256 texts. The player counts 128 or more texts lost in a row wrong | Enough; a text past 256 records is cut so that its 256th record is short and ends it, and the index never wraps |
| The cost | Not measured: a TEXT record comes at an open, a connect, a command, a mark, a loss or a refusal, beside a library call or a ring push, never per sample | Not measured |
| The text number's place | GCC 12.2, x86-64: `text_no` sits in a padding hole before `q`, so `yeye_tracker` did not grow for it | In padding |

### Decisions: a failed connect's reason

| Option | Measured | Decision |
|---|---|---|
| Who writes `yeye_error()`'s buffer | ThreadSanitizer on the Linux desktop reported the reader's look at `err` (its FATAL path) against the caller's TIMEOUT message ([ThreadSanitizer](#threadsanitizer)); the helper also wrote `err` without the lock while the caller wrote it, and a wait's TIMEOUT message went over the reason. Not measured otherwise: ysp/device.h's way (the reader writes `err` under the lock with FAILED) leaves a reader write to the buffer that `yeye_error()` hands out. A copy in `yeye_state()` or `yeye_poll()` made a state read a writer ([A failed connect's reason](#a-failed-connects-reason)) | The caller's calls only. The connect helper writes `conn_err`; the reader keeps a failed try's reason in `why`, under the lock; `yeye_error()` gives `why` while the published state is FAILED, and `yeye_close()` copies it. Rejected: ysp/device.h's way. Rejected: a copy in `yeye_state()` or `yeye_poll()` |
| Who writes `err` | Not measured: `yeye_error()` hands out the buffer, so a write by another thread can be a data race with any read. With one writer, a caller that makes its calls on one thread reads it without a race | The caller's calls only. The helper writes `conn_err` (taken by the reader after the join, as `conn_rc`); the reader keeps the last failed try's reason in `why`, under the lock |
| Getting the reason | Not measured: the bindings, `examples/web/webcam_gaze.c` and the Pupil tests read `yeye_error()` after `yeye_state()` gives FAILED, with no wait. `why` is safe to hand out: the reader writes it under the lock and never once FAILED is published; FAILED ends the tries, and only the next open's memset clears it. A program that polls `yeye_state()` to FAILED, closes, then logs `yeye_error()` gets the reason from the close's copy. Rejected: a wait that copies `why` into `err`: with no wait before the close, `yeye_error()` gave the last call's message or an empty string. The close copies on the caller's thread after the reader ended, so the copy needs no lock. Rejected: a copy of `why` into `err` in `yeye_state()` and `yeye_poll()`: that made a state read a writer of `err`, which raced a caller on another thread | `yeye_error()` takes the lock and gives `why` while the published state is FAILED, else `err`. `yeye_close()` of a FAILED tracker copies `why` into `err`, so the reason stays after the close, whatever call came last |
| The limit | Not measured: one rule, no change to the 30 or so places that write `err`. The return code still names the refusal. On a FAILED tracker the reason is the message a caller needs; a refused argument shows again once the tracker is open | While FAILED, a later call's own message does not show: a request the reader refuses (`YEYE_ERR_STATE`) and a call refused at once (`YEYE_ERR_ARG`, "a command is 1 to 240 characters") give the reason |
| The wait's look and message | Not measured: a wait cannot name a state other than the one it returns | In one hold of the lock; the published state decides. A wait whose deadline passes as the tracker fails returns `YEYE_ERR_STATE` with the reason when FAILED is published before its look, else `YEYE_ERR_TIMEOUT` (ysp/device.h: `YDEV_ERR_STATE`) |
| The TIMEOUT message | Not measured: the reader does not put a retry's reason in `err`. A successful connect clears it, so a later LOST does not name an older cause. Without it, a webcam worker's error reached only an "error" TEXT record | Adds the last failed try's reason, when the try gave one: "not running within the wait (state opening): no memory for the webcam's models"; in LOST also a webcam worker's error, which made the loss |
| The "failed" TEXT record | Not measured: a record of what `err` held would log a wait's TIMEOUT message too | `why`, the reason of this try |
| A FAILED snapshot | Not measured: `why` is written under the lock before the state is published. A wait in between sees OPENING and names the reason in its TIMEOUT message | The reader publishes the whole snapshot at the end of its step |
| The layout | The Linux desktop, GCC 12.2.0, x86-64, `-std=c11`, the default build, a compile-only `sizeof` probe of the current header: `yeye_tracker` is 396,520 bytes, of which `conn_err` and `why` are 512. Not measured otherwise: two writers into one buffer is the race | `conn_err[256]`, `why[256]` |
| Requests | Not measured: a request refused with `YEYE_ERR_STATE` on a FAILED tracker gives "not in a state for this call", and a wait after it would keep that message | Their messages unchanged; while FAILED, `yeye_error()` gives the reason in their place (the limit above) |
| ysp/device.h's way | Not measured: it fixes the stale message, but the reader still writes the buffer that `yeye_error()` hands out, so a caller's read without the lock can race that write. eye.h also has a second writer, the connect helper, with the webcam's many messages; a buffer of the helper's own and a reason the reader keeps apart make `err` one thread's | Not taken. device.h's reader writes `err` under the lock in the same hold as the published FAILED, and `ydev__wait_fail()` decides by the published state |

### Decisions: one poll() entry per socket

| Option | Measured | Decision |
|---|---|---|
| `poll()` with one socket in two slots | The Linux desktop, the wait alone, 10^6 calls, pinned: one slot 103.8 to 105.2 ns against 102.0 to 103.7 with one entry per slot; one socket in three slots 106.0 to 107.7 ns against 123.3 to 124.8. CI, macos-latest: XNU's `poll()` gives `revents` only to the last entry of a socket, so Neon over TCP (RTP and RTCP on the control connection) read nothing ([One poll() entry per socket](#one-poll-entry-per-socket)) | `yeye__pl_wait()` gives `poll()` each socket once and copies its result to every slot that names it |
| Where | Not measured: every caller gets the fix, and the drains keep their slots. A slot map in Neon's poll alone would leave the next caller with the same trap | In `yeye__pl_wait()`: each socket once to `poll()`, the entry's result copied to each slot that names it |
| The cost | The Linux desktop, gcc 12.2 -O2, the wait alone (10^6 calls, timeout 0, a readable socket, `taskset -c 2`, 3 runs each, interleaved): one slot 103.8 to 105.2 ns against 102.0 to 103.7 with a `poll()` entry per slot; three sockets 124.4 to 125.7 against 120.1 to 122.0; one socket in three slots (Neon over TCP) 106.0 to 107.7 against 123.3 to 124.8. Neon's poll per sample: no change ([The polls' cost](#the-polls-cost)) | A search of the entries before each slot: at most 28 comparisons for 8 slots, with no allocation |
| The return value | Not measured: Linux's `poll()` counts the slots. No caller uses the count's size: they compare it with 0 (`> 0`, `== 0`, `!= 0`, `< 0`) | The number of ready slots, not of `poll()` entries |
| The test | Not measured: the CI failure then shows on Linux. With a wait that gives a socket once per slot, `unit_wait_dups` and the three Neon checks fail, and the live run's TCP streams read 0 samples | A test-only seam `YEYE__PL_POLL`. `eye_pupil_test` puts macOS's rule there on every platform: after the real `poll()`, an entry with a later entry for the same socket and events gets `revents` 0, and the test counts such entries |
| Other headers | Not measured: ysp/screen.h's `poll()` sets (the X connection and a pipe; the stop pipe, inotify and each evdev node), ysp/serial.h's (the port and the wake pipe), and the `WaitForMultipleObjects()` sets in ysp/rt.h, ysp/screen.h and ysp/serial.h each hold distinct descriptors or handles. `select()` sets are bitmaps, where a socket cannot be twice | No change |

### Decisions: Pupil Labs

| Option | Measured | Decision |
|---|---|---|
| Pupil transports | Not measured: Capture uses plain TCP with the NULL mechanism only, so the subset is small (greeting, READY, PING and PONG, frames). Nothing to install or find on three platforms, and the framing is in C that the fuzz target reaches. The Core mock is real libzmq 4.3 through pyzmq, so every Core run tests the subset against libzmq. Cost: no ZMTP 3.1 commands and no heartbeats; a broken link is LOST and the core connects again | Core: ZMTP 3.0 written here (REQ to Pupil Remote, SUB and PUB on the backbone), not libzmq loaded at run time. Neon: HTTP/1.1, RTSP, RTP and RTCP, Time Echo, written here |
| Neon RTP | Not measured: UDP is the path known to work. TCP passes firewalls and loses nothing, but retransmission on Wi-Fi delays samples, and it is not known if the app accepts it | UDP by default, as the official client; TCP interleaved with `desc.neon_tcp` |
| Online events | Not measured: Capture's online detectors are approximations (a fixation's start moves with its window; Pupil Player's offline detector finds other ones). `mods` is unused for eye events, so the flag needs no layout change | `YEYE_EV_ONLINE` (0x0001) in `yin_event.mods` of Core's fixations and blinks |
| Core fixations | Not measured: Capture sends one fixation many times (one message per world frame, same id). The first id seen may have begun before the subscription: its PRESS is its first update seen | PRESS at an id's first update, RELEASE at the latest start plus duration, when a new id comes or the gaze passes the end by 250 ms |
| Units and slots | Not measured: the gaze keeps the device's own coordinates (as EyeLink's): a scene camera has no fixed relation to the display, and `desc.map` is where one goes. Core's monocular gaze between binocular gaze is not a lost eye, so it must not make PROXIMITY events | Neon: SCENE_PX, `scene_w` and `scene_h` 1600 x 1200; the binocular point in both slots, the 17-byte format's monocular points each in its own; both eyes valid while worn. Core: SCENE_NORM; eye0 (the right eye) in slot 1; `tracked` only the slots a datum fills |
| Pupil marks | The mocks on the Linux desktop: the time in the mock's log equals the MARK record's. Not measured otherwise: neither device places a message by an arrival time and a delay. The time comes from the BRACKET map, else from the newest pair at slope 1; Core with neither refuses the mark (Capture would stamp nothing) | The device time goes with the mark: Neon's event at the phone's Unix ns, Core's annotation at pupil time; MARK has `YEYE_MARK_DEVTIME` and that time |
| Neon Time Echo | Not measured: a synchronous probe would hold the reader for a Wi-Fi round trip (up to 20 ms) 40 times a second. The cost is a pair wider by up to one `poll_ns` | Asynchronous: `probe()` sends a request; a later `read()` takes the reply; the next `probe()` returns the pair. At its deadline the probe reads the socket once more before it calls the request a timeout |
| Core probe | Not measured: Pupil Remote is REQ and REP: no second request before the reply. A wider reply would be refused by the fit anyway | Synchronous, at most `max_width_ns`; a timeout opens a new REQ socket |
| Silence | Not measured: a frozen phone or Capture keeps the TCP link up; the core's own check runs only while recording, and Pupil devices send data without a recording | The Pupil transports report no data for `silent_ns` as an error, which `alive()` turns into LOST |
| Core calibration | Not measured: Capture draws its targets on its own screen; the reader follows its notifications so `yeye_cal_poll()` works the same. Capture announces no validation result (it logs the accuracy), so validation is DONE at `validation.stopped` | Capture's own: `should_start` notifications out, `started`, `successful`, `failed` (with the reason) and `stopped` in |
| Blocking HTTP | Not measured: they are rare (a mark per trial event, two recording calls). An asynchronous HTTP client would add a state machine for no measured need. A device run must measure the round trip; if it costs samples, make it asynchronous | Neon's recording and event calls hold the reader for one HTTP round trip |
| Device time range | Not measured: hostile payloads made signed overflow (a fixation at 9e9 s with a duration of 1e12 ms). With the bound, the difference of any two times and a time plus the core's 2^62 tick bias fit an int64 | Every Pupil device time and end is inside +-2^62 ns (146 years); a datum outside is refused (decoders) or dropped and counted (`range_n`, one TEXT record "dropped") |
| Close during a connect | The Linux desktop, against mocks that answer each step after 1.5 s, the close 0.3 s into the connect: without the check 5.2 s (Core) and 11.7 s (Neon); with it 1.2 s for both. Each step waits up to 2 s (`YEYE__PL_OPEN_NS`), and a close waited for every step | The connect's steps check the reader's stop flag between them (`YEYE__PL_E_CANCEL`). What remains: a close waits for the step in progress, up to 2 s (a connect or a reply); a wait inside a step is not cut short |
| Neon eye events | Not measured: gaze is what an experiment needs; failing the whole open left the state OPENING while gaze worked | A failed eye-event stream leaves gaze running |
| The unit's serial | Not measured: only what the device reports. libeyelink_core 2.0's headers (core_expt.h, eyelink.h) have no call for a serial or a host ID, and Pupil Remote names Capture's version, not a unit. Neon's module serial is the glasses' module; the phone's `device_id` names the phone, which a rig can swap. `model` keeps the serial too. `desc.serial` checks it | `yeye_info.serial`: Neon's module serial from `GET /api/status` (the Hardware component); `""` for EyeLink and Core; a TEXT record "serial" at a connect that has one |
| The expected unit | Not measured: a check after RUNNING (`yrig_eye_check()`) ran once: after a LOST, a reconnect to another phone at the address went to RUNNING and its samples reached the sink, the stream and the ring. In the core, no sample of another unit is read. FAILED, not a retry: a phone at the address does not become the expected one, and every retry would start its streams again; EyeLink's wrong link version and ysp/dpx.h's other device are FAILED too. A serial cut at 63 characters could match a prefix of another unit's. A status without the Hardware component (a phone with no glasses module, or an app that changed its JSON) cannot show that the expected unit is there, and the experiment asked for that unit. The last good unit in `yeye_info` would disagree with the error | `desc.serial`, copied at open (at most 63 characters). The core compares it with `info.serial` after every connect, before the state goes to RUNNING. Another unit: the backend disconnects and the state goes to FAILED (`YEYE_WHY_WRONG_DEVICE`), the error names both serials; no retry. A connect, first or later, that reports no serial is FAILED too, for the rest of the session: no proof of the unit counts as another unit. At FAILED, `yeye_info` is the unit that answered (`info.serial` as reported, `""` for none), so it agrees with the error. Refused at open on EyeLink and Core. A module serial of 64 characters or more is dropped, not cut, with a TEXT record "serial". Rejected: a check after RUNNING (`yrig_eye_check()`) |
| Core message size | Not measured on hardware: the Core mock gives a blink its pupil history, 15 KB for the mock's 40 data (half of them 3D). Capture's real data and plugins' messages may be larger (a device run checks). The state must fit the 256 KB backend block with the other buffers | 192 KB; a larger message is skipped and counted (`dropped`) |

### Decisions: save and restore

| Option | Measured | Decision |
|---|---|---|
| When to read | Not measured: eye.h sends `screen_pixel_coords` at each connect, and a caller can read only after RUNNING. A read by the caller after that gives eye.h's value, not the one the session found | At the first connect, on the connect helper, after the link opens and before any command of eye.h (its own `screen_pixel_coords` included) |
| A reconnect | Not measured: after the first connect the tracker holds this session's settings. A second read would save them and lose the first | Reads nothing again |
| A name that is refused or not answered | Not measured: the save runs inside the connect, and the connect is also the reconnect path. A failed connect for a name that a tracker version does not know would stop the session for a convenience. The caller sees the result and can stop the session itself | Logged (a COMMAND record `YEYE_CMD_SAVE` with the reply or the result) and skipped; the connect goes on; `yeye_eyelink_saved()` gives the result (`YEYE_ERR_TRACKER`, `YEYE_ERR_TIMEOUT`, `YEYE_ERR_NA`) |
| The time per name | Not measured: a tracker that does not answer adds at most 16 x 500 ms to the first connect | 500 ms, as the connect's own command |
| A value too long | Not measured: 240 is `yeye_command()`'s limit (`YEYE_TEXT_MAX` - 1); the library trims a command past 243 characters (`core_expt.h`). A value cut short would set the tracker to another value. The 200 is `rs_val`'s size: libeyelink_core writes at most 199 characters ("Reading a variable"), so only an unknown library can give more | `YEYE_ERR_ARG`, logged and skipped, when the value has 200 characters or more, or the command `<name> = <value>` has more than 240. The save refuses it, so `yeye_eyelink_saved()` and the SAVE record show it before the close. The close checks again with the same function (`yeye__restore_cmd()`) and never sends a cut command |
| A value that is not one line | Not measured: a command is one line: a CR inside would split it on the tracker, and `name = ` is not the setting that was read. `desc.commands` refuses control bytes for the same reason. Whether a tracker's reply ends with a line end is not known (no tracker attached) | A CR or LF at the value's end is left out of the command written back; `yeye_eyelink_saved()` and the SAVE record keep the value as read. An empty value, one of spaces only, or one with another control byte is `YEYE_ERR_ARG` at the save, logged and not written back |
| A close during the first connect | Not measured: a close that waited for every read and command would hold the caller for up to 16 x 500 ms of reads and as many commands, a close that wrote back without SAVE or CONNECT records left them out of the log, and a close that ended a reconnect also logged `link down: not written` | The reads and commands end between two of them; names not read are `YEYE_ERR_STATE`. The close logs the SAVE and CONNECT records, then writes back what was read |
| The format of the write | Not measured on a tracker: a read gives numbers with commas (the example at `eyelink_read_request()` in `eyelink.h`). Every numeric command in SR Research's headers and examples, and PsychoPy's plugin, separates numbers with spaces (`screen_pixel_coords = %ld %ld %ld %ld`, `draw_box %d %d %d %d 7`). Commas are only in lists of words (`link_sample_data = LEFT,RIGHT,GAZE,...`), so those go unchanged | The value as the tracker wrote it, except that a list of numbers between commas (`0.000000,0.000000,1023.000000,767.000000`) goes with spaces (`0.000000 0.000000 1023.000000 767.000000`) |
| The order at the close | Not measured: a tracker refuses some settings while it records (`sample_rate`). The caller orders the names when one setting depends on another | Stop a recording (500 ms at most; eye.h's, or one the tracker reports) and end a calibration, then write the values in the order of `desc.eyelink_restore`, 500 ms at most each, then close the link |
| A refused write | Not measured: the close must close the link | Logged (`YEYE_CMD_RESTORE`, TEXT `cmd` and `reply`); the next value still goes |
| A link down at the close | Not measured: no link, no command | Nothing is written; a TEXT record `restore`, `link down: not written` |
| Backends | Not measured: only EyeLink has variables to read | EyeLink. The simulation saves nothing (`YEYE_ERR_NA` each). The mouse emulation takes the list and saves nothing (`YEYE_ERR_NA` each), so an EyeLink program runs on it. Core, Neon and the webcam refuse `desc.eyelink_restore` at `yeye_open()` |
| Instance | gcc 12, x86-64: 4,312 bytes in `yeye_tracker`; `yeye_desc` grows 16 bytes (`eyelink_restore` and `commands`, two pointers). Fixed size, no allocation. The value's 200 bytes are the library's reply buffer ("Reading a variable") | `char rs_name[16][64]`, `char rs_val[16][200]`, `int rs_rc[16]` and three counts |

### Decisions: connect commands

| Option | Measured | Decision |
|---|---|---|
| When | Not measured: a tracker that restarted has lost the settings. After eye.h's own commands: a caller's command that changes one of them (`screen_pixel_coords`) replaces it, and the samples then follow the caller's coordinates | At every connect, a reconnect too, on the connect helper after the connect's real-time fix-up ("The library's behavior"): EyeLink after the restore's reads and `screen_pixel_coords`; Core as Pupil Remote requests after the connect's `start_plugin`. EyeLink 500 ms each; Core Pupil Remote's request time-out, 1 s, and up to 1 s more to open the socket again after a time-out |
| A command refused or not answered | Not measured: the connect is also the reconnect. A session that cannot come back after a link loss because a tracker version does not know one setting loses more than the setting. A program that needs the setting checks `commands_failed` after `yeye_wait_running()` and stops | Logged (COMMAND record `YEYE_CMD_CONNECT` with TEXT `cmd` and `reply`), counted in `yeye_stats.commands_failed` (the last connect's), and the connect goes on |
| The form | Not measured: one string can point into a struct that moves, such as ysp/rigfile.h's role (`yrig_remove()` moves roles): an array of pointers would need storage that lives as long as the desc. 240 is `yeye_command()`'s limit. A control byte (a tab, a CR from a CRLF file) is refused: what a tracker makes of it is not known, and the TEXT record would not read back as one line. `desc.eyelink_restore` takes the same form | One string, one command a line (`\n`); empty lines skipped. Up to `YEYE_COMMANDS_MAX` (16) of 1 to 240 characters with no other control byte |
| Backends | Not measured: Neon and the webcam take no commands | EyeLink and Core. The mouse emulation logs each one and ignores it (reply `ignored by the mouse emulation`), as a command. Neon and the webcam refuse them at `yeye_open()` |
| Time | Not measured on hardware: the fake's commands answer in 1 ms. the connect's own command has the same bound. A close that waited for all of them, with the setup before the real-time fix-up, would leave a library thread at SCHED_RR 99 (no seccomp filter) or a changed Windows priority class that way for as long | At most 16 x 500 ms more for a connect to an EyeLink that answers nothing, 16 x 2 s to a Core. A `yeye_close()` during the connect ends the reads and commands between two of them, so it waits for one at most |
| Instance | gcc 12, x86-64: 5,976 bytes in `yeye_tracker`; `yeye_stats.commands_failed` fills padding (`yeye_stats` stays 336 bytes). Fixed size, no allocation. A reply is cut to 127 characters in its record | `char cc_text[16][241]`, `char cc_reply[16][128]`, `int cc_rc[16]` and two counts |

### Decisions: notifications

| Option | Measured | Decision |
|---|---|---|
| The subject | Not measured: Pupil Remote forwards the bytes as they come, so a payload without `subject` would reach plugins that index it (a `KeyError` in Capture), and a payload whose `subject` is not the topic's tail would reach the subscribers of one subject with the handlers of another | A separate argument. eye.h writes the topic `notify.<subject>` and the payload's first key, `"subject": <subject>`, from the same text |
| The caller's keys | Not measured: the header has a msgpack reader but no value model for the caller to build a map with; a map in bytes takes any value Capture takes (nested maps, lists, floats). A second `subject` would disagree with the topic; msgpack keeps the last key. `topic` is set by `Msg_Dispatcher` | The rest of the notification as one msgpack map (bytes), copied after the subject unchanged. Refused (`YEYE_ERR_ARG`, the reason in `yeye_error()`): bytes that are not exactly one map, a key that is not a string, a `subject` or `topic` key |
| The subject's characters | Not measured: subscribers match topics by prefix. Capture's subjects use letters, digits, `.` and `_`; a space or a control byte gives a topic that no plugin subscribes to | 1 to 127 letters, digits, `.`, `_` or `-` |
| The payload's size | Not measured: a choice, not Capture's limit: Capture's own notifications are tens of bytes. Larger data does not belong on the REQ socket, which waits for the reply. The slot's copy lets `timeout_ns` 0 queue the request and return | At most `YEYE_PUPIL_CORE_NOTIFY_MAX`, 1024 bytes; the request slot holds it with the subject merged (1,184 bytes) |
| The answer | Not measured: Capture forwards every notification; whether a plugin acts on it is not reported. The caller watches the plugin's own notifications or the recording | `YEYE_OK` for `Message forwarded.`, `YEYE_ERR_TRACKER` for any other reply, `YEYE_ERR_TIMEOUT` with no reply (the REQ socket is opened again, as for a command) |
| `remote_notify`, `delay` | Not measured: those keys change the topic only when a plugin calls `Msg_Dispatcher.notify()`; Pupil Remote forwards the topic it gets | Not honored: the topic is always `notify.` |
| Backends | Not measured: a Core program runs on the emulation. A bad argument is a bug in the program on any backend, so it shows on the one the program is tested on | Core. EyeLink, Neon and the webcam: `YEYE_ERR_NA`, no record. The arguments are checked first on every backend: a bad subject or payload is `YEYE_ERR_ARG`, also where the call would be `YEYE_ERR_NA`. The mouse emulation logs it and ignores it, as a command |
| Instance | gcc 12, x86-64: `yeye__req` grows 1,188 bytes. Fixed size, no allocation | The payload in the request slot |

### Decisions: the mouse emulation

| Option | Measured | Decision |
|---|---|---|
| Where the position comes from | Not measured: the header stays free of dependencies (no SDL, no OS mouse API), and a script or a recorded trace feeds the same way as a mouse | A public function, `yeye_mouse_feed(e, x, y, t_ns, flags)`; the caller reads the mouse |
| Between feeds | Not measured: interpolation needs the next feed, so it adds a feed period of delay, and it invents positions that the mouse never had | Each sample holds the newest feed at or before its time (sample and hold) |
| A late feed | Not measured: a sample that left is in the stream and the sink; the `latency_ns` knob gives late feeds time to reach their own sample | It moves the next sample, not the one already sent |
| A feed time after now | Not measured: feeds go in order, so one future time would hold back every later feed | Taken as now |
| A feed time before the previous feed's | The Linux desktop, `test_eye_mouse`: without the clamp, times that alternate by 400 ms (1 s latency, 2 kHz, 8 kHz feeds) refuse feeds (mutant `mouse-33`); with it, none refused. The pending feeds stay in time order, so feeds in one sample period collapse and the bound below holds. The samples are the same either way: the later feed wins at the earlier one's sample | Taken as the previous feed's time, under the claim |
| The latency's warm-up | The Linux desktop, `test_eye_mouse`, 500 ms latency and `silent_ns` 300 ms: RUNNING for 2 s, recording on, 500 samples without an eye, then every sample valid. Without the warm-up, a latency above `silent_ns` made a recording started at the connect LOST (`YEYE_WHY_SILENT`). The first samples are due at once, so such a recording sees samples, not silence. The samples say "no eye" because there was no tracker yet | At a connect, the sample grid starts `latency_ns` before the connect; those samples have no eye |
| When feeds stop | Not measured: a still mouse is a fixation, not a lost eye. Samples flow from RUNNING, so a program sees the rate at once | The last position holds; before the first feed no eye is valid |
| Units | Not measured: the mouse is in display pixels, as EyeLink's gaze is with `desc.screen_w` set | Display pixels in, `YEYE_UNITS_SCREEN_PX` out; `ppd` (36 px per degree: a 53 cm wide 1920 px display at 57 cm) for the degrees |
| Thread safety | The Linux desktop, `test_eye_mouse`: two feeders, about 2 kHz each, for 8 s: 31,700 feeds, none BUSY, no torn position (under ThreadSanitizer, which runs slower: 3 BUSY of 31,500). The feed must never block a frame thread or an input thread | Any thread feeds; one at a time takes a claim (an atomic exchange), else `YEYE_ERR_BUSY` after 64 tries. Feeds go into a shared ring of 1024; at each step the reader takes them all into its own pending list, one entry per sample period: a feed in the same period as the newest entry replaces it (`YEYE_ERR_FULL` when the shared ring is full, counted, one TEXT record "feed" a second at most) |
| How many feeds wait | The Linux desktop, `test_eye_mouse`: a ring of feeds must hold a latency's worth of feeds: 1 s at 8 kHz feeds is 8000, and a ring of 1024 that held them refused 3,904 of 8,000 feeds. With the pending list: 1 s, 2 kHz, a feed every 125 us for 3 s, a step every 500 us: none of 24,001 refused, each of the 6,003 valid samples at the newest feed at or before its time. Feeds in one period collapse exactly as sample and hold shows them | The bound: a feed is refused only when more than 1024 feeds arrive between two reader steps, whatever the knobs. The pending list holds 4096 sample periods; `latency_ns` x `rate_hz` is at most 2000 (1 s at 2 kHz), so it fills only when a step is more than about 1 s late at 2 kHz, and then the rest wait in the shared ring. The bound holds while RUNNING. In OPENING and LOST the reader takes no feeds: 1024 wait, later ones are refused, and the connect takes the newest that waited as the position. A LOST between tries (backing off to 8 s) can refuse feeds, and the position after the reconnect is then the last one accepted until the next feed |
| A feed during a close or a reopen | The Linux desktop, `test_eye_mouse`: a flag in `bmem` checked before the claim, with an unload that did not wait, let a feed parked in `desc.now` across a close and a reopen write head 701 into the new instance (50 of 61 samples at 0, 0, and a false saccade). With the gate, the same park makes the close wait (51.0 ms for a feed released after 50 ms); the reopened MOUSE instance starts empty and shows only its own feed, and a reopened EyeLink instance's `bmem` is unchanged by a feed (`YEYE_ERR_NA`). An open that took the claim with a 7 ms time-out and then cleared it anyway let a second feeder in at once while the claim was held; an open that never writes the claim makes a second feed `YEYE_ERR_BUSY` until the holder gives it back. Why this is sufficient: the claim's exchanges are atomic read-modify-writes on one variable, so they are in one total order. A feed that holds the claim and saw the gate at 1 is done with `bmem` before the unload gets the claim; a feed that gets the claim after the unload sees 0 (acquire on the claim, release on the gate). The gate is never 1 under another backend, because the core sets it from the backend and every close or failed open shuts it | The feed takes `e->feed_claim` first, then reads `e->feed_gate` (0 closed, 1 open as MOUSE, 2 open as a backend without a feed) and reads nothing else of the instance before it. The core opens the gate when the open is complete. The unload shuts the gate, then takes the claim (spinning, then 50 us naps) and gives it back. `yeye_open()` shuts the gate and clears the instance up to the two fields; it never writes the claim. The close waits for a feed in progress without a limit: a `desc.now` that blocks on the closing thread deadlocks the close ([The feed gate](#the-feed-gate)) |
| Blink and loss | Not measured: a real tracker tells them apart (EyeLink's blink against a lost pupil), and analysis code must handle both | `YEYE_FEED_BLINK` (a blink: BLINK events and no gaze) and `YEYE_FEED_LOST` (no gaze, no event); a button maps to either |
| Realism knobs | Not measured: off by default, so the emulation is exact for tests; each knob is a property of a real tracker that a program or an analysis must tolerate | All off at 0: Gaussian noise per axis and eye, a gaze offset, dropout (a whole sample), a delivery latency, a device clock with an offset and a drift |
| The device clock | The Linux desktop, `test_eye_mouse`: with +100 ppm and an offset of -900 s the map is within 0.5 ns after 10 s ([The mouse emulation's behavior](#the-mouse-emulations-behavior)). The core's BRACKET fit then runs as for a tracker | dev = t + offset + (t - t_open) x drift; `probe()` reads it at once, a BRACKET pair as wide as two clock reads |
| Events | Not measured as a run: a detector on the noisy gaze makes events from noise (5 px SD crosses 30 deg/s often; mutant `mouse-25`). A 125 Hz mouse steps every 8 ms: over 1 sample a slow drag reads 1600 px/s in steps and 0 between, over 20 ms within 20 % of its speed. Threshold and window are knobs | I-VT on the eye without noise or dropout: the speed over 20 ms of samples, a saccade at 30 deg/s or more, a fixation below it; an event starts at its first sample and ends at its last |
| The limit of the velocity window | The Linux desktop, `test_eye_mouse`: 30 Hz feeds of 25 px (20.8 deg/s at 36 px per degree): 59 saccades in 2 s with the 20 ms window, none with 100 ms. Not done: a speed across the last two distinct feeds. It would read a scripted step after stillness as slow and miss the saccade, and a script's step is what an analysis test feeds | Feeds farther apart than `vel_window_ns` split a slow drag into saccades: each step reads as step / window. Set `vel_window_ns` to at least the feed interval (100 ms, the maximum, covers 10 Hz feeds) |
| A reconnect | Not measured: the device time never goes back, and no sample is made for the gap. A fixation open at a disconnect gets its RELEASE, as a sample without an eye would end it (mutant `mouse-38`) | The held position and the shared ring are kept; the pending feeds fold into the held position; the sample grid starts again at the connect (minus the latency), after the last sample sent; events open at the disconnect end, at their last sample, before the first new sample |
| Calibration | The Linux desktop, `test_eye_mouse`, 300 ms latency: a target's gaze from the samples sent alone measured a 17.26 degree mean and a -98.6 px offset, as those samples show where the mouse was before it reached the target; with the samples the latency holds back, 0 error and OFFSET 36.0. The caller's accept is the program's own fixation test, as for EyeLink. 100 ms is 100 samples at 1 kHz and shorter than any sensible hold. Its own noise stream leaves the samples' noise as the seed made it. The offset model removes the offset knob exactly and leaves the noise in the errors, so the result reflects the knobs. The thresholds are this backend's own rule, close to EyeLink's FAIR/POOR boundary as commonly cited, not checked against SR Research's manual | Nine targets on the middle 88 % by 83 % of the display, accepted only on `yeye_cal_accept()`; a target's gaze is the mean raw gaze of the samples in the 100 ms up to the accept (when the reader takes it, within `poll_ns` of the call): the samples sent, then those the latency holds back, made from the feeds with the offset, noise and dropout the samples get (the noise from a stream of its own); the model is one offset (CALIBRATE: the mean of gaze minus target); poor at 1.0 degree mean or 1.5 maximum |
| Drift check | Not measured: as EyeLink's drift correction: a one-point offset | One target at the given point; its offset replaces the correction when kept |
| Target records | Not measured: the caller's accept, not the onset, picks the samples, so the onset cannot move the window | The window is the 100 ms up to the accept, as the reader took it; the frames are the samples it averaged. `yeye_cal_shown()` goes to the record only |
| Marks | Not measured: as the Pupil backends: the device's own time of the event | Accepted at once; the MARK record has the device time of `t_ns` (`YEYE_MARK_DEVTIME`) |
| Recording | Not measured: there is no file to record into. Programs that wait for RECORD_ON still run | A state only; samples flow either way |
| Commands | Not measured: a program's tracker set-up (EyeLink commands) then runs unchanged. `YEYE_ERR_NA` would end such programs at their first command | Accepted, logged, and ignored; the reply says "ignored by the mouse emulation" |
| Reads | Not measured: a read asks for the tracker's state, and the emulation has none. An invented value (`sample_rate` as the emulation's rate, `screen_pixel_coords` from `desc.screen_w`) would be taken for the tracker's and acted on, for example written back at the end of a session. A program must handle a read that fails anyway (a timeout, a name the tracker does not know), so NA does not end a program that a tracker runs | `yeye_eyelink_read()` returns `YEYE_ERR_NA` at once, with no record (as a command on Neon) |
| Notifications | Not measured: as a command: a Core program runs on the emulation. A notification returns nothing for the program to act on, so an answer invents no tracker state | `yeye_pupil_core_notify()` checks the subject and payload as Core does, then logs a COMMAND record (`YEYE_CMD_NOTIFY`, reply `ignored by the mouse emulation`) and returns `YEYE_OK` |
| The tracker's file | Not measured: no file exists. Pretending to receive a file would give a program a file that is not data | `YEYE_ERR_NA` (the backend has no `file` entry) |
| Keys | Not measured: the emulation has no operator screen | `yeye_cal_key()` is queued and ignored |
| Timing tier | Not measured: the times are exact by construction, not measured from a device | `YIN_TIER_SIM` |
| Real-time safety | The Linux desktop: the reader's cost at 1 kHz is 0.11 to 0.14 % of a core in its steps ([The mouse emulation's cost](#the-mouse-emulations-cost)) | No thread of its own, no allocation, no lock; the feed is a few stores; the reader's step generates the samples that are due |
| Not EyeLink's dummy mode | Not measured: `desc.dummy` opens the library's simulation, which sends no samples, answers no time probes and has no calibration; the emulation has all of them | A different thing |

### Decisions: the webcam

| Option | Measured | Decision |
|---|---|---|
| The runtime | Not measured: the header stays dependency-free (devices_spec principle 4). The C API is one exported symbol, `OrtGetApiBase`, and the table only grows at its end, so an index stays valid in later versions | ONNX Runtime, loaded at run time; the backend reads 21 functions from the `OrtApi` table by their index and declares their types itself. `tests/compile/onnxruntime_abi.cpp` (C++17, as the vendored header needs) checks every index, type and constant against the vendored `onnxruntime_c_api.h` |
| A runtime handed in | Not measured: a browser has no `dlopen`: the web demo forwards the 19 calls the backend makes to onnxruntime-web (`examples/web/ort_web.h`). A program that links ONNX Runtime statically has the base already. One pointer in `yeye_cam_desc`, so the core and the other backends do not change. Rejected: a table of 21 function pointers in the desc (the version check and `GetApi`'s contract would move to each caller) | `yeye_cam_desc.ort_api_base`, an `OrtApiBase*`, in place of the load; the release of the environment and the sessions keys on "a table was taken" (`yeye__ort.have`), not on a loaded library |
| The face landmarker | The Linux desktop, random inputs: the converted models match the TFLite interpreter (LiteRT 2.x, XNNPACK): the detector's outputs within 4.6e-5 (relative 1.5e-6), the landmarks within 6.3e-4 px of the 256 px input (relative 2.9e-6), the face score within 3.1e-5. One runtime for the three models | MediaPipe's own TFLite models, converted to ONNX when they are fetched, by a converter of about 480 lines in the standard library (`tools/eye_cam_convert.py`) that knows the 11 operators these two models use. The output is deterministic, so the script pins its SHA-256 |
| Rejected: tf2onnx | Not measured: it needs TensorFlow (a download of hundreds of MB) at vendor time; its output depends on the TensorFlow and tf2onnx versions, so a hash pin breaks on an upgrade | Rejected |
| Rejected: tflite2onnx | Not measured: not maintained since 2021; not tried | Rejected |
| Rejected: a published ONNX conversion (PINTO0309's model zoo and others) | Not measured: third-party conversions of the Apache-2.0 models, served from a personal bucket, of a FaceMesh version that their pages do not always name. Converting MediaPipe's own file keeps the provenance one step long | Rejected |
| Rejected: a TFLite interpreter in the header | Not measured: a parser of model files and 11 kernels in `ysp/eye.h`, all of it fuzz surface, to save one conversion at vendor time | Rejected |
| Which landmarker | Not measured: saccade.js's model was trained on crops from the legacy `mp.solutions` FaceMesh with `refine_landmarks` (its export manifest: "Indices match but coordinates differ slightly"). The browser, and so every published saccade.js result, uses the Tasks model | The FaceLandmarker of MediaPipe Tasks (`face_landmarker.task`), as saccade.js uses in the browser |
| The landmark pipeline | The Linux desktop, against MediaPipe 0.10.21: VIDEO mode within 0.01 to 0.02 px mean, 0.12 to 0.14 px max ([The webcam against its references](#the-webcam-against-its-references)). The crop depends on the landmarks, and the embedding on the crop. The closer the landmarks are to the browser's, the closer the input is to what the published results used | MediaPipe's FaceLandmarker graph in VIDEO mode, ported from its source (google-ai-edge/mediapipe at `d9471982`): the detector only when no face is tracked; the next region from the landmarks (rotation from landmarks 33 to 263, square, scale 1.5); a face score below 0.5 drops the track; the one-euro filter (min cutoff 0.05, beta 80, derivative cutoff 1, values in pixels scaled by the face's size) on the frames' capture times, reset when the face is lost and when the frame size changes (MediaPipe's `LandmarksSmoothingCalculator` resets on an empty input). `cam.image_mode` runs MediaPipe's IMAGE mode instead (the detector on each frame, no filter), for comparisons with a still-image reference |
| The camera | Not measured: no SDL in the header. A frame source the caller already has (a video file, another camera library, a test) uses the same call. `SDL3/SDL_events.h` brings `SDL_camera.h` but not `SDL_timer.h` | The caller feeds frames (`yeye_cam_feed()`): RGB or BGR, 24 or 32 bits, with the capture time on the ysp_rt clock. Glue for SDL3's camera, `static inline` outside the include guard, when `SDL3/SDL_camera.h` came first. The glue includes `SDL3/SDL_timer.h` itself |
| The frame queue | Not measured: gaze from an old frame is worth less than gaze from the newest one, and a queue that grows when inference is slower than the camera only adds latency. saccade.js drops the same way (a busy pipeline skips frames) | Three buffers in the instance (a triple buffer): a frame the worker has not taken when the next one comes is replaced and counted (`dropped`). The worker always takes the newest frame |
| The clock | Not measured, read from source: SDL 3.4.18 (`src/camera/SDL_camera.c`, `SDL_CameraThreadIterate`) rebases every device time on its own tick: `timestampNS = (device_time - base) + adjust`, where `adjust` is `SDL_GetTicksNS()` when the first frame was acquired and `base` that frame's device time. On Linux the device time is V4L2's `buf.timestamp` (CLOCK_MONOTONIC for uvcvideo), and `SDL_GetTicksNS()` reads CLOCK_MONOTONIC_RAW (`src/timer/unix/SDL_systimer.c`); ysp_rt reads CLOCK_MONOTONIC. The differences between frames are on CLOCK_MONOTONIC, so the glue converts only the base, once. Windows (Media Foundation's sample time in 100 ns) and macOS (CoreMedia's presentation time) go through the same rebase | The capture time is on the ysp_rt clock. The SDL glue converts SDL's `timestampNS` with one offset: the narrowest of 32 bracketed reads of `SDL_GetTicksNS()` against `yrt_now_ns()`, which `yeye_sdl_camera_sync()` takes once after `SDL_OpenCamera()` |
| What the clock does not see | Not measured: no camera. SDL keeps no other copy of the device time. The flash loopback measures the sum of this, the camera's exposure and transfer, and the display's lag, per open. The constant includes how long the first frame sat in V4L2's queue before SDL took it | Every SDL time stamp is late by the first frame's delivery delay (its acquisition minus its V4L2 time), a constant per open |
| Where SDL stamps at acquisition | Not measured: on the usual path (V4L2 with mmap) the differences are on CLOCK_MONOTONIC, and a second sync would add the drift it removes elsewhere. Three paths have no device time: V4L2's read() I/O fallback (`SDL_camera_v4l2.c`:153, "oh well, close enough"), PipeWire before 1.0.5 (`SDL_camera_pipewire.c`:600-602) and a disconnected camera's zombie frames (`SDL_camera.c`:207). There every stamp is `SDL_GetTicksNS()` when SDL took the frame (the rebase is then the identity), so each frame carries its own delivery jitter, and the stamps are on CLOCK_MONOTONIC_RAW. The glue's one offset then drifts against ysp_rt (CLOCK_MONOTONIC) by NTP's frequency correction: 10 ppm is 36 ms an hour | Not fixed in the glue. A run on such a path calls `yeye_sdl_camera_sync()` again at each block, or reopens the camera |
| A stalled feed | The Linux desktop, `test_eye_cam api` beside 60 busy threads (3 runs at once, load average 60): a GAP taken from the results' capture times wrote 14 GAP records for 4 gaps in the feed, as frames a worker starved of CPU had dropped, or results the reader had lost, left holes there while frames were fed. Not measured otherwise: the frames stop when the caller's loop or camera does, not a link. A stall made LOST reloaded the three sessions (about a second), aborted the calibration and left the recording off after a 2 s pause. A GAP written only when the next frame came left a camera that never came back RUNNING with 0 stalls | No frame fed for longer than `desc.silent_ns` (1 s) is a stall, seen while it lasts from the feed count: the reader counts it in `yeye_cam_stats.stalls`, sets `yeye_cam_stats.stalled_since` (the time of the last frame fed) and writes a "stall" TEXT record at once; when frames come back it writes a GAP record (i64[0] the last capture time fed before the gap, i64[1] the first after) and clears `stalled_since`, with no second count. The feed finds the gap: a capture time more than `silent_ns` after the newest one fed goes to the reader through a sequence lock, and the reader writes the GAP; a gap that ended before the reader saw it counts then, and two gaps between two of its steps count 2. The state stays RUNNING: no LOST, no reconnect, the models stay loaded, the recording stays on, and a calibration goes on. A stall during a calibration costs targets: those whose windows fell in it get fewer frames or none, and the caller sees only RESULT's result 1 and its message ("too few frames with a face: 7 of 13 targets" when the fit fails under 7). LOST is left for the worker's failure (an ONNX Runtime error) and for a camera that is gone (next row). Rejected: a GAP from the results' capture times |
| A camera that is gone | The Linux desktop, `test_eye_cam api`: FAILED 1016 ms after the loss with `desc.retry_ns` 1 s. Not measured on a camera: SDL keeps a removed camera alive with zombie frames so an app that ignores the event keeps running; fed to the backend, they would read as a camera with no face, and no stall would show. A stall alone cannot tell a camera that is gone from one that pauses | `yeye_cam_lost(e, why)` from any thread (the caller, or the SDL glue's `yeye_sdl_camera_event()` on `SDL_EVENT_CAMERA_DEVICE_REMOVED` or `_DENIED` for its camera's ID): feeds return `YEYE_ERR_STATE`, the state goes LOST at the next reader step (a "camera" TEXT record with why) and FAILED at the next connect try (`desc.retry_ns`, 1 s), with why in `yeye_error()`. The connect refuses at once, so the models are not loaded again. A new `yeye_open()` clears it. After a removal, the glue feeds nothing more: SDL hands out black zombie frames at the requested rate, stamped with `SDL_GetTicksNS()` (SDL 3.4.18 `SDL_camera.c`, `ZombieAcquireFrame`) |
| Threads | The Linux desktop, ONNX Runtime 1.32.0, the face clip ([Webcam stage times](#webcam-stage-times), [Webcam: two workers](#webcam-two-workers)): with 1 intra-op thread a frame takes 46 ms, over a 30 fps camera's 33 ms; the embedding is about three quarters of a tracked frame (19.8 of 27.6 ms at 2 threads), so overlapping it with the face stages takes the rate toward one embedding a frame: 51.3 against 35.9 frames a second at 2 threads. `read()` must return at once, so inference cannot run on the reader. ONNX Runtime starts its pool threads when it creates a session; they inherit the creator's policy, and a busy inherited SCHED_FIFO thread froze the Linux rig once (CLAUDE.md). On the helper they inherit SCHED_OTHER and the filter. The workers never elevate: inference is throughput work, and on an elevated worker the runtime's pool threads would compete with the frame thread. Spinning off: a spinning pool thread holds a core between frames. The pacing keeps a frame's age near a serial worker's: unpaced, a frame taken when the slot empties waits about an embedding minus the face stages for the embedder. In a browser the overlap needs the face models and the embedding on separate onnxruntime-web instances ([web.md](web.md#inference-in-the-browser)) | Two worker threads per instance (`cam.workers` 1 keeps one, which runs every stage). The face worker runs the detector, the landmarks, the strip and the calibration's fit; the embedder runs the eye-embedding model. One frame at a time goes between them through a slot in the instance (no allocation). The face worker takes the next frame only when the embedder has taken the last strip and that frame's strip would be ready about when the embedder frees (running means of the face stages and of the embedding, weight 1/8). So frame n's embedding runs beside frame n + 1's face stages, and a strip waits little. Only the embedder writes results to the reader, so gaze samples stay in capture order. The connect helper (SCHED_OTHER, under the no-real-time filter on Linux) creates the ONNX Runtime environment and sessions and starts the workers with explicit SCHED_OTHER attributes. Each session has 2 intra-op threads by default (`cam.threads`), inter-op 1, and `session.intra_op.allow_spinning` 0 |
| CPU affinity | The Linux desktop, in child processes: the process on {5}: {5} kept; on {2,3} with main pinned to 2 and another thread on both: {3}; every thread on {2}: {2} kept; `cam.cpus` {4}: {4}; a CPU the machine lacks: refused. `PTHREAD_EXPLICIT_SCHED` sets the policy, not the CPUs: without this, a pinned opener put the worker and both pools on the frame thread's core. Rejected: every online CPU when the main thread is pinned to one, which left a launch-time restriction: `taskset -c 5` put the pools on 0-4,6-19, and `taskset -c 2,3` with main pinned to 2 on 0-1,3-19. Once main is pinned, the header cannot see the launch mask; the threads' masks are the CPUs it knows the process may use. So the default never leaves the process's set, and `cam.cpus` is there for the caller who knows better. A thread pinned to a CPU for other work (an audio thread) adds that CPU to the union. Left open: the reader on the frame thread's CPU. It is elevated and runs a few microseconds per 500 us poll (with the fit moved off it); moving it is a change for every backend, so it waits for a measurement on the rig. A SCHED_FIFO thread of equal priority on that CPU holds it off: `test_net`'s, under `ctest -j8`, for about 5 s, 55 results lost ([Webcam: the API test under load](#webcam-the-api-test-under-load)) | Linux: the connect helper sets its own CPUs before it makes the runtime's pools and the workers, which inherit them. `cam.cpus` (a CPU set) wins when it names a CPU; a set the kernel refuses (no CPU of it allowed) fails the connect. Else the default: the union of the CPUs of the process's threads (`/proc/self/task`), without the opener's and the isolated ones (`/sys/devices/system/cpu/isolated`). None left: the opener's CPUs stay. A TEXT record "cpus" says which, and says so when the isolated list cannot be read; cgroup-v2 isolated partitions are not in that list and are not checked. The reader keeps the opener's CPUs (every backend's reader does). Windows: a new thread gets the process's mask, not its creator's, so nothing is done; macOS pins nothing; `cam.cpus` is ignored there |
| Memory | Not measured: minimize allocations in the hot loop. The 256 KB backend block cannot hold three frames | The frame buffers (three of `cam.max_w` x `max_h` x 4 bytes: 11 MB at the default 1280 x 720), the tensors, the calibration rows and the model bytes come from one allocation at `yeye_open()` (load) and one at each connect (the runtime's sessions); nothing allocates per frame in the header. ONNX Runtime's CPU arena reuses its buffers after the first run; the inputs and outputs are bound to the backend's own buffers |
| Profiling | The Linux desktop and headless Firefox 128: with 1,024 buckets of 0.1 ms, to 102.4 ms, a browser's embedding at 88 ms mean read p99 102.4 ms, below its mean. The pipeline's cost decides the frame rate, and the frame budget is measured, not assumed. The two-step range keeps the size and the cache footprint and reaches past any frame worth tracking | Each frame's stage times (wait, detector, landmarks, strip, embedding, the total from the face stages' start to the result, and the strip's wait for the embedder, `YEYE_CAM_QUEUE`) go into a `YEYE_REC_CAM` record and into per-stage histograms (`yeye_cam_stats_get()`: mean, p50, p99, max). The record had no free field for the seventh time: it is in the high 16 bits of `u32[1]`, beside the flags. With one worker the queue has no samples. The histograms: 512 buckets of 0.1 ms to 51.2 ms, 511 of 1 ms to 562.2 ms and one for the rest, 4 KB a stage; p50 and p99 are the bucket's top, never above the max. Rejected: 1,024 buckets of 0.1 ms |
| Calibration | The Linux desktop, unit test, -O2, 8 runs, load average 2: the fit at 8192 rows takes 21.2 to 22.3 ms (128 x 128 / 2 multiply-adds a row), the worker's one pause, about one frame at 30 fps. The fit ran on the elevated reader first: at a bound of a million rows, seconds of SCHED_FIFO compute on a kernel without RT throttling. saccade.js's defaults (`grids.ts`: `defaultGrid13`, `FRAME_LAMBDA`, `fitRidge`). The capture time, not the arrival, places a frame: the camera's latency would otherwise put a saccade's frames on the next target. A NaN weight that reset its target's weights would let one bad frame change how the others count | Through the `yeye_cal` API, no drawing here. CALIBRATE shows saccade.js's 13 targets (a 3 x 3 grid at 5, 50 and 95 % and four at 27.5 and 72.5 %) in display pixels of `desc.screen_w` x `screen_h`; each target 1 s to settle and 0.5 s to capture (`cam.settle_ns`, `cam.capture_ns`). A frame belongs to a target by its capture time. At the end the ridge is fitted (every frame a row, the weights rescaled to mean 1, targets centered, lambda 3) on the (face) worker, between frames, and the state is RESULT; a new procedure asked for while a fit runs is refused by the backend with `YEYE_ERR_BUSY`, which the core turns into a FAILED procedure (`yeye_cal.state` FAILED, result -1, `yeye_stats.last_result` `YEYE_ERR_BUSY`); `yeye_cal_start()` itself returned `YEYE_OK`, as it only queues the request. `cam.max_rows` is at most 8192. A frame whose embedding is not finite is left out; a weight that is not finite counts 0 for its frame; `yeye_cal_accept()` puts the map in use (DONE), `yeye_cal_stop()` keeps the old one |
| Validation | Not measured: `yeye_cal` has the fields. saccade.js reports the error of the mean gaze too (`scorePoint`) | VALIDATE shows saccade.js's separate 9-point grid (15, 50 and 85 %) with the same timing, and reports at RESULT the error of each target's mean gaze: `err_mean` and `err_max` in degrees when `cam.ppd` (display pixels per degree) is set, the pixels in the message |
| Target onsets | Not measured on hardware: the unit test's fake clock (settle 20 ms, onset 30 ms after the reader's step): the validation error of a subject who looks at the onset is 1.36 degrees from the reader's time and 0.00 from the onset. Settle counts from when the subject could see the target. A window that already took frames cannot move without dropping or double-counting them | `yeye_cal_shown()` starts the target's capture `settle_ns` after the onset, in place of the reader's time (`YEYE_TGT_MOVED`), while the window has taken no frame and no accept started it; else the window stays (`YEYE_TGT_KEPT`) |
| Drift check | Not measured: as the mouse emulation's drift check: a one-point offset, applied only when kept. Replacing, not adding, keeps the offset what the last check measured. The webcam's validation has no threshold either: the caller judges `err_mean` | DRIFT needs a kept calibration (`YEYE_ERR_STATE` before). One target at the given point, with the calibration's timing; the new offset is the target minus the mean raw (ridge-mapped) gaze of its frames; `err_mean` is the mean gaze's error under the offset in use, `err_max` NaN; result 0, or -1 without a frame with gaze. Keeping it adds the offset after the ridge map for the next samples, in place of the last one; a kept CALIBRATE clears it. No degree threshold |
| Gaze | Not measured: the strip spans both eyes; the model gives one point. A sample per frame with or without gaze keeps the frame rate and the face's loss visible in the stream | One point per frame, in both eye slots, display pixels (`YEYE_UNITS_SCREEN_PX`), `q` the frame's weight, `t` the capture time; NaN with the eye flags clear when there is no face or no map |
| `desc` | Not measured: the contract says a backend adds no field to a public struct. The webcam needs a model folder, a frame size bound and calibration timing, which no other backend has; one pointer keeps the rest out of `yeye_desc` | One new field, `desc.cam`, a pointer to a `yeye_cam_desc`; NULL takes its defaults |
| Model identity | A GPU in headless Firefox 128 ([web.md](web.md#inference-in-the-browser)): float16 compute moves the embedding by 0.012 max; the Linux desktop, the face clip's strips: float16 storage moves it by 0.0013 max, so a record names the copy, not only its source. saccade.js records the same (`formatModelIdentity`). The model is the part of the method to name exactly | At each connect the backend computes each model's SHA-256 and writes all three in TEXT records ("model face_detector.onnx sha256:<64 hex>", split over records of 31 characters; `test_eye_cam api` checks them against the files); `yeye_info.model` is `eye-embedding@1.0.0` when the embedding model's hash is the published one, `eye-embedding@1.0.0+fp16` for the float16 compute copy that `tools/eye_cam_fp16.py` writes from it (SHA-256 `53341c53...7b63`; `examples/web` runs it on WebGPU), `eye-embedding@1.0.0+fp16w` for the float16-storage copy (`--storage`, SHA-256 `46328f2b...518c`; the default), else `sha256:` and its first 12 hex digits |
| Model storage | The Linux desktop: half the bytes (25,868,193 to 13,050,938; gzip 22.2 to 11.9 MB) at the same speed: ONNX Runtime folds the casts at load. The face models' outputs are bit-exact (the weights were float16 in MediaPipe's file); the embedding moves by a tenth of a gray level of noise ([eye_cam_models.md](eye_cam_models.md#applied-in-eyeh-v050)). Rejected: ONNX Runtime's offline optimized model (not smaller; it undoes the storage) and the `onnx` package for the conversion (a dependency at vendor time; the stdlib tool writes the same bytes) | The three models keep their weights as float16 initializers, each behind a `Cast` to float32; compute stays float32. The face models: `tools/eye_cam_convert.py` keeps MediaPipe's own float16 weights (tensors of 16 values or more) in place of widening them. The embedding: `tools/eye_cam_fp16.py --storage` narrows its float32 weights (16 values or more). Both tools use only the standard library and write the same bytes on each run |
| The model bundle | Not measured: a rig copies one file, and the manifest names the models a run used. ZIP, not a format of our own: any tool can list and unpack it, and stored members need no inflater. No new field, so the struct layout and the bindings do not change. The `PK\3\4` test cannot mistake a folder, which gives no bytes | `cam.model_dir` may name one stored ZIP archive with a manifest of SHA-256s ("The model bundle"); the backend hashes every file before the runtime sees it and makes the sessions from memory (`CreateSessionFromArray`) |

## Measurements

All on the Linux desktop unless a row names a runner. Timings ran with
nothing else measuring unless the conditions say otherwise.

### The library's behavior

libeyelink_core 2.0.0.548, by small programs and by strace, 2026-12-13.

| What | Measured |
|---|---|
| Scheduling | `open_eyelink_connection()` in any mode, the simulation too, calls `sched_setscheduler(0, SCHED_RR, 99)`. Under an `rtprio` 50 grant it got EPERM and printed "displayAPI: failed to set process priority to realtime". It then binds UDP port 4000, starts a thread (which inherits the calling thread's policy: a SCHED_BATCH caller's thread ran SCHED_BATCH), and sets the calling thread to SCHED_OTHER. With the connect helper, a SCHED_BATCH manual caller stays SCHED_BATCH and no thread of the library runs SCHED_BATCH (`test_eye_sdk`) |
| A failed open | Leaves the library's thread running (2 threads); `close_eyelink_connection()` ends it (1 thread), and it had ended when close returned: close took 1.3 ms after a 2.1 s time-out and 122 ms after a 3.0 s one (127.0.0.2, no tracker). Without that close, unloading the library ended the process with SIGSEGV within 2 s (2 of 2 runs; `test_eye_sdk_noconnect` against a build that unloaded at close: exit 139) |
| SCHED_RESET_ON_FORK | Ignored by this kernel (6.11 Liquorix, PDS): `sched_getscheduler()` returns the policy without the flag, and the thread then got SCHED_RR 1 under the grant. A seccomp filter on a thread refused SCHED_RR (EPERM) on it and on the thread it made, and not on the main thread |
| Output | The library prints to stdout ("displayAPI: ...", "Connection timed out") |
| Simulation (`open_eyelink_connection(1)`) | Opens in 0.1 to 1.2 ms; through `yeye_open()`, RUNNING in 1.2 to 2.2 ms. `eyelink_is_connected()` is -1, the tracker version 0 with an empty string, `eyelink_request_time()` gets no reply, `eyelink_tracker_double_usec()` is -1, `eyelink_data_start()` gives record mode with no samples, `eyelink_eye_available()` 2, `eyelink_cal_result()` 1000, the file calls return 0, `receive_data_file()` returns 0 |
| No tracker at 100.1.1.1 | The connect blocks 2.1 s (`open_eyelink_connection(0)`) to 2.8 s (`eyelink_open()`). `yeye_close()` after 1 s of OPENING waited 1.87 s for it |
| No tracker at 127.0.0.2 | Tries of 2.1 and 3.0 s; two failed in 6.0 s (`retry_ns` 100 ms, timed from each try's end); `yeye_close()` then waited 20 ms; the thread count back to 1 |
| Symbols | All resolve in 2.0.0.548; every `.so` name on the machine links to it. `eyelink_read_request` and `eyelink_read_reply` are exported by 1.7 (`libeyelink_core-1.7.so.0`), 1.9 (`-1.9.so.58`) and 2.0 (`-2.0.so.0`) (`nm -D`), so the loader needs them as it needs the others: no installed library lacks them |
| ThreadSanitizer | `test_eye_sdk` under TSan: 1 report, inside libeyelink_core (`stop_threads()` closes the socket that its receive thread reads in `recvfrom()`; the library is not instrumented) |

### The reader's cost

2026-12-13, Release -O3. The fake as a shared library, gaze events on (2
pushes a sample), into a sink that counts:

| What | Result |
|---|---|
| Reader CPU at 2 kHz, poll 500 us, 10 s | 2.66 to 2.70 % of one core (process CPU, the main thread asleep); the reader's steps 1.49 %, most of it the probes' spin (40 requests a second, replies 150 to 450 us). The fake's library thread, which wakes every 1 ms, is in the process CPU |
| Reader CPU at 2 kHz, poll 1 ms | 2.11 to 2.12 %; steps 1.35 to 1.37 % |
| Latency (arrival minus `t`) | at most 0.9 ms (poll 500 us) and 1.4 ms (poll 1 ms) |
| `yeye_newest()` | 6.6 ns a call, with or without the reader writing at 2 kHz (6.1 to 7.8 ns in other runs); 6.8 ns pinned to P-cores (2026-12-21, gcc 12.2 -O2, `test_eye --measure newest`, 10^7 calls, `taskset -c 2,4`, 3 runs) |
| A sample with gaze events (the header's part) | 7.8 to 16 ns, 3.9 to 8 ns a push |
| BRACKET minus SDK, 2 kHz, the SDK estimate biased +300 us | +358 to +475 us (BRACKET's own lateness on top) |
| The newest slot | 2 readers, about 150 to 400 million reads each in 6 s: 0 torn, 0 out of order |

### The map's error

The fake: a tracker clock with an offset and a drift (+50 and -20 ppm),
time replies 150 to 450 us after the request, the reply in whole ms.

On a build whose BRACKET fit took no reply quantum (before ysp/rt.h's
quantized-reply fit, [rt.md](rt.md#quantized-replies-v0120)), 1 kHz,
+50 ppm, 2026-12-13:

| What | Result |
|---|---|
| The last 10 to 20 s of 30 s, two runs, by probe period | 100 ms: mean +40 and +73 us, p99 +124 and +95 us; 20 ms: mean +33 and +5, p1 +5 and -25, p99 +44 and +41; 10 ms: mean -18 and +22, p1 -52 and +5, p99 +8 and +26 |
| The first 6 s (20 ms probes), four runs | mean +76 to +126 us, p1 -45 to +6 us, p99 +277 to +310 us, max +476 us |

On that build, `test_eye` on 4 CPUs beside 8 busy threads: 3 of 9 runs
had early samples, each from the moment the points spanned 5 s and the
slope turned on (5.1 to 5.2 s), at worst 76 us early at once and then
4.5 us more every 100 ms (a slope 45 ppm off, from points up to 1 ms
late), 111.6 us at the end with `unc_us` 982 us; no sample early past
its `unc_us` (least margin 498 us). On 20 CPUs, quiet or beside 40 busy
threads, no sample was early in 6 runs. The median was +45 us or more in
all 30 runs; pairs stamped at the bracket's start put it 171 to 326 us
early. On CI, ubuntu-latest gave p1 -127.8 us (min -130.9 us, width
212 us, spread 491 us), one ASan run on the Linux desktop -109 us, and a
loaded windows-latest runner p99 733 us with a spread of 380 us (the
map's first 200 ms, with the reply's 1 ms quantum in `unc_us`, are a
tenth of the 2 s run at 500 Hz).

With the quantum fit (the fit uses the bracket's start too and takes the
middle of the range of slopes that fit), the same loaded test, 2026-12-16:
0 of 6 runs early (the least late sample -0.7 us), against 1 of 6 early
(-91 us) without it.

Every BRACKET pair is late (the reply's whole ms and the bracket's end
only delay it) and the fit's line lies under every point, so the map is
late where the points are; extrapolated from its hull edge it can be
early, and the newest points then lie above the line by at least as
much, which the spread and so `unc_us` covers. Under load, beside 50 busy
loops (12 `test_eye` at once, 20 CPUs) and on 4 CPUs beside 8 busy
threads, 2026-12-21: the largest p99 in 277 runs of each call was 944 us
(spread 1213 us) at 1 kHz and 836 us (spread 663 us) at 500 Hz; in 96
more runs 905.5 us (spread 566 us) at 500 Hz; in 24 runs at load average
29 and 51, 598.4 us (spread 870 us) at 500 Hz.

windows-latest, 2026-12-17, one run at 1000 Hz: p99 past `unc_us`
+450 us, 2 moments of events past it, max error +991 us, spread 849 us;
500 Hz max +1011 us. Not explained: the max error near 1 ms in two
windows-latest runs, against at most 947 us on the Linux desktop (the
reply's time is whole ms; not checked on Windows).

Events: fixation and saccade starts and ends at their own times (not
their arrival), each within 2 ms of the truth. Beside 30 busy threads,
3 of 6 runs had one moment with 2 events 570 to 860 us late at `unc_us`
297 to 360; macos-latest had 4 events past `unc_us` (2026-12-15).
`unc_us` is evidence, not a bound.

### The map at a connect

`test_eye` on 4 CPUs beside 8 busy threads, the fake:

- The recording waits for the BRACKET map: the map came 0 to 43.5 ms
  after RUNNING (12 waits). Until the fit takes a pair the SDK map
  stamps, and under load the first pairs can be too wide: the first 11 to
  29 samples were SDK-stamped in 7 of 16 `test_run` calls.
- After a reconnect to a clock 5 s back, before the new connection's
  BRACKET fit has a map, the fake's SDK estimate (which never decreases)
  stays on the old clock: 21 to 180 of 200 samples were off the new
  clock, 4.5 s early, in 8 of 20 runs.
- Link down: LOST (DISCONNECTED) within 50 ms.
- The tracker's ms wraps 0.6 s into a 500 Hz recording: no gap in
  `dev_ns`, every sample within 1 ms of the truth.

### The clamp

An SDK estimate 500 ms behind, stamping, the fake: more than half the
samples clamped, none more than 250 ms after its time (unclamped, each
would be 500 ms late). The median 0.23 to 0.28 ms after its time idle,
at most 0.32 ms in 36 runs beside 30 busy loops; the latest 0.74 to
0.92 ms after its time in 6 idle runs (3 Release, 3 sanitizers), 17.6 ms
beside 40 busy loops (2026-12-21).

### Marks under load

`test_run`'s marks on the fake, 2026-12-21:

- The time from the reader step's read to the fake's receipt was at most
  2.6 ms in 90,000 marks beside 8 busy loops on CPUs 0 to 3 (load average
  7.0 and 8.3 at the ends of the two runs; one over 0.2 ms).
- Beside 8 busy loops on CPUs 0 to 3, the test pinned there too (load
  average 8.9 to 12.5), the reader, SCHED_OTHER in the test, lost the CPU
  5 to 8 times a second, each time after 2.0 to 2.1 ms of its CPU time (a
  time slice of the kernel's PDS scheduler), and then waited 6 to 13 ms to
  run. In 7 of 8 one-second windows the stalls over 2 ms summed to within
  3.3 ms of the thread's schedstat run-queue wait, so the reader was
  runnable, not asleep or blocked in the header. Of 2,200 mark pairs under
  that load, 36 went out 6 to 10 ms late; each went out at the reader's
  first step after its time.
- A mark 10 ms back usually goes out 10.0 to 10.5 ms after its time (the
  next poll).
- Length: 233 characters refused, 232 with a 4-digit delay sent in 237.
- `yeye_newest()` on a write that never ends: false after 50.2 us.

### Connects, closes and losses

| What | Result |
|---|---|
| Retries on the real clock (the fake, opens of 150 ms that fail, `retry_ns` 100 ms, 1.6 s) | Every failed open closed, the library's thread gone, 2 to 6 tries (4 to 6 on time). Each gap within 1 ms early and 90 ms late; the least late under 40 ms (0.4 to 0.7 ms idle). Beside 50 busy loops on 20 CPUs (12 `test_eye` at once) the least late gap of a run was 49 to 63 ms in 7 runs of 60, the same in 3 runs in a row in one process |
| Retries on a clock the test moves (manual mode, each open held 150 ms) | 4 tries in 1.6 s, each try 100, 200, 400 ms after the last one ended, to the ms |
| `yeye_poll()` while OPENING (manual mode, an open of 300 ms) | the longest 0.007 to 0.1 ms; a calibration started while OPENING ends FAILED (result -1) at the next poll |
| A close 50 ms into an open | waits for the open, then closes the link it made |
| A close during a Pupil connect whose every step the mock answers after 1.5 s, 0.3 s in | 1.2 s (Core and Neon) |
| A Pupil mock that dies | LOST 22 to 33 ms after the last arrival (`alive()` is polled every 50 ms) |
| A Pupil mock that freezes, `silent_ns` 500 ms | LOST 519 to 534 ms after the last arrival |
| Core with `t` answered by 200 digits | LOST 2.5 ms after the last arrival |
| Neon with the glasses unplugged | OPENING, and a TEXT record "connect" with "stream not available" |
| A webcam camera gone (`yeye_cam_lost`, `retry_ns` 1 s) | LOST at the next reader step, FAILED after 1,016 to 1,056 ms |

### Waits on the virtual clock

`test_virtual_clock`, manual mode, `desc.now` reading `yrt_now_ns()` on
ysp/rt.h's virtual clock, a 20 s watchdog on the real clock:

- A connect that never completes: `yeye_wait_running(50 ms)` returns
  `YEYE_ERR_TIMEOUT` after 50 ms of real time and leaves the clock where
  it was.
- A tracker that answers no command or time request: the open's
  `screen_pixel_coords` command on the connect helper ends after 500 ms,
  the first time probe after 5 ms, RUNNING about 0.5 s after the open;
  `yeye_command(100 ms)` and `yeye_record_start(100 ms)` return
  `YEYE_ERR_TIMEOUT` after 100 ms. `busy_ns` is at least 5 ms after the
  probes.
- Threaded, a connect that never completes: the 50 ms wait times out
  after 50 ms of real time with the clock unchanged, and the close ends in
  12 ms. Threaded, the fake on the real counter: RUNNING in 4 ms, 99 to
  101 samples in 100 ms of real time while the clock stands still, the
  close in under 1 ms. Threaded, a close during a 300 ms open: 750 ms (the
  open, then the connect's 500 ms command).
- Manual without `desc.now`: RUNNING in 3 ms; a close while the connect
  helper naps in the connect's command: 450 ms; a tracker that answers
  nothing: the open's command 500 ms, the first probe in `yeye_poll()`
  5.0 ms, `yeye_command(100 ms)` 100.0 ms.
- The webcam on a faked runtime, manual with `desc.now`: 5 frames in
  100 ms of real time, the close in under 1 ms; the fit at 8192 rows: its
  own time 15.8 to 31.9 ms, as the wall clock.
- A Pupil send to a loopback peer that reads nothing, 64 KB chunks with a
  50 ms deadline: `E_TIMEOUT` after 64 chunks, the last 50.0 ms.

### The polls' cost

Scratch benches, gcc 12.2 -O2, pinned to P-cores, load average under 0.9
(2026-12-21, before and after each change, interleaved):

| What | Result |
|---|---|
| Neon's poll over TCP, a sender thread on loopback, 2,000,000 gaze units, timeout 0, `taskset -c 2,4`, 4 runs, load average under 0.5 | 82.0 to 85.9 ns a sample with a `poll()` entry per slot, 80.4 to 83.9 with one per socket. Most samples come from the bytes in hand, which the wait does not touch |
| Core's poll, a sender thread on loopback, 2,000,000 gaze messages, `taskset -c 6,8`, 3 runs | 111.6 to 112.0 ns a sample with the clock after the look, 112.0 to 112.6 with the look after the clock; with a `quiet` flag across the loop, 112.8 to 113.5 against 111.4 to 112.0 |
| Neon's poll over UDP, the same bench, `taskset -c 2,4` | 83.7 to 86.2 ns a sample with the clock after the look, 83.0 to 87.4 with the look after the clock |
| The webcam reader, 10^7 `yeye__cam_read()` calls with no results, the clock `yrt_real_ns()`, `taskset -c 2,4`, 6 runs | No feed 13.34 to 13.56 ns a read, a feed at each read 13.40 to 13.47; with the clock after the look 13.37 to 13.45 and 13.34 to 13.42; with `r_head`, the clock, then `fed`, 13.36 to 13.39 and 13.48 to 13.53. Unpinned runs moved between P-cores and E-cores and varied more than these differences |

### The Pupil backends against the mocks

`tests/eye/run_pupil_tests.py` runs the mocks and compares the samples,
events and MARK records that the public API gives with the mock's log:

- Core: 561 of 561 samples equal (slots, confidence, the 3D pupil of
  528), the device times to the ns; fixation PRESS 8 of 8 and RELEASE 7 of
  7 at their times and positions, blinks 4 of 4, all ONLINE; no
  PROXIMITY; the mark's annotation at the MARK record's time to the ns.
- Neon, formats 105 (UDP) and 17 (TCP): 661 of 661 samples equal, times
  within one RTP tick (worst 10.4 us at 90 kHz), 40 of 40 eye events
  (positions, the saccade's deg/s), PROXIMITY at each change of the worn
  flag, the mark's event at the MARK record's time.
- The official clients decode the mocks' streams to the mocks' logs
  (Core: 1114 messages through pyzmq and msgpack; Neon: 50 gaze, 6 eye
  events, Time Echo and an event per format through
  `pupil-labs-realtime-api`). The official client's own UDP warm-up
  reaches the mock too (5 datagrams a port, as ysp's).
- Core with 600 KB messages: 2 skipped and counted, the rest equal. Pupil
  time from -1.5 s across 0: the map straight (host minus device spread
  0.19 ms).
- An eye-event stream whose SETUP fails leaves gaze RUNNING (401 samples
  in 2 s, `yeye_info.lib` "...; no eye events"). A mock that ends a
  session 2 s after its last request keeps it (GET_PARAMETER at 1.8 s).
- `desc.serial`: a mock that takes another module serial after 200 gaze
  packets and freezes 1.5 s goes LOST, then FAILED at the reconnect, with
  200 samples at LOST and 200 after FAILED; a wrong unit at the first
  connect is FAILED with 0 samples.

### ThreadSanitizer

gcc 12.2, -O1, the fake compiled in, under `setarch -R`, 2026-12-21:

- With a header whose reader looked at `err` in its FATAL path while the
  caller wrote its TIMEOUT message there, `test_fail_message` gave a
  report on `err`. With the reason in `why` and `conn_err`, no report in
  `eye_test` (10 runs) and none in a scratch driver where a second thread
  calls `yeye_state()` in a loop (956,140 FAILED reads) while the main
  thread makes 2,000 rounds of a refused command, a `wait(0)` and a
  `yeye_error()` read on a wrong link version.
- TSan did not report the helper's write of the reason against the
  caller's write, in `test_fail_message` or in a scratch driver: it found
  an order between them. A scratch mutant that writes `err` in
  `yeye_state()` when FAILED (a whole-text copy, and a plain 2-byte store)
  gave no report with the poller thread either: the main thread's locked
  calls order the accesses. The poller checks that the reason reaches a
  thread that made no call; it does not catch that mutant.
- TSan does not model the sequence lock's fences (gcc's `-Wtsan`); no
  report came from the newest slot.
- `test_eye_sdk` under TSan: 1 report, inside libeyelink_core ([The
  library's behavior](#the-librarys-behavior)).
- The webcam: `test_eye_cam` unit runs clean. `test_eye_cam api` with 2
  threads, and with two workers, runs clean only with these suppressions:
  `called_from_lib`, `race`, `mutex` and `thread` for
  `libonnxruntime.so`, and `mutex` for `libstdc++.so` (10 reports:
  `std::condition_variable::wait` on ONNX Runtime's threads, its mutex
  locked in uninstrumented code) and `libc.so.6` (1 report: an ONNX
  Runtime global unlocked by libc at exit). No report is on the header's
  memory.

### The bindings' newest()

`Tracker.newest()` from CPython 3.12 on the fake: 126.9 ns a call
(2026-12-13; the C call 6.6 ns). With `Sample.flags` a `SampleFlag`
member: 201.2 and 199.4 ns, against 201.4 and 204.0 ns with a plain int
(2026-12-14, Linux 6.11.5 Liquorix, CPython 3.12.14 from uv, `bench.py`
1,000,000 calls x 5 runs, the two builds run in turn twice, load average
0.17): the member costs nothing measurable. Both are above the 126.9 ns
of 2026-12-13; the cause (the interpreter's build, the CPU's clock) was
not looked into.

### The mouse emulation's cost

`test_eye_mouse --measure`. Run A: 2026-12-14, gcc 12 Release -O3,
another job's `eye_test` busy on about 1.5 cores, load average 1.4 to
2.2, nothing else measuring, three runs. Run B: 2026-12-21, gcc 12.2 -O2,
`taskset -c 2,4`, load average under 0.9, 3 runs.

| What | Result |
|---|---|
| The backend's `read()` per sample, no knobs | A: 19.0 to 19.3 ns. B: 19.1 to 19.2 ns |
| The same with noise 2 px and dropout 1 % (two Box-Muller deviates per sample: `log`, `sqrt`, `cos`, `sin`) | A: 70.2 to 70.8 ns |
| A whole reader step per sample (stamp, stream ring, newest slot, PROXIMITY, the sink), one poll per sample | A: 152.1 to 152.9 ns, with noise and dropout 206.2 to 207.5 ns. B: 174.5 to 175.2 ns |
| The reader's take of feeds into its pending list | A: 17.4 ns a feed (1000 feeds 125 us apart, 1 s latency at 2 kHz, best of 20) |
| The reader at 1000 Hz, poll 500 us, 10 s | A: the reader's steps 0.11 to 0.14 % of one core. 2026-12-13 (Release -O3, load average 1.4 to 1.8): process CPU 0.87 to 0.90 %, the main thread asleep, the rest the 2,000 wake-ups a second; 999.8 to 1000.7 Hz, latency at most 1.49 ms |

### The mouse emulation's behavior

`test_eye_mouse` on a test clock, then real threads:

- Clock: +100 ppm, offset -900 s, 30 s: every sample after 10 s within
  0.5 ns of the truth, before it within 2,945 ns; fitted -99.9900 ppm (the
  truth -99.99000 ppm); `yeye_map_time()` within 50 ns; latency max under
  1 ms. Threads, 1000 Hz, two feeders for 8 s: 8,002 samples, no gap, no
  torn position, the map within 1 to 2 ns after 6 s (offset 7 s,
  -50 ppm), the close 0.05 to 0.5 ms while both feed.
- Detector: a 500 px step at 300.25 ms gives FIXATION RELEASE at 300 ms,
  SACCADE PRESS at 301 ms, RELEASE at 320 ms with 694.4 deg/s; 21 px in
  one step makes no saccade, 22 px one (the threshold is 21.6 px over
  20 ms); a 200 px/s drag from a 125 Hz mouse: no saccade over 20 ms, 100
  or more over 1 ms.
- Knobs: noise 5 px gives an SD of 4.85 to 5.15; dropout 10 % drops 9.3
  to 10.7 %; the detector is unaffected; one seed repeats the run.
- Calibration: the 36 px offset found with errors 0; a drift check 10 px
  off reads 0.28 degree; with noise 20 px (and dropout 20 %) the error is
  0.01 to 0.2 degree.
- `eye_mouse_gaze --sim` (the simulated display, manual mode, a scripted
  pointer): the calibration RESULT 0 with 0.00 degree error and OFFSET
  30.0,-20.0; after it the gaze equals the pointer (0.000 px); a 150 ms
  blink gives one BLINK pair; the validation 0.00 degree.

### The webcam against its references

2026-12-14, ONNX Runtime 1.32.0 (the release archive), the models of
`tools/vendor_eye_cam.py`. No camera: the inputs are the saccade.js
fixtures and two clips of a face (384 and 768 px wide) that
`tools/vendor_eye_cam.py --test-data` writes. The bounds are the tests'.

| Check | Result |
|---|---|
| The eye strip against saccade.js's `crop.ts` | Bit-exact: `tests/eye/cam_crop_diff.mjs` runs `crop.ts` under Node on 600 generated cases (seed 7) and on the fixtures; every pixel equal. Also with `-O3 -march=native -ffp-contract=fast` (the CLAHE code turns contraction off) |
| The ridge against NumPy | Kernel within 2.7e-9 |
| The drift check on the unit test's fake clock | A point 40 px off: 0.8 degree and an offset of -40 px (-39.8 measured) |
| The landmarks against MediaPipe 0.10.21 (`tests/eye/cam_reference.py`) | IMAGE mode: mean 0.00 px, max 0.01 px (the test's bounds: mean 0.01, max 0.05). VIDEO mode (the default, with the filter): mean 0.01 to 0.02 px, max 0.12 to 0.14 px, with 1, 2 and 4 threads (bounds: mean 0.03, max 0.3) |
| The embedding against Python's ONNX Runtime | max 4.98e-10 on 7 strips, `cal_weight` 4.98e-11 (bounds: 1e-6 and 1e-7) |
| The float16-compute embedding (`eye_embedding_fp16.onnx`) against the float32 one | `yeye_info.model` names it `eye-embedding@1.0.0+fp16`; on the 100 strips of the two clips, max 0.0015, relative difference mean 0.0006, `cal_weight` 0.0003 (bounds: 0.005, 0.002, 0.001). ONNX Runtime's CPU provider runs float32 kernels between casts, so this is the weights' rounding |
| The float16-storage models against the float32 files | `cam_run` on the 823 frames of the 384 px clip, VIDEO and IMAGE mode: the face models' records (landmarks, box, strip) equal bit for bit. The embedding (the strips of the two clips): the published float32 file against the float16-storage copy max 0.00087, relative difference mean 0.0004, `cal_weight` 0.00013; the float16-compute copy against it 0.0011, 0.0004, 0.0002 (bounds: 0.005, 0.002, 0.001). On the clip's 815 strips: max 0.0013, cosine 1.000000, relative L2 0.0004, `cal_weight` 0.00016; the gaze of a synthetic calibration moves 0.1 px median, 0.5 px max (own map). Time (`cam_run`, `taskset -c 2,4`, 2 threads, two rounds started at load average 1.4): the connect's load 114 to 118 ms with the float32 files, 92 ms from the float16-storage folder, 89 to 90 ms from the bundle; the stages within 0.3 ms (a tracked frame 28.35 and 28.37 ms with the float32 files, 28.67 and 28.25 ms with float16 storage) ([eye_cam_models.md](eye_cam_models.md#applied-in-eyeh-v050)) |
| The model bundle | `test_eye_cam ort`: the bundle opens (901 ms, load average about 9) and gives the folder's embedding bit for bit on 20 strips; `yeye_info.model` `eye-embedding@1.0.0+fp16w` |
| Strips from MediaPipe's landmarks against ours | box edges within 1 px; strip mean 0.26 levels; embedding relative difference mean 0.002, max 0.089 |
| The legacy FaceMesh's indices against the Tasks model | Landmarks 0 to 467 lie 0.76 px apart on average (face 384 px wide), against 1.83 px from each point to its nearest other landmark; 79.8 % are nearest their own index. The indices match, as saccade.js's export notes say |

### Webcam stage times

From `test_eye_cam ort DIR THREADS 30` on the face clips (2,250 frames a
run; the detector runs once per clip in VIDEO mode), pinned with
`taskset` to one thread of separate P-cores, machine load average 0.4 to
1.6 (other builds started during the 4-thread run), 2026-12-14:

| Intra-op threads | Detector | Landmarks | Strip | Embedding | A tracked frame (landmarks, strip, embedding; medians) |
|---|---|---|---|---|---|
| 1 | 1.5 ms | 9.8 ms (p95 10.0) | 0.18 ms | 36.1 ms (p95 36.5) | 46.0 ms |
| 2 | 1.5 ms | 7.6 ms (p95 7.8) | 0.18 ms | 19.8 ms (p95 20.1) | 27.6 ms |
| 4 | 1.5 ms | 7.5 ms (p95 9.2) | 0.18 ms | 13.9 ms (p95 17.0) | 21.6 ms |

The detector is only on the first frame and after a loss, so a tracked
frame costs landmarks, strip and embedding. With 1 thread a frame takes
46 ms (`test_eye_cam api`, the worker's total, mean 46.1 ms, p99
47.0 ms): a 30 fps camera loses about 3 frames in 10. With 2 threads it
takes 27.6 ms, inside 33 ms with 5 ms to spare; that is the default. The
E-cores were not measured on a quiet machine.

### Webcam: two workers

Offline, 2026-12-14: a harness on the backend's own functions (the face
stages on one thread, the embedding on another, one frame handed over at
a time; not in the tree) on 400 frames of the 384 px clip, `taskset -c
0,2,4,6,8,10` (one thread of each P-core), load average 1 to 1.5. With 1
intra-op thread a model, 35.6 ms a frame against 46.0 serial (28.1
against 21.7 frames a second); with 2, 19.5 ms against 27.9 (51.3
against 35.9 frames a second). A frame's own latency does not shrink: its
face stages and its embedding still run one after the other.

`test_eye_cam api`, the backend with ONNX Runtime: a camera at 4 times
the clip's rate (100 fps, 1.5 s): one worker processed 55 frames
(embedding 20.0 ms p50), two workers 74 (queue 0.3 ms p50, under a
quarter of the embedding: the pacing). The two workers' CPU time
1,728 ms and the pools' 1,301 ms in 2 s at 25 fps. With one worker, the
pools' CPU time was 0.71 to 0.82 of the worker's (1 to 6 runs at once;
2.2 with spinning on). Alone, a strip waits 0.4 ms against a bound of
6.1 ms (half of what an unpaced face worker would make it wait).

### Webcam: the API test under load

`test_eye_cam_api` failed now and then on a loaded machine (other
builds beside `ctest -j8`) and passed alone. Reproduced 2026-12-14,
Release (`linux` preset): copies of the test run at once beside a
process of N busy SCHED_OTHER threads; other work raised the load
average at times. The 1-minute load average is the range over the runs.
The first column is a header with one worker that took a stall's GAP
from the results' capture times; the second has two workers and the same
GAP; the third is the current header and test.

| Load | One worker, GAP from results | Two workers, GAP from results | Current |
|---|---|---|---|
| `ctest -j8`, alone | | 0 of 13 runs failed (load 3 to 20) | 2 of 9 with the session opened on CPU 0; 0 of 6 once reopened (load 1 to 7) |
| 20 threads, 2 at once | | 0 of 10 (0.4 to 23) | |
| 30 threads, 2 at once | | 0 of 6 (7 to 32) | |
| 40 threads, 2 at once | | 0 of 4 (29 to 41) | |
| 40 threads, 4 at once | 0 of 8 (47 to 54) | 4 of 8 (8 to 39) | 0 of 8 (1 to 39) |
| 60 threads, 3 at once | 9 of 9 (7 to 60) | 2 of 9 (8 to 61) | 0 of 9 (36 to 64) |
| 80 threads, 4 at once | | | 0 of 8 (43 to 80) |

The pipeline gets its fair share of the CPUs and no more: beside 40
busy threads with 2 runs at once it processed 3 to 4 frames a second of
the 25 fed (a tracked frame's embedding 88 to 117 ms against 20 to 36 ms
alone), with 1 intra-op thread as with 2; 4 runs at once, 1 to 2 a
second. The test's own feed loop was never more than 40 ms late
(instrumented runs: `ctest -j8`, 40 threads with 2 and 4 at once). What
failed, and what the test checks:

- **The GAP and stall counts**: a header that took a stall's GAP from
  the results' capture times counted the holes a starved worker left as
  stalls: 14 GAP records for 4 feed gaps in one run. The header takes the
  gap from the feed. The test counts the feed's own gaps over 1 s by
  capture time: the GAP records must equal that count, at least 3 (the
  pauses), and the stall count lie between the gaps over 0.98 s and over
  1.02 s (the reader times a stall by its own clock).
- **The calibrations**: 300 ms windows at a few frames a second leave
  targets without frames; under 7 of 13 the fit fails ("too few frames
  with a face: 6 of 13 targets"). The test measures the share of the
  frames fed that the pipeline processed during each procedure. At 0.5 or
  more (3.75 frames a target) the procedure must end DONE, and a
  calibration with 0.9 or more must have frames on all 13 targets; below
  0.5, FAILED for too few frames is said and accepted, a first
  calibration is tried up to 3 times, and the checks that need its map
  (the gaze, the validation, the kept map) run only once one fitted. In
  the runs above calibrations fitted at shares from 0.09 to 0.44 and
  failed at 0.19 and below: below 0.5 the share does not decide the
  outcome, so the test does not judge it.
- **The newest sample's age**: the latency reached 3 s (a 1 s bound
  failed in 9 of 9 runs under 60 threads with one worker). The sample's
  time must lie between the run's first and last capture times fed.
- **The pacing**: the queue's median under a quarter of the embedding's
  failed with 8 to 10 strips at a strip a second. The fast camera runs
  until 40 strips (15 s at most) and the bound comes from the same run:
  a strip waits under half of what an unpaced face worker would make it
  wait (the embedding's median minus the landmarks'); with fewer than 40
  strips it is said, not judged.
- **The camera gone**: LOST comes once the workers finish their frame
  (27 to 318 ms beside 40 busy threads), FAILED 1,000 to 1,015 ms after
  it. The test waits up to 30 s, and FAILED must come more than 0.5 s
  after LOST (the retry, not at once).
- **The reader held until a result is lost**: at a frame a second the 32
  results do not fill in 20 s. The test waits up to 60 s, and a run with
  no loss must show fewer than 32 results waiting.
- **The reader on CPU 0**: a test that pinned itself to CPU 0 to open
  the session that checks the pools' CPUs, and kept that session, put
  its reader (SCHED_FIFO 1, its CPUs the opener's) on CPU 0 only. Under
  `ctest -j8`, `test_net` puts a SCHED_FIFO 1 thread on CPU 0 for about
  5 s, and threads of equal priority do not preempt each other. Sampled
  every 50 ms with `ps` in 6 runs: `test_net`'s thread runnable on CPU 0
  in 61 samples over 5 s of each run, and the reader runnable (not
  sleeping) in 63 to 65 samples each. The 2 failing runs: 55 results
  lost and a 1.6 s stall not seen while it lasted (`stalled_since` 0,
  the count and the GAP records right); and a calibration across the 2 s
  stall with frames on all 13 targets (result 0, not 1), because the
  reader steps the targets and did not run during the stall. The test
  closes that session and opens the main one again from the launch mask;
  its reader then ran on 15 and 17 of the 20 CPUs in two runs and was
  runnable in 1 to 3 samples a run. A rig whose frame thread opens the
  tracker has the same exposure: see "Left open" in the CPU affinity row
  of [Decisions: the webcam](#decisions-the-webcam).

Not reproduced: a run that stayed LOST for 5 s (the workers' join under
heavier load is the likely cause; the test waits 30 s). A run with 94
lost results, seen once before the cause above was found, matches it:
the same pinned reader, and the same `ctest -j8` neighbors.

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
  is compiled by CI only; the mock runs skip on Windows. The
  one-entry-per-socket wait is checked on Linux under an emulation of
  macOS's `poll()` rule (from XNU's source), not on macOS; CI's
  `test_eye_pupil` on macos-latest is the only macOS run. Whether
  Windows' `WSAPoll()` gives each duplicate entry its result is not known;
  the wait does not pass it one.
- **Pupil Capture's world camera size.** Core's gaze stays normalized;
  `scene_w` and `scene_h` are 0, because Pupil Remote does not report the
  world camera's resolution.
- **Core's 2D pupil.** Only `diameter_3d` (mm) goes into samples; the 2D
  detector's diameter in eye-image pixels is decoded and not passed on.
- **The MEX binding.** Syntax-checked with gcc against MATLAB R2024a's
  headers only; no MEX build runs on the Linux desktop. CI builds it and
  runs `test_mex_eye.m` in MATLAB and Octave.
- **The rig profile.** `ysp/rigfile.h` names a tracker in a role
  (families `eyelink`, `pupil_neon`, `pupil_core`; the key is the
  address) and fills the desc (`yrig_eye_desc()`; docs/device.md, "How-to:
  name an eye tracker and a VPixx device in the rig profile"); a Neon
  key's optional serial goes to `desc.serial`. The player opens
  the role, records for the session, writes every sample to
  `streams/<role>.csv` and sends a role's codes as marks (docs/player.md,
  "How-to: use an eye tracker or a VPixx device"). Not done: a loopback
  tool for a role's mark latency and gaze bounds. The player opens an
  EDF on an EyeLink role and copies it into the data set at the end
  (docs/player.md, "The tracker's file"; rig option `edf` in
  `ysp/rigfile.h`). It copies no Pupil Labs recording.
  `ysp/rigfile.h` keeps a role's `commands` (`eyelink`,
  `pupil_core`) and `restore` (`eyelink`) as rig options, and
  `yrig_eye_desc()` puts them in `desc.commands` and `desc.eyelink_restore`.
- **The TRACKPixx.** No backend and no rig-profile family: it needs an
  `ysp/eye.h` backend on libdpx's TPx functions first: the gaze stream
  belongs to `ysp/eye.h` (docs/dpx.md, "TRACKPixx").
- **IPv6 on Neon.** The Neon client writes the host bare into its HTTP
  `Host` header and its RTSP URL (`Host: %s:%d`, `rtsp://%s:%d/`), so an
  IPv6 address gives a malformed request. The rig profile refuses an IPv6
  `pupil_neon` key. Brackets around an IPv6 host would fix it.
- **The mouse emulation in the rig profile.** No family yet. It fits as
  a backend choice of the eye-tracker families (its knobs as keys): a
  development machine's profile then gives the emulation where the rig's
  gives the tracker, and the program, which may feed the mouse always,
  does not change.
- **The mouse emulation in a window.** `eye_mouse_gaze` was built and
  run with `--sim` only; its window mode, with a real mouse and SDL's
  event times, was not run. Windows and macOS: compiled by CI only.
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
- **The embedder's failure.** An ONNX Runtime error on the embedder
  sets its own flag, which `alive()` reads as it reads the face
  worker's; no test makes the embedding fail alone, and no mutant covers
  it.
- **`ort_api_base` in the bindings.** A host that links ONNX Runtime
  itself cannot hand its `OrtApiBase*` to `ysp-eye` or `ysp_eye`; they
  load the runtime by path ([bindings.md](bindings.md#eye-trackers-yspeye-ysp_eye)).
- **The model bundle as a release asset.** `tools/vendor_eye_cam.py
  --bundle` makes the bundle from the upstream files. Publishing it as a
  ysp release asset, so that the script fetches one file and checks one
  hash, needs a release; none was made.
- **The faster embedding (`qdq8conv_fp16w`).** Not shipped. It needs
  `onnxruntime.quantization` at vendor time (not the standard library),
  calibration strips of several people and cameras (only one clip is
  here), and a camera run with targets
  ([eye_cam_models.md](eye_cam_models.md#applied-in-eyeh-v050)).
- **A reduced-operator ONNX Runtime.** Not built here; the trade and the
  plan are in [eye_cam_models.md](eye_cam_models.md#applied-in-eyeh-v050).
  The bundle reader takes any member bytes the runtime accepts, so ORT
  format models in a bundle need no change to `ysp/eye.h`.
- **Calibration along a moving target.** The header has step 1 of
  [eye_targets_design.md](eye_targets_design.md): target onsets, a
  record per target and the webcam's drift check. Path calibration (a
  target that moves while frames are taken) and the player's and the
  format's side are not built.
- **The webcam in a real browser with a camera.** `webcam.html` ran in
  headless Firefox 128 only, on Firefox's fake camera and on a clip of a
  face drawn to a canvas (web.md, "Inference in the browser"). Chrome,
  Safari, a phone, WebGPU and a real face were not tried.
