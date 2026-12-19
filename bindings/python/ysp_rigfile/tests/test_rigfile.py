"""Tests for ysp.rigfile: the binding's surface on profiles it writes and
reads, the loopback checks, the user folder and its planted-folder refusal
(POSIX), the enums (members of one class each, refused in any other form)
and the round trips into ysp.device, ysp.eye and ysp.dpx.
tests/adapt/rigfile_test.c checks the header itself."""
import enum
import hashlib
import importlib
import math
import os
import re
import shutil
import stat
import sys

import pytest

import ysp.box as yb
import ysp.input as yin
import ysp.rigfile as yr

LATFILE = (
    "# ysp output latency\n"
    "format ysp-out-latency 1\n"
    "date 2026-10-09T13:58:12Z\n"
    "n 200\n"
    "missed 0\n"
    "min_s 0.0001500\n"
    "p5_s 0.0002010\n"
    "median_s 0.0005770\n"
    "p95_s 0.0009830\n"
    "max_s 0.0021000\n"
    "mean_s 0.0006000\n"
)

BNDFILE = (
    "format ysp-in-bounds 1\n"
    "date 2026-10-13T10:00:00Z\n"
    "in_family line\n"
    "n 398\n"
    "missed 2\n"
    "lo_s -0.000312000\n"
    "median_s 0.000101000\n"
    "hi_s 0.001104000\n"
)


def sha(text):
    return hashlib.sha256(text.encode()).hexdigest()


def profile_text(lat_sha, bnd_sha):
    return (
        '{"format": "ysp-rig 1", "rig": "booth-2", "written": "2026-10-09T14:03:00Z",\n'
        ' "roles": {\n'
        '  "trig": {"family": "triggerbox", "key": "serial:0403:6001:TB0123:", "pulse_s": 0.002,\n'
        '           "latency": {"n": 200, "p5_s": 0.000201, "median_s": 0.000577, "p95_s": 0.000983,\n'
        '                       "max_s": 0.0021, "date": "2026-10-09T13:58:12Z", "sha256": "%s"}},\n'
        '  "resp": {"family": "line", "key": "serial:16C0:0483:B1:",\n'
        '           "options": {"buttons": {"1": "left", "2": "right"}},\n'
        '           "bounds": {"n": 398, "lo_s": -0.000312, "hi_s": 0.001104,\n'
        '                      "date": "2026-10-13T10:00:00Z", "sha256": "%s"}},\n'
        '  "eeg": {"family": "lsl", "key": "lsl:EEG:EEG:abc:host"}\n'
        ' },\n'
        ' "view": {"distance_mm": 570, "width_mm": 518.4, "width_px": 1920}\n'
        '}\n' % (lat_sha, bnd_sha))


@pytest.fixture
def rigdir(tmp_path):
    """A folder with the profile and its two loopback files."""
    d = tmp_path / "rig"
    (d / "loopback").mkdir(parents=True)
    for text in (LATFILE, BNDFILE):
        with open(d / "loopback" / (sha(text) + ".txt"), "w", newline="\n") as f:
            f.write(text)
    with open(d / "profile.json", "w", newline="\n") as f:
        f.write(profile_text(sha(LATFILE), sha(BNDFILE)))
    return d


def test_version_matches_pyproject():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    text = open(os.path.join(here, "pyproject.toml")).read()
    m = re.search(r'^version\s*=\s*"([^"]+)"', text, re.M)
    assert m and m.group(1) == yr.__version__


def test_new_profile_canonical_text_and_hash():
    p = yr.Profile("booth-2")
    assert p.rig == "booth-2" and p.roles == [] and p.view is None and p.ppd == 0.0
    p.bind("resp", yb.Family.LINE, "serial:16C0:0483:B1:")
    p.bind("trig", yb.Family.TRIGGERBOX, "serial:0403:6001:TB0123:")
    assert p.roles == ["resp", "trig"]
    assert p.role("trig")["family"] is yb.Family.TRIGGERBOX
    h0 = p.hash
    p.set_view(570, 518.4, 1920)
    assert p.view == {"distance_mm": 570.0, "width_mm": 518.4, "width_px": 1920}
    assert abs(p.ppd - 36.8496) < 1e-4          # docs/device.md's example
    assert p.hash != h0 and len(p.hash) == 64
    text = p.text
    assert text.endswith("}\n") and '"format": "ysp-rig 1"' in text
    q = yr.parse(text)
    assert q.hash == p.hash and q.text == text and q.notes == [] and q.dir == ""
    p.clear_view()
    assert p.hash == h0
    assert p.remove("resp") and not p.remove("resp")
    with pytest.raises(ValueError):
        p.set_view(0, 518.4, 1920)
    for bad in (True, 1920.0, "1920"):
        with pytest.raises(TypeError, match="width_px"):
            p.set_view(570, 518.4, bad)
    with pytest.raises(OverflowError):
        p.set_view(570, 518.4, 2**70)
    with pytest.raises(yr.Error):
        p.bind("bad name", yb.Family.LINE, "serial:::")
    with pytest.raises(yr.Error):
        p.bind("e", yr.Family.LSL, "serial:1:2::")       # lsl needs an lsl: key


def test_lsl_key_rule():
    # ysp/rigfile.h v0.10.0: ysp/net.h 0.4.0's rule on the decoded fields
    p = yr.Profile("r")
    for ok in ("lsl:o'brien", "lsl:o%27brien:EEG", 'lsl:say "hi"', "lsl:a%3Ab:::h%3A1", "lsl:x%27:%22"):
        p.bind("eeg", yr.Family.LSL, ok)
        assert p.role("eeg")["key"] == ok
    for bad in ("lsl:it's \"x\"","lsl:%27%22", "lsl:a%0Ab", "lsl:a%00", "lsl:a\tb"):
        with pytest.raises(yr.Error, match="an lsl key: no field, %XX decoded"):
            p.bind("eeg", yr.Family.LSL, bad)


def test_quote_in_other_keys():
    # ysp/rigfile.h v0.10.1: yrig_bind() takes the keys the load takes
    p = yr.Profile("r")
    ok = [(yb.Family.LINE, "serial:0403:6001:it's:"), (yb.Family.XID, "serial:0403:6001:it%27s:")]
    # Reading a webcam or dpx role converts its options through ysp.eye or
    # ysp.dpx, which a run of this package alone does not install.
    for mod, cases in (("ysp.eye", ((yr.Family.WEBCAM, "webcam:Bob's Camera"),
                                    (yr.Family.WEBCAM, "webcam:Bob%27s Camera"))),
                       ("ysp.dpx", ((yr.Family.DPX, "dpx:DP3'1"),))):
        try:
            importlib.import_module(mod)
            ok.extend(cases)
        except ImportError:
            pass
    for fam, key in ok:
        p.bind("x", fam, key)
        assert p.role("x")["key"] == key
        assert yr.parse(p.text).role("x")["key"] == key
    for fam, key in ((yr.Family.EYELINK, "eyelink:100.1.1.1'"), (yr.Family.PUPIL_CORE, "pupil_core:bob%27s:50020"),
                     (yr.Family.MOUSE, "mouse:'"), (yb.Family.LINE, "serial:0403:6001:a\nb:")):
        with pytest.raises(yr.Error, match="without a control character"):
            p.bind("x", fam, key)


def test_bind_takes_a_family_member_only():
    p = yr.Profile("r")
    for bad in ("line", "LINE", 2, 4, 65, True, None, yin.Kind.BOX, yr.Check.OK, 2.0):
        with pytest.raises(TypeError, match="family: expected ysp.box.Family or ysp.rigfile.Family"):
            p.bind("e", bad, "serial:16C0:0483:B1:")
    assert p.roles == []


def test_desc_is_device_kwargs():
    p = yr.parse(profile_text("0" * 64, "1" * 64))
    d = p.desc("trig")
    assert d == {"role": "trig", "family": yb.Family.TRIGGERBOX, "key": "serial:0403:6001:TB0123:", "baud": 0,
                 "latched": False, "pulse": 0.002}
    assert d["family"] is yb.Family.TRIGGERBOX
    assert "pulse" not in p.desc("resp")
    with pytest.raises(yr.Missing):
        p.desc("nope")
    with pytest.raises(yr.Error) as ei:
        p.desc("eeg")
    assert "ysp/net.h" in ei.value.args[0] and ei.value.args[1] is yr.ErrorCode.FORMAT


def test_role_dict_in_seconds():
    p = yr.parse(profile_text("0" * 64, "1" * 64))
    r = p.role("trig")
    assert r["pulse"] == 0.002 and r["ftdi_latency"] is None and r["bounds"] is None
    lat = r["latency"]
    assert lat["n"] == 200 and lat["median"] == 0.000577 and lat["max"] == 0.0021
    assert lat["check"] is yr.Check.NOT_RUN and "check_name" not in lat
    r = p.role("resp")
    assert r["buttons"] == {"1": "left", "2": "right"} and r["pulse"] is None
    assert r["bounds"]["lo"] == -0.000312 and r["bounds"]["lo_ns"] == -312000
    assert p.role("eeg")["family"] is yr.Family.LSL and "family_id" not in p.role("eeg")
    with pytest.raises(yr.Missing):
        p.role("nope")


def test_parse_errors_name_the_field():
    with pytest.raises(yr.Error) as ei:
        yr.parse("{")
    assert ei.value.args[1] is yr.ErrorCode.JSON
    bad = profile_text("0" * 64, "1" * 64).replace('"pulse_s"', '"pulse_ms"')
    with pytest.raises(yr.Error) as ei:
        yr.parse(bad)
    assert ei.value.args[1] is yr.ErrorCode.FORMAT and "pulse_ms" in ei.value.args[0]


def test_checks_at_load_and_tiers(rigdir):
    p = yr.load_file(str(rigdir / "profile.json"))
    assert p.notes == [], p.notes
    assert p.role("trig")["latency"]["check"] is yr.Check.OK
    assert p.role("resp")["bounds"]["check"] is yr.Check.OK
    s = p.source("resp")
    assert s["tier"] is yin.Tier.T1 and s["lo"] == -0.000312 and s["hi"] == 0.001104
    assert s["partial"] is False
    assert p.source("trig")["tier"] is yin.Tier.UNKNOWN    # an output has no tier
    assert p.source("nope")["tier"] is yin.Tier.UNKNOWN
    # a changed bounds file: a note, and tier UNKNOWN; the numbers stay
    with open(rigdir / "loopback" / (sha(BNDFILE) + ".txt"), "a", newline="\n") as f:
        f.write("# edited\n")
    q = yr.load_file(str(rigdir / "profile.json"))
    assert len(q.notes) == 1 and "resp" in q.notes[0]
    assert q.role("resp")["bounds"]["check"] is yr.Check.CHANGED
    assert q.source("resp")["tier"] is yin.Tier.UNKNOWN
    os.remove(rigdir / "loopback" / (sha(LATFILE) + ".txt"))
    q = yr.load_file(str(rigdir / "profile.json"))
    assert q.role("trig")["latency"]["check"] is yr.Check.MISSING and len(q.notes) == 2
    # without a folder no check runs
    assert yr.parse((rigdir / "profile.json").read_text()).role("resp")["bounds"]["check"] is yr.Check.NOT_RUN


def test_save_file_round_trip(tmp_path):
    p = yr.Profile("booth-3")
    p.bind("trig", yb.Family.MMBTS, "serial:2341:0043::")
    path = str(tmp_path / "x.json")
    p.save_file(path)
    q = yr.load_file(path)
    assert q.written != "1970-01-01T00:00:00Z" and q.roles == ["trig"]
    assert q.hash == p.hash        # save set written in p too


def user_base(tmp_path):
    # yrt_user_dir refuses a folder under one that all users can write
    # (/tmp), so on POSIX the base goes under HOME, as the C test does.
    if sys.platform == "win32":
        return str(tmp_path / "cfg")
    base = os.path.join(os.path.expanduser("~"), ".cache", "ysp_rigfile_pytest_%d" % os.getpid())
    os.makedirs(base, mode=0o700, exist_ok=True)
    return base


def point_config(monkeypatch, base):
    if sys.platform == "win32":
        monkeypatch.setenv("APPDATA", base)
    elif sys.platform == "darwin":
        monkeypatch.setenv("HOME", base)
    else:
        monkeypatch.setenv("XDG_CONFIG_HOME", base)


def test_user_folder(tmp_path, monkeypatch):
    base = user_base(tmp_path)
    try:
        point_config(monkeypatch, base)
        d = yr.dir()
        assert d.replace("\\", "/").endswith("ysp/rig")
        assert yr.path() == os.path.join(d, "profile.json")
        assert yr.path("booth2") == os.path.join(d, "booth2.json")
        with pytest.raises(yr.Error):
            yr.path("../x")
        with pytest.raises(yr.Missing):
            yr.load()
        p = yr.Profile("booth-2")
        p.bind("resp", yb.Family.XID, "serial:0403:6001:FT4ABC12:")
        # save() stamps `written` (whole seconds, in the hash): two saves can
        # straddle a second, so each file is compared with its own save's hash
        p.save()
        h1 = p.hash
        p.save("booth2")
        h2 = p.hash
        q = yr.load()
        assert q.dir == d and q.roles == ["resp"] and q.hash == h1
        assert yr.load("booth2").hash == h2
        with pytest.raises(yr.Missing):
            yr.load("booth3")
    finally:
        if sys.platform != "win32":
            shutil.rmtree(base, ignore_errors=True)


@pytest.mark.skipif(sys.platform == "win32", reason="yrt_user_dir reads no ACL on Windows")
def test_planted_folder_is_refused(tmp_path, monkeypatch):
    base = user_base(tmp_path)
    try:
        planted = os.path.join(base, "planted")
        os.makedirs(planted, exist_ok=True)
        os.chmod(planted, 0o777)
        point_config(monkeypatch, planted)
        with pytest.raises(yr.Folder) as ei:
            yr.dir()
        assert ei.value.args[1] is yr.ErrorCode.FOLDER
        with pytest.raises(yr.Folder) as ei:
            yr.load()
        assert "another user can write it" in ei.value.args[0]
        with pytest.raises(yr.Folder):
            yr.Profile("x").save()
        assert not os.path.exists(os.path.join(planted, "ysp", "rig", "profile.json"))
        # a good base with a planted rig folder under it
        good = os.path.join(base, "good")
        os.makedirs(good, mode=0o700, exist_ok=True)
        point_config(monkeypatch, good)
        yr.Profile("x").save()
        rig = yr.dir()
        os.chmod(rig, 0o777)
        with pytest.raises(yr.Folder):
            yr.load()
        os.chmod(rig, 0o700)
        assert yr.load().rig == "x"
    finally:
        shutil.rmtree(base, ignore_errors=True)


def test_source_of_a_device(rigdir):
    yd = pytest.importorskip("ysp.device")
    p = yr.load_file(str(rigdir / "profile.json"))
    sim = yd.Sim(yb.Family.LINE, key="serial:16C0:0483:B1:1-1")
    with yd.Device(**p.desc("resp"), sim=sim) as dev:
        assert dev.wait_running(3.0), dev.error
        s = p.source(dev)
        assert s["tier"] is yin.Tier.T1 and s["device"] == dev.device and s["kind"] is yin.Kind.BOX
        assert s["lo_ns"] == -312000
    # a device of another family than the role's gets no tier
    ts = yd.Sim(yb.Family.TRIGGERBOX)
    with yd.Device("resp", yb.Family.TRIGGERBOX, ts.key, sim=ts) as dev:
        assert p.source(dev)["tier"] is yin.Tier.UNKNOWN
    with pytest.raises(TypeError):
        p.source(42)


def test_signals():
    U = yr.Units
    p = yr.Profile("booth-2")
    h0 = p.hash
    assert p.signals == {}
    p.set_signal("left", U.DISPLAY_CM, 0.0078125, device=yr.SignalDevice.CLICK)
    p.set_signal("right", U.DISPLAY_CM, (0.0078125, -0.0078125), device=yr.SignalDevice.CLICK,
                 bounds={"lo": (-20, -15), "hi": (20, 15.5)}, late_s=0.004)
    assert p.signals == {
        "left": {"adapter": yr.Adapter.RAW_MOUSE, "units": U.DISPLAY_CM, "per_count": (0.0078125, 0.0078125),
                 "device": yr.SignalDevice.CLICK, "bounds": None, "late": None, "tracker": None, "eye": None},
        "right": {"adapter": yr.Adapter.RAW_MOUSE, "units": U.DISPLAY_CM, "per_count": (0.0078125, -0.0078125),
                  "device": yr.SignalDevice.CLICK, "bounds": {"lo": (-20.0, -15.0), "hi": (20.0, 15.5)},
                  "late": 0.004, "tracker": None, "eye": None},
    }
    sig = p.signals["left"]
    assert sig["adapter"] is yr.Adapter.RAW_MOUSE and sig["units"] is U.DISPLAY_CM
    assert sig["device"] is yr.SignalDevice.CLICK
    assert p.hash != h0
    assert '"per_count": 0.0078125,' in p.text and '"late_s": 0.004,' in p.text
    q = yr.parse(p.text)
    assert q.signals == p.signals and q.hash == p.hash
    # refused with the reader's message, and nothing changes
    h1 = p.hash
    with pytest.raises(ValueError, match="device \"any\" takes every mouse"):
        p.set_signal("hand", U.DISPLAY_PX, 0.25)
    with pytest.raises(ValueError, match="per_count: must not be 0"):
        p.set_signal("left", U.DISPLAY_CM, (1, 0), device=yr.SignalDevice.CLICK)
    with pytest.raises(ValueError, match="lo below hi"):
        p.set_signal("left", U.DISPLAY_CM, 1, device=yr.SignalDevice.CLICK, bounds={"lo": (1, 0), "hi": (0, 1)})
    for bad in ("display_cm", "cm", 2, yr.SignalDevice.CLICK, None):
        with pytest.raises(TypeError, match="units: expected ysp.rigfile.Units"):
            p.set_signal("left", bad, 1)
    for bad in ("click", 1, U.DISPLAY_CM, None):
        with pytest.raises(TypeError, match="device: expected ysp.rigfile.SignalDevice"):
            p.set_signal("left", U.DISPLAY_CM, 1, device=bad)
    with pytest.raises(ValueError):
        p.set_signal("left", U.DISPLAY_CM, 1, late_s=2)
    with pytest.raises(TypeError):
        p.set_signal("left", U.DISPLAY_CM, (1, 2, 3))
    with pytest.raises(yr.Error):
        p.set_signal("bad name", U.DISPLAY_CM, 1, device=yr.SignalDevice.CLICK)
    assert p.hash == h1 and sorted(p.signals) == ["left", "right"]
    # the factors: the same units 1; display units through view only
    assert p.units_factor(U.DISPLAY_CM, U.DISPLAY_CM) == 1.0
    assert p.units_factor(U.DISPLAY_CM, U.DISPLAY_PX) == 0.0
    p.set_view(570, 518.4, 1920)
    assert p.units_factor(U.DISPLAY_CM, U.DISPLAY_PX) == 10 * 1920 / 518.4
    assert p.units_factor(U.DISPLAY_DEG, U.DISPLAY_PX) == p.ppd
    assert p.units_factor(U.WORKSPACE_CM, U.DISPLAY_CM) == 0.0
    for bad in ("display_cm", 2, yr.Check.OK):
        with pytest.raises(TypeError, match="from_units: expected ysp.rigfile.Units"):
            p.units_factor(bad, U.DISPLAY_PX)
        with pytest.raises(TypeError, match="to_units: expected ysp.rigfile.Units"):
            p.units_factor(U.DISPLAY_PX, bad)
    p.clear_view()
    assert p.remove_signal("left") and p.remove_signal("right") and not p.remove_signal("right")
    assert p.hash == h0


def test_eye_signals():
    # rigfile.h v0.12.0: a gaze signal role read from an eye tracker role
    U, E = yr.Units, yr.Eye
    p = yr.Profile("booth-2")
    p.bind("tracker", yr.Family.EYELINK, "eyelink:100.1.1.1")
    p.bind("emu", yr.Family.MOUSE, "mouse:")
    p.bind("resp", yb.Family.XID, "serial:0403:6001:FT4ABC12:")
    h0 = p.hash
    p.set_eye_signal("gaze", "tracker", E.LEFT, U.DISPLAY_PX, late_s=0.006)
    p.set_eye_signal("desk", "emu", E.BOTH, U.DEVICE)
    assert p.signals == {
        "gaze": {"adapter": yr.Adapter.EYE, "units": U.DISPLAY_PX, "per_count": None, "device": None, "bounds": None,
                 "late": 0.006, "tracker": "tracker", "eye": E.LEFT},
        "desk": {"adapter": yr.Adapter.EYE, "units": U.DEVICE, "per_count": None, "device": None, "bounds": None,
                 "late": None, "tracker": "emu", "eye": E.BOTH},
    }
    assert '"adapter": "eye",' in p.text and '"eye": "left",' in p.text and '"role": "tracker",' in p.text
    q = yr.parse(p.text)
    assert q.signals == p.signals and q.hash == p.hash
    h1 = p.hash
    assert h1 != h0
    # refused with the reader's message, and nothing changes
    with pytest.raises(ValueError, match="eye tracker"):
        p.set_eye_signal("gaze", "resp", E.LEFT, U.DISPLAY_PX)
    with pytest.raises(ValueError, match="eye tracker"):
        p.set_eye_signal("gaze", "nobody", E.LEFT, U.DISPLAY_PX)
    with pytest.raises(ValueError, match="display_px or device"):
        p.set_eye_signal("gaze", "tracker", E.LEFT, U.DISPLAY_CM)
    with pytest.raises(ValueError):
        p.set_eye_signal("gaze", "tracker", E.LEFT, U.DISPLAY_PX, late_s=2)
    with pytest.raises(ValueError, match="role name"):
        p.set_eye_signal("gaze", "t" * 40, E.LEFT, U.DISPLAY_PX)
    for bad in ("left", 1, U.DISPLAY_PX, None):
        with pytest.raises(TypeError, match="eye: expected ysp.rigfile.Eye"):
            p.set_eye_signal("gaze", "tracker", bad, U.DISPLAY_PX)
    assert p.hash == h1
    # the role a signal reads stays an eye tracker
    with pytest.raises(yr.Error, match="an eye signal reads the role"):
        p.bind("tracker", yb.Family.XID, "serial:0403:6001:FT4ABC13:")
    assert not p.remove("tracker")
    p.bind("tracker", yr.Family.MOUSE, "mouse:")
    assert p.signals["gaze"]["tracker"] == "tracker"
    # an eye signal made a raw mouse: the role and eye go, and it writes
    p.set_signal("desk", U.DISPLAY_PX, 0.5)
    assert p.signals["desk"]["tracker"] is None and p.signals["desk"]["eye"] is None
    assert yr.parse(p.text).signals["desk"]["adapter"] == yr.Adapter.RAW_MOUSE
    assert p.remove("emu")
    assert p.remove_signal("gaze") and p.remove("tracker")


EYEDPX = (
    '{"format": "ysp-rig 1", "rig": "eye-rig", "written": "2026-12-13T10:00:00Z", "roles": {\n'
    ' "eye": {"family": "eyelink", "key": "eyelink:100.1.1.1",\n'
    '         "options": {"clock": "sdk", "max_width_s": 0.002}},\n'
    ' "neon": {"family": "pupil_neon", "key": "pupil_neon:192.168.1.20:8080/MOD-7", "options": {"tcp": true}},\n'
    ' "core": {"family": "pupil_core", "key": "pupil_core:[2001:db8::1]:50020"},\n'
    ' "vpixx": {"family": "dpx", "key": "dpx:", "pulse_s": 0.001,\n'
    '           "options": {"model": "VIEWPixx", "din": {"box": 255, "sync": 256, "active_low": 0},\n'
    '                       "debounce": true, "pixel_mode": "gb", "ceiling": true}}\n'
    '}}\n')


def test_eye_and_dpx_roles():
    ye = pytest.importorskip("ysp.eye")
    ydpx = pytest.importorskip("ysp.dpx")
    p = yr.parse(EYEDPX)
    assert p.role("eye")["family"] is yr.Family.EYELINK and p.role("eye")["dpx"] is None
    assert p.role("eye")["eye"] == {"host": "100.1.1.1", "port": 0, "serial": "", "clock": ye.Clock.SDK,
                                    "max_width": 0.002, "tcp": False, "camera": "", "camera_size": None, "threads": None, "workers": None, "cpus": [], "edf": True,
                                    "commands": [], "restore": []}
    assert p.role("eye")["eye"]["clock"] is ye.Clock.SDK
    assert p.role("neon")["eye"] == {"host": "192.168.1.20", "port": 8080, "serial": "MOD-7",
                                     "clock": ye.Clock.BRACKET, "max_width": None, "tcp": True, "camera": "", "camera_size": None, "threads": None, "workers": None, "cpus": [], "edf": True,
                                    "commands": [], "restore": []}
    assert p.role("core")["family"] is yr.Family.PUPIL_CORE and p.role("core")["eye"]["port"] == 50020
    v = p.role("vpixx")
    assert v["family"] is yr.Family.DPX and v["eye"] is None and v["pulse"] == 0.001
    assert v["dpx"] == {"model": ydpx.Model.VIEWPIXX, "din": {"box": 255, "sync": 256, "active_low": 0},
                        "debounce": True, "pixel_mode": ydpx.PixelMode.GB, "rear": False, "ceiling": True}
    assert v["dpx"]["model"] is ydpx.Model.VIEWPIXX and v["dpx"]["pixel_mode"] is ydpx.PixelMode.GB
    t = yr.parse(profile_text("0" * 64, "1" * 64)).role("trig")
    assert t["eye"] is None and t["dpx"] is None
    # desc(): the keyword arguments of Tracker and Dpx, the members theirs
    assert p.desc("eye") == {"backend": ye.Backend.EYELINK, "address": "100.1.1.1", "port": 0, "role": "eye",
                             "clock": ye.Clock.SDK, "neon_tcp": False, "max_width": 0.002}
    assert p.desc("neon") == {"backend": ye.Backend.PUPIL_NEON, "address": "192.168.1.20", "port": 8080,
                              "role": "neon", "clock": ye.Clock.BRACKET, "neon_tcp": True, "serial": "MOD-7"}
    assert p.desc("core")["backend"] is ye.Backend.PUPIL_CORE
    assert p.desc("vpixx") == {"role": "vpixx", "key": "dpx:", "debounce": True, "box_bits": 255,
                               "sync_bits": 256, "active_low": 0}
    q = yr.parse(p.text)                          # round trip keeps the bytes and the hash
    assert q.text == p.text and q.hash == p.hash


def test_edf_option():
    # 0.9.0.0: an EyeLink role's "edf": false (a tracker another program
    # records with); true is the default and is not written
    pytest.importorskip("ysp.eye")
    p = yr.parse(EYEDPX)
    h0, t0 = p.hash, p.text
    assert p.role("eye")["eye"]["edf"] is True and p.role("neon")["eye"]["edf"] is True
    p.set_option("eye", "edf", False)
    assert p.role("eye")["eye"]["edf"] is False and '"edf": false' in p.text and p.hash != h0
    q = yr.parse(p.text)
    assert q.role("eye")["eye"]["edf"] is False and q.hash == p.hash
    assert "edf" not in p.desc("eye")              # no desc field: the program reads role()
    p.set_option("eye", "edf", True)
    assert p.hash == h0 and p.text == t0
    p.set_option("eye", "edf", False)
    p.set_option("eye", "edf", None)
    assert p.hash == h0
    with pytest.raises(ValueError, match="roles.neon.options.edf: family pupil_neon has no edf"):
        p.set_option("neon", "edf", False)
    with pytest.raises(ValueError, match="roles.eye.options.edf: must be true or false"):
        p.set_option("eye", "edf", 0)
    with pytest.raises(yr.Error, match="roles.core.options.edf"):
        yr.parse(EYEDPX.replace('"pupil_core:[2001:db8::1]:50020"}', '"pupil_core:[2001:db8::1]:50020", "options": {"edf": false}}'))
    assert p.hash == h0


def test_commands_and_restore():
    # 0.11.0.0: an eyelink role's commands and restore lists, a pupil_core
    # role's commands; desc() gives them to ysp.eye.Tracker (ysp-eye 0.8.0;
    # 0.11.1.0: the restore list as eyelink_restore)
    ye = pytest.importorskip("ysp.eye")
    p = yr.parse(EYEDPX)
    h0, t0 = p.hash, p.text
    p.set_option("eye", "commands", ["calibration_type = HV5", "sample_rate = 500"])
    p.set_option("eye", "restore", ["sample_rate"])
    p.set_option("core", "commands", ["C"])
    e = p.role("eye")["eye"]
    assert e["commands"] == ["calibration_type = HV5", "sample_rate = 500"] and e["restore"] == ["sample_rate"]
    assert p.role("core")["eye"]["commands"] == ["C"] and p.role("neon")["eye"]["commands"] == []
    assert '"restore": ["sample_rate"]' in p.text and p.hash != h0
    q = yr.parse(p.text)
    assert q.hash == p.hash and q.role("eye")["eye"]["restore"] == ["sample_rate"]
    d = p.desc("eye")
    assert d["commands"] == ["calibration_type = HV5", "sample_rate = 500"] and d["eyelink_restore"] == ["sample_rate"]
    assert "eyelink_restore" not in p.desc("core") and p.desc("core")["commands"] == ["C"]
    assert "commands" not in p.desc("neon")
    # the Tracker takes the desc's lists as they are (the fake library)
    ye.fake_reset()
    t = ye.Tracker(**d, fake=True, no_elevate=True)
    try:
        assert t.wait_running(2)
        assert list(t.eyelink_saved()) == ["sample_rate"] and t.stats()["commands_failed"] == 0
    finally:
        t.close()
    with pytest.raises(ValueError, match="roles.core.options.restore: family pupil_core has no restore"):
        p.set_option("core", "restore", ["x"])
    with pytest.raises(ValueError, match="roles.neon.options.commands: family pupil_neon has no commands"):
        p.set_option("neon", "commands", ["x"])
    with pytest.raises(ValueError, match=r"roles.eye.options.restore: \[0\] is not a variable's name"):
        p.set_option("eye", "restore", ["sample rate"])
    with pytest.raises(ValueError, match="roles.eye.options.commands: must be a list of commands, at least one"):
        p.set_option("eye", "commands", [])
    with pytest.raises(ValueError, match=r"roles.eye.options.commands: \[0\] is not a command"):
        p.set_option("eye", "commands", ["a\nb"])
    p.set_option("eye", "commands", None)
    p.set_option("eye", "restore", None)
    p.set_option("core", "commands", None)
    assert p.hash == h0 and p.text == t0


def test_eye_and_dpx_refusals_name_the_field():
    bad = (
        (EYEDPX.replace('"clock": "sdk"', '"clock": "host"'), "roles.eye.options.clock"),
        (EYEDPX.replace('"tcp": true', '"clock": "sdk"'), "roles.neon.options.clock"),
        (EYEDPX.replace('"sync": 256', '"sync": 1'), "roles.vpixx.options.din"),
        (EYEDPX.replace('"pixel_mode": "gb"', '"pixel_mode": "r"'), "roles.vpixx.options.pixel_mode"),
        (EYEDPX.replace(':50020"', ':0"'), "roles.core.key"),
        (EYEDPX.replace('"family": "dpx"', '"family": "line"'), "roles.vpixx.key"),
    )
    for text, field in bad:
        with pytest.raises(yr.Error) as ei:
            yr.parse(text)
        assert field in ei.value.args[0], ei.value.args[0]


def test_set_option():
    pytest.importorskip("ysp.eye")
    pytest.importorskip("ysp.dpx")
    p = yr.parse(EYEDPX)
    h0 = p.hash
    p.set_option("eye", "clock", "bracket")
    p.set_option("eye", "max_width_s", None)
    assert p.role("eye")["eye"]["clock"].name == "BRACKET" and p.role("eye")["eye"]["max_width"] is None
    p.set_option("neon", "tcp", False)
    p.set_option("core", "max_width_s", 0.01)
    assert not p.role("neon")["eye"]["tcp"] and p.role("core")["eye"]["max_width"] == 0.01
    p.set_option("vpixx", "din", {"box": 1, "sync": 2, "active_low": 0})
    p.set_option("vpixx", "pixel_mode", "b")
    p.set_option("vpixx", "rear", True)
    p.set_option("vpixx", "model", None)
    p.set_option("vpixx", "buttons", {"16": "blue"})
    d = p.role("vpixx")["dpx"]
    assert d["din"] == {"box": 1, "sync": 2, "active_low": 0} and d["pixel_mode"].name == "B" and d["rear"]
    assert d["model"] is None and p.role("vpixx")["buttons"] == {"16": "blue"}
    assert yr.parse(p.text).hash == p.hash != h0
    # refused with the reader's message, and nothing changes
    h1 = p.hash
    with pytest.raises(ValueError, match="roles.neon.options.clock: family pupil_neon has no clock"):
        p.set_option("neon", "clock", "sdk")
    with pytest.raises(ValueError, match="box and sync share a bit"):
        p.set_option("vpixx", "din", {"box": 3, "sync": 2, "active_low": 0})
    with pytest.raises(ValueError, match="must be true or false"):
        p.set_option("vpixx", "rear", 1)
    with pytest.raises(ValueError, match="a dpx button code is a DIN bit"):
        p.set_option("vpixx", "buttons", {"17": "x"})
    with pytest.raises(ValueError, match="unknown key"):
        p.set_option("vpixx", "colour", "red")
    # a removal of a name the family lacks is refused too, as the reader would
    with pytest.raises(ValueError, match=r'roles.vpixx.options: unknown key "bogus"'):
        p.set_option("vpixx", "bogus", None)
    with pytest.raises(ValueError, match="family pupil_core has no tcp"):
        p.set_option("core", "tcp", None)
    with pytest.raises(ValueError, match="roles.vpixx.options.model: larger than 1048576 bytes"):
        p.set_option("vpixx", "model", "a" * (1 << 20))
    with pytest.raises(ValueError, match="not an option name"):
        p.set_option("vpixx", "pixel mode", "b")
    with pytest.raises(yr.Missing):
        p.set_option("nope", "tcp", True)
    with pytest.raises(TypeError):
        p.set_option("neon", "tcp", object())
    assert p.hash == h1
    # back to the file's options, back to its hash
    p.set_option("eye", "clock", "sdk")
    p.set_option("eye", "max_width_s", 0.002)
    p.set_option("neon", "tcp", True)
    p.set_option("core", "max_width_s", None)
    for k, v in (("din", {"box": 255, "sync": 256, "active_low": 0}), ("pixel_mode", "gb"), ("rear", None),
                 ("model", "VIEWPixx"), ("buttons", None)):
        p.set_option("vpixx", k, v)
    assert p.hash == h0


def test_bind_eye_and_dpx():
    pytest.importorskip("ysp.eye")
    pytest.importorskip("ysp.dpx")
    F = yr.Family
    p = yr.Profile("r")
    p.bind("eye", F.EYELINK, "eyelink:100.1.1.1")
    p.bind("neon", F.PUPIL_NEON, "pupil_neon:neon.local:8080")
    p.bind("io", F.DPX, "dpx:")
    assert p.role("neon")["eye"]["host"] == "neon.local" and p.role("io")["dpx"]["din"] is None
    with pytest.raises(yr.Error):
        p.bind("e", F.PUPIL_CORE, "pupil_core:host")          # no port
    with pytest.raises(yr.Error):
        p.bind("e", F.EYELINK, "eyelink:tracker.lab")         # libeyelink_core takes dotted IPv4 only
    with pytest.raises(yr.Error):
        p.bind("e", F.PUPIL_NEON, "pupil_neon:[2001:db8::1]:8080")   # eye.h's Neon client: no IPv6
    with pytest.raises(yr.Error):
        p.bind("e", F.PUPIL_CORE, "pupil_core:[fe80::1]:50020")      # link-local needs a zone
    with pytest.raises(yr.Error):
        p.bind("e", F.EYELINK, "eyelink:100.1.1.1/SN1")       # EyeLink reports no serial
    with pytest.raises(yr.Error):
        p.bind("e", F.DPX, "eyelink:100.1.1.1")               # the key names another family
    assert yr.parse(p.text).hash == p.hash


MOUSECAM = (
    '{"format": "ysp-rig 1", "rig": "cam-rig", "written": "2026-12-14T10:00:00Z",\n'
    ' "view": {"distance_mm": 570, "width_mm": 518.4, "width_px": 1920}, "roles": {\n'
    ' "emu": {"family": "mouse", "key": "mouse:"},\n'
    ' "cam": {"family": "webcam", "key": "webcam:Integrated Camera: Integrated C",\n'
    '         "options": {"camera_size": [1280, 720], "cpus": [2, 5, 64], "threads": 3, "workers": 1}}\n'
    '}}\n')


def test_mouse_and_webcam_roles(tmp_path):
    ye = pytest.importorskip("ysp.eye")
    p = yr.parse(MOUSECAM)
    assert p.role("emu")["family"] is yr.Family.MOUSE and p.role("cam")["family"] is yr.Family.WEBCAM
    assert p.role("emu")["eye"] == {"host": "", "port": 0, "serial": "", "clock": ye.Clock.BRACKET,
                                    "max_width": None, "tcp": False, "camera": "", "camera_size": None, "threads": None, "workers": None, "cpus": [], "edf": True,
                                    "commands": [], "restore": []}
    e = p.role("cam")["eye"]
    assert e["camera"] == "Integrated Camera: Integrated C" and e["camera_size"] == (1280, 720)
    assert e["threads"] == 3 and e["workers"] == 1 and e["cpus"] == [2, 5, 64]
    # the mouse has no address; the webcam's cam= holds what the rig names
    assert p.desc("emu") == {"backend": ye.Backend.MOUSE, "port": 0, "role": "emu", "clock": ye.Clock.BRACKET,
                             "neon_tcp": False}
    d = p.desc("cam")
    cam = d.pop("cam")
    assert d == {"backend": ye.Backend.WEBCAM, "port": 0, "role": "cam", "clock": ye.Clock.BRACKET, "neon_tcp": False}
    ppd = cam.pop("ppd")
    assert abs(ppd - p.ppd) < 1e-4 * p.ppd
    assert cam == {"max_w": 1280, "max_h": 720, "threads": 3, "workers": 1, "cpus": [2, 5, 64]}
    # Tracker takes every key: the open gets as far as loading the runtime
    d = p.desc("cam")
    d["cam"]["model_dir"] = str(tmp_path)
    with pytest.raises(ye.Error, match="ONNX Runtime"):
        ye.Tracker(**d, screen=(1920, 1080), lib_path=os.path.join(os.sep, "no", "such", "libonnxruntime.so"),
                   no_elevate=True)
    # a webcam role that names nothing: cam= is empty (ysp.eye's defaults), no ppd without view
    bare = yr.parse(MOUSECAM.replace(',\n         "options": {"camera_size": [1280, 720], "cpus": [2, 5, 64], "threads": 3, "workers": 1}', '')
                    .replace(' "view": {"distance_mm": 570, "width_mm": 518.4, "width_px": 1920},', ''))
    assert bare.desc("cam")["cam"] == {}
    # no tier 1 from the profile: neither has a device clock to fit (the tracker reports the mouse SIM)
    assert p.source("emu")["tier"] is yin.Tier.UNKNOWN is p.source("cam")["tier"]
    assert yr.parse(p.text).hash == p.hash
    # set_option: the reader's rules, the canonical order
    h0 = p.hash
    p.set_option("cam", "cpus", [7, 3])
    assert p.role("cam")["eye"]["cpus"] == [3, 7] and '"cpus": [3, 7]' in p.text.replace("\n", "").replace("  ", "")
    p.set_option("cam", "cpus", [2, 5, 64])
    assert p.hash == h0
    for name, value, msg in (("cpus", [1, 1], "CPU 1 is listed twice"), ("cpus", [], "at least one"),
                             ("cpus", [1024], "roles.cam.options.cpus"), ("workers", 0, "roles.cam.options.workers"),
                             ("camera_size", [8, 8], "roles.cam.options.camera_size"),
                             ("threads", 65, "roles.cam.options.threads")):
        with pytest.raises(ValueError, match=msg):
            p.set_option("cam", name, value)
    with pytest.raises(ValueError, match="family mouse has no threads"):
        p.set_option("emu", "threads", 2)
    assert p.hash == h0


def test_mouse_and_webcam_refusals_name_the_field():
    bad = (
        (MOUSECAM.replace('"mouse:"', '"mouse:1"'), "roles.emu.key"),
        (MOUSECAM.replace('"key": "mouse:"', '"key": "mouse:", "latency": {"n": 1}'), "roles.emu.latency"),
        (MOUSECAM.replace('"workers": 1', '"workers": 3'), "roles.cam.options.workers"),
        (MOUSECAM.replace('"cpus": [2, 5, 64]', '"cpus": [2, 2]'), "roles.cam.options.cpus"),
        (MOUSECAM.replace('[1280, 720]', '[1280]'), "roles.cam.options.camera_size"),
        (MOUSECAM.replace('"family": "webcam"', '"family": "mouse"'), "roles.cam.key"),
    )
    for text, field in bad:
        with pytest.raises(yr.Error) as ei:
            yr.parse(text)
        assert field in ei.value.args[0], ei.value.args[0]


def test_bind_mouse_and_webcam():
    pytest.importorskip("ysp.eye")
    F = yr.Family
    p = yr.Profile("r")
    p.bind("emu", F.MOUSE, "mouse:")
    p.bind("cam", F.WEBCAM, "webcam:USB Camera/2")     # a '/' is part of an SDL camera name
    assert p.role("cam")["eye"]["camera"] == "USB Camera/2"
    p.set_option("cam", "workers", 2)
    p.bind("cam", F.EYELINK, "eyelink:100.1.1.1")      # another family drops the webcam's options
    assert p.role("cam")["eye"]["workers"] is None and p.role("cam")["eye"]["camera"] == ""
    for fam, key in ((F.MOUSE, "mouse:0"), (F.WEBCAM, "webcam:a\tb"), (F.WEBCAM, "webcam:" + "x" * 128),
                     (F.WEBCAM, "mouse:")):
        with pytest.raises(yr.Error):
            p.bind("e", fam, key)
    assert yr.parse(p.text).hash == p.hash


def test_round_trip_mouse_desc_to_tracker():
    ye = pytest.importorskip("ysp.eye")
    p = yr.parse(MOUSECAM)
    with ye.Tracker(**p.desc("emu"), mouse={"ppd": p.ppd}) as t:
        assert t.wait_running(3.0)
        assert t.source()["tier"] is yin.Tier.SIM


# ---- enums: one class each, the members of the module that takes them -----------


def test_enum_classes():
    assert issubclass(yr.Family, enum.IntEnum) and issubclass(yr.Check, enum.IntEnum)
    assert [m.name for m in yr.Family] == ["LSL", "EYELINK", "PUPIL_NEON", "PUPIL_CORE", "DPX", "MOUSE", "WEBCAM"]
    assert yr.Family.LSL == 64 and yr.Family.DPX == 68 and yr.Family.MOUSE == 69 and yr.Family.WEBCAM == 70
    assert [m.name for m in yr.Check] == ["NONE", "OK", "MISSING", "CHANGED", "DIFFERS", "NOT_RUN"]
    assert yr.ErrorCode.OK == 0 and yr.ErrorCode.FULL == -7
    assert [m.name for m in yr.Units] == ["DISPLAY_PX", "DISPLAY_CM", "DISPLAY_DEG", "WORKSPACE_CM", "DEVICE"]
    assert [m.name for m in yr.SignalDevice] == ["ANY", "CLICK"] and [m.name for m in yr.Adapter] == ["RAW_MOUSE", "EYE"]
    assert [m.name for m in yr.Eye] == ["LEFT", "RIGHT", "BOTH"] and yr.Eye.LEFT == 1
    # no value in both family classes: a role's family is a member of one
    assert not {int(m) for m in yr.Family} & {int(m) for m in yb.Family}


def test_one_spelling():
    """The sets other modules own are theirs, not re-exported; no flat
    constants, no *_name twins (docs/bindings.md, "One way: enums")."""
    public = {n for n in dir(yr) if not n.startswith("_")}
    assert public == {"Adapter", "Check", "Error", "ErrorCode", "Eye", "FORMAT", "Family", "Folder", "MAX_ROLES",
                      "Missing", "Profile", "SignalDevice", "Units", "dir", "load", "load_file", "parse", "path"}


def test_error_args_carry_a_code_member():
    with pytest.raises(yr.Missing) as ei:
        yr.Profile("r").role("nope")
    assert ei.value.args[1] is yr.ErrorCode.MISSING


# ---- round trips: desc() straight into the class that opens the role -------------


def test_round_trip_eye_desc_to_tracker():
    ye = pytest.importorskip("ysp.eye")
    p = yr.parse(EYEDPX)
    with ye.Tracker(**p.desc("eye"), fake=True) as t:
        assert t.wait_running(3.0)
        assert t.source()["kind"] is yin.Kind.EYE


def test_round_trip_dpx_desc_to_dpx():
    ydpx = pytest.importorskip("ysp.dpx")
    p = yr.parse(EYEDPX)
    # pixel mode GB needs VIEWPixx firmware 48 or later; ceiling, a PROPixx
    sim = ydpx.Sim(models=[ydpx.Model.VIEWPIXX, ydpx.Model.PROPIXX], firmware={ydpx.Model.VIEWPIXX: 48})
    role = p.role("vpixx")["dpx"]
    with ydpx.Dpx(**p.desc("vpixx"), lib=sim) as dev:
        # yrig_dpx_setup()'s calls, with the role's members as they come
        assert role["model"] is dev.identity()["model"]
        dev.pixel_mode(role["pixel_mode"])
        dev.orient(rear=role["rear"], ceiling=role["ceiling"])


def test_missing_eye_or_dpx_distribution_is_named():
    """Without ysp-eye (or ysp-dpx), reading such a role raises ImportError
    that names the distribution; box roles still read, and so does a dpx
    role's desc(), which holds nothing of ysp.dpx's. In a child
    interpreter: a class imported once stays cached in this one."""
    import subprocess
    code = (
        "import sys\n"
        "sys.modules['ysp.eye'] = sys.modules['ysp.dpx'] = None   # as if not installed\n"
        "import ysp.rigfile as yr\n"
        "p = yr.parse(sys.argv[1])\n"
        "assert p.role('trig')['family'].name == 'TRIGGERBOX'\n"
        "assert p.desc('vpixx')['key'] == 'dpx:'\n"
        "for f, role, dist in ((p.role, 'eye', 'ysp-eye'), (p.desc, 'eye', 'ysp-eye'), (p.role, 'vpixx', 'ysp-dpx')):\n"
        "    if True:\n"
        "        try:\n"
        "            f(role)\n"
        "        except ImportError as e:\n"
        "            assert dist in str(e), str(e)\n"
        "        else:\n"
        "            raise SystemExit('no ImportError for ' + role)\n"
        "print('ok')\n")
    text = EYEDPX.replace(' "eye":', ' "trig": {"family": "triggerbox", "key": "serial:0403:6001:TB0123:"},\n "eye":', 1)
    r = subprocess.run([sys.executable, "-c", code, text], capture_output=True, text=True)
    assert r.returncode == 0 and r.stdout.strip() == "ok", r.stderr + r.stdout


def test_audio_and_monitor():
    p = yr.Profile("booth-2")
    assert p.audio is None and p.monitor is None
    h0 = p.hash
    p.set_audio("ALC3246 Analog")
    assert p.audio == {"device": "ALC3246 Analog"}
    p.set_monitor(name='MD-2402 24"', bounds=(-1920, 0, 1920, 1080))
    assert p.monitor == {"name": 'MD-2402 24"', "bounds": (-1920, 0, 1920, 1080)}
    text = p.text
    # canonical: audio first, monitor after format, bounds before name
    assert text.index('"audio"') < text.index('"format"') < text.index('"monitor"') < text.index('"rig"')
    assert '"bounds": [-1920, 0, 1920, 1080]' in text
    q = yr.parse(text)
    assert q.audio == p.audio and q.monitor == p.monitor and q.hash == p.hash != h0
    p.set_monitor(bounds=(0, 0, 1, 1))
    assert p.monitor == {"name": None, "bounds": (0, 0, 1, 1)}
    p.set_monitor("DP-1")
    assert p.monitor == {"name": "DP-1", "bounds": None}
    # refused with the reader's message; nothing changes
    before = (p.audio, p.monitor, p.hash)
    for bad, says in (("x" * 256, "audio.device: must be 1 to 255 bytes"), ("a\tb", "control character"),
                      ("", "audio.device")):
        with pytest.raises(ValueError, match=re.escape(says)):
            p.set_audio(bad)
    for kw, says in (({"name": "n" * 64}, "monitor.name: must be 1 to 63 bytes"),
                     ({"bounds": (0, 0, 0, 1)}, "monitor.bounds: 0 is out of range"),
                     ({"bounds": (-1000001, 0, 1, 1)}, "monitor.bounds: -1000001 is out of range"),
                     ({"name": "x", "bounds": (0, 0, 1, 1000001)}, "1000001 is out of range"),
                     ({}, "needs name, bounds or both")):
        with pytest.raises(ValueError, match=re.escape(says)):
            p.set_monitor(**kw)
    for bad in ((0, 0, 1), (0, 0, 1.0, 1), (0, True, 1, 1), "0,0,1,1x"):
        with pytest.raises(TypeError, match="bounds"):
            p.set_monitor(bounds=bad)
    assert (p.audio, p.monitor, p.hash) == before
    p.clear_audio()
    p.clear_monitor()
    assert p.audio is None and p.monitor is None and p.hash == h0
    with pytest.raises(yr.Error, match="monitor: needs name, bounds or both"):
        yr.parse('{"format":"ysp-rig 1","rig":"r","written":"2026-01-01T00:00:00Z","roles":{},"monitor":{}}')
