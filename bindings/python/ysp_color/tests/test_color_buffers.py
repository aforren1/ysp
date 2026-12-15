"""The buffers ysp.color reads (convert_n's values, Calibration.load and
Lum.load's bytes): read in place when C-contiguous, a view that is not gives
the same result through one copy."""
import array

import pytest

import ysp.color as ycol

from test_color import cal, cx  # noqa: F401  (the fixtures)


def strided(a):
    """A view of a's items, every other one of a larger array: not contiguous."""
    big = array.array(a.typecode, [0] * (2 * len(a)))
    big[::2] = a
    return memoryview(big)[::2]


def test_convert_n_views(cx):
    vals = array.array("d", [(i % 97) / 97.0 for i in range(3 * 3000)])
    ref, ref_flags = cx.convert_n(vals, ycol.Space.RGB, ycol.Space.OKLCH)
    for v in (memoryview(vals), strided(vals), memoryview(vals).cast("B").cast("d")):
        out, flags = cx.convert_n(v, ycol.Space.RGB, ycol.Space.OKLCH)
        assert out.tobytes() == ref.tobytes() and flags == ref_flags
    # (the in-place read does not show in tracemalloc's peak here: the result
    # is as large as the values, and the copy of a view is freed before it)


def test_load_takes_any_bytes(cal):
    data = cal.save()
    for b in (bytearray(data), memoryview(data), strided(array.array("B", data))):
        assert ycol.Calibration.load(b).save() == data
    lum = ycol.Lum(participant="P01", method=ycol.LumMethod.HFP, freq_hz=15, fit_s=False)
    lum.add([0.6, 0.5, 0.4], [0.4, 0.5, 0.6], bg=(0.5, 0.5, 0.5), sd=0.01, n=5)
    ld = lum.save()
    assert ycol.Lum.load(strided(array.array("B", ld))).save() == ld
    with pytest.raises(TypeError):
        ycol.Calibration.load("not bytes")
