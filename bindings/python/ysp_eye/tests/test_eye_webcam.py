"""Tests for ysp.eye's webcam backend (Backend.WEBCAM): cam=, cam_feed(),
cam_stats() and cam_lost().

The first part needs nothing: the arguments, and cam_feed()'s buffer checks
on a mouse emulation, which refuses the frame only after the binding took
it (ErrorCode.NA). The second part runs the backend on ONNX Runtime, the
models and the face clip of tools/vendor_eye_cam.py --write --test-data; it
skips when any of them is missing, and fails instead with
YSP_EYE_CAM_REQUIRE=1 (the CI job that vendors them). Paths: the
environment's YSP_ONNXRUNTIME_PATH, YSP_EYE_CAM_MODELS and YSP_EYE_CAM_DATA,
else the checkout's third_party/. tests/adapt/eye_cam_test.c checks the
pipeline's numbers; this file checks what the binding adds: the pixels it
passes, the times, the counters and the lifetime."""
import math
import os
import sys
import time

import pytest

import ysp.eye as ye

np = pytest.importorskip("numpy")

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
PLATFORM = {"win32": "win_x64", "darwin": "osx_arm64"}.get(sys.platform, "linux_x64")
ORT_NAME = {"win32": "onnxruntime.dll", "darwin": "libonnxruntime.dylib"}.get(sys.platform, "libonnxruntime.so")


def _path(env, *rel):
    p = os.environ.get(env)
    return p if p else os.path.join(REPO, "third_party", *rel)


ORT = _path("YSP_ONNXRUNTIME_PATH", "onnxruntime", PLATFORM, ORT_NAME)
MODELS = _path("YSP_EYE_CAM_MODELS", "eye_cam", "models")
DATA = _path("YSP_EYE_CAM_DATA", "eye_cam", "testdata")


def wait_for(pred, timeout=5.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if pred():
            return True
        time.sleep(0.005)
    return pred()


def frame(h=48, w=64, c=3, seed=0):
    return np.random.default_rng(seed).integers(0, 256, (h, w, c), dtype=np.uint8)


# ---- no runtime -------------------------------------------------------------------------


def test_backend_and_pixel_format():
    assert ye.Backend.WEBCAM == 5 and ye.Backend.WEBCAM.name == "WEBCAM"
    assert [(m.name, int(m)) for m in ye.PixelFormat] == [("RGB24", 1), ("BGR24", 2), ("RGBA32", 3), ("BGRA32", 4)]


def test_cam_arguments():
    with pytest.raises(ValueError, match="only with Backend.WEBCAM"):
        ye.Tracker(ye.Backend.MOUSE, screen=(800, 600), cam={})
    bad = [({"model": "x"}, ValueError, "no setting 'model'"),
           ([("model_dir", "x")], TypeError, "a dict"),
           ({"image_mode": 1}, TypeError, "image_mode"),
           ({"cpus": "12"}, TypeError, "cpus"),
           ({"cpus": [1024]}, ValueError, "cpus"),
           ({"cpus": [-1]}, ValueError, "cpus"),
           ({"cpus": [1.0]}, ValueError, "cpus"),
           ({"settle": -1.0}, ValueError, "settle"),
           ({"capture": float("nan")}, ValueError, "capture"),
           ({"threads": 2.0}, TypeError, "threads"),
           ({"workers": True}, TypeError, "workers"),
           ({"ppd": 1e-50}, ValueError, "ppd"),
           ({"model_dir": 3}, TypeError, "PathLike")]
    for cam, exc, msg in bad:
        with pytest.raises(exc, match=msg):
            ye.Tracker(ye.Backend.WEBCAM, screen=(800, 600), cam=cam)
    # the header's own checks come before the runtime's load
    with pytest.raises(ye.Error, match="screen_w"):
        ye.Tracker(ye.Backend.WEBCAM, cam={"model_dir": "."})
    for cam in ({"threads": 65}, {"workers": 3}, {"max_w": 8}, {"max_rows": 8193}, {"max_w": 2**40}):
        with pytest.raises(ye.Error, match="desc.cam"):
            ye.Tracker(ye.Backend.WEBCAM, screen=(800, 600), cam=dict(cam, model_dir="."))


def test_no_runtime():
    with pytest.raises(ye.Error, match="onnxruntime|ONNX Runtime") as ex:
        ye.Tracker(ye.Backend.WEBCAM, screen=(800, 600), lib_path=os.path.join(REPO, "no", "such", ORT_NAME),
                   cam={"model_dir": "."})
    assert ex.value.args[1] is ye.ErrorCode.ARG


@pytest.fixture
def mouse():
    t = ye.Tracker(ye.Backend.MOUSE, screen=(800, 600), no_elevate=True)
    yield t
    t.close()


def test_feed_takes_buffers(mouse):
    f = frame()
    # rows of tight pixels are read in place, any other view is copied, so every view goes in
    good = [f, frame(c=4), memoryview(f.tobytes()).cast("B", f.shape),
            memoryview(bytearray(f.tobytes())).cast("B", f.shape),
            frame(w=100)[:, 10:74],          # a crop: rows 100 pixels apart
            f[::-1], f[:, ::2], f.transpose(1, 0, 2), np.asfortranarray(f),
            frame(c=4)[:, :, :3]]            # RGB of RGBA: pixels 4 bytes apart
    for g in good:
        with pytest.raises(ye.Error) as ex:   # taken, then refused by the backend
            mouse.cam_feed(g)
        assert ex.value.args[1] is ye.ErrorCode.NA and "not Backend.WEBCAM" in ex.value.args[0]
    with pytest.raises(ye.Error):
        mouse.cam_feed(f, 1.5, format=ye.PixelFormat.BGR24)
    with pytest.raises(ye.Error):
        mouse.cam_feed(frame(c=4), format=ye.PixelFormat.BGRA32)


def _feed_peak(mouse, g):
    """The binding's largest Python allocation while it takes g."""
    import tracemalloc
    tracemalloc.start()
    try:
        tracemalloc.reset_peak()
        base = tracemalloc.get_traced_memory()[0]
        with pytest.raises(ye.Error):
            mouse.cam_feed(g)
        return tracemalloc.get_traced_memory()[1] - base
    finally:
        tracemalloc.stop()


def test_feed_reads_in_place(mouse):
    # a C-contiguous frame and a crop of rows and columns go to the header in
    # place (it takes a pitch); a flipped or transposed view is copied once
    f = frame(480, 640)
    big = frame(500, 700)
    n = f.nbytes
    assert _feed_peak(mouse, f) < n // 10
    assert _feed_peak(mouse, big[10:490, 30:670]) < n // 10
    assert _feed_peak(mouse, memoryview(bytearray(f.tobytes())).cast("B", f.shape)) < n // 10
    for g in (f[::-1], f.transpose(1, 0, 2), frame(480, 640, 4)[:, :, :3]):
        assert n <= _feed_peak(mouse, g) < 2 * g.size


def test_feed_refuses(mouse):
    f = frame()
    bad = [([[1, 2, 3]], TypeError, "buffer"),
           (None, TypeError, "buffer"),
           (f.astype(np.float32), TypeError, "uint8"),
           (f.astype(np.uint16), TypeError, "uint8"),
           (f.astype(np.int8), TypeError, "uint8"),
           (f[:, :, 0], ValueError, "3 dimensions"),
           (f.reshape(-1), ValueError, "3 dimensions"),
           (frame(c=5), ValueError, "3 or 4 channels"),
           (frame(c=2), ValueError, "3 or 4 channels"),
           (np.zeros((0, 4, 3), np.uint8), ValueError, "pixels")]
    for b, exc, msg in bad:
        with pytest.raises(exc, match=msg):
            mouse.cam_feed(b)
    with pytest.raises(ValueError, match="RGBA32 takes 4 channels"):
        mouse.cam_feed(f, format=ye.PixelFormat.RGBA32)
    with pytest.raises(ValueError, match="BGR24 takes 3 channels"):
        mouse.cam_feed(frame(c=4), format=ye.PixelFormat.BGR24)
    for fmt, got in (("rgb24", "str"), (1, "int"), (ye.Backend.WEBCAM, "Backend")):
        with pytest.raises(TypeError, match=r"^format: expected ysp\.eye\.PixelFormat, got %s$" % got):
            mouse.cam_feed(f, format=fmt)
    for t in (-1.0, float("nan"), math.inf):
        with pytest.raises(ValueError, match="^t: seconds"):
            mouse.cam_feed(f, t)


def test_other_backend(mouse):
    for call in (mouse.cam_stats, mouse.cam_lost):
        with pytest.raises(ye.Error) as ex:
            call()
        assert ex.value.args[1] is ye.ErrorCode.NA
    mouse.close()
    with pytest.raises(ye.Closed):
        mouse.cam_feed(frame())
    with pytest.raises(ye.Closed):
        mouse.cam_stats()
    with pytest.raises(ye.Closed):
        mouse.cam_lost("gone")


# ---- on ONNX Runtime -------------------------------------------------------------------


def _need():
    missing = [what for what, p in (("ONNX Runtime", ORT), ("the models", os.path.join(MODELS, "eye_embedding.onnx")),
                                    ("the face clip", os.path.join(DATA, "face384.rgb"))) if not os.path.exists(p)]
    if missing:
        msg = "no %s (tools/vendor_eye_cam.py --write --test-data)" % ", ".join(missing)
        if os.environ.get("YSP_EYE_CAM_REQUIRE") == "1":
            pytest.fail(msg)
        pytest.skip(msg)


@pytest.fixture(scope="module")
def clip():
    _need()
    with open(os.path.join(DATA, "face384.txt")) as f:
        w, h, n, dt = (int(v) for v in f.read().split())
    rgb = np.fromfile(os.path.join(DATA, "face384.rgb"), dtype=np.uint8).reshape(n, h, w, 3)
    return rgb, dt / 1e9


def open_cam(**cam):
    _need()
    cam.setdefault("model_dir", MODELS)
    cam.setdefault("max_w", 640)
    cam.setdefault("max_h", 480)
    t = ye.Tracker(ye.Backend.WEBCAM, screen=(1920, 1080), lib_path=ORT, no_elevate=True, retry=0.2, cam=cam)
    assert t.wait_running(30.0), t.error
    return t


def feed_clip(eye, rgb, period, n=None, t0=None):
    """The clip at its frame rate; the capture times fed, in exact ns."""
    times = []
    t0 = ye.now() if t0 is None else t0
    for i in range(n or len(rgb)):
        t = t0 + i * period
        while ye.now() < t:
            time.sleep(0.001)
        eye.cam_feed(rgb[i % len(rgb)], t)
        times.append(t)
    return times


def ns(t):
    # the binding's rounding: whole seconds exact, the fraction to the nearest ns
    whole = math.floor(t)
    return int(whole) * 1000000000 + round((t - whole) * 1e9)


def test_run(clip):
    rgb, period = clip
    eye = open_cam()
    try:
        info = eye.info()
        assert eye.backend is ye.Backend.WEBCAM and info["backend"] is ye.Backend.WEBCAM
        assert info["lib"].startswith("onnxruntime ") and info["model"].startswith("eye-embedding@")
        assert info["units"] is ye.Units.SCREEN_PX
        times = feed_clip(eye, rgb, period)
        assert wait_for(lambda: eye.cam_stats()["processed"] >= eye.cam_stats()["fed"] - eye.cam_stats()["dropped"])
        st = eye.cam_stats()
        assert st["fed"] == len(rgb) and st["refused"] == 0 and st["processed"] + st["dropped"] == st["fed"]
        assert st["faces"] == st["processed"] > 0, st
        assert st["stalls"] == 0 and st["stalled_since"] is None and not st["calibrated"] and st["rows"] == 0
        assert 0 < st["latency"] < 5
        assert list(st["stages"]) == ["wait", "detector", "landmarks", "strip", "embedding", "total", "queue"]
        emb = st["stages"]["embedding"]
        assert emb["n"] == st["faces"] and 0 < emb["mean"] <= emb["max"] < 5 and emb["p50"] <= emb["p99"]
        assert emb["p99"] <= emb["max"]
        assert st["stages"]["detector"]["n"] >= 1   # the first frame has no track
        # one sample per processed frame, at the capture time given, to the ns
        cols = eye.samples()
        fed = {ns(t) for t in times}
        assert len(cols["t_ns"]) == st["processed"] and set(cols["t_ns"]) <= fed
        assert all(math.isnan(x) for x in cols["x_left"])   # no map before a calibration
        assert all(0.0 <= q <= 1.0 for q in cols["q_left"])
        s = eye.newest()
        assert s.t_ns == max(cols["t_ns"]) and s.seq == st["processed"]
        # larger than max_w x max_h: refused and counted
        with pytest.raises(ye.Error) as ex:
            eye.cam_feed(np.zeros((481, 640, 3), np.uint8))
        assert ex.value.args[1] is ye.ErrorCode.ARG and eye.cam_stats()["refused"] == 1
        final = eye.cam_stats()
    finally:
        eye.close()
    # the counters at the close stay readable; a feed raises
    after = eye.cam_stats()
    assert after["fed"] == final["fed"] and after["refused"] == 1 and after["processed"] >= final["processed"]
    with pytest.raises(ye.Closed):
        eye.cam_feed(rgb[0])


def _weight(eye, f, fmt=None):
    """The model's weight for one frame: the frame alone through the
    pipeline (IMAGE mode: no smoothing, no track carried over)."""
    before = eye.cam_stats()["processed"]
    eye.cam_feed(f, format=fmt)
    assert wait_for(lambda: eye.cam_stats()["processed"] > before, 10.0)
    s = eye.newest()
    assert s is not None and s.seq == before + 1
    return s.q_left


def test_pixels_arrive_unchanged(clip):
    # one frame in each form the binding takes gives the same weight to the
    # bit: the pixels reached the model as they were
    rgb, _ = clip
    f = rgb[10]
    h, w, _ = f.shape
    big = np.zeros((h + 20, w + 40, 3), np.uint8)
    big[10:10 + h, 20:20 + w] = f
    forms = [(f, None), (np.ascontiguousarray(f[:, :, ::-1]), ye.PixelFormat.BGR24),
             (np.dstack([f, np.full((h, w), 255, np.uint8)]), None),
             (np.ascontiguousarray(np.dstack([f[:, :, ::-1], np.zeros((h, w), np.uint8)])), ye.PixelFormat.BGRA32),
             (big[10:10 + h, 20:20 + w], None),                                   # a view: rows w + 40 pixels apart
             (memoryview(f.tobytes()).cast("B", f.shape), ye.PixelFormat.RGB24),
             (f[:, :, ::-1], ye.PixelFormat.BGR24),                               # a channel view, no copy made here
             (np.dstack([f, np.zeros((h, w), np.uint8)])[:, :, :3], None),        # RGB of RGBA
             (np.asfortranarray(f), None),
             (np.ascontiguousarray(f.transpose(1, 0, 2)).transpose(1, 0, 2), None)]   # a transposed view
    eye = open_cam(image_mode=True, workers=1)
    try:
        ref = _weight(eye, f)
        assert 0.0 < ref <= 1.0
        for i, (g, fmt) in enumerate(forms):
            assert _weight(eye, g, fmt) == ref, (i, fmt)
        assert _weight(eye, rgb[60]) != ref   # another frame, another weight
    finally:
        eye.close()


def test_calibration(clip):
    # the poll loop of a webcam calibration, frames fed throughout; the clip
    # looks at the camera, so this checks the mechanics, not accuracy
    rgb, period = clip
    eye = open_cam(settle=0.15, capture=0.3, ppd=40.0)
    try:
        for _ in range(3):
            st0 = eye.cam_stats()
            eye.cal_start(ye.CalWhat.CALIBRATE)
            seqs = set()
            t0 = ye.now()
            i = 0
            while True:
                t = t0 + i * period
                while ye.now() < t:
                    time.sleep(0.001)
                eye.cam_feed(rgb[i % len(rgb)], t)
                i += 1
                c = eye.cal_poll()
                if c.visible:
                    seqs.add(c.target_seq)
                if c.state in (ye.CalState.RESULT, ye.CalState.FAILED, ye.CalState.DONE):
                    break
                assert i < 2000, c
            st = eye.cam_stats()
            share = (st["processed"] - st0["processed"]) / max(1, st["fed"] - st0["fed"])
            if c.state is ye.CalState.RESULT:
                break
            # a slow machine: too few frames per target (docs/eye.md,
            # "Webcam: the API test under load")
            assert share < 0.5 and "too few frames" in c.message, (share, c)
        else:
            pytest.skip("three calibrations had too few frames on this machine")
        # result 0: every target had frames; 1: some had none (a slow machine)
        assert c.what is ye.CalWhat.CALIBRATE and len(seqs) == 13 and c.result in (0, 1), c
        if share >= 0.9:
            assert c.result == 0 and "13 of 13 targets" in c.message, (share, c)
        assert eye.cam_stats()["rows"] > 0
        eye.cal_accept()
        assert wait_for(lambda: eye.cal_poll().state is ye.CalState.DONE)
        feed_clip(eye, rgb, period, n=10)
        # the counters are the reader's copy, renewed as results come
        assert wait_for(lambda: eye.cam_stats()["calibrated"])
        assert wait_for(lambda: (s := eye.newest()) is not None and bool(s.flags & ye.SampleFlag.LEFT))
        s = eye.newest()
        assert math.isfinite(s.x_left) and s.x_left == s.x_right and s.flags & ye.SampleFlag.RIGHT
    finally:
        eye.close()


def test_stall_and_lost(clip):
    rgb, period = clip
    eye = open_cam()
    try:
        feed_clip(eye, rgb, period, n=5)
        # no frame for longer than desc.silent_ns (1 s): a stall, while it lasts
        assert wait_for(lambda: eye.cam_stats()["stalls"] == 1, 5.0)
        st = eye.cam_stats()
        assert st["stalled_since"] is not None and ye.now() - st["stalled_since"] > 1.0
        assert eye.state is ye.State.RUNNING
        feed_clip(eye, rgb, period, n=3)
        assert wait_for(lambda: eye.cam_stats()["stalled_since"] is None, 5.0)
        # the camera is gone: LOST, then FAILED at the next connect try
        eye.cam_lost("unplugged")
        assert wait_for(lambda: eye.state is ye.State.FAILED, 30.0), eye.state
        assert "unplugged" in eye.error
        with pytest.raises(ye.Error) as ex:
            eye.cam_feed(rgb[0])
        assert ex.value.args[1] is ye.ErrorCode.STATE
        assert eye.cam_stats()["fed"] == 8
    finally:
        eye.close()
