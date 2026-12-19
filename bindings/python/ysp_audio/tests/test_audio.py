"""Tests for ysp.audio on miniaudio's null device: no sound hardware.

tests/adapt/audio_test.c checks the header itself (plan, fit, mixer, records)
on a scripted device. Here: the binding drives it as the C API does. The
open and the device list, synthesis against its formulas, buffers from
Python data, the records of a play (seconds and exact ns, tier, flags),
cancel, stop, gain, wait without the GIL, the refusals, streams fed from
Python (also from another thread), WAV files streamed and loaded, the
capture of the null input, and close.
"""
import array
import enum
import math
import os
import re
import struct
import threading
import time
import wave
from fractions import Fraction

import pytest

import ysp.audio as yau

HERE = os.path.dirname(os.path.abspath(__file__))
# miniaudio's null device runs on the real clock and its fit is of callback
# times, which a loaded machine delays: the plan is the nearest frame by the
# fit of the moment, and a refit can move it by more than a frame. These
# tests check the binding's plumbing, so they allow 5 ms (240 frames).
TOL_NS = 5_000_000
TOL_FRAMES = 240


def test_version_matches_pyproject():
    with open(os.path.join(HERE, "..", "pyproject.toml")) as f:
        v = re.search(r'^version = "([^"]+)"', f.read(), re.M).group(1)
    assert yau.__version__ == v


def test_enum_classes_and_clock():
    assert issubclass(yau.Tier, enum.IntEnum) and issubclass(yau.OnsetFlag, enum.IntFlag)
    assert yau.Tier.SIM == 4 and yau.Tier.T2 == 2 and yau.Tier.WEB == 5
    assert yau.OnsetFlag.LATE == 0x2 and yau.OnsetFlag.UNCONFIRMED == 0x40 and yau.OnsetFlag.GAP == 0x200
    assert [m.name for m in yau.Backend] == ["AUTO", "WASAPI", "COREAUDIO", "ALSA", "PULSE", "WEB", "NULL"]
    assert [m.name for m in yau.Sample] == ["F32", "S16", "S24"] and [m.name for m in yau.Dist] == ["GAUSS", "UNIFORM"]
    assert [m.name for m in yau.PosSource] == ["CALLBACK", "DEVICE"]
    assert [m.name for m in yau.StreamState] == ["IDLE", "QUEUED", "WAITING", "PLAYING", "ENDED"]
    assert [(m.name, int(m)) for m in yau.WavFormat] == [("S16", 1), ("S24", 2), ("S24_32", 3), ("F32", 4)]
    # ysp.audio's own Tier: yau_tier has WEB, which ysp.input's Tier lacks
    assert yau.Tier.__module__ == "ysp.audio"
    # one spelling: no flat constants for the sets
    for gone in ("TIER_SIM", "TIER_1", "LATE", "PENDING", "UNCONFIRMED", "GAP", "WAV_S16", "WAV_F32"):
        assert not hasattr(yau, gone), gone
    assert (yau.FOREVER, yau.MAX_CHANNELS) == (-1, 64)   # a special value and a count stay ints
    a, b = yau.now(), yau.now_ns()
    assert abs(a * 1e9 - b) < 1e8
    assert yau.db(-20) == pytest.approx(0.1, rel=1e-6)


def test_enum_arguments_take_members_only():
    for bad in ("null", 6, True, None, yau.Sample.F32):
        with pytest.raises(TypeError, match=r"backend: expected ysp\.audio\.Backend"):
            yau.Audio(backend=bad)
        with pytest.raises(TypeError, match=r"backend: expected ysp\.audio\.Backend"):
            yau.devices(backend=bad)
        with pytest.raises(TypeError, match=r"backend: expected ysp\.audio\.Backend"):
            yau.Capture(backend=bad)
    for bad in ("f32", 0, False, None, yau.Backend.NULL):
        with pytest.raises(TypeError, match=r"sample: expected ysp\.audio\.Sample"):
            yau.Audio(backend=yau.Backend.NULL, sample=bad)
        with pytest.raises(TypeError, match=r"sample: expected ysp\.audio\.Sample"):
            yau.Capture(backend=yau.Backend.NULL, sample=bad)
    for bad in (3, "t3", None, yau.OnsetFlag.LATE):
        with pytest.raises(TypeError, match=r"min_tier: expected ysp\.audio\.Tier"):
            yau.Audio(backend=yau.Backend.NULL, min_tier=bad)


def test_devices():
    d = yau.devices(backend=yau.Backend.NULL)
    assert len(d) == 1 and d[0]["default"] and "NULL" in d[0]["name"]
    assert d[0]["backend"] is yau.Backend.NULL
    assert all(e["backend"] is None or isinstance(e["backend"], yau.Backend) for e in yau.devices())
    assert isinstance(yau.devices(backend=yau.Backend.NULL, capture=True), list)


@pytest.fixture(scope="module")
def au():
    a = yau.Audio(backend=yau.Backend.NULL)
    yield a
    a.close()


def test_open_caps(au):
    assert au.is_open and au.error == ""
    c = au.caps()
    assert c["backend"] is yau.Backend.NULL and c["rate"] == 48000 and c["channels"] == 2
    assert c["period_frames"] == 480 and c["period"] == pytest.approx(0.01)
    assert c["pos_source"] is yau.PosSource.CALLBACK and c["os_latency"] is None
    assert isinstance(c["worst_tier"], yau.Tier)
    assert "backend=Null" in au.describe()
    # ysp/audio.h 0.10.0: the id names the device on the next run; the null
    # device has none
    assert c["id"] == "" and " id='' " in au.describe()
    # The lead is the time of the frame after the next block, minus now:
    # below 0 while the next callback is more than a period late on the
    # fit, and above two periods while a callback the fit does not hold yet
    # came before its line (the warm-up's callbacks all late, then one on
    # time). The null device's callbacks wait in Sleep(10) steps, 15 ms on
    # Windows' default timer tick: under load 1 to 5 % of the leads read
    # just after open were negative (docs/audio.md, "The lead on the null
    # device"). A broken clock or fit is far off.
    assert c["lead_ns"] != 0 and c["lead"] == c["lead_ns"] / 1e9
    assert -0.5 < au.lead < 0.5 and au.lead_ns != 0


def test_strict_open_refuses():
    with pytest.raises(yau.Error):
        yau.Audio(device="no such device name")
    with pytest.raises(yau.ArgumentError):
        yau.Audio(backend=yau.Backend.NULL, channels=0)
    with pytest.raises(yau.ArgumentError):
        yau.Audio(backend=yau.Backend.NULL, period=-1)


def test_tone(au):
    b = au.tone(1000, 0.1, 0.25, ramp=0.005, id=9)
    assert (b.frames, b.channels, b.id) == (4800, 1, 9) and b.duration == pytest.approx(0.1)
    x = b.samples()
    assert x.format == "f" and x.shape == (4800, 1)
    for k in (1000, 2000, 2345):               # past the ramp: the formula
        assert x[k, 0] == pytest.approx(0.25 * math.sin(2 * math.pi * 1000 * k / 48000), abs=1e-6)
    assert abs(x[0, 0]) < 1e-6                 # the raised-cosine ramp starts at 0
    s2 = au.tone(500, 0.01, 0.1, channels=2).samples()
    assert s2.shape == (480, 2) and s2[100, 0] == s2[100, 1]


def test_noise(au):
    a = au.noise(0.05, 0.05, seed=7).samples().tobytes()
    b = au.noise(0.05, 0.05, seed=7).samples().tobytes()
    c = au.noise(0.05, 0.05, seed=8).samples().tobytes()
    assert a == b and a != c
    x = array.array("f", a)
    rms = math.sqrt(sum(v * v for v in x) / len(x))
    assert rms == pytest.approx(0.05, rel=0.1)
    with pytest.raises(yau.Error, match="rms"):
        au.noise(1.0, 0.4, seed=1)             # Gaussian noise that would clip
    u = array.array("f", au.noise(0.05, 0.4, dist=yau.Dist.UNIFORM).samples().tobytes())
    assert max(abs(v) for v in u) <= 1.0
    g = au.noise(0.05, 0.05, seed=7, dist=yau.Dist.GAUSS).samples().tobytes()
    assert g == a                                # GAUSS is the default
    for bad in ("uniform", 1, True, None, yau.Sample.S16):
        with pytest.raises(TypeError, match=r"dist: expected ysp\.audio\.Dist"):
            au.noise(0.05, 0.05, dist=bad)


def test_click(au):
    x = au.click(0.5).samples()
    assert x.shape == (1, 1) and x[0, 0] == 0.5
    assert au.click(-0.2, 0.001).frames == 48


def test_buffer_from_data(au):
    b = au.buffer(array.array("f", [0.1, -0.2, 0.3]))
    assert (b.frames, b.channels) == (3, 1)
    assert list(b.samples().tobytes()) == list(array.array("f", [0.1, -0.2, 0.3]).tobytes())
    b = au.buffer([0.5, 0.25, 0.0, -0.25], channels=2)
    assert (b.frames, b.channels) == (2, 2)
    b = au.buffer(array.array("d", [0.1] * 10))          # float64, narrowed
    assert b.samples()[3, 0] == pytest.approx(0.1)
    with pytest.raises(TypeError):
        au.buffer(b"\x00\x00\x00\x00")
    with pytest.raises(yau.ArgumentError, match="finite"):
        au.buffer([0.0, float("nan")])
    with pytest.raises(yau.ArgumentError, match="whole frames"):
        au.buffer([0.0, 0.1, 0.2], channels=2)
    with pytest.raises(yau.ArgumentError):
        au.buffer([])


def test_buffer_from_numpy(au):
    np = pytest.importorskip("numpy")
    x = np.zeros((480, 2), np.float32)
    x[:, 1] = 0.5
    b = au.buffer(x)
    assert (b.frames, b.channels) == (480, 2)
    y = np.asarray(b.samples())
    assert y.shape == (480, 2) and (y == x).all()
    b = au.buffer(np.linspace(-1, 1, 101))                 # float64, 1-D
    assert b.frames == 101 and np.asarray(b.samples())[50, 0] == 0
    with pytest.raises(yau.ArgumentError):
        au.buffer(x, channels=1)


def check_record(r, t_s):
    assert not r.pending and r.tier is yau.Tier.SIM
    assert abs(Fraction(r.target_ns) - Fraction(t_s) * 10 ** 9) <= Fraction(1, 2)   # the nearest ns
    assert r.target == pytest.approx(t_s)
    assert r.residual_ns == r.onset_ns - r.target_ns
    assert r.onset == pytest.approx(r.onset_ns / 1e9) and r.residual == pytest.approx(r.residual_ns / 1e9)
    assert r.start_frame > 0 and r.flags & yau.OnsetFlag.UNCONFIRMED   # the null device reports no positions
    assert type(r.flags) is yau.OnsetFlag and type(r.tier) is yau.Tier


def test_play_at_and_wait(au):
    b = au.tone(1000, 0.02, 0.03, id=4)
    t = yau.now() + 0.15
    sid = au.play_at(b, t)
    assert sid > 0
    r0 = au.result(sid)
    assert r0.pending and r0.flags & yau.OnsetFlag.PENDING
    r = au.wait(sid)
    check_record(r, t)
    assert r.buffer_id == 4 and abs(r.residual_ns) <= TOL_NS
    assert not r.flags & yau.OnsetFlag.LATE
    f = au.frame_at(r.onset)
    assert abs(f - r.start_frame) <= TOL_FRAMES
    s, ns = au.time_of(f)
    assert abs(ns - r.onset_ns) <= TOL_NS and s == pytest.approx(ns / 1e9)


def test_play_options(au):
    b = au.tone(440, 0.05, 0.03, channels=2)
    t = yau.now() + 0.12
    sid = au.play(b, t, db=-6, channels=[0], offset=480, frames=960)
    r = au.wait(sid, timeout=2.0)
    check_record(r, t)
    assert r.sample == 480
    sid = au.play(b)                                        # as soon as it can
    r = au.wait(sid)
    assert r.target_ns == 0 and not r.pending


def test_late(au):
    b = au.click(0.1)
    sid = au.play_at(b, yau.now() - 0.1)                    # already past: LATE
    r = au.wait(sid)
    assert r.flags & yau.OnsetFlag.LATE and r.residual_ns > 0


def test_min_tier():
    # SIM is worse than T2: every onset of the null device is BELOW_TIER
    with yau.Audio(backend=yau.Backend.NULL, min_tier=yau.Tier.T2) as a:
        r = a.wait(a.play_at(a.click(0.1), yau.now() + 0.1))
        assert r.tier is yau.Tier.SIM and r.flags & yau.OnsetFlag.BELOW_TIER
    with yau.Audio(backend=yau.Backend.NULL) as a:   # left out: off
        r = a.wait(a.play_at(a.click(0.1), yau.now() + 0.1))
        assert not r.flags & yau.OnsetFlag.BELOW_TIER
    # desc.min_tier is 1 to 3; off is leaving it out, so UNKNOWN is no second spelling
    for bad in (yau.Tier.UNKNOWN, yau.Tier.SIM, yau.Tier.WEB):
        with pytest.raises(yau.ArgumentError, match="min_tier"):
            yau.Audio(backend=yau.Backend.NULL, min_tier=bad)


def test_cancel_stop_gain(au):
    b = au.tone(300, 0.2, 0.03)
    sid = au.play_at(b, yau.now() + 1.0)
    au.cancel(sid)
    r = au.wait(sid)
    assert r.flags & yau.OnsetFlag.CANCELED and r.start_frame == -1
    sid = au.play(b, yau.now() + 0.1, loops=-1)             # until stopped
    au.gain(sid, -12, at=yau.now() + 0.15, ramp=0.01)
    au.stop(sid, at=yau.now() + 0.3, ramp=0.02)
    au.wait(sid)
    deadline = time.time() + 3
    while time.time() < deadline:
        au.update()
        r = au.result(sid)
        if r.end_frame:
            break
        time.sleep(0.01)
    assert r.flags & yau.OnsetFlag.STOPPED and r.end_frame > r.start_frame


def test_refusals(au):
    b = au.click(0.1)
    for bad in (-1.0, float("nan")):
        with pytest.raises(yau.ArgumentError, match="negative or NaN"):
            au.play_at(b, bad)
        with pytest.raises(yau.ArgumentError):
            au.stop(0, at=bad)
    with pytest.raises(TypeError):
        au.play_at("not a buffer", 0.0)
    with pytest.raises(yau.NotFoundError):
        au.result(10 ** 9)
    sid = au.play_at(b, yau.now() + 5.0)
    with pytest.raises(yau.TimeoutError):
        au.wait(sid, timeout=0.02)
    au.cancel(sid)
    au.wait(sid)


def test_wait_forever(au):
    """math.inf is INT64_MAX ns: ysp/audio.h 0.7.2 saturates now + timeout (the
    sum overflowed in 0.7.1, and a wait without end timed out at once)."""
    b = au.click(0.1)
    for timeout in (math.inf, 4.6e9):                        # forever, and 2^62 ns less a little
        t = yau.now() + 0.1
        sid = au.play_at(b, t)
        assert au.result(sid).pending
        r = au.wait(sid, timeout=timeout)
        check_record(r, t)


def test_wait_releases_the_gil(au):
    # wait() ends on a timeout, not on an onset: when the main thread gets
    # the GIL back is up to the scheduler. On a GitHub macOS VM, and here under
    # taskpolicy -b (about 100 ms per GIL handoff), it entered wait() after a
    # 0.3 s onset or after a single update() at 50 ms.
    b = au.click(0.1)
    sid = au.play_at(b, yau.now() + 30.0)
    n = [0]
    stop = threading.Event()
    errors = []
    pokes = []

    def spin():
        while not stop.is_set():
            n[0] += 1

    # update() holds the GIL, so it cannot overlap the entry to wait().
    def poke():
        while not stop.is_set():
            time.sleep(0.01)
            pokes.append(time.perf_counter())
            try:
                au.update()
            except yau.BusyError as e:
                errors.append(e)
                return

    th = threading.Thread(target=spin)
    pk = threading.Thread(target=poke)
    t0 = time.perf_counter()
    th.start()
    pk.start()
    c0 = n[0]
    w0 = time.perf_counter()
    with pytest.raises(yau.TimeoutError):
        au.wait(sid, timeout=1.0)
    w1 = time.perf_counter()
    stop.set()
    th.join()
    pk.join()
    au.cancel(sid)
    au.wait(sid)
    when = (f"wait() {1e3 * (w0 - t0):.1f} to {1e3 * (w1 - t0):.1f} ms; "
            f"{len(pokes)} update() calls, last at {1e3 * (pokes[-1] - t0) if pokes else -1:.1f} ms")
    assert n[0] - c0 > 1000, when           # the other thread ran meanwhile
    assert len(errors) == 1 and "wait()" in str(errors[0]), when   # one frame thread


def test_buffers_belong_to_their_audio(au):
    other = yau.Audio(backend=yau.Backend.NULL)
    try:
        with pytest.raises(yau.ArgumentError, match="another Audio"):
            au.play_at(other.click(0.1), 0.0)
        b = other.click(0.1)
        other.arena_reset()
        with pytest.raises(yau.ArgumentError, match="arena_reset"):
            other.play_at(b, 0.0)
        with pytest.raises(yau.ArgumentError, match="arena_reset"):
            b.samples()
        long = other.tone(200, 1.0, 0.01)
        sid = other.play_at(long, 0.0)
        with pytest.raises(yau.BusyError):
            other.arena_reset()
        other.cancel(sid)
        other.wait(sid)
    finally:
        other.close()


def test_stream(au):
    st = au.stream(1, ring=0.5, id=3)
    assert st.info()["state"] is yau.StreamState.IDLE
    assert st.write([0.01] * 4800) == 4800
    t = yau.now() + 0.15
    sid = st.play(t)
    r = au.wait(sid)
    check_record(r, t)
    assert r.buffer_id == 3 and r.sample == 0
    i = st.info()
    assert i["started"] and i["origin"] == r.start_frame
    assert abs(st.sample_at(r.onset)) <= TOL_FRAMES
    s, ns = st.time_of(480)
    assert ns > r.onset_ns
    # A producer thread fills it while it plays; end() ends the play.
    done = threading.Event()

    def producer():
        chunk = array.array("f", [0.01] * 960)
        for _ in range(10):
            while st.write(chunk) == 0:
                time.sleep(0.002)
        st.end()
        done.set()

    th = threading.Thread(target=producer)
    th.start()
    th.join()
    assert done.is_set()
    deadline = time.time() + 3
    while time.time() < deadline and st.info()["state"] is not yau.StreamState.ENDED:
        au.update()
        time.sleep(0.01)
    assert st.info()["state"] is yau.StreamState.ENDED
    st.reset(100)
    assert st.info()["first"] == 100
    st.close()
    with pytest.raises(yau.ClosedError):
        st.write([0.0])
    with pytest.raises(TypeError):
        au.stream(1).write(b"abcd")


def test_stream_preroll(au):
    # seconds; 0 starts at once (YAU_PREROLL_NONE); None or left out: a quarter of the ring
    assert au.stream(1, ring=0.5).info()["preroll"] == 6000
    assert au.stream(1, ring=0.5, preroll=None).info()["preroll"] == 6000
    assert au.stream(1, ring=0.5, preroll=0.01).info()["preroll"] == 480
    assert au.stream(1, ring=0.5, preroll=0).info()["preroll"] <= 0
    for bad in ("none", True, yau.Tier.SIM):
        with pytest.raises(TypeError, match="preroll"):
            au.stream(1, preroll=bad)


def write_wav(path, rate=48000, n=4800, ch=1, value=1000):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(ch)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes(struct.pack("<%dh" % (n * ch), *([value] * (n * ch))))


def test_wav_utf8_path(au, tmp_path):
    # ysp/audio.h 0.7.3: paths are UTF-8, so a folder named outside the ANSI
    # code page opens on Windows (Omega, Zhe, a CJK ideograph, U+1F3AC).
    d = tmp_path / "\u03a9_\u0416_\u6620_\U0001f3ac"
    d.mkdir()
    p = d / "a.wav"
    write_wav(p)
    assert yau.wav_info(p)["frames"] == 4800
    assert au.load_wav(p).frames == 4800
    w = au.wav(p)
    assert w.feed() == 4800
    w.close()
    with pytest.raises(yau.Error, match="no such file"):
        yau.wav_info(d / "missing.wav")


def test_wav_stream_and_load(au, tmp_path):
    p = tmp_path / "a.wav"
    write_wav(p)
    info = yau.wav_info(str(p))
    assert info["rate"] == 48000 and info["frames"] == 4800 and info["format"] is yau.WavFormat.S16
    w = au.wav(p, id=11)
    assert w.file["frames"] == 4800 and w.wants
    assert w.feed() == 4800
    t = yau.now() + 0.15
    sid = w.play(t)
    r = au.wait(sid)
    check_record(r, t)
    assert r.buffer_id == 11
    w.close()
    w2 = au.wav(data=p.read_bytes(), loops=1)
    assert w2.feed() == 9600                   # two passes, the count goes on
    w2.close()
    b = au.load_wav(p, id=2)
    assert (b.frames, b.channels, b.id) == (4800, 1, 2)
    assert b.samples()[10, 0] == pytest.approx(1000 / 32768)
    q = tmp_path / "b.wav"
    write_wav(q, rate=44100)
    with pytest.raises(yau.Error, match="44100"):
        au.wav(q)
    with pytest.raises(yau.Error):
        au.load_wav(q)
    with pytest.raises(yau.ArgumentError):
        au.wav()


def test_capture_null():
    with yau.Capture(backend=yau.Backend.NULL, channels=1, ring=0.5) as cap:
        info = cap.info()
        assert info["tier"] is yau.Tier.SIM and info["rate"] == 48000 and info["channels"] == 1
        time.sleep(0.1)
        x, first = cap.read()
        assert x.format == "f" and x.shape[1] == 1 and x.shape[0] > 0 and first >= 0
        assert all(v == 0.0 for v in x.tobytes())
        s, ns = cap.time_of(first)
        assert abs(cap.frame_at(s) - first) <= 1
        assert cap.time_of(first + 0.5)[1] > ns
        assert "Null" in cap.describe() or "null" in cap.describe().lower()
    with pytest.raises(yau.ClosedError):
        cap.read()


def test_close():
    a = yau.Audio(backend=yau.Backend.NULL)
    b = a.tone(500, 0.5, 0.01)
    sid = a.play_at(b, yau.now() + 0.5)
    st = a.stream(1)
    a.close()
    a.close()
    assert not a.is_open
    with pytest.raises(yau.ClosedError):
        a.play_at(b, 0.0)
    with pytest.raises(yau.ClosedError):
        a.result(sid)
    with pytest.raises(yau.ClosedError):
        st.write([0.0])
    st.close()
    with yau.Audio(backend=yau.Backend.NULL) as a2:
        assert a2.is_open
    assert not a2.is_open
