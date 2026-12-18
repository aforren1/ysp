# ysp.parallel Python binding

A small CPython extension wrapping the
[ysp/parallel.h](../../../include/ysp/parallel.h) single-header library, which builds
on the shared [ysp/rt.h](../../../include/ysp/rt.h). It uses the plain CPython C API
(no nanobind/pybind/Cython) to stay dependency-free, and is built against the
**Limited API / stable ABI** (`Py_LIMITED_API =
0x030B0000`), so a single `ysp/parallel.abi3.so` works on CPython 3.11+ without
a rebuild per version.

The distribution is `ysp-parallel` and the module is `ysp.parallel`. `ysp` is a
[PEP 420](https://peps.python.org/pep-0420/) implicit namespace package (no
`__init__.py`), so `ysp-parallel` and `ysp-serial` install independently or
side by side.

## Build / install

From this directory:

```sh
pip install .                       # build + install an abi3 wheel
# or, in place for development:
python setup.py build_ext --inplace
```

The in-place build drops the extension into `ysp/`, an otherwise empty
directory kept in git for exactly that purpose (the `ysp` namespace has no
source of its own).

setup.py finds the headers in the repository's `include/` directory in a
development tree. A
build outside the tree, such as an sdist or a cibuildwheel run, sees only this
directory, so copy `ysp/parallel.h` and `ysp/rt.h` into `include/ysp/` next to
`setup.py` first, and the enum tables of `bindings/share/` into
`include/share/`:

```sh
mkdir -p include/ysp include/share && cp ../../../include/ysp/parallel.h ../../../include/ysp/rt.h include/ysp/
cp ../../../bindings/share/ysp_enum.h ../../../bindings/share/ysp_enum_py.h ../../../bindings/share/ysp_rt_enums.h include/share/
```

Both copies are gitignored, and the repository root still wins when it is
there, so a stale copy cannot shadow a newer header.

The implementation of `ysp/parallel.h`, and of the `ysp/rt.h` it includes, is
compiled directly into the extension. On Linux/macOS the build links
`-pthread` for the async-pulse worker.

`ysp-parallel` needs `ysp-rt` 0.10.3.1 or later, for `ysp.rt.Policy`
(the async worker's policy). Neither is on an index yet: install
`../ysp_rt` first.

The wheel carries the type stub `ysp-stubs/parallel.pyi` (docs/bindings.md,
"Type stubs"), so mypy, pyright and editors check and complete the calls.

## Use

```python
import ysp.parallel as ypar

for info in ypar.list_ports():            # enumerate without opening
    print(info)                         # {'name': '/dev/parport0', 'backend': <Backend.PPDEV: 1>, 'base_addr': 888}

# No device and no base: the only port listed (ppdev on Linux, inpout on Windows).
with ypar.Port() as port:                 # or ypar.Port(device="/dev/parport1")
    print(port.name, hex(port.base_addr))  # what was opened
    port.write_data(0x55)               # latch a trigger byte
    port.pulse(0x55, width=0.002)       # blocking: 0x55 for 2 ms, then 0
    port.pulse_async(0x55, width=0.002) # returns immediately; worker drops it
    s = port.read_status()              # a ypar.Status
    print(s, bool(s & ypar.Status.BUSY), port.get_status_bit(ypar.Status.ACK))
    port.set_control_bit(ypar.Control.INIT, True)
```

Other backends:

```python
ypar.Port(backend=ypar.Backend.DIRECT, base_addr=ypar.LPT1)   # Linux raw I/O (root)
ypar.Port(backend=ypar.Backend.INPOUT, base_addr=0x378)       # Windows inpout
```

Each backend takes one way to name the port: PPDEV takes `device` (a
path), DIRECT and INPOUT take `base_addr` (an I/O base). Since 0.5.0,
`Port()` raises `ypar.Error` for a field the backend does not read, and
for `exclusive` on a backend other than PPDEV. Before, it dropped the field
and opened the default port. So on Linux, `Port(base_addr=0x378)` raises:
give `backend=ypar.Backend.DIRECT` too. On Windows, a `list_ports()` name
such as `"LPT2"` is for display only: give its `base_addr`.

`Port()` with no `device` and no `base_addr` opens the only port that the
system lists (0.6.0): PPDEV the devices of `list_ports()`, DIRECT the
bases in `/proc/sys/dev/parport`, INPOUT the LPT ports Windows lists with
an I/O base. With none or several, it raises `ypar.Error`, and the message
names each port found with its base. Before 0.6.0 it opened
`/dev/parport0` or wrote to 0x378. `port.name` and `port.base_addr` say
what was opened (`""` and 0 when not known); a PPDEV port's `base_addr` is
the one `/proc/sys/dev/parport` gives its device.

## Enums

Each set is one `enum.IntEnum` or `enum.IntFlag` class, and each argument
takes a member of that class only: a string, a bare int, `None` or a
member of another class raises `TypeError` that names the class
(docs/bindings.md, "One way: enums"). Leave an argument out for its
default. A result is the member.

| Class | Members | Where |
|---|---|---|
| `Backend` | `DEFAULT` (ppdev on Linux, inpout on Windows), `PPDEV`, `DIRECT`, `INPOUT` | `Port(backend=)`, `port.backend` (never `DEFAULT` once open), `list_ports()` |
| `Status` (flag) | `ERROR`, `SELECT`, `PAPER`, `ACK`, `BUSY` | `read_status()`, `get_status_bit(mask)` |
| `Control` (flag) | `STROBE`, `AUTOFEED`, `INIT`, `SELECT`, `DIR` | `read_control()`, `write_control(value)`, `set_control_bit(mask, on)` |
| `ysp.rt.Policy` | `NONE`, `DEADLINE`, `TIME_CONSTRAINT`, `FIFO`, `TIME_CRITICAL`, `NORMAL`, `BELOW_NORMAL` | `port.async_policy` |

`Status` and `Control` hold the registers' named bits only, as the header
names them: a read drops the other bits (status bits 0 to 2, control bits
4, 6 and 7), and a write sets them to 0. `BUSY` reads inverted, and
`STROBE`, `AUTOFEED` and `SELECT` are inverted on their pins (ysp/parallel.h).
The data byte stays an `int`, 0 to 255: a trigger code is a number, not a
set of lines. `base_addr` takes an address, so `LPT1` (0x378), `LPT2`
(0x278) and `LPT3` (0x3BC) stay `int` constants. `Policy` is `ysp.rt`'s
class ([Shared sets](../../../docs/bindings.md#shared-sets)), the same in
`ysp.serial`, `ysp.quest` and `ysp.aep`; `ysp.parallel` does not
re-export it. `TIME_CONSTRAINT` is the macOS rung, which this library never
returns.

Tune the async-pulse worker's real-time reservation (Linux
[SCHED_DEADLINE](https://www.kernel.org/doc/html/latest/scheduler/sched-deadline.html); seconds):

```python
port = ypar.Port(rt_runtime=0.0005, rt_deadline=0.002, rt_period=0.002)
print(port.sched)   # {'runtime': 0.0005, 'deadline': 0.002, 'period': 0.002}
```

Omit `rt_period` (or leave it 0) and it defaults to the deadline. Leave all
three unset for the library defaults. Invalid combinations (the rule is
`0 < runtime <= deadline <= period`) raise `ypar.Error` at construction.

Timestamp a trigger against the library's own clock, so your numbers and its
deadlines share one base:

```python
t0 = ypar.now()                   # monotonic seconds, a float
port.write_data(0x55)
t1 = ypar.now()                   # the onset lies after t0; t1 - t0 bounds it
```

`ysp.serial.now()` reads the same clock: both libraries build on
`ysp/rt.h`, so one time base covers the whole rig.

## Units

Every time is a `float` (or `int`) in seconds, as in every ysp binding: the
pulse widths, the `rt_*` reservation, `sched` and `now()`. The binding
converts each one to the `int64_t` nanoseconds of the C API, rounded to the
nearest nanosecond. A width of 0 is allowed. A negative, NaN or infinite
value raises `ValueError` before the library is called, and 9223372036 s or
more raises `OverflowError`. A positive `rt_*` value never rounds to 0, which
would mean "library default".

See [example.py](example.py).

## Threading

A `Port` is safe to share between Python threads. Every method holds a
per-`Port` lock for the duration of its library call, so only one thread is
inside the library on a given handle at a time. Two `pulse()` calls on one port
therefore serialize: the second waits for the first to finish its width.

The lock is needed because `ysp/parallel.h` guards only its data writes against
its own async worker. Every call that returns a bool clears and rewrites one
shared error buffer in the handle, and `pulse()` and `pulse_async()` drop the
GIL, so the GIL alone would not keep a second thread out. A thread waiting for
the lock releases the GIL, so a 2 ms `pulse()` never stalls unrelated Python
code.

What the lock cannot fix is `Backend.DIRECT`: `ioperm`/`iopl` grant I/O
permission to the calling thread only, so a direct-backend `Port` is usable
from the thread that opened it (plus the library's own worker) and no other.
See DIRECT IS PER-THREAD in [ysp/parallel.h](../../../include/ysp/parallel.h).

## API

| | |
|---|---|
| `ypar.now() -> float` | monotonic seconds from the clock the library times its own deadlines against |
| `ypar.list_ports() -> list[dict]` | enumerate ports (`name`, `backend` a `Backend`, `base_addr`) |
| `ypar.Port(device=None, backend=Backend.DEFAULT, base_addr=0, exclusive=False, rt_runtime=0, rt_deadline=0, rt_period=0)` | open a port; the `rt_*` times are seconds |
| `port.write_data(value)` / `port.read_data()` | data register |
| `port.set_data_dir(input)` | data-line direction (bidirectional ports) |
| `port.pulse(value, width)` | blocking pulse, `width` in seconds (releases the GIL while waiting) |
| `port.pulse_async(value, width)` | non-blocking pulse via the RT worker thread |
| `port.read_status() -> Status` / `port.get_status_bit(mask: Status) -> bool` | status register |
| `port.read_control() -> Control` / `port.write_control(value: Control)` / `port.set_control_bit(mask: Control, on)` | control register |
| `port.close()`, `port.is_open`, `port.name`, `port.base_addr`, `port.backend`, `port.sched`, `port.async_policy` | lifecycle / info; `name` and `base_addr` are what was opened; `sched` is the worker's effective `{runtime, deadline, period}` in seconds; `async_policy` is the policy the worker obtained (a `ysp.rt.Policy`), log it with timing data |

Errors raise `ypar.Error`. Constants: `LPT1/2/3`,
`DEFAULT_RT_{RUNTIME,DEADLINE,PERIOD}` (seconds). `Port` is a
context manager (`with ypar.Port() as port:`).

## Version

`ysp-parallel` 0.6.0 is `ysp/parallel.h` v0.6.0. `Port()` with no device
and no base opens the only port listed and raises with none or several
(0.5.0 opened `/dev/parport0` or 0x378), so a call that opened before can
now raise. New `port.name`; `list_ports()` gives the bases it can find.
The Windows lookup of a base has not run on a machine with a port.

0.5.0 was `ysp/parallel.h` v0.5.0, without a fourth number.
`Port()` raises `ypar.Error` for a field the backend does not read:
`base_addr` with PPDEV, `device` or `exclusive` with DIRECT or INPOUT.
0.4.1.3 dropped the field and opened the default port, so a call that
opened before can now raise. A PPDEV port's `base_addr` is 0, not 0x378.

0.4.1.3 was `ysp/parallel.h` v0.4.1 with binding change 3:
the CPython 3.11 floor. 0.4.1.2 was binding change 2:
one spelling per enum value ([Enums](#enums)). It broke the API of
0.4.1.1: `BACKEND_*`, `STATUS_*` and `CONTROL_*` are the members of
`Backend`, `Status` and `Control`; `read_status()`, `read_control()`,
`port.backend` and `list_ports()`'s `backend` give members; the masks of
`get_status_bit()`, `write_control()` and `set_control_bit()` take members
only; `async_policy` is a `ysp.rt.Policy` member (`ASYNC_*` are gone). It
needs `ysp-rt` 0.10.3.1. 0.4.1.1 was v0.4.1 with the CPython 3.10 floor.

`ysp-parallel` 0.4.0.1 is `ysp/parallel.h` v0.4.0 with binding revision 1,
the change to seconds. The first three numbers are the header's version; a
fourth counts changes to the binding alone and goes away when the header's
version changes. `ypar.__version__` gives the same string.

0.4.0.1 breaks the API of 0.4.0. Replace `now_us()` with `now()` (seconds),
`usec` with `width`, and the `rt_*_ns` arguments with `rt_*`, all in
seconds. The `sched` keys and the `DEFAULT_RT_*` constants lost their `_ns`
and hold seconds.

## Tests

The tests need no port:

```sh
uv build --wheel -o dist
uv run --no-project --with pytest --with ../ysp_rt --with dist/ysp_parallel-0.4.1.3-cp311-abi3-<platform>.whl pytest tests
```

Platform setup (ppdev permissions, the Windows inpout DLL) is documented in
the header: [ysp/parallel.h](../../../include/ysp/parallel.h).
