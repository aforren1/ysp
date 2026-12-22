# ysp/video.h

This note explains why `ysp/video.h` has its current form and records what
was measured. The manual in the header tells you how to use it. The plan
that asked for the header is section 4.6 of [rig_spec.md](rig_spec.md).

The numbers come from three machines. Each section names its machine; a
section that names none is on the Windows laptop.

- **Windows laptop.** Windows 11 25H2, i7-1360P, on AC power, Intel Iris
  Xe, the 1920 x 1200 panel at 60.0008 Hz (`\\.\DISPLAY1`), ANGLE
  2.1.23876 from Docker Desktop. Window runs were 640 x 360, composed
  (tier 2), with low-contrast content. Timing runs held the shared
  measurement lock.
- **Mac mini.** Apple M2, macOS 27.0.1, Apple clang 21 (the AVFoundation
  sections).
- **Linux desktop.** Debian 12, i5-14500, AMD RX 6600 and the CPU's Intel
  UHD, gcc 12.2 (the Linux sections).

No photodiode and no line-in were used, so no number here is a
measurement of light or sound.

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

The restart is needed. After a slip the phase of the frames against the
nominal grid is a fraction of a frame. A rule that only compared the
offset between the due and the nominal frame would see it alternate 0, 1,
0, 1, and every frame would look like a slip. With the restart, each slip
gives one record, which the test checks against an exact model of the
clock and the grid (487.3 ppm: 4 slips in 9000 display frames, the first
at frame 1027 or 1029 against 1026 predicted, both signs).

An onset within a few ns of a frame boundary is a tie, where rounding or
noise decides; DRIFT is then the right reason. A rational rate on an
exact grid makes ties periodic (24000/1001 on exactly 60 Hz: every 1001
display frames; 500 ppm at 30 fps on 60 Hz: at every slip). The tests
avoid such grids by 10 ppb; a real display is never that exact.

## Late decodes and outages

The decision for each display frame is in "Decisions: frames".

The decoder learns the due frame before it decodes, so a random-access
decoder skips a stalled frame as soon as it is older than due (one
DECODE_LATE repeat whatever the stall), and a GOP decoder waits for its
keyframe, then seeks to the next keyframe when that is shorter (core test:
stalls of 1, 3 and 20 frames at GOP 1 and 10).

A decoder failure ends the movie only after the frames decoded before it
are shown: they are good frames.

### Recovery after a decoder outage

The decode thread runs as the idle callback of a ysp_rt pump. When the
callback says there is no more to do, the pump blocks until a message
arrives. `yvid_update()` sends one only when the decode thread marked
itself idle. A decoder that returns `YVID_PENDING` means "call again
later", so after `YVID_PENDING` the decode thread marks itself idle, and
the next `yvid_update()` wakes it. The decoder is asked again once a
display frame. Without the mark nothing wakes the thread until a seek
posts a message. The built-in backends (Media Foundation, AVFoundation,
FFmpeg, pl_mpeg, the frame sequence) never return `YVID_PENDING`, so only
a custom decoder meets this. In inline mode `yvid_update()` steps the
decoder on every display frame.

The catch-up rule:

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

The threaded test, with a scripted decoder at 250 frames per second on a
250 Hz display, `YVID_PENDING` from frame 40 (Windows, MSVC and MinGW
gcc; WSL gcc and ThreadSanitizer):

| Case | Result |
|---|---|
| Deterministic: outage from frame 40 until display frame 120, the frame thread waiting for the decode thread to settle after each update | the due frame (121) on display frame 121; 81 frames DROPPED with DECODE_LATE, 81 display frames REPEATED; a new frame on every display frame after |
| Real time: outage of 300 ms from frame 40, then a seek at display frame 200 | the first frame 1 or 2 display frames after the stall; after the stall 100; shown 359 to 368 of 400 |

The real-time case checks the recovery against a loose bound, 50 display
frames, for a loaded CI runner. The deterministic case checks it exactly.

## The decode thread's free queue

The free queue is single-producer: the frame thread frees slots, the
decode thread takes them. After a decoder returns PENDING, the decode
thread keeps the slot it took for its next decode. A push back onto the
queue would make the decode thread a second producer: ThreadSanitizer
reports "data race ... in yvid__free_push" then, with a 300 ms stall at
frame 40 on the real decode thread.

## Pause, resume and seek

A pause freezes the movie time at the onset of the display frame nearest
the requested time. The frozen frame stays on screen. A resume starts one
display period after the frozen time. A resume at the frozen time would
show that movie time on two display frames, with the pause between them
(core test).

A seek posts the target to the decode thread with a new epoch. Slots of an
older epoch are freed at the head of the ready queue on every update.
Without that, after a seek every slot holds a stale frame and the decoder
has none free (core test).

## Records

One FRAME record per display frame while playing, pushed when its flip
record arrives. `yvid_update()` completes the records of every flip in
`yscr_frame.done` (ysp/screen.h lists each record completed since the
last begin). A frame filled by hand with only `last` still works: a
pending record older than `last` is then completed as ESTIMATED.
`yvid_flip_done()` from `yscr_on_flip()` gives every flip too. The
core test holds one flip record back a frame and delivers it in `done`
ahead of the newer one: the frame keeps its own onset and is not
ESTIMATED. The record's word 9 is the display frame index, the word
YSCR_EV_FLIP carries.

## Seeks and annotations

A seek anchors the movie base with `ytl_skip()`: the annotations it
passes over are marked SKIPPED and never fire, and the one at the target
fires on the frame that shows it. The SEEK record's word 9 counts the
skipped annotations, and `info.skipped` sums them. An anchor instead of
the skip would fire every annotation that a forward seek passes over,
late, on one display frame. In manual mode a jump skips the same way; a
step to the next frame fires the annotations up to that frame's time, as
playing would. Core test: a seek from frame 25 to 133 skips 108
annotations (the record equals the count of SKIPPED events) and no
annotation fires more than a period from its time; in manual mode the
jump from frame 2 to 150 skips the 147 between them and fires only 150's.
A loop wrap still uses an anchor: it rewinds, so the annotations fire
again in the next cycle.

The timeline's lead comes from `ytl_lead()`.

## Base rates

The due frame is the largest i with t(i) at or before `ytl_window()`, the
base time at RT onset + L. L is RT ns, so the due frame comes from the
base time at RT onset + L, not from the base time at the onset plus L.
Thus a video frame lands where an annotation at its time lands, at any
rate (ysp/timeline.h's `ytl_rate`, `ytl_get_rate`, `ytl_rt_time`,
`ytl_window`). The other places where the rate counts:

| Place | At rate num/den |
|---|---|
| The loop wrap's RT time | `ytl_rt_time()` of t(N) |
| A resume | the frozen time plus one display period times num/den |
| The record's `due` | `ytl_rt_time()` of the frame's time |
| The nominal schedule (slips) | the advance per vblank and the lead in base ns; it starts again at a change of rate, so a change is not a slip |
| The cadence | R against r x num/den, again at each change; a `YVID_EV_RATE` record (num, den, the multiple, display frames per frame, whether strict_cadence refuses it) |
| strict_cadence | a rate whose cadence judders holds the frame on screen and makes yvid_update() return YVID_ERR_REFUSED until the rate gives a multiple again or the movie closes. A seek alone does not clear it: it lands and holds again |
| A soundtrack | refused ("Soundtrack") |

At 23.976 fps at rate 1/2 on 60 Hz a frame takes 5.005 display frames:
CADENCE repeats, no DRIFT. A loop of 23.976 at 1/2 wraps on the rate's
grid, and the movie time across each wrap is exact to 2 ns (core test,
20 cycles).

## Frame sequence and the index

The frame sequence is as in the design (section 3.3), with XXH64 in place
of CRC-32 for the header, the frames and the index. One hash function
serves the container, the .yspvi index and the run-time check. XXH64
costs 0.6 to 0.7 ms a 1080p I420 frame on the decode thread with
byte-by-byte loads ("Measurements").

MSVC compiles the byte-by-byte 64-bit load as eight loads, which the pack
reader found first (docs/pack.md, "Decisions: the container and the
reader"). So under `_MSC_VER` the loads are `memcpy`: `yvid_xxh64()` on 1 GiB in memory runs at 11.87 and 14.11 GB/s
against 5.93 and 6.32 GB/s with byte loads (medians of 9, two interleaved
rounds, the measurement lock, MSVC 19.44 `/O2`); MinGW gcc 16.1 `-O2`
runs at 13.04 to 13.64 GB/s with either code. The hashes are the same
(the test's published vectors). The writer reserves the index at create
when `max_frames` is set, so writing allocates nothing per frame.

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
  frame it got. Without it the index maker refuses every clip ("the first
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

An `IMFSourceReader` in synchronous mode, made in `yvid_open()` and used
on the decode thread. It reads MP4 with one H.264 or HEVC Main video
track and gives NV12, which goes into the existing hash and then to the
planar upload. Nothing is linked: `mfplat.dll`, `mfreadwrite.dll` and,
for DXVA, `d3d11.dll` and `dxgi.dll` are loaded at run time, and the
GUIDs are local copies. `tests/compile/video_com.cpp` checks every GUID,
the `MFVideoArea` layout and the IStream table against the Windows SDK on
MSVC and MinGW.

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

### What Media Foundation does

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

## AVFoundation

On macOS an MP4 file opens through `YVID_BACKEND_AVF`. It uses the same
canonical form, the same index and the same checks as Media Foundation,
and one index serves both platforms. AVAssetReader demuxes, and
VideoToolbox decodes each sample in a `VTDecompressionSession`,
synchronously, on the decode thread. Nothing is linked and no Apple
header is included; the choices and their reasons are in "Decisions:
macOS". The machine is the Mac mini. Other builds and measurements ran
on the same machine during the functional runs of this section, so it
gives no timing; the timing is in [AVFoundation: decode thread, open,
seek](#avfoundation-decode-thread-open-seek-m1-m3-m4), run on a quiet
machine.

### What AVFoundation and VideoToolbox do

| Finding | Seen on | Change |
|---|---|---|
| AVAssetReader sends buffers that hold no sample, at the start and at the end | every clip | Skipped |
| VideoToolbox decodes HEVC Main 10 into the 8-bit NV12 asked for, with no error | `r_10bit.mp4` | Refused by the `hvcC` record's profile, chroma format and bit depths, and by `BitsPerComponent` |
| A damaged byte in the media data: VideoToolbox refuses the frame (a decode status, no image). Media Foundation conceals it, and the hash flags it | the test's damaged copy | The movie ends with `YVID_ERR_DECODER` after the 164 good frames before it, and the message keeps VideoToolbox's status (-12909). The test accepts either outcome on AVF |
| The software HEVC decoder pads 1280-pixel rows to 1536 bytes | `c_hevc.mp4`, OFF | The planes are lent with the buffer's bytes per row |
| Hardware and software decoders give the same bytes, and the index's, on every frame | `c_720p30`, `c_23976`, `c_hevc`, `c_crop`, `c_1080p60` | One index for both decoders. A decoder that differs is a hash mismatch |
| ThreadSanitizer: during `yvid_open()` the frame thread read a `yvid_reader` (the index's check of the file's size and ends) while the resource loader read it on its queue | the reader case on `c_1080p60` | The check runs before the backend opens, for every backend |
| A shared resource-loader URL for every movie does not mix them: a damaged copy opened after the intact one under the same URL decoded its own bytes | the test | One URL for every movie |
| VideoToolbox's encoder keys frames by duration as well as count: `c_23976` came out with GOP 23, and `r_vfr` and `r_ts1000` failed the GOP check before the rate check | the clip tool | The tool forces each keyframe by sample count |

### Byte sources

A path is a file URL made from the path's UTF-8 bytes. Memory and a
`yvid_reader` go through a URL of this header's scheme and an
`AVAssetResourceLoader` delegate that answers 1 MB a request on its own
serial queue ("Decisions: macOS"). On `c_1080p60` (11.0 MB) through a
reader, AVFoundation asks for bytes after offset 0 (3 requests at open,
15.7 MB read by a seek and 60 frames more); on `c_720p30` (2.6 MB) it
asked for offset 0 only. So the test reads the larger clip through a
reader, and a loader that ignores the offset fails there.

A truncated file (half, and all but the last 64 KB) is refused by the
index maker ("AVAssetReader failed ... Invalid sample cursor" at frames
136 and 271), and the whole file's index refuses the short file at open.

The header has no fuzz target for this backend. AVFoundation and
CoreMedia parse the file; the header parses only the `avcC` record (the
SPS parser, which the Media Foundation path already feeds from the file)
and reads the `hvcC` record's first 19 bytes after a length check.

### Test clips without ffmpeg

`tests/media/make_video_clips_mac.sh OUTDIR [--long | --av]` builds
`make_video_clips_mac.m` (VideoToolbox encodes, AVAssetWriter writes the
samples as they are) and makes the clips of `make_video_clips.sh` under the
same names, with the 16 bars. Not made, because VideoToolbox does not encode
them: `r_444`, `r_interlace`, `r_mpeg4` and the `.nv12` references of
ffmpeg's decoder. `r_jpeg.mov` (Motion JPEG) stands in for a codec that is
not H.264 or HEVC, and `r_10bit` is HEVC Main 10. The test skips a clip that
is not there, by name.

### The GPU path on macOS

A movie on macOS uploads its NV12 planes. The GPU path (an IOSurface from
VideoToolbox into ANGLE's Metal backend) is not built. The core test on
macOS uploads to the simulated display's renderer, which records each
upload byte for byte: tests/adapt/gfx_headless.h loads `libEGL.so.1`, so
ANGLE's offscreen context is not wired on macOS.

## Linux

`YVID_FFMPEG` on Linux gives `YVID_BACKEND_FFMPEG`: the same MP4 files, the
same refusals and the same index as Media Foundation. Frame sequences and
MPEG-1 need no Linux code in the header. The machine is the Linux
desktop; its numbers are software records against the kernel's vblank
times and against `ysp/audio.h`'s fit of the device clock, so no timing
tier comes from them.

### FFmpeg

Each choice has its measurement ("Decisions: Linux"). The options that
measured no better are not in the header.

**Link or load.** `libavcodec.so.59` on Debian 12 pulls in 96 other
libraries, `libavformat.so.59` 134. Linking charges every program 15 ms
and 24 MB at start, also a program that shows only gratings ("Linux:
link or load" in "Measurements"). Loading charges only the first MP4
open, which has room for it (M3). The libraries start no thread when they
load (1 task after `dlopen()`). A linked program also does not start on a
machine without FFmpeg, where the same program with loading plays frame
sequences and MPEG-1 and names the library when an MP4 opens
(`test_video_ffmpeg_missing`). Other major versions are refused by their
version numbers, because the structs' layouts differ.

**License.** The header holds no FFmpeg code, and this project stays MIT-0.
`avcodec_license()` is in the describe line: Debian's build says "GPL version 2 or
later", because it is configured with `--enable-gpl`. What the rig's installed
library requires is the rig's to meet. Nothing is linked, so a program can run on
an LGPL build by swapping the library of the same major. This is a design note,
not legal advice.

**Slice threads.** A separate benchmark (scratch, ABBA, the same clips)
gave slice threads at 4 threads 56 to 65 fps on the 1080p30 clip, against
55 to 56 fps with one thread and 204 to 218 fps with 4 frame threads.
These clips have one slice a frame, as x264 gives by default, so slice
threads have nothing to share. Slice threads are not an option in the
header.

**HEVC.** It costs no code beyond the codec's id ("Measurements").

**The decoder's names on other platforms.** `hw_decode`'s parameter row
lists `vaapi=4` (3 is `videotoolbox`). Media Foundation and AVFoundation
refuse `YVID_HW_VAAPI` by name (`YVID_ERR_REFUSED` at open,
`YVID_ERR_ARG` in the index maker), and FFmpeg refuses DXVA and
VIDEOTOOLBOX the same way. On Windows and macOS the backend is under
`#if`, and AUTO, the refusals and the index maker keep their code paths.

### Threads and SCHED_FIFO

A thread inherits its creator's policy, and `yvid_open()` usually runs on
an elevated frame thread (`ysp/screen.h`, THREADS). `avcodec_open2()`
starts libavcodec's pool, so `yvid__ff_open_ex()` runs the open on a
short-lived thread with explicit SCHED_OTHER attributes, and gives up
rather than fall back to an inherited policy. The first frame of a VAAPI
open decodes there too: lavc makes the hardware's decoder at the first
packet, so any driver thread starts then. `test_ff_policy` opens from a
SCHED_FIFO thread, reads every thread's policy from the kernel before
anything decodes, closes at once if a thread inherited, and otherwise
decodes and seeks and reads them again. A build that inherits fails
this test before its first decode, so no run had a SCHED_FIFO pool
decode under load. During a `video_play --elevate`
run, `ps -L`: the frame thread and Mesa's GL threads (made by
`yscr_open()`, as `ysp/screen.h` says) are FIFO 1; the 4 FFmpeg workers
and the decode thread are SCHED_OTHER. Threads do inherit the opener's
CPU mask (measured: every thread on CPU 2 after a pin before the open),
so pin the frame thread after `yvid_open()`.

ThreadSanitizer cannot check the handover from FFmpeg to `yvid__ff_copy`.
FFmpeg's libraries are not instrumented, so TSan cannot see their
atomics, and it reports each frame buffer they hand over as a race, in
`av_buffer_unref`, `av_frame_unref` and `yvid__ff_copy`. With those
frames suppressed (`called_from_lib` for FFmpeg's libraries, libva and
the Intel driver, and those three functions), the test passes with one
report: a double lock of a mutex in Intel's `libigdgmm.so.12`, which is
not this project's. So the run checks ysp's own threads against each
other.

### What checks the bytes

The test clips' reference frames come from ffmpeg's decoder. For this
backend that check is not independent: it is the same library. The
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

What these do not show: that an index made by Media Foundation matches
here. No such index was on the Linux desktop, and its clips come from its
own ffmpeg. The design wants equal bytes (H.264 and HEVC decoding are
exact by the standards, the same NV12 hash), and a first Windows-made
pack is the check. They also do not show conformance on streams x264 and
x265 did not make.

`tests/media/make_video_clips.sh` uses the `rotate` tag on the stream
where ffmpeg has no `-display_rotation` (ffmpeg 5.1 on Debian 12).

## Upload and conversion

The planes go up as they are. A YUV movie's slot holds its NV12 or I420
planes, tight (1.5 bytes a pixel instead of 4); the decode thread copies
a decoder's borrowed planes into it (Media Foundation's have a padded
pitch, and its buffer is the decoder's again at the next call); the frame
thread uploads them with `ygfx_texture_update_planes()` into a
`YGFX_NV12` or `YGFX_I420` texture whose encoding is the canonical form's
matrix, range and siting (and `desc.chroma` as `chroma_nearest`).
ysp/gfx.h's video program converts. light CODES passes the codes through
as device values (`YGFX_TRC_DEVICE`, `YGFX_PRIM_DEVICE`); light EOTF
(and AUTO under a calibration) gives the stated transfer and primaries,
so the movie is shown in linear light through the calibration. gfx.md
has the shader's accuracy: at 1:1 its chroma weights at the stated siting
equal the ones below exactly, and the pixel tests are within 3.1e-7.
M1 and M2 ("Measurements") decided for the planes ("Decisions").

The CPU conversion stays as `yvid_yuv_to_rgba()`, a public tool function
(tests, export). It converts I420 and NV12 to RGBA8 with the canonical
matrix and range. Chroma is brought to 4:4:4 by weights in sixteenths
for the stated siting (left: co-sited across, between rows down;
center: between both), or replicated (`YVID_CHROMA_NEAREST`). The
conversion is within 1 code of the same weights and matrix in double,
over every matrix, range, siting and both formats (core test).

The conversion runs in two plain loops per row, a chroma pass and a
matrix pass, so that a compiler can vectorize them; `yvid_yuv_rows_bytes()`
gives the scratch size the two passes need. An A/B in one process
at 1080p: MSVC 19.44 /O2 6.80 ms (one pass) against 7.03 ms (two passes),
the same bytes; gcc 11 -O3 in WSL2 11.2 ms against 6.7 ms. Kept the two
passes.

## GPU path

`YVID_PATH_GPU`: DXVA decodes on the screen's own D3D11 device;
the decode thread copies each kept frame on the GPU into one of the
movie's own NV12 textures; ysp/gfx.h imports each texture once at open,
and the frame thread rebinds the stimulus to the due one. No readback, no
upload, no slot memory. The screen's device comes from ysp/screen.h's
`desc.d3d11_video`. The decoder's own surfaces are not imported and
drawn. Findings:

| Finding | Seen on | Change |
|---|---|---|
| `MF_SA_D3D11_BINDFLAGS` on the reader's attributes is ignored: the surfaces came with bind flags 0x600 (DECODER, VIDEO_ENCODER), so they cannot be sampled | c_720p30, the import refused ("no SHADER_RESOURCE") | `MF_SOURCE_READER_D3D11_BIND_FLAGS` at reader creation. It works, but see the next row |
| Holding decoder surfaces for decode-ahead stalls the decoder: with ahead 6 (8 slots held) ReadSample never returned | every clip | No decoder surface is held. One `CopySubresourceRegion` a frame into the movie's own textures, and the sample is released at once. The decoder keeps its pool |
| The copy and the draw are on one immediate context (the screen's, with multithread protection on) | design | The context orders them; no fence and no keyed mutex. The slot on screen is not a copy target until another slot replaces it |
| The frame never reaches the CPU | design | The timestamps are checked; the frame hashes are not, and describe() says so |

Checked on hardware with `examples/video/check.c`: each movie drawn
through UPLOAD and through the GPU path, frame by frame in manual mode,
each read back with `ygfx_read_scene()`. At 1280 x 720, 1920 x 1080
(coded 1088) at 30 and 60 fps, 40 frames each with jumps across GOPs:
every frame shows its own index in the bars, and the two paths give the
same value at every pixel (worst difference 0).

`YVID_PATH_SHARED` (a second device and a shared texture) is not built:
the GPU path covers the case it was planned for. ysp/gfx.h's import test
proved the keyed-mutex variants if a renderer ever needs it.

M7 ("Measurements") weighs it against UPLOAD: 20 to 50 % less process
CPU at 1080p and close frame-thread means, but a longer draw and flip
tail; dropped frames did not separate the two. UPLOAD stays the default;
`gpu_path` is the knob.

## Inline on the virtual clock

On ysp/rt.h's virtual clock the frame loop never waits: each flip jumps
the clock a period. A decode thread on real time falls behind there, a
different count each run (`video_play --sim` showed 6 frames of 60 and
dropped 54; its I420 clip showed 9 of 20 in one run and 10 in the next).
So on the virtual clock a movie decodes inline, as with
`desc.inline_decode`, and every run shows the same frames. The real
clock does not change this. A decode thread that cannot start (wasm
without `-pthread`) also falls back to inline decode, and describe() says
so.

## Soundtrack

Movie sound goes on the same path as every other sound: the soundtrack
is a `yau_wav` whose stream is a voice, placed, recorded and confirmed
like any sound. It does not take ysp/audio.h's one source slot.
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
  origin. A target between two vblanks would put a constant offset of up
  to half a display period between picture and sound ("Decisions").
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

On ysp_audio's scripted device on the same virtual clock as the display,
the start is on the target's frame, the first video frame within 1 us of
it, and the movie time is within 10.4 us (half a sample) of the audio at
+37 and -400 ppm of device drift (core test).

## The soundtrack through audio.h's public API

`ysp-vis` compiles ysp/video.h's implementation beside ysp/audio.h's
declarations only, and calls audio.h through the table of `ysp.audio` or
`ysp_audio` ([bindings.md](bindings.md#sharing-one-implementation-across-modules)).
So the soundtrack's close (`yvid__snd_close`) sleeps with this header's
own clock, `YVID__NOW()`, and a sleep of its own, `YVID__SLEEP_UNTIL()`:
`yrt_sleep_until()`, and on a browser's main thread `emscripten_sleep()`,
as audio.h's own waits there. A blocking sleep on that thread would stop
the device callbacks that end the stream. audio.h's private macros
(`YAU__NOW`, `YAU__SLEEP_UNTIL`) are not available in that build. Both are
test seams: `tests/adapt/video_test.c` puts them on its virtual clock. No
other private name of another header is in ysp/video.h, ysp/gfx.h or
ysp/screen.h (a search for `y<x>__` and `Y<X>__` names of other
prefixes, and for fields that end in `_`).

## Open, finish and close; messages

The header follows the repository conventions (README.md, Conventions):

- **The writer opens, finishes and closes.** `yvid_seq_open()` takes a
  desc and opens a file. Writing the index and the header can fail on a
  full disk, but a close must return `void` and be safe twice. So the
  writing is in `yvid_seq_finish()`, which returns 0 or a negative code,
  and `yvid_seq_close()` only releases. A writer not finished is finished
  by close, so a program that forgets finish does not lose its frames;
  its outcome is in `yvid_seq_error()`. The file is complete only after a
  finish that returned 0.
- **`yvid_probe()` returns an `int`.** It is a call without a handle
  that can fail for several reasons (`YVID_ERR_IO`, `YVID_ERR_FORMAT`,
  `YVID_ERR_REFUSED`), and `bool` is for open and predicates. The message
  stays in the caller's buffer.
- **Every failing call on a movie or a writer writes its message.** The
  controls, `yvid_update()`, `yvid_follow()`, `yvid_soundtrack()`,
  `yvid_follow_audio()`, `yvid_seq_write()` and `yvid_seq_finish()` run
  inside a wrapper, as in ysp/screen.h: a specific message stays, a call
  that wrote none gets "ysp_video: <call>: <code's text>", and a success
  puts the last failure's message back. The decode thread keeps its own
  message (`dt_error`), which `yvid_update()` copies on the frame thread,
  so no call races on `yvid_error()`.
- **Times.** Every time is `int64_t` ns, and the parameters say so in
  their names (`t_ns`, `movie_ns`, `resume_at_ns`, `m_ns`, `period_ns`).
  The read-only fields (`yvid_info.duration`, the record's times) keep
  their names. `yvid_out.pts` is in the stream's own units
  (`timescale`), not ns.

## UTF-8 paths and error codes

Every path is UTF-8 on every platform, and the handle keeps the last
failure's code beyond its message ("Decisions: paths and errors").

The open's codes: `ARG` for a bad desc field, `CLOSED` for a timeline
that is not open, `NOT_IMPLEMENTED` for what is not built (the SHARED GPU
path, Media Foundation without it, MPEG-1 without pl_mpeg), `FULL` for
memory, `REFUSED` for a GPU path or light that cannot be had and a strict
cadence that does not fit, `FORMAT` for a file not in the canonical form
or an index that does not belong to it, `DECODER` for the decoder's own
failure, and the backend's code otherwise. The pack tool passes UTF-8
(`pack/pack_tool.c` converts with `CP_UTF8`).

### 32-bit Windows

x86 MSVC has no `_InterlockedExchange64` or `_InterlockedIncrement64`,
which `yvid__st64` and `yvid__inc64` use on x64. On `_M_IX86` a
`_InterlockedCompareExchange64` loop (cmpxchg8b) does both. The COM table
is `STDMETHODCALLTYPE` throughout, and `tests/compile/video_com.cpp`
passes on x86 (GUIDs, `MFVideoArea` and the IStream table against the
SDK). On ARM64 MSVC `yvid__ld32` and `yvid__st32` are a volatile access
and a compiler barrier only (ysp/audio.h uses `__ldar32` and `__stlr32`
there); no ARM64 toolchain has built it.

## The parameter table

Every ysp parameter table has one row shape: `name`, `type`, `min`,
`max`, `def`, `unit`, `doc`, `values` ([conventions.md](conventions.md),
"Parameter tables"; gap G6 of [experiment_format.md](experiment_format.md)).
`yvid_params()` returns `yscr_param`. `light` (`auto=0,codes=1,eotf=2`),
`gpu_path` (`auto=0,upload=1,shared=2,gpu=3`; SHARED is not built),
`hw_decode` (`auto=0,off=1,dxva=2,videotoolbox=3,vaapi=4`) and `chroma`
(`sited=0,nearest=1`) list their C enums. The other rows have NULL. The
defaults are those of an open with `ahead` 0: `info.ahead` (6),
`info.lead` (0.5), and `preroll` what an ASAP start waits for (ahead);
the others are 0 or AUTO.

## What the other headers give

| Header | What ysp/video.h uses | For |
|---|---|---|
| ysp/screen.h | `yscr_native()`: the D3D11 device and context, the EGL display, the adapter LUID | The DXVA device takes the LUID, the GPU path the device |
| ysp/screen.h | `desc.d3d11_video`: a D3D11 device with VIDEO_SUPPORT and multithread protection | The GPU path. ysp/video.h reads the device's creation flags and its multithread protection itself |
| ysp/screen.h | Each completed flip record in `yscr_frame` (`done`, `n_done`, `done_lost`) | The FRAME records |
| ysp/gfx.h | Planar `YGFX_NV12` and `YGFX_I420` with an encoding, converted by its video program | The upload ("Upload and conversion") |
| ysp/gfx.h | `ygfx_texture_import()`, `ygfx_texture_rebind()`, per-plane update, `ygfx_features()` | The planes' update, and import and rebind on the GPU path |
| ysp/gfx.h | `ygfx_screen(g)` and `ygfx_calibrated(g)` | Light |
| ysp/audio.h | A streaming voice and a WAV reader (`yau_stream`, `yau_wav`) | The soundtrack |
| ysp/audio.h | A soundtrack start confirmed like any onset: ONSET is confirmed (tier 2 on its conditions) | The soundtrack's records |
| ysp/timeline.h | `ytl_skip(tl, base, rt, bt)` | Seeks and manual jumps |
| ysp/timeline.h | `ytl_lead(tl)` | The lead |
| ysp/timeline.h | Exact base rates: `ytl_rate()`, `ytl_get_rate()`, `ytl_rt_time()`, `ytl_window()` | "Base rates" |

## Bindings

`ysp/video.h` is compiled into `ysp-vis` with `ysp/screen.h` and
`ysp/gfx.h` (Python `ysp.video`, MEX `ysp_video`;
[bindings.md](bindings.md#display-stimuli-movies-ysp-vis)). Its calls to
`ysp/audio.h` and `ysp/timeline.h` go through the tables of `ysp.audio` and
`ysp.timeline` (`ysp_audio`, `ysp_timeline`), so a movie's soundtrack is
the experiment's audio device and its clock a timeline built in the host.
The bindings run on Windows and macOS arm64. MPEG-1 is in: pl_mpeg
c871f2b, fetched and checked by SHA-256 (`tools/vendor_vis.py --pl-mpeg`);
Media Foundation is loaded at run time, as the header does.

Enums: one spelling each ([bindings.md](bindings.md#one-way-enums)).
Python takes and gives the members of `ysp.video`'s classes (`Light`,
`Chroma`, `Backend`, `HwDecode`, `FrameFormat`, `Codec`, `Matrix`,
`Range`, `Transfer`, `Primaries`, `Siting`, `Compression`; in results
`RecordKind` and `SoundAction`), `ysp.gfx.Align` and `ysp.input.Tier`;
MEX takes and gives the lower-case names. `seek(resume, paused=True)`
takes the place of a string `'paused'` in Python; MEX keeps `'paused'` as
the one name `resume` takes. A FRAME record's `decision`, `why`, `path`,
`tier` and `flags` stay numbers in both hosts (`Decision`, `Why`, `Path`,
`FrameFlag`; MEX `ysp_video('constants')`).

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

### Errors and paths

- A failed `Movie()` raises by `mv.error_code` (`NotFoundError`,
  `FormatError`, ...; MEX `ysp_video:not_found`, `:format`, ...). The
  binding does not check for a missing file itself: `yvid_probe()` and
  `yvid_open()` give `YVID_ERR_NOT_FOUND`.
- Paths are UTF-8: Python passes `str`, `bytes` and `os.PathLike` through
  `PyUnicode_FSConverter`, MATLAB's char converts from UTF-16, Octave's
  char bytes go as they are. The binding reads an index named by path
  (with `data=`) through `_wfopen_s` too.
- Octave 10.1's own `fopen`, `copyfile`, `rmdir` and `system()` fail on a
  folder named with U+6620 and U+1F3AC (its `mkdir` works, and so does
  `fopen` on a folder named U+03A9 alone), so in Octave the MEX test puts
  only the binding's files in that folder.

## Decisions

Options measured and kept or reversed, and choices made without a
measurement ("Not measured" and the reason). Each row links the section
with the prose. "Windows laptop", "Mac mini" and "Linux desktop" are the
machines of the intro.

### Decisions: design

| Option | Measured | Decision |
|---|---|---|
| Judder allowed by default | Not measured: a design choice, as in Psychtoolbox's default movie mode | The frame due at each onset is shown; repeats and drops follow the cadence. A showing beyond floor(R/r) is REPEATED with reason CADENCE, and a frame the refresh cannot show is DROPPED with reason CADENCE. No tier penalty. `desc.strict_cadence` restores the refusal |
| One lead for video and annotations | Not measured: a design choice | The due rule is ysp/timeline.h's QUANTIZATION rule with the movie base's lead. With a timeline, its lead is used and a different `desc.lead` is refused |
| The movie clock read from the timeline, not written into it | Not measured: a design choice. Exact base rates then needed one change here, the lead in RT ns ([Base rates](#base-rates)) | With `desc.timeline` and `desc.base`, `movie_time(onset)` is `ytl_base_time()`. play, pause, seek and loop anchor, pause and rewind the base |
| The design's other recommendations | Not measured: design choices | No second display-locked clock; 10-bit refused; the timestamp checked on every frame and the hash on CPU paths; pl_mpeg fetched and pinned; QOI in the header; manual mode for frame-index control |

### Decisions: frames

j is the frame on screen, i the due frame, e the nominal due frame. The
six case rows are the scheduler's decision for each display frame.

| Option | Measured | Decision |
|---|---|---|
| Never early: the due frame only once its time has passed (`YVID_LEAD_NONE`) | Core test, a scripted display on ysp/rt.h's virtual clock, under 2 us of onset noise, 30 fps on 60 Hz: 26 to 39 of 700 display frames misplaced; lead 0.5 placed every frame (core test, [The due rule and frame times](#the-due-rule-and-frame-times)) | Lead 0.5, the timeline's rule |
| A slip as a change in the offset between the due and the nominal frame, without a restart | Core test, a scripted display on ysp/rt.h's virtual clock: after the first slip the offset alternates 0, 1, 0, 1, so every frame looked like a slip; with a restart at each slip, 4 slips in 9000 display frames at 487.3 ppm, as the exact model predicts ([Cadence and slips](#cadence-and-slips)) | Restart the nominal schedule at each slip |
| Case i = j = e | Not measured: the rule follows from the due rule and the cadence | REPEATED j; reason DUE at a multiple, CADENCE beyond floor(R/r) |
| Case i = j, i != e | Not measured: the rule follows from the nominal schedule | REPEATED j; reason DRIFT |
| Case i > j, i ready | Not measured: the rule follows from the due rule | SHOWN i; reason DUE; DRIFT when the slip has no drop; SEEK, LOOP, MANUAL after those |
| Case i > j, i not ready, a frame in (j, i) ready | Not measured: the rule follows from the due rule | SHOWN that frame; reason DECODE_LATE |
| Case i > j, nothing ready | Not measured: the rule follows from the due rule | REPEATED j; reason DECODE_LATE |
| Frames j+1 .. shown-1 | Not measured: the reasons follow from the cause of each drop | DROPPED; DECODE_LATE for those due before they were ready; DISPLAY_LATE when the vblank count jumped; DRIFT for a slip; CADENCE when the nominal schedule drops them too |
| A resume at the frozen time | Core test, a scripted display on ysp/rt.h's virtual clock: the frozen movie time showed on two display frames, with the pause between them ([Pause, resume and seek](#pause-resume-and-seek)) | A resume starts one display period after the frozen time |
| Stale slots kept after a seek | Core test, a scripted display on ysp/rt.h's virtual clock: after a seek every slot held a stale frame and the decoder had none free ([Pause, resume and seek](#pause-resume-and-seek)) | Slots of an older epoch are freed at the head of the ready queue on every update |
| After `YVID_PENDING`, wait for a message without the idle mark | Threaded test, the Windows laptop (MSVC and MinGW gcc) and CI's macOS runner: a 300 ms outage from frame 40, then a seek at display frame 200: 0 frames after the stall, 239 of 400 shown; with the mark: 359 to 368 of 400. Deterministic case: no frame after display frame 40 against the due frame on display frame 121 ([Recovery after a decoder outage](#recovery-after-a-decoder-outage)) | The decode thread marks itself idle after `YVID_PENDING`, and the next `yvid_update()` wakes it |
| The slot of a PENDING decode pushed back onto the free queue | The Windows laptop, gcc 11.4 in WSL2 under ThreadSanitizer, a 300 ms stall at frame 40 on the real decode thread: "data race ... in yvid__free_push" ([The decode thread's free queue](#the-decode-threads-free-queue)) | The decode thread keeps that slot for its next decode |
| A decode thread on real time under ysp/rt.h's virtual clock | The Windows laptop: `video_play --sim` showed 6 of 60 frames and dropped 54, a different count each run ([Inline on the virtual clock](#inline-on-the-virtual-clock)) | Inline decode on the virtual clock |

### Decisions: decoding and upload on Windows

| Option | Measured | Decision |
|---|---|---|
| CRC-32 for the frame sequence and the index | XXH64 at 4.3 to 5.3 GB/s, 0.6 to 0.7 ms a 1080p I420 frame; with `memcpy` loads on MSVC 11.87 to 14.11 GB/s against 5.93 to 6.32 for byte loads (MSVC 19.44 /O2, the Windows laptop, [Frame sequence and the index](#frame-sequence-and-the-index)) | XXH64, `memcpy` loads |
| RGBA8 converted on the decode thread (one upload of 4 bytes a pixel) | `yvid_update()` 0.9 to 1.07 ms mean against 0.39 to 0.47 for planar NV12 or I420; RGBA8 with DXVA fell behind at 1080p60 (DECODE_LATE). 1080p, the Windows laptop, a 640 x 360 composed window ([Media Foundation: the frame thread (M2)](#media-foundation-the-frame-thread-m2)). With pl_mpeg, the decode thread spent 6.7 to 7.8 ms a 1080p frame on the conversion against 5.5 ms on the decode, and `yvid_update()` with the RGBA8 upload took 0.52 ms mean at 720p and 0.95 ms at 1080p ([Windows: pl_mpeg, hashes and frame sequences](#windows-pl_mpeg-hashes-and-frame-sequences)) | Planar upload. `yvid_yuv_to_rgba()` stays as a tool |
| The CPU conversion in one pass a row | The Windows laptop, 1080p, an A/B in one process: MSVC 19.44 /O2 6.80 ms against 7.03 ms for two passes; gcc 11 -O3 (WSL2) 11.2 against 6.7 ms ([Upload and conversion](#upload-and-conversion)) | Two passes |
| Media Foundation's hardware decoder MFT that writes system memory | The Windows laptop, 1080p, 2026-10-06: the same process CPU as the software decoder and the same frame-thread cost ([Media Foundation: the frame thread (M2)](#media-foundation-the-frame-thread-m2)) | Deleted |
| Windows AUTO decoder: software | The Windows laptop, 1080p, 2026-10-06: software 29 to 33 ms of process CPU a 1080p frame against 11 to 13 for DXVA; DXVA seeks 4 to 5 times faster, opens about 100 ms slower and spends its readback on the decode thread, which has room for it; the frame thread costs the same with every decoder ([Media Foundation: the frame thread (M2)](#media-foundation-the-frame-thread-m2)) | AUTO is DXVA, else the software decoder |
| `MF_LOW_LATENCY` | The Windows laptop, Microsoft's H.264 decoder on c_720p30: frame 1 got frame 0's time, then 100 ns roundings accumulated ([What Media Foundation does](#what-media-foundation-does)) | Not set |
| GPU path: hold the decoder's own surfaces for decode-ahead | The Windows laptop, DXVA on the Iris Xe, every clip: with ahead 6 (8 surfaces held), ReadSample never returned ([GPU path](#gpu-path)) | One GPU copy a frame into the movie's own textures |
| GPU path as the default | The Windows laptop, 2026-10-06, the 640 x 360 composed window, DXVA, 1080p: 20 to 50 % less process CPU at 1080p, but draw and flip p99 1.5 to 8 ms against 0.9 to 2 ms for UPLOAD; drops did not separate them ([The GPU path (M7)](#the-gpu-path-m7)) | UPLOAD stays the default; `gpu_path` is the knob |
| A second device and a shared texture (`YVID_PATH_SHARED`) | Not measured: the GPU path covers the case | Not built |

### Decisions: soundtrack

| Option | Measured | Decision |
|---|---|---|
| Shared soundtrack start at now + audio lead + one period | Picture and sound off by a constant of up to half a display period, another each run: the first new frame of each start -6.3 to +7.5 ms from its time on the audio clock, every shown frame p1 / p50 / p99 -6.5 / -6.2 / -3.1 ms in one run and -2.4 / +4.5 / +7.5 ms in another; with the start on the next predicted display onset, flips -0.42 to +0.08 ms (p1 to p99) of the audio clock (WASAPI shared, the Windows laptop, [The soundtrack on WASAPI](#the-soundtrack-on-wasapi)) | The start is the first predicted display onset at or after that time |
| A `yvid_port` that takes ysp/audio.h's one source slot | Not measured: movie sound on its own path would not be placed, recorded and confirmed like other sounds ([Soundtrack](#soundtrack)) | Withdrawn. The soundtrack is a `yau_wav` stream, a voice like any sound |
| ysp/audio.h's private clock and sleep macros in the soundtrack's close | Not measured: `ysp-vis` compiles this header beside audio.h's declarations only, so those macros do not exist there ([The soundtrack through audio.h's public API](#the-soundtrack-through-audiohs-public-api)) | This header's own `YVID__NOW()` and `YVID__SLEEP_UNTIL()` |
| The MP4's audio track through an `AVAssetReaderAudioMixOutput` into a `yau_stream` | Not measured: the soundtrack's length and loop checks are in WAV samples, the pack's canonical sound is the WAV, and no measurement asks for a second path. `c_audio.mp4` (AAC beside the video) plays | Not built. As on Windows, the MP4's audio track is ignored, and the soundtrack is a WAV played as a ysp/audio.h stream |

### Decisions: macOS

| Option | Measured | Decision |
|---|---|---|
| macOS: AVAssetReader decodes (NV12 output settings) | The Mac mini, macOS 27.0.1: it does not report which decoder it took or whether it converted ([AVFoundation](#avfoundation)) | AVAssetReader demuxes only (an `AVAssetReaderTrackOutput` with no output settings gives the compressed samples in decode order); VideoToolbox decodes each sample in a `VTDecompressionSession`, synchronously, on the decode thread. The session takes `RequireHardwareAcceleratedVideoDecoder` or `EnableHardwareAcceleratedVideoDecoder` = false, and reports `UsingHardwareAcceleratedVideoDecoder`, so `info.hw` and the describe line say which decoder ran |
| macOS: link the frameworks and include Apple's headers | The Mac mini, macOS 27.0.1, Apple clang 21: CoreVideo's `CVImageBuffer.h` includes ApplicationServices on macOS, and that brings CarbonCore's global `pi`, `Rect` and `Point` into the caller's translation unit; the core test failed `-Wshadow` on its own local `pi` | Load at run time: AVFoundation, CoreMedia, CoreVideo, VideoToolbox, CoreFoundation, libobjc and libdispatch with `dlopen()`, as Media Foundation's DLLs on Windows. Copies of the types and constants; `tests/compile/video_avf.cpp` checks every copied layout and constant against the SDK at compile time, and every looked-up symbol against the SDK's own at run time; CMake links the frameworks to that check only. CoreMedia packs `CMTime`, `CMTimeRange` and the callback record to 4 bytes; the copies use the same pragma. The dispatch queue is a plain pointer: with `dispatch.h`, an implementation unit compiled as Objective-C with ARC failed (queues are ARC objects there); with the queue as a plain pointer it builds as C, C++, Objective-C and Objective-C with ARC |
| macOS: answer the resource loader's first request whole | The Mac mini, macOS 27.0.1: AVFoundation reads URLs only, and the first request asks for all data to the end of the resource. A 280 MB clip (`m_1080p30.mp4`) through a reader: 44 MB read at open in 1 MB answers, 52 MB after 60 frames, 83 MB after a seek to frame 1500 and 60 more frames, against the whole file at open ([Byte sources](#byte-sources)) | 1 MB a request, cancellation checked between chunks. A path is a file URL; memory and a reader use a URL of this header's scheme and an `AVAssetResourceLoader` delegate, a class made at run time, that answers on its own serial queue |
| macOS: a resource-loader URL per open | Not needed: a damaged copy opened after the intact one under the same URL decoded its own bytes ([What AVFoundation and VideoToolbox do](#what-avfoundation-and-videotoolbox-do)) | One URL for every movie; no URL per open |
| macOS AUTO decoder: software | Software 20 to 24 ms mean, 38 to 52 ms p99 a 1080p frame, against 3.6 / 6.7 ms for hardware (the M2 Mac mini on AC, [AVFoundation: decode thread, open, seek](#avfoundation-decode-thread-open-seek-m1-m3-m4)) | AUTO is the hardware decoder, else software. `YVID_HW_VIDEOTOOLBOX` requires the hardware decoder; OFF is the software decoder. DXVA on macOS and VIDEOTOOLBOX on Windows are `YVID_ERR_REFUSED`: AUTO and OFF mean the same on both platforms, so a definition that uses them runs on both, and one that names a platform's decoder fails by name on the other |
| macOS: an implementation unit compiled as Objective-C | Not measured: it needs `-x objective-c` (Objective-C++ for a C++ program), an OBJC language in CMake and a change in every binding build; no header in the collection has that precedent: ysp/screen.h reaches Cocoa through SDL3, ysp/rt.h calls Mach's C functions, and ysp/serial.h declined IOKit. CLAUDE.md requires C99 and C++ for every header | The Objective-C runtime from C: `objc_msgSend` cast to each method's exact prototype, 31 selectors on 4 classes, looked up once. `preferredTransform` returns a 48-byte struct, which x86_64 returns through `objc_msgSend_stret` (compiled for x86_64, not run) |
| macOS: seek in the asset reader | Not measured: an asset reader cannot seek | A new reader whose time range starts half a frame after the keyframe's time; the reader starts at the sync sample at or before that time; then forward to the keyframe. A reader that starts after the keyframe is an error, not a landing on another frame |
| macOS: a pixel format other than the stream's range | The Mac mini, macOS 27.0.1, every test clip: VideoToolbox converts to the format asked for; asked for the stream's own range, it converts nothing. The bars' luma codes are 16 and 235 on every clip; a conversion gives 0 and 255 | 420v, or 420f when the stream states full range. The test checks the bars' luma, because a conversion would also go into an index made the same way |
| macOS: color from the SPS only | Not measured: CoreMedia states HEVC's color, which the header's SPS parser cannot read (H.264 only) | CoreMedia's format description (from the `colr` box), and for H.264 also the SPS. Both stated and different is refused. An HEVC index on macOS needs no color in its desc; on Windows it does |
| macOS: host time from AVFoundation | Not measured: the backend needs media time only | The samples' presentation times in the track's timescale (`out.pts`, `stream.timescale`). No host time is read, so `yrt_now_ns()` on `mach_absolute_time()` does not touch this backend |

### Decisions: Linux

| Option | Measured | Decision |
|---|---|---|
| Linux: link FFmpeg | Start to exit 15.04 to 15.08 ms linked against 0.19 ms with no FFmpeg; `dlopen()` adds 24.5 MB to the RSS (i5-14500, Debian 12, [Linux: link or load](#linux-link-or-load)) | Load at run time (`dlopen()` of the headers' sonames), at the first MP4 open. FFmpeg's headers at build time, only with `YVID_FFMPEG` |
| Linux: a local copy of FFmpeg's layouts, no headers at build time | Not measured: it would copy LGPL declarations, and only one major could be tested on the Linux desktop | Not built. The types come from FFmpeg's headers, so no FFmpeg text is in this project |
| Linux: I420 frames as the software decoder gives them | Linux desktop (i5-14500, RX 6600 and UHD 770, FFmpeg 5.1.6), 2026-11-05: the interleave to NV12 costs 0.26 to 0.38 ms at 1080p on the decode thread; one NV12 index then serves every backend ([FFmpeg](#ffmpeg)) | Always NV12 |
| Linux AUTO decoder: software | Linux desktop (i5-14500, RX 6600 and UHD 770, FFmpeg 5.1.6), 2026-11-05: VAAPI 0.9 to 1.6 ms of process CPU a 1080p frame against 16 to 18 ms for software at 40 Mb/s; seeks 27 to 56 ms against 67 to 117 ms with 4 threads (RX 6600 and UHD 770); the frame thread pays the same with every decoder and nothing dropped; VAAPI uses 4 to 16 % of a core against 39 to 54 % ([Linux: the frame thread (M2)](#linux-the-frame-thread-m2)) | AUTO is VAAPI, else software when VAAPI cannot open the stream; the describe line says why |
| Linux: the VAAPI device | Linux desktop (i5-14500, RX 6600 and UHD 770, FFmpeg 5.1.6), 2026-11-05: the Intel UHD read back faster than the RX 6600 (2.3 to 2.9 ms against 2.8 to 4.1 ms at 1080p); no flip showed a cost from decoding on the display's GPU ([Linux: FFmpeg decode thread](#linux-ffmpeg-decode-thread-m1-m3-m4)) | FFmpeg's choice, its first DRM render node (the Intel UHD on the Linux desktop). `desc.hw_device` names another |
| Linux: software decoder threads | Linux desktop (i5-14500, RX 6600 and UHD 770, FFmpeg 5.1.6), 2026-11-05: one thread misses the bar at 1080p; 2 sit on it at 1080p60 (16.4 to 17.2 ms p99); 4 run the 1080p30 clip at about 7 times real time; 8 gain 20 to 30 % on a seek and cost twice the close time ([Linux: FFmpeg decode thread](#linux-ffmpeg-decode-thread-m1-m3-m4)) | Frame threads, 4 by default for software. `desc.decode_threads` is the knob |
| Linux: slice threads | Linux desktop (i5-14500, RX 6600 and UHD 770, FFmpeg 5.1.6), 2026-11-05: 4 slice threads 56 to 65 fps on the 1080p30 clip against 55 to 56 fps with one thread and 204 to 218 fps with 4 frame threads ([FFmpeg](#ffmpeg)) | Not an option |
| Linux: a GPU path (DMA-BUF import) | Linux desktop (i5-14500, RX 6600 and UHD 770, FFmpeg 5.1.6), 2026-11-05: the upload costs 0.3 to 0.5 ms a frame against a 16.7 ms frame; it could save at most the read-back on the decode thread (2.3 to 4.1 ms, which has room) and the upload. It needs `vaExportSurfaceHandle()` (libva's own header, which a header may not depend on) and an EGLImage import, which the header's GLX context does not have ([Linux: the frame thread (M2)](#linux-the-frame-thread-m2)) | Not built. NV12 planes through the existing upload |
| Linux: FFmpeg's probe of the demuxer | Not measured: FFmpeg's other demuxers must not see the file | libavformat's `mov`, by name, over the header's byte source. No path or URL reaches FFmpeg, and memory and reader sources work |
| Linux: rotation from FFmpeg's side data | Not measured: FFmpeg's side-data API for it moved between majors | Read from the `tkhd` box by the header. `tests/fuzz/video_mp4_fuzz.c` covers the box readers: 1,000,000 mutated inputs under ASan and UBSan, no finding |

### Decisions: paths and errors

| Option | Measured | Decision |
|---|---|---|
| Paths in the ANSI code page (`fopen()`, `fopen_s()` under MSVC) | Windows laptop, through the binding: a folder named with "é" opened only when the binding encoded the path as `mbcs`; a folder named with U+03A9 (outside Windows-1252) did not open at all ([UTF-8 paths and error codes](#utf-8-paths-and-error-codes)) | UTF-8 on every platform. On Windows, `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS)` and `_wfsopen`; a read denies no one and a write denies other writers. At most 1023 UTF-16 units; a path that is not UTF-8 is `YVID_ERR_ARG`. The convention of ysp/dataset.h, ysp/rigfile.h and ysp/pack.h: Python gives UTF-8 bytes on Windows (PEP 529), MATLAB's UTF-16 converts to UTF-8 without loss, and Octave's char is UTF-8 already |
| Which paths are UTF-8 | Not measured: every path the header opens | The media file, the index beside it (`path + ".yspvi"`), the writer's file, `yvid_index_make()`'s files, pl_mpeg's file under `YVID_PL_MPEG_EXTERNAL` (`plm_create_with_file()` on a file this header opened; `plm_create_with_filename()` calls `fopen()`), and the soundtrack's WAV. Media Foundation never gets a path: the header gives it an IStream over its own byte source |
| The soundtrack's WAV through ysp/audio.h's own path open | Not measured: audio.h's own open had the same ANSI limit, and this header must not depend on it | The header opens the WAV and gives ysp/audio.h a reader (`yau_reader`), unbuffered, as audio.h opens its own files |
| `yvid_open()` with no code | Not measured: a binding told a missing file from a bad option or a decoder failure only by the message, and checked for a missing file itself | `int32_t error_code` in `yvid_movie` and `yvid_seq`: the `YVID_ERR_*` of the last failure, beside the message. Set by every failing call and by `yvid_open()` and `yvid_seq_open()`; an open that succeeds clears it. The conventions keep errors in the handle, as ysp/dataset.h and ysp/pack.h do |
| A missing file as `YVID_ERR_IO` or `YVID_ERR_REFUSED` | Not measured: one code for one cause | `YVID_ERR_NOT_FOUND` (errno `ENOENT` or `ENOTDIR`) from the probe, the open, the writer and the soundtrack; other open failures are `YVID_ERR_IO` |
| A file of none of the three kinds as `YVID_ERR_REFUSED` or no code | Not measured: one code for one cause | `YVID_ERR_FORMAT` from the probe and the open |

## Measurements

### Windows: pl_mpeg, hashes and frame sequences

The Windows laptop, under the lock, 2026-10-05, MSVC 19.44 Release.

Decode thread, per frame (`examples/video/bench.c`, 200 repetitions or
600 frames). The XXH64 row is with byte-by-byte loads; MSVC uses
`memcpy` loads, 2 to 2.4 times faster ([Frame sequence and the
index](#frame-sequence-and-the-index)). The conversion rows are
`yvid_yuv_to_rgba()`, which the play path does not use:

| Work | 1280 x 720 mean / p99 | 1920 x 1080 mean / p99 |
|---|---|---|
| pl_mpeg decode (generated clip, q 3, GOP 30) | 2.22 / 4.88 ms | 5.54 / 12.98 ms |
| XXH64 of the I420 planes | 0.27 / 0.31 ms | 0.59 to 0.72 / 0.88 to 1.61 ms |
| I420 to RGBA8, sited chroma | 3.08 to 3.12 / 3.96 to 7.08 ms | 6.66 to 7.78 / 7.71 to 20.0 ms |
| I420 to RGBA8, nearest chroma | 2.33 / 2.93 ms | 5.41 / 9.97 ms |
| QOI decode, smooth frame (26.7:1) | 1.01 / 1.26 ms (3.7 GB/s) | 2.37 / 4.18 ms (3.5 GB/s) |
| QOI decode, noise (1.0:1) | 5.00 / 5.74 ms (0.74 GB/s) | 11.47 / 16.45 ms (0.72 GB/s) |

A 1080p MPEG-1 frame costs about 6 ms of one core on the decode thread
for the decode and the hash. The conversion would cost more than the
decode; the planar upload leaves it out.

Frame thread, `yvid_update()` including the upload of an RGBA8 frame
sequence, in a 640 x 360 window, display frames after the 120th
(`examples/video/play.c`, 20 s each). Bar: the 16.7 ms frame. gfx.md
measured a full 1920 x 1200 RGBA8 upload at 1.1 to 2.6 ms mean and 4.4
to 5.8 ms p99.

| Movie | Frames with an upload: mean / p50 / p99 / max | Repeats: mean / p99 |
|---|---|---|
| 1280 x 720 RGBA8 frame sequence, raw | 0.52 / 0.46 / 0.89 / 2.48 ms | 0.010 / 0.025 ms |
| 1920 x 1080 RGBA8 frame sequence, raw | 0.98 / 0.85 / 1.78 / 2.85 ms | 0.009 / 0.024 ms |

Every run: 0 heap calls after frame 120, no DECODE_LATE, every repeat
DUE (30 fps on 60.0008 Hz is a multiple at +13 ppm). One run had one
DISPLAY_LATE drop, and a 23.976 run one at a 117 ms stall of the
compositor (5 vblanks), both with the flip's LATE flag.

24000/1001 MPEG-1 on the window, three runs of 9 s: CADENCE repeats on
the 3-showing frames (105 to 109 a run), one DRIFT at the first frames of
a run (the screen's predicted onset moved by a period while the vblank
count moved by one) and one later in another.

The composed window and the counts: three 9 s runs at 24000/1001
(2026-10-05, 21:43, under the lock) had no vblank planned twice (0 of
1600 display frames). One run showed only 2 and 3 vblanks per frame. The
other two had one frame on 4 vblanks and the next on 1, each at a vblank
gap of 2 whose flip carried LATE_TARGET (the frame loop was late), at
the start and about 1.7 s in; ysp/video.h called those DISPLAY_LATE or
DRIFT. Every record in those runs came through `yscr_frame.done` (n_done
1, and 2 or 3 after a gap). ysp/video.h's decisions follow the vblank
count and the onset either way.

### Media Foundation: decode thread, open, seek (M1, M3, M4)

The Windows laptop, under the lock, 2026-10-06 10:17 to 10:36, AC, MSVC
19.44 Release, `examples/video/bench.c --mp4` on the clips of
`tests/media/make_video_clips.sh --long` (testsrc2 with temporal noise,
libx264 CRF 20; 1080p30 at 64 Mb/s, 1080p60 at 36 Mb/s: harder than
most camera footage at these sizes). Three rounds, rows interleaved; the
table gives the median over the rounds. The first round ran about twice
as slow as the other two in every row; the medians are the later rounds'.
The bench decodes as fast as it can, so Media Foundation's worker threads
are busy throughout and compete for cores with the hash and the
conversion; a movie decodes at its own rate and pays less of that.

Decode thread per frame, mean / p99 ms. "Planar path" is what the header
does: ReadSample and the lock (for DXVA the readback), the hash, and the
copy of the planes into a slot. "RGBA8 path" is the conversion path,
built for this A/B, with the NV12 to RGBA8 conversion instead of the
copy.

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
decoder: its conversion alone takes 9 to 12 ms (6.7 to 7.8 ms in the
quiet bench above; here Media Foundation's threads share the cores).

"ReadSample" for the software decoder and the hardware MFT is short
because Media Foundation decodes ahead on its own threads: their cost is in
the CPU column, 13 to 21 ms of CPU per 1080p frame, more than one core at
1080p60. The "hardware MFT" (Intel's, reported by
`MFT_ENUM_HARDWARE_URL_Attribute`) costs as much CPU as the software
decoder here. DXVA costs a readback of 2.6 to 4.5 ms on the decode thread
and about 1 ms of Media Foundation's threads.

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

### Media Foundation: the frame thread (M2)

The Windows laptop, under the lock, 2026-10-06 10:41, AC, MSVC 19.44
Release, `examples/video/play.c --hw ...` in the 640 x 360 composed
window, 30 s a run, two rounds, rows interleaved. "RGBA8" is the
conversion path (the decode thread converts, the frame thread uploads 4
bytes a pixel), built for this A/B only. `yvid_update()` on display
frames with an upload, after the 120th, ms; the range is over the two
rounds.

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

The planar path halves the frame thread's cost (0.4 against 1.0 ms
mean).

### The GPU path (M7)

The Windows laptop, 2026-10-06, under the lock, AC, MSVC 19.44 Release,
the 640 x 360 composed window, DXVA in both rows, 30 s a run, rows
interleaved: `video_play --hw dxva` with and without `--gpu`. It times
`yvid_update()`, the draw and the flip on the frame thread, and the
process CPU after frame 120. Three sets:

- A and B (11:30 and 11:39): a scratch copy of ysp/screen.h with the
  video device option. In B another GPU test ran during round 1 and a
  compile during round 3; those rows are left out.
- C (13:56 to 14:08): ysp/screen.h's `desc.d3d11_video` and `video_play
  --gpu`, four rounds. Before each row the script waited until no
  compiler or test ran; one row still overlapped a compile. Other
  activity on the machine (the draw and flip's max reached 74 ms on both
  paths) made C noisier than A and B.

| Clip | Path | `yvid_update()` mean / p99, ms | Draw + flip mean / p99, ms | Process CPU, % of a core | Drops a run |
|---|---|---|---|---|---|
| 1920 x 1080, 30 fps | UPLOAD (planes) | 0.41 to 0.73 / 0.71 to 2.41 (frames with an upload) | 0.60 to 1.63 / 0.91 to 15.4 | 13.9 to 20.6 | 0 to 3 |
| | GPU | 0.009 to 0.021 / 0.025 to 0.079 | 0.72 to 1.48 / 1.48 to 8.28 | 8.9 to 14.0 | 0 to 4 |
| 1920 x 1080, 60 fps | UPLOAD (planes) | 0.44 to 0.65 / 0.70 to 1.53 | 0.60 to 1.03 / 0.91 to 7.32 | 25.5 to 30.0 | A, B: 1 to 11 (median 1); C: 0, 27, 25, 0 |
| | GPU | 0.015 to 0.020 / 0.038 to 0.088 | 1.14 to 1.58 / 2.97 to 6.03 | 14.1 to 20.2 | A, B: 8 to 136 (median 19); C: 5, 20, 5, 6 |

Most drops were DISPLAY_LATE. `video_check` with `desc.d3d11_video`:
bars right and worst difference 0 at 720p30, 1080p30 and 1080p60, as
with the scratch copy.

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

UPLOAD needs no video device and has the shorter frame-thread tail; the
GPU path is the knob when CPU is short.

### The soundtrack on WASAPI

The Windows laptop, under the lock, 2026-10-06 11:47 to 11:58, AC: the
10 min A/V clip of `make_video_clips.sh --av` (1080p30, DXVA, UPLOAD)
with its 48 kHz WAV on the default device (Realtek, WASAPI shared through
miniaudio, period 480, the speaker muted at volume 0 as it was), in the
composed window, `yvid_follow_audio()` on every frame. A scratch test
tool ran 60 s: play, at 20 s a seek to 300 s, at 36 s a pause, at 38 s a
resume. The times are ysp/screen.h's flip onsets and ysp/audio.h's fit,
so this checks the lock between the two clocks, not light against sound.
4 runs: 3 of 60 s, 1 of 20 s.

| | Result |
|---|---|
| Each start's ONSET against its target | -0.014 to +0.010 ms |
| The first new frame of each start: flip onset minus its time on the audio clock | -0.19 to +0.07 ms |
| Every shown frame: flip onset minus its time on the audio clock, p1 / p50 / p99 | -0.42 to -0.09 / -0.15 to -0.02 / +0.03 to +0.08 ms |
| Gaps, underruns | 0, 0 |

The device ran 44 to 48 ppm fast against the ysp_rt clock; the fit's
spread was 42 to 61 us.

Outside those numbers: in every run, about 1.3 s after the start, the
composed window showed three flips a vblank before ysp/screen.h's
predicted onset, then one a vblank late (a residual of -16.7 ms on one
frame; the movie time at the predicted onset was right). In one run the
compositor showed 3.6 s of flips one or two vblanks late (+16.5 and
+33.2 ms, the first of each flagged LATE, 2 DISPLAY_LATE drops). The
records report both as they happened. Both belong to the composed path,
not to the lock ("Early flips in the composed window").

### Early flips in the composed window

The run of "The soundtrack on WASAPI" (the A/V clip, DXVA, UPLOAD, the
soundtrack, the 60 s script), on 2026-10-09, with a scratch tool that
logs every flip record, the scanout's vblanks (`D3DKMTGetScanLine` polled
on its own thread, as in docs/screen.md, "Held frames a vblank early"),
the console display state and the session lock. The display was on and
the session unlocked from the start to the end of every run below. The
Windows laptop, AC, 640 x 360 window or fullscreen. ysp/screen.h had two
depth rules then: the learner (`desc.depth_learn`), and by default the
path setting the depth. Both were run. "Early" is a flip whose OS time is
on the scanout vblank before its planned one; the records' EARLY flag and
the scanout agreed on every flip.

| Configuration | Runs | Early flips a run | Late flips a run |
|---|---|---|---|
| DXGI_FLIP, window in the foreground, the learner | 4 | 3, 3, 3, 3 | 0 |
| DXGI_FLIP, window in the foreground, path sets the depth | 9 | 6 in 6 runs; 108, 112, 116 in 3 runs | 0 to 2, at frames 0 and 1 |
| DXGI_FLIP, fullscreen, the learner | 3 | 0, 1, 3 (frames 3 to 5) | 0 to 1, at frame 0 |
| DXGI_FLIP, fullscreen, path sets the depth | 4 | 0 | 0 to 2 at frames 0 and 1; in 1 run 4 more at 19.5 s |
| COMPOSITION, window or fullscreen | 8 | 0 | 0, except 1 run: 1 at frame 0 and 1 at 19.3 s |
| DXGI_FLIP, window or fullscreen in the background | 7 | not known: 93% of flips had no statistic (ESTIMATED) | not known |
| COMPOSITION, window or fullscreen in the background | 4 | not known: no statistic; one frame each 4 vblanks | not known |

A run in the foreground used the tool's `--topmost`, which is
`screen_flipstats --topmost` (one zero-size mouse move takes the
foreground). Without it, 11 of 18 runs stayed in the background,
mostly the second and third of a set; those are the background rows.

The early flips have one cause, the depth rule of ysp/screen.h, not its
grid (no flip in these runs is held, so the grid does not apply) and not
ysp/video.h (it calls `yscr_flip()` with no target and reads only
`f.onset`). At 1.7 to 1.9 s the system takes the window from the
composed path to an overlay plane. From then on a present shows on the
first vblank after it (depth 1), but `GetFrameStatisticsMedia` still
reports the composed path for 5 more flips. The flips planned at depth 2
show a vblank early:

- The learner sees no path change, so it needs 3 flips in a row at
  depth 1 to lower the depth: 3 early flips. These are the early flips
  of "The soundtrack on WASAPI" (there at about 1.3 s).
- With the path setting the depth, the depth falls only when the report
  says overlay: 6 early flips. When open() learned depth 3 on the
  composed path (3 runs in 9), every composed flip was early (about 105),
  and the flips at the change 2 vblanks early; nothing lowers the depth
  until the path changes.

In fullscreen the learner showed the same thing at open: the window
is composed for its first frames, and 1 or 3 flips showed early at
frames 3 to 5. Without the scanout thread the counts were the same (6,
6, 116 in a window). The one late flip after the early ones and the
3.6 s of late flips of "The soundtrack on WASAPI" did not come again in
39 runs (28 in the foreground): late flips came alone or 2 in a row. A
window in the background gave no statistic for 93% of its flips, so a
late run there would not be seen; the run with 3.6 s of late flips may
have been one of those. Nothing in ysp/video.h changed.

### AVFoundation: decode thread, open, seek (M1, M3, M4)

2026-11-05 01:45 to 01:59 EST, the Mac mini (Mac14,3; 4 performance and
4 efficiency cores, 16 GB), macOS 27.0.1 (26A434), on AC power, the
console session locked and the display maybe asleep, nothing else
running or building. Apple clang 21 `-O2`,
`examples/video/bench.c --mp4 ... --hw vt|sw --seeks 50`, three rounds, the
rows interleaved; the table gives the median over the rounds. The clips are
`make_video_clips_mac.sh --long`: VideoToolbox H.264 High with temporal
noise, GOP 30 (60 at 60 fps), 60 s; 1280 x 720 at 30 fps 16.7 Mb/s, 1920 x
1080 at 30 fps 37.4 Mb/s, at 60 fps 74.8 Mb/s (the Windows clips were
x264, 64 and 36 Mb/s at 1080p, so the rows do not compare one to one).
The raw output is not kept in the tree; the commands are below.

Decode thread per frame, mean / p99 ms. "next sample" is the reader's
sample, VideoToolbox's synchronous decode and the lock; "Planar path" is
what the header does (next sample, hash, copy into a slot); "RGBA8 path"
is the conversion path, with the conversion instead of the copy.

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

### Linux: frame sequence and MPEG-1

The Linux desktop, 2026-11-05: Debian 12, kernel 6.11.5 liquorix (PDS),
i5-14500 (20 logical CPUs), AMD RX 6600 on 1 output at 1920 x 1080,
60.000 Hz, Mesa 22.3.6, Xorg with Xfwm4 and its compositor off,
`ysp/screen.h` on GLX_OML, SDL 3.4.18, gcc 12.2 at `-O3` (the `linux` and
`linux-ffmpeg` presets), FFmpeg 5.1.6 from Debian. The Intel UHD of the
same CPU has no display and served as a second VAAPI device. One job
measured at a time, and each run started with the load average under
1.5. One overlap of two runs happened; both rows were run again. The
same conditions hold for every Linux section below.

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

### Linux: link or load

Three small programs, median of 50 starts, 3 interleaved rounds:

| Program | Start to exit, ms |
|---|---|
| No FFmpeg | 0.19 |
| Linked to libavformat and libavcodec | 15.04 to 15.08 |
| `dlopen()` of the three libraries | 14.32 to 14.35 |

`dlopen()` takes 13.6 to 14.0 ms and adds 24.5 MB to the RSS.

### Linux: FFmpeg decode thread (M1, M3, M4)

`video_bench --mp4` on the clips of `make_video_clips.sh --long`, ABBA
over all rows: the two values of a range are the two runs. Each run
decodes the whole clip as fast as it can.

The script is Windows's, but Debian's ffmpeg gives lower bit rates from
it: 1080p30 is 39.7 Mb/s on Linux against 64 Mb/s, 1080p60 19.9 Mb/s
against 36 Mb/s, and 720p30 17.6 Mb/s. Compare the rows with Windows with
that in mind. Windows's numbers are another machine's too.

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

### Linux: the frame thread (M2)

`video_play`, 30 s a run, two rounds in opposite order, the 640 x 360
window on the normal policy and fullscreen with `--elevate` (SCHED_FIFO
1). Ranges over the rounds. `yvid_update()` with an upload; draw and flip
on every display frame.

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

### Linux: HEVC

`m_hevc1080p30` (HEVC Main, 16.6 Mb/s, 300 frames, x265 `-preset fast`),
two runs each: software with 4 threads 13.4 to 14.1 ms of process CPU a
frame, 2.5 to 2.6 / 19.2 to 20.4 ms on the decode thread, seek 116 to
131 ms; VAAPI on AMD 0.8 ms, 3.4 / 5.3 to 5.4 ms, seek 29 ms; on Intel
1.5 ms, 2.4 / 3.6 ms, seek 12 ms. Fullscreen, one 10 s run each:
`yvid_update()` 0.29 to 0.30 ms mean, 0.39 ms at most, 0 drops, process
CPU 38% against 4 to 6%. Both GPUs gave the index's bytes on all 300
frames.

### Linux: allocations

`yvid_heap_calls()` is 0 per frame. An interposer that counts `malloc`,
`calloc`, `realloc` and `posix_memalign` per thread, between a 10 s and a 30 s run
(600 video frames of the 1080p30 clip, 1200 display frames): the frame thread makes 10.2 calls a
display frame with every decoder and 11.4 with MPEG-1, none from this header. They were not traced
further: the GL and X libraries, `ysp/gfx.h` and `ysp/screen.h` run there too.
The decode thread makes 57 a frame with software (and 9 on each of 4 workers), and
75 to 77 with VAAPI: FFmpeg's packets, frame references and the driver's maps. That thread
has no real-time duty. Slots are the header's, and no slot is allocated per frame.

### The soundtrack on Linux

`video_soundtrack --script`: the 60 s run of "The soundtrack on
WASAPI", on the 10 min A/V clip (1080p30, 48 kHz or 44.1 kHz WAV at
about -50 dB): play, at 20 s a seek to 300 s, at 36 s a pause, at 38 s a
resume, with `yvid_follow_audio()` on every frame. Two runs a row, except
the MPEG-1 row. "A/V" is each shown frame's flip onset minus its time on
the audio clock.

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

### The binding against the C program

`video_sim_run.py` plays a clip on the simulated display and ysp/rt.h's
virtual clock (`_vis._virtual_clock`) with the loop of
`examples/video/play.c --sim`. Compared with the C program's CSV
(`YSP_VIDEO_PLAY` set to `video_play`), the display index, vblank, onset
ns, decision, reason, frame and movie time were equal on every line for
frame sequences at 30, 60, 25 and 24000/1001 fps (RAW, QOI, I420) and
MPEG-1 at 30 and 24000/1001 fps (the Windows laptop, 2026-10-27, MSVC
19.51).

### Measured on the binding: 60 s movies with sound, fullscreen

On 2026-10-27, the laptop of [av_probe.md](av_probe.md) (i7-1360P, Iris Xe, the internal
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
  0.73 to 0.83 ms at p1, within 0.04 ms at p99. ysp/video.h's own run in
  a composed window ("The soundtrack on WASAPI") gave -0.02 to -0.15 ms at
  the median: this is a different display path and day, and the offset
  was not investigated further. Each soundtrack start was within 4 us of its
  target on ysp_audio's fit.

## Not measured

- Light and sound: no photodiode and no line-in on any machine, so no
  timing tier comes from these numbers.
- Windows: slips on the real panel (13 ppm: one each 20.9 min at
  30 fps), the audio clock against a real device by line-in, a decode
  thread under load, any GPU but the Iris Xe; GPU timestamps and
  fullscreen (tier 1) for the GPU path.
- The recovery after a hiccup of a built-in decoder (a slow `next()`, not
  PENDING) on real media, which the same catch-up rule covers.
- Media Foundation's clips (`YVID_TEST_MEDIA`) with the UTF-8 path code;
  ARM64 MSVC.
- macOS: the frame thread (`yvid_update()` and the upload) in a window;
  the resource loader's cost against a file URL; a 4K clip; the
  decoder's own CPU (VideoToolbox decodes in its own XPC service
  process); why the software rows spread up to 50 % from round to round;
  an x86_64 run (compiled only) and iOS; a clip whose `colr` box and SPS
  disagree, and an HEVC file without a `colr` box (whether CoreMedia then
  reads the VUI is not known); an MP4 through the bindings on macOS (no
  ffmpeg on the test Mac to make the clips).
- Linux: a decode thread under load, two movies at once, a full 10 min
  run, a GPU without VAAPI's H.264 (the fallback ran only by the left
  crop), other FFmpeg majors, a cold page cache (it needs root); why some
  runs of each decoder sit near 0.46 ms and others near 0.29 ms for the
  same upload. Media Foundation's and AVFoundation's refusal of
  `YVID_HW_VAAPI` did not run on the Linux desktop. No test covers
  FFmpeg's major-version check: it needs another major's library.
- An index made by Media Foundation or AVFoundation played on FFmpeg, and
  the reverse: the design wants them equal ("What checks the bytes").
- Through the bindings: Octave, a window, and the software decoder in the
  60 s movie runs; why the flips there are 0.33 to 0.44 ms ahead of the
  sound's clock at the median.

## Open items

- `YVID_PATH_SHARED` (a second device, one GPU copy, a shared fence or
  the keyed mutex the gfx test proved): only if a renderer cannot use the
  screen's device. The GPU path covers the case it was planned for.
- HEVC's VUI (its color), read from the SPS as H.264's is. An HEVC index
  on Windows needs the color in its desc.
- DXVA's cold open at 1080p60 (259 to 308 ms against the 300 ms bar):
  `yvid_probe()` or an open during the inter-trial interval hides it.
- `examples/video/clips.c` (proposed): the test clips from Media
  Foundation's own encoder, so CI on Windows needs no ffmpeg (skipped
  where the encoder is missing).
- Capture.
- The pack tool on Linux with `YVID_FFMPEG`, so it can index an MP4
  there: `pack/CMakeLists.txt` does not link `ysp::rig`, and the tool's
  MP4 step says Windows.
- macOS: a GPU path (an IOSurface into ANGLE's Metal backend).

The movie example is `examples/video/play.c` (program `video_play`),
because CMake builds `examples/<lib>/*.c` for each header as
`<lib>_<name>`.
