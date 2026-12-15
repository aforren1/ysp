"""Decoder.decode and decode() read a capture in place from any buffer; a
view that is not C-contiguous gives the same result through one copy, and a
sequence of ints still goes in as bytes."""
import array
import tracemalloc

import ysp.box as box

F = box.Family
DATA = (b"S 100\n"
        b"E 18446744073709551615 4 1\n"
        b"A 300 2 -1.5\n"
        b"Q 9 400\r\n"
        b"# comment\n")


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


def test_decode_views():
    ref = box.decode(F.LINE, DATA)
    for v in (bytearray(DATA), memoryview(DATA), strided(DATA), array.array("B", DATA), list(DATA)):
        assert box.decode(F.LINE, v) == ref


def test_decode_reads_in_place():
    data = b"# comment line that the decoder skips\n" * 4000
    nc = strided(data)
    assert peak(lambda: box.decode(F.LINE, bytearray(data))) < len(data) * 1.5   # the bytearray itself, no copy
    assert peak(lambda: box.decode(F.LINE, nc)) >= 0.9 * len(data)
