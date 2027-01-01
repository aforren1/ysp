# ysp/sig.h

`ysp/sig.h` is the signal path: a small graph, fixed at open, from input
sources through per-sample transforms and maps to stimulus channels,
detectors, derived events and records. The design is
[signal_spec.md](signal_spec.md); this page is the manual. The header
comment is the full reference.

The header needs `ysp/input.h` and nothing else. It allocates nothing,
calls no OS function, has no thread and does no file I/O. The caller gives
it one arena.

Measurements come from the Linux desktop (Intel Core i5-14500, Debian
12, liquorix 6.11, GCC 12.2) unless a section names another machine.

## Tutorial: a cursor from a raw mouse

This tutorial builds the cursor of a visuomotor rotation task: the hand is
the mouse's counts integrated at 0.25 px per count, and the cursor is the
hand turned 30 deg about the start. At the end you read the cursor from a
channel, as `ygfx_apply()` does.

### 1. Write the graph

A graph is an array of nodes. Each input comes before its user.
`ysig_node_of()` sets the unused inputs to -1. A parameter's index has a
name: `YSIG_<OP>_<ROW>` is the row of that name in the op's table
([Ops](#ops)).

In C, `YSIG_NODE()` writes one node in one expression; the examples use
it. This tutorial assigns the fields one by one, which also works in C++:

```c
n[HOLD] = YSIG_NODE(YSIG_OP_DETECT, HAND, -1, .name = "hold", .p = {
    [YSIG_DETECT_LEVEL] = 12, [YSIG_DETECT_HOLD] = 0.5 });
```

```c
#define YSP_SIG_IMPLEMENTATION
#include "ysp/sig.h"

enum { MOUSE, HAND, CURSOR, BIND, N };
ysig_node n[N];
n[MOUSE] = ysig_node_of(YSIG_OP_SOURCE, -1, -1);
n[MOUSE].lanes = 2;
n[MOUSE].p[YSIG_SOURCE_KIND] = YIN_KIND_MOUSE;
n[MOUSE].p[YSIG_SOURCE_CONTROL] = YIN_AXIS_DELTA;   /* raw counts */
n[HAND] = ysig_node_of(YSIG_OP_INTEGRATE, MOUSE, -1);
n[HAND].p[YSIG_INTEGRATE_GAIN_X] = n[HAND].p[YSIG_INTEGRATE_GAIN_Y] = 0.25;   /* px per count */
n[HAND].p[YSIG_INTEGRATE_ORIGIN_X] = 512;          /* the start */
n[HAND].p[YSIG_INTEGRATE_ORIGIN_Y] = 384;
n[CURSOR] = ysig_node_of(YSIG_OP_AFFINE, HAND, -1);
n[CURSOR].p[YSIG_AFFINE_PRE_X] = n[CURSOR].p[YSIG_AFFINE_POST_X] = 512;   /* about the start */
n[CURSOR].p[YSIG_AFFINE_PRE_Y] = n[CURSOR].p[YSIG_AFFINE_POST_Y] = 384;
n[CURSOR].p[YSIG_AFFINE_ANGLE] = -30;   /* y is down: -30 turns counterclockwise on screen */
n[BIND] = ysig_node_of(YSIG_OP_BIND, CURSOR, -1);   /* channels 0 and 1 */
```

### 2. Open it

```c
static double arena[4096];
static float channels[2];
ysig_graph g;
ysig_desc d = { 0 };
d.nodes = n;
d.n_nodes = N;
d.channels = channels;
d.n_channels = 2;
d.arena = arena;
d.arena_size = ysig_arena_size(&d);          /* 0: a bad graph */
if (d.arena_size > sizeof arena || !ysig_open(&g, &d)) {
    fprintf(stderr, "%s\n", ysig_error(&g));
    return 1;
}
ysig_reset(&g, t_start);
```

`ysig_open()` refuses a graph with a cycle, a lane count that an op does
not take, an unknown op or a parameter outside its op's table, and says
why.

### 3. Feed it and read it at each frame

```c
/* every frame, after yscr_begin() */
while (yscr_poll(&scr, &ev, NULL))
    if (yscr_event_input(&scr, &ev, &in)) ysig_feed(&g, &in);
ysig_frame(&g, &(ysig_frame_in){ f.index, f.onset, 0, NULL, 0, yrt_now_ns(), true });
dot.x = channels[0];
dot.y = channels[1];
```

Each raw mouse report moves the hand by its counts, and the cursor
follows at once. `ysig_frame()` writes the bound channels. Feed the
frame's input before `ysig_frame()`: a sink reads held values
([examples_findings.md](examples_findings.md), D10). The last two fields
are the poll's time and `has_poll`: the graph knows input up to the poll,
and no further. An event stamped after the poll is counted (`late_poll`,
`late_poll_max_ns`) and moves nothing, so one bad stamp cannot make the
views run to the planned onset. `ysig_frame()` refuses only bad
arguments and, on every call, a frame without a poll (`has_poll` false,
as in a zeroed `ysig_frame_in`) in a graph with a view (velocity, speed,
delay, lowpass, rate integrate): a configuration error, never the data.
A poll of 0 with `has_poll` is a valid time. On the virtual clock of `--sim`,
where the script feeds input up to the onset, the poll is the onset.

`examples/response/trial_visuomotor.c` is this graph in a whole task, with
the hold, the reach and the movement onset.

## How-to guides

### Feed a movement onset to the response collector

Use an `emit` node. It makes a derived `yin_event` of its input at each
update: kind `YIN_KIND_USER +` its `kind` parameter, device the emit
node's index, control its `control` parameter, the lanes in x, y, value and aux. Give the collector a DISTANCE
choice of that kind and device:

```c
n[EMIT] = ysig_node_of(YSIG_OP_EMIT, HAND, -1);
n[EMIT].p[YSIG_EMIT_KIND] = 7;           /* YIN_KIND_USER + 7 */
moved.kind = YIN_KIND_USER + 7;
moved.device = EMIT;
moved.control = YIN_AXIS_POSITION;
moved.cross = YRSP_CROSS_DISTANCE;
/* after each ysig_feed(): */
n = ysig_derived(&g, der, 8);
for (i = 0; i < n; i++) yrsp_feed(&rsp, &der[i]);
```

The event's `t` is the time of the report that arrived and made it (also
when the other hand's held part is newer in time, and also when it is
earlier than the emit's last event: as `ysp/input.h` says of events,
times need not rise in arrival order, and the collector reads `t`), its
`unc_us` that report's, its `stamp` the worst tier of its inputs, and its `code` that
report's source node (low 16 bits) and the oldest input's (high 16
bits). A cursor from two hands says which hand's report crossed
(`trial_bimanual.c`'s `move_hand` column). The source table's bounds do
not travel: the collector sees kind USER, so its result's `stamp_lo_ns`
and `stamp_hi_ns` are 0. Take them from the hand's own source entry.

### End a step on a hold

Use a `detect` with `hold`. "In the start circle for 0.5 s":

```c
n[HOLD] = ysig_node_of(YSIG_OP_DETECT, HAND, -1);
n[HOLD].p[YSIG_DETECT_TEST] = YSIG_TEST_LE;   /* the norm of hand - center <= level */
n[HOLD].p[YSIG_DETECT_LANE] = -1;             /* the norm, not one lane */
n[HOLD].p[YSIG_DETECT_LEVEL] = 12;            /* px */
n[HOLD].p[YSIG_DETECT_HOLD] = 0.5;            /* s */
n[HOLD].p[YSIG_DETECT_A_X] = 512;             /* the center */
n[HOLD].p[YSIG_DETECT_A_Y] = 384;
```

The hit's `t` is the hold's start plus 0.5 s. The next sample finds it
(before it is tested, so a hand that leaves after the hold ended counts as
movement), or a frame whose onset is at or after it, so a still hand that
sends nothing completes it. On a frame-updated input (a view, a mux or a
latch of a channel) a frame's hold clock is the earlier of its poll and
its onset, while the test is true: a still input's value keeps its old
`t`, and the hold would never end. Read hits with `ysig_detected()`. With
`p[YSIG_DETECT_START] = 1` (start `arm`) the detect waits for
`ysig_arm(&g, node, t)`. A crossing detect (no hold) armed while its test
is true is held until the test fails (the collector's CROSSINGS rule). A
hold armed while its test is true counts from the arm with
`p[YSIG_DETECT_ENTRY] = 0` (entry `arm`, the default: a hand already on
the start at a trial's first frame), or waits for the test to fail and
come true again with `p[YSIG_DETECT_ENTRY] = 1` (entry `fresh`).
A crossing detect with `p[YSIG_DETECT_ENTRY] = YSIG_ENTRY_NOW` (2) takes a test that is true at the arm as a hit at the arm's time,
with the input's held value: a cursor already in the target starts
tracking at once (experiment_format.md D35 (f), gap G16). At frame rate
the hit is at the next onset. With a hold, `now` counts from the arm, as
`arm` does.

### Freeze a cursor at the sample that crossed

Use a `latch` on a `detect` with `out` set to `hit`. The latch's output is
the cursor until the detect fires, and the cursor of that sample after,
until the next reset:

```c
n[REACH] = ysig_node_of(YSIG_OP_DETECT, HAND, -1);
n[REACH].p[YSIG_DETECT_TEST] = YSIG_TEST_GE;
n[REACH].p[YSIG_DETECT_LANE] = -1;              /* the norm of hand - center */
n[REACH].p[YSIG_DETECT_LEVEL] = 300;            /* px */
n[REACH].p[YSIG_DETECT_A_X] = sx;
n[REACH].p[YSIG_DETECT_A_Y] = sy;
n[REACH].p[YSIG_DETECT_OUT] = YSIG_OUT_HIT;
n[SHOWN] = ysig_node_of(YSIG_OP_LATCH, CUR, REACH);
n[BIND] = ysig_node_of(YSIG_OP_BIND, SHOWN, -1);
```

The latch runs in the sample's pass, after the detect, so the frozen point
is the value and time of the sample that crossed, as the hit records them.
When the hit is found by a frame (a still hand completes a hold), the
output rises in that frame's pass; a latch on the same input as the detect
then holds the hit's value and time (for a hold, the value at its start and
start + hold). A latch whose trigger rises in a frame's pass and is not
such a detect holds the input's held value with that value's `t`. Trigger
on a detect's `hit` output, not its test, when the detect needs arming: the
test can rise while the detect is off.

### Choose a stimulus property with a step

Give the property a `mux` on a selector channel (D17). A timeline step
sets the channel; the frame after it shows the other input:

```c
n[SEL] = ysig_node_of(YSIG_OP_CHANNEL, -1, -1);
n[SEL].p[YSIG_CHANNEL_CHANNEL] = CH_SELECT;
n[SHOW] = ysig_node_of(YSIG_OP_MUX, CURSOR, HIDDEN);
n[SHOW].in[2] = SEL;
```

The output is the chosen input, with its `t`, device, tier and source.
A sample of the input not chosen does not change the output's value or
time, but it runs the mux's users again: a `record` or `emit` after the
mux gets a repeated row or event with the chosen input's value and time.
Nonzero chooses `a`; zero and NaN choose `b`.

### Keep the hand across trials

Call `ysig_reset_trial()` at a trial's start. It resets the experiment's
nodes only: an adapter's nodes keep their state, so a relative hand does
not jump (D19). `ysig_reset()` still resets everything. With no adapters
the two calls are the same. To place a relative role, for example to bring
a cursor back to the start without moving the hand:

```c
ysig_recenter(&g, 0, start_x, start_y, poll_ns);     /* role 0, in the role's units */
ysig_reset_trial(&g, t_trial);
```

Give `ysig_recenter()` a time no later than the input already fed,
normally the poll's time. A planned onset is ahead of samples not yet fed:
a ring would skip them, and a past read would disagree with the live value.

`ysig_recenter()` goes back through the adapter's `scale` and `offset`
nodes to its integrator and restarts the count grid at that point, so the
role reads exactly x, y and later counts land on the same grid. The
placement gets a new ring entry at the call's time: a past read before it
still gives the old place. A rate integrator takes the point at that time,
with no jump by the time since its last sample. After the integrator,
velocity, speed, lowpass and delay restart, because the jump would spike
them; the stateless nodes take the new value; a rate integrator, peak,
latch, silent, detect and custom op keep their state and output, and a
custom op gets no `reset()`. A detect sees the new value at its next
sample, so a hold that must start from the placed point needs the
recenter before the arm or the `ysig_reset_trial()`. The call returns
false and sets `ysig_error()` for an absolute adapter, an adapter with no
integrator, another op between the integrator and the role, a point not
finite after that chain, or a point outside the integrator's bounds.

### Read a value at a flip record's onset

The flip record of a frame arrives a frame later. Give the node a
history, and read it at the record's onset:

```c
n[LEFT].history = 4096;            /* past values kept */
...
ysig_value v;
if (ysig_value_at(&g, LEFT, rec.onset, &v) < 1) ring_miss++;
```

A stateless node after two sources (a `join` or `mean` of two hands, an
`affine` of that) keeps no ring of its own: its value at t is computed
from its inputs' values at t, so a report that arrives late from one hand
is still placed by its time. So is a stateless node with a generator
input (a hand plus a sum-of-sines perturbation): the generator keeps a
ring of its frames. `ysig_value_at()` is safe inside `desc.on_row`. `trial_bimanual.c` reads L, R, u and the
cursor this way.

### Run one task graph with a mouse or a tablet

Declare a role in the experiment's part and give an adapter per rig:

```c
ysig_role hand = { "hand", YSIG_TYPE_POSITION2D, YSIG_UNITS_DISPLAY_PX, true };
n[HAND] = ysig_node_of(YSIG_OP_ROLE, -1, -1);   /* p[YSIG_ROLE_ROLE] = 0: roles[0] */

/* mouse rig */
ysig_adapter ad = { "hand", "raw mouse", YSIG_TYPE_POSITION2D_RELATIVE, YSIG_UNITS_DISPLAY_PX, mouse_nodes, 2 };
/* tablet rig */
ysig_adapter ad = { "hand", "tablet pen", YSIG_TYPE_POSITION2D, YSIG_UNITS_DISPLAY_PX, pen_nodes, 1 };
```

`ysig_open()` refuses an adapter of other units or another type. A
relative device (a mouse) under a `position2d` role needs
`allow_relative`, because the task must design the recentering. The
experiment's nodes keep their indices; `ysig_adapter_node()` gives an
adapter's. `trial_visuomotor --sim --pen` runs the task through a tablet
adapter: its data rows and trajectory equal the raw mouse run's.

### Draw a tracking target from a sum of sines

Use `sines` at the frame's base time, times a timeline channel for the
ramp:

```c
n[SINES] = ysig_node_of(YSIG_OP_SINES, -1, -1);
n[SINES].lanes = 2;
n[SINES].p[YSIG_SINES_N] = 7;      /* components per lane */
n[SINES].data = comp;              /* 2 x 7 x (amplitude, Hz, phase rad) */
n[SINES].n_data = 42;
n[AMP] = ysig_node_of(YSIG_OP_CHANNEL, -1, -1);
n[AMP].p[YSIG_CHANNEL_CHANNEL] = AMP_CHANNEL;
n[TARGET] = ysig_node_of(YSIG_OP_SCALE, SINES, AMP);
...
ytl_base_time(&tl, TRIAL, f.onset, &bt);
ysig_frame(&g, &(ysig_frame_in){ f.index, f.onset, bt, ytl_values(&tl), n_channels, yrt_now_ns(), true });
```

A late frame shows the value for its own base time (F22). Set the phases
of a new block with `ysig_set_data()`.

### Check fixation before a trial

Use a lowpass, a distance and two detects. The participant must keep the
gaze in a region around the fixation point for a hold time before the
trial starts. A break during the cue sends the trial back to the
fixation state (experiment_format.md D20: fixate, held, cue, broke,
fixate, with a visit limit and a timeout). The example is
`examples/eye/trial_fixation_check.c`. It takes the gaze from ysp/eye.h's
mouse emulation. A real tracker sends the same GAZE events.

1. Write the graph:

   ```c
   n[GAZE]  = ysig_node_of(YSIG_OP_ROLE, -1, -1);   /* adapter: eye source, GAZE, left eye */
   n[LP]    = YSIG_NODE(YSIG_OP_LOWPASS, GAZE, -1, .p = { [YSIG_LOWPASS_CUTOFF] = 30,
                        [YSIG_LOWPASS_ORDER] = 1, [YSIG_LOWPASS_RATE] = 1000 });
   n[DIST]  = YSIG_NODE(YSIG_OP_DISTANCE, LP, -1, .p = { [YSIG_DISTANCE_POINT_X] = fx,
                        [YSIG_DISTANCE_POINT_Y] = fy });
   n[HELD]  = YSIG_NODE(YSIG_OP_DETECT, DIST, -1, .name = "held", .p = {
                        [YSIG_DETECT_TEST] = YSIG_TEST_LE, [YSIG_DETECT_LEVEL] = 72,
                        [YSIG_DETECT_HYSTERESIS] = 18, [YSIG_DETECT_HOLD] = 0.3,
                        [YSIG_DETECT_START] = 1 });
   n[BROKE] = YSIG_NODE(YSIG_OP_DETECT, DIST, -1, .name = "broke", .p = {
                        [YSIG_DETECT_TEST] = YSIG_TEST_GE, [YSIG_DETECT_LEVEL] = 90,
                        [YSIG_DETECT_START] = 1, [YSIG_DETECT_ENTRY] = YSIG_ENTRY_NOW });
   ```

   Put the filter before the distance. Then the two detects and the
   gaze dot see the same signal.

2. Select one eye in the source. A binocular tracker sends each sample
   once per eye, with the eye in `yin_event.code`. A source that takes
   every code takes each sample two times. Set `by_code` 1 and `code`
   `YIN_EYE_LEFT`:

   ```c
   src = YSIG_NODE(YSIG_OP_SOURCE, -1, -1, .lanes = 2, .p = {
             [YSIG_SOURCE_KIND] = YIN_KIND_EYE, [YSIG_SOURCE_CONTROL] = YIN_EYE_GAZE,
             [YSIG_SOURCE_BY_CODE] = 1, [YSIG_SOURCE_CODE] = YIN_EYE_LEFT });
   ```

   For the mean of the two eyes, use two sources (one per code) and a
   `mean`. The example emulates two eyes, each with its own noise.

3. Open the graph with a window (`catchup_frames` 8 and `catchup_ns`
   from the player's rule: the lateness bound plus three frames, over
   7/8). Step 6 arms "held" at a break's time, which is in the past.
   Samples that arrive after a frame with a later onset also run the
   window again.

4. At each frame, give the newest gaze sample's time as the poll, not
   the clock. The tracker's samples lag. A poll at the clock lets the
   lowpass view and a hold run ahead of the samples.

5. Take only the hits that the complete gaze decides:

   ```c
   complete = max(newest_gaze_t - 1, clock - lateness_bound);
   n = ysig_detected_to(&g, hits, cap, complete);
   ```

   A timed exit (the timeout, the end of the cue) is also taken only
   when `complete` is at or after its time. Without a filter, a frame
   completes a hold at its onset. With `ysig_detected()`, a sample that
   arrives later and breaks the hold comes too late: the cue has started.
   The example's scenario `late_exit` shows this.

   Hand out hits only up to the timed exit too
   (`ysig_detected_to(&g, hits, cap, min(complete, t_exit))`). A hit
   after it stays queued, and the disarm at the exit time takes it back.
   A hit that the caller already has and that the disarm takes back
   counts in `arm_hits_superseded`.

6. Arm the next detect at the hit's time (`ysig_arm(&g, BROKE, t_hit)`
   after "held"; `ysig_arm(&g, HELD, t_hit)` after "broke"). Ignore a
   hit before the state's entry (D20 rule 3).

7. Use entry `now` on "broke". The sample that ends a hold is tested
   after the hold ends. A gaze that jumps far out at that sample is out of
   the break region when "broke" arms. With entry `arm`, the detect waits
   for an entry and never fires. The scenario `leave_at_end` shows this.

8. End a trial with `ysig_disarm_at(&g, node, t_exit)`. A plain
   `ysig_disarm()` ends the arm at the graph's input time: the onset of
   the frame just made, which is ahead of the tracker's samples. A sample
   between the exit and that onset can still give a hit. A sample that
   comes after a plain disarm counts `late_unverified` when an arm comes
   before the next input, and the player stops on that count (see
   [A plain disarm after a frame](#a-plain-disarm-after-a-frame)).

9. Give "held" a hysteresis. A running hold then goes on
   while the distance is at most the level plus the hysteresis. Without
   it, one noisy sample past the level starts the hold again. The
   example uses the break region's margin (0.5 deg, 18 px) as the
   hysteresis, so the hold and the break use one outer edge: the gaze
   enters at 2.0 deg and can then drift to 2.5 deg. Keep the "broke"
   detect. "held" gives one hit per arm, for an entry into its region,
   and the cue state needs a hit when the gaze leaves.

#### Choose the cutoff

The lowpass delays each hit. A first-order section crosses the level
`r` after `ln(D0 / r) / (2 pi fc)` for a step of `D0` past the
landing point. Two sections cross where `exp(-x) (1 + x) = r / D0`,
`x = 2 pi fc t`. The delay grows with the jump's size. The measured
delays use steps. A real saccade takes tens of milliseconds, so check the delay
with your tracker's data before you choose a cutoff.

At 30 Hz, first order, a hit comes 8 to 12 ms after the true time for a
step, and 3 ms for a break.
[The fixation check: filter delay](#the-fixation-check-filter-delay)
gives the delay of each filter.

#### Noise near the edge

With 6 px of noise near the region's edge, "held" with the example's
hysteresis holds at every distance from 24 px to 2 px inside the edge.
The delay is the filter's plus the time the noise keeps the filtered
gaze out of the region before it first comes in
([The fixation check: noise near the edge](#the-fixation-check-noise-near-the-edge)).

The noise can still break a fixation during the cue: the "broke" detect
has no band. Without a filter, 3 trials at 4 px and 2 at 2 px broke
(the break region's edge is 22 px and 20 px away). The scenario "drift"
rests 9 px inside the break region, and 6 px of noise breaks it without
a filter or at 60 Hz. For that check, the example's CI line without a
filter uses `--noise 2`. Make the break region at least 3 to 4 noise
standard deviations, after the filter, larger than the gaze's scatter,
or filter more and accept the delay.

#### The cost a frame

At 1 kHz with both eyes fed and a 30 Hz first-order filter, the signal
path takes about 2 us a frame with no tracker latency and 4.6 us with
5 ms of latency ([The fixation check: cost](#the-fixation-check-cost)).

The lead of the frame's onset over the newest sample is the knob, and
the tracker's latency is only part of it. A frame is keyed at its onset.
A sample stamped before that onset that arrives after the frame is a
late call: the graph runs the window again from a checkpoint. The cost
grows with the lead and with the rate. In `--sim` the frames run back
to back, so the lead is the latency knob only. In a real frame loop,
`yscr_begin()` returns about one period before the onset, so the lead is
about 17 ms at 60 Hz even with no tracker latency. At that lead the
signal path fits a 2 ms frame (500 Hz) at 1 and 2 kHz
([The fixation check: cost](#the-fixation-check-cost)).
Every such frame also counts in `late_poll`, so for a frame loop that
count is not an alarm.

### Check a run by replay

Set `desc.journal`. It gets every call that changes the graph: reset, set,
set_data, arm, disarm, each event a source takes or drops, each frame with
its channel values (copy them: they are valid during the call). Open a
second graph from the same desc and give it the journal:

```c
if (ysig_replay(&g2, journal, n_entries) != n_entries) ...
ysig_get_stats(&g, &a);
ysig_get_stats(&g2, &b);
/* a.digest == b.digest: every row and hit, bit for bit */
```

The digest takes every record row, hit and derived event, every bound
channel value and every frame's index and onset, a 64-bit word at a time,
each step through splitmix64's finalizer: a sign flip in two values, or
-0 for +0, changes it. Words, not bytes, so the digest does not depend on
byte order. Replay is bit for bit
on one build. Across compilers and platforms, `cos`, `exp` and fused
multiply-adds can differ in the last bit ([rdk.md](rdk.md), "Why the state
is integers"); a graph of counts and exact gains (0.25 px per count) gives
the same digest everywhere (`sig_test`'s golden digest).

### Add a custom op

Fill a `ysig_op_vtable` and pass it in `desc.custom`; op
`YSIG_OP_CUSTOM + i` is `custom[i]`. The graph gives the op `state_size`
bytes of its arena, checks the lanes and the parameters by the op's
table, and fills the output's time, tier and sources before `sample()`.
An op without inputs is a generator: its `frame()` runs at each frame.
`sig_test.c` has a mass on a damped spring. A custom op gets the frame's
onset, not the poll, so it cannot implement a view (a value at a frame
from input known up to the poll): a limit of this version.

## Reference

### Ops

p[] indices are the rows of `ysig_op_params(op, &n)`. Each has a name,
`YSIG_<OP>_<ROW>`: the op and the row's name in upper case, a dot as an
underscore (`YSIG_DETECT_LEVEL`, `YSIG_AFFINE_ANGLE`,
`YSIG_INTEGRATE_ORIGIN_X`). `speed` has `velocity`'s rows and `mean`
`sum`'s, under their own names too. Durations are seconds, as in a
definition. A zero field means the row's `def`.

| Op | Inputs, lanes | p[] | Notes |
|---|---|---|---|
| `source` | none, 1 to 4 | kind, control, device (0 any), fields (x 1, y 2, value 4, aux 8), tier (for stamp 0), type (0 sample), by_code (any, one), code | Without fields: x, y, value, aux by lanes; 1 lane is value. With by_code one, only events whose `yin_event.code` is `code`: one eye of a binocular tracker (`YIN_EYE_LEFT`, `_RIGHT`, `_BOTH`) |
| `role` | none (its adapter), the type's | role index | |
| `integrate` | 1, n | gain[4] (0 = 1), origin[4], low[4], high[4] | A raw mouse's DELTA source (kind MOUSE): int64 count sum per lane, held inside the bounds. Else rate: gain x held value x dt. Needs a source upstream |
| `lowpass` | 1, n | cutoff Hz, order (1 or 2), rate Hz (for the Nyquist check) | First-order sections on each sample's dt |
| `velocity`, `speed` | 1, n (speed: 1) | lag s, capacity (256) | Difference over at least the lag; at a frame, 0 once the input was silent for the lag up to the poll |
| `delay` | 1, n | delay s, capacity (1024) | The input as it was |
| `deadzone` | 1, n | radius | Radial; past it the norm shrinks by the radius |
| `affine` | 1 or 2 (angle), 2 | m.xx m.xy m.yx m.yy (all 0 = identity), pre.x/y, post.x/y, angle deg | out = Rot(angle + input) M (in - pre) + post |
| `scale` | 1 or 2 (factor), n | k[4] (0 = 1) | |
| `offset` | 1, n | d[4] | |
| `clamp` | 1, n | low[4], high[4] (both 0 = none) | |
| `select` | 1, lanes | lane per output lane | |
| `join` | 1 to 4, sum of lanes (at most 4) | none | |
| `sum`, `mean` | 1 to 4 of n, n | weights (0 = 1) | mean divides by the weights' sum |
| `diff` | 2 of n, n | none | |
| `sines` | none, 1 or 2 | n (components), ramp s; data | At the frame's base time |
| `noise` | none, 1 to 4 | seed, sd, cutoff Hz | Set again at each reset |
| `channel` | none, 1 | timeline channel | From the frame's values |
| `bind` | 1, none | first channel | Writes float at each frame |
| `detect` | 1, 1 (the test, or the hit with `out` hit; holds while disarmed or after a one-hit hit) | test (ge, le, in_rect, out_rect), lane (-1 norm), level, hysteresis, hold s, at (sample, frame), start (reset, arm), repeat (once, every), a.x a.y b.x b.y, entry (arm, fresh, now), out (test, hit) | The only sink with an output: another op may read it (a mux selector, an all input, a latch's trigger). With `out` hit, 1 from a hit until the detect is ready again (one hit: until the next arm or reset). The hysteresis sets when the detect is ready again and how far past the level a running hold goes on (le: level + hysteresis; ge: level - hysteresis; a rectangle grown for in, shrunk for out). A hold starts only where the test is true |
| `record` | 1, none | per (sample, frame) | `desc.on_row`. A row has its value's true `t`: a sample stream may be out of time order when two sources feed the node, as `ysp/input.h` says of events |
| `emit` | 1, none | kind (USER + 0..7), control | `ysig_derived()`. On a frame-updated node (a mux of a channel) it emits at every frame |
| `mux` | 3 (a, b, selector), n | none | a when lane 0 of the selector is nonzero, else b; a and b the same lanes; the output's time, device, tier and source are the chosen input's. NaN counts as zero |
| `latch` | 2 (value, trigger), n | none | Passes the value until lane 0 of the trigger goes from zero to nonzero, then holds until a reset. Hit value of a detect on the same input, else the held input at the pass of the rise. Its ring holds sample-time values: a generator part of its input is not read back by `ysig_value_at()` |
| `distance` | 1 (2 or 3 lanes) or 2, 1 | point.x, point.y, point.z | The Euclidean distance to the point, or to a second input of the same lanes |
| `peak` | 1 or 2 (gate), 1 | lane (-1 norm) | The largest value since the reset or since the gate last rose; holds while the gate is zero; `t` is the peak sample's, its ring's time the later of that and the ring's last, so a late larger peak is kept. A gate that rises before any sample starts from the first sample. Needs a source upstream |
| `all` | 2 to 4, 1 | none | 1 when lane 0 of every input is nonzero |
| `silent` | 1, 1 | after s | A view: 1 once no sample has come for `after`, judged at the poll, before any sample from the reset; the same at a past read of its value, at most at the last poll. Needs a source upstream |

### Time

- A value's `t`, device, `unc_us` and source node: in a sample's pass,
  from the input that changed, along the path (the arriving report's,
  also when another hand's held part is newer; after a delay, the delayed
  sample's, so `record(delay(x))` and `record(offset(delay(x)))` agree);
  in a frame's pass and in `ysig_value_at()`, from the newest input.
  Emit and record carry that true `t`. A detect's hold clock never goes
  back: a hold starts and ends on the later of the new `t` and the
  detect's last, and the clamp is counted (`time_clamped`); a crossing's
  hit has the time of the value that met the test. A value also carries `t_oldest` (the
  oldest input's time) and its source, and the worst tier of its inputs
  (SIM, 1, 2, 3, UNKNOWN from best to worst). Before its first sample a source has no value: tier UNKNOWN,
  an empty ring.
- Order is kept per source and device: a sample older than the last of
  its device is dropped and counted (`dropped_order`), so two mice on one
  any-device source do not drop each other. Equal times pass. A raw
  mouse's counts are never dropped: they are placed by their stamps
  ("Late input", "Per device"). A
  source keeps the last time of 8 devices; a ninth takes the slot of the
  least recently seen one (`order_evicted`), and that device's next late
  sample passes. Give a source a device (`YSIG_SOURCE_DEVICE`) when more than 8 share
  a kind and control.
- `ysig_frame()` runs, in node order, the generators at the frame's base
  time; velocity, speed, delay, lowpass and rate integrators as views,
  their state unchanged; every node after those; then bind, frame
  records and detects. A view uses input up to the earlier of the onset
  and `poll_ns`, as given (an event stamped after it moves nothing): a
  velocity or speed
  reads 0 only when its input was silent for the lag up to the poll. A
  sample-rate detect on a view tests at the view's time, so its hold
  completes at a poll, up to a frame after the onset that would end a
  hold on samples.
- History rings hold values at sample times; a frame's view never
  enters them. A latch's capture and a peak's restart in a frame's pass
  do. A `mux`, `all` or `distance` after a channel or another frame-updated
  input reads its inputs' rings, also a detect's: its ring holds its
  output at each value it tested. `silent` reads its input's ring and
  judges at the time asked, at most the last poll.
- Integrate, lowpass, velocity, speed, delay, peak and silent need a
  source upstream: they keep state per sample, and `ysig_check()` refuses
  them on a generator or a channel alone.
- Times saturate at the ends of int64 instead of overflowing.
- A poll a little behind the newest sample is normal and changes
  nothing; it is counted in `late_poll`. A stamp later than the poll by
  more than `YSIG_FUTURE_NS` (1 s) is a bad stamp: at a frame with a poll,
  an order slot's last time and a `silent`'s last time past that come down
  to the poll. Later samples then flow again one frame later, and a silent
  recovers.
- Known limit: that stamp's effect on rings, filters, velocity, delay, a
  rate integrator (it takes one step over the bad time, then stays frozen)
  and a hold's clock stays until the node's next reset (`ysig_reset_trial()` for
  the experiment's nodes, `ysig_reset()` for an adapter's). `late_poll` is
  the alarm. A frame with no poll has no recovery of the order slots
  either: the source drops its later samples until a reset.

### An arm in the past: the semantics

This section is the rule for an arm whose time is before input the
graph already holds, and for input that comes late. It defines the
reference sequence R: the same calls in the order of their times, on a
graph with no window. The header gives R's result exactly within the
bound of [Exactness](#exactness), and counts every arm outside it. An
oracle written from this section and the graph's other rules alone
(`tests/adapt/sig_arm_ref.c`, with `sig_arm_spec_cases.c`; both in
ctest) runs R on a graph with no window and checks the header against
it. [Late input](#late-input) refines the rules below for calls that
come after a call with a later time; where the two differ, "Late input"
is the rule.

#### Terms

- **Reads.** Node m reads node n when n is one of m's inputs (`in[0]` to
  `in[3]`, a mux's selector too). A role node reads the last node of its
  adapter.
- **Downstream set** `D(n)`: n, and every node that reads a node in
  `D(n)`.
- **Input call**: `ysig_feed()` of an event that a source takes and does
  not drop (sig.h SOURCES; a sample older than the last of its device is
  dropped), `ysig_frame()`, `ysig_settle()`. A feed that no source takes,
  or that every source taking it drops, changes no node: it is not an
  input call (its counts are kept, as in any order).
- **State call**: `ysig_set()`, `ysig_set_data()`, `ysig_disarm()`,
  `ysig_recenter()`, `ysig_arm()`.
- **Barrier**: `ysig_reset()`, `ysig_reset_trial()`, `ysig_flush()`
  (below; it resets nothing).

- **Read**: `ysig_value_of()`, `ysig_value_at()`, `ysig_detected()`,
  `ysig_derived()`, `ysig_get_stats()`. A read is not a call of the
  sequence. It sees the state after the calls made before it.
- **Input time** `N`: after a reset, the reset's time (`ysig_flush()`
  leaves `N`); after an input call, the larger of `N` and that call's
  time.

#### The time of each call

| Call | Time |
|---|---|
| `ysig_feed(e)` | `e.t` |
| `ysig_frame(f)` | `f.onset_ns` |
| `ysig_settle(t)` | `t` |
| `ysig_arm(d, t)` | `t` |
| `ysig_reset(t)`, `ysig_reset_trial(t)` | `t` |
| `ysig_flush()` | `N` at its call |
| A state call in a group (below) | the group's time |
| Any other state call (`ysig_recenter()` too) | `N` at its call |

A `ysig_recenter()` outside a group acts at its call: its `t` stamps
the new value and the integrator's grid. It does not run input again.

#### Groups

A **gap** is a run of state calls with no input call or barrier between
them. Each gap is cut after each `ysig_arm()`: a **group** is the state
calls from the gap's start, or from the call after the gap's previous
arm, up to and including an arm. The group's time `τ` is its arm's `t`.
State calls after a gap's last arm are in no group.

Reason: a caller makes the calls of one moment with no input between
them, and the arm states that moment's time. The player makes a take's
sets, disarms and recenters, then the take's arm, all at the take's
time (format 3.12).

A group is **past** when `τ < N` at its arm's call, **present** when
`τ = N`, and **ahead** when `τ > N`.

#### Footprint

The footprint `F(c)` of a call is the set of nodes it can change:

| Call | Footprint |
|---|---|
| Feed | the union of `D(s)` over the sources s that take the event and do not drop it |
| Frame, settle | every node |
| `ysig_arm(d)`, `ysig_disarm(d)` | `D(d)` |
| `ysig_set(n)`, `ysig_set_data(n)` | `D(n)` |
| `ysig_recenter(r)` | `D(i)`, i the integrator of role r's adapter |
| A group | the union of its calls' footprints |

Two calls with disjoint footprints commute: in either order every node
ends with the same value, ring and state. Only the order of rows, hits
and derived events of different nodes, and the digest, change.

#### The reference sequence R

R is built call by call, in call order:

1. An input call, a barrier, a state call in no group, and a present
   group are added at the end of R.
2. A past group G is put into R as one block, its calls in call order,
   right after the last call c of R that must come before it:
   - c is a barrier; or
   - c is an input call, a state call or a group call whose time is at
     or before `τ` and whose footprint meets `F(G)`.

   Every call of R after that place has a time later than `τ` or a
   footprint disjoint from `F(G)`. The test is per call, so G can go
   between the calls of an earlier group's block. That is allowed and
   harmless: every call G passes shares no node with it or is later
   than `τ`, and calls that share no node commute.
3. An ahead group waits, with or without a window. It is added at the
   end of R right before the first later call, an input call or a state
   call, whose time is later than `τ` and whose footprint meets `F(G)`,
   or right before a barrier. For this test a state call's time is its
   let-in time ("Late input", "The let-in time of a state call"):
   `N(F(c))` at its call in no group or in a present or an ahead group,
   the group's `τ` in a past group, and `N` at its call for a plain
   disarm. An arm call's is the smaller of its `t` and `N`: a present arm
   lets in an earlier waiting group it meets (it is at `N`), a past arm
   only one earlier than its own time (in the example of "Arms ahead and
   an earlier arm" below, the arm at 40 ms does not let in the one
   waiting at 60 ms). An ahead arm lets in
   nothing at its call. It goes into R when its group goes in, and lets
   in then, at its `τ`. Reason: the ahead arm is not in R at its call.
   Letting a group in there would put that group's calls into R before
   input that must come before them: a waiting arm's set made at a later
   ahead arm's call, before input reached the waiting arm's time. An arm call lets in
   a waiting group it meets whose `τ` is at or before that time: at
   equal times rule 2 puts the earlier call first. A state call's
   letting in takes effect only when the call itself goes into R: a
   state call in an ahead group lets in nothing until that group goes
   in, so nothing in the group, its triggers included, is made before
   (sets, set_data, disarms, recenters and channel index sets alike). The calls of a past group go into R at the group's place
   (rule 2), at the group's `τ`. A waiting group that one of them lets
   in goes in right before that call, at the group's place, in its
   block; the group's own calls alone set that place. A waiting group
   that such a call let in at its call, at `N`, and that `τ` does not
   let in, goes back to waiting. Reason: a call lets in where it goes
   into R, and this keeps the waiting group in time
   order. At the call's position in call order the waiting group could
   follow input later than the past group's `τ`, and so pin that group.

   Waiting groups go in by `τ`, then call order. A group that never
   meets such a call is never made. A state call with a time before
   `τ`, or at `τ` and made before G's arm, goes before the group: a
   `ysig_set()` of its detect then applies to the waiting arm. A disarm cancels a waiting arm:
   - a `ysig_disarm(d)`, in a group or in no group, whose time is at or
     before `τ` cancels the waiting arms of d made before it. One whose
     time is later than `τ` goes after the arm, in time order (the arm
     goes in first, by the test above). The cancel is decided when the
     disarm goes into R: at its group's arm, at the end of its gap (the
     next input call or barrier), or, in a waiting group, when that group
     goes in. The final hits are the same either way;
   - a barrier cancels every waiting arm. The other calls of a waiting
     group go into R right before the barrier, without the arm.

   A canceled arm is not made and is counted in `arm_ahead_canceled`.
   The other calls of its group still go in by this rule, and their
   footprint for the test is the union of theirs alone. Reason: a
   disarm ends what the caller armed d for. A caller that leaves a state
   before the input reaches the time it armed that state's control at
   (the player arms at a mark's onset, which can be ahead of the poll)
   disarms the control on exit; without the cancel, the waiting arm
   would arm d later for a state that has ended. A barrier ends the
   trial the arm was for. Two arms with no disarm between them stay
   as above: both are made, by `τ`.
4. Input calls keep their call order in R. A barrier is never crossed.

Without a window an ahead group's set, set_data and recenter calls
cannot be taken back once made: they stay where made, and the arm waits
(counted in `arm_past_off`; with a window whose log did not keep one of
them, in `arm_past_full`). A disarm can wait: it takes effect at the end
of its gap (below), so in an ahead group it waits with the arm, with or
without a window. As many arms can wait as the graph has detects, 32 or more, so
every detect can be armed once ahead of the input. At most 64 group calls
wait. An arm with no room is made at once on the input known, counted in
`arm_past_full`.

A read in an open gap (`ysig_value_of()`, `ysig_value_at()`,
`ysig_detected()`, `ysig_derived()`, `ysig_get_stats()`) returns the
state after the gap's calls, made at `N` as a present group's are: its
sets applied, and the waiting groups they let in at `N` made. A disarm
takes effect at the gap's end (below), so its detect still reads as
armed. Reason: until an arm closes the gap, the gap is a present group
or no group, and R puts both at `N`. A read cannot know that an arm
follows, and to hold every state call back until its gap ends would
delay the sets that no arm follows. When an arm then makes the group
past or ahead, the run again changes the state, and a hit handed out
that R does not have is counted (`arm_hits_retracted`).

Equal times: a call at `τ` that must come before G (rule 2) does. So an
input at `τ`, a frame with onset `τ`, a settle at `τ`, and a group at
`τ` made before G come before G; a group at `τ` made after G comes
after it.

Which input restricts a group's place: only input whose footprint
meets the group's. Reason: other input commutes with the group, so
every node sees time order whichever side of the group it goes.

A late report: a report at or before `τ` from a
device that does not feed the group's nodes has a disjoint footprint.
The group passes it, so the input later than `τ` before it does not pin
the group.

##### Pinned

One case stays out of time order: an input with time at or
before `τ` whose footprint meets `F(G)`, made after an input later than
`τ` whose footprint meets `F(G)` (a late report from a second device on
a source or sum the group reads). Rule 2 puts G after the late report,
so after the later input too: G's nodes see that later input before G.
Input keeps call order, since a late report is late for every node, so
R cannot put the late report first. G is **pinned** when an input call
after the last barrier and before G's place in R has a time later than
`τ` and a footprint that meets `F(G)`. A state call cannot pin a group:
outside a group its time is `N` at its call, so after an input later
than `τ` it is later than `τ` too. A pinned group is counted in
`arm_past_pinned`, a fallback: the player's guard must see it. Before
the window's oldest checkpoint the graph keeps no input's footprint:
when an input there is later than `τ` (and no barrier is between), the
group counts as pinned whatever that input's footprint (frames older
than the log).

With the order by key of "Late input", no group is pinned: ruling 8's
clamp puts such a group after the feeds at the barrier's time, by key
(an input at the last barrier's time comes before a group whose `τ` is
before that time). A place before the window falls back as
`arm_past_far`. `arm_past_pinned` stays in the stats and reads 0.

##### Arms ahead and an earlier arm

An ahead arm waits for input past its
time, so a later arm with an earlier time goes before it in R. For
`ysig_arm(d, 60 ms)`, frames at 16 and 33 ms, a crossing at 41 ms, then
`ysig_arm(d, 40 ms)`: R is the two frames, the arm at 40 ms, the
crossing (a hit at 41 ms), and the arm at 60 ms before the first input
later than 60 ms. Reason: this is time order for the detect and every
node after it. An arm made at once ahead of its input would end the
earlier arm early (its hits between `N` and `τ` lost) and show users the
output's fall before the input up to `τ`.

#### What an arm does at its place in R

At its place, `ysig_arm(d, τ)`:

1. Meets d's hold up to `τ`: when d holds under its earlier arm and the
   hold's start plus its length is at or before `τ`, that is the earlier
   arm's hit, at start plus length. Any detect: on a view and at frame
   rate too. Reason: at its place in R, input later than `τ` that d reads
   exists (past: already; ahead: the call that places it), so input up
   to `τ` is in.
2. Arms d at `τ`: its test on its input's held value at that place, then
   the entry rule (`YSIG_DETECT_ENTRY`): arm, fresh or now, as
   documented. A sample earlier than `τ` that d takes after this is
   before the arm (no hit, no hold start; a failing value breaks a
   hold and makes d ready again, as any failing value does: for a
   fresh entry, it is the failure the arm waits for).
3. Changes d's output (a hit output): a fall to 0 at `τ` when a hit
   stood, then a rise to 1 at `τ` for an entry-now hit.

A present arm does the same (`τ = N`).

A disarm at its time (its group's, else `N` at its call) first meets
its detect's hold up to that time, as rule 1 of the arm, then ends the
arm. Reason: the exit that a hit causes disarms the control at the
hit's time; a hold that ended then is the hit that caused the exit, and
must stand. A disarm takes effect at the end of its gap: at its group's
arm, at the next input call, or at a barrier (in a waiting group, when
the group goes in). Until then the detect stays armed. Reason: its time
is known only then, and a graph with no window and one with a window
must agree (a disarm made at its call with `N` would meet a hold that
its group's earlier time does not).

#### A change at an arm reaches every node

A fall or a rise that an arm makes is a new value of the detect at `τ`.
Each goes through the graph as a sample's value does: every node in
`D(d)` other than d, in the graph's order, takes it as a new value of its
input at `τ`, as in a sample's pass. A delay, velocity, speed or lowpass
takes it as a sample at `τ` (two values at one time as for samples); a
custom op's `sample()` runs; a record writes a row; an emit emits; a
latch or peak gates on it; a detect tests it. A fall and a rise at one
arm are two passes, the fall first. A node that runs only at frames
takes the change at its next frame, as any sample's change. An
entry-now hit at a reset is the same.

Reason: an arm's change is input to the detect's users like any other.
Their rules for a value at a time then apply unchanged, and no node kind
needs a rule of its own: a detect on another detect's hit output, a
latch after a `delay(hit, 0)`, a velocity, speed, lowpass or custom op
all take the change.

#### Hits, rows and derived events

The queue holds R's hits in R's order. A hit the caller already had is
not queued again, except the hits of a past group's detect from `τ` on in
R: those are the new arm's, also when equal to one handed out. A hit
handed out that R's result does not have (matched by node, `t` and the
whole value) is counted:

- `arm_hits_superseded`: a hit later than `τ` of a detect that the
  group arms or disarms (its earlier arm's: a caller that ends that arm
  at `τ` took none of its later hits);
- `arm_hits_retracted`: any other, another detect's at any time too (the
  caller may have taken it with the hit it acted on).

`on_row` and `ysig_derived()` get R's rows and events once. When they
get them depends on the desc:

- **At once** (the default; always with no window): at the call that
  makes them. When a past group changes ones already handed out, in any
  column, the arm is counted in `arm_rows_stale` or `arm_derived_stale`.
  They are not handed out again.
- **Final only** (`desc.rows_final`, `desc.derived_final`, each with a
  window): a row or a derived event is held until it is final, then
  handed out, in R's order per node; the order across nodes of calls
  with disjoint footprints is unspecified. It is final when the call that made it is
  older than the oldest call the window can still run again: the
  oldest checkpoint's, or the log's oldest after the logs ran full. A
  later past group can then not change it: its place would be before
  the window, so it falls back (`arm_past_far`, `arm_past_full`). A
  barrier makes everything before it final, and `ysig_flush()` (a
  barrier that resets nothing) does the same between trials or at the
  end of a session. Final derived events go to the 64-event queue as it
  has room; the rest wait in the held buffer, final, and each
  `ysig_derived()` call refills the queue, so a caller that drains until
  0 loses none (a barrier can make hundreds final at once). Reason: no
  more arena than the held buffer; the queue's 64 stay the limit between
  drains, as for events made at once. In this mode `arm_rows_stale` (or
  `arm_derived_stale`) cannot occur, and every row (or event) handed
  out is R's. Latency: up to `catchup_frames` frames, as the oldest
  checkpoint is that many frames old (with the logs full, less). The
  held rows take arena room: `catchup_rows` rows (a desc field;
  default 4 × `catchup_calls`). When it is full, the oldest held row is
  handed out at once and the window drops the checkpoints older than
  its call, so the row is final (a shorter window, still exact). An arm
  whose place a dropped checkpoint held falls back as after any log
  that ran full (`arm_past_full`, not `arm_past_far`). Reason:
 the cause is the buffer's size, a knob, not the
  window's length.

#### Counts and fallbacks

| Count | When |
|---|---|
| `arm_caught_up` | a past group placed before calls already made (the window runs them again) |
| `arm_past_pinned` | a past group pinned (above); placed by rule 2 |
| `arm_past_far` | a past group whose place is before the window's oldest checkpoint: its calls are made at their call positions, the arm as described above (input later than `τ` already seen) |
| `arm_past_full` | the same after the window's logs ran full |
| `arm_past_off` | the same with no window (an oracle's graph counts this; it is not compared) |
| `arm_ahead_canceled` | a waiting arm canceled by a disarm or a barrier (rule 3); not a fallback |
| `arm_hits_superseded`, `arm_hits_retracted` | above |
| `arm_rows_stale`, `arm_derived_stale` | above; never in final-only mode |
| `arm_reentry`, `call_reentry` | a call from a callback during another call: refused, not in R |
| `arm_unverified` | an arm whose group is outside the exact shapes (below); R is made as usual |

A fallback is not R's result. The player's guard must stop on
`arm_past_pinned`, `arm_past_far`, `arm_past_full`, `arm_hits_retracted`,
`arm_rows_stale` and `arm_derived_stale` (with a window, `arm_past_off`
does not occur).

#### Exactness

R's result is defined for every call sequence. The header gives R's
result for an arm exactly when the arm's group G meets the conditions
below (the shapes the independent oracle covers). When G does not meet
them, the header counts the arm once in `arm_unverified` and makes R as
usual. A count means "not verified", not "wrong".

Terms:

- `τ` is G's time and `F(G)` its footprint.
- `F_a(G)` is the footprint of G's arm and its disarms. For a canceled
  arm, it is the footprint of the disarms only.
- `N(G)` is the latest input time in R before G's place, after the last
  barrier. A reset and a trial reset set it to their `t`; a flush keeps
  it. Only an input whose footprint meets `F(G)` counts (a
  frame or a settle meets every footprint; ruling 4 below).
- `L(G)` is the first call after G in R that lets G in and whose
  footprint meets `F(G)`: an input later than `τ`, a frame or a settle at
  `τ`, or a `ysig_disarm_at` with `t` at or after `τ` (ruling 5).

G is exact when all of these are true:

1. G is not inside another group's block: no other group has calls both
   before and after G in R.
2. `N(G) ≥ τ`. Or, when G waits at its place (`N(G) < τ`), all of these:
   - (a) `L(G)` is in R, it meets `F_a(G)`, and no barrier is between G
     and `L(G)`.
   - (b) Between G and `L(G)`, no state call of another group, or of no
     group, meets `F(G)`. The exception is the arm or a disarm of a group
     H that holds its arm and disarms only (no set, set_data or
     recenter), that is later than G by (`τ`, call order), that waits at
     its place too, and whose own L is `L(G)`: `L(G)` lets H in, and no
     input between H and `L(G)` does. Reason: R makes H's disarms and arm
     at `L(G)`, after G, as a graph with no window does in call order. An
     input between them that let H in would make H before G there. The
     player makes this shape when a state exits at
     the time its control was armed for (the arm, then the exit's
     disarm, at one time). The exception also needs G's arm to go into
     R before H's calls. At `L(G)`, the groups at G's `τ` that wait for
     `L(G)` go in by call order. Each arm lets in, right before itself,
     the waiting groups at its time that are earlier by call order and
     meet it, and right after itself, every waiting group at its time
     that meets it (rule 3). So a group K at `τ`, made before G,
     whose arm meets H, directly or through a chain of such arms, lets
     H in before G. When H disarms G's detect, R then cancels G's arm
     (K arms the detect that H disarms). The header orders up to 32 groups at one `τ` for one
     `L(G)`; with more, it counts G. Groups at an earlier time go in
     before G whatever they let in, and their arms let in no group at
     G's `τ`.
     A `ysig_disarm_at(d, t)` with `t` at or after `τ` is not counted
     here, whichever control it disarms: it lets G in right before
     itself, so a graph with no window makes G there, as R has it, and
     every call after it comes after G in both.
   - (c) When a disarm or a barrier canceled G's arm, G has no disarm.
     This one holds for any `N(G)` too: when a disarm or a barrier
     canceled G's arm and G has a disarm, G is not exact unless
     `N(G) = τ`. Reason: a graph with no window makes the remaining
     disarm when the group goes in, where `N` is past `τ`; the header
     acts at `τ`.
3. When G waits at its place (`N(G) < τ`): while G's arm is its detect's
   newest arm in R, no input whose footprint meets `F(G)` and whose time
   is earlier than `τ` goes into R after G (a late report). A group with
   `N(G) ≥ τ` is exact by condition 2 whatever comes after it: input up
   to `τ` was in before it, so a later report earlier than `τ` is late
   for every node, as for any call (a slow device's late sample after an
   arm at a frame's onset). An input at `τ` is not a late report: a feed
   at `τ` goes before G by key; a frame or a settle at `τ` goes by
   call order. With a window this condition does not fire: a report
   earlier than `τ` goes before G by key, to its place. It applies only
   where a report cannot be placed (no window, a place before the
   window, or the log full); those cases count `late_off`, `late_far` or
   `late_full`.

4. No disarm of another group, or of no group, at a time other than
   `τ`, lies in the gap that G's arm closes with no window: between G's
   arm and the last input, barrier, arm or `ysig_disarm_at` before it in
   R (ruling 1 below). Reason: with no window that disarm
   joins G's gap and takes G's time (a disarm in no group, then G's
   calls; or a present group's disarm, then the group its arm lets in
   right before itself). A disarm in that gap at G's own `τ` is not
   counted: taking G's time does not move it (`ysig__c4()` skips it).
   The condition covers disarms only: a test of every state call there
   flagged more cases and found no other wrong one.

Condition 1 includes a group let in inside an open gap that an arm then
closes: what a state call of the gap, or the arm itself, lets in goes
after the gap's earlier calls and before the arm, inside that group's
block.

##### When the header tests

- At G's going-in: conditions 1 and 2. When `L(G)` is not in R yet, the
  header counts G then. This covers reads made while G waits. `N(G)` is
  read in R's key order (ruling 4): an input of another device later
  than `τ`, made before `L(G)`, goes after G and does not make `N(G)`
  reach `τ`, so 2 (a) is tested.
- At G's going-in as a late call (a waiting group whose key is smaller
  than a meeting call already in R): 2 (b) again at G's place, over the
  calls G goes before, since `L(G)` comes after them (for example a
  present group's set made while G waited, at an `N(F(c))` that did not
  let G in). The 2 (b) exception is not ordered there: such a call
  counts G. With no window the header cannot place G and counts
  `late_off`; it counts G by 2 (b) too, unless `N(G)` is `τ`. A past
  group's call is never among them: one that meets G with a greater key
  lets G in at its `τ`, so G goes in at that group's place, right before
  the call, and is tested there; `L(G)` is not an input then, and 2 (a)
  counts G (for example a past group's set at 54.187 ms, G waiting at
  49.937 ms).
- At each later past group's place between G and `L(G)`: condition 2 (b)
  again, over every call between them, since a later group can be the
  link of a chain that lets an earlier H in before G.
- At each late call ("Late input") that takes a place between G and
  `L(G)`: a state call that meets `F(G)` retests 2 (b), except a
  `ysig_disarm_at` with `t` at or after `τ` (it lets G in before itself):
  that one becomes G's `L` (ruling 5), 2 (a) and 2 (b) again with it, so
  a later call placed after it is outside G's span (for example a late
  report after the trial's end). An input later than `τ` that meets
  `F(G)` becomes G's `L` and retests 2 (a) and 2 (b). In the retest with
  the `ysig_disarm_at` as `L`, 2 (b)'s exception holds as at G's
  going-in: a group H between G and the `ysig_disarm_at` that it lets in
  too, after G, is not counted (for example an until's arm at `τ`, the
  next until's arm of the same control at `τ`, then the state's
  `ysig_disarm_at` at `τ`); one that meets an exception group there
  retests 2 (b) with R's order at `L`. With an input as the new `L` the
  exception holds the same way, since 2 (b) is one condition: a group H
  between G and the input, that the input lets in too and no input
  between H and it does, is not counted. R's order at the new `L` reads
  every group that `L` lets in, so the header gives each of them the new
  `L` before it retests any; else a group K made before G but retested
  after it would be left out of G's order, and G would go uncounted.
- Condition 3 (a late report of an arm in R): met by the placement code.
  A late report goes to its place by key and the window runs again, or
  it falls back counted (`late_off`, `late_far`, `late_full`).
- Condition 4: at G's place (a past group), at the trigger that lets G
  in, or at G's arm at the end of R. At the place, a group that the past
  arm lets into its block is tested there too; a disarm at G's own `τ`
  is skipped there as in `ysig__c4()`. Where the log does not hold G's
  gap (its calls left with the oldest checkpoint, or the logs ran full
  and keep nothing until the next frame), the header keeps the key times
  of the disarms it lost since the last barrier. When one of them can
  lie between the gap's end found in the log (or the barrier) and G's
  key, G is counted: the header cannot read the gap. (For example the
  64-call log ran full at call 54; a disarm in no group at 27.458 ms,
  device 1 at 31.561 ms, then a group's arm at 30.561 ms that a settle
  let in. By key the input is after the arm, so the disarm is in its
  gap.) Cost: 0.3 % to 1.1 % more counts in right cases
  ([Exactness: the cost of condition 4](#exactness-the-cost-of-condition-4)).
- At each late disarm whose place is in the gap a group's arm closes in
  R (back to the last input, barrier, arm or `ysig_disarm_at`):
  condition 4 for that group (ruling 5).
- At a cancel by key of an arm already in R (a disarm with a smaller key
  than the arm's group): condition 2 (c) for that group, at the
  disarm's call.
- At a cancel by key that takes an arm out of R: condition 4 again for
  the group whose arm comes next after it in R. That group's gap then
  reaches back past the removed arm, so it can hold a disarm the arm
  bounded. (For example G0 = [disarm d, arm d at 2.193], then a past
  group G3 = [arm e at 2.934]; a late `ysig_disarm_at(d, 0.000)` cancels
  G0's arm, and G0's disarm at 2.193 is then in G3's gap.)
- At the arm call of a group J that waits (with a window): a waiting
  group H with the smaller key whose footprint J's sets, set_data or
  recenters meet is counted, and J is counted when a waiting H with the
  greater key has such calls that meet J. A graph with no window, given
  R, makes those calls at once, so it cannot give R's order if R lets
  the two in that way. The test is conservative: at J's arm the header
  cannot know which goes in first. It compares keys: before the last
  barrier, call order (ruling 8).

##### Pending groups

No group is pending. A pending group would be one that R makes at its
place while `L(G)` is not in R yet. The classes go by footprint ("Late
input", "The key of a call"): a group whose footprint has no input at or
after `τ` is ahead and waits (rule 3), and a group with such an input is
past or present, with that input or a later one as its `L`.

The case is two hands, each a device. The player arms both hands'
controls at the time of a hit that a sample of the first hand found.
The second hand's sample at that time is not fed yet, so the second
hand's control has no input at `τ` in its footprint: its group waits,
and the second hand's next sample or the next frame lets it in, exact.

##### Condition 2 (c) at a barrier

Condition 2 (c) counts this case: a barrier (a flush) lets in a canceled group whose disarm completes a hold at a `τ` later than
any input. The hit is handed out at a time that no input has reached.
That cannot be exact: the disarm meets the hold up to `τ` as if input up
to `τ` were in, and none is. An input earlier than `τ` that fails the
test, made after the barrier, would have broken the hold in time order.

#### Late input

The header places a late input at its time, as it places a past arm,
and the window bounds the lateness that it can absorb. The player also
waits for complete input (docs/player.md, the input horizon); these
rules apply to any input that a caller hands over late.

Reason: kept in call order, a report that comes after a call with a
later time stays after that call in R. A past arm at the time of a hit
then goes after the late report, so later input reaches the arm's nodes
before it (pinned), or a waiting group sees a late report after its
place (condition 3). The options and the measurement that decided are in
[Decisions: arms in the past and late input](#decisions-arms-in-the-past-and-late-input).

##### The key of a call

- **Input time of a footprint** `N(F)`: the latest time of an input in
  R whose footprint meets `F`, since the last barrier (a frame or a
  settle meets every footprint). After a reset, the reset's `t`, for
  every `F`. A flush changes no `N(F)`: it resets nothing. `N`, the
  input time of every node, is `N(all)`.
- **Classes, per footprint.** A group G is past when `N(F(G))` is later
  than `τ` at its arm's call, present when it equals `τ`, and ahead when
  it is earlier. Classes by `N` would make G past on input of another
  device that does not meet G, although nothing G reads has reached `τ`
  (the two hands of "Pending groups"). By footprint such a group is
  ahead and waits (rule 3).
- **The time of a call**, for the order below: an input's time (a feed's
  `e.t`, a frame's onset, a settle's `t`); a group's `τ` for each of its
  calls; `ysig_disarm_at()`'s `t` (below); a plain `ysig_disarm()`
  outside a group, `N` at its call ("The cancel, by key"); and
  for any other state call outside a group, `N(F(c))` at its call. A
  barrier's: as in "The time of each call".
- **The key of a call**: (its time, its class, its call order). Classes,
  first to last at one time: a feed; then a frame, a settle, a state call
  or a group, by call order. Reason: a feed at a time carries the input
  at that time, which every other call at that time reads. A frame, a
  settle and a state call at one time are the caller's own moments, in
  the caller's order. The player ends a state at a frame's onset and
  arms the next state there before it makes the frame, and the frame
  must see them (ruling 5). A group's calls share one key, its arm's
  call order (as rule 3 orders groups at one time), and stay one block
  in their own call order.
- **Late call**: a call c such that R already holds a call whose
  footprint meets c's and whose key is greater than c's. Since c is the
  newest call, that means a later time, or the same time with c a feed
  and the other call not a feed. Lateness is the largest such
  difference in time. A call that is not late goes at the end of R. A
  late call is an input (the case this subsection is for), a
  `ysig_disarm_at()` with an earlier `t`, a state call outside a group
  whose `N(F(c))` is earlier than a meeting call already in R, or a
  group whose key is smaller than a meeting call already in R (a
  present group after a `ysig_disarm_at()` with a later `t`, or after
  groups that a `ysig_disarm_at()`, a frame or a settle let in).

##### R as an order by key

This order replaces rules 2 and 4 of "The reference sequence R". R
holds the calls
since the last barrier (a raw mouse's count from before it is not in R;
it goes into its integrators, "Per device"). Of two calls whose footprints meet, the one with
the smaller key comes first. Calls whose footprints do not meet can be in
either order: they commute, so R is defined up to that freedom. The
order is acyclic: it is the order by key, restricted to pairs that meet.
Which calls R holds is decided by rule 3: a waiting group's arm is in R
once something lets it in, and a canceled arm never is.

Rule 3's let-in, in this order: a call that lets a waiting group W
in also lets in, right before W, every waiting group whose footprint
meets W's and whose key is smaller, and so on for those, transitively.
So the groups a call lets in go in by key. For example W7 = [arm d1 at
10] and W8 = [set k2, arm d2 at 10], made later, k2 reading d1, both
ahead; dev2@12 meets W8 only. dev2@12 lets in W8 and, before it, W7
(they meet, and W7's key is smaller); W7 alone would wait for dev1@13. A report of dev1 at or before 10 that comes
later is a late input: it goes before W7, and the window runs again.
The key is the one of ruling 2 extended: two groups whose times are
before the last barrier both key at the barrier's time, and call order
decides between them. The same key orders every other pick among
waiting groups: the groups one call lets in, those a past group's block
lets in, a present group's ties (reading (b) of "The let-in time of a
state call"), and the calls of the groups a barrier cancels. Two groups
before the last barrier go in by call order, not by raw `τ`. By raw `τ`
the group made later can go first: with footprints that do not meet,
the hits come in the other order, and at a barrier the set of the group
made later loses.

##### The let-in time of a state call

Rule 3's let-in time for a state call (ruling 7): a state call of a
present or an ahead group lets in at `N(F(c))` at its call; a state
call of a past group at the group's `τ`; a state call in no group at
`N(F(c))`; a plain disarm at `N`, in a group or in no group. `N` is the
newest input of
every node, so a group that holds a plain disarm can let a waiting group
in before the input of that group's own device is complete. A later
report of that device can then void a hit already handed out
(`late_hits_voided`, with `arm_unverified`; a guard stop): for example
[disarm d, arm e at 24] with d's device at 10, then its report at 15. A
caller that knows the time uses `ysig_disarm_at()`; the player does. The
readings:

- (a) The calls of an open gap let in at their call until an arm closes
  the gap. When the arm makes a past group, its calls let in at `τ` and
  the window runs again to correct them: a waiting group that `τ` lets
  in goes in right before the call, and one that a call let in at its
  call and `τ` does not goes back to waiting. With no window the gap's
  calls are made already: a group that `τ` lets in is made after them, a
  late call (`late_off`).
- (b) A let-in by a group's state call is inclusive by key: it lets in
  a waiting group whose `τ'` equals the let-in time `t` when that group's
  key is smaller. When `t` is earlier than the group's `τ` (a present or
  an ahead group's call at `N(F(c))`), that is every waiting group at
  `t`; when `t` is the group's `τ` (a past group), only one whose arm
  call is earlier. A state call in no group lets in strictly, as an
  input does. A call of an open gap does not know yet which it is: it
  lets in strictly at its call, and the header notes the waiting groups
  at its `t` that it meets. When an arm makes the gap a present group,
  those go in right before the call: the window runs again from the
  gap's start; with no window they are made after the arm, late calls
  (`late_off`).
- (c) With no window, a group made where R does not have it yet counts
  `late_off`.

Reason: `N(F(c))` never lets a group in on input that is not complete.
The group's `τ` for every class does: a waiting group goes in on input
of another device before the input of its own device is complete, and
a later report of that device voids a hit already handed out
(`late_hits_voided`, a guard stop). The two readings do not differ in
whether a graph with a window and one without agree: with no window
both count `late_off`; with a window both are exact after a run again.
The deciding case: d's arm at 19 waits (d's device's last report is at
10); a present group [set d's level, arm e at 24] follows; then d's
device reports 15 with a value that makes d's test false. At the
group's `τ` the set lets d in at 24, and its hit at 19 is handed out,
then voided by the report at 15. At `N(F(c))` = 10 the set lets nothing
in: d still waits, and nothing is voided. d's device's
report at 26 lets d in, by key before the set already made: a run again
with a window, `late_off` with none.

A late call goes before every call of R that it must precede and after
every call it must follow. When a call X already in R must follow the
late call but sits before a call Y the late call must follow, X moves
after the late call, and so do the calls that must follow X, by the
same rule.

##### At one time

- A feed at a time at or before `τ` comes before G, whatever its call
  order: G's arm tests the held value at `τ`, and a report at `τ` is
  part of it. A frame or a settle at `τ` goes by call order: one made
  before G's arm comes before G; one made after comes after G and lets G
  in right before itself when G waits.
- A feed at a frame's onset comes before the frame, whatever its call
  order: the frame's pass reads input at or before its onset. A feed
  at the onset fed after the frame call is late; the window runs again
  for the frame.
- A settle at `t` comes after the feeds at `t`. Among the frames,
  settles, state calls and groups at `t`, call order decides.

##### State calls

A state call outside a group goes into R by the same order, at its
time. Most are at R's end: `N(F(c))` is the time of the newest input
that meets c. One that a call already in R must follow (a group made at
a later `τ` that it meets) is a late call: it goes before that group, and the window runs
again. With no window it stays at R's end (counted, `late_off`).
A late state call in an open gap (one that no arm, input, barrier or
`ysig_disarm_at` has ended yet) takes its place by key when the gap
ends: with its group's time when an arm closes the gap, else at its own
time. Until then a read sees it at R's end, made at its call, as "A read
in an open gap" says. A hit handed out that its placement voids is
decided and counted at the gap's end (`arm_hits_superseded` or
`arm_hits_retracted`, the split for a late state call); with no window
the call stays where made (`late_off`). A barrier ends a gap, so a gap
that the caller leaves open is decided at the trial's flush at the
latest.

##### `ysig_disarm_at()`

`ysig_disarm_at(g, d, t)` is a disarm with the caller's time. It is
a state call of time `t`. It ends d's arm at `t`: an arm of d at or
before `t` goes into R before it, made, and is then ended (its hold met
by `t` is that arm's hit, as for any disarm); an arm of d with a `τ`
later than `t` is canceled (below). So a disarm at a state's exit time
never cancels what R gives at or before that time.

`ysig_disarm_at(d, t)` lets in, right before itself, every waiting group
whose footprint meets `D(d)` and whose `τ` is at or before `t` (inclusive,
as an arm call), by key; an arm of d among them is made, then ended
at `t`. Reason: the sentence above says an arm at or before `t` is made
and then ended, but rule 3's strict "earlier than" left a group at
`τ = t` waiting. The header does this with a window and without one.

A frame or a settle at `t` lets in, right before itself, every waiting
group whose `τ` is at or before `t` (inclusive, as an arm call), by
key, with the closure of "R as an order by key" (ruling 5). Reason: such
a group has the smaller key; left waiting, it would go in later, before
a frame already drawn.

##### The cancel, by key

This replaces rule 3's "at or before `τ`" for a disarm's cancel. A
disarm of d, plain or with a time, cancels an arm of d made before it
(in call order) exactly when the disarm's key is smaller than the key of
the arm's group: the disarm then comes first in R, and the arm comes
after it, not made. That holds whether the arm still waits, or a call
already let it in (the closure of "R as an order by key", or a past
group's place): in R it goes after the disarm all the same, so it is
canceled there too, and a run again takes it out (for example W7 and
W8 of "R as an order by key" let in by the closure, then
`ysig_disarm_at(d1, 8)` cancels W7's arm at 10). An arm whose group key
is smaller than the disarm's is made first and then ended. At one time
the call order decides, and the disarm, made later, is the greater key:
an arm at `τ` and a disarm at `τ` give the arm, then its end (for
example dev1 at 100, dev2's last report at 95, `ysig_arm(C2, 100)` with entry now, then a
plain `ysig_disarm(C2)` at `N` = 100: the entry-now hit at 100 stands).
For a plain disarm at `N` this reads: it cancels an arm with `τ` later
than `N`, and makes and ends one at or before `N`.

A disarm also ends an arm of d made after it (in call order) whose key
is smaller than the disarm's: in R that arm comes before the
disarm, so it is made and then ended there, as an arm made before it
would be. For example `ysig_disarm_at(d, 100)`, then `ysig_arm(d, 95)`:
R makes the arm at 95 and ends it at 100. The general rule: in R a
disarm of d ends every arm of d with a smaller key and cancels every arm
of d with a greater key that was made before it; an arm made after it
with a greater key is untouched. So a caller must not arm a state's
control at a time earlier than the time it disarmed the ended state's
control at: the player asserts that (`v2_arm_exit()`), since its next
state's arms are at the exit time or later.

A disarm at exactly a waiting arm's `τ`: with a window, the arm goes in
later (when its group is let in), and the disarm, by key, moves after
it, with a run again. With no window the header cannot move a made
disarm: it counts `late_off`, so a graph with no window is not the
reference for that shape (the oracle's spec cases are). The same holds
for a plain disarm at `N` when the arm at `N` still waits.

A past group's disarm also cancels a later arm of the same detect that
is already in R, when the disarm's key is smaller (its group's `τ`
before the arm's), not only arms that still wait.

A plain `ysig_disarm()` has the time `N` at its call (the input time of
every node), not `N(F(c))`. So a caller that passes no time never
cancels an arm that R makes by `N`. With `N(F(c))` it could: two hands,
C2 armed at 100, the second hand's last report at 95 and the first hand's at 100 or
later, then the state ends; a disarm at 95 would cancel C2's entry-now
hit at 100, and one at `N` (100 or later) makes C2 and ends it.
`ysig_disarm_at()` is for callers that know the time. Keyed at `N`, the
disarm fits the order by key as any state call (the arm at `τ`, then
its end, above).

A plain disarm at `N` also makes later reports of a lagging device
late: its key is `N`, and a report with a time before `N` that meets the
detect, fed after it, must precede it. The window runs again for such a
report, and the report reaches the detect before the disarm. An oracle
run counted 199 such inputs in 180 of 6,000 cases. Not measured: the
estimate is about 120 us a disarm with two 1 kHz devices and 10 ms of
lag. The player uses `ysig_disarm_at(exit time)`, which is not later
than the reports it has, so this does not touch it. Such a report also
opens the disarm's gap again in R when the disarm is in no group. The
header counts that once, in `late_unverified`, at the next `ysig_arm()`,
and only when R has no input between the disarm and that arm
([A plain disarm after a frame](#a-plain-disarm-after-a-frame)).

The player ends a state with `ysig_disarm_at(exit time)` for each of the
state's controls, made or waiting. A disarm at the exit time comes
before the next state's arms at that time by call order, so it does not
end the next state's arm of the same control.

##### Frames and settles

A frame goes into R at its onset, by
key, and a settle at its `t`. A frame's pass reads every node as of its
place in R: the inputs at or before its onset, and no later one (views:
input up to the earlier of the onset and the poll). In the player a
frame made in time is at R's end: the player feeds the reports up to a
frame's onset before the frame call (`v2_feed()`). A report later than the onset that a caller feeds before the frame
call goes after the frame in R, and the window runs again for the frame.
A frame made after state calls or groups at its onset comes after them
in R (ruling 5).

What the display already used: the bound channels that `ysig_frame()`
wrote at the frame's call, from R as it was then. A late call placed
before an earlier frame changes what R gives at that frame. That frame
was drawn; its channels are not drawn again. The header counts each such
frame once in `late_frames`, not a fallback: the difference is the
input's lateness, which R makes visible, not an error. After every call
the bound channels hold R's values for the newest frame in R (a run
again writes them again).

##### Per device

A sample older than its device's last sample is dropped and counted
(`dropped_order`): per device, time order is
the device's own, and a report that goes back is a device or driver
fault. The one exception is a raw mouse's counts, which are never
dropped: a count with an earlier stamp than one of its own device
already in R is a late input, placed by its stamp like any other. For
every other source, a sample is never late against its own device.

A raw mouse's count stamped before the last barrier is not in R either, but
it is not dropped: the header adds it to each counts integrator (an
integrate node with a raw mouse source as its input 0) of each source
that takes it, with no run again, and counts it in `late_barrier`. With
no integrator bounds, a sum does not depend on the order of its terms,
so the integrator's sum is the sum of every count of the device. With
bounds, the clamped sum depends on the order: the header clamps such a
count at the time it adds it, against the sum at that time, not at the
place its stamp gives it in R. Every other input before the last barrier
is dropped. Exactly:

- The count goes into the integrator's sum and position (clamped to the
  integrator's bounds at the time it is added), not into its ring, and no
  node after the integrator runs: they take the new sum at the device's
  next count. No hit, row or derived event comes from it.
- With a window, the count goes into every checkpoint image too (each is
  after the last barrier), so a run again from any image keeps it. A batch
  (`ysig_feed_n()`) does the same; such a count writes no log, so the
  batch's fit bound holds unchanged.
- A counts integrator whose reset or recenter has a key in R later than
  the count's stamp does not take it: the count is before that sum's
  origin. A reset's key is its time. A recenter's key is
  max(N(F(c)), the last barrier's time) (ruling 2 extended), or its
  group's tau raised to the last barrier, not the time the caller
  passes. Every recenter after the last barrier has a key later than
  the count's stamp, so the integrator does not take the count, whether
  or not a barrier falls between the recenter and the count. A recenter
  in a past group gets its new key when the window runs again. `ysig_reset_trial()` keeps an adapter's integrator (D19),
  so the adapter's integrator takes a count from before the trial's
  barrier; `ysig_reset()` does not.
- `stats.fed` does not count it (it is not one of R's calls).

The nodes after the integrator lag. Until the device's next count, they
keep the sum without the late count, and their rings keep that sample
for the rest of the barrier segment. A graph with no window, given R,
gets the count at the segment's start. When a count of the same device
came after the barrier and before the late count, that count carries
the new sum on there, but not in the header. So the two differ after
the late count, in those nodes and in what they drive (a speed or a
detect, say). `late_barrier` counts the case.

A recenter's key, not the time the caller passes, is its origin for
this test. For example: counts at 10 and 20 ms, `ysig_recenter()`
passed 12 ms (key 20 ms), a late count at 15 ms, a count at 45 ms. R
puts the late count before the recenter, which erases it: x = 1, with
or without a flush or a `ysig_reset_trial(30 ms)` after the recenter.
With the time passed as the origin, the barrier case kept the count
(x = 2). A run again from an image that took a count before the barrier
and then replays a recenter gives the same calls in time order, so it
does not erase a count that the live state kept.

##### The batch

`ysig_feed_n(g, events, n)` is
`ysig_feed()` of each event in array order, with the window run again
once at the end, from the checkpoint at or before the earliest place the
batch needed, instead of once a late event. Per-device order
(`dropped_order`) and equal-time call order are the array's order. A late
event fed alone with `ysig_feed()` runs the window again at once.

The run again comes earlier, before the next event of the batch, in
three cases. Each is a point where per-event feeding has done its run
again and the batch would otherwise lose or merge it:

- The next event could end the window: a log has less room than one
  event can use (one call; one history write per source; per scheduled
  node two ring writes and one hit, derived event or row). Without this,
  a batch whose later events fill the logs loses the checkpoint of its
  run again and counts `late_full`, where per-event feeding does not.
  Why the bound holds: a source's schedule runs once a feed, and each
  node in it once. A detect makes at most one hit an evaluation (with a
  hold it returns before the crossing test, and with hold 0 there is no
  held hit to complete). A delay writes the one new sample to its ring and
  reads one entry; it does not release a queue. Only ring and history
  writes take undo entries; other op state is in the checkpoint's image.
  A build with `YSIG_DEBUG_FEED_BOUND` defined (the fuzz target sets it)
  counts each log's use in each such feed of a batch and aborts if a
  feed uses more than its bound.
- The next event could let in a waiting group (a waiting arm before the
  event's time), or a gap is open. Such an event can run the window
  again itself, so its log use has no bound.
- The pending run again is for late state calls only (an open gap's,
  placed at the batch's first input). Merged with a late event's run
  again, the hits it voids would count as `late_hits_voided`; fed alone,
  they count as superseded or retracted.

What batching changes. Values, rings, bound channels and the hits that
stand are those of the same events fed one call each; only the reads
between them are not possible. Rows and derived events are those of
per-event feeding only when they are final-only (`rows_final`,
`derived_final`). At once, per-event feeding hands out rows and derived
events between a batch's events, and a later event can change them; a
batch does not hand them out there. So `arm_rows_stale`,
`arm_derived_stale` and the at-once lists of rows and derived events are
lower or equal batched. For that reason the oracle's check of batches
([The batch against per-event feeding](#the-batch-against-per-event-feeding)) does not compare at-once rows and derived events. Some counts are lower: fed one
by one, a report's run again can void a hit or change a drawn frame that
the next report's run again restores. The batch does not see that
short-lived state, so `late_hits_voided` and `late_frames` are lower or
equal, and so are the hits handed out (fed one by one, the restored hit
is handed out again). A batch never falls back where
per-event feeding does not (`late_full` 0 in that check). The sum of
the voided-hit counts (`late_hits_voided`, `arm_hits_superseded`,
`arm_hits_retracted`) is lower or equal, but one of them can be higher: a
hit that per-event feeding voids as late and makes again before the
caller drains it, and that a later arm or disarm then voids, counts in
`late_hits_voided` fed one by one and in `arm_hits_superseded` batched
(1 case in 6,000 of that check).

The player feeds a poll's reports with one `ysig_feed_n()`, drains the
hits, and takes the exits by time (format 3.11 rule 4).
[The batch against per-event feeding](#the-batch-against-per-event-feeding)
gives the check of the claims above.

##### What the header does with a late call

**What the header does.** With a window, a late call whose place is in
the window goes into the log at its place, the calls that move (above)
move, and the window runs again from the newest checkpoint at or before
the earliest place that changed. Hits, rows and derived events follow
"Hits, rows and derived events": a hit handed out that R does not have
is counted (`arm_hits_superseded` for a hit later than the late call's
time of a detect whose input it changed, else `arm_hits_retracted`), and
so is a row or an event changed in at-once mode (`arm_rows_stale`,
`arm_derived_stale`).

##### When R cannot be met

The counts when R cannot be met:

| Count | When | What the header does | Guard |
|---|---|---|---|
| `late_far` | a late call's place is before the window's oldest checkpoint | makes it at the end of R | stops |
| `late_full` | the window's logs ran full, or the batch did not fit | the same | stops |
| `late_barrier` | an input's time is before the last barrier's time | drops it: in R too it is not there, the trial it belongs to ended. A raw mouse's count is the exception: it goes into each counts integrator of its source, with no run again (below, "Per device") | does not stop |
| `late_off` | no window (a zeroed desc) | makes it at the end of R; an oracle's graph counts this, not compared | n/a |
| `late_frames` | a frame already made whose bound channels R gives otherwise | nothing: the frame was drawn | does not stop |
| `late_hits_voided` | a hit handed out that a late input's run again does not give (below) | nothing more: the caller had the hit | stops |

A hit handed out that a late input voids counts in `late_hits_voided`,
whatever its time, and the guard stops on it. Reason:
`arm_hits_superseded` covers a hit of an arm the caller itself ended or
replaced, which is harmless; a late input voids a hit with no caller
action, and the player takes hits at once to drive exits, so the trial
can hold an exit that R does not have. A late input is a feed, a frame or
a settle. A late state call (a disarm, `ysig_disarm_at()`, a set, a
recenter, a group let in late) keeps the split into
`arm_hits_superseded` and `arm_hits_retracted`. When one run again holds
both kinds, all of its voided hits count in `late_hits_voided`.

`late_frames` goes in the data: a trial's count is a column of
trials.csv, and the session's total is in session.json.

##### Holding hits and derived events

A caller that waits for complete input (the player, docs/player.md)
holds hits and derived events until their time is complete.

`ysig_detected_to(g, out, cap, t)` hands out, in R's order among
them, at most `cap` queued hits whose time is at or before `t`, and
returns their number. The queued hits later than `t` stay queued and are
not handed out. A queued hit is the caller's only once handed out: a run
again that does not give a queued hit removes it, with no count; a run
again that gives it again leaves it queued once; `arm_hits_superseded`,
`arm_hits_retracted` and `late_hits_voided` count only hits handed out.
`ysig_detected()` is `ysig_detected_to()` with no limit. Across calls
with a rising `t`, a hit held by an earlier call comes out after hits
that R has after it. Within one call, two hits come out in R's order
when R fixes their order: the calls that found them meet (always for
two nodes on one path, one downstream of the other), or a frame or a
settle found one of them. R does not fix the order of other hits: the
calls that found them do not meet, so they commute ("Footprint"), and
the hits can come out in either order. Take hits by their time and by
the caller's own order, not by the order of the hand-out. The player
does this. The queue
holds `YSIG_QUEUE_CAP` plus `catchup_calls` hits; a hit that finds it full is
counted in `hits_lost`, which a caller that holds hits treats as a guard
stop. A reset or a trial reset empties the queue, held hits too.

`ysig_derived_to(g, out, cap, t)` is the same for derived events:
it hands out, in R's order among them, at most `cap` queued events whose
time is at or before `t`, and returns their number; later ones stay
queued and are not handed out. A queued event is the caller's only once
handed out: a run again that does not give it, or gives it otherwise,
removes it with no count and queues the new one; `arm_derived_stale`
counts only events handed out. `ysig_derived()` is `ysig_derived_to()`
with no limit. The queue holds `YSIG_QUEUE_CAP` plus `catchup_calls`
events; an event that finds it full is counted in `derived_lost`, a
guard stop for a caller that holds events. A reset or a trial reset
empties it. The same is true for derived events of different nodes. For
the events of one node, the order is R's within one call. Across calls,
an event that an earlier call held comes out after events that R has
after it.

##### Rows and derived events after a late call

Final-only mode holds for late calls: a row or
an event is final when the call that made it is older than the oldest
call the window can still run again, and a late call whose place is
before that falls back (`late_far`) and changes nothing handed out. A
final row's latency is the window's span, `catchup_ns`. In at-once mode
a late call that changes a row or an event already handed out, a frame
row too, counts `arm_rows_stale` or `arm_derived_stale`, and the guard
stops on them. The player opens its graphs final-only for rows, so its
frame rows never stop it; its derived events stay at once (a movement's
emit feeds the response collector), so a late report that changes an
emitted event stops it.

##### The window in time

`desc.catchup_ns` (a knob, default 50 ms) is the window's span in input
time. The header keeps up to 8 checkpoint images, spaced in input time:
a new checkpoint at a frame or a barrier when the newest is at least
`catchup_ns / 8` older, and the oldest dropped when the newest is
`catchup_ns` past it. Memory for images then does not grow with the
display's rate, and a run again starts at most `catchup_ns / 8` plus one
frame before the place it needs. `catchup_frames` stays as the count of
images (1 to 8). `catchup_calls` and `catchup_writes` size the logs for
`catchup_ns` of calls; the player computes them from its roles' report
rates.

Sizing: the lateness to absorb is the frame loop's own (a report stamped
before a frame's onset that a poll reads after the frame call: up to one
frame period plus the frame's work), plus the transport: a raw mouse or
a pen up to its report period (1 ms at 1 kHz); a USB serial device with
HOST stamps behind an FTDI latency timer, 16 ms by default
(devices_spec.md); LSL streams, per-setup offsets of 6 to 20 ms that a
setup must measure (devices_spec.md, Kothe et al. 2025); an eye
tracker's delivery, which devices_spec.md lists only as a vendor's claim
(EyeLink 1.4 ms at 2 kHz). No device here has a measured lateness
(devices_spec.md: "A latency is never taken from a manual"), so the
default, 50 ms, covers a 16 ms FTDI timer, a 20 ms LSL offset and one
frame at 60 Hz. The player sets `catchup_ns` from the rig profile when a
role's device has a measured input lateness: that lateness plus two
frame periods.

##### What a run again costs

A run again costs the calls since its checkpoint (about 0.76 us a call:
202.7 us for half a frame of four 8 kHz mice,
[An arm in the past: cost](#an-arm-in-the-past-cost)). A device with a steady lateness makes every
one of its reports late; one run again per report is not affordable at
500 Hz, hence the batch. With one `ysig_feed_n()` a poll, a frame makes
at most one run again for late input, plus one per past arm or late
state call it makes. One run again replays at most the calls of
`catchup_ns / 8` plus the lateness before the newest call: with
`catchup_ns` 50 ms and a lateness of 10 ms, about 16 ms of calls; with
four 8 kHz mice about 512 calls, about 0.4 ms on the P-core; at 1 kHz
and two roles about 32 calls, 25 us. These are estimates from the cost
of an arm in the past.

##### Exactness for late calls

A graph with no window given R in order places nothing: every call of R
is in key order for the nodes it reaches, so the oracle's graph with no
window runs R as a graph that gets its calls on time. The header gives R's result for a late call when it meets the
conditions below; else it counts the call once in `late_unverified`
(the guard stops on it) and makes R as usual.

1. Its place is in the window and after the newest barrier.
2. When it takes a place between a group G with `N(G) < τ` and `L(G)`,
   meets `F(G)` and is later than `τ`, it becomes G's `L`: the header
   tests 2 (a) and 2 (b) again for G with that `L` (the new `L` must meet
   `F_a(G)`), and counts G if one fails.
3. When it takes a place inside such a span and meets the footprint of a
   group H there that 2 (b)'s exception admitted, it can let H in before
   G (the shape of condition 2 (b)'s exception): the header tests 2 (b)
   again, with
   R's order at `L`, for every G whose span holds it.
4. When a late state call takes a place inside a waiting group G's span
   (from G to `L(G)`) and meets `F(G)`, the header tests 2 (b) again for
   G (for example G = [arm d at 10] waiting, `L` = dev1@20, then a state
   call at time 15 that meets `D(d)`), except a `ysig_disarm_at` whose
   `t` is at or after `τ` (2 (b)'s exception). This joins "When the header tests": a
   late call between G and `L(G)` is one more call that goes into R
   between them.

Every group condition of "Exactness" holds, tested at a group's
going-in, with `N(G)` from R's order.

##### Exceptions: refused or counted

- A sample older than its device's last stays dropped (`dropped_order`),
  but for a raw mouse's counts ("Per device"). In a batch, the array's
  order decides.
- A report with a stamp later than the poll by more than
  `YSIG_FUTURE_NS` stays a bad stamp (the frame's recovery, "Time").
- An input before the last barrier is dropped (`late_barrier`), but a
  raw mouse's count goes into its integrators with no run again ("Per
  device").

- A late call before the window falls back (`late_far`).
- With no window nothing is placed (`late_off`), as with arms.
- `history_skipped` and `time_clamped` stay diagnostics that a run again
  can change by a few (as for arms).

##### Rulings

Eight rulings settle readings that the rules above leave open. The
header's code and its tests cite them by number.

1. `ysig_disarm_at()` is in no group. It ends the open gap as an input
   does, and keeps its own time `t`. State calls before it in the gap
   are in no group; an arm after it closes a gap that starts after it.
2. A frame or a settle with a time before the last barrier goes right
   after the barrier; it is not dropped. The display already used the
   frame, and R does the same. `late_barrier`'s drop applies to feeds
   only, and not to a raw mouse's count ("Per device"); ruling 8
   extends this to every call's key. Such a frame or settle counts
   nothing of its own: it is a late call (every call since the barrier
   has a greater key), placed with a run again, and `late_frames` counts
   a frame it changes, as for any late call.
3. The oldest checkpoint goes only when the next oldest is already
   `catchup_ns` behind the newest, so the window covers at least
   `catchup_ns` of input time. A new checkpoint is taken at a frame when
   the newest is at least `catchup_ns / 8` older (a barrier's always).
   Memory bound: at most `catchup_frames` images (1 to 8), each the size
   given in "Memory of the window", whatever the display's rate. With
   fewer than 8 images the window covers less than `catchup_ns` when the
   frames are closer than `catchup_ns / 8`; the player sets
   `catchup_frames` 8.
4. R's order is the key order, total and canonical, for every reading
   that depends on order: `N(G)` (Exactness), the gap that condition 4
   reads, and `L(G)`. "Up to commuting calls" stays true for the results
   (values, rings, states, counts), but these readings use the key order.
   So `N(G)` is `τ` when an input at `τ` that meets `F(G)` is in R, and
   earlier than `τ` otherwise: every input later than `τ` comes after G
   in the key order, whatever its footprint, and condition 2 applies to
   most past groups. An input at `τ` that does not meet `F(G)` does not
   make `N(G)` reach `τ`: it does not let G in, so a graph with no
   window, given R, keeps G waiting as the classes by footprint say, and
   conditions 2 (a) and 2 (b) decide G. Read over every footprint, such
   an input made G exact by condition 2 while that graph could not give
   R: a set, an arm or a plain disarm that R makes after a waiting G, and
   that graph before it, with an input of another device at G's `τ`
   ([Ruling 4: counts](#ruling-4-counts)). With this reading, 2 (b)'s
   exception ("H waits at its place") can admit more groups H: an H whose
   only input at its time is of another device waits at its place. This
   is sound: the graph with no window keeps H waiting by footprint too,
   so it makes H at `L(G)` as R does. The input at `τ` must come before G
   in R: one logged after G (a frame or a settle at `τ`, G's `L` by
   ruling 5) does not make `N(G)` reach `τ`, else at a cancel by key 2 (c)
   goes uncounted. A graph with no window reads `N(G)` the same way, from
   its nodes' input times (it keeps no log; an input at `τ` that a later
   input of the same node hides reads as none, so G is counted, never
   missed). Read from the newest input of every device, it made G exact
   by 2 where the text tests 2 (a) and 2 (b).
5. At one time a feed comes first; frames, settles, state calls and
   groups then go by call order. A frame or a settle lets in the waiting
   groups at or before its time, and is `L(G)` for a group at its time.
   A `ysig_disarm_at` with `t` at or after `τ` that lets G in is G's `L`
   for 2 (a); conditions 1, 2 (b), 2 (c) and 4 still apply. Condition
   4's gap ends at a `ysig_disarm_at` too, and a late disarm placed in a
   group's gap counts the group.
6. A disarm's gap ends at the next input call or barrier in call order
   ("Groups" defines gaps in call order; ruling 1 adds
   `ysig_disarm_at()`), even when R places that input before the disarm.
   Until then the disarm has not taken effect, and a read sees its
   detect still armed. The same reading in the other direction: a call
   made before the disarm does not end its gap, even when R places it
   after the disarm (a `ysig_disarm_at()` with a later `t`); only an
   input, a barrier, an arm or a `ysig_disarm_at()` made after it does.
   A sequence that ends with such a disarm keeps the hit until an input
   ends the gap, then counts it (`arm_hits_superseded`, a late state
   call).
7. A state call of a present or an ahead group lets in at `N(F(c))` at
   its call; a past group's state calls at its `τ`; a state call in no
   group at `N(F(c))`; a plain disarm at `N`, in a group or not. An open
   gap's calls let in at their call until the arm closes the gap; for a
   past group then at `τ`, and the run again corrects them ("The let-in
   time of a state call").
8. Ruling 2 extended: any call whose time is before the last barrier
   takes the barrier's time as its key time; call order decides among
   them. This covers state calls, groups and `ysig_disarm_at()`, not
   frames and settles alone. The clamp applies to three readings: the
   key; the cancel by key (a disarm's time against an arm's `τ`); and
   the let-in tests (a waiting group's `τ` against the let-in time, and
   the bound of reading (b) of "The let-in time of a state call"). What
   a call does at its time is unchanged: an arm tests its input at its
   `τ`, a `ysig_disarm_at()` ends its arm at its `t`. For example: after
   a reset at 19.254 ms, arms at 12.873 ms, then `ysig_disarm_at()` of
   the same detect at 3.828 ms. Unclamped, the disarm's key (3.828) is
   smaller than the arm's (12.873) and cancels it, voiding a hit already
   handed out; clamped, both key at 19.254 and the arm, made first, is
   the smaller: it goes in, and the disarm ends it. The header clamps
   with the last barrier's time (`ysig__kt()`): every call in its log
   and every waiting arm is after that barrier.

#### What the caller can rely on

With no fallback count, after each call, every node's value, ring and
state, and every count but the window's own, are those of R's calls so
far on a graph with no window, given in R's order. A waiting ahead group
is not yet in R. The counts under which this fails (the call or the
group is made at R's end, or a hit already handed out is voided):
`late_far`, `late_full`, `late_unverified`, `arm_unverified`,
`arm_past_off`, `arm_past_far`, `arm_past_full`, `arm_past_pinned`,
`late_off` and `late_hits_voided`. The window's own counts: the `arm_*`
counts, `call_reentry`, `derived_lost`, the digest, and every `late_*`
count (R's calls given in R's order to a graph with no window make no
call late, and that graph never has an input before the last barrier).

Every hit of R's result is handed out once; a hit handed out that R does
not have is counted ("Hits, rows and derived events"). With no fallback
count, no retracted hit and no stale row or event, the caller's view is
exact time order.

The other exceptions:

- The bound channels hold R's values for the newest frame only. A frame
  already drawn keeps what the caller read at its call (`late_frames`
  counts the frames where R differs).
- A raw mouse's count before the last barrier, which R does not have and
  the integrator does ("Per device").
- While a gap is open, its late state calls are at R's end, not at their
  place by key ("State calls"). R's order holds for them from the gap's
  end.
- With `ysig_feed_n()` the claim holds after the batch, not after each
  event in it. At-once rows and derived events (no `rows_final`,
  `derived_final`) and the counts can differ from feeding the same
  events one call each ("The batch").
- Hits of detects whose calls' footprints do not meet can come out of
  R's time order: R orders only calls that meet, so a hit of one detect
  can come after a later hit of another (`ysig_detected_to()` hands out
  by time).
- `history_skipped` (a value older than its ring's newest, not kept) and
  `time_clamped` (a detect's value whose time went back, kept at the
  detect's last time) can differ by a few, with every value and ring
  entry the same ([The diagnostics against R](#the-diagnostics-against-r)).
  Both are diagnostics that nothing reads.

The journal holds the calls in call order, not R. `ysig_replay()` makes
the same calls, so it builds the same R.

#### Memory of the window

A window's arena is the graph's plus:

- `catchup_frames` checkpoint images, each the graph's handle, nodes,
  values, op states, data, and both queues;
- `catchup_calls` logged calls (144 bytes each) and a hit log of as
  many hits;
- `catchup_writes` ring writes (72 bytes each);
- room in the live hit queue for `catchup_calls` hits beyond 64 (88 bytes
  each).

The arms that can wait are part of every arena, with a window or without
one. Each detect above 32 adds about 0.6 KB
([The room for waiting arms](#the-room-for-waiting-arms)).

Each checkpoint image keeps room for 64 hits, as the queue holds outside
a run again. The live queue keeps room for `catchup_calls` hits beyond
64: a run again may queue up to that many (more count in `hits_lost`),
and the hit log holds `catchup_calls` hits, so more room could not be
matched anyway. A checkpoint that a run again takes with more than 64
hits queued is not kept: a later arm uses an older checkpoint (exact, a
longer run again) or counts `arm_past_far`. Images with the live queue's
room (64 plus `catchup_calls` hits and their sequence numbers, 96 bytes
each) would take `catchup_frames` × `catchup_calls` × 96 bytes more:
0.39 MB at the player's window (4 frames, 1024 calls), 6.3 MB at 4 and
16384. With that room the arena at the player's window is 1.55 MB for a
3-node graph and 9.21 MB for a 27-node graph with 4,096-value rings ([The window's arena](#the-windows-arena)).

#### What this changes for the player

- Rows: the player opens its graphs with `rows_final`. Its only row
  consumer is the sample traces (`v2_on_row`), which it keeps for the
  trial and writes at the trial's end, so a latency of `catchup_frames`
  frames costs nothing; its traces are then always R's, and a take's
  recenter that a past group moves back (format 3.12: recenter, then
  the until's arm) cannot make a stale row. `v2_on_row` takes a trial's
  rows until the barrier that follows the trial (it drops rows that
  arrive between trials), and the player writes a trial's traces after
  `ysig_flush()` at the trial's end.
- Derived events: the player feeds them (a movement's emit) to the
  response collector at each sample, and the collector's responses
  drive the states in that frame. A latency of four frames (67 ms at
  60 Hz) would move responses and the frames shown, so the player keeps
  them at once. A past group changes one only through a node it moves
  (a recenter or a set upstream of the movement's emit) or through an
  arm's change that reaches an emit. That is counted in
  `arm_derived_stale` and the guard stops. Nothing reads them early as
  a value: frame traces and drawing use `ysig_value_of()` and
  `ysig_value_at()`, which read R's state and are exact; latches and
  peaks (`freeze_at`, the peak gate) are graph nodes, so in R.
- The player drops an ended state's hits by `arm_gen`. When a state
  ends, it disarms each of the state's controls, made or waiting, with
  `ysig_disarm_at(exit time)` ("The cancel, by key"), so a waiting arm
  is canceled (rule 3). It makes no plain disarm: a plain disarm in no
  group takes the input time, and the next state's arm of the same
  control, made after a settle at an earlier time, would go before it
  in R and be ended by it (the model's seeds 62160, 63378, 65482, 68666,
  and with `GEN_MULTI` 24301, 25201, 26962, 27583 showed it).

- An ahead arm waits for input past its time: an entry-now hit at an
  arm after the frame's onset comes with the next input past that time.
  The model's GAPs `future-arm-hit` and `future-arm-hold` take that
  reading.
- The guard stops on `arm_past_pinned`, which reads 0 with the order by
  key ("Pinned").

### Trials and adapters

- `ysig_reset_trial()` skips the nodes of every adapter, so their order
  slots, integrators, filters and rings keep their state; the hit and
  derived-event queues empty, as at `ysig_reset()`. Each node that reads
  an adapter starts from its current value. A graph with no adapters
  resets every node.
- `ysig_recenter()`: see [Keep the hand across trials](#keep-the-hand-across-trials).
  The point is in the role's units, at the call's time, no later than the
  input already fed. Both calls are journaled.

### Limits

512 nodes with the adapters', 4 lanes, 16 parameters, 4096 data values a
node, 64 hits and 64 derived events between drains (the rest counted),
16 adapters, 256 roles, a ring of at most 2^20 values. The arena must be
8-byte aligned. One thread.

The stack is about 14 KB in `ysig_open()` and `ysig_check()`, and about
11 KB in each nested let-in of a waiting group; a thread with a small
stack (an audio callback, an embedded task) must have room for these
([Stack](#stack)).

### Labels in code comments

Comments in ysp/sig.h, its tests and the player name some rules of "An
arm in the past: the semantics" by a short label. Each label below is
one rule; the section names where this page states it. The `ruling N`
labels are the numbered list in "Rulings".

| Label | Rule | Section |
|---|---|---|
| H1 | A raw mouse's count stamped before the last barrier goes into its counts integrators, with no run again, and counts `late_barrier`. Also: input or a gap that the window does not hold counts the group (pinned, condition 4) | "Per device"; "Pinned"; "When the header tests" |
| H2 | A disarm's cancel is decided when the disarm goes into R | "The reference sequence R", rule 3 |
| H8, H11 | Final-only derived events wait in the held buffer and refill the 64-event queue as it has room; a barrier can make hundreds final | "Hits, rows and derived events" |
| H9 | A state call lets in only where the call itself goes into R | Rule 3 |
| H10 | An arm whose place a dropped checkpoint held falls back as `arm_past_full`, not `arm_past_far` | "Hits, rows and derived events" |
| H12 | An ahead arm lets in nothing at its call; it lets in when its group goes in, at its `τ` | Rule 3 |
| H13 | A waiting group that a past group's call lets in goes in at that group's place, right before the call | Rule 3 |
| H16 | At one `τ`, an arm lets in, right before itself, the waiting groups at its time that are earlier by call order and meet it, and right after itself every waiting group at its time that meets it | Rule 3; Exactness 2 (b) |
| L1, L8 | A frame goes into R at its onset and a settle at its `t`; the bound channels hold R's values for the newest frame | "Frames and settles" |
| L2 | A call that must follow a late call moves after it, with the calls that must follow it | "R as an order by key" |
| L3 | A feed at or before `τ` comes before G, whatever its call order | "At one time" |
| L5, L6 | A late call that becomes G's `L` retests 2 (a) and 2 (b); one that meets an exception group retests 2 (b) | "Exactness for late calls"; "When the header tests" |
| L7 | `ysig_feed_n()` is `ysig_feed()` of each event in array order, with one run again | "The batch" |
| L9 | Final-only rows and derived events after a late call | "Rows and derived events after a late call" |
| M1 | A plain disarm lets in at `N`, in a group or not | Ruling 7 |
| M3 | `ysig_detected_to()` and `ysig_derived_to()` | "Holding hits and derived events" |
| O3 | After an arm, a value earlier than `τ` that fails the test makes a fresh-entry detect ready | "What an arm does at its place in R", rule 2 |
| R1 | At one time a feed comes first, then frames, settles, state calls and groups by call order; a frame or a settle lets in the waiting groups at or before its time and is `L(G)` for a group at its time | Ruling 5 |
| R2 | A `ysig_disarm_at` at or after `τ` that lets G in is G's `L`; a late disarm placed in a group's gap counts the group (condition 4) | Ruling 5 |
| S1, S1' | A state call's let-in time: `N(F(c))` for a present or an ahead group or no group, the group's `τ` for a past group, `N` for a plain disarm. S1 alone names the group's `τ` for every class, which the header does not use | Ruling 7; "The let-in time of a state call"; Decisions |
| S2 | An arm call's time for rule 3's test: the smaller of its `t` and `N`. In ruling 6: a call made before a disarm does not end its gap | Rule 3; ruling 6 |
| S3 | At equal times rule 2 puts the earlier call first; an arm lets in groups at or before its time | Rule 3 |
| T1 | A call that lets a waiting group in lets in, right before it, every waiting group that meets it with a smaller key, transitively | "R as an order by key" |
| T2 | A call is late when R holds a meeting call with a greater key | "The key of a call" |
| T3 | A state call outside a group goes into R by key; one that must precede a call in R is a late call | "State calls" |
| T4 | `ysig_disarm_at()` makes and ends an arm at or before `t`, and cancels only one later than `t` | "`ysig_disarm_at()`" |
| T6 | Per device, a sample that goes back is dropped, but a raw mouse's count is placed by its stamp; a group's calls share its arm's key | "Per device"; "The key of a call" |
| T7 | A feed at a frame's onset comes before the frame | "At one time" |
| U1 | An arm at `τ` and a disarm at `τ` give the arm, then its end | "The cancel, by key" |
| U2 | A late state call inside a waiting group's span that meets it retests 2 (b) | "Exactness for late calls", condition 4 |
| U3 | A plain disarm at `N` makes a lagging device's later reports late | "The cancel, by key" |
| U5 | The cancel by key covers an arm already let in | "The cancel, by key" |
| W1 | A waiting group whose key is smaller than a meeting call already in R goes in as a late call; a disarm at exactly a waiting arm's `τ` moves after the arm | "When the header tests"; "The cancel, by key" |
| W2 | A disarm ends an arm of its detect made after it with a smaller key; `ysig_disarm_at()` keeps its own time | "The cancel, by key"; ruling 1 |
| W3 | A past group's disarm cancels a later arm of its detect already in R when the disarm's key is smaller | "The cancel, by key" |
| X1 | `ysig_disarm_at(d, t)` lets in, right before itself, every waiting group that meets `D(d)` at or before `t` | "`ysig_disarm_at()`"; ruling 5 |

Other short labels in the tests (for example the player's L4 or the
signal names S1 and S2 in a test graph) name test cases, not rules.

## Explanation

### Why the header has these parts

The spec (section 5) lists the parts. The ports of `trial_visuomotor` and
`trial_bimanual` decided the details. Each was ported until its CI data
files came out byte-identical.

- **One output per node, held.** A node reads its inputs' held values. A
  node that two sources reach runs at each sample of either, with the
  other's held value. This makes F20 visible: the value's `t_oldest` is
  the older part's time.
- **Two schedules, compiled at open.** A sample runs its source's list,
  nothing else. The cost of a sample is fixed at open.
- **Values at a past time.** `trial_bimanual` reads each tracking frame's
  hands at the flip record's onset, a frame after the frame. A frame sink
  cannot do this alone: the record comes later. Rings per node, opt-in,
  answer it. A stateless node after two sources is computed from its
  inputs' rings, so arrival order across sources does not matter (the
  test feeds a late report and checks it).
- **Views up to the poll.** A mouse sends nothing while it is still. A
  velocity or a filter that changed only at samples would hold the last
  moving value forever. These nodes also give a view at a frame, and keep
  their state, so the per-sample values do not depend on when frames ran.
  The view runs to the poll's time, and a velocity reads 0 only after
  the input was silent for the lag up to the poll. A view to the frame's
  planned onset, a frame past the input, read a hand moving at
  1000 px/s as slower ("Decisions").
- **The sign of zero.** An affine skips exact zero terms. A mirror
  (`[[0, 1], [1, 0]]`) then gives `y` exactly, -0 included, as the old
  `trial_bimanual` did; without the skip, `0 + -0` is `+0` and its track
  file printed `0.0000` for `-0.0000`.
- **The target's color in `trial_bimanual`.** It reads the frame's cursor
  `c`, as the program did before the port, not a detect on the graph's
  held cursor. `ysig_set()` recomputes a stateless node and its
  stateless users at once (G17), so the held cursor has the new P at a
  block change too; the program reads `c`, and its files keep their
  bytes.
- **Derived events, no new flag.** The emit node's events use a USER kind
  and the emit node's index as the device. The collector needs nothing
  more. A consumer that logs every event cannot tell a derived event from
  a USER device's. `ysp/input.h` has no flag for it: see "Not done".
- **A detect is a sink with an output.** Another op can read it: `all`
  and a `mux` selector (D17) need it. A sink otherwise has no lanes, and `ysig_check()` refuses it as an input. The
  `out` row makes the output the hit, not the test: a freeze at a control's
  hit (D18) needs a rise at the hit, also when a frame completes a hold,
  and before the arm the test must not latch.
- **A mux passes its chosen input, metadata included.** A selection is not
  a mix: `t`, device, tier and source are the chosen input's, not the
  newest of all three, or a mux on a channel selector would carry the
  frame's planned onset. `ysig_value_at()` returns 1 when the selector and
  the chosen input have the time, whatever the other input's ring holds.
- **A value at a past time for `silent`.** A silent's own ring would hold
  only sample-time zeros, so a past read comes from when its input last
  arrived, the input's ring, judged at the time asked and never past the
  last poll, as a view. Before the input's first sample in the ring the
  count runs from the reset.
- **Recenter: an inverted chain, not a transform.** The adapter's last
  node is what the task reads, but the count grid is the integrator's.
  The spec's mouse adapter ends in a `scale` (cm from counts), so the
  point goes back through the scale and the offset. An affine or a filter
  in between is refused: inverting one is a rig calibration, not a
  step's job.
- **Parameters by name, not constructors.** A graph set `p[8] = sx`; a
  reader needed the table to see that it is a detect's center
  ([examples_findings.md](examples_findings.md), F25). Each index has
  the name of its row, `YSIG_DETECT_A_X`, made from the table by one rule
  that the test checks for every row, so a name cannot drift from the
  table. `p[]` and `ysig_set()` by number still work: the fuzz target and
  the journal use numbers. Constructors for the common shapes (a hold in
  a circle) were not added: each has five or six numbers in a fixed
  order, the same problem as `p[]`, and they would cover few of the
  graphs. The names do not carry units (`YSIG_DETECT_HOLD`, not
  `_HOLD_S`): every duration in `p[]` is seconds, and the row says so.
  `trial_visuomotor` and `trial_bimanual` set their graphs by name (57
  lines, no line more or fewer); `examples/sig/bench.c` keeps its 31
  numbers.
- **`ysig_set()` recomputes stateless nodes (G17).** A trial's
  parameters are set between trials, and a still hand sends nothing, so
  the held value of an `affine` kept the old block's map until the next
  report: a frame test (`ready`, `inside`) or a bind read the old map at
  a block's first frames (experiment_format.md 3.18, the last finding of
  `trial_bimanual`). The set node and the stateless nodes after it
  recompute from their inputs' held values at the call, in node order.
  A stateful node (integrate, a filter, velocity, peak, latch, a detect)
  keeps its value: its value comes from its state, and its next input
  updates it. Replay runs the journaled set, so it agrees. The recompute
  changes the lanes only, since no sample came (else a sum's `t` would
  move to its newest input's); and a node with a ring gets
  an entry at the set's time, so `ysig_value_at()` and `ysig_value_of()`
  agree after it. The set has no time argument and the graph no clock, so
  its time is the newest the graph knows: the later of the newest event
  fed and the last frame's onset. A read at or after it gives the new
  value, one before it the old: a region hit's value read at the hit
  (format 3.15) after a block change is the cursor the detect tested. A
  node computed from its inputs at a past time (two sources, a frame
  input) has no ring of its own and uses its current parameters at any
  time.
- **Entry `now` (G16).** The crossing rule holds a test that is
  true at the arm until it fails. That is right for a response (a hand
  already past the onset is no movement), but a state's exit on "in the
  target" must fire when the cursor is there when the state starts
  (experiment_format.md D35 (f): `trial_bimanual` starts tracking on the
  first frame that has the cursor in the target, also when it was there
  before the wait). The hit's time is the arm's: nothing happened later,
  and the arm is the state's entry time. A frame-rate detect gives every
  hit at an onset, so armed between frames it tests at the next one, as
  its other hits do. A rise of the output at the arm comes after any
  fall, so a latch or a peak gate sees a rise. With a hold, `now` is
  `arm`: a hold already counts from the arm, and a hit at the arm would
  skip the hold. A reset that arms and hits raises the output after
  every node's reset, so a latch freezes and a peak's gate restarts as
  at `ysig_arm()` (a rise before the latch's reset would leave it no
  rise to see). An input
 with no sample since its reset
  (tier UNKNOWN: zeros, no hand) gives no hit at the arm; the detect is
  ready, and its first value is tested as a crossing, so the hit is at
  the first sample that meets the test (D35 (f)'s "already true" needs a
  value to be true of).

### The window of checkpoints

The player arms a state's controls at the state's entry time. That time
is often before input the graph already holds: a hit that a frame's pass
found is before the frame's onset, and a response's end is before the
samples of its frame. The experiment format's 3.11 rules 2 and 4 then
need the result of an arm made at its time, in order with the input.

Catching up on the detect's input ring is right only for one source with
rising times and a ring that reaches back. It reads a two-source node's
held value as if no input came after the arm, loses equal-time samples
(the ring keeps the last), tests ring values that a view input or a
`ysig_set()` never showed the live detect, and collapses the detect's
output to one rise at the call, so a latch, a peak's gate or a mux sees
the wrong values. So the graph keeps a window and runs the calls again
in the order of "An arm in the past: the semantics".

With `desc.catchup_frames` above 0 the graph keeps:

- checkpoints of its state at frames and barriers, spaced in input time
  ("The window in time"): the handle, the nodes and their parameters,
  values, states, data, and both queues; a ring's slots are not copied;
- every call since the oldest checkpoint (`catchup_calls`), with a
  frame's channel values copied, as the caller may change them (so
  `ysig_set()` of a channel node to a channel above those its channel
  nodes read at the open is refused, with or without a window);
- the old value of every ring slot those calls wrote (`catchup_writes`).

An arm in the past goes into the call log at its place. The graph goes
back to the newest checkpoint at or before it, puts back the ring slots
written since, and runs the logged calls again: the same code on the same
calls, so no op needs a rule of its own. A run again can queue up to
`catchup_calls` hits beyond the queue's 64 (the caller drains after the
arm). A reset is a barrier: an arm after it is never placed before it.

An arm before the oldest checkpoint, or after the logs ran full, is made
at its call on the input known, counted in `arm_past_far` and
`arm_past_full`. A zeroed desc has no window (the examples' fixed arenas
stay as they are): such arms are counted in `arm_past_off`.

A hit output's rise is at the hit's time, with the sources of the input
that met the test (the hit's value), however the hit was found (a
sample, a frame, a settle, an arm). A later evaluation of a standing hit
is at its own time, with its input's sources, as any value: a hold on
the output then completes from samples, and the ring takes each entry.
What the armed detect finds from the new arm on is handed out again,
also when its earlier arm handed out an equal hit: a caller that keeps
arms apart needs it.

A call from a callback (`on_row`, the journal, a custom op) during
another call is refused: `ysig_arm()` counts `arm_reentry`, and every
other call that changes the graph (`ysig_feed()`, `ysig_frame()`,
`ysig_set()`, `ysig_set_data()`, `ysig_recenter()`, `ysig_reset()`,
`ysig_reset_trial()`, `ysig_settle()`, `ysig_disarm()`,
`ysig_replay()`) counts `call_reentry`. Such a call would run inside the
other call but be logged and journaled after it, so a run again and a
replay would run it in another order. Reads (`ysig_value_of()`,
`ysig_value_at()`) and the queues (`ysig_detected()`, `ysig_derived()`)
stay allowed. A custom op with effects outside its state runs them
again.

An arm in the past costs the calls since the checkpoint it goes back
to, run again: at most `catchup_calls` calls. A frame adds a copy of the
state. On a 27-node graph one arm half a frame back costs 8.7 us at
1 kHz, and 8 arms half a frame back with four 8 kHz devices take 1.6 ms
of a 16.7 ms frame ([An arm in the past: cost](#an-arm-in-the-past-cost)).
The bound per frame is the arms in the past a frame makes times the calls
in their windows. The player arms a few controls a frame at 1 kHz
(about 10 us each); with four 8 kHz mice, 8 arms half a frame back take
1.6 ms of a 16.7 ms frame. Fewer `catchup_frames` or `catchup_calls`
lower the bound; an arm beyond them falls back by name. The arena grows
by the checkpoints (about 30 KB each for 27 nodes), the calls (about 200
bytes each) and the ring writes (72 bytes each).

### A frame ahead of its samples

A frame is keyed at its onset. A sample stamped before the onset that
arrives after the frame is a late call, and the window runs again for
it. In a real frame loop `yscr_begin()` returns about one period before
the onset, so every frame is ahead of its samples by about one period.

For each late sample, `ysig__late_place()` scans the log from its tail
for the sample's place and tests each call against the sample. A frame
meets every node, so every frame in the log is a candidate. The cost is
the number of late samples times the length of the scan; both grow with
the rate. Two changes in the scan, A and B, change no placement and make
the cost about linear in the rate
([A frame ahead of its samples: cost](#a-frame-ahead-of-its-samples-cost)).

The window's span counts from the newest call's time, which is the
frame's onset: a lead L leaves `catchup_ns` minus L of samples in the
window. A lead larger than the window makes samples count `late_far` (a
guard stop). The lead and `catchup_ns` are coupled: a rig at 30 Hz or
with a slow tracker needs a `catchup_ns` above the lead plus the
tracker's lateness.

**A: the key before the footprint.** For each late unit,
`ysig__late_place()` looks for the first logged call, from the log's
tail, that has a greater key and meets the unit's footprint. Making
each call's footprint first (a frame's is every node) costs the most,
and most calls in the scan are older than the unit, so the key test
alone rejects them. A tests the key first. The three tests have no
side effects, so the place found is the same.

**B: the late hint.** In a frame loop each sample of a batch is late
behind the frame, and each one would scan the log from its tail. After
`ysig__late_place()` places a unit at index `at`, no call from the tail
up to `at` must follow that unit: the calls before the old place failed
the test, and the calls that stayed between the old place and `at` did
not move, so they failed it too (`ysig__late_move_k()` moves each call
that passes). A call that need not follow a unit need not follow a unit
with the same footprint and a key at least as great. So the next unit
with the same footprint and a key at least as great starts its scan at
`at`. The window keeps `at`, the key (time, class, call order) and the
footprint (`lh_*` in the window).

The hint holds only while no other call moves or keys again a logged
call below `at`. The header keeps it for one `ysig_feed_n()` batch:
`ysig__late_place()` sets it only in a batch, clears it at its own
start, and the batch's end clears it. Inside a batch only
`ysig__late_place()` moves the log: the open gap ends at the batch's
first input, and no barrier, arm or state call comes inside it (the run
again that a batch may make before an event replays the log and does
not move it). Outside a batch other calls do move the log below the
hint ("Decisions").

`YSIG_DEBUG_LATE_HINT` (a debug build, as `YSIG_DEBUG_FEED_BOUND`)
scans again from the tail after each scan that starts at the hint and
aborts if the two places differ. `sig_fuzz`, `sig_test` and the oracle's
ctest build (`test_sig_arm_ref`) set it.

### A plain disarm after a frame

In a frame loop the graph's input time
`N` is the onset of the frame just made, and the tracker's samples are
behind it. A plain `ysig_disarm()` is keyed at `N` ("The cancel, by
key"). Each sample stamped before `N` that arrives after the disarm is
a late call: in R it goes before the disarm. A count of each such
sample in `late_unverified` stops the player's guard:
`trial_fixation_check --sim --latency-ms 2` with a plain disarm counted
12 that way.

The difference from R comes from the late placement of an input. Groups are defined by
call order (ruling 6): the state calls with no input between them and
an arm are that arm's group. The header made the disarm in no group,
because an input came after it. A late input placed before the disarm
leaves the disarm with no input after it in R, so in R its gap is open
again. But when the disarm is the newest
call, R differs from what the header made only when an arm closes that
gap: then the disarm is in the arm's group and moves with it. An input later in R, or a barrier, closes the
gap in no group, as the header made it. The next sample past `N` does
this in a frame loop.

So the header keeps the late input's place and keeps the disarm keyed
at `N`. When the disarm is the newest call in the log, it notes the disarm
(`dis_open`, by call number). The next `ysig_arm()` decides: if the log
has an input after that disarm, the gap closed in no group and nothing
is counted; else the arm makes R differ, and `late_unverified` counts
once. A barrier clears the note. A disarm that the log does not hold
is counted, because the header cannot see it. The window's run again
does not decide: a replayed arm skips the test.

When other state calls follow the disarm in its gap, the late input
counts at once in `late_unverified`. The oracle finds no wrong case that
needs that count with the search from the tail below, but removing it
changes ctest's counts.

At a gap's end `ysig__dis_last()` puts the disarm last, and
`ysig__gap_late()` places each gap call by key. A placement can move
calls across the gap's start. For example: `ysig_disarm_at(d, 26.4 ms)`
ahead of the input meets d's hold and hands out a hit at 15.95 ms;
`ysig_disarm_at(e, 26.4 ms)` is logged before it. Then a plain
`ysig_disarm(d)` (key `N`, 15.94 ms) and a `ysig_set()` of e (key 0: no
input reaches e) make a gap, and a frame at 16 ms ends it. The set goes
before `ysig_disarm_at(e)`, which moves after it, and the calls between
move down one place: the disarm moves below the gap's start. So the
header looks for each gap call from the log's tail. A waiting group's
logged arm (`wp`) can have the call number of a call of the gap: a state
call lets waiting groups in before it takes its own number, so the arm
of a group it lets in takes the number of the call made before it. When
that group ties the earlier call by key, its arm goes before that call
in the log, and the search from the tail meets the arm first. So the
search takes only a call that is not `wp`, as the list of the gap's
calls does. In the example the disarm then goes before
`ysig_disarm_at(d)`, the run again does not make the hit, and the hit
counts in `late_hits_voided`, because that run again holds a late input
too (the frame, behind `ysig_disarm_at()` with a greater key; "When R
cannot be met").

The list of the gap's calls is read from the gap's start by index, and a
let-in group's late placement moves calls across that index. A call
before the gap can move into the range; it is placed again by its key,
and a call in place does not move. A gap call can move out of it. In one
built case (a hit of d handed out at `ysig_disarm_at(d)`, a waiting arm
of e behind `ysig_disarm_at(e)`, then a plain disarm of d and a set that
lets the arm in), the arm's placement moves the disarm below the gap's
start, the disarm is not placed, and the hit that R does not have
stands, counted only by the group's `arm_unverified`. The count keeps the
case inside "Exactness"; a fix changes the header.

The player uses only `ysig_disarm_at()` (player/v2.c), so the plain
disarm's rules do not reach it. The plain disarm stays in tests, the
fuzz target and journal replay.

### A hold with a band

A noisy gaze near the level of "held" crosses the level many times.
When each crossing ends the hold, the next sample inside starts it
again, and the hold does not complete. So the detect's hysteresis also
applies to a running hold: the hold goes on while
the value meets the test moved back by the hysteresis (`le`: at most
level plus hysteresis; `in_rect`: the rectangle grown by it; `out_rect`:
shrunk). A hold still needs the test itself to start, and a frame-rate
view and a frame's hold clock use the same test (`ysig__det_keeps()`).

Why the existing parameter and not a new one:

- The hysteresis also sets when the detect is ready again after a hit.
  One band for both is one edge for the user to choose: the value must
  leave the band to count as out.
- No consumer in the tree sets both a hold and a hysteresis. The player
  sets a hold and leaves the hysteresis at 0 (player/v2.c),
  `trial_visuomotor` has a hold with no hysteresis, and the bench's
  "away" detect has a hysteresis with no hold. With a hysteresis of 0 a
  failed test ends the hold.
- A new parameter adds a row, a name and a second band that no task
  needs. If a task needs a hold band different from the re-arm band,
  add it then.

In the example, "held" has a hysteresis of 18 px (the break region's
margin). "broke" stays a second detect: "held" gives one hit per arm,
for an entry into its region, and the cue state needs a hit when the
gaze leaves.

### One code per source

A binocular tracker sends each sample once per eye, with the eye in
`yin_event.code` (ysp/eye.h, ysp/input.h). A source that takes every
code takes each sample two times, one eye after the other. The source
has two rows for this: `by_code` (0: every code; 1: one code) and
`code`. A flag and not a code of 0 for "any",
because `YIN_EYE_LEFT` is 0. The rows go at the end (p6, p7), so every
existing `p[]` index keeps its meaning. The designer's schema
(designer/core/schema.c) reads parameters by row name.

The rig file (include/ysp/rigfile.h) has an `eye` signal adapter as
well as the raw mouse's. The player lowers its eye key to `by_code` 1 and `code`: `left` 0,
`right` 1, `both` 2 (the player pairs a sample's two eyes into one
event of code 2, and holds an eye read at the end of a poll to the end
of the next poll's drain; docs/player.md, "Explanation: gaze roles on a
rig").

### Two compiler warnings

In `ysig_feed()`, `ysig__feed_fp()`
sets the footprint mask and the all-nodes flag, and the journal reads them
only while `takers` stays 1, which means that the call set them. MSVC
does not follow this and reports C4701 (a variable that is possibly not
initialized). Under `/WX` this is an error in every Windows target that
includes the header. GCC 12.2 and clang do not report it. So the two
variables are set to 0 at their declaration.

MinGW-w64's `isfinite()` macro has a branch for a float argument, and
on a double argument that branch converts it to float.
`-Wfloat-conversion` reports this, and CI's MinGW build of the player
fails. So the header tests a value with
`ysig__finite()`, two comparisons that a NaN and an infinity fail, as
ysp/timeline.h does.

### Byte-identical ports

Both examples run on the header. Their CI `--sim` runs give the same data
files as the programs before the port, byte for byte
([Byte-identical ports: the runs](#byte-identical-ports-the-runs)).

At the default gain (0.25 px per count) and the nominal 32 px per cm,
every count lands on a value a float holds exactly, so the programs'
float path and the graph's double path agree. At other gains they
differ in the last printed digit: the programs before the port rounded
each hand to float (a `yrsp_cursor`), the graph keeps double.
 For example `trial_visuomotor
--sim --gain 0.3` changed 2 of 161 data rows (`cursor_end_deg`
3.8179 to 3.8178) and 348 of 42,959 trajectory rows (a cursor's last
digit); `trial_bimanual --sim --gain 0.3` changed values in the fourth
decimal (a hand of 0.0094 cm, which was 0.0094 + 6e-5 off the count
grid). The graph's values are the ones on the count grid. Both programs'
own checks pass at both gains.

The graph costs about 50 ns a hand report over the hand-written
arithmetic ([Byte-identical ports: the runs](#byte-identical-ports-the-runs)).

The ports changed no column. Each prints its graph on stdout, not in the
data file, so the files keep their bytes.

### Zones

The header has no profiling zones: it does not include ysp/rt.h, and a
zone in it would make ysp/rt.h a dependency. A program times its own
calls. The player puts `sig.samples` around its feeds and `sig.frame`
around `ysig_frame()` (docs/player.md, "How-to: profile a run"). A zone
per op stays not done: it needs the dependency, and a zone pair costs
more than the work of a node in `ysig_frame()` ([Zones](#zones-in-the-player)).

## Decisions

Options measured, kept or reversed. Numbers are from the Linux desktop
(Intel Core i5-14500, GCC 12.2, `-O2`) unless a row says otherwise; the
linked sections have the conditions.

### Decisions: graph and ops

| Option | Measured | Decision |
|---|---|---|
| A view at a frame: run to the frame's planned onset, or to the poll | Linux desktop, the first build: to the onset, a hand moving at 1000 px/s read as slower, and a "speed under 50" detect hit 29 times in 30 frames while the hand moved | To the poll; a velocity reads 0 only after the input was silent for the lag up to the poll ([Why the header has these parts](#why-the-header-has-these-parts)) |
| A velocity's ring: scan from the newest value, or bisect | Linux desktop, P-core, three runs each: 16 kHz into one node, 10 ms lag (160 values a sample), 454.3 to 456.7 ns a sample (mean) with the scan (73 % in `ysig__run`, `perf`), 130.3 to 130.5 ns with the bisection | Bisect; the ring keeps a value only when it is not older than its newest, so the bisection stays correct with two sources out of order ([Cost](#cost)) |
| A detect's output: carry its value's time, tier and sources, or not | Linux desktop, P-core, `examples/sig/bench.c`, two runs each, 2026-11-09: 144.4 and 144.5 ns a sample (median) with the metadata, 141.4 and 141.2 ns without; 8 to 15 ns a frame; the same digest. Not profiled: the metadata is the likely part of the difference | Carry them: the output can feed other ops ([Cost](#cost)) |
| The digest: a byte at a time, or a 64-bit word at a time | Linux desktop, P-core, `examples/sig/bench.c`, machine otherwise idle, 2026-11-07: a byte at a time 156 ns a sample (18 % of the time in the digest, `perf`); a word at a time 127 ns. Without derived events, bound channels and frames in the digest: 129.4 to 129.8 ns on the P-core, 261.8 to 268.1 ns on the E-core | A word at a time; the same digest on either byte order |
| The digest's step: a plain xor-multiply, or splitmix64's finalizer | Linux desktop, P-core, `examples/sig/bench.c`, 2026-11-07: 130.6 and 130.8 ns a sample (median, two runs) with the plain step, 141.0 and 143.6 ns with the finalizer: about 11 ns a sample for three digested values (a record row and two derived events) | The finalizer: a plain xor-multiply carries a flipped sign bit to bit 63 only, so two sign flips (or -0 for +0) canceled |
| A source's match with `by_code`: one expression, or an early return before the code test | Linux desktop, `examples/sig/bench.c`, 15 s of input, pinned to CPU 2, load 1.7 to 2.6, median, 2026-12-15: 211.1 to 211.4 ns a sample with the early return, 212.3 to 213.3 without the code test, 219 to 222 with one expression (GCC laid out the per-event loops differently) | The early return ([One code per source](#one-code-per-source)) |
| One code: a flag `by_code`, or code 0 for "any" | Not measured: `YIN_EYE_LEFT` is 0 | A flag; the rows go at the end (p6, p7), so every existing `p[]` index keeps its meaning ([One code per source](#one-code-per-source)) |
| Parameters: names for the `p[]` rows, or constructors for the common shapes | Not measured: a constructor has five or six numbers in a fixed order, the same problem as `p[]`, and would cover few of the graphs | Names made from the table by one rule ([Why the header has these parts](#why-the-header-has-these-parts)) |
| A running hold: end at the first value that fails the test, or go on while the value meets the test moved back by the hysteresis | Linux desktop, `trial_fixation_check --sim --edge`, 6 px noise, 5 % dropout, 5 ms latency, 20 trials a distance, 2026-12-15: with the 18 px band every distance from 24 to 2 px held in 20 of 20 trials. A build without the band, one eye, the same scenario (recorded in git on 2026-12-15): with no filter 20 trials held at 24 px (0.8 ms) and at 16 px (295 ms), none from 12 px in; at 30 Hz order 1, 11 held at 4 px (404 ms), none at 2 px | The hysteresis band; `--hysteresis 0` gives the behavior without it ([A hold with a band](#a-hold-with-a-band), [Noise near the edge](#noise-near-the-edge)) |
| A hold's band: the existing hysteresis, or a new parameter | Not measured: no consumer in the tree sets both a hold and a hysteresis, and a new parameter adds a row, a name and a second band that no task needs | The existing hysteresis; add a parameter when a task needs a hold band other than the re-arm band ([A hold with a band](#a-hold-with-a-band)) |
| A finite test: `isfinite()`, or two comparisons | Not measured: MinGW-w64's `isfinite()` converts a double to float, which `-Wfloat-conversion` reports; CI's MinGW build failed | Two comparisons (`ysig__finite()`), as ysp/timeline.h does ([Two compiler warnings](#two-compiler-warnings)) |
| `ysig_feed()`'s footprint mask and flag: set only by the call that uses them, or set to 0 at their declaration | Not measured: MSVC reports C4701 for them, an error under `/WX` in every Windows target; GCC 12.2 and clang do not | Set to 0 at their declaration ([Two compiler warnings](#two-compiler-warnings)) |

### Decisions: arms in the past and late input

| Option | Measured | Decision |
|---|---|---|
| An arm in the past: catch up on the input's ring, or run again from a checkpoint | Linux desktop, `-O2`, pinned to CPU 2, 2026-11-12, 27 nodes, window of 4 frames: one arm half a frame back 8.7 us at 1 kHz; 8 arms half a frame back with four 8 kHz devices 1.6 ms of a 16.7 ms frame. Not measured for the catch-up: it was right for one source with rising times only | A window of checkpoints, calls and ring writes, run again ([The window of checkpoints](#the-window-of-checkpoints), [An arm in the past: cost](#an-arm-in-the-past-cost)) |
| Room for the arms that wait: 32; a higher constant; or the graph's detects, 32 or more | Linux desktop, GCC 12.2, 2026-12-31, arena sizes ([The room for waiting arms](#the-room-for-waiting-arms)). With 32, the 33rd control that arms at a trial's onset fell back (`arm_past_full`). A constant of 512 (the most nodes): 220 KB more in a graph of one detect with a window. The graph's detects: 64 bytes more with 32 detects or fewer, 125 KB (2.5 %) at 250 | The graph's detects |
| Arms at one time as one group, so that one run again places them all | Not measured: a group is one arm and its state calls, so this changes R, its oracle and the exactness conditions. It would also cut the cost of a state change with many exits (player.md, "Late input: open") | Not taken |
| A checkpoint image's hit queue: 64 plus `catchup_calls`, or 64 | GCC 12.2, a 3-node graph, machine not recorded, recorded in git on 2026-11-13: with the full room, 4 frames and 1024 calls 1.55 MB, 8 frames and 2^20 calls 1.26 GB. The cut saves `catchup_frames` x `catchup_calls` x 96 bytes | 64; a checkpoint taken with more queued is not kept ([Memory of the window](#memory-of-the-window)) |
| Checkpoints: one at each frame, or spaced in input time | Not measured: one at each frame makes the window's span and the images' memory depend on the display's rate | Spaced by `catchup_ns / 8`, at most `catchup_frames` (1 to 8) images ([The window in time](#the-window-in-time)) |
| Late input: the player waits for complete input, the guard stops, or the header places it at its time | Linux desktop, i5-14500, the model's harness, 1,000 cases a run: with late reports kept in call order, the player (player.md, "Decisions: limits counted in frames") stopped on the guard in 24, 41 and 58 of 1,000 cases at 500 Hz for samples 5, 10 and 20 ms late, and the window's length did not change that. Not measured: a wait alone makes drawing lag by the lateness | The header places it at its time; the window bounds the lateness it absorbs. The player waits for complete input too ([Late input](#late-input)) |
| `desc.catchup_ns`'s default | Not measured: no device here has a measured input lateness, and devices_spec.md takes no latency from a manual | 50 ms: a 16 ms FTDI timer, a 20 ms LSL offset and one frame at 60 Hz. The player sets the lateness plus two frame periods when a role's device has a measured lateness ([The window in time](#the-window-in-time)) |
| A state call's let-in time: its group's `τ` for every class, or `N(F(c))` for a present or an ahead group | Not measured. The deciding case: d's arm at 19 waits (d's device's last report at 10), a present group [set d's level, arm e at 24] follows, then d's device reports 15 with a value that makes d's test false. At the group's `τ` the set lets d in at 24, and its hit at 19 is handed out, then voided | `N(F(c))`; a past group's calls at its `τ`; a plain disarm at `N` ([The let-in time of a state call](#the-let-in-time-of-a-state-call)) |
| A plain `ysig_disarm()`'s time: `N(F(c))`, or `N` at its call | Not measured. With `N(F(c))`: C2 armed at 100, the second hand's last report at 95, the first hand's at 100 or later, then the state ends; a disarm at 95 cancels C2's entry-now hit at 100 | `N`: a caller that passes no time never cancels an arm that R makes by `N`; `ysig_disarm_at()` is for callers that know the time ([The cancel, by key](#the-cancel-by-key)) |
| A hit that a late input voids: the split into `arm_hits_superseded` and `arm_hits_retracted`, or `late_hits_voided` whatever its time | Not measured: a late input voids a hit with no caller action, and the player takes hits at once to drive exits, so the trial can hold an exit that R does not have | `late_hits_voided`; the guard stops on it ([When R cannot be met](#when-r-cannot-be-met)) |
| R: rules 2 and 4 (input in call order, a past group after the last call it must follow), or the order by key of "Late input" | The oracle, 1,500 cases with nothing late (machine not recorded; recorded in git on 2026-11-15, for the header that kept input in call order): 658 cases differ between the two. By part: an input first at equal times 459, a state call at `N(F(c))` 412, pins resolved by moving 9 and 267, a frame or a settle at its onset 1,255 and 845, late feeds 754. The frame and settle numbers are large because the oracle feeds past a frame's onset before the frame call; the player feeds up to the onset first (`v2_feed()`) | The order by key; each difference is a rule of "Late input" ([R as an order by key](#r-as-an-order-by-key)) |
| 2 (b)'s exception, the order of the groups at G's `τ` that wait for one `L`: link K to H by footprints at any time | Linux desktop, i5-14500, GCC 12.2, Release, 8 processes, 2026-11-14, the oracle, seed 20261114, 3,000 cases: 21 % more `arm_unverified` in right cases, against 2.7 % more with R's order at `L` | Not taken: R's order at `L` ([Exactness](#exactness)) |
| 2 (b)'s exception: link K to H by footprints through arms at G's `τ` | The same run: 15 % more in right cases, against 2.7 % more with R's order at `L` | Not taken |
| 2 (b)'s exception: R's order at `L` (each arm lets in the waiting groups at its time that meet it, by call order) | The same machine and date, the oracle at 3,000 cases on seeds 777001 to 777016 and 20261114: right cases with a count 26,324 to 26,612 of 34,118, counts 75,050 to 77,067 of 1,238,987 arms (6.06 % to 6.22 %, 2.7 % more); at 20,000 cases on seed 31415, 6.13 % to 6.30 %. Without it, case 1061 of seed 777016 handed out a hit that R does not have, with no count | Taken; up to 32 groups at one `τ` for one `L(G)`, else G is counted |
| `N(G)` for Exactness: in the header's log order, or in R's key order | Linux desktop, the oracle, mode 4 with A's checks, seed 20261115, 3,000 cases: `arm_unverified` in right cases rose from about 2.7 % of made groups to about 7 %, and every case that a graph with no window cannot run, other than its reasons 6 and 8, is counted | Key order (ruling 4) ([Ruling 4: counts](#ruling-4-counts)) |
| `N(G)`: any input at `τ`, or only one whose footprint meets `F(G)` | Linux desktop, the oracle at ctest's switches, seed 20261115, 3,000 cases: the cases a graph with no window cannot run counted 778 of 784 with any input and 784 of 784 by footprint (late generator on), 789 of 792 and 792 of 792 (off); no wrong case with no count either way | By footprint (ruling 4) ([Ruling 4: counts](#ruling-4-counts)) |
| Condition 3's table of armed detects (`w->lr`) | Not measured: no reader, and its overflow at 32 armed detects counted an `arm_unverified` that no shape needed | Removed ([Exactness](#exactness)) |
| A late input before a plain disarm: count `late_unverified` at once, or when the next arm closes the disarm's gap with no input | `trial_fixation_check --sim --latency-ms 2` with a plain disarm counted 12 at once, 0 at the next arm; the player's guard stops on that count | When the next arm closes the gap ([A plain disarm after a frame](#a-plain-disarm-after-a-frame)) |
| The count at once with state calls after the disarm | Linux desktop, 2026-12-16: with it removed, the oracle at seeds 20261123 and 20261115, late generator off, has no wrong case with no count (1,096 wrong, 792 by `arm_unverified` or `late_unverified`; 1,069 wrong, 764) and the same right cases with a count | Kept: removing it changes ctest's counts ("Not done") |
| A frame ahead of its samples, option A: test the key before the footprint in the scan | Linux desktop, `-O3`, pinned to CPU 2, the fixation harness, lead 17 ms, p50, 2026-12-16: 1 kHz 10.1 to 6.1 us, 2 kHz 30.4 to 17.4 us (the prototype: 10.2 to 6.1 us, 30.2 to 17.4 us); the same placement, digest, hits and counts | Taken: a reorder of three tests with no side effects ([A frame ahead of its samples](#a-frame-ahead-of-its-samples)) |
| Option B: start the scan where the last late unit of one footprint went (the late hint) | The same runs, with A: 1 kHz 3.9 us, 2 kHz 8.9 us, about linear in the rate; the same placement, digest, hits and counts | Taken, inside one `ysig_feed_n()` batch: `ysig__late_place()` sets the hint only in a batch and clears it at its own start, and the batch's end clears it |
| The late hint: across calls, or for one batch only | Linux desktop, 2026-12-16: with the hint set outside batches, the oracle at seed 20261123, late generator off, built with `YSIG_DEBUG_LATE_HINT`, stops at its first case with a wrong place | One batch: outside a batch other calls move the log below the hint |
| Option C: key a frame at its poll and carry the onset as data | Not measured: it removes the late calls; holds then complete at the poll, not the onset, and the ties at one time (ruling 5), `late_frames`, the frame rows, the player's exit timing and the oracle's B change | Not taken: a semantics change ("Not done") |
| Option D: a cap on the late samples placed in one feed; the rest go at R's end with a count | Not measured: past the cap, exactness becomes a count that the guard stops on; it cuts the worst case, not the common one | Not taken |
| Option E: a smaller footprint for a frame (only the nodes with a frame-rate view, a hold clock or a frame-rate detect) | Not measured: fewer candidates in the scan, but it changes which group a frame lets in (ruling 5), so it changes R | Not taken |
| Check `ysig_disarm_at()`: the oracle's B (a header with no window and no `ysig_disarm_at()`), or hand-derived spec cases and a second B, the header with a zeroed window | Not measured: with no window the header places nothing, and `ysig_disarm_at()` there is a disarm at `t` made at its call, with the cancel test against the waiting arms and the arm's end at `t`, the same two steps a plain disarm takes | Spec cases (`tests/adapt/sig_arm_spec_cases.c`), and the second B for cases that call `ysig_disarm_at()` only: it shares the header's code, so it is less independent |

## Measurements

### Cost

On the Linux desktop (i5-14500, Debian 12, liquorix 6.11, GCC 12.2 at
`-O3`, Release, nothing else running), `examples/sig/bench.c` runs 60 s
of input: four raw mice at 8 kHz each into a 32-node graph (the
visuomotor and bimanual graphs side by side, widened: four integrators,
four hands in cm with rings of 4096, a split mapping and a mean, two
cursors, two speeds, a second-order low-pass, a velocity, two emits, a
sample record, 7 + 7 sines times a channel, a tracking error with a
frame-rate detect, a distance detect, a bind). One run pinned with
`taskset` to a performance core (CPU 2) and one to an efficiency core
(CPU 14). "Per sample" is a frame's feeds and the drains of its derived
events and hits, over its 533 samples; "a frame" is 533 samples, two
`ysig_value_at()` reads and one `ysig_frame()`.

| Core | Per sample: mean, median, p99 | `ysig_frame()`: median, p99, max | Two `ysig_value_at()`: median, p99 | A frame, median |
|---|---|---|---|---|
| P-core, 2026-11-09, an early build: no window, no late placement, no source code test | 145.4 ns, 144.4 ns, 179.0 ns | 287 ns, 492 ns, 2.70 us | 107 ns, 170 ns | 77.4 us |
| E-core, 2026-11-07, an earlier build: as the row above, and its detect output carried no time, tier or sources | 276.4 ns, 275.6 ns, 309.4 ns | 551 ns, 1.55 us, 3.16 us | 152 ns, 256 ns | 147.6 us |

These rows are early builds; the next paragraph gives the bench on a current build.
Unpinned, the scheduler puts the run on either kind of core. The worst
median, 147.6 us a frame on the E-core, is under 0.9 % of a 16.7 ms
frame at 32,000 samples a second; the budget (a trial's frame work in
one frame) holds with room.

With the late hint in the header (2026-12-16; 15 s of input, pinned,
load average 1.4 from other work, no late call in the bench): 217.9 and
217.9 ns a sample (median); a build without the hint 210.6 and 212.0 ns.
The bench makes no late placement (a counter in `ysig__late_place()`
reads 0), and the hot functions have the same sizes; `ysig_feed()`
starts at another address. Built with `-falign-functions=64`, the build
without the hint gives 215.6 and 215.5 ns and the build with it 214.2
and 214.4 ns: the difference is the code's placement, not its work.

The bench's arena is 1,644,640 bytes with an early build of 2026-11-07 with no window and none of the later ops; the arena with the current header is not measured. Most of it is history: five rings
of 4096 values of 64 bytes (the four hands and one cursor), 1,310,720
bytes. The three velocity and speed rings of 256 values are 49,152
bytes; the 32 nodes, their values and the schedules are the rest. Not measured: the
Windows development machine, Tracy zones per op.

No allocation after open: the test renames `malloc`, `calloc`, `realloc`
and `free` before the implementation, so a call fails the link; the bench
counts this program's allocator calls during the 60 s run (glibc).

### Stack

GCC 12.2 `-fstack-usage`, x86-64, `-O2` and `-O0`, 2026-11-16:
`ysig_open()` 14,048 bytes, `ysig_check()` 13,936
to 13,968, `ysig_arena_size()` 13,952; a waiting group's let-in
(`ysig__wait_place()`, 10,736 to 10,864, and `ysig__wait_blk()`, 10,432 to
10,496), reached from `ysig_feed()`, `ysig_frame()`, `ysig_arm()` and the
state calls, and called again for each group that a let-in lets in
(transitively). Every other function is under 1.4 KB. A thread with a
small stack (an audio callback, an embedded task) must have room for
these; the depth of the nested let-ins is not measured.

### The diagnostics against R

Two reduced cases, the header's calls against R's calls on a graph with
no window (2026-11-14). In the first, every node's value agrees, and so
does every entry's time in every node's ring at the end (all entries of
all rings printed and compared), but the graph with no window evaluates
node 9 with its stale value twice more: `history_skipped` 18 against
the run again's 16. In the second, every value agrees, and
`time_clamped` is 1 against 2 after call 19, where ahead groups with a
recenter of role 0 at 0.377 ms go in at the input at 8.953 ms.

### An arm in the past: cost

Linux desktop (i5-14500, GCC 12.2, `-O2`, pinned to CPU 2, 1-minute load
0.45, 2026-11-12), a graph of 27 nodes (a pen with a 4,096 ring, an
affine cursor, a speed, 8 detects each with a latch and a peak, every
node with a 4,096 ring), window of 4 frames:

| Input | `ysig_frame()` median, no window / window | One arm half a frame back | One arm 2.5 frames back | 8 arms half a frame back |
|---|---|---|---|---|
| 1 device, 17 samples a frame (1 kHz) | 0.2 / 0.6 us | 8.7 us | 25.1 us | 69.6 us |
| 4 devices, 133 samples a frame each (8 kHz) | 0.2 / 1.0 us | 202.7 us | 612.3 us | 1,621 us |

### The window's arena

Arena size of the first window build with each checkpoint image given the live
queue's room (64 plus `catchup_calls` hits and their sequence numbers,
96 bytes each), which the header cuts to 64 hits. GCC 12.2, a 3-node
graph; the machine is not recorded, and git records the numbers on
2026-11-13:

| Window (frames, calls) | Images with the live queue's room |
|---|---|
| 4, 1024 | 1.55 MB |
| 4, 16384 | 14.1 MB |
| 8, 2^20 | 1.26 GB |

### The room for waiting arms

`ysig_arena_size()`, one source and n regions (a distance and a detect
each), GCC 12.2, x86-64, 2026-12-31. The window: 8 images, 1,024 calls,
16,384 ring writes, final rows.

| Detects | No window, room for 32 | No window | Window, room for 32 | Window |
|---|---|---|---|---|
| 1 | 30,336 | 30,400 | 2,623,952 | 2,624,016 |
| 32 | 62,448 | 62,512 | 2,906,304 | 2,906,368 |
| 33 | 63,456 | 63,760 | 2,915,120 | 2,915,664 |
| 100 | 135,936 | 154,224 | 3,527,120 | 3,561,728 |
| 250 | 311,568 | 384,000 | 4,906,720 | 5,031,472 |

### The player's arms

Measured on the player of 2026-11-13 (the Linux desktop, Release, a scratch build with counters in sig.h's public
calls). That build of sig.h classed groups by `N`, the input time of
every node, and kept input in call order: it had neither the order by
key nor the classes by footprint of "Late input", so the classes below
are not the current header's. The harness: seeds 42001 to 62000
(19,999 cases) and `GEN_MULTI=1` 19001 to 24000 (4,999); a line per
player run that opened a graph and exited (10,791 and 2,500). Its
generator makes no recenter and one pointing role, so the recenter and
pin rows are 0 by construction there; `player_test.py` (56 cases, its
recenter shapes too) and the two 3.18 examples cover them.

| Count | Harness single | Harness multi | `player_test.py` | Visuomotor, bimanual |
|---|---|---|---|---|
| Arms | 309,893 | 141,938 | 598 | 800, 148 |
| Past / present / ahead | 230,877 / 64,506 / 14,510 | 86,638 / 36,533 / 18,767 | 229 / 356 / 13 | 320 / 480 / 0, 16 / 132 / 0 |
| Ahead by: up to 1 ms / 5 ms / 17 ms / more | 2,325 / 4,334 / 7,851 / 0 | 4,507 / 1,643 / 12,617 / 0 | 2 / 7 / 4 / 0 | 0 |
| Arms at a mark's onset (recenter, then the until) / of them ahead | 0 / 0 | 0 / 0 | 3 / 0 | 0 / 0 |
| A recenter in a past group (it would move back) | 0 | 0 | 0 | 0 |
| A set or disarm in a past group | 0 | 0 | 0 | 0 |
| An arm made with an earlier time while an ahead arm waits (an exit before `τ`; same detect) | 0 (0) | 0 (0) | 0 (0) | 0 |
| Arms still waiting at the next barrier (canceled by rule 3) | 108 in 61 runs | 10 in 8 runs | 0 | 0 |
| Past arms that would pin | 0 | 0 | 0 | 0 |

So, on these runs of that build: no take moves a recenter back, no group carries a
set, no exit comes before a waiting arm's time, and nothing pins. The
change the player meets is the waiting itself: 33,277 ahead arms in the
harness and 13 in `player_test.py`, every one at most 17 ms ahead, and
118 in the harness that a barrier would cancel.

### Ruling 4: counts

`N(G)` in R's key order against the header's log order (the oracle,
mode 4 with A's checks, seed 20261115, 3,000 cases, the Linux desktop,
2026-11-15): `arm_unverified` in right cases rose from about
2.7 % of made groups (log order) to about 7 % (key order), and the cases
a graph with no window cannot run, other than its reasons 6 and 8, are
all counted.

`N(G)` by footprint against any input at `τ` (the oracle at ctest's
switches, seed 20261115, 3,000 cases, the Linux desktop, two oracle runs
at once): the cases a graph with no window cannot run counted 778 of 784
with any input and 784 of 784 by footprint with the late generator on,
789 of 792 and 792 of 792 with it off (`OFF=l`); wrong cases with no
count 0 either way. `arm_unverified` in right cases rose from 2,471 to
2,675 counts over 30,783 made groups (8.0 % to 8.7 %), and from 3,383 to
3,706 over 40,691 (8.3 % to 9.1 %) with `OFF=l`. With 2 (b)'s exception
in the retest at a new `L` and 2 (c) at a cancel by key too (ctest,
`-j 6`, load about 2): 2,693 and 3,728. Seeds 20261121 and 20261122,
1,000 cases each, late generator on and `OFF=l`, without and with those
two: the cases a graph with no window cannot run counted 246 of 246, 258
of 258, 250 of 251 and 263 of 266 without, all of them (246, 258, 251,
266) with; 0 wrong with no count; right-case counts 810, 1,290, 951,
1,120 without, 886, 1,401, 1,039, 1,195 with (made groups 10,467,
14,692, 11,146, 13,942).

### Exactness: the cost of condition 4

The count of condition 4 where the log lost G's gap (the oracle at
ctest's switches, seed 20261115, the Linux desktop, 2026-11-16):
counts in right cases rose from 2,788 to 2,799 of 31,205 made groups
with the late generator on, and from 4,017 to 4,063 of 43,438 with
`OFF=l`: 0.3 % to 1.1 % more.

### The oracle: counts in right cases

The oracle with ctest's switches and `SIG_ORACLE_PRED_TARGET=1`, 3,000
cases a seed, the late generator on and off (Linux desktop, i5-14500,
GCC 12.2, `-O2`, one run at a time, 2026-12-15; the header without the
late hint, which gives the same lines but for one case, noted below).
"B cannot run" are the cases that a graph with no window cannot run as
R; "Wrong" are the cases where the header differs from R, split by the
count that marks them; "Right cases with a count" are the cases where
the header gives R and still counts:

| Seed | Generator | B cannot run (counted) | Wrong (by `arm_unverified`; by another count; none) | Right cases with a count (counts over made groups) | Time |
|---|---|---|---|---|---|
| 20261115 | on | 746 (746) | 1,387 (985; 402; 0) | 717 of 867 (2,793 of 31,489) | 43 s |
| 20261115 | off | 722 (722) | 1,069 (767; 302; 0) | 1,047 of 1,209 (4,279 of 45,350) | 42 s |
| 20261123 | on | 732 (732) | 1,407 (1,019; 387; 0) | 712 of 861 (2,795 of 31,220) | 41 s |
| 20261123 | off | 685 (685) | 1,096 (793; 303; 0) | 1,069 of 1,219 (4,404 of 45,907) | 42 s |
| 20261124 | on | 735 (735) | 1,358 (1,002; 356; 0) | 753 of 907 (3,119 of 33,233) | 54 s |
| 20261124 | off | 689 (689) | 1,132 (846; 286; 0) | 984 of 1,179 (3,959 of 43,261) | 33 s |

No made group that the predicate flags is without a count. With the
late hint, seed 20261123 with the generator off has 1,096 wrong (792;
304; 0): one case moves from `late_unverified` to `late_hits_voided`.
The `feed_n` mode (1,000 cases): 451 wrong (310; 141; 0), 226 of 280
right with a count, 3 cases where the batch counts fewer than the events
one at a time.

### The batch against per-event feeding

Checked on 2026-11-15 (Linux desktop, i5-14500, GCC 12.2, no other
load):

- The oracle, `SIG_ORACLE_FEEDN=1` (one graph fed per event,
  one in batches of 1 to 8, compared after each batch and each other
  call), seeds 20261115, 20261123, 20261124, the late generator on and
  off, 1,000 cases each: no batch that did not fit, and in 14 cases a first difference, each a count, batched
  lower (`late_hits_voided` 8, `late_frames` 6). A variant that reports
  every count at every compare: where the void counts differ, the sum is
  never higher; the case above (20261123, case 110) is the only one where
  a void count is higher. After a count differs, the per-event graph has
  handed out one hit more in 7 cases, each a hit it voided and handed
  out again.
- A scratch search (two-node graph, random feeds, arms, disarms, sets,
  `ysig_disarm_at()` and batches): 5,000,000 sequences, no count of a
  fallback, `late_frames`, the voided-hit sum or `arm_ahead_canceled`
  higher batched.
- The model harness (`tests/model/diff.py --extra=--test-feed-each`
  against batches), 1,000 cases each at 60 and 500 Hz, 0 and 10 ms late:
  `trials.csv`, `events.csv`, `frames.csv`, the streams and
  `session.json` equal in every case that ran (836 or 837; the rest the
  loader refuses), the `sig_arms` counts equal. Its cases have one role,
  equally late, so no report is late to sig.h (`late_input` 0): this
  checks the player's order, not the window's run again.

### A frame ahead of its samples: cost

The harness (outside the tree): the fixation graph (source, lowpass at
30 Hz order 1, distance, two detects, bind), samples of one eye, frames
every 16.667 ms. At each poll it gives one `ysig_feed_n()` of the
samples up to the poll, then a frame with its onset a lead ahead of the
newest sample and the poll at that sample. Trials of 0.9 s arm "held",
then "broke" at the hit. `catchup_frames` 8, `catchup_ns` from the
player's rule (58 ms). Linux desktop (i5-14500), GCC 12.2 `-O3`, pinned
with `taskset -c 2`, 30 s of virtual time. Feed and frame together, p50,
microseconds.

Options A and B (2026-12-16, load average 1.8 from other work on the
machine. The harness, rebuilt from its description, gives the lead
table's numbers below again: 10.13 and 10.16 us at 1 kHz with a 17 ms
lead (10.17 in the table), 30.4 us at 2 kHz (30.2), 1.56 us with no lead
(1.58); the six builds of a line run one after the other in the order
neither, A, A and B, A and B, A, neither; each cell the two runs):

| Rate, lead | Neither | A | A and B |
|---|---|---|---|
| 1 kHz, 0 ms | 1.56, 1.56 | 1.56, 1.55 | 1.56, 1.56 |
| 1 kHz, 5 ms | 5.70, 5.72 | 4.40, 4.39 | 3.81, 3.81 |
| 1 kHz, 17 ms | 10.13, 10.16 | 6.10, 6.10 | 3.86, 3.87 |
| 2 kHz, 5 ms | 14.08, 14.06 | 9.73, 10.57 | 7.15, 7.08 |
| 2 kHz, 17 ms | 30.36, 30.39 | 17.37, 17.44 | 8.85, 8.77 |

Each option measures better than the one before it at every lead, and
the spread between two runs of one build is smaller than each step. At
a 17 ms lead the cost grows about linearly with the rate (3.9 to 8.8 us
for twice the samples), as the prototypes gave (3.8 and 8.8). The
digest, the hits and every count are the same in all runs and in
twelve configurations (0.5 to 2 kHz, leads 0 to 70 ms, tracker latency
0 to 10 ms; at 70 ms 5,419 samples count `late_far` in each build).
The prototypes of A and B gave the same digests as the header in seven
harness configurations (0.5 to 2 kHz, leads 3 to 70 ms, tracker latency
0 to 10 ms) and the same output as the header in the oracle's `feed_n`
mode (1,000 cases).

The lead, without A and B (2026-12-15, load average 0.1 to 0.8):

| Lead, ms | 0 | 2 | 5 | 10 | 17 | 20 | 34 | 45 | 55 | 70 |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 kHz | 1.58 | 4.54 | 5.77 | 7.69 | 10.17 | 10.63 | 9.64 | 8.28 | 7.82 | 7.92 |
| 2 kHz | 2.93 | | 14.13 | | 30.20 | | | | | |

The frame call is about 0.2 us; `ysig_feed_n()` is the rest. Past a
20 ms lead the cost falls: a lead L leaves `catchup_ns` minus L of
samples in the window. At 70 ms the lead is larger than the window, and
5,508 samples counted `late_far`.

`perf` without A and B (cycles, user space), lead 17 ms: at 1 kHz
`ysig__fp_entry()` 33 %, `ysig__late_place()` 19 %, the runs 7 %; at
2 kHz 44.5 % and 20 %. Built with `-fno-inline`, `ysig__late_place()` and
what it calls are 58 % inclusive, the runs again 14 %, the feed 18 %,
checkpoints under 2 %.

### The fixation check: filter delay

Delay of each hit past the true time, ms. `--sim` (virtual time, so the
delays do not depend on the machine; recorded in git on
2026-12-15), pass 0 (no
noise), 1 kHz unless stated. "Held": an 8 deg jump to 0.36 deg from the point,
minus the entry plus 0.3 s. "Held after 20 deg": a jump back from 20
deg. "Broke": a jump from 0.22 deg to 5.83 deg, minus the jump.

| Filter | Held | Held after 20 deg | Broke |
|---|---|---|---|
| None | 0.33 | 0.00 | 1.00 |
| None, 2 kHz | 0.33 | 0.00 | 0.50 |
| 100 Hz, order 1 | 2.33 | 3.00 | 1.00 |
| 60 Hz, order 1 | 4.33 | 6.00 | 2.00 |
| 30 Hz, order 1 | 8.33 | 12.00 | 3.00 |
| 30 Hz, order 1, 2 kHz | 8.33 | 12.00 | 3.00 |
| 15 Hz, order 1 | 16.33 | 24.00 | 6.00 |
| 60 Hz, order 2 | 7.33 | 9.00 | 4.00 |
| 30 Hz, order 2 | 14.33 | 20.00 | 8.00 |
| 15 Hz, order 2 | 29.33 | 40.00 | 15.67 |

The formula gives 8.17 ms for the 30 Hz "held" step (288 px to 13 px,
level 72 px) and 2.76 ms for its "broke" step. The rest is the sample
grid. In pass 1 (6 px noise, 5 % dropout, 5 ms latency) each hit is
within 1 sample of pass 0.

### The fixation check: noise near the edge

`--sim --edge` puts the gaze a set distance inside the region's edge,
with 6 px of noise (standard deviation, each axis, each eye), 5 % dropout
and 5 ms latency, 20 trials per distance. The table gives the trials that
held within the 2 s timeout and the mean delay past the entry plus 0.3 s,
ms. "held" has the example's hysteresis, 18 px. Linux desktop, both
eyes emulated, 2026-12-15.

| Filter | 24 px | 16 px | 12 px | 8 px | 4 px | 2 px |
|---|---|---|---|---|---|---|
| None | 20, 0.7 | 20, 0.7 | 20, 0.8 | 20, 0.9 | 20, 9.3 | 20, 5.7 |
| 60 Hz, order 1 | 20, 6.3 | 20, 7.4 | 20, 8.1 | 20, 9.0 | 20, 11.0 | 20, 12.9 |
| 30 Hz, order 1 | 20, 12.5 | 20, 14.9 | 20, 16.1 | 20, 18.1 | 20, 22.0 | 20, 26.3 |
| 15 Hz, order 1 | 20, 24.2 | 20, 28.6 | 20, 31.9 | 20, 36.2 | 20, 42.3 | 20, 51.3 |
| 30 Hz, order 2 | 20, 20.0 | 20, 22.2 | 20, 23.9 | 20, 27.2 | 20, 32.0 | 20, 36.2 |
| 15 Hz, order 2 | 20, 40.9 | 20, 45.8 | 20, 49.5 | 20, 55.0 | 20, 63.1 | 20, 72.7 |

Every distance holds, and the delay is the filter's (as in "Choose the
cutoff") plus the time the noise keeps the filtered gaze out of the
region before it first comes in.

### The fixation check: cost

The signal path a frame (feed, frame, `ysig_detected_to` and the exits),
microseconds, p50 (p99, the largest of the runs). Linux desktop, i5-14500, Release (`linux`
preset, `-O3`), governor `performance`, load average 0.3 to 0.7, pinned
to one core (`taskset -c 2`), virtual clock, frames back to back at
60 Hz on the SIM display, `catchup_frames` 8; 3 to 5 runs, the range of
p50 under 1 %, 2026-12-15. The example fed one eye, and the header had
neither the hold band nor the late hint.

| Configuration | Events a frame | Latency 0 | Latency 2 ms | Latency 5 ms | Latency 10 ms |
|---|---|---|---|---|---|
| 1 kHz, 30 Hz order 1 | 17 | 1.85 (6.4) | 4.96 (10.4) | 6.16 (15.1) | 9.04 (13.7) |
| 2 kHz, 30 Hz order 1 | 33 | 3.35 (10.2) | 10.4 (19.0) | 14.5 (24.3) | 24.0 (38.5) |
| 1 kHz, no filter | 17 | 1.70 (6.0) | | 5.78 (9.7) | |
| 2 kHz, no filter | 33 | 3.06 (9.5) | | 13.8 (20.9) | |
| 1 kHz, 30 Hz order 2 | 17 | 1.97 (6.5) | | 6.24 (11.9) | |
| 2 kHz, 30 Hz order 2 | 33 | 3.56 (10.0) | | 14.7 (24.5) | |

The columns with latency also have 6 px noise and 5 % dropout. The
largest frame in any run was 41 us.

With both eyes fed and the source taking the left by code (the hold
band in the header, not the late hint; 2026-12-15): 33.4 events a frame
at 1 kHz (16.8 with one eye), and 3.43 us p50 at latency 0, against
1.86 us for one eye in a run the same day. An event that no source takes
costs about 95 ns in `ysig_feed_n()` (the feed's fit test and the
output's final pass, per event).

On 2026-12-16, the same conditions, two runs of each build: pass 0 (no
latency) 2.02 to 2.03 us p50 a frame both with and without the late
hint. The hint cannot change pass 0, which has no late call, so the
build without the hint gave 3.43 us on 2026-12-15 and 2.02 us on
2026-12-16 at latency 0: the two days disagree, and the cause is not
known. Pass 1 (6 px noise, 5 % dropout, 5 ms latency): 4.56 and 4.61 us
with the hint, 6.38 us without it.

A frame loop's lead (17 ms at 60 Hz), the signal path a frame, p50
(p99), microseconds, measured with the example's first build
(2026-12-15): it fed one eye, and the header had neither the
hold band nor the late hint:

| Run | 1 kHz | 2 kHz |
|---|---|---|
| `--sim --latency-ms 17 --noise 0 --dropout 0`, pinned | 12.6 (18.3) | 38.0 (47.8) |
| A window, X11 at 60 Hz, latency 0, not pinned, 351 frames | 20.0 (41.5) | 53.2 (83.4) |

Both fit a 2 ms frame (500 Hz). Every such frame also counts in `late_poll` (in the window, 345 of 351
frames, at most 18 ms). Under AddressSanitizer (`sanitizers` preset) the
`--sim` 1 kHz, 2 ms case costs 64 us p50.

### Byte-identical ports: the runs

Linux desktop, GCC 12.2, Release, 2026-11-07, an early build. Each
port's CI `--sim` runs against the data files of the program before the
port:

| Run | Files | Result |
|---|---|---|
| `trial_visuomotor --sim` | data, trajectory | identical |
| `trial_visuomotor --sim --sdl-mouse --gradual --endpoint-only` | data, trajectory | identical |
| `trial_bimanual --sim`, 4 mappings and perturbations | data, reaches, track, freq (16 files) | identical |

`trial_bimanual --sim` (14 virtual minutes, about 1.7 million hand
reports) took 424 to 426 ms of wall time on the Linux desktop's P-core,
against 336 to 337 ms for the hand-written arithmetic (three runs each):
about 50 ns a report for the graph.

### Zones in the player

Linux desktop (i5-14500, GCC 12.2, Release, pinned to CPU 2, the trace
ring attached, 2026-11-11), the player's `--sim` on the 3.18 examples:
`sig.frame` median 0.51 us (visuomotor, 57 nodes) and 0.56 us (bimanual,
53 nodes); `sig.samples` median 0.02 us and 15.10 us a frame (bimanual
feeds two mice into two graphs). A zone pair with the trace ring
attached costs 51 ns on this machine (`rt_ring_bench` B5, the same day),
against 9 ns a node in that `ysig_frame()` (0.51 us over 57 nodes).

## Not done

- **A derived-event flag.** `ysp/input.h` would need
  `#define YIN_DERIVED 0x20u /* made by a signal path from other events:
  device is the node, code its sources */` in its flags (0x20 is free),
  a row in THE EVENT, and a version bump. Then the emit node sets it, and
  a log or the collector's ALL mode can skip or keep derived events.
- The ops `rectify`, `envelope`, `curve` and `units`; the `pose` type;
  prediction; a stream-sample source (`ysig_stream_sample` is defined, not
  read); the JSON loader; the rig profile's adapter block; a Tracy zone per
  op.
- A dataset glue: a record row goes to `desc.on_row`, and the program
  writes it (to `yds_stream()` or its own file).
- Bindings: no Python or MEX binding yet.
- A re-arm stamped before a hit detect's last ring entry cannot push an
  entry, so `ysig_value_at()` after it reads the old value (live reads
  are correct). An arm at or after the last entry is correct.
- The layout's size_t overflow check (`ysig_check()` refuses such a
  graph, so `ysig_arena_size()` is never 0 for a graph the check takes)
  is not tested: it needs a 32-bit build (a 64-bit size_t holds the
  largest graph).
- A frame-rate form of integrate, lowpass, velocity, speed, delay, peak
  and silent (on a generator or a channel alone).
- A second latch inside one trial (D18: "until a task needs it"): a
  `latch` holds until the next reset.
- `ysig_recenter()` through an `affine` or a filter in the adapter: it
  refuses them ("Why the header has these parts").
- Keying a frame at its poll (option C, "Decisions") removes the late
  calls of a frame loop; it is a semantics change.
- The count at once of a late input before a plain disarm with state
  calls after it (`late_unverified`): the oracle finds no wrong case
  that needs it ("A plain disarm after a frame"). Not removed: that
  changes ctest's counts.
- A fix for a plain disarm that a let-in group's placement moves below
  its gap's start ("A plain disarm after a frame"): `arm_unverified`
  counts the case.
- The eye adapter in the rig file and the player runs with ysp/eye.h's
  mouse emulation and `--sim`; not run with a real tracker.
- The default `catchup_ns` until a rig's devices have a measured input
  lateness.
- Not run: macOS, a window, a real device, a photodiode. MSVC: the
  compile checks and the test in CI only.
