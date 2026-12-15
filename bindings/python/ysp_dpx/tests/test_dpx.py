"""Tests of ysp.dpx on the simulated system (ysp.dpx.Sim, tests/adapt/dpx_fake.h).

No VPixx device is needed. The tests that load the real libdpx run in a
child process: libdpx is loaded once per process and never unloaded.
"""
import array
import ctypes
import math
import os
import re
import shutil
import subprocess
import sys
import textwrap
import threading
import time

import pytest

import ysp.dpx as dpx
import ysp.input as yin

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_INCLUDE = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", "include"))
T120 = 8333333   # a measured 120 Hz period, ns (the C test's)


@pytest.fixture
def sim():
    return dpx.Sim()


@pytest.fixture
def dev(sim):
    d = dpx.Dpx("rig", lib=sim, retry=0.05)
    yield d
    d.close()


def until(pred, timeout=2.0):
    end = time.perf_counter() + timeout
    while time.perf_counter() < end:
        if pred():
            return True
        time.sleep(0.001)
    return pred()


def run_child(code, env=None, timeout=60):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run([sys.executable, "-c", textwrap.dedent(code)], capture_output=True, text=True,
                          timeout=timeout, env=e)


# ---- the module -------------------------------------------------------------------


def test_version_matches_pyproject():
    here = os.path.dirname(HERE)
    with open(os.path.join(here, "pyproject.toml")) as f:
        text = f.read()
    m = re.search(r'^version\s*=\s*"([^"]+)"', text, re.M)
    assert m and m.group(1) == dpx.__version__
    assert dpx.__version__.startswith(dpx.HEADER_VERSION + ".")


def test_enum_classes():
    import enum
    assert issubclass(dpx.PixelMode, enum.IntEnum) and issubclass(dpx.Model, enum.IntEnum)
    assert [m.name for m in dpx.PixelMode] == ["OFF", "RGB", "GB", "B"]
    assert [m.name for m in dpx.Model] == ["DATAPIXX", "DATAPIXX2", "DATAPIXX3", "VIEWPIXX", "PROPIXX_CTRL",
                                          "PROPIXX", "TRACKPIXX", "IOHUB"]
    for c in (dpx.OutFlag, dpx.Has, dpx.Feature, dpx.SubframeFlag):
        assert issubclass(c, enum.IntFlag)
    for c in (dpx.ErrorCode, dpx.State, dpx.Why, dpx.RecordKind, dpx.Cap, dpx.VidMode, dpx.Seq, dpx.Config,
              dpx.Channel, dpx.View):
        assert issubclass(c, enum.IntEnum) and c.__module__ == "ysp.dpx"
    assert dpx.Seq.QUAD4X == 32 and dpx.Seq.CUSTOM == 240 and dpx.VidMode.M16 == 2
    assert dpx.RecordKind.LOSS == 6 and dpx.RecordKind.IDENT == 64
    # Kind and Tier are ysp.input's, not copies
    assert not hasattr(dpx, "Kind") and not hasattr(dpx, "Tier")
    assert dpx.seq_min_rev(dpx.Seq.QUAD4X) > 0
    assert abs(dpx.now() - time.monotonic()) < 1e9   # a number on a monotonic clock
    assert dpx.Event.n_fields == 16


def test_one_spelling():
    # one way: no name functions, no *_name twins, no flat int constants
    public = sorted(n for n in dir(dpx) if not n.startswith("_"))
    assert public == ["Cap", "Channel", "Closed", "Config", "Dpx", "Error", "ErrorCode", "Event", "Feature",
                      "HEADER_VERSION", "Has", "MAX_SUBFRAMES", "Model", "OutFlag", "PixelMode", "RecordKind", "SIM",
                      "Seq", "Sim", "State", "SubframeFlag", "VidMode", "View", "Why", "c48_decode", "c48_encode",
                      "cap", "caps", "devices", "lib_info", "m16_decode", "m16_encode", "now", "seq_min_rev",
                      "subframes", "u16_from_unit"]
    assert not [n for n in dir(dpx.Dpx) if n.endswith("_name")]


def test_text_signatures():
    import inspect
    assert str(inspect.signature(dpx.subframes)).startswith("(prog, w, h, period=None, *, period_ns=None")
    assert str(inspect.signature(dpx.Dpx.pixel_mode)) == "(self, mode, /)"
    assert str(inspect.signature(dpx.Dpx)).startswith("(role, *, key='dpx:'")
    assert str(inspect.signature(dpx.Sim)).startswith("(*, ppm=0.0")
    for name in ("now", "devices", "lib_info", "cap", "caps", "m16_encode", "m16_decode", "c48_encode",
                 "c48_decode", "u16_from_unit", "seq_min_rev"):
        inspect.signature(getattr(dpx, name))
    for cls in (dpx.Dpx, dpx.Sim):
        for name, f in vars(cls).items():
            if callable(f) and not name.startswith("__"):
                inspect.signature(f)


def _refused(f, *bad):
    for b in bad:
        with pytest.raises(TypeError):
            f(b)


def test_enum_arguments_take_members_only(dev):
    _refused(dev.pixel_mode, "rgb", "RGB", 1, True, dpx.VidMode.M16, yin.Kind.BOX)
    _refused(dev.vid_mode, "M16", 2, dpx.PixelMode.RGB, yin.Kind.BOX)
    _refused(dev.seq_set, "QUAD4X", 32, dpx.VidMode.M16, yin.Kind.BOX)
    _refused(dev.cap, "SEQ", 32, dpx.Seq.QUAD4X, yin.Kind.BOX)
    _refused(dpx.seq_min_rev, "QUAD4X", 32, dpx.PixelMode.RGB)
    _refused(lambda p: dpx.subframes(p, 1920, 1080, period_ns=T120), "QUAD4X", 32, dpx.VidMode.M16, yin.Kind.BOX)
    _refused(lambda m: dpx.cap({"model": m}, dpx.Feature.SEQ), "DATAPIXX3", 3, dpx.Seq.RGB, yin.Kind.BOX)
    _refused(lambda h: dpx.cap({"model": dpx.Model.VIEWPIXX, "has": h}, dpx.Feature.SEQ), 1, True)
    with pytest.raises(ValueError):
        dev.cap(dpx.Feature.SEQ | dpx.Feature.PIXEL)   # one group at a time
    with pytest.raises(ValueError):
        dev.cap(dpx.Feature(0))


def test_sim_arguments_take_members_only():
    _refused(lambda m: dpx.Sim(models=[m]), "DATAPIXX3", 3, dpx.Seq.RGB, yin.Kind.BOX)
    _refused(lambda m: dpx.Sim(firmware={m: 10}), "PROPIXX", 6, dpx.Seq.RGB)
    _refused(lambda p: dpx.Sim(accept_pixel=p), 7, [1], ["rgb"], [dpx.VidMode.C24])
    _refused(lambda v: dpx.Sim(accept_vid=v), 0xFFFF, [2], [dpx.PixelMode.RGB])
    with pytest.raises(ValueError):
        dpx.Sim(accept_pixel=[dpx.PixelMode.OFF])   # always taken
    with pytest.raises(TypeError):
        dpx.Sim(ppm=True)


def test_int_arguments_refuse_bool_and_wrap(dev, sim):
    # each of these took a bool as 0 or 1, or wrapped, before 0.1.3.1
    with pytest.raises(TypeError):
        dev.psync(True)
    with pytest.raises(OverflowError):
        dev.psync(2**32 + 5)
    with pytest.raises(TypeError):
        dev.set(True)
    with pytest.raises(TypeError):
        dev.pulse(True, 0.001)
    with pytest.raises(TypeError):
        dev.pulse(1, True)   # True was 1 s
    with pytest.raises(TypeError):
        dev.wait(True)
    with pytest.raises(TypeError):
        dev.poll(True)
    with pytest.raises(TypeError):
        dev.records(max=True)
    with pytest.raises(OverflowError):
        dev.poll(2**64)
    with pytest.raises(TypeError):
        dev.map(True)
    with pytest.raises(TypeError):
        dev.din_drive(True, 0)
    with pytest.raises(TypeError):
        dpx.subframes(dpx.Seq.QUAD4X, True, 1080, period_ns=T120)
    with pytest.raises(OverflowError):
        dpx.subframes(dpx.Seq.QUAD4X, 2**32 + 1920, 1080, period_ns=T120)   # wrapped to 1920
    with pytest.raises(TypeError):
        dpx.subframes(dpx.Seq.QUAD4X, 1920, 1080, period_ns=True)
    with pytest.raises(TypeError):
        dpx.Dpx("x", lib=sim, queue=True)
    with pytest.raises(TypeError):
        sim.din(True)
    with pytest.raises(TypeError):
        dpx.cap({"model": dpx.Model.VIEWPIXX, "firmware": True}, dpx.Feature.SEQ)


def test_u16_from_unit():
    assert dpx.u16_from_unit(0.0) == 0
    assert dpx.u16_from_unit(1.0) == 65535
    assert dpx.u16_from_unit(0.5) == math.floor(0.5 * 65535 + 0.5)
    assert dpx.u16_from_unit(-3) == 0 and dpx.u16_from_unit(7) == 65535


# ---- open, identify, one state per process ------------------------------------------


def test_open_and_identify(dev, sim):
    assert dev.state is dpx.State.RUNNING
    assert dev.is_open and dev.simulated and dev.lib_path == "@sim"
    assert dev.role == "rig" and dev.key == "dpx:" and dev.device == 1
    assert dev.box_bits == 0x1F and dev.active_low == 0x1F   # a RESPONSEPixx
    i = dev.identity()
    assert i["model"] is dpx.Model.DATAPIXX3
    assert i["firmware"] == 30 and i["ppx_firmware"] == 60
    assert i["serial"] == "DP3-123456"
    assert i["has"] is dpx.Has.PROPIXX | dpx.Has.TRACKPIXX
    assert sim.registers()["open"] == 1


def test_key_with_serial(sim):
    with dpx.Dpx("rig", lib="@sim", key="dpx:DP3-123456") as d:
        assert d.state == dpx.State.RUNNING
    with pytest.raises(dpx.Error) as e:
        dpx.Dpx("rig", lib=sim, key="dpx:OTHER-1")
    assert "OTHER-1" in e.value.args[0] or "serial" in e.value.args[0]


def test_one_instance_per_libdpx(dev, sim):
    with pytest.raises(dpx.Error) as e:
        dpx.Dpx("second", lib=sim)
    assert "one global state" in e.value.args[0] and "'rig'" in e.value.args[0]
    assert e.value.args[1] == dpx.ErrorCode.STATE
    with pytest.raises(dpx.Error):
        dpx.Sim()   # a reset under an open instance
    with pytest.raises(dpx.Error):
        dpx.devices(lib=sim)
    info = dpx.lib_info()
    assert info["sim_open"] and not info["open"]
    dev.close()
    with dpx.Dpx("second", lib=sim) as d:
        assert d.state == dpx.State.RUNNING


def test_sim_reset_refused_while_a_dpx_opens():
    # the slot is taken before the open releases the GIL (review item 2)
    slow = dpx.Sim(write=0.002, read=0.002)   # an open of many 4 ms round trips
    box = {}

    def opener():
        try:
            box["d"] = dpx.Dpx("slow", lib=slow)
        except Exception as e:   # noqa: BLE001
            box["e"] = e

    th = threading.Thread(target=opener)
    th.start()
    assert until(lambda: dpx.lib_info()["sim_open"])   # the slot, taken before the open
    with pytest.raises(dpx.Error) as e:
        dpx.Sim()
    assert "d" not in box and "e" not in box, "the open ended before the check"
    assert "'slow'" in e.value.args[0]
    with pytest.raises(dpx.Error):
        dpx.Dpx("second", lib="@sim")
    th.join()
    assert "e" not in box, box.get("e")
    d = box["d"]
    assert d.state == dpx.State.RUNNING and slow.counts()["opens"] == 1
    d.close()


def test_integer_options_do_not_wrap(sim):
    for kw in ({"queue": 2**32 + 5}, {"records": 2**32 + 4096}, {"device": 2**32}):
        with pytest.raises(OverflowError):
            dpx.Dpx("rig", lib=sim, **kw)
    for kw in ({"device": -1}, {"queue": -1}):
        with pytest.raises(OverflowError):
            dpx.Dpx("rig", lib=sim, **kw)
    with pytest.raises(TypeError):
        dpx.Dpx("rig", lib=sim, queue=1.5)


def test_sim_period_capped():
    with pytest.raises(ValueError):
        dpx.Sim(period=1.5)
    with pytest.raises(ValueError):
        dpx.Sim(period=0)


def test_init_twice_after_a_failed_open():
    s = dpx.Sim()
    s.server = False
    d = dpx.Dpx.__new__(dpx.Dpx)
    with pytest.raises(dpx.Error):
        d.__init__("rig", lib=s)
    with pytest.raises(dpx.Error) as e:
        d.__init__("rig", lib=s)
    assert "already ran" in e.value.args[0]
    s.server = True
    with dpx.Dpx("rig", lib=s) as d2:   # the failed open freed the slot
        assert d2.state == dpx.State.RUNNING


def test_devices_on_the_sim(sim):
    ids = dpx.devices(lib=sim)
    models = {i["model"] for i in ids}
    assert dpx.Model.DATAPIXX3 in models and dpx.Model.PROPIXX in models


def test_open_fails_with_the_reason():
    s = dpx.Sim()
    s.server = False
    with pytest.raises(dpx.Error) as e:
        dpx.Dpx("rig", lib=s)
    assert e.value.args[0].startswith("ysp_dpx: ")
    s.server = True
    s.unplug()
    with pytest.raises(dpx.Error):
        dpx.Dpx("rig", lib=s)


def test_close_twice_and_closed_calls(sim):
    d = dpx.Dpx("rig", lib=sim)
    d.close()
    d.close()
    assert not d.is_open and d.state == dpx.State.CLOSED
    with pytest.raises(dpx.Closed):
        d.pulse(1, 0.001)
    with pytest.raises(dpx.Closed):
        d.seq_get()
    assert d.identity()["serial"] == "DP3-123456"   # the last identity
    assert d.stats()["state"] == dpx.State.CLOSED
    assert sim.registers()["open"] == 0


def test_bad_arguments(sim):
    with pytest.raises(TypeError):
        dpx.Dpx()
    with pytest.raises(ValueError):
        dpx.Dpx("rig", lib=sim, device=0)
    with pytest.raises(ValueError):
        dpx.Dpx("rig", lib=sim, poll=-1)
    with pytest.raises(ValueError):
        dpx.Dpx("rig", lib=sim, queue=0)
    with dpx.Dpx("rig", lib=sim) as d:
        with pytest.raises(ValueError):
            d.pulse(1, 50e-9)
        with pytest.raises(ValueError):
            d.pulse(1, 5.0)
        with pytest.raises(OverflowError):
            d.pulse(70000, 0.001)
        with pytest.raises(OverflowError):
            d.set(1 << 24)
        with pytest.raises(ValueError):
            d.wait(float("nan"))
        with pytest.raises(ValueError):
            d.vid_clut([0] * 767)
        with pytest.raises(TypeError):
            d.pixel_mode("cmyk")


# ---- events ----------------------------------------------------------------------------


def test_button_events_kinds_and_times(sim):
    with dpx.Dpx("rig", lib=sim, box_bits=0x1F, sync_bits=0x100, active_low=0x1F) as d:
        time.sleep(0.02)
        t0 = dpx.now() - 0.010          # a past time: the header clamps a time ahead of the poll
        sim.din(0xFFFE, t=t0)           # button 1 down (active low); bit 8 high: sync active
        sim.din(0xFEFF, t=t0 + 0.004)   # button 1 up, bit 8 low
        ev = []
        assert until(lambda: ev.extend(d.poll()) or len(ev) >= 3)
        press, rel = [e for e in ev if e.kind == yin.Kind.BOX]
        sync = [e for e in ev if e.kind == yin.Kind.SYNC]
        assert press.type == yin.EventType.PRESS and press.control == 1 and press.value == 1.0
        assert rel.type == yin.EventType.RELEASE and rel.value == 0.0
        assert sync and sync[-1].control == 9 and sync[-1].type == yin.EventType.RELEASE
        assert press.flags & yin.EventFlag.DEVTICKS and press.device == 1
        assert press.x == 0xFFFE
        # times on now(): the fake's clock maps within the fit's uncertainty
        for e, t in ((press, t0), (rel, t0 + 0.004)):
            # the fake's clock maps within the fit's bracket; 1 ms allows a loaded CI runner
            assert abs(e.t_ns - round(t * 1e9)) < 1000000, (e.t_ns, t)
            assert e.t == pytest.approx(e.t_ns / 1e9, abs=1e-9)
            assert 0 < e.unc < 0.01
        assert d.stats()["events"] >= 3


def test_wait_times_out_and_releases_the_gil(dev):
    count = [0]
    stop = [False]

    def spin():
        while not stop[0]:
            count[0] += 1

    th = threading.Thread(target=spin)
    th.start()
    try:
        t = time.perf_counter()
        assert dev.wait(0.2) == []
        took = time.perf_counter() - t
    finally:
        stop[0] = True
        th.join()
    assert 0.18 < took < 1.0
    assert count[0] > 1000   # the spinner ran during the wait


def test_wait_wakes_on_an_event(dev, sim):
    def later():
        time.sleep(0.05)
        sim.din(0xFFFD, t=dpx.now() - 0.001)

    th = threading.Thread(target=later)
    th.start()
    t = time.perf_counter()
    ev = dev.wait(2.0)
    th.join()
    assert ev and ev[0].control == 2
    assert time.perf_counter() - t < 1.0


def test_clear_pending_and_max(dev, sim):
    t0 = dpx.now() - 0.01
    for k in range(6):
        sim.din(0xFFFE if k % 2 == 0 else 0xFFFF, t=t0 + k * 0.001)
    assert until(lambda: dev.pending >= 6)
    assert len(dev.poll(max=2)) == 2
    assert dev.clear() == 4
    assert dev.pending == 0


def test_queue_overflow_counts(sim):
    with dpx.Dpx("rig", lib=sim, queue=2) as d:
        t0 = dpx.now() - 0.01
        for k in range(10):
            sim.din(0xFFFE if k % 2 == 0 else 0xFFFF, t=t0 + k * 0.0005)
        assert until(lambda: d.stats()["queue_dropped"] >= 1)
        assert len(d.poll()) == 2


# ---- outputs ------------------------------------------------------------------------


def test_set_pulse_vsync_recorded(dev, sim):
    dev.records()
    dev.set(0xA50000, mask=0xFF0000)
    assert sim.registers()["dout"] == 0xA50000
    # one marker register: wait for the poll to read it before the next output
    assert until(lambda: dev.stats()["marks"] >= 1)
    dev.pulse(12, 0.002)
    edges = sim.dout()
    assert [e["value"] for e in edges[-2:]] == [0xA5000C, 0xA50000]
    assert edges[-1]["device_ns"] - edges[-2]["device_ns"] == 2000000
    assert edges[-1]["scheduled"]
    assert until(lambda: dev.stats()["marks"] >= 2)
    deadline = dpx.now() + 0.01
    dev.vsync(0x123456, deadline=deadline)
    assert until(lambda: dev.stats()["marks"] >= 3, 1.0)
    v = sim.dout()[-1]
    assert v["value"] == 0x123456 and not v["scheduled"]
    recs = dev.records()
    outs = [r for r in recs if r["kind"] is dpx.RecordKind.OUT]
    marks = [r for r in recs if r["kind"] is dpx.RecordKind.MARK]
    assert [o["code"] for o in outs] == [0xA50000, 12, 0x123456]
    assert outs[1]["width"] == pytest.approx(0.002)
    assert abs(outs[2]["deadline_ns"] - round(deadline * 1e9)) <= 1   # a double holds ~0.5 ns at 3e6 s
    assert outs[1]["flags"] & dpx.OutFlag.PULSE and outs[2]["flags"] & dpx.OutFlag.VSYNC
    # every output has a device time; its map is the edge's true time
    mk = [m for m in marks if m["code"] == 12][0]
    pulse_edge = [e for e in edges if e["value"] == 0xA5000C][0]
    assert mk["device_ns"] == pulse_edge["device_ns"]
    assert abs(mk["mapped_ns"] - pulse_edge["t_ns"]) < 1000000
    vm = [m for m in marks if m["code"] == 0x123456][0]
    assert vm["device_ns"] == v["device_ns"]
    st = dev.stats()
    assert st["outs"] == 3 and st["outs_failed"] == 0
    assert st["flips"] == 0 and st["flips_failed"] == 0
    assert st["out_err"] is dpx.ErrorCode.OK and st["out_err_out"] == 0


def test_outputs_from_another_thread(dev, sim):
    errs = []

    def fire():
        try:
            for k in range(20):
                dev.pulse(k + 1, 0.0001)
        except Exception as e:   # noqa: BLE001
            errs.append(e)

    ths = [threading.Thread(target=fire) for _ in range(2)]
    for t in ths:
        t.start()
    for k in range(10):
        dev.seq_get()
    for t in ths:
        t.join()
    assert not errs
    assert dev.stats()["outs"] == 40


# ---- configuration -------------------------------------------------------------------


def test_sequencer_set_get_refuse(sim):
    with dpx.Dpx("rig", lib=sim) as d:
        d.seq_set(dpx.Seq.QUAD4X)
        assert d.seq_get() is dpx.Seq.QUAD4X
        assert sim.registers()["seq"] is dpx.Seq.QUAD4X
        d.seq_set(dpx.Seq.QUAD12X)
        assert d.video()["seq"] is dpx.Seq.QUAD12X
        d.orient(rear=True)
        v = d.video()
        assert v["rear"] and not v["ceiling"]
    old = dpx.Sim(firmware={dpx.Model.PROPIXX: 10})
    with dpx.Dpx("rig", lib=old) as d:
        with pytest.raises(dpx.Error) as e:
            d.seq_set(dpx.Seq.QUAD12X)
        assert e.value.args[1] == dpx.ErrorCode.UNSUPPORTED
        assert "QUAD12X" in d.error or "firmware" in d.error or "rev" in d.error
    bare = dpx.Sim(models=[dpx.Model.DATAPIXX3])
    with dpx.Dpx("rig", lib=bare) as d:
        with pytest.raises(dpx.Error) as e:
            d.seq_get()
        assert e.value.args[1] == dpx.ErrorCode.UNSUPPORTED
        assert d.cap(dpx.Feature.SEQ)[0] is dpx.Cap.NO
        assert d.video()["seq"] is None


def test_video_mode_and_clut(dev, sim):
    dev.vid_mode(dpx.VidMode.M16)
    assert sim.registers()["vid"] is dpx.VidMode.M16 and dev.video()["mode"] is dpx.VidMode.M16
    clut = [(k * 257 + c) & 0xFFFF for k in range(256) for c in range(3)]
    dev.vid_clut(clut)
    assert sim.clut() == clut
    rows = [clut[3 * k:3 * k + 3] for k in range(256)]
    dev.vid_clut(rows[::-1])
    assert sim.clut()[:3] == rows[-1]
    dev.vid_clut(array.array("H", clut))
    assert sim.clut() == clut
    sim.accept(vid=[m for m in dpx.VidMode if m is not dpx.VidMode.C48])
    with pytest.raises(dpx.Error) as e:
        dev.vid_mode(dpx.VidMode.C48)
    assert e.value.args[1] == dpx.ErrorCode.READBACK
    assert dev.video()["mode"] == dpx.VidMode.M16
    cfg = [r for r in dev.records() if r["kind"] is dpx.RecordKind.CONFIG]
    assert cfg[-1]["what"] is dpx.Config.VID_MODE and cfg[-1]["result"] is dpx.ErrorCode.READBACK
    assert cfg[-1]["asked"] is dpx.VidMode.C48 and cfg[-1]["got"] is dpx.VidMode.M16


def test_pixel_mode_psync_drive(dev, sim):
    dev.pixel_mode(dpx.PixelMode.B)
    assert sim.registers()["pixel"] != 0
    dev.pixel_mode(dpx.PixelMode.OFF)
    sim.accept(pixel=[])
    with pytest.raises(dpx.Error) as e:
        dev.pixel_mode(dpx.PixelMode.RGB)
    assert e.value.args[1] is dpx.ErrorCode.READBACK
    sim.accept(pixel=[dpx.PixelMode.RGB, dpx.PixelMode.GB, dpx.PixelMode.B])
    dev.psync(1079, single_line=True)
    r = sim.registers()
    assert r["psync_line"] == 1079 and r["psync_single"]
    dev.din_drive(0x1F0000, 0x010000)
    r = sim.registers()
    assert r["din_dir"] == 0x1F0000 and r["din_out"] & 0x010000


# ---- capabilities ------------------------------------------------------------------


def test_capability_table():
    F, C = dpx.Feature, dpx.Cap
    i = {"model": dpx.Model.DATAPIXX3, "firmware": 26}
    assert dpx.cap(i, F.PIXEL_B)[0] is C.NO
    i["firmware"] = 27
    ans, why = dpx.cap(i, F.PIXEL_B)
    assert ans is C.YES and "27" in why
    assert dpx.cap(i, F.PIXEL)[0] is C.TRY
    ans, why = dpx.cap({"model": dpx.Model.VIEWPIXX, "firmware": 60}, F.PIXEL_B)   # 0.1.2: libdpx selects a DATAPixx3
    assert ans is C.NO and "DATAPixx3 only" in why
    for f in (F.PIXEL, F.PIXEL_GB):   # libdpx's RGB and GB functions take devsel 20 to 59
        ans, why = dpx.cap({"model": dpx.Model.DATAPIXX, "firmware": 60}, f)
        assert ans is C.NO and "refuse a DATAPixx" in why
    assert dpx.cap(i, F.SEQ)[0] is C.NO   # no PROPixx
    i.update(has=dpx.Has.PROPIXX, ppx_firmware=5)
    assert dpx.cap(i, F.SEQ)[0] is C.NO
    i["ppx_firmware"] = 6
    assert dpx.cap(i, F.SEQ)[0] is C.YES
    assert dpx.cap({"model": dpx.Model.TRACKPIXX}, F.DOUT_SCHED)[0] is C.NO
    caps = dpx.caps(i)
    assert list(caps) == list(F) and all(type(a) is C for a, _ in caps.values())
    with pytest.raises(ValueError):
        dpx.cap({}, F.SEQ)


def test_capabilities_of_the_open_device(dev):
    assert dev.caps() == dpx.caps(dev.identity())
    assert dev.cap(dpx.Feature.DIN_LOG)[0] is dpx.Cap.YES


# ---- sub-frames ---------------------------------------------------------------------


def test_subframes_quad4x():
    sf = dpx.subframes(dpx.Seq.QUAD4X, 1920, 1080, period_ns=T120)
    assert sf["prog"] == dpx.Seq.QUAD4X and sf["n"] == 4 and len(sf["subframes"]) == 4
    assert sf["flags"] & dpx.SubframeFlag.EQUAL_SLOTS
    assert sf["latency_ns"] == T120 and sf["period_ns"] == T120
    assert [(s["x"], s["y"]) for s in sf["subframes"]] == [(0, 0), (960, 0), (0, 540), (960, 540)]
    for k, s in enumerate(sf["subframes"]):
        assert (s["w"], s["h"], s["channel"], s["index"]) == (960, 540, dpx.Channel.RGB, k)
        assert s["onset_ns"] == (k * T120 + 2) // 4
        assert s["onset"] == s["onset_ns"] / 1e9
    assert sum(s["dur_ns"] for s in sf["subframes"]) == T120
    # a measured 119.96 Hz: onsets follow the period given
    assert dpx.subframes(dpx.Seq.QUAD4X, 1920, 1080, 8336112e-9)["subframes"][3]["onset_ns"] == 6252084
    rear = dpx.subframes(dpx.Seq.QUAD4X, 1920, 1080, period_ns=T120, rear=True)
    assert rear["flags"] & dpx.SubframeFlag.FLIP_X and not rear["flags"] & dpx.SubframeFlag.FLIP_Y


def test_subframes_quad12x():
    sf = dpx.subframes(dpx.Seq.QUAD12X, 1920, 1080, period_ns=T120)
    assert sf["n"] == 12
    for k, s in enumerate(sf["subframes"]):
        assert s["channel"] == (dpx.Channel.R if k < 4 else dpx.Channel.G if k < 8 else dpx.Channel.B)
        assert s["x"] == (960 if k % 4 in (1, 3) else 0)
        assert s["y"] == (540 if k % 4 >= 2 else 0)
        assert s["onset_ns"] == (k * T120 + 6) // 12
    last = sf["subframes"][-1]
    assert last["onset_ns"] + last["dur_ns"] == T120


def test_subframes_refusals_and_unknown_times():
    with pytest.raises(dpx.Error) as e:
        dpx.subframes(dpx.Seq.QUAD4X, 1921, 1080, period_ns=T120)
    assert e.value.args[1] == dpx.ErrorCode.ARG
    with pytest.raises(dpx.Error) as e:
        dpx.subframes(dpx.Seq.CUSTOM, 1920, 1080, period_ns=T120)
    assert e.value.args[1] == dpx.ErrorCode.UNSUPPORTED
    # (k + 1) * period overflowed int64 before ysp/dpx.h 0.1.1 (review item 5)
    for p in (2**62, 2**63 - 1, 2**63 // 13 + 1):
        with pytest.raises(dpx.Error) as e:
            dpx.subframes(dpx.Seq.QUAD12X, 1920, 1080, period_ns=p)
        assert e.value.args[1] == dpx.ErrorCode.ARG and "INT64_MAX / 13" in e.value.args[0]
    big = dpx.subframes(dpx.Seq.QUAD12X, 1920, 1080, period_ns=(2**63 - 1) // 13)
    last = big["subframes"][-1]
    assert last["onset_ns"] + last["dur_ns"] == (2**63 - 1) // 13
    with pytest.raises(OverflowError):
        dpx.subframes(dpx.Seq.QUAD12X, 1920, 1080, period_ns=2**64)
    with pytest.raises(TypeError):
        dpx.subframes(dpx.Seq.RGB, 1920, 1080)
    with pytest.raises(TypeError):
        dpx.subframes(dpx.Seq.RGB, 1920, 1080, 0.008, period_ns=T120)
    sf = dpx.subframes(dpx.Seq.RGB180, 1920, 1080, period_ns=16666667)
    assert sf["subframes"][0]["dur"] is None and sf["subframes"][0]["dur_ns"] is None


# ---- the C reference (the header compiled by the system compiler) -------------------

REF_C = r"""
#define YSP_DPX_IMPLEMENTATION
#include "ysp/dpx.h"
#if defined(_WIN32)
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif
/* per sub-frame: x y w h channel view onset dur; then n, flags, latency */
EXPORT int ref_subframes(int prog, int w, int h, long long period, unsigned orient, long long* out) {
    ydpx_subframes sf;
    int k, rc = ydpx_subframes_get(prog, w, h, (int64_t)period, orient, &sf);
    if (rc < 0) return rc;
    for (k = 0; k < sf.n; k++) {
        const ydpx_subframe* s = &sf.s[k];
        long long* o = out + 8 * k;
        o[0] = s->x; o[1] = s->y; o[2] = s->w; o[3] = s->h;
        o[4] = s->channel; o[5] = s->view; o[6] = s->onset_ns; o[7] = s->dur_ns;
    }
    out[8 * YDPX_MAX_SUBFRAMES] = sf.flags;
    out[8 * YDPX_MAX_SUBFRAMES + 1] = sf.latency_ns;
    return sf.n;
}
EXPORT void ref_m16(const uint16_t* v, size_t n, const uint8_t* ov, uint8_t* rgb) { ydpx_m16_encode(v, n, ov, rgb); }
EXPORT void ref_c48(const uint16_t* v, size_t n, uint8_t* rgb) { ydpx_c48_encode(v, n, rgb); }
"""


@pytest.fixture(scope="module")
def cref(tmp_path_factory):
    cc = shutil.which(os.environ.get("CC", "cc"))
    if not cc or sys.platform == "win32" or not os.path.exists(os.path.join(REPO_INCLUDE, "ysp", "dpx.h")):
        pytest.skip("the C reference needs a C compiler and the repository's include/")
    d = tmp_path_factory.mktemp("cref")
    src = d / "ref.c"
    src.write_bytes(REF_C.encode())
    lib = d / "ref.so"
    cmd = [cc, "-shared", "-fPIC", "-O1", "-I" + REPO_INCLUDE, str(src), "-o", str(lib), "-pthread"]
    if sys.platform.startswith("linux"):
        cmd.append("-ldl")
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    if r.returncode:
        pytest.skip("the C reference did not build: " + r.stderr[-400:])
    return ctypes.CDLL(str(lib))


@pytest.mark.parametrize("prog", ["QUAD4X", "QUAD12X"])
@pytest.mark.parametrize("w,h,period,orient", [(1920, 1080, T120, 0), (1920, 1080, 8336112, 1),
                                                (1280, 720, 16666667, 3)])
def test_subframes_equal_the_c_function(cref, prog, w, h, period, orient):
    n_max = dpx.MAX_SUBFRAMES
    out = (ctypes.c_longlong * (8 * n_max + 2))()
    n = cref.ref_subframes(int(dpx.Seq[prog]), w, h, ctypes.c_longlong(period), orient, out)
    sf = dpx.subframes(dpx.Seq[prog], w, h, period_ns=period, rear=bool(orient & 1), ceiling=bool(orient & 2))
    assert n == sf["n"]
    assert sf["flags"] == out[8 * n_max] and sf["latency_ns"] == out[8 * n_max + 1]
    for k, s in enumerate(sf["subframes"]):
        o = out[8 * k:8 * k + 8]
        assert [s["x"], s["y"], s["w"], s["h"], s["channel"], s["view"]] == o[:6]
        assert (s["onset_ns"] if s["onset_ns"] is not None else -1) == o[6]
        assert (s["dur_ns"] if s["dur_ns"] is not None else -1) == o[7]


# ---- encoders ------------------------------------------------------------------------


def py_m16(values, overlay=None):
    out = bytearray()
    for k, v in enumerate(values):
        out += bytes((v >> 8, v & 0xFF, overlay[k] if overlay else 0))
    return bytes(out)


def py_c48(rgb16):
    out = bytearray()
    for k in range(0, len(rgb16), 3):
        r, g, b = rgb16[k:k + 3]
        out += bytes((r >> 8, g >> 8, b >> 8, r & 0xFF, g & 0xFF, b & 0xFF))
    return bytes(out)


def lcg(n, seed=12345):
    x = seed
    out = array.array("H")
    for _ in range(n):
        x = (x * 1103515245 + 12345) & 0x7FFFFFFF
        out.append(x >> 15 & 0xFFFF)
    return out


def test_m16_encode_equals_the_reference():
    v = lcg(1000)
    ov = bytes(k % 256 for k in range(1000))
    assert bytes(dpx.m16_encode(v)) == py_m16(v)
    got = dpx.m16_encode(v, ov)
    assert got.format == "B" and got.shape == (1000, 3)
    assert bytes(got) == py_m16(v, ov)
    vals, ovl = dpx.m16_decode(got)
    assert list(vals) == list(v) and bytes(ovl) == ov


def test_c48_encode_equals_the_reference():
    v = lcg(3 * 640)
    got = dpx.c48_encode(v)
    assert got.shape == (1280, 3)
    assert bytes(got) == py_c48(v)
    back = dpx.c48_decode(got)
    assert back.format == "H" and back.shape == (640, 3) and list(back.cast("B").cast("H")) == list(v)


def test_encoders_equal_the_c_function(cref):
    v = lcg(3 * 4096, seed=7)
    ov = (ctypes.c_uint8 * len(v))(*[k % 251 for k in range(len(v))])
    want = (ctypes.c_uint8 * (3 * len(v)))()
    cref.ref_m16((ctypes.c_uint16 * len(v))(*v), ctypes.c_size_t(len(v)), ov, want)
    assert bytes(dpx.m16_encode(v, bytes(ov))) == bytes(want)
    want = (ctypes.c_uint8 * (2 * len(v)))()
    cref.ref_c48((ctypes.c_uint16 * len(v))(*v), ctypes.c_size_t(len(v) // 3), want)
    assert bytes(dpx.c48_encode(v)) == bytes(want)


def test_encoders_floats_out_and_shapes():
    f = array.array("d", [0.0, 0.25, 0.5, 1.0, 2.0, -1.0])
    want = [dpx.u16_from_unit(x) for x in f]
    assert bytes(dpx.m16_encode(f)) == py_m16(want)
    assert bytes(dpx.m16_encode(array.array("f", f))) == py_m16([dpx.u16_from_unit(x) for x in array.array("f", f)])
    v = lcg(12)
    out = bytearray(36)
    r = dpx.m16_encode(v, out=out)
    assert bytes(out) == py_m16(v) and r.obj is out
    with pytest.raises(ValueError):
        dpx.m16_encode(v, out=bytearray(35))
    with pytest.raises(TypeError):
        dpx.m16_encode(array.array("i", [1, 2]))
    with pytest.raises(ValueError):
        dpx.m16_encode(v, overlay=b"\x00")
    img = memoryview(bytes(lcg(2 * 4 * 3))).cast("B").cast("H", (2, 4, 3))
    c = dpx.c48_encode(img)
    assert c.shape == (2, 8, 3)
    with pytest.raises(ValueError):
        dpx.c48_encode(array.array("H", [1, 2]))
    assert len(dpx.m16_encode(array.array("H"))) == 0   # memoryview.cast cannot shape an empty view
    assert len(dpx.c48_decode(b"")) == 0


def test_encoders_with_numpy():
    np = pytest.importorskip("numpy")
    img = np.frombuffer(bytes(lcg(64 * 48)), dtype=np.uint16).reshape(48, 64)
    got = np.asarray(dpx.m16_encode(img))
    assert got.shape == (48, 64, 3)
    want = np.stack([(img >> 8).astype(np.uint8), (img & 0xFF).astype(np.uint8), np.zeros_like(img, np.uint8)], -1)
    assert np.array_equal(got, want)
    rgb = np.frombuffer(bytes(lcg(48 * 32 * 3)), dtype=np.uint16).reshape(48, 32, 3)
    c = np.asarray(dpx.c48_encode(rgb))
    assert c.shape == (48, 64, 3)
    assert np.array_equal(c[:, 0::2], (rgb >> 8).astype(np.uint8))
    assert np.array_equal(c[:, 1::2], (rgb & 0xFF).astype(np.uint8))
    assert np.array_equal(np.asarray(dpx.c48_decode(c)), rgb)
    unit = np.linspace(0, 1, 7, dtype=np.float32)
    assert list(np.asarray(dpx.m16_decode(dpx.m16_encode(unit))[0])) == [dpx.u16_from_unit(float(x)) for x in unit]
    # a non-contiguous view encodes in C order
    t = img.T
    assert np.array_equal(np.asarray(dpx.m16_encode(t))[..., 0], (t >> 8).astype(np.uint8))


# ---- LOST and reconnect --------------------------------------------------------------


def test_lost_and_reconnect(dev, sim):
    dev.records()
    sim.unplug()
    assert until(lambda: dev.state == dpx.State.LOST)
    with pytest.raises(dpx.Error) as e:
        dev.pulse(1, 0.001)
    assert e.value.args[1] == dpx.ErrorCode.STATE
    # refused while LOST, yet counted and recorded (ysp/dpx.h v0.2.0)
    st = dev.stats()
    assert st["outs_failed"] == 1 and st["out_err"] is dpx.ErrorCode.STATE
    recs = dev.records()
    out = [r for r in recs if r["kind"] is dpx.RecordKind.OUT][-1]
    assert out["flags"] & dpx.OutFlag.FAILED and out["code"] == 1 and out["out"] == st["out_err_out"]
    with pytest.raises(dpx.Error) as e:
        dev.vid_mode(dpx.VidMode.M16)
    assert e.value.args[1] is dpx.ErrorCode.STATE
    assert dev.map(1) is None or isinstance(dev.map(1), float)
    sim.replug()
    assert until(lambda: dev.state == dpx.State.RUNNING)
    recs += dev.records()
    states = [(r["new"], r["why"]) for r in recs if r["kind"] is dpx.RecordKind.STATE]
    assert (dpx.State.LOST, dpx.Why.DISCONNECTED) in states and states[-1][0] == dpx.State.RUNNING
    assert dev.stats()["opens"] == 2
    sim.din(0xFFFE, t=dpx.now() - 0.001)
    ev = dev.wait(1.0)
    assert ev and ev[0].type == yin.EventType.PRESS


def test_frozen_clock_goes_silent(sim):
    with dpx.Dpx("rig", lib=sim, stall=0.05, retry=0.05) as d:
        sim.frozen = True
        assert until(lambda: d.state == dpx.State.LOST)
        why = [r["why"] for r in d.records() if r["kind"] is dpx.RecordKind.STATE and r["new"] == dpx.State.LOST]
        assert why == [dpx.Why.SILENT]
        sim.frozen = False


def test_map_and_stats(dev, sim):
    assert until(lambda: dev.stats()["fit"]["ready"])
    now = dpx.now()
    dn = sim.device_ns(now)
    t = dev.map_ns(dn)
    assert t is not None and abs(t / 1e9 - now) < 0.001
    assert abs(dev.map(dn) - t / 1e9) < 1e-6
    st = dev.stats()
    assert st["polls"] > 0 and st["rt"]["update"]["count"] > 0
    assert len(st["update_hist"]) > 0 and st["state"] is dpx.State.RUNNING
    src = dev.source()
    assert src["tier"] is yin.Tier.UNKNOWN and src["kind"] is yin.Kind.BOX


# ---- the real libdpx and the process ---------------------------------------------------


def test_missing_libdpx_fails_cleanly():
    r = run_child("""
        import ysp.dpx as dpx
        try:
            dpx.Dpx("rig", lib="/nonexistent/libdpx.so")
        except dpx.Error as e:
            print("ERR", e.args[1] == dpx.ErrorCode.NOLIB, "/nonexistent" in e.args[0])
        print("INFO", dpx.lib_info()["loaded"])
    """)
    assert r.returncode == 0, r.stderr
    assert "ERR True True" in r.stdout and "INFO False" in r.stdout


def test_real_libdpx_without_a_device_fails_cleanly():
    r = run_child("""
        import time, ysp.dpx as dpx
        t = time.perf_counter()
        try:
            ids = dpx.devices()
            print("DEVICES", len(ids))
        except dpx.Error as e:
            print("NOLIB", e.args[1] == dpx.ErrorCode.NOLIB)
        try:
            d = dpx.Dpx("rig")
            print("OPEN", d.identity()["model"])
            d.close()
        except dpx.Error as e:
            print("ERR", e.args[1], e.args[0])
        print("TOOK", time.perf_counter() - t)
    """)
    assert r.returncode == 0, r.stderr
    out = r.stdout
    if "OPEN" in out:
        pytest.skip("a VPixx device answers: " + out)
    assert "ERR" in out and "ysp_dpx" in out
    assert float(out.split("TOOK")[1]) < 10.0


def test_libdpx_loaded_by_another_module_warns():
    r = run_child("""
        import ctypes, warnings, ysp.dpx as dpx
        # find the library the way the binding does, in a throwaway process
        try:
            dpx.devices()
        except dpx.Error:
            print("NOLIB"); raise SystemExit
        print("PATH", dpx.lib_info()["path"])
    """)
    if "NOLIB" in r.stdout or "PATH" not in r.stdout:
        pytest.skip("no libdpx on this machine")
    path = r.stdout.split("PATH", 1)[1].strip()
    r = run_child(f"""
        import ctypes, warnings
        ctypes.CDLL({path!r})
        import ysp.dpx as dpx
        with warnings.catch_warnings(record=True) as w:
            warnings.simplefilter("always")
            try:
                dpx.devices()
            except dpx.Error:
                pass
        print("SHARED", dpx.lib_info()["shared"], any("already loaded" in str(x.message) for x in w))
    """)
    assert r.returncode == 0, r.stderr
    assert "SHARED True True" in r.stdout


def test_closes_at_interpreter_exit():
    r = run_child("""
        import atexit
        state = {}
        def check():
            print("AFTER", state["sim"].registers()["open"], state["sim"].counts()["closes"], flush=True)
        atexit.register(check)   # runs after the module's handler (LIFO)
        import ysp.dpx as dpx
        state["sim"] = dpx.Sim()
        state["dev"] = dpx.Dpx("rig", lib=state["sim"])
    """)
    assert r.returncode == 0, r.stderr
    assert "AFTER 0 1" in r.stdout
