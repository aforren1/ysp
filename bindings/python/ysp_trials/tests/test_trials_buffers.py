"""The bytes ysp.trials reads (Table's CSV, Table.from_bytes, a trial's
record, Trials.load, restore's records): read in place from any buffer; a
view that is not C-contiguous gives the same result through one copy."""
import array
import struct
import tracemalloc

import ysp.trials as ytr

from test_trials import COND_CSV, _drive, _session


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


def strided(b):
    """A view of b's bytes, every other one of a larger buffer: not contiguous."""
    big = bytearray(2 * len(b))
    big[::2] = b
    return memoryview(big)[::2]


def test_table_views():
    ref = ytr.Table(COND_CSV)
    raw = COND_CSV.encode()
    for v in (raw, bytearray(raw), memoryview(raw), strided(raw)):
        assert ytr.Table(v).hash == ref.hash
    b = ref.to_bytes()
    for v in (bytearray(b), memoryview(b), strided(b), array.array("B", b)):
        assert ytr.Table.from_bytes(v).hash == ref.hash
    # in place: the Table's own aligned block is the only copy
    big = ytr.Table("n\n" + "".join("%d\n" % i for i in range(30000))).to_bytes()
    ba, nc = bytearray(big), strided(big)
    assert peak(lambda: ytr.Table.from_bytes(nc)) - peak(lambda: ytr.Table.from_bytes(ba)) >= 0.9 * len(big)


def test_records_and_snapshots_views():
    ref = _session(77)
    _drive(ref, 40)
    a = _session(77)
    for k in range(40):
        ti = a.next()
        if ti is None:
            break
        if k % 7 == 3 and not (ti.practice or ti.warmup):
            a.requeue()
        else:
            a.update(k % 2, strided(struct.pack("<i", k)))
    assert a.save() == ref.save()
    snap = ref.save()
    desc = dict(factors=[("side", 2), ("size", 3)], reps=6, order=ytr.Order.CONSTRAINED,
                constraints=[ytr.max_run("side", ytr.ANY_LEVEL, 2)], block_size=12,
                n_practice=2, n_warmup=1, requeue_gap=3, rng=ref.rng_state, record_size=4)
    for v in (bytearray(snap), strided(snap)):
        assert ytr.Trials.load(v, **desc).save() == snap
    h = ref.history()
    recs = b"".join(ref.record(i) for i in range(ref.n_run))
    t = _session(77)
    t.restore([x.outcome for x in h], strided(recs))
    assert t.save() == ref.save()
