# ysp/video.h design notes

This note explains why `ysp/video.h` has its current form and records what
was measured. The manual in the header tells you how to use it. The plan
that asked for the header is section 4.6 of [rig_spec.md](rig_spec.md).

The numbers come from one machine unless a section names another (sections
"AVFoundation (v0.7.0)" and "Linux (v0.8.0)"): a Windows 11 25H2 laptop, i7-1360P, on
AC power, Intel Iris Xe, the 1920 x 1200 panel at 60.0008 Hz
(`\\.\DISPLAY1`), ANGLE 2.1.23876 from Docker Desktop. Window runs were
640 x 360, composed (tier 2), with low-contrast content. Timing runs held
the shared measurement lock. No photodiode was used, so no number here is
a measurement of light. "AVFoundation (v0.7.0)" is the exception: an Apple
M2 Mac mini, and no timing in it yet.

## Decisions

Options measured and kept or reversed, each with the section that has
the prose. Rows are not deleted. The scheduler's per-frame decisions are
in [Frame decisions](#frame-decisions).

| Option | Measured | Decision |
|---|---|---|
| Never early: the due frame only once its time has passed (`YVID_LEAD_NONE`) | Under 2 us of onset noise, 30 fps on 60 Hz: 26 to 39 of 700 display frames misplaced; lead 0.5 placed every frame (core test, [The due rule and frame times](#the-due-rule-and-frame-times)) | Lead 0.5, the timeline's rule |
| A slip as a change in the offset between the due and the nominal frame, without a restart | After the first slip the offset alternates 0, 1, 0, 1, so every frame looked like a slip; with a restart at each slip, 4 slips in 9000 display frames at 487.3 ppm, as the exact model predicts ([Cadence and slips](#cadence-and-slips)) | Restart the nominal schedule at each slip |
| CRC-32 for the frame sequence and the index | XXH64 at 4.3 to 5.3 GB/s, 0.6 to 0.7 ms a 1080p I420 frame; with `memcpy` loads on MSVC 11.87 to 14.11 GB/s against 5.93 to 6.32 for byte loads (MSVC 19.44 /O2, the Windows laptop, [Frame sequence and the index](#frame-sequence-and-the-index)) | XXH64, `memcpy` loads |
| RGBA8 converted on the decode thread (one upload of 4 bytes a pixel) | `yvid_update()` 0.9 to 1.07 ms mean against 0.39 to 0.47 for planar NV12 or I420; RGBA8 with DXVA fell behind at 1080p60 (DECODE_LATE). 1080p, the Windows laptop, a 640 x 360 composed window ([Round 2: the frame thread (M2) and the decisions](#round-2-the-frame-thread-m2-and-the-decisions)) | Planar upload. `yvid_yuv_to_rgba()` stays as a tool |
| The CPU conversion in one pass a row | MSVC 19.44 /O2 6.80 ms against 7.03 ms for two passes; gcc 11 -O3 (WSL2) 11.2 against 6.7 ms ([Upload and conversion](#upload-and-conversion)) | Two passes |
| Media Foundation's hardware decoder MFT that writes system memory | The same process CPU as the software decoder and the same frame-thread cost (same section as M2) | Deleted |
| Windows AUTO decoder: software | Software 29 to 33 ms of process CPU a 1080p frame against 11 to 13 for DXVA; DXVA seeks 4 to 5 times faster, opens about 100 ms slower (same section as M2) | AUTO is DXVA, else the software decoder |
| `MF_LOW_LATENCY` | Frame 1 got frame 0's time, then 100 ns roundings accumulated ([Findings that changed the code](#findings-that-changed-the-code)) | Not set |
| GPU path: hold the decoder's own surfaces for decode-ahead | With ahead 6 (8 surfaces held), ReadSample never returned ([GPU path](#gpu-path)) | One GPU copy a frame into the movie's own textures |
| GPU path as the default | 20 to 50 % less process CPU at 1080p, but draw and flip p99 1.5 to 8 ms against 0.9 to 2 ms for UPLOAD; drops did not separate them ([Round 2: the GPU path (M7)](#round-2-the-gpu-path-m7)) | UPLOAD stays the default; `gpu_path` is the knob |
| A second device and a shared texture (`YVID_PATH_SHARED`) | Not measured: the GPU path covers the case | Not built |
| Shared soundtrack start at now + audio lead + one period | Picture and sound off by a constant of up to half a display period, another each run; with the start on the next predicted display onset, flips -0.42 to +0.08 ms (p1 to p99) of the audio clock (WASAPI shared, the Windows laptop, [Soundtrack](#soundtrack)) | The start is the first predicted display onset at or after that time |
| A decode thread on real time under ysp/rt.h's virtual clock | `video_play --sim` showed 6 of 60 frames and dropped 54, a different count each run ([Inline on the virtual clock](#inline-on-the-virtual-clock-v040)) | Inline decode on the virtual clock |
| macOS: AVAssetReader decodes (NV12 output settings) | It does not report which decoder it took or whether it converted ([AVFoundation decisions](#decisions-1)) | AVAssetReader demuxes; VideoToolbox decodes, and reports the decoder |
| macOS: link the frameworks and include Apple's headers | CoreVideo's headers bring CarbonCore's global `pi`, `Rect` and `Point`; the core test failed `-Wshadow` (same table) | Load at run time; copies of the types, checked against the SDK |
| macOS: answer the resource loader's first request whole | A 280 MB clip through a reader: 44 MB read at open in 1 MB answers, against the whole file (same table) | 1 MB a request, cancellation checked between chunks |
| macOS: a resource-loader URL per open | Not needed: a damaged copy opened after the intact one under the same URL decoded its own bytes ([AVFoundation findings](#findings-that-changed-the-code-1)) | One URL; the per-open URL was removed |
| macOS AUTO decoder: software | Software 20 to 24 ms mean, 38 to 52 ms p99 a 1080p frame, against 3.6 / 6.7 ms for hardware (the M2 Mac mini on AC, [Measurements on macOS](#measurements-decode-thread-open-seek-m1-m3-m4-on-macos)) | AUTO is the hardware decoder, else software |
| Linux: link FFmpeg | Start to exit 15.04 to 15.08 ms linked against 0.19 ms with no FFmpeg; `dlopen()` adds 24.5 MB to the RSS (i5-14500, Debian 12, [FFmpeg](#ffmpeg)) | Load at run time, at the first MP4 open |
| Linux: I420 frames as the software decoder gives them | The interleave to NV12 costs 0.26 to 0.38 ms at 1080p on the decode thread; one NV12 index then serves every backend (same section) | Always NV12 |
| Linux AUTO decoder: software | VAAPI 0.9 to 1.6 ms of process CPU a 1080p frame against 16 to 18 ms for software at 40 Mb/s; seeks 27 to 56 ms against 67 to 117 ms with 4 threads (RX 6600 and UHD 770, same section) | AUTO is VAAPI, else software. Software uses 4 frame threads by default |

## Running status

This section is the running record. Update it when an item changes, so
that a restart loses nothing.

| Item | State |
|---|---|
| Scheduler, records, controls (play, pause, seek, loop, end, manual) | Done, tested on a virtual clock |
| Movie clock from a ysp_timeline base; own anchor without one | Done, tested (agreement under cadence and noise) |
| Follow another clock (`yvid_follow`, `yvid_follow_audio`) | Done, tested with a scripted 200 ppm clock and with the soundtrack on ysp_audio's scripted device; one run on the real device ("Soundtrack") |
| Decoder interface, frame sequence (read, write, raw, QOI), pl_mpeg | Done, tested; pl_mpeg run on generated clips |
| Decode-ahead on a pump, inline mode | Done, tested (one threaded case) |
| Upload through ysp/gfx.h | Done, measured; YUV as planes since round 2 |
| Mutations | v0.1: 23 of 23 caught; round 2: 29 of 31 ("Builds and mutations") |
| Build matrix | MSVC, MinGW, gcc (ASan, UBSan, TSan): pass; v0.2.0 on 2026-10-06: emcc 6.0.10, gcc 13.3 (WSL2, ASan and UBSan), clang 18.1, MinGW gcc 16.2: pass after a test fix (see "Builds and mutations") |
| Decode thread that cannot start (wasm without -pthread) | Falls back to inline decode; describe() says so |
| Follow-up (2026-10-05) | ysp/timeline.h v0.3.0: `ytl_lead()` replaces the read of `tl->lead`; seeks and manual jumps use `ytl_skip()`, and the SEEK record counts the skipped annotations. ysp/screen.h: `yscr_frame.done` completes every flip record. See "Seeks and annotations" and "Records" |
| Round 2 (2026-10-06): Media Foundation | Done (v0.2.0): `YVID_BACKEND_MF`, the MP4 index maker (with the H.264 SPS's color), `desc.hw_decode` (AUTO is DXVA, by M2). Tested on generated clips (`tests/media/make_video_clips.sh`, the core test with `YVID_TEST_MEDIA`); 9 of 11 mutations caught. M1, M3, M4 measured. See "Media Foundation" |
| Round 2: base rates (item R) | Done, tested (rates 1/2, 1001/1000, 2/1, a change mid-play, loop, pause, strict_cadence); 9 of 9 mutations caught; rate 1 byte-identical to v0.1.0. See "Base rates" |
| Round 2: soundtrack | Done on ysp/audio.h v0.2.0 (`yau_wav` on a stream); tested on ysp_audio's scripted device; 10 of 10 mutations caught; on the real device the flips stay within -0.42 to +0.08 ms (p1 to p99) of the audio clock, after a fix the run found (the shared start put on a display onset). See "Soundtrack" |
| Round 2: planar upload | Done, measured (M1, M2): kept; the RGBA8 conversion left the play path. See "Upload and conversion" and M2 |
| Round 2: GPU path | `YVID_PATH_GPU` done; on ysp/screen.h's `desc.d3d11_video` (in the tree since its v0.3.1 checkpoint). `examples/video/check.c` (against UPLOAD on hardware: the same value at every pixel) and `video_play --gpu` landed; measured (M7). An option: UPLOAD stays the default. See "GPU path" |
| Round 2: fixes | A data race on the free queue after a PENDING decode, found with a new threaded case under ThreadSanitizer; fixed ("Builds and mutations") |
| Round 2: missed bars | DXVA's cold open at 1080p60 (259 to 308 ms, bar 300 ms; M3); the software decoder's seek (M4); 2 Media Foundation mutations not caught (why, in "Builds and mutations") |
| Round 2: not built | `YVID_PATH_SHARED`; HEVC's VUI |
| v0.2.1 (2026-10-08): recovery after a decoder outage | Fixed: after `YVID_PENDING` the decode thread slept until the next seek. Tested (a deterministic threaded case and the real-time one); 2 of 2 mutations caught. See "Recovery after a decoder outage" |
| Bindings, phase B (2026-10-27) | Done: `ysp.video` and `ysp_video` in ysp-vis 0.10.1.1 (MEX 1.1.0); frames equal to the C path on the simulated display; 60 s fullscreen runs with sound in Python and MATLAB. See "Bindings" |
| v0.6.0 (2026-10-27): UTF-8 paths, error codes | Done: every path is UTF-8 (`_wfsopen` on Windows); `mv.error_code` and `w.error_code`; a missing file is `YVID_ERR_NOT_FOUND` from the probe; x86 MSVC atomics. 7 of 7 mutants caught. ysp-vis 0.10.4, MEX 1.2.1. See "UTF-8 paths and error codes (v0.6.0)" |
| v0.7.0 (2026-11-05): AVFoundation | Done on macOS: AVAssetReader demuxes, VideoToolbox decodes (hardware or software, read back), loaded at run time from C99 and C++; the same index and checks; memory and reader sources through a resource loader; clips from VideoToolbox (`tests/media/make_video_clips_mac.sh`). Tested on an M2 (ASan, UBSan, TSan). Decode, open and seek measured (hardware 3.6 ms a 1080p frame); the frame thread not; GPU path not built. See "AVFoundation (v0.7.0)" |
| v0.8.0 (2026-11-05): Linux (numbered v0.7.0 on its branch) | Done: frame sequence, pl_mpeg and the new FFmpeg backend on GLX_OML on the real display, with the soundtrack on ALSA and PulseAudio. AUTO is VAAPI, by measurement. See "Linux (v0.8.0)" |
| Not in this task | Capture |

## Decisions that changed the design

The design (2026-10-05, probe and plan) was reviewed. These changes are
the coordinator's and the user's:

1. **Judder is allowed by default**, as in Psychtoolbox's default movie
   mode. The frame due at each onset is shown; repeats and drops follow
   the cadence. A showing beyond floor(R/r) is REPEATED with reason
   CADENCE, and a frame the refresh cannot show is DROPPED with reason
   CADENCE. There is no tier penalty. `desc.strict_cadence` restores the
   refusal.
2. **One lead for video and annotations.** The due rule is
   ysp/timeline.h's QUANTIZATION rule with the movie base's lead. With a
   timeline, its lead is used and a different `desc.lead` is refused.
3. **The movie clock is read from the timeline**, not written into it.
   With `desc.timeline` and `desc.base`, `movie_time(onset)` is
   `ytl_base_time()`. play, pause, seek and loop anchor, pause and
   rewind the base. So a later ysp/timeline.h with an exact base rate
   gives slow motion with no change here. Rate is 1 in v0.1; round 2
   needed one change, the lead in RT ns ("Base rates").
4. The design's other recommendations stand: no second display-locked
   clock, 10-bit refused, the timestamp checked on every frame and the
   hash on CPU paths, pl_mpeg fetched and pinned, QOI in the header,
   manual mode for frame-index control.

## The due rule and frame times

Frame i covers movie time [t(i), t(i+1)) with
t(i) = ceil(i x den x 1e9 / num). The ceiling makes `t(i) <= x` for an
integer x the same as the exact rational comparison. So "the largest i
with t(i) <= m + L" is exact, and an annotation stored at t(i) on the
movie base lands on the same display frame as frame i (the test checks
this under a 3:2 cadence and 20 us of onset noise). The integer
arithmetic is split so that rates with num x den x 1e9 < 2^63 never
overflow; open refuses others.

Under 2 us of onset noise, 30 fps on 60 Hz, lead 0.5 placed every frame;
the never-early rule (`YVID_LEAD_NONE`) misplaced 26 to 39 of 700 display
frames (core test).

## Cadence and slips

At open, R/r is compared with integers. Within 200 ppm of k, each frame is
due for k display frames and repeats are DUE. Otherwise the describe line
gives the cadence and the durations, for example "cadence 3:2, frames on
screen 33.3 to 50.0 ms" for 24000/1001 on 60 Hz.

A slip is the movie clock and the display grid running at different
rates. To find slips, each decision is compared with a nominal schedule:
the due frame if the clock ran in step with the vblank count at the
nominal period (T / k at a multiple, the mode's period otherwise) since
the last anchor or slip. A difference is a slip (DRIFT), and the schedule
restarts from the clock's phase at that frame.

The first version tracked the offset between the due and the nominal
frame and called a change in it a slip, without restarting. The test
showed it wrong: after the first slip the phase of the frames against the
nominal grid is a fraction of a frame, so the offset alternates 0, 1,
0, 1 and every frame looked like a slip. Restarting at each slip counts
one record per slip, which the test checks against an exact model of the
clock and the grid (487.3 ppm: 4 slips in 9000 display frames, the first
at frame 1027 or 1029 against 1026 predicted, both signs).

An onset within a few ns of a frame boundary is a tie, where rounding or
noise decides; DRIFT is then the right reason. A rational rate on an
exact grid makes ties periodic (24000/1001 on exactly 60 Hz: every 1001
display frames; 500 ppm at 30 fps on 60 Hz: at every slip). The tests
avoid such grids by 10 ppb; a real display is never that exact.

## Frame decisions

j is the frame on screen, i the due frame, e the nominal due frame.

| Case | Decision | Why |
|---|---|---|
| i = j = e | REPEATED j | DUE at a multiple; CADENCE beyond floor(R/r) |
| i = j, i != e | REPEATED j | DRIFT |
| i > j, i ready | SHOWN i | DUE; DRIFT when the slip has no drop; SEEK, LOOP, MANUAL after those |
| i > j, i not ready, a frame in (j, i) ready | SHOWN that frame | DECODE_LATE |
| i > j, nothing ready | REPEATED j | DECODE_LATE |
| frames j+1 .. shown-1 | DROPPED | DECODE_LATE for those due before they were ready; DISPLAY_LATE when the vblank count jumped; DRIFT for a slip; CADENCE when the nominal schedule drops them too |

The decoder learns the due frame before it decodes, so a random-access
decoder skips a stalled frame as soon as it is older than due (one
DECODE_LATE repeat whatever the stall), and a GOP decoder waits for its
keyframe, then seeks to the next keyframe when that is shorter (core test:
stalls of 1, 3 and 20 frames at GOP 1 and 10).

A decoder failure ends the movie only after the frames decoded before it
are shown: they are good frames.

### Recovery after a decoder outage

The question (2026-10-08): in the threaded test, a scripted decoder at
250 frames per second on a 250 Hz display was `YVID_PENDING` for 300 ms
from frame 40, and no frame was shown between the end of the stall and a
seek at display frame 200, on Windows and on CI's macOS runner.

The cause was not the drop rule. The decode thread runs as the idle
callback of a ysp_rt pump. When the callback says there is no more to do,
the pump blocks until a message arrives. `yvid_update()` sends one only
when the decode thread marked itself idle, and before v0.2.1 it did that
only when it had no free slot. After `YVID_PENDING` it returned without
the mark, so nothing woke it until the seek posted a message. The
decoder's contract says "call again later"; the core did not. The
built-in backends (Media Foundation, pl_mpeg, the frame sequence) never
return `YVID_PENDING`, so only a custom decoder met this. In inline mode
`yvid_update()` steps the decoder on every display frame, so the
virtual-clock stall tests passed.

The fix: after `YVID_PENDING`, the decode thread marks itself idle, and
the next `yvid_update()` wakes it. The decoder is asked again once a
display frame.

The catch-up rule was already there, and it is unchanged:

- The frame thread publishes the due frame before it takes a frame. The
  decode thread decodes toward the larger of its next frame and the due
  frame. When the due frame is past the next keyframe, it seeks to the due
  frame's keyframe and discards forward from there. Thus it catches up as
  fast as the decoder can seek and discard, not one frame per display
  frame.
- The frame thread takes the newest ready frame that is not later than
  the due frame, and frees the older ones. Any number of frames can drop
  on one display frame; one DROP record holds the run.
- The frames passed over are DROPPED with reason DECODE_LATE (they were
  due before they were ready), and the display frames without a new frame
  are REPEATED with DECODE_LATE. A DUE reason would say that the frames
  were dropped on schedule, which they were not, so no DUE drop was added.
  No per-display bound on the drops is needed: the drops cost the frame
  thread nothing but one record.

Psychtoolbox does the same in kind: `Screen('PlayMovie')` "will return the
number of frames that needed to be dropped in order to keep video playback
in sync with realtime and audio playback". ysp_video gives each run its
display frame and reason as well.

Measured after the fix (Windows, MSVC and MinGW gcc; WSL gcc and
ThreadSanitizer):

| Case | Before | After |
|---|---|---|
| Deterministic: outage from frame 40 until display frame 120, the frame thread waiting for the decode thread to settle after each update | no frame after display frame 40; the wait for the decode thread timed out (2 s) | the due frame (121) on display frame 121; 81 frames DROPPED with DECODE_LATE, 81 display frames REPEATED; a new frame on every display frame after |
| Real time: outage of 300 ms from frame 40, then a seek at display frame 200 | after the stall 0 frames; shown 239 of 400 | the first frame 1 or 2 display frames after the stall; after the stall 100; shown 359 to 368 of 400 |

The real-time case checks the recovery against a loose bound, 50 display
frames, for a loaded CI runner. The deterministic case checks it exactly.

## Pause, resume and seek

A pause freezes the movie time at the onset of the display frame nearest
the requested time. The frozen frame stays on screen. A resume starts one
display period after the frozen time. The first version resumed at the
frozen time, which showed that movie time on two display frames, with the
pause between them (core test, and a mutation).

A seek posts the target to the decode thread with a new epoch. Slots of an
older epoch are freed at the head of the ready queue on every update; the
first version did not, so after a seek every slot held a stale frame and
the decoder had none free (core test).

## Records

One FRAME record per display frame while playing, pushed when its flip
record arrives. `yvid_update()` completes the records of every flip in
`yscr_frame.done` (ysp/screen.h lists each record completed since the
last begin). A frame filled by hand with only `last` still works: a
pending record older than `last` is then completed as ESTIMATED.
`yvid_flip_done()` from `yscr_on_flip()` gives every flip too. The
core test holds one flip record back a frame and delivers it in `done`
ahead of the newer one: the frame keeps its own onset and is not
ESTIMATED (a mutation that reads only `last` fails it). The record's
word 9 is the display frame index, the word YSCR_EV_FLIP carries.

## Seeks and annotations

A seek anchors the movie base with `ytl_skip()`: the annotations it
passes over are marked SKIPPED and never fire, and the one at the target
fires on the frame that shows it. The SEEK record's word 9 counts the
skipped annotations, and `info.skipped` sums them. Before ysp/timeline.h
v0.3.0 a forward seek fired every annotation it passed over, late, on one
display frame. In manual mode a jump skips the same way; a step to the
next frame fires the annotations up to that frame's time, as playing
would. Core test: a seek from frame 25 to 133 skips 108
annotations (the record equals the count of SKIPPED events) and no
annotation fires more than a period from its time; in manual mode the
jump from frame 2 to 150 skips the 147 between them and fires only 150's.
A loop wrap still uses an anchor: it rewinds, so the annotations fire
again in the next cycle.

The timeline's lead comes from `ytl_lead()`.

A base rate other than 1 needed the due frame from the base time at RT
onset + L, not the base time at the onset plus L: L is RT ns. Round 2
does that with `ytl_window()` ("Base rates").

## Frame sequence and the index

The frame sequence is as in the design (section 3.3), with XXH64 in place
of CRC-32 for the header, the frames and the index. One hash function
serves the container, the .yspvi index and the run-time check. XXH64
ran at 4.3 to 5.3 GB/s here (table below), so a 1080p I420 frame cost
0.6 to 0.7 ms on the decode thread. v0.2.2 changed the loads on MSVC (next
paragraph); the table is v0.2.1's.

v0.2.2: MSVC compiled the byte-by-byte 64-bit load as eight loads, which
the pack reader found first (docs/pack.md 9.1). With `memcpy` loads under
`_MSC_VER`, `yvid_xxh64()` on 1 GiB in memory went from 5.93 and 6.32 GB/s
to 11.87 and 14.11 GB/s (medians of 9, two interleaved rounds, the
measurement lock, MSVC 19.44 `/O2`); MinGW gcc 16.1 `-O2` stayed at 13.04
to 13.64 GB/s, its code unchanged. The hashes are the same (the test's
published vectors). Mutant x-01 (`tests/mutate/video.toml`, test
`video_msvc`) checks that the vectors catch a wrong load on the MSVC
path. The writer reserves the index at
create when `max_frames` is set, so writing allocates nothing per frame.

The .yspvi index: a 128-byte header (magic `YSPVIDX1`, version 1, codec,
size, format, rate, frame count, GOP, the five color fields, the media
file's size and the XXH64 of its first and last 64 KB, the XXH64 of the
header), then one XXH64 per decoded frame, then the command that made
the file, as text. `yvid_index_make()` decodes the file with pl_mpeg,
refuses B-frames, a GOP that changes length, a first frame that is not a
keyframe, and a frame whose time is not its index, and writes the index.

Checked on generated clips: a clip with `-bf 2` is refused ("B-frames
(frame 2)"); one byte changed in the middle of an indexed clip passes
the size and end hashes and is flagged by the frame hashes ("NOT
CANONICAL: hash mismatches"); one changed index hash is flagged.

## pl_mpeg

- **No delay.** By default pl_mpeg returns each frame one call late, to
  reorder B-frames, and its `picture_type` is then the next frame's. The
  canonical form has no B-frames, so the backend sets
  `plm_video_set_no_delay()`: decode order is display order, a frame
  comes out as it is decoded, and the index maker reads the type of the
  frame it got. Found when the index maker refused every clip ("the first
  frame is not a keyframe").
- **Files over 2 GB.** pl_mpeg's file buffer uses `ftell`, 32 bits on
  Windows. The backend gives pl_mpeg its own load, seek and tell callbacks
  over the header's 64-bit byte source, which also carries the reader.
  The load discards read bytes first, as pl_mpeg's file buffer does, so
  the buffer does not grow.
- **Heap.** `PLM_MALLOC`, `PLM_REALLOC` and `PLM_FREE` go through the
  header's counter. 0 heap calls per frame after frame 120 in every window
  run, pl_mpeg included.
- **Warnings.** MSVC /W4 reports C4244, C4267 and C4305 in pl_mpeg; they
  are disabled around its include only. gcc 11 and clang are clean.
- **Time.** pl_mpeg's frame time is a count over a double rate. The
  backend maps it to 90 kHz units and the core rounds to a frame index,
  which holds for hours at any MPEG-1 rate.

## Media Foundation

Round 2 (2026-10-06). An `IMFSourceReader` in synchronous mode, made in
`yvid_open()` and used on the decode thread. It reads MP4 with one H.264
or HEVC Main video track and gives NV12, which goes into the existing hash
and then to the planar upload. Nothing is linked: `mfplat.dll`,
`mfreadwrite.dll` and, for DXVA, `d3d11.dll` and `dxgi.dll` are loaded at
run time, and the GUIDs are local copies.
`tests/compile/video_com.cpp` checks every GUID, the `MFVideoArea`
layout and the IStream table against the Windows SDK on MSVC and MinGW.

One IStream, the header's own, carries a path (64-bit offsets), memory and
a `yvid_reader` to Media Foundation, so a pack entry read by byte range
plays like a file. Media Foundation calls it from its work-queue threads;
an SRWLOCK keeps one call at a time. COM: `CoIncrementMTAUsage()` at open
keeps a multithreaded apartment alive, so the decode thread needs no COM
setup. The test opens a movie from a frame thread in a single-threaded
apartment, as SDL3 leaves it, and decodes on the pump: it works.

The test clips come from `tests/media/make_video_clips.sh` (ffmpeg,
libx264 and libx265; each frame carries its index in 16 luma bars). The
core test runs the Media Foundation cases when `YVID_TEST_MEDIA` names
the clips' directory and skips them with a message otherwise.

### Findings that changed the code

| Finding | Seen on | Change |
|---|---|---|
| With `MF_LOW_LATENCY`, Microsoft's H.264 decoder gave frame 1 frame 0's time, then accumulated its 100 ns roundings (frame 4 at 999999 instead of 1000000) | c_720p30, every frame's time against its bars | Not set. Without it every time is the container's, to 100 ns |
| `MF_READWRITE_DISABLE_CONVERTERS` together with `MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS` fails reader creation (E_INVALIDARG) | every clip | The software decoder gets DISABLE_CONVERTERS. With hardware, the transform chain is read after the type is set, and a second transform (a converter) is refused |
| The output type's rate is a 100 ns approximation: 24000/1001 comes out 10000000/417083 | c_23976 | The index maker fits the rate from the compressed sample times: the simplest k/1 or k x 1000/1001 (k up to 1000) that puts every frame within 100 ns of its grid time. At play the index's rate is used; Media Foundation's must agree to 100 ppm |
| The output type says "mixed interlace or progressive" for every H.264 stream | every clip | Mixed is accepted at the type; the index maker checks each decoded sample's `MFSampleExtension_Interlaced` |
| Media Foundation reports none of the color the stream states (matrix, range, transfer, primaries, siting) | every clip | The index maker reads the H.264 SPS's VUI from `MF_MT_MPEG_SEQUENCE_HEADER` (about 140 lines): a desc field that contradicts it is refused, a zero desc field takes it. HEVC's VUI is not read (it sits behind profile_tier_level and the short-term reference picture sets), so an HEVC index needs the color in its desc |
| ffmpeg drops `-color_trc` and `-color_primaries` after a `geq` filter, so the SPS states only matrix and range | ffprobe on the clips | The script also passes the color in x264's and x265's own parameters |
| An absent `chroma_loc_info` means type 0 (left) by H.264 Annex E, and x264 omits it then | c_crop | The parser infers left, as the standard does |
| An MP4 edit list with an empty edit (a 100 ms start offset) plays from time 0 in Media Foundation, with no sign | r_offset | The index maker reads the video track's `elst` and refuses any list but one entry at media time 0 |
| A 1080-line H.264 frame is coded 1088 lines; the chroma plane starts after all 1088 | c_1080p30, against ffmpeg's frames | The display aperture gives the visible size; the chroma offset uses the surface's rows |
| Software, hardware MFT and DXVA give the index's bytes on every frame, and ffmpeg's decoder gives them on the first three | c_720p30, c_1080p30, c_1080p60, c_crop | One index serves every decoder and machine. A decoder that differs on any frame is a finding, and the frame is flagged HASH_MISMATCH |

### Refusals

The index maker refuses each generated refusal clip with its reason
(core test): B-frames ("decodes at ... but shows at ..."), frames missing
from the grid and a 1 ms timescale at 30000/1001 ("fit no constant
rate"), a keyframe forced off the GOP, 10-bit and 4:4:4 (by the H.264
profile), a 2:1 pixel aspect, interlace (per sample), MPEG-4 Part 2,
rotation (the display matrix; 270 degrees for ffmpeg's
`-display_rotation 90`), and an edit list. HEVC Main 8-bit decodes on this
machine. A machine without an HEVC decoder gets "no decoder gives NV12 ...
no HEVC decoder may be installed".

### Seeks

`seek(key)` sets the position half a frame past the keyframe's time (the
source takes the sync sample at or before it). It then reads forward to
the frame whose time maps to `key`, so `next()` returns the keyframe as
the interface requires. The index maker decodes every keyframe and the
frame after it again after a seek and compares both hashes: the property
the movie's seeks rely on, proved per file. Seeks to every target in the
test land on the exact frame (bars and hash).

## Soundtrack

Round 2. The first design, a `yvid_port` that took ysp/audio.h's one
source slot, was withdrawn: movie sound goes on the same path as every
other sound. The soundtrack is a `yau_wav` (ysp/audio.h v0.2.0) whose
stream is a voice, placed, recorded and confirmed like any sound.
`yau_play_at()` voices keep mixing beside it; the test plays a tone
during the movie and checks both.

How the movie drives it:

- `yvid_soundtrack(mv, au, &desc)` after `yvid_open()` and before the
  first play opens the WAV (path, memory or a `yvid_reader`, which has
  `yau_reader`'s layout) into a ring of the movie's own memory, 1 s by
  default. ysp_audio refuses a rate, a channel count or a sample type
  that is not the device's; ysp_video refuses the rest (below).
- The movie's decode thread feeds it: `yau_wav_step()` runs in the
  pump's idle step before each decode step. The frame thread wakes the
  pump when `yau_wav_wants()` says the ring is under half full.
- A start: the sound starts at the sample nearest the movie time (a tie
  to the earlier). With ASAP the target is the first predicted display
  onset both can reach: at or after now plus `yau_lead_ns()` plus one
  period, once the frames and the ring are in. The movie base is anchored
  at that target, so the base, the sound and the first frame share one
  origin (the real-device run below found the onset needed).
- A seek during play: the play is stopped at once
  (`yau_stop_at(id, 0, ramp)`), the decode thread retries
  `yau_wav_seek()` to the target's sample (BUSY until ysp_audio has
  ended the play) on each wake, the ring refills, and the movie resumes at
  the next shared ASAP target with a new play. A pause stops at its
  target; a resume is a new play from the sample one display period after
  the frozen time. A loop is the WAV's `loops = YAU_FOREVER`: sample s
  reads file frame s mod A, so the stream's numbering, and the follow,
  continue across cycles.
- The lock: `yvid_follow_audio()` takes the movie time at each onset
  from `yau_stream_sample_at()`, the soundtrack's own sample on the
  fit. Before the play's origin is fixed (PENDING) the base keeps its own
  anchor.
- Records: ysp_audio's ONSET (confirmed), STREAM, GAP and END are the
  sound's records. ysp_video adds `YVID_EV_SOUND` per start (1) and stop
  (2), with ysp_audio's play id, the first sample and the target.

Refusals that ysp_video keeps:

- **Length.** A = N x den x rate / num, the movie's duration in samples.
  The WAV must hold round(A) samples, a tie up: (2 x N x den x rate + num)
  / (2 x num) in integers. At 48 kHz and 30000/1001 fps, 151 frames are
  241841.6 samples: 241842 is accepted, 241841 and 241843 are refused. The
  test checks an integer A, a fraction, and a tie (A = 187.5 accepts 188,
  refuses 187).
- **Loop.** A loop needs A to be an integer, so that no cycle slips a part
  of a sample: at 30000/1001 and 48 kHz the frame count must be a multiple
  of 5 (the message says so).
- **Base rate.** No resampling: a soundtrack is refused at a base rate
  other than 1, and a later change of rate stops it (yvid_update()
  returns YVID_ERR_REFUSED once).

Tests, on ysp_audio's scripted device on the same virtual clock as the
display (identity samples in a float WAV in memory): the start on the
target's frame and the first video frame within 1 us of it; the base
starting at the target when the display misses that vblank; every output
sample equal to sample (frame minus origin); the movie
time against the audio within 10.4 us (half a sample) at +37 and -400 ppm
of device drift; a tone mixed beside it; pause, resume and seek (the stop
frame, silence, the new start's sample); a loop over three cycles; a late
timed start that skips the samples it missed; the refusals.

On the real device, under the lock, 2026-10-06 11:47 to 11:58, AC: the
10 min A/V clip of `make_video_clips.sh --av` (1080p30, DXVA, UPLOAD)
with its 48 kHz WAV on the default device (Realtek, WASAPI shared through
miniaudio, period 480, the speaker muted at volume 0 as it was), in the
composed window, `yvid_follow_audio()` on every frame. A scratch test
tool ran 60 s: play, at 20 s a seek to 300 s, at 36 s a pause, at 38 s a
resume. The times are ysp/screen.h's flip onsets and ysp/audio.h's fit,
so this checks the lock between the two clocks, not light against sound.

| | Before the fix (2 runs) | After (4 runs: 3 of 60 s, 1 of 20 s) |
|---|---|---|
| Each start's ONSET against its target | -0.05 to +0.01 ms | -0.014 to +0.010 ms |
| The first new frame of each start: flip onset minus its time on the audio clock | -6.3 to +7.5 ms | -0.19 to +0.07 ms |
| Every shown frame: flip onset minus its time on the audio clock, p1 / p50 / p99 | -6.5 / -6.2 / -3.1 ms; -2.4 / +4.5 / +7.5 ms | -0.42 to -0.09 / -0.15 to -0.02 / +0.03 to +0.08 ms |
| Gaps, underruns | 0, 0 | 0, 0 |

The device ran 44 to 48 ppm fast against the ysp_rt clock; the fit's
spread was 42 to 61 us.

**The fix.** The first runs show a constant offset of up to half a
display period between picture and sound, a different one each run. The
shared ASAP target was now + `yau_lead_ns()` + one period, a time
between two vblanks: the sound started on it exactly, and the frame due
then showed at the nearest vblank, so every frame after kept that phase.
The target is now the first predicted display onset at or after that
time. The scripted test did not see it: it allowed half a period. It now
wants the first frame within 1 us of the target, and the old code fails
it; and the base test makes the display miss the target's vblank, so the
base must still start at the target, not where the first frame landed.

Outside those numbers: in every run, about 1.3 s after the start, the
composed window showed three flips a vblank before ysp/screen.h's
predicted onset, then one a vblank late (a residual of -16.7 ms on one
frame; the movie time at the predicted onset was right). In one run the
compositor showed 3.6 s of flips one or two vblanks late (+16.5 and
+33.2 ms, the first of each flagged LATE, 2 DISPLAY_LATE drops). The
records report both as they happened. Both belong to the composed path,
not to the lock.

### Rerun: the early flips (2026-10-09)

The same run (the A/V clip, DXVA, UPLOAD, the soundtrack, the 60 s
script) was done again on ysp/screen.h v0.4.3, with a scratch tool that
logs every flip record, the scanout's vblanks (`D3DKMTGetScanLine` polled
on its own thread, as in docs/screen.md, "Held frames a vblank early"),
the console display state and the session lock. The display was on and
the session unlocked from the start to the end of every run below. Same
laptop, AC, 640 x 360 window or fullscreen. The ysp/screen.h in the tree
then (14:53) was v0.4.3 with another worker's depth changes in progress:
by default the path sets the depth, and `desc.depth_learn` keeps
v0.4.3's learner. Both were run. "Early" is a flip whose OS time is on
the scanout vblank before its planned one; the records' EARLY flag and
the scanout agreed on every flip.

| Configuration | Runs | Early flips a run | Late flips a run |
|---|---|---|---|
| DXGI_FLIP, window in the foreground, v0.4.3 learner | 4 | 3, 3, 3, 3 | 0 |
| DXGI_FLIP, window in the foreground, path sets the depth | 9 | 6 in 6 runs; 108, 112, 116 in 3 runs | 0 to 2, at frames 0 and 1 |
| DXGI_FLIP, fullscreen, v0.4.3 learner | 3 | 0, 1, 3 (frames 3 to 5) | 0 to 1, at frame 0 |
| DXGI_FLIP, fullscreen, path sets the depth | 4 | 0 | 0 to 2 at frames 0 and 1; in 1 run 4 more at 19.5 s |
| COMPOSITION, window or fullscreen | 8 | 0 | 0, except 1 run: 1 at frame 0 and 1 at 19.3 s |
| DXGI_FLIP, window or fullscreen in the background | 7 | not known: 93% of flips had no statistic (ESTIMATED) | not known |
| COMPOSITION, window or fullscreen in the background | 4 | not known: no statistic; one frame each 4 vblanks | not known |

A run in the foreground used the tool's `--topmost`, which is
`screen_flipstats --topmost` (one zero-size mouse move takes the
foreground). Without it, 11 of 18 runs stayed in the background,
mostly the second and third of a set; those are the background rows.

The early flips have one cause, the depth rule of ysp/screen.h, not its
grid (no flip in these runs is held, so the v0.4.3 grid fix does not
apply) and not ysp/video.h (it calls `yscr_flip()` with no target and
reads only `f.onset`). At 1.7 to 1.9 s the system takes the window from
the composed path to an overlay plane. From then on a present shows on
the first vblank after it (depth 1), but `GetFrameStatisticsMedia` still
reports the composed path for 5 more flips. The flips planned at depth 2
show a vblank early:

- v0.4.3's learner sees no path change, so it needs 3 flips in a row at
  depth 1 to lower the depth: 3 early flips. This is the finding of
  2026-10-06 (then at about 1.3 s).
- With the path setting the depth, the depth falls only when the report
  says overlay: 6 early flips. When open() learned depth 3 on the
  composed path (3 runs in 9), every composed flip was early (about 105),
  and the flips at the change 2 vblanks early; nothing lowers the depth
  until the path changes.

In fullscreen the learner showed the same thing at open: the window
is composed for its first frames, and 1 or 3 flips showed early at
frames 3 to 5. Without the scanout thread the counts were the same (6,
6, 116 in a window). The one late flip after the early ones and the
3.6 s of late flips of 2026-10-06 did not come again in 39 runs (28 in
the foreground): late flips came alone or 2 in a row. A window in the
background gave no statistic for 93% of its flips, so a late run there
would not be seen; the run of 2026-10-06 may have been one of those.
Nothing in ysp/video.h changed.

## Base rates

Round 2, with ysp/timeline.h v0.4.0 (`ytl_rate`, `ytl_get_rate`,
`ytl_rt_time`, `ytl_window`). The due frame is the largest i with
t(i) at or before `ytl_window()`, the base time at RT onset + L, so the
lead stays RT ns and a video frame lands where an annotation at its time
lands, at any rate. The other places that assumed rate 1:

| Place | At rate num/den |
|---|---|
| The loop wrap's RT time | `ytl_rt_time()` of t(N) |
| A resume | the frozen time plus one display period times num/den |
| The record's `due` | `ytl_rt_time()` of the frame's time |
| The nominal schedule (slips) | the advance per vblank and the lead in base ns; it starts again at a change of rate, so a change is not a slip |
| The cadence | R against r x num/den, again at each change; a `YVID_EV_RATE` record (num, den, the multiple, display frames per frame, whether strict_cadence refuses it) |
| strict_cadence | a rate whose cadence judders holds the frame on screen and makes yvid_update() return YVID_ERR_REFUSED until the rate gives a multiple again or the movie closes. A seek alone does not clear it: it lands and holds again |
| A soundtrack | refused (above) |

Tests: the annotation agreement at 1/2, 1001/1000 and 2/1 under 20 us of
onset noise, and with a change from 1 to 1/2 mid-play (no annotation
twice, no slip at the change); the cadence and the record's due at 1/2;
pause and resume at 1/2; a loop of 23.976 at 1/2 over 20 cycles (the
wraps on the rate's grid, the movie time across each wrap exact to 2 ns);
23.976 at 1/2 on 60 Hz (5.005 display frames per frame: CADENCE, no
DRIFT); strict_cadence; the soundtrack refusal. Nine mutations, each
caught. At rate 1 the records are byte-identical to v0.1.0's: a harness
built against both headers compared 17,455 lines over four scenarios
(seeks, pause, a seek that stays paused, a loop, timeline annotations
under noise).

## Upload and conversion

Round 2: the planes go up as they are. A YUV movie's slot holds its NV12
or I420 planes, tight (1.5 bytes a pixel instead of 4); the decode thread
copies a decoder's borrowed planes into it (Media Foundation's have a
padded pitch, and its buffer is the decoder's again at the next call);
the frame thread uploads them with `ygfx_texture_update_planes()` into a
`YGFX_NV12` or `YGFX_I420` texture whose encoding is the canonical
form's matrix, range and siting (and `desc.chroma` as `chroma_nearest`).
ysp/gfx.h's video program converts. light CODES passes the codes through
as device values (`YGFX_TRC_DEVICE`, `YGFX_PRIM_DEVICE`); light EOTF
(and AUTO under a calibration) gives the stated transfer and primaries,
so the movie is shown in linear light through the calibration. gfx.md
has the shader's accuracy: at 1:1 its chroma weights at the stated siting
equal the ones below exactly, and the pixel tests are within 3.1e-7.

The CPU conversion below stays as `yvid_yuv_to_rgba()`, a public tool
function (tests, export). Its numbers are the v0.1 record. M1 and M2
("Measurements") decided for the planes; the A/B build that kept the old
path is deleted.

v0.1: the decode thread converts I420 and NV12 to RGBA8 with the canonical
matrix and range; the frame thread uploads RGBA8 with one
`ygfx_texture_update()`. Chroma is brought to 4:4:4 by weights in sixteenths
for the stated siting (left: co-sited across, between rows down;
center: between both), or replicated (`YVID_CHROMA_NEAREST`). The
conversion is within 1 code of the same weights and matrix in double,
over every matrix, range, siting and both formats (core test).

The conversion runs in two plain loops per row, a chroma pass and a
matrix pass, so that a compiler can vectorize them. An A/B in one process
at 1080p: MSVC 19.44 /O2 6.80 ms (one pass) against 7.03 ms (two passes),
the same bytes; gcc 11 -O3 in WSL2 11.2 ms against 6.7 ms. Kept the two
passes.

## GPU path

Round 2. `YVID_PATH_GPU`: DXVA decodes on the screen's own D3D11 device;
the decode thread copies each kept frame on the GPU into one of the
movie's own NV12 textures; ysp/gfx.h imported each texture once at open,
and the frame thread rebinds the stimulus to the due one. No readback, no
upload, no slot memory. It was planned as ZERO_COPY: the decoder's own
surfaces imported and drawn. Findings that changed it:

| Finding | Seen on | Change |
|---|---|---|
| `MF_SA_D3D11_BINDFLAGS` on the reader's attributes is ignored: the surfaces came with bind flags 0x600 (DECODER, VIDEO_ENCODER), so they cannot be sampled | c_720p30, the import refused ("no SHADER_RESOURCE") | `MF_SOURCE_READER_D3D11_BIND_FLAGS` at reader creation. It works, but see the next row |
| Holding decoder surfaces for decode-ahead stalls the decoder: with ahead 6 (8 slots held) ReadSample never returned | every clip | No decoder surface is held. One `CopySubresourceRegion` a frame into the movie's own textures, and the sample is released at once. The decoder keeps its pool |
| The copy and the draw are on one immediate context (the screen's, with multithread protection on) | design | The context orders them; no fence and no keyed mutex. The slot on screen is not a copy target until another slot replaces it |
| The frame never reaches the CPU | design | The timestamps are checked; the frame hashes are not, and describe() says so |

Checked on hardware with `examples/video/check.c`: each movie drawn through UPLOAD and through
the GPU path, frame by frame in manual mode, each read back with
`ygfx_read_scene()`. At 1280 x 720, 1920 x 1080 (coded 1088) at 30 and
60 fps, 40 frames each with jumps across GOPs: every frame shows its own
index in the bars, and the two paths give the same value at every pixel
(worst difference 0), with a scratch copy of ysp/screen.h first and with
the tree's `desc.d3d11_video` after it landed.

`YVID_PATH_SHARED` (a second device and a shared texture) is not built:
the GPU path covers the case it was planned for. ysp/gfx.h's import test
proved the keyed-mutex variants if a renderer ever needs it.

M7 ("Measurements") weighs it against UPLOAD: 20 to 50 % less process
CPU at 1080p and close frame-thread means, but a longer draw and flip
tail; dropped frames did not separate the two. UPLOAD stays the default;
`gpu_path` is the knob.

## Measurements

Under the lock, 2026-10-05, MSVC 19.44 Release.

Decode thread, per frame (`examples/video/bench.c`, 200 repetitions or
600 frames):

| Work | 1280 x 720 mean / p99 | 1920 x 1080 mean / p99 |
|---|---|---|
| pl_mpeg decode (generated clip, q 3, GOP 30) | 2.22 / 4.88 ms | 5.54 / 12.98 ms |
| XXH64 of the I420 planes | 0.27 / 0.31 ms | 0.59 to 0.72 / 0.88 to 1.61 ms |
| I420 to RGBA8, sited chroma | 3.08 to 3.12 / 3.96 to 7.08 ms | 6.66 to 7.78 / 7.71 to 20.0 ms |
| I420 to RGBA8, nearest chroma | 2.33 / 2.93 ms | 5.41 / 9.97 ms |
| QOI decode, smooth frame (26.7:1) | 1.01 / 1.26 ms (3.7 GB/s) | 2.37 / 4.18 ms (3.5 GB/s) |
| QOI decode, noise (1.0:1) | 5.00 / 5.74 ms (0.74 GB/s) | 11.47 / 16.45 ms (0.72 GB/s) |

So a 1080p MPEG-1 frame costs about 14 ms of one core on the decode
thread (decode, hash, conversion): 2.4 times real time at 30 fps, and
not enough for 1080p at 60 fps. The conversion costs more than the
decode; the planar shader removes it.

Frame thread, `yvid_update()` including the upload, in a 640 x 360
window, display frames after the 120th (`examples/video/play.c`, 20 s
each). Bar: the 16.7 ms frame. gfx.md measured a full 1920 x 1200
RGBA8 upload at 1.1 to 2.6 ms mean and 4.4 to 5.8 ms p99.

| Movie | Frames with an upload: mean / p50 / p99 / max | Repeats: mean / p99 |
|---|---|---|
| 1280 x 720 MPEG-1, 30 fps | 0.52 / 0.46 / 1.00 / 2.08 ms | 0.008 / 0.017 ms |
| 1280 x 720 RGBA8 frame sequence, raw | 0.52 / 0.46 / 0.89 / 2.48 ms | 0.010 / 0.025 ms |
| 1920 x 1080 MPEG-1, 30 fps | 0.95 / 0.82 / 1.62 / 2.64 ms | 0.007 / 0.015 ms |
| 1920 x 1080 RGBA8 frame sequence, raw | 0.98 / 0.85 / 1.78 / 2.85 ms | 0.009 / 0.024 ms |

Every run: 0 heap calls after frame 120, no DECODE_LATE, every repeat
DUE (30 fps on 60.0008 Hz is a multiple at +13 ppm). One run had one
DISPLAY_LATE drop, and a 23.976 run one at a 117 ms stall of the
compositor (5 vblanks), both with the flip's LATE flag.

24000/1001 MPEG-1 on the window, three runs of 9 s: CADENCE repeats on
the 3-showing frames (105 to 109 a run), one DRIFT at the first frames of
a run (the screen's predicted onset moved by a period while the vblank
count moved by one) and one later in another.

What the composed window does to the counts. In the first runs,
ysp/screen.h sometimes planned two consecutive frames for the same vblank
in a composed window (onsets 136 ns apart, after flips flagged EARLY) and
sometimes skipped one, so a count of display frames per video frame read
1 and 4 where the cadence is 2 and 3. ysp/screen.h fixed the double
planning; three new 9 s runs at 24000/1001 (2026-10-05, 21:43, under the
lock) had no vblank planned twice (0 of 1600 display frames; 2 in 2 runs
before). One run showed only 2 and 3 vblanks per frame. The other two had
one frame on 4 vblanks and the next on 1, each at a vblank gap of 2 whose
flip carried LATE_TARGET (the frame loop was late), at the start and
about 1.7 s in; ysp/video.h called those DISPLAY_LATE or DRIFT. Every
record in those runs came through `yscr_frame.done` (n_done 1, and 2 or
3 after a gap). ysp/video.h's decisions follow the vblank count and the
onset either way.

Not measured: slips on the real panel (13 ppm: one each 20.9 min at
30 fps), fullscreen, the audio clock against a real device, a decode
thread under load, any GPU but the Iris Xe.

### Round 2: Media Foundation (M1, M3, M4)

Under the lock, 2026-10-06 10:17 to 10:36, AC, MSVC 19.44 Release,
`examples/video/bench.c --mp4` on the clips of
`tests/media/make_video_clips.sh --long` (testsrc2 with temporal noise,
libx264 CRF 20; 1080p30 at 64 Mb/s, 1080p60 at 36 Mb/s: harder than
most camera footage at these sizes). Three rounds, rows interleaved; the
table gives the median over the rounds. The first round ran about twice
as slow as the other two in every row; the medians are the later rounds'.
The bench decodes as fast as it can, so Media Foundation's worker threads
are busy throughout and compete for cores with the hash and the
conversion; a movie decodes at its own rate and pays less of that.

Decode thread per frame, mean / p99 ms. "Planar path" is what v0.2
does: ReadSample and the lock (for DXVA the readback), the hash, and the
copy of the planes into a slot. "RGBA8 path" is v0.1's, with the NV12 to
RGBA8 conversion instead of the copy.

| Clip | Decoder | ReadSample + lock | Hash | Conversion | Copy | RGBA8 path | Planar path | CPU of the process per frame (Media Foundation's threads) |
|---|---|---|---|---|---|---|---|---|
| 1280 x 720, 30 fps | software | 0.29 / 1.05 | 0.41 / 0.94 | 5.32 / 11.49 | 0.13 / 0.30 | 6.02 / 12.54 | 0.83 / 1.85 | 15.4 ms (9.6) |
| | hardware MFT | 0.28 / 0.99 | 0.41 / 0.81 | 5.12 / 9.92 | 0.12 / 0.28 | 5.80 / 11.30 | 0.81 / 1.75 | 14.8 ms (9.6) |
| | DXVA | 2.61 / 4.95 | 0.30 / 0.71 | 4.24 / 9.67 | 0.11 / 0.23 | 7.15 / 14.02 | 3.02 / 5.46 | 5.8 ms (0.7) |
| 1920 x 1080, 30 fps | software | 0.44 / 1.34 | 0.94 / 1.66 | 12.27 / 22.29 | 0.34 / 0.74 | 13.65 / 24.72 | 1.72 / 3.13 | 33.3 ms (20.8) |
| | hardware MFT | 0.42 / 1.29 | 0.89 / 1.58 | 11.74 / 21.40 | 0.32 / 0.70 | 13.05 / 23.04 | 1.63 / 3.01 | 31.5 ms (20.1) |
| | DXVA | 4.52 / 7.75 | 0.77 / 1.85 | 10.24 / 21.33 | 0.31 / 0.68 | 15.50 / 28.22 | 5.57 / 9.01 | 12.7 ms (1.0) |
| 1920 x 1080, 60 fps | software | 0.50 / 1.50 | 0.99 / 1.82 | 12.09 / 22.48 | 0.40 / 0.78 | 13.57 / 24.32 | 1.89 / 3.30 | 28.8 ms (15.4) |
| | hardware MFT | 0.45 / 1.42 | 0.96 / 1.90 | 11.32 / 21.53 | 0.35 / 0.78 | 12.72 / 23.75 | 1.75 / 3.25 | 26.1 ms (13.6) |
| | DXVA | 4.36 / 6.97 | 0.74 / 1.87 | 8.79 / 19.71 | 0.29 / 0.65 | 13.66 / 26.65 | 5.34 / 8.53 | 11.2 ms (0.8) |

Against the bar (decode thread mean at most half a frame period, p99 at
most one; 1080p60: 8.3 / 16.7 ms): the planar path meets it with every
decoder at every size. The RGBA8 path misses it at 1080p60 with every
decoder: its conversion alone takes 9 to 12 ms (6.7 to 7.8 ms in v0.1's
quiet bench; here Media Foundation's threads share the cores). That is
the planar path's case, measured.

"ReadSample" for the software decoder and the hardware MFT is short
because Media Foundation decodes ahead on its own threads: their cost is in
the CPU column, 13 to 21 ms of CPU per 1080p frame, more than one core at
1080p60. The "hardware MFT" (Intel's, reported by
`MFT_ENUM_HARDWARE_URL_Attribute`) costs as much CPU as the software
decoder here. DXVA costs a readback of 2.6 to 4.5 ms on the decode thread
and about 1 ms of Media Foundation's threads. M2 below decides AUTO.

Open to the first frame in hand (M3), cold / warm median: software 115
to 177 / 52 to 91 ms; hardware MFT 133 to 235 / 59 to 112 ms; DXVA 240 to
308 / 116 to 177 ms. The 300 ms bar is missed by DXVA at 1080p60 in two
rounds of three (293, 259, 308 ms cold).

A seek to a random frame, request to the target in hand (M4), mean / p99:
software 72 / 100 ms (720p, GOP 30), 154 / 228 ms (1080p30, GOP 30), 155 /
241 ms (1080p60, GOP 60); the hardware MFT about the same; DXVA 15 / 32,
32 / 70 and 42 / 127 ms. DXVA meets the bar (GOP x the mean decode + 50
ms) everywhere. The software decoder's frames after a seek cannot be
pipelined, so a seek costs about 5 ms per frame decoded (155 ms for up to
29 frames at GOP 30), against a ReadSample mean of 0.5 ms in steady play.

### Round 2: the frame thread (M2) and the decisions

Under the lock, 2026-10-06 10:41, AC, MSVC 19.44 Release,
`examples/video/play.c --hw ...` in the 640 x 360 composed window, 30 s a
run, two rounds, rows interleaved. "RGBA8" is v0.1's path (the decode
thread converts, the frame thread uploads 4 bytes a pixel), built for this
A/B only. `yvid_update()` on display frames with an upload, after the
120th, ms; the range is over the two rounds.

| Clip | Path, decoder | Mean | p99 | Max | Drops a run (why) |
|---|---|---|---|---|---|
| 1920 x 1080, 30 fps | planar, software | 0.40 to 0.47 | 0.72 to 1.01 | 1.63 | 0 to 1 (DRIFT) |
| | planar, hardware MFT | 0.39 to 0.45 | 0.74 to 0.81 | 1.24 | 0 |
| | planar, DXVA | 0.40 to 0.42 | 0.70 to 0.77 | 0.99 | 0 |
| | RGBA8, software | 0.90 to 1.07 | 1.72 to 1.98 | 2.62 | 0 |
| | RGBA8, DXVA | 0.92 to 0.97 | 1.49 to 1.60 | 2.15 | 0 |
| 1920 x 1080, 60 fps | planar, software | 0.40 to 0.42 | 0.68 to 0.78 | 1.20 | 1 (DISPLAY_LATE) |
| | planar, hardware MFT | 0.40 to 0.46 | 0.83 to 0.93 | 1.45 | 1 to 2 (DISPLAY_LATE, DRIFT) |
| | planar, DXVA | 0.46 | 0.69 to 0.83 | 1.04 | 1 (DISPLAY_LATE) |
| | RGBA8, software | 0.97 to 1.01 | 1.83 to 1.97 | 3.24 | 1 (DISPLAY_LATE) |
| | RGBA8, DXVA | 1.01 to 1.03 | 1.67 to 1.80 | 2.83 | 4 to 6, and 3 to 5 repeats (DECODE_LATE) |

Every run: 0 heap calls after frame 120. A repeat costs 0.005 to 0.011 ms
mean. The one DISPLAY_LATE drop per 60 fps run comes with every path and
decoder; its flip carried LATE.

Decisions, by M1 to M4 and M2:

- **Planar upload kept; the CPU conversion left the play path.** The
  planar path halves the frame thread's cost (0.4 against 1.0 ms mean),
  and on the decode thread it is the only one that meets the 1080p60 bar
  (M1). RGBA8 with DXVA at 1080p60 fell behind (DECODE_LATE). The A/B
  switch (`YVID__CPU_CONVERT`) is deleted; `yvid_yuv_to_rgba()` stays
  as a tool.
- **AUTO is DXVA, with the software decoder when no DXVA device opens.**
  The frame thread costs the same with every decoder (above). DXVA uses
  11 to 13 ms of process CPU per 1080p frame against 29 to 33 ms for the
  software decoder, and seeks 4 to 5 times faster (M4); it opens about
  100 ms slower (M3) and spends its readback on the decode thread, which
  has room for it.
- **The hardware MFT is deleted** (`YVID_HW_MFT`): the same CPU as the
  software decoder and the same frame-thread cost; no benefit measured.

### Round 2: the GPU path (M7)

Under the lock, AC, MSVC 19.44 Release, the 640 x 360 composed window,
DXVA in both rows, 30 s a run, rows interleaved: `video_play --hw dxva`
with and without `--gpu`. It times `yvid_update()`, the draw and the
flip on the frame thread, and the process CPU after frame 120. Three
sets:

- A and B (11:30 and 11:39): a scratch copy of ysp/screen.h with the
  video device option. In B another worker's GPU test ran during round 1
  and a compile during round 3; those rows are left out.
- C (13:56 to 14:08): the tree's ysp/screen.h (`desc.d3d11_video`) and
  the landed `video_play --gpu`, four rounds. Before each row the script
  waited until no compiler or test ran; one row still overlapped a
  compile. Other activity on the machine (the draw and flip's max reached
  74 ms on both paths) made C noisier than A and B.

| Clip | Path | `yvid_update()` mean / p99, ms | Draw + flip mean / p99, ms | Process CPU, % of a core | Drops a run |
|---|---|---|---|---|---|
| 1920 x 1080, 30 fps | UPLOAD (planes) | 0.41 to 0.73 / 0.71 to 2.41 (frames with an upload) | 0.60 to 1.63 / 0.91 to 15.4 | 13.9 to 20.6 | 0 to 3 |
| | GPU | 0.009 to 0.021 / 0.025 to 0.079 | 0.72 to 1.48 / 1.48 to 8.28 | 8.9 to 14.0 | 0 to 4 |
| 1920 x 1080, 60 fps | UPLOAD (planes) | 0.44 to 0.65 / 0.70 to 1.53 | 0.60 to 1.03 / 0.91 to 7.32 | 25.5 to 30.0 | A, B: 1 to 11 (median 1); C: 0, 27, 25, 0 |
| | GPU | 0.015 to 0.020 / 0.038 to 0.088 | 1.14 to 1.58 / 2.97 to 6.03 | 14.1 to 20.2 | A, B: 8 to 136 (median 19); C: 5, 20, 5, 6 |

Most drops were DISPLAY_LATE. `video_check` with the tree's
ysp/screen.h: bars right and worst difference 0 at 720p30, 1080p30 and
1080p60, as with the scratch copy.

What it shows:

- The GPU path takes the upload off the frame thread, but the draw and
  the flip take longer: the decoder's work and the copy share the
  screen's immediate context, and its lock, with the frame thread. The
  means of the two paths' frame-thread totals are close; the GPU path's
  tail is longer (draw + flip p99 1.5 to 8 ms against 0.9 to 2 ms in the
  quieter runs). Both are far inside the 16.7 ms frame.
- It saves 20 to 50 % of the process's CPU at 1080p (the readback and the
  plane copy), and the 23.7 MB of slots.
- Dropped frames do not separate the paths. In A and B the GPU path
  dropped more at 60 fps (median 19 a run against 1); in C it dropped
  fewer (5, 20, 5, 6 against 0, 27, 25, 0). In a composed window on a
  shared machine the compositor and the other load decide the drop
  count. GPU timestamps, fullscreen (tier 1) and another GPU were not
  measured.

Decision: `YVID_PATH_GPU` stays as an option, and UPLOAD stays the
default (`gpu_path` 0). UPLOAD needs no video device and has the shorter
frame-thread tail; the GPU path is the knob when CPU is short.

## Tests

`tests/adapt/video_test.c`, no GPU, no display, no pl_mpeg: a scripted
decoder, scripted display frames on a virtual clock, and ysp/gfx.h on the
simulated display with a recording backend, so each upload is checked
byte for byte. It covers the pure functions against their definitions,
XXH64 against python-xxhash's vectors, QOI round trips and truncations
(and the encoder's bytes against the reference `qoi.h` when it is on the
include path: equal), the conversion against double, 30 on 60 under noise
and the never-early control, five cadences against an exact model, slips
at 487.3 ppm both ways against a model, display drops, decode stalls with
the catch-up seek, seeks across GOPs (target exact, keyframe and discards
in the record), stay-paused seek, loop with the base rewound, end,
manual mode with the base held, pause and resume, the timeline agreement
at 23.976 on 60 (20 us noise), 30 on 60 and 60 on 30, a timeline lead
that differs, the follow clock at 200 ppm, the FRAME record field by field,
each refusal at open with its message, decoder faults, the frame sequence
in all ten formats from a file and from memory with padded strides,
damage, the reader, replay (byte-equal records over 3000 frames with a
stall, a display drop, a seek and a pause), 0 heap calls per frame, and
one case with the decode thread running for real.

Round 2 adds: the planes of every YUV frame sequence frame uploaded as
stored; the soundtrack on ysp/audio.h's scripted device ("Soundtrack");
the base rates ("Base rates"); and, with `YVID_TEST_MEDIA` set to the
clips of `tests/media/make_video_clips.sh` on Windows, Media Foundation:
the index of each canonical clip, each refusal clip refused with its
reason, the SPS's color (and a contradicting desc refused), the first
three frames' hashes equal to ffmpeg's decoder's, every frame's bars at
720p, 1080p (coded 1088) and 1280 x 718, 23.976, the three decoders bit-exact
with the index (and an index made by DXVA serving the software decoder),
seeks to eight targets across GOPs, memory and reader sources, a damaged
byte (hash mismatch), a stale index, 0 heap calls per frame, and the
decode thread for real from an STA frame thread. The threaded case now
also stalls the decoder (PENDING) for 300 ms at frame 40 on the real
decode thread ("Builds and mutations": it found a data race). The GPU
path needs a screen, so the core test checks only its refusals;
`examples/video/check.c` compares it with UPLOAD on hardware.

v0.2.1 makes the threaded case's stall an outage (every frame from 40 on
is PENDING until the time, so a seek cannot pass it), checks that a frame
is shown within 50 display frames of its end, and adds a deterministic
threaded case ("Recovery after a decoder outage"). Both failed on v0.2.0.

## Builds and mutations

Warnings as errors everywhere.

| Toolchain | What ran |
|---|---|
| MSVC 19.44, CMake, Release | compile check C and C++17 (with and without pl_mpeg), core test with the qoi.h comparison, examples; full ctest without pl_mpeg 39 of 40, the one failure `test_gfx`, which did not compile at that moment (gfx_test.c line 2061, another agent's edit in progress) |
| MSVC 19.44, cl alone | compile check as C and as C++17, each with and without pl_mpeg, /W4 /WX |
| MinGW-w64 gcc 16.1 (winlibs) | compile check C99, C11 and C++17 with pl_mpeg, C11 without; core test with the qoi.h comparison |
| gcc 11.4, WSL2 | compile check C99 -O3, C11 and C++17 under ASan and UBSan; core test under ASan and UBSan, and under ThreadSanitizer (no report; the compile check with its decode thread too). In the follow-up, ysp/gfx.h (mid-edit, v0.3) had unused-function warnings for a while; the mutation runs used -Wno-error=unused-function |
| emcc 6.0.10, node | compile check with threads, without (decodes inline), and with YRT_NO_THREADS; core test with threads and with YRT_NO_THREADS; pl_mpeg compiled as C11 and C++17 |

Not built here: clang on Linux and macOS, MinGW against SDL3 (CI does).

The core test caught each of 23 deliberate mutations of the header: the
at-or-after rule; counting vblanks instead of reading the clock;
DISPLAY_LATE and DECODE_LATE swapped; no catch-up to the due frame; a
resume that re-shows the frozen time; the follow clock ignored; record
completion one frame off; a missing DROP record; the hash check skipped;
the timestamp check skipped; the CADENCE repeat a showing late; frame
times floored; stale slots not purged; the due published after the inline
decode; QOI's LUMA range off by one (caught only by the qoi.h comparison:
the round trip still works); left siting weighted as center; an XXH64
constant; no resync after a slip; the loop wrap without the base rewind;
the canonical check skipping the siting (the loop wrap mutation is caught
by the run's 600 s timeout: the test hangs); `yscr_frame.done` ignored
in favor of `last`; a seek that anchors instead of skipping; a manual step
that skips instead of firing (caught after the test gained an annotation
between frames 5 and 6). A first try at "a seek lands on
the keyframe" was not caught because the catch-up to the due frame masks
it; it is not a fault the code can show. The test also found that the
first conversion scratch in the test was too small for the two-pass
conversion: `yvid_yuv_rows_bytes()` now sizes it, and the test checks.

Round 2 builds (2026-10-06, on the v0.2.0 header):

| Toolchain | What ran |
|---|---|
| MSVC 19.44, CMake, Release | compile checks C and C++17 with pl_mpeg, the COM check (`tests/compile/video_com.cpp`: every GUID, `MFVideoArea` and the IStream table against the Windows SDK), the core test with the clips (`YVID_TEST_MEDIA`), the examples |
| MinGW-w64 gcc 16.1 | compile check C99 and C++17 with pl_mpeg, the COM check |
| gcc 11.4, WSL2 | compile check C99 -O3 and C++17; core test under ASan and UBSan, and under ThreadSanitizer (run with `setarch -R`: this WSL kernel's address layout makes TSan stop at "unexpected memory mapping" otherwise) |
| emcc 6.0.10, node (2026-10-06) | the CI wasm job's commands: compile check with and without the decode thread, the core test, pl_mpeg compiled. The test first failed to compile: clang's `-Wunused-but-set-global` on five upload globals that only the Media Foundation cases read. Fixed in the test; the CI job had passed anyway, because `set -e` ignored the failed `emcc` on the left of `&&` (fixed in ci.yml) |
| gcc 13.3 (WSL2 and an Ubuntu 24.04 container), clang 18.1 (2026-10-06) | core test at -O2 and under ASan and UBSan; every target and ctest with the CI jobs' flags |
| MinGW-w64 gcc 16.2, MSYS2 (2026-10-06) | the MinGW CI job and the Screen job's MinGW step, with the COM check. The core test first failed: `-Wmaybe-uninitialized` on `yrt_event`s that a failed `yvid_result()` leaves unwritten. Fixed in the test |

Round 2 mutations, each on a copy of the header, run against the core
test (with the clips for Media Foundation). The Media Foundation and
soundtrack lists are in [tests/mutate/video.toml](../tests/mutate/video.toml);
the base-rate list was not kept:

| Area | Caught | Not caught, and why |
|---|---|---|
| Media Foundation | 9 of 11: pts to index rounded down; the chroma plane after the visible rows (caught by ffmpeg's frames); the display aperture ignored; the B-frame checks; the rate fit at 1 ms; the edit list check; the per-sample interlace check; the SPS's color ignored; the SPS's fields in the wrong order (caught after a clip with three different fields was added) | A seek that stops at an earlier keyframe: Media Foundation always positions on the keyframe itself on these clips, so the forward read never runs. The decoded times against the grid: the compressed times' rate fit catches every clip that would fail it; the check stays for a decoder that restamps frames (as `MF_LOW_LATENCY` did) |
| Soundtrack | 10 of 10, re-run on the final header: the length rounded down; the loop check removed; the follow from the device's stream (caught after the test checked for the CLOCK record); ASAP without the audio lead; a resume at the frozen sample; a movie time's sample rounded down and the base anchored at the landing onset (both caught after a test without the follow was added); a seek that does not stop the sound; no refusal at a base rate other than 1; the shared ASAP target not put on a display onset (the test now wants the first frame within 1 us of the sound's target; it allowed half a period). With the target on an onset, the anchor at the landing onset equals the anchor at the target unless the first frame lands late, so the base test now makes the display miss the target's vblank, and catches it again | |
| Base rates | 9 of 9 ("Base rates") | |
| Decode-ahead | 1 of 1 under ThreadSanitizer: the slot of a PENDING decode pushed back onto the free queue from the decode thread | |
| v0.2.1: PENDING on the decode thread (`v021-00`, `v021-01` in video.toml) | 2 of 2: PENDING does not mark the thread idle; PENDING while discarding toward the due frame not retried (an outage meets it when the due frame is in the same GOP) | |

**A data race, found by the new threaded case.** The free queue is
single-producer: the frame thread frees slots, the decode thread takes
them. After a decoder returned PENDING, the decode thread pushed the slot
it had taken back onto the queue: a second producer. The core test's one
threaded case never had a PENDING decode, so it did not show. With a
300 ms stall at frame 40 on the real decode thread, ThreadSanitizer
reports "data race ... in yvid__free_push". The decode thread now keeps
that slot for its next decode; ThreadSanitizer is quiet, and putting the
old push back makes it report again.

v0.2.1 builds: MSVC 19.44 C11 (`/W4 /WX`) and C++ (the compile checks),
MinGW gcc C11 (warnings as errors); WSL gcc 11.4 at -O2 and under
ThreadSanitizer (no report). The core test passes on all of them.

## Open, finish and close; messages (v0.3.0)

v0.3.0 applies the repository conventions (README.md, Conventions) to this
header. Four decisions:

- **The writer opens, finishes and closes.** `yvid_seq_create()` is
  `yvid_seq_open()`: it takes a desc and opens a file. The old
  `yvid_seq_close()` returned an `int`, because writing the index and the
  header can fail on a full disk; a close must return `void` and be safe
  twice. So the writing moved to `yvid_seq_finish()`, which returns 0 or
  a negative code, and `yvid_seq_close()` only releases. A writer not
  finished is finished by close, so a program that forgets finish does
  not lose its frames; its outcome is in `yvid_seq_error()`. The file is
  complete only after a finish that returned 0.
- **`yvid_probe()` returns an `int`.** It is a call without a handle
  that can fail for several reasons (`YVID_ERR_IO`, `YVID_ERR_FORMAT`,
  `YVID_ERR_REFUSED`), and `bool` is for open and predicates. The message
  stays in the caller's buffer.
- **Every failing call on a movie or a writer writes its message.** The
  controls, `yvid_update()`, `yvid_follow()`, `yvid_soundtrack()`,
  `yvid_follow_audio()`, `yvid_seq_write()` and `yvid_seq_finish()` run
  inside a wrapper, as in ysp/screen.h v0.6.0: a specific message stays,
  a call that wrote none gets "ysp_video: <call>: <code's text>", and a
  success puts the last failure's message back. The decode thread keeps
  its own message (`dt_error`), which `yvid_update()` copies on the frame
  thread, so no call races on `yvid_error()`.
- **Times.** Every time was already `int64_t` ns. The parameters that
  did not say so are renamed (`t_ns`, `movie_ns`, `resume_at_ns`,
  `m_ns`, `period_ns`); the rename is in the declarations only.
  `YVID_NS_PER_S` is gone: `YRT_S(1)` is the same value. The read-only
  fields (`yvid_info.duration`, the record's times) keep their names.
  `yvid_out.pts` is in the stream's own units (`timescale`), not ns.

Checked on 2026-10-10 (Windows 11, MSVC 19.44 /W4 /WX, and MinGW-w64 gcc
-std=c99 and -std=c++17 -pedantic for USAGE, then with memset; the merge
made the USAGE descs `= { 0 }`, C only, as README.md, Conventions says):
`tests/adapt/video_test.c`
checks the writer's message after a full write, that a success keeps
it, finish twice, close on a zeroed writer, after a failed open and
twice, a close that finishes, and `yvid_probe()`'s codes.
`tests/compile/video.c` names the writer's calls and the probe by type.
Mutants v030-00 (a failure that writes nothing) and v030-01 (a close
that does not finish) are caught.

## Inline on the virtual clock (v0.4.0)

On ysp/rt.h's virtual clock (rt.h v0.9.0) the frame loop never waits:
each flip jumps the clock a period. The decode thread runs on real time,
so it fell behind. `video_play --sim` showed 6 frames of 60 and dropped
54; its I420 clip showed 9 of 20 in one run and 10 in the next. On the virtual clock a movie now decodes inline, as with
`desc.inline_decode`, and every run shows the same frames. The real
clock does not change. `test_virtual_inline` in `tests/adapt/video_test.c`
opens a movie on the virtual clock with `desc.inline_decode` false and
checks inline decoding and the describe line; mutant vi-01 is caught.

## Enum values in the parameter table (v0.5.0)

Every ysp parameter table has one row shape: `name`, `type`, `min`, `max`, `def`, `unit`, `doc`, `values` ([conventions.md](conventions.md), "Parameter tables"; gap G6 of [experiment_format.md](experiment_format.md)). `yvid_params()` returns `yscr_param`, which gained `values` in
ysp/screen.h v0.9.0. `light` (`auto=0,codes=1,eotf=2`), `gpu_path`
(`auto=0,upload=1,shared=2,gpu=3`; SHARED is not built), `hw_decode`
(`auto=0,off=1,dxva=2`) and `chroma` (`sited=0,nearest=1`) list their C
enums; their doc text listed upper-case names before. The other rows
have NULL.

The test (`test_params()` in `tests/adapt/video_test.c`) opens a movie on
the scripted decoder with `ahead` 0 and compares the defaults with the
movie's `info.ahead` (6) and `info.lead` (0.5), and `preroll` with what
an ASAP start waits for (ahead). The other defaults are 0 or AUTO.
2 of 2 new mutants killed (`tests/mutate/video.toml`, pv-).

## The soundtrack on audio.h's public API (v0.5.1)

`ysp-vis` compiles ysp/video.h's implementation beside ysp/audio.h's
declarations only, and calls audio.h through the table of `ysp.audio` or
`ysp_audio` ([bindings.md](bindings.md#sharing-one-implementation-across-modules)).
In v0.5.0 the soundtrack's close (`yvid__snd_close`) slept with
`YAU__SLEEP_UNTIL(YAU__NOW() + 1 ms)`. These are private macros of
audio.h's implementation block, so that build did not compile, and
`tests/compile/share_shims.c` defined the macros itself.

v0.5.1 uses this header's own clock, `YVID__NOW()`, and a sleep of its
own, `YVID__SLEEP_UNTIL()`: `yrt_sleep_until()`, and on a browser's main
thread `emscripten_sleep()`, as audio.h's own waits there. A blocking
sleep on that thread would stop the device callbacks that end the stream.
Both are test seams: `tests/adapt/video_test.c` puts them on its virtual
clock, as it did with audio.h's. No other private name of another header
is in ysp/video.h, ysp/gfx.h or ysp/screen.h (a search for `y<x>__` and
`Y<X>__` names of other prefixes, and for fields that end in `_`).

Tests:

- `tests/compile/share_shims.c` defines no audio.h macro now. CMake
  builds it as `compile_share_shims_c` and `_cxx` with SDL3, and CI's
  Screen job runs it. The wasm job compiles it with emcc, which compiles
  the sleep that yields (not run: node has no audio device).
- The core test passes as before, with the seam on its virtual clock.

No mutant: the mutation runner counts a build that fails as a bad mutant,
not as a kill, and the core test's result does not depend on the sleep.
Two mutants were run by hand and survived: the close without a sleep,
and the close sleeping on the real clock (a test with a device that
still plays at the close is not written).

## UTF-8 paths and error codes (v0.6.0)

The video binding found three limits (Bindings, "Header limits found"):

- **Paths in the ANSI code page.** `fopen()` (`fopen_s()` under MSVC)
  reads a path in the ANSI code page on Windows. A folder named with "é"
  opened when the binding encoded the path as `mbcs`; a folder named with
  U+03A9 (outside Windows-1252) did not open at all.
- **`yvid_open()` returned false with no code.** A binding told a missing
  file from a bad option or a decoder failure only by the message, and
  checked for a missing file itself before the call.
- **`yvid_probe()` answered a missing file with `YVID_ERR_REFUSED`.**
  The message said the probe reads three kinds of file.

The decisions:

| Decision | Choice | Why |
|---|---|---|
| Path encoding | UTF-8 on every platform. On Windows, `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS)` and `_wfsopen`; a read denies no one and a write denies other writers. At most 1023 UTF-16 units; a path that is not UTF-8 is `YVID_ERR_ARG` | The convention of ysp/dataset.h, ysp/rigfile.h and ysp/pack.h. Python gives UTF-8 bytes on Windows (PEP 529), MATLAB's UTF-16 converts to UTF-8 without loss, and Octave's char is UTF-8 already |
| Which paths | The media file, the index beside it (`path + ".yspvi"`), the writer's file, `yvid_index_make()`'s files, pl_mpeg's file under `YVID_PL_MPEG_EXTERNAL` (`plm_create_with_file()` on a file this header opened; `plm_create_with_filename()` calls `fopen()`), and the soundtrack's WAV | Every path the header opens. Media Foundation never gets a path: the header gives it an IStream over its own byte source, so no URL is involved |
| The soundtrack's WAV | The header opens it and gives ysp/audio.h a reader (`yau_reader`), unbuffered, as audio.h opens its own files | audio.h's own path open uses `fopen_s()` and has the same limit; this header must not depend on it. audio.h's limit is reported, not fixed here |
| The code in the handle | `int32_t error_code` in `yvid_movie` and `yvid_seq`: the `YVID_ERR_*` of the last failure, beside the message. Set by every failing call (through the wrapper that writes the message) and by `yvid_open()` and `yvid_seq_open()`; an open that succeeds clears it | The conventions keep errors in the handle; ysp/dataset.h 0.2.0 and ysp/pack.h added `error_code` the same way |
| A missing file | `YVID_ERR_NOT_FOUND` (errno `ENOENT` or `ENOTDIR`) from the probe, the open, the writer and the soundtrack; other open failures are `YVID_ERR_IO` | The soundtrack gave `YVID_ERR_IO` and the probe `YVID_ERR_REFUSED` before |
| A file of none of the three kinds | `YVID_ERR_FORMAT` from the probe and the open | The probe said `YVID_ERR_REFUSED`, the open no code; one code for one cause |

The open's codes: `ARG` for a bad desc field, `CLOSED` for a timeline
that is not open, `NOT_IMPLEMENTED` for what is not built (the SHARED GPU
path, Media Foundation without it, MPEG-1 without pl_mpeg), `FULL` for
memory, `REFUSED` for a GPU path or light that cannot be had and a strict
cadence that does not fit, `FORMAT` for a file not in the canonical form
or an index that does not belong to it, `DECODER` for the decoder's own
failure, and the backend's code otherwise.

Breaking: a caller that passed a path in the ANSI code page with a byte
above 127 that is not also UTF-8 gets `YVID_ERR_ARG`. The pack tool
already passes UTF-8 (`pack/pack_tool.c` converts with `CP_UTF8`).

Also fixed: `yvid_seq_open()` leaked its two buffers when the first write
of the file failed.

**x86 MSVC.** CI's 32-bit Windows builds failed: x86 MSVC has no
`_InterlockedExchange64` or `_InterlockedIncrement64`, which `yvid__st64`
and `yvid__inc64` used. On `_M_IX86` a `_InterlockedCompareExchange64`
loop (cmpxchg8b) does both; x64 is unchanged. No other x86 gap: the COM
table is `STDMETHODCALLTYPE` throughout, and `tests/compile/video_com.cpp`
passes on x86 (GUIDs, `MFVideoArea` and the IStream table against the
SDK). Not checked: ARM64 MSVC, where `yvid__ld32` and `yvid__st32` are a
volatile access and a compiler barrier only (ysp/audio.h uses `__ldar32`
and `__stlr32` there); no ARM64 toolchain is on the development machine.

Tests (`tests/adapt/video_test.c`, `test_paths`, and each refusal of
`test_open_refusals` with its code): a folder named
`ysp_video_test_` + U+03A9, U+0416, U+6620 and U+1F3AC (non-Latin, CJK and a
character outside the BMP, a surrogate pair in UTF-16) holds a frame
sequence written, probed and played, a media file with its index beside
it, and the soundtrack's WAV; a missing file is `NOT_FOUND` from the
probe, the open, the writer (a missing folder) and the soundtrack; a path
that is not UTF-8 and one of 1099 characters are `ARG` on Windows; a file
of none of the three kinds is `FORMAT`; the next open clears the code; a
later failing call (`show` out of range, `play_at` on a closed movie, a
write after finish) sets it. `tests/compile/video.c` reads
`mv.error_code` and `w.error_code` by type.

Mutants (`tests/mutate/video.toml`, v060-01 to v060-07), 7 of 7 caught on
MinGW-w64 gcc 16.1: paths through `fopen()`; the soundtrack's path to
audio.h's own open; `yvid_open()` without the code; a failing call without
the code; the probe's missing file as `REFUSED`; every failed open as
`IO`; the writer's open without the code. v060-01 and v060-02 are caught on
Windows only: on POSIX `fopen()` takes the UTF-8 bytes as they are.

Builds (2026-10-27): the core test and the compile checks passed on MSVC
19.44 x64 (C and C++17, `/W4 /WX`), MSVC 19.44 x86 (`vcvars32`: the
compile checks as C and C++17, with and without pl_mpeg, the COM check;
the core test as C and C++17 with a local copy of ysp/audio.h whose
`yau__st64` had the same compare-exchange loop, since audio.h's own fix
is another branch's), MinGW-w64 gcc 16.1 (C11, C++17; the compile checks
C99, C11, C++17), WSL2 gcc 11.4 (C11 -O2; -O1 with ASan and UBSan; the
compile checks C99 and C11 -O3 with ASan and UBSan, C++17), and emcc
6.0.12 with node (the CI wasm job's video commands). Media Foundation's
clips (`YVID_TEST_MEDIA`) were not run.

## AVFoundation (v0.7.0)

2026-11-04 and 05. One machine: an Apple M2 Mac mini, macOS 27.0.1, Apple
clang 21, Command Line Tools only. Other agents built and measured on the
same machine while the backend was built and tested, so the timing is only
in "Measurements: decode thread, open, seek", run later on a quiet machine.

On macOS an MP4 file opens through `YVID_BACKEND_AVF`. It uses the same
canonical form, the same index and the same checks as Media Foundation, and
one index serves both platforms.

### Decisions

| Decision | Choice | Why |
|---|---|---|
| Who decodes | AVAssetReader demuxes only (an `AVAssetReaderTrackOutput` with no output settings gives the compressed samples in decode order). VideoToolbox decodes each sample in a `VTDecompressionSession`, synchronously, on the decode thread | An asset reader with NV12 output settings decodes too, but it does not report which decoder it took or whether it converted. The session takes `RequireHardwareAcceleratedVideoDecoder` or `EnableHardwareAcceleratedVideoDecoder` = false, and reports `UsingHardwareAcceleratedVideoDecoder`. So `desc.hw_decode` means on macOS what it means on Windows, and `info.hw` and the describe line say which decoder ran, as they say DXVA on Windows |
| `hw_decode` | AUTO: the hardware decoder, else the software decoder. `YVID_HW_VIDEOTOOLBOX` (new, 3): the hardware decoder, required. OFF: the software decoder. DXVA on macOS and VIDEOTOOLBOX on Windows: `YVID_ERR_REFUSED` | AUTO and OFF mean the same on both platforms, so an experiment definition that uses them runs on both. A definition that names one platform's decoder fails by name on the other |
| Objective-C | The Objective-C runtime from C: `objc_msgSend` cast to each method's exact prototype, 31 selectors on 4 classes, looked up once | CLAUDE.md requires C99 and C++ for every header. The other choice, an implementation unit compiled as Objective-C, needs `-x objective-c` (Objective-C++ for a C++ program), an OBJC language in CMake, and a change in every binding build. No header in the collection has that precedent: ysp/screen.h reaches Cocoa through SDL3, ysp/rt.h calls Mach's C functions, and ysp/serial.h declined IOKit. The runtime calls are C. One ABI trap: `preferredTransform` returns a 48-byte struct, which x86_64 returns through `objc_msgSend_stret` (compiled for x86_64, not run) |
| Linking | Nothing is linked. AVFoundation, CoreMedia, CoreVideo, VideoToolbox, CoreFoundation, libobjc and libdispatch are loaded with `dlopen()`, as Media Foundation's DLLs are on Windows. No Apple header is included; the few types and constants are copies | Measured: CoreVideo's `CVImageBuffer.h` includes ApplicationServices on macOS, and that brings CarbonCore's global `pi` (and `Rect`, `Point` and others) into the caller's translation unit. The core test then failed `-Wshadow` on its own local `pi`. `tests/compile/video_avf.cpp` checks every copied layout and constant against the SDK at compile time, and every looked-up symbol against the SDK's own at run time. CMake links the frameworks to that check only. CoreMedia packs `CMTime`, `CMTimeRange` and the callback record to 4 bytes; the check found it, and the copies use the same pragma. libdispatch too: with `dispatch.h`, an implementation unit compiled as Objective-C with ARC failed (queues are ARC objects there); with the queue as a plain pointer it builds as C, C++, Objective-C and Objective-C with ARC |
| Byte sources | A path: a file URL made from the path's UTF-8 bytes. Memory and a `yvid_reader`: a URL of this header's scheme and an `AVAssetResourceLoader` delegate, a class made at run time, that answers on its own serial queue | AVFoundation reads URLs only. The first request asks for all data to the end of the resource. Answered at once, a 280 MB clip would be read whole at open. The delegate answers 1 MB at a time and checks for cancellation between chunks. Measured on the 280 MB `m_1080p30.mp4` through a reader: 44 MB read at open, 52 MB after 60 frames, 83 MB after a seek to frame 1500 and 60 more frames |
| Seek | A new reader whose time range starts half a frame after the keyframe's time; the reader starts at the sync sample at or before that time; then forward to the keyframe | An asset reader cannot seek. Half a frame protects against rounding, as on Windows. A reader that starts after the keyframe is an error, not a landing on another frame (mutant avf-10) |
| Pixel format | 420v, or 420f when the stream states full range | VideoToolbox converts to the format asked for. Asked for the stream's own range, it converts nothing. A conversion would also go into an index made the same way, so the test checks the bars' luma codes (16 and 235 measured on every clip; a conversion gives 0 and 255) |
| Color | CoreMedia's format description (from the `colr` box), and for H.264 also the SPS. Both stated and different is refused | CoreMedia states HEVC's color, which the header's SPS parser cannot read (H.264 only). So an HEVC index on macOS needs no color in its desc. On Windows it still does |
| Time | The samples' presentation times in the track's timescale (`out.pts`, `stream.timescale`), media time only | No host time is read. The coming change of `yrt_now_ns()` to `mach_absolute_time()` (rt.h v0.10.0) does not touch this backend |
| Soundtrack | As on Windows: the MP4's audio track is ignored, and the soundtrack is a WAV played as a ysp/audio.h stream (`yau_wav`) | `c_audio.mp4` (AAC beside the video) plays. An `AVAssetReaderAudioMixOutput` could feed LPCM to a `yau_stream`, but the soundtrack's length and loop checks are in WAV samples, the pack's canonical sound is the WAV, and no measurement asks for a second path. Not built |

### Findings that changed the code

| Finding | Seen on | Change |
|---|---|---|
| AVAssetReader sends buffers that hold no sample, at the start and at the end | every clip | Skipped (mutant avf-13) |
| VideoToolbox decodes HEVC Main 10 into the 8-bit NV12 asked for, with no error | `r_10bit.mp4` | Refused by the `hvcC` record's profile, chroma format and bit depths, and by `BitsPerComponent` |
| A damaged byte in the media data: VideoToolbox refuses the frame (a decode status, no image). Media Foundation conceals it, and the hash flags it | the test's damaged copy | The movie ends with `YVID_ERR_DECODER` after the 164 good frames before it, and the message keeps VideoToolbox's status (-12909). The test accepts either outcome on AVF |
| The software HEVC decoder pads 1280-pixel rows to 1536 bytes | `c_hevc.mp4`, OFF | The planes are lent with the buffer's bytes per row (mutant avf-14) |
| Hardware and software decoders give the same bytes, and the index's, on every frame | `c_720p30`, `c_23976`, `c_hevc`, `c_crop`, `c_1080p60` | One index for both decoders. A decoder that differs is a hash mismatch |
| ThreadSanitizer: during `yvid_open()` the frame thread read a `yvid_reader` (the index's check of the file's size and ends) while the resource loader read it on its queue | the reader case on `c_1080p60` | The check runs before the backend opens, for every backend. Not a mutant: only ThreadSanitizer sees it, and the mutation runner builds without it |
| A shared resource-loader URL for every movie does not mix them: a damaged copy opened after the intact one under the same URL decoded its own bytes | the test | One URL; a per-open URL was tried and removed |
| VideoToolbox's encoder keys frames by duration as well as count: `c_23976` came out with GOP 23, and `r_vfr` and `r_ts1000` failed the GOP check before the rate check | the clip tool | The tool forces each keyframe by sample count |

### Test clips without ffmpeg

`tests/media/make_video_clips_mac.sh OUTDIR [--long | --av]` builds
`make_video_clips_mac.m` (VideoToolbox encodes, AVAssetWriter writes the
samples as they are) and makes the clips of `make_video_clips.sh` under the
same names, with the 16 bars. Not made, because VideoToolbox does not encode
them: `r_444`, `r_interlace`, `r_mpeg4` and the `.nv12` references of
ffmpeg's decoder. `r_jpeg.mov` (Motion JPEG) stands in for a codec that is
not H.264 or HEVC, and `r_10bit` is HEVC Main 10. The test skips a clip that
is not there, by name.

### Tests

`tests/adapt/video_test.c` runs the Media Foundation cases on AVFoundation
too (the index of each clip, each refusal, the color, every frame's bars,
each decoder, seeks across GOPs, memory and reader sources, a damaged byte,
a stale index, the heap, the real decode thread) and adds `test_avf()`:

- On the decoder: every frame's time exactly `i x den x timescale / num`,
  its keyframe flag, its hash against the index and the frame count, on
  `c_720p30`, `c_23976` and `c_hevc` with the hardware decoder and on
  `c_hevc` and `c_crop` with the software one.
- Seeks to keyframes and between them (frames before the target decoded
  without output), the target's time and bytes.
- A missing file: `YVID_ERR_NOT_FOUND` from open, probe and the index maker.
- A folder named with U+03A9, U+0416, U+6620 and U+1F3AC: the clip copied
  there, indexed there and played.
- Truncated files (half, and all but the last 64 KB): the index maker
  refuses each ("AVAssetReader failed ... Invalid sample cursor" at frames
  136 and 271), and the whole file's index refuses the short file at open.
- DXVA refused on macOS; the describe line names the resource loader.
- A reader source on `c_1080p60` (11.0 MB): every frame shown and hashed,
  then a seek to frame 480. On this size AVFoundation asks for bytes after
  offset 0 (3 requests at open, 15.7 MB read by a seek and 60 frames more),
  and the test fails if it never did. On `c_720p30` (2.6 MB) it asked for
  offset 0 only, so a loader that ignored the offset passed there.
- The bars' luma stays in video range (added for both backends).

Results on the M2 (2026-11-05): the core test with `YVID_TEST_MEDIA` passes
as C11 (`-Wall -Wextra -Wpedantic -Wshadow -Wfloat-conversion -Werror`), as
C++17, under ASan and UBSan, and under ThreadSanitizer (no report). Compile
checks: `tests/compile/video.c` as C99 (with and without pl_mpeg), C11 and
`YVID_NO_AVF`, `video.cpp` as C++17, `video_avf.cpp`, `video.c` as
Objective-C and as Objective-C with ARC (compiled); `video.c` compiled for
x86_64, not run. CMake with SDL3, miniaudio and pl_mpeg (Ninja, Release):
every video target, the order and share-shim checks, and ctest's 12 video,
order and shim tests pass. `video_play --sim --index` made an HEVC index with no color
in its desc and played it, 0 heap calls after frame 120.

A fuzz target: none. AVFoundation and CoreMedia parse the file; the header
parses only the `avcC` record (the existing SPS parser, which the Media
Foundation path already feeds from the file) and reads the `hvcC` record's
first 19 bytes after a length check.

Mutants (`tests/mutate/video.toml`, avf-01 to avf-15, test `video_avf`,
Apple clang as `gcc`, the clips in `build-avf/clips`): 15 of 15 killed on
the final header. avf-15 drops the backend's reason from a decode
failure's message ("decode of frame 164 failed (-6): VideoToolbox decode
failed (-12909)" is what the damaged byte now gives; the test checks the
reason). avf-11 (the loader answers from offset 0) survived the
first run: on `c_720p30` AVFoundation asked for offset 0 only. The reader
case on `c_1080p60` was added and kills it. avf-03 (full range asked of a
video-range stream) is killed only by the bars' luma check: the hashes of
an index that the mutated code made agree with its own decode. The Media
Foundation anchors that the AVFoundation code repeated were made unique
(`--check`: 0 not matching).

### ysp/gfx.h on macOS today

ysp/screen.h opens SIM and CUSTOM only on macOS (its Metal path is a stub),
and tests/adapt/gfx_headless.h loads `libEGL.so.1`, so ANGLE's offscreen
context is not wired on macOS. A movie there uploads its NV12 planes to the
simulated display's renderer, which the test records byte for byte. The GPU
path (an IOSurface from VideoToolbox into ANGLE's Metal backend) is not
built.

### Not done

- Timing of the frame thread (below).
- The frame thread in a window: ysp/screen.h's macOS swap path is a stub.
- x86_64 run (compiled only), iOS.
- A clip whose `colr` box and SPS disagree, and an HEVC file without a
  `colr` box (whether CoreMedia then reads the VUI is not known).
- Windows: not rebuilt here. The Media Foundation code moved out of its
  block (the SPS parser, the edit list check, the color pick and the rate
  fit) and did not change; MSVC and MinGW should build it before a merge.
- Bindings: `ysp-vis` 0.15.0 and the MEX 1.3.0 run on macOS arm64 too,
  and their `hw_decode` lists have `videotoolbox`; an MP4 through the
  bindings on macOS was not run (no ffmpeg on the test Mac to make the
  clips).

### Measurements: decode thread, open, seek (M1, M3, M4 on macOS)

2026-11-05 01:45 to 01:59 EST, an Apple M2 Mac mini (Mac14,3; 4
performance and 4 efficiency cores, 16 GB), macOS 27.0.1 (26A434), on AC
power, the console session locked and the display maybe asleep, no other
agent running or building (the coordinator's word). Apple clang 21 `-O2`,
`examples/video/bench.c --mp4 ... --hw vt|sw --seeks 50`, three rounds, the
rows interleaved; the table gives the median over the rounds. The clips are
`make_video_clips_mac.sh --long`: VideoToolbox H.264 High with temporal
noise, GOP 30 (60 at 60 fps), 60 s; 1280 x 720 at 30 fps 16.7 Mb/s, 1920 x
1080 at 30 fps 37.4 Mb/s, at 60 fps 74.8 Mb/s (the Windows clips were
x264, 64 and 36 Mb/s at 1080p, so the rows do not compare one to one).
The raw output is not kept in the tree; the commands are below.

Decode thread per frame, mean / p99 ms. "next sample" is the reader's
sample, VideoToolbox's synchronous decode and the lock; "Planar path" is
what v0.7.0 does (next sample, hash, copy into a slot); "RGBA8 path" is
v0.1's, with the conversion instead of the copy.

| Clip | Decoder | next sample | Hash | Conversion | Copy | RGBA8 path | Planar path | Process CPU per frame (other threads) | Open cold / warm | Seek mean / p99 / max |
|---|---|---|---|---|---|---|---|---|---|---|
| 1280 x 720, 30 fps | hardware | 1.83 / 3.11 | 0.15 / 0.18 | 2.00 / 2.44 | 0.039 / 0.044 | 3.98 / 5.38 | 2.02 / 3.31 | 2.30 ms (0.08) | 68 / 8.9 ms | 37 / 69 / 69 ms |
|  | software | 7.57 / 14.83 | 0.10 / 0.11 | 1.21 / 1.26 | 0.021 / 0.026 | 8.88 / 16.14 | 7.69 / 14.95 | 1.43 ms (0.07) | 90 / 15.6 ms | 126 / 230 / 230 ms |
| 1920 x 1080, 30 fps | hardware | 3.27 / 6.35 | 0.26 / 0.29 | 3.42 / 3.76 | 0.051 / 0.057 | 6.94 / 10.15 | 3.58 / 6.67 | 3.82 ms (0.07) | 71 / 12.4 ms | 67 / 123 / 123 ms |
|  | software | 23.16 / 51.21 | 0.28 / 0.34 | 3.67 / 4.51 | 0.065 / 0.096 | 27.11 / 55.63 | 23.51 / 51.59 | 4.16 ms (0.10) | 111 / 37.5 ms | 418 / 749 / 749 ms |
| 1920 x 1080, 60 fps | hardware | 3.27 / 6.34 | 0.27 / 0.29 | 3.53 / 3.80 | 0.053 / 0.062 | 7.08 / 10.11 | 3.60 / 6.66 | 3.95 ms (0.07) | 93 / 13.7 ms | 129 / 236 / 236 ms |
|  | software | 19.34 / 38.01 | 0.23 / 0.26 | 3.02 / 3.33 | 0.048 / 0.056 | 22.60 / 41.21 | 19.62 / 38.30 | 3.41 ms (0.08) | 121 / 46.4 ms | 588 / 1078 / 1078 ms |

The round-to-round spread: the hardware rows within 3% (planar path), the
software rows up to 50% (planar path at 1080p60: 17.3, 26.7 and 19.6 ms;
seek 558 to 830 ms). The cause was not looked for.

Against the bars of M1 to M4 (decode thread mean at most half a frame
period and p99 at most one; open 300 ms; a seek at most GOP x the mean
decode + 50 ms):

- **Hardware meets every bar.** At 1080p60 the planar path is 3.60 ms mean
  and 6.66 ms p99 against 8.3 and 16.7 ms (Media Foundation with DXVA on
  the Iris Xe laptop: 5.34 and 8.53 ms on its own clip). Open is 68 to 93
  ms cold and 9 to 14 ms warm. A seek costs 37, 67 and 129 ms: about 1 to 2
  ms per frame decoded from the keyframe, plus the new reader.
- **Software misses the decode bars at 1080p** (23.5 ms mean at 30 fps
  against 16.7; 19.6 ms at 60 fps against 8.3) and meets them at 720p30.
  Its seeks are slow (418 and 588 ms at 1080p) but within GOP x decode +
  50 ms. So AUTO is the hardware decoder, as built; OFF is for a check.
- **The process CPU column does not hold the decoder.** VideoToolbox
  decodes in its own XPC service process, so a software frame of 7.6 ms
  wall time shows 1.43 ms of this process's CPU, and the "other threads"
  are 0.07 to 0.10 ms. The decoder's own CPU was not measured.
- **The CPU reads the hardware decoder's planes more slowly**: the
  conversion takes 2.00 against 1.21 ms at 720p, and the hash 0.15 against
  0.10 ms, though the bytes are the same. The buffers' memory was not
  examined. The copy into a slot, which the play path does, is 0.04 to
  0.07 ms in every row.
- Not measured: the frame thread (`yvid_update()` and the upload) in a
  window, ysp/screen.h's METAL backend being on another branch; the
  resource loader's cost against a file URL; a 4K clip.

The commands, from the repository root (the clips and their indexes
first, not timed):

```sh
sh tests/media/make_video_clips_mac.sh build-avf/clips --long
clang -std=c11 -O2 -Iinclude -DYSCR_NO_SDL -DYVID_NO_PL_MPEG -o build-avf/video_play examples/video/play.c -lm -pthread
clang -std=c11 -O2 -Iinclude -DYSCR_NO_SDL -DYVID_NO_PL_MPEG -o build-avf/video_bench examples/video/bench.c -lm -pthread
for c in m_720p30 m_1080p30 m_1080p60; do ./build-avf/video_play --sim --file build-avf/clips/$c.mp4 --index --seconds 1; done
for r in 1 2 3; do for c in m_720p30 m_1080p30 m_1080p60; do for hw in vt sw; do
  ./build-avf/video_bench --mp4 build-avf/clips/$c.mp4 --hw $hw --seeks 50; done; done; done > build-avf/m_avf.txt
```
## Linux (v0.8.0)

Measured as v0.7.0 on its branch, before the merge over v0.7.0 (AVFoundation),
which renumbered `YVID_HW_VAAPI` from 3 to 4. This section records the first movie runs on a real Linux display, and the
FFmpeg backend that those runs led to. The rest of this document describes the
Windows laptop. Windows did not run here.

The machine, 2026-11-05: Debian 12, kernel 6.11.5 liquorix (PDS), i5-14500 (20
logical CPUs), AMD RX 6600 on 1 output at 1920 x 1080, 60.000 Hz, Mesa 22.3.6,
Xorg with Xfwm4 and its compositor off, `ysp/screen.h` v0.11.0 on GLX_OML, SDL
3.4.18, gcc 12.2 at `-O3` (the `linux` and `linux-ffmpeg` presets), FFmpeg 5.1.6
from Debian. The Intel UHD of the same CPU has no display and served as a second
VAAPI device. One job measured at a time, and each run started with the load
average under 1.5. One overlap of two runs happened; both rows were run again.

These numbers are software records against the kernel's vblank times and against
`ysp/audio.h`'s fit of the device clock. No photodiode and no line-in were
attached. So no number here is a measurement of light or sound, and no timing
tier comes from them.

### Baseline: frame sequence and MPEG-1

The first step ran the header as it was (v0.6.0), with no change, through
`video_bench`, `video_play`, `trial_movie --auto` and the new `video_soundtrack`.
Nothing in `ysp/video.h` broke, and it needed no change for these paths. Only a
decoder was missing.

`yvid_update()` on display frames with an upload, ms, after the 120th display
frame; 20 s or 600 frames each. The window is 640 x 360 (tier 2, a copy); the
fullscreen runs flip (tier 1).

| Movie | Mode | Mean | p50 | p99 | Max | Process CPU, % of a core |
|---|---|---|---|---|---|---|
| 1280 x 720 RGBA8 frame sequence, raw | window | 0.392 | 0.421 | 0.487 | 0.501 | 3.8 |
| 1920 x 1080 RGBA8 frame sequence, raw | window | 0.665 | 0.662 | 0.765 | 0.952 | 8.1 |
| 1280 x 720 RGBA8 frame sequence, QOI | window | 0.355 | 0.328 | 0.470 | 1.258 | 3.8 |
| 1280 x 720 I420 frame sequence | window | 0.104 | 0.102 | 0.149 | 0.174 | 1.6 |
| 1280 x 720 MPEG-1, 30 fps | window | 0.170 | 0.168 | 0.199 | 0.220 | 7.5 |
| 1280 x 720 MPEG-1, 24000/1001 fps | window | 0.106 | 0.105 | 0.145 | 0.165 | 5.4 |
| 1920 x 1080 MPEG-1, 30 fps | window | 0.313 | 0.300 | 0.486 | 0.500 | 17.7 |
| 1920 x 1080 MPEG-1, 60 fps | window | 0.293 | 0.295 | 0.334 | 0.423 | 31.5 |
| 1920 x 1080 MPEG-1, 30 fps | fullscreen | 0.290 | 0.290 | 0.323 | 0.398 | 13.6 |
| 1920 x 1080 MPEG-1, 60 fps | fullscreen | 0.286 | 0.284 | 0.321 | 0.358 | 26.9 |

Every run: no dropped frame, no late flip, 0 heap calls after frame 120 (the
header's count). A repeat costs 0.002 to 0.004 ms. The draw and flip together cost
0.05 to 0.07 ms mean, 0.13 ms p99 at most.

`video_bench` on the decode thread, mean / p99, ms: pl_mpeg 1.88 / 2.88 at 720p
and 3.69 / 4.11 at 1080p; XXH64 of the planes 0.18 / 0.20 at 1080p; QOI at 1080p
2.14 / 2.14 (smooth) and 5.41 / 5.93 (noise).

`trial_movie --auto` in a window and fullscreen, with ALSA: every trial as
scripted, 0 video frames dropped, 0 late flips. `video_soundtrack` with MPEG-1
at 1080p30 is in "The soundtrack on Linux".

Two faults outside the header showed in this step:

- `tests/media/make_video_clips.sh` stopped at `-display_rotation`, which ffmpeg
  5.1 does not have. The script now falls back to the `rotate` tag on the stream.
- `yau_open()` on PulseAudio at 44100 Hz says "On Windows the rate is the device's
  Default Format". The refusal is right; the advice is for another platform.
  Reported, not changed. The ALSA backend's device scan also prints two
  `ALSA lib pcm_dmix` lines to stderr.

### FFmpeg

`YVID_FFMPEG` on Linux gives `YVID_BACKEND_FFMPEG`: the same MP4 files, the same
refusals and the same index as Media Foundation. Each decision below has its
measurement. The options that measured no better are not in the header.

| Decision | Choice | Why |
|---|---|---|
| Link or load | Load at run time: `dlopen()` of the headers' sonames | Below. This changes the spec's "links the libraries" (rig_spec.md section 3) |
| Headers | FFmpeg's, at build time, only with `YVID_FFMPEG` | The types come from them, so no FFmpeg text is in this project. A local copy of the layouts per major version could run without headers, but it would copy LGPL declarations, and only one major could be tested here. Not built |
| Software or VAAPI | AUTO is VAAPI, software when VAAPI cannot open the stream | Below (M1, M2, M4) |
| Threads | Frame threads, 4 by default for software; slice threads not used | Below (M1) |
| How frames reach gfx | NV12 planes through the existing upload | Below (M2) |
| The format | Always NV12, the index's form | Software decoding gives I420. The interleave costs 0.26 to 0.38 ms at 1080p on the decode thread. One index then serves Media Foundation and FFmpeg; an I420 index would not |
| Demuxer | libavformat's `mov`, by name, over the header's byte source | No path or URL reaches FFmpeg, and memory and reader sources work. It is never probed: FFmpeg's other demuxers must not see the file |
| Rotation | Read from the `tkhd` box by the header | FFmpeg's side-data API for it moved between majors. `tests/fuzz/video_mp4_fuzz.c` covers the box readers: 1,000,000 mutated inputs under ASan and UBSan, no finding |

**Link or load.** `libavcodec.so.59` on Debian 12 pulls in 96 other libraries,
`libavformat.so.59` 134. Three small programs, median of 50 starts, 3 interleaved
rounds:

| Program | Start to exit, ms |
|---|---|
| No FFmpeg | 0.19 |
| Linked to libavformat and libavcodec | 15.04 to 15.08 |
| `dlopen()` of the three libraries | 14.32 to 14.35 |

`dlopen()` takes 13.6 to 14.0 ms and adds 24.5 MB to the RSS. So linking charges
every program 15 ms and 24 MB, also a program that shows only gratings.
Loading charges only the first MP4 open, which has room for it (M3). The libraries
start no thread when they load (1 task after `dlopen()`). A linked program also
does not start on a machine without FFmpeg, where the same program with loading
plays frame sequences and MPEG-1 and names the library when an MP4 opens
(`test_video_ffmpeg_missing`). Other major versions are refused by their version
numbers, because the structs' layouts differ.

**License.** The header holds no FFmpeg code, and this project stays MIT-0.
`avcodec_license()` is in the describe line: Debian's build says "GPL version 2 or
later", because it is configured with `--enable-gpl`. What the rig's installed
library requires is the rig's to meet. Nothing is linked, so a program can run on
an LGPL build by swapping the library of the same major. This is a design note,
not legal advice.

**M1, M3, M4: the decode thread.** `video_bench --mp4` on the clips of
`make_video_clips.sh --long`, ABBA over all rows: the two values of a range are the
two runs. Each run decodes the whole clip as fast as it can.

The script is Windows's, but this ffmpeg gives lower bit rates from it: 1080p30 is
39.7 Mb/s here against 64 Mb/s, 1080p60 19.9 Mb/s against 36 Mb/s, and 720p30
17.6 Mb/s. Compare the rows with Windows with that in mind. Windows's numbers are
another machine's too.

"Total" is what the decode thread pays: `avcodec_receive_frame()` with the demux, the
frame into a slot (the interleave, or for VAAPI the read-back and a copy), and the
hash. AMD is the display's RX 6600 (`renderD129`); Intel is the UHD (`renderD128`).

| Clip | Decoder | Process CPU per frame, ms | Total mean / p99, ms | Read-back + slot mean / p99, ms | Open to first frame, cold; warm, ms | Random seek mean / p99, ms | Close, ms |
|---|---|---|---|---|---|---|---|
| 1280 x 720, 30 fps | software, 1 thread | 6.7 to 7.9 | 6.7 to 7.9 / 13.9 to 17.3 | 0.11 to 0.14 / 0.19 | 25 to 26; 9 | 109 to 132 / 198 to 250 | 0.2 |
| | software, 2 | 7.4 to 7.5 | 3.0 to 3.1 / 7.2 to 10.8 | 0.15 / 0.20 | 26 to 33; 9 | 73 / 130 | 8.0 |
| | software, 4 | 6.9 to 7.0 | 0.7 to 0.9 / 7.4 to 7.7 | 0.12 to 0.16 / 0.20 | 26 to 33; 10 | 43 / 66 | 6.5 |
| | software, 8 | 7.1 to 7.2 | 0.3 / 3.1 to 3.3 | 0.12 / 0.20 | 29 to 34; 11 | 35 to 40 / 49 to 54 | 7 to 8 |
| | software, 16 | 7.6 | 0.3 / 0.3 to 0.4 | 0.12 to 0.16 / 0.23 | 34 to 39; 12 | 39 to 40 / 53 to 54 | 13 |
| | VAAPI, AMD | 0.5 | 2.4 / 3.7 to 3.8 | 2.2 / 3.5 | 38 to 49; 13 | 30 / 51 | 10 |
| | VAAPI, Intel | 0.8 | 1.5 to 1.6 / 2.4 | 1.3 to 1.4 / 2.1 | 22; 4 | 12 / 21 | 4.5 |
| 1920 x 1080, 30 fps | software, 1 | 18.0 to 18.2 | 18.0 to 18.3 / 39.3 to 39.5 | 0.34 / 0.43 | 36 to 37; 19 | 272 to 299 / 552 to 577 | 1 |
| | software, 2 | 15.8 to 18.1 | 6.6 to 7.5 / 28 to 30 | 0.27 to 0.36 / 0.50 | 37; 20 | 148 to 175 / 258 to 321 | 1.6 |
| | software, 4 | 15.9 to 17.4 | 2.1 to 2.8 / 18 to 28 | 0.26 / 0.38 | 38 to 40; 21 | 102 to 117 / 163 to 190 | 7 to 17 |
| | software, 8 | 16.6 to 17.3 | 0.8 to 0.9 / 7.8 to 13.6 | 0.31 / 0.48 | 39 to 41; 21 | 80 to 83 / 115 to 132 | 15 to 19 |
| | software, 16 | 17.2 to 17.4 | 0.6 / 0.8 | 0.33 / 0.46 | 50; 24 to 27 | 80 to 81 / 105 to 106 | 19 to 20 |
| | VAAPI, AMD | 1.1 to 1.3 | 4.3 to 4.5 / 7.6 to 7.7 | 3.9 to 4.1 / 7.0 | 43 to 44; 17 | 53 to 54 / 92 | 4 to 12 |
| | VAAPI, Intel | 1.5 to 1.6 | 3.1 to 3.2 / 4.7 to 4.8 | 2.8 to 2.9 / 4.3 | 32 to 44; 6 | 27 / 47 to 48 | 2 to 3 |
| 1920 x 1080, 60 fps | software, 1 | 6.3 to 6.5 | 6.3 to 6.5 / 20.3 to 20.4 | 0.29 to 0.31 / 0.40 | 26; 9 | 180 to 214 / 323 to 408 | 0.6 |
| | software, 2 | 6.5 to 7.1 | 1.6 to 1.8 / 16.4 to 17.2 | 0.31 to 0.38 / 0.48 | 27; 10 | 106 to 135 / 217 to 228 | 1.8 |
| | software, 4 | 6.1 | 0.6 / 9.6 to 9.9 | 0.26 / 0.38 | 28; 11 | 67 to 79 / 106 to 138 | 2.7 |
| | software, 8 | 6.3 to 6.5 | 0.5 / 0.7 to 0.8 | 0.31 / 0.50 | 31; 12 | 55 to 61 / 90 to 92 | 6 to 8 |
| | software, 16 | 6.4 to 6.6 | 0.6 / 0.7 to 0.8 | 0.33 / 0.51 | 47 to 49; 15 | 56 to 57 / 84 to 86 | 10 |
| | VAAPI, AMD | 0.9 to 1.0 | 3.1 to 3.2 / 5.1 to 5.2 | 2.8 / 4.8 | 41 to 42; 16 | 55 to 56 / 89 to 93 | 12 |
| | VAAPI, Intel | 1.5 | 2.6 / 3.6 | 2.3 / 3.2 | 25 to 41; 5 | 32 / 55 | 2 to 3 |

A separate benchmark (scratch, ABBA, the same clips) gave slice threads at 4
threads 56 to 65 fps on the 1080p30 clip, against 55 to 56 fps with one thread and
204 to 218 fps with 4 frame threads. These clips have one slice a frame, as x264
gives by default, so slice threads have nothing to share. Slice threads are not an
option in the header.

Against the bars:

- Decode thread (mean at most half a frame period, p99 at most one): one software
  thread misses at 1080p: 18 ms against 16.7 and 39 ms against 33.3 at 1080p30 (its
  keyframes take 39 ms at 40 Mb/s), and 20 ms against 16.7 at p99 at 1080p60. Two
  threads sit on the p99 bar at 1080p60 (16.4 to 17.2 ms). 4 or more threads and VAAPI
  meet it in every row.
- Cold open (300 ms): at most 50 ms in every row, with the libraries in the page
  cache. `yvid_open()` itself took 23 to 45 ms in `video_soundtrack`, the first in
  its process. A cold page cache was not measured: it needs root.
- Seek (GOP x the mean decode + 50 ms): met in every row except 8 and 16 software
  threads at 1080p30 (80 to 83 ms against 68 to 76 ms), where a pipeline's short
  mean makes the bar tight.
- The frame: see M2.

**M2: the frame thread.** `video_play`, 30 s a run, two rounds in opposite order, the
640 x 360 window on the normal policy and fullscreen with `--elevate` (SCHED_FIFO 1).
Ranges over the rounds. `yvid_update()` with an upload; draw and flip on every display
frame.

| Clip | Mode | Decoder | `yvid_update()` mean / p99 / max, ms | Draw + flip mean / p99 / max, ms | Process CPU, % of a core | Drops |
|---|---|---|---|---|---|---|
| 1080p30 | window | software, 4 | 0.298 to 0.304 / 0.329 to 0.331 / 0.378 to 0.390 | 0.060 to 0.062 / 0.106 to 0.116 / 0.150 to 0.242 | 51.1 to 51.4 | 0 |
| | | software, 8 | 0.286 to 0.294 / 0.321 to 0.322 / 0.359 to 0.402 | 0.057 to 0.060 / 0.114 to 0.115 / 0.168 to 0.268 | 49.6 to 53.0 | 0 |
| | | VAAPI, AMD | 0.292 to 0.293 / 0.319 to 0.322 / 0.367 to 0.382 | 0.054 to 0.056 / 0.103 to 0.109 / 0.202 to 0.288 | 4.4 | 0 |
| | | VAAPI, Intel | 0.288 to 0.291 / 0.320 to 0.330 / 0.356 to 0.368 | 0.052 to 0.055 / 0.094 to 0.116 / 0.154 | 6.3 to 6.9 | 0 |
| | fullscreen | software, 4 | 0.305 to 0.307 / 0.331 to 0.336 / 0.390 to 0.610 | 0.067 to 0.070 / 0.105 to 0.112 / 0.130 | 50.8 to 52.9 | 0 |
| | | software, 8 | 0.458 to 0.474 / 0.501 to 0.519 / 0.535 to 0.590 | 0.088 to 0.091 / 0.127 to 0.128 / 0.151 | 53.1 to 53.7 | 0 |
| | | VAAPI, AMD | 0.294 to 0.463 / 0.333 to 0.516 / 0.354 to 0.535 | 0.049 to 0.088 / 0.087 to 0.119 / 0.143 | 5.1 to 5.7 | 0 |
| | | VAAPI, Intel | 0.291 to 0.298 / 0.323 to 0.327 / 0.373 to 0.387 | 0.055 to 0.059 / 0.098 to 0.106 / 0.164 | 6.7 to 7.0 | 0 |
| 1080p60 | window | software, 4 | 0.296 to 0.299 / 0.329 to 0.338 / 0.379 to 0.496 | 0.062 to 0.074 / 0.126 to 0.139 / 0.321 to 0.592 | 39.3 to 39.8 | 0 |
| | | software, 8 | 0.295 to 0.392 / 0.322 to 0.517 / 0.365 to 0.627 | 0.066 to 0.092 / 0.133 to 0.162 / 0.193 | 40.0 to 44.9 | 0 |
| | | VAAPI, AMD | 0.284 to 0.298 / 0.310 to 0.482 / 0.336 to 0.509 | 0.053 to 0.056 / 0.102 to 0.116 / 0.134 | 7.7 to 8.5 | 0 |
| | | VAAPI, Intel | 0.289 to 0.425 / 0.325 to 0.504 / 0.389 to 0.522 | 0.066 to 0.101 / 0.116 to 0.148 / 0.174 | 11.5 to 15.6 | 0 |
| | fullscreen | software, 4 | 0.303 to 0.305 / 0.338 to 0.349 / 0.398 to 0.422 | 0.065 to 0.073 / 0.119 to 0.129 / 0.176 | 39.7 to 47.4 | 0 |
| | | software, 8 | 0.295 to 0.343 / 0.316 to 0.497 / 0.361 to 0.570 | 0.070 to 0.095 / 0.106 to 0.154 / 0.184 | 41.9 to 44.2 | 0 |
| | | VAAPI, AMD | 0.289 to 0.295 / 0.318 to 0.332 / 0.369 to 0.404 | 0.058 to 0.066 / 0.083 to 0.093 / 0.164 | 8.7 to 9.0 | 0 |
| | | VAAPI, Intel | 0.292 to 0.366 / 0.359 to 0.509 / 0.390 to 0.573 | 0.071 to 0.080 / 0.122 to 0.146 / 0.195 | 11.9 to 15.3 | 0 |

0 dropped and 0 decode-late repeats in all 32 runs; every repeat DUE; worst tier 2 in
the window and 1 fullscreen; 0 heap calls of the header's after frame 120. Some
runs of each decoder sit near 0.46 ms and others near 0.29 ms for the same upload.
That follows the run, not the decoder, and was not investigated. A frame's work fits: the
largest `yvid_update()` and the largest draw and flip, added, are 1.2 ms, 7% of the 16.7 ms frame.

Decisions from M1, M2 and M4:

- **AUTO is VAAPI.** The frame thread pays the same with every decoder and nothing
  dropped, so the decoder is chosen by what else it costs. VAAPI uses 4 to 16% of a
  core against 39 to 54%, and seeks up to 4 times faster than 4 software threads
  (27 against 102 to 117 ms). It opens as fast. This is the same result as DXVA on
  Windows (M1, M2 above). AUTO falls to software when VAAPI cannot open the stream,
  and the describe line says why.
- **The default device is FFmpeg's choice**: its first DRM render node, here the Intel
  UHD, which also read back faster (2.3 to 2.9 ms against 2.8 to 4.1 ms at 1080p).
  `desc.hw_device` names another. No flip here showed a cost from decoding on the
  display's GPU.
- **Software default: 4 threads.** One thread misses the bar at 1080p; 2 sit on it
  at 1080p60; 4 run the 1080p30 clip at about 7 times real time; 8 gain 20 to
  30% on a seek and cost twice the close time. `desc.decode_threads` is the knob.
- **Planes through the upload; no GPU path.** The upload costs 0.3 to 0.5 ms a frame,
  against a 16.7 ms frame. A path that avoids it would need a DMA-BUF import: `vaExportSurfaceHandle()`
  (libva's own header is not installed here, and a header may not depend on it) and an
  EGLImage import, which the header's GLX context does not have. It could save at
  most the read-back on the decode thread (2.3 to 4.1 ms, which has room) and the
  upload. On Windows the GPU path took the upload off the frame thread and lengthened the
  draw's tail (M7), and UPLOAD stayed the default. So it is not built here.

**HEVC.** It costs no code beyond the codec's id. `m_hevc1080p30` (HEVC Main, 16.6 Mb/s, 300 frames, x265
`-preset fast`), two runs each: software with 4 threads 13.4 to 14.1 ms of process CPU a frame, 2.5 to 2.6 / 19.2 to 20.4 ms
on the decode thread, seek 116 to 131 ms; VAAPI on AMD 0.8 ms, 3.4 / 5.3 to 5.4 ms, seek 29 ms; on Intel 1.5 ms, 2.4 / 3.6 ms,
seek 12 ms. Fullscreen, one 10 s run each: `yvid_update()` 0.29 to 0.30 ms mean, 0.39 ms at most, 0 drops, process CPU 38% against 4 to
6%. Both GPUs gave the index's bytes on all 300 frames.

**Which build measured what.** M1, M2 and the ALSA soundtrack rows on FFmpeg ran on this backend's code before the version bump,
so their describe lines say 0.6.0. The backend changed after M1 and M2 only in AUTO's default and the size of the describe line's
buffer. The baseline's frame sequence and MPEG-1 rows ran on v0.6.0 itself. The PulseAudio rows and HEVC ran on v0.7.0.

**Allocations.** `yvid_heap_calls()` is 0 per frame. An interposer that counts `malloc`,
`calloc`, `realloc` and `posix_memalign` per thread, between a 10 s and a 30 s run
(600 video frames of the 1080p30 clip, 1200 display frames): the frame thread makes 10.2 calls a
display frame with every decoder and 11.4 with MPEG-1, none from this header. They were not traced
further: the GL and X libraries, `ysp/gfx.h` and `ysp/screen.h` run there too.
The decode thread makes 57 a frame with software (and 9 on each of 4 workers), and
75 to 77 with VAAPI: FFmpeg's packets, frame references and the driver's maps. That thread
has no real-time duty. Slots are the header's, and no slot is allocated per frame.

**Threads and SCHED_FIFO.** A thread inherits its creator's policy, and `yvid_open()`
usually runs on an elevated frame thread (`ysp/screen.h`, THREADS). `avcodec_open2()`
starts libavcodec's pool, so `yvid__ff_open_ex()` runs the open on a short-lived thread with
explicit SCHED_OTHER attributes, and gives up rather than fall back to an inherited policy. The first frame of a VAAPI
open decodes there too: lavc makes the hardware's decoder at the first packet, so any driver thread starts then. `test_ff_policy` opens
from a SCHED_FIFO thread, reads every thread's policy from the kernel before anything
decodes, closes at once if a thread inherited, and otherwise decodes and seeks and
reads them again. Mutants ff-00 and ff-01 show it catches both ways of inheriting; each
stopped before a decode, so neither ran a FIFO pool under load. During a `video_play
--elevate` run, `ps -L`: the frame thread and Mesa's GL threads (made by `yscr_open()`, as
`ysp/screen.h` says) are FIFO 1; the 4 FFmpeg workers and the decode thread are SCHED_OTHER.
Threads do inherit the opener's CPU mask (measured: every thread on CPU 2 after a pin
before the open), so pin the frame thread after `yvid_open()`.

### What checks the bytes

The section "Tests" above notes that the test clips' reference frames come from ffmpeg's
decoder. For this backend that check is not independent: it is the same library. The
independent checks are:

- **Two other decoders.** `video_check --raw` compares each frame of a tight NV12 file with
  the index. The index was made by libavcodec's software decoder; the raw files came
  from the AMD VCN and the Intel decoder through `ffmpeg -hwaccel vaapi`. 0 frames differ on
  c_720p30 (300), c_1080p30 (300), c_1080p60 (600), c_2997 (150), c_23976 (96), c_crop (60),
  c_audio (90), c_hevc (120), m_720p30 (1800), and m_1080p60 (the first 2639 of 3600: the
  scratch disk filled), on both GPUs. `test_mf_play` also makes an index through VAAPI
  and wants it byte-equal to the software index.
- **The burned-in bars.** The tests read the frame number from the upload of every shown
  frame. `video_check --upload-only` reads it from the screen through the real GL context
  (`ygfx_read_scene()`): 40 frames, with jumps across GOPs, right on c_720p30, c_1080p30, c_1080p60, c_crop,
  c_cropleft, c_23976 and c_hevc.

What these do not show: that an index made by Media Foundation matches here. No such index
was on this machine, the clips here come from this machine's ffmpeg, and Windows did not run. The
design wants equal bytes (H.264 and HEVC decoding are exact by the standards, the same NV12
hash), and a first Windows-made pack is the check. They also do not show conformance on
streams x264 and x265 did not make.

### The soundtrack on Linux

`video_soundtrack --script`: the docs' 60 s run, on the 10 min A/V clip (1080p30, 48 kHz or 44.1 kHz
WAV at about -50 dB): play, at 20 s a seek to 300 s, at 36 s a pause, at 38 s a resume, with `yvid_follow_audio()`
on every frame. Two runs a row, except the MPEG-1 row. "A/V" is each shown frame's flip onset
minus its time on the audio clock.

| Decoder, display, sound | Frames | A/V p1 / p50 / p99 / max, ms | Sound starts from their targets, us | Late, dropped | Gaps, underruns |
|---|---|---|---|---|---|
| pl_mpeg (g_1080p30), window, ALSA | 1495 | -0.001 / +0.083 / +0.209 / +0.209 | -8.4 to +7.4 | 0, 0 | 0, 0 |
| pl_mpeg (g_1080p30), fullscreen, ALSA | 1495 | -0.001 / +0.084 / +0.208 / +0.209 | -9.2 to +7.9 | 0, 0 | 0, 0 |
| VAAPI, fullscreen elevated, ALSA | 1732 to 1733 | 0.000 to -0.001 / +0.103 / +0.250 to +0.271 / +0.272 | -8.1 to +10.3 | 0, 0 | 0, 0 |
| Software 4 threads, fullscreen elevated, ALSA | 1731 to 1732 | 0.000 to -0.001 / +0.104 / +0.292 / +0.292 | -6.5 to +5.8 | 0, 0 | 0, 0 |
| VAAPI, window, ALSA | 1733 | 0.000 to -0.001 / +0.104 / +0.271 / +0.273 | -5.0 to +8.1 | 0, 0 | 0, 0 |
| VAAPI, fullscreen elevated, PulseAudio (44.1 kHz) | 1733 | 0.000 to -0.001 / +0.091 to +0.114 / +0.272 to +0.318 / +0.320 | -7.3 to +10.8 | 0, 0 | 0, 0 |

ALSA is exclusive (`hw:0,0`, period 480); the device ran 3.4 to 3.7 ppm slow against the
ysp_rt clock, the fit's spread 0.4 to 1.8 us. On PulseAudio the spread is 4.9 to 5.4 us. The decoder
does not move the numbers. These are two clocks of this machine compared; `ysp/audio.h` rates these
onsets tier 3 until a line-in run.

### Builds and tests

`linux` (option off) and `linux-ffmpeg` (option on) presets, gcc 12.2: no warnings, ctest as in
docs/status.md. The core test with `YVID_TEST_MEDIA` runs the Media Foundation cases
on FFmpeg, plus: a left crop (`c_cropleft`), a stream with no VUI (`c_novui`, each unstated field refused),
HEVC's color from its VUI, thread counts 1, 2, 4, 8 against the index, VAAPI's index and play,
AUTO's fallback, an index that overstates the width, a damaged byte on each decoder, and `test_ff_policy`.
`test_video_ffmpeg_missing` runs the header without the libraries. The core test passes under ASan and UBSan with
the clips (no report; FFmpeg's libraries are not instrumented).

ThreadSanitizer: FFmpeg's libraries are not instrumented, so TSan cannot see their
atomics, and it reports each frame buffer they hand over as a race, in `av_buffer_unref`,
`av_frame_unref` and `yvid__ff_copy`. With those frames suppressed
(`called_from_lib` for FFmpeg's libraries, libva and the Intel driver, and those three functions), the test passes with
one report: a double lock of a mutex in Intel's `libigdgmm.so.12`, which is not this
project's. So the run checks ysp's own threads against each other. It cannot
check the handover from FFmpeg to `yvid__ff_copy`.

Mutants (`tests/mutate/video.toml`, ff-00 to ff-23), on this machine with the clips: 23 of 24 killed.
ff-17 (a seek's time on the keyframe, not half a frame past it) survives as expected: the forward
read still lands on the keyframe, a GOP later, so only the seek's time differs, and no test bounds it.
No mutant covers the major-version check: it needs another major's library, which this machine does not have.

On Windows nothing plays differently: the backend is under `#if`, and AUTO, the refusals and the index
maker there keep their code paths. `yvid_desc` grew two fields, and `hw_decode`'s parameter row has
`vaapi=3` (`vaapi=4` after the merge over v0.7.0, where 3 is `videotoolbox`). These changes were
not compiled or run on Windows, MinGW or emcc here. After the merge, Media Foundation and AVFoundation
refuse `YVID_HW_VAAPI` by name (`YVID_ERR_REFUSED` at open, `YVID_ERR_ARG` in the index maker), and
FFmpeg refuses DXVA and VIDEOTOOLBOX the same way; only FFmpeg's refusals ran here.

Not measured: a decode thread under load, two movies at once, a full 10 min run, a GPU without VAAPI's
H.264 (the fallback ran only by the left crop), other FFmpeg majors (CI's `video-ffmpeg` job compiles
and tests against the runner's; it has not run yet), a cold page cache.

## Needed from the other headers

| Header | Request | Why |
|---|---|---|
| ysp/screen.h | `yscr_native()`: the D3D11 device and context, the EGL display, the adapter LUID | Delivered (2026-10-05); the DXVA device takes the LUID, the GPU path the device |
| ysp/screen.h | A desc option for a D3D11 device with VIDEO_SUPPORT and multithread protection | Delivered by the screen worker: `desc.d3d11_video` (v0.3.1). ysp/video.h reads the device's creation flags and its multithread protection itself. Before it landed, the GPU path ran with a scratch copy of ysp/screen.h (a test tool, never in the tree) |
| ysp/screen.h | Each completed flip record in `yscr_frame` | Delivered: `done`, `n_done`, `done_lost`; used |
| ysp/gfx.h | Planar `YGFX_NV12` and `YGFX_I420` with an encoding, converted by its video program | Delivered (v0.4); used ("Upload and conversion") |
| ysp/gfx.h | `ygfx_texture_import()`, `ygfx_texture_rebind()`, per-plane update, `ygfx_features()` | Delivered (v0.4); used (the planes update, and import and rebind on the GPU path) |
| ysp/gfx.h | `ygfx_screen(g)` and `ygfx_calibrated(g)` | Delivered; used |
| ysp/audio.h | A streaming voice and a WAV reader | Delivered (v0.2.0: `yau_stream`, `yau_wav`); used by the soundtrack |
| ysp/audio.h | A soundtrack start confirmed like any onset | Delivered with the stream: ONSET is confirmed (tier 2 on its conditions) |
| ysp/timeline.h | `ytl_skip(tl, base, rt, bt)` | Delivered (v0.3.0); used for seeks and manual jumps |
| ysp/timeline.h | `ytl_lead(tl)` | Delivered (v0.3.0); used |
| ysp/timeline.h | Exact base rates: `ytl_rate()`, `ytl_get_rate()`, `ytl_rt_time()`, `ytl_window()` | Delivered (v0.4.0); used ("Base rates") |

## Future work

- YVID_PATH_SHARED (a second device, one GPU copy, a shared fence or the
  keyed mutex the gfx test proved): only if a renderer cannot use the
  screen's device. The GPU path covers the case it was planned for.
- HEVC's VUI (its color), read from the SPS as H.264's is.
- DXVA's cold open at 1080p60 (259 to 308 ms against the 300 ms bar):
  `yvid_probe()` or an open during the inter-trial interval hides it.
- `examples/video/clips.c` (proposed): the test clips from Media Foundation's own
  encoder, so CI on Windows needs no ffmpeg (skipped where the encoder is
  missing).
- A `movie_play` example was asked for; the example is
  `examples/video/play.c` (program `video_play`), because CMake builds
  `examples/<lib>/*.c` for each header as `<lib>_<name>`.
- Recovery after a decoder stall: fixed in v0.2.1 (a lost wake-up after
  `YVID_PENDING`, not the drop rule; "Recovery after a decoder
  outage"). Not measured: the recovery after a hiccup of a built-in
  decoder (a slow `next()`, not PENDING) on real media, which the same
  catch-up rule covers.
- Capture.
- An index made by Media Foundation or AVFoundation played on FFmpeg, and the reverse: the
  design wants them equal, and no Windows or macOS run has checked it ("What checks the bytes").
- The pack tool on Linux with `YVID_FFMPEG`, so it can index an MP4 there. Not built:
  `pack/CMakeLists.txt` does not link `ysp::rig`, and the tool's MP4 step still says Windows.
- macOS: the frame thread in a window and a GPU path (an IOSurface into ANGLE's Metal backend), both after
  ysp/screen.h's macOS swap path.

## Bindings

`ysp/video.h` is compiled into `ysp-vis` with `ysp/screen.h` and
`ysp/gfx.h` (Python `ysp.video`, MEX `ysp_video`;
[bindings.md](bindings.md#display-stimuli-movies-ysp-vis)). Its calls to
`ysp/audio.h` and `ysp/timeline.h` go through the tables of `ysp.audio` and
`ysp.timeline` (`ysp_audio`, `ysp_timeline`), so a movie's soundtrack is
the experiment's audio device and its clock a timeline built in the host.
Phase A (2026-10-27) proved that path. Phase B (2026-10-27, `ysp-vis`
0.10.1.1, MEX 1.1.0) binds the movies; Windows only until ysp-vis
0.15.0 and MEX 1.3.0 (macOS arm64). MPEG-1 is in: pl_mpeg
c871f2b, fetched and checked by SHA-256 (`tools/vendor_vis.py --pl-mpeg`);
Media Foundation is loaded at run time, as the header does.

Enums (`ysp-vis` 0.21.0.2, MEX 2.0.0, 2026-12-14): one spelling each
([bindings.md](bindings.md#one-way-enums)). Python takes and gives the
members of `ysp.video`'s classes (`Light`, `Chroma`, `Backend`,
`HwDecode`, `FrameFormat`, `Codec`, `Matrix`, `Range`, `Transfer`,
`Primaries`, `Siting`, `Compression`; in results `RecordKind` and
`SoundAction`), `ysp.gfx.Align` and `ysp.input.Tier`; MEX takes and gives
the lower-case names. `seek(resume, paused=True)` replaces the string
`'paused'` in Python; MEX keeps `'paused'` as the one name `resume`
takes. A FRAME record's `decision`, `why`, `path`, `tier` and `flags` stay
numbers in both hosts (`Decision`, `Why`, `Path`, `FrameFlag`; MEX
`ysp_video('constants')`); MEX gave `decision` and `why` as names before
2.0.0.

### What is bound

- A movie on a gfx: open from a path or from bytes (`data`, with the index
  as bytes or a path; `ysp.video.from_pack()` reads both from a
  `ysp.pack.Pack`), every desc field a host sets but the GPU path (below),
  `info` (size, rate, frames, duration in seconds and ns, the form, the
  cadence, the counts), `describe()`.
- The frame: `update()` after the screen's `begin()` and before the gfx's
  `begin()`, on the screen's current frame (`yv_screen.f`); `draw()` puts
  the movie's IMAGE stimulus (`yvid_stim()`) in the frame with place,
  anchor, size, orientation, opacity and filter. `update()` returns true
  while playing and false from the first frame past the end. It never
  waits, so it keeps the GIL.
- The controls: play and pause at a time or as soon as possible, seek to
  a movie time or a frame (resume as soon as ready, at a time, or paused),
  `show()` (manual), `result()` of each control, `movie_time()`.
- The records: `records()` gives the FRAME records (one per display frame,
  times in seconds with the exact ns), `events()` the other kinds, `last()`
  the newest update's. The movie's ring (`desc.ring`, 1024 records) is
  drained into a FRAME buffer (`records`, 36000 by default: 10 min at 60
  Hz) and a buffer of 1024 other records at every `update()`, so nothing
  is lost between reads and no frame allocates. The screen's flip hook
  (`yscr_on_flip`) passes each flip record to its movies
  (`yvid_flip_done()`), so `wait_flip()` completes the last records.
- The soundtrack (`yvid_soundtrack()`) on a `ysp.audio.Audio` or a
  `ysp_audio` handle, and `yvid_follow_audio()`, called by `update()`
  before `yvid_update()` when it is on (`follow=True` by default with a
  soundtrack). A `ysp.timeline.Timeline` or `ysp_timeline` handle as
  `desc.timeline` with `base`. Each is pinned through its owner's table
  (`acquire()`) until the movie closes, so the owner's `close` raises
  `BusyError` (`ysp_audio:busy`, `ysp_timeline:busy`) meanwhile.
- `SeqWriter` (Python; MEX `'write_seq'` takes a whole movie as one array),
  `probe()`, `make_index()`.

Lifetime: a movie lives on its gfx. A gfx or screen that closes closes its
movies first, while the GL objects exist; their records stay readable.
The pins go back with the movie's close; in Python a movie's and a
screen's close hold the GIL, and a screen's close gives the pins back
after its lock ([bindings.md](bindings.md#the-rigs-sound-device-and-display)). The MEX
core closes movies before gfx and screens when the last thin file
detaches, then gives back the owners' modules.

### Not bound, and why

- The GPU path (`gpu_path`): it needs the screen's `d3d11_video` option,
  which the screen binding does not have; UPLOAD is the default and has
  the shorter tail (M7).
- `desc.decoder`, `desc.reader` and `yvid_follow()`: each runs a host
  callback on the decode thread or inside the frame. `data=` takes a whole
  file in memory instead of a byte source, so a pack entry is read whole.
- `desc.mem` (slot memory of the caller's), the pure functions
  (`yvid_due()`, `yvid_frame_time()`, `yvid_lead_ns()`), the QOI and YUV
  tools and `yvid_heap_calls()`: tools for C programs and tests.
- `yvid_params()`: the designer's table; the host has `options()`.

### Tests

- Python: `test_video_sim.py`, 24 tests on the simulated display (CI): the
  writer and its refusals, probe, open errors, play to the end with every
  record's frame equal to the due frame of its movie time, the formats
  (RAW, QOI, I420, 24000/1001 fps), bytes and `from_pack()`, the order
  errors, the controls and their results, loop, the close with the gfx and
  with the screen, the record buffer's overflow, MPEG-1 and an MP4 through
  Media Foundation (with ffmpeg on PATH; skipped without), the soundtrack
  on the null device with its pin, one on the default output
  (`YSP_VIS_AUDIO=1`, local), the timeline base. `test_video_window.py`,
  5 tests in a real window (local): RGBA8 and I420 frame sequences,
  MPEG-1, the MP4 with DXVA and with the software decoder.
- The C path: `video_sim_run.py` plays a clip on the simulated display and
  ysp/rt.h's virtual clock (`_vis._virtual_clock`) with the loop of
  `examples/video/play.c --sim`. The test checks every display frame's
  frame, decision and reason against the due rule written out in Python,
  and that two runs are equal. With `YSP_VIDEO_PLAY` set to `video_play`,
  it compares the run with the C program's CSV: the display index, vblank,
  onset ns, decision, reason, frame and movie time were equal on every line
  for frame sequences at 30, 60, 25 and 24000/1001 fps (RAW, QOI, I420)
  and MPEG-1 at 30 and 24000/1001 fps (2026-10-27, MSVC 19.51).
- MEX: `test_mex_video.m`, 67 checks on the simulated display and the null
  device, and `example_video.m`, in MATLAB R2023a and Octave 10.1
  (MinGW-w64 gcc 14.2, the static SDL3 built with it).
- v0.6.0 (ysp-vis 0.10.4, MEX 1.2.1, 2026-10-27): `test_unicode_paths`
  in `test_video_sim.py` (now 25 tests): a folder named U+03A9, U+0416,
  U+6620 and U+1F3AC holds a frame sequence written, probed (`str`,
  `os.PathLike`, `bytes`) and played, an MPEG-1 file indexed there and
  opened by path and as bytes with the index by path, and the soundtrack's
  WAV; a missing file raises `NotFoundError` from `Movie()`, `probe()`,
  `SeqWriter()` (a missing folder), an index by path and `soundtrack()`.
  `test_mex_video.m` (now 78 checks in MATLAB, 75 in Octave, which skips
  the soundtrack and MPEG-1 files in the folder, above): the same in MATLAB
  and Octave; `'open'` with `'lead', 2` is `ysp_video:arg` (it was
  `:open`). Results: CPython 3.14.3 (fresh `--no-cache` builds of every
  package) 78 passed, 11 skipped (the window tests and the default output)
  in ysp-vis; CPython 3.10.0 the same 78 (pytest 8.4: pytest 9.2 stopped
  with an internal error on 3.10.0 in every package); MATLAB R2023a
  `test_mex_video.m` 78 of 78, `test_mex_vis.m` 91 of 91,
  `test_mex_vis_gfx.m` 105 of 105; Octave 10.1 75 of 75, 91 of 91, 105 of
  105.
- Results (2026-10-27): CPython 3.12.11 and 3.14.3 (fresh `--no-cache`
  builds) every test passed: 24 of 24 with `YSP_VIS_AUDIO=1` (23 and one skip without), 5 of 5 in a window, and the phase A tests beside them (44 on the simulated display, 1 in a window); the simulated suite passed three times in a row in each; MATLAB R2023a and Octave 10.1: 67 of 67 and
  `test_mex_vis.m` 91 of 91.

### Measured on the binding: 60 s movies with sound, fullscreen

The laptop of [av_probe.md](av_probe.md) (i7-1360P, Iris Xe, the internal
panel 1920 x 1200 at 60.0008 Hz, Windows 11 26200, AC), fullscreen on AUTO
(COMPOSITION, the independent-flip path: tier 1), ANGLE 2.1.25848 from the
wheel or the MEX directory; every run through the timing guard on a quiet
machine. The clips are the 60 s measurement
clips of `tests/media/make_video_clips.sh --long`: 1920 x 1080 H.264
(testsrc2 with temporal noise, CRF 20, closed GOPs of 1 s) at 30 and 60
fps, Media Foundation with DXVA (AUTO), UPLOAD of NV12, at 1:1 in the
screen's center. The soundtrack: a 60 s 48 kHz 16-bit stereo WAV (a sine
at about -30 dB) on the default output (Realtek speakers, WASAPI shared through
miniaudio, period 480 frames), `follow=True`. The harness is
`tests/probe/vis/movie.py` and `movie_mex.m`; `movie_table.py` makes the
table. Python 3.12.11; MATLAB R2023a. Not run: Octave, a window, and the
software decoder.

| Host, clip | Display frames | Shown (on time) | Repeated (why) | Dropped (why) | Missed flips (vblanks) | Work p50 / p99 / max, ms | `update()` p50 / p99 / max, ms | A/V p1 / p50 / p99, ms | Sound start |
|---|---|---|---|---|---|---|---|---|---|
| Python, 30 fps | 3600 | 1800 (1800) | 1800 (due) | 0 | 1 (1) | 0.53 / 1.93 / 10.52 | 0.13 / 1.28 / 1.75 | -0.73 / -0.35 / +0.02 | -0.4 us |
| Python, 60 fps | 3600 | 3600 (3600) | 0 | 0 | 1 (1) | 0.92 / 2.08 / 13.10 | 0.61 / 1.50 / 2.14 | -0.77 / -0.33 / +0.04 | +2.2 us |
| MATLAB, 30 fps | 3586 | 1795 (1793) | 1791 (due) | 5 (display late) | 3 (4) | 0.63 / 1.94 / 28.04 | 0.15 / 1.13 / 6.34 | -0.79 / -0.44 / +0.00 | +3.6 us |
| MATLAB, 60 fps | 3599 | 3599 (3598) | 0 | 1 (display late) | 1 (1) | 0.96 / 2.52 / 21.37 | 0.56 / 1.47 / 2.49 | -0.83 / -0.42 / +0.00 | -1.2 us |

Video frames: the movie's; display frames: the FRAME records from the
start (with the soundtrack, the start waits about 0.5 s for the frames and
the sound's ring; the frames before it have no record). On time: SHOWN for
its due time (why DUE) and not LATE. Work: the flip record's DRAW and
UPLOAD phases, the host's time from the return of `begin()` to the flip
call (`update()`, the draw, the binding). A/V: each shown frame's flip
onset minus the frame's time on the audio clock (`residual` of the records
with `F_AUDIO_CLOCK`), as the records report it: ysp/screen.h's onset
against ysp/audio.h's fit of the device clock. No photodiode and no
line-in were used, so this is not light against sound, and no timing tier
is claimed. Sound start: the soundtrack's ONSET residual (ysp_audio).

What the runs show:

- Every run missed the flip of display frame 0: its draw is 10 to 22 ms
  (the first use of the programs and the texture). The movie's first frame
  was shown one vblank late, on time from the second.
- MATLAB, 30 fps: twice `begin()` waited 167 and 106 ms for the swap path,
  and the flip records before those waits say `FLIP_OCCLUDED`: something
  covered the full screen for a moment (the records do not say what). The
  movie dropped 5 frames with reason DISPLAY_LATE and went on from the
  frame due; the movie time jumped with the display, as the due rule
  says. MATLAB, 60 fps: one flip a vblank late after `begin()` had waited
  23 ms (1.1 ms of work in that frame), 1 frame dropped (DISPLAY_LATE).
  Python had no miss but frame 0's.
- `update()` costs 0.13 to 0.15 ms at the median at 30 fps (half the
  display frames repeat and upload nothing) and 0.56 to 0.61 ms at 60 fps
  (a 1080p NV12 upload on every frame), p99 1.1 to 1.5 ms. The work of a
  frame is within 2.6 ms at p99 in both hosts.
- The flips are 0.33 to 0.44 ms ahead of the sound's clock at the median,
  0.73 to 0.83 ms at p1, within 0.04 ms at p99. ysp/video.h's own run in a
  composed window (Soundtrack, above) gave -0.02 to -0.15 ms at the median:
  this is a different display path and day, and the offset was not
  investigated further. Each soundtrack start was within 4 us of its
  target on ysp_audio's fit.

### Header limits found

Three limits, found by phase B and fixed in ysp/video.h 0.6.0 ("UTF-8
paths and error codes (v0.6.0)"), with ysp-vis 0.10.4 and MEX 1.2.1:

- `yvid_open()` returned false without a code. The binding raised the
  base error class (`ysp.screen.Error`, MEX `ysp_video:open`) and checked
  for a missing file itself. Now it raises by `mv.error_code`
  (`NotFoundError`, `FormatError`, ...; MEX `ysp_video:not_found`,
  `:format`, ...), and the binding's own check is gone.
- `yvid_probe()` answered a missing file with `YVID_ERR_REFUSED`. Now
  `YVID_ERR_NOT_FOUND`; the binding's own check is gone.
- Paths went to `fopen()` in the ANSI code page. Now UTF-8: Python passes
  `str`, `bytes` and `os.PathLike` through `PyUnicode_FSConverter` (no
  more `mbcs`), MATLAB's char converts from UTF-16, Octave's char bytes go
  as they are. The binding reads an index named by path (with `data=`)
  through `_wfopen_s` too.

Found while testing: Octave 10.1's own `fopen`, `copyfile`, `rmdir` and
`system()` fail on a folder named with U+6620 and U+1F3AC (its `mkdir`
works, and so does `fopen` on a folder named U+03A9 alone), so in Octave
the MEX test puts only the binding's files in that folder.
