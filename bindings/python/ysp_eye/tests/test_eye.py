"""Tests for ysp.eye on the fake libeyelink_core compiled into the extension
(Tracker(fake=True)): tests/adapt/eye_fake_eyelink.h, the fake that
tests/adapt/eye_test.c runs the header against. No tracker. The fake keeps
one global state, as the real library keeps one connection, so each test
resets it and closes its Tracker."""
import math
import os
import re
import subprocess
import sys
import textwrap
import threading
import time

import pytest

import ysp.eye as ye
import ysp.input as yin


def wait_for(pred, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.005)
    return pred()


def open_fake(**kw):
    kw.setdefault("screen", (1920, 1080))
    kw.setdefault("no_elevate", True)
    kw.setdefault("retry", 0.1)
    return ye.Tracker(ye.Backend.EYELINK, fake=True, **kw)


@pytest.fixture(autouse=True)
def fresh_fake():
    ye.fake_reset()
    yield
    # a test that failed with a Tracker open leaves it to the GC: close all
    ye._close_all()
    st = ye.fake_state()
    assert st["lib_alive"] == 0, "the fake's library thread runs after the close"
    assert st["overlap"] == 0, "two calls overlapped in the library"


@pytest.fixture
def eye():
    t = open_fake()
    assert t.wait_running(3.0), t.error
    yield t
    t.close()


def test_version_matches_pyproject():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    with open(os.path.join(here, "pyproject.toml")) as f:
        text = f.read()
    m = re.search(r'^version\s*=\s*"([^"]+)"', text, re.M)
    assert m and m.group(1) == ye.__version__


def test_event_layout_is_the_shared_one():
    # docs/bindings.md, "The input event": the same 16 fields in this order
    names = ["t", "t_ns", "device", "control", "code", "mods", "kind", "type", "flags", "stamp", "unc", "x", "y",
             "value", "aux", "ticks"]
    assert [ye.Event.__dict__[n].__doc__ is not None for n in names] == [True] * 16
    assert ye.Event.n_fields == 16
    e = ye.Event(tuple(range(16)))
    assert [getattr(e, n) for n in names] == list(range(16))


def test_serial_refused_on_eyelink():
    # libeyelink_core reports no serial, so an expected one can never match
    with pytest.raises(ye.Error, match="desc.serial"):
        open_fake(serial="SN-1")
    assert ye.fake_state()["opens"] == 0
    t = open_fake(serial="")   # "" accepts any unit
    assert t.wait_running(3.0), t.error
    t.close()


def test_open_close(eye):
    assert eye.state is ye.State.RUNNING and eye.record_state is ye.RecordState.OFF
    assert eye.is_open and eye.fake and eye.backend == ye.Backend.EYELINK
    info = eye.info()
    assert info["units"] == ye.Units.SCREEN_PX and info["calibration"]
    assert info["lib"].endswith("fake")
    assert info["serial"] == ""   # libeyelink_core reports no serial
    src = eye.source()
    assert src["tier"] is yin.Tier.UNKNOWN and src["kind"] is yin.Kind.EYE and src["partial"] in (True, False)
    assert info["backend"] is ye.Backend.EYELINK and info["pupil_unit"] in list(ye.PupilUnit)
    assert info["eyes"] is None   # EyeLink reports the eyes while it records
    assert info["units"] is ye.Units.SCREEN_PX
    st = eye.stats()
    assert st["state"] is ye.State.RUNNING and st["record"] is ye.RecordState.OFF
    assert st["last_result"] is ye.ErrorCode.OK
    assert st["probe_backoffs"] == 0   # ysp/eye.h v0.10.0; the fake answers within 0.45 ms
    assert eye.cal_poll().state is ye.CalState.IDLE and eye.cal_poll().what is None
    eye.close()
    assert eye.state == ye.State.CLOSED and not eye.is_open
    eye.close()   # twice is harmless
    with pytest.raises(ye.Closed):
        eye.newest()
    with pytest.raises(ye.Closed):
        eye.record_start()
    with pytest.raises(ye.Closed):
        eye.mark("x")
    assert eye.stats()["state"] == ye.State.CLOSED   # readable after the close
    st = ye.fake_state()
    assert st["opens"] == st["closes"] == 1


def test_arguments():
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.EYELINK, fake=True, device=0)
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.EYELINK, fake=True, stream=1000)   # not a power of two
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.PUPIL_NEON, fake=True)
    with pytest.raises(ye.Error):
        ye.Tracker(ye.Backend.PUPIL_NEON)   # no address
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.EYELINK, fake=True, probe=-1.0)
    with pytest.raises(ye.Error) as ex:
        ye.Tracker(ye.Backend.EYELINK, lib_path="/no/such/libeyelink_core.so")
    assert ex.value.args[1] is ye.ErrorCode.ARG and "libeyelink_core" in ex.value.args[0]


# ysp/eye.h v0.9.0: a field the backend does not read raises, not dropped
def test_fields_the_backend_does_not_read():
    with pytest.raises(ye.Error, match="mock_pupil_core.py"):
        ye.Tracker(ye.Backend.PUPIL_CORE, address="127.0.0.1", port=1, dummy=True, no_elevate=True)
    with pytest.raises(ye.Error, match="desc.dummy"):
        ye.Tracker(ye.Backend.MOUSE, dummy=True)
    for b in (ye.Backend.EYELINK, ye.Backend.MOUSE):
        with pytest.raises(ye.Error, match="desc.port 8080"):
            ye.Tracker(b, port=8080, fake=b is ye.Backend.EYELINK)
    with ye.Tracker(ye.Backend.MOUSE, no_elevate=True) as eye:
        assert eye.address == ""   # the emulation connects to nothing


# docs/bindings.md, "One way": an enum argument takes its class's member only
@pytest.mark.parametrize("bad, got", [("eyelink", "str"), (1, "int"), (True, "bool"), (1.0, "float"),
                                      (ye.Clock.SDK, "Clock"), (None, "NoneType")])
def test_backend_takes_the_member_only(bad, got):
    with pytest.raises(TypeError, match=r"^backend: expected ysp\.eye\.Backend, got %s$" % got):
        ye.Tracker(bad, fake=True)
    assert ye.fake_state()["opens"] == 0


@pytest.mark.parametrize("kw, cls", [("clock", "Clock"), ("msg_offset", "MsgOffset")])
@pytest.mark.parametrize("bad", ["sdk", 0, None])
def test_enum_keywords_take_the_member_only(kw, cls, bad):
    with pytest.raises(TypeError, match=r"^%s: expected ysp\.eye\.%s, got " % (kw, cls)):
        open_fake(**{kw: bad})


def test_enum_members_open(eye):
    eye.close()
    t = open_fake(clock=ye.Clock.SDK, msg_offset=ye.MsgOffset.EXECTIME)
    assert t.wait_running(3.0), t.error
    t.close()


def test_enum_classes():
    # one table in ysp_eye_bind.h: the values are the header's
    assert [(m.name, int(m)) for m in ye.Backend] == [("EYELINK", 1), ("PUPIL_NEON", 2), ("PUPIL_CORE", 3),
                                                       ("MOUSE", 4), ("WEBCAM", 5)]
    assert issubclass(ye.SampleFlag, __import__("enum").IntFlag) and issubclass(ye.State, __import__("enum").IntEnum)
    assert ye.Backend.__module__ == "ysp.eye" and ye.Backend.__qualname__ == "Backend"
    assert int(yin.Tier.T1) == 1 and int(ye.Eye.BOTH) == 2 and int(ye.ErrorCode.BUSY) == -10
    # the flat constants the classes replace are gone: one spelling
    for gone in ("EYELINK", "RUNNING", "LEFT", "ERR_ARG", "CAL_RESULT", "KIND_EYE", "PRESS", "TIER_1",
                 "state_name", "backend_name", "cal_state_name", "strerror"):
        assert not hasattr(ye, gone), gone
    assert ye.TEXT_MAX == 241 and ye.QUEUE == 32   # limits stay ints


def test_input_sets_are_ysp_input_s():
    # Kind, EventType, EventFlag and Tier have one class, ysp.input's: the
    # eye imports it and does not re-export it (docs/bindings.md, "Shared sets")
    for name in ("Kind", "EventType", "EventFlag", "Tier"):
        assert not hasattr(ye, name), name
    t = open_fake()
    try:
        src = t.source()
        assert type(src["kind"]) is yin.Kind and type(src["tier"]) is yin.Tier
    finally:
        t.close()


def test_one_eyelink_instance(eye):
    with pytest.raises(ye.Error):
        open_fake()
    with pytest.raises(ye.Error):
        ye.fake_reset()   # a Tracker is open on the fake


def test_newest_and_stream(eye):
    assert eye.newest() is None   # EyeLink sends samples only while recording
    t0 = ye.now()
    eye.record_start()
    assert eye.record_state == ye.RecordState.ON
    assert wait_for(lambda: eye.newest() is not None)
    time.sleep(0.5)
    s = eye.newest()
    assert s.flags & ye.SampleFlag.LEFT and s.flags & ye.SampleFlag.RIGHT
    # the fake's gaze encodes its own time: a torn copy shows
    assert s.x_right == s.x_left + 1 and s.y_right == s.y_left + 2
    assert 0.0 <= ye.now() - s.t < 0.1
    assert s.t_ns // 1000 == int(s.t * 1e6) // 1000 or abs(s.t_ns / 1e9 - s.t) < 1e-6
    for _ in range(10000):
        a = eye.newest()
        assert a.x_right == a.x_left + 1 and a.y_right == a.y_left + 2
    eye.record_stop()
    cols = eye.samples()
    n = len(cols["t"])
    # 1 kHz from the start to the stop: at least the 0.5 s sleep, at most
    # the time that passed (a loaded runner stretches the sleep, and the
    # fake catches up), 25 to spare, as test_eye_mouse.py
    assert 400 <= n <= 1000 * (ye.now() - t0) + 25, n
    assert set(len(v) for v in cols.values()) == {n}
    seq = list(cols["seq"])
    assert seq == list(range(seq[0], seq[0] + n)), "a gap in the stream"
    t = list(cols["t"])
    assert all(b >= a for a, b in zip(t, t[1:]))
    assert all(xr == xl + 1 for xl, xr in zip(cols["x_left"], cols["x_right"]))
    assert cols["t"].typecode == "d" and cols["t_ns"].typecode == "q" and cols["x_left"].typecode == "f"
    assert len(eye.samples()["t"]) == 0
    st = eye.stats()
    assert st["stream_dropped"] == 0 and st["samples"] >= n


def test_stream_max_and_after_close():
    eye = open_fake(stream=1024)
    assert eye.wait_running(3.0), eye.error
    eye.record_start()
    time.sleep(0.3)
    eye.close()   # stops the recording; the samples left are still there
    a = eye.samples(max=10)
    assert len(a["t"]) == 10
    b = eye.samples()
    assert len(b["t"]) > 100 and b["seq"][0] == a["seq"][-1] + 1
    nostream = open_fake(stream=0)
    with pytest.raises(ye.Error):
        nostream.samples()
    nostream.close()


def test_stream_full_counts():
    eye = open_fake(stream=64)
    assert eye.wait_running(3.0), eye.error
    eye.record_start()
    time.sleep(0.3)
    st = eye.stats()
    assert st["stream_dropped"] > 0 and st["stream_capacity"] == 64
    assert len(eye.samples()["t"]) == 64
    eye.close()


def test_events(eye):
    eye.record_start()
    ev = []
    end = time.monotonic() + 3.0
    while time.monotonic() < end and not any(e.type == yin.EventType.RELEASE and e.control == ye.EyeControl.SACCADE for e in ev):
        ev += eye.wait(0.2)
    eye.record_stop()
    assert ev, "no events"
    assert all(e.kind == yin.Kind.EYE and e.device == 1 for e in ev)
    ctl = {(e.control, e.type) for e in ev}
    assert (ye.EyeControl.FIXATION, yin.EventType.PRESS) in ctl and (ye.EyeControl.FIXATION, yin.EventType.RELEASE) in ctl
    assert (ye.EyeControl.SACCADE, yin.EventType.RELEASE) in ctl
    assert all(e.flags & yin.EventFlag.DEVTICKS for e in ev)
    t = [e.t for e in ev]
    assert all(abs(x - ye.now()) < 10 for x in t)


def test_gaze_events():
    eye = open_fake(gaze_events=True, queue=16384, device=7)
    assert eye.wait_running(3.0), eye.error
    eye.record_start()
    time.sleep(0.2)
    eye.record_stop()
    ev = eye.events()
    g = [e for e in ev if e.control == ye.EyeControl.GAZE and e.type == yin.EventType.SAMPLE]
    assert len(g) > 200 and all(e.device == 7 for e in g)
    assert eye.clear() >= 0 and eye.pending == 0
    eye.close()


def test_marks(eye):
    n0 = len(ye.fake_messages())
    k = eye.mark("TARGET_ON")
    assert k >= 1
    past = ye.now() - 0.010
    eye.mark("PAST", past)
    eye.mark("12 apples")
    ahead = ye.now() + 0.3
    eye.mark("AHEAD", ahead)
    assert wait_for(lambda: len(ye.fake_messages()) >= n0 + 4, 2.0)
    msgs = ye.fake_messages()[n0:]
    texts = [m[2] for m in msgs]
    assert re.fullmatch(r"(\d+ )?TARGET_ON", texts[0])
    m = re.fullmatch(r"(\d+) PAST", texts[1])
    assert m and 10 <= int(m.group(1)) <= 40, texts[1]
    assert re.fullmatch(r"\d+ 12 apples", texts[2]), texts[2]   # "0 12 apples": not a delay
    assert texts[3].endswith("AHEAD") and msgs[3][0] >= ahead - 0.001
    with pytest.raises(ye.Error) as ex:
        eye.mark("x" * 233)
    assert ex.value.args[1] == ye.ErrorCode.ARG
    with pytest.raises(ValueError):
        eye.mark("x", -1.0)
    assert eye.stats()["marks"] >= 4


def test_command(eye):
    assert eye.command("x = 1") == "ok x = 1"
    with pytest.raises(ye.Error) as ex:
        eye.command("bad thing")
    assert ex.value.args[1] == ye.ErrorCode.TRACKER and "bad thing" in ex.value.args[0]
    assert eye.command("y = 2", timeout=0) is None   # queued
    assert wait_for(lambda: eye.stats()["last_result"] == ye.ErrorCode.OK)


def test_read(eye):
    # the fake answers as the tracker formats it; eye.h set the coordinates
    assert eye.eyelink_read("screen_pixel_coords") == "0.000000,0.000000,1919.000000,1079.000000"
    assert eye.eyelink_read("sample_rate") == "1000"
    with pytest.raises(ye.Error) as ex:
        eye.eyelink_read("no_such_variable")
    assert ex.value.args[1] == ye.ErrorCode.TRACKER and "Unknown Variable Name" in ex.value.args[0]
    for bad in ("", "a b", "a=b", "x" * 241):
        with pytest.raises(ye.Error) as ex:
            eye.eyelink_read(bad)
        assert ex.value.args[1] == ye.ErrorCode.ARG
    assert eye.eyelink_read("sample_rate", timeout=0) is None   # queued
    assert wait_for(lambda: eye.stats()["last_result"] == ye.ErrorCode.OK)
    assert eye.stats()["eyelink_mode"] == 1   # the fake's offline mode bit
    with pytest.raises(ye.Error) as ex:   # a Pupil Core notification
        eye.pupil_core_notify("ysp.x")
    assert ex.value.args[1] == ye.ErrorCode.NA


def test_restore():
    t = open_fake(eyelink_restore=["screen_pixel_coords", "sample_rate", "no_such_variable"])
    try:
        assert t.wait_running(3.0)
        # read before eye.h's own screen_pixel_coords: the fake's first value
        assert t.eyelink_saved() == {"screen_pixel_coords": "0.000000,0.000000,1023.000000,767.000000",
                                     "sample_rate": "1000", "no_such_variable": None}
        t.command("sample_rate = 500")
        assert t.eyelink_read("sample_rate") == "500"
    finally:
        t.close()
    t = open_fake()
    try:
        assert t.wait_running(3.0)
        assert t.eyelink_read("sample_rate") == "1000"   # written back at the close
        assert t.eyelink_saved() == {}
    finally:
        t.close()
    for bad, exc in ((["a b"], ye.Error), ("sample_rate", TypeError), ([1], TypeError),
                     (["x"] * 17, ValueError), (["x" * 300], ValueError)):
        with pytest.raises(exc):
            open_fake(eyelink_restore=bad)
    with pytest.raises(ye.Error):   # Core reads no variables
        ye.Tracker(ye.Backend.PUPIL_CORE, address="127.0.0.1", eyelink_restore=["sample_rate"], no_elevate=True)


def test_commands():
    t = open_fake(commands=["calibration_type = HV5", "bad thing", "sample_rate = 500"], eyelink_restore=["sample_rate"])
    try:
        assert t.wait_running(3.0)
        assert t.stats()["commands_failed"] == 1   # the fake refuses "bad ..."
        assert t.eyelink_read("sample_rate") == "500"
        assert t.eyelink_saved() == {"sample_rate": "1000"}   # read before the commands
    finally:
        t.close()
    for bad, exc in ((["a\tb"], ye.Error), (["a\nb"], ValueError), ([""], ValueError), ("x = 1", TypeError),
                     (["x"] * 17, ValueError)):
        with pytest.raises(exc):
            open_fake(commands=bad)
    with pytest.raises(ye.Error):   # Neon takes no commands
        ye.Tracker(ye.Backend.PUPIL_NEON, address="127.0.0.1", commands=["x"], no_elevate=True)


def test_files(eye, tmp_path):
    with pytest.raises(ye.Error) as ex:
        eye.file_open("toolongname.edf")
    assert ex.value.args[1] == ye.ErrorCode.ARG
    eye.file_open("S01.edf")
    assert ye.fake_state()["file_open"] == 1
    with pytest.raises(ye.Error):
        eye.file_receive("", str(tmp_path / "x.edf"), 2.0)   # the file is open
    eye.file_close()
    dest = tmp_path / "S01.edf"
    n = eye.file_receive("", dest)   # a path-like too
    assert n == 4096 and dest.stat().st_size == 4096
    with pytest.raises(ValueError):
        eye.file_receive("", str(dest), 0)


def cal_run(eye, what, x=0.0, y=0.0, accept_all=True, timeout=3.0):
    eye.cal_start(what, x, y)
    assert eye.cal_poll().state in (ye.CalState.STARTING, ye.CalState.SETUP, ye.CalState.TARGET)
    seen, targets = 0, []
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        c = eye.cal_poll()
        if c.state in (ye.CalState.RESULT, ye.CalState.DONE, ye.CalState.FAILED, ye.CalState.ABORTED):
            return c, targets
        if c.visible and c.target_seq != seen:
            seen = c.target_seq
            targets.append((c.x, c.y))
            if accept_all or len(targets) < 2:
                eye.cal_accept()
            else:
                eye.cal_stop()
        time.sleep(0.002)
    raise AssertionError("the calibration did not end: %r" % (eye.cal_poll(),))


def cal_next(eye, state, timeout=1.0):
    end = time.monotonic() + timeout
    c = eye.cal_poll()
    while c.state == state and time.monotonic() < end:
        time.sleep(0.001)
        c = eye.cal_poll()
    return c


def test_calibration_keep_and_discard(eye):
    for bad in ("calibrate", 1, ye.Backend.EYELINK):
        with pytest.raises(TypeError, match=r"^what: expected ysp\.eye\.CalWhat, got "):
            eye.cal_start(bad)
    c, targets = cal_run(eye, ye.CalWhat.CALIBRATE)
    assert c.state is ye.CalState.RESULT and c.what is ye.CalWhat.CALIBRATE and c.result == 0
    assert len(targets) == 5 and (960.0, 540.0) in targets
    st = ye.fake_state()
    assert st["accepts"] == 5 and st["cal_applied"] == 0 and st["cal_discards"] == 0
    eye.cal_accept()   # keep: Enter at the result screen
    c = cal_next(eye, ye.CalState.RESULT)
    assert c.state == ye.CalState.DONE and ye.fake_state()["cal_applied"] == 1
    c, targets = cal_run(eye, ye.CalWhat.VALIDATE)
    assert c.state == ye.CalState.RESULT and len(targets) == 5
    assert abs(c.err_mean - 0.35) < 1e-6 and abs(c.err_max - 0.81) < 1e-6 and "GOOD" in c.message
    eye.cal_stop()   # discard: Escape
    c = cal_next(eye, ye.CalState.RESULT)
    assert c.state == ye.CalState.ABORTED and abs(c.err_mean - 0.35) < 1e-6
    st = ye.fake_state()
    assert st["cal_applied"] == 1 and st["cal_discards"] == 1


def test_calibration_drift_and_stop(eye):
    c, targets = cal_run(eye, ye.CalWhat.DRIFT, 960, 540)
    assert c.state == ye.CalState.RESULT and targets == [(960.0, 540.0)]
    assert abs(c.err_mean - 0.11) < 1e-6 and ye.fake_state()["applies"] == 0
    eye.cal_accept()
    assert cal_next(eye, ye.CalState.RESULT).state == ye.CalState.DONE
    assert ye.fake_state()["applies"] == 1
    c, targets = cal_run(eye, ye.CalWhat.CALIBRATE, accept_all=False)
    assert c.state == ye.CalState.ABORTED and c.result == 27 and len(targets) == 2
    eye.cal_key(27)
    with pytest.raises(ValueError):
        eye.cal_key(0)


def test_lost_and_back(eye):
    eye.record_start()
    assert wait_for(lambda: eye.newest() is not None)
    ye.fake_set(link_down=1)
    assert wait_for(lambda: eye.state == ye.State.LOST, 2.0), eye.state
    assert eye.record_state == ye.RecordState.OFF
    with pytest.raises(ye.Error) as ex:
        eye.record_start(0.5)
    assert ex.value.args[1] == ye.ErrorCode.STATE
    ye.fake_set(link_down=0)
    assert eye.wait_running(3.0), eye.error
    assert eye.stats()["opens"] >= 2
    eye.record_start()   # the caller starts the recording again
    assert eye.record_state == ye.RecordState.ON


def test_not_running():
    ye.fake_set(link_down=1)
    eye = open_fake()
    assert eye.wait_running(0.3) is False and eye.state == ye.State.OPENING
    eye.close()
    st = ye.fake_state()
    assert st["open_calls"] >= 1 and st["open_calls"] == st["closes"], st   # every failed open closed
    ye.fake_reset(wrong_link=1)
    eye = open_fake()
    with pytest.raises(ye.Error) as ex:
        eye.wait_running(3.0)
    # the connect's reason, not a 50 ms slice's TIMEOUT message (ysp/eye.h 0.12.0)
    assert "link version does not match" in ex.value.args[0], ex.value.args
    assert ex.value.args[1] is ye.ErrorCode.STATE
    assert eye.state == ye.State.FAILED
    assert "link version does not match" in eye.error, eye.error
    eye.close()


def test_wait_running_gil_after_a_slice():
    # ysp-eye 0.11.0.1: wait_running() waits in 50 ms slices and takes the
    # GIL back after each. It picked the last slice by a clock read after
    # the slice, which counted the wait for the GIL: another thread that
    # held the GIL past the wait's end made it return False for a tracker
    # that ran meanwhile. Here the connect blocks 0.2 s, the first slice
    # (0 to 50 ms) sees OPENING, and a thread holds the GIL from the call
    # until 0.6 s. The wait is 0.12 s.
    ye.fake_reset(open_block_ms=200)
    eye = open_fake()
    start, seen, until = threading.Event(), {}, [0.0]

    def run():
        start.wait()
        while ye.now() < until[0]:
            pass
        seen["state"] = eye.state
    th = threading.Thread(target=run)
    th.start()
    old = sys.getswitchinterval()
    sys.setswitchinterval(5.0)
    try:
        until[0] = ye.now() + 0.6
        start.set()
        ok = eye.wait_running(0.12)
        t_back = ye.now()
    finally:
        sys.setswitchinterval(old)
        th.join()
    try:
        # the scene happened: the tracker ran while the caller waited for the GIL
        assert seen["state"] == ye.State.RUNNING and t_back >= until[0], (seen, t_back - until[0])
        assert ok, eye.error
    finally:
        eye.close()


def test_close_during_opening():
    ye.fake_reset(open_block_ms=600)
    eye = open_fake()
    time.sleep(0.1)
    assert eye.state == ye.State.OPENING
    t0 = time.monotonic()
    eye.close()   # waits for the connect in progress, then closes its link
    dt = time.monotonic() - t0
    assert 0.3 <= dt <= 3.0, dt
    assert eye.state == ye.State.CLOSED
    st = ye.fake_state()
    assert st["lib_alive"] == 0 and st["connected"] == 0 and st["open_calls"] == st["closes"] == 1


def test_close_from_another_thread_while_waiting(eye):
    import threading
    out = []
    th = threading.Thread(target=lambda: out.append(eye.wait(5.0)))
    th.start()
    time.sleep(0.1)
    t0 = time.monotonic()
    eye.close()
    th.join(3.0)
    assert not th.is_alive() and time.monotonic() - t0 < 1.0
    assert out == [[]]


def test_map_time(eye):
    eye.record_start()
    assert wait_for(lambda: eye.stats()["bracket"]["ready"] and eye.newest() is not None, 3.0)
    s = eye.newest()
    t = eye.map_time(s.dev_ns)
    assert t is not None and abs(t - s.t) < 0.002


def test_seconds_rules(eye):
    with pytest.raises(ValueError):
        eye.wait_running(-1)
    with pytest.raises(ValueError):
        eye.wait(float("nan"))
    assert eye.wait_running(math.inf)


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="Linux scheduling")
def test_realtime_guard():
    # The reader elevates itself (no no_elevate here); the connect runs on
    # the header's helper under its seccomp filter, which the binding must
    # leave intact: the open's SCHED_RR request fails, the library's thread
    # runs SCHED_OTHER, and only the reader runs real-time (CLAUDE.md, "Linux
    # real-time priority").
    import resource
    grant = resource.getrlimit(resource.RLIMIT_RTPRIO)[1]
    ye.fake_reset(lib_thread_rt=1)   # the library's thread asks for SCHED_RR itself
    eye = ye.Tracker(ye.Backend.EYELINK, fake=True)
    try:
        assert eye.wait_running(3.0), eye.error
        st, fk = eye.stats(), ye.fake_state()
        assert st["rt_filter"] is True
        assert fk["open_policy"] == os.SCHED_OTHER and fk["lib_policy0"] == os.SCHED_OTHER
        assert wait_for(lambda: ye.fake_state()["lib_policy"] == os.SCHED_OTHER, 1.0)
        rt = []
        for tid in os.listdir("/proc/self/task"):
            try:
                pol = os.sched_getscheduler(int(tid))
            except OSError:
                continue
            if pol in (os.SCHED_FIFO, os.SCHED_RR):
                rt.append((int(tid), pol))
        if grant > 0:
            assert fk["rt_errno"] != 0, "the open's SCHED_RR request went through"
            assert len(rt) == 1 and rt[0][1] == os.SCHED_FIFO, rt   # the reader alone
        else:
            assert rt == []
    finally:
        eye.close()


def test_close_at_exit(tmp_path):
    # no close(): the atexit hook stops the recording, closes the tracker's
    # file and the link before the interpreter ends
    script = textwrap.dedent("""
        import atexit, sys
        def after():   # registered first, so it runs after ysp.eye's hook
            st = sys.modules["ysp.eye"].fake_state()
            print("AFTER", st["connected"], st["recording"], st["file_open"], st["lib_alive"], st["file_closes"])
        atexit.register(after)
        import ysp.eye as ye
        eye = ye.Tracker(ye.Backend.EYELINK, fake=True, no_elevate=True)
        assert eye.wait_running(3.0)
        eye.file_open("EXIT.edf")
        eye.record_start()
        st = ye.fake_state()
        print("BEFORE", st["connected"], st["recording"], st["file_open"])
    """)
    r = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    assert "BEFORE 1 1 1" in r.stdout, r.stdout
    assert "AFTER 0 0 0 0 1" in r.stdout, r.stdout


def test_close_ends_wait_running_on_another_thread():
    import threading
    ye.fake_set(link_down=1)   # never RUNNING
    eye = open_fake()
    out = []

    def waiter():
        try:
            out.append(eye.wait_running(math.inf))
        except ye.Closed as ex:
            out.append(ex)

    th = threading.Thread(target=waiter)
    th.start()
    time.sleep(0.2)
    t0 = time.monotonic()
    eye.close()
    th.join(3.0)
    assert not th.is_alive() and time.monotonic() - t0 < 1.0
    assert len(out) == 1 and isinstance(out[0], ye.Closed)


@pytest.mark.parametrize("call", ["wait_running", "wait"])
def test_exit_with_a_daemon_thread_in_wait_running(call):
    # the exit's close must end a wait(inf) or wait_running(inf) on a daemon
    # thread, and the wait must not return: a Closed traceback printed while
    # the interpreter finalizes once aborted the exit (macOS CI, 2026-12-15:
    # "Fatal Python error: _enter_buffered_busy"), and here it was printed
    # on each run
    script = textwrap.dedent("""
        import threading, time
        import ysp.eye as ye
        ye.fake_set(link_down=1)
        eye = ye.Tracker(ye.Backend.EYELINK, fake=True, no_elevate=True, retry=0.1)
        def waiter():
            eye.%s(float("inf"))
            print("RETURNED", flush=True)
        threading.Thread(target=waiter, daemon=True).start()
        time.sleep(0.2)
        print("EXITING")
    """ % call)
    t0 = time.monotonic()
    r = subprocess.run([sys.executable, "-c", script], capture_output=True, text=True, timeout=30)
    assert r.returncode == 0, r.stderr
    assert "EXITING" in r.stdout and time.monotonic() - t0 < 10
    assert "RETURNED" not in r.stdout and r.stderr == "", r.stderr


@pytest.mark.skipif(not hasattr(__import__("signal"), "setitimer"), reason="POSIX timer signals")
@pytest.mark.parametrize("call", ["wait", "wait_running"])
def test_close_from_a_signal_handler(call):
    # the handler runs inside the wait's signal check; close() there must not
    # wait for the wait's own count
    import signal
    ye.fake_set(link_down=1)
    eye = open_fake()
    old = signal.signal(signal.SIGALRM, lambda *a: eye.close())
    try:
        signal.setitimer(signal.ITIMER_REAL, 0.2)
        t0 = time.monotonic()
        if call == "wait":
            assert eye.wait(5.0) == []
        else:
            with pytest.raises(ye.Closed):
                eye.wait_running(5.0)
        assert time.monotonic() - t0 < 2.0
        assert not eye.is_open
    finally:
        signal.setitimer(signal.ITIMER_REAL, 0)
        signal.signal(signal.SIGALRM, old)


def test_reentrant_clear_and_samples():
    # a finalizer that the GC runs inside events() or samples() (on an
    # allocation, CPython before 3.12) calls clear() and samples(): it must
    # get Error, and the queue must stay whole
    import gc
    eye = open_fake(gaze_events=True, queue=1 << 16)
    assert eye.wait_running(3.0), eye.error
    seen = {"busy": 0, "calls": 0}

    class Bomb:
        def __init__(self):
            self.me = self   # a cycle: only the GC frees it

        def __del__(self):
            seen["calls"] += 1
            for fn in (eye.clear, eye.samples):
                try:
                    fn()
                except ye.Error:
                    seen["busy"] += 1
            Bomb()   # the next collection has one too

    eye.record_start()
    old = gc.get_threshold()
    Bomb()
    gc.set_threshold(1)
    try:
        taken = 0
        end = time.monotonic() + 1.0
        while time.monotonic() < end:
            taken += len(eye.events())
            eye.samples()
            time.sleep(0.01)
    finally:
        gc.set_threshold(*old)
        gc.collect()
    eye.record_stop()
    st = eye.stats()
    assert st["queue_dropped"] == 0 and 0 <= st["queued"] <= st["queue_capacity"], st
    assert taken > 0 and seen["calls"] > 0
    if sys.version_info < (3, 12):   # 3.12 runs the GC at the eval breaker only
        assert seen["busy"] > 0, seen
    eye.close()


def test_integer_arguments_are_range_checked():
    for kw in ({"device": -1}, {"device": 2**32}, {"stream": 2**32 + 1024}, {"queue": 2**40},
               {"queue": -1}, {"port": 70000}, {"port": -1}):
        with pytest.raises(ValueError):
            open_fake(**kw)
    with pytest.raises(TypeError):
        open_fake(device=1.5)
    eye = open_fake(device=2**32 - 1, stream=None, queue=None)
    assert eye.device == 2**32 - 1 and eye.stats()["stream_capacity"] == 16384
    assert eye.wait_running(3.0), eye.error
    assert eye.command("x = 1", timeout=None) == "ok x = 1"   # None: the default
    eye.record_start(None)
    eye.record_stop(timeout=None)
    eye.close()
