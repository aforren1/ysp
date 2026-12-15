# ysp.timeline Python binding

A CPython extension for the [ysp/timeline.h](../../../include/ysp/timeline.h)
single-header library: events, tracks and tweens on a frame clock. Use it
in a PsychoPy experiment that draws its own stimuli. Build a trial (events,
channels, keyframes, tweens with eases, sequences), then on each frame
evaluate it at the frame's predicted onset and read the channel values,
the fields and the events that landed on the frame, with their landing
records.

The extension uses the **Limited API / stable ABI**
(`Py_LIMITED_API = 0x030B0000`), so one `ysp/timeline.abi3.so` works on
CPython 3.11 and later. It has no run-time dependencies. The wheel ships a
type stub (`ysp-stubs/timeline.pyi`), so mypy, pyright and editors check
and complete the calls, the enum members included
([docs/bindings.md](../../../docs/bindings.md#type-stubs)).

The distribution is `ysp-timeline` and the module is `ysp.timeline`. `ysp`
is a [PEP 420](https://peps.python.org/pep-0420/) implicit namespace
package (no `__init__.py`), so `ysp-timeline` installs alone or next to the
other `ysp-*` distributions.

## How to install

From this directory:

```sh
uv pip install .                    # build and install an abi3 wheel
```

In a development tree, setup.py finds `ysp/timeline.h` in the repository's
`include/` directory. An isolated build (an sdist or a cibuildwheel run)
sees only this directory. Copy the header into `include/ysp/` next to
`setup.py` first:

```sh
mkdir -p include/ysp include/share && cp ../../../include/ysp/timeline.h include/ysp/
cp ../../../bindings/share/ysp_enum.h ../../../bindings/share/ysp_enum_py.h ../../../bindings/share/ysp_buf_py.h \
   ../../../bindings/share/ysp_share.h ../../../bindings/share/ysp_timeline_api.h include/share/
uv build --sdist
```

## How to run a trial in a frame loop

```python
import ysp.timeline as ytl
from ysp.timeline import Ease, Kind

TRIAL = 1                                          # a base: the trial clock
tl = ytl.Timeline(["fix", "grating", "contrast"])
dot = tl.field((0.0, 0.0))                         # a position tweens write

q = tl.seq(TRIAL)                                  # a cursor at trial time 0
q.on("fix").wait(0.5).off("fix").on("grating").trigger(12)
q.to("contrast", 0.5, duration=0.1, ease=Ease.COSINE)      # the cursor stays
q.to(dot, (300, 0), duration=0.6, ease=Ease.CUBIC_OUT)
q.wait(0.6).then("contrast", 0.0, duration=0.1, ease=Ease.COSINE).off("grating")

period = win.monitorFramePeriod
next_onset = win.flip() + period
tl.anchor(TRIAL, next_onset)                       # trial time 0 is this frame
for frame in range(80):
    fired = tl.evaluate(next_onset, period, frame)
    fix, grating, contrast = tl.values             # float32, written in place
    x, y = dot.value
    ...                                            # set the stimuli, draw
    for e in fired:
        if e.kind == Kind.TRIGGER:                 # e.kind is an int; it equals the member
            port.write(e.code)                     # e.target: the trigger channel
        log(e.id, e.frame, e.residual_ns)          # where it landed, exact ns
    next_onset = win.flip() + period
```

Every time is seconds. The timeline reads no clock: give it the predicted
onset of the frame you are about to draw, on the clock your flips are
stamped with. Each landing record (`Event`) gives `time`, `onset` and
`residual` in seconds and `time_ns`, `onset_ns` and `residual_ns` as exact
integers.

To run the same trial again, anchor its base at time 0 again:
`tl.anchor(TRIAL, next_onset)`. Every event fires again and every tween
replays, bit for bit. To start a trial at a later point without the events
before it, use `tl.skip(TRIAL, next_onset, t)`. Between trials,
`tl.clear(TRIAL)` and build the next one.

## Reference

`Timeline(channels=0, *, initial=None, events=1024, keys=1024, fields=64,
tweens=256, lead=0.0)`: `channels` is a count or a list of names (at most
`MAX_CHANNELS`, 1024 in this build), `initial` a list or a dict by name.
`events`, `keys`, `fields` and `tweens` size the pools the header uses.
`lead` is the fraction of a period an event may land early: 0 is the
header's default, half a frame (the nearest frame); `LEAD_NONE` never lands
early. A channel argument is an int or a name.

| Call | What it does |
|---|---|
| `evaluate(onset, period=0, index=None)` | The frame. Returns the fired `Event`s in RT order (the empty tuple when none). `index` defaults to the count of evaluates. |
| `values` | A float32 memoryview of the channel values (no copy). `numpy.frombuffer(tl.values, numpy.float32)` is a live view. |
| `value(ch)`, `channel(name)`, `channels` | One value, a name's index, the names. |
| `value_at(ch, onset, period=0.0)` | A channel's value at a slot of the last evaluated frame (a sub-frame: its onset and the slot's period), read as the evaluate reads it; changes nothing (`ytl_value_at()`, SLOTS in the header). For a frame-locked tag, pass onsets on the vblank grid, `t0 + (vblank - vblank0) * T + k * slot`. |
| `anchor(base, rt, bt=0)`, `pause`, `resume`, `stop`, `skip(base, rt, bt)` | Base clocks: run, freeze, seek without firing. |
| `rate(base, rt, num, den=1)`, `get_rate(base)` | An exact rational rate from `rt` on. |
| `base_time`, `rt_time`, `window`, `next_due`, `horizon`, `clamped`, `lead` | Queries; `None` where the header answers false. |
| `add(time, kind=Kind.MARK, *, base, target, value, code, user)`, `add_many([dict])` | Raw events; `kind` is `Kind.MARK`, `TRIGGER`, `ONSET`, `OFFSET` or `SET`, or a user kind, `Kind.USER` (16) or `Kind.user(n)` (16 + n, `n` 0 to 239). A bare int is refused. |
| `remove(id)`, `prune(base)`, `clear(base)` | Delete events (and tracks and target tweens for `clear`). |
| `events(base)`, `find(id)`, `peek(base, start, end)` | The record; the pending events of an RT window (for sound). |
| `set_keys(ch, base, keys)` | Keys are `(t, v)` or `(t, v, ease)`, an ease an `Ease` member or `(x1, y1, x2, y2)`, CSS `cubic-bezier()`. |
| `set_track(ch, base, *, keys, samples, t0, rate, interp, period, repeats)` | A keyed or sampled track (samples: float32 buffer or numbers), read by `interp` (an `Interp`; left out: `LINEAR`), with a repeat. |
| `tween(ch, to, *, base, duration, start, delay, from_, ease, cycles, yoyo, keep_velocity)` | A channel tween from "now", taking over from the channel's value. |
| `seq(base, now=False)` | A `Seq`. |
| `check_ops(base, ops)` | Check an op table as `Seq.run()` would, changing nothing. |
| `field(value=0, *, n, int=False)`, `fields(count, value)` | A `Field` (1 to 4 float32 or int32 components); `fields` makes adjacent ones for a stagger. A `Field` has `value`, `index`, `n`, `kill()` and `free()`. |
| `field_values` | A float32 memoryview of every field slot, 4 words each. |
| `kill(field)`, `kill_tween(id)`, `tween_count()` | GSAP's `killTweensOf()` and `kill()`. |
| `bind(obj, attr, source, component=-1)`, `unbind(obj=None)` | After each evaluate, `setattr(obj, attr, value)` from a channel or a field. |
| `close()`, `with Timeline(...) as tl:` | End its use; drops callbacks and bindings. |

`Seq` (every method returns the sequence, for chaining; the first failing
call raises with `index`, the call's number, and the calls before it stay;
`error` is then its `ErrorCode`):

| Method | GSAP |
|---|---|
| `on(ch)`, `off(ch)`, `set(ch, v)` | `.set()` of a channel: ONSET, OFFSET, SET events |
| `trigger(code, ch=0)`, `mark(code, user=0)` | `.call()`: a TRIGGER or a MARK |
| `wait(dt)`, `at(t)`; `t`, `prev_start`, `prev_end` (and `_ns`) | `"+=dt"`, a position, labels, `"<"` and `">"` |
| `to(target, v, **options)` | `.to(target, vars, "<")`: the cursor stays |
| `then(target, v, **options)` | `.to(target, vars)`: the cursor moves to its end |
| `from_(field, v, **options)`, `from_to(target, a, b, **options)` | `gsap.from()`, `gsap.fromTo()` |
| `set(field, v)` | `.set()` of a field; it leaves a `TARGET_SET` record whose `user` is the field's index |
| `keyframes(ch, values, offsets, ease=Ease.LINEAR)`, `on_n(chs, stagger)` | `keyframes: [...]`, `stagger` of onsets |
| `periodic(ch, **options)` | A square or sine from the cursor, folded into one cycle (PERIODIC in the header); the cursor stays |
| `run(ops)` | An op table, all or none: `(Op.ON, ch)`, `(Op.WAIT, 0.5)`, `(Op.SET_VALUE, ch, v)`, `(Op.TO, ch, v, {"duration": 0.1})`, `(Op.PERIODIC, ch, {"slots": 12, "slot": 1 / 144})` |
| `cancel()` | `tl.kill()` of what the sequence added |

The tween options are `duration`, `delay`, `ease`, `from_`, `cycles` (an
int, or `math.inf` for forever), `yoyo` and `keep_velocity`, and for a
field also `immediate`, `overwrite` (a bool: `True` kills the field's
other tweens), `on_start`, `on_complete`, `user` and `stagger` (with a list
of adjacent fields). An ease is an `Ease` member or a Bezier curve
`(x1, y1, x2, y2)`; left out, it is `Ease.LINEAR`. A channel takes one
tween at a time in a sequence; a field takes any number, and the latest
start drives it.

The periodic options are `wave` (`Wave.SQUARE` or `Wave.SINE`), `lo` (0)
and `hi` (1), the period as `period` (seconds, time-locked) or as
`slots` and `slot` (the measured slot length in seconds, kept as a
double: frame-locked, so it counts slots and does not drift on the
vblank grid), `phase` (radians), `duty` (0.5) and `cycles` (0: open,
until the channel's next tween or segment in the sequence; an untag is
`to(ch, v, ease=Ease.STEP)`). `periodic_info(**options)` returns what the
options give: `period`, `high` and `phase` in seconds, `hz` (in base
time) and `duty`. Record the frequency measured from the flip records
beside `hz`.

## Reference: the enums

Each set is one `enum.IntEnum` (`IntFlag` for flags), and an argument
takes only its member: a name, a bare int or `None` raises `TypeError`
with the class (`ease: expected ysp.timeline.Ease, got str`). Each value
has one name. An `Event`'s fields stay numbers; compare them with the
members (`e.kind == Kind.ONSET`).

| Class | Members | Where |
|---|---|---|
| `Ease` | `LINEAR`, `STEP`, `COSINE`, `QUAD_IN`, `QUAD_OUT`, `QUAD_IN_OUT`, `CUBIC_IN`, `CUBIC_OUT`, `CUBIC_IN_OUT`, `LOG`, `BEZIER` | the `ease` option, a key's third item, `keyframes()`. `BEZIER` is given as its curve, `(x1, y1, x2, y2)`; the member alone is refused |
| `Interp` | `LINEAR`, `STEP`, `CUBIC` | `set_track(interp=)` |
| `Kind` | `MARK`, `TRIGGER`, `ONSET`, `OFFSET`, `SET`, `CALL_START`, `CALL_COMPLETE`, `TARGET_SET`, `USER` | `add()`, `add_many()`; `Event.kind`. A user kind, 16 to 255, is `Kind.user(n)`: `USER`, then `USER+1` to `USER+239`, each made when first used. `Kind(e.kind)` gives the member of an event's kind, `Kind(200) is Kind.user(184)` |
| `EventFlag` (flag) | `FIRED`, `LATE`, `SKIPPED` | `Event.flags` |
| `Op` | `ON`, `OFF`, `SET_VALUE`, `TRIGGER`, `MARK`, `WAIT`, `AT`, `TO`, `THEN`, `PERIODIC` | the first item of an op (`Seq.run()`, `check_ops()`) |
| `Wave` | `SQUARE`, `SINE` | the `wave` option of `periodic()` |
| `ErrorCode` | `OK`, `ARG`, `CLOSED`, `ORDER`, `FULL`, `BOUND`, `NOT_FOUND` | `Seq.error` |

The eases have the header's names, which state the formula. GSAP's names
for the same curves:

| GSAP | `Ease` |
|---|---|
| `"none"` | `LINEAR` |
| `"sine.inOut"` | `COSINE` |
| `"power1.in"`, `"quad.in"` | `QUAD_IN` |
| `"power1.out"`, `"quad.out"` | `QUAD_OUT` |
| `"power1.inOut"`, `"quad.inOut"` | `QUAD_IN_OUT` |
| `"power2.in"`, `"cubic.in"` | `CUBIC_IN` |
| `"power2.out"`, `"cubic.out"` | `CUBIC_OUT` |
| `"power2.inOut"`, `"cubic.inOut"` | `CUBIC_IN_OUT` |

The module's other constants are numbers, not sets: `BASE_RT` (0, the RT
clock), `ALL_BASES` (-1), `MAX_BASES`, `MAX_CHANNELS` and `LEAD_NONE` (-1.0, a
`lead`). `KIND_USER` is gone: the first user kind is `Kind.USER`.

`on_start` and `on_complete` take a callable, called with no arguments
after the frame's fields are written, or `True`, which only adds the
`CALL_START` or `CALL_COMPLETE` event to the report. If a callback raises,
`evaluate()` raises it after the frame is evaluated; the record holds the
frame.

## Explanation: what is not bound, and why

- `ytl_sample()`: it does not validate its track, so a bad track reads out
  of bounds. `set_track()` on a spare `Timeline` and `evaluate()` give the
  same values with the checks.
- `ytl_op_params()` and `ytl_desc_params()`: they serve a player's loader
  and a designer, not an experiment.
- Negative times: the binding refuses them (docs/bindings.md), so
  `wait(-0.1)` and a negative `stagger` are refused. Use `at(q.t - 0.1)`.
- A Python object as a mark's payload: `user` is a 64-bit integer, as in
  C. Keep a dict from `code` or `user` to the object.

The Timeline keeps every `Field` it made until `field.free()` or
`close()`, so a field whose variable goes out of scope keeps its tweens.
`free()` kills its tweens and gives the slot back. `field_values` reads
every slot as float32; read an `int=True` field with `.value`.

## Tests

```sh
uv run --no-project --isolated --with . --with pytest python -m pytest -q tests
```

`tests/test_timeline.py` (35 tests) checks the manual's trial by calls and as an op
table, periodic segments and `value_at()` at sub-frame slots, the landing records against the quantization rule, eases against
their formulas, a rewind and a seek that replay a trial bit for bit, two
timelines given the same calls, fields, callbacks, tracks, the times in
seconds, the refusals, the enums (members only, one name per value), and that a kept `values` or `field_values` view stays valid after `close()` or the Timeline's end. [docs/timeline.md](../../../docs/timeline.md#bindings)
has the per-frame cost.
