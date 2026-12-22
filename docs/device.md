# ysp/device.h

Status: v0.9.3, 2026-12-21 (a FAILED device's snapshot has the reader's whole stats, see "A FAILED device's snapshot (v0.9.3)"); v0.9.2, 2026-12-21 (a wait that ends after FAILED gives the reader's reason); v0.9.1, 2026-12-21 (the waits read the clock before they look); v0.9.0, 2026-12-20 (each TEXT record has its text's number and its index in the text); v0.8.0, 2026-12-18 (a key must match exactly one listed port; the first device that runs is pinned; ports open exclusive; `port:<name>` keys for ports without USB identity); v0.7.0, 2026-12-18 (a parallel key of the other platform's form is refused; the wait's timeout message gives the open's reason); v0.6.1, 2026-12-16 (documentation only: the instance is about 61 KB with ysp/rt.h 0.12.0's fit; a BRACKET clock fit now uses the bracket's start, docs/rt.md, "Quantized replies"); v0.6.0, 2026-12-16 (match key escapes); v0.5.0, 2026-10-21 (response rules); v0.3.0, 2026-10-10 (v0.2.0, 2026-10-08, for the outputs); the rig profile, `ysp/rigfile.h` v0.2.0,
2026-10-09 (v0.2.0 adds roles bound to LSL streams, docs/net.md; v0.3.0,
2026-10-10, opens the device with `yrig_open_device()`; v0.4.0, 2026-10-13,
adds the photodiode run behind the display's onset offset and the input
bounds file, with the tools `rigfile_bounds` and `rigfile_onset`; v0.5.0,
2026-10-21, adds the viewing geometry, `view`; v0.10.0, 2026-12-16, checks
an lsl key by `ysp/net.h` 0.4.0's escape rule). The headers' manuals are the reference (OUTPUTS, AT THE FLIP
and ROLES of `ysp/device.h`; THE FILE, CHECKS AT LOAD and BINDING of
`ysp/rigfile.h`). This page records the decisions the plan
(`docs/devices_spec.md`, steps 2 and 3 of section 14.2, and 11.2) left
open, the results, and what needs the user's hardware.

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
| `port:<name>` | The OS's port name, compared exactly (`port:COM5`, `port:/dev/ttyACM0`). `ydev_port_key()` writes it for a port without a USB vid and pid (v0.8.0) |
| `parallel:` | The parallel port transport: the only port the system lists (ysp/parallel.h v0.6.0). With no port or more than one, the open fails, and `ydev_wait_running()` gives ysp/parallel.h's reason, which names each port found |
| `parallel:/dev/parport<N>` | Linux only: a ppdev device, an absolute path. A PCIe card is often `/dev/parport1` (`ls /dev/parport*`) |
| `parallel:0x<BASE>` | Windows only: an I/O base, 1 to 4 hex digits, 0x1 to 0xFFFC (Device Manager, the port's Resources) |

| Rule (v0.6.0) | Detail |
|---|---|
| Escapes | `%` and two hex digits is one byte. `ydev_port_key()` escapes `%`, a space, control bytes and bytes above 0x7E in every field, and `:` in vid, pid and serial. It writes upper-case hex |
| The location | The last field. It runs to the end of the key, so a `:` in it stays as it is |
| Decoding | `ydev_key_match()` decodes both keys before it compares. Hex digits can be upper or lower case. A `%` without two hex digits is itself |
| Empty fields | An empty or missing field in the pattern matches every value |
| Case | Fields compare ASCII case-insensitively. Bytes above 0x7E compare exactly |
| A location without `:` | Matches the key's location up to its first `:`: the port, each interface on it |
| A location with `:` | Matches the whole location: one interface |
| Length | `ydev_port_key()` writes at most `YDEV_PORT_KEY_MAX - 1` (300) characters. It refuses a key that does not fit its buffer: it returns -1 and writes an empty string. A `desc.key` and a rig profile's key hold at most `YDEV_KEY_MAX - 1` (159) |
| Unchanged keys | A key without the escaped bytes is the same as in v0.5.2. This includes every Linux key with a `:` in its location |
| Keys from older profiles | A key that was written before the escapes (`ysp/device.h` 0.6.0) for a device that has the escaped bytes can match no device. Write it again from the device listing |

| Rule (v0.8.0) | Detail |
|---|---|
| One port | A `serial:` key must match exactly one listed port. A key that matches two or more opens none: the reason lists each one's full key and name. A key with empty fields that matches one port opens it |
| The pin | The first open that reaches RUNNING pins the instance (`ydev_stats.pin`). Later opens take only a port that matches the key and the pin. The pin is `serial:<vid>:<pid>:<serial>:` when that serial number names one listed port, else the port's full key |
| A board without a serial number | Its pin holds the location. If it moves to another USB socket in mid-session, it does not reconnect until you close and open the instance |
| One serial number on many boards | The pin assumes that serial numbers are unique. Some boards ship one constant serial number (a CP210x's default `0001`). Such a board swapped in after a loss matches the pin and is taken without a message. With two of them listed, the open is refused: unplug the others, or close and open the instance |
| Another board | A port that matches the key but not the pin is not opened. The reason names it. Close and open the instance to take it |
| One instance a port | The port opens exclusive (`yser_desc.exclusive`). A second instance in the process whose key gives a held port is refused: "`<port>` is held by role `<role>` in this process". When the OS refuses the open because another program holds the port, the reason adds "the port is held by another program (a serial monitor, an uploader) or handle: close it" |
| No USB identity | A port without a vid and pid has the key `port:<name>`. Before v0.8.0 each such port had `serial:0000:0000::` |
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
`"parallel:0xD010"`. `ydev_open()` refuses the other platform's form
(v0.7.0). `ydev_stats.found` gives the port that opened: the key's path or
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
4. The player (0.20.0) gives the profile's offset to the screen and
   writes it to `session.json` (docs/player.md, "The display's onset
   offset"). In your own program, give the profile's
   `display.onset_offset_ns` to `yscr_desc.onset_offset_ns`.
   `rigfile_profile` shows the run with its check; a changed or missing
   file, or an offset edited by hand, gives a note.

## How-to: set the rig's viewing geometry

Sizes in degrees of visual angle need the distance from the eye to the
screen and the size of a pixel on it. The rig profile keeps them in
`view` (ysp/rigfile.h v0.5.0, VIEWING GEOMETRY).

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
rig profile keeps the names in `audio` and `monitor` (ysp/rigfile.h
v0.13.0, OUTPUTS).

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
`Profile.set_audio()` and `Profile.set_monitor()` do the same
(`ysp.rigfile` 0.13.0.0); in MATLAB and Octave, `ysp_rigfile('set_audio',
p, device)` and `ysp_rigfile('set_monitor', p, name, [x y w h])` (MEX
3.2.0). A PsychoPy or Psychtoolbox program opens the display with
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
which scale. The rig profile keeps this in `signals` (ysp/rigfile.h
v0.6.0, SIGNALS). The first adapter is a raw mouse: its counts, times a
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
with bounds and `late_s` (ysp.rigfile 0.6.0.1).

The player (0.13.0) reads `signals`: docs/player.md, "How-to: run a
version 2 definition with signal roles on a rig".

## How-to: read an eye tracker's gaze into a gaze role

A version 2 definition with a role of type `gaze` (experiment_format.md
3.5, signal_spec.md 15.5) reads an eye tracker. The tracker is a role of
the profile's `roles` (the previous how-tos); the eye adapter (ysp/rigfile.h
v0.12.0) says which tracker role and which eye feed the gaze role.

1. Bind the tracker:
   `rigfile_profile --bind tracker eyelink eyelink:100.1.1.1`, or
   `--bind tracker mouse mouse:` for ysp/eye.h's mouse emulation.
2. Choose the units. `display_px` is for EyeLink, the mouse emulation
   and the webcam: the program sets the tracker's screen coordinates to
   the display's mode, so its gaze is in display pixels (the player 0.19.0
   does not open a webcam role yet). Pupil Neon and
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
late_s=0.006)` does the same (ysp.rigfile 0.12.0.0).

The player (0.19.0) reads it: docs/player.md, "Gaze roles on a rig".

## How-to: open a role's device from the profile

```c
#define YSP_RIGFILE_IMPLEMENTATION
#include "ysp/rigfile.h"

static yrig_profile prof;            /* about 50 KB */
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

`ysp/rigfile.h` v0.7.0 keeps an eye tracker (`ysp/eye.h`) and a VPixx
device (`ysp/dpx.h`) as roles, beside the serial boxes. v0.8.0 adds
`ysp/eye.h`'s mouse emulation and its webcam tracker. The profile has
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
   field (exit 1). `edf false` (v0.9.0) tells the program not to open
   the tracker's EDF file; without it, the player opens one and copies it
   into the data set (docs/player.md, "The tracker's file").
   `commands` (v0.11.0, `eyelink` and `pupil_core`) are the settings that
   the tracker needs for the whole session. `ysp/eye.h` sends them at
   every connect, a reconnect too (docs/eye.md, "Connect commands").
   `restore` (v0.11.0, `eyelink`) names the variables that `ysp/eye.h`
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
| `eyelink` | `eyelink:<IPv4>` | `clock` (`bracket` or `sdk`), `max_width_s`, `edf` (`true` or `false`; `true` is the default and is not written), `commands` and `restore` (v0.11.0: lists of strings) | `yeye_desc` `backend`, `address`, `role`, `clock`, `max_width_ns`, `commands`, `eyelink_restore`. `edf` is not a desc field: the program reads `r->eye.edf_off` |
| `pupil_neon` | `pupil_neon:<host>:<port>[/<serial>]` | `max_width_s`, `tcp` | `backend`, `address`, `port`, `role`, `max_width_ns`, `neon_tcp`, `serial` |
| `pupil_core` | `pupil_core:<host>:<port>` | `max_width_s`, `commands` (v0.11.0) | `backend`, `address`, `port`, `role`, `max_width_ns`, `commands` |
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

## Decisions

| Option | Decision | Why |
|---|---|---|
| The transport | `ysp/serial.h` is required and is the default; `desc.transport` replaces it | Every family of step 2 is serial. A header that must also work without serial would need a second build variant for no device yet. A test, a replay or a later HID or network transport passes its own functions |
| Threads | One reader thread per instance (devices_spec 4.8); `desc.manual` and `ydev_poll()` for no thread | Blocking reads are the simplest correct model, and a hung driver hangs only its own instance. Manual mode is also how the test runs the layer on a virtual clock (`desc.now`) |
| The reader's policy | On POSIX the reader starts SCHED_OTHER and elevates itself unless `desc.no_elevate` | Made with default attributes it inherits its creator's policy: a `no_elevate` reader opened by an elevated frame thread ran SCHED_FIFO. On a kernel without RT throttling inherited FIFO threads froze a machine ([rt.md](rt.md#inherited-policy)) |
| The fit | BRACKET mode for every family: frames the device sends on its own are pairs of width 0, answers to timer queries have the round trip as width | BRACKET is LATE plus a width bound, so both kinds of pair go into one fit |
| Timer queries | Every 100 ms; LINE `q <seq>`, XID `_e5`; none for the photodiode frame | The fit needs pairs between a box's rare presses (docs/rt.md) |
| Bracket bound | 1.3 ms for LINE (native USB); 20 ms for XID | An XID answer waits in the FTDI chip's latency timer, 16 ms by default; a 1.3 ms bound would refuse every answer. The lower envelope of the bracket ends still finds the least late ones |
| XID's 1 ms between bytes | Kept, as pyxid2 does; the bracket starts before the last byte | The box answers after the last byte, so the gap is not in the bracket |
| Identify | XID `_c1` must answer `_xid0` (another mode is switched with `c10`, logged), then `_d2`, `_d3`, `_d4`; LINE `i` must answer an `I` line; asked three times, 500 ms each | A wrong device at the key fails before the session (FAILED, not retried). Three tries cover a board that resets when its port opens |
| Silence | LOST after 2 s with no byte | Some USB-serial drivers never fail a read after an unplug (docs/serial.md). Syncs and query answers keep a live device talking |
| Reconnect | Every 1 s by key; each open starts a new fit; a GAP record gives the last byte before and the time it ran again | A device's clock can reset on power-up |
| `unc_us` | The device's tick plus the widest bracket the map rests on; without brackets, the fit's spread | The spread of XID answers (15.5 ms behind the latency timer) is not the map's error (about 1 ms). Rejected: the spread as `unc_us`, which gave 16 ms per event |
| A map past the read time | Clamped to the read time and counted (`clamped`) | An event cannot happen after it arrived; such a map is fit error or a board bug |
| Kind | 0 = the family's: BOX for XID and LINE, SYNC for the photodiode frame | `desc.kind` 0 would otherwise be KEYBOARD, which no box is |
| The bridge | The caller's sink; the example uses `yscr_push_input()` | `ysp/screen.h` stays out of this header; a logger or a test is another sink |
| Source tier | UNKNOWN | No loopback has checked any device on this layer (devices_spec 12) |
| The first output | `ydev_wait_running()` before it; an output while OPENING returns `YDEV_ERR_STATE` | An output right after the open, while the device was OPENING, lost the first EEG trigger of a session with an unchecked code ([Open, close and the wait](#open-close-and-the-wait-for-running-v030)) |
| Key and role storage | Copied into the handle (`YDEV_KEY_MAX` 160, `YDEV_ROLE_MAX` 32); longer fails the open | The reader reads the key again at every reconnect; a key in the caller's stack buffer would be gone by then |
| A host-timed width: from the leading write's return, or its start | From its start, at least `desc.min_hold_ns` (0.25 ms; none on the parallel port) after its return, by `yser_pulse_off_at_ns()` | Over USB the code arrives during the write (Teensy 4.0, `usbser.sys`: a byte write 423 us median, its byte at 179 us). From the return the median error was +0.35 to +0.40 ms; from the start, -65 to -16 us median on Windows and -1.0 to +0.1 us on Linux `cdc_acm`, 0 of 2400 missed on each ([Host-timed width](#host-timed-width-v031), [Teensy 4.0](#host-timed-pulses-on-a-teensy-40-v031), [Linux](#host-timed-pulses-on-linux-v052)) |
| A time near `INT64_MAX` (a wait, `retry_ns`, `probe_ns`, a width) | Saturate at `INT64_MAX`: "forever", "never"; XID's width capped at 4294967 ms before it is rounded | The plain sums overflowed: the wait timed out at once, a reopen or a query came at every poll, a pulse's 0 came at once ([Times without end](#times-without-end-v051)) |
| A response's code: from the frame loop, a callback, or a rule on the reader thread | A rule (data, checked at open), written on the reader thread, not handed to a worker | Measured with `response_lag.c`: in-process devices, Windows 11, i7-1360P. Press to write start through the frame loop at 60 Hz: p50 8.7 ms, max 16.7 ms. Through the rule: p50 5.2 us, max 38.7 us. A worker would add its wake, most of `ydev_out_pulse()`'s 5.3 to 8.7 us p50. Atomics would save about 100 ns beside a 0.4 ms USB write ([Response rules](#response-rules-v050), [the lag](#response-rules-the-lag-v050)) |
| Match key escapes | Percent-encoding of `%`, `:` (not in the location), a space, control bytes and bytes above 0x7E; compared decoded; a location with `:` names one interface | A serial number with `:` split into the wrong fields; a Linux key matched every interface of its port, so an FT2232's two ports could not be told apart. A location escape would change every Linux key on disk ([Match key escapes](#match-key-escapes-v060)) |
| A parallel key of the other platform's form, or a relative Linux path | Refused at `ydev_open()`, with the form to give | ppdev dropped a base and opened `/dev/parport0`; InpOut dropped a path and wrote to 0x378; a relative name opened in the working folder and failed only when the wait timed out ([Parallel keys and open reasons](#parallel-keys-and-open-reasons-v070)) |
| A key that matches two or more ports | Refused, with each port's key; the first RUNNING pins the device; ports open exclusive | The first in name order opened, so the OS's numbering chose the board, and a replug could attach the role to another board ([Which port](#which-port-v080)) |
| The stats' copy each step: the whole `ydev_stats` (1120 bytes), or its first 192 bytes | The whole | `examples/device/bench.c`: the part would save 8 to 10 ns a step on a P-core and 32 ns on an E-core; a step comes with each read ([Which port](#which-port-v080)) |
| TEXT records: one each, cut; or continued, numbered | Continued in records of one word, each with the text's number and index (2 bytes of text a record) | One record cut a key to 34 characters, which named another device. Without the numbers a reader could not tell a text with a ring-refused record from a whole one ([Text numbers](#text-numbers-v090)) |
| Waits, identify's reads and silence: the clock after the look, or before | Before; the wait can end one look past its deadline (manual mode: an open with identify, about 1.5 s) | A caller or reader stalled after the look gave TIMEOUT for a device that ran, failed identify after three stalls, or called a sending device LOST ([The clock before the look](#the-clock-before-the-look-v091)) |
| A FAILED device: message, state and stats | Written in one hold of the lock; a wait's message goes by the published state; no second reason field | A wait between the reader's message and its state wrote TIMEOUT over the reason (the Python binding's 50 ms slices showed it); a second 640-byte field would change the layout for no gain ([A FAILED device's reason](#a-failed-devices-reason-v092), [snapshot](#a-failed-devices-snapshot-v093)) |

### Outputs (v0.2.0)

| Question | Decision | Why |
|---|---|---|
| Who ends a pulse | The device when it can: XID (`mp` then `mh`), line boards (`p <code> <us>`); BioSemi and the MMBT-S at switch P end every code after 8 ms by themselves. Otherwise the instance's own ysp/rt.h worker writes 0 at the deadline | A device-timed pulse is one write and has no host jitter on its end. The fixed-width boxes cannot give another width, so a request for one is refused (`YDEV_ERR_ARG`), and so is a `desc.pulse_ns` other than 8 ms at start: the binding fails before the session, not in the data |
| `yser_pulse_async()`, `ypar_pulse_async()` | Not used | They give no time for the trailing write, so the TRAILING record could not have its times, and they know no modem lines and no custom transport. The worker here is the same ysp/rt.h worker with the same rules: one pending edge, a set cancels it, a stop flushes it |
| The deadline | The start of the leading write plus the width, at least `desc.min_hold_ns` after its end ([Host-timed width](#host-timed-width-v031)) | The end of the leading write plus the width was rejected: over USB the code arrives during that write |
| XID writes | Output commands in one write; queries still 1 ms per byte | Cedrus's command page: "XID 2 devices ... eliminates the need for an inter-byte delay". Per byte, `mp` and `mh` would delay the edge by 9 ms. Queries keep pyxid2's gap until a box shows it is not needed |
| XID width | `mp` is sent only when the width changes; unknown after each open | The box keeps its width, so a set after a pulse must send `mp 0` first (Cedrus: with 0, `mh` holds) |
| Writes and queries | One output lock serializes them | Two writers on one byte stream: an `_e5` between `mh` and its bytes would corrupt both. The cost: an output on an XID instance with queries can wait up to 2 ms (`desc.probe_ns < 0` turns queries off) |
| At the open | DTR and RTS opened low; a 0 to the TriggerBox, the MMBT-S at switch S, the parallel port and the lines | `yser_open()` raises DTR and RTS by default; a box that holds a byte can hold the last session's code |
| At the stop | The pending edge at once (FLUSHED), then 0 if a code is held, then the close bytes, then close | A latching box must never be left holding a trigger code (as serial.h's close) |
| Output-only families | No identify, no queries, no silence timeout; a transport may have no `read` | A TriggerBox, BioSemi or MMBT-S says nothing; silence is not a loss. The TriggerBox's input byte (its input lines changed) is counted as garbage, not decoded |
| `ydev_out_mark()` | The code as `desc.pulse_ns` says, then the text in TEXT records ("mark ...", 34 characters each) | No family of this step takes text; EyeLink and LSL markers come with their headers. The text is in the log either way |
| Failed calls | A record too, with FAILED | The log must show a trigger that was not sent |
| The trigger channel | `ydev_trigger_fn` and `ydev_trigger_channel()` are static inline functions defined when `ysp/screen.h` came first; a FLUSHED call (the screen's close) writes nothing | `ysp/screen.h` stays out of this header's dependencies. The screen's manual says a callback should not pulse at the close |
| Roles | `ydev_roles`, a table of 32 names the caller owns; `desc.roles` with `desc.device` 0 gives the index | The index is `yin_event.device` and the records' `aux`, so the data file joins by role. A role keeps its index across a restart. No global state |
| MMBT-S switch | `desc.latched` says S; the default is P | The switch cannot be read (the open-source driver's notes) |

### The rig profile (`ysp/rigfile.h` v0.1.0, 2026-10-09)

| Question | Decision | Why |
|---|---|---|
| Where the code lives | `ysp/rigfile.h`, prefix `yrig_`, on `ysp/device.h` and `ysp/json.h` | The profile is the rig's, not only its devices' (the display's onset offset and calibration are in it); it is files, hashes and a parser, which the device layer's run-time path does not need; a format change does not change `ysp/device.h`'s version. Binding fills a `ydev_desc` and families are `ysp/box.h`'s names, so it includes the device layer (one direction) |
| The parser | `ysp/json.h`, the repository's one strict reader (docs/json.md) | The pack tool had a strict reader; one reader for both means one set of edge cases |
| Canonical form | `ysp/json.h`'s YJS_WRITE_PRETTY and a final LF; seconds as the exact decimal of the nanoseconds; defaults left out | The hash then depends on the values only. The pack manifest has the same form |
| Unknown keys | Refused at every level, with the field path, line and column | A misspelled `ftdi_latency_s` would otherwise be a silent default |
| A loopback file's name | `loopback/<sha256>.txt`; the profile keeps the hash only | A name and a hash that could disagree are one more check that can fail |
| The checks | MISSING, CHANGED, and DIFFERS (an output latency file whose summary is not the profile's) | A hand-edited median with a genuine file is as wrong as a changed file |
| A failed check | Not a load error: a note, and tier UNKNOWN for the role | The rig can still run, with the tier it can prove, and the log says why |
| The tier | `yrig_source()`: tier 1 only for an input family with a device clock whose `bounds` file checks | ysp/input.h's tier 1 is a device clock mapped by a fit that a loopback checked. No output has a tier |
| A new binding | Drops the role's latency and bounds | They were measured on the device the role had before |
| Writing | `yrig_save()` reads its own bytes back before it writes, sets `written`, makes the folder (0700 on POSIX), writes a temporary file and renames it | A profile that would not load is never written; a reader never sees half a file |
| The folder | `yrt_user_dir(YRT_DIR_CONFIG, "rig")` only; refused means `YRIG_ERR_FOLDER`, no other folder | A folder another user can write may hold a planted profile (POSIX; on Windows `yrt_user_dir` reads no ACL) |
| Limits | 1 MiB of text, 32 roles (`ydev_roles`), 16 buttons, nesting 8 | A profile is a few KB; bounds keep a hostile file cheap |
| LSL streams (v0.2.0) | Family `lsl` (`YRIG_FAMILY_LSL`, 64: no `ysp/box.h` number), key `lsl:<name>:<type>:<source_id>:<hostname>` without a quote (v0.10.0: with `%XX` decoded, no field with a control byte or both quotes); no `baud`, `ftdi_latency_s`, `latched` or `pulse_s`; `yrig_desc()` and `yrig_start()` (v0.3.0: `yrig_open_device()`) refuse it and name `ysp/net.h`; `yrig_source_role()` gives the tier rule by role name, and counts `lsl` as a device clock | A rig profile names a stream as it names a port. The file format does not change, so v0.1.0 profiles load unchanged. `ysp/rigfile.h` does not include `ysp/net.h`: the player passes the role's key to the inlet |
| Opening a role's device (v0.3.0) | `bool yrig_open_device(dev, p, role, base)`, the message in `ydev_error(dev)`; it was `yrig_start(..., err, cap)` | It opens a ysp/device.h handle, so its message belongs where every open's message is (README.md, Conventions). A role the profile refuses (missing, unbound, lsl) writes its message there before the open, so the caller reads one place. `yrig_init()` stays an init; `yrig_load*()` and `yrig_save*()` stay load and save with a caller buffer: they fill a plain struct from a file |

The rig profile v0.3.0 was checked on 2026-10-10 (Windows 11, MSVC 19.44
/W4 /WX, MinGW-w64 gcc 16.1 -Werror): `tests/adapt/rigfile_test.c` with new
checks (the messages of a refused role and of a refused open in
`ydev_error()`, a close after each, the device's copies of role and key
outliving the profile); `tests/compile/rigfile.c` names every entry point by
type. Its mutation list's anchors all match; mutant `rig-29` (a refused
role's message not in `ydev_error()`) is new and was caught.

### A held profile (`ysp/rigfile.h` v0.5.1, 2026-10-27)

Under MSVC `ctest -j 4` on 2026-10-27, `test_rigfile` saw
`yrig_save_file()` return `YRIG_ERR_IO` (-2) and then crashed; a rerun
passed. Two faults:

- **The save.** `yrig__write_file()` renamed the temporary file over the
  profile with one `MoveFileExW()`. 4 copies of the test at a time, each in
  its own folder, 300 runs each (the header before the fix): 10 of 1200
  runs (MSVC build) had a save fail. With the error number printed: 9 of
  1200 (MSVC) and 20 of 1200 (MinGW-w64) runs saw `ERROR_ACCESS_DENIED`
  (5) from `MoveFileExW()`, and no other failure. Another program had one
  of the two files open without `FILE_SHARE_DELETE`; the test shares the
  folder with nobody, so the holder is outside it (a scanner or an
  indexer; not identified). A file opened by Python's `open()` (which does
  not share delete) gave the same failure at once.
- **The crash.** The test's. A failed save in an empty folder, then a
  load that found no file, left `g_q` zeroed, and the next
  `yrig_find(&g_q, "trig")->` read through NULL. The header failed
  cleanly.

| Question | Decision | Why |
|---|---|---|
| The rename | 5 tries, 10 ms apart, on `ERROR_ACCESS_DENIED`, `ERROR_SHARING_VIOLATION` and `ERROR_LOCK_VIOLATION`; then `YRIG_ERR_IO`, the old file kept and the temporary file removed | ysp/dataset.h does this for `session.json`. With the fix, the same stress (4 at a time, 300 runs each) gave no failure in 1200 runs (MSVC build; a MinGW-w64 build and its ctest -j 4 ran beside part of it) |
| The message | The step that failed and the OS error: `<path>: cannot replace it (Windows error 5; another program has it open?); the old file stays` | "cannot write it" did not say which of three steps failed |
| Opening files | `_wfsopen()`: a read denies no one, a write denies other writers, as ysp/dataset.h | MSVC builds used `_wfopen_s()`, which denies every other open: a load failed while another program, or a second rig program, had the profile open. MinGW builds used `_wfopen()`, which shares |
| The test | `ROLE(p, name)` for every role a check reads: a missing role is a failure, and the check reads a zeroed scratch role | A failed save must not take the rest of the test with it |

Checked on 2026-10-27: `tests/adapt/rigfile_test.c` holds `held.json`
without `FILE_SHARE_DELETE` through a save (`YRIG_ERR_IO` after at least
35 ms, the message, the old bytes kept, no `.tmp` left; a load meanwhile
reads it), and holds it again with a thread that lets go once the save's
temporary file exists (the save succeeds). Its first version slept between looks and let go after the tries had ended in 5 of 1200 stress runs; it now spins at TIME_CRITICAL, and the save starts once it runs. 572 checks on MSVC and
MinGW-w64, 559 on WSL2 gcc 11.4 (also with ASan and UBSan), where a POSIX
rename replaces an open file and the held-file case does not run. Mutants
`rig-46` to `rig-51`: 6 of 6 killed.

### F_FULLFSYNC on macOS (`ysp/rigfile.h` v0.5.2, 2026-11-04)

A save writes `<name>.json.tmp`, syncs it and renames it over the profile.
On macOS `fsync()` hands the file to the drive and returns, and the drive
may hold it in its write cache (Apple's `fsync(2)` manual page): a power
cut after the rename can then leave a profile of zeros that does not load.

| Question | Decision | Why |
|---|---|---|
| The call on macOS | `fcntl(F_FULLFSYNC)` on the temporary file | It also asks the drive to flush its cache |
| A volume that refuses it | `fsync()` | A network or FAT volume may not support it (SQLite does the same). ysp/dataset.h 0.2.1 and ysp/trials.h 0.6.1 do the same |
| The folder after the rename | Synced on POSIX (`F_FULLFSYNC`, then `fsync()`, on macOS), as ysp/dataset.h does; a failure there does not fail the save | Without it a power cut after `yrig_save()` returned can bring the old profile back. A file system that cannot sync a folder (`EINVAL`) has nothing to sync |
| A test's way in | `YRIG__FULLFSYNC(fd)` | The test counts the calls and makes the volume refuse |

Checked on 2026-11-04, an Apple M2 Mac mini (macOS 27.0.1, Apple clang
21, APFS): `tests/adapt/rigfile_test.c` passes, 566 checks, Release and
under ASan and UBSan. A save calls `F_FULLFSYNC` once on the file and
once on the folder; with a volume that refuses it the save succeeds
through `fsync()` and the profile loads. Mutants `rig-52` to `rig-54` in
`tests/mutate/rigfile.toml`: 3 of 3 killed (they run on macOS only). No
power cut was made.

### The rig profile tools (`ysp/rigfile.h` v0.4.0, 2026-10-13)

devices_spec 11.2 names the fields (`bounds` per input, the display's
`onset_offset_s`) and 12 the loopbacks; it does not say what a tool reads,
which statistic it stores, or what the reference is. These are the choices.

| Question | Decision | Why |
|---|---|---|
| The bounds' reference | A second line board (`firmware/ysp_line/`): its output pin drives the input, and its "O" report, mapped by its own bracket fit, is the event's time | devices_spec 12 proposes the line-in capture. Its times are tier 3 (ysp/audio.h: no capture path has had a loopback check), and a capture's fixed delay would go into every bound. The board stamps its pin change in its interrupt, on native USB. Its own error stays in the result: the file states its fit's widest bracket and spread |
| lo and hi (changed 2026-10-14, user) | Each difference widened on both sides by the widest bracket the reference's map rested on at that change, plus 1 us (the board's tick); lo the least, hi the most; not percentiles. The file says `bounds_method reference-bracket` and keeps the raw range | The reference's own error is in every difference, so the raw range need not contain the truth: in the first simulated run it did not (truth -57.5 to +59.8 us, raw -106.2 to +34.7 us). A correction by ysp/rt.h's "a BRACKET map is late by 0 to its widest bracket" (d - 1 us to d + bracket + 1 us) missed the truth in 2 of 60 runs, by 1.0 and 5.1 us: the map also rests on the board's syncs, pairs of width 0 whose delivery no bracket bounds, and was early by up to 65 us. Widening both sides contained the truth in 160 of 160 runs (Results). A bound that leaves out 1% of events is not a bound |
| Matching | Both changes of each pulse (20 ms by default), each to the first press or release within half a width; any other event of the input fails the run | Both polarities are checked. An extra event means a wrong wire or a bouncing contact, and a bound from such a run is not one |
| When `--store` writes | Only when at least 90% of the changes matched and nothing was extra | A profile is evidence; a failed run must not replace a good one |
| Families | `xid`, `line`, `photo` (ysp/device.h with a device clock); `lsl` is open | tier 1 is for a device clock; an LSL inlet is ysp/net.h's and needs its own run loop |
| The onset tool's input | The per-edge CSV that `photodiode_check --csv` and `screen_loopback` write (`frame,level,onset_ns,photodiode_ns,diff_us,path,flags`), read strictly; integer ns, not the rounded `diff_us` | It is what a photodiode run produces today. The run must have `desc.onset_offset_ns` 0 (both programs leave it 0); the CSV does not say, so the how-to does |
| The offset | The median of light minus flip onset over both polarities | One edge matched to the wrong flip moves a mean of 200 edges by 80 us at 60 Hz and the median not at all. A stimulus change can go either way; the file keeps each polarity's median for a display whose rise and fall differ |
| Presentation paths | One path per offset: a CSV with two is refused unless `--path N` | A composed frame goes through the compositor and an independent flip does not (docs/screen.md); no measurement shows that one offset fits both, so a mix is refused rather than averaged |
| Minimum | 100 edges (`--min-n`) | A 600-frame run at 60 Hz gives about 200 |
| The file the profile names | The tool's own summary file (`ysp-display-onset 1`, `ysp-in-bounds 1`), with the samples and, for the onset, the CSV's SHA-256 | As `device_out_latency` (11.2: "the tool's own file"); the CSV's hash ties the summary to the raw run |
| Where the run goes in the profile | `display.latency`, in a role latency's shape; `display.onset_offset_s` must equal the file's `onset_offset_s` | 11.2 lists only `onset_offset_s` for the display; without the run's hash, the offset could not be checked as a role's latency is. An offset edited by hand with a genuine file gives DIFFERS |
| Shared code | Only the readers of the two new formats, in `ysp/rigfile.h` (`yrig_read_loopback()`); the statistics and the CSV parser stay in the tools | The player needs the readers for the DIFFERS check at load; it never computes a distribution |
| Bounds files at load | Compared with the profile's summary like latency files (they were checked by hash only); a file of another kind DIFFERS | A hand-edited bound would otherwise give tier 1 to a range nobody measured. A file with no format line is still checked by hash only, so hand-made files of v0.3 profiles keep their check |

### The viewing geometry (`ysp/rigfile.h` v0.5.0, 2026-10-21)

Gap G2 of [experiment_format.md](experiment_format.md): D4 says a
definition's degrees come from the rig, never the pack, and the profile
had no geometry. The 2AFC example hard-coded a distance and a pixel pitch.

| Question | Decision | Why |
|---|---|---|
| Where in the file | A top-level `view` object, beside `display` | `display` requires `onset_offset_s`, a photodiode result; a rig with a ruler and no photodiode must still have degrees, and making the offset optional would change what `display.set` means for every reader. The distance is the chin rest's, not the display's. If a rig gets two displays, each gets its own geometry then |
| The fields | `distance_mm`, `width_mm`, `width_px`, all required | ysp/gfx.h's `ygfx_view` has the first two, and its `width_mm` is the drawable's. A window is narrower than the screen, so the screen's mm alone give a wrong scale in a window; `width_px` gives the pitch (`width_mm / width_px`), which a window shares. It also says which mode the width was measured in |
| Numbers | mm as doubles, written as the shortest decimal that reads back the same (ysp/json.h v0.2.0); `width_px` an integer, 1 to 100000; each mm above 0 and at most 100000 (ysp/gfx.h's table's bound) | A hand edit (570.0, 5.7e2) gives the same bytes and hash. Seconds are fixed-point because a duration must be exact to the ns; no length needs that |
| The hash | A profile without `view` writes the bytes, and so the hash, of v0.4.0; `view` is in the hash once set | The geometry changes every size in degrees, so the data file's `yrig_hash()` must change with it. Existing profiles keep their hash |
| The helper | `yrig_ppd()`: width_px / width_mm * distance_mm * tan(1 deg), ysp/gfx.h's YGFX_DEG expression, 0 without a view | ysp/rigfile.h does not include ysp/gfx.h; the manual gives the two lines that fill a `ygfx_view` |
| No view | `yrig_ppd()` gives 0; the program decides. The 2AFC example falls back to nominal numbers (570 mm, 0.27 mm a pixel), flagged NOMINAL in its meta, as it does for the calibration; the definition has no fallback (experiment_format.md 2.14) | An example must run on CI with no profile; a definition's degrees are a claim |
| A full-screen mode of another width | Not converted; the 2AFC example prints the ratio and flags MODE in its meta | The panel may scale, letterbox or center the image: no rule fits every display, so the user measures in the mode used |

### The signal adapters (`ysp/rigfile.h` v0.6.0, 2026-11-16)

Gap G18 of [experiment_format.md](experiment_format.md): the player
refuses a definition with a signal role on a real rig, because the
profile cannot say which device feeds the role. The design is
devices_spec 11.2, "The signal block"; the user chose three of its
points on 2026-11-16 (a mouse bound by a click, named presets, display
units through `view`).

| Question | Decision | Why |
|---|---|---|
| Where in the file | A top-level `signals` object, beside `roles` | A signal is not a ysp/device.h instance: a raw mouse comes through ysp/screen.h's `desc.raw_mice` and has no match key, family or loopback. In `roles` every reader of a role would have to skip it |
| An adapter | A named preset, `raw_mouse`, not a list of ysp/sig.h nodes | The rig says what the device is and its scale; the program owns the nodes (the `--sim` adapter's source and integrator). A node list in the profile would tie it to ysp/sig.h's node set |
| `per_count` | One number for both lanes, or `[x, y]`; written as one number when the lanes are equal | A mouse is mostly isotropic; a y axis that points up is a negative y. One spelling per value keeps the hash stable under a hand edit |
| Ranges | `per_count` not 0, magnitude at most 1e6; `bounds` magnitude at most 1e9, `lo` below `hi` in each lane; `late_s` 0 to 1 s | A 0 scale freezes the role; an overflow to infinity must not read as a scale; an empty range clamps the role to a point; a lateness above a second is a fault, not a rig |
| `device` | `any` (default) or `click`; a `raw_mouse` signal with `any` must be the only `raw_mouse` signal | The spec first refused two `any`s only. `any` beside a `click` also takes the clicked mouse's counts, so one movement would drive two roles |
| No stable mouse key | Not in this version | A raw mouse has a session id and a 23-byte name, both unstable across a replug. The USB location is the stable key on each OS; it waits for unattended sessions |
| Units | `yrig_units_factor()`: 1 for the same units; display_px, display_cm and display_deg convert through `view` (`width_px / width_mm` px per mm, `yrig_ppd()` px per degree, at the center); `workspace_cm` and `device` convert to nothing | The profile already holds the only rig fact the conversion needs. A workspace cm is not a screen cm: that needs a gain the profile does not have |
| The hash | A profile without `signals` writes the bytes of v0.5.2; `"signals": {}` writes none | Existing profiles keep their hash; a data file's hash changes with the scale its positions came from |
| What the header does | Read, check, write, find, add, remove, the factor. The checks against a definition, the lowering and the click binding are the player's | ysp/rigfile.h does not include ysp/sig.h or ysp/experiment.h |

### Eye trackers and VPixx devices (`ysp/rigfile.h` v0.7.0, 2026-12-13)

A rig with an EyeLink, a Neon, a Pupil Core or a VPixx device had no
place to say so: `ysp/eye.h` v0.1.0 and `ysp/dpx.h` v0.1.1 open by a desc
that each program filled by hand. The design follows the `lsl` family
(v0.2.0) and `ysp/dpx.h`'s screen glue.

| Question | Decision | Why |
|---|---|---|
| Family names | `eyelink`, `pupil_neon`, `pupil_core` (`yeye_backend_name()`), and `dpx` | The name in the profile is the name in the tracker's log and the bindings' `backend` argument. One family per eye backend, because each backend has its own key shape and options |
| The match key of an eye tracker | The address: `eyelink:<IPv4>`, `pupil_neon:<host>:<port>[/<serial>]`, `pupil_core:<host>:<port>`. A Neon key's optional serial goes to `yeye_desc.serial` (decided 2026-12-13, user; moved into ysp/eye.h 2026-12-14) | The tracker reports its serial only after the connect, so the address finds it and the serial confirms it, as the dpx model check does. ysp/eye.h checks it after every connect, before a sample; `yrig_eye_check()`, a check after RUNNING, ran once, so a reconnect to another unit went unchecked, and it is removed. A phone's address can move to another phone on the rig's network. Only Neon reports a serial (`ysp/eye.h` v0.2.0: the module serial); EyeLink's SDK has no call for one and Pupil Remote names no unit, so their keys refuse a serial that could never match. The serial follows a `/`, which no host or port holds. `ysp/eye.h`'s EyeLink backend takes no port (`desc.port` is Neon's and Core's), so its key has none |
| The host's grammar | What each backend can use. `eyelink`: a dotted IPv4 address, no leading zero. `pupil_neon`: a name or an IPv4 address. `pupil_core`: those, or an IPv6 address in brackets that is not link-local. 1 to 63 bytes (`desc.address` is 64) | libeyelink_core 2.0.0.548's `set_eyelink_address()` (core_expt.h: "a dotted 4-digit IP address") refused a name, an IPv6 address, three or five parts, 256 and a trailing space, measured on the Linux desktop; it took `01.2.3.4`, in a base it does not document, so the key takes one spelling. `ysp/eye.h`'s Neon client writes the bare host into its HTTP `Host` header and RTSP URL, which an IPv6 address breaks. The Core client calls `getaddrinfo()` with `AF_UNSPEC`, so names and both families work, but a link-local address needs a zone. A key that the backend cannot use would fail at the session's start, not at the load |
| The dpx pulse width | 100 ns to 4.294967295 s; a bind to dpx drops a pulse outside it | `ydpx_out_pulse()` refuses other widths, and `ydpx_open()` does not check `trigger_width_ns`: a 5 s pulse loaded and opened, then every pulse failed, and the screen's trigger channel drops that result |
| dpx button codes | `1` to `16` (the DIN bit + 1, the event's `control`); a bind to dpx from another family drops the buttons | A code above 16 names no button. Another family's codes name other buttons |
| The match key of a VPixx device | `ysp/dpx.h`'s key as it is: `dpx:` or `dpx:<serial>`, at most 79 bytes | `ydpx_open()` already checks the serial. A second grammar here would drift from it |
| A key's prefix and the family | A key that starts with `lsl:`, `eyelink:`, `pupil_neon:`, `pupil_core:` or `dpx:` needs that family, both ways; refused at the load and at `yrig_bind()` | As `lsl`: a key of one family on another would open the wrong backend or fail at the session's start |
| What the profile carries | The rig's facts: the address and port, EyeLink's clock map, the widest bracket on this network, Neon's TCP, the VPixx model, the DIN wiring, the debounce, the DOUT pulse width, the Pixel Mode, the PROPixx's mounting, button names | Each is fixed by the rig's wiring, network or room. The clock map and the bracket width come from this rig's loopback (docs/eye.md) |
| What stays the experiment's | Calibration targets, `screen_w` and `screen_h`, gaze events, the stream, `desc.map`, the sink, the ring, the sequencer program, the video mode, the CLUT | They change with the experiment or the display mode. The CLUT is the display's calibration. Sub-frame layouts follow the sequencer program, which the experiment picks |
| The vendor library's path | Not in the profile; `YSP_EYELINK_PATH` and `YSP_DPX_PATH` stay | A profile that names a library would make a program load the code that the file names. The profile is data |
| The VPixx model | Optional; one of the five I/O devices `ydpx_open()` selects (DATAPixx, DATAPixx2, DATAPixx3, VIEWPixx, PROPixx controller), checked by `yrig_dpx_setup()` against `ydpx_identity()` | `dpx:` takes any device, so a moved device would run with another device's wiring. The name is checked at the load, so a misspelling fails there and not in every session. The check runs after `ydpx_open()`, which has already written the DIN log, the DOUT table and the debounce: `ydpx_desc` has no expected model. With a `dpx:<serial>` key the wrong device does not open |
| `din` | `box`, `sync` and `active_low` together, each 0 to 65535, `box` and `sync` apart; `box` 0 and `sync` 0 is a DOUT-only role | `din_custom` replaces all three masks; a partial object would need a hidden default. `ydpx_open()` refuses an overlap, so the load does too |
| `pixel_mode`, `rear`, `ceiling` | In the profile (kept there, decided 2026-12-13, user: they are the rig's cable and room, the same for every experiment on it), applied by `yrig_dpx_setup()` after the open, `off` and `false` too; without a PROPixx, front and floor are skipped and rear or ceiling refused | Which video lines drive DOUT and how the projector is mounted are wiring and room. The calls need an open device, so they cannot be desc fields. The device keeps its registers across programs, so skipping `off` would leave the last program's mode. Writing `off` on a device without a DATAPixx3 needs `ysp/dpx.h` 0.1.2: 0.1.1 also called libdpx's DATAPixx3-only Pixel Mode B functions, which failed with -1012 there, and on a DATAPixx it also called the RGB and GB functions, which take devsel 20 to 59 only (fixed 2026-12-14, still 0.1.2). `ydpx_ppx_orient()` refuses any orientation without a PROPixx, so writing front and floor there would fail every DATAPixx-only role |
| Setting an option | One function, `yrig_set_option(p, role, name, value)`, for every family's options; value is JSON text, a bare word a string, `null` removes the option. It builds the role as the writer would, puts it through the reader's role check, and on success copies back the options only. The CLI (`--option`), Python (`set_option()`, value through `json.dumps()`) and the MEX (`'set_option'`, a char value as it is, a struct, a logical or a scalar converted) call it | One set of checks and messages, the load's: a setter with its own checks would drift from the reader, as each new option would need a third and fourth copy. A refused value changes nothing, as `set_signal()`. The key, family and loopbacks are not copied back, so a key edited in memory still meets `yrig_eye_desc()`'s check. The messages carry no line and column, which would point into text that the user never saw |
| What a setter refuses besides the reader (2026-12-14) | A name the role's family does not have, `null` too, with the reader's message (`roles.core.options: unknown key "bogus"`, `roles.core.options.tcp: family pupil_core has no tcp`). A value larger than `YRIG_MAX_BYTES` (1 MB), and a value whose parse fills the check's 16 MB arena: `YRIG_ERR_FORMAT` naming the field | A `null` for a name that is not there removes nothing, and the reader then passes, so a misspelled removal returned OK. A value no profile can hold is the caller's to fix: "out of memory" (`YRIG_ERR_IO`) read as the machine's fault, and the CLI and bindings report an I/O error for it |
| An in-memory dpx pulse (2026-12-14) | `yrig_dpx_desc()` refuses a `pulse_ns` outside 100 ns to 4.294967295 s (`roles.<role>.pulse_s: ...`), the desc unchanged | The load checks the file's `pulse_s`, but a program can set `pulse_ns` in memory. `ydpx_open()` takes any width, and every pulse outside the range then fails |
| A key edited in memory | `yrig_eye_desc()` parses `r->key` again and refuses a bad key or one that no longer matches `r->eye` | The hash covers the key. Using the host of the load or the bind would connect to one device while the data file names another |
| The binding | Static inline glue outside the include guard: `yrig_eye_desc()`, `yrig_dpx_desc()`, `yrig_dpx_setup()`, defined when `ysp/eye.h` or `ysp/dpx.h` is included first (or this header again after them) | `ysp/rigfile.h` stays dependency-free past `ysp/device.h`; `ysp/dpx.h` uses the same pattern for its screen glue. `yrig_desc()` refuses these roles and names the header, as for `lsl` |
| The tier | `yrig_source_role()` gives tier 1 with the bounds for these families when the bounds file checked | Each maps a device clock, so a checked range holds, as for `lsl` |
| `latency` and `bounds` | The same shapes and loopback files, with the meanings in the reference table | The tier rule and the checks need nothing new. No tool measures them yet, so no value is stored and none is invented |
| Older profiles | A profile without these families writes the v0.6.0 bytes and hash. A v0.6.0 reader refuses a new family by name | Existing data files keep their profile hash. A reader that skipped the role would run without the tracker |
| The version | 0.7.0 | `yrig_role` grows (`eye`, `dpx`), a layout change |

### The mouse and the webcam (`ysp/rigfile.h` v0.8.0, 2026-12-14)

`ysp/eye.h` v0.4.0 has two backends that no profile could name: the
mouse emulation (a desk with no tracker) and the webcam tracker. The
player opens eye roles from the profile, so a rig with either had to
fill the desc by hand.

| Question | Decision | Why |
|---|---|---|
| Family names | `mouse` and `webcam` (`yeye_backend_name()`), `YRIG_FAMILY_MOUSE` 69 and `YRIG_FAMILY_WEBCAM` 70 | As v0.7.0: the profile's name is the log's name and the bindings' `backend`. The values follow `dpx` (68), so the v0.7.0 values do not move |
| The mouse's key | `mouse:` alone | The emulation reads the pointer that the program feeds; there is no device to match. A key with more would look like a binding that the backend cannot honor |
| The webcam's key | `webcam:` or `webcam:<name>`, the name as `SDL_GetCameraName()` gives it, 0 to 127 bytes, no control character; `:` and `/` allowed | An index can change between boots, so a rig with two cameras could open the wrong one. SDL's names hold `:` and `/` (a USB path), so the serial rule of `pupil_neon` does not apply. 127 bytes is `yrig_eye.camera`; a longer name would be cut and match another camera. `webcam:` is a rig with one camera |
| Which webcam options are the rig's | `camera_size`, `threads`, `workers`, `cpus` | The machine decides them. One ONNX Runtime thread per model took 46 ms a frame on an i5-14500 P-core, over a 30 fps camera's 33 ms (docs/eye.md), so `threads` and `workers` follow the cores. `cpus` names the cores that the rig keeps free of other work. `camera_size` is the mode that the rig's loopback measured; another size is another latency |
| Which are the program's | `model_dir`, `ort_api_base`, the calibration's timing, `lambda`, `max_rows`, `image_mode`, `ppd` | The model and the calibration are part of the method: the same files and settings must run on every rig, and the model's SHA-256 goes to the log. A profile that names a model folder would make a program load code that the file names, as for the vendor libraries. `ppd` is the view's (`yrig_ppd()`), already in the profile |
| The mouse's knobs | The program's; no options | Noise, offset, dropout, latency, drift, rate and seed make a simulation. They change with the test, not with the desk. Its `ppd` is `yrig_ppd()` |
| `workers` 0 | Refused; 1 or 2 | 0 is `ysp/eye.h`'s default (2). A stated 0 would write as nothing and read back as unset, so the canonical bytes would not be stable |
| `cpus` | A list of 1 or more CPUs, 0 to 1023, each once, written in ascending order | The canonical form has one spelling per set, so the hash does not change with the order. An empty list is all zero, which `ysp/eye.h` reads as its default: a stated empty set would mean nothing. 1023 is `yeye_cam_desc.cpus` (16 words of 64 bits) |
| `latency` and `bounds` | Both refused on `mouse`; `latency` refused on `webcam` | The mouse's clock is its own, and no loopback measures an emulation. The webcam stamps with `ysp_rt`, so a mark's latency is 0. A webcam's bounds keep the eye trackers' meaning |
| The tier | Neither is tier 1. A mouse role keeps `YIN_TIER_SIM` from `yeye_source()`; `UNKNOWN` for any other tier | A webcam's `t` is SDL's capture stamp moved by one offset, not a device clock fit (docs/eye.md). `UNKNOWN` for the mouse would hide that no eye was measured |
| The glue | `yrig_eye_desc()` sets the backend, `address` NULL; new `yrig_eye_cam_desc()` fills a `yeye_cam_desc` for a webcam role and refuses another family | `yeye_desc.cam` is a pointer to the caller's struct, so it cannot be filled through `yrig_eye_desc()`. A desc reused from a tracker's open must not carry an address over. All zero CPUs leave the caller's set |
| A camera name edited in memory | `yrig_eye_desc()` compares the key's name with `r->eye.camera` and refuses a difference | As for an address: the hash covers the key, and the program opens `r->eye.camera` |
| `yrig_eye` | Grows at its end: `camera`, `cam_w`, `cam_h`, `threads`, `workers`, `cpus` | Code that reads the v0.7.0 fields keeps its offsets. `sizeof(yrig_role)` grows from 1,544 to 1,816 bytes and `sizeof(yrig_profile)` from 54,728 to 63,432 (x86-64 gcc); `camera` and `cpus` are 128 bytes each |
| The bindings | `ysp.rigfile.Family` and the MEX names have `mouse` and `webcam`. `desc()` gives a mouse role's `ysp.eye.Tracker` arguments, and a webcam role's with `cam`, the settings the rig names (`ysp-rigfile` 0.8.0.1, MEX `ysp_rigfile` 2.3.0; 0.8.0.0 and 2.2.0 refused it) | `ysp-eye` 0.5.1.1 and MEX `ysp_eye` 2.2.0 bind the webcam backend. `cam` holds only what the rig names, from `yrig_eye_cam_desc()`, so the rest stays the binding's default; the model folder and the calibration's settings are the program's |
| Older profiles | A profile without these families writes the v0.7.0 bytes and hash. A v0.7.0 reader refuses the families by name | As v0.7.0 |
| The version | 0.8.0 | `yrig_eye` grows, a layout change; new families and a glue function |

### The tracker's file (`ysp/rigfile.h` v0.9.0, 2026-12-15)

Player 0.18.0 opens an EDF file on the EyeLink Host PC for each EyeLink
role and copies it into the data set at the end (docs/player.md, "The
tracker's file"). Some rigs must not do this: a Host PC that another
program records on, or a lab that copies its EDF files in its own way.

| Question | Decision | Why |
|---|---|---|
| Where the choice lives | The rig profile, option `edf` on an `eyelink` role (decided 2026-12-15, user) | The Host PC and its disk are the rig's, not the experiment's: the same experiment runs on a rig that copies the file and on one that must not |
| The spelling | `"edf": false` turns the file off; `true` is the default and is left out of the canonical form | A profile without the option keeps its v0.8.0 bytes and hash, so no rig's hash changes for an option it does not use. `true` and no option read the same, so one spelling is written |
| The value | A JSON `true` or `false`; anything else is refused, naming `roles.<role>.options.edf` | As `tcp`: a string `"false"` or a 0 looks like an answer but can mean either |
| The families | `eyelink` only; refused on `pupil_neon`, `pupil_core`, `dpx`, `mouse` and `webcam` | Only libeyelink_core has a file on the device that ysp can copy (`yeye_file_open()`, `yeye_file_receive()`). A Pupil Labs recording stays on the phone or in Capture, and ysp has no call to copy it (docs/eye.md) |
| Where it goes | `yrig_eye.edf_off`, at the struct's end; not a `yeye_desc` field | `ysp/eye.h` opens no file by itself: the program calls `yeye_file_open()`. The field is an instruction to the program, so the glue does not touch it. A negative name keeps the zero struct at the default |
| `yrig_bind()` | Keeps it on `eyelink`; clears it at a bind to another family | As the other options of a family |
| The version | 0.9.0 | `yrig_eye` grows, a layout change that the bindings carry |

### lsl keys with escapes (`ysp/rigfile.h` v0.10.0, 2026-12-16)

`ysp/net.h` 0.4.0 escapes a stream field's `%`, `:`, space, control
bytes and bytes above 0x7E as `%XX` and decodes them
([docs/net.md, Match key escapes](net.md#match-key-escapes-v040)). An lsl
key's fields go into an XPath predicate that every outlet on the network
evaluates. v0.9.0 refused a `'` in the raw key for that reason.

| Question | Decision | Why |
|---|---|---|
| The rule | Decode the fields; refuse a field with a control byte or both `'` and `"`, at the load and in `yrig_bind()` | The rule of `ysp/net.h`'s inlet. A raw check of `'` let `%27%22` through, which decodes to both quotes. A key that the profile takes and the inlet refuses would fail in the session, not at the load |
| One `'` | Taken | `ysp/net.h` puts that field in double quotes, so a stream named `o'brien` resolves; its listed key holds the `'` as it is |
| Other checks of net.h (field count, field length, one field set) | Not repeated | Not a question of what reaches the query. The inlet's open refuses them with its message. `ysp/rigfile.h` does not include `ysp/net.h` |
| Other families' keys | Unchanged: the load takes a `'`, `yrig_bind()` refuses it, as in v0.9.0 | Outside this change. That difference is older than v0.10.0. v0.10.1 removes it |
| Version | Minor (0.10.0) | A profile with `'` in an lsl key loads here and not in v0.9.0; one with a decoded control byte or both quotes in a field loaded in v0.9.0 and does not here. `yrig_bind()` is in the bindings' tables |

### One key rule for the load and the bind (`ysp/rigfile.h` v0.10.1, 2026-12-16)

v0.1.0 to v0.10.0 refused a `'` in `yrig_bind()` for every family, and
the load took it in every family but `lsl`. A profile with
`serial:0403:6001:it's:` loaded, and the designer's binder could not
bind that key again. `ydev_port_key()` writes a `'` as it is, so a
device whose serial number holds one could not be bound at all. The
refusal came from the `lsl` rule (an XPath literal), applied to every
family. For each family, the table gives the code that reads the key and
the rule that follows from it.

| Family | Rule at the load and in `yrig_bind()` | Why |
|---|---|---|
| `xid`, `line`, `photo`, `triggerbox`, `biosemi`, `mmbts`, `lines`, `parallel` | `'` and `%27` taken | `ysp/device.h` decodes `%XX` and compares the fields with those of a listed port (`ydev_key_match()`), case-insensitively, or opens a `port:` name as it is. The key goes into no query, shell or command line. The player writes it to the data set through `ysp/json.h`, which escapes what JSON needs. `ydev_port_key()` escapes `%`, `:`, space, control bytes and bytes above 0x7E, not `'` |
| `dpx` | `'` and `%27` taken | `ysp/dpx.h` compares the text after `dpx:` with the serial that `DPxGetSerialNumber()` gives. It does not decode `%XX`, so `%27` is three bytes of a serial that no device has |
| `webcam` | `'` and `%27` taken | The program compares the camera name with `SDL_GetCameraName()`, with no decoding. A vendor or a user can put a `'` in a camera name |
| `eyelink` | Refused: a dotted IPv4 address only | `set_eyelink_address()` parses only that form (v0.7.0). A `'` or a `%` is not an address |
| `pupil_neon`, `pupil_core` | Refused: the host is A-Z a-z 0-9 . - _ (or an IPv6 address in brackets for `pupil_core`), the Neon serial A-Z a-z 0-9 . - _ | `ysp/eye.h` writes the Neon host bare into an HTTP Host header and an RTSP URL, and looks up either host by name. `%` is not in the set, so `%27` is refused as it is |
| `mouse` | Refused: `mouse:` only | The emulation names no device |
| `lsl` | v0.10.0's rule, unchanged | The fields go into the XPath predicate of `ysp/net.h` |
| Every family | A raw control byte or invalid UTF-8 refused; `yrig_bind()` now refuses them too | The reader refuses both in every string. `yrig_bind()` took a control byte in a box or `dpx` key and invalid UTF-8 in any key, and the profile it wrote did not load (control byte) or did not write (invalid UTF-8). A control byte as `%XX` stays taken in a device key: `ydev_port_key()` writes one so, and the comparison is of bytes |
| `max_width_s` at a bind to `mouse` or `webcam` | Cleared | Found by the new fuzz check (a bound profile must load). `yrig_bind()` kept it for every eye family, and `mouse` and `webcam` refuse the option: an `eyelink`, `pupil_neon` or `pupil_core` role with it, bound to either, wrote a profile that did not load (v0.8.0 to v0.10.0). A probe that bound a role of each family, with all its options, to every family found no other case |
| The check | The load's checks, in the same order, in `yrig_bind()`; no shared table | The family checks were already shared (`yrig__key_family()`, `yrig__eye_key()`, `yrig__lsl_fields_ok()`). Only the `'` refusal and the reader's string check differed |
| Version | Patch (0.10.1) | No struct or signature changes. The load takes and refuses the same keys as v0.10.0; `yrig_bind()` takes the keys the load takes. The bindings' bind message changes: `ysp-rigfile` 0.10.1.0, MEX `ysp_rigfile` 2.4.2 |

### Connect commands and restore lists (`ysp/rigfile.h` v0.11.0, 2026-12-16)

`ysp/eye.h` v0.7.0 added `desc.commands` (settings sent at every
connect) and the restore list (variables read at the first connect and
written back at the close; `desc.eyelink_restore` since v0.8.0). Which settings a tracker needs, and which
values it must get back, are the rig's facts: the same experiment runs
on two EyeLink rigs with other illuminator or filter settings.

| Question | Decision | Why |
|---|---|---|
| The spelling | `"commands": ["calibration_type = HV9", ...]` and `"restore": ["sample_rate", ...]`, JSON lists of strings, in the role's `options` | One string an entry, so a command with a space or a `=` needs no escape. The canonical writer gives a list one spelling |
| The families | `commands` on `eyelink` and `pupil_core`; `restore` on `eyelink` | As `yeye_open()`: Neon and the webcam take no commands, and only EyeLink reads a variable. The mouse emulation takes both in `ysp/eye.h` but has no tracker to set up, so the profile refuses them |
| The checks | `yeye_open()`'s: at most 16 entries; a command 1 to 240 bytes with no control character; a name 1 to 63 of A-Z a-z 0-9 _. An empty list is refused | A profile that loads opens. A `\n` in an entry would split one command into two in `yeye_desc`'s line form. An empty list would write as no option, and the profile's bytes and hash would change at the next write |
| The storage | `yrig_eye.commands[1024]` and `restore[512]`, the lists joined by `\n`, at the struct's end | `yeye_desc` takes this form, so `yrig_eye_desc()` points into the role and copies nothing. Fixed size, no allocation, as the rest of `yrig_profile`. The cost: `yrig_profile` 63,688 to 112,840 bytes (32 roles; GCC 12, x86-64). The full `yeye_open()` limits (16 of 240 bytes, 16 of 63) would need 3,857 and 1,024 bytes a role with the NUL, 107,040 bytes more for the profile; no rig is known that needs that much |
| A bind | `yrig_bind()` to another family clears `commands`; to a family other than `eyelink` clears `restore` | An EyeLink command means nothing to Pupil Remote, and the reverse. A bind within the family (another Host PC) keeps both, as it keeps `clock` |
| The glue | `yrig_eye_desc()` sets `desc.commands` and `desc.eyelink_restore`, NULL when the role states none. Built against `ysp/eye.h` before v0.8.0, it refuses a role that states one | NULL, so a desc reused from another role's open does not keep that role's commands |
| Version | Minor (0.11.0) | `yrig_eye` grows, and the format takes two new options. A profile without them writes and hashes as in v0.10.1; a v0.10.1 reader refuses them (an unknown key). `ysp-rigfile` 0.11.0.0, MEX `ysp_rigfile` 2.5.0 |
| The option's name after `ysp/eye.h` v0.8.0 | The option stays `restore`, and so does `yrig_eye.restore`; the glue sets `desc.eyelink_restore`. The bindings' desc follows the eye bindings: `desc()["eyelink_restore"]` (`ysp-rigfile` 0.11.1.0), the MEX `'desc'` field `eyelink_restore` (`ysp_rigfile` 3.0.0); `role()['eye']['restore']` and `info`'s `eye.restore` keep the option's name. Patch (0.11.1): a code change only, no layout or format change | The option sits on an `eyelink` role, so its name needs no backend. The desc is the eye binding's open arguments, which carry the backend in the name (docs/eye.md, "Decisions") |

### The eye adapter (`ysp/rigfile.h` v0.12.0, 2026-12-16)

A gaze role (experiment_format.md 3.5) had no adapter: the profile's
`signals` knew `raw_mouse` only, and the player refused a gaze role on a
rig. signal_spec.md 15.5 (a gaze-contingent window) needs one.

| Question | Decision | Why |
|---|---|---|
| Where the tracker is | The signal names a role of `roles` (`"role": "tracker"`); that role binds the tracker | The tracker is a device with a key, options, a clock and a file. One place says which tracker the rig has; the signal says only which of its samples a gaze role reads |
| Units | `display_px` or `device` only | The program sets EyeLink's and the mouse emulation's screen coordinates to the display's mode, so their gaze is display px. Pupil gaze is in the scene camera's units; a map to the display is a calibration the profile does not hold. cm and deg come from px through `view`, in the program, as for a raw mouse |
| Scale | None: no `per_count`, `bounds` or `device` (each refused by field) | A tracker's px are the display's; a scale would be a calibration error. A click binds a mouse, not a tracker |
| The eye | `left`, `right` or `both`, required; `YRIG_EYE_*` is ysp/input.h's `YIN_EYE_*` plus 1 | `both` is the fixation check's usual input. With no default, a profile cannot read one eye in silence |
| `late_s` | As for a raw mouse: 0 to 1 s, optional | The program's bound for complete input. A tracker's link differs by model and host, so the program decides the default (none for a real tracker) |
| The roles' order | The reader reads `roles` before `signals` | The check that the role is an eye tracker needs `roles`; a JSON object has no order, so the reader does not depend on the text's |
| Remove and bind | `yrig_remove()` refuses the role; `yrig_bind()` to a family that is not an eye tracker returns `YRIG_ERR_FORMAT` | A profile that the program changed must load again (json_fuzz target 2's rule) |
| Storage | `yrig_signal` grows at its end: `role[32]`, `eye`. `yrig_profile` 112,840 to 113,480 bytes (GCC 12, x86-64) | Fixed size, no allocation, as the rest of the profile |
| Version | Minor (0.12.0) | A struct grows and the format takes a new adapter. A profile with no eye signal writes and hashes as in v0.11.1; a v0.11.1 reader refuses `"adapter": "eye"` by name. `ysp-rigfile` 0.12.0.0, MEX `ysp_rigfile` 3.1.0 |

### The sound device and the display (`ysp/rigfile.h` v0.13.0, 2026-12-18)

The player opened the OS's default sound device (on Linux, the card
ysp/audio.h's AUTO picks) and the primary display. A rig with an HDMI
codec, a USB sound card or a second monitor could run on the wrong one
with no error.

| Question | Decision | Why |
|---|---|---|
| Where | Two top-level keys, `audio` and `monitor`, not fields of `display` | `display` holds the photodiode run, and its `onset_offset_s` is required. A rig names its display before it measures it |
| The sound device | `audio.device`: what ysp/audio.h's `desc.device` takes, an id or a part of a name that only one device has; 1 to 255 bytes | audio.h already refuses a name part that two devices share and lists their ids. A name part survives an ALSA card number that moves between boots |
| The display | `monitor`: `name`, `bounds` (`[x, y, w, h]`) or both; every part given must match, and exactly one display | SDL numbers the displays again at each start, so an id is not stable. ysp/screen.h maps a stale id back by name and bounds already; the profile keeps those two. A name alone survives a rearrangement; bounds alone tell two monitors of one model apart on one desktop or X screen. On X11 with several X screens, a match on each screen gives the one on DISPLAY's screen (screen.h's NAMING A DISPLAY) |
| Who matches | The program, through ysp/screen.h's `yscr_find_display()` (screen.h v0.23.0) and audio.h's `desc.device` | This header includes neither header, as for the eye tracker and VPixx glue's targets |
| An empty `monitor` | Refused: "needs name, bounds or both" | It would match every display, which chooses none |
| Ranges | `name` 1 to 63 bytes (`yscr_display_info.name` is 64 bytes); x and y -1,000,000 to 1,000,000, w and h 1 to 1,000,000; integers | The struct's sizes, and no display is 0 pixels wide |
| Setters | `yrig_set_audio()`, `yrig_set_monitor()`: the value goes through the reader, so a refusal has the load's message and changes nothing; `YRIG_ERR_ARG` for it. NULL (and "") removes | As `yrig_set_option()` |
| Storage | `yrig_profile` grows at its end: `audio` (`device[256]`), `monitor` (`name[64]`, bounds). 113,480 to 113,824 bytes (GCC 12, x86-64) | Fixed size, no allocation |
| Version | Minor (0.13.0) | A struct grows and the format takes two keys. A profile without them writes and hashes as in v0.12.0; a v0.12.0 reader refuses them by name. `ysp-rigfile` 0.13.0.0 |

### Open, close and the wait for RUNNING (v0.3.0)

v0.3.0 applies the repository conventions (README.md, Conventions). It
breaks the API.

| Question | Decision | Why |
|---|---|---|
| Names | `ydev_open()` and `ydev_close()` replace `ydev_start()` and `ydev_stop()` | The call takes a desc and fills a handle with a thread, a lock and a connection: that is an open in every header. start and stop are for an activity on an open handle |
| The first output | `ydev_wait_running(dev, timeout_ns)`: `YDEV_RUNNING`, `YDEV_ERR_TIMEOUT` (new), or `YDEV_ERR_STATE` when the instance ends FAILED or CLOSED; the reason in `ydev_error()` | The v0.2 USAGE and this page sent a pulse right after the start, while the device was OPENING. The pulse returned `YDEV_ERR_STATE`, nobody checked it, and the first EEG trigger of a session was lost. Each example had its own wait loop; one call replaces them |
| The wait in manual mode | It calls `ydev_poll()` itself and sleeps 1 ms between steps; with `desc.now` it gives up when a poll does not move that clock | A manual instance has no thread to advance it. The caller owns a virtual clock, so a wait that cannot move it must not spin |
| The wait's message | Written under the instance's lock; a FAILED instance keeps the reader thread's reason ("did not answer as a line device") | The reader thread writes that message, so both writers take one lock, and the more specific reason wins. One lock was not enough: see "A FAILED device's reason (v0.9.2)" |
| Key and role | Copied into the handle: `key_buf[YDEV_KEY_MAX]` (160, as a role's key in a rig profile, and enough for `port:` and any port name ysp/serial.h lists) and `role_buf[YDEV_ROLE_MAX]` (32, a role table's name); longer fails `ydev_open()` with a message | The reader thread read `desc.key` again at every reconnect, through the caller's pointer. A key built in a stack buffer was gone by the first replug. No allocation: the handle grows by 192 bytes |
| Times | `ydev_poll(dev, timeout_ns)`, `desc.read_timeout_ns`, `ydev_transport.read(conn, buf, cap, timeout_ns)` | Every C time is `int64_t` ns. A transport written for v0.2 fails to compile instead of reading 20 ns as 20 ms |
| `xid_width_ms` | Kept, in the handle | It is the XID protocol's own unit (`mp` takes whole ms), state the encoder compares with, not a time the caller writes |
| The output calls | Return a code only; `ydev_strerror()` (new) names it | Several threads call them at once (README.md, Conventions, Errors) |

Checked on 2026-10-10 on Windows 11, MSVC 19.44 (/W4 /WX) and MinGW-w64
gcc 16.1 (-Werror): `tests/adapt/device_test.c` 878 checks pass, with new
ones for the wait (a pulse before RUNNING refused, the wait reaching
RUNNING in manual and thread mode, at once on FAILED with the reason kept,
on a closed instance, and a timeout when the virtual clock stands still),
the copied key surviving its buffer and a reconnect, and the key and role
limits. `tests/compile/device.c` names every entry point by type and runs
the wait, a failed open, and a close twice. Mutants `dev-26` (the caller's
key kept), `dev-27` (a FAILED wait waits out its timeout) and `dev-28` (the
wait overwrites the reason) are new; all three were caught, and so was the
moved anchor of `dev-25`.

### Host-timed width (v0.3.1)

| Question | Decision | Why |
|---|---|---|
| Where the width starts | Just before the leading write (`t0` of its record), as ysp/serial.h v0.6 does for `yser_pulse()` | Over USB the code reaches the device during the leading write: a byte write on the Teensy 4.0 took 423 us median and its byte arrived at 179 us; a DTR call took 385 us and DTR arrived at 83 us (docs/serial.md, Pulses). From the write's return, every host-timed pulse was long by the rest of the write, with the write's return jitter in it |
| The rule | `yser_pulse_off_at_ns(t0, t1, width, desc.min_hold_ns)`: the later of `t0 + width` and `t1 + min_hold` | One rule for both headers, in one function that ysp/serial.h v0.6.1 exports, so they cannot drift apart. device.h writes through its transport (TRAILING records, modem lines, the parallel port), so it cannot call `yser_pulse()` itself |
| `desc.min_hold_ns` | 0 is 0.25 ms (`YSER_DEFAULT_MIN_HOLD_NS`) for every family but `YBOX_PARALLEL`, where 0 is none; the serial transport passes it to `yser_desc.min_hold_ns` | The hold keeps a width shorter than a stalled leading write from becoming no pulse at the device. An `outb` does not wait in a USB queue, so the parallel port keeps its width unless the caller asks for a hold |
| A trigger channel | Its start is taken on the screen's trigger worker, right before that worker's write | The worker's wake delays the pulse and does not shorten it |
| Device-timed families | Unchanged: XID (`mp`, `mh`), the line board (`p <code> <us>`), BioSemi and the MMBT-S at P | The device times the end; no host deadline |

### Times without end (v0.5.1)

On 2026-10-27 ysp/audio.h 0.7.2 fixed `yau_wait()`: it added the timeout
to now, so `INT64_MAX`, the bindings' "forever", overflowed (undefined
behavior in C) and the wait timed out at once. A search of every header
for a clock reading plus a duration found the same sum here.

| Sum | What `INT64_MAX` did | Now |
|---|---|---|
| `ydev_wait_running()`: now + timeout | Timed out at the first look. The MEX function passed `INT64_MAX / 2` for `Inf` to avoid it | Waits; the MEX function passes `INT64_MAX` |
| A reopen: now + `desc.retry_ns` (after a failed open, and after a loss) | A reopen at every poll | Never |
| A query: now + `desc.probe_ns` | A query at every poll | The first query, then none |
| A host-timed pulse's end: `yser_pulse_off_at_ns()` (ysp/serial.h) | The 0 at once | The code holds until the next output |
| XID's width: (width + 0.5 ms) / 1 ms | 1 ms (MSVC) | Capped at 4294967 ms before the sum, the most `mp` carries |
| A device-timed width in the OUT record: (width + 500 ns) rounded to us | A negative width in the record of a refused pulse | A width the wire refuses (over 2^32 us) is kept as asked |

| Question | Decision | Why |
|---|---|---|
| Saturate or refuse | Saturate at `INT64_MAX` (`ydev__after()`) | The contract refuses only a negative timeout or width; a time near `INT64_MAX` is a caller's "forever" or "never", and the desc fields have no upper bound in C (the parameter tables stop at 1e15 ns for the loader) |
| A caller's clock (`desc.now`) | The same sum | A caller's clock may start anywhere; the sum saturates for any start |

Checked on 2026-10-27: `tests/adapt/device_test.c` (2005 checks) waits
for RUNNING with `INT64_MAX` and `INT64_MAX - 1 ms` on the real clock (the
board comes 60 ms after the open), and runs `retry_ns` of `INT64_MAX`
after a failed open and after a loss, `probe_ns` of `INT64_MAX`, host-timed
pulses of both widths, an XID pulse and a refused line-board pulse of
`INT64_MAX`, and `yser_pulse_off_at_ns()` with both. MSVC 19.44 Release,
MinGW-w64 gcc 16.1, WSL2 gcc 11.4 at -O2 and with ASan and UBSan. Mutants
`ovf-01` to `ovf-10` (`ovf-08` to `ovf-10` in ysp/serial.h): 9 killed.
`ovf-06` (XID's sum before the cap) survives the runner's gcc -O2, which
folds the overflowing sum into the comparison and gets the cap; built with
MSVC the same mutant fails the test, and UBSan reports the overflow.

### Parameter tables (v0.4.0)

A definition's devices-by-role block and the rig profile set fields of
`ydev_desc`. The loader and the designer check them against one source
([rig_spec.md](rig_spec.md), principle 8; gap G6 of
[experiment_format.md](experiment_format.md)).

| Question | Decision | Why |
|---|---|---|
| One call per family, or one call that takes the family | One call: `ydev_params(family, &n)`, NULL and `n` 0 for a value that is not a `YBOX_` family | The families share one desc. A new family is a new case, not a new function, and a loader iterates `YBOX_XID` to `YBOX_FAMILY_LAST` with `ybox_family_name()` |
| Which rows a family has | Only the fields it reads: `kind` and `silent_ns` for input families; `probe_ns`, `max_width_ns` and `no_identify` for the families that answer queries (XID, LINE); `baud` for every serial family; `pulse_ns` for output families; `latched` for the MMBT-S; `min_hold_ns` for host-timed outputs and the MMBT-S | A key that the family ignores is a mistake in a profile, so the loader can refuse it. The test derives the expected rows from `ybox_caps()`, so a family's rows follow its capabilities |
| The defaults | The family's own, as `ydev_open()` resolves them: `baud` 9600 for the MMBT-S and 115200 for the rest, `max_width_ns` 20 ms for XID and 1.3 ms for LINE, `kind` SYNC for PHOTO and BOX for the rest, `min_hold_ns` 0.25 ms and 0 on the parallel port | This is why the table is per family: one table could not state one default |
| A zero `baud` in the handle | `ydev_open()` writes the family's baud into the handle's desc | The table's default and the handle then agree, and the handle states the rate it opens. The serial transport opened at that rate before, so nothing on the wire changed |
| `kind` values | `mouse=1` to `user=8`, without `keyboard=0` | A zero `kind` is the family's kind, so a desc cannot choose the keyboard |
| The shape | `name`, `type`, `min`, `max`, `def`, `unit`, `doc`, `values`: the shape of every new ysp table | The tables of response, device, the methods and the timeline read alike |
| Not in the tables | `device`, `sink`, `ring`, `transport`, `manual`, `now`, `roles` | The program sets them, not a profile or a role. LSL roles (`family lsl` in the rig profile) are ysp/net.h's |
| Upper bounds | Times to 1e6 s; `pulse_ns` to 10 s (the rig profile's bound), 9 ms on BioSemi; `baud` to 10,000,000 (the profile's bound) | A range for the designer's input, not a limit that `ydev_open()` enforces |

The test opens a manual instance of each family with zero fields and
compares every row's default with the handle's desc, checks that every
row names a field and that the rows match the family's capabilities, and
checks the `kind` values against `yin_kind` with a `switch` without a
`default` (gcc and clang `-Wall -Werror` stop when a kind is added).
Checked on 2026-10-21 with MinGW-w64 gcc 16.1, MSVC 19.44 (`msvc-full`)
and gcc 11.4 on WSL2: 8 families, 71 rows; mutants `dp-01` to `dp-07`
caught, 7 of 7.

### Response rules (v0.5.0)

Gap G8 of [experiment_format.md](experiment_format.md): a definition's
`response.trigger` sends a code when the response comes, and the frame
loop saw a press up to a frame after it. The lag was measured first
([Results](#response-rules-the-lag-v050)).

| Question | Decision | Why |
|---|---|---|
| A callback or a rule | A rule: choices with a code each, a window, a fire count; armed by the frame thread, tried by the reader thread | A rule is data that the player lowers from the definition and `ydev_rule_open()` checks. A callback is user code on an elevated thread that holds the device's next read. A program that needs more calls `ydev_rule_input()` from a sink of its own |
| Where it lives | `ysp/device.h`; the glue to the collector (`yrsp_rule_*`) in `ysp/response.h`, outside its include guard | `ysp/response.h` is pure computation (no threads, no OS calls); the rule needs a lock and writes to an output. `ysp/device.h` has the reader thread, the output's lock and the records. The glue reads the collector's state, so the collector's header owns it, as `ysp/device.h` owns its `ysp/screen.h` glue |
| Where it runs | On the reader thread, after the event's time is mapped and before the sink | The sink only queues (`yscr_push_input()` 1.9 to 2.6 us); the code is the write that the gap is about |
| Write on the reader or hand it to a worker | On the reader | A worker adds its wake: most of `ydev_out_pulse()`'s 5.3 to 8.7 us (p50, v0.2.0) was the worker's wake. The reader's next read waits for the write (about 0.4 ms over USB); the events keep their device times |
| The lock | One lock per rule. The fire is claimed under it; the write is made outside it, under the output's lock | No lock is taken inside another, so the rule cannot deadlock with the screen's trigger worker or the frame loop's own writes. The fire count stays exact with two producers (a box and a sink of your own). Atomics would save about 100 ns beside a 0.4 ms USB write |
| Which time | The event's t (the device's mapped time), against `[from, until)` | The collector classifies a press by its t; the same comparison gives the same class. A report read late keeps its time |
| Which presses | A PRESS without REPEAT; the first choice that matches; at most `max_fires` per arm (0 = 1) | jsPsych's default: the first response ends the trial. ysp/response.h's R1. R2 (a press of a control already down) is not repeated: a box sends no repeats, and the fire count bounds the codes |
| Window from the collector | `[onset + min_rt, onset + duration)`, from the plan until the final onset; closed after a response ended the collector's window, not at its deadline | The collector counts a press stamped before the deadline and read after it, so its code goes too. A plan is known before the frame is shown, so the window is open before any valid press |
| The record | `YDEV_REC_OUT` with `YDEV_OUT_RULE`, the press's t in `i64[3]` | The payload has no free field. A RULE write has no flip deadline and no board ticks, the other uses of `i64[3]`. Write start minus press is `i64[0] - i64[3]`, as deadline to write is for FLIP |
| A code that the final classification does not match (user decision, 2026-10-21) | `ydev_rule_fires()` keeps each fire of the arm; `yrsp_rule_sent()` gives them to the collector, and the result flags `YRSP_R_SENT_MISMATCH` | The rule decides on the window it has at the press; a final onset a frame later can make that press an anticipation. The code is in the EEG, so the trial's row must say so. A flag in `rsp_flags`, not a new column: the row already has the result's flags, and the files' columns stay the same |
| Info for the frame thread | `ydev_rule_get()`: the arm's fire count, the last fire's press, code, result and write times; a write that ends after a re-arm does not touch the new arm's info | The data row needs the code and its lag; a late write belongs to the trial before |
| Keys and raw mice | Not hooked | SDL's raw keyboard thread and the raw-mouse reader are `ysp/screen.h`'s. A keyboard is not a response box (ysp/screen.h, INPUT) |

### Match key escapes (v0.6.0)

Before v0.6.0 `ydev_port_key()` wrote each field as it was, and
`ydev_key_match()` ended each field at a `:`. A serial number with `:`
moved the fields, so its key matched the wrong device or none. The rules
are in [Reference: match keys](#reference-match-keys).

| Question | Decision | Why |
|---|---|---|
| Which escape | Percent-encoding: `%` and two hex digits | `docs/hid_design.md` 4.2 had chosen it for the planned `hid:` key, so both keys use one rule. It is common, and a reader can see it in a listing. A backslash would need a second escape in a rig profile's JSON |
| Which bytes | `%` and `:` (the grammar's own), a space, control bytes and bytes above 0x7E | A listing (`--list`, `list_ports()`) separates its columns with spaces, so a key with a space cannot be copied from it, and a trailing space cannot be seen. Invalid UTF-8 is not a JSON or Python string: `list_ports()` would fail on it. Valid UTF-8 above 0x7E is escaped too: that needs no UTF-8 check, and no USB serial number with such bytes is known. `"` and `\` stay: a JSON writer escapes them |
| `:` in the location | Not escaped: the location is the last field and runs to the end of the key | Every Linux location has a `:` (`1-1.4:1.0`, port and interface). An escape would change every Linux key in the rig profiles on disk |
| A Linux location with `:` | Compared whole: one interface | Before v0.6.0 the field ended at the `:`, so `1-1.4:1.0` matched `1-1.4:1.1`, and the two ports of an FT2232, which share one serial number, could not be told apart. A key that `ydev_port_key()` wrote is the same bytes as before and matches the same port |
| A location without `:` | Compared up to the key's first `:`: each interface on the port | A rig profile may hold `1-1.4` by hand, which matched before. A prefix rule (`1-1` matches `1-1.4`) was not chosen: a match key names one device |
| Compare encoded or decoded | Decoded, both keys | A hand-typed key may escape a byte that need not be escaped (`%41`) or use lower-case hex (`%3a`). The encoded forms would differ, and the key would not match |
| A bad escape (`%`, `%G1`) | The `%` is itself | `ydev_key_match()` returns a bool and has no message. A rule that always parses cannot make a typed key fail in a way that the user cannot see. `ydev_port_key()` never writes a bad escape |
| Case | ASCII only, after decoding | `tolower()` of a byte above 0x7F depends on the locale |
| A key longer than its buffer | Refused: -1 and an empty string, as before | A cut key names another device or none. The longest key is 300 characters (`YDEV_PORT_KEY_MAX` 301 with the NUL): a 63-byte serial number and a 31-byte location, each byte escaped. A key above 159 cannot be a `desc.key` or a rig profile's key (`YDEV_KEY_MAX` is unchanged: the handle's layout stays). The serial transport matches with a buffer of `YDEV_PORT_KEY_MAX`, so a shorter pattern still finds such a device |
| A field without its NUL | Read to its array's size minus 1 | `YDEV_PORT_KEY_MAX` rests on that bound. The `%s` of v0.5.2 read past the array |
| Version | Minor (0.6.0) | `ydev_port_key()` and `ydev_key_match()` are in the bindings' tables, and the key of some devices changes, so a rig profile key for such a device must be written again. A patch would let consumers take it without a check |

### Parallel keys and open reasons (v0.7.0)

Two gaps of [Run 3](hardware_runs.md). On Linux, `parallel:0x<BASE>`
opened `/dev/parport0` through ppdev and did not use the base: a rig with
a PCIe card at another base drove the wrong port, and nothing said so.
When an open failed, `ydev_wait_running()` said only "did not run in
time (state opening)".

| Question | Decision | Why |
|---|---|---|
| A base on Linux: open it or refuse it | Refuse it at `ydev_open()`, and name `parallel:/dev/parport<N>` | ysp/parallel.h's direct backend grants I/O to the calling thread only (`ioperm()`, `iopl()`); an `outb` from any other thread is SIGSEGV. This layer writes from the reader thread, the caller's threads, its trailing-edge worker and the screen's trigger worker. The direct backend also needs root, and above 0x400 `iopl(3)` opens every port to a typo. A map from the base to its ppdev device (`/proc/sys/dev/parport/parport<N>/base-addr`) was not built: no port here to check it on |
| A device path on Windows | Refuse it, and name `parallel:0x<BASE>` | InpOut takes a base only: the path was dropped and 0x378 was written, the same fault the other way |
| A relative name on Linux (`parallel:LPT1`, `parallel:378`) | Refused at `ydev_open()`, with the same `parallel:/dev/parport<N>` hint; a device is an absolute path | ppdev's `open()` took the name relative to the working folder, so the open succeeded at `ydev_open()` and the user saw "open(LPT1): No such file or directory" only when the wait timed out. A Linux key that starts with `0x` gets the hint too, valid base or not |
| The base's form | `0x` and 1 to 4 hex digits, 0x1 to 0xFFFC; anything else refused | `strtoul()` stopped at the first wrong byte (`0x378x` was 0x378), and the `uint16_t` cast wrapped `0x10378` to 0x378. 0 names no port (ysp/parallel.h then opens the only one listed). The control register is base + 2, so a base above 0xFFFC wraps (the limit of `parallel_trigger --port`) |
| Where the key is refused | At `ydev_open()`, when the transport is `ydev_parallel_transport()`; its open refuses too | A key that can never open is a fault of the desc: `ydev_open()` returns false at once instead of a wait that times out. The open's own check covers a caller that wraps the transport |
| How the reason reaches the wait | The transport's open writes it into `found` when it returns NULL; the instance keeps the last one (`open_err`, under the lock) and clears it at a good open | `found` is already the open's text buffer, so the transport's signature stays. A transport that writes nothing gives the old message |
| The wait still times out | Yes: `YDEV_ERR_TIMEOUT`, state OPENING or LOST, the reason after a `:` | A failed open is not an end: the instance tries again every `retry_ns`, because the board can be plugged in later. The reason is the last try's, not a verdict |
| Which reasons | Serial: the `yser_open()` error (the port and the OS's text), "no listed serial port matches the key (N listed)", "the key port: names no port". Parallel: the `ypar_open()` error, or the key's refusal. Any transport: "the port failed during identify" when the port opened and then failed | Each is a different fix for the user: a missing module or group, a typed key, an unplugged board |
| Buffers | `err` 160 to 256 bytes, `open_err` 128 | The longest message (a 31-character role, a 127-character reason) fits whole; a test checks it. The instance is 61,616 bytes (GCC 12, x86-64), 224 more |
| Version | Minor (0.7.0) | The struct's layout changes, and a key that opened before is refused |

### Which port (v0.8.0)

An audit of v0.7.0 found five faults in how the serial transport picks a
port. With more than 32 listed ports, the open read past its 32-entry
list: `yser_list_ports()` returns the count, not what it wrote. A key
with empty fields (`serial:16C0:0483::`, or `serial:`, which matched
every port on this desktop) opened the first match in name order, with
no check. Each reopen ran the match again, so after a replug or a loss a
wildcard key could attach the role to the other identical board. The
port opened without `exclusive`: two `yser_open()` calls with one desc
both succeeded on a pseudo-terminal, so two roles with one key would
each read part of the bytes. Each port without USB identity had the key
`serial:0000:0000::` (`/dev/ttyS0` and `/dev/ttyS1` here, every port on
macOS).

| Question | Decision | Why |
|---|---|---|
| More than 32 ports | The open lists into 32 entries on the reader's stack; when the count is larger, it allocates that many and lists again. A port that came between the two calls is not in the list | A clamp to 32 would hide the ports after the 32nd. The usual machine lists a handful, so the usual open does not allocate. `yser_list_ports()` allocates anyway, so "nothing allocates after `ydev_open()`" was not true of the open before either; the read loop still does not allocate |
| A key that matches two or more ports | Refused. The reason lists each port's full key and name, comma-separated, each whole or not at all, then "and N more". The instance stays OPENING and tries again every `retry_ns` | `ysp/net.h` refuses an ambiguous inlet key the same way. Name order chose the board, so the data could come from the wrong one with no sign. The full keys let the user copy one. A cut key would name another device or none. A second board can be unplugged, so the refusal is not final |
| A key with empty fields that matches one port | Opens it | Most rigs have one board of each kind. `serial:16C0:0483::` is the easy way to say "the Teensy on this computer", and stays valid until a second one is plugged in |
| What the pin holds | `serial:<vid>:<pid>:<serial>:` when that serial number matches one listed port; else the full key, with the location | The serial number follows the board into another USB socket, and a replug into another socket is common. A board without a serial number, or the two ports of an FT2232 (one serial number), are told apart only by the location, so the pin keeps it |
| When the pin is set | At the first open that reaches RUNNING. It stays until `ydev_open()` again | A port that failed identify did not prove which device it is. A board swapped in during a session is another device: close and open the instance to take it |
| What the pin cannot tell | A board without a serial number that moves to another socket in mid-session is not taken again until a close and an open. A board with the same constant serial number (a CP210x's default `0001`) swapped in after a loss is taken without a message | The location is that board's only identity. The serial number is the only identity that a listing gives for a board in another socket, so two boards that share it look the same |
| A key with a pin that matches two ports | Refused: "the device that ran first (`<pin>`) matches N listed ports: unplug the others, or close and open the instance: ..." | Only boards that share a serial number get here. In mid-session a new key does not help, because the instance keeps its key and its pin |
| Another board that matches the key | Not opened. The reason says "the device that ran first (pin) is not listed; other ports match the key, not taken: ..." | A silent switch puts another device's events under the role. The reason tells the user what the instance sees |
| Two instances, one port | `yser_desc.exclusive` on every open. In one process, a list of held ports refuses a second instance before the OS is asked, with the holder's role in the reason | `exclusive` is `TIOCEXCL` on Linux and macOS, with `flock()` on macOS (ysp/serial.h v0.6.3); a Windows port is always exclusive, so there the second open failed with "Access is denied" and retried for ever. Root on Linux passes `TIOCEXCL`. The OS's text does not name the role |
| Another program holds the port | On Linux and macOS, an open that fails with `EBUSY` (`TIOCEXCL`) or, on macOS, `EWOULDBLOCK` (the `flock()`) adds "the port is held by another program (a serial monitor, an uploader) or handle: close it" to the OS's text, and is logged as a refusal | "Device or resource busy" does not say what to do. `errno` is read right after `yser_open()` returns, and is cleared before it. Windows gives "Access is denied" without a hint: that text also comes for other faults |
| A wrapped transport that closes the port itself | The serial transport's open releases a hold that the instance still has | The instance opens only without a connection, so a hold at that time is stale. Before this, a wrapper whose close called `yser_close()` went LOST and then found the port "held by role" itself at each retry |
| Where the held list lives | Static in the implementation, behind its own lock (a pthread mutex, an SRWLOCK on Windows). An instance leaves it when its port closes | No allocation, no limit: each instance links itself. Each copy of the implementation has its own list (`ysp.rigfile`'s copy never opens a device); the OS's exclusive covers the rest |
| A port without USB identity | `ydev_port_key()` writes `port:<name>`; `-1` and `""` without a name | Every such port had one key, so `serial:0000:0000::` matched all of them. A name is all that tells them apart. The name stays as it is (no escapes): `port:` keys compare the name exactly, as before |
| macOS USB identity | Not done. A `serial:` key matches no macOS port; give `port:/dev/cu.<name>` | `ysp/serial.h` lists names only on macOS, because IOKit would link two frameworks into every implementation. Its FTDI and Apple names carry the serial number |
| What the open records | `ydev_stats` gives `found` (the OS name, now 128 bytes), `port_key` (the full key, escaped), `serial_number`, `location` and `pin`; TEXT records `port`, `key` and, at the first RUNNING, `pin` | The player's session rows need the device's identity, not only a port name a replug changes. One record cut a key |
| A long TEXT | More records of one word. Each holds 38 minus the word's length characters of text, at most 34 (`refused` 31, `ident` 33, the others 34; v0.9.0: 36 minus, see [Text numbers](#text-numbers-v090)). A full record continues the text, and a shorter one ends it: a text whose length is a multiple of that gets an empty last record | A record holds 39 characters. Without an end mark, two texts of one word in a row (two refusals) would read as one. `mark` records keep their old form (34 characters each, no end record): each mark follows its own `YDEV_REC_OUT` record, which ends the one before |
| A refusal in the log | A TEXT `refused ...` set for an ambiguous key, another board and a held port: once while the reason stays, and again after any other failed open's reason | In mid-session nobody calls `ydev_wait_running()`, so a LOST role's reason must be in the data. Once, because a retry comes every second. After another reason (the board unplugged, then a second one plugged in), the refusal is news again |
| The stats' copy each step | The whole `ydev_stats` (1120 bytes, 352 before), under the instance's lock, as before | The strings change only at an open, so a copy of the first 192 bytes would do at each step. Measured (below, `examples/device/bench.c`): it saves 8 to 10 ns a step on a P-core and 32 ns on an E-core. A step comes with each read, so a device that sends 1000 bytes a second costs at most about 32 us a second of the reader thread, not of the frame loop. A flag that each writer of the strings must set is not worth that |
| Buffers | `open_err` 128 to 512 bytes, `err` 256 to 640 | An ambiguous key's reason lists ports. The instance is 64,768 bytes (GCC 12, x86-64), 3,152 more |
| Version | Minor (0.8.0) | The struct's layout changes, and keys that opened before are refused: an ambiguous key, a second instance on one port, `serial:0000:0000::` |

### Text numbers (v0.9.0)

The player's review of its box texts (docs/player.md, "A ring loss")
found that a reader of the ring cannot tell a text with a refused record
from a whole one. A full ring refuses a record and counts it, and the
next drain puts a LOSS record first. But the LOSS record's place does not
say where the gap is. A producer that has a ticket and has not written
its record stops the drain there while the ring holds later records
(ysp/rt.h, "A STALLED PRODUCER STALLS THE DRAIN"). A refused push frees
its claim before it adds to the count, so a drain can give records pushed
after the refusal and no LOSS. So a v0.8.0 text could lose a middle
record and read as whole.

| Question | Decision | Why |
|---|---|---|
| What a reader needs | The text each record is part of, and the record's place in it | A reader then joins only a text's records in order, and a skipped index, a first index above 0 or a missing end is a refused record, wherever the LOSS falls. The numbers of one instance's texts are consecutive from 0, so a skipped number is a text lost whole. A text lost after the last one that came is not seen |
| Where the numbers go | `u.bytes[YDEV_TEXT_NO]` (38), the text's number: the instance's count of texts, modulo 256; `u.bytes[YDEV_TEXT_PIECE]` (39), the record's index in its text, from 0. The string's NUL is at `u.text[37]` at the latest | Every header field of the record is in use: `seq` is the ring's, `tid` the thread, `t_ns` the time, `source` and `kind` the record's type, `aux` `desc.device`. Two payload bytes are the smallest change: a record holds two characters fewer |
| The cost | Each record holds 36 minus the word's length characters (`key` and `pin` 33, `port` and `role` 32, `ident` 31, `refused` 29, `xid mode` 28); v0.8.0 held 38 minus, at most 34. A 300-character key takes 10 records, not 9 | The records come at an open, not in a trial |
| 8 bits each | Enough | The longest text is `refused` with `open_err` (512 bytes): 18 records. One open writes 3 to 5 texts (`port`, `key`, `ident`, a `refused` when the reason changes, `pin` at the first RUNNING; `role` once an instance), so a number repeats after 50 to 85 opens. A reader is wrong only after 256 texts lost in a row: it counts them as none, and a text whose end is lost could join the 256th after it. That is every record of 50 or more opens, far past what a loss of a few records does |
| No atomic | `text_no` is a plain byte | One thread writes texts at a time: `ydev_open()` before the reader starts, then the reader (or the caller's `ydev_poll()` in manual mode) |
| `mark` records | Unchanged: 34 characters each, no number | They come from the caller's thread between the reader's records, and the OUT record before them ties them to their write |
| Version | Minor (0.9.0) | The record's format changes, and `ydev_device` grows by `text_no`: 64,776 bytes, 8 more than v0.8.0 (GCC 12.2, x86-64) |

### The clock before the look (v0.9.1)

ysp/eye.h 0.10.0 found a wait that read the state, then the clock. A
caller that the OS preempted between the two reads saw a clock past the
deadline and returned a timeout. During the stall the state can become
final, so the wait reported TIMEOUT for a device that ran before the
caller looked again. `ydev_wait_running()` had the same order, and three
deadlines of the reader had it too.

| Question | Decision | Why |
|---|---|---|
| The rule | Read the clock, then look. The timeout comes from the clock read before the look | A stall after the look then moves only the next clock read. The next look sees a state that became final in the stall. The rule of ysp/eye.h 0.10.0 |
| `ydev_wait_running()` | The clock before each look at the state; TIMEOUT when that clock was at or past the end and the look found no final state | The wait can end one look after its deadline. With the reader thread that look is a `ydev_state()`. In manual mode it is a `ydev_poll()`, which can be a whole open with identify when `retry_ns` has passed: about 1.5 s (three 500 ms tries), and an XID box adds up to 1.5 s for its three detail queries |
| `desc.now` | Unchanged: a poll that does not move the caller's clock gives TIMEOUT. The second clock read, after the look, only checks this | A virtual clock that stands still never reaches the end. A stall moves that clock, so it does not give a false TIMEOUT |
| Identify's reads | The clock before each read; a read starts with at most the time left (at most 10 ms), and a read that starts at or past the end is the last (timeout 0) | A reader stalled after an empty read gave up on the answer that came in the stall. It asked again. After three such stalls the device was FAILED as a wrong one, with no retry. The cost: a try is about 10 ms shorter, as its last read stops at the end (v0.9.0's last 10 ms read ran up to 11 ms past it). An answer that comes in that margin costs one more query |
| Identify's try | Ends when a gather finds nothing, or when the clock before the gather was at or past the try's end | A stall after bytes that were not the answer ended the try without a look for the answer |
| Silence | SILENT when no byte came for `silent_ns` before the start of an empty read | The clock after the read included a stall, so a device that sent in the stall was LOST. LOST now comes up to one read timeout later (20 ms by default) |
| The Python binding | `wait_running()` waits in 50 ms slices and takes the GIL back after each; it picks the last slice by the clock before the slice | It read the clock after the slice, which counts the wait for the GIL: a thread that held the GIL past the wait's end made it return `False` for a device that ran meanwhile. `ysp-eye` 0.11.0.1 has the same fix |
| The cost | With `silent_ns` on, one more clock read per reader read that returns bytes (none more per empty read); one more per identify gather | A clock read is tens of ns; a read waits up to 20 ms |
| Version | Patch (0.9.1) | No API or layout change |

### A FAILED device's reason (v0.9.2)

CI (Windows, Python bindings) failed `test_wrong_device_fails`:
`wait_running(5.0)` raised `Error(STATE)` with "the device did not run in
time (state opening)", not "did not answer as a line device". The
binding waits in 50 ms slices, so it calls `ydev_wait_running()` about
100 times in 5 s. The reader wrote its message under the lock, then
published FAILED at the end of its step. A slice that looked between the
two saw OPENING; when its deadline had passed, it wrote its TIMEOUT
message over the reason. The next slice saw FAILED, kept the message
there, and returned `YDEV_ERR_STATE`. The race is in every version from
v0.3.0, which added the wait. `ysp/net.h` 0.4.2 has the same fix.

| Question | Decision | Why |
|---|---|---|
| The reader | Writes its message and the published state (`snap.state`) in one hold of the lock, after the FAILED record | A wait sees the reason and FAILED together, or neither |
| The wait's message | Goes by the published state, read under the lock when the message is written, not by the state of the wait's look. A wait that ends after FAILED returns `YDEV_ERR_STATE` and keeps the reason, also on its TIMEOUT path | A wait that looked before FAILED and wrote its message after it put TIMEOUT over the reason. The device is FAILED when the wait returns, so `YDEV_ERR_STATE` is the state the caller then sees |
| A field for the reason | Not added | The one hold makes `err` correct; a second 640-byte field changes `ydev_device`'s layout (a minor version) for no gain |
| Version | Patch (0.9.2) | No API or layout change |

### A FAILED device's snapshot (v0.9.3)

v0.9.2 published only `snap.state` with the message. The reader
publishes the whole snapshot at the end of its step, so until then
`ydev_get_stats()` gave FAILED with the stats of the last publish: before
the first publish, an empty `port_key`, while `ydev_error()` named the
port. No clock read or callback comes between the two, so only a reader
on another thread that is preempted there shows it to a caller.

| Question | Decision | Why |
|---|---|---|
| The FAILED snapshot | The reader copies its whole stats (`dev->snap = dev->st`, the fit read first) in the hold of the lock that writes the message | The stats then agree with the message and the state. It is what the step's publish writes, earlier |
| Version | Patch (0.9.3) | No API or layout change |

## Results

On 2026-10-08, MSVC 19.44 and MinGW-w64 gcc 16.1 on Windows 11, gcc 11.4
on WSL2. "Event t minus edge" is the mapped time minus the true host time
of the simulated edge.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c`, 373 checks | Pass on all three compilers, also under ThreadSanitizer, ASan and UBSan on WSL2 |
| LINE board, native USB (125 us microframe, 50 us tail), 30 ppm, counter wrapping | 10 to 30 s: +6.0 to +15.1 us; unplugged at 30 s for 3 s with a clock reset; 43 to 60 s: +5.4 to +13.6 us. States OPENING, RUNNING, LOST, RUNNING, CLOSED; one GAP of 3.03 s; 522 queries, 522 answers; fit +29.67 ppm, widest bracket 211 us |
| XID box, a press every 2 to 4 s behind a 16 ms latency timer, -50 ppm | from 10 s: -972 to +852 us; from 120 s: -972 to +481 us (an event lies anywhere in its 1 ms tick, hence the -1 ms); 2768 queries, all answered, none refused; `unc_us` 1428 |
| Photodiode frame, 1 ms USB frame, no queries | +6.0 to +100.8 us |
| Silence 3 s | LOST after 2 s, RUNNING again |
| A device that does not identify | FAILED after 1.5 s, not opened again |
| An edge stamped 60 ms ahead | Clamped to its read time, counted once |
| The reader thread on the real clock, 1.2 s | 20 events, 12 queries, CLOSED after stop |
| `tests/loopback/device_loopback.c` on a socat pty pair (WSL2) | The serial transport: identified, 120 of 120 edges, the 100 after the first second within 229 us of their stamps, 55 queries answered; socat killed: LOST in 10 ms |
| `photodiode_check --list` (`examples/device/photodiode_check.c`) on the development laptop | "no serial ports" (none attached) |
| Mutants (`tests/mutate/device.toml`) | 11 of 12 caught; `dev-11` (an answer matched to any query) is equivalent here, because the simulated boards answer each query before the next. The first run missed `dev-10` (no clamp; `test_clamp` added) and `dev-12` (the uncertainty bound was too loose) |

On 2026-10-22 the reader-thread case (`test_thread`) failed in 1 of 10
runs with 128 busy threads on 16 logical processors: after 1.2 s the
reader had fewer than 15 events and 8 queries. The header was right. The
case now waits after the 1.2 s until it has 15 events and 8 queries. The
reader's calls to the simulated board bound the wait: it fails, with its
own message, after 5000 more calls, which are at least 5 s of the
reader's time. Mutant `ld-01` (no queries by default) checks it.
After the change: 0 of 30 runs failed under the same load (MSVC Debug,
ctest). The wait also ends when the device is not running, so a mutant
that never opens fails at once (`dev-09` timed out at 120 s before).
The rule race case (`test_rule_race`) did not fail in 18 runs under the
same load. It made 515 to 599 arms in its 600 ms, against a limit of 51,
so it did not change.

### Outputs (v0.2.0)

On 2026-10-08, MSVC 19.44 (Release) on Windows 11 for the numbers, under
`psy-guard.sh time` (load 18 %, on AC); MinGW-w64 gcc 16.1 and gcc 11.4
on WSL2 for the checks.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c`, 853 checks | Pass on MSVC, MinGW and WSL2 (C99, C11), also under ThreadSanitizer, ASan and UBSan on WSL2 |
| Bytes per family, virtual clock | TriggerBox `00 05 07 00 09 03 00 FF` for open, set 5, pulse 7, its 0, pulse 9, set 3 (cancels the 0), stop; BioSemi and MMBT-S at P one byte per code, a 2 ms request refused; MMBT-S at S and the parallel port host-timed; DTR and RTS: low at the open, only the changed line; XID `mp` once per width, `mh` low byte first; line `o 5`, `p 1 2000` |
| Records | A pulse and its TRAILING record share a number; TRAILING times its own write and gives the host width; REPLACED, a set's cancel, FAILED (bad code, write error, not running), MARK text, FLIP with the deadline, FLUSHED at the stop |
| Line board reports | 20 of 20 "O" reports, mapped within 100 us of the board's true change |
| Trailing edge on the worker, fake transport, 2 ms pulses 3 to 7 ms apart, 3 runs of 300 | Width minus 2 ms: p50 +0.7 to +1.3 us, p95 +1.1 to +2.7, p99 +3.3 to +13.4, max +15.6 to +454 us. Trailing write minus its deadline: p50 0.4 to 0.7 us, p99 1.7 to 4.5 us. No pulse short. Worker TIME_CRITICAL |
| The same test 20 times on a loaded machine (other workers' builds, not under the guard) | In 2 runs one trailing edge was still pending when the next pulse came (3 to 7 ms after the last, so the worker was at least 1 ms late), and the next pulse moved it (REPLACED). The test checks the contract (each pulse ends, or the next one moves its end; none is short), not that the worker is never late |
| Cost of `ydev_out_pulse()` on the caller | p50 5.3 to 8.7 us, p99 28 to 60 us, max 5.5 ms once (the caller's thread, not elevated); the bracket of the fake write 0.3 to 0.6 us. Most of the call is the worker's wake-up (`yrt_worker_submit`) |
| `examples/device/trigger_flip.c`, simulated display, 600 triggers | 600 written; write start minus the planned vblank p50 4.3 us, p99 9.5 us, max 594 us (the screen's worker, its lock and the output lock) |
| `tests/loopback/device_loopback.c` on a socat pty pair (WSL2) | The serial transport's outputs: 20 `o` codes written, 20 reports back, the worst 718 us after its write |
| `device_out_latency --sim`, 100 pulses: DTR into a board | measured median 577 us, p95 983 us; the model's truth median 556 us, p95 949 us; the input's own `unc_us` median 142 us |
| `device_out_latency --sim --self`, 100 pulses | measured median 122 us, p95 187 us; truth 87 and 141 us; the board's "O" reports median 121 us |
| Mutants (`tests/mutate/device.toml`) | 24 of 25 caught; `dev-11` equivalent as before. All 13 output mutants (`dev-13` to `dev-25`) caught on the first run |
| Firmware (`firmware/ysp_line/` with `o`, `p`, `O`) | Compiles with arduino-cli 1.5.1 for `teensy41`, `teensy40` and `rpipico`, and in analog mode with three outputs for `teensy41` and `rpipico`. Not run on a board |

The simulated latencies check the procedure, not a device: measured minus
truth is +21 to +46 us, inside the input's stated uncertainty (142 to 202 us).

### Host-timed pulses on a Teensy 4.0 (v0.3.1)

The first real device on this layer's outputs: the echo board of
docs/serial.md (Teensy 4.0, `firmware/ysp_echo` version 2, Windows'
`usbser.sys`, COM3), which stamps each byte it receives and each change
of DTR and RTS. It is not a trigger box: the edge is the board's receive
time. `tests/compare/serial_pulse/device_pulse.c` opens an output
instance on a transport over a `yser_port` it owns, so it can read the
board's reports on the same port, and calls `ydev_out_pulse()`; the
instance's own worker (TIME_CRITICAL) writes the trailing edge.
`pulse_stats.py` computes the numbers. 2026-10-12, 11:43 to 11:57,
Windows 11, i7-1360P, AC power, under the timing guard, in the session
of docs/serial.md "Results with v0.6.1" (with the load of "The DTR call
tail" on the machine). MSVC 2022 /O2; v0.3.0 (with ysp/serial.h 0.6.0)
and v0.3.1 built from the same bench source. 200 pulses per cell, 50 to
150 ms apart.

Missed: 0 of 2400.

Width error (board width minus requested), microseconds:

| Family | Width | v0.3.0 median (p5 / p95 / p99) | v0.3.1 median (p5 / p95 / p99) |
|---|---|---|---|
| TriggerBox (a byte; the MMBT-S at S is the same path) | 1 ms | +352 (+181 / +537 / +628) | -65 (-137 / -6 / +87) |
| | 5 ms | +401 (+205 / +582 / +625) | -47 (-149 / +18 / +60) |
| LINES, DTR | 1 ms | +350 (+165 / +1474 / +2694) | -29 (-55 / +65 / +664) |
| | 5 ms | +354 (+177 / +1366 / +4168) | -16 (-45 / +7 / +18) |
| LINES, RTS | 1 ms | +363 (+182 / +1195 / +3030) | -34 (-72 / +503 / +4163) |
| | 5 ms | +379 (+190 / +970 / +2948) | -27 (-71 / +11 / +33) |

Onset (the board's edge minus the time before `ydev_out_pulse()`),
median (p99): byte 212 us (342) in v0.3.1 against 242 us (362); DTR
88 us (153) against 115 us (160); RTS 116 us (187) against 140 us (205).
The rule does not touch the onset; the difference is within the spread
between cells. `ydev_out_pulse()` returned in 368 to 421 us median: the
call makes the leading write itself.

- The median error went from +0.35 to +0.40 ms to -65 to -16 us, as
  `yser_pulse()` did in ysp/serial.h 0.6.0 (-57 to -4 us in the same
  session). The p5 to p95 spread of a byte pulse went from about 0.36 ms
  to 0.13 to 0.17 ms.
- The 1 ms DTR and RTS p99 (+664 and +4163 us) are the DTR call tail of
  docs/serial.md: in this session 2 to 4 % of the line calls returned
  more than 1 ms late, and a trailing write waits for the leading call's
  return plus the hold. At 5 ms the p99 is +18 and +33 us.
- Not measured: a real TriggerBox, BioSemi, MMBT-S, XID box or line board
  (`p`), whose edge is an output pin, not a receive time; the parallel
  port (none here); an FTDI or other bridge. macOS: [the next
  section](#host-timed-pulses-on-macos-v051); Linux: [Host-timed pulses on
  Linux (v0.5.2)](#host-timed-pulses-on-linux-v052). The device-timed families (XID, line board, BioSemi, MMBT-S at P) do not
  use the rule.

### Host-timed pulses on macOS (v0.5.1)

The same board and bench on a Mac: the Teensy 4.0 echo board on
`AppleUSBACMData`, an M2 Mac mini, macOS 27.0.1, AC power, Apple clang 21
`-O2`, 2026-11-05 13:41 to 13:46 EST, the 1-minute load 1.07 and 1.13
before the two runs. These are the conditions of docs/serial.md's [macOS
with the Teensy 4.0 echo board](serial.md#macos-with-the-teensy-40-echo-board-2026-11-05),
whose script (`tests/compare/serial_macos.sh`) ran this step too.
`device_pulse.c` now builds on POSIX. v0.5.1 with ysp/serial.h 0.6.3. Two
runs in opposite orders, 200 pulses per cell, at 1 and 5 ms; the cell
medians of the two runs agree within 6 us, so they are pooled. The
instance's worker got `YRT_POLICY_TIME_CONSTRAINT`. Summaries:
`tests/compare/serial_pulse/results/2026-11-05-teensy40-macos/`.

Missed: 0 of 2400.

Width error (board width minus requested), 400 pulses per cell,
microseconds:

| Family | Width | Median (p5 / p95 / p99 / max) | Windows v0.3.1, median (p5 / p95 / p99) |
|---|---|---|---|
| TriggerBox (a byte) | 1 ms | -37 (-114 / -7 / +1 / +8) | -65 (-137 / -6 / +87) |
| | 5 ms | -31 (-92 / -6 / 0 / +17) | -47 (-149 / +18 / +60) |
| LINES, DTR | 1 ms | -19 (-69 / 0 / +6 / +12) | -29 (-55 / +65 / +664) |
| | 5 ms | -20 (-59 / 0 / +9 / +39) | -16 (-45 / +7 / +18) |
| LINES, RTS | 1 ms | -19 (-59 / -1 / +8 / +11) | -34 (-72 / +503 / +4163) |
| | 5 ms | -21 (-62 / 0 / +12 / +13) | -27 (-71 / +11 / +33) |

Onset (the board's edge minus the time before `ydev_out_pulse()`), median
(p99): byte 101 us (217), DTR 94 us (179), RTS 94 us (192). On Windows:
212 (342), 88 (153) and 116 (187). `ydev_out_pulse()` returned in 59 us
median (p99 129) for a byte and 197 to 198 us (p99 348 to 376) for a line:
the call makes the leading write itself, and on this driver a `write()`
returns before the transfer (docs/serial.md). The fit's bound was 65 to
97 us.

- **Every width is within -0.16 to +0.04 ms of the request** (min to max,
  2400 pulses), and p99 is at most +12 us. On Windows the p99 of the line
  pulses reached +0.66 and +4.2 ms at 1 ms. That tail was the DTR call tail
  of docs/serial.md, which came with a load on that machine; this run was
  quiet. So the difference in the tail is partly conditions, and this data
  cannot say how much is the driver.
- **The worker is why the width is right on macOS.** A width that a
  caller's own thread times on macOS is a quarter to a half of its sleep
  too long, because the kernel coalesces the timers of unprivileged
  threads ([The wait on a normal
  thread](serial.md#the-wait-on-a-normal-thread)). The instance's worker
  runs at `TIME_CONSTRAINT`, and its trailing edges are on time.
- **The byte arrives about 110 us sooner than on Windows** (101 against
  212 us median), as in docs/serial.md: `write()` returns at once and the
  bulk transfer follows. DTR and RTS arrive at the same time as on
  Windows, within 6 to 22 us at the median.
- Not measured, as before: a real TriggerBox, BioSemi, MMBT-S, XID box or
  line board (`p`) and an FTDI bridge. Linux: [Host-timed pulses on Linux
  (v0.5.2)](#host-timed-pulses-on-linux-v052).

With ysp/rt.h 0.10.1 (2026-11-05, 14:41 to 14:45 EST, the same Mac and
board, 1-minute load 1.54 and 1.33 before the two runs; Spotlight's
`corespotlightd` at 39 % of a core before the second): 0 of 2400 missed.
Width error, median (p5 / p99 / max), microseconds:

| Family | 1 ms | 5 ms |
|---|---|---|
| TriggerBox (a byte) | -20 (-81 / +1 / +5) | -23 (-86 / +13 / +25) |
| LINES, DTR | -8 (-47 / +10 / +15) | -8 (-59 / +15 / +68) |
| LINES, RTS | -9 (-74 / +12 / +16) | -10 (-80 / +12 / +19) |

Onset, median (p99): byte 91 us (202), DTR 82 us (204), RTS 84 us (245).
`ydev_out_pulse()` returned in 59 us median for a byte and 181 to 185 us
for a line. The instance worker's wait was right with 0.10.0 already (it
runs at TIME_CONSTRAINT, which ysp/rt.h 0.10.1 leaves on `nanosleep()`),
so this run checks that the change did not make it worse. It did not:
every p99 is under +16 us, and the medians are 8 to 17 us closer to 0.
The two runs of 0.10.1 differed by up to 12.5 us in a cell (those of
0.10.0 by up to 6 us), so the shift is about the size of the spread
between runs; the worker's wait did not change. Summaries:
`tests/compare/serial_pulse/results/2026-11-05-teensy40-macos-rt0101/`.

### Response rules: the lag (v0.5.0)

`examples/device/response_lag.c` (`device_response_lag`), MSVC 19.44 /O2
(`msvc-full`, Release), Windows 11, i7-1360P, AC power, under
`psy-guard.sh time` (load 7 % before, 1 % after), 2026-10-21. No serial
device was attached, so both ends are in-process: a line-protocol box on a
fake transport, read by a `ysp/device.h` reader thread, presses every 80
to 180 ms; two in-process TriggerBoxes take the codes. The input reaches
the frame loop through `ysp/screen.h`'s input bridge (a 320 x 200 window
open for it), and the loop runs on the simulated 60 Hz display (16.667 ms
between `yscr_begin()` returns, p5 to p95). Before: the tool's first
version built on main (f2fb5f3), frame loop only. After: this version,
both paths for each press.

Press stamp to write start, in microseconds:

| Path | n | min | p5 | p50 | p95 | p99 | max | mean |
|---|---|---|---|---|---|---|---|---|
| Frame loop, before | 600 | 21 | 977 | 8785 | 15898 | 16618 | 16667 | 8706 |
| Frame loop, after | 600 | 54 | 1054 | 8713 | 15962 | 16588 | 16680 | 8601 |
| Rule, after | 600 | 1.9 | 2.7 | 5.2 | 15.4 | 19.3 | 38.7 | 7.1 |

- The frame loop's lag is the press's phase in the frame: flat from 0
  to one period. It did not change with the rule beside it (a run
  without the rule: p50 8059 us, max 16659 us).
- The rule's lag is the decode, the rule's lock, the output's lock and
  the clock reads. A real box adds its USB delivery before the stamp (a
  board's own time, mapped, is earlier still) and the write itself after
  the start (about 0.4 ms over USB CDC, the code arriving about 0.2 ms
  after the start: [Host-timed pulses](#host-timed-pulses-on-a-teensy-40-v031));
  both are the same on either path.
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

Checks: `tests/adapt/device_test.c` 1951 checks pass (1819 before) with MinGW-w64 gcc
16.1 (`-Werror`), MSVC 19.44 (`msvc-full`), and gcc 11.4 on WSL2, also
under ThreadSanitizer (the race part: about 570 arms, 1140 fires from 4
threads, each fire one RULE record, records in write order, never more
than 2 fires an arm); `tests/compile/device.c` names every new entry point
and the glue by type, as C99, C11 and C++17; `response_lag --sim` checks
one write per press on each path, the RULE records, and no row with
`YRSP_R_SENT_MISMATCH`. Mutants `rule-01` to `rule-18` caught, 18 of 18,
and `dev-22`, whose anchor moved.

### Host-timed pulses on Linux (v0.5.2)

The same bench (`device_pulse.c`, which now builds on POSIX), the same
board on Linux's `cdc_acm`, 2026-10-12 15:02 to 15:06: Debian 12, kernel
6.11 liquorix, Intel Core i5-14500, idle desktop, ysp/serial.h with v0.6.1's code. The
instance's worker ran SCHED_FIFO 1 under the `rtprio` grant of 50. Two
runs in opposite orders, 200 pulses per cell; 0 of 2400 missed. Summary
and conditions: `tests/compare/serial_pulse/results/2026-10-12-teensy40-linux/`.

Width error, 400 pulses per cell, microseconds, median (p5 / p95 / p99):

| Family | Width | Linux, v0.5.2 | Windows, v0.3.1 (above) |
|---|---|---|---|
| TriggerBox (a byte) | 1 ms | 0.0 (-30 / +13 / +31) | -65 (-137 / -6 / +87) |
| | 5 ms | +0.1 (-26 / +22 / +39) | -47 (-149 / +18 / +60) |
| LINES, DTR | 1 ms | -1.0 (-6 / +3 / +7) | -29 (-55 / +65 / +664) |
| | 5 ms | -0.9 (-6 / +3 / +6) | -16 (-45 / +7 / +18) |
| LINES, RTS | 1 ms | -1.0 (-4 / +3 / +6) | -34 (-72 / +503 / +4163) |
| | 5 ms | -0.9 (-5 / +3 / +6) | -27 (-71 / +11 / +33) |

Onset, median (p99): byte 52 us (69), DTR 25 us (34), RTS 26 us (33).
`ydev_out_pulse()` returned in 14 us median for a byte and 54 us for a
line (the call makes the leading write or line change itself).

- On Linux a byte write returns before the byte reaches the board, and a
  DTR or RTS call returns after its edge (docs/serial.md, "Results on
  Linux (v0.6.1)"). The rule times the width from the leading call's
  start, so both families come out within 1 us of the request at the
  median, and the line pulses within 7 us at p99.
- The Windows DTR and RTS call tail is not here: the longest pulse error
  was +40 us (a byte), +20 us (DTR), +8 us (RTS).
- Two machines and two drivers: the Windows numbers carried a load on the
  machine (see above), and the Linux machine is a desktop. Compare each
  OS's rows with its own `ysp/serial.h` rows, not across.

`tests/loopback/device_loopback.c` passes on Linux on a pty pair from
`tests/loopback/pty_pair.py` (socat was not installed): identify, 130 of
131 edges arrived and the 110 after the first second mapped within
20.5 us of their board stamps, 20 outputs reported, LOST 0.03 s after
the hang-up. Under ThreadSanitizer (GCC 12;
run with `setarch -R`, because its ThreadSanitizer cannot map memory with
this kernel's address randomization) it reported a race on the test's
own stop flag, a `volatile int` between two threads; the flag is now
atomic and the run is clean.

### Match key escapes (v0.6.0)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-16. No device
with a special byte in its serial number was on hand: the checks use
`yser_port_info` fields that the test fills.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c` (`test_key_escapes()`) | 3596 checks pass, under ASan and UBSan (`setarch -R`). Keys without escaped bytes are the v0.5.2 bytes (Windows, Linux with `1-1.4:1.0`, empty serial number, ASCII punctuation). A serial number with `:`, `%`, a space, control bytes and UTF-8; a location with `%` and `:`. Patterns with lower-case hex, needless escapes and bad escapes. Interfaces 1.0 and 1.1 of one port told apart; `1-1.4` matches both. The longest key (300 characters) and the refusals at each limit (`YDEV_PORT_KEY_MAX - 1`, `YDEV_KEY_MAX`, a key of exactly 159 characters, each field's last byte). Each of the bytes 1 to 255 alone in the serial number and in the location |
| `tests/fuzz/device_key_fuzz.c` (new; ctest `device_key_fuzz_seeds`) | Any port fields and any pattern. Each key fits `YDEV_PORT_KEY_MAX`, holds bytes 0x21 to 0x7E only, has four separators besides the location's own `:`, matches itself and its serial field alone; a short buffer gives the same key or a refusal; a key without escaped bytes is the v0.5.2 key. Self-driven under ASan and UBSan: 20,000,000 inputs (seeds 1 and 2, 61 s and 52 s), no report. No libFuzzer run: no clang on this machine |
| Mutants (`tests/mutate/device.toml`) | `key-01` to `key-17`: 17 of 17 killed. `dev-08` and `dev-09` moved to the new code: `dev-08` killed, `dev-09` timed out (the simulated devices never match and each wait runs out), which counts as caught |
| Python `ysp-device` 0.6.0 | 25 tests pass (CPython 3.12) |

### Parallel keys and open reasons (v0.7.0)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-18. No parallel
port is on this machine, and no Windows build was possible.

| Check | Result |
|---|---|
| `tests/adapt/device_parallel_test.c` (new; ctest `test_device_parallel`, Windows and Linux) | 38 checks pass, also under ASan and UBSan (`setarch -R`). The base parse on every platform (`ydev__par_base()`): 11 bad bases (`0x`, `0x0`, `0xFFFD`, `0x10378`, `0x00378`, trailing bytes, non-hex) give -1, `0x1` to `0xFFFC` their value. Each bad base and a `port:` key refused at `ydev_open()`. Linux: `0x378`, `0XD010` and the bad bases refused with `parallel:/dev/parport<N>` in the message, and so are `LPT1`, `378`, `parport0` and `dev/parport0`; `/dev/parport1` taken and passed to ppdev; a missing device's `ypar_open()` error in the wait's message. The first version of this test failed 17 of its 20 checks on the v0.6.1 header (`ydev__par_key()` stubbed: it is new). The Windows checks (a path refused, `0x378` to `0xFFFC` taken, the base passed to InpOut) did not run; the parser alone, built with `-D_WIN32` as C99 and C++17, gave those results |
| `tests/adapt/device_test.c` | 3609 checks pass (13 new), also under ASan and UBSan. The serial transport's reasons on a virtual clock: a missing `port:` name, `port:` alone, a key that matches no listed port. The fake board's "unplugged" in OPENING and in LOST; no old reason after a good open; "the port failed during identify"; the longest message whole |
| `tests/compile/device.c`, new `tests/compile/device_parallel.cpp` | Build with `-Werror` as C11 and C++17 and pass. The second builds the parallel transport as C++, which no other target does |
| Mutants (`tests/mutate/device.toml`) | `par-01` to `par-09` (new test `device_parallel_linux`) and `rsn-01` to `rsn-07`: 16 of 16 killed. `dev-06`, `dev-25` to `dev-28`, `ovf-03`, `ovf-04` and `dev-thr-00`, whose code moved or is next to the change: 8 of 8 killed. The child of `test_thread_policy()` used to inherit the parent's failure count, so every earlier failure also failed "thread policy", and each `rsn-` mutant named that check first. The child now counts only its own checks; each `rsn-` mutant fails only the check written for it |
| Python `ysp-device` 0.7.0 | 25 tests pass (CPython 3.12); stubtest clean. `Device(family=PARALLEL, key="parallel:0x378")` raises `Error` with the message |

### A FAILED device's snapshot (v0.9.3)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-21. No real
serial device was opened.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c` (`test_fail_snapshot()`) | 3765 checks pass (5 new), also under ASan with UBSan and under ThreadSanitizer (`setarch -R`). Manual mode, a LINE board that does not identify; the test calls the reader's open step directly and reads `ydev_get_stats()` before the step's publish: FAILED, `found` set and named in `ydev_error()`, `port_key` and `last_rx_ns` equal to the reader's own. The old line (`fsn-01`) fails these checks |
| Compile checks | `tests/compile/device.c` and `device.cpp`: C99, C11 and C++17 with `-Werror` (ysp/device.h has no NO_THREADS build) |
| Mutants (`tests/mutate/device.toml`) | `fsn-01` (only the state published): killed. `fmg-01` re-anchored, killed; `fmg-02` killed. `--check`: 0 mismatches |
| Python `ysp-device` 0.9.3 | No binding code change. 26 tests pass (CPython 3.12); `gen_stubs.py --check` and stubtest (mypy 2.4.1) clean |

### A FAILED device's reason (v0.9.2)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-21 (load average
1.5 to 3). No real serial device was opened.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c` (`test_fail_message()`) | 3760 checks pass (12 new), also under ASan with UBSan and under ThreadSanitizer (`setarch -R`); 6 runs in a row pass. A LINE board that does not identify, the reader thread on the real clock; the reader's clock runs 100 ms ahead at each of its reads while the port is open, so identify gives up at once: the whole test took 4.9 s before and after the part was added. The reader's first clock read after its close (the FAILED record) waits at a gate. A `ydev_wait_running(0)` then gives TIMEOUT. A second wait looks (OPENING); its clock read after the look opens the gate, waits for FAILED, and returns the clock value of the look, so the wait ends on its TIMEOUT path: `YDEV_ERR_STATE` with "did not answer as a line device". A third wait gives the same at once (under 500 ms of its 1 s). With the v0.9.1 header, 3 checks fail with the CI message: "the device did not run in time (state opening)" |
| Compile checks | ctest `compile_device_c`, `compile_device_cxx`, `compile_device_parallel`, `test_device_parallel` and `device_key_fuzz_seeds` pass |
| Mutants (`tests/mutate/device.toml`) | `fmg-01` (the reader's old order: the message, then FAILED) and `fmg-02` (the wait's message by the state of its look): 2 of 2 killed. `dev-28` re-anchored, killed. `dev-27` (a FAILED wait waits out its timeout) now ends with the reason either way; the new under-500 ms check kills it. All 140: as expected (`dev-11` and `ovf-06` survive as before; `dev-09` ends at the test's timeout, a kill). `--check`: 0 mismatches |
| Python `ysp-device` 0.9.2 | No binding code change. 26 tests pass (CPython 3.12); `test_wrong_device_fails` alone 200 of 200 runs pass (about 1.5 s each); `gen_stubs.py --check` and stubtest (mypy 2.4.1) clean. These runs only show no regression: the race needs a slice to end between the reader's message and its published FAILED, and `device_test.c` is the reproduction |

### The clock before the look (v0.9.1)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-21, beside other
jobs (load average 8 to 10). No real serial device was opened.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c` | 3748 checks pass (17 new in `test_wait_stall`), also under ASan with UBSan and under ThreadSanitizer (`setarch -R`); 6 runs in a row pass. The wait: a reader thread on the real clock whose open waits at a gate; `desc.now`'s third read in the wait (after the first look) opens the gate and holds the caller until the reader reports RUNNING and the wait's 200 ms end has passed: RUNNING. Identify and silence in manual mode on the virtual clock: the first `desc.now` read after a read moves the clock 600 ms (an empty read; a read of a sync line sent before the answer) or 2.5 s (an empty read while RUNNING): one identity query, and RUNNING with 1 open |
| `tests/compile/device.c`, `device.cpp`, `device_parallel.cpp` | Build; ctest `compile_device_*`, `test_device_parallel` and `device_key_fuzz_seeds` pass |
| Mutants (`tests/mutate/device.toml`) | `wst-01` to `wst-04` (each deadline's clock read back after the look or the read): 4 of 4 killed. `dev-04` re-anchored, killed. All 138: as expected (`dev-11` and `ovf-06` survive as before; `dev-09` ends at the test's timeout, a kill). `--check`: 0 mismatches |
| Python `ysp-device` 0.9.1 | `wait_running()`'s slices (see above). 26 tests pass (CPython 3.12; 1 new: the board unplugged for 0.2 s, a second thread holds the GIL from the call to 0.6 s under `sys.setswitchinterval(5)`, `wait_running(0.12)` gives `True`; the slice check of v0.9.0, built by hand, gives `False`); `gen_stubs.py --check` and stubtest clean |

### Text numbers (v0.9.0)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-20. No real serial
device was opened.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c` | 3731 checks pass (1 new), also under ASan and UBSan (`setarch -R`). The test's reader splits the records by the end rule and checks each record's NUL at [37] at the latest, its index from 0, one number in a text and the next number in the next text. A key in two records, and a 33-character key (its serial number one byte shorter than in v0.8.0's test) in a full record and an empty one; the five `refused` texts at 29, 58, 5, 0 and 38 characters |
| `tests/compile/device.c`, `device.cpp`, `device_parallel.cpp` | Build with `-Werror` as C11 and C++17 |
| Mutants (`tests/mutate/device.toml`) | `tn-01` to `tn-04` (no number, no index, no number increment, the text running into the numbers): 4 of 4 killed. `--check`: 0 mismatches |
| Python `ysp-device` 0.9.0 | No binding code change. 25 tests pass (CPython 3.12); stubtest clean |
| The player | `test_player_devices` joins the records by their numbers: docs/player.md, "A ring loss" |

### Which port (v0.8.0)

Linux desktop (Debian 12, GCC 12.2, i5-14500), 2026-12-18. No real serial
device was opened: the transport's listing came from a test seam
(`YDEV__LIST_PORTS`, not API), and the ports it named were
pseudo-terminals the test made.

| Check | Result |
|---|---|
| `tests/adapt/device_test.c` | 3730 checks pass (121 new), also under ASan and UBSan at `-O1` and `-O2` with `-Werror`, and under ThreadSanitizer (`setarch -R`). 41 listed ports with the key's port last: it opens, and the listing's failure has its own reason. Two Teensies: `serial:16C0:0483::` and `serial:` refused with each full key; one field more opens the one; 40 ports: 4 keys whole, then "and 36 more"; the refusal logged once in 5 tries. The pin: a board lost, another Teensy listed and refused with its key, the first back under another name and socket and taken (opens 2). Two boards with the pinned serial number refused with the mid-session remedy. Pins without a serial number and of an FT2232 port. A second instance refused with the holder's role; a plain `yser_open()` of the held pseudo-terminal fails with `EBUSY` (`TIOCEXCL`); after the first closes, the second runs; a lost instance's port taken by another; a failed open leaves no hold. A pseudo-terminal held exclusive by another handle: the reason names another program, and the instance runs after that handle closes. A wrapped transport whose close calls `yser_close()`: LOST, then RUNNING again. `port:` keys of ports without USB identity; `serial:` matches none of them. The stats and the TEXT records (a 39-character key in two records; a 34-character key in a full record and an empty one); five `refused` texts in a row (31, 62, 5, 0 and 40 characters) that a reader in the test splits by the end rule alone; a refusal logged again after another reason |
| `tests/adapt/device_parallel_test.c`, v0.8.0 | 47 checks pass (9 new), also under ASan and UBSan (`setarch -R`). `stats.found` from `ydev__par_found()`: a listed port's name, else its base as `0x<BASE>`, a named key kept whole. With no parallel port listed (this desktop), the key `parallel:` refused at the wait with ysp/parallel.h's "no parallel port listed". No port was opened: the open's own call of `ydev__par_found()` did not run |
| `tests/fuzz/device_key_fuzz.c` | 2 new seeds (a port without a vid and pid, with and without a name); 2,000,000 self-driven inputs under ASan and UBSan, no report |
| `tests/compile/device.c` | A `port:` key and the new stats fields; C11 and C++17 with `-Werror`, also at `-O1`, `-Os`, `-Og`, `-O2` and `-O3` |
| `tests/loopback/device_loopback.c` | Passes on a `pty_pair.py` pair with the exclusive open |
| Mutants (`tests/mutate/device.toml`) | `wp-01` to `wp-21`: 21 of 21 killed; `par-10` to `par-13` (the parallel port that opened, the empty key): 4 of 4 killed. `rsn-04` to `rsn-06` moved to the new code. All 130: as expected (`dev-11` and `ovf-06` survive, as before; `dev-09` times out, which counts as caught) |
| The stats' copy each step (`ydev__publish()`) | `examples/device/bench.c` (`device_bench`): a photodiode instance in manual mode on an in-memory transport, so no system call; 200,000 calls a row, two rounds that agree to 2 ns. Linux desktop (i5-14500), GCC 12.2 `-O2`, 2026-12-18, load average 0.34 (quiet). P-core (`taskset -c 2`), p50: the clock pair 11 ns, the whole 1120-byte copy 27 ns, the first 192 bytes 17 to 19 ns; a step (`ydev_poll(dev, 0)`) with no byte 53 ns, with one byte 69 ns. E-core (`taskset -c 14`): 18, 56, 24, 94, 129 ns. Each time includes the clock pair. A first run, on a pseudo-terminal with other jobs on the machine (load average 5 to 7), gave a step of 244 ns (P) and 459 ns (E) with no byte, 2.35 us and 3.6 us with one: the read's system call. Its copy times (34 and 26 ns P, 63 and 50 ns E) were from a loaded machine; the quiet run above replaces them. Rerun the program on a quiet machine before you use the numbers. The whole copy stays (Decisions) |
| `examples/device/photodiode_check.c` | `--list` lists into a buffer of the count (it listed into 32 entries and read to the count) and writes keys up to `YDEV_PORT_KEY_MAX` (its buffer was 160): `port:/dev/ttyS0` and `port:/dev/ttyS1` on this desktop. It says "no serial ports" when a port goes between the count and the listing |
| Python `ysp-device` 0.8.0 | 25 tests pass (CPython 3.12); stubtest clean; `list_ports()` gives `port:/dev/ttyS0` and `port:/dev/ttyS1` on this desktop |
| MEX `ysp_device` 2.2.0 | Builds against MATLAB R2024a's `mex.h` with `-Werror`. Not run: MATLAB's license service did not start, and no `mkoctfile` is installed |

### The rig profile (v0.1.0)

On 2026-10-09, MSVC 19.44 and MinGW-w64 gcc 16.1 on Windows 11, gcc 11.4
on WSL2.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` | 373 checks pass on MSVC (Release) and MinGW (Release, -O1); 381 on WSL2 gcc 11.4 (-O2, ASan with UBSan, and as C++17; 380 when the working folder is not under /tmp), where the planted-folder checks run too |
| Canonical bytes | A profile of every field written to a pinned text; read back and written again: the same bytes; a hand edit in another key order, whitespace and number spelling (`983e-6`, `0.0005770`, `2.000`, a BOM): the same bytes and hash |
| Refusals | 66 edits of the pinned text, each refused with the field it names: bad JSON (line and column), a duplicate role, the format, each required field missing, wrong types, ranges, an unknown key at each level, role names, families, `latched` on another family, percentile order, hashes, dates, calibration paths; 33 roles; 17 buttons; more than 1 MiB; nesting |
| Checks at load | A stored output latency file checks OK; its summary edited in the profile: DIFFERS; the file changed: CHANGED; removed: MISSING; the calibration changed: CHANGED; each with a note; more than 16 failures stop at 16 notes; without a folder: NOT_RUN |
| The user folder | `APPDATA` (Windows) or `XDG_CONFIG_HOME` (POSIX) pointed at the test's folder: save makes `ysp/rig/`, load reads it back, `<NAME>.json`, bad names refused; a relative variable is no folder (Windows). On WSL2: a base folder that all users can write, and a planted `ysp/rig` with mode 0777 under a good base, refused with `YRIG_ERR_FOLDER`; 0700 again, loaded |
| Binding | Through a fake transport on a virtual clock: the key reaches the transport, the role gets its index, the TriggerBox gets 00 05 07 00 for open, set 5, a mark at the profile's 2 ms pulse; `latched` and `baud` reach the desc; an unknown or unbound role is refused by name |
| Tier | Tier 1 with the bounds (-300 and 1100 us) for a checked xid role; UNKNOWN when not checked, changed, or for a trigger box with checked bounds |
| Damage | 20,000 random edits of the pinned text: no crash; the 2169 still valid write canonical text that reads back to the same bytes (the same count on every compiler) |
| `device_out_latency --sim --store` | The file stored as `loopback/<sha256>.txt`, the role written, `rigfile_profile` reads it back with the check `ok` (Windows and WSL2) |
| Fuzzing (`tests/fuzz/json_fuzz.c`, target 2) | MSVC libFuzzer with ASan, all four targets (JSON in a fixed arena, in a heap arena with a depth from the input, the rig profile, the latency file and the number parsers): 14,150,487 inputs in 1501 s, no crash and no broken round trip; the 2166 corpus files replayed on WSL2 gcc under ASan and UBSan with no report |
| Mutants (`tests/mutate/rigfile.toml`) | 24 of 24 caught on the first run |

v0.2.0 (2026-10-09, MSVC 19.44 and MinGW-w64 gcc 16.1 on Windows 11, gcc
11.4 on WSL2): 403 checks on MSVC and MinGW, 410 on WSL2: a profile with
two `lsl` roles read and written back to the same bytes; refused for
`ysp/device.h` with the header to use; tier 1 by role name only when the
bounds checked; 7 refusals (a serial key, a quote, an `lsl:` key on a box
family, `pulse_s`, `baud`, `latched`, a misspelled family); bindings that
check family against key. Mutants: 28 of 28 caught (`rig-25` to `rig-28`
new; the anchors of `rig-04`, `rig-13` and `rig-14` moved with the code).

Costs (`examples/rigfile/bench.c`, Iris Xe laptop on AC, under the measurement lock (load 9 %), 21 rounds, MSVC 19.44 /O2 and MinGW-w64 gcc 16.1 -O2; a 3453-byte profile with 4 roles and every field): `yrig_parse()` of a 3453-byte profile with 4 roles, every field checked: 23.3 us (MSVC) and 17.7 us (MinGW), medians; the JSON parse alone 4.9 and 4.4 us; `yrig_write()` 7.0 and 6.6 us; `yrig_hash()` 43 us. docs/json.md has the table.

### The rig profile tools (v0.4.0)

On 2026-10-13, MSVC 19.44 (/W4 /WX) and MinGW-w64 gcc 16.1 (-Werror) on
Windows 11, gcc 11.4 on WSL2 (C99, C11, the compile check as C++17; the
test and both tools also under ASan and UBSan). Nothing here is timed. No
board was attached: the tools ran on simulated boards and a generated CSV
only.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` | 501 checks pass on MSVC and MinGW (409 before), 508 on WSL2 with the planted-folder checks: the three formats read, each refusal by message (another format, no format line, a missing `hi_s` or `onset_offset_s`, two format lines, a bad number); a profile with `display.latency` and a bounds file stored, loaded with both checks `ok`, written in canonical form; tier 1 from the checked bounds; DIFFERS for an edited bound, an edited offset, an edited display summary or date, and a genuine file of another kind (also one whose every field matches); MISSING with its note; NOT_RUN without a folder; 5 refusals of `display.latency` by field |
| `rigfile_bounds --sim` (defaults: 200 pulses, 6 s warm-up), first version (raw range) | 400 of 400 changes matched; raw -106.2 to +34.7 us against the truth -57.5 to +59.8 us (the reference's own error +8.2 to +68.0 us): the truth was outside. Bytes identical from all three compilers |
| `rigfile_bounds --sim`, 2026-10-14, widened on both sides (25 us virtual-clock steps) | 160 runs: seeds 1 to 20, delivery tails of 50, 200, 500 and 1000 us (`--sim-tail-us`), 6 s warm-up with 200 pulses and 2 s with 50. The bounds contained the truth in 160 of 160. How much wider than the truth, below and above, median (min to max) per tail at 6 s: 50 us: 169 (112 to 559) and 148 (91 to 529) us, truth 37 us wide; 200 us: 854 (99 to 2011) and 839 (51 to 2081) us; 500 us: 1673 (159 to 3291) and 1595 (73 to 3293) us; 1000 us: 3957 (215 to 6361) and 3921 (115 to 6197) us, truth 119 us wide. At 2 s: 50 us: 235 and 198 us; 1000 us: 3861 and 3534 us. The width comes from the reference's bracket, which grows with the tail (largest 0.48 ms in the default run; at most 0.56, 3.4 and 6.5 ms at tails of 50, 500 and 1000 us: with no bracket the width is the fit's spread); per change, 63 of the 40,000 reference errors lay outside that change's own bracket, but never outside the run's range. The "late by 0 to the bracket" correction, measured first on 60 of these runs (100 us steps then): truth outside in 2 |
| `rigfile_bounds --sim --role photo --n 50 --warmup 2 --store`, then `rigfile_onset run.csv --store` on a generated 300-row CSV, then `rigfile_profile` | Both stored and both checks `ok` (the CI steps); a CSV with two paths refused (exit 1) and kept with `--path`; a CSV with a wrong header refused (exit 2); fewer edges than `--min-n` refused (exit 1) |
| Fuzzing (`tests/fuzz/json_fuzz.c`, target 3 now also `yrig_read_loopback()`, which must agree with `yrig_read_latency()` on an output latency file; 3 new seeds) | MSVC libFuzzer with ASan, all four targets from the 15 seeds: 7,533,408 inputs in 901 s, no crash, no broken round trip, no disagreement; the 1297 corpus files replayed on WSL2 gcc under ASan and UBSan with no report |
| Mutants (`tests/mutate/rigfile.toml`) | 37 of 37 caught; `rig-30` to `rig-37` new, the anchors of `rig-10` and `rig-24` moved |

### The viewing geometry (v0.5.0)

On 2026-10-21, MinGW-w64 gcc 16.1 (`-std=c11 -Wall -Wextra -Wpedantic
-Wshadow -Werror`) and MSVC 19.44 through ctest. Arithmetic and files
only.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_view()`) | 552 checks pass on MinGW (501 before), 560 on WSL2 gcc 11.4 under ASan and UBSan with the planted-folder checks. GOLDEN (no view) keeps the v0.4.0 bytes and hash; with a view, the block's exact bytes and a new hash, parsed back to the same values and hash; another spelling (`518.40`, `5.7e2`, keys in another order) gives the same hash; `yrig_ppd()` equals 570 mm * tan(1 deg) / 0.27 mm within 1e-12 (36.84958) and ysp/gfx.h's expression bit for bit; a view without display or roles; 16 refusals by field (missing, 0, negative, above 100000, not a number, `1e400`, `width_px` 0, 100001 and 1920.5, an unknown key, not an object); a view in memory with a negative distance, `width_px` 0 or a NaN is not written or hashed; cleared again, the v0.4.0 hash |
| `rigfile_profile --view 570 518.4 1920` | Written, shown with 36.8496 px/deg, canonical bytes as above; `--view 0 518.4 1920` refused (exit 2) |
| `trial_2afc_adaptive --sim --rig-dir DIR` with that profile (the CI steps, run locally on MSVC) | The view's numbers and the profile's hash in the meta; the data file byte for byte the same as without a profile (NOMINAL, the same 0.27 mm a pixel) and as the program before the change; a named folder with no profile exits 1 |
| Fuzzing | A seed with `view` added to target 2 of `tests/fuzz/json_fuzz.c`; the 18 seeds replayed on WSL2 gcc 11.4 under ASan and UBSan with no report. No libFuzzer run yet |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-38` to `rig-45`: 8 of 8 killed |

### The signal adapters (v0.6.0)

On 2026-11-16, gcc 12.2 on Debian 12 (Linux 6.11, x86-64). Files and
arithmetic; the player's runs are in docs/player.md.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_signals()`) | 751 checks pass (C11 -O2, C++17, and ASan with UBSan under `setarch -R`). GOLDEN (no signals) keeps its bytes and hash. Two signals: the block's exact bytes, in name order, defaults left out; parsed back to the same values and hash; a hand edit in another spelling (`[x, x]`, `0.0040`, `-2e1`, keys in another order) gives the same hash; `"device": "any"` written out is left out. 66 edits refused, each by field: each required key missing, an unknown adapter (and its prefix, and a trailing space), unknown units, `per_count` 0, -0.0, 0 in a lane, above 1e6, `1e400`, the wrong shape (1 or 3 numbers, a string, an object); bounds out of order in x or y, equal, above 1e9, the wrong shape, a key missing or unknown; `device` unknown; `late_s` below 0, above 1 s, a string; an unknown key; bad names (with the 31-byte limit); not an object; 17 signals; `any` beside another raw mouse (in each position). In memory: an unset adapter or units, units 6, device 2 or -1, a 0 or NaN scale, empty bounds, `late_s` above 1 s: not written or not hashed. Add, find, remove (and a full table). The factors: the same units 1 with no view; cm to px 10 * 1920 / 518.4 exactly; deg to px `yrig_ppd()` exactly; deg to cm 570 tan(1 deg) / 10 within 1e-12; workspace_cm and device to nothing; no factor without a valid view. Damage: 20,000 random edits of a profile with signals, 2000 still valid, each canonical and stable |
| Compile checks (`tests/compile/rigfile.c`, `.cpp`) | The six new entry points in the table; C99 `-pedantic`, C11 and C++17 with `-Werror` |
| `rigfile_profile --signal`, `--unsignal` | Two `click` mice written, shown and hashed; `any` beside them refused by the save's read-back (exit 1); unknown units and a bad `PER_COUNT` refused (exit 2); a missing role on `--unsignal` (exit 1). The CI steps |
| Fuzzing | A seed with `signals` added to target 2 of `tests/fuzz/json_fuzz.c`; the 19 seeds replayed under ASan and UBSan with no report. No libFuzzer run: this machine has no clang |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-55` to `rig-87`: 33 of 33 killed. The first `rig-77` (the writer's units range) survived: past the table, the read is undefined and found a NULL by luck. The writer now takes the name from `yrig_units_name()`, which checks the range, and `rig-77` mutates that check. The anchors of `rig-03`, `rig-38` and `rig-44` moved with the code. On Linux `rig-47` to `rig-51` survive as before: they mutate Windows code and have no `platform` |
| `ysp.rigfile` 0.6.0.1 | `signals`, `set_signal()` (a refused value changes nothing and raises `ValueError` with the reader's message), `remove_signal()`, `units_factor()`; 10 pass and 1 skipped (CPython 3.12, Linux) |

### Eye trackers and VPixx devices (v0.7.0)

On 2026-12-13, gcc 12.2 on Debian 12 (Linux 6.11, x86-64, Core
i5-14500). Files, arithmetic and `ysp/dpx.h`'s fake libdpx; no tracker or
VPixx device was attached.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_eye_dpx()`, `check_glue()`) | 1050 checks pass (977 before the review fixes) (`-std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror`; as C++17; ASan with UBSan under `setarch -R`). GOLDEN keeps its v0.6.0 bytes and hash. A profile with one role of each new family: its exact canonical bytes and hash, parsed back to the same values; stated defaults (`"clock": "bracket"`, `"pixel_mode": "off"`, `false` flags) give the same hash as none. 53 edits refused, each by field: each family's key grammar (no host, a trailing space, an unclosed or empty bracket, an IPv4 address or a bad digit in brackets, a host above 63 bytes, a port on `eyelink`, no port, port 0, 65536, 123456, a leading zero, a letter, a dpx key of 80 bytes), a key of one family on another (both ways), `pulse_s`, `baud` and `buttons` on an eye tracker, each option on a family that does not have it, each option's type and range, `din` with a key missing, unknown, above 65535, negative or not an integer, `box` and `sync` sharing a bit, an unknown or miscased model, an unknown Pixel Mode. `yrig_desc()` refuses each new family and names its header. Tier 1 by role name only with checked bounds. `yrig_bind()`: the key's family, a host and port, options of another family dropped. Values in memory that the file refuses are not written. Damage: 20,000 random edits of the new profile, 1671 still valid, each canonical and stable |
| The review fixes (2026-12-13) | The EyeLink key: 2 dotted addresses taken, 12 forms refused (a name, IPv6, 3 and 5 parts, 256, leading zeros, 4 digits, a letter, empty parts). An IPv6 `pupil_neon` key refused; `pupil_core` takes `[2001:db8::1]`, `[fe8::1]` and `[fec0::1]` and refuses `[fe80::1:2]`, `[FEBF::1]` and a zone. dpx `pulse_s`: 1e-7 and 4.294967295 taken, 5e-8, 9.9e-8, 4.294967296 and 5 refused. dpx button codes: `9` and `16` taken, `0`, `01`, `17`, `99` and `A` refused. A bind from a box to dpx drops a 5 s pulse and the buttons, and keeps 2 ms. An edited key in memory: refused by `yrig_eye_desc()`, which then fills nothing. Against the fake libdpx, with a Pixel Mode, rear and ceiling left in the device's registers: the open leaves them, `yrig_dpx_setup()` writes off and false; without a PROPixx, front and floor are skipped |
| `tests/adapt/rigfile_eye_test.c` (ctest `test_rigfile_eye`) | The glue's desc into a real `yeye_open()` (eye.h's implementation, the fake libeyelink_core compiled in): refused without the caller's `device`; RUNNING with it, and `set_eyelink_address()` got the profile's address; after an edited key, refused before the library is called, then a bind and the new address; no `desc.serial` from a key without one. A Pupil Core desc on `[::1]` and `127.0.0.1` to a port with no listener: opened, not RUNNING in 300 ms, closed in under 2 s. 28 checks, also under ASan and UBSan |
| A Neon key's serial (2026-12-13, with ysp/eye.h v0.2.0) | 1084 checks. `/MOCK-MODULE-1` and a 63-byte serial taken; on `eyelink` and `pupil_core` refused ("takes no serial"), and an empty serial, a space, a second `/`, a serial before the port and a 64-byte serial refused. `yrig_eye_check()`: a key without a serial takes any unit; the mock's serial passes; another serial and none are refused, naming `roles.neon.key`, both serials and the model. A serial edited into the key in memory: `yrig_eye_desc()` refuses. A bind sets and clears it. `test_rigfile_eye`: the EyeLink role's check passes on the fake (no serial in the key or the device). Mutants `rig-146` to `rig-151`: 6 of 6 killed; the anchors of `rig-88`, `rig-93`, `rig-134`, `rig-144` and `rig-145` moved, all killed. The profile seed with a serial, mutated 10,000,000 times through target 2 under ASan and UBSan (87 s): no report. `ysp.rigfile`: 13 pass, 1 skipped |
| The serial into `desc.serial` (2026-12-14) | `yrig_eye_check()` removed. `yrig_eye_desc()`: `desc.serial` NULL from a key without a serial, `MOCK-MODULE-1` after a bind with it, NULL for an EyeLink role; a serial edited into the key in memory still refused. The check itself is ysp/eye.h's (docs/eye.md, "The expected unit"). `rig-146` (the key's serial not passed) killed; `rig-147` (a check of `yrig_eye_check()`) removed with the function |
| `yrig_set_option()` (2026-12-13) | 1198 checks. Each new family's options set, removed with `null` and set back to the parsed profile's hash; a bare word and a quoted string both taken. 21 calls refused, each with the reader's message, no line and column, and the profile unchanged byte for byte (`memcmp`): an option of another family, a type, a range, a malformed JSON value (its column), a `din` key missing or unknown, `box` and `sync` sharing a bit, a dpx button code 17, an unknown option, no such role (`YRIG_ERR_MISSING`), a name that is not 1 to 31 of A-Z a-z 0-9 _ - (`YRIG_ERR_ARG`). A key edited in memory stays edited. A ysp/box.h family's `baud` and `ftdi_latency_s` set, `latched` on an XID refused. `rigfile_profile --option`: 8 sets taken, 3 refused (exit 1), 1 malformed name (exit 2), the CI steps. `ysp.rigfile`: `test_set_option`, 14 pass, 1 skipped. Fuzzing: target 2 of `tests/fuzz/json_fuzz.c` takes `profile\0name\0value` and calls `yrig_set_option()` (a refusal must leave the profile byte for byte, a value set must write and read back); with no clang here, a driver mutated only the option bytes of the two new seeds, 1,000,000 inputs each under ASan and UBSan (87 s and 74 s), and the whole input 4,000,000 times each (57 s and 41 s): no report. Mutants `rig-152` to `rig-161`: 10 of 10 killed; the full list, 161 mutants: 152 killed, `rig-46` to `rig-51` survive (Windows code), 3 skipped (macOS only) |
| Second review (2026-12-14) | 1256 checks. `null` for `tcp` on `pupil_core`, for `clock` on `pupil_neon` and for `bogus`: refused with the reader's messages, the profile unchanged. A bare word and a quoted string of 1 MB + 1 byte: "larger than 1048576 bytes"; a bare word of exactly 1 MB: the model check's own message; a 1 MB array of numbers: "too large to check", `YRIG_ERR_FORMAT`. `yrig_dpx_desc()` with `pulse_ns` 0, 99 and 2^32 set in memory: refused, naming `roles.vpixx.pulse_s`, the desc unchanged; 100 and 2^32 - 1 taken. `rigfile_profile --option io bogus null` and `--option io tcp null`: exit 1 with those messages. `ysp.rigfile`: 15 pass (with `ysp.device` installed). Mutants `rig-147` (reused id) and `rig-162` to `rig-166`: 6 of 6 killed; the anchor of `rig-98` moved (the option table is file scope now), killed |
| The glue against the fake libdpx | `yrig_eye_desc()` fills each field and leaves the caller's; `yrig_dpx_desc()` fills the masks, the debounce and the trigger width; `yrig_dpx_setup()` refuses a VIEWPixx role on a DATAPixx3 (the message names both models and the serial), names `options.pixel_mode` with `ysp/dpx.h`'s reason when the fake refuses the mode, and `options.rear` when there is no PROPixx. Unbound roles, another family and a missing role are refused |
| Compile checks (`tests/compile/rigfile.c`, `.cpp`) | `yrig_family_name()`, `yrig_family_id()`, `yrig_eye_key()`, `yrig_set_option()` and the glue functions in the tables; C99 `-pedantic`, C11 and C++17 with `-Werror` |
| `rigfile_profile --bind` | `eyelink`, `pupil_neon` with an IPv6 host and `dpx` bound, written and shown with their options; `pupil_core` without a port and a `dpx:` key on `line` refused (exit 2). The CI steps |
| Fuzzing | A seed with the four families added to target 2 of `tests/fuzz/json_fuzz.c`. This machine has no clang, so no libFuzzer run: a driver that mutates the profile seeds ran target 2 on 5,000,000 inputs under ASan and UBSan (45.6 s) with no report |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-88` to `rig-126`: 39 of 39 killed; after the review fixes, `rig-127` to `rig-145`: 19 of 19 (the first `rig-141`, Pixel Mode off skipped, survived: the fake recomputed the register at each write, so the test now sets the register and its cache both, and checks that the open leaves them); the anchors of `rig-88`, `rig-91` and `rig-120` moved; the anchors of `rig-03`, `rig-04`, `rig-14` and `rig-27` moved with the code, and those mutants are killed. The rig test links `-pthread` now (the fake libdpx). On Linux `rig-46` to `rig-51` survive as before: they mutate Windows code. At `-j 6` some of them can show as killed on Linux, because parallel runs share the test's cache folder; at `-j 1` they survive on `main` too |
| `ysp.rigfile` 0.7.0 | `role()` gives `eye` and `dpx`, `bind()` takes the new families, `FAMILY_*` (0.7.0.1: `ysp.rigfile.Family` members); 13 pass and 1 skipped (`ysp.device` not installed; CPython 3.12, Linux) |
| MEX `ysp_rigfile` 1.2.0 | The role struct's `eye` and `dpx`, `'bind'` with the new families, `'set_option'` (cases in `test_mex_device.m`, not run); syntax-checked with gcc against MATLAB R2024a's headers only |

`sizeof(yrig_profile)` went from 48,072 to 52,680 bytes (x86-64 gcc).

### The mouse and the webcam (v0.8.0)

On 2026-12-14, gcc 12.2 on Debian 12 (Linux 6.11, x86-64, Core
i5-14500). Files and arithmetic, and `ysp/eye.h`'s mouse emulation; no
camera was attached.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_mouse_webcam()`, `check_glue_mouse_webcam()`) | 1463 checks pass. A profile with a webcam role (bounds, `camera_size`, `cpus` `[2, 5, 64]`, `threads`, `workers`), a mouse role and an EyeLink role: canonical bytes, parsed back to the same values; `cpus` written in ascending order. Each refusal names its field: a mouse key with a name, a webcam key with a control character, a name of 128 bytes, each option on `mouse` and on `eyelink`, `camera_size` of one value or 15 or 8193, `threads` 0 and 65, `workers` 0 and 3, `cpus` empty, 1024, -1 and a CPU twice, `latency` on both families, `bounds` on `mouse`. `yrig_bind()` takes the camera from the key and drops the webcam's options at a bind to another family. `yrig_set_option()` sets and removes each option and restores the hash. `yrig_eye_desc()` gives backends MOUSE and WEBCAM, `address` NULL, and refuses a camera name edited in memory. `yrig_eye_cam_desc()` fills the stated fields, keeps the caller's CPUs when the profile has none, takes `ppd` from `view`, and refuses a mouse role. Tier: never 1, a mouse role keeps SIM |
| `tests/adapt/rigfile_eye_test.c` (ctest `test_rigfile_eye`) | 40 checks. A mouse role's desc opens `ysp/eye.h` to RUNNING, and `yrig_source_role()` keeps its SIM tier. A webcam role's descs pass `yeye_open()`'s checks and stop at the ONNX Runtime load (no runtime at the path); `workers` 3 set in memory is refused by `yeye_open()` ("desc.cam") |
| Compile checks (`tests/compile/rigfile.c`, `.cpp`) | `yrig_eye_cam_desc()` in the glue table; bind, set_option and both glue functions on the new families; C99 `-pedantic` and C++17 with `-Werror` |
| Fuzzing | Seed `profile8` and two `yrig_set_option()` seeds (`cpus`, `camera_size`) for target 2 of `tests/fuzz/json_fuzz.c`. No clang here: a driver that makes 1 to 8 byte edits of the seeds ran target 2 on 13,000,000 inputs under ASan and UBSan (`setarch -R`, 88 s) with no report |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-167` to `rig-195`: 29 of 29 killed. The anchors of `rig-14`, `rig-27`, `rig-98`, `rig-113`, `rig-116`, `rig-124`, `rig-144` and `rig-150` moved with the code; 8 of 8 killed |
| `ysp.rigfile` 0.8.0.0 | `Family.MOUSE`, `Family.WEBCAM`; `role()['eye']` has `camera`, `camera_size`, `threads`, `workers`, `cpus`; `desc()` of a mouse role into `ysp.eye.Tracker` to RUNNING, of a webcam role refused; 26 pass (CPython 3.12, Linux); stubtest clean |
| MEX `ysp_rigfile` 2.2.0 | The same in `test_mex_rigfile.m`, a mouse role opened by `ysp_eye`: 51 checks pass in MATLAB R2024a |
`examples/rigfile/bench.c` (gcc 12.2 -O2, 21 rounds, two runs each, load
average 2.8 from other sessions): `yrig_parse()` of its 4-role profile
12.5 us on `main`, 13.6 to 13.7 us on v0.7.0 (+9 %); `yrig_write()` 8.4 to
8.6 us and `yrig_hash()` 40 to 41 us on both.

### The tracker's file (v0.9.0)

On 2026-12-15, gcc 12.2 on Debian 12 (Linux 6.11, x86-64, Core
i5-14500). Files and arithmetic; no tracker was attached.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_edf()`) | 1520 checks pass (`-std=c11 -Wall -Wextra -Wpedantic -Wshadow -Werror`; as C++17; ASan with UBSan under `setarch -R`). `"edf": false` on an EyeLink role: canonical bytes, a new hash, the desc unchanged. `"edf": true`: the bytes and hash of the profile without it. Refused, naming the field: `0`, `"false"`, and `edf` on `pupil_neon`, `pupil_core`, `dpx`, `mouse` and `webcam`. `yrig_set_option()` with `false`, `true` and `null`, and its refusals. `yrig_bind()` keeps it on `eyelink` and clears it on `pupil_core`. `edf_off` set in memory on a Neon role: `yrig_hash()` refuses it |
| Compile checks (`tests/compile/rigfile.c`, `.cpp`) | The field, `set_option` on it, and its refusal after a bind to `mouse`; C99 `-pedantic` and C++17 with `-Werror` |
| Fuzzing | Seed `profile9` and a `yrig_set_option()` seed (`edf`) for target 2 of `tests/fuzz/json_fuzz.c`. No clang here: a driver that makes 1 to 8 byte edits of `profile9`, `profile9_edf` and `profile7_clock` ran target 2 on 9,000,000 inputs under ASan and UBSan (`setarch -R`, 73 s) with no report; the 27 seeds replay clean |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-196` to `rig-202`: 7 of 7 killed. The anchor of `rig-98` moved with the options table; killed |
| `ysp.rigfile` 0.9.0.0 | `role()['eye']['edf']`; 27 pass (CPython 3.12, Linux); stubtest clean |
| MEX `ysp_rigfile` 2.4.0 | `eye.edf` true by default; `false` set, written, a new hash; not in the desc; refused on a Neon role; removed, the old hash. 55 checks pass in `test_mex_rigfile.m`, MATLAB R2024a. Not run in Octave here (no mkoctfile) |

### lsl keys with escapes (v0.10.0)

On 2026-12-16, gcc 12.2 on Debian 12 (Linux 6.11, x86-64). Strings only.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_lsl()`) | 1542 checks pass (1543 in the ASan and UBSan build, `setarch -R`). Refused at the load: `it's "x"`, `%27%22`, `::::%27x%22`, `%0A`, `%00`, `%7f`, and a JSON `\u0009` (the reader's own message). Taken: `o'brien`, `o%27brien`, `say "hi"`, `a%3Ab:::h%3A1`, `x%27:%22:'`. `yrig_bind()` the same; a serial key with `'` still refused; `lsl:it's` written and read back |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-203` to `rig-207`: 5 of 5 killed. The anchors of `rig-25` and `rig-110` moved; both killed |
| `ysp.rigfile` 0.10.0.0 | `test_lsl_key_rule`; 28 pass (CPython 3.12, Linux, with `ysp.device`, `ysp.eye` and `ysp.dpx` installed) |
| MEX `ysp_rigfile` 2.4.1 | An lsl key with `%27` bound, `%27%22` and `%0A` refused: `test_mex_rigfile.m` passes in MATLAB R2024a (55 checks; `ysp_device`, `ysp_eye` and `ysp_dpx` not built, so their parts skip) |

### One key rule for the load and the bind (v0.10.1)

On 2026-12-16, gcc 12.2 on Debian 12 (Linux 6.11, x86-64). Strings only.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_key_quotes()`) | 2031 checks pass (2030 when run from the build folder: one check depends on the working folder), as C, as C++17, and in the ASan and UBSan build (`setarch -R`). Each key goes through the load and `yrig_bind()`, which must agree; a key taken is written and read back the same. Each `ysp/box.h` family: `it's`, `it%27s`, a `port:` path with `'`, `%0A` and `"` taken; a raw line feed and DEL refused. `dpx` and `webcam`: `'` and `%27` taken (the camera name kept as it is), a tab refused, valid UTF-8 taken. `eyelink`, `pupil_neon` (host and serial), `pupil_core` and `mouse`: `'` and `%27` refused with the family's message. `lsl`: as v0.10.0. `yrig_bind()` refuses invalid UTF-8 (a lone byte, a cut sequence, a surrogate). An eye role with `max_width_s` bound to `mouse` and `webcam` loses it and loads; bound to `pupil_core` it keeps it |
| Fuzzing (`tests/fuzz/json_fuzz.c`, target 2) | New checks: every role of a profile that loads binds again and the result loads; a `profile\0name\0value` input also binds value as a key and, when taken, the profile must load with that key. Three new seeds. No clang here, so no libFuzzer: a driver mutated the target-2 seeds, three in four edits in a key or the value, with quote, escape, control and prefix tokens; 9,500,000 inputs under ASan and UBSan (seeds 11, 12 and 13: 3,500,000 in 134 s, 3,000,000 twice), no report. Before the fixes it stopped at once on invalid UTF-8 and on `max_width_s`; with the v0.10.0 bind it stops at the rebind check |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-208` to `rig-212`: 5 of 5 killed. The anchors of `rig-207` moved; killed |
| `ysp.rigfile` 0.10.1.0 | `test_quote_in_other_keys`; 29 pass (CPython 3.12, Linux, with `ysp.device`, `ysp.eye` and `ysp.dpx` installed). Stub regenerated |
| MEX `ysp_rigfile` 2.4.2 | Quotes bound in `line`, `dpx` and `webcam` keys; `eyelink` with `'`, `pupil_core` with `%27` and a line feed refused: `test_mex_rigfile.m` passes in MATLAB R2024a (65 checks, with `ysp_device`; `ysp_eye` and `ysp_dpx` not built, so their parts skip) |

### Connect commands and restore lists (v0.11.0)

On 2026-12-16, GCC 12.2 on Debian 12 (Linux 6.11, x86-64). The lists
reach `ysp/eye.h` and the fake libeyelink_core only; no tracker.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_lists()`) | 2124 checks pass (2123 from the build folder: one check depends on the working folder), as C11, as C++17, and under ASan and UBSan (`setarch -R`). The lists read and written in their canonical place, a new hash; `yrig_eye_desc()` points into the role and gives NULL for a role without them, a stale desc field included. The limits: 16 commands taken, 17 refused; 240 bytes taken, 241 refused; 1023 bytes joined taken, 1024 refused; names of 63 taken, 64 refused; 511 bytes joined taken, 512 refused. Refused, naming the field and the entry: not a list, `[]`, an empty string, a number, a nested list, a tab, a line feed, DEL, a space or a `-` in a name; `commands` on `pupil_neon`, `dpx`, `mouse` and `webcam`, `restore` on `pupil_core` and `mouse`. `yrig_set_option()` with a list, `null` and a bare word. In memory: empty lines are left out at the write, a bad name fails `yrig_hash()`. `yrig_bind()` keeps both within the family and clears them as the decision says |
| `tests/adapt/rigfile_eye_test.c` | 44 checks pass. An EyeLink role with two commands and `restore: ["sample_rate"]` through `yrig_eye_desc()` into `yeye_open()` with the fake library: the commands reach it in the list's order, and at the close `sample_rate = 1000` (the saved value) follows the program's `sample_rate = 250` |
| `tests/compile/rigfile.c` | C11 and C++17 with warnings as errors: the lists set, in the desc, the buffer sizes |
| Fuzzing | Seeds `profile11` and `profile11_restore` for target 2 of `tests/fuzz/json_fuzz.c`. No clang here: the 32 seeds replay clean under ASan and UBSan (`setarch -R`). No fuzzing campaign ran for this change |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-213` to `rig-230`: 18 of 18 killed. The anchors of `rig-98` and `rig-196` moved; killed |
| `ysp.rigfile` 0.11.0.0 | `test_commands_and_restore`: `role()['eye']` and `desc()` carry the lists, and `ysp.eye.Tracker(**desc, fake=True)` takes them. 30 pass (CPython 3.12, Linux, with `ysp.eye` 0.7.0, `ysp.device` and `ysp.dpx`). Stub regenerated |
| MEX `ysp_rigfile` 2.5.0 | `test_mex_rigfile.m` passes in Octave 7.3 (77 checks; `ysp_eye` built, `ysp_device` and `ysp_dpx` not). MATLAB R2024a not run: it asks for a MathWorks sign-in here |
| v0.11.1 (2026-12-16) | The glue sets `desc.eyelink_restore` (ysp/eye.h v0.8.0). `test_rigfile` 2124 checks, `test_rigfile_eye` 44, the compile checks pass. `rig-229` (its anchor holds the new field) and `rig-231` (new: the eye.h gate one minor too high) killed. `ysp.rigfile` 0.11.1.0 30 pass (CPython 3.12, with `ysp.eye` 0.8.0); MEX `ysp_rigfile` 3.0.0 77 checks in Octave 7.3. MATLAB not run |

### The eye adapter (v0.12.0)

On 2026-12-16, GCC 12.2 on Debian 12 (Linux 6.11, x86-64, Core
i5-14500). Files only; the player's runs are in docs/player.md, "Gaze
roles on a rig".

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_eye_signals()`) | 2225 checks pass as C11 -O2 and as C++17; 2226 under ASan and UBSan (`setarch -R`; one check depends on the working folder). Four signals (eye both on a mouse role, eye left with `late_s` on an eyelink role, a raw mouse, eye right in `device` units): the block's exact bytes and a hash; parsed back to the same values and hash; a hand edit in another spelling gives the same hash; signals before roles in the text read the same. Refused by field: no `role`, no `eye`, an unknown eye, `per_count`, `bounds` and `device` on an eye signal, `role` and `eye` on a raw mouse, units `display_cm`, `display_deg` and `workspace_cm`, a role that is not in `roles`, a role of a box, lsl and dpx family; taken on each of the five eye tracker families. `yrig_remove()` refuses the tracker role, `yrig_bind()` refuses a box family on it and takes another tracker family. In memory: an eye signal with bounds, a click device, no role or an eye of 0 or 4, and a raw mouse with a role or an eye, are not written. 20,000 random edits of the profile: each valid one canonical and stable |
| Compile checks (`tests/compile/rigfile.c`, `.cpp`) | A v0.12.0 block: `yrig_eye_name()` in the table, an eye signal on a `mouse` role hashed, `yrig_remove()` of that role refused until the signal goes. Pass as C and C++17 |
| `rigfile_profile --eye-signal` | Written, shown and hashed; a role that is not in `roles` refused by the save's read-back (exit 1); `--signal` on that role makes it a raw mouse again |
| Fuzzing | Seeds `profile12` (two eye signals and a raw mouse) and `profile12_box` (a box key on the tracker role) for target 2 of `tests/fuzz/json_fuzz.c`; the 34 seeds and 20,000 random mutations of `profile12` replay clean under ASan and UBSan. No libFuzzer run: no clang here |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-232` to `rig-248`: 17 of 17 killed. The anchors of `rig-56`, `rig-69` and `rig-75` moved; killed. The whole list: 239 killed, 3 skipped (macOS), and `rig-46` to `rig-51` survive on Linux as before (Windows code with no `platform`) |
| `ysp.rigfile` 0.12.0.0 | `test_eye_signals`: `set_eye_signal()`, the refusals with the reader's message, `signals` with `tracker` and `eye`, the bind and remove rules, `set_signal()` making an eye signal a raw mouse again (it clears `role` and `eye`). 31 pass (CPython 3.12, Linux); `gen_stubs.py --check` and stubtest clean |
| MEX `ysp_rigfile` 3.1.0 | `test_mex_rigfile.m` 75 checks pass in Octave 7.3 (the bind of a role an eye signal reads gives its own message; `'remove'` of it false) (`ysp_device`, `ysp_eye`, `ysp_dpx` not built). MATLAB R2024a did not start here (error 5201, its licensing service) |

### The sound device and the display (v0.13.0)

On 2026-12-18, GCC 12.2 on Debian 12 (Linux 6.11, x86-64, Core
i5-14500). Files only; the player's runs are in docs/player.md.

| Check | Result |
|---|---|
| `tests/adapt/rigfile_test.c` (`check_outputs()`) | 2326 checks pass as C11 -O2 and as C++17. GOLDEN without the keys keeps its bytes and hash; with both, the exact bytes (`audio` first, `monitor` after `format`, `bounds` before `name`, bounds on one line), parsed back to the same values and hash; a name alone and bounds alone. Refused by field: an empty or 256-byte device (255 taken), a control character, a number, no device, an unknown key, `audio` not an object; an empty or 64-byte name (63 taken), a control character, null, an unknown key, an empty `monitor`, bounds of 3 or 5 numbers or an object, 1080.5 and "1080", w or h 0, w or h 1,000,001 (1,000,000 taken), x and y -1,000,001 and 1,000,001 (-1,000,000 and 1,000,000 taken). The setters refuse the same values with the load's message and `YRIG_ERR_ARG`, and change nothing; NULL and "" remove; after both are removed the hash is GOLDEN's. In memory, a monitor with neither part, or w 0, is not written or hashed. 20,000 random edits of the profile: each valid one canonical and stable |
| Compile checks (`tests/compile/rigfile.c`, `.cpp`) | A v0.13.0 block: both setters in the table, the fields' sizes, a hash, the removal. Pass as C and C++17 |
| `rigfile_profile --audio`, `--monitor` | Written, shown and hashed; `--monitor - 0,0,0,1` refused by the load's check (exit 1); `--monitor - 0,0,1` and `--monitor -` without bounds a usage error (2); a tab in the device refused (1); `null` removes each, and the bytes are those of a profile without them |
| Mutants (`tests/mutate/rigfile.toml`) | `rig-249` to `rig-265`: 17 of 17 killed. The anchors of `rig-38` and `rig-55` moved (the root's key list); killed. The whole list: 256 killed, 3 skipped (macOS), and `rig-46` to `rig-51` survive on Linux as before |
| Fuzz (`tests/fuzz/json_fuzz.c`) | Seed `profile13` (both keys, a name with a quote, a negative x). The seeds and 20,000 random mutations of `profile13` replay clean under ASan and UBSan (`setarch -R`, GCC 12.2). No libFuzzer campaign: no clang here |
| `ysp.rigfile` 0.13.0.0 | `test_audio_and_monitor`: the properties, the setters and their refusals with the reader's message, `TypeError` for bounds that are not four ints (a bool, a float), the canonical order, the removal back to the old hash. 32 pass (CPython 3.12, Linux, with `ysp-device`, `ysp-eye` and `ysp-dpx`); `gen_stubs.py --check` and stubtest clean |
| MEX `ysp_rigfile` 3.2.0 (2026-12-20) | `info.audio` and `info.monitor`, `'set_audio'`, `'clear_audio'`, `'set_monitor'`, `'clear_monitor'`. `test_mex_rigfile.m` 108 checks and `test_mex_device.m` 136 pass in Octave 7.3 (`octave-dev` unpacked, not installed): the fields, a round trip through the text, the hash, the refusals with the reader's message and no change, the removal back to the old hash. MATLAB not run (license error 5201) |

## Bindings

`ysp/device.h` and `ysp/rigfile.h` have Python and MATLAB/Octave bindings
(2026-10-25): the distributions `ysp-device` 0.5.1 (`ysp.device`) and
`ysp-rigfile` 0.5.1 (`ysp.rigfile`; 0.6.0.1 since 2026-11-16, with the
signal adapters; 0.7.0 since 2026-12-13, with the eye tracker and VPixx
roles; 0.8.0.0 since 2026-12-14, with the mouse and webcam roles; 0.8.0.1 since 2026-12-15, a webcam role's `desc()`; 0.9.0.0 since 2026-12-15, an EyeLink role's `edf`; 0.11.0.0 since 2026-12-16, the `commands` and `restore` lists; 0.11.1.0 the same day, `desc()`'s `eyelink_restore`; 0.12.0.0 the same day, `set_eye_signal()`; 0.13.0.0 since 2026-12-18, `audio`, `monitor` and their setters), and the MEX functions `ysp_device` 1.0.1 and
`ysp_rigfile` 1.0.0 (1.1.0 since 2026-11-16: `info.signals`; 1.2.0 since
2026-12-13: a role's `eye` and `dpx`, `'set_option'`; 2.2.0 since
2026-12-14: the mouse and webcam roles; 2.3.0 since 2026-12-15: a webcam role's `'desc'`; 2.4.0 since 2026-12-15: `eye.edf`; 2.5.0 since 2026-12-16: `eye.commands` and `eye.restore`; 3.0.0 the same day: `'desc'`'s `eyelink_restore`; 3.1.0 the same day: `info.signals`' `tracker` and `eye`; 3.2.0 since 2026-12-20: `info.audio`, `info.monitor` and their setters). Since 2026-12-14,
`ysp-device` 0.5.2.1, `ysp-rigfile` 0.7.0.1 and the MEX `ysp_device` 2.0.0
and `ysp_rigfile` 2.0.0 use one spelling for each enum value
(docs/bindings.md, "One way: enums"; the decision below). The user is a PsychoPy or Psychtoolbox experiment:
it loads the rig profile, opens a role's device, reads its events on the
ysp_rt clock, sends trigger codes, reads the device's status, and logs the
profile's notes and the tiers. The packages' READMEs
([ysp.device](../bindings/python/ysp_device/README.md),
[ysp.rigfile](../bindings/python/ysp_rigfile/README.md),
[MEX](../bindings/mex/README.md#ysp_device-and-ysp_rigfile)) are the
reference.

### What is bound

| Binding | Surface |
|---|---|
| `ysp.device` | `Device` (open, `wait_running`, `poll`, `wait`, `clear`, `pending`, `set`, `pulse`, `mark`, `last_out`, `stats`, `source`, `state`, `error`, `close`), `Rule` (`arm`, `window`, `disarm`, `info`, `fires`, `close`), `Sim`, `Event`, `now`, `list_ports`, `key_match`, `roles`, the enums `State`, `ErrorCode` and `OutFlag`, and `MAX_ROLES`. `Family` comes from `ysp.box`, `Kind` and `Tier` from `ysp.input` (0.5.2.1) |
| `ysp.rigfile` | `load`, `load_file`, `parse`, `dir`, `path`, `Profile` (`notes`, `roles`, `role`, `desc`, `source`, `display`, `view`, `ppd`, `signals`, `text`, `hash`, `bind`, `remove`, `set_view`, `clear_view`, `set_signal`, `set_eye_signal`, `remove_signal`, `set_option`, `units_factor`, `save`, `save_file`); `role()` gives `eye` and `dpx` (0.7.0), `set_option()` (0.7.0), `set_eye_signal()` and the enum `Eye` (0.12.0.0), `audio`, `monitor`, `set_audio`, `clear_audio`, `set_monitor`, `clear_monitor` (0.13.0.0); the enums `Family` (the families other headers open), `Check`, `ErrorCode`, `Units`, `SignalDevice`, `Adapter`, and `FORMAT`, `MAX_ROLES` (0.7.0.1). `desc()` gives `ysp.eye.Tracker`'s arguments for an eye role and `ysp.dpx.Dpx`'s for a dpx role (0.7.0.1) |
| `ysp_device`, `ysp_rigfile` (MEX) | The same commands, with handles; `ysp_rigfile('desc', p, role)` is the struct that `ysp_device('open', ...)` takes, or for an eye or dpx role the one `ysp_eye('open', ...)` or `ysp_dpx('open', ...)` takes (`ysp_rigfile` 2.0.0). `ysp_device` 2.0.0: enums are names in and out; `'constants'` has only `Kind`, `EventType`, `EventFlag`, `Tier` and `MAX_ROLES`. `ysp_rigfile` 1.1.0: `info.signals` (read only; no setters yet). 1.2.0: a role's `eye` and `dpx` structs (`[]` off those families), `'bind'` with their families, `'set_option'`. 2.0.0: names in and out (family, check, kind, tier, clock, pixel_mode, model), no `family_id`, `*_name` fields or `'check_name'` |

### Decisions

| Question | Decision | Why |
|---|---|---|
| One distribution or two | Two: `ysp-device` and `ysp-rigfile`. `Profile.desc(role)` gives the keyword arguments of `Device` (`yrig_desc()`), so a role opens with `Device(**prof.desc(role))`; `Profile.source(device)` reads the device's `role`, `family`, `kind` and `device` | `yrig_open_device()` is `yrig_desc()`, `ydev_open()` and a prefix on the message, so nothing forces one module. With two, a script that only reads the profile (an analysis, a log line) needs no device layer, and a rig without a profile opens devices with no profile code. Each extension compiles its own copy of the device layer; `ysp.rigfile`'s copy never opens a device. `yrig_source()` gets a zeroed `ydev_device` with the four fields that `ydev_source()` reads, so the tier rule (the device's family must be the role's) is the header's own |
| The sink | A C ring per device (`queue` events, 1024 by default) behind a lock and a condition variable; the reader thread copies each event in and wakes waiters; a full ring drops the new event and counts it | The reader thread must never wait for the interpreter or take the GIL. `ysp.serial`'s async reader has the same rule |
| The test transport | `Sim`: the simulated boards of `tests/adapt/device_test.c` (line board, XID box, photodiode board, an output-only box) behind `desc.transport`, on the real clock, in the extension | A transport written in Python would run on the reader thread and take the GIL. On the real clock the sim sleeps until its next byte is due, so a read is late by the sleep's error, not by a poll period |
| The role table | One per process (a module static), used when `device=0` | A role keeps its index (`yin_event.device`) across a close and an open, as `ydev_roles` promises; the C table is the caller's, and in Python the caller is the process |
| Close order | `close()` of an output raises while an open `Rule` writes to it; `Rule.close()` raises while an open `Device` feeds it. A `Device` holds its `Rule`, a `Rule` its output, so the garbage collector closes them in the header's order. The MEX `clear` closes inputs with rules, then rules, then the rest | `ydev_rule_input()` on a closed output would take a freed lock. The header's contract is "close the box, then the rule, then the output" |
| Calls during `close()` | A call that takes the handle's locks counts itself; `close()` waits for those calls, then closes. After it, the state, the stats and the error stay readable | Outputs come from any thread, and `ydev_close()` frees the locks they take |
| Rig profile enums (`ysp-rigfile` 0.7.0.1, MEX 2.0.0) | A role's values that another module takes are that module's members (MEX: names): `family` a `ysp.box.Family` or a `ysp.rigfile.Family`, an eye role's `clock` a `ysp.eye.Clock`, a dpx role's `model` and `pixel_mode` `ysp.dpx`'s (`model` `None` for any), `source()`'s `kind` and `tier` `ysp.input`'s. `ysp.eye` and `ysp.dpx` are imported at the first eye or dpx role read; without them that read raises `ImportError` naming the distribution. `bind()` takes a member of either family class; `set_signal()` and `units_factor()` take `Units` and `SignalDevice`. `set_option()` keeps the file's JSON values (`"sdk"`, `"VIEWPixx"`) | `Device(**prof.desc(role))`, `Tracker(**prof.desc(role))` and `Dpx(**prof.desc(role))` need no conversion: the value is the class the callee checks. A rig without an eye tracker or a VPixx device needs neither binding. `set_option()` edits the file, so it takes the file's spelling, as the file's reader checks it |
| Enums (0.5.2.1, MEX 2.0.0) | Python: an argument is a member of its class (`ysp.box.Family.LINE`, `ysp.input.Kind.BOX`); a string, a bare int and a member of another class are refused with `TypeError`. A result is a member. MEX: an argument is its name (`'line'`, without case); a number is refused with `ysp_device:arg`; a result is a name, an output's flags a cell of names. Removed: the flat constants, `family()`, `family_name()`, `state_name()`, `strerror()`, `Device.family_name`, `Device.state_name`, `stats()['state_name']`, the MEX `'family'` command and the `*_name` fields. `Device(kind=)` refuses `Kind.KEYBOARD`: leave `kind` out for the family's kind. A rule choice's `kind` is a `Kind` member. The C range 9 to 15 (no name in ysp/input.h) could not be given in 0.5.2.1; 0.5.2.2 and MEX 2.1.0 take it as `Kind.user(n)` and `'user+n'` (docs/bindings.md, "Caller-reserved ranges"). `Device.pulse` is the method only: the property of the same name was never reachable. The event fields stay plain ints | One spelling for each value (docs/bindings.md, "One way: enums"). `desc.kind` 0 is the C header's "the family's kind" and also `YIN_KIND_KEYBOARD`, so the member would not mean what it says. `ErrorCode.name` and the exception's message replace `strerror()`. The events are tuples in a hot path; a member per field would cost an allocation per event |
| Integer arguments (0.5.2.1) | A bool, a float and a value out of range are refused for `device`, `baud`, `queue`, `max`, a code, a choice's `device`, `control` and `code`, `max_fires` and a `Sim` channel | `I` and `PyLong_AsUnsignedLong` wrapped `2**32 + 5` to 5; a wrapped code is a wrong trigger in the recording |
| Errors | `Error` with `args == (message, ErrorCode member)`; `Closed` for a closed handle; `wait_running()` returns `False` on a timeout | The output calls return a code and write no message (README.md, Conventions); the code is in the exception |
| MEX versions | `ysp_device` and `ysp_rigfile` 1.0.0, their own numbers; the second output of `'version'` is the header's. `ysp_device` 2.0.0 (2026-12-14): enums as names; the error id of an output call is the `ErrorCode` name (`ysp_device:timeout` was `ysp_device:error`). `ysp_rigfile` 2.0.0 (2026-12-14): enums as names, `'desc'` for eye and dpx roles. `ysp_rigfile` 1.1.0 (2026-11-16) adds `info.signals`, 1.2.0 (2026-12-13) a role's `eye` and `dpx` and `'set_option'`. `ysp_device` 1.0.1 (2026-10-27) passes `Inf` to `'wait_running'` as `INT64_MAX` (1.0.0 passed `INT64_MAX / 2`, because ysp/device.h 0.5.0 overflowed on `INT64_MAX`) | As `ysp_serial` |

### What is not bound, and why

| C | Why not |
|---|---|
| `desc.ring` and the records (`YDEV_REC_*`, the fit's records) | The ring is ysp/rt.h's (`yrt_ring`). `last_out()` gives the last write's times, and `stats()` the counters. A binding of the ring belongs with ysp/rt.h's |
| `desc.transport` (your own transport) | A transport in Python or MATLAB would run on the reader thread and call into the interpreter. `Sim` is the transport for tests |
| `desc.manual`, `desc.now`, `ydev_poll()` | Manual mode on a virtual clock is for the C tests and replays. The binding runs the reader thread on the real clock |
| `ydev_out_trigger()`, `ydev_trigger_fn()`, `ydev_trigger_channel()` | They need a ysp/screen.h screen in the same process; a PsychoPy or Psychtoolbox flip is not one. Send `pulse()` after the flip, a frame late, or use a response rule for responses |
| `ydev_params()` | The loader's and the designer's table, not a script's |
| `desc.read_timeout_ns`, `ydev_serial_transport()`, `ydev_role_device()` | Tuning and C plumbing |
| `yrig_open_device()` | `Device(**prof.desc(role))` is the same call (above) |
| `yrig_store_loopback()`, `yrig_read_loopback()`, `yrig_read_latency()`, `yrig_sha256()`, `yrig_add()`, the display's setters | The loopback tools (`device_out_latency`, `rigfile_bounds`, `rigfile_onset`, `rigfile_profile`) write the measured fields; a script reads them |

### Tests

| Where | What ran | Result |
|---|---|---|
| Windows 11, MSVC 14.51, CPython 3.14.3 | `pytest` on `ysp_device/tests` (21 tests) and `ysp_rigfile/tests` (10) | 30 pass, 1 skipped (the planted-folder test is POSIX only); 25 runs in a row passed after one fix (the stats' snapshot is published after the step that called the sink, so the test waits for it) |
| WSL2 Ubuntu 22.04, gcc 11.4, CPython 3.12.14 | The same, 10 runs; both extensions with `gcc -std=c99 -Wall -Wextra -Wshadow -Wfloat-conversion -Werror`; a C harness of `ysp_device_bind.h` (a simulated line board into the queue with a rule, a consumer thread, an output thread, an unplug, the closes) under ThreadSanitizer (3 runs) and ASan with UBSan | 31 pass in each run, the planted-folder refusal included; no warning; TSan, ASan and UBSan clean |
| MATLAB R2023a (MSVC), Octave 10.1 (MinGW) on Windows 11 | `test_mex_device.m`, both MEX files on simulated boards, 5 runs in one session each | PASS (59 checks) every run |
| Debian 12 (kernel 6.11.5 liquorix), i5-14500, gcc 12.2, CPython 3.12.14, Octave 7.3.0, 2026-12-14 | `ysp-device` 0.5.2.1: `pytest` on `ysp_device/tests`; `tools/gen_stubs.py --check ysp.device`; `stubtest ysp.device`; `test_mex_device.m` with `ysp_device` 2.0.0, without and with a `ysp_device` entry in `functionSignatures.json` | 24 pass; the stub is current; stubtest clean; PASS (87 checks), PASS (122 checks). The profile's desc-to-open round trip is skipped until `ysp_rigfile` gives names |
| The same machine, 2026-12-14, after `ysp_rigfile` 2.0.0 | `ysp-rigfile` 0.7.0.1: `pytest` on `ysp_rigfile/tests` with `ysp-device`, `ysp-eye` and `ysp-dpx` installed; `gen_stubs.py --check` and stubtest; `test_mex_device.m` and `test_mex_rigfile.m` | 22 pass (the desc round trips into `Device` on a `Sim`, `Tracker(fake=True)` and `Dpx` on the simulated system); stub current; stubtest clean; PASS (125 checks), PASS (45 checks) |
| Hardware | none | `list_ports()` listed no port on the development machine: no board was attached, so no device on this binding has run on hardware |

The Octave runs found a fault in `bindings/mex/ysp_mex_util.h`: Octave runs
a MEX file's exit hook on `clear` but keeps the library loaded, so the
hook flag stayed set, the handles opened after a `clear` were never closed,
and their reader threads crashed Octave at exit (2 of 3 exits after two
test runs in one session). `pm_cleanup()` now clears the flag; 0 of 6
exits crashed after the fix.

### Results: the binding's own costs

On 2026-10-25, Windows 11, i7-1360P, CPython 3.14.3, under
`psy-guard.sh time`, simulated boards
([bench.py](../bindings/python/ysp_device/bench.py)), two runs (the
ranges are the two runs):

| Measure | n per run | p50 | p95 | p99 | max |
|---|---|---|---|---|---|
| `poll()` per event, 2000 events a call | 10 calls | 0.22 to 0.26 us | 0.26 to 0.48 us | 0.26 to 0.48 us | 0.26 to 0.48 us |
| An event's `t` to `wait()` returning it (the sim's delivery delay set to about 0) | 300 | 126 to 154 us | 216 to 240 us | 0.95 to 2.0 ms | 1.9 to 2.1 ms |
| `pulse()` on a simulated TriggerBox, the call from Python | 600 | 27 us | 70 to 73 us | 294 to 404 us | 1.1 ms |

The `wait()` path is the reader's read, the map, the queue, the wake of a
thread blocked on a condition variable, and the GIL. It is a cost on top of
a real device's USB delivery, and it does not change the event's `t`, which
the reader stamped. The C call `ydev_out_pulse()` measured 5.3 to 8.7 us at
p50 (v0.2.0); the rest of `pulse()` is the Python call, the binding's lock
and the GIL. A Psychtoolbox or PsychoPy flip and the ysp_rt clock were not
compared: pair a reading of each clock before you mix their times.

## What needs the user's hardware

| Hardware | Checks | How |
|---|---|---|
| Teensy 4.x or Pico with the photodiode module | The firmware runs; identify; query widths on native USB; the fit on real USB delivery; edge minus flip onset; the bridge under a window | Steps 1 to 5 above |
| Unplugging that board during `--monitor` | LOST, reconnect by key, the gap | Pull the cable, put it back |
| The USB-serial adapter and a Teensy or Pico with `firmware/ysp_line/` | DTR as an output; write to edge for the adapter on this laptop | Wire the adapter's DTR to the board's pin 2 and the grounds together (3.3 V TTL adapter only). `device_out_latency --list`, then `device_out_latency --out lines:<adapter key> --in <board key>` |
| A Teensy, Pico or Arduino board alone | The board's outputs (`o`, `p`, `O`) and its own write-to-edge | Upload the new `firmware/ysp_line/`, wire pin 3 to pin 2, run `device_out_latency --out line:<board key>`. A classic Arduino (ATmega, USB-serial chip) works too, but its USB bridge adds its own latency |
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

- v0.8.0's port choice ran on Linux only, against pseudo-terminals. The
  Windows branches (the held list's SRWLOCK, COM names compared without
  case) did not build here. macOS gives no USB identity in the listing
  (`ysp/serial.h` lists names only), so a `serial:` key matches no macOS
  port and `port:` is the only key there; IOKit identity is not done.
  Root on Linux passes `TIOCEXCL`, so another process can open a held
  port; the held list covers instances of one implementation copy only.
- The `ysp/screen.h` match key for keyboard-mode boxes; HID, network and
  vendor transports; EyeLink markers. LSL markers are `ysp/net.h`'s
  (`ynet_out_mark()`); `ydev_out_mark()` text still goes to the log only.
- The parallel transport (`ydev_parallel_transport()`): compiled with
  MSVC, MinGW and gcc, never run on a port (no LPT port here;
  devices_spec 16, decision 12). v0.7.0's key checks ran on Linux only;
  the Windows branch (a base taken, a path refused) did not build here.
- ysp/parallel.h v0.5.0 also refuses the other platform's form:
  `ypar_open()` fails on `desc.base_addr` with ppdev (Linux) and on
  `desc.device` with InpOut (Windows), so `ysp.parallel.Port(base_addr=)`
  without `backend=DIRECT` raises. Before v0.5.0 it opened
  `/dev/parport0`. This layer's own check still fails earlier: at
  `ydev_open()`, not when the port opens after the wait.
- The rig profile's eye tracker and VPixx roles (v0.7.0): no device run,
  no loopback tool for their `latency` and `bounds`, and no CLI or binding
  setter for their options (edit the file). The player opens them from
  0.16.0 (docs/player.md, "How-to: use an eye tracker or a VPixx device"),
  run only against the fakes.
- The rig profile: `rigfile_bounds` and `rigfile_onset` (v0.4.0) ran on
  simulated boards and a generated CSV only. Not built: bounds of an `lsl`
  role (the LabStreamer), the line-in as the bounds' reference, one onset
  offset per display on a rig with two (`display` is one object), and the
  player that refuses a session below `min_tier`.
- Every vendor output: no TriggerBox, BioSemi, MMBT-S, c-pod or
  StimTracker was attached; their bytes come from documentation and
  open-source code (docs/box.md).
- A vendor device on this layer; inputs from a real board. The only
  timing numbers on a device are the host-timed outputs into the Teensy
  4.0 echo board, on Windows ([Host-timed pulses on a Teensy 4.0](#host-timed-pulses-on-a-teensy-40-v031))
  and on macOS ([Host-timed pulses on macOS](#host-timed-pulses-on-macos-v051)).
