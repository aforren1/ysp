"""ysp.input: the shared enum classes of ysp/input.h."""
import enum
import os
import re

import pytest

import ysp.input as yin


def test_version_matches_pyproject():
    here = os.path.dirname(os.path.abspath(__file__))
    path = os.path.join(here, "..", "pyproject.toml")
    if not os.path.exists(path):
        return  # an installed wheel tested outside the checkout
    with open(path, encoding="utf-8") as f:
        want = re.search(r'^version\s*=\s*"([^"]+)"', f.read(), re.M).group(1)
    assert yin.__version__ == want


def test_classes():
    assert issubclass(yin.Kind, enum.IntEnum)
    assert issubclass(yin.EventType, enum.IntEnum)
    assert issubclass(yin.EventFlag, enum.IntFlag)
    assert issubclass(yin.Tier, enum.IntEnum)
    for c in (yin.Kind, yin.EventType, yin.EventFlag, yin.Tier):
        assert c.__module__ == "ysp.input"
        assert c.__doc__


def test_values_are_the_header_s():
    # ysp/input.h's numbers: an event's fields are plain ints that compare
    # equal to these members
    assert [(m.name, int(m)) for m in yin.Kind] == [
        ("KEYBOARD", 0), ("MOUSE", 1), ("TOUCH", 2), ("PEN", 3), ("GAMEPAD", 4), ("BOX", 5), ("EYE", 6),
        ("SYNC", 7), ("USER", 8)]
    assert [(m.name, int(m)) for m in yin.EventType] == [
        ("NONE", 0), ("PRESS", 1), ("RELEASE", 2), ("SAMPLE", 3), ("PROXIMITY", 4)]
    assert [(m.name, int(m)) for m in yin.EventFlag] == [
        ("REPEAT", 1), ("SYNTHETIC", 2), ("ERASER", 4), ("UNLISTED", 8), ("DEVTICKS", 16)]
    assert [(m.name, int(m)) for m in yin.Tier] == [("UNKNOWN", 0), ("T1", 1), ("T2", 2), ("T3", 3), ("SIM", 4)]
    assert yin.Kind.BOX == 5 and yin.EventFlag(17) == yin.EventFlag.REPEAT | yin.EventFlag.DEVTICKS


def test_no_flat_constants():
    public = sorted(n for n in vars(yin) if not n.startswith("_"))
    assert public == ["EventFlag", "EventType", "Kind", "Tier"]


def test_user_range():
    # ysp/input.h gives 8 to 15 to the caller: USER and USER+1 to USER+7,
    # made on demand and kept, so a value and user(n) are one object
    K = yin.Kind
    assert K.user(0) is K.USER
    for n in range(8):
        k = K.user(n)
        assert type(k) is K and isinstance(k, K) and k == 8 + n and k is K(8 + n)
        assert k.name == ("USER" if n == 0 else "USER+%d" % n)
    assert repr(K.user(4)) == "<Kind.USER+4: 12>" and K(12) is K.user(4)
    assert [m.name for m in K][-1] == "USER" and len(K) == 9   # the range is not iterated
    for bad in (-1, 8):
        with pytest.raises(ValueError, match=r"ysp\.input\.Kind\.user: n is 0 to 7"):
            K.user(bad)
    for bad in (True, 4.0, "4", K.BOX):
        with pytest.raises(TypeError, match=r"n is an int"):
            K.user(bad)
    for v in (16, 255, -1):
        with pytest.raises(ValueError):
            K(v)
    import copy
    import pickle
    assert pickle.loads(pickle.dumps(K.user(5))) is K.user(5) and copy.deepcopy(K.user(5)) is K.user(5)
    assert K.user.__doc__
