"""Tests for ysp-vis on the simulated display (Backend.SIM): no window, no GPU.

tests/adapt/ checks ysp/screen.h itself. Here: the binding drives it as the C
API does. The package and its shared tables, the options and their refusals,
the frame loop (begin, flip, flip_at, wait_flip) and its records in seconds
with exact ns, the record ring, the order errors, aborts, events, window
calls without a window, the phase A draw path on gfx's null backend, close.
tests/test_window.py opens a real window (local only).
"""
import enum
import math
import os
import re
import subprocess
import sys
import threading
import time

import pytest

import ysp.audio
import ysp.color
import ysp.gfx as ygfx
import ysp.input
import ysp.screen as yscr
import ysp.timeline
import ysp.video as yvid
from ysp import _vis

HERE = os.path.dirname(os.path.abspath(__file__))
PERIOD = 0.004    # a fast simulated display keeps the tests short
PERIOD_NS = 4_000_000


def sim(**kw):
    kw.setdefault("backend", yscr.Backend.SIM)
    kw.setdefault("sim_period", PERIOD)
    return yscr.Screen(**kw)


def test_version_matches_pyproject():
    with open(os.path.join(HERE, "..", "pyproject.toml")) as f:
        v = re.search(r'^version = "([^"]+)"', f.read(), re.M).group(1)
    assert yscr.__version__ == v
    assert ygfx.__version__ == v and yvid.__version__ == v
    # The distribution tracks screen.h's version, with a fourth number for a
    # change of the binding alone (docs/bindings.md, ysp-vis).
    assert v == yscr.HEADER_VERSION or v.startswith(yscr.HEADER_VERSION + ".")


def test_headers_and_shared_tables():
    s = _vis._shared()
    assert s["screen"] == yscr.HEADER_VERSION
    assert s["gfx"] == ygfx.HEADER_VERSION
    assert s["video"] == yvid.HEADER_VERSION
    # The owners this module calls through: the installed ysp.audio and
    # ysp.timeline, of the major.minor it was built against. ysp-audio's
    # version is its header's, with a fourth number for a binding change.
    assert ysp.audio.__version__ == s["audio"] or ysp.audio.__version__.startswith(s["audio"] + ".")
    assert s["timeline"].split(".")[:2] == ysp.timeline.__version__.split(".")[:2]
    assert s["audio"].split(".")[:2] == s["audio_built"].split(".")[:2]
    assert s["timeline"].split(".")[:2] == s["timeline_built"].split(".")[:2]
    assert s["abi"] == 1


DLL = ".dylib" if sys.platform == "darwin" else ".dll"
LINUX = sys.platform.startswith("linux")


def test_angle_dir_is_the_package_directory():
    d = os.path.normcase(os.path.abspath(yscr.ANGLE_DIR))
    assert d == os.path.normcase(os.path.dirname(os.path.abspath(_vis.__file__)))
    if LINUX:
        # no ANGLE: GLX_OML uses the system's libGL
        assert not [n for n in os.listdir(d) if n.startswith(("libEGL", "libGLESv2"))]
    else:
        assert os.path.exists(os.path.join(d, "libEGL" + DLL))
        assert os.path.exists(os.path.join(d, "libGLESv2" + DLL))
    for n in ("SDL3", "pl_mpeg", "Skribidi", "HarfBuzz", "SheenBidi", "libunibreak", "budouxc") + (() if LINUX else ("ANGLE",)):
        assert os.path.exists(os.path.join(d, "ysp_vis-LICENSE.%s.txt" % n)), n


def test_no_sdl3_dll_beside_the_module():
    # SDL3 is linked statically (docs/av_probe.md, section 5).
    d = os.path.dirname(os.path.abspath(_vis.__file__))
    assert not os.path.exists(os.path.join(d, "SDL3.dll"))
    assert not [n for n in os.listdir(d) if n.startswith("libSDL3")]


@pytest.mark.skipif(sys.platform != "darwin", reason="macOS: a window screen runs on the main thread only")
def test_window_screen_off_the_main_thread_is_refused():
    # Refused before SDL or Cocoa sees the call, so no window server is
    # needed; the sim backend has no window and opens on any thread.
    out = {}

    def run():
        try:
            yscr.Screen(windowed=True)
        except yscr.Error as e:
            out["err"] = e
        with sim() as s:
            s.begin()
            s.flip()
            out["sim"] = len(s.records()) >= 0
        try:
            yscr.displays()
        except yscr.Error as e:
            out["displays"] = e
        try:
            yscr.find_display(name="x")
        except yscr.Error as e:
            out["find"] = e

    t = threading.Thread(target=run)
    t.start()
    t.join()
    assert type(out["err"]) is yscr.Error
    assert "main thread" in str(out["err"]) and "threading.Thread" in str(out["err"])
    assert out["sim"] is True
    assert "main thread" in str(out["displays"])
    assert "main thread" in str(out["find"])


def test_enum_classes():
    # one way (docs/bindings.md, "One way: enums"): a class per set, its
    # members by the C table; no flat constants
    assert yscr.Path.SIMULATED == 4 and yscr.AbortReason.KEY == 1 and yscr.AbortReason.PANIC == 0x20
    assert yscr.FlipFlag.LATE_TARGET == 4 and yscr.Phase.EXTENSION == 6 and yscr.Backend.SIM == 7
    assert issubclass(yscr.FlipFlag, enum.IntFlag) and issubclass(yscr.CodeRisk, enum.IntFlag)
    assert issubclass(yscr.AbortReason, enum.IntFlag) and issubclass(yscr.Backend, enum.IntEnum)
    for c in (yscr.Backend, yscr.Settle, yscr.Phase, yscr.Path, yscr.SyncRule):
        assert c.__module__ == "ysp.screen"
    assert ygfx.Align.__module__ == "ysp.gfx" and yvid.Backend.__module__ == "ysp.video"
    assert yvid.Backend is not yscr.Backend and yvid.Path is not yscr.Path
    # the shared sets have one owner and are not re-exported
    assert ysp.input.Tier.SIM == 4 and ysp.input.Kind.MOUSE == 1 and ysp.input.EventType.PRESS == 1
    for mod in (yscr, ygfx, yvid):
        for name in ("Tier", "Kind", "EventType", "EventFlag", "Space", "Cones"):
            assert not hasattr(mod, name), (mod.__name__, name)
    for name in ("TIER_1", "PATH_SIMULATED", "ABORT_KEY", "FLIP_LATE_TARGET", "PHASE_GPU", "SETTLED", "PRESS",
                 "KIND_MOUSE"):
        assert not hasattr(yscr, name), name
    assert yscr.PANIC_EXIT_CODE == _vis.PANIC_EXIT_CODE and type(yscr.PANIC_EXIT_CODE) is int


def test_enum_arguments_members_only():
    # a str, a bare int, a bool, None or another class's member: TypeError
    # naming the class, before the screen opens
    for bad in ("sim", 7, True, None, yvid.Backend.AUTO):
        with pytest.raises(TypeError, match="ysp.screen.Backend"):
            yscr.Screen(backend=bad, sim_period=PERIOD)
    with pytest.raises(TypeError, match="ysp.screen.Settle"):
        sim(settle="off")
    with pytest.raises(TypeError, match="ysp.screen.Corner"):
        sim(patch=True, patch_corner="bottom_left")
    for bad in (1, "tier_1", yscr.Backend.SIM):          # ysp.input owns Tier
        with pytest.raises(TypeError, match="ysp.input.Tier"):
            sim(min_tier=bad)
    with sim(min_tier=ysp.input.Tier.UNKNOWN) as s:
        s.begin()
        s.flip()
    with sim() as s:
        s.begin()
        for bad in (0, "evaluate", ygfx.Align.CENTER):
            with pytest.raises(TypeError, match="ysp.screen.Phase"):
                s.mark(bad)
        s.flip()


def test_options_list():
    o = yscr.options()
    for k in ("windowed", "size", "display", "mode", "backend", "lead", "onset_offset", "settle", "window_thread",
              "panic", "patch", "depth", "foreground"):
        assert k in o and isinstance(o[k], str)


def test_option_refusals():
    SIM = yscr.Backend.SIM
    with pytest.raises(TypeError):
        yscr.Screen(backend=SIM, no_such_option=1)
    with pytest.raises(TypeError):
        yscr.Screen(SIM)
    with pytest.raises(yscr.ArgumentError):
        yscr.Screen(backend=SIM, sim_period=-0.01)
    with pytest.raises(yscr.ArgumentError):
        yscr.Screen(backend=SIM, sim_period=math.nan)
    with pytest.raises(yscr.ArgumentError):
        yscr.Screen(backend=SIM, size=(800,))
    with pytest.raises(yscr.ArgumentError):
        yscr.Screen(backend=SIM, depth=1.5)
    # The header's own refusals come back as Error with its message.
    with pytest.raises(yscr.Error, match="lead"):
        yscr.Screen(backend=SIM, lead=2.0)


def test_frame_loop_records():
    with sim() as s:
        assert s.open
        c = s.caps()
        assert c["backend"] is yscr.Backend.SIM and c["period_ns"] == PERIOD_NS
        assert c["kind"] is yscr.TimingKind.FIXED_GRID and type(c["worst_tier"]) is ysp.input.Tier
        assert abs(c["period"] - PERIOD) < 1e-12
        # ysp/screen.h 0.12.0 and 0.15.0: the presenter's margin (0 = the
        # core's) and whether keys get their OS event's time (METAL only)
        assert c["margin_ns"] == 0 and c["margin"] == 0.0 and c["os_input_stamps"] is False
        assert "sim" in s.describe()
        last = None
        frames = []
        for i in range(30):
            f = s.begin()
            assert isinstance(f, yscr.Frame)
            assert f.index == i
            assert f.period_ns == PERIOD_NS
            assert f.onset == f.onset_ns / 1e9
            if last is not None:
                assert f.onset_ns > last.onset_ns
            for r in f.done:
                assert isinstance(r, yscr.Record)
            frames.append(f)
            last = f
            s.flip()
        r = s.wait_flip()
        assert r.index == 29
        recs = s.records()
        assert [x.index for x in recs] == list(range(30))
        for x in recs:
            assert x.path == yscr.Path.SIMULATED and x.tier == ysp.input.Tier.SIM
            assert type(x.path) is int and type(x.flags) is int   # records stay numbers
            assert x.onset == x.onset_ns / 1e9 and x.residual_ns == x.onset_ns - x.target_ns
            assert x.missed == (x.dropped > 0)
            assert len(x.phases) == 7 and x.phases[yscr.Phase.GPU] is None
        # flip() targets the predicted onset: the record's target is the frame's.
        assert recs[5].target_ns == frames[5].onset_ns
        assert s.records() == []
        assert s.records_lost == 0
        # frame.done carried every record once, in completion order
        done = [r.index for f in frames for r in f.done]
        assert done == list(range(len(done)))


def test_flip_at_later_and_late():
    with sim() as s:
        f = s.begin()
        s.flip_at(f.onset + 3 * f.period)       # three frames later
        r = s.wait_flip()
        assert r.target_ns == f.onset_ns + 3 * PERIOD_NS
        assert r.onset_ns == r.planned_ns
        assert abs(r.residual) < 1e-6
        assert not r.late
        f = s.begin()
        s.flip_at(f.onset - 10 * f.period)       # the caller was late
        r = s.wait_flip()
        assert r.late and (r.flags & yscr.FlipFlag.LATE_TARGET)
        with pytest.raises(yscr.ArgumentError):
            s.begin()
            s.flip_at(-1.0)
        s.flip()


def test_order_errors():
    with sim() as s:
        with pytest.raises(yscr.OrderError):
            s.flip()
        s.begin()
        with pytest.raises(yscr.OrderError):
            s.begin()
        s.flip()
        with pytest.raises(yscr.ArgumentError):
            s.mark(yscr.Phase.SWAP)


def test_marks_go_to_phases():
    with sim() as s:
        s.begin()
        s.mark(yscr.Phase.EVALUATE)
        s.flip()
        r = s.wait_flip()
        assert r.phases[yscr.Phase.EVALUATE] is not None
        # screen.h 0.20.0: a renderer extension's time has its own phase
        s.begin()
        t = time.perf_counter()
        while time.perf_counter() - t < 0.002:
            pass
        s.mark(yscr.Phase.EXTENSION)
        s.flip()
        r = s.wait_flip()
        assert r.phases[yscr.Phase.EXTENSION] >= 0.002
        assert r.phases[yscr.Phase.SCRIPT] == 0
        with pytest.raises(yscr.ArgumentError):
            s.begin()
            s.mark(yscr.Phase.GPU)
        s.flip()


def test_request_abort_raises_abort_once():
    with sim() as s:
        s.begin()
        s.flip()
        yscr.request_abort()
        with pytest.raises(yscr.Abort) as e:
            s.begin()
        assert e.value.reasons is yscr.AbortReason.REQUEST
        assert e.value.panic is False
        assert isinstance(e.value.t, float) and isinstance(e.value.t_ns, int)
        assert not isinstance(e.value, yscr.Error)
        f = s.begin()   # the program decides: the next begin starts a frame
        s.flip()
        assert f.index >= 1


def test_events_and_window_calls_without_a_window():
    with sim() as s:
        assert s.poll() == []
        assert s.events_lost == 0
        with pytest.raises(yscr.NotImplementedError):
            s.title("block 2")
        with pytest.raises(yscr.NotImplementedError):
            s.cursor(True)
        with pytest.raises(yscr.NotImplementedError):
            s.grab(False)


def display(id, name, x, y, w, h, primary=False, x_display=""):
    mode = yscr.Mode((w, h, 60, 1, 60.0, 1 / 60, 16_666_667, 0, 1.0))
    return yscr.Display((id, name, x, y, w, h, primary, mode, x_display))


def test_display_fields():
    # x_display is an attribute, not a tuple item (0.23.0.1): unpacking the
    # 8 items of 0.23.0 keeps working
    d = display(3, "DELL U2412M", 1920, 0, 1920, 1200, x_display=":0.1")
    assert len(d) == 8 and d.x_display == ":0.1" and d.desktop.w == 1920
    id, name, x, y, w, h, primary, desktop = d
    assert (id, name, w, primary) == (3, "DELL U2412M", 1920, False)
    assert yscr.Display.n_fields == 9 and yscr.Display.n_sequence_fields == 8
    assert yscr.Display.__match_args__ == ("id", "name", "x", "y", "w", "h", "primary", "desktop")
    e = yscr.Display(tuple(d))   # 8 items: x_display left out
    assert e.x_display is None
    assert yscr.find_display("DELL U2412M", displays=[e]) is e


def test_find_display_in_a_list():
    # NAMING A DISPLAY (ysp/screen.h 0.23.0): every field given matches,
    # and one display only; find_display_in(), with no SDL call.
    a = display(1, "DELL U2412M", 0, 0, 1920, 1200, primary=True)
    b = display(2, "DELL U2412M", 1920, 0, 1920, 1200)
    c = display(3, "LG 27GN950", -2560, 0, 2560, 1440)
    lst = [a, b, c]
    assert yscr.find_display("LG 27GN950", displays=lst) is c
    assert yscr.find_display(bounds=(1920, 0, 1920, 1200), displays=lst) is b
    assert yscr.find_display("DELL U2412M", [0, 0, 1920, 1200], displays=tuple(lst)) is a
    assert yscr.find_display(name="", bounds=(-2560, 0, 2560, 1440), displays=lst) is c   # "" is no name
    # the profile's monitor as it comes from ysp.rigfile
    assert yscr.find_display(**{"name": "DELL U2412M", "bounds": (1920, 0, 1920, 1200)}, displays=lst) is b
    assert yscr.find_display(**{"name": "LG 27GN950", "bounds": None}, displays=lst) is c
    with pytest.raises(yscr.ArgumentError, match="more than one display is named 'DELL U2412M'"):
        yscr.find_display("DELL U2412M", displays=lst)
    # a near match (the name at other bounds) is refused, with the displays listed
    with pytest.raises(yscr.ArgumentError) as e:
        yscr.find_display("LG 27GN950", (0, 0, 2560, 1440), displays=lst)
    m = str(e.value)
    assert m.startswith("ysp_screen: no display is named 'LG 27GN950' at 0,0 2560x1440")
    assert "'DELL U2412M' at 0,0 1920x1200 (primary);" in m and "'LG 27GN950' at -2560,0 2560x1440;" in m
    with pytest.raises(yscr.ArgumentError, match="by its name, its bounds or both"):
        yscr.find_display(displays=lst)
    with pytest.raises(yscr.ArgumentError, match="by its name, its bounds or both"):
        yscr.find_display(name="", displays=lst)
    with pytest.raises(yscr.ArgumentError, match="displays: none"):
        yscr.find_display("DELL U2412M", displays=[])
    with pytest.raises(yscr.ArgumentError):
        yscr.find_display("x" * 300, displays=lst)   # longer than any name: matches none
    # two X screens, one monitor model each, both at 0,0: x_display tells them apart in the message
    x0 = display(5, "DELL P2419H", 0, 0, 1920, 1080, x_display=":0.0")
    x1 = display(6, "DELL P2419H", 0, 0, 1920, 1080, x_display=":0.1")
    with pytest.raises(yscr.ArgumentError) as e:
        yscr.find_display(bounds=(0, 0, 1920, 1080), displays=[x0, x1])
    assert "on :0.0;" in str(e.value) and "on :0.1;" in str(e.value)


def test_find_display_refusals():
    a = display(1, "A", 0, 0, 800, 600)
    for bad in ((0, 0, 800), (0, 0, 800, 600, 1), "0000", b"\0\0\0\0", bytearray(4), 5):
        with pytest.raises(TypeError):
            yscr.find_display(bounds=bad, displays=[a])
    for bad in ((0, 0, 800.0, 600), (0, 0, True, 600)):
        with pytest.raises(TypeError):
            yscr.find_display(bounds=bad, displays=[a])
    with pytest.raises(yscr.ArgumentError, match="out of range"):
        yscr.find_display(bounds=(0, 0, 2**31, 600), displays=[a])
    with pytest.raises(TypeError):
        yscr.find_display(name=b"A", displays=[a])
    with pytest.raises(yscr.ArgumentError, match="NUL"):
        yscr.find_display(name="A\0B", displays=[a])
    with pytest.raises(TypeError):
        yscr.find_display("A", displays=[(1, "A", 0, 0, 800, 600, False, None, "")])
    with pytest.raises(TypeError):
        yscr.find_display("A", displays=a)   # one Display, not a list
    with pytest.raises(TypeError):
        yscr.find_display("A", None, [a])    # displays is keyword-only
    # a Display whose name does not fit the header's 63 bytes is refused, not cut
    with pytest.raises(yscr.ArgumentError, match="name is 64 bytes"):
        yscr.find_display("A", displays=[display(1, "n" * 64, 0, 0, 800, 600)])
    with pytest.raises(TypeError):
        yscr.find_display("A", displays=[display(1, "A", 0, 0, 800, 600, x_display=5)])
    # an id is 0 to 2**32 - 1, not masked
    for bad in (-1, 2**32):
        with pytest.raises(yscr.ArgumentError, match="id is out of range"):
            yscr.find_display("A", displays=[display(bad, "A", 0, 0, 800, 600)])
    with pytest.raises(TypeError):
        yscr.find_display("A", displays=[display(1.0, "A", 0, 0, 800, 600)])


def test_find_display_takes_numpy_ints():
    np = pytest.importorskip("numpy")
    a = display(np.uint32(7), "A", 0, 0, 800, 600)
    b = np.array([0, 0, 800, 600], dtype=np.int64)
    assert yscr.find_display(bounds=b, displays=[a]) is a
    assert yscr.find_display(bounds=tuple(np.int32(v) for v in (0, 0, 800, 600)), displays=[a]) is a
    with pytest.raises(TypeError):
        yscr.find_display(bounds=np.array([0, 0, 800.0, 600]), displays=[a])


def test_find_display_keeps_an_error_from_index():
    # Only a TypeError from __index__ becomes "is an int"; another is the
    # caller's own.
    class Bad:
        def __index__(self):
            raise ZeroDivisionError("mine")

    a = display(1, "A", 0, 0, 800, 600)
    with pytest.raises(ZeroDivisionError, match="mine"):
        yscr.find_display(bounds=(Bad(), 0, 800, 600), displays=[a])


def test_display_of_a_sim_screen():
    # No window, so no display: None (yscr_get_display() gives zeroes).
    with sim() as s:
        assert s.display() is None
    with pytest.raises(yscr.ClosedError):
        s.display()


def test_settle_sync_patch():
    with sim(patch=True, patch_corner=yscr.Corner.BOTTOM_LEFT) as s:
        st = s.settle()
        assert st["result"] is yscr.SettleResult.SKIPPED
        assert type(st["mode"]) is yscr.Settle and type(st["source"]) is yscr.SettleSource
        assert type(st["condition"]) is yscr.SettleCondition and type(st["foreground"]) is yscr.ForegroundResult
        sy = s.sync()
        assert sy["untimed"] is False and sy["rule"] is None   # no rule fired
        s.set_patch(1.0)
        s.begin()
        s.flip()
        with pytest.raises(yscr.ArgumentError):
            s.set_patch(math.nan)


def test_closed_and_reopen():
    s = sim()
    s.close()
    assert not s.open
    with pytest.raises(yscr.ClosedError):
        s.begin()
    s.close()   # twice is fine
    with sim() as s2:
        s2.begin()
        s2.flip()


def test_busy_from_another_thread():
    with sim(sim_period=0.05) as s:
        s.begin()
        s.flip()
        started = threading.Event()
        err = []

        def other():
            started.set()
            try:
                s.wait_flip()
            except Exception as e:   # noqa: BLE001
                err.append(e)

        t = threading.Thread(target=other)
        t.start()
        started.wait()
        # wait_flip() runs without the GIL; a second call meanwhile is refused
        # or finds it done (both are fine), never both inside the header.
        try:
            s.records()
        except yscr.BusyError:
            pass
        t.join()
        assert not err


def test_gfx_phase_a_on_the_null_backend():
    with sim() as s:
        with ygfx.Gfx(s, background=0.5) as g:
            assert g.open and g.screen is s
            with pytest.raises(yscr.OrderError):
                g.begin()            # before the screen's begin()
            for _ in range(3):
                s.begin()
                g.begin()
                g.rect(0, 0, 100, 50, (1.0, 0.0, 0.0))
                g.rect(10, 10, 5, 5, 0.25)
                with pytest.raises(yscr.OrderError):
                    s.flip()         # end() first
                g.end()
                s.flip()
            with pytest.raises(yscr.ArgumentError):
                s.begin()
                g.begin()
                try:
                    g.rect(0, 0, 1, 1, (1, 2))
                finally:
                    g.end()
                    s.flip()
            with pytest.raises(yscr.RefusedError):
                ygfx.Gfx(s)          # one per screen in phase A
        assert not g.open
    # A closed screen closes its gfx.
    s = sim()
    g = ygfx.Gfx(s)
    s.close()
    assert not g.open
    with pytest.raises(yscr.ClosedError):
        g.begin()


def test_gfx_refuses_a_non_screen():
    with pytest.raises(TypeError):
        ygfx.Gfx(object())


def test_now():
    a = yscr.now()
    b = yscr.now_ns()
    assert abs(b / 1e9 - a) < 1.0
    # One clock with ysp.audio's (ysp/rt.h's real clock in both modules).
    assert abs(ysp.audio.now() - yscr.now()) < 0.5


def run_alone(code, timeout=60):
    """code in a new interpreter: a crash or a hang fails this test, not the
    session. Returns its stdout."""
    try:
        p = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        pytest.fail("no end in %d s (a hang)" % timeout)
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
    return p.stdout


def test_display_ids_hold_across_lists():
    # ysp/screen.h 0.23.1: each displays() starts SDL's video, which numbers
    # the displays anew; the header gives a display the id of its first
    # list. Before, an id from 16 lists back (8 on 2 displays) named
    # nothing. SDL's dummy video driver: one display, no window server.
    code = (
        "import ysp.screen as yscr\n"
        "first = yscr.displays()\n"
        "assert first\n"
        "for _ in range(40):\n"
        "    assert [d.id for d in yscr.displays()] == [d.id for d in first]\n"
        "    yscr.modes(first[0].id)\n"
        "d = first[0]\n"
        "assert yscr.find_display(bounds=(d.x, d.y, d.w, d.h)).id == d.id\n"
        "try:\n"
        "    yscr.modes(0x7ffffff0)\n"
        "except yscr.ArgumentError:\n"
        "    print('refused')\n")
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy")
    p = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=60, env=env)
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr)
    assert p.stdout.strip() == "refused"


def test_close_gives_a_gfx_timeline_back():
    # A gfx's timeline pins went back in the screen's close with no GIL: with
    # the gfx's pin the last reference, Timeline_dealloc ran without it and
    # crashed (SIGSEGV in 8ea71c24 and fbc8566f). They go back after the
    # close, with the GIL.
    out = run_alone(
        "import ysp.screen as yscr, ysp.gfx as ygfx, ysp.timeline as ytl\n"
        "s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "g = ygfx.Gfx(s)\n"
        "tl = ytl.Timeline(['x'])\n"
        "g.timeline(tl)\n"
        "del tl\n"
        "s.close()\n"
        "print('closed')\n")
    assert out.strip() == "closed"


def test_gfx_timeline_release_runs_after_the_lock():
    # The gfx's timeline pins go back after the close's lock: a finalizer
    # that a release runs may open a screen (which takes the lock).
    out = run_alone(
        "import ysp.screen as yscr, ysp.gfx as ygfx, ysp.timeline as ytl\n"
        "class Probe:\n"
        "    x = 0.0\n"
        "    def __del__(self):\n"
        "        with yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60):\n"
        "            print('probe')\n"
        "s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "g = ygfx.Gfx(s)\n"
        "tl = ytl.Timeline(['x'])\n"
        "tl.bind(Probe(), 'x', 'x')\n"
        "g.timeline(tl)\n"
        "del tl\n"
        "s.close()\n"
        "print('closed')\n")
    assert out.split() == ["probe", "closed"], out


def test_gfx_dropped_on_another_thread_during_close():
    # Thread B drops the last reference to a Gfx while the main thread
    # closes its screen. The close ran with the GIL released, so B's
    # Gfx_dealloc closed and freed the gfx under it (a crash in 3 of 3 runs
    # at 7562cd9b). The close now holds the GIL, and a dealloc waits while
    # another thread is in a call on the screen.
    out = run_alone(
        "import threading, ysp.screen as yscr, ysp.gfx as ygfx\n"
        "for i in range(40):\n"
        "    s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "    box = [ygfx.Gfx(s)]\n"
        "    go = threading.Event()\n"
        "    def drop():\n"
        "        go.wait()\n"
        "        box.clear()\n"
        "    t = threading.Thread(target=drop)\n"
        "    t.start()\n"
        "    go.set()\n"
        "    s.close()\n"
        "    t.join()\n"
        "print('ok')\n")
    assert out.strip() == "ok"


@pytest.mark.skipif(not hasattr(os, "fork") or sys.platform == "darwin", reason="POSIX fork; macOS: Cocoa in a forked child")
def test_screen_opens_in_a_forked_child():
    # A fork while another thread held the binding's video lock (a SIM open
    # and close in a loop) left the child's copy held, and the child's
    # open waited forever (20 of 20 children at 8ea71c24). The child resets
    # the lock.
    out = run_alone(
        "import os, signal, threading, warnings\n"
        "import ysp.screen as yscr\n"
        "stop = threading.Event()\n"
        "def churn():\n"
        "    while not stop.is_set():\n"
        "        with yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60):\n"
        "            pass\n"
        "t = threading.Thread(target=churn)\n"
        "t.start()\n"
        "codes = []\n"
        "warnings.simplefilter('ignore', DeprecationWarning)\n"
        "for _ in range(40):\n"
        "    pid = os.fork()\n"
        "    if pid == 0:\n"
        "        signal.alarm(5)\n"
        "        try:\n"
        "            with yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60):\n"
        "                pass\n"
        "            os._exit(0)\n"
        "        except BaseException:\n"
        "            os._exit(4)\n"
        "    codes.append(os.waitpid(pid, 0)[1])\n"
        "    if codes[-1]:\n"
        "        break\n"
        "stop.set()\n"
        "t.join()\n"
        "print(codes)\n", timeout=120)
    assert out.strip() == str([0] * 40), out


@pytest.mark.skipif(not hasattr(os, "fork") or sys.platform == "darwin", reason="POSIX fork; macOS: Cocoa in a forked child")
def test_forked_child_forgets_other_threads_screens():
    # The child keeps the screens its own thread opened and forgets those of
    # the parent's other threads, whose frame loops do not run there (a
    # window screen among them would refuse every list call forever).
    # _close_all() shows the list: it closes the screens listed.
    out = run_alone(
        "import os, threading, warnings\n"
        "import ysp.screen as yscr\n"
        "from ysp import _vis\n"
        "box, ready, stop = {}, threading.Event(), threading.Event()\n"
        "def hold():\n"
        "    box['other'] = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "    ready.set()\n"
        "    stop.wait()\n"
        "t = threading.Thread(target=hold)\n"
        "t.start()\n"
        "ready.wait()\n"
        "mine = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "warnings.simplefilter('ignore', DeprecationWarning)\n"
        "pid = os.fork()\n"
        "if pid == 0:\n"
        "    _vis._close_all()\n"
        "    def is_open(s):\n"
        "        try:\n"
        "            s.caps()\n"
        "            return True\n"
        "        except yscr.ClosedError:\n"
        "            return False\n"
        "    os._exit(0 if (is_open(box['other']), is_open(mine)) == (True, False) else 3)\n"
        "code = os.waitpid(pid, 0)[1]\n"
        "stop.set()\n"
        "t.join()\n"
        "print(code)\n")
    assert out.strip() == "0", out
