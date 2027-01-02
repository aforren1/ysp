# ysp/experiment.h design notes

This note explains why `ysp/experiment.h` has its current form and
records what was measured. The header's top comment is the reference for
the calls (USAGE, THE CHECKED FORM, REFUSALS, THE HOST, CANONICAL BYTES,
BOUNDS AND MEMORY). How-to guides and the format references come first,
then the gaps and readings of the format, the limits, the Decisions table
and the Measurements.

The loader reads a definition of format version 1 or 2
([experiment_format.md](experiment_format.md), parts 2 and 3) into a
checked, fully defaulted form. It does not lower the form to ysp/trials.h,
ysp/timeline.h, ysp/gfx.h, ysp/response.h or ysp/sig.h, and it runs nothing.
The player lowers both versions; version 2 runs on `--sim` when it has a
signal role (G18).

The measurements come from the Linux desktop (an Intel i5-14500 with
Debian 12 and gcc 12.2) unless a row names another machine.

## How-to: load a definition

1. Make an arena: `yjs_arena_init(&a, buf, cap)` (the caller's memory) or
   `yjs_arena_init_heap(&a, 0)`.
2. Fill a `yexp_host` with the functions you have, or give NULL.
3. Call `yexp_load(&a, text, n, &host, &def, &report)`.
4. On `YEXP_ERR_REFUSED`, print `report.diags[i]`: its line, column and
   message. `report.n_errors` and `report.n_warnings` count all
   diagnostics. `report.run` and `report.skipped` show which host checks
   ran.
5. Read `def`. Every key that has a default holds it. Use
   `yexp_prop_get()` to find a stimulus or method key.
6. Call `yjs_arena_free(&a)` to free the form.

## How-to: get the canonical bytes and the experiment ID

1. Load the definition.
2. Call `yexp_canonical(def, &a, &bytes, &n, id)`.

`bytes` is ysp/json.h's canonical form with keys at their defaults left
out, and one LF after the value. `id` is the SHA-256 of those `n` bytes.

## How-to: get a version 1 file's bytes under version 2

1. Load the definition.
2. Call `yexp_migrated(def, &a, &bytes, &n, id)`.

For a version 1 file, `bytes` are its canonical bytes with `"version": 2`
and no stimulus `visible` key (format 3.2). They load as version 2 to the
same form and give themselves back. `yexp_canonical()` still gives the
version 1 bytes, so the experiment ID of a version 1 file does not change.
D12 asks the player to record both SHA-256s. For a version 2 file the two
calls give the same bytes.

## How-to: read the version 2 parts of the form

1. `def->sigroles` are the signal roles, sorted by name: type, units, lanes.
2. `def->controls` are the top-level controls; `t->controls` a template's.
   Each control has its keys as a `yexp_prop` list, as a stimulus has, and
   its names resolved into `yexp_ref`: what the name is
   (`YEXP_REF_ROLE`, `_CONTROL`, `_STATE`, `_STIMULUS`, `_RESPONSE`,
   `_END`), its index or control, its lane, and the lanes it reads.
3. `t->uses_top[i]` is 1 when template `t` names top-level control `i`,
   directly or through another control. Its graph needs a copy of it (3.6).
4. `t->states` is NULL for a template with `events`. Each state has its
   steps and its own exits; `t->exits` are the shared exits, each with
   the indices of its states in `in`.
5. A `set` step's property, a column and a region's `center` can hold a
   value form: `YEXP_V_SIGNAL`, `YEXP_V_WHEN` (with a `YEXP_V_TEST` or a
   `YEXP_V_SIGNAL` with `by` as its test), `YEXP_V_HIT`, `YEXP_V_TIME`.
6. A node's `vars` can hold `YEXP_V_UNIFORM` and `YEXP_V_WALK2D`.
7. Use `yexp_sigrole_get()` and `yexp_control_get()` to find one by name.

## How-to: change the gain between the hand and the cursor

Use this for visuomotor gain adaptation, or for a hand whose positions are
in centimeters. On a rig, the hand is a raw mouse: the rig profile has no map
for a tablet (format 3.5).

1. Give the role `"units": "workspace_cm"`. The rig profile then gives the
   centimeters per count of each device (its `signals`), and its `view`
   gives the size of the display.
2. Give the cursor a `gain`: a number above 0, a variable or a lookup. 1
   moves the cursor as far as the hand moves, in all `display.units`.
3. Put the numbers of a control in the units of what it tests: `of` the
   hand in cm, `of` the cursor in `display.units`. Do not mix the two: on
   a display in `px` or `deg` the loader refuses the hand as a stimulus's
   place or size (`x`, `w`), and a region with one of `of` and `center`
   from the hand and the other from the cursor. Use the cursor for both
   (`{"signal": "cursor.x"}`). For a size, use a second cursor with no
   `gain` and no `transform`: a size from a cursor with a gain or a
   rotation changes with them. A few lengths, such as `stroke`, are in px
   on every display and take a role in `display_px` only. To drive one from
   the same hand on a display in `deg` or `cm`, use a second cursor whose
   `gain` is the display's px per unit (format D43).
4. Put the start position where a change of gain does not move the cursor.
   The cursor is at `about` when the hand is at `about` / k (format 3.4),
   at every gain. At any other hand place, a change of gain moves the
   cursor at the trial's start.
   - A start at the center of the display: leave `about` at its default,
     [0, 0], and give `recenter` the point [0, 0].
   - A start off the center: use `display.units` `cm`, and give `about` and
     `recenter` the same point, for example [0, 6]. The cursor is then at
     [0, 6] cm at every gain.
   - Do not give `about` another value than [0, 0] on a display in `px` or
     `deg` if a `recenter` places the hand. `recenter` is in cm of the hand,
     and `about` / k depends on the rig. With `about` [0, 200] px,
     `recenter` to [0, 0] and 32 px per cm, the gains 1, 2 and 0.5 start
     the cursor at y = 0, -200 and 100 px.
5. To draw the gain at random for each trial, use a node's `vars`:
   `{"gain": {"choice": [0.5, 2]}}`. A variable that a rule draws
   (`var gain choice 0.5 2`) is text, and the loader refuses it here.

Example: a block at gain 1, then one at gain 0.6. A movement of the hand of
1 cm is the response. The trial ends when the cursor is 250 px from the
center, which is a longer movement of the hand at gain 0.6.

```json
{
  "format": "ysp-experiment", "version": 2, "name": "gain_adaptation",
  "roles": { "hand": { "type": "position2d", "units": "workspace_cm", "allow_relative": true } },
  "stimuli": {
    "target": { "kind": "shape", "shape": "circle", "w": 24, "h": 24, "x": 250 },
    "dot":    { "kind": "shape", "shape": "circle", "w": 8, "h": 8, "layer": 1 }
  },
  "trials": {
    "reach": {
      "controls": {
        "cursor": { "control": "cursor", "role": "hand", "gain": "$gain", "stimulus": "dot" },
        "home":   { "control": "region", "of": "hand", "radius": 0.5, "stay_s": 0.3 },
        "moved":  { "control": "movement", "of": "hand", "onset": 1, "from": "home" },
        "past":   { "control": "region", "of": "cursor", "radius": 250, "outside": true },
        "path":   { "control": "trace", "of": ["hand", "cursor"], "from": "home" }
      },
      "states": [
        { "name": "wait", "steps": [{ "on": "dot" }], "exits": [{ "on": "home", "to": "go" }] },
        { "name": "go", "steps": [{ "on": "target" }], "exits": [{ "on": "past", "to": "end" }] }
      ],
      "response": { "choices": [{ "signal": "moved" }], "from": "target" },
      "columns": { "hand_x_cm": { "signal": "hand.x" }, "cursor_x_px": { "signal": "cursor.x" } }
    }
  },
  "timeline": [
    { "name": "baseline", "trial": "reach", "rules": ["reps 20"], "vars": { "gain": 1 } },
    { "name": "adapt", "trial": "reach", "rules": ["reps 60"], "vars": { "gain": 0.6 } }
  ]
}
```

To find the gain and the scale again from the data: `gain` is a column of
`trials.csv`, and `session.json` has `display_units_per_cm` (format 3.15).

## How-to: supply a host

Fill only the functions that you have. A NULL function skips its check, and
`report.skipped` records it.

| Function | Check | Who has it |
|---|---|---|
| `entry()` | a pack entry exists: `timeline_variables`, `font`, `texture` (and a variable's levels), `artwork`, `audio`, `video` | pack tool, player |
| `column()` | a table's columns and their types: unknown names, built-in names (2.3), a column used where its type does not fit (a string in a number key or an `if`, a number as a text) | pack tool, player |
| `level()` | a column's levels: a lookup's `map` (2.2), the entries a `texture` column names, 0 and 1 for an integer column in an `if` | pack tool, player |
| `role()` | a role against the rig (`yrig_load()`) | player |
| `param()` | a stimulus or method value against a header's parameter table (range, enum) | designer, player |
| `rules()` | `ytr_rules()` and a dry `ytr_open()` of a leaf | player, designer |
| `check_ops()` | `ytl_check_ops()` of a template at the variables' extremes | player, designer |
| `sigrole()` | a signal role against the rig (version 2, format 3.5): the profile has an adapter for it, `ysig_open()` takes its type and units, its device opens | none yet: the rig profile has no adapter block (G18) |

`sigrole()` gets a `yexp_sigrole`: name, type, units, lanes,
`allow_relative` and `required`. A host that has the profile's adapter
block refuses a required role with no adapter, a relative adapter under
`position2d` without `allow_relative`, and an adapter of another type or
units, with a message the loader prefixes with the role's name. The bit
`YEXP_CHECK_SIGROLES` is set in `report.run` or `report.skipped` only when
the file has signal roles, so a version 1 file's report does not change. The
check of a `recenter` on an absolute adapter is the player's, at run time
(D19's note).

The header stays free of ysp/gfx.h and ysp/screen.h, so the loader can
build in a tool with no SDL. Without `column()`, a name that nothing else
defines and that has a table in scope is taken to be a column of that
table: the file may still be valid. A level of 256 bytes or more is read
again at its length. A level above 65536 bytes, more than 65536 levels, or a
level that changes between the two reads clears `YEXP_CHECK_LEVELS` from
`report.run` and sets it in `report.skipped`. The header forces a NUL at the
end of every message a host fills, and the work limit bounds `column()`.

## Reference: from a table name to a definition key

The stimulus, method and step keys come from the headers' parameter tables
as they stood when version 1 was fixed. `yexp_defaults(1, &n)` lists every
row: section, kinds, type, key, default and enum values. The test
`tests/adapt/experiment_tables_test.c` compares every row with the live
tables. A failure means that a header moved a default: the lowering must
then write the format's value into that desc field.

| Table | Rule | Exceptions |
|---|---|---|
| `ygfx_params()` | the row's name is the key, for the format kinds the row's `kinds` reach | `color_r`, `color_g`, `color_b` are the one key `color`, `[r, g, b]` |
| `ygfx_enum_params()` | the row's name; a value is a name in the row's `values` | rows without `values` (`square`, `octaves`, `linear`, ...) are integers |
| `yrdk_params()` and `yrdk_desc` | the row's name; a desc field's name | `aperture` and `edge` are `yrdk_desc`'s; `lifetime_ns` is `lifetime_s` and `frame_ns` is `frame_s`; `seed` (D8), `stream` and `mem` are no keys |
| `yst_params()` | the row's name | `n_steps` comes from the length of `steps` |
| `yqst_params()` | the row's name | `n_stim`, `n_param`: from the lengths; `stim[]`, `param[]` are the keys `stim` and `param`, arrays of axes |
| `yaep_params()` | the row's name, dots included (`"hyperparams.lengthscale"`) | `n_dims`: from `lo` and `hi`; `dims` names the dimensions |
| `yrsp_params()` | `duration_ns` is `duration_s`; `min_rt_ns` is `minimum_valid_rt_s`; `max_responses`, `allow_held_key`, `wait_for_key_release` by name | `persist` comes from `response_ends_trial` at lowering; the rest (`mode`, `trace_*`, `choices.*`) are not keys of version 1 |
| `ytl_op_params()` | `tween.duration_ns` is `duration_s`; `tween.delay_ns` is `delay_s`; `tween.ease` is `ease` | |
| `ydev_params()` | `pulse_ns` is `pulse_s` | the rest stay in the rig profile (devices_spec 11.1) |
| `yvid_params()` | the row's name, on the `video` kind | |

A stimulus's `size` is the layout key on `text` (required, a literal) and
the table's `size` on `artwork`.

## Reference: the format's defaults, version 1 (D2)

A key marked "none" has no default and no value when left out; a key marked
"required" is refused when left out. The stimulus and method rows are in
`yexp_defaults()`, one row per key; they are the parameter tables' defaults
at version 1, listed by the test above.

| Object | Key | Default |
|---|---|---|
| file | `format`, `version`, `trials`, `timeline` | required |
| file | `name` | `""` |
| file | `session` | `{"fields": {"participant": {"type": "integer", "required": true}}}` |
| file | `display`, `web`, `devices`, `stimuli`, `methods` | `{}` |
| session field | `type`, `required` | required |
| display | `units` | `"px"` |
| display | `background` | `[0.5, 0.5, 0.5]` |
| display | `calibration` | `"optional"` |
| display | `min_tier` | `0` (none) |
| web | `allowed` | `false` |
| web | `exclusion` | none |
| role | `direction`, `family` | required |
| role | `required` | `true` |
| role | `min_tier` | `0` (none) |
| role | `pulse_s` | `0` |
| role | `kind` | `""` |
| role | `buttons`, `map` | `{}` |
| stimulus | `kind` | required |
| stimulus | `layer` | `0` |
| method | `type` | required |
| method | `scale` | `"linear"` |
| method | `estimate` | stair `"reversals"`; quest and aep `"mean"` |
| template | `events`, `after` | `[]` |
| template | `columns` | `{}` |
| template | `outcome` | `"correct"` with a response; empty with none |
| template | `method_value` | `"$level"`; none when no leaf with tracks runs the template |
| template | `record` | the response's `from` and any stimulus with a trigger at its onset (D10) |
| template | `response` | none |
| response | `role`, `from` | required |
| response | `choices`, `key_answer`, `trigger` | none |
| response | `duration_s`, `minimum_valid_rt_s`, `max_responses` | `0` |
| response | `response_ends_trial` | `true` |
| response | `allow_held_key`, `wait_for_key_release` | `false` |
| node | `name` | required |
| node | `timeline`, `trial` | exactly one |
| node | `timeline_variables`, `if`, `unless`, `loop`, `requeue` | none |
| node | `rules`, `tracks` | `[]` |
| node | `vars`, `data` | `{}` |
| node | `interleave` | `"random"` |
| node | `track_rate` | `0` (the rule of ytr_desc: 1 with no conditions, 0 with no tracks, required with both) |
| node | `repetitions` | `1` |
| node | `record_data` | `true` |
| step | `stagger_s`, `duration_s`, `delay_s` | `0` |
| step | `ease` | `"linear"` |

## Reference: the format's defaults, version 2 (D41)

`yexp_defaults(2, &n)` lists version 1's rows with part 3's changes (a
stimulus's `visible` is a step's property only, `display.units` has `cm`,
the template's `outcome` has a second row for a template with states,
default `1`) and the rows of the sections version 2 adds: `signal role`,
`control` (one `kinds` bit per kind of control, in 3.7's order), `state`,
`over`, `exit` (bit 0 a state's own, bit 1 a shared exit), `response with
signal choices`, `uniform`, `walk2d`, and the template's and the steps'
new keys (steps: bit 11 `until`, 12 `recenter`, 13 `flag`). The table is
format 3.17's: `tests/adapt/experiment_test.c` reads 3.17 from the format
page and compares every row, and requires every row that version 2 adds
to be in 3.17 or in its list of nine with a reason (a form's own key,
a step's verb, the signal response's keys "as 2.6", `over`'s `outcome`).

## Gaps found in the format

These are the places where the format is silent or ambiguous. The list
gives the choice the loader made; a later version of the format can
decide otherwise.

| Section | Gap | Choice here | Proposal |
|---|---|---|---|
| D1 | `note` on a named set: a member, or a note? | a string `note` is the set's note | say so in D1 |
| 2.1 | `session.fields` without `participant`; field `type` and `required` have no default | refused; both keys required | list them |
| 2.2 | a lookup in a duration key | allowed, each map value a duration | say so |
| 2.4, 2.5 | a container with no leaf, a template or stimulus that no node reaches | a named warning: its variables were not checked | say so |
| 2.2, 2.3 | `$contrast_shown` with two michelson stimuli, also inside a lookup | refused | a per-stimulus variable if a task needs two |
| 2.1 | `participant` as a string or `required: false`: `rules` needs an integer | accepted; the lowering must refuse a string for `@participant` | require integer and required |
| 2.2 | a gamut on itself or in a cycle of gamuts | accepted (a gamut is on the color path, not on the value); a gamut on an enum or a text is refused | say so |
| 2.3 | an outer `vars` shadows a closer table column (the pack tool's order: vars, then tables) | as the pack tool | say which is nearest |
| 2.4, 2.5 | an empty `timeline`, `{"on": []}` | accepted: they do nothing | say so, or refuse |
| 2.3 | `$estimate` is "after the update", and `after` runs before the update (1.2) | known only in `columns` | say so |
| 2.3 | whether a `vars` value is known before trial start | no: trial start, as the table says, so a node's `if` cannot read it | say so |
| 2.4 | `name` not marked required | required | mark it |
| 2.4 | `rules`, `tracks`, ... on a container, and a container's row order | refused; table order | say which keys are leaf-only |
| 2.5, 2.6 | no default for `interleave`, `track_rate`, `repetitions`, `record_data`, `ease`, `stagger_s`, a step's `duration_s` and `delay_s`, a role's `required`, `min_tier`, `kind`, `estimate` per method | the table above | adopt it |
| 2.5 | `{"mark": NAME}`: is "end" reserved (2.5 has an implicit `end` MARK)? no name rule | any non-empty string | reserve `end` |
| 2.6 | which response keys are required | `role`, `from` | say so |
| 2.7 | "Each is a literal, not a variable": but `text` takes a variable in the examples | literal for all but `text` | say "all but `text`" |
| 2.7 | on an `rdk`, `edge` and `aperture` name both yrdk's and gfx's field | yrdk's `edge`; one `aperture` for both | `dot_edge` for gfx's |
| 2.7 | `sound` and `video`: no parameter table | `audio` plus `db`, `channels`, `offset`, `frames`, `loops`; `video` plus yvid's rows and the image's | list them |
| 2.7 | `visible` is a table row, but `on` and `off` drive it | key kept with the table's default | drop the key |
| 2.8 | a quest axis cannot express `param[].prior`, `nuisance` or `stim[].values` as a grid of points | refused | an object axis form |
| D10 | "a trigger at its onset" with steps in `if` | an `if` body counts as inline; `wait_s`, `at_s` and `then` end the onset | say so |

### Readings of part 3

Where part 3 is not exact enough to write the loader, the loader takes the
reading below and marks it in the code as "finding Fn". A line number
(l.) is the line of [experiment_format.md](experiment_format.md) when the
reading was taken and can move; the section number is the reference.

| Id | Section, line | Gap | Reading taken |
|---|---|---|---|
| F1 | 3.3 l.1508, 3.9 l.1807 (D25) | What a top-level control's keys may name: a state, a flag, `response` exist only in a template | Only what every template has: signal roles, stimuli, top-level controls |
| F2 | 3.10 l.1852 | The type of `above`'s level L | A number, a variable or a lookup, as 3.7 has for a control's numbers (it lowers to a detect's level) |
| F3 | 3.11 rule 9, l.1958 | `until` in a state that has exits: which part of the split takes the exits | The state's exits arm at its entry and stay armed (rule 3); `until` splits the steps only |
| F4 | 3.11 rule 9, l.1958; 3.12 l.1993 | `until` in an `if` or `unless` body, or in `after` | Refused: rule 9 places it in `events` or a state's steps |
| F5 | D20 rule 6, l.443 | Whether a no-exit state's end of steps and `over` are edges of a cycle | Every edge that is not an `on` or `after_s` exit counts ("every cycle must contain an exit that waits"); a no-exit state whose steps hold an `until` waits there |
| F6 | 3.11 l.1902; D20 rule 2, l.426; rule 9, l.1958 | An exit's `outcome` is "as 2.5's", but 2.5 refuses text and D20 and rule 9 use text (`"timeout"`, `"too_many_breaks"`) | Text, an integer or a boolean, literal, variable or lookup: the `outcome` column's value |
| F7 | 3.4 l.1534; 3.16 l.2117 | 3.4: every value that drives x, y, w or h is in `display.units`; 3.16 refuses only a cursor | A cursor's roles (`role`, `x`, `y`, `mean`) have the display's units or are all in `workspace_cm` (D42), with or without `stimulus`. In a `set` step, a place or a length from a role whose units are not the display's is also refused (a length that is always in px takes `display_px` only), and so is a region whose `of` and signal `center` are in two units (D43). Nothing else is checked: D43 lists what loads |
| F8 | 3.7 l.1619 | A point's length, also for a 3-lane `of` | `[x, y]`, two elements |
| F9 | 3.16 l.2117 | No refusal for controls that read each other in a loop (`of`, `center`, `freeze_at`, `from`), which no graph opens | Refused |
| F10 | 3.10 l.1858 | `{"signal": N}` in `color` (three fields) | N gives as many lanes as the place: 3 in `color`, 1 elsewhere |
| F11 | 3.7 l.1718 | "A movement that no response names" for a top-level movement | Refused when no template's response names it |
| F12 | 3.7 l.1660; 3.16 l.2118 | 3.7: no step gives x or y of a cursor's stimulus; 3.16 lists a `set` | Any step (`set`, `to`, `then`) that gives x or y of the stimulus of a cursor or a moving target in the template's graph |
| F13 | 3.14 l.2041 | A walk's variable (`aim_x`) and a vars name of the same node | Refused as a duplicate |
| F14 | 3.12 l.1997; D20 rule 10, l.456 | Where `$FLAG` reads | A state's steps, an exit's `if`, a column; not `events` |
| F15 | 3.11 l.1892; 3.17 | 3.17 lists `over`'s `to` and not its `outcome` | Default none, as 3.11 says |
| F16 | 3.11 "Outcome (D36)", l.1978; 2.3 l.994 | The levels of `$outcome` where exits set the outcome, and whether `$outcome` needs a response there | Decided: experiment_format.md has it under D36. In a template with states, or with an `until` that has `timeout_s` (D36 templates): every outcome an exit or an `over` can set (a literal's text, a variable's or a lookup's levels), `"timeout"` of an `until` with `timeout_s`, and, only where a trial can reach `end` with no outcome set, the response's levels (`correct` and `wrong`, or `responded`, and `timeout`) or `"done"` with no response. `$outcome` needs no response there. "Can reach `end` with no outcome set" is a search over the exits, `over` and step ends that set none (the latest outcome set wins, so one set stays set); a key response with `response_ends_trial` ends any state with none. The same set decides the `requeue_outcomes` warning |
| F17 | 3.14 l.2044 | A `walk2d` box of zero width or height with a `step` above 0: 3.14's rule (a step below half the diagonal) holds, but a drawn direction almost never keeps the point in the box | Accepted, as 3.14 reads; the session stops at run time after 10,000 draws with its named error |
| F18 | 3.7 l.1713; 3.9 l.1828 | A movement's `from: "response"` names the movement's own hit: the window would open at the response it collects | Accepted, as 3.9's table allows `response` in `from`; the lowering meets it |
| F19 | 3.7 movement, l.1717 (`onset`) | The collector's DISTANCE level is fixed when it opens, and `onset` takes a variable | The player: `onset` must be a number; a variable is refused at load, naming the movement |
| F20 | 3.11 `max_visits`, l.1897; D20 rule 12 | What the state row of the visit past `max_visits` is | A visit of no time, `code` -2, then `over`'s `to` and `outcome` |
| F21 | 3.11 exit `if`, l.1906 | Whether a state whose instant exit is taken runs its steps | Yes, those at its entry time, as D20 rule 5 says: they land on the entry frame, before the next state's. The exit's `if` is tested first, so it reads the flags of earlier states, not the state's own steps (D20 rule 10). A step later than the entry time (after a `wait_s`, a `then`, an `at_s` above 0, an `until`, or a stagger) does not land, and a tween that takes time writes nothing (3.11 rule 8). F38 is for the exits that wait |
| F22 | 3.13 the arm, l.2018 | The collector before the movements' `from` | Armed at the trial's first frame (which clears the last trial's result), again at `from`; the DISTANCE origin is the last derived event before the second arm |
| F23 | 3.11 "Outcome", l.1989 (D36) | "a node with `requeue`": version 1 has only `requeue: no_response` | That key is the node's requeue for `requeue_outcomes` too |
| F24 | 3.14 `uniform`, l.2040 | Among which variables `j` ranks | The uniforms the leaf draws (its template reads them), a name's nearest node first |
| F25 | 3.18 visuomotor `--traj` cursor, l.2309 | "Plus 512 and 384" is not exact for the cursor | The program turns the hand about (512, 384) in window px and stores a float; the definition about (0, 0) in double. At the C file's 3 decimals 765 and 726 of 42,958 rows round the other way; `cursor_end_deg` 1 of 160 at 4 decimals |
| F26 | D35 (f) l.822; 3.11 rule 9 l.1964; D20 rule 6 | A cycle whose waiting exit is a region that is already true at its arm (`entry` `now`, `stay_s` 0) moves at one time without end | Decided (experiment_format.md D20): such a region exit, own, shared or an `until`, does not count as one that waits, and a cycle with no other waiting exit is refused at load by name, telling the author to give the region `stay_s` above 0. The rule: each wait is SURE or MAYBE (MAYBE: a `signal_lost`; a region whose `stay_s` rounds to 0 ns; a `stay_s` that is not a literal, unless every leaf knows every value of it at load and each rounds above 0 ns), and an SCC pass refuses every cycle with no SURE wait, by name and reason. `v2_instant_shared.json` gives its until's region `stay_s` 0.05 for that reason. A session field's `stay_s` on such a cycle is refused at load. The player has no trial-start check; its stop is an internal guard sized from the template |
| F27 | 3.15 state rows, l.2079 | An events template's `until` parts have no state name | No state rows for an events template; a state's parts and waits are one visit, one row |
| F28 | 3.15 `code`, l.2089 | The code of an `until`'s exits, which are in no list | Its `on` stays in the state (no row); its timeout has the code after the state's own and shared exits (and the response's) |
| F29 | 3.7 trace, l.1776 | A frame row whose record comes after the next trial reset the graph's rings | The row keeps its values read at `planned_s` (the rings empty at the reset) and waits for its record's `t_s`. The `flags` column's bits: 2, the values were read at `planned_s`; 1, `t_s` is empty (the record did not come within 0.5 s, `PL_OUT_WAIT_NS`, 30 frames at 60 Hz, the trial rows' bound; or it came with no onset; or the session ended first). So 0 to 3. On `--sim` every record comes before the reset (0 of 33,120 rows) |
| F30 | 3.15 signal roles, l.2106 (D40) | The role samples as input rows of `events.csv` | Not written yet (D40: "It can wait"); `session.json` has `signal_roles` |
| F31 | 3.19 item 1 | The samples file's time 0 | The first trial's first frame's onset in both programs (`trial_bimanual`'s mouse setup comes before it) |
| F32 | 3.19 item 3; G18 | The `--sim` adapter | A relative role integrates raw mouse counts at `--sim-gain` units per count; an absolute role takes positions (pen events) times `--sim-gain` (1 by default) |
| F33 | 3.18 visuomotor `move_tier`, l.2306 | Not "Same" with no response | The program writes the result's stamp tier also with no response (trial 2, the early move): 0; `rsp_tier` is empty there |
| F34 | 3.11 rule 10, l.1966; 3.13 `response_ends_trial` | Whether the response exit that `response_ends_trial` adds makes a state "a state with exits"; what a response's deadline does to `on: "response"` exits; what happens when the states reach `end` while the response's window is open | Decided (experiment_format.md D20, "wait like version 1"): (1) the added exit does not make a state one with exits; (2) a press or the deadline takes the `on: "response"` exits, own, shared and the added one, the deadline with outcome `timeout` unless the exit gives one; (3) a trial whose states reach `end` while the window is open (its `from` shown, or shown by a table the trial ran and not removed, and the response not ended) waits for the response's end, then ends; a `from` never shown opens no window. The player's reading where the decision is silent: a window with no deadline that a press does not end is closed by the trial's end. The loader's rules agree: the cycle rule and the F16 search count only the author's exits, and `timeout` was a level wherever a response exit with no outcome can reach `end` |
| F35 | 3.11 rule 9, l.1981; 2.5 `after` | An events template whose `until` times out before the response's `from` is shown | The events end there with outcome `timeout`; `after` follows at once, since the response can no longer end. A response whose `from` has landed, or that a part's table shows (it can land in the frame the events end), is waited for, as 2.5 says: `after` starts at the later of the events' end and the response's end. A part's change is no exit: earlier parts' events and tweens go on, as version 1's `to` runs into `after` |
| F36 | 3.12 steps `set`, `to`, `then`; ysp/timeline.h TRACKS | A property that one state tweens and another sets by a constant | Refused at load, naming the property: a channel is driven by a track or by events, never both; version 1 refuses it within its one table, and across states it stopped the session at the second state's entry. Rule 8's stop keeps the tween's track, so the channel is never free for a set |
| F37 | 2.6 `response_ends_trial`, `duration_s`, `max_responses`; 3.13 | A response that a press does not end, with no deadline and no count, has nothing that ends it | Decided (experiment_format.md 2.6 and 3.13): F37 applies to key responses only, refused at load by name in both versions. A signal-choice response's window with no deadline closes when the trial ends (the states or the events end it), so it cannot hang and is not refused. The good corpus file `v2_requeue_set.json` gives `duration_s` 2 for that reason. A variable `duration_s` with a known value that rounds to 0 ns is refused in its leaf; a session field's 0 is refused by the player before the trial runs, by the template's name, in both versions |
| F38 | 3.11 rule 8, l.1972 | An event of the state's steps due at the exact time of the exit taken | The player's reading: at the exit's time the exit wins. Events strictly before it happened and land in the frame's evaluate (a flag among them holds for the next state at once); events at or after it are removed. A hit enters a state between frames: its steps count from the hit's time and its after_s from the entry frame's onset (item 4, F3), so a step 0.31 s in and an after_s 0.3 can land 2 ms before the exit, and the step stays |
| F39 | 3.11 rule 11; D20 rule 3 | A response that becomes final in a state entered after the response's time (its landing frame's record came after a timed exit or a hit moved the trial on) | A reading, not a decision: the current state's response exit is taken at the later of the response's time and the state's entry, so no state row ends before it starts. The player and the reference model agree on the precise form: "the state's entry" is the entry of the part that runs when the response becomes final: the wait's entry in an `until`, the part's entry after one (rule 9 makes the wait a state of its own for timing). Reason: a step of an earlier part can land between the press and the response becoming final (its landing frame's record comes a frame later); with the visit's entry the row's `end_s` would be before that step's onset, against rule 8, and the part's entry never puts a landed step after the exit (`vm_resp_part_entry`) |
| F40 | D20 rule 2 and the amendment to rule 5; 3.11 rules 2 and 9 | An `after_s` of half a frame or less lands, by the lead rule, on the state's own entry frame, so a cycle of such exits moves without the clock moving | Decided (experiment_format.md D20): a timed exit (`after_s`, an until's `timeout_s`) is never taken on its state's entry frame; it lands on the later of its lead-rule frame and the frame after the entry frame. For an until's timeout the entry frame is the wait's own (rule 9 makes the wait a state). Only instant exits leave a state within its entry frame. The exit keeps its time (`end_s`). The loader needs nothing more: F26 already counts every `after_s` as a wait |
| F41 | D20 rule 2, the F40 note; 3.11 rules 1 and 9 | A timed exit (`after_s`, an until's `timeout_s`) counted from its entry frame's onset can end before its state's entry: a state entered between frames by a timed exit sits on the nearest frame (the lead rule), whose onset can be before the entry, and the onset plus a short duration falls before the entry (the reference model's GAP after-before-entry; seed 315 and 15 others in 27,000 cases) | Decided (experiment_format.md D20, "clamp to entry"): the exit's time is the later of the entry frame's onset plus the duration and the state's entry time (for a timeout, the wait's entry). The landing frame is unchanged. The loader needs nothing. The player: `v2_after_t()` |

## Limits and open items

| Item | Behavior or state |
|---|---|
| A `set` or `to` of `visible` | Does not count as showing the response's `from`, so such a template is refused |
| `"dims": []` with `lo` of length 2 | Reads as no dims given and is accepted |
| `"buttons": {"note": "x"}` | `note` is read as a button key there, not as a note |
| `until` and `response_ends_trial` with states | Kept as written; the lowering splits the steps at `until` and adds the shared exit `{"on": "response", "to": "end"}` (3.11 rule 9, 3.13) |
| Two templates' traces of one name | Compared by rate and items (name, lane, lanes); a top-level trace is one control, so it agrees with itself |
| `display.units` `cm` without the rig's `view`, a `recenter` on an absolute adapter | The player's checks at a start (3.16, D19's note) |
| A message about a lane | Names the role or control without its lane (`'hand' gives 1 lane` for `hand.x`) |
| Lowering and running | The player ([player.md](player.md)) lowers the checked form. Version 2 is lowered and run on `--sim` ([player.md](player.md), "Comparison with the C programs"); its readings are F19 to F33 above |
| A real run with a signal role | Needs the device's adapter in the rig profile's `signals`: raw mice and eye trackers have one; an absolute device's map (a pen) is not built (G18). The player's host supplies `sigrole()` from the profile's `signals`; on `--sim` it checks only the roles a profile has |
| The pack tool's host | The pack tool calls `yexp_load()` and `yexp_canonical()` (pack.md 5.4). It supplies entries, columns, levels and `ytr_rules()`; the rig, the parameter tables and `ytl_check_ops()` are skipped at build |
| The host's run-time checks | The player is the host that calls `ytr_rules()`, a dry `ytr_open()` and `ytl_check_ops()` at the variables' extremes; `tests/player/` runs them against real tables and a real rig profile |
| Other platforms | No measurement on macOS, Windows or emcc. The unit test is not in the emcc CI list because it reads files; the compile check is |
| Format gaps | G14 to G17 are closed; G18 to G20 are open |

## Decisions

The loader's choices, and the options that a measurement reversed. A row
marked "Not measured" is a choice made from the format and the headers.

### Decisions: format version 1 and the loader

| Option | Measured | Decision |
|---|---|---|
| Errors: first only, or many | Not measured | Many. The first pass (JSON shape, keys, types, names, the steps of a template) collects all it finds, element by element; a second pass (references, scopes, lookups, the host) runs only when the first found none, so one mistake does not report twice, and it collects too. A fixed report of 32 diagnostics; the counts go on past it |
| Where the defaults live | Not measured | One table in the header, `yexp_row`, one row per key and section, with the default as JSON text. The header reads no other header at load (D2). `yexp_defaults()` gives it to a designer |
| Which keys the loader knows | Not measured | The table's. A key that no row of the section has is refused. A stimulus key against a header's table goes through `param()`: the loader's table lists names and defaults only, so a designer with no gfx.h still gets the whole check of the file |
| D2's open point: two texts of one double | Not measured | One ID. A real goes through its double (`yjs_double()`, then `yjs_new_double()`), so `0.1` and `0.1000000000000000055` are one value, as the player reads them. An integer within int64 stays exact (a seed, a code). A number that `yjs_double()` cannot read (more than 19 significant digits, or out of range) is refused at load, naming the key, because its double is not defined |
| One value, one form, one ID | Not measured | A number whose exact decimal value is an integer in int64 range is that integer, whatever its spelling. Other reals go through the double. A real whose double is whole (above 2^53) is that integer too, because the canonical bytes hold it so. `"on": "s"` and `"on": ["s"]` write as `"on": "s"`; a choice of only a key writes as the bare string |
| Negative values | Not measured | Refused for every duration key and trigger code, literal or through a known `vars` value, except `minimum_valid_rt_s`: ysp/response.h takes a negative value as valid (docs/response.md) |
| A variable's type | Not measured | Checked where it is known: a literal or `choice` in `vars`, a session field, a jitter, a built-in, a rule variable, and a table column through `column()`. A table holds a boolean as an integer column of 0 and 1 only; a string column in an `if` is refused. An integer session field is accepted in `if` and `unless` (node and step): the player checks at session start that its value is 0 or 1. A rule variable's values are text; numeric text reads as a number |
| `vars` that name each other | Not measured | A real cycle search over the chain; a chain that ends is valid up to 64 |
| A stagger on one stimulus | Not measured | Valid, and left out of the canonical bytes, because it has no effect there |
| Rules text | Not measured | One statement per array element (D5): a line break inside an element is refused, or `["a", "b"]` and `["a\nb"]` would be two spellings with two IDs |
| One cause, one error | Not measured | An element that fails the first pass keeps its name, so a reference to it is not reported as dangling. A set refused whole makes its names unknown, and they are not reported either |
| Duplicate names in a list | Not measured | Linear (a stamp per name, or a sort), so a valid definition at the stated limits stays inside the work budget. A leaf costs what its own template names |
| A response's `from` | Not measured | Must be shown by a step in `events`. The response is armed at the first frame and timed from that onset, so a stimulus shown only in `after` is refused as well |
| What a step can set | Not measured | Float channels only: gfx's float fields and rdk's three update floats. `layer`, integers, `density`, `lead` and `db` are read once |
| A key at its default in the canonical bytes | Not measured | Left out, including a set that becomes empty (`display: {}`) and `record` when it equals its computed default. The form is the same whether the key is written or left out, so the round trip holds and a written default gets the same checks as a left-out one |
| `note` in a named set | Not measured | A string-valued `note` in `stimuli`, `trials`, `methods`, `devices`, `vars`, `columns`, `data` and `session.fields` is the set's note, as D1 says for any object. A member called `note` whose value is not a string is an ordinary member, so `"stimuli": {"note": {"kind": "shape"}}` is valid. In a lookup's `map`, `note` is an ordinary level key |
| Roles: `required` by default | Not measured | `true`. Refuse a session with a required role unbound rather than run without its data. devices_spec 11.1 has one role of each spelling |
| `name` on a node | Not measured | Required. A node's path names it in data and seeds (D8) |
| `session.fields` without `participant` | Not measured | Refused, because a leaf's rules take the participant from it (2.4) |
| A container's `rules`, `tracks`, `interleave`, `track_rate`, `requeue` | Not measured | Refused: only a leaf opens a `ytr_trials` (2.4), and a container's rows run in table order |
| `$contrast_shown` with two stimuli with `{"michelson": ...}` shown in one trial | Not measured | Refused: the variable has one value |
| A variable's `phase` | Not measured | Session fields at session start; a container's table columns at a child node's start; a leaf's columns, `vars`, jitters and built-ins at trial start; `response`, `rt_s`, `responded`, `correct` and `outcome` in `after`; `estimate` only in `columns` (2.3: after the update, which is after `after`) |
| Step `set` and `to` | Not measured | Numeric properties only: a timeline channel carries a float; a resource, a layout key or an enum is fixed at load |
| `$response` in `response.trigger.code` | Not measured | Known there, in a lookup: a response rule's code is per choice (G8). A bare `$response` is refused: it is text, and a code is a number |
| A leaf with `tracks` on a template with no `response` or no `key_answer` | Not measured | Refused: a method hears only through a response and needs its correctness |
| A template's `outcome` | Not measured | `"correct"`, an integer or a boolean, directly or through a variable or lookup (`""` is the written default with no response). Text and a non-integer number are refused: `ytr_update()` takes an integer |
| `$rt_s` in a number or duration key | Not measured | Refused where a trial with no press reads it: it has no value on a timeout. Valid where only a press reaches it: `outcome`, `method_value`, the steps of `{"if": "$responded"}` or `{"if": "$correct"}`, and a lookup's entry that only a press selects (`"true"` of `$responded` or `$correct`, `"correct"` or `"wrong"` of `$outcome`, a key of `$response`). Valid when the response has no deadline (`duration_s` 0). Valid in `columns`, where the cell is empty |
| The empty string as a level | Not measured | A lookup by `$response` needs a `""` key when the response can time out, and a lookup by `$outcome` a `"timeout"` key. A lookup by `$method` needs a `""` key on a leaf with both `tracks` and a table. Where only a press reaches the lookup (the places in the row above) `$response` has no `""` level, `$outcome` no `"timeout"` and `$responded` no `"false"`; where only a track trial reaches it (`method_value`, an entry of `$method` for a method's name) `$method` has no `""` level. A response's `trigger` code needs none: it is sent only for a press. The player evaluates a lookup's selected entry only, so an entry that cannot be selected never runs |
| The levels of `$outcome` | Not measured | `"correct"` and `"wrong"` with a `key_answer`, `"responded"` without one (the player's value: a press is neither correct nor wrong), and `"timeout"` when the response can time out. The loader asks for no key that a template cannot reach: no `"correct"` and `"wrong"` without a `key_answer` |
| A lookup by `$response` with no `choices` | Not measured | Refused: any key can be pressed, so the map cannot name them |
| `$level` on a leaf with both `tracks` and a table | Not measured | Refused in a number key: empty on a condition trial. Valid where only a track trial reaches it: `method_value`, and an entry of a lookup by `$method` for a method's name, also through `vars` |
| A template's step table sized for the longest list | Linux desktop, gcc 12.2 ([Arena use](#arena-use)): about 41 KB a template (1024 templates: 42 MB); sized from the template's own steps, about 530 bytes (1024 templates in a 22,620-byte file: 587,854 bytes) | Reversed: each template's table is sized from its own steps ([Arena use](#arena-use)) |
| A response whose `minimum_valid_rt_s` is at or past its `duration_s`, accepted | Linux desktop, 2026-11-12: both players loaded such a file, and a silent participant ran to the session's budget in version 1 and version 2, since the collector refused the window and kept the one it had (the reference model's probe10: `duration_s` 0.003, `minimum_valid_rt_s` 0.063). Of 2,530 definitions, the rule refuses none that loaded before it | Reversed: refused at load, by name (experiment_format.md 2.6; [Definitions a new refusal affects](#definitions-each-refusal-affects)) |
| A cycle of states with no wait (F26) found by a three-level walk | Linux desktop, 2026-11-12: the walk missed a cycle when two cycles needed different variables, and a `stay_s` from a lookup (each case is a refusal file in the tests). Of 1,108 definitions, the SCC pass refuses 37 that the walk loaded, all test cases written to be refused | Reversed: SURE and MAYBE waits with an SCC pass ([F26](#readings-of-part-3), [Definitions a new refusal affects](#definitions-each-refusal-affects)) |
| A walk2d's `step` against half the box's diagonal by squares | Computed in IEEE double (any machine): the squares underflowed for a box of 1e-200 (every step refused) and overflowed for one of 1e200 (every step accepted) | Reversed: `2 step < hypot(dx, dy)`, as ysp/trials.h |
| Large version 2 charts: quadratic work in the closure, the shared exits and `requeue_outcomes` | Linux desktop (i5-14500, gcc 12.2 `-O2`, best of 5; [Large charts](#large-charts)): 4,096 `requeue_outcomes` against 4,000 exits 2,031.2 ms quadratic, 146.5 ms linear | Reversed: linear; see the row "Linear work on large charts" and [Large charts](#large-charts) |

### Decisions: format version 2

| Option | Measured | Decision |
|---|---|---|
| One table or two | Not measured | Two arrays that share their large blocks through macros: `yexp_defaults(1)` returns exactly version 1's rows, so a version 1 file keeps its meaning; version 2's array is version 1's with part 3's changes and the new sections. The loader picks the array by the file's `version` |
| A version 1 file's bytes and ID | Linux desktop: every version 1 file's ID, golden dump and pack the same under the loader that reads version 2 ([Version 1 identity](#version-1-identity)) | Unchanged: it loads with the version 1 table and writes `"version": 1`. 3.2's migrated bytes come from `yexp_migrated()`, so the stored ID (D12) stays the version 1 bytes' and the migrated one is new |
| Where names resolve | Not measured | In the first pass: a template's names (states, flags, controls) are collected before its keys are read, so a key can name what comes later in the file. A name resolves to what it is (`yexp_ref`); each key then says what it takes (3.9's table), and the message says both |
| A top-level control's names | Not measured | Only what every template has: signal roles, stimuli, other top-level controls (finding F1). Resolved once, not per template |
| What a template's graph holds | Not measured | Its controls and the top-level controls it names, directly or through another control (`uses_top`). The second pass checks a top-level control's variables in the leaves of those templates only, as only they build its nodes (3.6) |
| `until` | Not measured | Kept as a step (`YEXP_UNTIL`); the lowering splits the steps (3.11 rule 9). The loader checks where it may go and that its control has hits |
| A cycle of the chart | Not measured | Depth first over the edges that do not wait (finding F5), linear in states and exits; 4096 chained states load in the work budget |
| The value forms | Not measured | Read where 3.10 and 3.15 allow them, with their names resolved once the template's controls exist. A lookup's entry and a choice's value take none: one form per place, as the lowering builds one node per distinct form |
| Variables of version 2 | Not measured | A walk is its five variables `NAME_x` to `NAME_deg`, not `NAME`; a uniform of n 1 is a number, of n above 1 an array, read only by a moving target's `phases` of the same n. Their levels are not known at load, so a lookup by one is not checked |
| Flags | Not measured | Booleans that resolve in a state's steps, an exit's `if` and a column (finding F14) |
| A rule of a literal, through a variable | Not measured | The same rule: a key above 0 (`radius`, `onset`, `speed_below`, `lag_s`, `speed_lag_s`, a signal_lost's `after_s`, `until`'s `timeout_s`, an exit's `after_s`) refuses a variable that can hold 0; a point (`about`, `center`, `origin`, `recenter`'s `to`) takes a variable that holds `[x, y]` (F8's length too); an outcome takes a variable that holds text, an integer or a boolean (F6) |
| Linear work on large charts | Not measured | A template's top-level closure walks only what it names, a list kept as names resolve; its cycle walk only its own controls; state membership in shared exits is marked once; `requeue_outcomes` meets a sorted set of the exits' outcomes; a state listed twice in one `in` is refused. Each counts in the work limit |
| The `outcome` default with states | Not measured | `1` when the template has no `key_answer` (3.11), from the template's second `outcome` row; `"correct"` with one; written at its default it is left out |
| A written `[]` for `events` or `after` beside `states` | Not measured | The default, as D2 has it, so not "with events" |
| A `recenter` in `after`: accepted, run, or refused | The player gives it no effect and no message. No file of the repository has one | Refused, by name, as an `until` there (format 3.12). Reason: `after` follows the response, so a recenter first in the next trial does the same, and `states` can recenter at any time |
| The sigrole bit | Not measured | Set only when the file has signal roles, so the reports of version 1 files and of hosts without `sigrole()` do not change |

### Decisions: portability

| Option | Measured | Decision |
|---|---|---|
| `isfinite()` for the test of a uniform's width | CI's MinGW-w64 build of the player, 2026-11-16: MinGW-w64's `isfinite()` macro has a branch for a float argument, and on a double that branch converts it to float; `-Wfloat-conversion` reports it and the build failed | `yexp__finite()`: the same test with two comparisons |

## Measurements

### Arena use

The Linux desktop, gcc 12.2, 2026-11-11, the smallest fixed arena that
loads each file, no host, with the first loader that read version 2. The
loaders after it add the walk's `hypot()` test, the F26 SCC pass, the
F37 refusals and the response-window check, and were not measured again.
A definition is read once per session: a load is not on the frame path,
and no timing claim is made for it.

| File | Source bytes | Arena bytes |
|---|---|---|
| RDK worked example (format version 1) | 1,089 | 90,400 |
| Stroop (format version 1) | 2,739 | 116,336 |
| Visuomotor worked example (format version 2) | 4,005 | 137,920 |
| Bimanual worked example (format version 2) | 5,670 | 174,832 |

That is about 60 KB of work space and about 21 bytes per byte of source.
The loader that read version 1 only (2026-11-09) used 88,762 and 115,906
bytes for the two version 1 files; the context of the loader that reads
version 2 (2026-11-11) holds the version 2 table's defaults and the
template's names, about 1.6 KB more. On 2026-11-09 a template cost about
530 bytes: 1024 templates in a 22,620-byte file took 587,854 bytes. With
a step table sized for the longest list a template cost about 41 KB
(1024 templates: 42 MB). Another job used the machine during that run.
`report.arena_need` is the size of the request that failed, not the total
a load needs.

### Large charts

The Linux desktop (i5-14500), gcc 12.2 `-O2`, 2026-11-11, one fixed
512 MiB arena, no host, best of 5 loads. "Quadratic" is the loader whose
closure, shared-exit membership and `requeue_outcomes` check were
quadratic; "Linear" is the current loader.

| File | Quadratic | Linear |
|---|---|---|
| 1,024 chained top-level controls, 16 templates naming the last (49 KB) | refused for the work limit, 58.4 ms | loads, 5.6 ms |
| 4,096 states, 256 shared exits each listing one state 4,096 times (8.5 MB) | loads, 1,146.8 ms | refused (a state twice in one `in`), 147.9 ms |
| The same, each `in` listing s0000 to s2047 once (4.8 MB) | 320.2 ms | 65.9 ms |
| 4,096 `requeue_outcomes` against 4,000 exits with outcomes (2.4 MB) | 2,031.2 ms | 146.5 ms |

### Version 1 identity

The Linux desktop, gcc 12.2, 2026-11-11: the loader that reads version 2
against the loader that read version 1 only, on the corpus in
`tests/experiment/`.

- Every version 1 file's ID is the same. The 13 version 1 golden dumps
  and 208 of the 209 refusal messages are the same; the one that changed
  is `version_newer`, which names version 3.
- 14 version 1 files give migrated bytes (3.2) equal to their bytes with
  `"version": 2` and no `visible`; those load as version 2 and give
  themselves back.
- 110 version 1 packs: every entry but the manifest is byte-identical
  (223 entries). Each manifest, with the pack tool's and the header's
  version strings put back, is byte-identical, so its SHA-256, the pack
  ID, is too.
- The player's data (`player_test.py` and `compare.py`): 439 CSV files
  and 717 files in all identical. 94 `session.json` files differ in
  `headers.experiment` and `pack_id` only, 4 of them also in
  `rig_profile_sha256` (the test writes its rig profile again, with its
  date); every `experiment_id` is the same.
- 484 keys of `yexp_defaults(2)` written at their default give the ID of
  the key left out (version 1: 462).

### Definitions each refusal affects

The Linux desktop, gcc 12.2. Each refusal was run over every definition
at hand (the repository's, the fuzz seeds, every `player_test.py`
definition) with a loader without it and a loader with it.

| Refusal | Date | Definitions | Newly refused |
|---|---|---|---|
| A response window with no time (`minimum_valid_rt_s` at or past `duration_s`) | 2026-11-12 | 2,530 | none; no version 1 file in the repository |
| F26 by SURE and MAYBE waits, and F37's variable `duration_s` | 2026-11-12 | 1,108 (the repository's 35, the fuzz seeds, the old and the new `player_test.py` suites) | 37, all test cases written to be refused (`rv4_7_session0`, `rv5_sess_maybe`, `rv5_n1_far2`, `rv5_n8_lookup`, `rv5_f37_var_v1`, `rv5_f37_var_v2`); no example, corpus file or fuzz seed |
| Cm as a place in px or deg, and the reverse (D43) | 2027-01-02 | 5,462 files: the repository's, 7 in the docs, 1,017 fuzz seeds, those a `player_test.py` run leaves, 3,000 generated by `tests/model/gen.py`. 4,571 load | none; each ID and checked form, and each other refusal's message, is the same. One definition that `test_player_check` makes (the visuomotor example with its hand in cm): its `dot` is at `hand.x` |
| A place or a length from a role in other units than the display's, and a region in two of px, deg and cm (D43) | 2027-01-02 | 5,492 different files: the repository's, 7 in the docs, 1,017 fuzz seeds, those two `player_test.py` runs leave (60 and 500 Hz), 3,000 generated by `tests/model/gen.py`. 4,591 load with the loader without it | 9, all written to be refused (`tests/experiment/bad/v2_size_*`, `v2_place_deg_on_px`, `v2_place_px_on_deg`, `v2_stroke_cm_on_deg`, `v2_vertex_deg_on_px`, `v2_annulus_px_on_deg`, `v2_center_px_deg`, `v2_center_cm_deg_on_px`). Each other ID, and each other refusal's message, is the same |
| A length in px from a role in other units than `display_px` (D43) | 2027-01-02 | 5,612 different files: the repository's, 7 in the docs, 1,017 fuzz seeds, those two `player_test.py` runs leave (60 and 500 Hz), 3,000 generated by `tests/model/gen.py`. 4,694 load with the loader without it | 1: `tests/experiment/good/v2_units_size.json`, with `offset` from a gaze in `display_deg` (a cursor in the file as it is). Each other ID and checked form, and each other refusal's message, is the same |
| F37, a key response that nothing ends | 2026-11-12 | the repository's | the good corpus file `v2_requeue_set.json` only; no version 1 file, example or player pack |
