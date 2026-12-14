# ysp-input

The enum classes of `ysp/input.h` that the ysp bindings share: an input
event's kind, type and flags, and a timing tier.

```python
import ysp.input as yin
import ysp.box as box

d = box.Decoder(box.Family.LINE, kind=yin.Kind.SYNC)
for e in d.decode(capture).events:
    if e.type == yin.EventType.PRESS and e.flags & yin.EventFlag.DEVTICKS:
        ...
```

## Reference

| Class | Kind | Members |
|---|---|---|
| `Kind` | `IntEnum` | `KEYBOARD`, `MOUSE`, `TOUCH`, `PEN`, `GAMEPAD`, `BOX`, `EYE`, `SYNC`, `USER` |
| `EventType` | `IntEnum` | `NONE`, `PRESS`, `RELEASE`, `SAMPLE`, `PROXIMITY` |
| `EventFlag` | `IntFlag` | `REPEAT`, `SYNTHETIC`, `ERASER`, `UNLISTED`, `DEVTICKS` |
| `Tier` | `IntEnum` | `UNKNOWN`, `T1`, `T2`, `T3`, `SIM` |

The values are the header's (`YIN_KIND_BOX` is 5). An event's fields
(`Event.kind`, `type`, `flags`, `stamp`) are plain ints in every binding;
an `IntEnum` member is equal to its int, so `e.kind == yin.Kind.BOX` holds.
A scalar result (a source's `kind` and `tier`, `Device.kind`) is the
member, and an argument (`Decoder(kind=)`, `Device(kind=)`) takes the
member only.

`ysp/input.h` gives the kinds 8 to 15 to the caller. `Kind.user(n)` gives
the member for kind `USER + n`, with `n` from 0 to 7:

```python
import ysp.input as yin

k = yin.Kind.user(4)            # <Kind.USER+4: 12>
assert k is yin.Kind(12)        # one object for each value
assert yin.Kind.user(0) is yin.Kind.USER
```

The members for 9 to 15 are named `USER+1` to `USER+7`. Python makes each
one when it is first used. They are not in `list(Kind)`. An argument that
takes a `Kind` takes them (`Device(kind=yin.Kind.user(4))`), and a result
of kind 12 is `Kind.user(4)`. `Kind.user(8)` raises `ValueError`, and a
bare int is refused as for the other members. In MEX the name is
`'user+4'`. See docs/bindings.md, "Caller-reserved ranges".

## Why a distribution of its own

`ysp.box`, `ysp.device`, `ysp.rigfile`, `ysp.dpx` and `ysp.eye` give these
sets. If each module made its own class, a `ysp.box.Kind.BOX` would fail
`isinstance` in `ysp.device`, and a type checker would see two classes for
one set. So this module owns the classes and the others import them; their
wheels depend on `ysp-input`. See docs/bindings.md, "Shared sets".

## Build

```sh
uv pip install ./bindings/python/ysp_input
uv run --no-project python -m pytest bindings/python/ysp_input/tests -q
```

`setup.py` takes `include/ysp/input.h` and `bindings/share/` from the
repository. For an sdist, stage them first (see `MANIFEST.in`).

## License

Public domain (unlicense) or MIT-0, as the headers.
