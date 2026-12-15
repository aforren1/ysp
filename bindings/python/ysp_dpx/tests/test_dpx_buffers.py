"""The buffers ysp.dpx reads (the encoders' and decoders' inputs, a CLUT):
read in place when C-contiguous and aligned, a view that is not gives the same
result through one copy, and an out= that holds the input is still right."""
import array
import tracemalloc

import ysp.dpx as dpx

from test_dpx import dev, lcg, py_c48, py_m16, sim  # noqa: F401  (fixtures and references)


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


def test_encoder_views():
    v = lcg(3 * 640)
    ov = array.array("B", [k % 256 for k in range(len(v))])
    assert bytes(dpx.m16_encode(strided(v))) == py_m16(v)
    assert bytes(dpx.m16_encode(strided(v), strided(ov))) == py_m16(v, ov)
    assert bytes(dpx.c48_encode(strided(v))) == py_c48(v)
    rgb = dpx.m16_encode(v, ov)
    vals, ovl = dpx.m16_decode(strided(array.array("B", bytes(rgb))))
    assert list(vals) == list(v) and bytes(ovl) == bytes(ov)
    back = dpx.c48_decode(strided(array.array("B", py_c48(v))))
    assert list(back.cast("B").cast("H")) == list(v)


def test_out_that_holds_the_input():
    # the input is read in place: an out= over the same memory must not
    # change it under the encoder
    v = lcg(1000)
    out = bytearray(3 * len(v))
    out[:2 * len(v)] = v.tobytes()
    assert bytes(dpx.m16_encode(memoryview(out)[:2 * len(v)].cast("H"), out=out)) == py_m16(v)
    v = lcg(3 * 300)
    out = bytearray(v.tobytes())
    assert bytes(dpx.c48_encode(memoryview(out).cast("H"), out=out)) == py_c48(v)


def test_encoders_read_in_place():
    v = lcg(3 * 4096)
    out, nc = bytearray(3 * len(v)), strided(v)
    n = 2 * len(v)
    assert peak(lambda: dpx.m16_encode(v, out=out)) < n // 4
    assert peak(lambda: dpx.m16_encode(nc, out=out)) >= 0.9 * n


def test_clut_view(dev, sim):
    clut = array.array("H", [(k * 257 + c) & 0xFFFF for k in range(256) for c in range(3)])
    dev.vid_clut(strided(clut))
    assert sim.clut() == list(clut)
