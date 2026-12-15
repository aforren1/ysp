"""The samples ysp.audio reads (Audio.buffer, Stream.write): a C-contiguous
float32 buffer is read in place, any other view gives the same samples
through one copy."""
import array
import tracemalloc

import pytest

import ysp.audio as yau


@pytest.fixture
def au():
    a = yau.Audio(backend=yau.Backend.NULL)
    yield a
    a.close()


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


def test_buffer_views(au):
    x = array.array("f", [((i * 37) % 200 - 100) / 128.0 for i in range(24000)])
    ref = au.buffer(x).samples().tobytes()
    for v in (memoryview(x), strided(x), memoryview(x).cast("B").cast("f"), strided(array.array("d", x))):
        assert au.buffer(v).samples().tobytes() == ref
    # float32 in place: the device's copy is the only one, and it is not a
    # Python allocation; a view costs the copy into C order
    nc = strided(x)
    n = 4 * len(x)
    assert peak(lambda: au.buffer(x)) < n // 4
    assert peak(lambda: au.buffer(nc)) >= 0.9 * n


def test_stream_write_views(au):
    x = array.array("f", [i / 4096.0 for i in range(4096)])
    nc = strided(x)
    st = au.stream(1, ring=0.5)
    assert st.write(nc) == len(x)
    st2 = au.stream(1, ring=0.5)
    assert peak(lambda: st2.write(x)) < len(x)          # in place: no copy of 16 KB
    with pytest.raises(TypeError):
        st.write(b"abcd")
