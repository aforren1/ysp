"""Runs the Pupil mocks, the official clients and eye_pupil_test, and
compares what each side decoded with what the mock sent.

  1. Mock faithfulness (--official): the official client's decode of the
     mock's stream must equal the mock's log (Core: the pupil-helpers flow on
     pyzmq and msgpack; Neon: pupil-labs-realtime-api over UDP RTP).
  2. The backends: eye_pupil_test drives ysp/eye.h's public API. Its TSV
     (samples, events, marks) must equal the mock's log: values exactly, as
     float32; Neon times within one RTP tick; Core times to the ns.
  3. Loss: the die, freeze, unplugged and (Core) big and negative scenarios
     must end as the C test expects (its exit code).
  4. Review fixes: a hostile 't' reply (Core), a close during a slow connect
     (both), an eye-event stream that fails to set up, a 2 s RTSP session
     kept alive (Neon), and what the client sends back (UDP warm-up,
     receiver reports).

Run from the repository root, after building eye_pupil_test:
    uv run --no-project --python 3.12 python -I tests/eye/run_pupil_tests.py --bin ./eye_pupil_test --work DIR
--quick runs a subset, as ctest and the mutants do. DIR is created and
kept for inspection; delete it afterwards. Exits 77 when uv cannot
provide pyzmq and msgpack.
"""
import argparse
import json
import os
import signal
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
UV = ["uv", "run", "--no-project", "--python", "3.12"]
CORE_DEPS = ["--with", "pyzmq", "--with", "msgpack"]
NEON_DEPS = ["--with", "pupil-labs-realtime-api"]
FAIL = []
NAN = float("nan")

# ysp/input.h
FIX, SAC, BLINK = 1, 2, 3
PRESS, RELEASE, PROXIMITY = 1, 2, 4
EYE_BOTH = 2
# ysp/eye.h
LEFT, RIGHT, HOST_TIME = 1, 2, 0x10
EV_ONLINE = 1


def f32(x):
    return struct.unpack("!f", struct.pack("!f", float(x)))[0]


def same(a, b):
    """float32 equality; NaN equals NaN"""
    return (a != a and b != b) or a == b


def check(cond, what):
    if not cond:
        FAIL.append(what)
        print("FAIL:", what)
    return cond


def start_mock(script, deps, log, extra):
    # its own process group: killing uv alone leaves the mock running to
    # its --duration, holding ports and the caller's stdout (ctest waited
    # 50 s for it)
    p = subprocess.Popen(UV + deps + ["python", "-I", os.path.join(HERE, script), "--log", log] + extra,
                         stdout=subprocess.PIPE, text=True, start_new_session=(os.name == "posix"))
    ports = json.loads(p.stdout.readline())
    return p, ports


def stop(p):
    if os.name == "posix":
        try:
            os.killpg(p.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    else:
        p.kill()
    p.wait()


def jsonl(path):
    with open(path) as f:
        return [json.loads(line) for line in f if line.strip()]


def s_to_ns(s):
    """yeye__pl_s_to_ns"""
    x = s * 1e9
    return int(x + 0.5) if x >= 0 else -int(-x + 0.5)


def ticks(dev_ns):
    """yin_event.ticks: the device time in us, truncated, low 32 bits"""
    us = dev_ns // 1000 if dev_ns >= 0 else -((-dev_ns) // 1000)
    return us & 0xFFFFFFFF


def tick_near(a, b, tol):
    d = (a - b) & 0xFFFFFFFF
    return d <= tol or d >= 0x100000000 - tol


def tsv(path):
    """eye_pupil_test's S (samples), E (events) and M (marks) rows."""
    S, E, M = [], [], []
    with open(path) as f:
        for line in f:
            v = line.rstrip("\n").split("\t")
            if v[0] == "S":
                S.append({"seq": int(v[1]), "t": int(v[2]), "dev": int(v[3]),
                          "x": [f32(v[4]), f32(v[6])], "y": [f32(v[5]), f32(v[7])],
                          "p": [f32(v[8]), f32(v[9])], "q": [f32(v[10]), f32(v[11])],
                          "flags": int(v[12]), "unc": int(v[13])})
            elif v[0] == "E":
                E.append({"control": int(v[1]), "type": int(v[2]), "code": int(v[3]), "t": int(v[4]),
                          "ticks": int(v[5]), "x": f32(v[6]), "y": f32(v[7]), "value": f32(v[8]),
                          "mods": int(v[9])})
            elif v[0] == "M":
                M.append({"seq": int(v[1]), "dev": int(v[2]), "flags": int(v[3])})
    return S, E, M


def run_c(args, cmd, timeout=60):
    r = subprocess.run([args.bin] + cmd, capture_output=True, text=True, timeout=timeout)
    sys.stdout.write("".join("    " + ln + "\n" for ln in r.stdout.splitlines()))
    if r.stderr:
        sys.stdout.write("".join("    " + ln + "\n" for ln in r.stderr.splitlines()))
    return r.returncode


# ---------------------------------------------------------------- Core

FIELDS = ("timestamp", "confidence", "norm_pos", "diameter", "diameter_3d", "id", "duration", "dispersion",
          "type", "label", "gaze_point_3d", "method")


def core_slots(topic):
    """eye0 films the right eye: gaze.*.0. is slot 1"""
    return {"01": (0, 1), "0": (1,), "1": (0,)}.get(topic.split(".")[2], (0, 1))


def core_official(work):
    log = os.path.join(work, "core_official.jsonl")
    p, ports = start_mock("mock_pupil_core.py", CORE_DEPS, log, ["--duration", "30"])
    try:
        off = subprocess.run(UV + CORE_DEPS + ["python", "-I", os.path.join(HERE, "official_core_client.py"),
                                               str(ports["rep_port"]), "3"], capture_output=True, text=True,
                             timeout=60)
    finally:
        stop(p)
    with open(os.path.join(work, "official_core.jsonl"), "w", newline="\n") as f:
        f.write(off.stdout)
    mlog = jsonl(log)
    by_key = {(r["topic"], r["timestamp"]): r for r in mlog if r.get("kind") == "pub"}
    offi = [json.loads(ln) for ln in off.stdout.splitlines() if ln.strip()]
    msgs = [r for r in offi if r["kind"] == "msg" and r["topic"] != "annotation"]
    check(any(r["kind"] == "msg" and r["topic"] == "annotation" and r.get("label") == "official" for r in offi),
          "core: the official client did not see its annotation come back")
    check(any(r.get("kind") == "annotation" and r["payload"].get("label") == "official" for r in mlog),
          "core: the official annotation did not reach the backbone")
    good = 0
    for m in msgs:
        s = by_key.get((m["topic"], m.get("timestamp")))
        if s and all(m.get(k) == s.get(k) for k in FIELDS):
            good += 1
    print("  core official flow: %d messages decoded, %d equal to the mock's log" % (len(msgs), good))
    check(len(msgs) > 300 and good == len(msgs), "core: official decode differs from the mock")


def core_compare(log, out, sc):
    mlog = jsonl(log)
    sent = [r for r in mlog if r.get("kind") == "pub"]
    gaze = {}
    for r in sent:
        if r["topic"].startswith("gaze."):
            gaze.setdefault(s_to_ns(r["timestamp"]), []).append(r)
    # the 3D diameters each slot may carry
    mm = {0: set(), 1: set()}
    for r in sent:
        if r["topic"].startswith("pupil.") and "diameter_3d" in r:
            mm[0 if r["topic"].split(".")[1] == "1" else 1].add(f32(r["diameter_3d"]))
    S, E, M = tsv(out)
    ok, bad = 0, []
    for r in S:
        hit = False
        for g in gaze.get(r["dev"], []):
            slots = core_slots(g["topic"])
            if (r["flags"] & 3) != sum(LEFT if k == 0 else RIGHT for k in slots):
                continue
            good = all(r["x"][k] == f32(g["norm_pos"][0]) and r["y"][k] == f32(g["norm_pos"][1]) and
                       r["q"][k] == f32(g["confidence"]) and (r["p"][k] != r["p"][k] or r["p"][k] in mm[k])
                       for k in slots)
            good = good and all(r["x"][k] != r["x"][k] for k in (0, 1) if k not in slots)
            if good:
                hit = True
                break
        if hit:
            ok += 1
        else:
            bad.append(r["dev"])
    with_pupil = sum(1 for r in S if any(r["p"][k] == r["p"][k] for k in (0, 1)))
    print("  core %s: %d samples, %d equal to the mock's log, %d with a 3D pupil" % (sc, len(S), ok, with_pupil))
    check(ok == len(S) and ok > 300, "core %s: %d sample mismatches, first %s" % (sc, len(bad), bad[:3]))
    check(with_pupil > len(S) // 4, "core %s: few samples with a pupil diameter" % sc)
    # fixations: PRESS at the id's first start (or, for an id that began
    # before the subscription, its first update seen); RELEASE at the latest
    # start plus duration, at the fixation's norm_pos
    fx = {}
    for s in sent:
        if s["topic"] == "fixations":
            t = s_to_ns(s["timestamp"])
            e = fx.setdefault(s["id"], {"start": t, "end": -2 ** 63, "all": set(),
                                        "pos": (f32(s["norm_pos"][0]), f32(s["norm_pos"][1]))})
            e["end"] = max(e["end"], t + s_to_ns(s["duration"] / 1000.0))
            e["all"].add(ticks(t))
    starts = {ticks(e["start"]): e for e in fx.values()}
    anyupd = set().union(*[e["all"] for e in fx.values()]) if fx else set()
    blinks = {(ticks(s_to_ns(s["timestamp"])), s["type"]) for s in sent if s["topic"] == "blinks"}
    fp = [e for e in E if e["control"] == FIX and e["type"] == PRESS]
    fr = [e for e in E if e["control"] == FIX and e["type"] == RELEASE]
    bl = [e for e in E if e["control"] == BLINK]
    fpok = sum(1 for i, e in enumerate(fp) if e["ticks"] in starts or (i == 0 and e["ticks"] in anyupd))
    frok = sum(1 for e in fr if any(tick_near(e["ticks"], ticks(f["end"]), 1) and (e["x"], e["y"]) == f["pos"]
                                    for f in fx.values()))
    blok = sum(1 for e in bl if (e["ticks"], "onset" if e["type"] == PRESS else "offset") in blinks)
    evs = fp + fr + bl
    online = sum(1 for e in evs if e["mods"] == EV_ONLINE and e["code"] == EYE_BOTH)
    # tracked covers only the slots a datum fills: no PROXIMITY from Core
    check(len(E) == len(evs), "core %s: events other than fixations and blinks" % sc)
    print("  core %s: fixation starts %d/%d, ends %d/%d, blinks %d/%d, ONLINE flag %d/%d" % (
        sc, fpok, len(fp), frok, len(fr), blok, len(bl), online, len(evs)))
    check(fp and fpok == len(fp) and fr and frok == len(fr), "core %s: fixations" % sc)
    check(bl and blok == len(bl), "core %s: blinks" % sc)
    check(online == len(evs), "core %s: the ONLINE flag" % sc)
    ann = [r for r in mlog if r.get("kind") == "annotation" and r["payload"].get("label") == "ysp_mark"]
    good = len(M) == 1 and len(ann) == 1 and abs(s_to_ns(ann[0]["payload"]["timestamp"]) - M[0]["dev"]) <= 2
    check(good, "core %s: the mark's annotation %s against the MARK record %s" % (sc, ann, M))
    if good:
        print("  core %s: the mark's annotation at pupil time %.9f s; the MARK record at %d ns" % (
            sc, ann[0]["payload"]["timestamp"], M[0]["dev"]))
    cm = [r.get("msg") for r in mlog if r.get("kind") == "cmd"]
    notes = [r["topic"] for r in mlog if r.get("kind") == "notify"]
    check(any(c == "R" or c.startswith("R ") for c in cm) and "r" in cm and "v" in cm and "bogus" in cm,
          "core %s: commands %s" % (sc, cm))
    check("notify.start_plugin" in notes and "notify.calibration.should_start" in notes and
          "notify.validation.should_start" in notes, "core %s: notifications %s" % (sc, notes))
    bad = [r["topic"] for r in mlog if r.get("kind") == "notify" and not r.get("subject_ok")]
    check(not bad, "core %s: notifications whose subject is not the topic's: %s" % (sc, bad))
    if sc == "normal":
        # desc.commands (eye.h v0.7.0): after the connect's own start_plugin, in order
        at = {}
        for i, r in enumerate(mlog):
            key = r.get("msg") if r.get("kind") == "cmd" else r.get("topic") if r.get("kind") == "notify" else None
            at.setdefault(key, i)
        check("nope_at_connect" in at and at.get("notify.start_plugin", 1 << 30) < at.get("c", -1) < at["nope_at_connect"],
              "core normal: desc.commands not sent in order after start_plugin")
        # yeye_pupil_core_notify() (eye.h v0.7.0): the subject merged before the caller's pairs
        got = {r["topic"]: r["payload"] for r in mlog if r.get("kind") == "notify"}
        check(got.get("notify.ysp.test") == {"subject": "ysp.test", "label": "go", "n": 3} and
              got.get("notify.ysp.empty") == {"subject": "ysp.empty"} and "notify.ysp.queued" in got and
              not any(t.startswith("notify.ysp.bad") or t.startswith("notify.ysp bad") for t in got),
              "core normal: yeye_pupil_core_notify() payloads %s" % {t: p for t, p in got.items() if t.startswith("notify.ysp")})
    if sc == "negative":
        devs = [r["dev"] for r in S]
        check(devs and min(devs) < 0 < max(devs), "core negative: the device time did not cross 0")
        # a wrapped device time would bend the map at 0
        off = [r["t"] - r["dev"] for r in S if not (r["flags"] & HOST_TIME)]
        if devs and off:
            print("  core negative: device time %.3f s to %.3f s; host minus device spread %.1f us" % (
                min(devs) / 1e9, max(devs) / 1e9, (max(off) - min(off)) / 1e3))
            check(max(off) - min(off) < 2_000_000, "core negative: the map bends")


def core(args, work):
    if args.official:
        core_official(work)
    scen = [("normal", []), ("die", ["--die-after", "300"])]
    if args.quick:
        scen += [("negative", ["--timebase", "-1.5"])]
    else:
        scen += [("freeze", ["--freeze-after", "300"]), ("big", ["--big"]), ("negative", ["--timebase", "-1.5"])]
    scen += [("hostile", ["--hostile-time"]), ("slowclose", ["--reply-delay-ms", "1500"])]
    for sc, extra in scen:
        log = os.path.join(work, "core_%s.jsonl" % sc)
        out = os.path.join(work, "c_core_%s.tsv" % sc)
        p, ports = start_mock("mock_pupil_core.py", CORE_DEPS, log, ["--duration", "30"] + extra)
        try:
            rc = run_c(args, ["core", str(ports["rep_port"]), out, sc])
            check(rc == 0, "core %s: eye_pupil_test exit %d" % (sc, rc))
        finally:
            stop(p)
        if sc in ("normal", "big", "negative"):
            core_compare(log, out, sc)


# ---------------------------------------------------------------- Neon

OFFICIAL_TYPE = {9: "GazeData", 17: "DualMonocularGazeData", 25: "BinoAndDualMonoGazeData", 65: "EyestateGazeData",
                 89: "EyestateEyelidGazeData", 105: "EyestateEyelidDualMonoGazeData"}


def official_values(fmt, d):
    if fmt == 9:
        return [d["x"], d["y"], 255 if d["worn"] else 0]
    if fmt == 17:
        return [d["left"][0], d["left"][1], 255 if d["worn"] else 0, d["right"][0], d["right"][1]]
    v = [d["x"], d["y"], 255 if d["worn"] else 0]
    if fmt == 25:
        return v + [d["mono_left_x"], d["mono_left_y"], d["mono_right_x"], d["mono_right_y"]]
    for side in ("left", "right"):
        v += [d["pupil_diameter_" + side]] + [d["eyeball_center_%s_%s" % (side, a)] for a in "xyz"] + \
             [d["optical_axis_%s_%s" % (side, a)] for a in "xyz"]
    if fmt >= 89:
        for side in ("left", "right"):
            v += [d["eyelid_angle_top_" + side], d["eyelid_angle_bottom_" + side], d["eyelid_aperture_" + side]]
    if fmt == 105:
        v += [d["mono_left_x"], d["mono_left_y"], d["mono_right_x"], d["mono_right_y"]]
    return v


def neon_expect(fmt, v):
    """The mock's values as the sample's slots: [x0, y0, x1, y1], [p0, p1], flags"""
    if v[2] != 255:
        return [NAN] * 4, [NAN, NAN], 0
    if fmt == 17:
        return [f32(v[0]), f32(v[1]), f32(v[3]), f32(v[4])], [NAN, NAN], LEFT | RIGHT
    xy = [f32(v[0]), f32(v[1]), f32(v[0]), f32(v[1])]
    if fmt >= 65:
        return xy, [f32(v[3]), f32(v[10])], LEFT | RIGHT
    return xy, [NAN, NAN], LEFT | RIGHT


def neon_official_compare(fmt, off, mlog, tick):
    sent = [r for r in mlog if r.get("kind") == "gaze"]
    evs = {r["start"]: r for r in mlog if r.get("kind") == "eye_events" and "start" in r}
    offi = [json.loads(ln) for ln in off.stdout.splitlines() if ln.strip()]
    og = [d for d in offi if d["kind"] == "gaze"]
    ok = 0
    for d in og:
        m = min(sent, key=lambda s: abs(s["t_q_ns"] - d["timestamp_unix_ns"]))
        if (abs(m["t_q_ns"] - d["timestamp_unix_ns"]) <= tick + 1000 and d["type"] == OFFICIAL_TYPE[fmt]
                and official_values(fmt, d) == m["values"]):
            ok += 1
    oe = [d for d in offi if d["kind"] == "eye_event"]
    eok = sum(1 for d in oe if d["start_time_ns"] in evs and d.get("end_time_ns", evs[d["start_time_ns"]].get("end"))
              == evs[d["start_time_ns"]].get("end") and d["event_type"] == evs[d["start_time_ns"]]["type"])
    te = [d for d in offi if d["kind"] == "time_echo"]
    ev = [d for d in offi if d["kind"] == "event"]
    print("  neon %3d official: gaze %d/%d equal (%s), eye events %d/%d, time echo offset %s ms, event %s" % (
        fmt, ok, len(og), OFFICIAL_TYPE[fmt], eok, len(oe), te[0]["offset_ms_mean"] if te else None,
        ev[0]["timestamp"] if ev else None))
    check(len(og) == 50 and ok == 50, "neon %d: official gaze decode differs from the mock" % fmt)
    check(len(oe) >= 5 and eok == len(oe), "neon %d: official eye events differ" % fmt)
    check(te and abs(te[0]["offset_ms_mean"] + 1234.5) <= 2, "neon %d: official time echo offset" % fmt)
    check(ev and ev[0]["timestamp"] == 1_700_000_000_123_456_789, "neon %d: official event" % fmt)


def neon_compare(fmt, tr, mlog, out, tick):
    sent = sorted((r for r in mlog if r.get("kind") == "gaze"), key=lambda r: r["t_ns"])
    S, E, M = tsv(out)
    # the core's PROXIMITY: one per eye at each change of worn (the mock
    # takes the glasses off every 2 s)
    prox = [(e["code"], e["value"]) for e in E if e["type"] == PROXIMITY]
    E = [e for e in E if e["type"] != PROXIMITY]
    want, known = [], [None, None]
    for r in S:
        for k in (0, 1):
            v = 1.0 if r["flags"] & (LEFT if k == 0 else RIGHT) else 0.0
            if known[k] is not None and known[k] != v:
                want.append((k, v))
            known[k] = v
    check(prox == want and len(want) >= 2, "neon %d %s: PROXIMITY events %s, expected %s" % (fmt, tr, prox, want))
    good, worst = 0, 0
    for r in S:
        m = min(sent, key=lambda s: abs(s["t_ns"] - r["dev"]))
        err = abs(m["t_ns"] - r["dev"])
        worst = max(worst, err)
        xy, pp, fl = neon_expect(fmt, m["values"])
        got = [r["x"][0], r["y"][0], r["x"][1], r["y"][1]]
        if (err <= tick + 1 and (r["flags"] & 3) == fl and all(same(a, b) for a, b in zip(got, xy)) and
                all(same(a, b) for a, b in zip(r["p"], pp)) and r["q"][0] != r["q"][0]):
            good += 1
    want = []
    for r in mlog:
        if r.get("kind") != "eye_events":
            continue
        t, v = r["type"], r.get("values")
        if t == 3:
            want.append((FIX, PRESS, ticks(r["start"]), NAN, NAN, 0.0))
        elif t == 2:
            want.append((SAC, PRESS, ticks(r["start"]), NAN, NAN, 0.0))
        elif t == 1:
            want.append((FIX, RELEASE, ticks(r["end"]), f32(v[4]), f32(v[5]), 0.0))
        elif t == 0:
            want.append((SAC, RELEASE, ticks(r["end"]), f32(v[2]), f32(v[3]), f32(v[9]) * f32(v[7]) / f32(v[6])))
        elif t == 4:
            want.append((BLINK, PRESS, ticks(r["start"]), NAN, NAN, 0.0))
            want.append((BLINK, RELEASE, ticks(r["end"]), NAN, NAN, 0.0))
    eok = 0
    for e in E:
        for i, w in enumerate(want):
            if ((e["control"], e["type"], e["ticks"]) == w[:3] and same(e["x"], w[3]) and same(e["y"], w[4]) and
                    abs(e["value"] - w[5]) <= 1e-5 * max(1.0, abs(w[5])) and e["code"] == EYE_BOTH and
                    e["mods"] == 0):
                eok += 1
                del want[i]
                break
    print("  neon %3d %s: samples %d/%d equal, worst time error %.1f us (one tick %.1f us); events %d/%d" % (
        fmt, tr, good, len(S), worst / 1e3, tick / 1e3, eok, len(E)))
    check(len(S) > 300 and good == len(S), "neon %d %s: samples" % (fmt, tr))
    check(len(E) >= 10 and eok == len(E), "neon %d %s: events" % (fmt, tr))
    hp = [r for r in mlog if r.get("kind") == "event" and r["name"] == "ysp_mark"]
    # both transports' runs share one mock: one event each
    check(len(M) == 1 and any(h["given"] and h["timestamp"] == M[0]["dev"] for h in hp),
          "neon %d %s: the mark's event %s against the MARK record %s" % (fmt, tr, hp, M))


def neon(args, work):
    rate = 90000
    tick = 1e9 / rate
    if args.quick:
        runs = {105: ["udp"], 17: ["tcp"]}
    else:
        runs = {f: ["udp", "tcp"] for f in (9, 17, 25, 65, 89, 105)}
    for fmt, trs in runs.items():
        log = os.path.join(work, "neon_%d.jsonl" % fmt)
        p, ports = start_mock("mock_neon.py", [], log, ["--duration", "60", "--gaze-format", str(fmt),
                                                       "--clock-rate", str(rate), "--phone-offset-ms", "1234.5"]
                              + (["--chunked"] if fmt in (25, 89) else []))
        outs, off = {}, None
        try:
            if args.official:
                off = subprocess.run(UV + NEON_DEPS + ["python", "-I", os.path.join(HERE, "official_neon_client.py"),
                                                       "127.0.0.1", str(ports["http"]), "50"],
                                     capture_output=True, text=True, timeout=90)
                with open(os.path.join(work, "official_neon_%d.jsonl" % fmt), "w", newline="\n") as f:
                    f.write(off.stdout)
                check(off.returncode == 0, "neon %d: official client exit %d: %s" % (
                    fmt, off.returncode, off.stderr[-500:]))
            for tr in trs:
                outs[tr] = os.path.join(work, "c_neon_%d_%s.tsv" % (fmt, tr))
                rc = run_c(args, ["neon", str(ports["http"]), outs[tr], tr, "normal"])
                check(rc == 0, "neon %d %s: exit %d" % (fmt, tr, rc))
        finally:
            stop(p)
        mlog = jsonl(log)
        if off is not None:
            neon_official_compare(fmt, off, mlog, tick)
        for tr, path in outs.items():
            neon_compare(fmt, tr, mlog, path, tick)
        neon_uplink(fmt, trs, mlog)
    neon_fixes(args, work)
    loss = (("freeze", ["--freeze-after", "400"]), ("die", ["--die-after", "400"]), ("unplugged", ["--unplugged"]))
    for sc, extra in loss:
        for tr in (("udp",) if args.quick and sc != "die" else ("tcp",) if args.quick else ("udp", "tcp")):
            log = os.path.join(work, "neon_%s_%s.jsonl" % (sc, tr))
            p, ports = start_mock("mock_neon.py", [], log, ["--duration", "20", "--skip-every", "50",
                                                           "--rtp-base-near-wrap"] + extra)
            try:
                rc = run_c(args, ["neon", str(ports["http"]), os.path.join(work, "c_neon_%s_%s.tsv" % (sc, tr)),
                                  tr, sc])
                check(rc == 0, "neon %s %s: exit %d" % (sc, tr, rc))
            finally:
                stop(p)


def neon_uplink(fmt, trs, mlog):
    """aiortsp's uplink: 5 warm-up datagrams of 200 bytes to each server
    port (UDP), then receiver reports (UDP to the RTCP port, or
    interleaved channel 1)."""
    for kind in ("gaze", "eye_events"):
        udp = [r for r in mlog if r.get("kind") == "client_udp" and r["stream"] == kind]
        warm = {w: sum(1 for r in udp if r["port"] == w and r["n"] == 200) for w in ("rtp", "rtcp")}
        rr_udp = sum(1 for r in udp if r["port"] == "rtcp" and r["n"] != 200 and r["pt"] == 201)
        rr_tcp = sum(1 for r in mlog if r.get("kind") == "client_rtcp" and r["stream"] == kind and r["chan"] == 1
                     and r["pt"] == 201)
        print("  neon %3d %s uplink: warm-up rtp %d, rtcp %d; receiver reports udp %d, tcp %d" % (
            fmt, kind, warm["rtp"], warm["rtcp"], rr_udp, rr_tcp))
        if "udp" in trs:
            check(warm["rtp"] >= 5 and warm["rtcp"] >= 5, "neon %d %s: UDP warm-up %s" % (fmt, kind, warm))
            check(rr_udp >= 1, "neon %d %s: no receiver report over UDP" % (fmt, kind))
        if "tcp" in trs:
            check(rr_tcp >= 1, "neon %d %s: no receiver report over TCP" % (fmt, kind))


def neon_fixes(args, work):
    trs = ("udp",) if args.quick else ("udp", "tcp")
    long70 = "LONG-SERIAL-0123456789012345678901234567890123456789012345678901234567"
    for sc, cmd_sc, extra in (("keepalive", "normal", ["--session-timeout", "2"]),
                              ("noevents", "noevents", ["--events-fail"]),
                              ("slowclose", "slowclose", ["--rtsp-delay-ms", "1500"]),
                              # desc.serial (ysp/eye.h v0.2.0)
                              ("swap", "swap", ["--swap-after", "200"]),
                              ("wrongunit", "wrongunit", []),
                              ("longserial", "longserial", ["--serial", long70])):
        for tr in trs:
            log = os.path.join(work, "neon_%s_%s.jsonl" % (sc, tr))
            p, ports = start_mock("mock_neon.py", [], log, ["--duration", "30", "--gaze-format", "105"] + extra)
            try:
                rc = run_c(args, ["neon", str(ports["http"]), os.path.join(work, "c_neon_%s_%s.tsv" % (sc, tr)),
                                  tr, cmd_sc])
                check(rc == 0, "neon %s %s: exit %d" % (sc, tr, rc))
            finally:
                stop(p)
            mlog = jsonl(log)
            if sc == "keepalive":
                kas = [r for r in mlog if r.get("kind") == "rtsp" and r["method"] in ("GET_PARAMETER", "OPTIONS")
                       and r["stream"] == "gaze"]
                expired = [r for r in mlog if r.get("kind") == "rtsp_expired"]
                print("  neon keepalive %s: %d keepalives on gaze after the first OPTIONS, %d sessions expired" % (
                    tr, len(kas) - 1, len(expired)))
                # the mock ends a session 2 s after its last request; the run
                # plays for more than 3 s
                check(len(kas) - 1 >= 1 and not expired, "neon keepalive %s: %d keepalives, %d expired" % (
                    tr, len(kas) - 1, len(expired)))


def deps_ok():
    try:
        r = subprocess.run(UV + CORE_DEPS + ["python", "-I", "-c", "import zmq, msgpack"], capture_output=True,
                           timeout=600)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return r.returncode == 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--only", choices=("core", "neon"))
    ap.add_argument("--quick", action="store_true", help="a subset, as ctest and the mutants run it")
    ap.add_argument("--official", action="store_true", help="also check the mocks against the official clients")
    args = ap.parse_args()
    if not deps_ok():
        print("SKIP: uv cannot provide pyzmq and msgpack")
        return 77
    os.makedirs(args.work, exist_ok=True)
    t = time.time()
    if args.only != "neon":
        print("Pupil Core")
        core(args, args.work)
    if args.only != "core":
        print("Neon")
        neon(args, args.work)
    print("%s in %.0f s: %d failures" % ("PASS" if not FAIL else "FAIL", time.time() - t, len(FAIL)))
    return 1 if FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
