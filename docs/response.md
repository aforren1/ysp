# ysp/response.h

`ysp/response.h` collects a trial's responses and computes RT from the
stimulus's onset, from any input device. The input event lives in
`ysp/input.h` (`docs/input.md`); this header keeps its names as aliases.
Helpers that are inline when their header came first join it to the
frame loop (`ysp/screen.h`, `ysp/timeline.h`), the data file
(`ysp/trials.h`) and a response rule of `ysp/device.h`. The header's
manual (its comment block) is the reference for each rule. This page has
a tutorial built on `examples/response/trial_keyboard.c`, how-to guides
for other devices, the design, the decisions with their evidence, what
the example trials show about the header, and the measurements.

The machines for the numbers on this page:

- **The Iris Xe laptop.** Windows 11, an i7-1360P with Intel Iris Xe
  driving its internal 60 Hz panel (docs/screen.md describes it), MSVC
  19.44 and MinGW-w64 gcc 16.1.
- **The Linux desktop.** Debian 12, GCC 12.2.

## Tutorial: a keyboard trial with RT from the flip onset

In this tutorial, you run `examples/response/trial_keyboard.c`, the ysp
version of jsPsych's `html-keyboard-response`. Then you read its data
file and its code. At the end, you know where each number in a data row
comes from.

You need the examples built with SDL3 (the `msvc-full` preset,
[build.md](build.md)).

### 1. Run the trial on the simulated display

Run:

```sh
trial_keyboard --sim
```

The simulated display needs no window, and a synthetic participant
presses the keys. The program shows its instructions for 0.5 s, runs six
trials, writes `trial_keyboard.csv` and `trial_keyboard.csv.meta`, and
checks its own results:

```text
trial  0 square rt 0.450 s, correct
trial  1 circle rt 0.520 s, correct
trial  2 square rt 0.400 s, wrong
trial  3 circle too slow
trial  4 circle rt 0.380 s, correct
trial  5 square rt 0.610 s, correct
6 trials written to trial_keyboard.csv
--sim: every trial came out as scripted
```

The seed sets the order of the stimuli, so your order can be different.

### 2. Run the trial with a keyboard

Run:

```sh
trial_keyboard --reps 2
```

A window opens with the instructions. Press space to start. Press F when
you see a circle and J when you see a square. After four trials, the
program stops. To stop earlier, press Shift+Esc; the rows of the
complete trials stay in the file.

### 3. Read the data

Open `trial_keyboard.csv` in a spreadsheet, R or pandas. Each row is one
trial. Times are in seconds, in the columns whose names end in `_s`
(jsPsych writes `rt` in milliseconds; the suffix prevents a 1000x
error). An empty field means "none": no response, or no onset.

| Column | Meaning |
|---|---|
| `index` to `outcome` | The session's columns from `ysp/trials.h`: the trial number, the block, the condition row, and the outcome |
| `stimulus`, `key_answer` | The condition, from the conditions table |
| `iti_s` | The inter-trial interval that `ysp/trials.h` drew |
| `trial_index`, `correct` | The trial number again, and 1 when `response` is `key_answer` |
| `n_duplicates` | Second key reports that the input bridge dropped during the trial |
| `response` | The key's name |
| `rt_s` | From the stimulus's onset to the press |
| `rt_key_duration_s` | From the press to the release |
| `onset_src` | Where the onset came from: 1 a flip record, 3 a plan only |
| `onset_tier` | How good the onset is: 1 an OS-observed vblank, 2 a composed path, 4 the simulated display |
| `onset_residual_s` | How late the stimulus's frame appeared: the flip record's onset minus its planned onset |
| `landing_residual_s` | How far the stimulus's frame is from the time in the sequence |
| `onset_frame` | The frame the stimulus appeared on |
| `rsp_tier`, `rsp_flags` | The press's stamp tier, and the `YRSP_R_*` flags of the result (0x400: a response code sent at the press disagrees with the final response, [Codes sent](#codes-sent)). The header uses bits 0 to 14; bits 15 to 31 are the caller's (the player sets 0x8000) |
| `n_anticipations`, `n_early` | Presses before 0.1 s, and presses before the stimulus |

A row with `onset_src` 3 has an RT from a prediction, not from a flip
record. Use such a row for task development only.

Open `trial_keyboard.csv.meta`. It has the session's settings, the
screen's describe line and the keyboard's timing note. The last line,
`rows=6 closed=1`, says that the program closed the file normally.

### 4. Read the setup

Open `examples/response/trial_keyboard.c`. `main()` first opens each
part:

1. **The display and the graphics.** One call opens the window and the
   graphics, and draws each kind of stimulus once, so that a trial's
   frames do not compile anything:

   ```c
   ygfx_open_screen(&gfx, &scr, &(yscr_desc){ .windowed = !fullscreen },
                    &(ygfx_desc){ .background = { 0.5f, 0.5f, 0.5f } });
   ```

2. **The stimuli.** Six shapes: the fixation cross, the circle, the
   square and three feedback rings. Each one has a timeline channel that
   makes it visible.
3. **The instructions.** `ygfx_text_make()` lays out the text with the
   system's font and prepares its first draw. Later,
   `ygfx_show_until_key()` shows it until the participant presses space.
4. **The conditions.** A CSV string goes through `ysp/table.h` into
   `ysp/trials.h`, which also draws the inter-trial interval in whole
   frames.
5. **The response rules.** F or J, within 1.5 s of the onset, and no
   response before 0.1 s:

   ```c
   yrsp_open(&rsp, &(yrsp_desc){ .choices = keys, .n_choices = 2,
       .duration_ns = YRT_S(RESPONSE_S), .min_rt_ns = YRT_S(MIN_RT_S), ... });
   ```

   `"f"` is the physical key at the F position of a US keyboard. C times
   are `int64_t` ns; `YRT_S()` converts the program's seconds.
6. **The data file.** The column list names the program's own columns
   and adds `YRSP_DATA_COLS`, the response's columns:

   ```c
   static const ytr_col cols[] = {
       YTR_COL(row, trial_index, YTR_COL_INT), YTR_COL(row, correct, YTR_COL_BOOL),
       YTR_COL(row, n_duplicates, YTR_COL_INT), YRSP_DATA_COLS,
   };
   ```

### 5. Read the frame loop

Each pass of the `while` loop is one frame:

1. `yscr_begin()` gives the frame and its predicted onset, `f.onset`.
2. At the start of a trial, a `ytl_seq` puts the fixation on now and the
   stimulus on 0.5 s later. `yrsp_arm(&rsp, f.onset)` opens the response
   window.
3. `yrsp_feed_screen(&scr, &rsp, 1)` gives every key event to the
   collector.
4. `yrsp_update_frame(&rsp, &f)` does two things. When the flip record
   of the stimulus's frame arrives, it makes that record's onset the
   onset that RT runs from. Then it returns `YRSP_ENDED` at the first
   response or at the deadline. The program then hides the stimulus and
   shows the feedback.
   A program that ends a trial on an early press (a press before the
   target) checks `yrsp_entries()` here, before step 5. In the frame
   where the target lands, `ytl_evaluate()` puts the target in this
   frame's values, so a check after it shows the target for one frame on
   a trial that it aborts (`examples/response/trial_posner.c`).
5. `ytl_evaluate()` gives the events that land on this frame.
   `yrsp_set_landing(&rsp, fired, n, stim_ch)` takes the stimulus's
   onset event, if it is there: its planned onset is the onset until the
   flip record arrives.
6. At the end of the inter-trial interval, `yrsp_finish()` fills the
   result, and the program writes the row:

   ```c
   yrsp_data_set(&data, &res);   /* the response's columns */
   ytr_data_write(&data, &r);    /* and the program's own */
   ```

7. `ygfx_apply()` sets each stimulus from its channel, the stimuli are
   drawn, and `yscr_flip()` shows the frame.

You ran a trial on the simulated display and with a keyboard, read its
data file, and found the call that puts each timing column in the row.
The how-to guides below change the input device.

## How-to guides

### Use a response box on a serial port

`ysp/serial.h` reads bytes; it does not parse a box's protocol. Parse
each report into a `yrsp_input`:

```c
yrsp_input in = { .t = t_read, .kind = YRSP_KIND_BOX, .device = 0,
                    .control = button, .type = down ? YRSP_PRESS : YRSP_RELEASE };
yrsp_feed(&rsp, &in);
```

- `t_read` is `yrt_now_ns()` when `yser_read()` returned. This time
  includes the USB-serial latency timer (16 ms on FTDI parts unless
  `desc.low_latency` is accepted). It is not measured: give the source
  tier UNKNOWN.
- A box with its own clock (Cedrus XID reports a timer) gives a better
  time. Map the box's time to ysp_rt with a fit of time pairs, and give
  tier 1 only after a loopback test checks the map.
- Read the port on another thread if you must, but queue the events: only
  the frame thread calls `yrsp_feed()`.

### Send a trigger code at the response

A code that the frame loop sends goes out up to a frame after the press.
For a response box on `ysp/device.h`, a response rule sends it from the
box's reader thread instead. Include this header after `ysp/device.h`;
then `yrsp_rule_choices()` makes the rule's choices from the collector's,
`yrsp_rule_arm()` follows `yrsp_arm()`, `yrsp_rule_window()` follows
each change of the onset, and `yrsp_rule_sent()` before `yrsp_finish()`
flags a row whose code and response disagree. [device.md](device.md#how-to-send-a-code-at-the-response)
has the steps.

### Keep key stamps honest when a GUI library runs

Another library can turn SDL text input on for the stimulus window (Dear
ImGui's SDL3 backend does, on the window with the focus). Keys then come
on the message path, about 11 ms late (`docs/imgui_probe.md`).
`yscr_event_input()` reads the path for each event. With your own
adapter, read the path each frame and give it to `yrsp_from_sdl()`:

```c
yscr_get_caps(&scr, &caps);              /* about 0.2 us */
sdl.raw_keyboard = caps.raw_keyboard;
```

Keys of those frames then get tier 3 in their entries and in the result
(`rsp_tier`), and `ysp/screen.h` flags the flips
(`YSCR_FLIP_TEXT_INPUT`) and writes a ring record marked external.

### Run two keyboards or two participants

Each keyboard on SDL's raw path has its own device id, so a response can
come from one keyboard only.

1. Find the ids. Run `screen_input --devices`, press a key on each
   keyboard, and read which id each key came from:

   ```text
     key F          from keyboard 65601
     key J          from keyboard 65659
   devices in the ring:
     keyboard present id 65659        Computer Corp Dell Univ
     keyboard present id 65601        Standard PS/2 Keyboard
   ```

   The ids are Windows handles. They change when a keyboard is plugged
   in again and from one session to the next, so do not store them in a
   design. Open the screen with `desc.ring`: `ysp/screen.h` logs every
   keyboard, mouse and touch device with its id and name at open
   (`YSCR_EV_DEVICE`), and on hot-plug, so the data log maps ids to
   devices.
2. Give each choice its keyboard:

   ```c
   yrsp_choice keys[] = {
       { .key = "f", .name = "p1_left",  .device = id_p1 },
       { .key = "j", .name = "p1_right", .device = id_p1 },
       { .key = "f", .name = "p2_left",  .device = id_p2 },
       { .key = "j", .name = "p2_right", .device = id_p2 },
   };
   ```

   A choice with `device` 0 takes any keyboard. Choose the ids at run
   time, for example by asking each participant to press a key at the
   start and reading `in.device`.
3. Use `persist` with `max_responses` 2 for one response from each, or one
   collector per participant.

Limits:
- Keys on the message path have device 0 and match every keyboard: keep
  SDL text input off during the trials (`caps.raw_keyboard` says so).
  Injected keys (SendInput, remote desktop) also have device 0.
- When both participants hold the same key at once, SDL's shared key
  state drops the first one's release (see "The double report").
- Mice: in SDL's absolute mode every mouse is device 0, one pointer, with
  message times (tier 3). For a mouse per participant, see the next
  section.
- The abort key (Shift+Esc) works from any keyboard, on purpose.

### Give each participant a mouse

`ysp/screen.h` reads every mouse's raw reports on its own thread when
asked (`desc.raw_mice`: Raw Input on Windows; macOS and Linux X11 too,
see its manual): each report carries the mouse's device
id and is stamped when read, like the raw keyboard. The system cursor,
the operator's console and ImGui keep working.

1. Open the screen with `desc.raw_mice = true` and `desc.ring` (the ring
   gets the device list and the reader's state).
2. Find the ids: `screen_input --mice` prints each click with its mouse and
   ends with one line per mouse, with its name. This separation is
   verified with injected input only: run `screen_input --mice` with two
   physical mice before you rely on it.
3. Each frame, one loop for every input (`ysp/screen.h`'s input
   bridge: the raw mouse events arrive as SDL events, decoded by
   `yscr_event_input()`, with the keyboard's in the same stream):

   ```c
   SDL_Event ev;
   yrsp_input in;
   while (yscr_poll(&scr, &ev, NULL)) {
       if (!yscr_event_input(&scr, &ev, &in)) continue;
       yrsp_feed(&rsp, &in);
       yrsp_cursor_feed(&cursor_p1, &in);   /* if a cursor is drawn */
   }
   ```

   `yscr_poll_mouse()` is deprecated.

4. Make each choice a button of one mouse: `{ .name = "p1", .kind =
   YRSP_KIND_MOUSE, .device = id_p1, .control = 1 }` (1 left, 2 middle,
   3 right). Add `yrsp_raw_mouse_source()` to `desc.sources`.
5. A drawn cursor per participant: `yrsp_cursor` with `device`, `gain`
   (pixels per count) and the area. The movement is unaccelerated, so it
   does not follow the system cursor's ballistics. State the gain in the
   data. Set `x` and `y` to place the cursor (at the start of a trial,
   for example); it then moves by whole counts from there, at any gain.
   The cursor is the hand. A visuomotor rotation or a mirror
   is the program's: apply it to the cursor's position after
   `yrsp_cursor_feed()`. The area's clamp bounds the hand, not the drawn
   point.

Reports from devices SDL does not list carry `YRSP_IN_UNLISTED`.
Device 0 is every pointer Windows synthesizes itself: a precision
touchpad's cursor, injected input, remote desktop. If
other code turns on SDL's relative mouse mode, the raw reports stop until
it ends; the ring says so (`YSCR_EV_RAW_MICE`).

### Use a gamepad trigger as the response

1. Open the screen with `desc.gamepads = true`, and read events with
   `yscr_poll()`.
2. Make the choice a crossing:

   ```c
   static const yrsp_choice trig[] = {
       { .name = "trigger", .kind = YRSP_KIND_GAMEPAD, .cross = YRSP_CROSS_RISING,
         .control = YRSP_AXIS_GAMEPAD + SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,
         .level = 0.5f, .hysteresis = 0.2f } };
   ```

The gamepad's timing is not measured. XInput pads are polled.

### Measure RT from a sound

Give the sound's onset record to the collector:

```c
yau_onset rec;            /* from ysp/audio.h */
yrsp_onset o = yrsp_onset_audio(&rec);
yrsp_set_onset(&rsp, &o);
```

The onset is the device-clock fit's time, tier 2 at best (ysp/audio.h).

### Detect pen pressure onset or mouse movement onset

- Pen: a RISING crossing on `YRSP_KIND_PEN`, control
  `YRSP_AXIS_PEN_PRESSURE`, level about 0.05.
- Mouse: a DISTANCE crossing on `YRSP_KIND_MOUSE`, control
  `YRSP_AXIS_POSITION`, level in window coordinates. The distance is
  measured from the position at `yrsp_arm()`. To measure from a fixed
  point (the start circle's center), call `yrsp_set_origin(&c, -1, x, y)`
  after `yrsp_arm()`.

Add a trace (`desc.trace`, `desc.trace_cap`) to keep every sample of
the window for a mouse-tracking or drawing task.
`examples/response/trial_copying.c` keeps a drawn stroke this way, from
a mouse, raw mice or a pen. For what a pen sends (pressure and tilt are
events of their own) and how it is stamped, see
[input.md, "Drawing tablets (pens)"](input.md#drawing-tablets-pens).

### Check that your keyboard reports each key once

Run this command, click its window, and press keys for 30 s:

```sh
screen_input --hand
```

It prints one line for each press and, at the end, a summary:

```text
N presses, 0 second reports within 50 ms, M OS repeats; reports with a device id N, without 0
RESULT: one report per press
```

`RESULT: some keys reported twice` means that SDL sends those keys from
both paths on this machine. `yscr_event_input()` drops the second reports
and counts them, but tell the maintainers: it is not what was expected.

`which` is the keyboard's device id on SDL's raw path, and 0 on the
message path. A second report from the message path shows `which=0`.

## Reference

The header's comment block lists every field and flag. In short:

| Call | Does |
|---|---|
| `yrsp_open(&c, &desc)` | Validates and copies the rules. No allocation after it. |
| `yrsp_close(&c)` | Ends the use; safe on a zeroed collector and twice. |
| `yrsp_arm(&c, t)` | Opens a window; keeps which keys are down. |
| `yrsp_set_onset(&c, &o)` | Sets or refines the onset; classifies again. |
| `yrsp_set_window(&c, min_rt_ns, duration_ns)` | This window's minimum RT and deadline, until the next arm. |
| `yrsp_onset_now(&c, &o)` | The onset while armed, plan or final. |
| `yrsp_set_origin(&c, choice, x, y)` | A DISTANCE choice's reference point for this window. |
| `yrsp_feed(&c, &in)` | One input event, armed or not. |
| `yrsp_update(&c, now_ns)` | The deadline, and `max_hold_ns` while waiting for a release. |
| `yrsp_finish(&c, &r)` | The result. Call it again after a late release or onset. |
| `yrsp_entries(&c, &n)` | Every press of the window. |
| `yrsp_from_sdl`, `yrsp_sdl_source` | SDL3 events and their source entries (inline, with SDL3). Without the bridge's filter: see "The double report". |
| `yrsp_onset_flip`, `_audio`, `_landing` | Onsets from ysp/screen.h, ysp/audio.h, ysp/timeline.h records (inline). |
| `yrsp_plan_frame(&c)` | The frame whose flip record makes the onset final; -1 when there is none. |
| `yrsp_update_frame(&c, &f)` | That frame's record from `f.done` as the final onset, then `yrsp_update()` (inline, with ysp/screen.h). |
| `yrsp_feed_screen(&s, c, n)` | Every input event on the screen's queue to n collectors (inline, with ysp/screen.h and SDL3). |
| `yrsp_set_landing(&c, fired, n, ch)` | The plan from the ONSET event of channel `ch` (inline, with ysp/timeline.h). |
| `YRSP_DATA_COLS`, `yrsp_data_set(&w, &r)` | The result's columns for ysp/trials.h's data writer (inline, with ysp/trials.h). |

Result flags (`YRSP_R_*`): the header uses bits 0 to 14 and keeps the
free ones for later flags. Bits 15 to 31 are the caller's: the header
never sets them, so a caller can put its own flags in the same
`rsp_flags` column. The player uses 0x8000 (`PL_RSP_AFTER_LIVE`,
docs/player.md).

jsPsych option to ysp field:

| jsPsych | ysp/response.h | Difference |
|---|---|---|
| `choices` | `desc.choices` (`key`, `control`, `code`) | Physical key by default; keycode match on request |
| `"ALL_KEYS"` | `mode = YRSP_CHOICES_ALL` (the zero default) | `kinds` 0 is the keyboard only |
| `"NO_KEYS"` | `mode = YRSP_CHOICES_NONE` | Presses are logged |
| `trial_duration` | `desc.duration_ns`, from the onset | ns; from the stimulus, not the trial start |
| `response_ends_trial: false`, `persist` | `desc.persist`, `desc.max_responses` | |
| `minimum_valid_rt` | `desc.min_rt_ns` | Earlier presses are logged as anticipations, not dropped. A negative value makes presses before the onset responses |
| `allow_held_key` | `desc.allow_held_key` | Same rule; held responses are flagged |
| `wait_for_key_release` | `desc.wait_for_key_release`, `desc.max_hold_ns` | Gives up after `max_hold_ns` |
| `rt` | `result.rt_ns`; data column `rt_s` | ns in C, seconds in the file (jsPsych writes ms); from the flip onset, with its tier; `YRSP_NO_TIME` for null |
| `rt_key_duration` | `result.rt_key_duration_ns`; data column `rt_key_duration_s` | ns in C, seconds in the file; from the response's press |

## How the collector works

### RT starts at the flip onset

jsPsych measures `rt` from the call that registers the key listener
(`performance.now()`, `KeyboardListenerAPI.ts`). That moment is not the
stimulus's screen time. ysp measures from the flip record's onset of the
frame that showed the stimulus, and the row carries that onset's tier and
the landing residual. When only a plan is known, the result says so
(`ONSET_PLAN`).

The record arrives a frame or more after the onset. So the collector
keeps absolute times and classifies again at each `set_onset()`. A press
that ended the trial live but is an anticipation against the final onset
gets `ENDED_EARLY` in the result. The caller decides what to do (for
example, re-queue the trial), or turns on the wait for the final onset
([Waiting for the final onset](#waiting-for-the-final-onset)).

### Physical keys by default

"The F and J keys" means positions, and positions do not move with the
layout. Key names resolve to US-layout scancodes at `yrsp_open()`.
Keycode matching is an option. Every entry logs both.

### `kinds` 0 is the keyboard only

In ALL mode, `kinds` 0 takes keyboard presses only. A click that brings
the window to the front must not end a keyboard trial. This breaks "zero
means all" on purpose. `YRSP_KINDS_ALL` takes every kind but SYNC
(`docs/devices_spec.md` section 16): a scanner pulse or a photodiode edge
in an ALL_KEYS trial is logged and does not end it. A mask that names
the SYNC bit (`YRSP_KIND_BIT(YRSP_KIND_SYNC)`), or a LIST choice of kind
SYNC, takes SYNC events: that is how a trial waits for the scanner.

### Held keys follow jsPsych

Read in jsPsych's `KeyboardListenerAPI.ts` (the `main` branch, read on
2026-10-07): the listener keeps a set of held keys, adds a key at its
keydown and removes it at its keyup. With `allow_held_key` false, a
keydown of a key in the set is not a response. So the OS repeats of a key
held from before the window never count. With true, every keydown
counts, an OS repeat too. ysp does the same and flags a held response
`HELD`. A release closes the press and its repeats, so with
`allow_held_key` a response followed by its HELD repeats has a duration.
Differences:

- jsPsych drops a press before `minimum_valid_rt`; ysp logs it as an
  anticipation.
- jsPsych keys the held set by `KeyboardEvent.key`; ysp by scancode, so a
  Shift change during a hold does not make a new key.
- jsPsych releases every key when the window loses focus. ysp waits for
  SDL's key-up events.
- jsPsych's `rt_key_duration` runs from the key's first keydown; ysp's
  from the response's press. They differ only for a held response.
- With `persist` and `wait_for_key_release`, jsPsych reports only the
  newest press's release. ysp ends at the release of the press that
  reached `max_responses`.

### The double report

SDL 3.4.0's Windows code sends a key from the window message only when
the raw keyboard is off, text input is on, or the message has no scan
code (`virtual_key`). With the raw path on, a key whose message has no
scan code arrives two times: from the raw-input thread and from the
message loop. A virtual-key tap injected with SendInput reports two times;
a key injected by scan code reports once
([Second key reports](#second-key-reports)). A physical key carries a
scan code, so it most likely reports once. `screen_input --hand` checks
keys pressed by hand; that check was not run.

The rule: a press of the same key within 50 ms of the last kept press,
in either time order, is a second report. The first report to arrive is
kept. 50 ms covers the largest measured gap (34.2 ms). Pressing one key
two times within 50 ms is not a response a person makes.

The rule is in `ysp/screen.h`'s input bridge (`yscr_event_input()`), not
in the collector, so every reader of the events gets it
([Decisions: the collector](#decisions-the-collector)). The bridge also
drops the second report's key-up, so a program sees one key-down and one
key-up per press. `ysp/screen.h`'s manual (INPUT, "Second key reports")
has the rule, its counts (`yscr_get_input_stats()`), its ring record
(`YSCR_EV_KEY_DOUBLE`) and the opt-out (`desc.key_dedup_ns` < 0). A
program that feeds `yrsp_from_sdl()` itself, or any other producer of
key events that are not from the bridge, must drop second reports before
`yrsp_feed()`: call `yscr_key_filter()` when `ysp/screen.h` is there, or
apply the rule of the manual's REPEATS, HELD KEYS AND DOUBLE REPORTS. The
collector itself takes a second report as a new press: AFTER_END when the
first ended the window, a second response with `persist`.

The rule includes the device. On the raw path, SDL gives each key the Raw
Input handle of its keyboard (`which`); the message path gives 0.
SendInput gave 0 on both paths: every measured report had `which` 0,
because injected input has no device handle. So two reports merge only
when their devices are equal or one of them is 0. Two different keyboards
pressing one key within 50 ms are two presses (two participants, or two
hands on two boxes). The collector uses the same device rule to decide
whether a key is down (R2) and which press a release closes.

SDL 3.4 keeps one key state for all keyboards. While keyboard A holds F,
keyboard B's press of F arrives marked as a repeat, and B's release ends
SDL's state, so SDL drops A's release later. The collector takes B's
"repeat" for B's first press, because only A holds the key; A's press
then has no release (`rt_key_duration_s` empty).

`ysp/screen.h` merges abort presses (Shift+Esc) within 50 ms too, so two
presses through a remote-desktop or assistive tool (they inject by
virtual key) do not count as four and trigger the panic watchdog.

### No interpolation at a crossing

SDL sends an axis value when it changes, so the signal is a step. The
crossing time is the time of the first sample at or past the level.

### No combined uncertainty

The result carries the onset's tier and the response stamp's tier and
bounds side by side. The two rest on different evidence (an OS vblank
time, a measured host-side stamp), and a sum would hide which part is
unknown.

### Times in ns, open and close

The header follows the repository conventions (README.md, Conventions):

- **Every time is `int64_t` ns.** The desc has `duration_ns`,
  `min_rt_ns` and `max_hold_ns`; the result has `rt_ns` and
  `rt_key_duration_ns`. The caller converts seconds (`YRT_S()` rounds to
  the nearest ns). The source bounds are `stamp_lo_ns` and `stamp_hi_ns`,
  from `ysp/input.h`. `yrsp_onset`'s fields are `t_ns`, `residual_ns` and
  `uncertainty_ns`, because a caller can fill one.
- **"None" is `YRSP_NO_TIME` (`INT64_MIN`), not -1.** An RT can be
  negative (a negative `min_rt_ns`), and so can a hold duration: a release
  on a path that stamps earlier than its press's path. `INT64_MIN` cannot
  be a real difference of two clock times, and `YRT_TO_S()` of it prints
  as an obvious error. The examples write an empty CSV cell for it.
- **`yrsp_open()` and `yrsp_close()`.** Open takes a desc and checks it.
  Close marks the collector closed; it owns nothing. Every failing call
  writes `yrsp_error()`.

### Columns of seconds end in `_s`

jsPsych writes `rt` in milliseconds and PsychoPy in seconds. A ysp file
read with the wrong habit is off by 1000, and nothing in the file flags
it. So every data-file column that holds seconds ends in `_s`
([conventions.md](conventions.md), Units). `YRSP_DATA_COLS` writes
`rt_s`, `rt_key_duration_s`, `onset_residual_s` and `landing_residual_s`;
`yrsp_data_set()` finds them by those names. `ysp/trials.h` refuses a
`TIME_NS` column without the suffix, so a file that declares `rt` with
`YTR_COL_SET` fails at open with a message that names it. The C result
keeps its fields (`rt_ns` and the others).

The hand-written CSVs of the examples follow the same rule
(`trial_srt`, `trial_stroop`, `trial_adjustment`,
`trial_mouse_tracking`, `trial_two_keyboards` and their trajectory
files).

## The first trial

The smallest trial with a fixation, a stimulus, keyboard RT and saved
data (`trial_keyboard.c`) had 256 lines of code without its `--sim`
participant when its frame loop was written out, and 12 of 13 trial
examples had a copy of the same plumbing: arm at the fixation, take the
planned onset when the stimulus lands, replace it with the flip record's
onset when the record arrives, feed every input event, write the row by
hand. The helpers do these steps: `yrsp_set_landing()`,
`yrsp_update_frame()`, `yrsp_feed_screen()`, `yrsp_plan_frame()`,
`YRSP_DATA_COLS` and `yrsp_data_set()` here, and `ygfx_open_screen()`,
`ygfx_show_until_key()` and `ygfx_text_make()` in `ysp/gfx.h`. Where
each one lives is in
[Decisions: the first trial](#decisions-the-first-trial).

Every helper fits an existing header under the dependency rules, so
there is no new header. The inline helpers call this header's functions
only: a frame loop with them makes the same calls as the loop written out
(the USAGE block has both forms).

Timing stays visible in the row. `YRSP_DATA_COLS` writes the onset's
source, tier and residual and the landing residual in every row, so a row
whose RT came from a plan says so. The collector keeps its first plan
beside the final onset (`result.plan_residual`), because the final onset
replaces the plan's landing residual.

`trial_keyboard.c` uses every helper, `ysp/trials.h`'s data writer and an
instruction screen. The other examples in `examples/response/` (not
`trial_two_keyboards.c`), and `trial_rdk`, `trial_images` and
`trial_sternberg` elsewhere, use the helpers where they fit
([The first trial: line counts](#the-first-trial-line-counts)).

The data writer is in `trial_keyboard`, `trial_same_different`,
`trial_audio_keyboard`, `trial_stop_signal`, `trial_2afc_adaptive`,
`trial_rdk`, `trial_images` and `trial_sternberg`. In the last three, the
settings (the screen, the response header, the `ysp/rdk.h` desc, the
pack's id) go to `FILE.meta`, not to `#` lines in the CSV. `trial_images`
writes no session columns: its pack's table has a `block` column (navon,
rotation), the name of the session's block number, so the session's line
goes to `FILE.meta` by hand. The others write their own CSV:
`trial_srt` opens a new trial list for each block, which a writer bound
to one session does not follow; `trial_adjustment` and
`trial_mouse_tracking` write a trajectory file beside the trial file and
their columns are mostly their own; `trial_stroop` writes its rules text
and the layout's stamp, and its conditions file can change the session's
columns.

## The parameter table

The experiment loader checks the keys of a `response` block, and the
designer builds its Response panel. Both need the fields of `yrsp_desc`
from one source ([rig_spec.md](rig_spec.md), principle 8; gap G6 of
[experiment_format.md](experiment_format.md)). `yrsp_params(&n)` gives
21 rows: 11 desc fields and the 10 fields of a choice, named
`choices.<field>`. The decisions are in
[Decisions: the parameter table](#decisions-the-parameter-table).

The test checks that every row names a field of `yrsp_desc` or
`yrsp_choice` (by `offsetof`), that each field has one row, that the type
matches the field's size, that the unit is `ns` exactly for the `_ns`
fields, and that each default is the value the opened collector holds for
a zero field. An enum row must list every value of its C enum. The test
gets the names from a `switch` without a `default`, so gcc and clang
(`-Wall -Werror`, as CI builds) stop when an enum gains a value, and the
check then fails until the table lists it.

## Response triggers

Gap G8 of [experiment_format.md](experiment_format.md). The rule itself is
`ysp/device.h`'s ([decisions](device.md#decisions-response-rules)); this
header has the three inline helpers that keep it in step with a
collector. The decisions are in
[Decisions: response triggers](#decisions-response-triggers).

### Codes sent

The rule decides on the window it has at the press. A code can then go
out for a press that the final classification does not count: a final
onset a frame later makes it an anticipation, or an earlier-stamped
press arrives later and becomes the response. The EEG has the code, so
the trial's row must show it: `YRSP_R_SENT_MISMATCH` (0x400) in
`rsp_flags`, and `n_sent` in the result. The decisions are in
[Decisions: codes sent](#decisions-codes-sent).

## The task examples

Four task examples (`trial_posner`, `trial_visuomotor`,
`trial_timed_response` and `trial_copying` in `examples/response/`)
found problems in the header; the decisions they caused are in
[Decisions: the task examples](#decisions-the-task-examples), and
[examples_findings.md](examples_findings.md) lists what is still open.
What the examples do:

- `trial_timed_response` uses one collector. A forced trial's onset is
  the symbol: the schedule's time as a plan at the arm, then the
  landing, then the flip record. `yrsp_set_window()` sets the window from
  the first tone to 0.8 s after the fourth, as RTs from the symbol, so the
  minimum is negative. The measured PT is `result.rt_ns`.
- `trial_visuomotor` checks its angles exactly at any gain, and its
  scripted hand waits for `yrsp_onset_now()` to be final. Its default
  gain is 0.25 px per count, and its movement onset is 10% of the target
  radius in cursor px (`--onset-frac`), with the hand distance in cm in
  the data file's header: 1 cm of hand travel was past 1/3 of the radius
  at gains a mouse needs.
- `trial_posner` checks the early trial's `rsp_flags` (NO_ONSET only)
  and TIMEOUT on every row without a press.
- `trial_copying` keeps the click (pen down) as the stroke's start. Its
  stroke runs from where the press was, and a pen moves before it
  touches, so a DISTANCE crossing from a point set at the arm would fire
  on hover. `yrsp_set_origin()` does not make it better.

`yrsp_data_set()` needs `ysp/trials.h` 0.7.0 or later
(`ytr_data_col_settable()`); with an older one the build stops with an
`#error`.

## Waiting for the final onset

`yrsp_set_wait_final(c, max_wait_ns)`, after `yrsp_arm()`, turns on one
rule for this window: a press does not end the window, and neither does
the deadline, until the landing frame's flip record is in. Then the
onset it gives decides. If the press is a response against it, the
window ends at that press; if it is EARLY or an anticipation, the window
stays open, as it would have with exact timing.

`yrsp_update_frame()` finds that record by the plan's frame index, shown
or not. ysp/screen.h gives every frame a record: a frame never shown
(SKIPPED, CANCELED) has one too, and `yrsp_onset_flip()` makes it a plan.
That record settles the wait as well, because no later record will come
for the frame. A caller that sets onsets by hand settles it with a final
onset.

`max_wait_ns` is a safety net, not the rule: from the onset's time on,
`yrsp_update()` takes the onset as it is when the record has not come (a
loop that does not call `yrsp_update_frame()`, a presenter that loses
records). If it fires and a record then moves the onset, a press can be
reclassified after the window ended, and ENDED_EARLY can come back. The
player passes 1 s. 0 turns the rule off, and the next `yrsp_arm()` turns
it off.

Why. Without the rule, a window ends at the first press that is valid
against the plan. When the record then puts the onset later (a frame
shown late, or a residual of some microseconds), that press can become
EARLY: the result has `YRSP_R_ENDED_EARLY` and no response. With a
deadline that is a timeout. With no deadline (`duration_ns` 0) nothing
else ends the window, so the trial has no response although the format
promised one ([player.md, "Explanation: a window with no deadline, and the
wait for the flip record"](player.md#explanation-a-window-with-no-deadline-and-the-wait-for-the-flip-record)).

The cost: every press fed before the landing frame's record waits for
it, whatever its class, so the window ends at the record's arrival, one
or two frames after the onset on GLX_OML, not at the press. A press fed
after the record is unchanged
([Waiting for the final onset: cases](#waiting-for-the-final-onset-cases)).
The rule adds 24 bytes to the collector; a caller that does not call it
sees no other change.

`yrsp_update()`'s deadline (`onset + duration_ns`) and the rule's window
(`yrsp_rule_window()`, `onset + min_rt_ns` and `onset + duration_ns`)
saturate near `INT64_MAX`: a signed overflow there would end the window
at once.


## What the examples show

The rows are the seven programs in `examples/response/`, then other
examples that use the header. The question was whether `ysp/response.h`
does work that plain SDL events would leave to each program. This section
gives the facts per example. It does not recommend.

How the lines were counted: "trial logic" is the non-blank, non-comment
lines of the frame loop in `main()` and of its input helpers (`adjust()`,
`pointer()`, `inside()`), without the `--sim` code. "yrsp lines" is the
lines of that logic that name a `yrsp_` function or type. Setup (window,
conditions, the collector's description) and the data file's header are
not counted.
The five rows from `trial_2afc_adaptive` to `trial_images` were counted
by a script with this rule: comments and blank lines out, and each `if`, `for` or `while` whose condition starts
with `sim` out with its body. The script gives exactly the rows of
`trial_audio_keyboard` (66, 8) and `trial_stop_signal` (120, 9), and 101
and 10 for `trial_keyboard`, whose loop changed after its row was
counted. `trial_srt`'s row counts its frame loop and the two functions
it calls, `start_trial()` and `write_row()` (examples/README.md, "How an
example is laid out"), a line that names a `sim` variable out with the
block it opens; 11 of its lines are the two functions' own lines
(signatures, declarations, returns).

| Example | jsPsych | Trial logic | yrsp lines | `ysp/response.h` features used | Plain SDL events would need |
|---|---|---|---|---|---|
| `trial_keyboard` | `html-keyboard-response` | 123 | 12 | Choices by scancode; `duration` from the onset; `minimum_valid_rt`; the onset as a plan, then the flip record; the count of second reports; release pairing (`rt_key_duration`); counts; the stamp tier | A list of presses kept until the flip record arrives, then classified against it; a deadline that moves with the onset; a table of keys that are down; a second-report filter; release pairing |
| `trial_same_different` | `same-different-html` | 121 | 13 | As `trial_keyboard`, and EARLY: the window opens at the fixation, so presses during the first bar and the gap are logged and counted (`n_early`), not responses | As `trial_keyboard`. The SOA (second onset minus first, from flip records) is the example's own code with or without the header |
| `trial_srt` | `serial-reaction-time` | 77 | 6 | Four choices, no deadline, the first key ends the window; the onset as a plan, then the flip record; presses in the RSI are AFTER_END, because `yrsp_finish()` comes at the end of the RSI (`n_rsi_presses`) | A map from scancode to position; the first key-down at or after the onset, with OS repeats skipped; a counter for key-downs in the RSI. With no deadline and no minimum RT, no press needs a class before the final onset |
| `trial_adjustment` | `reconstruction` | 152 | 16 | The confirm key only: RT from the flip onset, the down state of the key across trials | The confirm key: one scancode test and the repeat flag. The adjustment steps read `ysp/input.h` events in both versions |
| `trial_mouse_tracking` | `extension-mouse-tracking` (MouseTracker style) | 150 | 17 | A DISTANCE crossing (movement onset, 10 px from the position at `yrsp_arm()`); `persist`; the trace (one entry per event); the source's tier (3 for SDL's pointer, 0 for raw mice); `yrsp_cursor` for raw counts; `yrsp_entries()` for an EARLY crossing | A start point and a distance test; an array of samples; the onset kept to subtract. The hit tests, the conversion of raw counts to positions and the choice between SDL's and the bridge's mouse events are the example's own code in both versions |
| `trial_audio_keyboard` | `audio-keyboard-response` | 66 | 8 | The onset from the tone's record (`yrsp_onset_audio()`: the target time, then the fit's time); `duration` from that onset; EARLY in the foreperiod; anticipations; the onset tier in the row | As `trial_keyboard`, with the record from `yau_result()` in place of the flip record |
| `trial_stop_signal` | contrib `plugin-stop-signal` | 120 | 9 | As `trial_keyboard`; TIMEOUT is a successful stop, a response on a signal trial a failed one | As `trial_keyboard`. The SSD as shown (tone record minus go flip onset) and the staircase are the example's code with `ysp/audio.h` and `ysp/stair.h` |
| `trial_2afc_adaptive` | None in the core (a 2AFC keyboard trial) | 91 | 9 | Two arrow keys; the window opens at the gabor's flip and lasts 2.5 s; presses in the foreperiod are EARLY (`n_early`); the onset as a plan, then the flip record, with its landing residual | As `trial_keyboard`. A trial with no response goes back to its track; the contrast shown is `ycol_michelson()` (`ysp/color.h`), the sizes in degrees the rig profile's `view` (`ysp/rigfile.h`), and the two tracks the example's code with `ysp/stair.h` and `ysp/quest.h` |
| `trial_rdk` (`examples/rdk/`) | contrib `plugin-rdk` | 108 | 9 | Two arrow keys; RT from the motion onset's flip record; `duration` 1.5 s; `minimum_valid_rt` 0.1 s (`n_anticipations`) | As `trial_keyboard`. The dots' replay digest and the steps file are `ysp/rdk.h` and the example's code |
| `trial_stroop` | `html-keyboard-response` | 111 | 11 | Three choices by scancode; RT from the word's flip record; `duration` 2 s; anticipations; TIMEOUT and the key choose the practice feedback; the result's flags in the row | As `trial_keyboard`. The words, the feedback text and the order rule are the example's code with `pack/layout`, `ysp/table.h` and `ysp/trials.h` |
| `trial_sternberg` (`examples/timeline/`) | `animation`, then `html-keyboard-response` | 153 | 12 | Two choices; presses during the memory set are EARLY (`n_early`); RT from the probe's flip record; `duration` 2 s; anticipations; the flags | As `trial_same_different`. The op table and the SOAs from the digits' flip records are the example's code with `ysp/timeline.h` |
| `trial_images` (`examples/pack/`) | `image-keyboard-response` | 105 | 9 | Two choices; RT from the image's flip record; `duration` 2.5 s; anticipations; the flags | As `trial_keyboard`. The blocks and the textures from the pack are the example's code with `ysp/trials.h` and `ysp/pack.h` |
| `trial_bimanual` | None (a motor-learning task: tracking and reaching with two mice) | 344 | 12 | A DISTANCE crossing on a cursor made from two mice (one position per hand report, the reporting hand's device and stamp; `yrsp_set_origin()` at the start's center); `persist`; the trace for the initial direction; the onset from the target's flip record | Two cursors and the mapping in both versions; the onset is a distance test on the combined cursor kept until the flip record arrives. The tracking analysis (MSE, the alignment matrix, the DFT) and the per-frame hand reads at the flip onsets use no `yrsp_` call |

### Where the header removed work

- A late onset. In each example with a response window, presses can
  arrive before the final onset is known: the flip record completes one
  frame or more after the onset, and the tone's record about a buffer after
  the tone starts. The collector keeps absolute times and classifies every
  press again at each `yrsp_set_onset()`, and it ends the window live
  (`yrsp_update()`) against the onset it has.
- Presses that are not responses are data. `n_early` (presses from the
  fixation to the second bar in `trial_same_different`: 2, 1, 1 and 0 in
  the four trials of the window run), `n_anticipations`, and AFTER_END
  presses (the RSI of `trial_srt`) are each one field of the result.
- Tiers in the row. Each row has the onset's tier and source and the
  response stamp's tier. In `trial_mouse_tracking` the movement onset has
  tier 3 on SDL's pointer (window message times) and the raw mouse
  source's tier (0, not measured end to end) with `--raw-mice`.

### Where the header added nothing or got in the way

- `trial_srt` has no deadline, no minimum RT and no release rule. What is
  left for the header is the choice table and the RSI count.
- `trial_adjustment`: the collector models one window that ends at a
  response, and a stream of steps does not fit it. Its log holds 64
  entries per window, 8 of them kept for choices, so more than 56 taps of
  G or H in one trial set LOG_FULL (the confirm still fits; OS repeats are
  counted, not logged). The steps read the events, not the collector, so
  the double-report rule is in the input bridge, where the steps get it
  too ([The double report](#the-double-report)).
- `trial_mouse_tracking`: the collector has no spatial choices, and an
  entry has no position. The example tests the click's position itself
  (`ygfx_hit()` of an outlined box is its band only, so it uses
  `ygfx_bounds()`). With raw mice the example integrates the counts
  (`yrsp_cursor`) and rewrites each DELTA sample as a POSITION sample,
  because DISTANCE reads positions. SDL's own mouse events still arrive
  with raw mice on, so the example drops the events that do not come from
  the input bridge. The trace stops at `yrsp_finish()`, so the example
  calls it at the response click and again at the end of the trial for
  the final onset. A movement of 10 px between the start click and the
  disc's onset makes the crossing EARLY, and the channel arms again only
  within 10 px of the start: that trial has no movement onset
  (`early_move` 1). `n_early` counts the start click too, so the example
  reads the entries for this flag.
- One onset per window. The first bar (`trial_same_different`) and the
  stop signal (`trial_stop_signal`) are second onsets; each example reads
  their records itself.
- Held keys with no deadline. The first synthetic participant of
  `trial_adjustment --sim` pressed space with no release. The next trial's
  press of space was then a held key (R2), not a response, and with no
  deadline the run did not end. A keyboard sends the release; the rule is
  jsPsych's.
- Not used by any of the seven examples: `wait_for_key_release` and
  `max_hold`, `allow_held_key`, KEYCODE matching, and RISING and FALLING
  crossings. The how-to guides use the crossings; no example runs them.
  Each example writes its own columns, with jsPsych's names first, so the
  header has no row formatter
  ([Decisions: features the examples did not use](#decisions-features-the-examples-did-not-use)).

## Bindings

`ysp-response` (Python, `bindings/python/ysp_response`, the module
`ysp.response`) and the MEX `ysp_response` (`bindings/mex/ysp_response.c`)
bind the collector for a PsychoPy or Psychtoolbox experiment and for an
analysis script. Each compiles this header and `ysp/input.h`, nothing
else; the Python module imports `ysp.input` for the input classes. The
Python README and the MEX README have the reference;
[Decisions: the bindings](#decisions-the-bindings) has the decisions.

Not bound, and why:

- The frame-loop and data helpers (`yrsp_update_frame()`,
  `yrsp_feed_screen()`, `yrsp_set_landing()`, `yrsp_onset_flip()`,
  `yrsp_onset_audio()`, `yrsp_onset_landing()`, `YRSP_DATA_COLS` and
  `yrsp_data_set()`): they read structs of `ysp/screen.h`, `ysp/audio.h`,
  `ysp/timeline.h` and `ysp/trials.h`, which no binding gives.
  `set_onset()` takes the same values (`src`, `tier`, `residual`,
  `frame`), and `data_row()` gives the columns.
- The response-trigger glue (`yrsp_rule_choices()`, `yrsp_rule_arm()`,
  `yrsp_rule_window()`, `yrsp_rule_sent()`): it needs `ysp/device.h` in
  the same translation unit, and it reads the collector's state. A binding
  that compiles both headers is the place for it. `set_sent()` takes the
  rule's fires (`t`, `kind`, `device`, `control`, `choice`, `written`), so
  the mismatch flag works across the two packages.
- `yrsp_cursor`, `yrsp_from_sdl()`, `yrsp_from_mouse()` and the source
  entries of SDL and raw mice: a PsychoPy, Psychtoolbox or analysis user
  has no SDL events or raw mouse reports.
- `yrsp_params()`: the loader's and the designer's table, in ns.
- `yrsp_onset_now()` and `yrsp_set_origin()`: a script sets the onset
  itself, so it has it; no binding user has asked for a DISTANCE origin.
  `set_window()` (Python) and `'set_window'` (MEX) are bound, and
  `min_rt` may be negative.
- `yrsp_set_wait_final()`: not bound in either binding.
- A clock: the header has none, so the binding has none. Give every time
  on one clock (PsychoPy's `win.flip()` and `tDown`, Psychtoolbox's
  `GetSecs`, or ysp's clock for `ysp.box` and `ysp.device` events).

## Decisions

### Decisions: the collector

| Option | Measured | Decision |
|---|---|---|
| Drop a second report of one key in the collector | SDL 3.4 reports a virtual-key tap two times, -0.1 to 34.2 ms apart (518 taps, Windows 11, Iris Xe laptop). In the collector, a program that read the same events (`trial_adjustment`) stepped two times: every consumer of `yscr_event_input()` needs the rule, not only the collector. The filter costs 9.6 ns per key event at p50 (MinGW-w64 gcc 16.1 `-O2` on Windows, machine not recorded) | The filter is in `ysp/screen.h`'s input bridge, for every reader of the events; the collector has no rule of its own. See [The double report](#the-double-report) |
| Merge two reports of one key from any device | Injected input (SendInput) has device 0 on both SDL paths; a physical keyboard's raw report has its own handle (Windows 11, Iris Xe laptop) | Merge only when the devices are equal or one is 0. See [The double report](#the-double-report) |
| Merge abort presses within 30 ms | One of the 518 measured gaps between a virtual-key tap's two reports is 34.2 ms (Windows 11, Iris Xe laptop), so two Shift+Esc presses injected by virtual key could count as four and trigger the panic watchdog | `ysp/screen.h` merges abort presses within 50 ms, as keys |
| RT from the listener's start, as jsPsych | Not measured: the listener's start is not the stimulus's screen time | RT from the flip record's onset of the stimulus's frame, with its tier ([RT starts at the flip onset](#rt-starts-at-the-flip-onset)) |
| Match keys by keycode by default | Not measured: "the F and J keys" means positions, and positions do not move with the layout | Scancodes (physical keys) by default; keycode matching on request; every entry logs both |
| `kinds` 0 takes every kind | Not measured: a click that brings the window to the front must not end a keyboard trial, and a scanner pulse must not end an ALL_KEYS trial | `kinds` 0 is the keyboard only; `YRSP_KINDS_ALL` leaves SYNC out ([`kinds` 0 is the keyboard only](#kinds-0-is-the-keyboard-only)) |
| Interpolate the time of a crossing | Not measured: SDL sends an axis value when it changes, so the signal is a step | The time of the first sample at or past the level |
| One combined uncertainty for RT | Not measured: the onset's tier and the stamp's tier rest on different evidence, and a sum would hide which part is unknown | Both tiers and bounds, side by side |
| End the window at a press that is valid against the plan | With no deadline, a landing one frame late made the press EARLY: ENDED_EARLY and no response (`tests/adapt/response_test.c`, the player's 60 Hz probe; machine not recorded) | `yrsp_set_wait_final()`, opt-in; the window ends at the record, one or two frames after the onset on GLX_OML. See [Waiting for the final onset](#waiting-for-the-final-onset) |

### Decisions: features the examples did not use

The seven examples of [What the examples show](#what-the-examples-show)
chose between these.

| Option | Measured | Decision |
|---|---|---|
| `yrsp_format_header()`, `yrsp_format_row()`, `desc.settle` | Not measured on hardware: read and counted (`wc -l`) in the sources. 0 of the seven examples used them: each writes its own columns, with jsPsych's names first. Removing them and the double-report rule took 128 lines of code out of `ysp/response.h` ([The trim: line counts](#the-trim-line-counts)). `settle` only delayed `YRSP_ENDED`: a press stamped before the deadline counts when it is fed after the end, until the next `yrsp_arm()` (the collector classifies by time), and each example's feedback and inter-trial interval give a late report that time | Removed |
| Remove `wait_for_key_release` and `max_hold` | Not measured: a jsPsych option that ported designs set; about 20 lines; tests and mutants cover it | Kept |
| Remove `allow_held_key` | Not measured: a jsPsych option; 2 lines beyond the held table, which R1 and R2 need anyway | Kept |
| Remove KEYCODE matching | Not measured: the only way to match the key a layout types (jsPsych's `KeyboardEvent.key`); about 10 lines | Kept |
| Remove RISING and FALLING crossings | Not measured: the how-to guides use them (a gamepad trigger, pen pressure); FALLING is 2 lines beside DISTANCE, which `trial_mouse_tracking` runs | Kept |

### Decisions: times and columns

| Option | Measured | Decision |
|---|---|---|
| Times as `double` seconds in the desc and the result, NaN for none | Not measured: the repository's C APIs use `int64_t` ns (README.md, Conventions). The collector works in ns inside | Every time is `int64_t` ns; the caller rounds (`YRT_S()`) ([Times in ns, open and close](#times-in-ns-open-and-close)) |
| -1 for "no time" | Not measured: an RT can be negative, and so can a hold duration (a release on a path that stamps earlier than its press's) | `YRSP_NO_TIME` (`INT64_MIN`) |
| `yrsp_init()` | Not measured: a call that takes a desc and checks it is what open means elsewhere in ysp | `yrsp_open()` and `yrsp_close()`; every failing call writes `yrsp_error()` |
| Data-file columns of seconds without a suffix | Not measured: jsPsych writes ms and PsychoPy s, so a file read with the wrong habit is off by 1000 and nothing flags it | Every column of seconds ends in `_s`; `ysp/trials.h` refuses a `TIME_NS` column without it ([Columns of seconds end in `_s`](#columns-of-seconds-end-in-_s)) |

### Decisions: the first trial

| Option | Measured | Decision |
|---|---|---|
| The frame-loop helpers in place of the loop written out | `trial_keyboard`, 4 runs each way: no late, early or skipped frame; frame thread p50 0.113 to 0.144 ms written out, 0.119 to 0.131 ms with the helpers (Windows 11, Iris Xe laptop, 60 Hz, MSVC 19.44 `/O2`) | Kept. See [The frame-loop helpers' cost](#the-frame-loop-helpers-cost) |
| Where `yrsp_set_landing()` lives | Not measured: it reads a `ytl_event` and calls `yrsp_set_onset()`. `ysp/response.h` must not include `ysp/timeline.h` (both are pure computation), so it appears when the timeline came first, as `yrsp_onset_landing()` does | `ysp/response.h`, inline with `ysp/timeline.h` |
| Where `yrsp_update_frame()` lives | Not measured: it reads `yscr_frame.done` and calls `yrsp_onset_flip()`, `yrsp_set_onset()` and `yrsp_update()`. The same rule | `ysp/response.h`, inline with `ysp/screen.h` |
| Where `yrsp_feed_screen()` lives | Not measured: `yscr_poll()` needs a complete `SDL_Event`. A file that compiles `ysp/screen.h`'s implementation has it | `ysp/response.h`, inline with `ysp/screen.h` and SDL3 |
| Where `yrsp_plan_frame()` lives | Not measured: it gives the frame the collector waits for. A function, so the test reaches it without a screen, and a program with its own record source (`yscr_on_flip()`) can use it | `ysp/response.h`, a function |
| Where `YRSP_DATA_COLS` and `yrsp_data_set()` live | Not measured: the result's fields are this header's. `ysp/trials.h` includes only `ysp/table.h` and must not know a collector | `ysp/response.h`, inline with `ysp/trials.h` |
| Where `ygfx_open_screen()` and `ygfx_show_until_key()` live | Not measured: they need the screen and the gfx, which `ysp/gfx.h` has | `ysp/gfx.h` |
| Where `ygfx_text_make()` lives | Not measured: the font reader and the curve sets are `ysp/outline.h`'s, which is pure computation; `ysp/gfx.h` builds on `ysp/screen.h` and `ysp/color.h` only, so the text appears when `ysp/outline.h` came first ([conventions.md](conventions.md), Dependencies) | `ysp/gfx.h`, with `ysp/outline.h` first |
| One call for the input, the record and the deadline | Not measured: the screen's queue has more than one reader. `trial_adjustment` steps a value per key, `trial_mouse_tracking` routes the bridge's events and SDL's, and `trial_two_keyboards` routes by device | Not done; those examples keep their own loop and use `yrsp_update_frame()` alone |
| `YRSP_ENDED` once | Not measured: the examples keep a `responding` flag | Not done; the status stays `YRSP_ENDED` until the next `yrsp_arm()` |
| A new thin header for the first trial | Not measured: every helper fits an existing header under the dependency rules | Not done |

### Decisions: the parameter table

| Option | Measured | Decision |
|---|---|---|
| The shape of the table | Not measured: the ysp tables read alike. `values` is last, so the older tables (`yscr_param`, `yau_param`) are its prefix | `name`, `type`, `min`, `max`, `def`, `unit`, `doc`, then `values` |
| How an enum's values are given | Not measured: a definition writes the name; the loader finds the number in the same string that the designer shows | `values` as `"all=0,list=1,none=2"`, names lower case, the C enum's suffix |
| What `def` holds | Not measured: `kinds` 0 is the keyboard bit (1), `max_hold_ns` 0 is 2 s, `trace_kinds` 0 is every kind (65535). A designer shows the default that runs | The value a zero field means after `yrsp_open()`, not the zero itself |
| A zero `trace_kinds` kept as 0 in the handle | Not measured: the table and the handle then disagree, as they would for `kinds` | `yrsp_open()` writes 65535 for a zero `trace_kinds`; nothing traced changes |
| Durations' names and unit | Not measured: the player maps `x_ns` to the definition's `x_s` (D4) by the name | Durations keep their `_ns` names, unit `"ns"` |
| Which fields are in the table | Not measured: `choices`, `n_choices`, `sources` and `trace` are the caller's arrays. The player allocates the trace that the definition asks for | Not in the table: `choices` and `n_choices` as such, `sources`, `trace`. `trace_cap` is in it |

### Decisions: response triggers

| Option | Measured | Decision |
|---|---|---|
| The helpers in `ysp/device.h` | Not measured: they read the collector's onset, window and state, which this header owns. This header stays pure: the helpers call `ysp/device.h` only where a program included it | The helpers here |
| Where the helpers compile | Not measured: a program that included this header first includes it again after `ysp/device.h`, as `ysp/device.h` does for `ysp/screen.h` | Outside the include guard, keyed on `YSP_DEVICE_H_INCLUDED` |
| The rule's window | Not measured: the same bounds as VALID, so the rule and the collector give one class to a press with the onset they both have | `[onset + min_rt_ns, onset + duration_ns)` |
| The window after the end | Not measured: AFTER_END presses are no responses. A press stamped before the deadline and fed after it still counts, so its code goes too | Closed after a response ended the window; open at a deadline end |
| Which choices `yrsp_rule_choices()` takes | Not measured: the rule matches a press's kind, device and control. A crossing is a SAMPLE level, and a keycode is not a control | It refuses crossings, KEYCODE matches, ALL and NONE |

### Decisions: codes sent

| Option | Measured | Decision |
|---|---|---|
| How the row shows a code that disagrees | Not measured: the row already has the result's flags; a flag adds no column to the data files. An analysis finds the trials with `rsp_flags & 0x400` | A result flag, `YRSP_R_SENT_MISMATCH` (0x400), in the `rsp_flags` column, and `n_sent` in the result |
| The agreement rule | Not measured: one rule covers every way the two can disagree: an anticipation, an early or a late press, a press that is no choice, a VALID press that is not the response, another choice's code, two codes for one press, a press the collector never got, a response without a code | The presses with a written code are exactly the presses the result counts as responses (the response; with persist, every VALID press), each code for its press's choice |
| A failed write | Not measured: the EEG does not have it. A write still running counts as sent | No code |
| The choice in ALL mode | Not measured: ALL mode has no choice index | The choice is compared in LIST mode only |
| More than 8 codes in a window (`YRSP_MAX_SENT`) | Not measured: a code that is not kept cannot be checked; the flag must not claim agreement | Flagged |
| `yrsp_set_sent()` as a call into `ysp/device.h` | Not measured: the collector stays pure; another producer of early codes uses the same call | Plain data |
| No `yrsp_set_sent()` since the arm | Not measured: a program without a rule gets no flag | Not compared |

### Decisions: the task examples

| Option | Measured | Decision |
|---|---|---|
| `YRSP_R_TIMEOUT` whenever the window ended with no response | Not measured: a trial aborted on an early press, before any onset, got TIMEOUT \| NO_ONSET, and the row said the participant was too slow (`trial_posner`) | `YRSP_R_TIMEOUT` only when the deadline ended the window (`ended_by` 2) |
| A float position sum in `yrsp_cursor` | Drifted 0.033 px off the count grid in 160 reaches at gain 0.1 (the Linux desktop, Debian 12, GCC 12.2), so the data depended on the gain's binary value; `trial_visuomotor` had to restrict its exact checks to powers of 2 | An `int64_t` count sum per axis; the position is the placed point plus gain x counts, rounded to float once |
| A position the cursor did not compute | Not measured: the struct's fields stay the API | Setting `x` and `y` places the cursor: a new origin, counts from 0. A gain change does the same, so the position does not jump |
| The clamp | Not measured: the edge stays on the grid | The clamp holds the count sum on the last grid point inside the area; a move back leaves the edge at once |
| `yrsp_data_set()` on a column bound to the caller's row | Not measured: a row struct with an `rt_ns` field has a column `rt_s`. Setting it failed, and the row was lost | It skips a column of one of its names that `ysp/trials.h`'s `ytr_data_col_settable()` says takes no per-row value (a bound column, a `YTR_COL_TEXT` column) |
| Presses before the onset are never responses | Not measured: a forced-response (timed-response) task's response before the stimulus is data | A negative `min_rt_ns`: presses in `[onset + min_rt_ns, onset)` are responses with a negative rt. EARLY is `rt < 0 and rt < min_rt_ns`; with `min_rt_ns >= 0` nothing changes. The bound is -1e6 s, as the durations' |
| Two collectors for two deadlines | Not measured: a key released while the other collector was fed stayed down there; its next press was HELD, and the trial hung | One collector, `yrsp_set_window(&c, min_rt_ns, duration_ns)` per arm; down state stays per collector, and HELD KEYS says that every collector must see every event |
| A down-state table shared by collectors | Not measured: a shared table would need the collectors to agree on one event stream, which is the rule anyway | Not shared |
| Search `f.done` for the landing frame | Not measured: `yrsp_plan_frame()` returns -1 once the onset is final, so a script that waited for the target's onset had to find it itself; a first version of `trial_visuomotor` hung on this | `yrsp_onset_now(&c, &o)` |
| A DISTANCE crossing from the last position fed before the arm only | Not measured: the reference could not be set | `yrsp_set_origin(&c, choice, x, y)` |
| The early-press check after `ytl_evaluate()` | Not measured: after it, the landing frame already shows the target | THE FRAME LOOP puts the check before `ytl_evaluate()` |

### Decisions: the bindings

| Option | Measured | Decision |
|---|---|---|
| Times in the bindings | Not measured: the binding rule (docs/bindings.md). A clock time of a day keeps its ns: the whole seconds convert exactly and only the fraction is scaled; the test gives back every ns of 22,004 values `ns / 1e9` below 2^23 s | Every time is seconds; the exact ns is beside each absolute time and the RT (`t_ns`, `rt_ns`, `t_onset_ns`, `t_response_ns`) |
| The event's layout | Not measured: `feed()` takes any 16-tuple in that order (a structseq is a tuple) or any object with those attributes, so the other packages' events go in without an import, and a log read back into a namedtuple or a `SimpleNamespace` goes in too | One layout in `ysp.response`, `ysp.box` and `ysp.device`: a structseq `Event` (`t`, `t_ns`, `device`, `control`, `code`, `mods`, `kind`, `type`, `flags`, `stamp`, `unc`, `x`, `y`, `value`, `aux`, `ticks`); in MATLAB a struct array with those fields |
| `t_ns` against `t` | Not measured: a log keeps the exact ns; the seconds are for a person | `t_ns` wins over `t` when it is an int |
| `unc`'s unit | Not measured: the one non-ns time in ysp (docs/conventions.md); the binding keeps its range and states its cap | Seconds, `unc_us / 1e6`; 0.065535 means "65.5 ms or more" |
| An allocation per fed event | `tracemalloc` shows no growth over 4,000 feeds of each form (Windows 11, MSVC 19.44, CPython 3.14.3 and 3.8.20; WSL2, gcc 11.4, CPython 3.12.14). A tuple's items are borrowed; an object's attributes are looked up with names interned once; the status is a `Status` member made at import | No allocation per fed event. A MEX `feed` reads a struct array in place, so one call per frame takes every event of the frame |
| Read an object's fields with `getattr` | 10 missing fields raised 10 `AttributeError`s: 3.9 us per event, against 324 ns from the instance dict (Windows 11, i7-1360P, AC; median of 15 runs of 200,000 events) | The instance dict first; a field the dict lacks costs a lookup in a per-class cache, not an exception ([The bindings' cost per event](#the-bindings-cost-per-event)) |
| The result's "none" | Not measured: a vector of RTs over trials keeps its rows in MATLAB; `None` is Python's null | `None` in Python; in MATLAB `NaN` in seconds and `intmin('int64')` (`YRSP_NO_TIME`) in ns, and an index 0 |
| `Result.response` | Not measured: the data column `response` is the name (`YRSP_DATA_COLS`), as jsPsych's is | The choice's name; `choice` its index |
| Rescoring a trial from a log | Not measured: rescoring under other rules is an analysis's task. It is a sequence of this header's calls: the events stamped before `arm` at the start of the list go in before `yrsp_arm()` (a key held from before the window stays held), the rest after the arm and the onset; then `update(end)` when given, and `finish()`. The test checks that it gives the live loop's result | `score(events, onset, arm=, end=)`: one trial from a log |
| The data row | Not measured: `yrsp_data_set()` writes into a `ysp/trials.h` writer, which a PsychoPy experiment does not have; the twelve columns, with the onset's tier and source in every row, are what a row needs. The Python test reads the names from this header's `YRSP_DATA_COLS` | `data_row()` (Python) and the second output of `finish` (MEX): the `YRSP_DATA_COLS` columns by `yrsp_data_set()`'s rules |
| An enum argument as a name or a number | Not measured: with both, a number was checked against 0..15 or 0..255, wider than the sets, so an invalid value passed to the header ([docs/bindings.md](bindings.md#one-way-enums)). The names are `yrsp_params()`'s `values` (`"keycode"`, `"rising"`, `"list"`), which the loader uses too | One way: Python takes the member of its class only (`ysp.input.Kind`, `EventType`, `EventFlag`, `Tier`; this module's `Status`, `Mode`, `Match`, `Cross`, `OnsetSource`, `EntryFlag`, `ResultFlag`, `KindMask`), and a name or a bare int raises `TypeError` with the class; MEX takes the lower-case name only. Scalar results are members (MEX: names; flags a cell of names): the status, the result's `kind`, tiers, `onset_src` and `flags`, an entry's `kind`, `flags`, `stamp`, `arrival_class` |
| Enum members in an event and a data row | Not measured: an event is the shared numeric layout of `ysp.box` and `ysp.device`; a data row is what a data file holds, and an `IntEnum` member would print as its name on CPython 3.10. The members compare equal to them; MEX's `'constants'` gives `Kind`, `EventType`, `EventFlag`, `Tier`, `OnsetSource` and `ResultFlag` for them | An event's fields (`Event`, `trace()`, `event()`'s result, MEX event structs) and `data_row()` stay numbers |
| `kinds=` and `trace_kinds=` as `Kind` | Not measured: a mask bit is `1 << kind`, a set of its own. Its `ALL` is the header's 0xFFFF: every bit, the caller's kinds 9 to 15 too, and in `kinds` the header leaves SYNC out of it. So it is not the union of the other members and no second spelling. An empty mask is refused: 0 means the keyboard in `kinds` and every kind in `trace_kinds`, which leaving the argument out says | A `KindMask` (MEX: a cell of names, or `'all'`). The caller's bits are `KindMask.user(n)`, the bit of `Kind.user(n)` (MEX: `'user+n'`; docs/bindings.md, "Caller-reserved ranges") |
| A member for `YRSP_E_CLASS_MASK` | Not measured: it is the union of `VALID`, `EARLY`, `ANTICIPATION` and `LATE`, not a flag an entry carries; `arrival_class` gives the class bit | No member |
| Enums for the `AXIS_*` bases and the `EYE_*` codes | Not measured: a control is a base plus an SDL axis (`AXIS_GAMEPAD + 5`), an open set, and `AXIS_PEN` equals `AXIS_PEN_PRESSURE`: no enum holds them. The eye codes are `ysp.eye`'s classes (`Eye`, `EyeControl`), which an eye-tracker script has | The `AXIS_*` bases stay int constants; `ysp.response` has no `EYE_*` codes |
| A choice or desc field that the header does not have | Not measured: a typo would leave a default in force without a word | Refused |

## Measurements

### Second key reports

2026-10-07, Windows 11, the Iris Xe laptop, SDL 3.4. `screen_input
--reports`, F24 injected with SendInput while the window had the focus;
20, 50, 50, 199 and 199 presses per row in five runs, 518 taps in all.
Every report had `which` 0.

| Injection | Hold | Reports per press | Second report after the first |
|---|---|---|---|
| Virtual key (`wVk`, scan code 0) | tap | 2 press-release pairs | -0.1 to 34.2 ms; 517 of 518 within 17.1 ms |
| Virtual key | 100 ms | 1 press, then 1 repeat | |
| Scan code (`KEYEVENTF_SCANCODE`) | tap | 1 | |
| Scan code | 100 ms | 1 | |

### The double-report filter's cost

2026-10-09 (the date the numbers entered the docs), MinGW-w64 gcc 16.1
`-O2` on Windows (machine not recorded), on AC, under the timing guard. 15 runs of 1,000,000 events through a
full 16-key table: 9.6 ns per keyboard event at p50 (9.1 to 11.0 ns).

### The trim: line counts

Removing the format functions and `settle` and moving the double-report
rule to `ysp/screen.h`'s input bridge changed the headers' sizes by
`wc -l`: `ysp/response.h` from 1551 to 1415 lines (128 lines of code
out, 11 in, the rest its manual and changelog); `ysp/screen.h` from 7697
to 7860 (96 lines of code in, with the struct fields and the parameter
table, 4 out; the rest its manual and changelog).

### The examples in a window

2026-10-08, Windows 11, the Iris Xe laptop, MSVC 19.44 (`/W4 /WX`,
`msvc-full`) and MinGW-w64 gcc 16.1 (C11, `-Wall -Wextra -Wpedantic
-Wshadow -Werror`). In a window, an injector sent keys by scan code and
mouse input with SendInput, only while the program's window was in front.
The `trial_keyboard` row is of 2026-10-07, with the loop written out
and the double-report rule in the collector.

| Example | `--sim`, both compilers | In a window (MSVC) |
|---|---|---|
| `trial_keyboard` | 6 trials as scripted, onset tier 4 (SIM) from the flip records | No keys: 2 timeouts, final onsets of tier 2 (composed) and 1 (independent flip), landing residuals 5 to 49 us. Keys from SendInput (scan codes and virtual-key taps): 6 trials. A virtual-key tap's press and release came with the same stamp (one raw-input poll), so its `rt_key_duration` was 0 |
| `trial_same_different` | 4 trials as scripted | 4 trials; SOA 0.79996 to 0.80000 s from flip records (planned 0.8 s); onset tiers 1 and 2 |
| `trial_srt` | 24 trials as scripted | 24 trials (blocks S and R); onset tier 1 |
| `trial_adjustment` | 3 trials as scripted | 3 trials; steps in the trajectory file |
| `trial_mouse_tracking` | 2 trials as scripted, SDL's pointer and `--raw-mice` | SDL's pointer: 34 and 37 samples of 40 injected moves 10 ms apart, movement onset tier 3. `--raw-mice`: 40 and 40 samples, tier 0. The first two of eight `--raw-mice` runs lost the focus after the first click and got no more input (one before and one after the example confined the cursor); the cause was not found. The example confines the hidden system cursor to its window (`SDL_SetWindowMouseGrab()`), since a click goes to the window under that cursor |
| `trial_audio_keyboard` | 4 trials as scripted; tone tier 4 (null device) | 4 trials; WASAPI shared, tone tier 2, residuals within 6 us, every onset confirmed |
| `trial_stop_signal` | 8 trials as scripted; SSD 0.25 then 0.30 s | 8 trials; SSD as shown within 2 us of the plan (0.249998 and 0.199999 s); go onset tiers 1 and 2, tone tier 2 |

### The first trial: line counts

Each example with its frame loop written out, then with the helpers.
`total` is `wc -l`; `code` is the non-blank, non-comment lines without
the `--sim` participant (a line that names a `sim` variable goes, with
the block it opens); `loop` is the same inside the frame loop. Part of
`code` is the setup's descs, written as compound literals with the
helpers. The `trial_stop_signal` and `trial_2afc_adaptive` rows count
the version that times the stop tone and the `--sim` keys from the flip
record: `trial_stop_signal` grew by 16 code lines, because it plans the
tone when the go stimulus lands and moves it when the record differs.

| Example | total | code | loop | Helpers used | Data writer |
|---|---|---|---|---|---|
| `trial_keyboard` | 419 to 371 | 256 to 184 | 96 to 61 | all, and the instruction screen | yes |
| `trial_same_different` | 397 to 363 | 253 to 213 | 97 to 78 | open, feed, update, landing | yes |
| `trial_srt` | 366 to 338 | 237 to 211 | 79 to 66 | open, feed, update, landing | no |
| `trial_adjustment` | 428 to 396 | 248 to 217 | 86 to 78 | open, update, landing | no |
| `trial_mouse_tracking` | 496 to 482 | 315 to 300 | 119 to 110 | open, update, landing | no |
| `trial_audio_keyboard` | 333 to 312 | 196 to 169 | 63 to 53 | open, feed | yes |
| `trial_stop_signal` | 422 to 420 | 297 to 277 | 116 to 115 | open, feed, update, landing | yes |
| `trial_2afc_adaptive` | 512 to 510 | 345 to 327 | 90 to 82 | open, feed, update, landing | yes |
| `trial_stroop` | 510 to 492 | 353 to 333 | 103 to 90 | open, feed, update, landing | no |
| `trial_rdk` (`examples/rdk/`) | 453 to 395 | 324 to 255 | 107 to 87 | open, feed, update, landing | yes |
| `trial_images` (`examples/pack/`) | 455 to 419 | 311 to 258 | 98 to 76 | open, feed, update, landing | yes, without the session's columns |
| `trial_sternberg` (`examples/timeline/`) | 554 to 510 | 362 to 319 | 130 to 109 | open, feed, update, landing | yes |

### The frame-loop helpers' cost

`trial_keyboard` with its frame loop written out and with the helpers,
built the same way (MSVC 19.44 `/O2`, a wrapper that logs every flip
record and the frame thread's time from `yscr_begin()` returning to
`yscr_flip()` being called), 20 trials with no key (each trial times
out), two runs of each, interleaved, under the timing guard. Windows 11,
the Iris Xe laptop, 1920 x 1200 at 60 Hz, AC, 2026-10-10. The first 120
frames of each run are left out (the wrapper takes the foreground
there); they had no late frame either, but for one in a written-out run.

| Run | Frames | Late | Late target | Early | Tier | Interval mean, sd, max (ms) | CPU p50, p99, max (ms) |
|---|---|---|---|---|---|---|---|
| window, written out 1 | 4055 | 0 | 0 | 0 | 1 | 16.6664, 0.0008, 16.672 | 0.144, 0.418, 1.150 |
| window, written out 2 | 4056 | 0 | 0 | 0 | 1 | 16.6664, 0.0008, 16.669 | 0.118, 0.272, 1.882 |
| window, helpers 1 | 4056 | 0 | 0 | 0 | 1 | 16.6664, 0.0008, 16.673 | 0.128, 0.261, 0.922 |
| window, helpers 2 | 4055 | 0 | 0 | 0 | 1 | 16.6664, 0.0009, 16.675 | 0.119, 0.268, 2.023 |
| fullscreen, written out 1 | 4060 | 0 | 0 | 0 | 1 | 16.6664, 0.0008, 16.670 | 0.113, 0.211, 0.379 |
| fullscreen, written out 2 | 4060 | 0 | 0 | 0 | 1 | 16.6664, 0.0003, 16.672 | 0.138, 0.310, 2.130 |
| fullscreen, helpers 1 | 4059 | 0 | 0 | 0 | 1 | 16.6664, 0.0009, 16.672 | 0.125, 0.387, 1.661 |
| fullscreen, helpers 2 | 4060 | 0 | 0 | 0 | 1 | 16.6664, 0.0003, 16.674 | 0.131, 0.326, 0.956 |

No flip moved: no late, early or skipped frame in any run, every record
tier 1 on the independent-flip path, and the frame thread's median time
within the spread of the written-out runs (0.113 to 0.144 ms written
out, 0.119 to 0.131 ms with the helpers). A first try of the window runs
ran with the window in the background: DWM showed it at 15 Hz and every
record was ESTIMATED, in both builds. A window that does not get the
foreground is not a timing run.

`trial_rdk` with its loop written out and with the helpers (2026-10-11
and 2026-10-12), the same wrapper and conditions, in a window: 16 trials
with no key (`--reps 2 --seed 7`), five runs of each, interleaved. The
first 120 frames of each run are left out.

| Runs | Frames each | Late | Late target | Early | Tier | Interval mean, sd, max (ms) | CPU p50 (ms) | CPU p99 (ms) |
|---|---|---|---|---|---|---|---|---|
| written out, 5 | 2596 to 2599 | 0 | 0 | 0 | 1 | 16.6664, 0.0006 to 0.0010, 16.669 to 16.678 | 0.166 to 0.209 | 0.346 to 0.578 |
| helpers, 5 | 2598 to 2599 | 0 | 0 | 0 | 1 | 16.6664, 0.0006 to 0.0009, 16.669 to 16.670 | 0.161 to 0.186 | 0.372 to 0.513 |

No flip moved after frame 120. Among the first 120 frames, frame 0 of one
helpers run was a frame late (24 ms, on the composed path while the
window took the foreground); no other frame of the ten runs was late.
Frame 0 is the first trial's fixation, 0.5 s before the dots.

### Waiting for the final onset: cases

`tests/adapt/response_test.c` and the player's probe (a 60 Hz frame loop
that feeds a press before the frame's record), duration 0; machine not
recorded.

| Case | Without the rule | With the rule |
|---|---|---|
| `min_rt` 0, the landing a frame late, press 5 ms after the plan | Ends on the press; no response, ENDED_EARLY | The press is EARLY; the window stays open; the next press (300 ms) is the response |
| `min_rt` 0, onset 40 us after the plan, press 20 us after it | No response, ENDED_EARLY | The same as above |
| `min_rt` 100 ms, landing 2 frames late, press 110 ms after the plan | The record comes first: an anticipation, the window open | The same |
| `min_rt` 0, onset at the plan, press 5 ms after it | A response, RT 5 ms | A response, RT 5 ms, ended at the record (16.7 ms) |

### The bindings' cost per event

2026-10-25, Windows 11, the Iris Xe laptop (i7-1360P) on AC, under the
timing guard; median of 15 runs of 200,000 events (a press and a release
of a key that is no choice, into an open window):

| Call | Per event |
|---|---|
| Python `feed(Event)`, `feed(16-tuple)` | 220 ns, 213 ns |
| Python `feed()` of a `SimpleNamespace` with 6 fields, with 16 | 324 ns, 376 ns |
| Python `key(t, scancode)` | 197 ns |
| Python `feed_many()` of a 10-event list | 304 ns |
| MATLAB `ysp_response('feed', h, s)`, `s` 2 events, 10 events | 2.7 us, 4.8 us per call |
| MATLAB `ysp_response('key', ...)` | 1.0 us per call |

A frame with 10 events takes under 5 us in either language. Reading an
object's fields with `getattr` cost 3.9 us per event when 10 fields were
missing (10 `AttributeError`s); the instance dict and a per-class cache
give the 324 ns above.

## Not done

- Output to a `ysp/rt.h` ring (`YRT_SRC_INPUT`).
- Stimulus boxes at each flip for mouse tracking; velocity-based movement
  onset; chords.
- A protocol parser for any response box.
- Timing of mouse, touch, pen and gamepad events from a device (the
  adapter is checked on filled structs only). Keyboard timing with a
  physical key (`screen_input --hand` is the check).
