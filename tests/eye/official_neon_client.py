"""The official Neon client (pupil-labs-realtime-api, async API) against a
Neon endpoint: status, gaze and eye events over RTSP (UDP, the client's
only mode for "rtsp://" URLs), Time Echo, an event with a timestamp, a
recording start and stop. One JSON line per decoded item.

Run (repository root):
    uv run --no-project --python 3.12 --with pupil-labs-realtime-api python tests/eye/official_neon_client.py HOST PORT N
"""
import asyncio
import importlib.metadata
import json
import sys

from pupil_labs.realtime_api import Device, receive_eye_events_data, receive_gaze_data
from pupil_labs.realtime_api.time_echo import TimeOffsetEstimator


def out(obj):
    sys.stdout.write(json.dumps(obj) + "\n")


async def main(host, port, n):
    out({"kind": "client", "version": importlib.metadata.version("pupil-labs-realtime-api")})
    async with Device(host, port) as dev:
        st = await dev.get_status()
        out({"kind": "status", "device_id": st.phone.device_id, "time_echo_port": st.phone.time_echo_port,
             "module_serial": st.hardware.module_serial})
        gaze = st.direct_gaze_sensor()
        events = st.direct_eye_events_sensor()
        got = 0
        async for g in receive_gaze_data(gaze.url):
            d = g._asdict()
            d["kind"] = "gaze"
            d["type"] = type(g).__name__
            d["timestamp_unix_ns"] = g.timestamp_unix_ns
            for k, v in list(d.items()):
                if isinstance(v, tuple):
                    d[k] = list(v)
            out(d)
            got += 1
            if got >= n:
                break
        got = 0
        async for e in receive_eye_events_data(events.url):
            d = e._asdict()
            d["kind"] = "eye_event"
            d["type"] = type(e).__name__
            out(d)
            got += 1
            if got >= 6:
                break
        est = await TimeOffsetEstimator(host, st.phone.time_echo_port).estimate(number_of_measurements=10)
        out({"kind": "time_echo", "offset_ms_mean": est.time_offset_ms.mean,
             "rtt_ms_mean": est.roundtrip_duration_ms.mean})
        rid = await dev.recording_start()
        out({"kind": "recording_start", "id": rid})
        ev = await dev.send_event("official", event_timestamp_unix_ns=1_700_000_000_123_456_789)
        out({"kind": "event", "name": ev.name, "timestamp": ev.timestamp, "recording_id": ev.recording_id})
        await dev.recording_stop_and_save()
        out({"kind": "recording_stop"})


if __name__ == "__main__":
    asyncio.run(main(sys.argv[1], int(sys.argv[2]), int(sys.argv[3])))
