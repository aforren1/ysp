# ysp/trials.h design notes

This note explains why `ysp/trials.h` has its current form and records
what was measured. The manual in the header tells you how to use it.
How-to guides and the data file reference come first, then the design by
topic, the Decisions table and the Measurements.

The numbers come from these machines:

- **The laptop**: an Intel i7-1360P with Iris Xe graphics, Windows 11, on
  AC power. The compilers are MinGW-w64 gcc 16.1, MSVC 19.44, and gcc 11.4
  under WSL2. "The lock" is the measurement lock that keeps timing runs on
  the laptop one at a time.
- **The Mac mini**: Apple M2, macOS 27.0.1, Apple clang 21, an APFS
  volume.
- **The Linux desktop**: an Intel i5-14500 with Debian 12 and gcc 12.2.

The prototype numbers of "Units, not a repair rule" and "Balance by Euler
circuit" come from a Python prototype and do not depend on the machine.

## Save one row per trial

This procedure writes a CSV data file with one row per trial: the trial
handler's columns, then your own. `examples/trials/save_rows.c` is a
complete program that does it.

1. Put the values that you record per trial in a struct. Keep times as
   `int64_t` nanoseconds. Use `YTR_MISSING_NS` for a time that does not
   exist, for example the RT of a missed response:

   ```c
   typedef struct row {
       const char* response;   /* NULL: no response */
       bool        correct;
       int64_t     rt_ns;      /* YTR_MISSING_NS: no response */
   } row;
   ```

2. Declare the columns. `YTR_COL` reads a field of the struct, and the
   column gets the field's name. The file holds seconds, so a time
   field's `_ns` becomes `_s` in the file: field `rt_ns` is column
   `rt_s`. Each column of seconds ends in `_s`: the open refuses a
   `YTR_COL_TIME_NS` column named `rt`, and a session jitter named
   `iti` (name it `iti_s`). Give a `YTR_COL_DOUBLE` column of seconds
   the same suffix; the writer cannot see its unit. `YTR_COL_TEXT` writes the same text in
   each row. `YTR_COL_SET` is a column that you set by index for some rows
   only:

   ```c
   const ytr_col cols[] = {
       YTR_COL(row, response, YTR_COL_STRING),
       YTR_COL(row, correct, YTR_COL_BOOL),
       YTR_COL_D(row, rt_ns, YTR_COL_TIME_NS, 6),   /* column rt_s, 6 decimals */
       YTR_COL_TEXT("participant", participant),
       YTR_COL_SET("note", YTR_COL_STRING),
   };
   ```

3. Open the writer after `ytr_open()` and before the first trial. Give the
   session, the columns and a path. A sidecar file (`meta_path`) is
   optional; it records the settings that are the same for the whole
   session, for example the seed and the rig:

   ```c
   static ytr_data w;
   ytr_data_desc dd = { 0 };
   dd.path = "P07.csv";
   dd.trials = &t;
   dd.cols = cols;
   dd.n_cols = 5;
   dd.meta_path = "P07.csv.meta";
   dd.meta = "participant=P07\nseed=20261010\n";
   if (!ytr_data_open(&w, &dd)) { fprintf(stderr, "%s\n", ytr_data_error(&w)); return 1; }
   ```

   If the open fails, the message names the column or the file.

4. In the trial loop, call `ytr_data_write()` after `ytr_update()` and
   before the next `ytr_next()`. Do not call it during the frame loop of a
   trial:

   ```c
   while (ytr_next(&t, &ti) >= 0) {
       row r = run_trial(&ti);
       if (!r.response) ytr_data_set_string(&w, note_col, "no response");
       ytr_update(&t, r.response ? r.correct : YTR_INVALID, NULL);
       if (ytr_data_write(&w, &r) != 0) { fprintf(stderr, "%s\n", ytr_data_error(&w)); break; }
   }
   ```

5. Finish the writer, then close it. Finish returns `YTR_ERR_IO` if a
   write failed at any time. Close finishes a writer that is still open,
   so a cleanup path that only closes still ends the file:

   ```c
   if (ytr_data_finish(&w) < 0) fprintf(stderr, "%s\n", ytr_data_error(&w));
   ytr_data_close(&w);
   ```

6. Read the file back to check it. ysp/table.h reads it as written. Set
   `allow_empty`, because a missing value is an empty field:

   ```c
   cd.allow_empty = true;
   ytb_open_csv_file(&back, "P07.csv", &cd);   /* needs YTB_STDIO */
   ```

   pandas (`pd.read_csv`) and R (`read.csv`) read the file with their
   defaults.

For an experiment without `ytr_trials` (a staircase alone, for example),
set `dd.trials` to NULL. The file then has your columns only.

## Draw a side per trial

This procedure draws a categorical value per trial (the side of a 2AFC
target) that the data file logs and a resume gives back.
`examples/response/trial_2afc_adaptive.c` does it.

1. Give the session a variable and a seed. Set the seed before the
   generator moves it:

   ```c
   static const char* const sides[] = { "left", "right" };
   d.vars[0] = ytr_var_choice("side", sides, 2);
   d.n_vars = 1;
   d.seed = seed;
   d.rng = ytr_splitmix;
   d.rng_ctx = &seed;
   ```

   The rules text gives the same with `var side choice left right`.

2. Read the value for each trial after `ytr_next()`:

   ```c
   int side = ytr_var(&t, ti.index, 0);   /* 0 left, 1 right */
   ```

3. Log `d.seed` with the session (the sidecar's `meta`). The data line
   has a `side` column and a `trial_seed` column, and `ytr_restore()` or `ytr_open_saved()` gives
   every value again.

## Draw a target a step from the last one

This procedure gives each trial a point at a fixed distance from the last
trial's point, inside a box (the reach targets of `trial_bimanual`).

1. Give the session a walk and a seed:

   ```c
   d.vars[0] = ytr_var_walk2d("aim", 12, -10, 10, -10, 10, 0, 0);
   d.n_vars = 1;
   d.seed = seed;
   ```

   The rules text gives the same with `var aim walk2d 12 -10 10 -10 10 0 0`:
   the step, the box's low x, high x, low y, high y, and the start.

2. Read the point after `ytr_next()`:

   ```c
   double w[5];   /* x, y, from_x, from_y, deg */
   ytr_var_walk(&t, ti.index, 0, w);
   ```

3. The data line has `aim_x`, `aim_y`, `aim_from_x`, `aim_from_y` and
   `aim_deg`. `ytr_restore()` and `ytr_open_saved()` continue the walk.

Y is down, so `deg` turns counterclockwise on the screen.

To snap a jitter to the display's frames, write `rate=display` in the
rules text and set `d.display_rate_num` and `d.display_rate_den` from the
screen's refresh after `ytr_rules()` and before `ytr_open()`.

## Data file reference

The header's DATA FILE section is the full reference. A summary:

| Item | Rule |
|---|---|
| Columns | The session's (`ytr_format_header()`'s names), then `desc.cols` in order. At most 256 in all (`YTR_DATA_MAX_COLS`, ysp/table.h's bound). A name is `[A-Za-z_][A-Za-z0-9_]*`, at most 63 bytes, unique. |
| Columns of seconds | The name ends in `_s`. The open refuses, by name, a `YTR_COL_TIME_NS` column without `_s` or `_ns` and a session whose jitter's name does not end in `_s`. A `YTR_COL_DOUBLE` or text column of seconds is the caller's to name. |
| `YTR_COL_INT`, `YTR_COL_INT64` | Decimal. `YTR_MISSING_INT` (`INT_MIN`) or `YTR_MISSING_I64` (`INT64_MIN`) gives an empty field. |
| `YTR_COL_DOUBLE` | `decimals` 0: the fewest of 15 to 17 significant digits that read back as the same double. 1 to 17: that many fixed decimals. NaN and the infinities give an empty field. |
| `YTR_COL_BOOL` | `1` or `0`. |
| `YTR_COL_STRING`, `YTR_COL_CHARS` | UTF-8 text, quoted when it holds a comma, a quote, a CR or an LF. A byte that is not valid UTF-8 becomes U+FFFD. NULL gives an empty field. |
| `YTR_COL_TIME_NS` | `int64_t` nanoseconds written as seconds with 1 to 9 decimals (0 means 9, the exact value). Rounded half away from zero. `YTR_MISSING_NS` gives an empty field. A name that ends in `_ns` is written with `_s`. A name that ends in neither `_s` nor `_ns` is refused at open. |
| `YTR_COL_CONST` | The same text in each row. |
| Line endings, encoding | LF; UTF-8 without a BOM; no comment lines. The decimal point is `.` in every locale. |
| When a row is on disk | `YTR_FLUSH_ROW` (default): in the OS when `ytr_data_write()` returns, so a crash of the program keeps it. `YTR_FLUSH_SYNC`: on the disk, so a power cut keeps it. |
| When to write | After `ytr_update()` or `ytr_requeue()` and before the next `ytr_next()`. Else `YTR_ERR_ORDER`. |
| Sidecar | `meta_path`: `ysp_trials=<version> data=<path>`, the caller's `meta` lines, `ytr_format_meta()`'s line, the lines `ytr_data_meta()` and `ytr_data_meta_kv()` append while the writer is open (`screen_end=` at the end), and at finish `rows=N closed=1`. |

## Goals

- The layer above the adaptive methods: which trial next, and what
  happened. The method headers refuse to own the trial loop (that is a
  stated non-goal in [adapt.md](adapt.md)), so every experiment
  writes the same shuffle, interleave and bookkeeping by hand. This header
  is that code, once.
- The method of constant stimuli as the base case, not a feature:
  conditions times repetitions in some order, with tallies per condition.
- Constrained random orders, stated as rules ("no more than three of the
  same orientation in a row", "a catch trial at most once in six"), checked
  at open so an impossible design fails before the session starts.
- Interleaved adaptive tracks with no dependency on the method headers: a
  track is an opaque pointer and an is-done callback.
- The same shape as the rest of the collection: one file, no heap, a
  caller-owned handle, a zeroed desc, `open` with the one message buffer,
  `next` / `update` / `done`, deterministic from the caller's generator, a
  history that replays.
- Counterbalancing across participants and transition balance within a
  session: Latin and Williams squares by participant number, and exact
  first-order transition balance by an Euler circuit, not a scored repair
  ("Balance by Euler circuit").
- What the rig plan asks of a trial list ([rig_spec.md](rig_spec.md)
  14.1 and 14.5): conditions files and fixed trial lists from CSV, as
  tables of ysp/table.h ([table.md](table.md)), which the pack stores as
  the same block; jsPsych's sample types (with replacement, a subset
  without replacement, fixed repetitions, alternating groups, an explicit
  order list); groups of trials in an outer order; "b always follows a"
  and its variants, as units; a rules text with one statement per C call
  or desc field; and Python and MEX bindings.

## Non-goals

- Timing, stimuli, I/O. The header never touches a clock or a device.
  `ytr_format_row` formats a line the caller writes. The data writer
  opens, writes and closes one file (or hands its bytes to a function of
  the caller's); nothing else in the header touches a file.
- Fitting. Per-condition proportions are the estimate; the fit is offline.
- Multi-session experiment structure (PsychoPy's ExperimentHandler). One
  handle is one session; the caller strings sessions together.

## Prior art

| Feature | PsychoPy | Here |
|---|---|---|
| Conditions x reps, sequential / random / fullRandom | `TrialHandler(trialList, nReps, method)` | `ytr_desc` with the same three orders, the same block semantics (random shuffles within each repetition) |
| Weighted conditions | `TrialHandlerExt` weights | `cond_reps[]` |
| Interleaved adaptive procedures | `MultiStairHandler(method='random'/'sequential')` | tracks with random-by-weight or round-robin interleave, plus `track_rate` to mix them with scheduled trials |
| Constraints on the order | none; users post-process `sequence` or roll their own | five rules, repaired at open, unsatisfiable sets fail at open |
| Catch trials | a condition with its own weight; spacing by hand | a condition placed by `ytr_min_gap` or `ytr_max_in_window` |
| Re-running missed trials | none built in (users append to `trialList`) | `ytr_requeue` with an optional gap |
| Practice | a separate handler | `n_practice`, flagged, untallied |
| Data | `addData`, `nextEntry`, `saveAsWideText` | a fixed-size caller record per trial, `ytr_format_row`, the history array; `ytr_data_set_*` and `ytr_data_write` (columns declared at open, a row written per trial) |
| Resume | `saveAsPickle` | `ytr_save` / `ytr_open_saved` byte snapshot, or `ytr_restore` from the outcomes plus the seed (a re-queue is its own outcome value so replay can tell it from an invalid response) |

Psychtoolbox has no equivalent; labs write their own. Palamedes has none.

## Tracks are opaque

The header could have included the three method headers and offered
`ytr_add_stair(&s)`. It does not, for the convention's sake (a header
includes nothing but ysp/rt.h, and this one includes nothing) and because
the caller has to call the track's own `next` and `update` anyway: the
sequencer cannot know the level's type. A track is `{ctx, is_done, weight}`
and the adapter is three lines. The cost is that the history records which
track a trial came from but not its level; that is what the caller record
is for, and the second USAGE example puts the level there.

## Constraints are repaired, not sampled, and then held at run time

Rejection sampling of whole orders fails silently on tight constraints and
gives no diagnosis. The repair is deterministic from the seed, terminates,
and when it fails it names the first constraint still violated, so a
contradictory design is reported at open. It is not uniform over
satisfying orders; no practical method is, and the manual says so. The
five rules cover the constraints seen in practice: run length, density in
a window, minimum spacing, forbidden transitions, and the first trial.

The repair draws a random start and tries up to 64 slots, wrapping,
taking the first swap that leaves both positions legal. The simpler
repair, "swap the offending trial with a random later one", traps itself
at the end of the schedule and failed about 15 percent of easy designs
(three rows, ten repetitions, no immediate repeat); the repair with a
random start passes every property check in a fraction of the time.

Interleaved track trials and re-queues do not only widen a gap or break a
run: a re-queued trial is a trial the observer sees, and a schedule made
of identical catch trials (the second USAGE example) cannot be ordered to
satisfy any spacing rule at all. So constraints are also enforced while
the session runs: before handing out a scheduled trial, `next` checks it
against the trials already run; if it would break a rule, a track trial
runs instead while any track is live, else the first later slot that fits
is pulled forward, and if nothing fits the trial runs and its history
entry carries a violation flag. With tracks, a failed open-time repair is
therefore not an error; without tracks it still is.

## `track_rate`, not a merged schedule

Tracks end when their own stop rule fires, which the sequencer cannot
predict, so a merged schedule with fixed positions for track trials would
run out of track before or after the conditions. A rate keeps the mix
right on average and degrades gracefully: when the tracks finish, the
schedule runs alone; when the schedule finishes, the tracks run alone.
The default is 1 with no conditions and 0 with no tracks, and required
otherwise, so a mixed design states its intention.

## One generator, consumed in a fixed order

Every random choice (the shuffle, the repair, practice draws, track picks,
re-queue positions) draws from the caller's generator in a fixed order.
That is what makes `ytr_restore` work: a fresh open with the same seed
rebuilds the same schedule, and replaying the outcomes makes the same
run-time draws in the same order. The header owns no generator, as the
rest of the collection does not; `ytr_splitmix` is a step function on
state the caller owns.

## Breaks are the caller's, their trace is the header's

The header has no clock, so a break by elapsed time is the caller's check
between trials. What the header owns is the trace: `block_size` gives
scheduled boundaries and `ytr_mark_break` records an unscheduled one,
both flagged in the history, and both end a run for the constraints,
because a run of three orientations before a rest and three after is not
a run anyone perceives. `constraints_span_blocks` turns that off for a
design that wants the stricter reading.

## Warmup is a condition trial, never a track trial

`n_warmup` trials at the start of every later block, drawn from a
caller-named list of easy conditions, flagged and excluded from tallies
and constraints, are a reintroduction after a rest. They are never drawn
from a track: the header does not know what an easy level is. A caller
who wants a staircase warmed up sees the flag on a condition trial, shows
what it likes, and chooses whether the track hears about it.

## The header saves its state, not the experiment's data

The sequencer's state is small and scalar, so it saves three ways: CSV
rows for analysis, a key=value metadata line to head a data file, and a
versioned byte snapshot (`ytr_save`, `ytr_open_saved`) that resumes a
crashed session without replaying the seed. No JSON parser: a header that
parses text is the wrong header. The caller's per-trial data is
deliberately bounded to `record_size` bytes. Anything large or variable
(an eye trace, an EEG epoch, audio) belongs in its own container keyed by
the trial index, with a reference in the fixed record if one is needed.
The sequencer's table stays narrow and joins on trial index, which is
how every analysis pipeline already works.

## Fixed capacity, inline

`YTR_MAX_TRIALS` (4096) and `YTR_MAX_CONDITIONS` (1024) size the
handle at compile time. The handle is 253,992 bytes at the defaults on
x86-64 ([Memory](#memory)): 19 bytes per trial for the schedule and
history, 8 bytes per trial per jitter slot (`YTR_MAX_JITTERS`, 4), the
variables (8 KB) and the table's level pointers (2 KB). A session of
more than 4096 trials is two handles.
The caller's per-trial record is the one variable-size
thing and lives in a buffer the caller provides, sized by
`record_size x YTR_MAX_TRIALS`, so nothing allocates.

## What PsychoPy replay can and cannot check

PsychoPy shuffles with NumPy's generator. The orders cannot match trial
for trial unless this header reproduces NumPy's Mersenne Twister and its
shuffle, which it will not. The comparison therefore checks properties
against PsychoPy: under `random`, every condition once per repetition
block and the blocks in order; under `fullRandom`, every condition exactly
`nReps` times; under `sequential`, the identical order. The constraint
rules are checked directly on generated orders, and the failure path is
checked with a design known to be impossible.

## Tables are a separate header

The conditions file, the trial list in a pack and the table a script
makes are one thing, so they have one form: the PSTB block of
ysp/table.h. It is position independent, so a pack can map it and a CSV
parse can build it in an arena; both give the same bytes and the same
hash. ysp/trials.h requires ysp/table.h, as ysp/gfx.h requires
ysp/color.h, and compiles its implementation with its own. The split
keeps a CSV parser out of the trial sequencer for a caller who only views
packed tables, and gives the parser its own test, fuzz target and
mutation list. table.md has the parser's decisions: the RFC 4180
dialect, the bounds (32767 rows, 256 columns, 4096 bytes per field), the
correctly rounded number syntax with no locale, int32 integer columns,
and errors that name the line, the row and the column.

A table's rows are the conditions and its columns the factors, a factor's
levels the column's distinct values in order of first appearance. A rule
names a level by number in C and by its text in the rules text; a numeric
column compares by value, so `0.50` finds `0.5`. A fixed trial list
played in file order is a table with SEQUENTIAL order and 1 repetition;
nothing more is needed.

## Sampling: jsPsych's types, mapped

| jsPsych `sample.type` | Here |
|---|---|
| `fixed-repetitions` | `reps` (or `cond_reps`) with FULL_RANDOM |
| `with-replacement` (size, weights) | `YTR_ORDER_WITH_REPLACEMENT`, `draws`, `weights` |
| `without-replacement` (size) | `subset` k with FULL_RANDOM and 1 repetition |
| `alternate-groups` (groups, randomize_group_order) | `groups` ALTERNATE, group order RANDOM or any other |
| `custom` (a function) | `YTR_ORDER_LIST`; the caller's function writes the list |

Two differences are deliberate. jsPsych cuts alternating groups of
unequal size to the smallest; this header refuses them and names the
sizes, because a silent cut changes the design. A subset is chosen once
at open and not again per repetition; a design that wants a new subset
per block is one handle per block.

Draws with replacement use cumulative weights and bisection. A linear
scan measured 39 ms for 10000 draws over 10000 rows; bisection measured
1 to 2 ms (indicative, not under the lock; [Open cost](#open-cost) has
the locked numbers). The cumulative sums use the tally arrays as scratch,
so the handle needs no room for them.

## Nesting is one level

Groups are the one level of nesting. The schedule is a flat array fixed
at open, which preloading (`ytr_condition_at`) and replay need. Deeper
trees, parameters inherited down a tree, and nodes decided at run time
(jsPsych's loop and conditional functions) belong to an experiment
definition above this header. A blocked group is a block for every
purpose (first_in_block, warmups, constraint segments), so groups reuse
the block machinery and need no new run-time state.

## Units, not a repair rule

"b always follows a" is a unit: the pair is shuffled as a whole, not
held by one more rule for the swap repair. A Python prototype of both
measured the repaired rule at up to 5984 median repair steps where units
take 172 (40a 40b 80c, max run 2), and a repaired rule biases the order:
chi-square against uniform 730.6 for the rule against 2.7 for units on
the smallest design ([Units against a repaired rule](#units-against-a-repaired-rule)).
With no other rule, units give a uniform order at no repair cost. With
other rules, the repair moves whole units and is still biased, much less
than the rule-based repair.

The unit repair moves a unit to another boundary and closes the gap,
which passes 50/50 on the tight design (40a 40b 80c, max run 2). A repair
that swaps units of equal length fails 0/50 there: when every one-trial
unit is a c, a swap of two of them changes nothing.

followed_by and preceded_by pair the trials by a shuffle, so spare
b-trials are free trials and fewer b- than a-trials is an error at open.
A chunk column makes longer units (a cue, a target and a probe that run
together). Two structural rules may not touch the same rows: a longer
unit is a chunk column, and overlapping pairs have no clear meaning.

At run time a unit runs back to back: no track trial, no draw, no
forward move and no block start inside it. A block_size boundary waits
for the unit's end, and the later blocks keep the block_size grid, so a
unit costs one block a few trials and does not shift the rest. A re-queue
of any trial in a unit re-queues the whole unit, because a b without its
a is not the trial the design asked for.

## Balance by Euler circuit

Transition balance (every ordered pair of levels adjacent equally often)
is exact, not scored. A balanced order is an Euler circuit of the
complete directed graph on the levels, each arc lambda times. Kandel,
Matias, Unger and Winkler (1996) draw such a circuit uniformly; Brooks
(2012) recommends it for exactly this use. The draws are uniform over
every balanced order of small designs, in the prototype and on the
header ([Balanced orders](#balanced-orders)).

A circuit of n^2 lambda arcs visits n^2 lambda + 1 positions, so one
level occurs once more than the others. The header puts that trial
first, as a LEAD-IN, so all transitions occur and the other trials keep
equal counts (Brooks: "each sequence contains an extra trial of one
condition"). The lead-in is on by default because a missing transition
is a silent loss and an extra trial is visible. It is a main trial (the
observer sees it and the rules count it), flagged YTR_FLAG_LEADIN, with
rep -1 and no tally, and it cannot be re-queued.
`YTR_BALANCE_NO_LEADIN` leaves it out for a short sequence that cannot
afford the trial; one transition, last to first, is then missing, and
the manual says so.

`ytr_trial_info` has no lead-in field. A positional initializer of the
struct in the examples broke under `-Wmissing-field-initializers` with
one, and callers have the same initializers; the history flag and rep -1
tell the lead-in.

A rule on the balanced factor itself is refused. Rejection of balanced
orders with a run limit fails as sessions grow: the chance that a uniform
balanced order of 2 levels and 65 trials meets a run limit of 2 is 0.000
in the prototype ([Balanced orders](#balanced-orders)). A repair would break the balance, and no exact sampler gives both
properties. `ytr_balance_no_repeat` covers the common case (no level
twice in a row) exactly. Rules on other factors are repaired by swaps
between trials of the same balanced level, which keep every transition.

## Latin squares by participant

`ytr_latin(n, row, balanced, out)` gives one row of a cyclic or a
Williams (1949) square, with the row taken modulo the design's rows, so a
participant number goes in directly. It is one function, not a design
object: a row is an order list, a group order (LATIN, BALANCED_LATIN) or
a session plan, and the caller stores nothing. For odd n the Williams
design needs 2n rows (each row and its reverse); the function returns the
row count so the caller can plan recruitment.

## The rules text

The rules text maps 1:1 onto the C calls: the verbs are the C helper
names (`max_run target 3` is `ytr_max_run`). `ytr_format_rules`
writes a session's settings in the same text, so a logged session pastes
back in, and the bindings take the same text. Columns and levels go by
name, which the C API cannot do without the table.

| Source | Form | What was taken |
|---|---|---|
| OpenSesame loop operations | `constrain col maxrep=N mindist=D`, `weight col`, `shuffle` | the three lines, with OpenSesame's meaning (mindist counts rows, so `mindist=2` is `min_gap 1`) |
| OpenSesame | `slice`, `sort`, `sortby`, `reverse`, `roll`, `shuffle_horiz`, `fullfactorial`, `setcycle` | refused by name with a reason; they edit the table, which the caller does before open |
| jsPsych `sample` | an object per timeline | the sample types, as statements (`draws`, `subset`, `groups`) |
| PsychoPy loop | `Selected rows` | `where COLUMN=VALUE`, with `@participant` for one list per participant |
| Mix (van Casteren and Davis 2006) | max repetition, min distance | the same as max_run and min_gap |

An unknown verb that is close to a known one gets "did you mean"; a word
from another tool (maxrep, mindist) gets the statement here. The
participant number is session data, so it comes from the call, never
from the text: one rules file serves every participant.

## Snapshot formats

A snapshot's format follows from the desc, so a session saves the
smallest format that holds it, and an older snapshot of a simple desc
still loads:

| Format | For a desc with | Adds |
|---|---|---|
| 1 | none of the fields below | the base layout (SNAPSHOT LAYOUT in the header) |
| 2 | any format 2 field: a table, an order list, weights, a subset, groups, or a structural or balance rule | the table's hash, those desc fields, a hash of the order list, weights and group list (arrays the handle does not keep), and the unit and lead-in state |
| 4 | jitters | the jitters' desc, durations as i64 nanoseconds |
| 5 | variables or a nonzero seed | the seed and the variables; a seed alone counts, because the trial seeds depend on it |
| 6 | a walk | the last point of each walk |

Format 3 stored the jitters' durations as f64 seconds. It is refused by
its number: a session saved in it cannot resume, and `ytr_restore()`
rebuilds such a session from its outcomes and seed. `ytr_open_saved()`
takes the format the desc implies and names the first desc field that
differs, so a snapshot cannot resume under a changed table or list.

## Jitter in the trial handler

A foreperiod, an inter-trial interval or an SOA that varies from trial
to trial is a random draw like the order, so it belongs to the same
generator and the same contract (rig_spec 14.7 rank 9). In the session
it gets three things a caller's own draw does not: `ytr_restore()` and
`ytr_open_saved()` reproduce it, the data line logs it, and a table column
can set its interval per condition. The header draws and logs; the
caller waits.

The rules, each with its reason:

- Seconds in definitions and data, int64 nanoseconds in C (the
  repository's units rule), and `frames` for a snapped draw. A draw is a whole
  number of nanoseconds. The data line prints the seconds as the exact
  decimal of `ns` (`1.184516667`), so the logged value is the value
  waited. "Nanoseconds in C, seconds in text" gives the boundary.
- One variate per jitter per trial. No rejection loop, so the generator's
  position after a trial does not depend on the values drawn, and a
  mutant or a bug that changes a value cannot shift the later draws.
- Integer arithmetic only, from the variate's 53 bits. A map of the
  exponential through the C library's `log1p` and `expm1` is not
  portable: the libraries round those differently, and over 1,000,000
  draws the doubles' bits differed between glibc 2.35, mingw-w64 and the
  UCRT, though the nanoseconds agreed. Agreement on a sample is not a
  guarantee (a last-bit difference can flip a rounding on some draw),
  and the Python binding must regenerate a Windows session exactly. So
  the jitters meet ysp/rdk.h's standard: the same bits on every C
  library, compiler and flag set. Every draw is integer arithmetic, with
  no libm call and no floating-point operation that -Ofast, /fp:fast or
  FMA contraction could change; the seconds-to-nanoseconds conversion
  reads the double's bits. Golden digests of 200,000 draws of each of six
  kinds (uniform, choice and the truncated exponential, each continuous
  and snapped) are checked on every CI platform and under -O3
  -march=native and -Ofast (`tests/adapt/trials_jitter_repro.c`).
- The exponential is the untruncated inverse CDF, E = s (-ln(1 - u)),
  folded into the interval: lo + (E mod (hi - lo)). The exponential is
  memoryless, so the folded value is exactly the truncated exponential,
  and no exp() is needed, only one logarithm. The cost is that the map is
  not monotone in u; nothing in the header needs it to be.
- -ln(1 - u) is a Q58 fixed-point logarithm: y = 1 - u as m 2^e, m
  times a table reciprocal of 1 + i/128 (i its next 7 bits, rounded up
  so 0 <= t < 2^-7), and ln(1 + t) by an integer Horner series of degree
  8. The 128 reciprocals and their logarithms come from mpmath at 300
  bits (`tests/compare/trials_jitter_ref.py tables`). Error by analysis
  under 2^-57; measured 0.71 x 2^-58 at worst over 1,000,000 values
  against mpmath (`trials_jitter_ref.py check` on the output of
  `tests/compare/trials_jitter_dump.c`). The duration is then within
  0.5 ns + s x 7e-18 of s (-ln(1 - u)) for the variate's 53 bits.
- 128-bit products and quotients use the compiler's `unsigned __int128`,
  or MSVC's `_umul128` and `_udiv128`, where they exist, and 32-bit
  pieces elsewhere. Both give the same exact integers; the digests also
  hold with the pieces forced (`-DYTR__NO_U128`). The pieces cost: with
  the 128-bit divisions as a bit-by-bit loop the snapped draws took 580
  to 680 ns (gcc), and with MSVC's 128-bit product from 32-bit pieces the
  exponential took 88 ns, against 54 to 109 ns with the compilers' types
  ([Jitter draws](#jitter-draws)).
- The jitter draws come after all of next()'s own draws for the trial,
  and open() draws none. So a desc with jitters has the schedule it
  would have without them, and jitters move no other draw.
- Three distributions. UNIFORM is the common case. CHOICE covers a list
  of SOAs or a hand-made distribution (repeat a value to weight it).
  EXPONENTIAL truncated to [lo, hi] is the non-aging foreperiod: its
  constant hazard keeps the observer's expectancy flat. Normal, log-normal
  and gamma foreperiods were left out: their hazards rise, which is the
  aging the exponential exists to avoid, and CHOICE can approximate any of
  them.
- Snapping draws the frame, not a continuous value then rounded.
  Rounding a uniform draw gives the two end frames half the weight of the
  others; drawing the frame index makes every whole frame in [lo, hi]
  equally likely. The snapped exponential is a geometric over the frames,
  exactly memoryless on the frame grid.
- A frame is inside [lo, hi] when its time rounded to the nanosecond
  is, computed in integers. In binary 0.07 x 100 is 7.000000000000001 and
  0.29 x 100 is 28.999999999999996, so a floating-point test would drop
  the frames at 0.07 s and 0.29 s; integer arithmetic needs no tolerance.
  No frame inside is an error at open that names the rate and the
  interval.
- Storage: 8 bytes per trial per jitter, YTR_MAX_JITTERS (4) of them,
  131,072 bytes of the handle; `-DYTR_MAX_JITTERS=1` makes the handle
  154,368 bytes ([Memory](#memory)). Storing the variate instead costs
  the same, and recomputing the value on access would run the inverse CDF
  on every read. A session without jitters pays nothing measurable for
  the slots: open() medians within 0.01 ms ([Jitter draws](#jitter-draws)).
- The call level (`ytr_jitter_draw`, `ytr_jitter_map`) touches no
  session. A draw from the session's generator between next() and
  update() would move every later draw and `ytr_restore()` would not
  repeat it, so the manual sends replayable designs to `desc.jitters`.

The snapped exponential keeps a flat per-frame hazard: on 1,000,000
draws of 0.5 to 2.0 s, scale 0.4 s, at 60 Hz, the per-frame hazard is
within 6.2 % of flat up to 3 scales before hi, and the deviation is the
truncation's, as for the continuous distribution
([Snapped exponential hazard](#snapped-exponential-hazard)).

### Nanoseconds in C, seconds in text

- **Jitters are `int64_t` nanoseconds in C.** `ytr_jitter_desc` has
  `lo_ns`, `hi_ns`, `scale_ns` and `values_ns`, and `ytr_uniform()`,
  `ytr_choice()` and `ytr_exponential()` take nanoseconds
  (`YRT_MS(800)`). With the `_ns` names, `j.lo = 0.8` is a compile error,
  not a duration truncated to 0. A bare `0.8` passed to a helper converts
  to 0, which MSVC (C4244) and gcc (`-Wfloat-conversion`, on in the CMake
  build) warn about. `ytr_jitter_value` has no seconds field: a person
  reads `YRT_TO_S(v.ns)`.
- **Seconds stay where people write them.** The rules text (`jitter iti
  uniform 0.8 1.2`), the table columns and the Python and MATLAB bindings
  keep seconds. They convert every duration to the nearest nanosecond
  from the double's bits, ties up. The draw is integer arithmetic on
  nanoseconds.
- **`format_rules()`** writes a duration as the exact decimal of its
  nanoseconds with trailing zeros dropped (`0.8`, `2`). A value with more
  than nine decimals (`0.333333333333`) prints as the nanoseconds it is
  (`0.333333333`); both read back to the same session.

## Open, close and messages

`ytr_open_saved()` opens from a snapshot, and `ytr_close()` zeroes the
handle (it owns no memory). The loop calls (`ytr_next()`,
`ytr_update()`, `ytr_mark_break()`, `ytr_requeue()`, `ytr_restore()`)
write `ytr_error()` when they fail; `YTR_DONE` is not a failure.
`ytr_jitter_check()` returns 0 or `YTR_ERR_ARG`. These follow the
repository conventions (README.md, Conventions).

## Variables from the trial's own stream

The trial's own stream serves the experiment definition's variables
([experiment_format.md](experiment_format.md) 1.4, G3; D8).

- Problem: the 2AFC program drew its side from a second generator of its
  own. The side was not in the session's data line, `ytr_restore()` did
  not give it back, and a draw from the session's generator between
  next() and update() would have moved every later draw.
- Options: (a) draw from the session's generator after the jitters, as
  jitters do, and store the value per trial; (b) a stream per trial from
  a seed and the trial index (the experiment definition's D8).
- Decision: (b), as D8 decided. `desc.vars[]` of `ytr_var_choice(name,
  values, n)`; `desc.seed`; `ytr_var()`, `ytr_var_text()`,
  `ytr_var_index()`, `ytr_trial_seed()`; the rules statement `var NAME
  choice V V ...`. Reasons: (a) moves every jitter and schedule draw of a
  session when a variable is added, and stores 8 bytes per trial; (b)
  takes nothing from the session's generator and stores nothing per
  trial, since a value is a function of the seed and the trial index. A
  re-queued copy is a new trial and draws new values; a track trial has
  values like any other.
- The hash (pinned; the header's VARIABLES section): trial i's stream is
  splitmix64 from the state mix64((seed XOR K) + (i + 1) G), with G
  0x9E3779B97F4A7C15 and K 0x6A09E667F3BCC909 (the first 64 bits of the
  fraction of the square root of 2). Output 0 is the trial's seed, output
  1 + j variable j, whose index is floor((output >> 11) n / 2^53), the
  jitters' CHOICE mapping. K: a caller who seeds a splitmix64 session
  generator and `desc.seed` with one number would otherwise get trial
  streams whose states are that generator's outputs.
- Output 0 for the trial seed and not a variable's output: a stimulus
  generator seeded with `ytr_trial_seed()` and stepped as splitmix64
  draws mix64(seed + G), which is not any variable's output, so a noise
  field and a 2AFC side drawn for one trial are not the same bits.
- Values are texts, 1 to 63 bytes of valid UTF-8, because the data line
  writes them; the definition gives a number as its canonical text.
- The data line has a `trial_seed` column whenever trial seeds are defined
  (variables, or a nonzero seed), so a data file gives each trial's
  stimulus seed with no re-run of the hash. A desc with neither has no
  column, so its format line keeps its columns. The spelling is `x` and
  16 lowercase hex digits (`x00f3a9c4e2b7d158`), the one spelling that
  pandas, R's `read.csv` and ysp/table.h all read exactly with their
  defaults ([Trial seed spelling](#trial-seed-spelling)).
  `int(s[1:], 16)` (Python) or `strtoull(s + 1, NULL, 16)` (C) gives the
  seed back; R holds it exactly only as text, since a double has 53 bits.
- Snapshot format 5 holds a desc with variables or a nonzero seed
  ("Snapshot formats").

### Walks

Gap G15 of the [experiment definition](experiment_format.md), decision
D30: each reach of `trial_bimanual` starts at the last target, 12 cm from
it, inside a 20 x 20 cm box. A choice variable is a function of the seed
and the trial index; a walk also depends on the last trial's point.

| Change | Why |
|---|---|
| `ytr_var_walk2d(name, step, lo_x, hi_x, lo_y, hi_y, x0, y0)` in `desc.vars[]`, `ytr_var_desc.kind` and its numbers | A variable kind, so a resume gives it again (D30 rejected a draw of the player's own) |
| Directions from a sub-stream of variable j's output, `u(r) = (mix64(output(i, 1 + j) + (r + 1) G) >> 11) / 2^53`, `a = 2 pi u(r)`, the first point inside the closed box | The trial's stream, as D8 says; a choice variable beside it keeps its draws |
| The point is `from + step (cos a, -sin a)` | Y is down (D22), so `a` turns counterclockwise on the screen, as reach studies give it |
| Trial 0 moves from (x0, y0); trial i from trial i - 1's point | The point is a function of the seed and the trial indices only: a re-queue or an outcome moves nothing, and a restore rebuilds it |
| `next()` keeps the last point; snapshot format 6 stores it per walk; `open_saved()` checks it is the last trial's and inside the box | G15: a resumed session moves on from it with no walk from trial 0 |
| `ytr_var_walk(t, i, j, out)`: x, y, from_x, from_y, deg | The last trial's from the handle; an earlier one walked again from trial 0 (a const call) |
| Five data-line columns in the walk's place: `NAME_x`, `NAME_y`, `NAME_from_x`, `NAME_from_y`, `NAME_deg`, in the fewest digits that read back | 3.14's variables; `deg` is `atan2(-(y - from_y), x - from_x)`, in (-180, 180] |
| At most `YTR_WALK_MAX_DRAWS` (10,000) directions a trial, then `next()` gives `YTR_ERR_ARG` and names the walk | `trial_bimanual`'s bound; F17's box of no height fails there, and so does a box 2e-5 high, which needs about 80,000 draws |
| A walk's name is at most 24 bytes; its five names may not be a table column, a jitter, another variable or `trial_seed` | `NAME_from_x` must be a column name |
| Refused at open: a box that does not hold the start, a step not above 0 or not below half the box's diagonal, numbers that are not finite, a low corner above the high one | 3.14 |

`cos`, `sin` and `atan2` are the C library's, so a point's last bit can
differ between C libraries; a choice variable's draw is integer-only and
does not. The snapshot stores the point, so a resume on another library
continues from the same point. A desc without a walk keeps snapshot
format 5 or below and has no walk columns.

- **The box's diagonal is `hypot()`.** Squares overflow at a box of
  1e200 (any step accepted) and underflow at 1e-200 (every step refused).
- **`ytr_open_saved()` checks the stored point and does not walk again.**
  It checks the stored from point (the start at trial 0, else in the
  box) and that the point is a step from it, within 8 epsilons of the sum
  of the magnitudes (a point is from + step (cos a, -sin a) with the C
  library's cos and sin, within an ulp each). A walk again from trial 0
  could differ in the last bit on another C library.
- **`ytr_restore()` keeps a failed walk's message**, as `ytr_next()`
  does.
- **`deg` is folded into (-180, 180], and -0 is written as 0:** atan2
  gives -180 and -0 on the horizontal.

`ytr_var_desc` carries `kind` and seven doubles. `ytr_var_choice()`
zeroes them, and a zeroed desc is a choice. The Python and MEX bindings
do not take a walk.

## `weight` is per repetition

A weight is each row's count per repetition, as OpenSesame's weight is
per cycle, and `reps` (from the text or the desc) multiplies it
([experiment_format.md](experiment_format.md) 1.4, G4). A weight that
sets each row's whole count leaves `reps` beside it ignored with no
message, and a program must multiply the weight by its repetitions in C.
`cond_reps N N ...` is each row's whole count, and the text refuses
`reps` beside it, the same silent loss. `ytr_format_rules()` writes
`cond_reps` with the products, never `weight`, so a logged session reads
back the same.

## `rate=display`

A jitter snapped to the rig's refresh (the EEG example's SOA) needs a
rate that the rules text can name without a number
([experiment_format.md](experiment_format.md) 1.4, G11). With a fixed
rate only, the player must set `rate_num` and `rate_den` after
`ytr_rules()` with nothing in the text to say so.

`rate=display` is `YTR_RATE_DISPLAY` (-1) in `rate_num`; open() takes
`desc.display_rate_num / display_rate_den` and refuses, naming the
jitter, without it. From open() the jitter is one at that rate: the same
draws, data line and snapshot bytes as a fixed rate of the same numbers,
so a session resumes under either desc. `ytr_format_rules()` writes
`rate=display`, so a logged session pastes onto another rig;
`ytr_format_meta()` writes the rate drawn on.

## The data writer

`ytr_format_row()` cannot write the caller's columns (the RT, the
level), so without a writer every program writes its CSV by hand, each
with its own NaN handling and quoting. The data writer is one shared row
writer with a record schema: PsychoPy's `addData` without a heap.

The rules, each with its reason:

- **The repository conventions (README.md, Conventions).**
  `ytr_data_finish()` ends the file and the sidecar and returns 0 or a
  code, as `yvid_seq_finish()` does for ysp/video.h's frame writer;
  `ytr_data_close()` returns nothing, is safe on a zeroed writer, after a
  failed open and twice, and finishes a writer left open. Every setter,
  write and finish that fails writes `ytr_data_error()`. A `TIME_NS`
  column named `x_ns` is written `x_s`, because the file holds seconds
  and a column's name keeps its unit; `ytr_data_col()` takes either name.
- **In trials.h, with stdio.** The session's columns are this header's,
  so the writer that joins them to the caller's belongs here. The file is
  opened with the C library (on Windows `_wfsopen` for a UTF-8 path), so
  the header still makes no OS call of its own but `_commit()`,
  `fsync()` or, on macOS, `fcntl(F_FULLFSYNC)` for `YTR_FLUSH_SYNC`
  ("F_FULLFSYNC on macOS"). A write function (`desc.write`) replaces
  the file for a caller with its own I/O (a pack, a socket, the tests'
  memory buffer).
- **Columns declared at open, not added per row.** PsychoPy adds a column
  the first time `addData` names it and writes the file at the end. Here
  the header line is written at open and every row as it happens, so the
  set of columns must be known first; a fixed list also means no
  allocation and a check of every name, type and field size before the
  session starts. `YTR_COL_SET` covers the values that exist on some rows
  only.
- **Bound by offset, with the field's size checked.** `YTR_COL(T, field,
  type)` stores `offsetof` and `sizeof` of the field, so `open()` refuses
  an `int` field declared `DOUBLE`, the commonest way to write garbage. The
  macros are constant expressions, so a column list can be a static array
  in C and C++.
- **A file that ysp/table.h reads.** Names follow its header rule, a
  file has at most its 256 columns, text is valid UTF-8, numbers use its
  syntax. The writer refuses a session whose factor name the reader would
  refuse, at open, by name, rather than write a file that fails later.
  Bad UTF-8 in a value becomes U+FFFD instead of an error: one response
  string from a misconfigured keyboard layout must not cost the session's
  data.
- **Missing values are empty fields.** That is what pandas, R and
  ysp/table.h (with `allow_empty`) read as NA or NaN. The sentinels are
  the values a measurement cannot take: NaN for a double, `INT64_MIN` for
  a time, `INT_MIN` for an int, NULL for a string. Infinities are written
  empty too, because ysp/table.h takes no `inf`.
- **Times as int64 nanoseconds in C, seconds in the file.** The units
  rule: data files are in seconds, C APIs in int64 ns. The
  conversion is integer arithmetic with a chosen number of decimals, so
  the text is the exact decimal of the nanoseconds at 9 decimals, and no
  double rounds it.
- **Doubles in the fewest digits that read back.** 15 to 17 significant
  digits, checked through ysp/table.h's own parser, so `0.1` stays `0.1`
  and every double reads back bit for bit. The decimal point is put back
  to `.` after `snprintf`, so a German locale cannot write `0,1`.
- **A row reaches the OS per write.** The file has no stdio buffer
  (`_IONBF`), and the row goes out in one write call from the handle's
  buffer. A crash, `abort()` or the screen header's panic exit
  (`TerminateProcess`) then keeps every finished row; a normal Shift+Esc
  abort would keep them anyway, because `exit()` flushes stdio. Measured
  cost: 15 us per row (median) with gcc, against 4 us to format it
  ([Data writer cost](#data-writer-cost)). A buffered mode that waits for the end
  of the session was not added: it saves about 11 us per trial, which no
  inter-trial interval needs, and loses the rows of a crashed session.
- **`YTR_FLUSH_SYNC` is opt-in.** Waiting for the disk took 1.5 to 1.7 ms
  per row (median), up to 8 ms in the first probe. That fits between
  trials but is more than half a 60 Hz frame, so it is not the default.
  It is the choice for a session where a power cut is likely.
- **One row per write, after update().** `ytr_data_write()` writes the
  last completed trial and refuses (`YTR_ERR_ORDER`) while a trial is
  pending. A write before `update()` would pair the pending trial's
  values with the previous trial's columns, an off-by-one that only the
  first trial of a session would flag. A second write for one
  trial is refused too. A trial without a write has no row: practice
  rows may be left out on purpose, and the index column shows the gap.
- **A sidecar, not comment lines.** The examples wrote `#` lines with the
  describe line and the seed at the top of their CSV. ysp/table.h refuses
  them, pandas needs `comment='#'` and R's `read.csv` needs
  `comment.char`. The sidecar (`meta_path`) holds those lines as
  key=value, plus `ytr_format_meta()`'s line, and ends with `rows=N
  closed=1` at finish, so a session that did not finish is visible. The
  rig plan (rig_spec 6 and 14.1; devices_spec 11.4) gives the data file
  to the player, with a header of device rows, event rows and stream
  tables. That format is D9 of experiment_format.md: `ysp/dataset.h`
  writes it, with this writer for each table and `session.json` in place
  of the sidecar. A program without ysp/dataset.h uses the sidecar for
  the device summary and the rig profile's hash (`yrig_hash`).
- **Constant columns repeat per row.** `YTR_COL_TEXT` writes the
  participant or session in every row, as PsychoPy writes its session
  fields. It costs bytes and makes files from many sessions concatenate
  into one table with no join.

Not in the writer:

| Item | Why |
|---|---|
| Append to an existing file on resume | A resumed session (`ytr_open_saved()`) opens a new file; the writer starts at the first trial completed after it opens, and the two files share the header. Checking an old file's header before appending needs a reader in the writer. |
| The Python and MEX bindings | Python has `csv` and pandas, MATLAB `writetable`; the bindings keep the sequencer only. |
| A fuzz target | The writer parses no input; a round-trip test writes 400 random strings with every special byte and reads them back. |

### Columns of seconds end in `_s`

- Problem: jsPsych writes `rt` in milliseconds and PsychoPy in seconds.
  A ysp file read with the wrong habit is off by 1000, and nothing in the
  file flags it.
- Decision: each data-file column that holds a time in seconds ends in
  `_s`, as experiment definitions require the suffix on duration keys
  ([experiment_format.md](experiment_format.md), D4).
- Enforcement: `ytr_data_open()` refuses a `YTR_COL_TIME_NS` column whose
  name ends in neither `_s` nor `_ns` (`_ns` is written `_s`), and a
  session whose jitter's name does not end in `_s`, since the session's
  jitter columns hold seconds. The message names the column and gives
  the suffixed name. A refusal at open, not a silent rename: a silent
  `rt` to `rt_s` would make the name in the code differ from the name in
  the file, and `ytr_data_col()` and `yrsp_data_set()` find columns by
  name.
- Not enforced: a `YTR_COL_DOUBLE` or text column of seconds, a table
  column of seconds that the session copies into the row, and
  `ytr_format_header()` alone. The writer cannot see a double's unit, and
  `ytr_format_header()` returns names and cannot refuse. These are the
  caller's to name.

### 256 columns

- Problem: a trial row of the definition (2.10) has seven columns per
  recorded stimulus beside the others, so 64 columns is short
  ([experiment_format.md](experiment_format.md) 1.4, G10).
- Options: remove the bound (column state from the caller, or in the
  rules arena's way); raise it.
- Decision: 256 columns in the writer and in ysp/table.h
  (`YTR_DATA_MAX_COLS`, `YTB_MAX_COLUMNS`). A removed bound needs storage
  the caller gives per column, a second API for a case no template
  reaches yet. The writer keeps the names apart from the per-column
  struct, so a row's pass reads 40 bytes per column, not 112 with the
  names inside. The header line goes out in pieces after the file opens,
  so 256 names of 63 bytes (16 KB) do not hit the 8 KB row buffer.
  `YTR_DATA_MAX_COLS` may be defined lower to save 104 bytes a column.
  A row costs the same per column at 26, 64 and 256 columns
  ([Data writer columns](#data-writer-columns)).

### F_FULLFSYNC on macOS

`YTR_FLUSH_SYNC` promises that a power cut keeps every row written. On
macOS `fsync()` does not keep that promise: it hands the data to the drive
and returns, and the drive may hold it in its write cache (Apple's
`fsync(2)` manual page). `fcntl(fd, F_FULLFSYNC)` also asks the drive to
flush that cache.

| Question | Decision | Why |
|---|---|---|
| The call on macOS | `fcntl(F_FULLFSYNC)` | The only call that reaches the drive's cache |
| A volume that refuses it | `fsync()` | A network or FAT volume may not support it; `fsync()` is then the most there is. SQLite does the same (any failure, then `fsync()`) |
| Other platforms | Unchanged | `_commit()` on Windows and `fsync()` on Linux reach the disk |
| A test's way in | `YTR__FULLFSYNC(fd)`, defined by the header unless the translation unit defined it | The test counts the calls and makes the volume refuse; nothing else can show that the call happens |

On the Mac mini, a session with `YTR_FLUSH_SYNC` makes one `F_FULLFSYNC`
a row, with `YTR_FLUSH_ROW` none, and with a refusing volume it writes
every row through `fsync()`. A synced row costs 2.99 ms median on the Mac
mini, against 26 to 29 us with `fsync()` alone, and the laptop's
`_commit()` costs 1.7 ms in this header's bench and 2.9 ms in
ysp/dataset.h's ([Synced rows on macOS](#synced-rows-on-macos)). So
`YTR_FLUSH_SYNC` stays a between-trials choice, as on Windows. No power
cut was made.

### A column query and sidecar lines at the end

Two calls serve the task examples
([examples_findings.md](examples_findings.md), F16 and F18).

| Change | Why |
|---|---|
| `ytr_data_col_settable(w, col)`: true for a `YTR_COL_SET` column; false for a column bound to the row struct, a `YTR_COL_TEXT` column, an index out of range and a writer that is not open | `ysp/response.h`'s `yrsp_data_set()` must skip a column of one of its names that the caller binds to the row. It read the writer's column record (`offset == YTR_UNBOUND`), a private field, so the two headers were coupled through it. The record also says `YTR_UNBOUND` for a fixed text, which the set refuses |
| `ytr_data_meta(w, lines)`: appends lines to the sidecar at the call, adds a missing final newline; `YTR_ERR_ARG` with no sidecar or NULL lines, `YTR_ERR_CLOSED` after `finish()`, `YTR_ERR_IO` when the append fails. The CSV is not affected | A describe line of `ysp/screen.h` written in `desc.meta` at open has its counters (key times, raw mice) all 0. A program appends the line again before `finish()`, and `rows=N closed=1` stays the last line. The call opens the file by the writer's UTF-8 path (`_wfopen` on Windows), as `finish()` does |

### One key=value line in the sidecar

`ytr_data_meta_kv(w, key, value)` appends one `key=value` line, so a
program that appends the describe line at the end needs no copy of the
key in front of it by hand ([examples_findings.md](examples_findings.md),
F29: 16 programs wrote the key and its length by hand):

```c
yscr_describe(&scr, line, sizeof line);
if ((rc = ytr_data_meta_kv(&data, "screen_end", line)) < 0 && rc != YTR_ERR_CLOSED) ...
```

- **A key and a value, not a `ysp/screen.h` helper.** A call that wrote
  the describe line itself would hide `yscr_describe()`, the call the
  example shows, and tie this header to the screen's. The key and value
  pair serves any value known only at the end (a device's counters).
- **It refuses what would break the line.** A reader splits the sidecar
  at line breaks and each line at its first `=`. So an empty key, a key
  with `=` or a line break, and a value with a line break are
  `YTR_ERR_ARG` with the reason in `ytr_data_error()`: a value with a
  line break could write a second `rows=N closed=1`. `=` in a value is
  the value's. `ytr_data_meta()` checks nothing in its lines.
- **The other codes are `ytr_data_meta()`'s**: `YTR_ERR_ARG` with no
  sidecar, `YTR_ERR_CLOSED` after `finish()`, `YTR_ERR_IO` when the
  append fails. The examples keep their test for `YTR_ERR_CLOSED`.
- **The programs that write their own CSV keep their two lines**
  (`yscr_describe()`, then `fprintf(out, "# at the end: %s\n", line)`):
  there is no key to copy there.
- **No binding carries it.**

## Bindings

### What is bound

The Python binding (`ysp.trials`) takes a `Table` from CSV text or a
file, every desc field but a walk as a keyword, the rules text, and the
helpers `followed_by`, `preceded_by`, `chunk`, `balance`, `groups`,
`latin` and `latin_rows`. The MEX function takes `desc.table` (CSV text,
or a struct with the CSV and its options), the same desc fields and the
rules text, and adds the commands `table`, `latin`, `balance`, `chunk`,
`followed_by`, `preceded_by`, `values`, `table_info` and `format_rules`,
among others. Both builds stage ysp/table.h beside ysp/trials.h. Neither
binding takes a walk or the data writer ("Not in the writer").

### Enums

Each closed set has one spelling per language
([bindings.md](bindings.md), "One way: enums"). The header's C names are
the source.

| Set (C) | Python class | MEX names |
|---|---|---|
| `ytr_order` | `Order` | `'sequential'`, `'random'`, `'full_random'`, `'constrained'`, `'list'`, `'with_replacement'` |
| `ytr_interleave` | `Interleave` | `'random'`, `'round_robin'` |
| `ytr_rule` | `Rule` (a constraint's `rule`) | the constraint commands' names |
| `ytr_group_mode` | `GroupMode` | `'none'`, `'blocked'`, `'alternate'` |
| `ytr_group_order` | `GroupOrder` | `'sequential'`, `'random'`, `'latin'`, `'balanced_latin'`, `'list'` |
| `ytr_jitter_dist` | `JitterDist` (a jitter's `dist`) | `'uniform'`, `'choice'`, `'exponential'` |
| `ytb_type` (ysp/table.h) | `ColumnType` | `'auto'`, `'integer'`, `'number'`, `'string'` |

One table per set, `bindings/python/ysp_trials/ysp_trials_bind.h`, serves
both. Python takes the `IntEnum` member only (a name, an int or another
class's member raises `TypeError`) and gives members (`Table.types`, the
helpers' dicts). MEX takes the name in any case and refuses a number with
`ysp_trials:arg`; it gives names. No other binding takes these sets, so
`ysp.trials` owns them. `ytb_type` is not the dataset's column type
(`ytr_col_type`, which ysp-dataset carries: int, int64, double, bool, string, chars, time, const).

| Decision | Why |
|---|---|
| Not accepted: flat aliases (`ORDER_*`, `INTERLEAVE_*`, `RULE_*`, `GROUPS_*`, `GROUP_ORDER_*`), and string or int forms of an enum argument | A second spelling of a member |
| Not accepted: `FLAG_*`, `Trial.flags` and a numeric `flags` column in the MEX history | The history has one bool (a logical column in MEX) per flag, as `TrialInfo` and the data line do; an `IntFlag` beside them would be a second spelling |
| Not accepted: `BALANCE_*` | `balance(factor, no_repeat=, no_leadin=)` (MEX: the `'no_repeat'` and `'no_leadin'` options) is the one spelling |
| Not accepted: `DONE`, `ERR_*`, `strerror()` and the MEX `'strerror'` | No call returns a code: `next()` gives None at the end, an error raises (MEX: an identifier) |
| Kept as ints: `INVALID`, `REQUEUE`, `CONDITION`, `ANY_LEVEL`; the `MAX_*` bounds | A sentinel in an int (an outcome, a factor, a level), not a set; a bound is a count. MEX keeps its names `'condition'` and `'any'` |
| Kept: a jitter's `rate="display"` | One value beside a number or a `(num, den)` pair, not a set; no other spelling |
| MEX `'version'` gives the binding's version and the header's as a second output | As the other MEX functions under the convention |

## Limits and open items

| Item | Why |
|---|---|
| Second-order or higher transition balance | no exact sampler is known to be practical; first order covers the designs in the rig plan |
| Balance with tracks, groups or units | track trials and unit boundaries cut transitions |
| A rule on the balanced factor | rejection fails as sessions grow ([Balanced orders](#balanced-orders)) |
| A new subset per repetition | one handle per block does it |
| Trees deeper than one group level, run-time nodes | experiment definition, above this header |
| OpenSesame's table edits (slice, sort, roll) | the caller edits the table before open |
| More than 32767 rows or 256 columns | ysp/table.h bounds; refused by name |
| Append to a data file on resume | a resumed session opens a new file ("Not in the writer") |
| A run on big-endian hardware | not run; the snapshot's integers are little-endian by its layout (SNAPSHOT LAYOUT in the header), so its portability is by construction |
| A snapshot written by one compiler and loaded by another | not tested |
| The repair's success rate on designs other than the test's | measured on the test's designs only (LIMITS in the header) |

## Decisions

Options measured and kept or reversed. Each row links to its reasons.

### Decisions: orders and repair

| Option | Measured | Decision |
|---|---|---|
| The constraint repair: swap with a random later slot | Failed about 15 % of easy designs (3 rows x 10 repetitions, no immediate repeat): it traps itself at the end of the schedule. Machine not recorded | Reversed: a random start, up to 64 slots, the first swap that leaves both slots legal ([Constraints are repaired](#constraints-are-repaired-not-sampled-and-then-held-at-run-time)) |
| "b always follows a" as a repaired rule | Python prototype (machine not recorded), 50 to 200 seeds a design: up to 5984 median repair steps (40a 40b 80c, max run 2) against 172 as units; chi-square against uniform 730.6 against 2.7 (2a 2b 2c) | Reversed: units shuffled as wholes ([units](#units-not-a-repair-rule)) |
| The unit repair: swap units of equal length | Python prototype (machine not recorded): 0 of 50 on 40a 40b 80c with max run 2 | Reversed: move a unit to another boundary, 50 of 50 ([units](#units-not-a-repair-rule)) |
| A rule on the balanced factor, by rejection | Python prototype (machine not recorded): P(a uniform balanced order meets max run 2) is 0.000 at 65 trials of 2 levels | Refused; `ytr_balance_no_repeat()` covers no-repeat exactly ([balance](#balance-by-euler-circuit)) |
| A lead-in field in `ytr_trial_info` | A positional initializer in the examples broke under `-Wmissing-field-initializers` (machine not recorded) | Left out: the history flag and rep -1 tell the lead-in ([balance](#balance-by-euler-circuit)) |
| Draws with replacement by a linear scan of the cumulative weights | 39 ms for 10,000 draws over 10,000 rows, against 1 to 2 ms by bisection; an indicative run, not under the lock, machine not recorded | Reversed: bisection ([Sampling](#sampling-jspsychs-types-mapped), [Open cost](#open-cost)) |
| The subset's check of the remaining counts, O(n k) | 30 ms for a subset of 5,000 of 10,000 rows, against 0.2 ms with a histogram; an indicative run, not under the lock, machine not recorded | Reversed: a histogram ([Open cost](#open-cost)) |

### Decisions: jitter

| Option | Measured | Decision |
|---|---|---|
| Jitter maps through libm (`log1p`, `expm1`) | Over 1,000,000 draws the doubles' bits differed between glibc 2.35, mingw-w64 and the UCRT (the laptop) | Reversed: integer arithmetic on the variate's 53 bits, a Q58 logarithm within 0.71 x 2^-58 of mpmath ([jitter](#jitter-in-the-trial-handler)) |
| A floating-point test of a frame inside [lo, hi] | Computed in IEEE double (any machine): 0.07 x 100 is 7.000000000000001 and 0.29 x 100 is 28.999999999999996, so the frames at 0.07 s and 0.29 s fall out; it needed a tolerance of 1e-9 frames | Reversed: a frame is inside when its time rounded to the nanosecond is, in integers ([jitter](#jitter-in-the-trial-handler)) |
| 128-bit arithmetic from 32-bit pieces everywhere | The laptop, under the lock ([Jitter draws](#jitter-draws)): with the divisions as a bit-by-bit loop the snapped draws took 580 to 680 ns (gcc); MSVC's product from pieces made the exponential 88 ns; with the compilers' types the draws take 12 to 109 ns | The compilers' `unsigned __int128` and MSVC's `_umul128` / `_udiv128` where they exist, the pieces elsewhere ([Jitter draws](#jitter-draws)) |
| Jitters' cost to a session without them | open() medians within 0.01 ms, the trials bench, two interleaved runs under the lock (the laptop) | Kept: jitter slots in the handle ([Jitter draws](#jitter-draws)) |

### Decisions: variables and walks

| Option | Measured | Decision |
|---|---|---|
| The `trial_seed` column as decimal, `0x` + 16 hex or 16 hex | pandas 3.0.6 and R 4.6.1 `read.csv` under WSL2 on the laptop, and ysp/table.h, each with its defaults: decimal rounds in R and is refused by ysp/table.h; `0x` rounds in R; bare hex reads as a number in a one-row file | `x` and 16 lowercase hex digits, exact as text in all three ([Variables](#variables-from-the-trials-own-stream), [Trial seed spelling](#trial-seed-spelling)) |
| A walk's box diagonal by squares | Computed in IEEE double (any machine): overflowed at a box of 1e200 (any step accepted), underflowed at 1e-200 (every step refused) | Reversed: `hypot()` ([Walks](#walks)) |

### Decisions: data writer

| Option | Measured | Decision |
|---|---|---|
| A buffered data file that writes at session end | It would save about 11 us a row: 15 us a row with the write to the OS, 4 us to format (gcc, the laptop, under the lock, 2026-10-10) | Not added: one OS write per row ([data writer](#the-data-writer)) |
| `YTR_FLUSH_SYNC` as the default | 1.5 to 1.7 ms a row (median), up to 8 ms in the first probe (the laptop, under the lock, 2026-10-10): more than half a 60 Hz frame | Opt-in; `YTR_FLUSH_ROW` is the default ([data writer](#the-data-writer), [Data writer cost](#data-writer-cost)) |
| `fsync()` for `YTR_FLUSH_SYNC` on macOS | 26 to 29 us a row, because it does not reach the drive's cache; `F_FULLFSYNC` 2.99 ms median (the Mac mini, APFS; [Synced rows on macOS](#synced-rows-on-macos)) | Reversed: `fcntl(F_FULLFSYNC)`, `fsync()` only on a volume that refuses it ([F_FULLFSYNC](#f_fullfsync-on-macos)) |
| 64 data columns, names in the per-column struct | A row's pass read 112 bytes a column (x64 sizeof); a row at 256 columns costs per column what one at 64 does (the laptop, under the lock, 2026-10-21) | 256 columns; a row reads 40 bytes a column ([256 columns](#256-columns)) |

## Measurements

### Open cost

The laptop, AC, under the lock, 2026-10-07. `examples/trials/bench.c`,
21 rounds, MinGW gcc 16.1 -O2 and MSVC 19.44 /O2, built with
`YTR_MAX_TRIALS` and `YTR_MAX_CONDITIONS` at 16384 so one handle holds
10,000 trials (the handle was then 608192 bytes). The build had no
jitters, variables, walks or data writer; [Jitter draws](#jitter-draws)
shows that the jitter slots do not change open(). The table has 10,000
rows; open() builds the whole schedule.

| Design | Trials | gcc median ms (min to max) | MSVC median ms (min to max) | Repair steps |
|---|---|---|---|---|
| List in file order (SEQUENTIAL) | 10000 | 0.02 (0.02 to 0.26) | 0.02 (0.02 to 0.22) | 0 |
| FULL_RANDOM | 10000 | 0.04 (0.04 to 0.04) | 0.04 (0.04 to 0.05) | 0 |
| CONSTRAINED, max_run 3 on 4 levels | 10000 | 1.82 (1.25 to 2.36) | 1.54 (1.08 to 1.90) | 159 |
| Units (followed_by) + max_run 3 | 10000 | 5.02 (4.20 to 6.19) | 7.03 (5.31 to 9.78) | 168 |
| WITH_REPLACEMENT, 10,000 draws of 10,000 rows | 10000 | 0.73 (0.73 to 0.75) | 1.33 (1.30 to 1.36) | 0 |
| Subset 5,000 of 10,000, FULL_RANDOM | 5000 | 0.14 (0.13 to 0.14) | 0.14 (0.14 to 0.15) | 0 |
| Balance, 8 levels | 9985 | 0.26 (0.26 to 0.27) | 0.30 (0.29 to 0.33) | 0 |
| BLOCKED groups (8, Williams) + max_run 3 | 10000 | 1.79 (1.61 to 2.00) | 1.73 (1.60 to 2.66) | 119 |

open() runs before the session, so these costs are outside any frame.

### Next and update cost

The laptop, AC, under the lock, 2026-10-07, `examples/trials/bench.c`:
next() + update() over 5 runs of the units design with 5 % re-queues
(54,034 calls). The worst case is a forward move or a unit re-queue, far
inside a 16 ms frame.

| Build | gcc 16.1 -O2, mean / worst | MSVC 19.44 /O2, mean / worst |
|---|---|---|
| Without jitter slots | 0.04 / 19.0 us | 0.04 / 2.2 us |
| With jitter slots, no jitters | 0.05 / 4.3 us | 0.05 / 3.0 us |
| With 4 jitters | 0.16 / 5.2 us | 0.20 / 4.8 us |

### Jitter draws

The laptop, AC, under the lock, 2026-10-07, `examples/trials/bench.c`,
21 rounds. Each `ytr_jitter_draw` includes a splitmix step and the desc
check that the call repeats every time; a session's draws skip the
check. The snapped kinds pay for 128-bit divisions (the frames inside
the interval, then the frame's nanoseconds).

| Draw, median | gcc 16.1 -O2 | MSVC 19.44 /O2 | gcc, libm build | MSVC, libm build |
|---|---|---|---|---|
| uniform snapped to 60000/1001 Hz | 66.0 ns | 53.8 ns | 47 ns | 25 ns |
| exponential snapped | 81.6 ns | 108.6 ns | 149 ns | 50 ns |
| exponential | 32.4 ns | 62.1 ns | 118 ns | 34 ns |
| choice of 4 | 12.4 ns | 15.5 ns | 26 ns | 18 ns |

The libm build mapped the exponential through `log1p` and `expm1` and
used doubles; it is the reversed option of the jitter Decisions. With
the 128-bit divisions as a bit-by-bit loop the snapped draws took 580 to
680 ns (gcc); with MSVC's 128-bit product from 32-bit pieces the
exponential took 88 ns.

The jitter slots cost a session without jitters nothing measurable: the
bench of the build without jitter slots, built against that header and
against the header with 4 slots and with 1, run interleaved twice under
the lock, gave open() medians within 0.01 ms for the cheap designs and
within 0.2 ms (3 %, inside the run-to-run spread) for the units design.

Bit identity: the six golden digests of `tests/adapt/trials_jitter_golden.h`
(200,000 draws each) are the same under MinGW gcc 16.1 (-O0 to -Ofast
-march=native -ffp-contract=fast), MSVC 19.44 (/Od to /O2 /arch:AVX2
/fp:fast) and WSL2 gcc 11.4 (-O2 to -Ofast -march=native, ASan and UBSan,
C++ at -Ofast) on the laptop, each with the 128-bit types and with
`-DYTR__NO_U128`; CI checks them on Linux, macOS arm64 and Windows.
Accuracy: the Q58 logarithm is within 0.71 x 2^-58 of mpmath at worst
over 1,000,000 values (`tests/compare/trials_jitter_ref.py check`).

### Snapped exponential hazard

0.5 to 2.0 s, scale 0.4 s, at 60 Hz, 1,000,000 draws by the test, as
count(k) / count(>= k). The draws are integer arithmetic, so every
machine gives the same counts.

| Quantity | Value |
|---|---|
| Flat per-frame hazard, 1 - e^-(T/s) | 0.04081 (2.4486 /s against 1/s = 2.5 /s; 2.1 % low) |
| Truncation factor 3 s before hi, 1 / (1 - e^-3) (theory) | 1.052 |
| Measured per-frame hazard against flat, up to 0.8 s (hi - 3 s) | within 6.2 % |
| Measured against the truncated geometric's exact hazard, while at least 20,000 draws survive (to 1.75 s) | within 4.4 % (sampling noise) |
| Mass the truncation moves from beyond hi into [lo, hi], e^-(hi-lo)/s | 2.4 % |

Snapping adds no deviation from a flat per-frame hazard; the deviation
is the truncation's, as for the continuous distribution, and it is under
6 % until 3 scales before hi.

### Units against a repaired rule

A Python prototype of "b always follows a" as a rule for the swap repair
and as units shuffled as wholes. Machine and date not recorded; the
counts do not depend on the machine. Success count, median repair steps,
maximum in brackets, 200 or 50 seeds per design:

| Design | As a repaired rule | As units |
|---|---|---|
| 10a 10b 20c, a->b | 200/200, 10 (20) | 200/200, 0 |
| 40a 40b 80c, a->b | 200/200, 43 (75) | 200/200, 0 |
| 100a 100b + 4 x 50 fillers, a->b | 200/200, 123 (214) | 200/200, 0 |
| 40a 40b 80c, a->b, max run 2 | 50/50, 5984 (62656) | 50/50, 172 (298) |
| 100a 100b + 4 x 50, a->b, max run 2 | 50/50, 139 (194) | 50/50, 5 (10) |
| 40a 40b 40c 40d, a->b, max run 1 | 50/50, 176 (592) | 50/50, 26 (44) |
| 20a 30b 50c (spare b), max run of c 2 | 50/50, 43 (83) | 50/50, 46 (72) |

Bias over every valid order of a small design: the chi-square of the
observed orders against a uniform distribution (99.9 % critical value in
brackets):

| Design | Valid orders | As a repaired rule | As units |
|---|---|---|---|
| 2a 2b 2c, a->b | 6 | 730.6 (15) | 2.7 |
| 2a 2b 3c, a->b, max run of c 2 | 7 | 1743.5 (17) | 1223.1 |
| 2a 2b 2c 2d, a->b, max run 1 | 42 | 2689.7 (69) | 270.6 |

The unit repair that swapped units of equal length passed 0/50 on the
tight design (40a 40b 80c, max run 2); the repair that moves a unit to
another boundary passed 50/50.

### Balanced orders

Uniformity over every balanced order of small designs, in the Python
prototype (machine and date not recorded):

| Levels | lambda | Self pairs | Orders | Draws | chi-square / df |
|---|---|---|---|---|---|
| 2 | 1 | yes | 4 | 40000 | 1.8 / 3 |
| 3 | 1 | yes | 216 | 43200 | 215.3 / 215 |
| 2 | 2 | yes | 36 | 40000 | 21.2 / 35 |
| 3 | 1 | no | 18 | 40000 | 16.0 / 17 |
| 4 | 1 | no | 3072 | 614400 | 3026.3 / 3071 |

The C test repeats the 3-level cases on the header: chi-square 183.0 on
215 df with self pairs, 19.7 on 17 without (the laptop: MinGW gcc 16.1,
MSVC 19.44 and WSL2 gcc 11.4 give the same orders). Over 1600 balanced
orders every pair count is exact.

The chance that a uniform balanced order (with self pairs) meets a run
limit, in the prototype:

| Levels | lambda | Trials | P(run <= 2) | P(run <= 3) | P(run <= 4) |
|---|---|---|---|---|---|
| 2 | 4 | 17 | 0.003 | 0.360 | 0.811 |
| 2 | 16 | 65 | 0.000 | 0.002 | 0.070 |
| 4 | 4 | 65 | 0.014 | 0.657 | 0.961 |
| 4 | 16 | 257 | 0.000 | 0.042 | 0.552 |
| 8 | 4 | 257 | 0.035 | 0.826 | 0.992 |
| 8 | 16 | 1025 | 0.000 | 0.211 | 0.856 |

### Distribution checks

Chi-square of the header's draws against their stated distributions, by
`tests/adapt/trials_test.c` on the laptop (MinGW gcc 16.1, MSVC 19.44 and
WSL2 gcc 11.4 give the same draws).

| Statistic | Draws | Value | df |
|---|---|---|---|
| Draws against weights, worst of three weight sets | | 0.20 of the 99.9 % bound | 1 to 3 |
| Pairs of successive draws | | 1.3 | 8 |
| 2-subsets of 5 | | 13.8 | 9 |
| RANDOM group order | | 3.1 | 5 |
| Units, the 6 valid orders | | 7.4 | 5 |
| Jitters, each distribution against its CDF, worst | 200,000 (snapped exponential 1,000,000) | 0.80 of the 99.9 % bound | |
| Variables, values | 300,000 trials | 4.01 | 2 |
| Variables, pairs of two variables | 300,000 trials | 4.77 | 5 |

The truncated exponential's mean is within 5 standard errors of its
expected value.

### Data writer cost

The laptop, AC, under the lock, 2026-10-10, `examples/trials/bench.c`,
the writer with the 64-column bound ([Data writer columns](#data-writer-columns)
shows the same cost per column with 256). A 26-column row (the session's
18: ten integers, four table texts, four jitters; the caller's 8: an int,
a bool, two times, a shortest double, a fixed double, a string, a
constant), written after each trial of a FULL_RANDOM session; per row,
median (p99, max):

| Path | Rows | gcc 16.1 -O2 | MSVC 19.44 /O2 |
|---|---|---|---|
| Format only (a write function that copies to memory) | 10000 | 4.2 us (6.0, 18.3) | 1.9 us (2.6, 13.7) |
| File, `YTR_FLUSH_ROW` | 10000 | 15.2 us (26.5, 221) | 14.3 us (38.8, 570) |
| File, `YTR_FLUSH_SYNC` | 1000 | 1671 us (2456, 3160) | 1706 us (2798, 8377) |

A probe of the bare calls before the writer (a 151-byte row, 3000 rows,
gcc, under the lock): `fwrite` into a stdio buffer 0.1 us, `fwrite` and
`fflush` 9.5 us (p99 36, max 154), and with `_commit` 1488 us (p99 2010,
max 8094). So the per-row flush costs about 10 us, the formatting about
4 us, and the sync to disk 1.5 to 8 ms. All of it is between trials.

### Data writer columns

The laptop, AC, under the lock, 2026-10-21.
`tests/compare/trials_data_cols.c`: a session of 18 columns (ten
integers, four table texts, four jitters), then the caller's columns,
cycling int, bool, time, shortest double, fixed double, string; 4000
rows of a FULL_RANDOM session. The same program was built against the
64-column writer, with the names in the per-column struct (the header as
git has it on 2026-10-21), and against the 256-column writer. CPU load
was 0 % when the first round was taken (59 % at the end of the second
round, from other builds); the table gives the first round. Per row,
median (p99):

| Columns | Path | gcc 16.1 -O2, 64-column writer | gcc, 256-column writer | MSVC 19.44 /O2, 64-column writer | MSVC, 256-column writer |
|---|---|---|---|---|---|
| 26 | memory | 4.8 us (8.2) | 4.8 us (7.3) | 2.9 us (4.5) | 2.8 us (4.9) |
| 64 | memory | 25.0 us (40.0) | 25.2 us (47.2) | 12.3 us (16.1) | 12.1 us (19.5) |
| 256 | memory | refused | 116.8 us (225.0) | refused | 54.9 us (92.7) |
| 26 | file, `YTR_FLUSH_ROW` | 21.4 us (63.7) | 19.2 us (49.9) | 15.1 us (35.2) | 16.7 us (42.9) |
| 64 | file | 46.0 us (124.7) | 38.0 us (90.1) | 27.0 us (81.6) | 25.4 us (50.1) |
| 256 | file | refused | 131.6 us (254.7) | refused | 77.3 us (199.6) |

- Time: at 26 and 64 columns the two writers are within the spread of
  the second round (gcc 26 columns in memory: 5.6 and 5.2 us). 256
  columns cost 0.46 us (gcc) and 0.21 us (MSVC) per column in memory,
  about what 64 do: the cost is per column, between trials.
- Allocations: none in `ytr_open()`, none in the 4000 writes, one at
  `ytr_data_open()` (the C library's FILE), with either writer. Counted
  under WSL2 gcc 11.4 by replacing glibc's malloc, calloc and realloc,
  which the C library's own calls go through.
- Memory: the 64-column writer's `ytr_data` was 18,760 bytes and
  `ytb_csv_desc` 1072 bytes (x64); [Memory](#memory) has the sizes with
  256 columns.

### Memory

The Linux desktop, gcc 12.2.0, x86-64, `sizeof` at the default bounds,
2026-12-22:

| Struct | Bytes |
|---|---|
| `ytr_trials` | 253,992 |
| `ytr_trials` with `-DYTR_MAX_JITTERS=1` | 154,368 |
| `ytr_data` | 38,224 |
| `ytb_csv_desc` | 4144 |

`ytr_data` holds 104 bytes per column of the bound, of which a row's pass
reads 40; the names, 64 bytes each, live apart. Of `ytr_trials`, the
variables take 8 KB and the table's level pointers 2 KB (256
columns of 8 bytes). The
2026-10-21 build, which had no walks, measured `ytr_trials` at 253,376
bytes on x64 and 251,960 under emcc.

### Trial seed spelling

Ten seeds (0, 2^53 + 1, 2^63 - 1, 2^63, 2^64 - 1, one of all decimal
digits, and others) in a file each spelling, and a one-row file of the
all-digit seed, read with each tool's defaults: pandas 3.0.6, R 4.6.1
`read.csv` under WSL2 on the laptop, and ysp/table.h with 256 columns.
Date not recorded (the column was added on 2026-10-21).

| Spelling | pandas | R `read.csv` | ysp/table.h |
|---|---|---|---|
| decimal | exact (uint64; int64 for one row) | numeric, rounded (81985529205302085 reads 81985529205302080) | refused: 20 significant digits |
| `0x` + 16 hex | exact (text) | numeric, rounded: R reads hex | exact (text) |
| 16 hex | exact (text); a one-row all-digit file reads as an integer and loses its leading zero | text; the one-row file reads as a number | text; the one-row file reads as a number |
| `x` + 16 hex | exact (text) | exact (text) | exact (text) |

### Synced rows on macOS

The Mac mini, AC power, 2026-11-05, `examples/dataset/bench.c` (its frame
table is a `ytr_data` writer; the conditions are in
[docs/dataset.md](dataset.md#macos)). Two rounds of 500 rows:

| Call per row | Median | p99 |
|---|---|---|
| `fcntl(F_FULLFSYNC)` | 2.99 ms | 3.1 ms |
| `fsync()` alone | 26 to 29 us | |

The laptop's `_commit()` costs 1.7 ms a row in this header's bench
([Data writer cost](#data-writer-cost)) and 2.9 ms in ysp/dataset.h's.

### PsychoPy comparison

`tests/compare/compare_trials_psychopy.py` runs `ysp.trials` beside
`psychopy.data.TrialHandler` and `TrialHandlerExt` on the same condition
lists over 100 seeds (machine and date not recorded): SEQUENTIAL is
identical to PsychoPy's order, RANDOM holds each condition once per
repetition block on both sides, and FULL_RANDOM, weighted or not, gives
exact counts on both sides.
