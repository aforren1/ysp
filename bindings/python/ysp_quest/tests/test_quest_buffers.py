"""The buffers ysp.quest reads (grids, stimuli, Quest.load's snapshot): a
buffer's values are read in place, a view that is not C-contiguous gives the
same result through one copy."""
import array

import ysp.quest as yqst

STIM = [(-3.0, 0.0, 31)]
SLOPES = [0.5 + 5.5 * i / 14.0 for i in range(15)]


def strided(a):
    """A view of a's items, every other one of a larger array: not contiguous."""
    big = array.array(a.typecode, [0] * (2 * len(a)))
    big[::2] = a
    return memoryview(big)[::2]


def run(q):
    for i in range(8):
        x = q.next()
        q.update(x, i % 2)
    return q.save()


def test_grid_views_give_the_same_session():
    thr = array.array("d", [-3.0 + 3.0 * i / 40.0 for i in range(41)])
    ref = run(yqst.Quest(STIM, [list(thr), SLOPES, 0.5, 0.02], stop_trials=100))
    for v in (thr, memoryview(thr), strided(thr)):
        assert run(yqst.Quest(STIM, [v, SLOPES, 0.5, 0.02], stop_trials=100)) == ref


def test_load_takes_any_bytes():
    params = [[-3.0 + 3.0 * i / 40.0 for i in range(41)], SLOPES, 0.5, 0.02]
    q = yqst.Quest(STIM, params, stop_trials=100)
    snap = run(q)
    for b in (bytearray(snap), memoryview(snap), strided(array.array("B", snap))):
        assert yqst.Quest.load(b, STIM, params, stop_trials=100).save() == snap
