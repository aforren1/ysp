# The player

The player loads a pack, checks its experiment definition, lowers the
definition onto the ysp headers and runs it: in a real window with the
participant's keyboard, mice and the rig's devices, or on the simulated
display (`--sim`). It is a program (`player/`, target `ysp_player`,
option `YSP_BUILD_PLAYER`), not a single header. It reads format versions
1 and 2 ([experiment_format.md](experiment_format.md), D1 to D15 and
part 3). A version 2 signal role takes its adapter from the rig profile's
`signals` (G18; raw mice, and gaze from an eye tracker role). The rig
profile picks the display, the sound device and the onset offset; box,
parallel, eye tracker and VPixx roles open their devices, and the data
set names each device that a role used. `pl_check()` gives the designer
the refusals that a real run gives from the definition alone. The runner
protocol and `ysp/app.h`'s loop (rig_spec 4.2.1) are not built.

This page has the how-to guides, the reference for the data set and for
`pl_check()`, the design by topic, the decisions with their evidence, the
measurements, and what is not verified. Labels such as D20 and G18 are
sections of [experiment_format.md](experiment_format.md); F labels (F26,
"reading F38") are the format gaps that
[experiment.md](experiment.md), "Gaps found in the format",
lists with the reading the player takes.

The numbers come from one machine, the Linux desktop: an Intel Core
i5-14500 (20 threads), Debian 12, kernel 6.11 liquorix, GCC 12.2, an AMD
RX 6600 with Mesa 22.3.6 under Xorg 21.1, one 1920 x 1080 output at
60 Hz, SDL 3.4.18. Real runs are measured on this Linux X11 desktop
only. Each measurement gives its conditions and its date.

## How-to: run a session

Build the pack with `ypak build`. Run the player from a folder that is not
the source tree (it writes a new data set folder, `DIR`, which must not
exist):

```sh
ysp_player PACK.ysppak --out DIR --seed 7 --field participant=1
```

1. The player loads the rig profile: `--rig FILE` (a path) or `--rig NAME`
   (a profile in the user's rig folder, ysp/rigfile.h "WHERE IT LIVES").
   With no `--rig`, it takes the folder's `profile.json` when there is one.
2. It binds each role of the definition (2.9). An input role that the rig
   does not bind and that lists the family `keyboard` takes the keyboard.
   A required role with no device and no keyboard stops the start, with
   the role's name.
3. It checks each bound role's `min_tier` (2.9), before any device or the
   display opens, so a refusal never sets full screen. A role's tier comes
   from the rig profile: tier 1 for an input with a checked bounds
   loopback in the profile, else UNKNOWN, which is below every
   `min_tier`. An output role is UNKNOWN: ysp/rigfile.h gives no output a
   tier yet. A role below its `min_tier` stops the start, with the role's
   name and tiers. `--allow-below-tier ROLE[,ROLE]` starts anyway for the
   roles it names; every other role keeps its check. `session.json` then
   has `"allow_below_tier"` (the list) and each such role `"below_tier":
   true`. A value that starts with `-`, an empty entry (`trig,`) or a
   name that is not a role of the definition is a bad argument: exit 2,
   in `--sim` too. In the same step it checks the response rules of the
   bound device roles (the same choices, codes and fires a trial on one
   role; see "Explanation: what lowering decided"), so that refusal sends
   no byte to a trigger box either.
4. It opens each bound device and waits up to 3 s for it to run. A device
   that does not answer as its family must stops the start. A role of
   family `parallel` opens the port of its key through
   ysp/parallel.h: on Linux the device path, for example `"key":
   "parallel:/dev/parport0"`; on Windows the I/O base,
   `"key": "parallel:0x<BASE>"` (docs/device.md). With no port at the
   key, the start stops with `did not start` and the open's reason. A
   key of the other platform's form, or a name that is not an absolute
   path on Linux, stops the start at once with `ysp_device: desc.key:
   ...` (ysp/device.h). ysp/parallel.h has ports for Windows and
   Linux only: on another system (macOS, for example) the start stops
   with the role's name.
5. It opens the display that `YSCR_BACKEND_AUTO` picks (GLX_OML on X11),
   full screen, with the panic watchdog armed, and compiles the programs
   into the user's program cache (ysp/gfx.h, PROGRAM CACHE). The
   display is the rig profile's `monitor`, else the primary;
   a pack with sounds opens the profile's `audio.device`, else the
   default ([The display and the sound device](#the-display-and-the-sound-device)).
6. It shows blank frames for 0.5 s (`PL_LEAD_IN_NS`; 30 frames at
   60 Hz). If the definition sets `display.min_tier` and these frames are
   of a worse tier, the start stops here, before the data set folder
   exists.
7. It prints `ysp_player: running; Shift+Esc stops the session` and runs
   the session. `session.json` names the rig profile file it used
   (`rig_profile`; `null` with none).

To stop the session, press Shift+Esc. The trial that runs has no row; each
finished trial keeps its row; `session.json` gets `"aborted"`; the exit
code is 3. If the program hangs, press Shift+Esc three times within 2 s:
the watchdog puts the display's mode and gamma ramp back and ends the
process (exit code 99), and `panic.json` beside `session.json` says which
trial ran.

`--windowed` runs in a window, for development: a window's flips are tier
2 at best, so a definition with `display.min_tier` 1 does not start in
one.

Linux: key times come from the kernel's evdev time when the user can read
the keyboard's node (`tools/linux/70-ysp-input.rules`, docs/screen.md
"Kernel key times"); else from the X server's millisecond clock (tier 3).

## How-to: give a keyboard a tier

You cannot yet. A role's tier comes only from the rig profile (rig_spec
8; ysp/rigfile.h, TIER), never from the kind of stamp, a polling rate or
a product name. A keyboard role is unbound in the rig profile, so its
tier is UNKNOWN, and a keyboard role with a `min_tier` needs
`--allow-below-tier`. These are missing:

1. The rig profile cannot bind a keyboard: a role's `family` must be a
   ysp/box.h family or `lsl` (`yrig__family_id()`). It needs a family
   such as `keyboard`, with a key that names one keyboard (its evdev
   `by-id` name on Linux, a USB vid:pid and serial number elsewhere).
2. ysp/rigfile.h gives tier 1 only to a family that maps a device clock
   (xid, line, photo, lsl). A keyboard has no device clock: its times are
   the host's (the kernel's evdev time). It needs a rule for a host-stamped
   input whose bounds a loopback checked.
3. The loopback. `examples/rigfile/bounds.c` measures an input against a
   line board's output pin, but only for a ysp/device.h role. For a
   keyboard it needs: a line board (`firmware/ysp_line/`) whose output
   drives the key, through a relay or an optocoupler across the key
   switch or a solenoid on the keycap; and a mode that reads the key's
   time from the screen's input (`yscr_poll()`, the evdev time) and
   writes the same `format ysp-in-bounds 1` file (`n`, `lo_s`, `hi_s`,
   `date`) into the profile's `loopback/` folder, its SHA-256 in
   `roles.<role>.bounds`.

With those three, the keyboard role would get its tier from
`yrig_source_role()`, as the player already asks.

An output role has the same gap. ysp/rigfile.h's rule (`yrig__tier()`,
TIER) gives tier 1 only to an input family with a device clock and a
checked `bounds` file; it reads an output role's `latency` file, and
checks its SHA-256, but gives no output a tier (devices_spec.md 11.2: "No
output has a tier"). The measurement and the file exist:
`examples/device/out_latency.c` writes `format ysp-out-latency 1` (n, p5,
median, p95, max of write start to edge) and the profile stores it in
`roles.<role>.latency`. What is missing is the rule: devices_spec.md 8
proposes tier 2 with bounds for a host write after a write-to-edge
loopback, and 1 for a video-locked output (VPixx) after one. That is a
decision and a change to ysp/rigfile.h, so an output role stays UNKNOWN
here, and `--allow-below-tier` names it.

## How-to: use an eye tracker or a VPixx device

An eye tracker (`ysp/eye.h`) or a VPixx device (`ysp/dpx.h`) is a role
like a response box. Do these steps:

1. In the definition, list the family in the role's `family`:
   `eyelink`, `pupil_neon` or `pupil_core` for an eye tracker, `mouse`
   for ysp/eye.h's mouse emulation (the gaze is the mouse
   position in the player's window), `dpx` for a VPixx device. Set `direction`: `out` for codes, `in` for events,
   `both` for the two.
2. In the rig profile, bind the role to the device: its family and key
   (docs/device.md, "How-to: name an eye tracker and a VPixx device in the
   rig profile"). For example:
   ```json
   "eye":  { "family": "eyelink", "key": "eyelink:100.1.1.1" },
   "trig": { "family": "dpx", "key": "dpx:", "pulse_s": 0.002 }
   ```
3. Make sure that the player can find the vendor's library: SR Research's
   `libeyelink_core` and VPixx's `libdpx`, in their usual places, or name
   the files in `YSP_EYELINK_PATH` and `YSP_DPX_PATH`. Pupil Labs devices
   need no library.
4. If another program records with the same EyeLink tracker and manages
   its own data file, turn off the player's file in the rig profile:
   ```sh
   rigfile_profile --option eye edf false
   ```
   Do not open a data file on the Host PC by hand while the player runs:
   the player opens its own before the recording starts.
5. Run the session as usual (How-to: run a session).
6. After the session, make sure that `DIR/<role>.edf` exists. If the
   player wrote `was not copied`, the file is still on the Host PC under
   the name in `session.json` (`devices_end`, `edf.host_file`). Copy it
   with SR Research's software, and keep it with the data set.

What the player does with the role:

| Step | Eye tracker | VPixx device |
|---|---|---|
| Open | After the display (step 5), because EyeLink takes the display's size in pixels. It waits up to 10 s for the tracker to connect, then up to 2 s for the recording to start | Before the display (step 4), because a code at a flip needs the device's video period. A role with `direction` `out` needs a video period; the start stops without one |
| A code at a flip (`"trigger"` in a trial) | A message `TRIG <code>` at the flip's time (`yeye_trigger_fn`): the tracker's file has the code at the flip | A DOUT pulse of `pulse_s` at the vertical sync. The write starts half a video period before the sync, and the device holds it until the sync. With the display's onset offset the flip's onset is the sync plus the offset, so the pulse comes the offset before the light |
| A response's code (`response.trigger`) | A message `TRIG <code>` at the press's time | A DOUT pulse of `pulse_s` at once (a set of the code when the role has no `pulse_s`). No response rule: the frame loop writes it, up to a frame after the press, as for a keyboard role |
| Events | Fixations, saccades, blinks: rows of `events.csv`, `kind` `eye` | DIN changes: rows of `events.csv`, `kind` `box`, `control` the DIN bit + 1 |
| A response on the role | Refused: a response takes keys or buttons. Gaze goes to a version 2 gaze role ([How-to: read gaze into a gaze role](#how-to-read-gaze-into-a-gaze-role)) | Its buttons, as a box's: the definition's `buttons` map `control` to a choice |
| Samples | Every sample, to `streams/<role>.csv`. The tracker records from the open to the end of the session. After a lost link and its reconnect, the player asks it to record again, at most once a second. A recording that the operator stops on the tracker stays stopped | None |
| The tracker's file | EyeLink: the player opens a data file (EDF) on the Host PC before the recording starts. At the end it closes the file, copies it to `DIR/<role>.edf` and writes the name, the byte count and the SHA-256 in `session.json`. `"edf": false` in the rig profile turns this off. Pupil Labs: see the note below the table | None |
| End | Stops the recording (up to 2 s), reads the last samples, closes. EyeLink: then copies the file (see "The tracker's file" below) | Closes |

`--sim` opens no tracker and no VPixx device. A role that lists an eye
family still gets its `streams/<role>.csv`, with no rows, so the data set
has the same files.

A Pupil Labs device keeps its own recording. When the player starts the
recording, the device also records in its own software: Neon in the
Companion app on the phone, Core in Pupil Capture's recordings folder.
The player stops that recording at the end, but it does not copy it, and
`session.json` does not name it. To keep it with the data set, export it
from the Companion app or Pupil Cloud (Neon), or copy it from Pupil
Capture's recordings folder (Core), after the session. The samples that
the player received are in `streams/<role>.csv` in every case.

### The tracker's file (EyeLink)

| Item | What the player does |
|---|---|
| The name on the Host PC | `Y`, then the UTC time of the open in seconds as 7 base-36 digits (`0` to `9`, `A` to `Z`), then `.EDF`, for example `Y0TQ300P.EDF`. EyeLink takes a name of 8 characters and overwrites a file with the same name, so the name must not repeat on that Host PC. A participant's ID or the data set's folder name does not fit in 8 characters and can repeat; a time in seconds repeats only for two opens in the same second |
| When it opens | After the tracker connects and before the recording starts (EyeLink opens no file while it records). A file that does not open stops the start, with the role and the name |
| The copy | After every row of the data set is on disk. The player closes the file and copies it to `DIR/<role>.edf.part`. Then it reads the copy back, counts its bytes, computes its SHA-256, and renames it to `DIR/<role>.edf`. A copy that stops halfway never gets the final name. The player waits up to 600 s for the copy (`PL_EDF_RECEIVE_S`) |
| `session.json` | `devices`: `edf_host_file` (the name, written at the start, so a session that crashes still names its file) or `edf_off: true`. `devices_end`: `edf` with `host_file`, `complete`, and `file`, `bytes`, `sha256` after a copy, or `error` after a failed one |
| A failed copy | The player writes `the tracker's file <name> was not copied: <why>; it stays on the Host PC` (stderr) and in `edf.error`, and exits with code 1. Every other file of the data set is complete. No partial `.edf` stays in the folder |
| Shift+Esc, or an error | Shift+Esc ends as a normal end: the copy runs, and the exit code is 3 (1 if the copy fails). After an error that stops the session, the player still stops the recording and copies the file before it closes the data set; `devices_end` then has the `edf` object. It also closes the tracker before the data set closes (see "The tracker's log"). A start that fails before the data set exists writes the file's name to stderr: the file stays on the Host PC. The panic exit (Shift+Esc three times, code 99) ends the process at once: the file stays on the Host PC |
| A lost link | The disconnect closes the file on the Host PC. The player does not open another one, because a new file with the same name would overwrite it. At the end it copies the file, and `edf.complete` is `false`: the file ends at the loss. The samples after the reconnect are in `streams/<role>.csv` only |
| During the copy | The display shows the last frame until the copy ends. The copy holds the tracker's reader thread; no samples arrive, but the recording has stopped already |

Not done, and why:

- After a lost link and its reconnect, no second file opens (see "The
  tracker's file"). A file per connection needs a name per file and a
  file open that does not block the frame loop.
- Calibration and drift checks: not in the player. Calibrate before the
  session, with the vendor's software. The proposal for procedures with
  animated targets, per-trial drift checks and target records is
  [eye_targets_design.md](eye_targets_design.md).
- A `webcam` role is refused by name when the role opens, before the
  display opens: the player does not feed camera frames to ysp/eye.h's
  webcam backend yet. The `mouse` family opens ysp/eye.h's MOUSE
  backend from the rig profile (`"key": "mouse:"`) and takes the
  screen's mouse positions as gaze. When a gaze role reads
  the role, the right button held is a blink and the middle button held
  a lost track (`YEYE_FEED_BLINK`, `YEYE_FEED_LOST`), as in
  `examples/eye/mouse_gaze.c`: no gaze while held. Without a gaze role
  the buttons are responses only, and the stream keeps its gaze.
- The data set's `clock.csv` does not get the devices' clock fits, as for
  the other devices.

### The tracker's log

ysp/eye.h writes a record for each thing that the tracker connection does
(docs/eye.md, RECORDS). The player keeps these records in the data set.

| Record | Where | Columns |
|---|---|---|
| STATE | `events.csv`, `kind` `eye_state` | `code` the new state, `control` the old state, `flags` the reason, `text` the new state's name (`opening`, `running`, `lost`, `closed` and others) |
| GAP | `events.csv`, `kind` `eye_gap` | `t_s` the last data before the gap, `end_s` the first data after it |
| IDENT | `events.csv`, `kind` `eye_ident` | `code` the backend, `control` the tracker's kind, `flags` the eyes, `value` the sample rate in Hz when known, `text` the backend's name. The TEXT records `model`, `lib` and `path` follow it |
| RECORD | `events.csv`, `kind` `eye_record` | `code` the new recording state, `control` the old one, `flags` the reason, `text` `off`, `starting`, `on` or `stopping` |
| COMMAND | `events.csv`, `kind` `eye_command` | `code` the result (0 OK, below 0 an error), `control` the kind, `text` `command`, `read`, `save`, `restore`, `notify` or `connect`. The `eye_text` rows that follow give the command and the reply |
| FILE | `events.csv`, `kind` `eye_file` | `code` the result, `control` the operation, `value` the bytes, `text` `open`, `close` or `receive` |
| DATA_GAP | `events.csv`, `kind` `eye_data_gap` | `ticks` the tracker's time of the gap flag, in ns |
| DROP | `events.csv`, `kind` `eye_drop` | `value` the samples that the tracker's ring refused, in all |
| TEXT | `events.csv`, `kind` `eye_text` | `text` the record's subject and its text, for example `cmd sample_rate = 1000` or `reply ok sample_rate = 1000`. eye.h cuts a long text into numbered records of 36 minus the subject's length characters (33 for `cmd`). The player joins a text's records into one row by their number (see "Text numbers" below). `flags` is a sum, as for `device_text`: 1 (`PL_DEV_TEXT_CUT`), the text was longer than 295 bytes and is cut; 2 (`PL_DEV_TEXT_LOSS`), a record of the text is missing: its first, a middle one or its end; 4 (`PL_DEV_TEXT_BEFORE`), one or more texts of the role numbered before this one had not come when it came. The `mark` texts are not written: the `out` row has the code, and the tracker's file has the text |
| CLOCKS | `streams/<role>_clocks.csv`, once a second | `t_s`, `bracket_minus_sdk_s`, `bracket_width_s`, `sdk_spread_s`, `latency_s` (the newest sample's arrival minus its time), `bracket_pairs`, `probes_unanswered` |
| MARK | `events.csv`, `kind` `out` | See [Reference: data](#reference-data) |
| CAL, CAL_TARGET, CAM | Not written | The player starts no calibration and feeds no camera |

Every row has the role in `role`. Its `trial_index` is the trial whose
first onset the record's time is at or after, as for the tracker's events.
The rows come in the order of the records; an `eye_text` row comes at
its text's last record, and its time is the text's.

#### Text numbers

ysp/eye.h numbers each TEXT record: the text's number (the
tracker's count of texts, modulo 256, from 0) and the record's index in
the text (docs/eye.md, "Text numbers"). A full ring refuses
records, and the LOSS record's place in a drain does not say which. The
numbers do.

| Case | What the player writes | Why |
|---|---|---|
| A text's records | Joined by their number, whatever records come between them | The tracker's open, its reader, its connect helper and its close write texts. Two texts can be joining at once: the player keeps up to 8 |
| A record missing | `flags` 2 on the text: its first record has an index above 0, an index skips, or its end does not come before the text 8 numbers on, or the session's end | eye.h ends every text with a shorter record, empty if need be. An `eye_text` row whose end is lost comes later than its records: at the eighth text after it, or at the end |
| A text lost whole | No row. Its number counts in the role's `texts_lost` in `devices_end`, and the text that skipped it gets `flags` 4 | The numbers of one tracker's texts are consecutive from 0, so a skipped number is a text the ring refused |
| A number that comes late | Not counted as lost; the higher text that came first keeps `flags` 4 | A writer takes its number, then pushes its records, so another thread's text can come between. The row was written before the late text came. A skipped number counts as lost when it is 128 numbers behind the newest, or at the end |
| `mark` texts | Joined for their numbers, no row | Their numbers are among the others; without them each mark would count as a lost text |
| Limits | Texts lost after the role's last text are not seen; 128 or more lost in a row count wrong | `device_ring_lost` above 0 says that a loss happened |
| `texts_lost` at the end | Counted again after the trackers' close and the last drain, for every eye and box role in `devices_end` | The end writes `devices_end` before the close, so that a close that fails or is killed keeps it. The close writes texts (the file's copy, the restore list): a text it loses, or a skipped number that comes in its drain, changes the count after `devices_end` was written. |

The connect writes its rows before the first trial: a SAVE for each name
of the rig profile's `restore` option, then a CONNECT for each command of
its `commands` option. The end writes a RESTORE for each saved name, after
the copy of the tracker's file. Example rows from
`tests/player/real_test.py devices` (the fake tracker refuses a command
that starts with `bad`):

```text
kind,role,code,control,text
eye_command,eye,0,2,save
eye_text,eye,,,read sample_rate
eye_text,eye,,,reply 1000
eye_command,eye,-5,5,connect
eye_text,eye,,,cmd bad_setting = 1
eye_text,eye,,,reply error: bad_setting = 1
```

The end goes in this order: the copy of the tracker's file, then
`session.json`'s end fields (`devices_end` with the tracker still open),
then the tracker's close, which writes the restore list back and can take
seconds (up to about 3 s for the connect's helper with no tracker, and
about 500 ms a restore command), then the last rows of `events.csv`. A
process that is stopped during the close, or a write that fails then,
loses only the RESTORE rows and the last state rows. `device_ring_lost`
is written again if the last records overfilled the ring.

An error that stops the session after the data set opened (an early end)
goes in the same order: each recording stops (2 s at most)
and its last samples go to `streams/<role>.csv`, the file is copied,
`devices_end` and `device_ring_lost` are written, the trackers close,
and their last rows go to `events.csv`. Then the data set closes, and
then the display. A failure in these steps does not replace
the error that stopped the session. A process that ends at once (the
panic exit, code 99) writes none of this.

The drain also writes rows that are not the tracker's. An early end with
a tracker role open writes to `events.csv` the rows that the frame loop
had queued when the error came (for example the failed trial's `onset`
rows) and the device records since the last frame: box and VPixx rows,
`out` rows, the tracker's events. An early end with no tracker role open
does not write these rows. So after an error, whether
these rows are in the data set depends on whether the definition has a
tracker role. These rows have the `trial_index` of the trial that ran at
the error, which has no row in `trials.csv`: in `real_test.py
devices_error`, `trials.csv` has trials 0 to 2, and `events.csv` has
rows of trial 3 (an `onset` row, `eye`, `box` and `eye_*` rows).

The time of an early end, for each tracker, in this order: up to 2 s for
the recording to stop (`PL_EYE_RECORD_S`), up to 600 s for the copy of
the tracker's file (`PL_EDF_RECEIVE_S`), up to 1.5 s for the pushes into
the display's input to stop (`PL_GATE_WAIT_NS`), then the tracker's
close (about 3 s for the connect's helper and 500 ms a restore command).
If a push does not end in the 1.5 s, the player writes a line on stderr
and does not close that tracker before the data set: its last rows are
not written. The display's close does not wait for that push again. Then
that tracker closes after the display, and that close has no time limit:
`yeye_close()` waits for the reader thread, which is still in the push.

`session.json` `devices_end` has `commands_failed` for each tracker (the
commands of the last connect that the tracker refused or did not answer
in 500 ms). A failed restore command shows only as an `eye_command` row
`restore` with `code` below 0 in `events.csv`: `commands_failed` counts
the connect's commands only, and the player reads `devices_end` before
the close that sends the restore list. An EyeLink tracker also has `eyelink_mode`: the
`eyelink_current_mode()` bits before the recording stops at the end (4
when the tracker was recording; -1 when it was not running).

The drain reads the records each frame, from a ring of 4,096 records
(`PL_DEV_RING`). A full ring refuses a record and does not block the
tracker's thread. `session.json` `device_ring_lost` counts the records
that the ring refused, from all devices. A value above 0 tells you that
rows are missing.

Each eye tracker role uses two of the data set's 16 streams
(ysp/dataset.h, `YDS_MAX_STREAMS`): `<role>` and `<role>_clocks`. The
player refuses these set-ups at load (`pl_check()` too), with the
stream's name:

- More than 8 eye tracker roles, or fewer when rdk stimuli and version 2
  traces also take streams (each takes one).
- An eye tracker role whose name has 57 to 63 bytes: `<role>_clocks` is
  then longer than a stream's name can be (63 bytes).
- An eye tracker role `<role>` when another stream has the name
  `<role>_clocks`: another eye tracker role, an rdk stimulus or a version
  2 trace. The names are compared without case.

A role that is not an eye tracker role takes no stream, so its name can
be `<role>_clocks`.

## How-to: run a pack on the simulated display

```sh
ysp_player PACK.ysppak --out DIR --sim --seed 7 --field participant=1
```

`--sim` selects the simulated display, the virtual clock, the null audio
device and a scripted participant. The same inputs give byte-identical
data.

A definition in `deg` units or with `"calibration": "required"` needs a
rig profile with a `view` and a calibration: `--rig FILE` (and `--cal FILE`,
or a calibration named in the profile). Test profiles come from
`player_make_rig DIR`.

## How-to: run a version 2 definition with signal roles on a rig

A signal role (experiment_format.md 3.5) takes its adapter from the rig
profile's `signals` block (devices_spec.md 11.2, "The signal block"). The
first adapter is a raw mouse.

1. Give each signal role a signal in the rig profile:
   `rigfile_profile --signal left display_cm 0.0078125 click` (docs/
   device.md, "How-to: set a signal role's adapter"). Display units need
   the profile's `view`, and so does a cursor that a role in `workspace_cm`
   drives. For a mouse that gives `workspace_cm`, the number is its cm per
   count, 2.54 / its counts per inch: `--signal hand workspace_cm 0.00254
   any` at 1,000 counts per inch.
2. Run the player with that profile: `ysp_player PACK --out DIR --rig
   NAME ...`. At load it checks each signal role against its signal: a
   role with no signal (unless `required` is false), a `position2d` role
   without `allow_relative`, and units that do not convert stop the start,
   with the role's name.
3. For each role with `device` `click`, the console asks for a click:
   `player: click the mouse for signal role 'left' (left button)`. Click
   the left button of that role's mouse in the player's window. The first
   trial starts after the last role's click; counts that reach the player
   before that click are not used (a count that comes later is, even if
   it is stamped before the click). A click from a mouse that is bound already, or with device 0
   (injected input, a touchpad on Windows), is refused, and the console
   asks again.
4. A role with `device` `any` takes every mouse's counts and needs no
   click. It must be the only raw mouse signal in the profile.
5. If a bound mouse is removed, the console says so and asks for a click
   at once. The trial in progress gets no input from that role meanwhile;
   no trial starts until the click comes.

The window must have the input focus: on Linux and Windows, reports come
only while the player's window is in front. `session.json` has each
role's adapter and mouse (`signal_roles`), every click and removal with
its time (`signal_bindings`), and the counts the player did not use
(`raw_mice`).

## How-to: read gaze into a gaze role

A role of type `gaze` (experiment_format.md 3.5) reads an eye tracker.
`tests/player/gaze/` is signal_spec.md 15.5's
gaze-contingent window: a window that follows the gaze, hidden while the
track is lost (`signal_lost`), after a fixation on a point.

1. In the definition, list the tracker as a device role with direction
   `in` and its families, and the gaze role:

   ```json
   "devices": { "tracker": { "direction": "in", "family": ["eyelink", "mouse"], "required": true } },
   "roles": { "eye": { "type": "gaze", "units": "display_px" } }
   ```

2. In the rig profile, bind the tracker and give the gaze role an eye
   signal that reads it (docs/device.md, "How-to: read an eye tracker's
   gaze into a gaze role"):

   ```sh
   rigfile_profile --bind tracker mouse mouse:
   rigfile_profile --eye-signal eye tracker both display_px
   ```

3. Run the player with that profile. At load it refuses, with the
   role's name: a signal whose tracker role the definition does not list
   or makes an output, a role of another type, `display_px` for a Pupil
   tracker (its gaze is in scene camera units), units that do not
   convert, and in a real run a tracker other than the mouse emulation
   with no `late_s`. Each refusal comes before any device or the window
   opens.

What the player does:

- It turns on the tracker's `gaze_events` (ysp/eye.h) for a role that a
  gaze role reads. Each sample of a valid eye crosses the input bridge to
  the frame loop's poll; the stream (`streams/<role>.csv`) keeps every
  sample. Gaze samples are not rows of `events.csv`.
- `left` or `right` takes that eye's samples. `both` takes the mean of
  the two eyes of one sample, or the one eye a sample has
  (`session.json`'s `one_eye` counts those).
- The tracker records from its open, before the first frame. Samples
  stamped before the first frame's poll are not fed; `session.json`
  counts them (`before_start`), also while a click binds a raw mouse
  role. Samples after it but before the last binding click are not fed
  and not counted.
- If the input bridge overwrites records after the first frame's poll,
  the session stops, as for a poll with more samples than it holds: a
  gap would read as a lost track. The bridge's count is of every
  producer (gaze, raw mice, keys, boxes), so the stop can come from
  input that is not gaze. Its store holds 4,096 records: a frame of
  about 1 s at 2 kHz binocular gaze alone, about 0.33 s with an 8 kHz
  raw mouse as well.
- `display_px` gaze is the tracker's screen coordinates (the player sets
  them to the display's mode), origin at the top left. The role's display
  units have their origin at the display's center, y down: the player
  takes the center off and converts px to the role's cm or deg through
  the profile's `view`.
- A lost eye sends no samples. `signal_lost` sees the silence (no sample
  for `after_s`). The tracker's PROXIMITY events are counted in
  `session.json` (`track_losses`) and do not reach the graph.
- Before the first sample, the role reads the tracker's (0, 0), the
  display's top left corner. Gate a control on `signal_lost`, or start
  with a fixation, as the example does.

On `--sim`, a samples file row of a gaze role (`t_s,eye,x,y`) is a
tracker sample of the role's eye, in tracker px:

```sh
ysp_player gaze.ysppak --out DIR --sim --rig profile.json --samples gaze.csv --field participant=1
```

With the mouse emulation, a real run needs no tracker: the gaze is the
mouse pointer in the player's window, the middle button held loses the
track (only in a run where a gaze role reads the role).
`tests/player/real_test.py --only gaze` runs the example so.

## How-to: run a version 2 definition on the simulated display

A definition with signal roles (3.4) needs a scripted participant for each
role. Give the player a samples file and a scale per role:

```sh
ysp_player PACK.ysppak --out DIR --sim --seed 3 --field participant=1 \
    --rig RIG/profile.json --samples samples.csv --sim-gain hand=0.25
```

1. Write the samples file as CSV with the header `t_s,role,x,y`. Each row
   is one report of a raw mouse (`x` and `y` are counts) or of a pen (`x`
   and `y` are positions). `t_s` is seconds from the first frame's onset.
   Rows are in time order. An optional fifth column, `arr_s`, is
   when the report reaches the player, at or after `t_s` (tests: one late
   report among on-time ones, as two mice of a `device` `any` role give).
2. Give `--sim-gain ROLE=UNITS` for each relative role
   (`position2d_relative`). The `--sim` adapter integrates the counts at
   that many role units a count. An absolute role multiplies the position
   by its gain (1 by default). A relative role with no gain, and no signal
   in the rig profile, is a bad argument (exit code 2) (the reading F32).
   A role that `--sim-gain` does not name and the rig
   profile's `signals` has takes the profile's adapter: its scale, bounds
   and `late_s`, as a real run does; `device` `click` binds the scripted
   participant with no click.
3. For `display_cm` or `cm` units, or a cursor from a `workspace_cm` role,
   give a rig profile with a `view` (its width in mm). `player_make_rig DIR --view 1024 320` writes one: 1024 px
   over 320 mm.

With no samples file, each role stays at its origin. A definition with no
signal role (states and exits only) needs no samples.

To compare with a C program, the C program must see the same draws and
the same samples:

1. `ysp_player PACK --out DIR --sim ... --test-draws draws.csv` writes every
   leaf's trials and variables, and runs no frame.
2. The C program reads them (`--test-order draws.csv`) and writes the
   samples it fed its own graph (`--test-samples-out samples.csv`).
   `trial_bimanual` also takes `--design-timing`: the definition's 1 s
   inter-trial interval and graph speed.
3. `ysp_player PACK --out DIR2 --sim ... --samples samples.csv` runs the
   definition on those samples.

`tests/player/compare.py` does these steps for `visuomotor` and
`bimanual`. The options are for tests only.

These test options, `--sim` only, make the simulated display's flip
records late: `--test-record-late S` adds S seconds to every record's
onset, and `--test-record-delay N` (0 to 8) hands each record to the player
N frames later. `player_test.py` uses them to check the time columns and
the frame traces against records that are not the plan. A third,
`--test-onset-delay N` (0 to 8), gives the response's collector its onset's
record N frames later, as a real display does; -1 gives it none.
`--test-poll-lead S` puts the poll of a frame's input S seconds (0 to 0.1)
before its onset, as in a real run.

More test options. The first two are for `--sim` only; the others are
for a real run:

- `--sim-hz HZ` sets the simulated display's rate (default 60). The
  period is `1e9 / HZ` ns, rounded to whole ns; 60 gives ysp/screen.h's
  own 16,666,667 ns, so a 60 Hz run is byte-identical to one without the
  option. The five C programs that `compare.py` runs take the same option,
  and `compare.py`, `player_test.py` and the model's harness take `--hz`.
- `--test-sample-late ROLE=S` gives that role's samples to the player S
  seconds after their `t_s`, the time they keep. It is a device whose
  reports come late (a USB transport, an FTDI latency timer). It replaces
  the role's `arr_s` values.
- `--test-live-cap N` (a real run) makes one poll hold N raw mouse
  samples, not 8,192, so a test can fill it: the session stops.
- `--test-eye-mouse-hz N` (a real run) sets the mouse
  emulation's sample rate, 1 to 2000 (default 1000), so a 2 kHz
  tracker's load is measured with no tracker.
- `--test-eye-split S` (a real run) moves each gaze sample's
  stamp S seconds early, as a tracker's clock map does, and holds a
  poll's last right-eye sample to the next poll: a test of `both`'s
  pairing across two polls.
- `--test-stall S` (a real run) makes the frame loop sleep S
  seconds once, at the first trial's tenth frame: a test of the input
  bridge's loss.

## How-to: profile a run

Use a build with the trace ring. The build adds zones to the player and
the examples; the default build has none.

1. Configure and build:

   ```sh
   cmake --preset linux-trace-ring -DYSP_BUILD_PLAYER=ON -DYSP_BUILD_PACK=ON
   cmake --build build/linux-trace-ring --target ysp_player
   ```

   The preset sets `YSP_TRACE_RING=ON`. `YSP_TRACY=ON` (preset
   `linux-tracy`) builds Tracy's client instead, on demand: it sends
   nothing until the Tracy profiler connects. One build has one mode;
   CMake refuses both options together.
2. Run with `--profile` (and `--measure` for the largest frame):

   ```sh
   ysp_player PACK --out DIR --sim ... --profile --measure
   ```

   The player writes `DIR/profile.csv`: `frame,zone,t_ns,dur_ns,value`, one
   row a zone. A build with no trace ring refuses `--profile` (exit code 2).

   Under `--sim`, `--measure` keeps the in-place writes out of the frame
   work and the trial start, and prints their largest frame separately: a
   real run queues each write to its writer thread, and `--sim` does the
   write on the frame thread. On ext4 one such write blocked for 17 ms
   ([The 17 ms frame](#the-17-ms-frame)).
3. Summarize it:

   ```sh
   uv run --no-project python tools/profile_summary.py DIR/profile.csv
   ```

   The tool prints, per zone, the count, median, p99 and largest time in
   us. Then it prints the zones in the largest frame (`pl.frame`) and in
   the largest trial start (`pl.trial_start`), with their totals and
   shares. A zone's time includes the zones in it.

The zones:

| Zone | What it times |
|---|---|
| `pl.frame` | `pl_frame()`, all the frame's work |
| `pl.devices_drain`, `pl.flip_records` | The device records; the flip records (`value`: the records) |
| `pl.trial_start` | The trial's start. In it: `pl.leaf_open` (a leaf opens), `pl.trial_next` (the trial's draws), `pl.stim_begin`, `pl.timeline_reset`, `pl.build_ops` (version 1's lowering) or `pl.v2_trial_start` (with `pl.v2_params` and `pl.v2_enter`, the first state's lowering) |
| `pl.feed_screen` | `yrsp_feed_screen()` (a real run) |
| `pl.v2_input`, `sig.samples` | Version 2: the samples to the graphs |
| `pl.update_frame`, `pl.evaluate`, `pl.landing` | `yrsp_update_frame()`, `ytl_evaluate()` (`value`: the events), what landed |
| `pl.v2_frame`, `sig.frame`, `pl.v2_frame_rows` | Version 2: hits and exits; `ysig_frame()` (`value`: the nodes); the frame traces |
| `pl.trial_end` | The trial's end. In it: `pl.v2_trial_end`, `pl.row_fill`, `pl.v2_trial_rows` (the sample traces), `pl.trial_update` |
| `pl.rule_window`, `pl.apply`, `pl.draw` | The rule's window; the channels to the stimuli; the draw |
| `pl.write_inplace` | `--sim` only: one write to the data set (a real run gives it to the writer) |

ysp/screen.h and ysp/gfx.h add their own zones (`yscr.*`, `ygfx.*`).
ysp/sig.h has none: it does not include ysp/rt.h. The player's `sig.*`
zones time its calls.

`--profile` writes the file on the frame thread after each frame, outside
`pl.frame`. On a real rig, the write can make the next frame late. It is
a debug option: do not use it for a timing run.

## How-to: choose the participant

`--participant SPEC` gives the scripted participant of `--sim`. It is
outside the definition, so the definition does not change for a real run.
A real run refuses `--participant` and `--rt` (exit code 2).

| SPEC | Effect |
|---|---|
| `correct` (default) | Presses `key_answer` on every trial, `--rt` seconds (default 0.3) after the `from` stimulus's flip |
| `silent` | Never presses |
| `p=0.8` | Presses `key_answer` with that probability, else the next choice (drawn from a stream of the session seed) |
| `script:FILE` | A CSV of `trial_index,response,rt_s,hold_s` (a response name or an empty field). A trial with no row is silent; a file with only the header makes every trial silent. Several presses a trial (to test `max_responses` above 1): consecutive rows with one trial index, in time order, each `rt_s` from the same `from` onset and at least the row before's `rt_s` + `hold_s`, compared in ns after rounding each value (a key's press follows its release); the player refuses an overlap by name. An empty `response` is a silent trial and that trial's only row |

When the `from` of a response with no `duration_s` loses to a later step,
the presses count from the frame where its `on` landed. If a later step
shows it, they start again from that onset.

## Reference: data

The data set is format 2.10. Columns not fixed by the format:
`first_in_block`, `index` (the leaf's trial number; `trial_index` is the
session's, since it joins `frames.csv` and `events.csv`), and `time_elapsed_s`
(the end frame's onset minus the session's first frame's onset).
`rsp_flags` is the result's `YRSP_R_*` flags (bits 0 to 14, ysp/response.h)
and the player's own in the bits the header leaves to its caller (15 to
31): 0x8000 (`PL_RSP_AFTER_LIVE`), `after` was built from another result
than the row's.

`session.json` also has `node_seeds` (each leaf run's path, iteration and
seed, for the first 65,536 leaf runs) and `node_seeds_unlogged` (the leaf
runs after those), `devices` (each role and what it is bound to; `sim` in `--sim`), the
audio describe line and every header's version.

A real run's data set has the same files and columns as `--sim`'s. These
differ:

| Item | Real run | `--sim` |
|---|---|---|
| `events.csv` `onset`, `offset` and `set` rows | One for each step that lands, also for one that lost to a later step and changed nothing on the screen: what a stimulus showed is in its onset and frame-count columns of `trials.csv`. The timeline's landing: `t_s` the planned onset of the landing frame, `residual_s` the landing's residual. Not the flip record: the measured onset of a stimulus is its `<name>_onset_s` in `trials.csv`, and `rt_s` counts from that (`onset_src` 1). Under GLX_OML the flip record's onset is a whole microsecond and the landing is the vsync model's, so the two differ by about 1 us on the Linux desktop (`real_test.py devices_resp`: -0.84 to +1.16 us) | The same rows |
| `events.csv` `sound` rows | One row for each sound that played, from the device's record (ysp/audio.h's `yau_onset`): `t_s` its onset, `planned_s` the time its step was due, `residual_s` `t_s` minus `planned_s`, `tier`, and `flags` the `YAU_ONSET_*` bits known at the onset (2: late), so an underrun or a clip later in the sound is not in them. Two onsets of one sound at one time are one play, unless the second comes after the first's row is written (a state that a hold or late input starts in the past): it then plays again, late. An empty `t_s`: the session ended before the record came. `flags` 8 with no `onset` row: the sound had started when its step was taken away, and was cut off. The step's landing is the `onset` row. A sound at the start of a state cannot be queued ahead of its time, so on a real device it is late by the device's queue | The null device on the virtual clock |
| `events.csv` `out` rows | From the device's own record of each write (`YDEV_REC_OUT`): `t_s` the write's start, `end_s` its end, `deadline_s` the flip's onset (a code at a flip: its vblank plus the display's onset offset), or the press (a response's code), `flags` the `YDEV_OUT_*` bits. One row a code: a pulse's trailing edge is in the device's log only. A VPixx device's row: `t_s` and `end_s` the device's time of the edge (its marker, mapped to ysp_rt; at the sync for a code at a flip, so `t_s` minus `deadline_s` is about minus the display's onset offset), `ticks` the device's ns, `flags` with 0x2000 (`PL_OUT_MARKED`); a row whose marker did not come within 0.1 s (`PL_MARK_WAIT_NS`; ysp/dpx.h's `marks_lost`) keeps the write's times and has no 0x2000. An eye tracker's row: from its mark's record, `t_s` the send's start, `end_s` its end, `flags` 0x20 for a code at a flip and 0x8 for a send the library refused | The deadline as the write's time, flags 1 for a response's code |
| `events.csv` rows with `kind` `eye_state`, `eye_gap`, `eye_ident`, `eye_record`, `eye_command`, `eye_file`, `eye_data_gap`, `eye_drop`, `eye_text` | An eye tracker's log ([The tracker's log](#the-trackers-log)) | None |
| `events.csv` rows with `kind` `device_text` | A box role's text records (ysp/device.h): `role`, `port`, `key`, `ident`, `pin`, `refused` and `xid mode`, each joined into one row; `flags` 1 a cut text, 2 a text with a record missing ([Which device a role used](#which-device-a-role-used)) | None |
| `streams/<role>_clocks.csv` | A role that lists an eye family: the tracker's CLOCKS records, once a second ([The tracker's log](#the-trackers-log)) | The same header, no rows |
| `events.csv` `box` and `eye` rows | An eye tracker's events (`eye`) and a VPixx device's DIN changes (`box`), with the role, from the time the device opens to its close; `trial_index` the trial whose first onset the event is at or after, else empty. A box's events other than the response are not written | None |
| `streams/<role>.csv` | A role that lists an eye family: every sample, `t_s` (ysp_rt), `dev_s` (the tracker's clock), `x_left`, `y_left`, `x_right`, `y_right` (the role's units), `pupil_left`, `pupil_right`, `q_left`, `q_right`, `ppd_x`, `ppd_y`, `seq`, `flags` and `unc_us` (ysp/eye.h's `yeye_sample`); empty cells for an eye with no data | The same header, no rows |
| `session.json` `devices_end` | One object per box role (`role`, `texts_lost`, see [Which device a role used](#which-device-a-role-used)) and per open eye tracker or VPixx device: `state`, `opens`, `events`; an eye tracker's `rate_hz`, `samples`, `rows` (in the stream), `dropped`, `link_gaps`, `marks`, `marks_failed`, `record_restarts`, `commands_failed`, `texts_lost` (its texts whose records were all lost, see [Text numbers](#text-numbers)), and for EyeLink `eyelink_mode`; a VPixx device's `outs`, `outs_failed`, `marks_lost`. An EyeLink role with a file: `edf`, with `host_file` (the name on the Host PC), `complete` (`false` when a lost link closed the file), and `file` (`<role>.edf`), `bytes`, `sha256` after a copy, or `error` after a failed copy. Also written by an early end (an error) with a tracker open, and with no tracker open but a box or VPixx device; an early end after the normal end wrote it keeps it | Not written |
| `<role>.edf` | An EyeLink role's data file, copied from the Host PC at the end (How-to: use an eye tracker or a VPixx device, "The tracker's file"). None when the rig profile has `"edf": false` or the copy failed | None |
| `<role>_lag_max_s` | The largest write start minus deadline of the trial's codes (a VPixx role's: the edge's device time minus deadline): exactly the largest `t_s` minus `deadline_s` of its `out` rows in `events.csv` | 0 |
| `<role>_n` | The codes the trial asked for, its rule's fires included | The codes asked for |
| `<role>_failed` | The codes whose write failed, and the codes whose device record never came (a trigger whose flip was not shown, a full ring) | The codes the screen refused |
| When the row is written | When its last frame's flip record and every one of its codes' device records are in, on every output channel, or 0.5 s (`PL_OUT_WAIT_NS`, 30 frames at 60 Hz) after its last frame, with the codes still owed counted in `_failed`. A record that comes after that has `flags` 0x4000 (`PL_OUT_AFTER_ROW`) in `events.csv`: its row counted it failed. At the session's end the player shows 133 ms more frames (`PL_END_DRAIN_NS`, 8 at 60 Hz), and up to 0.5 s plus 33 ms (`PL_RECORD_LAG_NS`: the record that passes a row's bound comes up to 2 frames at 60 Hz after its flip; 32 frames at 60 Hz) while a row still waits for a code's record. Each time is a whole number of frames of the display, rounded up | When its last frame's flip record is in; 133 ms of frames at the end |
| `session.json` `devices` | `bound` (a family, `keyboard` or `none`), `key`, `port`, `ident`, `port_key`, `serial_number`, `location` and `pin` (a box role: [Which device a role used](#which-device-a-role-used)), `tier` (every bound role; an output's is 0, UNKNOWN), `min_tier` and `below_tier` where they apply, and `rule` (the output a device role's rule writes to). An eye tracker: `backend`, `lib`, `lib_path`, `rate_hz` (when known at the open), `units`, `pupil_unit`, `scene_w` and `scene_h` (scene units), `stream`; an EyeLink role: `edf_host_file`, or `edf_off` `true` when the rig profile turns the file off. A VPixx device: `video_period_s`, `pulse_s` | `bound` only (`sim` or the rig's family) |
| `session.json` `display_onset_offset_s`, `display_onset_offset_check` | `display_onset_offset_s` the rig profile's `display.onset_offset_s`, 0 without a profile or without its `display`. `display_onset_offset_check` the check of the photodiode run behind it (`none`, `ok`, `missing`, `changed`, `differs` or `not run`: ysp/rigfile.h's `yrig_check_name()`), when the profile has a `display`. See "The display's onset offset" below | The same fields when `--rig` names a profile; none without one |
| `session.json` `device_ring_lost` | The device records that the player's ring refused, from all devices. 0 tells you that every record reached its row | Not written |
| `session.json` `display` | The display the window is on: `name`, `bounds` (`[x, y, w, h]`, desktop pixels), `primary`, `x_display` (X11: the X display and screen, `":0.1"`), and `from_rig` (`true` when the rig profile's `monitor` chose it) | Not written |
| `session.json` `audio_device` | A pack with sounds: the device opened, `name` and `id` (the id `desc.device` takes, ysp/audio.h), and `from_rig` (`true` when the profile's `audio.device` chose it). The `audio` line also names both | `name` `virtual null`, `id` empty, `from_rig` `false` |
| `session.json` | `rig_profile` (the file, or `null`), `allow_below_tier`, `gfx` (the program cache's hits), `view_distance_mm` and `view_width_mm` (deg units), `start_utc` (the time), `aborted` after Shift+Esc | `start_utc` fixed |
| `frames.csv` phase columns | The CPU costs | Empty: they would differ between two runs |
| `panic.json` | After a panic only | Never |

### The display and the sound device

A rig with an operator monitor, or a sound interface beside the
desktop's codec, can run on the wrong one if the player opens the
primary display and AUTO's default sound device. The rig profile names
both, and the data names the ones used by a name that holds on the next
run.

| Rig profile (ysp/rigfile.h) | What the player does |
|---|---|
| `"monitor": {"name": ..., "bounds": [x, y, w, h]}` (either or both) | `yscr_find_display()` gives the one display with every field given, and the screen opens on it. No display, or more than one, stops the start with the displays listed, before the data set folder exists. Each X screen's displays start at 0,0, so bounds alone, or two monitors of one model, can match one display on each X screen; on X11 the one on DISPLAY's X screen is taken (screen.h's NAMING A DISPLAY). Two monitors of one model at one set of bounds on two X screens are the same to a profile: DISPLAY chooses, and `session.json` `display.x_display` says which ran |
| `"audio": {"device": ...}` | The device's id (ALSA `:card,device`, a PulseAudio sink, a WASAPI endpoint id, a CoreAudio UID) or a part of its name that one device has, as `desc.device` takes it. A device that does not open stops the start, naming the profile's field |

`--sim` uses neither. Set them with `rigfile_profile --monitor NAME
[X,Y,W,H]` and `--audio DEVICE` (examples/rigfile/profile.c); the
display list is in `yscr_find_display()`'s refusal, the sound devices in
`yau_list_devices()`.

On X11 (GLX_OML), the player opens DISPLAY's X screen. A monitor on
another X screen is refused, and the message names the X display to
use: run the player with `DISPLAY` set to it. Measured on the Linux
desktop (two X screens, one monitor each): a profile that
names screen 1's monitor was refused from `:0.0` before the data set
folder existed, and ran on that monitor with `DISPLAY=:0.1`.

### Which device a role used

A rig profile's key can match more than one board (`serial:16C0:0483::`
matches every Teensy), and the OS name of a port (`/dev/ttyACM0`,
`COM5`) can change after a replug. The key and the OS name do not say
which board ran. ysp/device.h names the port that opened and pins the
board at the first RUNNING (docs/device.md, "Which port"), and numbers
each text's records. The player writes both, and joins the records by their
numbers.

| Item | Contents |
|---|---|
| `session.json` `devices`, a box role | `port` (the OS name), `ident` (what the device said it is), `port_key` (the port's full key, `ydev_port_key()`), `serial_number`, `location` (the USB bus position) and `pin` (the identity that every later open must match: `serial:<vid>:<pid>:<serial>:` when that serial number names one listed port, else the full key). Each is `""` when the port has no USB identity: a port opened by its `port:` name that the OS does not list (a pseudo-terminal), or a parallel port. In `port`, `ident`, `serial_number` and `location`, a `%`, a control byte and a byte above 0x7E are written as `%XX`, as the key writes them: a serial number is the USB descriptor's bytes, and JSON takes only UTF-8. So the fields are always there, and `port` agrees with `port_key`. The `device_text` rows keep the device's bytes as they are: a `port` row with a byte above 0x7E differs from the `port` field |
| `events.csv` `device_text` | One row a text record: `role` the role, `t_s` the time of the text's first record, `trial_index` the trial whose first onset it is at or after (else empty), `text` the record's word and its text, for example `key serial:16C0:0483:12345:1-1.4:1.0` or `refused the key matches 2 listed ports, ...`. `flags` is a sum: 1 (`PL_DEV_TEXT_CUT`), the text was longer than 295 bytes and is cut; 2 (`PL_DEV_TEXT_LOSS`), a record of the text is missing: its first, a middle one or its end; 4 (`PL_DEV_TEXT_BEFORE`), one or more whole texts of the role before this one are missing, and this text is whole unless 2 is set too (see the row "A ring loss" in [Decisions: which device a role used](#decisions-which-device-a-role-used)) |
| `session.json` `devices_end`, a box role | `role` and `texts_lost`: the role's texts whose records were all lost, from the skipped text numbers. Texts lost after the role's last text are not counted |

Example `session.json` row (an illustration: a TriggerBox with a USB
serial number; the values are not from a run):

```json
{"bound": "triggerbox", "direction": "out", "ident": "",
 "key": "serial:16C0:0483::", "location": "1-1.4:1.0",
 "pin": "serial:16C0:0483:12345:", "port": "/dev/ttyACM0",
 "port_key": "serial:16C0:0483:12345:1-1.4:1.0", "role": "trig",
 "serial_number": "12345", "tier": 0}
```

The `events.csv` rows of the same role, before the first trial (the
columns between `role` and `flags` are empty, shown as `...`; times
illustrative):

```csv
t_s,trial_index,kind,role,...,flags,ticks,text
12.500100000,,device_text,trig,...,0,,role trig
12.500900000,,device_text,trig,...,0,,port /dev/ttyACM0
12.500910000,,device_text,trig,...,0,,key serial:16C0:0483:12345:1-1.4:1.0
12.500920000,,device_text,trig,...,0,,pin serial:16C0:0483:12345:
```

A TriggerBox on a pseudo-terminal (`real_test.py oddball`, key
`port:/dev/pts/5`) has `role trig` and `port /dev/pts/5` rows only, and
`port_key`, `serial_number`, `location` and `pin` are `""`.

### The display's onset offset

The rig profile's `display.onset_offset_s` is the time from the vblank
to the light, from a photodiode run (docs/device.md, "How-to: set the
display's onset offset from a photodiode run"). The player gives it to
the screen (`yscr_desc.onset_offset_ns`), in a real run and in `--sim`
with `--rig`. Every onset that the screen gives then includes it:

- `frames.csv`: `target_s`, `planned_s` and `onset_s`.
- `events.csv`: `t_s` of the `onset`, `offset` and `set` rows, and
  `deadline_s` of a code at a flip.
- `trials.csv`: each `<stimulus>_onset_s` and `<stimulus>_offset_s`.

In a real run the participant's input does not move: a key, a button or
a gaze sample has the time that its device gives. So the times that
count from an onset count from the light, not from the vblank:

| Value | Change with an offset x |
|---|---|
| `rt_s` (version 1 and 2) | x less: the press minus the light, not minus the vblank |
| A version 2 `time` column of a hit that the input sets (for example a `stay_s` from the first gaze sample in a region) | x less |
| The response window, `minimum_valid_rt_s` and `duration_s` | They start at the light. A press in the x before the light is before the window |
| Version 2 controls armed at the trial's start, and a signal choice's window | They arm at the light |
| `exit_lag_max_s` and `session.json` `exit_lag` (version 2) | x more: an exit's lag is its frame's onset minus the exit's time |
| A VPixx role's `<role>_lag_max_s`, and `t_s` minus `deadline_s` of its `out` rows | About minus x: the DOUT edge comes at the sync, the deadline at the light |

Do not compare these values between data sets with different offsets, or
unless you add or subtract the offset. `--sim` moves its scripted
presses and its `--samples` with the onsets (they count from an onset),
so in `--sim` these values do not change; a real run's do
([Onset offset runs](#onset-offset-runs)).

Trigger timing by device type. Analyses that mix devices must take the
difference into account:

| Device | A code at a flip |
|---|---|
| A box (ysp/device.h: TriggerBox, XID, parallel port, LINE board) | Written at the flip's onset, so at the light |
| A VPixx device (DOUT) | Latched at the device's vertical sync, so its edge is the offset before the light. The player takes the offset out of the write's time |
| An EyeLink tracker (a mark) | The flip's onset, so the light, as the mark's time |

A response's code is not at a flip, and the offset does not change it.

`session.json` `display_onset_offset_s` gives the offset of the run.
Without a profile, or with a profile that has no `display`, the offset is
0.

Not done in the data set, and why: `clock.csv` is empty (no device clock
fit is logged, in either mode); a box's (ysp/device.h) input events
other than the response are not in `events.csv` (as in `--sim`); an eye
tracker's and a VPixx device's are. An error that stops the session
also writes the trackers' last records (RESTORE and the
last state changes) before the data set closes ("The tracker's log").

### Version 2 data

A version 2 definition adds these to the data set (3.15):

| Item | Content |
|---|---|
| `events.csv` rows with `kind` `state` | One row a state visit: `text` the state, `frame` and `t_s` its entry frame and that frame's onset (the flip record's), `planned_s`, `residual_s`, `end_s` the visit's end (before `t_s` when the visit ends before its entry frame shows: an `over` row, a response's end ns before the frame), `code` the exit's index (-1 the steps ended, -2 `over` after `max_visits`; reading F20). An events template has none (F27) |
| `streams/<trace>.csv` | A sample trace: `trial_index`, `t_s`, a column a lane (`<item>_x`, `<item>_y`), `tier`, `device`; the rows of the trace's window only. A frame trace (`rate: frame`): `trial_index`, `frame`, `planned_s`, `t_s` (the flip record's onset), a column a lane, and `flags`, bits: 1 when `t_s` is empty (the record did not come within 0.5 s, `PL_OUT_WAIT_NS`, 30 frames at 60 Hz; or it came with no onset; or the session ended first), 2 when the next trial's start came before the record (the values are read at `planned_s`). So 0, 1, 2 or 3. F29 |
| `trials.csv` | The template's `columns` (`signal`, `hit`, `time`, `when` forms), a flag a column (0 or 1), `rsp_role` for a signal response, the five columns of a walk (`W_x`, `W_y`, `W_from_x`, `W_from_y`, `W_deg`) and a uniform's column |
| `session.json` | See below |

The `session.json` fields that depend on the format version:

| Field | Version 1 | Version 2 |
|---|---|---|
| `format_version` | 1 | 2 |
| `headers.sig` | Not written | ysp/sig.h's version |
| `signal_roles` | Not written | One object a signal role: `name`, `adapter` (`sim raw mouse` or `sim positions`), `device` (`--samples` or `none`), `type`, `units`, `per_count` (the `--sim-gain`), `calibration_sha256` (empty) |
| `display_units_per_cm` | Not written | Only with a cursor that a `workspace_cm` role drives: k of experiment_format.md 3.4, the display units per cm of the hand, from the profile's `view`. A cursor's value is `about` + T(`gain` x k x (in - `about` / k)). The gain is in the trial's row: its variable, or the `by` of its lookup |
| `recenter_skipped` | Not written | The `recenter` steps that a graph did not apply (D40) |
| `sig_arms` | Not written | ysp/sig.h's counts of arms in the past, summed over the session's graphs: `caught_up` (run again, exact), `past_off`, `past_far`, `past_full` (fell back to the newest value: inexact), `hits_superseded`, `hits_retracted`, `rows_stale`, `derived_stale`, `past_pinned` (a fallback), `ahead_cancelled` (waiting arms a disarm or a barrier cancelled), `late_input` (input calls with a time before an arm that the player made with the graph's input at or past its time, any footprint: sig.h's reference order puts them after that arm), `unverified` (arms outside the shapes whose result sig.h verifies: docs/sig.md, "Exactness") (docs/sig.md, "An arm in the past: the semantics"). A run stops at a retracted hit, a stale row or event, any fallback (`past_off`, `past_far`, `past_full`, `past_pinned`), or an unverified arm, so those are 0 in a finished session |
| `signal_bindings` | Not written | A real run with signal roles: one object a click that bound a mouse or a removal, in order: `role`, `event` (`click` or `removed`), `mouse` (SDL's id), `name` (the mouse's name), `t_s` (from the session's first frame) |
| `signal_roles`, a gaze role | Not written | `adapter` `eye`, `device` the tracker's role, `eye`, `center_px` (the display's center in tracker px; `null` in `device` units), `adapter_units`, `factor`, `per_count` and `bounds` `null`, `late_s` and `late_s_from`; a real run adds `samples` (fed to the graphs), `late_seen_s`, `track_losses` (the tracker's PROXIMITY 0 events of the role's eyes from the session's start, the first frame's poll or the last binding click; `both` counts each eye), `one_eye` (`both`: samples fed with one eye) and `before_start` (samples stamped before the first frame's poll, not fed) |
| `input_bridge` | A real run | The screen's input bridge: `stored`, `overwritten`, `refused`, `lost` (ysp/screen.h's `yscr_get_input_stats()`, of every producer), and `overwritten_before_start` (records lost before the first frame's poll, taken at its start, while the session started). A 2 kHz binocular tracker puts 4,000 records a second through it. With a gaze role, `overwritten` above `overwritten_before_start` stops the session |
| `raw_mice` | Not written | A real run with signal roles: the raw mouse reports that no role used. `other_mice` (a mouse that no role has), `device0` (no device: injected input), `absolute` (positions: a tablet, a virtual machine), `wheel` (scroll reports; no adapter reads the wheel), `refused_clicks`, `samples_lost` (a role's samples over the poll's buffer of 8,192; the session stops at the first, so 0 in a session that ends), `inputs_lost` (other inputs over the collectors' buffer of 1,024) |

A state row's `end_s` can be before its `t_s`: `t_s` is the entry frame's
flip onset, `end_s` the visit's end in time. A visit that ends before its
first frame shows (an `over` row ends at its entry; a response's end a
few ns before the next frame) has the earlier `end_s`. The two come from
two clocks, not from one time rounded two ways: frame onsets step by the
period in whole ns (16,666,667 ns at 60 Hz), and an `after_s` or a press
counts from an onset in exact ns.

## Reference: pl_check()

`pl_check()` runs the player's load on a definition and a pack, and keeps
all its results in memory. It is for the designer, which checks the
definition on each change with the player's own loader
([designer.md](designer.md), "Architecture"). It is in the player library
(`ysp_player_lib`; declared in `player/player.h`, built in
`player/lower.c`).

```c
int  pl_check(pl_player* p, const pl_check_desc* d, pl_check_result* r);
void pl_close(pl_player* p);
int  pl_check_nominal_cal(ycol_cal* out);   /* the stand-in calibration */
```

Call `pl_close(p)` after you read `r`, and before the next `pl_check()` on
the same `p`. Every pointer in `r` points into `p`. `pl_player` is large
(1.6 MB with GCC 12 on x86-64 Linux): give it static or heap storage.

### Inputs

| Field of `pl_check_desc` | Meaning |
|---|---|
| `pack` | A `ypak_desc`: the pack in memory (`data`, `size`, 8-byte aligned) or a range reader (`reader`, `reader_ctx`). With a reader, the player reads each entry that it uses whole through a `ypak_cursor`, which verifies each chunk by `pack.verify`. A `path` also works; the player maps the file read-only. |
| `def_text`, `def_len` | The definition's bytes. `NULL`: the pack's experiment entry. The tables, textures, fonts and other entries come from the pack. |
| `seed` | The session seed (D8). The same inputs give the same result. |
| `cal` | The stand-in for a required calibration. `NULL`: `pl_check()` makes `pl_check_nominal_cal()`'s on each call, which is most of the time of a check that needs one ([pl_check()'s time](#pl_checks-time)). Make it once with `pl_check_nominal_cal()` and give it here. |

### The result

`pl_check()` returns `r->status`:

| Status | Tier | Meaning |
|---|---|---|
| `PL_CHECK_DEFINITION` | 1 | `yexp_load()` refused the definition. `r->report` holds its diagnostics, errors and warnings, each with a line and a column (`YEXP_MAX_DIAGS`, 32, are kept; `n_errors` counts all). |
| `PL_CHECK_REFUSED` | 2 | The player refused the definition after `yexp_load()` accepted it, or the pack did not open. `r->message` is the refusal, the same text the command line prints. The check stops at the first refusal, as the command line does. |
| `PL_CHECK_OK` | | The definition loads and lowers. |

`r->object` and `r->object_name` give the object that a tier 2 refusal names, when the player knows it:

| `r->object` | `r->object_name` | Refusals that give it |
|---|---|---|
| `PL_OBJ_NODE` | the node's path | a leaf's rules and variables (`pl_leaf_prepare()`), the node checks (`pl_check_nodes()`: a name in both `vars` and `data`, an `if` field that is not 0 or 1), `@participant` with a text field |
| `PL_OBJ_STIMULUS` | its name | a stimulus's lowering (`pl_stim_make()`: rdk, text, sound, image, the kinds the player does not lower), its static keys, its textures, a channel of one of its properties, an rdk's stream |
| `PL_OBJ_TEMPLATE` | its name | the response's collector (`pl_tmpl_open()`), a choice that is not a button of a role that a rig can bind to a device, a response trigger's rule on such a role (`pl_rule_make()`), a version 2 template's graph, controls, forms and exits (`pl_v2_load()`), a trace's stream, the steps' `if` fields |
| `PL_OBJ_METHOD` | its name | a method's open (`pl_method_open()`) |
| `PL_OBJ_SIGNAL_ROLE` | its name | a signal role's adapter (`v2_rig_signals()`) |
| `PL_OBJ_FIELD` | its name | a session field's value (`pl_fields_init()`) |
| `PL_OBJ_NONE` | `NULL` | every other refusal: the pack, the format version, the timeline's size, the data set's columns, and refusals inside `yexp_load()`'s host checks (those are tier 1) |

The object comes from the step of the load that is running when the
refusal happens, not from the message text.

`r->needs` (tier 3) lists what a real run asks of the rig or the session.
The check does not refuse them. It continues with a stand-in for each,
and lists each in the order the load meets it. After a tier 2 refusal,
the list holds the needs met before the refusal; after a tier 1 refusal it
is empty.

| Need | `name`, `value` | What a real run asks | The check's stand-in |
|---|---|---|---|
| `PL_NEED_FIELD` | the field; 1 text, 0 integer | a required session field, `--field NAME=VALUE` | the integer 1, or the text `x` |
| `PL_NEED_CALIBRATION` | | `display.calibration` `"required"`: `--rig` with a calibration, or `--cal FILE` | the nominal calibration of `player_make_rig`: sRGB primaries, D65 white at 100 cd/m2, gamma 2.2 |
| `PL_NEED_VIEW` | 1 deg, 2 cm; or the signal role; 3 | `display.units` `deg` or `cm`, or (3) `px` with a cursor that the named role, in `workspace_cm`, drives: a rig profile with a view | the view of `player_make_rig`: 570 mm away, 1920 px over 518.4 mm |
| `PL_NEED_DISPLAY_TIER` | the tier | `display.min_tier`: a display that gives that tier | not checked, as in `--sim` |
| `PL_NEED_DEVICE` | the role; its direction (0 in, 1 out, 2 both) | a required role that the keyboard cannot take (an output, or an input that does not list `keyboard`): a device in the rig profile | no device, as in `--sim`: an input role is the scripted participant, an output role the in-process sink |
| `PL_NEED_ROLE_TIER` | the role; the tier | a role's `min_tier`: a checked loopback in the rig profile, or `--allow-below-tier` | not checked. `--sim` prints a line to stderr here; `pl_check()` prints nothing |
| `PL_NEED_SIGNAL` | the signal role; 1 when required | a signal role's adapter in the rig profile's `signals` | the `--sim` adapter |
| `PL_NEED_SIM_GAIN` | the signal role | a relative signal role: `--sim` needs `--sim-gain` or the rig's signal | gain 1: one role unit a count |

These stand-ins apply always, with no need listed:

- The display: none. ysp/gfx.h opens on its null backend at the simulated
  display's size, 800 x 600 px, and at 60 Hz. The null backend makes every
  texture, buffer, glyph set and program, and uploads and draws nothing.
  A texture is still decoded, and a glyph run's curve set is still read.
  The gfx gets no calibration: it draws nothing, and its check of the
  stand-in (`ycol_cal_check()`) cost 20 to 33 ms of afc2's check
  ([Decisions: pl_check()](#decisions-pl_check)). The player's own color context (a Michelson contrast) still
  gets the stand-in.
- The audio device: a device that opens at the pack's format and never
  starts a thread. A sound's audio entry is still loaded.
- The roles: unbound, as in `--sim`. A role whose first family is
  `keyboard` takes key choices; any other role takes box buttons.
- No rig profile. The loader's role and signal role checks against a rig
  do not run (`r->report->skipped` says so).

### What it does not do

- It writes no file and makes no folder. It reads no file other than the
  pack's path when you give one. It does not read `/dev/urandom`.
- It opens no device, window, GL context, audio device or data set, and
  starts no thread. `test_player_check` counts the process's threads
  during a check with a sound stimulus: one.
- It does not change the clock. It does not call `yrt_virtual_begin()`
  and needs no virtual clock. `--sim` runs on the virtual clock (from
  `main.c`, before the load) so that two runs give the same bytes. In the
  load, two parts use the clock: the simulated display, whose vblank grid
  runs on ysp/rt.h's clock, and the null audio device (on the virtual
  clock ysp/audio.h's own virtual device; on the real clock miniaudio's
  null device, a real-time thread). The check opens neither, so it runs
  on either clock. The same check on the real clock and on the virtual
  clock gives the same result (`test_player_check`).
- It writes nothing to stdout or stderr.
- These checks of a real run do not run, because each needs the rig or
  the session: a device's open, the display's flips and their tier in
  the lead-in frames (listed as `PL_NEED_DISPLAY_TIER`), the real GL
  context and audio device, a rig profile's bindings and signals, and
  the files of the arguments (`--rig`, `--cal`, `--samples`, the output
  folder). The checks of a trial's values, which depend on the draws and
  on the responses, run in the trials only.
  [Refusals the check does not reach](#refusals-the-check-does-not-reach)
  lists them.

The check also runs these checks of a real run, which need
the definition only:

- The response rules (`pl_rules_check()`). A real run checks them for each
  input role that the rig binds to a device. The check has no rig, so it
  checks each input role that a rig can bind: a role that lists a family
  other than `keyboard`. The host's `role()` refuses a binding to a family
  that the role does not list, and a rig never binds the keyboard. A role
  that lists `keyboard` and `xid` is checked, although a run with no rig
  takes the keyboard for it: the definition says that a device can take
  it.
- A choice must be one of the role's buttons when a device takes the
  role (`pl_tmpl_open()`). `--sim` takes keys for a role whose first family
  is `keyboard`, so it does not check this. The check looks up the choice
  in the buttons of each role that a rig can bind, through the lookup
  that `pl_tmpl_open()` and `pl_rule_make()` share (`pl_button_of()`). A
  role that lists only `keyboard` is not checked.
- The data set's streams: each rdk's stream and each trace's stream, their
  names (a name, unique in more than case, at most `YDS_MAX_STREAMS`) and
  their columns. ysp/dataset.h's `yds_stream_check()` runs the
  checks of `yds_stream()` with no data set; `yds_stream()` runs the same
  function. One function, `pl_stream()`, makes every stream: through
  `yds_stream()` in a run, through `yds_stream_check()` in the check. The
  rdk is the object of its stream's refusal, the template of a trace's.
  The `trials.csv` columns are checked through a writer that discards
  the bytes.
- The display's tier in the lead-in frames is not checked: the refusal
  depends on the display alone. The check lists `PL_NEED_DISPLAY_TIER`.

A refusal's message is the one that the command line prints in a real
run. The one exception is a refusal of the `trials.csv` columns: its
message names no folder.

Two calls must not run at the same time in one process. The loader's
host checks use static scratch (`h_rules()` and `h_check_ops()` in
`player/host.c`).

A definition whose `participant` session field is a string loads, and a
node whose rules use `@participant` is refused by name.
`pl_fields_init()` reads the definition's leaves, because
`pl_leaves_collect()` has not set `p->leaves[i].node` when it runs.

### Refusals the check does not reach

The designer's only check of a definition is `pl_check()`
([designer.md](designer.md), "Architecture"), so a refusal that a real
run gives and the check does not is a refusal that the designer does not
show. The list comes from a static call graph of the player's sources
(GCC's `-fcallgraph-info`, with the host's checks and the texture
callback added as edges), each `pl_fail()` call site, and the branches
that a check, `--sim` or a real run takes (`checking`, `args.sim`); the
counts are in [Refusal sites on the check's path](#refusal-sites-on-the-checks-path).
The sites off the path, and the sites on the path that only a real run
reaches:

| Group | Sites | Why the check does not run them |
|---|---|---|
| The rig profile and its files | `pl_rig_load()`, the host's `role()` and `sigrole()`, `pl_cal_load()`'s file, `v2_rig_signals()` | No rig. `report->skipped` says so; each is a need: `PL_NEED_DEVICE`, `PL_NEED_SIGNAL`, `PL_NEED_CALIBRATION` |
| Bindings and tiers | `pl_roles_bind()`, `pl_roles_tier()`, a signal role with no rig | Needs: `PL_NEED_DEVICE`, `PL_NEED_ROLE_TIER`, `PL_NEED_SIGNAL` |
| Devices | `pl_role_open()`, `pl_outputs_open()` (the device ring), `pl_rule_make()`'s `ydev_rule_open()` (it needs the output device), `pl_inputs_open()` | A device |
| The display | `pl_screen_open()`'s screen, gfx and first draws (`yscr_open()`, `ygfx_open()`, `ygfx_prime()`), `pl_lead_in()` (5 sites) | A display and a GL context. The view is `PL_NEED_VIEW`, the tier `PL_NEED_DISPLAY_TIER` |
| The audio device | `pl_stim_make()`'s open of the real backend | A device; the check's device takes the pack's format |
| The data set's folder and writer | `yds_open()` in `pl_dataset_open()`, `pl_writer_open()`, `pl_writer_close()`, `pl_wq_push()`, `pl_wq_push_row()` | A folder and a thread. `yds_open()`'s check of the `trials.csv` columns runs in the check |
| The command line's arguments | `--allow-below-tier`, `--sim-gain`, `--samples`, `--test-sample-bound`, `--trace-channels`, `--participant script:`, `--profile`, `--test-draws`, `--test-record-delay` | Not the definition. `--sim-gain` is a need (`PL_NEED_SIM_GAIN`) |
| A trial's values and the participant | `pl_start_trial()`, `pl_window_check()`, `pl_build_after()`, `pl_walk_next_leaf()`, `pl_leaf_open_body()`, `pl_stim_begin_trial()`, `pl_stim_set_text()`, `pl_end_trial_()`, `pl_response_trigger()`, `pl_participant_plan()`, `pl_sounds()`, `pl_from_sound()`, `pl_draw()`, `pl_frame()`, `pl_row_fill()`, `pl_cell_text()`, `pl_timeline_reset()`, the run's values in `eval.c`, version 2's frame path in `v2.c` (about 50 sites) | They depend on the draws, the responses or the frames. The check runs no trial. The load's host checks run the op tables at the variables' extremes |

Open: a trigger code is checked when its trial starts (a step) or at its
response (a response trigger on a role that only the keyboard takes),
not at load, so a literal code of 300 in a lookup by `$response` loads.
A check over the levels belongs in ysp/experiment.h's host checks, not in
a second rule in the player. A response trigger on a role that a rig can
bind is checked at load.

## Explanation: what lowering decided

Lowering meets places where the format is silent, and places where a
choice is forced. Each one, with its decision and its evidence, is a row
of [Decisions: lowering](#decisions-lowering).

The variable `$trial_index` is the leaf's trial number (2.3 reads it from
`ytr_trial_info`); the column `trial_index` is the session's.

These are not lowered, and the player refuses each by name: `aep` methods,
`artwork` stimuli, `video` stimuli, and a `quest` with more than one
stimulus axis (`$level` and `method_value` carry one value, and the
update would read past it). No worked example needs them, and no C
program gives a comparison for them. A version 2 signal role takes its
adapter from the rig profile in a real run (G18) and the `--sim` adapter
on `--sim`. `session.json`'s `format_version` is the definition's (1 or
2). In `--sim` a response's `trigger` goes out from the frame loop, as
for a keyboard role; a real run's device role has the rule.

## Explanation: how version 2 lowers

A version 2 template lowers to these parts (`player/v2.c`):

| Format | Lowering |
|---|---|
| Signal roles (3.4) | One ysp/sig.h graph a template. Every sample goes to every graph, so an adapter's state (an integrated mouse) stays continuous across templates. `--sim` adapters: a relative role is a raw mouse's counts through an integrate node at `--sim-gain`; an absolute role is a pen's positions through a scale node (F32) |
| Controls (3.7): `cursor`, `region`, `distance`, `movement`, `peak`, `moving_target`, `trace`, `signal_lost` | Nodes of the graph (`v2_ctl_build()`). A region with no `stay_s` arms with entry `now` (ysp/sig.h, G16); a held one waits. `freeze_at` latches the cursor at the hit. A cursor's `transform`, `gain` and `about` are one affine node whose angle, matrix, `pre` and `post` `ysig_set()` changes per trial (G17). The matrix takes the gain times k, the display units per cm of a `workspace_cm` role (3.4, D42), so a gain adds no node and no work per sample. At a product of 1 the matrix stays as it is without a gain |
| Stimulus keys that take a signal (`{"signal": ...}`, `when`, `test`, `hit`) | A selector channel per key: the graph's value goes to a bind slot after the timeline's values, and the stimulus's bind reads that slot (`v2_forms_graph()`) |
| `states`, `exits`, `until` (3.11, D20, D35) | Runtime states with exits of four kinds: a hit, the response, `after_s`, and an instant `if`. A state's steps split at each `until` into one runtime state a part (F3); its `after_s` exits count from the visit's entry frame in every part, an `until`'s timeout from the wait's start. Either is taken no earlier than its state's entry, the wait's for a timeout (F41, "clamp to entry"): a between-frames entry can sit on a frame whose onset is before it. Each part's steps are one timeline op table from its entry time (`v2_enter()`); an `at_s` there counts from that entry (3.11 rule 6; after an `until`, from the until's hit, since rule 9 makes the steps after it the next state), an events template's from the trial's start. The steps end at the cursor (rule 7). A step that a backward `at_s` put after it never lands: the player leaves it out of the table (`v2_table_take()`). What a `delay_s` or a `stagger_s` puts after the end still runs, in later states too, until an exit of its own state (rule 7, the decision of 2026-12-31). The timeline has room for the staggers of at least 64 visits of each state that wait at once, and for more in a template with more steps (87 to 294 in six templates tried); past that the session stops by name. Of two steps that are events (`on`, `off`, `set`, a value form's selectors) on one property, the one with the latest time wins, at one time the later state's, whichever lands first. ysp/timeline.h keeps that order among the events that it has. Each visit's start prunes the landed ones, so the player notes the last on each channel (`v2_prune()`) and puts it back before an older step (`v2_step_back()`). A state left by an instant exit lands the steps at its entry time, on the entry frame (rule 5, F21; `v2_entry_steps()`). A jump (a `to` of no time) there shows on that frame too, also when the frame's onset is before the entry time (the lead rule). If a later state jumps the same property at the same time, the later value wins, and the first jump shows on no frame. A property's tweens (`to`, `then`) follow one rule: at each time, the tween that drives the property is the one that has started by then and whose table came last. So a jump that ends a state's steps shows until a later state's tween of the property starts, and that tween starts from the jump's value; a tween that starts as the steps end runs until then; and a step that never starts has no effect. A `to` does not move the steps' cursor (rule 7), so a running `to` outlives its state's steps, and so does one that waits for its `delay_s` (rule 7). An exit of its own state ends it (rule 8). A timeline channel holds one waiting tween, so the player keeps the tweens of all tables in a list per channel and posts each for the frame that starts it (`pl_v2_tweens_post()`): the frame's tweens go to the timeline as one table, or as one more for each further table of tweens that starts on a property in that frame. A jump that an entry's or a steps' end time puts after its frame's onset shows on the next frame: a tween of no time is read at the onset, unless its ease is `step`. Limit, with late input: a tween that starts in the past, before the start of the tween that the last frame drew, starts from the value which that tween took over, not from the older tween's value at its own start (2 of 75,520 generated trials with delays). Exits are taken in rule 4's order (`v2_hits()`, `v2_timed()`). A timed exit (`after_s`, an until's `timeout_s`) is never taken on its state's entry frame, the wait's own for a timeout (F40): it keeps its time and lands on the later of its lead-rule frame and the next frame. A hit that an arm makes at once is taken before the frame's evaluate, whatever started the state (a timed exit, a steps' end, the response's end, a hit), so at the hit's time the exit wins (F38). A state's exits count hits from the visit's entry, in every part; an arm drops the hits of the node's earlier arm that a drain still holds. An `until` on a control that the state's exits also name arms a detect of its own, so the exits' hold is not restarted (F3). An until's timeout has the code after the state's own, shared and added exits (F28). The response (F34, "wait like version 1"): the exit that `response_ends_trial` adds does not keep a state with no written exits from going on at its steps' end; a press or the deadline takes the `on: "response"` exits (own, shared, the added one), the deadline with outcome `timeout` unless the exit gives one; states that reach `end` while the window is open (its `from` shown in this trial, or still due by any visit's step, and the response not ended) wait for the response's end, then the trial ends. A `from` never shown opens no window. The response's end is the entry that ended the window (the press with `response_ends_trial`, the `max_responses`-th press or crossing; its release with `wait_for_key_release`), else the window's end, and the exit is taken at that time (`v2_resp_end_time()`). That end goes to whichever state is current at its time: a key response's collector runs before the frame's samples, and `pl_v2_response()` feeds the samples up to the end itself and claims input complete only to before the earliest stamp still queued (`v2_fed_to()`), so the response waits for the whole feed and its hits, step ends, timed exits and chains through empty or instant states at or before that time go first, in time order, and at one time in rule 4's list order (`v2_hits()`, `v2_feed()`). One state takes the end, once; a pressed response is never scored `timeout`. A response whose `minimum_valid_rt_s` is at or past its `duration_s` leaves no time (ysp/response.h refuses the window): refused at load for literals and one variable's known levels, and before the trial for two variables or a session field, both versions (a reading of 2.6). A key response that nothing ends (no deadline, no count, a press does not end it) is refused at load (F37); a variable `duration_s` that can be 0 is refused at load, and a session field's 0 at the trial's start, before the trial runs, by name, in both versions (`pl_window_check()`). F37 applies to key responses only: a signal-choice response's window with no deadline closes when the trial ends, since the trial's own steps end it. A signal choice's window takes the trial's `duration_s` and `minimum_valid_rt_s` at every arm. A response's end and an `after_s` exit at one time go by the list order of rule 4: the timed exits run after the response's collector in the frame. A cycle with no SURE wait (every wait a region with `stay_s` rounding to 0 ns, a `stay_s` not known above 0 at load such as a session field, or a `signal_lost`) is refused at load (F26). The player checks nothing at the trial's start for F26; its stop on state changes at one time is an internal guard sized from the template (runtime states, `over` rows and 8), which no loaded file reaches, so a chain of 70 states at one time runs. A `stay_s` from a variable chooses the detect's entry at each trial's start: 0 is `now`, as 3.7 says. Rule 8 (reading F38): an exit at time t removes the events of every part of the visit that have not fired and are due at or after t; the ones due before t land in the frame's evaluate, and a flag among them holds for the next state at once. The visit's tweens that have not started by t go, one due exactly at t too, and one that has started stops at the value last drawn. The exception is a hit that the frame's own evaluate finds, such as of a region around a moving target: the steps at that time have landed. The property stays there until a later state's tween of it starts, which starts from that value. If no frame has drawn the end of a tween that ended before the stopped one started, the property keeps that end's value instead (`v2_tweens_stop()`). An earlier state's tween that still drives the property runs on. The waiting rows of frame traces are sized at load (64 a frame trace), and so are a visit's tweens and the state lists (no limit on states); more stream names (traces and rdk stimuli) than the data set's 16 are refused at load by name: a legal definition does not stop mid-session on these bounds |
| An events template (no `states`) | Its steps split at each `until` into parts, as a state's do, but a part's change is no exit: the events of earlier parts that have not fired and their running tweens go on, as version 1's `to` runs on into `after`. An `until`'s timeout ends the parts with outcome `timeout`, and removes nothing either. When the parts are done, `after` follows them and the response's end, as version 1 (2.5). The response is waited for when its `from` has landed or a part's table shows it (it can land in the frame the parts end); an `until`'s timeout before any table shows `from` does not wait (F35) |
| A property both tweened and set by a constant in a template's step lists | Refused at load, naming it: a timeline channel is driven by a track or by events, never both, so version 1 refuses it in one table; across states it would stop the session at the second state's entry (reading F36) |
| Time columns (`{"time": A, "from": B}`) | A stimulus's, a state's and the end's times are their frames' flip record onsets, as the state rows' are; the row waits for them as it waits for its last frame's record |
| The trial's end, flags, `recenter` | Timeline marks with reserved codes; the end is handled after the frame's `ysig_frame()`. A flag a state's steps set by their end, or by an instant exit, holds for the next state's `if` and table (3.12). A state whose first step is `recenter` arms its exits at the recenter's call (3.12), that state only: after a recenter in a state that is left on the same frame, the next state's exits arm at its entry, before the recenter lands; a recenter at a state's head runs on every visit but the trial's first (3.6 runs that one before the reset) |
| A sound's `on` | Each frame, `pl_sounds()` queues every sound due within the lead with `yau_play_at()`, once an event. A state's first steps are due at the exit that led to it: a timed exit's are queued before the frame's evaluate, and those of a state that the frame's own hit starts play when their onset fires (`pl_sound_fired()`). A sound of the current state's steps that is due at or after the state's first timed exit is not queued (`pl_v2_steps_limit()`); one that an earlier state's stagger left waiting is. A queued sound whose step will not land, because a hit or a response took it, or the trial ended first, is canceled (`pl_play_cancel()`); when that is found after the sound started, the sound is cut off, with no ramp. A response's `from` is the first sound whose onset landed, so a canceled sound opens no window |
| `max_visits`, `over` | A visit of no time past the limit, code -2, then `over`'s `to` and `outcome` (F20) |
| Outcomes (D36, F16), `requeue_outcomes` | The latest outcome set wins; with none set, the response's levels. An outcome in `requeue_outcomes` requeues the trial |
| `uniform`, `walk2d` (3.14) | ysp/trials.h variables. A leaf draws only what its template reads |
| `cm` units | ysp/gfx.h's `YGFX_CM` (G14), from the rig profile's `view` |
| `columns` | Each form read at the row's fill; a `time` column waits for its flip record |

The frame's order (3.10): a key response's collector (its end feeds the
samples up to it, `pl_v2_response()`); the samples up to the frame's
onset go to the graphs and their hits are taken; the timed exits, then
the hits their states' arms made at once; the timeline; `ysig_frame()`
and its hits; a second `ytl_evaluate()` for the states that hits started
on this frame (rule 5); the draw. The stop on state changes at one time
is an internal guard sized from the template (F26 refuses the cycles
that could move without end).

3.11 rules 2 and 4 for an arm made after input the graph already has.
Rule 3 arms a state's controls at its entry time, and rule 4 arms them
before the next sample; the graph can already hold input past that time
(a late report, or a hit that a frame found), so the arm goes into the
past. Each template's graph keeps
ysp/sig.h's window: `catchup_ns` of input time, at least 50 ms ("Where
each bound comes from"), and logs that the player sizes from the
template, at least 1,024 calls and 16,384 ring writes ([Decisions: limits
counted in frames](#decisions-limits-counted-in-frames)). A response's
end can be final two frames after its time. An arm at a
state's entry time before input already fed runs the graph again from a
checkpoint with the arm where it would have been made (sig.md, "An arm in
the past: the semantics"), so a hold that a frame's hit started and that ends before the
frame's onset is a hit at the arm's call and the next state starts on
that frame (the model's `refound-in-frame`), and a response's chain whose
next sample came 1 ns later arms on the hand at the response's time (the
model's s4548). Rows of a frame trace that the window had passed to the
writer are not written again (counted by sig.h). An arm past the window
(a response's end that only the 1 s safety net made final) falls back to
the newest value: inexact, so the session counts it (`sig_arms` in
`session.json`) and says so on stderr at its end. Before the frame's
timed changes and evaluate, the player calls `ysig_settle()` at the
frame's onset, and before a response's end at that time: input is fed up
to it, so a hold the hand met by then is a hit in rule 4's time order with
the timed exits and the steps' ends (`v2_hits()` takes an earlier one
first), and rule 8 drops the steps at or after it. Without the settle,
`ysig_frame()` would find such a hold only after the evaluate had landed
those steps. At a hold
that ends at a response's end, rule 4's list order decides.

An arm in the past changes only what comes after its time: the player
takes changes in time order and arms at a take's time. What a run again
can change is the re-armed detect's earlier arm's hits after that time,
which `arm_gen` drops, and the hit at that time that ended the earlier
arm (sig.h's `arm_hits_superseded`). A hit of another detect, a row or a
derived event that a run again changes (`arm_hits_retracted`,
`arm_rows_stale`, `arm_derived_stale`) would be one the player acted on or
wrote; a fallback (`arm_past_pinned`, `_far`, `_full`, `_off`) is not
sig.h's reference order. The player stops on any of them by name
("internal guard: a past arm of ... changed a hit already taken, or a
row or event already written, or fell back"). `session.json` has the
session's sums in `sig_arms` (version 2 only).

A trial's start resets its graph (`ysig_reset_trial()` at the onset) and
arms the controls that no exit names at that onset. The scripted samples
up to that onset go into every graph before it, with the frame's other
input: fed after, they would be input later than the arms they precede
(`late_input`; sig.h keeps input in call order, so an arm at the onset
would not see them). `--sim` has every sample in hand; in a real run a
sample that arrives after the onset's arms is real late input.

Three more parts follow sig.h's semantics (docs/sig.md): the graphs take
`rows_final`, so a sample trace's rows come once no arm can change them
(up to four frames late); `v2_on_row()` takes a trial's rows from its
reset to the `ysig_flush()` at its end, and the traces are written after
that flush. When a state ends at time t, every control that its exits
armed is disarmed at t (`v2_disarm_state()`, `ysig_disarm_at()`). An arm
at or before t is made and ended at t, so the hits that the reference
order gives up to the exit's time stand; an arm that waits in sig.h
later than t is cancelled, not made for a state that ended. The next
state's arms of the same control are at t or later and come after the
disarm in call order, so it does not end them. A plain disarm would take
the input time and end the next state's arms made at an earlier time.
A one-hit control's output stands (a `freeze_at` latch keeps its value).

A trace's rows go through the data set's writer, as the other rows do: a
real run's frame thread does not call `write()`. A trace row is wider than
the writer's job, so it waits in a side buffer of the queue (2.4 MB, only
for a definition with traces).

## Explanation: a window with no deadline, and the wait for the flip record

The loader (ysp/experiment.h) takes a response with `duration_s` 0 as
one that always ends with a press: `$rt_s` reads in a number key, a
lookup by `$response` needs no `""` key, and a lookup by `$outcome` no
`"timeout"` key. The player keeps that guarantee.

The problem. ysp/response.h ends a window at the first press that
is valid against the onset it has when the press comes. Until the
stimulus's flip record arrives (one or two frames after the landing),
that onset is the plan. When the record's onset is later than the plan,
a press between `plan + min_rt` and `record + min_rt` becomes EARLY or an
anticipation after the window has ended: `YRSP_R_ENDED_EARLY`, no
response, and with no deadline, a trial with no valid press. The frame
loop feeds a press before it applies that frame's record (ysp/response.h,
"The order in a frame"), so with `min_rt` 0 the gap is the onset's
residual (under 20 us here) or a whole frame when the landing frame is
late.

The decision ("wait for the record"). Every response's window waits for
the record (`yrsp_set_wait_final()`, ysp/response.h, opt-in in the
header):
a press or the deadline ends the window only once the final onset is in.
A press the record makes early leaves the window open, as it would have
with exact timing. The landing frame's record settles the wait, shown or
not: ysp/screen.h gives every frame a record, a never-shown one (SKIPPED,
CANCELED) as a plan. The cost: every press fed before that record waits
for it, so the window ends, and `after` starts, at the record's arrival,
one or two frames after the onset, not at the press. The evidence is in
[The wait for the flip record](#the-wait-for-the-flip-record).

The safety net. If no record comes within 1 s of the onset, the onset
stands as it is. A record on GLX_OML comes 1 to 2 frames after its
vblank, also for a frame shown frames late (a stall such as a first
texture upload), so 1 s at 60 Hz is 60 frames past any record the screen
gives;
it fires only when records stop (a frame loop that does not call
`yrsp_update_frame()`). If it fires and a record then moves the onset,
ENDED_EARLY can come back. A `--sim` run with the plan 1.2 or 1.5 s
early (`--test-plan-early`, a scripted press 5 ms before the final onset)
shows it: with a deadline, the row is a timeout with ENDED_EARLY; with no
deadline, the response is empty, and an `after` lookup by `$response`
with no `""` key stops the session: "a lookup has no entry for the value
''" (exit 1; the trial's row is not written). On a real rig it needs the records to stop for 1 s. Give such a lookup a
`""` key, or a deadline, where that matters. A bound of 4 frames is too
short: a landing frame 3 or more frames late passes it before its
record.

The row and `after`. `after` is built from the result when the window
ends (the live result); the row's response columns from the final result
at the trial's end, so the data never claims a response that the final
onset makes early. They can still name another response in two cases: a
box's press read after the window ended, stamped before the press that
ended it (the final result takes the earlier stamp; `real_test.py`
`lateread`), and the safety net. Such a row has `rsp_flags` 0x8000
(`PL_RSP_AFTER_LIVE`), a bit ysp/response.h leaves to its caller (bits 15
to 31).

## Explanation: late input, and exits that wait for it

The rule: wait for complete input. ysp/sig.h places a late report at its
time (docs/sig.md, "Late input"). The player takes a hit only when the
input is complete up to the hit's time for every role that feeds the
hit's control. Exits and state changes lag by the lateness. The drawing
does not lag. Every recorded time stays exact. The format's note:
docs/experiment_format.md, D20.

Why: a hit that the player takes before the reports up to its time are in
can be wrong. A frame's pass, a settle at the onset or an entry-now arm
finds a hit, and a late report with a time at or before the hit then
moves it or removes it (`late_hits_voided`). With late placement, hits
taken at once stopped more sessions on the guard than with no late
placement at every lateness; the wait stopped none
([Decisions: late input and arms in the past](#decisions-late-input-and-arms-in-the-past)).

### Terms

- **Lateness bound** `B(r)` of a signal role r: the longest time from a
  report's stamp to the poll that reads it.
- **Poll time** `P`: the time of the newest poll whose reports the player
  fed. In `--sim` it is the frame's onset: the player feeds the samples
  that arrived by the onset (`v2_feed()`).
- **Newest stamp** `S(d)`: the latest stamp of a report of device d that
  the player fed in this trial (since the trial's reset). sig.h keeps
  time order per device (M1), not per role.
- **Complete to**, per device: `C(d) = max(S(d) - 1 ns, P - B(d))`. Every
  report of d with a stamp at or before `C(d)` is fed. The two parts:
  - `P - B(d)`: a report stamped at or before it reached a poll by `P`.
  - `S(d) - 1 ns`: a device does not go back (sig.h drops a sample older
    than its device's last, `dropped_order`), so after a report stamped
    `S(d)` no report of d stamped before it comes. A second report at
    the same stamp can come, so `S(d)` itself is not complete. A raw
    mouse's counts are the exception sig.h makes (T6: placed, not
    dropped); a source whose stamps can go back uses `P - B(d)` only.
    That the sources of ysp/input.h stamp in order is an assumption: it
    is not measured.
- **Complete to, per role**: `C(r)`, the least `C(d)` over the role's
  devices. A device of the role not yet seen in the trial gives
  `P - B(d)`. In `--sim` a role has one device. As built
  (`v2_horizon()`), the player keeps one newest stamp per role and uses
  `max(S(r) - 1 ns, P - B(r))`, this rule for a role of one device. A
  `device` `any` role takes `P - B(r)` and no newest stamp: a mouse not
  heard from yet can send a report stamped before another mouse's
  newest, within its bound (`t_v2_any_unseen`).
- **A device with no reports** (a still relative mouse, a pen out of
  range): `S(d)` does not move, so `C(d) = P - B(d)`. For a source that
  the kernel stamps when it queues a report and that one poll reads to
  its end (evdev raw mice and pens, keyboards), `B(r)` is 0: no report
  stamped before the poll's read can come later. So a still device of
  that kind holds nothing back. `B(r)` 0 for evdev was an assumption from
  how the kernel stamps and queues. Measured with `P` the poll's start: 0
  idle, 1.6 ms with every core busy, 15 to 36 ms at twice
  that ("Signal roles on a rig"); a real run's raw mouse has 4 ms by
  default.
- **The roles of a control** `R(c)`: the signal roles with a path to the
  control's detect in the graph. A detect that reads only timeline
  channels has none.
- **The horizon** `G` of a template's graph: the least `C(r)` over the
  roles that feed any of the template's controls or movements, and `P`
  when there is none (no role, or every such role with `B(r)` 0 and so
  `C(r) = P`).

### Where each bound comes from

1. `--sim`: `--test-sample-late ROLE=S` gives `B(ROLE) = S`; every other
   role has 0.
2. The rig profile's `late_s` for the role's signal (G18; ysp/rigfile.h),
   a measured lateness. In `--sim` too, for a role that takes
   the profile's adapter.
3. The default, with no measured value: 4 ms for a raw mouse in a real
   run ("Signal roles on a rig", below), and 4 ms for ysp/eye.h's mouse
   emulation (its `late_seen_s` was 0.46 to 0.49 ms). In a
   real run `P` is when the frame's poll started, not the onset, so this
   is the time from a report's stamp to the queue the poll drains, not a
   frame. None for a source with its own clock or a transport (a serial
   device with host stamps behind an FTDI timer, LSL, an eye tracker):
   the player refuses a gaze role on EyeLink, Neon, Core or a webcam
   without the profile's `late_s`, by name. Measure it: run
   once with a large `late_s` (0.05), then set `late_s` to the session's
   `late_seen_s` plus a margin.
4. Keys and buttons that feed a key response: 0 only when the OS stamps
   them on arrival (evdev, the OS's key events). A response box stamped
   behind a transport (a serial box with host stamps) needs a measured
   bound, else the player refuses it, as in item 3. A key role's
   bound counts in `G` only when an exit compares its response with
   hits.

sig.h's window: `catchup_ns` is the larger of 50 ms and
`ceil((max B(r) + 3 periods) * 8 / 7)`. An exit taken at the horizon
arms the next state at the exit's time, up to `max B(r)` plus two frame
periods before the newest input: the window must reach that far back.
The window keeps only about 7/8 of `catchup_ns`, because sig.h takes a
checkpoint each `catchup_ns / 8`, and the newest input can be up to
`catchup_ns / 8` plus a period past the newest checkpoint.

The window's logs (`v2_window_size()`) hold the calls since its oldest
checkpoint. A full log can stop the session on the guard, so the player sizes
them at load for the most that can be in them while frames come on time. A long
frame can still fill them ([Late input: open](#late-input-open)). With s the
checkpoints' distance
(`catchup_ns / 8`, rounded up to whole periods):

- The oldest checkpoint is at most `catchup_ns` plus 2 s old, and at most
  8 s with 8 checkpoints; and a period for the calls up to the next one.
- From a trial's end to its flush, no frame takes a checkpoint. That wait is
  at most `max B` plus two periods. With every bound 0 there is no wait.
- Every role, and at least two, sends 8,000 reports a second
  (`V2_WINDOW_HZ`) for that time. A frame makes 16 calls of its own.
- A report writes at most one value to each ring downstream of its role. A
  run again writes its part of the logs again in place, so it adds nothing.

### Which hits wait

Every hit, by one rule: a hit at t is final when `t <= G`. In a template
with no late role `G = P`, and a report's hit is final at the poll that
found it. One hit there can be later than the input: the lead rule takes
a timed exit up to half a frame before its time, and the disarm at that
time makes an arm that waited for input, on the value held then (an
until's, when the steps before it end in that half frame). The next
poll's reports can void its hit. So such a template takes hits up to the
graph's input time, and the later ones wait in sig.h's queue
(`v2_drain_to()`). One horizon per graph,
not one per control: the exit test compares hits of several controls
and timed exits by time (below), and that needs one bound under which
every candidate is known. Cost: in a template with one late role, an
exit on a control that reads only an on-time role waits too.

Holding a hit or a derived event needs two sig.h calls (docs/sig.md,
"Late input"). Reason: sig.h counts `late_hits_voided` for every hit it
handed out, and `arm_derived_stale` for every derived event it handed
out, used or not. So the player
leaves what is not final in sig.h's queues.

- `ysig_detected_to(g, out, cap, t)`: hands
  out, in R's order among them, at most `cap` queued hits whose time is
  at or before `t`, and returns their number. The queued hits later than
  `t` stay queued and are not handed out. A queued hit is the caller's
  only once handed out: a run again that no longer gives a queued hit
  removes it, with no count; a run again that gives it again leaves it
  queued once; `arm_hits_superseded`, `arm_hits_retracted` and
  `late_hits_voided` count only hits handed out. `ysig_detected()` is
  `ysig_detected_to()` with no limit. Across calls with a rising `t`, a
  hit held by an earlier call comes out after hits that R has after it;
  within one call, the order is R's. The queue holds `YSIG_QUEUE_CAP`
  plus `catchup_calls` hits; a hit that finds it full is counted in
  `hits_lost`, which a caller that holds hits treats as a guard stop. A
  reset or a trial reset empties the queue, held hits too.
- `ysig_derived_to(g, out, cap, t)`: the same for derived events. It
  hands out, in R's order among them, at most `cap` queued events whose
  time is at or before `t`; later ones stay queued and are not handed
  out. A queued event is the caller's only once handed out: a run again
  that no longer gives it, or gives it otherwise, removes it with no
  count, and gives the new one queued; `arm_derived_stale` counts only
  events handed out. `ysig_derived()` is `ysig_derived_to()` with no
  limit. The queue holds `YSIG_QUEUE_CAP` plus `catchup_calls` events;
  an event that finds it full is counted in `derived_lost`, a guard stop
  for a caller that holds events. A reset or a trial reset empties it.

The queues' size: the player computes the count it needs and sets
`catchup_calls` to at least that. Between two drains each detect and
each emit queues at most one hit or event an evaluation: one a sample of
a feed part (at most `YSIG_QUEUE_CAP`, 64, samples), one at the frame,
and what a run again gives from `max B` plus two periods back (as far
back as an exit's arm reaches), at `V2_WINDOW_HZ` per role. So with this
size neither queue fills at any bound, 0 included (under the
`V2_WINDOW_HZ` assumption that the log size makes too), and `hits_lost`
and `derived_lost` stop the guard at any bound.

### The order of exits (D20 rule 4)

At each pass of the exit test (after each part of a poll, after
`ysig_frame()`, after a key response's end), the candidates are: the
hits drained up to `G`, the `after_s` times, an until's `timeout_s`, the
steps' end, and the response's end. A change that is taken arms controls
at its time, and the hits that these arms give join the candidates
before the next one is taken: an until that is met when the steps before
it end goes before a later exit of its state. The player takes the
earliest candidate whose time is at or before `G`; at one time, the list
order. A timed candidate (an `after_s`, a timeout, the steps' end, a
response's end) that the frame's window reaches but that is later than
`G` waits for `G`, as a hit does. So no candidate is taken while a hit
at or before its time can still come: a hit that becomes final late
cannot lose to a timed exit that is later in time. With every bound 0, a
timed candidate is taken by the lead rule, and a hit later than the poll
can lose to it. After a take at t, the next state arms at t (a past arm;
sig.h runs the window again), and its hits up to `G` are drained in the
same pass, so a chain of states runs at one frame.

A movement's response is a candidate by the same rule. Before the player
takes a candidate at t, it gives the collector the movements' events before
t and the time t (`v2_resp_first()`). A response or a deadline that ends
before t goes first. Four cases need more:

- **One time.** When one report makes a movement and a hit, the list order
  decides, so the player looks at the event at t only if the exit on the
  response comes first in the list (`v2_der_tie()`).
- **An onset that is not final** (3.11 rule 11). A movement before t that
  waits for its onset's flip record makes the candidate at t wait too. The
  hits that the player has drained wait with it. The wait has an end: the
  candidate goes while its arm at t can still be placed, that is, while t is
  in sig.h's window on the next frame (7/8 of `catchup_ns`; at 60 Hz and
  every bound 0, 50 ms after t). So a record that the display loses stops
  nothing. The response is then known after its state was left
  (below).
- **A response from before the state started** (the decision beside F34,
  experiment_format.md), a key's too. A state's exit on the response takes no
  press, no movement and no end of a window from before the state started
  (`v2_resp_mine()`), whatever ended the state before it. Started is the
  earlier of the entry time and the entry frame's onset (`v2_visit_start()`):
  the onset that the response is judged against where its `from` shows on
  that frame (the flip record once it is in), else the planned one. A
  response at that time counts, as a region's hit (no `stay_s`) at the entry
  does. The parts of an `until` are one state. The row keeps the response
  and its RT.
  - If the state of that time has an exit on the response, it was left before
    the response was known, and the current state takes the response. In a
    real run the poll comes up to a frame before the onset, so this covers a
    press between the two.
  - If it has none, no state takes the response. A later state whose only
    exit is on the response then waits without end: give such a state a
    timed exit too.

A control that a state's exits name is armed until the state is left. A
drained hit of it after that time is none (`v2_hits_drop()`): its `time` and
`hit` columns stay as they were, and it opens no movement's window. A hit at
that time counts: one report can take a hand into two regions that a state's
exits name, and the list decides only which exit is taken. So do a hit of the
next state's own arm and a hit of a control that no exit names. The hits of a
batch count in time order, each after the changes before it
(`v2_hits_count()`). A control that both states name can have two hits at the
time of the change, one of each arm; they are one hit, and it opens the
window once.

At one time the order is: a response from before it, then the hits, then a
response at it. A response's end that the current state does not take changes
no state, and the hits at the state's entry time are still candidates. A
response that came on the frames before the entry time of a state shown early
is at the entry time, as those hits are, and the list decides. This is for
movements. A key response there goes first, whatever the list order.

A hit past the last frame's time can be taken before the frame's settle. So
with late input the graph first runs to `G` (`v2_hits()`): a hold that a hand
at rest ends before that hit is then out, and in its place.

### Frames, times and steps

- **Entry time**: the exit's time, exact, as 3.11 rule 1. The next
  state's controls arm at it, `at_s` counts from it, and F41's clamp
  holds.
- **Entry frame** (amends the hit clause of the D20 amendment and 3.11
  rule 2): the first frame at or after both the exit's time and the
  time the exit became final, that is, the frame whose poll moved `G`
  past it. A timed exit lands on the later of its lead-rule frame and
  that frame. F40 holds with this entry frame. `after_s` counts from
  the entry frame's onset (D20 rule 2), so it counts from what the
  participant saw.
- **Leaving a state** (3.11 rule 8): the old state's events that landed
  between the exit's time and its take were shown and stay in
  `events.csv`; `ytl_remove()` takes the ones that have not fired. The
  landed ones win over no step at the exit's time or later, of the next
  state or of an earlier state's stagger; what they show stays until such
  a step (`v2_prune_exit()`, `v2_gone_back()`). The lead rule makes the same case with
  input on time: a step lands up to half a frame before its time, and the
  next frame finds a hit between the two.
- **A stimulus's onset**: the first frame whose steps show it once an `on`
  of it has landed. An `on` can land and lose to a later step (3.11 rule
  7), so `v2_shown()` looks after the frame's last evaluate, before the
  frame's trace rows and the trial's end. The onset is that frame's.
  `<stimulus>_onset_s`, a `time` column, the window of a response from the
  stimulus and a movement's arm at it all start there. A stimulus that no
  step shows has no onset; as a response's `from`, see
  [The response window](#the-response-window). An onset does not see a
  value form of `visible`, and neither does `<stimulus>_frames`: a
  stimulus that its form hides has the onset of its `on`.
  `<stimulus>_offset_s` is from the last `off` that landed. A sound's
  onset is each landing's.
- **The trial's end**: the exit to `end` is taken when `G` reaches its
  time. The flush and the next trial's reset are barriers: sig.h drops a
  report stamped before a barrier that arrives after it (`late_barrier`;
  R drops it too), and the held values (an adapter's state) carry over
  the reset, so the next trial would read the value before that report.
  So the player waits for complete input:
  - The flush and the trial's held rows wait until `G` over every signal
    role (fed by the template or not: a barrier drops a report of any
    device) reaches the graph's input time at the trial's end (the end
    frame's onset) minus 1 ns. The next trial does not start before the
    flush: frames between draw no trial. In `--sim` it starts on the first
    frame after the end frame whose onset is at or after the end frame's
    onset plus `max B` minus 1 ns, or earlier when each late role sent a
    report after that onset.
  - The wait is not for the newest input. With two hands late by different
    times, `G` is the later hand's and the newest input the other's, so `G`
    does not reach it while both move.
  - The flush's barrier is the graph's newest input, which can be later than
    `G`. In the same frame a trial reset at `G + 1 ns` brings it down: the
    next trial's, or that of a graph with no trial (`v2_idle_resets()`). So
    no report is dropped between the two.
  - The reset cannot wait: at the trial's first onset `T` the input is
    complete only to `G`, which is before `T` while a bound is above 0.
    So the reset's barrier goes at `G + 1 ns` (`G` over every role, as
    above), not at `T`. The trial's arms at `T` are then ahead of the
    input and wait in sig.h for input past them (an arm ahead of the
    input). The experiment's nodes see the input from `G + 1 ns` on;
    detects are not armed before `T`, so a control's hits do not change.
  - With every bound 0, `G` is the poll's time: nothing waits, and the
    reset goes at `T`.
- **A recenter** (3.12) at a frame's onset `T` erases the hand's motion up to
  `T`, also that of a report stamped at or before `T` that comes later. Each
  template has a graph of its own, and the recenter runs in each
  (`v2_recenter()`):
  - The trial's graph, for a recenter after the trial's start: the player
    settles the graph at `T` first, also when the frame's input has ended the
    trial. So sig.h places the late report before the recenter and runs the
    window again. What ends at or before `T` (a hit, a movement) reads the
    report's motion.
  - Every graph, for a recenter at the trial's start, and the other
    templates' graphs for each recenter: a reset after the recenter is a
    barrier, and sig.h places no report before one. So the graph takes the
    report with no motion, per role (`v2_batch_of()`). It does not leave the
    report out, because a `signal_lost` counts the silence from it.
  - **Arms.** A state that starts with a recenter arms its exits' controls
    when the recenter lands, at the later of `T` and the state's entry time
    (`pl_v2_on_mark()`): the lead rule lands it up to half a frame before the
    entry. Until then `v2_hits()` takes no exit on a control: a hit in
    between is of the last state's arm. An `until` after a recenter, and a
    state that starts after a recenter of an earlier one, are the same
    (`v2_rc_before()`), whatever exit or steps' end led to them. With late
    input they start on a later frame than the recenter, whose onset can be
    after their time: the arm is then at that onset. A recenter that had
    landed when an exit at or before its step's time was found delays no arm:
    on time the exit takes the step out (F38). An arm later than `T` is ahead
    of the input, and sig.h puts the calls before an arm in its group, which
    waits. So the player settles the graph at `T` between the recenter and
    that arm, and the recenter stays at `T`.
  - **The window of a movement from such a state** opens at the same time
    (`pl_v2_on_mark()`), also when the state was left at its entry. From the
    entry to there no movement counts, in an earlier visit's window too
    (`v2_move_feed()`). The trial's end waits for a window that its recenter
    has still to open (`v2_move_due()`). A response that ended in an earlier
    visit stays in the row: that arm is not made.
  - **Movements** (format 3.7, D44). sig.h gives no derived event for a
    recenter, and the collector knows places only. So the player gives it the
    place of the movement's `of` at `T`, after the events up to `T` and
    before the later ones (`v2_places()`, `v2_place()`). With late input it
    waits until the input is complete to `T`, as an arm does, because the
    place of a cursor of two hands needs both. A movement with no `origin`
    is then measured from that place. With an `origin`, a jump past `onset`
    in the open window logs nothing and needs a return first; a recenter at
    or before the window's time gives the hand's first place, and a first
    report past `onset` is a movement.
  - **No graph.** A template with no controls has none. Its recenter is for
    the other templates' graphs, and nothing there arms.
  - NOT DECIDED: the time is the frame's onset, in a real run too. 3.6 says
    the poll's time, which in `--sim` is the onset. In a real run the poll is
    up to a frame earlier, and the motion between the two would move the hand
    from the place that the first frame shows.

### The response window

- **Keys** (a key response; arrival-stamped, `B` 0): the collector is
  unchanged and arms at the trial's first frame (3.13). Its end is a
  candidate at its time, taken when final (the flip record, 3.11 rule
  11) and at or before `G`.
- **Signal choices** (3.13): the collector's input is the movements'
  derived events. The player takes them with `ysig_derived_to(..., G)`,
  so the later ones stay in sig.h's queue. It arms the collector
  (a `from` hit, a state's entry) when it takes that event, at its time
  t: the events before t go in before the arm, the rest after it,
  as 3.11 rule 4's order per event. For that, each part of a poll runs in
  time order (`v2_take_derived()`): the graph runs to the end of the part,
  so that a hold that a hand at rest ends is a hit at its time; the hits
  and the timed changes up to there are taken; then the events that are left
  go in. The collector's clock (`duration_s`,
  the deadline) is `G`, not the frame's onset, so a deadline is not
  judged on input that is not in. Its end lags as an exit does.
  The player takes the events once a frame, also when no report came
  (`v2_take_derived()`). A hand at rest sends none, and its last movement
  is final when `G` passes it, not at its next report. In the frame where
  `G` reaches the deadline, the player first takes what is due before it
  (`pl_v2_collector_now()`), and a movement among that is the response.
- **Before the movements' `from`** the window is not open (3.7): a movement
  there is no response, also when `from` never comes (`v2_move_feed()`). The
  events still move the place that the arm takes as its origin. The deadline
  counts from the response's own `from` all the same. When the states are
  over, a window that has not opened and has no deadline does not hold the
  trial's end (F34 (3), F37; `v2_move_due()`), but for one whose `from` is a
  stimulus that a waiting step still shows.
- **An events template** (F37): the events' end closes a movement's window
  that nothing else ends, and one that has not opened. The player waits until
  the input is complete to that time, so the last movement is in
  (`v2_events_close()`), and `after` follows.
- **The trial's exact end** closes a window that nothing else ends (no
  `duration_s`, and a movement does not end it): a movement up to that time
  is the response, a later one is not. Two frames differ from that time:
  - The end shows on a later frame: the events after it go nowhere
    (`v2_move_feed()`).
  - The lead rule ends the trial up to half a frame before it. The trial
    ends on that frame, and the player reads there what the graph gives (the
    columns, the traces). The row, the outcome and the tally wait for the
    next poll, which comes before the next trial starts (`v2_hold()`).
- **The origin** of a movement with no `origin` is the place of its `of`
  at the arm, or the place that a later recenter gives it (above, "A
  recenter"). An arm at a hit or a state's entry first takes the events
  before it out of sig.h (`v2_der_upto()`): its time is at or before `G`,
  so they are final. An arm later than the input waits until the events up
  to it are in (`v2_onset_arms()`): with a late role one at an onset (the
  movement's `from` is a stimulus, or the trial's first frame), and with
  every bound 0 one at the entry of a state that the lead rule starts up to
  half a frame early (`v2_state_arm()`). No later event comes before it, so
  the response's time, the exit's frame and the deadline do not change. A
  timed exit that the lead rule takes meanwhile does not wait for it, and a
  trial that ends in that frame makes the arm first, for the movements up to
  its exact end.
- The arm (`yrsp_arm()`) clears the collector's onset, but `$rt_s` and
  the deadline count from the `from` stimulus's onset (3.13). When that
  stimulus lands before the movements' `from` (for example at the
  trial's first frame, with the hold later), the player gives the onset
  back after the arm. Without it the window never gets an onset again,
  and a state that waits on the response never ends (`player_test`
  `t_v2_signal_from_first`, with `from` after the arm as its control). A
  `from` with no `on` that lands (a state left at its entry, so its steps
  do not land) opens no window: a state whose only exit is on the response
  then waits until the session's budget. That is the definition's, not
  the wait's.
- **A `from` whose `on` landed and lost** (experiment_format.md, beside
  F34): the frame has no onset, so the window cannot open there. A step
  that shows `from` while the response has not ended opens the window as
  usual.
  - With a `duration_s`, the deadline counts from the flip record of the
    frame where the first such `on` landed (`pl_v2_lost_due()`). So an exit
    on the response, the trial's end (F34), `after` (F35) and a movement
    response go on when they do with no press.
  - With none, nothing ends on that frame. The collector has no onset, so
    `v2_lost_next()` finds each press, release or movement that would end
    a window from the lost frame, and `pl_v2_lost_press()` offers it to
    the state of its time as a response's end: an exit on the response
    takes it, and the response is over. When the states reach `end` or
    the events are done, `v2_lost_over()` ends the response, unless an
    `on` of `from` still waits in the timeline. With late input such a
    press waits for the horizon, and `from` can show meanwhile. The
    window's own response then waits too (`pl_v2_lost_waits()`), and if
    the press takes an exit, `v2_lost_unopen()` takes the onset out of the
    result, so the row is that of input on time. A press that does nothing
    stays in the collector's log. When half the log is full,
    `v2_lost_drop()` takes the oldest presses out, up to one that is still
    held if the release counts, so that the window's presses have room;
    `n_early` still counts them.
  - The row is a `timeout`, which `requeue` sees as no response.
- A derived event that a run again changes after the player took it
  (at or before `G`) counts `arm_derived_stale`, and the guard stops: a
  report came later than its bound.

### What the data shows

- Exact: hit times, the `time` and `hit` columns, the sample traces, the
  response's times, and the `end_s` of a state row that a hit or a
  response ends.
- Later by up to the lateness plus a frame: a state's entry frame (the
  state rows' `frame`, `t_s`, `planned_s`) and what it shows. An until's
  wait has an entry frame too (rule 9 makes it a state, with no row of
  its own): the steps before it end at a time that the horizon must pass,
  and an until met at its arm is a hit that waits, so the steps after it
  land later too.
- Later by the lag of the entry frame it counts from: the `end_s` of a
  row that an `after_s` or an until's `timeout_s` ends (it counts from the
  row's entry frame or from the until's wait's), so a row whose own entry
  frame did not lag can end later. From there on the trial runs on a
  later clock: a timed exit can lose to a hit or a press that it beat
  with no late role, or win against one, and the trial's next states,
  outcome and response can differ. That is the cost of counting from what
  the participant saw (D20 rule 2).
- Later by up to the lateness plus a frame: `trials.csv`
  `time_elapsed_s`, since the trial's end lags as an exit does.
- The lag of the exit that started a visit: the poll time at which
  the player took it, minus its time (the visit's entry time). On a state
  row of `events.csv` it is `t_s` minus the `end_s` of the visit before,
  so the file has no column for it. A later `after_s` exit counts from
  the entry frame, so this lag moves it too. With `B` 0 it is under a
  frame.
- Later by up to the lateness plus a frame, beyond the end's own lag:
  the next trial's first frame, when the flush waits (above, "The
  trial's end"). Without that wait, a report stamped before a barrier
  that arrives after it is dropped, and the next trial reads a stale
  held value (the model's harness, 60 Hz, 10 ms late, seed 102928: the
  hand left the region 10 ms after trial 0's exit, and trial 1's entry
  arm found it still in the region, a hit the hand did not make).
  `player_test` `t_v2_barrier` holds the shape: at 60 Hz the reset at
  the horizon is the part that matters, at 500 Hz the flush's wait.
- In a real run, each "plus a frame" above is plus two frames.
  The player polls at the frame's start, up to a frame before the onset,
  and the input is complete to that poll's time `P` minus `B`.
- Exact: the frame traces. A frame row reads its items at its frame's
  record onset (3.7), and it waits until the input is complete to that
  time (`G` over every signal role reaches it). A row that reads at the
  record, a frame after the onset, misses the reports that are still
  late: at 500 Hz and 10 ms late, the five rows after a step of the hand
  read the place before it. `player_test`
  `t_v2_frame_rows_late` holds this, with the same samples on time as its
  control. A row can wait the largest bound in frames more; the queue is
  sized for it at load.
- Input before the trial's onset (the reset at `G + 1 ns`). The
  experiment's nodes take the reports stamped between `G + 1 ns` and the
  onset `T`; with every bound 0 they start at `T` from the held values.
  What reads them (measured at 60 and 500 Hz, 10 ms late, a
  sample 5 ms before `T` against one 30 ms before `T` and against
  the same samples on time):
  - No change: the sample traces (their rows are cut at `T`), the frame
    traces (they wait for complete input, above), and the stateless controls (`cursor`,
    `distance`, a `region`'s test without `speed_below`): their value at
    `T` and later is the held value.
  - Changes, open: a node with time state restarts at `G + 1 ns`, not at
    `T`. A `speed` (a `peak`, a `region` with `speed_below`) takes the
    step before `T` into its first `lag_s` after `T`, and a `peak` with
    no `from` keeps it (`peak` 10000 against 0). A `signal_lost` counts
    the silence from the last report before `T` (500 Hz: its hit 4 ms
    and 8 ms earlier than on time). The player cannot restart the
    experiment's nodes at `T` without a barrier there, and a barrier at
    `T` drops the late reports before it from the adapters (the stale
    hand of seed 102928). A fix needs ysp/sig.h: a trial reset whose
    barrier and whose restart of the experiment's nodes have two times.
  - A movement's origin (no `origin`): the format's is the last position
    fed before the arm (3.11, 3.13). With a bound above 0 the reports
    before `T` reach the collector through the trial's graph, so the
    origin is the hand's place at `T`. With every bound 0 the derived
    events of the polls between two trials go to no collector
    (`v2_feed_part()`: no trial's graph), so the origin would be the place
    at the last trial's end, and a hand that moved between trials would
    make a response at the trial's first sample (60 Hz, a step 5 ms
    before `T`: `go` at `rt_s` 0.0003; 500 Hz, 1 ms before: 0.001). So,
    when the reset is at `T`, the trial's start gives the collector the
    place that each movement's `of` holds at `T`, as the emit would
    have, before the arm (`pl_v2_trial_start()`).
    `player_test` `t_v2_move_origin`: a step 0.4 periods before trial 1's
    onset makes no response; its control, the step 0.4 periods after,
    makes one.
- Exact: a `{"signal": N}` column. With a bound above 0 it is read at the
  end frame's onset from its node's ring when the flush's wait is done
  (the input complete to the barrier), and the trial's row waits for it
  (`pl_v2_row_waits()`). Read at the end frame, with the input complete
  only to `G`, a report between `G` and the onset is not in it (60 and
  500 Hz, 10 ms late, a step 5 ms before the end frame: 0 against 100 on
  time; `player_test` `t_v2_signal_column_late`, with the samples on time
  and a step after the onset as its controls). With every bound 0 it is
  read at the end frame.
- Not exact, open: a `when` column's test (and a signal inside a `when`)
  reads the value at the end frame with the input complete to `G`.
- In `trials.csv`: `exit_lag_max_s`, the trial's largest exit lag;
  `late_frames` (sig.h's count of the trial's drawn frames that a late
  report changed).
- In `session.json`: `exit_lag` (`n`, `mean_s`, `max_s`) over the
  session's exits; `late_beyond_bound` per role (reports whose stamp was
  at or before the role's `C(r)` when fed: the bound is too small); the
  late counts in `sig_arms`.

### What still stops the guard

- `late_hits_voided`: only a hit the player took (final by the
  bound) that a later report voids, which means a report came later than
  its role's bound. A graph that is not the trial's (between trials, or
  another template's) gets every poll too, and no one takes its hits and
  derived events, but sig.h counts one handed out that a late report then
  voids. So the player hands them out only up to `G` over every role
  (`v2_feed_part()`). Taken all at once, a hit of the ended trial's
  control, held past `G` at the trial's end, comes out between trials,
  and the hand's late report voids it (the model's harness, 500 Hz: seed
  100308 at 20 ms late, 100162, 100601 and 100823 at 40 ms, those and
  100045 and 100572 at 60 ms; `player_test` `t_v2_ended_hits`).
- `late_far` (a report later than the window, `catchup_ns`), `late_full`,
  `late_off`, `late_unverified`.
- `hits_lost` and `derived_lost`.
- A hit or a derived event that comes out at or before a horizon that
  the player already used, counted in `late_beyond_bound`: only in a
  template that waits (a role that feeds it has a bound above 0). With
  every bound 0 such a hit is an arm ahead of the input, and it loses by
  rule 4 (the model's harness, 500 Hz, no lateness, seed 100619;
  `t_v2_beyond_bound0`).
  The claim is good for a hand at rest too: before the player takes hits, the
  graph runs to the horizon (`v2_hits()`), so a hold that ends by then is out.
- The arm counts: `hits_retracted`, `rows_stale`,
  `derived_stale`, and the fallbacks `past_pinned`, `past_far`,
  `past_full`, `past_off`, and `unverified`.
- Not: `late_frames`, `late_barrier`, and the per-role
  `late_beyond_bound` of reports fed (counted, in the data).

### Format 3.11 rule 4

Rule 4 feeds each event, drains its hits and takes an exit before the
next event. Under the wait the player takes exits at `G`: it feeds a
poll with `ysig_feed_n()` in parts, drains the hits up to `G` and takes
them by time. With every bound 0, `G` is the poll's time, and the two
orders must give the same results (the check of the proposed 3.11 rule 4
note: sig.h's reference oracle in tests (`tests/adapt/sig_arm_ref.c`,
its `SIG_ORACLE_FEEDN` mode) and the model harness, each fed per event
against batched).
With a bound above 0 they differ by design: rule 4's "a report that
arrives in a later poll with a time before a taken exit does not undo
it" does not arise, since no exit is taken before its time is
complete. Fed both ways, the examples give equal data but for one
diagnostic count ([Fed one event at a time](#fed-one-event-at-a-time)).

### Late input: open

- On time, an `after_s` exit can win over the exit on a movement that is up
  to half a frame earlier. The lead rule takes the timed exit on the frame
  before the movement's report comes, and a later report does not undo it
  (3.11 rules 2 and 4). `--sim`, the Linux desktop, 2027-01-01, movements 0
  to 12 ms before the exit: 28 of 150 trials at 60 Hz, 2 of 150 at 500 Hz.
  With late input the exit waits, and the movement wins. A region's hit
  loses to an `after_s` exit in the same way.
- In a real run, a role with a bound of 0 can stop the session on the guard:
  the graph runs to the frame's onset, and a report from between the poll and
  the onset then takes a hit back, or comes after a later hit's exit.
  `--sim`, generated sessions with a key response, 60 Hz and the poll 12 ms
  early (`--test-poll-lead 0.012`): 12 of 400 stop, and 17 take another
  exit. 60 and 500 Hz and 1.5 ms: 3 and 4 of 800. A raw mouse has 4 ms by
  default, and waits.
- Two hands late by different times, and an exit on a response of either: the
  state can end at the later movement. `--sim`, 60 Hz, the poll at the onset,
  a movement of one hand at 0.020 s, 20 or 33 ms late, and of the other at
  0.030 s, on time or 4 ms late: `rt_s` is 0.020 and the state's end 0.030 s. With
  equal lateness, or the first hand the less late, it ends at 0.020 s. The
  row's response is right in each.
- The lead rule lands a state's first `recenter` up to half a frame before the
  state's entry time. On time, the region of the last state's exits is armed
  to that time and still sees the recentered hand. The exit is taken, but the
  region's hit counts as its `time`, and a movement from that region opens
  there. `--sim`, generated sessions: 2 of 1,800.
- With every bound 0 and a poll before the onset, a movement with no `origin`
  from the trial's first frame is measured from the place at that poll, and
  a deadline between a poll and its onset can end the response and still keep
  a movement before it. `--sim`, 1 px each ms: the reaction time is short by
  the lead, 2 ms of 9.6 at 1.5 ms and 9 ms at 12 ms. A raw mouse has 4 ms by
  default, and its movements wait for the input.
- With every bound 0 and a poll before the onset, a movement after the last
  poll and before the trial's exact end is lost when nothing else ends the
  window. `--sim`, 60 Hz, 1.5 ms: a movement at 0.0992 s in a trial that ends
  at 0.1 s. At 0.0980 s, or with a bound of 4 ms, it is the response.
- A hand that has sent no report in the session has no place: the first report
  is the origin, also after a `recenter`. `--sim`: reports of 12 px at 0.0205
  and 0.0305 s and an `onset` of 10 give 0.0305 s. With a report at 0 s it is
  0.0205 s.
- A `peak` whose `from` names a state (format 3.7) fails at the session's
  start: "a peak's from 'b' is no control, stimulus or state". The player
  makes no gate channel for a state. Use a stimulus that the state shows.
- A hold that runs in a region as a recenter moves the hand out of it does not
  end until the hand's next report (ysp/sig.h: a detect sees the point at its
  next value). A raw mouse at rest sends none, so the hold is met. `--sim`:
  `stay_s` 0.1 and a recenter to 80 px outside after 0.05 s, with no report:
  a hit at 0.1 s; with a report each ms: none. In the same way a hand at rest
  that a recenter moves into a region that is armed already gives no hit
  until it reports: a state with the recenter after a `wait_s`, and the
  region in its own exits. In the next state's exits, or after an `until`,
  it does.
- With late input, a recenter that an exit at or before its step's time
  should have stopped has landed by then, and the hand stays there. The next
  state's controls arm at the exit, where the hand was, but for an exit at
  the recenter's own time on a frame's onset: that arm finds the recentered
  place. `--sim`, 500 Hz, `{"after_s": 0.05}` and a recenter after
  `{"wait_s": 0.05}`.
- On time, an exit on the response can end a state late when the state has an
  `until`: the steps before the `until` end by the lead rule, and the exit is
  not before that end (F39, docs/experiment.md). `--sim`, 60 Hz, `[{"on": "s"},
  {"wait_s": 0.0566}, {"until": "u"}]` and a movement at 0.0531 s: `rt_s` is
  0.0531, and the state ends at 0.0566 s. At 4 ms late it ends at 0.0531 s.
- A frame that takes much longer than a period can fill the window's logs or
  leave the window, and the session stops on the guard. `--sim` with frames
  left out in a test build, two raw mice 4 ms late: at 8 kHz, 70 ms runs and
  100 ms stops at 60 Hz, and 20 ms runs and 50 ms stops at 500 Hz. At 1 kHz,
  900 ms and 500 ms run.
- A sample trace has a row for a report stamped at the trial's first onset,
  to the ns, with a late role. On time it has none.
- On time with two hands and a key response, a hand at rest in a region as a
  state starts gives its hit at the entry time after the other hand's next
  report is taken, so a later hit of that hand can win. `--sim`, generated
  sessions: 12 of 1,830. A template with a movement response and a late role
  do not have this.
- A `from` region in a state that the trial enters twice opens a new window
  at each of its hits, and a response given after the first is lost. The arm
  empties the collector's log.
- A flip record that comes 5 to 8 frames later than in `--sim`, or never,
  stops the session on the guard at 60 Hz, when the exit on a movement starts
  a state that arms a control (`--test-onset-delay`: 6 of 9 trials at 5
  frames, 9 of 9 at 6 to 8 and at no record; at 500 Hz only at no record).
  The exit is taken when the onset is final, and its time is then before
  sig.h's window. From 3 frames on at 60 Hz, a later hit can win over the
  movement.
- In a session with a late role, a template whose own roles are on time does
  not wait for a movement between the trial's last frame and its exact end
  ([The response window](#the-response-window)): the movement is lost.
- A state with many exits on controls drops frames when it starts at a
  hit, with input on time too: each of its arms is in the past and runs the
  window again. The worst frame of a state change, two hands at 1 kHz, the
  Linux desktop, `--sim`, 2026-12-31: 16 exits 1.3 ms, 32 exits 9 ms, 40
  exits 15 ms, 100 exits 143 ms. At 8 kHz: 7, 39, 55 and 402 ms. Controls
  that no exit names arm at the trial's start only, and cost less than
  2.3 ms for 250 at 1 kHz.
- Late input makes each armed control cost more in every frame, also one
  that no exit names. At 500 Hz, two hands at 8 kHz, 30 such controls 4 ms
  late are over the 2 ms frame in almost every frame. Median (p99) of the
  frame work, `--sim --measure`, CPU 2, the Linux desktop, load 0.5 to 1,
  2027-01-01, three runs each, within 1% of each other in the median at
  4 ms late:

  | Controls | 8 kHz, on time, us | 8 kHz, 4 ms late, us | 1 kHz, on time, us | 1 kHz, 4 ms late, us |
  |---|---|---|---|---|
  | 30 | 25 (32) | 2,239 (2,345) | 5 (7) | 73 (80) |
  | 40 | 34 (42) | 2,960 (3,100) | 6 (9) | 96 (104) |
  | 100 | 109 (124) | 7,317 (9,419) | 17 (24) | 237 (300) |
  | 250 | 336 (371) | 18,346 (20,000) | 49 (71) | 617 (1,100) |
- More than 32 `until` steps in a row on one control that are met at one
  time stop the session on the guard (`unverified`): sig.h orders 32
  groups of calls at one time.
- A press at the same nanosecond as a state change that arms one control
  twice, with late input, stopped 1 of 6,000 generated sessions on the
  guard (`late_unverified`); 1 ns to either side it runs.
- With a late role, a hit at the same nanosecond as a press goes first,
  also when the response's exit comes earlier in the list (rule 4).
- A hold that a still input of one role ends is found at the frame's
  settle, so in one poll a later hit of another role's control goes
  before it.
- At 500 Hz, one frame in about 400,000 of 1.7 to 1.9 ms, with no late
  input too, at a different frame each run: not explained.
- `--sim` writes its rows in place on the frame thread; `--measure` takes
  them out of the frame work. A real run queues them to the writer.
- No test fills sig.h's queues, so no test shows that a lost hit or
  event stops the guard.
- `catchup_ns` from two periods is not reached in `--sim`: an exit there
  arms less than `B` plus one period back.
- Fed one event at a time (`--test-feed-each`), the bimanual example at
  60 Hz and 10 ms late counts more `late_frames` than fed in parts
  (39,534 against 39,530; [Fed one event at a time](#fed-one-event-at-a-time)).
  A diagnostic count; every exit, time, outcome and value is equal.

## Explanation: signal roles on a rig

G18's player part (devices_spec.md 11.2, "The signal block", build order
step 2). The decisions: a mouse is bound by a click,
an adapter is a named preset, display units convert through the
profile's `view`, and a removed mouse is replaced by a click.

The checks run at load, in the host's `sigrole()`, before a window or a
device opens. Once a frame, at the frame's start, the player drains the
screen's queue (`pl_v2_poll_screen()`): a role's raw mouse samples go to
its graphs, every other input to the collectors. The poll's start is
`P`, the time to which input is known. A raw mouse's bound is 4 ms by
default. Each choice, with its reason and evidence, is a row of
[Decisions: signal roles on a rig](#decisions-signal-roles-on-a-rig); the
lateness and cost runs are in
[Signal roles on a rig, measured](#signal-roles-on-a-rig-measured).

## Explanation: gaze roles on a rig

signal_spec.md 15.5 (a gaze-contingent window) on the player, gap G18's
eye part. The profile's side is docs/device.md, "The signal adapters".

An eye signal names a device role of the definition, and the player reads
that role's tracker: ysp/eye.h's reader pushes each sample of a valid eye
through the screen's input bridge, and the frame's poll routes it to the
role's graphs, as it does a raw mouse's. A lost eye sends no sample, and
`signal_lost` reads the silence. A real tracker needs the profile's
`late_s`; the mouse emulation has 4 ms by default. Each choice, with its
reason and evidence, is a row of
[Decisions: gaze roles on a rig](#decisions-gaze-roles-on-a-rig); the runs
are in [Gaze roles on the mouse emulation](#gaze-roles-on-the-mouse-emulation).

## Explanation: two hands

A two-mouse definition at 60 Hz with 1 kHz samples (`repro_unv`): roles
lh and rh, both relative; state a exits on a hold region of lh
(`stay_s` 0.1155), and b exits on `far` (lh), on `farr` (rh) and on
`after_s`. The hold ends between samples, so the lh sample after it
finds the hit, and the player arms both hands' controls at the hit's
time. rh's sample at the same time is not fed yet.

sig.h puts a group in a class by its footprint (docs/sig.md, "Late
input"). `far`'s group reads lh, whose input has reached the hit's time:
the group is past, and the lh sample that made it past is its `L`.
`farr`'s group reads rh only, whose input is earlier than the hit's
time: the group is ahead and waits (rule 3). rh's next sample, or the
next frame (a frame meets every footprint), lets it in at its place,
and the header decides it there, exact. So a past group always has its
`L` in R, and no group is pending.

The player's guard reads sig.h's counts after each past arm, at a
state's end, after each frame's input and after the flush at a trial's
end (`v2_guard()`). The waiting arm adds to none of them. When b exits
at its entry (an exit on a region of lh that the hand is in already),
`farr`'s arm still waits. The exit's disarm is later than the arm, so it
lets the arm in and ends it (rule 3); it does not cancel it. An arm that
still waits at a trial's flush is cancelled there and counted in
`arm_ahead_cancelled`, which is not a fallback, and the guard does not
read it. The options are in
[Decisions: two hands](#decisions-two-hands).

## Explanation: a display faster than 60 Hz

At 500 Hz a frame is 8.3 times shorter than at 60 Hz, so a limit counted
in frames that covers a span of time covers 8.3 times less. The player
states such limits as times, and converts them to frames of the display's
period, rounded up: `PL_OUT_WAIT_NS`, `PL_END_DRAIN_NS`,
`PL_RECORD_LAG_NS`, `PL_LEAD_IN_NS` and the sound's lead
(`PL_SOUND_LEAD_NS`). sig.h's window is a time too (`catchup_ns`), and its
logs are sized from the fastest raw mouse. Each limit, with what runs
short when it is counted in frames, is a row of
[Decisions: limits counted in frames](#decisions-limits-counted-in-frames).
The 500 Hz runs use `--sim --sim-hz 500` (2 ms frames). A `--sim` run
gives no timing tier: a 500 Hz display's tier needs a photodiode run on
it.

Counted in frames on both sides (a flip record's lag), so not changed:
`V2_STATE_ROWS`, `PL_PENDING_ROWS`, `PL_FRAME_RING` (256 frames, 512 ms at
500 Hz), `PL_RDK_STEPS` (a flush every 128 ms). A per-frame capacity gets
easier: `PL_DEV_RING`, `PL_EVENT_QUEUE`, `PL_WALK_PER_FRAME`.

In ysp/screen.h (a real run only):

- GLX_OML gives up on a swap's event 4 periods past its target
  (`yscr__glx_acquire()`): 67 ms at 60 Hz, 8 ms at 500 Hz. A later event's
  frame completes as OCCLUDED with an estimated time.
- `YSCR_MAX_DONE` (16 records a `begin()`): a stall of 267 ms at 60 Hz, 32
  ms at 500 Hz, drops the oldest records. ysp/screen.h counts them
  (`f.done_lost`, since the open); the player does not read the count.
- `YSCR_MAX_JOBS` (16 trigger jobs in flight): 32 ms of codes on every frame
  at 500 Hz. A job with no room is dropped and counted in the screen's
  `trig_lost`, which no call returns; `yscr_trigger()` had returned OK. A
  bound device then sends no record, so the row counts the code failed after
  `PL_OUT_WAIT_NS`; an unbound role's sink counts the firings.
- The sync guard's window of 64 flips: 1.07 s at 60 Hz, 128 ms at 500 Hz.

## Decisions

One table, in groups by topic. "Measured" gives the number behind a
decision, with its machine and conditions, or why none was measured. The
Decision column gives the choice and its reason. "The model's harness"
is `tests/model/diff.py`, which runs generated definitions on the player
and on the reference model (`tests/model/v2model.py`) and compares the
rows; "at a GAP" marks a mismatch where the format leaves the behavior
open.

### Decisions: lowering

| Option | Measured | Decision |
|---|---|---|
| D8's node hash | Not measured: the format is silent; a reading | SHA-256 of `ysp-node-seed\0`, `S` (little-endian), the path, `\0`, then the iteration of each node of the chain as u32 little-endian; the first 8 bytes, little-endian. Iteration = starts of that node within one run of its parent, so a skipped node counts and moves nothing else |
| Which node instance a method is | Not measured: the format is silent; a reading | One per session. Two leaves that name one method continue one staircase |
| A channel's value at a trial's start | Not measured: the format is silent; a reading | Every visibility 0; every driven property at the trial's evaluated value (`ytl_open()` with `desc.initial`). A trial cannot inherit the last one's tween |
| A property that depends on the response | Not measured: the format is silent; a reading | Applied when `after` is built (`pl_value_after()`), per 2.7 |
| A stimulus key that varies per trial on `rdk`: `count`, `w`, `aperture`, ... | Not measured: the format is silent; a reading | Refused: the field is opened at load |
| `mark` named `end` | Not measured: the format is silent; a reading | An ordinary mark; the trial's end uses the code `0x7fffffff`, so no name collides |
| `visible` as a key | Not measured: the format is silent; a reading | Ignored: a stimulus that no step shows is never drawn; a shown one's channel owns its visibility |
| A stimulus's keys at a trial start | Not measured: the format is silent; a reading | Only the stimuli the running template touches, since a key can name a variable of another template's leaf only |
| `edge` on `rdk` | Not measured: the format is silent; a reading | `yrdk_desc.edge`; gfx's dots keep their default edge |
| A leaf with tracks and a table, whose template reads a column on a track trial | Not measured: the format does not forbid it | The run stops at that trial with a named error: a track trial has no row. A finding: the format does not forbid it |
| `$outcome` with no `key_answer` | Not measured: the format is silent; a reading | `responded` (ysp/experiment.h checks lookups against it); `correct` empty; `ytr_update()` gets the choice index |
| A `0` to a log10 method | Not measured: the format is silent; a reading | `method_value` is floored at `1e-4` before the log, in a log domain (`scale log10` or stair `step_type` log or db), as the C program does. The format has no key for this |
| `loop.until_accuracy` | Not measured: the format is silent; a reading | Correct over all trials of the iteration (timeouts count against it), `0` when none ran |
| Trigger codes | Not measured: the format is silent; a reading | `0..255`, the width of a port byte; another value stops the run |
| A stimulus shown more than once in a trial | Not measured: the format is silent; a reading | `_onset_s` is the first onset, `_offset_s` the last offset, and `_frames`, `_dropped`, `_tier`, `_flags` cover every shown frame. D10 was silent |
| A key that depends on the response, on a property a step drives | Not measured: the format is silent; a reading | Stops at load with a named error: the channel writes the field every frame, so the key would have no effect |
| A `from` that an `if` leaves unshown on a trial | Not measured: the format is silent; a reading | A named error at that trial's start, because the response could never end |
| A tree where no leaf can run (every leaf under an `if` or `unless` that a literal or a session field makes false, or zero repetitions) | Not measured: the format is silent; a reading | Refused at load |
| A loop or repetition over leaves that a run skips | Not measured: a frame budget | Tree steps are spread over frames (4096 a frame); the walk has no step limit, and each yield frame draws nothing |
| Leaf runs in one session | Not measured: a memory bound | No limit. `node_seeds` lists the first 65,536 leaf runs and `node_seeds_unlogged` counts the rest, so the log's memory is fixed. A seed the log does not list re-derives from the session seed, the node's path and its iterations (D8) |
| An RDK's steps file | The Linux desktop, `--sim`, Release, 2026-11-09: four 200-dot RDKs that flush in one frame took 11.5 ms of frame work with buffers of 4,096 steps, and 219 to 373 us with 64 ([RDK flush cost](#rdk-flush-cost)) | No limit on a trial's length, a response with no deadline included. Each RDK has a buffer of 64 steps (about 1 s at 60 Hz); a full buffer goes to `streams/<name>.csv` in the frame it fills and the trial goes on, numbering its steps on. A run whose buffer flushes every 7 steps writes the same stream and `_digest`, `_updates` and `_seed` as one that never flushes (`player_test.py`, two 300 s trials). A flush costs about 0.70 us per step, so about 45 us per RDK at 64 steps |
| Column text | Not measured: a memory bound | Each text column holds the longest value known at load (at least 64 bytes); a value longer than 4,096 bytes is refused at load |
| An array in `vars` or `data` | Not measured: the format is silent; a reading | Written to its column as one JSON array, numbers in canonical form: `[1,0,0.5]`. A stimulus key reads it as its value |
| A key held past its trial's end | Not measured: the format is silent; a reading | The release goes to the collector that saw the press, in any later trial or template, so the next press counts |
| A frame with no trial (before the first trial, between trials, a yield frame) | Not measured: the format is silent; a reading | Draws nothing |
| A stimulus left on at a trial's end | Not measured: the format is silent; a reading | `<s>_offset_s` is the onset of the trial's last frame |
| One node with the same name in `vars` and `data` | Not measured: the format is silent; a reading | Refused at load |
| `requeue: no_response` on a trial that never gets a response | Not measured: ysp/trials.h's history bound | The trial requeues until ysp/trials.h's history of 4,096 trials is full, then the session stops with a named error that gives the session trial, the leaf's trial and the number of requeues. A real session would need about 4,000 timeouts in a row on one leaf; the operator can stop it sooner. The rows written before the stop stay in the data set |
| A leaf `loop` pass that gives no trials (its track is done) | Not measured: the format is silent; a reading | Ends the loop: no accuracy can change without trials. Each reopen of a looping leaf also counts as a leaf open in the per-frame walk budget, so a frame yields as the walk does |
| Container starts in one session | Not measured: a bound on blank frames | The loader bounds them from repetitions, table rows and `loop.max`: each start is a walk step, 4096 a frame. A tree that can start its containers more than 10,000,000 times (about 40 s of blank frames at 60 Hz) is refused at load |
| A table column in one leaf and a `vars` name in another | Not measured: the format is silent; a reading | One column, as for a jitter in one leaf and a text in another: each leaf's row writes its own value, and a column whose leaves give different types holds text (a duration as its exact decimal) |
| A channel's trace | Not measured: a test option | `--trace-channels FILE` writes every channel per frame: a test's view, off by default |
| A trial row's timing columns | Not measured: follows from when flip records arrive | Written when their frames' flip records arrive (a pending-row ring), so `<s>_offset_s` of a stimulus turned off at the trial's last frame is known |
| `--sim` triggers | Not measured: a determinism rule | The screen's trigger channels are real (`yscr_trigger`, worker thread); the sink counts firings, and the data takes the deadline (the planned vblank) as the write's time, because a real write's start would differ between two runs |
| A required role unbound in `--sim` | Not measured: a design rule | The participant and the sink stand in for the device (the check runs against a real run's rig) |
| `display.min_tier` on the simulated display | Not measured: a design rule | Flags frames (`BELOW_TIER`); the display is not refused |
| `display.min_tier` in a real run | Not measured: a design rule | Refuses the start when the lead-in's blank frames (0.5 s, 30 at 60 Hz) before the data set opens are of a worse tier (`caps.worst_tier`; open's settle frames are judged but not counted, so the player shows its own). Every flip of the session is flagged `BELOW_TIER` as in `--sim` |
| An input role that the rig does not bind | Not measured: a design rule | The keyboard when it lists the family `keyboard`; else unbound (a required one refuses the start). The rig's families have no keyboard, so a keyboard role needs no binding |
| A role's `min_tier` | Not measured: a design rule | A real start is refused, naming each role, when a bound role's tier is worse than its `min_tier`; UNKNOWN counts as worse. The check runs before any device or the display opens. The tier is the rig profile's rule (`yrig_source_role()`), so a keyboard and every output role are UNKNOWN today (How-to: give a keyboard a tier). `--allow-below-tier ROLE[,ROLE]` starts anyway for those roles only and `session.json` says so. `--sim` writes a line on stderr only |
| The response kind in a real run | Not measured: a design rule | The binding's: a device role's choices are its `buttons` (box events, control = the button's code); a keyboard role's are key names. `--sim` keeps the first family's kind |
| An any-key response in a real run | Not measured: a correctness rule | Hears its role's kind only (`yrsp_desc.kinds`): a click that brings the window to the front is no response |
| A response's `trigger` on a device role | The Linux desktop, a real run, 2026-11-10 ([A real window](#a-real-window)): the oddball's response on a LINE board emulated on a pty pair, 16 trials, Release, GLX_OML full screen: write start minus the press, p50 37.1 us, max 90.1 us. An earlier draft run the same day: p50 66.5 us, max 93.9 us; a run with the pty pair's copy in Python: p50 79.8 us, max 110.4 us | A `ydev_rule` on the role's reader thread, its output the trigger role's device. Its codes are fixed when the device opens: the code must be a number or a lookup by `$response` of numbers, and every template that responds on the role with a trigger must give the same choices and codes, in any order, and the same fires a trial (`response_ends_trial`, `max_responses`); else the start stops, naming both, before any device or the screen opens. A template on the role with no `trigger` runs with the rule disarmed, so its presses send nothing; the rule is disarmed at each trial's end. A rule's record goes to the trial whose arm its press follows. |
| A response's `trigger` on a keyboard role | The Linux desktop, a real run, 2026-11-10: the write on the frame thread took 2.7 to 8.9 us on the pty TriggerBox (28 writes). No XID was measured | `ydev_out_mark()` from the frame loop when it sees the response, up to a frame after the press (2.6). The write runs on the frame thread; ysp/device.h says an XID output can wait up to 2 ms for a timer query, which a 16.7 ms frame holds. No XID was measured |
| When a response ends | `ended_early.c`, a 60 Hz probe of ysp/response.h in the player's frame order, machine not recorded, 2026-11-10: with a landing a frame late and a press 5 ms after the plan, a window that ends against the plan's onset ends with no response (ENDED_EARLY); a window that waits for the flip record keeps it open and the press is EARLY ([Decisions: the wait for the flip record](#decisions-the-wait-for-the-flip-record)) | Only once the landing frame's flip record is in, shown or not (`yrsp_set_wait_final()`, ysp/response.h), for every response; a safety net of 1 s from the onset if no record comes. The row's response columns are the final result's. If the live result `after` was built from named another response (a box's report read late with an earlier stamp, or the safety net), `rsp_flags` has 0x8000 (`PL_RSP_AFTER_LIVE`, the player's bit) |
| The collectors | Not measured: a correctness rule | One array, one collector per template with a response; `yrsp_feed_screen()` gives every one every input, between trials too, so none misses a release |
| Where a real run's data is written | The Linux desktop, a real run, 2026-11-10: on ext4 a row's `write()` from the frame thread blocked one frame for 17.8 ms while the kernel wrote the file back; none on tmpfs ([A real window](#a-real-window)) | A writer thread (`yrt_worker`, SCHED_OTHER) takes each frame's records, events, stream steps and rows from a queue of 8192 writes, every 2 ms. The frame thread only stores the queue's end: it takes no lock of the writer's, so a SCHED_FIFO frame thread cannot wait on a SCHED_OTHER writer. `--sim` writes in place. A row reaches the OS within 2 ms of being final |
| A real run's first frame | Not measured here: ysp/gfx.h, PRIME | The lead-in's blank frames come first, off the data set: a frame after a long setup is often late (ysp/gfx.h, PRIME) |
| Drop every step of a state that an instant exit leaves | The model's harness, the Linux desktop, `--sim` at 60 Hz, seeds 0 to 499, 2026-12-29: 63 of 500 definitions differ from the model, 57 of them at no open point of the format. An `off` or a `flag` in such a state went with no message | Not used: D20 rule 5 says that the steps land. With the steps at the entry time landed, 0 of 21,000 definitions differ outside the open points (60 and 500 Hz, input 0 and 10 ms late, one and several presses) |
| A state's tweens in the timeline: posted with the state's table; the same, and a tween that no frame has reached posted again at the state's end after a jump that is due; or kept in a list per channel and each posted for the frame that starts it | The Linux desktop, `--sim`, 2026-12-31: 32,000 generated trials (8,000 at each of 60 and 500 Hz, and 8,000 more at each with input 20 ms and 5 ms late), one property, each frame's value compared with one computed from the format's rules. The trials have two to six states with jumps, tweens, `delay_s`, `wait_s`, a backward `at_s`, three eases and an `until` met as it arms (input on time only), left at a steps' end, at once, by a timer or by a hit. With the table: 5,154 trials differ. Posted again: 1,553. A list: 1, which is the limit with late input above. Not generated: an `until` that a later hit ends, an `until` with late input, a response's exit, `max_visits`, a cycle, a value form, two controls in one state and an events template (`t_v2_last_change` has the events template and a `max_visits` cycle) | A list. The timeline replaces a waiting tween that no onset has reached, so with the table the next state's table removes a change that no frame has drawn. Posted again, a tween that waits for its `delay_s` still goes, and a step that never starts still stops the property. ysp/timeline.h does not change: that a second tween replaces one not started is its rule, and it cannot know that a frame is about to come |

| Which hits a template with no late role takes: every one that sig.h has queued, or those up to the graph's input time | The Linux desktop, `--sim` at 60 and 500 Hz, input on time, 2026-12-31: generated sessions with parts and exits a fraction of a frame apart. Every one: the guard (`late_hits_voided`) stopped 11 of 5,000 at 60 Hz and 12 of 4,998 at 500 Hz. Up to the input time: 0 of 6,000 and 0 of 5,998, the same sessions among them | Up to the input time |
| The timeline calls for a frame's tweens: one `ytl_run()` for each block of a property's tweens, or one for each pass over the channels | [Frame work of the version 2 examples](#frame-work-of-the-version-2-examples): 80 tweens a visit, 310 against 37 us (p50); 200, 1,680 against 126 us | One a pass. Each call reads the whole key arena, and the check that one failed op posts nothing covers the whole pass |
| The order of steps on a channel past a prune: an event on each channel that never lands, so the timeline keeps the time of the last; or the last one noted at the prune and put back before an older step | The Linux desktop, `--sim` at 60 Hz, 2026-12-31, 1,200 visits a trial with 200 `on`, `off` and `set` events each, p50: 73 us and 53 us | Noted and put back. Every event is inserted before the ones that never land, which moves them |
| The steps that a visit's exit, found later, took: out of the timeline one at a time, or in the pass that prunes at the exit | The Linux desktop, `--sim` at 500 Hz, 2026-12-31, p99 of the frame work, which is the exit's frame. 240 landed steps: 1.33 ms and 0.06 ms. A state of 20 `until` parts with 200 steps each: 2.14 ms and 0.06 ms | In the pass. Only a channel where another event waits takes them one at a time: it keeps the time of its last event past a prune |

### Decisions: which device a role used

| Option | Measured | Decision |
|---|---|---|
| When `session.json` gets the identity | Not measured: a design rule | At the start, in `devices`. The player waits until each box is RUNNING before the data set opens, so the pin is set. The pin does not change in a session: a reconnect takes only a port that matches it. A session that crashes still names its board, as `edf_host_file` does for the tracker's file. `devices_end` has the counts at the end: a box's `texts_lost`, the trackers' and VPixx devices' counts |
| A reconnect | Not measured: a design rule | Its `port` and `key` rows in `events.csv`. A board with a serial number can come back in another USB socket: its location and OS name change, its pin does not. The rows give each open's port and key with their time |
| Where the text records go | Not measured: a design rule | `events.csv`, kind `device_text`. As the tracker's TEXT records (`eye_text`): one row a text, in the drain's order, with the role and the time. A text is a few rows in a session (one set an open, one `refused` row a change of reason), so a file per role, as `streams/<role>_clocks.csv`, would add a file for few rows. The clocks stream is a table of numbers once a second, which a CSV of its own fits |
| Joining | Not measured: a design rule | One row a text. device.h cuts a text into records of 36 minus the word's length characters (33 for `key` and `pin`, 29 for `refused`, 28 for `xid mode`) and ends it with a shorter record, empty when the text fills its last record. Each record has the text's number (its instance's count of texts, modulo 256) and its index in the text. A record joins the text that is joining only with the same word, the same number and the next index. A key can have 300 characters. The row's time is the first record's: each record of a box has its own time |
| `mark` texts | Not measured: a design rule | Not written. No player call gives `ydev_out_mark()` a text. A mark's records come from the caller's thread, between the reader's records, so they do not end a text that is joining |
| The other records (STATE, GAP, GARBAGE) | Not measured: a design rule | Not written. A STATE or GAP record of the role ends a text that is joining. The refusals say why a role does not run again; the state changes and the loss's gap are in the device's own log only. The reader thread writes STATE and GAP between texts, never inside one. OUT and `mark` records come from other threads (the frame thread, the trailing-edge worker), so they can come between a text's records and do not end it |
| A ring loss | Not measured: a correctness rule | `flags` 2 on each text with a record missing, from the records' numbers. A text with all its records has `flags` 0. A text gets `flags` 2 when its first record has an index above 0, when an index is skipped, or when its end does not come before another text of the role, its STATE or GAP record, or the session's end. Where the LOSS record falls in the drain does not say where the gap is: a stalled producer stops the drain while the ring holds later records (ysp/rt.h, "A STALLED PRODUCER STALLS THE DRAIN"), and a refused push adds to the count after it frees its claim, so a drain can give records pushed after the refusal before the LOSS that counts it. A rule from the LOSS's place fails both ways; the numbers do not depend on it. A text whose records are all lost has no row, but the numbers of an instance's texts are consecutive from 0: a skipped number adds to the role's `texts_lost` in `devices_end`, and the next text gets `flags` 4 (not 2, which says the text itself misses a record). A text lost after the role's last text is not seen; `device_ring_lost` above 0 says that a loss happened. Numbers repeat after 256 texts: 256 texts lost in a row count as none, and a text whose end is lost and the 256th text after it, of the same word, starting at index 1, would join. One open writes 3 to 5 texts, so that is every record of 50 or more opens |
| An early end (an error) | Not measured: a design rule | The ring's last records of every role that writes to it (boxes and VPixx devices), the texts still joining, `devices_end` and `device_ring_lost` are written. With no tracker, `pl_close()` drains the ring into `events.csv` while the data set is open, as a normal end does: a VPixx output that waits for its marker is written with the write's times. `devices_end` and `device_ring_lost` are written before the drain and again after it: an early end from a failed `events.csv` write fails again in the drain, and they stay. A `devices_end` that the normal end wrote before it closed the trackers is kept: the early end would write the closed trackers' state over it |
| Texts longer than 295 bytes | Not measured: a buffer bound | Cut, `flags` 1. The writer's side buffer has slots of `PL_WQ_ROW_BYTES` (296). A key and its word fit unless the key is longer than 291 characters: a 63-byte serial number and a 31-byte location with most bytes escaped |

### Decisions: pl_check()

| Option | Measured | Decision |
|---|---|---|
| The stand-in calibration: made by each call, or given by the caller | The Linux desktop, Release, 2026-11-18 ([pl_check()'s time](#pl_checks-time)): afc2 (calibration required), median 29.7 ms with `cal` `NULL`, 3.4 ms with `cal` given. `perf`: 90 % of afc2's time in the derivation of a calibration (`ycol__cal_derive()`) | `pl_check_desc.cal`: the caller makes the stand-in once with `pl_check_nominal_cal()` and gives it to each check; `NULL` makes it on each call |
| A calibration for the check's gfx | The same machine and run: with the stand-in given to the gfx too, afc2's medians were 49.5 ms (`cal` `NULL`) and 36.8 ms (`cal` given); the gfx's check of it (`ycol_cal_check()`) cost 20 to 33 ms | None: the gfx draws nothing in a check. The player's own color context (a Michelson contrast) still gets the stand-in |

### Decisions: the wait for the flip record

| Option | Measured | Decision |
|---|---|---|
| A window that ends at the first press valid against the plan's onset | `ended_early.c`, a 60 Hz probe of ysp/response.h in the player's frame order, duration 0, machine not recorded, 2026-11-10: a landing a frame late and a press 5 ms after the plan, or an onset 40 us after the plan and a press 20 us after it, end the window with no response (ENDED_EARLY). In the player on `--sim` (`--test-plan-early`, a plan one frame, 50 ms or 100 ms early): `rsp_flags` 132 (ENDED_EARLY), `after` 16.7 ms after the onset, and a no-deadline trial with no response ([The wait for the flip record](#the-wait-for-the-flip-record)) | Not used: a window with no deadline must end with a press (ysp/experiment.h's guarantee) |
| Every window waits for the landing frame's flip record (`yrsp_set_wait_final()`) | The same probe and runs: the press is EARLY and the window stays open; with a deadline of 1 s the row is a timeout with no ENDED_EARLY, and `after` starts 1.0 s after the final onset; with no deadline a press 5 ms after the final onset is the response | Used, for every response. The cost: `after` starts at the record's arrival, one or two frames after the onset |
| The wait's safety net: 4 frames, or 1 s | Not measured: a record on GLX_OML comes 1 to 2 frames after its vblank, also for a frame shown frames late, so a landing frame 3 or more frames late passes a bound of 4 frames before its record | 1 s from the onset (60 frames at 60 Hz). It fires only when records stop |

### Decisions: late input and arms in the past

| Option | Measured | Decision |
|---|---|---|
| A movement's events with a late role: when a report comes; once a frame, to the horizon of a frame with reports; or once a frame, to the newest horizon | The visuomotor example with the C program's hand, `--sim`, 60 and 500 Hz, the Linux desktop, 2026-12-31. 160 trials, 159 movement responses on time. When a report comes: 3 at 4, 10 and 50 ms late. Once a frame: 159, each at its time on time. To the newest horizon: not measured, each exit one frame sooner | Once a frame, to the horizon of a frame with reports: a session with a report in every frame is unchanged |
| A movement's arm with a late role: at once, from the last event that is in; or from the place at the arm's time | Generated sessions with a hand that rests and moves, 60 Hz, 4 ms late, a report each ms. At once: 67 of 150 trials wrong at the trial's first stimulus, 43 at a later one, 52 as the hand leaves a region, 11 of 91 at a hold's end. From the place at the arm's time: 0 | From the place at the arm's time |
| The movements just before a deadline or a state's own end, with a late role: taken in the next frame; taken first, in the same frame; or the collector's clock kept at the last events' horizon | The Linux desktop, `--sim`, 60 Hz, 2026-12-31, 120 sessions each, the movement near the deadline. In the next frame: 14 lost or with a wrong outcome at 4 ms late, 4 at 10 ms, 0 at 20 ms. First: 0 at each, and every other session unchanged. The clock kept back: not measured; the deadline can end a frame later | Taken first |
| A movement and a later hit or timed exit: the hits of a poll first, then the movements; or by time, each movement before the candidate after it | The generator of [Late movement times](#late-movement-times), the Linux desktop, `--sim`, 2027-01-01, 300 trials a cell with the movement's `from` at the trial's start, on time and 4, 10 and 20 ms late. Hits first: 38, 79, 62 and 40 wrong exits at 60 Hz, 4, 7, 7 and 7 at 500 Hz. By time: 1 and then 0, and 0 | By time |
| A hit that waits for an earlier movement's flip record, how long: until the record or the collector's 1 s; `max B` plus two frames after the hit; or while its arm is in sig.h's window | `--sim --test-onset-delay`, 60 Hz, the Linux desktop, 2027-01-01, 9 trials a delay (0, 4 and 10 ms late). Until the record: no stop to 4 frames, 6, 9, 9 and 9 stops at 5 to 8, and a stop with no record. Two frames: the movement's exit in 9, 6, 3 and 1 at 1 to 4 frames. In the window: 9, 9, 6 and 3, and no stop at any delay or with no record | In the window |
| A movement's arm at the entry of a state that a timed exit starts: at once; or with the place at the entry's time | The same, 300 trials a cell with that `from`. At once: 115, 72, 89 and 98 wrong at 60 Hz, 32, 18, 17 and 15 at 500 Hz. With the place at the time: 2 and then 0, and 0 | The place at the entry's time |
| A trial that the lead rule ends before its exact end, with a window open: end it a frame later; or read the frame's data on its frame and the response after the next poll | End it later: not measured, each such trial one frame longer, with no movement too. After the next poll: `frames.csv` is equal to that of a build that ends the trial at once in 1,600 of 1,600 generated trials of that kind, 60 and 500 Hz, on time and 4, 10 and 20 ms late | After the next poll |
| Take hits at once, with late reports placed at their time | The model's harness, the Linux desktop, 1,000 cases a run, 2026-11-15. Guard stops per 1,000 sessions at 0, 5, 10, 20, 40 and 60 ms late: at 60 Hz 23, 30, 31, 68, 92 and 337; at 500 Hz 6, 72, 96, 124, 105 and 204. The bimanual example stopped at 10 ms late | Not used: a late report moves or removes a hit already taken |
| Take hits at once, with no late placement | The same harness and machine: at 60 Hz 1, 5, 9, 43, 69 and 76; at 500 Hz 0, 24, 41, 58, 58 and 57 | Not used |
| Wait for complete input: take a hit only when the input is complete to its time | The same harness and machine, 0 to 60 ms late, 60 and 500 Hz: no guard stop; the exit lag stays under the lateness plus a frame ([Late input: exit lag and agreement](#late-input-exit-lag-and-agreement)). Frame work at 60 Hz with no lateness: p99 within 3 us of a build without the wait ([Frame work of the version 2 examples](#frame-work-of-the-version-2-examples)) | Used. Exits and state changes lag by the lateness; every recorded time stays exact |
| An arm in the past: run the graph again from a checkpoint (sig.h's window) | The model's harness, the Linux desktop, 2026-11-13, 25,000 cases: 18,325 arms run again, 66 superseded hits, 0 retracted, 0 rows or derived events stale, 0 fallbacks, no guard stop. With an arm that did not complete its detect's hold met by its time, 13 of 20,000 cases had a retracted hit. Cost, `--sim`, CPU 2, six runs each, load average 2.20 at the start and 1.94 at the end (5-minute 3.67): user time visuomotor 0.233 s (sd 0.003) against 0.212 s without the window, bimanual 1.255 s (sd 0.006) against 1.145 s (sd 0.008), about 10 % more, with the settle (an earlier run without the window: 0.205 s and 1.133 s); largest frame 642 to 653 us against 636 to 646 us, and 1,915 to 1,997 us against 1,884 to 1,938 us (one run without the window at 2,791 us) | Used. An arm completes its detect's hold met by its time |
| The settle at the frame's onset and at a response's end (`ysig_settle()`) | The model's harness, the Linux desktop, 2026-11-13, seeds 0 to 19,999: the player with the settle against a model that finds a hold that ended by the onset only after the evaluate, 131 mismatches (30 at a GAP); against the model with the settle's reading, 5, all at a GAP; `GEN_MULTI=1`, 5,000 cases: 0. The visuomotor example's `landing_residual_s`: 10 ns in 159 of 160 trials with the settle, 0 without (the target is due at the hold's hit, 10 ns before the onset that shows it) | Used: a hold met by the onset is a hit in rule 4's time order with the timed exits and the steps' ends |
| Feed a frame's samples before the trial start's reset and arms | A count of late input in a scratch ysp/sig.h, `--sim`, the Linux desktop, 2026-11-14. Samples fed after the arms: 16 late inputs in the bimanual example (both hands' samples 16.5 to 16.7 ms before a trial's first onset), 17 in the `--sim` tests, 0 in visuomotor. Samples first: 0 of 64,776, 300,144 and 3,241,997 input calls | Used: fed after the arms, the samples are input later than the arms they precede |
| Stop on sig.h's `unverified` count (with condition 2 (b)'s exception for a group of an arm and its disarms, and condition 3 for groups that wait only) | The model's harness, the Linux desktop, 2026-11-14, seeds 72001 to 82000 and `GEN_MULTI=1` 29001 to 34000. Without the exception: `unverified` above 0 in 4 of 4,878 sessions and 3 of 2,394, one shape (condition 2 (b): a waiting arm and a later waiting group at the same time that its disarm meets, let in by one input). With it: 0 in all 7,272 sessions, no guard stop, the same 57 and 22 mismatches, all at a GAP | Used: an unverified arm stops the session |
| A recenter and the reports from before it that come later, where sig.h cannot place them: count their motion; take them with no motion; or settle each graph at the recenter and keep every reset after it | The Linux desktop, `--sim`, 2027-01-02, 2 px each ms. Counted: 8 px off at 4 ms late for the whole trial at the trial's start, and for each other template's next trial after a later recenter. No motion: 0 ([Two hands and a recenter with late reports](#two-hands-and-a-recenter-with-late-reports)). The settle: not measured; a graph with no trial takes no checkpoint, so its logs fill when recenters come closer together than the lateness | No motion |
| A movement with no `origin` after a recenter: from the last place before the window opened; or from the recentered place (format D44) | The Linux desktop, `--sim`, 2027-01-02. From the last place, a reach 200 ms after the recenter: reaction times of 0.205, 0.0034, 0.0068 and 0.0001 s. From the recentered place: the samples' times in every session of [Recenters and movements](#recenters-and-movements) with a late role (7,200) | From the recentered place |
| How the collector gets the place: an event of sig.h's emit at the recenter; or the value of `of` at the recenter's time, from its ring | Not measured. An event changes ysp/sig.h's output for every caller and its reference; the ring is there, and a late report corrects it | The value |
| The arms of a state that starts with a recenter: at the recenter's frame; or at the later of it and the entry | The Linux desktop, `--sim`, 2027-01-02. At the frame: 44 of 1,800 generated sessions on time stop on the guard, and a region that the hand is in at the entry gives no hit. At the later: 0, and its hit is at the entry | At the later |
| The arms of a state that starts after another state's recenter: at its entry; or at the later of it and the recenter's landing | The Linux desktop, `--sim`, 2027-01-02. At the entry: a hit for a hand that the recenter took out of the region in 4 to 8 of 14 waits ([Recenters and movements](#recenters-and-movements)). At the later: 0. 8 of 4,000 generated sessions change, each from a wrong to a right result | At the later |
| With a late role and a movement from a region: a poll's hits, then its events, then the timed exits due; or the timed exits by time with them | The Linux desktop, `--sim`, 60 Hz, 2027-01-02. `{"after_s": 0.047}`, then a state with an exit on a region that the hand is in, a hand at 2 px/ms, `onset` 10 and a `duration_s`. The exits last: the response at 0.0543 s at 4 and 10 ms late and 0.0673 s at 20 ms late, against 0.0513 s on time. By time: 0.0513 s at each. Frame work: p50 within 0.1 us | By time, as for a movement from a state |

### Decisions: signal roles on a rig

| Option | Measured | Decision |
|---|---|---|
| Where the checks run | Not measured: a design rule | The host's `sigrole()` (experiment.h), at load: a signal for each required role, the type by `ysig_open()`'s rule, the units by `yrig_units_factor()`; a real run with signal roles and no rig profile stops there too. Before the window or a device opens, with the role's name, as the device roles' checks |
| The lowering | Not measured: a design rule | The `--sim` adapter's source and integrator, at `per_count` times the units' factor, with the bounds times the factor. A lane with a negative scale runs mirrored (gain `-q`, bounds `[-hi, -lo]`) and a scale node of -1 turns it back. sig.h bounds a lane only with a positive gain ("flip with affine") |
| The input | The Linux desktop, a real run, 2026-11-18: with a role's samples also given to the collectors, 1 kHz mice filled the collectors' buffer in long frames (226 inputs lost under 40 busy loops on 20 cores) | Once a frame, at the frame's start, the player drains the screen's queue (`pl_v2_poll_screen()`). A role's raw mouse samples go to its graphs, their device made the role's (as `--sim`'s); every other input waits for the collectors, which get it where `yrsp_feed_screen()` fed them. The trial's reset at this onset must come after the samples polled before it. A role's samples go to no collector: at 1 kHz a mouse they filled the collectors' buffer in long frames (226 inputs lost under 40 busy loops on 20 cores) |
| `P` | Not measured: sig.h's contract | When the poll started (`yrt_now_ns()`), for the horizon and for `ysig_frame_in.poll_ns`. sig.h's contract: input is known up to the poll. A real run polls before the onset; with the onset as `P`, every report between the two was late input |
| A click | Not measured: a correctness rule | Binds the first role that waits (definition order), refused for device 0 or a bound mouse, at any frame. A trial that waits on a role whose mouse was removed ends only on that role's input: binding only between trials hangs |
| `device` `any` | Not measured: a correctness rule | The role is complete to `P - B`; no newest stamp raises it. A mouse not heard from yet can send a report stamped before another mouse's newest, within its bound. The least of each seen mouse's `max(S(d) - 1, P - B)`, with a mouse not seen yet counted as still, lets a timed exit after such a report go first, silently |
| `device` `any` with `bounds` | The Linux desktop, `--sim`, 2026-11-18: with a bound's clip, the order changed `end_y` (2 for 1.21875) | Refused at load. Every mouse feeds one integrator. A report late within its bound reaches it after another mouse's later counts; a sum does not depend on that order, a bound's clip does (`end_y` 2 for 1.21875 in `t_v2_rig_signals`) |
| The trial's flush (a real run) | `real_test.py signals_examples`, visuomotor, two mice moving, the Linux desktop, 2026-11-18: a flush that waits for the newest input waited 14 s, until they stopped. The rest follows from sig.h's H1 rule; the model's harness, seed 102928, shows the stale held value that a flush before the late reports gives | Waits for the input to the barrier as it was at the trial's end, not to the graph's newest input. The graph still takes every sample, so its newest input moves on. A report after the trial's end that comes after the flush goes into its integrator (sig.h's H1): exact, as an integrator with no bounds sums in any order and a bounded one has one mouse. `--sim` waits the same way, and the reset at `G + 1 ns` in that frame keeps a pen's held value (seed 102928) |
| A graph with no trial (any bound above 0) | The Linux desktop, 2026-11-18: without the reset, its logs filled and the guard stopped bimanual, in `--sim` too (both hands 2 and 3 ms late, 500 reports a second). `real_test.py signals_examples` (15 s, two uinput mice at 500 reports a second each): 1 failure in 3 to 4 runs without this reset and the flush's wait, 12 of 12 runs passed with them | Reset (`ysig_reset_trial()`) at the horizon over every role after each poll, unless its trial's flush waits or its frame trace rows wait for their records. It takes every sample (its adapters) but no frame, so it takes no checkpoint: its logs filled, a late report fell back, and the guard stopped bimanual (in `--sim` too, with 2 and 3 ms late hands at 500 reports a second). A trial reset clears an experiment node's ring, which a waiting frame row reads |
| `late_frames` in a real run | The Linux desktop, a real run, 2026-11-18: bimanual 901 of 971 frames, visuomotor 847 of 956 | Counts nearly every frame with motion (bimanual 901 of 971, visuomotor 847 of 956). A frame shows the input to its poll; the reports between the poll and the onset arrive at the next poll and change what it would have shown. In a real run it measures motion, not lateness |
| A key response's end | The Linux desktop, `--sim`: without it, a guard stop for a report within its bound (`t_v2_limited_feed`) | The feed up to the end claims input complete only to before the earliest stamp still queued (`v2_fed_to()`); the response waits for the whole feed. A feed that stops at its first sample past the end and claims the end leaves a sample queued behind it, stamped before the end, to come out under a horizon the player already used: a guard stop for a report within its bound (`t_v2_limited_feed`) |
| A raw mouse's default bound | The Linux desktop (60 Hz), two uinput mice at 1 kHz each for 60 s, 2026-11-16: `late_seen_s` 0 idle, 1.6 ms with a busy loop on each of the 20 cores, 15 to 36 ms with 40 busy loops ([A raw mouse's lateness](#a-raw-mouses-lateness)) | 4 ms: the loaded case with a margin. The raw mouse reader runs SCHED_OTHER; a rig that oversubscribes its cores gets guard stops, not wrong data |
| Sort each poll's reports by stamp | The Linux desktop, `real_test.py signals_examples` (15 s, two uinput mice at 500 reports a second each), 2026-11-18: 12 runs in a row passed, the last 4 without the sort | Not used: it measured no better |

### Decisions: gaze roles on a rig

| Option | Measured | Decision |
|---|---|---|
| Which device | Not measured: a design rule | The eye signal names a device role of the definition, and the player reads that role's tracker. A signal whose role the definition does not list is refused at load. The player opens a device for a definition role. That role keeps the tracker's stream, its file and its marks; a second open of the same tracker would compete for the link |
| The path | Not measured: a design rule | `desc.gaze_events`: ysp/eye.h's reader pushes each sample, an event a valid eye, through the screen's input bridge (`yscr_push_input()`); the frame's poll (`pl_v2_poll_screen()`) routes them to the role's graphs, the device made the role's. The raw mouse path: one queue, drained once a frame before the reset at the onset. The stream ring is the record; a second reader of it would need its own cursor and lock |
| The lowering | Not measured: a design rule | A source of kind EYE, control GAZE, `by_code` with the eye's code; in `display_px` an affine with `pre` the display's center and `m` the units' factor. ysp/sig.h's own nodes; no new op |
| `both` | The Linux desktop, a real run, 2026-12-17: 2 kHz with each stamp 10 ms early and a poll's last right eye held to the next poll (`--test-eye-split 0.01`): `one_eye` 0, every trial ended at its target | The player pairs the left and right events of one stamp into their mean, code BOTH; an eye alone goes alone. An eye held at the end of one poll waits to the end of the next poll's drain, and the role's horizon stays before it. ysp/eye.h pushes a sample's left then right event back to back, and the right one can reach the next poll. A tracker's stamp is its device time mapped to the host, ms before the push, so a test of the held eye's stamp against the poll's start would flush it alone before its other eye is read. A sig.h `mean` of two sources would run twice a sample, once with the other eye stale, and keep a lost eye's last value |
| Before the run | Not measured: a correctness rule | Samples stamped before the first frame's poll are counted (`before_start`), not fed, whether or not a click still binds a mouse; a PROXIMITY 0 before the session's start is not a track loss. The tracker records from its open; the bridge holds up to 4,096 events until the first poll, and they are stale |
| The bridge's loss | The Linux desktop, a real run, 2026-12-17: one 1.5 s frame at 2 kHz (`--test-stall 1.5`): the bridge lost about 1,975 records, and the session stopped (exit 1) in about 5 s | With a gaze role, any record the bridge overwrites after the first frame's poll starts stops the session; overwrites before it are counted apart. The bridge counts every producer's records and does not say whose were lost: the stop can come from a mouse's or a key's. A lost gaze sample reads as a lost track, as with a poll that holds too many (`--test-live-cap`). Without a gaze role, an overwrite does not stop the session; `session.json` `input_bridge` counts it |
| The mouse emulation's buttons | Not measured: a design rule | Blink and lost track only when a gaze role reads the role. Otherwise a button is a response, and a right click would write a blink into the stream |
| The close | The Linux desktop, a real run, 2026-12-17: `--test-stall 1.5` alone, 3 of 6 runs hung without the gates (gdb: the reader thread in `SDL_PushEvent()` on SDL's lock, the main thread in `yeye_close()`), 0 of 6 with them | Before the screen closes, every device's sink stops pushing into the input bridge (a gate each, `pl_gate_*`), and the close waits for a push in progress, up to 1.5 s a gate (`PL_GATE_WAIT_NS`; then a line on stderr names the device, and the close goes on). Without the gates, an early end closes SDL while a tracker still pushes: the push blocks on SDL's event lock for ever, and `yeye_close()` waits on that thread. Box devices have the same order. A bounded wait: a reader stuck inside a push must not hold the display's mode and ramp |
| The newest stamp | Not measured: ysp/eye.h's clock map moves | Not used for a gaze role's horizon (as for device `any`). ysp/eye.h maps a device clock by a fit that moves, so a later sample's stamp can come before an earlier one's |
| A lost track | Not measured: signal_spec's definition of loss | No sample; `signal_lost` reads the silence. PROXIMITY 0 is counted, not fed. ysp/eye.h sends gaze only for a valid eye. The graph's `silent` op is signal_spec's definition of loss, the same on every tracker, Core too (Core sends no PROXIMITY) |
| Units | Not measured: follows from each tracker's coordinates | `display_px` for EyeLink and the mouse emulation (and the webcam, which the player does not open yet); `device` for Pupil; a Pupil tracker in `display_px` is refused at load, by its family. The player sets EyeLink's screen coordinates and the emulation's to the display's mode. Pupil gaze is in scene camera units, and a map to the display (ysp/eye.h's `desc.map`) needs surface markers the player does not show |
| The bound | Not measured: depends on the tracker's link | The profile's `late_s`; 4 ms for the mouse emulation; else a real run refuses the role, before any device opens. A tracker's lateness is its link's and its host's: no default holds for every model |
| `events.csv` | Not measured: arithmetic | No gaze sample rows (a stream has them). 4,000 rows a second at 2 kHz binocular, a copy of the stream |
| The raw mice | Not measured: a design rule | Opened only for a raw mouse signal (`desc.raw_mice`). A gaze-only definition has no use for the evdev readers |

### Decisions: two hands

| Option | Measured | Decision |
|---|---|---|
| Count a past group with no `L` in R at once (docs/sig.md, "When the header tests") | The Linux desktop, `--sim`, Release, 2026-11-14 ([Two hands](#two-hands)): `repro_unv`, the guard stops the first trial at 60 and 500 Hz. The two-hand sample, seeds 108001 to 110500: 2 guard stops at each rate | Not used |
| Make a past group with no `L` in R pending: made at its place, decided by the second hand's next sample or the next frame | The same machine and runs: `repro_unv`, 2 trials, `unverified` 0. The two-hand sample: 1 guard stop at each rate (seed 108318 runs). `compare.py`'s six examples: 70 of 70 CSV files byte-identical to the files with the group counted at once, at 60 and at 500 Hz | Used, then replaced: a past group by its footprint has its `L` in R, so no group is pending, and `farr`'s group is ahead and waits (docs/sig.md, "Late input"). Classes by the input time of every node made the group past on the other hand's input, which it does not read. No measurement of this shape with the footprint classes |
| The trial's flush, with two hands late by different times: wait for the input to the graph's newest report; or to the trial's end | The Linux desktop, `--sim`, 2027-01-02, 432 sessions: a cursor from `mean`, from `x` and `y`, or one a hand, with regions on the cursor and the hands, 1 and 8 kHz, 60 and 500 Hz, the hands 0.1 to 10 ms apart in either order. The newest report: 229 stop on the guard (`logs full`), and in 138 more a trial starts only when the hands stop. The trial's end: 0 and 0 | The trial's end, in `--sim` and in a real run. The graph still takes every sample, so its newest input moves on. A report after the trial's end that comes after the flush is not dropped ([Frames, times and steps](#frames-times-and-steps)) |

### Decisions: limits counted in frames

Each row is a limit that was counted in frames. "Measured" gives its
span at 60 Hz and at 500 Hz, and what runs short at 500 Hz. The model's
harness runs with the limits in frames and with them as times are in
[Limits in frames against limits as times](#limits-in-frames-against-limits-as-times).

| Option | Measured | Decision |
|---|---|---|
| The sound's scheduling lead (`run.c`, `pl_sounds()`, 2 frames), counted in frames | Counted in frames, the limit is 33 ms at 60 Hz and 4 ms at 500 Hz (arithmetic). When it runs short, a sound starts late, with no error: ysp/audio.h's record says LATE. The shortest safe lead measured at the defaults is 40 ms (docs/audio.md, "Shortest safe lead"; ALSA exclusive, 480-frame periods: 39.86 ms) | Two frames or `PL_SOUND_LEAD_NS` (40 ms) past the next frame, whichever is further: 56.7 ms at 60 Hz, 42 ms at 500 Hz |
| Queue a sound by the time of its onset, from the frame on | The Linux desktop, `--sim` at 60 Hz, 2026-12-29: a sound on the first step of a state entered at 0.2 s never played (its step is due 4 ns before the frame), with its `onset` row in the data. One queued for 0.23 s in a state that ended at 0.2 s played | Not used: a play belongs to its event, from the oldest pending one on, and is canceled with it |
| A row's wait for its codes' device records (`PL_OUT_WAIT_FRAMES`, 30), counted in frames | Counted in frames, the limit is 500 ms at 60 Hz and 60 ms at 500 Hz (arithmetic). When it runs short, the row is written, the codes still owed counted failed; a frame trace's row is written with no `t_s` | `PL_OUT_WAIT_NS`, 0.5 s: 30 frames at 60 Hz, 250 at 500 Hz. The frame traces' waiting rows are sized from it |
| The session's last flips (8 frames; 32 while a code is owed), counted in frames | Counted in frames, the limits are 133 ms and 533 ms at 60 Hz, 16 ms and 64 ms at 500 Hz (arithmetic). When it runs short, owed codes counted failed; later device records lost | `PL_END_DRAIN_NS` 133 ms and `PL_OUT_WAIT_NS` plus `PL_RECORD_LAG_NS` (33 ms): 8 and 32 frames at 60 Hz, 67 and 267 at 500 Hz |
| A real run's lead-in (`PL_LEAD_IN`, 30 frames), counted in frames | Counted in frames, the limit is 500 ms at 60 Hz and 60 ms at 500 Hz (arithmetic). When it runs short, less settle time before the first trial; `display.min_tier` judged on fewer records | `PL_LEAD_IN_NS`, 0.5 s |
| sig.h's catch-up window (4 frames), counted in frames | Counted in frames, the limit is 67 ms at 60 Hz and 8 ms at 500 Hz (arithmetic). When it runs short, an arm before the oldest checkpoint falls back (`arm_past_far`) and the guard stops. The model's harness at 500 Hz with a window of 4 frames, the Linux desktop, 2026-11-14: `past_far` and `past_full` 0 in every session. On that build, which placed no late report at its time, the same 20 ms late run with a window of 8 frames (16 ms) and of 34 frames (68 ms; a scratch build with sig.h's limit of 8 raised) stopped on the same 58 cases with the same counts: those stops were pinned arms and late reports after a waiting group, which a longer window does not change | A time: `catchup_ns`, the larger of 50 ms and (the largest bound plus three periods) times 8/7 ("Where each bound comes from"). With the wait for complete input, an exit arms the next state up to the largest bound plus two periods back |
| The window's logs (1,024 calls, 16,384 ring writes), counted in frames | The Linux desktop, `--sim`, 2026-11-14, `t_v2_window_8k` (60 Hz, two raw mice at 8 kHz, the hold's end at 0.199 s): the two mice put 1,067 calls in four 60 Hz frames, so a log of 1,024 calls runs full, the window is cleared, and the past arm right after falls back (`arm_past_full`): the guard stops (`logs full`). With the logs sized from 8 kHz (on that build over five frames: 1,414 calls at 60 Hz), the 20 trials run with 19 arms run again and no fallback | Sized from the template at load (`v2_window_size()`): every role, and at least two, at 8 kHz (`V2_WINDOW_HZ`) over the span the log holds (`catchup_ns` plus two checkpoint spacings, at most eight, plus a frame), plus 16 calls a frame; each report's ring writes in its role's downstream set. At least 1,024 calls and 16,384 ring writes, and at least what sig.h's hit and event queues need. With a bound above 0, also the input from the trial's end to its flush: both hands 0.35 s late at 8 kHz, a 0.1 s trial, 60 Hz, 2027-01-02, filled 83,970 ring writes without it (a guard stop) and takes 96,168 of 139,158 with it |

### Decisions: profiling and measuring

| Option | Measured | Decision |
|---|---|---|
| `--measure`: the in-place writes in the frame work, or apart | The Linux desktop, `--sim`, 2026-11-15, Tracy: bimanual at 500 Hz, 10 ms late, had one frame of 16.9 to 17.7 ms in some runs; 16.90 ms of a 16.95 ms frame was one `pl.write_inplace` that waited for the kernel's write-back on ext4 ([The 17 ms frame](#the-17-ms-frame)) | Apart: `--measure` leaves the in-place writes out of the frame work and the trial start, and prints their largest frame. A real run queues the write to its writer thread |
| A timing run's core | The Linux desktop, `--sim`, 2026-11-11: unpinned, a run on an efficiency core measured up to 3,041 us of frame work (bimanual), against 1,889 to 1,954 us pinned to CPU 2, a performance core | A timing run is pinned (`taskset`) and states its core |
| Zones in the default build | The Linux desktop, `--sim`, pinned, eight runs each, 2026-11-11: a `YSP_TRACE_RING` build with no ring attached ran within the spread of the default build (visuomotor 0.209 s against 0.211 s, bimanual 1.148 s against 1.142 s, sd 0.002 to 0.007) ([Where a frame's time goes](#where-a-frames-time-goes)) | None: the zones are in a trace-ring or Tracy build only, chosen at configure time |
| Write a `--sim` trial's sample-trace rows through the writer's queue, drained after the frame | The Linux desktop, 2026-11-14: the copy into the queue (`pl_wq_push_row()`), 1,878 rows of 296 bytes in 20.4 to 20.6 us (best of 200, three runs, CPU 2); about 0.1 ms in the frame against 1.9 ms written in place | Not made: the cost is `--sim`'s only, and `--measure` leaves it out |
| Write a `--sim` trial's rows over its next frames, 256 rows a frame | Not measured: about 0.26 ms a frame at 1 us a row | Not made, for the same reason |

## Measurements

Every run here is on the Linux desktop (see the top of this page) unless
it says otherwise. Each subsection gives the build, the conditions and
the date. A date taken from git names its commit. A run on an older build
says what that build did differently.

### pl_check()'s time

2026-11-18. The numbers do not include the rule checks and the stream
check per rdk and trace, which each call also runs.

Order of magnitude only: one run, on a desktop that other builds share.
The Linux desktop, GCC 12, Release (`-O3`). Load average 0.5 (1 min) at
the run; other builds ran on the machine before and after it. `test_player_check --time
50`: 50 calls of `pl_check()` and `pl_close()` per pack, after one call
to warm the caches; the packs in memory.

| Pack | Median, `cal` `NULL` | Max | Median, `cal` given | Max |
|---|---|---|---|---|
| rdk | 0.20 ms | 0.50 ms | 0.35 ms | 0.36 ms |
| stroop (Noto Sans, 599 KB) | 0.32 ms | 0.43 ms | 0.52 ms | 0.56 ms |
| afc2 (calibration required) | 29.7 ms | 38.0 ms | 3.4 ms | 3.4 ms |
| oddball (two textures) | 0.37 ms | 0.40 ms | 0.37 ms | 0.39 ms |
| visuomotor (version 2) | 2.8 ms | 6.1 ms | 2.8 ms | 2.8 ms |
| bimanual (version 2) | 6.9 ms | 9.1 ms | 6.9 ms | 7.3 ms |
| sound (rdk with a sound) | 0.38 ms | 0.41 ms | 0.21 ms | 0.35 ms |

`perf` gave 90 % of afc2's time to the derivation of a calibration
(`ycol__cal_derive()`) in `pl_check_nominal_cal()`. A build that also
gave the stand-in to the check's gfx had medians of 49.5 ms (`cal`
`NULL`) and 36.8 ms (`cal` given) ([Decisions: pl_check()](#decisions-pl_check)).
Starting the command line on rdk or stroop
(`--max-trials 1`) took about 10 ms a process on the same machine.

### Refusal sites on the check's path

The static call graph of [Refusals the check does not reach](#refusals-the-check-does-not-reach),
on the sources of 2026-11-18 in which `pl_check()` refuses what a real
run refuses from the definition: 206 of 328 refusal sites
were on the check's path. The sources of 2026-12-22 have 360 `pl_fail()`
call sites by `grep`, not classified.

### The wait for the flip record

2026-11-10, machine not recorded for the probe; the player runs on
`--sim`. A 60 Hz frame loop in the player's order, duration 0
(`ended_early.c`, a probe of ysp/response.h; the header's test has the
same cases):

| Case | Without the wait | With the wait |
|---|---|---|
| `min_rt` 0, the landing a frame late, press 5 ms after the plan | Ends on the press; no response, ENDED_EARLY | The press is EARLY; the window stays open; a press 300 ms after the onset is the response |
| `min_rt` 0, onset 40 us after the plan, press 20 us after it | No response, ENDED_EARLY | As above |
| `min_rt` 100 ms, landing 2 frames late, press 110 ms after the plan | The record comes first: an anticipation; the window open | The same |
| `min_rt` 0, onset at the plan, press 5 ms after it | A response, RT 5 ms | A response, RT 5 ms |

In the player (`--sim` with `--test-plan-early`, a plan one frame before the record's onset, and a
scripted press 5 ms before the record's onset; also with the plan 50 and
100 ms early, a landing 3 and 6 frames late): with a deadline of 1 s,
the press is EARLY, the row is a timeout with no ENDED_EARLY, and the
`after` table's first mark comes 1.0 s after the final onset, not at the
press; with no deadline, the window stays open after the press; a press
5 ms after the final onset is the response. Without the wait, the same
runs gave `rsp_flags` 132 (ENDED_EARLY), `after` 16.7 ms after the onset,
and a no-deadline trial that ended with no response.

### Comparison with the C programs

`tests/player/compare.py`, `--sim` on the virtual clock. For version 2
the C program takes the player's draws and writes its samples, and the
player runs on those samples.

| Example | Result |
|---|---|
| RDK, 2AFC (version 1, 2026-11-09) | Every shared column exact, the dots' digest and the steps file included (the program's trial seed from `--trial-seeds`, the 2AFC's timing from `--design-timing`, both test-only) |
| Stroop (version 1, 2026-11-09) | Exact except columns the format derives differently (`block` text, `too_slow`) |
| Oddball (version 1, `trigger_flip.c`, 2026-11-09) | Not comparable column for column; the shared mechanism checked instead |
| Visuomotor rotation (`trial_visuomotor`, 160 trials, 2026-11-11) | Every `trials.csv` column exact but two: `rsp_tier` against `move_tier`, 1 of 160 (the program writes the stamp tier 0 with no response, F33), and the cursor's end angle, 1 of 160 at 4 decimals (F25). `streams/path.csv` against `--traj`, 42,958 rows: `trial_index`, `t_s`, `hand_x`, `hand_y` exact; `cursor_x` 765 rows and `cursor_y` 726 rows round the other way at the C file's 3 decimals (the program turns the cursor in float about the window's center, the player in double about the origin, F25) |
| Two-mouse tracking and reaching (`trial_bimanual --design-timing`, 120 reaches, 12 tracking trials, 2026-11-11) | Every reach column exact (`rsp_role` after mapping `L` and `R` to the role names). `streams/frames.csv` against `--track`, 33,120 rows: every column exact |
| The six examples at `--hz 500` (2026-11-14) | No exact column differs. The bimanual `frames.csv` has 276,000 rows (33,120 at 60 Hz); `goal_x` 10 and `goal_y` 12 of them round the other way at the C file's 4th decimal, each a value at a half (the program's float, the player's double, F25). `unverified` 0 |

### Frame work of the version 1 examples

2026-11-09, `--sim`, a build that read format version 1 only. `--measure`,
Release, no other job running, desktop open, load average 1.4 to 2.9,
three runs of each of the four examples: largest frame 29 to 67 us,
largest trial start 17 to 58 us, 0 frames over 16 ms. The spread between
runs of one example (2AFC: 50 to 67 us) is large. The simulated display
has no GPU cost, so this is the CPU part of a frame only.

### RDK flush cost

2026-11-09, `--sim`, the same build. `--measure`, Release, load average
0.2 to 1.2, desktop open, no other job running: four RDKs of 200 dots
shown together for three 120 s trials (21,604 frames), so all four flush
in the same frame. With a 4,096-step buffer the largest frame's work was
11.5 ms in each of three runs (4 x 4,096 steps: about 0.70 us a step).
With the 64-step buffer it was 219 to 373 us. The two runs' streams are
identical. A 4,096-step buffer would put a 16 ms frame at risk with five
or six RDKs; 64 steps keep a flush under 50 us an RDK.

### A real window

2026-11-10, a build that read format version 1 only
and had no eye tracker, VPixx or signal roles. The Linux desktop with
Xfwm4's compositor off, Release, GLX_OML full screen, the desktop open,
no other job running, one run at a time. `tests/player/real_test.py`
played the participant: a uinput keyboard (or an emulated LINE board),
pressing the correct key 0.35 to 0.6 s after the expected onset, silent
on every seventh trial; the oddball's trigger role a TriggerBox on a pty
pair.

| Example | Trials, run time | Load average (1 min), before / after | Frames | Dropped | Residual, \|max\| / \|p99\| | Tier | Largest frame work | Responses checked |
|---|---|---|---|---|---|---|---|---|
| RDK | 30, 60.8 s | 1.17 / 1.02 | 3,494 | 0 | 13.2 / 1.8 us | 1 | 219 us; trial start 36 us | 26 of 26 |
| 2AFC | 30, 55.8 s | 0.93 / 0.95 | 3,194 | 0 | 14.2 / 1.8 us | 1 | 403 us; trial start 99 us | 26 of 26 |
| Stroop | 36, 66.0 s | 0.87 / 1.07 | 3,807 | 0 | 7.2 / 1.8 us | 1 | 225 us; trial start 65 us | 31 of 31 |
| Oddball (keyboard, `--allow-below-tier resp`) | 16, 31.2 s | 0.98 / 0.99 | 1,713 | 0 | 3.2 / 1.8 us | 1 | 240 us; trial start 38 us | 14 of 14 |
| Oddball (LINE board, rule) | 16, about 31 s | 0.85 / 0.79 | 1,712 | 0 | 2.2 / 1.2 us | 1 | 84 us; trial start 37 us | 14 of 14 |

- A response checked: the response column is the key sent, `rsp_tier`
  is 0 (the kernel's evdev time), the response's time lies inside the
  `write()` to uinput that sent the key (to its 1 us truncation), the RT
  is inside the window, and `correct` is true. A silent trial is a
  timeout. The columns of `trials.csv`, `frames.csv` and `events.csv` are
  those of a `--sim` run of the same definition.
- The 2AFC's 403 us frame was frame 93, early in the run. In the first
  run of that day the largest frame was an early one of each run (index
  93 to 183), and SDL's pump with the collectors took 197 to 279 us of
  it. That run's build had no wait for the flip record, and its frame
  thread woke the writer through the writer's lock
  (`yrt_worker_submit()`).
- A response's code from the frame loop (keyboard role): about 6 ms after
  the press (first run of the day). The rule's codes: see the row "A
  response's `trigger` on a device role" in
  [Decisions: lowering](#decisions-lowering). Codes at the flip on a later
  build: [Onset offset runs](#onset-offset-runs).
- `lateread` (a press stamped before the flip record, read after it): 7
  trials, each row the final result.
- Without the writer thread: the 2AFC's frame 933 took 17.9 ms in each of
  three runs (one late frame, `residual_s` 16.7 ms). `strace -T` put it in
  a `write()` of `frames.csv` (17.8 ms); it repeated every 5 s under
  strace, the kernel's writeback period (`dirty_writeback_centisecs` 500).
  The same run with the data set on tmpfs: largest frame 248 us. With the
  writer thread, on ext4: 242 to 368 us (first run of the day).
- Shift+Esc and the panic exit (`--hang-at-trial 6`, then Shift+Esc three
  times 0.3 s apart): the test set the ramp to `xrandr --gamma
  0.9:0.9:0.9` first; the full-screen screen set the identity, and after
  each run the ramp was 0.9 again. The mode does not change (the player
  uses the desktop mode).

### Late input: exit lag and agreement

2026-11-15, the day's last build, with the wait for complete input and
the later fixes. The Linux desktop, GCC 12.2, Release, `--sim`.

Exit lag (`session.json` `exit_lag`), mean and max over the sessions of
the model's harness (`--no-shrink --jobs 6`, exact compare, 1,000 cases
a run; 60 Hz seeds 102001 to 103000, 500 Hz seeds 100001 to 101000):

| Late | 60 Hz mean, ms | 60 Hz max, ms | 500 Hz mean, ms | 500 Hz max, ms |
|---|---|---|---|---|
| 0 | 2.16 | 16.67 | 0.05 | 2.00 |
| 5 ms | 14.36 | 21.67 | 5.81 | 7.00 |
| 10 ms | 17.81 | 26.33 | 10.44 | 12.00 |
| 20 ms | 30.26 | 36.33 | 20.46 | 22.00 |
| 40 ms | 48.37 | 56.33 | 40.45 | 42.00 |
| 60 ms | 67.64 | 76.33 | 60.44 | 62.00 |

The lag stays under the lateness plus a frame. Against the model: at
60 Hz 6 mismatches at no lateness, all at a GAP, and 0 at 5 to 60 ms; at
500 Hz 4 at no lateness, all at a GAP, and 0 at every lateness. No guard
stop in any run.

### Late movement times

The Linux desktop, `--sim`, 2027-01-01. 300 generated trials a cell: a hand
that rests and moves (700 to 3,000 px/s, 1 kHz reports, 4 of 10 hands
silent at rest), a movement of 10 to 25 px, and exits in any list order on
the movement, a region (two of three) and an `after_s`. The states' exits
and times, the response's time and the outcome are compared with a
calculation from the samples alone. The table has the trials that differ,
on time and 4, 10 and 20 ms late:

| The movement's `from` | 60 Hz, on time | 60 Hz, late | 500 Hz, on time | 500 Hz, late |
|---|---|---|---|---|
| The trial's first frame, or its first stimulus | 1 | 0, 0, 0 | 0 | 0, 0, 0 |
| A state that an `after_s` or a steps' end starts | 2 | 0, 0, 0 | 0 | 0, 0, 0 |
| The end of a hold, or the state that it starts | 1 | 0, 0, 0 | 0 | 0, 0, 0 |
| The end of the other hand's hold, or that state | 1 | 0, 0, 0 | 0 | 0, 0, 0 |
| A region that no exit names, with movements before it | 0 | 0, 0, 0 | 0 | 0, 0, 0 |
| Any; no `duration_s`, and the last state ends the window | 2 | 0, 0, 0 | 0 | 0, 0, 0 |

The seven trials are the lead rule's timed exits
([Late input: open](#late-input-open)). Reports at 8 kHz and an onset whose
flip record comes two frames later than in `--sim` (`--test-onset-delay 2`)
give the same.

The cost of the order, against a build that takes a poll's hits first: two
hands, six regions and two movements at 500 Hz, `--sim --measure`, CPU 2,
load 0.8 to 1, three runs each, p50 (p99) of the frame work in us:

| Definition | Reports | On time, hits first | On time, by time | 4 ms late, hits first | 4 ms late, by time |
|---|---|---|---|---|---|
| Short trials, an exit on the response | 1 kHz | 2.1 (28) | 2.3 (29 to 36) | 16 (56) | 16 (66) |
| The same | 8 kHz | 8.5 (204) | 8.6 (173) | 380 (664) | 379 (737) |
| A state change each 20 ms, no exit on the response | 1 kHz | 2.7 (46) | 3.0 (54) | 12 (65) | 12 (66) |
| The same | 8 kHz | 9.7 (239) | 10.0 (246) | 118 (452) | 119 (451) |

With an exit on the response, other exits are taken, so the frames differ
too. In four more definitions, 4 ms late, the p50 and the p99 are within
3 us.
Of the 14,400 sessions, 57 ran into the session's budget: a movement before
the stimulus's onset, no later one, and a definition with no deadline.

### The cost of a cursor's gain

Three cursors (two hands and their mean), three regions, a peak and two
movements at 500 Hz, 20 trials of 1 s, each with its own gain. Linux
desktop, `--sim --measure`, Release, CPU 2, load 1, 2027-01-01, five runs
each. Median (p99) of the frame work in us, the median of the five runs:

| Reports | Late | No gain | A gain per trial | A gain per trial, hands in cm |
|---|---|---|---|---|
| 1 kHz | 0 | 2.4 (2.9) | 2.5 (2.9) | 2.5 (2.9) |
| 1 kHz | 4 ms | 15.5 (17.6) | 15.5 (17.5) | 15.5 (17.6) |
| 8 kHz | 0 | 9.8 (11.1) | 9.8 (11.1) | 9.8 (11.1) |
| 8 kHz | 4 ms | 376.7 (398.1) | 376.6 (397.8) | 376.6 (397.9) |

### Frame work of the version 2 examples

2026-11-15, `--sim`, Release. The 500 Hz runs used the day's last
build, with the wait for complete input and the later fixes. The 60 Hz
runs used an earlier build of that day. That build had the wait, but not the day's later changes: the
fixes for the guard's stops under late input, a movement's origin at the
trial's onset, a signal column read at the end frame's onset, and
ysp/sig.h's changes to late calls.

The cost of many tweens, `--sim` at 60 Hz, Release, the Linux desktop,
CPU 2, load 0.6 to 0.9, 2026-12-31, for a trial of 1,200 state visits, one
a frame, on five properties a stimulus (`x`, `y` and `color`). Three runs
each (`--measure`), in us:

| Tweens that start in a visit | 0.1 s each, stopped by the visit's exit: p50 | p99 | 10 ms each: p50 | p99 |
|---|---|---|---|---|
| 10 | 4.4 | 6.7 | 5.0 | 8.6 |
| 80 | 37.4 to 37.6 | 52.3 to 52.5 | 42.6 to 43.0 | 67.9 to 68.2 |
| 200 | 126 to 127 | 162 | 140 to 142 | 217 |

Each frame's post reads the timeline's whole key arena once, and its
checks compare each tween with the ones before it, so the time grows
faster than the count.

Frame work at 500 Hz (`--measure`, in-place writes left out, CPU 2, one
run at a time, load 1.71 to 1.98 at each start; the pack and the C
programs' samples of `compare.py --hz 500`). Three runs each; max with
its frame, p99, p99.9, in us:

| Example | Late | Max | p99 | p99.9 | Trial start max |
|---|---|---|---|---|---|
| visuomotor | 0 | 377 (frame 108,719), 70, 73 | 3.7 to 3.8 | 15.3 to 15.5 | 54 to 56 |
| visuomotor | 10 ms | 67, 78, 64 | 20.3 to 20.5 | 27.0 to 27.5 | 49 to 52 |
| bimanual | 0 | 87, 596 (frame 187,688), 90 | 5.9 to 6.0 | 7.6 to 10.4 | 61 to 70 |
| bimanual | 10 ms | 666, 749, 1,206 (frames 311,825, 281,012, 147,833) | 28.9 to 29.0 | 30.5 to 38.7 | 97 to 190 |

No frame was over the 2 ms period. The bimanual example at 10 ms late,
three runs more at load 0.97 to 1.06: max 145, 824 (frame 279,263) and
109 us, p99 28.9 to 29.0, p99.9 30.0 to 34.8, trial start max 102 to 109
us. The single large frame comes in some runs, at a different frame each
time ([The 17 ms frame](#the-17-ms-frame)). The in-place writes, left out: 632 to 790 us
(visuomotor) and 1,871 to 16,931 us (bimanual) in a frame.

Frame work at 60 Hz with no lateness (`--measure`, in-place writes left
out, one pack and its samples, CPU 2, one run at a time, load 0.56 to
0.81 at each start). Three runs each, in us:

| Example | Max | p99 | p99.9 | In-place writes left out, max in a frame |
|---|---|---|---|---|
| visuomotor | 62, 64, 82 | 16.0 to 16.6 | 26.0 to 26.3 | 630 to 641 |
| bimanual | 80, 80, 88 | 30.0 to 30.2 | 46.8 to 49.1 | 1,849 to 1,857 |

The p99 is within 3 us of a build without the wait for complete input
(visuomotor 17.6 to 18.8, bimanual 29.9 to 30.0, measured the same way
that day). That build counted the in-place writes in the frame work, so
its largest frames were those writes (649 to 658 and 1,901 to 1,958 us).

### The 17 ms frame

2026-11-15, `--sim`, three builds of that day during the work on late
input, whose `--measure` counted the in-place writes in the frame work. The bimanual example at 500 Hz, 10 ms late, showed one frame of 16.9 to
17.7 ms in some runs, at a different frame each time (frames 294,695,
292,946 and 293,469, 1 run in 2 or 3). Tracy (the player at CPU 2, the
capture at CPU 4, load 1.5):
the frame of 16.95 ms (frame 246,048) was 16.90 ms in one
`pl.write_inplace` under `pl.flip_records`. `--sim` writes its rows on
the frame thread, and the output folder is on ext4 (95 % full): the
`write()` waited for the kernel's write-back. A real run queues the write to
its writer thread, so the frame thread does not wait. The same holds for
the trial start's 1.9 ms at frame 281,055 (every run): 1,877 in-place
writes of the last trial's sample trace rows at the flush (2.0 ms in
Tracy).

With `--measure` leaving the in-place writes out of the frame work and
the trial start ([Decisions: profiling and measuring](#decisions-profiling-and-measuring)),
CPU 2, load 0.8 to 0.9, three runs: frame work max 1,657, 131 and 766
us (frames 238,528, 290,968 and 87,724), trial start max 94 to 97 us,
p99.9 29 to 37 us, no frame over the 2 ms period; in-place writes max
1,863, 16,892 and 1,876 us in a frame. The largest frame work left moves
from run to run, has no zone of its own in the profile and is not
explained (not verified: preemption on CPU 2 is the likely cause).
Tracy's own cost makes about 900 frames over 0.4 ms in a captured run,
so the capture cannot place a frame of that size.

### Fed one event at a time

2026-11-15, `--sim`, an earlier build of that day than the 60 Hz frame
work's above: it had the wait for complete input, but none of the
day's later fixes, and its `--measure` counted the in-place writes. Each
example with `--test-feed-each` against batches, 60 and 500 Hz, with 0
and 10 ms late (`--test-sample-late` on every role). `trials.csv`,
`events.csv`, `frames.csv`, the streams and `session.json` (less its
timing fields) are equal in 7 of the 8 runs. In the bimanual example at
60 Hz, 10 ms late, only `late_frames` differs: 2 of its trials count 2
frames more fed one by one (2797 against 2795, 2792 against 2790), and
`session.json` `sig_arms.late_frames` 4 more (39534 against 39530). Every
exit, time, outcome and value is equal. `late_frames` is sig.h's count
of drawn frames that a run again changed; likely (not verified), fed one by one, a frame can be
changed by one report's run again and changed back by the next, which
one part's run again does not see. It is a diagnostic count, not a value
the trial uses; to make it equal needs ysp/sig.h (count a frame by its
value after the part, not after each run again). Open.

### Where a frame's time goes

2026-11-11, `--sim`, a build without sig.h's window,
the settle and the wait for complete input (the window and the settle
add about 10 % to a run's user time:
[Decisions: late input and arms in the past](#decisions-late-input-and-arms-in-the-past)).
Pinned to CPU 2, a performance core, with `taskset`; nothing else
running; three runs.

The largest frame is the trial's end. With the trace ring
(`--profile`), 95 to 97 % of it is the sample trace's rows written in
place: 271 rows in 644 us (visuomotor) and 1,878 rows in 1,893 us
(bimanual), about 1 to 2.4 us a row. On `--sim` the frame thread writes
them; a real run copies each row (296 bytes) to the writer's queue
instead (below). The knob is a trace's rows a trial: at 1 us a row,
16 ms holds about 16,000 rows on `--sim`.

Per zone (`tools/profile_summary.py`, run 3, us):

| Zone | Visuomotor median, p99, max | Bimanual median, p99, max |
|---|---|---|
| `pl.frame` | 2.16, 17.12, 661.70 | 20.51, 26.36, 1,983.95 |
| `pl.trial_end` | 601.77, 647.24, 659.22 | 852.46, 1,953.78, 1,981.07 |
| `pl.v2_trial_rows` | 598.84, 644.29, 656.33 | 849.38, 1,950.26, 1,977.49 |
| `pl.trial_start` | 7.29, 20.39, 40.34 | 13.22, 41.71, 48.72 |
| `pl.v2_input` (`sig.samples` in it) | 0.07, 7.83, 10.61 | 15.15, 20.30, 30.12 |
| `sig.frame` | 0.51, 0.70, 3.19 | 0.56, 0.71, 8.12 |
| `pl.flip_records` | 0.54, 2.94, 8.99 | 3.77, 5.62, 24.16 |
| `pl.draw` | 0.50, 0.59, 6.84 | 0.51, 0.59, 5.09 |

The largest trial start (the session's first, frame 0): visuomotor 40.3
us, of which `pl.leaf_open` 14.8, `pl.timeline_reset` 4.7, `pl.v2_enter`
6.0, `pl.v2_params` 4.1, `pl.trial_next` 3.7, `pl.stim_begin` 2.6;
bimanual 48.7 us, of which `pl.leaf_open` 21.7, `pl.v2_enter` 8.6,
`pl.v2_params` 5.9, `pl.timeline_reset` 4.9, `pl.trial_next` 3.2.

The cost of the zones (pinned, eight runs of each build, mean user time
of the whole run):

| Build | Visuomotor | Bimanual |
|---|---|---|
| Default (no zones) | 0.211 s (sd 0.002) | 1.142 s (sd 0.007) |
| `YSP_TRACE_RING`, no `--profile` (no ring attached) | 0.209 s (sd 0.003) | 1.148 s (sd 0.007) |
| `YSP_TRACE_RING`, `--profile` | 0.291 s (sd 0.003) | 1.351 s (sd 0.008) |

With no ring attached the difference is within the spread. With
`--profile`, the run costs 4.1 us (visuomotor) and 4.3 us (bimanual) more
a frame, most of it the file's write after the frame. In the frame's work
it is about 1.4 us: 27.2 and 26.3 zones a frame at 51 ns a zone pair with
the ring attached (`rt_ring_bench` B5, the same machine and day). The
largest frame with `--profile`: 646 to 729 us and 1,975 to 2,005 us.

`YSP_TRACY` (on demand, no profiler connected), three runs on CPUs 2, 4
and 6: largest frame 648 to 654 us and 1,980 to 2,003 us, against 638 to
642 us and 1,877 to 1,900 us for the default build on the same CPUs.
Pinned to one CPU, Tracy's own threads took it: 2,378 to 2,456 us
(visuomotor), and once a 2,111 us trial start.

The data of every build and option above (`--measure`, `--profile`, both
instrumentation modes) is byte-identical to the default build's, apart
from `profile.csv`.

Bimanual at 500 Hz, 2026-11-14, a build with the
limits as times and without the wait for complete input. The largest
frame at 60 and 500 Hz is a trial's end. Tracy 0.15.0 (`tracy-capture`
and `tracy-csvexport -u`; a scratch build with zones on 16 of sig.h's
functions, about 1.5 us a frame; player on CPUs 2 and 4), self time:

| Frames | `pl.write_inplace` | `pl.v2_trial_rows` | sig.h's graph work (feed, frame, settle) | Checkpoints | Exactness and waiting arms | Call log |
|---|---|---|---|---|---|---|
| The 5 largest (1,953 to 2,070 us) | 1,928 us (96 %) | 67 us | 0.85 us | 0.88 us | under 0.1 us | under 0.1 us |
| p99 to p99.9 (15.1 us a frame) | 6.18 us | | 4.51 us | 0.43 us | 0.45 us | 0.17 us |
| Every frame (8.3 us) | 3.15 us (38 %) | | 2.51 us (30 %) | 0.35 us (4.2 %) | 0.25 us (3.0 %) | 0.06 us (0.8 %) |

The largest frame writes the trial's 1,878 sample-trace rows in place,
about 1.03 us a row: `--sim` has no writer thread. A real run copies each
row into the writer's queue (`pl_wq_push_row()`): 1,878 rows of 296 bytes
in 20.4 to 20.6 us (best of 200, three runs, CPU 2), 10.9 ns a row, 102.5
us for 8,000 rows; the worst of each 200 was 142 to 178 us. So the
real trial end is the row loop (`pl.v2_trial_rows`, 67 us with the zones)
and the copy, about 0.1 ms, which fits a 2 ms frame. sig.h's catch-up
bookkeeping is about 0.66 us of a typical frame's 8.3 us; the ring writes'
undo notes are in the feed and not split out. The cuts for `--sim`'s
trial end are in
[Decisions: profiling and measuring](#decisions-profiling-and-measuring).

### Limits in frames against limits as times

2026-11-14, `--sim`, Release. The build had sig.h's
window of 4 frames and placed no late report at its time. "Limits in
frames" is the same build with the limits of
[Decisions: limits counted in frames](#decisions-limits-counted-in-frames)
counted in frames; "as times" is that build with the limits as times. The model's
harness (`tests/model/diff.py`; mismatches after shrinking). "Guard" is a
stop on sig.h's counts; every stop below lists its counter.

| Run | Cases | Refused (agreed) | Hangs agreed | Mismatches (at a GAP) | Guard stops |
|---|---|---|---|---|---|
| Limits in frames, 500 Hz, seeds 100001 to 102000 | 2,000 | 254 (254) | 83 | 7 (7) | 0 |
| Limits in frames, 500 Hz, `GEN_MULTI=1`, 41001 to 42000 | 1,000 | 130 (130) | 30 | 7 (7) | 0 |
| Limits in frames, 60 Hz, 102001 to 103000 | 1,000 | 132 (132) | 53 | 7 (7) | 1 (`unverified`, seed 102590) |
| Limits in frames, 500 Hz, `--test-record-delay` 2, 4, 8; 100001 to 100500 | 500 each | 72 | 24 | context only | 1, 1, 2 (`unverified`) |
| As times, 500 Hz, 103001 to 105000 | 2,000 | 300 (300) | 63 | 16 (16) | 0 |
| As times, 500 Hz, `GEN_MULTI=1`, 42001 to 43000 | 1,000 | 125 (125) | 46 | 4 (4) | 0 |
| As times, 60 Hz, 105001 to 106000 | 1,000 | 161 (161) | 33 | 8 (8) | 0 |
| As times, 60 Hz, `GEN_MULTI=1`, 43001 to 43500 | 500 | 61 (61) | 22 | 2 (2) | 0 |

No arm ran past the 4-frame window at 500 Hz (`past_far` and `past_full`
0 in every session). Fewer arms are in the past at 500 Hz: the examples
run 1 (visuomotor) and 0 (bimanual) arms again, against 160 and 16 at
60 Hz.

Window use, measured in a scratch sig.h: 1,081 calls and 5,364 ring
writes at most (`t_v2_window_8k`: two raw mice at 8 kHz, 60 Hz), 1,080
and 10,776 (the bimanual example's samples split to 8 kHz), 546 and
7,572 (visuomotor's).

Arena of a template's graph, with logs of 1,024 calls and with the logs
of that build (sized over five frames):

| Graph | 1,024 calls, 16,384 writes | Five frames, 60 Hz | Five frames, 500 Hz |
|---|---|---|---|
| Visuomotor `reach`, 55 nodes | 11,049,136 bytes | 13,090,624 (1,414 calls, 39,538 writes) | 11,049,136 (the floor) |
| Bimanual `reach`, 49 nodes | 10,799,344 | 12,535,408 (1,414, 35,296) | 10,799,344 |
| Bimanual `track`, 38 nodes | 8,926,576 | 10,034,512 (1,414, 26,572) | 8,926,576 |

Frame work (`--measure`, the default build, `taskset -c 2`, six runs
each, interleaved). Limits in frames (load average 0.52 at the start and
0.71 at the end):

| Example | Largest frame | p99 | p99.9 | Frames over the period |
|---|---|---|---|---|
| Visuomotor, 60 Hz | 640 to 764 us | 17.7 to 18.2 us | 620 to 626 us | 0 |
| Visuomotor, 500 Hz | 632 to 835 us | 4.2 us | 100 to 200 us | 0 |
| Bimanual, 60 Hz | 1,916 to 1,972 us | 29.0 to 30.0 us | 1,035 to 1,043 us | 0 |
| Bimanual, 500 Hz | 1,920 to 2,769 us | 9.5 to 9.6 us | 11.3 to 12.4 us | 1 in 3 of 6 runs |

Limits as times (load average 0.19 at the start and 0.55 at the end):

| Example | Largest frame | p99 | p99.9 | Frames over the period |
|---|---|---|---|---|
| Visuomotor, 60 Hz | 644 to 658 us | 17.7 to 17.9 us | 619 to 624 us | 0 |
| Visuomotor, 500 Hz | 632 to 875 us | 4.2 to 4.4 us | 55 to 253 us | 0 |
| Bimanual, 60 Hz | 1,893 to 1,915 us | 29.3 to 29.9 us | 1,021 to 1,035 us | 0 |
| Bimanual, 500 Hz | 1,901 to 1,916 us | 9.5 to 9.7 us | 11.5 to 25.9 us | 0 |

Visuomotor's ranges overlap at both rates. Bimanual's do not at 60 Hz:
the largest frame was 1,916 to 1,972 us in frames and 1,893 to 1,915 us
as times, and p99.9 1,035 to 1,043 us against 1,021 to 1,035 us. At
500 Hz, bimanual had one frame over the 2 ms period in 3 of 6 runs with
the limits in frames, none as times. The two sets ran at different load
(0.52 to 0.71 against 0.19 to 0.55), so these runs do not separate the
limits' effect from the load's. The largest frame at both rates is a
trial's end ([Where a frame's time goes](#where-a-frames-time-goes)).

### Two hands

2026-11-14, `--sim`, Release, with sig.h's pending
groups. The evidence for [Decisions: two hands](#decisions-two-hands).

| Check | 60 Hz | 500 Hz |
|---|---|---|
| `repro_unv` | 2 trials, `unverified` 0 | the same |
| `compare.py`, the six examples | No exact column differs; 70 of 70 CSV files byte-identical to the files with the group counted at once | the same, 70 of 70 |
| The model's harness, 1,000 cases (106001 to 107000; 107001 to 108000 at 500 Hz) | 112 refused (agreed), 50 hangs agreed, 4 mismatches, all at a GAP; no guard stop | 132 refused, 35 hangs, 7 mismatches, all at a GAP; no guard stop |
| A two-hand sample (below), seeds 108001 to 110500 | 1,271 cases ran: 1 guard stop | 1,275: 1 |

The model's generator makes one hand, so the harness never makes this
shape. The two-hand sample is a scratch script, not in the repository:
it takes the generator's cases, puts every other region on a second
absolute hand with samples at the same times at another point, and runs
the player alone (the model has one hand, so no rows are compared). The
seeds with no region (1,024 of 2,500 at 60 Hz, 1,022 at 500 Hz) and
those the pack refuses do not run. The stop left at each rate comes with
the group counted at once too: at 60 Hz condition 1 (a group let in
inside another's block, seed 109772), at 500 Hz 2 (c) (a cancelled
group's disarm, seed 109726).

### Two hands and a recenter with late reports

The Linux desktop, `--sim`, 2027-01-02. Generated sessions: one or two hands
(0.5 to 8 kHz, rests with no report, `display_px` or `workspace_cm`), a
cursor from one hand, `mean` or `x` and `y`, with and without `gain` and
`about`, one to four regions on the cursor or a hand, a movement, one to four
states, recenters at a state's start and after a wait, one or two templates
in turn, each role 0 to 33 ms late. Every cursor place in a sample and a
frame trace, every exit, hit, movement and signal column is compared with a
calculation from the samples alone.

| Sessions | Rate | Trials | Sessions that differ |
|---|---|---|---|
| 6,000, relative hands | 60 Hz | 17,966 | 150 |
| The same | 500 Hz | 17,950 | 54 |
| 3,000, two pens, no recenter | 60 Hz | 8,921 | 6 |
| The same | 500 Hz | 8,921 | 1 |
| 1,500, 4 ms late, the poll 12 ms before the onset | 60 Hz | 4,469 | 10 |
| The same, 1.5 ms | 500 Hz | 4,469 | 5 |

None has full logs or a trial that waits for the hands to stop. On that build,
the sessions that differ have a later state that starts with a recenter (189
with relative hands, 15 with the early poll) or a movement in a trial that
ends within its first frames (17), both measured in
[Recenters and movements](#recenters-and-movements), or the lead rule's timed
exit with the template's roles on time (5,
[Late input: open](#late-input-open)).

Frame work at 500 Hz, `--measure`, CPU 2, load 1.5 to 2.4, five runs each, the
median: three cursors, three regions, a peak and two traces, 20 trials in two
templates, with two recenters a state. p50 (p99) in us:

| Reports | Both on time | Both 4 ms late | 4 and 2 ms late |
|---|---|---|---|
| 1 kHz | 4.0 (7.2) | 16.5 (19.3) | 18.4 (21.7) |
| 8 kHz | 19.7 (28.7) | 319.6 (342.5) | 343.5 (366.6) |

On time and both 4 ms late, a build without the two rules is within 2%. The
logs' part for the wait adds to a template's graph 0.2 to 0.8 MB of 6.9 to
7.7 MB for that definition at 4 ms late, 0.3 to 1.6 MB of 11.5 to 16.9 MB for
the bimanual example's two, and nothing with every bound 0.

### Recenters and movements

The Linux desktop, `--sim`, 2027-01-02. Generated sessions, 600 a cell, three
trials each: one or two hands (0.5 to 2 kHz, rests with and without reports),
a cursor of one or both with and without `gain` and `about`, one to three
regions, one to four states or an `events` list, recenters first in a state
and after other steps, timed entries off the frame grid, and in 4 of 5 a
movement with or without `origin`, from a stimulus, a state, a region or
nothing. Every exit, its time, its frame, the outcome and the response's time
are compared with a calculation from the samples alone. Sessions that differ,
with the recenter rules and on the build before them:

| Late (hand, left), poll | 60 Hz | 120 Hz | 500 Hz | 60 Hz before | 120 Hz before | 500 Hz before |
|---|---|---|---|---|---|---|
| On time | 1 | 0 | 0 | 155 | 141 | 139 |
| 4 and 4 ms | 0 | 0 | 0 | 149 | 135 | 135 |
| 4 and 1 ms | 0 | 0 | 0 | 149 | 134 | 135 |
| 33 and 4 ms | 0 | 0 | 0 | 143 | 146 | 142 |
| 4 and 4 ms, poll 1.5 ms early | 0 | 0 | 0 | 147 | 135 | 139 |
| On time, poll 1.5 ms early | 18 | 18 | 49 | 163 | 155 | 176 |

Of the 2,618 sessions that differed on the build before, 2,055 have a wrong
reaction time first; 44 of the first row stopped on the guard. The one of the
first row has a hold that a hand at rest ends. Of the last row's 85, 70 stop
on the guard: a report between the poll and the onset takes a hit back. The
other 15 were not read one by one ([Late input: open](#late-input-open)).

A movement from a region that is hit as a timed exit starts its state, or a
few ms after, with late input, needs a window that ends (`duration_s`,
`max_responses` or `response_ends_trial`) and a hand that moves then. 1,294
generated sessions with such a window and no recenter in a later state, at
60 Hz and 4, 20 and 4 ms late (the last with the poll 1.5 ms early), 120 Hz
and 500 Hz: 60 of 6,470 give other files than with the events of a poll taken
before its timed exits. 50 of them differed from the samples and do not now;
in the other 10 only `n_early` or the time-out flag changes. On time, none of
1,294.

Without a recenter in a later state, 6,400 generated sessions (60, 120 and
500 Hz, on time and late) and the six examples give the same CSV files as the
build before, but 12 sessions: one that did not end, and 11 with trials that
end before the movements' arm, where a movement is found (1) or one from
before the window is no longer in `n_early` (10).

Frame work at 500 Hz, `--measure`, CPU 2, nothing else measured or built, the
1-minute load 1.03 at the start and 0.96 at the end, the median of three
runs: two cursors, two movements, three regions, a peak and a trace, five
states, with two recenters a state or none. p50 (p99) in us, before and with
the rules:

| Recenters | Reports | On time, before | On time | 4 ms late, before | 4 ms late |
|---|---|---|---|---|---|
| None | 1 kHz | 2.9 (10.0) | 2.9 (10.2) | 13.8 (27.4) | 13.8 (27.3) |
| None | 8 kHz | 12.3 (46.3) | 12.2 (48.8) | 233.8 (429.2) | 234.5 (431.7) |
| Two a state | 1 kHz | 2.9 (18.3) | 2.9 (18.8) | 16.8 (32.5) | 16.9 (32.6) |
| Two a state | 8 kHz | 12.3 (94.6) | 12.5 (99.6) | 382.6 (477.2) | 382.9 (481.7) |
| The same, the movements from such a state | 1 kHz | 2.9 (18.4) | 2.9 (18.8) | 16.8 (33.1) | 16.9 (33.2) |
| The same | 8 kHz | 12.4 (95.0) | 12.5 (99.1) | 382.7 (477.0) | 382.7 (482.2) |

A movement from a state that starts with a recenter (D44): the same runs, 600
sessions a cell of two to four states with such a state as the `from`. 0 of
9,000 differ in the first five rows at the three rates, and 44 of 1,800 in the
last, 40 of them on the guard. 4,172 sessions with no such movement give the
same CSV files with the window at the state's entry.

A recenter before a state, `{"wait_s": w}` and then the recenter as a state's
last step, and the region in the next state's exits: 14 waits from 0.0134 to
0.5 s, 60 and 500 Hz, on time and 4 ms late. With the arms at the state's
entry, a hand that the recenter takes out of the region gives a hit in 4 to 8
of 14, and a hand at rest that it puts in gives none in as many; with an
instant state between the two, in 8 on time and in all 14 late. With the arms
at the recenter or later: 0 of 14 in each.

### Arms in the past and the settle

`--sim`, Release, the model's harness. The rows give the build of each
run; the evidence for each choice is in
[Decisions: late input and arms in the past](#decisions-late-input-and-arms-in-the-past).

| Run | Result |
|---|---|
| 2026-11-13, with sig.h's window and the settle; the model without the settle's reading. Seeds 0 to 19,999; `GEN_MULTI=1`, seeds 0 to 4,999 | 131 mismatches (30 at a GAP); 33 (10 at a GAP). The model takes a timed exit (phase T) before a hold that ended by the frame's onset, which it finds only after the evaluate (phase F); the player takes the hold first (rule 4). With the window and no settle in the player: 3 mismatches, all at a GAP |
| The same, with the settle's reading in the model (in `resolve()`: phases T and F add holds met by the onset as candidates, phase P holds met by a response's time) | 20,000 cases: 5 mismatches, all at a GAP (`arm-order`, `tie-steps-end`, `future-arm-hit`, `future-arm-hold`); 5,000 multi-press cases: 0 |
| `sig_arms` over the harness (25,000 cases, the settle's reading) | 18,325 arms run again, 66 superseded hits, 0 retracted, 0 rows or derived events stale, 0 fallbacks, no guard stop |
| `compare.py`, the six examples, the same build | Visuomotor and bimanual: 176 arms run again, all else 0 |
| 2026-11-14, the guard on `unverified`. Seeds 72001 to 82000; `GEN_MULTI=1`, 29001 to 34000 | 57 and 22 mismatches, all at a GAP, with and without the guard's exception. Without it: `unverified` above 0 in 4 of 4,878 sessions (41 arms) and 3 of 2,394 (16 arms). With it: 0 in all 7,272 sessions |

### Signal roles on a rig, measured

2026-11-18, the build with the wait for complete input
and signal roles on a rig. The Linux desktop at 60 Hz, real runs.

#### A raw mouse's lateness

The player's `late_seen_s` per role (`session.json`) is the largest
`P' - t` of a sample, where `P'` is the poll before the one that read
it. Two uinput mice at 1 kHz each for 60 s, 2026-11-16 (the date in
`V2_RAW_MOUSE_LATE_NS`'s comment; the build is of 2026-11-18):

| Load | `late_seen_s` | Reports past the 4 ms bound |
|---|---|---|
| none | 0 (58,000 samples a mouse) | 0 |
| a busy loop on each of the 20 cores | 1.6 ms | 0 |
| 40 busy loops | 15 to 36 ms | 59 to 395 a mouse; 1 of 3 runs stopped on the guard (reports before sig.h's window) |

Frame work (`--measure`, two mice at 1 kHz each, 30 s, idle): p50
183 us, p99 215 us, max 270 us; no frame over the period.

`real_test.py signals_examples`: bimanual (two mice by click) and
visuomotor (one role, `device` `any`, two mice moving) for 15 s on
circles at 500 reports a second a mouse, then Shift+Esc: no guard stop,
0 or 1 frame dropped, under 60 frames of no trial between trials.

#### Hand-moved mice

Two USB mice moved by hand: a Dell Universal Receiver and an HP USB
Optical Mouse. The profiles are the real cases' (0.25 px a count for
visuomotor, 0.0078125 cm a count for bimanual), not a measurement of
these mice.

| Run | Result |
|---|---|
| bimanual, two roles bound by click; the receiver unplugged in trial 0 and bound again by a click 13.8 s later | The bindings in order: left, right, left removed, left. In the trace, left changed in 252 of 332 frames before the removal, in 0 of 825 while unbound (right in 191 of them), and in 451 of 697 after the click. Stopped with Shift+Esc 31 s into the first trial's 46 s of tracking |
| visuomotor, `device` `any` | Both mice moved the cursor, with no click. The reach ended at (-5.5, 270.75) px for a target at (0, 268.8) |
| visuomotor, `device` `click` | Only the bound mouse moved the cursor; the other's 268 reports went to `other_mice`. Both reaches ended on their targets |
| Each run | 0 frames dropped, `late_seen_s` 0, 0 reports past the bound, 0 samples or inputs lost, no guard stop. Largest `evaluate_s` 1.68 ms (bimanual) |

Scroll reports (`YIN_AXIS_WHEEL`) go to `raw_mice`'s `wheel`, not to
`absolute`, which is for tablets and virtual machines; scroll reports
counted in `absolute` (12 and 2 in two runs) are why. Not reached by
hand: a bimanual trial's end, the reach blocks and visuomotor's
rotation.

### Gaze roles on the mouse emulation

2026-12-17, a build without the display's onset offset, real runs on
the Linux desktop at 60 Hz.

`real_test.py gaze`: the example (`tests/player/gaze`) on the mouse
emulation, 1 kHz, eye `both`, a uinput absolute pointer on a path.

- 4 trials, each fixated and ended with the gaze at (+200, 0) px within
  2 px. The middle button held 0.4 s in one cycle: one trial's
  `signal_lost` 1.28 s after its onset; `track_losses` 2 (one each eye).
  14,272 samples, at most one a tracker sample; `late_seen_s` 0.46 ms;
  the input bridge lost nothing; no sample of one eye; 0 frames dropped.
- 2 kHz with each stamp 10 ms early and a poll's last right eye held to
  the next poll (`--test-eye-split 0.01`): 15,058 to 15,090 samples,
  `one_eye` 0, `before_start` 40 to 42, `late_seen_s` 10.9 ms, each trial
  ends at (+200, 0).
- One 1.5 s frame at 2 kHz (`--test-stall 1.5`): the bridge lost about
  1,975 records and the session stopped, exit 1, in about 5 s.

`real_test.py devices_resp` (the fake VPixx button, 4 runs of 16
trials): `rt_s` equals the press minus `pic_onset_s` (the flip record's
onset, `onset_src` 1, a whole microsecond under GLX_OML) to the ns in 64
of 64 trials. The `onset` row of `events.csv` is the timeline's landing
(the plan); it differed from the flip record's onset by -0.84 to
+1.16 us.

Frame work at 2 kHz binocular. Release, desktop open, load average
about 0.4 to 0.9 at each start, one run at a time; `tests/player/gaze` (a
cursor, a `signal_lost`, a fixation region and a trace on the gaze)
on the mouse emulation (`--test-eye-mouse-hz`, both eyes, `eye`
`both`), a uinput pointer on a path; 12 trials, about 2,600 frames a run;
`--measure` (the frame's work, the poll and the graphs included):

| Gaze | Events a frame | p50 | p99 | p99.9 | Max |
|---|---|---|---|---|---|
| 50 Hz, both eyes | 1.7 | 56.0 us | 96.1 us | 118.5 us | 147.4 us |
| 2 kHz, both eyes, eye `left` | 67 (33 taken) | 129.1 us | 188.4 us | 394.1 us | 402.3 us |
| 2 kHz, both eyes, eye `both` | 67 (33 means) | 161.3 us | 190.3 us | 391.6 us | 393.4 us |
| 2 kHz, `both`, profile build (8 trials) | 67 | 124.4 us | 201.6 us | 393.5 us | 402.1 us |

So about 70 to 105 us a frame for 67 events, under 1 % of a 16.7 ms
frame. The largest frames are trial starts: 345 us with the `trace`
control, 74 us without it (the profile build's run with no trace). The
profile build (`linux-trace-ring`, `--profile`, 8 trials) splits the
frame's p50: the poll (the bridge's 67 events, routed) 39 us, the graph
feed (`sig.samples`, 33 samples into the template's graph) 67 us, the
draw 10 us. Without the trace control the feed is 61 us. The feed is
about 2 us a sample. docs/sig.md's "The fixation check: cost" table gives 3.35 us for 33
samples through a lowpass at latency 0 and 24.0 us at 10 ms: the
player's frame starts about a period after the newest sample, so each
sample is a late call, and this graph has more nodes. Not measured: a
real tracker, and a 500 Hz display (8 events a frame).

### Onset offset runs

2026-12-17. No photodiode is attached: the offset is a
made-up value, 0.012345679 s.

- `--sim`, two profiles, one with the offset and one without: every
  `target_s`, `planned_s`, `onset_s` (`frames.csv`), `t_s` and
  `deadline_s` (`events.csv`) and `s_onset_s`, `s_offset_s`
  (`trials.csv`) differs by exactly 12,345,679 ns, and no other column
  changes (`rt_s` the same, as `--sim`'s scripted press moves with the
  onset). `session.json` `display_onset_offset_s`: 0 and 0.012345679, the
  check `none`; no field without `--rig`.
- `--sim`, the gaze definition with `--samples` at the same clock times
  in both runs, 50 ms after the first onset of the run without the
  offset: every common frame's `onset_s` and trial 0's onset row move by
  exactly +12,345,679 ns; `near_s` (0.2 s from the first sample) is
  exactly 12,345,679 ns less (0.250000000 s, then 0.237654321 s).
- A real run, `devices_resp` with the offset (the fake's presses keep
  their own 700 ms clock), 12 trials: each `pic_onset_s` is a whole
  microsecond plus 679 ns (GLX_OML's UST plus the offset), and `rt_s` is
  exactly the press minus that onset, so it is the offset less than the
  press minus the vblank.
- A real run, the oddball example with a TriggerBox on a pty pair, 12
  trials, with the offset: 1,282 frames, 0 dropped. Each flip record's
  onset is a whole microsecond plus 679 ns. Each of the 12 codes at a flip
  has an onset of its trial as its deadline; write start minus deadline
  p50 2.0 us, max 2.6 us. The same run without the offset: every onset a
  whole microsecond, p50 2.1 us, max 4.5 us.

### Device roles on the fakes

2026-12-14 to 2026-12-18, real runs on the Linux desktop at 60 Hz; each
item gives its date. The build of 2026-12-14 had no display onset offset
and no tracker's log rows; the build of 2026-12-17 had no parallel
roles. No tracker, VPixx device or parallel
port is attached: the runs use the fakes of tests/adapt, the EyeLink
library at 1000 Hz (its tracker's file is 4096 bytes) and libdpx with its
own 120 Hz syncs.

- The oddball example with its trigger role on the VPixx device and an
  EyeLink role marked at the same flips, 16 trials (2026-12-14): 0 failed
  codes on each role, every code at its flip in `events.csv` (16 on each
  role), every VPixx row with its marker; 28,545 samples in
  `streams/eye.csv` over 28.5 s (1000 a second), 0 dropped; 85
  RESPONSEPixx rows, 457 tracker events.
- The marker times: from 0.54 ms before to 2.8 ms after the flip over
  five runs (2026-12-14). The fake's syncs are not the display's, so
  this is the phase between two clocks, not a latency.
- Frame work, p50 (p99): 29.9 us (60.2 us), max 361 us, in a `devices`
  run (2026-12-17); 32.1 us (60.3 us) in an `oddball` run, load average
  0.8 (2026-12-14); 0 frames over the period. Under a load average of 7
  to 8 (other jobs), four `devices` runs gave 46 us to 98 us and
  `oddball` 66 us (2026-12-14). The eye stream adds one copy a sample to
  the writer's side buffer (`pl_wq_push_row()`), 17 a frame at 1000 Hz
  and 60 Hz.
- The tracker's log of a `devices` run, 8 trials (2026-12-17): 34 `eye_*`
  rows, 5 `eye_command` rows (2 SAVE, 2 CONNECT, 1 RESTORE) each with its
  command and reply, `eye_file` open, close and receive 4096; 14 CLOCKS
  rows over 14.2 s; `commands_failed` 1 (the fake refuses
  `bad_setting = 1`), `eyelink_mode` 4 (recording); `device_ring_lost` 0.
- A parallel role on `parallel:/dev/parport90`, with no port installed
  (2026-12-18): the start stops after the 3 s wait, before the display and
  the data set; `strace` showed the reader opening `/dev/parport90`
  (ENOENT) 3 times in the 3 s. The key `parallel:0x378` stops the start
  at once (36 ms).
- An early end's close with a push held in the tracker's gate
  (2026-12-18): it waits 1.5 s and writes its line on stderr;
  `pl_xdev_quiet()` then returns in under 100 ms.

### Allocations

Heap calls on the frame thread inside `pl_frame()` (`player_alloc_test`;
other threads, such as SDL's, the GL driver's, the writer and the device
readers, are not counted): 0 in each run.

| Run | Date |
|---|---|
| The four version 1 examples, `--sim` | 2026-11-09 |
| The four version 1 examples, a real run (`--real`, full screen, 11 keys each, pty codes) | 2026-11-10 |
| The two version 2 examples, `--sim` (`--samples`) | 2026-11-11 |
| The `devices` run on the fakes, with the log rows, the marks and the DOUT codes | 2026-12-17 |
| The four examples with oddball's `device_text` rows, a real run | 2026-12-20 |

## What a real-window run needs next

- A tier for a keyboard role: the rig profile's family, a rule for a
  host-stamped input, and a loopback (How-to: give a keyboard a tier).
- A tier for an output role: ysp/rigfile.h has no tier rule for an
  output (devices_spec.md section 8 proposes one after a write-to-edge
  loopback).
- A real window on Windows (COMPOSITION, DXGI_FLIP) and macOS (METAL): CI
  builds the player there and runs `--sim`; no real run was made.
- A photodiode run for the display's onsets and a line-in run for a
  sound: the tiers in the data are the screen's software times. The
  player applies the profile's `display.onset_offset_s`, but no
  run here had a measured one. A sound
  in a real run uses `YAU_BACKEND_AUTO` (ALSA exclusive on Linux); no
  worked example has one, and no real run played one.
- A real response box (XID) and a real trigger box: the devices here were
  a TriggerBox and a LINE board emulated on pty pairs.
- `clock.csv`: the devices' clock fits are not logged. An eye tracker's
  CLOCKS records are in `streams/<role>_clocks.csv`; its fits
  are not.
- The loop as ysp/app.h's `yscr_run` when rig_spec 4.2.1 exists: `pl_run`
  and `pl_frame` are its two parts.
- A removed mouse is seen only through SDL's `SDL_EVENT_MOUSE_REMOVED`,
  whose id is the raw reader's on Linux X11 only for a mouse X lists. On
  macOS (IORegistry ids) and for a node X does not list, the removal is
  not seen: no click is asked for, and a trial that waits on the role
  waits until Shift+Esc. The fix is to read the screen's `YSCR_EV_DEVICE`
  records, which use the reader's ids (a screen ring the player drains).
- Version 2 signal roles from other devices: a pen (ysp/screen.h delivers
  no pen events), an absolute pointer, a stream sample; a stable mouse
  key for unattended sessions; the calibration procedure of signal_spec
  5.5; a photodiode run for the cursor's latency.
- Gaze roles: Pupil gaze on the display (ysp/eye.h's
  `desc.map` and its surface markers); a webcam role (refused at open);
  a measured `late_s` for each tracker model; the cursor's `lowpass_hz`
  and `also` of signal_spec 15.5 (not in the format).
- The role samples as input rows of `events.csv` (F30).
- An EyeLink file after a reconnect (the player opens none, so the file
  ends at the loss), and the time of a copy on a real link.
- Recording per trial in place of per session (EyeLink's usual
  `start_recording` at each trial, with a `TRIALID` message): smaller
  files and a drift check between trials, but a gap of 10 to 50 ms at each
  start. Recommended: keep the session recording until a definition asks
  for drift checks; then a template key, not a player default
  ([eye_targets_design.md](eye_targets_design.md) proposes a node key,
  `drift_check`).
- A Pupil Labs device records into its own app when the player starts its
  recording; nothing copies that recording (documented in "How-to: use an
  eye tracker or a VPixx device").
- A run with a real EyeLink, a real Pupil device and a real VPixx device:
  every run here used the fakes of tests/adapt.
- A VPixx role's output tier: ysp/rigfile.h has no rule (devices_spec.md
  8 proposes tier 1 for a video-locked output after a loopback).

## Not verified

- Gaze roles on a real tracker: the runs used `--sim` and the
  mouse emulation. A real EyeLink's or Pupil device's lateness, a lost
  eye's PROXIMITY, and the pairing of `both` with a tracker's own event
  order were not seen.
- The close's gate with a real second thread: the tests hold a push on
  the test's own thread. This is also true for the early end's close of
  a tracker.
- A `parallel` role on a real port: no port is installed here,
  so only the failed open of a missing port ran.
- `before_start` while a click binds a mouse, and the track losses
  before the session's start: no test has a gaze role beside a raw
  mouse role, or a PROXIMITY 0 before the first poll.
- A display faster than 60 Hz: the 500 Hz numbers are `--sim`'s. No 500 Hz
  display, photodiode run, GLX_OML swap events at 2 ms or flip-record lag in
  frames was measured. `PL_RECORD_LAG_NS` keeps 60 Hz's 2 frames as a time.
- Signal roles on real hardware mice: the tests use uinput mice
  (tests/player/real_test.py, `signals` and `signals_examples`), on
  Linux X11 only. Three short runs with hand-moved mice
  ([Hand-moved mice](#hand-moved-mice)) did not reach a bimanual
  trial's end, the reach blocks or visuomotor's rotation. No Windows or
  macOS run was made.
- `pl_v2_poll_screen()` under player_alloc_test: the alloc case runs the
  four examples without signal roles. A click prints to the console
  (stdio).
- The sound lead on a real device at 500 Hz: `--sim` has the null device,
  and no test sees when a sound is scheduled.
- A real run on Windows or macOS.
- A fuzzed definition in a real run: `tests/fuzz/player_fuzz.c` loads,
  lowers and runs each input on `--sim` only.
- A photodiode or line-in measurement: no tier here is a measured one.
- A real XID box, parallel port or trigger box, and a real USB board's
  identity (its serial number and location: the tests set them by hand on
  pseudo-terminals); a role with direction `both` (it opens as an output;
  its events go to the input bridge; no rule).
- The EyeLink file's open, close and copy on a real Host PC: the
  fake writes its file at once. What a real `receive_data_file()` does
  with a file that a lost link closed is not known.
- An eye tracker or a VPixx device: the fakes only, in process
  (`test_player_devices`) and as a library (real_test.py, `devices`). The
  fake VPixx device's syncs keep their own 120 Hz, so the marker times in
  those runs say nothing of a real device's latency. A real tracker's
  reconnect inside a session ran only on the fake's lost link.
- A real run with a sound stimulus: how late a sound at the start of a
  state is on a real device.
- A panic keeps the rows the writer wrote; a trial that ended in the 2 ms
  before a hang, or whose last flip record or codes' records never came,
  can lose its row. Measured only with the test hang (`--hang-at-trial`).
- The wait for the flip record on a real display: no landing frame was
  late in these runs, so the wait was never longer than the record's
  usual arrival; the `--sim` test and the header's test show the late
  case.
- A rule's codes from two input roles into one output: the arms are kept
  per output and the press time picks one; no rig here has two boxes.
- `aep`, `artwork`, `video`: refused.
- Version 2 in a real run: the trace rows' path through the writer's side
  buffer (`pl_wq_push_row()`) runs only in a real run; `signals_examples`
  reaches it with bimanual's and visuomotor's traces, but no check reads
  those rows. `--sim` writes the rows in place.
- A real run's trial-end cost with traces: the copy to the writer is
  measured alone (about 0.1 ms for 1,878 rows,
  [Where a frame's time goes](#where-a-frames-time-goes)), not in a real
  run.
- The tracker's log of a real EyeLink or Pupil tracker
  (hardware_runs.md, Run 7 and Run 8).
- Eye tracker texts: 128 or more texts lost in a row, and a deep reorder
  (a writer descheduled across 8 or more other texts) that splits a text
  into two rows.
- A sound device named by a part of its name in the rig profile, and a
  profile's `monitor` or `audio.device` on Windows or macOS.
- `real_test.py signals_examples` stopped on an internal guard on the
  Linux desktop on 2026-12-17 (`late: ... logs full`); the cause is not
  known. It is not a flush that waits for the newest report, which gives the
  same message in `--sim`: a real run waited for the input to the trial's end
  then too. 4,400 generated `--sim` sessions with the poll 1.5 or 12 ms
  early and the hands 4 ms late do not show it. The test did not run again.
- Format version 2 on Windows, macOS and emcc.
