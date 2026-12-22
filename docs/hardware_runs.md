# How-to: run each device header on its hardware for the first time

This guide tells you how to run the device headers on real hardware for
the first time. Most of them ran only on fakes, simulations and mocks.
The README's Headers table says "no device" for box, rigfile, net, eye
and dpx. ysp/parallel.h never opened a port.

Each run gives the hardware, the wiring, the steps, the pass criteria and
how to put the devices back as they were. The reference sections at the
end tell you which open item each run settles, where to record the
result, and which tools are missing.

The design notes are not in this guide. Each header's top comment is the
reference, and `docs/<name>.md` has the design notes. This guide cites a
header by its manual section (ysp/device.h, LIMITS), a doc by its section
(docs/device.md, "Measurements"), a program by its file, and docs/status.md by
row. To find a quoted text, search for it.

## Order of the runs

Do the runs in this order. Runs 1 and 2 give the references that the
later runs need: a board that stamps edges on the rig clock, and the
display's light.

| # | Device | Machines | Time | Unblocks |
|---|---|---|---|---|
| 1 | Teensy 4.x or RP2040 with `firmware/ysp_line` | Linux desktop, then Windows laptop and Mac mini | 2 h | the box line protocol on a board; device.h inputs; the device clock fit on a real clock; the reference for runs 2 to 10 |
| 1b | Teensy 4.x HID bench (prepare only) | Linux desktop | 30 min | the Raw HID descriptor and the hidraw permissions; the CDC half of hid_design.md 6.2 |
| 2 | Photodiode on the ysp_line board | Each platform: Linux desktop, Windows laptop, Mac mini | 1 h each | the first light measurement; `display.onset_offset_s`; the screen timing tier on each platform |
| 2b | Audio line-in loopback | Each platform | 1 h each | the first sound measurement; the audio tier (tier 3 today on every path) |
| 3 | Trigger outputs: TriggerBox, BioSemi, MMBT-S, DTR/RTS, parallel port | `<TRIGGER_MACHINE>` (the EEG rig) | 30 min a box | the first byte to a vendor box; each output's `latency` in the rig profile |
| 4 | Parallel port line input | the machine with the LPT port | 30 min | `ypar_read_status()` on a real port |
| 5 | Cedrus XID box | `<XID_MACHINE>` | 1.5 h | the first XID byte; an input with `bounds` (tier 1) |
| 6 | LSL (net.h) | Linux desktop and `<SECOND_MACHINE>` | 1.5 h | LSL across two machines; the clock offset over a real network |
| 7 | EyeLink | `<EYELINK_DISPLAY_PC>` | 4 h, with a 30 min session | eye.h on a tracker; the 0.7.0+ reads, restore list and connect commands; `late_s` for a gaze role; `both` pairing |
| 8 | Pupil Labs Neon, Pupil Labs Core | `<PUPIL_MACHINE>` | 2 h each | the Pupil backends against the real apps; their clocks and bracket widths |
| 9 | Webcam | Linux desktop | 1 h | the webcam pipeline on a live camera |
| 10 | VPixx (dpx.h) | Linux desktop (libdpx and its server are installed) | 3 h | dpx.h on a device: clock fit, DIN, DOUT, Pixel Mode, the PROPixx sequencer |

## Before you start

### Placeholders

Replace these with the facts of your rig.

| Placeholder | Meaning |
|---|---|
| `<SDL3_PREFIX>` | The SDL3 install, 3.4.18 or later (on the Linux desktop, the 3.4.18 prefix in your home folder) |
| `<BOARD_A_KEY>`, `<BOARD_B_KEY>` | The match keys of the two ysp_line boards, from `photodiode_check --list` |
| `<PORT>` | The board's port for an upload: `/dev/ttyACM0`, `COM3`, `/dev/cu.usbmodem...` |
| `<TRIGGER_MACHINE>`, `<XID_MACHINE>`, `<PUPIL_MACHINE>`, `<EYELINK_DISPLAY_PC>` | The machine that the device is on |
| `<SECOND_MACHINE>` | The second machine of the LSL run |
| `<HOST_PC_IP>` | The EyeLink Host PC's address |
| `<NEON_IP>`, `<CORE_HOST>` | The Neon phone's address; the address of the Pupil Capture machine |
| `<SERIAL>`, `<MODEL>` | The VPixx device's serial and model |
| `<KEY>`, `<XID_KEY>` | A box's match key, from `device_out_latency --list` |
| `<BOX_PORT>`, `<ADAPTER_PORT>`, `<ADAPTER_KEY>` | A box's or a USB-serial adapter's port name and match key |
| `<BASE>` | A parallel port's I/O base address on Windows, from Device Manager |
| `<OUT>`, `<IN>` | Audio output and input names, or a part of the name that only one device has |
| `<REPO>`, `<WORK_DIR>`, `<RUN_DIR>`, `<RIG_NAME>` | The repository, a work folder outside it, the run's folder, the rig's name |
| `<REMOTE_DATA_KEY>`, `<REMOTE_MARKERS_KEY>` | The LSL keys of the remote streams, from `net_stream_view --list` |
| `<PERIOD_NS>`, `<DTR_MEDIAN_NS>`, `<RAWHID_VALUE>` | Values that an earlier step prints |

### Measurement rules

These rules come from CLAUDE.md. Obey them for every timing run.

1. Run one timing measurement at a time. A second measuring job once
   showed up as a false regression.
2. Use a quiet machine. Stop all other work, builds too. (Earlier runs on
   the Windows laptop used a guard script that serializes timing jobs.
   That script is not in this repository.)
3. State the machine and the conditions with each number: CPU, OS and
   kernel, driver, display mode and rate, power (AC or battery), load and
   date.
4. A platform's timing tier comes from a photodiode or line-in run on
   that platform. It never comes from CI or from a vendor's claim.
5. Do not guess. If a run does not measure a value, write "not measured".

### What to save from each run

Make one folder for each run outside the repository, for example
`~/ysp-runs/<date>-<run>-<machine>/`. Put these items in it:

1. The full terminal output of each command
   (`command 2>&1 | tee out.txt`).
2. Each file that a program writes (`out_latency.txt`, `in_bounds.txt`,
   `run.csv`, `display_onset.txt`, EDF files, `session.json`).
3. A `conditions.txt` file. Write the items of rule 3 in it. Add
   `uname -a` (Linux, macOS) or `winver` (Windows), `git rev-parse HEAD`,
   and the device's model, serial and firmware version.
4. A photo of the wiring.

Raw results of earlier runs are in `tests/compare/serial_pulse/results/`
(docs/device.md, "Host-timed pulses on Linux"). Copy a run folder there only if you want it in the
repository.

### Builds

Linux. Use SDL 3.4.18 or later on X11:

```sh
cmake --preset linux -DSDL3_DIR=<SDL3_PREFIX>/lib/cmake/SDL3 -DYSP_BUILD_LOOPBACK=ON
cmake --build --preset linux
```

The programs are in `build/linux/`. An example is named `<lib>_<file>`,
for example `device_out_latency`, `rigfile_bounds`, `eye_check` and
`dpx_info`. Some have their own names: `photodiode_check`,
`trial_eeg_triggers`, `trial_fixation_check`, `net_labstreamer_flip`. A
program that opens a window needs SDL3.

The player and the pack tool (runs 3, 7, 8 and 10):

```sh
uv run --no-project python tools/vendor_pack.py --write
cmake --preset linux -DSDL3_DIR=<SDL3_PREFIX>/lib/cmake/SDL3 -DYSP_BUILD_LOOPBACK=ON \
      -DYSP_BUILD_PLAYER=ON -DYSP_BUILD_PACK=ON
cmake --build --preset linux --target ysp_player ypak
```

The player is `build/linux/player/ysp_player`. The pack tool is
`build/linux/pack/ypak`. The player's real runs were measured on Linux
X11 only (docs/player.md, "The player").

Windows. Set `SDL3_DIR` and `YSP_ANGLE_DIR`. Then run
`cmake --preset msvc-full` and `cmake --build --preset msvc-full`. This
preset builds the loopback programs. The programs are in
`build\msvc-full\Release\`.

macOS. Ninja must be on `PATH`:

```sh
cmake --preset macos -DSDL3_DIR=<SDL3_PREFIX>/lib/cmake/SDL3 -DYSP_BUILD_LOOPBACK=ON
cmake --build --preset macos
```

Python bindings. Runs 7, 8 and 10 use them for calls that no C program
makes. The bindings need CPython 3.11 or later:

```sh
uv venv --python 3.12 ~/ysp-venv
uv pip install --python ~/ysp-venv/bin/python ./bindings/python/ysp_input \
    ./bindings/python/ysp_eye ./bindings/python/ysp_dpx
```

### The rig profile

The rig profile is `profile.json` in the user's config folder
(`yrt_user_dir()`; ysp/rt.h, PER-USER FOLDERS):

| Platform | Folder |
|---|---|
| Linux | `$XDG_CONFIG_HOME/ysp/rig/` if that variable is an absolute path, else `~/.config/ysp/rig/` |
| macOS | `~/Library/Application Support/ysp/rig/` |
| Windows | `%APPDATA%\ysp\rig\` |

Make one profile for each rig before the first run:

```sh
build/linux/rigfile_profile --new <RIG_NAME>
```

`rigfile_profile --bind ROLE FAMILY KEY` binds a role. A new binding
removes the role's old numbers (docs/device.md, "How-to: keep a rig's devices and latencies in its rig profile"), so bind first and
measure next. Three tools write results into the profile:

- `device_out_latency --store` writes an output's `latency`.
- `rigfile_bounds --store` writes an input's `bounds`.
- `rigfile_onset --store` writes `display.onset_offset_s` and
  `display.latency`. The player gives the offset to the screen,
  so each onset in its data includes it.

Each result file goes to `loopback/<sha256>.txt` beside the profile.
`rigfile_profile` with no option prints the profile and checks each file.
Exit code 3 tells you that a file is missing or changed. That role then
runs at tier UNKNOWN (docs/device.md, "How-to: keep a rig's devices and latencies in its rig profile").

### Linux permissions

| Device node | Access | Notes |
|---|---|---|
| `/dev/ttyACM*`, `/dev/ttyUSB*` (Teensy, FTDI boxes) | the `dialout` group | The Linux desktop user is in `dialout`. No file in `tools/linux/` covers serial ports. ModemManager can probe a new CDC port (docs/serial.md, "The release of exclusive mode") |
| Teensy upload | PJRC's `00-teensy.rules` | From PJRC, not in this repository. `teensy_loader_cli` and arduino-cli uploads need it |
| `/dev/parport0` | the `lp` group and the `ppdev` module | The Linux desktop user is in `lp`. Load the module at boot with `/etc/modules-load.d/` (ysp/parallel.h, BACKENDS) |
| evdev, `/dev/uinput` | `tools/linux/70-ysp-input.rules` | Key times and raw mice |
| `hidraw` (Teensy Raw HID 16C0:0486), `/dev/uhid` | `tools/linux/70-ysp-input.rules`, lines 18 and 22 | Without the rule, both are `root:root 0600`. `uaccess` gives an ACL to the local seat only. Over SSH you need a group rule (docs/hid_design.md, "8. Permissions on Linux") |
| FTDI latency timer | a udev rule that sets `latency_timer` to 1 | The rule is in ysp/serial.h, LOW LATENCY, and docs/serial.md, "Low latency". The default timer is 16 ms |

To install the ysp rule file:

```sh
sudo cp tools/linux/70-ysp-input.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger
```

To remove it again:

```sh
sudo rm /etc/udev/rules.d/70-ysp-input.rules
sudo udevadm control --reload && sudo udevadm trigger
```

To keep ModemManager off a serial run, stop it. To keep it off on a rig,
mask it:

```sh
sudo systemctl stop ModemManager
sudo systemctl mask ModemManager
```

To undo this, run `sudo systemctl unmask ModemManager` and
`sudo systemctl start ModemManager`.

### Voltage

Teensy 4.x and RP2040 (Pico) pins are 3.3 V. They are not 5 V tolerant
(PJRC's and Raspberry Pi's specifications). The repository only says:
"check the box's output voltage against the board's input range first"
(docs/device.md, "How-to: measure an output's write-to-edge latency").

1. Measure each output with a meter before you connect it to a board.
2. Put a divider or a level shifter between a 5 V output and a board
   input. Parallel port data lines, trigger boxes and VPixx DOUT usually
   drive 5 V.
3. An RS-232-level DTR (up to 12 V) needs a level shifter
   (docs/device.md, "How-to: measure an output's write-to-edge latency").

### Display state on Linux

`photodiode_check` does not change the display mode. `test_screen_glx`
changes the CRTC's mode and gamma ramp on X screen 0 and puts them back.
If such a run stops before its end, restore the display:

```sh
xrandr --output <out> --mode 1920x1080 --rate 60 --gamma 1:1:1
```

## Run 1: the ysp_line board

**Hardware:** two boards. Each is a Teensy 4.0, a Teensy 4.1 or a
Raspberry Pi Pico. Board A is the device under test. Board B is the
reference. Jumper wires. The firmware reads one input, pin 2. It drives
up to 8 outputs; the first is pin 3 (ysp_line.ino, its top comment and `YSP_OUT_PINS`). The Teensy 4.0
that ran `firmware/ysp_echo` can be one of the boards. Flash `ysp_echo`
back onto it for run 1b.

**Prerequisites:**

1. arduino-cli with the Teensy core. (The firmware was compiled with
   Teensy core 1.62.0 and RP2040 core 6.3.0, docs/box.md, "The firmware build".)
2. PJRC's udev rule.
3. Find the USB type option of your core:
   `arduino-cli board details -b teensy:avr:teensy40`. Use USB type
   Serial. The firmware's match key `serial:16C0:0483:...` is the VID:PID
   of the Teensy Serial type.

**Steps:**

1. Compile the firmware and upload it to each board. For a Teensy 4.0:
   ```sh
   arduino-cli compile --fqbn teensy:avr:teensy40 firmware/ysp_line
   arduino-cli upload  --fqbn teensy:avr:teensy40 -p <PORT> firmware/ysp_line
   ```
   Use `teensy:avr:teensy41` for a 4.1. Use `rp2040:rp2040:rpipico` for a
   Pico (docs/device.md, "How-to: run the photodiode board").
2. Find the keys of the two boards:
   ```sh
   build/linux/photodiode_check --list
   ```
   A Teensy key is `serial:16C0:0483:<serial>:`. A Pico key is
   `serial:2E8A:000A::` (photodiode_check.c, its top comment). Copy the keys from the
   list. Do not type them from the serial number.
3. Check board A alone, with no wires:
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --monitor 30
   ```
4. Connect board A's pin 3 to its own pin 2. Run the self loop:
   ```sh
   build/linux/device_out_latency --out line:<BOARD_A_KEY> --n 200
   ```
   The program waits 6 s for the fit and sends 200 pulses of 5 ms. It
   prints n, missed, the latency distribution and the board's own "O"
   report times (docs/device.md, "How-to: measure an output's write-to-edge latency").
5. Remove the self loop. Connect board B's pin 3 to board A's pin 2.
   Connect the grounds.
6. Bind the input and measure its bounds:
   ```sh
   build/linux/rigfile_profile --bind photo line <BOARD_A_KEY>
   build/linux/rigfile_bounds --role photo --ref <BOARD_B_KEY> --store
   ```
   The program pulses board B's pin 200 times for 20 ms. It matches each
   of the 400 changes to an edge of board A (docs/device.md, "How-to: measure an input's bounds").
7. Check the profile: `build/linux/rigfile_profile`. The `photo` role
   shows its bounds with the check `ok`. The role in `profile.json` has
   this form (ysp/rigfile.h, THE FILE). `--store` writes the numbers. `n` is the
   number of matched changes, up to 400 (bounds.c):
   ```json
   "photo": {
     "family": "line",
     "key": "serial:16C0:0483:<serial>:",
     "bounds": { "date": "<date>", "hi_s": <hi>, "lo_s": <lo>, "n": <matched>, "sha256": "<file hash>" }
   }
   ```
8. Do steps 2 to 7 again on the Windows laptop (`msvc-full`) and on the
   Mac mini (`macos`).

**Save:** `out_latency.txt`, `in_bounds.txt`, the full output.

**Pass:**

- Step 3: the state goes to RUNNING. The identity is
  `ysp-line 1 teensy photodiode` (or `rp2040`). The fit gets a slope.
  The exit code is 0.
- Step 4: the exit code is 0. At least 90% of the pulses gave an edge
  (out_latency.c). Expect `missed` 0.
- Step 6: the exit code is 0. At least 90% of the 400 changes matched,
  and `extra` is 0 (bounds.c). An `extra` above 0 is a wire or
  contact fault (docs/device.md, "How-to: measure an input's bounds").
- The repository sets no numeric limit for the latency or the bounds.
  Compare with the simulation (`--sim`: DTR median 577 us, self loop
  122 us, docs/device.md, "Outputs"). Record the numbers.

### Run 1b: prepare the HID bench

docs/hid_design.md section 6.2 compares Raw HID with CDC on a Teensy.
The bench program (`tests/compare/hid_bench/hid_bench.c`) and
`include/ysp/hid.h` do not exist yet. The bench is step 4 of the order of
work in hid_design.md (:885-910). Only these parts can run now.

**Steps:**

1. Compile `firmware/ysp_hid_echo` for USB type Raw HID. Without
   `USB_RAWHID`, the sketch stops with `#error` (ysp_hid_echo.ino).
   Find the option value with
   `arduino-cli board details -b teensy:avr:teensy40`. Then compile and
   upload with `--fqbn teensy:avr:teensy40:usb=<RAWHID_VALUE>`.
2. Read the descriptor and the bus:
   ```sh
   lsusb -d 16c0:0486 -v
   lsusb -t
   ```
   Record the speed, each endpoint's type, `bInterval` and
   `wMaxPacketSize`.
3. Check the permissions of the hidraw node: `ls -l /dev/hidraw*` and
   `getfacl /dev/hidraw<N>`.
4. Check `/dev/uhid`: `ls -l /dev/uhid` and `getfacl /dev/uhid`.
5. The CDC half. Flash `firmware/ysp_echo` with USB type Serial. Run the
   functional check first (no timing, board_check.c, its top comment). Then run the C
   floor of serial_bench, the "Same board on CDC" row
   (docs/hid_design.md, "6.2 Round trip and stream: raw HID against CDC"):
   ```sh
   cc -O2 -Wall -Iinclude -o <RUN_DIR>/board_check tests/compare/serial_pulse/board_check.c -lpthread
   <RUN_DIR>/board_check /dev/ttyACM<N>
   cc -O2 -Wall -Iinclude -o <RUN_DIR>/raw_posix tests/compare/serial_bench/raw_posix.c -lpthread -lm
   <RUN_DIR>/raw_posix /dev/ttyACM<N> <RUN_DIR>
   ```

**Save:** the `lsusb` output, the `ls` and `getfacl` output,
`board_check`'s output, the `raw_posix` folder.

**Pass:** the descriptor shows Raw HID with 64-byte reports. Your user
can open the hidraw node without root, with the ysp rule installed.
`board_check` prints no FAIL.

## Run 2: the photodiode and the display tier

**Hardware:** board A from run 1. A photodiode module with a digital
(comparator) output. Opaque tape.

**Prerequisites:** on a new Linux rig, run the X11 probe first, in the X
session: `sh tests/probe/screen_x11/run.sh` from the repository root. Add
its column to docs/screen_x11_probe.md section 5.

**Wiring:**

1. Connect the module's digital output to pin 2 of board A. Connect the
   grounds.
2. The firmware reads light as HIGH. If your module gives LOW for light,
   do one of these:
   - Change `#define YSP_INVERT 0` to `1` in `firmware/ysp_line/ysp_line.ino`
     and upload again.
   - Keep the firmware and give `photodiode_check` the option `--invert`.
3. For a bare photodiode on an analog pin, set `YSP_ANALOG 1`, `YSP_PIN`,
   `YSP_HI` and `YSP_LO` in the sketch (docs/device.md, "How-to: run the photodiode board").
4. Tape the photodiode over the top-left corner of the display.

**Warning:** the patch flickers at up to 30 Hz. Do not run it where a
person who is sensitive to flicker can see the screen.

**Steps:**

1. Check the board with the photodiode. Move a hand over it:
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --monitor 20
   ```
2. Run the window test. The default is fullscreen on the primary
   display:
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --frames 3600 --csv run.csv
   ```
   The program prints the presentation path. Then it prints edge minus
   flip onset (n, mean, SD, p1, p50, p99) and the missing and extra
   edges. On Linux, do not give `--backend`. It takes only the Windows
   values `dxgi` and `composition`. AUTO selects GLX_OML on X11.
3. Store the offset:
   ```sh
   build/linux/rigfile_onset run.csv --store
   ```
   If the CSV has two presentation paths, add `--path N` to keep one path
   (docs/device.md, "How-to: set the display's onset offset from a photodiode run").
4. Do steps 2 and 3 again for each path that you use. On Windows, use
   `--backend dxgi` and then `--backend composition`. The Linux desktop
   has two X screens, and SDL 3 drives one screen in each process. If you
   use both screens, run once with `DISPLAY=:0.0` and once with
   `DISPLAY=:0.1`.
5. Do steps 1 to 4 on each platform: the Linux desktop, the Windows
   laptop and the Mac mini. Do them on each display mode and rate that
   you use.

**Do not use `screen_loopback` with this board.** docs/device.md, "How-to:
set the display's onset offset from a photodiode run", offers `screen_loopback <port> 3600 run.csv` as another way. That program
reads the binary `0xA5`/`0x5A` frames of `YBOX_PHOTO`. These frames come
from the sketch in its own comment (screen_loopback.c, its top comment). It does not
read the text lines of ysp_line. Use it only with a second board that
runs that sketch.

**Save:** `run.csv`, `display_onset.txt`, the full output. The first line
of the output names the backend and the path.

**Pass:**

- `photodiode_check` exits 0: no edge is missing, no edge is extra, and
  n is above 0. An edge must follow the onset within -2 ms to one period
  plus 30 ms (photodiode_check.c, the window check).
- `rigfile_onset` exits 0: at least 100 edges, one path, and a median
  under 1 s (onset.c, its top comment).
- The tier. The repository sets no numeric limit. A path keeps its tier
  if edge minus onset is constant: the SD is much less than one frame,
  and no outlier is the size of a frame. State the SD and p99 with the
  tier that you give.

**Note:** the player reads `display.onset_offset_s` and gives it
to the screen. `session.json` `display_onset_offset_s` shows the value of
each run (docs/player.md, "The display's onset offset"). In your own
program, give the value to `yscr_desc.onset_offset_ns`.

### Run 2b: the audio line-in loopback

**Hardware:** a 3.5 mm cable from line out to line in on one card. For
the TTL method, also a USB-serial adapter whose DTR drives a TTL into a
second input channel.

**Steps:**

1. Measure the round trip. This is an upper limit for the output latency:
   ```sh
   build/linux/audio_loopback_latency --device <OUT> --in <IN> --clicks 200 --csv loop.csv
   ```
   On Linux, AUTO is ALSA exclusive on both sides. It suspends PulseAudio
   while it is open. `audio_loopback_latency` keeps both sides on one
   backend, so use it in preference to `audio_loopback --line` on Linux.
2. For the output latency, measure the adapter's DTR latency first (run 3):
   `device_out_latency --out lines:<ADAPTER_KEY> --in <BOARD_A_KEY>`. The
   program prints `median_s` in seconds. Multiply it by 1e9 and round it:
   that is `<DTR_MEDIAN_NS>`.
3. Run the TTL method:
   ```sh
   build/linux/audio_loopback --line --device <OUT> --in <IN> --ttl-ch 1 \
       --ttl-dtr <ADAPTER_PORT> --ttl-latency-ns <DTR_MEDIAN_NS> --onsets 500 --db -30
   ```
   The program prints the value for `desc.onset_offset_ns` and the error
   of the OS's claim (audio_loopback.c, its top comment). The default click is
   -60 dBFS. `--db -30` gives more margin above the noise of a line input.
   The TTL channel detects a level above +0.25 of full scale
   (audio_loopback.c, the TTL detector). A line input is AC-coupled, so you can need a
   divider.

**Undo:** if a run stops before its end and the desktop has no sound,
run `pactl suspend-sink 0`.

**Save:** `loop.csv`, the full output of each step.

**Pass:** `audio_loopback_latency` exits 0 (it found each click).
`audio_loopback --line` exits 0 when it finds one click or more. It has
no stricter check (audio_loopback.c, the `--line` summary), so read the p1 to p99
spread yourself.

## Run 3: trigger outputs

**Hardware:** each box that you have. Board A as the reference. A scope,
if you have one. A divider or a level shifter for 5 V outputs.

**Wiring:**

1. Connect the box's bit 0 output to board A's pin 2. Use the divider if
   the box drives 5 V. Connect the grounds.
2. DTR: connect the adapter's DTR pin to pin 2. Use 3.3 V TTL adapters
   only.
3. Parallel port: connect data pin 2 (D0) to pin 2 of the board through
   the divider. LPT data lines usually drive 5 V. Connect a ground pin
   (18 to 25) to the board's ground.

**Steps:**

1. Find the keys: `build/linux/device_out_latency --list`. Cedrus and
   many trigger boxes use FTDI's default 0403:6001. Their keys need the
   serial number (ysp/device.h, MATCH KEYS).
2. Bind the output role. Then measure it into the profile. Do one box at
   a time. `device_out_latency --out` takes `FAMILY:KEY`. For the
   parallel port, the key itself starts with `parallel:`
   (out_latency.c, its top comment; ysp/device.h, MATCH KEYS):

   | Box | Bind | Measure |
   |---|---|---|
   | Brain Products TriggerBox | `rigfile_profile --bind trig triggerbox <KEY>` | `device_out_latency --out triggerbox:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | BioSemi USB trigger interface | `rigfile_profile --bind trig biosemi <KEY>` | `device_out_latency --out biosemi:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | Neurospec MMBT-S, switch P | `rigfile_profile --bind trig mmbts <KEY>` | `device_out_latency --out mmbts:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | MMBT-S, switch S (latched) | `rigfile_profile --bind trig mmbts <KEY>`, then `rigfile_profile --option trig latched true` | `device_out_latency --out mmbts-s:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | USB-serial DTR (bit 0) and RTS (bit 1) | `rigfile_profile --bind trig lines <KEY>` | `device_out_latency --out lines:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | Parallel port, Linux | `rigfile_profile --bind trig parallel parallel:/dev/parport<N>` | `device_out_latency --out parallel:parallel:/dev/parport<N> --in <BOARD_A_KEY> --store --role trig` |
   | Parallel port, Windows | `rigfile_profile --bind trig parallel parallel:0x<BASE>` | `device_out_latency --out parallel:parallel:0x<BASE> --in <BOARD_A_KEY> --store --role trig` |

   BioSemi and MMBT-S switch P hold each code for 8 ms. device.h refuses
   a fixed-width family's width other than 0 or 8 ms within 1 ms
   (ysp/device.h, OUTPUTS). For these two families, `device_out_latency`
   pulses 8 ms by default, and `--store` writes the role's `pulse_s`
   0.008 (out_latency.c, the header comment). The other families pulse
   5 ms by default (`--width`).

   On Linux, ppdev gives each port its own device: the first is
   `/dev/parport0`, and a PCIe card is often `/dev/parport1`
   (`ls /dev/parport*`). On Linux, use the device path: ysp/device.h
   refuses a `parallel:0x<BASE>` key and names the path form.
   If the open fails, the message gives the reason, for example
   `open(/dev/parport1): Permission denied` (add the user to group `lp`).
3. Check every data line in one run. Board A has one input, so the
   program asks you to move the wire. Connect data line 0 (bit 0) to
   board A's pin 2, through the divider for a 5 V output. Then run the
   command for your box:
   ```sh
   build/linux/device_out_latency --out <FAMILY>:<KEY> --in <BOARD_A_KEY> --walk | tee walk.txt
   ```
   Use the `--out` value of step 2. For each line (8 lines; 2 for DTR
   and RTS), the program shows the line on stderr and waits. Move the
   wire to that line and push Enter. **Caution:** with a divider, move the
   divider's input and keep the divider between the line and pin 2. A
   5 V line on pin 2 can damage a Teensy 4.x or an RP2040. The program
   sends each one-bit code (1, 2, 4, ...) 10 times (`--n`) and counts the
   edges. At the end it prints a table: one row for each wired line, one
   column for each code (0x1, 0x2, ...), and the median latency of each
   line. A box with fewer lines than its family takes `--lines N`. A scope
   on all lines is an alternative.
   `parallel_trigger --port <PORT> 0x02` sends one code to a parallel
   port (`--port`: `/dev/parport<N>` on Linux, `0x<BASE>` on Windows).
   Without `--port`, it opens the only port the system lists; with none or
   several, it stops and names each port found with its base
   (docs/parallel.md, "The only port listed").
4. On Windows, install InpOut as administrator: `inpoutx64.dll` and its
   driver (ysp/parallel.h, BACKENDS; docs/parallel.md). Memory Integrity or the
   driver blocklist can block the driver (docs/devices_spec.md, "2.3 Device facts that shape the design"). Then do
   the Windows parallel row of step 2. Get the base from Device Manager,
   or run `parallel_trigger` without `--port`: with one LPT port it uses
   that port's base and prints it; with none or several, the message
   lists what Windows found. The Windows lookup has not run on a machine
   with a port. Before you trigger, compare the base that it prints with
   the first I/O range in Device Manager (the port, Resources). On a card
   with two ranges (SPP and ECP), record both ranges and the base found:
   this run confirms that the first range is the SPP base
   (docs/parallel.md, "The only port listed"). Use a 64-bit build: a
   32-bit process on 64-bit Windows cannot read the base.
5. Codes at the flip in the player (optional). Copy `tests/player/oddball/`
   into `<WORK_DIR>`. Put your box's family in the `trig` role's `family`
   list. The definition's `pulse_s` is 0.002. For BioSemi and MMBT-S
   switch P, the profile's `pulse_s` 0.008 from step 2 replaces it: the
   rig's width wins (player/lower.c; ysp/rigfile.h, OUTPUTS). Do not edit
   the definition. Then run:
   ```sh
   <REPO>/build/linux/pack/ypak build pack.json -o oddball.ysppak
   <REPO>/build/linux/player/ysp_player oddball.ysppak --out <RUN_DIR>/data \
       --field participant=1 --allow-below-tier resp,trig --max-trials 20
   ```
   To see the code against the light, connect the box's bit 0 to board A
   and a photodiode to board B. The definition asks for tier 1 on the
   display and tier 2 on `resp`. Remove a role from
   `--allow-below-tier` when it has a checked loopback. The player's real
   runs were measured on Linux X11 only (docs/player.md, "The player"). On a Windows
   EEG rig, this step runs on an unchecked platform.

   For the parallel port, put `parallel` in the `trig` role's `family`
   list. The player opens a `parallel` role
   (player/lower.c, `pl_role_open()`; docs/player.md, "How-to: run a
   session", step 4). Give the key of step 2: the device path on Linux
   (`parallel:/dev/parport<N>`), the base on Windows
   (`parallel:0x<BASE>`). For a check without the player, run
   `build/linux/trial_eeg_triggers --reps 5`. It opens the profile's
   `trig` role and writes stimulus, response and end codes
   (examples/device/trial_eeg_triggers.c, its top comment).

After step 2, the role in `profile.json` has this form. `--store` writes
the numbers. The form is that of tests/adapt/rigfile_test.c.
For BioSemi and MMBT-S switch P, `--store` also writes `pulse_s` 0.008.
For another family, if the rig must fix a width, run
`build/linux/rigfile_profile --pulse trig 0.002` (`--pulse trig null`
removes it):

```json
"trig": {
  "family": "triggerbox",
  "key": "serial:0403:6001:<serial>:",
  "latency": { "date": "<date>", "max_s": <max>, "median_s": <median>, "n": 200,
               "p5_s": <p5>, "p95_s": <p95>, "sha256": "<file hash>" },
  "pulse_s": 0.002
}
```

**Save:** each `out_latency.txt` (rename it for the box), `walk.txt` of
step 3 (rename it for the box), the player's data folder.

**Pass:**

- `device_out_latency` exits 0 (at least 90% of 200 pulses gave an
  edge). Expect `missed` 0.
- Step 3: `device_out_latency --walk` exits 0. Each line's own code gave
  an edge for at least 9 of 10 pulses, and no other code gave an edge.
  Exit 2 means that stdin ended before the last line.
- `width_at_input_median_s` is within 1 ms of the width that you asked
  for. It is 8 ms for BioSemi and MMBT-S switch P.
- The repository sets no latency limit. For comparison: host-timed
  pulses into the Teensy echo board on Linux had a width error of -1.0 to
  +0.1 us median, p99 within +39 us (docs/device.md, "Host-timed pulses on Linux").

## Run 4: parallel port line input

**Wiring:** the status inputs are pin 10 (ACK), 11 (BUSY), 12 (PAPER),
13 (SELECT) and 15 (ERROR) (ysp/parallel.h, REGISTER MODEL, and its
`YPAR_STATUS_*` masks). Most ports pull
them up. A wire from the pin to a ground pin (18 to 25) gives a low
level. No wire gives a high level. Do not drive these pins from a
Teensy 4.x or an RP2040 output: a 5 V pull-up into a 3.3 V pin needs a
level shifter.

**Steps:**

1. With no wire, read the status once:
   ```sh
   build/linux/parallel_trigger 0x00
   ```
   The program pulses the data lines with code 0 (no change). Then it
   prints `status = 0x.. busy= ack= paper= select= error=`. Without
   `--port`, it opens the only port the system lists and prints its name
   and base. With two ports, it stops and lists them: give one with
   `--port /dev/parport<N>`.
2. Connect one status pin to ground. Run the program again. Do this for
   each of the five pins. BUSY is inverted in the hardware.
3. On Windows, do steps 1 and 2 after the InpOut install of run 3, step 4.
   With one LPT port, `parallel_trigger 0x00` finds its base. Else give
   the base from Device Manager: `parallel_trigger --port 0x<BASE> 0x00`.

**Save:** the output of each read, with the pin that was grounded.

**Pass:** each status pin's bit changes when you ground the pin. No other
bit changes.

## Run 5: Cedrus XID box

**Prerequisites:** the box on USB (FTDI 0403:6001) and the FTDI latency
timer rule. ysp speaks XID2 only. XID1 (`ah`) boxes are not supported
(ysp/box.h, OUTPUTS). ysp opens the port at 115200 baud. For a box at another
rate, set the `baud` option (docs/box.md, "XID input layout against its sources").

**Steps:**

1. Find the key: `build/linux/photodiode_check --list`.
2. Monitor the box. Push each button:
   ```sh
   build/linux/photodiode_check --key <XID_KEY> --family xid --monitor 30
   ```
   The program prints each push and release, the identity (product, model
   and firmware from `_d2`, `_d3` and `_d4`), the fit and the tier. If the
   box was in mode 1 or 2, ysp changes it to XID mode. The identity then
   says "(was mode 1 or 2)" (ysp/device.h, LIFECYCLE).
3. Connect board B's pin 3 to the box. Use an optocoupler or a
   solid-state relay across one button, or the box's external input if it
   has one. (A mechanical relay's bounce goes into the bounds.)
4. Bind the role with button names. Then measure its bounds:
   ```sh
   build/linux/rigfile_profile --bind resp xid <XID_KEY>
   build/linux/rigfile_profile --option resp buttons '{"1":"left","2":"right"}'
   build/linux/rigfile_bounds --role resp --ref <BOARD_B_KEY> --store
   ```
5. Outputs. Connect the box's output line 1 to board A's pin 2. Measure
   the voltage first. Then run:
   ```sh
   build/linux/device_out_latency --out xid:<XID_KEY> --in <BOARD_A_KEY>
   ```
   XID outputs are whole milliseconds (ysp/box.h, OUTPUTS).

A StimTracker's light sensor cannot be checked against the display with
the programs in this repository (see "Reference: missing tools").

**Save:** the monitor output, `in_bounds.txt`, `out_latency.txt`.

**Pass:**

- Step 2: the state goes to RUNNING. Each push and each release shows
  once. The `garbage` count is 0.
- Step 4: the exit code is 0 (90% matched, `extra` 0).
- Step 5: the exit code is 0.

## Run 6: LSL (net.h)

**Prerequisites:**

1. liblsl on the ysp machine. The Linux desktop has
   `/usr/local/lib/liblsl.so` (1.16.2). `tools/vendor_lsl.py --write`
   gets 1.17.7 for Ubuntu (noble or jammy). Nobody has checked that this
   build loads on Debian 12. If liblsl is not on the library path, give
   its file in `YSP_LSL_PATH` (docs/net.md, "How-to: get liblsl").
2. A second machine, `<SECOND_MACHINE>`, on the same wired subnet. It
   needs LabRecorder and Python with pylsl
   (`uv run --no-project --with pylsl python ...`). If pylsl cannot find
   liblsl, set `PYLSL_LIB` to the liblsl file.
3. Multicast and UDP between the two machines. The repository has no
   firewall notes. Let LSL's ports through on both machines.

**Steps:**

1. On the ysp machine, check liblsl alone:
   ```sh
   build/linux/net_loopback --two
   ```
2. On `<SECOND_MACHINE>`, start two outlets. Save this script as
   `remote_lsl.py` and run it. It gives each sample an explicit time,
   `t0 + n / 1000`. Without explicit times, liblsl dates the samples of a
   chunk back from the push, and net.h counts a gap of more than 1.5
   periods (ysp/net.h, `ynet__gap_check()`):
   ```python
   import time, pylsl
   m = pylsl.StreamOutlet(pylsl.StreamInfo("remote-markers", "Markers", 1, 0, "string", "remote-markers-1"))
   d = pylsl.StreamOutlet(pylsl.StreamInfo("remote-data", "EEG", 4, 1000, "float32", "remote-data-1"))
   t0 = pylsl.local_clock()
   n = 0
   while True:
       now = pylsl.local_clock()
       while t0 + n / 1000.0 <= now:
           t = t0 + n / 1000.0
           d.push_sample([float(n), 0.0, 0.0, 0.0], t)
           if n % 1000 == 0:
               m.push_sample(["remote %d" % (n // 1000)], t)
           n += 1
       time.sleep(0.002)
   ```
3. On the ysp machine, list the streams. Read the data stream for
   10 minutes and the markers for 1 minute:
   ```sh
   build/linux/net_stream_view --list
   build/linux/net_stream_view --key <REMOTE_DATA_KEY> --seconds 600
   build/linux/net_stream_view --key <REMOTE_MARKERS_KEY> --seconds 60
   ```
   Each second the program prints the sample count, Hz, gaps, missing,
   drops, the `offset` (liblsl's time correction), `rtt`, and the ppm,
   points and spread of the remote fit.
4. From the ysp machine to the other machine. Start LabRecorder on
   `<SECOND_MACHINE>`. Then run:
   ```sh
   build/linux/net_marker_send --n 600 --interval 0.1 --wait 60
   ```
   Select the stream in LabRecorder and record. Open the XDF file and
   count the markers.
5. Run step 3's data stream for 30 minutes, for the drift of the offset.
6. LabStreamer, if you have one. Build `net_labstreamer_flip` (it needs
   SDL3). Run it as docs/net.md, "LabStreamer hand test", tells you. On Linux, do not give
   `--backend`.

**Save:** the output of each `net_stream_view` run, the XDF file, the
output of `net_marker_send`.

**Pass:**

- Step 1: exit code 0. (77 means that no liblsl was found.)
- Step 3: about 1000 samples a second; 0 gaps, 0 missing and 0 drops; an
  offset and a round trip on each line. docs/net.md, "LabStreamer hand test", step 4, gives the
  same checks for one machine.
- Step 4: 600 of 600 markers in the XDF file, in order.
  `net_marker_send` exits 0.
- These steps do not measure the accuracy of the offset (see
  "Reference: missing tools"). Record the offset, its drift over
  30 minutes and the round trip. Write that the accuracy is not measured.

## Run 7: EyeLink

**Prerequisites:**

1. The EyeLink Developers Kit 2.0 or later on `<EYELINK_DISPLAY_PC>`. On
   Debian and Ubuntu, SR Research's apt repository puts `libeyelink_core`
   in `/usr/lib/x86_64-linux-gnu/` (docs/eye.md, "How-to: get libeyelink_core"). In other places,
   give the file in `YSP_EYELINK_PATH`.
2. The network. Put the display PC's Ethernet port on the subnet of the
   Host PC. SR Research's default is 100.1.1.1 for the Host PC and
   100.1.1.2/255.255.255.0 for the display PC. Check your Host PC. The
   library binds UDP port 4000 (docs/eye.md, "The library's behavior"). Let it through the
   firewall.
3. The library asks for SCHED_RR 99 at each connect (docs/eye.md, "The library's behavior").
   With an `rtprio` grant below 99, it prints a warning and continues.

**The tracker's state.** These steps change the tracker. Step 2 saves the
settings first, and the last step writes them back. A calibration stays
until the next calibration: calibrate again before the next real session.

**Steps:**

1. Check the library without a tracker: `build/linux/eye_check --dummy`.
2. Save the tracker's settings. Save this script as `el_save.py`, and run
   it with `~/ysp-venv/bin/python el_save.py`. It writes
   `eyelink_before.json`. A name that the tracker refuses gets `null`:
   ```python
   import json, ysp.eye as ye
   NAMES = ["sample_rate", "screen_pixel_coords", "calibration_type",
            "file_sample_data", "link_sample_data", "file_event_filter",
            "link_event_filter", "binocular_enabled"]
   t = ye.Tracker(ye.Backend.EYELINK, address="<HOST_PC_IP>", eyelink_restore=NAMES)
   assert t.wait_running(10)
   json.dump(t.eyelink_saved(), open("eyelink_before.json", "w"), indent=1)
   t.close()
   ```
3. Connect and read for one minute with each clock map:
   ```sh
   build/linux/eye_check --address <HOST_PC_IP> --seconds 60
   build/linux/eye_check --address <HOST_PC_IP> --seconds 60 --clock sdk
   ```
   Each second the program prints the state, the measured Hz, the
   latency, BRACKET minus SDK, the bracket width and spread, the probes
   without a reply, EyeLink's mode bits (`mode`; 0x4 is record mode,
   `yeye_stats.eyelink_mode` in ysp/eye.h), and the gaze. It sends the mark `eye_check <n>` each
   second. To set the tracker's screen to your display, add
   `--screen 1920 1080 --restore screen_pixel_coords`. `--screen` sets
   the Host PC's `screen_pixel_coords` (`desc.screen_w`, `screen_h`), and
   `--restore` puts the old value back at the close, so step 7 reads the
   tracker's own value.
4. While step 3 runs, list the policies of the threads (item 6 of
   docs/eye.md, "What a loopback must measure"):
   ```sh
   ps -eLo pid,tid,cls,rtprio,comm | grep eye_check
   ```
5. Receive an EDF file. The Host PC takes 8.3 file names:
   ```sh
   build/linux/eye_check --address <HOST_PC_IP> --seconds 20 --edf YSP1.EDF --out ysp1.edf
   ```
   Open `ysp1.edf` in Data Viewer, or convert it with `edf2asc`. Find the
   20 `eye_check <n>` messages (item 3 of docs/eye.md, "What a loopback must measure"). `YSP1.EDF`
   stays on the Host PC. Delete it with the Host PC's file tools, or keep
   it.
6. Compare BRACKET with SDK over 30 minutes (item 2):
   ```sh
   build/linux/eye_check --address <HOST_PC_IP> --seconds 1800 > bracket_sdk_1800.txt
   ```
7. Variables, the restore list and connect commands. Run `eye_check`
   twice. The first run saves the names, sends a connect command and
   reads the names; its close writes the saved values back. The second
   run reads the names again:
   ```sh
   NAMES="sample_rate screen_pixel_coords calibration_type file_sample_data
          link_sample_data file_event_filter link_event_filter"
   SAVE=""; READ=""
   for n in $NAMES; do SAVE="$SAVE --restore $n"; READ="$READ --read $n"; done
   build/linux/eye_check --address <HOST_PC_IP> --seconds 2 $SAVE \
       --command "sample_rate = 500" $READ --read no_such_variable
   build/linux/eye_check --address <HOST_PC_IP> --seconds 2 $READ
   ```
   The first connect reads each name before any command. Then it sends
   `sample_rate = 500`. The program prints `commands_failed`, a line
   `saved <name> = "<value>"` for each name, and a line
   `read <name> = "<value>"` for each read. At the end it prints the
   log's COMMAND records (`log: save`, `connect`, `read`, `restore`),
   each with the tracker's reply. The `restore` records are the writes at
   the close. In the second run, the `read` lines are the values after
   the restore. Values show between double quotes, so a line end in a
   reply shows as a line break before the closing quote.
8. Calibration, accept. Run:
   ```sh
   ~/ysp-venv/bin/python bindings/python/ysp_eye/example.py --eyelink <HOST_PC_IP>
   ```
   The script calibrates, records three marked trials and receives the
   EDF file. It prints each target position but draws nothing; the
   operator works at the Host PC. At the result it always calls
   `cal_accept()` (example.py). It opens `demo.edf` on the Host PC
   and sends `screen_pixel_coords` for 1920 x 1080.
9. Calibration, discard (item 5 of docs/eye.md, "What a loopback must measure"). This script calls
   `cal_stop()` at the result:
   ```sh
   ~/ysp-venv/bin/python - <<'EOF'
   import ysp.eye as ye
   t = ye.Tracker(ye.Backend.EYELINK, address="<HOST_PC_IP>")
   assert t.wait_running(10)
   t.cal_start(ye.CalWhat.CALIBRATE)
   while True:
       c = t.cal_poll()
       if c.state == ye.CalState.RESULT:
           print("result:", c.message or c.result)
           t.cal_stop()
       elif c.state in (ye.CalState.DONE, ye.CalState.FAILED, ye.CalState.ABORTED):
           print("calibration:", c.state.name)
           break
   t.close()
   EOF
   ```
   Then run a short validation at the Host PC. The tracker must use the
   calibration of step 8.
10. A gaze role in the player. Build the gaze pack and bind the tracker:
    ```sh
    cd <WORK_DIR> && cp <REPO>/tests/player/gaze/*.json .
    <REPO>/build/linux/pack/ypak build pack.json -o gaze.ysppak
    <REPO>/build/linux/rigfile_profile --bind tracker eyelink eyelink:<HOST_PC_IP>
    <REPO>/build/linux/rigfile_profile --eye-signal eye tracker both display_px
    <REPO>/build/linux/rigfile_profile --option tracker restore '["sample_rate", "screen_pixel_coords"]'
    ```
    `--eye-signal` does not set `late_s` (profile.c, its top comment). Open the
    profile and add `"late_s": 0.05` to `signals.eye`. The profile then
    has this form (checked with `rigfile_profile`, rigfile.h 0.12.0):
    ```json
    "roles": {
      "tracker": {
        "family": "eyelink",
        "key": "eyelink:<HOST_PC_IP>",
        "options": { "restore": ["sample_rate", "screen_pixel_coords"] }
      }
    },
    "signals": {
      "eye": { "adapter": "eye", "eye": "both", "late_s": 0.05, "role": "tracker", "units": "display_px" }
    }
    ```
    To send commands at each connect, add the option `commands`, for
    example `rigfile_profile --option tracker commands '["sample_rate = 1000"]'`.
    Then run:
    ```sh
    <REPO>/build/linux/player/ysp_player gaze.ysppak --out run1 --field participant=1
    ```
    If the player refuses the role for its tier, add
    `--allow-below-tier tracker`. In `run1/session.json`, find the entry
    of the list `signal_roles` for the role `eye`. It has `late_seen_s`,
    `samples`, `track_losses`, `one_eye` and `before_start`. Set `late_s`
    to `late_seen_s` plus a margin (docs/player.md, "Where each bound comes from"). Run again
    into `run2`. During `run2`, close one eye for 2 s. Then close both eyes
    for 2 s.
11. Do step 10 again in binocular mode at each sample rate that you use:
    500, 1000 and 2000 Hz (item 4 of docs/eye.md, "What a loopback must measure").
12. Write the saved settings back. Run this script with
    `eyelink_before.json` from step 2 in the folder. It writes numbers
    with spaces, as ysp/eye.h does (ysp/eye.h, SAVE AND RESTORE):
    ```sh
    ~/ysp-venv/bin/python - <<'EOF'
    import json, ysp.eye as ye
    def value(v):
        p = v.strip().split(",")
        try:
            [float(x) for x in p]
            return " ".join(p)
        except ValueError:
            return v.strip()
    saved = json.load(open("eyelink_before.json"))
    t = ye.Tracker(ye.Backend.EYELINK, address="<HOST_PC_IP>")
    assert t.wait_running(10)
    for k, v in saved.items():
        if v is not None:
            print(k, t.command("%s = %s" % (k, value(v))))
    t.close()
    EOF
    ```
    Delete `demo.edf` and the player's EDF files on the Host PC if you do
    not keep them.

**Save:** the output of each step, `eyelink_before.json`, `ysp1.edf`,
`bracket_sdk_1800.txt`, the two player data folders.

**Pass:**

- Steps 1 and 3: exit code 0. The measured Hz equals the tracker's rate.
  The BRACKET width is under the 2 ms default limit (docs/eye.md, "Decisions").
  The no-reply probes are 0 or a few.
- Step 5: the file arrives, and it has each mark.
- Step 7:
  - Both runs exit 0.
  - In the first run, for each name that no command changes (all names
    but `sample_rate`), the `saved` value equals the `read` value.
  - In the first run, the `read` value of `sample_rate` is `500`.
  - Each `read` value of the second run equals the `saved` value of the
    first run. For `sample_rate` this shows the restore. Each `restore`
    record of the first run is `ok`.
  - `no_such_variable` gives `the tracker refused or failed: Unknown
    Variable Name` (`YEYE_ERR_TRACKER`; ysp/eye.h, MESSAGES AND COMMANDS).
  - `commands_failed` is 0.
  - Record whether a reply ends with a line end (a line break before the
    closing quote), and whether `screen_pixel_coords` comes back with
    commas.
- Step 9: the validation shows the calibration of step 8.
- Step 10, `run2`: `late_seen_s` is at most `late_s`. `track_losses` is
  above 0. `one_eye` is a total for the session: it is above 0 after the
  one-eye closure. The top-level `input_bridge` has `overwritten` 0 and
  `lost` 0. These are the checks of tests/player/real_test.py.
- Step 10, `run1`, the tracker's log (player 0.20.0; docs/player.md,
  "The tracker's log"):
  - `events.csv` has an `eye_command` row with `text` `save` and `code`
    0 for each name of the `restore` option, before the first trial.
    Each one has the `eye_text` rows `read <name>` and `reply <value>`.
  - After the `eye_file` row `receive`, it has an `eye_command` row
    `restore` with `code` 0 for each saved name.
  - With the `commands` option: an `eye_command` row `connect` for each
    command, with `code` 0.
  - `session.json` `devices_end`, role `tracker`: `commands_failed` 0,
    and `eyelink_mode` has the bit 0x4 (`YEYE_EL_MODE_RECORD`, record
    mode). `device_ring_lost` is 0.
  - `streams/tracker_clocks.csv` has about one row a second. Record the
    p50 and max of `bracket_width_s` and `latency_s`.
- Step 12: each command returns without an error.

## Run 8: Pupil Labs Neon and Core

**Prerequisites:**

- Neon: the Companion app on the phone, on the rig's network, with a
  fixed address `<NEON_IP>` (docs/device.md, "How-to: name an eye tracker and a VPixx device in the rig profile"). The app's HTTP API is
  on port 8080. The RTSP and Time Echo ports come from `GET /api/status`.
  Neon needs no library.
- Core: Pupil Capture 2.0 or later on `<CORE_HOST>` (127.0.0.1 if it is
  on the same machine). Pupil Remote is on port 50020. Each connect
  starts the Annotation_Capture plugin.

**Steps:**

1. Neon. Start a recording in the Companion app. Then run this script. It
   reads for 60 s and sends one mark each second. Stop the recording in
   the app after the script ends:
   ```sh
   ~/ysp-venv/bin/python - <<'EOF'
   import time, ysp.eye as ye
   t = ye.Tracker(ye.Backend.PUPIL_NEON, address="<NEON_IP>", port=8080)
   assert t.wait_running(10)
   print(t.info())
   for i in range(60):
       time.sleep(1)
       s = t.stats()
       t.mark("ysp %d" % i)
       print(i, s["measured_hz"], s["latency"], s["latency_max"],
             s["bracket"]["width"], s["bracket"]["rejected"], s["link_gaps"])
   t.close()
   EOF
   ```
2. Neon over TCP. Do step 1 again with `neon_tcp=True` in `ye.Tracker`
   (profile option `tcp`).
3. Core. Run `eye_check` for 60 s. It sends a connect command, starts
   Capture's recording with a notification, sends one mark each second,
   and stops the recording with a notification before the close:
   ```sh
   build/linux/eye_check --backend core --address <CORE_HOST> --port 50020 --seconds 60 \
       --command v --no-record --notify recording.should_start --notify-end recording.should_stop
   ```
   `--no-record` keeps the program's own record start out of the run, so
   that only the notifications start and stop the recording. Each second
   it prints the measured Hz, the latency and the bracket width. At the
   end it prints the log's `connect` and `notify` records, each with
   Capture's reply (`Message forwarded.` for a notification).

   Pupil Capture must start a recording, and stop it at the end.
4. Do step 1 or 3 on Wi-Fi and on a wired network, for the bracket widths
   (item 9 of docs/eye.md, "What a device run must verify").
5. A gaze role. The player refuses `display_px` for a Pupil tracker
   (docs/player.md, "How-to: read gaze into a gaze role"). Copy `tests/player/gaze/experiment.json` and
   `pack.json`. Set the gaze role's `units` to `device`. Then bind:
   ```sh
   <REPO>/build/linux/rigfile_profile --bind tracker pupil_neon pupil_neon:<NEON_IP>:8080
   <REPO>/build/linux/rigfile_profile --eye-signal eye tracker both device
   ```
   Add `late_s` 0.05 and measure `late_seen_s` as in run 7, step 10. The
   example's layout is in display pixels, so check only the counts in
   `session.json`. The roles in the profile have this form
   (bindings/python/ysp_rigfile/tests/test_rigfile.py). Use
   `tcp` only if step 2 showed that the app accepts it:
   ```json
   "neon": { "family": "pupil_neon", "key": "pupil_neon:<NEON_IP>:8080", "options": { "tcp": true } },
   "core": { "family": "pupil_core", "key": "pupil_core:<CORE_HOST>:50020" }
   ```

**Save:** the output of each step, the recordings.

**Pass:**

- RUNNING within 10 s. The measured Hz equals the device's rate.
- The marks show in the recording: Neon events in Pupil Cloud or Neon
  Player, Core annotations in Pupil Player.
- The bracket width is under the default limit: Neon 20 ms, Core 5 ms.
- `link_gaps` is 0 on a wired network.
- Step 3: `eye_check` exits 0, each `notify` line is `ok`, and Capture
  made one recording.

## Run 9: webcam

**Steps:**

1. Get ONNX Runtime and the models:
   `uv run --no-project python tools/vendor_eye_cam.py --write`.
2. Run the example (docs/eye.md, "How-to: run the example"):
   ```sh
   build/linux/eye_webcam --lib third_party/onnxruntime/linux_x64/libonnxruntime.so \
       --models third_party/eye_cam/models --ppd 40
   ```
   Push C to calibrate (13 targets). Push V to validate (9 targets).
3. Run it for 5 minutes with `--threads 1`, `--threads 2` and
   `--threads 4`. Validate three times each (docs/eye.md, "Webcam: what a camera run must measure").

**Save:** the output of each run.

**Pass:** about 28 ms a frame at 2 threads, inside the 33 ms of a 30 fps
camera (docs/eye.md, "Webcam stage times"). No frame is refused for a stall. The
program prints the validation error.

## Run 10: VPixx (dpx.h)

**Prerequisites:** VPixx Software Tools. The tested build is 2024-10-23,
`vpixx-device-server` release_9.1. On Linux, `libdpx.so` talks to the
`vpixx-device-server` service at 127.0.0.1:9827. The service owns the USB
device (docs/dpx.md, "The transport"). It listens on 0.0.0.0:9827: on a shared
network, block that port (docs/dpx.md, "The transport"). If libdpx is not in the
install's place, give the file in `YSP_DPX_PATH`.

**Warning:** `ydpx_close()` restores nothing (docs/dpx.md, "One instance per library"). Pixel
Mode and the sequencer stay as the last program set them. If Pixel Mode
stays on, each frame's top-left pixel goes out on DOUT. An EEG amplifier
on DOUT then records stray codes. Do step 8 after the run.

**Steps:**

1. Identity, video and clock:
   ```sh
   build/linux/dpx_info --seconds 60
   ```
   Record the UPDATE round trip (p50, max), the fit's width and ppm, and
   the reader's CPU time (docs/dpx.md, "How-to: measure a device").
2. DOUT. Connect DOUT bit 0 to a scope, or to board A's pin 2 through a
   divider (DOUT is TTL). Run `build/linux/dpx_info --seconds 60 --pulse`.
   It sends a 1 ms pulse on DOUT each second. Measure the width on the
   scope, or run `photodiode_check --key <BOARD_A_KEY> --monitor 70` in a
   second terminal. For each pulse, `dpx_info` prints a line
   `marker: code 1, write at ..., device ..., ysp_rt ..., mapped minus
   write ...` (info.c, the header comment). `ysp_rt` is the device time
   of the pulse on the rig clock, in seconds. The first line of
   `photodiode_check --monitor` gives its start on the same clock
   (`monitor: t 0 is ... s`). Add that start to each edge time, and
   compare the edges with the `ysp_rt` times. The first markers can have
   no map (`no map yet`) until the clock fit is ready.
3. DIN. Connect board B's pin 3 to DIN bit 0. Check the level first. Also
   connect board B's pin 3 to its own pin 2. Run `dpx_info --seconds 60`,
   and in a second terminal run
   `device_out_latency --out line:<BOARD_B_KEY> --n 50`. Push a
   RESPONSEPixx button too, if you have one.
4. Bind the role:
   ```sh
   build/linux/rigfile_profile --bind io dpx dpx:<SERIAL>
   build/linux/rigfile_profile --option io model <MODEL>
   build/linux/rigfile_profile --option io din '{"box": 255, "sync": 256, "active_low": 0}'
   build/linux/rigfile_profile --option io pixel_mode gb
   build/linux/rigfile_profile --pulse io 0.002
   ```
   A dpx pulse is 100 ns to 4.294967295 s: `--pulse` refuses another
   width (exit 1). The role then has this form in the file (the tool
   writes it; `rigfile_profile` checks it):
   ```json
   "io": {
     "family": "dpx",
     "key": "dpx:<SERIAL>",
     "options": {
       "din": { "active_low": 0, "box": 255, "sync": 256 },
       "model": "<MODEL>",
       "pixel_mode": "gb"
     },
     "pulse_s": 0.002
   }
   ```
5. Pixel Mode and the vsync trigger. Copy `tests/player/oddball/`. Put
   `dpx` in the `trig` role's `family` list. Bind `trig` as in step 4.
   Run the player as in run 3, step 5. Put a photodiode on the screen and
   DOUT on a scope. The DOUT edge against the light gives the offset of
   the rig.
6. PROPixx sub-frames. Set the sequencer with the binding. Then draw:
   ```sh
   ~/ysp-venv/bin/python -c "import ysp.dpx as d; x = d.Dpx('io'); x.seq_set(d.Seq.QUAD4X); print(x.video()); x.close()"
   build/linux/gfx_subframes --n 4 --fullscreen --seconds 30 --period-ns <PERIOD_NS>
   ```
   Use the period that `dpx_info` printed. Do it again with
   `d.Seq.QUAD12X` and `--n 12`. Put the photodiode on the projected image
   for each slot (items 1 to 8 of docs/dpx.md, "What a PROPixx and a photodiode must measure").
7. Record the device's settings before step 8: `dpx_info --seconds 5`
   prints the video mode and the sequencer.
8. Put the device back. Turn Pixel Mode off and set the sequencer to
   `RGB`. Set the orientation back if you used the options `rear` or
   `ceiling`:
   ```sh
   ~/ysp-venv/bin/python - <<'EOF'
   import ysp.dpx as d
   x = d.Dpx("io", key="dpx:<SERIAL>")
   for name, call in (("pixel_mode", lambda: x.pixel_mode(d.PixelMode.OFF)),
                      ("seq_set", lambda: x.seq_set(d.Seq.RGB)),
                      ("orient", lambda: x.orient(rear=False, ceiling=False))):
       try:
           call()
           print(name, "ok")
       except d.Error as e:
           print(name, "error", e.args)
   print(x.video())
   x.close()
   EOF
   ```
   A model without Pixel Mode or a sequencer gives an `UNSUPPORTED`
   error for that call. That is correct.

**Save:** the output of each step, the scope captures.

**Pass:**

- Step 1: exit code 0, with a fit that is `ready`.
- Step 2: `dpx_info` exits 0 (it got a marker). The width is 1 ms within
  the scope's resolution. One edge pair each second, and one `marker`
  line each second.
- Step 3: one DIN event for each pulse.
- Step 5: one DOUT edge for each trigger.
- Step 8: `video()` shows `seq` `RGB`.
- The repository sets no numeric limit. Design limits: the fit refuses
  pairs wider than 1.3 ms (ysp/dpx.h, TIME). screen.h warns when the
  period is more than 200 ppm off (docs/dpx.md, "Sub-frames in ysp/gfx.h").

## After each run

1. Put the numbers, the machine and the conditions in the header's doc,
   in its "Results" or measurements table. "Reference: where to record
   the results" gives the place.
2. Remove or change each sentence that "Reference: what each run
   settles" cites for the run.
3. Update the header's LIMITS and the sentences it cites. A change to
   a header follows CLAUDE.md, "Changing a header": the version, one
   CHANGELOG.md entry, the binding's `pyproject.toml` and stub.
4. Update docs/status.md: the row in "Verified on hardware", the machine
   paragraph and the header's status word.
5. Update the README Headers table: the status word. "no device" becomes
   the number of machines.
6. Keep the result files in the `loopback/` folder of the rig profile.
   Run `rigfile_profile`: the exit code must be 0.

## Reference: what each run settles

| Run | Open item | Source |
|---|---|---|
| 1 | "No family here has been checked on its device ... no board has run it" (the ysp_line part) | box.h, LIMITS |
| 1 | The firmware is not flashed and not run | docs/box.md, "What is not checked"; docs/device.md, "Outputs"; docs/status.md, box row |
| 1 | "The device clock fit: no real device has fed it" | docs/status.md, rt row |
| 1 | device.h inputs are tier UNKNOWN; a line role with `bounds` gets tier 1 | ysp/device.h, TIME; docs/device.md, "How-to: measure an input's bounds" |
| 1b | "DRAFT. Not compiled, not flashed and not run" | ysp_hid_echo.ino, its top comment |
| 1b | The descriptor that the bench's first row asks for | docs/hid_design.md 6.2 |
| 2 | "No photodiode has run: every onset is the OS's vblank time, not light, and desc.onset_offset_ns stays 0 until tests/loopback/ measures it" | ysp/screen.h, LIMITS |
| 2 | "no photodiode or line-in run on any platform" | docs/rig_spec.md, "Next, in order" |
| 2 | "Light. No photodiode was attached" | docs/screen.md, "Not measured" |
| 2 | "nothing here has yet" | photodiode_check.c, its top comment |
| 2 | Tiers from OS times only: GLX_OML flip tier 1, copy tier 2; METAL "tier 1 waits for a photodiode"; the Windows table | ysp/screen.h, MODEL and BACKENDS; docs/screen.md, "Tiers" |
| 2b | "desc.onset_offset_ns, which only a line-in loopback test measures"; "Tier 3 on every path: no line-in run" | ysp/audio.h, MODEL and BACKENDS |
| 2b | "`--line` is built, not run"; every Linux path is tier 3 | docs/audio.md, "Not measured" and "Tiers"; ysp/audio.h, MODEL |
| 3 | "No family here has been checked on its device." | box.h, LIMITS |
| 3 | "No vendor box (Cedrus XID, Brain Products TriggerBox, BioSemi, MMBT-S), no line or photodiode board, no FTDI bridge and no parallel port has been opened." | ysp/device.h, LIMITS |
| 3 | "Not measured: a real TriggerBox, BioSemi, MMBT-S, XID box or line board ... the parallel port ... an FTDI or other bridge" | docs/device.md, "Host-timed pulses on a Teensy 4.0" and "What needs the user's hardware" |
| 3 | "none of these paths has sent a code to a trigger box or a recorder" | docs/triggers.md, "How-to: choose a trigger path" |
| 3 | "Windows (UNTESTED - compiled in CI but not run on real hardware"; "No port was opened" | ysp/parallel.h, BACKENDS; docs/parallel.md, its intro |
| 3 | "Not measured: FTDI and other bridges, RS-232" | ysp/serial.h, MODEL |
| 4 | The input calls of parallel.h never ran on a port | ysp/parallel.h, `ypar_read_status()` and `ypar_read_control()` |
| 5 | XID: "No box" | docs/devices_spec.md, "10.1 Input families" |
| 5 | No Cedrus byte | docs/box.md, "What is not checked"; box.h, LIMITS |
| 6 | "no loopback has checked an LSL source" (tier UNKNOWN) | ysp/net.h, TIME and LIMITS; docs/net.md, "Decisions" |
| 6 | The LabStreamer; `net_labstreamer_flip` not run; the clock offset between two machines | docs/net.md, "Not done" |
| 7 | "No tracker was attached." | docs/eye.md, "ysp/eye.h" |
| 7 | What a tracker reads and takes back as a command, "not checked on a tracker" | docs/eye.md, "Reading a variable"; ysp/eye.h, SAVE AND RESTORE |
| 7 | Whether a tracker's reply ends with a line end is not known | docs/eye.md, "Save and restore" |
| 7 | "A rig run must check each name in desc.eyelink_restore" | docs/eye.md, "Save and restore" |
| 7 | "What a loopback must measure", items 2 to 6 | docs/eye.md, "What a loopback must measure" |
| 7 | Gaze roles on a real tracker; `both` with a tracker's event order; a measured `late_s` | docs/player.md, "Not verified" |
| 7 | The EDF open, close and copy on a real Host PC | docs/player.md, "Not verified" |
| 8 | "No tracker and no camera has been attached ... Neon and Core against tests/eye's mocks" | ysp/eye.h, LIMITS |
| 8 | "What a device run must verify", items 1 to 12 | docs/eye.md, "What a device run must verify" |
| 8 | Neon over TCP, "not known if the Companion app accepts this"; the 20 ms Neon width limit, "a guess" | docs/eye.md, "How-to: connect a Pupil Labs tracker" and "Decisions"; ysp/eye.h, LIMITS |
| 9 | "It has not run: no camera was attached" | webcam.c, its top comment |
| 9 | "Webcam: what a camera run must measure" | docs/eye.md, "Webcam: what a camera run must measure" |
| 10 | "No VPixx device was attached during this work." | docs/dpx.md, "ysp/dpx.h" |
| 10 | "None has run against a VPixx device" | info.c, its top comment |
| 10 | "What a loopback must measure"; "What a PROPixx and a photodiode must measure", items 1 to 8 | docs/dpx.md, "What a loopback must measure" |
| 10 | The open questions | docs/dpx.md, "Open questions" |
| 10 | No tool measures `latency` or `bounds` for a dpx role | docs/device.md, "Reference: eye tracker and VPixx roles" |

## Reference: where to record the results

| Run | Rig profile | Docs |
|---|---|---|
| 1 | `roles.<role>.bounds` | docs/device.md "Measurements" (a new subsection), "What needs the user's hardware", "Not done"; docs/box.md "What is not checked"; box.h and device.h LIMITS; docs/status.md rows box, device, rigfile, rt and the machine paragraph; README status words for box and rigfile |
| 1b | none | docs/hid_design.md 6.2 (the descriptor values replace the assumption of section 4.3); the header comment of ysp_hid_echo.ino |
| 2 | `display.onset_offset_s`, `display.latency` | docs/screen.md "Tiers" and "Not measured"; screen.h LIMITS; docs/rig_spec.md, "Next, in order"; docs/status.md screen row and the machine paragraph |
| 2b | none (the profile has no audio field) | docs/audio.md "Tiers" and the Linux sections; audio.h LIMITS; docs/status.md audio row |
| 3 | `roles.trig.latency` | docs/device.md "Measurements" (a subsection for each box) and "What needs the user's hardware"; docs/box.md "What is not checked"; docs/triggers.md "What was measured"; docs/parallel.md (its intro); docs/serial.md for an FTDI bridge; docs/status.md rows parallel, box and device; README status words for parallel and box |
| 4 | none | docs/parallel.md (a new section); docs/status.md parallel row |
| 5 | `roles.resp.bounds` | docs/box.md "What is not checked"; docs/device.md "Measurements"; docs/devices_spec.md table 10.1; docs/status.md box and device rows |
| 6 | none (an lsl role has no tool for `bounds`) | docs/net.md "Measurements" (a new table beside "Real liblsl: Windows and WSL2") and "Not done"; net.h LIMITS; docs/status.md net row; README status word for net |
| 7 | `signals.<role>.late_s` for the tracker model | docs/eye.md "Measurements", the "Reading a variable" table, "What a loopback must measure", "Not done"; eye.h LIMITS; docs/player.md "Measurements" and "Not verified"; docs/status.md eye row; README status word for eye |
| 8 | `signals.<role>.late_s`; the `tcp` option | docs/eye.md "What a device run must verify" (answer each item), "Measurements", "Not done"; the width limits in eye.h if the run changes them; docs/status.md eye row |
| 9 | none | docs/eye.md "Measurements" and "Not done" |
| 10 | the dpx role's options and `pulse_s` | docs/dpx.md "Measurements" and "Open questions"; dpx.h LIMITS; docs/gfx.md sub-frames; docs/status.md dpx row; README status word for dpx |

## Reference: missing tools

These gaps do not stop a first run. They limit what a run can measure.

| Run | Gap | Source |
|---|---|---|
| 1 | `tests/loopback/device_loopback.c` simulates the board in a host thread. It cannot run against the real firmware | device_loopback.c, its top comment |
| 1 | The firmware increments a `lost` counter that it never reports. It never sends the `A` and `#` lines of the protocol table | ysp_line.ino; docs/box.md, "The ysp line protocol" |
| 1b | `ysp/hid.h`, `hid_bench.c`, the uhid probe and tests, and `docs/hid.md` do not exist | docs/hid_design.md |
| 2 | `screen_loopback` reads YBOX_PHOTO frames, not ysp_line, though docs/device.md offers it as another way | docs/device.md, "How-to: set the display's onset offset from a photodiode run"; screen_loopback.c, its top comment |
| 2b | `audio_loopback --line` passes when it finds one click. ysp/audio.h, CAPTURE, names a TTL option on `audio_loopback_latency` that does not exist | audio_loopback.c, the `--line` summary; ysp/audio.h, CAPTURE |
| 3 | `device_trigger_flip` runs on the simulated display only | trigger_flip.c, its top comment |
| 3 | `ftdi_latency_s` in the profile is stored but not given to the device layer | ysp/rigfile.h, THE FILE, and `ftdi_latency_ns` |
| 4 | No program polls or times the status lines. `YBOX_PARALLEL` is output only | ysp/box.h, `ybox_caps()` |
| 5 | A StimTracker's light sensor cannot be checked against the display. `photodiode_check --family xid` opens the device as kind BOX, and the window test keeps only SYNC edges | photodiode_check.c |
| 6 | No program compares the clocks of two machines against a shared event. No pylsl script is in the repository | docs/net.md, "Not done" |
| 7 | No program draws calibration targets from `yeye_cal_poll()` | examples/eye/; example.py draws nothing |
| 7 | No tool measures the sample time against light (an LED or an artificial eye switched on the rig clock) | docs/eye.md, "What a loopback must measure" |
| 8 | No example pack has a gaze role in `device` units for a Pupil tracker | tests/player/gaze/experiment.json |
| 9 | `eye_webcam` has no flash mode and no ring, so the flash item cannot run | docs/eye.md, "Webcam: what a camera run must measure" |
| 10 | No program times DIN against a reference or DOUT against the MARK record. No tool writes a dpx role's `latency` or `bounds` | docs/dpx.md, "Not built"; docs/device.md, "Reference: eye tracker and VPixx roles" |
| 10 | `gfx_subframes` draws a moving disc. The script that puts one code in one sub-frame at a time does not exist | docs/dpx.md, "What a PROPixx and a photodiode must measure" |
