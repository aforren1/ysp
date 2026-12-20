#!/usr/bin/env python3
"""The player in a real window, with a participant made of a uinput keyboard.

Not in ctest: it needs an X display, /dev/uinput, and the keyboard rule of
tools/linux/70-ysp-input.rules (docs/screen.md, "Kernel key times"). It
changes the display's gamma ramp for the abort test and puts it back.

    python3 tests/player/real_test.py --bin BUILD --out DIR [--only NAME]
                                      [--trials N] [--windowed] [--player EXE]

Cases (--only takes one name):
  rdk afc2 stroop oddball   each worked example for N trials (default 30):
                            the data set has the columns of --sim; each
                            response is the key sent, its time inside the
                            write() that sent it; frames dropped and the
                            residuals are reported. oddball's trigger role
                            is a TriggerBox on a pty pair: the bytes read
                            are the codes events.csv says went out, and
                            session.json and the device_text rows name
                            its port (player 0.23.0).
  oddball_offset            oddball with display.onset_offset_s
                            12.345679 ms in its rig profile: session.json
                            names it, each flip record's onset is a
                            whole microsecond (GLX_OML's UST) plus it,
                            and each code at a flip has its frame's onset
                            row as its deadline (oddball checks the same
                            with 0)
  rule                      oddball with its response role on a LINE board
                            emulated on a second pty pair: the presses
                            come over the input bridge, the response's
                            code goes out from the board's reader thread
                            (a ydev_rule), and the rows have no
                            SENT_MISMATCH
  box_error                 oddball with an error (--max-seconds 4)
                            and no tracker: exit 1, the TriggerBox's
                            device_text rows and device_ring_lost still
                            written (player 0.23.0)
  abort                     Shift+Esc in the middle: exit 3, the rows of
                            the finished trials, session.json "aborted",
                            the mode and the gamma ramp back
  panic                     a frame loop that hangs (--hang-at-trial, a
                            test option), then Shift+Esc 3 times: the
                            watchdog ends the process (99), the rows of
                            the finished trials are on disk, the ramp back
  refuse                    display.min_tier in a window, a required role
                            with no device, a rig file that does not exist;
                            the rig profile's monitor and audio.device: one
                            the machine lacks is refused by name, one it has
                            is the one session.json names; a monitor on
                            another X screen is refused, then runs with
                            DISPLAY set to the screen the message names
  alloc                     the four examples (oddball with its pty
                            TriggerBox) through player_alloc_test --real:
                            no heap call on the frame thread inside
                            pl_frame(), keys and codes included
  signals                   G18: two signal roles fed by two uinput mice,
                            each bound by a click (the first mouse twice:
                            refused); the left mouse removed after trial
                            2 and a third bound by a click; each hit, the
                            bindings in session.json, the lateness seen
                            (the mouse rule of 70-ysp-input.rules)
  devices                   oddball with its trigger role on a VPixx
                            device and an EyeLink role marked at the same
                            flips, both fakes (player_fake_devices): every
                            code at its flip, none failed, the eye stream
                            at the fake's 1000 Hz, the RESPONSEPixx
                            presses and tracker events in events.csv,
                            the tracker's file (EDF) copied into the data
                            set with its SHA-256 in session.json; then
                            its response on the VPixx role: each trial
                            answered by the fake's button, rt_s the
                            press minus the flip record's onset to the
                            ns; then Shift+Esc in the middle
                            (devices_abort): exit 3, and the file still
                            copied; then devices_error; then
                            devices_badopen
  devices_resp              the second part of devices only
  devices_error             a part of devices only (player 0.21.0): an
                            error (--max-seconds 6) ends the session,
                            exit 1; the early end still copies the
                            tracker's file, writes devices_end with the
                            tracker running, then closes the tracker
                            before the data set: the RESTORE rows and the
                            closed state are in events.csv
  devices_badopen           the last part of devices only: the devices'
                            definition with vblank_mode=0, so the
                            screen's open fails while the fake VPixx
                            device's reader pushes into the input bridge
                            (a press every 4 ms): 5 runs, each exit 1
                            with the screen's message
  devices_resp_offset       devices_resp with the rig's
                            display.onset_offset_s: the presses keep
                            their clock, each onset is the UST plus the
                            offset (GLX_OML only, else a SKIP line),
                            rt_s the press minus that onset
  alloc_devices             devices' first run through player_alloc_test
                            --real: the tracker's log rows (commands,
                            texts, CLOCKS) and the marks with no heap
                            call on the frame thread
  gaze                    the gaze example (signal_spec.md 15.5) on the
                            mouse emulation, a uinput absolute pointer
                            on a path: each fixation, the end position,
                            a lost track (the middle button) as one
                            signal_lost hit, session.json's gaze role;
                            then at 2 kHz with each gaze stamp 10 ms early
                            and a poll's last right eye in the next poll
                            (--test-eye-split): each sample still one
                            mean of two eyes, the samples stamped before
                            the run not fed; then one 1.5 s frame
                            (--test-stall): the input bridge's store runs
                            full, and the session stops
  gaze_cost2000 gaze_cost50 gaze_cost2000l
                            (by name only) the frame work of a gaze role
                            at 2 kHz binocular, at 50 Hz, and at 2 kHz
                            with one eye taken
  signals_examples          G18: bimanual (two mice by click) and
                            visuomotor (one, device any) on uinput mice
                            on circles for 15 s, then Shift+Esc: exit 3,
                            no guard stop, every role fed

The participant: a --sim run of the same seed gives each trial's key (the
correct one) and how long the trial takes before its `from` stimulus and
after the response. A real trial is then timed from the participant's own
last press, so the error of one trial does not add to the next. Every
seventh trial is silent (a timeout). A key goes out only while the
player's window has the input focus (_NET_ACTIVE_WINDOW's _NET_WM_PID).
"""
import argparse
import csv
import decimal
import fcntl
import hashlib
import json
import math
import os
import random
import re
import select
import shutil
import signal
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
fails = 0

# linux/input-event-codes.h
EV_SYN, EV_KEY = 0, 1
KEYS = {"left": 105, "right": 106, "r": 19, "g": 34, "b": 48, "esc": 1, "shift": 42}
# linux/uinput.h
UI_SET_EVBIT = 0x40045564
UI_SET_KEYBIT = 0x40045565
UI_DEV_SETUP = 0x405C5503
UI_DEV_CREATE = 0x5501
UI_DEV_DESTROY = 0x5502
UI_SET_RELBIT = 0x40045566
EV_REL, REL_X, REL_Y, REL_WHEEL, BTN_LEFT = 2, 0, 1, 8, 0x110
UI_SET_ABSBIT = 0x40045567
UI_ABS_SETUP = 0x401C5504
EV_ABS, ABS_X, ABS_Y, BTN_RIGHT, BTN_MIDDLE = 3, 0, 1, 0x111, 0x112


def check(cond, msg):
    global fails
    if not cond:
        fails += 1
        print("  FAIL: %s" % msg, flush=True)
    return cond


class Keyboard:
    """A uinput keyboard with the keys the definitions name, Shift and Esc."""

    def __init__(self):
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        # udev takes a device for a keyboard (ID_INPUT_KEYBOARD, which the
        # rule's ACL needs) when it has keys 1 to 31; only the keys of KEYS
        # are ever sent
        for k in sorted(set(range(1, 32)) | set(KEYS.values())):
            fcntl.ioctl(self.fd, UI_SET_KEYBIT, k)
        setup = struct.pack("HHHH80sI", 3, 0x1234, 0x5678, 1, b"ysp-player-test", 0)
        fcntl.ioctl(self.fd, UI_DEV_SETUP, setup)
        fcntl.ioctl(self.fd, UI_DEV_CREATE)

    def _ev(self, typ, code, value):
        return struct.pack("llHHi", 0, 0, typ, code, value)

    def key(self, name, value):
        """One key event and its SYN in one write(); returns the
        CLOCK_MONOTONIC ns just before and just after it (ysp_rt's clock)."""
        buf = self._ev(EV_KEY, KEYS[name], value) + self._ev(EV_SYN, 0, 0)
        t0 = time.monotonic_ns()
        os.write(self.fd, buf)
        t1 = time.monotonic_ns()
        return t0, t1

    def close(self):
        try:
            fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        finally:
            os.close(self.fd)


class Mouse:
    """A uinput mouse: relative X and Y, a wheel and a left button, what udev
    takes for a mouse (ID_INPUT_MOUSE) and ysp/screen.h's raw mouse reader
    reads (tools/linux/70-ysp-input.rules)."""

    def __init__(self, name):
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        fcntl.ioctl(self.fd, UI_SET_KEYBIT, BTN_LEFT)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_REL)
        fcntl.ioctl(self.fd, UI_SET_RELBIT, REL_X)
        fcntl.ioctl(self.fd, UI_SET_RELBIT, REL_Y)
        fcntl.ioctl(self.fd, UI_SET_RELBIT, REL_WHEEL)
        setup = struct.pack("HHHH80sI", 3, 0x1234, 0x5679, 1, name.encode(), 0)
        fcntl.ioctl(self.fd, UI_DEV_SETUP, setup)
        fcntl.ioctl(self.fd, UI_DEV_CREATE)
        self.open = True

    def _ev(self, typ, code, value):
        return struct.pack("llHHi", 0, 0, typ, code, value)

    def move(self, dx, dy):
        buf = b""
        if dx:
            buf += self._ev(EV_REL, REL_X, dx)
        if dy:
            buf += self._ev(EV_REL, REL_Y, dy)
        os.write(self.fd, buf + self._ev(EV_SYN, 0, 0))

    def wheel(self, notches):
        os.write(self.fd, self._ev(EV_REL, REL_WHEEL, notches) + self._ev(EV_SYN, 0, 0))

    def click(self):
        os.write(self.fd, self._ev(EV_KEY, BTN_LEFT, 1) + self._ev(EV_SYN, 0, 0))
        time.sleep(0.05)
        os.write(self.fd, self._ev(EV_KEY, BTN_LEFT, 0) + self._ev(EV_SYN, 0, 0))

    def close(self):
        if not self.open:
            return
        self.open = False
        try:
            fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        finally:
            os.close(self.fd)


class Pointer:
    """A uinput absolute pointer (a QEMU tablet's shape: ABS_X, ABS_Y and
    buttons, no touch): no acceleration. X's map from its range to the
    screen is not the identity on every desktop (here x went 2 px a count),
    so calibrate() measures it with XQueryPointer. Its middle button held
    is the mouse emulation's lost track (player 0.19.0)."""

    def __init__(self, name, w, h):
        self.map = [(1.0, 0.0), (1.0, 0.0)]   # screen = a * count + b, per axis
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        for b in (BTN_LEFT, BTN_RIGHT, BTN_MIDDLE):
            fcntl.ioctl(self.fd, UI_SET_KEYBIT, b)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_ABS)
        for code, hi in ((ABS_X, w - 1), (ABS_Y, h - 1)):
            fcntl.ioctl(self.fd, UI_SET_ABSBIT, code)
            fcntl.ioctl(self.fd, UI_ABS_SETUP, struct.pack("H2x6i", code, 0, 0, hi, 0, 0, 0))
        setup = struct.pack("HHHH80sI", 3, 0x1234, 0x567A, 1, name.encode(), 0)
        fcntl.ioctl(self.fd, UI_DEV_SETUP, setup)
        fcntl.ioctl(self.fd, UI_DEV_CREATE)
        self.open = True

    def _ev(self, typ, code, value):
        return struct.pack("llHHi", 0, 0, typ, code, value)

    def _raw(self, cx, cy):
        os.write(self.fd, self._ev(EV_ABS, ABS_X, int(round(cx))) + self._ev(EV_ABS, ABS_Y, int(round(cy))) + self._ev(EV_SYN, 0, 0))

    def at(self, x, y):
        (ax, bx), (ay, by) = self.map
        self._raw((x - bx) / ax, (y - by) / ay)

    def calibrate(self, w, h):
        """Two points well inside the screen; False when X gives no root
        position or a map that does not move."""
        import ctypes
        try:
            xl = ctypes.cdll.LoadLibrary("libX11.so.6")
        except OSError:
            return False
        xl.XOpenDisplay.restype = ctypes.c_void_p
        xl.XDefaultRootWindow.restype = ctypes.c_ulong
        xl.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        xl.XQueryPointer.argtypes = [ctypes.c_void_p, ctypes.c_ulong] + [ctypes.c_void_p] * 7
        xl.XCloseDisplay.argtypes = [ctypes.c_void_p]
        dpy = xl.XOpenDisplay(None)
        if not dpy:
            return False
        root = xl.XDefaultRootWindow(dpy)
        pts = []
        for c in ((w * 0.1, h * 0.1), (w * 0.4, h * 0.6)):
            for _ in range(2):   # the first event after a create can be lost
                self._raw(*c)
                time.sleep(0.15)
            v = [ctypes.c_int() for _ in range(4)]
            r, ch, m = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_uint()
            xl.XQueryPointer(dpy, root, ctypes.byref(r), ctypes.byref(ch), *[ctypes.byref(x) for x in v], ctypes.byref(m))
            pts.append((c, (v[0].value, v[1].value)))
        xl.XCloseDisplay(dpy)
        (c0, s0), (c1, s1) = pts
        mp = []
        for k in range(2):
            if s1[k] == s0[k]:
                return False
            a = (s1[k] - s0[k]) / (c1[k] - c0[k])
            mp.append((a, s0[k] - a * c0[k]))
        self.map = mp
        return True

    def button(self, b, down):
        os.write(self.fd, self._ev(EV_KEY, b, 1 if down else 0) + self._ev(EV_SYN, 0, 0))

    def close(self):
        if not self.open:
            return
        self.open = False
        try:
            fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        finally:
            os.close(self.fd)


def focus_pid():
    try:
        w = subprocess.run(["xprop", "-root", "_NET_ACTIVE_WINDOW"], capture_output=True, text=True, timeout=2).stdout
        wid = w.split("#")[-1].split(",")[0].strip()
        if not wid.startswith("0x") or int(wid, 16) == 0:
            return None
        p = subprocess.run(["xprop", "-id", wid, "_NET_WM_PID"], capture_output=True, text=True, timeout=2).stdout
        return int(p.strip().split()[-1])
    except (ValueError, IndexError, subprocess.SubprocessError):
        return None


def xrandr_state():
    out = subprocess.run(["xrandr", "--verbose", "--current"], capture_output=True, text=True).stdout
    keep = []
    for line in out.splitlines():
        s = line.strip()
        if " connected" in line or s.startswith("Gamma:") or s.startswith("Brightness:") or "*current" in s:
            keep.append(s)
    return keep


def output_name():
    for line in subprocess.run(["xrandr", "--current"], capture_output=True, text=True).stdout.splitlines():
        if " connected" in line:
            return line.split()[0]
    return None


def restore_display():
    """After a player that had to be killed: X keeps a ramp and a mode
    after the process ends (docs/screen.md)."""
    out = output_name()
    if out:
        subprocess.run(["xrandr", "--output", out, "--mode", "1920x1080", "--rate", "60", "--gamma", "1:1:1"])
    print("  the player did not end: killed, and the mode and ramp put back with xrandr", flush=True)


def read_csv(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def header(path):
    with open(path, newline="") as f:
        return f.readline().strip()


class Ctx:
    def __init__(self, a):
        self.bin = os.path.abspath(a.bin)
        self.out = os.path.abspath(a.out)
        self.player = a.player or os.path.join(self.bin, "player", "ysp_player")
        self.make_rig = os.path.join(self.bin, "player", "player_make_rig")
        self.ypak = os.path.join(self.bin, "pack", "ypak")
        self.trials = a.trials
        self.windowed = a.windowed
        self.font = a.font
        # the player's own options that a case's roles need (set by main())
        # the oddball's resp is a keyboard with min_tier 2: no keyboard has a
        # tier from a rig profile today (docs/player.md), so its runs start
        # with --allow-below-tier; a LINE board with a checked bounds file
        # is tier 1 and needs none
        self.odd_extra = ["--allow-below-tier", "resp"]
        self.line_extra = []


def build_pack(ctx, name):
    src = os.path.join(HERE, name)
    work = os.path.join(ctx.out, name + "_src")
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(src, work)
    if name == "stroop":
        os.makedirs(os.path.join(work, "fonts"), exist_ok=True)
        shutil.copyfile(ctx.font, os.path.join(work, "fonts", "NotoSans-Regular.ttf"))
    pack = os.path.join(ctx.out, name + ".ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", pack], cwd=work, stdout=subprocess.DEVNULL)
    with open(os.path.join(work, "pack.json")) as f:
        entry = json.load(f)["experiment"]["source"]
    with open(os.path.join(work, entry)) as f:
        definition = json.load(f)
    return pack, definition


def make_rig(ctx, name, trig_port=None, resp_port=None):
    rig = os.path.join(ctx.out, "rig_" + name)
    shutil.rmtree(rig, ignore_errors=True)
    os.makedirs(rig)
    subprocess.check_call([ctx.make_rig, rig])
    path = os.path.join(rig, "profile.json")
    if trig_port:
        with open(path) as f:
            prof = json.load(f)
        prof["roles"]["trig"] = {"family": "triggerbox", "key": "port:" + trig_port}
        if resp_port:
            # a bounds loopback for the board, so its role is tier 1 (ysp/
            # rigfile.h, TIER): a fixture in the shape bounds.c writes, not a
            # measurement of this emulated board
            text = ("# a test fixture, not a measurement\nformat ysp-in-bounds 1\ndate 2026-11-10T00:00:00Z\nin_family line\n"
                    "n 200\nmissed 0\nlo_s -0.000100000\nmedian_s 0.000050000\nhi_s 0.000400000\n").encode()
            sha = hashlib.sha256(text).hexdigest()
            os.makedirs(os.path.join(rig, "loopback"), exist_ok=True)
            with open(os.path.join(rig, "loopback", sha + ".txt"), "wb") as f:
                f.write(text)
            prof["roles"]["resp"] = {"family": "line", "key": "port:" + resp_port,
                                     "bounds": {"n": 200, "lo_s": -0.0001, "hi_s": 0.0004, "date": "2026-11-10T00:00:00Z", "sha256": sha}}
        with open(path, "w", newline="\n") as f:
            json.dump(prof, f, indent=2, sort_keys=True)
            f.write("\n")
    return path


def the_response(definition):
    t = list(definition["trials"].values())[0]
    r = t["response"]
    return r["from"], float(r.get("duration_s", 0)), float(r.get("minimum_valid_rt_s", 0))


def key_of(definition):
    """The response column's name of each choice to the key that makes it."""
    r = list(definition["trials"].values())[0]["response"]
    out = {}
    for c in r["choices"]:
        if isinstance(c, str):
            out[c] = c
        else:
            out[c.get("name", c["key"])] = c["key"]
    return out


def plan_from_sim(ctx, name, pack, rig, n):
    """Each trial's key and its times before `from` and after the response,
    from a --sim run of the same seed with the correct participant."""
    d = os.path.join(ctx.out, name + "_sim")
    shutil.rmtree(d, ignore_errors=True)
    cmd = [ctx.player, pack, "--out", d, "--sim", "--seed", "11", "--field", "participant=1", "--max-trials", str(n)]
    if rig:
        cmd += ["--rig", rig]
    subprocess.check_call(cmd, stdout=subprocess.DEVNULL)
    return d, read_csv(os.path.join(d, "trials.csv")), read_csv(os.path.join(d, "events.csv")), read_csv(os.path.join(d, "frames.csv"))


def timing_plan(trials, events, frames, frm, duration):
    first = {}
    for fr in frames:
        if fr["trial_index"] != "" and fr["trial_index"] not in first:
            first[fr["trial_index"]] = float(fr["onset_s"])
    onset = {}
    resp = {}
    for e in events:
        if e["kind"] == "onset" and e["stimulus"] == frm and e["trial_index"] not in onset:
            onset[e["trial_index"]] = float(e["t_s"])
        if e["kind"] == "response":
            resp[e["trial_index"]] = float(e["t_s"])
    plan = []
    for i, row in enumerate(trials):
        ti = row["trial_index"]
        nxt = str(int(ti) + 1)
        pre = onset[ti] - first[ti]
        end = resp.get(ti, onset[ti] + duration)
        post = (first[nxt] - end) if nxt in first else 0.5
        plan.append({"key": row["response"], "pre": pre, "post": post})
    return plan


class Pty:
    """tests/loopback/pty_pair.py: two pseudo-terminals, bytes copied
    between them. The player's TriggerBox writes to one; this reads the
    other."""

    def __init__(self):
        self.p = subprocess.Popen([sys.executable, os.path.join(ROOT, "tests", "loopback", "pty_pair.py")], stdout=subprocess.PIPE, text=True)
        pid, a, b = self.p.stdout.readline().split()
        self.a, self.b = a, b
        self.fd = os.open(b, os.O_RDONLY | os.O_NONBLOCK | os.O_NOCTTY)
        self.data = bytearray()
        self.stop = False
        self.t = threading.Thread(target=self._read, daemon=True)
        self.t.start()

    def _read(self):
        while not self.stop:
            r, _, _ = select.select([self.fd], [], [], 0.1)
            if r:
                try:
                    self.data += os.read(self.fd, 4096)
                except BlockingIOError:
                    pass

    def close(self):
        if self.stop:
            return
        time.sleep(0.3)
        self.stop = True
        self.t.join()
        os.close(self.fd)
        self.p.send_signal(signal.SIGTERM)
        self.p.wait(timeout=5)


class LineBoard(Pty):
    """A board of the ysp line protocol (ysp/box.h, YBOX_LINE) on a pty
    pair: it answers "i" and "q", sends a sync every 100 ms, and a button's
    edges on press(). Its counter is CLOCK_MONOTONIC in microseconds, so a
    press's time is known on the host's clock as well."""

    def __init__(self):
        self.p = subprocess.Popen([sys.executable, os.path.join(ROOT, "tests", "loopback", "pty_pair.py")], stdout=subprocess.PIPE, text=True)
        pid, a, b = self.p.stdout.readline().split()
        self.a, self.b = a, b
        self.fd = os.open(b, os.O_RDWR | os.O_NONBLOCK | os.O_NOCTTY)
        self.lock = threading.Lock()
        self.data = bytearray()
        self.stop = False
        self.t = threading.Thread(target=self._run, daemon=True)
        self.t.start()

    def _send(self, line):
        with self.lock:
            os.write(self.fd, (line + "\n").encode())

    def _run(self):
        buf = b""
        last_sync = 0.0
        while not self.stop:
            r, _, _ = select.select([self.fd], [], [], 0.02)
            if r:
                try:
                    buf += os.read(self.fd, 4096)
                except BlockingIOError:
                    pass
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    line = line.strip().decode("ascii", "replace")
                    if line == "i":
                        self._send("I ysp-line 1 test resp")
                    elif line.startswith("q "):
                        self._send("Q %s %d" % (line[2:], time.monotonic_ns() // 1000))
            if time.monotonic() - last_sync >= 0.1:
                last_sync = time.monotonic()
                self._send("S %d" % (time.monotonic_ns() // 1000))

    def press_stamped(self, ch, t_us):
        """A press stamped t_us on the board's clock, sent now: a report
        read late with an earlier stamp."""
        self._send("E %d %d 1" % (t_us, ch))
        self._send("E %d %d 0" % (t_us + 20000, ch))

    def press(self, ch):
        t = time.monotonic_ns() // 1000
        self._send("E %d %d 1" % (t, ch))
        time.sleep(0.08)
        self._send("E %d %d 0" % (time.monotonic_ns() // 1000, ch))
        return t * 1000, t * 1000


def run_real(ctx, name, pack, plan, rig, extra=(), silent_every=7, abort_after=None, panic_after=None, rt_range=(0.35, 0.6), board=None):
    """Runs the player for real and plays the participant. Returns the exit
    code, the data folder, the presses sent and the player's output."""
    d = os.path.join(ctx.out, name + "_real")
    shutil.rmtree(d, ignore_errors=True)
    cmd = [ctx.player, pack, "--out", d, "--seed", "11", "--field", "participant=1", "--max-trials", str(len(plan)), "--measure"]
    if rig:
        cmd += ["--rig", rig]
    if ctx.windowed:
        cmd += ["--windowed"]
    cmd += list(extra)
    rng = random.Random(5)
    kb = Keyboard()
    time.sleep(1.5)   # X adds a new keyboard about a second after its node (docs/screen.md)
    sent = []
    out_lines = []
    # an empty user config folder: a run with no --rig would load the
    # user's own rig profile, and the cases must not depend on it
    cfg = os.path.join(ctx.out, "config")
    os.makedirs(cfg, mode=0o700, exist_ok=True)
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, XDG_CONFIG_HOME=cfg))
    try:
        line = p.stdout.readline()
        out_lines.append(line)
        if "running" not in line:
            p.wait(timeout=30)
            out_lines += p.stdout.readlines()
            return p.returncode, d, sent, "".join(out_lines)
        t_next = time.monotonic() + 0.03   # the first frame follows the line
        focused = False
        for i, tr in enumerate(plan):
            target = t_next + tr["pre"]
            if abort_after is not None and i == abort_after:
                time.sleep(max(0.0, target + 0.2 - time.monotonic()))
                if not check(focus_pid() == p.pid, "%s: the player's window has no focus; no Shift+Esc sent" % name):
                    break
                kb.key("shift", 1)
                t0, t1 = kb.key("esc", 1)
                kb.key("esc", 0)
                kb.key("shift", 0)
                sent.append({"trial": i, "key": "shift+esc", "t0": t0, "t1": t1})
                break
            if panic_after is not None and i == panic_after:
                time.sleep(max(0.0, target + 1.0 - time.monotonic()))
                if not check(focus_pid() == p.pid, "%s: the player's window has no focus; no Shift+Esc sent" % name):
                    break
                for k in range(3):
                    kb.key("shift", 1)
                    t0, t1 = kb.key("esc", 1)
                    kb.key("esc", 0)
                    kb.key("shift", 0)
                    sent.append({"trial": i, "key": "shift+esc", "t0": t0, "t1": t1})
                    time.sleep(0.3)
                break
            silent = silent_every and i % silent_every == silent_every - 1
            if silent:
                t_next = target + plan[i]["_duration"] + tr["post"]
                continue
            rt = rng.uniform(*rt_range)
            t_press = target + rt
            time.sleep(max(0.0, t_press - time.monotonic()))
            if p.poll() is not None:
                break
            if board:
                # a button of the LINE board: no focus needed, the press is
                # the board's own time
                t0, t1 = board.press(tr["button"])
                if tr.get("late_read"):
                    # the other button, stamped 50 ms before that press and
                    # read 100 ms after it
                    time.sleep(0.02)
                    board.press_stamped(tr["late_read"], t0 // 1000 - 50000)
                    sent.append({"trial": i, "key": "late", "name": tr["late_name"], "t0": t0 - 50000000, "t1": t0 - 50000000})
            else:
                if not focused:
                    focused = focus_pid() == p.pid
                    if not check(focused, "%s: the player's window has no focus; no key sent" % name):
                        break
                t0, t1 = kb.key(tr["key"], 1)
                time.sleep(0.08)
                kb.key(tr["key"], 0)
            sent.append({"trial": i, "key": tr["key"], "name": tr.get("name", tr["key"]), "t0": t0, "t1": t1})
            t_next = t0 / 1e9 + tr["post"]
        try:
            p.wait(timeout=60)
        except subprocess.TimeoutExpired:
            pass
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
            restore_display()
        kb.close()
    out_lines += p.stdout.readlines()
    return p.returncode, d, sent, "".join(out_lines)


def frame_report(name, d):
    frames = read_csv(os.path.join(d, "frames.csv"))
    dropped = sum(int(f["dropped"] or 0) for f in frames)
    res = [float(f["residual_s"]) for f in frames if f["residual_s"]]
    tiers = {}
    for f in frames:
        tiers[f["tier"]] = tiers.get(f["tier"], 0) + 1
    late = [f for f in frames if int(f["dropped"] or 0) > 0]
    res_sorted = sorted(abs(x) for x in res)
    p99 = res_sorted[int(len(res_sorted) * 0.99)] if res_sorted else 0
    print("  %s: %d frames, %d dropped, residual |max| %.1f us, |p99| %.1f us, tiers %s" %
          (name, len(frames), dropped, max(res_sorted) * 1e6 if res_sorted else 0, p99 * 1e6, tiers), flush=True)
    for f in late[:10]:
        print("    drop: frame %s trial %s dropped %s flags %s" % (f["frame"], f["trial_index"], f["dropped"], f["flags"]))
    return dropped


def check_data(name, sim_dir, d, plan, sent, frm, duration, min_rt):
    for f in ("trials.csv", "frames.csv", "events.csv"):
        check(header(os.path.join(sim_dir, f)) == header(os.path.join(d, f)), "%s: %s has other columns than --sim's" % (name, f))
    rows = read_csv(os.path.join(d, "trials.csv"))
    events = read_csv(os.path.join(d, "events.csv"))
    by_trial = {s["trial"]: s for s in sent}
    resp = {e["trial_index"]: e for e in events if e["kind"] == "response"}
    ok = 0
    for row in rows:
        i = int(row["trial_index"])
        s = by_trial.get(i)
        if s is None:
            check(row["response"] == "" and row["outcome"] == "timeout", "%s trial %d: no key sent, but response '%s' outcome '%s'" % (name, i, row["response"], row["outcome"]))
            continue
        e = resp.get(str(i))
        if not check(e is not None, "%s trial %d: key %s sent, no response event (rsp_flags %s, n_early %s)" % (name, i, s["key"], row["rsp_flags"], row["n_early"])):
            continue
        t = round(float(e["t_s"]) * 1e9)
        rt = float(row["rt_s"])
        # the kernel's time of the key is inside the write() that sent it
        # (to its 1 us truncation): docs/screen.md, "Linux key tiers by stamp"
        check(s["t0"] - 1000 <= t <= s["t1"] + 1000,
              "%s trial %d: the response's time is %.1f us from the write() [0, %.1f]" % (name, i, (t - s["t0"]) / 1e3, (s["t1"] - s["t0"]) / 1e3))
        check(row["response"] == s["name"], "%s trial %d: response '%s', key sent '%s' (%s)" % (name, i, row["response"], s["key"], s["name"]))
        check(row["rsp_tier"] == "0", "%s trial %d: rsp_tier %s, not 0 (the kernel's time, UNKNOWN)" % (name, i, row["rsp_tier"]))
        check(min_rt <= rt and (duration == 0 or rt < duration), "%s trial %d: rt %.3f outside the window" % (name, i, rt))
        check(row["correct"] in ("1", "true", "True"), "%s trial %d: the key sent was the answer, correct is '%s'" % (name, i, row["correct"]))
        ok += 1
    print("  %s: %d rows, %d keys sent, %d responses checked" % (name, len(rows), len(sent), ok), flush=True)
    return rows


def check_identity(name, d, role, port):
    """Player 0.23.0: session.json names the box's port and which device it
    is; a pty by its port: name is not a listed port, so the identity is
    empty. events.csv keeps the box's TEXT records as device_text rows:
    the role, then the port it opened."""
    with open(os.path.join(d, "session.json")) as f:
        row = [r for r in json.load(f)["devices"] if r["role"] == role][0]
    want = {"port": port, "port_key": "", "serial_number": "", "location": "", "pin": ""}
    got = {k: row.get(k) for k in want}
    check(got == want, "%s: session.json's %s row %s, want %s" % (name, role, got, want))
    texts = [(e["text"], e["flags"]) for e in read_csv(os.path.join(d, "events.csv")) if e["kind"] == "device_text" and e["role"] == role]
    check(texts[:2] == [("role " + role, "0"), ("port " + port, "0")], "%s: the %s device_text rows %s" % (name, role, texts[:4]))


def check_onset_offset(name, d, offset_ns):
    """The rig profile's display.onset_offset_s (player 0.20.0) in every
    onset of a real run: session.json names it; each flip record with the
    OS's time of its vblank has onset_s minus the offset on GLX_OML's UST,
    whole microseconds (onset_ns mod 1000 is the offset's); each code at
    a flip has an onset row of its trial as its deadline, and its write
    starts after it (check_bytes()), so the box writes at the light, not
    at the vblank."""
    with open(os.path.join(d, "session.json")) as f:
        sj = json.load(f)
    check(sj.get("display_onset_offset_s") is not None and ns(str(sj["display_onset_offset_s"])) == offset_ns,
          "%s: session.json display_onset_offset_s %s, the profile's %d ns" % (name, sj.get("display_onset_offset_s"), offset_ns))
    if "glx_oml" not in sj.get("screen", "").lower():
        print("  %s: not GLX_OML (%s): the whole-microsecond check is skipped" % (name, sj.get("screen", "")[:60]), flush=True)
    else:
        # ESTIMATED, GRID_UNSTABLE, SKIPPED, CANCELED, ONSET_PLANNED: no UST
        timed = [f for f in read_csv(os.path.join(d, "frames.csv")) if f["onset_s"] and not int(f["flags"]) & 0x1D2]
        bad = [f["frame"] for f in timed if ns(f["onset_s"]) % 1000 != offset_ns % 1000]
        check(len(timed) > 0 and not bad, "%s: %d of %d flip records' onsets are not a whole microsecond plus the offset: frames %s" %
              (name, len(bad), len(timed), bad[:10]))
        print("  %s: %d flip records, each onset_s a whole microsecond + %d ns" % (name, len(timed), offset_ns % 1000), flush=True)
    events = read_csv(os.path.join(d, "events.csv"))
    onsets = {}
    for e in events:
        if e["kind"] == "onset":
            onsets.setdefault(e["trial_index"], set()).add(ns(e["t_s"]))
    flips = [e for e in events if e["kind"] == "out" and int(e["flags"]) & 0x20]
    bad = [e["trial_index"] for e in flips if ns(e["deadline_s"]) not in onsets.get(e["trial_index"], set())]
    check(len(flips) > 0 and not bad, "%s: %d codes at a flip whose deadline is no onset row of their trial: trials %s" % (name, len(bad), bad[:10]))


def case_example(ctx, name, offset_ns=0):
    tag = name if not offset_ns else name + "_offset"
    print("== %s" % tag, flush=True)
    pack, definition = build_pack(ctx, name)
    frm, duration, min_rt = the_response(definition)
    pty = Pty() if name == "oddball" else None
    try:
        needs_rig = definition.get("display", {}).get("units") == "deg" or name == "oddball"
        rig = make_rig(ctx, tag, pty.a if pty else None) if needs_rig else None
        if offset_ns:
            with open(rig) as f:
                prof = json.load(f)
            prof["display"]["onset_offset_s"] = offset_ns / 1e9
            with open(rig, "w", newline="\n") as f:
                json.dump(prof, f, indent=2, sort_keys=True)
                f.write("\n")
        name = tag
        sim_dir, trials, events, frames = plan_from_sim(ctx, name, pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        keys = key_of(definition)
        for tr in plan:
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["key"] = keys[tr["key"]]
        t0 = time.monotonic()
        rc, d, sent, out = run_real(ctx, name, pack, plan, rig, extra=ctx.odd_extra if name.startswith("oddball") else [])
        took = time.monotonic() - t0
        print("  %s: exit %s after %.1f s; %s" % (name, rc, took, out.strip().replace("\n", " | ")), flush=True)
        if not check(rc == 0, "%s: exit %s" % (name, rc)):
            return
        frame_report(name, d)
        rows = check_data(name, sim_dir, d, plan, sent, frm, duration, min_rt)
        with open(os.path.join(d, "session.json")) as f:
            used = json.load(f).get("rig_profile", "missing")
        check(used == rig, "%s: session.json rig_profile %s, the run's %s" % (name, used, rig))
        if name.startswith("oddball"):
            with open(os.path.join(d, "session.json")) as f:
                sj = json.load(f)
            resp = [r for r in sj["devices"] if r["role"] == "resp"][0]
            check(sj.get("allow_below_tier") == "resp" and resp.get("below_tier") is True and resp.get("tier") == 0 and resp.get("min_tier") == 2,
                  "oddball: session.json says the keyboard ran below its min_tier: %s" % resp)
        if pty:
            check_bytes(name, d, pty, rows)
            check_onset_offset(name, d, offset_ns)
            check_identity(name, d, "trig", pty.a)
    finally:
        if pty:
            pty.close()


def ns(text):
    """A seconds column to integer nanoseconds, exactly (9 decimals)."""
    return int((decimal.Decimal(text) * 1000000000).to_integral_value())


def odd_code(row):
    """The oddball's response code for a row; None when its template sends
    none (rule2's template) or nothing was pressed."""
    if not row["response"] or row["trial_type"] != "oddball":
        return None
    return 101 if row["response"] == "left" else 102


def check_bytes(name, d, pty, rows, resp_code=odd_code):
    """The TriggerBox's bytes: a 0 after it opens, each code and the 0 that
    ends its pulse, and 0xFF at its close (ysp/box.h). Each row's counts
    are its out rows': `trig_n` their number, `trig_failed` the failed ones
    (flag 0x8), `trig_lag_max_s` exactly their largest write start minus
    deadline."""
    pty.close()
    data = bytes(pty.data)
    events = read_csv(os.path.join(d, "events.csv"))
    outs = [e for e in events if e["kind"] == "out"]
    codes = [int(e["code"]) for e in outs]
    want = bytearray([0])
    for c in codes:
        want += bytes([c, 0])
    want += b"\xff"
    check(data == bytes(want), "%s: the pty got %d bytes %s, events.csv's codes give %d %s" % (name, len(data), data[:24].hex(), len(want), bytes(want[:24]).hex()))
    per = {}
    for e in outs:
        per.setdefault(e["trial_index"], []).append(e)
    for row in rows:
        ti = row["trial_index"]
        got = per.get(ti, [])
        rc = resp_code(row)
        want_t = [int(row["code"])] + ([rc] if rc is not None else [])
        check(sorted(int(e["code"]) for e in got) == sorted(want_t), "%s trial %s: codes %s, the definition gives %s" % (name, ti, [int(e["code"]) for e in got], want_t))
        failed = sum(1 for e in got if int(e["flags"]) & 0x8)
        check(row["trig_n"] == str(len(got)) and row["trig_failed"] == str(failed),
              "%s trial %s: trig_n %s trig_failed %s, events.csv has %d codes, %d failed" % (name, ti, row["trig_n"], row["trig_failed"], len(got), failed))
        # a code's deadline: the flip's vblank, or for the frame loop's code
        # the press (the response's time); its write starts after it, within
        # a frame and a little
        resp_t = [ns(e["t_s"]) for e in events if e["kind"] == "response" and e["trial_index"] == ti]
        for e in got:
            lag_e = ns(e["t_s"]) - ns(e["deadline_s"])
            check(0 <= lag_e < 100000000, "%s trial %s: code %s written %.6f s after its deadline" % (name, ti, e["code"], lag_e / 1e9))
            if not int(e["flags"]) & 0x220:
                check(resp_t and ns(e["deadline_s"]) == resp_t[0], "%s trial %s: the frame loop's code's deadline %s is not the press %s" %
                      (name, ti, e["deadline_s"], resp_t))
        lag = max((ns(e["t_s"]) - ns(e["deadline_s"]) for e in got), default=0)
        check(row["trig_lag_max_s"] != "" and ns(row["trig_lag_max_s"]) == lag,
              "%s trial %s: trig_lag_max_s %s, events.csv's largest lag %.9f" % (name, ti, row["trig_lag_max_s"], lag / 1e9))
    flips = [float(e["t_s"]) - float(e["deadline_s"]) for e in outs if int(e["flags"]) & 0x20]
    if flips:
        flips.sort()
        print("  %s: %d bytes on the pty; %d codes at the flip, write start minus deadline p50 %.1f us, max %.1f us" %
              (name, len(data), len(flips), flips[len(flips) // 2] * 1e6, flips[-1] * 1e6), flush=True)


def oddball_variant(ctx, tag, edit):
    work = os.path.join(ctx.out, tag + "_src")
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "oddball"), work)
    with open(os.path.join(work, "experiment.json")) as f:
        dd = json.load(f)
    edit(dd)
    with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
        json.dump(dd, f)
    pack = os.path.join(ctx.out, tag + ".ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", pack], cwd=work, stdout=subprocess.DEVNULL)
    return pack, dd


def case_noafter(ctx):
    """oddball with no `after`: the trial ends on the frame of the response,
    so the frame loop's code is written in the trial's last frame and its
    device record comes after the trial ended. The row must still count it
    (a review's finding, 2026-11-10)."""
    print("== noafter", flush=True)

    def edit(dd):
        del dd["trials"]["oddball"]["after"]
    pack, dd = oddball_variant(ctx, "noafter", edit)
    frm, duration, min_rt = the_response(dd)
    pty = Pty()
    try:
        rig = make_rig(ctx, "noafter", pty.a)
        sim_dir, trials, events, frames = plan_from_sim(ctx, "noafter", pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        keys = key_of(dd)
        for tr in plan:
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["key"] = keys[tr["key"]]
        rc, d, sent, out = run_real(ctx, "noafter", pack, plan, rig, extra=ctx.odd_extra)
        print("  noafter: exit %s" % rc, flush=True)
        if check(rc == 0, "noafter: exit %s: %s" % (rc, out.strip()[-300:])):
            check_bytes("noafter", d, pty, read_csv(os.path.join(d, "trials.csv")))
    finally:
        pty.close()


def case_box_error(ctx):
    """Player 0.23.0: oddball with its TriggerBox on a pty and an error
    (--max-seconds 4) that ends the session, with no tracker: exit 1, and
    the early end still drains the ring into events.csv and writes
    device_ring_lost (before, only a session with a tracker did)."""
    print("== box_error", flush=True)
    pack, dd = build_pack(ctx, "oddball")
    frm, duration, min_rt = the_response(dd)
    pty = Pty()
    try:
        rig = make_rig(ctx, "box_error", pty.a)
        sim_dir, trials, events, frames = plan_from_sim(ctx, "box_error", pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        keys = key_of(dd)
        for tr in plan:
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["key"] = keys[tr["key"]]
        rc, d, sent, out = run_real(ctx, "box_error", pack, plan, rig, extra=ctx.odd_extra + ["--max-seconds", "4"])
        print("  box_error: exit %s" % rc, flush=True)
        if not check(rc == 1, "box_error: exit %s: %s" % (rc, out.strip()[-300:])):
            return
        with open(os.path.join(d, "session.json")) as f:
            sj = json.load(f)
        check(sj.get("device_ring_lost") == 0, "box_error: session.json device_ring_lost %s" % sj.get("device_ring_lost"))
        # the box's whole texts lost, from the skipped text numbers (the review of d64f4df3)
        end = {r["role"]: r for r in sj.get("devices_end", [])}
        check(end.get("trig", {}).get("texts_lost") == 0, "box_error: session.json devices_end %s" % sj.get("devices_end"))
        check_identity("box_error", d, "trig", pty.a)
    finally:
        pty.close()


def case_dpx_error(ctx):
    """Player 0.23.0: oddball with its response on the fake VPixx role, no
    tracker and no box, and an error (--max-seconds 4) that ends the
    session: exit 1, and the early end still drains the ring into
    events.csv (the fake's press rows and the codes' out rows) and writes
    devices_end and device_ring_lost (before the review of 559aaa51, only
    a session with a box or a tracker did)."""
    print("== dpx_error", flush=True)
    lib = os.path.join(ctx.bin, "player", "player_fake_devices.so")
    if not os.path.exists(lib):
        print("  dpx_error: SKIP, no %s" % lib, flush=True)
        return

    def edit(dd):
        dd["devices"]["trig"].update({"family": ["dpx"], "direction": "both", "buttons": {"1": "left", "2": "right"}})
        dd["devices"]["resp"]["required"] = False
        dd["trials"]["oddball"]["response"]["role"] = "trig"
    pack, dd = oddball_variant(ctx, "dpx_error", edit)
    frm, duration, min_rt = the_response(dd)
    rig = make_rig(ctx, "dpx_error")
    with open(rig) as f:
        prof = json.load(f)
    prof["roles"]["trig"] = {"family": "dpx", "key": "dpx:"}
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
        f.write("\n")
    sim_dir, trials, events, frames = plan_from_sim(ctx, "dpx_error", pack, rig, ctx.trials)
    plan = timing_plan(trials, events, frames, frm, duration)
    for tr in plan:
        tr["_duration"] = duration
    old = {k: os.environ.get(k) for k in ("YSP_DPX_PATH", "YSP_FAKE_PRESS_EVERY_MS")}
    os.environ["YSP_DPX_PATH"] = lib
    os.environ["YSP_FAKE_PRESS_EVERY_MS"] = "700"
    try:
        rc, d, sent, out = run_real(ctx, "dpx_error", pack, plan, rig, extra=ctx.odd_extra + ["--max-seconds", "4"], silent_every=1)
    finally:
        for k, v in old.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
    print("  dpx_error: exit %s" % rc, flush=True)
    if not check(rc == 1, "dpx_error: exit %s: %s" % (rc, out.strip()[-300:])):
        return
    rows = read_csv(os.path.join(d, "trials.csv"))
    ev = read_csv(os.path.join(d, "events.csv"))
    with open(os.path.join(d, "session.json")) as f:
        sj = json.load(f)
    end = {r["role"]: r for r in sj.get("devices_end", [])}
    presses = [e for e in ev if e["kind"] == "box" and e["role"] == "trig"]
    outs = [e for e in ev if e["kind"] == "out" and e["role"] == "trig"]
    check(sj.get("device_ring_lost") == 0, "dpx_error: session.json device_ring_lost %s" % sj.get("device_ring_lost"))
    check("trig" in end, "dpx_error: session.json devices_end %s" % sj.get("devices_end"))
    check(presses and len(outs) >= len(rows), "dpx_error: %d press rows, %d out rows, %d trials" % (len(presses), len(outs), len(rows)))
    print("  dpx_error: %d trials, %d press rows, %d out rows" % (len(rows), len(presses), len(outs)), flush=True)


def case_lost(ctx):
    """The oddball with one code at a flip never written (--test-lose-code),
    as a canceled trigger, chosen so that the next trial's code is the same:
    that trial counts it failed, and every later record still goes to its
    own trial."""
    print("== lost", flush=True)
    pack, dd = build_pack(ctx, "oddball")
    frm, duration, min_rt = the_response(dd)
    pty = Pty()
    try:
        rig = make_rig(ctx, "lost", pty.a)
        sim_dir, trials, events, frames = plan_from_sim(ctx, "oddball", pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        keys = key_of(dd)
        for tr in plan:
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["key"] = keys[tr["key"]]
        # lose a code whose next trial has the same code: its record must not
        # be taken for the lost one's (a flip's record answers the last fire
        # of its code that is not after its deadline)
        lose = next((k for k in range(1, len(trials) - 1) if trials[k]["code"] == trials[k + 1]["code"]), 2)
        rc, d, sent, out = run_real(ctx, "lost", pack, plan, rig, extra=ctx.odd_extra + ["--test-lose-code", str(lose + 1)])
        print("  lost: exit %s" % rc, flush=True)
        if not check(rc == 0, "lost: exit %s: %s" % (rc, out.strip()[-300:])):
            return
        rows = read_csv(os.path.join(d, "trials.csv"))
        events = read_csv(os.path.join(d, "events.csv"))
        lost = rows[lose]
        flips = [e for e in events if e["kind"] == "out" and int(e["flags"]) & 0x20]
        check(not any(e["trial_index"] == str(lose) for e in flips), "lost: trial %d has a code at the flip in events.csv" % lose)
        check(lost["trig_failed"] == "1", "lost: trial %d trig_failed %s, not 1" % (lose, lost["trig_failed"]))
        check(sorted(int(e["trial_index"]) for e in flips) == [k for k in range(len(rows)) if k != lose],
              "lost: one code at the flip in every other trial: %s" % [e["trial_index"] for e in flips])
        for e in flips:
            check(int(e["code"]) == int(rows[int(e["trial_index"])]["code"]), "lost: a code at the flip in trial %s is %s, its row's %s" %
                  (e["trial_index"], e["code"], rows[int(e["trial_index"])]["code"]))
        for row in rows:
            if row["trial_index"] != str(lose):
                check(row["trig_failed"] == "0", "lost: trial %s trig_failed %s" % (row["trial_index"], row["trig_failed"]))
        print("  lost: %d codes at the flip for %d trials" % (len(flips), len(rows)), flush=True)
    finally:
        pty.close()


def line_edit(dd):
    dd["devices"]["resp"]["family"] = ["line", "keyboard"]


def case_rule2(ctx):
    """A LINE board's rule and a template on the same role with no response
    trigger, whose trials come first: none of its presses may send a code
    (a review's finding, 2026-11-10)."""
    print("== rule2", flush=True)

    def edit(dd):
        line_edit(dd)
        t = json.loads(json.dumps(dd["trials"]["oddball"]))
        del t["response"]["trigger"]
        dd["trials"]["notrig"] = t
        first = json.loads(json.dumps(dd["timeline"][0]))
        first["name"] = "first"
        first["trial"] = "notrig"
        dd["timeline"] = [first, dd["timeline"][0]]
    pack, dd = oddball_variant(ctx, "rule2", edit)
    frm, duration, min_rt = the_response(dd)
    trig, board = Pty(), LineBoard()
    try:
        rig = make_rig(ctx, "rule2", trig.a, board.a)
        sim_dir, trials, events, frames = plan_from_sim(ctx, "rule2", pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        buttons = {v: int(k) for k, v in dd["devices"]["resp"]["buttons"].items()}
        for tr in plan:
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["button"] = buttons[tr["key"]]
        rc, d, sent, out = run_real(ctx, "rule2", pack, plan, rig, board=board, extra=ctx.line_extra)
        print("  rule2: exit %s" % rc, flush=True)
        if check(rc == 0, "rule2: exit %s: %s" % (rc, out.strip()[-300:])):
            rows = read_csv(os.path.join(d, "trials.csv"))
            check(any(r["trial_type"] == "notrig" and r["response"] for r in rows), "rule2: no pressed trial of the template with no trigger")
            check_bytes("rule2", d, trig, rows)
    finally:
        trig.close()
        board.close()


def case_lateread(ctx):
    """A LINE board's press read after the window ended, stamped before the
    press that ended it: the final result takes the earlier stamp, so the
    row's response is not what `after` was built from, and rsp_flags says
    so (0x8000, the player's PL_RSP_AFTER_LIVE)."""
    print("== lateread", flush=True)
    pack, dd = oddball_variant(ctx, "lateread", line_edit)
    frm, duration, min_rt = the_response(dd)
    trig, board = Pty(), LineBoard()
    try:
        rig = make_rig(ctx, "lateread", trig.a, board.a)
        sim_dir, trials, events, frames = plan_from_sim(ctx, "lateread", pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        buttons = {v: int(k) for k, v in dd["devices"]["resp"]["buttons"].items()}
        other = {"left": "right", "right": "left"}
        for i, tr in enumerate(plan):
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["button"] = buttons[tr["key"]]
            if i % 2 == 1:
                tr["late_read"] = buttons[other[tr["key"]]]
                tr["late_name"] = other[tr["key"]]
        rc, d, sent, out = run_real(ctx, "lateread", pack, plan, rig, board=board, extra=ctx.line_extra, rt_range=(0.4, 0.5))
        print("  lateread: exit %s" % rc, flush=True)
        if not check(rc == 0, "lateread: exit %s: %s" % (rc, out.strip()[-300:])):
            return
        rows = read_csv(os.path.join(d, "trials.csv"))
        late = {x["trial"]: x for x in sent if x["key"] == "late"}
        n = 0
        for row in rows:
            i = int(row["trial_index"])
            f = int(row["rsp_flags"])
            if i in late:
                n += 1
                check(row["response"] == late[i]["name"] and f & 0x8000,
                      "lateread trial %d: the row's response %s (the earlier stamp's is %s), rsp_flags %#x" % (i, row["response"], late[i]["name"], f))
            elif row["response"]:
                check(not f & 0x8000, "lateread trial %d: flagged with no late press: %#x" % (i, f))
        check(n > 0, "lateread: no trial got a late-read press")
        print("  lateread: %d trials with a late-read press" % n, flush=True)
    finally:
        trig.close()
        board.close()


def case_maxfires(ctx):
    """Two templates on a LINE role with the same codes, one that ends on
    its response and one that keeps the window for 2: the rule's fires a
    trial differ, and ysp/device.h sets them once, so the start is refused
    naming both (review 2, 2026-11-10)."""
    print("== maxfires", flush=True)

    def edit(dd):
        line_edit(dd)
        t = json.loads(json.dumps(dd["trials"]["oddball"]))
        t["response"]["response_ends_trial"] = False
        t["response"]["max_responses"] = 2
        dd["trials"]["multi"] = t
        first = json.loads(json.dumps(dd["timeline"][0]))
        first["name"] = "first"
        first["trial"] = "multi"
        dd["timeline"] = [first, dd["timeline"][0]]
    pack, dd = oddball_variant(ctx, "maxfires", edit)
    trig, board = Pty(), LineBoard()
    try:
        rig = make_rig(ctx, "maxfires", trig.a, board.a)
        out = os.path.join(ctx.out, "maxfires_real")
        shutil.rmtree(out, ignore_errors=True)
        t0 = time.monotonic()
        p = subprocess.Popen([ctx.player, pack, "--out", out, "--field", "participant=1", "--rig", rig, "--max-trials", "1"] + ctx.line_extra,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                             env=dict(os.environ, XDG_CONFIG_HOME=os.path.join(ctx.out, "config")))
        try:
            msg = p.communicate(timeout=60)[0].strip()
        except subprocess.TimeoutExpired:
            p.kill()
            msg = p.communicate()[0].strip()
            restore_display()
        took = time.monotonic() - t0
        print("  maxfires: exit %d in %.2f s: %s" % (p.returncode, took, msg[:300]), flush=True)
        check(p.returncode == 1 and "'multi'" in msg and "'oddball'" in msg and "fire" in msg and not os.path.exists(out),
              "maxfires: two rules with other fires a trial on one role: exit %d" % p.returncode)
    finally:
        trig.close()
        board.close()
    # a definition check: it runs before any device or the screen opens, so
    # the refusal is quick and the trigger box hears nothing (no 0 at open,
    # no 0xFF at close)
    check(took < 1.0 and not trig.data,
          "maxfires: refused before the devices and the screen: %.2f s, trigger bytes %s" % (took, bytes(trig.data).hex()))


def case_fewer(ctx):
    """Two templates on a LINE role whose rules differ in their choices:
    refused at the start, naming both (a review's finding, 2026-11-10)."""
    print("== fewer", flush=True)

    def edit(dd):
        line_edit(dd)
        t = json.loads(json.dumps(dd["trials"]["oddball"]))
        t["response"]["choices"] = ["left"]
        t["response"]["trigger"]["code"] = {"by": "$response", "map": {"left": 101}}
        del t["response"]["key_answer"]
        dd["trials"]["one"] = t
        first = json.loads(json.dumps(dd["timeline"][0]))
        first["name"] = "first"
        first["trial"] = "one"
        dd["timeline"] = [first, dd["timeline"][0]]
    pack, dd = oddball_variant(ctx, "fewer", edit)
    trig, board = Pty(), LineBoard()
    try:
        rig = make_rig(ctx, "fewer", trig.a, board.a)
        out = os.path.join(ctx.out, "fewer_real")
        shutil.rmtree(out, ignore_errors=True)
        # a player that starts runs one silent trial (about 3 s) and ends
        t0 = time.monotonic()
        p = subprocess.Popen([ctx.player, pack, "--out", out, "--field", "participant=1", "--rig", rig, "--max-trials", "1"] + ctx.line_extra,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        try:
            msg = p.communicate(timeout=60)[0].strip()
        except subprocess.TimeoutExpired:
            p.kill()
            msg = p.communicate()[0].strip()
            restore_display()
        took = time.monotonic() - t0
        print("  fewer: exit %d in %.2f s: %s" % (p.returncode, took, msg[:300]), flush=True)
        check(p.returncode == 1 and "'one'" in msg and "'oddball'" in msg and not os.path.exists(out),
              "fewer: two rules with other choices on one role: exit %d" % p.returncode)
    finally:
        trig.close()
        board.close()
    # a definition check: it runs before any device or the screen opens, so
    # the refusal is quick and the trigger box hears nothing (no 0 at open,
    # no 0xFF at close)
    check(took < 1.0 and not trig.data,
          "fewer: refused before the devices and the screen: %.2f s, trigger bytes %s" % (took, bytes(trig.data).hex()))


def case_rule(ctx):
    """oddball with its response role on a LINE board: the response's code
    goes out from the board's reader thread (a ydev_rule, 2.6), and the
    board's presses come over the screen's input bridge."""
    print("== rule", flush=True)
    work = os.path.join(ctx.out, "rule_src")
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "oddball"), work)
    with open(os.path.join(work, "experiment.json")) as f:
        dd = json.load(f)
    dd["devices"]["resp"]["family"] = ["line", "keyboard"]
    with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
        json.dump(dd, f)
    pack = os.path.join(ctx.out, "rule.ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", pack], cwd=work, stdout=subprocess.DEVNULL)
    frm, duration, min_rt = the_response(dd)
    trig, board = Pty(), LineBoard()
    try:
        rig = make_rig(ctx, "rule", trig.a, board.a)
        sim_dir, trials, events, frames = plan_from_sim(ctx, "rule", pack, rig, ctx.trials)
        plan = timing_plan(trials, events, frames, frm, duration)
        buttons = {v: int(k) for k, v in dd["devices"]["resp"]["buttons"].items()}
        for tr in plan:
            tr["_duration"] = duration
            tr["name"] = tr["key"]
            tr["button"] = buttons[tr["key"]]
        rc, d, sent, out = run_real(ctx, "rule", pack, plan, rig, board=board, extra=ctx.line_extra)
        print("  rule: exit %s; %s" % (rc, out.strip().replace("\n", " | ")[:4000]), flush=True)
        if not check(rc == 0, "rule: exit %s" % rc):
            return
        frame_report("rule", d)
        with open(os.path.join(d, "session.json")) as f:
            resp = [r for r in json.load(f)["devices"] if r["role"] == "resp"][0]
        check(resp.get("tier") == 1 and "below_tier" not in resp, "rule: the LINE board with a checked bounds file is tier 1: %s" % resp)
        check_identity("rule", d, "resp", board.a)
        check_identity("rule", d, "trig", trig.a)
        rows = read_csv(os.path.join(d, "trials.csv"))
        evs = read_csv(os.path.join(d, "events.csv"))
        resp = {e["trial_index"]: e for e in evs if e["kind"] == "response"}
        rule_outs = {e["trial_index"]: e for e in evs if e["kind"] == "out" and int(e["flags"]) & 0x200}
        by_trial = {x["trial"]: x for x in sent}
        lags = []
        for row in rows:
            i = int(row["trial_index"])
            x = by_trial.get(i)
            if x is None:
                check(row["response"] == "", "rule trial %d: no press, response '%s'" % (i, row["response"]))
                continue
            e = resp.get(str(i))
            if not check(e is not None, "rule trial %d: no response event" % i):
                continue
            t = round(float(e["t_s"]) * 1e9)
            # the board's time through the device clock fit: within its
            # bracket (1.3 ms for LINE, ysp/device.h TIME)
            check(abs(t - x["t0"]) < 1500000, "rule trial %d: the response is %.1f us from the board's press" % (i, (t - x["t0"]) / 1e3))
            check(row["response"] == x["name"], "rule trial %d: response '%s', button %s" % (i, row["response"], x["name"]))
            check(int(row["rsp_flags"]) & 0x400 == 0, "rule trial %d: SENT_MISMATCH (rsp_flags %s)" % (i, row["rsp_flags"]))
            o = rule_outs.get(str(i))
            if check(o is not None, "rule trial %d: no code from the rule" % i):
                check(int(o["code"]) == (101 if x["name"] == "left" else 102), "rule trial %d: code %s" % (i, o["code"]))
                lags.append(float(o["t_s"]) - float(o["deadline_s"]))
        check_bytes("rule", d, trig, rows)
        if lags:
            lags.sort()
            print("  rule: %d codes from the rule, write start minus the press p50 %.1f us, max %.1f us" %
                  (len(lags), lags[len(lags) // 2] * 1e6, lags[-1] * 1e6), flush=True)
    finally:
        trig.close()
        board.close()


def check_edf(name, d, dev, end, out):
    """The EyeLink role's file (0.18.0): opened under its Y name, copied to
    eye.edf with no .part left, its bytes and SHA-256 in devices_end. The
    fake's file is 4096 bytes of (i * 7) & 255."""
    want = hashlib.sha256(bytes((i * 7) & 255 for i in range(4096))).hexdigest()
    host = dev.get("eye", {}).get("edf_host_file", "")
    check(len(host) == 12 and host.startswith("Y") and host.endswith(".EDF") and host[1:8].isalnum() and host[1:8].upper() == host[1:8],
          "%s: session.json devices eye edf_host_file %r" % (name, host))
    path = os.path.join(d, "eye.edf")
    got = hashlib.sha256(open(path, "rb").read()).hexdigest() if os.path.exists(path) else None
    check(got == want, "%s: eye.edf's SHA-256 %s, want the fake's %s" % (name, got, want))
    check(not os.path.exists(path + ".part"), "%s: eye.edf.part left" % name)
    edf = end.get("eye", {}).get("edf", {})
    check(edf == {"host_file": host, "complete": True, "file": "eye.edf", "bytes": 4096, "sha256": want},
          "%s: session.json devices_end eye edf %s" % (name, edf))
    check(("copying the tracker's file %s" % host) in out, "%s: no line about the copy in the output" % name)


def check_eye_log(name, d, end):
    """The tracker's log (player 0.20.0): ysp/eye.h's records as rows. The
    connect's SAVE and CONNECT records with their texts, the close's
    RESTORE (after the file's copy), the file's operations, the state and
    record changes; CLOCKS once a second in streams/eye_clocks.csv;
    commands_failed and eyelink_mode in devices_end; every eye_text row
    whole and texts_lost 0 (player 0.24.0)."""
    ev = [e for e in read_csv(os.path.join(d, "events.csv")) if e["kind"].startswith("eye_") and e["role"] == "eye"]
    # each command row and the text rows of the role up to its next row;
    # the replies are the fake's (eyelink_last_message(), eyelink_read_reply())
    cmds, last = [], None
    for e in ev:
        if e["kind"] == "eye_command":
            cmds.append([e["text"], int(e["code"]), []])
        elif e["kind"] == "eye_text" and last == "eye_command":
            cmds[-1][2].append(e["text"])
            continue
        last = e["kind"]
    want = [["save", 0, ["read sample_rate", "reply 1000"]],
            ["save", -5, ["read no_such_variable", "reply Unknown Variable Name"]],
            ["connect", -5, ["cmd bad_setting = 1", "reply error: bad_setting = 1"]],
            ["connect", 0, ["cmd sample_rate = 1000", "reply ok sample_rate = 1000"]],
            ["restore", 0, ["cmd sample_rate = 1000", "reply ok sample_rate = 1000"]]]
    got = cmds
    check(got == want, "%s: the eye_command rows and their texts %s, want %s" % (name, got, want))
    files = [(e["text"], int(e["code"])) for e in ev if e["kind"] == "eye_file"]
    check(files == [("open", 0), ("close", 0), ("receive", 4096)] or files[:3] == [("open", 0), ("close", 0), ("receive", 0)],
          "%s: eye_file rows %s" % (name, files))
    recs = [e["text"] for e in ev if e["kind"] == "eye_record"]
    states = [e["text"] for e in ev if e["kind"] == "eye_state"]
    check("on" in recs and recs[-1] == "off" and "running" in states and states[-1] == "closed",
          "%s: eye_record %s, eye_state %s" % (name, recs, states))
    cl = read_csv(os.path.join(d, "streams", "eye_clocks.csv"))
    st = read_csv(os.path.join(d, "streams", "eye.csv"))
    span = float(st[-1]["t_s"]) - float(st[0]["t_s"]) if len(st) > 1 else 0.0
    check(len(cl) >= int(span) - 1 and all(r["bracket_pairs"] != "" for r in cl),
          "%s: streams/eye_clocks.csv has %d rows over %.1f s of samples" % (name, len(cl), span))
    # player 0.24.0: ysp/eye.h 0.11.0's numbered texts, all whole, none
    # lost. flags 4 with texts_lost 0 is a number that came late from a
    # second writer (docs/player.md, "Text numbers"): the fake EyeLink's
    # texts come from one thread at a time, but the check does not rely on it
    bad = [(t["text"], t["flags"]) for t in ev if t["kind"] == "eye_text" and t["flags"] not in ("", "0", "4")]
    check(not bad, "%s: eye_text rows with flags: %s" % (name, bad[:5]))
    e = end.get("eye", {})
    check(e.get("texts_lost") == 0, "%s: devices_end eye texts_lost %s" % (name, e.get("texts_lost")))
    check(e.get("commands_failed") == 1 and e.get("eyelink_mode") == 4,
          "%s: devices_end eye commands_failed %s eyelink_mode %s (the fake records in mode 4)" % (name, e.get("commands_failed"), e.get("eyelink_mode")))
    print("  %s: %d eye_ rows (%d commands), %d CLOCKS rows over %.1f s, commands_failed %s" %
          (name, len(ev), len(cmds), len(cl), span, e.get("commands_failed")), flush=True)


def case_devices(ctx, abort_after=None, alloc=False, fail_s=None):
    """oddball with its trigger role on a VPixx device and an EyeLink role
    that gets the same codes as marks, both the fakes of tests/adapt in one
    library (player_fake_devices, YSP_DPX_PATH and YSP_EYELINK_PATH). Every
    trial has its DOUT code at the flip and its mark, none failed; the
    tracker records the whole session into streams/eye.csv; the fake's
    RESPONSEPixx presses and the tracker's events are rows of events.csv
    with the role's device index; the tracker's file is in the data set.
    With abort_after (devices_abort): Shift+Esc in that trial, exit 3, and
    the file is still copied. With alloc (alloc_devices): the real run
    through player_alloc_test, so the tracker's log rows (player 0.20.0)
    are written with no heap call on the frame thread. With fail_s
    (devices_error, player 0.21.0): an error ends the session after fail_s
    seconds (--max-seconds), exit 1, and the early end still writes
    devices_end, then closes the tracker before the data set: the
    tracker's file copied, and its log complete to the RESTORE rows and the
    closed state."""
    name = "alloc_devices" if alloc else "devices_error" if fail_s else "devices" if abort_after is None else "devices_abort"
    print("== %s" % name, flush=True)
    lib = os.path.join(ctx.bin, "player", "player_fake_devices.so")
    if not os.path.exists(lib):
        print("  %s: SKIP, no %s" % (name, lib), flush=True)
        return

    def edit(dd):
        dd["devices"]["trig"]["family"] = ["dpx"]
        dd["devices"]["eye"] = {"direction": "both", "family": ["eyelink"], "required": True}
        ev = dd["trials"]["oddball"]["events"]
        k = next(i for i, e in enumerate(ev) if e.get("role") == "trig")
        ev.insert(k + 1, {"trigger": "$code", "role": "eye"})
    pack, dd = oddball_variant(ctx, name, edit)
    frm, duration, min_rt = the_response(dd)
    rig = make_rig(ctx, name)
    with open(rig) as f:
        prof = json.load(f)
    prof["roles"]["trig"] = {"family": "dpx", "key": "dpx:"}
    # connect commands and a restore list (player 0.20.0's tracker log): the
    # fake refuses a command that starts with "bad" and does not know
    # no_such_variable
    prof["roles"]["eye"] = {"family": "eyelink", "key": "eyelink:100.1.1.1",
                            "options": {"commands": ["bad_setting = 1", "sample_rate = 1000"],
                                        "restore": ["sample_rate", "no_such_variable"]}}
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
        f.write("\n")
    sim_dir, trials, events, frames = plan_from_sim(ctx, name, pack, rig, ctx.trials)
    check(os.path.exists(os.path.join(sim_dir, "streams", "eye.csv")), "devices: --sim has no streams/eye.csv")
    check(os.path.exists(os.path.join(sim_dir, "streams", "eye_clocks.csv")), "devices: --sim has no streams/eye_clocks.csv")
    plan = timing_plan(trials, events, frames, frm, duration)
    keys = key_of(dd)
    for tr in plan:
        tr["_duration"] = duration
        tr["name"] = tr["key"]
        tr["key"] = keys[tr["key"]]
    old = {k: os.environ.get(k) for k in ("YSP_DPX_PATH", "YSP_EYELINK_PATH")}
    os.environ["YSP_DPX_PATH"] = lib
    os.environ["YSP_EYELINK_PATH"] = lib
    try:
        t0 = time.monotonic()
        keep = ctx.player
        if alloc:
            ctx.player = os.path.join(ctx.bin, "player", "player_alloc_test")
        try:
            extra = ctx.odd_extra + (["--real"] if alloc else []) + (["--max-seconds", str(fail_s)] if fail_s else [])
            rc, d, sent, out = run_real(ctx, name, pack, plan, rig, extra=extra, abort_after=abort_after)
        finally:
            ctx.player = keep
        took = time.monotonic() - t0
    finally:
        for k, v in old.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
    print("  %s: exit %s after %.1f s; %s" % (name, rc, took, out.strip().replace("\n", " | ")), flush=True)
    if not check(rc == (1 if fail_s else 0 if abort_after is None else 3), "%s: exit %s" % (name, rc)):
        return
    if alloc:
        check("inside pl_frame: 0" in out, "%s: heap calls on the frame thread: %s" % (name, out.strip()[-200:]))
    rows = read_csv(os.path.join(d, "trials.csv"))
    ev = read_csv(os.path.join(d, "events.csv"))
    with open(os.path.join(d, "session.json")) as f:
        sj = json.load(f)
    dev = {r["role"]: r for r in sj["devices"]}
    end = {r["role"]: r for r in sj.get("devices_end", [])}
    check_edf(name, d, dev, end, out)
    check_eye_log(name, d, end)
    if fail_s:
        # the error (the session's budget) after some trials, with the
        # tracker still running when devices_end was written
        e = end.get("eye", {})
        check("budget" in out and 0 < len(rows) < len(plan) and "aborted" not in sj,
              "%s: %d rows of %d; session.json aborted %s; %s" % (name, len(rows), len(plan), sj.get("aborted"), out.strip()[-200:]))
        check(e.get("state") == "running" and sj.get("device_ring_lost") == 0, "%s: devices_end eye %s, device_ring_lost %s" %
              (name, e, sj.get("device_ring_lost")))
        print("  %s: %d trials, then the error; the tracker's file copied and its log closed" % (name, len(rows)), flush=True)
        return
    if abort_after is not None:
        check(sj.get("aborted", {}).get("trials_written") == len(rows) and len(rows) <= abort_after,
              "%s: session.json aborted %s, %d rows" % (name, sj.get("aborted"), len(rows)))
        print("  %s: %d trials, then Shift+Esc; the tracker's file copied" % (name, len(rows)), flush=True)
        return
    check(len(rows) == len(plan), "devices: %d rows, %d trials" % (len(rows), len(plan)))
    for row in rows:
        for role in ("trig", "eye"):
            check(row.get(role + "_failed") == "0" and row.get(role + "_n", "0") != "0",
                  "devices: trial %s %s_n %s %s_failed %s" % (row["trial_index"], role, row.get(role + "_n"), role, row.get(role + "_failed")))
    outs = [e for e in ev if e["kind"] == "out"]
    for role in ("trig", "eye"):
        flips = [e for e in outs if e["role"] == role and int(e["flags"]) & 0x20]
        check(sorted(int(e["trial_index"]) for e in flips) == list(range(len(rows))),
              "devices: %s has %d codes at the flip for %d trials" % (role, len(flips), len(rows)))
        for e in flips:
            check(int(e["code"]) == int(rows[int(e["trial_index"])]["code"]), "devices: %s code %s in trial %s, its row's %s" %
                  (role, e["code"], e["trial_index"], rows[int(e["trial_index"])]["code"]))
    # each VPixx code has the device's time of its edge (PL_OUT_MARKED). The
    # fake's syncs keep their own 120 Hz, not the display's, so an edge is
    # within one fake frame of its flip, not at it
    trig = [e for e in outs if e["role"] == "trig" and int(e["flags"]) & 0x20]
    check(all(int(e["flags"]) & 0x2000 and e["ticks"] for e in trig), "devices: a trig code at the flip without its marker: %s" %
          [(e["trial_index"], e["flags"], e["ticks"]) for e in trig if not (int(e["flags"]) & 0x2000 and e["ticks"])])
    lag = [float(e["t_s"]) - float(e["deadline_s"]) for e in trig]
    check(all(abs(x) < 0.0084 for x in lag), "devices: a marked edge more than a fake frame from its flip: %s" % lag)
    boxes = [e for e in ev if e["kind"] == "box"]
    eyes = [e for e in ev if e["kind"] == "eye"]
    check(len(boxes) >= 2, "devices: %d RESPONSEPixx rows in events.csv" % len(boxes))
    check(len(eyes) >= 1, "devices: %d tracker events in events.csv" % len(eyes))
    st = read_csv(os.path.join(d, "streams", "eye.csv"))
    ts = [float(r["t_s"]) for r in st]
    span = ts[-1] - ts[0] if ts else 0.0
    check(len(st) > 0 and all(b > a for a, b in zip(ts, ts[1:])), "devices: streams/eye.csv: %d rows, times not increasing" % len(st))
    check(span > 0 and len(st) / span > 900, "devices: streams/eye.csv: %d rows over %.1f s" % (len(st), span))
    e = end.get("eye", {})
    check(e.get("dropped") == 0 and e.get("marks_failed") == 0 and e.get("rows") == len(st) and e.get("state") == "running" and e.get("rate_hz") == 1000,
          "devices: session.json devices_end eye %s" % e)
    t = end.get("trig", {})
    check(t.get("outs_failed") == 0 and t.get("outs", 0) >= len(rows), "devices: session.json devices_end trig %s" % t)
    check("eye" in dev and "trig" in dev, "devices: session.json devices %s" % sorted(dev))
    print("  devices: %d trials, %d eye rows over %.1f s (%.0f Hz), %d box rows, %d eye events; DOUT at the flip %s" %
          (len(rows), len(st), span, len(st) / span if span else 0, len(boxes), len(eyes),
           "%.3f to %.3f ms from the flip" % (1e3 * min(lag), 1e3 * max(lag)) if lag else "(none)"), flush=True)


def case_devices_resp(ctx, offset_ns=0):
    """oddball with its response on the VPixx role too (direction both, the
    definition's buttons): the fake's red button (DIN 0, control 1, "left")
    goes down every 0.7 s, so each 1 s window has a press. Each trial's
    response is "left" at the time of a press row of events.csv, and its
    code goes out on the same device.

    rt_s counts from the flip record's onset (`<from>_onset_s`, onset_src
    1), not from the `onset` row of events.csv: that row is the timeline's
    landing, the plan. GLX_OML's onsets are whole microseconds (UST) and
    the plan is the vsync model's, so the two differ by the model's error:
    -0.84 to +1.16 us over 4 runs of 16 trials on the i5-14500 desktop
    (2026-12-17), and the old 1 us check against the landing failed one
    trial in 2 of those runs. Both columns carry exact ns, so the check
    is exact. A second, coarse check does not use the flip record: the
    onset is within half a frame of the planned landing, so a wrong frame
    taken for both columns is caught. The press is the right one: min_rt
    <= rt_s < the window's duration, and no press row in [onset + min_rt,
    the press) of that trial. The fake's period is set to its 700 ms
    default (YSP_FAKE_PRESS_EVERY_MS), so each window holds one press.

    With offset_ns (devices_resp_offset, player 0.20.0): the rig profile's
    display.onset_offset_s. The fake's presses keep their own clock, as a
    participant's do, while every onset moves to the light: each onset is
    the flip's UST plus the offset (its ns mod 1000 are the offset's), and
    rt_s is the press minus that onset, so it is exactly the offset less
    than the press minus the vblank."""
    name = "devices_resp_offset" if offset_ns else "devices_resp"
    print("== %s" % name, flush=True)
    lib = os.path.join(ctx.bin, "player", "player_fake_devices.so")
    if not os.path.exists(lib):
        print("  %s: SKIP, no %s" % (name, lib), flush=True)
        return

    def edit(dd):
        dd["devices"]["trig"].update({"family": ["dpx"], "direction": "both", "buttons": {"1": "left", "2": "right"}})
        dd["devices"]["resp"]["required"] = False
        dd["trials"]["oddball"]["response"]["role"] = "trig"
    pack, dd = oddball_variant(ctx, name, edit)
    frm, duration, min_rt = the_response(dd)
    rig = make_rig(ctx, name)
    with open(rig) as f:
        prof = json.load(f)
    prof["roles"]["trig"] = {"family": "dpx", "key": "dpx:"}
    if offset_ns:
        prof["display"]["onset_offset_s"] = offset_ns / 1e9
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
        f.write("\n")
    sim_dir, trials, events, frames = plan_from_sim(ctx, name, pack, rig, ctx.trials)
    plan = timing_plan(trials, events, frames, frm, duration)
    for tr in plan:
        tr["_duration"] = duration
    old = {k: os.environ.get(k) for k in ("YSP_DPX_PATH", "YSP_FAKE_PRESS_EVERY_MS")}
    os.environ["YSP_DPX_PATH"] = lib
    os.environ["YSP_FAKE_PRESS_EVERY_MS"] = "700"
    try:
        # silent_every 1: no key from the participant, the fake presses
        rc, d, sent, out = run_real(ctx, name, pack, plan, rig, extra=ctx.odd_extra, silent_every=1)
    finally:
        for k, v in old.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v
    print("  %s: exit %s; %s" % (name, rc, out.strip().replace("\n", " | ")[-200:]), flush=True)
    if not check(rc == 0, "%s: exit %s" % (name, rc)):
        return
    rows = read_csv(os.path.join(d, "trials.csv"))
    ev = read_csv(os.path.join(d, "events.csv"))
    presses = [ns(e["t_s"]) for e in ev if e["kind"] == "box" and e["role"] == "trig" and e["type"] == "1" and e["control"] == "1"]
    resp = {e["trial_index"]: e for e in ev if e["kind"] == "response"}
    # the planned landing, independent of the flip record: a wrong frame
    # taken for both rt_s and <from>_onset_s is a whole frame off it
    landing = {e["trial_index"]: ns(e["t_s"]) for e in ev if e["kind"] == "onset" and e["stimulus"] == frm}
    fr = [ns(f["onset_s"]) for f in read_csv(os.path.join(d, "frames.csv")) if f["onset_s"]]
    gaps = sorted(b - a for a, b in zip(fr, fr[1:]) if b > a)
    period = gaps[len(gaps) // 2] if gaps else 16666667
    check(len(rows) == len(plan), "devices_resp: %d rows, %d trials" % (len(rows), len(plan)))
    exact = 0
    off = []
    min_ns = int(round(min_rt * 1e9))
    dur_ns = int(round(duration * 1e9))
    for row in rows:
        ti = row["trial_index"]
        if not check(row["response"] == "left", "devices_resp: trial %s response %r" % (ti, row["response"])):
            continue
        t = ns(resp[ti]["t_s"]) if ti in resp else None
        check(t is not None and t in presses, "devices_resp: trial %s's response at %s is no press row" % (ti, t))
        on = row.get(frm + "_onset_s", "")
        check(on != "" and row["onset_src"] == "1", "devices_resp: trial %s: %s_onset_s %r, onset_src %r (1: the flip record)" %
              (ti, frm, on, row["onset_src"]))
        if t is not None and on != "":
            exact += (t - ns(on)) == ns(row["rt_s"])
            rt = ns(row["rt_s"])
            check(min_ns <= rt and (dur_ns <= 0 or rt < dur_ns),
                  "devices_resp: trial %s rt_s %s outside [%s, %s) s" % (ti, row["rt_s"], min_rt, duration))
            first = ns(on) + min_ns
            early = [p for p in presses if first <= p < t]
            check(not early, "devices_resp: trial %s: a press %s ns before the response, after onset + min_rt" %
                  (ti, [t - p for p in early]))
        if on != "" and ti in landing:
            off.append(ns(on) - landing[ti])
        check(row["trig_failed"] == "0", "devices_resp: trial %s trig_failed %s" % (ti, row["trig_failed"]))
    check(exact == len(rows), "%s: rt_s is the press minus the onset in %d of %d trials" % (name, exact, len(rows)))
    with open(os.path.join(d, "session.json")) as fj:
        sj = json.load(fj)
    check(ns(str(sj.get("display_onset_offset_s"))) == offset_ns, "%s: session.json display_onset_offset_s %s" % (name, sj.get("display_onset_offset_s")))
    if offset_ns:
        # rt_s is the press minus the onset (exact, above); the onset is the
        # UST (whole us) plus the offset, so rt_s is the offset less than the
        # press minus the vblank. Only GLX_OML's onsets show the UST
        if "glx_oml" in sj.get("screen", "").lower():
            ons = [ns(r[frm + "_onset_s"]) for r in rows if r.get(frm + "_onset_s")]
            check(len(ons) == len(rows) and all(o % 1000 == offset_ns % 1000 for o in ons),
                  "%s: onsets not the UST plus the offset: %s" % (name, [o % 1000 for o in ons]))
        else:
            print("  %s: SKIP the onsets' check: not GLX_OML (%s)" % (name, sj.get("screen", "")[:80]), flush=True)
    check(len(off) == len(rows) and all(2 * abs(x) < period for x in off),
          "devices_resp: %s_onset_s minus the planned landing, ns, not all under half a frame (%d ns): %s" % (frm, period, off))
    codes = [e for e in ev if e["kind"] == "out" and e["role"] == "trig" and not int(e["flags"]) & 0x20]
    check(sorted(int(e["code"]) for e in codes) == [101] * len(rows), "devices_resp: response codes %s" % [e["code"] for e in codes])
    rts = [float(r["rt_s"]) for r in rows if r["rt_s"]]
    print("  devices_resp: %d trials answered by the fake's button, %d press rows; rt_s %.3f to %.3f s, window [%g, %g) s" %
          (len(rows), len(presses), min(rts or [0]), max(rts or [0]), min_rt, duration), flush=True)


def case_devices_badopen(ctx, runs=5):
    """devices' definition and rig with vblank_mode=0, so the screen's open
    fails after SDL's video is up (GLX_OML refuses swap interval 0). The
    fake VPixx device opens before the screen, and with its button pressed
    every 4 ms (YSP_FAKE_PRESS_EVERY_MS) its reader pushes into the input
    bridge while the open fails and SDL quits (ysp/screen.h 0.22.0's
    gate). Counted once with a temporary counter in the header: 56 to 71
    pushes got in during each open, and 11 or 12 were refused CLOSED.
    Each run: exit 1 with the screen's message, in under 20 s. The race
    itself is too narrow to show here: 60 runs with screen.h 0.21.0 and
    a press every 1 ms all ended with exit 1. test_screen_glx part 5
    checks the gate's wait itself."""
    name = "devices_badopen"
    print("== %s" % name, flush=True)
    lib = os.path.join(ctx.bin, "player", "player_fake_devices.so")
    if not os.path.exists(lib):
        print("  %s: SKIP, no %s" % (name, lib), flush=True)
        return

    def edit(dd):
        dd["devices"]["trig"].update({"family": ["dpx"], "direction": "both", "buttons": {"1": "left", "2": "right"}})
        dd["devices"]["eye"] = {"direction": "both", "family": ["eyelink"], "required": True}
    pack, dd = oddball_variant(ctx, name, edit)
    rig = make_rig(ctx, name)
    with open(rig) as f:
        prof = json.load(f)
    prof["roles"]["trig"] = {"family": "dpx", "key": "dpx:"}
    prof["roles"]["eye"] = {"family": "eyelink", "key": "eyelink:100.1.1.1"}
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
        f.write("\n")
    cfg = os.path.join(ctx.out, "config")
    os.makedirs(cfg, mode=0o700, exist_ok=True)
    env = dict(os.environ, XDG_CONFIG_HOME=cfg, YSP_DPX_PATH=lib, YSP_EYELINK_PATH=lib, vblank_mode="0", YSP_FAKE_PRESS_EVERY_MS="4")
    took = []
    for i in range(runs):
        d = os.path.join(ctx.out, name + "_real")
        shutil.rmtree(d, ignore_errors=True)
        cmd = [ctx.player, pack, "--out", d, "--seed", "11", "--field", "participant=1", "--rig", rig] + list(ctx.odd_extra)
        if ctx.windowed:
            cmd += ["--windowed"]
        t0 = time.monotonic()
        try:
            r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env, timeout=20)
        except subprocess.TimeoutExpired:
            check(False, "%s: run %d did not end in 20 s" % (name, i))
            return
        took.append(time.monotonic() - t0)
        if not check(r.returncode == 1 and "the screen:" in r.stdout and "swap interval" in r.stdout,
                     "%s: run %d: exit %s; %s" % (name, i, r.returncode, r.stdout.strip().replace("\n", " | ")[-300:])):
            return
    print("  %s: %d runs, each exit 1 with the screen's message, %.2f to %.2f s" % (name, runs, min(took), max(took)), flush=True)


def case_alloc(ctx):
    print("== alloc", flush=True)
    keep = ctx.player
    ctx.player = os.path.join(ctx.bin, "player", "player_alloc_test")
    try:
        for name in ("rdk", "afc2", "stroop", "oddball"):
            pack, definition = build_pack(ctx, name)
            frm, duration, min_rt = the_response(definition)
            pty = Pty() if name == "oddball" else None
            try:
                needs_rig = definition.get("display", {}).get("units") == "deg" or name == "oddball"
                rig = make_rig(ctx, "alloc_" + name, pty.a if pty else None) if needs_rig else None
                ctx.player = keep
                sim_dir, trials, events, frames = plan_from_sim(ctx, name, pack, rig, 12)
                ctx.player = os.path.join(ctx.bin, "player", "player_alloc_test")
                plan = timing_plan(trials, events, frames, frm, duration)
                keys = key_of(definition)
                for tr in plan:
                    tr["_duration"] = duration
                    tr["name"] = tr["key"]
                    tr["key"] = keys[tr["key"]]
                rc, d, sent, out = run_real(ctx, "alloc_" + name, pack, plan, rig, extra=["--real"] + (ctx.odd_extra if name == "oddball" else []))
                print("  %s: exit %s, %d keys; %s" % (name, rc, len(sent), out.strip().splitlines()[-1] if out.strip() else ""), flush=True)
                check(rc == 0 and "inside pl_frame: 0" in out, "%s: heap calls on the frame thread: %s" % (name, out.strip()[-200:]))
            finally:
                if pty:
                    pty.close()
    finally:
        ctx.player = keep


def case_abort(ctx, kind):
    print("== %s" % kind, flush=True)
    name = "afc2"
    pack, definition = build_pack(ctx, name)
    frm, duration, min_rt = the_response(definition)
    rig = make_rig(ctx, kind)
    sim_dir, trials, events, frames = plan_from_sim(ctx, name, pack, rig, 12)
    plan = timing_plan(trials, events, frames, frm, duration)
    for tr in plan:
        tr["_duration"] = duration
        tr["name"] = tr["key"]
    out = output_name()
    before = xrandr_state()
    # a ramp that is not the identity, so that "put back" means something:
    # a fullscreen screen sets the identity (ysp/screen.h, OS GAMMA)
    subprocess.check_call(["xrandr", "--output", out, "--gamma", "0.9:0.9:0.9"])
    changed = xrandr_state()
    try:
        if kind == "abort":
            rc, d, sent, outp = run_real(ctx, kind, pack, plan, rig, abort_after=6)
            want_rc = 3
        else:
            rc, d, sent, outp = run_real(ctx, kind, pack, plan, rig, extra=["--hang-at-trial", "6"], panic_after=6)
            want_rc = 99
        after = xrandr_state()
    finally:
        subprocess.check_call(["xrandr", "--output", out, "--gamma", "1:1:1"])
    print("  %s: exit %s; %s" % (kind, rc, outp.strip().replace("\n", " | ")), flush=True)
    check(rc == want_rc, "%s: exit %s, not %d" % (kind, rc, want_rc))
    check(after == changed, "%s: the display after the run %s, before it %s" % (kind, after, changed))
    rows = read_csv(os.path.join(d, "trials.csv"))
    check([int(r["trial_index"]) for r in rows] == list(range(6)), "%s: rows of trials %s, not 0 to 5" % (kind, [r["trial_index"] for r in rows]))
    for r in rows:
        empty = [k for k in ("time_elapsed_s", "tier_worst", "frames_dropped", "onset_tier", "onset_residual_s", "outcome") if r[k] == ""]
        check(not empty, "%s trial %s: empty %s" % (kind, r["trial_index"], empty))
    with open(os.path.join(d, "session.json")) as f:
        s = json.load(f)
    if kind == "abort":
        check(s.get("closed") is True, "abort: session.json closed %s" % s.get("closed"))
        ab = s.get("aborted", {})
        check(ab.get("reasons") == ["key"] and ab.get("trial_index") == 6 and ab.get("trials_written") == 6, "abort: session.json aborted %s" % ab)
    else:
        check(s.get("closed") is False, "panic: session.json closed %s (the process ended in the panic)" % s.get("closed"))
        check(os.path.exists(os.path.join(d, "panic.json")), "panic: no panic.json")
    print("  %s: before %s; ramp set to %s; after %s" % (kind, before, changed, after), flush=True)


SIG_DEF = {
    "format": "ysp-experiment", "version": 2,
    "display": {"units": "cm"},
    "roles": {"left": {"type": "position2d_relative", "units": "display_cm"},
              "right": {"type": "position2d_relative", "units": "display_cm"}},
    "stimuli": {"dot": {"kind": "shape", "w": 0.5, "h": 0.5}},
    "trials": {"t": {
        "controls": {"lout": {"control": "region", "of": "left", "radius": 2, "outside": True},
                     "rout": {"control": "region", "of": "right", "radius": 2, "outside": True}},
        "states": [{"name": "l", "steps": [{"on": "dot"}], "exits": [{"on": "lout", "to": "r"}]},
                   {"name": "r", "steps": [], "exits": [{"on": "rout", "to": "end"}]}],
        "columns": {"lx": {"hit": "lout.x"}, "ry": {"hit": "rout.y"}}}},
    "timeline": [{"name": "l", "trial": "t", "rules": ["reps 4"]}]}


def sig_pack(ctx):
    """SIG_DEF's pack, and a rig profile whose two signals are bound by
    a click."""
    work = os.path.join(ctx.out, "signals_src")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
        json.dump(SIG_DEF, f)
    with open(os.path.join(work, "pack.json"), "w", newline="\n") as f:
        json.dump({"format": "ysp-pack-source", "version": 1,
                   "experiment": {"entry": "experiment/main.json", "source": "experiment.json", "media_type": "application/vnd.ysp.experiment"},
                   "resources": []}, f)
    pack = os.path.join(ctx.out, "signals.ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", pack], cwd=work, stdout=subprocess.DEVNULL)
    rig = make_rig(ctx, "signals")
    with open(rig) as f:
        prof = json.load(f)
    # 0.0078125 cm a count (trial_bimanual's 0.25 px at 32 px a cm)
    prof["signals"] = {r: {"adapter": "raw_mouse", "units": "display_cm", "per_count": 0.0078125, "device": "click"} for r in ("left", "right")}
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
    return pack, rig


def case_livecap(ctx):
    """A poll with more raw mouse samples than its buffer holds stops the
    session (0.13.2; 0.13.0 dropped the counts and only counted them):
    --test-live-cap 16, two mice bound by click, then 200 reports of the
    left mouse within one frame."""
    print("== livecap", flush=True)
    pack, rig = sig_pack(ctx)
    d = os.path.join(ctx.out, "livecap_real")
    shutil.rmtree(d, ignore_errors=True)
    cmd = [ctx.player, pack, "--out", d, "--seed", "11", "--field", "participant=1", "--rig", rig, "--test-live-cap", "16"]
    cfg = os.path.join(ctx.out, "config")
    os.makedirs(cfg, mode=0o700, exist_ok=True)
    ma, mb = Mouse("ysp-cap-mouse-a"), Mouse("ysp-cap-mouse-b")
    time.sleep(1.5)   # X adds a new device about a second after its node
    lines = []
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, XDG_CONFIG_HOME=cfg))
    th = threading.Thread(target=lambda: [lines.append(l) for l in p.stdout], daemon=True)
    th.start()
    try:
        end = time.monotonic() + 10
        while time.monotonic() < end and not any("signal role 'left'" in l for l in lines):
            time.sleep(0.01)
        time.sleep(0.3)
        if not check(focus_pid() == p.pid, "livecap: the player's window has no focus; no click sent"):
            return
        ma.click()
        time.sleep(0.3)
        mb.click()
        time.sleep(0.5)
        for _ in range(200):
            ma.move(1, 0)
        try:
            p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            pass
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
            restore_display()
        ma.close()
        mb.close()
    th.join(timeout=2)
    out = "".join(lines)
    check(p.returncode not in (0, 3, None) and "more than 16 raw mouse samples in one poll" in out,
          "livecap: a full poll buffer stops the session: exit %s %s" % (p.returncode, out[-600:]))


def case_signals(ctx):
    """G18: two signal roles fed by two uinput mice, each bound by a click
    at the start (a second click of the first mouse is refused); the trials
    run on their counts; the left mouse removed in trial 3, which waits on
    it, and a third one bound by a click then. Then the data: each hit, the
    bindings in order, the lateness seen."""
    print("== signals", flush=True)
    pack, rig = sig_pack(ctx)
    d = os.path.join(ctx.out, "signals_real")
    shutil.rmtree(d, ignore_errors=True)
    cmd = [ctx.player, pack, "--out", d, "--seed", "11", "--field", "participant=1", "--rig", rig, "--measure"]
    if ctx.windowed:
        cmd += ["--windowed"]
    cfg = os.path.join(ctx.out, "config")
    os.makedirs(cfg, mode=0o700, exist_ok=True)
    ma, mb = Mouse("ysp-test-mouse-a"), Mouse("ysp-test-mouse-b")
    mc = None
    time.sleep(1.5)   # X adds a new device about a second after its node
    lines = []
    q = []

    def reader(p):
        for line in p.stdout:
            lines.append(line)
            q.append(line)

    def wait_for(text, timeout=10.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for i, line in enumerate(q):
                if text in line:
                    del q[:i + 1]
                    return True
            time.sleep(0.01)
        return False

    def reach(m, dx, dy):
        # 300 counts (2.34 cm, past the 2 cm region) in 30 reports 2 ms
        # apart, then back in one report
        for _ in range(30):
            m.move(dx, dy)
            time.sleep(0.002)
        time.sleep(0.05)
        m.move(-30 * dx, -30 * dy)

    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, XDG_CONFIG_HOME=cfg))
    th = threading.Thread(target=reader, args=(p,), daemon=True)
    th.start()
    try:
        if not check(wait_for("running") and wait_for("click the mouse for signal role 'left'"), "signals: no prompt: %s" % "".join(lines)[-800:]):
            return
        time.sleep(0.3)
        if not check(focus_pid() == p.pid, "signals: the player's window has no focus; no click sent"):
            return
        ma.click()
        check(wait_for("signal role 'left': mouse"), "signals: the first click binds left: %s" % "".join(lines)[-400:])
        ma.click()
        check(wait_for("refused: that mouse is bound to signal role 'left'"), "signals: the same mouse again is refused: %s" % "".join(lines)[-400:])
        # 3 counts before the last click: the session starts at it, so they
        # are dropped and trial 0's hit is on the grid from 0 (2.03125)
        ma.move(3, 0)
        time.sleep(0.1)
        mb.click()
        check(wait_for("signal role 'right': mouse"), "signals: the second mouse binds right: %s" % "".join(lines)[-400:])
        # 3 scroll reports, one from each mouse and one more: the wheel's
        # own count, not a tablet's (0.13.0 counted them as absolute)
        for m in (ma, mb, mb):
            m.wheel(1)
            time.sleep(0.02)
        for i in range(4):
            time.sleep(0.3)
            if i == 2:
                ma.close()
                check(wait_for("signal role 'left': its mouse"), "signals: the removal is seen, in a trial: %s" % "".join(lines)[-400:])
                check(wait_for("click the mouse for signal role 'left'"), "signals: asked again: %s" % "".join(lines)[-400:])
                mc = Mouse("ysp-test-mouse-c")
                time.sleep(1.5)
                mc.click()
                check(wait_for("signal role 'left': mouse"), "signals: the third mouse binds left: %s" % "".join(lines)[-400:])
                time.sleep(0.3)
            reach(mc if i >= 2 else ma, 10, 0)
            time.sleep(0.1)
            reach(mb, 0, 10)
        try:
            p.wait(timeout=20)
        except subprocess.TimeoutExpired:
            pass
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
            restore_display()
        for m in (ma, mb, mc):
            if m:
                m.close()
    th.join(timeout=2)
    out = "".join(lines)
    if not check(p.returncode == 0, "signals: exit %s: %s" % (p.returncode, out[-800:])):
        return
    rows = read_csv(os.path.join(d, "trials.csv"))
    check(len(rows) == 4 and all(float(r["lx"]) >= 2 and float(r["ry"]) >= 2 for r in rows),
          "signals: 4 trials, each with left's hit past 2 cm in x and right's in y: %s" % [(r.get("lx"), r.get("ry")) for r in rows])
    check(rows and rows[0]["lx"] == "2.03125", "signals: the counts before the last click are not in trial 0's hit: %s" % (rows[0].get("lx") if rows else None))
    with open(os.path.join(d, "session.json")) as f:
        sj = json.load(f)
    b = [(x["role"], x["event"]) for x in sj.get("signal_bindings", [])]
    check(b == [("left", "click"), ("right", "click"), ("left", "removed"), ("left", "click")], "signals: the bindings in order: %s" % b)
    # by name: X gives a removed device's id to the next one (here the
    # third mouse got the first one's 20)
    names = [x["name"] for x in sj.get("signal_bindings", [])]
    check(names == ["ysp-test-mouse-a", "ysp-test-mouse-b", "ysp-test-mouse-a", "ysp-test-mouse-c"], "signals: the mice: %s" % names)
    rm = sj.get("raw_mice", {})
    check(rm.get("refused_clicks") == 1 and rm.get("samples_lost") == 0 and rm.get("inputs_lost") == 0, "signals: raw_mice: %s" % rm)
    check(rm.get("wheel") == 3 and rm.get("absolute") == 0, "signals: 3 scroll reports counted as wheel, none as absolute: %s" % rm)
    for sr in sj.get("signal_roles", []):
        print("  %s: mouse %s, samples %s, late_s %s (%s), late_seen_s %s" % (sr["name"], sr.get("mouse"), sr.get("samples"), sr.get("late_s"),
              sr.get("late_s_from"), sr.get("late_seen_s")), flush=True)
        # 31 reports a trial; the last trial's return may come after the end
        check(sr.get("adapter") == "raw_mouse" and sr.get("samples", 0) >= 4 * 31 - 1, "signals: %s fed: %s" % (sr["name"], sr))


def case_signals_examples(ctx):
    """G18: the version 2 examples (bimanual: two roles bound by click;
    visuomotor: one role, device any) on real mice: each for 15 s with
    the mice on circles at 500 reports a second, then Shift+Esc. The real
    path runs them: exit 3, no guard stop, every role fed."""
    for name, sigs in (("bimanual", {r: {"adapter": "raw_mouse", "units": "display_cm", "per_count": 0.0078125, "device": "click"} for r in ("left", "right")}),
                       ("visuomotor", {"hand": {"adapter": "raw_mouse", "units": "display_px", "per_count": 0.25}})):
        print("== signals_examples %s" % name, flush=True)
        pack, definition = build_pack(ctx, name)
        rig = make_rig(ctx, "sx_" + name)
        with open(rig) as f:
            prof = json.load(f)
        prof["signals"] = sigs
        with open(rig, "w", newline="\n") as f:
            json.dump(prof, f, indent=2, sort_keys=True)
        d = os.path.join(ctx.out, "sx_%s_real" % name)
        shutil.rmtree(d, ignore_errors=True)
        cmd = [ctx.player, pack, "--out", d, "--seed", "11", "--field", "participant=1", "--rig", rig, "--measure"]
        cfg = os.path.join(ctx.out, "config")
        os.makedirs(cfg, mode=0o700, exist_ok=True)
        mice = [Mouse("ysp-sx-%d" % i) for i in range(2)]
        kb = Keyboard()
        time.sleep(1.5)
        lines = []
        p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, XDG_CONFIG_HOME=cfg))
        th = threading.Thread(target=lambda: [lines.append(l) for l in p.stdout], daemon=True)
        th.start()
        try:
            end = time.monotonic() + 10
            while time.monotonic() < end and not any("running" in l for l in lines):
                time.sleep(0.01)
            time.sleep(0.5)
            if not check(focus_pid() == p.pid, "%s: the player's window has no focus" % name):
                continue
            for m in mice[:len(sigs)]:
                m.click()
                time.sleep(0.2)
            stop = time.monotonic() + 15
            k = 0
            while time.monotonic() < stop and p.poll() is None:
                # a circle of radius about 3 cm, once every 2 s, opposite ways
                a = 2 * math.pi * k / 1000.0
                dx, dy = round(4 * math.cos(a)), round(4 * math.sin(a))
                mice[0].move(dx, dy)
                mice[1].move(-dx, dy)
                k += 1
                time.sleep(0.002)
            kb.key("shift", 1)
            kb.key("esc", 1)
            kb.key("esc", 0)
            kb.key("shift", 0)
            try:
                p.wait(timeout=20)
            except subprocess.TimeoutExpired:
                pass
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()
                restore_display()
            for m in mice:
                m.close()
            kb.close()
        th.join(timeout=2)
        out = "".join(lines)
        if not check(p.returncode == 3 and "internal guard" not in out, "%s: exit %s (want 3, Shift+Esc), no guard stop: %s" % (name, p.returncode, out[-600:])):
            continue
        with open(os.path.join(d, "session.json")) as f:
            sj = json.load(f)
        rows = read_csv(os.path.join(d, "trials.csv"))
        frames = read_csv(os.path.join(d, "frames.csv"))
        dropped = sum(1 for r in frames if r.get("dropped") not in ("", "0", None))
        print("  %s: %d trials, %d frames, %d dropped; late_beyond_bound %s" % (name, len(rows), len(frames), dropped, sj.get("late_beyond_bound")), flush=True)
        for sr in sj.get("signal_roles", []):
            print("  %s: mouse %s, samples %s, late_s %s, late_seen_s %s" % (sr["name"], sr.get("mouse"), sr.get("samples"), sr.get("late_s"), sr.get("late_seen_s")),
                  flush=True)
            check(sr.get("samples", 0) > 5000, "%s: role %s fed: %s" % (name, sr["name"], sr))
        check(sj.get("late_beyond_bound", {}).get("after_take") == 0, "%s: no take changed by a late report: %s" % (name, sj.get("late_beyond_bound")))
        # between two trials, frames of no trial: the end's flush waits for
        # input only to the trial's end (with two mice moving, a wait for
        # the newest input took until the hands stopped: 14 s)
        idx = [r.get("trial_index", "") for r in frames]
        inner = [i for i in range(len(idx)) if idx[i] != ""]
        gap = sum(1 for i in range(inner[0], inner[-1]) if idx[i] == "") if inner else 0
        check(gap < 60, "%s: %d frames of no trial between trials (want under 60, a second)" % (name, gap))


def gaze_run(ctx, tag, reps, eye="both", hz=None, lose_cycle=None, extra=None, late_s=None, want_rc=0):
    """tests/player/gaze (signal_spec.md 15.5) on the mouse emulation: the
    pointer cycles 3.6 s at a time: at the center 0.6 s (the 0.3 s
    fixation), on a 200 px circle 2.4 s, at (+200, 0) 0.6 s. A trial ends
    3 s after its fixation, so in the last part. In cycle lose_cycle the
    middle button is held from 1.5 to 1.9 s: the emulation's lost track."""
    pack, definition = build_pack(ctx, "gaze")
    if reps != 4:
        definition["timeline"][0]["rules"] = ["reps %d" % reps]
        work = os.path.join(ctx.out, "gaze_src")
        with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
            json.dump(definition, f)
        subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", pack], cwd=work, stdout=subprocess.DEVNULL)
    rig = make_rig(ctx, "gaze_" + tag)
    with open(rig) as f:
        prof = json.load(f)
    prof["roles"]["tracker"] = {"family": "mouse", "key": "mouse:"}
    prof["signals"] = {"eye": {"adapter": "eye", "role": "tracker", "eye": eye, "units": "display_px"}}
    if late_s is not None:
        prof["signals"]["eye"]["late_s"] = late_s
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
    w, h = prof["view"]["width_px"], round(prof["view"]["width_px"] * 9 / 16)
    d = os.path.join(ctx.out, "gaze_%s_real" % tag)
    shutil.rmtree(d, ignore_errors=True)
    cmd = [ctx.player, pack, "--out", d, "--seed", "11", "--field", "participant=1", "--rig", rig, "--measure"]
    if hz:
        cmd += ["--test-eye-mouse-hz", str(hz)]
    cmd += extra or []
    cfg = os.path.join(ctx.out, "config")
    os.makedirs(cfg, mode=0o700, exist_ok=True)
    ptr = Pointer("ysp-test-pointer", w, h)
    time.sleep(1.5)
    if not check(ptr.calibrate(w, h), "gaze %s: the pointer's map to the screen" % tag):
        ptr.close()
        return None
    print("  pointer: screen = %s" % ["%.4f count + %.2f" % m for m in ptr.map], flush=True)
    lines = []
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, XDG_CONFIG_HOME=cfg))
    th = threading.Thread(target=lambda: [lines.append(l) for l in p.stdout], daemon=True)
    th.start()
    cx, cy = w / 2, h / 2
    try:
        end = time.monotonic() + 10
        while time.monotonic() < end and not any("running" in l for l in lines):
            time.sleep(0.01)
        time.sleep(0.5)
        if not check(focus_pid() == p.pid, "gaze %s: the player's window has no focus" % tag):
            return None
        k = 0
        while p.poll() is None and k < reps + 3:
            t0 = time.monotonic()
            held = False
            while p.poll() is None:
                u = time.monotonic() - t0
                if u >= 3.6:
                    break
                if u < 0.6:
                    ptr.at(cx, cy)
                elif u < 3.0:
                    a = 2 * math.pi * (u - 0.6) / 1.2
                    ptr.at(cx + 200 * math.cos(a), cy + 200 * math.sin(a))
                else:
                    ptr.at(cx + 200, cy)
                lose = k == lose_cycle and 1.5 <= u < 1.9
                if lose != held:
                    ptr.button(BTN_MIDDLE, lose)
                    held = lose
                time.sleep(0.002)
            if held:
                ptr.button(BTN_MIDDLE, False)
            k += 1
        try:
            p.wait(timeout=20)
        except subprocess.TimeoutExpired:
            pass
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
            restore_display()
        ptr.close()
    th.join(timeout=2)
    out = "".join(lines)
    if not check(p.returncode == want_rc, "gaze %s: exit %s (want %d): %s" % (tag, p.returncode, want_rc, out[-800:])):
        return None
    if want_rc != 0:
        return d, None, None, out
    with open(os.path.join(d, "session.json")) as f:
        sj = json.load(f)
    frames = read_csv(os.path.join(d, "frames.csv"))
    dropped = sum(1 for r in frames if r.get("dropped") not in ("", "0", None))
    print("  gaze %s: %d frames, %d dropped; %s" % (tag, len(frames), dropped, " | ".join(l.strip() for l in lines if "frame work" in l or "the input" in l)),
          flush=True)
    return d, sj, read_csv(os.path.join(d, "trials.csv")), out


def case_gaze(ctx):
    """The gaze example on the mouse emulation (1000 Hz, both eyes): each
    trial fixated, ended at the pointer's (+200, 0); the third cycle's lost
    track is a signal_lost hit in one trial only; session.json's gaze role."""
    print("== gaze", flush=True)
    r = gaze_run(ctx, "both", 4, lose_cycle=2)
    if not r:
        return
    d, sj, rows, out = r
    check(len(rows) == 4, "gaze: 4 trials: %d" % len(rows))
    ends = [(float(x["end_x"]), float(x["end_y"])) for x in rows]
    check(all(abs(x - 200) <= 2 and abs(y) <= 2 for x, y in ends), "gaze: each trial ends with the gaze at (+200, 0) from the center: %s" % ends)
    lost = [x["lost_s"] for x in rows]
    hit = [float(v) for v in lost if v != ""]
    check(len(hit) == 1 and 1.1 <= hit[0] <= 1.6, "gaze: one trial lost, about 1.3 s after its free view's onset: %s" % lost)
    fx = [float(x["fix_s"]) for x in rows]
    check(all(v >= 0.3 for v in fx), "gaze: each fixation at least 0.3 s after the point: %s" % fx)
    sr = sj.get("signal_roles", [{}])[0]
    print("  eye: samples %s, track_losses %s, late_s %s (%s), late_seen_s %s; input_bridge %s" %
          (sr.get("samples"), sr.get("track_losses"), sr.get("late_s"), sr.get("late_s_from"), sr.get("late_seen_s"), sj.get("input_bridge")), flush=True)
    check(sr.get("adapter") == "eye" and sr.get("device") == "tracker" and sr.get("eye") == "both" and sr.get("center_px") == [960, 540],
          "gaze: session.json's role: %s" % sr)
    check(sr.get("track_losses", 0) >= 1 and sr.get("samples", 0) > 10000, "gaze: fed, and the lost track counted: %s" % sr)
    # one sample a tracker sample: the two eyes are one mean, not two
    nf = len(read_csv(os.path.join(d, "frames.csv")))
    check(sr.get("samples", 0) <= 1000 * nf / 60 * 1.02, "gaze: at most 1000 samples a second over %d frames: %s" % (nf, sr.get("samples")))
    check(sr.get("late_seen_s", 1) <= sr.get("late_s", 0), "gaze: no sample later than the bound: %s" % sr)
    ib = sj.get("input_bridge", {})
    check(ib.get("overwritten") == 0 and ib.get("lost") == 0, "gaze: the input bridge lost nothing: %s" % ib)
    check(sr.get("one_eye") == 0, "gaze: no sample of one eye: %s" % sr.get("one_eye"))
    # a tracker with no late_s: refused before any device or the window
    rig = make_rig(ctx, "gaze_nolate")
    with open(rig) as f:
        prof = json.load(f)
    prof["roles"]["tracker"] = {"family": "eyelink", "key": "eyelink:100.1.1.1"}
    prof["signals"] = {"eye": {"adapter": "eye", "role": "tracker", "eye": "both", "units": "display_px"}}
    with open(rig, "w", newline="\n") as f:
        json.dump(prof, f, indent=2, sort_keys=True)
    nd = os.path.join(ctx.out, "gaze_nolate_real")
    shutil.rmtree(nd, ignore_errors=True)
    pk, _ = build_pack(ctx, "gaze")
    pr = subprocess.run([ctx.player, pk, "--out", nd, "--windowed", "--field", "participant=1", "--rig", rig], capture_output=True, text=True,
                        timeout=60, env=dict(os.environ, XDG_CONFIG_HOME=os.path.join(ctx.out, "config")))
    msg = pr.stdout + pr.stderr
    check(pr.returncode == 1 and "states no late_s" in msg and "eyelink" in msg and not os.path.exists(nd),
          "gaze: an eyelink tracker with no late_s refused before the devices: exit %d %s" % (pr.returncode, msg[:300]))
    # a tracker's stamps, mapped from its clock, come ms before the push,
    # and a sample's eyes can reach two polls: each sample is still one
    # mean (one_eye 0); samples stamped before the first poll are not fed
    r = gaze_run(ctx, "split", 2, hz=2000, late_s=0.05, extra=["--test-eye-split", "0.01"])
    if r:
        d, sj, rows, out = r
        sr = sj.get("signal_roles", [{}])[0]
        print("  split: samples %s, one_eye %s, before_start %s, late_seen_s %s" %
              (sr.get("samples"), sr.get("one_eye"), sr.get("before_start"), sr.get("late_seen_s")), flush=True)
        check(len(rows) == 2 and all(abs(float(x["end_x"]) - 200) <= 2 and abs(float(x["end_y"])) <= 2 for x in rows),
              "gaze split: 2 trials, each ending at (+200, 0): %s" % [(x.get("end_x"), x.get("end_y")) for x in rows])
        nf = len(read_csv(os.path.join(d, "frames.csv")))
        check(sr.get("one_eye") == 0 and 10000 < sr.get("samples", 0) <= 2000 * nf / 60 * 1.02,
              "gaze split: every sample a mean of two eyes, at most 2000 a second: %s" % sr)
        check(sr.get("before_start", 0) > 0 and sr.get("late_seen_s", 0) >= 0.01,
              "gaze split: samples stamped before the run counted, not fed; lateness the 10 ms: %s" % sr)
    # one 1.5 s frame at 2 kHz binocular: 6,000 events for a store of 4,096
    r = gaze_run(ctx, "stall", 2, hz=2000, extra=["--test-stall", "1.5"], want_rc=1)
    if r:
        check("the input bridge overwrote" in r[3] and "input was lost" in r[3], "gaze stall: the session stops on the bridge's loss: %s" % r[3][-400:])


GAZE_COST = {"gaze_cost2000": (2000, "both"), "gaze_cost50": (50, "both"), "gaze_cost2000l": (2000, "left")}


def case_gaze_cost(ctx, name):
    """The frame work of a gaze role: 2 kHz binocular is 67 events a frame
    at 60 Hz; 50 Hz is 2 a frame; 2 kHz with one eye taken. The same
    pack, pointer path and rig, 12 trials (about 45 s) a run."""
    print("== %s" % name, flush=True)
    hz, eye = GAZE_COST[name]
    r = gaze_run(ctx, name, 12, eye=eye, hz=hz)
    if r:
        sr = r[1].get("signal_roles", [{}])[0]
        print("  %s: samples %s, late_seen_s %s; input_bridge %s" % (name, sr.get("samples"), sr.get("late_seen_s"), r[1].get("input_bridge")), flush=True)


def rig_devices(ctx, run, pack, env):
    """The rig profile's monitor and audio.device (player 0.22.0): the
    display and the sound device the profile names are the ones the run
    uses, session.json says so, and one the machine does not have is
    refused by the profile's field before a data folder exists."""
    def rig_with(tag, edit):
        path = make_rig(ctx, tag)
        with open(path) as f:
            prof = json.load(f)
        edit(prof)
        with open(path, "w", newline="\n") as f:
            json.dump(prof, f, indent=2, sort_keys=True)
            f.write("\n")
        return path

    rig_m = rig_with("monitor_none", lambda p: p.update(monitor={"name": "ysp no such display"}))
    rc, msg, made = run([pack, "--rig", rig_m], "monitor_none")
    msg_none = msg
    print("  monitor not on the machine: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "the rig profile's monitor" in msg and "ysp no such display" in msg and not made,
          "a monitor the machine does not have is refused by name: exit %d, folder made %s" % (rc, made))
    # the display a run without a monitor entry is on (desc.display 0),
    # then the profile names it by name and bounds: each X screen's
    # displays start at 0,0, so bounds alone can name two
    rc, msg, made = run([pack, "--rig", make_rig(ctx, "monitor_probe"), "--max-trials", "1"], "monitor_probe")
    dsp = {}
    if check(rc == 0 and made, "a run with no monitor entry: exit %d %s" % (rc, msg[-300:])):
        with open(os.path.join(ctx.out, "refuse_monitor_probe", "session.json")) as f:
            dsp = json.load(f).get("display", {})
        check(dsp.get("from_rig") is False and len(dsp.get("bounds", [])) == 4 and dsp.get("name"), "session.json names the display: %s" % dsp)
    if dsp.get("name"):
        rig_b = rig_with("monitor_both", lambda p: p.update(monitor={"name": dsp["name"], "bounds": dsp["bounds"]}))
        rc, msg, made = run([pack, "--rig", rig_b, "--max-trials", "1"], "monitor_both")
        print("  monitor '%s' at %s: exit %d" % (dsp["name"], dsp["bounds"], rc), flush=True)
        if check(rc == 0 and made, "a monitor by its name and bounds starts: exit %d %s" % (rc, msg[-300:])):
            with open(os.path.join(ctx.out, "refuse_monitor_both", "session.json")) as f:
                sj = json.load(f)
            got = sj.get("display", {})
            check(got.get("bounds") == dsp["bounds"] and got.get("name") == dsp["name"] and got.get("from_rig") is True,
                  "session.json names the profile's display: %s" % got)
            check(" sdl_display='%s'(" % dsp["name"] in sj.get("screen", ""), "the screen line names the display: %s" % sj.get("screen", "")[:300])

    # a display on another X screen (this desktop: two X screens, one
    # monitor each): refused by name from DISPLAY's screen, before a data
    # folder; with DISPLAY set to the screen the message names, it runs
    # the list in the refusal says each display's X screen (screen.h
    # 0.23.0); a display with another name on DISPLAY's own screen would
    # open from here, so only one on another X screen is taken
    others = re.findall(r"'([^']+)' at -?\d+,-?\d+ \d+x\d+(?: \(primary\))?(?: on (\S+?))?;", msg_none)
    here_x = dsp.get("x_display")
    if sys.platform.startswith("linux"):
        check(not dsp.get("name") or bool(here_x), "session.json display has x_display on X11: %s" % dsp)
        # from the test's own DISPLAY, not the header: X's default screen
        # is the one after the ".", 0 with none
        envd = env.get("DISPLAY") or ""
        want_x = envd + ("" if "." in envd[envd.rfind(":") + 1:] else ".0") if ":" in envd else ""
        if dsp.get("name") and want_x:
            check(here_x == want_x, "session.json x_display %r is DISPLAY's screen %r" % (here_x, want_x))
    pick = [o for o, x in others if o != dsp.get("name") and x and here_x and x != here_x]
    if not pick:
        print("  a monitor on another X screen: SKIP (no display on another X screen: %s)" % others, flush=True)
    for other in pick[:1]:
        rig_o = rig_with("monitor_other", lambda p: p.update(monitor={"name": other}))
        rc, msg, made = run([pack, "--rig", rig_o, "--max-trials", "1"], "monitor_other")
        print("  monitor '%s': exit %d: %s" % (other, rc, msg[:300]), flush=True)
        xd = re.search(r'desc.x_display "([^"]+)"', msg)
        check(rc == 1 and xd is not None and "set DISPLAY" in msg and not made,
              "a monitor on another X screen is refused, naming the X display: exit %d" % rc)
        if xd:
            saved = os.environ.get("DISPLAY")
            env["DISPLAY"] = xd.group(1)
            try:
                rc, msg, made = run([pack, "--rig", rig_o, "--max-trials", "1"], "monitor_other_display")
            finally:
                env["DISPLAY"] = saved
            print("  monitor '%s' with DISPLAY=%s: exit %d" % (other, xd.group(1), rc), flush=True)
            if check(rc == 0 and made, "DISPLAY=%s runs on '%s': exit %d %s" % (xd.group(1), other, rc, msg[-300:])):
                with open(os.path.join(ctx.out, "refuse_monitor_other_display", "session.json")) as f:
                    got = json.load(f).get("display", {})
                check(got.get("name") == other and got.get("from_rig") is True and got.get("x_display") == xd.group(1),
                      "session.json names '%s' on %s: %s" % (other, xd.group(1), got))

    # a pack with a sound, so the player opens audio.h
    work = os.path.join(ctx.out, "sound_src")
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "rdk"), work)
    samples = b"".join(struct.pack("<hh", 0, 0) for _ in range(4800))
    with open(os.path.join(work, "tone.wav"), "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 36 + len(samples)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 2, 48000, 192000, 4, 16) +
                b"data" + struct.pack("<I", len(samples)) + samples)
    with open(os.path.join(work, "experiment.json")) as f:
        dd = json.load(f)
    dd["stimuli"]["tone"] = {"kind": "sound", "audio": "tone.wav"}
    dd["trials"]["rdk"]["events"].insert(0, {"on": "tone"})
    with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
        json.dump(dd, f)
    with open(os.path.join(work, "pack.json")) as f:
        pj = json.load(f)
    pj["resources"].append({"name": "tone.wav", "kind": "audio", "source": "tone.wav"})
    pj["audio"] = {"rate": 48000, "channels": 2}
    with open(os.path.join(work, "pack.json"), "w", newline="\n") as f:
        json.dump(pj, f)
    sound_pack = os.path.join(ctx.out, "sound.ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", sound_pack], cwd=work, stdout=subprocess.DEVNULL)

    rig_a = rig_with("audio_none", lambda p: p.update(audio={"device": "ysp-no-such-device"}))
    rc, msg, made = run([sound_pack, "--rig", rig_a, "--max-trials", "1"], "audio_none")
    print("  audio.device not on the machine: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "audio.device 'ysp-no-such-device'" in msg and not made,
          "an audio.device the machine does not have is refused by name: exit %d, folder made %s" % (rc, made))
    if not os.path.exists("/proc/asound/card0/pcm0p"):
        print("  no hw:0,0 playback: the audio.device run is skipped", flush=True)
        return
    rig_a = rig_with("audio_card0", lambda p: p.update(audio={"device": ":0,0"}))
    rc, msg, made = run([sound_pack, "--rig", rig_a, "--max-trials", "1"], "audio_card0")
    print("  audio.device ':0,0': exit %d" % rc, flush=True)
    if check(rc == 0 and made, "audio.device ':0,0' starts: exit %d %s" % (rc, msg[-300:])):
        with open(os.path.join(ctx.out, "refuse_audio_card0", "session.json")) as f:
            sj = json.load(f)
        ad = sj.get("audio_device", {})
        check(ad.get("id") == ":0,0" and ad.get("from_rig") is True and ad.get("name"), "session.json names the profile's sound device: %s" % ad)
        check(" id=':0,0' " in sj.get("audio", ""), "the audio line names the id: %s" % sj.get("audio", "")[:300])


def case_refuse(ctx):
    print("== refuse", flush=True)
    pack, definition = build_pack(ctx, "afc2")
    rig = make_rig(ctx, "refuse")
    # display.min_tier 1 in a window (tier 2 at best)
    work = os.path.join(ctx.out, "tier1_src")
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "rdk"), work)
    with open(os.path.join(work, "experiment.json")) as f:
        dd = json.load(f)
    dd["display"] = {"min_tier": 1}
    with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
        json.dump(dd, f)
    tier_pack = os.path.join(ctx.out, "tier1.ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", tier_pack], cwd=work, stdout=subprocess.DEVNULL)

    # the user's rig folder: an empty one of this run's, so "no rig" holds
    # whatever ~/.config/ysp/rig has (a real run with no --rig loads it)
    cfg = os.path.join(ctx.out, "refuse_config")
    shutil.rmtree(cfg, ignore_errors=True)
    os.makedirs(cfg, mode=0o700)
    env = dict(os.environ, XDG_CONFIG_HOME=cfg)

    def run(args, tag):
        out = os.path.join(ctx.out, "refuse_" + tag)
        shutil.rmtree(out, ignore_errors=True)
        r = subprocess.run([ctx.player] + args + ["--out", out, "--field", "participant=1"], capture_output=True, text=True, timeout=60, env=env)
        return r.returncode, (r.stdout + r.stderr).strip(), os.path.exists(out)

    rc, msg, made = run([tier_pack, "--windowed"], "tier")
    print("  min_tier: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "min_tier is 1" in msg and not made, "min_tier 1 in a window: exit %d, folder made %s" % (rc, made))
    odd, _ = build_pack(ctx, "oddball")
    rc, msg, made = run([odd, "--rig", rig], "role")
    print("  unbound role: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "'trig'" in msg and not made, "a required role with no device: exit %d" % rc)
    # no rig at all: the loader has no rig to check roles against, so the
    # player's own check names it
    work = os.path.join(ctx.out, "norig_src")
    shutil.rmtree(work, ignore_errors=True)
    shutil.copytree(os.path.join(HERE, "rdk"), work)
    with open(os.path.join(work, "experiment.json")) as f:
        dd = json.load(f)
    dd["devices"]["trig"] = {"direction": "out", "family": ["triggerbox"], "required": True}
    with open(os.path.join(work, "experiment.json"), "w", newline="\n") as f:
        json.dump(dd, f)
    norig_pack = os.path.join(ctx.out, "norig.ysppak")
    subprocess.check_call([ctx.ypak, "build", "pack.json", "-o", norig_pack], cwd=work, stdout=subprocess.DEVNULL)
    rc, msg, made = run([norig_pack], "norig")
    print("  unbound role, no rig: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "'trig'" in msg and not made, "a required role with no rig: exit %d" % rc)
    # a keyboard role below its min_tier (the oddball's resp, 2): refused by
    # name without --allow-below-tier
    pty = Pty()
    try:
        rig_t = make_rig(ctx, "refuse_tier", pty.a)
        rc, msg, made = run([odd, "--rig", rig_t], "below")
    finally:
        pty.close()
    print("  below min_tier: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "'resp'" in msg and "min_tier 2" in msg and not made, "a keyboard below its min_tier: exit %d" % rc)
    # an output role with a min_tier: no output has a tier in ysp/rigfile.h
    # (UNKNOWN); the override names roles, so the keyboard's check stays.
    # The check runs before the screen opens: a refusal is quick and never
    # sets full screen
    def edit_out(dd):
        dd["devices"]["trig"]["min_tier"] = 3
    out_pack, _ = oddball_variant(ctx, "outtier", edit_out)
    pty = Pty()
    try:
        rig_o = make_rig(ctx, "outtier", pty.a)
        t0 = time.monotonic()
        rc, msg, made = run([out_pack, "--rig", rig_o], "outtier_none")
        took = time.monotonic() - t0
        print("  output below min_tier, no override: exit %d in %.2f s: %s" % (rc, took, msg[:300]), flush=True)
        check(rc == 1 and "'resp'" in msg and "'trig'" in msg and not made and took < 1.0,
              "an output and a keyboard below their min_tier, refused before the screen: exit %d, %.2f s" % (rc, took))
        rc, msg, made = run([out_pack, "--rig", rig_o, "--allow-below-tier", "trig"], "outtier_trig")
        print("  --allow-below-tier trig: exit %d: %s" % (rc, msg[:300]), flush=True)
        check(rc == 1 and "'resp'" in msg and "'trig'" not in msg, "the override for trig keeps resp's check: exit %d" % rc)
        rc, msg, made = run([out_pack, "--rig", rig_o, "--allow-below-tier", "resp,trig", "--max-trials", "1"], "outtier_both")
        print("  --allow-below-tier resp,trig: exit %d" % rc, flush=True)
        if check(rc == 0 and made, "the override for both starts: exit %d %s" % (rc, msg[-200:])):
            with open(os.path.join(ctx.out, "refuse_outtier_both", "session.json")) as f:
                sj = json.load(f)
            trig = [r for r in sj["devices"] if r["role"] == "trig"][0]
            check(sj.get("allow_below_tier") == "resp,trig" and trig.get("below_tier") is True and trig.get("tier") == 0,
                  "session.json: the output ran below its min_tier: %s %s" % (sj.get("allow_below_tier"), trig))
    finally:
        pty.close()
    rig_devices(ctx, run, pack, env)
    rc, msg, made = run([pack, "--rig", os.path.join(ctx.out, "no_such_rig", "profile.json")], "rig")
    print("  bad rig: exit %d: %s" % (rc, msg[:300]), flush=True)
    check(rc == 1 and "no rig profile" in msg and not made, "a rig file that does not exist: exit %d" % rc)
    rc, msg, made = run([pack, "--rig", rig, "--participant", "correct"], "participant")
    check(rc == 2, "--participant without --sim: exit %d" % rc)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default=None)
    ap.add_argument("--trials", type=int, default=30)
    ap.add_argument("--windowed", action="store_true")
    ap.add_argument("--font", default="/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf")
    ap.add_argument("--player", default=None, help="another player binary (the mutation test's)")
    a = ap.parse_args()
    if not os.environ.get("DISPLAY"):
        print("SKIP: no DISPLAY")
        return 0
    ctx = Ctx(a)
    os.makedirs(ctx.out, exist_ok=True)
    cases = ["rdk", "afc2", "stroop", "oddball", "oddball_offset", "noafter", "box_error", "dpx_error", "lost", "rule", "rule2", "lateread", "fewer", "maxfires", "abort", "panic", "refuse", "alloc",
             "signals", "signals_examples", "livecap", "devices", "devices_resp_offset", "alloc_devices", "gaze"] + sorted(GAZE_COST)
    for c in cases:
        if a.only and c != a.only and not (a.only in ("devices_resp", "devices_badopen", "devices_error") and c == "devices"):
            continue
        if c in ("abort", "panic"):
            case_abort(ctx, c)
        elif c == "refuse":
            case_refuse(ctx)
        elif c == "alloc":
            case_alloc(ctx)
        elif c == "rule":
            case_rule(ctx)
        elif c == "noafter":
            case_noafter(ctx)
        elif c == "lost":
            case_lost(ctx)
        elif c == "box_error":
            case_box_error(ctx)
        elif c == "dpx_error":
            case_dpx_error(ctx)
        elif c == "rule2":
            case_rule2(ctx)
        elif c == "lateread":
            case_lateread(ctx)
        elif c == "maxfires":
            case_maxfires(ctx)
        elif c == "fewer":
            case_fewer(ctx)
        elif c == "signals":
            case_signals(ctx)
        elif c == "signals_examples":
            case_signals_examples(ctx)
        elif c == "livecap":
            case_livecap(ctx)
        elif c == "gaze":
            case_gaze(ctx)
        elif c in GAZE_COST:
            if a.only == c:   # a measurement: by name only
                case_gaze_cost(ctx, c)
        elif c == "devices" and a.only == "devices_resp":
            case_devices_resp(ctx)
        elif c == "devices" and a.only == "devices_badopen":
            case_devices_badopen(ctx)
        elif c == "devices" and a.only == "devices_error":
            case_devices(ctx, fail_s=6)
        elif c == "oddball_offset":
            # 12.345679 ms: its ns digits show in every onset (check_onset_offset())
            case_example(ctx, "oddball", offset_ns=12345679)
        elif c == "devices_resp_offset":
            # 12.345679 ms: the fake's presses do not move, the onsets do
            case_devices_resp(ctx, offset_ns=12345679)
        elif c == "alloc_devices":
            case_devices(ctx, alloc=True)
        elif c == "devices":
            case_devices(ctx)
            case_devices_resp(ctx)
            case_devices(ctx, abort_after=4)
            case_devices(ctx, fail_s=6)
            case_devices_badopen(ctx)
        else:
            case_example(ctx, c)
    print("%d failures" % fails)
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
