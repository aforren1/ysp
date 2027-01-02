# Changelog

One entry per release of a header or a binding: the date, the name and
version, and what changed for a caller. Newest first. Entries before
2026-12-21 are in the git history of each header
(`git log -- include/ysp/<name>.h`).

## 2027-01-02: player 0.31.0

- Wrong `rt_s`: a movement with no `origin` after a `recenter` in a later state or in `events`
  (near 0; now from `to`); with late input, one from a region as a timed state starts (to 16 ms).
- After a `recenter`, a state, an `until` and a movement `from` that state start as it lands or
  later: no guard stop, no lost or false hit. Fixed: an endless run at a timed exit in the first
  half frame; a movement lost in a trial of a few ms; the next trial's hand off by the lateness.

## 2027-01-02: ysp/experiment.h 0.10.0

- Breaking: a `recenter` in `after` is refused; the player ignored it. Put it first in
  `events`, or write the template with `states`. Other files keep their bytes and IDs.

## 2027-01-02: player 0.30.2

- A real run of a version 2 definition: a response trigger on a device role (a box or a LINE
  board) sends its code at the press. None went out, so a recording has no response codes.
  --sim, keyboard roles and version 1 definitions were not affected. Not yet run with a
  board.

## 2027-01-02: ysp/experiment.h 0.9.0

- Breaking: `stroke`, `edge_width`, `offset`, `dash`, `gap`, `dash_offset`, `dot_size` and
  `check` are in px on every display, and now take a role in `display_px` (or `device`)
  only. A role in the display's own `deg` or `cm` loaded, and 5 deg gave a stroke of 5 px.
  Cursors and moving targets still load there. Other files keep their bytes and IDs.

## 2027-01-02: ysp/experiment.h 0.8.0

- Breaking: a definition is refused when a role gives a stimulus a length (`w`, `sigma`,
  `stroke`, a vertex) in units that are not the display's, or a place in px on a `deg`
  display or the reverse; 5 cm gave a width of 5 px. So is a region with one side in px
  and the other in deg. The message names the fix. Other files keep their canonical bytes
  and IDs.

## 2027-01-02: ysp/experiment.h 0.7.0

- Breaking: a definition that uses a role in centimeters as a stimulus's `x` or `y` on a
  display in `px` or `deg` is refused; 5 cm was drawn at 5 px. So is a region with one of
  `of` and a signal `center` in cm and the other in px or deg, and the reverse of both.
  Use a cursor with a `workspace_cm` role, or give the role the display's units. Other
  files keep their canonical bytes and IDs.

## 2027-01-02: player 0.30.1

- `--sim` with two hands late by different times: no "logs full" stop, and the next trial
  no longer waits until the hands stop. It starts when the input to the trial's end is in.
- A `recenter` at a trial's start with late reports (a raw mouse on a rig, by default): the
  hand is at `to`, not off by its speed times the lateness. The same in the next trial of
  another template after any `recenter`. Hits and movements of such trials change.

## 2027-01-01: player 0.30.0

- A cursor's `gain`, and a cursor from a hand in `workspace_cm` (docs/experiment.md). That
  needs the rig's `view`, also in px (value 3 of `pl_check()`'s `PL_NEED_VIEW`), and
  `session.json` gets `display_units_per_cm`.
- A template's ninth and later cursors take their `transform`; they had none.
- Messages name a control whose value is no number, and a role's own unit in `--sim`.

## 2027-01-01: ysp/experiment.h 0.6.0

- A cursor takes `gain`, above 0 to 1e12, a number, variable or lookup, default 1. Its roles
  can be in `workspace_cm`, and then all are. Canonical bytes and IDs do not change.

## 2027-01-01: player 0.29.0

- Results change for trials scored by a movement (a `signal` choice), on time too: the
  earliest exit wins, and a movement counts from its `from` (and the place there) to the
  trial's exact end. A window that has not opened holds no trial.
- A state takes no response, a movement or a key, from before it started.
- A control that a state's exits name has no hit after the time the state is left.

## 2026-12-31: player 0.28.0

- On a rig, a raw mouse is 4 ms late by default. A trial scored by a movement (a
  `signal` choice) could then lose it, give a wrong `rt_s`, end late, never end or stop:
  with a hand at rest, or a movement as it armed or just before a deadline or state end.
  Such trials now give the on-time results, but for docs/player.md, "Late input: open".
- More than 32 controls armed at one time no longer stop a session with a late role.

## 2026-12-31: ysp/sig.h 0.8.2

- As many arms can wait for their input as the graph has detects, 32 or more (they
  were 32). The arena grows by 64 bytes, and by about 0.6 KB a detect above 32.

## 2026-12-31: player 0.27.0

- Breaking: a staggered `on` or `off` past its state's steps lands; only its state's
  exit cancels it. A property's latest step wins. An `on` that loses gives no onset or
  RT; a response from it times out at its deadline, or with none waits for a press or
  the trial's end. An `until` met at its arm goes before a later exit; met as its state
  is left, it can have no `time`. A `then` clears a value form as it starts.

## 2026-12-31: player 0.26.2

- Format version 2, tweens: a change at a state's end or just before an exit
  is no longer lost. One that has not started by its state's exit has no
  effect. An exit stops only the tweens of the state that it leaves, so an
  earlier state's tween runs on. A `to` whose `delay_s` ends after its
  state's steps still runs.

## 2026-12-29: player 0.26.1

- An exit stops a state's tween until a later state's tween of that
  property starts, which starts from the value last drawn. After a wait,
  the stopped tween had run on until then, and the value went back.
- A jump in a state left at once, after an exit that a frame's evaluate
  found, shows on that frame, also when the next state tweens it later.

## 2026-12-29: timeline.h 0.9.2, ysp-timeline 0.9.2

- A waiting tween or sequence block whose start the last evaluated onset
  has reached takes over when a tween that starts later is posted on its
  channel. It was replaced as if never posted, so a tween of no time at
  "now" did not stop a channel. One that has not started, or that has the
  same start, is replaced as before.
- `ytl_seq_cancel()` keeps a `ytl_tween()` that waits on a channel of the
  sequence. It was removed with the sequence's block.

## 2026-12-29: player 0.26.0

- A sound on the first step of a state after the first one plays, as soon
  as the device can. It was silent, with its `onset` row in the data.
- A sound queued for a step that never lands (its state or trial ended
  first) is canceled, and a response's `from` does not count from it. One
  that had started when a hit was found is cut off.
- Breaking for a reader of `events.csv`: a `sound` row comes from the
  device's record. `t_s` is the real onset, not the plan, which is in
  `planned_s`; `residual_s`, `tier` and `flags` are filled.

## 2026-12-29: player 0.25.0

- Breaking for a definition with such a state: a state that an instant
  exit leaves lands the steps at its entry time (`on`, `off`, `set`,
  `flag`, `mark`, triggers), as the format says. They were dropped.

## 2026-12-23: player 0.24.1

- The refusals of a gamut for a property that is not a contrast, and of a
  quest with more than one stimulus axis, name the player's limit, not
  "this version". What the player refuses is the same.

## 2026-12-22: gfx.h 0.23.2, outline.h 0.5.1, ysp-vis 0.24.2.1, ysp_serial MEX 3.0.1

- Error texts say what is refused, not a version: a stereo mode other than
  MONO, a SHAPE-only shape as an aperture, a font variation instance, an
  unknown ysp_serial('open') setting. The error codes are the same.

## 2026-12-22: audio.h 0.10.3

- ALSA exclusive output (AUTO on Linux) asks for the project rate: a rate
  the card offers opens; one it lacks is refused with the rate advice.
- A DUPLEX capture desc at another rate than the output's is refused
  before the device opens. ALSA shared mode's refusal names AUTO and
  YAU_BACKEND_PULSE.

## 2026-12-22: audio.h 0.10.2

- The refusal of a device rate that is not the project's gives advice for
  the backend that opened the device (WASAPI, CoreAudio, ALSA, PulseAudio,
  Web, CUSTOM), on the output and the input. Only WASAPI names the Windows
  Default Format.
