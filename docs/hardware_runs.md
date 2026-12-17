# How-to: run each device header on its hardware for the first time

This guide tells you how to run the device headers on real hardware for
the first time. Most of them have run only on fakes, simulations and
mocks: the README's Headers table says "no device" for box, rigfile, net,
eye and dpx, and parallel never opened a port. Each run below gives the
wiring, the commands, what to save, what passes, and which open item the
result settles.

The guide does not explain the designs. Each header's top comment is the
reference, and `docs/<name>.md` has the design notes. The line numbers in
this guide are for commit 3ba45d83 (docs/status.md is cited by row);
search for the quoted text if a line
moved.

## Order of the runs

Do the runs in this order. The first two give the references that the
later runs need: a board on the rig clock that stamps edges, and the
display's light.

| # | Device | Machines | Time | Unblocks |
|---|---|---|---|---|
| 1 | Teensy 4.x or RP2040 with `firmware/ysp_line` | Linux desktop, then Windows laptop and Mac mini | 2 h | box line protocol on a board; device.h inputs; the device clock fit on a real clock; the reference for runs 2 to 10 |
| 1b | Teensy 4.x HID bench (prepare only) | Linux desktop | 30 min | the Raw HID descriptor and the hidraw permissions; the CDC half of hid_design.md 6.2 |
| 2 | Photodiode on the ysp_line board | Each platform: Linux desktop, Windows laptop, Mac mini | 1 h each | the first light measurement; `display.onset_offset_s`; the screen timing tier on each platform |
| 2b | Audio line-in loopback | Each platform | 1 h each | the first sound measurement; the audio tier (tier 3 today on every path) |
| 3 | Trigger outputs: TriggerBox, BioSemi, MMBT-S, DTR/RTS, parallel port | `<TRIGGER_MACHINE>` (the EEG rig) | 30 min a box | the first byte to a vendor box; each output's `latency` in the rig profile |
| 4 | Parallel port line input | the machine with the LPT port | 30 min | `ypar_read_status()` on a real port |
| 5 | Cedrus XID box, StimTracker | `<XID_MACHINE>` | 1.5 h | the first XID byte; an input with `bounds` (tier 1) |
| 6 | LSL (net.h) | Linux desktop and `<SECOND_MACHINE>` | 1.5 h | LSL across two machines; the clock offset over a real network |
| 7 | EyeLink | `<EYELINK_DISPLAY_PC>` | 4 h, with a 30 min session | eye.h on a tracker; 0.7.0+ reads, restore and connect commands; `late_s` for a gaze role; `both` pairing |
| 8 | Pupil Labs Neon, Pupil Labs Core | `<PUPIL_MACHINE>` | 2 h each | the Pupil backends against the real apps; their clocks and widths |
| 9 | Webcam | Linux desktop | 1 h | the webcam pipeline on a live camera |
| 10 | VPixx (dpx.h) | Linux desktop (libdpx and its server are installed) | 3 h | dpx.h on a device: clock fit, DIN, DOUT, Pixel Mode, the PROPixx sequencer |

## Before you start

### Placeholders

Replace these with your rig's facts.

| Placeholder | Meaning |
|---|---|
| `<SDL3_PREFIX>` | The SDL3 install, 3.4.18 or later (on the Linux desktop, the 3.4.18 prefix in your home folder) |
| `<BOARD_A_KEY>`, `<BOARD_B_KEY>` | The match keys of the two ysp_line boards, from `photodiode_check --list` |
| `<PORT>` | The board's port for an upload: `/dev/ttyACM0`, `COM3`, `/dev/cu.usbmodem...` |
| `<TRIGGER_MACHINE>`, `<XID_MACHINE>`, `<PUPIL_MACHINE>`, `<EYELINK_DISPLAY_PC>` | The machine that the device is on |
| `<SECOND_MACHINE>` | The second machine of the LSL run |
| `<HOST_PC_IP>` | The EyeLink Host PC's address |
| `<NEON_IP>`, `<CORE_HOST>` | The Neon phone's address; the Pupil Capture machine's address |
| `<SERIAL>`, `<MODEL>` | The VPixx device's serial and model |
| `<KEY>`, `<XID_KEY>` | A box's match key, from `device_out_latency --list` |
| `<BOX_PORT>`, `<ADAPTER_PORT>`, `<ADAPTER_KEY>` | A box's or a USB-serial adapter's port name and match key |
| `<BASE>` | A parallel port's I/O base address on Windows, from Device Manager |
| `<OUT>`, `<IN>` | Audio output and input names, or a part of the name that only one device has |
| `<REPO>`, `<WORK_DIR>`, `<RUN_DIR>`, `<RIG_NAME>` | The repository, a work folder outside it, the run's folder, the rig's name |
| Others (`<PERIOD_NS>`, `<DTR_MEDIAN_NS>`, `<RAWHID_VALUE>`, `<REMOTE_DATA_KEY>`) | Values that an earlier step prints |

### Measurement rules

These come from CLAUDE.md. Obey them for every timing run.

1. Run one timing measurement at a time. A second measuring job once
   showed up as a false regression.
2. Use a quiet machine. On the Windows laptop, use the shared guard
   script. On other machines, stop all other work, builds included.
3. State the machine and the conditions with each number: CPU, OS and
   kernel, driver, display mode and rate, power (AC or battery), load,
   and the date.
4. A platform's timing tier comes from a photodiode or line-in run on
   that platform. It never comes from CI or from a vendor's claim.
5. Do not guess. If a run does not measure a value, write "not measured".

### What to save from each run

Make one folder per run outside the repository, for example
`~/ysp-runs/<date>-<run>-<machine>/`. Put these in it:

1. The full terminal output of each command (`command 2>&1 | tee out.txt`).
2. Every file that the program writes (`out_latency.txt`, `in_bounds.txt`,
   `run.csv`, `display_onset.txt`, EDF files, `session.json`).
3. A `conditions.txt` with the items of rule 3 above, plus
   `uname -a` (Linux, macOS) or `winver` (Windows), `git rev-parse HEAD`,
   and the device's model, serial and firmware version.
4. A photo of the wiring.

Raw results of earlier runs are in `tests/compare/serial_pulse/results/`
(docs/device.md:1310). Copy a run folder there only if you want it in the
repository.

### Builds

Linux (the desktop has SDL 3.4.18 at `<SDL3_PREFIX>`; use 3.4.18 or later
on X11):

```sh
cmake --preset linux -DSDL3_DIR=<SDL3_PREFIX>/lib/cmake/SDL3 -DYSP_BUILD_LOOPBACK=ON
cmake --build --preset linux
```

The programs are in `build/linux/`. Examples are named `<lib>_<file>`
(`device_out_latency`, `rigfile_bounds`, `eye_check`, `dpx_info`). A few
have their own names: `photodiode_check`, `trial_eeg_triggers`,
`trial_fixation_check`, `net_labstreamer_flip`. The programs that open a
window need SDL3.

The player and the pack tool (runs 3, 7, 8, 10):

```sh
uv run --no-project python tools/vendor_pack.py --write
cmake --preset linux -DSDL3_DIR=<SDL3_PREFIX>/lib/cmake/SDL3 -DYSP_BUILD_LOOPBACK=ON \
      -DYSP_BUILD_PLAYER=ON -DYSP_BUILD_PACK=ON
cmake --build --preset linux --target ysp_player ypak
```

The player is `build/linux/player/ysp_player`, the pack tool
`build/linux/pack/ypak`.

Windows: set `SDL3_DIR` and `YSP_ANGLE_DIR`, then
`cmake --preset msvc-full` and `cmake --build --preset msvc-full`. The
preset turns on the loopback programs. The programs are in
`build\msvc-full\Release\`.

macOS: `cmake --preset macos -DSDL3_DIR=<SDL3_PREFIX>/lib/cmake/SDL3
-DYSP_BUILD_LOOPBACK=ON`, then `cmake --build --preset macos`. Ninja must
be on `PATH`.

Python bindings (runs 7, 8, 10 use them for calls that no C program
makes). The bindings need CPython 3.11 or later:

```sh
uv venv --python 3.12 ~/ysp-venv
uv pip install --python ~/ysp-venv/bin/python ./bindings/python/ysp_input \
    ./bindings/python/ysp_eye ./bindings/python/ysp_dpx
```

### The rig profile

The rig profile is `~/.config/ysp/rig/profile.json` on Linux and macOS,
and `%APPDATA%\ysp\rig\profile.json` on Windows (docs/device.md:206).
Make one per rig before the first run:

```sh
build/linux/rigfile_profile --new <RIG_NAME>
```

`rigfile_profile --bind ROLE FAMILY KEY` binds a role. Tools write the
results: `device_out_latency --store` (an output's `latency`),
`rigfile_bounds --store` (an input's `bounds`), `rigfile_onset --store`
(`display.onset_offset_s` and `display.latency`). Each result file goes to
`loopback/<sha256>.txt` beside the profile. `rigfile_profile` alone prints
the profile and checks each file; exit code 3 means a file is missing or
changed, and that role runs at tier UNKNOWN (docs/device.md:229).

A new binding drops the role's old numbers (docs/device.md:217). Bind
first, then measure.

### Linux permissions

| Device node | What gives access | Notes |
|---|---|---|
| `/dev/ttyACM*`, `/dev/ttyUSB*` (Teensy, FTDI boxes) | the `dialout` group | The Linux desktop user is in `dialout`. No file in `tools/linux/` covers serial ports. ModemManager can probe a new CDC port (docs/serial.md:881): stop it or mask it on a rig |
| Teensy upload | PJRC's `00-teensy.rules` (from PJRC, not in this repository) | Needed for `teensy_loader_cli` and arduino-cli uploads |
| `/dev/parport0` | the `lp` group, `sudo modprobe ppdev` | The Linux desktop user is in `lp`. Load the module at boot with `/etc/modules-load.d/` (parallel.h:58-104) |
| evdev, `/dev/uinput` | `tools/linux/70-ysp-input.rules` | Key times and raw mice |
| `hidraw` (Teensy Raw HID 16C0:0486), `/dev/uhid` | `tools/linux/70-ysp-input.rules`, lines 18 and 22 | Without the rule both are `root:root 0600`. `uaccess` gives an ACL to the local seat only; over SSH you need a group rule instead (docs/hid_design.md:866-869) |
| FTDI latency timer | a udev rule that sets `latency_timer` to 1 | The rule is in serial.h:293-300 and docs/serial.md:614-628. The default is 16 ms |

Install the ysp rule file:

```sh
sudo cp tools/linux/70-ysp-input.rules /etc/udev/rules.d/
sudo udevadm control --reload && sudo udevadm trigger
```

### Voltage

Teensy 4.x pins are 3.3 V and are not 5 V tolerant (PJRC's
specification; the repository only says "check the box's output voltage
against the board's input range first", docs/device.md:189). Before you
wire a 5 V output (a parallel port, a trigger box, a VPixx DOUT, a
StimTracker) to a Teensy 4.x input, put a divider or a level shifter
between them. Measure the output with a meter first. An RS-232-level DTR
(up to 12 V) needs a level shifter (docs/device.md:187).

## Run 1: the ysp_line board

**Settles:**

- box.h:215-219: "NO BYTE FROM OR TO A VENDOR DEVICE has been exchanged
  ... no board has run it here" (the ysp_line part).
- docs/box.md:211, docs/device.md:1116 and the box row of docs/status.md
  ("Verified on hardware"): the
  firmware "not flashed, not run".
- docs/status.md, the rt row: "The device clock fit: no real device has
  fed it".
- device.h:149-150: device.h inputs are tier UNKNOWN; with `bounds`, a
  line role gets tier 1 (docs/device.md:265).

**Hardware:** two boards, each a Teensy 4.0, Teensy 4.1 or Raspberry Pi
Pico. Board A is the device under test; board B is the reference. Jumper
wires. The firmware senses one input, pin 2, and drives up to 8 outputs,
the first on pin 3 (ysp_line.ino:27-57). The Teensy 4.0 that ran
`firmware/ysp_echo` can be one of the boards; flash `ysp_echo` back onto
it for run 1b.

**Prerequisites:**

1. arduino-cli with the Teensy core (the firmware was compiled with
   Teensy core 1.62.0 and RP2040 core 6.3.0, docs/box.md:201) and PJRC's
   udev rule.
2. Check the USB type option of your core:
   `arduino-cli board details -b teensy:avr:teensy40`. Use USB type
   Serial. The firmware's match key `serial:16C0:0483:...` is the Teensy
   Serial type's VID:PID.

**Steps:**

1. Compile and upload the firmware to each board. For a Teensy 4.0:
   ```sh
   arduino-cli compile --fqbn teensy:avr:teensy40 firmware/ysp_line
   arduino-cli upload  --fqbn teensy:avr:teensy40 -p <PORT> firmware/ysp_line
   ```
   Use `teensy:avr:teensy41` for a 4.1 and `rp2040:rp2040:rpipico` for a
   Pico (docs/device.md:21-27).
2. Find the keys of the two boards:
   ```sh
   build/linux/photodiode_check --list
   ```
   A Teensy key is `serial:16C0:0483:<serial>:`, a Pico key
   `serial:2E8A:000A::` (photodiode_check.c:30-32). Copy the keys from the
   list; do not type them from the serial number.
3. Check board A alone, with nothing wired:
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --monitor 30
   ```
   Pass: the state goes to RUNNING, the identity is
   `ysp-line 1 teensy photodiode` (or `rp2040`), the fit gets a slope,
   the exit code is 0.
4. Wire board A's pin 3 to its own pin 2. Run the self loop:
   ```sh
   build/linux/device_out_latency --out line:<BOARD_A_KEY> --n 200
   ```
   It waits 6 s for the fit, sends 200 pulses of 5 ms, and prints n,
   missed, the latency distribution and the board's own "O" report times
   (docs/device.md:180-204). Save `out_latency.txt`.
5. Bind the input and measure its bounds. Remove the self loop. Wire
   board B's pin 3 to board A's pin 2, and join the grounds:
   ```sh
   build/linux/rigfile_profile --bind photo line <BOARD_A_KEY>
   build/linux/rigfile_bounds --role photo --ref <BOARD_B_KEY> --store
   ```
   The program pulses board B's pin 200 times for 20 ms and matches each
   of the 400 changes to board A's edges (docs/device.md:234-266). Save
   `in_bounds.txt`.
6. Check the profile: `build/linux/rigfile_profile`. The `photo` role shows
   its bounds with the check `ok`. The role in `profile.json` then has
   this form (rigfile.h:41-85; `--store` writes the numbers):
   ```json
   "photo": {
     "family": "line",
     "key": "serial:16C0:0483:<serial>:",
     "bounds": { "date": "<date>", "hi_s": <hi>, "lo_s": <lo>, "n": 200, "sha256": "<file hash>" }
   }
   ```
7. Do steps 2 to 6 again on the Windows laptop (`msvc-full`) and on the
   Mac mini (`macos`).

**Pass:**

- Step 3: RUNNING and exit code 0.
- Step 4: exit code 0 (at least 90% of the pulses gave an edge,
  out_latency.c:629), `missed` 0 expected.
- Step 5: exit code 0: at least 90% of 400 changes matched and `extra` is
  0 (bounds.c:672). An `extra` above 0 is a wire or contact fault
  (docs/device.md:255-256).
- No numeric bound is set for the latency or the bounds. Compare with the
  simulation (`--sim`: DTR median 577 us, self 122 us,
  docs/device.md:1112-1113) and record the numbers.

**Record:**

- The rig profile: `roles.photo.bounds` (written by `--store`).
- docs/device.md, "Results": a new subsection with the board, the
  machine, the self loop and the bounds; remove the line board from
  "What needs the user's hardware" (docs/device.md:1647) and "Not done"
  (:1665).
- docs/box.md, "Verification" (:189-212): the firmware row.
- box.h and device.h STATUS comments; a version bump per CLAUDE.md,
  "Changing a header", if you change the text of a header.
- docs/status.md, "Verified on hardware": the box, device, rigfile and rt
  rows, and the machine paragraph.
- README.md, Headers table: the box and rigfile status words.

**Known gaps:**

- `tests/loopback/device_loopback.c` simulates the board in a host
  thread. It cannot run against the real firmware (device_loopback.c:9-17).
- The firmware increments a `lost` counter that it never reports, and it
  never sends the `A` and `#` lines that docs/box.md:79 lists.

### Run 1b: prepare the HID bench

docs/hid_design.md section 6.2 compares Raw HID with CDC on a Teensy.
The bench program `tests/compare/hid_bench/hid_bench.c` and
`include/ysp/hid.h` do not exist yet: the bench is step 4 of
hid_design.md's order of work (:885-910). Only these parts can run now.

**Settles:** ysp_hid_echo.ino:4: "DRAFT. Not compiled, not flashed and
not run". The descriptor that hid_design.md 6.2's first row asks for.

**Steps:**

1. Compile `firmware/ysp_hid_echo` for USB type Raw HID. The sketch
   stops with `#error` without `USB_RAWHID` (ysp_hid_echo.ino:63-64). Find
   the option value with `arduino-cli board details -b teensy:avr:teensy40`,
   then compile and upload with `--fqbn teensy:avr:teensy40:usb=<RAWHID_VALUE>`.
2. Read the descriptor and the bus:
   ```sh
   lsusb -d 16c0:0486 -v
   lsusb -t
   ```
   Save both. Record the speed, each endpoint's type, `bInterval` and
   `wMaxPacketSize`.
3. Check the node's permissions: `ls -l /dev/hidraw*` and
   `getfacl /dev/hidraw<N>`. With the rule, your user has `rw` by ACL.
   Without it, the node is `root:root 0600`.
4. Check `/dev/uhid`: `ls -l /dev/uhid`, `getfacl /dev/uhid`.
5. The CDC half: flash `firmware/ysp_echo` (USB type Serial) and run the
   C floor of serial_bench:
   ```sh
   cc -O2 -Wall -Iinclude -o <RUN_DIR>/board_check tests/compare/serial_pulse/board_check.c -lpthread
   <RUN_DIR>/board_check /dev/ttyACM<N>
   cc -O2 -Wall -Iinclude -o <RUN_DIR>/raw_posix tests/compare/serial_bench/raw_posix.c -lpthread -lm
   <RUN_DIR>/raw_posix /dev/ttyACM<N> <RUN_DIR>
   ```
   `board_check` is a functional check with no timing (board_check.c:1-4);
   run it first. `raw_posix` gives the "Same board on CDC" row
   (hid_design.md:722-724).

**Pass:** the descriptor shows Raw HID with 64-byte reports; your user
can open the hidraw node without root.

**Record:** hid_design.md 6.2 (the descriptor values replace the
assumption of section 4.3); the ysp_hid_echo header comment.

## Run 2: the photodiode and the display tier

**Settles:**

- screen.h:2614-2617: "No photodiode has been attached ... the delay from
  a reported vblank to light is UNMEASURED, and desc.onset_offset_ns stays
  0 until it is."
- docs/rig_spec.md:1352: "Not done on 2026-12-16: no photodiode or
  line-in run on any platform."
- docs/screen.md:5474-5475 ("Light. No photodiode was attached").
- photodiode_check.c:34-38: "nothing here has yet".
- The tiers that rest on OS times only: GLX_OML Present flip is tier 1 and
  Present copy tier 2 (screen.h:476-479); METAL "tier 1 waits for a
  photodiode" (screen.h:717-722); the Windows table (docs/screen.md:686-697).

**Hardware:** board A from run 1. A photodiode module with a digital
(comparator) output. Opaque tape.

**Prerequisites:** on a new Linux rig, run the X11 probe first, in the X
session: `sh tests/probe/screen_x11/run.sh` from the repository root. Add
its column to docs/screen_x11_probe.md section 5.

**Wiring:** the module's digital output to pin 2 of board A, grounds
joined. Light gives HIGH. If the module gives LOW for light, compile the
firmware with `YSP_INVERT 1`. For a bare photodiode on an analog pin, set
`YSP_ANALOG 1`, `YSP_PIN`, `YSP_HI` and `YSP_LO` (docs/device.md:17-20).
Tape the photodiode over the top-left corner of the display.

**Warning:** the patch flickers at up to 30 Hz. Do not run it where a
person who is sensitive to flicker can see the screen.

**Steps:**

1. Check the board alone with the photodiode: wave a hand over it.
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --monitor 20
   ```
2. Run the window test, fullscreen on the primary display (the default):
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --frames 3600 --csv run.csv
   ```
   It prints the presentation path, then edge minus flip onset (n, mean,
   SD, p1, p50, p99), missing and extra edges. On Linux, do not give
   `--backend`: it takes only the Windows values `dxgi` and
   `composition`. AUTO picks GLX_OML on X11.
3. Store the offset:
   ```sh
   build/linux/rigfile_onset run.csv --store
   ```
   If the CSV has two presentation paths, add `--path N` for one path
   (docs/device.md:270-288).
4. Do it again for each path that you use: on Windows,
   `--backend dxgi` and `--backend composition`. One run per path. The
   Linux desktop has two X screens; SDL 3 drives one per process, so run
   once per screen (`DISPLAY=:0.0`, then `DISPLAY=:0.1`) if you use both.
5. Do steps 1 to 4 on each platform: the Linux desktop, the Windows
   laptop, the Mac mini (on each display mode and rate that you use).

**Do not use `screen_loopback` with this board.** docs/device.md:274
offers `screen_loopback <port> 3600 run.csv` as another way. That
program reads the binary `0xA5`/`0x5A` frames of `YBOX_PHOTO`, from the
sketch in its own comment (screen_loopback.c:13-35). It does not read
ysp_line's text lines. Use it only with a second board flashed with that
sketch.

**Save:** `run.csv`, `display_onset.txt`, the full output (the describe
line names the backend and the path).

**Pass:**

- `photodiode_check` exits 0: no edge missing, no edge extra, n above 0.
  An edge must follow the onset within -2 ms to one period plus 30 ms
  (photodiode_check.c:314-317, 343).
- `rigfile_onset` exits 0: at least 100 edges, one path, a median under
  1 s (onset.c:30-33).
- A tier: the path's tier holds if the edge minus onset is constant (SD
  well under one frame, no frame-sized outliers). No numeric bar is set
  in the repository; state the SD and p99 with the tier you assign.

**Record:**

- The rig profile: `display.onset_offset_s` and `display.latency`
  (written by `--store`). The player does not read
  `display.onset_offset_s` yet; a program gives it to
  `yscr_desc.onset_offset_ns` by hand (docs/device.md:285).
- docs/screen.md: the tier table (:686-697) and "Not measured" (:5459 on).
- screen.h STATUS; docs/rig_spec.md:1343-1352 (the per-platform tier).
- docs/status.md, "Verified on hardware": the screen row and the machine
  paragraph.

### Run 2b: the audio line-in loopback

**Settles:** audio.h:1597-1600: "desc.onset_offset_ns stays 0 until
tests/loopback/audio_loopback.c --line runs". docs/audio.md:3770-3784 ("No
loopback cable; `--line` is built, not run"). Every Linux path is tier 3
(audio.h:260-265; docs/audio.md:3093-3094).

**Hardware:** a 3.5 mm cable from line out to line in on one card. For
the TTL method, also a TTL into a second input channel, driven by a
USB-serial adapter's DTR.

**Steps:**

1. Round trip (an upper bound on the output latency):
   ```sh
   build/linux/audio_loopback_latency --device <OUT> --in <IN> --clicks 200 --csv loop.csv
   ```
   On Linux, AUTO is ALSA exclusive on both sides and suspends PulseAudio
   while open. If a run dies, `pactl suspend-sink 0` brings the desktop's
   sound back. `audio_loopback_latency` keeps both sides on one backend,
   so prefer it to `audio_loopback --line` on Linux.
2. Output latency with a TTL: measure the adapter's DTR latency first
   (run 3, `device_out_latency --out lines:<ADAPTER_KEY> --in <BOARD_A_KEY>`),
   then:
   ```sh
   build/linux/audio_loopback --line --device <OUT> --in <IN> --ttl-ch 1 \
       --ttl-dtr <ADAPTER_PORT> --ttl-latency-ns <DTR_MEDIAN_NS> --onsets 500 --db -30
   ```
   It prints the value that `desc.onset_offset_ns` should take and the
   error of the OS's claim (audio_loopback.c:36-48). The default click is
   -60 dBFS; `--db -30` gives more margin above a line input's noise.
   The TTL channel detects above +0.25 of full scale (audio_loopback.c:684);
   a line input is AC-coupled, so you may need a divider.

**Pass:** `audio_loopback_latency` exits 0 (every click found).
`audio_loopback --line` exits 0 when at least one click is found; it has
no stricter check (audio_loopback.c:703, 717), so read the p1 to p99
spread yourself.

**Record:** docs/audio.md tiers (:70-83) and the Linux sections;
audio.h STATUS; docs/status.md, the audio row. The rig profile has no
audio field: write the offset in your program's `yau_desc`.

## Run 3: trigger outputs

**Settles:**

- box.h:177: "No family here has been checked on its device."
- device.h:477-479: "No vendor box, line board, parallel port or FTDI
  bridge has been opened."
- docs/device.md:1166-1168 ("Not measured: a real TriggerBox, BioSemi,
  MMBT-S, XID box or line board ... the parallel port ... an FTDI or
  other bridge"), :1683-1689.
- docs/triggers.md:9-14: "none of these paths has sent a code to a
  trigger box or a recorder yet".
- parallel.h:106: "Windows (UNTESTED - compiled in CI but not run on real
  hardware"; docs/parallel.md:63-64: "No port was opened".
- serial.h:176-177: "Not measured: FTDI and other bridges, RS-232".

**Hardware:** each box that you have, board A as the reference, a scope
if you have one, a divider or level shifter for 5 V outputs.

**Wiring:** the box's bit 0 output to board A's pin 2 (through the
divider if the box drives 5 V), grounds joined. For DTR, the adapter's
DTR pin to pin 2 (3.3 V TTL adapters only). For a parallel port, data
pin 2 (D0) to pin 2 of the board, and a ground pin (18 to 25) to ground.

**Steps:**

1. Find the keys: `build/linux/device_out_latency --list`. Cedrus and
   many trigger boxes ship FTDI's default 0403:6001, so the key needs the
   serial number (device.h:69-71).
2. Bind the output role, then measure it into the profile. One box at a
   time:

   | Box | Bind | Measure |
   |---|---|---|
   | Brain Products TriggerBox | `rigfile_profile --bind trig triggerbox <KEY>` | `device_out_latency --out triggerbox:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | BioSemi USB trigger interface | `rigfile_profile --bind trig biosemi <KEY>` | `device_out_latency --out biosemi:<KEY> --in <BOARD_A_KEY> --width 0.008 --store --role trig` |
   | Neurospec MMBT-S, switch P | `rigfile_profile --bind trig mmbts <KEY>` | `device_out_latency --out mmbts:<KEY> --in <BOARD_A_KEY> --width 0.008 --store --role trig` |
   | MMBT-S, switch S (latched) | `rigfile_profile --bind trig mmbts <KEY>` and `rigfile_profile --option trig latched true` | `device_out_latency --out mmbts-s:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | USB-serial DTR (bit 0) and RTS (bit 1) | `rigfile_profile --bind trig lines <KEY>` | `device_out_latency --out lines:<KEY> --in <BOARD_A_KEY> --store --role trig` |
   | Parallel port | `rigfile_profile --bind trig parallel parallel:/dev/parport0` (Windows: `parallel:0x<BASE>`) | `device_out_latency --out parallel:/dev/parport0 --in <BOARD_A_KEY> --store --role trig` |

   BioSemi and MMBT-S switch P hold each code for 8 ms. device.h refuses
   any other fixed width than 0 or 8 ms within 1 ms (device.h:1546-1547),
   so the default `--width 0.005` would miss every pulse. Give
   `--width 0.008`.
3. Check bits 1 to 7. `device_out_latency` sends code 1 only
   (out_latency.c:512). Move the wire to each data line in turn and send
   one code with the bit set, while the board monitors:
   ```sh
   build/linux/photodiode_check --key <BOARD_A_KEY> --monitor 30     # terminal 1
   build/linux/serial_trigger <BOX_PORT> 0x02                        # terminal 2: TriggerBox, BioSemi
   build/linux/serial_trigger <BOX_PORT> 0x02 9600                   # MMBT-S
   build/linux/parallel_trigger 0x02                                 # parallel port
   ```
   Use 0x04, 0x08 and so on for the next bits. Each send must give one
   edge pair on the monitor. A scope on all 8 lines does the same in one
   pass. `parallel_trigger` has no port option: it uses `/dev/parport0`
   on Linux and base 0x378 on Windows (examples/parallel/trigger.c:52-56).
4. On Windows, install InpOut (inpoutx64.dll and its driver, as
   administrator; docs/parallel.md and parallel.h:106-140) and do the
   parallel row again with `parallel:0x<BASE>` (the base from Device
   Manager). Memory Integrity or the driver blocklist can block the
   driver (devices_spec.md:129).
5. Codes at the flip in the player. Copy `tests/player/oddball/`, put your
   box's family in the `trig` role's `family` list, and run:
   ```sh
   build/linux/pack/ypak build pack.json -o oddball.ysppak
   build/linux/player/ysp_player oddball.ysppak --out <RUN_DIR>/data \
       --field participant=1 --allow-below-tier resp,trig --max-trials 20
   ```
   Wire the box's bit 0 to board A and a photodiode to board B, if you
   want to see the code against the light. The definition asks the display
   for tier 1 and `resp` for tier 2; drop `--allow-below-tier` for a role
   once it has a checked loopback. The definition's `pulse_s` is 0.002:
   for BioSemi and MMBT-S switch P, set it to 0 or 0.008 in your copy.

After step 2, the role in `profile.json` has this form (the numbers are
`--store`'s; the shape is that of tests/adapt/rigfile_test.c:147-160):

```json
"trig": {
  "family": "triggerbox",
  "key": "serial:0403:6001:<serial>:",
  "pulse_s": 0.002,
  "latency": { "date": "<date>", "max_s": <max>, "median_s": <median>, "n": 200,
               "p5_s": <p5>, "p95_s": <p95>, "sha256": "<file hash>" }
}
```

Add `pulse_s` by text editor; no tool sets it.

**Pass:**

- `device_out_latency` exits 0 (at least 90% of 200 pulses gave an edge).
  `missed` 0 expected.
- Step 3: every bit gives its edge on its own line, and no other line
  moves.
- Width at the input (`width_at_input_median_s`) within 1 ms of the
  asked width; 8 ms for BioSemi and MMBT-S switch P.
- No latency bar is set. Compare with the Teensy echo board's host-timed
  numbers on Linux: width error -1.0 to +0.1 us median, p99 within +39 us
  (device.h:466-469).

**Record:** the rig profile (`roles.trig.latency`); docs/device.md
"Results" (new subsection per box) and the hardware table (:1647);
docs/box.md "Verification"; docs/triggers.md "What was measured" (it says
"No number here is an electrical edge"); docs/parallel.md (and correct
its line 3, "Linux ... is tested", against the run); docs/serial.md for an
FTDI bridge; docs/status.md rows parallel, box, device; README status
words for parallel and box.

**Known gaps:**

- No program checks the 8 data lines in one run.
- `device_trigger_flip` has no `parallel` family and runs on the
  simulated display only (trigger_flip.c:7-8, 71-80).
- `trial_eeg_triggers` does not include parallel.h, so a `trig` role of
  family `parallel` fails at open there (device.h:2138-2139).
- `ftdi_latency_s` in the profile is stored but not passed to the device
  layer (rigfile.h:2055, 2784).

## Run 4: parallel port line input

**Settles:** the input half of parallel.h: `ypar_read_status()`,
`ypar_get_status_bit()`, and `ypar_read_data()` after
`ypar_set_data_dir(p, true)` (parallel.h:628-633, 685-690). None has run
on a port.

**Wiring:** the status inputs are pin 10 (ACK), 11 (BUSY), 12 (PAPER),
13 (SELECT) and 15 (ERROR) (parallel.h:153-155, 430-443). Most ports pull
them up, so a wire from the pin to a ground pin (18 to 25) gives a low
level, and no wire a high level. Do not drive them from a Teensy 4.x
output: a 5 V pull-up into a 3.3 V pin needs a level shifter.

**Steps:**

1. With no wire, read the status once:
   ```sh
   build/linux/parallel_trigger 0x00
   ```
   The program pulses the data lines with code 0 (no change), then prints
   `status = 0x.. busy= ack= paper= select= error=`.
2. Connect one status pin to ground and run it again. Do this for each of
   the five pins. BUSY is inverted in hardware.
3. On Windows, do the same after the InpOut install of run 3, step 4.

**Pass:** each status pin's bit changes when you ground it, and no other
bit changes.

**Known gap:** no program polls or times the status lines, and
`YBOX_PARALLEL` is output only (box.h:446). A timed input needs a new
example. This run checks the levels only.

**Record:** docs/parallel.md (a new section); docs/status.md, the
parallel row.

## Run 5: Cedrus XID box and StimTracker

**Settles:** docs/devices_spec.md:513 (XID: "No box"); box.h:177; the
XID part of docs/device.md:1166-1168; docs/box.md:203-212.

**Prerequisites:** the box on USB (FTDI 0403:6001); the FTDI latency
timer rule. The ysp side speaks XID2 only: XID1 (`ah`) boxes are not
supported (box.h:153-154). ysp opens at 115200; for a box set to another
rate, set the `baud` option (docs/box.md:65).

**Steps:**

1. Find the key: `build/linux/photodiode_check --list`.
2. Monitor the box and press each button:
   ```sh
   build/linux/photodiode_check --key <XID_KEY> --family xid --monitor 30
   ```
   It prints each press and release, the identity (product, model,
   firmware from `_d2`, `_d3`, `_d4`), the fit and the tier. If the box
   was in mode 1 or 2, ysp switches it to XID mode and the identity says
   "(was mode 1 or 2)" (device.h:111-113, 1348-1367).
3. Bind the role with button names, then measure its bounds. Wire board
   B's pin 3 into the box through an optocoupler or a solid-state relay
   across one button (a mechanical relay's bounce goes into the bounds),
   or to the box's external input if it has one:
   ```sh
   build/linux/rigfile_profile --bind resp xid <XID_KEY>
   build/linux/rigfile_profile --option resp buttons '{"1":"left","2":"right"}'
   build/linux/rigfile_bounds --role resp --ref <BOARD_B_KEY> --store
   ```
4. Outputs: wire the box's output line 1 to board A's pin 2 (check the
   voltage) and run
   `device_out_latency --out xid:<XID_KEY> --in <BOARD_A_KEY>`. XID
   outputs are whole milliseconds (box.h:149-154).
5. StimTracker: run step 2 with its key. StimTracker 2 sends 9-byte `o`
   frames (box.h:79-82). Put its light sensor on the display corner and
   run the window test of run 2 with `--family xid`.

**Pass:** step 2: RUNNING, every press and release seen once, no
`garbage` count; step 3: exit code 0 (90% matched, `extra` 0); step 4:
exit code 0.

**Record:** the rig profile (`roles.resp.bounds`); docs/box.md
"Verification"; docs/device.md "Results"; docs/devices_spec.md table
10.1; docs/status.md, the box and device rows.

## Run 6: LSL (net.h)

**Settles:**

- net.h:182 and docs/net.md:147: "no loopback has checked an LSL source"
  (tier UNKNOWN).
- docs/status.md, the net row: "No LabStreamer or other LSL device".
- docs/net.md:540-549 ("Not done"): the LabStreamer, `net_labstreamer_flip`
  never run, the clock offset between two machines.

**Prerequisites:**

1. liblsl on the ysp machine. The Linux desktop has
   `/usr/local/lib/liblsl.so` (1.16.2). `tools/vendor_lsl.py --write`
   fetches 1.17.7 for Ubuntu (noble or jammy); whether that build loads on
   Debian 12 is not checked. Name the file in `YSP_LSL_PATH` if it is not
   on the library path (docs/net.md:16-29).
2. A second machine, `<SECOND_MACHINE>`, on the same wired subnet, with
   LabRecorder and Python with pylsl
   (`uv run --no-project --with pylsl python ...`). If pylsl cannot find
   liblsl, set `PYLSL_LIB` to the liblsl file.
3. Multicast and UDP between the two machines. The repository has no
   firewall notes; allow LSL's ports on both machines.

**Steps:**

1. On the ysp machine, check liblsl alone:
   ```sh
   build/linux/net_loopback --two
   ```
   Exit 0 is a pass, 77 means no liblsl was found.
2. On `<SECOND_MACHINE>`, start an outlet. Save this as `remote_lsl.py`
   and run it:
   ```python
   import time, pylsl
   m = pylsl.StreamOutlet(pylsl.StreamInfo("remote-markers", "Markers", 1, 0, "string", "remote-markers-1"))
   d = pylsl.StreamOutlet(pylsl.StreamInfo("remote-data", "EEG", 4, 1000, "float32", "remote-data-1"))
   n = 0
   t_next = time.perf_counter()
   while True:
       d.push_chunk([[float(n), 0.0, 0.0, 0.0]] * 10)
       if n % 100 == 0:
           m.push_sample(["remote %d" % (n // 100)])
       n += 1
       t_next += 0.01
       time.sleep(max(0.0, t_next - time.perf_counter()))
   ```
3. On the ysp machine, list the streams and read each one for 10 minutes:
   ```sh
   build/linux/net_stream_view --list
   build/linux/net_stream_view --key <REMOTE_DATA_KEY> --seconds 600
   build/linux/net_stream_view --key <REMOTE_MARKERS_KEY> --seconds 60
   ```
   Each second it prints the sample count, Hz, gaps, missing, drops, the
   `offset` (liblsl's time correction), `rtt`, and the remote fit's ppm,
   points and spread.
4. From the ysp machine to the other: start LabRecorder on
   `<SECOND_MACHINE>`, then run
   `build/linux/net_marker_send --n 600 --interval 0.1 --wait 60`. Select
   the stream in LabRecorder and record. Open the XDF and count the
   markers.
5. A 30-minute run of step 3's data stream, for the offset's drift.
6. LabStreamer, if you have one: build `net_labstreamer_flip` (SDL3) and
   run it as docs/net.md:396-426 says; on Linux leave out `--backend`.

**Pass:** step 1 exits 0; step 3: about 1000 samples a second, 0 gaps,
0 missing, 0 drops, an offset and a round trip on each line (docs/net.md:410-414
gives the same checks for one machine); step 4: 600 of 600 markers in
the XDF, in order; `net_marker_send` exits 0.

**Not settled by these runs:** the accuracy of the offset. No program
compares the two machines' clocks against a shared event (docs/net.md:548-549).
Record the offset, its drift over 30 minutes and the round trip, and say
that the accuracy is not measured.

**Record:** docs/net.md "Results" (a new table beside "Real liblsl:
Windows and WSL2", :470) and "Not done"; net.h STATUS; docs/status.md,
the net row; the README status word for net.

## Run 7: EyeLink

**Settles:**

- docs/eye.md:12: "No tracker was attached."
- docs/eye.md:676-679 and eye.h:483: what a tracker reads and takes back
  as a command, "not checked on a tracker".
- docs/eye.md:721: "Whether a tracker's reply ends with a line end is not
  known."
- docs/eye.md:752-754: "A rig run must check each name in
  desc.eyelink_restore: read it, change it, close, and read it again."
- docs/eye.md:824-858, "What a loopback must measure", items 2 to 6.
- docs/player.md:2778-2781: gaze roles on a real tracker; a measured
  `late_s` (:2754-2756); `both` with a tracker's event order.
- docs/player.md:2808-2814: the EDF open, close and copy on a real Host PC.
- eye.h's STATUS block stops at v0.6.4 (eye.h:1046); 0.7.0 to 0.8.1 have
  no hardware entry.

**Prerequisites:**

1. The EyeLink Developers Kit 2.0 or later on `<EYELINK_DISPLAY_PC>`. On
   Debian and Ubuntu, SR Research's apt repository installs
   `libeyelink_core` in `/usr/lib/x86_64-linux-gnu/` (docs/eye.md:31-37).
   Elsewhere, name the file in `YSP_EYELINK_PATH`.
2. The network: the display PC's Ethernet port on the Host PC's subnet.
   The Host PC address is `<HOST_PC_IP>` (SR Research's default is
   100.1.1.1, with the display PC at 100.1.1.2/255.255.255.0; check your
   Host PC). The library binds UDP port 4000 (docs/eye.md:660); allow it
   in the firewall.
3. The library asks for SCHED_RR 99 at every connect (docs/eye.md:660).
   With an `rtprio` grant below 99 it prints a warning and goes on.

**Steps:**

1. Check the library without a tracker: `build/linux/eye_check --dummy`.
2. Connect and read for one minute, with each clock map:
   ```sh
   build/linux/eye_check --address <HOST_PC_IP> --seconds 60
   build/linux/eye_check --address <HOST_PC_IP> --seconds 60 --clock sdk
   ```
   Each second it prints the state, the measured Hz, the latency, BRACKET
   minus SDK, the bracket width and spread, the probes without a reply,
   and the gaze. It sends the mark `eye_check <n>` each second.
3. While step 2 runs, list the threads' policies (item 6 of
   docs/eye.md:824):
   ```sh
   ps -eLo pid,tid,cls,rtprio,comm | grep eye_check
   ```
4. EDF receive. The Host PC takes 8.3 file names:
   ```sh
   build/linux/eye_check --address <HOST_PC_IP> --seconds 20 --edf YSP1.EDF --out ysp1.edf
   ```
   Open `ysp1.edf` in Data Viewer or convert it with `edf2asc`. Find the
   20 `eye_check <n>` messages (item 3 of docs/eye.md:824).
5. BRACKET against SDK over 30 minutes (item 2):
   ```sh
   build/linux/eye_check --address <HOST_PC_IP> --seconds 1800 > bracket_sdk_1800.txt
   ```
6. Variables, the restore list and connect commands. No C program calls
   `yeye_eyelink_read()` or sets `desc.eyelink_restore` or
   `desc.commands`; use the Python binding:
   ```sh
   ~/ysp-venv/bin/python - <<'EOF'
   import ysp.eye as ye
   NAMES = ["sample_rate", "screen_pixel_coords", "calibration_type",
            "file_sample_data", "link_sample_data", "file_event_filter",
            "link_event_filter"]
   t = ye.Tracker(ye.Backend.EYELINK, address="<HOST_PC_IP>",
                  eyelink_restore=NAMES, commands=["sample_rate = 500"])
   assert t.wait_running(10)
   print("commands_failed", t.stats()["commands_failed"])
   for k, v in t.eyelink_saved().items():
       print("saved", k, repr(v))
   for k in NAMES + ["no_such_variable"]:
       try:
           print("read", k, repr(t.eyelink_read(k)))
       except ye.Error as e:
           print("read", k, "error", e.args)
   t.close()
   t = ye.Tracker(ye.Backend.EYELINK, address="<HOST_PC_IP>")
   assert t.wait_running(10)
   for k in NAMES:
       print("after", k, repr(t.eyelink_read(k)))
   t.close()
   EOF
   ```
   The first connect reads each name before any command, then sends
   `sample_rate = 500`. The close writes each saved value back. The second
   connect reads the names again.
7. Calibration. Run `~/ysp-venv/bin/python bindings/python/ysp_eye/example.py
   --eyelink <HOST_PC_IP>`. It calibrates, records three marked trials and
   receives the EDF. It prints each target position but draws nothing:
   the operator accepts at the Host PC. Check the result screen items of
   docs/eye.md:824 (item 5): Enter keeps the new calibration, Escape keeps
   the old one; read both back from the EDF's calibration messages.
8. A gaze role in the player. Build the gaze pack and bind the tracker:
   ```sh
   cd <WORK_DIR> && cp <REPO>/tests/player/gaze/*.json .
   <REPO>/build/linux/pack/ypak build pack.json -o gaze.ysppak
   <REPO>/build/linux/rigfile_profile --bind tracker eyelink eyelink:<HOST_PC_IP>
   <REPO>/build/linux/rigfile_profile --eye-signal eye tracker both display_px
   ```
   `--eye-signal` leaves `late_s` out (profile.c:47-52). Open the profile
   and add `"late_s": 0.05` to `signals.eye`. To have the player's
   connect send commands and restore variables, also set the role's
   options:
   ```sh
   <REPO>/build/linux/rigfile_profile --option tracker commands '["sample_rate = 1000"]'
   <REPO>/build/linux/rigfile_profile --option tracker restore '["sample_rate", "screen_pixel_coords"]'
   ```
   The profile then has (checked with `rigfile_profile`, rigfile.h 0.12.0):
   ```json
   "roles": {
     "tracker": {
       "family": "eyelink",
       "key": "eyelink:<HOST_PC_IP>",
       "options": {
         "commands": ["sample_rate = 1000"],
         "restore": ["sample_rate", "screen_pixel_coords"]
       }
     }
   },
   "signals": {
     "eye": { "adapter": "eye", "eye": "both", "late_s": 0.05, "role": "tracker", "units": "display_px" }
   }
   ```
   Then run:
   ```sh
   <REPO>/build/linux/player/ysp_player gaze.ysppak --out run1 --field participant=1
   ```
   Add `--allow-below-tier tracker` if the player refuses the role for its
   tier. In `run1/session.json`, `signal_roles.eye` has `late_seen_s`,
   `samples`, `track_losses`, `one_eye` and `before_start`. Set `late_s`
   to `late_seen_s` plus a margin (docs/player.md:1081-1083), and run
   again into `run2`. During `run2`, close one eye for 2 s, then both eyes
   for 2 s.
9. Repeat step 8 in binocular mode at each sample rate you use (500,
   1000, 2000 Hz; item 4 of docs/eye.md:824).

**Pass:**

- Steps 1 and 2: exit 0; measured Hz equal to the tracker's rate; the
  BRACKET width under the 2 ms default limit (docs/eye.md:386); no-reply
  probes 0 or a few.
- Step 4: the file arrives, and it has every mark.
- Step 6: each `saved` value equals the matching `read`; the read
  after the close equals the saved value (not 500, unless the tracker
  was at 500 already); `no_such_variable` gives an error with code
  `TRACKER` ("Unknown Variable Name", eye.h:430); `commands_failed` 0.
  Record whether any reply ends with `\r` or `\n` (the `repr()` shows it),
  and whether `screen_pixel_coords` comes back with commas.
- Step 8: `run2` has `late_seen_s` at most `late_s`, `one_eye` above 0
  only during the one-eye closure, `track_losses` above 0, and the input
  bridge's `overwritten` and `lost` 0 (the checks of
  tests/player/real_test.py:1822-1825).

**Record:** docs/eye.md: "Results", "Measurements", the rows of the
"Reading a variable" table (:676-754), "What a loopback must measure" and
"Not done" (:1777); a STATUS entry in eye.h for 0.8.1 on the tracker;
docs/player.md "Results" ("Gaze roles on a rig (0.19.0)", :1716) and
"Not verified" (:2776); the rig profile's `late_s` for the tracker
model; docs/status.md, the eye row; the README status word for eye.

**Known gaps:**

- No program draws calibration targets from `yeye_cal_poll()`, so a
  calibration through ysp needs the Host PC's own display or a new
  example.
- The player drops every eye record except MARK (run.c:1811-1830), so a
  player run keeps no COMMAND, SAVE, RESTORE or CLOCKS record. It does not
  read `commands_failed`.
- `eye_check` sets no screen size, no ring and no Neon or Core backend.
- No tool measures item 1 of docs/eye.md:824 (sample time against light:
  an LED or an artificial eye switched on the rig clock).

## Run 8: Pupil Labs Neon and Core

**Settles:** eye.h:113-114 ("No device of either Pupil type ... was
attached"); docs/eye.md:625-650, "What a device run must verify", items
1 to 12; the 20 ms Neon width limit, "not measured: no Neon was
attached" (docs/eye.md:386); Neon over TCP, "not known if the Companion
app accepts this" (docs/eye.md:105-107).

**Prerequisites:**

- Neon: the Companion app on the phone, on the rig's network, with a
  fixed address `<NEON_IP>` (docs/device.md:457). The app's HTTP API is on
  port 8080; the RTSP and Time Echo ports come from `GET /api/status`.
  No library is needed.
- Core: Pupil Capture 2.0 or later on `<CORE_HOST>` (127.0.0.1 if on
  the same machine), Pupil Remote on port 50020. Each connect starts the
  Annotation_Capture plugin.

**Steps:**

1. Connect, read for 60 s and send marks. For Core use
   `ye.Backend.PUPIL_CORE, address="<CORE_HOST>", port=50020`:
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
2. Neon over TCP: run step 1 again with `neon_tcp=True` (profile option
   `tcp`).
3. Core notifications and connect commands: run step 1 with
   `commands=[...]` and call `t.pupil_core_notify("recording.should_start")`,
   wait 10 s, then `t.pupil_core_notify("recording.should_stop")`. Pupil
   Capture must start and stop a recording.
4. Measure the BRACKET widths on Wi-Fi and on a wired network (item 9).
5. A gaze role: the player refuses `display_px` for a Pupil tracker
   (docs/player.md:304). Copy `tests/player/gaze/experiment.json`, set
   the gaze role's `units` to `device`, bind
   `rigfile_profile --bind tracker pupil_neon pupil_neon:<NEON_IP>:8080`
   and `rigfile_profile --eye-signal eye tracker both device`, add
   `late_s` 0.05, and measure `late_seen_s` as in run 7, step 8. The
   example's layout assumes display pixels, so check only the
   `session.json` counts. The roles in the profile:
   ```json
   "neon": { "family": "pupil_neon", "key": "pupil_neon:<NEON_IP>:8080", "options": { "tcp": true } },
   "core": { "family": "pupil_core", "key": "pupil_core:<CORE_HOST>:50020" }
   ```
   (bindings/python/ysp_rigfile/tests/test_rigfile.py:447-450). Leave
   out `tcp` unless step 2 showed that the app accepts it.

**Pass:** RUNNING within 10 s; measured Hz equal to the device's rate;
marks reach the recording (Neon Cloud or Pupil Player); the BRACKET width
under the default limit (Neon 20 ms, Core 5 ms); `link_gaps` 0 on a
wired network.

**Record:** docs/eye.md "What a device run must verify" (answer each
item), "Measurements" and "Not done"; the width limits in eye.h if the
run moves them; docs/status.md, the eye row.

## Run 9: webcam

**Settles:** webcam.c:26: "It has not run: no camera was attached";
docs/eye.md:1338-1340 and the list "Webcam: what a camera run must
measure" (docs/eye.md:1744-1775).

**Steps:**

1. Fetch ONNX Runtime and the models:
   `uv run --no-project python tools/vendor_eye_cam.py --write`.
2. Run the example (docs/eye.md:1553):
   ```sh
   build/linux/eye_webcam --lib third_party/onnxruntime/linux_x64/libonnxruntime.so \
       --models third_party/eye_cam/models --ppd 40
   ```
   Press C to calibrate (13 targets) and V to validate (9 targets).
3. Run it for 5 minutes with `--threads 1`, `--threads 2` and
   `--threads 4`, and validate three times (docs/eye.md:1748-1775).

**Pass:** about 28 ms a frame at 2 threads, inside the 33 ms of a
30 fps camera (docs/eye.md:1641-1643); no frame refused for a stall;
the validation error printed.

**Known gap:** the flash item of docs/eye.md:1754-1759 needs a flash at
a known flip time. `eye_webcam` draws with SDL_Renderer, has no flash
mode and keeps no ring.

**Record:** docs/eye.md "Webcam: results" (:1601) and "Not done".

## Run 10: VPixx (dpx.h)

**Settles:**

- docs/dpx.md:13: "No VPixx device was attached during this work."
- info.c:20-21: "None has run against a VPixx device."
- docs/dpx.md:768-804: "What a loopback must measure" and "What a
  PROPixx and a photodiode must measure", items 1 to 8.
- docs/dpx.md:850-860: the open questions.
- device.md:582: no tool measures `latency` or `bounds` for a dpx role.

**Prerequisites:** VPixx Software Tools (the tested build is 2024-10-23,
`vpixx-device-server` release_9.1). On Linux, `libdpx.so` talks to the
`vpixx-device-server` service at 127.0.0.1:9827, which owns the USB
device (docs/dpx.md:72-88). The server listens on 0.0.0.0:9827: on a
shared network, block that port (docs/dpx.md:79-80). Name libdpx in
`YSP_DPX_PATH` if it is not in the install's place.

**Steps:**

1. Identity, video and clock:
   ```sh
   build/linux/dpx_info --seconds 60
   ```
   Record the UPDATE round trip (p50, max), the fit's width and ppm, and
   the reader's CPU time (docs/dpx.md:61-68).
2. DOUT: wire DOUT bit 0 to a scope, or to board A's pin 2 through a
   divider (DOUT is TTL), and run
   `build/linux/dpx_info --seconds 60 --pulse`. Each second it sends a
   1 ms pulse on DOUT. Measure the width on the scope or in
   `photodiode_check --key <BOARD_A_KEY> --monitor 70` (a second
   terminal). `dpx_info` does not print each pulse's MARK record
   (info.c sets no ring). For the device time of each pulse and its map
   to the rig clock, use the binding:
   ```sh
   ~/ysp-venv/bin/python - <<'EOF'
   import time, ysp.dpx as d
   x = d.Dpx("io", key="dpx:<SERIAL>")
   for i in range(60):
       x.pulse(1, 0.001)
       time.sleep(1)
       for r in x.records():
           if r["kind"] == d.RecordKind.MARK:
               print(r["out_t_before"], r["device_ns"], r["mapped"])
   x.close()
   EOF
   ```
   `mapped` is the pulse's device time on the rig clock, in seconds. The
   board's edge times from `photodiode_check --monitor` are on the same
   clock; compare the two lists.
3. DIN: wire board B's pin 3 to DIN bit 0 (check the level), and press a
   RESPONSEPixx button if you have one. Run `dpx_info --seconds 60` and
   pulse the board with
   `device_out_latency --out line:<BOARD_B_KEY> --n 50` (board B's pin 3
   also wired to its pin 2). Every pulse must give a DIN event.
4. Bind the role:
   ```sh
   build/linux/rigfile_profile --bind io dpx dpx:<SERIAL>
   build/linux/rigfile_profile --option io model <MODEL>
   build/linux/rigfile_profile --option io din '{"box": 255, "sync": 256, "active_low": 0}'
   build/linux/rigfile_profile --option io pixel_mode gb
   ```
   Add `"pulse_s": 0.002` by text editor (docs/device.md:500-501). The
   role then has this form (checked with `rigfile_profile`):
   ```json
   "io": {
     "family": "dpx",
     "key": "dpx:<SERIAL>",
     "pulse_s": 0.002,
     "options": {
       "din": { "active_low": 0, "box": 255, "sync": 256 },
       "model": "<MODEL>",
       "pixel_mode": "gb"
     }
   }
   ```
5. Pixel Mode and the vsync trigger: copy `tests/player/oddball/`, put
   `dpx` in the `trig` role's `family`, bind `trig` as in step 4, and run
   the player as in run 3, step 5. Put a photodiode on the screen and DOUT
   on a scope: the DOUT edge against the light gives the per-rig offset.
6. PROPixx sub-frames. Set the sequencer with the binding, then draw:
   ```sh
   ~/ysp-venv/bin/python -c "import ysp.dpx as d; x = d.Dpx('io'); x.seq_set(d.Seq.QUAD4X); print(x.video()); x.close()"
   build/linux/gfx_subframes --n 4 --fullscreen --seconds 30 --period-ns <PERIOD_NS>
   ```
   Use the period that `dpx_info` printed. Do it again with `Seq.QUAD12X`
   and `--n 12`. Put the photodiode on the projected image for each slot
   (items 1 to 8 of docs/dpx.md:783-804). Set the sequencer back to
   `Seq.RGB` after the run.

**Pass:** step 1 exits 0 with a fit (`ready`); step 2: width within the
scope's resolution of 1 ms, one edge per second; step 3: one DIN event per
pulse; step 5: one DOUT edge per trigger. No numeric bar is set.
Design limits: the fit refuses pairs wider than 1.3 ms (dpx.h:116-118);
screen.h warns at a period more than 200 ppm off (docs/dpx.md:424-427).

**Record:** docs/dpx.md "Results" (:806) and the open questions (:850);
dpx.h STATUS; docs/gfx.md (sub-frames: "No PROPixx was attached");
docs/status.md, the dpx row; the README status word for dpx.

**Known gaps:**

- `dpx_info --pulse` says it prints the device time of each marker
  (info.c:14-15), but it sets no ring and prints only counts.
- No program times DIN against a reference or DOUT against the MARK
  record, and no tool writes a dpx role's `latency` or `bounds`.
- `gfx_subframes` draws a moving disc. The "one code in one sub-frame at
  a time" script of docs/dpx.md:783-785 does not exist.

## After each run

1. Put the numbers, the machine and the conditions in the header's doc
   (`docs/<name>.md`), in its "Results" or measurements table.
2. Remove or change each sentence that this guide cites as "Settles".
3. Update the header's STATUS comment. A change to a header bumps its
   version (CLAUDE.md, "Changing a header"), and the bump also goes to the
   binding's `pyproject.toml` and stub.
4. Update docs/status.md: the row in "Verified on hardware", the machine
   paragraph, and the header's entry.
5. Update the README Headers table: the status word ("no device" becomes
   the number of machines).
6. Keep the result files in the rig profile's `loopback/` folder. Check
   the profile with `rigfile_profile`: exit code 0.
