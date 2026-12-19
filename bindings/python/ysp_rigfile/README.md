# ysp.rigfile Python binding

A CPython extension that wraps [ysp/rigfile.h](../../../include/ysp/rigfile.h):
the rig profile ("ysp-rig 1"), the file on a rig that says which device
plays each role, what the rig's loopbacks measured, the viewing
geometry, and the adapter of each signal role. It uses the Limited API
(one abi3 wheel per platform for CPython 3.11+). The distribution is
`ysp-rigfile`, the module `ysp.rigfile`. Its version is the header's, with
a fourth number for a binding change on the same header (0.7.0.1).

It needs `ysp-input` and `ysp-box`: a box role's family is a
`ysp.box.Family` member, and a source's kind and tier are `ysp.input`
members. The device layers are separate distributions: `ysp-device`
([README](../ysp_device/README.md)), `ysp-eye`
([README](../ysp_eye/README.md)) and `ysp-dpx`
([README](../ysp_dpx/README.md)). `Profile.desc(role)` gives the keyword
arguments of the class that opens the role, and you give them to that
class with no conversion:

```python
import ysp.rigfile as yrig
import ysp.device as yd

prof = yrig.load()                         # %APPDATA%\ysp\rig\profile.json, ~/.config/ysp/rig/profile.json
for note in prof.notes:                    # a loopback file that is missing, changed or differs
    print("rig profile:", note)
print("profile", prof.hash)                # into the data file's header
dev = yd.Device(**prof.desc("resp"))
print(prof.source(dev))                    # Tier.T1 only when the role's bounds file checked
print(prof.ppd)                            # pixels per degree, 0 without a view
```

An eye tracker role and a VPixx role open the same way:

```python
import ysp.eye as ye
import ysp.dpx as ydpx

eye = ye.Tracker(**prof.desc("gaze"))      # backend, address, port, role, clock, ...
io = ydpx.Dpx(**prof.desc("io"))           # role, key, debounce, the DIN wiring
opts = prof.role("io")["dpx"]
io.pixel_mode(opts["pixel_mode"])          # a ysp.dpx.PixelMode member
io.orient(rear=opts["rear"], ceiling=opts["ceiling"])
```

The module imports `ysp.eye` or `ysp.dpx` only when it reads an eye or dpx
role. Without that distribution, `role()` (and `desc()` for an eye role)
raises `ImportError` that names it.

## Enums

Each set is one `enum.IntEnum` class, and each argument takes a member of
that class only: a string, a bare int or a member of another class raises
`TypeError` (docs/bindings.md, "One way: enums"). This module's classes:

| Class | Members |
|---|---|
| `Family` | `LSL`, `EYELINK`, `PUPIL_NEON`, `PUPIL_CORE`, `DPX`, `MOUSE`, `WEBCAM` (0.8.0.0): the families other headers open. A box device's family is `ysp.box.Family` |
| `Check` | `NONE`, `OK`, `MISSING`, `CHANGED`, `DIFFERS`, `NOT_RUN`: what the load's check found for a loopback file |
| `ErrorCode` | `OK`, `ARG`, `IO`, `FOLDER`, `JSON`, `FORMAT`, `MISSING`, `FULL`: `Error.args[1]` |
| `Units` | `DISPLAY_PX`, `DISPLAY_CM`, `DISPLAY_DEG`, `WORKSPACE_CM`, `DEVICE` |
| `SignalDevice` | `ANY`, `CLICK` |
| `Adapter` | `RAW_MOUSE`, `EYE` (0.12.0.0) |
| `Eye` | `LEFT`, `RIGHT`, `BOTH` (0.12.0.0): the eye an eye signal takes; `BOTH` is the mean of the two |

The values that another module takes are that module's members:
`ysp.box.Family`, `ysp.input.Kind` and `Tier`, `ysp.eye.Backend` and
`Clock`, `ysp.dpx.Model` and `PixelMode`. This module does not re-export
them. `set_option()` takes the file's JSON value (`"sdk"`, `"gb"`), as the
file holds it.

## Build and install

```sh
pip install .                              # from this directory
```

A build outside the repository (an sdist, cibuildwheel) needs copies of
`rigfile.h`, `device.h`, `json.h`, `rt.h`, `input.h`, `box.h`, `serial.h`,
`eye.h` and `dpx.h` in `include/ysp/`, and of the enum tables of
`bindings/share/` in `include/share/`, next to `setup.py` (see
`MANIFEST.in`). The wheel carries the type stub `ysp-stubs/rigfile.pyi`
(docs/bindings.md, "Type stubs").

## Reference

| Name | What it is |
|---|---|
| `load(name=None)` | The user's profile (`profile.json`, or `<name>.json` for a second rig) with every loopback file checked. Raises `Missing` when there is none, `Folder` when the rig folder is refused (another user can write it), `Error` for a bad file (the message names the field, line and column) |
| `load_file(path)`, `parse(text, dir=None)` | A profile from a path (its `loopback/` beside it) or from text (`dir` for the checks; none run without it) |
| `dir()`, `path(name=None)` | The user's rig folder, and a profile's path in it |
| `Profile(rig='rig')` | An empty profile |
| `.rig`, `.written`, `.dir`, `.notes`, `.roles` | The file's fields; `notes` lists what the checks found |
| `.role(name)` | A dict: `name`, `family` (a `ysp.box.Family` or a `Family`), `key`, `baud`, `latched`, `ftdi_latency` and `pulse` (seconds or `None`), `buttons`, `latency` and `bounds` (seconds, with `check`, a `Check`), `eye` (`host`, `port`, `serial` (`""` for any unit), `clock` (a `ysp.eye.Clock`), `max_width` in seconds or `None`, `tcp`; 0.8.0.0: `camera` (the webcam's SDL name, `""` for the first), `camera_size` `(w, h)` or `None`, `threads` and `workers` (`None`: ysp.eye's default), `cpus` (a list); 0.9.0.0: `edf` (`False`: the program opens no data file on the EyeLink Host PC, `"edf": false` in the profile; `True` on every other role); 0.11.0.0: `commands` and `restore` (lists of `str`, `[]` when the profile states none); `None` off `EYELINK`, `PUPIL_NEON`, `PUPIL_CORE`, `MOUSE` and `WEBCAM`) and `dpx` (`model` (a `ysp.dpx.Model`, `None` for any), `din` `{box, sync, active_low}` or `None`, `debounce`, `pixel_mode` (a `ysp.dpx.PixelMode`), `rear`, `ceiling`; `None` off `DPX`) |
| `.desc(role)` | The keyword arguments of the class that opens the role. A box device: `ysp.device.Device`'s `role`, `family`, `key`, `baud`, `latched`, and `pulse` when the rig fixes it. An eye tracker: `ysp.eye.Tracker`'s `backend`, `port`, `role`, `clock`, `neon_tcp`, and `address`, `serial`, `max_width`, and 0.11.0.0's `commands` and 0.11.1.0's `eyelink_restore` (lists; `ysp.eye.Tracker` takes them from ysp-eye 0.8.0) when the rig names them (a mouse role has no address; its knobs are the caller's, `ppd` from `.ppd`). A VPixx device: `ysp.dpx.Dpx`'s `role`, `key`, `debounce`, and `box_bits`, `sync_bits`, `active_low` when the rig names its DIN wiring; the role's `pulse`, `pixel_mode`, `rear` and `ceiling` are for calls after the open. A `webcam` role (0.8.0.1) adds `cam`, a dict of what the rig names: `max_w` and `max_h` from `camera_size`, `threads`, `workers`, `cpus`, and `ppd` from the view; add `model_dir` before `ysp.eye.Tracker(**d)`. Raises for an `lsl` role (give its key to ysp/net.h) |
| `.source(role)`, `.source(device)` | The tier rule: `kind` and `tier` (`ysp.input.Kind`, `ysp.input.Tier`), `partial`, `device`, and the role's bounds (`lo`, `hi`). `Tier.T1` only when the bounds file checked and the family maps a device clock |
| `.display`, `.view`, `.ppd` | The display's onset offset and its photodiode run; the viewing geometry; pixels per degree at the center |
| `.audio`, `.monitor` | (0.13.0.0) The sound device the program plays to, `{"device": ...}`, and the display it opens, `{"name": ..., "bounds": (x, y, w, h)}` (either may be `None`); `None` when the profile does not say |
| `.signals` | A dict per signal role: `adapter` (an `Adapter`), `units` (`Units`), `per_count` `(x, y)`, `device` (`SignalDevice`), `bounds` (`{'lo': (x, y), 'hi': (x, y)}` or `None`), `late` (seconds or `None`), `tracker` (the eye tracker's role) and `eye` (an `Eye`). An eye signal has `per_count`, `device` and `bounds` `None`; a raw mouse signal has `tracker` and `eye` `None` |
| `.units_factor(from_units, to_units)` | Two `Units` members: 1 for the same units; display units through the view; else 0 (no conversion) |
| `.text`, `.hash` | The canonical JSON and its SHA-256 |
| `.bind(role, family, key)`, `.remove(role)`, `.set_view(distance_mm, width_mm, width_px)`, `.clear_view()` | Changes in memory; a new binding drops the role's latency and bounds. `.remove()` returns `False` when there is no such role, or (0.12.0.0) when an eye signal reads it; `.bind()` of such a role to a family that is not an eye tracker raises `Error` |
| `.set_signal(role, units, per_count, device=SignalDevice.ANY, bounds=None, late_s=None)`, `.remove_signal(role)` | A raw mouse adapter for a signal role, in memory. A value the file refuses raises `ValueError` with the reader's message and changes nothing |
| `.set_eye_signal(role, tracker, eye, units, late_s=None)` | An eye adapter (0.12.0.0): the gaze role reads the eye tracker role `tracker`, `eye` an `Eye` (`LEFT`, `RIGHT`, `BOTH`), `units` `Units.DISPLAY_PX` or `Units.DEVICE`. Refusals as `set_signal()` |
| `.set_audio(device)`, `.clear_audio()`, `.set_monitor(name=None, bounds=None)`, `.clear_monitor()` | (0.13.0.0) The sound device: an id or a part of a name only one device has (ysp/audio.h's `desc.device`). The display: its name as `yscr_displays()` gives it, its bounds, or both. A value the file refuses raises `ValueError` with the reader's message and changes nothing |
| `.set_option(role, name, value)` | One option of the role (0.7.0), the value as in the file: `set_option("gaze", "clock", "sdk")`, `set_option("io", "din", {"box": 255, "sync": 256, "active_low": 0})`; `None` removes it. A value the file refuses raises `ValueError` with the reader's message and changes nothing; no such role raises `Missing` |
| `.save(name=None)`, `.save_file(path)` | Write it (the user's folder through a temporary file, or a path) |
| `.bind(role, family, key)` family | A `ysp.box.Family` or a `Family` member |
| `FORMAT`, `MAX_ROLES` | The format string, and the most roles a profile holds |
| `Error`, `Missing`, `Folder` | Exceptions; `args == (message, code)`, `code` an `ErrorCode` |

The loopback tools (`device_out_latency`, `rigfile_bounds`,
`rigfile_onset`, `rigfile_profile`) write the measured fields; this binding
reads them and does not store loopback files.

## Units

Every time is seconds as a `float`; the bounds have their exact ns beside
them (`lo_ns`, `hi_ns`). Lengths are mm, as in the file.

## Tests

```sh
pytest tests
```

On Linux and macOS the tests also check that a rig folder that all users
can write is refused. On Windows `yrt_user_dir()` reads no ACL, so that
check does not run there.
