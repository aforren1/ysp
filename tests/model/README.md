# A reference model of version 2 trial timing

`v2model.py` computes, from a version 2 definition and a scripted
participant, the rows that `ysp_player --sim` must write. `gen.py` makes
random small definitions. `diff.py` runs the player on them and reports
each difference from the model. The model uses only
[experiment_format.md](../../docs/experiment_format.md) (part 2, part 3,
D16 to D41) and the readings F1 to F38 of
[experiment.md](../../docs/experiment.md). It does not use the player's
source.

## How to run it

1. Build the player and the pack tool (`YSP_BUILD_PLAYER`,
   `YSP_BUILD_PACK`) in a build folder, for example `build/linux`.
2. Run the harness from the repository root. Use a work folder outside
   the source tree:

   ```sh
   uv run --no-project python tests/model/diff.py --bin build/linux \
       --seeds 0:2000 --work /tmp/v2model --jobs 8 --log /tmp/v2model.jsonl
   ```

3. Read the output. The last line gives the count of cases, of refusals
   that the model and the loader agree on, and of mismatches. Each
   mismatch gives its seed, the GAPs that its trial reached, the first
   different row, and the folder of the smallest case that still fails
   (`min/`, with `exp.json`, `part.csv`, `samples.csv`, `expect.json` and
   the player's `out/`).

To see the expected rows of one definition:

```sh
uv run --no-project python tests/model/v2model.py exp.json \
    --participant part.csv --samples samples.csv
```

To see one generated case: `uv run --no-project python tests/model/gen.py SEED`.

Options:

- `--no-shrink` does not shrink failing cases.
- Every case also checks an invariant on both sides' state rows: entry
  frames never go back, a row ends at or after its entry time (the trial's
  first onset for the first row, the row before's end for the others). A
  failure prints `INVARIANT model` or `INVARIANT player`, also on cases
  that reach a GAP.
- `--fixed` runs only the fixed set of seeds (`SEEDS` and
  `SEEDS_MULTI` in `diff.py`). `tests/player/player_test.py` runs the same
  set as `t_v2_model`, so it is part of ctest's `test_player_shapes`.
- `GEN_MULTI=1` makes responses that take several presses
  (`max_responses` 2 and 3, presses before and after the window,
  `wait_for_key_release`) and scripts of up to 4 presses a trial.
- `GEN_AVOID=state_at,until_timeout,release` leaves those features out
  of the generated cases, so that a known difference does not hide others.
- `GEN_STAGGER=1` makes `on` and `off` steps of two to four stimuli with
  a `stagger_s`.
- `GEN_WAIT=1` makes states whose only exit is on the response, and an
  `off` of the response's `from` near its `on`, so that the `on` can lose.
- `GEN_FREE=1` makes most responses with no `duration_s`, and shows their
  `from` in more states. With `GEN_WAIT=1`, a `from` with no deadline
  loses, and can show later. Some presses come up to 20 ms before it
  shows, with another soon after (use `--late`).
- `GEN_DENSE=1` moves the hand up to four times in a frame. The samples
  stay in the windows of the GAP `arm-order`, so more cases differ at a
  GAP, but a stop of the player's guard still shows.
- `--hz HZ` runs the player at that display rate (`--sim-hz`) and the
  model and the generator on its frames (`v2model.set_period()`; `gen.py
  SEED --hz HZ`, `v2model.py ... --hz HZ`). The generator makes its
  durations and sample times in frames, so a seed gives another case at
  another rate.
- `--late S` gives the hand's samples to the player S seconds after their
  time (`--test-sample-late`, which also makes S the hand's bound). The
  model waits as the player does (docs/player.md, "Explanation: late
  input, and exits that wait for it"): after frame k's poll the input is
  complete to `onset(k) - S` (the horizon G), and a candidate (a hit, a
  timed exit, a response's end) is taken at the first frame whose G
  reaches its time, earliest first. A trial's next trial starts on the
  first frame after its end frame whose onset is at or after the end
  frame's onset plus S minus 1 ns (the flush's wait). Both apply to a
  template whose controls read the hand. The rows compare exactly.
- `--extra "OPTIONS"` passes more options to the player (the model does
  not see them).
- The log (`--log`) has each run's `sig_arms` from `session.json` and the
  guard's counts when the player stopped on it; the last line sums them.

## What the model covers

- One leaf with `reps N`, one template, no variables. The simulated
  display: 60 Hz, frame k at 1000 s + (k + 7) x 16,666,667 ns (measured);
  at `--hz`, the same grid with that period (measured at 500 Hz: 2,000
  cases line up).
- States: the steps `on` and `off` (with a `stagger_s` too), `wait_s`, `at_s`, `mark`, `flag`, `set`
  (a constant), `if` and `unless` on a flag, and `until` with and without
  `timeout_s`.
- Exits: `after_s`, `on` a region, `on: "response"`, instant exits with and
  without `if`, shared exits with `in`, `max_visits` and `over`, exits to
  a state or to `end`, and exit outcomes.
- The key response: `choices`, `from`, `duration_s`,
  `minimum_valid_rt_s`, `response_ends_trial`, `max_responses`,
  `key_answer`, `wait_for_key_release`, the three rules of F34, and
  several presses a trial (player.md, `script:`).
- Frames: the lead rule for timed exits and step ends, F40 (a timed exit
  is never taken on its state's entry frame), "the first frame at
  or after" for hits, the list order of D20 rule 4 at equal times, F38,
  and the wait for the landing frame's flip record (3.11 rule 11).
- An events template with `until`, `after` and the response (2.5, 2.6,
  F35).
- Outcomes (D36, F16, F34 rule 2).
- Regions: one absolute 2D role `hand` (pen positions, gain 1), a circle,
  `stay_s` literal, `rate` sample.
- The loader's refusals that the generator can make: D20 rule 6 with F5
  and F26, the rule for a state whose exits are all instant, F37, a
  response whose `from` no step shows, `at_s` after an `until` in
  `events`, and `minimum_valid_rt_s` at or above `duration_s`
  (experiment.h).

The harness compares, per trial: the state rows of `events.csv` (text,
frame, `t_s`, `end_s`, code), the landing rows (`onset`, `offset`, `mark`,
`set`: kind, name, frame), the frames where a stimulus's `visible` or `x`
changes and the value (`--trace-channels`), each stimulus's
`<name>_onset_s`, and `time_elapsed_s`,
`outcome`, `response`, `rt_s` and the flags of `trials.csv`.

A session that hangs (it passes its budget of virtual time) agrees only
when the model hangs too and the definition gives the trial no end
(`Run.stuck()` in `v2model.py`). A hang where the definition gives an end
is a mismatch, also when both sides hang. The trials before the hang are compared.

## Not covered

Variables and tables, requeue, `to` and `then` tweens, triggers,
`recenter`, controls other than a region, `rate` frame, relative
roles, signal-choice responses, columns, traces, `allow_held_key`, more
and real (not `--sim`) runs.

## Decided points

The format did not decide these points; each is decided, and the model
follows the decision: F40 (a timed exit, `after_s` or an
until's `timeout_s`, lands on the later of its lead-rule frame and the
frame after the entry frame); an until's timeout code is the count of the
state's own, shared and added exits (F28); an until on a control that the
state's exits name has a detect of its own (F3); a hit that an arm makes is
taken before the frame's evaluate (F38). After-before-entry is decided
("Clamp to entry"): a timed exit's time is the later of
the entry frame's onset plus `after_s` and the state's entry time; the model
clamps an until's `timeout_s` to the wait's entry time the same way.

Reading (3.11 rules 2, 4 and 5, D20 rule 4, sig.md "End a step on a
hold"): a hold whose end is at or before the time up to which all
input is fed (the drained input's time in the poll, the frame's onset at
the frame) has fired at its end, and competes with the timed exits by time.
A hold that ends after the frame's onset has not fired at that frame, so a
timed exit that the frame's window reaches is taken first.

## GAPs

A GAP is a point that the format does not decide. The model marks each in
`v2model.py` with `GAP:` and records which GAPs a trial reached. A
difference at a GAP is a question for the format, not a player bug.

| GAP | Reading in the model |
|---|---|
| The simulated display's onsets; when a flip record arrives | Measured: the grid above; frame L's record is in at frame L + 1 |
| `arm-order`: an arm at a time after the input fed so far (a timed exit that the lead rule takes early, the trial's first arm before the first poll) | Not decided; the generator moves samples out of these windows. An arm at a past time is decided: it tests the value held at its time and replays the later samples (D20 rule 3; sig.md "Time"; 3.11 rule 4) |
| `future-arm-hit`: an arm after the frame's onset whose test is true at once | The hit is taken in that frame |
| `future-arm-hold`: an arm after the frame's onset that starts a hold (its test true) | The hold counts from the arm's time (sig.md) |
| `refound-in-frame`: a hold armed by a state that a frame's hit started, which ends before that frame's onset | The frame finds it, and its next state starts on the same frame |
| `response-before-entry`: a response that becomes final in a state entered after the response's time | The exit's time is the later of the response's time and the state's entry (a reading) |
| `at-after-until`: `at_s` after an `until` in a state | From the until's hit (rule 9: the steps after it are the next state), not the state's entry (rule 6) |
| `tie-steps-end`: a steps' end and an exit at one time | The last steps' end of a state with no authored exits first; else the exit first |
| `release-time`, `release-after-deadline`: a response that ends at its key's release | The release is the exit's time; the deadline waits for it |
| F40 for an until's timeout: "the state's entry frame" | The wait's entry frame (the wait is a state of its own, 3.11 rule 9) |
| The outcome column with no response in an events template | `done` |
| A sample and a press at one time | Not a GAP: their exits fire at one time, so D20 rule 4's list order decides (the sample is fed first) |
| The deadline of F34 rule 2 | A deadline with no response sets `timeout` |
