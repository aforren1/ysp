# ysp/parallel.h design

Status: **v0.4.1, implemented.** No port was opened on any platform. On
Linux, only the pulse deadline ran (`tests/adapt/parallel_test.c`); ppdev,
direct port I/O and the Windows InpOut backend compile but never ran on a
port (Windows: stand-in `Out32` and `Inp32`, no driver). The
header's top comment is the manual. This page records why the API looks the
way it does. Until v0.4.0 the design notes lived only in the header.

## Return codes, nanoseconds and version macros (v0.4.0)

v0.4.0 applies the repository conventions (README.md, Conventions). It breaks
the API.

- **Widths are `int64_t` nanoseconds.** `ypar_pulse()` and
  `ypar_pulse_async()` took `uint32_t usec`. They take `width_ns` now, on the
  `yrt_now_ns()` clock that times the trailing edge already. A negative width
  returns `YPAR_ERR_ARG` before any write.
- **Every call but `ypar_open()` returns `int`.** The writes
  (`ypar_write_data()`, `ypar_set_data_dir()`, `ypar_write_control()`,
  `ypar_set_control_bit()`) and the pulses returned `bool`. They return 0 or a
  negative `YPAR_ERR_*` code now, which `ypar_strerror()` names:
  `YPAR_ERR_IO` (a ppdev ioctl failed), `YPAR_ERR_CLOSED`, `YPAR_ERR_ARG` and
  `YPAR_ERR_ASYNC` (no async worker).
- **The reads return the byte or a code.** `ypar_read_data()`,
  `ypar_read_status()` and `ypar_read_control()` returned a `uint8_t`, and a
  failure showed only as a message. A caller had to clear and test
  `ypar_error()` around each read, which the bindings did. They return 0..255
  or a `YPAR_ERR_*` code now, so `rc < 0` is the test, as for every other
  call.
- **`ypar_get_status_bit()` is not a predicate.** It returns 1, 0 or a
  `YPAR_ERR_*` code. As a `bool`, a failed read was "line low". A status line
  is often a response input (a button wired to the port), so a failure must
  not read as "not pressed".
- **The message belongs to the last failure.** Each data and register call
  cleared `ypar_error()` on entry. Now only `ypar_open()` clears it, and every
  failing call writes it before it returns. The async worker still never
  writes it; it sets `async_write_failed`.

`YPAR_VERSION_MAJOR`, `_MINOR`, `_PATCH` and `_STRING` are new, as in
`ysp/rt.h`. The CHANGELOG moved to the end of the top comment. The USAGE block
zeroes the handle and the desc with `memset()` and tests each return code.
The old block left the handle on the stack, which `ypar_open()` documents as
a leak risk, and its `ypar_desc desc = {0};` did not build as C++: both
structs start with the `ypar_backend` enum, and C++ does not convert 0 to an
enum. `= { 0 }` works for these structs in C only. The USAGE blocks of the
device headers were each compiled as C99 (gcc -Wall -Wextra -Werror) and
C++17 (g++) on 2026-10-10.

The Python and MATLAB bindings raise an exception (or a MATLAB error) on
failure. Their C glue tests `rc < 0` instead of the message. They first kept
widths in microseconds and the RT reservation in nanoseconds. On 2026-10-11
they moved to seconds, as the Conventions require of every binding:
`ysp-parallel` 0.4.0.1 has `now()`, `pulse(value, width)`,
`pulse_async(value, width)` and `Port(rt_runtime=, rt_deadline=,
rt_period=)`, and the MEX function has `'now'`, widths in seconds and an RT
struct with `runtime`, `deadline` and `period` in seconds. A negative, NaN
or infinite time is refused before the library is called. The MEX function
refuses the old `*_ns` struct fields by name, because a nanosecond value
read as seconds would be a reservation of days.

Checked on 2026-10-10 on Windows 11: `tests/compile/parallel.c` (C11, C++17,
`YPAR_NO_THREADS`) names every entry point by type and calls them on a zeroed
handle (codes, message, close twice). MSVC 19.44 (/W4 /WX) and MinGW-w64 gcc
16.1 (-Werror) build the tree, `examples/parallel/trigger.c` included. No port
was opened: this machine has no parallel port.

## A pulse without end (v0.4.1)

Both pulse calls took the trailing edge's deadline as `yrt_now_ns() +
width_ns`. The width has no upper bound, so a width near `INT64_MAX`
overflowed (undefined behavior in C) into a deadline in the past, and the
0 came at once. `ypar__off_at()` saturates the sum at `INT64_MAX`:
`ypar_pulse_async()` holds the value until the next write or
`ypar_close()`, and `ypar_pulse()` waits without end, as asked. A
refusal was the other choice; the contract refuses only a negative width,
and a caller who wants "hold until I write again" gets it. The bindings
refuse a width of 9223372036 s or more, so they did not reach it.

`tests/adapt/parallel_test.c` is new: the deadline on every platform, and
on Windows a handle filled as `ypar_open()` fills it, with stand-in
`Out32` and `Inp32` functions that keep each write, so both pulse calls
run without a port or a driver. `ypar_pulse_async()` with `INT64_MAX` and
`INT64_MAX - 1 ms` holds 0x55 for 50 ms; `ypar_pulse()` with both, on the
virtual clock, moves the clock to its end and writes the 0 there. 31
checks on MSVC 19.44 and MinGW-w64 gcc 16.1 (2026-10-27), 7 on WSL2 gcc
11.4 (the deadline only; a ppdev or I/O port write cannot be faked), also
with ASan and UBSan. Mutants (`tests/mutate/parallel.toml`, new): 4 of 4
killed.

## Bindings

### Enums

Since `ysp-parallel` 0.4.1.2 and MEX `ysp_parallel` 2.0.0 (2026-12-14),
each set has one spelling per binding ([bindings.md](bindings.md), "One
way: enums"). One table in
[ysp_parallel_bind.h](../bindings/python/ysp_parallel/ysp_parallel_bind.h)
gives the names to both.

- Python: each set is a class of `ysp.parallel`. `IntEnum`: `Backend`
  (`DEFAULT`, `PPDEV`, `DIRECT`, `INPOUT`). `IntFlag`: `Status` (`ERROR`,
  `SELECT`, `PAPER`, `ACK`, `BUSY`), `Control` (`STROBE`, `AUTOFEED`,
  `INIT`, `SELECT`, `DIR`). `Port()`'s `backend`, `get_status_bit()`,
  `write_control()` and `set_control_bit()` take a member of their class
  only: a name, a bare int or a member of another class gives `TypeError`
  that names the class. `read_status()`, `read_control()`, `backend` and
  `list_ports()`'s `backend` give members. `async_policy` gives a
  `ysp.rt.Policy` member; `ysp.parallel` does not re-export that class.
  The wheel ships the stub `ysp-stubs/parallel.pyi` and depends on
  `ysp-rt`.
- MEX: the backend and the register lines are lower-case names, matched
  without case. A number gives `ysp_parallel:arg`. `'status'` and
  `'control'` give a cell row of the names that are set; a control write
  takes a cell of names or one name. `'list'` gives the backend as a name.
  `'open'` has one form, `[backend], [device | base], [rt struct]`: a bare
  device path is refused with the backend names, so a misspelled backend
  cannot open a device of that name. Use `'open', 'ppdev', path`.
  `'version'` is new and gives 2.0.0.
- Register reads drop the bits without a name (status bits 0 to 2,
  control bits 4, 6 and 7), so a result is always a member or a cell of
  names. A control write sets the named lines and writes 0 to the others.
  The bindings cannot set an unnamed bit; the C API still can. No caller
  in this repo uses one (searched 2026-12-14).
- The data byte (`write_data()`, `read_data()`, the pulse value) stays an
  int: a trigger code is a number. `LPT1`, `LPT2` and `LPT3` stay int
  constants: they are base addresses, not a set.
- Removed: the flat constants `BACKEND_*`, `STATUS_*`, `CONTROL_*` and
  `ASYNC_*` (the policy ints, now `ysp.rt.Policy`), the MEX numeric
  registers and backend, and the MEX bare-path `'open'`.
- Not shared: no other module takes these sets.
