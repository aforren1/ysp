"""Port.write reads its data in place from any buffer (the export keeps a
bytearray from resizing while the driver reads it without the GIL); a view
that is not C-contiguous goes through one copy. On a pty pair: Linux only."""
import array
import os
import sys
import tracemalloc

import pytest

import ysp.serial as yser

pytestmark = pytest.mark.skipif(not sys.platform.startswith("linux"), reason="pty pair: Linux only")


@pytest.fixture
def pair():
    master, slave = os.openpty()
    port = yser.Port(os.ttyname(slave))
    yield port, master
    port.close()
    os.close(slave)
    os.close(master)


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


def test_write_views(pair):
    port, master = pair
    msg = b"trigger 42\n"
    for v in (msg, bytearray(msg), memoryview(msg), strided(msg), array.array("B", msg), list(msg)):
        assert port.write(v) == len(msg)
        assert os.read(master, 64) == msg


def test_write_reads_in_place(pair):
    port, master = pair
    data = bytearray(b"x" * 2048)
    nc = strided(bytes(data))
    assert peak(lambda: port.write(data)) < len(data) // 2
    os.read(master, 4096)
    assert peak(lambda: port.write(nc)) >= 0.9 * len(data)
    os.read(master, 4096)
