# Changelog

One entry per release of a header or a binding: the date, the name and
version, and what changed for a caller. Newest first. Entries before
2026-12-21 are in the git history of each header
(`git log -- include/ysp/<name>.h`).

## 2026-12-31: player 0.27.0

- Breaking for a definition with such a step: an `on` or `off` that a
  `stagger_s` puts after its state's steps have ended lands, as a tween
  with a `delay_s` does. Only an exit of its state cancels it.
- An `until` met when the steps before it end is taken before a later exit
  of its state: its steps were lost. One whose arm the lead rule put ahead
  of the input no longer stops the session ("hits voided").
- A `then` clears a value form of its property at its own time, not at its
  end. With late input, a step that a backward `at_s` puts after the steps'
  end no longer lands.
- Many tweens in a frame cost less: 80 a frame, 37 us, from 310 us.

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
