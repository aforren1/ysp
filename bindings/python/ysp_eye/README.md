# ysp.eye Python binding

A CPython extension that wraps [ysp/eye.h](../../../include/ysp/eye.h):
EyeLink, Pupil Labs Neon and Pupil Labs Core trackers, a webcam, and a
mouse emulation, on the ysp_rt clock.
It gives the newest sample, a stream of every sample, fixation, saccade
and blink events, marks, commands, recording, the tracker's data file and
calibration. It uses the Limited API (one abi3 wheel per platform for
CPython 3.11+). It needs `ysp-input`, the owner of the input sets
(`Kind`, `EventType`, `EventFlag`, `Tier`; docs/bindings.md, "Shared
sets"). The distribution is
`ysp-eye`, the module `ysp.eye` (PEP 420 namespace `ysp`, no
`__init__.py`). Its version is the header's, with a fourth number for a
change of the binding alone (docs/bindings.md, "Versions"). It ships a type
stub, so mypy, pyright and editors check and complete the calls (see
"Types" below).

The design decisions and the measurements are in
[docs/bindings.md](../../../docs/bindings.md#eye-trackers-yspeye-ysp_eye).

## Build and install

```sh
pip install .                         # from this directory
```

`setup.py` finds the headers in the repository's `include/` and the fake
libeyelink_core in `tests/adapt/`. A build outside the tree (an sdist,
cibuildwheel) needs copies next to `setup.py`: `eye.h`, `rt.h` and
`input.h` in `include/ysp/`, `eye_fake_eyelink.h` in `include/`, and the
enum tables of `bindings/share/` in `include/share/` (see `MANIFEST.in`).
The extension also compiles `ysp_eye_bind.h`, the event queue, the fake's
controls and the enum tables that the MEX binding shares.

An EyeLink needs the SR Research EyeLink Developers Kit (libeyelink_core),
loaded at run time; `lib_path` gives its path when the default search does
not find it. A Pupil device needs only its network address.

## How-to: record trials with marks

```python
import ysp.eye as ye

eye = ye.Tracker(ye.Backend.EYELINK, address="100.1.1.1", screen=(1920, 1080))
if not eye.wait_running(10.0):
    raise SystemExit(eye.error)
eye.file_open("S01.edf")             # 8.3 name on the Host PC
eye.record_start()
onset = flip()                       # the stimulus onset, seconds on ye.now()
eye.mark("TARGET_ON", onset)         # stamped at onset, also after the fact
...
eye.record_stop()
eye.file_close()
eye.file_receive("", "data/S01.edf") # "" is the file opened last
eye.close()
```

A Neon opens with `ye.Tracker(ye.Backend.PUPIL_NEON, address="192.168.1.20")`,
a Core with `ye.Tracker(ye.Backend.PUPIL_CORE, address="127.0.0.1")`. Both send samples without
a recording; EyeLink sends them only while it records.

## How-to: draw at the gaze

```python
while running:
    s = eye.newest()                 # None until the first sample
    if s is not None and s.flags & ye.SampleFlag.LEFT:
        draw_cursor(s.x_left, s.y_left)
    flip()
```

`newest()` copies the newest sample out of the header's lock-free slot. It
costs 0.13 us from Python (the measurement is in docs/bindings.md), so
call it every frame. Check `s.t` against `ye.now()` when the gaze must be
fresh: the sample can be up to one tracker period old, plus the link's
delay.

## How-to: get every sample

```python
cols = eye.samples()                 # all since the last call
t = cols["t"]                        # array.array('d'), seconds
x = cols["x_left"]                   # array.array('f')
import numpy as np                   # optional
x = np.asarray(cols["x_left"])       # a view, no copy
```

The stream ring holds `stream=` samples (16384 by default, 8 s at 2 kHz).
Drain it at least that often; `stats()["stream_dropped"]` counts the
samples a full ring lost. `samples()` works after `close()` too, for the
samples left in the ring.

## How-to: calibrate

The caller draws the targets and drives a poll loop. The tracker decides
when a target is done.

```python
eye.cal_start(ye.CalWhat.CALIBRATE)  # VALIDATE, DRIFT (with x, y)
seen = 0
while True:
    c = eye.cal_poll()
    if c.state is ye.CalState.RESULT:  # EyeLink: the result screen
        print(c.err_mean, c.err_max, c.message)
        eye.cal_accept()             # keep; cal_stop() discards
    elif c.state in (ye.CalState.DONE, ye.CalState.FAILED, ye.CalState.ABORTED):
        break
    elif c.visible and c.target_seq != seen:
        seen = c.target_seq
        draw_target(c.x, c.y)        # display pixels
    flip()
```

`cal_accept()` at a target accepts it (the operator's space bar);
`cal_key(code)` sends any other key.

After the flip that first draws a target, give its onset (seconds on
`ye.now()`, from the flip's record) with `eye.cal_shown(c.target_seq,
onset)`. The webcam then starts the target's capture its settle time
after the onset, not after the reader put the target up. EyeLink and
the mouse emulation keep the onset in the target's record only. The
call returns `False` when `cal_poll()` no longer shows that target (the
procedure moved on before the flip), and raises `Error` with
`ErrorCode.NA` on Core and Neon. A Core calibration ends DONE without
a RESULT. A Neon has no calibration: `cal_start` queues, and `cal_poll`
reports `CalState.FAILED` with `stats()["last_result"]` `ErrorCode.NA`.

## How-to: run without a tracker

The `Backend.MOUSE` backend makes a tracker from positions that you feed: samples,
events, clock pairs and a calibration, with no device. A program written
for a tracker runs on it unchanged.

```python
eye = ye.Tracker(ye.Backend.MOUSE, screen=(1920, 1080),
                 mouse={"offset_x": 30, "noise_px": 2, "latency": 0.002})
eye.wait_running(1.0)
for x, y, t in pointer_events():     # display pixels, seconds on ye.now()
    eye.mouse_feed(x, y, t)
eye.mouse_feed(float("nan"), float("nan"), blink=True)   # the eyes close
```

Each sample holds the newest feed at or before its time. The knobs, all
off by default: `rate_hz` (1000), `eyes` (an `Eye`: `BOTH`, `LEFT`, `RIGHT`),
`ppd` (36), `noise_px`, `offset_x`, `offset_y`, `dropout`, `latency`,
`clock_offset`, `drift_ppm`, `sacc_deg_s` (30), `vel_window` (0.02),
`seed`. Times are in seconds. A calibration needs `screen=`: nine targets,
and the result keeps an offset correction. The rules are in
[docs/eye.md](../../../docs/eye.md), "The mouse emulation".

## How-to: track gaze with a webcam

`Backend.WEBCAM` runs saccade.js's models on ONNX Runtime
([docs/eye.md](../../../docs/eye.md), "The webcam backend"). The frames
come from your camera code (OpenCV, PsychoPy, a capture card): the
tracker does not open a camera. Get the runtime and the models with
`tools/vendor_eye_cam.py --write`.

```python
import cv2
cap = cv2.VideoCapture(0)
eye = ye.Tracker(ye.Backend.WEBCAM, screen=(1920, 1080),
                 lib_path="third_party/onnxruntime/linux_x64/libonnxruntime.so",
                 cam={"model_dir": "third_party/eye_cam/models", "ppd": 36})
eye.wait_running(10.0)
ok, frame = cap.read()
eye.cam_feed(frame, ye.now(), format=ye.PixelFormat.BGR24)   # OpenCV gives BGR
```

1. Open the tracker. Without `lib_path`, it loads the runtime from
   `$YSP_ONNXRUNTIME_PATH`, then the platform's names. Without
   `model_dir`, it reads `$YSP_EYE_CAM_MODELS`.
2. Feed each frame with its capture time in seconds on `ye.now()`. With
   `t=None`, the time is the time of the call.
3. Calibrate with `cal_start(ye.CalWhat.CALIBRATE)` and `cal_poll()`, as
   for the other backends, and feed the frames during the calibration.

`cam_feed()` takes any object with the buffer protocol that holds an
H x W x 3 or H x W x 4 array of `uint8`: a NumPy array or any view of one
(a crop, a flipped or a transposed view, a channel slice), an OpenCV
`Mat`, a `memoryview`. The binding reads rows of tight pixels in place,
also a crop of rows and columns, and the header copies the frame into its
queue: 30 us at 640 x 480 and 96 us at 1280 x 720 (Intel Core i5-14500,
one core). A flipped, transposed or channel-sliced view costs one more
copy into C order. The format is `RGB24`
for 3 channels and `RGBA32` for 4, unless you give `format=`.

The `cam=` keys are the fields of `yeye_cam_desc`, with times in
seconds: `model_dir` (a folder, or a bundle file), `max_w` and `max_h` (the largest frame; 1280 x
720), `threads` (ONNX Runtime threads per model; 2), `settle` (1.0) and
`capture` (0.5) for each calibration target, `ppd` (for the errors in
degrees), `lambda` (the ridge; 3), `max_rows` (2048), `image_mode`
(the detector on each frame, no smoothing), `cpus` (a list of CPU
numbers, Linux only), `workers` (2; 1 runs all stages on one thread). A
key that you do not give takes the header's default. An unknown key
raises `ValueError`. `ort_api_base` is not bound: use `lib_path`.

`cam_stats()` gives the counters (`fed`, `refused`, `dropped`,
`processed`, `faces`, `lost`, `stalls`, `rows`), `calibrated`,
`latency` and `stalled_since` (seconds; `None` when no stall), and
`stages`: one dict per stage (`wait`, `detector`, `landmarks`, `strip`,
`embedding`, `total`, `queue`) with `n`, `mean`, `p50`, `p99` and `max`
in seconds. After `close()`, it gives the counters at the close.
`cam_lost(why)` makes the tracker FAILED with `why` as its error, for a
camera that stops.

## Types

Every closed set of values is an `enum.IntEnum` (`IntFlag` for a set of
flags) of the module, made from the table in `ysp_eye_bind.h` that the MEX
binding reads too. There is one spelling for each value:

- An argument takes the member only: `Tracker(ye.Backend.EYELINK)`,
  `clock=ye.Clock.SDK`, `cal_start(ye.CalWhat.DRIFT, x, y)`,
  `mouse={"eyes": ye.Eye.LEFT}`, `format=ye.PixelFormat.BGR24`. A name (`"eyelink"`), a bare int or a
  member of another enum raises `TypeError`, for example
  `backend: expected ysp.eye.Backend, got str`.
- A scalar result is the member: `state`, `record_state`, `backend`,
  `info()["backend"]`, `"eyes"`, `"units"`, `"pupil_unit"`,
  `stats()["state"]`, `"record"`, `"last_result"`, `source()["kind"]`,
  `"tier"`, `Cal.state`, `Cal.what`, `Sample.flags`, `Error.args[1]`.
  Compare with the member (`eye.state is ye.State.RUNNING`); the name is
  `member.name`.
- The numeric columns and the event fields stay plain ints, for speed:
  the `flags` column of `samples()` has `SampleFlag` values, an `Event`'s
  `control` `EyeControl`, `code` `Eye`, `mods` `EventMods`, `kind`
  `ysp.input.Kind`, `type` `ysp.input.EventType`, `flags`
  `ysp.input.EventFlag` and `stamp` `ysp.input.Tier` values. An
  IntEnum member equals its int, so `e.control == ye.EyeControl.SACCADE`
  works.

`info()["eyes"]`, `"units"` and `"pupil_unit"` are `None` until RUNNING,
and `Cal.what` is `None` before the first `cal_start()`.

The wheel installs `ysp-stubs/eye.pyi` (PEP 561's stub-only layout), with
the types of every class, method and result, and the docstrings. mypy and
pyright then refuse `Tracker("eyelink")` before the script runs, and an
editor completes `ye.Backend.` and the keys of `info()`. The dicts of
`stats()`, `info()`, `source()` and `samples()` are `TypedDict`s in the stub
(`_Stats` and the others: names of the stub only, not of the module).

## Reference

| Name | What it is |
|---|---|
| `Tracker(backend, *, address=None, port=0, role=None, device=1, lib_path=None, dummy=False, screen=None, gaze_events=False, stream=16384, queue=4096, clock=Clock.BRACKET, msg_offset=MsgOffset.TEXT, probe=None, max_width=None, retry=None, silent=None, poll=None, no_elevate=False, neon_tcp=False, fake=False, serial=None, mouse=None, cam=None, eyelink_restore=None, commands=None)` | Opens a tracker and starts its reader thread. `backend`: a `Backend`. `screen=(w, h)` in display pixels. `stream=0`: no ring. `fake=True`: the fake libeyelink_core (`EYELINK` only). `serial` (Neon only): the module serial to accept; another unit at the address makes the tracker `FAILED` before a sample. EyeLink, Core and the emulation report no serial, so `serial` on those raises `Error`. `mouse=`: a dict of the emulation's knobs (`MOUSE` only). `cam=`: a dict of the webcam's settings (`WEBCAM` only). `eyelink_restore=` (0.8.0, `EYELINK`; `MOUSE` takes it and saves nothing): up to 16 tracker variable names that the first connect reads before any command, and that `close()` writes back. `commands=` (0.7.0, `EYELINK` and `PUPIL_CORE`; `MOUSE` logs and ignores them): up to 16 commands sent at each connect after the header's own; a refused one is logged and counted in `stats()["commands_failed"]`, and the connect goes on |
| `Tracker.wait_running(timeout)` | `True` when `RUNNING`, `False` on timeout; raises `Error` when the tracker ends `FAILED` |
| `Tracker.newest()` | The newest `Sample`, or `None` |
| `Tracker.samples(max=0)` | The stream's samples as a dict of `array.array` columns |
| `Tracker.events(max=0)`, `Tracker.wait(timeout, max=0)` | The queued events as a list of `Event`; `wait` blocks until one is there, the timeout, or `close()` |
| `Tracker.clear()`, `Tracker.pending` | Drop the queued events; the count queued |
| `Tracker.mark(text, t=None)` | Queues a mark stamped at `t` (default now); returns its number. Any thread |
| `Tracker.command(text, timeout=1.0)` | Sends a tracker command; returns the reply, or `None` with `timeout=0` (queued) |
| `Tracker.eyelink_read(name, timeout=1.0)` | 0.8.0, EyeLink: the value of a tracker variable (`'sample_rate'`, `'screen_pixel_coords'`) as the tracker writes it; `None` with `timeout=0`. `Error` with `ErrorCode.TRACKER` for a name the tracker does not know, `ErrorCode.NA` on other backends and the library's simulation |
| `Tracker.pupil_core_notify(subject, payload=None, timeout=1.0)` | 0.8.0, Pupil Core: a notification through Pupil Remote, topic `notify.<subject>`. `payload`: the other keys as one msgpack map in bytes (`msgpack.packb({...}, use_bin_type=True)`), at most 1024 bytes; eye.h writes `subject`. `Error` with `ErrorCode.ARG` for a subject or payload refused, `ErrorCode.NA` on EyeLink, Neon and the webcam; the mouse emulation logs it and ignores it |
| `Tracker.eyelink_saved()` | 0.8.0, EyeLink: what the first connect read for each name of `eyelink_restore=`: a dict of name to value, `None` for a name the tracker refused, did not answer, or whose value is too long to write back. `Error` with `ErrorCode.STATE` before the first connect has read them |
| `Tracker.record_start(timeout=2.0)`, `.record_stop(timeout=2.0)`, `.record_state` | The recording; `record_state` is a `RecordState` |
| `Tracker.file_open(name, timeout=5.0)`, `.file_close(timeout=5.0)`, `.file_receive(src, dest, timeout=120.0)` | The tracker's data file; `file_receive` returns the bytes written |
| `Tracker.cal_start(what, x=0.0, y=0.0)`, `.cal_poll()`, `.cal_accept()`, `.cal_key(key)`, `.cal_stop()` | Calibration, validation and drift check (`what`: a `CalWhat`); `cal_poll` returns a `Cal` |
| `Tracker.mouse_feed(x, y, t=None, *, blink=False, lost=False)` | `MOUSE`: the position in display pixels at `t` (default now). `blink`: the eyes are closed; `lost`: out of view. Any thread |
| `Tracker.cam_feed(frame, t=None, *, format=None)` | `WEBCAM`: one frame (a buffer of H x W x 3 or 4 `uint8`) captured at `t` (default now). `format`: a `PixelFormat`. Raises `Error` for a frame that the header refuses (`BUSY`: another thread is in `cam_feed`) |
| `Tracker.cam_lost(why=None)` | `WEBCAM`: the camera stopped; the tracker goes `FAILED` with `why` |
| `Tracker.cam_stats()` | `WEBCAM`: the feed's counters and the stage times (see "How-to: track gaze with a webcam") |
| `Tracker.map_time(dev_ns)` | A device time (ns) on the ysp_rt clock in seconds, or `None` before the fit |
| `Tracker.stats()`, `.info()`, `.source()` | Counters and clock fits; the tracker's model, units, rate and `serial` (Neon's module serial; `""` for EyeLink and Core, which report none); the events' source entry |
| `Tracker.close()` | Stops a recording, closes the file and the link, and ends the reader. Twice is harmless |
| `Tracker.state`, `.error`, `.is_open`, `.backend`, `.role`, `.address`, `.device`, `.fake` | Status and the opened desc; `state` is a `State`, `backend` a `Backend` |
| `Sample` | A structseq: `t`, `t_ns`, `dev_ns`, `x_left`, `y_left`, `x_right`, `y_right`, `pupil_left`, `pupil_right`, `q_left`, `q_right`, `ppd_x`, `ppd_y`, `seq`, `flags` (a `SampleFlag`), `unc` |
| `Event` | A structseq: `t`, `t_ns`, `device`, `control`, `code`, `mods`, `kind`, `type`, `flags`, `stamp`, `unc`, `x`, `y`, `value`, `aux`, `ticks` (plain ints; see "Types") |
| `Cal` | A structseq: `state` (a `CalState`), `what` (a `CalWhat` or `None`), `visible`, `x`, `y`, `target_seq`, `result`, `err_mean`, `err_max`, `message` |
| `now()` | Seconds on the ysp_rt clock |
| `fake_reset(**knobs)`, `fake_set(**knobs)`, `fake_state()`, `fake_messages()` | The fake's controls, for tests |
| `Backend`, `Clock`, `MsgOffset`, `CalWhat`, `Eye`, `PixelFormat` | The argument enums (`Eye` is also an event's `code` and `info()["eyes"]`) |
| `State`, `RecordState`, `CalState`, `Units`, `PupilUnit`, `ErrorCode`, `SampleFlag` | The result enums of ysp/eye.h |
| `EyeControl`, `EventMods` | The values of an eye event's `control` and `mods` (ysp/eye.h). `kind`, `type`, `flags` and `stamp` take `ysp.input`'s `Kind`, `EventType`, `EventFlag` and `Tier`, which `source()["kind"]` and `["tier"]` return too (since 0.2.1.1; this module does not re-export them) |
| `TEXT_MAX`, `QUEUE` | Limits: a mark's bytes with the NUL (241), the marks queued before `ErrorCode.FULL` (32) |
| `Error`, `Closed` | Exceptions; `Error.args == (message, ErrorCode)`; `Closed` is a call on a closed tracker |

## Units

Every time is seconds as a `float`: arguments, results and `now()`. The
binding rounds to the nearest nanosecond for the C call and refuses a
negative or NaN time. `math.inf` is "forever" for `wait()` and
`wait_running()`, and "never" for `silent` (never LOST). A sample's and an
event's `t_ns` is the exact C value beside `t`; `dev_ns` is the device's
own time; `unc` is the C `unc_us` in seconds. The webcam's `cam_feed()` time,
`cam=`'s `settle` and `capture`, and `cam_stats()`'s `latency`,
`stalled_since` and stage times are seconds too. Gaze is in the units of
`info()["units"]`: display pixels for EyeLink, scene camera pixels for
Neon, normalized scene coordinates for Core, display pixels for the mouse
emulation.

## Threads

The reader thread is the header's. It never takes the GIL: the sink copies
each event into a C ring that `events()` and `wait()` empty, the samples
go to the header's stream ring, and the newest sample to its lock-free
slot. A full ring drops the new item and counts it. Results that arrive
later (a queued command, a calibration) come back only by polling: the
binding never calls into Python from the reader. The waiting calls and
`close()` release the GIL; Ctrl+C ends a `wait()` or `wait_running()`
within 50 ms. A request (`command()`, `record_start()`, `record_stop()`,
`file_open()`, `file_close()`, `file_receive()`) runs to its reply or its
timeout: Ctrl+C acts after it, and `close()` on another thread waits for
it, up to its timeout (`file_receive()`: 120 s by default). A `close()`
ends the `wait()` and `wait_running()` calls of other threads at once.
Any thread may call `mark()`.

On Linux the reader runs SCHED_FIFO when the user has an `rtprio` grant
(docs/rt.md). The binding starts no thread of its own, and the EyeLink
connect runs in the header's helper under its seccomp filter, so the
library's own thread stays SCHED_OTHER.

Every open `Tracker` is closed at interpreter exit (an `atexit` handler),
and so is a `Tracker` the garbage collector frees.

## Tests

```sh
pytest tests
```

`test_eye.py` runs on the fake libeyelink_core: no tracker. It also checks
that a name, a bare int or a member of another enum is refused with
`TypeError`.
`test_eye_mouse.py` runs the mouse emulation.
`test_eye_webcam.py` needs NumPy. Without ONNX Runtime and the models it
checks the arguments and the frame intake, and skips the rest. With
them (`tools/vendor_eye_cam.py --write --test-data`, or the paths in
`YSP_ONNXRUNTIME_PATH`, `YSP_EYE_CAM_MODELS` and `YSP_EYE_CAM_DATA`), it
feeds the face clip, calibrates, and checks that each pixel format and
stride gives the same result. `YSP_EYE_CAM_REQUIRE=1` makes a missing
input fail.
`test_eye_pupil.py` starts the Neon and Core mocks in `tests/eye/` of the
repository; it skips without the checkout, on Windows, and for Core
without pyzmq and msgpack (or uv to get them).

## The stub

`ysp-stubs/eye.pyi` is generated; do not edit it. Change `eye.pyi.in` (the
types) or the C (the enum table, the docstrings), build and install, then
from the repository root:

```sh
python tools/gen_stubs.py ysp.eye           # writes ysp-stubs/eye.pyi
python tools/gen_stubs.py --check ysp.eye   # what CI runs
python -m mypy.stubtest ysp.eye             # run outside the checkout
```
