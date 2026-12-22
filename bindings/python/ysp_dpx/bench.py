"""ysp.dpx: the binding's own costs (docs/dpx.md, "The bindings' costs"): the
M16 and C48 encoders on a 1920x1080 frame against NumPy and against a list,
and the per-call costs of now(), an empty poll() and pulse() on the simulated
system (round trips of 0 s). Run it alone on a quiet machine:

    python bench.py            # NumPy rows when NumPy is installed
"""
import array
import sys
import time

import ysp.dpx as dpx

try:
    import numpy as np
except ImportError:   # the package does not need it
    np = None

W, H = 1920, 1080


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(p / 100 * len(v)))]


def show(name, v, unit=1e3, label="ms"):
    print("%-40s n %5d  p50 %8.3f  p95 %8.3f  max %8.3f %s"
          % (name, len(v), pct(v, 50) * unit, pct(v, 95) * unit, max(v) * unit, label))


def timed(fn, n):
    out = []
    for _ in range(n):
        a = time.perf_counter()
        fn()
        out.append(time.perf_counter() - a)
    return out


print(sys.version.split()[0], sys.platform, "numpy", np.__version__ if np else "absent")

# one frame of M16 values and one of C48 colors (half width in, full width out)
x = 12345
vals = array.array("H", bytes(2 * W * H))
for i in range(0, W * H, 97):
    x = (x * 1103515245 + 12345) & 0x7FFFFFFF
    vals[i] = x >> 15 & 0xFFFF
rgb16 = array.array("H", bytes(2 * 3 * (W // 2) * H))
out_m16 = bytearray(3 * W * H)
out_c48 = bytearray(3 * W * H)
N = 60

show("m16_encode 1920x1080 (array, new)", timed(lambda: dpx.m16_encode(vals), N))
show("m16_encode 1920x1080 (array, out=)", timed(lambda: dpx.m16_encode(vals, out=out_m16), N))
show("c48_encode 960x1080 -> 1920x1080 (new)", timed(lambda: dpx.c48_encode(rgb16), N))
show("c48_encode 960x1080 -> 1920x1080 (out=)", timed(lambda: dpx.c48_encode(rgb16, out=out_c48), N))
fl = array.array("f", [v / 65535 for v in vals[:W * H]])
show("m16_encode 1920x1080 (float32)", timed(lambda: dpx.m16_encode(fl, out=out_m16), N))
lst = vals.tolist()
show("list -> array.array('H') (the list path)", timed(lambda: array.array("H", lst), 10))

if np is not None:
    img = np.frombuffer(vals, dtype=np.uint16).reshape(H, W)
    rgb = np.frombuffer(rgb16, dtype=np.uint16).reshape(H, W // 2, 3)
    show("m16_encode (ndarray, out=)", timed(lambda: dpx.m16_encode(img, out=out_m16), N))
    o = np.empty((H, W, 3), np.uint8)

    def np_m16():
        o[..., 0] = img >> 8
        o[..., 1] = img & 0xFF
        o[..., 2] = 0

    show("NumPy M16 expression (into a buffer)", timed(np_m16, N))
    o2 = np.empty((H, W, 3), np.uint8)

    def np_c48():
        o2[:, 0::2] = rgb >> 8
        o2[:, 1::2] = rgb & 0xFF

    show("NumPy C48 expression (into a buffer)", timed(np_c48, N))
    a = np.asarray(dpx.m16_encode(img))
    b = np.empty_like(a)
    b[..., 0] = img >> 8
    b[..., 1] = img & 0xFF
    b[..., 2] = 0
    assert np.array_equal(a, b)

# per call
sim = dpx.Sim()
with dpx.Dpx("bench", lib=sim) as d:
    time.sleep(0.05)
    show("now()", timed(dpx.now, 20000), 1e6, "us")
    show("poll() empty", timed(d.poll, 20000), 1e6, "us")
    show("pulse() on the sim (0 s round trip)", timed(lambda: d.pulse(1, 0.0001), 2000), 1e6, "us")
    show("set() on the sim", timed(lambda: d.set(1), 2000), 1e6, "us")
    show("stats()", timed(d.stats, 2000), 1e6, "us")
    show("subframes('QUAD12X')", timed(lambda: dpx.subframes(dpx.Seq.QUAD12X, W, H, period_ns=8333333), 2000), 1e6, "us")
