# Bindings

This page is reference: the language bindings of the headers.

- **Python**: one distribution per library under
  [bindings/python/](../bindings/python/), each a dependency-free CPython
  extension on the Limited API (one abi3 wheel per platform for CPython
  3.11+). On Windows the wheels are 64-bit only (`AMD64`): there is no
  32-bit Windows 11, MATLAB and ysp-vis are 64-bit, and a 32-bit CPython
  on a rig is rare. The headers still build for 32-bit Windows (C99,
  x86 atomics), but no binding is built or tested there. Each one compiles its header into the extension, with the headers
  it includes. They share the `ysp` namespace (PEP 420, no `__init__.py`),
  so `pip install ysp-parallel ysp-serial` gives `import ysp.parallel` and
  `import ysp.serial`, and either installs alone. The adaptive headers have
  the same: `ysp-stair`, `ysp-quest`, `ysp-aep` and `ysp-trials` give
  `ysp.stair`, `ysp.quest`, `ysp.aep` and `ysp.trials`, with an `Async`
  class in quest and aep that runs inference on a C thread the interpreter
  never sees, and `ysp.trials` taking any of the three as a track.
  `ysp-color` gives `ysp.color` (calibration, conversions, gamut, a
  participant's luminance). `ysp-rdk` gives `ysp.rdk` (the dots of a trial
  again, bit for bit, from its seed and log); it needs NumPy at run time.
  The bindings of 2026-10-25 are `ysp-rt`, `ysp-box`, `ysp-device`,
  `ysp-rigfile`, `ysp-response`, `ysp-timeline`, `ysp-dataset` and
  `ysp-pack` (sections below), and `ysp-audio` is of 2026-10-26.
  `ysp-eye` (2026-12-13) gives `ysp.eye`, the eye trackers.
  `ysp-dpx` is of 2026-12-13 (VPixx, below).
  `tests/compare/` runs the adaptive bindings
  beside PsychoPy, questplus and AEPsych on one response stream. CI builds
  the wheels with cibuildwheel on Linux, Windows and macOS, except
  `ysp-parallel` on macOS, which its header does not support, and
  `ysp-vis`, which has jobs of its own for Windows x64, macOS arm64 and
  Linux X11.
- **MATLAB / Octave**: [bindings/mex/](../bindings/mex/), one MEX function
  per library (`ysp_parallel`, `ysp_serial`, `ysp_stair`, `ysp_quest`,
  `ysp_aep`, `ysp_trials`, `ysp_color`, `ysp_rdk`, `ysp_rt`, `ysp_box`,
  `ysp_device`, `ysp_rigfile`, `ysp_response`, `ysp_timeline`,
  `ysp_dataset`, `ysp_pack`, `ysp_audio`, `ysp_eye`, `ysp_dpx`) with ppdev-mex-style command dispatch, built
  and tested in MATLAB R2023a and Octave 10. `tests/compare/` runs
  `ysp_quest` beside mQUESTPlus and Palamedes' PAL_AMPM, and `ysp_stair`
  beside PAL_AMUD, on one response stream; the MEX README has the results.
  `tests/compare/color_ptb.m` runs `ysp_color` beside Psychtoolbox's
  colorimetric code (docs/color.md). `ysp_serial` has an async reader
  (`async_start`, `async_read`, `async_stop`): a C thread that stamps each
  line when it arrives. `tests/compare/serial_bench/` runs it beside
  MATLAB's `serialport` and Psychtoolbox's `IOPort` (docs/serial.md). The
  Python `ysp.serial` has the same reader since 0.5.0.2 (`async_start`,
  `async_read`, `async_wait`, `async_stop`, `async_stats`): a C thread that
  never takes the GIL.

Not bound, by decision: `ysp/table.h` and `ysp/json.h` (Python and MATLAB
read CSV and JSON; `ysp.trials` already takes a table), `ysp/net.h`
(pylsl and liblsl-Matlab exist) and `ysp/outline.h` (an offline asset
tool). `ysp/screen.h`, `ysp/gfx.h` and `ysp/video.h` are one module,
`ysp-vis` (Python `ysp.screen`, `ysp.gfx` and `ysp.video` from one
extension; MEX `ysp_screen`, `ysp_gfx`, `ysp_video` on one core), phase A
since 2026-10-27, phase B (stimuli, movies) and phase C (text, laid out by
pack/layout) since the same day
([ysp-vis](#display-stimuli-movies-ysp-vis), below). It
takes audio and the timeline from `ysp.audio` and `ysp.timeline` through
their tables (Sharing one implementation across modules, below). Its host
probe (frame loops in Python, MATLAB and Octave, DLL loading, idle
windows) is [av_probe.md](av_probe.md); the decisions and their reasons
are in [rig_spec.md](rig_spec.md#host-language-bindings-python-matlab-octave),
section 12.

### The input event

`ysp.box`, `ysp.device` and `ysp.response` and their MEX functions give
`ysp/input.h`'s `yin_event` in one layout: in Python a structseq `Event`,
in MATLAB and Octave a 1 x N struct array, with the fields `t`, `t_ns`,
`device`, `control`, `code`, `mods`, `kind`, `type`, `flags`, `stamp`,
`unc`, `x`, `y`, `value`, `aux`, `ticks`. `t` and `unc` are seconds; `t_ns`
is the exact ns (an `int64` in MATLAB). `ysp.response` takes any 16-tuple
in that order or any object with those attributes, so the other packages'
events need no import. The fields are plain ints. Their sets are
`ysp.input`'s classes `Kind`, `EventType`, `EventFlag` and `Tier`
([Shared sets](#shared-sets)), which `ysp.box`, `ysp.device`, `ysp.dpx`,
`ysp.eye` and `ysp.rigfile` take and return; compare a field with a member
(`e.type == ysp.input.EventType.PRESS`). `ysp.response` takes and returns
them too. A caller's kind (9 to 15) is `Kind.user(n)`, and
`Kind(e.kind)` gives the member of any kind field
([Caller-reserved ranges](#caller-reserved-ranges)).

### Clock: ysp.rt, ysp_rt

The clock of every ysp stamp, deadline waits that release the GIL, the
clock correlation and the device clock fit, so a PsychoPy or Psychtoolbox
experiment can put its own stamps on the ysp clock and analysis code can
map a device's clock to it. [docs/rt.md](rt.md#bindings) has what is not
bound (worker, pump, ring, the scheduling ladder) and why.

### Boxes: ysp.box, ysp_box; ysp_rdk

A response box's or a line board's captured bytes to events and clock
pairs, without the device layer, and the bytes of queries and trigger
codes (docs/box.md, "Bindings"). The MEX function `ysp_rdk` has the surface
of `ysp.rdk` and replays a C-logged trial bit for bit (docs/rdk.md,
"Bindings").

### Devices: ysp.device, ysp.rigfile and their MEX

Two distributions: `ysp-device` ([ysp/device.h](../include/ysp/device.h):
boxes, trigger interfaces and boards, their events on the ysp_rt clock,
outputs and response rules) and `ysp-rigfile`
([ysp/rigfile.h](../include/ysp/rigfile.h): the rig profile).
`Profile.desc(role)` gives the keyword arguments of the class that opens
the role: `ysp.device.Device` for a box device, `ysp.eye.Tracker` for an
eye tracker, `ysp.dpx.Dpx` for a VPixx device. So a role opens with
`Device(**profile.desc(role))` (or `Tracker(...)`, `Dpx(...)`) and no
extension links another; in MEX, `ysp_device('open', ysp_rigfile('desc', p,
role))`, and the same with `ysp_eye` and `ysp_dpx`. The values in the
dict are the members of the module that takes them, with no conversion
([Shared sets](#shared-sets)). The reader threads never take the GIL: events wait in a C ring
that `Device.poll()` and `Device.wait()` empty. Both test on simulated
boards (`ysp.device.Sim`), so CI needs no hardware.
[docs/device.md](device.md#bindings) lists what is bound and what is not.

### Responses: ysp.response, ysp_response

A trial's response rules (`ysp/response.h`), fed with input events from a
PsychoPy or Psychtoolbox key loop, from `ysp.box` or `ysp.device`, or from
a log, giving the response, the RT from the stimulus onset and the timing
quality of both. Feeding an event allocates nothing.
[docs/response.md](response.md#bindings) has what is bound and what is not.

### Eye trackers: ysp.eye, ysp_eye

This section is reference and explanation. `ysp-eye` and the MEX function
`ysp_eye` wrap [ysp/eye.h](../include/ysp/eye.h) v0.4.3: EyeLink, Pupil
Labs Neon, Pupil Labs Core, the webcam and the mouse emulation on the ysp_rt clock. Both include
`bindings/python/ysp_eye/ysp_eye_bind.h` (the event queue, the open with
its buffers, and the controls of the fake libeyelink_core) and compile the
fake from `tests/adapt/eye_fake_eyelink.h`, so the tests run on CI without
the EyeLink Developers Kit, as `ysp.device.Sim` does for boxes. Calls:
[the Python README](../bindings/python/ysp_eye/README.md) and
[the MEX README](../bindings/mex/README.md#ysp_eye).

| Decision | Reason |
|---|---|
| Python: `Tracker(backend, **kwargs)`, the desc's fields as keyword-only arguments. MEX: one struct to `'open'` | The precedent of `ysp.device` and `ysp_device`. An unknown keyword or field is refused: a typo would leave a default in force |
| `newest()` returns a structseq `Sample` or `None`; MEX has `'newest'` (a struct) and `'newest_row'` (a 1 x 14 row) | `newest()` from Python costs 0.13 us (below), so no cheaper form is needed. A tuple of six floats (`gaze()`) was built and measured at 65 ns, and removed: it saves 62 ns, 0.003% of a 2 ms frame. In MEX a struct costs MATLAB about 9.3 us and Octave 55 us, a row 3.8 and 13.5 us (ysp-vis's frame, above), so the frame loop gets the row |
| `samples()` drains the stream into a dict of `array.array` columns (`t` `'d'`, `t_ns` and `dev_ns` `'q'`, gaze `'f'`, `seq` `'I'`, `flags` `'H'`); MEX gives a struct of columns, n x 2 for the two eyes | No run-time dependency: only `ysp-rdk` needs NumPy, because its result is an array of millions of dots. `numpy.asarray(cols["x_left"])` is a view through the buffer protocol, with no copy. A list of structseqs would cost an object per sample (2000 a second) |
| Events in the shared layout (`Event`, the 16 fields of [The input event](#the-input-event)) | `ysp.response` scores fixations and saccades with no import; `ysp.dataset` writes them as rows. `gaze_events=True` adds one `EYE_GAZE` event per sample, for a host that wants one queue |
| Calibration is a poll loop that the caller drives: `cal_start`, then `cal_poll` each frame; the caller draws the target; at `CAL_RESULT`, `cal_accept` keeps and `cal_stop` discards | The header's design (docs/eye.md). A callback would need the reader to call into the interpreter. The tracker decides when a target is done; the binding only reports it |
| A target's onset: `cal_shown(target_seq, onset)` (MEX: `'cal_shown', h, target_seq, onset`), the onset in seconds; `True` when queued, `False` when `cal_poll()` no longer shows that target, an error on every other code (`ErrorCode.NA` on Core and Neon) | The procedure can move on between the poll and the flip that drew the target, so a refusal for that reason is a normal outcome of a frame loop, not a fault; an exception there would end a loop that did nothing wrong. The `YEYE_REC_CAL_TARGET` records are not bound: the bindings do not expose the ring |
| The mouse emulation: `Backend.MOUSE` (MEX `'mouse'`), its knobs as one `mouse=` dict (MEX: a `mouse` struct) with the C field names, times in seconds without `_ns`; the feed is `mouse_feed(x, y, t=None, blink=False, lost=False)` (MEX: `'mouse_feed', h, x, y, t, 'blink'`) and raises on every error code | The knobs belong to one backend, so one argument keeps the other backends' keywords clean; an unknown knob is refused like an unknown keyword. The feed raises on `ERR_FULL` as `mark()` does: under the GIL no second feeder exists (no `ERR_BUSY`), and the reader drains the ring every `poll` (500 us), so a full ring means a stalled reader |
| The webcam: `Backend.WEBCAM` (MEX `'webcam'`), its settings as one `cam=` dict (MEX: a `cam` struct) with the C field names, times in seconds without `_ns` (`settle`, `capture`); `cam_feed(frame, t=None, *, format=None)`, `cam_lost(why)`, `cam_stats()` (MEX: `'cam_feed', h, img, t`, `'cam_lost'`, `'cam_stats'`). `ysp-eye` 0.5.1.1, MEX 2.2.0 | The pattern of the mouse emulation. The frame source stays the caller's (OpenCV, PsychoPy, MATLAB's `webcam`): a camera API in the binding would bring a dependency per platform, and the header takes frames, not a device |
| Python's `cam_feed` takes any buffer of `uint8` (format `B`), H x W x 3 or 4. Since `ysp-eye` 0.5.1.2 it reads rows of tight pixels in place (`PyObject_GetBuffer`), also a crop of rows and columns, whose row stride is the pitch that `yeye_cam_feed()` takes; `yeye_cam_feed()` copies the frame into its queue, and the binding then releases the buffer. Any other view (flipped, transposed, a channel slice) is copied once into C order. The format is `PixelFormat.RGB24` for 3 channels and `RGBA32` for 4, unless `format=` names another of the same size (`BGR24` for OpenCV) | The way every binding here takes a buffer since the CPython 3.11 floor ([Reading buffers](#reading-buffers)). The 3.10 floor had no `PyObject_GetBuffer` in the Limited API, so 0.5.1.1 copied every frame through `memoryview.tobytes()`; reading in place halves the cost (below) |
| MEX `'cam_feed'` takes H x W x 3 `uint8` RGB, as `snapshot` and `imread` give it, and puts the pixels in rows in C (32 x 32 tiles, into a buffer the handle keeps, sized to `cam.max_w` x `max_h` at the open) | MATLAB's array is column-major and planar; the header takes rows of interleaved pixels. In C one thread does the work that `permute(img, [3 2 1])` does on six (MATLAB R2024a) and is 2x faster than Octave's permute (measured below). A second input form (3 x W x H, already permuted) would be two ways to feed a frame, and gains nothing measurable in MATLAB |
| The capture time `t` is seconds on the ysp_rt clock; `None` (`[]`) is the time of the call | The units rule. A camera API's own time must be mapped to the ysp_rt clock by the caller; the header's 0 (the call's time) is the default |
| `cam_stats()` returns a dict (MEX: a struct): the counters, `calibrated`, `latency` and `stalled_since` in seconds (`None`, MEX `NaN`, when no stall), and `stages`, one entry per stage named as `YEYE_CAM_*` in lower case (`wait`, `detector`, `landmarks`, `strip`, `embedding`, `total`, `queue`), each `n`, `mean`, `p50`, `p99`, `max` in seconds. Python keeps the stats of the last moment before `close()`, so `cam_stats()` after a `close()` gives them | Names in place of indices, so a reader does not need the enum. `yeye_cam_stats_get()` refuses a closed tracker; the counters at the close are what a script reports at its end |
| `desc.cam.ort_api_base` is not bound. The runtime loads from `lib_path`, `$YSP_ONNXRUNTIME_PATH` or the platform's names | A pointer from Python or MATLAB has no type that the binding can check, and the binding cannot keep it valid until `yeye_close()`. Both hosts load a shared runtime by path, which the C loader already does |
| `mark(text, t)` stamps at `t`, also after the fact; `command`, `record_*`, `file_*` take a timeout in seconds; timeout 0 queues and returns `None` (`[]`) | The header's request slot. A queued request reports only through `stats()["last_result"]`, `record_state` and `cal_poll`, as in C |
| An enum has one spelling: Python takes and gives the `IntEnum` or `IntFlag` member only (`Backend.EYELINK`, `State.RUNNING`; a name or a bare int raises `TypeError`); MEX takes and gives the lower-case name only (`'eyelink'`, case-insensitive; a number is `ysp_eye:arg`). The numeric columns and the event fields stay numbers. One table in `ysp_eye_bind.h` serves both (since `ysp-eye` 0.2.0.1 and MEX 2.0.0). `Kind`, `EventType`, `EventFlag` and `Tier` are `ysp.input`'s classes since `ysp-eye` 0.2.1.1 and MEX 2.1.0 ([Shared sets](#shared-sets)) | The bindings convention, [One way: enums](#one-way-enums). The wheel ships a type stub, and MATLAB reads `functionSignatures.json` ([Type stubs](#type-stubs)) |
| No share table yet; the plan is below | A C consumer gains freshness, not cost; the consumer side is in `ysp-vis` |
| The binding starts no threads. The reader never takes the GIL and never calls into MATLAB or Octave: the sink copies events into a C ring (a priority-inheritance mutex, because the reader may run SCHED_FIFO), samples go to the header's stream ring, the newest sample to its seqlock slot. Results come back by polling only | The rule of every binding here. Every wait releases the GIL. `wait()` and `wait_running()` wait in 50 ms slices, so Ctrl+C and a `close()` on another thread end them. A request (`command`, `record_*`, `file_*`) cannot be cut short, because the header's request slot has no abort: Ctrl+C acts after it, and `close()` waits for it up to its timeout |
| Close at interpreter exit (`atexit`, registered from C), at garbage collection, and at `clear ysp_eye` and MATLAB exit (`mexAtExit`): stop the recording, close the tracker's file and the link, end the reader | `yeye_close` does this, also for an EyeLink connect still in progress (it waits for the connect, then closes its link; `test_close_during_opening`). Measured: a script that exits with a recording open leaves the fake with no recording, no open file, no link and no library thread (`test_close_at_exit`). A `wait()` or `wait_running()` that the exit's close ends does not return (since `ysp-eye` 0.5.1.3): its thread is a daemon thread, because `threading` joins the others before `atexit` runs, and a `Closed` traceback printed while the interpreter finalized could hold the lock of `stderr` when the flush at the end needed it. The process then aborted ("Fatal Python error: _enter_buffered_busy", CI on macOS, 2026-12-15); on the Linux desktop it was printed on 250 of 250 exits. The thread stays in the wait without the GIL until the process ends, as CPython stops a daemon thread that asks for the GIL after finalization starts (`test_exit_with_a_daemon_thread_in_wait_running`) |
| Linux real-time: the binding leaves `no_elevate` off by default and does not touch the connect helper | The reader elevates under an `rtprio` grant; the EyeLink connect runs in the header's helper under its seccomp filter. Measured with a grant of 50: only the reader ran SCHED_FIFO, the library's thread SCHED_OTHER, and the open's SCHED_RR request failed (`test_realtime_guard`) |

**The cost of `newest()`.** Measured with `bench.py`: Intel Core
i5-14500, Linux 6.11.5 (liquorix), CPython 3.12, the extension built
`-O2` by setuptools, the fake recording at 2 kHz (the reader at 1996 Hz),
load average 0.25, no other job. 1,000,000 calls a run, 5 runs:
`Tracker.newest()` median 126.9 ns (126.6 to 127.5), `ysp.eye.now()`
28.4 ns. The C call is 6.6 ns (docs/eye.md); the rest is the call, the
argument check and the structseq. MATLAB and Octave were not measured: no
MEX build runs on this machine. `test_mex_eye.m` prints the cost of
`'newest_row'`, `'newest'` and `'now'` on each CI run.

**The cost of `cam_feed`.** Intel Core i5-14500, Linux 6.11.5
(liquorix), a WEBCAM tracker that is FAILED (an empty model folder: the
runtime loads, the connect fails, the feed takes frames with no worker
beside the measurement), 2026-12-14. Python and MATLAB ran at load
average 1.8 to 2.6 from other jobs.
Python: CPython 3.12.14, the benchmark pinned to CPU 4 (a P-core), random
`uint8` frames, 2000 calls a run, 5 runs, median of the run medians.
MATLAB R2024a and Octave 7.3: `test_mex_eye_webcam.m`, 200 calls, the
median of each of three runs (the range); Octave's ran at load average
6.5 to 7 from other jobs.
Python again on 2026-12-15 at load average 0.4 to 0.5, no other job, the
same benchmark and conditions, for `ysp-eye` 0.5.1.1 (the copy) and
0.5.1.2 (in place), both built on CPython 3.12.14: 61.6 and 30.1 us at
640 x 480, 192.1 and 96.0 us at 1280 x 720 (two runs of 5 each, the
range of the run medians 0.6 us or less).

| Frame | Python, in place (used since 0.5.1.2) | Python, the copy (0.5.1.1) | MATLAB `'cam_feed'` | MATLAB `permute` alone | Octave `'cam_feed'` | Octave `permute` alone |
|---|---|---|---|---|---|---|
| 640 x 480 | 31.2 us | 61.6 us | 188 to 297 us | 176 to 202 us | 191 to 196 us | 430 to 433 us |
| 1280 x 720 | 97.2 us | 199.7 us | 622 to 914 us | 445 to 492 us | 683 to 918 us | 1356 to 4365 us |

The in-place cost is the header's copy into its queue alone (`memcpy` of
the frame is 27 us and 94 us in C); the copy added the binding's own. In MEX, the conversion to rows adds
the rest. Measured in C (gcc -O2, pinned, the median of the runs):
rows outer 320 and 964 us, columns outer 383 and 1234 us, 32 x 32 tiles
154 and 484 us (used), 8 rows at a time with 64-bit loads 239 and 719 us.
MATLAB's `permute` uses its computation threads (six here): with
`maxNumCompThreads(1)` it costs 932 and 2804 us. So in MATLAB, a
`permute` before the feed would cost about what the conversion costs, and
in Octave twice as much. At 1280 x 720 the feed takes up to 0.9 ms of the
frame in MATLAB. If that is too much, capture a smaller frame.

**Gaze-contingent drawing with ysp-vis: the plan.** Today a frame loop
reads `newest()` and passes the gaze to a `ysp.gfx` call: 0.13 us, and
the sample is as old as the time from the read to the draw. A share table
([below](#sharing-one-implementation-across-modules)) would let `ysp-vis`
read the newest sample in C at the draw:

- `bindings/share/ysp_eye_api.h`, owner `ysp.eye` and `ysp_eye`, with the
  entries `yeye_newest`, `yeye_map_time`, `yeye_state` and `yeye_mark`,
  `head.library` `"eye"`;
- `ysp.eye._C_API`, a capsule, and the MEX export
  `ysp_eye_api_table()`; `acquire()` takes a `Tracker` (a handle in MEX)
  and pins it, so `close()` waits for the pin's release, as `ysp.audio`
  does;
- the consumer: a `ysp.gfx` option that takes a `Tracker` and moves a
  stimulus to the gaze each frame, read just before the draw.

Not built in v0.1.0. From Python the read costs 0.13 us, so a C path
gains only freshness, which is at most the time from the read in Python
to the draw in C, well under a frame. The consumer's side is a `ysp-vis`
change. Build it when a measured experiment needs the gaze nearer the
draw than the frame loop gives.

Not bound: `yeye_poll` and manual mode (the binding always runs the
reader thread), `desc.now` (a test clock), `desc.cam.ort_api_base` (above), `desc.sink` (the binding's
queue is the sink), `desc.ring` (a C consumer's record ring) and
`desc.map` (a C function from the tracker's coordinates to the display's;
a scene camera's homography as data is an open question). No `eyelink`
family in the rig profile yet: open the tracker with its own arguments.

### Timeline: ysp.timeline, ysp_timeline

For an experiment that draws its own stimuli and takes its timing from
`ysp/timeline.h`: a trial built as a sequence (events, channel tweens,
keyframes, op tables) and fields that target tweens write, evaluated at
each frame's predicted onset. The binding owns the fields' memory; the
frame loop reads the channel values and the fields as float32 views
(Python; a view keeps its memory alive) or matrices (MEX), with the landing
record of every event that fired. Both compile the header with
`YTL_MAX_CHANNELS` 1024 ([timeline.md](timeline.md#bindings)).

### Audio: ysp.audio, ysp_audio

Sound at a time on the ysp_rt clock (`ysp/audio.h`, miniaudio 0.11.25
compiled in): open a device by a part of its name (`devices()` lists the
names) or miniaudio's null device for tests; buffers from tones, noise,
clicks, host data (NumPy, `array.array`, a MATLAB matrix) or a WAV file;
play at a time; cancel, stop with a ramp, change the gain; and the record
of every sound: its onset (the device-clock fit's time, never an observed
time), the residual, the stream frame and the tier. `wait()` blocks
without the GIL. Streams fed from the host (`Stream.write()`) and WAV files
streamed (`Wav.feed()`) are voices like buffers; an input on the same
clock (`Capture`) gives its frames with their times. `ysp.audio` and
`ysp_audio` own the one audio implementation that `ysp-vis` shares
([audio.md](audio.md#bindings)).

### Data sets: ysp.dataset, ysp_dataset

A PsychoPy or Psychtoolbox session written as a ysp data set
(`session.json`, the trial, frame, event, clock and stream tables, the
zip), so the player's analysis reads it. A row is a `dict` or keywords (a
struct or name-value pairs in MEX); `None`, `[]` and `NaN` are an empty
cell. An exception through `with`, `abandon()` (`'abandon'`) and the
teardown of a data set never closed leave `"closed": false`
([dataset.md](dataset.md#bindings)).

### Packs: ysp.pack, ysp_pack

Open a pack (a file, mapped, or bytes in memory), list its entries, read
an entry or a range of it as a copy (bytes, or a `uint8` column), read the
manifest and the experiment definition, and verify the whole pack or one
entry. A failure raises the header's message (`ysp.pack.CorruptError`,
`ysp_pack:corrupt`, ...). The Python calls that hash or copy entry data
release the GIL. [docs/pack.md](pack.md#17-bindings-2026-10-25) has what is
not bound and why.

### VPixx: ysp.dpx, ysp_dpx

`ysp-dpx` (Python `ysp.dpx`) and the MEX function `ysp_dpx` bind
[ysp/dpx.h](../include/ysp/dpx.h) 0.1.0: a VPixx system (DATAPixx,
VIEWPixx, PROPixx) on the ysp_rt clock, with libdpx loaded at run time.
Both compile the fake libdpx of `tests/adapt/dpx_fake.h` too, as a
simulated system (`ysp.dpx.Sim`, `ysp_dpx('sim_reset')`), so the tests
need no device and no VPixx install. [dpx.md](dpx.md#bindings) lists the
calls, what is not bound, the costs and the tests. The decisions:

- **Arguments.** Python takes the desc as keyword arguments
  (`Dpx(role, key=, device=, lib=, box_bits=, ...)`) and MEX as a struct
  (`ysp_dpx('open', struct('role', r, ...))`), as `ysp.device` and
  `ysp_device` do. An enum (program, video mode, Pixel Mode, feature,
  model) is a member of its class in Python (`Seq.QUAD4X`,
  `PixelMode.M16`) and its lower-case name in MEX (`'quad4x'`, `'m16'`),
  since `ysp-dpx` 0.1.3.1 and MEX 2.0.0
  ([One way: enums](#one-way-enums)). `lib` is `None` or absent (find
  libdpx), a path, a `Sim`, or `'@sim'`.
- **Events.** The DIN events have the shared layout (The input event,
  above): kind `Kind.BOX` or `Kind.SYNC`, `PRESS` or `RELEASE`, flag
  `DEVTICKS`, the DIN datum in `x` and the low 32 bits of the device
  timetag in `ticks`.
- **Outputs, configuration, capabilities.** The outputs (`set`, `pulse`,
  `vsync`) release the GIL, and any thread can call them, as the header
  permits. A configuration call (`pixel_mode`, `psync`, `din_drive`,
  `vid_mode`, `vid_clut`, `seq_set`, `seq_get`, `orient`, `video`) that
  fails raises `Error(message, code)` with the header's reason
  (`ERR_READBACK`, `ERR_UNSUPPORTED`; MEX ids `ysp_dpx:readback`,
  `ysp_dpx:unsupported`). The header wants these calls on the thread that
  opened. A MEX call always runs on the interpreter's thread. Python lets
  any thread call them and puts them in sequence with a lock of the
  instance, which gives the same order. A capability is the header's
  table as `(answer, why)`, with `answer` `'yes'`, `'no'` or `'try'`:
  for the open device (`Dpx.cap()`, `Dpx.caps()`), or for an identity
  dict without a device (`ysp.dpx.cap(identity, feature)`).
- **Records.** The binding gives the instance's record ring
  (`Dpx.records()`, `ysp_dpx('records', h)`), which `ysp.device` does
  not. Reason: only the MARK record holds the device time of an output
  ([dpx.md](dpx.md#every-output-has-a-device-time)). Each record is a
  dict (MEX: a cell array of structs, because the kinds have different
  fields).
- **Sub-frames as plain data.** `subframes(prog, w, h, period)` returns a
  dict (MEX: a struct) whose keys are the field names of
  `ydpx_subframes`: `n`, `in_w`, `in_h`, `period_ns`, `latency_ns`,
  `flags`, and `subframes`, a list with `x`, `y`, `w`, `h`, `channel`,
  `view`, `onset_ns` and `dur_ns` for each, with seconds beside each time.
  A consumer reads the keys and does not import `ysp.dpx`. The keys match
  the fields of `yscr_subframes` in the sub-frame work on `ysp/screen.h`
  (in progress), and the channel values are the same (`CH_*` and
  `YSCR_SUB_*`, 0 to 3); `view` is extra. A time that VPixx does not give
  is `None` (MEX: `NaN`, and `int64(-1)` in ns). The binding does not
  make up a value, and the screen refuses such a layout.
- **Encoders on buffers, no NumPy.** `m16_encode`, `c48_encode` and their
  decoders take any buffer (a NumPy array, `array.array`, `memoryview`)
  of uint16, or of float32 or float64 in 0..1 (through
  `u16_from_unit()`). They return a `memoryview` of shape `(..., 3)`
  (C48: `(..., 2w, 3)`), which `numpy.asarray()` wraps without a copy.
  `out=` takes a bytearray to fill instead of a new one. An empty input
  gives a flat empty view: `memoryview.cast` cannot make a shape with a 0.
  MEX takes and gives MATLAB image planes (h x w x 3); an n x 1 column
  gives n x 1 x 3 and decodes to n x 1. A list is refused: converting a
  1920 x 1080 list to `array.array` takes 18.6 ms, more than the encode.
  NumPy expressions are slower for both: M16 1.76 ms against 0.68 ms, C48
  6.6 ms against 1.2 ms, on a P-core. (Before ysp/dpx.h v0.1.1, GCC 12 -O3
  made the header's M16 loop 2.4 ms on a P-core and 15.5 ms on an E-core;
  that was the compiler's code, not the stores.) These are the header's reference
  encodings; the frame path is the GPU ([dpx.md](dpx.md#bindings) has
  the table).
- **Flip-locked outputs: specified, not built.** `Dpx.trigger_channel(offset)`
  would give a capsule that holds the header's `ydpx_trigger_channel()`
  desc and a hold on the instance. The `ysp.screen` open would take a
  list of them and copy them into `desc.triggers`. MEX would use a token
  and the exported table `ysp_dpx_api_table`, as `ysp_audio` does for
  ysp-vis. The producer is about 80 lines, but the consumer does not
  exist: ysp-vis binds no trigger channel today, and the sub-frame work
  is changing its screen open now. The plan is in
  [dpx.md](dpx.md#flip-locked-outputs-the-plan).
- **Threads and lifetime.** The reader thread never takes the GIL and
  never calls into MATLAB: its sink writes a C ring
  (`bindings/python/ysp_dpx/ysp_dpx_bind.h`, shared by both bindings) that
  `poll` and `wait` empty. `wait` releases the GIL in 50 ms slices and
  checks for signals. `close` waits for the calls in progress (a count
  of users, as in `ysp.device`), then stops the reader. Python closes
  each open instance when the object is freed and at interpreter exit
  (`atexit`). MEX closes on `clear ysp_dpx`, `clear mex` and exit
  (`mexAtExit`). So the DIN log stops writing the device RAM. libdpx stays
  loaded until the process ends: it is not known if its socket state
  survives an unload.
- **One libdpx per process.** libdpx keeps one selected device, one
  register cache and one error for the process. The binding holds two
  library tables, the real libdpx and the simulated system, and permits
  one open instance on each. A second open raises `Error` (MEX
  `ysp_dpx:state`) with the role of the open instance: "libdpx has one
  global state per process, and the Dpx 'rig' is open on libdpx: close
  it first". `devices()` and a reset of the simulated system are refused
  while an instance is open on that table. The header's own check of the
  owner stays as the backstop. A libdpx from a different path after the
  first load is refused. The first load also looks for a libdpx that
  another module loaded before (pypixxlib): `RTLD_NOLOAD`, or
  `GetModuleHandle` on Windows. If it finds one, `lib_info()['shared']`
  is true and the load warns (`RuntimeWarning`; MEX `ysp_dpx:shared`),
  because that module uses the same state without this lock. A libdpx
  that another MEX file links statically (Psychtoolbox's `Datapixx`) is a
  separate copy that the binding cannot see, and both copies drive the
  same device.

### Display, stimuli, movies: ysp-vis

Platforms: Windows x64; macOS 14 or later on arm64 (the METAL backend;
`ysp-vis` 0.15.0 and the MEX files 1.3.0, 2026-11-05); and Linux x86_64
on X11 (the GLX_OML backend; `ysp-vis` 0.17.0.1 and the MEX files 1.4.0,
2026-11-06; [Linux X11](#linux-x11), below). Wayland is not supported:
its backend in `ysp/screen.h` is a stub. Octave on macOS is not built.
Phase A (2026-10-27) binds the frame loop of `ysp/screen.h` in full
([screen.md](screen.md#bindings)). Phase B's gfx part (2026-10-27) binds
the stimuli of `ysp/gfx.h` as objects the binding owns, draw lists and
bulk sets, groups, instances, textures, hit tests, capture, and timeline
bindings to `ysp.timeline` channels that the gfx writes in C each frame,
so a frame is three calls whatever the stimulus count
([gfx.md](gfx.md#bindings)).

The text of phase C (2026-10-27, `ysp-vis` 0.10.2.1, MEX 1.2.0): `Gfx.font()`
and `Gfx.text()` (`ysp_gfx('font')`, `('text')`) lay text out with
pack/layout, the pinned and patched Skribidi with HarfBuzz of the pack
tool and the player (scripts, bidi, line breaking, spans), and draw it as
curve runs over curve sets built from the same font bytes. A text is a
stimulus of its own kind: lists, bulk sets, timeline bindings and hit
tests take it; it reports its glyph, word and line boxes in screen px; a
change of its text lays it out again between frames. Two texts made
through each host draw the C path's scenes bit for bit
([gfx.md](gfx.md#text)). The layout stack is linked in, not a separate
module: it adds 1.5 MB to the extension (0.66 MB to the wheel), against
the 8.6 MB of ANGLE's DLLs, and a text must reach the gfx's curve sets,
its object list and its lifetime, which a second module would take
through another shared table.

The movies of phase B (2026-10-27): `ysp.video` (`Movie`, `SeqWriter`,
`probe()`, `make_index()`) and `ysp_video` play a frame sequence, MPEG-1
(pl_mpeg, compiled in) or an MP4 (Media Foundation) on a gfx: each display
frame shows the frame due at its predicted onset and gets a FRAME record in
seconds with the exact ns. A soundtrack plays on a `ysp.audio.Audio` or
`ysp_audio` handle, and a `ysp.timeline.Timeline` or `ysp_timeline` handle
can be the movie clock: both are pinned through their owners' tables until
the movie closes, so the owner's `close` raises `BusyError` (MEX
`ysp_audio:busy`) meanwhile. The two hosts share
`bindings/share/ysp_vis_video.h`. On the simulated display and the virtual
clock the binding's frames and decisions equal the C path's line by line
([video.md](video.md#bindings)).

- **Install.** Make the natives once from the repository root:
  `uv run --no-project python tools/vendor_layout.py --write` (the text
  layout's sources), then
  `uv run --no-project python tools/vendor_vis.py --write --angle --pl-mpeg --sdl msvc --layout msvc`
  (Python and MATLAB), and `--sdl mingw --layout mingw --mingw-bin <Octave>/mingw64/bin`
  for Octave. On macOS:
  `uv run --no-project python tools/vendor_vis.py --write --angle --pl-mpeg --sdl clang --layout clang`
  (CMake, Ninja and Apple clang). Then Python: `uv pip install ./bindings/python/ysp_input
  ./bindings/python/ysp_color ./bindings/python/ysp_audio
  ./bindings/python/ysp_timeline ./bindings/python/ysp_vis`; MATLAB or
  Octave: `build` in `bindings/mex/` (ysp_audio, ysp_timeline, ysp_vis,
  ysp_screen, ysp_gfx, ysp_video). Everything sits in one directory: the
  wheel's `ysp/`, or `bindings/mex/`.
- **Natives.** SDL3 3.4.0 is linked statically, built from the release
  tarball (SHA-256 checked) with MSVC for the wheel and MATLAB and with
  Octave's own MinGW-w64 gcc for Octave (`tools/vendor_vis.py`). Why:
  a module that imports `SDL3.dll` binds to any `SDL3.dll` already loaded
  in the process ([av_probe.md](av_probe.md), section 5). ANGLE's
  `libEGL.dll` and `libGLESv2.dll` sit beside the module: ANGLE 2.1.25848
  (git 85cc0e0b9cc3) from the Electron v38.8.6 zip for win32-x64, the
  zip and both DLLs checked by SHA-256. It is the zip CI's screen job
  already takes, so the wheel ships the ANGLE that CI tests. The modules
  always pass their own directory as `desc.angle_dir`, so another ANGLE in
  the process (MATLAB's 2.1.18846) is never the one used. The license
  notices of SDL3 (zlib) and ANGLE (BSD) are installed beside the DLLs
  (`ysp_vis-LICENSE.SDL3.txt`, `ysp_vis-LICENSE.ANGLE.txt`). pl_mpeg.h
  (MIT) is compiled in: commit c871f2b, checked by SHA-256, the pin of
  CMakeLists.txt's `YSP_FETCH_PL_MPEG`. Its repository has no license file
  at the pin, so `ysp_vis-LICENSE.pl_mpeg.txt` carries the file's own
  notice (its SPDX line and author) and the MIT text. A download
  that breaks off resumes where it stopped (an HTTP range request, up to 8
  attempts); only the whole file's SHA-256 decides. The text layout
  (pack/layout.c, Skribidi, HarfBuzz 14.6.0, SheenBidi, libunibreak,
  budouxc at the pins of [layout.md](layout.md)) is built as static
  libraries by `tools/vis_layout/CMakeLists.txt`, with MSVC (`/MD`) or
  Octave's MinGW gcc, from the trees `tools/vendor_layout.py` checks file
  by file; HarfBuzz builds without exceptions and RTTI, so the module
  imports no C++ runtime (`msvcp140.dll`, `libstdc++`). Their license files
  are installed beside the module (`ysp_vis-LICENSE.Skribidi.txt`,
  `.HarfBuzz.txt`, `.SheenBidi.txt`, `.libunibreak.txt`, `.budouxc.txt`).
  No font file is bundled: the default is the system's Segoe UI (Arial
  when it is missing); on macOS Arial
  (`/System/Library/Fonts/Supplemental/Arial.ttf`), then Helvetica, as
  ysp/gfx.h's own list. A text's stamp records the SHA-256 of the fonts it
  used.
- **Natives on macOS.** The same parts, built for arm64 and
  `MACOSX_DEPLOYMENT_TARGET` 14.0, ysp's floor. SDL3 3.4.0 and the text
  layout are static libraries that `tools/vendor_vis.py --sdl clang
  --layout clang` builds with Apple clang (the tarball and the layout
  trees checked as on Windows); the build refuses an SDL3 whose `sdl3.pc`
  asks for other frameworks than the list setup.py and build.m link. So
  the extension and the MEX core import system libraries only (Cocoa,
  Metal, QuartzCore, AVFoundation, GameController and the others SDL3
  needs, libc++ and libobjc): no `@rpath` or `@loader_path` entry, and no
  `libSDL3.dylib` to carry, for the reason of the Windows build. ANGLE's
  `libEGL.dylib` and `libGLESv2.dylib` come from the Electron v43.8.3 zip
  for darwin-arm64 (the zip and both files checked by SHA-256; ANGLE
  2.1.28042, git b4f8ea825136, as the describe line reports it) and are
  copied beside the module unchanged, so their SHA-256 holds there and
  their own ad hoc signature (the linker's) stays valid. Their install
  names (`./libEGL.dylib`) are never used: ysp/screen.h opens libEGL by
  full path from `desc.angle_dir`, and libEGL opens libGLESv2 from its own
  folder. The extension and the MEX files are ad hoc signed by the linker;
  nothing is signed again. The header's measurements on macOS used VS
  Code's copy of Electron 43.8.3's ANGLE, which Microsoft builds and signs
  itself (other bytes, `ANGLE 2.1 git hash: unknown hash`); the zip's
  build passed `tests/adapt/screen_metal_test.c` 42 of 42 on 2026-11-05
  (M2 Mac mini, macOS 27.0.1, unlocked, no Screen Sharing). The license
  notices are the same files as on Windows, ANGLE's taken from the macOS
  zip's `LICENSES.chromium.html`.
- **macOS: the main thread.** Cocoa's windows, SDL's video, the GL
  context and ysp/screen.h's METAL backend live on the process's main
  thread; `open()` refuses another thread. Measured on the M2 Mac mini,
  macOS 27.0.1, 2026-11-05:
  - Python: a script's code runs on the process's main thread (the
    window tests pass through the wheel). From a `threading.Thread`, a
    window `Screen()`, `displays()`, `modes()`, `mode_multiple()` and
    every call on an open window screen, its `Gfx`, the gfx's objects and
    its movies raise `ysp.screen.Error` before SDL or Cocoa sees them:
    "ysp_screen: on macOS a window screen opens, runs its frame loop,
    draws and closes on the process's main thread (...); this call came
    from another thread. Python: call it from the thread that runs the
    script, not a threading.Thread." The simulated display opens on any
    thread. A `Screen` or `Gfx` that the garbage collector frees on
    another thread stays open until the process ends: closing it there
    would touch Cocoa and GL off their thread.
  - MATLAB R2026b runs a MEX function on its own thread, never on the
    main thread: `pthread_main_np()` was 0 in the desktop, with
    `-nodesktop`, with `-nojvm` and with `-batch`. Its main thread runs
    an NSApplication run loop that serves the main dispatch queue in all
    four: a block sent from a MEX function ran there 16 to 31 us later,
    and a `dispatch_sync` round trip took 5 to 8 us at best. So on macOS
    the core runs each `ysp_screen`, `ysp_gfx` and `ysp_video` call whole
    on the main queue while the MATLAB thread waits (`bindings/mex/ysp_vis.c`,
    MAIN THREAD). An error there goes back to the MATLAB thread, which
    raises it with its usual id. A call that the main thread does not
    start in 10 s is withdrawn and raises `ysp_screen:main_thread` (or
    `ysp_gfx:`, `ysp_video:`), so a main thread that does not serve its
    queue cannot hang MATLAB; a call that has started runs to its end.
    With every launch mode, a window opened, ran 3.5 s of frames (209 or
    210 records, all tier 2), got 36 to 40 of 40 F19 key events posted
    with `CGEventPostToPid` (taps 50 ms apart, so the others were most
    likely second reports that `key_dedup` drops; not checked), every
    one with its NSEvent.timestamp (`stamp` 0, describe `os_stamps=38/38`
    to `40/40`), and closed. The cost of the hop: a
    `ysp_screen('now')` took 18.0 to 18.3 us a call against 0.8 to 0.9 us
    for `ysp_rt('now')`, which does not hop (the mean of 5000 calls, one
    run in each mode; not a quiet-machine timing run), so about 17 us for
    each call of a frame. Not verified: the withdrawal (no state was found in which
    MATLAB's main thread stops serving its queue), and a MATLAB UI event
    that waits for the MATLAB thread while a call runs (SDL's event pump
    inside a call dispatches MATLAB's own events too). `usejava('desktop')`
    is 0 in R2026b's desktop.
- **MATLAB and Octave layout.** `ysp_vis.<mexext>` (`.mexw64`,
  `.mexmaca64`) is the core: the three headers, the static SDL3, the one
  handle table and every command; ANGLE's two libraries and the
  `ysp_vis-LICENSE.*.txt` notices sit beside it. On macOS `build.m` gives
  the linker an export list with `ysp_vis_core` beside `mexFunction`, as
  for the owners' tables. With the Command Line Tools and no Xcode,
  MATLAB's `clang_maca64.xml` refuses ("Supported compiler not detected")
  because it reads Xcode's license record; a copy of the file without its
  `XCODE_AGREED_VERSION` element works, and `build.m` passes the file in
  the environment variable `YSP_MEX_OPTS` to `mex -f` (how the MEX files
  here were built). It is
  a MEX file too, so it sits beside the others with their extension and
  loads `ysp_audio` and `ysp_timeline` from its own directory as any
  consumer does; called itself it answers `'version'` and `'info'`.
  `ysp_screen`, `ysp_gfx` and `ysp_video` are thin files (about 1 kB of
  code each) that load the core from their directory and hand it every
  call, so a handle from `ysp_screen` works in `ysp_gfx`. One MEX file with
  `.m` wrappers was not built: three thin files give each command its own
  name with no wrapper call in the frame loop.
- **Lifetime.** Python: a `Screen` closes on `close()`, at the end of a
  `with` block, when it is freed, and at the interpreter's exit
  (`atexit`); a `Gfx` holds its `Screen`, and a closed `Screen` closes its
  `Gfx` first. A stimulus, list, group or texture holds its `Gfx`; after
  the gfx closes, it raises `ClosedError`. MATLAB and Octave: closing a
  gfx (or its screen) frees its objects and their handles, and gives back
  its pins of `ysp_timeline` timelines. Each thin file attaches to the
  core when it loads it and detaches in its `mexAtExit` hook (`clear
  ysp_screen`, `clear mex`, the exit). The core closes every gfx and
  screen, and gives back `ysp_audio` and `ysp_timeline`, when the last
  thin file detaches; until then a clear of one file leaves the objects
  open, and the file finds its handles again when it loads again. Verified
  in MATLAB R2023a and Octave 10.1, MATLAB R2024a and Octave 7.3 on Linux (`test_mex_vis.m`,
  `test_mex_vis_gfx.m`; `test_mex_vis_window.m` with a window), and in
  MATLAB R2026b on macOS (the same files, `-batch`). On macOS the last
  detach closes on the main thread too; when the main thread does not take
  it (the withdrawal above), the objects and the owners' modules stay to
  the process's end. Measured: a `-batch` run that exits with a screen
  and a gfx open (simulated, or a window) took 13 to 14 s from start to
  end, as one with nothing open (13 s): the close at exit did not wait for
  the 10 s withdrawal.
- **Versions.** `ysp-vis` tracks `ysp/screen.h`'s version (0.17.0:
  `ysp/screen.h` 0.17.0, the Linux X11 backend, merged over 0.16.1; 0.16.1:
  the macOS raw mouse reader's stale values dropped; 0.16.0:
  `ysp/screen.h` 0.16.0, its macOS panic, raw mice, gamma table and code
  risk, no new caps or desc field; 0.15.0:
  `ysp/screen.h` 0.15.0, `ysp/gfx.h` 0.17.3 and `ysp/video.h` 0.7.0, with
  macOS arm64; 0.10.4 was `ysp/screen.h` 0.10.4 with the CPython 3.10
  floor, `ysp/gfx.h` 0.17.2 and `ysp/video.h` 0.6.0; 0.10.2.1 was 0.10.2
  with phase C, text, a binding-only change; 0.10.1.1 was 0.10.1 and phase
  B, gfx and movies), and
  `ysp.screen.HEADER_VERSION`, `ysp.gfx.HEADER_VERSION` and
  `ysp.video.HEADER_VERSION` give the three headers' own. A change to
  `ysp/gfx.h` or `ysp/video.h` alone that changes the binding adds the
  fourth number, as a binding-only change does (0.17.0.1: the binding on
  Linux X11). The MEX files have the
  number 2.1.0 of their own (1.0.0 was phase A; 1.1.0 adds `ysp_gfx`'s stimuli and `ysp_video`'s movies; 1.2.0 the text; 1.2.1 `ysp_video`'s UTF-8 paths and its error ids by the header's code; 1.3.0 macOS, `caps` with `os_input_stamps` and `margin`, the open options `backend` `'metal'` and `color_depth`; 1.4.0 Linux X11, the open options `backend` `'glx_oml'`, `x_display` and `x11_override_redirect`, and the movie backends `'avf'` and `'ffmpeg'` in `info`; 1.4.1 the layout's font fallback; 1.5.0 the extension phase; 1.6.0 color glyphs in the text; 1.6.1 pack/layout 0.3.1; 1.6.2 pack/layout 0.3.2; 1.6.3 pack/layout 0.3.3; 1.6.4 pack/layout 0.3.4; 1.7.0 sub-frames; 1.7.1 `ysp/gfx.h` 0.23.1; 2.0.0 enums as names only, in and out ([One way: enums](#one-way-enums)); 2.1.0 `ysp_screen`'s `'find_display'` and `'display'`, and a display row's `x_display`); their `'version'` gives it
  and the header's as the second output. `ysp-audio` and `ysp-timeline` are dependencies
  of the same major.minor as the headers ysp-vis was built against
  (`>=0.10,<0.11` and `>=0.9,<0.10`), the rule of the tables (below), and
  `ysp-input` (`>=0.7.0`) and `ysp-color` (`>=0.4.1.1`) as the owners of
  the sets ysp-vis takes ([Shared sets](#shared-sets)). 0.21.0.2 put the
  three modules under [One way: enums](#one-way-enums), with type stubs.
- **caps.** `caps()` (`ysp_screen('caps', h)`) gives `ysp/screen.h`
  0.12.0's `margin` (seconds, with `margin_ns`: the presenter's least time
  before a vblank; 0 means the core's, 2 ms on METAL) and 0.15.0's
  `os_input_stamps` (true when keys and mouse buttons get their OS event's
  time: METAL's NSEvent monitor). The binding's input path is
  `yscr_event_input()`, which sets `yin_sdl_ctx.os_stamps` itself from
  that, so on macOS a key or mouse button carries NSEvent.timestamp
  (`stamp` 0, the source entry's tier) and one without its NSEvent keeps
  SDL's stamp at tier 3.
- **The frame in MATLAB and Octave.** Since 1.1.0 `ysp_screen('begin')`
  returns the frame without its records; they come as a third output when
  asked for, or from `'records'` per trial. A screen opened with
  `'frame', 'row'` gives the frame as `[onset period index vblank n_done
  done_lost]` and the records as an n x 16 matrix (n x 15 before 1.5.0,
  which added the extension phase). Measured per call on the
  simulated display (screen.md, "The frame in MATLAB and Octave"): phase
  A's frame with one record cost 22.5 us in MATLAB and 191 us in Octave,
  the struct without records 9.3 and 55 us, the row 3.8 and 13.5 us (a
  bare call 3.7 and 3.6 us; medians of 3 runs).
- **Between trials** a host waits as it likes (`time.sleep`, `input`,
  `pause`): on Windows the window belongs to ysp/screen.h's window thread
  and does not hang, and no pumping call is needed (measured:
  [screen.md](screen.md#bindings)). macOS has no window thread: nothing
  pumps the window's events during the wait. After 6 s without a call, in
  Python and in MATLAB (one run each), the next frames drew; the first
  three flips were estimated (tier 3, no presentedTime) and the fourth and
  later were tier 2 again. So start a trial with a few frames that do not
  count. Linux X11 has no window thread either; in one Python run with a
  1280 x 720 window, the 60 frames after a 6 s wait were all Present
  copies at tier 2, as the 120 before it.

#### Linux X11

The binding on Linux uses the GLX_OML backend of `ysp/screen.h`
([screen.md](screen.md), "Linux X11: GLX_OML"). It differs from the other
platforms in these ways:

- **No ANGLE.** GLX_OML makes a GL ES 3.0 context through the system's
  libGL, which `ysp/screen.h` loads at run time with libX11 and libxcb.
  The module links none of them. `ANGLE_DIR` (and `info.module_dir` in
  MEX) is still the module's directory, which holds the license files.
- **SDL3 3.4.18, not 3.4.0.** Before 3.4.18, SDL's X11 event handler can
  end the process on an X error ([screen.md](screen.md)).
  `tools/vendor_vis.py --sdl gcc` builds it static and
  position-independent, with the X11 driver and without Wayland. It
  refuses a build whose X11 driver has no XRandR, XInput2 or XFixes, which
  happens without the X11 development packages. The module hides the
  static SDL3's symbols (`--exclude-libs`), so a `libSDL3.so` that another
  module loaded first does not take its calls.
- **MP4 through FFmpeg is a build option.** `setup.py` and `build.m`
  define `YVID_FFMPEG` when `pkg-config` finds FFmpeg's development files.
  `YSP_VIS_FFMPEG=0` leaves it out, and `YSP_VIS_FFMPEG=1` makes the build
  fail without them. `ysp/video.h` loads the FFmpeg libraries of the major
  versions it was built against at run time (BUILDING in ysp/video.h). A
  module built with FFmpeg 5.1's headers (Debian 12) decodes MP4 only on a
  system with libavcodec.so.59. Without FFmpeg, MP4 is refused, and frame
  sequences and MPEG-1 play.
- **One X screen per process.** SDL 3 drives one X screen per process.
  The open option `x_display` (`":0.1"`) chooses it before the first
  open; a later open on another X screen is refused.
- **Fonts.** The default font is DejaVu Sans, else Liberation Sans, at the
  paths of `ysp/gfx.h`'s list. The text tests use DejaVu Sans, Liberation
  Sans and Droid Sans Fallback in place of Segoe UI, Arial and Microsoft
  YaHei.
- **No wheel from CI.** The `vis-linux` job builds and tests in Debian 12
  and keeps no wheel: a wheel built there is not a manylinux wheel. A
  manylinux wheel needs the natives built in the manylinux image, and a
  choice of FFmpeg major version or none.

Build, from the repository root:

```sh
uv run --no-project python tools/vendor_layout.py --write
uv run --no-project python tools/vendor_vis.py --write --sdl gcc --pl-mpeg --layout gcc
pip install ./bindings/python/ysp_audio ./bindings/python/ysp_timeline ./bindings/python/ysp_vis
```

In Octave or MATLAB: `cd bindings/mex; build`.

What ran, on 2026-11-06, on the Linux desktop of [status.md](status.md)
(Debian 12, RX 6600, Mesa 22.3.6, Xorg with Xfwm4, 60 Hz; gcc 12.2,
CPython 3.12.14, FFmpeg 5.1, Octave 7.3.0, MATLAB R2024a Update 7):

| Run | Result |
|---|---|
| Python tests, with `YSP_VIS_WINDOW=1` and `YSP_VIS_AUDIO=1` | 91 passed, 2 skipped (macOS only). The window tests draw the C path's scenes bit for bit (stimuli and text), and MP4 plays with VAAPI and in software |
| Python, fullscreen, 120 frames | 120 flips, independent (Present flips), tier 1, 0 dropped |
| MEX tests (simulated display), MATLAB and Octave | all pass: `test_mex_vis` 93 checks in each, `test_mex_vis_gfx` 105, `test_mex_video` 79 in MATLAB and 76 in Octave, `test_mex_vis_text` 55 and 54 |
| `test_mex_vis_window.m`, MATLAB and Octave | 18 checks pass in each: the window's flips are Present copies at tier 2 before and after a 6 s pause, the last clear closes the window, and the stimuli and texts draw the C path's scenes bit for bit |
| Octave, a 960 x 540 window, 300 frames | 300 records, Present copies, tier 2, 0 dropped |

Octave's development files (`octave-dev`) were unpacked from Debian's
package, not installed. MATLAB ran with the system's libstdc++ in
`LD_PRELOAD`, as this machine's launcher starts it. CI's `matlab-mex` job
builds the other MEX files on Linux but not ysp-vis: its runner has no
natives, X11 headers or FFmpeg headers.

### The rig's sound device and display

The rig profile names the sound device and the display (ysp/rigfile.h
0.13.0, `audio` and `monitor`), audio.h 0.10.0 gives the device's id, and
screen.h 0.23.0 finds a display by name and says which one a window is
on. Every binding has them since 2026-12-20:

| Binding | Calls |
|---|---|
| `ysp-rigfile` 0.13.0.0 (Python) | `Profile.audio`, `Profile.monitor`, `set_audio()`, `clear_audio()`, `set_monitor()`, `clear_monitor()` |
| MEX `ysp_rigfile` 3.2.0 | `'info'` gives `audio` (`device`) and `monitor` (`name`, `bounds`), each `[]` when the profile does not say; `'set_audio'`, `'clear_audio'`, `'set_monitor'`, `'clear_monitor'` |
| `ysp-audio` 0.10.0 (Python) | `caps()["id"]`, `Capture.info()["id"]`; `device=` takes an id |
| MEX `ysp_audio` 2.1.0 | `id` in `'caps'` and in `'capture_info'`; `device` takes an id |
| `ysp-vis` 0.23.0.1 (Python) | `find_display(name, bounds, *, displays=None)`, `Screen.display()`, `Display.x_display` |
| MEX `ysp_screen` 2.1.0 | `'find_display', name, bounds [, displays]`, `'display', h`, `x_display` in a display row |

A PsychoPy program finds the display with
`ysp.screen.find_display(**prof.monitor)`; a Psychtoolbox program with
`ysp_screen('find_display', m.name, m.bounds)`, where `m` is
`ysp_rigfile('info', p).monitor`. Both give the display's `id`, which
`Screen(display=...)` and `ysp_screen('open', 'display', ...)` take.

`Screen.display()` is `None`, and MEX `'display'` a 1 x 0 struct, on the
simulated backend and when SDL (or, on GLX_OML, the X lookup) does not
say which display the window is on.

`Display` stays an 8-item tuple: `x_display` is an attribute only
(`n_in_sequence` 8), so code that unpacks the 8 names of 0.23.0 runs on
0.23.0.1. `tools/gen_stubs.py` types the fields past the tuple as
properties.

SDL's video runs on one thread at a time. In Python, `displays()`,
`modes()`, `mode_multiple()` and `find_display()` release the GIL, so
before 0.23.0.1 two threads could start and stop SDL's video at once: 4
threads x 5 calls of `displays()` gave 0 displays 15 times on Linux X11.
A lock in the extension now serializes these calls and the open and
close of every screen, SIM too: the header does not let two screens open
or close at once (`ysp/screen.h`, MEMORY AND THREADS), so a SIM open can
wait for a window open. The lock is taken with the GIL released, and no
Python runs while it is held.

A screen's close holds the GIL. Until 0.23.0.1 it ran with the GIL
released, and two kinds of crash came from that. A `Gfx` or `Movie`
whose last reference another thread dropped during the close was closed
and freed by both threads ("double free or corruption", "corrupted
double-linked list"; `test_gfx_dropped_on_another_thread_during_close`,
`test_movie_dropped_on_another_thread_during_close`). The gfx's timeline
pins went back with no GIL: a trial-local `Timeline` bound to the gfx,
then `Screen.close()`, crashed in `Timeline_dealloc` (SIGSEGV, 3 of 3
runs, `test_close_gives_a_gfx_timeline_back`). Nothing the close waits
for takes the GIL: the input bridge's pushes (at most 1 s), the window
thread, the movies' decode threads and the audio callbacks run no
Python, and the one table call that takes the GIL (a timeline's
`evaluate`, for its tween callbacks) runs in `Gfx.begin()`, not in a
close. `Movie.close()` holds the GIL too, the decode thread's join
included: `yvid_close()` has no join-only step, and the GL objects it
frees are in the gfx that other threads' `Stim` and `Texture` deallocs
also change, which the GIL keeps apart.

How long other Python threads wait (Linux desktop, i5-14500, a thread
that spins on `time.perf_counter()` measures its longest gap):

| Close | Time in the call | Longest stall of another thread |
|---|---|---|
| SIM screen with a gfx | 0.02 ms | not measured |
| 640 x 360 window with a gfx, GLX_OML | 33 ms median, 15 to 37 ms (8 closes) | not measured |
| `Movie.close()`, 1920 x 1080 QOI movie playing on a SIM screen at 60 Hz | 2.95 ms median, 4.27 ms max (8) | 2.96 ms median, 4.29 ms max |
| `Screen.close()` of a SIM screen with that movie | 7.65 ms median, 9.51 ms max (8) | 3.23 ms median, 4.46 ms max |

The worst case is longer: a close waits up to 1 s for an input-bridge
push inside SDL (`ysp/screen.h`, INPUT, "The gate"), and on Windows up
to 5 s for the window thread (`YSCR__WT_CLOSE_MS`). Every Python thread
waits with it. Neither wait runs Python, so neither deadlocks, but on Windows a
Python GUI thread (Tk, for example) that owns a window the window thread
sends a message to cannot answer during that wait. Close screens while
no such push or GUI call is pending, or accept the stall.

The close takes the lock first, with the GIL released, then takes the
GIL: every holder of both takes them in that order. A screen is busy
while one of its calls runs without the GIL: the `Screen()`, `Gfx()` and
`Movie()` opens, `begin()`, `flip()`, `flip_at()`, `wait_flip()`,
`title()`, `cursor()`, `grab()` and a close's wait for the lock. A `Gfx`
or `Movie` freed during such a call on another thread is parked on the
screen, with the references it needs, and the dealloc returns at once.
The busy call frees it when it ends, with the GIL, and the screen stays
busy until those frees end. A movie's frees can run Python that gives up
the GIL (an `Audio`'s close); with busy cleared first, another thread's
call could start and walk the gfx's movies while they were freed (9
frees during another thread's call in 15 s, in a review of 41a8b983;
`test_screen_stays_busy_while_the_drop_is_freed`). So a call on the
screen from a finalizer that those frees run, or from another thread
meanwhile, raises `BusyError`, on a closing screen too (not
`ClosedError`). A dealloc that waited for that call instead (b36e4658) waited out the
frame loop: a frame loop gives up the GIL only while it is busy, so a
`Movie` dropped during a 4 s loop returned after 3.92 s, and "drop, then
stop the loop" never ended. Now the drop takes 0.002 ms median, 0.008 ms
max at a 1/60 s period, and 0.001 ms median, 0.006 ms max at 2 ms (10
drops each; `test_movie_dropped_during_a_frame_loop_returns_at_once`,
`test_gfx_dropped_during_a_frame_loop_returns_at_once`). A parked node
holds a reference to the screen or the gfx, so the screen outlives what
is parked on it. In a forked child, a screen that a parent's thread was
in a call on stays busy, and what is parked on it leaks
(`test_movie_dropped_in_a_forked_child`: 10 of 10 children hung until
their alarm with the wait, 10 of 10 ended with the parking).

The free's cost moves to the frame thread. A 1920 x 1080 QOI movie with
a decode thread, playing, dropped on another thread during a 1/60 s SIM
frame loop made the `begin()` that freed it return 1.88 to 4.16 ms later
(median 2.7 ms, 10 drops; Linux desktop, i5-14500), mostly the decode
thread's join. That is more than a 2 ms frame budget and about a quarter
of a 60 Hz frame. `Movie.close()` from another thread raises
`BusyError` during the loop, and `ysp/video.h` has no call that stops
the decode thread apart from `yvid_close()`, so the binding cannot start
the join on the dropping thread. Close or drop movies on the frame
thread, between trials.

Known limit (from before 0.23.0.1): a `Stim`, `Texture`, `Text`, `Font`,
or a `Gfx` or `Movie` that is not parked, freed on a thread where the
screen's GL context is not current, calls GL with no current context.
With glvnd those calls do nothing and the GL objects leak. Free them on
the frame thread.

A daemon thread in `Screen.close()` when the interpreter finalizes is
stopped by CPython where it asks for the GIL, which can be with the lock
held; a later open or display call then waits forever. Not reproduced on
CPython 3.12 to 3.14. Close screens before the interpreter exits, or
from a thread that is not a daemon.

A close gives Python objects back: the gfx's timeline pins
(`g.timeline()`, `g.bind()`) and the movies' audio and timeline pins.
`yv_pin_release()` (`bindings/share/ysp_vis_core.h`) is the host's hook
for every such release. Under the lock, Python keeps them in nodes of
the gfx and of the movie, so nothing is allocated under the lock. After
the unlock, with the GIL still held, it copies them out and gives them
back: a release can run a finalizer, which could open a screen and take
the lock again. Released under the lock, a finalizer that opened a
screen waited for itself
(`test_close_gives_movie_pins_back_after_the_lock`,
`test_gfx_timeline_release_runs_after_the_lock`: each ran into its 60 s
limit on a build with the release under the lock).

A fork resets the lock in the child (`os.register_at_fork`), and the
child forgets the screens that other threads opened
(`test_forked_child_forgets_other_threads_screens`). Before, a fork
while another thread held the lock left the child's next open waiting
forever: the test's first fork, with a thread opening and closing SIM
screens, hung without the reset; 40 of 40 passed with it. Only the
binding's state is reset, not SDL's or Xlib's.

While a window screen is open without a window thread (Linux X11, and
Windows with `window_thread` off), its frame loop runs SDL's video on its
thread. These calls, and the open of another window screen, from
another thread raise `Error`; the message gives the
`threading.get_ident()` of the thread that opened the screen, and says
that a screen whose thread ended can be closed from here. On GLX_OML
(Mesa radeonsi) that close works, and a new window opens after it
(`test_close_after_the_opening_thread_ended`); other platforms were not
checked. The binding
knows that thread, not the one that runs the frames: open and run frames
on the same thread. With the window thread on (the Windows default), the
calls go to it and work from any thread. macOS refuses every call off
the main thread before this, with a message that names the main thread.
In the test, a call made during a 2.52 s open waited 2.47 to 2.51 s for
it, and every call made after the open (16 of 19 or 20 calls) was
refused.

A ThreadSanitizer build of the extension (gcc 12, `setarch -R`, CPython
not instrumented) ran the threaded window tests and the SIM close, race,
fork, frame-loop drop and busy-drain tests (17 tests): no race in the binding's code.
All reports had their racing access in Mesa's radeonsi driver (called
from `Gfx()`, `flip()` and `close()`); with that driver suppressed, no
report. An AddressSanitizer build ran the SIM tests (106 passed, 19
skipped): no report.

SDL numbers the displays anew at each start of its video. Up to
ysp/screen.h 0.23.0, the header mapped an old id through the last 16
displays that it listed: on the 2-display Linux desktop, `modes(id)` with
an id from a `displays()` list raised `ArgumentError` after 8 more lists.
From 0.24.0 (ysp-vis 0.24.0), a display keeps the id of its first list
for the process ([Display ids that hold](screen.md#display-ids-that-hold-v0240)):
40 lists give the same ids, and `Screen(display=id)` opens the first
list's display (`test_window.py`, `test_display_ids_hold`).

What ran, on 2026-12-20, on the Linux desktop (Debian 12, gcc 12.2,
CPython 3.12.14, Octave 7.3.0 with `octave-dev` unpacked, not
installed; DISPLAY `:0.0`):

| Run | Result |
|---|---|
| ysp-vis Python tests, with `YSP_VIS_WINDOW=1` | 122 passed, 3 skipped (2 macOS only, 1 needs `YSP_VIS_AUDIO=1`); 106 passed, 19 skipped without it. The window's `display()` is the describe line's `sdl_display=` (`x_display` `:0.0`), and `find_display()` finds it by name and bounds |
| `tools/ci_python.py stubs ysp_vis` | `gen_stubs.py --check` and stubtest clean |
| Octave MEX: `test_mex_rigfile`, `test_mex_device`, `test_mex_audio` | 116, 136 and 135 checks pass |
| Octave MEX: `test_mex_vis`, `test_mex_vis_gfx`, `test_mex_video`, `test_mex_vis_text`, `test_mex_share` | 128, 133, 84, 57 and 26 checks pass |
| Octave MEX: `test_mex_vis_window` | 23 checks pass |

MATLAB was not run (license error 5201 on this machine). `ysp_rigfile.c`, `ysp_audio.c`
and `ysp_vis.c` compile with no warning under `gcc -Wall -Wextra
-Wshadow` against both R2024a's and Octave 7.3's `mex.h`.

## Sharing one implementation across modules

This section is reference and explanation. `ysp/audio.h` and
`ysp/timeline.h` keep state that more than one module must reach: a movie
in `ysp-vis` plays its soundtrack on the `ysp.audio.Audio` of the
experiment, and its clock follows a `ysp.timeline.Timeline` built in
Python. A second copy of either implementation in `ysp-vis` would be a
second device and a second timeline. So each header is compiled into one
module, its owner (`ysp.audio` and `ysp_audio`; `ysp.timeline` and
`ysp_timeline`), and the owner exports a table that other modules call
through. This is NumPy's C-API pattern. nanobind was considered and not
used: a C++ dependency, a stable ABI only from Python 3.12, the same
version coupling, and no help for MEX.

The files are in [bindings/share/](../bindings/share/):
`ysp_share.h` (the table head, the checks, the MEX loader) and one file per
owner, `ysp_audio_api.h` and `ysp_timeline_api.h`. Each lists its
functions once, as an X-macro of the header's own signatures; that one list
makes the table's struct, fills it in the owner, and makes the consumer's
forwarders (the shims).

### The table

| Field | What it is |
|---|---|
| `head.abi` | `YSP_SHARE_ABI` (1). An entry is only appended; a change to an entry raises it |
| `head.size` | `sizeof` the owner's table; a consumer refuses a smaller one |
| `head.host` | `YSP_SHARE_HOST_PYTHON` or `YSP_SHARE_HOST_MEX`: what `acquire()` takes |
| `head.library`, `head.version` | `"audio"` and the header's version string as compiled (`YAU_VERSION_STRING`); a consumer refuses another major.minor and accepts another patch ([Versions of a table](#versions-of-a-table)) |
| `head.acquire(ref, err, cap)` | a host object to its C pointer, pinned (Lifetime); NULL with a message in `err` for an object of another type, of another module, or closed |
| `head.release(ptr)` | drops one pin |
| `max_channels`, `max_voices` / `max_bases` | the configuration values that change a layout: `YAU_MAX_CHANNELS`, `YAU_MAX_VOICES`; `YTL_MAX_CHANNELS` (1024 in both timeline owners), `YTL_MAX_BASES` |
| `sizeof_<struct>` | of every struct a consumer shares with the owner: `yau_audio`, `yau_buf`, `yau_play_desc`, `yau_onset`, `yau_caps`, `yau_stream`, `yau_stream_desc`, `yau_stream_info`, `yau_wav`, `yau_wav_desc`, `yau_reader`; `ytl_timeline`, `ytl_frame`, `ytl_event` |
| the functions | audio: 36, the output, stream and WAV functions (ysp/video.h calls 16 of them). Timeline: 24, the frame-time functions (ysp/video.h calls 9, a frame loop `ytl_evaluate` and `ytl_values`) |

Not in the tables: open and close (the owner's), the arena and the event
storage (the owner's memory: a consumer gives a stream or WAV ring its own
memory), building a timeline, capture, the detectors and the WAV writer.

`ysp_audio_api_check()` and `ysp_timeline_api_check()` run the checks: the
ABI, the host, the size, the major and minor numbers of the version, each
configuration value and each struct size. A configuration macro such as
`YTL_MAX_CHANNELS` changes a struct without changing the version, so both
are checked. A refusal names what differs (`ysp_timeline:
sizeof(ytl_timeline) is ... in the owner and ... here: the two were built
with other settings`; `ysp_audio: the owner compiled ysp/audio.h 0.8.2,
this module was built against 0.7.2: the major.minor versions must match
(a patch may differ); install matching versions`).

### Versions of a table

A consumer accepts an owner whose header has the same major and minor
version and another patch number: `ysp-vis` built against ysp/audio.h
0.7.2 loads `ysp.audio` 0.7.3. This relies on one rule for every header
that a table carries (CLAUDE.md, "Changing a header"):

- A change to the layout of a struct, or to a function that a table
  carries (its signature or what it does with its arguments), bumps at
  least the minor version.
- A patch changes neither: a fix inside a function, a comment, a test.

The struct sizes and configuration values are checked too, so a layout
change that broke the rule and changed a size is still refused. A layout
change that keeps every size (two fields swapped) is not found: the rule
alone covers it. Before 2026-10-27 the check asked for the exact version
string, so every patch of an owner needed a new build of each consumer.

### How a host finds the table

- **Python**: the owner module has an attribute `_C_API`, a capsule named
  `ysp.audio._C_API` (`ysp.timeline._C_API`).
  `ysp_audio_api_import_py()` (with `YSP_SHARE_PYTHON`) calls
  `PyCapsule_Import()`, runs the checks, and raises `ImportError` with the
  reason.
- **MATLAB and Octave**: the owner MEX file exports
  `ysp_audio_api_table()` (`ysp_timeline_api_table()`) besides
  `mexFunction`. `ysp_audio_api_import_mex()` (with `YSP_SHARE_MEX`) finds
  its own file's path (`GetModuleHandleEx`, `dladdr`), loads
  `ysp_audio.<its own extension>` from that directory (`LoadLibraryExW`,
  `dlopen`), and calls the export. For a path already loaded, Windows and
  `dlopen()` return that module, so the consumer reaches the handle table
  of the owner's own commands: verified in MATLAB R2023a and Octave 10.1 on
  Windows 11 and in Octave 6.4 on Ubuntu 22.04 (WSL2), where a handle
  opened by `ysp_audio('open')` is pinned and played through the consumer.
  An owner on the MATLAB path in another directory than the consumer is
  another module; its handles are refused. MinGW exports every symbol only
  when none is marked for export, so the owners mark `mexFunction` too
  (`YSP_SHARE_MEX_ENTRY`); MATLAB on Linux and macOS exports `mexFunction`
  alone unless `build.m` gives the linker the list (not run here: CI's
  MATLAB job does).

### Lifetime

`acquire()` pins the object; the pointer stays valid until the consumer
calls `release()` with it.

- Python: `acquire()` takes a strong reference to the owner's object, so
  the object outlives its last Python name. While pinned, `close()` raises
  `BusyError`. `release()` drops the reference; the last one frees the
  object.
- MEX: a handle is a counter in the owner's table, so the consumer keeps
  the pointer, not the handle. While pinned, `'close'` raises
  `ysp_<name>:busy`. `clear ysp_audio` (or `clear mex`, or the exit) runs
  the owner's cleanup: a pinned device or timeline stays open, out of the
  handle table, and the last `release()` closes and frees it. The consumer
  keeps its `LoadLibrary`/`dlopen` reference until it has released every
  pin (`ysp_share_mex_unload()` in its `mexAtExit` hook), so the owner's
  code stays mapped. The handles of each owner start at a number of its
  own (`0x4155 * 2^32 + 1` for audio, `0x544C * 2^32 + 1` for the
  timeline), so `acquire()` does not take a handle of another module.

### Threads

The table's functions keep the header's thread rules: a consumer calls
them on the thread that uses the handle, and the stream and WAV producer
calls from one other thread. `acquire()` and `release()` run with the GIL
held (Python) or on the MATLAB thread. In Python, the timeline table's
`ytl_evaluate` is the binding's evaluate: tween callbacks run, it takes the
GIL itself, `Timeline.bind()` targets are written, and a callback that
raised returns `YSP_SHARE_ERR_HOST` (-1000) with the exception set for a
caller that holds the GIL. ysp.rt's state (the virtual clock) is per
module: each module compiles `ysp/rt.h`, and the real clock reads the same
counter in all of them.

### The consumer's build

One translation unit defines `YSP_AUDIO_API_SHIMS` and
`YSP_TIMELINE_API_SHIMS` after the headers' declarations, without their
implementations (and defines `YSP_TIMELINE_IMPLEMENTATION_GUARD`, so that
`ysp/video.h`'s implementation does not pull timeline.h's in). Each shim is
`r name(params) { return api->name(args); }`; a signature that drifts from
the header's does not compile, and a function the tables do not forward
does not link. [tests/compile/share_shims.c](../tests/compile/share_shims.c)
links `ysp/video.h`'s and `ysp/screen.h`'s implementations against the
shims, as C11 and C++17 with warnings as errors; CMake builds it
(`compile_share_shims_c`, `_cxx`) wherever ysp/video.h builds. It found one
header limit: `ysp/video.h` 0.5.0 called `YAU__NOW()` and
`YAU__SLEEP_UNTIL()` in `yvid__snd_close`, private macros of audio.h's
implementation, and the check defined them itself. ysp/video.h 0.5.1 uses
its own clock and sleep there, and the check defines nothing. The test
consumers are
[bindings/python/share_test/](../bindings/python/share_test/) (23 tests) and
[bindings/mex/tests/share_consumer.c](../bindings/mex/tests/share_consumer.c)
([test_mex_share.m](../bindings/mex/test_mex_share.m), 26 checks).

### Cost

The i7-1360P laptop of docs/audio.md, Windows 11, on AC, the measurement
lock held, 21 runs of 3 x 2,000,000 calls of `ytl_value(tl, 0 or 1)` from
the test consumer, medians of the best of 3:

| Host | Through the shim | Through the table pointer | The read it replaces |
|---|---|---|---|
| Python 3.14 (MSVC 19.44 /O2) | 1.24 ns | 1.03 ns | 0.51 ns |
| MATLAB R2023a (MSVC 19.44) | 1.03 ns | 1.25 ns | 0.52 ns |
| Octave 10.1 (MinGW-w64 gcc) | 1.27 ns | 1.06 ns | 0.53 ns |

So a forwarded call costs about 0.5 to 0.8 ns over the inline read: one
indirect call. The shim and the table pointer do not differ beyond the
run-to-run spread; the shim is in the consumer's own unit, where the
compiler may inline it into its caller.

## One way: enums

This section is reference and explanation: the bindings convention for a
closed set of values (a backend, a state, a mode, a set of flags). Each
value has one spelling in each language:

- **Python**: the member of an `enum.IntEnum` (`enum.IntFlag` for a set of
  flags) of the module. An argument takes the member only; the check is
  `PyObject_IsInstance`, and a name, a bare int, a `bool` or a member of
  another enum raises `TypeError` with the expected class
  (`backend: expected ysp.eye.Backend, got str`). A scalar result (a
  getter, a dict value, a structseq field) is the member. The module has
  no flat constants for the set and no `*_name` function or field: the
  name is `member.name`.
- **MEX**: the lower-case name, matched without case. A number is refused
  with `<module>:arg`, and the message lists the names. A scalar field of
  a returned struct is the name, `''` where the value is not known.
- **Numeric arrays stay numbers**: a column of samples, an event's
  fields, a record row. A member or a string per element costs an object
  per element. The documentation names the enum of each such column.
  Python compares them with the members (an `IntEnum` member equals its
  int); MEX's `'constants'` keeps only the numbers these arrays need.
- **One table per set**, a `ysp_enum` (`bindings/share/ysp_enum.h`) that
  both bindings include: the owning module, the class name, the kind
  (`IntEnum` or `IntFlag`), the members as lower-case names and C values,
  and a flag for the sets that MEX's `'constants'` gives. A module's own
  sets are in its `_bind.h`; a set that several modules use is in
  `bindings/share/` ([Shared sets](#shared-sets)). Python builds its
  classes from the tables at import (`bindings/share/ysp_enum_py.h`); MEX
  matches and returns names from them (`bindings/mex/ysp_mex_enum.h`). A
  name cannot differ between the two languages.

Why one way: two spellings double the tests and the documentation, and a
script that mixes them reads as two APIs. The member wins in Python
because a type checker can check it, an editor completes it, and a typo
fails at the attribute, not deep in the call. A name wins in MEX because
MATLAB and Octave have no enum that a MEX file can check cheaply, a
script reads better with names than with numbers, and
`functionSignatures.json` completes names.

Exceptions: none in the modules under the convention. A value that is a
count or a size (`TEXT_MAX`, `QUEUE`, `MAX_ROLES`) stays an int constant.
A value that crosses from one module to another needs no conversion: it
is a member of the module that takes it ([Shared sets](#shared-sets)).
`ysp.rigfile`'s `set_option()` takes the file's JSON value (`"sdk"`,
`"VIEWPixx"`), because it edits the file; it is not an enum argument.

`ysp.eye` (`ysp-eye` 0.2.0.1, MEX `ysp_eye` 2.0.0) was the first module
under the convention. `ysp.box`, `ysp.device`, `ysp.dpx` and
`ysp.rigfile` and their MEX functions followed on 2026-12-14, with
`ysp.input` for the shared input sets, and then `ysp.screen`, `ysp.gfx`
and `ysp.video` (`ysp-vis` 0.21.0.2, MEX `ysp_screen`, `ysp_gfx` and
`ysp_video` 2.0.0), with `ysp.color`'s `Space` and `Cones` (`ysp-color`
0.4.1.1). Group 3 followed the same day: `ysp.rdk`, `ysp.response`,
`ysp.timeline`, `ysp.trials`, `ysp.stair`, `ysp.quest` and `ysp.aep` and
their MEX functions (2.0.0 each), with `ysp.rt`'s `Policy` (`ysp-rt`
0.10.3.1). Group 4 finished the rollout the same day: `ysp.color`,
`ysp.audio`, `ysp.rt`, `ysp.pack`, `ysp.dataset`, `ysp.serial` and
`ysp.parallel` and their MEX functions. Every module with a binding is now
under the convention, and each has a stub.

### The rollout plan

This section is history: the rollout is complete (2026-12-14). The
order was from the most-used string arguments to the fewest. One
module a change, each with its stub and its `python-stubs` matrix entry
(Type stubs, below), its MEX `functionSignatures.json` entries, and the
version bumps of "Changing a header" in CLAUDE.md: the fourth number for
the Python distribution, the major number for the MEX function (results
change type). Survey of 2026-12-14; "ci" is case-insensitive, "cs"
case-sensitive.

| Module | Enum arguments now | Enum results now | Notes |
|---|---|---|---|
| `ysp-vis`, `ysp.gfx` and `ysp.text` | about 19 sets, strings only, ci: `units`, `dither`, `output`, `cones`, `place`, `anchor`, `shape`, `aperture` (two sets), `edge`, `dist`, `stroke_align`, `join`, `cap`, `blend`, texture `format`, `params(kind)` (cs), `space` (the `ysp.color` set, cs), text `align`, `dir` | stimulus attributes, `Stim.kind`, text `align`, `dir`, `resolved_dir` as strings | Done 2026-12-14: `ysp-vis` 0.21.0.2, MEX `ysp_gfx` 2.0.0. Text is in `ysp.gfx` (no `ysp.text` module). `space` and `cones` are `ysp.color`'s classes. `anchor` also takes an `(ax, ay)` pair: a point, not an enum, so it stays |
| `ysp-vis`, `ysp.video` | about 13, strings only: `light`, `chroma`, `backend`, `hw_decode`, `SeqWriter` `format`, `matrix`, `range`, `transfer`, `primaries`, `siting` (ci), `compression` (cs), `index(backend=, hw=)` | codec, format, color fields, backend, path, light, hw, and a record's kind, decision and why, as strings | Done 2026-12-14: `ysp-vis` 0.21.0.2, MEX `ysp_video` 2.0.0. Python: `paused=True`. MEX keeps `'paused'` as `resume`'s one name. A FRAME record's `decision` and `why` are numbers in both (MEX gave names) |
| `ysp-vis`, `ysp.screen` | 5, strings only, ci: `backend`, `settle`, `foreground`, `window_thread`, `patch_corner`; `mark(phase)` takes a checked int | `caps()` kind and backend as strings; `worst_tier`, `settle()` and `sync()` fields as ints | Done 2026-12-14: `ysp-vis` 0.21.0.2, MEX `ysp_screen` 2.0.0. Records and events stay numbers; MEX `'constants'` gives their sets as structs. The number form of the MEX options is gone (`ysp_mex_enum.h`) |
| `ysp-rdk` | 7, strings or unchecked ints, ci: `algorithm`, `aperture`, `signal`, `select`, `noise`, `edge`, `clock` | `events()` bits as an int | Done 2026-12-14: `ysp-rdk` 0.3.1.1, MEX `ysp_rdk` 2.0.0 (docs/rdk.md, "Enums"). `Event` is an `IntFlag` for the bits of `events()`, which stays a uint8 array. `ysp.rdk.Aperture` is not `ysp.gfx.Aperture` (other members and values). MEX `'constants'` gives `Event` only |
| `ysp-response` | 7, names (cs) or ints checked only against 0..15 or 0..255: `event(kind=)`, a choice's `kind`, `match`, `cross`, a source's `kind`, `Collector(mode=)`, `set_onset(src=)`; `kinds=` and `trace_kinds=` take a mask, `"all"` or a list | result kind, tiers, onset source and flags as ints | Done 2026-12-14: `ysp-response` 0.9.0.1, MEX `ysp_response` 2.0.0. `Kind`, `EventType`, `EventFlag` and `Tier` are `ysp.input`'s. `kinds=` and `trace_kinds=` take a `KindMask` (`IntFlag`, one bit per kind; `ALL` is 0xFFFF, the caller's kinds 9 to 15 too, not the union of the members). `ysp-response` 0.9.0.2 and MEX 2.1.0 add the caller's kinds and their bits: `Kind.user(n)`, `KindMask.user(n)`, `'user+n'` ([Caller-reserved ranges](#caller-reserved-ranges)). Events and `data_row()` stay numbers. `AXIS_*` stay int constants: a base that an SDL axis number is added to (`PEN` equals `PEN_PRESSURE`), not a set. The eye codes are `ysp.eye`'s `Eye` and `EyeControl` |
| `ysp-color` | 6 or 7, strings, cs: `cones`, `method`, `adapt`, `plane`, `map`; `space` a checked int; `Cal.add(gun)` a checked int | `Color.space` and `Lum.cones` as strings; gamut status and flags as ints | Done 2026-12-14: `ysp-color` 0.4.1.2, MEX `ysp_color` 2.0.0 (docs/color.md, "Enums"). Adds `LumMethod`, `Adapt`, `Plane`, `MapMethod`, `Gun` (`BLACK`, `R`, `G`, `B`, `WHITE`: the header names two of the five values, so an int for three and constants for two would be two spellings), `ErrorCode` (`Gamut.status`), and the `IntFlag` classes `Channel`, `ColorFlag`, `ConvertFlag`, `CalFlag`, `LumFlag`, `Can`; the flat constants are gone. `symmetric` is a bool in both hosts (MEX: a logical; `'one'` and `'symmetric'` are gone). The int 0 and MEX `''` for an empty name slot are gone: leave the argument out. MEX spells `display_p3` and `dkl_cart` as the table does. `convert_n()`'s flag bytes, the readings' gun column and a gamut's `below` and `above` stay numbers; MEX `'constants'` gives `Gun`, `Channel` and `ColorFlag` |
| `ysp-aep` | 6, strings (ci) or checked ints: `lik`, `kernel`, `link`, `model`, `acq`, `dim_kind[]` | `Snapshot.stop`, `stop_reason`, `Async.policy` as ints | Done 2026-12-14: `ysp-aep` 0.17.0.1, MEX `ysp_aep` 2.0.0 (docs/adapt.md, "Enums in the aep bindings"). `Async.policy` is `ysp.rt.Policy` ([Shared sets](#shared-sets)). `ErrorCode` for `Error.code`, `Snapshot.update_rc` and `threshold_rc`; `Snapshot.proposed` stays an int (an index or a code). MEX: `'strerror'` gone, no `'constants'` (no set in a numeric array) |
| `ysp-timeline` | 5, strings (ci, `-` and space read as `_`) or unchecked ints: `ease` (with the GSAP aliases), `interp`, an event's `kind`, an op's `op` | event kind, flags, base as ints; MEX gives kind as a name | Done 2026-12-14: `ysp-timeline` 0.8.2.1, MEX `ysp_timeline` 2.0.0. `Ease` keeps the header's names, one per curve. The GSAP names are a table in the READMEs, not members: an `IntEnum` alias is a second name for one member, which completion offers twice, and `power2.inOut` is not an identifier. A Bezier ease is the 4-tuple only (no `BEZIER` alone, no MEX `'curve'`). `ease=None`, `cycles="forever"` (now `math.inf`, `Inf`), `lead="none"`, the `overwrite` strings and op `'set'` (now `SET_VALUE`) are gone. An event's kind and flags stay numbers. A user kind (16 to 255) was an int argument in 0.8.2.1; 0.8.2.2 and MEX 3.0.0 take `Kind.USER` and `Kind.user(n)` (MEX `'user+n'`) and refuse the int ([Caller-reserved ranges](#caller-reserved-ranges)) |
| `ysp-dpx` | 5, upper-case names in any case or unchecked ints: `pixel_mode`, `vid_mode`, `seq_set`, `subframes(prog)`, `seq_name`; `cap(feature)` a checked int | state, model, mode and seq as an int and a `*_name` string; `cap()` as `"yes"`/`"try"`/`"no"` | Done 2026-12-14: `ysp-dpx` 0.1.3.1, MEX `ysp_dpx` 2.0.0 (docs/dpx.md, "Enums") |
| `ysp-trials` | `order=`, `interleave=` (unchecked ints), `groups` mode and order (cs strings or unchecked ints; `groups()` strings only), `Table(types=)` (cs strings or unchecked ints), jitter `dist` (strings) | `Table.types` as strings | Done 2026-12-14: `ysp-trials` 0.8.1.1, MEX `ysp_trials` 2.0.0 (docs/trials.md). Adds `JitterDist` and `ColumnType` (ysp/table.h's `ytb_type`, not `ysp-dataset`'s column types). The aliases, `FLAG_*` and `Trial.flags` (the eight bools say the same), `BALANCE_*` (`balance()`'s keywords), `DONE`, `ERR_*` and `strerror` (no call returns a code) are gone; `INVALID`, `REQUEUE`, `CONDITION` and `ANY_LEVEL` stay int values: one special value of an int field each |
| `ysp-audio` | 3, strings only, ci: `backend`, `sample`, `noise(dist)` | caps backend and position source, stream state as strings; WAV format, tier, flags as ints | Done 2026-12-14: `ysp-audio` 0.9.1.1, MEX `ysp_audio` 2.0.0 (docs/audio.md, "Enums"). `Backend`, `Sample`, `Dist`, `Tier`, `OnsetFlag` (flag), `PosSource`, `StreamState`, `WavFormat`, all `ysp.audio`'s own: `Tier` is not `ysp.input.Tier` (`yau_tier` has `WEB`). `min_tier` takes `T1` to `T3`; leave it out for off. `preroll` is seconds only: `0` starts at once (`'none'` is gone), `None` or left out is a quarter of the ring. `devices()`'s backend is a member, or `None` for a miniaudio backend the header does not drive. `ysp-vis` reaches an `Audio` through `ysp_audio_api.h` and passes no audio enum. `FOREVER`, `MAX_VOICES` and `MAX_CHANNELS` stay ints; MEX has no `'constants'` |
| `ysp-rigfile` | `bind(family)` (strings or checked ints), `set_signal(units=, device=)` and `units_factor` (cs strings) | `check` and `check_name`; a role's `family` and `family_id`; signal fields as strings | Done 2026-12-14: `ysp-rigfile` 0.7.0.1, MEX `ysp_rigfile` 2.0.0. The values that other modules take are their members ([Shared sets](#shared-sets)); `desc()` covers eye and dpx roles. `set_option()` takes the file's spelling and stays |
| `ysp-box` | 2, strings (ci) or checked ints: `family`, `encode(op)` | `Decoder.family` and `family_name()` as strings, `caps()` and `Decoder.kind` as ints | Done 2026-12-14: `ysp-box` 0.3.1.2, MEX `ysp_box` 2.0.0. `ysp.box` owns `Family`, `Op` and `Cap`, which `ysp.device` and `ysp.rigfile` use |
| `ysp-rt` | 2, strings, cs: `user_dir(kind)`, `Fit(mode)` | `Fit.add` bits as an int | Done 2026-12-14: `ysp-rt` 0.10.3.2, MEX `ysp_rt` 2.0.0 (docs/rt.md). `DirKind`, `FitMode` and the `IntFlag` `FitFlag` (what `Fit.add` returns); `FIT_POINT` to `FIT_PENDING` are gone, `FIT_POINTS` (a count) stays. MEX `'fit_add'` takes a vector of pairs, so its bits stay numbers, one per pair; `'constants'` gives `FitFlag`. `Policy` (since 0.10.3.1) is unchanged |
| `ysp-device` | `family` (cs strings or checked ints; MEX ci), `Device(kind=)` (unchecked int), a rule choice's `kind` (int, 0..15) | state and `state_name`, family and `family_name`, kind | Done 2026-12-14: `ysp-device` 0.5.2.1, MEX `ysp_device` 2.0.0 (docs/device.md, "Decisions"). The caller's kinds 9 to 15, refused there, came in `ysp-device` 0.5.2.2 and MEX 2.1.0 as `Kind.user(n)` and `'user+n'` |
| `ysp-pack` | `verify` (`use`, `open`, `none`; cs strings) | the `policy` getter and `Entry.kind` as strings | Done 2026-12-14: `ysp-pack` 0.5.0.2 (its first stub), MEX `ysp_pack` 2.0.0 (docs/pack.md). `Verify` and `Kind`; `verify=None` is gone (leave it out). `Entry.flags`, `F_STREAM` and the MEX `flags` field are gone: `Entry.stream` says the same |
| `ysp-dataset` | column types (cs strings: `int`, `int64`, `double` or `float`, `bool`, `string` or `str`, `time`, `const`) | none | Done 2026-12-14: `ysp-dataset` 0.4.0.1 (its first stub), MEX `ysp_dataset` 2.0.0 (docs/dataset.md). `ColType`, `ysp/trials.h`'s `ytr_col_type` without `CHARS`: not `ysp.trials.ColumnType` (`ysp/table.h`'s `ytb_type`, other members and values). `double`, `string` and `bool` stay, the C names; `float` and `str` (MEX also `logical` and `char`) are gone |
| `ysp-stair`, `ysp-quest` | stair `rule`, `step_type`; quest `pf`, `select`, `tiebreak`: unchecked ints | wrapped in the classes, except quest's `policy` | Done 2026-12-14: `ysp-stair` 0.3.0.2, `ysp-quest` 0.7.0.2, MEX `ysp_stair` and `ysp_quest` 2.0.0 (docs/adapt.md). The aliases are gone. stair's `Event` is an `IntFlag` (`update()`); stair has no error-code set (no call returns one), and `strerror` is gone. quest's `Async.policy` is `ysp.rt.Policy`; `ErrorCode` for `Snapshot.update_rc` |
| `ysp-serial`, `ysp-parallel` | serial `parity`, `stop_bits`, `flow`; parallel `backend`: unchecked ints (MEX serial takes names) | serial `get_lines()` and parallel `read_status()`, `read_control()` masks; policy ints | Done 2026-12-14: `ysp-serial` 0.7.1.1, MEX `ysp_serial` 3.0.0 (docs/serial.md); `ysp-parallel` 0.4.1.2, MEX `ysp_parallel` 2.0.0 (docs/parallel.md). Serial: `Parity`, `Flow`, the `IntFlag` `Line` (`get_lines()`); `stop_bits` stays an int, 1 or 2 (a count, as `data_bits`; the header has no 1.5). Parallel: `Backend`, the `IntFlag` classes `Status` and `Control`; a register read keeps the named bits only. The policy is `ysp.rt.Policy` in both ([Shared sets](#shared-sets)); `ASYNC_*` and the other flat constants are gone. A data byte and `LPT1` to `LPT3` (addresses) stay ints. MEX: names only; `'lines'`, status and control are cells of names; `ysp_parallel`'s bare-path `'open'` is gone (`'open', 'ppdev', path`) |

### Shared sets

This section is reference and explanation. A set that more than one
module takes or returns has one class, in one module, its owner. The
other modules import the owner's class and do not re-export it.

| Owner (distribution) | Classes | Used by |
|---|---|---|
| `ysp.input` (`ysp-input` 0.7.0.1) | `Kind` (with a caller-reserved range), `EventType`, `EventFlag` (flag), `Tier` | `ysp.box`, `ysp.device`, `ysp.dpx`, `ysp.eye`, `ysp.response`, `ysp.rigfile`, `ysp.screen`, `ysp.video` |
| `ysp.rt` (`ysp-rt` 0.10.3.2) | `Policy` | `ysp.quest`, `ysp.aep` (`Async.policy`), `ysp.serial` and `ysp.parallel` (the async reader's and pulser's policy) |
| `ysp.color` (`ysp-color` 0.4.1.2) | `Space`, `Cones` | `ysp.gfx` (`space=`, `cones=`, `color()`, `dir()`) |
| `ysp.gfx` (`ysp-vis`) | `Align` | `ysp.video` (`Movie.draw(place=, anchor=)`) |
| `ysp.box` (`ysp-box` 0.3.1.3) | `Family`, `Op`, `Cap` (flag) | `ysp.device`, `ysp.rigfile` |
| `ysp.eye` | `Backend`, `Clock` | `ysp.rigfile` (an eye role) |
| `ysp.dpx` | `Model`, `PixelMode` | `ysp.rigfile` (a dpx role) |

So `ysp.rigfile.Profile.desc(role)` passes straight into
`ysp.device.Device`, `ysp.eye.Tracker` or `ysp.dpx.Dpx`, and a role's
`pixel_mode` straight into `Dpx.pixel_mode()`: `isinstance` holds,
because it is the same class. A role's family is a `ysp.box.Family` for a
box device and a `ysp.rigfile.Family` (`LSL`, `EYELINK`, `PUPIL_NEON`,
`PUPIL_CORE`, `DPX`) for the others; the two classes hold no common value.

- **The tables.** `bindings/share/ysp_input_enums.h`,
  `ysp_box_enums.h`, `ysp_color_enums.h` and `ysp_rt_enums.h` hold the shared tables
  (`ysp_vis_enums.h` holds the three ysp-vis modules' own); each `ysp_enum` names its
  owner. A module's own tables stay in its `_bind.h`. MEX reads the same
  tables, so a name is the same in every MEX function.
- **The import.** At import, `ysp_penum_init()` builds the class when the
  module is the table's owner, and otherwise imports the owner and takes
  its class. It checks that the owner's class has every member of the
  table under the same name and value: an older owner fails at the
  import with `ImportError` ("upgrade ysp-input"), not later at a call.
  A missing owner fails with `ImportError` that names the distribution.
- **Dependencies.** The owner is a dependency in `pyproject.toml`
  (`ysp-input>=0.7.0`, `ysp-box>=0.3.1.2`, `ysp-color>=0.4.1.1`, `ysp-rt>=0.10.3.1`;
  `ysp-input>=0.7.0.1` for a module that takes or gives a caller's kind,
  [Caller-reserved ranges](#caller-reserved-ranges)). `ysp.input` is a module with
  only these classes and `__version__`, so a module that needs them does
  not need `ysp.box` or `ysp.device`. The direction is from the sets to
  their users: `ysp.input` imports nothing, `ysp.box` imports `ysp.input`,
  and no owner imports a user.
- **Optional owners.** `ysp.rigfile` reads a profile without `ysp.eye` or
  `ysp.dpx`: it imports them at the first eye or dpx role it reads, not at
  its own import. Without the distribution, that read raises
  `ImportError` that names it (`ysp.rigfile needs ysp.eye (the ysp-eye
  distribution) for ysp.eye.Clock`). Those two are not dependencies: a
  rig with no eye tracker should not need the EyeLink binding.
- **Not on an index yet.** `ysp-input`, `ysp-box` and `ysp-rt` come from
  this repository. CI installs them from the checkout: cibuildwheel's
  `before-test` (the precedent of `ysp-vis`) and the `python-stubs`
  job's install step.

Why owners and not one class per module: a class per module (the first
plan) made a member of one module's `Kind` fail another's `isinstance`
check, so every boundary needed `other.Kind[k.name]`, a second spelling
at each call. Why a separate `ysp.input` and not `ysp.box` as the owner
of the input sets: `ysp.eye` and `ysp.dpx` have no use for the box
protocols.

`ysp.color`'s `Space` names are the C header's `ycol_space_from_name()`
spellings except two: `display_p3` and `dkl_cart`, where the header reads
`display-p3` and `dkl-cart` (a member name cannot hold a hyphen). MEX
takes the table's names, so `'display-p3'` is refused there too.

Not shared, with the reason: `ysp.audio.Tier` is not `ysp.input.Tier`
(`yau_tier` has `WEB`, which `yin_tier` lacks, and an owner's class must
hold every member of a user's table); `ysp.dataset.ColType` is not
`ysp.trials.ColumnType` (other members and values); `ysp.rdk.Aperture` is
not `ysp.gfx.Aperture`. `ysp.serial`'s and `ysp.parallel`'s sets are
their own: `ysp.device`, `ysp.rigfile` and `ysp.box` take no parity, flow
or register mask.

### Caller-reserved ranges

This section is reference and explanation. Two headers keep a range of a
set's values for the caller and name only the range's first value,
`USER`. The bindings give each value of the range one spelling:

| Set | Range | Python | MEX |
|---|---|---|---|
| `ysp.input.Kind` (ysp/input.h) | 8 to 15 | `Kind.USER`, `Kind.user(1)` to `Kind.user(7)` | `'user'`, `'user+1'` to `'user+7'` |
| `ysp.response.KindMask` (bits of the kinds) | `1 << 8` to `1 << 15` | `KindMask.USER`, `KindMask.user(1)` to `KindMask.user(7)` | the same names, in a cell |
| `ysp.timeline.Kind` (ysp/timeline.h) | 16 to 255 | `Kind.USER`, `Kind.user(1)` to `Kind.user(239)` | `'user'`, `'user+1'` to `'user+239'` |

```python
import ysp.input as yin

k = yin.Kind.user(4)                     # <Kind.USER+4: 12>
assert k is yin.Kind(12) and k.name == "USER+4"
# ysp.device.Device(..., kind=k): the events' kind field is 12, Device.kind is k
```

- **Python.** `user(n)` is a classmethod. It returns the member for
  `USER + n` (`USER << n` in `KindMask`), so `user(0)` is `USER`. An `n`
  outside the range raises `ValueError` with the range; an `n` that is
  not an `int` (a `bool`, a member of an enum) raises `TypeError`. The
  values without a header name are pseudo-members: the class's
  `_missing_` makes one at its first use, as `enum` makes the
  combinations of an `IntFlag`, and keeps it in `_value2member_map_`. So
  `Kind(12)`, `Kind.user(4)` and a result of 12 are one object. It is an
  instance of the class, so the `isinstance` check of an argument passes
  and a type checker sees `Kind`. Its name is `USER+4` and its repr
  `<Kind.USER+4: 12>`. `list(Kind)` does not hold it, `Kind["USER+4"]`
  raises `KeyError`, and a pickle holds the value. A value outside the
  members and outside the range still raises `ValueError` (`Kind(16)` in
  `ysp.input`).
- **`KindMask`.** `KindMask.user(n)` is the bit of `Kind.user(n)`. A
  mask with a caller's bit is named from its bits, the same on CPython
  3.11 to 3.14: `KindMask.BOX | KindMask.user(4)` is
  `<KindMask.BOX|USER+4: 4128>`. A `KindMask.of(kind)` was the other
  choice; it would be a second spelling of every named bit.
- **MEX.** The name is `'user+n'`: `n` in decimal from 1, without a sign
  or a leading zero, and `'user'` for `n` 0, as Python's `user(0)` is
  `USER`. A name matches without case. A refusal lists the range as
  `'user+1' to 'user+7'`. A scalar result is the name; a set of flags is
  a cell that holds it. `'constants'` has only the members. A numeric
  array (an event, a record) stays numbers: compare with
  `c.Kind.USER + n`.
- **The tables.** `YSP_ENUM_DEF_USER(owner, cls, kind, members, doc,
  first, count)` in `bindings/share/ysp_enum.h` gives a set its range:
  `first` is the value of the member that the header names, `count` the
  count of values from it. `ysp_enum_py.h` adds `user()` and `_missing_`
  to the owner's class; `ysp_mex_enum.h` reads and writes the names. A
  module that imports the class needs nothing more.
- **Versions.** The import does not check the range. An owner older than
  the range has no `user()`, and a result in the range is then the int,
  as for a value that the table does not have. So a module whose results
  stay out of the range (`ysp.eye`'s kind is `EYE`) works with an older
  `ysp-input`, and a module that takes or gives a caller's kind
  (`ysp.box`, `ysp.device`, `ysp.response`, `ysp.rigfile`) requires
  `ysp-input>=0.7.0.1`.
- **Stubs.** `tools/gen_stubs.py` declares `def user(cls, n: int) ->
  Self` on a class with a range, so an editor completes `Kind.user` and
  a type checker refuses a bare int; the template imports `Self` from
  `typing_extensions`.

Why pseudo-members: a member for each value (`USER_1` to `USER_239`)
puts 239 names in completion and in `list(Kind)`. A plain int for the
range (`ysp.timeline` 0.8.2.1) is a second spelling, which the type
checker cannot check, and `ysp.device` 0.5.2.1 refused 9 to 15 for the
lack of a member. `user(n)` keeps one spelling for each value, keeps the
static type `Kind`, and makes nothing until a value is used.

## Reading buffers

Since the CPython 3.11 floor (2026-12-15), a Python binding reads a
buffer argument with `PyObject_GetBuffer`, which the Limited API has from
3.11. The helpers are in `bindings/share/ysp_buf_py.h`
(`ysp_pbuf_get`, `ysp_pbuf_c`, `ysp_pbuf_to`, `ysp_pbuf_bytes`,
`ysp_pbuf_release`). The rules:

- **In place.** A C-contiguous buffer with the item format and the
  alignment that the header takes goes to the header as it is.
- **One copy for other views.** A view that is not C-contiguous (flipped,
  transposed, strided) is copied once into C order, so every input that
  the 3.10 bindings took still goes in. The copy is the binding's own
  gather: `PyBuffer_ToContiguous` allocates a second temporary of the
  same size for a strided view.
- **Held for the call only.** The binding releases the buffer when the C
  call returns. While the binding holds it, the exporter cannot resize it
  (a `bytearray` raises `BufferError`), so the pointer stays valid when the
  call releases the GIL. The contents are not a snapshot: another thread
  can write to them during the call.
- **A copy where the header keeps the pointer.** `ysp.timeline`'s track
  samples, `ysp.audio`'s `Audio.buffer` (the device's own copy), the
  candidates of `ysp.aep` and `ysp.pack`'s `Pack.from_bytes` (the pack is
  read lazily, so a change to the caller's buffer would change the pack)
  keep one copy. A `ysp.video` `Movie` takes its data as `bytes` only and
  keeps the object: `bytes` cannot change, so no copy is necessary.
- **The same checks.** The format, item size and dimension checks, and
  their errors, did not change. A format that the header does not take
  is converted as before (`ysp.aep` reads a non-double buffer through
  `memoryview.tolist()`; `ysp.gfx` converts `uint8` RGB and float
  textures).

The readers that read in place since 2026-12-15: `ysp.eye`
`cam_feed` (also a crop of rows and columns, through the pitch);
`ysp.gfx` textures (`uint8` with 1, 2 or 4 channels, `uint16`) and their
`update`, number arrays (converted to doubles from the caller's memory,
with no intermediate `bytes`), the font bytes;
`ysp.video` `SeqWriter.write` (any buffer; 0.21.0.2 took `bytes` only);
`ysp.color` `convert_n` (float64 rows) and the `load` of a calibration
and of a luminance; `ysp.quest` value arrays and `load`; `ysp.aep`
`predict_p_many`, `predict_f_many` and `load`; `ysp.dpx` the M16 and C48
encoders and decoders and the CLUT (an input that overlaps `out=` is
copied first); `ysp.audio` `Stream.write` (float32); `ysp.trials` a
table's CSV, `Table.from_bytes`, record and update arguments, `load` and
`restore`; `ysp.pack` `xxh64` and `entry_hash`; `ysp.serial` `Port.write`;
`ysp.box` `decode`; `ysp.stair` `load`. `ysp.dataset` takes `bytes` only
and read them in place before.

**The cost.** Intel Core i5-14500, Linux 6.11.5 (liquorix), CPython
3.12.14, the extensions built `-O2` by setuptools, 2026-12-15, load
average 0.4 to 0.8, no other job. Each benchmark pinned to CPU 4 (a
P-core), random `uint8` data, 2000 calls a run, 5 runs, the median of the
run medians, two runs of the benchmark (the range of the medians). The
copy is the release before the change (`ysp-eye` 0.5.1.1, `ysp-vis`
0.21.0.2), in place is the release after (0.5.1.2, 0.21.0.3).
`cam_feed` ran on a WEBCAM tracker that is FAILED, as in
[Eye trackers](#eye-trackers-yspeye-ysp_eye). The simulated display does
no upload, so its numbers are the binding's own cost. The window is
800 x 600 on X11, AMD Radeon RX 6600, Mesa 22.3.6; its numbers are the
CPU time of the call, not the GPU's.

| Call | Size | The copy | In place |
|---|---|---|---|
| `cam_feed`, RGB | 640 x 480 | 61.6 us | 30.1 us |
| `cam_feed`, RGB | 1280 x 720 | 192.1 to 192.2 us | 96.0 to 96.3 us |
| `Texture.update`, RGBA8, simulated display | 512 x 512 | 70.9 to 71.6 us | 0.1 us |
| `Texture.update`, RGBA8, simulated display | 1024 x 1024 | 288.2 to 289.8 us | 0.1 us |
| `Texture.update`, RGBA8, window | 512 x 512 | 125.2 us | 83.9 to 84.1 us |
| `Texture.update`, RGBA8, window | 1024 x 1024 | 491.3 to 491.8 us | 331.7 to 332.0 us |

## Type stubs

This section is reference and explanation. A Python module with a stub
ships `ysp-stubs/<name>.pyi` in its wheel: the types of each class,
method, argument and result, with the docstrings. mypy and pyright check
calls with it before a script runs, and an editor completes members and
dict keys. `ysp.eye` was the first (2026-12-14); `ysp.input`,
`ysp.box`, `ysp.device`, `ysp.dpx` and `ysp.rigfile` followed the same
day, then `ysp.color`, `ysp.screen`, `ysp.gfx` and `ysp.video`, then
`ysp.rt`, `ysp.rdk`, `ysp.response`, `ysp.timeline`, `ysp.trials`,
`ysp.stair`, `ysp.quest` and `ysp.aep`, then `ysp.audio`, `ysp.pack`,
`ysp.dataset`, `ysp.serial` and `ysp.parallel`, and `ysp.color` and `ysp.rt`
got their remaining classes: every Python module has a stub. A stub imports the owners of the
classes it names (`import ysp.input`), so the owner's stub must be
installed too.

**The layout.** PEP 561's stub-only package: the wheel installs the
folder `ysp-stubs/` beside `ysp/`, and mypy, pyright and stubtest read
`ysp-stubs/eye.pyi` for `ysp.eye`. A stub beside the extension
(`ysp/eye.pyi`) needs `ysp/py.typed`, and the namespace `ysp` is shared
by every distribution: measured with a dummy second wheel, `uv pip
uninstall` of one removes the `py.typed` of all, and the other modules
then lose their types. In the stub-only folder each file belongs to one
distribution. A module without a stub gives mypy's `import-untyped`,
which is true.

**The generator.** `tools/gen_stubs.py` writes the stub from two
sources: a template that a person writes, `bindings/python/<dist>/<name>.pyi.in`,
which holds the types only, and the installed module, which holds what
has a value at run time. From the module it takes:

- each enum class with its members and values (from the C table), and
  `user(n)` for a class with a caller-reserved range, at the template's
  `# @generated` line, and the int constants;
- each structseq's fields, their order (checked against
  `__match_args__`) and their docstrings; a `NamedTuple` keeps the fields
  of the template;
- every docstring of the module, its classes and their methods;
- the public names: a name in the module and not in the template, or in
  the template and not in the module, is an error.

It refuses a module whose `__version__` differs from its
`pyproject.toml`. It writes with `ast.unparse`, so the output is the
same for the same inputs, and the file's first line names the module's
version. `--check` regenerates in memory, prints a unified diff and
exits 1 if the committed file differs.

**The checks.** The `python-stubs` job in `.github/workflows/ci.yml`
builds and installs every distribution on CPython 3.12 in one
environment (a stub names the classes of the modules it imports): it
fetches miniaudio.h for `ysp-audio` and builds the ysp-vis natives (as
`vis-linux` does, without FFmpeg). Then `tools/ci_python.py stubs` takes
each distribution that has a `ysp-stubs/*.pyi` in the checkout, runs
`gen_stubs.py --check` on its modules, then mypy's stubtest from
outside the checkout (it imports from the working folder first). A
failure does not stop the other distributions; the job fails at the end
and its summary names each failure. Until 2026-12-15 this was one job per
distribution, each of which built all of them to check one. stubtest
compares each parameter's name and kind with the function's
`__text_signature__`, so every method of a module with a stub has a text
signature in its docstring (`name($self, /, ...)` then `--`). Text
signatures take no annotations, so the types stay in the template; the
template's defaults are checked by the diff, not by stubtest. CI pins
3.12 because `ast.unparse` can change its output between versions; the
generator runs on 3.10 and later.

**Why this design.** Two other designs were rejected:
parsing the C tables (method tables, `PyArg_ParseTupleAndKeywords`
format strings) breaks on each new idiom, and types in the docstrings
cannot hold a `TypedDict` and do not fit in a text signature. The
template keeps the types that only a person knows (a dict's keys, `None`
where a value is not known), and the module supplies every value that
can drift.

**MEX.** `bindings/mex/functionSignatures.json` gives MATLAB tab
completion: the commands of each MEX function with a stub entry, and the
names of its enum arguments. The MEX functions build in one folder, so
one file serves all. MATLAB cannot complete the value of a struct field,
so the names of an `'open'` struct are not completed. Octave does not
read the file. The MEX test parses it with `jsondecode`, checks that each
command exists and that the names equal the ones the function takes; the
MATLAB CI job runs `validateFunctionSignaturesJSON` on it.

**Adding a module.**

1. Put the module's enums in its table and give every method a text
   signature (One way: enums, above).
2. Write `bindings/python/<dist>/<name>.pyi.in`: the imports, the
   `# @generated` line, and the classes and functions with their types.
3. Install the module and run `python tools/gen_stubs.py ysp.<name>`;
   commit `ysp-stubs/<name>.pyi`.
4. In `setup.py`, add `packages=["ysp-stubs"]` and its `package_data`; in
   `MANIFEST.in`, include the stub and the template.
5. Nothing to add to CI for the stub: `python-stubs` checks each
   committed `ysp-stubs/*.pyi`. A template without its stub fails the
   job's coverage check.
6. Add the MEX function's entries to `functionSignatures.json` and a
   check in its MEX test.

## Units

Every time in a binding is seconds, as a `double`: the arguments, the
returned values, the constants and the clock read (`ysp.serial.now()`,
`ysp.parallel.now()`, `ysp_serial('now')`, `ysp_parallel('now')`). No binding takes or returns
milliseconds or microseconds, and a name does not carry the unit. The
binding rounds each time to the nearest nanosecond for the C call and
refuses a negative or NaN time before the call. "Wait forever" is
`math.inf` in Python and `Inf` in MATLAB and Octave; 0 polls where the C
call can poll. [Conventions](conventions.md) lists the exceptions.

| Binding | Times in seconds |
|---|---|
| `ysp.serial` | `now()`, `read(n, timeout)`, `Port(write_timeout=, rt_runtime=, rt_deadline=, rt_period=)`, `pulse(on, off, width)`, `pulse_async(on, off, width)`, `send_break(duration)`, `async_wait(timeout)`, the `async_read()` stamps, `write_timeout`, `sched`, `TIMEOUT_INFINITE` (`math.inf`), `DEFAULT_WRITE_TIMEOUT`, `DEFAULT_RT_*` |
| `ysp.parallel` | `now()`, `Port(rt_runtime=, rt_deadline=, rt_period=)`, `pulse(value, width)`, `pulse_async(value, width)`, `sched`, `DEFAULT_RT_*` |
| `ysp_serial` (MEX) | `'now'`, the `'read'` timeout, the `'pulse'` and `'pulseasync'` widths, the `'break'` duration, the `open` struct (`write_timeout`, `min_hold`, `rt_runtime`, `rt_deadline`, `rt_period`) and the `'async_read'` stamps |
| `ysp_parallel` (MEX) | `'now'`, `'pulse'` and `'pulseasync'` widths, the RT struct and `'sched'` (`runtime`, `deadline`, `period`) |
| `ysp.quest`, `ysp.aep` and their MEX | `Async.wait(seq, timeout_s)` |
| `ysp.trials` and its MEX | the jitter bounds; a drawn jitter gives `s`, and its exact `ns` beside it |
| `ysp.box` | the read time `t` of `decode()`, `Event.t` (with the exact `t_ns` beside it), `Event.unc`, the `width` of `encode()`, `fixed_pulse()`, `tick()`, `SLOW_WRITE`, `UNC_MAX` |
| `ysp_box` (MEX) | the `'decode'` read time, the events' `t` (with `t_ns`, int64) and `unc`, the `'encode'` width, `'family'` (`fixed_pulse`, `tick`), `'constants'` (`SLOW_WRITE`, `UNC_MAX`) |
| `ysp_rdk` (MEX) | as `ysp.rdk`: `'start'`, `'update'`, the `t0` and steps of `'replay'` and `'trajectory'`, `'get'` (`last.t`, with `last.ns` beside it), the desc's `lifetime` and `frame_period`, `'ages'` |
| `ysp.pack` and its MEX | none: sizes and offsets are bytes |
| `ysp.rt` and `ysp_rt` (MEX) | `now()` (and `now_ns()`, exact), `real_now()`, `sleep_until(t, spin)`, `sleep(duration, spin)`, `spin_until(t)` and their lateness, `DEFAULT_SPIN`, `VIRTUAL_T0`, `virtual_begin(t0)`, `clock_info()` resolution, `correlate()`'s `t`, `width`, `timeout` (and `other` when the clock returns seconds; `t_ns` exact), `Fit(tick=, bucket=, slope_span=, restart=, restart_hold=, max_width=)`, `Fit.add(ticks, t, width)`, `Fit.map()` (and `map_ns()`, exact), `Fit.info()` times; exact to the ns below 2^23 s (about 97 days) |
| `ysp.dataset` and its MEX | every `time` column of trials.csv and of a stream, and every `_s` column of frames.csv, events.csv and clock.csv; rounded to the nearest ns, so ns -> s -> ns holds below 2^23 s. A data value may be negative (a residual, an SOA), and `NaN` is missing, not refused |
| `ysp.rdk` | `start(seed, t)`, `update(t)`, the `t0` and step rows of `replay()` and `trajectory()`, `Field.last` (`t`, and its exact `ns` beside it), `Field(lifetime=, frame_period=)`, `ages()`; exact to the ns below 2^23 s (about 97 days) |
| `ysp.device` | `now()`, the events' `t` and `unc` (`t_ns` exact beside `t`), `Device(pulse=, min_hold=, probe=, retry=, silent=, max_width=)` (`probe` and `silent` take `math.inf` for none), `wait_running(timeout)`, `wait(timeout)`, `pulse(code, width)`, `last_out()`, `stats()` (`last_rx` and the fit's times), `source()` (`lo`, `hi`), `Rule(width=)`, `Rule.arm(start, until)` and `window()` (`math.inf`: no end), `Rule.info()` and `fires()`, `Sim(frame=, tail=)`, `Sim.edge(t)`, `press(t, duration)`, `unplug(start, stop)`, the `writes()` and `lines()` stamps |
| `ysp.rigfile` | a role's `pulse`, `ftdi_latency`, `latency` (`p5`, `median`, `p95`, `max`) and `bounds` (`lo`, `hi`; `lo_ns` and `hi_ns` exact), `display` (`onset_offset`, `onset_offset_ns` exact), `source()` (`lo`, `hi`), `desc()['pulse']`, an eye role's `max_width` (`role()['eye']` and `desc()`), a signal's `late` and `set_signal(late_s=)`; lengths in mm |
| `ysp_device`, `ysp_rigfile` (MEX) | the same, with `Inf` for `math.inf`; an event's `t_ns` is `int64` |
| `ysp.eye` and `ysp_eye` (MEX) | `now()`, a sample's `t` and `unc` (`t_ns` exact, `dev_ns` the device's ns), an event's `t` and `unc`, `mark(text, t)`, every timeout (`wait_running`, `wait`, `command`, `record_*`, `file_*`; `math.inf`/`Inf` for `wait_running` and `wait`), the open's `probe`, `max_width`, `retry`, `silent` (`math.inf`/`Inf`: never LOST) and `poll`, `map_time()`'s result (its argument is the device's ns), `stats()` times (`last_rx`, `latency`, `busy`, the fits' times), `source()` (`lo`, `hi`), the webcam's `cam_feed` time (`None`/`[]`: now), the `cam` settings `settle` and `capture`, and `cam_stats()` times (`latency`, `stalled_since`, each stage's `mean`, `p50`, `p99`, `max`) |
| `ysp.response` and its MEX | `arm(t)`, `set_onset(t, residual=, uncertainty=)`, `update(now)`, `key(t, ...)`, `score(events, onset, arm=, end=)`, the desc's `min_rt`, `duration` (`math.inf`/`Inf`: no deadline) and `max_hold`, a source's `lo` and `hi`, the event's `t` and `unc` (from `unc_us`), and every time of the result and the entries; the exact ns beside each absolute time and the RT (`t_ns`, `rt_ns`, `t_onset_ns`, `t_response_ns`); exact to the ns below 2^23 s |
| `ysp.audio` and `ysp_audio` (MEX) | `now()` (`now_ns()` exact), every time argument (`play_at(t)`, `play(at=)`, `stop(at=, ramp=)`, `gain(at=, ramp=)`, `wait(timeout)`, the synthesis `duration`, `ramp`, `period`, `onset_offset`, a ring's and a preroll's length, `frame_at(t)`, `sample_at(t)`, a capture's `frame_at(t)` and `offset`) and result (`lead` with `lead_ns`, `caps()` and `info()` times, `time_of()` as `(s, ns)`); a record gives `target`, `onset`, `residual` and `rendered_at` in seconds and their `_ns` exactly. Frame and sample counts stay integers |
| `ysp.timeline` and `ysp_timeline` (MEX) | every time argument (`evaluate(onset, period)`, `anchor`, `skip`, `rate`, `wait`, `at`, the tween options `duration`, `delay`, `start`, `stagger`, key and event times, track `t0` and `period`, `peek`'s window) and result (`base_time`, `rt_time`, `window`, `next_due`, `horizon`, a sequence's cursor); a landing record gives `time`, `onset` and `residual` in seconds and `time_ns`, `onset_ns` and `residual_ns` exactly |
| `ysp.dpx` and `ysp_dpx` (MEX) | `now()`, the events' `t` and `unc` (`t_ns` exact beside `t`), `Dpx(poll=, retry=, stall=)`, `wait(timeout)` (`math.inf`/`Inf`: forever), `pulse(code, width)`, `vsync(code, width, deadline)`, `video()`'s `period` (`period_ns` exact), `map()` (`map_ns()` exact; MEX `[t, t_ns]`), `stats()` times, `subframes()`'s `period` argument (or `period_ns=`; in MEX an `int64` is ns) and its `period`, `latency`, `onset` and `dur` (each `_ns` exact), the records' times (`_ns` exact), `Sim(write=, read=, jitter=, period=)`, `Sim.din(datum, t)`, `Sim.dout()`'s `t`. A device time (`device_ns`) stays an integer: ns since the device's power-up |
| `ysp.video` (ysp-vis) and `ysp_video` (MEX) | `play(at)`, `pause(at)`, `seek(t, resume)`, `seek_frame(i, resume)`, `movie_time(t)`, the soundtrack's `ramp` and `ring`; a record's `onset`, `due`, `residual` and `movie_t`, an event's `t` and its other times (`requested`, `target`, `length`), `info` and `probe()`'s `duration`; the exact ns beside each (`_ns`, `int64` in MEX). Frame counts and indexes stay integers |
| `ysp.screen`, `ysp.gfx` (ysp-vis) and `ysp_screen`, `ysp_gfx` (MEX) | `flip_at(t)`, the options `onset_offset`, `sim_period`, `settle_min`, `settle_max`, `panic_window`, `panic_grace`, `key_dedup`; a frame's `onset` and `period`, a record's `target`, `planned`, `onset`, `residual` and `phases`, an event's `t` and `unc`, an abort's `t`, a mode's `period`, `caps()` (`period`, `margin`) and `settle()` times, `now()`; the exact ns beside each absolute time and the residual (`_ns`, `int64` in MEX). A text's `layout_time`, `build_time` and `upload_time`, a font's `build_time` |

## Versions

A Python distribution's version is its header's version. A change to the
binding alone adds a fourth number, which counts such changes and goes away
when the header's version moves: `ysp-serial` 0.5.0.1 is `ysp/serial.h`
v0.5.0 with the change to seconds, and `ysp-parallel` 0.4.0.1 is
`ysp/parallel.h` v0.4.0 with the same change, and so was `ysp-rdk`
0.2.0.1 for `ysp/rdk.h` v0.2.0 (now 0.3.1, the header's v0.3.1). `ysp-serial` 0.5.0.2 is the second
binding-only change to `ysp/serial.h` v0.5.0: the async reader. `ysp-serial`
0.5.1 is `ysp/serial.h` v0.5.1 (a comment change) without a fourth number,
and has the API of 0.5.0.2; 0.6.0 is `ysp/serial.h` v0.6.0 (`pulse_async`
without I/O, the width from the onset write's start, `min_hold`), and
0.6.1 is `ysp/serial.h` v0.6.1 (`Port.driver`, `Port.rts_via_dtr`, the
`driver` key of `list_ports`); 0.6.2 was `ysp/serial.h` v0.6.2 (a pulse
width near `INT64_MAX` saturates); 0.7.0.1 was `ysp/serial.h` v0.7.0
(closing an exclusive port releases it on Linux); 0.7.1 was `ysp/serial.h`
v0.7.1 (its documentation only); 0.7.2 is `ysp/serial.h` v0.7.2 (a
timed `read(all=True)` and write read the clock before they look).
`ysp-parallel` 0.4.1 was `ysp/parallel.h`
v0.4.1, without the fourth number, 0.5.0 was `ysp/parallel.h` v0.5.0
(a desc field that the backend does not read raises), and 0.6.0 is
`ysp/parallel.h` v0.6.0 (`Port()` with no port named takes the only one
listed; `Port.name`); 0.6.1 is v0.6.1 (a build fix). The MEX `ysp_parallel` is 2.1.0 with it (`'info'`). PEP 440 accepts the fourth
number as a release segment, and 0.5.0.1 sorts after 0.5.0 and before
0.5.1. A post-release (0.5.0.post1) was not used: it means "no code
changed", and this change breaks the API. Each package's tests check that
`__version__` equals the version in `pyproject.toml`.

On 2026-10-27 the floor moved from CPython 3.8 to 3.10 (3.8 is past its
end of life): `Py_LIMITED_API` 0x030A0000, `cp310-abi3` wheels and
`requires-python >= 3.10`. CI builds each wheel on CPython 3.10 and tests
it there and on 3.14 (ysp-vis on 3.10 only). This is a change of the binding alone, so every
package whose header did not move got the next fourth number:
`ysp-aep` 0.16.0.1, `ysp-box` 0.3.1.1, `ysp-color` 0.4.0.1,
`ysp-dataset` 0.2.0.1, `ysp-device` 0.5.1.1, `ysp-pack` 0.4.0.1,
`ysp-parallel` 0.4.1.1, `ysp-quest` 0.7.0.1, `ysp-rdk` 0.3.0.1,
`ysp-response` 0.7.0.1, `ysp-rigfile` 0.5.1.1, `ysp-rt` 0.9.1.1,
`ysp-serial` 0.6.2.1, `ysp-stair` 0.3.0.1, `ysp-timeline` 0.8.1.2,
`ysp-trials` 0.6.0.1, and `ysp-vis` went to 0.10.4 with `ysp/screen.h`. `ysp-audio` is 0.7.3, the
header's (32-bit Windows, the same day). The MEX files did not change.

On 2026-12-15 the floor moved from CPython 3.10 to 3.11: `Py_LIMITED_API`
0x030B0000, `cp311-abi3` wheels and `requires-python >= 3.11`. The
reason is `PyObject_GetBuffer`, which the Limited API has from 3.11: the
bindings read the caller's buffers in place ([Reading
buffers](#reading-buffers)). CI builds each wheel on CPython 3.11 and
tests it there and on 3.14 (ysp-vis on 3.11 only). Every package got
the next fourth number: `ysp-aep` 0.17.0.2, `ysp-audio` 0.9.1.2,
`ysp-box` 0.3.1.4, `ysp-color` 0.4.1.3, `ysp-dataset` 0.4.0.2,
`ysp-device` 0.5.2.3, `ysp-dpx` 0.2.0.2, `ysp-eye` 0.5.1.2,
`ysp-input` 0.7.0.2, `ysp-pack` 0.5.0.3, `ysp-parallel` 0.4.1.3,
`ysp-quest` 0.7.0.3, `ysp-rdk` 0.3.1.2, `ysp-response` 0.9.0.3,
`ysp-rigfile` 0.9.0.1, `ysp-rt` 0.10.3.3, `ysp-serial` 0.7.1.2,
`ysp-stair` 0.3.0.3, `ysp-timeline` 0.8.2.3, `ysp-trials` 0.8.1.2 and
`ysp-vis` 0.21.0.3. The MEX files did not change.
Under that floor, CPython's headers drop the cast in `Py_INCREF()`, `Py_XINCREF()`, `Py_XDECREF()` and `Py_NewRef()`, and GCC 14 refuses a `PyTypeObject*` there (GCC 12 and Clang only warn). The same day, `ysp-device`, `ysp-dpx`, `ysp-eye`, `ysp-response`, `ysp-timeline` and `ysp-vis` got `(PyObject*)` casts, and every `setup.py` passes `-Werror=incompatible-pointer-types` to GCC and Clang, so a local build fails as CI does. The object code does not change, so these packages keep their numbers, as for the recompiled `ysp_enum_py.h` below (`ysp-eye` moved for another reason: 0.5.1.3).

A MEX function that reports a version has its own number, apart from
its header's. `ysp_serial('version')` returns 3.0.0 (2026-12-14: enums
as names only, group 4 below; 2.0.0, 2026-10-11:
seconds and the async reader; v1 took milliseconds and microseconds and had
`now_us`; 2.1.0, 2026-10-12: the `min_hold` setting; 2.2.0, 2026-10-12:
`driver` and `rts_via_dtr` in `'info'`, `driver` in `'list'` and
`'find'`), and its second output is the version of `ysp/serial.h` in the
build. The MEX functions of 2026-10-25 (`ysp_rt`, `ysp_box`, `ysp_rdk`,
`ysp_device`, `ysp_rigfile`, `ysp_response`, `ysp_timeline`,
`ysp_dataset`, `ysp_pack`) do the same: `'version'` returns 1.0.0, and
its second output is the version of the header. `ysp_dataset` is 1.1.0
since 2026-11-18: frames.csv's `extension_s` (ysp/dataset.h 0.3.0); the
Python `ysp-dataset` of the same change is 0.3.0, the header's. ysp/dataset.h
0.4.0 (2026-11-18) adds `yds_stream_check()`, which neither binding wraps:
`ysp-dataset` is 0.4.0, the header's, with no binding change, and the MEX
`ysp_dataset` stays 1.1.0. `ysp_pack` is 1.1.0 since
2026-10-26: `'verify'` of one entry hashes it under `'none'` too
(`ypak_verify_entry()`, ysp/pack.h 0.4.0). `ysp_audio` is 1.0.2 since
2026-10-27: WAV paths are passed as UTF-8 (`mxArrayToUTF8String()`;
ysp/audio.h 0.7.3). It was 1.0.1 since
2026-10-27: `Inf` as the timeout of `'wait'` is `INT64_MAX` ns (ysp/audio.h
0.7.2; 1.0.0 passed 2^62 ns). `ysp_device` is 1.0.1 since 2026-10-27:
`Inf` as the timeout of `'wait_running'` is `INT64_MAX` ns (ysp/device.h
0.5.1; 1.0.0 passed `INT64_MAX / 2`). `ysp_timeline` is 1.1.0 since 2026-10-26: the shared table,
`'pins'`, `ysp_timeline:busy`, and handles from `0x544C * 2^32 + 1`. The
Python `ysp-timeline` of the same change is 0.8.1.1 (ysp/timeline.h
v0.8.1), and `ysp-audio` is 0.7.2, the header's. `ysp_color` had
no number of its own until 2.0.0 (group 4, below): `'version'` returned the
header's. The adaptive MEX functions and `ysp_trials` had none either
until 2.0.0 (group 3, below).

`ysp-eye` is 0.12.1 (2026-12-21: the header's v0.12.1, the silence and stall checks' clock order; no binding change). 0.12.0 (2026-12-21: the header's v0.12.0; `error` gives a FAILED tracker's reason without reading the state first). 0.11.0.1 (2026-12-21: the header's v0.11.0; `wait_running()` picks its last 50 ms slice by the clock before the slice). 0.10.0 (2026-12-20: the header's v0.10.0 and `stats()["probe_backoffs"]`). 0.9.0 (2026-12-18: the header's v0.9.0; `dummy` on a backend but EyeLink and `port` on EyeLink, the mouse or the webcam raise `Error`, and `address` is `""` for the mouse and the webcam). 0.8.0 (2026-12-16: the header's v0.8.0; a method or
argument that works on one backend has the backend in its name, as the
header's call: `eyelink_read()`, `eyelink_saved()`, `pupil_core_notify()`,
`eyelink_restore=`, `stats()["eyelink_mode"]`; 0.7.0's names are gone).
0.7.0 (2026-12-16: the header's v0.7.0, variable reads, save and restore,
notifications, `commands=`). 0.6.0 (2026-12-15: the header's v0.6.0, `cal_shown()`;
the fourth number goes away with the header's move). 0.5.1.3 (2026-12-15: binding change 3, a wait that the
exit's close ends does not return). 0.5.1.2 (2026-12-15: binding change 2, the CPython 3.11
floor, `cam_feed` reads the frame in place). 0.5.1.1 (2026-12-15: the
header's v0.5.1 and binding change 1, the webcam: `Backend.WEBCAM`, `PixelFormat`, `cam=`,
`cam_feed()`, `cam_lost()`, `cam_stats()`). 0.4.0 to 0.5.0 were the
header's, with no binding change. 0.3.1 (2026-12-14: the header's v0.3.1, a fix in the
EyeLink waits under `desc.now`; no binding change). 0.3.0 (2026-12-14:
the header's v0.3.0, whose new `desc.cam.ort_api_base` the binding does
not bind). 0.2.1.1 (2026-12-14:
the header's v0.2.1, casts only, and
binding change 1: `Kind`, `EventType`, `EventFlag` and `Tier` are
`ysp.input`'s classes; 0.2.1 was the header's alone). 0.2.0.1 (2026-12-14): the enums as `IntEnum` and `IntFlag`
members only, the flat constants and the `*_name` functions and fields
removed, the stub `ysp-stubs/eye.pyi`; 0.2.0 was the header's,
2026-12-13: `info()["serial"]`, the mouse emulation's backend, `mouse=`
and `mouse_feed()`). `ysp_eye('version')` returns 3.1.1 (2026-12-21: `'error'` no longer reads the state first, ysp/eye.h v0.12.0; 3.1.0, 2026-12-20: `stats.probe_backoffs`, ysp/eye.h v0.10.0; 3.0.0, 2026-12-16: `'eyelink_read'`,
`'eyelink_saved'`, `'pupil_core_notify'`, the open field
`eyelink_restore`, `stats.eyelink_mode`; the major number moved because
2.4.0's commands and field are renamed; 2.4.0, the same day: the
header's v0.7.0 calls and the open field `commands`; 2.3.0, 2026-12-15: `'cal_shown'`; 2.2.0, 2026-12-14: backend `'webcam'`,
the open field `cam`, `'cam_feed'`, `'cam_lost'` and `'cam_stats'`; 2.1.0,
the same day: the input sets' names from the shared tables, which add `'user'` to `Kind` in
`'constants'`; 2.0.0, the same day:
enums as lower-case names only, in and out, `'strerror'` and the
`*_name` fields removed, `'constants'` reduced to the numbers of the
numeric arrays; the major number moved because results changed type, as
`ysp_serial` 2.0.0 did; 1.1.0 added `info.serial`, the open fields
`serial` and `mouse`, and `'mouse_feed'`), and its second output is the
version of `ysp/eye.h`.
`ysp-dpx` is 0.2.0.1 (2026-12-14: `ysp/dpx.h` v0.2.0, `stats()` has `flips`, `flips_failed`, `out_err` and `out_err_out`; 0.1.3.1: enums as members only, the stub; 0.1.3 is `ysp/dpx.h` v0.1.3, libdpx loaded with `RTLD_DEEPBIND` on glibc; 0.1.2 Pixel Mode on each device; 0.1.1 the M16 words). `ysp_dpx('version')`
returns 2.1.0 (2026-12-14: the same four `'stats'` fields; 2.0.0: enums as names only, in and out; 1.0.1: the constants `ORIENT_REAR` and `ORIENT_CEILING`, which `test_mex_dpx.m` used and the table lacked), and its second output is the version of the header.

Group 3 of the enum rollout (2026-12-14, [One way: enums](#one-way-enums))
is binding change 1 of each header's version: `ysp-rdk` 0.3.1.1,
`ysp-response` 0.9.0.1, `ysp-timeline` 0.8.2.1, `ysp-trials` 0.8.1.1,
`ysp-aep` 0.17.0.1 and `ysp-rt` 0.10.3.1 (the `Policy` class and the
stub); `ysp-stair` 0.3.0.2 and `ysp-quest` 0.7.0.2 (their second binding
change, after the CPython 3.10 floor). The MEX `ysp_rdk`, `ysp_response`
and `ysp_timeline` go from 1.0.0, 1.1.0 and 1.1.0 to 2.0.0; `ysp_trials`,
`ysp_stair`, `ysp_quest` and `ysp_aep` had no number of their own and
start at 2.0.0 (results changed type, so the major number of the
version they would have had moves): `'version'` returns it, and its
second output is the version of the header.

Group 4, the last of the enum rollout (2026-12-14), is one more binding
change of each header's version: `ysp-color` 0.4.1.2, `ysp-rt` 0.10.3.2,
`ysp-pack` 0.5.0.2 and `ysp-parallel` 0.4.1.2 (the next fourth number);
`ysp-audio` 0.9.1.1, `ysp-dataset` 0.4.0.1 and `ysp-serial` 0.7.1.1 (their
first binding change on these header versions; `ysp-audio` now reports
`__version__` as the header's version plus the fourth number). The MEX
`ysp_audio`, `ysp_rt`, `ysp_pack` and `ysp_dataset` go to 2.0.0 and
`ysp_serial` to 3.0.0 (results changed type); `ysp_color` and
`ysp_parallel` had no number of their own and start at 2.0.0, with a
`'version'` whose second output is the version of the header.

The caller-reserved ranges (2026-12-14,
[Caller-reserved ranges](#caller-reserved-ranges)) are one more binding
change: `ysp-input` 0.7.0.1, `ysp-box` 0.3.1.3, `ysp-device` 0.5.2.2,
`ysp-rigfile` 0.7.0.2, `ysp-response` 0.9.0.2 and `ysp-timeline` 0.8.2.2.
`ysp-dpx`, `ysp-eye`, `ysp-vis` and the other modules that compile
`ysp_enum_py.h` recompile it with no change of behavior and keep their
numbers. The MEX `ysp_box`, `ysp_device`, `ysp_response` and
`ysp_rigfile` go to 2.1.0: they take more names, and a result that was
`''` is now `'user+n'`, still a name. `ysp_timeline` goes to 3.0.0: it
refuses the numbers 16 to 255 that 2.0.0 took as a user kind.

The enum change of 2026-12-14 ([One way: enums](#one-way-enums),
[Shared sets](#shared-sets)) changed no header, so each Python
distribution got the next fourth number and each MEX function whose
results changed type the next major number: `ysp-input` 0.7.0 (new; the
version of `ysp/input.h`, whose sets it holds), `ysp-box` 0.3.1.2,
`ysp-device` 0.5.2.1, `ysp-dpx` 0.1.3.1, `ysp-rigfile` 0.7.0.1 and
`ysp-eye` 0.2.1.1; MEX `ysp_box` 2.0.0, `ysp_device` 2.0.0, `ysp_dpx`
2.0.0, `ysp_rigfile` 2.0.0 and `ysp_eye` 2.1.0 (its names were already
names; `Kind` in `'constants'` gained `USER`). The ysp-vis turn of the
same day: `ysp-vis` 0.21.0.2, `ysp-color` 0.4.1.1 (the owner of `Space`
and `Cones`), and the MEX `ysp_screen`, `ysp_gfx`, `ysp_video` and
`ysp_vis` 2.0.0 (from 1.7.1: results changed type, and a movie record's
`decision` and `why` became numbers).

`ysp-vis` is 0.23.0.1 (2026-12-20: the binding of `ysp/screen.h`
0.23.0's display by name: `find_display()`, `Screen.display()` and
`Display.x_display`; MEX `ysp_screen`, `ysp_gfx`, `ysp_video` and
`ysp_vis` 2.1.0: `'find_display'`, `'display'`, a display row's
`x_display`). 0.23.0 (2026-12-18: `ysp/screen.h` 0.23.0, a display by
name and bounds and the display used, not bound; built on `ysp/audio.h`
0.10.0, so `ysp-audio` `>=0.10,<0.11`). 0.22.0 (2026-12-17: `ysp/screen.h` 0.22.0, the input
bridge's gate around SDL's quit; no change to the binding's API).
0.21.0.4 (2026-12-15: built on `ysp/timeline.h` 0.9.0, so
`ysp-timeline` `>=0.9,<0.10`). 0.21.0.3 (2026-12-15: the CPython 3.11 floor; buffers
read in place; `SeqWriter.write` takes any buffer). 0.21.0.2 (2026-12-14: enums as `IntEnum` and `IntFlag`
members only, `Space` and `Cones` from `ysp.color`, the stubs
`ysp-stubs/screen.pyi`, `gfx.pyi` and `video.pyi`). 0.21.0.1 (2026-12-13: `ysp/gfx.h` 0.23.1, M16 (`mono_pp`) on an
R32F scene, so `read_scene` gives green and blue 0 there; 0.21.0:
`ysp/screen.h` 0.21.0 and `ysp/gfx.h`
0.23.0, sub-frames for the PROPixx's QUAD4X and QUAD12X:
`Gfx.set_subframes(n, period=None, latency=None)` (the QUAD layout of the
scene, from `ygfx_subframes_quad()`; period and latency in seconds),
`Gfx.subframe(k)` (a `Frame` whose onset is t_k), `Gfx.set_lut(lut,
grey=False)`, the gfx option `output` (`'8'`, `'mono_pp'`, `'color_pp'`; `Output.BITS8`, `MONO_PP`, `COLOR_PP` since 0.21.0.2),
and `Record.subframes_ns`, each sub-frame's onset, `()` for a record of
another layout. `subframes_ns` is computed when the record is read, from
the layout in force: `Screen.records()` called after `set_subframes()`
gives `()` for the records flipped under the layout before, so read a
block's records before the layout changes. An odd scene width or height
is refused with the size (the quadrants need even ones); `mono_pp` and
`color_pp` take an RGBA32F scene and are refused where the GPU cannot
blend it. A layout other than the QUAD ones is not bound: no
other device has one yet. `tests/test_gfx_sim.py` (`test_subframes`,
`test_output_option`, `test_subframes_odd_size`) and `tests/test_window.py`
(`test_subframes_in_a_window`: each square in its quadrant and channel,
read back on the RX 6600). 0.20.0.5 was 2026-11-19: pack/layout 0.3.4, Skribidi patch
0009: End in Skribidi's editor, which the binding does not call; the
stamp lists nine patches. 0.20.0.4: pack/layout 0.3.3, Skribidi patch
0008: faults of Skribidi's editor, which the binding does not call; the
stamp lists eight patches. 0.20.0.3: pack/layout 0.3.2, Skribidi patch
0007: text with a right-to-left override before Devanagari no longer
gives a cluster of no codepoints; the stamp lists seven patches.
0.20.0.2: pack/layout 0.3.1, whose stamp lists
Skribidi patches 0005 and 0006; the text's layout does not change.
0.20.0.1: color glyphs in the text: `ysp/gfx.h`
0.22.0's paint records and pack/layout 0.3.0, COLR fonts in the emoji
family and Skribidi patch 0004; a COLR font in a font list draws emoji in
color, and an emoji no font has is counted in `missing`; the layout
libraries' stale check now hashes pack/layout.c and pack/colr.c too.
0.20.0 was `ysp/screen.h` 0.20.0, the extension
phase: `PHASE_EXTENSION`, which `mark()` takes, and a `Record`'s
`phases` of 7; `ysp/gfx.h` 0.21.0, rows and shared textures, which the
binding does not use. 0.19.0.3 was pack/layout 0.2.0 and Skribidi patch
0003, font fallback past the script, linked into the binding's text: a
digit or punctuation mark in Hebrew or Arabic text comes from the next font
of the list that has it, where it drew glyph 0. 0.19.0.2 was `ysp/gfx.h`
0.20.1, the uniform block size by `glGetInteger64v`. 0.19.0.1 was 2026-11-11: `ysp/gfx.h` 0.20.0, `YGFX_CM`, which
the binding's `units` option does not take yet. 0.19.0 was 2026-11-06: `ysp/screen.h` 0.19.0, Linux key
tiers by stamp, which the binding does not use; `ysp/gfx.h` 0.19.0, the
shape attribute `trim_set`, with which trim (0, 0) draws nothing; a gfx
opened on a simulated display takes the screen's open option `size`,
where it took 800 x 600, because `ygfx_open()` cannot see a simulated
display's size. 0.18.0 was `ysp/screen.h` 0.18.0, whose new
`desc.keep_synthetic`, `yscr_event_input_at()` and Linux `raw_mice`
counts the binding does not use; pen events now carry SDL's `pen_state`
in the event's `code` (`ysp/input.h` 0.6.0). 0.17.0.1 was the binding on
Linux X11, with the open options `backend="glx_oml"`, `x_display` and
`x11_override_redirect`; 0.17.0, 2026-11-05, was `ysp/screen.h` 0.17.0, the Linux X11 backend, with
no change to the binding's calls): one distribution for three headers,
so its version tracks `ysp/screen.h`'s, and a release for a change of
`ysp/gfx.h` or `ysp/video.h` alone, or of the binding alone, adds the
fourth number ([ysp-vis](#display-stimuli-movies-ysp-vis)). The binding
links pack/layout and the vendored layout stack, so a change of either
(a new `third_party/patches/` file or pin) changes what it draws and adds
the fourth number too; `tools/vendor_vis.py` then reports the layout
libraries as stale until they are built again (0.19.0.3 was the first such
release). The MEX files embed the same layout and add the third number
for it (1.4.1, the same release; not built or tested on the Linux
desktop, where no MEX build runs). 0.10.1.1 was
0.10.1 with phase B (the gfx and the movies), 0.10.2.1 was 0.10.2
with phase C (the text), 0.10.4 was `ysp/screen.h` 0.10.4 with the
CPython 3.10 floor, `ysp/gfx.h` 0.17.2 (text runs batched) and
`ysp/video.h` 0.6.0 (UTF-8 paths, error codes), and 0.15.0 is
`ysp/screen.h` 0.15.0, `ysp/gfx.h` 0.17.3 and `ysp/video.h` 0.7.0 with a
macOS arm64 wheel (`cp310-abi3-macosx_14_0_arm64`), `caps()`'s `margin`
and `os_input_stamps`, the open options `backend="metal"` and
`color_depth`, the main-thread refusal, and `ysp-audio` 0.8 as the
dependency. The MEX files of ysp-vis (`ysp_vis`,
`ysp_screen`, `ysp_gfx`, `ysp_video`) are 1.7.1 (1.0.0 was phase A, 1.1.0
phase B, 1.2.0 phase C, 1.2.1 UTF-8 paths, 1.3.0 macOS, 1.4.0 Linux X11,
1.4.1 the layout's font fallback, 1.5.0 the extension phase: `'mark'`
takes `'extension'`, a record's `phases` are 1 x 7 and the record row n x
16; 1.6.0 color glyphs in the text; 1.6.1 pack/layout 0.3.1, whose stamp lists six Skribidi patches; 1.6.2 pack/layout 0.3.2, Skribidi patch 0007; 1.6.3 pack/layout 0.3.3, Skribidi patch 0008; 1.6.4 pack/layout 0.3.4, Skribidi patch 0009; syntax-checked only, no MEX build on the Linux desktop; 1.7.0 sub-frames: `ysp_gfx('set_subframes', g, n, period, latency)`, `'subframe'` (the slim frame of t_k), `'set_lut'` (3 x n, or n with `'grey'`), the gfx option `output`, and a record's `subframes_ns` (`[]` without a layout, so a record makes no array more); `gcc -fsyntax-only` against R2024a's headers only: MATLAB -batch did not start here (it opened its desktop sign-in) and Octave has no `mex`, so the new `test_mex_vis_gfx.m` block has not run; 1.7.1 ysp/gfx.h 0.23.1, M16 on an R32F scene and targets of format 0 RGBA32F under M16 and C48, syntax-checked only), one number for the four, because the thin files refuse a core
of another build. 1.3.0 also fixes `ysp_gfx('free', obj)`, which read
the handle's node after freeing it: on macOS the freed node's kind was
gone, so the list or stimulus was not freed and its items kept their
users (`test_mex_vis_gfx.m` failed there; Windows's heap kept the bytes).
