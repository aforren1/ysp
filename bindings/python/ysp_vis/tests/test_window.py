"""A real window, briefly: local only, not in CI (no display worth timing there).

    set YSP_VIS_WINDOW=1, then: pytest bindings/python/ysp_vis/tests/test_window.py

Opens a 1280 x 720 window on the AUTO backend with the bundled ANGLE, draws
two seconds of frames with the phase A draw path, routes the window calls
through the window thread, idles 6 s without any call (past the 4.1 to
4.6 s after which Windows marks a window that pumps nothing as hung), and
checks the frames after the gap. On macOS the backend is METAL, with no
window thread: the window's calls run on the main thread, which runs the
test; a call from another thread on the open screen is refused. On Linux
the backend is GLX_OML on the X display, with no ANGLE and no window
thread; a window is a Present copy, tier 2 (docs/screen.md, "Linux X11:
GLX_OML").
"""
import collections
import os
import sys
import threading
import time

import pytest

import ysp.gfx as ygfx
from ysp.input import Tier
import ysp.screen as yscr

pytestmark = pytest.mark.skipif(os.environ.get("YSP_VIS_WINDOW") != "1", reason="set YSP_VIS_WINDOW=1 (opens a window)")


def frames(s, g, n, color):
    out = []
    for i in range(n):
        f = s.begin()
        g.begin()
        g.rect(0, 0, 200, 120, color)
        g.end()
        s.flip()
        out.append(f)
    return out


LINUX = sys.platform.startswith("linux")
# The bundled ANGLE (tools/vendor_vis.py), not another in the process.
ANGLE = "2.1.28042/b4f8ea825136" if sys.platform == "darwin" else "2.1.25848"


def test_window_frames_records_and_idle():
    with yscr.Screen(windowed=True, size=(1280, 720)) as s, ygfx.Gfx(s, background=0.25) as g:
        line = s.describe()
        c = s.caps()
        if LINUX:
            assert c["backend"] is yscr.Backend.GLX_OML and "backend=glx_oml" in line, line
            assert "window_thread=off" in line, line
        else:
            assert ANGLE in line, line
        if sys.platform == "darwin":
            # ysp/screen.h 0.12.0 and 0.15.0 (BACKENDS, METAL; INPUT)
            assert c["backend"] is yscr.Backend.METAL and "backend=metal" in line
            assert c["max_in_flight"] == 2 and c["margin_ns"] == 2000000 and c["os_input_stamps"] is True
        # The display the window is on (ysp/screen.h 0.23.0): the describe
        # line names it, and find_display() finds it again by name and bounds.
        d = s.display()
        assert d is not None and d.id > 0 and d.w > 0 and d.h > 0, d
        assert "sdl_display='%s'(id=%d,%d,%d,%dx%d" % (d.name, d.id, d.x, d.y, d.w, d.h) in line, (d, line)
        if d.x_display:
            assert LINUX and ",x_display=%s)" % d.x_display in line, (d, line)
        else:
            assert ",x_display=" not in line, line
        assert d.id in [x.id for x in yscr.displays()]
        assert yscr.find_display(d.name, (d.x, d.y, d.w, d.h)).id == d.id
        s.title("ysp-vis test")
        s.cursor(True)
        s.grab(False)
        frames(s, g, 120, (1.0, 1.0, 1.0))
        s.wait_flip()
        recs = s.records()
        assert len(recs) == 120
        assert all(r.path in (yscr.Path.COMPOSED, yscr.Path.OVERLAY, yscr.Path.INDEPENDENT) for r in recs)
        # The path and the tier are the system's (a small window is composed, tier 3); printed, not asserted.
        assert all(r.tier in (Tier.T1, Tier.T2, Tier.T3) for r in recs)
        before = recs
        time.sleep(6.0)                            # no call at all: the window thread keeps the window alive
        after = frames(s, g, 60, (0.0, 1.0, 0.0))
        s.wait_flip()
        recs = s.records()
        assert len(recs) == 60
        assert after[0].index == 120
        assert s.poll() is not None
        if sys.platform == "darwin":
            # shown flips are tier 2 (presentedTime); a hidden or locked
            # screen gives estimated ones (tier 3)
            shown = [r for r in before if r.tier == Tier.T2]
            assert len(shown) >= 100, collections.Counter(r.tier for r in before)
        if LINUX:
            # a window is a Present copy (Path.COMPOSED), each with Present's
            # time: tier 2, none estimated
            assert all(r.path == yscr.Path.COMPOSED and r.tier == Tier.T2 for r in before + recs), \
                collections.Counter((r.path, r.tier) for r in before + recs)
        print(line)
        print("before the gap:", collections.Counter((r.path, r.tier) for r in before))
        print("after the gap:", [(r.index, r.dropped, r.path, r.tier, hex(r.flags)) for r in recs[:5]])


@pytest.mark.skipif(sys.platform != "darwin", reason="macOS: a window screen runs on the main thread only")
def test_calls_off_the_main_thread_are_refused():
    with yscr.Screen(windowed=True, size=(640, 480)) as s, ygfx.Gfx(s, background=0.25) as g:
        errs = []

        def run():
            for call in (s.begin, s.flip, s.close, g.begin, g.close, s.describe):
                try:
                    call()
                    errs.append(None)
                except yscr.Error as e:
                    errs.append(e)

        t = threading.Thread(target=run)
        t.start()
        t.join()
        assert all(e is not None and "main thread" in str(e) for e in errs), errs
        assert s.open                              # nothing reached the screen
        frames(s, g, 30, (1.0, 1.0, 1.0))           # the main thread goes on
        s.wait_flip()
        assert len(s.records()) == 30


# The binding's stimuli, made by name, and the same ones made in C with
# ysp/gfx.h's constructors (yv_gfx_c_scene() in bindings/share/ysp_vis_gfx.h).
def c_twins(g):
    return [
        g.gabor(x=-100, y=40, ori=30, sf=1 / 16, phase=0.25, sigma=12, contrast=0.4),
        g.grating(x=80, y=-30, w=120, ori=-20, sf=1 / 20, contrast=0.3, aperture=ygfx.Aperture.CIRCLE, edge=ygfx.Edge.COSINE, edge_width=6),
        g.shape(ygfx.Shape.RECT, w=160, h=90, ori=10, radius=12, color=(0.9, 0.2, 0.1), stroke=4, stroke_align=ygfx.StrokeAlign.INSIDE,
                edge=ygfx.Edge.GAUSSIAN, edge_width=1),
        g.shape(ygfx.Shape.STAR, place=ygfx.Align.TOP_LEFT, anchor=ygfx.Align.TOP_LEFT, x=20, y=20, w=100, points=5, inner=0.4,
                color=(0.1, 0.8, 0.3), opacity=0.75),
        g.noise(x=150, y=60, w=64, check=4, seed=7, dist=ygfx.Dist.BINARY, contrast=0.25, aperture=ygfx.Aperture.CIRCLE),
    ]


def scene(s, g, draw):
    s.begin()
    g.begin()
    draw()
    g.end()
    w, h = (int(v) for v in g.size)
    out = bytes(g.read_scene(0, 0, w, h))   # waits for the GPU: a test, not a trial
    s.flip()
    return out


def test_pixels_match_the_c_path():
    with yscr.Screen(windowed=True, size=(800, 600)) as s, ygfx.Gfx(s, background=0.5) as g:
        empty = scene(s, g, lambda: None)
        for k, st in enumerate(c_twins(g)):
            c = scene(s, g, lambda: g._c_scene(k))
            b = scene(s, g, lambda: g.draw(st))
            assert b != empty, k                    # the stimulus is drawn
            assert b == c, k                        # the same scene, bit for bit, as the C path


def test_subframes_in_a_window():
    # ysp/gfx.h 0.23 SUB-FRAMES through the binding: each sub-frame's square
    # at its quadrant's center (QUAD4X), in its own channel at QUAD12X
    np = pytest.importorskip("numpy")
    with yscr.Screen(windowed=True, size=(800, 600)) as s, ygfx.Gfx(s, background=0.0) as g:
        w, h = (int(v) for v in g.size)
        for n in (4, 12):
            sq = [g.shape(ygfx.Shape.RECT, w=20, h=20, color=20 * (k + 1) / 255) for k in range(n)]   # codes, not halves: the scene is half float
            g.set_subframes(n)
            s.begin()
            g.begin()
            for k in range(n):
                g.subframe(k)
                g.draw(sq[k])
            g.end()
            px = np.frombuffer(bytes(g.read_output(0, 0, w, h)), np.uint8).reshape(h, w, 4)
            s.flip()
            for k in range(n):
                q = k % 4
                x, y = (w // 2) * (q & 1) + w // 4, (h // 2) * (q >> 1) + h // 4
                ch = slice(0, 3) if n == 4 else k // 4
                assert (px[y, x, ch] == 20 * (k + 1)).all(), (n, k, px[y, x])
                assert (px[y, x + 15, ch] == 0).all(), (n, k)   # outside the square
        g.set_subframes(0)


def test_instances_match_single_stimuli():
    np = pytest.importorskip("numpy")
    with yscr.Screen(windowed=True, size=(800, 600)) as s, ygfx.Gfx(s, background=0.5) as g:
        xy = [(-150, -60), (0, 0), (120, 80)]
        oris = [0, 30, 75]
        singles = g.list([g.gabor(sf=1 / 12, sigma=8, x=x, y=y, ori=o, contrast=0.4) for (x, y), o in zip(xy, oris)])
        I = g.instances(g.gabor(sf=1 / 12, sigma=8, contrast=0.4), 3, fields=("xy", "ori"))
        e = np.asarray(I.elements)
        e[:, 0:2] = xy
        e[:, 2] = oris
        g.prime()
        a = np.frombuffer(scene(s, g, lambda: g.draw(singles)), np.float32)
        b = np.frombuffer(scene(s, g, lambda: g.draw(I)), np.float32)
        # docs/gfx.md, "Pixel accuracy: instances": each element within 9.2e-6 of the same stimulus drawn alone
        assert np.abs(a - b).max() < 2e-5
        assert np.abs(a - 0.5).max() > 0.1


def test_text_with_the_system_font():
    # The default font: Segoe UI or Arial on Windows, Arial or Helvetica on
    # macOS, DejaVu Sans or Liberation Sans on Linux
    # (bindings/share/ysp_vis_text.h, yv_default_font_path).
    with yscr.Screen(windowed=True, size=(800, 600)) as s, ygfx.Gfx(s, background=0.5) as g:
        empty = scene(s, g, lambda: None)
        t = g.text("Hello, world", size=40, color=(1.0, 1.0, 1.0))
        assert t.n_glyphs == 12 and t.missing == 0
        want = {"darwin": ("Arial.ttf#0=",), "win32": ("segoeui.ttf#0=",)}.get(
            sys.platform, ("DejaVuSans.ttf#0=", "LiberationSans-Regular.ttf#0="))
        assert any(w in t.stamp for w in want), t.stamp
        b = scene(s, g, lambda: g.draw(t))
        assert b != empty


def test_textures_from_views_draw_the_same():
    # a texture from a view that is not C-contiguous (copied once into C
    # order) draws what the contiguous copy of the view draws
    np = pytest.importorskip("numpy")
    rgba = np.random.default_rng(2).integers(0, 256, (64, 96, 4), np.uint8)
    rgba[..., 3] = 255
    with yscr.Screen(windowed=True, size=(800, 600)) as s, ygfx.Gfx(s, background=0.5) as g:
        empty = scene(s, g, lambda: None)
        for v in (rgba[::-1], rgba[:, ::-1], rgba.transpose(1, 0, 2)[:, :, :3], rgba[::2, ::2]):
            a = g.image(g.texture(v))
            b = g.image(g.texture(np.ascontiguousarray(v)))
            got = scene(s, g, lambda: g.draw(a))
            assert got != empty and got == scene(s, g, lambda: g.draw(b))


@pytest.mark.skipif(sys.platform == "darwin", reason="macOS: the display lists run on the main thread only")
def test_display_lists_from_threads():
    # SDL's video runs on one thread at a time: the display lists take the
    # binding's lock (0.23.0.1). Before it, 4 threads x 5 calls gave 0
    # displays 15 times on Linux X11.
    # A display keeps its id across lists (ysp/screen.h 0.24.0), so the
    # threads compare ids and take the first list's id for modes.
    want = yscr.displays()
    assert want
    d0 = want[0]
    ids = tuple(d.id for d in want)
    n_modes = len(yscr.modes(d0.id))
    assert n_modes > 0
    out = collections.Counter()

    def run():
        for _ in range(5):
            out["displays", tuple(d.id for d in yscr.displays())] += 1
            try:
                d = yscr.find_display(d0.name, (d0.x, d0.y, d0.w, d0.h))
                out["find", (d.id, d.name, d.x, d.y, d.w, d.h)] += 1
            except yscr.ArgumentError as e:   # two of one model at one place on two X screens: not this machine
                out["find", str(e)] += 1
            out["modes", len(yscr.modes(d0.id))] += 1

    ts = [threading.Thread(target=run) for _ in range(4)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    place = (d0.id, d0.name, d0.x, d0.y, d0.w, d0.h)
    assert out == {("displays", ids): 20, ("find", place): 20, ("modes", n_modes): 20}, out


def test_display_ids_hold():
    # ysp/screen.h 0.24.0: an id from the first list opens its display 40
    # lists later, and the window's display() has that id. Before, on the
    # 2-display Linux desktop, modes(id) raised after 8 more lists.
    first = yscr.displays()
    assert first
    for _ in range(40):
        assert [d.id for d in yscr.displays()] == [d.id for d in first]
    for d in first:
        yscr.modes(d.id)
    d0 = first[0]
    with yscr.Screen(windowed=True, size=(320, 180), display=d0.id) as s:
        s.begin()
        s.flip()
        on = s.display()
        assert on is not None and on.id == d0.id, (on, d0)
        assert [d.id for d in yscr.displays()] == [d.id for d in first]
    with yscr.Screen(windowed=True, size=(320, 180), display=on.id) as s:
        s.begin()
        s.flip()
    with pytest.raises(yscr.Error, match="list the displays again"):
        yscr.Screen(windowed=True, size=(320, 180), display=0x7ffffff0)


@pytest.mark.skipif(sys.platform == "darwin", reason="macOS refuses every call off the main thread ('main thread')")
def test_find_display_while_another_thread_opens_a_screen():
    # The main thread opens a window while a thread calls find_display().
    # A call during the open waits for it (the lock). Once the window is
    # open, a call from the other thread is refused where the frame loop
    # owns SDL's video (no window thread: Linux X11), and runs where the
    # window thread does (Windows' default).
    d0 = yscr.displays()[0]
    place = (d0.name, d0.x, d0.y, d0.w, d0.h)
    stop = threading.Event()
    res = []

    def run():
        while not stop.is_set():
            t0 = time.monotonic()
            try:
                d = yscr.find_display(d0.name, (d0.x, d0.y, d0.w, d0.h))
                r = (d.name, d.x, d.y, d.w, d.h)
            except yscr.Error as e:
                r = str(e)
            res.append((t0, time.monotonic(), r))
            time.sleep(0.05)

    t = threading.Thread(target=run)
    t.start()
    time.sleep(0.2)
    t_open = time.monotonic()
    s = yscr.Screen(windowed=True, size=(640, 360))
    t_opened = time.monotonic()
    with s, ygfx.Gfx(s, background=0.25) as g:
        frames(s, g, 30, (1.0, 1.0, 1.0))
        time.sleep(0.3)
        c = s.caps()
        stop.set()
        t.join()
        # another window from another thread: refused where this one's
        # frame loop runs SDL's video (no window thread); a SIM screen opens
        second = []

        def open_two():
            try:
                with yscr.Screen(windowed=True, size=(320, 180)):
                    second.append("opened")
            except yscr.Error as e:
                second.append(str(e))
            with yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60):
                second.append("sim")

        t2 = threading.Thread(target=open_two)
        t2.start()
        t2.join()
        if LINUX:   # no window thread
            assert "open on another thread" in second[0] and str(threading.get_ident()) in second[0], second
        assert second[1] == "sim", second
        s.wait_flip()
        assert len(s.records()) == 30
    refused = [r for _, _, r in res if isinstance(r, str)]
    assert all(r == place or "open on another thread" in r for _, _, r in res), res
    assert any(r == place for a, _, r in res if a < t_open), res               # before the open
    after = [r for a, _, r in res if a > t_opened]
    assert after, res
    if LINUX:
        assert all(isinstance(r, str) for r in after), res
    # a call that began during the open (2.5 s settling) waited for it
    during = [(a, b) for a, b, _ in res if t_open < a < t_opened]
    assert any(b >= t_opened - 0.1 for _, b in during), (during, t_open, t_opened)
    assert all(b >= t_opened - 0.1 for a, b in during if t_open + 0.1 < a < t_opened - 0.1), (during, t_open, t_opened)
    print("backend", c["backend"], "calls", len(res), "refused", len(refused), "during the open", len(during),
          "open s %.3f" % (t_opened - t_open), "longest wait s %.3f" % max(b - a for a, b in during))


@pytest.mark.skipif(not LINUX, reason="checked on Linux X11 (GLX_OML) only")
def test_close_after_the_opening_thread_ended():
    # A window screen left open by a thread that ended blocks the display
    # lists of other threads; the refusal says to close() it from there.
    # On GLX_OML that close works, and a new window opens after it.
    box = {}

    def opener():
        s = yscr.Screen(windowed=True, size=(640, 360))
        g = ygfx.Gfx(s, background=0.3)
        frames(s, g, 10, (1.0, 1.0, 1.0))
        box["s"], box["g"] = s, g

    t = threading.Thread(target=opener)
    t.start()
    t.join()
    with pytest.raises(yscr.Error, match="close\\(\\) the screen from here"):
        yscr.displays()
    box["s"].close()
    assert yscr.displays()
    with yscr.Screen(windowed=True, size=(640, 360)) as s2, ygfx.Gfx(s2, background=0.6) as g2:
        frames(s2, g2, 10, (1.0, 1.0, 1.0))
