"""Tests for ysp.video (ysp-vis) on the simulated display: no window, no GPU.

tests/adapt/video_test.c checks ysp/video.h itself. Here: the binding drives
it as the C API does. The clips are made here: frame sequences by
SeqWriter (always), MPEG-1 and MP4 by ffmpeg when it is on PATH (skipped
otherwise), each MPEG-1 and MP4 with its index from make_index().

The frames per predicted onset: video_sim_run.py plays a clip on the
simulated display and ysp/rt.h's virtual clock, as examples/video/play.c
--sim does, and the test checks each display frame's frame, decision and
reason against the due rule written out here in Python (docs/video.md),
and, with YSP_VIDEO_PLAY set to a video_play executable, against the C
path line by line.
"""
import array
import enum
import csv
import math
import os
import shutil
import subprocess
import sys
import time
import wave

import pytest

import ysp.audio as yau
import ysp.input
import ysp.gfx as ygfx
import ysp.screen as yscr
import ysp.timeline as ytl
import ysp.video as yvid

HERE = os.path.dirname(os.path.abspath(__file__))
FFMPEG = shutil.which("ffmpeg")
PERIOD = 0.004    # a fast simulated display keeps the real-clock tests short


def write_seq(path, w, h, fps, n, fmt=yvid.FrameFormat.RGBA8, **kw):
    """Frame i carries i in its first bytes, so a frame is recognizable."""
    with yvid.SeqWriter(path, w, h, fps, format=fmt, **kw) as wr:
        for i in range(n):
            if fmt is yvid.FrameFormat.RGBA8:
                wr.write(bytes([i & 255, (i >> 8) & 255, 0, 255]) * (w * h))
            else:
                wr.write(bytes([i & 255]) * wr.frame_bytes)
    return path


def ff(*args):
    subprocess.run([FFMPEG, "-hide_banner", "-loglevel", "error", "-y"] + list(args), check=True)


@pytest.fixture(scope="module")
def clips(tmp_path_factory):
    d = tmp_path_factory.mktemp("clips")
    c = {
        "s30": write_seq(str(d / "s30.yspseq"), 64, 36, 30, 90),
        "s60": write_seq(str(d / "s60.yspseq"), 64, 36, 60, 60),
        "s2398": write_seq(str(d / "s2398.yspseq"), 64, 36, (24000, 1001), 48),
        "q25": write_seq(str(d / "q25.yspseq"), 64, 36, 25, 25, compression=yvid.Compression.QOI),
        "y30": write_seq(str(d / "y30.yspseq"), 64, 36, 30, 30, fmt=yvid.FrameFormat.I420, matrix=yvid.Matrix.BT709, range=yvid.Range.LIMITED,
                         transfer=yvid.Transfer.BT1886, primaries=yvid.Primaries.BT709, siting=yvid.Siting.LEFT),
        "dir": str(d),
    }
    return c


@pytest.fixture(scope="module")
def mpeg(tmp_path_factory):
    if not FFMPEG:
        pytest.skip("ffmpeg is not on PATH (the MPEG-1 clips are made with it)")
    d = tmp_path_factory.mktemp("mpeg")
    out = {}
    for name, rate, n, g in (("m30", "30", 60, 15), ("m2398", "24000/1001", 48, 12)):
        p = str(d / (name + ".mpg"))
        ff("-f", "lavfi", "-i", "testsrc2=size=160x96:rate=%s" % rate, "-frames:v", str(n), "-c:v", "mpeg1video",
           "-q:v", "4", "-g", str(g), "-bf", "0", "-f", "mpeg", p)
        assert yvid.make_index(p) == n
        out[name] = p
    return out


@pytest.fixture
def sim():
    with yscr.Screen(backend=yscr.Backend.SIM, sim_period=PERIOD) as s, ygfx.Gfx(s, background=0.5) as g:
        yield s, g


def play_all(s, g, m, limit=10000):
    """The frame loop of USAGE until the end; the update() results."""
    out = []
    for _ in range(limit):
        s.begin()
        playing = m.update()
        g.begin()
        m.draw()
        g.end()
        s.flip()
        out.append(playing)
        if not playing:
            break
    s.wait_flip()
    return out


def ended(r, ev, frames):
    """The movie played to its last frame: the last record shows it, or a
    host stall over its window dropped it. The sim display runs on the real
    clock and skips vblanks when the host stalls. The frames after the last
    one shown are then DROP records after the END record, which names that
    frame. video.h's drop run at the end writes them on the END's display
    frame, the one after the last record: at most one DISPLAY_LATE (the
    END's vblank came more than one after the last record's), then at most
    one DECODE_LATE (from the first frame due before the decode thread made
    it). Together they cover the frames after the last one shown, each
    once. A drop for another reason is the player's own bookkeeping, not a
    stall, so a player that ends early with the display and the decoder on
    time fails here. A decoder that never makes its last frames passes as
    DECODE_LATE: check_rule() (the virtual clock) and shown_last() check
    that per backend. The decode thread's DECODE and the soundtrack's SOUND
    records can land after END in the same stall, so they do not count.
    Pinned to one CPU beside 12 to 16
    busy threads (the Linux desktop), test_records_ring and
    test_data_and_index_bytes failed the old check, "r[-1].frame == 59", in
    5 of 17 runs, their record counts exact; the MEX test failed so once in
    10 macos-latest runs. A 40 ms sleep over frame 59's window gave one
    DROP of frame 59, DISPLAY_LATE, display r[-1].display + 1 (3 of 3)."""
    k = [i for i, e in enumerate(ev) if e["kind"] is yvid.RecordKind.END]
    if len(k) != 1 or ev[k[0]]["frame"] != r[-1].frame:
        return False
    after = [e for e in ev[k[0] + 1:] if e["kind"] not in (yvid.RecordKind.DECODE, yvid.RecordKind.SOUND)]
    if not after:
        return r[-1].frame == frames - 1
    nxt = r[-1].frame + 1
    whys = [e.get("why") for e in after]
    ok = whys in ([yvid.Why.DISPLAY_LATE], [yvid.Why.DECODE_LATE], [yvid.Why.DISPLAY_LATE, yvid.Why.DECODE_LATE])
    for e in after:
        ok = ok and e["kind"] is yvid.RecordKind.DROP and e["display"] == r[-1].display + 1 and \
            e["frame"] == nxt and e["count"] > 0
        if not ok:
            break
        nxt += e["count"]
    ok = ok and nxt == frames
    if not ok:
        print("ended(): last record display %d frame %d; after END %s" % (r[-1].display, r[-1].frame, after))
    return ok


def shown_last(s, g, m, frames):
    """The decoder makes the last frame: shown by hand (yvid_show), which
    waits for that frame alone, on any clock. A real-time play's ended()
    takes a DECODE_LATE drop of the last frames as a stall, so it cannot
    tell a decoder that loses them at the end of the stream. The record's
    flags say whether the frame's hash and timestamp were the index's. A
    decoder that made frame 59 of the MPEG-1 clip 3 s late, once (a scratch
    build): the play's ended() passed, a 2 s wait here failed. The wait is
    10 s, for a loaded host. yvid_last() keeps the play's last record (frame
    frames - 1 too, not MANUAL) until the shown one replaces it, so the wait
    ends on a MANUAL record only."""
    m.show(frames - 1)
    last = None
    end = time.monotonic() + 10.0
    while time.monotonic() < end:
        play_all(s, g, m, limit=1)
        last = m.last()
        if last is not None and last.frame == frames - 1 and last.why == yvid.Why.MANUAL:
            break
    assert last is not None and last.frame == frames - 1 and last.why == yvid.Why.MANUAL
    assert last.flags & (yvid.FrameFlag.HASH_MISMATCH | yvid.FrameFlag.TS_MISMATCH | yvid.FrameFlag.NOT_SHOWN) == 0
    assert m.info["hash_mismatch"] == 0 and m.info["ts_mismatch"] == 0


def stalled(ev, frames):
    """The frames a host stall dropped: DISPLAY_LATE (the display skipped a
    vblank) or DECODE_LATE (the decode thread had not made the frame by its
    window). Any other drop of a movie played once at its rate is a fault."""
    out = set()
    for e in ev:
        if e["kind"] is yvid.RecordKind.DROP and e["why"] in (yvid.Why.DISPLAY_LATE, yvid.Why.DECODE_LATE):
            out.update((e["frame"] + j) % frames for j in range(e["count"]))
    return out


def due_frame(movie_t_ns, lead_ns, num, den):
    """The largest i with t(i) = ceil(i den 1e9 / num) <= m + L (docs/video.md, the due rule)."""
    return (movie_t_ns + lead_ns) * num // (den * 1_000_000_000)


# --- the package ----------------------------------------------------------------------


def test_names_and_constants():
    assert yvid.HEADER_VERSION == yvid._vis.VIDEO_VERSION
    assert (yvid.Decision.SHOWN, yvid.Decision.REPEATED, yvid.Decision.DROPPED) == (1, 2, 3)
    assert yvid.Why(1) is yvid.Why.CADENCE and yvid.Why.DECODE_LATE.name == "DECODE_LATE"
    assert yvid.FrameFlag.AUDIO_CLOCK == 0x10 and yvid.FrameFlag.PENDING == 1
    assert issubclass(yvid.FrameFlag, enum.IntFlag) and yvid.Path.UPLOAD == 1
    # one way: no flat constants, no name tables
    for name in ("SHOWN", "WHY_DUE", "F_PENDING", "PATH_UPLOAD", "WHY_NAMES", "DECISION_NAMES"):
        assert not hasattr(yvid, name), name
    assert not hasattr(yvid._vis, "_video_constants")
    assert issubclass(yvid.NotFoundError, FileNotFoundError) and issubclass(yvid.NotFoundError, yvid.Error)
    assert issubclass(yvid.FormatError, ValueError) and issubclass(yvid.IOError, OSError)
    # the video classes do not leak into ysp.screen (each owner has its own Backend, Path)
    assert not hasattr(yscr, "Decision") and yscr.Backend is not yvid.Backend
    o = yvid.options()
    for k in ("loop", "ahead", "lead", "light", "backend", "hw_decode", "timeline", "base", "index", "data", "records"):
        assert k in o
    assert yvid._vis._shared()["video"] == yvid.HEADER_VERSION
    here = os.path.dirname(os.path.abspath(yvid._vis.__file__))
    assert os.path.exists(os.path.join(here, "ysp_vis-LICENSE.pl_mpeg.txt"))   # MPEG-1 is compiled in


# --- SeqWriter and probe ---------------------------------------------------------------


def test_seqwriter_and_probe(clips):
    i = yvid.probe(clips["s30"])
    assert (i["w"], i["h"], i["fps_num"], i["fps_den"], i["frames"]) == (64, 36, 30, 1, 90)
    assert i["duration"] == 3.0 and i["duration_ns"] == 3_000_000_000
    assert i["codec"] is yvid.Codec.SEQ and i["format"] is yvid.FrameFormat.RGBA8 and i["gop"] == 1
    assert i["matrix"] is yvid.Matrix.RGB and i["worst_tier"] is ysp.input.Tier.UNKNOWN
    j = yvid.probe(clips["s2398"])
    assert (j["fps_num"], j["fps_den"]) == (24000, 1001)
    assert j["duration_ns"] == math.ceil(48 * 1001 * 10**9 / 24000)    # t(N), the ceiling
    y = yvid.probe(clips["y30"])
    assert (y["format"], y["matrix"], y["range"], y["siting"]) == (yvid.FrameFormat.I420, yvid.Matrix.BT709,
                                                                   yvid.Range.LIMITED, yvid.Siting.LEFT)
    with open(clips["q25"], "rb") as f:
        assert yvid.probe(data=f.read())["frames"] == 25


def test_seqwriter_refusals(clips, tmp_path):
    p = str(tmp_path / "x.yspseq")
    with yvid.SeqWriter(p, 4, 2, 30) as w:
        assert w.frame_bytes == 32
        with pytest.raises(yvid.ArgumentError):
            w.write(b"\0" * 31)
        with pytest.raises(TypeError):
            w.write("not bytes")
        w.write(b"\1" * 32)
        assert w.frames == 1
    with pytest.raises(yvid.ClosedError):
        w.write(b"\1" * 32)
    w.close()                                        # twice is safe
    assert yvid.probe(p)["frames"] == 1
    for bad in ("rgba8", 3, None, ygfx.TextureFormat.RGBA8):
        with pytest.raises(TypeError, match="ysp.video.FrameFormat"):
            yvid.SeqWriter(p, 4, 2, 30, format=bad)
    with pytest.raises(TypeError, match="ysp.video.Compression"):
        yvid.SeqWriter(p, 4, 2, 30, compression="qoi")
    with pytest.raises(yvid.ArgumentError):
        yvid.SeqWriter(p, 4, 2, 0)
    with pytest.raises(yvid.ArgumentError):          # QOI is for RGBA8
        yvid.SeqWriter(p, 4, 2, 30, format=yvid.FrameFormat.R8, compression=yvid.Compression.QOI)
    with pytest.raises(yvid.ArgumentError):          # YUV states its color
        yvid.SeqWriter(p, 4, 2, 30, format=yvid.FrameFormat.I420)
    with pytest.raises(TypeError, match="ysp.video.Range"):
        yvid.SeqWriter(p, 4, 2, 30, format=yvid.FrameFormat.I420, matrix=yvid.Matrix.BT709, range="limited")
    with yvid.SeqWriter(str(tmp_path / "r8.yspseq"), 3, 3, (30000, 1001), format=yvid.FrameFormat.R8) as w:
        assert w.frame_bytes == 9
        w.write(bytes(range(9)))
        with pytest.raises(TypeError, match="buffer"):
            w.write([0] * 9)


def test_seqwriter_takes_buffers(tmp_path):
    # any buffer goes in: bytes, bytearray, an array in place, a view that is
    # not C-contiguous (copied once); every form writes the same frame
    import array
    w_, h_ = 6, 4
    ref = bytes((i * 7) & 255 for i in range(w_ * h_ * 4))
    big = bytearray(w_ * h_ * 4 * 2)
    big[::2] = ref                                   # ref, every other byte
    forms = [ref, bytearray(ref), memoryview(ref), array.array("B", ref),
             memoryview(ref).cast("B", (h_, w_, 4)), memoryview(big)[::2],
             memoryview(bytes(reversed(ref)))[::-1]]
    p = str(tmp_path / "forms.yspseq")
    with yvid.SeqWriter(p, w_, h_, 30) as w:
        for f in forms:
            w.write(f)
    p2 = str(tmp_path / "ref.yspseq")
    with yvid.SeqWriter(p2, w_, h_, 30) as w:
        for _ in forms:
            w.write(ref)
    with open(p, "rb") as a, open(p2, "rb") as b:
        assert a.read() == b.read()


def test_probe_and_open_errors(sim, clips, tmp_path):
    s, g = sim
    missing = str(tmp_path / "missing.yspseq")
    with pytest.raises(yvid.NotFoundError):
        yvid.Movie(g, missing)
    with pytest.raises(FileNotFoundError):
        yvid.Movie(g, missing)
    with pytest.raises(yvid.NotFoundError):
        yvid.probe(missing)
    bad = tmp_path / "bad.yspseq"
    bad.write_bytes(b"not a movie" * 100)
    with pytest.raises(yvid.Error):
        yvid.Movie(g, str(bad))
    with pytest.raises(yvid.ArgumentError):
        yvid.Movie(g)                                # neither a path nor data
    with pytest.raises(yvid.ArgumentError):
        yvid.Movie(g, clips["s30"], data=b"x")       # both
    with pytest.raises(TypeError):
        yvid.Movie(g, clips["s30"], nosuch=1)
    for bad in ("codes", 1, None):
        with pytest.raises(TypeError, match="ysp.video.Light"):
            yvid.Movie(g, clips["s30"], light=bad)
    with pytest.raises(TypeError, match="ysp.video.Backend"):
        yvid.Movie(g, clips["s30"], backend=yscr.Backend.AUTO)   # the screen's class, not the movie's
    with pytest.raises(TypeError, match="ysp.input.Tier"):
        yvid.Movie(g, clips["s30"], min_tier=2)
    with pytest.raises(yvid.Error):                  # the header refuses a lead outside [0, 1)
        yvid.Movie(g, clips["s30"], lead=2.0)
    with pytest.raises(TypeError):
        yvid.Movie(s, clips["s30"])                  # a Screen is not a Gfx


# ysp/video.h 0.6.0 takes UTF-8 paths (UTF-16 for _wfsopen on Windows); before it the
# binding encoded paths as "mbcs" and a folder outside the ANSI code page did not open.
UNI = "\u03a9_\u0416_\u6620_\U0001f3ac"     # Omega, Zhe, a CJK ideograph, an emoji (outside the BMP)


def test_unicode_paths(sim, mpeg_or_none, tmp_path):
    s, g = sim
    d = tmp_path / UNI
    d.mkdir()
    p = write_seq(str(d / "clip.yspseq"), 16, 8, 30, 10)
    assert yvid.probe(p)["frames"] == 10
    assert yvid.probe(d / "clip.yspseq")["frames"] == 10          # os.PathLike
    assert yvid.probe(os.fsencode(p))["frames"] == 10            # bytes: UTF-8 on Windows
    with yvid.Movie(g, p) as m:
        m.play()
        assert play_all(s, g, m)[-1] is False
        assert ended(m.records(), m.events(), 10)
    with open(p, "rb") as f:
        data = f.read()
    with yvid.Movie(g, data=data) as m:
        assert m.info["frames"] == 10
    # a missing file: the header's NOT_FOUND, no check of the binding's own
    with pytest.raises(yvid.NotFoundError):
        yvid.Movie(g, str(d / "missing.yspseq"))
    with pytest.raises(yvid.NotFoundError):
        yvid.probe(d / "missing.yspseq")
    with pytest.raises(yvid.NotFoundError):
        yvid.SeqWriter(str(d / "no_such_folder" / "x.yspseq"), 4, 2, 30)
    with pytest.raises(yvid.NotFoundError):                      # an index named by path
        yvid.Movie(g, data=data, index=str(d / "missing.yspvi"))
    # the soundtrack's WAV, opened by ysp/video.h (not audio.h's ANSI open)
    a = yau.Audio(backend=yau.Backend.NULL)
    try:
        wav = write_wav(str(d / "s.wav"), a.caps()["rate"] // 3)  # 10 frames at 30 fps
        with yvid.Movie(g, p) as m:
            with pytest.raises(yvid.NotFoundError):
                m.soundtrack(a, str(d / "missing.wav"))
            m.soundtrack(a, wav)
    finally:
        a.close()
    if mpeg_or_none:                                              # an index made and read in the folder
        q = str(d / "m30.mpg")
        with open(mpeg_or_none["m30"], "rb") as fi, open(q, "wb") as fo:
            fo.write(fi.read())
        assert yvid.make_index(q) == 60 and os.path.exists(q + ".yspvi")
        assert yvid.probe(q)["frames"] == 60
        with yvid.Movie(g, q) as m:
            assert m.info["backend"] is yvid.Backend.PLMPEG
        with yvid.Movie(g, data=open(q, "rb").read(), index=q + ".yspvi") as m:
            assert m.info["frames"] == 60


@pytest.fixture
def mpeg_or_none(request):
    return request.getfixturevalue("mpeg") if FFMPEG else None


# --- playing ------------------------------------------------------------------------------


def test_play_to_end(sim, clips):
    s, g = sim
    with yvid.Movie(g, clips["s30"]) as m:
        i = m.info
        assert (i["w"], i["h"], i["frames"], i["fps"]) == (64, 36, 90, 30.0)
        assert i["duration"] == 3.0 and i["backend"] is yvid.Backend.SEQ and i["path"] is yvid.Path.UPLOAD
        assert "frame sequence" in m.describe() and m.gfx is g and m.open
        assert m.last() is None
        pid = m.play()
        assert pid > 0 and m.result(pid) is None     # not happened yet
        got = play_all(s, g, m)
        assert got[-1] is False and all(got[:-1])
        r = m.records()
        # one record per display frame from the start (an ASAP start waits for
        # the decode thread's first frames) to the last before the end
        assert len(r) <= len(got) - 1 and [x.display for x in r] == list(range(r[0].display, r[0].display + len(r)))
        assert r[-1].display == len(got) - 2         # a fresh screen: display index = loop index
        # every frame shown once, or dropped in a stall (ended())
        shown = [x.frame for x in r if x.decision == yvid.Decision.SHOWN]
        assert shown[0] == 0 and shown == sorted(set(shown)) and len(shown) + m.info["dropped"] == 90
        assert m.records() == []
        for x in r:
            assert x.onset_ns > 0 and x.flags & yvid.FrameFlag.PENDING == 0
            assert x.residual_ns == x.onset_ns - x.due_ns and x.onset == x.onset_ns / 1e9
            assert x.tier == ysp.input.Tier.SIM and x.path == yvid.Path.UPLOAD
            assert x.frame == due_frame(x.movie_t_ns, int(PERIOD * 1e9) // 2, 30, 1) or x.why != yvid.Why.DUE
        res = m.result(pid)
        assert res["kind"] is yvid.RecordKind.PLAY and res["id"] == pid and res["frame"] == 0 and res["requested"] == 0.0
        ev = m.events()
        kinds = [e["kind"] for e in ev]
        assert kinds[0] is yvid.RecordKind.OPEN and yvid.RecordKind.PLAY in kinds and ended(r, ev, 90)
        assert set(shown) | stalled(ev, 90) == set(range(90)) and set(shown) & stalled(ev, 90) == set()
        assert ev[0]["fps_num"] == 30 and ev[0]["codec"] is yvid.Codec.SEQ
        info = m.info
        assert info["shown"] + info["repeated"] == len(r) and info["shown"] >= 1
        assert list(info["repeats_by"]) == list(yvid.Why) and list(info["drops_by"]) == list(yvid.Why)
        assert m.records_lost == 0 and m.events_lost == 0
        last = m.last()
        assert last.frame == r[-1].frame


def test_formats_play(sim, clips):
    s, g = sim
    for k in ("q25", "y30", "s2398"):
        with yvid.Movie(g, clips[k], inline_decode=True) as m:
            m.play()
            play_all(s, g, m)
            r = m.records()
            assert r and ended(r, m.events(), m.info["frames"])
            assert m.info["hash_mismatch"] == 0 and m.info["ts_mismatch"] == 0


def test_data_and_index_bytes(sim, clips):
    s, g = sim
    with open(clips["s60"], "rb") as f:
        data = f.read()
    with yvid.Movie(g, data=data) as m:
        assert m.info["frames"] == 60
        m.play()
        play_all(s, g, m)
        assert ended(m.records(), m.events(), 60)

    class FakePack:   # ysp.pack.Pack's names() and read()
        def __init__(self, entries):
            self.entries = entries

        def names(self):
            return list(self.entries)

        def read(self, name):
            return self.entries[name]

    with yvid.from_pack(g, FakePack({"video/a.yspseq": data}), "video/a.yspseq") as m:
        assert m.info["frames"] == 60


def test_order_errors(sim, clips):
    s, g = sim
    with yvid.Movie(g, clips["s30"]) as m:
        m.play()
        with pytest.raises(yvid.OrderError):
            m.update()                               # before the screen's begin()
        s.begin()
        assert m.update() is True
        with pytest.raises(yvid.OrderError):
            m.update()                               # once a display frame
        with pytest.raises(yvid.OrderError):
            m.draw()                                 # outside the gfx's frame
        g.begin()
        with pytest.raises(yvid.OrderError):
            m.update()                               # a texture changes only between frames
        m.draw(10, -5, 32, 18, ori=15, opacity=0.5, linear=True, place=ygfx.Align.TOP_LEFT, anchor=ygfx.Align.CENTER)
        with pytest.raises(TypeError, match="ysp.gfx.Align"):
            m.draw(place="top_left")
        g.end()
        s.flip()


def frames(s, g, m, n):
    for _ in range(n):
        play_all(s, g, m, limit=1)


def test_controls(sim, clips):
    s, g = sim
    with yvid.Movie(g, clips["s30"], inline_decode=True) as m:
        with pytest.raises(yvid.ArgumentError):
            m.play(at=0)
        with pytest.raises(yvid.ArgumentError):
            m.play(at=-1)
        m.play()
        frames(s, g, m, 10)
        pz = m.pause()
        frames(s, g, m, 5)
        p = m.result(pz)
        assert p["kind"] is yvid.RecordKind.PAUSE and p["movie_t"] > 0 and p["id"] == pz
        m.records()
        sk = m.seek(2.0, paused=True)
        frames(s, g, m, 10)
        r = m.result(sk)
        assert r["kind"] is yvid.RecordKind.SEEK and r["target"] == 60 and r["id"] == sk
        assert m.movie_time(yscr.now()) == pytest.approx(2.0)      # paused at t(60)
        assert m.records() == []                     # no FRAME records while paused
        m.play()
        frames(s, g, m, 10)
        r = m.records()
        assert r[0].frame == 60                      # the paused seek showed it; play goes on from it
        assert [x.frame for x in r if x.decision == yvid.Decision.SHOWN][0] == 61
        sf = m.seek_frame(15)                        # resume as soon as ready
        frames(s, g, m, 10)
        assert m.result(sf)["target"] == 15
        shown = [x.frame for x in m.records() if x.decision == yvid.Decision.SHOWN]
        assert 15 in shown and all(f >= 15 for f in shown[shown.index(15):])
        s.begin()
        m.show(40)                                   # manual: this display frame shows frame 40
        m.update()
        g.begin(); m.draw(); g.end()
        s.flip()
        assert m.last().frame == 40 and m.last().why == yvid.Why.MANUAL
        with pytest.raises(yvid.ArgumentError):
            m.seek(-1.0)
        with pytest.raises(TypeError):
            m.seek(1.0, resume="paused")             # paused=True says it
        with pytest.raises(TypeError, match="not both"):
            m.seek(1.0, resume=yscr.now() + 1, paused=True)
        with pytest.raises(yvid.NotFoundError):
            m.result(10_000)


def test_loop(sim, clips, tmp_path):
    s, g = sim
    p = write_seq(str(tmp_path / "s250.yspseq"), 16, 8, int(round(1 / PERIOD)), 10)   # 1:1 on the display
    with yvid.Movie(g, p, loop=True, inline_decode=True) as m:
        m.play()
        got = play_all(s, g, m, limit=25)           # 2.5 cycles
        assert all(got)
        loops = [e for e in m.events() if e["kind"] is yvid.RecordKind.LOOP]
        # 2.5 cycles at 1:1; a slow runner misses vsyncs, the movie skips
        # frames to keep time and can start a fourth (macOS CI)
        cycles = [e["cycle"] for e in loops]
        assert cycles[:2] == [1, 2] and cycles == list(range(1, len(cycles) + 1))
        f = [x.frame for x in m.records()]
        assert max(f) == 9


def test_close_with_gfx_and_screen(clips):
    with yscr.Screen(backend=yscr.Backend.SIM, sim_period=PERIOD) as s:
        g = ygfx.Gfx(s)
        m = yvid.Movie(g, clips["s30"], inline_decode=True)   # inline: the first frame is ready at once
        m.play()
        play_all(s, g, m, limit=5)                   # its wait_flip() completes the fifth record
        g.close()                                    # its movies close first
        assert not m.open
        with pytest.raises(yvid.ClosedError):
            m.update()
        assert len(m.records()) == 5                 # what was recorded stays readable
        m.close()                                    # safe after
        g2 = ygfx.Gfx(s)
        m2 = yvid.Movie(g2, clips["s30"])
    assert not m2.open                               # the screen closed it
    with pytest.raises(yvid.ClosedError):
        m2.play()
    del m, m2, g, g2


def test_records_ring(sim, clips):
    s, g = sim
    with yvid.Movie(g, clips["s60"], records=16, inline_decode=True) as m:
        m.play()
        got = play_all(s, g, m)
        r = m.records()
        assert len(r) == 16 and m.records_lost == len(got) - 1 - 16
        assert ended(r, m.events(), 60)


# --- the frames per predicted onset ---------------------------------------------------------


def sim_run(clip, out, index=False):
    cmd = [sys.executable, os.path.join(HERE, "video_sim_run.py"), clip, out] + (["--index"] if index else [])
    subprocess.run(cmd, check=True, timeout=120)
    with open(out, newline="") as f:
        return [tuple(int(v) for v in row) for row in list(csv.reader(f))[1:]]


def check_rule(rows, num, den, frames):
    """Each display frame's frame, decision and reason against the due rule,
    the cadence and the shows (docs/video.md, "Decisions", "Frames"); no drops on
    the virtual clock."""
    anchor = rows[0][2]
    period = rows[1][2] - rows[0][2]
    per = (10**9 * den) / (period * num)            # display frames per video frame
    # within 200 ppm of a whole number the cadence is a multiple (CADENCE AND SLIPS)
    limit = round(per) if abs(per - round(per)) <= 200e-6 * per else math.floor(per)
    shown, shows = -1, 0
    for display, vblank, onset, decision, why, frame, movie_t in rows:
        assert movie_t == onset - anchor
        i = due_frame(movie_t, period // 2, num, den)
        assert frame == i < frames
        if i != shown:
            assert decision == yvid.Decision.SHOWN and why == yvid.Why.DUE
            shown, shows = i, 1
        else:
            shows += 1
            assert decision == yvid.Decision.REPEATED
            assert why == (yvid.Why.CADENCE if shows > limit else yvid.Why.DUE)
    assert shown == frames - 1


@pytest.mark.parametrize("name,num,den,n", [("s30", 30, 1, 90), ("s60", 60, 1, 60), ("s2398", 24000, 1001, 48),
                                             ("q25", 25, 1, 25)])
def test_frames_per_predicted_onset(clips, tmp_path, name, num, den, n):
    a = sim_run(clips[name], str(tmp_path / "a.csv"))
    b = sim_run(clips[name], str(tmp_path / "b.csv"))
    assert a == b                                    # the virtual clock: the same run each time
    check_rule(a, num, den, n)
    if name == "s2398":
        assert sum(1 for r in a if r[4] == yvid.Why.CADENCE) == n // 2   # 3, 2, 3, 2 on 60 Hz
    play = os.environ.get("YSP_VIDEO_PLAY")
    if play:
        c = str(tmp_path / "c.csv")
        subprocess.run([play, "--sim", "--file", clips[name], "--csv", c], check=True, timeout=120)
        with open(c, newline="") as f:
            cref = [tuple(int(v) for v in row[:7]) for row in list(csv.reader(f))[1:]]
        assert a == cref                             # the C path, line by line


@pytest.mark.parametrize("name,num,den,n", [("m30", 30, 1, 60), ("m2398", 24000, 1001, 48)])
def test_mpeg1_frames_per_predicted_onset(mpeg, tmp_path, name, num, den, n):
    a = sim_run(mpeg[name], str(tmp_path / "a.csv"))
    check_rule(a, num, den, n)
    play = os.environ.get("YSP_VIDEO_PLAY")
    if play:
        c = str(tmp_path / "c.csv")
        subprocess.run([play, "--sim", "--file", mpeg[name], "--csv", c], check=True, timeout=120)
        with open(c, newline="") as f:
            assert a == [tuple(int(v) for v in row[:7]) for row in list(csv.reader(f))[1:]]


def test_mpeg1(sim, mpeg):
    s, g = sim
    i = yvid.probe(mpeg["m30"])
    assert (i["codec"], i["format"], i["frames"], i["fps_num"], i["w"]) == (yvid.Codec.MPEG1, yvid.FrameFormat.I420, 60, 30, 160)
    assert (i["matrix"], i["range"], i["siting"]) == (yvid.Matrix.BT601, yvid.Range.LIMITED, yvid.Siting.CENTER)
    with open(mpeg["m30"] + ".yspvi", "rb") as f:
        idx = f.read()
    with open(mpeg["m30"], "rb") as f:
        data = f.read()
    for m in (yvid.Movie(g, mpeg["m30"]), yvid.Movie(g, data=data, index=idx),
              yvid.Movie(g, mpeg["m30"], index=mpeg["m30"] + ".yspvi")):
        with m:
            assert m.info["backend"] is yvid.Backend.PLMPEG
            m.play()
            play_all(s, g, m)
            r = m.records()
            assert ended(r, m.events(), 60)
            assert m.info["hash_mismatch"] == 0 and m.info["ts_mismatch"] == 0
            shown_last(s, g, m, 60)
    with pytest.raises(yvid.Error):                  # MPEG-1 needs its index
        yvid.Movie(g, data=data)


@pytest.fixture(scope="module")
def mp4(tmp_path_factory):
    if not FFMPEG:
        pytest.skip("ffmpeg is not on PATH")
    d = tmp_path_factory.mktemp("mp4")
    p = str(d / "c30.mp4")
    vui = "colorprim=bt709:transfer=bt709:colormatrix=bt709:range=tv:chromaloc=0"
    try:
        ff("-f", "lavfi", "-i", "testsrc2=size=320x180:rate=30", "-frames:v", "60", "-c:v", "libx264", "-preset",
           "veryfast", "-pix_fmt", "yuv420p", "-profile:v", "high", "-bf", "0", "-g", "15", "-keyint_min", "15",
           "-sc_threshold", "0", "-x264-params", "bframes=0:scenecut=0:open-gop=0:" + vui, "-color_primaries",
           "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-color_range", "tv",
           "-chroma_sample_location", "left", "-video_track_timescale", "30000", "-an", p)
    except subprocess.CalledProcessError:
        pytest.skip("ffmpeg has no libx264")
    try:
        n = yvid.make_index(p, matrix=yvid.Matrix.BT709, range=yvid.Range.LIMITED, transfer=yvid.Transfer.BT1886, primaries=yvid.Primaries.BT709, siting=yvid.Siting.LEFT)
    except yvid.Error as e:
        pytest.skip("this build's MP4 backend: %s" % e)
    assert n == 60
    return p


# The MP4 backend of each platform (ysp/video.h, BACKENDS); on Linux only
# in a build with FFmpeg (setup.py, YSP_VIS_FFMPEG).
MP4_BACKEND = {"win32": yvid.Backend.MF, "darwin": yvid.Backend.AVF}.get(sys.platform, yvid.Backend.FFMPEG)


def test_mp4(sim, mp4):
    s, g = sim
    i = yvid.probe(mp4)
    assert (i["codec"], i["format"], i["frames"], i["fps_num"], i["fps_den"]) == (yvid.Codec.H264, yvid.FrameFormat.NV12, 60, 30, 1)
    for hw in (yvid.HwDecode.OFF, yvid.HwDecode.AUTO):
        with yvid.Movie(g, mp4, hw_decode=hw) as m:
            assert m.info["backend"] is MP4_BACKEND
            m.play()
            play_all(s, g, m)
            assert ended(m.records(), m.events(), 60)
            assert m.info["hash_mismatch"] == 0 and m.info["ts_mismatch"] == 0
            shown_last(s, g, m, 60)


# --- sound and the timeline ---------------------------------------------------------------


def write_wav(path, frames, rate=48000, channels=2):
    with wave.open(path, "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(rate)
        x = array.array("h", [0]) * (frames * channels)
        for k in range(0, frames * channels, 97):
            x[k] = 1000
        w.writeframes(x.tobytes())
    return path


def test_soundtrack_null_device(sim, clips, tmp_path):
    s, g = sim
    a = yau.Audio(backend=yau.Backend.NULL)
    try:
        rate = a.caps()["rate"]
        wav = write_wav(str(tmp_path / "s30.wav"), 3 * rate)            # 90 frames at 30 fps: 3 s
        short = write_wav(str(tmp_path / "short.wav"), 3 * rate - 1)
        m = yvid.Movie(g, clips["s30"])
        with pytest.raises(yvid.RefusedError):
            m.soundtrack(a, short)                   # the length must be the movie's
        assert a.pins == 0                           # a refusal keeps no pin
        with pytest.raises(TypeError):
            m.soundtrack(object(), wav)              # not a ysp.audio.Audio
        m.soundtrack(a, wav, ramp=0.002)
        assert a.pins == 2                           # the soundtrack and the follow
        with pytest.raises(yvid.OrderError):
            m.soundtrack(a, wav)
        with pytest.raises(yau.BusyError):
            a.close()                                # the table's lifetime rule
        m.play()
        play_all(s, g, m)
        r = m.records()
        ev = m.events()
        assert r and ended(r, ev, 90)
        followed = [x for x in r if x.flags & yvid.FrameFlag.AUDIO_CLOCK]
        assert followed                              # the movie clock followed the sound
        snd = [e for e in ev if e["kind"] is yvid.RecordKind.SOUND]
        assert snd and snd[0]["action"] is yvid.SoundAction.START and snd[0]["sample"] == 0 and snd[0]["play_id"] > 0
        on = a.wait(snd[0]["play_id"], 2.0)
        assert on.target_ns == snd[0]["target_ns"]
        m.follow_audio(None)
        assert a.pins == 1
        m.follow_audio(a)
        assert a.pins == 2
        m.close()
        assert a.pins == 0
    finally:
        a.close()


def test_soundtrack_released_when_screen_closes(clips, tmp_path):
    a = yau.Audio(backend=yau.Backend.NULL)
    try:
        wav = write_wav(str(tmp_path / "s.wav"), 3 * a.caps()["rate"])
        s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=PERIOD)
        g = ygfx.Gfx(s)
        m = yvid.Movie(g, clips["s30"])
        m.soundtrack(a, wav, follow=False)
        assert a.pins == 1
        s.close()                                    # without the GIL: the pin goes back with it
        assert not m.open and a.pins == 0
        del m, g, s
    finally:
        a.close()


@pytest.mark.skipif(os.environ.get("YSP_VIS_AUDIO") != "1", reason="set YSP_VIS_AUDIO=1 (plays on the default output)")
def test_soundtrack_default_device(sim, clips, tmp_path):
    s, g = sim
    with yau.Audio() as a:
        rate = a.caps()["rate"]
        ch = a.caps()["channels"]
        wav = write_wav(str(tmp_path / "d.wav"), 3 * rate, rate=rate, channels=ch)
        with yvid.Movie(g, clips["s30"]) as m:
            m.soundtrack(a, wav, db=-40)
            m.play()
            play_all(s, g, m)
            r = m.records()
            ev = m.events()
            assert ended(r, ev, 90) and any(x.flags & yvid.FrameFlag.AUDIO_CLOCK for x in r)
            snd = [e for e in ev if e["kind"] is yvid.RecordKind.SOUND]
            on = a.wait(snd[0]["play_id"], 2.0)
            assert abs(on.residual) < 0.001


def test_movie_dropped_on_another_thread_during_close(clips):
    # Thread B drops the last reference to a Movie while the main thread
    # closes its screen: both closed and freed the movie (SIGSEGV in
    # fclose, "corrupted double-linked list", an ASan double free at
    # 7562cd9b). In a new interpreter, so a crash fails the test.
    code = (
        "import threading, ysp.screen as yscr, ysp.gfx as ygfx, ysp.video as yvid\n"
        "for i in range(40):\n"
        "    s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "    g = ygfx.Gfx(s)\n"
        "    box = [yvid.Movie(g, %r)]\n"
        "    go = threading.Event()\n"
        "    def drop():\n"
        "        go.wait()\n"
        "        box.clear()\n"
        "    t = threading.Thread(target=drop)\n"
        "    t.start()\n"
        "    go.set()\n"
        "    s.close()\n"
        "    t.join()\n"
        "print('ok')\n" % clips["s30"])
    try:
        p = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        pytest.fail("no end in 60 s (a hang)")
    assert p.returncode == 0 and p.stdout.strip() == "ok", (p.returncode, p.stdout, p.stderr[-2000:])


def alone(code, timeout=60):
    """code in a new interpreter: a crash or a hang fails the test, not the
    session. Returns its stdout."""
    try:
        p = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        pytest.fail("no end in %d s (a hang)" % timeout)
    assert p.returncode == 0, (p.returncode, p.stdout, p.stderr[-2000:])
    return p.stdout


FRAME_LOOP = (
    "import threading, time, ysp.screen as yscr, ysp.gfx as ygfx, ysp.video as yvid, ysp.timeline as ytl\n"
    "s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=%r)\n"
    "g = ygfx.Gfx(s)\n"
    "tl = ytl.Timeline(['x'])\n"
    "box = [yvid.Movie(g, %r, timeline=tl, base=1%s)]\n"
    "stop = False\n"
    "def loop():\n"
    "    while not stop:\n"
    "        s.begin()\n"
    "        s.flip()\n"
    "t = threading.Thread(target=loop)\n"
    "t.start()\n"
    "time.sleep(0.3)\n")


@pytest.mark.parametrize("period", [1 / 60, 0.002])
def test_movie_dropped_during_a_frame_loop_returns_at_once(clips, period):
    # Another thread's frame loop gives up the GIL only inside begin() and
    # flip(), where the screen is busy. A dealloc that waited for idle took
    # the whole loop (3.92 s of 4 s), and "drop, then stop" never ended
    # (b36e4658). The movie is parked and freed when the busy call ends.
    out = alone(FRAME_LOOP % (period, clips["s30"], "") + (
        "from ysp import _vis\n"
        "c0 = _vis._park_counts()\n"
        "t0 = time.perf_counter()\n"
        "box.clear()\n"
        "dt = time.perf_counter() - t0\n"
        "time.sleep(0.1)\n"
        "pins = tl.pins\n"            # freed by the loop's next busy call
        "stop = True\n"
        "t.join(10)\n"
        "c = [a - b for a, b in zip(_vis._park_counts(), c0)]\n"
        "print(dt, pins, t.is_alive(), *c)\n"
        "s.close()\n"))
    dt, pins, alive, parked, freed, idle = out.split()
    assert float(dt) < 0.05 and pins == "0" and alive == "False", out
    assert parked == freed and idle == "0", out


def test_gfx_dropped_during_a_frame_loop_returns_at_once():
    # A Gfx with no movie (a parked movie's node keeps its gfx, which then
    # goes inside the frees, not in a dealloc during the loop). 5 rounds:
    # the loop is busy almost all the time, but a drop can fall between
    # its calls, and then the gfx is freed at once.
    out = alone(
        "import threading, time, ysp.screen as yscr, ysp.gfx as ygfx\n"
        "from ysp import _vis\n"
        "c0 = _vis._park_counts()\n"
        "dts = []\n"
        "for _ in range(5):\n"
        "    s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "    gb = [ygfx.Gfx(s)]\n"
        "    stop = False\n"
        "    def loop():\n"
        "        while not stop:\n"
        "            s.begin()\n"
        "            s.flip()\n"
        "    t = threading.Thread(target=loop)\n"
        "    t.start()\n"
        "    time.sleep(0.1)\n"
        "    t0 = time.perf_counter()\n"
        "    gb.clear()\n"
        "    dts.append(time.perf_counter() - t0)\n"
        "    time.sleep(0.05)\n"
        "    stop = True\n"
        "    t.join(10)\n"
        "    assert not t.is_alive()\n"
        "    s.close()\n"
        "c = [a - b for a, b in zip(_vis._park_counts(), c0)]\n"
        "print(max(dts), *c)\n")
    dt, parked, freed, idle = out.split()
    assert float(dt) < 0.05, out
    assert 1 <= int(parked) <= 5 and parked == freed and idle == "0", out


def test_screen_stays_busy_while_the_drop_is_freed(clips):
    # The frame thread frees what was dropped after its call. A movie's
    # unpin can run Python that gives up the GIL (here a finalizer that
    # sleeps). With busy cleared first, another thread's call started then
    # and walked the gfx's movies while they were freed (a review of
    # 41a8b983). Busy now stays set until the frees end: that call raises.
    code = (
        "import threading, time, ysp.screen as yscr, ysp.gfx as ygfx, ysp.video as yvid, ysp.timeline as ytl\n"
        "inside, seen = threading.Event(), []\n"
        "class Probe:\n"
        "    x = 0.0\n"
        "    def __del__(self):\n"
        "        seen.append(threading.current_thread() is t)\n"
        "        inside.set()\n"
        "        time.sleep(0.3)\n"
        "s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "g = ygfx.Gfx(s)\n"
        "tl = ytl.Timeline(['x'])\n"
        "tl.bind(Probe(), 'x', 'x')\n"
        "box = [yvid.Movie(g, %r, timeline=tl, base=1, inline_decode=True), yvid.Movie(g, %r, inline_decode=True)]\n"
        "del tl\n"
        "stop = False\n"
        "def loop():\n"
        "    while not stop:\n"
        "        s.begin()\n"
        "        s.flip()\n"
        "t = threading.Thread(target=loop)\n"
        "t.start()\n"
        "time.sleep(0.2)\n"
        "box.clear()\n"
        "assert inside.wait(5)\n"
        "try:\n"
        "    s.wait_flip()\n"
        "    got = 'ran'\n"
        "except yscr.BusyError:\n"
        "    got = 'busy'\n"
        "stop = True\n"
        "t.join(10)\n"
        "print(seen, got, t.is_alive())\n"
        "s.close()\n" % (clips["s30"], clips["s30"]))
    out = alone(code)
    assert out.split() == ["[True]", "busy", "False"], out


@pytest.mark.skipif(not hasattr(os, "fork") or sys.platform == "darwin", reason="POSIX fork; macOS: Cocoa in a forked child")
def test_movie_dropped_in_a_forked_child(clips):
    # A fork while the parent's frame loop was in begin() or flip() left the
    # child's screen busy with no thread to end the call: a dealloc that
    # waited hung (5 of 5 children, b36e4658). The movie is parked and
    # leaks in the child. Inline decoding: the child has no decode thread
    # to join.
    out = alone(FRAME_LOOP % (1 / 60, clips["s30"], ", inline_decode=True") + (
        "import os, signal, warnings\n"
        "warnings.simplefilter('ignore', DeprecationWarning)\n"
        "codes = []\n"
        "for _ in range(10):\n"
        "    pid = os.fork()\n"
        "    if pid == 0:\n"
        "        signal.alarm(5)\n"
        "        box.clear()\n"
        "        del g\n"
        "        os._exit(0)\n"
        "    codes.append(os.waitpid(pid, 0)[1])\n"
        "    time.sleep(0.01)\n"
        "stop = True\n"
        "t.join(10)\n"
        "print(codes)\n"
        "s.close()\n"), timeout=120)
    assert out.strip() == str([0] * 10), out


def test_close_gives_movie_pins_back_after_the_lock(clips):
    # A screen's close gives back its movies' pins. A release can run any
    # finalizer: here the Timeline's last reference goes, and a bound
    # object's __del__ opens and closes a screen, which takes the binding's
    # video lock. Given back under the lock, it waited for itself (8ea71c24);
    # now they go back after the unlock. In a new interpreter, so a hang or
    # a crash fails the test.
    code = (
        "import ysp.screen as yscr, ysp.gfx as ygfx, ysp.timeline as ytl, ysp.video as yvid\n"
        "class Probe:\n"
        "    x = 0.0\n"
        "    def __del__(self):\n"
        "        with yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60):\n"
        "            print('probe')\n"
        "s = yscr.Screen(backend=yscr.Backend.SIM, sim_period=1 / 60)\n"
        "g = ygfx.Gfx(s)\n"
        "tl = ytl.Timeline(['x'])\n"
        "tl.bind(Probe(), 'x', 'x')\n"
        "m = yvid.Movie(g, %r, timeline=tl, base=1, inline_decode=True)\n"
        "del tl\n"
        "s.close()\n"
        "print('closed')\n" % clips["s30"])
    try:
        p = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        pytest.fail("the close did not end in 60 s (the lock waited for itself)")
    assert p.returncode == 0, (p.returncode, p.stderr)
    assert p.stdout.split() == ["probe", "closed"], p.stdout


def test_timeline_base(sim, clips):
    s, g = sim
    tl = ytl.Timeline(["x"])
    m = yvid.Movie(g, clips["s30"], timeline=tl, base=1, inline_decode=True)
    with pytest.raises(ytl.BusyError):
        tl.close()                                   # pinned while the movie lives
    m.play()
    for _ in range(20):
        f = s.begin()
        m.update()
        tl.evaluate(f.onset, f.period)
        g.begin(); m.draw(); g.end()
        s.flip()
    assert tl.base_time(1, f.onset) == pytest.approx(m.movie_time(f.onset), abs=1e-9)
    m.close()
    tl.close()
    with pytest.raises(yvid.Error):
        yvid.Movie(g, clips["s30"], timeline=ytl.Timeline(["x"]), base=0)   # a base 1..7 with a timeline
