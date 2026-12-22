# ysp/parallel.h design

Status: **v0.6.1, implemented.** No port was opened on any platform. On
Linux, the pulse deadline, the open's refusals and an empty desc's choice
(on stand-in files) ran; ppdev,
direct port I/O and the Windows InpOut backend compile but never ran on a
port (Windows: stand-in `Out32` and `Inp32`, no driver). The Windows
lookup of an LPT port's base (v0.6.0) has not been compiled or run here. The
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

## Fields each backend reads (v0.5.0)

`ypar_desc` names the port in two ways: `device` (a ppdev path) and
`base_addr` (an I/O base for direct and InpOut). Until v0.4.1, each backend
read its own field, dropped the other and took its own default. The
result was an open that drove a different port and returned success:

- Linux, the default backend (ppdev): `base_addr = 0x378`, from C or from
  `ysp.parallel.Port(base_addr=0x378)`, opened `/dev/parport0`. A PCIe
  card's base did the same.
- Windows (InpOut only): `device = "LPT2"`, the name that
  `ypar_list_ports()` gives, wrote to 0x378.

The triggers then go to the wrong port, and the recording shows no
error. v0.5.0 refuses the field instead. `ypar_open()` fails, before it
touches a device, when one of these is set:

| Backend | Refused | The message tells you to give |
|---|---|---|
| ppdev | `base_addr` not 0 | `device` (`/dev/parport<N>`), or `YPAR_BACKEND_DIRECT` |
| direct | `device` not NULL; `exclusive` | `base_addr` (`0x<BASE>`, from `/proc/ioports`) |
| InpOut | `device` not NULL; `exclusive` | `base_addr` (`0x<BASE>`, from Device Manager, the port's Resources) |

Zero fields keep their defaults, so a zeroed desc opens as before (until
v0.6.0, which replaced the defaults: "The only port listed", below).
Other decisions:

- **`exclusive` is refused too.** Only ppdev can claim a port
  (`PPEXCL`). On direct and InpOut, nothing keeps another process off the
  port, so `exclusive` asked for something that did not occur.
- **`dll_path` stays ignored on Linux.** It names a file that only Windows
  loads. Nothing on Linux can go to the wrong port because of it, and the
  header documented it as ignored.
- **The direct default stays 0x378 (`YPAR_LPT1`).** It is below 0x400, so
  the grant is `ioperm()` on its 3 registers, not `iopl(3)` on every port.
  If the default is wrong for a machine, the write reaches 3 registers,
  not every port.
- **A ppdev handle's `base_addr` is 0.** It was `YPAR_LPT1`, which ppdev
  never reads and which `ysp.parallel.Port.base_addr` reported as fact.
  0 means "not known", as in `ypar_list_ports()`.
- **The Windows list gives names for display only.** `ypar_list_ports()`
  gives `LPTn` with `base_addr` 0. Windows can map a name to its I/O
  resource through SetupAPI, but no machine here has a port to test it
  on, so the library does not. Find the base in Device Manager.
- **One rule for both platforms.** `ypar__check_desc()` is shared code,
  so the Linux test runs the InpOut rule too.

`ysp/device.h` v0.7.0 already refused the other platform's form in its
`parallel:` keys, at `ydev_open()`. It still does, and it also refuses a
relative path. Now a C caller, `ysp.parallel` and the MEX
`ysp_parallel` get the same rule.

Tests, on the Linux desktop (Debian 12, GCC 12.2), 2026-12-18:
`tests/adapt/parallel_test.c` has 56 checks (C99, C11, C++17,
`YPAR_NO_THREADS`, and ASan with UBSan and TSan under `setarch -R`). The
rule for each backend, and `ypar_open()`: a base on ppdev refused (with
and without a device); a device and `exclusive` on direct refused before
`ioperm()`; zero fields reach `/dev/parport0` and 0x378. No check opens a
real port, even with the rule broken. The ppdev checks name a missing
device. The 3 checks that reach the default device run only where
`/dev/parport0` does not exist; elsewhere the test prints a SKIP line,
because PPCLAIM blocks while another process holds the port. The direct
opens run only when the user is not root. The Windows checks name a DLL
that cannot load. The Python and MEX tests skip their refusals where a
real port could open (`/dev/parport0`, or an installed InpOut DLL).
Against the v0.4.1 header, the 5 refusal checks of `ypar_open()` fail: 3
for a base on ppdev, 2 for a device and `exclusive` on direct. On Windows the test opens
with `device = "LPT2"` and with `exclusive`, and expects the refusal
before `LoadLibrary`; that part is built in CI and did not run here.
`tests/compile/parallel.c` opens the default backend with the other
platform's field and expects a refusal.
Mutants (`tests/mutate/parallel.toml`): `fld-01` to `fld-08` are new. On
Linux, 9 of 12 are killed and 3 are Windows-only (`ovf-03`, `ovf-04`,
`fld-08`, now marked `platform = "win32"`), not run here.
`ysp-parallel` 0.5.0: 29 tests pass on CPython 3.12 (3 new). The MEX test
has the new refusals; neither MATLAB nor Octave's `mkoctfile` ran on this
machine, so it did not run.

## The only port listed (v0.6.0)

A desc that names no port (`device` NULL, `base_addr` 0) opened a fixed
guess until v0.5.0: `/dev/parport0` on ppdev, 0x378 on direct and InpOut.
A PCIe card is often `/dev/parport1` or 0xD010, so the guess opened a port
that was not there, or on a rig with two ports, maybe the other one. Most
rigs have one port. From v0.6.0 an empty desc opens the port only if the
system lists exactly one:

| Backend | The list | A port counts when |
|---|---|---|
| ppdev | `ypar_list_ports()`: `/dev/parport0` to `/dev/parport15` that this user can read and write | it is listed |
| direct | `/proc/sys/dev/parport/parport<N>/base-addr` (parport_pc's records), the first number | it has a base |
| InpOut | `ypar_list_ports()`: the Ports class devices with `PortName` LPTn and their first allocated I/O range, then other LPTn DOS devices with no base | it has a base |

With none or several, `ypar_open()` fails before it touches a device,
and the message says what it found and what to give:

```
no parallel port listed: no /dev/parport<N> that this user can read and write. Is ppdev loaded (modprobe ppdev), and is the user in group lp? Else give desc.device
2 parallel ports listed: /dev/parport0 (0x378), /dev/parport1 (0xD010). A desc that names no port opens the only one; give desc.device
no parallel port listed: /proc/sys/dev/parport gives no I/O base (is parport_pc loaded?). Give desc.base_addr (0x<BASE>, from /proc/ioports)
no parallel port listed: Windows lists no LPT port with an I/O base; found LPT1 (no I/O base). Give desc.base_addr (0x<BASE>, from Device Manager, the port's Resources)
```

A named port (`device` or `base_addr` set) opens as in v0.5.0, with no
list. Other decisions:

- **The handle says what it opened.** `ypar_port.name` (new, 64 bytes):
  ppdev's device path; on Windows the `LPTn` whose base an empty desc
  took; `""` when not known (a base given, or direct). A longer path is
  cut to 63 bytes in the record; the open used it whole.
  `ypar_port.base_addr` is also set for ppdev now, from
  `/proc/sys/dev/parport` when the device is `/dev/parport<N>` and
  parport_pc made a record; else 0.
- **The list has the bases.** `ypar_list_ports()` fills `base_addr` on
  Linux from `/proc/sys/dev/parport/parport<N>/base-addr` (decimal, the
  first number: the SPP base; the second is the ECP base), and on Windows
  from the port's allocated configuration. 0 means not known. Two
  listed ports can then be told apart.
- **ppdev counts a port with no base.** ppdev opens the device; the base
  is for display. Without parport_pc's record (another driver made the
  port) the node still opens.
- **direct takes the rule too, with /proc's bases.** Direct needs root and
  writes raw I/O: with a wrong base, it writes to another device's
  registers. A base that parport_pc found is a port. The other choice was
  to keep 0x378 for direct, which is the guess that this change removes.
  A machine without parport_pc now needs `base_addr`, as the message
  says. The direct list does not depend on the ppdev nodes: root can open
  any node, and ppdev may not be loaded.
- **InpOut counts only an LPT port with a base.** InpOut drives a base.
  An LPT name without an I/O range (a redirected printer, `net use LPT1:`)
  is listed and does not count, so a real port beside it is still the
  only one.
- **The Windows base is the first I/O range, not the lowest.** Device
  Manager shows the allocated ranges in that order. A PCIe card's ECP
  range can be below its SPP base, so the lowest can be the wrong one.
  That the SPP range comes first is from the documentation, not from a
  card: no card has been read. One hardware run must confirm it on a
  card with two ranges (`docs/hardware_runs.md`, run 3 step 4). Until
  then, compare the base found with Device Manager before you trigger.
- **A 32-bit process on 64-bit Windows gets no base.** From Windows 8,
  `CM_Get_First_Log_Conf`, `CM_Get_Next_Res_Des` and
  `CM_Get_Res_Des_Data(_Size)` return `CR_CALL_NOT_IMPLEMENTED` under
  WOW64. In a 32-bit MATLAB or Python there, every LPT port is listed with
  base 0, and an empty desc fails. The refusal says that this process
  cannot read the base (`IsWow64Process`, found in `kernel32.dll` at run
  time) and asks for `desc.base_addr`. Give the base, or use a 64-bit
  build.
- **The Windows lookup is loaded at run time.** `cfgmgr32.dll` and
  `advapi32.dll` (for `RegQueryValueExA`) are loaded from System32 with
  `LoadLibraryExA`, as the InpOut DLL is, so the link line does not
  change. The types and constants are written out in the header, because
  MinGW's `cfgmgr32.h` does not have all of them.
- **One rule on both platforms.** `ypar__pick()` takes a list and gives a
  choice or a refusal; it is shared code, so the Linux test runs the
  InpOut rule with lists that have LPT names with and without a base.
- **Test seams.** `ypar__dev_prefix` and `ypar__proc_prefix` are static
  pointers that a test which includes the implementation points at a
  folder of its own: stand-in files for the nodes (regular files, so an
  open reaches `PPCLAIM` and fails there with `ENOTTY`) and for
  parport_pc's records. No test opens a real port: an empty desc runs
  only where the system lists no port, also with the seams.

`ysp/device.h`'s `parallel:` key with nothing after the colon passes an
empty desc, so it gets this rule with no change. It still records
`parallel (default)` as the port it found; it can record `ypar_port.name`
(or the base on Windows) instead.

Tests, on the Linux desktop (Debian 12, GCC 12.2), 2026-12-18:
`tests/adapt/parallel_test.c` has 122 checks (C99, C11, C++17,
`YPAR_NO_THREADS` with `-Wall -Wextra -Werror`; ASan with UBSan and TSan
under `setarch -R`). The rule: no port, one, an LPT with no base beside
one with a base, two, more than the open keeps, and the WOW64 refusal.
Through the seams:
the list with and without bases (`888`, `x`, `0`, `65533`), an empty desc
that reaches the one stand-in and names it, two refused with their bases,
a named device opened with no list and its base from `/proc`, a node this
user cannot write not listed, and direct with two bases, one, none, and a
named base. On this machine (no port): an empty ppdev desc and an empty
direct desc refused with the hint. The test does not build against the
v0.5.0 header (it calls the new internals); against v0.6.0 with the v0.5.0
behavior put back (`lst-01`, `lst-02`, `fld-06`), it fails 10, 6 and 7
checks. The Windows branch did not compile here (no Windows compiler):
CI builds it with MSVC and MinGW and runs only the "none listed" path, as
its runners have no port. On a machine with one port card, the test
expects the open to reach `LoadLibrary` with a DLL that does not load.
Until it runs on a Windows machine with a port, the base lookup is
untested.
Mutants (`tests/mutate/parallel.toml`): `lst-01` to `lst-15` are new and
`fld-06` changed (a zero base is LPT1). On Linux, 23 of 27 killed and 4
Windows-only (`ovf-03`, `ovf-04`, `fld-08`, `lst-14`) not run.
`ysp-parallel` 0.6.0: 30 tests pass on CPython 3.12 (1 new, and the empty
`Port()` test now expects the refusal and does not open a port where one
is listed); stubtest clean. The MEX `ysp_parallel` 2.1.0 has `'info'`;
`test_mex_parallel.m` checks the empty open's refusal where no port is
listed, and opens a port only with `YSP_PARALLEL_TEST_PORT=1`. It did not
run here (no MATLAB license, no `mkoctfile`); the C file passed
`gcc -fsyntax-only` against MATLAB R2024a's `mex.h`.

## Decisions

No row here rests on a timing measurement: no port has been driven. The
rows are choices between designs, with the case that decided each.

| Option | Decision | Why |
|---|---|---|
| A pulse width whose deadline passes `INT64_MAX`: refuse it, or saturate | Saturate: `ypar_pulse_async()` holds the value, `ypar_pulse()` waits without end | The plain sum overflowed into a past deadline and wrote the 0 at once. The contract refuses only a negative width ([A pulse without end](#a-pulse-without-end-v041)). |
| A set desc field the backend does not read: drop it, or refuse it | Refuse it, with the field to give | Dropped, `base_addr = 0x378` on ppdev opened `/dev/parport0`, and `device = "LPT2"` on InpOut wrote to 0x378: triggers on the wrong port, no error ([Fields each backend reads](#fields-each-backend-reads-v050)). |
| `exclusive` on direct and InpOut | Refused | Only ppdev can claim a port (`PPEXCL`). |
| An empty desc: a fixed default (`/dev/parport0`, 0x378), or the only port listed | The only port listed; none or several fail with each port found | A PCIe card is often `/dev/parport1` or 0xD010, so the default opened a missing port or, with two ports, maybe the other one ([The only port listed](#the-only-port-listed-v060)). |
| direct with an empty desc: keep 0x378 | Rejected: the bases in `/proc/sys/dev/parport` | As root, raw port I/O writes to whatever device owns a wrong base. |
| The Windows base: the lowest allocated I/O range, or the first | The first | A PCIe card's ECP range can be below its SPP base. From the documentation; no card has been read. |
| The Windows lookup: link `cfgmgr32` and `advapi32`, or load them at run time | Load at run time from System32 | The link line does not change. |
| The data direction at open | Forced to forward on every backend | A port left in reverse mode by a previous client tri-states the data pins, so every trigger floats. |
| A refused DIRECT grant on the worker thread: report it as `async_write_failed` on the first trailing edge, or fail `ypar_open()` | Fail `ypar_open()`: the worker asks for its grant in `yrt_worker_desc.on_start` | A late flag shows up trials after the open; the open is where the caller can act. |
| The clock, waits and worker: copies in this header, or `ysp/rt.h`'s | `ysp/rt.h`'s | Every ysp header times against one implementation. |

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
