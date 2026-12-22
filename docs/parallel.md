# ysp/parallel.h

ysp/parallel.h is parallel-port trigger output and line input, with three
backends: ppdev and direct port I/O on Linux, and InpOut on Windows. The
header's top comment is the manual. This page records why the API looks
the way it does.

No port was opened on any platform. On the Linux desktop (Debian 12,
Intel Core i5-14500), the pulse deadline, the open's refusals and an
empty desc's choice ran on stand-in files. On the Windows laptop
(Windows 11), both pulse calls ran on stand-in `Out32` and `Inp32`
functions, with no driver. ppdev, direct port I/O and the InpOut backend
compile but never ran on a port. The Windows lookup of an LPT port's base
has not been compiled or run here; CI builds it.

## How the header works

### Return codes and nanoseconds

The header follows the repository conventions (README.md, Conventions).

- **Widths are `int64_t` nanoseconds.** `ypar_pulse()` and
  `ypar_pulse_async()` take `width_ns`, on the `yrt_now_ns()` clock that
  times the trailing edge. A negative width returns `YPAR_ERR_ARG` before
  any write.
- **Every call but `ypar_open()` returns `int`.** The writes
  (`ypar_write_data()`, `ypar_set_data_dir()`, `ypar_write_control()`,
  `ypar_set_control_bit()`) and the pulses return 0 or a negative
  `YPAR_ERR_*` code, which `ypar_strerror()` names: `YPAR_ERR_IO` (a ppdev
  ioctl failed), `YPAR_ERR_CLOSED`, `YPAR_ERR_ARG` and `YPAR_ERR_ASYNC` (no
  async worker).
- **The reads return the byte or a code.** `ypar_read_data()`,
  `ypar_read_status()` and `ypar_read_control()` return 0..255 or a
  `YPAR_ERR_*` code, so `rc < 0` is the test, as for every other call. A
  read that returns a `uint8_t` shows a failure only as a message, and the
  caller has to clear and test `ypar_error()` around each read.
- **`ypar_get_status_bit()` is not a predicate.** It returns 1, 0 or a
  `YPAR_ERR_*` code. As a `bool`, a failed read would be "line low". A
  status line is often a response input (a button wired to the port), so a
  failure must not read as "not pressed".
- **The message belongs to the last failure.** Only `ypar_open()` clears
  `ypar_error()`, and every failing call writes it before it returns. The
  async worker never writes it; it sets `async_write_failed`.

`YPAR_VERSION_MAJOR`, `_MINOR`, `_PATCH` and `_STRING` are defined, as in
`ysp/rt.h`. The USAGE block zeroes the handle and the desc with
`memset()` and tests each return code. A handle on the stack is a leak
risk that `ypar_open()` documents, and `ypar_desc desc = {0};` does not
build as C++: both structs start with the `ypar_backend` enum, and C++
does not convert 0 to an enum. `= { 0 }` works for these structs in C
only. The USAGE blocks of the device headers compile as C99 (gcc -Wall
-Wextra -Werror) and C++17 (g++).

### A pulse without end

Both pulse calls take the trailing edge's deadline as `yrt_now_ns() +
width_ns`. The width has no upper bound, so the plain sum of a width near
`INT64_MAX` overflows (undefined behavior in C) into a deadline in the
past, and the 0 would come at once. `ypar__off_at()` saturates the sum at
`INT64_MAX`: `ypar_pulse_async()` holds the value until the next write or
`ypar_close()`, and `ypar_pulse()` waits without end, as asked. A refusal
was the other choice; the contract refuses only a negative width, and a
caller who wants "hold until I write again" gets it. The bindings refuse a
width of 9223372036 s or more, so they do not reach it.

`tests/adapt/parallel_test.c` checks the deadline on every platform, and
on Windows runs both pulse calls on a handle filled as `ypar_open()` fills
it, with stand-in `Out32` and `Inp32` functions that keep each write:
`ypar_pulse_async()` with `INT64_MAX` and `INT64_MAX - 1 ms` holds 0x55
for 50 ms; `ypar_pulse()` with both, on the virtual clock, moves the clock
to its end and writes the 0 there. A ppdev or I/O port write cannot be
faked, so on Linux it checks the deadline only.

### Fields each backend reads

`ypar_desc` names the port in two ways: `device` (a ppdev path) and
`base_addr` (an I/O base for direct and InpOut). If each backend read its
own field, dropped the other and took its own default, an open could drive
a different port and return success:

- Linux, the default backend (ppdev): `base_addr = 0x378`, from C or from
  `ysp.parallel.Port(base_addr=0x378)`, would open `/dev/parport0`. A PCIe
  card's base would do the same.
- Windows (InpOut only): `device = "LPT2"`, the name that
  `ypar_list_ports()` gives, would write to 0x378.

The triggers then go to the wrong port, and the recording shows no
error. So `ypar_open()` fails, before it touches a device, when one of
these is set:

| Backend | Refused | The message tells you to give |
|---|---|---|
| ppdev | `base_addr` not 0 | `device` (`/dev/parport<N>`), or `YPAR_BACKEND_DIRECT` |
| direct | `device` not NULL; `exclusive` | `base_addr` (`0x<BASE>`, from `/proc/ioports`) |
| InpOut | `device` not NULL; `exclusive` | `base_addr` (`0x<BASE>`, from Device Manager, the port's Resources) |

Zero fields name no port: [The only port listed](#the-only-port-listed)
has the rule for them.

- **`exclusive` is refused too.** Only ppdev can claim a port
  (`PPEXCL`). On direct and InpOut, nothing keeps another process off the
  port, so `exclusive` would ask for something that does not occur.
- **`dll_path` stays ignored on Linux.** It names a file that only Windows
  loads. Nothing on Linux can go to the wrong port because of it, and the
  header documents it as ignored.
- **A ppdev handle's `base_addr` is 0 unless `/proc` gives it.** ppdev
  never reads a base; 0 means "not known", as in `ypar_list_ports()`, so
  `ysp.parallel.Port.base_addr` does not report a guess as fact.
- **One rule for both platforms.** `ypar__check_desc()` is shared code,
  so the Linux test runs the InpOut rule too.

`ysp/device.h` refuses the other platform's form in its `parallel:` keys
at `ydev_open()`, and on Linux also a relative path, so a C caller,
`ysp.parallel`, the MEX `ysp_parallel` and a device key get the same rule.

### The only port listed

A desc that names no port (`device` NULL, `base_addr` 0) opens the port
only if the system lists exactly one. A fixed guess (`/dev/parport0` on
ppdev, 0x378 on direct and InpOut) is wrong for a PCIe card, which is
often `/dev/parport1` or 0xD010: it opens a port that is not there, or, on
a rig with two ports, maybe the other one. Most rigs have one port.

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

A named port (`device` or `base_addr` set) opens with no list.

- **The handle says what it opened.** `ypar_port.name` (64 bytes):
  ppdev's device path; on Windows the `LPTn` whose base an empty desc
  took; `""` when not known (a base given, or direct). A longer path is
  cut to 63 bytes in the record; the open used it whole.
  `ypar_port.base_addr` is set for ppdev from `/proc/sys/dev/parport` when
  the device is `/dev/parport<N>` and parport_pc made a record; else 0.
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
  registers. A base that parport_pc found is a port. Keeping 0x378 for
  direct would keep the guess. A machine without parport_pc needs
  `base_addr`, as the message says. The direct list does not depend on the
  ppdev nodes: root can open any node, and ppdev may not be loaded.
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
- **The Windows list gives names for display.** A name does not open the
  port: `ypar_open()` refuses it as `desc.device`; give `base_addr`.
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
empty desc, so it gets this rule. As the port it found, it records
`ypar_port.name`, else the base, else "the only listed port"
(`ydev__par_found()`).

## Bindings

The Python and MATLAB bindings raise an exception (or a MATLAB error) on
failure; their C glue tests `rc < 0`, not the message. Their times are
seconds, as the Conventions require of every binding: `ysp-parallel` has
`now()`, `pulse(value, width)`, `pulse_async(value, width)` and
`Port(rt_runtime=, rt_deadline=, rt_period=)`, and the MEX function has
`'now'`, widths in seconds and an RT struct with `runtime`, `deadline` and
`period` in seconds. A negative, NaN or infinite time is refused before
the library is called. The MEX function refuses `*_ns` struct fields by
name, because a nanosecond value read as seconds would be a reservation
of days. The MEX `'info'` gives the handle's fields.

### Enums

Each set has one spelling per binding ([bindings.md](bindings.md), "One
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
  `'version'` gives the binding's version.
- Register reads drop the bits without a name (status bits 0 to 2,
  control bits 4, 6 and 7), so a result is always a member or a cell of
  names. A control write sets the named lines and writes 0 to the others.
  The bindings cannot set an unnamed bit; the C API can. No caller in this
  repository uses one.
- The data byte (`write_data()`, `read_data()`, the pulse value) stays an
  int: a trigger code is a number. `LPT1`, `LPT2` and `LPT3` stay int
  constants: they are base addresses, not a set.
- No flat constants (`BACKEND_*`, `STATUS_*`, `CONTROL_*`, `ASYNC_*`), no
  numeric registers or backend in the MEX function, and no bare-path
  `'open'`. The policy is `ysp.rt.Policy`.
- Not shared: no other module takes these sets.

## Decisions

No row here rests on a timing measurement: no port has been driven. The
rows are choices between designs, with the case that decided each. "Not
measured" says why the case decides it.

### Decisions: ports and fields

| Option | Measured | Decision |
|---|---|---|
| A set desc field the backend does not read: drop it, or refuse it | Not measured: dropped, `base_addr = 0x378` on ppdev opened `/dev/parport0`, and `device = "LPT2"` on InpOut wrote to 0x378: triggers on the wrong port, no error ([Fields each backend reads](#fields-each-backend-reads)) | Refuse it, with the field to give |
| `exclusive` on direct and InpOut | Not measured: only ppdev can claim a port (`PPEXCL`) | Refused |
| `dll_path` on Linux | Not measured: it names a file that only Windows loads; nothing on Linux goes to the wrong port because of it | Ignored, as documented |
| A ppdev handle's `base_addr` | Not measured: ppdev never reads a base, and a guess reported as fact misleads | 0 ("not known") unless `/proc/sys/dev/parport` gives it |
| An empty desc: a fixed default (`/dev/parport0`, 0x378), or the only port listed | Not measured: a PCIe card is often `/dev/parport1` or 0xD010, so the default opened a missing port or, with two ports, maybe the other one ([The only port listed](#the-only-port-listed)) | The only port listed; none or several fail with each port found |
| direct with an empty desc: keep 0x378 | Not measured: as root, raw port I/O writes to whatever device owns a wrong base | Rejected: the bases in `/proc/sys/dev/parport` |
| ppdev and a port with no base | Not measured: ppdev opens the device; the base is for display | Counts |
| InpOut and an LPT name with no I/O range | Not measured: InpOut drives a base; a redirected printer (`net use LPT1:`) has none | Listed, does not count |
| The Windows base: the lowest allocated I/O range, or the first | Not measured: a PCIe card's ECP range can be below its SPP base. From the documentation; no card has been read | The first |
| The Windows lookup: link `cfgmgr32` and `advapi32`, or load them at run time | Not measured: the link line does not change | Load at run time from System32 |
| A 32-bit process on 64-bit Windows | Not measured: from Windows 8, the CfgMgr32 resource calls return `CR_CALL_NOT_IMPLEMENTED` under WOW64 | No base; the refusal says so (`IsWow64Process`) and asks for `desc.base_addr` |
| The data direction at open | Not measured: a port left in reverse mode by a previous client tri-states the data pins, so every trigger floats | Forced to forward on every backend |

### Decisions: calls and timing

| Option | Measured | Decision |
|---|---|---|
| A pulse width whose deadline passes `INT64_MAX`: refuse it, or saturate | Not measured: the plain sum overflowed into a past deadline and wrote the 0 at once. The contract refuses only a negative width ([A pulse without end](#a-pulse-without-end)) | Saturate: `ypar_pulse_async()` holds the value, `ypar_pulse()` waits without end |
| A refused DIRECT grant on the worker thread: report it as `async_write_failed` on the first trailing edge, or fail `ypar_open()` | Not measured: a late flag shows up trials after the open; the open is where the caller can act | Fail `ypar_open()`: the worker asks for its grant in `yrt_worker_desc.on_start` |
| The clock, waits and worker: copies in this header, or `ysp/rt.h`'s | Not measured: every ysp header times against one implementation | `ysp/rt.h`'s |
| Reads: a `uint8_t`, or the byte or a code | Not measured: a `uint8_t` shows a failure only as a message, which the caller has to clear and test around each read | 0..255 or a `YPAR_ERR_*` code |
| `ypar_get_status_bit()`: a `bool`, or 1, 0 or a code | Not measured: a status line is often a response input, and a failed read must not read as "not pressed" | 1, 0 or a code |
| The message | Not measured: a message cleared on entry to each call does not belong to a failure | Only `ypar_open()` clears it; every failing call writes it; the async worker sets `async_write_failed` |

## What the tests do not reach

- No port: no backend ran on a port, and nothing here measures a pulse.
- The Windows base lookup did not compile here (no Windows compiler on the
  Linux desktop). CI builds it with MSVC and MinGW and runs only the
  "none listed" path, as its runners have no port. On a machine with one
  port card, `tests/adapt/parallel_test.c` expects the open to reach
  `LoadLibrary` with a DLL that does not load. Until it runs on a Windows
  machine with a port, the base lookup is untested.
- The checks that reach the default device run only where
  `/dev/parport0` does not exist, because `PPCLAIM` blocks while another
  process holds the port; elsewhere the test prints a SKIP line. The
  direct opens run only when the user is not root. The Python and MEX
  tests skip their refusals where a real port could open (`/dev/parport0`,
  or an installed InpOut DLL).
- The MEX test did not run (no MATLAB license and no `mkoctfile` on the
  Linux desktop); its C file passed `gcc -fsyntax-only` against MATLAB
  R2024a's `mex.h`. It opens a port only with
  `YSP_PARALLEL_TEST_PORT=1`.
