# ysp/device.h

This page explains the design of `ysp/device.h` (the device layer) and of
`ysp/rigfile.h` (the rig profile). The headers' manuals are the
reference: OUTPUTS, AT THE FLIP and ROLES of `ysp/device.h`; THE FILE,
CHECKS AT LOAD and BINDING of `ysp/rigfile.h`. This page has the how-to
guides, the design by topic, the decisions that the plan
(`docs/devices_spec.md`, steps 2 and 3 of section 14.2, and 11.2) left
open, the measurements, and what needs the user's hardware.

The numbers come from these machines: a Windows 11 laptop with an Intel
Core i7-1360P (Iris Xe graphics), also with WSL2 Ubuntu 22.04; a Linux
desktop with an Intel Core i5-14500 (Debian 12, kernel 6.11 liquorix);
and an Apple M2 Mac mini (macOS 27.0.1). Each measurement names its
machine.

## How-to: run the photodiode board

1. Wire the photodiode module's digital output to pin 2 of a Teensy 4.x
   or a Raspberry Pi Pico (light gives HIGH; define `YSP_INVERT 1` if it
   gives LOW). For a bare photodiode on an analog pin, define `YSP_ANALOG 1`
   and set `YSP_PIN`, `YSP_HI` and `YSP_LO`.
2. Compile and upload `firmware/ysp_line/` with the Arduino IDE or
   arduino-cli:
   ```
   arduino-cli compile --fqbn teensy:avr:teensy41 firmware/ysp_line
   arduino-cli upload  --fqbn teensy:avr:teensy41 -p <port> firmware/ysp_line
   ```
   (`rp2040:rp2040:rpipico` for a Pico.)
3. Find its key: `photodiode_check --list`.
4. Check the board alone: `photodiode_check --key serial:16C0:0483:: --monitor 10`
   prints each edge, the state changes and the fit.
5. Tape it over the top-left corner of the display and run
   `photodiode_check --key <key> --csv run.csv` (WARNING: flicker up to
   30 Hz). It prints edge minus flip onset. To put the offset into the rig
   profile, see [set the display's onset offset](#how-to-set-the-displays-onset-offset-from-a-photodiode-run).

## How-to: write a match key by hand

1. List the ports: `device_out_latency --list`, `ysp.device.list_ports()`
   or `ysp_device('list')`. Copy the key of the device. Do not type it
   again from the serial number: the listing gives the escapes.
2. To match a device on any computer, make fields empty. A key must match
   exactly one listed port when the instance opens. `serial:16C0:0483::`
   is the one Teensy in serial mode on this computer: with one Teensy,
   use it. With two, the open is refused and its reason lists each
   Teensy's full key; copy the one you want. `serial:0403:6001:FT4ABC12:`
   is one FTDI cable at any location.
3. If you must type a serial number, write each of these bytes as `%`
   and two hex digits: `%` as `%25`, `:` as `%3A`, a space as `%20`, and
   each control byte and byte above 0x7E. Serial number `AB:12` is
   `serial:0403:6001:AB%3A12:`.
4. Write the location as the last field. Its `:` stays as it is.
   `1-1.4:1.0` names one interface of the port. `1-1.4` names the port
   and matches each interface on it.
5. Check the key: `ydev_key_match(key, listed_key)`
   (`ysp.device.key_match()`, `ysp_device('key_match', ...)`) must be true
   for exactly one listed key.
6. A port without a USB vid and pid (a motherboard UART such as
   `/dev/ttyS0` or `COM1`, and every port on macOS) lists as
   `port:<name>`. Copy that key as it is. On macOS, `ysp/serial.h` lists
   no USB fields, so a `serial:` key does not match any port there.

## Reference: match keys

| Key | Fields |
|---|---|
| `serial:<vid>:<pid>:<serial>:<location>` | vid and pid: four hex digits. serial: the USB serial number. location: the bus position (`1-1.4:1.0` on Linux, `Port_#0003.Hub_#0001` or an FTDI port letter on Windows) |
| `port:<name>` | The OS's port name, compared exactly (`port:COM5`, `port:/dev/ttyACM0`). `ydev_port_key()` writes it for a port without a USB vid and pid |
| `parallel:` | The parallel port transport: the only port the system lists (ysp/parallel.h). With no port or more than one, the open fails, and `ydev_wait_running()` gives ysp/parallel.h's reason, which names each port found |
| `parallel:/dev/parport<N>` | Linux only: a ppdev device, an absolute path. A PCIe card is often `/dev/parport1` (`ls /dev/parport*`) |
| `parallel:0x<BASE>` | Windows only: an I/O base, 1 to 4 hex digits, 0x1 to 0xFFFC (Device Manager, the port's Resources) |

| Rule | Detail |
|---|---|
| Escapes | `%` and two hex digits is one byte. `ydev_port_key()` escapes `%`, a space, control bytes and bytes above 0x7E in every field, and `:` in vid, pid and serial. It writes upper-case hex |
| The location | The last field. It runs to the end of the key, so a `:` in it stays as it is |
| Decoding | `ydev_key_match()` decodes both keys before it compares. Hex digits can be upper or lower case. A `%` without two hex digits is itself |
| Empty fields | An empty or missing field in the pattern matches every value |
| Case | Fields compare ASCII case-insensitively. Bytes above 0x7E compare exactly |
| A location without `:` | Matches the key's location up to its first `:`: the port, each interface on it |
| A location with `:` | Matches the whole location: one interface |
| Length | `ydev_port_key()` writes at most `YDEV_PORT_KEY_MAX - 1` (300) characters. It refuses a key that does not fit its buffer: it returns -1 and writes an empty string. A `desc.key` and a rig profile's key hold at most `YDEV_KEY_MAX - 1` (159) |
| Keys without escaped bytes | A key whose fields hold none of the escaped bytes is written as its fields are. This includes every Linux key with a `:` in its location |
| Keys written without escapes | A key in an older rig profile, written without escapes for a device whose fields hold an escaped byte, can match no device. Write it again from the device listing |

| Rule | Detail |
|---|---|
| One port | A `serial:` key must match exactly one listed port. A key that matches two or more opens none: the reason lists each one's full key and name. A key with empty fields that matches one port opens it |
| The pin | The first open that reaches RUNNING pins the instance (`ydev_stats.pin`). Later opens take only a port that matches the key and the pin. The pin is `serial:<vid>:<pid>:<serial>:` when that serial number names one listed port, else the port's full key |
| A board without a serial number | Its pin holds the location. If it moves to another USB socket in mid-session, it does not reconnect until you close and open the instance |
| One serial number on many boards | The pin assumes that serial numbers are unique. Some boards ship one constant serial number (a CP210x's default `0001`). Such a board swapped in after a loss matches the pin and is taken without a message. With two of them listed, the open is refused: unplug the others, or close and open the instance |
| Another board | A port that matches the key but not the pin is not opened. The reason names it. Close and open the instance to take it |
| One instance a port | The port opens exclusive (`yser_desc.exclusive`). A second instance in the process whose key gives a held port is refused: "`<port>` is held by role `<role>` in this process". When the OS refuses the open because another program holds the port, the reason adds "the port is held by another program (a serial monitor, an uploader) or handle: close it" |
| No USB identity | A port without a vid and pid has the key `port:<name>`. An older key `serial:0000:0000::` matches no port: write it again from the device listing |
| macOS | `yser_list_ports()` lists names only, so every macOS port has a `port:` key, and a `serial:` key matches no port |

The planned `hid:` key of `ysp/hid.h` (docs/hid_design.md, section 4.2)
uses the same escapes.

## How-to: send a trigger code

1. Find the output's key: `device_out_latency --list`.
2. Open an instance of its family, and wait until it runs. `ydev_open()`
   returns while the instance is still OPENING; an output before
   `YDEV_RUNNING` fails with `YDEV_ERR_STATE`, and its trigger is lost:

   ```c
   static ydev_device trig;
   ydev_desc d = { 0 };
   d.role = "trig";
   d.family = YBOX_TRIGGERBOX;          /* or BIOSEMI, MMBTS, LINES, LINE, XID */
   d.key = "serial:0403:6001:TB0123:";
   d.device = 2;                        /* or d.roles = &roles */
   d.ring = &log_ring;
   if (!ydev_open(&trig, &d)) die(ydev_error(&trig));
   if (ydev_wait_running(&trig, YRT_S(3)) < 0) die(ydev_error(&trig));
   ```
3. Call `ydev_out_pulse(&trig, 12, YRT_MS(2))` (12 for 2 ms, then 0) or
   `ydev_out_set(&trig, 12)` (hold 12), and check the result. Each call
   returns `YDEV_OK` or a `YDEV_ERR_*` (`ydev_strerror()` names it; the call
   does not write `ydev_error()`, because other threads may call it at the
   same time) and puts one `YDEV_REC_OUT` record in the ring:

   ```c
   int rc = ydev_out_pulse(&trig, 12, YRT_MS(2));
   if (rc < 0) fprintf(stderr, "trigger 12: %s\n", ydev_strerror(rc));
   ```
4. `ydev_close(&trig)` ends a pending pulse, writes 0 if a code is held,
   writes the family's close bytes (0xFF for the TriggerBox) and closes.

For the parallel port, include `ysp/parallel.h` before `ysp/device.h` and
set `d.transport = ydev_parallel_transport(&port)` with a zeroed
`ypar_port` and the key `"parallel:"`. That key opens the only port the
system lists. If the system lists no port or more than one,
`ydev_wait_running()` fails with ysp/parallel.h's reason, which names each
port found. To select one port, on Linux, give the device:
`"parallel:/dev/parport1"`. On Windows, give the base:
`"parallel:0xD010"`. `ydev_open()` refuses the other platform's form.
`ydev_stats.found` gives the port that opened: the key's path or
base, else ysp/parallel.h's name for the port, else its base as `0x<BASE>`.

## How-to: send the code at the flip

1. Include `ysp/screen.h` before `ysp/device.h`.
2. Set `d.pulse_ns` of the output (0 = hold the code).
3. Give the screen the output as a trigger channel:

   ```c
   yscr_trigger_desc ch = ydev_trigger_channel(&trig, 0);
   sd.triggers = &ch;
   sd.n_triggers = 1;
   ```
4. Between `yscr_begin()` and the flip, call `yscr_trigger(&scr, 0, code)`.
   The screen's deadline worker calls `ydev_trigger_fn()` at the planned
   vblank. Its OUT record has the FLIP flag and the deadline in `i64[3]`.

`examples/device/trigger_flip.c` does this on the simulated display.

## How-to: send a code at the response

A code sent from the frame loop goes out up to a frame after the press.
A response rule sends it from the response box's reader thread.

1. Open the output and wait until it runs ([send a trigger code](#how-to-send-a-trigger-code)).
2. Include `ysp/response.h` after `ysp/device.h` (or include it again
   after `ysp/device.h`), so that its rule helpers exist.
3. Make the rule's choices from the collector's choices, one code for
   each, and open the rule on the output:

   ```c
   static const uint32_t codes[2] = { 101, 102 };   /* choice 0, choice 1 */
   ydev_rule_choice ch[2];
   ydev_rule_desc rd = { 0 };
   static ydev_rule rule;
   if (yrsp_rule_choices(&rsp, codes, ch, 2) < 0) die("a choice the rule cannot read");
   rd.out = &trig;
   rd.choices = ch;
   rd.n_choices = 2;
   if (!ydev_rule_open(&rule, &rd)) die(ydev_rule_error(&rule));
   ```

4. Give the rule to the response box: `d.rule = &rule;` before
   `ydev_open()`.
5. In each trial, on the frame thread:

   ```c
   yrsp_arm(&rsp, f.onset);
   yrsp_rule_arm(&rule, &rsp);          /* a new window, no fire yet */
   ...                                  /* every frame: */
   yrsp_set_landing(&rsp, fired, n, STIM_ON);
   yrsp_update_frame(&rsp, &f);
   yrsp_rule_window(&rule, &rsp);       /* the window follows the onset */
   ```

6. At the end of the trial, before `yrsp_finish()`, call
   `yrsp_rule_sent(&rule, &rsp)`. The result then has
   `YRSP_R_SENT_MISMATCH` (in the `rsp_flags` column) when a code went
   out that the final responses do not match, or a response has no code
   ([response.md](response.md#codes-sent-v070)). `ydev_rule_get(&rule,
   &info)` gives the last fire's `code`, `t_event` (the press) and
   `t_before` (the write's start) for the row.
7. At the end of the session, close the response box, then the rule,
   then the output.

The output's record of the write has the `YDEV_OUT_RULE` flag and the
press's time in `i64[3]`. `examples/device/response_lag.c` does this and
measures both paths.

## How-to: measure an output's write-to-edge latency

The loopback of devices_spec section 12. The input is a board with
`firmware/ysp_line/` (pin 2 is its input, pin 3 its first output).

| Output | Wiring | Command |
|---|---|---|
| A USB-serial adapter's DTR | the adapter's DTR pin to the board's pin 2, grounds joined. A TTL-level adapter (3.3 V) only: an RS-232-level DTR (up to 12 V) needs a level shifter | `device_out_latency --out lines:serial:<vid>:<pid>:<serial>: --in serial:16C0:0483::` |
| A board's own output | the board's pin 3 to its pin 2 | `device_out_latency --out line:serial:16C0:0483::` |
| A trigger box's bit 0 | its bit 0 line to the board's pin 2, grounds joined (check the box's output voltage against the board's input range first) | `device_out_latency --out triggerbox:<key> --in <board key>` |

The program waits 6 s (`--warmup`) for the board's clock fit, sends 200
pulses (`--n`) of 5 ms (`--width`; 8 ms for `biosemi` and `mmbts`, which
refuse another width) 50 to 150 ms apart, and takes the first edge of
either polarity after each write. It prints n, missed, min, p5,
median, p95, max and mean in seconds, writes them with the samples to
`out_latency.txt` (`--file`), and prints the file's SHA-256: the rig
profile names the file by that hash (devices_spec 11.2). With `--store`
it also keeps the file in the rig profile's `loopback/` and writes the
role's binding and summary into the profile (next how-to). With a line
board as the output, it also prints the board's own time of each pin
change ("O" reports) minus the write.

`device_out_latency --sim` and `--sim --self` run the same procedure
against an in-process model and print the model's true latencies beside
the measured ones.

To check every data line of an output with the board's one input, add
`--walk`. For each line, the program asks you (on stderr) to move the
wire to it and to push Enter. For a 5 V output, move the divider's input
and keep the divider between the line and the board's pin. Then the
program sends each one-bit code (1, 2, 4, ...) 10 times (`--n`) and
prints a table of the edges: a row for each wired line, a column for each
code. It exits 0 when each line answered its own code in at least 90% of
the pulses, rounded up (all of them for `--n` 9 or fewer), and no other
code; 2 when stdin ends first. This finds a dead line, two swapped lines
and a short between two. `--lines N` checks lines 0 to N-1 only: the
family gives 8, 2 for `lines` and 16 for `xid`, and a line board with the
default firmware has one output pin (`--lines 1`). `--sim --walk` runs it
on the simulated adapter's DTR and RTS, and the simulation moves the
wire.

## How-to: keep a rig's devices and latencies in its rig profile

The rig profile (`ysp/rigfile.h`, devices_spec 11.2) is a JSON file in the
user's config folder: `%APPDATA%\ysp\rig\profile.json` on Windows,
`~/.config/ysp/rig/profile.json` on Linux. Tools write it; read it with
`rigfile_profile`.

1. Make the profile for the rig: `rigfile_profile --new booth-2`.
2. Find the devices' match keys: `device_out_latency --list`.
3. Bind each role to its device:
   `rigfile_profile --bind resp xid serial:0403:6001:FT4ABC12:` and
   `rigfile_profile --bind trig triggerbox serial:0403:6001:TB0123:`.
   A new binding drops the role's old loopback numbers.
4. Measure each output's write-to-edge latency into the profile (the
   wiring of the previous how-to):
   `device_out_latency --out triggerbox:serial:0403:6001:TB0123: --in <board key> --store --role trig`.
   The result file goes to `loopback\<sha256>.txt` beside the profile,
   and the profile gets the role's family, key and summary. For `biosemi`
   and `mmbts` at switch P, it also gets `pulse_s` 0.008: the box ends
   each code after 8 ms, and the rig's `pulse_s` replaces a program's
   other width. A role bound before to another device, or to the other
   MMBT-S switch, loses its `pulse_s`. For another family,
   `rigfile_profile --pulse trig 0.002` fixes the width.
5. Check the profile: `rigfile_profile`. It prints each role, the check of
   each loopback file (`ok`, `missing`, `changed`, `differs`), the notes,
   and the profile's SHA-256. Exit code 3 means that a file failed its
   check: that role runs with tier UNKNOWN.

A machine with two rigs keeps `<NAME>.json` beside `profile.json`: give
`--rig NAME` to each program. `--dir DIR` (`rigfile_profile`) and
`--rig-dir DIR` (`device_out_latency`, `rigfile_bounds`, `rigfile_onset`)
use another folder, for a test.

## How-to: measure an input's bounds

An input's bounds are its event time minus the true time of the event
(devices_spec 12, "Input device with a clock"). A tier 1 input needs them
(`yrig_source()`). The reference is a second board with `firmware/ysp_line/`:
it reports each change of its output pin in its own clock.

1. Bind the input's role in the profile: for example
   `rigfile_profile --bind photo line serial:16C0:0483:<serial>:` or
   `rigfile_profile --bind resp xid serial:0403:6001:FT4ABC12:`. The role's
   family must be `xid`, `line` or `photo`.
2. Wire the reference board's pin 3 to the input, grounds joined: a line
   board's pin 2, a box's external input, or a relay on a button. A
   mechanical relay's operate time and bounce go into the bounds; prefer an
   optocoupler or a solid-state relay.
3. Find the reference board's key: `rigfile_bounds --list`.
4. Run `rigfile_bounds --role photo --ref serial:16C0:0483:<serial>: --store`.
   The program waits 6 s (`--warmup`) for both clock fits, pulses the pin
   200 times (`--n`) for 20 ms (`--width`), 50 to 150 ms apart, and matches
   each of the 400 changes to the first press or release of the input
   within 10 ms. It prints n, missed, extra, lo, p5, median, p95, hi and
   mean in seconds, writes them with the samples to `in_bounds.txt`
   (`--file`), and prints the file's SHA-256.
5. If at least 90% of the changes matched and the input sent no other
   event, `--store` keeps the file as `loopback\<sha256>.txt` and writes
   `roles.photo.bounds`. Each difference is widened on both sides by the
   widest bracket the reference board's clock map rested on at that change,
   and 1 us; lo is the least of these, hi the most. The file also keeps the
   raw least and most difference (`raw_lo_s`, `raw_hi_s`). Otherwise the
   exit code is 1 and the profile does not change.
6. Check: `rigfile_profile` shows the bounds with the check `ok`. The role
   now gets tier 1 from `yrig_source()`.

`rigfile_bounds --sim` runs the same procedure on two simulated boards on a
virtual clock and prints the model's truth beside the measurement.

## How-to: set the display's onset offset from a photodiode run

1. Run the photodiode on the display with a CSV:
   `photodiode_check --key <key> --csv run.csv` (or
   `screen_loopback <port> 3600 run.csv`). Use a run that exits 0: no edge
   missing or extra. Leave `desc.onset_offset_ns` at 0 for the run; both
   programs do.
2. Run `rigfile_onset run.csv --store`. It reads each row's
   `photodiode_ns - onset_ns`, writes n, min, p5, median, p95, max, mean,
   SD, the median of each polarity, `onset_offset_s` (the median) and the
   samples to `display_onset.txt` (`--file`), and prints the file's SHA-256.
   `--store` keeps the file as `loopback\<sha256>.txt` and writes
   `display.onset_offset_s` and `display.latency` into the profile.
3. If the CSV has rows of two presentation paths (composed and
   independent, for example), the program refuses it. Give `--path N` to
   keep one path; the offset is for that path only.
4. The player gives the profile's offset to the screen and
   writes it to `session.json` (docs/player.md, "The display's onset
   offset"). In your own program, give the profile's
   `display.onset_offset_ns` to `yscr_desc.onset_offset_ns`.
   `rigfile_profile` shows the run with its check; a changed or missing
   file, or an offset edited by hand, gives a note.

## How-to: set the rig's viewing geometry

Sizes in degrees of visual angle need the distance from the eye to the
screen and the size of a pixel on it. The rig profile keeps them in
`view` (ysp/rigfile.h, VIEWING GEOMETRY).

1. Set the display to the mode the experiments use, full screen.
2. Measure the distance from the eye to the screen's center along the
   line of sight, in mm (the chin rest's position).
3. Measure the width of the lit image on the screen, in mm, edge to edge,
   and read the mode's width in pixels.
4. Run `rigfile_profile --view DISTANCE_MM WIDTH_MM WIDTH_PX`, for example
   `rigfile_profile --view 570 518.4 1920`. It writes the profile and
   prints the pixels per degree at the center (36.8496 for that example).
5. Give the profile to the program: `trial_2afc_adaptive --rig NAME` (or
   the default profile). In C, `yrig_ppd(&prof)` gives the pixels per
   degree; for ysp/gfx.h's `ygfx_view` of a drawable w pixels wide, use
   `distance_mm` and `w * width_mm / width_px`.

The hash of the profile changes with `view`, so a data file's header
names the geometry its degrees came from. Change the chin rest or the
mode, and measure again.

## How-to: name the rig's sound device and display

Without a name in the profile, a program plays to the OS's default sound
device and opens the primary display. A cable, a driver update or a
desktop setting can change both, and the program does not see it. The
rig profile keeps the names in `audio` and `monitor` (ysp/rigfile.h,
OUTPUTS).

1. Find the sound device. Run the player once and read `audio_device`
   in its `session.json` (`name` and `id`; the `audio` describe line has
   `device='...'` and `id='...'` too). In C, `yau_list_devices()` lists each device's name
   and id.
2. Set it: `rigfile_profile --audio "ALC3246 Analog"`. Give a part of
   the name that only one device has, or the id. On Linux an ALSA id
   (`:1,3`) holds the card number, which can change between boots when a
   USB card is plugged in: prefer a part of the name there.
3. Find the display. `yscr_displays()` gives each display's name and
   desktop bounds (x, y, w, h); the player's `session.json` gives the one
   it opened.
4. Set it: `rigfile_profile --monitor "DELL U2412M" 1920,0,1920,1200`.
   Give `-` for the name to match by bounds only (two monitors of the
   same model), or leave out the bounds to match by name only (a
   rearrangement of monitors of different models). With two X screens
   on Linux, each screen's displays start at 0,0, so give the name. Every part you give
   must match one display, and only one, or the program refuses to start
   and lists the displays.
5. Check: `rigfile_profile` shows `audio:` and `monitor:` lines.
   `rigfile_profile --audio null` and `--monitor null` remove them.

The hash of the profile changes with `audio` and `monitor`, so a data
file's header names the devices its times came from. In Python,
`Profile.set_audio()` and `Profile.set_monitor()` do the same; in MATLAB and Octave,
`ysp_rigfile('set_audio', p, device)` and `ysp_rigfile('set_monitor', p,
name, [x y w h])`. A PsychoPy or Psychtoolbox program opens the display with
`ysp.screen.find_display(**prof.monitor)` or `ysp_screen('find_display',
m.name, m.bounds)` (`m` from `ysp_rigfile('info', p).monitor`), and the
sound device with `audio.device` as `ysp.audio.Audio(device=...)` or
`ysp_audio('open', struct('device', ...))` takes it.

In the file:

```json
"audio": { "device": "ALC3246 Analog" },
"monitor": { "bounds": [1920, 0, 1920, 1200], "name": "DELL U2412M" }
```

## How-to: set a signal role's adapter

A version 2 definition with a signal role (experiment_format.md 3.5)
needs the rig to say which device feeds the role, in which units and at
which scale. The rig profile keeps this in `signals` (ysp/rigfile.h,
SIGNALS). The first adapter is a raw mouse: its counts, times a
scale, summed.

1. Find the scale. Move the mouse a known distance on the desk and read
   the count, or take the scale from a calibration. For
   `trial_bimanual`, 0.25 px per count at 32 px per cm is 0.0078125
   `display_cm` per count.
2. Choose the device. `click` binds the mouse that the participant
   clicks at the start, one role at a time. `any` takes every mouse's
   counts, so it must be the only raw mouse signal in the profile.
3. Set each role:
   `rigfile_profile --signal left display_cm 0.0078125 click` and
   `rigfile_profile --signal right display_cm 0.0078125 click`.
   For a y axis that points up, give a negative y scale:
   `0.0078125,-0.0078125`.
4. For bounds on the sum, or a measured `late_s`, edit the file (see
   below) and run `rigfile_profile` to check it.
5. For display units, set the viewing geometry too (the previous
   how-to): a profile in `display_cm` that feeds a `display_px` or
   `display_deg` role converts through `view`. Without `view`, the
   program refuses the start.

A signal in the file:

```json
"signals": {
  "right": {
    "adapter": "raw_mouse",
    "bounds": { "hi": [20, 15.5], "lo": [-20, -15] },
    "device": "click",
    "late_s": 0.004,
    "per_count": [0.0078125, -0.0078125],
    "units": "display_cm"
  }
}
```

`rigfile_profile --unsignal ROLE` removes a role. The hash of the
profile changes with `signals`, so a data file's header names the scale
its positions came from. In Python, `Profile.set_signal()` does the same
with bounds and `late_s`.

The player reads `signals`: docs/player.md, "How-to: run a
version 2 definition with signal roles on a rig".

## How-to: read an eye tracker's gaze into a gaze role

A version 2 definition with a role of type `gaze` (experiment_format.md
3.5, signal_spec.md 15.5) reads an eye tracker. The tracker is a role of
the profile's `roles` (the previous how-tos); the eye adapter (ysp/rigfile.h,
SIGNALS) says which tracker role and which eye feed the gaze role.

1. Bind the tracker:
   `rigfile_profile --bind tracker eyelink eyelink:100.1.1.1`, or
   `--bind tracker mouse mouse:` for ysp/eye.h's mouse emulation.
2. Choose the units. `display_px` is for EyeLink, the mouse emulation
   and the webcam: the program sets the tracker's screen coordinates to
   the display's mode, so its gaze is in display pixels (the player does
   not open a webcam role). Pupil Neon and
   Pupil Core give gaze in the scene camera's units: give `device`.
3. Choose the eye: `left`, `right`, or `both` (the mean of the eyes that
   one sample has; one eye when the other is lost).
4. Set the signal:
   `rigfile_profile --eye-signal eye tracker both display_px`.
5. Give `late_s`: edit the file. A tracker's samples come over its link
   and a reader thread, and the player takes no default for a tracker
   (docs/player.md, "Where each bound comes from"). For the mouse
   emulation it takes 4 ms.

The signal in the file:

```json
"signals": {
  "eye": { "adapter": "eye", "eye": "both", "late_s": 0.006, "role": "tracker", "units": "display_px" }
}
```

An eye signal has no `per_count`, `bounds` or `device`: the profile
refuses them. The profile refuses a `role` that is not an eye tracker
role (eyelink, pupil_neon, pupil_core, mouse, webcam). `yrig_remove()`
refuses the tracker role while a signal reads it, and `yrig_bind()`
refuses to bind it to a family that is not an eye tracker. In Python,
`Profile.set_eye_signal("eye", "tracker", Eye.BOTH, Units.DISPLAY_PX,
late_s=0.006)` does the same.

The player reads it: docs/player.md, "Explanation: gaze roles on a rig".

## How-to: open a role's device from the profile

```c
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"

static yrig_profile prof;            /* about 110 KB */
static ydev_device trig;
static ydev_roles roles;
char err[256], hash[65];
if (yrig_load(&prof, NULL, err, sizeof err) != YRIG_OK) die(err);
for (int i = 0; i < prof.n_notes; i++) log_line(prof.notes[i]);
if (yrig_hash(&prof, hash) != YRIG_OK) die("hash");   /* into the data file header */
ydev_desc base = { 0 };
base.roles = &roles;
base.ring = &log_ring;
if (!yrig_open_device(&trig, &prof, "trig", &base)) die(ydev_error(&trig));
if (ydev_wait_running(&trig, YRT_S(3)) < 0) die(ydev_error(&trig));
```

`yrig_open_device()` takes family, key, baud, latched and the rig's pulse
width from the profile and everything else from `base`. Its message is in
`ydev_error()`, also when the profile refuses the role. The device copies
the role and the key, so the profile may go before the instance. `yrig_source(&prof, &dev)` gives an input's
source entry with tier 1 and its bounds only when its loopback file
checked.

## How-to: name an eye tracker and a VPixx device in the rig profile

`ysp/rigfile.h` keeps an eye tracker (`ysp/eye.h`), a VPixx device
(`ysp/dpx.h`), `ysp/eye.h`'s mouse emulation and its webcam tracker as
roles, beside the serial boxes. The profile has
the rig's facts (the address, the wiring, the mounting); the program
keeps the experiment's (the calibration targets, the screen size, the
sink).

1. Bind each role. The family names the backend; the key is the address
   or the VPixx serial:

   ```sh
   rigfile_profile --bind gaze eyelink eyelink:100.1.1.1
   rigfile_profile --bind neon pupil_neon pupil_neon:192.168.1.20:8080/ABC123
   rigfile_profile --bind core pupil_core pupil_core:127.0.0.1:50020
   rigfile_profile --bind io dpx dpx:12345
   rigfile_profile --bind desk mouse mouse:
   rigfile_profile --bind cam webcam "webcam:USB Camera: HD"
   ```

   A webcam key holds the camera's SDL name (`SDL_GetCameraName()`), not
   its index: the index can change between boots. `webcam:` takes the
   first camera that the program finds. The program opens the camera by
   `r->eye.camera` and feeds its frames to `yeye_cam_feed()`; the
   profile does not open it.

   `dpx_info` prints the serial of the VPixx I/O device; `dpx:` takes the
   device that libdpx finds. Give a Neon phone a fixed address on the
   rig's network. The `/ABC123` after a Neon key is optional: the module
   serial that `yeye_info.serial` reports (the Companion app's
   `GET /api/status`, the Hardware component's `module_serial`).
   `yrig_eye_desc()` puts it in `desc.serial`, so if another unit answers
   at that address, at the open or at a reconnect, the tracker goes to
   FAILED before a sample. EyeLink and Pupil Capture
   report no serial, so their keys take none.
2. Set the rig's options. `--option ROLE NAME VALUE` sets one; VALUE is
   JSON, a bare word is a string, and `null` removes the option:

   ```sh
   rigfile_profile --option gaze clock sdk
   rigfile_profile --option gaze max_width_s 0.002
   rigfile_profile --option gaze edf false
   rigfile_profile --option gaze commands '["calibration_type = HV9", "sample_rate = 1000"]'
   rigfile_profile --option gaze restore '["sample_rate", "screen_pixel_coords"]'
   rigfile_profile --option io din '{"box": 255, "sync": 256, "active_low": 0}'
   rigfile_profile --option io model VIEWPixx
   rigfile_profile --option io pixel_mode rgb
   rigfile_profile --option cam camera_size '[1280, 720]'
   rigfile_profile --option cam cpus '[2, 3, 4, 5]'
   ```

   The load's checks refuse a bad value before the write and name the
   field (exit 1). `edf false` tells the program not to open
   the tracker's EDF file; without it, the player opens one and copies it
   into the data set (docs/player.md, "The tracker's file").
   `commands` (`eyelink` and `pupil_core`) are the settings that
   the tracker needs for the whole session. `ysp/eye.h` sends them at
   every connect, a reconnect too (docs/eye.md, "Connect commands").
   `restore` (`eyelink`) names the variables that `ysp/eye.h`
   reads at the first connect and writes back at the close (docs/eye.md,
   "Save and restore"); `yrig_eye_desc()` gives the list to
   `desc.eyelink_restore`. In Python, `Profile.set_option("io", "din", {...})`
   does the same; in MATLAB, `ysp_rigfile('set_option', p, 'io', 'din',
   struct(...))`. Both call `yrig_set_option()`.

   A role's fixed pulse width, `pulse_s`, is not an option. Set it with
   `--pulse ROLE SECONDS`, and remove it with `--pulse ROLE null`:

   ```sh
   rigfile_profile --pulse io 0.002
   ```

   The load's checks refuse a width before the write (exit 1): above 0
   and at most 10 s, 100 ns to 4.294967295 s on a dpx role, and any width
   on a family without a pulse (`lsl`, `eyelink`, `pupil_neon`,
   `pupil_core`, `mouse`, `webcam`). A value that is not a JSON number
   is a usage error (exit 2), before the role is looked up.
3. Check the profile: `rigfile_profile`. It prints each role with its
   options. A load refuses a bad value and names the field, for example
   `roles.io.options.din: box and sync share a bit`.
4. In the program, include `ysp/eye.h` or `ysp/dpx.h` before
   `ysp/rigfile.h`. Then the glue functions are defined:

   ```c
   #include "ysp/eye.h"
   #include "ysp/dpx.h"
   #define YSP_RIGFILE_IMPLEMENTATION
   #include "ysp/rigfile.h"

   yeye_desc ed = { 0 };
   if (yrig_eye_desc(&prof, "gaze", &ed, err, sizeof err) != YRIG_OK) die(err);
   ed.screen_w = 1920; ed.screen_h = 1080;     /* the experiment's */
   ed.sink = to_bridge;
   if (!yeye_open(&tracker, &ed)) die(yeye_error(&tracker));
   if (yeye_wait_running(&tracker, YRT_S(5)) != YEYE_RUNNING) die(yeye_error(&tracker));

   ydpx_desc dd = { 0 };
   if (yrig_dpx_desc(&prof, "io", &dd, err, sizeof err) != YRIG_OK) die(err);
   if (!ydpx_open(&dpx, &dd)) die(ydpx_error(&dpx));
   if (yrig_dpx_setup(&prof, "io", &dpx, err, sizeof err) != YRIG_OK) die(err);
   ```

   For a webcam role, `yrig_eye_desc()` sets the backend, and
   `yrig_eye_cam_desc()` fills the `yeye_cam_desc` that `desc.cam`
   points to. The model folder stays the program's:

   ```c
   yeye_cam_desc cd = { 0 };
   cd.model_dir = getenv("YSP_EYE_CAM_MODELS");   /* the experiment's */
   if (yrig_eye_desc(&prof, "cam", &ed, err, sizeof err) != YRIG_OK) die(err);
   if (yrig_eye_cam_desc(&prof, "cam", &cd, err, sizeof err) != YRIG_OK) die(err);
   ed.cam = &cd;
   ```

   `yrig_dpx_setup()` refuses a device that is not the profile's model,
   then sets the Pixel Mode and the PROPixx's orientation, `off` and
   `false` too: the device keeps them across programs. Call it on the
   thread that opened the device. The descs point into the profile, so
   keep the profile until the open returns. Change a key with
   `yrig_bind()`: `yrig_eye_desc()` parses the key again and refuses one
   that no longer matches the host and port of the load or the bind.

## Reference: eye tracker and VPixx roles

The header's "OTHER HEADERS' FAMILIES" section is the full reference.

| Family | Key | Options | Fills |
|---|---|---|---|
| `eyelink` | `eyelink:<IPv4>` | `clock` (`bracket` or `sdk`), `max_width_s`, `edf` (`true` or `false`; `true` is the default and is not written), `commands` and `restore` (lists of strings) | `yeye_desc` `backend`, `address`, `role`, `clock`, `max_width_ns`, `commands`, `eyelink_restore`. `edf` is not a desc field: the program reads `r->eye.edf_off` |
| `pupil_neon` | `pupil_neon:<host>:<port>[/<serial>]` | `max_width_s`, `tcp` | `backend`, `address`, `port`, `role`, `max_width_ns`, `neon_tcp`, `serial` |
| `pupil_core` | `pupil_core:<host>:<port>` | `max_width_s`, `commands` | `backend`, `address`, `port`, `role`, `max_width_ns`, `commands` |
| `mouse` | `mouse:` | none | `backend` and `role`; `address` NULL. `desc.mouse` stays the caller's; its `ppd` is `yrig_ppd()` |
| `webcam` | `webcam:` or `webcam:<camera name>`, a name of at most 127 bytes with no control character | `camera_size` (`[w, h]`, 16 to 8192 each), `threads` (1 to 64), `workers` (1 or 2), `cpus` (0 to 1023, each once) | `backend` and `role`; `yrig_eye_cam_desc()` fills `max_w`, `max_h`, `threads`, `workers` and `cpus` when set, and `ppd` from `view` |
| `dpx` | `dpx:` or `dpx:<serial>`, at most 79 bytes | `model`, `din` (`box`, `sync`, `active_low`), `debounce`, `pixel_mode` (`off`, `rgb`, `gb`, `b`), `rear`, `ceiling`, `buttons`, and `pulse_s` | `ydpx_desc` `role`, `key`, `din_custom` and its masks, `debounce`, `trigger_width_ns`; `yrig_dpx_setup()` the model check, `ydpx_pixel_mode()`, `ydpx_ppx_orient()` |

`<IPv4>` is a dotted IPv4 address, four parts 0 to 255 with no leading
zero: the only form that libeyelink_core's `set_eyelink_address()`
parses. `<host>` is a name or an IPv4 address (A-Z a-z 0-9 . - _), 1 to
63 bytes; for `pupil_core` also an IPv6 address in brackets, but not a
link-local one (`fe80::/10` needs a zone, which the key does not take).
`<port>` is 1 to 65535 with no leading zero. `commands` is a list of 1 to
16 strings, each 1 to 240 bytes with no control character, at most 1023
bytes with a newline between each two. `restore` is a list of 1 to 16
names, each 1 to 63 of A-Z a-z 0-9 _, at most 511 bytes with a newline
between each two. These are `yeye_open()`'s limits, so a profile that
loads opens; an empty list is refused (leave the option out). A dpx `pulse_s` is 100 ns to
4.294967295 s, the widths `ydpx_out_pulse()` sends. A dpx button code is
the DIN bit + 1, `1` to `16`. A dpx `din` with `box` 0 and `sync` 0 is a
role with no DIN input (DOUT only). An option of another family, a
`pulse_s` on an eye tracker and the serial options (`baud`, `latched`,
`ftdi_latency_s`) on these families are refused by field. `yrig_desc()` and
`yrig_open_device()` refuse these roles and name the header to use.
`latency` and `bounds` keep their shapes:

| Family | `latency` | `bounds` |
|---|---|---|
| eye trackers | a mark's: the tracker's time of a `yeye_mark()` minus its `t_ns` | a sample's `t` minus the light change that the camera saw |
| `webcam` | refused: its clock is `ysp_rt`, so a mark has no latency | as an eye tracker's; never tier 1 |
| `mouse` | refused | refused: no loopback measures an emulation |
| `dpx` | a DOUT output's write to edge | a DIN event's `t` minus the TTL edge |

No tool measures these yet, and no profile holds one.

## Reference: older TEXT records

A data file holds the TEXT records (`YDEV_REC_TEXT`) in the format of
the `ysp/device.h` that wrote them. The version names below name these
data formats.

| Format | Written by | A record | A text longer than one record |
|---|---|---|---|
| Cut | 0.7 and earlier | `<word> <text>`, at most 39 characters | Cut. A full record is a cut text, not the start of a longer one |
| Continued | 0.8 | `<word> <text>`: 38 minus the word's length characters of text, at most 34. Bytes 38 and 39 hold text or 0 | Continues in more records of one word. A full record continues the text, and a shorter or empty record ends it. The records have no numbers |
| Numbered | 0.9.0 and later | `<word> <text>`: 36 minus the word's length characters of text. The NUL is at `u.text[37]` at the latest. `u.bytes[YDEV_TEXT_NO]` is the text's number and `u.bytes[YDEV_TEXT_PIECE]` the record's index in its text | Continues as in 0.8. The numbers show a refused record and a text lost whole |

`mark` records have one form in all three formats: 34 characters of text
each, no number. The next `YDEV_REC_OUT` record ends them.

The records do not hold the header's version. The player's data set
lists the versions of many headers, but not `ydev_version()`: of the
device headers, it lists `ysp/eye.h` and the VPixx header only. Tell the
formats apart from the records of one instance:

- **Cut or later.** Version 0.8 and later write a `key` record after each
  `port` record of a serial device. Version 0.7 and earlier never write a
  `key` record.
- **Continued or numbered.** In the numbered format, every record but a
  `mark` record has a NUL in `u.text[0]` to `[37]`, and byte 38 counts
  0, 1, 2 and up across the instance's texts. A full record of the
  continued format has text in `u.text[37]`.

## How the device layer works

Each section gives the current behavior and the reasons in short. The
options, with their numbers, are in [Decisions](#decisions), under the
same titles.

### The reader thread and the clock fit

An instance has one reader thread, or none in manual mode (`desc.manual`,
`ydev_poll()`). The transport is `ysp/serial.h` unless `desc.transport`
gives another. At the open the reader identifies the device: a wrong
device at the key fails before the session (FAILED, not tried again).
While it runs, it sends a timer query every 100 ms (LINE `q <seq>`, XID
`_e5`; none for the photodiode frame) and fits the device's clock to the
host's in ysp/rt.h's BRACKET mode. The frames that the device sends on its
own are pairs of width 0, and the answers to queries have the round trip
as their width, so both kinds go into one fit. An event's `unc_us` is the
device's tick plus the widest bracket the map rests on.

A device that sends no byte for 2 s is LOST. The reader opens it again by
key every 1 s, starts a new fit (the device's clock can reset at power-up)
and writes a GAP record. The source tier is UNKNOWN: a rig profile gives
tier 1 to an input whose bounds a loopback checked (`yrig_source()`).

### Outputs

The device ends a pulse when it can: XID (`mp`, then `mh`), the line
board (`p <code> <us>`), and BioSemi and the MMBT-S at switch P, which end
every code after 8 ms. Otherwise the instance's own ysp/rt.h worker
writes the 0. A host-timed width starts just before the leading write:
the 0 comes at the later of `t0 + width` and `t1 + desc.min_hold_ns`
(`yser_pulse_off_at_ns()`, one rule with ysp/serial.h). Over USB the code
reaches the device during the leading write, so a width from the write's
return was long by the rest of the write. The hold (0.25 ms by default,
none on the parallel port) keeps a width shorter than a stalled leading
write from becoming no pulse at the device.

Each output call puts one `YDEV_REC_OUT` record in the ring, a failed one
too. One output lock serializes writes and queries on one byte stream.
`ydev_close()` ends a pending pulse at once, writes 0 if a code is held,
writes the family's close bytes and closes: a latching box must never be
left holding a trigger code.

### Open, close and waits

`ydev_open()` returns while the instance is OPENING. An output before
RUNNING fails with `YDEV_ERR_STATE`, and the trigger is lost, so a
program calls `ydev_wait_running()` before its first output. In manual
mode the wait calls `ydev_poll()` itself.

Every deadline reads the clock before it looks: the wait, identify's
reads and the silence timeout. A caller that the OS preempts after a look
then sees, at its next look, a state that became final in the stall,
not a clock past the deadline with an old state. The wait can therefore
end one look past its deadline.

A FAILED instance keeps the reader's reason. The reader writes its
message, the published state and its whole stats in one hold of the
instance's lock. A wait sees the reason and FAILED together, or neither,
and `ydev_get_stats()` agrees with `ydev_error()`. The instance copies the
key and the role, because the reader reads the key again at every
reconnect.

### Times without end

A time near `INT64_MAX` (a wait, `retry_ns`, `probe_ns`, a width) is a
caller's "forever" or "never". The bindings pass `INT64_MAX` for an
infinite wait. Every sum of a clock reading and such a time saturates at
`INT64_MAX` (`ydev__after()`), also on a caller's clock (`desc.now`),
which may start anywhere. A plain sum overflows, which is undefined
behavior in C: the wait would time out at once, a reopen or a query
would come at every poll, and a pulse's 0 would come at once.

### Match key escapes

`ydev_port_key()` writes each field of a key with percent-encoding:
`%`, a space, control bytes and bytes above 0x7E in every field, and `:`
in vid, pid and serial. The location is the last field and runs to the
end of the key, so its `:` stays. `ydev_key_match()` decodes both keys
before it compares. A serial number with a `:` would otherwise move the
fields, so that its key matched the wrong device or none. The rules are
in [Reference: match keys](#reference-match-keys).

### Parallel keys and open reasons

The parallel transport opens a ppdev device on Linux
(`parallel:/dev/parport<N>`) and an I/O base through InpOut on Windows
(`parallel:0x<BASE>`). `ydev_open()` refuses the other platform's form,
a relative Linux path and a malformed base, so a key that can never open
fails at once, with the form to give. ppdev cannot use a base and InpOut
cannot use a path: each dropped the other's form and drove another port.

When an open fails, the transport writes its reason. The instance keeps
the last one, and `ydev_wait_running()` gives it after a `:` when it times
out. The wait still times out, because the instance tries again every
`retry_ns`: the board can be plugged in later.

### Which port

The serial transport lists every port, also more than 32. A `serial:`
key must match exactly one listed port; a key that matches two or more
opens none, and the reason lists each port's full key, so the user can
copy one. The first open that reaches RUNNING pins the instance
(`ydev_stats.pin`), and a reopen after a loss takes only a port that
matches the pin. Without the pin, the OS's name order chose the board,
and a replug could attach the role to another board. Each port opens
exclusive, and a second instance in the process is refused with the
holder's role. A port without USB identity has the key `port:<name>`.
The rules are in [Reference: match keys](#reference-match-keys).

### TEXT records

A TEXT record holds 39 characters. A longer text (a 300-character key, a
refusal's reason) continues in more records of one word. Each record has
the text's number (`u.bytes[YDEV_TEXT_NO]`) and its index in the text
(`u.bytes[YDEV_TEXT_PIECE]`).

The numbers are there because a reader of the ring cannot tell a text
with a refused record from a whole one by the LOSS record alone. A full
ring refuses a record and counts it, and the next drain puts a LOSS
record first, but the LOSS record's place does not say where the gap is.
A producer that has a ticket and has not written its record stops the
drain there while the ring holds later records (ysp/rt.h, "A STALLED
PRODUCER STALLS THE DRAIN"). A refused push frees its claim before it
adds to the count, so a drain can give records pushed after the refusal
and no LOSS. With the numbers, a skipped index, a first index above 0 or a
missing end is a refused record, and a skipped number is a text lost
whole. [Reference: older TEXT records](#reference-older-text-records)
tells the older formats apart.

### Response rules

A code sent from the frame loop goes out up to a frame after the press
(gap G8 of [experiment_format.md](experiment_format.md): a definition's
`response.trigger`). A response rule sends it from the response box's
reader thread: the player lowers the definition's choices, window and
fire count into a rule, `ydev_rule_open()` checks it, the frame thread
arms it, and the reader tries each mapped event against it before the
sink. The rule decides on the window it has at the press. A final onset
a frame later can make that press an anticipation, so the collector
flags a code that the final classification does not match
(`YRSP_R_SENT_MISMATCH`). [Response rules: the
lag](#response-rules-the-lag) has the numbers.

### Parameter tables

A definition's devices-by-role block and the rig profile set fields of
`ydev_desc`. The loader and the designer check them against one source
([rig_spec.md](rig_spec.md), principle 8; gap G6 of
[experiment_format.md](experiment_format.md)): `ydev_params(family, &n)`
gives the rows of the fields that the family reads, with the family's
own defaults.

## How the rig profile works

### The rig profile file

`ysp/rigfile.h` (prefix `yrig_`) reads, checks and writes the rig
profile, a JSON file in the user's config folder. It is on
`ysp/device.h` and `ysp/json.h`, the repository's one strict reader. The
profile names a device for each role, the loopback runs behind the
role's latency and bounds, the display's onset offset, the viewing
geometry, the signal adapters, and the sound device and display.

The writer gives one canonical form (`ysp/json.h`'s YJS_WRITE_PRETTY and
a final LF; seconds as the exact decimal of the nanoseconds; defaults
left out), so the profile's hash depends on its values only, and a hand
edit in another spelling gives the same hash. A data file's header holds
that hash. A key that a profile does not use writes no bytes, so a
profile without it keeps its hash. An older reader refuses a key that it
does not know, by name.

A loopback file is `loopback/<sha256>.txt` beside the profile, and the
profile keeps the hash only. At load, each file gets a check: MISSING,
CHANGED, or DIFFERS (a file whose summary is not the profile's). A failed
check is not a load error: it gives a note and tier UNKNOWN for the role.
`yrig_source()` gives tier 1 only to an input family with a device clock
whose `bounds` file checks.

`yrig_open_device()` opens a role's `ysp/device.h` instance from the
profile. A role of family `lsl` is an LSL stream: `ysp/rigfile.h` does
not include `ysp/net.h`, and the player passes the role's key to the
inlet.

### Saving the profile

`yrig_save()` reads its own bytes back before it writes, makes the folder
(0700 on POSIX), writes `<name>.json.tmp`, syncs it and renames it over
the profile. A profile that would not load is never written, and a
reader never sees half a file.

On Windows another program (a scanner or an indexer) can have one of the
two files open without `FILE_SHARE_DELETE`; `MoveFileExW()` then fails
with `ERROR_ACCESS_DENIED`. The save tries the rename again, and its
message names the step that failed and the OS error. Loads and saves open
the file with `_wfsopen()`, so a load does not fail while another program
has the profile open.

On macOS `fsync()` hands the file to the drive and returns, and the drive
may hold it in its write cache (Apple's `fsync(2)` manual page): a power
cut after the rename can then leave a profile of zeros that does not
load. The save calls `fcntl(F_FULLFSYNC)` on the file and on the folder.

### The rig profile tools

devices_spec 11.2 names the fields (`bounds` per input, the display's
`onset_offset_s`) and section 12 the loopbacks. It does not say what a
tool reads, which statistic it stores, or what the reference is. Three
tools write the measured fields: `device_out_latency` (an output's write
to edge), `rigfile_bounds` (an input's bounds against a second line
board) and `rigfile_onset` (the display's onset offset from a photodiode
run's CSV). Each keeps its own summary file, with the samples, as the
loopback file the profile names.

### The viewing geometry

A definition's degrees come from the rig, never the pack (D4 of
[experiment_format.md](experiment_format.md)). The profile keeps the
geometry in `view`: the distance from the eye to the screen, and the
width of the lit image in mm and in pixels, measured in the mode the
experiments use. `yrig_ppd()` gives the pixels per degree at the center.

### The signal adapters

A version 2 definition with a signal role (experiment_format.md 3.5)
needs the rig to say which device feeds the role, in which units and at
which scale (devices_spec 11.2, "The signal block"). The profile's
`signals` holds a named adapter for each role: `raw_mouse` (a mouse's
counts, times a scale, summed; the mouse bound by a click or `any`) or
`eye` (the gaze of a tracker role, in display pixels or the device's
units). Display units convert through `view`. The checks against a
definition, the lowering and the click binding are the player's.

### Eye trackers, VPixx devices, the mouse and the webcam

An eye tracker (`ysp/eye.h`: EyeLink, Pupil Neon, Pupil Core, the mouse
emulation, the webcam tracker) and a VPixx device (`ysp/dpx.h`) are
roles, beside the serial boxes. The profile has the rig's facts (the
address, the wiring, the mounting, the settings the tracker needs for the
whole session); the program keeps the experiment's (the calibration
targets, the screen size, the sink, the model files). Glue functions fill
`ysp/eye.h`'s and `ysp/dpx.h`'s descs from a role.

Two EyeLink options are rig facts that the program follows. `edf false`
keeps the program from opening the tracker's EDF file: a Host PC that
another program records on, or a lab that copies its EDF files in its
own way, must not have one. `commands` and `restore` are the settings a
tracker gets at every connect and the variables it gets back at the
close: the same experiment runs on two EyeLink rigs with other
illuminator or filter settings.

### Keys in the rig profile

Each family's key is read by other code, and the rule for the key, at
the load and in `yrig_bind()`, follows from that code. `ysp/device.h`
decodes `%XX` and compares fields, so a box key takes a `'`. An eye
tracker's key is an address that a vendor library or an HTTP request
uses, so it takes the host's characters only. An lsl key's fields go into
an XPath predicate that every outlet on the network evaluates, so a field
with a control byte or both quotes is refused after `%XX` decoding, the
rule of `ysp/net.h`'s inlet ([docs/net.md, Match key
escapes](net.md#match-key-escapes)). The load and the bind run the same
checks in the same order, so a key that loads also binds, and a bound
profile loads.

### The sound device and the display

Without a name in the profile, a program plays to the OS's default sound
device (on Linux, the card that ysp/audio.h's AUTO picks) and opens the
primary display. A rig with an HDMI codec, a USB sound card or a second
monitor could run on the wrong one with no error. The profile names the
sound device in `audio` and the display in `monitor`. The program
matches them: ysp/audio.h's `desc.device` and ysp/screen.h's
`yscr_find_display()`.

## Bindings

`ysp/device.h` and `ysp/rigfile.h` have Python and MATLAB/Octave
bindings: the distributions `ysp-device` (`ysp.device`) and `ysp-rigfile`
(`ysp.rigfile`), and the MEX functions `ysp_device` and `ysp_rigfile`.
They use one spelling for each enum value (docs/bindings.md, "One way:
enums"). The user is a PsychoPy or Psychtoolbox experiment: it loads the
rig profile, opens a role's device, reads its events on the ysp_rt clock,
sends trigger codes, reads the device's status, and logs the profile's
notes and the tiers. The packages' READMEs
([ysp.device](../bindings/python/ysp_device/README.md),
[ysp.rigfile](../bindings/python/ysp_rigfile/README.md),
[MEX](../bindings/mex/README.md#ysp_device-and-ysp_rigfile)) are the
reference. The design choices are in [Decisions, Bindings](#bindings-1).

### What is bound

| Binding | Surface |
|---|---|
| `ysp.device` | `Device` (open, `wait_running`, `poll`, `wait`, `clear`, `pending`, `set`, `pulse`, `mark`, `last_out`, `stats`, `source`, `state`, `error`, `close`), `Rule` (`arm`, `window`, `disarm`, `info`, `fires`, `close`), `Sim`, `Event`, `now`, `list_ports`, `key_match`, `roles`, the enums `State`, `ErrorCode` and `OutFlag`, and `MAX_ROLES`. `Family` comes from `ysp.box`, `Kind` and `Tier` from `ysp.input` |
| `ysp.rigfile` | `load`, `load_file`, `parse`, `dir`, `path`, `Profile` (`notes`, `roles`, `role`, `desc`, `source`, `display`, `view`, `ppd`, `signals`, `text`, `hash`, `bind`, `remove`, `set_view`, `clear_view`, `set_signal`, `set_eye_signal`, `remove_signal`, `set_option`, `units_factor`, `audio`, `monitor`, `set_audio`, `clear_audio`, `set_monitor`, `clear_monitor`, `save`, `save_file`); `role()` gives `eye` and `dpx`; the enums `Family` (the families other headers open), `Check`, `ErrorCode`, `Units`, `SignalDevice`, `Adapter`, `Eye`, and `FORMAT`, `MAX_ROLES`. `desc()` gives `ysp.eye.Tracker`'s arguments for an eye role and `ysp.dpx.Dpx`'s for a dpx role |
| `ysp_device`, `ysp_rigfile` (MEX) | The same commands, with handles; `ysp_rigfile('desc', p, role)` is the struct that `ysp_device('open', ...)` takes, or for an eye or dpx role the one `ysp_eye('open', ...)` or `ysp_dpx('open', ...)` takes. Enums are names in and out (family, check, kind, tier, clock, pixel_mode, model), with no `family_id`, `*_name` fields or `'check_name'`; `ysp_device('constants')` has only `Kind`, `EventType`, `EventFlag`, `Tier` and `MAX_ROLES`. `ysp_rigfile` gives `info.signals`, `info.audio` and `info.monitor`, a role's `eye` and `dpx` structs (`[]` off those families), `'bind'` with their families, `'set_option'`, `'set_audio'`, `'clear_audio'`, `'set_monitor'` and `'clear_monitor'`; it has no setter for signals |

### What is not bound, and why

| C | Why not |
|---|---|
| `desc.ring` and the records (`YDEV_REC_*`, the fit's records) | The ring is ysp/rt.h's (`yrt_ring`). `last_out()` gives the last write's times, and `stats()` the counters. A binding of the ring belongs with ysp/rt.h's |
| `desc.transport` (your own transport) | A transport in Python or MATLAB would run on the reader thread and call into the interpreter. `Sim` is the transport for tests |
| `desc.manual`, `desc.now`, `ydev_poll()` | Manual mode on a virtual clock is for the C tests and replays. The binding runs the reader thread on the real clock |
| `ydev_out_trigger()`, `ydev_trigger_fn()`, `ydev_trigger_channel()` | They need a ysp/screen.h screen in the same process; a PsychoPy or Psychtoolbox flip is not one. Send `pulse()` after the flip, a frame late, or use a response rule for responses |
| `ydev_params()` | The loader's and the designer's table, not a script's |
| `desc.read_timeout_ns`, `ydev_serial_transport()`, `ydev_role_device()` | Tuning and C plumbing |
| `yrig_open_device()` | `Device(**prof.desc(role))` is the same call (Decisions) |
| `yrig_store_loopback()`, `yrig_read_loopback()`, `yrig_read_latency()`, `yrig_sha256()`, `yrig_add()`, the display's setters | The loopback tools (`device_out_latency`, `rigfile_bounds`, `rigfile_onset`, `rigfile_profile`) write the measured fields; a script reads them |

## Decisions

One table, in groups by topic. "Measured" gives the number behind a
decision, with its machine and conditions, or why none was measured. The
Decision column gives the choice and its reason.

### The reader thread and the clock fit

| Option | Measured | Decision |
|---|---|---|
| The transport | Not measured: a build question | `ysp/serial.h` is required and is the default; `desc.transport` replaces it. Every family of step 2 is serial. A header that must also work without serial would need a second build variant for no device yet. A test, a replay or a later HID or network transport passes its own functions |
| Threads | Not measured: a design rule | One reader thread per instance (devices_spec 4.8); `desc.manual` and `ydev_poll()` for no thread. Blocking reads are the simplest correct model, and a hung driver hangs only its own instance. Manual mode is also how the test runs the layer on a virtual clock (`desc.now`) |
| The reader's policy | Not measured: a correctness rule (an observed fault, [rt.md](rt.md#inherited-policy)) | On POSIX the reader starts SCHED_OTHER and elevates itself unless `desc.no_elevate`. Made with default attributes it inherits its creator's policy: a `no_elevate` reader opened by an elevated frame thread ran SCHED_FIFO. On a kernel without RT throttling inherited FIFO threads froze a machine |
| The fit | Not measured: follows from ysp/rt.h's modes | BRACKET mode for every family: frames the device sends on its own are pairs of width 0, answers to timer queries have the round trip as width. BRACKET is LATE plus a width bound, so both kinds of pair go into one fit |
| Timer queries | Not measured: a fit needs pairs | Every 100 ms; LINE `q <seq>`, XID `_e5`; none for the photodiode frame. The fit needs pairs between a box's rare presses (docs/rt.md) |
| Bracket bound | XID answers wait in the FTDI chip's latency timer, 16 ms by default | 1.3 ms for LINE (native USB); 20 ms for XID. A 1.3 ms bound would refuse every XID answer. The lower envelope of the bracket ends still finds the least late ones |
| XID's 1 ms between bytes | Not measured: no box on hand | Kept, as pyxid2 does; the bracket starts before the last byte. The box answers after the last byte, so the gap is not in the bracket |
| Identify | Not measured: a protocol rule | XID `_c1` must answer `_xid0` (another mode is switched with `c10`, logged), then `_d2`, `_d3`, `_d4`; LINE `i` must answer an `I` line; asked three times, 500 ms each. A wrong device at the key fails before the session (FAILED, not retried). Three tries cover a board that resets when its port opens |
| Silence | Not measured: driver behavior from docs/serial.md | LOST after 2 s with no byte. Some USB-serial drivers never fail a read after an unplug (docs/serial.md). Syncs and query answers keep a live device talking |
| Reconnect | Not measured: a correctness rule | Every 1 s by key; each open starts a new fit; a GAP record gives the last byte before and the time it ran again. A device's clock can reset on power-up |
| `unc_us` | Simulated XID box behind a 16 ms latency timer: the answers' spread 15.5 ms, the map's error about 1 ms | The device's tick plus the widest bracket the map rests on; without brackets, the fit's spread. Rejected: the spread as `unc_us`, which gave 16 ms per event |
| A map past the read time | Not measured: a correctness rule | Clamped to the read time and counted (`clamped`). An event cannot happen after it arrived; such a map is fit error or a board bug |
| Kind | Not measured: an API rule | 0 = the family's: BOX for XID and LINE, SYNC for the photodiode frame. `desc.kind` 0 would otherwise be KEYBOARD, which no box is |
| The bridge | Not measured: a dependency rule | The caller's sink; the example uses `yscr_push_input()`. `ysp/screen.h` stays out of this header; a logger or a test is another sink |
| Source tier | Not measured: no loopback has checked a device on this layer (devices_spec 12) | UNKNOWN from `ydev_source()`. A rig profile gives tier 1 to an input whose bounds file checks (`yrig_source()`) |

### Outputs

| Option | Measured | Decision |
|---|---|---|
| Who ends a pulse | Not measured: follows from each device's protocol | The device when it can: XID (`mp` then `mh`), line boards (`p <code> <us>`); BioSemi and the MMBT-S at switch P end every code after 8 ms by themselves. Otherwise the instance's own ysp/rt.h worker writes 0 at the deadline. A device-timed pulse is one write and has no host jitter on its end. The fixed-width boxes cannot give another width, so a request for one is refused (`YDEV_ERR_ARG`), and so is a `desc.pulse_ns` other than 8 ms at start: the binding fails before the session, not in the data |
| `yser_pulse_async()`, `ypar_pulse_async()` | Not measured: they lack the times and lines this layer needs | Not used. They give no time for the trailing write, so the TRAILING record could not have its times, and they know no modem lines and no custom transport. The worker here is the same ysp/rt.h worker with the same rules: one pending edge, a set cancels it, a stop flushes it |
| A host-timed width: from the leading write's return, or its start | Teensy 4.0 echo board, Windows 11 (`usbser.sys`), i7-1360P: width error from the return: median +350 to +401 us, a byte pulse's p5 to p95 spread about 0.36 ms. From the start: -65 to -16 us median on Windows, -1.0 to +0.1 us on Linux `cdc_acm` (i5-14500), 0 of 2400 missed on each ([Host-timed pulses on a Teensy 4.0](#host-timed-pulses-on-a-teensy-40), [on Linux](#host-timed-pulses-on-linux)) | From its start, at least `desc.min_hold_ns` (0.25 ms; none on the parallel port) after its return, by `yser_pulse_off_at_ns()`. Over USB the code arrives during the write |
| Where the width starts | Teensy 4.0 echo board, Windows 11 (`usbser.sys`), i7-1360P: a byte write took 423 us median and its byte arrived at 179 us; a DTR call took 385 us and DTR arrived at 83 us (docs/serial.md, "Pulses: onset and width") | Just before the leading write (`t0` of its record), as ysp/serial.h does for `yser_pulse()`. From the write's return, every host-timed pulse was long by the rest of the write, with the write's return jitter in it |
| The deadline | Not measured: follows from where the width starts | The start of the leading write plus the width, at least `desc.min_hold_ns` after its end. The end of the leading write plus the width was rejected: over USB the code arrives during that write |
| The rule, one for both headers | Not measured: a maintenance rule | `yser_pulse_off_at_ns(t0, t1, width, desc.min_hold_ns)`: the later of `t0 + width` and `t1 + min_hold`. The rule is one function that ysp/serial.h exports, so the two headers cannot drift apart. device.h writes through its transport (TRAILING records, modem lines, the parallel port), so it cannot call `yser_pulse()` itself |
| `desc.min_hold_ns` | Not measured: a correctness rule | 0 is 0.25 ms (`YSER_DEFAULT_MIN_HOLD_NS`) for every family but `YBOX_PARALLEL`, where 0 is none; the serial transport passes it to `yser_desc.min_hold_ns`. The hold keeps a width shorter than a stalled leading write from becoming no pulse at the device. An `outb` does not wait in a USB queue, so the parallel port keeps its width unless the caller asks for a hold |
| A trigger channel's width | Not measured: follows from the rule | Its start is taken on the screen's trigger worker, right before that worker's write. The worker's wake delays the pulse and does not shorten it |
| Device-timed families and the rule | Not measured: no host deadline | XID (`mp`, `mh`), the line board (`p <code> <us>`), BioSemi and the MMBT-S at P do not use it: the device times the end |
| XID writes | `mp` and `mh` at 1 ms per byte would delay the edge by 9 ms | Output commands in one write; queries still 1 ms per byte. Cedrus's command page: "XID 2 devices ... eliminates the need for an inter-byte delay". Queries keep pyxid2's gap until a box shows it is not needed |
| XID width | Not measured: a protocol rule | `mp` is sent only when the width changes; unknown after each open. The box keeps its width, so a set after a pulse must send `mp 0` first (Cedrus: with 0, `mh` holds) |
| `xid_width_ms` | Not measured: a protocol unit | Kept, in the handle. It is the XID protocol's own unit (`mp` takes whole ms), state the encoder compares with, not a time the caller writes |
| Writes and queries | Not measured: a correctness rule | One output lock serializes them. Two writers on one byte stream: an `_e5` between `mh` and its bytes would corrupt both. The cost: an output on an XID instance with queries can wait up to 2 ms (`desc.probe_ns < 0` turns queries off) |
| At the open | Not measured: a correctness rule | DTR and RTS opened low; a 0 to the TriggerBox, the MMBT-S at switch S, the parallel port and the lines. `yser_open()` raises DTR and RTS by default; a box that holds a byte can hold the last session's code |
| At the stop | Not measured: a correctness rule | The pending edge at once (FLUSHED), then 0 if a code is held, then the close bytes, then close. A latching box must never be left holding a trigger code (as serial.h's close) |
| Output-only families | Not measured: these boxes send nothing | No identify, no queries, no silence timeout; a transport may have no `read`. A TriggerBox, BioSemi or MMBT-S says nothing; silence is not a loss. The TriggerBox's input byte (its input lines changed) is counted as garbage, not decoded |
| `ydev_out_mark()` | Not measured: no family takes text | The code as `desc.pulse_ns` says, then the text in TEXT records ("mark ...", 34 characters each). No family of this step takes text; EyeLink and LSL markers come with their headers. The text is in the log either way |
| Failed calls | Not measured: a logging rule | A record too, with FAILED. The log must show a trigger that was not sent |
| The output calls' errors | Not measured: an API rule | They return a code only; `ydev_strerror()` names it. Several threads call them at once (README.md, Conventions, Errors) |
| The trigger channel | Not measured: a dependency rule | `ydev_trigger_fn` and `ydev_trigger_channel()` are static inline functions defined when `ysp/screen.h` came first; a FLUSHED call (the screen's close) writes nothing. `ysp/screen.h` stays out of this header's dependencies. The screen's manual says a callback should not pulse at the close |
| Roles | Not measured: an API rule | `ydev_roles`, a table of 32 names the caller owns; `desc.roles` with `desc.device` 0 gives the index. The index is `yin_event.device` and the records' `aux`, so the data file joins by role. A role keeps its index across a restart. No global state |
| MMBT-S switch | Not measured: the switch cannot be read (the open-source driver's notes) | `desc.latched` says S; the default is P |

### Open, close and waits

| Option | Measured | Decision |
|---|---|---|
| The first output (summary) | Not measured: an observed fault | `ydev_wait_running()` before it; an output while OPENING returns `YDEV_ERR_STATE`. An output right after the open, while the device was OPENING, lost the first EEG trigger of a session with an unchecked code |
| Key and role storage (summary) | Not measured: a correctness rule | Copied into the handle (`YDEV_KEY_MAX` 160, `YDEV_ROLE_MAX` 32); longer fails the open. The reader reads the key again at every reconnect; a key in the caller's stack buffer would be gone by then |
| The clock rule | Not measured: a correctness rule | Read the clock, then look. The timeout comes from the clock read before the look. A stall after the look then moves only the next clock read. The next look sees a state that became final in the stall. ysp/eye.h has the same rule |
| Names | Not measured: an API convention | `ydev_open()` and `ydev_close()` (README.md, Conventions). The call takes a desc and fills a handle with a thread, a lock and a connection: that is an open in every header. start and stop are for an activity on an open handle |
| The first output | Not measured: an observed fault | `ydev_wait_running(dev, timeout_ns)` before it: `YDEV_RUNNING`, `YDEV_ERR_TIMEOUT`, or `YDEV_ERR_STATE` when the instance ends FAILED or CLOSED; the reason in `ydev_error()`. An output while OPENING returns `YDEV_ERR_STATE`. A pulse right after the open, while the device was OPENING, returned that, nobody checked it, and the first EEG trigger of a session was lost. Each example had its own wait loop; one call replaces them |
| The wait in manual mode | Not measured: a correctness rule | It calls `ydev_poll()` itself and sleeps 1 ms between steps; with `desc.now` it gives up when a poll does not move that clock. A manual instance has no thread to advance it. The caller owns a virtual clock, so a wait that cannot move it must not spin |
| The wait's message | Not measured: a correctness rule | Written under the instance's lock; a FAILED instance keeps the reader thread's reason ("did not answer as a line device"). The reader thread writes that message, so both writers take one lock, and the more specific reason wins |
| Key and role storage | Not measured: no allocation; the handle grows by 192 bytes | Copied into the handle: `key_buf[YDEV_KEY_MAX]` (160, as a role's key in a rig profile, and enough for `port:` and any port name ysp/serial.h lists) and `role_buf[YDEV_ROLE_MAX]` (32, a role table's name); longer fails `ydev_open()` with a message. The reader thread reads the key again at every reconnect; a key built in the caller's stack buffer would be gone by the first replug |
| Times | Not measured: a repository rule | `ydev_poll(dev, timeout_ns)`, `desc.read_timeout_ns`, `ydev_transport.read(conn, buf, cap, timeout_ns)`. Every C time is `int64_t` ns. A transport written for ms fails to compile instead of reading 20 ns as 20 ms |
| Waits, identify's reads and silence: the clock after the look, or before | Not measured: an observed fault (ysp/eye.h found it in its own wait) | Before. A caller or reader stalled after the look gave TIMEOUT for a device that ran, failed identify after three stalls, or called a sending device LOST. A stall after the look then moves only the next clock read, and the next look sees a state that became final in the stall. ysp/eye.h follows the same rule |
| `ydev_wait_running()` | Not measured: bounded by the open's own timeouts | The clock before each look at the state; TIMEOUT when that clock was at or past the end and the look found no final state. The wait can end one look after its deadline. With the reader thread that look is a `ydev_state()`. In manual mode it is a `ydev_poll()`, which can be a whole open with identify when `retry_ns` has passed: about 1.5 s (three 500 ms tries), and an XID box adds up to 1.5 s for its three detail queries |
| `desc.now` in the wait | Not measured: a correctness rule | A poll that does not move the caller's clock gives TIMEOUT. The second clock read, after the look, only checks this. A virtual clock that stands still never reaches the end. A stall moves that clock, so it does not give a false TIMEOUT |
| Identify's reads | Not measured: a correctness rule | The clock before each read; a read starts with at most the time left (at most 10 ms), and a read that starts at or past the end is the last (timeout 0). A reader stalled after an empty read gave up on the answer that came in the stall. It asked again. After three such stalls the device was FAILED as a wrong one, with no retry. The cost: a try is about 10 ms shorter, as its last read stops at the end, not up to 11 ms past it. An answer that comes in that margin costs one more query |
| Identify's try | Not measured: a correctness rule | Ends when a gather finds nothing, or when the clock before the gather was at or past the try's end. A stall after bytes that were not the answer ended the try without a look for the answer |
| Silence | Not measured: a correctness rule | SILENT when no byte came for `silent_ns` before the start of an empty read. The clock after the read included a stall, so a device that sent in the stall was LOST. LOST comes up to one read timeout later (20 ms by default) |
| The Python binding's wait | Not measured: an observed fault | `wait_running()` waits in 50 ms slices and takes the GIL back after each; it picks the last slice by the clock before the slice. A clock read after the slice counts the wait for the GIL: a thread that held the GIL past the wait's end made it return `False` for a device that ran meanwhile. `ysp-eye` does the same |
| The cost of the clock reads | A clock read is tens of ns; a read waits up to 20 ms | With `silent_ns` on, one more clock read per reader read that returns bytes (none more per empty read); one more per identify gather |
| A FAILED device: message, state and stats | Not measured: an observed fault (CI, Windows, the Python binding's 50 ms slices) | Written in one hold of the lock; a wait's message goes by the published state; no second reason field. A wait between the reader's message and its state wrote TIMEOUT over the reason |
| The reader at FAILED | Not measured: a correctness rule | Writes its message and the published state (`snap.state`) in one hold of the lock, after the FAILED record. A wait sees the reason and FAILED together, or neither |
| The wait's message at FAILED | Not measured: a correctness rule | Goes by the published state, read under the lock when the message is written, not by the state of the wait's look. A wait that ends after FAILED returns `YDEV_ERR_STATE` and keeps the reason, also on its TIMEOUT path. A wait that looked before FAILED and wrote its message after it put TIMEOUT over the reason. The device is FAILED when the wait returns, so `YDEV_ERR_STATE` is the state the caller then sees |
| A field for the reason | Not measured: no gain to weigh | Not added. The one hold makes `err` correct; a second 640-byte field changes `ydev_device`'s layout (a minor version) for no gain |
| The FAILED snapshot | Not measured: a reader preempted between two steps shows it | The reader copies its whole stats (`dev->snap = dev->st`, the fit read first) in the hold of the lock that writes the message. The stats then agree with the message and the state. Publishing only the state left `ydev_get_stats()` with the stats of the last publish: before the first one, an empty `port_key` while `ydev_error()` named the port |

### Times without end

| Option | Measured | Decision |
|---|---|---|
| A time near `INT64_MAX` (a wait, `retry_ns`, `probe_ns`, a width) | Not measured: undefined behavior in C | Saturate at `INT64_MAX`: "forever", "never"; XID's width capped at 4294967 ms before it is rounded. The plain sums overflowed: the wait timed out at once, a reopen or a query came at every poll, a pulse's 0 came at once |
| Saturate or refuse | Not measured: an API rule | Saturate at `INT64_MAX` (`ydev__after()`). The contract refuses only a negative timeout or width; a time near `INT64_MAX` is a caller's "forever" or "never", and the desc fields have no upper bound in C (the parameter tables stop at 1e15 ns for the loader) |
| A caller's clock (`desc.now`) | Not measured: a correctness rule | The same sum. A caller's clock may start anywhere; the sum saturates for any start |
| `ydev_wait_running()`: now + timeout | Not measured: a correctness rule | With `INT64_MAX` it waits; the MEX function passes `INT64_MAX` for `Inf`. A plain sum timed out at the first look |
| A reopen: now + `desc.retry_ns` (after a failed open, and after a loss) | Not measured: a correctness rule | With `INT64_MAX`, never. A plain sum reopened at every poll |
| A query: now + `desc.probe_ns` | Not measured: a correctness rule | With `INT64_MAX`, the first query, then none. A plain sum queried at every poll |
| A host-timed pulse's end: `yser_pulse_off_at_ns()` (ysp/serial.h) | Not measured: a correctness rule | With `INT64_MAX`, the code holds until the next output. A plain sum wrote the 0 at once |
| XID's width: (width + 0.5 ms) / 1 ms | Not measured: a correctness rule | Capped at 4294967 ms before the sum, the most `mp` carries. A plain sum gave 1 ms (MSVC) |
| A device-timed width in the OUT record: (width + 500 ns) rounded to us | Not measured: a correctness rule | A width the wire refuses (over 2^32 us) is kept as asked. A plain sum gave a negative width in the record of a refused pulse |

### Match key escapes

| Option | Measured | Decision |
|---|---|---|
| Match key escapes | Not measured: an observed fault (a serial number with `:`; an FT2232's two ports) | Percent-encoding of `%`, `:` (not in the location), a space, control bytes and bytes above 0x7E; compared decoded; a location with `:` names one interface. A serial number with `:` split into the wrong fields; a Linux key matched every interface of its port, so an FT2232's two ports could not be told apart. A location escape would change every Linux key on disk |
| Which escape | Not measured: a format choice | Percent-encoding: `%` and two hex digits. `docs/hid_design.md` 4.2 had chosen it for the planned `hid:` key, so both keys use one rule. It is common, and a reader can see it in a listing. A backslash would need a second escape in a rig profile's JSON |
| Which bytes | Not measured: no USB serial number with bytes above 0x7E is known | `%` and `:` (the grammar's own), a space, control bytes and bytes above 0x7E. A listing (`--list`, `list_ports()`) separates its columns with spaces, so a key with a space cannot be copied from it, and a trailing space cannot be seen. Invalid UTF-8 is not a JSON or Python string: `list_ports()` would fail on it. Valid UTF-8 above 0x7E is escaped too: that needs no UTF-8 check. `"` and `\` stay: a JSON writer escapes them |
| `:` in the location | Not measured: a compatibility rule | Not escaped: the location is the last field and runs to the end of the key. Every Linux location has a `:` (`1-1.4:1.0`, port and interface). An escape would change every Linux key in the rig profiles on disk |
| A Linux location with `:` | Not measured: an observed fault | Compared whole: one interface. A field that ended at the `:` let `1-1.4:1.0` match `1-1.4:1.1`, and the two ports of an FT2232, which share one serial number, could not be told apart. A key that `ydev_port_key()` wrote matches the same port as it did |
| A location without `:` | Not measured: a compatibility rule | Compared up to the key's first `:`: each interface on the port. A rig profile may hold `1-1.4` by hand. A prefix rule (`1-1` matches `1-1.4`) was not chosen: a match key names one device |
| Compare encoded or decoded | Not measured: a correctness rule | Decoded, both keys. A hand-typed key may escape a byte that need not be escaped (`%41`) or use lower-case hex (`%3a`). The encoded forms would differ, and the key would not match |
| A bad escape (`%`, `%G1`) | Not measured: an API rule | The `%` is itself. `ydev_key_match()` returns a bool and has no message. A rule that always parses cannot make a typed key fail in a way that the user cannot see. `ydev_port_key()` never writes a bad escape |
| Case | Not measured: a portability rule | ASCII only, after decoding. `tolower()` of a byte above 0x7F depends on the locale |
| A key longer than its buffer | Not measured: a correctness rule | Refused: -1 and an empty string. A cut key names another device or none. The longest key is 300 characters (`YDEV_PORT_KEY_MAX` 301 with the NUL): a 63-byte serial number and a 31-byte location, each byte escaped. A key above 159 cannot be a `desc.key` or a rig profile's key (`YDEV_KEY_MAX` keeps the handle's layout). The serial transport matches with a buffer of `YDEV_PORT_KEY_MAX`, so a shorter pattern still finds such a device |
| A field without its NUL | Not measured: a correctness rule | Read to its array's size minus 1. `YDEV_PORT_KEY_MAX` rests on that bound. A plain `%s` read past the array |

### Parallel keys and open reasons

| Option | Measured | Decision |
|---|---|---|
| A parallel key of the other platform's form, or a relative Linux path | Not measured: no parallel port on the machines here | Refused at `ydev_open()`, with the form to give. ppdev dropped a base and opened `/dev/parport0`; InpOut dropped a path and wrote to 0x378; a relative name opened in the working folder and failed only when the wait timed out |
| A base on Linux: open it or refuse it | Not measured: no port here to check a base-to-ppdev map on | Refuse it at `ydev_open()`, and name `parallel:/dev/parport<N>`. ysp/parallel.h's direct backend grants I/O to the calling thread only (`ioperm()`, `iopl()`); an `outb` from any other thread is SIGSEGV. This layer writes from the reader thread, the caller's threads, its trailing-edge worker and the screen's trigger worker. The direct backend also needs root, and above 0x400 `iopl(3)` opens every port to a typo. A map from the base to its ppdev device (`/proc/sys/dev/parport/parport<N>/base-addr`) was not built |
| A device path on Windows | Not measured: no Windows build here | Refuse it, and name `parallel:0x<BASE>`. InpOut takes a base only: the path was dropped and 0x378 was written, the same fault the other way |
| A relative name on Linux (`parallel:LPT1`, `parallel:378`) | Not measured: an observed fault | Refused at `ydev_open()`, with the same `parallel:/dev/parport<N>` hint; a device is an absolute path. ppdev's `open()` took the name relative to the working folder, so the open succeeded at `ydev_open()` and the user saw "open(LPT1): No such file or directory" only when the wait timed out. A Linux key that starts with `0x` gets the hint too, valid base or not |
| The base's form | Not measured: a parse rule | `0x` and 1 to 4 hex digits, 0x1 to 0xFFFC; anything else refused. `strtoul()` stopped at the first wrong byte (`0x378x` was 0x378), and the `uint16_t` cast wrapped `0x10378` to 0x378. 0 names no port (ysp/parallel.h then opens the only one listed). The control register is base + 2, so a base above 0xFFFC wraps (the limit of `parallel_trigger --port`) |
| Where the key is refused | Not measured: an API rule | At `ydev_open()`, when the transport is `ydev_parallel_transport()`; its open refuses too. A key that can never open is a fault of the desc: `ydev_open()` returns false at once instead of a wait that times out. The open's own check covers a caller that wraps the transport |
| How the reason reaches the wait | Not measured: an API rule | The transport's open writes it into `found` when it returns NULL; the instance keeps the last one (`open_err`, under the lock) and clears it at a good open. `found` is already the open's text buffer, so the transport's signature stays. A transport that writes nothing gives the generic message |
| The wait still times out | Not measured: a correctness rule | Yes: `YDEV_ERR_TIMEOUT`, state OPENING or LOST, the reason after a `:`. A failed open is not an end: the instance tries again every `retry_ns`, because the board can be plugged in later. The reason is the last try's, not a verdict |
| Which reasons | Not measured: a usability rule | Serial: the `yser_open()` error (the port and the OS's text), "no listed serial port matches the key (N listed)", "the key port: names no port". Parallel: the `ypar_open()` error, or the key's refusal. Any transport: "the port failed during identify" when the port opened and then failed. Each is a different fix for the user: a missing module or group, a typed key, an unplugged board |
| Buffers for the open's reason | Not measured: sized by the longest message | `err` and `open_err` hold the longest message whole (a 31-character role, a 127-character reason); a test checks it. An ambiguous key's reason lists ports, so `open_err` is 512 bytes and `err` 640 (Which port, below) |

### Which port

| Option | Measured | Decision |
|---|---|---|
| A key that matches two or more ports | Not measured: an observed fault | Refused, with each port's key; the first RUNNING pins the device; ports open exclusive. The first in name order opened, so the OS's numbering chose the board, and a replug could attach the role to another board |
| More than 32 ports | Not measured: an observed fault (a read past a 32-entry list) | The open lists into 32 entries on the reader's stack; when the count is larger, it allocates that many and lists again. A port that came between the two calls is not in the list. `yser_list_ports()` returns the count, not what it wrote, so the open read past its list. A clamp to 32 would hide the ports after the 32nd. The usual machine lists a handful, so the usual open does not allocate. `yser_list_ports()` allocates anyway, so the open allocates in any case; the read loop does not allocate |
| The refusal's form | Not measured: a usability rule | The reason lists each port's full key and name, comma-separated, each whole or not at all, then "and N more". The instance stays OPENING and tries again every `retry_ns`. `ysp/net.h` refuses an ambiguous inlet key the same way. The full keys let the user copy one. A cut key would name another device or none. A second board can be unplugged, so the refusal is not final |
| A key with empty fields that matches one port | Not measured: a usability rule | Opens it. Most rigs have one board of each kind. `serial:16C0:0483::` is the easy way to say "the Teensy on this computer", and stays valid until a second one is plugged in |
| What the pin holds | Not measured: a correctness rule | `serial:<vid>:<pid>:<serial>:` when that serial number matches one listed port; else the full key, with the location. The serial number follows the board into another USB socket, and a replug into another socket is common. A board without a serial number, or the two ports of an FT2232 (one serial number), are told apart only by the location, so the pin keeps it |
| When the pin is set | Not measured: a correctness rule | At the first open that reaches RUNNING. It stays until `ydev_open()` again. A port that failed identify did not prove which device it is. A board swapped in during a session is another device: close and open the instance to take it |
| What the pin cannot tell | Not measured: a limit of the listing | A board without a serial number that moves to another socket in mid-session is not taken again until a close and an open. A board with the same constant serial number (a CP210x's default `0001`) swapped in after a loss is taken without a message. The location is that board's only identity. The serial number is the only identity that a listing gives for a board in another socket, so two boards that share it look the same |
| A key with a pin that matches two ports | Not measured: a usability rule | Refused: "the device that ran first (`<pin>`) matches N listed ports: unplug the others, or close and open the instance: ...". Only boards that share a serial number get here. In mid-session a new key does not help, because the instance keeps its key and its pin |
| Another board that matches the key | Not measured: a correctness rule | Not opened. The reason says "the device that ran first (pin) is not listed; other ports match the key, not taken: ...". A silent switch puts another device's events under the role. The reason tells the user what the instance sees |
| Two instances, one port | Two `yser_open()` calls with one desc both succeeded on a pseudo-terminal without `exclusive` | `yser_desc.exclusive` on every open. In one process, a list of held ports refuses a second instance before the OS is asked, with the holder's role in the reason. Two roles with one key would each read part of the bytes. `exclusive` is `TIOCEXCL` on Linux and macOS, with `flock()` on macOS (docs/serial.md); a Windows port is always exclusive, so there the second open failed with "Access is denied" and retried for ever. Root on Linux passes `TIOCEXCL`. The OS's text does not name the role |
| Another program holds the port | Not measured: a usability rule | On Linux and macOS, an open that fails with `EBUSY` (`TIOCEXCL`) or, on macOS, `EWOULDBLOCK` (the `flock()`) adds "the port is held by another program (a serial monitor, an uploader) or handle: close it" to the OS's text, and is logged as a refusal. "Device or resource busy" does not say what to do. `errno` is read right after `yser_open()` returns, and is cleared before it. Windows gives "Access is denied" without a hint: that text also comes for other faults |
| A wrapped transport that closes the port itself | Not measured: an observed fault | The serial transport's open releases a hold that the instance still has. The instance opens only without a connection, so a hold at that time is stale. A wrapper whose close called `yser_close()` otherwise went LOST and then found the port "held by role" itself at each retry |
| Where the held list lives | Not measured: no allocation, no limit | Static in the implementation, behind its own lock (a pthread mutex, an SRWLOCK on Windows). An instance leaves it when its port closes. Each instance links itself. Each copy of the implementation has its own list (`ysp.rigfile`'s copy never opens a device); the OS's exclusive covers the rest |
| A port without USB identity | Not measured: an observed fault (`/dev/ttyS0` and `/dev/ttyS1` on the Linux desktop shared one key) | `ydev_port_key()` writes `port:<name>`; `-1` and `""` without a name. Every such port had one key, so `serial:0000:0000::` matched all of them. A name is all that tells them apart. The name stays as it is (no escapes): `port:` keys compare the name exactly |
| macOS USB identity | Not measured: not built | Not done. A `serial:` key matches no macOS port; give `port:/dev/cu.<name>`. `ysp/serial.h` lists names only on macOS, because IOKit would link two frameworks into every implementation. Its FTDI and Apple names carry the serial number |
| What the open records | Not measured: a logging rule | `ydev_stats` gives `found` (the OS name, 128 bytes), `port_key` (the full key, escaped), `serial_number`, `location` and `pin`; TEXT records `port`, `key` and, at the first RUNNING, `pin`. The player's session rows need the device's identity, not only a port name a replug changes. One record cut a key |
| A refusal in the log | Not measured: a logging rule | A TEXT `refused ...` set for an ambiguous key, another board and a held port: once while the reason stays, and again after any other failed open's reason. In mid-session nobody calls `ydev_wait_running()`, so a LOST role's reason must be in the data. Once, because a retry comes every second. After another reason (the board unplugged, then a second one plugged in), the refusal is news again |
| The stats' copy each step: the whole `ydev_stats` (1120 bytes), or its first 192 bytes | `examples/device/bench.c`, Linux desktop (i5-14500), quiet: the part would save 8 to 10 ns a step on a P-core and 32 ns on an E-core ([The stats' copy each step](#the-stats-copy-each-step)) | The whole, under the instance's lock. The strings change only at an open, so a copy of the first 192 bytes would do at each step. A step comes with each read, so a device that sends 1000 bytes a second costs at most about 32 us a second of the reader thread, not of the frame loop. A flag that each writer of the strings must set is not worth that |
| Buffers | `open_err` and `err` add 3,152 bytes to `ydev_device` (GCC 12, x86-64) | `open_err` 512 bytes, `err` 640. An ambiguous key's reason lists ports. The instance's size is under TEXT records |

### TEXT records

| Option | Measured | Decision |
|---|---|---|
| TEXT records: one each, cut; or continued, numbered | Not measured: an observed fault (a key cut to 34 characters named another device) | Continued in records of one word, each with the text's number and index (2 bytes of text a record). One record cut a key to 34 characters, which named another device. Without the numbers a reader could not tell a text with a ring-refused record from a whole one |
| A long TEXT | Not measured: a format rule | More records of one word. A full record continues the text, and a shorter one ends it: a text whose length is a multiple of the record's room gets an empty last record. A record holds 39 characters. Without an end mark, two texts of one word in a row (two refusals) would read as one. `mark` records keep their own form (34 characters each, no end record): each mark follows its own `YDEV_REC_OUT` record, which ends the one before |
| What a reader needs | Not measured: a correctness rule | The text each record is part of, and the record's place in it. A reader then joins only a text's records in order, and a skipped index, a first index above 0 or a missing end is a refused record, wherever the LOSS falls. The numbers of one instance's texts are consecutive from 0, so a skipped number is a text lost whole. A text lost after the last one that came is not seen |
| Where the numbers go | Not measured: a format rule | `u.bytes[YDEV_TEXT_NO]` (38), the text's number: the instance's count of texts, modulo 256; `u.bytes[YDEV_TEXT_PIECE]` (39), the record's index in its text, from 0. The string's NUL is at `u.text[37]` at the latest. Every header field of the record is in use: `seq` is the ring's, `tid` the thread, `t_ns` the time, `source` and `kind` the record's type, `aux` `desc.device`. Two payload bytes are the smallest change: a record holds two characters fewer |
| The cost | Not measured: the records come at an open, not in a trial | Each record holds 36 minus the word's length characters (`key` and `pin` 33, `port` and `role` 32, `ident` 31, `refused` 29, `xid mode` 28). A 300-character key takes 10 records |
| 8 bits each | Not measured: counted from the longest texts | Enough. The longest text is `refused` with `open_err` (512 bytes): 18 records. One open writes 3 to 5 texts (`port`, `key`, `ident`, a `refused` when the reason changes, `pin` at the first RUNNING; `role` once an instance), so a number repeats after 50 to 85 opens. A reader is wrong only after 256 texts lost in a row: it counts them as none, and a text whose end is lost could join the 256th after it. That is every record of 50 or more opens, far past what a loss of a few records does |
| No atomic | Not measured: one writer at a time | `text_no` is a plain byte. One thread writes texts at a time: `ydev_open()` before the reader starts, then the reader (or the caller's `ydev_poll()` in manual mode) |
| `mark` records | Not measured: a format rule | 34 characters each, no number. They come from the caller's thread between the reader's records, and the OUT record before them ties them to their write |
| The instance's size | `ydev_device` 64,776 bytes (GCC 12.2, x86-64) | `ydev_device` grows by `text_no`, 8 bytes |

### Response rules

| Option | Measured | Decision |
|---|---|---|
| A response's code: from the frame loop, a callback, or a rule on the reader thread | `response_lag.c`, in-process devices, Windows 11, i7-1360P, 2026-10-21. Press to write start through the frame loop at 60 Hz: p50 8.7 ms, max 16.7 ms. Through the rule: p50 5.2 us, max 38.7 us ([Response rules: the lag](#response-rules-the-lag)) | A rule (data, checked at open), written on the reader thread, not handed to a worker. A worker would add its wake, most of `ydev_out_pulse()`'s 5.3 to 8.7 us p50. Atomics would save about 100 ns beside a 0.4 ms USB write |
| A callback or a rule | Not measured: a design rule | A rule: choices with a code each, a window, a fire count; armed by the frame thread, tried by the reader thread. A rule is data that the player lowers from the definition and `ydev_rule_open()` checks. A callback is user code on an elevated thread that holds the device's next read. A program that needs more calls `ydev_rule_input()` from a sink of its own |
| Where it lives | Not measured: a dependency rule | `ysp/device.h`; the glue to the collector (`yrsp_rule_*`) in `ysp/response.h`, outside its include guard. `ysp/response.h` is pure computation (no threads, no OS calls); the rule needs a lock and writes to an output. `ysp/device.h` has the reader thread, the output's lock and the records. The glue reads the collector's state, so the collector's header owns it, as `ysp/device.h` owns its `ysp/screen.h` glue |
| Where it runs | `yscr_push_input()` 1.9 to 2.6 us | On the reader thread, after the event's time is mapped and before the sink. The sink only queues; the code is the write that the gap is about |
| Write on the reader or hand it to a worker | Most of `ydev_out_pulse()`'s 5.3 to 8.7 us (p50) was the worker's wake ([Outputs on a fake transport](#outputs-on-a-fake-transport)) | On the reader. A worker adds its wake. The reader's next read waits for the write (about 0.4 ms over USB); the events keep their device times |
| The lock | Not measured: atomics would save about 100 ns beside a 0.4 ms USB write | One lock per rule. The fire is claimed under it; the write is made outside it, under the output's lock. No lock is taken inside another, so the rule cannot deadlock with the screen's trigger worker or the frame loop's own writes. The fire count stays exact with two producers (a box and a sink of your own) |
| Which time | Not measured: a correctness rule | The event's t (the device's mapped time), against `[from, until)`. The collector classifies a press by its t; the same comparison gives the same class. A report read late keeps its time |
| Which presses | Not measured: a convention | A PRESS without REPEAT; the first choice that matches; at most `max_fires` per arm (0 = 1). jsPsych's default: the first response ends the trial. ysp/response.h's R1. R2 (a press of a control already down) is not repeated: a box sends no repeats, and the fire count bounds the codes |
| Window from the collector | Not measured: a correctness rule | `[onset + min_rt, onset + duration)`, from the plan until the final onset; closed after a response ended the collector's window, not at its deadline. The collector counts a press stamped before the deadline and read after it, so its code goes too. A plan is known before the frame is shown, so the window is open before any valid press |
| The record | Not measured: a format rule | `YDEV_REC_OUT` with `YDEV_OUT_RULE`, the press's t in `i64[3]`. The payload has no free field. A RULE write has no flip deadline and no board ticks, the other uses of `i64[3]`. Write start minus press is `i64[0] - i64[3]`, as deadline to write is for FLIP |
| A code that the final classification does not match | Not measured: a data rule | `ydev_rule_fires()` keeps each fire of the arm; `yrsp_rule_sent()` gives them to the collector, and the result flags `YRSP_R_SENT_MISMATCH`. The rule decides on the window it has at the press; a final onset a frame later can make that press an anticipation. The code is in the EEG, so the trial's row must say so. A flag in `rsp_flags`, not a new column: the row already has the result's flags, and the files' columns stay the same |
| Info for the frame thread | Not measured: a data rule | `ydev_rule_get()`: the arm's fire count, the last fire's press, code, result and write times; a write that ends after a re-arm does not touch the new arm's info. The data row needs the code and its lag; a late write belongs to the trial before |
| Keys and raw mice | Not measured: not hooked | Not hooked. SDL's raw keyboard thread and the raw-mouse reader are `ysp/screen.h`'s. A keyboard is not a response box (ysp/screen.h, INPUT) |

### Parameter tables

| Option | Measured | Decision |
|---|---|---|
| One call per family, or one call that takes the family | Not measured: an API rule | One call: `ydev_params(family, &n)`, NULL and `n` 0 for a value that is not a `YBOX_` family. The families share one desc. A new family is a new case, not a new function, and a loader iterates `YBOX_XID` to `YBOX_FAMILY_LAST` with `ybox_family_name()` |
| Which rows a family has | Not measured: derived from `ybox_caps()` | Only the fields it reads: `kind` and `silent_ns` for input families; `probe_ns`, `max_width_ns` and `no_identify` for the families that answer queries (XID, LINE); `baud` for every serial family; `pulse_ns` for output families; `latched` for the MMBT-S; `min_hold_ns` for host-timed outputs and the MMBT-S. A key that the family ignores is a mistake in a profile, so the loader can refuse it. The test derives the expected rows from `ybox_caps()`, so a family's rows follow its capabilities |
| The defaults | Not measured: the family's own | The family's own, as `ydev_open()` resolves them: `baud` 9600 for the MMBT-S and 115200 for the rest, `max_width_ns` 20 ms for XID and 1.3 ms for LINE, `kind` SYNC for PHOTO and BOX for the rest, `min_hold_ns` 0.25 ms and 0 on the parallel port. This is why the table is per family: one table could not state one default |
| A zero `baud` in the handle | Not measured: nothing on the wire changes | `ydev_open()` writes the family's baud into the handle's desc. The table's default and the handle then agree, and the handle states the rate it opens. The serial transport opens at that rate either way |
| `kind` values | Not measured: an API rule | `mouse=1` to `user=8`, without `keyboard=0`. A zero `kind` is the family's kind, so a desc cannot choose the keyboard |
| The shape | Not measured: a repository rule | `name`, `type`, `min`, `max`, `def`, `unit`, `doc`, `values`: the shape of every ysp table (docs/conventions.md). The tables of response, device, the methods and the timeline read alike |
| Not in the tables | Not measured: an API rule | `device`, `sink`, `ring`, `transport`, `manual`, `now`, `roles`. The program sets them, not a profile or a role. LSL roles (`family lsl` in the rig profile) are ysp/net.h's |
| Upper bounds | Not measured: a range for the designer | Times to 1e6 s; `pulse_ns` to 10 s (the rig profile's bound), 9 ms on BioSemi; `baud` to 10,000,000 (the profile's bound). A range for the designer's input, not a limit that `ydev_open()` enforces |

### The rig profile file

| Option | Measured | Decision |
|---|---|---|
| Where the code lives | Not measured: a dependency rule | `ysp/rigfile.h`, prefix `yrig_`, on `ysp/device.h` and `ysp/json.h`. The profile is the rig's, not only its devices' (the display's onset offset and calibration are in it); it is files, hashes and a parser, which the device layer's run-time path does not need; a format change does not change `ysp/device.h`'s version. Binding fills a `ydev_desc` and families are `ysp/box.h`'s names, so it includes the device layer (one direction) |
| The parser | Not measured: one set of edge cases | `ysp/json.h`, the repository's one strict reader (docs/json.md). The pack tool had a strict reader; one reader for both means one set of edge cases |
| Canonical form | Not measured: a format rule | `ysp/json.h`'s YJS_WRITE_PRETTY and a final LF; seconds as the exact decimal of the nanoseconds; defaults left out. The hash then depends on the values only. The pack manifest has the same form |
| Unknown keys | Not measured: a correctness rule | Refused at every level, with the field path, line and column. A misspelled `ftdi_latency_s` would otherwise be a silent default |
| A loopback file's name | Not measured: a correctness rule | `loopback/<sha256>.txt`; the profile keeps the hash only. A name and a hash that could disagree are one more check that can fail |
| The checks | Not measured: a correctness rule | MISSING, CHANGED, and DIFFERS (an output latency file whose summary is not the profile's). A hand-edited median with a genuine file is as wrong as a changed file |
| A failed check | Not measured: a policy | Not a load error: a note, and tier UNKNOWN for the role. The rig can still run, with the tier it can prove, and the log says why |
| The tier | Not measured: ysp/input.h's tier rule | `yrig_source()`: tier 1 only for an input family with a device clock whose `bounds` file checks. ysp/input.h's tier 1 is a device clock mapped by a fit that a loopback checked. No output has a tier |
| A new binding | Not measured: a correctness rule | Drops the role's latency and bounds. They were measured on the device the role had before |
| Writing | Not measured: a correctness rule | `yrig_save()` reads its own bytes back before it writes, sets `written`, makes the folder (0700 on POSIX), writes a temporary file and renames it. A profile that would not load is never written; a reader never sees half a file |
| The folder | Not measured: a security rule | `yrt_user_dir(YRT_DIR_CONFIG, "rig")` only; refused means `YRIG_ERR_FOLDER`, no other folder. A folder another user can write may hold a planted profile (POSIX; on Windows `yrt_user_dir` reads no ACL) |
| Limits | Not measured: a profile is a few KB | 1 MiB of text, 32 roles (`ydev_roles`), 16 buttons, nesting 8. Bounds keep a hostile file cheap |
| LSL streams | Not measured: a format rule | Family `lsl` (`YRIG_FAMILY_LSL`, 64: no `ysp/box.h` number), key `lsl:<name>:<type>:<source_id>:<hostname>` (the rule in [Keys in the rig profile](#keys-in-the-rig-profile)); no `baud`, `ftdi_latency_s`, `latched` or `pulse_s`; `yrig_desc()` and `yrig_open_device()` refuse it and name `ysp/net.h`; `yrig_source_role()` gives the tier rule by role name, and counts `lsl` as a device clock. A rig profile names a stream as it names a port. The file format did not change for it. `ysp/rigfile.h` does not include `ysp/net.h`: the player passes the role's key to the inlet |
| Opening a role's device | Not measured: an API rule | `bool yrig_open_device(dev, p, role, base)`, the message in `ydev_error(dev)`. It opens a ysp/device.h handle, so its message belongs where every open's message is (README.md, Conventions). A role the profile refuses (missing, unbound, lsl) writes its message there before the open, so the caller reads one place. `yrig_init()` stays an init; `yrig_load*()` and `yrig_save*()` stay load and save with a caller buffer: they fill a plain struct from a file |

### Saving the profile

| Option | Measured | Decision |
|---|---|---|
| The rename | Windows 11, 4 copies of `test_rigfile` at a time, each in its own folder, 300 runs each: with one `MoveFileExW()`, 9 of 1200 (MSVC) and 20 of 1200 (MinGW-w64) runs saw `ERROR_ACCESS_DENIED` (5), and no other failure; with the tries, 0 of 1200 (MSVC build; a MinGW-w64 build and its ctest -j 4 ran beside part of it) | 5 tries, 10 ms apart, on `ERROR_ACCESS_DENIED`, `ERROR_SHARING_VIOLATION` and `ERROR_LOCK_VIOLATION`; then `YRIG_ERR_IO`, the old file kept and the temporary file removed. Another program had one of the two files open without `FILE_SHARE_DELETE` (a scanner or an indexer; the test shares the folder with nobody). A file opened by Python's `open()`, which does not share delete, gives the same failure at once. ysp/dataset.h does this for `session.json` |
| The message | Not measured: a usability rule | The step that failed and the OS error: `<path>: cannot replace it (Windows error 5; another program has it open?); the old file stays`. "cannot write it" did not say which of three steps failed |
| Opening files | Not measured: a sharing rule | `_wfsopen()`: a read denies no one, a write denies other writers, as ysp/dataset.h. `_wfopen_s()` (MSVC builds) denies every other open: a load failed while another program, or a second rig program, had the profile open. MinGW builds used `_wfopen()`, which shares |
| The test | Not measured: a test rule | `ROLE(p, name)` for every role a check reads: a missing role is a failure, and the check reads a zeroed scratch role. A failed save must not take the rest of the test with it |
| The call on macOS | Not measured: no power cut was made | `fcntl(F_FULLFSYNC)` on the temporary file. It also asks the drive to flush its cache |
| A volume that refuses it | Not measured: follows SQLite | `fsync()`. A network or FAT volume may not support it (SQLite does the same). ysp/dataset.h and ysp/trials.h do the same |
| The folder after the rename | Not measured: no power cut was made | Synced on POSIX (`F_FULLFSYNC`, then `fsync()`, on macOS), as ysp/dataset.h does; a failure there does not fail the save. Without it a power cut after `yrig_save()` returned can bring the old profile back. A file system that cannot sync a folder (`EINVAL`) has nothing to sync |
| A test's way in | Not measured: a test seam | `YRIG__FULLFSYNC(fd)`. The test counts the calls and makes the volume refuse |

### The rig profile tools

| Option | Measured | Decision |
|---|---|---|
| The bounds' reference | Not measured: no capture path has had a loopback check | A second line board (`firmware/ysp_line/`): its output pin drives the input, and its "O" report, mapped by its own bracket fit, is the event's time. devices_spec 12 proposes the line-in capture. Its times are tier 3 (ysp/audio.h), and a capture's fixed delay would go into every bound. The board stamps its pin change in its interrupt, on native USB. Its own error stays in the result: the file states its fit's widest bracket and spread |
| lo and hi | `rigfile_bounds --sim`: the raw range missed the truth in the first run (truth -57.5 to +59.8 us, raw -106.2 to +34.7 us). "Late by 0 to the bracket" (d - 1 us to d + bracket + 1 us) missed it in 2 of 60 runs, by 1.0 and 5.1 us; the map was early by up to 65 us. Widened on both sides: truth inside in 160 of 160 runs ([The bounds tool on simulated boards](#the-bounds-tool-on-simulated-boards)) | Each difference widened on both sides by the widest bracket the reference's map rested on at that change, plus 1 us (the board's tick); lo the least, hi the most; not percentiles. The file says `bounds_method reference-bracket` and keeps the raw range. The reference's own error is in every difference, so the raw range need not contain the truth. The map also rests on the board's syncs, pairs of width 0 whose delivery no bracket bounds. A bound that leaves out 1% of events is not a bound |
| Matching | Not measured: a correctness rule | Both changes of each pulse (20 ms by default), each to the first press or release within half a width; any other event of the input fails the run. Both polarities are checked. An extra event means a wrong wire or a bouncing contact, and a bound from such a run is not one |
| When `--store` writes | Not measured: a policy | Only when at least 90% of the changes matched and nothing was extra. A profile is evidence; a failed run must not replace a good one |
| Families | Not measured: a tier rule | `xid`, `line`, `photo` (ysp/device.h with a device clock); `lsl` is open. Tier 1 is for a device clock; an LSL inlet is ysp/net.h's and needs its own run loop |
| The onset tool's input | Not measured: a format rule | The per-edge CSV that `photodiode_check --csv` and `screen_loopback` write (`frame,level,onset_ns,photodiode_ns,diff_us,path,flags`), read strictly; integer ns, not the rounded `diff_us`. It is what a photodiode run produces. The run must have `desc.onset_offset_ns` 0 (both programs leave it 0); the CSV does not say, so the how-to does |
| The offset | One edge matched to the wrong flip moves a mean of 200 edges by 80 us at 60 Hz, and the median not at all | The median of light minus flip onset over both polarities. A stimulus change can go either way; the file keeps each polarity's median for a display whose rise and fall differ |
| Presentation paths | Not measured: no measurement shows that one offset fits both | One path per offset: a CSV with two is refused unless `--path N`. A composed frame goes through the compositor and an independent flip does not (docs/screen.md), so a mix is refused rather than averaged |
| Minimum | A 600-frame run at 60 Hz gives about 200 edges | 100 edges (`--min-n`) |
| The file the profile names | Not measured: a format rule | The tool's own summary file (`ysp-display-onset 1`, `ysp-in-bounds 1`), with the samples and, for the onset, the CSV's SHA-256. As `device_out_latency` (11.2: "the tool's own file"); the CSV's hash ties the summary to the raw run |
| Where the run goes in the profile | Not measured: a format rule | `display.latency`, in a role latency's shape; `display.onset_offset_s` must equal the file's `onset_offset_s`. 11.2 lists only `onset_offset_s` for the display; without the run's hash, the offset could not be checked as a role's latency is. An offset edited by hand with a genuine file gives DIFFERS |
| Shared code | Not measured: a dependency rule | Only the readers of the two formats, in `ysp/rigfile.h` (`yrig_read_loopback()`); the statistics and the CSV parser stay in the tools. The player needs the readers for the DIFFERS check at load; it never computes a distribution |
| Bounds files at load | Not measured: a correctness rule | Compared with the profile's summary like latency files; a file of another kind DIFFERS. A hand-edited bound would otherwise give tier 1 to a range nobody measured. A file with no format line is checked by hash only, so hand-made files keep their check |

### The viewing geometry

| Option | Measured | Decision |
|---|---|---|
| Where in the file | Not measured: a format rule | A top-level `view` object, beside `display`. `display` requires `onset_offset_s`, a photodiode result; a rig with a ruler and no photodiode must still have degrees, and making the offset optional would change what `display.set` means for every reader. The distance is the chin rest's, not the display's. If a rig gets two displays, each gets its own geometry then |
| The fields | Not measured: geometry | `distance_mm`, `width_mm`, `width_px`, all required. ysp/gfx.h's `ygfx_view` has the first two, and its `width_mm` is the drawable's. A window is narrower than the screen, so the screen's mm alone give a wrong scale in a window; `width_px` gives the pitch (`width_mm / width_px`), which a window shares. It also says which mode the width was measured in |
| Numbers | Not measured: a format rule | mm as doubles, written as the shortest decimal that reads back the same (ysp/json.h); `width_px` an integer, 1 to 100000; each mm above 0 and at most 100000 (ysp/gfx.h's table's bound). A hand edit (570.0, 5.7e2) gives the same bytes and hash. Seconds are fixed-point because a duration must be exact to the ns; no length needs that |
| The hash | Not measured: a compatibility rule | A profile without `view` writes no `view` bytes, so it keeps its hash; `view` is in the hash once set. The geometry changes every size in degrees, so the data file's `yrig_hash()` must change with it |
| The helper | Not measured: arithmetic | `yrig_ppd()`: width_px / width_mm * distance_mm * tan(1 deg), ysp/gfx.h's YGFX_DEG expression, 0 without a view. ysp/rigfile.h does not include ysp/gfx.h; the manual gives the two lines that fill a `ygfx_view` |
| No view | Not measured: a policy | `yrig_ppd()` gives 0; the program decides. The 2AFC example falls back to nominal numbers (570 mm, 0.27 mm a pixel), flagged NOMINAL in its meta, as it does for the calibration; the definition has no fallback (experiment_format.md 2.14). An example must run on CI with no profile; a definition's degrees are a claim |
| A full-screen mode of another width | Not measured: no rule fits every display | Not converted; the 2AFC example prints the ratio and flags MODE in its meta. The panel may scale, letterbox or center the image, so the user measures in the mode used |

### The signal adapters

| Option | Measured | Decision |
|---|---|---|
| Where in the file | Not measured: a format rule | A top-level `signals` object, beside `roles`. A signal is not a ysp/device.h instance: a raw mouse comes through ysp/screen.h's `desc.raw_mice` and has no match key, family or loopback. In `roles` every reader of a role would have to skip it |
| An adapter | Not measured: a design rule | A named preset (`raw_mouse`, `eye`), not a list of ysp/sig.h nodes. The rig says what the device is and its scale; the program owns the nodes (the `--sim` adapter's source and integrator). A node list in the profile would tie it to ysp/sig.h's node set |
| `per_count` | Not measured: a format rule | One number for both lanes, or `[x, y]`; written as one number when the lanes are equal. A mouse is mostly isotropic; a y axis that points up is a negative y. One spelling per value keeps the hash stable under a hand edit |
| Ranges | Not measured: a correctness rule | `per_count` not 0, magnitude at most 1e6; `bounds` magnitude at most 1e9, `lo` below `hi` in each lane; `late_s` 0 to 1 s. A 0 scale freezes the role; an overflow to infinity must not read as a scale; an empty range clamps the role to a point; a lateness above a second is a fault, not a rig |
| `device` | Not measured: a correctness rule | `any` (default) or `click`; a `raw_mouse` signal with `any` must be the only `raw_mouse` signal. The spec first refused two `any`s only. `any` beside a `click` also takes the clicked mouse's counts, so one movement would drive two roles |
| No stable mouse key | Not measured: not built | None. A raw mouse has a session id and a 23-byte name, both unstable across a replug. The USB location is the stable key on each OS; it waits for unattended sessions |
| Units | Not measured: arithmetic | `yrig_units_factor()`: 1 for the same units; display_px, display_cm and display_deg convert through `view` (`width_px / width_mm` px per mm, `yrig_ppd()` px per degree, at the center); `workspace_cm` and `device` convert to nothing. The profile already holds the only rig fact the conversion needs. A workspace cm is not a screen cm: that needs a gain the profile does not have |
| The hash | Not measured: a compatibility rule | A profile without `signals` writes no `signals` bytes, so it keeps its hash; `"signals": {}` writes none. A data file's hash changes with the scale its positions came from |
| What the header does | Not measured: a dependency rule | Read, check, write, find, add, remove, the factor. The checks against a definition, the lowering and the click binding are the player's. ysp/rigfile.h does not include ysp/sig.h or ysp/experiment.h |
| Where the tracker is | Not measured: a design rule | An `eye` signal names a role of `roles` (`"role": "tracker"`); that role binds the tracker. The tracker is a device with a key, options, a clock and a file. One place says which tracker the rig has; the signal says only which of its samples a gaze role reads |
| An eye signal's units | Not measured: follows from each tracker's coordinates | `display_px` or `device` only. The program sets EyeLink's and the mouse emulation's screen coordinates to the display's mode, so their gaze is display px. Pupil gaze is in the scene camera's units; a map to the display is a calibration the profile does not hold. cm and deg come from px through `view`, in the program, as for a raw mouse |
| An eye signal's scale | Not measured: a correctness rule | None: no `per_count`, `bounds` or `device` (each refused by field). A tracker's px are the display's; a scale would be a calibration error. A click binds a mouse, not a tracker |
| The eye | Not measured: a correctness rule | `left`, `right` or `both`, required; `YRIG_EYE_*` is ysp/input.h's `YIN_EYE_*` plus 1. `both` is the fixation check's usual input. With no default, a profile cannot read one eye in silence |
| An eye signal's `late_s` | Not measured: depends on the tracker's link | As for a raw mouse: 0 to 1 s, optional. The program's bound for complete input. A tracker's link differs by model and host, so the program decides the default (none for a real tracker) |
| The roles' order | Not measured: a parse rule | The reader reads `roles` before `signals`. The check that the role is an eye tracker needs `roles`; a JSON object has no order, so the reader does not depend on the text's |
| Remove and bind | Not measured: a correctness rule | `yrig_remove()` refuses the role an eye signal reads; `yrig_bind()` of it to a family that is not an eye tracker returns `YRIG_ERR_FORMAT`. A profile that the program changed must load again (json_fuzz target 2's rule) |
| Storage of an eye signal | `yrig_signal` grows by `role[32]` and `eye`; `yrig_profile` 640 bytes larger (GCC 12, x86-64) | `yrig_signal` grows at its end: `role[32]`, `eye`. Fixed size, no allocation, as the rest of the profile |

### Eye trackers, VPixx devices, the mouse and the webcam

| Option | Measured | Decision |
|---|---|---|
| Family names | Not measured: a naming rule | `eyelink`, `pupil_neon`, `pupil_core`, `mouse`, `webcam` (`yeye_backend_name()`), and `dpx`. The name in the profile is the name in the tracker's log and the bindings' `backend` argument. One family per eye backend, because each backend has its own key shape and options |
| The family values of the mouse and the webcam | Not measured: a compatibility rule | `YRIG_FAMILY_MOUSE` 69 and `YRIG_FAMILY_WEBCAM` 70. They follow `dpx` (68), so the other families' values do not move |
| The match key of an eye tracker | Not measured: a correctness rule | The address: `eyelink:<IPv4>`, `pupil_neon:<host>:<port>[/<serial>]`, `pupil_core:<host>:<port>`. A Neon key's optional serial goes to `yeye_desc.serial`. The tracker reports its serial only after the connect, so the address finds it and the serial confirms it, as the dpx model check does. ysp/eye.h checks it after every connect, before a sample (docs/eye.md, "The expected unit"); a check after RUNNING ran once, so a reconnect to another unit went unchecked, and the profile has none. A phone's address can move to another phone on the rig's network. Only Neon reports a serial (the module serial); EyeLink's SDK has no call for one and Pupil Remote names no unit, so their keys refuse a serial that could never match. The serial follows a `/`, which no host or port holds. `ysp/eye.h`'s EyeLink backend takes no port (`desc.port` is Neon's and Core's), so its key has none |
| The host's grammar | libeyelink_core 2.0.0.548's `set_eyelink_address()` (core_expt.h: "a dotted 4-digit IP address") refused a name, an IPv6 address, three or five parts, 256 and a trailing space, and took `01.2.3.4` in a base it does not document, measured on the Linux desktop | What each backend can use. `eyelink`: a dotted IPv4 address, no leading zero, so the key takes one spelling. `pupil_neon`: a name or an IPv4 address. `pupil_core`: those, or an IPv6 address in brackets that is not link-local. 1 to 63 bytes (`desc.address` is 64). `ysp/eye.h`'s Neon client writes the bare host into its HTTP `Host` header and RTSP URL, which an IPv6 address breaks. The Core client calls `getaddrinfo()` with `AF_UNSPEC`, so names and both families work, but a link-local address needs a zone. A key that the backend cannot use would fail at the session's start, not at the load |
| The dpx pulse width | A 5 s pulse loaded and opened, then every pulse failed | 100 ns to 4.294967295 s; a bind to dpx drops a pulse outside it. `ydpx_out_pulse()` refuses other widths, and `ydpx_open()` does not check `trigger_width_ns`, and the screen's trigger channel drops that result |
| An in-memory dpx pulse | Not measured: a correctness rule | `yrig_dpx_desc()` refuses a `pulse_ns` outside 100 ns to 4.294967295 s (`roles.<role>.pulse_s: ...`), the desc unchanged. The load checks the file's `pulse_s`, but a program can set `pulse_ns` in memory. `ydpx_open()` takes any width, and every pulse outside the range then fails |
| dpx button codes | Not measured: a correctness rule | `1` to `16` (the DIN bit + 1, the event's `control`); a bind to dpx from another family drops the buttons. A code above 16 names no button. Another family's codes name other buttons |
| The match key of a VPixx device | Not measured: one grammar | `ysp/dpx.h`'s key as it is: `dpx:` or `dpx:<serial>`, at most 79 bytes. `ydpx_open()` already checks the serial. A second grammar here would drift from it |
| A key's prefix and the family | Not measured: a correctness rule | A key that starts with `lsl:`, `eyelink:`, `pupil_neon:`, `pupil_core:` or `dpx:` needs that family, both ways; refused at the load and at `yrig_bind()`. As `lsl`: a key of one family on another would open the wrong backend or fail at the session's start |
| What the profile carries | Not measured: a design rule | The rig's facts: the address and port, EyeLink's clock map, the widest bracket on this network, Neon's TCP, the VPixx model, the DIN wiring, the debounce, the DOUT pulse width, the Pixel Mode, the PROPixx's mounting, button names. Each is fixed by the rig's wiring, network or room. The clock map and the bracket width come from this rig's loopback (docs/eye.md) |
| What stays the experiment's | Not measured: a design rule | Calibration targets, `screen_w` and `screen_h`, gaze events, the stream, `desc.map`, the sink, the ring, the sequencer program, the video mode, the CLUT. They change with the experiment or the display mode. The CLUT is the display's calibration. Sub-frame layouts follow the sequencer program, which the experiment picks |
| The vendor library's path | Not measured: a security rule | Not in the profile; `YSP_EYELINK_PATH` and `YSP_DPX_PATH` stay. A profile that names a library would make a program load the code that the file names. The profile is data |
| The VPixx model | Not measured: a correctness rule | Optional; one of the five I/O devices `ydpx_open()` selects (DATAPixx, DATAPixx2, DATAPixx3, VIEWPixx, PROPixx controller), checked by `yrig_dpx_setup()` against `ydpx_identity()`. `dpx:` takes any device, so a moved device would run with another device's wiring. The name is checked at the load, so a misspelling fails there and not in every session. The check runs after `ydpx_open()`, which has already written the DIN log, the DOUT table and the debounce: `ydpx_desc` has no expected model. With a `dpx:<serial>` key the wrong device does not open |
| `din` | Not measured: follows `ydpx_open()`'s checks | `box`, `sync` and `active_low` together, each 0 to 65535, `box` and `sync` apart; `box` 0 and `sync` 0 is a DOUT-only role. `din_custom` replaces all three masks; a partial object would need a hidden default. `ydpx_open()` refuses an overlap, so the load does too |
| `pixel_mode`, `rear`, `ceiling` | Not measured: a design rule (the fake libdpx shows the registers kept) | In the profile: they are the rig's cable and room, the same for every experiment on it. Applied by `yrig_dpx_setup()` after the open, `off` and `false` too; without a PROPixx, front and floor are skipped and rear or ceiling refused. The calls need an open device, so they cannot be desc fields. The device keeps its registers across programs, so skipping `off` would leave the last program's mode. Writing `off` on a device without a DATAPixx3 needs `ysp/dpx.h` 0.1.2 or later, which calls only the Pixel Mode functions that the device has: libdpx's DATAPixx3-only Pixel Mode B functions fail with -1012 on another device, and the RGB and GB functions take devsel 20 to 59 only. `ydpx_ppx_orient()` refuses any orientation without a PROPixx, so writing front and floor there would fail every DATAPixx-only role |
| Setting an option | Not measured: one set of checks | One function, `yrig_set_option(p, role, name, value)`, for every family's options; value is JSON text, a bare word a string, `null` removes the option. It builds the role as the writer would, puts it through the reader's role check, and on success copies back the options only. The CLI (`--option`), Python (`set_option()`, value through `json.dumps()`) and the MEX (`'set_option'`, a char value as it is, a struct, a logical or a scalar converted) call it. One set of checks and messages, the load's: a setter with its own checks would drift from the reader, as each new option would need a third and fourth copy. A refused value changes nothing, as `set_signal()`. The key, family and loopbacks are not copied back, so a key edited in memory still meets `yrig_eye_desc()`'s check. The messages carry no line and column, which would point into text that the user never saw |
| What a setter refuses besides the reader | Not measured: a correctness rule | A name the role's family does not have, `null` too, with the reader's message (`roles.core.options: unknown key "bogus"`, `roles.core.options.tcp: family pupil_core has no tcp`). A value larger than `YRIG_MAX_BYTES` (1 MB), and a value whose parse fills the check's 16 MB arena: `YRIG_ERR_FORMAT` naming the field. A `null` for a name that is not there removes nothing, and the reader then passes, so a misspelled removal returned OK. A value no profile can hold is the caller's to fix: "out of memory" (`YRIG_ERR_IO`) read as the machine's fault, and the CLI and bindings report an I/O error for it |
| A key edited in memory | Not measured: a correctness rule | `yrig_eye_desc()` parses `r->key` again and refuses a bad key or one that no longer matches `r->eye`. The hash covers the key. Using the host of the load or the bind would connect to one device while the data file names another |
| A camera name edited in memory | Not measured: a correctness rule | `yrig_eye_desc()` compares the key's name with `r->eye.camera` and refuses a difference. As for an address: the hash covers the key, and the program opens `r->eye.camera` |
| The binding | Not measured: a dependency rule | Static inline glue outside the include guard: `yrig_eye_desc()`, `yrig_eye_cam_desc()`, `yrig_dpx_desc()`, `yrig_dpx_setup()`, defined when `ysp/eye.h` or `ysp/dpx.h` is included first (or this header again after them). `ysp/rigfile.h` stays dependency-free past `ysp/device.h`; `ysp/dpx.h` uses the same pattern for its screen glue. `yrig_desc()` refuses these roles and names the header, as for `lsl` |
| The tier | Not measured: a tier rule | `yrig_source_role()` gives tier 1 with the bounds for `eyelink`, `pupil_neon`, `pupil_core` and `dpx` when the bounds file checked. Each maps a device clock, so a checked range holds, as for `lsl` |
| The mouse's and the webcam's tier | Not measured: a tier rule | Neither is tier 1. A mouse role keeps `YIN_TIER_SIM` from `yeye_source()`; `UNKNOWN` for any other tier. A webcam's `t` is SDL's capture stamp moved by one offset, not a device clock fit (docs/eye.md). `UNKNOWN` for the mouse would hide that no eye was measured |
| `latency` and `bounds` | Not measured: no tool measures them | The same shapes and loopback files, with the meanings in the reference table. The tier rule and the checks need nothing new. No tool measures them, so no value is stored and none is invented |
| `latency` and `bounds` on the mouse and the webcam | Not measured: a correctness rule | Both refused on `mouse`; `latency` refused on `webcam`. The mouse's clock is its own, and no loopback measures an emulation. The webcam stamps with `ysp_rt`, so a mark's latency is 0. A webcam's bounds keep the eye trackers' meaning |
| Older profiles | Not measured: a compatibility rule | A profile without these families keeps its bytes and hash. A reader without them refuses a new family by name. Existing data files keep their profile hash. A reader that skipped the role would run without the tracker |
| The mouse's key | Not measured: no device to match | `mouse:` alone. The emulation reads the pointer that the program feeds. A key with more would look like a binding that the backend cannot honor |
| The webcam's key | Not measured: a correctness rule | `webcam:` or `webcam:<name>`, the name as `SDL_GetCameraName()` gives it, 0 to 127 bytes, no control character; `:` and `/` allowed. An index can change between boots, so a rig with two cameras could open the wrong one. SDL's names hold `:` and `/` (a USB path), so the serial rule of `pupil_neon` does not apply. 127 bytes is `yrig_eye.camera`; a longer name would be cut and match another camera. `webcam:` is a rig with one camera |
| Which webcam options are the rig's | One ONNX Runtime thread per model took 46 ms a frame on an i5-14500 P-core, over a 30 fps camera's 33 ms (docs/eye.md) | `camera_size`, `threads`, `workers`, `cpus`. The machine decides them, so `threads` and `workers` follow the cores. `cpus` names the cores that the rig keeps free of other work. `camera_size` is the mode that the rig's loopback measured; another size is another latency |
| Which are the program's | Not measured: a design rule | `model_dir`, `ort_api_base`, the calibration's timing, `lambda`, `max_rows`, `image_mode`, `ppd`. The model and the calibration are part of the method: the same files and settings must run on every rig, and the model's SHA-256 goes to the log. A profile that names a model folder would make a program load code that the file names, as for the vendor libraries. `ppd` is the view's (`yrig_ppd()`), already in the profile |
| The mouse's knobs | Not measured: a design rule | The program's; no options. Noise, offset, dropout, latency, drift, rate and seed make a simulation. They change with the test, not with the desk. Its `ppd` is `yrig_ppd()` |
| `workers` 0 | Not measured: a canonical-form rule | Refused; 1 or 2. 0 is `ysp/eye.h`'s default (2). A stated 0 would write as nothing and read back as unset, so the canonical bytes would not be stable |
| `cpus` | Not measured: a canonical-form rule | A list of 1 or more CPUs, 0 to 1023, each once, written in ascending order. The canonical form has one spelling per set, so the hash does not change with the order. An empty list is all zero, which `ysp/eye.h` reads as its default: a stated empty set would mean nothing. 1023 is `yeye_cam_desc.cpus` (16 words of 64 bits) |
| The glue for the mouse and the webcam | Not measured: an API rule | `yrig_eye_desc()` sets the backend, `address` NULL; `yrig_eye_cam_desc()` fills a `yeye_cam_desc` for a webcam role and refuses another family. `yeye_desc.cam` is a pointer to the caller's struct, so it cannot be filled through `yrig_eye_desc()`. A desc reused from a tracker's open must not carry an address over. All zero CPUs leave the caller's set |
| `yrig_eye` | The webcam fields add 272 bytes a role (x86-64 gcc); `camera` and `cpus` are 128 bytes each | Grows at its end: `camera`, `cam_w`, `cam_h`, `threads`, `workers`, `cpus`, then `edf_off`, `commands`, `restore`. Code that reads the earlier fields keeps its offsets |
| The bindings of the mouse and the webcam | Not measured: an API rule | `ysp.rigfile.Family` and the MEX names have `mouse` and `webcam`. `desc()` gives a mouse role's `ysp.eye.Tracker` arguments, and a webcam role's with `cam`, the settings the rig names. `ysp-eye` and MEX `ysp_eye` bind the webcam backend. `cam` holds only what the rig names, from `yrig_eye_cam_desc()`, so the rest stays the binding's default; the model folder and the calibration's settings are the program's |
| Where the EDF choice lives | Not measured: a design rule | The rig profile, option `edf` on an `eyelink` role. The Host PC and its disk are the rig's, not the experiment's: the same experiment runs on a rig that copies the file and on one that must not |
| The spelling of `edf` | Not measured: a canonical-form rule | `"edf": false` turns the file off; `true` is the default and is left out of the canonical form. A profile without the option keeps its bytes and hash, so no rig's hash changes for an option it does not use. `true` and no option read the same, so one spelling is written |
| The value of `edf` | Not measured: a correctness rule | A JSON `true` or `false`; anything else is refused, naming `roles.<role>.options.edf`. As `tcp`: a string `"false"` or a 0 looks like an answer but can mean either |
| The families of `edf` | Not measured: follows from the vendor libraries | `eyelink` only; refused on `pupil_neon`, `pupil_core`, `dpx`, `mouse` and `webcam`. Only libeyelink_core has a file on the device that ysp can copy (`yeye_file_open()`, `yeye_file_receive()`). A Pupil Labs recording stays on the phone or in Capture, and ysp has no call to copy it (docs/eye.md) |
| Where `edf` goes | Not measured: an API rule | `yrig_eye.edf_off`, at the struct's end; not a `yeye_desc` field. `ysp/eye.h` opens no file by itself: the program calls `yeye_file_open()`. The field is an instruction to the program, so the glue does not touch it. A negative name keeps the zero struct at the default |
| `edf` at `yrig_bind()` | Not measured: as the other options | Kept on `eyelink`; cleared at a bind to another family. As the other options of a family |
| The spelling of `commands` and `restore` | Not measured: a format rule | `"commands": ["calibration_type = HV9", ...]` and `"restore": ["sample_rate", ...]`, JSON lists of strings, in the role's `options`. One string an entry, so a command with a space or a `=` needs no escape. The canonical writer gives a list one spelling |
| The families of `commands` and `restore` | Not measured: follows `yeye_open()` | `commands` on `eyelink` and `pupil_core`; `restore` on `eyelink`. As `yeye_open()`: Neon and the webcam take no commands, and only EyeLink reads a variable. The mouse emulation takes both in `ysp/eye.h` but has no tracker to set up, so the profile refuses them |
| The checks of `commands` and `restore` | Not measured: follows `yeye_open()` | `yeye_open()`'s: at most 16 entries; a command 1 to 240 bytes with no control character; a name 1 to 63 of A-Z a-z 0-9 _. An empty list is refused. A profile that loads opens. A `\n` in an entry would split one command into two in `yeye_desc`'s line form. An empty list would write as no option, and the profile's bytes and hash would change at the next write |
| The storage of `commands` and `restore` | `yrig_profile` grows by 49,152 bytes, to 112,840 (32 roles; GCC 12, x86-64). The full `yeye_open()` limits (16 of 240 bytes, 16 of 63) would need 3,857 and 1,024 bytes a role with the NUL, 107,040 bytes more for the profile | `yrig_eye.commands[1024]` and `restore[512]`, the lists joined by `\n`, at the struct's end. `yeye_desc` takes this form, so `yrig_eye_desc()` points into the role and copies nothing. Fixed size, no allocation, as the rest of `yrig_profile`. No rig is known that needs the full limits |
| `commands` and `restore` at a bind | Not measured: a correctness rule | `yrig_bind()` to another family clears `commands`; to a family other than `eyelink` clears `restore`. An EyeLink command means nothing to Pupil Remote, and the reverse. A bind within the family (another Host PC) keeps both, as it keeps `clock` |
| The glue of `commands` and `restore` | Not measured: an API rule | `yrig_eye_desc()` sets `desc.commands` and `desc.eyelink_restore`, NULL when the role states none. Built against a `ysp/eye.h` without these fields, it refuses a role that states one. NULL, so a desc reused from another role's open does not keep that role's commands |
| The option's name and the desc field | Not measured: a naming rule | The option is `restore`, and so is `yrig_eye.restore`; the glue sets `desc.eyelink_restore`. The bindings' desc follows the eye bindings: `desc()["eyelink_restore"]`, the MEX `'desc'` field `eyelink_restore`; `role()['eye']['restore']` and `info`'s `eye.restore` keep the option's name. The option sits on an `eyelink` role, so its name needs no backend. The desc is the eye binding's open arguments, which carry the backend in the name (docs/eye.md, "Decisions") |

### Keys in the rig profile

| Option | Measured | Decision |
|---|---|---|
| The lsl rule | Not measured: a correctness rule | Decode the fields; refuse a field with a control byte or both `'` and `"`, at the load and in `yrig_bind()`. The rule of `ysp/net.h`'s inlet. A raw check of `'` let `%27%22` through, which decodes to both quotes. A key that the profile takes and the inlet refuses would fail in the session, not at the load |
| One `'` in an lsl key | Not measured: follows net.h's quoting | Taken. `ysp/net.h` puts that field in double quotes, so a stream named `o'brien` resolves; its listed key holds the `'` as it is |
| Other checks of net.h (field count, field length, one field set) | Not measured: a dependency rule | Not repeated. Not a question of what reaches the query. The inlet's open refuses them with its message. `ysp/rigfile.h` does not include `ysp/net.h` |
| Other families' keys and the lsl rule | Not measured: a correctness rule | The lsl rule applies to `lsl` only. A `'` refusal applied to every family in `yrig_bind()` while the load took it: a profile with `serial:0403:6001:it's:` loaded, and the designer's binder could not bind that key again. `ydev_port_key()` writes a `'` as it is, so a device whose serial number holds one could not be bound at all |
| `xid`, `line`, `photo`, `triggerbox`, `biosemi`, `mmbts`, `lines`, `parallel` keys | Not measured: follows from `ydev_key_match()` | `'` and `%27` taken, at the load and in `yrig_bind()`. `ysp/device.h` decodes `%XX` and compares the fields with those of a listed port (`ydev_key_match()`), case-insensitively, or opens a `port:` name as it is. The key goes into no query, shell or command line. The player writes it to the data set through `ysp/json.h`, which escapes what JSON needs. `ydev_port_key()` escapes `%`, `:`, space, control bytes and bytes above 0x7E, not `'` |
| `dpx` keys | Not measured: follows from `ysp/dpx.h` | `'` and `%27` taken. `ysp/dpx.h` compares the text after `dpx:` with the serial that `DPxGetSerialNumber()` gives. It does not decode `%XX`, so `%27` is three bytes of a serial that no device has |
| `webcam` keys | Not measured: follows from SDL's names | `'` and `%27` taken. The program compares the camera name with `SDL_GetCameraName()`, with no decoding. A vendor or a user can put a `'` in a camera name |
| `eyelink` keys | Not measured: follows `set_eyelink_address()` | Refused: a dotted IPv4 address only. `set_eyelink_address()` parses only that form. A `'` or a `%` is not an address |
| `pupil_neon`, `pupil_core` keys | Not measured: follows ysp/eye.h's clients | Refused: the host is A-Z a-z 0-9 . - _ (or an IPv6 address in brackets for `pupil_core`), the Neon serial A-Z a-z 0-9 . - _. `ysp/eye.h` writes the Neon host bare into an HTTP Host header and an RTSP URL, and looks up either host by name. `%` is not in the set, so `%27` is refused as it is |
| `mouse` keys | Not measured: no device to name | Refused: `mouse:` only. The emulation names no device |
| `lsl` keys | Not measured: a correctness rule | The lsl rule. The fields go into the XPath predicate of `ysp/net.h` |
| A raw control byte or invalid UTF-8, every family | Not measured: an observed fault | Refused at the load and in `yrig_bind()`. The reader refuses both in every string. A bind that took a control byte in a box or `dpx` key, or invalid UTF-8 in any key, wrote a profile that did not load (control byte) or did not write (invalid UTF-8). A control byte as `%XX` stays taken in a device key: `ydev_port_key()` writes one so, and the comparison is of bytes |
| `max_width_s` at a bind to `mouse` or `webcam` | Not measured: found by the fuzz check that a bound profile must load; a probe that bound a role of each family, with all its options, to every family found no other case | Cleared. `mouse` and `webcam` refuse the option: an `eyelink`, `pupil_neon` or `pupil_core` role with it, bound to either, wrote a profile that did not load |
| The check | Not measured: a maintenance rule | The load's checks, in the same order, in `yrig_bind()`; no shared table. The family checks are shared (`yrig__key_family()`, `yrig__eye_key()`, `yrig__lsl_fields_ok()`). Only the `'` refusal and the reader's string check differed |

### The sound device and the display

| Option | Measured | Decision |
|---|---|---|
| Where | Not measured: a format rule | Two top-level keys, `audio` and `monitor`, not fields of `display`. `display` holds the photodiode run, and its `onset_offset_s` is required. A rig names its display before it measures it |
| The sound device | Not measured: follows ysp/audio.h | `audio.device`: what ysp/audio.h's `desc.device` takes, an id or a part of a name that only one device has; 1 to 255 bytes. audio.h already refuses a name part that two devices share and lists their ids. A name part survives an ALSA card number that moves between boots |
| The display | Not measured: follows ysp/screen.h | `monitor`: `name`, `bounds` (`[x, y, w, h]`) or both; every part given must match, and exactly one display. SDL numbers the displays again at each start, so an id is not stable. ysp/screen.h maps a stale id back by name and bounds already; the profile keeps those two. A name alone survives a rearrangement; bounds alone tell two monitors of one model apart on one desktop or X screen. On X11 with several X screens, a match on each screen gives the one on DISPLAY's screen (screen.h's NAMING A DISPLAY) |
| Who matches | Not measured: a dependency rule | The program, through ysp/screen.h's `yscr_find_display()` and audio.h's `desc.device`. This header includes neither header, as for the eye tracker and VPixx glue's targets |
| An empty `monitor` | Not measured: a correctness rule | Refused: "needs name, bounds or both". It would match every display, which chooses none |
| Ranges | Not measured: the structs' sizes | `name` 1 to 63 bytes (`yscr_display_info.name` is 64 bytes); x and y -1,000,000 to 1,000,000, w and h 1 to 1,000,000; integers. No display is 0 pixels wide |
| Setters | Not measured: one set of checks | `yrig_set_audio()`, `yrig_set_monitor()`: the value goes through the reader, so a refusal has the load's message and changes nothing; `YRIG_ERR_ARG` for it. NULL (and "") removes. As `yrig_set_option()` |
| Storage | `yrig_profile` 113,824 bytes (GCC 12, x86-64), 344 more | `yrig_profile` grows at its end: `audio` (`device[256]`), `monitor` (`name[64]`, bounds). Fixed size, no allocation |

### Bindings

| Option | Measured | Decision |
|---|---|---|
| One distribution or two | Not measured: a packaging rule | Two: `ysp-device` and `ysp-rigfile`. `Profile.desc(role)` gives the keyword arguments of `Device` (`yrig_desc()`), so a role opens with `Device(**prof.desc(role))`; `Profile.source(device)` reads the device's `role`, `family`, `kind` and `device`. `yrig_open_device()` is `yrig_desc()`, `ydev_open()` and a prefix on the message, so nothing forces one module. With two, a script that only reads the profile (an analysis, a log line) needs no device layer, and a rig without a profile opens devices with no profile code. Each extension compiles its own copy of the device layer; `ysp.rigfile`'s copy never opens a device. `yrig_source()` gets a zeroed `ydev_device` with the four fields that `ydev_source()` reads, so the tier rule (the device's family must be the role's) is the header's own |
| The sink | Not measured: a GIL rule | A C ring per device (`queue` events, 1024 by default) behind a lock and a condition variable; the reader thread copies each event in and wakes waiters; a full ring drops the new event and counts it. The reader thread must never wait for the interpreter or take the GIL. `ysp.serial`'s async reader has the same rule |
| The test transport | Not measured: a GIL rule | `Sim`: the simulated boards of `tests/adapt/device_test.c` (line board, XID box, photodiode board, an output-only box) behind `desc.transport`, on the real clock, in the extension. A transport written in Python would run on the reader thread and take the GIL. On the real clock the sim sleeps until its next byte is due, so a read is late by the sleep's error, not by a poll period |
| The role table | Not measured: an API rule | One per process (a module static), used when `device=0`. A role keeps its index (`yin_event.device`) across a close and an open, as `ydev_roles` promises; the C table is the caller's, and in Python the caller is the process |
| Close order | Not measured: a correctness rule | `close()` of an output raises while an open `Rule` writes to it; `Rule.close()` raises while an open `Device` feeds it. A `Device` holds its `Rule`, a `Rule` its output, so the garbage collector closes them in the header's order. The MEX `clear` closes inputs with rules, then rules, then the rest. `ydev_rule_input()` on a closed output would take a freed lock. The header's contract is "close the box, then the rule, then the output" |
| Calls during `close()` | Not measured: a correctness rule | A call that takes the handle's locks counts itself; `close()` waits for those calls, then closes. After it, the state, the stats and the error stay readable. Outputs come from any thread, and `ydev_close()` frees the locks they take |
| Rig profile enums | Not measured: an API rule | A role's values that another module takes are that module's members (MEX: names): `family` a `ysp.box.Family` or a `ysp.rigfile.Family`, an eye role's `clock` a `ysp.eye.Clock`, a dpx role's `model` and `pixel_mode` `ysp.dpx`'s (`model` `None` for any), `source()`'s `kind` and `tier` `ysp.input`'s. `ysp.eye` and `ysp.dpx` are imported at the first eye or dpx role read; without them that read raises `ImportError` naming the distribution. `bind()` takes a member of either family class; `set_signal()` and `units_factor()` take `Units` and `SignalDevice`. `set_option()` keeps the file's JSON values (`"sdk"`, `"VIEWPixx"`). `Device(**prof.desc(role))`, `Tracker(**prof.desc(role))` and `Dpx(**prof.desc(role))` need no conversion: the value is the class the callee checks. A rig without an eye tracker or a VPixx device needs neither binding. `set_option()` edits the file, so it takes the file's spelling, as the file's reader checks it |
| Enums | Not measured: one spelling for each value (docs/bindings.md, "One way: enums") | Python: an argument is a member of its class (`ysp.box.Family.LINE`, `ysp.input.Kind.BOX`); a string, a bare int and a member of another class are refused with `TypeError`. A result is a member. MEX: an argument is its name (`'line'`, without case); a number is refused with `ysp_device:arg`; a result is a name, an output's flags a cell of names. There are no flat constants, no `family()`, `family_name()`, `state_name()` or `strerror()`, no `Device.family_name` or `Device.state_name`, no `stats()['state_name']`, no MEX `'family'` command and no `*_name` fields. `Device(kind=)` refuses `Kind.KEYBOARD`: leave `kind` out for the family's kind. A rule choice's `kind` is a `Kind` member. The C range 9 to 15 (no name in ysp/input.h) is `Kind.user(n)` and `'user+n'` (docs/bindings.md, "Caller-reserved ranges"). `Device.pulse` is the method only. The event fields stay plain ints. `desc.kind` 0 is the C header's "the family's kind" and also `YIN_KIND_KEYBOARD`, so the member would not mean what it says. `ErrorCode.name` and the exception's message replace `strerror()`. The events are tuples in a hot path; a member per field would cost an allocation per event |
| Integer arguments | Not measured: an observed fault (`I` and `PyLong_AsUnsignedLong` wrapped `2**32 + 5` to 5) | A bool, a float and a value out of range are refused for `device`, `baud`, `queue`, `max`, a code, a choice's `device`, `control` and `code`, `max_fires` and a `Sim` channel. A wrapped code is a wrong trigger in the recording |
| Errors | Not measured: an API rule | `Error` with `args == (message, ErrorCode member)`; `Closed` for a closed handle; `wait_running()` returns `False` on a timeout. The output calls return a code and write no message (README.md, Conventions); the code is in the exception |
| MEX versions | Not measured: as `ysp_serial` | `ysp_device` and `ysp_rigfile` have their own version numbers; the second output of `'version'` is the header's. The error id of an output call is the `ErrorCode` name (`ysp_device:timeout`). `'wait_running'` passes `Inf` as `INT64_MAX` |

### Version steps

| Option | Measured | Decision |
|---|---|---|
| Match key escapes | Not measured: a versioning rule | Minor. `ydev_port_key()` and `ydev_key_match()` are in the bindings' tables, and the key of some devices changes, so a rig profile key for such a device must be written again. A patch would let consumers take it without a check |
| Parallel keys and open reasons | Not measured: a versioning rule | Minor. The struct's layout changes, and a key that an older version opened is refused |
| The port choice | Not measured: a versioning rule | Minor. The struct's layout changes, and keys that an older version opened are refused: an ambiguous key, a second instance on one port, `serial:0000:0000::` |
| TEXT record numbers | Not measured: a versioning rule | Minor. The record's format changes, and `ydev_device` grows by `text_no` |
| A fix with no API or layout change (the clock before the look; a FAILED device's reason; a FAILED device's snapshot) | Not measured: a versioning rule | Patch. No API or layout change |
| The eye tracker and VPixx families | Not measured: a versioning rule | Minor. `yrig_role` grows (`eye`, `dpx`), a layout change |
| The mouse and the webcam | Not measured: a versioning rule | Minor. `yrig_eye` grows, a layout change; new families and a glue function |
| The tracker's file | Not measured: a versioning rule | Minor. `yrig_eye` grows, a layout change that the bindings carry |
| lsl keys with escapes | Not measured: a versioning rule | Minor. A profile with `'` in an lsl key loads, which an older reader refused; one with a decoded control byte or both quotes in a field loaded in an older reader and does not load here. `yrig_bind()` is in the bindings' tables |
| One key rule for the load and the bind | Not measured: a versioning rule | Patch. No struct or signature changes. The load takes and refuses the same keys; `yrig_bind()` takes the keys the load takes. The bindings' bind message changes |
| Connect commands and restore lists | Not measured: a versioning rule | Minor. `yrig_eye` grows, and the format takes two new options. A profile without them keeps its bytes and hash; a reader without them refuses them (an unknown key). The glue's `desc.eyelink_restore` was a patch: a code change only, no layout or format change |
| The eye adapter | Not measured: a versioning rule | Minor. A struct grows and the format takes a new adapter. A profile with no eye signal keeps its bytes and hash; a reader without the adapter refuses `"adapter": "eye"` by name |
| The sound device and the display | Not measured: a versioning rule | Minor. A struct grows and the format takes two keys. A profile without them keeps its bytes and hash; a reader without them refuses them by name |

## Measurements

### The input path on simulated boards

2026-10-08, MSVC 19.44 and MinGW-w64 gcc 16.1 on Windows 11, gcc 11.4 on
WSL2 (the i7-1360P laptop). `tests/adapt/device_test.c`'s simulated boards
on a virtual clock. "Event t minus edge" is the mapped time minus the true
host time of the simulated edge.

| Case | Result |
|---|---|
| LINE board, native USB (125 us microframe, 50 us tail), 30 ppm, counter wrapping | 10 to 30 s: +6.0 to +15.1 us; unplugged at 30 s for 3 s with a clock reset; 43 to 60 s: +5.4 to +13.6 us. States OPENING, RUNNING, LOST, RUNNING, CLOSED; one GAP of 3.03 s; 522 queries, 522 answers; fit +29.67 ppm, widest bracket 211 us |
| XID box, a press every 2 to 4 s behind a 16 ms latency timer, -50 ppm | From 10 s: -972 to +852 us; from 120 s: -972 to +481 us (an event lies anywhere in its 1 ms tick, hence the -1 ms); 2768 queries, all answered, none refused; `unc_us` 1428 |
| Photodiode frame, 1 ms USB frame, no queries | +6.0 to +100.8 us |
| Silence 3 s | LOST after 2 s, RUNNING again |
| A device that does not identify | FAILED after 1.5 s, not opened again |
| An edge stamped 60 ms ahead | Clamped to its read time, counted once |
| The reader thread on the real clock, 1.2 s | 20 events, 12 queries, CLOSED after stop |
| `tests/loopback/device_loopback.c` on a socat pty pair (WSL2) | The serial transport: identified, 120 of 120 edges, the 100 after the first second within 229 us of their stamps, 55 queries answered; socat killed: LOST in 10 ms |

On the Linux desktop (i5-14500, Debian 12, 2026-10-12),
`tests/loopback/device_loopback.c` on a pty pair from
`tests/loopback/pty_pair.py`: identify, 130 of 131 edges arrived and the
110 after the first second mapped within 20.5 us of their board stamps,
20 outputs reported, LOST 0.03 s after the hang-up.

### Outputs on a fake transport

2026-10-08, MSVC 19.44 (Release) on Windows 11 (i7-1360P), under
`psy-guard.sh time` (load 18 %, on AC).

| Case | Result |
|---|---|
| Trailing edge on the worker, fake transport, 2 ms pulses 3 to 7 ms apart, 3 runs of 300 | Width minus 2 ms: p50 +0.7 to +1.3 us, p95 +1.1 to +2.7, p99 +3.3 to +13.4, max +15.6 to +454 us. Trailing write minus its deadline: p50 0.4 to 0.7 us, p99 1.7 to 4.5 us. No pulse short. Worker TIME_CRITICAL |
| The same test 20 times on a loaded machine (other workers' builds, not under the guard) | In 2 runs one trailing edge was still pending when the next pulse came (3 to 7 ms after the last, so the worker was at least 1 ms late), and the next pulse moved it (REPLACED). The contract holds (each pulse ends, or the next one moves its end; none is short); the worker can be late |
| Cost of `ydev_out_pulse()` on the caller | p50 5.3 to 8.7 us, p99 28 to 60 us, max 5.5 ms once (the caller's thread, not elevated); the bracket of the fake write 0.3 to 0.6 us. Most of the call is the worker's wake-up (`yrt_worker_submit`) |
| `examples/device/trigger_flip.c`, simulated display, 600 triggers | 600 written; write start minus the planned vblank p50 4.3 us, p99 9.5 us, max 594 us (the screen's worker, its lock and the output lock) |
| `tests/loopback/device_loopback.c` on a socat pty pair (WSL2) | The serial transport's outputs: 20 `o` codes written, 20 reports back, the worst 718 us after its write |
| `device_out_latency --sim`, 100 pulses: DTR into a board | Measured median 577 us, p95 983 us; the model's truth median 556 us, p95 949 us; the input's own `unc_us` median 142 us |
| `device_out_latency --sim --self`, 100 pulses | Measured median 122 us, p95 187 us; truth 87 and 141 us; the board's "O" reports median 121 us |

The simulated latencies check the procedure, not a device: measured minus
truth is +21 to +46 us, inside the input's stated uncertainty (142 to
202 us).

### Host-timed pulses on a Teensy 4.0

The echo board of docs/serial.md (Teensy 4.0, `firmware/ysp_echo`
version 2, Windows' `usbser.sys`, COM3), which stamps each byte it
receives and each change of DTR and RTS. It is not a trigger box: the
edge is the board's receive time. `tests/compare/serial_pulse/device_pulse.c`
opens an output instance on a transport over a `yser_port` it owns, so it
can read the board's reports on the same port, and calls
`ydev_out_pulse()`; the instance's own worker (TIME_CRITICAL) writes the
trailing edge. `pulse_stats.py` computes the numbers. 2026-10-12, 11:43
to 11:57, Windows 11, i7-1360P, AC power, under the timing guard, in the
session of docs/serial.md's pulse results (with the load of "The DTR call
tail" on the machine). MSVC 2022 /O2. 200 pulses per cell, 50 to 150 ms
apart. Missed: 0 of 2400.

Width error (board width minus requested), microseconds:

| Family | Width | Median (p5 / p95 / p99) |
|---|---|---|
| TriggerBox (a byte; the MMBT-S at S is the same path) | 1 ms | -65 (-137 / -6 / +87) |
| | 5 ms | -47 (-149 / +18 / +60) |
| LINES, DTR | 1 ms | -29 (-55 / +65 / +664) |
| | 5 ms | -16 (-45 / +7 / +18) |
| LINES, RTS | 1 ms | -34 (-72 / +503 / +4163) |
| | 5 ms | -27 (-71 / +11 / +33) |

Onset (the board's edge minus the time before `ydev_out_pulse()`),
median (p99): byte 212 us (342), DTR 88 us (153), RTS 116 us (187). The
width rule does not touch the onset. `ydev_out_pulse()` returned in 368
to 421 us median: the call makes the leading write itself.

- The median error is -65 to -16 us, as `yser_pulse()` in ysp/serial.h
  (-57 to -4 us in the same session). The p5 to p95 spread of a byte
  pulse is 0.13 to 0.17 ms.
- The 1 ms DTR and RTS p99 (+664 and +4163 us) are the DTR call tail of
  docs/serial.md: in this session 2 to 4 % of the line calls returned
  more than 1 ms late, and a trailing write waits for the leading call's
  return plus the hold. At 5 ms the p99 is +18 and +33 us.
- Not measured: a real TriggerBox, BioSemi, MMBT-S, XID box or line board
  (`p`), whose edge is an output pin, not a receive time; the parallel
  port (none here); an FTDI or other bridge. The device-timed families
  (XID, line board, BioSemi, MMBT-S at P) do not use the rule.

### Host-timed pulses on macOS

The same board and bench on a Mac: the Teensy 4.0 echo board on
`AppleUSBACMData`, an M2 Mac mini, macOS 27.0.1, AC power, Apple clang 21
`-O2`, 2026-11-05 14:41 to 14:45 EST, the 1-minute load 1.54 and 1.33
before the two runs (Spotlight's `corespotlightd` at 39 % of a core
before the second). These are the conditions of docs/serial.md's [macOS
with the Teensy 4.0 echo board](serial.md#macos-with-the-teensy-40-echo-board),
whose script (`tests/compare/serial_macos.sh`) ran this step too. Two
runs in opposite orders, 200 pulses per cell, at 1 and 5 ms; they
differed by up to 12.5 us in a cell. The instance's worker got
`YRT_POLICY_TIME_CONSTRAINT`. Missed: 0 of 2400. Summaries:
`tests/compare/serial_pulse/results/2026-11-05-teensy40-macos-rt0101/`.

Width error, 400 pulses per cell, median (p5 / p99 / max), microseconds:

| Family | 1 ms | 5 ms |
|---|---|---|
| TriggerBox (a byte) | -20 (-81 / +1 / +5) | -23 (-86 / +13 / +25) |
| LINES, DTR | -8 (-47 / +10 / +15) | -8 (-59 / +15 / +68) |
| LINES, RTS | -9 (-74 / +12 / +16) | -10 (-80 / +12 / +19) |

Onset, median (p99): byte 91 us (202), DTR 82 us (204), RTS 84 us (245).
`ydev_out_pulse()` returned in 59 us median for a byte and 181 to 185 us
for a line: the call makes the leading write itself, and on this driver a
`write()` returns before the transfer (docs/serial.md).

- **Every p99 is under +16 us.** On Windows the p99 of the line pulses
  reached +0.66 and +4.2 ms at 1 ms. That tail was the DTR call tail of
  docs/serial.md, which came with a load on that machine; this run was
  quieter. So the difference in the tail is partly conditions, and this
  data cannot say how much is the driver.
- **The worker is why the width is right on macOS.** A width that a
  caller's own thread times on macOS is a quarter to a half of its sleep
  too long, because the kernel coalesces the timers of unprivileged
  threads ([The wait on a normal
  thread](serial.md#the-wait-on-a-normal-thread)). The instance's worker
  runs at `TIME_CONSTRAINT`, which ysp/rt.h leaves on `nanosleep()`, and
  its trailing edges are on time.
- **The byte arrives about 120 us sooner than on Windows** (91 against
  212 us median), as in docs/serial.md: `write()` returns at once and the
  bulk transfer follows. DTR and RTS arrive within 6 to 32 us of Windows
  at the median.
- Not measured: a real TriggerBox, BioSemi, MMBT-S, XID box or line board
  (`p`) and an FTDI bridge.

### Host-timed pulses on Linux

The same bench (`device_pulse.c`), the same board on Linux's `cdc_acm`,
2026-10-12 15:02 to 15:06: Debian 12, kernel 6.11 liquorix, Intel Core
i5-14500, idle desktop. The instance's worker ran SCHED_FIFO 1 under the
`rtprio` grant of 50. Two runs in opposite orders, 200 pulses per cell;
0 of 2400 missed. Summary and conditions:
`tests/compare/serial_pulse/results/2026-10-12-teensy40-linux/`.

Width error, 400 pulses per cell, microseconds, median (p5 / p95 / p99):

| Family | Width | Linux |
|---|---|---|
| TriggerBox (a byte) | 1 ms | 0.0 (-30 / +13 / +31) |
| | 5 ms | +0.1 (-26 / +22 / +39) |
| LINES, DTR | 1 ms | -1.0 (-6 / +3 / +7) |
| | 5 ms | -0.9 (-6 / +3 / +6) |
| LINES, RTS | 1 ms | -1.0 (-4 / +3 / +6) |
| | 5 ms | -0.9 (-5 / +3 / +6) |

Onset, median (p99): byte 52 us (69), DTR 25 us (34), RTS 26 us (33).
`ydev_out_pulse()` returned in 14 us median for a byte and 54 us for a
line (the call makes the leading write or line change itself).

- On Linux a byte write returns before the byte reaches the board, and a
  DTR or RTS call returns after its edge (docs/serial.md, "Results on
  Linux"). The rule times the width from the leading call's start, so
  both families come out within 1 us of the request at the median, and
  the line pulses within 7 us at p99.
- The Windows DTR and RTS call tail is not here: the longest pulse error
  was +40 us (a byte), +20 us (DTR), +8 us (RTS).
- Two machines and two drivers: the Windows numbers carried a load on the
  machine, and the Linux machine is a desktop. Compare each OS's rows
  with its own `ysp/serial.h` rows, not across.

### Response rules: the lag

`examples/device/response_lag.c` (`device_response_lag`), MSVC 19.44 /O2
(`msvc-full`, Release), Windows 11, i7-1360P, AC power, under
`psy-guard.sh time` (load 7 % before, 1 % after), 2026-10-21. No serial
device was attached, so both ends are in-process: a line-protocol box on a
fake transport, read by a `ysp/device.h` reader thread, presses every 80
to 180 ms; two in-process TriggerBoxes take the codes. The input reaches
the frame loop through `ysp/screen.h`'s input bridge (a 320 x 200 window
open for it), and the loop runs on the simulated 60 Hz display (16.667 ms
between `yscr_begin()` returns, p5 to p95). Both paths for each press.

Press stamp to write start, in microseconds:

| Path | n | min | p5 | p50 | p95 | p99 | max | mean |
|---|---|---|---|---|---|---|---|---|
| Frame loop | 600 | 54 | 1054 | 8713 | 15962 | 16588 | 16680 | 8601 |
| Rule | 600 | 1.9 | 2.7 | 5.2 | 15.4 | 19.3 | 38.7 | 7.1 |

- The frame loop's lag is the press's phase in the frame: flat from 0
  to one period. The rule beside it does not change it (a run without
  the rule: p50 8059 us, max 16659 us).
- The rule's lag is the decode, the rule's lock, the output's lock and
  the clock reads. A real box adds its USB delivery before the stamp (a
  board's own time, mapped, is earlier still) and the write itself after
  the start (about 0.4 ms over USB CDC, the code arriving about 0.2 ms
  after the start: [Host-timed pulses on a Teensy
  4.0](#host-timed-pulses-on-a-teensy-40)); both are the same on either
  path.
- The bridge's own part: the stamp to the frame's `yscr_begin()` return
  was within 15 us of the frame loop's total in every row.
- With the window's own pacing (`--pace window`; the window was in the
  background, not the foreground, and Windows ran it at about 15 Hz:
  61.5 ms between frames, p50), the frame loop's lag was p50 32.9 ms, max
  74.5 ms (300 presses), and the rule's p50 5.1 us, max 19.0 us. A
  frame loop that stalls takes the frame-loop path's codes with it; the
  rule does not wait for it.
- Not measured: a real response box or trigger output on this path, and
  a keyboard (SDL's reader is not hooked).

### The stats' copy each step

`examples/device/bench.c` (`device_bench`): a photodiode instance in
manual mode on an in-memory transport, so no system call; 200,000 calls a
row, two rounds that agree to 2 ns. Linux desktop (i5-14500), GCC 12.2
`-O2`, 2026-12-18, load average 0.34 (quiet). Each time includes the
clock pair. Rerun the program on a quiet machine before you use the
numbers.

| Measure, p50 | P-core (`taskset -c 2`) | E-core (`taskset -c 14`) |
|---|---|---|
| The clock pair | 11 ns | 18 ns |
| The whole 1120-byte `ydev_stats` copy | 27 ns | 56 ns |
| The first 192 bytes | 17 to 19 ns | 24 ns |
| A step (`ydev_poll(dev, 0)`) with no byte | 53 ns | 94 ns |
| A step with one byte | 69 ns | 129 ns |

A run on a pseudo-terminal, with other jobs on the machine (load average
5 to 7), gave a step of 244 ns (P) and 459 ns (E) with no byte, and
2.35 us and 3.6 us with one: the read's system call.

### The rig profile's costs

`examples/rigfile/bench.c`, a 3453-byte profile with 4 roles and every
field, 21 rounds, medians.

| Machine and build | `yrig_parse()`, every field checked | The JSON parse alone | `yrig_write()` | `yrig_hash()` |
|---|---|---|---|---|
| Windows 11, i7-1360P on AC, under the measurement lock (load 9 %), MSVC 19.44 /O2, 2026-10-09 | 23.3 us | 4.9 us | 7.0 us | 43 us |
| The same, MinGW-w64 gcc 16.1 -O2 | 17.7 us | 4.4 us | 6.6 us | 43 us (one number for both builds) |
| Linux desktop (i5-14500), gcc 12.2 -O2, two runs, load average 2.8 from other sessions, 2026-12-14 | 13.6 to 13.7 us | not run | 8.4 to 8.6 us | 40 to 41 us |

docs/json.md has the parser's table.

### The bounds tool on simulated boards

`rigfile_bounds --sim` on two simulated boards on a virtual clock, 25 us
clock steps, 2026-10-14, MSVC 19.44, MinGW-w64 gcc 16.1 and gcc 11.4 on
WSL2 (the i7-1360P laptop; the bytes were identical from all three).
160 runs: seeds 1 to 20, delivery tails of 50, 200, 500 and 1000 us
(`--sim-tail-us`), 6 s warm-up with 200 pulses and 2 s with 50.

- The bounds contained the truth in 160 of 160 runs.
- How much wider than the truth, below and above, median (min to max) per
  tail at 6 s: 50 us: 169 (112 to 559) and 148 (91 to 529) us, truth
  37 us wide; 200 us: 854 (99 to 2011) and 839 (51 to 2081) us; 500 us:
  1673 (159 to 3291) and 1595 (73 to 3293) us; 1000 us: 3957 (215 to
  6361) and 3921 (115 to 6197) us, truth 119 us wide. At 2 s: 50 us: 235
  and 198 us; 1000 us: 3861 and 3534 us.
- The width comes from the reference's bracket, which grows with the
  tail (largest 0.48 ms in the default run; at most 0.56, 3.4 and 6.5 ms
  at tails of 50, 500 and 1000 us: with no bracket the width is the fit's
  spread). Per change, 63 of the 40,000 reference errors lay outside that
  change's own bracket, but never outside the run's range.
- The raw range of the default run (200 pulses, 6 s warm-up): 400 of 400
  changes matched; raw -106.2 to +34.7 us against the truth -57.5 to
  +59.8 us (the reference's own error +8.2 to +68.0 us): the truth was
  outside.
- The "late by 0 to the bracket" correction, on 60 of these runs (100 us
  clock steps): truth outside in 2.

### The bindings' own costs

2026-10-25, Windows 11, i7-1360P, CPython 3.14.3, under `psy-guard.sh
time`, simulated boards ([bench.py](../bindings/python/ysp_device/bench.py)),
two runs (the ranges are the two runs):

| Measure | n per run | p50 | p95 | p99 | max |
|---|---|---|---|---|---|
| `poll()` per event, 2000 events a call | 10 calls | 0.22 to 0.26 us | 0.26 to 0.48 us | 0.26 to 0.48 us | 0.26 to 0.48 us |
| An event's `t` to `wait()` returning it (the sim's delivery delay set to about 0) | 300 | 126 to 154 us | 216 to 240 us | 0.95 to 2.0 ms | 1.9 to 2.1 ms |
| `pulse()` on a simulated TriggerBox, the call from Python | 600 | 27 us | 70 to 73 us | 294 to 404 us | 1.1 ms |

The `wait()` path is the reader's read, the map, the queue, the wake of a
thread blocked on a condition variable, and the GIL. It is a cost on top
of a real device's USB delivery, and it does not change the event's `t`,
which the reader stamped. The C call `ydev_out_pulse()` costs 5.3 to
8.7 us at p50 ([Outputs on a fake transport](#outputs-on-a-fake-transport));
the rest of `pulse()` is the Python call, the binding's lock and the GIL.
A Psychtoolbox or PsychoPy flip and the ysp_rt clock were not compared:
pair a reading of each clock before you mix their times.

## What needs the user's hardware

| Hardware | Checks | How |
|---|---|---|
| Teensy 4.x or Pico with the photodiode module | The firmware runs; identify; query widths on native USB; the fit on real USB delivery; edge minus flip onset; the bridge under a window | Steps 1 to 5 above |
| Unplugging that board during `--monitor` | LOST, reconnect by key, the gap | Pull the cable, put it back |
| The USB-serial adapter and a Teensy or Pico with `firmware/ysp_line/` | DTR as an output; write to edge for the adapter on this laptop | Wire the adapter's DTR to the board's pin 2 and the grounds together (3.3 V TTL adapter only). `device_out_latency --list`, then `device_out_latency --out lines:<adapter key> --in <board key>` |
| A Teensy, Pico or Arduino board alone | The board's outputs (`o`, `p`, `O`) and its own write-to-edge | Upload `firmware/ysp_line/`, wire pin 3 to pin 2, run `device_out_latency --out line:<board key>`. A classic Arduino (ATmega, USB-serial chip) works too, but its USB bridge adds its own latency |
| A trigger box at a flip | The trigger channel with a real output | `device_trigger_flip --out lines:<adapter key>` (simulated display; a windowed program sets only `sd.backend`) |
| A line board's button (or a Cedrus box) and a trigger output | The response rule on real USB: press to code at the output, against the frame loop's path | Wire the output to a second line board, give the box `desc.rule` as in [send a code at the response](#how-to-send-a-code-at-the-response); compare each RULE record's write start, and the second board's edge, with the press's stamp |
| A trigger box during a trial | Stimulus, response and end codes from the rig profile's role, at the box and in the EEG recording | `rigfile_profile --bind trig <family> <key>`, then `trial_eeg_triggers`; compare each code's time in the recording with the row's write offsets |
| A line board on a scanner's TTL output | Pulses as SYNC events through the role `scanner`, the anchor, each onset's volume | `rigfile_profile --bind scanner line <board key>`, then `trial_scanner_sync --sync board --tr <TR>` during a scan, or with a pulse generator on pin 2 |
| A Cedrus box (XID) | The decoder on real bytes, `_c1` and `_d` answers, the 1 ms byte gap, brackets behind the FTDI latency timer | `photodiode_check --family xid --key serial:0403:6001:<serial>: --monitor 30`, pressing buttons |
| The LabStreamer | An independent reference for the same flips | `net_labstreamer_flip` (docs/net.md, "LabStreamer hand test") |
| Two Teensy or Pico boards with `firmware/ysp_line/` (one with the photodiode module) | An input's bounds on real USB delivery; the reference's bracket widths | [Measure an input's bounds](#how-to-measure-an-inputs-bounds): the reference's pin 3 to the photodiode board's pin 2, `rigfile_bounds --role photo --ref <reference key>`. Compare `raw_lo_s` and `raw_hi_s` with lo and hi: the gap is the reference's bracket (`ref_bracket_max_s`), which only real USB delivery sizes; `extra` above 0 is a wire or contact fault |
| A Cedrus box with an external input, or a relay on a button | The XID FIT map behind the FTDI latency timer | The same, with the box's role: `rigfile_bounds --role resp --ref <reference key>`. The box's 1 ms tick puts up to 1 ms in the range |
| The photodiode board on the display | The display's onset offset into the profile | [Set the display's onset offset](#how-to-set-the-displays-onset-offset-from-a-photodiode-run): `photodiode_check --key <key> --csv run.csv`, then `rigfile_onset run.csv --store`; once for each presentation path the experiments use |

## Not done

- The port choice ran on Linux only, against pseudo-terminals. The
  Windows branches (the held list's SRWLOCK, COM names compared without
  case) did not build here. macOS gives no USB identity in the listing
  (`ysp/serial.h` lists names only), so a `serial:` key matches no macOS
  port and `port:` is the only key there; IOKit identity is not done.
  Root on Linux passes `TIOCEXCL`, so another process can open a held
  port; the held list covers instances of one implementation copy only.
- Match key escapes: no device with a special byte in its serial number
  was on hand; the checks use port fields that the test fills.
- The `ysp/screen.h` match key for keyboard-mode boxes; HID, network and
  vendor transports; EyeLink markers. LSL markers are `ysp/net.h`'s
  (`ynet_out_mark()`); `ydev_out_mark()` text goes to the log only.
- The parallel transport (`ydev_parallel_transport()`): compiled with
  MSVC, MinGW and gcc, never run on a port (no LPT port here;
  devices_spec 16, decision 12). Its key checks ran on Linux only; the
  Windows branch (a base taken, a path refused) did not build here, and
  only the base parser was built with `-D_WIN32`, as C99 and C++17.
- ysp/parallel.h also refuses the other platform's form: `ypar_open()`
  fails on `desc.base_addr` with ppdev (Linux) and on `desc.device` with
  InpOut (Windows), so `ysp.parallel.Port(base_addr=)` without
  `backend=DIRECT` raises. This layer's own check fails earlier: at
  `ydev_open()`, not when the port opens after the wait.
- The rig profile's eye tracker and VPixx roles: no device run, and no
  loopback tool for their `latency` and `bounds`. The player opens them
  (docs/player.md, "How-to: use an eye tracker or a VPixx device"), run
  only against the fakes.
- The rig profile: `rigfile_bounds` and `rigfile_onset` ran on simulated
  boards and a generated CSV only. Not built: bounds of an `lsl` role (the
  LabStreamer), the line-in as the bounds' reference, and one onset offset
  per display on a rig with two (`display` is one object).
- `firmware/ysp_line/` with its outputs (`o`, `p`, `O`) compiles with
  arduino-cli 1.5.1 for `teensy41`, `teensy40` and `rpipico`, and in
  analog mode with three outputs for `teensy41` and `rpipico`. It has not
  run on a board.
- Every vendor output: no TriggerBox, BioSemi, MMBT-S, c-pod or
  StimTracker was attached; their bytes come from documentation and
  open-source code (docs/box.md).
- A vendor device on this layer; inputs from a real board. The only
  timing numbers on a device are the host-timed outputs into the Teensy
  4.0 echo board, on Windows ([Host-timed pulses on a Teensy
  4.0](#host-timed-pulses-on-a-teensy-40)), on macOS ([Host-timed pulses
  on macOS](#host-timed-pulses-on-macos)) and on Linux ([Host-timed
  pulses on Linux](#host-timed-pulses-on-linux)).
- The bindings: no device on them has run on hardware. `list_ports()`
  listed no port on the development machine.
