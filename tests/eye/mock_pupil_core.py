"""Pupil Core mock: the network API of Pupil Capture, for tests/eye.

It copies what Capture's code does (pupil-labs/pupil, pupil_src):
  - main.py: an IPC backbone of an XSUB and an XPUB socket bound to random
    ports, joined by zmq.proxy; publishers connect PUB sockets to the XSUB.
  - zmq_tools.Msg_Streamer: a message is [topic, msgpack(payload,
    use_bin_type=True)].
  - pupil_remote_controller.py: a REP socket answers 'SUB_PORT', 'PUB_PORT',
    'R [name]', 'r', 'C', 'c', 'T <s>', 't' (repr of pupil time), 'v', and
    forwards a multipart notification to the backbone ("Message forwarded.").
  - Payloads as detector_base_plugin.py, pye3d_plugin.py, gazer_headset.py,
    fixation_detector.py (online: the same id many times, a sliding start,
    duration in ms, base_data as (topic, timestamp) references) and
    blink_detection.py ("blinks", type onset/offset, base_data the pupil
    history).

Every message published, every command and every annotation seen is a line
of the JSONL log. The first line on stdout is a JSON object with the ports.

Run (repository root):
    uv run --no-project --with pyzmq --with msgpack python tests/eye/mock_pupil_core.py --log core.jsonl
"""
import argparse
import json
import math
import os
import sys
import threading
import time

import msgpack
import zmq

LOCK = threading.Lock()
ARGS = argparse.Namespace()
LOG = None
TIMEBASE = [0.0]
STATE = {"frozen": False, "recording": False, "gaze_sent": 0}


def log(obj):
    with LOCK:
        LOG.write(json.dumps(obj) + "\n")
        LOG.flush()


def pupil_time():
    return time.monotonic() - TIMEBASE[0]


def scalars(topic, payload):
    """The top-level values a decoder reads, for the log."""
    out = {"topic": topic}
    for k in ("timestamp", "confidence", "norm_pos", "diameter", "diameter_3d", "id",
              "duration", "dispersion", "type", "label", "gaze_point_3d", "method"):
        if k in payload:
            v = payload[k]
            out[k] = list(v) if isinstance(v, tuple) else v
    return out


def send(sock, payload):
    """zmq_tools.Msg_Streamer.send()"""
    serialized = msgpack.packb(payload, use_bin_type=True)
    sock.send_string(payload["topic"], flags=zmq.SNDMORE)
    sock.send(serialized)


def pupil_datum(eye, k, t, method3d):
    """A pupil datum shaped as the 2D detector plus pye3d make it."""
    a = k / 40.0 + eye
    norm = [0.5 + 0.1 * math.sin(a), 0.5 + 0.1 * math.cos(a)]
    d = {
        "id": eye,
        "topic": f"pupil.{eye}.{'3d' if method3d else '2d'}",
        "method": "pye3d 0.3.2 real-time" if method3d else "2d c++",
        "norm_pos": norm,
        "diameter": 40.0 + 5.0 * math.sin(a / 3.0),
        "confidence": 0.9 + 0.05 * math.sin(a / 7.0),
        "timestamp": t,
        "ellipse": {"center": [96.0 + norm[0], 96.0 - norm[1]], "axes": [38.0, 42.0], "angle": 87.5},
    }
    if method3d:
        d.update({
            "sphere": {"center": [1.5, -0.5, 45.0], "radius": 10.392304845413264},
            "projected_sphere": {"center": [100.0, 92.0], "axes": [120.0, 120.0], "angle": 90.0},
            "circle_3d": {"center": [0.5, 0.25, 35.0], "normal": [0.1, 0.07, -0.99], "radius": 1.9},
            "diameter_3d": 3.8 + 0.4 * math.sin(a / 5.0),
            "model_confidence": 1.0,
            "theta": 1.62,
            "phi": -1.52,
            "location": [96.0 + norm[0], 96.0 - norm[1]],
        })
    return d


def publisher(ctx, pub_url, args):
    sock = ctx.socket(zmq.PUB)
    sock.connect(pub_url)
    time.sleep(0.3)  # let the PUB join the proxy before the first message
    period = 1.0 / args.rate
    k = 0
    fix_id = 0
    fix = None  # (id, first_k)
    history = []
    nxt = time.monotonic()
    while True:
        if STATE["frozen"]:
            time.sleep(0.05)
            continue
        t = pupil_time()
        m3d = (k // 50) % 2 == 0
        p0 = pupil_datum(0, k, t, m3d)
        p1 = pupil_datum(1, k, t + 0.0005, not m3d)
        history.append(p0)
        del history[:-args.blink_history]
        for p in (p0, p1):
            send(sock, p)
            log(dict(scalars(p["topic"], p), kind="pub"))
        # binocular gaze, and every 5th tick a monocular one
        g = {
            "eye_centers_3d": {"0": [20.0, 15.0, -20.0], "1": [-40.0, 15.0, -20.0]},
            "gaze_normals_3d": {"0": [-0.1, 0.05, 0.99], "1": [0.1, 0.05, 0.99]},
            "gaze_point_3d": [10.0 * math.sin(k / 30.0), 5.0 * math.cos(k / 30.0), 500.0],
            "norm_pos": (0.5 + 0.3 * math.sin(k / 50.0), 0.5 + 0.2 * math.cos(k / 50.0)),
            "topic": "gaze.3d.01.",
            "confidence": (p0["confidence"] + p1["confidence"]) / 2,
            "timestamp": (p0["timestamp"] + p1["timestamp"]) / 2,
            "base_data": [p0, p1],
        }
        send(sock, g)
        log(dict(scalars(g["topic"], g), kind="pub"))
        if k % 5 == 0:
            g1 = {
                "eye_center_3d": [20.0, 15.0, -20.0],
                "gaze_normal_3d": [-0.1, 0.05, 0.99],
                "gaze_point_3d": [1.0, 2.0, 400.0],
                "norm_pos": [0.25 + 0.001 * (k % 100), 0.75],
                "topic": "gaze.3d.0." if k % 10 == 0 else "gaze.2d.1.",
                "confidence": p0["confidence"],
                "timestamp": p0["timestamp"],
                "base_data": [p0],
            }
            if g1["topic"].startswith("gaze.2d"):
                del g1["eye_center_3d"], g1["gaze_normal_3d"], g1["gaze_point_3d"]
            send(sock, g1)
            log(dict(scalars(g1["topic"], g1), kind="pub"))
        STATE["gaze_sent"] += 1
        # online fixations: a new id every 60 ticks, updated every 4 ticks
        # for 40 ticks, with a sliding start and a duration near 300 ms
        if k % 60 == 0:
            fix = (fix_id, k)
            fix_id += 1
        if fix and k - fix[1] < 40 and k % 4 == 0:
            start = t - 0.3 + 0.001 * (k - fix[1])
            f = {
                "topic": "fixations",
                "norm_pos": [0.4, 0.6],
                "dispersion": 1.25,
                "method": "3d gaze",
                "base_data": [("gaze.3d.01.", start), ("gaze.3d.01.", t)],
                "timestamp": start,
                "duration": 300.0 + (k - fix[1]),
                "confidence": 0.95,
                "id": fix[0],
                "gaze_point_3d": [1.0, 2.0, 500.0],
            }
            send(sock, f)
            log(dict(scalars("fixations", f), kind="pub"))
        if k % 300 in (100, 130):
            b = {
                "topic": "blinks",
                "type": "onset" if k % 300 == 100 else "offset",
                "confidence": 0.75,
                "base_data": list(history),
                "timestamp": history[len(history) // 2]["timestamp"],
                "record": True,
            }
            send(sock, b)
            log(dict(scalars("blinks", b), kind="pub"))
        if args.big and k % 240 == 120:
            big = {"topic": "pupil.0.3d", "timestamp": t, "junk": b"\0" * (600 * 1024)}
            send(sock, big)
            log({"kind": "pub_big", "topic": "pupil.0.3d", "timestamp": t})
        k += 1
        if args.die_after and STATE["gaze_sent"] >= args.die_after:
            log({"kind": "die", "gaze_sent": STATE["gaze_sent"]})
            os._exit(0)
        if args.freeze_after and STATE["gaze_sent"] >= args.freeze_after:
            log({"kind": "freeze", "gaze_sent": STATE["gaze_sent"]})
            STATE["frozen"] = True
        nxt += period
        dt = nxt - time.monotonic()
        if dt > 0:
            time.sleep(dt)
        else:
            nxt = time.monotonic()


def remote(ctx, rep, pub_url, sub_url, version):
    """pupil_remote_controller.py's __on_recv(), with Msg_Dispatcher.notify
    replaced by a publish on the backbone (Capture's PULL socket republishes
    it the same way)."""
    ipc = ctx.socket(zmq.PUB)
    ipc.connect(pub_url)
    while True:
        msg = rep.recv_string()
        if STATE["frozen"]:
            time.sleep(3600)
        if rep.get(zmq.RCVMORE):
            frames = [msg.encode()]
            while True:
                frame = rep.recv(flags=zmq.NOBLOCK)
                frames.append(frame)
                if not rep.get(zmq.RCVMORE):
                    break
            ipc.send_multipart(frames)
            try:
                payload = msgpack.unpackb(frames[1], raw=False)
            except Exception:
                payload = None
            # Capture's plugins dispatch on notification["subject"] (plugin.py
            # on_notify); a payload whose subject is not the topic's tail
            # reaches the wrong handlers, one without it raises KeyError
            subject_ok = (msg.startswith("notify.") and isinstance(payload, dict) and
                          payload.get("subject") == msg[len("notify."):])
            log({"kind": "notify", "topic": msg, "payload": payload, "subject_ok": subject_ok})
            mode = msg.split(".")[1] if msg.count(".") >= 2 else ""
            if msg in ("notify.calibration.should_start", "notify.validation.should_start"):
                threading.Thread(target=choreography, args=(ctx, pub_url, mode), daemon=True).start()
            response = "Message forwarded."
        elif msg == "SUB_PORT":
            response = sub_url.split(":")[-1]
        elif msg == "PUB_PORT":
            response = pub_url.split(":")[-1]
        elif msg[0] == "R":
            send(ipc, {"topic": "notify.recording.should_start", "subject": "recording.should_start",
                       "session_name": msg[2:]})
            send(ipc, {"topic": "notify.recording.started", "subject": "recording.started",
                       "rec_path": "/tmp/mock/000", "session_name": msg[2:], "record_eye": True,
                       "compression": True, "start_time_synced": pupil_time()})
            STATE["recording"] = True
            response = "OK"
        elif msg[0] == "r":
            send(ipc, {"topic": "notify.recording.should_stop", "subject": "recording.should_stop"})
            send(ipc, {"topic": "notify.recording.stopped", "subject": "recording.stopped",
                       "rec_path": "/tmp/mock/000"})
            STATE["recording"] = False
            response = "OK"
        elif msg == "C" or msg == "c":
            response = "OK"
        elif msg[0] == "T":
            try:
                target = float(msg[2:])
            except Exception:
                response = f"'{msg[2:]}' cannot be converted to float."
            else:
                TIMEBASE[0] = time.monotonic() - target
                response = "Timesync successful."
        elif msg[0] == "t":
            # --hostile-time: longer than any buffer a client keeps for it
            response = "1" * 200 if ARGS.hostile_time else repr(pupil_time())
        elif msg[0] == "v":
            response = version
        else:
            response = "Unknown command."
        if ARGS.reply_delay_ms:
            time.sleep(ARGS.reply_delay_ms / 1000.0)
        rep.send_string(response)
        if msg not in ("t",):
            log({"kind": "cmd", "msg": msg, "response": response})


def choreography(ctx, pub_url, mode):
    """calibration_choreography/base_plugin.py: started, then stopped when
    the subject is done; for a calibration the gazer then announces its fit
    (gaze_mapping/notifications.py: calibration.successful or .failed)."""
    s = ctx.socket(zmq.PUB)
    s.connect(pub_url)
    time.sleep(0.2)
    for subject in ([mode + ".started", mode + ".stopped"] +
                    (["calibration.failed" if ARGS.cal_fail else "calibration.successful"]
                     if mode == "calibration" else [])):
        note = {"topic": "notify." + subject, "subject": subject}
        if subject == "calibration.failed":
            note.update({"reason": "Not sufficient pupil data available.", "gazer_class_name": "Gazer3D",
                         "timestamp": pupil_time(), "record": True})
        elif subject == "calibration.successful":
            note.update({"gazer_class_name": "Gazer3D", "timestamp": pupil_time(), "record": True})
        send(s, note)
        log({"kind": "pub_note", "subject": subject})
        time.sleep(0.15)
    s.close()


def watcher(ctx, sub_url):
    """What a recorder would see: annotations on the backbone."""
    s = ctx.socket(zmq.SUB)
    s.connect(sub_url)
    s.subscribe("annotation")
    while True:
        frames = s.recv_multipart()
        try:
            payload = msgpack.unpackb(frames[1], raw=False)
        except Exception as e:
            payload = {"error": str(e)}
        log({"kind": "annotation", "topic": frames[0].decode(), "payload": payload})


def main():
    global LOG
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=0, help="Pupil Remote port; 0 = any")
    ap.add_argument("--rate", type=float, default=120.0, help="pupil samples per eye per s")
    ap.add_argument("--log", required=True)
    ap.add_argument("--duration", type=float, default=60.0)
    ap.add_argument("--die-after", type=int, default=0, help="exit abruptly after this many gaze ticks")
    ap.add_argument("--freeze-after", type=int, default=0, help="stop publishing and answering")
    ap.add_argument("--blink-history", type=int, default=40)
    ap.add_argument("--big", action="store_true", help="publish a 600 KB message every 240 ticks")
    ap.add_argument("--version", default="3.5.1")
    ap.add_argument("--timebase", type=float, default=None, help="pupil time now (as 'T')")
    ap.add_argument("--cal-fail", action="store_true", help="calibrations fail")
    ap.add_argument("--hostile-time", action="store_true", help="answer 't' with 200 digits")
    ap.add_argument("--reply-delay-ms", type=float, default=0.0, help="wait this long before each REP reply")
    args = ap.parse_args()
    ARGS.__dict__.update(vars(args))
    LOG = open(args.log, "w", newline="\n")
    if args.timebase is not None:
        TIMEBASE[0] = time.monotonic() - args.timebase
    ctx = zmq.Context()
    xsub = ctx.socket(zmq.XSUB)
    xsub.bind(f"tcp://{args.host}:*")
    pub_url = xsub.last_endpoint.decode()
    xpub = ctx.socket(zmq.XPUB)
    xpub.bind(f"tcp://{args.host}:*")
    sub_url = xpub.last_endpoint.decode()
    threading.Thread(target=zmq.proxy, args=(xsub, xpub), daemon=True).start()
    rep = ctx.socket(zmq.REP)
    if args.port:
        rep.bind(f"tcp://{args.host}:{args.port}")
    else:
        rep.bind(f"tcp://{args.host}:*")
    rep_port = int(rep.last_endpoint.decode().split(":")[-1])
    threading.Thread(target=watcher, args=(ctx, sub_url), daemon=True).start()
    threading.Thread(target=remote, args=(ctx, rep, pub_url, sub_url, args.version), daemon=True).start()
    threading.Thread(target=publisher, args=(ctx, pub_url, args), daemon=True).start()
    log({"kind": "start", "zmq": zmq.zmq_version(), "pyzmq": zmq.__version__,
         "msgpack": list(msgpack.version)})
    print(json.dumps({"rep_port": rep_port, "sub_port": int(sub_url.split(":")[-1]),
                      "pub_port": int(pub_url.split(":")[-1])}), flush=True)
    time.sleep(args.duration)
    os._exit(0)


if __name__ == "__main__":
    main()
