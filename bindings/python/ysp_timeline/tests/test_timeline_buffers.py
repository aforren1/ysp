"""set_track(samples=) reads a float32 buffer in place into the one copy the
Timeline keeps (the header holds a pointer to it); a view that is not
C-contiguous gives the same track."""
import array
import tracemalloc

import ysp.timeline as ytl

P = 16666667            # a 60 Hz period, ns
T0 = 10_000_000_000     # the first frame's onset, ns
TRIAL = 1


def peak(fn):
    """The largest Python allocation while fn runs, in bytes."""
    tracemalloc.start()
    try:
        tracemalloc.reset_peak()
        base = tracemalloc.get_traced_memory()[0]
        fn()
        return tracemalloc.get_traced_memory()[1] - base
    finally:
        tracemalloc.stop()


def strided(a):
    """A view of a's items, every other one of a larger array: not contiguous."""
    big = array.array(a.typecode, [0] * (2 * len(a)))
    big[::2] = a
    return memoryview(big)[::2]


def values(samples):
    tl = ytl.Timeline(["path"])
    tl.set_track("path", TRIAL, samples=samples, rate=120, interp=ytl.Interp.LINEAR)
    tl.anchor(TRIAL, T0 / 1e9)
    out = []
    for i in range(0, 61, 3):
        tl.evaluate((T0 + i * P) / 1e9, P / 1e9, i)
        out.append(tl.value("path"))
    return out


def test_sample_views():
    xs = array.array("f", [float(i * i % 37) for i in range(121)])
    ref = values(xs)
    for v in (memoryview(xs), strided(xs), memoryview(xs).cast("B").cast("f"), list(xs)):
        assert values(v) == ref


def test_samples_copied_once():
    xs = array.array("f", [0.5] * 100000)
    nc = strided(xs)
    n = 4 * len(xs)
    for v in (xs, nc):   # the kept copy only, for a view too (no bytes in between)
        tl = ytl.Timeline(["path"])
        assert peak(lambda: tl.set_track("path", TRIAL, samples=v, rate=120)) < 1.5 * n
