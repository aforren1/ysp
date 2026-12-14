"""Neon mock: the Companion app's real-time API, for tests/eye. Standard
library only.

What it serves follows the official client (pupil-labs/realtime-python-api
1.9.1 and the aiortsp it vendors):
  - HTTP on --http-port: GET /api/status ({"message", "result": [components
    as {"model", "data"}]}), POST /api/recording:start, :stop_and_save,
    :cancel, POST /api/event ({"name", "timestamp"?} -> result with
    "timestamp" in Unix ns).
  - RTSP (one TCP port per sensor): OPTIONS (Public), DESCRIBE (SDP),
    SETUP (UDP client_port, as the official client asks, or TCP
    interleaved), PLAY, GET_PARAMETER, TEARDOWN.
  - RTP: 12-byte headers; gaze payloads of 9, 17, 25, 65, 89 or 105 bytes
    and eye-event payloads (types 0 to 5), big-endian. RTCP: a sender report
    (with an SDES CNAME) before the first packet and every --sr-interval s.
  - Time Echo on its own TCP port: 8 bytes in, the same 8 and the phone's
    Unix ms out.
  - What the client sends back: datagrams to the server ports (aiortsp's
    warm-up, receiver reports) and interleaved RTCP are logged. A session
    with no RTSP request for --session-timeout s is ended, as a server
    may end it.
What the real app does beyond what the client reads (the SDP's encoding
name, the sensor's params string, the real clock rate) is not known here;
the mock picks values, and the C code reads them from the stream as the
official client does.

The "phone clock" is time.time_ns() + --phone-offset-ms. Every packet, sender
report, event and echo is a JSONL log line. The first stdout line is JSON
with the ports.

Run (repository root):
    uv run --no-project python tests/eye/mock_neon.py --log neon.jsonl
"""
import argparse
import http.server
import json
import math
import os
import random
import select
import socket
import socketserver
import struct
import threading
import time

LOCK = threading.Lock()
LOG = None
ARGS = None
STATE = {"recording": None, "gaze_sent": 0, "frozen": False, "sessions": 0, "fmt_i": 0, "serial": "MOCK-MODULE-1"}
FORMATS = (9, 17, 25, 65, 89, 105)


def log(obj):
    with LOCK:
        LOG.write(json.dumps(obj) + "\n")
        LOG.flush()


def phone_ns():
    return time.time_ns() + int(ARGS.phone_offset_ms * 1_000_000)


# ---------------------------------------------------------------- HTTP


def status_components(ports):
    comps = [
        {"model": "Phone", "data": {
            "battery_level": 87, "battery_state": "OK", "device_id": "mock-0123456789",
            "device_name": "Neon Companion (mock)", "ip": "127.0.0.1", "memory": 50_000_000_000,
            "memory_state": "OK", "time_echo_port": ports["te"]}},
        {"model": "Hardware", "data": {
            "version": "2", "glasses_serial": "-1", "world_camera_serial": "-1",
            "module_serial": STATE["serial"]}},
        # a websocket sensor of the same name: the client must pick DIRECT
        {"model": "Sensor", "data": {
            "sensor": "gaze", "conn_type": "WEBSOCKET", "connected": True, "ip": "127.0.0.1",
            "params": "camera=gaze", "port": 8686, "protocol": "ws", "stream_error": False}},
        {"model": "Sensor", "data": {
            "sensor": "gaze", "conn_type": "DIRECT", "connected": not ARGS.unplugged,
            "ip": "127.0.0.1", "params": "camera=gaze", "port": ports["gaze"], "protocol": "rtsp",
            "stream_error": False}},
        {"model": "Sensor", "data": {
            "sensor": "eye_events", "conn_type": "DIRECT", "connected": True, "ip": "127.0.0.1",
            "params": "camera=eye_events", "port": ports["events"], "protocol": "rtsp",
            "stream_error": False}},
        {"model": "Sensor", "data": {
            "sensor": "world", "conn_type": "DIRECT", "connected": True, "ip": "127.0.0.1",
            "params": "camera=world", "port": ports["gaze"], "protocol": "rtsp", "stream_error": True}},
        {"model": "NetworkDevice", "data": {"ip": "127.0.0.1", "device_id": "x", "device_name": "y",
                                            "connected": True}},
    ]
    if STATE["recording"]:
        comps.append({"model": "Recording", "data": {"action": "START", "id": STATE["recording"],
                                                     "message": "", "rec_duration_ns": 1000}})
    return comps


class Http(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    ports = None

    def log_message(self, *a):
        pass

    def reply(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        if ARGS.chunked:
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for i in range(0, len(body), 100):
                part = body[i:i + 100]
                self.wfile.write(b"%x\r\n%s\r\n" % (len(part), part))
            self.wfile.write(b"0\r\n\r\n")
        else:
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    def do_GET(self):
        if self.path == "/api/status":
            self.reply(200, {"message": "Success", "result": status_components(self.ports)})
        else:
            self.reply(404, {"message": "not found"})

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        log({"kind": "http", "path": self.path, "body": raw.decode("utf-8", "replace")})
        if self.path == "/api/recording:start":
            if STATE["recording"]:
                self.reply(400, {"message": "Recording already running"})
                return
            STATE["recording"] = "4f1c2b9e-mock-%d" % random.randint(0, 10**6)
            self.reply(200, {"message": "Started recording", "result": {"id": STATE["recording"]}})
        elif self.path in ("/api/recording:stop_and_save", "/api/recording:cancel"):
            if not STATE["recording"]:
                self.reply(400, {"message": "Recording not running"})
                return
            STATE["recording"] = None
            self.reply(200, {"message": "Stopped recording", "result": {}})
        elif self.path == "/api/event":
            ev = json.loads(raw or b"{}")
            ts = ev.get("timestamp") or phone_ns()
            log({"kind": "event", "name": ev.get("name"), "timestamp": ts, "given": "timestamp" in ev})
            self.reply(200, {"message": "Event sent", "result": {"recording_id": STATE["recording"],
                                                                  "timestamp": ts}})
        else:
            self.reply(404, {"message": "not found"})


# ---------------------------------------------------------------- Time Echo


class TimeEcho(socketserver.BaseRequestHandler):
    def handle(self):
        s = self.request
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        buf = b""
        while True:
            try:
                d = s.recv(64)
            except OSError:
                return
            if not d:
                return
            if STATE["frozen"]:
                continue
            buf += d
            while len(buf) >= 8:
                q, buf = buf[:8], buf[8:]
                ms = phone_ns() // 1_000_000
                s.sendall(q + struct.pack("!Q", ms))
                log({"kind": "te", "echo": struct.unpack("!Q", q)[0], "ms": ms})


# ---------------------------------------------------------------- RTSP


def ntp_of(unix_ns):
    sec = unix_ns // 1_000_000_000 + 2208988800
    frac = ((unix_ns % 1_000_000_000) << 32) // 1_000_000_000
    return sec & 0xFFFFFFFF, frac


def gaze_payload(fmt, k):
    a = k / 100.0
    x, y = 800.0 + 300.0 * math.sin(a), 600.0 + 200.0 * math.cos(a)
    worn = 255 if (k // 400) % 2 == 0 else 0
    lx, ly, rx, ry = x - 12.5, y + 1.5, x + 12.5, y - 1.5
    eye = [3.9 + 0.2 * math.sin(a / 3), -29.3125, 11.6875, -42.15625, -0.1, 0.05, 0.99,
           3.2 + 0.2 * math.cos(a / 3), 33.21875, 12.84375, -45.34375, 0.1, 0.05, 0.99]
    lid = [0.6, -0.4, 9.5, 0.62, -0.41, 9.25]
    if fmt == 9:
        vals = [x, y, worn]
        b = struct.pack("!ffB", x, y, worn)
    elif fmt == 17:
        vals = [lx, ly, worn, rx, ry]
        b = struct.pack("!ffBff", lx, ly, worn, rx, ry)
    elif fmt == 25:
        vals = [x, y, worn, lx, ly, rx, ry]
        b = struct.pack("!ffBffff", *vals)
    elif fmt == 65:
        vals = [x, y, worn] + eye
        b = struct.pack("!ffB" + "f" * 14, *vals)
    elif fmt == 89:
        vals = [x, y, worn] + eye + lid
        b = struct.pack("!ffB" + "f" * 20, *vals)
    else:
        vals = [x, y, worn] + eye + lid + [lx, ly, rx, ry]
        b = struct.pack("!ffB" + "f" * 24, *vals)
    assert len(b) == fmt
    # the values as float32 rounds them, so a reader compares exactly
    out = []
    for v, c in zip(vals, ("ffB" + "f" * 24) if fmt != 17 else "ffBff"):
        out.append(v if c == "B" else struct.unpack("!f", struct.pack("!f", v))[0])
    return b, out


class Stream:
    """One PLAYing session: RTP and RTCP to the client."""

    def __init__(self, kind, send_rtp, send_rtcp, fmt):
        self.kind, self.send_rtp, self.send_rtcp, self.fmt = kind, send_rtp, send_rtcp, fmt
        self.ssrc = random.getrandbits(32)
        self.seq = random.getrandbits(16)
        self.rate = ARGS.clock_rate
        self.t_base = phone_ns()
        self.rtp_base = random.getrandbits(32) if not ARGS.rtp_base_near_wrap else 0xFFFFFFFF - 2000
        self.packets = 0
        self.octets = 0
        self.stop = False

    def rtp_ts(self, t_ns):
        return (self.rtp_base + ((t_ns - self.t_base) * self.rate + 500_000_000) // 1_000_000_000) & 0xFFFFFFFF

    def sr(self):
        t = phone_ns()
        sec, frac = ntp_of(t)
        ts = self.rtp_ts(t)
        sr = struct.pack("!BBHIIIIII", 0x80, 200, 6, self.ssrc, sec, frac, ts, self.packets, self.octets)
        cname = b"mock@neon"
        chunk = struct.pack("!I", self.ssrc) + struct.pack("!BB", 1, len(cname)) + cname + b"\0\0"
        chunk += b"\0" * ((4 - len(chunk) % 4) % 4)
        sdes = struct.pack("!BBH", 0x81, 202, len(chunk) // 4) + chunk
        self.send_rtcp(sr + sdes)
        log({"kind": "sr", "stream": self.kind, "t_ns": t, "rtp_ts": ts, "ntp": [sec, frac]})

    def packet(self, payload, t_ns, extra):
        ts = self.rtp_ts(t_ns)
        hdr = struct.pack("!BBHII", 0x80, 96 if self.kind == "gaze" else 97, self.seq, ts, self.ssrc)
        self.send_rtp(hdr + payload)
        rec = {"kind": self.kind, "seq": self.seq, "rtp_ts": ts, "t_ns": t_ns,
               "t_q_ns": self.t_base + (((ts - self.rtp_base) & 0xFFFFFFFF) * 1_000_000_000) // self.rate}
        rec.update(extra)
        log(rec)
        self.seq = (self.seq + 1) & 0xFFFF
        self.packets += 1
        self.octets += len(payload)

    def run(self):
        try:
            self.sr()
            last_sr = time.monotonic()
            period = 1.0 / ARGS.rate
            nxt = time.monotonic()
            k = 0
            while not self.stop:
                if STATE["frozen"]:
                    time.sleep(0.05)
                    continue
                if time.monotonic() - last_sr >= ARGS.sr_interval:
                    self.sr()
                    last_sr = time.monotonic()
                t = phone_ns()
                if self.kind == "gaze":
                    if ARGS.skip_every and k % ARGS.skip_every == ARGS.skip_every - 1:
                        self.seq = (self.seq + 1) & 0xFFFF  # a lost packet
                    else:
                        b, vals = gaze_payload(self.fmt, k)
                        self.packet(b, t, {"fmt": self.fmt, "values": vals})
                        STATE["gaze_sent"] += 1
                    if ARGS.die_after and STATE["gaze_sent"] >= ARGS.die_after:
                        log({"kind": "die"})
                        os._exit(0)
                    if ARGS.freeze_after and STATE["gaze_sent"] >= ARGS.freeze_after:
                        log({"kind": "freeze"})
                        STATE["frozen"] = True
                    if ARGS.swap_after and STATE["gaze_sent"] >= ARGS.swap_after and not STATE.get("swap_after_done"):
                        # another phone at the same address: the streams stop
                        # and the status names another module
                        log({"kind": "swap", "serial": ARGS.swap_serial})
                        STATE["serial"] = ARGS.swap_serial
                        STATE["frozen"] = True
                        STATE["swap_after_done"] = True
                        threading.Timer(1.5, lambda: STATE.update(frozen=False)).start()
                else:
                    self.event_tick(k, t)
                k += 1
                nxt += period
                dt = nxt - time.monotonic()
                if dt > 0:
                    time.sleep(dt)
                else:
                    nxt = time.monotonic()
        except OSError:
            pass

    def event_tick(self, k, t):
        # every 0.5 s a cycle: fixation onset, fixation, saccade onset,
        # saccade, blink; a keepalive every 1 s
        c = k % 100
        start = t - 200_000_000
        if c == 0:
            self.packet(struct.pack("!iq", 3, start), t, {"type": 3, "start": start})
        elif c == 20:
            v = [870.0199584960938, 311.0625, 730.7664794921875, 264.4870300292969, 839.43115234375,
                 280.5098876953125, 146.83596801757812, 9.18490982055664, 272.82110595703125, 1415.25048828125]
            self.packet(struct.pack("!iqq" + "f" * 10, 1, start, t, *v), t,
                        {"type": 1, "start": start, "end": t, "values": v})
        elif c == 40:
            self.packet(struct.pack("!iq", 2, start), t, {"type": 2, "start": start})
        elif c == 50:
            v = [768.2272338867188, 685.6964721679688, 716.1095581054688, 493.5322570800781, 747.7811279296875,
                 597.7672119140625, 199.10633850097656, 12.716423988342285, 3318.313232421875, 7444.6396484375]
            self.packet(struct.pack("!iqq" + "f" * 10, 0, start, t, *v), t,
                        {"type": 0, "start": start, "end": t, "values": v})
        elif c == 70:
            self.packet(struct.pack("!iqq", 4, start, t), t, {"type": 4, "start": start, "end": t})
        elif c == 90 and k % 200 == 90:
            self.packet(struct.pack("!i", 5), t, {"type": 5})


def udp_in(sock, which, kind):
    """Datagrams the client sends to a server port."""
    while True:
        try:
            d = sock.recv(4096)
        except OSError:
            return
        log({"kind": "client_udp", "stream": kind, "port": which, "n": len(d), "pt": d[1] if len(d) > 1 else -1})


class Rtsp(socketserver.BaseRequestHandler):
    kind = "gaze"

    def handle(self):
        s = self.request
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        wlock = threading.Lock()
        peer = self.client_address[0]
        buf = b""
        stream = None
        udp = None
        session = "%08x" % random.getrandbits(32)
        tcp = False
        cports = None

        def send(b):
            with wlock:
                s.sendall(b)

        def reply(cseq, code, headers=(), body=b""):
            if ARGS.rtsp_delay_ms:
                time.sleep(ARGS.rtsp_delay_ms / 1000.0)
            msg = "RTSP/1.0 %d %s\r\nCSeq: %s\r\n" % (code, "OK" if code == 200 else "Error", cseq)
            for h in headers:
                msg += h + "\r\n"
            if body:
                msg += "Content-Length: %d\r\n" % len(body)
            msg += "\r\n"
            send(msg.encode() + body)

        last_req = time.monotonic()
        try:
            while True:
                while True:
                    while buf.startswith(b"$") and len(buf) >= 4:  # client RTCP, interleaved
                        n = struct.unpack("!H", buf[2:4])[0]
                        if len(buf) < 4 + n:
                            break
                        pkt = buf[4:4 + n]
                        log({"kind": "client_rtcp", "stream": self.kind, "via": "tcp", "chan": buf[1], "n": n,
                             "pt": pkt[1] if n > 1 else -1})
                        buf = buf[4 + n:]
                    if not buf.startswith(b"$") and b"\r\n\r\n" in buf:
                        break
                    # select, not a socket timeout: that would also cut the
                    # stream thread's sendall short
                    if not select.select([s], [], [], 0.25)[0]:
                        if stream and time.monotonic() - last_req > ARGS.session_timeout:
                            log({"kind": "rtsp_expired", "stream": self.kind})
                            return
                        continue
                    d = s.recv(4096)
                    if not d:
                        return
                    buf += d
                last_req = time.monotonic()
                head, buf = buf.split(b"\r\n\r\n", 1)
                lines = head.decode().split("\r\n")
                method, url, _ = lines[0].split(" ", 2)
                hdr = {}
                for ln in lines[1:]:
                    if ":" in ln:
                        k, v = ln.split(":", 1)
                        hdr[k.strip().lower()] = v.strip()
                n = int(hdr.get("content-length", "0"))
                while len(buf) < n:
                    buf += s.recv(4096)
                buf = buf[n:]
                cseq = hdr.get("cseq", "0")
                log({"kind": "rtsp", "stream": self.kind, "method": method, "url": url,
                     "transport": hdr.get("transport")})
                if method == "OPTIONS":
                    reply(cseq, 200, ["Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, GET_PARAMETER"])
                elif method == "DESCRIBE":
                    sdp = ("v=0\r\no=- 0 0 IN IP4 127.0.0.1\r\ns=Neon mock\r\nt=0 0\r\n"
                           "m=application 0 RTP/AVP %d\r\na=rtpmap:%d com.pupillabs.%s1/%d\r\n" %
                           ((96, 96, "gaze", ARGS.clock_rate) if self.kind == "gaze" else
                            (97, 97, "eye_events", ARGS.clock_rate)))
                    reply(cseq, 200, ["Content-Type: application/sdp"], sdp.encode())
                elif method == "SETUP" and ARGS.events_fail and self.kind == "eye_events":
                    reply(cseq, 503)
                elif method == "SETUP":
                    tr = hdr.get("transport", "")
                    if "RTP/AVP/TCP" in tr:
                        tcp = True
                        reply(cseq, 200, ["Transport: RTP/AVP/TCP;unicast;interleaved=0-1",
                                          "Session: %s;timeout=%d" % (session, ARGS.session_timeout)])
                    else:
                        cp = [f for f in tr.split(";") if f.startswith("client_port=")][0]
                        a, b = cp.split("=")[1].split("-")
                        cports = (int(a), int(b))
                        udp = (socket.socket(socket.AF_INET, socket.SOCK_DGRAM),
                               socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                        udp[0].bind(("127.0.0.1", 0))
                        udp[1].bind(("127.0.0.1", 0))
                        for u, which in ((udp[0], "rtp"), (udp[1], "rtcp")):
                            threading.Thread(target=udp_in, args=(u, which, self.kind), daemon=True).start()
                        reply(cseq, 200, ["Transport: RTP/AVP;unicast;client_port=%d-%d;server_port=%d-%d" %
                                          (cports[0], cports[1], udp[0].getsockname()[1],
                                           udp[1].getsockname()[1]),
                                          "Session: %s;timeout=%d" % (session, ARGS.session_timeout)])
                elif method == "PLAY":
                    reply(cseq, 200, ["Session: %s" % session, "Range: npt=0.000-"])
                    if tcp:
                        rtp = lambda b: send(b"$\x00" + struct.pack("!H", len(b)) + b)
                        rtcp = lambda b: send(b"$\x01" + struct.pack("!H", len(b)) + b)
                    else:
                        rtp = lambda b: udp[0].sendto(b, (peer, cports[0]))
                        rtcp = lambda b: udp[1].sendto(b, (peer, cports[1]))
                    with LOCK:
                        fmt = ARGS.gaze_format
                        if fmt == 0:
                            fmt = FORMATS[STATE["fmt_i"] % len(FORMATS)]
                            STATE["fmt_i"] += 1
                    stream = Stream(self.kind, rtp, rtcp, fmt)
                    threading.Thread(target=stream.run, daemon=True).start()
                elif method in ("GET_PARAMETER",):
                    reply(cseq, 200, ["Session: %s" % session])
                elif method == "TEARDOWN":
                    reply(cseq, 200, ["Session: %s" % session])
                    return
                else:
                    reply(cseq, 501)
        except (OSError, ValueError, IndexError):
            return
        finally:
            if stream:
                stream.stop = True
            if udp:
                udp[0].close()
                udp[1].close()


class Server(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = True


def serve(handler, port):
    srv = Server(("127.0.0.1", port), handler)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv.server_address[1]


def main():
    global LOG, ARGS
    ap = argparse.ArgumentParser()
    ap.add_argument("--http-port", type=int, default=0)
    ap.add_argument("--log", required=True)
    ap.add_argument("--rate", type=float, default=200.0, help="gaze per s")
    ap.add_argument("--clock-rate", type=int, default=90000)
    ap.add_argument("--gaze-format", type=int, default=0, help="payload bytes; 0 = a new one per session")
    ap.add_argument("--sr-interval", type=float, default=1.0)
    ap.add_argument("--phone-offset-ms", type=float, default=0.0)
    ap.add_argument("--duration", type=float, default=60.0)
    ap.add_argument("--die-after", type=int, default=0)
    ap.add_argument("--freeze-after", type=int, default=0)
    ap.add_argument("--serial", default="MOCK-MODULE-1", help="the Hardware component's module_serial")
    ap.add_argument("--swap-after", type=int, default=0, help="after N gaze packets, freeze and report --swap-serial")
    ap.add_argument("--swap-serial", default="MOCK-MODULE-2")
    ap.add_argument("--skip-every", type=int, default=0, help="drop every Nth gaze packet")
    ap.add_argument("--chunked", action="store_true")
    ap.add_argument("--unplugged", action="store_true", help="the gaze sensor is not connected")
    ap.add_argument("--rtp-base-near-wrap", action="store_true")
    ap.add_argument("--session-timeout", type=int, default=60, help="RTSP Session timeout, s; enforced")
    ap.add_argument("--events-fail", action="store_true", help="the eye-event stream's SETUP fails")
    ap.add_argument("--rtsp-delay-ms", type=float, default=0.0, help="wait this long before each RTSP reply")
    ARGS = ap.parse_args()
    STATE["serial"] = ARGS.serial
    LOG = open(ARGS.log, "w", newline="\n")

    class G(Rtsp):
        kind = "gaze"

    class E(Rtsp):
        kind = "eye_events"

    ports = {"gaze": serve(G, 0), "events": serve(E, 0), "te": serve(TimeEcho, 0)}
    Http.ports = ports
    ports["http"] = serve(Http, ARGS.http_port)
    log({"kind": "start", "ports": ports, "clock_rate": ARGS.clock_rate})
    print(json.dumps(ports), flush=True)
    time.sleep(ARGS.duration)
    os._exit(0)


if __name__ == "__main__":
    main()
