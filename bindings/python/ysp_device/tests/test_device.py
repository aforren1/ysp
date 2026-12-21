"""Tests for ysp.device on simulated boards (ysp.device.Sim): the board of
tests/adapt/device_test.c on the real clock, behind the header's transport
hook. No hardware. tests/adapt/device_test.c checks the header itself."""
import math
import os
import re
import sys
import threading
import time

import pytest

import ysp.device as yd
from ysp.box import Family
from ysp.input import EventFlag, EventType, Kind, Tier

# Events on the real clock: the simulated USB delay is about 0.2 ms, and a
# loaded machine adds the reader thread's wake. The checks of a stamp's
# error use this bound; the fit's own numbers are the header's test's.
STAMP_TOL = 0.005


def collect(dev, n, timeout=5.0):
    out = []
    end = time.monotonic() + timeout
    while len(out) < n and time.monotonic() < end:
        out += dev.wait(0.2)
    return out


def wait_for(pred, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.005)
    return pred()


@pytest.fixture
def line():
    sim = yd.Sim(Family.LINE)
    dev = yd.Device("photo", Family.LINE, "serial:16C0:0483::", sim=sim, no_elevate=True)
    assert dev.wait_running(3.0), dev.error
    yield sim, dev
    dev.close()


def test_version_matches_pyproject():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    text = open(os.path.join(here, "pyproject.toml")).read()
    m = re.search(r'^version\s*=\s*"([^"]+)"', text, re.M)
    assert m and m.group(1) == yd.__version__


def test_wait_running_gil_after_a_slice():
    # ysp-device 0.9.1: wait_running() waits in 50 ms slices and takes the
    # GIL back after each. It picked the last slice by a clock read after
    # the slice, which counted the wait for the GIL: another thread that
    # held the GIL past the wait's end made it return False for a device
    # that ran meanwhile. Here the board is unplugged for 0.2 s, the first
    # slice (0 to 50 ms) sees OPENING, and a thread holds the GIL from the
    # call until 0.6 s; the device runs at about 0.2 s. The wait is 0.12 s.
    sim = yd.Sim(Family.LINE)
    now = yd.now()
    sim.unplug(now, now + 0.2)
    start, seen, until = threading.Event(), {}, [0.0]
    with yd.Device("g", Family.LINE, sim.key, sim=sim, retry=0.02, no_elevate=True) as dev:
        def run():
            start.wait()
            while yd.now() < until[0]:
                pass
            seen["state"] = dev.state
        th = threading.Thread(target=run)
        th.start()
        old = sys.getswitchinterval()
        sys.setswitchinterval(5.0)
        try:
            until[0] = yd.now() + 0.6
            start.set()
            ok = dev.wait_running(0.12)
            t_back = yd.now()
        finally:
            sys.setswitchinterval(old)
            th.join()
        # the scene happened: the reader ran while the caller waited for the GIL
        assert seen["state"] == yd.State.RUNNING and t_back >= until[0], (seen, t_back - until[0])
        assert ok, dev.error


def test_wait_running_forever():
    # math.inf is INT64_MAX ns; ysp/device.h 0.5.1 waits on it (0.5.0's
    # now + INT64_MAX overflowed; the binding's 50 ms slices hid that here)
    sim = yd.Sim(Family.LINE)
    with yd.Device("photo", Family.LINE, "serial:16C0:0483::", sim=sim, no_elevate=True) as dev:
        assert dev.wait_running(math.inf), dev.error


def test_enums():
    assert [m.value for m in yd.State] == [0, 1, 2, 3, 4]
    assert yd.State.RUNNING.name == "RUNNING" and isinstance(yd.State.RUNNING, int)
    assert yd.ErrorCode.STATE == -3 and yd.ErrorCode.TIMEOUT == -5 and yd.ErrorCode.RULE_PENDING == 1
    assert yd.OutFlag.PULSE == 0x100 and yd.OutFlag.RULE == 0x200
    assert yd.OutFlag(0x101) == yd.OutFlag.DEVICE_TIMED | yd.OutFlag.PULSE
    assert yd.MAX_ROLES > 0
    assert yd.key_match("serial:16C0:0483::", "serial:16c0:0483:ABC:1-1")
    assert not yd.key_match("serial:0403:6001::", "serial:16C0:0483:ABC:1-1")
    assert isinstance(yd.list_ports(), list)
    for p in yd.list_ports():
        # 0.8.0: a port without a USB vid and pid is named, not "serial:0000:0000::"
        assert p["key"] == ("port:" + p["name"] if p["vid"] == 0 and p["pid"] == 0 else p["key"])
        assert p["key"].startswith("serial:") != (p["vid"] == 0 and p["pid"] == 0)
    assert abs(yd.now() - yd.now()) < 1.0


def test_public_names():
    # Family, Kind and Tier belong to ysp.box and ysp.input: not re-exported
    public = {n for n in dir(yd) if not n.startswith("_")}
    assert public == {"Closed", "Device", "Error", "ErrorCode", "Event", "MAX_ROLES", "OutFlag", "Rule", "Sim",
                      "State", "key_match", "list_ports", "now", "roles"}


def test_members_only():
    sim = yd.Sim(Family.TRIGGERBOX)
    for bad in ("triggerbox", 4, True, Kind.BOX, None):
        with pytest.raises(TypeError):
            yd.Sim(bad)
        with pytest.raises(TypeError):
            yd.Device("t", bad, sim.key, sim=sim)
    for bad in ("box", 5, Family.LINE):
        with pytest.raises(TypeError):
            yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, kind=bad)
    with pytest.raises(ValueError):
        yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, kind=Kind.KEYBOARD)   # leave kind out instead
    # ints are checked, not wrapped or read from a bool
    for kw, bad in (("device", 2**32 + 5), ("device", -1), ("baud", 2**40), ("queue", 2**32)):
        with pytest.raises(ValueError):
            yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, **{kw: bad})
    for kw in ("device", "baud", "queue"):
        with pytest.raises(TypeError):
            yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, **{kw: True})
    with pytest.raises(TypeError):
        yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, device=1.0)
    with yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, kind=Kind.USER) as d:
        assert d.kind is Kind.USER and d.family is Family.TRIGGERBOX
        assert d.wait_running(2.0)
        for bad in (True, 1.0, "1"):
            with pytest.raises(TypeError):
                d.set(bad)
            with pytest.raises(TypeError):
                d.poll(max=bad)
        with pytest.raises(ValueError):
            d.set(2**32 + 1)                    # not wrapped to 1
        for bad in (5, "box", Family.LINE):
            with pytest.raises(TypeError):
                yd.Rule(d, [{"kind": bad, "code": 1}])
        with pytest.raises(ValueError):
            yd.Rule(d, [{"control": 2**32 + 1, "code": 1}])
        with pytest.raises(TypeError):
            yd.Rule(d, [{"code": True}])
        with pytest.raises(TypeError):
            yd.Rule(d, [{"code": 1}], max_fires=True)
    line = yd.Sim(Family.LINE)
    with pytest.raises(TypeError):
        line.press(0.0, 0.01, channel=True)
    with pytest.raises(ValueError):
        line.press(0.0, 0.01, channel=256)


def test_event_fields():
    assert yd.Event.n_fields == 16
    names = ["t", "t_ns", "device", "control", "code", "mods", "kind", "type", "flags", "stamp", "unc",
             "x", "y", "value", "aux", "ticks"]
    e = yd.Event(tuple(range(16)))
    assert [getattr(e, n) for n in names] == list(range(16))


def test_arguments_are_seconds():
    sim = yd.Sim(Family.TRIGGERBOX)
    for bad in (-1.0, math.nan):
        with pytest.raises(ValueError):
            yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, pulse=bad)
    with pytest.raises(ValueError):
        yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, min_hold=0)
    with pytest.raises(ValueError):
        yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, probe=0)
    with pytest.raises(ValueError):
        yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim, queue=0)
    with pytest.raises(ValueError):
        yd.Device("t", Family.LINE, sim.key, sim=sim)    # a Sim of another family
    with pytest.raises(yd.Error):
        yd.Device("t", Family.LINE, "COM5")             # not a key
    with yd.Device("t", Family.TRIGGERBOX, sim.key, sim=sim) as d:
        assert d.wait_running(2.0)
        with pytest.raises(ValueError):
            d.wait(-0.1)
        with pytest.raises(ValueError):
            d.pulse(1, -0.002)
        with pytest.raises(ValueError):
            d.wait_running(math.nan)
        assert d.wait(0) == []


def test_events_on_the_rt_clock(line):
    sim, dev = line
    assert dev.state is yd.State.RUNNING
    assert dev.family is Family.LINE and dev.kind is Kind.BOX
    assert dev.role == "photo" and dev.key == "serial:16C0:0483::"
    assert dev.device == yd.roles()["photo"]
    st = dev.stats()
    assert st["ident"].startswith("ysp-line 1") and st["found"] == "sim line"
    # 0.8.0: the port as listed; a Sim is not a listed port
    assert st["port_key"] == "" and st["serial_number"] == "" and st["location"] == "" and st["pin"] == ""
    t0 = yd.now() + 0.2
    truth = []
    for i in range(20):
        sim.press(t0 + i * 0.05, 0.02, channel=3)
        truth += [t0 + i * 0.05, t0 + i * 0.05 + 0.02]
    evs = collect(dev, 40)
    assert len(evs) == 40
    for i, (e, t) in enumerate(zip(evs, truth)):
        assert isinstance(e, yd.Event)
        assert e.type == (EventType.PRESS if i % 2 == 0 else EventType.RELEASE)
        assert e.control == 3 and e.kind == Kind.BOX and e.device == dev.device
        assert e.t_ns == int(e.t_ns) and abs(e.t - e.t_ns / 1e9) < 1e-6
        assert abs(e.t - t) < STAMP_TOL, (i, e.t - t)
        assert e.flags & EventFlag.DEVTICKS
        assert e.unc >= 0
    assert all(b.t >= a.t for a, b in zip(evs, evs[1:]))
    # the reader publishes its counters after the step that called the sink
    assert wait_for(lambda: dev.stats()["events"] == 40)
    st = dev.stats()
    assert st["queue_events"] == 40 and st["queue_dropped"] == 0
    assert st["probes"] > 0 and st["answers"] > 0 and st["fit"]["ready"]
    src = dev.source()
    assert src["tier"] is Tier.UNKNOWN and src["kind"] is Kind.BOX and src["device"] == dev.device
    assert src["partial"] is False


def test_poll_max_clear_and_pending(line):
    sim, dev = line
    t0 = yd.now() + 0.05
    for i in range(5):
        sim.press(t0 + i * 0.01, 0.004)
    assert wait_for(lambda: dev.pending == 10)
    assert len(dev.poll(max=3)) == 3
    assert dev.pending == 7
    assert dev.clear() == 7
    assert dev.poll() == [] and dev.pending == 0
    with pytest.raises(ValueError):
        dev.poll(max=-1)


def test_wait_times_out_and_releases_the_gil(line):
    sim, dev = line
    count = [0]
    stop = threading.Event()

    def spin():
        while not stop.is_set():
            count[0] += 1

    th = threading.Thread(target=spin)
    th.start()
    try:
        t = time.monotonic()
        assert dev.wait(0.3) == []
        took = time.monotonic() - t
    finally:
        stop.set()
        th.join()
    assert 0.25 < took < 2.0
    # the spinning thread ran while wait() blocked
    assert count[0] > 1000


def test_full_queue_drops_and_counts():
    sim = yd.Sim(Family.LINE)
    with yd.Device("q", Family.LINE, sim.key, sim=sim, queue=4, no_elevate=True) as dev:
        assert dev.wait_running(3.0)
        t0 = yd.now() + 0.05
        for i in range(5):
            sim.press(t0 + i * 0.01, 0.004)
        assert wait_for(lambda: dev.stats()["queue_events"] == 10)
        st = dev.stats()
        assert st["queue_dropped"] == 6 and st["queue_capacity"] == 4 and st["queue_max_used"] == 4
        assert len(dev.poll()) == 4


def test_key_that_matches_nothing_stays_opening():
    sim = yd.Sim(Family.LINE)
    with yd.Device("k", Family.LINE, "serial:16C0:0483:OTHER:", sim=sim) as dev:
        t = time.monotonic()
        assert dev.wait_running(0.3) is False
        assert time.monotonic() - t >= 0.25
        assert dev.state == yd.State.OPENING


def test_wrong_device_fails():
    sim = yd.Sim(Family.LINE, identify=False)
    with yd.Device("w", Family.LINE, sim.key, sim=sim) as dev:
        with pytest.raises(yd.Error) as ei:
            dev.wait_running(5.0)
        assert "line device" in str(ei.value.args[0])
        assert ei.value.args[1] is yd.ErrorCode.STATE
        assert dev.state is yd.State.FAILED


def test_unplug_lost_and_back():
    sim = yd.Sim(Family.LINE)
    with yd.Device("u", Family.LINE, sim.key, sim=sim, retry=0.1, no_elevate=True) as dev:
        assert dev.wait_running(3.0)
        now = yd.now()
        sim.unplug(now + 0.1, now + 0.4)
        assert wait_for(lambda: dev.state == yd.State.LOST, 3.0)
        assert wait_for(lambda: dev.state == yd.State.RUNNING, 5.0)
        assert dev.stats()["opens"] == 2 and sim.opens == 2


def test_xid_and_photo():
    xs = yd.Sim(Family.XID)
    ps = yd.Sim(Family.PHOTO)
    with yd.Device("x", Family.XID, xs.key, sim=xs) as x, yd.Device("p", Family.PHOTO, ps.key, sim=ps) as p:
        assert x.wait_running(5.0), x.error
        assert p.wait_running(3.0), p.error
        assert x.stats()["ident"].startswith("xid product")
        t0 = yd.now() + 0.1
        xs.press(t0, 0.05, channel=2)
        ps.press(t0, 0.05)
        ex = collect(x, 2)
        ep = collect(p, 2)
        assert [e.type for e in ex] == [EventType.PRESS, EventType.RELEASE] and ex[0].kind == Kind.BOX
        assert ex[0].control == 2
        assert [e.type for e in ep] == [EventType.PRESS, EventType.RELEASE] and ep[0].kind == Kind.SYNC
        # XID ticks are 1 ms: an event lies anywhere in its tick
        assert abs(ex[0].t - t0) < STAMP_TOL + 0.001
        assert abs(ep[0].t - t0) < STAMP_TOL


def test_triggerbox_outputs():
    sim = yd.Sim(Family.TRIGGERBOX)
    with yd.Device("trig", Family.TRIGGERBOX, sim.key, sim=sim) as dev:
        assert dev.wait_running(2.0)
        t = yd.now()
        dev.pulse(5, 0.002)
        o = dev.last_out()
        assert o["code"] == 5 and yd.OutFlag.PULSE in o["flags"] and o["result"] is yd.ErrorCode.OK
        assert isinstance(o["flags"], yd.OutFlag)
        assert t <= o["t_before"] <= o["t_after"] and abs(o["width"] - 0.002) < 1e-9
        assert wait_for(lambda: len(sim.writes()) >= 3)
        w = sim.writes()
        # the 0 at the open, the code, the host-timed 0
        assert [d for _, d in w[:3]] == [b"\x00", b"\x05", b"\x00"]
        assert 0.0019 < w[2][0] - w[1][0] < 0.02
        dev.set(7)
        dev.mark(9, "stimulus on")
        with pytest.raises(yd.Error) as ei:
            dev.set(256)               # a TriggerBox code is a byte
        assert ei.value.args[1] == yd.ErrorCode.ARG
        assert dev.stats()["outs"] >= 4
    # close writes 0 for the held code, then the close byte 0xFF
    w = [d for _, d in sim.writes()]
    assert w[-1] == b"\xff"
    with pytest.raises(yd.Closed):
        dev.pulse(1, 0.002)
    assert dev.state is yd.State.CLOSED and dev.stats()["state"] is yd.State.CLOSED
    assert "state_name" not in dev.stats()
    dev.close()   # twice


def test_line_board_pulse_is_device_timed(line):
    sim, dev = line
    dev.pulse(7, 0.002)
    assert dev.last_out()["flags"] & yd.OutFlag.DEVICE_TIMED
    assert wait_for(lambda: any(d.startswith(b"p 7 2000") for _, d in sim.writes()))


def test_lines_and_fixed_width_families():
    ls = yd.Sim(Family.LINES)
    with yd.Device("dtr", Family.LINES, ls.key, sim=ls) as dev:
        assert dev.wait_running(2.0)
        dev.set(1)
        dev.set(3)
        assert wait_for(lambda: len(ls.lines()) >= 3)
        assert [(c, ch) for _, c, ch in ls.lines()][-2:] == [(1, 1), (3, 2)]
    bs = yd.Sim(Family.BIOSEMI)
    with yd.Device("bio", Family.BIOSEMI, bs.key, sim=bs) as dev:
        assert dev.wait_running(2.0)
        with pytest.raises(yd.Error) as ei:
            dev.pulse(1, 0.002)        # BioSemi ends every code after 8 ms
        assert ei.value.args[1] == yd.ErrorCode.ARG
        dev.pulse(1, 0.008)


def test_output_before_running_and_input_only():
    sim = yd.Sim(Family.TRIGGERBOX)
    with yd.Device("tb", Family.TRIGGERBOX, "serial:0403:6001:NOTHERE:", sim=sim) as dev:
        with pytest.raises(yd.Error) as ei:
            dev.pulse(1, 0.002)
        assert ei.value.args[1] == yd.ErrorCode.STATE
    ps = yd.Sim(Family.PHOTO)
    with yd.Device("ph", Family.PHOTO, ps.key, sim=ps) as dev:
        assert dev.wait_running(3.0)
        with pytest.raises(yd.Error) as ei:
            dev.set(1)
        assert ei.value.args[1] == yd.ErrorCode.FAMILY


def test_roles_keep_their_index():
    a = yd.Sim(Family.TRIGGERBOX)
    d1 = yd.Device("role_a", Family.TRIGGERBOX, a.key, sim=a)
    d2 = yd.Device("role_b", Family.TRIGGERBOX, a.key, sim=a)
    assert d1.device != d2.device
    ia = d1.device
    with pytest.raises(yd.Error):
        yd.Device("role_a", Family.TRIGGERBOX, a.key, sim=a)    # a role has one open instance
    d1.close()
    d3 = yd.Device("role_a", Family.TRIGGERBOX, a.key, sim=a)
    assert d3.device == ia
    d3.close()
    d2.close()
    with yd.Device("explicit", Family.TRIGGERBOX, a.key, sim=a, device=200) as d4:
        assert d4.device == 200


def test_response_rule_writes_at_the_press():
    os_ = yd.Sim(Family.TRIGGERBOX)
    out = yd.Device("eeg", Family.TRIGGERBOX, os_.key, sim=os_, pulse=0.005)
    assert out.wait_running(2.0)
    rule = yd.Rule(out, [{"kind": Kind.BOX, "control": 1, "code": 101},
                         {"kind": Kind.BOX, "control": 2, "code": 102}])
    bs = yd.Sim(Family.LINE)
    box = yd.Device("resp", Family.LINE, bs.key, sim=bs, rule=rule, no_elevate=True)
    assert box.wait_running(3.0)
    now = yd.now()
    rule.arm(now, math.inf)
    bs.press(now + 0.1, 0.03, channel=2)
    ev = collect(box, 2)
    assert len(ev) == 2
    assert wait_for(lambda: rule.info()["fired"] == 1)
    info = rule.info()
    assert info["code"] == 102 and info["choice"] == 1 and info["result"] is yd.ErrorCode.OK
    assert abs(info["t_event"] - ev[0].t) < 1e-6
    assert info["t_before"] >= info["t_event"]
    f = rule.fires()
    assert len(f) == 1 and f[0]["code"] == 102 and f[0]["t_ns"] == ev[0].t_ns
    assert f[0]["kind"] is Kind.BOX and f[0]["result"] is yd.ErrorCode.OK
    assert wait_for(lambda: any(d == bytes([102]) for _, d in os_.writes()))
    assert info["seq"] > 0 and out.stats()["outs"] >= 2   # the code and its trailing 0
    # one fire per arm by default
    bs.press(yd.now() + 0.05, 0.02, channel=1)
    collect(box, 2)
    assert rule.info()["fired"] == 1
    # the close order: input, rule, output
    with pytest.raises(yd.Error):
        out.close()
    with pytest.raises(yd.Error):
        rule.close()
    box.close()
    rule.close()
    with pytest.raises(yd.Closed):
        rule.arm(0)
    out.close()
    with pytest.raises(yd.Closed):
        yd.Rule(out, [{"code": 1}])


def test_user_kind_round_trip():
    # Kind.user(n), the caller's kinds 9 to 15, into desc.kind and a rule's
    # choice and back out of the events, the source and the fires
    os_ = yd.Sim(Family.TRIGGERBOX)
    out = yd.Device("eeg", Family.TRIGGERBOX, os_.key, sim=os_)
    assert out.wait_running(2.0)
    rule = yd.Rule(out, [{"kind": Kind.user(4), "control": 2, "code": 104}])
    bs = yd.Sim(Family.LINE)
    for bad in (12, "user+4"):
        with pytest.raises(TypeError):
            yd.Device("resp", Family.LINE, bs.key, sim=bs, kind=bad)
        with pytest.raises(TypeError):
            yd.Rule(out, [{"kind": bad, "code": 1}])
    box = yd.Device("resp", Family.LINE, bs.key, sim=bs, kind=Kind.user(4), rule=rule, no_elevate=True)
    assert box.wait_running(3.0)
    assert box.kind is Kind.user(4) and box.source()["kind"] is Kind.user(4)
    rule.arm(yd.now(), math.inf)
    bs.press(yd.now() + 0.05, 0.02, channel=2)
    ev = collect(box, 2)
    assert len(ev) == 2 and all(type(e.kind) is int and Kind(e.kind) is Kind.user(4) for e in ev)
    assert wait_for(lambda: rule.info()["fired"] == 1)
    f = rule.fires()
    assert f[0]["kind"] is Kind.user(4) and f[0]["code"] == 104
    box.close()
    rule.close()
    out.close()


def test_rule_arguments():
    sim = yd.Sim(Family.TRIGGERBOX)
    with yd.Device("r_out", Family.TRIGGERBOX, sim.key, sim=sim) as out:
        with pytest.raises(ValueError):
            yd.Rule(out, [])
        with pytest.raises(ValueError):
            yd.Rule(out, [{"kind": Kind.BOX}])    # no code
        with pytest.raises(ValueError):
            yd.Rule(out, [{"code": 1, "button": 2}])
        with pytest.raises(yd.Error):
            yd.Rule(out, [{"code": 300}])         # above the box's byte
        with pytest.raises(ValueError):
            yd.Rule(out, [{"code": 1}], max_fires=0)
        r = yd.Rule(out, [{"code": 1}], max_fires=None, width=0.002)
        with pytest.raises(ValueError):
            r.arm(-1.0)
        r.arm(math.inf)                            # a closed window
        r.window(1.0, 2.0)
        r.disarm()
        assert r.info()["choice"] is None and r.fires() == []
        r.close()
        r.close()


def test_close_wakes_a_waiter(line):
    sim, dev = line
    got = []

    def waiter():
        got.append(dev.wait(math.inf))

    th = threading.Thread(target=waiter)
    th.start()
    time.sleep(0.1)
    dev.close()
    th.join(5.0)
    assert not th.is_alive() and got == [[]]
    assert not dev.is_open


def test_garbage_collection_closes_in_order():
    os_ = yd.Sim(Family.TRIGGERBOX)
    out = yd.Device("gc_out", Family.TRIGGERBOX, os_.key, sim=os_)
    assert out.wait_running(2.0)
    rule = yd.Rule(out, [{"code": 1}])
    bs = yd.Sim(Family.LINE)
    box = yd.Device("gc_box", Family.LINE, bs.key, sim=bs, rule=rule)
    del out, rule
    del box     # box, then the rule it held, then the output the rule held
    assert os_.writes()[-1][1] == b"\xff"
