"""xxh64() and entry_hash() read their data in place from any buffer; a view
that is not C-contiguous gives the same hash through one copy."""
import array
import tracemalloc

import ysp.pack as yp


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


def test_hash_views():
    data = bytes((i * 31) & 255 for i in range(1 << 16))
    for fn in (lambda d: yp.xxh64(d, 7), yp.entry_hash):
        ref = fn(data)
        for v in (bytearray(data), memoryview(data), strided(data), array.array("B", data),
                  memoryview(data).cast("B", (256, 256))):
            assert fn(v) == ref
    ba, nc = bytearray(data), strided(data)
    assert peak(lambda: yp.xxh64(ba)) < len(data) // 4
    assert peak(lambda: yp.xxh64(nc)) >= 0.9 * len(data)
