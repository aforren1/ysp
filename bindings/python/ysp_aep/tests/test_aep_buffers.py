"""The buffers ysp.aep reads (predict_p_many's and predict_f_many's points,
GP.load's snapshot): a C-contiguous float64 buffer is read in place, any
other view gives the same result through one copy."""
import array
import random
import tracemalloc

import ysp.aep as yaep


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


def fitted():
    u = random.Random(3)
    g = yaep.GP(lo=[0.0, 0.0], hi=[1.0, 1.0], intensity_dim=1, acq=yaep.Acq.EAVC, target_p=0.75,
                grid=[9, 17], n_init=6, fit=True, fit_every=10, stop_trials=40)
    for _ in range(12):
        _, x = g.next()
        g.update(x, 1 if u.random() < 0.5 + 0.4 * x[1] else 0)
    return g


def test_predict_many_views():
    g = fitted()
    xs = array.array("d", [((i * 7) % 101) / 100.0 for i in range(2 * 5000)])
    ref = g.predict_p_many(xs).tobytes()
    mu, sd = g.predict_f_many(xs)
    for v in (memoryview(xs), memoryview(xs).cast("B").cast("d", (5000, 2)), strided(xs)):
        assert g.predict_p_many(v).tobytes() == ref
        m2, s2 = g.predict_f_many(v)
        assert (m2.tobytes(), s2.tobytes()) == (mu.tobytes(), sd.tobytes())
    # in place: the result (8 bytes a point) is the only allocation the size
    # of the input; a view costs one copy of the 16 bytes a point
    nc = strided(xs)
    n = xs.itemsize * len(xs)
    assert peak(lambda: g.predict_p_many(nc)) - peak(lambda: g.predict_p_many(xs)) >= 0.9 * n


def test_load_takes_any_bytes():
    g = fitted()
    snap = g.save()
    desc = dict(lo=[0.0, 0.0], hi=[1.0, 1.0], intensity_dim=1, acq=yaep.Acq.EAVC, target_p=0.75,
                grid=[9, 17], n_init=6, fit=True, fit_every=10, stop_trials=40)
    for b in (bytearray(snap), memoryview(snap), strided(array.array("B", snap))):
        assert yaep.GP.load(b, **desc).save() == snap
