# The experiment definition

Status: design decided (D1 to D44; the details of D42 to D44 are open). Built: ysp/experiment.h reads format
versions 1 and 2, the pack tool builds both, and the player lowers and
runs both ([player.md](player.md);
[status.md](status.md#yspexperimenth)). This page designs the file that
the player interprets (rig_spec 6): the EXPERIMENT entry of a pack. Each
decision gives the options, the evidence and the choice. D1 to D15 were
decided on 2026-10-14; D4 changed from the proposal. D16 to D19, for
continuous tasks, and D20 were decided on 2026-11-09; format version 2
holds them (part 3). Part 1 is explanation; part 2 is reference, with
four worked examples checked against the C examples. Part 3 is the
reference for format version 2, with two worked examples that are the
acceptance tests of its loader and player; its decisions are D21 to D44
(1.5), decided on 2026-11-11, D42 on 2026-12-31, D43 and D44 on 2027-01-02. Where this page and rig_spec 6 or 14.5 to
14.6 disagree about the definition, this page wins.

## Part 1: Explanation

### 1.1 Decided, and cited here

| Decision | Source |
|---|---|
| Durations in definitions, scripts and data files are seconds. C APIs take `int64_t` ns. (2026-10-07) | rig_spec 14.6; conventions.md, Units |
| An experiment names roles. Only the rig profile names ports, paths and serial numbers, and the profile and the display calibration stay on the rig. | devices_spec 3 (principle 7), 11.1, 11.2; pack.md, "Open questions", question 1 |
| ysp/json.h is the strict reader and the canonical writer: unknown and duplicate keys refused, errors with a line and a column, keys in bytewise order, two spaces, LF. | json.md; devices_spec 11.2 |
| The definition is the pack's one EXPERIMENT entry. The manifest records its SHA-256, so the pack ID commits to it. Resources are in their canonical forms. | rig_spec 5; pack.md 2.8, 2.11, 3, 4.12 |
| The tree is fixed at load. No node is added or removed at run time. | rig_spec 14.6 |
| A data-only experiment has no script. Scripts (Luau, proposed) live in the player. | rig_spec 6 |

### 1.2 The shape

A definition is one JSON object with five named sets and one tree:

- `stimuli`: what the trial can draw or play, with values from the
  parameter tables (rig_spec 1, principle 8).
- `trials`: templates. A template has `events` (steps planned at the
  trial's first frame), a `response`, and `after` (steps planned when the
  response ends).
- `methods`: staircases, QUEST+ and AEP, by name.
- `devices`: roles (devices_spec 11.1).
- `timeline`: the tree. A leaf node runs one template over the rows of a
  pack table, the tracks of methods, or both.

Each part lowers to a C API that exists. The definition adds no timing
of its own:

```
node            --ytr_desc, ytr_rules()-->  ytr_next()                 ysp/trials.h
template steps  --variables filled-->      ytl_op[], ytl_run()         ysp/timeline.h
response        -->                        yrsp_desc, yrsp_set_landing ysp/response.h
end MARK fires  -->  yrsp_finish(), method update, ytr_update(), ytr_data_write()
```

The three C trials that this page checks (2AFC, RDK, Stroop) have the
same structure: a sequence from the trial's first frame, a response
window from one stimulus's flip, and a second sequence from the later
of the response's end and the first sequence's end. The format names
that structure; it does not invent a new one.

### 1.3 Decisions

**D1. Syntax. DECIDED (2026-10-14): JSON, with a `note` key for comments.**
- Options: JSON; TOML; YAML; JSON with comments (JSONC, JSON5).
- Evidence: ysp/json.h is decided as the reader and writer, and the
  manifest, the pack source description and the rig profile are JSON.
  devices_spec 11.2 refused YAML (implicit typing changes `no` and
  `1e3`; a large parser) and said the profile follows the definition if
  it goes to TOML. A second syntax would need a second strict parser,
  fuzz target and canonical writer. The designer writes most
  definitions; comments matter for hand edits only. ysp/json.h refuses
  comments, and a comment that the canonical form drops cannot be kept.
- Decision: JSON. Any object may have `"note": "text"`. A note is
  part of the hash, as any value is.

**D2. Canonical form, numbers and the hash. DECIDED (2026-10-14).**
- Options for numbers: (a) JSON numbers in a canonical decimal form;
  (b) reals as decimal strings, as in the manifest (`"1e-4"`).
- Evidence: the manifest uses strings because its tool refuses a
  fraction, and people rarely edit it. A definition has many reals
  (contrast, colors, durations); `"contrast": "0.5"` invites type
  errors in hand edits. ysp/json.h v0.1 kept a number's text and wrote it
  back unchanged, so `0.50` and `0.5` hashed differently (gap G7, closed
  in v0.2.0). The rig profile writes seconds as the exact decimal of the
  nanoseconds.
- Decision: (a). A duration is read with `yjs_fixed(v, 9, &ns)`
  and written as the exact decimal of its nanoseconds. Another real is
  written as the exact decimal of its source text, in ysp/json.h's
  canonical spelling (json.md, Canonical numbers): no trailing zeros,
  `-0` as `0`, no exponent from 10^-18 to below 10^21, `d.ddde+E` or
  `d.ddde-E` outside that range. A key at its default is left out. The
  defaults are the format's, listed in this page per version, not the
  headers': the loader fills every desc field, so a header that changes
  a default does not change an experiment. The experiment ID is the
  SHA-256 of the canonical bytes. The pack tool writes the canonical
  bytes into the pack and records `"op": "canonical"` in the entry's
  derivation, so the entry's SHA-256 in the manifest is the experiment
  ID.
- Prerequisite: gap G7, closed by ysp/json.h v0.2.0 (2026-10-21). Its
  writer writes every number as its exact value in one spelling, so
  `0.50`, `0.5` and `5e-1` give the same bytes, and every accessor reads
  the canonical bytes as it read the source. `yjs_new_double()` gives the
  shortest decimal that reads back to a double, the same bytes on every
  compiler. Open: two texts of one double that differ past its 17th
  digit (`0.1` and `0.1000000000000000055`) still hash differently. A
  loader that writes each real back through `yjs_double()` and
  `yjs_new_double()` makes them one; the experiment ID then depends on
  the double, not the text.
- Built (pack tool v0.7.0, 2026-10-22; pack.md 5.4): the tool stores a
  definition as ysp/json.h's canonical bytes with one LF after the value,
  as the manifest and the rig profile end, and records `"op":
  "canonical"`. The source's SHA-256 in the manifest is the canonical
  bytes' too, so two sources that differ only in whitespace, key order,
  number spelling or escapes give one entry, one experiment ID and, at
  one source path, one pack ID. The pack does not keep the source text:
  JSON has no comments (D1), so the canonical form drops no value.
  Built (pack tool v0.8.0, 2026-11-09): "a key at its default is left
  out", through ysp/experiment.h and its table of defaults.

**D3. Named sets are objects; order is in arrays. DECIDED (2026-10-14).**
- Evidence: the canonical form sorts keys, so order in an object is
  lost; arrays keep it. The parser refuses a duplicate key, which gives
  the duplicate-name check for free. devices_spec 11.1's YAML used a
  list of roles.
- Decision: `stimuli`, `trials`, `methods`, `devices`, `vars` and
  `columns` are objects keyed by name. Steps, children, choices and
  rules are arrays. Draw order is `layer` (an integer, default 0), then
  the name.

**D4. Units and names. DECIDED (2026-10-14).**
- Options (rig_spec 14.6 safeguards): a duration as a number or as text
  with a unit (`"250 ms"`); a `_s` suffix on duration keys, as in the
  rig profile; a warning above 60 s.
- Evidence: one spelling per value keeps the hash stable. A unit string
  accepted and rewritten by the loader makes the stored bytes differ
  from the source. Without a suffix, a time reads like a size or a count
  (`duration` beside `count`, `w`, `reps`). The rig profile already
  writes `pulse_s` and `onset_offset_s` (devices_spec 11.2). The
  bindings carry no unit in a name (conventions.md, Units), and
  jsPsych's names (`minimum_valid_rt`) carry none; the definition
  differs from both on purpose.
- Decision (the user changed the proposal, which had no suffix): a
  duration is a bare number in seconds, or a variable that holds
  seconds; any other string where a duration goes is refused with a
  message that says "seconds". Every key and every variable that holds
  a duration ends in `_s`: `wait_s`, `at_s`, `duration_s`, `delay_s`,
  `stagger_s`, `minimum_valid_rt_s`, `pulse_s`, a jitter named `soa_s`,
  the response variable `rt_s`. Other quantities keep plain names (`w`,
  `sf`, `count`, `speed`). A C field `x_ns` is the key `x_s`. The loader
  refuses a duration key without the suffix and names the suffixed key.
  Data columns follow the same rule (the user, 2026-10-20): a column
  that holds a time in seconds ends in `_s` (`YRSP_DATA_COLS` writes
  `rt_s`, `onset_residual_s`), because jsPsych writes `rt` in ms and
  PsychoPy in s, and a file read with the wrong habit is off by 1000
  with nothing to flag it. `ysp/trials.h` v0.5.0 refuses a time column
  or a jitter without the suffix.
  The designer shows the unit beside each field and warns above 60 s;
  the loader's lint warns too, and does not refuse. A jsPsych importer
  converts ms to s. Spatial units are `px` or `deg` for the whole
  display (`ygfx_desc.units`); the degrees come from the rig's viewing
  geometry, never from the pack, as the calibration does (the rig
  profile's `view`, ysp/rigfile.h v0.5.0; gap G2, closed).

**D5. Order and sampling: the rules text. DECIDED (2026-10-14).**
- Options: (a) jsPsych keys (`randomize_order`, `repetitions`,
  `sample`) that map to `ytr_desc`; (b) ysp/trials.h's rules text,
  one statement per array element; (c) both.
- Evidence: the rules text already sets every order, sampling,
  constraint, group, Latin-square, practice, warmup and jitter field of
  `ytr_desc`, by column and level names, with errors at a line and a
  column (trials.h GRAMMAR), and `ytr_format_rules()` writes a session's
  settings back in the same text. jsPsych's keys cover a subset and
  would need constraints added anyway. Two syntaxes for one desc give
  two places to be wrong.
- Decision: (b), `"rules": ["order constrained", "max_run
  congruent=1 3"]`. The designer and a jsPsych importer show and write
  rules. jsPsych's names stay for the tree (`timeline`,
  `timeline_variables`, `name`, `data`, `record_data`) and the response
  (`choices`, `key_answer`, `minimum_valid_rt_s` with D4's suffix,
  `response_ends_trial`).

**D6. Values: references and maps, no expression language. DECIDED (2026-10-14).**
- Options: (a) references (`"$side"`) and lookups (`by` and `map`), with
  a few fixed forms; (b) a small expression grammar of our own;
  (c) Luau expressions.
- Evidence: the four worked examples need only references, lookups,
  boolean variables (`$practice`, `$first_in_block`) and the response's
  correctness. A grammar of our own is a second language to specify,
  fuzz and teach. Luau is proposed for scripts, not decided.
- Decision: (a) in version 1. A computed value, a branch on an
  arithmetic test, or a custom flow is a script; when the script layer
  exists, a template takes `"script": "name"` and a value takes
  `{"lua": "..."}`, which version 1 refuses by name.

**D7. The trial template: events, response, after. DECIDED (2026-10-14).**
- Options: (a) the three-part template; (b) a general state machine of
  routines (PsychoPy Builder); (c) only scripts for anything with a
  response.
- Evidence: the 2AFC, RDK and Stroop programs each build one sequence at
  the trial's first frame, arm the response, and on its end build a
  second sequence at `max(response end, end of the first)` with
  `ytl_at()`, ending in a MARK. (b) needs transitions, conditions and a
  scheduler in the format. (c) contradicts "a data-only experiment has
  no script".
- Decision: (a). Anything else is a script (D6).

**D8. Random streams. DECIDED (2026-10-14).**
- Evidence: trials.md: "a draw from the session's generator between
  next() and update() would move every later draw and `ytr_restore()`
  would not repeat it". The RDK program seeds each field with
  `seed * 1000003 + index`, and the 2AFC program draws the side from a
  second generator of its own: two ad hoc schemes.
- Decision: one session seed `S` (the operator gives it, or the
  player draws it from the OS at start), logged. Each node's generator
  is seeded from a fixed hash of `S`, the node's path and its iteration,
  so skipping a node or looping it does not shift any other node's
  draws. `ytr_trials` draws from the node's generator only. A second
  stream per trial, from the node's seed and the trial index, serves
  `vars` draws and `$trial_seed` (a stimulus generator's seed). Version 1
  pins the hash.
- Built (2026-10-21): ysp/trials.h v0.6.0 has the second stream
  (`desc.seed`, `desc.vars[]`, `ytr_trial_seed()`; the header's VARIABLES
  section). Trial i's stream is splitmix64 from the state
  mix64((seed XOR 0x6A09E667F3BCC909) + (i + 1) x 0x9E3779B97F4A7C15);
  output 0 is `$trial_seed` and output 1 + j is variable j. A variable
  takes nothing from the node's generator, so adding one moves no other
  draw. The data line records each trial's seed in a `trial_seed` column
  (`x` and 16 hex digits, text in pandas, R and ysp/table.h; trials.md,
  v0.6), so a data file gives it without a re-run of the hash.

**D9. The data set. DECIDED (2026-10-14): a folder of CSV files and `session.json`.**
- Options: (a) a folder: `trials.csv`, `frames.csv`, `events.csv`,
  `streams/`, `clock.csv` and `session.json`; (b) the same in one zip,
  written at the end; (c) SQLite or HDF5.
- Evidence: the trials writer (trials.md, "The data writer") writes each row to the
  OS when it happens, so a crash keeps every finished row; pandas, R and
  ysp/table.h read its CSV with their defaults. (b) loses a crashed
  session unless it also writes (a). (c) adds a dependency and a reader.
  devices_spec 11.4 lists the content: device rows, event rows, stream
  tables, clock pairs and fits.
- Decision: (a) on a rig; a zip of (a) on the web (2.13).
  `session.json` is canonical JSON written at start and again at close
  with `"closed": true`, so an unfinished session is visible, as the
  trials writer's sidecar does with `closed=1`.

**D10. What a trial row records. DECIDED (2026-10-14).**
- Evidence: the examples write the response's columns
  (`YRSP_DATA_COLS`: onset source, tier, residuals, response tier,
  flags), a count of dropped vblanks over the motion frames (RDK), the
  RDK seed, update count and digest, and the method's level, the
  contrast shown and the estimate (2AFC). jsPsych writes every timeline
  variable by default (`save_timeline_variables`). The writer takes up
  to 256 columns (ysp/trials.h v0.6.0; was 64, gap G10).
- Decision: 2.10 lists the columns. Per-stimulus landing columns
  are written for the stimuli in the template's `record` list (default:
  the response's `from` and any stimulus with a trigger at its onset);
  every other landing is in `events.csv` and every flip in `frames.csv`.

**D11. Flagged frames: record, do not act. DECIDED (2026-10-14).**
- Options: (a) record the tier and flags of every flip and the worst of
  them per stimulus and per trial, and do nothing else; (b) also allow
  `requeue` of a trial whose named stimulus had a dropped or flagged
  frame (`ytr_requeue()`).
- Evidence: rig_spec 8 (proposal of 2026-10-05): "The analysis, not the
  experiment definition, decides what to do with flagged frames." A run
  can require a minimum tier: `yscr_desc.min_tier` sets
  `YSCR_FLIP_BELOW_TIER`. Psychtoolbox users often repeat a trial with
  a missed flip; a requeue changes the trial counts that the analysis
  sees.
- Decision: (a). No automatic requeue. `display.min_tier` refuses a
  start on a path below it and flags frames below it in the data. If a
  requeue is ever added, it is an explicit rule that the definition
  states (a node key that names the stimulus and the flag), never a
  default; the flagged row then stays in the data, marked.

**D12. Versions and migration. DECIDED (2026-10-14).**
- Options: refuse every old version; migrate old versions at load;
  migrate only in the designer.
- Evidence: the pack reader refuses a version it does not know
  (rig_spec 1, principle 4). ysp/json.h refuses unknown keys, so an older
  player meets a newer key as "unknown key", not as a version message.
  A methods section cites the pack ID, so an old pack must still run.
- Decision: `"version"` is one integer, raised for every added
  key or changed meaning. The player refuses a newer version with "this
  player reads up to N". It migrates an older version forward at load,
  one pure step per version, and records the stored bytes' SHA-256 and
  the migrated bytes' SHA-256. Each step has a test that pins a corpus
  of old files to their migrated canonical bytes. A step that cannot
  keep the meaning refuses and names the key.

**D13. Designer state stays out of the file. DECIDED (2026-10-14).**
- Evidence: the hash covers every byte (D2). Node positions in an editor
  or a collapsed panel would change the experiment ID.
- Decision: the designer keeps its view state in the project
  (its folder, or the browser's storage in the web build), not in the
  definition. `note` is the only free text.

**D14. Text from tables is laid out at pack build. DECIDED (2026-10-14).**
- Evidence: rig_spec 5.2: static text is stored as laid-out glyph runs;
  layout belongs to the pack tool and the player. The values of a table
  column are known at build: they are the column's levels. The Stroop
  program lays out every word once at setup and allocates nothing in the
  frame loop.
- Decision: the pack tool lays out every literal text and every
  value a `map` or a table column can give a text stimulus, keyed by
  text and style (gap G9). The player looks up runs; it lays out text at
  run time only for a script.
- Built (pack tool v0.6.0, 2026-10-21; G9): the style is the font,
  face, size, width, line height, alignment, direction and language;
  two stimuli of one style that show one text share one block. The
  player builds the key with the tool's function, `ypak_runs_key()` in
  ysp/pack.h (pack.md 4.5, "The block key").

**D15. Web runs. DECIDED (2026-10-14).**
- Evidence: rig_spec 6: on a participant's machine timing is measured
  and excluded, never controlled, and the exclusion rule is written
  before data collection. Every web frame is tier WEB.
- Decision: a `web` object: `allowed` (default false) and
  `exclusion`, the rule as data (for example a refresh range and a
  maximum fraction of dropped frames). The player records it and the
  self-test's values; the analysis applies it. `min_tier` does not apply
  to a web run.

**D16. Waiting for a control. DECIDED (2026-11-09).**
- Options: (a) a step `{"until": CONTROL}` that splits a template into
  segments; (b) a general state machine of routines (D7's option (b));
  (c) a script.
- Evidence: each of the four tasks of signal_spec.md section 15 waits
  for a hit one to three times in a trial, always in a straight line.
  None branches. D7's `after` already builds a second op table when the
  response ends. `until` is that mechanism, used more than once.
- Decision: (a). The steps split at each `until` into segments. A
  segment is one op table, built when it starts, at the first frame whose
  onset is at or after the hit's time, with `ytl_at()`. An optional
  `timeout_s` on the step ends the trial with the outcome `"timeout"`.
  A wait with no timeout is valid: the operator can stop a session.
  The designer warns about one. D7 still holds for everything else.
  D20 amends this.

**D17. A stimulus property that follows a signal. DECIDED (2026-11-09).**
- Options: (a) a property is bound to a signal for the whole trial;
  (b) the signal and the timeline both write the property, and the later
  write wins; (c) one writer: a `mux` node chooses the property's source.
- Evidence: in `trial_visuomotor` the dot's `visible` follows a signal
  during the return and is a constant during the reach, so (a) fails.
  ysp/timeline.h's rule for a channel is "never both": one driver, so
  (b) would add the case that header refuses. Two tasks choose a color or
  a visibility per frame from a boolean.
- Decision: (c). Two value forms: `{"signal": NAME}`, and `{"when": TEST,
  "then": V, "else": V}`, where TEST is a control's name (its state) or
  `{"signal": NAME, "above": LEVEL}`. A property that any step gives one
  of these forms gets a selector channel on the timeline, a `mux` node
  and one bind row, so a `set` takes effect at its time on the timeline,
  as every step does. Constants stay timeline channels. This needs a new
  `mux` op in ysp/sig.h.

  Note (2026-11-11): "a control's name (its state)" now has a second
  meaning, since D20 calls a node of a trial's chart a state; part 3
  calls a control's boolean its *test* (D27). D17 does not say whether
  `then` and `else` take a `when`: the bimanual reach target needs three
  colors from two tests, so D27 proposes nesting. `above` lowers to
  `detect` `ge`, so a value equal to the level is above.

**D18. Freezing a cursor at a crossing. DECIDED (2026-11-09).**
- Options: (a) a step `{"freeze": CONTROL}`, as signal_spec.md section
  15.2 wrote it; (b) a key on the control, `"freeze_at": CONTROL`.
- Evidence: a step runs on the first frame after the hit, so the frozen
  point would be where the cursor was up to a frame later, at peak speed.
  `trial_visuomotor` shows the point of the sample that crossed, and its
  data files record that point. The shown endpoint and the recorded one
  must be the same.
- Decision: (b). A `latch` op in ysp/sig.h captures its input on the
  sample where the control's test is met and holds it until the next
  trial starts. A second reach inside one trial is out of scope until a
  task needs it.

**D19. What keeps its state across trials. DECIDED (2026-11-09).**
- Options: (a) everything resets at a trial's start, and a role can set
  `"keep": true` (signal_spec.md section 15, finding 12); (b) a role's
  adapter never resets at a trial boundary, the controls do, and a step
  recenters a relative role; (c) a setting per control.
- Evidence: a hand does not jump between trials. A reset of a relative
  adapter moves the cursor while the hand stays. Neither ported program
  resets per trial: `trial_visuomotor` calls `ysig_reset()` for the first
  trial only and `trial_bimanual` when both mice are placed.
- Decision: (b). A new step `{"recenter": ROLE, "to": POINT}` places a
  relative role; the loader refuses it on an absolute role. This needs
  two calls in ysp/sig.h, both journaled: a reset of the experiment's
  nodes only, and a recenter of one role. It replaces finding 12's
  `"keep"`.

  Note (2026-11-11): the loader does not know the adapter. A
  `position2d` role with `allow_relative` can get an absolute adapter (a
  tablet). D21 and part 3 (3.5) propose: the loader refuses `recenter` on
  a role that cannot be relative; the player skips it on an absolute
  adapter and counts the skip in `session.json`.

**D20. A trial as named states with exits. DECIDED (2026-11-09). It amends D16.**
- Options: (a) D16's straight line of segments; (b) named states, each
  with exits, where `until` is the shorthand for "exit to the next
  state"; (c) full statecharts, with nested and parallel states, as in
  Stateflow; (d) a script.
- Evidence: D16's `timeout_s` is already a branch. The four tasks of
  signal_spec.md section 15 do not branch, but they were chosen for their
  signal paths. Common tasks do: a fixation break that aborts or retries,
  and a trial that ends on an early press (examples_findings F3). A
  designer draws a trial as a chart. D7 refused a state machine because it
  needs transitions, conditions and a scheduler; D16 already adds the
  scheduler, and the conditions here are only hits and elapsed times.
  Nothing has parsed format version 2 yet, so nothing needs migration.
- Decision: (b).

  ```json
  "states": [
    { "name": "fixate", "steps": [{ "on": "fix" }],
      "exits": [{ "on": "held", "to": "cue" },
                { "after_s": 5, "to": "end", "outcome": "timeout" }] },
    { "name": "cue", "steps": [{ "on": "cue" }],
      "exits": [{ "on": "broke", "to": "fixate" },
                { "after_s": 0.5, "to": "go" }] },
    { "name": "go", "steps": [{ "on": "target" }, { "until": "arrived" }] }
  ]
  ```

  1. A state runs its steps. A state with no `exits` goes to the next
     listed state when its steps end, and the last one ends the trial.
     `{"until": C}` inside the steps is D16's form: the shorthand for a
     split into two states joined by one exit.
  2. An exit is `on` a control's hit, or `after_s` (above 0) from the
     state's first frame's onset, or instant: it has neither, and may have
     `"if": "$flag"`. `to` is a state's name or `"end"`. `outcome` sets the
     trial's outcome.
  3. A state arms the controls its exits name, at its entry. A hit from
     before the entry does not count.
  4. A frame tests the exits. When more than one `on` or `after_s` exit
     has fired, the earliest time wins, then the order in the list.
     Instant exits are tested when the state starts, in list order, before
     it waits for anything, and the first that is true is taken.
  5. A frame can pass through several states. The state after a timed
     exit starts on the first frame whose onset is at or after the exit's
     time (D16). If that state has no step that waits (`wait_s`, `until`,
     `then`, an `at_s` above 0) and an instant exit is true, or it has no
     exits, the next state starts on the same frame. Their steps land on
     that frame in order, and a later `set` of a property wins, by the
     timeline's rule for a channel.
  6. A cycle is valid: a retry needs one. Every cycle must contain an exit
     that waits (`on` or `after_s`), and the loader refuses a cycle of only
     instant exits, also when they have an `if`. So a chain in one frame
     ends within the number of states, and there is no limit to set. The
     designer warns about a cycle that has no timeout.
  7. The response stays at the template's level (2.6): it spans states.
     An exit can name it: `{"on": "response"}`. An exit on an early press
     needs F3 in ysp/response.h.
  8. A run records each state's name, entry onset, the exit taken and that
     exit's time, as one stream.
  9. Names: stimuli, controls, states, named clicks and flags share one
     namespace per template, and a clash is refused at load. Variables
     stay as D6 has them: flat and read-only, known at the trial's start.
  10. Flags are the one thing a trial can change. A template lists them
     in `"flags"`. Each is a boolean, false at the trial's start. The step
     `{"flag": NAME, "value": BOOL}` sets one, and `$NAME` reads it in
     later states. Each flag is a column of the trial's row. A flag has no
     scope but its trial. Any other value that changes during a trial,
     a counter among them, is a script.

  ```json
  { "flags": ["broke_once"],
    "states": [
      { "name": "note_break", "steps": [{ "flag": "broke_once", "value": true }],
        "exits": [{ "if": "$give_warning", "to": "warn" }, { "to": "fixate" }] }
    ] }
  ```

  11. Shared exits. The template's `"exits"` are exits that several states
     have, so a task does not repeat one. Each has `"in"`, the list of
     states; it is required. A shared exit is one of each listed state's
     exits and arms with them. It comes after the state's own exits in the
     list order of rule 4. It is `on` or `after_s`: an instant shared exit
     is refused.
  12. `"max_visits": N` on a state, with `"over": {"to": STATE, "outcome":
     VALUE}`, limits how many times one trial enters that state. Entry
     N + 1 runs none of the state's steps and goes to `over` instead, on
     the same frame. A cycle still needs an exit that waits (rule 6).

  ```json
  { "exits": [{ "on": "broke", "to": "fixate", "in": ["cue", "delay"] }],
    "states": [
      { "name": "fixate", "max_visits": 3, "over": { "to": "end", "outcome": "too_many_breaks" },
        "steps": [{ "on": "fix" }], "exits": [{ "on": "held", "to": "cue" }] }
    ] }
  ```

  Nested states and parallel states wait for a task that needs them. The response, the graph and the stimuli
  already run side by side.

  Note (2026-11-11): part 3 found six points that these rules leave
  open, and proposes each:
  - Rule 1: as the shorthand of two states joined by one exit, `until`
    arms its control at the first state's entry, so a hit during the
    steps before `until` ends them; D16 says the sequence waits at
    `until`. D35 (h): the wait is a state of its own.
  - Rule 3, "at its entry": a state has an entry time (the exit's time)
    and an entry frame. `trial_visuomotor` arms at the hit's time,
    between frames. D35 (b).
  - Rule 4, "A frame tests the exits": an arm at a hit's time needs the
    exit taken when the hit is drained, before the next sample. A hit
    that a frame finds needs a second `ytl_evaluate()` for the next
    state's steps to land on that frame (rule 5). D35 (d), 3.11.
  - Rule 7: `after` and `response_ends_trial` have no meaning among
    states as written. D34 (e).
  - Rule 9: the namespace also needs the signal roles and the signal
    nodes, and the reserved names `end` and `response`; a flag is read as
    `$NAME`, so it cannot have a variable's name. 3.9.
  - Rule 2: an exit's `outcome` has no default. D36 (decided).

  Amendment (2026-11-11, the user), to rule 5 and to D16's timing: an
  `after_s` exit and the end of a state's steps land by the timeline's
  lead rule, as every other timed op does (`ytl_window()`, default lead
  half a frame: the nearest frame). A hit keeps D16's rule: the next
  state starts on the first frame whose onset is at or after the hit.
  Reason: under never-early rounding, a predicted onset's noise puts
  about 12% of frame-aligned changes a frame late (ysp/timeline.h,
  QUANTIZATION; docs/timeline.md). This amends rule 5 as D20 amends D16;
  the text above is unchanged. 3.11 applies it.

  DECIDED (2026-11-12, the user; format finding F40 of experiment.md),
  "min one frame", qualifying the amendment's lead rule for timed exits:
  a timed exit (`after_s`, and an until's `timeout_s`) is never taken on
  its state's entry frame. It lands on the later of its lead-rule frame
  and the frame after the entry frame. For an until's timeout, the entry
  frame is the wait's own entry frame (rule 9 makes the wait a state of
  its own). Only instant exits leave a state within its entry frame. The
  exit keeps its time: the state row's `end_s` is the exit's time, and
  the next state's entry frame is the frame the exit lands on. So every
  cycle advances the clock, and an `after_s` of half a frame or less
  takes one frame. The cycle rule (rule 6, F26) needs no change: an
  `after_s` exit already counts as one that waits.

  DECIDED (2026-11-12, the user; format finding F26 of experiment.md), to
  rule 6: an `on` exit, own or shared, and an `until`, on a region whose
  `stay_s` is 0 (left out, or a literal 0) is met at its arm while the
  region's test holds (`entry` `now`, G16), so it does not count as an
  exit that waits. A cycle whose only waiting exits are such region exits
  is refused at load by name, and the message says to give the region
  `stay_s` above 0. A `stay_s` from a variable counts as one that waits.
  The player keeps its stop after 64 state changes at one time as a
  safety net that a loaded file does not reach.

  Completed (2026-11-12): what counts as met at its arm is every control
  the player lowers with entry `now`: a region whose `stay_s` rounds to 0
  ns (one rule in the loader and the player), and a `signal_lost` (3.7's
  "hits when the test becomes true" is read as: the test is true from its
  arm when the signal is already lost, so the hit is at the arm, entry
  `now`). A region whose `stay_s` is a variable is refused when a leaf's
  known levels of the variable hold 0; a value only a session gives (a
  session field) is refused by the player at the trial's start, by name.

  Implementation note (2026-11-12, ysp/experiment.h 0.5.0): one rule
  replaces the walk of 0.4.0 and the player's trial-start check. Each
  waiting edge (an `on` exit, own or shared, or an `until`, on a
  control) is SURE or MAYBE:
  - MAYBE: a `signal_lost`; a region whose `stay_s` is left out or
    rounds to 0 ns; a region whose `stay_s` is not a literal, unless
    every value it takes in every leaf of the template is known at load
    and rounds above 0 ns. A session field, a `uniform`, a jitter, or
    any other value known only at run time is MAYBE.
  - SURE: every other waiting edge, and every `after_s` exit.

  A no-exit state's end of steps is a waiting edge only when one of its
  `until` steps is SURE (finding F5). The loader finds the strongly
  connected parts of each template's graph of instant exits, `over`,
  steps' ends and MAYBE edges, and refuses each cycle among them by name
  with the MAYBE edge's reason. The rule is conservative: a session
  field's `stay_s` on a cycle with no other SURE wait is refused at load,
  whatever the operator gives. Since no loaded cycle can move at one
  time, the player's stop is an internal guard sized from the template
  (its runtime states, its `over` rows and a margin), not 64.

  DECIDED (2026-11-12, the user; format finding F34 of experiment.md),
  "wait like version 1", qualifying 3.11 rule 10 and rule 7 above:
  1. The exit to `end` that `response_ends_trial` adds to every state
     does not make a state "a state with exits": rule 10 counts the exits
     the author wrote, own and shared. A state with none goes on when its
     steps end.
  2. A response's end, a press or its deadline, takes the `on:
     "response"` exits: own, shared and the one `response_ends_trial`
     adds. On the deadline the exit's outcome is `"timeout"` unless the
     exit gives its own (D36: the latest outcome set wins).
  3. A trial whose states reach `end` while the response's window is open
     waits for the response's end, as version 1's `after` starts at the
     later of the events' end and the response's end (2.5); then the trial
     ends. The window is open when its `from` was shown, or a state's
     table that the trial ran shows it and an exit has not removed it, and
     the response has not ended. A `from` that the trial never shows (its
     state was not visited) opened no window: nothing waits, and the
     outcome is as with no press (`"timeout"`, or an exit's). A window
     that a press does not end (`response_ends_trial` false) and that has
     no deadline cannot end on its own; the trial's end closes it, as
     before (the player's reading, as the decision does not say).

  DECIDED (2026-12-31, the user), beside F34: an `on` of the response's
  `from` that loses to a later step (3.11 rule 7) before a frame draws it
  gives no reaction time. The response times out at its normal deadline.

  DECIDED (2027-01-01, the user), on such a response with no
  `duration_s`: it stays open.
  - With no `duration_s`, a lost `on` ends nothing, and a later step that
    shows `from` opens the window. A press or a movement before that is no
    response to `from`: it gives no onset and no RT. If it would end a
    window that opened at the lost `on` (`minimum_valid_rt_s`,
    `max_responses`, `wait_for_key_release`), it takes the current state's
    exit on the response (own, shared, or the one that
    `response_ends_trial` adds), and the response has ended with outcome
    `"timeout"`. In a state with no such exit it does nothing. So one press
    before `from` shows is not enough for a trial that shows it later: the
    window waits for a new press. The times decide, also when late input
    lets the player find that exit only after `from` has shown and a press
    has answered it: the earlier press ends the response, with no onset
    and no RT.
  - With no `duration_s`, the response also ends, with outcome
    `"timeout"`, when the states reach `end` or the events are done, or,
    if an `on` of `from` still waits then, when the last one loses. So the
    trial's end and `after` do not wait for it. A state whose only exit is
    on the response waits for a press, as it does with no lost `on`.

  DECIDED (2027-01-01, the user): a state never takes a response, a movement
  or a key, made before that state started.

  NOT DECIDED by the user, the player's readings of that rule:
  - It is rule 3 above for the response.
  - The trial's row keeps the response and its reaction time.
  - A state has started at the earlier of its entry time (3.11 rule 1) and
    its entry frame's onset, since the lead rule can show a state up to half
    a frame before its entry time. A response at that time counts.
  - A response can be made while a state with an exit on the response was the
    current one, and be known only after the state was left: the lead rule
    took a timed exit before the poll that brings the response, or its
    onset's flip record was not in yet. The exit that was taken stands (3.11
    rule 4), and the state that is current then takes the response. Else no
    state would, and a trial with `response_ends_trial` could wait for ever.
  - The same rules hold for the deadline that ends the window.

  NOT DECIDED by the user, the player's reading of rule 3's other end: a
  control that a state's exits name has hits until the time the state is
  left, that time included. So one report that meets two exits of a state is
  a hit of both controls, for a column and for a movement's `from`, and rule
  4's list order decides which exit is taken. A later hit is none, unless the
  next state names the control too.

  NOT DECIDED by the user, the player's readings of the rest:
  - The deadline of such a response counts from the onset of the frame
    where that `on` landed. A second lost `on` does not start it again.
  - If a step shows `from` before the response has ended, that frame is
    the onset, and the window and its deadline count from it. A later
    one opens no window.
  - Only steps count. A value form of `visible` that hides `from` does
    not change its onset or the window.

  DECIDED (2026-11-13, the user; format finding F41 of experiment.md),
  "clamp to entry", qualifying rule 2 and the F40 note above: a timed
  exit's time is the later of its entry frame's onset plus its duration
  and the state's entry time. This holds for an `after_s` exit (the
  state's entry: the time of the exit that led to it, 3.11 rule 1) and
  for an until's `timeout_s` (the wait's entry: the end of the steps
  before the `until`). A state entered between frames can have an entry
  frame whose onset is before its entry (the lead rule puts a timed
  change on the nearest frame), and the onset plus a short duration can
  then fall before the entry; such an exit is taken at the entry, so no
  state row ends before it starts. The frame the exit lands on is
  unchanged (the lead rule and F40). The loader needs nothing: it knows
  no display rate, and F26 already counts every `after_s` as a wait.

  DECIDED (2026-11-15, the user), "wait for complete input", for input
  that reaches the player after its stamp (a late report): the player
  takes a hit, as an exit or as a recorded hit, only when the input is
  complete up to the hit's time for every role that feeds the hit's
  control. Exits and state changes lag by the lateness; the drawing does
  not lag; every recorded time stays exact. This qualifies:
  - The amendment's hit clause above (and 3.11 rule 2): the next state
    starts on the first frame whose onset is at or after the time the hit
    became final, that is, at or after both the hit's time and the poll
    that completed the input up to it. A timed exit lands on the later of
    its lead-rule frame and that frame. The F40 and F41 notes hold with
    this entry frame. The entry time stays the exit's time (3.11 rule 1).
  - Rule 4 and 3.11 rule 4: the earliest time wins, then the list order,
    among the candidates whose times the input is complete to. A timed
    exit, a steps' end or a response's end that the frame reaches waits
    while a hit at or before its time can still come. 3.11 rule 4's last
    sentence (a later report does not undo a taken exit) no longer
    arises within a role's bound.
  - 3.11 rule 8: steps of the old state that landed between the exit's
    time and its take were shown and stay; the rest are removed.
  - 3.13: a signal-choice collector gets the movements' events and its
    arm in time order, up to the complete time, and judges its deadline
    on it.
  When every role's bound is 0 (arrival-stamped devices: evdev, keys),
  nothing waits and these rules read as before. How "complete" is
  measured, where each role's bound comes from, and the data that shows
  the lag: docs/player.md, "Explanation: late input, and exits that wait
  for it".

D16 to D20 add keys and change what a step can
do, so they are format version 2 (D12).

### 1.4 Gaps in the C APIs

Found while mapping the four examples (2.14). The size is the change in
the header.

| Id | Gap | Header | Needed by | Size |
|---|---|---|---|---|
| G1 | CLOSED in ysp/timeline.h v0.8.0: a TRIGGER op's `ch` is its trigger channel and the fired event's `target` (`YTL_TRIGGER_CH(ch, code)`, `ytl_trigger_ch()`); `ytl_trigger()` and `YTL_TRIGGER()` give channel 0. Was: `ytl_trigger()` and `YTL_OP_TRIGGER` took a code only; the builder wrote target 0, so an op table could not say which trigger channel (role) fires. | ysp/timeline.h | EEG example, two output roles | Small: TRIGGER takes `ch` as its target |
| G2 | CLOSED in ysp/rigfile.h v0.5.0 (2026-10-21): the profile's `view` (`distance_mm`, `width_mm`, `width_px`: the eye to the screen's center, the lit image's width and the pixels across it) and `yrig_ppd()`, the pixels per degree at the center by ysp/gfx.h's YGFX_DEG expression. A `ygfx_view` for a drawable w pixels wide has `width_mm` = w * `width_mm` / `width_px`, so a window gets the degrees of the full screen. A profile without `view` writes and hashes as before; adding or changing one changes `yrig_hash()`. `rigfile_profile --view` writes it. The 2AFC program reads it (`--rig NAME`, `--rig-dir DIR`) and falls back to nominal geometry flagged in its meta. Was: the rig profile had no viewing geometry, and the 2AFC program hard-coded `PPD_DISTANCE_MM` and `PPD_MM_PER_PX`. | ysp/rigfile.h | Every `deg` definition | Done |
| G3 | CLOSED in ysp/trials.h v0.6.0 (2026-10-21): `desc.vars[]` of `ytr_var_choice(name, values, n)` draws one of n texts per trial from the trial's own stream of `desc.seed` and the trial index (D8; the hash is pinned and checked against a second implementation), writes it in the data line, and `ytr_restore()` and a snapshot (format 5) give it again; `ytr_var()`, `ytr_var_text()`, `ytr_trial_seed()`; rules text `var NAME choice V V ...`. A variable takes no draw from the session's generator, so no other draw moves. The 2AFC program draws its side this way. Was: jitters were durations only, and the 2AFC side came from the program's own generator. | ysp/trials.h | `vars` with `choice` | Done |
| G4 | CLOSED in ysp/trials.h v0.6.0 (2026-10-21): `weight COLUMN` is each row's count per repetition, times `reps` (the text's or the desc's), as OpenSesame's weight is per cycle; `cond_reps` beside `reps` is refused, since reps was ignored there. The Stroop program's rules say `weight weight` and `reps N`, and its C product is gone. Was: nothing multiplied the weight by `reps`. | ysp/trials.h | Stroop | Done |
| G5 | CLOSED in ysp/color.h v0.4.0 (2026-10-21): `ycol_michelson(cx, m, dir, bits, &r)` gives ysp/gfx.h's contrast for a Michelson contrast in light (`r.scene`), the largest one in gamut (`r.max`), the output codes of the peak and the trough (`r.peak`, `r.trough`) and the Michelson contrast of their light (`r.shown`). A contrast past the gamut is reported (`r.gamut`), not clipped. Luminance comes from the readings alone, so a photometer's calibration is enough. The 2AFC program uses it; against its old arithmetic, 0 of 2406 codes differ and every value is within 1.1e-16. Was: no call did this; the 2AFC program had about 20 lines with `ycol_output_code()`. | ysp/color.h | `{"michelson": ...}` | Done |
| G6 | CLOSED (2026-10-21). Every header that has a desc a definition sets exports its table, and every table has one row shape: `name, type, min, max, def, unit, doc, values`, where `values` is the "name=value" pairs of an `enum` or `enum[]` row (lower-case C suffixes, in value order) and NULL for any other type. The methods: `yst_params()` (ysp/stair.h 0.3.0), `yqst_params()` (ysp/quest.h 0.7.0), `yaep_params()` (ysp/aep.h 0.16.0). The timeline: `ytl_op_params(kind, &n)` and `ytl_desc_params()` (ysp/timeline.h 0.8.0). Response: `yrsp_params()` (ysp/response.h 0.6.0). The device families: `ydev_params(family, &n)` (ysp/device.h 0.4.0). gfx's stimulus fields: `ygfx_params()`, `ygfx_enum_params()` and the others (ysp/gfx.h 0.16.0). The rest gained `values` on 2026-10-21: `yscr_params()` (ysp/screen.h 0.9.0), `yau_params()` (ysp/audio.h 0.7.0), `ycol_desc_params()` (ysp/color.h 0.3.0), `yol_*_params()` (ysp/outline.h 0.4.0), `yvid_params()` (ysp/video.h 0.5.0), `yrdk_params()` (ysp/rdk.h 0.3.0) and `ygfx_desc_params()` (ysp/gfx.h 0.17.0). Each header's test checks its rows against its desc and its C enums; `tests/adapt/param_tables_test.c` checks every table against the shared rule (conventions.md, "Parameter tables"). | those headers | The loader's key check and the designer's panels from one source | Done |
| G7 | CLOSED in ysp/json.h v0.2.0 (2026-10-21). Was: the canonical writer wrote a number's source text; only `yjs_new_fixed()` and `yjs_new_int()` made canonical numbers. Now every number is written as its exact value in one spelling, and `yjs_format_double()` gives a double's shortest round-trip decimal, the same bytes on MSVC, MinGW, gcc and emcc (json.md). | ysp/json.h | D2 | Done |
| G8 | CLOSED in ysp/device.h v0.5.0 and ysp/response.h v0.7.0 (2026-10-21): a response rule (`ydev_rule`, the box's `desc.rule`) writes the response's code on the input's reader thread, its window and choices from the collector (`yrsp_rule_arm()`, `yrsp_rule_window()`, `yrsp_rule_choices()`); the record has `YDEV_OUT_RULE` and the press's t. A code that the final response does not match (an anticipation once the final onset came, a late press, another choice, a press the collector refused, a response without its code) sets `YRSP_R_SENT_MISMATCH` in the row's `rsp_flags` (`yrsp_rule_sent()`). Measured (`examples/device/response_lag.c`, in-process box and output, Windows 11, i7-1360P, the timing guard): press stamp to write start p50 8.8 ms, max 16.7 ms through a 60 Hz frame loop before; p50 5.2 us, p99 19.3 us, max 38.7 us through the rule (600 presses each). A real box adds its USB delivery and write on both paths. Was: a response-driven output waited for the frame loop to see the response, up to a frame after the press. | ysp/response.h, ysp/device.h | Response triggers (EEG) | Done |
| G9 | CLOSED in the pack tool v0.6.0 (2026-10-21). The tool reads the experiment entry; when it is a version 1 definition, every text its `text` stimuli can show goes into one GLYPHRUNS entry named after the experiment entry (`experiment/main.json` gives `experiment/main.ysprun`), one block per text and style (font, size, width, line height, alignment, direction, language), keyed by both through `ypak_runs_key()` in ysp/pack.h, which the player calls too; stimuli of one style that show one text share the block. A text is a literal, the levels of a string column of any table a node names, a node's `vars` value or choices, or every value of a lookup's map. A glyph runs resource of the same name adds its blocks and fallback fonts. A text known only at run time (a built-in or a session field used directly, a script, a number column, a layout key from a variable) is refused at build by name (pack.md 4.5 and 15). Was: glyph-run blocks were listed by hand in the source description; nothing derived them. | pack tool | D14; Stroop | Done |
| G10 | CLOSED in ysp/table.h v0.3.0 and ysp/trials.h v0.6.0 (2026-10-21): a table and a data file hold 256 columns (`YTB_MAX_COLUMNS`, `YTR_DATA_MAX_COLS`); the header line goes out in pieces, so long names do not hit the row buffer. No allocation in a write, as before; the writer is 38,224 bytes (was 18,760) and a row costs the same per column (docs/trials.md, "Data writer columns"). Was: at most 64 columns. | ysp/trials.h, ysp/table.h | Templates with many recorded stimuli | Done |
| G11 | CLOSED in ysp/trials.h v0.6.0 (2026-10-21): `rate=display` in the rules text (`YTR_RATE_DISPLAY` in C) snaps a jitter to `desc.display_rate_num / display_rate_den`, which the player sets from the screen after `ytr_rules()`; open() refuses the session, naming the jitter, without it. `ytr_format_rules()` writes `rate=display` back; the meta line gives the rate drawn on. Was: `rate=` took a fixed number only. | ysp/trials.h | EEG example (`rate=display`) | Done |
| G12 | Closed (2026-10-21): ysp/stair.h 0.3.0 has `yst_save()` and `yst_open_saved()`, in the form of quest's, aep's and trials' (versioned, checked, a mismatched desc refused, the error in the handle), so a resume no longer replays the staircase's updates. | ysp/stair.h | Resume | Small; closed |
| G13 | CLOSED in ysp/dataset.h v0.1.0 (2026-10-21; docs/dataset.md). The folder, `session.json` (canonical, `"closed": false` until the finish, each rewrite atomic), the four tables and `streams/` through the trials writer, adapters from flip records, inputs, timeline events and clock fits, and the zip for the web. Left to the player: what it puts in `session.json` and which rows it drains from the event ring and the device records. Was: the player's data set (D9) was not built; the trials writer's sidecar is key=value lines. | ysp/dataset.h | D9 | Done |
| G14 | CLOSED in ysp/gfx.h v0.20.0 (2026-11-11): `YGFX_CM` as proposed; units past it are refused. Was OPEN (2026-11-11): ysp/gfx.h has `YGFX_PX` and `YGFX_DEG` only. Proposed: `YGFX_CM`, one scale factor, px per cm = drawable width x 10 / `view.width_mm`, refused without `view.width_mm` | ysp/gfx.h | D23; `trial_bimanual` | Small |
| G15 | CLOSED in ysp/trials.h v0.8.0 (2026-11-11): `ytr_var_walk2d()`, `ytr_var_walk()` and `var NAME walk2d ...` as proposed; the point is a function of the seed and trial indices 0 to i, so a re-queue moves nothing; the snapshot (format 6) keeps the last point; a walk's name is at most 24 bytes. Was OPEN (2026-11-11): no variable depends on the last trial's value. Proposed: `ytr_var_walk2d(name, step, lo_x, hi_x, lo_y, hi_y, x0, y0)` and rules text `var NAME walk2d STEP LO_X HI_X LO_Y HI_Y X0 Y0`: trial i draws angles from a sub-stream of its trial stream until the previous point plus `step` (cos a, -sin a) is inside the box; a leaf's first trial starts at (x0, y0); the snapshot (`ytr_save()`) and `ytr_restore()` keep the last point; the data line gets NAME_x, NAME_y, NAME_from_x, NAME_from_y and NAME_deg | ysp/trials.h | D30; `trial_bimanual` | Medium |
| G16 | CLOSED in ysp/sig.h v0.3.0 (2026-11-11): `entry` `now` (2, `YSIG_ENTRY_NOW`) as proposed; with a hold it is `arm`. Was OPEN (2026-11-11): a `detect` with `hold` 0 that is armed while its test is true gives no hit until the test fails (the CROSSINGS rule). Proposed: `entry` value `now` (2): a test true at the arm is a hit at the arm's time; a detect at frame rate armed between frames tests at the next onset | ysp/sig.h | D35; every region hit with `stay_s` 0: `trial_bimanual`'s `ready` (needed for its data) and `trial_visuomotor`'s `past_target` (no data change) | Small |
| G17 | CLOSED in ysp/sig.h v0.4.0 (2026-11-11): as proposed; the recompute adds no ring entry, and stateful nodes keep their values. Was OPEN (2026-11-11): `ysig_set()` on a stateless node leaves its held value, and its stateless users', at the old parameters until the next sample (docs/sig.md, "The target's color in trial_bimanual"). Proposed: the call recomputes them from their inputs' held values, journaled as now | ysp/sig.h | 3.6; `trial_bimanual`'s block changes | Small |
| G18 | CLOSED for raw mice (2026-11-16): the rig profile's `signals` (ysp/rigfile.h 0.6.0; devices_spec 11.2, "The signal block") and the player 0.13.0's checks, lowering, click binding and data. CLOSED for gaze from an eye tracker role (2026-12-16): the `eye` adapter (ysp/rigfile.h 0.12.0) and the player 0.19.0, in `display_px` or the tracker's own units; a map for Pupil gaze on the display is not built. OPEN for other devices: an absolute device's map (a pen). signal_spec 5.5 proposes one and 11 leaves its schema open, to go in devices_spec 11.2, which has none yet. Needed: per signal role, the device, the adapter's type and units, and its scale per count or its map | ysp/rigfile.h | D21; both acceptance tasks | Medium |
| G19 | OPEN, not needed by a task (2026-11-11): `ysig_frame_in` has one base time for every generator. Proposed when a task needs two generators with different `from`: a time origin per generator | ysp/sig.h | D39 | Small |
| G20 | OPEN, version 3 (2026-11-11): a press choice has no region, and a window cannot end on an early press (F3). Proposed: a rectangle or a circle on `yrsp_choice`; `desc.end_on_early`, `YRSP_R_EARLY_END`, `yrsp_ended_by()` | ysp/response.h | D31; mouse tracking; D20 rule 7 | Small each |

### 1.5 Decisions for version 2 (2026-11-11)

Part 3 is the reference for version 2. Where D16 to D20 do not decide a
point that the reference needs, an entry below decides it. The user
decided D22 and D36 on 2026-11-11, D36 with an amendment, and accepted
every other entry as proposed on the same day. A "Scope" line records a
scope call made on 2026-11-11 before that acceptance. Each entry says whether the two acceptance tasks
(`trial_visuomotor`, `trial_bimanual`) need it, or whether it can wait for
version 3. "A designer learns" names the words and fields that a designer
user must learn for it (signal_spec 15.7, "Words a designer user must
learn").

**D21. Signal roles. DECIDED (2026-11-11).**
- Options: (a) a top-level `roles` beside `devices`, as signal_spec 10
  says; (b) one `devices` set, where a role with `type` is a signal role;
  (c) signal roles inside each template.
- Evidence: the two kinds lower to different structs (a `ydev_desc` and
  a `ysig_role`), and the rig binds them differently (a device, or an
  adapter that ends in the role's value). The rig binds a role once per
  session (devices_spec 11.1), so (c) would bind one hand per template.
  No task has a role that is both an event role and a signal role. Both
  acceptance tasks bind mice as signal roles only.
  `trial_visuomotor` and `trial_bimanual` integrate counts inside bounds
  (the window, or the window's size from the start); their scripts never
  reach the bounds. A designer learns one word, role, if the designer
  shows both sets in one panel.
- Proposal: (a), with one namespace for the names of `devices` and
  `roles`. Keys, adapters and checks: 3.5. A relative role reads [0, 0]
  at the session's start. A role has no bound unless its adapter has
  one. A value that drives a stimulus must be in `display.units`; a
  `workspace_cm` role needs a gain to the display, which version 2 does
  not have. The acceptance tasks use display units, as their C programs
  do. Needed by both acceptance tasks. The gain waits for a task that
  needs workspace units.
- Scope (2026-11-11): no workspace gain in version 2, as proposed. D42
  replaces this scope for a cursor. D43 says what the loader refuses of
  "a value that drives a stimulus must be in `display.units`".

**D22. One coordinate frame, and angles on the screen. DECIDED (2026-11-11).**
- Options: (a) version 1's frame for every unit (the origin at the
  display's center, x right, y down), with every angle that a designer
  sets counterclockwise on the screen; (b) y up for `cm` and `deg`, as in
  PsychoPy; (c) each control states its frame.
- Evidence: version 1's `px` and `deg` are y down: 2.14's Stroop banner
  at `"y": -30` is above the center. (b) changes the meaning of every
  version 1 `y`, and its migration must rewrite values. The C programs
  differ: `trial_visuomotor` uses window pixels from the top-left, y down;
  `trial_bimanual` uses cm, y up. An `affine` angle turns
  counterclockwise on the screen only with y up: `trial_visuomotor`
  writes `-rot_deg` for a counterclockwise turn (start_trial). A mirror
  written as "swap x and y" is a different mirror in a y-down frame.
  Reach studies give a rotation counterclockwise on the screen.
  ysp/gfx.h's `ori` turns clockwise on the screen (gfx.h, COORDINATES).
- Decision: (a), y down for every unit. The one exception is a
  stimulus's `ori`, which keeps ysp/gfx.h's meaning (clockwise on the
  screen) as in version 1. The loader converts a screen angle into the
  frame's (3.4). `trial_bimanual`'s y columns then map with a sign
  change, and `trial_visuomotor`'s x and y with the center's offset
  (3.18). A designer learns nothing new: the panel shows the direction.

**D23. `cm` as display units (finding 14). DECIDED (2026-11-11).**
- Options: (a) `display.units` `"cm"`, from the rig's `view`; (b) cm in
  signal roles only, with stimuli in px; (c) a unit per stimulus.
- Evidence: `trial_bimanual` gives every size in cm (target radius 0.8,
  reach 12, workspace 20 x 20). The rig profile's `view` gives `width_mm`
  and `width_px` (G2). ysp/gfx.h has `YGFX_PX` and `YGFX_DEG`, each one
  scale factor; cm is one more. Without `--px-per-cm` the C program draws
  at a NOMINAL 32 px per cm and says so in its files; the format has no
  nominal geometry (D4). (b) puts two unit systems in one task.
- Proposal: (a), lowered to `YGFX_CM` (G14). A run without `view` is
  refused, as for `deg`. The acceptance run's rig has `width_px` 1024 and
  `width_mm` 320: 32 px per cm, the C program's NOMINAL value. A designer
  learns one more value of a field already shown. Needed by
  `trial_bimanual`.

**D24. The components and their keys. DECIDED (2026-11-11).**
- Options: (a) the five components of signal_spec 15.1, with `distance`,
  `peak`, `signal_lost` and `speed_below` of 15.7; (b) fewer, broader
  components (one `test` with a list of conditions); (c) the graph only.
- Evidence: 15.6 counts what an author sets: the components carry the
  signal path of all four paper tasks, and the gain is in the words, not
  in the count. The acceptance tasks need `cursor`, `region` (with
  `outside`, `speed_below` and `rate`), `movement`, `moving_target`,
  `trace`, `distance` (the return ring) and `peak` (the peak speed).
  Neither needs `signal_lost` or the cursor's `lowpass_hz` and `also`
  (the gaze task). Three details of the C programs force keys:
  `trial_bimanual` tests its holds once a frame (`rate`) and starts
  tracking when the cursor is already in the target (a hit at the arm,
  G16); `trial_visuomotor` measures its movement onset from where the
  hand was at the hold's end, and `trial_bimanual` from the start's
  center (`origin`).
- Proposal: (a), with the keys of 3.7. A `movement` is a response choice
  only: its hit is the response. `signal_lost` is specified for the gaze
  task and can wait. `lowpass_hz` and `also` wait for a gaze task. A
  designer learns eight component names, and for each control what it
  gives: a value, a test, hits (3.7). Needed by both acceptance tasks,
  except `signal_lost`.

**D25. Shared controls. DECIDED (2026-11-11).**
- Options: (a) a top-level `controls`, as `stimuli` are top-level; (b)
  a control repeated in each template; (c) a template that includes
  another's controls.
- Evidence: `trial_bimanual`'s two templates repeat one `cursor` with 7
  values (15.7, "Repeated controls"). A control's variables are read per
  trial, as a stimulus's are, so a shared control costs nothing at run
  time: each template's graph gets its own copy of the nodes.
- Proposal: (a). A template's control cannot have a top-level control's
  name. A designer learns that a control, as a stimulus, can sit at the
  top level. Needed by `trial_bimanual` (or it repeats the cursor).

**D26. The graph view, `signals`. DECIDED (2026-11-11).**
- Options: (a) `signals` in version 2, restricted to the ops that a
  definition can write; (b) wait for a task that the components cannot
  write; (c) every op, sources included.
- Evidence: neither acceptance task needs it. Without it, a need that no
  component has becomes a script or a new component. signal_spec 10 and
  15.1 put the graph under the components as the advanced view. Sources,
  binds, records and emits are what the components and the rig already
  write; a source in a definition ties it to a device (5.5).
- Proposal: (a), 3.8. It can wait for version 3: adding it then is one
  version step and no migration. A designer learns nothing until they
  open the graph view.
- Scope (2026-11-11): (b). `signals` waits for version 3; version 2
  refuses the key, and 3.8 keeps the sketch for version 3.

**D27. Where the value forms go. DECIDED (2026-11-11).**
- Options: for `{"signal": ...}` and `{"when": ...}` beyond a step's
  `set` (D17): (a) also in `columns` and in a region's `center`; (b) in
  every key; (c) only in `set`. For `then` and `else`: (d) a `when`
  inside them; (e) constants only. For a lane: (f) `NAME.x`; (g) a
  `lane` key.
- Evidence: finding 15 needs a value and a test in a column
  (`peak_speed_cm_s`, `fast`). Finding 7 needs a center that moves. The
  bimanual reach target is white, then yellow or blue: three values from
  two tests, so (e) cannot draw it. Section 10 already writes
  `{"signal": "cur.x"}`. D17 says a control's "state"; D20 uses "state"
  for a node of a trial's chart, so one word has two meanings for a
  designer user. (b) puts a per-frame value into keys that are read once
  (a texture, a method's grid).
- Proposal: (a), (d), (f), with an element of a point that may be a
  variable; the reference calls a control's boolean its *test* (3.7,
  3.10). A designer learns "follows" (a signal), "when ... then ... else",
  and the word test. Needed by both acceptance tasks.

**D28. A region centered on a signal (finding 7). DECIDED (2026-11-11).**
- Options: (a) `distance` with two inputs, then a `detect` on its lane;
  (b) a `detect` whose center is a second input (a ysp/sig.h change);
  (c) `diff`, then a `detect` on the norm.
- Evidence: ysp/sig.h v0.2.0's `distance` takes a second input of the
  same lanes. (a) and (c) need no header change. (b) makes `a.x` and
  `a.y` mean two things. A hit's value must be the tested position, not
  the distance; it comes from the ring of `of` at the hit's time.
- Proposal: (a), with no header change. Needed by `trial_bimanual`
  (`inside`).

**D29. Random values per block (finding 8, F23). DECIDED (2026-11-11).**
- Options: (a) a `vars` draw per run of a node, `{"uniform": [lo, hi],
  "n": N, "per": "node"}`, drawn by the player from the node's seed; (b)
  per-block variables in ysp/trials.h (F23's proposal); (c) a table
  column with values fixed at pack build.
- Evidence: `trial_bimanual` draws 14 phases per block, the same for
  each trial of the block. In the definition each block is one leaf, so
  a draw per run of the node is a draw per block. D8 seeds each node's
  generator from S, the node's path and its iteration; a separate stream
  from that seed moves no trial's draw. (b) is needed only when one leaf
  holds several blocks (`block_size`). (c) gives every participant the
  same phases. `trial_bimanual` has six tracking leaves that draw the
  same 14 phases; written per leaf, a designer copies them six times.
- Proposal: (a), 3.14, also on a container, where each leaf under it
  draws from its own seed. (b) waits for a task with blocks inside one leaf;
  its change is `desc.vars[]` entries with a block scope in ysp/trials.h,
  drawn at a block's first trial and restored by `ytr_restore()`. A
  designer learns "uniform" and "once per block". Needed by
  `trial_bimanual`.

**D30. A chained target, `walk2d` (finding 9). DECIDED (2026-11-11).**
- Options: (a) a variable kind in ysp/trials.h; (b) a draw of the
  player's own; (c) a script.
- Evidence: each reach of `trial_bimanual` starts at the last target
  (new_target). The value depends on the previous trial, so a resume
  must give it again: `ytr_restore()` and a snapshot carry the trial
  variables (G3), and a draw that the player makes outside them would
  not resume. A draw repeats until the point is inside the workspace,
  so it takes a variable number of outputs. It depends on the last
  target only, not on the hand (15.7), so it is no script.
- Proposal: (a), G15, with the format's form in 3.14; also on a
  container, as D29. A designer learns
  "each target a step from the last, inside a box". Needed by
  `trial_bimanual`.

**D31. A press inside a stimulus, `click_in` (finding 10). DECIDED (2026-11-11).**
- Options: (a) a choice `{"click_in": STIMULUS, "name": N}`, with the hit
  test in ysp/response.h; (b) the hit test in the player.
- Evidence: only the mouse-tracking task needs it. A press carries its
  x and y; the collector already filters a choice by kind, device and
  control.
- Proposal: (a), in version 3. The change: `yrsp_choice` gains a
  rectangle or a circle in window coordinates, and a press outside it is
  not that choice. F3 goes with it (`desc.end_on_early`,
  `YRSP_R_EARLY_END`, `yrsp_ended_by()`), for D20 rule 7's exit on an
  early press. Not needed by the acceptance tasks.
- Scope (2026-11-11): deferred to version 3, as proposed.

**D32. Roles bound by a click (finding 11). DECIDED (2026-11-11).**
- Options: (a) a node `{"assign_roles": [...], "by": "click"}`; (b) the
  rig profile binds each mouse by its device path; (c) the operator
  binds in the runner.
- Evidence: `trial_bimanual` asks for a click of each mouse. Two mice of
  one model have one vendor and product id, but each has a stable path
  on Linux (evdev `by-path`). No data column depends on how a role was
  bound, and `--sim` feeds each role.
- Proposal: (b) in version 2; (a) waits for version 3 and needs F24
  (`yscr_device_name()`). Not needed by the acceptance tasks.
- Scope (2026-11-11): deferred, as proposed.

**D33. Columns from controls (finding 15). DECIDED (2026-11-11).**
- Options: (a) four column forms: `{"hit": ...}`, `{"time": ..., "from":
  ...}`, `{"signal": ...}`, `{"when": ...}`; (b) traces only, and every
  value in the analysis.
- Evidence: the acceptance programs write a crossing's time, the hand at
  the crossing, a peak speed, a fast flag and the hand whose report
  crossed. Each is one value that the graph or the collector holds.
  Angles, the MSE, the alignment matrix and frequency responses are
  arithmetic over a trace (15.7: arithmetic stays in the analysis).
- Proposal: (a), 3.15, and the column `rsp_role` for a response with
  signal choices. A column whose name ends in `_s` holds seconds (D4), so
  a speed column is `peak_speed`, not the C programs' `peak_speed_px_s`. A designer learns that a column can show a control's
  time, value or test. Needed by both acceptance tasks.

**D34. A response whose choices are signals. DECIDED (2026-11-11).**
- Options: for the role: (a) no `role`, as each choice's `movement`
  names its input; (b) `role` required. For when the window opens: (c)
  at the movement's `from`; (d) at the trial's first frame. For
  `response_ends_trial` with `states`: (e) a shared exit to `end`; (f)
  refused.
- Evidence: 15.7: "A response whose choices are signals has no role".
  `trial_visuomotor` arms its collector at the hold's end and measures
  the onset distance from the hand there; `trial_bimanual` arms at the
  target's onset and measures from the start's center. D20 rule 7 keeps
  the response at the template's level, and `after` has no place among
  states. jsPsych users know `response_ends_trial`.
- Proposal: (a), (c), (e), 3.13. `response_ends_trial` defaults to
  `false` for signal choices: a movement onset starts a reach, it does
  not end it. A designer learns that a movement can
  be a response. Needed by both acceptance tasks.

**D35. When a state arms, and when an exit is taken. DECIDED (2026-11-11); it specifies D20 rules 1, 3, 4 and 5.**
- Options: for the arm: (a) at the entry frame's onset; (b) at the time
  of the exit that led to the state. For the exit: (c) at a frame (D20
  rule 4 as written); (d) when the player drains the hit, after each
  event it feeds and after `ysig_frame()`. For a region whose test is
  already true at the arm: (e) ysp/response.h's CROSSINGS rule (no hit
  until the test fails); (f) a hit at the arm. For `until`: (g) the
  steps before it and the wait are one state; (h) the wait is a state of
  its own.
- Evidence: `trial_visuomotor` arms its crossing detect and its collector
  at the hold's hit time, between frames. One frame's poll holds many
  samples (8 kHz at 60 Hz: 133), and a detect armed at the next frame
  would not test those between the hit and the frame. `trial_bimanual`
  starts tracking on the first frame that has the cursor in the target
  and still, also when it was there before the wait began. ysp/sig.h's
  detect keeps a crossing that is true at the arm from being a hit (G16).
  D16 says the sequence "waits" at `until`; with (g) the control is
  armed at the state's entry, before the steps that precede `until`, and
  a hit during those steps ends them early. `trial_visuomotor` feeds
  each report, then drains the graph's hits and arms, then feeds the
  derived events to the collector (trial_visuomotor.c:299-305), so the
  collector's DISTANCE origin is the cursor before the arming report
  (response.h:1817-1821). Two mice's reports can drain out of time
  order.
- Proposal: (b), (d), (f) for every region named by an exit, and (h);
  3.11 pins the per-event order and feeds each poll's events in time
  order. With (f) every region's hit `detect` with `stay_s` 0 uses
  `entry` `now` (G16), `trial_visuomotor`'s `past_target` too; its test
  is false at its arm, so its hits do not change.
  A designer learns nothing new: the chart behaves as drawn. Needed by
  both acceptance tasks.

**D36. A trial's outcome with states. DECIDED (2026-11-11), amended.**
- Options: (a) the outcome of the exit that reached `end`, else version
  1's rule from the response, else `"done"`; (b) an outcome required on
  every exit to `end`; (c) `"done"` always; (d) the latest outcome that
  any exit or `over` set in the trial.
- Evidence: D16 and D20 give an exit an `outcome` but give no default.
  A trial of either acceptance task ends through its steps, with no
  outcome. `trial_visuomotor` passes 1 to `ytr_update()` for every
  trial; version 1 passes `YTR_INVALID` for a trial with no response,
  which a leaf with no tracks and no `requeue` does not run again. A
  fixation break that goes back to `fixate` is an outcome a task may
  want to count and run again.
- Decision (the user amended the proposal, which refused an outcome on
  an exit not to `end`): (d). Any exit, and `over`, may set an outcome;
  the latest one set in the trial wins. Without one, version 1's rule
  from the response applies, then `"done"`. A template's
  `requeue_outcomes` (an array) makes a trial whose outcome is in it
  invalid: `ytr_update()` gets `YTR_INVALID`, and a node with `requeue`
  runs it again (`ytr_requeue()`). Else `ytr_update()` gets the
  template's `outcome` (2.5), 1 by default with `states` and no
  `key_answer`. This keeps D20 rules 2 and 12 as written. 3.11.
- DECIDED (2026-11-11, the loader's reading F16 of experiment.md): the levels of `$outcome` in a template with states, or
  with an `until` that has `timeout_s`, are every outcome an exit or an
  `over` can set (a literal's text, a variable's or a lookup's levels),
  `"timeout"` of an `until` with `timeout_s`, and, only where a trial can
  reach `end` with no outcome set, the response's levels (`correct` and
  `wrong`, or `responded`, and `timeout`) or `"done"` with no response.
  `$outcome` needs no response there. "Can reach `end` with no outcome
  set" is a search over the exits, `over` and step ends that set none
  (the latest outcome set wins, so one set stays set); a key response
  with `response_ends_trial` ends any state with none. The same set
  decides the `requeue_outcomes` warning.

**D37. The state stream (D20 rule 8). DECIDED (2026-11-11).**
- Options: (a) rows of `events.csv` with `kind` `"state"`; (b) a file
  `streams/states.csv`; (c) columns of `trials.csv`, per state.
- Evidence: ysp/dataset.h's event row already says that its `text` holds
  "a state", and its `frame` joins `frames.csv`: no header change. (c)
  cannot hold a cycle (a retry enters a state many times). (b) takes a
  name that a trace can have.
- Proposal: (a), 3.15. Needed by D20 rule 8; both acceptance tasks have
  states.

**D38. Traces. DECIDED (2026-11-11).**
- Options: for a frame row: (a) the held value at `ysig_frame()` (a
  `record` per frame); (b) each value at the frame's flip record's onset
  (`ysig_value_at()`). For the rows kept: (c) a window from `from` to
  `to`; (d) the whole trial.
- Evidence: `trial_bimanual` reads each frame's hands at its flip
  record's onset, a frame later, from rings (sig.md, "Read a value at a
  flip record's onset"); its frequency analysis needs the onset that was
  shown. `trial_visuomotor` writes the samples from the hold's end to the
  crossing, both included. A `join` takes at most 4 lanes;
  `trial_bimanual`'s frame rows have 9.
- Proposal: (b) and (c), 3.7 and 3.15. A sample trace is one `join` and
  one `record`, at most 4 lanes; a frame trace has no lane limit but the
  data writer's 256 columns. Needed by both acceptance tasks.

**D39. A generator's time, and its ramp. DECIDED (2026-11-11).**
- Options: for a generator's time 0: (a) the trial's first frame, the
  base time that ysp/sig.h reads; (b) a state's entry, `from`; (c) a step
  that restarts it. For the ramp: (d) steps on a control's `amplitude`
  key (a `channel` into `scale`); (e) `ramp_s` on `moving_target`,
  ysp/sig.h's `sines` row `ramp`.
- Evidence: `trial_bimanual` anchors its timeline at the first moving
  frame, so the target's sum starts there; the definition's trial starts
  at the wait, an unknown time earlier. `ysig_frame_in` has one base time
  for every generator. Principle 3: a parameter changes at a trial
  boundary, an input at any time. `trial_bimanual` ramps with a
  timeline tween on a channel; `sines`' `ramp` row rises from 0 to 1 over
  `ramp` s of base time (sig.h:2479), the program's `ramp_of()`. (d)
  needs steps that address a control, a channel node and a refusal; (e)
  needs one key.
- Proposal: (b): the player gives `ysig_frame()` the frame's onset minus
  the `from` state's entry frame's onset as `base_ns` (0 before the
  entry); two generators with a different `from` in one template are
  refused (G19 lifts that). (e), with no step on a control's key.
  Needed by `trial_bimanual`.
- Scope (2026-11-11): (e) replaces (d), as written above.

**D40. Signal roles' samples in the data set. DECIDED (2026-11-11).**
- Options: (a) input rows in `events.csv` (`kind` the device's kind,
  `role` the role); (b) a stream per role; (c) none (the journal only).
- Evidence: principle 7: the raw samples replay every value. signal_spec
  5.5: the data records, per role, the adapter, the device and its
  identity, the calibration's hash and the raw samples. ysp/dataset.h
  already writes input rows (`yds_event_from_input()`). Size:
  `trial_bimanual --sim` feeds about 1.7 million reports in 14 virtual
  minutes.
- Proposal: (a), and per signal role in `session.json` (3.15). No
  acceptance column needs it; replay does. It can wait.

**D41. The version 1 gaps, settled at version 2. DECIDED (2026-11-11).**
1. The `end` mark. Options: reserve it; leave it a label. Evidence: the
   player ends a trial with the code `0x7fffffff`, so no mark name
   collides; in version 2 `"to": "end"` is an exit's target, not a mark.
   Proposal: a mark's name is a label in `events.csv`, outside the
   template's namespace (3.9); `end` stays a valid mark name.
2. The `visible` stimulus key. Options: keep it at its table default;
   drop it. Evidence: the player ignores it (player.md, "Decisions:
   lowering", row "`visible` as a key"); `on`, `off` and D17's forms drive the property. Proposal:
   version 2 refuses it on a stimulus, and the migration from version 1
   leaves it out (3.2).
3. `dot_edge` on an `rdk`. Options: add `dot_edge` for gfx's dot edge
   now; settle `edge` and wait. Evidence: the loader and the player give
   `edge` to `yrdk_desc`; no task sets gfx's dot edge. Proposal: `edge`
   on an `rdk` is yrdk's; gfx's dot edge keeps its default and has no key
   until a task needs one, and `dot_edge` is its name then.
4. `$contrast_shown` per stimulus. Options: one variable per stimulus;
   keep one. Evidence: no task shows two stimuli with `{"michelson":
   ...}` in one trial. Proposal: keep one variable and the refusal of two
   such stimuli in one trial.
5. The defaults table. Options: in this page; in experiment.md.
   Evidence: D2 says the defaults are the format's, listed in this page
   per version; version 1's table is experiment.md's (2.11). Proposal:
   part 3 gives a default for every version 2 key (3.17), and
   `yexp_defaults(2)` lists the same rows, checked by the loader's test.
Needed by the acceptance tasks: item 5 only.

**D42. A cursor's gain, and a cursor from a role in centimeters. DECIDED (2026-12-31, the user): a cursor has a gain, and a role in centimeters can drive a cursor. The details below are NOT DECIDED.**
- Options: for the gain: (a) a key `gain` on a cursor; (b) a scale inside
  `transform`; (c) the rig's scale per count. For a `workspace_cm` role:
  (d) the player converts through the rig's `view`, so gain 1 moves the
  cursor as far as the hand; (e) the author writes the display units per
  centimeter in the definition.
- Evidence: visuomotor gain adaptation changes the gain by block and keeps
  the rotation, so a gain inside `transform` would repeat each rotation
  for each gain. (c) changes the hand's own values, its trace and its
  thresholds with the gain. With (e) a definition is correct on one
  display only.
- NOT DECIDED, as built (3.4 has the formula):
  1. (a), set per trial as `transform` is, and (d): gain 1 moves the
     cursor as far as the hand. k comes from the display's width only.
  2. The roles of one cursor are in one unit.
  3. A start with no `view` is refused, also with `display.units` `px`.
  4. The gain and the rotation or the mirror have one center, `about`.
     One number scales both lanes, so their order does not change the
     result.
  5. A gain is at most 1e12, and so is its product with k. Every entry of
     a `gain` lookup is in range, also an entry that no level reaches. A
     level of a table column is refused at load, and so is a variable that
     a rule draws: its values are text to the player.
  6. `about` is in `display.units` and a `recenter` in the role's units.
     With a `workspace_cm` role on a display in `px` or `deg`, the hand
     place under an `about` other than [0, 0] depends on the rig, and no
     `to` in the definition names it. In `cm` both are one point.
  7. A change of gain moves the cursor at the trial's start, unless the
     hand is at the place of `about`. Nothing recenters the hand.
  8. `session.json` has k as `display_units_per_cm` (3.15).
  9. D43 has the other places where the hand's centimeters can meet the
     display's units.

**D43. A place or a length takes a role in its own units. DECIDED (2027-01-02, the user): the loader refuses a role as a stimulus's place or length when its units are not the display's, and a region whose two sides are in two units. A length that is in px on every display takes a role in `display_px` only. The points under "NOT DECIDED" are open.**
- Options: (a) refuse at load; (b) convert through the rig's `view`, as a
  cursor does; (c) use the number as it is.
- Evidence: with (c), a hand at 5 cm puts a stimulus at 5 px, and a region
  of radius 10 px around the hand does not contain the hand's own cursor:
  at 32 px per cm the cursor is at 160 px and the region's center at 5 px.
  A hand at 5 cm gives a width of 5 px, and a gaze at 5 deg puts a stimulus
  at 5 px. On a display in `deg`, a gaze at 5 deg gives a `stroke` of 5 px,
  not about 159 (at 32 px per cm and 57 cm). Nothing reports it. (b) gives
  a second way to do what a cursor does, without its gain and `about`.
- Choice: (a). The units are px, deg or cm; `display_cm` and
  `workspace_cm` are both cm and can meet. The places:
  1. A property of a stimulus that is a coordinate or a length in
     `display.units` (3.4 lists them), from `{"signal": "ROLE.x"}` in a `set`
     step, against `display.units`. So `workspace_cm` is legal only on a
     display in `cm`.
  2. A property that is a length in px on every display (`stroke`,
     `edge_width`, `offset`, `dash`, `gap`, `dash_offset`, `dot_size`,
     `check`: ysp/gfx.h), against px. Only `display_px` is legal, on every
     display.
  3. A region's `of` against its `center` `{"signal": NAME}`. A cursor and
     a moving target are in `display.units`. Two roles in one unit are
     legal, also when it is not the display's.
- At a viewing distance near 57 cm, 1 cm is about 1 deg, so cm against deg
  is a small error there (0.5% at 57 cm), and it is refused too.
- The fix that a message names loads, and gives the same place on the
  display:
  1. For a `workspace_cm` role of 2 lanes, a cursor with that `role`. With a
     `gain` of 1 and no `transform`, each lane of the cursor is the hand's
     lane in `display.units`, so it is right for a size as well as for a
     place: 5 cm is 160 px at 32 px per cm.
  2. For a role in `display_px`, `display_deg` or `display_cm`, the
     display's units, or `display_px` for a length in px. The rig's
     `signals` need no change: the player converts between these three
     through the `view` (devices_spec 11.2).
  3. For a `workspace_cm` role of 1 or 3 lanes, and for one in a length that
     is in px on a display in `deg` or `cm`, a display unit. Here the rig's
     signal needs a display unit too: no rig converts `workspace_cm`, and the
     player refuses the start.

  A role that also gives a place, or is in a cursor, cannot have `display_px`
  on a display in `deg` or `cm`. One raw mouse cannot feed two roles
  (devices_spec 11.2), but one role can drive two controls. Give the length
  in px a second cursor from the same role, with no `about` and no
  `transform`, and with a `gain` that is the display's px per unit: 32 on a
  display in `cm` at 32 px per cm. A `distance` with that number as its
  `scale` is the other way, for a length that is not negative. Both hold a
  number of one rig: another display needs another number. Two gaze roles
  can read one eye tracker, so a gaze can have a role in `display_px` for
  the length.
- NOT DECIDED, as built:
  1. A cursor and a moving target load in a length that is in px. On a
     display in `deg` or `cm` the number is used as it is: a cursor at 5 deg
     gives a stroke of 5 px. They stay legal for now (2027-01-02, the user):
     for a cursor from a hand in `workspace_cm` a message has no good fix to
     name, and a second cursor whose `gain` is the px per unit needs them.
  2. `shape_p0` to `shape_p3` are compared only where the stimulus's shape has
     a length there, also where the drawing does not read it: `shape_p1` of a
     polygon aperture, or of an rdk's `rect`. In an arc's sweep, a polygon's
     count of vertices or a star's ratio a role in any units loads, as in
     `ori` and `opacity`.
  3. Units that hold a length but are not one are not compared: `sf` is in
     cycles per `display.units`, an rdk's `speed` in `display.units` per
     second, and `src_x` to `src_h` are in texels.
  4. A `distance` or a `peak` loads in every property. The value of a
     `distance` is in the units of its `of` times `scale`, and a `scale`
     of 32 can be the author's own px per cm.
  5. A number has no unit: a region's radius, or its center as a point or a
     variable. `"center": ["$aim", 0]` of a hand in cm and `"x": "$aim"` of
     a stimulus in px load, with one variable in two units.
  6. `"device"` is not compared: the loader does not know the unit.

**D44. A movement after a recenter. DECIDED (2027-01-02, the user): after a recenter, a movement is measured from the recentered place, and the window of a movement `from` a state that starts with a `recenter` opens when the recenter lands. The points under "NOT DECIDED" are open.**
- Options: for a movement with no `origin`: (a) the last place before the
  window opened, also one from before the recenter; (b) the recentered
  place.
- Evidence: a recenter places the hand, and the hand does not move (D19).
  With (a) the jump crosses `onset`. Two states, the second with a
  `recenter` to [0, 0] and the response's `from`, and a reach 200 ms after
  it: reaction times of 0.205, 0.0034, 0.0068 and 0.0001 s.
- Choice: (b). The jump of a recenter in the open window is no movement.
- For a movement `from` a state whose first step is a `recenter`: (c) the
  window opens at the state's entry; (d) it opens when the recenter lands,
  as the state's controls arm (3.12). Evidence: a state that a hit at
  0.1013 s enters shows at 0.1167 s, and with (c) the hand's 20 px in
  between are the response, before the recenter erases them. Choice: (d).
  - The time is the later of the recenter's and the state's entry (the lead
    rule can land the recenter up to half a frame before the entry). With
    several recenters first in the state, the last one counts.
  - A movement between the entry and the recenter is none, also in a window
    that an earlier visit of the state opened.
  - The trial's first state has its recenters at the trial's start (3.6), so
    its window opens there.
  - Late input lands the recenter on a later frame. A hand that already moves
    as the state starts is then measured from a later moment, so `$rt_s` and
    the place differ from those on time. One 40 ms reach through the boundary
    (`--sim`, 60 Hz) gives 0.1213 s on time, 0.1383 s at 4 ms late, and no
    response at 20 ms late. Start such a state with the hand at rest, not by
    a hit in a reach.
- NOT DECIDED, as built:
  1. A recenter on the frame on which the window opens, in any order of the
     steps, is before it: the origin is `to`.
  2. A recenter while the window is open, with no movement yet, is the new
     origin. The motion before it is not counted.
  3. For a movement `of` a cursor, the origin is the cursor's place after
     the recenter, through `gain`, `transform` and `about`. With two hands
     and a recenter of one, it is the place of both at that time, and the
     other hand's motion before it is not counted either.
  4. A recenter of a role that `of` does not read changes nothing.
  5. With an `origin`, the origin stays. If a recenter in the open window
     takes `of` to `onset` or more from it, that is no movement, and the
     next one needs a return within `onset`, as after an early crossing
     (3.13). If it takes `of` within `onset`, the next crossing counts. A
     recenter at or before the window's time is the place where the hand
     starts: a first report at `onset` or more from the `origin` is then a
     movement, as with no recenter. For example, `"origin": [0, 0]`, a
     `recenter` to [40, 0] on the frame of `from`, and an `onset` of 10: the
     hand's first report is the response, with a reaction time near 0. Give
     the `origin` and `to` one point, or leave out the `origin`.
  6. The window opens also when the state was left at its entry, by an
     instant exit or its steps' end: the recenter still lands.
  7. `duration_s`, `minimum_valid_rt_s` and `$rt_s` do not count from that
     window: they count from the onset of the response's `from` stimulus
     (3.13). A stimulus that the same state shows has its onset on the
     recenter's frame. In a column, `"from": STATE` is the state's entry
     frame's onset (3.9), the frame of the recenter.
  8. In a second visit, a response that the first visit's window gave stays.
  9. A state that starts right after a `recenter` of another state, for
     example the last step of the state before it or the step of an instant
     state, arms as if the `recenter` were its own first step: its controls,
     and the window of a movement `from` it. So a hand that the recenter takes
     out of a region gives no hit there. A `recenter` whose time is at or
     after the exit that led to the state did not run (3.11 rule 8), and
     delays nothing, unless it had landed: the lead rule can land it up to
     half a frame before its time.
  10. A report stamped at the recenter's time or before it is before it, also
     when it comes late.

## Part 2: Reference

Examples on this page are compact. The canonical form (D2) sorts keys
and puts one member on each line.

### 2.1 The file

| Key | Value | Default |
|---|---|---|
| `format` | `"ysp-experiment"` | required |
| `version` | integer, 1 | required |
| `name` | string, `[A-Za-z_][A-Za-z0-9_]*` | `""` |
| `session` | `{"fields": {NAME: {"type": "integer" \| "string", "required": bool}}}`: values the operator gives at start (the web: the URL query) | `participant`, integer, required |
| `display` | `units` (`"px"`, `"deg"`), `background` ([r, g, b], linear device RGB), `calibration` (`"required"`, `"optional"`), `min_tier` (1 to 3) | `px`, [0.5, 0.5, 0.5], `optional`, none |
| `devices` | object, role name to role (2.9) | `{}` |
| `stimuli` | object, name to stimulus (2.7) | `{}` |
| `methods` | object, name to method (2.8) | `{}` |
| `trials` | object, name to template (2.5) | required |
| `timeline` | array of nodes (2.4) | required |
| `web` | `allowed` (bool), `exclusion` (object, recorded only) | `false` |
| `note` | string, on any object | none |

Names of stimuli, templates, methods, roles, nodes, variables and
columns follow `[A-Za-z_][A-Za-z0-9_]*`, at most 63 bytes (the data
writer's column rule). A pack entry is named by its exact pack name
(pack.md 2.7), for example `"faces/f01.ysptex"`.

### 2.2 Values

| Form | Meaning |
|---|---|
| A number, a string, a bool, an array of numbers | The value |
| `"$name"` | A variable (2.3). A literal text that starts with `$` is written `"$$..."` |
| `{"by": VALUE, "map": {KEY: VALUE, ...}}` | A lookup. KEY is the text of `by`'s value; a bool is `"true"` or `"false"`; a number is its canonical text (`0.50` is `"0.5"`). The loader checks that `map` has every level that `by` can take (table levels, `choice` lists, outcomes). The pack tool does it at build (v0.7.0, pack.md 5.4), in each leaf that reaches the lookup: a level without a key is an error that names the stimulus, the key and the levels; a key no level reaches is a warning. A boolean built-in takes only the values the leaf's rules can make: `practice` is `"true"` only with `practice N`, `warmup` with `warmup N`, `after_break` with `block_size N` or blocked groups; otherwise `"false"` only, and a `"true"` key is a key no level reaches |
| `{"linspace": [lo, hi, n]}` | n values from lo to hi (`yqst_linspace()`) |
| `{"gamut": "stimulus.property"}` | The largest value of the property inside the display's gamut (`ycol_max_scale()`; for a `michelson` contrast, `ycol_michelson()`'s `max`) |
| `{"michelson": VALUE}` | Only for `contrast`: a Michelson contrast in light through the calibration; defines `$contrast_shown` (`ycol_michelson()`: `scene` is the stimulus's contrast, `shown` is `$contrast_shown`) |

Durations are seconds (1.1), and their keys and variables end in `_s` (D4). A value that a node or a template gives
can reference any variable known at that point. A step value is filled
when its sequence is built (2.5).

### 2.3 Variables

| Name | Known from | Value |
|---|---|---|
| a table column | trial start | the row's value |
| a `vars` name | trial start | the node's value or draw |
| a jitter name | trial start | the drawn duration, seconds |
| a session field | session start | the operator's value |
| `trial_index`, `block`, `rep`, `condition` | trial start | `ytr_trial_info` |
| `practice`, `warmup`, `first_in_block`, `after_break` | trial start | `ytr_trial_info` flags |
| `trial_seed` | trial start | the trial stream's 64-bit seed (D8): `ytr_trial_seed()` |
| `method`, `level`, `estimate` | trial start (`estimate`: after the update) | the track's name, its proposal in stimulus units, its estimate |
| `response`, `rt_s`, `responded` | `after` | `yrsp_result`: the choice's key (with no `choices`, the key's name), `rt_ns` in seconds, `YRSP_R_RESPONDED`. On a timeout `response` is the empty string and `rt_s` is empty: a lookup by `$response` that a timeout can reach needs a `""` key, and `$rt_s` is refused in a number key that a timeout can reach (ysp/experiment.h v0.1.1). Only a press reaches `outcome`, `method_value`, the steps of `{"if": "$responded"}` and a lookup's entry that only a press selects (v0.1.2) |
| `correct` | `after` | the response's key equals `key_answer` |
| `outcome` | `after` | `"correct"` or `"wrong"` with a `key_answer`, `"responded"` without one, or `"timeout"` (ysp/experiment.h 0.1.3) |
| `contrast_shown` | trial start | with `{"michelson": ...}` only |

A table column, a `vars` name or a jitter with a built-in name is
refused at load.

### 2.4 Nodes

A node has `timeline` (a container) or `trial` (a leaf), not both.

| Key | Value | Lowers to |
|---|---|---|
| `name` | unique among siblings; the path `a/b` names the node in data and seeds | `node` column; D8 |
| `timeline` | array of nodes, run in order | the player's loop |
| `trial` | a template name | 2.5 |
| `timeline_variables` | a pack TABLE entry | `ytb_open_view()`, `ytr_desc.table`; a container runs its children once per row, and the row's values are inherited |
| `rules` | array of rules statements, joined with LF | `ytr_rules()`, the node's participant from the session field `participant`; errors name the element and the column |
| `tracks` | array of method names | `ytr_desc.tracks[]` = `ytr_track(&method, done)` |
| `interleave`, `track_rate` | `"random"`, `"round_robin"`; a number | `ytr_desc.interleave`, `track_rate` |
| `vars` | NAME to a value, or `{"choice": [v, ...]}` drawn per trial | a value: a constant column; a choice: `ytr_desc.vars[]` = `ytr_var_choice()`, values as their canonical text, `desc.seed` = the node's seed (D8) |
| `data` | column to value: constant columns, inherited by children | trial row columns |
| `repetitions` | containers: run the children N times | the player's loop; iteration in the seed |
| `if`, `unless` | `"$bool"`, read when the node starts | jsPsych's `conditional_function` |
| `loop` | `{"until_accuracy": p, "max": n}`: run again until the last iteration's proportion correct reaches p, at most n times | jsPsych's `loop_function` for "practice until criterion" |
| `requeue` | `"no_response"` | `ytr_requeue()` instead of `ytr_update()` for a timeout |
| `record_data` | bool | no `ytr_data_write()` for its trials |

A leaf with neither a table nor tracks has one condition
(`n_conditions` 1, `reps` from its rules, default 1). Each leaf opens one
`ytr_trials` with `rng = ytr_splitmix` on its node seed. A track trial
whose response timed out gives `YTR_INVALID` and is not told to its
method, so the track runs it again (as in the 2AFC program).

### 2.5 Templates

| Key | Value | Lowers to |
|---|---|---|
| `events` | array of steps, from trial time 0, the trial's first frame | one `ytl_op` table, `ytl_run()` on the trial base after `ytl_clear()` and `ytl_anchor(&tl, TRIAL, f.onset, 0)` |
| `response` | 2.6 | `yrsp_desc`, `yrsp_arm()` at the first frame |
| `after` | array of steps, from `max(end, events end)`; `end` is the response's end, the window's end when `response_ends_trial` is false, or 0 with no response | a second op table after `ytl_at(&q, max(bt, events_end))`, `bt` from `ytl_base_time()`; then `YTL_MARK` end |
| `record` | array of stimulus names | per-stimulus columns (2.10) |
| `columns` | column to value | `ytr_col` entries |
| `outcome` | `"correct"`, or an integer or boolean value (ysp/experiment.h v0.1.1 refuses text and other numbers) | `ytr_update()`'s outcome; `YTR_INVALID` when no response. Default: `"correct"` when the template has a response; empty when it has none |
| `method_value` | value | what the method's update hears; default `$level`. Ignored when no leaf with tracks runs the template: a written one is a warning, is not in the checked form, and is left out of the canonical bytes, so it does not change the experiment ID |

Steps:

| Step | Lowers to |
|---|---|
| `{"on": S}`, `{"off": S}`; S a name or an array (with `"stagger_s": dt`) | `YTL_ON` / `YTL_OFF` on S's `visible` channel (`ytl_on_n()` with a stagger); a sound: `ytl_peek()` and `yau_play_at()` (rig_spec 4.5.1) |
| `{"wait_s": dt}` | `YTL_WAIT` |
| `{"at_s": t}` | `YTL_AT` |
| `{"set": S, "props": {P: v}}` | `YTL_SET_VALUE` on S.P's channel |
| `{"to": S, "props": {P: v}, "duration_s": d, "ease": e, "delay_s": d}` | `YTL_TO` per property, `ytl_tween_desc` |
| `{"then": ...}` | `YTL_THEN`: as `to`, then the cursor moves to its end |
| `{"trigger": CODE, "role": R}` | `YTL_TRIGGER_CH(channel(R), CODE)`; when it fires, `yscr_trigger(&scr, e.target, e.code)` writes at the flip's planned vblank (G1, closed in ysp/timeline.h v0.8.0) |
| `{"mark": NAME}` | `YTL_MARK`, code = NAME's index |
| `{"if": "$bool", "steps": [...]}`, `{"unless": ...}` | the steps go in the table when the variable is true (false) as the table is built |

Note: `at_s` is trial time in `after` as in `events`, not time from
`after`'s start. A step in `after` that follows `{"at_s": t}` with `t`
before `after`'s start goes at `t`. On a template with no response,
`after` starts at the events' end, so such a step can land while `events`
still runs (the player, 2026-11-10; the format does not refuse it).

Eases are ysp/timeline.h's names in lower case (`"linear"`,
`"cosine"`, `"cubic_out"`, ...). The player gives each stimulus
property that a step drives a channel and an `ygfx_bind` row, and runs
`ytl_check_ops()` on each table at load with every variable at its
extremes (a jitter's `lo` and `hi`), so a bad op fails before the
session.

### 2.6 Responses

| Key | Lowers to |
|---|---|
| `role` | the role's source: a keyboard role is `yrsp_sdl_source()`; a device role's events come through the screen's input bridge (`yrsp_feed_screen()`) |
| `choices` | `yrsp_desc.choices`: `"left"` or `{"key": "r", "name": "red"}`; for a button role, the role's button names |
| `from` | the stimulus whose onset starts RT: `yrsp_set_landing()` on its channel, then its flip record (`yrsp_update_frame()`), or its audio onset |
| `duration_s` | `duration_ns`, from the `from` onset; 0 means no deadline |
| `minimum_valid_rt_s` | `min_rt_ns` |
| `key_answer` | `$correct`: the response's key equals this value |
| `response_ends_trial` | true (default): `after` starts at the response; false: at the window's end. The player sets `yrsp_desc.persist` from it |
| `max_responses`, `allow_held_key`, `wait_for_key_release` | the `yrsp_desc` fields |
| `trigger` | `{"role": R, "code": VALUE}`: a response rule on the role's output (`ydev_rule`; G8, closed): `yrsp_rule_choices()` with a code per choice, the rule in the response role's `desc.rule`, `yrsp_rule_arm()` and `yrsp_rule_window()` each trial, `yrsp_rule_sent()` before `yrsp_finish()`: `rsp_flags` has `YRSP_R_SENT_MISMATCH` (0x400) when a code went out that the final response does not match (an anticipation after the final onset, a late press, another choice, a press the collector refused) or a response has no code. A keyboard role has no reader thread of ysp/device.h: `ydev_out_pulse()` when the frame loop sees the response |

DECIDED (2026-11-12, the user; format finding F37 of experiment.md): a
response with `response_ends_trial` false, no `duration_s` (left out, or 0)
and `max_responses` 0 has nothing that ends it, so the trial would never
end. The loader refuses it by name, in both format versions: "give
`duration_s`, `max_responses`, or `response_ends_trial` true". This changes
version 1: a file that loaded before can be refused (ysp/experiment.h
0.4.0). A `duration_s` from a variable is taken as a deadline. Files that
still load keep their bytes and experiment ID.

Reading (2026-11-12, ysp/experiment.h 0.5.1, player 0.9.0), not a new
rule: it follows ysp/response.h, which refuses a window whose
`minimum_valid_rt_s` is at or past its `duration_s` ("min_rt_ns leaves no
time"); a player built on it stops, or a silent trial waits without end.
The loader refuses such a response by name when `duration_s` is above 0
and `minimum_valid_rt_s` is at or past it, both in ns after rounding, in
both format versions, for key and signal-choice responses. With both
values literal it refuses at load; with one a variable, a leaf whose
known values of it leave no time against the other's literal. Two
variables, or a value known only at run time (a session field), are
refused by the player at the trial's start, before the trial runs, by
the template's name. A `duration_s` of 0 (no deadline) is not refused.

Implementation note (2026-11-12, ysp/experiment.h 0.5.0, player 0.7.0):
a `duration_s` that is not a literal is a deadline only when it cannot be
0. The loader refuses a key response whose leaf's known values of
`duration_s` include one that rounds to 0 ns, by name and level. A value
known only at run time (a session field) is the player's to refuse: at the
trial's start, before the trial runs, by the template's name, in both
format versions. A response with `max_responses` above 0 or
`response_ends_trial` true is not refused.

### 2.7 Stimuli

| `kind` | Lowers to | Resource keys |
|---|---|---|
| `shape`, `grating`, `gabor`, `noise` | `ygfx_shape()`, `ygfx_grating()`, `ygfx_gabor()`, `ygfx_noise()` | none |
| `image` | `ygfx_image()` | `texture`: a TEXTURE entry, or a variable whose levels are entries |
| `text` | `ygfx_crun()` per run of the block whose key `ypak_runs_key()` gives for the stimulus's style and text, in the experiment's GLYPHRUNS entry (D14; pack.md 4.5) | `font`: a FONT entry; `text`; `size`; `width`; `line_height`, `align`, `dir`, `lang` as in a glyph-run block. Each is a literal, not a variable: the pack tool lays the text out |
| `artwork` | `ygfx_crun()` over an ARTWORK entry | `artwork` |
| `rdk` | `yrdk_open()` and `ygfx_dots()`; `yrdk_start(&f, $trial_seed, 0)` on its first visible frame, `yrdk_update(&f, onset - first onset)` each frame | none |
| `sound` | `yau_wav_load()`, `yau_play_at()` | `audio`: an AUDIO entry |
| `video` | `yvid_*` on a VIDEO entry | `video` |

Every other key is a property: a name from the kind's parameter table
(`ygfx_params()`, `yrdk_params()`, ...) in the table's unit, or a desc
field (`shape`, `edge`, `aperture`, `place`, `signal`, `noise`, in lower
case; gfx's are the rows of `ygfx_enum_params()` that read the kind, and
their values are the names in the row's `values`). `color` is `[r, g, b]` for `color_r`, `color_g`, `color_b`.
`layer` sets the draw order (D3). A property that references a variable
is set when its variable is known: at trial start (as the C programs
set `gabor.contrast` and `rdk.coherence` before the first frame), or
when `after` is built. An `rdk` stimulus records `<name>_seed`,
`<name>_updates` and `<name>_digest` (`yrdk_digest()`) in the row and its
steps in `streams/<name>.csv`, so `yrdk_replay()` regenerates every dot.

### 2.8 Methods

| Key | Value |
|---|---|
| `type` | `"stair"`, `"quest"`, `"aep"` |
| other keys | the fields of `yst_desc`, `yqst_desc` or `yaep_desc`, as the rows of `yst_params()`, `yqst_params()` and `yaep_params()` name them; enums in lower case without the prefix, as the rows' values list them (`"step_type": "log"`, `"pf": "gumbel"`); a `yqst_fixed(v)` grid is the number v |
| `scale` | `"linear"` (default) or `"log10"`: the method works in log10 of the stimulus value; `$level` and `method_value` are in stimulus units, and the player converts both ways. Grids and bounds are in the method's domain; a `gamut` value in them is converted to it |
| `dims` | `aep` only: names for the dimensions, which become variables |
| `estimate` | which estimate fills `$estimate` (`"reversals"`, `"trials"`, `"mean"`, `"mode"`) |

A method's stop fields end its track (`yst_done()`, `yqst_done()`).
QUEST+ and AEP may compute the next proposal on the pump
(`YQST_ASYNC`, `YAEP_ASYNC`); that is the player's choice, not the
definition's. A resume restores the trials with `ytr_open_saved()`,
and each method with its saved state: `yst_open_saved()`,
`yqst_open_saved()`, `yaep_open_saved()`.

### 2.9 Devices

A role has the keys of devices_spec 11.1: `direction`, `family` (an
array; the first that the rig has binds), `required`, `min_tier`,
`buttons`, `pulse_s` (seconds), `kind`, `map`. `ydev_params(family, &n)`
lists the desc fields each family reads, with its defaults, for the
role's keys and the profile's options. The player binds roles from
the rig profile (`yrig_load()`, `yrig_open_device()`) and refuses to
start when a required role is unbound, fails identify, or is below
`min_tier`, naming the role. An output role becomes a screen trigger
channel (`ydev_trigger_channel()` in `yscr_desc.triggers`), in the
order of the role names.

### 2.10 Data

| File | Content | Written by |
|---|---|---|
| `session.json` | format `"ysp-session"` 1; experiment ID (stored and migrated, D12), pack ID, rig profile hash (`yrig_hash()`), device rows (devices_spec 11.4), describe lines of the screen, color context and audio, session fields, the seed, the player's and each header's version, start date (UTC), applied live changes, `closed` | the player, at start and at close (`yds_open()`, `yds_session_push()`, `yds_finish()`) |
| `trials.csv` | one row per trial (below) | `ytr_data_open()` with `dd.trials` NULL and the player's columns, since a tree has several `ytr_trials` |
| `frames.csv` | one row per `yscr_record`: frame (the record's index; the name joins `events.csv`'s `frame`), trial_index, target_s, planned_s, onset_s, residual_s, dropped, path, tier, flags, code_risk, phase durations (`_s`: evaluate, script, draw, upload, swap, gpu, and extension, a renderer extension's, since ysp/dataset.h 0.3.0) | the player, from `f.done` (`yds_frame_from_screen()`) |
| `events.csv` | timeline landings (kind, stimulus, planned_s, frame, onset as t_s, residual_s), responses, device events, outputs (`YDEV_REC_OUT`: code, deadline_s, write start as t_s and end as end_s, flags), marks; one table with a `kind` column (ysp/dataset.h, THE TABLES) | the player, from the event ring |
| `streams/` | one table per stream and per `rdk` stimulus | the player (`yds_stream()`) |
| `clock.csv` | thinned clock pairs and every fit | the player (`yds_clock_from_fit()`) |

Every file is ysp/dataset.h's (gap G13); the trial rows go through
`yds_trials_writer()`, which is the `ytr_data` above.

Times are seconds on the ysp_rt clock (rig_spec 1, principle 1), in
columns whose names end in `_s` (D4; conventions.md, Units); RT is
relative to its onset. A trial row has, in order:

1. Session fields, as constant columns (the trials writer's rule).
2. `node`, `trial_type` (the template), `trial_index`, `time_elapsed_s`,
   and the `ytr_trial_info` fields.
3. Every table column of the row, the `vars`, the jitters (`soa_s`),
   `trial_seed` (`x` and 16 hex digits, from `ytr_format_row()`) and the
   inherited `data`.
4. For each method trial: `method`, `level`, `estimate`.
5. For each stimulus in `record`: `<s>_onset_s`, `<s>_offset_s`,
   `<s>_frames` (frames shown), `<s>_residual_s`, `<s>_tier` (worst),
   `<s>_dropped` (summed `yscr_record.dropped`), `<s>_flags` (OR of
   `YSCR_FLIP_*`). A stimulus shown more than once in a trial: the first
   onset, the last offset, and frames, tier, dropped and flags over every
   frame it was shown (the player, 2026-11-09; D10 did not say).
6. Over the trial's frames: `tier_worst`, `frames_dropped`,
   `flip_flags`.
7. For each output role: `<role>_n`, `<role>_failed`, `<role>_lag_max_s`
   (write start minus deadline).
8. `YRSP_DATA_COLS` (`yrsp_data_set()`), `correct`, `outcome`. With a
   response `trigger`, `rsp_flags` & 0x400 marks a trial whose code and
   final response disagree (2.6).
9. The template's `columns`.

### 2.11 Versions

Version 1 is this page as decided on 2026-10-14. 1.3 D12 gives the
rules. The player's describe line names the newest version it reads.

Note (2026-11-09): this page does not list every default of version 1
that D2 asks for. The defaults table of ysp/experiment.h
(`yexp_defaults()`, [experiment.md](experiment.md), "the format's
defaults") lists them, and the gaps found in this page. That table is
version 1's; a later version may change it.

Note (2026-11-11): the AEP method's keys `hyper.*`, `hyper_min.*` and
`hyper_max.*` are now `hyperparams.*`, `hyperparams_min.*` and
`hyperparams_max.*` (ysp/experiment.h 0.2.0, ysp/aep.h 0.17.0). This
change is inside version 1, and there is no migration: no AEP definition
existed outside this repository. Reason: the format uses the names of the
C fields, and the Windows SDK defines `hyper` as a macro (`__int64`), so a
C file that included `<windows.h>` before ysp/aep.h did not compile.

Version 2 (proposed 2026-11-11) is part 3. 3.2 gives the migration step
from version 1.

### 2.12 What the designer edits

The designer edits the definition and the pack source description; it
never edits the rig profile. Panels come from the parameter tables
(G6). On each change it runs the player's loader (natively, or in
WebAssembly in the browser build): the strict read,
`ytr_rules()` and a dry `ytr_open()` per node (an impossible constraint
fails here), `ytl_check_ops()` per template, `yrsp_desc` checks, the
lookups' levels, and every pack entry name. It writes canonical bytes
(D2) and keeps its own view state elsewhere (D13). Live edits go over
the runner protocol, apply between trials, and are logged in
`session.json` with the new experiment ID.

### 2.13 What the web player needs

- The same loader, built with emcc. The experiment entry is read whole;
  other entries by HTTP range (rig_spec 5).
- `web.allowed`. Without it, a web run is refused.
- Only keyboard, mouse and touch roles bind. A required role of another
  family refuses the run; a web-capable definition makes such roles
  optional.
- `deg` units need the size procedure (rig_spec 14.7, rank 10). Until it
  exists, a `deg` definition is refused on the web.
- Session fields from the URL query.
- The data set as a zip, posted over the runner protocol or downloaded:
  ysp/dataset.h writes the folder in Emscripten's in-memory file system
  and `yds_zip()` gives its stored zip to a write function (2026-10-21;
  was: through the trials writer's `desc.write`).
- The self-test values (refresh, clock resolution, cross-origin
  isolation, fullscreen) in `session.json`; every visibility change in
  `events.csv`; tier WEB on every frame.

### 2.14 Worked examples

Each example names the C program it was checked against. "Same" means
the field maps one to one to the call or field in the program; gaps are
named.

The examples are version 1. `tests/player/` has the same four definitions in
version 2: only the `version` key differs (3.2). `examples/pack/stroop/` is
also version 2, without the rule `reps 3`.

#### A 2AFC staircase (`examples/response/trial_2afc_adaptive.c`)

```json
{
  "format": "ysp-experiment", "version": 1, "name": "contrast_2afc",
  "display": { "units": "deg", "background": [0.5, 0.5, 0.5], "calibration": "required", "min_tier": 2 },
  "devices": { "resp": { "direction": "in", "family": ["keyboard"], "required": true } },
  "stimuli": {
    "fix": { "kind": "shape", "shape": "cross", "w": 0.4, "h": 0.4, "shape_p0": 0.06,
             "edge": "cosine", "edge_width": 1, "color": [0.15, 0.15, 0.15], "layer": 1 },
    "gabor": { "kind": "gabor", "sf": 2, "sigma": 0.4,
               "x": { "by": "$side", "map": { "left": -5, "right": 5 } },
               "contrast": { "michelson": "$level" } }
  },
  "methods": {
    "stair": { "type": "stair", "start": 0.2, "n_up": 1, "n_down": 3, "step_type": "log",
               "steps": [0.2, 0.1, 0.05], "min": 0.002, "max": { "gamut": "gabor.contrast" },
               "initial_rule": true, "stop_trials": 60, "estimate": "reversals" },
    "quest": { "type": "quest", "scale": "log10", "pf": "gumbel", "stop_trials": 60, "estimate": "mean",
               "stim": [{ "linspace": [-2.5, { "gamut": "gabor.contrast" }, 51] }],
               "param": [{ "linspace": [-2.5, { "gamut": "gabor.contrast" }, 51] },
                         { "linspace": [1, 7, 13] }, 0.5, 0.02] }
  },
  "trials": {
    "detect": {
      "events": [{ "on": "fix" }, { "wait_s": 0.5 }, { "on": "gabor" }, { "wait_s": 0.2 }, { "off": "gabor" }],
      "response": { "role": "resp", "choices": ["left", "right"], "from": "gabor",
                    "duration_s": 2.5, "key_answer": "$side" },
      "after": [{ "off": "fix" }, { "wait_s": 0.5 }],
      "method_value": "$contrast_shown",
      "columns": { "stimulus": "$side", "contrast_shown": "$contrast_shown" }
    }
  },
  "timeline": [
    { "name": "main", "tracks": ["stair", "quest"], "interleave": "random",
      "vars": { "side": { "choice": ["left", "right"] } }, "trial": "detect" }
  ]
}
```

| Field | In the program |
|---|---|
| `display.units` `deg` | `ppd` is `yrig_ppd()` of the rig profile's `view` (`--rig`, `--rig-dir`); without one, nominal geometry flagged NOMINAL. The definition has no nominal geometry: its degrees need the rig's `view` (D4) |
| `calibration` `required` | `--cal`, else a nominal calibration flagged NOMINAL. The definition refuses instead (the rig's `.yspcal`, devices_spec 11.2) |
| `fix`, `gabor` fields | Same: `ygfx_shape_desc`, `ygfx_gabor_desc` |
| `x` by `$side`; `vars.side` | Same: `ytr_var_choice("side", ...)` and `ytr_var()`, `gabor.x = (side ? 5 : -5) * ppd` (G3, closed in ysp/trials.h v0.6.0) |
| `{"michelson": "$level"}`, `$contrast_shown` | Same: `ycol_michelson()`; `scene` to `gabor.contrast`, `shown` to the methods |
| `methods.stair` | Same `yst_desc` fields; `{"gamut": ...}` is `ycol_michelson()`'s `max` |
| `methods.quest` | Same `yqst_desc`; `scale` `log10` is the program's `pow(10, ...)` and `log10(x)` |
| `tracks`, `interleave` | Same: `ytr_track()`, `YTR_INTERLEAVE_RANDOM` |
| `events`, `after` | Same ops; `after` at `max(bt, stim_end)` as the program's `ytl_at()` |
| `response` | Same `yrsp_desc` (`choices`, `duration_ns`); `from` is `yrsp_set_landing(..., GABOR_ON)` |
| `method_value` | `yst_update(&stair, x, correct)`, `yqst_update_values()` with the shown contrast |
| Row | The program's columns are 2.10 items 4, 8 and 9, and `code_peak` and `code_trough` (`ycol_michelson()`'s `peak[0]` and `trough[0]`), which no variable of the definition names yet |

#### An RDK (`examples/rdk/trial_rdk.c`)

`conditions.pstb` is the program's CSV (`coherence`,
`coherent_direction`, `key_answer`; 8 rows).

```json
{
  "format": "ysp-experiment", "version": 1, "name": "rdk_direction",
  "devices": { "resp": { "direction": "in", "family": ["keyboard"], "required": true } },
  "stimuli": {
    "fix": { "kind": "shape", "shape": "cross", "w": 16, "h": 16, "shape_p0": 3,
             "edge": "cosine", "edge_width": 1, "color": [0.2, 0.2, 0.2] },
    "dots": { "kind": "rdk", "aperture": "circle", "w": 400, "count": 200, "speed": 200,
              "dot_size": 4, "color": [1, 1, 1], "layer": 1,
              "coherence": "$coherence", "direction": "$coherent_direction" }
  },
  "trials": {
    "rdk": {
      "events": [{ "on": "fix" }, { "wait_s": 0.5 }, { "on": "dots" }],
      "response": { "role": "resp", "choices": ["left", "right"], "from": "dots", "duration_s": 1.5,
                    "minimum_valid_rt_s": 0.1, "key_answer": "$key_answer" },
      "after": [{ "off": ["dots", "fix"] }, { "wait_s": 0.8 }],
      "record": ["dots"]
    }
  },
  "timeline": [
    { "name": "main", "timeline_variables": "conditions.pstb",
      "rules": ["order random", "reps 5"], "trial": "rdk" }
  ]
}
```

| Field | In the program |
|---|---|
| `dots` | Same `yrdk_desc` (`w`, `count`, `speed`) and `ygfx_dots_desc` (`dot_size`, `aperture`, `w`, `color`) |
| `coherence`, `direction` | Same: `rdk.coherence`, `rdk.direction` from the row before the first frame |
| `$trial_seed` | `seed * 1000003 + index`: replaced by D8 |
| `rules` | Same: `YTR_ORDER_RANDOM`, `reps` 5 |
| `minimum_valid_rt_s` | Same: `min_rt_ns` |
| `after` | Same: off at the response frame's base time, wait 0.8, MARK |
| Row | `rdk_seed`, `rdk_updates`, `rdk_digest` are `dots_seed`, `dots_updates`, `dots_digest`; `frames_dropped` is `dots_dropped`; the steps file is `streams/dots.csv` |

#### A Stroop task from a CSV (`examples/response/trial_stroop.c`)

`stroop.pstb` is the program's CSV (`word`, `ink`, `congruent`,
`answer`, `weight`; 9 rows). Every text is in the pack's glyph runs
(D14). The definition, the CSV and the pack's source description are
`examples/pack/stroop/`; the description lists no glyph runs, and the
pack tool derives the 9 blocks from the four text stimuli (G9).

```json
{
  "format": "ysp-experiment", "version": 1, "name": "stroop",
  "display": { "background": [0.05, 0.05, 0.05] },
  "devices": { "resp": { "direction": "in", "family": ["keyboard"], "required": true } },
  "stimuli": {
    "fix": { "kind": "shape", "shape": "cross", "w": 24, "h": 24, "shape_p0": 3,
             "edge": "cosine", "edge_width": 1, "color": [0.6, 0.6, 0.6] },
    "word": { "kind": "text", "font": "fonts/NotoSans-Regular.ttf", "size": 72, "width": 1000,
              "text": { "by": "$word", "map": { "red": "RED", "green": "GREEN", "blue": "BLUE" } },
              "color": { "by": "$ink", "map": { "red": [0.7, 0.04, 0.03], "green": [0.04, 0.42, 0.05],
                                                "blue": [0.07, 0.15, 0.85] } } },
    "banner": { "kind": "text", "font": "fonts/NotoSans-Regular.ttf", "size": 30, "width": 1000, "y": -30,
                "color": [0.75, 0.75, 0.75],
                "text": { "by": "$practice", "map": { "true": "Practice. Name the ink color, not the word.",
                                                      "false": "Test. No feedback from here on." } } },
    "keys": { "kind": "text", "font": "fonts/NotoSans-Regular.ttf", "size": 22, "width": 1000, "y": 30,
              "color": [0.75, 0.75, 0.75], "text": "R red     G green     B blue" },
    "feedback": { "kind": "text", "font": "fonts/NotoSans-Regular.ttf", "size": 32, "width": 1000,
                  "color": [0.75, 0.75, 0.75],
                  "text": { "by": "$outcome", "map": { "correct": "Correct", "wrong": "Wrong",
                                                       "timeout": "Too slow" } } }
  },
  "trials": {
    "stroop": {
      "events": [
        { "if": "$first_in_block", "steps": [{ "on": ["banner", "keys"] }, { "wait_s": 1.5 },
                                             { "off": ["banner", "keys"] }] },
        { "on": "fix" }, { "wait_s": 0.5 }, { "off": "fix" }, { "on": "word" }],
      "response": { "role": "resp", "from": "word", "duration_s": 2, "minimum_valid_rt_s": 0.1,
                    "choices": [{ "key": "r", "name": "red" }, { "key": "g", "name": "green" },
                                { "key": "b", "name": "blue" }],
                    "key_answer": "$answer" },
      "after": [
        { "off": "word" },
        { "if": "$practice", "steps": [{ "on": "feedback" }, { "wait_s": 0.6 }, { "off": "feedback" }] },
        { "wait_s": 0.4 }],
      "columns": { "feedback": { "by": "$practice", "map": { "true": "$outcome", "false": "" } } }
    }
  },
  "timeline": [
    { "name": "main", "timeline_variables": "stroop.pstb", "trial": "stroop",
      "rules": ["order constrained", "weight weight", "reps 3", "max_run congruent=1 3", "practice 4"] }
  ]
}
```

| Field | In the program |
|---|---|
| `timeline_variables` | `ytb_open_csv()` on the same text; the pack stores the same PSTB bytes (table.md) |
| `rules` | Same text as the program's rules with `--reps` 3: `weight weight` and `reps 3` give each row weight x 3 trials (G4, closed in ysp/trials.h v0.6.0) |
| `word.text`, `word.color` | The program upper-cases the ink names and copies `ink_rgb[ink]` into the runs; the lookups do both |
| Text stimuli | `ylay_layout()` at setup and `ygfx_crun()` per run: D14, G9 (closed: the pack tool lays out the same 9 texts into `experiment/stroop.ysprun`). The font is a pack FONT entry, not a system path |
| `if: $first_in_block`, `if: $practice` | Same: `ti.first_in_block`, `ti.practice` |
| `key_answer` against the key | Same: `strcmp(keys[r].key, answer)` |
| `feedback` from `$outcome` | Same: correct, wrong, too slow |
| Row | The program writes its CSV by hand with `#` lines, before the trials writer; the definition's row is 2.10, with the same columns |

#### An EEG-trigger trial (`examples/device/trigger_flip.c`)

An oddball: an image, a trigger code from the table at its onset, a
button box response with its own code. `oddball.pstb` has `image` (a
TEXTURE entry name), `type`, `code` and `answer`.

```json
{
  "format": "ysp-experiment", "version": 1, "name": "oddball_eeg",
  "display": { "units": "deg", "background": [0.5, 0.5, 0.5], "min_tier": 1 },
  "devices": {
    "resp": { "direction": "in", "family": ["xid", "keyboard"], "buttons": { "1": "left", "2": "right" },
              "required": true, "min_tier": 2 },
    "trig": { "direction": "out", "family": ["parallel", "triggerbox", "xid"], "pulse_s": 0.002,
              "required": true },
    "light": { "direction": "in", "family": ["line"], "kind": "sync", "required": false }
  },
  "stimuli": {
    "fix": { "kind": "shape", "shape": "cross", "w": 0.4, "h": 0.4, "shape_p0": 0.06,
             "color": [0.15, 0.15, 0.15], "layer": 1 },
    "pic": { "kind": "image", "texture": "$image", "w": 6, "h": 6 }
  },
  "trials": {
    "oddball": {
      "events": [{ "on": "fix" }, { "wait_s": "$soa_s" }, { "on": "pic" },
                 { "trigger": "$code", "role": "trig" }, { "wait_s": 0.1 }, { "off": "pic" }],
      "response": { "role": "resp", "choices": ["left", "right"], "from": "pic", "duration_s": 1,
                    "key_answer": "$answer",
                    "trigger": { "role": "trig", "code": { "by": "$response", "map": { "left": 101, "right": 102 } } } },
      "after": [{ "wait_s": 0.2 }],
      "record": ["pic"]
    }
  },
  "timeline": [
    { "name": "main", "timeline_variables": "oddball.pstb",
      "rules": ["order constrained", "reps 4", "max_run type=target 1", "jitter soa_s uniform 0.8 1.2 rate=display"],
      "trial": "oddball" }
  ]
}
```

| Field | In the C examples |
|---|---|
| `trig` role | `ydev_desc.role = "trig"`, `pulse_ns`; the rig profile gives family and key (`yrig_open_device()`) |
| Trigger step | `ydev_trigger_channel()` in `yscr_desc.triggers`; `yscr_trigger(&scr, 0, code)` between begin and flip writes at the planned vblank plus `onset_offset_ns`. The step names the role; its channel is the TRIGGER op's `ch` and the fired event's `target` (G1, closed in ysp/timeline.h v0.8.0) |
| `<role>_lag_max`, `events.csv` | The program's table from `YDEV_REC_OUT` ring records: deadline, write start, write length, trailing edge |
| `resp` with `buttons` | devices_spec 11.1; device events reach `yrsp_feed_screen()` through the input bridge |
| `response.trigger` | A response rule on `trig` in `resp`'s `desc.rule` (ysp/device.h RESPONSE RULES; G8, closed): the code leaves on the box's reader thread. The example's keys come from SDL, so it sends from the frame loop |
| `light` | `photodiode_check.c`: edges of a line board on the input bridge, recorded in `events.csv` for the analysis to match to flips |
| `rate=display` | `YTR_RATE_DISPLAY`: the player sets `desc.display_rate_num` and `display_rate_den` from the screen after `ytr_rules()` (G11, closed in ysp/trials.h v0.6.0) |
| `min_tier` 1 | `yscr_desc.min_tier`; below it, frames carry `YSCR_FLIP_BELOW_TIER` (D11) |

## Part 3: Reference, version 2

Status: decided 2026-11-11. ysp/experiment.h reads version 2, and the
player lowers it (the note below). Every rule in this
part comes from D16 to D41 and names its decision. A version 2 definition is a version 1
definition (part 2) plus the keys of this part: a key that this part does
not name keeps its part 2 meaning, type and default.

Note (2026-11-11, updated 2026-11-12): ysp/experiment.h (0.3.0 on) reads
version 2 into its checked form and the pack tool (0.9.0) builds it. The
player (from 0.3.0; docs/player.md has the current version) lowers version 2. A definition with a signal
role runs on `--sim` with a scripted participant for the roles (3.19).
Since the player 0.13.0 (2026-11-16) a real run takes a raw mouse's
adapter from the rig profile's `signals` (G18, closed for raw mice), and
since 0.19.0 (2026-12-16) a gaze role's eye tracker; an absolute
device's map is not built. A version 2 definition with no signal
role runs for real as well. Where this part is silent or not exact, the loader's reading
is listed in [experiment.md](experiment.md), "Gaps found in the format",
F1 to F15, and the player's is F19 to F38 there.

### 3.1 What version 2 adds

| Addition | Where | Decision |
|---|---|---|
| `version` 2, and version 1 read under it | file | D12; 3.2 |
| `roles`: signal roles with a type and a unit space | file | D21 |
| `display.units` `"cm"` | file | D23 |
| A cursor's `gain`; a cursor from a `workspace_cm` role | cursor | D42 |
| One coordinate frame for every unit; angles on the screen | everywhere | D22 (decided) |
| `controls`: components, per template and shared at the top level | file, template | D24, D25 |
| `states`, `exits`, `flags`, `max_visits`, `until`, `after_s` | template | D16, D20; D35 |
| Outcomes from exits; `requeue_outcomes` | template | D36 (decided) |
| The value forms `{"signal": ...}` and `{"when": ...}` | steps, columns, a region's center | D17; D27 |
| `freeze_at` | cursor, peak | D18; D24 |
| The step `recenter` | steps | D19 |
| A moving target's `from` and `ramp_s` | moving_target | D39 |
| Response choices that are signals | response | D34 |
| Columns from controls; `rsp_role` | template, data | D33 |
| `vars`: `uniform` per node, `walk2d` | node | D29, D30 |
| State rows and role samples in `events.csv`; trace streams | data | D37, D38, D40 |
| A defaults table | 3.17 | D41 |

`signals` (the graph as nodes) is not in version 2: 3.8 keeps its sketch
for version 3 (D26).

### 3.2 A version 1 definition under version 2

The loader reads version 1 and version 2, and refuses a higher version
with "this player reads up to 2". It migrates a version 1 definition in
one step (D12):

1. `version` becomes 2.
2. Each stimulus's `visible` key is left out (D41, item 2). The player
   ignores that key in version 1, so the meaning stays the same.
3. Nothing else changes. Every key of part 2 means in version 2 what it
   means in version 1. A version 1 template has `events`, `response` and
   `after`, and no `states`, so it runs as D7 says. `end` and `response`
   are reserved only in a template with `states` (3.9), so no version 1
   name becomes invalid.

The player records the stored bytes' SHA-256 and the migrated bytes'
SHA-256 (D12). The step's test pins a corpus to its migrated canonical
bytes: the four worked examples of 2.14, `examples/pack/stroop/` and the
loader's corpus (`tests/experiment/`) each give their version 1 bytes
with `"version": 2` and no `visible`.

### 3.3 The file

Keys that version 2 adds to 2.1, or changes:

| Key | Value | Default |
|---|---|---|
| `version` | integer, 1 or 2 | required |
| `roles` | object, signal role name to signal role (3.5) | `{}` |
| `controls` | object, control name to control (3.7), in every template's namespace (D25) | `{}` |
| `display.units` | `"px"`, `"deg"`, `"cm"` | `"px"` |

`devices` keeps its meaning (2.9): its roles are event roles (keys,
buttons, triggers). A name is a key of `devices` or of `roles`, not of
both (D21).

### 3.4 Coordinates and units (D22, D23)

- **One frame.** For every unit the origin is the display's center, x is
  right and y is down: version 1's frame, `ygfx`'s default `place` (D22,
  decided).
- **`cm`.** One scale factor from the rig profile's `view`: px per cm is
  `width_px` / `width_mm` x 10. It lowers to `ygfx_desc.units`
  `YGFX_CM` (G14). Without a `view` the session does not start, as for
  `deg`.
- **Angles that a designer sets** turn counterclockwise on the screen
  from rightward: `rotation_deg`, `mirror_deg`, and `walk2d`'s `_deg`
  variable. The one exception is a stimulus's `ori`, which keeps
  ysp/gfx.h's meaning, clockwise on the screen, as in version 1. In the
  y-down frame the loader writes `affine`'s `angle` as minus
  `rotation_deg`. A mirror about the line at A degrees is the matrix
  [[cos 2A, -sin 2A], [-sin 2A, -cos 2A]]; the loader takes the cosine
  and sine of a multiple of 90 degrees as exact (0, 1, -1), so a mirror
  gives exact values and keeps the sign of zero (sig.md, "The sign of
  zero").
- **Signal roles in display units** (`display_px`, `display_cm`,
  `display_deg`) give values in this frame. A value that drives a
  stimulus's place or length is in the property's units. The loader
  refuses a cursor whose role's units are not the display's
  (`display_px` for `px`, `display_cm` for `cm`, `display_deg` for
  `deg`) and not `workspace_cm`. A moving target has no role: its
  amplitudes are in `display.units`. In a `set` step, the loader refuses a
  place or a length from a role in other units than the display's (D43). A
  length that is in px on every display takes `display_px` only. To give a
  stimulus the place of a hand in `workspace_cm`, or a size from it, give a
  cursor the role (`"role": "hand"`) and use the cursor: `{"signal":
  "cursor.x"}`, or its `stimulus`. A size needs a cursor with no `gain` and no
  `transform`. That cursor is in `display.units`, so on a display in `deg` or
  `cm` it is wrong for a length that is in px: D43 has the ways to give one.
  No cursor takes a `display_px`, `display_deg` or `display_cm`
  role that is not in the display's units, or a role of 1 or 3 lanes: give
  that role the display's units. Then also change each number that is in the
  role's units, such as a region's `radius` and a movement's `onset`: the
  loader cannot find them.
- **The properties that are places or lengths.** A property's unit is that
  of ysp/gfx.h's parameter table (2.7), and the loader's table has it too:

  | Unit | Properties |
  |---|---|
  | `display.units` | `x`, `y`, `w`, `h`, `sigma`, `noise_scale`, an artwork's `size`, the vertices `p0` to `p31`, and those of `shape_p0` to `shape_p3` that are a length for the stimulus's `shape` or `aperture` (a radius, a width, a thickness) |
  | px, on every display | `stroke`, `edge_width`, `offset`, `dash`, `gap`, `dash_offset`, `dot_size`, `check` |

  The second row takes a role in `display_px` only, on every display (D43).
  In both rows a role in `"device"` loads: the loader does not know its unit.
  Every other property is no length and takes a role in any units.
- **From the hand to the cursor** (D42). A cursor's value is in
  `display.units`:

  cursor = `about` + T(`gain` x k x (in - `about` / k))

  T is the rotation or the mirror of `transform`, and `in` is the value of
  the cursor's role or roles. k is the display units per unit of the role:
  1 for a role in display units. For a role in `workspace_cm`, k comes
  from the rig's `view`, so gain 1 moves the cursor as far as the hand:

  | `display.units` | k |
  |---|---|
  | `cm` | 1 |
  | `px` | `width_px` / `width_mm` x 10 |
  | `deg` | `width_px` / `width_mm` x 10 / the px per degree at the center (`yrig_ppd()`) |

  `view` has no height: k is the same for x and y, so the display's pixels
  must be square.

  Without a `view` the session does not start, also with `display.units`
  `px`. The roles of one cursor are in one unit. The hand place that maps
  to `about` is `about` / k, at every gain. `workspace_cm` has the frame
  above (x right, y down): the sign of the rig's `per_count` gives it.
- **A control's numbers** (a radius, an onset distance, a speed) are in
  the units of what it tests (`of`); a speed is those units per second.
  An `onset` of 1 on a cursor is one display unit; on a `workspace_cm`
  hand it is 1 cm.
- **The units of each place, length and speed.** "Checked" is what the
  loader compares; the other numbers are used as they are (D43).

  | Value | Units it has | Units it goes to | Checked |
  |---|---|---|---|
  | A role in a cursor (`role`, `x`, `y`, `mean`) | the role's | `display.units`; k for `workspace_cm` | the display's units or `workspace_cm`, one unit per cursor |
  | `{"signal": ROLE.x}` in a place or a length in `display.units` | the role's | `display.units` | one unit: px, deg or cm |
  | `{"signal": ROLE.x}` in a length in px | the role's | px | `display_px` |
  | `{"signal": ROLE.x}` in another property | the role's | the property's | no |
  | `{"signal": NAME}` of a cursor or a moving target | `display.units` | the property's | no; not needed for a place or a length in `display.units` |
  | `{"signal": NAME}` of a `distance`, or of a `peak` | those of its `of`, times `scale`; those of its `of` per second | the property's | no |
  | A region's `center` `{"signal": NAME}` | the role's, or `display.units` | those of `of` | one unit: px, deg or cm |
  | `radius`, `speed_below`, `onset`, `origin`, and `center` as a point | a number | those of `of` (per second for a speed) | no: a number has no unit |
  | `above` | a number | those of its `signal` | no: a number has no unit |
  | `about`, a moving target's `amplitudes` | a number | `display.units` | no: a number has no unit |
  | `recenter`'s `to` | a number | the role's | no: a number has no unit |
  | A trace, a column's `signal` and `hit` | those of the role or control | the data file, as they are | no |

  No variable holds a measured place: a response gives `$response` and
  `$rt_s`. `from` and `to` of a control are times. A role in `"device"`
  units is used as it is in every row but the first, where it is refused.

### 3.5 Signal roles (D21)

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `type` | `"position2d"`, `"position2d_relative"`, `"position3d"`, `"scalar"`, `"gaze"` | required | `ysig_role.type` |
| `units` | `"display_px"`, `"display_cm"`, `"display_deg"`, `"workspace_cm"`, `"device"` | required | `ysig_role.units` |
| `allow_relative` | bool; only with `type` `position2d` | `false` | `ysig_role.allow_relative` |
| `required` | bool | `true` | the player refuses a start with a required role unbound, naming it |
| `note` | string | none | |

Lanes: `position2d`, `position2d_relative` and `gaze` have x and y;
`position3d` has x, y and z; `scalar` has x. `pose` is not a type
(ysp/sig.h has no 7-lane value).

- **Adapters.** The rig supplies one adapter per signal role (signal_spec
  5.5): nodes that read a device and end in the role's value, in the
  role's type and units (`ysig_adapter`). The profile's `signals` block
  (G18; ysp/rigfile.h 0.6.0, devices_spec 11.2 "The signal block") gives,
  per signal role, the device and a raw mouse's scale per count; the
  player 0.13.0 reads it. From ysp/rigfile.h 0.12.0 and the player
  0.19.0, an `eye` signal gives a gaze role an eye tracker role's gaze,
  in display px or the tracker's units. A map for an absolute device is
  not built. `--sim` gives each role a scripted source in the role's units
  (3.19).
- **Start and bounds.** A relative role reads [0, 0] at the session's
  start. Its adapter never resets at a trial boundary (D19): the player
  calls `ysig_reset_trial()`, not `ysig_reset()`. A role has no bound
  unless its adapter has one.
- **Checks without a rig** (the loader alone): the names, types and
  units; the lanes of each control's `of`; the units of a cursor, of a
  stimulus's places and lengths and of a region's center (3.4);
  `recenter` only on a `position2d_relative` role or a `position2d` role
  with `allow_relative`.
- **Checks with a rig** (the host's `role()`, at the player's start):
  each signal role has an adapter; `ysig_open()` accepts its type and
  units (it refuses another type or units, and a relative adapter under
  `position2d` without `allow_relative`); its device opens. A `recenter`
  on a role whose adapter is absolute (a tablet) is skipped at run time
  and counted in `session.json` (D19's note).

### 3.6 Templates

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `events` | array of steps, with `until` (D16) | `[]` | 2.5; `until` splits it into states (3.11) |
| `after` | array of steps, with no `until` and no `recenter` (3.12); only with `events` | `[]` | 2.5 |
| `states` | array of states (3.11); not with `events` or `after` | none | one op table per entered state |
| `exits` | array of shared exits (D20 rule 11); only with `states` | `[]` | each listed state's exits |
| `flags` | array of names | `[]` | the player's booleans; columns (3.15) |
| `controls` | object, control name to control (3.7) | `{}` | `ysig_node[]` |
| `response` | 2.6 and 3.13 | none | `yrsp_desc` |
| `columns` | column to value, also the forms of 3.15 | `{}` | `ytr_col` entries |
| `record`, `method_value` | as 2.5 | as 2.5 | |
| `outcome` | as 2.5; its default with `states`: 3.11 | as 2.5 | `ytr_update()`'s outcome |
| `requeue_outcomes` | array of outcome values (3.11) | `[]` | `YTR_INVALID`; `ytr_requeue()` with the node's `requeue` |

The graph. A template that has controls, or names a top-level control,
has one `ysig_graph`, opened at load from the controls' nodes, the nodes
that the forms of 3.10 add, and the signal roles' adapters. At a trial's
start the player:

1. sets each node parameter that a variable gives (`ysig_set()`,
   `ysig_set_data()`) and every selector channel of 3.10 to 0;
2. runs the `recenter` steps at the head of the first state's steps
   (3.12), at the poll's time;
3. calls `ysig_reset_trial(g, t)` with the first frame's onset (D19).
   sig.md says to recenter first, so that a hold starts from the placed
   point.

It feeds the graph each input event (3.11, "The order per event"), and
calls `ysig_frame()` once a frame after `ytl_evaluate()`, with the
timeline's values, the base time (3.7, `moving_target`) and the poll's
time (sig.md, "Feed it and read it at each frame").

### 3.7 Controls (D24)

A control is an object with `"control": KIND`. It can be in a template's
`controls` or in the top-level `controls` (D25). A number or a point in a
control is a literal, a variable or a lookup, set at the trial's start
with `ysig_set()`; an element of a point can be a variable (D27).

What a control gives. Three things, and the designer shows them by these
words:

- a **value**: lanes that follow the input, read by `{"signal": NAME}`,
  a trace and a column;
- a **test**: true or false, read by `{"when": NAME}` and a trace;
- **hits**: times at which something happened, read by an exit's `on`,
  `until`, `from`, `to`, `freeze_at` and a column's `time` and `hit`.

| Kind | Value | Test | Hits | Acceptance tasks |
|---|---|---|---|---|
| `cursor` | 2 lanes | no | no | both |
| `region` | its test as 1 lane | inside (and slow) | yes | both |
| `distance` | 1 lane | no | no | visuomotor |
| `movement` | no | no | the response's | both |
| `peak` | 1 lane | no | no | both |
| `moving_target` | 2 lanes | no | no | bimanual |
| `trace` | no (it writes a stream) | no | no | both |
| `signal_lost` | its test as 1 lane | no sample for a time | yes | neither (gaze) |

Keys that several kinds share: `of` (a role, or a control with a value
or a test: 3.9), `from` and `to` (a name with a time: 3.9), `freeze_at`
(a control with hits), `note`.

A control whose hits an exit names arms at its state's entry time
(3.11). Every other control arms at the trial's start.

#### cursor

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `role` | a role of 2 lanes | exactly one of `role`, `x` with `y`, `mean` | `role` |
| `x`, `y` | each `"ROLE.x"` or `"ROLE.y"`: one lane of a role | | `select` per lane, then `join` |
| `mean` | array of 2 to 4 roles of one type | | `mean` |
| `transform` | `"identity"`, `{"rotation_deg": A}`, `{"mirror_deg": A}`, or a lookup that gives one of them | `"identity"` | `affine`: `angle` -A, or `m` (3.4), set per trial |
| `gain` | number above 0, at most 1e12, a variable or a lookup that gives one; not a variable that a rule draws, which is text (3.4, D42) | `1` | `affine` `m`, times the rig's scale for a `workspace_cm` role, set per trial |
| `about` | point in `display.units`: the center of the rotation, the mirror and the gain | `[0, 0]` | `affine` `pre` (`about` / k, 3.4) and `post` |
| `stimulus` | a stimulus whose `x` and `y` follow the value for the whole trial | none | `bind` to its `x` and `y` channels |
| `freeze_at` | a control with hits: from that hit's sample to the trial's end the value holds (D18) | none | `latch` on the hit's `detect` (`out` hit) |

A change of `gain` between two trials moves the cursor at the second
trial's start, as a change of `transform` does, unless the hand is at the
place that maps to `about`. A value of `gain` that is known only at run
time (a session field, a jitter, a method's level) and is out of range
stops the session at that trial's start, before the trial runs.

A step cannot give `x` or `y` of a cursor's `stimulus` another value; to
switch what a stimulus follows, leave out `stimulus` and use `set` steps
(3.10).

#### region

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `of` | a name with a value of 2 or 3 lanes | required | the detect's input |
| `center` | point, or `{"signal": NAME}` of the lanes and in the units of `of` (D28, D43) | `[0, 0]` | `detect` `a.x`, `a.y`; a signal: `distance(of, NAME)` and a `detect` on its lane |
| `radius` | number above 0 | required | `detect` `level` |
| `outside` | bool: the test is "outside the circle" | `false` | `detect` `test` `ge`, else `le`; `lane` -1 (the norm) |
| `stay_s` | seconds, 0 or more: how long the test holds for a hit | `0` | `detect` `hold` |
| `speed_below` | number above 0: the test also needs the speed of `of` under it | none | `speed(of)`, a `detect` `le`, `all` of the two tests |
| `speed_lag_s` | seconds above 0 | `0.01` | `speed` `lag` |
| `rate` | `"sample"` or `"frame"`: when every `detect` of the region tests | `"sample"` | `detect` `at`, on each of its detects |

- Test: inside (or outside) the circle, and slow with `speed_below`. The
  test does not include `stay_s`.
- Hits: a hit when the test has been true for `stay_s`, counted from the
  arm or later. A test that is already true at the arm counts from the
  arm (D35 (f)): `entry` `arm` with a stay; `entry` `now` (G16) with
  `stay_s` 0. A region at `rate` frame that is armed between frames
  tests at the next onset.
- A hit's value (a column's `hit`): the value of `of` at the hit's time,
  read with `ysig_value_at(of, t)`; the loader gives `of`'s node a
  history (D38's size). The `ysig_hit` value is not used: with
  `speed_below` the hit detect reads `all` (1), and with `stay_s` its
  value is from the hold's start (sig.h, DETECTORS).
- Nodes. For the test: a `detect` with `out` test, `start` reset,
  `repeat` every. For the hits: a `detect` with `out` hit, `start` arm
  (or reset: the arming rule above), `repeat` once. With `speed_below`,
  a distance test and a speed test (`out` test) feed `all`, and the hit
  `detect` (`ge` 0.5, `hold` `stay_s`) reads `all`; all three take
  `rate`. The loader makes only the nodes that something reads.

#### distance

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `of` | a name with a value of 2 or 3 lanes | required | `distance` input |
| `center` | point | `[0, 0]` | `distance` `point` |
| `scale` | number | `1` | `scale` |

Value: 1 lane, the distance times `scale` (`trial_visuomotor`'s ring has
a diameter of twice the distance).

#### movement

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `of` | a name with a value of 2 lanes | required | `emit`: `kind` 7 (`YIN_KIND_USER + 7`), `control` `YIN_AXIS_POSITION` |
| `onset` | number above 0: the distance from `origin` | required | the collector's choice: `cross` DISTANCE, `level` |
| `from` | a name with a time: the window opens there; a state: at its entry time, or when the recenter lands that is its first step (3.12) | the trial's first frame | `yrsp_arm(c, t)` |
| `origin` | point | the place of `of` as the window opens, or as a later recenter puts it (D44) | `yrsp_set_origin(c, i, x, y)` |

A movement is a response choice only (3.13). Its hit is the response:
an exit and a `from` name it as `response`. The loader refuses a
movement that no response names. Without `origin`, the DISTANCE origin is
the place of `of` before the report that armed it: the last derived event
fed before the arm (response.h, `yrsp_arm()`), with the order of 3.11, as in
`trial_visuomotor`.

A `recenter` of a role that `of` reads moves that place. Without `origin`, it
is no movement: after it, in the open window or before, the movement is
measured from the recentered place (D44; point 5 there has the rule with an
`origin`). For example, a hand at
[40, 0], a state with `{"recenter": "hand", "to": [0, 0]}` and `{"on": "s"}`,
and a movement `from` s with `onset` 10: the response is the first report at
10 or more from [0, 0]. The collector has no event of the recenter, so the
player gives it the place.

#### peak

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `of` | a name with a value | required | |
| `measure` | `"speed"` | `"speed"` | `speed(of, lag_s)` |
| `lag_s` | seconds above 0 | `0.01` | `speed` `lag` |
| `from` | a name with a time: the peak starts again at each of its times | the trial's start | `peak`'s gate: the hit `detect` of a control, the `visible` channel of a stimulus (`channel`), or a selector channel that a state's entry sets |
| `freeze_at` | a control with hits | none | `latch` |

Value: 1 lane, the largest speed since `from` (since the trial's start
with no `from`).

#### moving_target

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `stimulus` | a stimulus whose `x` and `y` follow the value | none | `bind` |
| `x`, `y` | `{"amplitudes": [...], "freqs_hz": [...], "phases": [...]}`: arrays of one length n, 1 to 64, the same for both lanes; amplitudes in `display.units` (a negative one flips its component); phases in radians, a literal array or an array variable | required | `sines` `n` and `data` (lanes x n x 3) |
| `ramp_s` | seconds, 0 or more: the amplitude rises from 0 to 1 over this from time 0 | `0` (none) | `sines` `ramp` |
| `from` | a state: its entry frame's onset is time 0 | the trial's first frame | `ysig_frame_in.base_ns` |

Value: 2 lanes, A(t) x sum of a cos(2 pi f t + phase), A from `ramp_s`.
Time t is the frame's onset minus the `from` state's entry frame's
onset, which the player gives `ysig_frame()` as `base_ns`; before the
entry it is 0 (D39). Two moving targets with a different `from` in one
template are refused (one `base_ns` a frame; G19).

#### trace

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `of` | array of names: roles, controls with a value or a test | required | |
| `rate` | `"sample"` or `"frame"` | `"sample"` | 3.15 |
| `from` | a name with a time: rows from it | the trial's first frame | |
| `to` | a name with a time, or `"end"`: rows up to it | `"end"` | |

- Rows kept (D38): from the latest time of `from`, that row included (a
  sample at a hit's time, or the `from` state's entry frame); up to
  `to`. A row at a control's hit is in; a row at a state's entry frame
  or at the end frame is out when that state or `end` is `to`.
- `rate` `"sample"`: one `join` of the items and one `record` `per`
  sample: a row for each sample that changes the join. At most 4 lanes
  in all (`join`).
- `rate` `"frame"`: one row a frame, each item read at the frame's flip
  record's onset with `ysig_value_at()`, written when the record
  arrives. The loader gives each item's node a history of 4096 values
  (`trial_bimanual`'s ring). A frame whose record has not come 30
  frames later (the player's bound for a row, player.md) is written
  with `t_s` empty and the values read at `planned_s`. No lane limit but
  the data writer's 256 columns.
- The stream is `streams/<trace name>.csv` (3.15).

#### signal_lost (the gaze task; not needed by the acceptance tasks)

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `of` | a role | required | `silent` input |
| `after_s` | seconds above 0 | required | `silent` `after` |

Test: no sample for `after_s`. Hits: when the test becomes true (a
`detect` `ge` 0.5 on the `silent` node).

### 3.8 The graph, `signals` (version 3; D26)

Version 2 refuses `signals` (D26, scope of 2026-11-11). This is the
sketch for version 3, so that version 2's names leave room for it.

| Key | Value | Lowers to |
|---|---|---|
| `op` | an op of `ysig_op_params(YSIG_OP_NONE)`'s values, except `source`, `role`, `channel`, `bind`, `record`, `emit`, and custom ops | `ysig_node.op` |
| `in` | array of names: roles, controls with a value or a test, signal nodes; as many as the op takes (`ysig__ops` `min_in` to `max_in`); no lane suffix (use `select`) | `ysig_node.in[]` |
| a row's name | a row of `ysig_op_params(op)`, with its dot (`"gain.x"`); a row whose unit is `s` is the key `<row>_s` (D4); an `enum` row takes a name of its `values`; a literal, a variable or a lookup | `ysig_node.p[]`; `ysig_set()` per trial |
| `lanes` | 1 to 4: `select`'s output, a generator's | `ysig_node.lanes` |
| `data` | `sines` only: lanes x n x 3 numbers | `ysig_node.data` |

The loader would set a `detect` node's `start`, `repeat`, `out` and
`history` by its use, sort the nodes by their inputs (an object has no
order, D3), and refuse a cycle. A signal node would join the template's
namespace. The designer would show each control's expansion read only,
and the signal nodes for editing.

### 3.9 Names and references

**One namespace per template** (D20 rule 9, completed by D21): the
stimuli, the top-level controls, the template's controls, its states,
its flags and named clicks, and the signal roles. A name that two of
these share is refused. In a template with `states`, `end` and
`response` are reserved, and a state cannot have the name of a template
or of a variable. An event role (`devices`) is named only by a `role`
key. A mark is a label in `events.csv`, outside the namespace (D41). A
flag is read as `$NAME`, so a flag cannot have a variable's name.

**Lanes.** `NAME.x`, `NAME.y`, `NAME.z`, `NAME.w` name one lane of a
value. A name alone is every lane; a name alone in a one-lane place is
refused when its value has more than one lane.

What each key can name:

| Key | Can name | Means |
|---|---|---|
| `of`, a trace's `of` | a role, a control with a value or a test | its value; a region's test as 0 or 1 |
| `{"signal": N}` | a role, a control with a value | its value |
| `when`'s test | a control with a test, or `{"signal": N, "above": L}` | its test |
| an exit's `on`, `until`, `freeze_at` | a control with hits; `on` also `response` | its hit |
| `from`, `to`, a column's `time` and `from` | a stimulus, a control with hits, a state, `response`; `to` also `end` | its time |
| a column's `hit` | a control with hits, and a lane of its `of` | `of`'s value at the hit |

The time of a name, in the running trial:

| Name | Time |
|---|---|
| a stimulus | its first onset (the flip record's onset; the plan until the record comes) |
| a control with hits | its latest hit's time |
| a state | its latest entry frame's onset |
| `response` | `yrsp_result.t_response` |
| `end` | the trial's end frame's onset |

A `from` that starts something again (a peak's gate) takes each time of
its name. A `from` that opens a window (a movement, a trace) takes the
latest time before the window's use. A column takes the latest time in
the trial; it is empty when the name has none.

### 3.10 Value forms (D17, D27)

| Form | Value | Allowed in |
|---|---|---|
| `{"signal": N}` | N's value (one lane in a one-lane place) | a `set` step's `props`; a column; a region's `center` |
| `{"when": TEST, "then": V, "else": V}` | V when the test is true, else the other; V is a literal, a variable, a lookup, or a `when` | a `set` step's `props`; a column |
| TEST | the name of a control with a test, or `{"signal": N, "above": L}`: N's one-lane value at or above L | inside `when` |

The loader refuses the forms everywhere else: in a stimulus's keys, in
`to` and `then` steps, and in methods, `vars`, `devices`, `roles` and
control keys other than `center`.

Lowering. For each stimulus property P (one float field: `color` is
three, `color_r`, `color_g`, `color_b`) that any step gives a form:

- Let F1 to Fk be the distinct forms that steps give P, by their
  canonical JSON. P gets k selector channels S1 to Sk on the timeline
  and k `mux` nodes, written mux(a, b, s) in ysp/sig.h's input order (a
  when s is nonzero, else b): P = mux(F1, mux(F2, ... mux(Fk, channel(C),
  Sk) ..., S2), S1), where C is P's own timeline channel (constants,
  `on`, `off`, tweens). One `bind` row writes P (D17). Every S is 0 at a
  trial's start (3.6), so P starts as C.
- A `set` of Fj lands as `YTL_SET_VALUE` ops: Sj to 1, every other S to
  0. A constant step on P (`set`, `to`, `then`, and `on` and `off` for
  `visible`) sets every S to 0 and writes C. A later `set` of P at the
  same time wins, by the timeline's rule for a channel.
- `{"signal": "N.x"}`: N's node, through `select` for one lane.
- `{"when": T, "then": A, "else": B}`: mux(A, B, T). A literal, a
  variable or a lookup in A or B is a timeline channel that the step
  sets when it lands, read by a `channel` node.
- `{"signal": N, "above": L}`: a `detect` `ge` L (`out` test, `start`
  reset, `repeat` every) on N: a value equal to L is above.
- In a column, a form is read at the trial's end frame, after its
  `ysig_frame()`: a `when` reads its test's node then, and gives the
  literal, variable or lookup that the test selects.

### 3.11 States and exits (D16, D20, D35, D36)

A state:

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `name` | a name (3.9) | required | the state rows' `text` (3.15) |
| `steps` | array of steps (2.5, 3.12) | `[]` | one op table: `ytl_at(&q, entry time)` |
| `exits` | array of exits | `[]` | the player's exit test |
| `max_visits` | integer, 1 or more | none | a count per trial (D20 rule 12) |
| `over` | `{"to": STATE or "end", "outcome": V}`; only with `max_visits` | `outcome` none | |

An exit:

| Key | Value | Default | Lowers to |
|---|---|---|---|
| `on` | a name with hits, or `"response"` (3.9) | one of `on`, `after_s`, or neither (instant) | a hit from `ysig_detected()`; the collector's final response |
| `after_s` | seconds above 0, from the entry frame's onset | | that time |
| `if` | a boolean variable or `"$flag"`; instant exits only | none | read when the state starts |
| `to` | a state or `"end"` | required | |
| `outcome` | as 2.5's `outcome` (D36) | none | the trial's outcome |
| `in` | shared exits only: array of states | required in a shared exit | |

D20's rules 1 to 12 hold as written, with the user's amendment of rule 5
(the note under D20). These rules complete them (D35):

1. **Entry time.** The first state's entry time is the trial's first
   frame's onset. A later state's entry time is the time of the exit
   that led to it: a hit's time, an `after_s` time, or the time its
   steps ended. After an instant exit it is the entry time of the state
   that took it.
2. **Entry frame.** After a hit, the first frame whose onset is at or
   after the hit's time (D16). After an `after_s` exit or a steps' end,
   the frame that the timeline's lead rule gives for that time
   (`ytl_window()`, default lead half a frame; the D20 amendment): the
   player takes the exit before the `ytl_evaluate()` of the first frame
   whose window reaches the time, and builds the next state's table with
   `ytl_at()` at that time, so its steps land on that frame. `after_s`
   counts from the entry frame's onset (D20 rule 2).
3. **Arms.** A state arms the controls that its exits name at its entry
   time (`ysig_arm(g, node, t)`). A hit before that time does not count
   (D20 rule 3).
4. **The order per event** (`trial_visuomotor`'s order,
   trial_visuomotor.c:299-305). The player feeds each poll's events in
   time order (a stable sort by `t`; ysp/input.h does not order sources).
   For each event: `ysig_feed()`; drain the hits (`ysig_detected()`);
   take an exit and arm the next state's controls and the collector;
   then feed the derived events to the collector (`ysig_derived()`,
   `yrsp_feed()`). The earliest pending time wins, then the list order
   (D20 rule 4), among the hits of one event and the `after_s` times
   reached; an `after_s` time T is pending once a drained hit is at or
   after T. The player does not wait for the poll's end, because the
   next state's controls must arm before the next sample. A report that
   arrives in a later poll with a time before a taken exit does not undo
   it.

   DECIDED (2026-11-15, the user), on feeding a poll in one call: first
   "allow, if results match", then, after the check below, "allow, fix
   overflow". The player may feed one poll's events with one
   `ysig_feed_n()`, drain the hits, and take the exits by time, the
   earliest first. The results are those of feeding each event alone:
   every exit, time, value, final-only row and final-only derived
   event. sig.h never falls back on a batch where feeding each event
   alone would not. Only counts differ. `late_hits_voided`,
   `late_frames`, `arm_rows_stale` and `arm_derived_stale` are lower or
   equal. Of the three voided-hit counts only the sum is, since a void
   can move to `arm_hits_superseded`. The guard stops on any of them,
   so a batch never stops where per-event feeding would not. Fed one by
   one, a report can void a hit or change a drawn frame that the next
   report restores, and an at-once row or derived event handed out
   between two reports can change (docs/sig.md, "The batch").
   Checked (2026-11-15, sig.h v0.7.0, Linux desktop, i5-14500):
   - The reference oracle (`tests/adapt/sig_arm_ref.c`) with `SIG_ORACLE_FEEDN=1`, seeds 20261115,
     20261123 and 20261124, late generator on and off, 1,000 cases each:
     without the overflow fix, 131 cases where a batch lost its run
     again (`late_full`, "the batch did not fit") and one `late_far`;
     with it: none, and 14 cases with a different count, each lower
     batched.
   - The model harness, the player with `--test-feed-each` against
     batches, 60 and 500 Hz, 0 and 10 ms late, 1,000 cases each: the
     data files and the `sig_arms` counts equal in every case.
   - The examples (docs/player.md, "Format 3.11 rule 4"): equal but for 4
     `late_frames` more fed one by one, in the bimanual example at 60 Hz,
     10 ms late.
5. **A hit that a frame finds** (a `rate` frame test, a hold that a still
   input completes) starts the next state on the same frame: the player
   adds its op table and calls `ytl_evaluate()` again for the frame (an
   equal onset fires only what was added since, ysp/timeline.h
   EVALUATE). Those events fire with `YTL_EV_LATE` and a residual of 0;
   the player clears the flag on this path, since they land on the frame
   that the rule gives (3.15). A graph input that this second evaluate
   changes (a selector) reaches the graph at the next `ysig_frame()`, a
   frame later.
6. **`at_s` in a state** counts from the state's entry time; it is 0 or
   more (D4), so it is never before the entry. In `events`, `at_s` is
   trial time, as in version 1; the loader refuses an `at_s` after an
   `until`, whose split time it cannot know.
7. **When steps end.** At the end of the state's op table's cursor:
   `wait_s`, `then` and `at_s` move it; `to` does not, and neither does a
   `stagger_s`.

   DECIDED (2026-12-31, the user), on what starts after the end: a step
   whose own time (the cursor at the step) is at or before the end still
   runs when its `delay_s` or its `stagger_s` makes a tween, an onset or
   an offset start after the end, also while later states run. The steps'
   end is no exit: only an exit of the step's own state (rule 8) cancels
   it, and the trial's end ends it. For example,
   `{"on": ["s", "t"], "stagger_s": 0.05}` in a state whose steps end at
   0.02 s shows t at 0.05 s, in the next state. A step whose own time is
   after the end, which only a backward `at_s` makes, never lands. A
   state with exits has no steps' end after its last `until` (rule 10),
   so there such a step lands.

   DECIDED (2026-12-31, the user), on two states' steps on one property:
   - A step that a frame has drawn when an earlier exit of its state is
     found (late input, or a hit between two frames): what it shows stays
     until the next state changes that property, and the next state's step
     wins.
   - A tween that waits for its `delay_s` is dropped when a later state's
     tween of the same property starts before it. For example, `{"to":
     "s", "props": {"x": 50}, "delay_s": 0.13}`, then in the next state a
     jump of x to 20 at 0.03 s: x stays at 20. A `stagger_s` differs: an
     onset at 0.13 s lands after the next state's `off` at 0.03 s.

   Readings of the player, which the user has not decided, on the other
   cases:
   - `on`, `off`, `set` and the value forms: the change with the latest
     time wins, at one time the later state's, whichever lands first. For
     example, a stagger shows t at 0.070 s, and a hit at 0.068 s that the
     next frame finds starts a state with `{"off": "t"}`: t stays on.
   - `to` and `then`: the tween that has started and whose state came
     last drives the property.
8. **Leaving a state while its steps run.** Taking an exit removes the
   state's events that have not fired: the player keeps their ids and
   calls `ytl_remove()` on each. It does not call `ytl_seq_cancel()`,
   which deletes every event of the base from the sequence's first id
   on, later states' events too. A tween in progress keeps the value it
   last wrote; a stimulus that is on stays on.
9. **`until`.** `{"until": C, "timeout_s": t}` in `events` or in a
   state's steps splits the steps there: the steps before it are one
   state with no exits; the wait is a state with no steps and the exits
   `{"on": C, "to": NEXT}` and, with `timeout_s`, `{"after_s": t, "to":
   "end", "outcome": "timeout"}`; the steps after it are the next state.
   So C arms when the steps before `until` end (D35 (h)).
10. **The end.** A state with exits leaves only by an exit. A state with
    no exits goes to the next listed state when its steps end, and the
    last listed state then ends the trial (D20 rule 1). A trial also ends
    at an exit or `over` to `end`. A state whose exits are all instant
    must have a last exit with no `if`, so that it always leaves (the
    loader refuses it otherwise). The end lands as version 1's end MARK;
    the next trial starts on the next frame. With `response_ends_trial`
    true the response is a shared exit to `end` (3.13).
11. **`on: "response"`** takes the final response: the player waits for
    the landing frame's flip record before a response counts
    (`yrsp_set_wait_final()`, player.md "a window with no deadline"), so
    the exit's time is the response's, and it is taken when the response
    is final.

Outcome (D36, decided): any exit and `over` may set `outcome`; the latest
set in the trial wins. The `outcome` column is that value; with none,
version 1's value from the response (`correct`, `wrong`, `responded`, or
`timeout` when no response came before the trial's end); else `"done"`.
A trial whose outcome is in the template's `requeue_outcomes` is
invalid: `ytr_update()` gets `YTR_INVALID`, and a node with `requeue`
calls `ytr_requeue()` for it. Else `ytr_update()` gets the template's
`outcome` (2.5), 1 by default with `states` and no `key_answer`.

### 3.12 Steps

Steps that version 2 adds or changes (2.5 holds for the rest):

| Step | Lowers to |
|---|---|
| `{"until": C, "timeout_s": t}` | 3.11 rule 9 (D16) |
| `{"set": S, "props": {P: FORM}}` | 3.10: `YTL_SET_VALUE` on P's selector channels |
| `{"at_s": t}` in a state | from the state's entry time (3.11 rule 6) |
| `{"recenter": R, "to": [x, y]}` | `ysig_recenter(g, role, x, y, poll)` with the poll's time (D19). At the head of the first state's steps it runs at the trial's start, before `ysig_reset_trial()` (3.6). Elsewhere it runs at its landing frame before `ysig_frame()`. A state whose first step it is arms the controls that its exits name at the later of that call's time and the state's entry time, and takes no exit on them before (the lead rule can land the call up to half a frame before the entry: 3.11 rule 2). A movement `from` that state opens its window at the same time (D44). A state that starts after a `recenter` of an earlier state, and an `until` after one, arm in the same way: at the later of the call and their own start. Not in `after`. Its jump and a movement: 3.7. `to` is in the role's units (cm for `workspace_cm`), not in a cursor's |
| `{"flag": F, "value": B}` | the player sets F when the step lands; `$F` reads it when a later state's table is built |
| `{"mark": NAME}` | as 2.5; NAME is a label (D41) |

A step cannot name a control: a moving target ramps by `ramp_s` (D39).

### 3.13 Responses with signal choices (D34)

A response's choices are key or button choices (2.6), or signal choices,
not both.

| Key | With signal choices | Default | Lowers to |
|---|---|---|---|
| `role` | refused: each movement's `of` gives its input | | |
| `choices` | `[{"signal": MOVEMENT}, ...]` | required | per movement, a `yrsp_choice`: `name` the control's name, `kind` `YRSP_KIND_USER + 7`, `device` its `emit` node's index, `control` `YRSP_AXIS_POSITION`, `cross` `YRSP_CROSS_DISTANCE`, `level` its `onset` |
| `from` | a stimulus | required | `yrsp_set_landing()` on its channel (2.6) |
| the arm | each movement's `from`; movements with different `from` are refused | | `yrsp_arm(c, t)` at that time, then `yrsp_set_origin()` for each movement with `origin` |
| `duration_s`, `minimum_valid_rt_s`, `max_responses` | as 2.6 | as 2.6 | |
| `response_ends_trial` | `true`: with `events`, as 2.6; with `states`, a shared exit `{"on": "response", "to": "end"}` in every state, after their own exits. `false`: no such exit | `false` with signal choices | `yrsp_desc.persist` is its negation |
| `key_answer`, `trigger`, `allow_held_key`, `wait_for_key_release` | refused | | |

`$response` is the movement's name; `$rt_s` is from the `from`
stimulus's onset. A crossing before that onset is EARLY, and the
collector needs a return within `onset` before the next crossing counts
(response.h, CROSSINGS), so a trial with an early crossing usually has
no response. The row adds `rsp_role` (3.15). A key response in a
template with `states` arms at the trial's first frame, as in 2.5.

DECIDED (2026-11-12, the user; part of format finding F37, 2.6): F37
applies to key responses only. A signal-choice response's window with no
deadline closes when the trial ends: the states or the events end it. It
cannot hang the trial, since the trial's own steps end it. So the loader
refuses no signal-choice response under F37. An
exit on an early press needs F3 in ysp/response.h (D20 rule 7; D31).

### 3.14 Variables

Version 2 adds two `vars` forms. Each is valid on a leaf and on a
container; on a container, each leaf under it draws its own, from its own
seed (D29, D30). A leaf whose template reads none of them does not draw
or write them.

| Form | Value | Lowers to |
|---|---|---|
| `{"uniform": [lo, hi], "n": N, "per": "node"}` | N values, uniform in [lo, hi), drawn once per run of the leaf: a number when N is 1, else an array. `n` 1 to 64, default 1; `per` only `"node"`, the default (D29) | the player: for the leaf's j-th `uniform` variable, j its name's rank in byte order among them (from 0), stream splitmix64 from mix64((leaf seed XOR 0xBB67AE8584CAA73B) + (j + 1) x 0x9E3779B97F4A7C15), one output per value, lo + (hi - lo) x (output >> 11) x 2^-53 |
| `{"walk2d": {"step": s, "box": [[x0, y0], [x1, y1]], "start": [x, y]}}` | per trial, a point `step` from the previous trial's point, inside the closed box; the leaf's first trial starts at `start` (default [0, 0]) (D30) | `ytr_var_walk2d()` (G15) |

A `uniform` array is one column of `trials.csv`: a JSON array of its
values in canonical form (`[0.5,-1.25]`), the player's rule for arrays
(player.md).

`walk2d` named NAME defines `$NAME_x`, `$NAME_y`, `$NAME_from_x`,
`$NAME_from_y` and `$NAME_deg` (the direction from the previous point,
counterclockwise on the screen, in (-180, 180]), each a column. A trial
draws a direction until the point is inside the box, at most 10,000
times (as `trial_bimanual`); past that the session stops with a named
error. The box must hold `start`, and `step` must be above 0 and below
half the box's diagonal, so that every point of the box has a step that
stays in it.

### 3.15 Data

**Column forms** (D33), in a template's `columns`:

| Form | Value | Lowers to |
|---|---|---|
| `{"hit": "C.x"}` | the value of C's `of`, lane x, at C's latest hit's time; empty with no hit | `ysig_value_at(of, hit t)`, with a history on `of` (3.7, region) |
| `{"time": N, "from": M}` | N's time minus M's time (3.9), seconds; empty when either has none | |
| `{"signal": "N.x"}` | N's value at the trial's end frame | `ysig_value_of()` after that frame's `ysig_frame()` |
| `{"when": ...}` | 3.10, at the trial's end frame | |

A column whose name ends in `_s` holds seconds (D4): the loader refuses
that name on a `hit`, `signal` or `when` column, and requires it on a
`time` column.

**`trials.csv`.** Version 2 adds to 2.10's row:

- in item 3, each `uniform` and `walk2d` variable (3.14);
- in item 8, after `YRSP_DATA_COLS`, `rsp_role` for a response with
  signal choices: the signal role whose sample crossed (the derived
  event's `code`, low 16 bits, is a node of that role's adapter);
- item 10: each flag, in the order of `flags`, written as `correct` is.

**`events.csv` state rows** (D37). One row per visit of a state, written
when the visit ends and its entry frame's flip record is in:

| Column | Value |
|---|---|
| `kind` | `"state"` |
| `t_s` | the entry frame's onset (its flip record's) |
| `planned_s`, `residual_s`, `frame` | the entry frame's plan, residual and index |
| `text` | the state's name |
| `end_s` | the exit's time |
| `code` | the exit's index: the state's own exits, then the shared ones, in order; -1 when a state with no exits ended its steps; -2 for `over` |

The next row of the trial names the state that the exit entered; the
last row's exit went to `end`. A landing row (`kind` `"onset"` and the
others) of a state's steps that a frame-found hit started has no late
flag (3.11 rule 5).

**`streams/<trace>.csv`** (D38). Lane columns are `<item>_<lane>`
(`hand_x`, `cursor_y`), or `<item>` for a one-lane item (`inside`):

| `rate` | Columns |
|---|---|
| `"sample"` | `trial_index`, `t_s` (the row's sample time), the lanes, `tier`, `device` |
| `"frame"` | `trial_index`, `frame`, `planned_s`, `t_s` (the flip record's onset), the lanes |

Two templates' traces of one name must have the same columns.

Note (2026-11-12, not part of the decision above): the player 0.4.0 adds a
`flags` column, the last, to a frame trace: bit 1 when `t_s` is empty (the
record did not come within 30 frames, or came with no onset), bit 2 when
the values were read at `planned_s` (the next trial's start came before the
record). So 0, 1, 2 or 3; reading F29 of experiment.md.

**Signal roles** (D40). Each source sample that a signal role's adapter
takes is an input row of `events.csv` (`yds_event_from_input()`, `role`
the role's name, `x`, `y`, `value` in device units). `session.json` has,
per signal role, the adapter's name, the device and its identity, the
type, the units, the calibration's hash, and the count of skipped
`recenter` steps. With a cursor from a `workspace_cm` role it also has
`display_units_per_cm`, the k of 3.4. A trial's gain is the value of the
variable or the lookup's `by` in its row of `trials.csv`, or the
definition's number.

### 3.16 The loader's refusals

Each refusal names the key and its line and column, as in version 1.

| Area | Refused |
|---|---|
| File | `version` above 2; a name in both `devices` and `roles`; `signals` (version 3, D26); `display.units` `cm`, or a cursor from a `workspace_cm` role, at a start whose rig has no `view` (the player) |
| Roles | an unknown `type` or `units`; `allow_relative` on a type other than `position2d` |
| Templates | `states` with `events` or `after`; `exits` without `states`; `after` without `events` and with `states`; a template control with a top-level control's name |
| Names | a clash in the namespace (3.9); with `states`, `end` or `response` as a name, or a state with a template's or a variable's name; a flag with a variable's name; a lane that the value does not have; a name alone with more than one lane in a one-lane place |
| Controls | an unknown kind; a key that the kind does not have; a missing required key; `of` naming a trace, a movement or nothing; `role` with `x`, `y` or `mean`, or none of them; a `transform` other than the three forms; `freeze_at` naming a control with no hits; a cursor whose role's units are not the display's or `workspace_cm`; a cursor with roles in two units; a region whose `of` and signal `center` are in two of px, deg and cm (D43); `radius`, `onset`, `speed_below`, `lag_s`, `after_s` or `gain` not above 0; a `gain` above 1e12, or from a variable that a rule draws (`gain` also in a lookup's entry and in a level known at load); `stay_s` or `ramp_s` below 0; a moving target's lanes of different lengths, or more than 64 components; two moving targets with a different `from` in one template (D39); a sample trace of more than 4 lanes; a movement that no response names |
| Value forms | a form outside the places of 3.10; a test naming a name with no test; `above` on a value of more than one lane; a `set` of `x` or `y` of a control's `stimulus`; a place or a length from a role whose units are not the display's; a length in px from a role whose units are not `display_px` (3.4, D43) |
| States and exits | a duplicate state; `to` naming no state; an exit with both `on` and `after_s`; `if` on an `on` or `after_s` exit; `after_s` not above 0; a state whose exits are all instant and whose last exit has an `if`; a shared exit with no `in`, an `in` naming no state, or an instant shared exit; `max_visits` below 1, or one of `max_visits` and `over` without the other; a cycle of instant exits only (D20 rule 6); a `requeue_outcomes` value that no exit, `over` or response can give (a warning) |
| Steps | `until` naming a name with no hits; `timeout_s` not above 0; `at_s` after an `until` in `events`; `flag` naming no flag, or a `value` that is not a bool; a step that names a control; `recenter` in `after`, on a role that cannot be relative, or a `to` that is not a point |
| Responses | signal choices with `role`, `key_answer`, `trigger`, `allow_held_key` or `wait_for_key_release`; signal and key choices in one response; a signal choice naming no movement; movements with different `from` |
| Columns | a `time` column whose name does not end in `_s`; a `hit`, `signal` or `when` column whose name ends in `_s`; `hit` of a name with no hits |
| Variables | `uniform` with `lo` not below `hi`, `n` outside 1 to 64, or `per` other than `"node"`; `walk2d` whose box does not hold `start`, or whose `step` is not above 0 or not below half the box's diagonal |
| Stimuli | `visible` as a key (D41) |

### 3.17 Defaults (D41)

Version 2's keys at their defaults, which the canonical form leaves out
(D2). Version 1's keys keep the defaults of experiment.md's table.

| Object | Key | Default |
|---|---|---|
| file | `roles`, `controls` | `{}` |
| signal role | `type`, `units` | required |
| signal role | `allow_relative` | `false` |
| signal role | `required` | `true` |
| template | `states` | none |
| template | `controls` | `{}` |
| template | `exits`, `flags`, `requeue_outcomes` | `[]` |
| template | `outcome` with `states` and no `key_answer` | `1` |
| state | `name` | required |
| state | `steps`, `exits` | `[]` |
| state | `max_visits`, `over` | none |
| `over` | `to` | required |
| exit | `to` | required |
| exit | `on`, `after_s`, `if`, `outcome` | none (no `on` and no `after_s`: instant) |
| shared exit | `in` | required |
| control | `control` | required |
| cursor | `role`, `x` with `y`, `mean` | exactly one required |
| cursor | `transform`, `gain`, `about` | `"identity"`, `1`, `[0, 0]` |
| cursor | `stimulus`, `freeze_at` | none |
| region | `of`, `radius` | required |
| region | `center`, `outside`, `stay_s` | `[0, 0]`, `false`, `0` |
| region | `speed_below` | none |
| region | `speed_lag_s`, `rate` | `0.01`, `"sample"` |
| distance | `of` | required |
| distance | `center`, `scale` | `[0, 0]`, `1` |
| movement | `of`, `onset` | required |
| movement | `from`, `origin` | the trial's first frame, the collector's last position at the arm |
| peak | `of` | required |
| peak | `measure`, `lag_s` | `"speed"`, `0.01` |
| peak | `from`, `freeze_at` | none (the trial's start), none |
| moving_target | `x`, `y` | required |
| moving_target | `ramp_s`, `from`, `stimulus` | `0`, none (the trial's first frame), none |
| trace | `of` | required |
| trace | `rate`, `from`, `to` | `"sample"`, none (the trial's first frame), `"end"` |
| signal_lost | `of`, `after_s` | required |
| response with signal choices | `choices`, `from` | required |
| response with signal choices | `response_ends_trial` | `false` |
| step `until` | `timeout_s` | none |
| step `recenter` | `to` | required |
| step `flag` | `value` | required |
| `uniform` | `n`, `per` | `1`, `"node"` |
| `walk2d` | `step`, `box` | required |
| `walk2d` | `start` | `[0, 0]` |

### 3.18 Worked examples

Each example names the C program that it is checked against, as 2.14
does. These are the acceptance tests of the version 2 loader and of the
player's lowering and `--sim` run. "Same" means that the column has the
same value. A C column that the definition cannot write is a finding,
listed under each table.

#### Visuomotor rotation (`examples/response/trial_visuomotor.c`)

The C program's defaults: a 1024 x 768 window, target radius 0.35 x 768
= 268.8 px, start circle 12 px, the cursor shown within 0.25 x 268.8 =
67.2 px of the start, movement onset at 0.1 x 268.8 = 26.88 px, 0.25 px
per count, schedule 40, 80, 40 at 30 degrees. `targets.pstb` has
`target_deg` and the target's center in this page's frame: `target_x` =
268.8 cos(deg), `target_y` = -268.8 sin(deg), 8 rows, written by the
pack's source. The rig's adapter for `hand` integrates a raw mouse at
0.25 `display_px` per count.

```json
{
  "format": "ysp-experiment", "version": 2, "name": "visuomotor_rotation",
  "display": { "background": [0.3, 0.3, 0.3] },
  "roles": { "hand": { "type": "position2d", "units": "display_px", "allow_relative": true } },
  "stimuli": {
    "start":  { "kind": "shape", "shape": "circle", "w": 24, "h": 24, "color": [0.9, 0.9, 0.9] },
    "target": { "kind": "shape", "shape": "circle", "w": 24, "h": 24, "color": [0.1, 0.8, 0.2],
                "x": "$target_x", "y": "$target_y", "layer": 1 },
    "ring":   { "kind": "shape", "shape": "circle", "w": 10, "h": 10, "stroke": 2, "color": [1, 1, 0.2], "layer": 2 },
    "dot":    { "kind": "shape", "shape": "circle", "w": 8, "h": 8, "color": [1, 1, 0.2], "layer": 3 }
  },
  "trials": {
    "reach": {
      "controls": {
        "cursor":      { "control": "cursor", "role": "hand", "transform": { "rotation_deg": "$rotation_deg" },
                         "freeze_at": "past_target" },
        "near_start":  { "control": "region", "of": "hand", "radius": 67.2, "rate": "frame" },
        "at_start":    { "control": "region", "of": "hand", "radius": 12, "stay_s": 0.5 },
        "past_target": { "control": "region", "of": "hand", "radius": 268.8, "outside": true },
        "aid":         { "control": "distance", "of": "hand", "scale": 2 },
        "moved":       { "control": "movement", "of": "hand", "onset": 26.88, "from": "at_start" },
        "top_speed":   { "control": "peak", "of": "hand", "from": "at_start", "freeze_at": "past_target" },
        "path":        { "control": "trace", "of": ["hand", "cursor"], "from": "at_start", "to": "past_target" }
      },
      "states": [
        { "name": "back",
          "steps": [{ "on": "start" },
                    { "set": "dot", "props": { "x": { "signal": "hand.x" }, "y": { "signal": "hand.y" },
                                               "visible": { "when": "near_start", "then": 1, "else": 0 } } },
                    { "set": "ring", "props": { "w": { "signal": "aid" }, "h": { "signal": "aid" },
                                                "visible": { "when": "near_start", "then": 0, "else": 1 } } }],
          "exits": [{ "on": "at_start", "to": "go" }] },
        { "name": "go",
          "steps": [{ "on": "target" }, { "off": "ring" },
                    { "set": "dot", "props": { "x": { "signal": "cursor.x" }, "y": { "signal": "cursor.y" },
                                               "visible": { "by": "$feedback",
                                                            "map": { "online": 1, "endpoint": 0, "none": 0 } } } }],
          "exits": [{ "on": "past_target", "to": "show_end" }] },
        { "name": "show_end",
          "steps": [{ "set": "dot", "props": { "visible": { "by": "$feedback",
                                                            "map": { "online": 1, "endpoint": 1, "none": 0 } } } },
                    { "wait_s": 0.5 }, { "off": "target" }] }
      ],
      "response": { "choices": [{ "signal": "moved" }], "from": "target" },
      "record": ["target"],
      "columns": {
        "cross_s": { "time": "past_target", "from": "target" },
        "mt_s": { "time": "past_target", "from": "response" },
        "hand_end_x": { "hit": "past_target.x" }, "hand_end_y": { "hit": "past_target.y" },
        "cursor_end_x": { "signal": "cursor.x" }, "cursor_end_y": { "signal": "cursor.y" },
        "peak_speed": { "signal": "top_speed" }
      }
    }
  },
  "timeline": [
    { "name": "baseline", "timeline_variables": "targets.pstb", "rules": ["order random", "reps 5"],
      "vars": { "rotation_deg": 0, "feedback": "online" }, "trial": "reach" },
    { "name": "rotation", "timeline_variables": "targets.pstb", "rules": ["order random", "reps 10"],
      "vars": { "rotation_deg": 30, "feedback": "online" }, "trial": "reach" },
    { "name": "washout", "timeline_variables": "targets.pstb", "rules": ["order random", "reps 5"],
      "vars": { "rotation_deg": 0, "feedback": "none" }, "trial": "reach" }
  ]
}
```

The C program's `--endpoint-only` sets `feedback` to `"endpoint"` in
`baseline` and `rotation`; `washout` stays `"none"`, so its endpoint is
hidden (trial_visuomotor.c:480, 582). The lookups by `$feedback` have
keys that a leaf does not reach: the pack tool warns once per leaf at
build (2.2). `"record": ["target"]` is the default here (the response's
`from`), written out because the trajectory's times need
`target_onset_s`.

| Field | In the program |
|---|---|
| `hand` role, adapter | Same: `ysig_role` "hand", `position2d`, `display_px`, `allow_relative`; the raw-mouse adapter's integrator at 0.25 px per count (G18 for the profile's block). The program's origin is the window's top-left; this frame's is the center (D22) |
| States `back`, `go`, `show_end` | The program's phases RETURN (HOLD on the first trial), REACH, FEEDBACK |
| `at_start` | Same: `N_HOLD`, `le` 12 on the norm, `hold` 0.5, armed at the trial's start (the program: at the last trial's end frame, one frame earlier) |
| `past_target` | Same: `N_REACH`, `ge` on the norm, armed at the hold's hit time (D35); `entry` `now` (G16) changes nothing here, since the hand is in the start at the arm |
| `cursor`, `freeze_at` | Same `affine` (`angle` -30 about the start); the program freezes by copying the cursor at the crossing, the definition with `latch` (D18): the same sample |
| `dot`, `ring` from `near_start` and `aid` | Same as `place_cursor()`: the hand within 67.2 px, else the ring of diameter 2 d; in REACH the cursor, shown with online feedback; in FEEDBACK the frozen point, hidden with `none` |
| `moved` and the response | Same: `emit` on the hand, a DISTANCE choice of 26.88 px from the hand before the report that ended the hold (3.11 rule 4), `persist`, the target's landing |
| `top_speed` | Speed over 10 ms, as `measure_reach()`, and its peak from the hold's end to the crossing |
| `path` | The `--traj` rows: every hand sample from the hold's hit to the crossing, both included |
| Timeline | Same blocks and rotations; the order differs (3.19, item 2) |

The data columns (`--out`, then `--traj`):

| C column | Definition | Note |
|---|---|---|
| `trial_index` | `trial_index` | Same |
| `block` | `node` | The node's name |
| `cycle` | none | Analysis: `rep` plus 0, 5 or 15 by `node` |
| `target_deg`, `rotation_deg`, `feedback` | table column, `vars` | Same |
| `rt_s` | `rt_s` | Same when `n_early` is 0. After an early crossing the program leaves it empty; the collector gives a later crossing only after a return within 26.88 px (3.13), which the program's script does not make |
| `mt_s` | `mt_s` | Same when `n_early` is 0; the program leaves it empty after an early crossing (trial_visuomotor.c:538-541), the definition writes the crossing minus `t_response`, empty with no response |
| `cross_s` | `cross_s` | Same |
| `hand_third_deg`, `hand_pv_deg` | none | Analysis on `streams/path.csv` |
| `hand_end_deg`, `cursor_end_deg` | `hand_end_x`, `hand_end_y`, `cursor_end_x`, `cursor_end_y` | Analysis: atan2(-y, x) minus `target_deg` |
| `peak_speed_px_s` | `peak_speed` (px per s) | Same rule; the program's lag sample is one of its trace rows, the graph's can be before the hold's end, so they differ only when the peak is in the first 10 ms |
| `n_samples` | none | Analysis: the rows of `streams/path.csv` per trial |
| `input` | none | `session.json`, the role's adapter (D40) |
| `onset_tier`, `onset_src`, `rsp_flags` | same names | Same (`rsp_flags` bits 0 to 14) |
| `move_tier` | `rsp_tier` | Same |
| `early_move` | none | Analysis: `n_early` above 0 |
| `--traj` `trial_index`, `t_s` | `streams/path.csv` `trial_index`, `t_s` | `t_s` minus the row's `target_onset_s` |
| `--traj` `hand_x`, `hand_y`, `cursor_x`, `cursor_y` | `hand_x`, `hand_y`, `cursor_x`, `cursor_y` | Plus 512 and 384 (the window's center) |

Findings. No C column lacks a source: `cycle`, `n_samples`, the angles
and `early_move` are arithmetic on columns and streams, and `input` is
in `session.json`. The program's levels are floats: 268.8f, 26.88f, and
0.25 x 268.8f = 67.19999695 for the cursor's region; the definition's
are doubles, so a norm between the two decides differently. When a frame
finds the hold's hit (a still hand), the `go` state's `set` of `dot`
reaches the graph a frame later (3.11 rule 5): for one frame the dot
shows the hand, not the cursor; the data do not change.

#### Two-mouse tracking and reaching (`examples/response/trial_bimanual.c`)

The C program's defaults: `--mapping split`, `--perturb rotation` at -90
degrees, blocks `T,R,T*,R*,T*,R*,T*,R*,T*,T`, 2 tracking trials and 30
reaches a block, 46 s of tracking, 0.25 px per count at 32 px per cm.
The rig's adapters for `left` and `right` integrate one raw mouse each at
0.25 / 32 = 0.0078125 `display_cm` per count, an exact binary fraction,
as the program's `affine` gives; its `view` is 1024 px over 320 mm. The
program's sum of sines is y up, drawn with `M_YY` = -ppc
(trial_bimanual.c:1063-1065); the y amplitudes below are negated, so the
target moves on the screen as the program's does, and each y value is
the program's with its sign changed, exactly.

```json
{
  "format": "ysp-experiment", "version": 2, "name": "bimanual_tracking",
  "display": { "units": "cm", "background": [0.05, 0.05, 0.05] },
  "roles": {
    "left":  { "type": "position2d_relative", "units": "display_cm" },
    "right": { "type": "position2d_relative", "units": "display_cm" }
  },
  "stimuli": {
    "track_target": { "kind": "shape", "shape": "circle", "w": 1.6, "h": 1.6, "color": [0.35, 0.35, 0.35] },
    "start_circle": { "kind": "shape", "shape": "circle", "w": 2, "h": 2, "color": [0.35, 0.35, 0.35],
                      "x": "$aim_from_x", "y": "$aim_from_y" },
    "reach_target": { "kind": "shape", "shape": "circle", "w": 2, "h": 2, "color": [0.9, 0.9, 0.9],
                      "x": "$aim_x", "y": "$aim_y", "layer": 1 },
    "dot":          { "kind": "shape", "shape": "circle", "w": 0.5, "h": 0.5, "color": [1, 1, 1], "layer": 2 }
  },
  "controls": {
    "cursor": { "control": "cursor", "x": "left.x", "y": "right.y", "stimulus": "dot",
                "transform": { "by": "$perturb", "map": { "none": "identity", "rotation": { "rotation_deg": -90 } } } }
  },
  "trials": {
    "track": {
      "controls": {
        "goal":   { "control": "moving_target", "stimulus": "track_target", "from": "move", "ramp_s": 5,
                    "x": { "amplitudes": [2.31, 2.31, 2.31, 1.76, 1.3, 0.97, 0.73],
                           "freqs_hz": [0.1, 0.25, 0.55, 0.85, 1.15, 1.55, 2.05], "phases": "$phase_x" },
                    "y": { "amplitudes": [-2.31, -2.31, -2.31, -1.58, -1.03, -0.81, -0.7],
                           "freqs_hz": [0.15, 0.35, 0.65, 0.95, 1.45, 1.85, 2.15], "phases": "$phase_y" } },
        "inside": { "control": "region", "of": "cursor", "center": { "signal": "goal" }, "radius": 0.8, "rate": "frame" },
        "ready":  { "control": "region", "of": "cursor", "radius": 0.8, "speed_below": 6.5, "rate": "frame" },
        "frames": { "control": "trace", "of": ["goal", "cursor", "left", "right", "inside"], "rate": "frame",
                    "from": "move" }
      },
      "states": [
        { "name": "iti",
          "steps": [{ "on": ["track_target", "dot"] },
                    { "set": "track_target", "props": { "color": { "when": "inside", "then": [1, 0.85, 0],
                                                                   "else": [0.35, 0.35, 0.35] } } },
                    { "wait_s": 1 }] },
        { "name": "wait", "exits": [{ "on": "ready", "to": "move" }] },
        { "name": "move", "steps": [{ "wait_s": 46 }] }
      ]
    },
    "reach": {
      "controls": {
        "at_start":  { "control": "region", "of": "cursor", "radius": 1, "stay_s": 0.5, "rate": "frame" },
        "moved":     { "control": "movement", "of": "cursor", "onset": 1, "from": "reach_target",
                       "origin": ["$aim_from_x", "$aim_from_y"] },
        "top_speed": { "control": "peak", "of": "cursor", "from": "reach_target" },
        "arrived":   { "control": "region", "of": "cursor", "center": ["$aim_x", "$aim_y"], "radius": 1,
                       "stay_s": 1, "speed_below": 6.5, "rate": "frame" },
        "path":      { "control": "trace", "of": ["cursor"], "from": "reach_target", "to": "arrived" }
      },
      "states": [
        { "name": "begin", "exits": [{ "if": "$first_in_block", "to": "hold_start" }, { "to": "go" }] },
        { "name": "hold_start", "steps": [{ "on": ["start_circle", "dot"] }],
          "exits": [{ "on": "at_start", "to": "go" }] },
        { "name": "go",
          "steps": [{ "on": ["start_circle", "reach_target", "dot"] },
                    { "set": "reach_target", "props": { "color": {
                        "when": "arrived",
                        "then": { "when": { "signal": "top_speed", "above": 39 }, "then": [1, 0.85, 0], "else": [0.1, 0.35, 1] },
                        "else": [0.9, 0.9, 0.9] } } }],
          "exits": [{ "on": "arrived", "to": "end" }] }
      ],
      "response": { "choices": [{ "signal": "moved" }], "from": "reach_target" },
      "columns": {
        "peak_speed": { "signal": "top_speed" },
        "fast": { "when": { "signal": "top_speed", "above": 39 }, "then": 1, "else": 0 },
        "arrived_s": { "time": "arrived", "from": "response" }
      }
    }
  },
  "timeline": [
    { "name": "blocks", "data": { "mapping": "split" },
      "vars": { "phase_x": { "uniform": [-3.141592653589793, 3.141592653589793], "n": 7 },
                "phase_y": { "uniform": [-3.141592653589793, 3.141592653589793], "n": 7 },
                "aim": { "walk2d": { "step": 12, "box": [[-10, -10], [10, 10]] } } },
      "timeline": [
        { "name": "b0_track", "trial": "track", "rules": ["reps 2"], "vars": { "perturb": "none" } },
        { "name": "b1_reach", "trial": "reach", "rules": ["reps 30"], "vars": { "perturb": "none" } },
        { "name": "b2_track", "trial": "track", "rules": ["reps 2"], "vars": { "perturb": "rotation" } },
        { "name": "b3_reach", "trial": "reach", "rules": ["reps 30"], "vars": { "perturb": "rotation" } },
        { "name": "b4_track", "trial": "track", "rules": ["reps 2"], "vars": { "perturb": "rotation" } },
        { "name": "b5_reach", "trial": "reach", "rules": ["reps 30"], "vars": { "perturb": "rotation" } },
        { "name": "b6_track", "trial": "track", "rules": ["reps 2"], "vars": { "perturb": "rotation" } },
        { "name": "b7_reach", "trial": "reach", "rules": ["reps 30"], "vars": { "perturb": "rotation" } },
        { "name": "b8_track", "trial": "track", "rules": ["reps 2"], "vars": { "perturb": "rotation" } },
        { "name": "b9_track", "trial": "track", "rules": ["reps 2"], "vars": { "perturb": "none" } }
      ] }
  ]
}
```

The container's `uniform` and `walk2d` draw in each leaf, from the leaf's
seed (3.14): each tracking block gets its own phases, each reach block
its own walk from [0, 0]. A tracking leaf does not draw `aim`, and a
reach leaf does not draw the phases (3.14). `--perturb mirror` is `"mirror": { "mirror_deg": 45 }` in
the cursor's map: the program's swap of x and y in its y-up frame.
`--mapping mean` is `"mean": ["left", "right"]` in place of `x` and `y`.

| Field | In the program |
|---|---|
| `left`, `right`, adapters | Same counts: `B_SRC_L`, `B_SRC_R` and the integrators; the program's `affine` to cm (1 / 32, y up) is the adapter's scale (y down, D22) |
| `cursor` | Same: `select` x of L and y of R, `join`, then `affine` by block (`set_graph_block()`); `rotation_deg` -90 is the program's `angle` -90 in y up (D22) |
| `goal` | `sines` of 7 components per lane, from the first moving frame; the program scales by its timeline channel `AMP` (a float tween), the definition by `sines`' `ramp` (double), so the first 5 s differ in the last bits. The program draws the phases per block from its own generator, the definition per leaf (D29) |
| `iti`, `wait`, `ready` | `S_T_WAIT`: the cursor within 0.8 cm of the center and slower than 6.5 cm/s, tested once a frame, at least 1 s after the last tracking trial's end |
| `inside` and the target's color | Same test, once a frame: the cursor within 0.8 cm of the target |
| `move` | `S_T_MOVE`: 46 s from the first moving frame, then `END_OF_TRACK`. On the end frame the program draws the target at the center; the definition draws it at its last value (drawing only) |
| `frames` | The `--track` rows, from the first moving frame (the program's k = 0, trial_bimanual.c:1494-1508) |
| `begin`, `hold_start`, `at_start` | `S_R_START`: the first reach of a block waits 0.5 s in the start circle, tested once a frame |
| `aim` (`walk2d`) | `new_target()`: 12 cm from the last target, inside 20 x 20 cm (a closed box), at most 10,000 draws |
| `moved` and the response | Same: `emit` on the cursor, a DISTANCE choice of 1 cm from the start's center (`yrsp_set_origin()`), armed at the target's frame |
| `top_speed` | `peak_run`: the largest `B_SPEED` (10 ms) since the target appeared |
| `arrived` and the color | `S_R_REACH`: within 1 cm of the target and slower than 6.5 cm/s for 1 s, once a frame; white until the hold starts, then yellow above 39 cm/s, else blue |

The data columns (`--reaches-out`, `--out`, `--track`; y columns of the
definition are y down, D22):

| C column | Definition | Note |
|---|---|---|
| `reach_index` | none | Analysis: the rank of the row among `trial_type` `reach` |
| `block` | `node` | `blocks/b1_reach` for block 1 |
| `block_reach`, `block_trial` | `index` | Same |
| `perturbation` | `perturb` | Same |
| `mapping` | `mapping` | Same (`data`) |
| `start_x_cm`, `start_y_cm` | `aim_from_x`, `aim_from_y` | y with a sign change |
| `target_x_cm`, `target_y_cm`, `target_deg` | `aim_x`, `aim_y`, `aim_deg` | y with a sign change; the draws differ (3.19, item 2) |
| `rt_s`, `onset_tier`, `onset_src`, `rsp_flags` | same names | Same |
| `move_tier` | `rsp_tier` | Same |
| `move_hand` | `rsp_role` | `left` and `right` for L and R |
| `init_err_deg` | none | Analysis on `streams/path.csv`: the program reads the collector's trace, the same cursor samples |
| `peak_speed_cm_s` | `peak_speed` (cm per s) | The program reads it at the last hold's start, the definition at the trial's end; they agree while the hold's speed stays under the peak |
| `fast` | `fast` | `above` is at or above 39; the program's is above |
| `mt_s` | `arrived_s` | Analysis: `arrived_s` minus 1 (`stay_s`): the program measures to the hold's start |
| tracking `trial_index` | none | Analysis: the rank of the row among `trial_type` `track` (the definition's `trial_index` is the session's) |
| `mse_cm2` to `r_theta_deg` | none | Analysis on `streams/frames.csv` |
| `n_frames`, `n_missed` | none | Analysis: the rows of `streams/frames.csv`, joined to `frames.csv` for `dropped` |
| `n_norecord` | none | Cannot be written: the player waits for every flip record (player.md) |
| `n_other` | none | Cannot be written: an adapter takes only its own device, and nothing counts the others |
| tracking `onset_tier`, `onset_src` | none | Analysis: the `move` state row's `frame` (3.15), joined to `frames.csv` |
| `--track` `t_s` | `t_s` | Minus the first row's `t_s` of the trial |
| `--track` `cursor_x`, `cursor_y`, `l_x`, `l_y`, `r_x`, `r_y` | `cursor_x`, `cursor_y`, `left_x`, `left_y`, `right_x`, `right_y` | y with a sign change |
| `--track` `target_x`, `target_y`, `inside` | `goal_x`, `goal_y`, `inside` | Not the same: the program writes the target at the frame's planned onset (its base time) and `inside` from it and the cursor at the flip record's onset; the definition reads both at the record's onset, from the rings. y with a sign change |
| `--freq` | none | Analysis on `streams/frames.csv` |

Findings:

- Two C columns cannot be written: `n_norecord` and `n_other`. The rest
  that have no column are arithmetic on columns and streams.
- The program tests "still" with the cursor's change from one frame's
  onset to the next; the definition's `speed_below` uses ysp/sig.h's
  `speed` over 10 ms. Frames near 6.5 cm/s can decide differently, and
  then the tracking start, the reach's end and `mt_s` differ. Proposal:
  the program moves to the graph's `speed`, as `trial_visuomotor` moved
  its hold to a `detect`; no header changes.
- The program waits 1 s from the last tracking trial's end, and not after
  a reach block; the definition waits 1 s from each tracking trial's
  start, one frame after the last one's end.
- The next reach target comes one frame later than in the program: a
  trial starts on the frame after the last trial's end frame (3.11 rule
  10).
- A bug in the program, for the acceptance task to fix: while it waits
  for the first reach of a block (`S_R_START`) it draws the start circle
  at `start_c`, the last block's final target, but tests the hold at the
  center (trial_bimanual.c:1446, 1569). The definition draws the circle
  at the center, where it tests.
- At a block's first trial the cursor's new `transform` reaches the held
  cursor at the hand's next report (G17); the program reads its frame
  cursor with `ysig_value_at()`, which applies the new block's map. With
  a hand that does not move, `ready` and `inside` can read the old map.

### 3.19 What the acceptance runs need besides the format

1. **A scripted participant for signal roles.** `--participant` takes key
   presses only (player.md). The runs need each role's samples: a file
   of `t_s, role, x, y` in device units, which the C program writes from
   its own model with a test-only option, so both read the same samples.
2. **The same order and draws.** The definition draws its target order,
   its phases and its walk from D8's streams; the C programs draw from
   their own generators. As for the RDK (player.md, "Comparison with
   the C programs": `--trial-seeds`), each C program needs a test-only option that takes
   the player's order and draws, or the comparison sorts rows by block
   and target.
3. **A test rig profile with adapters**: `view` 1024 px over 320 mm,
   and the scales of 3.18 (G18, or a `--sim`-only adapter).
4. **The header changes**: G14 (`YGFX_CM`) and G15 (`walk2d`) for
   `trial_bimanual`; G16 (`entry` `now`) for both, since every region
   hit with `stay_s` 0 lowers to it (D35): `trial_bimanual`'s `ready`
   needs it for its data, `trial_visuomotor`'s `past_target` only for
   the lowering, with no data change. G17 removes a difference at
   `trial_bimanual`'s block changes.
5. **Fixes to `trial_bimanual`**: the start circle's place (3.18), and,
   if the comparison is to be exact, its speed test (3.18).
