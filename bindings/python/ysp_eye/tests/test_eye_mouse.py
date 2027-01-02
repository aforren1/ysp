"""Tests for ysp.eye's mouse emulation (Backend.MOUSE): the feed, the
knobs, samples, events, the calibration, marks and the errors, through the
reader thread on the real clock. No tracker, no library.
tests/adapt/eye_mouse_test.c checks the exact times on a test clock."""
import math
import time

import pytest

import ysp.eye as ye
import ysp.input as yin


def wait_for(pred, timeout=3.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.002)
    return pred()


def open_mouse(**kw):
    kw.setdefault("screen", (1024, 768))
    kw.setdefault("no_elevate", True)
    t = ye.Tracker(ye.Backend.MOUSE, **kw)
    assert t.wait_running(2.0), t.error
    return t


def test_open_info_source():
    with open_mouse() as eye:
        assert eye.backend is ye.Backend.MOUSE
        info = eye.info()
        assert info["units"] == ye.Units.SCREEN_PX and info["pupil_unit"] == ye.PupilUnit.MM
        assert info["rate_hz"] == 1000 and info["eyes"] == ye.Eye.BOTH and info["calibration"]
        assert info["model"] == "mouse emulation, 1000 Hz"
        src = eye.source()
        assert src["tier"] == yin.Tier.SIM and "mouse emulation" in src["note"]


def test_samples_hold_the_newest_feed():
    with open_mouse(mouse={"rate_hz": 500, "eyes": ye.Eye.LEFT}) as eye:
        t0 = ye.now()
        assert eye.newest() is None or not (eye.newest().flags & ye.SampleFlag.LEFT)   # no feed yet
        eye.mouse_feed(100.0, 200.0)
        time.sleep(0.4)
        s = eye.newest()
        assert s.flags & ye.SampleFlag.LEFT and not (s.flags & ye.SampleFlag.RIGHT)
        assert type(s.flags) is ye.SampleFlag   # a scalar result is the member
        assert (s.x_left, s.y_left) == (100.0, 200.0) and math.isnan(s.x_right)
        assert s.pupil_left == 4.0 and s.ppd_x == 36.0 and math.isnan(s.q_left)
        cols = eye.samples()
        assert set(cols["flags"]) <= {0, 1} and all(type(f) is int for f in cols["flags"])   # plain numbers
        n = len(cols["t"])
        # 500 Hz over the time that passed: a macOS runner stretched the
        # 0.4 s sleep (263 samples against a fixed 260); 25 more for the
        # samples between RUNNING and t0
        assert 150 <= n <= 500 * (ye.now() - t0) + 25, n
        dev = list(cols["dev_ns"])
        assert all(b - a == 2000000 for a, b in zip(dev, dev[1:])), "not 500 Hz on the device clock"
        assert 0.0 <= ye.now() - s.t < 0.05


def test_events_saccade_and_blink():
    with open_mouse() as eye:
        eye.mouse_feed(100.0, 100.0)
        time.sleep(0.2)
        eye.mouse_feed(600.0, 100.0)   # a jump: a saccade
        time.sleep(0.2)
        tb = ye.now()
        eye.mouse_feed(float("nan"), float("nan"), tb, blink=True)
        tb_in = ye.now()
        time.sleep(0.15)
        te = ye.now()
        eye.mouse_feed(600.0, 100.0, te)
        te_in = ye.now()
        time.sleep(0.15)
        evs = eye.events()
        sacc = [e for e in evs if e.control == ye.EyeControl.SACCADE]
        blink = [e for e in evs if e.control == ye.EyeControl.BLINK]
        assert [e.type for e in sacc] == [yin.EventType.PRESS, yin.EventType.RELEASE], evs
        assert sacc[0].x == 100.0 and sacc[1].x == 600.0 and sacc[1].value > 30.0
        assert [e.type for e in blink] == [yin.EventType.PRESS, yin.EventType.RELEASE], evs
        # the blink spans the two feeds' times to the 1 ms sample grid; the
        # span itself is the runner's sleep (a macOS runner slept 184 ms for
        # 150), so the check is against the times fed, not against 150 ms.
        # Samples go on between the clock's reading and the feed, and a feed
        # does not change one already sent: each edge is late by up to that
        # gap
        assert te - tb >= 0.15
        span = blink[1].t - blink[0].t
        assert te - tb_in - 0.003 < span < te_in - tb + 0.003, (span, tb_in - tb, te - tb, te_in - te)
        # the detector's events are for both eyes; PROXIMITY per eye: found at
        # the first feed, lost at the blink, found after it
        assert all(e.kind == yin.Kind.EYE and (e.code == ye.Eye.BOTH or e.type == yin.EventType.PROXIMITY) for e in evs)
        for eye_code in (ye.Eye.LEFT, ye.Eye.RIGHT):
            assert [e.value for e in evs if e.type == yin.EventType.PROXIMITY and e.code == eye_code] == [1.0, 0.0, 1.0]


def run_cal(eye, what, x=0.0, y=0.0, hold=0.15, timeout=10.0):
    eye.cal_start(what, x, y)
    seen, targets = 0, []
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        c = eye.cal_poll()
        if c.state in (ye.CalState.RESULT, ye.CalState.DONE, ye.CalState.FAILED, ye.CalState.ABORTED):
            return c, targets
        if c.visible and c.target_seq != seen:
            seen = c.target_seq
            targets.append((c.x, c.y))
            eye.mouse_feed(c.x, c.y)   # look at it
            time.sleep(hold)           # longer than the 100 ms the target's gaze comes from
            eye.cal_accept()
        time.sleep(0.002)
    raise AssertionError("the calibration did not end: %r" % (eye.cal_poll(),))


def test_calibration_removes_the_offset():
    with open_mouse(mouse={"offset_x": 30.0, "offset_y": -20.0}) as eye:
        c, targets = run_cal(eye, ye.CalWhat.CALIBRATE)
        assert c.state == ye.CalState.RESULT and c.result == 0 and c.err_mean < 0.01 and c.err_max < 0.01
        assert len(targets) == 9 and targets[0] == (512.0, 384.0)
        assert "OFFSET 30.0,-20.0" in c.message
        eye.cal_accept()
        assert wait_for(lambda: eye.cal_poll().state == ye.CalState.DONE)
        eye.mouse_feed(300.0, 300.0)
        time.sleep(0.05)
        s = eye.newest()
        assert (s.x_left, s.y_left) == (300.0, 300.0)
        # a validation under the kept correction, then a drift check discarded
        c, _ = run_cal(eye, ye.CalWhat.VALIDATE)
        assert c.state == ye.CalState.RESULT and c.result == 0 and c.err_max < 0.01
        eye.cal_stop()
        assert wait_for(lambda: eye.cal_poll().state == ye.CalState.ABORTED)
        c, targets = run_cal(eye, ye.CalWhat.DRIFT, 512, 384)
        assert c.state == ye.CalState.RESULT and targets == [(512.0, 384.0)] and math.isnan(c.err_max)
        eye.cal_stop()


def test_calibration_reflects_the_noise():
    with open_mouse(mouse={"noise_px": 60.0, "seed": 7}) as eye:
        c, _ = run_cal(eye, ye.CalWhat.CALIBRATE)
        # 60 px SD over 100 samples: the mean is off by about 6 px, 0.2 deg
        assert c.state == ye.CalState.RESULT and 0.02 < c.err_mean < 1.0, c.message
        eye.cal_stop()


def test_marks_commands_files_record():
    with open_mouse(mouse={"clock_offset": 5.0, "drift_ppm": 100.0}) as eye:
        eye.mouse_feed(10.0, 10.0)
        assert eye.mark("TRIAL 1") >= 1
        assert eye.command("calibration_type = HV9") == "ignored by the mouse emulation"
        # a Pupil Core notification (0.7.0): checked, logged, ignored
        assert eye.pupil_core_notify("ysp.x") is None
        assert eye.pupil_core_notify("ysp.x", b"\x81\xa1n\x01") is None
        assert eye.pupil_core_notify("ysp.x", bytearray(b"\x80")) is None   # any buffer
        for subject, payload in (("a b", None), ("ysp.x", b"\x91\x01"), ("ysp.x", b"\x81\xa7subject\xa1x"),
                                 ("ysp.x", b"\x81\xa1b\xc5\x03\xfb" + bytes(1019))):
            with pytest.raises(ye.Error) as ex:
                eye.pupil_core_notify(subject, payload)
            assert ex.value.args[1] == ye.ErrorCode.ARG
        with pytest.raises(TypeError):
            eye.pupil_core_notify("ysp.x", "not bytes")
        with pytest.raises(ye.Error) as ex:
            eye.file_open("S01")
        assert ex.value.args[1] == ye.ErrorCode.NA
        eye.record_start()
        assert eye.record_state == ye.RecordState.ON
        eye.record_stop()
        assert wait_for(lambda: eye.stats()["marks"] == 1)
        time.sleep(0.1)
        s = eye.newest()
        # the device clock runs 5 s ahead; the map gives the sample's time back
        assert abs((s.dev_ns - s.t_ns) - 5_000_000_000) < 2_000_000
        assert abs(eye.map_time(s.dev_ns) - s.t) < 1e-3


def test_cal_shown():
    with open_mouse() as eye:
        with pytest.raises(ValueError):
            eye.cal_shown(0, ye.now())
        with pytest.raises(ValueError):
            eye.cal_shown(1, -1.0)
        with pytest.raises(ValueError):
            eye.cal_shown(1 << 32, ye.now())
        assert eye.cal_shown(1, ye.now()) is False          # no procedure
        eye.cal_start(ye.CalWhat.CALIBRATE)
        assert wait_for(lambda: eye.cal_poll().visible)
        c = eye.cal_poll()
        assert eye.cal_shown(c.target_seq + 1, ye.now()) is False   # not up yet
        assert eye.cal_shown(c.target_seq, ye.now()) is True
        eye.mouse_feed(c.x, c.y)
        time.sleep(0.15)
        eye.cal_accept()
        assert wait_for(lambda: eye.cal_poll().target_seq == c.target_seq + 1)
        assert eye.cal_shown(c.target_seq, ye.now()) is False       # moved on
        eye.cal_stop()
    ye.fake_reset()
    eye = ye.Tracker(ye.Backend.EYELINK, fake=True, no_elevate=True)
    try:
        assert eye.cal_shown(1, ye.now()) is False          # EyeLink takes it into the record
    finally:
        eye.close()
    with pytest.raises(ye.Closed):
        eye.cal_shown(1, ye.now())


def test_errors():
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.MOUSE, mouse={"rate": 500})          # no such knob
    for bad in ("left", 0, ye.SampleFlag.LEFT):   # the Eye member only
        with pytest.raises(TypeError, match=r"^mouse\['eyes'\]: expected ysp\.eye\.Eye, got "):
            ye.Tracker(ye.Backend.MOUSE, mouse={"eyes": bad})
    with pytest.raises(TypeError):
        ye.Tracker(ye.Backend.MOUSE, mouse=[1, 2])
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.EYELINK, fake=True, mouse={})        # knobs for another backend
    with pytest.raises(ye.Error) as ex:
        ye.Tracker(ye.Backend.MOUSE, mouse={"rate_hz": 5000})
    assert ex.value.args[1] == ye.ErrorCode.ARG and "rate_hz" in ex.value.args[0]
    with pytest.raises(ye.Error):
        ye.Tracker(ye.Backend.MOUSE, mouse={"dropout": 2.0})
    # a value that converts to 0 would run with the knob's default
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.MOUSE, mouse={"ppd": 1e-50})
    with pytest.raises(ValueError):
        ye.Tracker(ye.Backend.MOUSE, mouse={"vel_window": 1e-12})
    eye = open_mouse()
    with pytest.raises(ye.Error) as ex:
        eye.mouse_feed(float("nan"), 1.0)                 # a position must be finite
    assert ex.value.args[1] == ye.ErrorCode.ARG
    eye.mouse_feed(float("nan"), float("nan"), lost=True)
    with pytest.raises(ValueError):
        eye.mouse_feed(1.0, 1.0, t=-1.0)
    eye.cal_key(13)   # queued as for any backend; the emulation ignores keys
    eye.close()
    with pytest.raises(ye.Closed):
        eye.mouse_feed(1.0, 1.0)


def test_feed_on_another_backend():
    ye.fake_reset()
    eye = ye.Tracker(ye.Backend.EYELINK, fake=True, no_elevate=True)
    try:
        with pytest.raises(ye.Error) as ex:
            eye.mouse_feed(1.0, 1.0)
        assert ex.value.args[1] == ye.ErrorCode.NA
    finally:
        eye.close()
