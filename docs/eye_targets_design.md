# Animated eye-tracker targets: design

Status: proposal, 2026-12-15. Step 1 of section 7 is built:
`ysp/eye.h` v0.6.0 has `yeye_cal_shown()`, `YEYE_REC_CAL_TARGET` and
the webcam's drift check ([eye.md](eye.md), "Decisions" and "Decisions:
the webcam"). Where the build departs from sections 3.1 to 3.3 and 3.6,
a note there says so; the header and eye.md win. The rest is not built.
It answers
"what is the path to animated targets and target sequences for eye
trackers", from the C headers to the player and the experiment format.
The basis: `ysp/eye.h` v0.5.1 ([eye.md](eye.md)), `ysp/timeline.h`
v0.8.2 ([timeline.md](timeline.md)), the player 0.18.0
([player.md](player.md)) and format version 2
([experiment_format.md](experiment_format.md)). The designer's UI is out
of scope: this page says only what the format and the player need.

No tracker and no camera were attached. Each claim about a device below
comes from the code, the vendor's documents or the fakes, and section 8
lists what a device run must check.

## Summary

- **Most of it exists in C.** `ysp/eye.h` does calibration without
  drawing: the frame loop polls `yeye_cal_poll()` and draws the target.
  A C program animates that target with `ysp/timeline.h` and draws it
  with `ysp/gfx.h` today (section 2).
- **eye.h needs three small additions:** a call that gives the
  procedure the flip onset of a target's first frame
  (`yeye_cal_shown()`), a log record per target, and a drift check on the
  webcam. A fourth, a calibration along a moving target, is for the
  webcam and the mouse only, and it waits for a camera run (section 3).
- **The player calibrates nothing today.** Recommended: named eye
  procedures in the definition, a timeline leaf that runs one, a node key
  for per-trial drift checks, and an operator key. A procedure's target
  is an ordinary template with built-in variables `$target_x` and
  `$target_y`, so its animation uses the steps, eases and stimuli that
  trials already use (section 4).
- **Data.** A frame trace that can name stimulus properties records
  the target's position at each flip onset. With `streams/<role>.csv`
  on the same clock, analysis compares gaze with the target at each
  frame. The same addition covers pursuit and saccade-sequence trials
  (section 5).
- These are new keys, so they are format version 3 (D12).

## 1. What "animated target" means

### 1.1 Five kinds

| Kind | What moves | What the tracker does with it |
|---|---|---|
| A. Attractor | The target's look at a fixed point: it shrinks, pulses, spins or plays a sound | Nothing different. The tracker takes the gaze at the point, as for a static target |
| B. Glide | The target travels from the last point to the next, then stops | Nothing different, if the capture starts after the target arrives |
| C. Path calibration | The target moves the whole time; every sample on the path is a calibration row | Needs a fit that takes samples along a path, with the target's position at each sample's time |
| D. Drift check | One target, kinds A or B | One offset, as today |
| E. Trial sequences | Pursuit (ramps, sums of sines), saccade sequences (jumps) | None: the tracker records, and analysis compares gaze with the target |

Kinds A, B and D are drawing only. The tracker sees a fixed target, so
every backend whose targets the caller draws (EyeLink, the webcam, the
mouse) can use them. Kind C needs
the backend's fit to change. Kind E needs no calibration change, only a
record of where the target was at each frame.

### 1.2 Per backend

| Backend | A, B (fixed points, animated look) | C (path) | D (drift check) | Who places the targets |
|---|---|---|---|---|
| EyeLink | Yes. The caller draws at `c.x`, `c.y`; the tracker reports each new point through `eyelink_target_check()` | No. libeyelink_core's calibration takes fixed points only. Raw pupil and CR data in the EDF allow an offline fit of one's own; that is analysis, not ysp | Yes (`eyelink_driftcorr_start()`) | The tracker: `calibration_type` (HV5, HV9, HV13) or custom points (`generate_default_targets = NO`, `calibration_targets`), sent with `yeye_command()` |
| Pupil Core | No. Pupil Capture draws its own screen markers on its own window; `c.visible` stays false | Not through eye.h. Capture's own choreographies decide; a single-marker choreography with a marker that ysp draws and moves might work (not verified, section 8) | No (`YEYE_ERR_NA`) | Capture |
| Neon | No calibration (`YEYE_ERR_NA`); the Companion app has an offset correction | No | No | None |
| Webcam | Yes. 13 targets (calibration), 9 (validation); `cam.settle_ns` (1 s) and `cam.capture_ns` (0.5 s) per target | Possible. The ridge fit takes one row per camera frame. A frame placed by its capture time could take the target's position at that time | Not yet (`YEYE_ERR_NA`); an offset after the ridge map is a small addition | eye.h's grids |
| Mouse | Yes. 9 targets; the caller accepts each | Possible, as a test bed: the offset model takes the mean of gaze minus target | Yes | eye.h's grid |

Two facts limit kind B on the webcam and on EyeLink:

- **Webcam.** The capture window of a target starts `settle_ns` after
  the reader advanced to it. The reader does not know when the frame
  showed it, or when an animation ends. A glide or shrink that lasts
  longer than `settle_ns` puts frames of a moving or shrinking target in
  the capture. Today the caller can only lengthen `settle_ns`.
  `yeye_cal_accept()` can start a capture earlier, never later.
- **EyeLink.** With automatic pacing on the tracker
  (`enable_automatic_calibration`, `automatic_calibration_pacing`), the
  tracker accepts a stable fixation by its own rule. Whether a glide or
  a shrink delays or confuses that rule is not known (section 8). With
  manual acceptance, the caller decides when to accept, and it needs the
  target's onset to do so.

### 1.3 Kind E: sequences in trials

A pursuit or saccade task is a trial, not a calibration. The format
already has what moves the target:

| Motion | Format today | Lowers to |
|---|---|---|
| A jump (saccade target) | `{"set": "dot", "props": {"x": ..., "y": ...}}` | `YTL_SET_VALUE` |
| A step-ramp (Rashbass) | `set`, then `{"to": "dot", "props": {"x": ...}, "duration_s": d, "ease": "linear"}` | `YTL_TO` |
| A circle or a sum of sines | version 2 `moving_target` with `stimulus` | `ysig` `sines` (up to 64 components) |
| A path from data (a recorded trajectory) | None | `ytl_track` with `samples` exists in C; the format has no key for it |

What is missing is the record. `events.csv` has a `set` row with the
jump's frame and onset, but `yds_event_from_timeline()` copies no value,
so the row does not say where the target went. A version 2 frame trace
records a `moving_target` control at each flip onset, but a trace cannot
name a stimulus property, so a `to` or `set` path goes unrecorded.
Section 5 adds that.

## 2. What a C program writes today

The frame loop polls the procedure, starts an animation at each new
target, draws, and accepts. The sketch below adds what the loop needs
for good timing: the first frame that drew a target, and that frame's
onset from its flip record. The one proposed call is marked.

```c
/* Sketch, not compiled. TGT: a timeline base for the target's animation.
 * ring, dot: ygfx_shape() discs with place YGFX_TOP_LEFT, so x, y are the
 * tracker's display pixels (desc.screen_w, screen_h set). */
yeye_cal c;
yeye_cal_poll(&eye, &c);
if (c.visible && c.target_seq != drawn_seq) {        /* a new target */
    drawn_seq = c.target_seq;
    first_frame = f.index;                           /* this frame draws it first */
    onset = 0;                                       /* known when its record comes */
    ytl_clear(&tl, TGT);
    ytl_anchor(&tl, TGT, f.onset, 0);                /* target time 0 = this frame */
    ytl_seq s = ytl_seq_on(&tl, TGT);
    ytl_tween_set(&s, &ring.x, from_x);              /* glide from the last point */
    ytl_tween_set(&s, &ring.y, from_y);
    ytl_tween_set(&s, &ring.w, 30.0f);
    ytl_tween_set(&s, &ring.h, 30.0f);
    ytl_tween_to(&s, &ring.x, c.x, YRT_MS(250), YTL_EASE_CUBIC_IN_OUT);
    ytl_tween_to(&s, &ring.y, c.y, YRT_MS(250), YTL_EASE_CUBIC_IN_OUT);
    ytl_at(&s, YRT_MS(250));                         /* then shrink, 30 to 8 px */
    ytl_tween_to(&s, &ring.w, 8.0f, YRT_MS(600), YTL_EASE_CUBIC_OUT);
    ytl_tween_to(&s, &ring.h, 8.0f, YRT_MS(600), YTL_EASE_CUBIC_OUT);
    from_x = c.x;
    from_y = c.y;
}
for (int i = 0; i < f.n_done; i++)                   /* flip records that came */
    if (f.done[i].index == first_frame && f.done[i].onset != 0) {
        onset = f.done[i].onset;
        log_target(drawn_seq, first_frame, onset, c.x, c.y);   /* the caller's data */
        yeye_cal_shown(&eye, drawn_seq, onset);      /* PROPOSED, section 3.1 */
    }
ytl_frame tf = { f.onset, f.period, f.index };
ytl_event fired[4];
(void)ytl_evaluate(&tl, &tf, fired, 4);              /* writes ring.x, .y, .w, .h */
dot.x = ring.x;
dot.y = ring.y;
ring.visible = dot.visible = c.visible ? 1.0f : 0.0f;
/* A timed accept (EyeLink, manual): 0.25 s glide + 0.6 s shrink + 0.2 s
 * hold after the target's onset, not after the poll that saw it. */
if (c.state == YEYE_CAL_TARGET && onset != 0 && accepted != drawn_seq &&
    f.onset >= onset + YRT_MS(1050)) {
    accepted = drawn_seq;
    yeye_cal_accept(&eye);
}
```

`examples/eye/mouse_gaze.c` is the working base: it polls, draws a ring
at `c.x`, `c.y` and accepts on a fixation test. It keys the test on the
frame loop's `now`, not on the target's onset.

What the sketch costs per frame: one `yeye_cal_poll()` (a lock and a copy
of the 292-byte `yeye_cal`), one `ytl_evaluate()` of four tweens, and a scan
of at most `YSCR_MAX_DONE` (16) records. Not measured; the player's
phase durations will show it (section 4.4).

## 3. What eye.h lacks

### 3.1 The target's onset: `yeye_cal_shown()`

```c
YEYE_API int yeye_cal_shown(yeye_tracker* e, uint32_t target_seq, int64_t onset_ns);
```

The caller says when the first frame that drew target `target_seq`
appeared, from that frame's flip record. It queues like
`yeye_cal_accept()` and returns at once. A call for a target that is not
the current one is ignored.

Built (v0.6.0), with these changes: a call for a target that
`yeye_cal_poll()` does not show returns `YEYE_ERR_STATE`; the reader
checks again and ignores, with a TEXT record, a call whose target moved
on, a second onset, an onset before the target appeared and one more
than 1 s ahead. The webcam moves the window only while it has taken no
frame and no accept started it (`YEYE_TGT_MOVED`, else `YEYE_TGT_KEPT`).

Why: eye.h knows when its reader advanced, not when the display showed
the target. The difference is the reader's publication (up to one
`poll_ns`, 0.5 ms), the frame loop's next poll, and the flip: about one
to two frame periods at 60 Hz (17 to 33 ms) in the usual case. More when
a frame drops. For a static target with a 1 s settle the error is small.
For a short settle, an animated target, a path, or a timed accept, it is
not.

What each backend does with it:

| Backend | Effect |
|---|---|
| Webcam | The current target's capture starts at `onset_ns + settle_ns` in place of the reader's time plus `settle_ns`. With no call, today's rule holds. The flip record comes about two frames after the flip, well before the end of any settle longer than 50 ms |
| Mouse | The record only |
| EyeLink | The record only. The tracker does not take a display time. A message to the EDF is possible, but whether a message during setup reaches the file is not known (section 8) |
| Core, Neon | `YEYE_ERR_NA` |

### 3.2 A record per target

Today a CAL record is written only at RESULT and at the end. Proposed: a
`YEYE_REC_CAL_TARGET` record (kind 41) at each target change, from the
reader: `target_seq`, the target in the tracker's units and through
`desc.map`, the reader's time. A second record at `yeye_cal_shown()` with
the onset. A ring log then shows the whole procedure without the caller's
data.

Built (v0.6.0) as one record per target, not two: it is written when the
target ended and its frames are in (the webcam's frames arrive after
their capture times), and it holds the onset, the capture window, the
position through `desc.map`, `target_seq`, the frames taken, flags and
the procedure. The record's time is the write time; the reader's time of
the target change is not stored (the 40-byte payload is full). A queue
of 16 targets waits for frames; when it is full the oldest is written
with `YEYE_TGT_PARTIAL`.

### 3.3 Webcam drift check

`YEYE_CAL_DRIFT` on the webcam: one target at the given point, the same
settle and capture, the offset as the mean gaze minus the target, kept on
`yeye_cal_accept()` and added after the ridge map. The mouse backend
already does this, so the code and the test shape exist.

Built (v0.6.0). The offset added is the target minus the mean gaze (the
sign that moves the gaze onto the target). The check needs a kept
calibration (`YEYE_ERR_STATE` before), replaces the last offset, and a
kept calibration clears it. No degree threshold: result -1 only when no
frame had gaze.

### 3.4 Path calibration (webcam, mouse)

```c
#define YEYE_CAL_PATH 4    /* proposed: calibrate along the caller's path */
YEYE_API int yeye_cal_target(yeye_tracker* e, int64_t onset_ns, float x, float y);
```

`yeye_cal_start(e, YEYE_CAL_PATH, 0, 0)` starts a procedure with no
targets of its own: the state is TARGET and `c.visible` is false. The
caller draws its own path (any `ytl_track`, sampled or keyed) and feeds
each frame's flip onset and the target's position with
`yeye_cal_target()`. `yeye_cal_accept()` ends the path; the backend fits
and goes to RESULT. A validation after it uses the fixed 9-point grid,
so its numbers compare with the 13-point calibration's.

The webcam's rule: a camera frame whose capture time `t` falls inside the
fed span gets the target at `t - lag_ns`, linear between the two onsets
around it. A gap longer than two frame periods (a drop) holds the last
position. Frames before `skip_ns` from the first onset are left out.

- Linear, not sample-and-hold: the display holds each frame, but the
  eye follows the apparent smooth motion. Which one predicts the gaze
  better is for the camera run to say.
- `lag_ns` and `skip_ns`: pursuit starts late at motion onset and has
  gain below 1 at high speeds. Knobs in `yeye_cam_desc`, with defaults
  from a camera run, not guessed.
- Memory: rows are made when each frame's embedding arrives, so the
  point ring needs only the pipeline's latency (256 points cover 0.5 s at
  500 Hz). No allocation per frame.
- The mouse backend implements the same procedure with its offset
  model. That gives CI a test of the feed, the lag and the drop rule with
  a scripted pointer.
- EyeLink, Core and Neon: `YEYE_ERR_NA`.

Keep it only if it measures better. The 13-point procedure follows
saccade.js, so it compares with saccade.js's published results; a path
procedure does not. If a camera run shows no gain in validation error or
in time to calibrate, delete it.

### 3.5 What eye.h does not get

- **Drawing, target styles, sounds.** The caller draws (devices_spec 13).
  A style in eye.h would be a second, smaller gfx.
- **Paths inside eye.h.** A backend-made path reported through
  `c.x`, `c.y` is sampled at poll time, not at the frame's onset. At
  10 deg/s and 60 Hz that is up to 0.17 deg per frame of error, and the
  path's shape would be fixed by the header. The caller owns the path
  (3.4).
- **Custom point lists for the webcam.** Not until a definition asks for
  one. EyeLink takes them as commands already.

### 3.6 The version

A new function in the bindings' tables and a new record kind: a minor
bump, `ysp/eye.h` v0.6.0, and the Python binding's `pyproject.toml`
(CLAUDE.md, "Changing a header"). No struct changes layout, except a
`yeye_cam_desc` that gains `lag_ns` and `skip_ns` for 3.4.

Built: `yeye_tracker` grows (the reader's target state), and the
backend table gains `cal_shown` and `cal_target`. No public desc or
result struct changed. `ysp-eye` 0.6.0, MEX `ysp_eye` 2.3.0.

## 4. The player and the format

### 4.1 Where a procedure runs

| Place | Form | Why |
|---|---|---|
| Before the blocks, between blocks | A timeline leaf `{"name": "cal", "eye": "cal9"}` | A node already has a place in the session, `if`, `unless`, `repetitions` and `loop` |
| Before each trial, or every N trials | A node key `"drift_check": {"eye": "drift", "every": 1}` on a leaf | player.md recommends a definition key for drift checks, not a player default. It runs before the trial's first frame |
| On demand | `"operator_key": "c"` in the procedure: Shift+C runs it at the next trial boundary | As Shift+Esc. The definition names the procedure, so the session stays reproducible; the key press is logged |

A procedure never runs inside a trial. A failed drift check can name
another procedure to run (`"on_fail": "cal9"`).

### 4.2 The definition

A top-level `eye` object names procedures, as `methods` names methods. A
procedure's `target` names a template from `trials`.

```json
"eye": {
  "cal9":  { "role": "eye", "do": "calibrate", "target": "cal_target",
             "keep": { "err_mean_deg": 0.5, "err_max_deg": 1.0 }, "retries": 2,
             "on_fail": "ask", "operator_key": "c" },
  "val9":  { "role": "eye", "do": "validate", "target": "cal_target",
             "keep": { "err_mean_deg": 0.5, "err_max_deg": 1.0 }, "on_fail": "cal9" },
  "drift": { "role": "eye", "do": "drift", "at": [0, 0], "target": "cal_target",
             "accept": { "fixation": { "radius": 1.5, "stay_s": 0.3 }, "timeout_s": 5 },
             "keep": { "err_deg": 2.0 }, "on_fail": "cal9" }
},
"stimuli": {
  "ring": { "kind": "shape", "shape": "circle", "w": 1.0, "h": 1.0, "color": [0, 0, 0], "layer": 2 },
  "dot":  { "kind": "shape", "shape": "circle", "w": 0.15, "h": 0.15, "color": [1, 1, 1], "layer": 3 }
},
"trials": {
  "cal_target": {
    "events": [
      { "set": "ring", "props": { "x": "$target_from_x", "y": "$target_from_y", "w": 1.0, "h": 1.0 } },
      { "set": "dot",  "props": { "x": "$target_from_x", "y": "$target_from_y" } },
      { "on": ["ring", "dot"] },
      { "to": "ring", "props": { "x": "$target_x", "y": "$target_y" }, "duration_s": 0.25, "ease": "cubic_in_out" },
      { "then": "dot", "props": { "x": "$target_x", "y": "$target_y" }, "duration_s": 0.25, "ease": "cubic_in_out" },
      { "to": "ring", "props": { "w": 0.3, "h": 0.3 }, "duration_s": 0.6, "ease": "cubic_out" }
    ]
  }
},
"timeline": [
  { "name": "cal", "eye": "cal9" },
  { "name": "val", "eye": "val9" },
  { "name": "main", "trial": "search", "drift_check": { "eye": "drift", "every": 1 } }
]
```

The target template:

- Runs once per target, from that target's first frame (time 0), until
  the next target or the procedure's end. Its last values hold.
- Gets built-in variables, known at the target's start, in
  `display.units` and the format's frame (origin at the center, y down):
  `$target_x`, `$target_y`, `$target_from_x`, `$target_from_y` (the last
  target; the same point for the first one), `$target_index`. The player
  converts from the tracker's display pixels (origin at the top left).
- Has `events` only: no `response`, `after`, `columns` or `record`. The
  loader refuses the rest by name. It writes no trial row.
- Can use any stimulus kind the player lowers, `sound` included (a
  beep at each target, for children). `video` waits for the player's
  video support.

A shared word: format version 1 already uses `display.calibration` for
the display's color calibration. Hence `eye` and `"do": "calibrate"`,
not a key named `calibration`.

### 4.3 Accept and keep

| Key | Values | Default |
|---|---|---|
| `do` | `calibrate`, `validate`, `drift`, `check` (4.6), later `calibrate_path` (3.4) | required |
| `accept` | `"tracker"`: the backend's own rule (EyeLink: the operator or the tracker's pacing; webcam: its timer; Core: Capture). `{"after_s": t}`: the player accepts `t` after the target's onset (flip record). `{"fixation": {"radius": r, "stay_s": s}, "timeout_s": t}`: gaze inside `r` for `s`, from the onset; only with a calibration in use. `"key"`: the operator's Space | `"tracker"` |
| `keep` | thresholds: `err_mean_deg`, `err_max_deg` (calibrate, validate, check), `err_deg` (drift); also the tracker's `result` 0 | the tracker's `result` 0 |
| `retries` | integer, runs after the first that failed `keep` | 0 |
| `on_fail` | `"ask"` (the operator: Enter keeps, R runs again, Esc goes on without it, Shift+Esc stops), `"stop"`, `"continue"`, or a procedure's name | `"ask"` |
| `at` | `drift` only: a point in `display.units` | `[0, 0]` |
| `operator_key` | a letter, pressed with Shift | none |

The loader checks names and types. The player checks the rest at the
role's open: a `drift` on a role bound to Core or Neon, or any procedure
but `check` on Neon, stops the start by name, since `yeye_cal_start()`
would return `YEYE_ERR_NA`. A role whose `family` lists several
backends is checked against the one the rig binds.

### 4.4 What the player does per frame

The player runs a procedure as a state between trials, with its own
small loop on the same frame loop:

1. `yeye_cal_start()`; wait for TARGET (or FAILED, with the tracker's
   message in the log).
2. Each frame: `yeye_cal_poll()`. At a new `target_seq`, clear the target
   template's base, fill its variables, anchor it at the frame's
   predicted onset.
3. When the first frame's flip record comes: write the `eye_target` row
   (section 5) and call `yeye_cal_shown()` (3.1).
4. Apply `accept`. At RESULT, apply `keep`, then `yeye_cal_accept()` or
   `yeye_cal_stop()`, then `retries` and `on_fail`.
5. Write the procedure's row and its `session.json` entry.

Budget: the same as a trial with one template and no response. The
lock in `yeye_cal_poll()` is the one new item on the frame thread; the
reader holds it for a copy. A profiling zone around steps 2 to 4 shows
the cost in the phase durations; measure it at 60 Hz and in the 500 Hz
`--sim` run before calling it cheap.

### 4.5 Recording during a procedure

| Backend | What happens | The player's rule |
|---|---|---|
| EyeLink | `eyelink_start_setup()` takes the tracker into setup, which ends a recording. The player's rule today: "a recording that the operator stops on the tracker stays stopped" | Stop the recording before the procedure (`yeye_record_stop()`), start it after, and mark both. The player stopped it, so it restarts it; a stop by the operator still stays stopped. The EDF and `streams/<role>.csv` have a gap for the procedure |
| Core | Capture records through its calibration | Nothing |
| Webcam, mouse | Samples flow; gaze is NaN while no map exists | Nothing |

### 4.6 A check that does not depend on the tracker

`"do": "check"` shows the definition's own points (`"points": [[x, y],
...]` in `display.units`), with the target template, and computes the
error itself from the samples in `streams/<role>.csv`: the mean gaze in
a window keyed on each target's onset (`"window_s": [0.4, 0.9]`), minus
the target, in degrees through the rig's `view`. It calls nothing in
`yeye_cal_*`.

Why: it is the only validation for Neon, and Capture announces no
validation result for Core (eye.md, "Core calibration"). For EyeLink it
measures the gaze as the player received it, after the link and the
clock map, which the tracker's own validation does not. It needs gaze in
display units: a scene-camera tracker needs `desc.map` first, else the
player refuses the check by name.

### 4.7 The minimum additions (version 3)

1. Top-level `eye`: named procedures (4.2, 4.3).
2. A timeline leaf `{"eye": NAME}` beside `{"trial": NAME}`.
3. A node key `drift_check`.
4. Built-in variables of a target template, and the template's limits.
5. A trace whose `of` names stimulus properties (`"dot.x"`), at `rate`
   `"frame"` (section 5). A trace of stimulus properties only needs no
   signal graph.
6. `events.csv` kinds `eye_target` and `eye_proc`; `session.json`
   `eye_procedures`.

Not in the minimum: `calibrate_path` (after 3.4 measures better), a
sampled path from a pack table (a `ytl_track` from a TABLE entry, for
recorded trajectories), and custom point lists for the tracker's own
procedure.

## 5. Data

### 5.1 What the player writes

| Where | What |
|---|---|
| `events.csv` `kind` `eye_target` | One row per target shown in a procedure: `t_s` the onset of the first frame that drew it (flip record), `planned_s`, `frame`, `role`, `code` the `target_seq`, `x`, `y` the target in `display.units`, `text` the procedure's name. `trial_index` empty |
| `events.csv` `kind` `eye_proc` | One row per run: `t_s` its start, `end_s` its end, `role`, `code` the final state (`YEYE_CAL_DONE` 4, `_FAILED` 5, `_ABORTED` 6), `value` the mean error in degrees, `text` the procedure's name. A drift check before a trial has that trial's `trial_index` |
| `session.json` `eye_procedures` | Per run: the name, `do`, the attempt, the times, the tracker's `result`, `err_mean_deg`, `err_max_deg`, the tracker's message, `kept`, and what `on_fail` did |
| `streams/<trace>.csv` | The target's properties at each flip onset (5.2) |
| `streams/<role>.csv` | Every sample, as today (player.md) |

### 5.2 The target at each frame

A frame trace already writes, per frame, `trial_index`, `frame`,
`planned_s`, `t_s` (the flip record's onset), the lanes and `flags`
(experiment_format 3.15). Allowing stimulus properties in its `of`
gives the target's drawn position per frame:

```json
"controls": { "target_path": { "control": "trace", "of": ["dot.x", "dot.y", "dot.visible"], "rate": "frame" } }
```

The value is what the frame drew: the timeline's value at the frame's
predicted onset. `t_s` is when that frame appeared. A late frame shows
the value planned for its predicted onset, at a later `t_s`, and the row
says both. The player keeps the traced channels of each frame in flight
(at most 30 frames, the player's bound for a row) until the record
comes. A control in a trace is read from its node's history instead
(4096 values); a stimulus property has no node, so the player keeps the
value.

The same trace in a target template records the procedure's animation.
In a trial it records pursuit and saccade targets (kind E).

### 5.3 Gaze against the target

Both files are on the ysp_rt clock. A sample's `t_s` is the eye's time,
not its arrival: EyeLink's device time through the clock fit (with
`unc_us`), the webcam's capture time. For each sample, the target on the
screen is the trace row with the latest `t_s` at or before the sample's.

```python
# uv run --no-project --with pandas python join.py
import pandas as pd
gaze = pd.read_csv("streams/eye.csv").sort_values("t_s")
tgt = pd.read_csv("streams/target_path.csv").dropna(subset=["t_s"]).sort_values("t_s")
both = pd.merge_asof(gaze, tgt, on="t_s", direction="backward")
both["err_x"] = both["x_left"] - both["dot_x"]
```

The sample's units must be the trace's: the stream has the role's units
(display pixels for EyeLink with `desc.screen_w`), the trace has
`display.units`. Convert one to the other first.

Two corrections that analysis may need:

- **Scan-out.** `t_s` is the flip record's estimated onset. On a
  display that scans from the top, a target low on the screen appears
  later, by up to one refresh period. The photodiode run for the rig's
  tier gives the panel's own figure; add `y / height x period` where it
  matters.
- **Camera timing.** The webcam's capture time is late by a constant
  per open (eye.md, "What the clock does not see"). The flash loopback
  measures it.

## 6. Options

### 6.1 How a definition describes a target

| Option | For | Against |
|---|---|---|
| A. No player procedures; calibrate in the vendor's software (today) | Nothing to build | No animated targets for player users; no webcam calibration in the player; no drift checks |
| B. Built-in styles (`"style": "shrink"`, `"pulse"`) | Short to write | A closed list; each new style is a player release; a second animation system beside the timeline |
| C. A target template with built-in variables (recommended) | Every step, ease, stimulus and sound trials have; the loader's checks exist; the designer shows it as a template | One more variable set, and a template that runs per target |
| D. A script (Luau, rig_spec 6) | Any logic | Not built; a data-only experiment has no script |

### 6.2 Who owns a moving calibration target

| Option | For | Against |
|---|---|---|
| eye.h makes the path and reports it through `c.x`, `c.y` | No new call; any caller draws it | Poll-time positions (up to 0.17 deg at 10 deg/s, 60 Hz); a fixed path shape |
| The caller draws the path and feeds onsets (recommended, 3.4) | The position as shown, at the flip onset; any `ytl_track`; drops handled | A new call; the caller must feed every frame |

### 6.3 Where a validation number comes from

| Option | For | Against |
|---|---|---|
| The tracker's (`do: validate`) | The vendor's own number | None for Neon or Core; EyeLink's misses the link and the clock map |
| The player's (`do: check`, recommended beside it) | One rule for every backend; end to end; recomputable from the data set | Needs gaze in display units |

### 6.4 Recommendation

Option C for the definition, the caller-owned path, and both validation
numbers. Build the eye.h additions of 3.1 to 3.3 first: they are small,
help C users at once, and the player needs them. Leave 3.4 until a
camera run.

## 7. Order of work

1. **eye.h v0.6.0:** `yeye_cal_shown()`, `YEYE_REC_CAL_TARGET`, the
   webcam's windows from the onset, the webcam's drift check. Tests:
   `test_eye_mouse`, `test_eye` (the fake EyeLink), `test_eye_cam_api`,
   the compile checks, mutants, the bindings' version.
2. **`examples/eye/cal_animated.c`:** the mouse backend, `--sim`, the
   sketch of section 2 with a timed accept and a log of target onsets.
   It is the reference for the player.
3. **Format version 3 draft** in experiment_format.md: 4.7 items 1 to 6;
   the loader (`ysp/experiment.h`) and the pack tool.
4. **Player:** procedures on the mouse and fake EyeLink backends and in
   `--sim`; the rows of section 5; the recording stop and restart; the
   operator key; `do: check`.
5. **An EyeLink run** (section 8).
6. **A webcam role in the player** (player.md, "What a real-window run needs next": the camera
   feed), then a camera run of the 13-point procedure with the onset.
7. **Path calibration** (3.4) on the webcam and the mouse, and
   `calibrate_path` in the format, if the camera run shows a gain.

## 8. What needs hardware

| Device | What to check |
|---|---|
| EyeLink | The time from `eyelink_target_check()` reporting a point to the frame that shows it. Automatic pacing with a glide and with a shrink: does the tracker accept early, late or not at all? A timed accept (`after_s`) against the operator's: the validation error of each. Whether link samples flow during setup (the `fixation` accept needs them). Whether a message during setup reaches the EDF. The recording gap of a procedure mid-session. A drift check with an animated target |
| Webcam with a camera | The flash loopback's constant per open. The 13-point validation error with and without `yeye_cal_shown()` at the default and at a short settle. For 3.4: the error of a path calibration against the 13-point one, `lag_ns`, `skip_ns`, linear against held positions |
| Pupil Core | Capture's single-marker choreography with a marker that ysp draws and moves. `do: check` with a `desc.map` from the scene camera to the display |
| Neon | `do: check` with a `desc.map` |
| The display | A photodiode at the target's position: the scan-out delay against `t_s` |

## 9. Open questions for the user

| Question | Recommended answer |
|---|---|
| Where do procedures live in the definition? | A top-level `eye` object of named procedures, a timeline leaf `{"eye": NAME}`, and a node key `drift_check` (4.1) |
| Which format version? | Version 3 (D12 raises the version for every added key), with G20 and the other version 3 items |
| Built-in target styles, or a target template? | A target template (6.1 C). Ship one example template that the designer can copy |
| Build path calibration now? | No. After the onset call and a camera run of the 13-point procedure; keep it only if it measures better |
| Build the player's own check (`do: check`)? | Yes, with the first player step. It is the only validation for Neon and Core |
| EyeLink recording around a mid-session procedure? | Keep one recording per session; stop and restart around a procedure, with marks; one EDF with gaps. Not per-trial recording |
| Who decides to keep a result? | The definition's thresholds; `on_fail` `"ask"` by default; an unattended session sets `"stop"` or a procedure name |
| The default `accept` on EyeLink? | `"tracker"` (the operator or the tracker's pacing) until a run compares the timed accept |

## 10. Prior art

Read from local copies: PsychoPy at commit `65078d263` (2026-10-05) and
Psychtoolbox 3.0.19.14.

- **PsychoPy ioHub calibration**
  (`psychopy/iohub/devices/eyetracker/calibration/procedure.py`):
  `target_attributes.animate` has `enable`, `expansion_ratio` and
  `contract_only`. Between points the target glides from the last point
  over `pacing_speed` with the ease 6u^5 - 15u^4 + 10u^3; at the point it
  expands and contracts (or only contracts) over the target's duration.
  `ysp/timeline.h` has no quintic ease; `cubic_in_out` or a Bezier curve
  is close, and no new ease is proposed.
- **PsychoPy ioHub validation**
  (`psychopy/iohub/client/eyetracker/validation/`): `ValidationProcedure`
  takes `target_duration`, `target_delay`, `expand_scale` and
  `enable_position_animation`. A time trigger starts at "the fliptime of
  the last update for drawing to the new target position", and the
  samples scored are from `accuracy_period_start` (0.55 s) to
  `accuracy_period_stop` (0.15 s) before the trigger, only while the
  target is still. The same idea as 3.1 and 4.6: windows keyed on the
  flip, not on the loop.
- **Psychtoolbox EyelinkToolbox** (`EyelinkBasic/EyelinkInitDefaults.m`):
  `el.calTargetType` is `'ellipse'`, `'image'` or `'video'`;
  `el.calAnimationTargetFilename` and `el.calAnimationResetOnTargetMove`
  play a movie as the target. The toolbox draws inside its setup loop;
  ysp's frame loop draws instead (eye.md, "Decisions", Calibration).
- **saccade.js** (as eye.md cites it): the 13-point and 9-point grids
  and their settle and capture times, which the webcam backend copies.
  Whether saccade.js has a moving-target procedure was not checked.
