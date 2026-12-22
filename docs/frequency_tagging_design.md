# Frequency tagging: design

Status: design, 2026-12-15. Nothing in this document is built unless a
section says "exists". It is based on main at 3580428d: ysp/gfx.h 0.23.1,
ysp/screen.h 0.21.0, ysp/timeline.h 0.8.2, ysp/dpx.h 0.2.0, ysp/color.h
0.4.1, ysp/sig.h 0.7.2, the player 0.18.0 and format version 2
([experiment_format.md](experiment_format.md)). The designer's UI is out
of scope: this document covers only what the headers, the format and the
player need.

Frequency tagging (SSVEP, and rapid invisible frequency tagging, RIFT)
modulates the light of a stimulus at a known frequency, so that the
EEG or MEG response at that frequency measures the processing of that
stimulus. A user wants to tag the whole screen, a region of it, or
single objects, each at its own frequency and phase, on a 60 Hz monitor,
on a 144 to 500 Hz monitor, or on VPixx hardware (a VIEWPixx, or a
PROPixx in QUAD4X at 480 Hz or QUAD12X at 1440 Hz).

Part 1 explains the design and its trade-offs. Part 2 is a short how-to
sketch: the C path that works today, and the definition form proposed.

Step 1 of the order of work exists (2026-12-15): the C example
`gfx_tagging` ([examples/gfx/tagging.c](../examples/gfx/tagging.c);
results in [1.12](#112-what-the-example-found)). It found three points
that this document now states: the time a frame-locked track is read at
(the vblank grid, not the predicted onset), the nearest exact rates of a
50% square, and the R / 2 limit for squares.

Step 2 exists (2026-12-15): ysp/timeline.h 0.9.0 has `ytl_value_at()`
and `YTL_OP_PERIODIC` (`ytl_periodic()`), with the Python and MEX
bindings ([timeline.md](timeline.md), "Periodic segments"). Two points differ from
B3 as first written: the keys live in the sequence's block in the
arena, not in the channel record, and a frame-locked segment folds
base time by slots x slot length as a double, so it counts slots on
the vblank grid and does not drift (2.5).

The example uses step 2 (2026-12-15): `gfx_tagging` tags with
`ytl_periodic()` and reads each sub-frame with `ytl_value_at()` (2.5).
The 0.5 ns a cycle that the first version's rounded period drifted is
gone ([1.12](#with-ytl_periodic-and-ytl_value_at-25)).

## Summary

- **The C path works today.** With ysp/timeline.h 0.9.0 a tag is a
  periodic segment (`ytl_periodic()`) on a stimulus field's channel
  (`gate`, `contrast`, `opacity` or a color channel), and with PROPixx
  sub-frames the caller reads each slot's value with `ytl_value_at()`
  and sets the field before that sub-frame's draws (2.5). Before 0.9.0
  a tag is a repeat track (a sine is three COSINE keys, a square two
  STEP keys) read with `ytl_sample()` (2.1, 2.2). Either way a
  frame-locked tag is read at the vblank grid's time (the vblank count
  times the period), not at the predicted onset; `gfx_tagging` shows
  the path.
- **The format and the player cannot express a tag today.** A `to` step
  in a sequence unrolls its cycles into keys, and `YTL_FOREVER` is
  refused there. The player does not use sub-frames.
- **Recommended additions**, in order: a C example that measures the
  path; a timeline op for a periodic track and a call that reads a
  channel at a sub-frame's onset; a `tag` step in the format; the
  PROPixx sequencer in the rig profile and a sub-frame draw loop in the
  player.
- **Recommended load rule:** a square wave must have a whole number of
  frames (or sub-frames) per cycle and per half-cycle, or the player
  refuses it and names the nearest rates that work. A sine is accepted
  below half the rate. Tags lock to the measured frame period, and the
  data records the achieved frequency.

## Part 1: Explanation

### 1.1 Terms

| Term | Meaning here |
|---|---|
| Tag | A periodic modulation of one stimulus field, with a frequency, a phase, a waveform and a range |
| R | The rate at which new images show: the refresh rate, or the input rate times n with n sub-frames (480 Hz at QUAD4X, 1440 Hz at QUAD12X, from a 120 Hz input) |
| Slot | One image at rate R: a frame, or a sub-frame |
| N | Slots per tag cycle, R / f |
| Frame-locked | The tag's period is N slots of the measured period, N a whole number |
| Time-locked | The tag's period is 1 / f seconds; edges land on the nearest slot |

### 1.2 Signal design

#### Square or sine

A square wave has two levels. Its edges land on slot onsets, so it is
exact on any display when N is a whole number. Its spectrum has odd
harmonics at 3f, 5f and more (a 50% duty square's third harmonic is a
third of the fundamental, 9.5 dB below it). Two levels
also make it independent of the display's transfer function: only the
two levels' light matters, not the curve between them.

A sine has one spectral line. On a display it is a sampled sine: one
value per slot. It needs linear light (see "Linear light") and, on a
display with few slots per cycle, it has images at R - f, R + f and
above (see "Sampled sines").

Recommendation: offer both. SSVEP studies at frame rate often use
squares; RIFT uses sines at 60 to 70 Hz on a PROPixx at 1440 Hz (for
example Zhigalov et al. 2019).

#### Exact and approximate frequencies

A tag frequency is exact when N = R / f is a whole number. A square
wave with 50% duty also needs N even; with N odd the duty is
ceil(N / 2) / N, which adds even harmonics.

Exact frequencies at common rates (a selection, N from 2 up; "(odd)"
marks N odd, where a square wave cannot have 50% duty):

| R | Exact f, Hz |
|---|---|
| 60 | 30, 20 (odd), 15, 12 (odd), 10, 8.57 (odd), 7.5, 6.67 (odd), 6 |
| 120 | 60, 40 (odd), 30, 24 (odd), 20, 17.1 (odd), 15, 13.3 (odd), 12, 10, 8.57, 7.5 |
| 144 | 72, 48 (odd), 36, 28.8 (odd), 24, 20.6 (odd), 18, 16 (odd), 14.4, 12, 8, 7.58 (odd), 7.2 |
| 480 (QUAD4X) | 60 (N 8), 53.3 (odd), 48, 43.6 (odd), 40, 30, 24, 20, 15, 12, 10, 7.5 |
| 500 | 62.5 (N 8), 50, 41.7, 31.25, 25, 20 (odd), 12.5, 10 |
| 1440 (QUAD12X) | 80 (N 18), 75.8 (odd), 72, 68.6 (odd), 65.5, 62.6 (odd), 60, 57.6 (odd), 55.4 |

7.5 Hz is not exact at 144 Hz (N = 19.2). A program that accumulates
phase and switches at the nearest frame shows cycles of 19 and 20
frames and half-cycles of 9 and 10 frames. The pattern repeats every 96
frames (5 cycles), so its spectrum has lines every 144 / 96 = 1.5 Hz.

Computed spectra (numpy, an ideal display: one value per frame held for
the frame, instant pixel response; 60 s of frames; levels relative to
the fundamental). These are a model, not a measurement of light:

| Signal at 144 Hz | Fundamental | Largest lines that are not harmonics of f, under 30 Hz |
|---|---|---|
| 7.5 Hz square, phase accumulated (19 and 20 frames) | 7.5 Hz | 16.5 Hz at -24.3 dB, 1.5 Hz at -25.0 dB, 13.5 Hz at -25.8 dB, 28.5 Hz at -26.9 dB |
| 7.2 Hz square, N 20 (exact) | 7.2 Hz | none (below -300 dB) |
| 7.58 Hz square, N 19 (exact, duty 10 / 19) | 7.58 Hz | none; second harmonic at -21.7 dB |
| 16 Hz square, N 9 (duty 5 / 9) | 16 Hz | none; second harmonic at -15.2 dB |
| 7.5 Hz sine, sampled (N 19.2) | 7.5 Hz | none (below -270 dB) |

So:

- An uneven square wave puts lines at -24 to -29 dB into the band where
  other tags and their harmonics are analyzed, including 1.5 Hz. Two
  objects tagged at 7.5 and 12 Hz this way at 144 Hz would each leak
  into the other's neighborhood.
- A sampled sine at a rate that is not a multiple of f is still one line
  under R / 2. N need not be a whole number for a sine.
- An odd N gives even harmonics. That matters when an analysis uses 2f.

rig_spec 6.1 asks whether the player should warn, refuse or offer the
nearest even rate for 7.5 Hz at 144 Hz. The numbers above answer it
for squares: refuse by default, and name the nearest exact rates. For a
50% square at 144 Hz these are 8 and 7.2 Hz (N 18 and 20); 7.58 Hz (N
19) has no 50% duty, so the load check does not name it. See "The load
check".

#### Frame-locked or time-locked

The display's real period is not the nominal one. The Linux desktop's
60 Hz mode ran at 59.999302 Hz, 11.6 ppm slow
([screen_x11_probe.md](screen_x11_probe.md), section 5). ysp/screen.h
warns about sub-frame layouts more than 200 ppm off the measured period.

A time-locked square of period 1 / f slips one frame each time the
difference adds up to a frame. At 60 Hz over 10 minutes (36,000 frames)
that is 0.42 frames at 11.6 ppm, and 7.2 frames at 200 ppm: about 7
cycles of 7 or 9 frames in place of 8.

A frame-locked square has no slips. Its frequency is f times R_measured
/ R_nominal: at 200 ppm, 7.4985 Hz in place of 7.5 Hz. The difference,
0.0015 Hz, is about one frequency bin of a 10-minute recording (1 / 600
s = 0.0017 Hz). So the data must record the achieved frequency, and the
analysis must use it.

Recommendation: frame-lock by default. The player computes the period
as N times the measured slot length, rounded to whole nanoseconds (an
error of at most 0.5 ns a cycle; the STEP read rule of ysp/timeline.h
absorbs it, [timeline.md](timeline.md#step-tracks-are-quantized-like-events)).
A sine whose N is not a whole number is time-locked: a sampled sine has
no edges to slip.

The measured period is an estimate, and its error adds up. A track whose
period is N slots of the estimate, read at the predicted onsets (which
follow the display's real period), moves one slot against the display
when the error times the elapsed time reaches half a slot, after 1 / (2
e R) seconds for a relative error e. ysp/screen.h's fit over the first 2
s was 1 to 41 ppm off the long-run rate on Windows
([screen.md](screen.md), "What the system knows during a gap"); on the
Linux desktop (GLX_OML, 60 Hz) the period at `gfx_tagging`'s first frame
was 0.15 to 0.25 ppm off its records' period in three runs and 6.4 ppm
in one. At 6 ppm a square slips after 23 minutes at 60 Hz and after 58 s
at QUAD12X (1440 Hz); at 41 ppm, after 3.4 minutes and 8.5 s.

So a frame-locked track is read at the vblank grid's time: the frame's
vblank count from the tag's first frame (`yscr_frame.vblank`) times the
period at that frame, plus the sub-frame's onset in the layout. On that
grid N slots of the estimate are N slots of the display for any run
length, the edges stay on slot onsets, and a dropped frame advances the
count, so the tag keeps its phase. The achieved frequency in real time
is the planned one times the lock period over the records' period (a
least-squares fit of the record onsets on the vblank counts); the data
records it. `gfx_tagging` reads every track this way.

#### Sampled sines

A display holds each value for its slot. For an ideal hold, the light's
spectrum is the sampled spectrum times |sinc(x / R)|, so the image at R -
f has the level sinc((R - f) / R) / sinc(f / R) relative to the
fundamental. The level depends only on f / R (computed; a real panel's
response, a strobed backlight or a DLP's bit planes change it):

| R, f (Hz) | Image | Level |
|---|---|---|
| 60, 20 | 40 Hz | -6.0 dB |
| 60, 12 | 48 Hz | -12.0 dB |
| 60, 7.5 | 52.5 Hz | -16.9 dB |
| 144, 20 | 124 Hz | -15.8 dB |
| 144, 7.5 | 136.5 Hz | -25.2 dB |
| 240, 20 | 220 Hz | -20.8 dB |
| 480, 60 | 420 Hz | -16.9 dB |
| 1440, 60 | 1380 Hz | -27.2 dB |
| 1440, 63 | 1377 Hz | -26.8 dB |

With N a whole number the image at R - f is the harmonic (N - 1) f. At
60 Hz a 20 Hz sine (N 3) puts 6 dB less light at 40 Hz, its own second
harmonic, which confounds a 2f analysis. Rule of thumb: keep N at 6 or
more when harmonics up to 4f are analyzed. At 1440 Hz every tag in the
RIFT range has its image above 1.3 kHz.

#### Independent frequencies and phases

Each tag is one track on one channel, so objects take independent
frequencies and phases at no extra cost: a channel's evaluate is one
key lookup and, for COSINE, one `cos()` (timeline.md, "Refresh rate":
one evaluate of the movie workload is 0.6 us at p99 at any rate). A
phase moves every key back by phase / (2 pi f): a repeat applies from
the track's first key, and a key time may be negative.

Two frequencies on one object:

- Product (amplitude modulation): one tag on `contrast` and one on
  `gate`. ysp/gfx.h multiplies them (`contrast * gate * g(p)`).
- Sum: two overlapping modulation stimuli, each with its own tag.
  Modulation stimuli add in linear light.
- Any other waveform (a sum of many sines, a code sequence): a sampled
  track, its samples made by the pack tool. timeline.md gives the cost:
  288 KB for 10 minutes at 120 samples a second; at 1440 samples a
  second it is 3.5 MB.

#### What to modulate

Every field below exists in ysp/gfx.h's parameter table, so a timeline
channel can drive it (`ygfx_bind`) and a definition can name it.

| Goal | Stimulus and field | Light, in linear device RGB |
|---|---|---|
| On and off flicker of any stimulus | `gate`, 0 to 1 | A color stimulus blends over the scene with coverage x opacity x gate; a modulation stimulus adds contrast x gate x g |
| Contrast of a grating or gabor (counterphase when the range crosses 0) | `contrast`, -C to C | Lbg (1 + contrast g) |
| A uniform patch about the background | A GRATING with `sf` 0 and `phase` 0 (g = cos(0) = 1; read back on the RX 6600, RGBA16F scene, background 0.5: contrast 0.5 gave 0.75000, -0.4 gave 0.30005), `contrast` -C to C | Lbg (1 + contrast): a luminance sine about the background, mean equal to it |
| A colored or chromatic tag | A modulation stimulus with `dir` from ysp/color.h (`ycol_cal_dir_dkl()`, cone contrast), `contrast` tagged | The modulation along that direction |
| An image, text or a scene region, toward the background | `gate` on each stimulus, or a group's `opacity` (it multiplies each member's gate) | bg (1 - a) + content x a |
| A region of any content, toward black | A SHAPE on top with `blend` MULTIPLY, color black, `opacity` tagged | content x (1 - opacity) |
| The whole screen | The same MULTIPLY rectangle at the display's size; or a full-screen SHAPE with a tagged color for a blank field | As above |

The MULTIPLY rectangle is the region gate: it tags whatever is under it,
with no change to those stimuli. Its mean light is content x (1 - mean
opacity), so a full-depth sine (opacity 0 to 1) halves the region's
mean luminance. A whole-screen CLUT animation (`ygfx_set_lut()` each
frame, `gfx_clut_sync`) is not an option for sub-frames: the output
stage runs once per input frame.

#### Linear light

ysp/gfx.h draws in linear device RGB, and the output stage's CLUT
(from the ysp/color.h calibration) maps light to codes. So a sine in a
field is a sine in light once the calibration is loaded. Without it the
codes follow the field and the display's curve bends the sine. Computed
for a gamma of 2.2, a code mean of 0.5:

| Code amplitude | Second harmonic in light |
|---|---|
| 0.5 (full swing) | -10.9 dB |
| 0.25 | -16.6 dB |
| 0.05 | -30.5 dB |

With the calibration, 8-bit codes still quantize the sine. Computed for
a gamma 2.2 display, mean light half of maximum, nearest code, no
dither, at 144 Hz with 7.5 Hz:

| Michelson contrast | Codes used | Largest spurious line |
|---|---|---|
| 0.5 | 44 | -51.6 dB |
| 0.1 | 18 | -35.7 dB |
| 0.02 | 5 | -20.2 dB |

The 1440 Hz, 63 Hz case gave -52.2, -38.9 and -20.5 dB. For tags below
about 10% contrast, use a dither (`desc.dither` ORDERED or NOISE,
`gfx_luminance_bits`) or a 16-bit output (M16 or C48, ysp/gfx.h 0.23).
Whether the PROPixx takes M16 or C48 in a QUAD mode is not known
([dpx.md](dpx.md#what-a-propixx-and-a-photodiode-must-measure), item
6). At QUAD12X the transfer function is the gray mode's, so the CLUT is
`ygfx_set_lut_grey()` from a calibration made in QUAD12X.

A square wave needs only its two levels calibrated.

#### Onsets

A tag that starts at full depth adds a broadband transient. Ramp the
depth: a tween on `contrast` (or `opacity`) times the tag on `gate`.
Both exist; the product is in the shader.

### 1.3 Displays

#### Ordinary monitors (60 Hz)

Few exact frequencies (the table above), images of sampled sines inside
the EEG band (40 Hz for a 20 Hz sine), and visible flicker. Squares at
even N are the robust choice. The frame budget is 16.7 ms.

#### High refresh monitors (144 to 500 Hz)

- **Variable refresh off.** ysp/screen.h refuses `desc.vrr`, and on
  macOS refuses a display in a variable mode. On X11, Mesa sets
  `_VARIABLE_REFRESH` on full-screen windows; the GLX backend keeps
  variable refresh off ([screen_x11_probe.md](screen_x11_probe.md),
  item 8). With variable refresh, slot lengths vary and no frequency is
  exact.
- **Pick the mode.** `yscr_mode_multiple()` finds the mode whose rate is
  a whole multiple of a given rate. For squares at f1 and f2 with 50%
  duty, ask for a multiple of the least common multiple of 2 f1 and 2
  f2 (7.5 and 12 Hz: 120 Hz, so 120 or 240 Hz).
- **Tier.** The only rates above 60 Hz measured in this repository are
  120 and 144 Hz on macOS (the M27Q; METAL's flip records, tier 2, no
  photodiode; [status.md](status.md)). GLX_OML ran at 60 Hz only. On a
  new rig, run the X11 probe and the photodiode at the rate used.
- **The panel's light is not the model's.** An LCD's transitions take
  one to several ms, which is a large part of a 2 to 4 ms frame; rise
  and fall can differ, and overdrive can overshoot. That shifts the mean
  light of a square wave and adds harmonics. A strobed backlight (motion
  blur reduction) shows each frame as a pulse, so the hold's sinc
  attenuation does not apply. A backlight dimmed by PWM adds its own
  frequency. None of these is in a flip record. A photodiode at the
  brightness used is the only check.
- **Budget.** At 500 Hz a frame has 2 ms. ysp/gfx.h on the RX 6600
  (gfx.md, "Sub-frames: cost"; 1920 x 1080, n = 1): 100 gabors 0.61 to 0.64
  ms GPU p99 and 30 to 41 us CPU; 1000 gabors 3.5 to 3.6 ms, which
  misses 2 ms. A tag adds one evaluate per channel.

#### VIEWPixx

A VIEWPixx is a fixed-rate LCD at its mode's rate (120 Hz in the common
mode; check the unit). Treat it as a high refresh monitor: frame-locked
tags, a photodiode check per backlight mode used. Its video processor
reads Pixel Mode codes and pixel sync from the frame (ysp/dpx.h
`ydpx_pixel_mode()`, ysp/screen.h code slots), so a DOUT code can mark a
frame on the device's own clock.

#### PROPixx sub-frames

ysp/gfx.h 0.23 and ysp/screen.h 0.21 implement the QUAD layouts (exists;
[gfx.md](gfx.md#sub-frames),
[dpx.md](dpx.md#sub-frames-in-yspgfxh)):

| Mode | n | What a sub-frame is | R from 120 Hz | Slot |
|---|---|---|---|---|
| QUAD4X | 4 | One quadrant, w/2 x h/2, in color, shown full screen | 480 Hz | 2.08 ms |
| QUAD12X | 12 | One channel (R, G or B) of one quadrant, shown as gray | 1440 Hz | 0.69 ms |

How a tagged object is drawn today: `ygfx_set_subframes()` with
`ygfx_subframes_quad()`'s layout; then each input frame, for k = 0 to
n - 1, `ygfx_subframe(k, &fk)` and the draws for fk.onset. The draws are
clipped to the quadrant, at QUAD12X written to one channel, and placed
in the quadrant's box; a stimulus in degrees keeps its size on the
screen. The caller sets the tagged field from fk.onset before the draws
(Part 2). Static content goes into a render target once and is drawn as
an image in each sub-frame.

Limits:

- **Resolution.** Each sub-frame has a quarter of the pixels (960 x 540
  from 1920 x 1080), each shown as 2 x 2 on the screen.
- **Color.** QUAD12X is gray only. A gray stimulus (r = g = b) writes
  its value into the sub-frame's channel. Color tags need QUAD4X (480
  Hz) or the 120 Hz RGB mode.
- **Budget.** The input frame is still 8.33 ms for all n sub-frames,
  and every draw is made n times (gfx.md, "Sub-frames: cost", RX 6600, GPU
  p99): 10 gabors a sub-frame at QUAD12X 0.42 to 0.44 ms; 100 gabors
  1.47 to 1.50 ms (CPU 128 to 208 us); 1000 gabors 8.5 to 8.7 ms,
  which misses. Static content in a target costs 0.79 to 0.83 ms at
  QUAD12X whatever its size. On the UHD 770, 100 gabors at QUAD12X
  took 10.9 ms and missed. A tag scene (a few tagged patches over a
  static background in a target) fits by a wide margin on the RX 6600.
- **The 500 Hz target.** QUAD4X gives 480 Hz, not 500 Hz. The frame
  loop runs at 120 Hz: a response can change the stimulus only from the
  next input frame, so a gaze-contingent tag change takes 8.33 ms plus
  the latency. Tags are planned, so this does not limit them.
- **Unverified layout.** The slot onsets are k T / n by assumption
  (`EQUAL_SLOTS`), the latency is one period as an upper bound, and the
  gray depth per slot is not measured. Unequal slots sample a sine at
  the wrong times in the same pattern every input frame, which adds
  lines at f plus and minus multiples of the input rate (120 Hz).
- **Markers.** Pixel Mode codes and pixel sync are once per input
  frame, in sub-frame 0's quadrant (and 4 and 8 at QUAD12X). A DOUT edge
  at sub-frame k is not built (dpx.md, "Not built").
- **Frame counts.** Every frame count in the timeline and the player
  counts input frames (gfx.md, "Frame-counted windows").

### 1.4 Verification and data

#### What the records give (exists)

- Each flip record has the onset, the drops, the tier and the flags
  (`frames.csv`, one row per record). A dropped frame shows the previous
  frame's value one period longer. A time-based track then continues at
  the right phase (a phase glitch, not a drift). Phase from a frame
  count would drift by one frame per drop, so tags must take their phase
  from the vblank grid (`f.vblank`, see "Frame-locked or time-locked")
  or from time, never from `f.index` or `fk.index` (which count frames,
  not vblanks).
- With sub-frames, `yscr_subframe_onset(s, r, k)` gives each sub-frame's
  onset from the record and the layout (ysp-vis `Record.subframes_ns`,
  MEX `subframes_ns`).
- The tag is deterministic: its track and the records give each slot's
  value. `gfx_gratings` computes the achieved frequency of a contrast
  tag from the flip records (the least-squares slope of planned on
  measured onsets).

#### Markers for EEG and MEG

| Option | What it gives | Cost | Status |
|---|---|---|---|
| A trigger at the tag's start | One code at the flip of the tag's first frame, on the amplifier's clock | One event | Exists: a TRIGGER step at the same time |
| A trigger at each cycle | A code per cycle at its flip | 9000 events for 10 minutes at 7.5 Hz (576 KB, rig_spec 6.1); only at frame rate: no DOUT at a sub-frame | Not built |
| Pixel Mode on a VPixx I/O device | A DOUT code per input frame from the video signal | No CPU; one code per input frame | Exists |
| A photodiode on a tag monitor patch, into the amplifier's AUX input | The light that the display made, at the amplifier's rate | One analog channel; a small patch in a corner that copies one tag | Patch: exists as a stimulus; the screen's photodiode patch is per input frame, so with sub-frames draw a stimulus in each sub-frame instead |

Recommendation: a trigger at each tag start, and a photodiode on a tag
monitor patch into an AUX channel for every session where the phase or
the exact frequency matters. The photodiode records the display's own
waveform, which the records cannot (panel response, DLP slots).
Per-cycle triggers repeat what the track and the records already say;
build them only if a user's amplifier has no AUX input.

#### The photodiode check per rig

Per rig, per mode and rate used, before data:

1. A full-depth square and a sine at a typical tag frequency on a tag
   monitor patch; record the light at 10 kHz or more for 60 s.
2. The fundamental's frequency against the achieved frequency in the
   data; the harmonics and the spurious lines against the model above.
3. Mean light of the tagged patch against the calibration's prediction
   (panel response shifts it).
4. Rise and fall times; a PWM or strobe frequency if present.
5. PROPixx: the items of dpx.md, "What a PROPixx and a photodiode must
   measure" (slot onsets, slot lengths, the 12 slots' light, gray depth,
   quadrant order, Pixel Mode), then a 60 Hz sine at QUAD12X for its
   spurious lines.
6. The delay from the trigger at the tag start to the first light
   change, for the EEG or MEG alignment.

The result gives the rig's tier for tagging. CI and vendor data do not.

#### Safety

Flicker at about 3 to 60 Hz with high contrast over a large area can
cause seizures in people with photosensitive epilepsy
(`screen_sync_check` warns about this). Recommendation: the player's
load check prints a warning line for a tag in that range with depth
above 0.2 on a stimulus larger than a quarter of the screen. It does not
refuse: the ethics approval decides.

### 1.5 What exists and what is missing

| Need | Today | Missing |
|---|---|---|
| A periodic track on a field (C) | `ytl_set_track()` with `period_ns` and `repeats`; `ytl_tween()` with `cycles` and `yoyo` folds to a repeat | Nothing |
| A periodic track in an op table (format) | `YTL_OP_PERIODIC` (exists, ysp/timeline.h 0.9.0): a square or sine folded into one cycle, open or for n cycles | Nothing |
| A value at a sub-frame's onset | `ytl_value_at(tl, channel, &frame)` (exists, 0.9.0): a channel's value at a slot of the last evaluated frame, with the STEP read rule, const | Nothing |
| Draws per sub-frame | `ygfx_subframe()`, render targets, the gray CLUT, M16 and C48 | Nothing |
| A gate for a region | A MULTIPLY SHAPE with tagged `opacity`; a group's `opacity` (C only: the format has no groups) | Nothing for the C path |
| A tag in a definition | `set` and `to` on `gate`, `contrast`, `opacity`; no repeat | A `tag` step |
| The sub-frame mode on a rig | `ydpx_seq_set()`, `ydpx_subframes_get()`; the rig profile's dpx role has `pixel_mode`, `rear`, `ceiling` | `options.sequencer` on the dpx role |
| The player at sub-frames | None | The layout, the sub-frame draw loop, the per-sub-frame values |
| The load check | `ytl_check_ops()` at load with each variable at its extremes | The exactness rule against the rig's rate |
| Tag data | `frames.csv`, the trigger events | A row per tag: requested and achieved frequency, N, period, phase, start frame; the layout in `session.json` |

The sig.h `sines` node (a sum of cosines at the frame's base time) is
not a substitute: it is evaluated once per input frame, a definition
reaches it only through `moving_target` (which binds `x` and `y`), and
it has no square wave.

### 1.6 Options

#### A. The value at a sub-frame

| Option | For | Against |
|---|---|---|
| A1. The caller samples its copy of the track (`ytl_sample`) | Exists | The caller keeps every track, finds the base time and applies the STEP read rule itself; a tween's takeover and keys in the arena are not reachable |
| A2. `ytl_value_at(tl, channel, &frame)`: const, any channel, the frame's onset and period (a sub-frame's slot) | One call; the same read rule as the evaluate (STEP at onset + lead x slot); testable against the evaluate at n = 1 | A new call (minor bump) |
| A3. `ytl_evaluate()` with n sub-frames, an n x channels value array | Every channel at every slot in one pass | The handle's value array grows n times; events still land per input frame, so half the evaluate is per frame and half per slot |

Recommended: A2. The player copies `ytl_values()`, overwrites the tagged
channels with A2's values for slot k, and calls `ygfx_apply()`. No gfx
change.

#### B. The timeline form of a tag in an op table

| Option | For | Against |
|---|---|---|
| B1. `YTL_TO` with `cycles` and `yoyo`, unrolled | No header change | 3 keys a yoyo cycle in the arena: 13,500 keys (216 KB) for 10 minutes at 7.5 Hz, sized by the player; no FOREVER; 50% duty only |
| B2. A sequence folds a channel's only tween into a repeat | No new op | A special case in the sequence rules; still no duty or phase |
| B3. `YTL_OP_PERIODIC` with a small desc (wave, period, low, high, phase, duty, cycles) lowered to a 2 or 3 key repeat track in the channel record | Explicit; no arena; one parameter-table row per field for the designer; FOREVER allowed | A new op and desc (minor bump) |

Recommended: B3. A sine is 3 COSINE keys; a square 2 STEP keys at 0
and duty x period. An `untag` is a zero-length `YTL_TO` with ease STEP
that takes over at its time (the takeover exists since ysp/timeline.h
0.2.0).

As built (0.9.0): the keys live in the sequence's block in the arena, as
a tween's do, not in the channel record. A segment adds 2 keys and one
folded cycle (5 curve slots for a square, 6 for a sine), whatever its
length, so FOREVER needs no unrolling: `cycles` 0 is open, and the
channel's next tween or segment in the sequence closes it at its start.
The record cannot hold it beside the sequence's other keys on that
channel.

#### C. The definition form

| Option | For | Against |
|---|---|---|
| C1. A `tag` step and an `untag` step | One place for frequency, phase, waveform, range; matches rig_spec 6.1's `flicker()`; the load check sees each tag | A new step |
| C2. `cycles` and `yoyo` keys on `to` | Reuses `to` | Only sines (COSINE yoyo) and only as cycles; no duty, phase or exactness rule; hides that it is a tag |
| C3. A `tag` key on the stimulus | Short for whole-trial tags | Cannot start or stop inside a trial; a stimulus key cannot reference a state |
| C4. A `moving_target`-like control with `sines` on any field | Reuses sig.h | Per input frame only; no square; a control for something that is not input |

Recommended: C1.

#### D. A frequency the rig cannot show exactly

| Option | For | Against |
|---|---|---|
| D1. Refuse, and name the nearest exact rates | No uneven squares in data by mistake; the message tells the fix | A definition made for 144 Hz fails on a 60 Hz rig, by design |
| D2. Warn and approximate (uneven periods) | Always runs | Spurious lines at -24 dB in the analysis band; a warning is easy to miss |
| D3. Snap to the nearest exact rate | Always runs, clean spectrum | The frequency differs between rigs; it must be in the data |

Recommended: D1 for squares, with D3 as an explicit opt-in per tag
(`"snap": true`), the snapped frequency in the data. No D2 until a user
needs it. Sines need no rule below R / 2.

### 1.7 Recommendation

1. Keep tags on ysp/timeline.h tracks and ysp/gfx.h fields. No new
   stimulus kind and no new shader.
2. Frame-lock squares and integer-N sines to the measured slot length;
   take phase from time; record the achieved frequency.
3. Add `ytl_value_at()` (A2) and `YTL_OP_PERIODIC` (B3) to
   ysp/timeline.h.
4. Add `tag` and `untag` steps (C1) to the format, with the load check
   (D1, opt-in D3) against the rig's rate.
5. Add `options.sequencer` (`"rgb"`, `"quad4x"`, `"quad12x"`) to the
   rig profile's dpx role; the player sets the sequencer, builds the
   layout from `ydpx_video()`'s measured period, and draws every visible
   stimulus in each sub-frame with the tagged channels at that slot's
   value. Static content in a target only when a measured definition
   misses its frame.
6. A trigger at each tag start and a photodiode on a tag monitor patch;
   no per-cycle triggers for now.

### 1.8 The load check

The player knows R when the screen is open (the measured period times
n). If the rig profile states the expected rate, the check can run
when the definition loads; otherwise it runs after the screen opens,
before the first trial. In both cases no trial starts with a bad tag.

For each tag, at each level its variables can take (`ytl_check_ops()`
runs at a variable's extremes today; exactness can fail between them, so
this check takes every level, and refuses a square's frequency from a
continuous jitter):

- A sine at or above R / 2: refused (aliasing).
- Square: N = R / f within 0.1% of a whole number, N at least 2, and
  duty x N within 0.1% of a whole number with both levels shown, else
  refused, naming the two nearest exact rates; with `"snap": true`, the
  nearest exact rate. N = 2 (f = R / 2, a change every slot) is exact,
  as 2.3's example names it; a first draft of this rule refused it.
- Square: the phase in slots, phase / (2 pi) x N, within 0.1% of a whole
  number, else refused (`gfx_tagging` checks it; an edge between slot
  onsets is not exact).
- Sine: accepted below R / 2; the check line gives the image at R - f
  and its level, and warns when N is below 6.
- The safety warning of 1.4.

The 0.1% tolerance is a proposal; the measured period moves by ppm, not
by parts per thousand.

### 1.9 Order of work

1. **A C example, `gfx_tagging`** (no header change; built 2026-12-15,
   see 1.12). Plain display and
   `--n 4|12` sub-frames; two tagged patches (a sine and a square) over
   a static background in a target; a tag monitor patch. `--sim` checks
   every slot's value against the formula at the slot's onset, and the
   achieved frequency from the records, at 60, 144, 500 Hz and at QUAD4X
   and QUAD12X. Tracy zones around the per-slot evaluate and draws; the
   CPU and GPU cost per frame at 500 Hz and QUAD12X on the RX 6600.
   Moved to step 2's calls the same day (2.5, 1.12).
2. **ysp/timeline.h**: `ytl_value_at()` and `YTL_OP_PERIODIC`, its
   parameter-table rows and `ytl_check_ops()` for it; tests against
   `ytl_sample()` and against the evaluate at n = 1; the STEP rule at a
   0.69 ms slot; mutants. Minor bump. Built 2026-12-15 as 0.9.0
   ([timeline.md](timeline.md), "Periodic segments").
3. **Format and player**: the `tag` and `untag` steps, the load check,
   the tag rows in the data. At frame rate only. `player_test` at 60,
   144 and 500 Hz.
4. **Rig profile and player sub-frames**: `options.sequencer` (ysp/rigfile.h,
   minor bump), the layout, the sub-frame draw loop, the layout in
   `session.json`. `--sim` at QUAD4X and QUAD12X.
5. **Hardware** (below).

Steps 1 and 2 are independent of each other. The user's designer work
does not block any step: the designer reads the new op's and step's
parameter rows.

### 1.10 What needs hardware

| Check | Needs |
|---|---|
| A tag's light on a 144 to 500 Hz monitor: harmonics, spurious lines, mean, rise and fall, PWM | The monitor, a photodiode at 10 kHz or more |
| GLX_OML (or another backend) at the high rate: tier, drops | The monitor; the X11 probe; a photodiode for tier 1 |
| PROPixx slot onsets, lengths, latency, gray depth, 12-slot match | A PROPixx and a photodiode (dpx.md's list) |
| A 60 Hz sine at QUAD12X: spurious lines from unequal slots | The same |
| M16 or C48 in a QUAD mode | The same |
| Trigger to light delay on the amplifier | The amplifier, its AUX input, a photodiode |
| VIEWPixx backlight modes | A VIEWPixx and a photodiode |

Nothing in this design changes a measured number. Every timing claim for
tags waits for these runs.

### 1.11 Open questions for the user

Each with the recommended answer.

1. **Non-exact squares: refuse, warn or approximate?** Refuse and name
   the nearest exact rates; `"snap": true` opts into the nearest one
   (D1, D3).
2. **Frame-locked or time-locked by default?** Frame-locked to the
   measured period; the data records the achieved frequency.
3. **Phase across trials.** Each trial's tag starts at its own phase
   (the trial base restarts at each trial; a trial does not inherit the
   last one's tracks, player.md). A tag continuous across trials needs a
   session base; build it when a study needs it.
4. **Per-cycle triggers** (rig_spec 6.1's first open question). Not
   built; a trigger at the tag's start plus a photodiode on an AUX
   channel. Per-cycle triggers only if an amplifier has no AUX input.
5. **Where the sub-frame mode lives.** In the rig profile (the
   projector's setting), not in the definition. The definition's tags
   are checked against the resulting rate.
6. **The format form.** A `tag` step and an `untag` step (C1).
7. **Draw cost at sub-frames.** Draw everything in each sub-frame first;
   move static content into a target only when a definition measures
   over its frame.
8. **Photosensitive epilepsy.** A load warning, never a refusal.

### 1.12 What the example found

#### The first version: repeat tracks

The first version of `gfx_tagging` (2026-12-15, the Linux desktop:
i5-14500, AMD Radeon RX 6600, Mesa 22.3.6, Debian 12, gcc 12.2) tags
four fields on timeline repeat tracks: A, a gabor's contrast, a 7.5 Hz
sine (0 to 0.8), copied by
a tag monitor patch; B, a disc's gate, a 12 Hz 50% square; C, a patch's
red channel, a 9 Hz sine at phase pi / 2 (not at QUAD12X); R, the right
third of the image under a black MULTIPLY rectangle, a 20 Hz sine on its
opacity (0 to 1) over a checkerboard drawn once into a target. It
applies the load rule of 1.8 and the safety line of 1.4, reads every
track on the vblank grid (see "Frame-locked or time-locked"), and checks
every slot of every frame shown on time against the ideal waveform: a
square from the slot's index in its N-slot cycle, a sine from the
track's period and phase.

`--sim` runs on ysp/rt.h's virtual clock with the null gfx backend: no
GL and no presentation, so the draws are validated but not rasterized,
and the records are the plan. 4 s a run, Release:

| Mode, R | Planned Hz (N) | Slots checked a tag | Worst sine error | Square slots off | Achieved frequency |
|---|---|---|---|---|---|
| Plain, 60 Hz, `--snap` | A 7.5 (8), B 10 (6, snapped from 12), C 9 (6.67), R 20 (3) | 239 | 3.1e-8 | 0 | Planned within 1e-9; edges exact; crossings within 1.0e-5 |
| Plain, 144 Hz | A 7.5 (19.2), B 12 (12), C 9 (16), R 20 (7.2) | 576 | 3.2e-8 | 0 | As above; crossings within 1.0e-6 |
| Plain, 500 Hz, `--snap` | A 7.5 (66.7), B 11.905 (42, snapped), C 9 (55.6), R 20 (25) | 2000 | 3.4e-8 | 0 | As above; crossings within 2.3e-8 |
| QUAD4X, 480 Hz | A 7.5 (64), B 12 (40), C 9 (53.3), R 20 (24) | 1924 | 3.4e-8 | 0 | As above; crossings within 1.9e-8 |
| QUAD12X, 1440 Hz | A 7.5 (192), B 12 (120), R 20 (72) | 5772 | 2.8e-8 | 0 | As above; crossings exact |
| QUAD12X, B at 80 Hz | B 80 (18): its period, 12,499,999.5 ns, rounds to 12,500,000 | 5772 | 2.8e-8 | 0 | B 80.0000032 Hz from the slots, against 80.0000000 for the track |

Without `--snap`, 12 Hz at 60 Hz is refused with 15 and 10 Hz (N 4 and
6), and at 500 Hz with 12.5 and 11.905 Hz (N 40 and 42); the program
exits 3. At 60 Hz, R (N 3) gets the warning "image at 40 Hz, -6.0 dB",
the value of 1.2's table. R gets the safety line at every rate (depth 1
on a third of the image).

Hand mutants of the example (not of a header): 8, 7 killed. Killed: a
sine read half a slot late, and the sub-frame onset left out of the grid
(QUAD4X and QUAD12X); a period of 1 / f in place of N slots; the phase
left out of the keys; the value recorded before `ygfx_apply()`; the
frame index in place of the vblank count; and a STEP track read at the
slot's onset, only by the 80 Hz QUAD12X run, where the rounded period
puts each edge 0.5 ns a cycle after its slot's onset. That is the case
the STEP read rule is for: on the grid a plain display's edges are exact
to the ns, so the read point does not matter there, and `desc.lead` set
to `YTL_LEAD_NONE` survives as an equivalent mutant. ASan and UBSan (gcc 12, Debug, `setarch
-R`): the six `--sim` runs, the refusal and a bad argument, no report.

In a 960 x 540 window on the desktop's 60 Hz display (GLX_OML, the RX
6600), 5 s a mode: no call refused, no frame late, every slot on its
ideal; the records' period 16,666,835 ns, so A showed at 7.499924 Hz.

The frame work: from before the evaluate (or the first sub-frame's
sample) to `ygfx_end()`'s return, per frame, on the real clock
(`yrt_real_ns()`), 60 s a run of `--sim` (null gfx backend: the
timeline's work and gfx's CPU side, no GL driver, no GPU), Release
`-O3`, pinned with `taskset`, 3 rounds a row. Load average (1 minute)
1.41 to 1.45 before each run; other builds ran on the machine.

| Mode | Frames a run | P-core (CPU 2) mean, us | P-core p99, us | E-core (CPU 16) mean, us | E-core p99, us |
|---|---|---|---|---|---|
| Plain, 60 Hz | 3600 | 0.50 | 0.57 to 0.59 | 1.04 to 1.06 | 1.16 to 1.19 |
| Plain, 144 Hz | 8641 | 0.50 to 0.51 | 0.56 to 0.60 | 1.04 to 1.08 | 1.13 to 1.16 |
| Plain, 500 Hz | 30001 | 0.52 to 0.53 | 0.62 to 0.64 | 1.05 to 1.06 | 1.11 to 1.13 |
| QUAD4X | 7202 | 1.82 to 1.83 | 2.15 to 2.17 | 3.49 to 3.51 | 3.62 to 3.68 |
| QUAD12X | 7202 | 4.29 to 4.36 | 5.03 to 5.27 | 8.25 to 8.27 | 9.25 to 9.26 |

The maxima were 3 to 41 us (preemption on a shared machine). With GL
(the window runs above, not pinned, load 1.37 to 1.49) the same span
took 33, 65 and 81 us mean and 89, 113 and 165 us p99 for plain, QUAD4X
and QUAD12X. Against a 2 ms frame the tags cost nothing that matters;
the draws do (gfx.md, "Sub-frames: cost").

Not measured: GPU time at 500 Hz and at QUAD12X (1.9 asked for both on
the RX 6600; no display above 60 Hz is attached, and `--sim` has no
GL), and any light.

#### With ytl_periodic() and ytl_value_at() (2.5)

The same day, the example moved to ysp/timeline.h 0.9.0's calls (same
machine). Each tag is an open periodic segment in one sequence from base
time 0 (`ytl_seq_on()`, `ytl_periodic()`): frame-locked as N slots of
`slot_ns` = T / n, or time-locked with `period_ns` = 1 / f in whole ns.
At sub-frames, one `ytl_evaluate()` per input frame at the grid's onset,
then per slot `ytl_value_at()` of each channel at the slot's grid time
and length, and `ygfx_apply()`. The example keeps no keys and no tracks,
and it does not round a frame-locked period, a phase or a hi time: the
header does.
The example has no untag (each tag runs to the end of the run). The
check's model of a square (its hi slots and its phase in slots) stays in
the example, apart from the header's rounding, so a fault there shows as
a slot off. A sine's ideal is now the exact wave, cos(2 pi t / P +
phase) with P = N x T / n as a double (frame-locked) or the period in ns
(time-locked). Its tolerance adds 2 ns of phase, because the segment
folds time in whole ns and rounds its phase to ns: 1e-6 + (hi - lo) x pi
x 2 ns / P.

`--sim`, 4 s a run, Release: every row of the first table again, with
the same slots checked, no square slot off and the same achieved
frequencies. The worst sine errors are the same, except C (9 Hz at phase
pi / 2, time-locked): 3.5e-8 to 3.8e-8 in place of 3.1e-8 to 3.4e-8,
because its ideal now uses the phase in radians and not the ns shift.
The refusal at 60 Hz exits 3 and a bad argument exits 2, as before. Each
run prints `ytl_periodic_resolve()`'s `hz` beside the frequency from the
records' period and from the edges or crossings.

The 80 Hz case at QUAD12X (B, N 18, a slot of 694,444.4167 ns):

| | First version (repeat track) | 0.9.0 (periodic segment) |
|---|---|---|
| Period | 12,500,000 ns (12,499,999.5 rounded) | 18 x 694,444.4167 ns, a double |
| Frequency the program gives for the tag | 80.0000000 Hz (the track's) | 80.0000032 Hz (`hz`) |
| From the records' period; from the edges | 80.0000032; 80.00000321 Hz | 80.0000032; 80.00000321 Hz |
| First slot read wrong on the grid | Cycle 694,500 (2.41 h) | None through cycle 2,000,000 (6.9 h) |

The last row comes from a scratch program on one timeline (not part of
the example): channel 0 has the first version's track, channel 1 the
segment, and at every 250th cycle `ytl_value_at()` reads the first and
the last slot of each level on the grid. A 4 s run cannot show the
drift, so a new `--sim` line in CI makes it short: `--rate 1600 --n 12
--fb 9600 --seconds 12` (a slot of 52,083.33 ns, N 2, a period of
104,166.67 ns that rounds to 104,167). The first version's binary fails
it: 74,159 of B's 230,412 slots off, from 8.1 s (0.33 ns a cycle reaches
half a slot after 78,125 cycles). The 0.9.0 version has no slot off.

Hand mutants of the 0.9.0 version: 14, 13 killed. Killed: a sine read
half a slot late; the sub-frame onset left out of the grid; 1 / f in
place of N slots; the phase left out of the segment; the value recorded
before `ygfx_apply()` (two mutants: plain and sub-frames); the frame
index in place of the vblank count; the frame period in place of the
slot's in `ytl_value_at()`; the frame period in place of T / n as
`slot_ns`; `slot_ns` rounded to whole ns; a duty of 0.25; and, only by
the 80 Hz QUAD12X run, a square read at the slot's onset (a slot period
of 0) and `desc.lead` set to `YTL_LEAD_NONE`. The first version's
equivalent mutant (`YTL_LEAD_NONE`) is now killed: `ytl_value_at()`
applies the lead at sub-frames, where the first version added half a
slot by hand, and an edge at N x T / n can fall between whole ns, after
its slot's onset. The survivor is equivalent here: no `ytl_evaluate()`
at sub-frames. `ytl_value_at()` gives a waiting block's takeover value
itself, and the example has no events; a program with triggers or other
events needs the evaluate. ASan and UBSan (gcc 12, Debug, `setarch -R`):
the six `--sim` runs, the 9600 Hz run, the refusal and a bad argument,
no report.

In the 960 x 540 window on the desktop's 60 Hz display (GLX_OML, the RX
6600), 5 s a mode (plain with `--snap`, `--n 4`, `--n 12`): no call
refused, no frame late, every slot on its ideal. The records' period
was 16,666,849 ns; A's `hz` (from the period at the first frame)
7.4999184, from the records 7.4999178.

The frame work, as for the first version (60 s a run of `--sim`, null
gfx backend, Release `-O3`, pinned, 3 rounds a row). The two binaries
ran in turn for each round of each row, on the same machine at the same
time. Load average (1 minute) 0.55 to 0.58 before each run, so no row
ran again. Each cell is first version / 0.9.0, in us:

| Mode | Frames a run | P-core (CPU 2) mean | P-core p99 | E-core (CPU 16) mean | E-core p99 |
|---|---|---|---|---|---|
| Plain, 60 Hz | 3600 | 0.51 to 0.52 / 0.59 | 0.68 to 0.89 / 0.75 to 0.87 | 1.02 to 1.05 / 1.10 to 1.11 | 1.16 to 1.17 / 1.21 to 1.28 |
| Plain, 144 Hz | 8641 | 0.51 to 0.52 / 0.59 to 0.60 | 0.61 to 0.68 / 0.69 to 0.72 | 1.03 to 1.04 / 1.10 to 1.11 | 1.12 to 1.13 / 1.18 to 1.20 |
| Plain, 500 Hz | 30001 | 0.53 to 0.54 / 0.57 | 0.60 to 0.63 / 0.65 to 0.68 | 1.03 to 1.05 / 1.09 | 1.09 to 1.13 / 1.15 to 1.16 |
| QUAD4X | 7202 | 1.85 to 1.87 / 2.35 to 2.44 | 2.22 to 2.81 / 2.84 to 3.12 | 3.48 to 3.51 / 4.03 to 4.05 | 3.62 to 3.74 / 4.19 to 4.20 |
| QUAD12X | 7202 | 4.37 to 4.40 / 5.26 to 5.33 | 5.29 to 5.53 / 6.37 to 6.76 | 8.25 to 8.35 / 9.14 to 9.22 | 8.60 to 9.57 / 10.18 to 10.34 |

The maxima were 3.6 to 51 us (preemption). The first version's means
here are within 0.11 us of its table above (load 1.4). The 0.9.0
version costs 0.03 to 0.09 us more a frame on a plain display (the
evaluate of four segments in place of four repeat tracks), and 0.5 and
0.9 us more at QUAD4X and QUAD12X on the P-core. That is
`ytl_value_at()`: with its call replaced by a constant, a QUAD12X frame
took 3.87 to 3.90 us, so its 36 calls (12 slots x 3 tags) cost 1.4 us,
about 38 ns a call, against 0.47 us for the first version's 24
`ytl_base_time()` and 36 `ytl_sample()` calls. `ygfx_apply()` per slot
in place of direct field writes costs 0.1 to 0.2 us a QUAD12X frame
(5.23 to 5.31 against 5.08 to 5.13 us, 3 rounds); the example keeps it,
so that one binding table serves both paths. Against a 2 ms frame or a
0.69 ms slot the increase does not matter. With GL (the window runs
above, not pinned, load 0.3) the span took 38, 43 and 71 us mean and 58,
64 and 89 us p99 for plain, QUAD4X and QUAD12X; the GL driver's share
dominates, and these runs had a lower load than the first version's.

Not measured, as before: GPU time at 500 Hz and at QUAD12X, and any
light.

## Part 2: How-to sketch

### 2.1 Tag two patches on a plain display (C, today)

A gabor's contrast as a 7.5 Hz cosine and a patch's `gate` as a 12 Hz
square, frame-locked at 144 Hz (12 Hz is N = 12; 7.5 Hz is N = 19.2, so
the sine is time-locked).

```c
/* a cosine: hi at 0, lo at P/2, hi at P (COSINE gives a raised cosine) */
int64_t pa = ytl_ns(1.0 / 7.5);
static ytl_key sine_a[3];
sine_a[0] = (ytl_key){ 0,      0.8f, YTL_EASE_COSINE, 0, 0 };
sine_a[1] = (ytl_key){ pa / 2, 0.0f, YTL_EASE_COSINE, 0, 0 };
sine_a[2] = (ytl_key){ pa,     0.8f, YTL_EASE_LINEAR, 0, 0 };
ytl_track ta = { 0 };
ta.keys = sine_a; ta.n_keys = 3; ta.period_ns = pa;
ytl_set_track(&tl, A_CONTRAST, TRIAL, &ta);

/* a square: frame-locked, 12 frames of the period at the first frame
 * (T = f.period, vb0 = f.vblank, t0 = f.onset, ytl_anchor() at t0) */
int64_t pb = 12 * T;
static ytl_key sq_b[2];
sq_b[0] = (ytl_key){ 0,      1.0f, YTL_EASE_STEP, 0, 0 };
sq_b[1] = (ytl_key){ pb / 2, 0.0f, YTL_EASE_STEP, 0, 0 };
ytl_track tb = { 0 };
tb.keys = sq_b; tb.n_keys = 2; tb.period_ns = pb;
ytl_set_track(&tl, B_GATE, TRIAL, &tb);

/* each frame: binds = { &gabor_a, YGFX_P_CONTRAST, A_CONTRAST },
 *                     { &patch_b, YGFX_P_GATE, B_GATE }
 * the time is the vblank grid's, not f.onset: see 1.2, "Frame-locked
 * or time-locked" */
ytl_frame tf = { t0 + (f.vblank - vb0) * T, T, f.index };
ytl_evaluate(&tl, &tf, fired, 8);
ygfx_apply(binds, 2, ytl_values(&tl));
```

For a phase, move every key back by phase / (2 pi) x P. Load the
calibration so that the sine is a sine in light.

### 2.2 Tag at PROPixx sub-frames (C, today)

The same track, read at each sub-frame's onset on the vblank grid. The
layout's period is the device's measured one (`ydpx_video()`); T, vb0
and t0 are as in 2.1, with t0 the first sub-frame's onset.

```c
yscr_subframes q;
ygfx_subframes_quad(12, gfx.w, gfx.h, period_from_ydpx_video, &q);
ygfx_set_subframes(&gfx, &q);
ygfx_set_lut_grey(&gfx, grey_lut, 256);   /* QUAD12X: the gray transfer */

/* each input frame */
ygfx_begin(&gfx, &f);
for (int k = 0; k < q.n; k++) {
    yscr_frame sf;
    int64_t bt, bs;
    int64_t tg = t0 + (f.vblank - vb0) * T + q.s[k].onset_ns - q.s[0].onset_ns;
    ygfx_subframe(&gfx, k, &sf);
    if (ytl_base_time(&tl, TRIAL, tg, &bt) && ytl_base_time(&tl, TRIAL, tg + sf.period / 2, &bs)) {
        patch_a.contrast = (float)ytl_sample(&ta, bt);
        /* a STEP track: read half a slot later, as the evaluate does */
        patch_b.gate = (float)ytl_sample(&tb, bs);
        monitor.contrast = patch_a.contrast;   /* the tag monitor copies A */
    }
    ygfx_draw(&gfx, &backdrop);   /* an image of a target made at setup */
    ygfx_draw(&gfx, &patch_a);
    ygfx_draw(&gfx, &patch_b);
    ygfx_draw(&gfx, &monitor);    /* in a corner, under the photodiode */
}
ygfx_end(&gfx);
yscr_flip(&scr);
```

The first version of `examples/gfx/tagging.c` was this loop as a whole
program. With ysp/timeline.h 0.9.0 the loop needs no copy of the
tracks, and the example now uses 2.5's form (2.4).

### 2.4 Run the example (C, today)

`gfx_tagging` tags four fields at once with 2.5's calls, applies the
load rule, and checks every slot against its ideal waveform (1.12).

1. Build the examples (`cmake --preset linux`, then build the target
   `gfx_tagging`; SDL3 is required).
2. Check the path without a display:

   ```sh
   gfx_tagging --sim --rate 144          # a plain 144 Hz display
   gfx_tagging --sim --rate 60 --snap    # 12 Hz becomes 10 Hz (N 6)
   gfx_tagging --sim --n 12              # QUAD12X from a 120 Hz input
   ```

   Each run prints the tags (N, the period, `hz` from
   `ytl_periodic_resolve()`), the load rule's warnings, and per tag the
   slots checked, the worst error, `hz` and the achieved frequency from
   the records. Exit code 1 means a slot was off, 3 that
   the load rule refused a tag (without `--snap`, a 12 Hz square at 60
   Hz).
3. Run it on the display: `gfx_tagging --snap` (plain), or
   `gfx_tagging --n 4 --period-ns P` with P the period that
   `ydpx_video()` measured. A window shows the packed input frame, not
   the projector's sub-frames.
4. Give the light model: `--cal display.yspcal` (a ysp/color.h
   calibration), or `--gamma 2.2` for a nominal display. Without either,
   fields are device codes, and a sine in a field is not a sine in
   light.
5. Put a photodiode on the tag monitor patch (top left; it copies A) and
   check the light as 1.4, "The photodiode check per rig", says.

Set the frequencies with `--fa`, `--fb`, `--fc` and `--fr`. The program
reports the achieved frequency from the flip records beside `hz`; the
data of a study must carry both, not the asked one.

### 2.5 Tag with ytl_periodic() and ytl_value_at() (C, 0.9.0)

Done (2026-12-15): `examples/gfx/tagging.c` uses this form (results in
[1.12](#with-ytl_periodic-and-ytl_value_at-25)).

The tags of 2.1 and 2.2 as periodic segments. The timeline holds the
waves; the caller keeps no keys and no tracks. N slots of T / n each
(T the measured input period, n the sub-frames), from the first frame:

```c
ytl_seq s = ytl_seq_on(&tl, TRIAL);           /* cursor at base time 0 */
ytl_periodic(&s, B_GATE, &(ytl_periodic_desc){ .slot_ns = (double)T / n,
                                               .slots = 12 * n,
                                               .wave = YTL_WAVE_SQUARE,
                                               .lo = 0, .hi = 1 });
ytl_periodic(&s, A_CONTRAST, &(ytl_periodic_desc){ .period_ns = ytl_ns(1.0 / 7.5),
                                                   .wave = YTL_WAVE_SINE,
                                                   .lo = 0, .hi = 0.8f });

/* each input frame: evaluate once, then read each sub-frame's slot */
ytl_evaluate(&tl, &(ytl_frame){ t0 + (f.vblank - vb0) * T, T, f.index }, fired, 8);
for (int k = 0; k < q.n; k++) {
    ygfx_subframe(&gfx, k, &sf);
    ytl_frame slot = { t0 + (f.vblank - vb0) * T + q.s[k].onset_ns - q.s[0].onset_ns, sf.period, 0 };
    float v;
    if (ytl_value_at(&tl, B_GATE, &slot, &v)) patch_b.gate = v;
    if (ytl_value_at(&tl, A_CONTRAST, &slot, &v)) patch_a.contrast = v;
    /* draws */
}
```

`ytl_value_at()` applies the STEP read rule (onset + lead x the slot's
period) itself. The segment's period is 12 n x T / n as a double, not
rounded to ns, so on the vblank grid each edge stays on its slot for
any run length; the 0.5 ns a cycle of 1.12's 80 Hz case is gone
(measured in 1.12). An
untag is `ytl_to(&s, B_GATE, &(ytl_tween_desc){ .to = 0, .ease =
YTL_EASE_STEP })` at the cursor where the tag ends; it closes the open
segment there. `ytl_periodic_resolve()` gives the period, the hi time,
the phase in ns and the frequency in base time (`hz`); record the
frequency measured from the flip records beside it.

### 2.3 Tag in a definition (proposed)

Object A at 7.5 Hz sine on its contrast, object B at 12 Hz square on its
gate, from the stimulus onset, on any display that shows them:

```json
"steps": [
  { "on": ["a", "b"] },
  { "tag": "a", "prop": "contrast", "wave": "sine",   "freq_hz": 7.5, "lo": 0, "hi": 0.8 },
  { "tag": "b", "prop": "gate",     "wave": "square", "freq_hz": 12,  "duty": 0.5 },
  { "trigger": 20, "role": "eeg" },
  { "wait_s": 10 },
  { "untag": "a" }, { "untag": "b" }
]
```

The left half of the screen at 60 Hz, whatever is drawn there, on a rig
whose profile sets `"sequencer": "quad4x"` on its dpx role:

```json
"stimuli": {
  "left_gate": { "kind": "shape", "shape": "rect", "w": 480, "h": 540,
                 "place": "left", "anchor": "left",
                 "blend": "multiply", "color": [0, 0, 0], "opacity": 0, "layer": 9 }
},
"steps": [
  { "on": "left_gate" },
  { "tag": "left_gate", "prop": "opacity", "wave": "sine", "freq_hz": 60, "lo": 0, "hi": 1 }
]
```

The sizes are for `display.units` `"px"` and a 1920 x 1080 input: at
QUAD4X a sub-frame is 960 x 540 px, PX units do not scale with a layout,
and `place` and `anchor` are the sub-frame's (gfx.md, "Sub-frames"). In
degrees the size does not depend on the layout. At QUAD4X 60 Hz is N =
8: exact. On a 144 Hz rig the same definition loads (a sine is
accepted) with a warning (N = 2.4, below 6). A 60 Hz square there is
refused, naming 72 and 36 Hz (N = 2 and 4; N = 3, 48 Hz, has no 50%
duty).

Keys of `tag`: `prop` (a field of the stimulus's parameter table),
`wave` (`"sine"`, `"square"`), `freq_hz`, `lo` and `hi` (the field's
range; default 0 and 1), `phase` (radians, as `moving_target`'s
`phases`; default 0, a variable allowed), `duty` (square only; default
0.5), `cycles` (default: until `untag` or the trial's end), `snap`
(square only; default false). Lowering: `YTL_OP_PERIODIC` on the
field's channel; `untag` and the end of `cycles` are a zero-length
`YTL_TO` to the field's value before the tag.
