"""Tests for ysp.eye's Pupil Labs backends against tests/eye's mocks: the
Neon Companion app's real-time API (standard library only) and Pupil
Capture's network API (pyzmq and msgpack, real libzmq). tests/eye's
run_pupil_tests.py compares every value with the mocks' logs through the C
API; these check the binding's path: open, RUNNING, samples without a
recording, units, marks, recording, commands and Capture's calibration.

They skip without the repository checkout (an installed wheel alone), on
Windows (as the C mock runs), and, for Core, when neither this interpreter
has pyzmq and msgpack nor uv is on PATH to provide them."""
import json
import os
import shutil
import signal
import subprocess
import sys
import time

import pytest

import ysp.eye as ye
import ysp.input as yin

HERE = os.path.dirname(os.path.abspath(__file__))
MOCKS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "..", "tests", "eye"))

pytestmark = [
    pytest.mark.skipif(not os.path.exists(os.path.join(MOCKS, "mock_neon.py")), reason="no tests/eye checkout"),
    pytest.mark.skipif(os.name != "posix", reason="the Pupil mock runs skip on Windows, as in ctest"),
]


def start_mock(cmd, log):
    # its own process group: killing uv alone would leave the mock running
    p = subprocess.Popen(cmd + ["--log", log], stdout=subprocess.PIPE, text=True, start_new_session=True)
    line = p.stdout.readline()
    if not line:
        p.wait(5)
        p.stdout.close()
        pytest.skip("the mock did not start: %r" % (cmd,))
    return p, json.loads(line)


def stop(p):
    try:
        os.killpg(p.pid, signal.SIGKILL)
    except ProcessLookupError:
        pass
    p.wait()
    p.stdout.close()


def jsonl(path):
    with open(path) as f:
        return [json.loads(x) for x in f if x.strip()]


def wait_for(pred, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.01)
    return pred()


def core_python():
    try:
        import msgpack  # noqa: F401
        import zmq  # noqa: F401
        return [sys.executable]
    except ImportError:
        pass
    if shutil.which("uv"):
        return ["uv", "run", "--no-project", "--python", "3.12", "--with", "pyzmq", "--with", "msgpack", "python"]
    return None


@pytest.fixture
def neon(tmp_path):
    log = str(tmp_path / "neon.jsonl")
    p, ports = start_mock([sys.executable, "-I", os.path.join(MOCKS, "mock_neon.py"), "--duration", "60",
                           "--gaze-format", "105"], log)
    yield ports, log
    stop(p)


def test_neon(neon):
    ports, log = neon
    with ye.Tracker(ye.Backend.PUPIL_NEON, address="127.0.0.1", port=ports["http"], no_elevate=True, device=4) as eye:
        assert eye.wait_running(10.0), eye.error
        info = eye.info()
        assert info["units"] == ye.Units.SCENE_PX and (info["scene_w"], info["scene_h"]) == (1600, 1200)
        assert not info["calibration"]
        assert info["serial"] == "MOCK-MODULE-1"   # the mock's module serial
        # Pupil devices send samples without a recording
        assert wait_for(lambda: eye.newest() is not None, 5.0)
        # a count, not a sleep: the mock sends 200 a second but does not
        # catch up when late, and under Rosetta on a loaded macOS runner it
        # sent 43 in a 0.5 s sleep. The deadline still fails a stalled feed
        assert wait_for(lambda: eye.stats()["stream_pending"] > 50, 10.0), eye.stats()["stream_pending"]
        s = eye.newest()
        assert s.flags & ye.SampleFlag.LEFT and 0 <= s.x_left <= 1600
        assert 0.0 <= ye.now() - s.t < 0.5
        cols = eye.samples()
        assert len(cols["t"]) > 50
        seq = list(cols["seq"])
        assert seq == list(range(seq[0], seq[0] + len(seq)))
        eye.record_start()
        k = eye.mark("TRIAL_1")
        assert k >= 1
        with pytest.raises(ye.Error) as ex:
            eye.cal_start(ye.CalWhat.CALIBRATE)
        assert ex.value.args[1] == ye.ErrorCode.NA
        with pytest.raises(ye.Error) as ex:
            eye.command("v")
        assert ex.value.args[1] == ye.ErrorCode.NA
        assert wait_for(lambda: any(r.get("kind") == "event" and r.get("name") == "TRIAL_1" for r in jsonl(log)), 3.0)
        eye.record_stop()
        ev = eye.wait(1.0)
        assert all(e.device == 4 and e.kind == yin.Kind.EYE for e in ev)
    paths = [r["path"] for r in jsonl(log) if r.get("kind") == "http"]
    assert "/api/recording:start" in paths and "/api/recording:stop_and_save" in paths


def test_neon_serial(neon):
    ports, _ = neon
    with ye.Tracker(ye.Backend.PUPIL_NEON, address="127.0.0.1", port=ports["http"], no_elevate=True,
                    serial="MOCK-MODULE-1") as eye:
        assert eye.wait_running(10.0), eye.error
        assert eye.info()["serial"] == "MOCK-MODULE-1"
    # another unit at the address: FAILED before a sample, no retry
    with ye.Tracker(ye.Backend.PUPIL_NEON, address="127.0.0.1", port=ports["http"], no_elevate=True,
                    serial="MOCK-MODULE-2") as eye:
        with pytest.raises(ye.Error, match="MOCK-MODULE-1"):
            eye.wait_running(10.0)
        assert eye.state == ye.State.FAILED
        assert eye.newest() is None
    with pytest.raises(ye.Error, match="63"):
        ye.Tracker(ye.Backend.PUPIL_NEON, address="127.0.0.1", port=ports["http"], no_elevate=True, serial="S" * 64)


def test_neon_lost(tmp_path):
    log = str(tmp_path / "neon.jsonl")
    p, ports = start_mock([sys.executable, "-I", os.path.join(MOCKS, "mock_neon.py"), "--duration", "60"], log)
    try:
        eye = ye.Tracker(ye.Backend.PUPIL_NEON, address="127.0.0.1", port=ports["http"], no_elevate=True, silent=0.5)
        assert eye.wait_running(10.0), eye.error
        assert wait_for(lambda: eye.newest() is not None, 5.0)
        stop(p)
        assert wait_for(lambda: eye.state in (ye.State.LOST, ye.State.OPENING), 5.0), eye.state
        t0 = time.monotonic()
        eye.close()
        assert time.monotonic() - t0 < 5.0
    finally:
        stop(p)


def test_core(tmp_path):
    py = core_python()
    if py is None:
        pytest.skip("no pyzmq and msgpack here, and no uv to provide them")
    log = str(tmp_path / "core.jsonl")
    p, ports = start_mock(py + ["-I", os.path.join(MOCKS, "mock_pupil_core.py"), "--duration", "60"], log)
    try:
        with ye.Tracker(ye.Backend.PUPIL_CORE, port=ports["rep_port"], no_elevate=True) as eye:
            assert eye.wait_running(10.0), eye.error
            assert eye.info()["units"] == ye.Units.SCENE_NORM
            assert wait_for(lambda: eye.newest() is not None, 5.0)
            s = eye.newest()
            assert (s.flags & (ye.SampleFlag.LEFT | ye.SampleFlag.RIGHT)) and 0.0 <= ye.now() - s.t < 0.5
            assert eye.command("v") == "3.5.1"
            with pytest.raises(ye.Error) as ex:
                eye.command("nonsense")
            assert ex.value.args[1] == ye.ErrorCode.TRACKER
            # Capture applies a calibration that succeeded: DONE, no RESULT
            eye.cal_start(ye.CalWhat.CALIBRATE)
            end = time.monotonic() + 5.0
            c = eye.cal_poll()
            while c.state not in (ye.CalState.DONE, ye.CalState.FAILED, ye.CalState.ABORTED) and time.monotonic() < end:
                assert c.state != ye.CalState.RESULT and not c.visible
                time.sleep(0.01)
                c = eye.cal_poll()
            assert c.state == ye.CalState.DONE, c
            # cal_start() queues: Capture's refusal of a drift check comes
            # back as CAL_FAILED, with the code in stats()["last_result"]
            eye.cal_start(ye.CalWhat.DRIFT, 0.5, 0.5)
            assert wait_for(lambda: eye.cal_poll().state == ye.CalState.FAILED, 2.0), eye.cal_poll()
            assert eye.stats()["last_result"] == ye.ErrorCode.NA
            eye.mark("TRIAL_1")
            assert wait_for(lambda: any(r.get("kind") == "annotation" and r["payload"].get("label") == "TRIAL_1"
                                        for r in jsonl(log)), 3.0)
            # a count with a deadline, as in test_neon: this mock does not
            # catch up when late either
            assert wait_for(lambda: eye.stats()["stream_pending"] > 20, 10.0), eye.stats()["stream_pending"]
            cols = eye.samples()
            assert len(cols["t"]) > 20
    finally:
        stop(p)
