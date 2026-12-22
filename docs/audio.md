# ysp/audio.h design notes

This note explains why `ysp/audio.h` has its current form and records
what was measured. The manual in the header tells you how to use it. The
plan that asked for the header is section 4.4 of
[rig_spec.md](rig_spec.md).

All numbers outside the CoreAudio section come from one machine: a
Windows 11 25H2 laptop (build 26200),
13th Gen Intel Core i7-1360P, on AC power, Balanced plan. The output is
"Speakers (Realtek(R) Audio)", whose Default Format is 48000 Hz, 2
channels, 24 bits in 32. The shared-mode mix format is float, 48000 Hz,
2 channels. miniaudio is 0.11.25. No loopback cable or second audio
interface was available, so no number here is an acoustic or electrical
latency. The user kept the endpoint muted at volume 0; runs that needed
the loopback tap unmuted it at volume 0 for the run and restored the mute.
Every timing run held the shared measurement lock, released between runs. The
Linux sections ("Linux: first runs" and after) name their own machine.

## Decisions

Options that a measurement chose, kept or rejected. "Windows laptop" is
the i7-1360P laptop above, WASAPI shared mode on its Realtek speakers
unless the row says otherwise; "Linux desktop" is the i5-14500 desktop
with an Intel HDA codec ([Linux: first runs](#linux-first-runs-2026-10-12)).
The prose and the full tables are in the linked sections.

| Option | Measured | Decision |
|---|---|---|
| An onset's time from the two position reports around its frame | Windows laptop, 10 min: a report is late by up to hundreds of microseconds, sd 87 us from a line ([What a WASAPI position is](#what-a-wasapi-position-is-on-this-machine)) | Rejected. The time is the fit's; a report only confirms the frame played |
| Fit the reports by their lower envelope | Windows laptop, the 10-min run replayed, prediction 1 s ahead, 15 s to 10 min: envelope 40.5 / 357.5 us p50 / p99; least squares on the least late report of each 200 ms, 1024 points, 10.5 / 109.8 us ([The fit](#the-fit)) | Least squares for reports. Callback times keep the lower envelope (33.9 / 206.7 us against 61.7 / 359.1 us for least squares) |
| A 4096-point fit window | Same replay: 98.8 us p99 against 109.8 us at 1024; one refit 58 us p50 under load, over the 50 us bar ([The fit](#the-fit)) | Rejected. 1024 points |
| A slope from 2 s of points | Same replay, first 15 s: 80.8 us p99 from 2 s, 22.1 us from 5 s, 20.3 us from 10 s ([The fit](#the-fit)) | The slope is fitted from 5 s on |
| Fit every report, also an early one | Windows laptop, 3 min under load: the position jumped up to 45 ms ahead for tens of seconds and the fit claimed -100 ppm ([Reports early under load](#reports-early-under-load)) | A report more than half a period early stays out of the fit and flags the sounds in flight XRUN |
| Device-thread priority: miniaudio's default, `yrt_thread_elevate()`, or both with MMCSS | Windows laptop, 3 min under load each: 0 underruns in all; p99 interval error 0.26 ms with MMCSS against 0.28, 0.39 and 0.30 ms ([Callbacks](#callbacks-m2-m3-and-cost-m6-m8)) | MMCSS "Pro Audio"; the others deleted |
| A channel-mask test per sample in the mixer | Windows laptop, 32 voices: 55.6 us mean, 158.4 us p99 against a bar of 20 and 100 us; a channel list built once per run: 18.7 and 56.7 us ([Callbacks](#callbacks-m2-m3-and-cost-m6-m8)) | The channel list |
| An int16 stream ring, widened and mixed in the callback | Windows laptop, MSVC /O2, 32 voices and 4 streams: 12.14 us mean against 12.07 us for float; the bar was 1 us faster ([Streams](#streams-v020)) | Rejected. The ring holds float |
| A stream ring shorter than 1 s | Windows laptop, a WAV stream under load: 0 gaps at 0.25, 0.5 and 1 s ([Streams](#streams-v020)) | The default stays 1 s, for the margin it leaves a producer that stalls |
| Queue 0 (miniaudio renders one period before it waits for room) | Windows laptop: shortest safe lead 50 ms, no fewer underruns than queue 2 in any run ([Queue depth](#queue-depth-lead-against-margin)) | Rejected |
| Queue 1 as the default | Windows laptop: safe lead 30 ms against 40 ms at queue 2; it rode out an 8 ms stall but not 15 ms, queue 2 15 ms but not 25 ms; the latest callback with MMCSS was 8 ms late ([Queue 1 stays opt-in](#queue-1-stays-opt-in)) | Queue 2 is the default; queue 1 is opt-in |
| WASAPI exclusive with miniaudio's three periods per buffer | Windows laptop, 60 s: underruns, onsets up to 62 ms off the plan; with one period: 0 underruns, every onset on its plan ([Exclusive mode](#exclusive-mode)) | One period per buffer |
| Start WASAPI exclusive on an empty buffer | Windows laptop, Intel SST endpoint: 19 of 35 opens underran for the whole run; with one silent buffer before Start, 0 of 22 ([Exclusive start](#exclusive-start-v051)) | One silent buffer before Start |
| Callback-time points from the blocks without a report, on a device that reports | Windows laptop exclusive: a false halt record in 7 of 7 runs; PulseAudio: a halt record every 0.92 s; a capture with a report each 300 ms: 26.4 us worst time error ([Exclusive start](#exclusive-start-v051), [PulseAudio position](#linux-a-position-from-pulseaudio-v090), [Duplex](#duplex)) | A device with reports feeds the fit with reports only, output and input |
| cave-audio's exclusive setup, and a timer-driven WASAPI exclusive path | Windows laptop: event-driven, the same groups of wakes and 106 ms lead as the raw loop; timer-driven int24, raw lead 23.5 to 26.5 ms with a small margin ([Exclusive mode compared with cave-audio](#exclusive-mode-compared-with-cave-audio)) | Not built. Shared mode is AUTO on Windows; exclusive is opt-in, tier 3 |
| A shorter halt rule than three late reports past half a period | Windows laptop: no report without a halt was more than 0.72 ms late; every halt was found 49 to 70 ms after its stall ([The rule](#the-rule)) | Three reports, half a period (5 ms) |
| Two periods per buffer on ALSA exclusive | Linux desktop, 64-frame periods: reports read as halts 25 times in 20 s; with three, none ([Linux: ALSA exclusive](#linux-alsa-exclusive-v090)) | Three periods |
| The ALSA device thread at SCHED_OTHER | Linux desktop, 64 frames, 20 spinning threads, 30 s runs: 1 and 0 underruns, longest gap 4.1 and 5.0 ms; SCHED_FIFO 1: 0 and 0, 2.9 and 3.2 ms ([Linux: ALSA exclusive](#linux-alsa-exclusive-v090)) | The device thread takes ysp/rt.h's ladder |
| A silent buffer before the start on ALSA exclusive | Linux desktop: 0 underruns at 64 to 480 frames without it; the position counts only the frames handed over ([Linux: ALSA exclusive](#linux-alsa-exclusive-v090)) | Not written on ALSA |
| AUTO on Linux: ALSA's "default", PulseAudio or ALSA exclusive | Linux desktop: shortest safe lead 4 to 6 ms at 64 frames on ALSA exclusive, 15 to 17 ms on PulseAudio; "default" has no position ([AUTO on Linux](#auto-on-linux-v090)) | ALSA exclusive. On Windows AUTO is WASAPI shared, which measured faster than exclusive there |
| An ALSA capture buffer of 3 periods | Linux desktop, 64 frames: a 6 ms stall made 21 restarts in 6 stalls; 40 ms rode out 36 ms ([Restarts](#restarts)) | 40 ms, 3 to 32 periods |
| ALSA duplex buffer and silence before the start | Linux desktop, 30 s at 64 frames: 3 periods and no silence 236 output xruns; 6 periods and 4 of silence 0 in 8 runs idle and loaded ([Duplex](#duplex)) | 6 periods, 4 of silence |
| PulseAudio source replies with a latency of 0 | Linux desktop, analog source: with them 69 to 104 us sd from a line; without them 2.6 to 5.2 us ([Clamped latencies](#clamped-latencies)) | Dropped, on a source of an ALSA card that is not a monitor |
| The callback times as PulseAudio's position | Linux desktop, a miniaudio PulseAudio device (16-bit, 48 kHz, 480 frames), one straight line over 60 s: residual p99 1561 us idle and 1064 us with 20 spinning threads from the callback times; 7.9 and 2.8 us from `read_index` minus `sink_usec` at the timing info's timestamp ([Linux: a position from PulseAudio](#linux-a-position-from-pulseaudio-v090)) | The position is PulseAudio's timing info, asked for at most every 50 ms |
| Close the open devices in the exit() handler | Linux desktop, PulseAudio 17: the sink and the source were left IDLE with and without it ([The sound server](#the-sound-server)) | Not done; the handler resumes the cards only |
| One `pa_mainloop_iterate()` call per look | Linux desktop, 40 calls: connect 21.2 ms median; the main loop run until it has nothing to do: 2.1 ms ([The clock before the look](#the-clock-before-the-look-v0101)) | The main loop runs until idle in each look |
| miniaudio's null device for simulated runs | CI runners: callback-time fits spread by milliseconds (3.8 ms on macOS), the `--sim` checks allowed 1 to 10 ms ([The null device on a virtual clock](#the-null-device-on-a-virtual-clock-v060)) | On ysp/rt.h's virtual clock BACKEND_NULL is the header's own device: every onset within half a sample |
| The Web Audio envelope over the pairs the blocks see | Windows laptop, Firefox 157, ScriptProcessorNode: 8 of 30 opens had no sound; over every read: 0 of 30 ([Web envelope](#web-envelope-v052)) | The main-thread reader keeps the envelope |
| An AudioContext for each AudioWorklet open | Windows laptop, Chrome 155 and Firefox 158, `av_sync.c` with its reopen, 30 opens a cell: 6 contexts made a page (2 used); with one kept context, 1, and sound after the reopen 30 of 30 ([One context on the AudioWorklet path](#one-context-on-the-audioworklet-path-v061)) | One context a page, reused at the same rate: iOS Safari starts audio only in a context made or resumed in a user gesture |
| The open's 3 s warm-up from the device's start | Windows laptop: a browser's context runs 0.23 to 0.79 s after it is made ([The warm-up limit](#the-warm-up-limit)) | 3 s from the first callback, at most 5 s from the start |
| A capture report whose stamp did not change | Windows laptop microphone: such a report pairs a new position with an old stamp, 10 ms off; new-stamp reports 79 us sd from a line ([Design: the fit of an input](#design-the-fit-of-an-input)) | A report is used only when its stamp is new |
| The CoreAudio claim as device latency plus the safety offset | M2 Mac mini: it left out the stream latency, 408 frames on the built-in speakers ([CoreAudio](#coreaudio-v080)) | Device plus stream latency from the IO point |

## What miniaudio does that the plan did not expect

Read in the miniaudio 0.11.25 source:

- With a nonzero sample rate in shared mode, miniaudio asks WASAPI to
  resample (`AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM`) and then reports the
  rate it asked for as the device's internal rate. A read-back after
  init cannot see the OS resampler. So the header asks for no format, no
  rate and no channel count: the client format is then the device's, and
  miniaudio's converter is a passthrough, which the header checks.
- Exclusive mode opens at the endpoint's `PKEY_AudioEngine_DeviceFormat`,
  the Default Format in the Sound control panel, whatever rate was asked
  for. So exclusive mode does not fix a rate mismatch, and the open
  message says where to change the rate instead.
- miniaudio never uses `IAudioClock`, and its capture path throws away
  each packet's device position and QPC time. The header gets
  `IAudioClock` from miniaudio's `IAudioClient` itself, with its own COM
  declarations (`tests/compile/audio_com.cpp` checks every slot
  against the SDK on MSVC and MinGW), and the loopback test uses raw
  WASAPI.
- miniaudio starts the stream on an empty buffer. Measured: the position
  stays 0 for the first three callbacks, as Microsoft documents ("its
  device position might remain 0 for a few milliseconds until the audio
  data has had time to propagate"). Reports that have not moved are not
  used.

## What a WASAPI position is on this machine

Microsoft documents `IAudioClock::GetPosition`'s position as "the stream
position of the sample that is currently playing through the speakers",
with a QPC time "at the time that the audio endpoint device read the
device position". Measured over 10 minutes (60060 callbacks):

| Quantity | Result |
|---|---|
| stamp minus callback entry | 1.2 us p50, 3.3 us p99: the stamp is taken during the call |
| stream frames written minus position | 1857 to 1913, 1895 p50 (39.5 ms) |
| step of the position between callbacks | 440 to 478 frames, not 480 |
| residual of the reports from a straight line | sd 87 us; correlated (r = 0.54) with how late the callback ran |
| `GetPosition()` cost | 2.0 us p50, 8.1 us p99, 203 us max |

So a position is the engine's last pass, stamped when the call is made:
a report is late by up to a few hundred microseconds and never early.
The first design took an onset's time from the two reports around its
frame. One report can be hundreds of microseconds late, so the header
takes every onset's time from the fit over many reports instead. A
report then only confirms, in order, that the device has played past the
frame with no underrun since. No API reports when a given frame reached
the output, so the time is a model value, confirmed, never observed.

## Tiers

No v0.1 path reaches tier 1, whose definition (rig_spec.md section 8,
ysp/screen.h) is an OS observation of the onset on a path the header can
verify. WASAPI shared onsets are tier 2, with the conditions stated: the
time is the device-clock fit's, the frame was confirmed played without an
underrun by later position reports, and the digital loopback test found
every burst at its planned frame and the time 67 us p99 from its median
at idle and 20 us under load in one run, against a one-frame bar of 20.8
us. Exclusive mode is tier 3: the loopback capture cannot see it, and on
this laptop it is slower than shared mode (Periods and buffers). Every
unconfirmed onset (no report past its
frame, an underrun, callback times only) is tier 3 and carries
YAU_ONSET_UNCONFIRMED.

`IAudioClient::GetStreamLatency` returned 0 for this stream (the slot is
checked against the SDK). The header reports it as the claim it is.

## The fit

Two clocks with their own crystals drift apart. Measured here: the device
ran +3.9 ppm against QPC over 10 minutes. At 48 kHz one frame is 20.8 us,
so even this drift moves a nominal-rate plan by one frame in 5 s, and a
50 ppm device would do it in 0.4 s. The header fits the device's frame
period on the ysp_rt clock and plans each onset in device frames. It
never resamples and never inserts a frame (principle 5); a long buffer's
end follows the device clock and the END record says where it ended.

M5 replayed the 10-minute run through each candidate estimator, the way
the header runs it (one point per bucket, a refit every second over a
sliding window), and scored each prediction of the frame one second ahead
against the 10-minute line. Constant offsets do not matter here (the
loopback median absorbs them), so the score is the deviation from the
median.

| Estimator | 0.5 to 15 s: p50 / p99 us | 15 s to 10 min: p50 / p99 us |
|---|---|---|
| reports, least squares on the bucket minima, 50 ms, 1024 points | 6.2 / 22.1 | 23.7 / 108.4 |
| reports, the same, 50 ms, 4096 points | 6.2 / 22.1 | 12.2 / 98.8 |
| reports, the same, 200 ms, 1024 points (kept) | 6.3 / 21.3 | 10.5 / 109.8 |
| reports, the same, 400 ms, 512 points | 18.6 / 51.1 | 14.1 / 123.2 |
| reports, least squares on the bucket means, 50 ms | | 35.0 / 116.6 |
| reports, lower envelope of the bucket minima, 50 ms | 28.5 / 73.7 (slope from 5 s) | 40.5 / 357.5 |
| callbacks, lower envelope of the bucket minima, 50 ms (kept) | 55.5 / 101.0 | 33.9 / 206.7 |
| callbacks, least squares on the bucket means, 50 ms | | 61.7 / 359.1 |

The slope is fitted once the points span 5 s; before that the slope is
nominal and the offset comes from the last second. With least squares, a
slope from 2 s of reports gave 80.8 us at p99 in the first 15 s, from 5 s
22.1 us, from 10 s 20.3 us.

So reports are fitted by least squares on the least late report of each
200 ms, over 1024 points (205 s), and callback times (the only source on
the other backends) by the lower envelope of the least late callback of
each 50 ms. The design's guess, the envelope for reports, lost: the
reports are not purely late, and the envelope follows their outliers. On
the scripted device of the core test, where callbacks are late by an
exponential with a 1 ms mean, the envelope recovers the offset within
0.3 us and least squares on the same points misses it by 182 to 188 us.

One refit over 1024 points, timed (MSVC /O2, 200 runs, quiet machine):
least squares 5.5 us p50, 10.2 us max; the envelope 12.0 us p50, 22.9
us max. At 4096 points (timed under load) least squares took 58 us p50,
over the 50 us bar, for no better prediction. The fit runs in the
callback once a second.

### Reports early under load

In one 3-minute run with 8 spinning threads and a 60 Hz frame loop that
spins 8 ms per frame, the position jumped ahead of the fit by up to 45
ms for tens of seconds, with callbacks up to 24.5 ms late but the queue
never empty (written minus position fell to 480 frames at worst). Fitted
as they were, those reports made the fit claim -100 ppm. A report can be
late, never early, so the header now keeps any report more than half a
period early out of the fit, flags the sounds in flight XRUN (their
onsets unconfirmed, tier 3), and starts the fit over if the jump lasts 2 s.
The two loopback runs under the same load afterwards saw no such jump, so
whether the sound moves with the position when it jumps is not known.

## Scheduling accuracy (M4)

`tests/loopback/audio_loopback.c --digital` plays bursts of 64 frames
(a fixed +-1 sequence at -40 dBFS, at endpoint volume 0) and captures the
same endpoint with WASAPI loopback, raw. It finds each burst by
cross-correlation and compares where it is in the capture with where
ysp/audio.h planned it, and when.

The tap is not the samples as written. Muted, the capture was all zeros;
unmuted at volume 0.02 the bursts were scaled by 0.0029, at volume 0 by
0.00054, quantized to 2^-27 and smeared by a filter (the first nonzero
samples came before the burst). So the tap is after the endpoint volume
and an effect on this machine, and bit-exactness cannot be checked
there; placement and time can.

| Run | Bursts | At the planned frame distance from the one before | Capture time minus onset, deviation from its median: p50 / p99 / max us |
|---|---|---|---|
| idle, first fit design (envelope, 2 s slope) | 100 | 100 of 100 | 30 / 512 / 513 (a sawtooth: each refit moved the plan) |
| idle, least squares, 50 ms buckets | 700 | 700 of 700 | 17.8 / 41.0 / 90.9 |
| idle | 700 | 681 of 684, 2 across capture gaps (3 off by -480, -676 and -16 frames, next to the capture's own discontinuities) | 12.9 / 55.9 / 304 |
| idle, final header | 700 | 700 of 700 | 21.8 / 67.3 / 219.6 (63.5 / 67.8 after the first 6 s) |
| load, before the set-aside rule | 500 | 499 of 500 | 6.3 / 299.5 / 10005 |
| load, final header | 500 | 500 of 500 | 6.2 / 19.8 / 139.9 |

Placement held wherever the capture itself had no gap: no frame was
inserted, dropped or resampled between the mixer and the engine's
output. The time bar (p99 within a frame, 20.8 us) was missed at idle (56
to 67 us) and met in one run under load (19.8 us). The deviation wanders
slowly, by tens of microseconds over tens of seconds, and both sides of
the comparison are fits of noisy stamps of the same engine clock, so this
test cannot say which side wanders.

The capture's own packet stamps move by 228 us at p99, so the capture
time is the capture's frame count through a least-squares line of its
packets, not each packet's stamp. The median offset (33.0 ms) is the
distance from the position point to the tap; the tap comes later than
the "currently playing" position. A tap before the speakers should come
earlier, so either the position is not the sample at the speakers or the
loopback packet's stamp is not when the engine mixed it; this test cannot
tell which. It is not a latency.

Lead: with the default 10 ms period, the shortest lead with no LATE
record was 43.5 to 54.5 ms (three runs), against 50 to 55 ms from
`yau_lead_ns()` in the same runs. (v0.3.0: 40 ms at the default queue, 30
ms at queue 1; Periods and buffers.) That is what `ytl_peek()` must look ahead for audio on this
machine; `ytl_peek()` does not exist yet in ysp/timeline.h v0.2.0
(rig_spec.md 4.5.1).

## Callbacks (M2, M3) and cost (M6, M8)

Shared mode ran at a 10 ms period whatever was asked: 240 and 96 frames
gave the same 480-frame callbacks. The endpoint offers a 480-frame
engine period only (Periods and buffers). So the default period is 10 ms.

| Run | Callbacks | Interval p1 / p50 / p99 / p99.9 / max ms | Underruns |
|---|---|---|---|
| idle, 10 min | 60060 | 9.71 / 10.00 / 10.29 / 10.93 / 14.35 | 0 |
| asked 240 frames, 3 min | 18061 | 9.55 / 10.00 / 10.42 / 10.79 / 11.44 | 0 |
| asked 96 frames, 3 min | 18065 | 9.51 / 10.00 / 10.49 / 10.94 / 13.72 | 0 |
| load, 3 min | 18064 | 8.94 / 10.00 / 10.77 / 24.52 / 46.51 | 0 (the jump above) |
| load, asked 240, 3 min | 18061 | 9.48 / 10.00 / 10.51 / 10.88 / 14.83 | 0 |
| M3 setup: miniaudio's default priority, load, 3 min | 18088 | 9.71 / 10.00 / 10.28 / 11.12 / 19.32 | 0 |
| M3 setup: MMCSS "Pro Audio", load, 3 min | 18088 | 9.75 / 10.00 / 10.26 / 11.01 / 13.27 | 0 |
| M3 setup: `yrt_thread_elevate()`, load, 3 min | 18066 | 9.60 / 10.00 / 10.39 / 10.87 / 12.15 | 0 |
| M3 setup: MMCSS and `yrt_thread_elevate()`, load, 3 min | 18088 | 9.70 / 10.00 / 10.30 / 10.87 / 16.46 | 0 |
| final header (MMCSS), load, 3 min | 18066 | 9.66 / 10.00 / 10.35 / 10.97 / 18.03 | 0 |

The rule set before M3 was the fewest underruns, then the smallest p99
interval error. No setup had an underrun, and MMCSS had the smallest p99
error (0.26 ms, against 0.28, 0.39 and 0.30), so it is the one kept and
the others are deleted. The differences are small and come from one run
each; the earlier load run with `yrt_thread_elevate()` (the first row
under "load" above) had a p99.9 of 24.5 ms. A 10-minute idle run with
MMCSS was not repeated.

"Load" is 8 threads spinning at normal priority and a 60 Hz frame loop at
TIME_CRITICAL that spins 8 ms of each frame.

Exclusive mode, 3 runs of 30 s: the device opened at s32 (24 valid bits),
48000 Hz, a 1440-frame buffer, and `GetStreamLatency` said 30 ms. The
callbacks came in bursts (interval p50 0.12 to 0.15 ms, p99 72 to 80 ms,
max 98 to 101 ms), there were 2 underruns per run, `GetPosition` took up
to 45 ms, and the fit could not settle (spread 9 ms). Exclusive mode
through miniaudio 0.11.25 does not work on this machine; the header
still opens it, and its records say so (XRUN, a fit spread in the describe
line). Not fixed in v0.1. v0.3.0 asks for one period per buffer, which
removes the underruns and puts every onset on its plan, but the driver
still buffers about 100 ms (Periods and buffers).

Cost per callback (render, without `GetPosition`), MSVC /O2:

| Voices (stereo buffers) | Mean us | p50 us | p99 us | max us |
|---|---|---|---|---|
| 0 (10 min) | 3.3 | 2.5 | 18.6 | 1941 |
| 8, first mixer (1 min) | 23.5 | 22.5 | 57.7 | 709 |
| 32, first mixer (1 min) | 55.6 | 43.1 | 158.4 | 2367 |
| 8, final mixer (1 min) | 11.5 | 10.2 | 39.9 | 376 |
| 32, final mixer (1 min) | 18.7 | 17.0 | 56.7 | 269 |

The bar was 20 us mean and 100 us p99 at 32 voices. The first mixer
missed it (a channel-mask test per sample); the final one, with the
channel list built once per run and straight loops for full-mask mono to
stereo and for full-mask buffers, meets it (18.7 and 56.7 us). The max
values are preemptions. `GetPosition()` adds 2 to 4 us p50 and 6 to 20
us p99 (bar 20 us p99: met).

Frame thread (`yau_play_at` + `yau_update`, one sound per frame at 60
Hz, under the load): 1.86 us mean, 3.7 us p99, 410 us max. Bar 5 us mean
and 20 us p99: met.

## Allocations (M7)

MSVC debug build, `_CrtSetAllocHook`, with the caller's arena:

| Window | C runtime heap calls | Made by |
|---|---|---|
| `yau_open()` | 18 | 10 through the header's allocation callbacks by miniaudio (context, device enumeration for `desc.device`, the data converter, its two threads); 8 by the C runtime making per-thread data when an OS component raised and caught a C++ exception on the new threads. None by the header's own code |
| 20 s of playing, one sound per 60 Hz frame (1200 plays) | 0 | |
| control: one malloc and free per callback, 10 s | 2000 | the control |

The stacks came from `RtlCaptureStackBackTrace` in the hook, named from
the PDB. miniaudio made 0 allocations after open in every run. Without
the caller's arena, `yau_open()` adds one `malloc` for the arena, and
`yau_close()` frees it.

## Underruns (M0)

A 60 ms sleep injected in one callback, against 39.5 ms of queue:

| | Result |
|---|---|
| position during the stall | stood at the frames written (253440), for three callbacks, then moved on |
| written minus position after | 1880 to 1895, as before |
| time of a given position, before and after | 40.3 ms later after the stall |

So on WASAPI the position halts while the device has no data and counts
only frames played, and every later frame plays later by the time it
stood. The header sees the position reach the frames written, records an
XRUN, flags the sounds in flight, and starts the fit over. The first
design shifted the map by the silence instead, which would be right for a
device whose position counts the silence; the scripted device of the core
test checks both. Measured with the final header: one XRUN record for the
stall.

## Core test

`tests/adapt/audio_test.c` runs the header without miniaudio against
a scripted device on a virtual clock: a device clock at a set drift
(+-100 ppm), callbacks late by a seeded exponential, position reports
stamped late, injected underruns and position jumps, a tape of every
sample written. It checks the plan (200 of 200 start frames on the
truth's frame, or within 2 us of a tie), the fit (drift within 0.03 ppm,
offset within 1.1 us), LATE, cancel, stop with its fade, gain, loops,
routing, clipping, the replan after the slope is known, underruns of both
kinds (a position that counts the silence, one that halts), position
jumps, the ring records field by field, the queues and their limits, the
strict open's refusals, bit-exact 16- and 24-bit output, synthesis, the
arena, and the device on a real thread against the frame thread. Fourteen
deliberate mutations of the header each make it fail. With the two
queues' atomics made plain loads and stores, ThreadSanitizer reports 70
races; as written, none (3 runs).

Builds, warnings as errors: MSVC 19.44 (C, C++17; compile check, COM
check, core test, examples, loopback test), MinGW-w64 gcc 16.1 (the
same), gcc 11.4 in WSL2 (C99 -O3, C11 under ASan and UBSan, C11 under
ThreadSanitizer, C++17 compile check; the null device runs there), emcc
6.0.10 (core test run under node; the header with miniaudio's Web Audio
backend compiled as gnu11 and gnu++17, because miniaudio's `EM_ASM`
needs a GNU dialect). Not built here: clang on Linux and macOS (CI does).

## Streams (v0.2.0)

Movie sound must take the same path as every other sound. In
Psychtoolbox it does not: a movie's audio goes through GStreamer's own
sink, outside PsychPortAudio's schedule and records. A first soundtrack
design for `ysp/video.h` used `desc.source`. That slot is fixed at
`yau_open()` and there is only one. A soundtrack there would be
scheduled differently from every other sound, and ysp_audio confirms only
its own voices. So v0.2.0 adds a voice whose samples come from a ring.
`desc.source` stays the Audio source extension slot.

### Design

- A stream is a voice. It takes a voice slot and an id. It uses the same
  plan, the same confirmation by position reports, the same ONSET and END
  records and the same stop, gain and cancel commands as a buffer. Only
  the source of the samples differs. The gain, fade and channel-routing
  loops are one kernel for buffers and streams. The kernel was moved out
  of the buffer path with no change to its arithmetic. A regression tape
  of buffer voices through every path of the kernel (mono to stereo,
  masks, a stereo buffer, a gain ramp, a stop fade, loops, clipping, on
  f32 and s16 devices) is byte-identical between v0.1.0 and v0.2.0, on
  MSVC and on MinGW gcc. `audio_test --tape FILE` writes the tape.
- The lock rule. At the start the callback fixes origin, the stream frame
  of sample 0. Sample s plays on frame origin + s for the whole play. A
  ring underrun leaves the frame silent and moves the stream's position
  on by exactly that frame. A sample that arrives after its frame is
  discarded. A late start skips the samples it missed. Neither moves
  origin, so a movie clock that follows the stream stays on its sound
  frame for frame. The read index never passes the write index. The
  device thread keeps the play position separately, so the producer never
  writes a slot that the device thread reads.
- GAP records are not confirmed. A gap's frames are exact by
  construction, because the mixer wrote the silence on them. Its time is
  the fit's, as an END record's time is, and END records are not
  confirmed either. Whether the device timing held during a gap is in the
  XRUN records, in stream frames. A GAP record has the XRUN flag when a
  device underrun came while it lasted.
- GAP and STREAM records go only to the event ring. The callback-to-frame
  queue carries ONSET and END, and the loss of one of those would leak a
  voice count. Every gap is counted also without an event ring: in
  `yau_stream_get_info()` (gaps, gap_frames, discarded), in
  `yau_onset.gap_frames` and in `yau_caps.gaps`. A test with 300 gaps
  in one play dropped no message.
- Loops are the producer's job. The ring is read once. A loop held in
  memory is a buffer, and buffers already loop. The sample count must go
  on across cycles, or the lock rule breaks at each wrap. `yau_wav`
  loops by reading sample s from file frame s mod A.
- A play at 0 waits for the preroll (a quarter of the ring by default;
  `YAU_PREROLL_NONE` for no wait), so an "as soon as it can" stream
  does not begin with a gap. A timed play checks nothing at the call. The
  producer can catch up before a start that is seconds away, and a start
  with an empty ring is a recorded gap. `ready` and `frames_to_start` in
  `yau_stream_get_info()` let the caller check before the start.
- A reset and a play cannot race. Each takes the stream's state by
  compare-and-swap, and only the frame thread and the producer use it.
  The device thread only loads and stores, and it stores the read index
  before it stores ENDED.
- Memory. A stream is 256 bytes, one cache line for each writer. A stream
  voice keeps its stream pointer in the place of the buffer pointer, so
  the voice array stays 200 bytes a voice. A `yau_wav` is about 17 KB,
  of which 16 KB is its read buffer.
- The ring holds float samples. M-S2 measured an int16 ring, widened in
  the callback and fused with the mix: no benefit, so it was deleted.

### WAV files

The parser is in `ysp/audio.h` for three reasons. The ysp_video
soundtrack and every long sound need the same parser. `ysp/video.h`
already includes `ysp/audio.h` for the soundtrack. Loading audio is this
header's job (rig_spec 5.2: audio is widened to float exactly at load).
The parser accepts RIFF, RF64 and BW64 files with 16-bit, 24-bit,
24-in-32 or 32-bit float samples, and refuses everything else by name.

A path is read with stdio and `setvbuf(f, NULL, _IONBF, 0)`. So the C
runtime allocates no stdio buffer on the producer thread, and each read
(at most 16 KB) goes to the OS (`ReadFile` on Windows, `read()` on POSIX),
which still caches the file. The header does not use
`FILE_FLAG_NO_BUFFERING` or `O_DIRECT`, which bypass the OS cache and
need sector-aligned offsets, sizes and buffers. `yau_wav_load()` reads a
whole file into the arena and widens it in place.

### The WAV probe (v0.2.1)

The pack tool checks every AUDIO entry with the player's own parser, so
the two cannot disagree on what a valid WAV file is (docs/pack.md, AUDIO).
The tool has no device. v0.2.1 splits the parse in two: a scan of the
file's form (the chunks, the format tag, the bits, the block align, the
data size), and the device's checks (the rate, the channel count, the
speaker map). `yau_wav_probe()` runs the scan alone and gives the rate,
the channels and the speaker mask in `yau_wav_info` for the caller to
compare with the project's. `yau_wav_open()` and `yau_wav_load()` run
both, with the same messages as v0.2.0.

Tests: the probe gives `yau_wav_open()`'s info byte for byte from a path,
a reader and memory; it refuses each of the eight form refusals with its
reason and passes the rate and channel cases with their values; a missing
path is `YAU_ERR_IO`; and the test file can be removed after the probe
(on Windows an open file cannot be). Mutations: `tests/mutate/audio.toml`,
4 mutants (the probe checks the rate, the scan leaves the info empty, the
open skips the device checks, the probe leaves a path open), 4 killed.
The test passes on MinGW gcc 16.1, MSVC 19.44 and emcc 6.0.10 (node).

### Tests

`tests/adapt/audio_test.c` uses the scripted device and the virtual
clock, as before. The stream cases use identity samples. Every value is a
multiple of 2^-13, so sums are exact, and the checks compare every output
frame to the bit.

| Case | What it checks |
|---|---|
| Placement | A 60 s stream through a 1000-frame ring (2880 wraps), written in chunks of 1, 13, 479, 997 and 4097 frames: 2879016 frames checked, 0 wrong. 50 timed starts at every phase between frames, at +37, +100 and -100 ppm: each start on the truth's frame (or within 2 us of a tie), `sample` = first, tier 2, confirmed |
| Ring | Regions up to the wrap, a commit past the region refused, the space after a block, end, reset, the states. Refusals: loops, offset or a buffer with a stream; 3 channels; a ring under 2 periods; a negative first; a preroll over the ring; another handle's stream; an arena that is too small |
| Gaps | Three producer stalls, the gaps starting inside a block: silence exactly on the frames whose samples were missing, every later sample on its planned frame, one GAP record per run; records, counters and output agree. A gap at the start keeps the ONSET on its planned frame, flagged GAP |
| Late start | origin from the target, the skipped samples in the STREAM record and in the discard count. A late start with too little data is LATE and GAP |
| At 0 | Waits for the preroll, starts on the next block when the preroll is there. `YAU_PREROLL_NONE` starts at once. An end inside the preroll starts the play. A cancel while it waits gives CANCELED |
| Mix | 2 streams (mono to the right channel only, stereo) and a buffer voice in one run: the output is the model sum, bit for bit. A buffer and a stream with the same samples, gain ramp and stop fade on the two channels give identical output. CLIPPED reaches the stream |
| Device | Both kinds of device underrun while a stream plays (XRUN, UNCONFIRMED, the identity kept in stream frames), a device with callback times only (tier 3), close in the middle of a stream (ENDED) |
| Gap storm | 300 gaps in one play: 300 counted, 0 messages dropped, ONSET and END complete |
| Threads | A producer thread (random chunks, random stalls of up to 40 ms) races the device thread while the frame thread plays, stops and replays the stream 40 times and the producer resets it between plays. Every output frame is checked against the record of its play, and the silent frames equal the records' gap counts |
| WAV | Seven forms (s16, s24 mono, 24 in 32, float, EXTENSIBLE float, RF64 with ds64, BW64 with an odd chunk) parsed, streamed through a 1000-frame ring, played and checked to the bit, signs included. `yau_wav_load` of each gives the same values. Loops over a ring smaller than the file, a seek after the end, a seek message during a play that waits for the end. Path, reader and memory give identical samples. A NaN ends the stream before it. Ten refusals with their reasons, and the speaker mask against the project map |
| WAV on a pump | `yau_wav_step` and `yau_wav_on_msg` on a real `yrt_pump`, the device on a real thread, 12 plays with seeks sent as messages: every play starts on its seek sample, every frame checked |
| Regression tape | Buffer voices through every kernel path on f32 and s16 devices: byte-identical to v0.1.0 (MSVC and MinGW) |

Builds: MSVC 19.44 (C /W4 /WX; the compile check as C and C++17),
MinGW-w64 gcc 16.1 (C11 test; C11, C++17 and C99 compile checks; the
loopback test and audio_clockstats), gcc 11.4 in WSL2 (C99 -O3, C11 under
ASan and UBSan, C11 under ThreadSanitizer: 0 reports in 3 runs), emcc
6.0.10 (the core test under node with threads; the header with
miniaudio's Web Audio backend compiled as gnu11 and gnu++17). The compile
checks play a stream on miniaudio's null device. Again on 2026-10-06:
gcc 13.3 in WSL2 (the core test at -O2 and under ASan and UBSan), gcc
13.3 and clang 18.1 in an Ubuntu 24.04 container (every target, ctest
and `audio_tone --null`, with the CI jobs' flags), MinGW-w64 gcc 16.2
and the CI wasm job's commands: pass.

Mutations of the header, each in a scratch copy. All 18 below made the
core test fail. The last two are races that only ThreadSanitizer can see:

| Mutation | Failed checks |
|---|---|
| An underrun moves origin instead of discarding | 11 |
| A late start plays the first sample on its first frame (no skip) | 3 |
| The late skip off by one | 1 |
| The ring slot off by one at the wrap | 68 |
| Producer space one frame too large | 36 |
| A gap counts the whole block, not its missing frames | 5 (it survived until the gap test made gaps start inside a block) |
| A play at 0 starts without the preroll | 7 |
| Stream onsets skipped by the confirmation | 354 |
| `end` ignored | 459 |
| Late samples played instead of discarded | 12 |
| The stream path without the kernel's gain and fade | 7 |
| 24-bit samples without sign extension | 6 |
| ds64 sizes ignored | 4 |
| Reset allowed in any state | 15 |
| WAV loops without the modulo | 4 |
| GAP records not pushed | 2 |
| origin without the first sample's index | 300 |
| The ONSET record's `sample` off by one | 76 |
| `w` committed with a plain store (TSan) | 4, 4, 4 reports in 3 runs |
| The read index stored after ENDED (TSan) | 2, 2, 2 reports in 3 runs |

### Measurements

Conditions for every row: the laptop above, on AC power (battery status
2), the measurement lock held for each row and released between rows,
`C:\tmp\psy-quiet` checked before each row, MSVC 19.44 /O2, WASAPI shared
mode on the default endpoint with no format request. The endpoint stayed
muted at volume 0 and no endpoint setting was touched. All streams and
voices played silence or a -60 dBFS tone, and the mix cost does not
depend on the values. Rows were interleaved, one round after the other.
The tool is `examples/audio/clockstats.c` (`--streams`, `--wav`, `--ring`).
The baseline is v0.1.0 from `git show HEAD:psy_audio.h` (the header's
path before the rename to ysp), built from the
same tool source.

M-S1 and M-S2, render cost per callback, 60 s a row, 3 rounds. A stream
here is stereo, with a 1 s ring that a producer thread fills with
silence in 4096-frame steps.

| Row | Mean us, rounds 1 / 2 / 3 (average) | p99 us | max us | Gaps | Underruns |
|---|---|---|---|---|---|
| a. v0.1.0, 32 voices | 12.16 / 13.76 / 8.22 (11.38) | 29.4 / 27.2 / 27.2 | 123 / 70 / 65 | | 0 |
| b. v0.2.0, 32 voices | 9.92 / 12.87 / 8.26 (10.35) | 26.9 / 30.7 / 23.2 | 128 / 67 / 118 | | 0 |
| c. v0.2.0, 32 voices + 1 stream | 11.73 / 11.03 / 8.67 (10.48) | 30.3 / 30.5 / 25.5 | 68 / 112 / 113 | 0 | 0 |
| d. v0.2.0, 32 voices + 4 streams | 13.06 / 12.59 / 10.56 (12.07) | 33.7 / 34.7 / 30.5 | 75 / 91 / 115 | 0 | 0 |
| e. v0.2.0, 0 voices + 1 stream | 4.95 / 5.56 / 4.01 (4.84) | 13.8 / 13.4 / 11.2 | 87 / 64 / 34 | 0 | 0 |
| f. int16 ring, 32 voices + 4 streams | 13.14 / 11.18 / 12.09 (12.14) | 32.3 / 33.0 / 27.8 | 89 / 102 / 293 | 0 | 0 |

Bars and results:

- (b) against (a), no regression for buffer voices: met. The mean was
  1.0 us lower, inside the spread of the rounds (8.2 to 13.8 us for the
  same row). The 32-voice means are lower than v0.1.0's 18.7 us of
  2026-10-05 in both headers; the comparison is the interleaved one.
- (c) at most (b) + 2 us: met (+0.13 us).
- (d) at most (b) + 6 us and 25 us, p99 at most 100 us: met (+1.7 us,
  12.07 us, p99 34.7 us).
- M-S2: keep the int16 ring only if it is at least 1 us faster at 4
  streams. It was 0.07 us slower (12.14 against 12.07 us), so it was
  deleted and the ring holds float.

M-S3, the producer, no device. `acquire` + `commit`: 10000 calls each.
`yau_wav_feed` of 4096 frames: one 3-minute stereo file per format
(34.6, 51.8 and 69.1 MB), every 4096-frame block of it, from the path
twice and from memory once.

| Operation | Mean us | p50 us | p99 us | max us |
|---|---|---|---|---|
| acquire + commit, 480 frames | 0.04 | 0.00 | 0.10 | 0.10 |
| acquire + commit, 4096 frames | 0.05 | 0.00 | 0.10 | 0.20 |
| feed s16, path, pass 1 | 15.2 | 11.8 | 63.8 | 199.1 |
| feed s16, path, pass 2 | 15.4 | 14.1 | 58.8 | 109.7 |
| feed s16, memory | 5.1 | 4.5 | 8.7 | 35.0 |
| feed s24, path, pass 1 | 24.4 | 18.9 | 76.7 | 119.0 |
| feed s24, path, pass 2 | 22.1 | 18.9 | 71.0 | 129.7 |
| feed s24, memory | 13.9 | 15.1 | 19.6 | 47.4 |
| feed f32, path, pass 1 | 22.3 | 19.4 | 66.7 | 119.3 |
| feed f32, path, pass 2 | 21.8 | 19.7 | 65.9 | 150.5 |
| feed f32, memory | 11.9 | 8.4 | 19.1 | 48.9 |

Bars: acquire + commit at most 1 us p99, and feed at most 0.5 ms p99 per
4096 frames: both met. The page cache: each file was written just before
the run, so pass 1 was already served from the OS cache. Pass 1 and pass
2 do not differ, so this run says nothing about a cold read from the
disk. That was not measured, because Windows gives no user-level way to
drop a file from the cache. A cold read is a producer cost: the ring
(500 ms of margin at the default size, M-S4) absorbs it, and the device
thread never waits for it.

M-S4, the default ring size. One `yau_wav` stream (the 3-minute s16
file, looped) on a `yrt_pump`, woken by a 60 Hz frame loop when the
ring is under half. Load: 8 threads spinning at normal priority, and a
frame loop at TIME_CRITICAL that spins 8 ms of each frame. 3 minutes a
row, 2 rounds.

| Ring | Gaps | Lowest fill seen by the frame loop | Render mean us | Frame thread mean / p99 us |
|---|---|---|---|---|
| 0.25 s | 0, 0 | 110 ms, 110 ms | 8.46, 8.35 | 3.49 / 15.8, 3.11 / 14.7 |
| 0.5 s | 0, 0 | 230 ms, 230 ms | 8.11, 8.35 | 2.77 / 13.9, 2.64 / 12.8 |
| 1 s | 0, 0 | 480 ms, 480 ms | 8.34, 9.40 | 2.36 / 11.3, 2.51 / 11.2 |

The bar was 0 gaps and a lowest fill of at least half the ring. No row
met the second half, and the bar was wrong. The frame loop wakes the pump
when the ring falls under half, so the lowest fill is half the ring minus
one wake interval and a block (about 20 ms) at every size. It measures
the wake rule, not the producer. What the runs show is that a step of the
pump refills the ring before the next frame: no gap at any size. The
default stays 1 s. The margin against a producer stall is the half ring
that is left when the pump is woken: 480 ms at 1 s, 110 ms at 0.25 s. A
ysp_video pump that also decodes a 1080p frame (about 15 ms a step) and
reads a cold file shares that margin. The cost is memory: 384 KB at 48
kHz stereo. A smaller ring is one desc field for a program that wants
less memory.

M-S5, heap calls, MSVC debug build with `_CrtSetAllocHook`, 20 s, 4
voices and 4 streams, a frame loop playing a sound every frame:

| Run | C runtime heap calls in the run | miniaudio |
|---|---|---|
| 4 WAV streams on a pump | 0 | 0 |
| 4 streams from a producer thread | 0 | 0 |
| control (one malloc and free per callback, 10 s) | 2000 | 0 |

The first run of the producer-thread row counted 2 calls. In that run
the tool started the producer thread just before the count began. With
the thread started 100 ms before the count, the row reads 0, so the 2
calls are put down to the thread's start (they were not traced). The C
runtime calls of `fopen` in `yau_wav_open` come at open, on the frame
thread, before the count. None follow, because the stdio buffer is off.

M-S6, the frame thread under the same load as M-S4: `yau_play_at` and
`yau_update` per 60 Hz frame, plus, with streams,
`yau_stream_get_info` and `yau_wav_wants` for each stream and a pump
wake when one is under half. 60 s a row, 2 rounds, 8 voices.

| Row | Mean us | p99 us | max us | Render mean us |
|---|---|---|---|---|
| 4 WAV streams | 2.93, 2.70 | 13.0, 11.5 | 20, 18 | 13.77, 13.77 |
| no streams | 1.74, 1.97 | 2.6, 2.7 | 13, 8 | 9.30, 9.49 |

Bar: mean at most 5 us and p99 at most 20 us: met. The p99 with streams
is about 10 us higher. That difference was not broken down. The one
system call that streams add to the path is the pump wake
(`yrt_pump_submit` takes the pump's mutex and signals its condition
variable), which comes about once every 10 frames.

Not run: the line-in check of a stream (`tests/loopback/audio_loopback.c
--line --stream`, built, not run: the user runs the hardware checks).
WASAPI's loopback capture with a stream was not run either, because it
needs the endpoint unmuted.

## Periods and buffers (v0.3.0)

The question: why the shortest safe lead in WASAPI shared mode was about
50 ms here, and whether it can go under 10 ms. Conditions: the laptop
above, 2026-10-09, on AC power, MSVC 19.44 /O2 unless a row says gcc
(MinGW gcc 16.1 -O2), the measurement lock held for each row. Every run
played silence or a -40 dBFS tone at endpoint volume 0. "Load" is the
load of the earlier sections: 8 threads spinning at normal priority and a
60 Hz frame loop at TIME_CRITICAL that spins 8 ms of each frame.

### What the endpoint offers

`examples/audio/wasapi_periods.c` (`audio_wasapi_periods --init
--exclusive`) asks each render endpoint with
`IAudioClient3::GetSharedModeEnginePeriod` for its mix format, and
initializes (never starts) shared and exclusive streams to read the
buffer each one gets.

| Endpoint | Mix format | Device format | Engine period: default / fundamental / min / max (frames) | `GetDevicePeriod` default / min |
|---|---|---|---|---|
| Speakers (Realtek(R) Audio), the default | float, 48000 Hz, 2 ch | int 32 (24 valid), 48000 Hz, 2 ch | 480 / 480 / 480 / 480 | 10 ms / 3 ms |
| Pico Streaming Speaker, Steam Streaming Speakers, Steam Streaming Microphone (virtual) | float, 48000 Hz, 2 ch | int 16 or 32 | 480 / 480 / 480 / 480 | 10 ms / 3 ms |

No endpoint offers a shared-mode period under 10 ms. The 3 ms minimum of
`GetDevicePeriod` is exclusive mode's.

| Stream on the Realtek endpoint (initialized, not started) | Buffer frames | `GetStreamLatency` |
|---|---|---|
| shared, `Initialize` with a buffer of 0, 10 or 20 ms | 1056 (22 ms) | 0 |
| shared, `Initialize` with 30 ms | 1440 (30 ms) | 0 |
| shared, `InitializeSharedAudioStream` at 480 | 1056 (22 ms) | 0 |
| exclusive, event-driven, period 3 ms | 144 (3 ms) | 3 ms |
| exclusive, event-driven, period 10 ms | 480 (10 ms) | 10 ms |

### miniaudio's choice

In miniaudio 0.11.25, shared mode calls
`IAudioClient3::InitializeSharedAudioStream` when `GetSharedModeEnginePeriod`
succeeds and the period asked for, rounded down to a multiple of the
fundamental period and then clamped to the minimum and maximum, is at
least the period asked for. Otherwise it falls back to
`IAudioClient::Initialize` at `periods` (3) times the period. The
`AUTOCONVERTPCM` flag also blocks the IAudioClient3 path; the header never
sets it. Here the endpoint offers 480 frames only, so every period asked
for became 480: that is why 240 and 96 frames gave 480-frame callbacks
(Callbacks, above). The header got the IAudioClient3 stream (buffer 1056),
not the 1440-frame buffer, which was exclusive mode's. Nothing in the
header or in miniaudio blocks a smaller period on this endpoint: the
driver has none. On an endpoint that offers small periods, `desc.period`
must be a multiple of the fundamental period (or under the minimum, which
gives the minimum); any other value silently falls back to the default
period. The Realtek driver is the vendor's; whether Microsoft's in-box
HD Audio driver offers small periods on this codec was not tried, because
it means changing the machine's driver.

### Where the 39.5 ms went

At callback entry the stream frames written stood 1898 frames (39.5 ms)
ahead of the device position (10 minutes idle, p50; 1884 p1, 1901 p99).
miniaudio's WASAPI loop renders a block, then waits for room for it. So
each block waited one period in miniaudio, then went into the buffer
behind one queued period, then passed the engine's own pipeline (about 20
ms from the engine's pass to the position). With the period of phase
before the next callback, the lead was 50 ms.

v0.3.0 holds the render in the header's miniaudio callback until the
engine has taken the buffer down to `desc.queue - 1` periods, waiting on
the WASAPI event that miniaudio would wait on. miniaudio then finds room
at once and never waits on the event itself. A raw WASAPI loop (scratch,
gcc, 20 s), which writes at each event, gave the same steps: written
minus position after the write 2186 frames with 2 periods kept queued and
1707 with 1.

### Queue depth: lead against margin

`audio_clockstats --queue Q`; queue 0 is miniaudio's own order (the v0.2
behavior, removed in v0.3.0).

| Queue | Run | Callbacks | Interval p1 / p50 / p99 / p99.9 / max ms | Written minus position, p50 frames (ms) | Underruns |
|---|---|---|---|---|---|
| 0 (v0.2) | idle, 10 min | 60066 | 9.66 / 10.00 / 10.34 / 10.70 / 12.47 | 1898 (39.5) | 0 |
| 2 (default) | idle, 10 min | 60066 | 9.72 / 10.00 / 10.28 / 10.60 / 11.65 | 1418 (29.5) | 0 |
| 1 | idle, 10 min | 60065 | 9.70 / 10.00 / 10.31 / 10.63 / 11.73 | 938 (19.5) | 0 |
| 0 (v0.2) | load, 3 min | 18067 | 9.84 / 10.00 / 10.17 / 10.74 / 12.26 | 1895 (39.5) | 0 |
| 2 (default) | load, 3 min | 18088 | 9.84 / 10.00 / 10.17 / 10.53 / 11.63 | 1415 (29.5) | 0 |
| 1 | load, 3 min | 18086 | 9.82 / 10.00 / 10.19 / 10.66 / 12.27 | 934 (19.5) | 0 |

Render cost per callback was 2.9 to 3.4 us mean idle and 6.2 to 7.1 us
under load at every queue; the gate's wait is outside it.

The margin: `--stall-at 15 --stall MS` sleeps once in one callback. A
stall that the queue does not ride out halts the position; the table
gives the position's shift against its line after the stall (20 to 25 s
runs, with `--csv`).

| Stall | Queue 0 | Queue 2 | Queue 1 |
|---|---|---|---|
| 8 ms | ridden out | ridden out | ridden out (shift +8 frames) |
| 15 ms | ridden out | ridden out (-2 frames) | halted: -491 frames |
| 25 ms | ridden out (+4 frames) | halted: -502 frames | halted |
| 35 ms | halted: -495 frames | | |

Each period less in the queue is 10 ms less lead and 10 ms less margin.
In every load run of this note with MMCSS, the latest callback came at
most 8 ms late (an 18.03 ms interval, "final header" above); in this
session at most 2.3 ms.

v0.3.0 gave no XRUN record for any of these halts (xruns 0 in each). It
saw an underrun only when a report reached the frames written. After a
stall of one or two periods the late block is in the buffer before the
next report, so the position halts one block short of the frames written
and moves on, and every later onset time was off by the halt (10 ms)
while its record said tier 2. The 60 ms stall of M0 was seen because the
position stood at the frames written. Before v0.3.0 this took a stall of
about 30 ms; at the default it takes about 20 ms, at queue 1 about 10 ms.
v0.3.1 finds these halts (Halts, below).

### Shortest safe lead

`audio_schedule --queue Q`: 10 silent sounds per lead, leads from 200 to
5 ms; the shortest lead with no LATE record at it or any longer lead. Two
runs per queue, interleaved. Residual is fit onset minus plan for the 14
scheduled sounds of the run; every one was tier 2.

| Queue | Shortest safe lead | LATE at the next shorter lead | `yau_lead_ns()` at the handovers, min / median / max ms | Residual, min to max us |
|---|---|---|---|---|
| 0 (v0.2) | 50 ms, 50 ms | 3 and 5 of 10 at 45 ms | 49.3 / 54.5 / 59.3 | -24.7 to +10.0 |
| 2 (default) | 40 ms, 40 ms | 6 and 6 of 10 at 35 ms | 39.5 / 44.3 / 49.5 | -32.1 to +9.5 |
| 1 | 30 ms, 30 ms | 6 and 6 of 10 at 25 ms | 29.5 / 34.5 / 39.6 | -0.5 to +21.3 |

A third run with the final v0.3.0 build at the default: 40 ms, residuals
-6.8 to +26.7 us, tier 2. The residuals stay within the earlier runs'
range (the one-frame rounding allows +-10.4 us; the fit adds tens of
microseconds), so the shorter queue costs no precision. `yau_lead_ns()`
stays a conservative bound: its minimum is the measured safe lead.

Decision: queue 2 is the default. It saves 10 ms of lead, and its 20 ms
margin is more than twice the latest callback measured with MMCSS. Queue
1 saves 10 ms more, but its 10 ms margin is close to that 8 ms, so it is
opt-in. (v0.3.0 also gave as a reason that an underrun at queue 1 was not
detected; v0.3.1 detects it, and the decision stays: see Halts.) Queue 0
had a 10 ms larger margin and no fewer underruns in any run, so it was
deleted.

### Under 10 ms

Not on this endpoint in shared mode: the engine runs a 10 ms period, and
from the engine's pass to the position is about 20 ms more, whatever the
client does. The ways under 10 ms are a driver that offers small shared
periods (run `audio_wasapi_periods`), or exclusive mode on a driver that
handles it.

### Exclusive mode

Why it "opened but did not work": miniaudio's exclusive mode makes one
buffer of `periods` (3) periods, event-driven, and fills the whole buffer
at each event in three callbacks back to back. v0.3.0 asks for one
period per buffer. 60 s runs at idle, gcc builds, then `audio_schedule
--exclusive`:

| Run | Buffer | Callbacks | Interval p50 / p99 / max ms | Written minus position p50 (min to max) frames | Underruns | Shortest safe lead | Residual, 14 sounds |
|---|---|---|---|---|---|---|---|
| 3 periods of 480 (v0.2) | 1440 | 6069 | 0.10 / 81.4 / 103.7 | 5212 (-5188 to 8089) | 3, and 3 in the schedule run | none up to 200 ms | -7.1 us to +62.3 ms |
| 1 period of 480 | 480 | 6081 | 0.23 / 75.2 / 90.9 | 4602 (958 to 5715) | 0 | 125 ms | -5.2 to +7.9 us |
| 1 period of 144 | 144 | 20308 | 0.10 / 74.7 / 88.1 | 3934 (284 to 5132) | 0 | 125 ms | -7.1 to +4.4 us |

With one period the stream runs and every onset is on its plan, so the
change is kept. The callbacks still come in bursts about 75 ms apart, and
the driver holds 30 to 110 ms. A raw WASAPI exclusive loop (scratch, gcc,
10 s, event-driven, buffer prefilled before Start, MMCSS) showed the
same: at 144 frames, events p50 0.13 ms and p99 74.7 ms apart, written
minus position 1511 to 5085 frames; at 480 frames 1850 to 5417. So the
bursts are the driver's, not miniaudio's. `GetPosition` took up to 45 ms
in the miniaudio runs and 0.1 ms in the raw loop; that was not traced.

Two more raw findings, not used by the header. Exclusive mode without the
event (the client polls every 1 ms and keeps 2 periods of 144 frames in
the buffer) ran smoothly, with written minus position 583 frames (12 ms)
p50; miniaudio has no such mode. And in exclusive mode the position
counts the silence of an underrun: with 1 period kept, it ran up to 50778
frames past the frames written. Exclusive mode stays opt-in, tier 3
(the loopback capture cannot see it), and on this laptop it is slower
than shared mode.

### Files

`examples/audio/wasapi_periods.c` (the probe), `audio_clockstats
--queue --long`, `audio_schedule --exclusive --period --queue` and its
leads from 200 down to 5 ms. The core test checks that desc.queue reaches
the device and the caps (0 means 2), the refusal of values out of 0..2,
and the gate's threshold (`YAU__QUEUE_PAD`); the gate's wait and the
exclusive buffer run only on hardware. Mutations: 7 more in
`tests/mutate/audio.toml` (11 in all), 11 killed.

## Exclusive mode compared with cave-audio

The question: the user's cave-audio project (github.com/aforren1/cave-audio,
GPL-3.0) has a WASAPI exclusive sink, `src/sink/wasapi_sink.cpp`. Does
its setup avoid the bursts of "Exclusive mode" above on this laptop?
Conditions: the laptop above, 2026-10-13, AC power, the speaker endpoint
(Realtek(R) Audio behind Intel SST, muted at volume 0), MinGW gcc 16.1
-O2, the measurement lock held for each 30 s run, load at the lock 0 to
20 %. Every run except the `--tone` runs wrote silence.

### The setups

`tests/probe/wasapi_exclusive/wasapi_exclusive_probe.c` makes each choice
a switch. `--preset cave` is cave-audio's sink, `--preset raw` is the raw
loop of v0.3.0. No code is taken from cave-audio; the choices come from
reading it.

| Choice | cave-audio | ysp/audio.h (miniaudio 0.11.25) | Raw loop (v0.3.0) |
|---|---|---|---|
| Interface | `IAudioClient::Initialize` | the same | the same |
| Driving | the event (`AUDCLNT_STREAMFLAGS_EVENTCALLBACK`) | the event | the event |
| Period and buffer | the minimum of `GetDevicePeriod` (3 ms, 144 frames) for both | `desc.period` for both (one period per buffer since v0.3.0) | the period asked for, for both |
| `AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED` | `GetBufferSize`, a new client, a second `Initialize` | the same | not handled |
| Format | the first of float32, int32 (32 valid), int24 (packed), int16 that `IsFormatSupported(EXCLUSIVE)` takes: int24 here | `PKEY_AudioEngine_DeviceFormat`: int32 with 24 valid bits | the device format |
| Prefill | one buffer, `AUDCLNT_BUFFERFLAGS_SILENT` | miniaudio's | one buffer, silent flag |
| Thread | created before `Start`, COM (MTA) on it | miniaudio's | created after `Start`, no COM call |
| MMCSS | "Pro Audio", no priority call | "Pro Audio" | "Pro Audio" |
| At each event | `GetBuffer` of the whole buffer, `GetPosition`, the render, `ReleaseBuffer` with flags 0 | the whole buffer in callbacks of one period | the whole buffer with the silent flag, then `GetPosition` |
| Timer resolution | not changed | not changed | `timeBeginPeriod(1)` |
| Latency it reports | `GetStreamLatency` plus the buffer plus one block (352 frames at a 64-frame block) | the fit of the positions | none |

cave-audio's docs give 352, 416 and 544 frames of exclusive latency on a
Realtek endpoint at blocks of 64, 128 and 256 frames. Those are the
formula above, not a measurement. Its tests do not record callback
intervals or the queue behind the position. Its docs also say that the
format walk stopped at int24 and that the driver gave 144 frames at every
request: the same as here.

### Event-driven

"Lead needed" is the time from one wake to the play time of the first
frame the next wake writes, from a line fitted to the `GetPosition`
pairs: the shortest safe lead of a client that takes no time. "Back to
back" is a wake less than a quarter period after the one before it.

| Run | Format | Buffer | Interval p50 / p99 / max ms | Back to back | Written minus position min / p50 / max frames | Lead needed p50 / max ms |
|---|---|---|---|---|---|---|
| cave, 144 (1) | int24 | 144 | 0.13 / 74.6 / 76.9 | 8717 of 9666 | 1566 / 4094 / 5133 | 85.3 / 107.0 |
| cave, 144 (2) | int24 | 144 | 0.22 / 74.6 / 77.1 | 8647 of 9660 | 1511 / 4117 / 5085 | 85.8 / 106.0 |
| cave, 480 | int24 | 480 | 0.21 / 75.3 / 83.3 | 2099 of 2902 | 1853 / 4452 / 5420 | 92.8 / 113.0 |
| raw, 144 | int32 (24) | 144 | 0.52 / 36.8 / 77.1 | 5202 of 9663 | 1508 / 4932 / 5085 | 102.9 / 106.0 |
| raw, 480 | int32 (24) | 480 | 7.01 / 75.1 / 80.0 | 1257 of 2895 | 1177 / 4449 / 4744 | 92.8 / 98.9 |
| `audio_clockstats --exclusive --period 144` | int32 (24) | 144 | 0.16 / 74.8 / 86.2 | | 286 / 3993 / 5132 | |
| `audio_clockstats --exclusive` | int32 (24) | 480 | 0.35 / 75.1 / 89.2 | | 958 / 4686 / 5419 | |

The wakes come in groups of up to 27 (81 ms of audio at 144 frames), with
gaps of up to 77 ms between them. Then one setting of the cave preset at
a time, at 144 frames:

| Change from the cave preset | Lead needed max ms | Written minus position max frames |
|---|---|---|
| none (two runs) | 107.0, 106.0 | 5133, 5085 |
| the device format (int32, 24 valid) | 105.9 | 5085 |
| `AUDCLNT_BUFFERFLAGS_SILENT` in place of zeros | 106.0 | 5085 |
| `GetPosition` after `ReleaseBuffer` | 105.9 | 5084 |
| `Start` before the thread | 106.0 | 5086 |
| no MMCSS | 106.0 | 5085 |
| no prefill | 109.9 | 5276 |
| `timeBeginPeriod(1)` | 106.0 | 5086 |
| no COM call on the thread | 106.0 | 5086 |
| `AUDCLNT_STREAMOPTIONS_RAW` (`IAudioClient2`) | 106.0 | 5085 |
| 8 threads spinning | 106.0 | 5085 |
| a -40 dBFS tone; the tone gated 100 ms on and off | 106.0; 106.0 | 5084; 5085 |

No client setting changes the bursts or the queue. The position itself
is a clean clock in every run: the line through the `GetPosition` pairs
runs at 48000.22 frames/s (+5 ppm), with a residual of 6 us p50 and 19
us p99 (54 us max in one run, 191 us in another), and the stamp is 15 to
390 us after the wake (p1 to p99). The driver holds what the client
writes; it reports where it is correctly.

### Timer-driven

Exclusive mode without the event (`--poll`): `Initialize` with no flags,
a buffer duration and the 3 ms period; the thread calls `Sleep(1)` with
`timeBeginPeriod(1)` (wakes at 2.0 ms p50, 2.7 ms p99, 5.5 ms max) and
keeps a number of frames in the buffer. Neither cave-audio nor miniaudio
has this mode.

| Run | Format | Buffer granted | Kept frames | Written minus position min / p50 / max frames | Lead needed max ms |
|---|---|---|---|---|---|
| cave (four runs: buffer 288 or 960 asked, 8 threads spinning, gated tone) | int24 | 2048 | 288 | 1034 to 1103 / 1127 to 1191 / 1213 to 1263 | 25.5, 26.5, 26.4, 26.5 |
| cave, the silent flag | int24 | 2048 | 288 | 997 / 1095 / 1166 | 24.4 |
| raw, the format walk | int24 | 2048 | 288 | 954 / 1040 / 1118 | 23.5 |
| raw (two runs) | int32 (24) | 512 | 288 | 2604 / 2693 / 2783; 2657 / 2743 / 2826 | 58.1, 59.1 |
| cave, the device format | int32 (24) | 512 | 288 | 2606 / 2690 / 2783 | 58.1 |
| cave | int24 | 2048 | 480 | 1954 / 2059 / 2126 | 44.6 |
| cave | int24 | 2048 | 192 | the position passed the frames written at 14056 of 14557 wakes | |
| cave, no `timeBeginPeriod` (15.6 ms wakes) | int24 | 2048 | 288 | the position passed the frames written at every wake | |

With no event the stream runs smoothly: no groups, and the driver holds
about 18 ms past the kept frames at int24 and about 50 ms at int32 with 24
valid bits. So here, and only here, cave-audio's format choice matters:
int24 instead of the device format takes 33 ms off the lead.

### Through ysp/audio.h

`audio_schedule --exclusive`, the same day: at 480 frames, one run gave
125 ms as the shortest safe lead (the v0.3.0 value; 14 residuals -4.8 to
+837.6 us). Two more runs at 480 and two at 144 gave LATE records at
every lead up to 200 ms, 14 to 37 XRUN records before the first sound and
447 to 773 by the end. `audio_clockstats --exclusive` (no sounds) gave 0
XRUN records at 144 and at 480. The probe saw no position past the frames
written in any event-driven run. Traced in "Exclusive start (v0.5.1)":
both programs reach a state of real underruns in about half of the
opens, because miniaudio starts the stream on an empty buffer; v0.5.1
writes one silent buffer before Start.

### Conclusion

cave-audio's setup is not better on this laptop: in event-driven
exclusive mode it gives the same groups of wakes, the same 1500 to 5100
frames behind the position and the same 106 ms lead as the raw loop and
the header. Each of its differences from the raw loop, one at a time,
changed nothing. cave-audio did not see it because it reports a latency
from a formula and does not measure the position against the frames
written. On this endpoint that formula (7.3 ms at a 64-frame block) is
low by at least 24 to 100 ms (the frames behind the position alone), and
the error changes from wake to wake, so no constant corrects it.

The cause is the driver's event-driven exclusive path, not exclusive
mode as such: without the event the same driver runs smoothly. The
earlier "Exclusive mode" note gave 583 frames (12 ms) for this mode in a
10 s run; these 30 s runs give 1130 frames at int24 and 2690 at the
device format.

No change to `ysp/audio.h` or its miniaudio config. miniaudio's exclusive
mode is event-driven only and opens at the device format, so no config
reaches the timer-driven int24 path. That path would need WASAPI code in
the header: a 1 ms timer, `timeBeginPeriod(1)`, and its own format walk.
Its raw lead (23.5 to 26.5 ms, with 288 frames kept) is 3.5 to 16.5 ms
under shared mode's 30 ms (queue 1) and 40 ms (queue 2) through the
header, before the header's own cost, and its margin is small: 192 frames
kept underran at almost every wake. Shared mode stays the default;
exclusive mode stays opt-in, tier 3. The XRUN records of
`audio_schedule --exclusive`, above, are answered in "Exclusive start
(v0.5.1)".

Run it: `sh tests/probe/wasapi_exclusive/run.sh` (the cave and raw
presets at both periods), or the probe with one option changed.

## Halts (v0.3.1)

The problem (Queue depth, above): a stall of a period or two halts the
WASAPI position short of the frames written, so v0.3.0 saw no underrun,
and every later onset time was off by the halt while its record said
tier 2. Conditions: the laptop above, 2026-10-09, AC power, MSVC 19.44
/O2, the measurement lock held for each run.

### What a halt looks like

In the v0.3.0 stall runs (`audio_clockstats --csv`), against a line
through the reports of the second before the stall:

| Stall, queue | Report of the stalled callback | Next reports |
|---|---|---|
| 20 ms, queue 1 | position at frames written minus 480, +0.4 ms | moved 4 frames in 10 ms, then +10.3 ms late, and stay there |
| 25 ms, queue 2 | position at frames written minus 480, 4.1 ms early | one report that did not move, then +10.3 ms late |
| 35 ms, queue 0 (v0.2) | the same, 4.0 ms early | +10.3 ms late |

So after a halt every report is late by the halt, for good. Without a
halt, over the long runs below, no report was more than 0.72 ms late
against a least-squares line through its own 10 s, and the least late of
any 3 moving reports in a row was at most 0.23 ms late.

### The rule

A moving report (its position past the last one) late against the fit
by more than half a period (5 ms here) starts a run. Three in a row are
a halt; any report that is not late ends the run. Until the third, the
reports stay out of the fit and confirm no onset. Then:

- one XRUN record: `u.i64[2]` the halt in ns, the least late report of
  the run but its first (the first can be the halt half over: the
  position moved, then stood); `u.i64[3]` the position of the first late
  report; counted in `caps.xruns`;
- the fit starts over from that report, at once, as after any underrun;
- every sound in flight is flagged XRUN, UNCONFIRMED, tier 3, and gets
  its time from the new fit.

The check runs only while the fit is ready, so not for 0.5 s after open
or after a restart. Three reports and half a period are what the data
above allow: one late report can be a call preempted between the
position and its stamp, and 5 ms is 7 times the latest report measured
without a halt. A shorter run was not needed: every halt here was found
49 to 70 ms after the stall.

At queue 2, a 20 ms stall made the stalled callback's report 9.3 ms
early (the position jumped to the frames written minus 480, then
stood 19 ms): the existing check for early reports writes an XRUN record
for it, and the halt that follows continues that record (the same aux)
and is not counted again.

### Catch rate

`audio_clockstats --stall-at 3 --stall-every 3 --stall MS --csv`, 63 s,
21 stalls a run. A stall halted the position when the reports from 0.3
to 1.3 s after it were off the line of the second before it by more than
2.5 ms (median report).

| Stall | Queue 1: halted, found | Queue 2: halted, found |
|---|---|---|
| 5 ms (0.5 period) | 0 of 21, no record | 0 of 21, no record |
| 10 ms (1 period) | 21 of 21 (halt 10 ms), 21 | 0 of 21, no record |
| 15 ms (1.5 periods) | 21 of 21 (10 ms), 21 | 0 of 21, no record |
| 20 ms (2 periods) | 21 of 21 (20 ms), 21 | 21 of 21 (10 ms), 21 (an early record first) |
| 30 ms (3 periods) | 21 of 21 (30 ms), 21 | 21 of 21 (20 ms), 21 |

126 of 126 halts found, no record for the 84 stalls the queue rode out.
Each found 49 to 70 ms after the stall. The halt in the record minus the
position's shift: -0.19 to +0.36 ms (median +0.11). A stall at queue 1 is
ridden out at 5 ms (and at 8 ms in v0.3.0) and halts at 10 ms; at queue 2
it is ridden out at 15 ms and halts at 20 ms.

### False records

The long runs of v0.3.0, again, with the rule: 10 minutes idle and 3
minutes under load (8 spinning threads, a 60 Hz frame loop spinning 8 ms
and playing a sound each frame) at queue 2 and at queue 1, 156,325
callbacks: 0 XRUN records. Exclusive mode (480 frames, 60 s, callbacks
in bursts about 75 ms apart): 0 records. `audio_schedule` again: shortest
safe lead 40 ms at queue 2 and 30 ms at queue 1, as in v0.3.0; every
onset tier 2, residuals -53.2 to +9.3 us at queue 2 and -6.7 to +0.8 us
at queue 1.

### The onsets a halt affects

`--frame-work 0` plays a sound each frame (lead plus 20 ms) through 21
halts a run. Truth for the time of a frame: a least-squares line through
the reports from 0.3 s after its halt to the next stall. Offsets are p1 to
p99 against that line, whose mean report lateness puts every onset about 130
us early, flagged or not.

| Run | Flagged XRUN, tier 3 | Their time against the line | Not flagged |
|---|---|---|---|
| Queue 1, 10 ms stalls | 63 (3 a halt), residual +9.99 to +10.44 ms | -150 to +161 us | 3679 tier 2, -230 to +98 us; 34 LATE |
| Queue 2, 20 ms stalls | 105 (5 a halt) | 80 of them -147 to +131 us; 25 of them -10.49 to -10.07 ms | 3636 tier 2, -261 to +85 us; 35 LATE |

At queue 1 every flagged onset has the new timing: its residual says the
sound played 10 ms after its target, and its time is right. At queue 2,
80 of the 105 do too; the other 25 completed on the early report, before
the halt was found, with the old fit's time, 10.1 ms before the line.
They are frames the position passed in its jump; whether they reached
the output before or after the halt is not known (no loopback ran), and
their records say XRUN, tier 3. One sound a halt (21 a run) became LATE:
its target came before the first frame the new timing could reach. No
tier 2 onset's time moved with a halt.

### Queue 1 stays opt-in

The rule makes an underrun at either queue visible and its data correctly
labeled, but the sound still has a gap of a period or more. So the
choice is still lead against margin: queue 1 saves 10 ms of lead (30
against 40 ms), and its margin, 8 to 10 ms of callback lateness, is at
the latest callback measured with MMCSS (8 ms late); queue 2's, 15 to 20
ms, is twice that. In this session no callback was more than 2.2 ms late
(18,086 under load at queue 1, 0 underruns), which is not enough to call
8 ms the worst case. Queue 1 stays opt-in, for a machine whose
`audio_clockstats --queue 1` under the experiment's load shows no
callback 8 ms late.

### Tests and files

The scripted device of the core test gained the WASAPI halt: the engine
reads `halt_pipe` frames ahead of the position, so a late block halts the
position that far short of the frames written, for whole periods, and its
report reads the position standing (on time, late, or ahead); and stale
reports, late by 9 ms with no halt. `test_halt` checks halts of 1, 2 and 3
periods (a sound planned before the halt on a frame it moved: XRUN,
UNCONFIRMED, tier 3, its time within 60 us of the truth; the record's
halt within 60 us; one count; a later sound on the truth's frame, tier
2), a stall the queue rides out (no record), the early report before a
halt (two records, one count), two stale reports in a row and four
single ones (no record, the sound they pass tier 2). Mutations: 9 more in
`tests/mutate/audio.toml` (20 in all), 20 killed. `audio_clockstats
--stall-every` repeats the stall and lists every XRUN record.

## Units, open and close, messages (v0.4.0)

v0.4.0 applies the repository conventions (README.md, Conventions). No
rule of the mixer, the fit or the plan changes.

- **Desc time fields end in `_ns`.** `yau_play_desc.at_ns` and the
  synthesis descs' `dur_ns` and `ramp_ns`. They were `int64_t` ns
  already, so only the names change: code that wrote `.dur = 0.1` now
  fails to compile. `YAU_S()` and `YAU_MS()` are gone; ysp/rt.h's
  `YRT_S()` and `YRT_MS()` are the same macros. The record's fields
  (`target`, `onset`, `residual`, `rendered_at`) keep their names: the
  caller only reads them, and they are `int64_t` ns.
- **`yau_stream_open()` and `yau_stream_close()`.** `yau_stream_init()`
  took a desc and the ring, which is what open means. The stream has no
  message buffer: it is four cache lines, one per thread that writes it,
  and a message would add a fifth for one writer. Its open writes the
  owner's `yau_error()`.
- **Close never fails.** `yau_stream_release()` and `yau_wav_close()`
  returned `YAU_ERR_BUSY` while the device still played the stream, and a
  caller that ignored the code freed memory the device still read. Now
  close cancels the play and waits for the device to end it. The device
  stores ENDED after its last read of the stream, so when close sees
  ENDED, the struct and the ring are free. The wait is the device's
  buffer and two periods, from 20 ms to 1 s. A device that does not
  answer in that time (it stopped, or a CUSTOM device whose blocks run
  on the closing thread) gets the stream detached with its memory in
  place, because the device can still read it. An arena ring then stays
  held until `yau_close()`. ysp/video.h already waited for the device
  before it closed the soundtrack, and it still does.
- **Messages.** Every call of the frame thread that fails writes
  `yau_error()` with the call's name, unless the call wrote a more
  specific message first (a counter in the handle tells). The producer's
  calls run on another thread and return codes only, because a write to
  the handle's message would race with the frame thread.
  `yau_stream_sample_at()` and `yau_stream_time_of()` take a non-const
  handle for it. `yau_wav_open()` returns `bool`; its code is in
  `w->error_code`, which ysp/video.h reads to tell an unreadable file
  from a refused one.

Checked on 2026-10-10 (Windows 11, MinGW-w64 gcc 16.1 and MSVC 19.44,
the scripted device on a virtual clock): `tests/adapt/audio_test.c`
passes, with a new test of close on a playing stream (the bound in
virtual time, the hold kept, the next block ending the play) and of the
messages. The USAGE blocks compile as C99 and C++17. Mutants `conv-01`
to `conv-03` are caught.

## The Web Audio path (v0.4.1)

[web.md](web.md), "Audio: what the records say", has the measurements and
what a browser can claim; this section has the design decisions that
touch the core.

- **Reports, not callbacks.** A browser's `getOutputTimestamp()` is a
  position report in WASAPI's sense (a frame at the output, at a time), so
  the web device feeds it as `tick.pos` and the fit is least squares on
  reports. A page's timer reads it every 10 ms on the main thread, where
  the AudioContext lives; every block passes the newest pair, and one that
  has not moved feeds nothing, as on WASAPI.
- **No callback points.** A web block without a report adds no fit point
  (`web-02`). The first blocks have none at or past stream frame 0, and an
  AudioWorklet's entry time comes from `Date.now()` in 1 ms steps (its
  scope has no `performance.now()`, and `yrt_now_ns()` reads 0 there);
  mixed into a fit of reports, those points moved every plan. Only a
  device with `YAU_TIER_WEB` and `YAU_POS_DEVICE` takes this rule, so
  WASAPI and the null device are unchanged.
- **Two browsers, two readings.** Chrome 154's pairs lie within 0.15 ms
  of a line; Firefox 157's spread over 6 ms (its `contextTime` steps with
  its 512-frame callback, its `performanceTime` follows the read) and are
  stamped `outputLatency` before the read. The device keeps the lower
  envelope (a read at most 0.5 ms above the least late of the last 32
  reads; v0.5.2 moved it from the blocks to the reader, see
  [Web envelope](#web-envelope-v052)) and puts `outputLatency` back where
  a pair is that old. Both rules are in the device's JavaScript, not the
  core: a core rule on report
  spread (the halt rule's half period, 1.3 ms at 128 frames) restarted
  Firefox's fit 41 times in one run before them.
- **One tier.** Every web onset is `YAU_TIER_WEB` (5), confirmed or not
  (`web-01`): confirmation by a browser's own estimate does not make it
  better than tier 3, and an unconfirmed one is not worse than the
  estimate.
- **Waits yield.** On the main thread `yau_open()`'s warm-up and
  `yau_wait()` sleep through `emscripten_sleep()`: a busy wait there would
  stop the ScriptProcessorNode's callbacks and the timer that reads the
  reports. ysp/screen.h's web backend already needs ASYNCIFY or JSPI, and
  miniaudio's AudioWorklet path sleeps the same way at init.
- **The project's format.** The AudioContext is asked for the project's
  rate and channels; the browser converts to the device unseen, so the
  strict open's rule (no conversion) holds only up to the browser.
- **Tests.** `test_web_tier` in `tests/adapt/audio_test.c` runs the scripted
  device as a browser's: tier WEB, a report in one block of 4, entry times
  of 0. The sound lands on the truth's frame, confirmed and tier 5, and an
  unconfirmed one is tier 5 too. `tests/compile/audio.c` checks the tier's
  value. Mutants `web-01` and `web-02` are killed. The JavaScript and the
  rest of the device run only in a browser (`examples/web/av_sync.c`).

## Capture (v0.5.0)

v0.5.0 adds an input on the rig clock: `yau_capture`. This chapter has two
how-to guides, a reference table, the design notes and what was measured.
The manual is the CAPTURE, DETECTORS and WAV OUT sections of the header.

Conditions for every measurement in this chapter: the laptop of this note,
2026-10-12 and 13, on AC power, the measurement lock held for each run
(the guard script; its load figure is the CPU load when the run started),
miniaudio 0.11.25, MinGW-w64 gcc 16.1 -O2. The input is "Microphone Array
(Intel Smart Sound Technology for Digital Microphones)", the laptop's own
microphones behind the SST DSP: in shared mode float, 48000 Hz, 4
channels, a 480-frame period and a 1056-frame buffer; in exclusive mode
16 bits, 48000 Hz, 2 channels. Nobody spoke during the runs: the shared
input read -88 dBFS RMS (the endpoint's processing), the exclusive one
-70 dBFS RMS. No cable, no second interface and no TTL into an input
were available, so no number here is an input latency against a
reference. One run window was disturbed by another worker's browser
(Measurements, the note under the stall table).

### How to record a spoken response

`examples/audio/voice_rt.c` is this guide as a program (`--sim` runs it
without hardware).

1. Open the output and the input. Open the input with
   `yau_capture_desc.format.sample = YAU_S16` if it may run in exclusive
   mode, where microphones give 16 bits.
2. Wait until both fits are ready: `yau_capture_get_info()`'s
   `fit_ready`. `yau_capture_open()` waits for it already, a CUSTOM device
   does not.
3. For each trial, play the stimulus with `yau_play_at(t)`, and get the
   capture frame of `t` with `yau_capture_frame_at(t)`.
4. Each frame of the frame loop, read reader 0 with
   `yau_capture_acquire()` and `yau_capture_release()` (or
   `yau_capture_read()`). Keep the trial's frames if you save them. Feed
   `yau_vkey_feed()` from the frame where you start to listen. On
   speakers, the stimulus comes back through the microphone: listen from
   after its end.
5. When the voice key gives `YAU_VKEY_ON`, the voice onset is
   `yau_capture_time_at(ev.frame)`. The RT is that time minus the
   stimulus's onset from its record (`yau_wait()`).
6. Between trials, write the trial's frames with `yau_wavw_open()`,
   `yau_wavw_write()` and `yau_wavw_close()`. Write the first frame's
   capture frame number to your data file, so each sample has its time.
7. Subtract the loop's latency from the RT, or set the input's
   `desc.offset_ns` to minus the input's share of it, measured as in the
   next guide. Until you do, the RT holds the output's pipeline and the
   input's: 36.6 ms through the air on this laptop (shared output,
   exclusive input; Measurements).

For a long recording, open the input with `readers = 2` and let a
`yrt_pump` (reader 1) call `yau_capture_save()` into one WAV file while
the frame thread runs the voice key on reader 0. The file then has
silence where frames are missing, so its sample s is capture frame
first + s.

### How to measure the output-to-input latency

`examples/audio/loopback_latency.c` plays clicks (12 frames at -20 dBFS,
400 ms apart), finds each one in the input with `yau_edge`, and reports
the input fit's time of the edge minus the output fit's onset, per click.

With a cable (hand steps; this laptop had none):

1. Connect the line output to a line input with a cable. On a USB or
   PCIe interface, use its own output and input: one converter clock.
2. In Sound settings, set both endpoints' Default Format to 48000 Hz.
   Set the input's level so that a -20 dBFS click reads between -30 and
   -6 dBFS in the input.
3. Run, for the shared and the exclusive output against the same input:

       audio_loopback_latency --device "OUT" --in "IN" --paths --clicks 200 --csv lat.csv

   and for one duplex device, which needs both on one interface:

       audio_loopback_latency --device "OUT" --in "IN" --duplex --clicks 200

4. Read the median, p1 and p99 per path. Two fits of two clocks are
   compared: the program prints each fit's drift. On one converter clock
   the drifts agree within the fits' own noise.
5. The median is the whole loop: output pipeline, converter, cable,
   input pipeline. To split it, put a TTL from the trigger output into a
   second input channel at each target (`tests/loopback/audio_loopback.c
   --line --ttl-ch C --ttl-dtr PORT`): both edges are on the input's
   converter clock, so the input's latency cancels and the output's is
   left. The input's share is the loop's median minus that. Set the
   input's `desc.offset_ns` to minus the input's share and the output's
   `desc.onset_offset_ns` to the output's.
6. For the first sound after a silence (rig_spec.md section 13), on each
   output path:

       audio_first_sound --device "OUT" --in "IN" --gaps 1,10,60

   A path that gates on digital silence shows a later onset and a lower
   level for the first sound than for the repeat.

Acoustic, speaker to microphone: the same program with the Windows
endpoint options, which set the volume and mute for the run and put them
back after it:

    audio_loopback_latency --unmute --volume 0.2 --in-unmute --distance-cm CM

The air adds 2.9 us per millimeter (343 m/s).

On Linux (hand steps; not run with a cable): AUTO is ALSA exclusive on
the default card on both sides, so no option names a backend. The
Windows endpoint options do nothing there; set the levels with
`amixer` instead, for example `amixer -c 0 sset Master 30%` and
`amixer -c 0 sset Capture 50% cap`, and read them back with
`amixer -c 0 contents`. Then:

    audio_loopback_latency --clicks 200
    audio_loopback_latency --duplex --clicks 200

With no cable, the sink's monitor checks the two PulseAudio fits against
each other (not a latency; "Linux: capture", "The digital loopback"):

    audio_loopback_latency --backend pulse --s16 --rate 48000 --in SINK.monitor --edge-db -60

### Reference

| Call | Thread | What it does |
|---|---|---|
| `yau_capture_open(c, d)`, `yau_capture_close(c)` | frame | An input alone: open, start, wait for the fit (0.5 s); stop and free the ring |
| `yau_desc.capture`, `.capture_desc` | frame | DUPLEX: `yau_open()` opens one device that plays and records |
| `yau_capture_update(c)` | frame | The device thread's fits into the frame thread's copy |
| `yau_capture_acquire(c, r, &n, &first, &gap)`, `_release(c, r, n)` | reader r | The contiguous frames a reader has not released; hand them back |
| `yau_capture_read(c, r, dst, max, &first)` | reader r | Copy and release, up to a gap |
| `yau_capture_save(c, r, wavw, max)` | reader r | To a WAV file, with silence for gaps |
| `yau_capture_time_of(c, F)`, `_time_at(c, f)`, `_frame_at(c, t)` | frame | Capture frame to ysp_rt ns and back, from the fit plus `offset_ns` |
| `yau_capture_get_info(c, &in)`, `_describe(c, buf, cap)` | frame | Format, fit (source, drift, spread, points, ready), tier, counts |
| `yau_capture_block(host, in, n, tick)` | device | The device side, for a CUSTOM input |
| `yau_vkey_init`, `yau_vkey_feed` | any | Voice key |
| `yau_edge_init`, `yau_edge_feed` | any | Click finder |
| `yau_wavw_open`, `_write`, `_close` | one | WAV writer |

| Record (`YRT_SRC_AUDIO`) | Fields |
|---|---|
| `YAU_EV_CAP_OPEN` (9) | i32[0] rate, [1] channels, [2] input format, [3] period, [4] buffer, [5] exclusive, [6] duplex, [7] backend, [8] position source |
| `YAU_EV_CAP_FIT` (10) | as `YAU_EV_FIT`: t_ns t0, aux generation, i64[0] W0, f64[1] frames per second, f64[2] spread ns, u32[6] points, u32[7] source |
| `YAU_EV_CAP_XRUN` (11) | i64[0] the frame where the count goes in, [1] frames lost (0: not known, the fit started over), [2] the first frame that may still carry a number from before the loss |
| `YAU_EV_CAP_DROP` (12) | i64[0] the first frame dropped, [1] frames dropped |
| `YRT_KIND_CLOCK` (`YRT_SRC_RT`), aux 0x41430000 + device index | once a second: u64[0] the reported position in capture frames, t_ns its stamp |

### Design: the fit of an input

An input has its own clock, as an output has. The header fits it the
same way: one point per bucket (200 ms of reports, 50 ms of callbacks),
its least late, a window of 1024 points, a refit each second, the slope
from 5 s of points on. `yau__refit_pts()` is the output's refit, shared;
only the points differ.

- From callbacks the point is (the frame after the block, the callback's
  entry). A block can reach the callback only after its last frame was
  recorded, so the entry is late and never early, as an output's
  callback is: the lower envelope fits it.
- From reports the point is (a position, its stamp). WASAPI's capture
  client has an `IAudioClock` too. Microsoft documents its position as
  "the sample that is currently being recorded".

What a capture report is on this laptop, from the scratch probe and
`audio_capstats` (shared mode, 10 s to 3 min):

| Quantity | Result |
|---|---|
| The position's step between blocks | 480 frames or 0: one engine pass each 10 ms |
| The stamp's step | every other pass: each 20 ms, at a pass where the position also moved |
| The stamp's age at the block | 10.2 to 21.3 ms |
| Position minus the frame after the block | 0 or 224 frames: miniaudio hands a 480-frame packet over as 256 + 224 (its stack buffer holds 256 frames of 4 channels) |
| Reports with a new stamp, against a least-squares line, 10 s | 79 us sd; +3.08 ppm |
| All reports, against the same line | not a line: a report between two stamps pairs a new position with the old stamp, 10 ms off |

So the header uses a report only when its stamp is new. Over 3 minutes
idle and 3 under load (8 spinning threads), no new-stamp report was more
than 1.2 ms off the final fit (p99 226 us idle, 149 us under load), with
no stall.

In exclusive mode (16 bits, 2 channels), the stamp moves with every
block, 10.0 to 10.2 ms old, and `GetStreamLatency` claims the period (10
ms at 480 frames, 3 ms at 144).

### Design: halts and losses

The first capture design looked for a loss as the position running ahead
of the frames handed over (backlog q), the way a WASAPI output's
position counts the silence of an exclusive-mode underrun. Measured, the
microphone does not do that. Stalls injected into the capture block, 60,
70 and 81 ms, against a 1056-frame (22 ms) buffer:

| What | Result |
|---|---|
| q after the stall | 800, 672 and 992 frames, back to a period's split within 3 blocks |
| The new-stamp reports after it | 47.9 to 48.1 ms late against the line before it, for good |

So the position stood for 48 ms while nothing was recorded, and the
frames on either side of that are 48 ms further apart than their numbers
say. In exclusive mode the position does count the lost frames: each 60
ms stall raised the backlog by 2400 frames for good. That is the output's HALT, seen from the input. The first build
without a rule for it set every later report aside (more than half a
period off the fit), the fit stopped at 8 or 9 points, and the capture
times were off by 0.35 to 3.7 s at the end of 40 s runs with stalls of
60 to 300 ms every 3 s.

The rules, in order of what they see:

- Three new-stamp reports in a row late by more than half a period or 5
  ms are a halt of the least delay but the first report's. The capture
  frames jump by it (a LOST gap) and the position is counted on by it.
  The first report can be the halt half over: after each 60 ms stall it
  was 38 ms late and the next ones 48, and a rule of two reports counted
  each stall as two halts (1828 and 480 frames). None was more than 1.2
  ms late without a stall here, against the 5 ms threshold.
- q at least a period over its floor in every block for 200 ms is a loss
  of the excess in whole periods: a device whose position counts what it
  could not deliver. Not seen here; the scripted input checks it.
- Without reports, blocks later than the fit by more than half a period
  in every block for 200 ms are a loss of the least of those delays. A
  backlog drains in a few blocks; a halt keeps every later block late.
- A device that flags a gap in its tick restarts the fit.

After every counted loss the fit starts over. A first build kept its
points and shifted the numbering instead; with a stall every 3 s, counts
off by up to 20 frames left steps in the window, and the fitted slope
came out at +68 ppm (+9 to +68 over six runs) against the device's +4.6.
The frames handed over between a loss and its finding keep their old
numbers. The record says from which frame: from the halt rule, three
stamps (40 to 60 ms); from the others, 200 ms.

### Design: the ring

One producer (the device thread), one or two readers, an index per
reader on its own cache line, acquire loads and release stores only. The
device writes a block only into slots that every reader has released;
when the ring is full it drops the new frames, not the old ones. Two
other designs were not taken:

- Overwrite the oldest and let a reader find out: a reader can copy a
  slot while the device writes it. Telling that from the index after the
  copy needs fences around plain memory accesses, which C99 does not
  have and ThreadSanitizer reports as races.
- A ring per reader: a second copy of every block on the device thread.

A dropped run is a gap: its entry (the ring position where writing
resumed, the frames missing, the kind) goes into a 64-entry queue before
the write index passes it, so a reader that sees the frames after it sees
the gap. The capture frame numbers count the missing frames, so the fit,
which is on device frames, is not touched by a drop, and a saved file
keeps its timeline with silence. A gap that finds the gap queue full
waits and grows; nothing is overwritten.

Cost of `yau_capture_block` per block (conversion, ring, fit), MinGW gcc
-O2, from block entry to its end: shared mode (4 channels, float, 224 or
256 frames) 1.5 us mean, 8.1 us p99 idle; 2.2 us mean, 11.4 us p99 under
load. In exclusive mode the measured span holds `GetPosition()`: 30 us
mean, 61 us p99 at 480 frames.

### Design: duplex

`yau_desc.capture` opens one miniaudio device of type duplex. On WASAPI
miniaudio runs both clients on one thread: it reads a capture packet
(waiting on the capture event), calls the data callback with the input
and an output block of the same size, then writes the output block
(waiting for room). The header's callback hands the input to the capture
handle, then renders. So the input paces the device thread, and the
output's queue gate (QUEUE), which waits on the output's event, is off:
`caps.queue` is 0. Each side keeps its own fit from its own client's
reports. On the laptop, the speakers (Realtek) and the microphones (SST)
are two endpoints.

### Design: the detectors

Both detectors run on frames and frame numbers, not times, so they are
deterministic: the same samples in any blocks give the same events
(checked with blocks of 1, 7, 256, 480 and 4096 frames). Times come after,
from the input's fit, at the interpolated frame.

The voice key's RMS is a running sum of squares in double over a ring of
the window's squares, summed again each time the ring wraps, so it does
not pick up rounding over hours. The onset is the frame where the RMS
crosses on_db, interpolated between the two frames around it. That
frame is late against the sound's true start by the time the RMS needs to
reach the level, which depends on the sound's rise and level. It is the
same rule as a hardware voice key with a threshold, and a fixed rule:
an analysis can model it. PTB's SimpleVoiceTriggerDemo takes the first
sample over a threshold, without RMS or hysteresis; it fires on a click.

The click finder has no window: the first frame over the level after
one under it, interpolated, then a dead time. On a ramp through the
level it returns the exact crossing (checked to 1e-6 frames).

### Measurements

Tool: `examples/audio/capstats.c` (`audio_capstats`), the input alone
unless the row says duplex. The main thread is reader 0 and reads every
10 ms. "Load" is 8 threads spinning at normal priority. "Lateness" is
each block's entry minus the final fit's time for the frame after it.
"Residual" is each new-stamp report's stamp minus the final fit's time
for its position. "Cost" is yau_capture_block from the block's entry to
its end, `GetPosition()` included. The guard's load is the CPU load when
the run started.

| Run | Blocks | Interval p50 / p99 / max ms | Lateness min / p50 / p99 / max ms | Residual p1 / p50 / p99 / max us | Fit spread us, drift ppm | Cost mean / p99 us | Losses |
|---|---|---|---|---|---|---|---|
| shared, idle, 180 s (load 5 %) | 36134 | 0.19 / 10.19 / 12.4 | 10.16 / 14.83 / 15.24 / 17.5 | -46 / 76 / 226 / 1180 | 33.6, +4.89 | 1.5 / 8.1 | 0 |
| shared, load, 180 s (3 %) | 36176 | 0.54 / 10.14 / 11.0 | 10.16 / 14.83 / 15.20 / 16.1 | -66 / 34 / 149 / 862 | 69.6, +4.38 | 2.2 / 11.4 | 0 |
| shared, idle, 120 s (10 %) | 24182 | 0.04 / 10.18 / 11.0 | 9.97 / 14.64 / 15.01 / 15.8 | -59 / 69 / 205 / 1052 | 41.4, +4.61 | | 0 |
| shared, period 96 asked, 30 s (0 %) | 15408 | 2.00 / 2.16 / 3.4 | 2.82 / 3.01 / 3.22 / 6.5 | -58 / 873 / 962 / 1514 | 171.9, +6.58 | 0.9 p50 / 6.7 | 0 |
| exclusive, 480 frames, 30 s (0 %) | 3104 | 10.00 / 10.20 / 10.6 | 9.96 / 10.16 / 10.29 / 10.8 | -42 / 109 / 231 / 707 | 40.3, +5.06 | 30 / 61 | 0 |
| exclusive, 480 frames, load, 30 s (4 %) | 3085 | 10.00 / 10.13 / 10.7 | 10.00 / 10.10 / 10.32 / 10.8 | -11 / 37 / 244 / 732 | 14.5, +4.90 | 38 / 73 | 0 |
| exclusive, 144 frames, 30 s (6 %) | 10275 | 3.07 / 3.96 / 5.3 | 3.05 / 3.84 / 4.27 / 5.6 | -15 / 200 / 934 / 1543 | 36.2, +5.20 | 37 p50 / 68 | 0 |
| duplex with the speakers, shared, 60 s (17 %) | 12174 | 0.11 / 10.18 / 10.6 | 20.82 / 25.48 / 25.86 / 26.5 | -75 / 104 / 187 / 566 | 52.6, +4.45 | 1.1 p50 / 9.4 | 0 |

- Shared mode: miniaudio hands each 480-frame packet over as 256 + 224
  frames (its 4096-byte stack buffer holds 256 frames of 4 float
  channels), so the intervals are 0.01 to 0.2 ms and 10 ms. The backlog
  (position minus the frame after the block) was 0 or 224 frames in every
  idle and load row.
- A 96-frame period, asked for in shared mode, was granted (a 210-frame
  buffer): blocks every 2 ms. Its reports scatter: new stamps every 4 ms,
  0.6 ms either side of a line (scratch analysis of the run's blocks),
  and the fit drifts +6.6 ppm against +4.4 to +5.2 in every 480-frame row.
  An earlier build that set aside reports more than half a period (1 ms)
  off the fit set aside 4987 of 7652 and fitted -22 ppm; hence the 5 ms
  floor.
- Exclusive mode gives 16 bits on 2 channels, a stamp with every block,
  and `GetStreamLatency` claims the period (10 ms at 480 frames, 3 ms at
  144). `GetPosition()` costs about 25 us there, against about 1 us in
  shared mode.
- Duplex: the output (Realtek speakers) and the input (SST microphones)
  are two endpoints; their fits gave +4.67 and +4.45 ppm in the same 60
  s. The output ran with no gate (`caps.queue` 0) and a lead of 33.6 ms,
  0 underruns. A block reaches the capture 20.8 ms or more after the
  input fit's time for its last frame, 10.6 ms more than without duplex:
  miniaudio's loop reads the input, then waits to write the output.
- Drift: the input and output fits of every run agree within the fits'
  own run-to-run spread (+4.4 to +5.2 ppm in runs of 30 s and more);
  whether the two endpoints share a crystal is not known from that.

Stalls injected into the capture block (`--stall-at 3 --stall MS
--stall-every 3`, 40 s, 13 stalls a run, shared mode):

| Stall | Losses found | Count per stall, frames (ms) |
|---|---|---|
| 10 ms | 0 | none lost |
| 20 ms | 13 of 13 | 383 to 392 (8.0 to 8.2) |
| 30 ms (*) | 13 of 13 | 864 to 906 (18.0 to 18.9) |
| 40 ms (*) | 13 of 13 | 1341 to 1349 (27.9 to 28.1) |
| 60 ms | 13 of 13 | 2303 to 2349 (48.0 to 48.9) |
| 150 ms | 13 of 13 | 6623 to 6667 (138.0 to 138.9) |
| 300 ms (*) | 13 of 13 | 13356 to 13833 (278 to 288) |
| 60 ms, exclusive (30 s) | 10 of 10 | 2400 each (50.0), by the backlog rule |

Each stall lost its length less about 12 ms; the input keeps about 12 ms
of slack, against a 22 ms buffer. One record per stall, no record for
10 ms. The final fit had no slope in these runs (a stall every 3 s
restarts it before 5 s of points), so its drift reads +0.00.

(*) The 30, 40 and 300 ms rows ran between 00:59 and 01:12 on 2026-10-13,
when another worker ran Firefox outside the measurement guard. They
count frames that the device lost during an injected stall, which the
stall's length sets; the 20, 60 and 150 ms rows of the same build in
that window agreed with the later undisturbed runs within 30 frames
(378 to 419, 2299 to 2342, 6620 to 6628 frames). Every other row of this
chapter ran outside that window, or ran again after it (exclusive, 144
frames: the same within the runs' spread).

Acoustic, speaker to microphone, through the air of one laptop chassis
(the distance between the speakers and the microphone array was not
measured). The output endpoint was unmuted at volume 0.40 for the run
and put back (muted, 0) after it; the input at 1.0 as found.
`audio_loopback_latency --unmute --volume 0.4 --clicks 10 --every-ms
500 --db -6 --burst-ms 20`:

| Output | Input | Found | Latency min / p50 / max ms, sd |
|---|---|---|---|
| shared | exclusive | 10 of 10 | 36.34 / 36.64 / 36.90, 0.18 |
| shared | shared | 0 of 10 | none: the input's peak during the bursts was -75 dBFS, under its -88 dBFS floor plus 25 dB |

The shared input does not pass the speakers' sound: its peak in the run
was the same as in silence. The shared endpoint's own processing (the
SST microphone array's effects, which give the -88 dBFS floor against
-70 in exclusive mode) removes it; which effect does was not checked.
So on this laptop an acoustic loop needs the exclusive input. The 36.6
ms is the whole loop: the output's queue and pipeline, the air (a few
centimeters: well under 1 ms), and the input's pipeline. It is not
split into output and input: no TTL into an input. Earlier attempts
with 12-frame clicks at -12 dBFS and volume 0.15 found no edge on any
path (input peaks under the edge level). Not run: the first sound after
a silence through the air (the run at volume 0.15 found no sound on the
shared input), exclusive output (its own underruns on this driver), and
duplex (shared both ways).

### Tests and mutations

`tests/adapt/audio_test_capture.h`, included by `audio_test.c`, drives
`yau_capture` through a scripted input on the virtual clock: device frame
w is recorded at T0 + w * kd at a set drift, a block is handed over Lin
frames after its last one, late by a seeded exponential, with a report
whose position moves every block and whose stamp changes every other
block, as measured. Every sample is a function of its device frame, so a
reader checks the frame of each one.

| Case | What it checks |
|---|---|
| Open | refusals (rate, channel count, resolution, a ring under 4 periods, readers), s16 widened exactly, `offset_ns` in every time, describe |
| Fit | reports and callbacks at -43, +100 and -100 ppm, 12 s: drift within 0.4 ppm (one seed, the output's bound), every frame of the last second within 1.9 us of its true time (callbacks: plus the constant Lin), `time_at` and `frame_at` against `time_of` |
| Overflow | a 0.1 s ring, two readers, nobody reads: 21 blocks dropped and counted, one DROP record, both readers resume on the right frame number, a read across the wrap stops at a gap |
| Losses | a stall the device rides out: no record. A loss the position counts: 2880 frames counted exactly, frames after it numbered right, times within 20 us. Without reports: counted 2881 of 2880, times within 1 us after. A 48 ms halt: counted 2308 of 2304 (the reports' own lateness), found 40 ms of frames later, times within 1.3 us after |
| Voice key | refusals; two speech-like words in -60 dBFS noise: onsets 6.4 and 16.0 ms into 10 and 25 ms attacks, equal to a brute-force reference to 1e-6 frames; the same events in blocks of 1, 7, 256, 480, 4096 frames; noise 10 dB under: nothing; a 2 ms click: rejected; a dip under on_db but over off_db for longer than hold_ns: no end; a frame gap: starts over; events past the caller's array counted |
| Edge | crossings at 1000.4 and 4999.3333 frames exactly; dead time; polarity; a held level is one edge |
| On the clock | four words through the scripted input at +61 ppm: each onset time equal to the true start plus the detector's delay within 2.2 us |
| WAV writer | float, 16 and 24 bits, 1, 2 and 4 channels, read back by the parser to the bit; rounding and clipping; the RF64 header past 4 GB; a capture saved across a gap has silence there |
| Threads | the device on a real thread, reader 1 on another, reader 0 here with stalls: about 45 % of the frames dropped, every sample read on its frame, read + dropped = made |

ThreadSanitizer (gcc 11.4, WSL2): 0 reports in 3 runs. With the device's
write-index store made plain: 3 reports per run; with reader 0's index
store made plain: 5 per run (3 runs each). `tests/mutate/audio.toml` has
22 capture mutants (cap-01 to cap-22; the rest of the list's anchors
checked again): 45 of 45 killed. The examples' `--sim` runs (CI) check
the loop's latency within 1 ms (measured 9.98 ms against 10.00), a 20 ms
gate in the sink (A - B 19.82 ms, 1.31 dB lower), and the voice RT of a
simulated participant within 8 ms (measured 3.4 ms over the loop).

Builds: MinGW-w64 gcc 16.1 (C11 test and examples with -Werror, the
compile check as C11 and C++17, `cmake --preset mingw` and ctest: 76 of
76), MSVC 19.44 (`msvc-full` and ctest: 88 of 88), gcc 11.4 in WSL2 (C99
-O3, C11 with ASan and UBSan, C11 with ThreadSanitizer). Not built here:
clang.

With the Web Audio path (v0.4.1) merged in: emcc 6.0.12 builds the core
test (capture cases included; it passes under node) and the header with
miniaudio's Web Audio backend, with and without the AudioWorklet
configuration, `-Werror`. That build found a WASAPI-only capture helper
unused off Windows (`-Wunused-function`); it is now compiled on WASAPI
builds only. In a browser an input has `YAU_TIER_WEB` (`test_capture_web_tier`,
mutant `cap-23`). No page has opened an input: web capture never ran
([web.md](web.md), "Not measured").

### The null device on a virtual clock (v0.6.0)

`YAU_BACKEND_NULL` was miniaudio's null device only: a timer thread on
real time, tier SIM. On a loaded CI runner its callbacks came late and
early, the fit of callback times spread by milliseconds (3.8 ms on a
macOS runner), and the `--sim` checks of `audio_schedule`,
`audio_av_sync`, `trial_audio_keyboard` and `trial_stop_signal` allowed 1
to 10 ms, each widened after a failure.

On ysp/rt.h's virtual clock (rt.h v0.9.0) `BACKEND_NULL` is now a device
of the header's own, "virtual null". Decisions:

- **A virtual timer per device, on the driver thread.** Each block is
  rendered when the frame thread's wait passes the block's time
  (`t0 + frames * 1e9 / rate`), with that time as `tick.t_entry`. The
  fit's points are then on one line: drift 0, spread 0. A real thread
  in lockstep with the clock would give the same times with a handshake
  per block.
- **The render runs on the frame thread.** The command and completion
  queues are single-producer single-consumer rings, and producer and
  consumer are then the same thread, at different times. Nothing in
  `yau_render()` waits, so it is safe inside a wait.
- **Its caps copy miniaudio's null device:** the project format, a
  period of `desc.period` (10 ms by default), a buffer of three periods,
  callback positions, tier SIM. One block lives in the handle's backend
  memory (8 KB), so the period is capped at 1024 stereo float frames;
  the caps say so. The capture side and DUPLEX get the same device,
  which hands the input silence.
- **A real backend is refused on the virtual clock**, with a message.
  Its callbacks come on real time, so their stamps would mean nothing.

Measured on 2026-10-14 (Windows 11 test laptop, MSVC 19.44 Release, and
MinGW-w64 gcc 16.1): every onset of the four examples is on its plan
within half a sample (at most 10.4 us at 48 kHz, where the plan falls
between two samples), and their checks now say so. `audio_schedule
--null`'s stop is on its plan within half a sample, and its four starts
are exactly 9600 frames apart. The same records in three idle runs and
two runs beside 24 CPU-bound processes.

Tests: `tests/adapt/audio_test_vnull.h` opens the null device on the
virtual clock, checks the caps, the exact fit and frame 0 at the open's
time, plays three clicks at times off the sample grid (each on its plan
within half a sample), repeats the run later on the clock and compares
it to the nanosecond from its own start, opens a virtual null input and
a DUPLEX pair (a 4-channel input: exactly 48000 frames in a virtual
second), and checks the refusal of a real backend for output and input.
Mutants vn-01 to vn-08 are caught (8 of 8).

## Not measured (capture)

- Capture times against a reference: no line-in cable and no TTL into an
  input, so every capture time is tier 3 and the input's share of a
  loop's latency is not known. The hand steps are in "How to measure the
  output-to-input latency".
- The first sound after a silence (rig_spec.md 13), by cable or through
  the air.
- Exclusive output in a loop; duplex in a loop (its input is shared, which
  does not hear the speakers here).
- Any capture backend but WASAPI; any input but the SST microphone array.
- A loss with a device that flags it (the YAU_TICK_XRUN path) on hardware.

## Exclusive start (v0.5.1)

The problem ("Through ysp/audio.h", above): on 2026-10-13
`audio_schedule --exclusive` gave LATE records at every lead and hundreds
of XRUN records in 4 of 5 runs, while `audio_clockstats --exclusive` gave
none. Conditions: the laptop of this note, 2026-10-13, AC power, the
speaker endpoint (Realtek behind Intel SST, 480-frame period unless a row
says 144), MinGW gcc 16.1 -O2, miniaudio 0.11.25, each run under the
measurement lock (load at the lock 0 to 20 %), runs of different builds
interleaved. Every run wrote silence except `audio_schedule`'s tones at
-40 dBFS, endpoint muted.

### Two states

Each exclusive open ends up in one of two states, and stays in it for the
whole run:

| | Good state | Bad state |
|---|---|---|
| Callbacks a second (100 needed at 480 frames) | 100 | 27 to 62 |
| Callback interval p50 / p99 | 0.24 to 0.38 ms / 75 to 76 ms | 12 to 32 ms / 76 to 80 ms |
| Frames written minus position, at callback entry | about 960 to 5460 | at most 955; the position runs past them |
| `GetPosition` p50 | 4.6 to 5.2 us | 84 to 92 us |
| XRUN records | 0 | 20 to 26 a second, from the first 0.2 s on |

In the bad state the driver takes one or two blocks per group of wakes,
plays silence while it waits for more, and counts the silence in its
position (in exclusive mode the position counts an underrun's silence:
"Exclusive mode", above). The records are real underruns, not false
positives of the detector: in two `audio_schedule` runs the position
ended 635,341 and 676,698 frames (13 and 14 s) past the frames written,
in 22.6 s. Each record is the rule "position at or past the frames
written"; none came from the halt or early-report rules. The position
itself stays a clean line (drift +2 to +5 ppm), so the fit plans on the
device's time and every onset that the starved queue cannot reach in time
is LATE, at any lead.

`audio_clockstats` and `audio_schedule` differ in nothing that matters
here: both open the same way, and both reach both states. The earlier
`audio_clockstats` runs were in the good state by chance.

### Bisect

`audio_clockstats --exclusive --seconds 15`, each version's header and
example, interleaved in one session, three runs each:

| Header | Commit | Opens in the bad state |
|---|---|---|
| v0.3.1 | d42cf92 | 2 of 3 |
| v0.4.0 | 7316129 | 1 of 3 |
| v0.4.1 | 3402098 | 2 of 3 |
| v0.5.0 | 24178ce | 1 of 3 |

Not a regression: every version tested reaches the bad state, and v0.3.1
has the exclusive setup of v0.3.0 (one period per buffer). Over all of
this day's runs, v0.5.0 opened in the bad state 19 times of 35 (12 to 30
s runs of both programs, at 480 and 144 frames). The rate moves between
sessions: 0 of 6 in one session, 5 of 8 in the next. So the v0.3.0 runs
that gave a 125 ms lead were good opens, not a different driver.

### The start decides

The two states differ from the first callbacks. miniaudio starts an
exclusive stream with an empty buffer, then renders and writes its first
block at once, then waits on the event:

- Good opens: the first `GetPosition` blocked for 40 to 47 ms and the
  second for 15 ms; then the driver pulled 10 to 12 blocks 0.1 ms apart
  and kept about 100 ms queued from then on.
- Bad opens: the first two callbacks came 0.14 ms apart, with no
  blocking; in one run the next wake came 16 ms later, and the queue
  never filled.

The raw probe (`tests/probe/wasapi_exclusive`), which writes one silent
buffer before Start and then waits for the event, was in the good state
in 6 of 6 runs; with `--no-prefill`, 1 of 8 runs was in the bad state
(the cave preset). Microsoft's exclusive-mode example also loads the
first buffer before Start.

### The fix

v0.5.1 writes one silent buffer (`AUDCLNT_BUFFERFLAGS_SILENT`, the whole
buffer) through miniaudio's `IAudioRenderClient` before
`ma_device_start()`. The device position counts those frames, so the
backend subtracts them: stream frame 0 is the first frame the header
renders, and a report before it is no report.

The first build of this showed a second fault. Its first 10 blocks had no
report (the prefill was still playing), and the core fed their callback
entry times to the fit, as it does on a device without reports. A
callback point is the output latency (about 100 ms here) before the
frame's play time, so the first fit was off, and the reports after it
looked late: a halt record (25.2 to 36.7 ms) at 0.62 to 0.89 s in 7 of 7
runs, while the position stayed within 0.02 ms of its line. Now a device
with position reports (`YAU_POS_DEVICE`) fits reports only; v0.4.1 made
the same rule for the browser's device alone. Unpatched good opens gave
a single halt record too, in 1 of 16 v0.5.0 runs (24.8 ms) and 1 of 4
older ones (33.7 ms); their first reports stood 4 to 104 ms early against
the final line while the driver started. Not traced further: with v0.5.1
the fit's first report comes after the prefill has played, and 15 of 15
runs gave no record.

### Measurements

Interleaved, patched and v0.5.0, in one session each:

| Program | v0.5.1 | v0.5.0 |
|---|---|---|
| `audio_clockstats --exclusive --seconds 12`, 8 runs each | 8 good, 0 XRUN records | 5 bad (252 to 305 records), 3 good |
| `audio_schedule --exclusive`, 4 runs each | 4 good, 0 XRUN records; shortest safe lead 125 ms in each; 14 residuals -12.8 to +10.0 us | 4 bad: 13 to 23 records before the first sound, 430 to 467 by the end; LATE at every lead |
| `audio_clockstats --exclusive --period 144 --seconds 12`, 3 runs each | 3 good, 0 XRUN records | 3 bad (294 to 338 records) |

The patched good state is the old good state: `GetPosition` p50 2.5 to
5.7 us (one run 41.9 us), stream frames written minus position 3779 to
4575 p50 (the device holds the 480-frame prefill on top). Shared mode
with the patch: `audio_schedule` shortest safe lead 40 ms, 14 residuals
-31.7 to +10.0 us, 0 XRUN records; `audio_clockstats` 20 s, 0 records.

The lead stays 125 ms: the bursts and the 100 ms the driver holds are the
driver's event-driven path ("Exclusive mode compared with cave-audio").
Exclusive mode stays opt-in, tier 3, and on this laptop slower than
shared mode.

### Tests

`test_report_less_start` in `tests/adapt/audio_test.c`: a scripted device
with reports whose first 10 blocks carry none, 4000 frames from render to
output. No XRUN record, and a sound lands on the truth's frame, tier 2,
confirmed. With the old rule it fails (one record). Mutant `start-01`
puts the old rule back and is killed. `tests/compile/audio_com.cpp`
checks the two `IAudioRenderClient` slots against the SDK. The prefill
itself runs only on hardware: to check a machine, open exclusive mode
several times, because one open shows one state.
`audio_clockstats --exclusive --seconds 12`, 8 times in a row, must give
0 XRUN records in every run.

## Web envelope (v0.5.2)

The problem: the sound demo (`av.html`) on the ScriptProcessorNode path
sometimes opened with no sound. A session before this one saw it in 2 of
6 Firefox runs and 1 Chrome run. Conditions below: the laptop of this
note, 2026-10-14, Windows 11, Realtek speakers, Firefox 157.0.1 and
Chrome 155, both headless unless a row says headed, emsdk 6.0.12,
`av.html --n 4` with the 2048-frame period the page asks for, each batch
under the measurement lock (load at the lock 0 to 19 %).

### How the opens were counted

The harness that is now `tests/probe/web_audio` opens the page as a
visitor does: a new browser and profile for each open, a trusted click on
Start, no autoplay flag or preference. `probe.js` wraps `AudioContext` and taps each
connection to the destination with an `AnalyserNode`, read every 100 ms.
An open is silent when `yau_open()` failed or when no context the program
kept carried a sample above 0.005 (the click peaks at 0.050). The probe
also records each context's states, its `resume()` and `suspend()` calls
with the page's user activation, and its callbacks.

### The cause

Every silent open had the same record: the first `yau_open()`, inside
the Start click, failed with `gave no steady callbacks within 3 s
(fit points=1 to 3)`, and the program ran its flashes with no sound.
The context was not the problem: it was allowed to start, it ran (0.44 to
0.74 s after `new AudioContext()`, after miniaudio's `suspend()` and
`resume()`), and it made 54 to 62 callbacks before the open gave up.

The reports were the problem. A debug build logged each block's report
and each read of `getOutputTimestamp()`. In Firefox, `contextTime` steps
with the browser's audio callback (8, 10.7 and 21.3 ms steps headless),
and `performanceTime` is the read's time, so a pair's offset
(`performanceTime` less `contextTime`) is a sawtooth 12 ms wide. v0.4.1
kept the lower envelope in the block's C code, over the pairs the blocks
saw. A ScriptProcessorNode block sees the pair that its own handler read
just before it, at a phase locked to the browser's audio callback. When
one lucky pair set the envelope low, every block's pair was above it by
more than 0.5 ms until that pair left the last 32 blocks, 1.4 s at 43 ms
a block. In 3 failing opens with the debug build, the reports stood still
for 0.4 to 0.7 s, moved, then stood still from 0.9 to 1.2 s after the
first block to the end of the open. The fit got 1 to 3 points and no
500 ms span. On the AudioWorklet path a block runs every 2.7 ms
and sees every pair, so the envelope held there.

### The fix

The reader keeps the envelope, over every read: the 10 ms timer's and the
ScriptProcessorNode handler's. It publishes only reads on the envelope
(at most 0.5 ms above the least late of its last 32 reads, about 0.3 s),
and the block takes each new published pair. The rule is the one v0.4.1
measured; only the samples it sees changed. The describe line's
`passed` count is now the reader's.

### One context

`av_sync.c` opens the sound in the Start tap, then closes it and opens it
again after the screen's setup (a stall of seconds with a
ScriptProcessorNode running left its timing wrong). Before this change
the second open made a new AudioContext, about 2 s after the tap.
Chrome and Firefox let it start (the page had a user activation once),
but WebKit starts audio only from a gesture, so on iOS Safari it may wait
suspended, and the open fails.

The web device now keeps the page's AudioContext on the ScriptProcessorNode
path. Around miniaudio's device init it puts a wrapper in place of
`AudioContext`: the first context made is the kept one when it is free and
at the asked rate, else a new one that is kept. miniaudio's sample-rate
queries in the same init get the same context, and the kept context's
`close()` does nothing. `yau_close()` suspends it (miniaudio's stop), the
next `yau_open()` resumes it with a new ScriptProcessorNode. No API
changed; a program that reopens needs no change. A second output open at
the same time, another rate, a DUPLEX device and the AudioWorklet path
(whose worklet module a context registers once) made their own context.
v0.6.1 brings the AudioWorklet path in: see
[One context on the AudioWorklet path](#one-context-on-the-audioworklet-path-v061).

### The warm-up limit

`yau_open()` waited at most 3 s from the device's start for the fit to
span 0.5 s. A browser's context runs some time after it is made (0.23 to
0.72 s in Chrome 155, 0.40 to 0.79 s in Firefox 157 on the
ScriptProcessorNode path, measured by the probe), and that time came out
of the 3 s. Now the 3 s run from the first callback the frame thread
sees, and the whole wait is at most 5 s from the start. The cap lets the
first callback come 2 s late, 2.5 times the latest measured, with the
full 3 s after it; a device that never calls back fails after 5 s, not 3.
The error says which: no callback, or no steady callbacks.

### Measurements

The v0.5.1 and v0.5.2 builds of the same `av_sync.c`. Headless rows: one
batch of 30 per cell. Headed rows: the two builds interleaved, 15 each.

| Opens with no sound | v0.5.1 | v0.5.2 |
|---|---|---|
| Firefox, ScriptProcessorNode, headless | 8 of 30 | 0 of 30 |
| Firefox, ScriptProcessorNode, headed | 3 of 15 | 0 of 15 |
| Firefox, AudioWorklet, headless | 0 of 30 | 0 of 30 |
| Chrome, ScriptProcessorNode, headless | 0 of 30 | 0 of 30 |
| Chrome, ScriptProcessorNode, headed | 0 of 15 | 0 of 15 |
| Chrome, AudioWorklet, headless | 0 of 30 | 0 of 30 |

A debug build of each timed the first `yau_open()` in Firefox
(ScriptProcessorNode, headless, 10 opens each, interleaved): 2.0 to 3.0 s
with v0.5.1, 1.4 to 2.3 s with v0.5.2, of which the context's start took
0.42 to 0.75 s. The open's 3 s limit runs from the device's start, after
the context is made, so v0.5.2 leaves about 0.7 s of it. With sound, the
other figures did not move: blocks with a report per run 173 to 229
(v0.5.1) and 172 to 198 (v0.5.2) on the ScriptProcessorNode path, 0 XRUN
records there; each trial's sound within -0.74 to +0.82 ms of its plan in
the headed Firefox runs of both builds.

The Chrome failure of the earlier session did not come back in 75 Chrome
opens of v0.5.1. In Chrome a pair spreads 0.15 ms, so the 0.5 ms rule
passed nearly every block's pair; a single pair far below the line, as
headless Chrome once gave (34 ms off, [web.md](web.md)), would have held
v0.5.1's reports for 32 blocks (1.4 s), and holds v0.5.2's for 32 reads
(0.3 s). That is a reading of the rule, not a measurement.

With one context and the warm-up limit (the final v0.5.2), headless, the
same conditions, one batch per cell, `tests/probe/web_audio/run.sh`. A
driver failure (a timeout or a detached frame before the page gave a
result; 3 in 128 runs) is not an open, so two cells got extra opens:

| | Opens | Silent | AudioContexts made per open | Sound after the reopen |
|---|---|---|---|---|
| Firefox, ScriptProcessorNode | 30 | 0 | 1 | 30 of 30 |
| Firefox, AudioWorklet | 31 | 0 | 3 (the device's, 2 rate queries) | no reopen |
| Chrome, ScriptProcessorNode | 31 | 0 | 1 | 31 of 31 |
| Chrome, AudioWorklet | 30 | 0 | 3 | no reopen |

On the ScriptProcessorNode path the reopen's `resume()` came 4.1 to 9.7 s
after the tap and ran the kept context in both browsers. Firefox reported
no transient activation at that call in all 30 opens; headless Chrome
under the driver reported one even 9.7 s after the tap, so Chrome's runs
do not show the case without one. 0 XRUN records on that path.

In the headless Firefox ScriptProcessorNode runs with sound, every
trial's flash record was 16.7 or 33.3 ms (one or two frames) before its
plan while the sound's was on it, in both builds. That is the headless
screen's record, not the sound's, and it is not a timing figure.

### Tests

The envelope is JavaScript in the device; it runs only in a browser, so
no native test or mutant reaches it. `tests/probe/web_audio/run.sh` is
the check: 30 opens per browser and path, 0 silent.

## One context on the AudioWorklet path (v0.6.1)

The problem: iOS Safari starts audio only in a context made or resumed
inside a user gesture, and v0.6.0 kept the page's AudioContext only on the
ScriptProcessorNode path. On the AudioWorklet path each `yau_open()` made
new contexts, so a reopen after the Start tap (`av_sync.c` closes and
opens its sound after the screen's setup) asked for audio from a context
made outside the gesture. Conditions below: the laptop of this note,
2026-10-21, Windows 11, Realtek speakers, Chrome 155 and Firefox 158,
headless unless a row says headed, emsdk 6.0.12, miniaudio 0.11.25,
`av.html --n 4`, `tests/probe/web_audio/run.sh` under the measurement
lock.

### Where the 3 contexts came from

`probe.js` now records the first stack frames at each
`new AudioContext()`. A build with `--profiling-funcs` names the C
functions. One AudioWorklet open, in both browsers, made:

| Context | Made by | Life |
|---|---|---|
| 1 | Emscripten's `emscripten_create_audio_context()` (`libwebaudio.js`), from miniaudio's `ma_device_init__webaudio()` | the device's; suspended, never closed, at `yau_close()` (`emscripten_destroy_audio_context()` only suspends) |
| 2 | miniaudio's `ma_context_get_device_info__webaudio()`, an `EM_ASM` that makes a context to read `sampleRate` and closes it, called through `ma_device_get_info()` for the device name in `ma_device_init()` | closed at once |
| 3 | the same function through `ma_device_get_name()`, from the "Log device information" block at the end of `ma_device_init()`; the log level does not gate the call | closed at once |

None came from `ysp/audio.h`'s own code, the page glue or the probe.
v0.5.2's wrapper had given 2 and 3 the device's context on the
ScriptProcessorNode path only, so that path made 1. Each reopen made 3
more: 6 a page with `av_sync.c`'s reopen.

### What blocked one context

The wrapper alone does not do: a context's worklet scope boots once.
miniaudio's init calls `emscripten_start_wasm_audio_worklet_thread_async()`
at each open, which adds Emscripten's module to the context's
`audioWorklet`, posts a boot message that instantiates the Wasm module in
the scope, and registers the processor `miniaudio`. On a context that
booted, the second boot would instantiate the module again in the same
scope, and `registerProcessor()` throws for a name the scope has.

A node per open does not do either. An `AudioWorkletNode` whose
`process()` returns true stays alive after `disconnect()`
([MDN, return value](https://developer.mozilla.org/en-US/docs/Web/API/AudioWorkletProcessor/process#return_value)).
Measured with a page that counts a processor's calls: after
`disconnect()` it was called 379 times in 1 s in Chrome 155 and 383 in
Firefox 158 (48 kHz, 375 render quanta a second). Emscripten's processor
returns what miniaudio's callback returns, always true. Its processor holds the device pointer of its
open. After a close and a reopen of the same handle the pointer is the
new device's, so 2 processors would call miniaudio's callback for one
device, and the stream would advance twice a quantum. On a new handle
the old processor would call a device that is gone.

Three options were weighed. Keeping miniaudio's device across opens
needs the device outside the handle, and every use of it in the backend
changed. Owning the worklet setup in the header means its own copy of
miniaudio's backend. Both are larger than the third, which was chosen:
`yau__web_hold()` wraps two constructors during the device init. The
reasoning, not a measurement, decided it.

### The fix

- The `AudioContext` wrapper (v0.5.2) now runs on both paths. On a kept
  context that booted, it puts a stand-in `audioWorklet` on the context
  object: `addModule()` resolves, the boot message is dropped, and the
  processor's registration is answered as the scope answers it (a
  `_wsc` message with success). Emscripten's own message names are
  read from emsdk 6.0.12's `libwebaudio.js` and `audio_worklet.js`.
- An `AudioWorkletNode` wrapper gives the kept context one node for the
  page's life. The node calls a trampoline in the header with a slot
  that holds miniaudio's callback and the open device. `yau_close()`
  sets the device to 0 and waits out a call in flight; between opens the
  node writes silence. A reopen gets the same node, connected again.
- miniaudio's 2 sample-rate queries get the device's context, or, when
  that context is not kept, a stand-in with its `sampleRate`. Every
  output open makes 1 context or none.
- A context is reused at the same rate and, on the AudioWorklet path,
  the same channel count (the node's output count is fixed). Another
  rate or count makes a new kept context, and the old one is closed.
  A second output open at the same time, a DUPLEX device and a capture
  make their own context, as before (`context=own` on the describe
  line, which now says `kept`, `reused` or `own`).

miniaudio 0.11.25 never stores the worklet stack it allocates
(`pDevice->webaudio.pStackBuffer` stays 0, so `ma_device_uninit()`
frees nothing): 128 KB leak at each open, before and after this change.
The kept scope runs on its first open's stack, so the header clears that
field before the uninit: a later miniaudio that frees it must not free
the kept one.

### Measurements

The v0.6.0 and v0.6.1 headers with the same `av_sync.c`, which now
reopens on both builds. One batch of 30 per cell.

| | Opens | Silent | Contexts made a page, v0.6.0 | v0.6.1 | Sound after the reopen, v0.6.1 |
|---|---|---|---|---|---|
| Chrome, AudioWorklet | 30, 30 | 0, 0 | 6 (2 used) | 1 | 30 of 30 |
| Chrome, ScriptProcessorNode | 30, 30 | 0, 0 | 1 | 1 | 30 of 30 |
| Firefox, AudioWorklet | 30, 30 | 0, 0 | 6 (2 used) | 1 | 30 of 30 |
| Firefox, ScriptProcessorNode | 30, 30 | 0, 0 | 1 | 1 | 30 of 30 |

Every v0.6.1 open's describe line said `context=reused`. The reopen's
`resume()` came 3.1 to 5.2 s (Chrome) and 5.1 to 6.2 s (Firefox) after
the tap. Firefox reported no transient user activation at that call in
60 of 60 opens; headless Chrome under the driver reported one in all,
as in v0.5.2, so Chrome's runs do not show the case without one. v0.6.0
also played after its reopen in Chrome and Firefox: these browsers start
a context made after the tap once the page had a user activation. The
case this fixes is WebKit's, which no run here reached.

Sound minus plan (the browser's estimates, 120 trials a cell), v0.6.0
against v0.6.1, headless:

| | v0.6.0 | v0.6.1 |
|---|---|---|
| Chrome, AudioWorklet | -0.010 to +0.051 ms | -0.363 to +0.015 ms |
| Chrome, ScriptProcessorNode | -0.010 to +0.033 ms | -0.019 to +0.520 ms |
| Firefox, AudioWorklet | -1.72 to +1.61 ms, p5 to p95 -0.66 to +0.28 | -1.87 to +2.12 ms, p5 to p95 -0.49 to +0.65 |
| Firefox, ScriptProcessorNode | -1.06 to +0.72 ms, p5 to p95 -0.77 to +0.40 | -1.21 to +1.17 ms, p5 to p95 -0.55 to +0.66 |

Headed Firefox, the two builds alternated in batches of 5 opens:

| | v0.6.0 | v0.6.1 |
|---|---|---|
| AudioWorklet, 30 opens each | -1.30 to +1.71 ms, p5 to p95 -0.79 to +0.54, 11 of 120 beyond 0.8 ms | -1.67 to +2.07 ms, p5 to p95 -0.75 to +0.54, 11 of 120 |
| ScriptProcessorNode, 15 opens each | -0.78 to +1.02 ms, 4 of 60 beyond 0.8 ms | -0.75 to +1.44 ms, 1 of 60 |

No difference that these counts can show. The v0.5.2 note's -0.74 to
+0.82 ms was 15 headed Firefox 157 ScriptProcessorNode opens; Firefox 158
here gives a few trials beyond 0.8 ms in both versions, on both paths.
0 silent opens in the headed runs; 1 context a page with v0.6.1, 6 with
v0.6.0 on the AudioWorklet path. XRUN records (`yau_caps.xruns`), over
every run above: 0 to 9 an open on the AudioWorklet path with v0.6.0, 0
to 4 with v0.6.1, 0 on the ScriptProcessorNode path.

### Tests

The wrappers and the trampoline run only in a browser: no native test or
mutant reaches them. CI compiles the header with
`-DMA_ENABLE_AUDIO_WORKLETS -pthread` as C and C++.
`tests/probe/web_audio/run.sh` is the check: 30 opens per browser and
path, 0 silent, 1 context made a page (`summary.py`'s last line;
`--from` lists where the contexts were made).

## Enum values in the parameter table (v0.7.0)

Every ysp parameter table has one row shape: `name`, `type`, `min`, `max`, `def`, `unit`, `doc`, `values` ([conventions.md](conventions.md), "Parameter tables"; gap G6 of [experiment_format.md](experiment_format.md)). `yau_param` gained `values` as its last field. `format.sample`
lists `f32=0,s16=1,s24=2` and `backend` lists every `yau_backend`, from
`auto=0` to `custom=7`. Before, the names were in the doc text only, in
a style of their own. Every other row has `values` NULL.

The test (`test_params()` in `tests/adapt/audio_test.c`) found two rows
that did not match their fields, and both changed:

| Row | Was | Now | Why |
|---|---|---|---|
| `format.channels` | `u32` | `u16` | The field is a `uint16_t` |
| `stream.preroll` default | 0 | 12000 | A zero preroll waits for a quarter of the ring; at the default ring (48000 frames, as `stream.frames` says) that is 12000 frames |

`min_tier` stays `i32`: it is an ordinal (0 off, 1 to 3), compared with
"worse than", and its 0 is not `YAU_TIER_UNKNOWN`'s meaning.

The test opens the scripted device with a zero desc (backend CUSTOM, the
one field it must set) and compares every row's default with the
resolved desc, the arena that open allocates (`arena_bytes`) and the
ring of a zero stream desc (`stream.frames`, `stream.preroll`). Each
enum row's values come from a `switch` on the C enum without a
`default`, so gcc and clang `-Wall -Werror` stop the build when the enum
gains a value. 4 of 4 new mutants killed (`tests/mutate/audio.toml`, pv-).

## Windows headers in one translation unit (v0.7.1)

`examples/audio/av_sync.c` implements ysp/audio.h and then ysp/screen.h
in one file, the order ysp/video.h asks for. With miniaudio found, MSVC
stopped the build under `/W4 /WX`:

```
combaseapi.h(287): warning C4005: 'CLSCTX_ALL': macro redefinition
miniaudio.h(11584): note: see previous definition of 'CLSCTX_ALL'
```

### The cause

Both headers include `<windows.h>` with `WIN32_LEAN_AND_MEAN`, which
leaves out the COM headers. miniaudio then defines `CLSCTX_ALL` as `23`
when no header has. ysp/screen.h's `<d3d11_4.h>` (and ysp/video.h's
Media Foundation headers) include `<combaseapi.h>`, which defines it
again as an expression. The two have the same value but not the same
tokens, so MSVC warns. With ysp/screen.h first, the SDK's definition
comes first and miniaudio keeps it: no warning. MinGW-w64 gcc does not
warn in either order, because the second definition is in a system
header.

### The fix

On Windows, the implementation includes `<objbase.h>` after
`<windows.h>` and before miniaudio.h. miniaudio then finds the SDK's
`CLSCTX_ALL` (and `STGM_READ`) and defines neither. This holds for any
order of the ysp headers and for a user's own COM headers. A
`#undef` after miniaudio was the other option; it would also remove the
SDK's definition when a user's COM header came first.

### Tests

`tests/compile/order_audio_screen.c` (and its `.cpp`) implements
ysp/audio.h, ysp/screen.h and ysp/video.h in one translation unit:
audio first, and screen first with `YSP_TEST_SCREEN_FIRST`. CMake builds
the four programs (`compile_order_audio_screen_c`, `_cxx`,
`compile_order_screen_audio_c`, `_cxx`) when SDL3 and miniaudio are
found, with the project's warnings as errors. CI builds them in the
Screen job with MSVC and with MinGW-w64.

| Compiler | Audio first, v0.7.0 | Audio first, v0.7.1 | Screen first |
|---|---|---|---|
| MSVC 19.44 `/W4 /WX` | C4005, fails | builds, runs | builds, runs |
| MinGW-w64 gcc 16.1 `-Wall -Wextra -Wpedantic -Werror` | builds, runs | builds, runs | builds, runs |

With the fix, the `msvc-full-local` build (SDL3 3.4.0, miniaudio 0.11.25,
`/W4 /WX`) builds `examples/audio/av_sync.c` and every other target, and
ctest passes 97 of 97, the four order checks included; `audio_av_sync
--sim` passes. gcc 11.4 on WSL2 compiles both orders as C11 and C++17
with `-Werror` (compiled, not linked: no SDL3 install there for CMake).

The fix has no mutant in `tests/mutate/audio.toml`: removing the
include breaks the build of the compile check, and the mutation runner
counts a build that fails as a bad mutant, not as a kill. The table's
v0.7.0 column is that mutant, run by hand.

## Real-thread tests under load (2026-10-22)

Three cases in `tests/adapt/audio_test.c` run the scripted device on a
real thread: `test_threads`, `test_stream_threads` and `test_wav_pump`.
Their waits counted sleeps of 1 ms. On a loaded machine one sleep takes
much longer, and the device thread can miss many sleeps of the frame
thread in a row. The header had no fault.

### The failure

`test_wav_pump` failed with "play did not start at its seek (got -1)":

1. The test played the stream and stopped it after 30 sleeps of 1 ms.
2. Under load the device thread rendered no block in those 30 sleeps, so
   the play was still QUEUED at the stop.
3. The header canceled the play, which is correct. A CANCELED record has
   sample -1 and no end frame.
4. The result wait (3000 sleeps) waited for an end frame that did not
   come. It ran out, and the test then compared sample -1 with the seek.

The test was instrumented to fail at each wait. In 7 failed runs of 10,
every failure was "not started at the stop" with the state QUEUED. The
readiness wait before the play did not run out in any run, so the first
guess (that wait ran out) was wrong.

### The fix

Each wait counts the steps of the thread that it waits for: device
blocks, producer loops, or pump steps (on_msg and on_idle calls, through
wrappers). A wait fails at the wait, with its own message, only after
that thread made enough steps without the event. A wall-clock limit of
300 s stops a hang and is not a pass condition. `test_wav_pump` waits
for the play to start before it stops it, and plays 30 device blocks,
not 30 ms. A CANCELED play there is a failure. The readiness wait also
fails when the pump ran every message and the WAV wants nothing, because
then no further step comes.

### Measurements

Windows 11, 16 logical processors. Load: 128 threads that spin at normal
priority. MinGW gcc 16.1 -O2 build of the test.

| Build | Runs | Failed |
|---|---|---|
| Before | 10 | 5 |
| Before, waits instrumented | 10 | 7 |
| After | 20 | 0 |
| After, MSVC Debug under ctest | 10 | 0 |

With 32 busy threads, the test before the fix did not fail in 10 runs.
Mutants `ld-01` to `ld-04` in `tests/mutate/audio.toml` check that the
three cases still see a wrong read position, a lost seek, a wrong first
sample and a wrong recorded sample.

## A wait without end (v0.7.2)

`yau_wait(au, id, timeout_ns, out)` computed its deadline as
`YAU__NOW() + timeout_ns`. With `INT64_MAX`, the "forever" of the bindings'
`math.inf` and `Inf`, the sum overflows: undefined behavior in C, and in
practice a negative deadline, so the wait returned `YAU_ERR_TIMEOUT` at
once. The bindings passed 2^62 ns (146 years) instead
([Bindings](#bindings)).

The deadline is now the sum saturated at `INT64_MAX`
(`yau__deadline()`). The clock is never negative, so a negative timeout
cannot overflow; it gives a past deadline and `YAU_ERR_TIMEOUT` at once,
as before. The other sums of a time and a duration in the header add
constants of at most 5 s to the clock (`yau_stream_close()`, the open's
warm-up, the capture's start).

`ysp-audio` 0.7.2 and `ysp_audio` 1.0.1 pass `INT64_MAX` for `Inf` again.

Tests: the virtual null device case of `tests/adapt/audio_test.c` plays a
sound 50 ms ahead and waits with `INT64_MAX`, then with
`INT64_MAX - 1 ms`; both return `YAU_OK` with the onset on its plan
within half a sample. A wait with `INT64_MIN` returns `YAU_ERR_TIMEOUT`
without a sleep. The bindings' tests wait with `math.inf` and `Inf` on a
pending sound. Mutants `wt-01` (the plain sum) and `wt-02` (only
`INT64_MAX` itself saturates) in `tests/mutate/audio.toml` are killed.

## The lead on the null device (2026-10-27)

The binding test `test_open_caps` (`ysp-audio` 0.7.2, Python 3.12,
Windows, null device) failed once: `lead` read -60 us just after the
open. Three reruns passed. The test was wrong, not the header: the lead
can be negative.

### Why the lead can be negative

`yau_lead_ns()` is the time of the frame after the next block, minus
now (LEAD in the header):

    lead = fit_time(w + period) - now

`w` is the first frame of the next block. With callback times only, as
on the null device, the fit is the lower envelope of the callback entry
times, so `fit_time(w)` is the earliest time for the next callback. A
callback that comes `late` after its envelope time makes the lead
`period - late` just before it. Just after it, the lead is
`2 * period - late`. Thus:

- The lead is at most two periods (20 ms here) while every callback is
  on or after the fit's line. A refit that moves the envelope can add a
  little: up to 0.15 ms was measured.
- The lead is negative while the next callback is more than one period
  late on the fit.
- The lead is more than two periods while a callback that the fit does
  not hold yet came before the fit's line (v0.7.3 corrects this list). The
  fit takes the least late callback of each 50 ms and, after the
  warm-up, refits once a second. In the first second after the open, a
  callback less late than all callbacks of the warm-up thus adds the
  difference to the lead. A macOS CI runner (run 40613569249,
  `ysp-audio` 0.7.2) read 35.4 ms just after the open. That reading has
  another cause: the wheel's whole-second null-device timer ("The null
  device on macOS" below).

A negative lead is still the shortest lead that can be met. The device
is behind its fit, so a sound at `now + lead` starts on its frame. The
period of margin in the lead covers one more callback between the read
and the handover.

miniaudio's null device (0.11.25, `ma_device_write__null()`) polls its
timer and waits in `ma_sleep(10)` steps for each block of 10 ms. On
Windows, `Sleep(10)` waits until the next timer tick: 15 ms at the
default resolution of 15.6 ms, and 10 to 11.6 ms after
`timeBeginPeriod(1)`. So its callbacks come up to 15 ms late, and the
lead goes down to about -5 ms. `yau_open()` returns at its first check
(every 10 ms) after the callback that completes the warm-up. A reading
just after the open is thus `2 * period` minus that callback's lateness
minus the check's delay, which is negative only when the two add up to
more than 20 ms. Load makes both longer.

### Measurements

Windows 11 Enterprise (10.0.26200), Intel Core i7-1360P (16 logical
processors), AC power, MSVC 19.44 Release and CPython 3.12.11, miniaudio
0.11.25. "Load" is 16 busy loops at normal priority. Each open reads the
lead at once, then reads it every 0.5 ms (C: 1 s per open, Python: 0.3 s
per open). Lateness is the callback entry time minus `yau_time_of()` of
the block's first frame at the end of the open. Source:
`leadrepro.c` and `pyrepro.py`, outside the repository (not kept).

| Run | Opens | Negative just after the open | Min just after the open | Sampled leads negative | Sampled min, median, max | Callback lateness p50, p99 |
|---|---|---|---|---|---|---|
| C, idle, default timer | 100 | 0 | 2.8 ms | 7.0 % | -5.5, 7.9, 20.0 ms | 7.5, 15.0 ms |
| C, idle, `timeBeginPeriod(1)` | 100 | 0 | 1.3 ms | 0.17 % | -1.0, 9.8, 20.1 ms | 5.0, 10.4 ms |
| Python, idle | 300 | 0 | 1.0 ms | 7.2 % | -5.6, 7.8, 20.0 ms | not measured |
| C, load, default timer | 100 | 5 | -1.6 ms | 8.2 % | -5.3, 7.5, 20.0 ms | 7.6, 15.0 ms |
| Python, load | 300 | 4 | -3.8 ms | 7.3 % | -11.6, 7.8, 20.1 ms | not measured |

`Sleep(10)` in the same process took 14.6 to 16.3 ms at the default
timer and 10.1 to 11.6 ms after `timeBeginPeriod(1)`. The header does
not call `timeBeginPeriod()`, and neither does Python.

With 500 more opens under load, the old check (`0 < lead < 0.5`) failed
7 times and the new checks 0 times.

### The fix

The header does not change. The tests now check what the lead must be:

- `bindings/python/ysp_audio/tests/test_audio.py` `test_open_caps` and
  `bindings/mex/test_mex_audio.m` check that the lead is not 0 (the
  fit exists), that its seconds equal its ns, and that it is between
  -0.5 s and 0.5 s (v0.7.3 raised the upper bound from two periods plus
  5 ms, after the macOS reading above). A broken clock or fit is far
  outside that range.
- `tests/adapt/audio_test.c` `test_lead_late_callback` runs the scripted
  device as the null device (callback times, tier SIM, no jitter). The
  lead is 10 ms just before an on-time callback and -2 ms while that
  callback is 12 ms late. A sound at `now + lead` handed over before the
  late callback, and another one handed over between it and the next,
  both start on frame `w + period`, not LATE. A third one handed over
  after both is LATE. The scripted device has a new `late_ns`: a block
  that comes late with no silence before it, as from a timer thread.
- Mutants `le-01` (the lead clamped at 0) and `le-02` (the lead with no
  period of margin) in `tests/mutate/audio.toml` are killed.


## The null device on macOS (2026-10-28)

The `ysp-audio` wheel's tests failed on macOS CI runners with
`input 'NULL Capture Device' gave no steady blocks within 3 s (lost=0,
fit points=1, fits=1)` in `test_capture_null`. This happened in run
40523167077 (x86_64 under Rosetta) and in run 40681676973 (arm64).
macOS runners also read leads of -50.5 ms (run 40523167077) and 35.4 ms
(run 40613569249) just after the open. The header was not the cause.

### Cause

miniaudio 0.11.25 selects its timer at compile time. With
`MAC_OS_X_VERSION_MIN_REQUIRED < 101200` it divides
`mach_absolute_time()` ticks by an integer number of ticks per second,
in integer arithmetic. `ma_timer_get_time_in_seconds()` thus returns
whole seconds. Only the null device uses this timer. It hands over a
block when the timer says that the block's time has come. With whole
seconds, it hands over nothing for a second, then 100 blocks of 10 ms
in a burst.

cibuildwheel built the wheel for macOS 10.9 (tag
`macosx_10_9_universal2`). clang 11 gives
`__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__` 1090 for both
`x86_64-apple-macos10.9` and `arm64-apple-macos10.9`, and 101300 for
10.13. CMake builds on a macOS runner set no target, so they target the
runner's own macOS version and use the other timer.

The capture open waits for 0.5 s of fit (`YAU__WARM_NS`), with one fit
point per 50 ms of callbacks. A burst is shorter than 50 ms. The first
bucket thus closes at the burst after 2 s (one point) and the second at
the burst after 3 s. That is the open's limit, so the open passes or
fails on which comes first.

### Reproduction

Windows 11, MinGW-w64 gcc (Octave 10.1), the measurement lock held. A
copy of miniaudio.h had the Windows timer changed to the same integer
division. A C program opened a null capture (1 channel, 24000-frame
ring) and then a null output, and read the lead every 100 ms. Three
runs of each:

| miniaudio timer | Capture open | Output open | Lead, 20 reads |
|---|---|---|---|
| as released | 0.58 to 0.66 s, passed | 0.56 to 0.63 s | -2.7 to 17.6 ms |
| whole seconds | failed at 3.03 s, "fit points=1, fits=1" (3 of 3) | 2.02 to 2.03 s | 0.3 to 21.6 ms after the open, then down by 100 ms per read to -908 ms, once a second |

Source: `repro.c` outside the repository (not kept).

### The fix

The header does not change. `bindings/python/ysp_audio` builds for
macOS 14, ysp's floor (it built for 10.13 before the floor):
`pyproject.toml` sets `MACOSX_DEPLOYMENT_TARGET` for cibuildwheel,
`setup.py` raises a lower or missing target for a source build, and
`ysp_audio_ext.c` stops the compile below 10.12. A C program that uses
the null device on macOS must also target 10.12 or later; the `macos`
CMake presets target 14.0. Real devices (Core Audio) do not use this
timer.

Not yet confirmed on a macOS runner: the next CI run is the check.


## 32-bit Windows (v0.7.3)

CI's `ysp-audio` wheel for 32-bit Windows (cibuildwheel's `cp39-win32`,
run 40613569249) did not link: `LNK2001: unresolved external symbol
__InterlockedExchange64`. MSVC has `_InterlockedExchange64` on x64 and
ARM64 only. The x86 branch of the atomics now stores a 64-bit value with
a `_InterlockedCompareExchange64` loop (`lock cmpxchg8b`), as ysp/rt.h
does; the load was already a compare-exchange. x64 and ARM64 are
unchanged.

The other lines of the CI failure were in the tests: the lead above two
periods ("The lead on the null device", above). `test_lead_early_callback`
in `tests/adapt/audio_test.c` gives the scripted device warm-up callbacks
8 ms late and then one on time, and checks that the lead is two periods
plus 8 ms and that a sound at `now + lead` starts on its frame. The
Python and MEX tests now check only that the lead is between -0.5 s and
0.5 s.

Verification, Windows 11, MSVC 19.44 (Visual Studio 2022) for x86
(`cmake -A Win32`): every target that does not need SDL3 builds, and
`test_audio` passes. CPython 3.10 for x86 builds the `ysp-audio` wheel
and passes its tests.

Since 2026-10-28 CI builds no 32-bit Windows wheel (64-bit only; see
docs/bindings.md). The header keeps its x86 path, because the headers
stay portable C99.

## UTF-8 paths (v0.7.3)

A WAV path (`yau_wav_desc.path`, `yau_wavw_desc.path`) is UTF-8 on every
platform, as ysp/dataset.h, ysp/pack.h and ysp/video.h 0.6.0 take paths.
Before v0.7.3, `fopen()` on Windows read the path in the ANSI code page,
so a folder named with a character outside it (Omega on Windows-1252)
did not open. The video-paths work found this: ysp/video.h 0.6.0 opens
a soundtrack's WAV file itself and hands this header a reader.

On Windows the path is converted with `MultiByteToWideChar(CP_UTF8,
MB_ERR_INVALID_CHARS)` and opened with `_wfsopen()`: a read shares every
access, a write denies other writers, as ysp/dataset.h opens its files.
Codes:

- A path that is not UTF-8, or longer than 1023 UTF-16 units:
  `YAU_ERR_ARG` (Windows only; a POSIX name is any bytes).
- A missing file or folder: `YAU_ERR_IO`, as before, with "no such
  file" in the message. ysp/video.h gives `YVID_ERR_NOT_FOUND` here, but
  in this header `YAU_ERR_NOT_FOUND` means a sound id that is not among
  the last 256, and a missing file always was `YAU_ERR_IO`.

The bindings pass UTF-8: Python's `PyUnicode_FSConverter()` (UTF-8 on
Windows, PEP 529), and the MEX `ysp_audio` 1.0.2 `mxArrayToUTF8String()`
in MATLAB (1.0.1 used `mxArrayToString()`, the local code page; Octave
keeps char as UTF-8).

Tests: `test_wav_paths` in `tests/adapt/audio_test.c` writes a WAV file
with `yau_wavw` in a folder named with Omega, Zhe, a CJK ideograph and
U+1F3AC (a surrogate pair in UTF-16), probes it, and checks the codes and
messages above. It passes with MSVC 19.44 x64 and x86, MinGW-w64 gcc
(the mutation runner) and WSL2 gcc 11.4 and clang 11. Mutants `pa-01`
(the path in the ANSI code page), `pa-02` (no "no such file") and
`pa-03` (a path that is not UTF-8 tried as a file) are killed.
`test_wav_utf8_path` (Python) and `test_mex_audio.m` (MATLAB, Octave)
open a file in such a folder through the bindings. In Octave 10.1 the
folder has Omega, Zhe and the CJK ideograph only: Octave's own `fopen`
and `copyfile` fail on a character outside the BMP (`fopen` gives -1),
so the test cannot make the file there.

## CoreAudio (v0.8.0)

Before v0.8.0, CoreAudio ran only as compiled code: no Mac had run it. On
the first Mac, every CoreAudio onset was a callback-time fit, unconfirmed,
and the claim left out the largest latency. This section tells what the
HAL reports, what the header now does with it, and why.

All numbers in this section come from a second machine: an Apple M2 Mac
mini, macOS 27.0.1, Apple clang 21, miniaudio 0.11.25, ysp/rt.h 0.9.1. Its
two outputs are a GBT M27Q monitor over HDMI and the built-in speakers. It
has no audio input and no loopback cable. So every number here comes from
the HAL's time stamps, the device's properties or the ysp_rt clock, and
none from sound. Other agents compiled on the machine during the
functional runs, so their numbers are not timing results; the timing
runs ran later on the quiet machine, on ysp/rt.h 0.10.0
([Timing runs](#timing-runs-2026-11-05)). The probes are in
`tests/probe/coreaudio/`.

### What the HAL reports

`hal_probe` opened each output through miniaudio as the header does
(no format asked for) and read the properties:

| Property | M27Q (HDMI) | Mac mini Speakers |
|---|---|---|
| Transport | `hdmi` | `bltn` |
| UID | `1C540D27-0000-0000-0220-010380462778` | `BuiltInSpeakerDevice` |
| Nominal and actual rate | 48000, 48000.000 | 48000, 48000.000 |
| Virtual format (what the HAL mixes) | float, 2 channels, interleaved | float, 2 channels, interleaved |
| Physical format | 24-bit integer in 32 bits | float |
| Device latency (`kAudioDevicePropertyLatency`) | 88 frames | 72 frames |
| Safety offset | 320 frames | 76 frames |
| Stream latency (`kAudioStreamPropertyLatency`) | 0 frames | 408 frames |
| IO buffer range | 15 to 4096 frames | 15 to 4096 frames |
| Clock domain | `main` | `main` |
| Claim from the IO point, v0.7.3 / v0.8.0 | 8.500 / 1.833 ms | 3.083 / 10.000 ms |
| Claim from the callback, v0.7.3 / v0.8.0 | 18.500 / 18.500 ms | 13.083 / 21.583 ms |

The AudioUnit's client format (input scope) and device format (output
scope) were the same, float, 2 channels, 48000 Hz, and miniaudio's
converter was a passthrough. So the strict open holds on this Mac with no
change: miniaudio takes the rate from the AudioUnit's device side, and the
AudioUnit converts nothing.

v0.7.3's claim was the device latency plus the safety offset, and it left
out the stream latency. On the built-in speakers that is 408 frames
(8.5 ms), the largest part. The next section shows why the safety offset
is not part of the claim from the position point.

### The render time stamp

miniaudio's render callback receives the render's `AudioTimeStamp` and
drops it. A render notification on the same AudioUnit
(`AudioUnitAddRenderNotify`) gets the same stamp on the IO thread, just
before miniaudio's callback. Per render (`hal_probe`, 2 s, each device):

- The sample time starts at 0 when the AudioUnit starts and moves by
  exactly the frames of each render (480). It is the AudioUnit's own
  count, a constant offset from the device's sample time.
- The host time moves by 10.000 ms each render, and `mRateScalar` stays
  between 0.999997 and 1.000001. So the stamps are a smooth line, the
  HAL's model of the device clock, not raw observations.
- The host time minus the callback's entry was 16.56 to 16.66 ms on HDMI
  and 11.49 to 11.56 ms on the speakers. That is the IO buffer plus the
  safety offset: 480 + 320 frames (16.67 ms) and 480 + 76 frames
  (11.58 ms). So the stamp is the time at which the HAL puts the frame at
  the IO point, the safety offset ahead of the hardware's position.

After the IO point, Apple's headers give the device latency plus the
stream latency ("the total latency for the stream is the device latency
summed with the stream latency"). So the claim from the position point is
that sum ("coreaudio:ltnc+strm"), and the claim from the callback adds the
safety offset and the IO buffer.

A stall. A 30 ms sleep in the 100th callback on the speakers: the next
stamp's sample time moved 1944 frames, 1464 more than the 480 of the
block before, and its host time 40.5 ms. The HAL sent one
`kAudioDeviceProcessorOverload` notice. The callback after the stall was
11.5 ms ahead of its stamp again. So the HAL skips the device frames that
the stall took, and every later stream frame plays that many frames later.

### Design

**Position source.** Three options:

1. Callback entry times, fitted by the lower envelope (v0.7.3). They are
   late by the scheduler's jitter, and the onset is the callback's time,
   16.7 ms (HDMI) before the frame reaches the IO point.
2. `AudioDeviceGetCurrentTime()` in each callback. This gives the
   device's sample and host time now, but a stream frame's device sample
   still needs the render's stamp, and it is one more HAL call a block.
3. The render stamps (kept). Each pairs the block's first stream frame
   with the HAL's host time for it. They cost no extra call.

The stamp's time is in the future when the block renders. As a report it
would confirm a frame that the HAL has not yet taken. So the header keeps
the last 128 renders, and a block's report is the newest earlier render
whose host time has passed (8.5 ms old on the speakers, at 480 frames).
That keeps CONFIRMATION's meaning: the frame has reached the IO point.
128 renders hold the stamps up to 127 IO buffers ahead, which covers a
15-frame buffer with a safety offset of 1800 frames.

The report's position counts device frames since stream frame 0, so it
includes the frames the HAL skipped. This is the case "a device whose
position counts the silence it played" in UNDERRUNS. A render whose sample
time moved more than the frames handed since the last one is a skip.
Its own pair goes to the core at once, so the core sees the position past
the frames written by exactly the skip. The core then records one XRUN
with that gap and shifts the fit by it, and the fit stays ready. Before,
a WASAPI-style halt restarted the fit, which takes 0.5 s to be ready
again and 5 s to fit a slope. A sample time that moves back (not seen)
gives YAU_TICK_XRUN and the fit starts over.

**miniaudio or a backend of our own.** The header keeps miniaudio and
adds direct CoreAudio calls beside it: two AudioUnit calls
(`AudioUnitAddRenderNotify`, `AudioUnitRemoveRenderNotify`), taken from
the framework that miniaudio loaded (with `MA_NO_RUNTIME_LINKING`,
linked), property reads through miniaudio's `AudioObjectGetPropertyData`,
and one property listener. miniaudio still does the device list, the
format, the IO buffer size and the AudioUnit. An IOProc of the header's
own (`AudioDeviceCreateIOProcID`) would skip the AudioUnit, but it is a
second backend to keep. No measurement shows that the AudioUnit costs
anything yet; the timing runs below can show it.

**Host time to the ysp_rt clock.** `mHostTime` counts
`mach_absolute_time()` units: 125/3 ns on this Mac (24 MHz).
ysp/rt.h 0.9.1 reads `CLOCK_MONOTONIC` on macOS. `clock_offset` measured
it against `mach_absolute_time()`:

| Property | Result |
|---|---|
| `clock_getres(CLOCK_MONOTONIC)` | 1000 ns; every value read was a multiple of 1000 ns |
| `CLOCK_MONOTONIC` minus `mach_absolute_time()` | 106946 s: it counts the time the Mac slept, and `mach_absolute_time()` does not |
| The same over 32 s | steady within 0.6 us for 23 s, then down 152 us in 8 s (about -20 ppm): the clock's frequency is adjusted |
| `CLOCK_MONOTONIC` minus `mach_continuous_time()` | -4.164 s, and it moved with the frequency adjustment |

A reading is the largest of 20000 pairs every 0.1 s; single readings up
to 27 us high were preemptions between the two reads (other agents were
compiling). So with ysp/rt.h 0.9.1 no fixed conversion maps a host time
to the ysp_rt clock. ysp/rt.h 0.10.0 moves `yrt_now_ns()` to
`mach_absolute_time()` scaled by `mach_timebase_info()`, and
`yrt_ticks_to_ns()` converts mach units. With ysp/rt.h 0.10.0 or later
the header converts `mHostTime` by the timebase alone, with
`yrt_ticks_to_ns()`'s own split arithmetic on the timebase read at open;
the exact mapping needs that ysp/rt.h. With an older ysp/rt.h, each block maps its reports
through the offset of the two clocks read at the callback's entry: the
ysp_rt read is whole microseconds, so a report can be up to 1 us early,
and the reports then follow the clock's frequency adjustment, as every
other ysp_rt time does. The core test checks the conversion at 125/3 and
1/1 (Intel Macs).

**IO buffer.** miniaudio sets `kAudioDevicePropertyBufferFrameSize` to
`desc.period` (480 by default, 10 ms). It is a setting of this process.
`audio_clockstats --period 128` and `--period 32` ran with 2.667 ms and
0.667 ms callbacks on the speakers, and 128 on HDMI, with no XRUN record
in 3 s. So unlike the WASAPI laptop (10 ms only), the period is a real
lever on a Mac, and it moves the lead. `caps.buffer` is now the IO buffer
(it was miniaudio's 3 periods, which the HAL does not have).

**Rate.** The nominal and actual rates were 48000 and 48000.000 at open on
both devices, and both are in the clock domain `main`. The header reads
the actual rate once, for the describe line; the fit measures the rate
against the ysp_rt clock and tracks it. The timing runs on ysp/rt.h
0.10.0 measured the speakers +1.95 to +2.75 ppm fast against
`mach_absolute_time()`.

**Hog mode.** miniaudio refuses exclusive mode on CoreAudio
(`MA_SHARE_MODE_NOT_SUPPORTED`), so `desc.exclusive` failed to open. Now
the header opens shared and then takes hog mode
(`kAudioDevicePropertyHogMode` set to its pid, read back). Measured: the
open ran with `hog=1`; a second hog-mode open from another process failed
and named the holder's pid; a shared open from another process still got
callbacks and stamps (whether its sound played was not measured); after
close the property read -1. Hog mode does not skip a mixer as WASAPI
exclusive mode does: on macOS each client's IO goes through the same HAL
path. Whether it changes timing is one of the timing runs. Kept for now:
it stops other processes' hog-mode use of the stimulus device, and its
cost is three property calls.

**The default device.** Opened as "the default" (no device id),
miniaudio follows a default-device change: it opens the new default at
its own format, through its converter, and posts "rerouted". v0.7.3 then
set LOST, but the sound went on, on the new device. Measured with
`audio_clockstats` and `kAudioHardwarePropertyDefaultOutputDevice` set
during the run: v0.7.3 gave LOST and one XRUN record, and its callbacks
went on; v0.8.0 opens the default by its id, and the stream stayed on the
speakers with 0 XRUN records. The sound stays where the program opened
it, as an experiment needs.

**The device goes away.** With the stream on HDMI, `pmset displaysleepnow`
(3 runs): about 3.6 s later the monitor's audio device went away (its
object answered `kAudioHardwareBadObjectError`), the IsAlive listener
fired once and the device list changed. miniaudio posted nothing. The
AudioUnit went on running on the built-in speakers
(`kAudioOutputUnitProperty_CurrentDevice`), at 512 frames a render, with a
jump in its sample time. So a sound meant for the monitor would have
played on the speakers. The header now listens to
`kAudioDevicePropertyDeviceIsAlive`: when the device dies it sets LOST,
gives no more reports and writes silence. One `audio_schedule` run on
HDMI lost its device this way during the run: the describe line said
`dead` and LOST, and the onsets stopped. After the display woke, the
monitor's device came back as a new object, with a suffix on its UID,
and the system's default output stayed on the speakers.

Two more states of the Mac stop audio. In a dark wake (display off, the
system in a maintenance wake after idle sleep), an open got no callback
in 5 s (2 opens of `audio_clockstats`); after a full wake it opened.
Idle system sleep stops the IO thread. So a rig runs with display and
system sleep off, or under `caffeinate -d -i`, and
`tests/probe/coreaudio/run.sh` uses that.

**The describe line** has the driver stack that rig_spec section 13
asks for: `transport=hdmi uid=... reports=hal(N) latency=88 safety=320
stream_latency=0 io_buffer=480 hal_rate=48000/48000.000 hog=0 skips=0`,
and `dead` when the device went away.

**The IO thread.** On CoreAudio, miniaudio sends its "started" notice on
the thread that called start, not on the IO thread. So
`yau_rt_thread_init()` ran on the frame thread: every ring record had the
frame thread's tid, the trace named the frame thread "yau device", and
ThreadSanitizer found the race on the tid. The IO thread now sets itself
up in its first callback on CoreAudio.

**Tier.** 3. The frames are confirmed by the HAL's stamps (no
UNCONFIRMED flag), but no loopback has checked any Mac.

### What ran

All functional, on the shared machine, at -40 dBFS:

| Program | Speakers | HDMI |
|---|---|---|
| `test_audio` (core test) | passed | |
| `audio_clockstats`, 2 to 4 s | 480, 128, 32 frames; hog mode; a 30 ms stall: one XRUN record, gap 1460 frames, the fit kept | 480, 128 frames |
| `audio_schedule` | 14 of 14 onsets on the planned frame, confirmed, tier 3; at 480 and 128 frames | 14 of 14, the same; one run lost the device at display sleep (above) |
| `audio_tone` | 2 of 2 | 2 of 2 |
| `audio_capstats` | no input: "Core Audio did not open the input (Invalid argument)" | |
| `audio_clockstats` under ASan and UBSan, and ThreadSanitizer | clean, after the IO thread fix | |

Builds: C99 to C11 with `-Wall -Wextra -Wpedantic -Wshadow
-Wfloat-conversion -Werror`, C++17, and `MA_NO_RUNTIME_LINKING` with the
three frameworks linked (that build also ran). The examples that need an
input (first sound, voice RT, loopback latency, AV sync) did not run.

### Tests and mutations

The time line's arithmetic is in the core, so `tests/adapt/audio_test.c`
runs it without a device (it defines `YAU__CA_CORE`).
`test_coreaudio_math` checks the mach unit conversion (125/3 and 1/1), the
claims from the two devices' properties, and the reports of a scripted
time line: two renders ahead, a skip of 100 frames, a stamp without valid
times, a rewind. `test_coreaudio_line` puts a scripted HAL under the
core, at 480 and at 32 frames, 800 frames ahead: 20 of 20 onsets on the
truth's frame and within 1 us of its time, confirmed, tier 3; no report
from the future except the skip's own; a 30 ms stall gives one XRUN with
`p_off` equal to the skipped frames, the fit stays ready, the sound in
flight is flagged XRUN and the next lands on the truth; a rewind restarts
the fit. Mutants `ca-01` to `ca-09` in `tests/mutate/audio.toml`: 9 of 9
killed. Hog mode, the IsAlive listener and the silence after LOST need a
device; they ran on the Mac as above and have no mutant.

### Timing runs (2026-11-05)

One command a condition, from the repository root, with the display awake
(the script holds it awake). Each `clockstats` condition prints the
program's summary and one table row from `analyze.py`.

Conditions, both outputs: the same Mac on AC power, no other agent
running, one condition at a time. The build is RelWithDebInfo, Apple
clang 21, in the integration worktree `mac-integration`: this header
(0.8.0 with the host-time fix) with ysp/rt.h 0.10.0, whose `yrt_now_ns()`
is `mach_absolute_time()` scaled by the timebase. So the reports map to
the ysp_rt clock by the timebase alone.

- Built-in speakers: 02:52 to 03:35, the session locked, the build at
  6550b6e. Before the runs the Mac was in a dark wake and the speakers
  gave no callback; `caffeinate -u` brought a full wake.
- HDMI (the M27Q): later the same day, after the screen probe finished,
  the display awake, a macOS Screen Sharing session active. The
  coordinator ran them; this note's analysis is of their CSV files.

`audio_clockstats`, silence (`load`: 8 spinning threads and a 60 Hz frame
loop that spins 8 ms a frame and plays a silent sound each frame):

| Condition | Callbacks | Interval p1 / p50 / p99 / max ms | XRUN records | Residual from one line: sd / p99 / max us | Residual from 10 s lines: p99 / max us | Steps over 1 us: count / max us | Bend: range of 10 s means us | Drift ppm | Report age p50 / max ms | Time line cost p50 / p99 us |
|---|---|---|---|---|---|---|---|---|---|---|
| speakers, idle, 480 frames, 10 min | 60036 | 9.90 / 10.00 / 10.11 / 10.18 | 0 | 3.97 / 11.64 / 12.87 | 0.17 / 1.57 | 1 / 1.51 | 16.23 | +2.74 | 8.47 / 8.61 | 0.96 / 3.12 |
| speakers, load, 480 frames, 3 min | 18037 | 9.92 / 9.99 / 10.09 / 10.11 | 0 | 4.41 / 10.30 / 13.50 | 0.33 / 2.31 | 1 / 1.69 | 14.15 | +1.95 | 8.44 / 8.56 | 0.67 / 2.12 |
| speakers, idle, 128 frames, 3 min | 67624 | 2.64 / 2.67 / 2.69 / 2.70 | 0 | 3.30 / 7.50 / 8.69 | 0.53 / 1.33 | 2 / 1.45 | 10.56 | +2.47 | 1.09 / 1.13 | 0.21 / 0.38 |
| speakers, idle, 32 frames, 3 min | 270481 | 0.64 / 0.67 / 0.69 / 0.72 | 0 | 0.42 / 0.85 / 0.91 | 0.17 / 1.58 | 1 / 1.37 | 1.39 | +2.63 | 0.43 / 0.47 | 0.21 / 0.38 |
| speakers, hog mode, 480 frames, 3 min | 18035 | 9.90 / 10.00 / 10.11 / 10.18 | 0 | 0.30 / 0.82 / 1.44 | 0.18 / 1.42 | 1 / 1.52 | 1.18 | +2.69 | 8.47 / 8.61 | 1.00 / 5.25 |
| speakers, a 30 ms stall every 10 s, 1 min | 6017 | 9.92 / 10.00 / 10.10 / 40.71 | 6 of 6 stalls | 0.14 / 0.31 / 1.63 | 0.28 / 1.67 | 1 / 1.51 | 0.21 | +2.73 | 8.47 / 8.60 | 0.83 / 4.67 |
| HDMI, idle, 480 frames, 10 min | 60015 | 9.96 / 10.00 / 10.05 / 10.15 | 0 | 3.35 / 8.77 / 14.17 | 7.65 / 10.67 | 1609 / 15.69 | 8.22 | +2.79 | 3.36 / 3.50 | 0.33 / 1.17 |
| HDMI, load, 480 frames, 3 min | 18036 | 9.98 / 10.00 / 10.02 / 10.08 | 0 | 4.30 / 11.97 / 19.78 | 7.05 / 10.65 | 419 / 10.94 | 11.12 | +1.99 | 3.32 / 3.42 | 0.38 / 0.75 |
| HDMI, idle, 128 frames, 3 min | 67548 | 2.64 / 2.67 / 2.69 / 2.73 | 0 | 4.45 / 10.68 / 13.07 | 6.32 / 8.79 | 454 / 13.04 | 14.65 | +2.49 | 1.35 / 1.41 | 0.17 / 0.29 |

Render cost with 0 voices, mean / p99: 7.8 / 23.3 us (speakers, idle,
480 frames), 6.0 / 15.0 us (HDMI, idle, 480 frames), 1.5 / 2.0 us at 128
frames. The frame thread under load, `yau_play_at()` and `yau_update()` a
frame: 0.85 us mean, 1.67 us p99 (speakers); 0.32 us mean, 0.79 us p99
(HDMI).

What the table says:

- **No underrun** in 38 minutes without stalls on the two outputs, at 480,
  128 and 32 frames and under load. Each 30 ms stall gave one XRUN record
  of 1468 to 1476 frames (30.6 to 30.75 ms), and the fit stayed (spread
  127 ns at the end; the reports' one line, in device frames, 0.14 us sd
  across all six skips).
- **Steps on HDMI.** On the speakers the HAL's line is smooth: each
  report's time step is within 1 us of the line's for its frames in all
  but 1 or 2 steps a run, and within 10 s the reports lie on a line to
  0.17 to 0.53 us p99. On HDMI the HAL moves its line in steps: 419 to
  1609 steps over 1 us a run, at most 15.7 us, and a residual from 10 s
  lines of 6.3 to 7.7 us p99. The steps come every 26 renders at 480
  frames and every 96 at 128, so about every 12288 frames (0.256 s) of
  device time; the HAL's new anchor of its time line at each wrap of the
  device's IO ring is the likely cause, not checked. The fit takes the
  least late report of each 200 ms over 205 s, so a step moves it by a
  part of a step: its spread at the end was 2.4 to 4.2 us on HDMI against
  0.1 to 4.4 us on the speakers.
- **Bend.** The line also bends over minutes: the mean residual of 10 s
  windows ranged over 8.2 to 14.7 us in the three HDMI runs and 10.6 to
  16.2 us in three of the six speaker runs (idle at 480 frames, load,
  128 frames); in the other three (32 frames, hog mode, stalls) it stayed
  in 0.2 to 1.4 us. So HDMI shows it too. The three speaker runs without
  it ran last in the speaker session, so the bend follows the time of the
  run, not the device; its cause is not known. The fit refits each second
  and follows it. 16 us over minutes is under a frame (20.8 us).
- **Drift.** +1.95 to +2.79 ppm against `mach_absolute_time()` on both
  outputs, though all three clocks are on the SoC (clock domain `main`).
  The two loaded runs had the lowest (+1.95 and +1.99 ppm).
- **Cost.** The time line costs 0.2 to 1.0 us a callback at the median
  and at most 5.3 us at p99. A report is 8.5 ms old on the speakers and
  3.4 ms on HDMI at 480 frames (the stamp is 11.6 and 16.7 ms ahead), 1.1
  and 1.4 ms at 128.
- **Hog mode** changed nothing measurable on the speakers: the same
  interval percentiles, report age and 10 s residual as the shared idle
  run.

`audio_schedule` at -40 dBFS (14 sounds, then the lead probe of 10 silent
sounds a lead):

| Condition | Onsets confirmed, tier 3 | Residual min / max us | Shortest safe lead | `yau_lead_ns()` median |
|---|---|---|---|---|
| speakers, 480 frames | 14 of 14 | -7.6 / +10.2 | 25 ms (1 of 10 late at 20 ms) | 25.6 ms |
| speakers, 128 frames | 14 of 14 | -2.5 / +6.4 | 8 ms | 8.2 ms |
| speakers, hog mode, 480 frames | 14 of 14 | -0.3 / +8.9 | 20 ms | 26.3 ms |
| HDMI, 480 frames | 14 of 14 | -10.9 / +9.9 | 30 ms (2 of 10 late at 25 ms) | 31.6 ms |
| HDMI, 128 frames | 14 of 14 | -3.4 / +3.4 | 12 ms | 13.2 ms |

The plan puts each sound on the nearest frame by the fit of its time, so
the residual is within the half frame (10.4 us) of that fit. The record's
time is the fit when the frame is confirmed, a refit later; one HDMI
residual is 0.5 us past the half frame because the fit moved that much
between the two (a step, above). The lead at 480 frames is 20 to 25 ms on
the speakers and 30 ms on HDMI, whose safety offset is 244 frames (5.1 ms)
longer. One run each, so the 5 ms between shared and hog mode on the
speakers is one late sound in 10, not a property of hog mode. A 128-frame
IO buffer cuts the lead to 8 ms (speakers) and 12 ms (HDMI), against
40 ms on the WASAPI laptop.

Every time here is the HAL's IO point on the device clock fit. The claims
put the output 480 frames (10.0 ms) later on the speakers and 88 frames
(1.8 ms) later on HDMI. The HDMI claim ends at the HDMI link: it excludes
whatever the monitor does with the sound before its speakers or its
headphone jack, and nothing on the Mac can see that. Only a line-in or a
microphone run on each output gives the acoustic offset
(`desc.onset_offset_ns`), so both outputs stay tier 3.

| Command | Time |
|---|---|
| `sh tests/probe/coreaudio/run.sh idle-spk` | 10 min |
| `sh tests/probe/coreaudio/run.sh idle-hdmi` | 10 min |
| `sh tests/probe/coreaudio/run.sh load-spk` | 3 min |
| `sh tests/probe/coreaudio/run.sh load-hdmi` | 3 min |
| `sh tests/probe/coreaudio/run.sh p128-spk` | 3 min |
| `sh tests/probe/coreaudio/run.sh p128-hdmi` | 3 min |
| `sh tests/probe/coreaudio/run.sh p32-spk` | 3 min |
| `sh tests/probe/coreaudio/run.sh hog-spk` | 3 min |
| `sh tests/probe/coreaudio/run.sh stall-spk` | 1 min, 6 stalls |
| `sh tests/probe/coreaudio/run.sh sched-spk` | 25 s |
| `sh tests/probe/coreaudio/run.sh sched-hdmi` | 25 s |
| `sh tests/probe/coreaudio/run.sh sched-spk-p128` | 25 s |
| `sh tests/probe/coreaudio/run.sh sched-hdmi-p128` | 25 s |
| `sh tests/probe/coreaudio/run.sh sched-spk-hog` | 25 s |

Not run: 32 frames, hog mode and stalls on HDMI (the script has no such
conditions).

## Bindings

`ysp-audio` 0.10.1 (Python `ysp.audio`; from 0.10.0, `caps()["id"]` and
`Capture.info()["id"]`) and the MEX function `ysp_audio` 2.1.0 (from
2.1.0, `id` in `'caps'` and `'capture_info'`) bind this header for a PsychoPy or Psychtoolbox experiment, and own
the one audio implementation that `ysp-vis` shares through a C table
([bindings.md](bindings.md#sharing-one-implementation-across-modules)).
Both compile miniaudio 0.11.25 in. The Python reference is
[bindings/python/ysp_audio/README.md](../bindings/python/ysp_audio/README.md);
the MEX commands are in [bindings/mex/README.md](../bindings/mex/README.md#ysp_audio).

### What is bound

- The device: `Audio(...)` / `'open'` with every desc field a user sets
  (device name part, backend, rate, channels, sample, exclusive, period in
  seconds, voices, queue, min_tier, onset_offset, arena size,
  device_index); `caps()`, `describe()`, `lead`, `frame_at()`,
  `time_of()`, `update()`, `close()`. `devices()` lists the names the open
  matches.
- Buffers in the arena: `tone()`, `noise()`, `click()`, a host buffer
  (float32 or float64; NumPy, `array.array`, a list; a MATLAB matrix of
  frames x channels), `load_wav()`, `arena_reset()`; a buffer from before
  a reset is refused.
- Playing: `play_at(buffer, t)`, `play()` with gain, a channel list,
  offset, frames and loops, `cancel()`, `stop()` with a ramp, `gain()`.
- The record (`Onset`, a MEX struct): every field of `yau_onset`, times in
  seconds with the exact ns beside them, the tier and the flags, and
  `pending`. `wait()` releases the GIL; another thread's call on the same
  `Audio` meanwhile raises `BusyError`, because the handle has one frame
  thread.
- Streams fed by the host (`Stream.write()`, `'stream_write'`) and WAV
  files streamed (`Wav.feed()`, `'wav_feed'`): the producer is a host
  thread or the frame loop, never the device thread. `sample_at()` and
  `time_of()` give the lock of a started stream.
- Capture: `Capture(...)` / `'capture_open'`, `read()` (frames x
  channels and the capture frame of the first row), `time_of()` (an int
  frame, or a float from a detector), `frame_at()`, `info()`.
- `wav_info()` (`yau_wav_probe()`), `db()`, `now()`.

### Enums

`ysp-audio` 0.9.1.1 and `ysp_audio` 2.0.0 follow the bindings' rule of
one spelling per value ([bindings.md](bindings.md#one-way-enums)). Python
takes and gives members of `ysp.audio`'s classes; MEX takes and gives
their names in lower case. Both read one table,
`bindings/python/ysp_audio/ysp_audio_bind.h`.

| Class (MEX set) | Members | C |
|---|---|---|
| `Backend` (backend) | `AUTO`, `WASAPI`, `COREAUDIO`, `ALSA`, `PULSE`, `WEB`, `NULL` | `yau_backend` without `CUSTOM` |
| `Sample` (sample) | `F32`, `S16`, `S24` | `yau_sample` |
| `Dist` (dist) | `GAUSS`, `UNIFORM` | `YAU_GAUSS`, `YAU_UNIFORM` |
| `Tier` (tier) | `UNKNOWN`, `T1`, `T2`, `T3`, `SIM`, `WEB` | `yau_tier` |
| `OnsetFlag` (flags; an `IntFlag`, a MEX cell) | `PENDING`, `LATE`, `CANCELED`, `STOPPED`, `XRUN`, `CLIPPED`, `UNCONFIRMED`, `BELOW_TIER`, `LOST`, `GAP` | `YAU_ONSET_*` |
| `PosSource` (pos_source) | `CALLBACK`, `DEVICE` | `YAU_POS_*` |
| `StreamState` (state) | `IDLE`, `QUEUED`, `WAITING`, `PLAYING`, `ENDED` | `YAU_STREAM_*` |
| `WavFormat` (format) | `S16`, `S24`, `S24_32`, `F32` | `YAU_WAV_*` |

Decisions:

- `Tier` is this module's own class, not `ysp.input.Tier`. `yau_tier` has
  `WEB` (a browser's estimate), which `yin_tier` does not, and an owner's
  class must hold every member of a user's table. The names agree where
  the sets do (`T1`, `SIM`). No other module takes or gives these sets:
  ysp-vis reaches an `Audio` through the C table and passes no enum value.
- `min_tier` takes `T1`, `T2` or `T3`; left out, it is off. `desc.min_tier`
  is 1 to 3, with 0 for off ([Enum values in the parameter
  table](#enum-values-in-the-parameter-table-v070)), so `UNKNOWN` as "off"
  would be a second spelling of leaving it out, and `SIM` and `WEB` are
  refused there.
- `preroll` is seconds only. `0` starts at once (`YAU_PREROLL_NONE`), as
  it did before; `'none'` was a second spelling of `0` and is gone. Left
  out (Python: or `None`) it is the header's default, a quarter of the
  ring.
- `devices()` gives each device's backend as a member, or `None` (MEX:
  `''`) for a miniaudio backend that the header does not drive (JACK,
  DirectSound), which miniaudio can pick for the list under `AUTO`.
  Before, it was miniaudio's own name (`"PulseAudio"`).
- `Backend` leaves out `CUSTOM`: it needs a C device table (`desc.dev`),
  which is not bound.
- `FOREVER` (a `loops` value), `MAX_VOICES` and `MAX_CHANNELS` stay ints.
  MEX has no `'constants'`: no set comes in a numeric array.

### What is not bound, and why

- `desc.source` and `desc.dev` (the Audio source and Audio device
  extensions): their functions run on miniaudio's real-time thread, which
  must not take the GIL or enter MATLAB ([rt.md](rt.md#bindings) set this
  rule). A host producer fills a stream instead.
- `desc.ring` and its records: the handle's records (`result()`, `wait()`)
  carry the same fields, and a binding of `yrt_ring` is open in
  [rt.md](rt.md#bindings).
- DUPLEX (`desc.capture`): an `Audio` and a `Capture` open apart; one
  duplex device would need a second owner of the capture handle.
- The detectors (`yau_vkey`, `yau_edge`) and the WAV writer: pure
  functions that NumPy, MATLAB's `audiowrite()` and the analysis already
  do on the captured frames; `yau_capture_save()` needs the writer.
- The arena given by the caller (`desc.arena`), `yau_alloc()` without
  data, the mixing helpers (`yau_fill_tone()`, `yau_ramp()`, `yau_mix()`):
  the buffer calls cover them.
- The parameter table (`yau_params()`): for a player's loader.
- No device list in the header: `devices()` calls miniaudio's
  `ma_context_get_devices()` with the same backend, the list whose names
  `desc.device` is matched against.

### Header limit found

`yau_wait()` added the timeout to now, so `INT64_MAX` overflowed and timed
out at once. `ysp-audio` 0.7.1 and `ysp_audio` 1.0.0 passed 2^62 ns (146
years) for "forever" (`math.inf`, `Inf`). Fixed in v0.7.2
([A wait without end](#a-wait-without-end-v072)); the bindings pass
`INT64_MAX` again.

### Tests

On miniaudio's null device, so CI needs no sound card:

| Host | Result |
|---|---|
| Python 3.14, Windows 11, MSVC 19.44 | `ysp_audio` 22 tests, `share_test` 23 tests: pass (0.7.2) |
| Python 3.12, Ubuntu 22.04 on WSL2, gcc 11.4 | the same 22 and 23: pass (0.7.2) |
| Python 3.10.20 x64 and x86, Windows 11, MSVC 19.44 | `ysp_audio` 23 tests: pass (0.7.3) |
| MATLAB R2023a, Windows 11, MSVC 19.44 | `test_mex_audio` 58 checks: pass (1.0.2); `test_mex_share` 26 checks: pass (1.0.1) |
| Octave 10.1, Windows 11, MinGW-w64 gcc | `test_mex_audio` 58 checks: pass (1.0.2; its UTF-8 folder has no character outside the BMP, which Octave's `fopen` refuses); `test_mex_share` 26: pass (1.0.1) |
| Octave 6.4, Ubuntu 22.04 on WSL2 | 54 and 22 checks: pass (1.0.0; not run for 1.0.1) |
| Python 3.12.14, Linux desktop (Debian 12, liquorix 6.11.5), gcc 12 | `ysp_audio` 26 tests, `share_test` 23 tests: pass (0.9.1.1); stub: `gen_stubs --check` and stubtest clean |
| Octave 7.3.0, the same desktop | `test_mex_audio` 132 checks: pass (2.0.0) |

One manual run on the default device (Speakers (Realtek(R) Audio), WASAPI
shared, 48 kHz): `example.py --device` and the same tone from MATLAB
R2023a gave confirmed onsets at tier 2, residuals 1.6 to 8.6 us, lead 47
to 48 ms. Not run: CoreAudio, ALSA or PulseAudio hardware through the
bindings, capture from a real input through the bindings, macOS.

### Cost

The i7-1360P laptop above, Windows 11, on AC, the measurement lock held
(load 4 to 20 % at the start), miniaudio's null device, 200 batches of 60
calls, a batch's mean per call:

| Host | `play_at(buffer, t)` p50 / p99 | An empty call (`now`) p50 / p99 |
|---|---|---|
| Python 3.14 | 343 / 922 ns | 78 / 332 ns |
| MATLAB R2023a | 5.9 / 11.1 us | 3.2 / 7.5 us |
| Octave 10.1 | 15.4 / 27.8 us | 12.6 / 23.6 us |

`play_at()` allocates nothing in the binding but the returned int (Python)
or double (MEX). A forwarded call through the shared table costs about
1 ns ([bindings.md](bindings.md#cost)).

## Linux: first runs (2026-10-12)

The Linux sections were measured on this work's own numbering, v0.5.0 and
v0.6.0, before the merges with v0.5.0 (capture), v0.5.1 (exclusive start)
and v0.5.2 to v0.7.3 above. The work is v0.9.0 (v0.8.0 before the merge with main's
v0.8.0 and v0.8.1, CoreAudio), and the sections say v0.9.0. Capture on
Linux is in "Linux: capture".

After the merge with v0.7.3 (2026-11-05, the same desktop),
`test_audio_pulse`, `test_audio_alsa`, `test_audio_alsa_capture` and
`test_audio_pulse_capture` pass in the output profile, and
`test_audio_pulse_capture` passes in the duplex profile ("Clamped latencies").
The 46 Linux mutants give the expected result.

The machine: Debian 12, kernel 6.11.5 liquorix, PulseAudio 16 (not
PipeWire), the Intel HDA codec's analog output (ALC3246) as the default
sink, miniaudio 0.11.25, gcc 12.2, ysp/audio.h v0.4.0.
`examples/audio/clockstats.c` (silence only) with `--backend alsa` or
`--backend pulse`, one run at a time.

**Strict open refuses the default.** PulseAudio's sinks run its
`default-sample-format`, `s16le` unless configured. A float project (the
default) asks for 24 bits or more, so both backends refused to open:
"device ... takes s16 samples, fewer bits than the project's". ALSA's
`default` device here is PulseAudio's ALSA plugin, so it gives the same
format. To run a float project, set `default-sample-format = float32le`
(or `s32le`) in PulseAudio's `daemon.conf`; or run a 16-bit project
(`desc.format.sample = YAU_S16`, `clockstats --s16`). The runs below are
16-bit projects; the system configuration was not changed.

| Backend, run | Device, period asked | Callbacks | Interval p1 / p50 / p99 / max, ms | xruns, gaps | Fit spread, us |
|---|---|---|---|---|---|
| ALSA, 10 s idle | PulseAudio's ALSA plugin, 480 | 1061 | 5.45 / 11.81 / 12.17 / 15.21 | 0, 0 | 615 |
| ALSA, 30 s, 20 spinning threads | same | 3062 | 5.38 / 11.73 / 12.07 / 15.07 | 0, 0 | 589 |
| PulseAudio, 10 s idle | Built-in Audio Analog Stereo, 360 | 3718 | 1.94 / 2.95 / 3.28 / 3.74 | 0, 0 | 551 |
| PulseAudio, 30 s, 20 spinning threads | same | 11919 | 1.74 / 2.86 / 3.19 / 4.42 | 0, 0 | 448 |

The same four runs on ysp/audio.h v0.2.1 gave the same pattern (0 xruns,
spreads 0.36 to 0.61 ms).

- Through PulseAudio's ALSA plugin the callbacks came irregularly: about
  every 11.8 ms with some at 5.5 ms, 106 per second for a 10 ms period.
- PulseAudio's own backend called back about every 3 ms, smaller than
  the 360 frames asked for.
- Neither backend reads a position (`pos=callback`), so the fit uses
  callback times: spread 0.45 to 0.61 ms, against 0.11 ms p99 for
  WASAPI's positions. Every onset is tier 3. The audio thread ran
  SCHED_OTHER: miniaudio's "highest" priority keeps the creating
  thread's policy on Linux.
- Next: a position source. PulseAudio gives stream timing info (a
  timestamp with the sink's latency); ALSA gives status timestamps, but
  only on a `hw:` device, which PulseAudio holds while it runs. The
  PulseAudio one is built in v0.9.0 (next section). A line-in run then
  gives the tier.

## Linux: a position from PulseAudio (v0.9.0)

PulseAudio answers `pa_stream_update_timing_info()` with a
`pa_timing_info`: the bytes the server has read from the stream
(`read_index`), the sink's latency (`sink_usec`, from the server's read
to the output), the transport delay, and a timestamp, in CLOCK_REALTIME.
miniaudio keeps the stream (`pulse.pStreamPlayback`) but does not ask for
timing updates, so the header asks from the audio callback; the reply
arrives in miniaudio's next pass of the PulseAudio main loop, and
`pa_stream_get_timing_info()` then returns it.

`tests/probe/audio_pulse/pulse_timing_probe.c` asked in every callback of
a miniaudio PulseAudio device (16-bit, 48 kHz, 480 frames) and logged
every reply: 6000 replies a minute, one per callback, stamped a median
27 to 31 us after the callback that asked. Each candidate position against its
time, fitted with one straight line over 60 s (5979 points):

| Position, at the reply's timestamp | Idle: sd / p99 / max of the residual, us | 20 spinning threads |
|---|---|---|
| `read_index` minus `sink_usec` | 2.1 / 7.9 / 14.8 | 0.9 / 2.8 / 20.0 |
| the same plus `transport_usec` | 13.9 / 21.1 / 70.9 | 3.7 / 9.7 / 51.3 |
| `read_index` alone | 139 / 286 / 389 | 105 / 234 / 425 |
| frames written, at the callback (the callback source) | 457 / 1561 / 1807 | 401 / 1064 / 2192 |

The device rate came out +3.8 ppm in both runs from the reports, and
-9.2 and +4.8 ppm from the callbacks. `sink_usec` was 2.7 to 3.5 ms, and
the transport delay 30 to 104 us.

So from v0.9.0 a PulseAudio report is (`read_index` / bytes per frame
minus `sink_usec` in frames, the reply's timestamp mapped from
CLOCK_REALTIME to the ysp_rt clock). The header asks at most every 50 ms:
each request costs libpulse an allocation and a round trip, and the fit
keeps one report per 200 ms. The describe line's OS claim is
`pulse:timing-info:0.000ms` (the sink's latency is inside the position).

What it is: PulseAudio's estimate of the frame at the output, from its
sink's latency query, which the server smooths. A line that straight is
partly the smoother's. It is the same kind of number as WASAPI's
position, the engine's estimate, and no API offers more; a loopback
(line-in, or a capture of the sink's monitor source) has not checked it,
so onsets stay tier 3.

A fault the first build showed: with a report every fifth callback, the
callbacks between them still fed the fit with their callback times (the
frames written, about one queue, 8 ms, ahead of the position). The fit
then sat 8 ms early, every report read as late, and the halt rule
("Halts") made an XRUN record every 0.92 s. Now a device that reports
positions feeds the fit only with reports: the rule v0.5.1 made for
WASAPI exclusive's first blocks ("Exclusive start"), found here on its
own.
`tests/adapt/audio_test.c` checks it on the scripted device with a
report every fifth block (offset 5.6 us, no XRUN; mutant `web-02`, which
was `pulse-00` before the merge made the same edit).

`audio_clockstats --backend pulse --s16`, 30 s each:

| Run | Callbacks | Interval p50 / p99, ms | xruns | Fit spread | Drift | Position read, us p50 / p99 / max |
|---|---|---|---|---|---|---|
| Idle | 11970 | 2.92 / 3.26 | 0 | 3.6 us | -3.81 ppm | 0.60 / 13.0 / 36.7 |
| 20 spinning threads | 11277 | 3.02 / 3.21 | 0 | 3.9 us | -3.80 ppm | 0.13 / 3.2 / 16.6 |

The drift's sign is the header's convention (the ysp_rt clock against the
device's); the probe's +3.8 ppm is the other way round.

`tests/adapt/audio_pulse_test.c` (`test_audio_pulse`, not in ctest; a
running server; `YAU_PULSE_TEST_REQUIRE=1` makes a missing server a
failure) plays 10 s of silence and checks the position source, the OS
claim, no xrun, a spread under 50 us, a drift within 100 ppm, and that the
frame written last plays after now and within 1 s (9.3 ms here).
`tests/compile/audio_pulse.cpp` checks the header's `pa_timing_info`
against `<pulse/def.h>`. Mutants `pulse-01` to `pulse-04` (and `web-02`
for the callback feed), all killed: the clock left on CLOCK_REALTIME, bytes taken as frames,
the source not declared, and the sink's latency not subtracted (the
spread passes 50 us, as the probe's `read_index` row says).

## Linux: ALSA exclusive (v0.9.0)

For the shortest periods, ALSA can open the card's own PCM (`hw:`), past
the sound server: the Linux counterpart of WASAPI exclusive mode. Two
things stood in the way. miniaudio's ALSA backend, asked for exclusive
mode with no device, tries `"default"` first, which on this machine is
PulseAudio's plugin. And PulseAudio holds the card while it runs, so `hw:`
opens only under `pasuspender` (or with the sink suspended, or on a rig
without a sound server).

The position. `snd_pcm_status()` gives the delay (frames from the one
playing to the last one written) and a timestamp; the frames handed to
ALSA less the delay is the frame at the output at that time. Status
timestamps are 0 until the PCM's timestamp mode is on, and CLOCK_REALTIME
unless the type is set to monotonic. `tests/probe/audio_alsa/alsa_status_probe.c`,
`hw:0,0` (the Intel HDA codec's analog output), 16-bit, 48 kHz, 240-frame
periods, three periods, under `pasuspender`, 30 s, a line fitted to each
candidate:

| Position | sd / p99 / max of the residual, us | Rate |
|---|---|---|
| frames written less the delay, at the status timestamp | 6.1 / 12.5 / 14.0 | +3.8 ppm |
| the same, at the callback's entry | 6.0 / 12.3 / 22.9 | +3.8 ppm |
| frames written, at the callback (the callback source) | 52.1 / 200 / 3427 | +4.3 ppm |

The same +3.8 ppm as PulseAudio's timing info: the same codec clock seen
through both. At 64-frame periods with three periods (10 s), the status
stayed RUNNING, the line's sd was 19 us and its largest residual 107 us,
with no jump.

From v0.9.0, on ALSA in exclusive mode:

- `desc.device` must name a card's device, an id like `:0,0` or
  `hw:0,0`; `open()` refuses otherwise ("ALSA exclusive mode needs a
  card's device ...").
- The PCM's timestamps are switched on (mode enable, type monotonic) and
  each callback reports the position above (`os_claim=alsa:status`).
- Three periods per buffer, miniaudio's default. The WASAPI rule (one
  period) became two on ALSA, and at 64 frames the reports then read as
  halts 25 times in 20 s; with three, none. Why two periods confused the
  halt rule was not worked out.
- A failed open names `pasuspender`.

On Linux the device thread also takes ysp/rt.h's ladder at its first
callback (SCHED_FIFO 1 under the rtprio grant of 50): miniaudio's
"highest" priority keeps the creating thread's policy on Linux. At 64
frames with 20 spinning threads, two 30 s runs each: SCHED_FIFO 0 and 0
underruns, the longest callback gap 2.9 and 3.2 ms; SCHED_OTHER 1 and 0,
4.1 and 5.0 ms (and 1 in an earlier run).

v0.5.1's silent buffer before the start ("Exclusive start") is not
written on ALSA. That fix is for a WASAPI driver state: an exclusive
stream started on an empty buffer that stayed starved for the whole run.
miniaudio's ALSA backend calls `snd_pcm_start()` before its first write;
its own comment says the PCM then underruns at once, and its write
recovers with `snd_pcm_recover()` and a second start. The position here
counts only the frames the header handed over (frames written less the
delay, read only while the PCM is RUNNING), so that start adds no frames
to it and gives no report before stream frame 0, and v0.5.1's
report-only fit keeps the first callbacks out of the fit. The runs below
had 0 underruns at 64 to 480 frames. Not measured:
whether a buffer written before the start changes the first callbacks'
times on ALSA.

`audio_clockstats --backend alsa --exclusive --device hw:0,0 --s16`,
under `pasuspender`:

| Period, frames | Load | Seconds | Underruns | Fit spread | Shortest safe lead |
|---|---|---|---|---|---|
| 480 (the default, two periods) | idle | 20 | 0 | 0.6 us | 39.86 ms |
| 240 (two periods) | idle, 20 threads | 20, 30 | 0, 0 | 0.4, 27 us | 19.64, 18.67 ms |
| 128 (two periods) | idle, 20 threads | 20, 30 | 0, 0 | 0.2, 2.6 us | 10.75, 9.45 ms |
| 128 (three) | idle | 20 | 0 | 21 us | 12.61 ms |
| 64 (three) | idle | 20, 30 | 0, 0 | 6.6, 23 us | 4.60, 4.92 ms |
| 64 (three, FIFO thread) | 20 threads | 30, 30 | 0, 0 | | |
| 32 (three) | idle | 20 | 1 | 42 us | 3.45 ms |

The two-period rows predate the three-period rule. The safe lead is the
header's (LEAD): how far ahead `yau_play_at()` must ask. So on this codec
a program that wants the least latency asks for 64-frame periods
(1.3 ms) and plays 5 ms ahead; 128 frames leaves more room under load.
WASAPI exclusive on the Windows laptop's codec was slower than its shared
mode ("Exclusive mode" above); here exclusive is the fastest path.

`tests/adapt/audio_alsa_test.c` (`test_audio_alsa`, not in ctest) checks
AUTO (next section), the list, the refusals, both spellings of the id,
and 10 s at 64 frames: the
device position, no underrun, a spread under 50 us (5.1 us here).
Mutants `alsa-00` to `alsa-05`, all killed. Tier 3: no loopback can
capture an exclusive stream, as on WASAPI.

## Choosing a device (v0.9.0)

`desc.device` was a part of the device's name, and the first device whose
name had it was taken. Names repeat: on this machine ALSA lists 26
playback devices, among them "HDA Intel PCH, HDMI 1" twice (`:0,7`,
`:0,1`) and "HDA ATI HDMI, HDMI 0" twice; a rig with an interface, a
headphone amplifier and HDMI has several plausible outputs. From v0.9.0:

- `desc.device` is first compared with each device's id: the WASAPI
  endpoint id, ALSA's `:card,device` (or `hw:card,device`), the
  PulseAudio sink name, the CoreAudio UID.
- Else it is a part of the name, and it must name one device: a part two
  devices share is refused, and the message lists them: "'HDMI 1' names
  4 playback devices; give one's id in desc.device: ':0,7' (HDA Intel
  PCH, HDMI 1) ':0,1' (HDA Intel PCH, HDMI 1) ...".
- `yau_list_devices(backend, out, cap)` gives each playback device's
  name, id and whether it is the default; `clockstats` and a rig's setup
  screen can show it.
- AUTO on Linux: next section.

A capture's `desc.device` follows the same rules, and
`yau_list_inputs()` lists the inputs ("Linux: capture").

## AUTO on Linux (v0.9.0)

Of the three Linux paths measured here (ALSA exclusive, PulseAudio, and
ALSA's `"default"`, which on a desktop is PulseAudio's plugin), ALSA
exclusive has the shortest safe lead (4 to 6 ms at 64-frame periods,
against 15 to 17 ms through PulseAudio) and a device position as good as
PulseAudio's; `"default"` has neither a position nor a short lead. AUTO
until v0.9.0 was ALSA's `"default"`, the worst of the three. So AUTO on
Linux is ALSA exclusive, and a program that wants the sound server (an
operator's machine, a demo beside a browser) says `YAU_BACKEND_PULSE`.
This is the strict choice elsewhere in ysp (STRICT OPEN; ysp/screen.h's
strict settle): the better path by default, the worse one by name. On
Windows AUTO stays WASAPI shared, because there shared measured faster
than exclusive and has the loopback check for tier 2.

- The device: `desc.device` if given; else, until v0.10.0, the first
  playback device of the card in `ALSA_CARD`, else of card 0 (`hw:0,0`
  here, the codec's analog output; the card's later devices are HDMI).
  This text said "`ALSA_CARD`, as alsa-lib reads it", which was wrong:
  alsa-lib reads `ALSA_PCM_CARD` first and its configuration's
  `defaults.pcm.card` after, and with a sound server running its
  "default" is the server. v0.10.0 has a rule for the card
  ([AUTO's card](#autos-card-and-the-device-opened-v0100)).
- The format: with nothing asked, miniaudio took 16 bits on this codec,
  which also does 32, and a float project was refused (STRICT OPEN). On a
  `hw:` device a project of 24 bits or more asks for 32, the device's own.
- The sound server: PulseAudio holds the card while it runs, so the open
  fails with "Device or resource busy". Psychtoolbox's PsychPortAudio
  (3.0.19, its `audioserver_autosuspend`, on by default) runs
  `pactl suspend-sink 1` and `pactl suspend-source 1` while it is active.
  The header did the same through libpulse in-process: on a busy card it
  suspended every sink and source, opened again, and resumed them at the
  last close and in an `atexit()` handler. Now it suspends only the
  sinks and sources of the card it opens ("Linux: capture", "The sound
  server"). A suspension outlives the client that asked (a sink
  suspended by `pactl` stayed SUSPENDED after `pactl` exited), so a
  program that dies without `exit()` leaves the card silent: `pactl
  suspend-sink 0` and `pactl suspend-source 0` resume it. The describe
  line's backend field says `ALSA,sound-server-suspended`.
  `desc.keep_sound_server` makes the open fail instead, naming
  `YAU_BACKEND_PULSE`.

Measured (`audio_clockstats` with no backend, PulseAudio running): the
sink went IDLE, SUSPENDED while open, IDLE after close; a float project
at 32 bits, 0 underruns, a 3.4 us fit spread and a 6.0 ms safe lead at
64-frame periods, 48.7 ms at the default 10 ms period.
`test_audio_alsa` checks AUTO: ALSA, exclusive, 32 bits, a device
position, the server suspended while open (its sinks SUSPENDED) and
resumed after, `/proc/asound/card0/pcm0p/sub0/status` RUNNING (the
default card's first device), and the refusal under
`desc.keep_sound_server`. Mutants `alsa-06` to `alsa-10`, killed: AUTO
not exclusive, no suspension, no resume, no 32-bit request, the card's
last device.

v0.9.1 (2026-11-06, documentation only): `trial_timed_response`
(examples/response/) found both rules the hard way. Run with no backend
on the Linux desktop, it took the card, and the desktop's sound stopped
for the run; with `YAU_BACKEND_PULSE` it was refused until it asked for
`YAU_S16`, because the sink is `s16le` ("Linux: first runs"). The
header's BACKENDS now says both where a reader chooses a backend: AUTO
takes the card for the program alone, and through PulseAudio the
project's resolution must not pass the sink's (`desc.format.sample =
YAU_S16`, or `default-sample-format = float32le` in `daemon.conf`).

## Linux: capture (v0.9.0)

Until this section the capture had not run on Linux. v0.5.0's code there
fitted callback times on every Linux path, and under AUTO it opened ALSA's
`"default"`: on this desktop PulseAudio's plugin, whose default source is
the sink's monitor (a copy of the output). This section gives what the
header does now, why, and what was measured.

Conditions for every number in this section: the Linux desktop (Dell
Precision 3680, i5-14500, Debian 12, kernel 6.11.5 liquorix, PulseAudio
17.0, the Intel HDA codec ALC3246, miniaudio 0.11.25, gcc 12.2),
2026-10-13, one run at a time, nothing else measuring. The codec's only
analog input is the front combo jack's microphone contact; nothing was
plugged in, so every input recorded its own noise. The card's PulseAudio
profile was `output:analog-stereo` (no input source; the monitor is the
default source), except where a row says "duplex profile" (the profile
`output:analog-stereo+input:analog-stereo`, set for the run and put back
after). "Load" is 20 threads spinning at normal priority.

### What the header does

| Desc | Device | Position | Buffer |
|---|---|---|---|
| AUTO | ALSA exclusive on the default card's first capture device (`hw:0,0`), 32 bits for a desc of 24 bits or more, 16 for `YAU_S16`, the desc's rate | the hw: PCM's status (`alsa:status`) | 40 ms, at least 3 and at most 32 periods (less where 32 periods are: period x 32 / rate) |
| ALSA, `exclusive` | the card's device that `desc.device` names (an id like `hw:0,0`); refused without one | the same | the same |
| ALSA, shared | the device `desc.device` names, else `"default"` | callback times | miniaudio's |
| PULSE | the source `desc.device` names, else the server's default; a monitor is refused as the default | the record stream's timing info (`pulse:timing-info`) | miniaudio's |
| DUPLEX | AUTO or ALSA exclusive only: the output's card, its first input unless the capture desc names one on that card | both from the status | 6 periods, 4 of them silence before the start |

Every Linux input is tier 3: no line-in or photodiode run (TIERS).

The device choice and the list. A capture `desc.device` follows the
playback rule ("Choosing a device"): an exact id, else a name part that
only one input has. `yau_list_inputs()` lists the inputs. On this
machine ALSA lists 13: two of the card (`:0,0` "HDA Intel PCH, ALC3246
Analog" and `:0,2` "... Alt Analog") and alsa-lib's plugins; "HDA Inte"
names both and is refused with their ids.

### The ALSA position

`tests/probe/audio_alsa/alsa_capture_probe.c` opened `hw:0,0` for capture
through miniaudio (32 bits, 48 kHz, 2 channels; 30, 15 and 4 periods at
64, 128 and 480 frames) and read `snd_pcm_status()` in every callback,
30 s a run. `fit_capture.py` fitted one line to each candidate (the
first 0.5 s left out). "read" is the frames handed to the callbacks
before this one, n this block.

| Period, load | read + n + delay, at the status stamp (sd / p99 / max, us) | read + n + avail, at the status stamp | read + n, at the callback's entry |
|---|---|---|---|
| 64, idle | 5.8 / 21.8 / 42.9 | 3.9 / 8.1 / 94.7 | 559 / 800 / 1975 |
| 64, load | 8.4 / 15.0 / 53.1 | 18.6 / 37.5 / 729 | 615 / 1282 / 3430 |
| 128, idle | 8.2 / 17.0 / 35.7 | 22.5 / 49.3 / 273 | 169 / 447 / 525 |
| 128, load | 9.4 / 18.1 / 49.5 | 16.8 / 23.6 / 676 | 256 / 339 / 1532 |
| 480, idle | 8.7 / 19.8 / 28.0 | 3.3 / 10.3 / 54.1 | 226 / 507 / 601 |
| 480, load | 3.2 / 20.0 / 24.0 | 3.8 / 14.7 / 50.4 | 77 / 145 / 1318 |

- The delay, not avail: avail leaves out the controller's FIFO, and its
  largest residual under load was 0.7 ms. `delay - avail` was 0 to 36
  frames (median 1 to 5).
- The status stamp lay 2 to 14 us before the callback's entry (median):
  it is the time of the PCM's last pointer update. The same delay at the
  callback's entry fitted as well (3.0 to 6.3 us sd); the header uses the
  status stamp, the pair the kernel gives, as the output does.
- The rate: the status line put the input at -3.5 to -3.9 ppm in each
  run (the probe's sign: frames per ns against nominal), and the header's
  fits of the output on `hw:0,0` the same: one converter clock.
- Dropped: an HDA link-synchronized audio stamp
  (`SND_PCM_AUDIO_TSTAMP_TYPE_LINK_SYNCHRONIZED`, offered here with
  `CLOCK_MONOTONIC_RAW` stamps). Idle at 64 frames it lay 0.04 us sd from
  its line, but the loaded run gave rows with stamps 10^15 ns off, and it
  needs a `CLOCK_MONOTONIC_RAW` mapping on every read. The fit keeps one
  point per 200 ms; 25 points of 5 to 9 us sd average to 1 to 2 us
  (computed, not measured), a tenth of a frame.

### Restarts

miniaudio recovers a capture overrun inside its read: `snd_pcm_recover()`
(which prepares the PCM and drops what the buffer held) and
`snd_pcm_start()`, with nothing to the callback. The frames handed over
then run behind the device by the loss, and the reports read late: the
halt rule ("Design: halts and losses") counts it three reports later,
and only past its 5 ms gate. The status gives the restart: its trigger
stamp moves. The header counts the frames lost as the frame the last
report puts at the new status stamp (at the nominal rate) less the frame
the new report gives, and passes the count with that block (an internal
field of the handle, so the device interface is unchanged): the block's
first frame is numbered after the loss.

`audio_capstats --backend alsa --exclusive --device hw:0,0 --period 64
--stall-at 2 --stall MS --stall-every 2 --seconds 12`, stalls injected in
the capture block (`YAU__ON_CAPTURE`), 6 a run:

| Buffer | Stall | Losses | Lost per stall | Found after the last block before it |
|---|---|---|---|---|
| 40 ms (30 periods) | 20, 30, 36 ms | 0, 0, 0 | | |
| 40 ms | 45 ms | 6 | 46.4 to 47.3 ms | 47.2 to 47.8 ms |
| 40 ms | 60 ms | 6 | 61.0 to 62.2 ms | 62.3 to 62.9 ms |
| 3 periods (4 ms) | 2 ms | 1 | 4.1 ms | 5.3 ms |
| 3 periods | 3 ms | 0 | | |
| 3 periods | 6 ms | 21 | 4.1 to 8.4 ms | 5.0 to 8.9 ms |

Every record had 0 frames numbered from before the loss. At 3 periods a
stall of 6 ms set off further restarts (21 for 6 stalls). So the buffer
is 40 ms, within 3 to 32 periods: under 40 ms wherever 32 periods are
less (period x 32 / rate < 40 ms: below 60 frames at 48 kHz, so 32 ms at
48 frames and 21 ms at 32; 21 ms at 64 frames at 96 kHz). For an input it
adds no latency (the blocks still
come each period, the times come from the fit), only room to ride out a
stall of the device thread. `test_audio_alsa_capture` checks a 25 ms
stall (nothing lost) and a 70 ms one: one loss (71.6 to 72.4 ms in three
runs), found 72.3 to 72.8 ms after the stall began, and the frames after
it within 1.0 to 29.8 us of the fit from before.

The watchdog. A device that stops calling back gave no error: `gone` is
set only by miniaudio's stopped notification. A 300 ms stall in the same
test: `yau_capture_update()` returned `YAU_ERR_LOST` from 200.0 ms after
the stall began and again from 304 ms not; the loss was counted.

### The PulseAudio position

`tests/probe/audio_pulse/pulse_record_probe.c` recorded through
miniaudio's PulseAudio backend (16 bits, the source's rate, 480-frame
periods), asked for the record stream's timing info in every callback
and logged each new reply, 30 s a run. `fit_record.py` fitted each
candidate against the reply's timestamp.

| Source, load | write index (sd / p99 / max, us) | write index + source latency | the same + transport | callback times |
|---|---|---|---|---|
| the sink's monitor, idle | 149 / 691 / 2139 | the same (latency 0) | 149 / 688 / 2139 | 2355 sd |
| the monitor, load | 122 / 630 / 2370 | the same | 138 / 659 / 2376 | 2325 sd |
| analog input, 44.1 kHz, idle (duplex profile) | 114 / 303 / 503 | 3.6 / 7.4 / 8.2 | 3.7 / 10.2 / 30.6 | 179 sd |
| analog input, load (duplex profile) | 121 / 325 / 3244 | 0.8 / 2.0 / 2.4 | 56.6 / 5.1 / 1973 | 198 sd |

So a PulseAudio report is the write index in frames plus the source's
latency in frames, at the reply's timestamp mapped from CLOCK_REALTIME,
asked for at most every 50 ms, as for the output. The source's latency
was 555 to 608 us (median); the transport delay adds noise. The analog
source's rate came out -3.9 and -4.2 ppm, the hw: device's.

A monitor has no latency of its own: the server writes the sink's frames
into it as it mixes them. With the sink idle (the probe's runs above:
nothing played) its line was 120 to 150 us sd, and the header's fit of
it 289 us (`audio_capstats`, 20 s). With a stream playing on the sink
the fit's spread was 6 to 19 us (`audio_loopback_latency`, three runs),
and a monitor opened before the sink started had its reports jump when
it did (the fit came out -161 ppm): open the output first.

The monitor. With the card in its output profile, PulseAudio's only
source and its default is the sink's monitor. Through `"default"` (v0.5.0's
AUTO) or PULSE with no device, a voice key would hear the stimulus. The
header asks the server, through a connection of its own at open, whether
the source it got is a monitor (`monitor_of_sink`, not the name, which
depends on the locale); with no `desc.device` it refuses one, naming
`desc.device`. By name it opens.

### Clamped latencies

On 2026-11-04, `test_audio_pulse_capture` failed on the analog source in the
duplex profile: 39 to 104 us sd from a line, against a limit of 30 us and the
3.6 us of the table above. The merge with v0.7.3 did not cause it: 8
alternating runs each of the code before and after it, built the same way, gave
a median of 74 and 63 us. `pulse_record_probe.c`, with no header code, gave 69
to 104 us.

PulseAudio gives a source latency of 0 when its estimate is below 0. In the
runs below the probe asked in each callback, 30 s a run (25 s with a delay),
on the same desktop:

| Replies | Source latency, median | Replies at 0 | sd from a line |
|---|---|---|---|
| All, no delay | 0 to 76 us | 45 to 52% | 69 to 104 us |
| Those above 0, no delay, source settled | | | 2.6 to 5.2 us |
| Those at 0, off that line | | | -108 to -179 us mean, -392 us at most |
| All, the request 500 us later | 603 and 634 us | 0% | 5.6 and 9.1 us |
| All, the request 1 ms later | 1090 us | 0% | 6.0 and 13.8 us |
| All, the request 3 ms later | 3105 and 3161 us | 0% | 82 and 83 us |

So a reply soon after the source's read has an estimate near 0. With the request
500 us later the median is that of 2026-10-13, 555 to 608 us. What moved the
request by 500 us between those dates is not known. Load and a suspended sink
did not change the result. A sleep in the device's callback is not a solution,
so the header drops the replies at 0. It does this only on a source on an ALSA
card that is not a monitor: a monitor's latency is 0 in every reply, and no other
source was measured. About half of the replies remain.

A source woken from suspend has a second error. Its reports were up to 218 us
before their later line in the first second, then up to 101 us after it, and
they settled over about 15 s. A capture opened on a source that was running
moved at most 18 us. The header does not correct it. To record
in the first 15 s through PulseAudio, open the capture 15 s before you need it.
ALSA exclusive on the card's `hw:` device has its own position.

`test_audio_pulse_capture` part 2b wakes the source with one capture for 20 s
and measures a second. 6 of 6 runs in the duplex profile passed: 7.1 to 9.3 us
sd, the fit's spread 5.2 to 8.7 us. The check does not see the settling. `pulse-14`
keeps the replies at 0, and `pulse-15` drops a monitor's.

### Duplex

miniaudio's ALSA duplex loop reads one capture period, calls back, and
writes one output period; it starts the playback PCM with nothing in it.
`audio_capstats --duplex --period P --seconds 30` (AUTO), with a build
for each count of periods of silence written before the start:

| Buffer | Silence | 64 frames: output xruns, input losses | 128 frames |
|---|---|---|---|
| 3 periods | 0 | 236, 0 | 201, 0 |
| 3 periods | 1 | 325, 2 | 201, 0 |
| 3 periods | 2 | the fit did not warm up in 3 s | 2, 0 |
| 3 periods | 3 | 26, 1 | 0, 0 |
| 6 periods | 3 | 95, 0 | 0, 0 |
| 6 periods | 4 | 0, 0 | 0, 0 |
| 6 periods | 5 | 0, 0 | 0, 0 |

Six periods with four of silence ran again 2 runs idle and 2 loaded at
each period: 0 output xruns and 0 input losses in all 8; both fits
-3.4 to -4.1 ppm; the output's shortest safe lead 3.9 to 4.8 ms at 64
frames and 9.2 to 10.8 ms at 128. So DUPLEX on ALSA stays, with those
numbers (`YAU__DUPLEX_PERIODS`, `YAU__DUPLEX_PREFILL`). The silence goes
in before the start with the start threshold moved to the boundary, so
the writes do not start the PCM and miniaudio's own `snd_pcm_start()`
still succeeds. The output's position, frames handed over less the
delay, leaves the silence out already.

- Split reads. miniaudio's duplex loop reads up to 4096 bytes of capture
  frames at a time and calls back in chunks that fit 4096 bytes of the
  playback format too. Where the playback frame is the larger (a 16-bit
  input beside a 32-bit output, or more output than input channels) a
  read longer than a chunk comes in several callbacks, and the status,
  read in each, is the whole read's: every callback but the last
  reported short by the rest of the read. A callback shorter than the
  chunk ends its read; a full one is held, and the next callback's
  status says whether the PCM was read again in between (the frames
  recorded over the two status stamps less the change of the delay: 0
  within a read, the next read's size after). `test_audio_alsa_capture`
  part 5b, a 16-bit input beside the 32-bit output: at 960-frame periods
  (512 + 448 a read), 10 s, every report within 10.5 to 16.0 us sd of a
  line through them (4 runs), the fit's spread 4.3 and 6.7 us (2 of
  them), nothing lost; at 1024 frames (512 + 512, each held one callback), 6 s, 11.9
  to 31.2 us sd (3 runs). `audio_capstats --duplex --s16 --period 1024`,
  10 s: residuals -17 to +68 us against the final fit, spread 7.2 us,
  nothing lost. A callback reported short is 9 to 11 ms off, so the test
  bounds the sd at 100 us.
- An overrun in a split read. The restart shows as a moved trigger
  stamp; while the first callback after it was held, the count reached
  the core a read later, and the frames between got numbers from before
  the loss: 512 frames at 960, 1024 at 1024 (a simulation through the
  real `yau__alc_pos` with a fake PCM, 50 ms lost). Now the first
  callback after a restart reports at once: a read is all after the
  restart, so the frames handed over before it are all from before, and
  the frame at the converter is those plus the frames recorded since the
  trigger stamp. That count leaves out the controller's FIFO (0 to 36
  frames measured, "The ALSA position"). `test_audio_alsa_capture` part 7,
  a stall of the duplex thread 30 ms past the buffer: at 960 frames 151.2
  ms lost, at 1024 158.9 ms, each counted on the first block after the
  restart, the frames after it within 13.6 and 79.6 us of the fit from
  before.
- That run also showed a fault in the core's loss rules: a device with
  reports ran the late-blocks rule (LOSS, for callback times) on its
  blocks without a report, whose entry is a pipeline late (10 ms here);
  after 200 ms it counted that lateness as a loss, 485 to 505 frames, in
  each of 4 runs, with the frames of those 200 ms numbered from before.
  Now only a device with no reports runs that rule. PulseAudio's capture
  (a report each 50 ms) had the same exposure; its blocks were late by
  less than the 5 ms gate here.
- REPORTS ONLY for the input, as v0.5.1 made it for the output
  ("Exclusive start"): the capture fit took the entry time of a block
  without a report even on a device with reports. Each bucket's least
  late point won, so a report in the same 200 ms bucket hid it; a gap in
  the reports of a bucket or more (PulseAudio's 50 ms timing replies
  delayed, held split chunks, a WASAPI GetPosition that failed) put a
  callback time, a pipeline late, into the fit. Now a device with reports
  feeds the fit with reports only. On WASAPI every block carries a report
  unless GetPosition fails, so the WASAPI fit is unchanged; the web input
  and CoreAudio have no reports (callback times, unchanged); a CUSTOM
  device that declares `YAU_POS_DEVICE` gets the output's rule. The core
  test with a report each 300 ms: the worst time error 26.4 us
  (`cap-28`, the old rule, fails it).
- One card only: two cards are two clocks, and the queue would run out
  or grow. A capture desc that names an input on another card is
  refused.
- PulseAudio duplex is refused: miniaudio's duplex ring buffer hands
  silence to the callback when it runs empty and drops frames when it is
  full, so capture frames would not be the device's.
- A fault the first duplex open showed: when the playback PCM was busy,
  miniaudio's ALSA init returned without closing the capture PCM it had
  opened first, so the open after the suspension failed on the input
  ("Device or resource busy"). The header closes what the failed init
  left.

### The sound server

Until this version an ALSA exclusive open suspended every PulseAudio
sink and source after any failed open. Now it suspends the sinks and
sources of the card it opens (their `alsa.card` property), and only when
the open says busy; a monitor follows its sink. So a USB microphone or a
second card keeps working through PulseAudio. `test_audio_alsa` loads a
null sink (no card) and plays silence into it: it stayed RUNNING while
AUTO held card 0, whose sink was SUSPENDED. With the card in its output
profile, the capture PCM is free and the AUTO input opens without a
suspension; in the duplex profile it suspends card 0, and
`keep_sound_server` fails naming `YAU_BACKEND_PULSE`.

Two refusals keep the paths apart: a PULSE capture on a card this
program holds suspended (its source would record nothing), and an ALSA
exclusive open that would suspend a card a PULSE capture of the program
records from.

Who resumes the card. The first version counted only the opens that
suspended (a busy error, then the suspension). An AUTO input opened after
an AUTO output on the same card opens without a busy error, because the
output's suspension freed the card, and took no count: the output's
close resumed the card under the input, whose PCM made the source's
resume fail, and nothing resumed it after. Now every hw: device open on
a suspended card holds it, and the last close resumes it. exit() with
devices open: the handler resumes their cards while their PCMs are still
open. A build that closed the devices first in the handler measured the
same as one that did not: in both, a child that opened an AUTO output
and an AUTO input and called exit() left the sink and the source IDLE,
in the output and in the duplex profile (PulseAudio 17). So the handler
does not close them. `test_audio_alsa_capture` part 6: output, then
input, close the output: the card stays suspended; close the input:
resumed; the child's exit(): resumed. A suspension that the
server half refused (one sink of two, say) is taken back for the ones it
did, so no card is left half suspended with no count to resume it (all
the card's devices the request went to: a reply that missed the deadline
may still come). In duplex, either desc's `keep_sound_server` keeps the
card's sound server, and the message names the one that was set. A
duplex init that failed on the playback after a suspension left the
capture PCM open while the card was resumed; it is closed first now.

The other order works the same way: an AUTO input that suspended the
card (where the profile holds the input), then an AUTO output on the
freed card; part 6b checks that the input's close leaves the card
suspended and the output's resumes it. In the output profile the input
needs no suspension and the output suspends the card itself.

### The digital loopback

`audio_loopback_latency --backend pulse --s16 --rate 48000 --in
<sink>.monitor --clicks 30 --db -40 --edge-db -60` plays clicks (12
frames) on a PULSE output and finds them in a PULSE capture of the
sink's monitor. Three runs: the input's edge time less the output's
onset -1.843, -1.842 and -1.839 ms (median), sd 2 to 5 us; the two fits'
rates within 0.17, 0.18 and 1.04 ppm. `test_audio_pulse_capture` does
the same with a 2 ms tone burst: -1.89 to -1.94 ms, each run's 20
within 0.085 ms of its median (the burst's edge depends on its phase).
The monitor has the frames when the sink mixes them, a sink latency
before they play (2.7 to 3.5 ms measured for the output), so the
difference is early. It checks the two fits against each other through
one digital path, and they agree to microseconds. It is no reference
for either time: no sound left the machine. It gives no tier.

### Tests and mutations

- `test_audio_alsa_capture` (not in ctest; about 60 s; `hw:0,0`): AUTO
  (exclusive, 32 bits, the status position, the suspension where the
  profile holds the input), the list, the refusals, a unique name, both
  spellings of the id, 10 s at 64 and 480 frames (spread 5.9 to 9.4 us,
  backlog 2 to 131 frames against a 1920-frame buffer, no loss), the
  stalls and the watchdog above, and duplex at 64 frames (the silence
  written, no xrun on either side). Passed in both profiles.
- `test_audio_pulse_capture` (not in ctest; a running server): the
  monitor refused as the default, the loopback above, the analog source
  in the duplex profile (the fit's spread 5.6 us; every new report 6.7
  and 7.8 us sd from a least-squares line, 201 reports in 10 s), PULSE
  duplex refused, and both refusals beside an AUTO output. The header's
  fit keeps the least late report of each 200 ms, which hid the write
  index's steps: with the source's latency left out (`pulse-06`) the
  fit's spread stayed under 50 us, so the test fits a line of its own
  through every report.
- `test_audio_alsa` adds the null-sink check; `test_audio_pulse` now opens
  at the default sink's rate (PulseAudio moves an idle sink between
  44100 and 48000 Hz: after AUTO's suspension it came back at 44100, and
  the fixed 48000 Hz open failed).
- The core test (`[test.audio]`): a device's own loss count of 1234
  frames applied with its block (no frame numbered from before it, no
  second count), and the watchdog (not LOST at 150 ms, LOST at 250 ms,
  not LOST once blocks come again).
- Mutants, all killed (`tests/mutate/audio.toml`): `alsa-11` to
  `alsa-16`, `alsa-19`, `alsa-21`, `alsa-23` (test_audio_alsa_capture),
  `alsa-22` (test_audio_alsa), `pulse-05` to `pulse-12`
  (test_audio_pulse_capture; `pulse-06` only in the duplex profile, where
  a source has a latency), `cap-24` and `cap-25` (the core test). With
  them the core test's 51, test_audio_alsa's 12 and test_audio_pulse's 4
  were killed again after the merge. `alsa-19` survived the first run:
  the test then took a refused duplex open as a pass. Not added: the
  plan's capture copies of `alsa-04` and `alsa-10` (the input shares
  their lines), a duplex input on another card (no second card with an
  input here).
- After the review fixes: `alsa-24` to `alsa-26`, `alsa-28` to `alsa-31`,
  `pulse-13`, `cap-26`, `cap-27`. First runs: `alsa-21` survived (the
  stall test took the buffer's own length, so a 4 ms buffer made a
  negative stall; it now checks the buffer is 40 ms), `pulse-13` survived
  (the kept count refused the next AUTO output, and the test took that
  as "no AUTO output" and skipped its part 4; it now fails on that
  message and reads the count), and
  `pulse-04` survived once because its baseline failed: right after an
  AUTO run had suspended and resumed the sink, PulseAudio's position
  spread 11.5 to 101 us for several seconds (settled: 4.2 to 5.1 us).
  `test_audio_pulse` now runs 3 s and reopens first, and the list runs
  the PulseAudio tests before the ALSA ones. A mutant that skipped
  closing the open devices at exit() survived: closing them changed
  nothing measurable, so the code was taken out.
- `tests/compile/audio.c` builds also with `MA_NO_ALSA`, with
  `MA_NO_PULSEAUDIO` and with `YAU__LINUX=0` (a unix with PulseAudio and
  no Linux); the first did not compile before (miniaudio declares its
  ALSA function types only with that backend built).
- The capture device thread ran SCHED_FIFO 1 (`ps -L` during
  `audio_capstats`), as the output's: it takes ysp/rt.h's ladder at its
  first block. It starts no thread.

## AUTO's card, and the device opened (v0.10.0)

AUTO on Linux opens a card's device for the program alone (ALSA
exclusive). Until v0.10.0 the card was `ALSA_CARD`, else card 0, and the
device was the lowest that miniaudio lists on it. That has three faults:

- On a desktop whose default output is another card (a USB interface,
  or an HDMI codec that the kernel probed first), AUTO played to card 0
  and suspended the sound server's sinks on it, while the operator
  listened to the other card.
- miniaudio's ALSA list holds ids that do not open. It turns an
  `hdmi:` or `iec958:` hint's index into a device number: on card 1
  here (HDA ATI HDMI, PCMs 3, 7, 8, 9 and 10) it lists `:1,0`, and
  `hw:1,0` does not exist. With `ALSA_CARD=1`, AUTO took `:1,0`.
- The describe line said `device='Playback Device'`, miniaudio's name
  for any card's device, and the data had no id. Names repeat (two
  "HDA Intel PCH, HDMI 1" here), so the data could not say which device
  played.

Refusing AUTO on a machine with more than one card was not taken: most
desktops have an HDMI codec beside the analog one, so AUTO would fail
on nearly every machine. Instead, AUTO takes the device a user of the
desktop would expect, and says which and why.

### The rule

The first of these that answers:

1. `ALSA_PCM_CARD`, else `ALSA_CARD` (a card's number or id), as
   alsa-lib's default PCM reads them. A variable that names no card is
   refused: the user asked for a card, and a typo must not play to
   another one. With `ALSA_PCM_DEVICE` set too, that device, refused
   when the card does not have it. An `ALSA_PCM_DEVICE` that is no
   number is refused where AUTO uses it (here, and for a hw name with no
   device in rule 3), and passed over where it does not (rule 2,
   `defaults.pcm.card`), as alsa-lib reads it. AUTO reads only decimal
   digits, at most 4. alsa-lib's `igetenv` reads the value as C's
   `strtol()` with base 0 (measured with alsa-lib 1.2.8 on the Linux
   desktop, by the `hw:1` definition's `device`): `010` is 8 there and
   10 in AUTO, `0x3` and ` 3` are 3 there and refused by AUTO, and `08`
   is refused there and 8 in AUTO.
2. The sound server's default sink (an input: its default source), when
   it is a card's (its `alsa.card` and `alsa.device` properties). With
   a server running, alsa-lib's "default" is the server, and the server
   plays to its default sink, whatever the configuration's card is. So
   this is the device the desktop plays to. A default source that is a
   sink's monitor is no capture device, and is passed over.
3. The card of alsa-lib's default PCM (`asound.conf`, `.asoundrc`,
   `ALSA_CONFIG_PATH`), alsa-lib's default when no server runs, and its
   device when the configuration gives one. A user's `pcm.!default`
   comes first: a string (`pcm.!default "plughw:1"`, `"hw:1,3"`), type
   `hw` (its `card` and `device`), or any type whose `slave.pcm` is
   `"hw:..."` or `"plughw:..."` (a `plug` or a `dmix`, for example).
   The hw PCM's arguments `CARD`, `DEV` and `SUBDEV` are read by place
   (`hw:1,3`) or by key in any order (`hw:DEV=3,CARD=1`). The card's
   text is a number or an id, only `A-Z`, `a-z`, `0-9`, `_` and `-`.
   A hw or plughw name with no device takes `ALSA_PCM_DEVICE`, else
   `defaults.pcm.device`: the stock `pcm.hw` and `pcm.plughw` take `DEV`
   in that order. Else `defaults.pcm.card` with `defaults.pcm.device`,
   which the stock default PCM uses. That PCM does not read
   `ALSA_PCM_DEVICE` (on HDA-Intel it goes through `dmix` and `dsnoop`),
   so AUTO does not read it there either. A form that this does not read (a `slave.pcm` that
   names another PCM, another key, a key with no card, card text such as
   `hw:{CARD 1}` or with a space) goes on to
   `defaults.pcm.card` and is never refused: it is no proof that a card
   is missing. A card that is not there is refused, naming it, as a
   variable that names no card is: alsa-lib's own default PCM fails on
   it. A device that the configuration names and the card does not have
   is refused too, naming the device and the card.
   `defaults.pcm.device 0` is `alsa.conf`'s own value on every machine,
   so it names no device: on a card with no device 0 (an HDMI card)
   AUTO takes the card's lowest, where the stock default PCM fails.
4. Card 0.

The device is `ALSA_PCM_DEVICE` (rule 1), the sink's `alsa.device`
(rule 2) when the card has it, or the configuration's device (rule 3),
else the card's lowest PCM that
`/proc/asound/cardN/pcmD{p,c}` lists.
The describe line's backend field says where the card came from
(`ALSA,auto-card=env`, `pulse-default`, `alsa-conf` or `card0`), and
`yau_list_devices(YAU_BACKEND_AUTO)` and `yau_list_inputs()` mark the
device AUTO opens as the default, without opening it.

Measured on the Linux desktop, 2026-12-18 (cards 0 HDA Intel PCH:
analog 0, HDMI 3, 7, 8, 9; 1 HDA ATI HDMI: 3, 7, 8, 9, 10; PulseAudio's
default sink on card 0 device 0; its default source that sink's
monitor; no `asound.conf` or `.asoundrc`):

| Case | AUTO's device |
|---|---|
| The desktop as it is, output | `:0,0` (`pulse-default`) |
| The desktop as it is, input | `:0,0` (`alsa-conf`: the default source is a monitor) |
| `ALSA_CARD=1` | `:1,3` (`env`; before: `:1,0`, which does not open) |
| `ALSA_PCM_CARD=1 ALSA_CARD=0` | `:1,3` (`env`) |
| `ALSA_PCM_CARD=1 ALSA_PCM_DEVICE=7` | `:1,7` (`env`; 4b63834f: `:1,3`) |
| `ALSA_CARD=1 ALSA_PCM_DEVICE=1` (card 1 has no device 1) | refused, naming the variable, the device and the card |
| `ALSA_CARD=0 ALSA_PCM_DEVICE=x` | refused, naming the variable |
| `ALSA_PCM_DEVICE=x`, the desktop as it is | `:0,0` (`pulse-default`; 378f12de: refused) |
| `ALSA_CARD=no_such_card` | refused, naming the variable |
| `defaults.pcm.card 1`, no server | `:1,3` (`alsa-conf`) |
| `pcm.!default { type hw card 1 }`, no server | `:1,3` (`alsa-conf`) |
| `pcm.!default { type plug slave.pcm "hw:1" }` and `defaults.pcm.card 0`, no server | `:1,3` (`alsa-conf`) |
| `pcm.!default { type hw card 1 device 7 }`, no server | `:1,7` (`alsa-conf`; 6810b59e: `:1,3`) |
| `pcm.!default { type plug slave.pcm "hw:1,7" }`, no server | `:1,7` (`alsa-conf`; 6810b59e: `:1,3`) |
| `pcm.!default "plughw:1"`, no server | `:1,3` (`alsa-conf`; 7ff77160: `:0,0`) |
| `pcm.!default "hw:1,7"`, no server | `:1,7` (`alsa-conf`; 7ff77160: `:0,0`) |
| `pcm.!default "plughw:1"` and `ALSA_PCM_DEVICE=7`, no server | `:1,7` (`alsa-conf`; 4b63834f: `:1,3`) |
| `pcm.!default "plughw:1"` and `ALSA_PCM_DEVICE=x`, no server | refused, naming the variable |
| `pcm.!default "plughw:1"` and `ALSA_PCM_DEVICE=1` (card 1 has no device 1), no server | refused, naming device 1 of card '1' and `ALSA_PCM_DEVICE` as its source |
| `pcm.!default "hw:1,1"` and `ALSA_PCM_DEVICE=1`, no server | refused, naming device 1 of card '1' and the configuration as its source (378f12de: `ALSA_PCM_DEVICE`) |
| `defaults.pcm.card 1` and `ALSA_PCM_DEVICE=0` (card 1 has no device 0), no server | `:1,3` (`alsa-conf`; 378f12de: refused) |
| `defaults.pcm.card 1` and `ALSA_PCM_DEVICE=x`, no server | `:1,3` (`alsa-conf`; 378f12de: refused) |
| `pcm.!default { type plug slave.pcm "hw:DEV=7,CARD=1" }`, no server | `:1,7` (`alsa-conf`; 7ff77160: refused, "names card 'DEV=7'") |
| `defaults.pcm.card 1` and `defaults.pcm.device 7`, no server | `:1,7` (`alsa-conf`; 7ff77160: `:1,3`) |
| `pcm.!default { type plug slave.pcm "hw:CARD=1,FOO=7" }` (a key not read) and `defaults.pcm.card 0`, no server | `:0,0` (`alsa-conf`: `defaults.pcm.card`) |
| `pcm.!default "hw:1,1"`, and `defaults.pcm.card 1` with `defaults.pcm.device 1` (card 1 has no device 1), no server | refused, naming device 1 of card '1' (7ff77160: `:1,3`) |
| `pcm.!default { type hw card 31 }` (no card 31), no server | refused, naming card '31' (6810b59e: `defaults.pcm.card`'s card, with no word) |
| A default sink with `alsa.card=1 alsa.device=7` | `:1,7` (`pulse-default`) |
| The default sink card 1's HDMI output (its monitor on, card profile `output:hdmi-stereo-extra3`; by hand, not in the test) | `:1,9` (`pulse-default`; before: `:0,0`, another card than the desktop's) |
| A default sink on no card (a null sink) | `:0,0` (`alsa-conf`) |

The sound server's question costs time at open:
`yau_list_devices(YAU_BACKEND_AUTO)`, which lists and picks as open()
does, took 38.8 to 39.8 ms with PulseAudio running and 13.4 to 13.6 ms
with no server (`PULSE_SERVER` set to a socket that does not exist), 5
runs each. It runs once an open, not in a frame.

The device's name at open is looked up in the device list by the id.
At first the open listed the devices a second time for it, after the
pick had listed them; now it reads the list the pick made, in the same
miniaudio context. Measured on the Linux desktop, 2026-12-18, the
lookup alone (a copy of the header timing it), 5 opens after one to
warm up:

| Open | Listing again | The pick's list |
|---|---|---|
| AUTO | 6.95 to 7.41 ms | 0.00 ms |
| AUTO, `desc.device` `:0,0` | 12.18 to 12.32 ms | 0.00 ms |
| PULSE, the default sink | 0.14 to 0.18 ms | 0.13 to 0.15 ms |
| PULSE, a sink by its id | 0.14 ms | 0.00 ms |

When the pick made no list, the lookup lists the devices as before.

Where AUTO's open spends its time. Measured on the Linux desktop (Intel
Core i5-14500, PulseAudio 17 running, its sink IDLE, load average 0.9,
nothing else measuring), 2026-12-18: a copy of each header with time
marks, AUTO output opened 6 times, 1 s apart, the first a warm-up;
two runs of 5 opens each for main (d03ab4b2, audio.h 0.9.1) and for
this branch. Milliseconds from the call:

| Mark | main | this branch |
|---|---|---|
| miniaudio's context up | 0.18 to 0.27 | 0.18 to 0.28 |
| the device picked (main: the device list; here: the list, the sound server's default sink, alsa-lib's configuration) | 7.8 to 8.5 | 33.1 to 33.5 |
| the first ALSA open fails, busy | +0.03 | +0.03 |
| the card's sinks and sources suspended (libpulse) | +27.2 to 27.3 | +27.2 to 27.3 |
| the second ALSA open | +20.5 to 22.7 | +20.4 to 22.3 |
| the device started | 55.8 to 58.6 | 81.0 to 83.1 |
| `yau_open()` returns | 658 to 1066 | 881 to 912 |

The rest, 600 to 1010 ms after the start on main and 800 to 830 ms here,
is the wait for the fit
(`YAU__WARM_NS`: 500 ms of fit points, one per 50 ms of callbacks, from
the first callback). It predates this branch; the branch adds the sound
server's question, 25 ms an open.

### The device opened

| Change | Why |
|---|---|
| `yau_caps.id`, `yau_capture_info.id` and `yau_device_caps.id` (256 bytes, appended): the id as `desc.device` takes it | The id names the device on the next run; the name does not. A PulseAudio stream opened on the default says which sink or source it went to (`pa_stream_get_device_name()`); ALSA's `"default"` does not, and gives `''` |
| The name is the device list's for that id | miniaudio's own name for an ALSA card's device is "Playback Device" |
| The describe lines: `device='...' id='...'` | A log or a data file says which device ran |
| Ring records `YAU_EV_NAME` (13) and `YAU_EV_CAP_NAME` (14) after the open records: 35 bytes of text and a 0 a record, `u16[18]` 0 for the name and 1 for the id, `u16[19]` the part | A data file that keeps the ring keeps the device. An id of 256 bytes takes 8 records. The text is read to the field's size at most: a CUSTOM device may fill `name` or `id` with no 0 at the end |

The sizes grow (x86-64, GCC 12.2): `yau_caps` 256 to 512 bytes,
`yau_capture_info` and `yau_device_caps` 216 to 472, `yau_audio` 155,688
to 155,944, `yau_capture` 40,400 to 40,656. A struct's layout changes,
so the version is 0.10.0.

### Tests and mutations

- `test_audio_alsa` part 5 (`hw:0,0`, a running PulseAudio for its
  second half): the rule on its facts (`yau__alsa_rule()`); then, in
  child processes, each row of the table above, and for each card with
  `ALSA_CARD` set, that AUTO's device is one the kernel lists. The test
  makes null sinks, sets the default sink and puts it back, also on a
  failed check, and its guard does when the test dies (below). With one
  card, the `ALSA_PCM_CARD` case and the `pcm.!default` cases are
  skipped with a message (they could not tell their source from card 0).
  The `pcm.!default` forms `type hw`, a `plug` of `hw:N` and the string
  `"plughw:N"`, each with and without a device, a `plug` of
  `"hw:DEV=D,CARD=N"`, and `defaults.pcm.device` give the other card and
  the device; a key not read goes on to `defaults.pcm.card`; a card that
  is not there, and a device the card does not have, are refused,
  naming them. `ALSA_PCM_DEVICE` with `ALSA_PCM_CARD`, with a string
  `pcm.!default` that gives no device, a device the card does not have
  and one that is no number, each row of the table; the source that the
  refusal names. Each child runs with `ALSA_CARD`,
  `ALSA_PCM_CARD` and `ALSA_PCM_DEVICE` unset unless the case sets them.
  `yau__alsa_hw_name()` reads 22 PCM names, the 11 it does not read
  among them. Part 0: the describe line's `auto-card=` and
  `id=':0,0'`, a name other than "Playback Device", and one device the
  AUTO list marks as default, AUTO's.
- `test_audio_alsa_capture` part 0: the id and `auto-card=` in the
  input's describe line, and `yau_capture_info.id`. Part 2: an input
  opened by a name part has the list's name, also an input whose id no
  output has (`:0,2` here, whose name is only in the inputs' half of the
  list).
- `test_audio_pulse`: `caps.id` is the server's default sink
  (`pactl get-default-sink`).
- The core test: the records' text, field and parts (a 35-byte and a
  36-byte text), the scripted device's id in the caps, the describe
  line and the ring; the input's the same.
- Mutants `alsa-35` to `alsa-46`, `pulse-16` and `name-01` to `name-06`:
  19 of 19 killed. `alsa-10` (the card's last device) has a new anchor,
  and is killed by part 5's `defaults.pcm.card 1` case. With them:
  `alsa-06`, `alsa-07` and the core list (94 mutants) were run again:
  killed, but for `pa-01` and `pa-03`, which change Windows code only and
  survive on Linux, as before.
- After the review of the change (2026-12-18): `alsa-47` (a `pcm.!default`
  of type `hw` not read), `alsa-48` (its `slave.pcm` not read), `alsa-49`
  (an input's name from the outputs' half of the list) and `name-07` (a
  name read past its field): 4 of 4 killed. `alsa-49` needs part 2's
  input with no output (it survived the test before that case); its
  test takes 102 s, so it was run by hand, the baseline and the mutant
  one at a time, as `mutate.py` would. `name-01` has a new anchor.
  `alsa-10`, `alsa-35` to `alsa-46`, `pulse-16` and `name-01` to
  `name-06` were run again: killed.

- After the second review (2026-12-18): `alsa-50` (the configuration's
  device dropped), `alsa-51` (a default PCM on a card that is not there
  not refused) and `alsa-52` (the device of `"hw:N,D"` not read): 3 of 3
  killed.
- After the third review (2026-12-18): `alsa-53` (keys read by place),
  `alsa-54` (a key not read gives a card), `alsa-55` (a `pcm.!default`
  string not read), `alsa-56` (`defaults.pcm.device` not read), `alsa-57`
  (a configured device that is not there not refused) and `alsa-58`
  (`defaults.pcm.device 0` taken as a device): 6 of 6 killed.
  `alsa-48` and `alsa-52` have new anchors. `alsa-06`, `alsa-07`,
  `alsa-10`, `alsa-47`, `alsa-48`, `alsa-50`, `alsa-51` and `alsa-52`
  were run again: killed.
- After the fourth review (2026-12-18): `alsa-59` (any card text taken),
  `alsa-60` (`ALSA_PCM_DEVICE` not read) and `alsa-61` (an
  `ALSA_PCM_DEVICE` the card does not have passed over): 3 of 3 killed.
  `alsa-40` has a new anchor and is killed. `alsa-52`, `alsa-53`,
  `alsa-54`, `alsa-56` and `alsa-57` were run again: killed.
- After the fifth review (2026-12-18): `alsa-62` (`ALSA_PCM_DEVICE`
  taken for `defaults.pcm.card`), `alsa-63` and `alsa-64` (a malformed
  `ALSA_PCM_DEVICE` passed over under rule 1 and for a hw name),
  `alsa-65` (a malformed one refused where no rule uses it) and
  `alsa-66` (a configured device blamed on `ALSA_PCM_DEVICE`): 5 of 5
  killed. `alsa-40`, `alsa-56` and `alsa-60` have new anchors;
  `alsa-40`, `alsa-56` to `alsa-61` were run again: killed.

`test_audio_alsa` runs the test in a child in its own process group.
The first process, the guard, starts no thread: it reads the sound
server's state (the default sink, and every sink and source but the
test's), blocks SIGINT, SIGTERM and SIGHUP, and waits for the child. At
one of those signals it sends SIGTERM to the child's group. One thread
of the child takes it and calls `exit()`, so audio.h's `atexit()`
handler resumes the sound server and the test's handlers unload its null
sinks. The guard kills the group 3 s later if it has not exited, or at a
second signal. After that, and when the child dies by a signal of its
own (a crash, a kill -9), the guard unloads the test's null sinks,
resumes every sink and source but the test's, and sets the default sink
back. It resumes a sink that was suspended at the start too: with
`module-suspend-on-idle` (stock PulseAudio) an idle sink reads
SUSPENDED, so a guard that resumed only the sinks not suspended at the
start would leave such a desktop silent after a Ctrl-C during AUTO's
open; the server suspends an idle sink again. So the guard also
resumes a sink or source that the user suspended on purpose before the
run: the guard cannot tell a suspend by `module-suspend-on-idle` from a
user's suspend, as both read SUSPENDED, and a silent desktop is the
worse error. A child that ends normally has put everything back itself.
The guard's own put-back took 15 to 21 ms (Linux desktop, 2026-12-18:
the child killed at AUTO's suspend and at part 5's null sinks, and the
child's watcher stopped by `ptrace` so that the 3 s kill came first).
`mutate.py` waits 10 s after its SIGTERM before it sends SIGKILL, so the
order is: SIGTERM, the child's `exit()` (or the guard's kill at 3 s), the
guard's put-back, then the guard's exit. Under `mutate.py --run-one`,
with the watcher stopped, the runner ended 3.07 s after a SIGINT to it
and 3.1 s after the end of a 2 s timeout, each time with the sink IDLE,
the default sink back, no null sink left and no process left in the
test's session. Ctrl-Z stops the guard and the
child's group, and `fg` continues both. The guard sets SIGCHLD back to
the default if it was ignored on entry, so its wait ends. The guard's
own death kills the child (`PR_SET_PDEATHSIG`), and the child's kills
its `pacat`; after a kill -9 of the guard, by hand: `pactl suspend-sink
0` and `pactl suspend-source 0`; `pactl list short modules | grep
ysp_alsa_test`, then `pactl unload-module <n>` for each; and `pactl
set-default-sink <the desktop's sink>` (the test prints it).

A handler on every thread was not enough. `timeout(1)` sends its signal
to the process and to its group, two threads took one each, and two
`exit()` calls at once split the `atexit()` handlers: one thread's
`exit()` ended the process while the other ran audio.h's resume. Stopped
with SIGINT from 1.0 to 2.0 s (AUTO's open), a handler that only called
`exit()` left the sinks suspended in 6 runs of 7; one that also ignored
a second signal, in 2 of 8. One that let the first `exit()` finish
(6810b59e) passed 14 runs, but a SIGTERM then a SIGINT on the thread in
`exit()` would park it, a signal on a worker thread let the main thread
run test code during the handlers, and SIGHUP was not handled. With the
guard that killed the group (7ff77160), measured: SIGINT to the guard at
0.5, 1.0, 1.5, 2.5, 4, 5, 6, 7.5, 10.5 and 12 s; SIGTERM at 1.3 and 9 s;
SIGHUP at 1.6 s; SIGKILL and SIGSEGV to the child at 1.4 and 7 s; and
SIGINT, SIGTERM and SIGHUP while part 5 had a null sink as the default:
after each, every sink and source was IDLE, the default sink was the
desktop's, no module and no test process was left.

With the guard that sends SIGTERM first, measured on the Linux desktop,
2026-12-18 (PulseAudio 17, no `module-suspend-on-idle`):

| Case | Result |
|---|---|
| The desktop's sink suspended by hand before the run (`pactl suspend-sink <sink> 1`, as suspend-on-idle leaves it); SIGINT at 3 s and at 9 s | The child exited through `exit()`; the sink and its monitor IDLE after (7ff77160 left them SUSPENDED) |
| SIGTERM while AUTO's open had the sinks suspended (0.6 s) | Exit through `exit()` in 0.05 s; every sink IDLE, no module |
| SIGKILL to the child in part 5 (a null sink the default) | The guard unloaded the null sinks and set the default back |
| The child's signal thread stopped (ptrace), then SIGINT | Killed after 3 s (3.03 s); the guard put the server back |
| The same, and a second SIGINT 0.5 s after the first | Killed at the second |
| Ctrl-Z (SIGTSTP) at 5 s, then SIGCONT, then SIGINT | Both stopped (`T`), both ran again, then as above |
| SIGCHLD ignored on entry: a whole run, and SIGINT at 0.6 s | All checks passed; the server put back |
| kill -9 of the guard | No test process and no `pacat` left (7ff77160 left `pacat` playing to the desktop's sink); the null sink and the suspension stay, as documented |
| `mutate.py` timeout at 6 s, and SIGTERM to `mutate.py` at part 0 | Every sink IDLE or RUNNING (not SUSPENDED), no module, no test process |

Not tested: a desktop whose default sink is a real card other than card
0, in the test (the null sink with `alsa.card` and `alsa.device` stands
in for it; card 1's sinks here exist only while its monitor is on, and
that case ran once by hand, the table's row); `ALSA_CARD` with a card's
id instead of its number; the rule on another
sound server (PipeWire's PulseAudio service gives the same properties,
but was not run).

## The clock before the look (v0.10.1)

ysp/eye.h 0.10.0 found a wait that read the state, then the clock. A
caller that the OS preempted between the two reads saw a clock past the
deadline and gave up. During the stall the state can become final, so
the wait failed on a result that came before the caller looked again.
ysp/device.h 0.9.1 and ysp/net.h 0.4.1 fixed the same order. In
ysp/audio.h 0.10.0, six loops and two other reads had it:

| Where | What a stall after the look did |
|---|---|
| `yau_wait()` | `YAU_ERR_TIMEOUT` for an onset that came in the stall |
| `yau_stream_close()` | Left a stream that the device had let go of detached, with its arena ring held until `yau_close()` |
| `yau_open()`'s warm-up | Failed the open of a device whose fit warmed in the stall |
| `yau_capture_open()`'s warm-up (also a duplex input's) | Failed the open of an input whose fit warmed in the stall |
| The input's watchdog (`yau_capture_update()`) | Read the last block's time, then the clock: called an input LOST that gave blocks all through the stall |
| The sound server's operation wait (Linux) | Failed an operation whose reply came in the stall: a sink list, a suspension or a resume for AUTO, or the default sink or source |
| The sound server's connect (Linux) | Failed the connect whose last reply came in the stall |
| `yau_lead_ns()` | Read the frames written, then the clock: gave a lead short by the frames written in the stall. LEAD says to hand a sound over at least that far ahead, and ysp/video.h and the timeline plan from now plus the lead, so a sound planned from it came late by up to the stall |

| Question | Decision | Why |
|---|---|---|
| The rule | Read the clock, then look. The timeout comes from the clock read before the look | A stall after the look then moves only the next clock read, and the next look sees what came in the stall |
| The waits | Each loop reads the clock at its top, looks, and stops when the look found the result or when that clock was past the end. It sleeps to that clock plus its step | A wait can end one look after its deadline. A look is an update of the queues from the device, so it is short |
| `yau_open()`'s `t_first` | Still the clock after the look that saw the first callback | It only moves the end later, never earlier |
| The watchdog | The clock, then the last block's time | A block after the clock read makes the gap negative, not long |
| The sound server's main loop | One look runs the main loop until it has nothing more to do (at most 64 calls), then looks | One call to `pa_mainloop_iterate()` runs one kind of event: the deferred events alone when there are any. After a stall, one call did not read the reply that had come, so the look after the end did not see it (the connect test failed). It also makes the server calls faster; see the table below |
| The Python binding | No change | `Audio.wait()` calls `yau_wait()` once without the GIL. It does not wait in slices, so it has no clock read of its own |
| `yau_lead_ns()` | The clock, then the frames written | It is not a wait, but a short lead is the unsafe side. In this order a stall makes the lead long by the stall, and a sound planned from it is early, not late |
| Version | Patch (0.10.1) | No API or layout change |

The server calls, 40 of each on the Linux desktop (i5-14500, PulseAudio
17.0, GCC 12.2, load average 1.7), median and worst:

| Call | v0.10.0 | v0.10.1 |
|---|---|---|
| Connect | 21.2 ms, 22.5 ms (20 calls of the main loop, 1 ms apart) | 2.1 ms, 3.4 ms (3 rounds, 21 calls) |
| The default sink (connect, server info, sink by name) | 25.2 ms, 25.4 ms | 4.2 ms, 4.2 ms |

### Tests and mutations

`test_wait_stall` in `tests/adapt/audio_test.c` stalls the caller at a
clock read inside each wait through the test's clock seam (`YAU__NOW`).
The stall comes at the first clock read 1 ms into the wait, after its
first sleep. The device runs in the stall (the scripted device's
blocks, or the virtual null device's timer), and the clock ends 1 us
past the wait's end. The test checks that the stall came once, disarms
it, and expects success. The watchdog's case gives 300 ms of blocks in
a stall at its clock read. The lead's case gives 300 ms of blocks in a
stall at its clock read and expects a lead at least that of a call after
the stall. Mutants wst-01 to wst-06 restore the old order; all are
killed. ctest and CI run this test.

`tests/adapt/audio_pulse_test.c` part 5 does the same on the sound
server, through the same seam: the stall sleeps 100 ms (the reply comes
in) and moves the header's clock 3 s on, past the wait's 2 s end. This
test needs a running sound server, so it is not in ctest or CI: part 5
and pulse-17 to pulse-19 are checked by hand only.

- The sink list's wait stalls at its second clock read, after its first
  look, while the request is out (pulse-17). The kill needs the reply to
  come after the wait's first run of the main loop: 0 of 300 replies
  came within it, and 0 of 600 in a second measurement.
- The connect stalls at the first clock read that finds the context
  setting its name, one reply from READY (pulse-18). A connect often goes
  from AUTHORIZING to READY in one round, with no clock read in
  between: 46 of 300 connects had such a read in one minute, 66 and 128
  of 200 in others, and 40 of 40 in another. So the test tries up to 300
  connects. When none has the read, the case says SKIP and passes, and
  pulse-18 and pulse-19 survive that run. In the full test the first try
  stalled each time.
- pulse-19 runs the main loop once per look, as v0.10.0 did. The connect
  case kills it.

On 2026-12-21, the Linux desktop (load average 1.4 to 9.7 from other
work): `test_audio` and the compile checks (ctest, 8 of 8);
`test_audio_pulse`, `test_audio_alsa`, `test_audio_alsa_capture` and
`test_audio_pulse_capture` pass, in the output profile. The core test's
101 mutants are killed except pa-01 and pa-03, which are Windows only
and survive here as before. The 8 of `test_audio_pulse` are killed, and
so are alsa-22 and pulse-12, whose code is next to the changed loops.

## Not measured

- Latency to sound by cable (an acoustic loop is in "Capture"). No
  loopback cable; `--line` is built, not run. It
  reports the measured latency minus the OS's claim when it does.
  `--line --stream` (stream placement and latency) is built, not run.
- ALSA and PulseAudio: see "Linux: first runs", "Linux: a position from
  PulseAudio" and "Linux: ALSA exclusive"; ALSA shared has no position
  source, and no Linux path has a loopback. PipeWire's PulseAudio service:
  not run. PulseAudio under WSLg plays to the Windows speakers and was not
  run.
- Capture times on Linux against a reference: no line-in on this
  desktop. The rig for it: the Teensy (`firmware/ysp_line`) through a
  divider into the combo jack's microphone contact (a TRRS breakout,
  which this machine does not have), then the cable loop from Line Out.
  Until then every Linux input is tier 3. ALSA shared capture (callback
  times only) and capture on PipeWire: not run.
- CoreAudio: sound at either output (no line-in; the HDMI claim ends at
  the link, not at the monitor's speakers), capture (no input on the
  Mac), 32 frames, hog mode and stalls on HDMI, an Intel Mac, a USB
  interface, and any rate but 48 kHz there.
- Web Audio: run in Chrome 154 (and Firefox, [web.md](web.md)) on this
  laptop; sound at the speaker never measured, so the browser's
  `outputLatency` in every web onset is unchecked.
- Exclusive mode beyond the 60 s runs of "Periods and buffers"; under
  load, never.
- Whether the in-box Microsoft HD Audio driver offers shared periods under
  10 ms on this codec.
- Whether the sound follows a WASAPI position jump under load: the jump
  happened once, in a run without the loopback capture.
- When the frames that a report passes in its jump just before a halt
  (Halts, queue 2) reach the output, before or after the halt. A
  line-in loopback with a stall would show it.
- Any other machine, driver, rate or channel count.
