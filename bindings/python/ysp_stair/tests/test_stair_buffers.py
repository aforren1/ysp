"""Staircase.load reads its snapshot in place from any buffer; a view that is
not C-contiguous gives the same result through one copy."""
import array

import ysp.stair as yst

DESC = dict(start=0.5, n_down=3, step_type=yst.StepType.LOG, steps=[0.3, 0.15],
            min=0.01, max=1.0, stop_reversals=8)


def strided(a):
    """A view of a's items, every other one of a larger array: not contiguous."""
    big = array.array(a.typecode, [0] * (2 * len(a)))
    big[::2] = a
    return memoryview(big)[::2]


def test_load_takes_any_bytes():
    s = yst.Staircase(**DESC)
    for r in (1, 1, 1, 0, 1, 1, 1):
        s.update(s.next(), r)
    snap = s.save()
    for b in (bytearray(snap), memoryview(snap), strided(array.array("B", snap)), list(snap)):
        assert yst.Staircase.load(b, **DESC).save() == snap
