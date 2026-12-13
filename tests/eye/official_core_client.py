"""The pupil-helpers flow (pupil-labs/pupil-helpers, python/) against a Pupil
Core endpoint, written out here: filter_messages.py (REQ 'SUB_PORT', a SUB
socket, msgpack.loads(raw=False)), pupil_remote_control.py ('t', 'R', 'r',
notify), remote_annotations.py (PUB_PORT, a PUB socket, an annotation with
new_trigger()'s keys, start_plugin Annotation_Capture). It prints one JSON
line per message it decoded and per command it sent.

Run (repository root):
    uv run --no-project --with pyzmq --with msgpack python tests/eye/official_core_client.py PORT SECONDS
"""
import json
import sys
import time

import msgpack
import zmq


def main():
    port = int(sys.argv[1])
    seconds = float(sys.argv[2])
    ctx = zmq.Context()
    req = ctx.socket(zmq.REQ)
    req.connect(f"tcp://127.0.0.1:{port}")
    out = sys.stdout

    def ask(s):
        req.send_string(s)
        r = req.recv_string()
        out.write(json.dumps({"kind": "cmd", "msg": s, "response": r}) + "\n")
        return r

    ask("v")
    for _ in range(5):
        t0 = time.monotonic()
        req.send_string("t")
        r = req.recv()
        t1 = time.monotonic()
        out.write(json.dumps({"kind": "t", "pupil_time": float(r), "rtt_s": t1 - t0}) + "\n")
    sub_port = ask("SUB_PORT")
    pub_port = ask("PUB_PORT")
    sub = ctx.socket(zmq.SUB)
    sub.connect(f"tcp://127.0.0.1:{sub_port}")
    for topic in ("gaze.", "pupil.", "fixations", "blinks", "annotation"):
        sub.setsockopt_string(zmq.SUBSCRIBE, topic)
    pub = ctx.socket(zmq.PUB)
    pub.connect(f"tcp://127.0.0.1:{pub_port}")
    # notify() as the helpers write it
    req.send_string("notify.start_plugin", flags=zmq.SNDMORE)
    req.send(msgpack.dumps({"subject": "start_plugin", "name": "Annotation_Capture", "args": {}},
                           use_bin_type=True))
    out.write(json.dumps({"kind": "cmd", "msg": "notify.start_plugin", "response": req.recv_string()}) + "\n")
    ask("R")
    end = time.monotonic() + seconds
    sent_annotation = False
    while time.monotonic() < end:
        if not sent_annotation and time.monotonic() > end - seconds / 2:
            req.send_string("t")
            t = float(req.recv())
            trig = {"topic": "annotation", "label": "official", "timestamp": t, "duration": 0.0}
            pub.send_string(trig["topic"], flags=zmq.SNDMORE)
            pub.send(msgpack.dumps(trig, use_bin_type=True))
            out.write(json.dumps({"kind": "sent_annotation", "timestamp": t}) + "\n")
            sent_annotation = True
        if not sub.poll(100):
            continue
        topic = sub.recv_string()
        frames = []
        while sub.get(zmq.RCVMORE):
            frames.append(sub.recv())
        msg = msgpack.loads(frames[0], raw=False)
        rec = {"kind": "msg", "topic": topic}
        for k in ("timestamp", "confidence", "norm_pos", "diameter", "diameter_3d", "id", "duration",
                  "dispersion", "type", "label", "gaze_point_3d", "method"):
            if k in msg:
                v = msg[k]
                rec[k] = list(v) if isinstance(v, (tuple, list)) else v
        out.write(json.dumps(rec) + "\n")
    ask("r")
    out.flush()


if __name__ == "__main__":
    main()
