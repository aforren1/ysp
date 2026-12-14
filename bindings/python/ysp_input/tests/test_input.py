"""ysp.input: the shared enum classes of ysp/input.h."""
import enum
import os
import re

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
