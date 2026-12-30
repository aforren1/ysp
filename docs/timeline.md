# ysp/timeline.h design notes

This note explains why `ysp/timeline.h` has its current form and records
what was measured. The manual in the header tells you how to use it. The
plan that asked for the header is section 4.5 of [rig_spec.md](rig_spec.md).

The header reads no clock, so most numbers here are computed: a simulated
frame grid or a reference model gives the same result on any machine.
The timed numbers come from two machines:

- **The laptop**: an Intel i7-1360P with Windows 11, on AC power. The
  compilers are MSVC 19.44 (or, where a section says so, MSVC from Visual
  Studio 18), MinGW-w64 gcc 16.1, and gcc 11.4 under WSL2 (Ubuntu 22.04).
  "The lock" is the measurement lock that keeps timing runs on the laptop
  one at a time.
- **The Linux desktop**: an Intel i5-14500 with Debian 12 and gcc 12.2.

## Animate a stimulus field

This how-to animates the fields of ysp/gfx.h stimuli with targets. The
complete program is `examples/timeline/gfx_trial.c`.
[Targets](#targets) gives the rules.

1. Give the timeline its pools. Make them as large as the fields and the
   tweens that are alive at one time.

   ```c
   static ytl_target_slot targets[8];
   static ytl_tween_slot tweens[16];
   td.targets = targets; td.target_capacity = 8;
   td.tweens = tweens;   td.tween_capacity = 16;
   ```

2. Set each field to the value it must show before its first tween. The
   timeline does not write a field before its first tween starts.

   ```c
   fix.visible = grating.visible = 0.0f;
   ```

3. Write the trial on a sequence, in the order that it plays. Check the
   sequence's error once, at the end.

   ```c
   ytl_seq q = ytl_seq_on(&tl, TRIAL);
   ytl_tween_set(&q, &fix.visible, 1.0f);
   ytl_wait(&q, YRT_MS(500));
   ytl_tween_set(&q, &fix.visible, 0.0f);
   ytl_tween_set(&q, &grating.visible, 1.0f);
   ytl_trigger(&q, 12);
   ytl_tween_from_to(&q, &grating.contrast, 0.0f, 0.3f, YRT_MS(100), YTL_EASE_COSINE);
   ytl_wait(&q, YRT_MS(600));
   ytl_tween_to(&q, &grating.contrast, 0.0f, YRT_MS(100), YTL_EASE_COSINE);
   ytl_wait(&q, YRT_MS(100));
   ytl_tween_set(&q, &grating.visible, 0.0f);
   if (q.err < 0) fprintf(stderr, "%s\n", ytl_error(&tl));
   ```

4. Anchor the trial base at the first frame, and call `ytl_evaluate()`
   with each frame's predicted onset before you draw. Do not copy these
   fields with `ygfx_apply()`: the evaluate wrote them.

5. Between trials, call `ytl_clear(&tl, TRIAL)`, set the fields again, and
   build the next trial. The clear frees the targets, so the next trial
   reads the fields again.

Variations:

- **A color or a position pair.** Use `ytl_animate()` with `a.n = 3` and
  `a.target = g.color`, or `a.n = 2` on two adjacent floats.
- **A stagger.** Set `a.stagger_ns` and call `ytl_animate_n(&q, &a,
  sizeof dots[0], n)` with `a.target = &dots[0].y`.
- **A record of a set.** Each set adds a `YTL_TARGET_SET`
  event, so the report of `ytl_evaluate()` and the storage give the frame
  that showed it. Log `fired[i].frame` with `fired[i].user` (the field's
  address) and `fired[i].value`. Give the storage one event per set. A
  trigger for the port is still a trigger, as step 3 adds.
- **A script that retargets.** Use `ytl_seq_now(&tl, base)`, and either
  set `a.overwrite = YTL_OVERWRITE_ALL` or call `ytl_prune(&tl, base)`
  from time to time, so the old tweens do not fill the pool. The prune
  also deletes the fired events, so log the reports first.

The conversion of `gfx_trial.c` from channels to targets took the file
from 147 to 138 lines. It removed the channel enum, the key table, the
binding table, an event helper and the per-frame `ygfx_apply()` call. A
scratch program ran both versions on the same frames at 60, 144 and
500 Hz: every frame showed the same `visible` values and the same contrast
bits.

## Time is an integer

All times are `int64_t` nanoseconds. `yrt_now_ns()` returns this unit,
so a time from `ysp/rt.h` goes into the timeline with a cast.

The alternative was `double` seconds. We did not use it, for two reasons:

- Quantization compares an event time with a frame window. With integers,
  the comparison is exact. With `double`, an event at 0.5 s and a frame
  onset at 30/60 s can differ in the last bit, so the event can land one
  frame late.
- Replay must give the same bytes from the same inputs. Integer addition
  and comparison give the same result on every compiler. Only the track
  easings use `double`, and only `COSINE` and `LOG` call libm.

The range limit is 2^62 ns, about 146 years. With this limit, the sum of
two times cannot overflow.

## The state is a set of float channels

The spec says that evaluate "fills a state struct". The header does not
know the caller's stimuli, so the state is an array of floats. The caller
decides what each channel means. Onset and offset set a channel to 1 and
0, so visibility is a channel too. The array is contiguous, so the caller
can upload it as a uniform block.

## One driver and one base per channel

A channel takes events or keys, not both. All its drivers are on one
base. These rules keep one property true: a channel's value is a function
of which events have fired. That property is necessary for a rewind. When
a base moves back, the header resets the channels of that base and applies
the events that are still fired. If two bases could write one channel,
the order of their writes would be the order of the frames, and a rewind
of one base could not recompute the channel.

For the same reason, a late event does not overwrite a later event that
fired first. The value comes from the fired event with the latest
(time, id), not from the most recent write.

## The default lead is half a frame

An event lands on the frame nearest to its time. A desc lead of 0 means
this default, 0.5. `YTL_LEAD_NONE` gives the first frame whose onset is
at or after the event, which never shows an event early.

"Never early" was the spec's first rule for `wait(dt)`. A measurement
made the nearest frame the default. A predicted onset carries noise, and
a frame-aligned time is then a coin toss between two frames. With 2 us of
noise on a 60 Hz display, "never early" put about 12% of frame-aligned
changes a frame late, and the nearest frame put none on the wrong frame
(see "STEP tracks are quantized like events"). The spec's `wait(dt)` rule
uses the nearest frame too.

## Only an anchor rewinds

`ytl_anchor()` is the only call that rewinds. The other choice is a
rewind at evaluate: when a frame window ends before the previous window,
the fired events after the new window become pending again. That choice
has two problems:

- When the caller anchors a trial base at 0 again, the event at trial
  time 0 does not fire again. That event is inside the new window, so the
  rewind does not touch it.
- With a lead, a pause can freeze a base before an event that a frame
  already showed early. The next evaluate un-fires that event, and after
  the resume it fires again. A trigger goes out twice.

An anchor at base
time `bt`, at or before the furthest base time evaluated on the base,
makes pending every fired event at or after `bt`. The event at `bt` is
included. An evaluate never un-fires an event, because a frame already
showed it.

The cost of this rule: a small backward re-anchor to correct a drift
fires again the events in that small interval. The manual says to correct
forward only.

## Storage

Events go in a sorted array that the caller supplies, and the caller sets
its size. At movie scale, the array holds thousands of annotations, so a
compile-time maximum would make every handle large. Each base has a range
in the array, a fired prefix and a lowest late index. With these, an
evaluate is a binary search per base plus the work for the events that
fire.

Channels and bases have compile-time maximums (256 and 8). There are few
of them. The handle is about 68 KB, almost all of it 264 bytes per
channel (ysp/timeline.h, MEMORY AND THREADS; see "Tweens").

Keys are not copied. A pack table or a static array is used where it is.
An adapter would only copy the same data.

## Tracks: keys, samples, repeats and tweens

A keyed track suits a few changes: a ramp, a fade, a path through a dozen
points. A long trajectory, such as a 10-minute sum-of-sines target for a
tracking task, needs a different form. As keys it costs 16 bytes per
point, and 8 of those bytes repeat a fixed step. So a track has a second
form: samples at a fixed rate, 4 bytes each, with no time column.

### The sample rate is an integer, not a step in ns

A step in whole nanoseconds drifts. At 120 samples/s the step is
8,333,333.33 ns, so each sample is a third of a nanosecond early, and
after 10 minutes the table is 24 us early. On a moving target that offset
is an error: on a 5 Hz sum of sines, CUBIC at 120 samples/s, the worst
error is 6.44e-5 of the peak with a whole-ns step against 7.34e-6 with an
integer rate ([Sampled tracks](#sampled-tracks)). So sample i is at
exactly t0_ns + i * 1e9 / rate, and the lookup splits the time into seconds
and nanoseconds, so every product stays below 2^63 for any rate up to 1e9.

A rate that is not an integer, such as 59.94, is a resampling job for
the pack tool. That follows the rule of one canonical form per resource.

### How fine a table must be

Two signals, each the sum of seven sines with amplitude 1/f, 10 minutes
long:
- Set A (0.1 to 2.05 Hz) is typical of visuomotor tracking.
- Set B (0.15 to 4.95 Hz) is a harder case.

[Sampled tracks](#sampled-tracks) gives the error at table rates from 60
to 1000 samples/s. At 120 samples/s, CUBIC is within 1.0e-6 (set A) and
7.4e-6 (set B) of the peak; LINEAR is within 1.1e-4 and 3.2e-4.

Float rounding of the samples alone is 4e-8 to 5e-8 of the peak. For a
target that moves 1000 pixels from end to end, 1e-5 is 0.01 pixel.
Recommendation: use CUBIC at 120 samples/s or more. LINEAR needs about 8
times the rate for the same error, and its velocity jumps at every sample,
which matters if the analysis uses velocity.

### The ends of a cubic table

Catmull-Rom needs one sample beyond each end. A repeated end sample makes
the slope zero at the end, and the error in the first and last segment is
5.55e-5 (set B, 120/s). A sample extrapolated in a line (v_-1 = 2 v_0 -
v_1) gives 1.73e-5, so the header extrapolates. The interior stays at
7.3e-6. A table that starts before the experiment needs it removes the
remaining error at the ends.

### Why samples and not sines at run time

The runtime could compute the sum of sines itself. It does not, for two
reasons:
- `sin()` differs in the last bit between C libraries, so the trajectory
  would differ between platforms.
- Interpolating a table is +, -, * and /, so a table that the pack tool
  computes once gives the same bits everywhere.

The cost is memory: 288 KB for 10 minutes at 120 samples/s.

### Repeats

A flicker, a counterphase reversal or an SSVEP drive is periodic. A
repeat folds the time into one cycle, so a 10-minute 7.5 Hz square wave
takes two keys, not 9000. The period is in whole nanoseconds. At 7.5 Hz
the period is 133,333,333 ns, a third of a nanosecond short per cycle,
which adds up to 1.5 us after 10 minutes.

Frequency tagging (SSVEP, RIFT) on these tracks, at frame rate and at
PROPixx sub-frames, with the exact and approximate rates and the
additions it needs (a periodic op, a value at a sub-frame's onset), is
in [frequency_tagging_design.md](frequency_tagging_design.md).

### STEP tracks are quantized like events

A frame-locked flicker has its edges exactly on frame onsets: a 7.5 Hz
square wave on a 60 Hz display changes every 4 frames. Frame onsets are
rounded to whole nanoseconds, and a predicted onset carries estimation
noise. So an edge read exactly at the onset falls on either side of it.
Read at the onset, edges at exact rational times put 3000 frames of 10
minutes on the wrong side at every rate from 60 to 600 Hz; read half a
period later, none. Under +-2 us of onset noise at 60 Hz, never early
puts 2791 STEP-track frames and 4399 event frames wrong, and lead 0.5
puts none ([STEP reads](#step-reads)).

So a STEP track is read at the end of the lead window, like an event. A
ramp is still read at the onset, because it must show its value at the
moment the frame appears. Never early, a frame-aligned change is a coin
toss under any onset noise, for events and STEP tracks alike.

### Tweens

A script needs a fade that starts where the value is now, and it cannot
keep an array alive for it. `ytl_tween()` stores its keys (three with
yoyo), its Bezier curve and a waiting tween's desc in the channel record.
With this storage, and a second curve for a BEZIER yoyo's return leg, a
channel record is 264 bytes and the handle is about 68 KB. An evaluate
reads a byte
per channel to find the tracked channels, so the size does not add to the
frame cost. A rig that needs fewer channels sets `YTL_MAX_CHANNELS`.

The tween takes a desc (`ytl_tween_desc`), not eight arguments. The
reasons: principle 8 of the spec (every parameter a designer can set is
a plain value in a desc), two `int64_t` times that could be swapped
silently, an ease and a curve that had to agree, and fields that the
script draft needs (`from`, `cycles`, `yoyo`, `keep_velocity`). With C99
designated initializers, a call is about as short as GSAP's `to()`.

### The takeover

A tween waits until its start while the old track runs on, as GSAP lets
an overwritten tween run until the new one starts. At the start, it takes
the old track's value at that base time. With `keep_velocity`, it also
takes the old track's slope, and a cubic Hermite segment brings the value
to rest at the end value.

The other choice replaces the channel's track at the call and starts from
the value of the last evaluated frame. A script posts its tween just
before the next frame is evaluated, so such a tween starts one frame late
from a value one frame old, and a moving object repeats its position for
one frame. A dot retargeted in mid-flight from 10 to 15 units/s on a
500 Hz display shows it: one repeated position and a velocity step of
15 /s with a replace at the call, none and 5 /s (what a linear retarget
asks for) with the takeover, and 0.10 /s with `keep_velocity`
([The takeover's velocity step](#the-takeovers-velocity-step)). A step in
target velocity is a confound for smooth pursuit, which responds to
velocity steps. `keep_velocity` removes it.

A channel holds one waiting tween, so a second tween replaces a first one
that has not started. The first one has started when the last evaluated
onset has reached its start, though no frame has shown it: every later
frame would let it take over. When the second tween starts later than
that, the first one takes over at the call. Thus a tween of no time at
"now" stops a channel, and a tween that is then posted for later does not
undo the stop. If the second call dropped the first tween, the old track
would run on until the second start, and then the value would go back.
The result would also depend on whether a frame came between the two
calls.

Two cases stay replacements:
- **The same start.** The first tween would show for no time. If it took
  over, a second tween with `keep_velocity` would find no slope: two
  retargets between two frames would start from rest.
- **A start after the last evaluated onset.** A frame can still come
  before that start, and it must show the old track. An anchor at a
  future RT time is such a case: the base's "now" is at the start, but
  the next frames are before it.

The test is one base time at a call that posts a tween. An evaluate does
the same work with it as without it.

The "now" of a tween is per base: the base time of the last evaluated
onset, or the time that a later anchor, pause or resume set. The
furthest evaluated base time, and the time just before a rewinding
anchor, serve the rewind and are not "now".

### Eases and Bezier curves

The eases are LINEAR, STEP, COSINE, QUAD_IN, QUAD_OUT, LOG, BEZIER, and
`QUAD_IN_OUT`, `CUBIC_IN`, `CUBIC_OUT` and `CUBIC_IN_OUT` (GSAP's
`power1.inOut` and `power2.*`). The last four are +, - and *, so replay
stays exact. Keys, channel tweens and target tweens take all of them.

`YTL_EASE_BEZIER` is CSS `cubic-bezier()`, the curve designers already
edit with handles. A key holds an index into the track's curve table, so
a key stays 16 bytes. The solver uses Newton steps from s = u and
bisection when a step leaves [0, 1]. It is plain arithmetic, so replay
stays exact.

Four kinds of track together (a sampled path, 600,001 keys, a flicker
and four Bezier channels) cost at most 521 ns at p99 per frame, 0.016% of
a 2 ms frame at 500 Hz ([Track workload](#track-workload)).

### Yoyo plays the forward leg backward

The return leg of a yoyo plays the forward leg backward, as GSAP does:
the value at s + d + x is the value at s + d - x. The other rule applies
the ease again, from `to` to `from`. The two agree for the symmetric eases
only. With CUBIC_OUT, the other rule's return leg starts fast; GSAP's
starts slow and ends fast.

- **The return leg uses the reverse ease.** For every ease e, r(u) =
  1 - e(1 - u) is also an ease of the table: QUAD_IN returns with
  QUAD_OUT, CUBIC_IN with CUBIC_OUT and the reverse, BEZIER with its curve
  turned half a turn about (1/2, 1/2) (control points 1 - x2, 1 - y2 and
  1 - x1, 1 - y1, computed in float), and LINEAR, COSINE, the two IN_OUT
  eases and LOG with themselves. So the return leg stays a key segment
  that a caller can write with `ytl_set_keys()`, the keyed path has no new
  branch, and the symmetric eases give the same bits under both rules.
  Rejected:
  private ease codes that read the forward segment at the mirrored time.
  They give the mirror bit for bit, but they add a compare to every keyed
  channel on every frame, and a caller's keys could not describe the
  track.
- **The reverse ease and the mirror agree to float rounding.** The test
  reads every non-STEP ease at 1 ms steps over two cycles: the largest
  difference between v(s + d + x) and v(s + d - x) is 1 float ulp, on
  BEZIER.
- **STEP keeps its square wave.** STEP jumps at the end of its leg. Its
  reverse jumps back at the start of the return leg, so `to` would show
  for no time at all, and a STEP yoyo would do nothing. The square wave
  (from, then to, then from) is what a STEP yoyo is for (the flicker in
  the manual).
- **No option for the other rule.** The repository's yoyo tweens
  (`examples/gfx/gallery.c` and `text.c`) use COSINE and LOG, which give
  the same bits under both rules. An option would cost a flag and its
  tests for no user.
- **A second curve per channel.** A BEZIER yoyo on a channel needs its
  curve and the reverse. The second curve takes the channel record from
  248 to 264 bytes, and the handle from 65,792 to 70,016 bytes
  (MinGW-w64, 64-bit). A
  sequence's block takes one more curve slot for it, and
  `ytl_check_ops()` counts it. A target tween turns its curve when it
  reads the return leg, with the same float expressions, so it gives the
  channel's bits.
- **The cost does not show.** Yoyo targets measured within the spread of
  plain targets, about 8 ns per field per frame
  ([Yoyo cost](#yoyo-cost)).

## Skip: a seek that does not fire what it passes over

A seek is not an anchor. A forward anchor fires every event that the
base passed over on the next frame, late by its residual. In the
ysp/video.h manual-mode test, a seek done by an anchor fired 148
annotations on one display frame. On a movie base with one annotation per second, a
30-minute seek fires 1800. Each one is a false record: a trigger sent, a
coroutine resumed, a MARK logged, all at the wrong time.

`ytl_skip(tl, base, rt, bt)` is an anchor, then a mark on every pending
event of the base before `bt`. The mark is `YTL_EV_SKIPPED`. A skipped
event never fires. The return value is the count.

Decisions:
- **The call takes `rt`.** The request was `ytl_skip(tl, base, bt)`.
  A running base needs an RT time for its new position. Without `rt`, a
  seek is two calls, a skip and an anchor, that must agree on `bt`.
- **A skip back is an anchor back.** It rewinds as an anchor does, and
  then it skips the late events before `bt` that still wait for a window.
  The other choice was to refuse a skip back. The caller cannot read the
  furthest evaluated base time, so it cannot know whether a seek goes
  back. With this rule a seek calls `ytl_skip()` in both directions.
- **A skipped event counts for its channel.** After a seek, the channels
  show what continuous play shows at `bt`. The other choice keeps the
  values from before the seek: a seek past an onset then shows a
  stimulus that should be visible as hidden.
- **Only events before `bt`.** The event at `bt` fires on its frame, as
  the event at an anchor's `bt` fires after a rewind.
- **The reach and the furthest onset move to just before `bt`.** If the
  reach stays, an event added after the skip at a time before `bt` is not
  late. If the furthest onset stays, a later anchor back does not make
  the skipped events pending again.
- **A new flag, not FIRED.** A caller that reads FIRED as "landed on a
  frame" stays correct. A skipped event has frame -1, onset = the skip's
  `rt` and residual = `bt` minus its time, so the record shows the seek.
- **Prune deletes skipped events** with the fired ones. Both are behind
  the base.

Tracks need nothing: a track is a function of base time. A tween that
waits for a start before `bt` takes over at the next evaluate, from the
old track's value at its start. A skip and an anchor to the same place
give the same bits.

A skip costs a binary search and one write per skipped event. This note
did not time it.

## Peek: the look-ahead for sound

An evaluate fires an event on the frame that shows it, at most
lead x period early. ysp/audio.h needs a sound at least its scheduling
lead before its time: the shortest safe lead is 40 ms at the default
queue of 2 (WASAPI shared mode, 10 ms periods, on the laptop;
[audio.md](audio.md#shortest-safe-lead)). It places a sound at the
event's own time, not at a frame. `ytl_peek(tl, base, from_rt, to_rt,
out, cap)` lists the pending events whose RT time is in `[from_rt,
to_rt)` and changes nothing.

Decisions:
- **A half-open window with a start.** A window with only an end
  (`until_rt`, the draft in rig_spec.md 4.5.1) cannot say what was
  scheduled. With a start, the audio path peeks
  `[last to_rt, now + lead)` on each frame. The windows follow each other
  with no overlap and no gap, so "already scheduled" is a range.
- **The RT time goes in `onset`, with residual 0.** In a report,
  onset - residual is the event's RT time. In a peek copy it is the same.
  The event is 64 bytes and has no free field for a second time.
- **Pending events only.** A fired event has its frame's record. An
  event added less than the audio lead before its time can be in no peek
  before a frame fires it. It is in that evaluate's report, and the
  caller plays it late from there.
- **Running bases only.** A paused base has no RT time for its events.
  The mapping gives an empty window for a paused base on its own, so the
  state check is there for a stopped base, whose anchor is stale.
- **The bounds are written as `bt(from_rt - 1) < time <= bt(to_rt - 1)`.**
  At rate 1 this is the same as converting the bounds directly. It also
  stays correct for any mapping that rounds down, which is what a rate
  needs (see "Base rates").

The audio path's use, simulated for 22 s at 60 Hz with a look-ahead of
55 ms plus a frame, put every one of 200 events in exactly one peek, at
least 55 ms before its RT time and before the frame that fired it, and
fired each once.

`ytl_lead()` returns 0 for `YTL_LEAD_NONE`, not -1. The value is the
one that multiplies the period, and ysp/video.h's own lead field uses the
same convention, so ysp/video.h reads `ytl_lead()` and not the handle's
field.

## Base rates

A base runs at an exact rational rate. Slow motion and time
scaling are in the timeline: ysp/video.h reads movie time from the movie
base, so a video gets its rate from the base and plays at 1x inside
ysp/video.h. A soundtrack cannot follow a rate other than 1, because
ysp/audio.h does not resample, so ysp/video.h refuses that combination.

```c
int  ytl_rate(ytl_timeline* tl, int base, int64_t rt, int32_t num, int32_t den);
bool ytl_get_rate(const ytl_timeline* tl, int base, int32_t* num, int32_t* den);
bool ytl_rt_time(const ytl_timeline* tl, int base, int64_t bt, int64_t* rt);
int  ytl_clamped(const ytl_timeline* tl, int base);
```

The JS animation libraries have the same call:

| JS | C |
|---|---|
| GSAP `movie.timeScale(0.5)`; anime.js `anim.speed = 0.5`; Motion `controls.speed = 0.5` | `ytl_rate(&tl, MOVIE, next_onset, 1, 2)` |
| GSAP `movie.timeScale()` | `ytl_get_rate(&tl, MOVIE, &n, &d)` |
| GSAP `movie.time()`; Motion `controls.time` | `ytl_base_time(&tl, MOVIE, onset, &bt)` |
| none (computed by hand from `startTime()`) | `ytl_rt_time(&tl, MOVIE, bt, &rt)` |
| GSAP `movie.seek(12.5)`, which suppresses events by default | `ytl_skip(&tl, MOVIE, onset, YRT_MS(12500))` |
| GSAP `timeScale(0)` | refused; `ytl_pause()` |
| GSAP `reverse()`, `timeScale(-1)` | refused |

### Base rate rules

- **The call takes `rt`.** A form without it,
  `ytl_rate(tl, base, num, den)`, cannot work here. The JS calls read their ticker's
  clock. This header reads no clock, so without a change point the new
  rate would apply from the last anchor and the base time would jump at
  the call. A sentinel for "the next evaluated onset" was rejected: it
  needs a pending-rate field and a branch per base per frame, and the
  caller already has the predicted onset it is about to evaluate.
- **num and den are in [1, 2^31 - 1], reduced by their gcd.** Equal
  rates are equal bytes, and 1/1 is the only form of rate 1. 1001/1000
  and 24000/1001 are exact. A double form (`0.5`) was not added. The
  script layer converts a number to num/den with den <= 1000, and the log
  records the fraction.
- **A change is not an anchor.** It re-anchors at (rt, bt(rt)) with the
  new rate and does not touch the fired set. When rt is the last
  evaluated onset, bt(rt) is the furthest evaluated base time, where an
  anchor rewinds: the event there would fire twice.
- **"now" moves to the change point.** A rate change on a running base
  sets the base's "now" to bt(rt), as a pause sets it to the frozen time.
  A tween posted after the change then starts where the base is at the
  change. A change on a paused or stopped base, or to the rate the base
  already has, changes nothing at all.
- **Rate 0 and negative rates are refused.** `ytl_pause()` is the one way
  to freeze a base. At rate 0 the RT time of a base time does not exist,
  and two frozen states would double the cases that every rule and the
  model must cover. A base time that goes back conflicts with "an evaluate
  never un-fires". Every window would end behind the reach, so events
  would neither fire nor un-fire: an onset at 5 s, passed backward from
  10 s to 3 s, would leave the stimulus visible. A reverse scrub is a
  series of `ytl_skip()` calls, and each is a rewind in the record.
  ysp/video.h cannot decode backward in any case.
- **The lead stays RT time.** The window of a frame ends at the base time
  at RT time onset + lead x period, not at the base time at the onset
  plus lead x period. With the first form, an event lands on the frame
  nearest to when its base reaches it, at any rate.
- **Tweens run in base time,** like GSAP's timeScale on a parent
  timeline. At rate 1/2 a 200 ms tween takes 400 ms of RT. This is also
  the only rule that keeps "a tween is a track". A fade that must take
  200 ms of RT goes on the trial base, which has no rate in the script
  API: a rate there scales every wait and duration of a trial, which in
  psychophysics is a confound.
- **The residual stays base ns.** It is exact, and it is defined on a
  paused base. At rate num/den the RT lateness is about residual x den /
  num.
- **The report is ordered by when the base reaches each event,** not by
  onset - residual. At rate 1 the two are equal. At other rates,
  onset - residual orders by lateness in
  base ns. Example: base A at 1/2 has an event 4 ms of base time late
  (8 ms of RT), and base B at 1 has one 6 ms late. By onset - residual,
  B's comes first; by RT time, A's does. The comparator reads the event's
  base, so it needs no storage. A paused base keeps onset - residual.

### Arithmetic

    bt(t) = anchor_bt + floor((t - anchor_rt) * num / den)
    rt(T) = anchor_rt + ceil((T - anchor_bt) * den / num)

**The two are exact inverses on "reached".** For integers t and T,
bt(t) >= T holds exactly when t >= rt(T). The proof: T - anchor_bt and
t - anchor_rt are integers, so the floor and the ceiling can each be
removed from one side of the inequality. Three things follow:
- Every rule that asks "has the base reached T" gives the same answer in
  RT and in base time: the window, peek, next_due and the report's order.
- Peek's bounds, `bt(from_rt - 1) < time <= bt(to_rt - 1)`, are right
  at every rate.
- Quantization at a rate is the rate-1 rule applied to rt(T). An event
  lands on the first frame with onset + lead x period >= rt(T).

**Floor, not truncation.** bt is monotone only with the floor. C99's `/`
truncates toward zero, which at rate 1/2 maps t - anchor_rt = -1 and +1
both to 0. So the code moves the quotient down by one for a negative
remainder. Times before the anchor occur whenever rt is in the future.

**No overflow.** The difference d = t - anchor_rt is split as
d = q den + r with 0 <= r < den, so
bt = anchor_bt + q num + floor(r num / den):
- r num < 2^62 for every rate.
- q is held to (2^63 - 1 - 2^31) / num, stored per base, so q num and the
  sum cannot overflow.
- Past that bound, the result is more than 2^63 - 2^32 from 0, so with
  anchor_bt below 2^62 the base time is out of range anyway.
- The bound is not 2^62 / num: anchor_bt can bring a product beyond 2^62
  back into range. A bound of 2^62 / num refused 658 of 200,000 random
  base times that are in range.

The inverse splits by num in the same way.

**A clamp has a record.** A base time at or past +-2^62 becomes +-2^62.
Two examples: rate 1000/1 held for 53 days, or an anchor near the limit.
No event time equals +-2^62, so every event still fires or waits as the
exact time says. The rule is that a timing library never clamps a time
without a record, so:
- `ytl_clamped()` counts the evaluates and pauses that met one.
- `ytl_base_time()`, `ytl_rt_time()` and `ytl_window()` return false
  for such a time.
- `ytl_rate()` refuses a running base whose time at rt is out of range.
- `ytl_next_due()` gives 2^62 for an event that a slow base reaches only
  past 2^62 RT ns, a time no clock reaches.

The rate-1 path uses the same checked add: the plain sum
anchor_bt + (t - anchor_rt) can overflow with an anchor near the limit.

**No drift.** Each time is computed from the anchor, so a rate held for
10 hours is within 1 ns of the exact rational time, the same as after
1 s. A change re-anchors at bt(rt) and takes one floor, so after n
changes the base is behind the exact time by less than n + 1 ns, and
never ahead. A run of 1000 changes measures this in thousandths of a ns.
A carry field would make it exact. It was not added: a change is a user
action, and 1000 of them cost under 1 us.

**Replay is exact.** The rate fields (num, den, the bounds, the anchor and
"now") are set only by open, rate, anchor, skip, pause and resume, from
integer arguments, by +, -, *, / and % with no overflow. C99 defines `/`
and `%` for negative operands, so the floor correction gives one result
on every conforming compiler.

### Where the change point goes

Pass the predicted onset of the next frame to evaluate. The other choices
are defined too:
- **rt from the last onset to the next:** the base time at each onset
  stays monotone. A window can still end behind the reach. With lead 0.5
  and rt at the last onset, that happens when the rate drops by more than
  3 times. Then nothing un-fires, and late events wait for the window.
- **rt before the last onset:** this places the change in the past. If the
  rate dropped, the next onset's base time can be before the last one's.
  Tracks step back for that frame, and events do not un-fire.
- **rt after the next onset:** the new mapping is extrapolated back to the
  next onset, as it is for an anchor or a resume with rt in the future.

A simulation sweeps the change point. It uses 500 and 1000 Hz, lead 0.5 and
never-early, and five rate pairs: 1 to 1/2, 1/2 to 3, 1001/1000 to
999/1000, 1 to 1/10, and 7/3 to 1. It covers 40 change points from frame
K-1's onset to frame K+1's, including the onsets, the window ends and a
ns either side. All 208,000 events land where the reference puts them.

### ytl_window

```c
bool ytl_window(const ytl_timeline* tl, int base, const ytl_frame* f, int64_t* end);
```

This call gives the base time that frame f's window reaches: the base
time at RT f->onset + lead x period, or the frozen time on a paused base.
The evaluate calls the same function, and the lead in ns is one
expression, so the call cannot disagree with the evaluate. It has two
users:
- The script scheduler (rig_spec.md 6.1) resumes a wait on frame f when
  the target is at or before `end`. With lead 0.5 that is the frame
  nearest to the target, the frame where an event at the same time lands.
- ysp/video.h computes its due frame from `end`. A lead in RT ns added
  to a movie time is correct only at rate 1.

The call does not return the base time at the onset (ytl_base_time
gives it) or the reach (a scheduler entry is not an event).

### What ysp/video.h reads

ysp/video.h reads the movie base's rate with `ytl_get_rate()`, takes its
due frame from `ytl_window()`'s end, and gets the RT time of a loop wrap
and of a record's due time from `ytl_rt_time()`. So a movie follows the
base's rate with no rate arithmetic of its own. [video.md](video.md#base-rates)
gives what ysp/video.h does at a rate other than 1.

### The base record

The base record is 104 bytes (`sizeof`, gcc 12.2, x86-64, the Linux
desktop, 2026-12-22). Every field that an evaluate of a rate-1 base
reads or writes is in the first 64 bytes, including a `scaled` flag at
offset 58. num, den and the quotient bounds follow at offset 64 and are
read only on a scaled base; the prune horizon (offset 88) and its
`pruned` flag (offset 96) close the record. The rate fields add 24 bytes
to the record and 192 bytes to the handle. The bases array starts at
offset 48 in the handle, which the caller allocates with 8-byte
alignment, so even a 64-byte record can cross a cache line. The field
order is what the header controls. It did not measure as a factor: a
build with the rate fields first was within the spread of the hot-first
build ([Base-rate conversions](#base-rate-conversions)).

## Sequences

A sequence is the C authoring builder that rig_spec.md 4.5.1 drafted: a
cursor on a base, calls in the order a trial plays, and the same trial as
a table of ops. The goal is C that is about as short as a GSAP timeline,
with the timeline's timing unchanged.

| GSAP | C |
|---|---|
| `const tl = gsap.timeline()` | `ytl_seq q = ytl_seq_on(&tl, TRIAL);` |
| `.set(fix, {visible: 1})` | `ytl_on(&q, FIX);` |
| `"+=0.5"` | `ytl_wait(&q, YRT_MS(500));` |
| `"<"` (with the previous) | the default: `ytl_to` does not move the cursor |
| `.to(g, {...}, "<")` | `ytl_to(&q, CONTRAST, &(ytl_tween_desc){...});` |
| `.to(g, {...})` (after the previous) | `ytl_then(&q, CONTRAST, &(ytl_tween_desc){...});` |
| `.call(fn, args)` | `ytl_mark(&q, code, (uint64_t)(uintptr_t)fn);` |
| `.addLabel("x")`, `"x+=0.2"` | `int64_t x = q.t;`, then `ytl_at(&q, x + YRT_MS(200));` |
| `stagger: 0.02` | `ytl_on_n(&q, dots, 50, YRT_MS(20));` |
| `keyframes: [...]` | `ytl_keyframes(&q, ch, values, offsets, n, ease);` |
| `tl.restart()` | `ytl_anchor(&tl, TRIAL, onset, 0);`, which replays the tweens |
| `tl.kill()` | `ytl_seq_cancel(&q);` |

### Why a sequence is not a series of tweens

A sequence that lowers each `ytl_to` to `ytl_tween()` has two problems:
- **The draft trial loses its first ramp.** It posts both CONTRAST tweens
  at build time, and a channel holds one waiting tween: "a second tween
  before the first has started replaces it". GSAP's timeline holds any
  number of tweens per target. A script does not have this problem,
  because it posts each tween at its `now()`, just in time.
- **A re-run does not replay the tweens.** "A rewind does not undo a
  takeover", so a trial re-run by an anchor at 0 fires its events again
  but keeps the last tween on the channel.

The rules below also settle these points of the draft:
- Two drafts used the name `ytl_trigger`: the builder call and a
  constructor in rig_spec.md 6.1.
- `ytl_set` read like `ytl_set_track`.
- There were two arenas, one in the handle and one in the player.
- The builder was not atomic but `ytl_run` was.
- `start_set` competed with the cursor.
- `ytl_to` had no end to return for YTL_FOREVER.
- `ytl_mark` had no `user` payload for the pointer that GSAP's `.call()`
  carries.

### Sequence rules

- **One keyed track per channel per sequence.** A sequence's tweens on a
  channel become one block of keys in a key arena: a key at the start
  and at the end of each segment, with cycles and yoyo unrolled. Between
  segments the value holds: the last key before a segment gets STEP. So a
  channel takes any number of tweens. After the takeover the block is an
  ordinary keyed track, a function of base time, and a rewind replays it.
- **The block waits, then takes over, as ytl_tween() does.** The block
  uses the channel's waiting slot, so the old driver runs until the first
  start. The first segment's `from`, when not set, is the old driver's
  value at that start. With keep_velocity, the slope comes from the old
  driver too. Only the run time knows these values. The block marks
  every key whose value depends on the takeover, with a bit in
  `ytl_key.reserved_`. These are the first key, the return keys of a
  yoyo, the keys of later cycles, and later segments that start where
  such a key ends. The takeover writes the value and clears the bits. So
  a sequence of one tween gives the same values, bit for bit, as
  `ytl_tween()` with the same desc, on 400 random descs, over a moving
  track and over no track.
- **Refused in a sequence:**
  - `start_set`: the cursor is the start, and two sources for one value
    would be silent.
  - `YTL_FOREVER`: a repeat folds a whole track, not a segment. An
    endless flicker is a set_track with a repeat.
  - A tween that starts inside the channel's previous one: cutting an
    eased segment part way changes its shape, so the result would be
    neither tween.
  - keep_velocity on any tween but the channel's first in the sequence:
    its slope comes from the takeover.
- **Every key carries its tween's ease, the ends of cycles too.** The
  zero-length segments of those keys are never read. Without the ease, a
  STEP tween with cycles stops being a STEP track, and the evaluate reads
  it at the onset, not where events land.
- **Names.** The builder keeps the short verbs. The constructors of
  rig_spec.md 6.1 are not in the header, because the builder and
  designated initializers serve the same users. The call that sets a value
  is `ytl_set_value`, not `ytl_set`, which reads like `ytl_set_track`.
- **A sticky error, not atomic.** The calls before an error stay. An
  atomic builder would have to stage every event and key until a commit
  call, in storage that a short-lived sequence on the stack cannot own.
- **ytl_seq_cancel.** The storage is sorted by time, so a watermark
  cannot truncate it. Ids rise in add order, so cancel deletes the events
  of the sequence's base from the sequence's first id on, in one
  compaction pass. It then recomputes the base's channels and detaches
  the blocks that the sequence built. The manual states the two limits:
  - Events that other code added to the same base meanwhile are deleted
    too.
  - A block that already took over is removed, and its channel holds its
    value. A `ytl_tween()` that waits on the channel stays.
- **ytl_run is all or none.** It checks the whole table first. On an
  error it changes nothing: the handle, the storage and the arena keep
  their bytes.
- **ytl_check_ops checks binding by a rule, not a table.** It checks an
  op against the first earlier op that names its channel, or against the
  channel's state. A table per channel would need YTL_MAX_CHANNELS bytes
  on the stack (up to 64 KB) or a write in a const call. The rule costs
  O(n^2) compares, once, when a pack loads.

### The key arena

- **Where:** `desc.keys` and `desc.key_capacity`, the caller's storage, as
  `desc.events` is. The default is none: the handle is already about
  68 KB, and
  an inline arena would grow every handle for callers who never use a
  sequence.
- **Layout:** a curve and a key are both 16 bytes, so curves go in key
  slots. They are copied in and out with memcpy, never read through a key.
  Each block has a header slot (its counts and its channel), then its keys,
  then its curve slots. A channel stores an offset into the arena, not a
  pointer.
- **Compaction:** a block is live when its channel's track or waiting
  block is at its offset. So compaction is one pass with no table, and
  the offsets move with the blocks. A replaced block is garbage until a
  call needs its room. `ytl_clear()` does not compact: the next call that
  needs room compacts anyway, and no test could see a difference.
- **Full:** a call that does not fit after a compaction is YTL_ERR_FULL
  and adds nothing. A track is never cut short.
- **Growth:** a block at the top of the arena grows in place. Another
  block is copied to the top. So `ytl_check_ops` asks for room for the
  table's blocks plus one copy of the largest block. The check is
  conservative by at most one block: for the draft trial, the builder
  needs 5 slots and the check asks for 10.
- **Evaluate** never compacts and never allocates.

### A sequence from a frame's onset, and the end mark

A response adds the trial's end from the frame that saw it. In
`examples/`, 22 of the 26 `ytl_base_time()` calls only put a new
sequence's cursor at the frame's onset: `ytl_seq_on()`, then
`ytl_base_time(&tl, TRIAL, f.onset, &bt)`, then `ytl_at(&q, bt)`, with a
variable that each caller sets to 0 first. And 20 programs scanned the
fired events for their end mark with the same `if`
([examples_findings.md](examples_findings.md), F26 and F28). Two calls
replace these idioms:

```c
ytl_seq q = ytl_seq_at(&tl, TRIAL, f.onset);        /* the three calls */

if (ytl_find_mark(fired, n, END_OF_TRIAL) >= 0) { ... }
/* in place of:
for (i = 0; i < n; i++)
    if (fired[i].kind == YTL_MARK && fired[i].code == END_OF_TRIAL) { ... } */
```


- **An RT time, not a frame.** `ytl_seq_at(tl, base, rt_ns)` takes the
  time the caller already has (`f.onset`); a `ysp/screen.h` frame would
  tie this header to another one. The cursor is what `ytl_base_time()`
  gives at that time: at any rate, and the frozen time of a paused base.
- **Not `ytl_seq_now()`.** "Now" is the base time of the last evaluate.
  A response is handled before this frame's evaluate, so "now" is one
  frame behind the onset the response belongs to.
- **A base with no time there is an error.** `ytl_base_time()` answers
  false for a stopped base or a time out of range and leaves the caller's
  variable as it was: 0 in every example, so the sequence goes to the
  trial's start with no error. `ytl_seq_at()` sets `q.err` to
  `YTL_ERR_ARG` with `err_call` -1, as `ytl_seq_on()` does for a bad
  base, and the sequence adds nothing. `ytl_base_time()` still leaves
  `*out` unset on false (examples_findings.md, B9): it is in the shared
  table, and a caller that wants the time still needs the variable.
- **`ytl_find_mark()` returns the first match, or -1.** As
  `yrsp_set_landing()` finds the first ONSET. `n` is at most the array's
  size: `min(ytl_evaluate()'s return, cap)`. A loop that also does other
  work per event (8 of the 20 sites: a cue's landing, a trigger code)
  keeps its loop.
- **Not in the shared table, and not bound.** Neither call is in
  `bindings/share/ysp_timeline_api.h`. Python and MEX do not bind them: a
  script there builds its sequences with the binding's own calls.

## Targets

A channel tween writes into the value array, and the caller copies each
value into a stimulus field on every frame with a binding table
(`ygfx_apply(binds, n, ytl_values(&tl))`). GSAP, anime.js and Motion
write into the target object itself. A target is the same for C: a tween
that writes into a field of the caller, a `float`, `float[2..4]` or
`int32_t`.

| GSAP | C |
|---|---|
| `gsap.to(dot, {x: 300, duration: 0.5, ease: "power2.out"})` | `ytl_tween_to(&q, &dot.x, 300.0f, YRT_MS(500), YTL_EASE_CUBIC_OUT);` |
| `gsap.from(dot, {opacity: 0, duration: 0.2})` | `ytl_tween_from(&q, &dot.opacity, 0.0f, YRT_MS(200), 0);` |
| `gsap.fromTo(dot, {x: 0}, {x: 300})` | `ytl_tween_from_to(&q, &dot.x, 0.0f, 300.0f, dur, ease);` |
| `tl.set(fix, {visible: 0}, 0.5)` | `ytl_at(&q, YRT_MS(500)); ytl_tween_set(&q, &fix.visible, 0.0f);` |
| `gsap.to(g, {color: ..., repeat: 3, yoyo: true, delay: 0.1, onComplete: f})` | `ytl_anim a = { 0 };` fields, then `ytl_animate(&q, &a);` |
| `gsap.to(dots, {y: 40, stagger: 0.05})` | `a.stagger_ns = YRT_MS(50); ytl_animate_n(&q, &a, sizeof dots[0], n);` |
| `"<"`, `">"`, `"+=0.2"` | `ytl_at(&q, q.prev_start)`, `ytl_at(&q, q.prev_end)`, `ytl_wait(&q, YRT_MS(200))` |
| `.addLabel("x")`, `"x+=0.2"` | `int64_t x = q.t;`, `ytl_at(&q, x + YRT_MS(200))` |
| `gsap.killTweensOf(dot)` | `ytl_kill(&tl, &dot.x);` |
| `overwrite: true` | `a.overwrite = YTL_OVERWRITE_ALL;` |

### The target model

- **A target is a field.** It has an address, a type (`YTL_F32` or
  `YTL_I32`) and 1 to 4 components. One target per address. A target is
  bound to one base, as a channel is.
- **The latest start drives the field.** A target's tweens are sorted by
  (start, id). At base time t, the tween with the latest (start, id) of
  those that have started drives the field. This is the rule of an
  event-driven channel ("the latest (time, id) wins"). So the field is a
  function of base time and of the set of tweens, and a rewind, a skip or
  a seek gives the same values as continuous play.
- **The start value is the takeover's.** When a tween has no `from`, its
  `from` is the value the field has at its start: the earlier tween's
  value at that base time, or, for the first tween, the field's own value
  before the timeline wrote it (the rest value, read once). This is the
  takeover rule of `ytl_tween()`. The value is computed at the first
  evaluate that reaches the start, and kept. GSAP also records the start
  values at the first render.
- **Writes.** Before the first tween starts, the evaluate does not write
  the field, so the caller can set it. Two exceptions: a first tween with
  `immediate` (the default of `from` and `fromTo`, GSAP's immediateRender)
  shows its `from`; and after a rewind to a time before the first start,
  the field shows its rest value again. From the first write on, every
  evaluate writes the field until its tweens are killed or their base is
  cleared.
- **Frame placement is the core's.** A STEP tween (a set included) is read
  at the end of the frame's lead window, so it lands on the frame where
  an event at the same time lands. Other tweens are read at the predicted
  onset. All writes are in one pass at the end of `ytl_evaluate()`.
- **Callbacks are events.** `on_start` and `on_complete` add an event of
  kind `YTL_CALL_START` or `YTL_CALL_COMPLETE` at the start and at the end.
  The evaluate calls the functions after it writes every field, in the
  order in which the events fired.
- **Pools sized at open.** `desc.targets` and `desc.tweens` are arrays of
  the caller, as `desc.events` is. A call that does not fit returns
  `YTL_ERR_FULL`, writes the message and adds nothing.

### Target rules

- **The calls take a sequence, not the timeline.** A tween needs a base
  and a start. The sequence holds both, and also the labels, the
  positions, the sticky error and the cancel. GSAP's `gsap.to()` is a
  tween on the global timeline at "now": `ytl_seq_now(&tl, base)`.
  Rejected: a base argument on every call, which adds an argument and has
  no positions. Rejected: a default base in the handle, which is hidden
  state.
- **New names.** `ytl_to()` is the sequence's channel tween, and C has no
  overloads. The target calls are `ytl_tween_to()`, `ytl_tween_from()`,
  `ytl_tween_from_to()`, `ytl_tween_set()`, and `ytl_animate()` with a
  desc. Rejected: renaming the sequence's channel calls.
- **Overwrite: the latest start wins, and the earlier tween stays.** This
  is a GSAP timeline with `overwrite: false`, where the child that starts
  later renders last. The earlier tween still drives the field before the
  later start, so a re-anchored trial replays both. Rejected: GSAP's
  `"auto"`, which kills the overlapping earlier tween at the first render.
  A rewind could not bring it back. `YTL_OVERWRITE_ALL` kills the other
  tweens of the field at the call (GSAP's `overwrite: true`). It is for a
  script that retargets a field on a base that is never cleared: without
  it, the overwritten tweens fill the pool. Then the new tween starts from
  the field's value at its start, which is the last value written.
  `ytl_prune()` also frees the overwritten tweens, after the base has
  passed them ("Prune frees overridden tweens").
- **The timeline owns a field until a kill.** GSAP stops writing a field
  when its tween completes. Here the evaluate writes it until the
  target's tweens are killed or their base is cleared. The reason: the
  start value of a later tween comes from the earlier tween, not from the
  field. A write by the caller between the two would show on the screen
  and then be lost at the next start, with no sign. With ownership the
  next frame overwrites the caller's write, which a test or a look at the
  screen shows at once. The cost is one write per target per frame:
  about 5 ns for a field whose tweens have ended
  ([Target cost](#target-cost)).
- **The rest value is read once.** It is the field's value before the
  first write of the target. A target whose tweens are all killed is
  freed, and the next tween on the field reads the field again. So a
  trial that clears its base starts from the values the caller set.
- **Callbacks are events, called after the pass.** As events, they land on
  the frame nearest to their time, a skip passes over them, a rewind
  makes them due again, and the storage records where they landed. They
  are called after every field is written, so a callback sees the frame's
  values. It can post or kill tweens; these take effect at the next
  evaluate. `ytl_evaluate()` from a callback is `YTL_ERR_ORDER`.
  Rejected: calls inside the pass, where a callback that posts or kills a
  tween changes the lists the pass walks. Rejected: a scan of the tweens
  on every frame to find due callbacks, which costs per tween per frame
  and repeats the event rules. The cost of the choice: each callback uses
  an event of the storage.
- **Keep the value array and `ygfx_apply()`.** Channels have users that
  targets do not serve: event-driven channels with the (time, id)
  recompute, sampled and repeating tracks (a 10-minute tracking target, a
  flicker), and the contiguous array for a uniform upload, a log and a
  designer's preview. 18 example programs use them. Targets serve what a
  channel does badly: a channel needs a number, a binding row and a copy
  per frame, and it holds one waiting tween. So neither subsumes the
  other. Rejected: a field pointer on a channel (`ytl_bind`), which is
  `ygfx_bind.field` again. Do not drive one field both ways: the binding
  runs after the evaluate and wins.
- **The same arithmetic as `ytl_tween()`.** A target tween and a channel
  tween with the same desc give the same bits. So the yoyo rule stays one
  rule in the header ("Yoyo plays the forward leg backward"), and a test
  can compare the two paths.
- **The cost is a channel's.** A target costs about 8 ns per frame, the
  same as a channel tween and its binding copy (7.4 to 8.5 ns). So
  targets replace the copy at no cost; they do not make the frame faster
  ([Target cost](#target-cost)).
- **No op-table form.** An op table is data for a pack, and a pack
  cannot hold a pointer.
- **Layout.** A target is 40 bytes and a tween 128 bytes, the fields that
  the evaluate reads in the first 64. Targets stay dense (a freed one
  takes the last one's place), so the pass reads one contiguous array.

### A set leaves a record

A set changes a field on the frame where an event at the same time
lands. So that the storage answers "what changed on the screen, and
when" with no MARK beside each set, each set adds an event of kind
`YTL_TARGET_SET` at its start: code is the tween's id, value is `to[0]`,
user is the field's address. A STEP tween is read at the end of the lead
window, where events land, so the record's frame is the frame that showed
the set. In 900 cases of a set against a SET event at the same time, at
three leads, the record's frame is the SET event's frame in all.

A set is a STEP tween of duration 0 without `to_current`, so
`ytl_animate()` with those fields records too. The record is a tween's
event, like a callback's: a kill, a cancel and an overwrite delete it, a
rewind fires it again, a skip skips it, and the pool check counts it.

**Starts and ends of tweens do not log.** A tween with a duration is read
at the onset. Its first frame is the first onset at or after its start,
and the caller's flip log already has that onset. A record would land by
the event rule, up to the lead (half a frame) early, and so could name the
frame before the first frame that shows the tween. Also, a record at each
start and end would put two events per tween in the storage, which a
script that retargets every frame must then prune. `on_start` and
`on_complete` give these events when a study needs them.

### Prune frees overridden tweens

The latest started tween drives a field, and the earlier tweens stay, so
that a rewind can bring them back. On a base that is never cleared (a
script on the RT base), they fill the pool. `ytl_prune()` frees them, as
`YTL_OVERWRITE_ALL` does at the call.

The rule, per field: L is the last tween in (start, id) order that has
started by the base's latest evaluated onset and has its start values. L
or a later tween drives the field at every time from L's start on, and no
later tween reads a tween before L for its start value. So the tweens
before L are needed only by a rewind before L's start. The prune frees
them, except:

- a tween with a callback or record event that has not fired yet: a long
  tween's `on_complete`, or a late `on_start`;
- a tween whose callback is queued or running in this evaluate (a prune
  called from a callback).

Its fired events are deleted with the base's other fired events.

**The horizon.** The prune already deleted every fired event up to the
base's reach (the furthest window end evaluated). So a rewind before the
reach cannot replay the events, and the prune declares that past closed.
The horizon is reach + 1: from there on, a rewind or a seek replays the
targets bit for bit. Before it, a target shows what its remaining tweens
give, as a channel recomputes from the events that remain.
`ytl_horizon()` gives the time, the latest over the base's prunes, so a
player can keep its seeks inside the window. A clear ends it.

Rejected:

- **A refusal of a seek before the horizon.** `ytl_anchor()` and
  `ytl_skip()` have always accepted any time, and a pruned base has always
  recomputed from what remains. A refusal would break callers for a case
  the query lets them avoid.
- **A window argument on `ytl_prune()`.** The prune deletes every event up
  to the reach already, so the reach is the window that the caller
  declared. A second number could only disagree with it.
- **L as the last started tween, resolved or not.** A tween posted after
  the last evaluate at "now" has started but has no start value yet. It
  reads the tween before it at the next evaluate, so that tween must stay.

A script on the RT base that retargets a field every frame, sets another
every 5th frame and prunes every 8th frame, between its posts and the
evaluate, runs 100,000 frames (28 minutes at 60 Hz) in a pool of 16
tweens and 64 events: no call fails, at most 12 tweens are live, and
every frame shows the same bits as with `YTL_OVERWRITE_ALL`. Without the
prune the pool is full at frame 13.

## Trigger channels

The player needs a trigger to name its output
([experiment_format.md](experiment_format.md) 1.4, G1). A definition
with two output roles (an EEG amplifier and a second marker line) must
say in an op table which role fires, and the fired event must tell the
frame loop where to send the code.

Decisions:

- **The op's `ch` is the trigger channel.** `ytl_op` already has `ch`, and
  a TRIGGER did not read it. The event's `target` was free for a TRIGGER
  ("the caller's"). So the builder copies `ch` to `target`, and the report
  carries it unchanged: `yscr_trigger(&scr, e.target, e.code)`. No new op
  kind and no new field.
- **A trigger channel is not a timeline channel.** It indexes the caller's
  outputs (`yscr_trigger()`'s channel, a role), so it drives no value, binds
  nothing and has no bound at `desc.n_channels`. A tween and a trigger can
  use the same number. Its range is 0 to `INT32_MAX`. The player checks it
  against its own roles.
- **Channel 0 by default.** `ytl_trigger(&q, code)` and
  `YTL_TRIGGER(code)` give 0. The forms with a channel are
  `ytl_trigger_ch(&q, ch, code)` and `YTL_TRIGGER_CH(ch, code)`. C has no
  default arguments, so a second name is the cost of not breaking the
  callers of the first.
- **A negative channel is refused on every path.** The sequence calls,
  `ytl_run()`, `ytl_check_ops()` and `ytl_add()` return `YTL_ERR_ARG`
  for a TRIGGER with a negative channel, with the message, and
  `ytl_add_n()` adds none of the batch. So the table's `min` is a bound
  the check enforces, and a frame loop that indexes its outputs with a
  fired TRIGGER's `target` needs no check for a negative value. The check
  is in the one function that checks every event, so `ytl_trigger_ch()`
  gives the same error, call index and message through `ytl_add()`.
- **No upper bound below `INT32_MAX`.** A trigger channel indexes the
  caller's outputs, and the timeline does not know how many there are
  (`yscr_trigger()` has 8, a player maps roles to several devices). The
  op table's row has `max` `INT32_MAX`, and the player checks a channel
  against its own roles. A bound here would be a second, wrong copy of
  the player's.
- **The other reported-only kinds keep any target.** A MARK's and a user
  kind's `target` are the caller's.

The readers of a TRIGGER's `target` take a channel of 0 or more:
`yds_event_from_timeline()` (ysp/dataset.h) copies `target` to
`control` and reads no sign; ysp/response.h reads `target` of ONSET
events only; ysp/screen.h, ysp/video.h and ysp/device.h read no
timeline event's target.

## Parameter tables

rig_spec.md principle 8 asks for a table of every parameter a designer
sets. For the timeline, that is the fields of an op table (4.5.1, "The
same sequence as data"), which a definition's `events` and `after` steps
lower to (experiment_format.md 2.5), and the plain fields of `ytl_desc`.

The row is the shared row of the parameter tables (`name`, `type`,
`min`, `max`, `def`, `unit`, `doc`, and `values`, the names and numbers
of an enum), so the tables read alike. Three choices:

- **`ytl_op_params(kind, &n)`, not one flat table.** A kind reads a subset
  of `ytl_op`: WAIT reads `t_ns` only, TRIGGER `ch` and `code`. A flat
  table would need a kind mask in every row, a field the shared shape does
  not have. Per-kind tables give the loader its key check directly ("is
  this key a row of this kind?") and give the designer one panel per kind.
  TO and THEN share a table, and so do ON and OFF, and WAIT and AT have
  the same field with two docs.
- **The list of kinds is a row, not a second struct.** `YTL_OP_NONE` (0)
  gives one row, `op`, of type `enum` with values
  `none=0,on=1,...,periodic=10`. So the kinds' names and
  numbers come from the same row shape as every other enum (the ease's
  values), and a loader parses one format. The names are the C suffixes
  in lower case (`set_value`), not the definition's step keys (`set`):
  the mapping from a step to an op is the player's (one step can give
  several ops), and the shared rule keeps names the same in every header.
- **`def` is the value in use for a zero field, not another spelling of
  zero.** `tween.cycles` 0 plays once, so `def` is 1; `lead` 0 is half a
  frame, so `def` is 0.5. The field at 0 and at `def` give the same bytes,
  and for these two the value in use (the tween's end, `ytl_lead()`)
  equals `def`.

What is not a row: a tween's `start_ns` and `start_set` (a sequence
refuses `start_set`, and `start_ns` is unused without it), the desc's
pointers, and targets (`ytl_anim`), which have no op form because a
pack's table cannot hold an address.

Bounds are inclusive and are the checks of `ytl_check_ops()` and
`ytl_open()`, field by field. Three details:

- A time's bound is 2^62 - 512, the largest double below 2^62. 2^62 - 1
  rounds to 2^62 as a double, which the check refuses, so that bound
  would lie. The 511 ns below 2^62 pass the check and are outside the
  table.
- `lead` is [0, 1) in the table. `YTL_LEAD_NONE` (-1) is a sentinel
  outside it, named in the row's doc.
- A rule that joins fields (a tween's end below 2^62, LOG with a positive
  `from`, a channel below `desc.n_channels`, `keep_velocity` only on a
  channel's first tween) is in the row's doc, not in `min` and `max`.

## Periodic segments

A frequency tag is a square or a sine on a stimulus field for seconds to
minutes ([frequency_tagging_design.md](frequency_tagging_design.md),
1.9). An op table of tweens cannot hold one: `YTL_TO` unrolls its cycles
into keys (13,500 keys for 10 minutes at 7.5 Hz), and `YTL_FOREVER` is
refused in a sequence. A display with sub-frames (a PROPixx's QUAD4X or
QUAD12X) needs the value at each slot. Without `ytl_value_at()`, that
takes the caller's own copy of the track, `ytl_base_time()`,
`ytl_sample()` and half a slot added by hand for a STEP track. A
periodic segment and `ytl_value_at()` cover both.

```c
ytl_seq q = ytl_seq_on(&tl, TRIAL);
ytl_periodic(&q, GATE, &(ytl_periodic_desc){ .slot_ns = T_est / n, .slots = 12 * n,
                                             .wave = YTL_WAVE_SQUARE, .lo = 0, .hi = 1 });
ytl_wait(&q, YRT_S(10));
ytl_to(&q, GATE, &(ytl_tween_desc){ .to = 0, .ease = YTL_EASE_STEP });   /* untag */

/* each input frame, on the vblank grid */
int64_t g = rt0 + (f.vblank - vb0) * T_est;
ytl_evaluate(&tl, &(ytl_frame){ g, T_est, f.index }, fired, cap);
for (k = 0; k < n; k++) {
    ytl_frame s = { g + slot_offset[k], T_est / n, 0 };
    ytl_value_at(&tl, GATE, &s, &v[k]);
}
```

### Periodic segment rules

- **A segment in the block, not a record track.** The design doc's B3
  puts the keys in the channel record. A sequence already writes each
  channel's keys as one block in the arena, and a record track beside
  the block would be a second driver with its own takeover. So a
  periodic segment is part of the block: 2 keys (its start and its end)
  and one cycle in the block's curve slots (5 for a square, 6 for a
  sine), whatever its length. The evaluate folds base time into the
  cycle with a private ease, as a repeat track does. Time-locked, the
  values equal a repeat track with the same keys bit for bit
  (`ytl_sample()`).
- **Open is allowed, FOREVER is not.** A tween's cycles are unrolled
  into keys, so a forever tween has no end and no size, and the
  sequence refuses it. A segment is not unrolled, so `cycles` 0 is
  open: it runs until the channel's next tween, keyframes or periodic
  segment in the same sequence starts, and that segment closes it
  there and takes the wave's value at its start as its `from`. An
  untag is a STEP `ytl_to()` at the cursor.
- **The first key takes over.** A block that starts with a periodic
  segment waits and takes over at its start, as a block of tweens does.
  Its leading STEP key takes the old driver's value there, so a rewind
  to before the start shows that value, not the wave. Without the key a
  rewind shows the wave before the tag.
- **Frame-locked folds in slots.** `slots` and `slot_ns` (a double, the
  caller's measured slot) give the period as slots x slot_ns, not
  rounded to ns. A period rounded to whole ns is up to 0.5 ns a cycle
  off the slot grid; at QUAD12X an 80 Hz square (12,499,999.5 ns) moves
  an edge past the STEP read point (half a slot) in about 694,000
  cycles, 2.4 hours. The double fold reads the right slot after 10^8
  slots of 694,444.2499 ns. A
  finite frame-locked segment ends at cycles x slots x slot_ns rounded
  once, on the grid.
- **The header does not know the display.** The caller gives slot_ns.
  Which frequencies a display shows exactly (N = R / f whole, a square's
  N >= 2, a sine below R / 2, a square's phase in whole slots) is the
  loader's check (the design doc's 1.8). The header takes any slots >=
  2 and rounds a square's hi time and phase to whole slots, so each edge
  is on a slot onset and the STEP read rule puts it on that slot.
- **The grid, not the predicted onset.** Reads at predicted onsets slip
  one slot when the slot estimate's error times the elapsed time reaches
  half a slot: 58 s at 6 ppm and 8.5 s at 41 ppm at QUAD12X (the
  gfx_tagging example; frequency_tagging_design.md gives the ppm). The
  fix needs no header change: read at rt0 + (vblank - vblank0) x T plus
  the slot's offset. SLOTS, "THE
  GRID", states it for `ytl_evaluate()` and `ytl_value_at()` alike; a
  dropped frame keeps the phase because the vblank count moves on.
- **`hz` is base time.** `ytl_periodic_resolve()` gives 1e9 / (slots x
  slot_ns): the frequency on the grid. The display shows slots / N of
  its real slot, which differs by the estimate's error, so the data
  file carries the frequency measured from the flip records, with `hz`
  beside it.
- **`ytl_value_at()` is the evaluate's read, const.** The slot's
  `ytl_frame` carries its onset and its period (the slot); a STEP track
  is read at onset + lead x slot period, another at the onset. A waiting
  tween or block that the slot reaches gives its takeover value,
  computed and not written. An event channel keeps the value of the last
  evaluate: events land per evaluated frame, and a slot value that
  differs from the storage's record would be wrong data.
- **The limit.** A frame's window reaches lead x T past its onset, a
  slot's only lead x T / n, so the evaluate can take over a STEP block
  whose start is after the first slots' onsets. Those slots then show
  the block's value before its start: the old driver's value at the
  start, or the first tween's `from`. That is exact for a tag whose
  channel holds its value until the tag starts. A case is a `from_set`
  STEP tween promoted by an earlier, wider window. SLOTS, "THE LIMIT",
  documents it.
- **Curve slots are counted.** A block's curve slot index is 16 bits, so
  a sequence with more than 65,535 curve slots (BEZIER keys, periodic
  segments) fails with `YTL_ERR_FULL`.
- **The yoyo range check divides.** `start + 2 x duration` can overflow
  before the compare, so the check of `ytl_tween()` and the sequence
  tweens divides.
- **The op carries the desc.** `ytl_op` is 144 bytes with the periodic
  desc in it, and the op enum has `periodic` (10). `ytl_timeline`,
  `ytl_frame` and `ytl_event` do not carry it.
- **The cost does not show on other channels.** The new ease codes are
  one unsigned compare in the dispatch: a keyed evaluate of 256 channels
  measured 803.4 ns with periodic segments in the header and 802.7 ns
  without. A slot read costs 15.5 ns for a square and 31 ns for a sine,
  so 8 tagged sine channels at QUAD12X cost 12 x 8 x 31 ns = 3 us a frame
  ([Periodic segments cost](#periodic-segments-cost)).

## Names, messages and close

The header follows the repository conventions (README.md, Conventions):

- **A time field that the caller writes ends in `_ns`.** These are
  `ytl_event.time_ns`, `ytl_key.time_ns`, `ytl_track.t0_ns` and
  `period_ns`, `ytl_tween_desc.duration_ns`, `start_ns` and `delay_ns`,
  and `ytl_op.t_ns`. A double such as `.duration = 0.2` would truncate to
  0 ns; with the suffix, the name says the unit. The fields of `ytl_frame`
  keep their names, because a frame is a copy of a flip record (`onset`,
  `period`, `index`), and those names are the screen's. So do the landing
  fields that only the header writes (`onset`, `residual`). The header
  has no time macros of its own: it defines the `YRT_*` macros of
  ysp/rt.h under the same guard.
- **Each failing call writes the message.** Each call that returns a
  `YTL_ERR_*` code writes it, and so does a sequence call that sets
  `q.err`. The message names the call, or the sequence call's index. The
  write is an `snprintf` on the failure path only, so a call that
  succeeds does one more compare. This cost was not measured.
  `ytl_peek()`, `ytl_clamped()` and `ytl_check_ops()` take a non-const
  handle, because a failure writes into it. A query that returns `bool`
  writes nothing, because false is an answer there.
- **`ytl_close()`.** The handle owns nothing, so close only marks it
  closed. Every open has a close. After a close, a call returns
  `YTL_ERR_CLOSED`.

## Frame cost and loads

Displays at 360 Hz and 500 Hz are on sale, so the header must not assume
60 Hz. Nothing in it does: the period is an argument, and times are whole
nanoseconds. The cost of one evaluate does not depend on the rate. The
budget does: 2 ms at 500 Hz, 1 ms at 1000 Hz. Run
`timeline_bench <refresh_hz>` to measure a rate. On the laptop the movie
workload (10,000 annotations, 32 keyed channels) had a p99 of 0.5 to
0.65 us in one run at each of 60, 500 and 1000 Hz, 0.06% of the 1 ms
budget at 1000 Hz ([Refresh rate](#refresh-rate)), and up to 1.6 us over
three runs at 60 Hz ([Frame cost](#frame-cost)). The rare slow frames
come from the machine, not the header
([Slow single frames](#slow-single-frames)).

A shuffled load is quadratic, because each add moves the tail of the
array: 23 to 37 ms for 10,000 events, against 0.14 to 0.46 ms sorted
([Loads](#loads)). Sort the table before you load it. The pack tool sorts
it.

## Bindings

`ysp-timeline` (`import ysp.timeline`) and the MEX `ysp_timeline`
bind this header for a PsychoPy or Psychtoolbox experiment that draws
its own stimuli. The reference is in
[bindings/python/ysp_timeline/README.md](../bindings/python/ysp_timeline/README.md)
and [bindings/mex/README.md](../bindings/mex/README.md#ysp_timeline).

What is bound: the time bases (anchor, pause, resume, stop, skip, rate and
the queries), events (add, remove, prune, clear, the record, peek), tracks
(keys with Bezier eases, samples, repeats), channel tweens, sequences with
every builder call, op tables (`run`, `check_ops`), and target tweens (to,
from, fromTo, set, animate with stagger, overwrite and callbacks, kill).
`evaluate()` returns the events that fired with their landing records.

### Binding rules

- **The binding owns the fields.** A target tween writes C memory, and a
  Python attribute or a MATLAB variable has no fixed address. So the
  binding allocates the field slots at open, 4 words each, and a `Field`
  (or a MEX field index) names one. The frame loop reads them as one
  float32 view (`field_values`) or a 4 x slots matrix, or one at a time.
  The Python Timeline keeps every Field alive until `free()` or
  `close()`. A slot freed when its Field object dies would lose the
  tweens of a trial built in a function when the function returns.
- **Times are seconds,** rounded to the nearest ns at the call, and a
  negative or NaN time is refused (docs/bindings.md). A record gives the
  exact ns beside the seconds. A replay gets the same ns from the same
  seconds; a time past 2^23 s (97 days of a clock that counts from boot)
  does not hold every ns as a double, so pass the logged `onset_ns / 1e9`
  only below that.
- **`YTL_MAX_CHANNELS` is 1024** in both builds, not 256: a Python
  experiment with a channel per dot or grid element needs more. The handle
  grows to about 270 KB; an evaluate scans only `n_channels`.
- **The report is never cut.** The binding gives `ytl_evaluate()` a report
  buffer as large as the event storage, allocated at open, so every fired
  event comes back and a frame with none allocates nothing in Python.
- **Callbacks.** Python takes a callable (called with no arguments after
  the frame's fields are written) or `True` (the event only). MEX takes a
  logical only: the event in the report serves the frame loop, and a call
  into the interpreter from inside the evaluate would cost more than the
  frame's work. An exception in a Python callback is raised after the
  evaluate, with the frame already in the record.
- **`bind(obj, attr, source)`** sets a Python attribute from a channel or
  a field after each evaluate. It stays because it costs little: 18 ns per
  attribute at 1000, against 30 ns for `tolist()` and the same loop in
  Python (below). With
  PsychoPy, whose attribute setters run Python code, the setter dominates
  either way.
- Channels and fields are 0-based in Python and 1-based in MEX
  (bindings/mex/ysp_mex_util.h). A base keeps its number in both, and so
  does a trigger channel, which names an output of the caller.

### A view owns what it shows

`values` and `field_values` are views of bytearrays that hold the handle
and the field slots, never resized. So a view the caller keeps after
`close()` or after the Timeline is gone reads the last values, and a
write through it lands in memory no tween reads. A view made with
`PyMemoryView_FromMemory()` over memory the Timeline frees would read and
write freed heap after the Timeline is gone. A buffer protocol on the
Timeline would be cleaner, but `Py_bf_getbuffer` is in the Limited API
only from 3.11, and the wheel is cp310-abi3. The owned views cost
nothing measurable ([The bindings' cost](#the-bindings-cost)).

### Periodic segments in the bindings

`Seq.periodic(ch, **options)` and MEX `'periodic'`, the op
`(Op.PERIODIC, ch, {options})` and `{'periodic', ch, name, value, ...}`,
`Timeline.value_at(ch, onset, period)` and MEX `'value_at'`, and
`periodic_info(**options)` (MEX `'periodic_info'`) for
`ytl_periodic_resolve()`. The `slot` option is seconds and stays a
double down to the desc's `slot_ns`: rounded to whole ns it would bring
back the drift that the slot fold removes. Python has a `Wave` enum; MEX
takes `'square'` and `'sine'`. ysp-vis requires
`ysp-timeline>=0.9,<0.10`, because the shared table refuses another
minor version.

### Not bound

The bindings do not bind `ytl_sample()`, which does not validate its track, so a bad
track reads out of bounds (a spare timeline gives the same values with the
checks); the parameter tables, which serve a player's loader and a
designer; a negative wait or stagger (refused as negative times; use
`at(t - dt)` or reverse the field list); a Python object as a mark's
payload (`user` is a 64-bit integer, as in C).

### Shared with other modules

`ysp-timeline` and the MEX `ysp_timeline` export a C table
(`ysp.timeline._C_API`, `ysp_timeline_api_table()`) with the frame-time
functions, so `ysp-vis` drives a movie's clock and a frame loop from a
timeline built here, with one copy of the implementation
([bindings.md](bindings.md#sharing-one-implementation-across-modules)).
While another module holds a timeline, `close` raises `BusyError`
(`ysp_timeline:busy`). Through the Python table `ytl_evaluate` is the
binding's evaluate: tween callbacks run and `bind()` targets are written.
A MEX timeline handle is a number from `0x544C * 2^32 + 1` up.

### Enums

Each set has one spelling per binding ([bindings.md](bindings.md), "One way: enums").
One table in
[ysp_timeline_bind.h](../bindings/python/ysp_timeline/ysp_timeline_bind.h)
gives the names to both. No other module takes these sets, so
`ysp.timeline` owns them.

- Python: each set is a class of `ysp.timeline`. `IntEnum`: `Ease`
  (`LINEAR`, `STEP`, `COSINE`, `QUAD_IN`, `QUAD_OUT`, `LOG`, `BEZIER`,
  `QUAD_IN_OUT`, `CUBIC_IN`, `CUBIC_OUT`, `CUBIC_IN_OUT`), `Interp`
  (`LINEAR`, `STEP`, `CUBIC`), `Kind` (`MARK` to `TARGET_SET`), `Op`
  (`ON`, `OFF`, `SET_VALUE`, `TRIGGER`, `MARK`, `WAIT`, `AT`, `TO`,
  `THEN`, `PERIODIC`), `Wave` (`SQUARE`, `SINE`), `ErrorCode` (`OK` to `NOT_FOUND`, for `Seq.error`). `IntFlag`:
  `EventFlag` (`FIRED`, `LATE`, `SKIPPED`). An argument takes a member of
  its class only; a string, a bare int or `None` gives `TypeError`. Leave
  an argument out for its default. The wheel ships the stub
  `ysp-stubs/timeline.pyi`, and every method has a text signature.
- MEX: an ease, an interp, an op and a header kind are lower-case names,
  in any case. A number gives `ysp_timeline:arg`. The cursor's `err` is a
  name. `'constants'` has `Ease`, `Kind` and `EventFlag`, the sets of the
  numeric arrays (the record's `kind` and `flags`, the ease column of a
  keys matrix).
- Ease names are the header's, one per curve: the name states the
  formula. GSAP's names (`"power1.in"`, `"sine.inOut"`, ...) are a table
  in the Python README, not aliases, because an alias is a second name
  for one member.
- A Bezier ease is given as its curve only, `(x1, y1, x2, y2)` or
  `[x1 y1 x2 y2]`. `Ease.BEZIER` alone (MEX `'bezier'`) has no curve and
  is refused. MEX has no `'curve'` tween option: it would be a second
  spelling of the same curve.
- An event's `kind` and `flags` stay numbers in both bindings: the
  record is a numeric array. The MEX record has no `kind_name` field.
- A user kind (16 to 255) is `Kind.USER` or `Kind.user(n)`, 16 + n, in
  Python and `'user'` or `'user+n'` in MEX (docs/bindings.md,
  "Caller-reserved ranges"). An int is not a second spelling of it, and
  there is no constant `KIND_USER`. `Kind(e.kind)` gives an event's
  member: `Kind(200)` is `Kind.user(184)`.
- Not accepted, because each is a second spelling: flat constants
  (`EASE_*`, `INTERP_*`, `ONSET`, `EV_*`, `FOREVER`, ...); `ease=None`
  (leave it out); GSAP and `"power2.out"` style strings; `"forever"`
  (`cycles` takes `math.inf` or `Inf`; an op table takes a count only, as
  the header); `lead="none"` (`LEAD_NONE`, or -1 in MEX); `overwrite`
  strings (a bool); MEX numbers for an enum; the op name `'set'` (the op
  is `'set_value'`, the member's name). The sequence method and MEX
  command `set` keep their names.
- Kept as numbers: `BASE_RT`, `ALL_BASES`, `MAX_BASES`, `MAX_CHANNELS`
  and `LEAD_NONE`, which are values, not sets. The enums are not in
  `_C_API` or the MEX share table.

## Decisions

Options that a measurement chose, kept or reversed. "Laptop" and "Linux
desktop" are the machines in the introduction. "Computed" and
"Simulated" results come from a reference model or a simulated frame
grid and do not depend on the machine. The linked section has the method
and the full table. The rules of each topic section hold the choices made
without a measurement.

### Decisions: frames and tracks

| Option | Measured | Decision |
|---|---|---|
| The default lead: the first frame at or after the event ("never early") or the nearest frame | Simulated frame grid, 60 Hz, +-2 us onset noise: never early put about 12% of frame-aligned changes a frame late; the nearest frame put none on the wrong frame ([STEP reads](#step-reads)) | Lead 0.5 is the default; `YTL_LEAD_NONE` keeps never early. See "The default lead is half a frame" |
| A STEP track read at the onset or at the end of the lead window | Simulated, 10 minutes at 60 to 600 Hz, onsets rounded to ns: 3000 wrong frames at every rate read at the onset, 0 at the window end; +-2 and +-20 us noise: 0 at lead 0.5 ([STEP reads](#step-reads)) | Read at the end of the lead window, like an event. See "STEP tracks are quantized like events" |
| A sampled track's step in whole ns or an integer rate | Computed, 5 Hz sum of sines, CUBIC at 120 samples/s: 6.44e-5 of the peak with a whole-ns step, 7.34e-6 with an integer rate ([Sampled tracks](#sampled-tracks)) | An integer rate. See "The sample rate is an integer, not a step in ns" |
| A cubic table's end: the end sample repeated, or a sample extrapolated in a line | Computed, set B at 120 samples/s, first and last segment: 5.55e-5 of the peak repeated, 1.73e-5 extrapolated; interior 7.3e-6 | Extrapolated (v_-1 = 2 v_0 - v_1). See "The ends of a cubic table" |
| The table to recommend: LINEAR or CUBIC, and its rate | Computed, two 10-minute sums of seven sines, 60 to 1000 samples/s: CUBIC at 120/s within 1.0e-6 and 7.4e-6 of the peak; LINEAR needs about 8 times the rate for the same error ([Sampled tracks](#sampled-tracks)) | CUBIC at 120 samples/s or more. See "How fine a table must be" |
| A tween that replaces the track at the call, or one that waits and takes over | Simulated, a dot retargeted from 10 to 15 units/s at 500 Hz: replace at the call 1 repeated position and a 15.0 /s velocity step; takeover 0 and 5.0 /s; with `keep_velocity` 0 and 0.10 /s ([The takeover's velocity step](#the-takeovers-velocity-step)) | The takeover, with `keep_velocity` as an option. See "The takeover" |
| A due waiting tween when a later one is posted: replaced, or it takes over; or a separate call that stops a channel | Simulated (`ysp_player --sim`, 60 Hz), a 100 px/s tween stopped at a state's exit, the next state's tween 0.1 s later. Replaced: 18.3 px at the exit, 28.3 px before the second tween, then back to 18.3 px. Takes over: 18.3 px on every frame until the second tween | It takes over. A stop call would add an API and a second rule for a state that the takeover already describes. See "The takeover" |
| A yoyo's return leg: the reverse ease, or private ease codes that read the forward leg at the mirrored time | Computed, every non-STEP ease at 1 ms steps over two cycles: the reverse ease is within 1 float ulp of the mirror (on BEZIER). Laptop, 2026-10-12, 1000 yoyo target fields: 7.95 against 7.94 ns per field (gcc), 10.71 against 10.73 ns (MSVC), the current build against an older one that also had no set records, no prune of overridden tweens and one curve per channel; inside the 2 ns spread between runs ([Yoyo cost](#yoyo-cost)) | The reverse ease; the private codes would add a compare to every keyed channel on every frame. See "Yoyo plays the forward leg backward" |

### Decisions: base rates

| Option | Measured | Decision |
|---|---|---|
| The rate-1 fast path in the base-time conversion | 7 bases at rate 1: 93 to 109 ns per evaluate without it, 37 to 40 ns with it (laptop: MSVC 19.44, MinGW gcc 16.1, WSL gcc 11.4; minimum over interleaved runs; [Base-rate conversions](#base-rate-conversions)) | Kept |
| The rate-1 conversion out of line | About 3 ns more per base per frame than inline (MSVC 48.5, MinGW 56.5 ns at 7 bases; laptop) | Inline; `__forceinline` on MSVC |
| The rate fields first in the base record | 41 to 50 ns against 37 to 40 ns at 7 bases, within the spread (laptop, three compilers) | Hot fields first, in the first 64 bytes. See "The base record" |
| The checked add of the base-time sum | About 1.7 ns per running base per frame on MSVC; not measurable on gcc (laptop) | Kept: a time past 2^62 is a recorded clamp, not an overflow. See "Arithmetic" |
| The quotient bound: 2^62 / num, or (2^63 - 1 - 2^31) / num | Computed, 200,000 random cases of the mapping: 2^62 / num refused 658 base times that anchor_bt brings back into range | (2^63 - 1 - 2^31) / num. See "Arithmetic" |
| A carry field that makes a chain of rate changes exact | Computed: n changes leave the base less than n + 1 ns behind the exact time, never ahead; 1000 changes cost under 1 us (machine not recorded) | No carry field: a change is a user action. See "Arithmetic" |

### Decisions: sequences and targets

| Option | Measured | Decision |
|---|---|---|
| An arena block's curves passed as a new argument, or looked up per key, or a direct path for tracks not in the arena | 32 keyed channels of 256 keys: the curve slots as a new argument 21 to 28% slower than before sequences (302, 527, 246 ns per evaluate on MSVC 19.44, MinGW gcc 16.1, WSL gcc 11.4; laptop); the kept form 226, 399, 208 ns; the direct path 260, 499, 202 ns ([Sequence sampling](#sequence-sampling)) | Curve slots follow the keys, and `curves` NULL means "after the keys"; the direct path deleted |
| Every ease through `ytl__shape`'s switch | 256 LINEAR keyed channels: 6% slower (MinGW gcc 16.1), 8% slower (MSVC); laptop ([Ease dispatch](#ease-dispatch)) | The first seven eases keep their own inline cases |
| Target tweens that write the caller's field, against a channel tween and a binding copy (`ygfx_apply()`) | Laptop, 1000 fields, ns per field per frame: targets 7.95 (MSVC) and 7.54 (gcc), channels and copy 8.29 and 7.38 ([Target cost](#target-cost)) | Targets added at no cost; the value array and `ygfx_apply()` kept for the channels' other users. See "Target rules" |
| The timeline owns a field until a kill, or releases it when its tweens end | Laptop, 1000 fields whose tweens have ended: 4.85 (MSVC) and 4.59 (gcc) ns per field per frame | Ownership: a caller's write between two tweens would be lost with no sign. See "Target rules" |

### Decisions: periodic segments

| Option | Measured | Decision |
|---|---|---|
| Periodic segments in the keyed path | Keyed evaluate, 256 channels: 802.7 ns without, 803.4 ns with (Linux desktop, gcc 12.2; [Periodic segments cost](#periodic-segments-cost)) | One unsigned compare in the dispatch. See "Periodic segment rules" |
| A frame-locked period rounded to whole ns, or slots x slot_ns in double | Computed: a rounded period is up to 0.5 ns a cycle off the slot grid, and an 80 Hz square at QUAD12X (12,499,999.5 ns) moves an edge past the STEP read point in about 694,000 cycles (2.4 hours); the double fold reads the right slot after 10^8 slots of 694,444.2499 ns | slots x slot_ns in double; the bindings keep `slot` a double too. See "Periodic segment rules" |
| Slot reads at predicted onsets, or on the vblank grid | Computed from the slot estimate's error (1 to 41 ppm on Windows; frequency_tagging_design.md): reads at predicted onsets slip one slot after 58 s at 6 ppm and 8.5 s at 41 ppm at QUAD12X | The grid: rt0 + (vblank - vblank0) x T plus the slot's offset (SLOTS, "THE GRID") |

### Decisions: bindings

| Option | Measured | Decision |
|---|---|---|
| Python views made with `PyMemoryView_FromMemory()` over the Timeline's memory, or views of bytearrays the binding owns | Laptop, CPython 3.14.3, N = 1000: evaluate 7.4 us and with `tolist()` 16.7 us with owned views, against 9.3 and 20.4 us before, inside the spread between runs ([The bindings' cost](#the-bindings-cost)) | Owned views: a kept view stays valid. See "A view owns what it shows" |
| `bind(obj, attr, source)`, or `tolist()` and a `setattr` loop in Python | Laptop, CPython 3.14.3, 1000 attributes: about 18 ns per attribute with `bind()` against 30 ns for `tolist()` and the loop ([The bindings' cost](#the-bindings-cost)) | `bind()` kept |

## Measurements

Each subsection names its machine, its conditions and the date of its
runs. A date that git gives is the date of the commit that first holds
the numbers. Where a run used an older build of the header, the
subsection says what that build did differently.

### Sampled tracks

Computed with the header's lookup against the analytic signal, in runs
no later than 2026-10-05 (git dates them).

Sample placement, on the 5 Hz sum of sines below, CUBIC at 120 samples/s,
worst error away from the ends, as a fraction of the peak:

| Sample placement | Error |
|---|---|
| Step of whole ns | 6.44e-5 |
| Integer rate | 7.34e-6 |

Table rate. Two signals, each the sum of seven sines with amplitude 1/f,
10 minutes long: set A (0.1 to 2.05 Hz) is typical of visuomotor
tracking; set B (0.15 to 4.95 Hz) is a harder case. The test reads the
table at 2 million random times and compares it with the analytic
signal. The error is the worst absolute error as a fraction of the peak
(the sum of the amplitudes), away from the first and last segment.

| Table rate | Size, 10 min | Set A linear | Set A cubic | Set B linear | Set B cubic |
|---|---|---|---|---|---|
| 60/s | 0.14 MB | 4.4e-4 | 8.1e-6 | 1.3e-3 | 6.1e-5 |
| 120/s | 0.29 MB | 1.1e-4 | 1.0e-6 | 3.2e-4 | 7.4e-6 |
| 250/s | 0.60 MB | 2.5e-5 | 1.3e-7 | 7.4e-5 | 8.2e-7 |
| 500/s | 1.2 MB | 6.4e-6 | 5.9e-8 | 1.8e-5 | 1.3e-7 |
| 1000/s | 2.4 MB | 1.6e-6 | 5.5e-8 | 4.6e-6 | 5.0e-8 |

### STEP reads

Simulated frame grids, in runs no later than 2026-10-05 (git dates
them). A frame-locked 7.5 Hz square wave changes every 4 frames at 60
Hz. Each run is 10 minutes and counts the frames whose state disagrees
with the frame count.

Edges at exact rational times, onsets rounded to ns, no noise:

| Read at | Wrong frames, 60 to 600 Hz |
|---|---|
| The onset | 3000 at every rate (of 36,000 to 360,000) |
| Onset + half a period | 0 |

The header's truncated period read at the onset also gave 0. That result
is luck: every truncated edge is a fraction of a nanosecond early, so it
never falls after a rounded onset.

The header at 60 Hz, with uniform noise added to the predicted onsets.
Channel 0 is a STEP track with a repeat. Channel 1 is 9000 SET events at
the edges:

| lead | Onset noise | STEP track wrong | Events wrong |
|---|---|---|---|
| None (never early) | 0 | 0 | 0 |
| None (never early) | +-2 us | 2791 | 4399 |
| None (never early) | +-20 us | 4350 | 4518 |
| 0.5 (the default) | 0 | 0 | 0 |
| 0.5 (the default) | +-2 us | 0 | 0 |
| 0.5 (the default) | +-20 us | 0 | 0 |

### The takeover's velocity step

Simulated, in a run no later than 2026-10-05 (git dates it). A dot moves
at 10 units/s on a 500 Hz display. A script retargets it in mid-flight
to a speed of 15 units/s:

| Tween | Repeated positions | Largest step in frame-to-frame velocity |
|---|---|---|
| Replaces the track at the call | 1 | 15.0 /s (10, then 0, then 15) |
| Takeover | 0 | 5.0 /s (10, then 15: what a linear retarget asks for) |
| Takeover with `keep_velocity` | 0 | 0.10 /s |

### Frame cost

`examples/timeline/bench.c` on the laptop: gcc 11.4 at -O2 under WSL2
and MSVC 19.44 at /O2 on Windows 11. Runs no later than 2026-10-05 (git
dates them), on a build with events, tracks and rewinds, and without
skip, peek, base rates, sequences and targets. The time for one frame
includes one clock read. The display is 60 Hz. Each cell is the range
over three runs, because the values changed by up to 1.6 times from one
run to the next.

| Workload | gcc mean | gcc p99 | MSVC mean | MSVC p99 |
|---|---|---|---|---|
| Trial: 5 events, 1 keyed channel, a rewind each trial | 51-82 ns | 86-144 ns | 53-70 ns | 100 ns |
| Movie: 10,000 annotations, 32 keyed channels of 256 keys, 8 SET channels | 297-429 ns | 0.6-1.2 us | 321-527 ns | 0.7-1.6 us |
| Script: 1 add per frame on the RT base, prune every 60 frames | 60-91 ns | 84-134 ns | 57-92 ns | 100-200 ns |

On Windows the clock ticks every 100 ns, so the MSVC quantiles are
multiples of 100 ns. The worst single frame was 648 us (gcc, movie),
about 4% of a 16.7 ms frame ("Slow single frames").

One run on a later build with skip and peek, before base rates (60 Hz,
gcc 11.4, WSL2; no later than 2026-10-06, a git date): trial 51 ns,
movie 322 ns mean and 599 ns p99, script 60 ns, tracks 246 ns, inside
the ranges above. The build with base rates measured its `rate` workload
(the movie at 1001/1000) the same as `movie` within the spread
([Base-rate conversions](#base-rate-conversions)).

### Refresh rate

The same build, machine and compilers as "Frame cost". The movie
workload covers two hours at each rate, so 3.6 million frames at 500 Hz.
One run at each rate:

| Rate | Budget | Movie mean, gcc / MSVC | Movie p99, gcc / MSVC | p99 share of the budget |
|---|---|---|---|---|
| 60 Hz | 16.7 ms | 343 / 269 ns | 651 / 600 ns | 0.004% |
| 500 Hz | 2 ms | 308 / 258 ns | 606 / 500 ns | 0.03% |
| 1000 Hz | 1 ms | 277 / 260 ns | 575 / 600 ns | 0.06% |

### Slow single frames

The same build, machine and compilers as "Frame cost". The slowest movie
frame was 0.85 ms at 500 Hz (gcc) and 0.44 ms at 1000 Hz (MSVC). A
scratch program ran two identical timelines in lockstep on the same
inputs and timed each one on every frame. Work done by the header is the
same in both timelines, so a frame that the header makes slow is slow in
both. A frame made slow by the machine or the OS is slow in one only.

| 500 Hz, 3.6 million frames | Slow in A | Slow in B | Slow in both |
|---|---|---|---|
| gcc, WSL2, above 20 us | 319 | 337 | 1 |
| gcc, WSL2, above 5 us | 1006 | 1023 | 4 |
| MSVC, Windows 11, above 20 us | 200 | 191 | 2 |
| MSVC, Windows 11, above 5 us | 445 | 434 | 8 |

The slow frames are not the header's. They are more frequent in the movie
workload than in the trial workload. The movie uses about 800 KB of
memory, against a few hundred bytes for the trial. A probable cause is
that an interruption evicts that memory from the cache. This note did not
measure that cause. The benchmark's "floor" line gives the machine's own
slow frames with no header code between the clock reads.

### Loads

The same build, machine and compilers as "Frame cost".

| Load of 10,000 events | gcc | MSVC |
|---|---|---|
| Sorted, one `ytl_add_n` | 0.17-0.23 ms | 0.29-0.41 ms |
| Sorted, one `ytl_add` each | 0.14-0.22 ms | 0.32-0.46 ms |
| Shuffled, one `ytl_add` each | 23-37 ms | 23-34 ms |

### Track workload

The `tracks` workload of `timeline_bench` on the laptop, gcc 11.4 under
WSL2, in runs no later than 2026-10-05 (git dates them), on a build
before targets. It runs four kinds of track for 10 minutes: a sampled
CUBIC path at 120/s, the same length as 600,001 keys, a repeating
flicker, and four Bezier channels. It costs 310 ns mean and 521 ns p99
at 60 Hz, and 241 ns mean and 311 ns p99 at 500 Hz. The p99 is 0.016% of
a 2 ms frame.

### Base-rate conversions

The laptop, in runs no later than 2026-10-06 (git dates them). Four
builds were run with interleaved runs (A B C D, A B C D, and so on): the
build before base rates (A), the build with base rates (B), B without
the rate-1 fast path (C), and B with the rate fields first in the base
record (D).

In the full workloads of `timeline_bench`, the run-to-run spread was up
to 2 times (for example MSVC movie at 60 Hz: 594 to 1017 ns mean for A
over 5 runs), larger than any difference between the builds, in both
batches (3 and 5 interleaved runs, MSVC 19.44, MinGW gcc 16.1, WSL gcc
11.4, 60 and 500 Hz). So the decisions come from a smaller program. It
times 10^7 evaluates in one loop with only running bases and no events,
so the conversions are most of the work. Each cell is the minimum over
runs, in ns per evaluate:

| Build | Bases | MSVC | MinGW gcc | WSL gcc |
|---|---|---|---|---|
| A, before base rates | 1 at rate 1 | 11.8 | 10.0 | 11.2 |
| A, before base rates | 7 at rate 1 | 27.4 | 26.2 | 42.8 |
| B, with base rates | 1 at rate 1 | 15.5 | 11.9 | 12.9 |
| B, with base rates | 7 at rate 1 | 39.7 | 37.4 | 38.6 |
| B, with base rates | 7 at 1001/1000 | 70.6 | 62.6 | 68.2 |
| C, without the rate-1 fast path | 7 at rate 1 | 109 | 99.3 | 93.3 |
| D, with the rate fields first | 7 at rate 1 | 45.2 | 40.8 | 49.8 |

What the table shows:
- **Without the rate-1 fast path**, a base at rate 1 does the two
  divisions too: 6 to 10 ns more per base per frame.
- **An out-of-line conversion** cost about 3 ns more per base than A
  (MSVC 48.5, MinGW 56.5 ns at 7 bases). Split into an inlined rate-1
  part and an out-of-line scaled part, gcc inlines it. MSVC 19.44 at /O2
  did not inline it even with `__inline`, so the header uses
  `__forceinline` there.
- **The checked add** is what is left on MSVC, about 1.7 ns per running
  base per frame: the range check that replaces A's unchecked sum. On gcc
  it does not measure.
- **A scaled base costs about 4 to 5 ns more per frame** than a base at
  rate 1: two 64-bit divisions for each of its two conversions. Eight
  scaled bases at 500 Hz cost 0.002% of the 2 ms frame.

The `rate` workload of `timeline_bench` (the movie at 1001/1000)
measured the same as `movie` within the spread: 1058 to 1583 ns against
1064 to 1538 ns mean on MinGW, 328 to 647 against 313 to 505 ns on WSL
gcc at 500 Hz. One frame has 10,000 annotations to search and 32 keyed
channels to sample, so the conversions are lost in it.

### Sequence sampling

The laptop, through the lock, in runs no later than 2026-10-06 (git
dates them). A program times 10^6 evaluates of 32 keyed channels of 256
keys (no events, one base at rate 1). Interleaved runs, minimum of 7
rounds, in ns per evaluate:

| Variant | MSVC 19.44 | MinGW gcc 16.1 | gcc 11.4, WSL2 |
|---|---|---|---|
| Before sequences | 210 | 405 | 193 |
| First build: the arena's curve slots as a new argument, a key's curve resolved on every key | 302 | 527 | 246 |
| Curve looked up only for BEZIER and HERMITE keys | 263 | 468 | 212 |
| And the new channel fields after the earlier ones | 254 | 440 | 211 |
| And a direct path for tracks not in the arena | 260 | 499 | 202 |
| Kept: no new argument; an arena block's curve slots follow its keys, so `curves` NULL means "after the keys" | 226 | 399 | 208 |

A caller's track with a BEZIER key always has a curve table (set_track
checks it), so NULL is free to carry that meaning, and every sampling
signature is the same as before sequences. The direct path did not help
and was deleted.

The rest is at the resolution of this machine. Over 14 rounds in two
batches, the kept build was 1.8% above the build before sequences on
MinGW, 9% on MSVC and 13% on WSL gcc: under 1 ns per channel per frame.
But the build before sequences itself moved by up to 20% between batches
(392 to 474 ns on MinGW), and in the last batch the kept build was faster
than it on MinGW and MSVC. A control, the build before sequences with its
channel record padded by the 16 bytes that the sequence fields add, could
not be told apart from it either. Four BEZIER channels measured the same
in all builds within that spread. At 32 channels and 500 Hz, 24 ns is
0.001% of the 2 ms frame.

### Target cost

`examples/timeline/bench_targets.c` on the laptop, through the lock at
17% load, 2026-10-10. MSVC 19.44 /O2 (the msvc-full Release build) and
MinGW-w64 gcc 16.1 -O2. It times three paths for 0, 1, 100 and 1000
animated fields, each a float in its own 256-byte stimulus:

- **targets**: one target tween per field (`ytl_tween_to()`).
- **channels**: one channel tween per field (`ytl_tween()`), then the
  binding copy, the loop of `ygfx_apply()` for `.field` bindings with its
  check pass.
- **held**: the targets after their tweens ended. The evaluate still owns
  and writes the fields.

Every tween is CUBIC_OUT over 1000 s, so it is in progress on each frame.
A sample is 64 evaluates between two clock reads. Each cell is the median
of 400 samples, the smaller of two runs of 5 interleaved rounds, in ns
per frame:

| Fields | targets MSVC | channels MSVC | held MSVC | targets gcc | channels gcc | held gcc |
|---|---|---|---|---|---|---|
| 0 | 18.8 | 20.3 | 18.8 | 14.1 | 15.6 | 14.1 |
| 1 | 29.7 | 25.0 | 25.0 | 21.9 | 23.4 | 18.8 |
| 100 | 777 | 781 | 494 | 769 | 689 | 480 |
| 1000 | 7967 | 8314 | 4873 | 7553 | 7392 | 4609 |
| Per field, at 1000 | 7.95 | 8.29 | 4.85 | 7.54 | 7.38 | 4.59 |

The second run of each was within 8% of the first, except MSVC held
(5.8 ns per field). What the table shows:

- **A target costs about 8 ns per frame**, the same as a channel tween plus
  its binding copy (7.4 to 8.5 ns). Neither path wins on both compilers.
- **0.5 ms holds about 60,000 animated fields** (62,000 to 66,000 from the
  1000-field rows). 1000 fields cost 8 us, 0.05% of a 16.7 ms frame and
  0.4% of a 2 ms frame at 500 Hz.
- **A held field costs about 5 ns**: the pass reads the target and its
  tween and writes the field. Ownership costs this much; a release after
  the end would save it.
- **One target costs 8 to 11 ns more than an empty frame**, against 5 to
  8 ns for one channel: the pass's fixed cost.

### Ease dispatch

The laptop, through the lock, 2026-10-11. A scratch program timed 256
LINEAR keyed channels, 5 interleaved rounds, the minimum of the medians
in ns per evaluate. The build before the four new eases (QUAD_IN_OUT and
the CUBIC eases) is the baseline:

| Build | MinGW gcc 16.1 -O2 | MSVC cl /O2 (Visual Studio 18) |
|---|---|---|
| Before the four new eases | 3105 | 3461 |
| Every ease through `ytl__shape` | 3291 (+6%) | 3754 (+8%) |
| Kept: the first seven eases inline, the new eases through `ytl__shape` | 2695 | 3448 |

An earlier session at 0% load gave 1467 against 1344 (gcc) and 1636
against 1664 (MSVC) for the baseline against the kept build, and COSINE
keys within 4% both ways. The machine's speed differed between the
sessions, so only the rows of one session compare.

### Yoyo cost

The laptop, through the lock, 2026-10-12. MinGW-w64 gcc 16.1 -O2 and MSVC
cl /O2 (Visual Studio 18). Two builds, interleaved. The "older" build
applied the ease again on a yoyo's return leg, had no set records, did
not prune overridden tweens, and had a 248-byte channel record with one
curve. The "current" build has the reverse ease, set records, the prune
of overridden tweens and the 264-byte channel record with a second curve.
So a row compares the builds, not the yoyo rule alone. The per-field cost of the evaluate, with `examples/timeline/bench_targets.c`
(1000 fields, CUBIC_OUT, ns per field per frame above the empty frame),
and with a scratch copy of it whose tweens are yoyos with 1 s legs, so
that half of the frames read a return leg. Each value is from one run of
the bench (the minimum of 5 interleaved rounds' medians); the cells give
the median and the range of 5 runs in two sessions (the second at 8%
load):

| Workload | older, gcc | current, gcc | older, MSVC | current, MSVC |
|---|---|---|---|---|
| targets | 6.75 (5.73 to 7.80) | 6.98 (6.57 to 7.93) | 9.70 (8.51 to 10.40) | 8.30 (8.01 to 9.69) |
| yoyo targets | 7.94 (7.01 to 8.24) | 7.95 (6.76 to 8.96) | 10.73 (10.56 to 11.78) | 10.71 (9.36 to 11.61) |

One MSVC yoyo run of the current build measured 25.4 ns, with every
other row of the same run 2 to 3 times slower too; it is left out as a
disturbed run. The keyed path, 256 LINEAR channels (the program of "Ease
dispatch"), the smallest of 8 runs' minimum per evaluate: gcc 1238 ns
(older) against 1219 ns (current), MSVC 1566 ns against 1578 ns.

So no change is larger than the spread of one build between runs (about
2 ns per field): the four changes together, the yoyo's reverse ease (a
switch on the return leg) among them, do not show.

### Periodic segments cost

The Linux desktop, gcc 12.2 `-O2`, pinned with `taskset -c 4`, load
average 1 to 2 (other builds on the machine), 2026-12-15. Two builds:
without periodic segments, and with them.

| Case | Without | With |
|---|---|---|
| Keyed evaluate, 256 channels, median | 802.7 ns | 803.4 ns |
| `ytl_value_at()`, a periodic square, QUAD12X slots | none | 15.5 ns a call |
| `ytl_value_at()`, a periodic sine, QUAD12X slots | none | 31 ns a call |

### The bindings' cost

The laptop, through the lock (load 20% or less at the start), 2026-10-25.
The binding builds of that day: the enums of "Enums" were not yet in
them, and the frame loop measured here passes no enum. The per-frame cost
through the binding of an evaluate and a read of N values, every value a
CUBIC_OUT tween over 1000 s, so in progress on each frame.

Python: CPython 3.14.3, the abi3 wheel built by MSVC 19.51 (Visual
Studio 18), each frame timed with `perf_counter_ns` (100 ns resolution on
Windows), 20,000 frames per cell, the smallest median of 3 interleaved
rounds. These runs used views over the Timeline's memory
(`PyMemoryView_FromMemory()`):

| N | evaluate only | + `values.tolist()` | + `v[i]` per value | + `setattr` in Python | `bind()` | fields + `field_values.tolist()` | fields + `f.value` each |
|---|---|---|---|---|---|---|---|
| 0 | 0.1 | 0.2 | 0.2 | 0.3 | 0.1 | 0.2 | 0.2 |
| 10 | 0.2 | 0.3 | 0.6 | 0.6 | 0.4 | 0.6 | 0.6 |
| 100 | 0.9 | 1.6 | 4.0 | 4.2 | 3.1 | 5.5 | 4.5 |
| 1000 | 9.3 | 20.4 | 42.0 | 39.7 | 27.5 | 57.3 | 42.9 |

Median us per frame. The p99 of the 1000 rows is 31 to 215 us, the
worst `fields_tolist` (it reads all 4 words of every slot). The same
bench with owned views (the build of "A view owns what it shows"), same
conditions and day: N = 1000, evaluate 7.4 us and with `tolist()` 16.7
us, inside the spread between runs.

MEX: the mean per frame over blocks of 100 frames (Octave's `tic` and
`toc` on Windows step in 0.5 ms, too coarse for one frame), the median
block of 100, the smallest of 3 rounds; `values` asks for the value row
only, `+ events` also for the event struct, `fields` for the 4 x slots
matrix too:

| N | MATLAB R2023a values | + events | fields | Octave 10.1 values | + events | fields |
|---|---|---|---|---|---|---|
| 0 | 1.0 | 1.9 | 2.0 | 10.8 | 23.2 | 25.1 |
| 10 | 1.0 | 2.0 | 2.3 | 10.8 | 23.6 | 23.4 |
| 100 | 1.9 | 2.7 | 3.6 | 11.2 | 23.5 | 26.1 |
| 1000 | 9.5 | 10.5 | 15.3 | 17.7 | 31.0 | 33.7 |

What the tables show:

- **1000 values cost 9.5 to 34 us a frame**, at most 0.2% of a 16.7 ms
  frame and 1.7% of a 2 ms frame at 500 Hz, on every path but the
  per-value loops in Python (40 to 57 us). At 10 or 100 values the
  binding costs under 5 us in Python and MATLAB.
- The C evaluate is most of the 1000-value cost in Python and MATLAB: 9.3
  us, the 8 ns per tween of "Target cost". Reading the view with
  `tolist()` adds 11 us; a Python loop over the values adds 30 us.
- Octave's MEX call costs about 11 us, and an output struct (the events,
  even with none) about 12 us more. In Octave, ask for the events output
  only on the frames that need it, or use `'events'` after the trial.

### Platform runs

Pass or fail, no timing, on 2026-10-06 on a build without targets: emcc
6.0.10 under node (the compile check and the test), gcc 13.3 under WSL2
(the test at -O2 and under ASan and UBSan), and gcc 13.3 and clang 18.1
in an Ubuntu 24.04 container (the CI jobs). All passed.

## Limits and open items

- Periodic segments: no light. The values match the formula at every
  slot; no photodiode run measured a tag on a display or a PROPixx, and
  no GPU time at QUAD12X was measured with `ytl_periodic()` and
  `ytl_value_at()`. The exactness check (N whole, a square's N >= 2 and
  phase in whole slots, a sine below R / 2) is the player's loader's, not
  built. The periodic tests ran on the Linux desktop; on Windows and
  macOS only CI runs them. `examples/gfx/tagging.c` uses the calls (the
  design doc's 2.5 and 1.12).
- Parameter tables: the names are the C fields. The map from a
  definition's step keys to ops and rows (`set` to `set_value`, `wait_s`
  to WAIT's `t_ns`, a role to a trigger channel) is the player's, and
  nothing checks it yet. The tables do not list a target tween's fields,
  a track (`ytl_track`) or a key (`ytl_key`): none is a step.
- No target form of the op tables: a pack cannot hold an address.
- No snapshot format. The storage is the record. A resume after a crash
  adds the events again and anchors again.
- One timeline is for one display. A second display that flips on its own
  grid needs its own timeline or its own evaluate.
- Not run on a big-endian machine. On macOS only CI runs the tests.
- The cost of a skip is not timed. It is one write per skipped event.
- A base rate's change is exact to under 1 ns per change, not exactly
  rational (see "Arithmetic").
