# ysp/serial.h

ysp/serial.h is byte I/O over serial ports for trigger boxes, response
boxes and microcontroller boards. Windows uses the Win32 COM API with
overlapped I/O; Linux and macOS share a termios backend. The header
depends on `ysp/rt.h` for the clock, the waits, the scheduling ladder and
the deadline worker ([Depends on ysp/rt.h](#depends-on-ysprth)). The
header's top comment is the manual (sokol-style); this page records why
the API looks the way it does and what was measured.

What ran, and where:

- One board, a Teensy 4.0 with `firmware/ysp_echo`, on three machines:
  - Windows 11 Enterprise 10.0.26200, Intel Core i7-1360P laptop, over
    `usbser.sys` ([Results with the Teensy 4.0 echo
    board](#results-with-the-teensy-40-echo-board), [Pulses: onset and
    width](#pulses-onset-and-width)).
  - The Linux desktop: Debian 12, kernel 6.11.5-liquorix (PDS), Intel
    Core i5-14500, over `cdc_acm` ([Results on Linux](#results-on-linux),
    [Pulses on Linux](#pulses-on-linux)). The async worker ran on
    SCHED_FIFO 1 under an `rtprio` grant.
  - An Apple M2 Mac mini, macOS 27.0.1, over `AppleUSBACMData` ([macOS
    with the Teensy 4.0 echo board](#macos-with-the-teensy-40-echo-board)).
- Pseudo-terminal pairs: on Linux (socat or `tests/loopback/pty_pair.py`),
  a reader thread and a writer thread on one handle under ThreadSanitizer
  and under AddressSanitizer plus UndefinedBehaviorSanitizer; on the Mac
  ([macOS on a pseudo-terminal pair](#macos-on-a-pseudo-terminal-pair)).

Not measured: FTDI and other bridges, and RS-232. No machine here grants
SCHED_DEADLINE.

## Goals

- Byte I/O over serial ports for the devices used in psychophysics and
  neuroscience rigs: trigger boxes, response boxes, and DIY microcontroller
  boards.
- Same shape as `ysp/parallel.h`: one header plus the shared `ysp/rt.h`
  and no other dependency, a caller-owned handle, a zero-initialized
  `desc` for defaults, and a message string in the handle for setup
  errors.
- Honest timing. The header documents what USB-serial can and cannot do, and
  the API gives the caller the clock to bracket a write.
- Windows, Linux, and macOS. Labs use all three.

## Non-goals

- Protocol layers (XID, SRBox, STK). They belong in device-specific headers or
  in the experiment code, built on `yser_read` with `YSER_READ_ALL` and
  `yser_write`.
- Async reads, callbacks, or an event loop. A listener thread that blocks in
  `yser_read` is simpler and matches how experiment code is written;
  `yser_interrupt` exists so it can be stopped. The bindings' async readers
  are threads of the bindings, not of the header ([Bindings](#bindings)).
- Custom baud rates through `termios2`/`BOTHER` on Linux. The requested rate
  goes to the driver as given and `yser_open` fails if the driver rejects it;
  on Linux that means rates without a termios `B*` constant. macOS gets
  `IOSSIOSPEED` because the TriggerBox runs at 2 Mbaud and Darwin's termios
  stops at 230400. Windows accepts any `DCB.BaudRate` the driver can do.
- Runtime reconfiguration (`yser_reconfigure`). The devices that switch baud
  after a handshake are GPS receivers (u-blox `UBX-CFG-PRT`), cellular modems
  (`AT+IPR`), HC-05 Bluetooth modules in AT mode, and some bootloaders. None
  is in the target list, and close plus reopen with a new `desc` covers the
  rare case.
- Waiting on modem lines (`yser_wait_lines`). No target device signals on
  CTS/DSR; `yser_get_lines` polls and that is enough.

## Target devices

| Device | Transport | Needs from the API |
|---|---|---|
| Brain Products TriggerBox / TriggerBox Plus | FTDI, 2 Mbaud | `yser_write_byte`, `yser_pulse`; Plus times pulses itself; `IOSSIOSPEED` on macOS |
| BioSemi USB trigger interface | FTDI | `yser_write_byte`, `yser_pulse` |
| Cedrus c-pod, StimTracker, RB-x40 (XID) | FTDI, 115200 8N1 | `yser_write` commands, `YSER_READ_ALL` for 6-byte key reports, `yser_find_ports` by vid/pid/serial, `low_latency` |
| Black Box ToolKit TTL modules | FTDI | `yser_write_byte` |
| PST Serial Response Box | RS-232 / USB-serial, 19200 | `yser_read` polling, `yser_set_dtr` (some models power the lamps from DTR) |
| Current Designs fORP (serial mode) | USB-CDC | `yser_read` polling |
| Arduino / Teensy / RP2040 DIY boxes | USB-CDC or CH340 | `yser_read`, `yser_write`, `keep_dtr_on_close`, `yser_purge` |
| Legacy RS-232 hardware | UART | parity/stop-bit options, modem lines, `yser_send_break` |

## How the header works

### Depends on ysp/rt.h

The header has no timing code of its own. It includes `ysp/rt.h`: the
clock is `yrt_now_ns`, the pulse-width wait is `yrt_sleep_until`, the
reservation type is `yrt_sched_deadline`, the policy enum is `yrt_policy`,
and the async-pulse thread is a `yrt_worker`. It is a hard dependency, in
the `stb_truetype.h` / `stb_rect_pack.h` and `sokol_gfx_imgui.h` /
`sokol_gfx.h` sense: the user copies two files.

Three arguments, none of them tidiness.

- **Copies of the same code drift.** `ysp/parallel.h`, `ysp/serial.h` and
  the experiment code each had a monotonic clock, a spin, a sleep and an
  RT ladder. The header promises that a caller's timestamps and the
  library's deadlines share one base; with two copies of the conversion
  that is a claim about two pieces of code agreeing, and with one it is
  the same function call.
- **Bugs lived in one copy only.** This header's own copy busy-spun the
  whole pulse width of a blocking `yser_pulse` on
  `QueryPerformanceCounter`, where `ysp/parallel.h` spun only the last
  ~1.14 ms and slept the rest, and its worker spin could not see a
  replacement pulse or a close. Neither bug was findable in the other
  copies, because they were not in the other copies. One implementation
  is one place to fix and one place to measure.
- **One ladder is one place to test.** SCHED_DEADLINE was never granted on
  any machine here, and SCHED_FIFO only on the Linux desktop under an
  `rtprio` grant. `ysp/rt.h` has `examples/rt/jitter.c` pointed at it, and
  `yser_port.async_policy` reports the same rung, by the same name, as
  everything else in the collection.

What the user gives up is the single file. `ysp/serial.h` alone does not
compile, and the REQUIRES line at the top of the header, USAGE and
BUILDING all say so. That is the whole cost, and it is paid once at copy
time.

#### The writer mutex stays here

`yrt_worker` runs its callback **with its own lock released**. That is not an
oversight in `ysp/rt.h`, it is what makes the callback usable: the callback may
re-arm its own worker and may block, and a submit from another thread never
waits behind it. But this library's trailing byte is a write into a byte stream
that can block for up to `write_timeout_ns`, and the library's promise is that
exactly one thread writes the port at a time. Running the callback under the
worker's lock would buy that serialization and deadlock the first time a submit
raced a stalled write; a straight substitution of `yrt_worker` for a private
worker would quietly drop the guarantee instead.

The split: `ysp/rt.h` owns *when*, this header owns *who writes*. `yser__async`
holds one small writer mutex (a PI `pthread_mutex` where the platform has one,
a `CRITICAL_SECTION` on Windows), a state lock that is never held across
I/O, the onset queue, and the pending trailing byte, armed with the
deadline it is due at. Every writer-role write takes the mutex; a user write
disarms the pending byte, calls `yrt_worker_cancel` and writes; and the
callback takes the mutex, writes the queued onsets, arms the trailing byte,
and writes only what is still armed and due. Two places submit the
trailing deadline, both under the state lock: the callback, and
`yser_drain()` or `yser_send_break()` when they write the queued onsets
on the caller's thread and keep the trailing byte armed. So the last
submit always matches the state it was computed from.

The arm flag plus the deadline is the token, and it is checked at write time
rather than carried from submit time, because a `yrt_job_fn` receives the
same `ctx` for every job on a handle and cannot carry a per-job counter of its
own. That is the stronger test anyway. `yrt_worker_cancel`
covers the ordinary case, where the job has not left `ysp/rt.h`'s lock yet. It
cannot reach the window between the worker releasing that lock and the callback
acquiring the writer mutex, and in that window a user write may have disarmed
the byte (the callback must write nothing) or a new pulse may have armed a
different byte at a later deadline (the callback must leave it to its own
deadline). Asking "what is armed, and is it due?" answers both, and a flush
from `yrt_worker_close` writes whatever is armed at once, which is what
`yser_close` needs.

Lock order is writer mutex, then state lock, then `ysp/rt.h`'s lock; the
callback holds nothing of `ysp/rt.h`'s when it takes the first two, so the
cycle does not close.

#### The type aliases

`yser_sched_deadline` is a typedef of `yrt_sched_deadline` and
`yser_async_policy` of `yrt_policy`, with `YSER_ASYNC_*` and
`YSER_DEFAULT_RT_*` as aliases, so source that uses those names compiles.
The enumerators have `yrt_policy`'s numeric values, which include a macOS
time-constraint rung between `DEADLINE` and `FIFO`, and macOS
`async_policy` can report it. Anything that stores those integers is
rebuilt with the header, not relinked; the bindings are built from the
same tree.

### Return codes everywhere, a message only from yser_open

`yser_open` returns `bool` and writes `yser_error()`, which its own `memset`
clears on entry, as `ypar_` does. Everything else returns an `int`: a count or
a `YSER_LINE_*` mask, 0 for done, or a negative `YSER_ERR_*` code, and never
touches the string. `yser_strerror(code)` names a code.

A split by "setup" and "data path", which let `interrupt`, `purge`,
`send_break`, `set_dtr` and `set_rts` write the message, is wrong, and
the header's own shutdown recipe shows it: it calls `yser_interrupt` from the
main thread while the writer thread may be inside `yser_purge(YSER_PURGE_TX)`
or `yser_send_break`, and an RX purge on the reader races a break on the
writer. Two threads formatting into one 256-byte buffer is a data race under
C11 whether or not anyone reads the result, so the buffer belongs to the
one function that runs before any other thread exists (README,
Conventions, Errors: the second-thread exception).

The OS error number goes to the slot of the calling role: `rd_oserr` for the
reader, `wr_oserr` for the writer, `misc_oserr` for the any-role calls
(`interrupt`, `get_lines`, `set_dtr`, `set_rts`), which are documented as
one-at-a-time. `yser_get_lines` does not write `rd_oserr`: a writer thread
calling it would scribble over a failing reader's error number.
`yser_purge` writes the slot of the direction it was asked to purge.

`YSER_ERR_DISCONNECTED` is distinct from timeout (0) because a USB unplug
otherwise looks like silence: macOS `read()` returns 0 (EOF), Linux `poll()`
returns `POLLHUP` immediately, and a listener with a long timeout would spin
at 100% CPU on a dead port.

### Nanoseconds

The header follows the repository conventions (README.md, Conventions).
Every time a caller writes is an `int64_t` count of nanoseconds: the pulse
width (`yser_pulse()`, `yser_pulse_async()`), the read timeout
(`yser_read()`), the break duration (`yser_send_break()`) and
`yser_desc.write_timeout_ns`. The names say the unit, so a caller that sets
`write_timeout_ms` gets a compile error instead of a timeout one million
times too short.

- **The OS waits stay in milliseconds.** `COMMTIMEOUTS`, `poll()` and
  `select()` (as this header uses it) take whole milliseconds. The entry
  points convert once and round up, so a 0.5 ms timeout waits 1 ms instead
  of becoming a poll. The internal code keeps its millisecond deadlines.
- **`YSER_TIMEOUT_INFINITE` is -1.** Another negative read timeout polls, so
  a timeout computed as a deadline minus now does not block after the
  deadline. A negative `write_timeout_ns` other than -1 fails `yser_open()`
  with a message, and a negative width or break duration returns
  `YSER_ERR_ARG` before any write.
- **No microsecond clock of its own.** Callers bracket a write with
  `yrt_now_ns()`. A second name for one clock in a second unit is a way to
  mix units in a log.
- **The bindings use seconds**, as the Conventions require of every
  binding: `ysp-serial` has `now()`, `read(n, timeout)`, `write_timeout`,
  `pulse(on, off, width)`, `send_break(duration)` and the `rt_*`
  reservation in seconds, and `TIMEOUT_INFINITE` is `math.inf`. A negative
  time raises `ValueError` instead of polling. The Python write timeout
  refuses 0, because the C desc reads 0 as "1 s default" and a write
  cannot poll. The MEX `ysp_serial` has `now`, and `Inf` waits forever.

`YSER_VERSION_MAJOR`, `_MINOR`, `_PATCH` and `_STRING` are defined, as in
`ysp/rt.h`. The USAGE block zeroes the desc and sets fields, so it builds
as C99 and C++17.

### The wait call, per POSIX platform

Linux waits with `poll()`. macOS waits with `select()`, because Apple's
`poll(2)` still carries the note that it does not support devices, and every
descriptor this library waits on is one. pyserial makes the same split for the
same reason.

The alternative considered was keeping `poll()` on both and writing a note into
the header that a Mac should be checked first. It was rejected: a note does not
make a wait wake up. `poll()` risks a listener thread that never wakes or a
poll that reports nothing on a live port, which is a silent timing failure
rather than a loud one.

What `select()` gives up is the hangup bit: there is no `POLLHUP` equivalent,
and `exceptfds` means nothing on a tty. A dead port on Darwin surfaces instead
as a readable descriptor whose `read()` returns 0, or as `EIO`/`ENXIO` out of
`read()` or `write()`, both mapped to `YSER_ERR_DISCONNECTED`. On a
pseudo-terminal pair on the Mac, a master closed 200 ms into a 2 s read
gave `YSER_ERR_DISCONNECTED` at 204 ms ([macOS on a pseudo-terminal
pair](#macos-on-a-pseudo-terminal-pair)). What it
costs is `FD_SETSIZE`: `select()` cannot name a descriptor at or above it, so
`yser_open()` refuses such a port on Darwin with a message instead of writing
past an `fd_set`. Both waits sit behind one `yser__wait()` helper, so the
reader and the writer have one shape and only the wait call differs.

`read() == 0` is read as a hangup only because the wait reported the
descriptor readable first. Ungated it would be ambiguous: with `VMIN = 0` and
`VTIME = 0`, which is how this library configures the line, Linux `n_tty`
returns 0 for "nothing buffered" as well.

### Interrupt

`yser_interrupt(p)` wakes a `yser_read` blocked on another thread, which
returns `YSER_ERR_INTERRUPTED`. Every experiment shuts down, so every
listener thread needs this. A self-pipe on POSIX (added to the reader's
`poll` set) and a manual-reset event on Windows (waited on next to the
overlapped read's event). `yser_close` also interrupts, but the caller must
join the listener before closing: closing a descriptor another thread is
using is undefined on POSIX.

The wake is **latched**, not dropped. An interrupt with nobody waiting
that is a no-op means clearing the event or draining the pipe at the top
of every read, and then the documented shutdown sequence deadlocks
whenever the interrupt lands while the listener is between two reads of a
`YSER_READ_ALL` loop, or just before its next
`yser_read(YSER_TIMEOUT_INFINITE)`. So the wake stays pending until one read
consumes it, and several interrupts collapse into one. The cost is that a
handle interrupted while idle returns `YSER_ERR_INTERRUPTED` from its next
read, and shutdown is the only documented use of the call.

### Read model

`yser_read(p, buf, cap, timeout_ns, flags)` with `YSER_READ_ANY` returns
when at least one byte is available, with everything buffered at that moment.
`timeout_ns = 0` polls, `YSER_TIMEOUT_INFINITE` (-1) blocks. This is the pyserial
`timeout` model reduced to one call with a per-call timeout instead of
port-level state, so a frame loop can poll with 0 and a listener thread can
block, on the same handle, without reconfiguring the port.

A negative return discards the count. `YSER_READ_ALL` interrupted or
disconnected part way through a frame returns the code, and the bytes already
in the caller's buffer are neither counted nor reported: a half frame is not
usable, and `yser_interrupt` means shutdown, not "give me what you have". A
caller who wants partial input loops on `YSER_READ_ANY` instead.

On Windows the `YSER_READ_ALL` loop pays one `SetCommTimeouts` per iteration,
because the remaining time shrinks each time and `rd_timeout_applied_ms` only
elides repeated identical timeouts. That cache is there for `YSER_READ_ANY`,
which is the hot path: a frame loop polling with timeout 0, or a listener
blocking on one fixed timeout, sets the timeouts once and never again.

`YSER_READ_ALL` keeps reading until `cap` bytes or the total timeout, for
framed protocols. It is a flag rather than a separate `yser_read_exact`
because both modes share every argument and the caller's error handling; the
loop is platform-independent and sits over the per-platform `yser__read_some`
primitive. The first read always happens, so `YSER_READ_ALL` with timeout 0
still collects what is buffered.

### The clock before the read

A wait that looks at a result and then reads the clock fails under a
stall: if the OS stops the caller between the two, the clock read comes
after the deadline, and the wait gives up on a result that came during the
stall. ysp/eye.h found this order in its own waits. Here it would hit two
loops:

- `yser_read()` with `YSER_READ_ALL`: a short read, then the clock. The
  call returns short, though the rest of the frame came in the stall.
- The POSIX timed write (`yser_write()`, the async worker's writes): a
  write that the full buffer refused, then the clock. The call returns
  short, though the stall made room.

So both loops read the clock first, then read or write, and test the
deadline with the clock read before the call. A stall after the call then
moves only the next clock read, and the next call sees what came in the
stall. A clock past the deadline gets one more read, or one more wait for
room, with a timeout of 0, which returns at once; on Windows that read is
the `YSER_READ_ANY` read with timeout 0: what is buffered. The write reads
the clock at the start, then after each wait for room, so its clock can be
older than some successful writes, never newer; an older clock can only
give one more wait, which returns at once when there is no room. The cost
is unchanged: one clock read per read for `YSER_READ_ALL`, one per wait for
room for the write, and none after the start for a write that the buffer
takes at once.

`test_wait_stall` in `tests/adapt/serial_test.c` stalls the caller at a
clock read through a test-only seam (`YSER__NOW_NS`). The `YSER_READ_ALL`
case: the master writes 3 bytes; the stall comes at the first clock read
after the port's input is empty (the first read took the 3 bytes); in the
stall the master writes 3 more, and the clock passes the 50 ms deadline.
The read must return 6. The write case: a 1 MB write, more than any
pseudo-terminal buffer (13824 to 15872 bytes on the Linux desktop; macOS
clamps its buffer to 2048 bytes), so a write fails with `EAGAIN` in the call
on any system and at any load. The stall comes at the first clock read
after that failure; in the stall the master reads for 80 ms, which usually
takes all the bytes the write took before the stall. The write must return
more than the stall read: a write that stops at the deadline usually
returns exactly that count. On Linux the bytes reach the master through a
kernel work item, so under extreme load some can still be on the way when
the stall ends. That can only let the wrong order pass; the write of the
clock-first code still returns more than the stall read, so the test does
not depend on the buffer's size or on the load. On the Linux desktop
(Intel Core i5-14500, 20 threads) it passed at 40 runs in parallel, also
with 20 CPU-bound processes beside it (load average 11.5), and one at a
time. It needs a pseudo-terminal, so it does not run on Windows, and it
has not run on macOS.

One loop keeps the clock after the call: the Windows read's resume after a
purge aborts it (`ERROR_OPERATION_ABORTED` with no bytes, the port alive). It
reads the clock after the aborted read and returns 0 if the deadline has
passed. A stall there can return 0 for bytes that came in the stall. It
stays because the path is rare (only a `yser_purge(YSER_PURGE_RX)` on the
reading thread gets there), and because a last look there is a second
read with new timeouts on a path that nothing builds or runs here.

### Windows read implementation

pyserial's `COMMTIMEOUTS` model, not `WaitCommEvent`. `EV_RXCHAR` is latched
only after `SetCommMask`, so a byte landing between "is the buffer empty?"
and the event arm is missed until the next byte, which for a one-byte
response is a full timeout late. FTDI and CH34x VCP drivers are also known to
misbehave with `WaitCommEvent` plus `CancelIo`. `{ReadIntervalTimeout =
MAXDWORD, ReadTotalTimeoutMultiplier = MAXDWORD, ReadTotalTimeoutConstant =
timeout}` gives "buffered bytes now, else the first byte within `timeout`"
in one `ReadFile`. The constant may not be `MAXDWORD`, so infinite waits loop
on `0x7FFFFFFF`. `SetCommTimeouts` is port-global, so the reader rewrites the
whole struct with the writer's constant preserved, and only when the timeout
changed (`rd_timeout_applied_ms`).

The `OVERLAPPED` structures live in the handle (`rd_ovl`, `wr_ovl`), never
on the stack: a canceled read that is not reaped with
`GetOverlappedResult(TRUE)` would complete into a dead frame.

An aborted read that carried no bytes does not end the call. `yser_interrupt`
is checked at the top of every iteration, and a vanished device is asked about
with `ClearCommError`, so an abort that is neither can only be this thread's own
`yser_purge(YSER_PURGE_RX)`. Returning 0 there would end a
`YSER_TIMEOUT_INFINITE` read with no data, no interrupt and no disconnect,
which the header promises cannot happen, and would read as a deadline to the
`YSER_READ_ALL` loop. The read instead resumes, against an absolute deadline
taken on entry so a finite timeout is not restarted by the abort.

A failed `SetCommTimeouts` maps through the same disconnect test as everything
else. It is where a reader on an unplugged port often fails first, and a
`YSER_ERR_IO` there would hide the unplug.

On the write side, only `ERROR_OPERATION_ABORTED` on a live port is reported as
a short count. Every other failure of `GetOverlappedResult` is an error code:
a short count is how `yser_write` signals its timeout, so a driver error
returned that way is indistinguishable from "the device is slow", and the
documented response to a short count is to send the rest again.

### Write model

`yser_write` blocks until the driver accepted every byte or `write_timeout_ns`
elapsed, and returns the count accepted; a short count is the timeout signal,
not an error code. The timeout is port-level (in `desc`) because a trigger
write should never wait on a policy decision at the call site; the 1 s
default is long enough that only a wedged device hits it. Zero in `desc`
means default, as everywhere in this collection, so the smallest configurable
write timeout is 1 ms; a fail-fast write is not a use case for any target
device. `yser_drain` is separate because draining on every write would add a
round trip to the bridge chip per trigger.

### Pulse

`yser_pulse(p, on, off, width_ns)` takes both bytes because `0x00` is the idle
byte for latching boxes (TriggerBox, BioSemi, DIY) and a protocol byte for
XID. It is blocking and sleeps the width, spinning only the tail; the
header says to prefer device-timed pulses.

The width runs from the START of the onset write, and the trailing write
waits for `max(t_start + width, t_return + min_hold)`
(`yser_pulse_off_at_ns()`). A width from the onset write's return, "so the
width does not include that write's own cost", is wrong over USB: the
byte reaches the device during the write, not after it (on the Teensy 4.0
under `usbser.sys`, a byte write took 423 us median and its byte arrived
179 us after the call started), so every pulse was +0.34 to +0.42 ms long
at the device, and the spread of the write's return (about 0.4 ms, p5 to
p95) became the spread of the width. [Pulses: onset and
width](#pulses-onset-and-width) has the numbers of both rules. `min_hold`
(`desc.min_hold_ns`, default 0.25 ms) is the floor for a width shorter
than the onset write, or for an onset write that stalls: without it, a
stalled write could put both bytes into one USB packet, and the device
would see a pulse of 0 us. It is a desc field and not a constant because
the right value depends on the receiver's sampling period, which only the
caller knows.

#### A pulse without end

`yser_pulse_off_at_ns()` adds the width to the start and the hold to the
return. Neither has an upper bound, so the plain sums of a width near
`INT64_MAX` overflow (undefined behavior in C) into a deadline in the past,
and `off` would come at once. Both sums saturate at `INT64_MAX`:
`yser_pulse()` waits without end and `yser_pulse_async()` holds `on` until
the next write, as asked. The contract refuses only a negative width.
`tests/adapt/device_test.c` calls the function with both widths and runs
host-timed pulses of `INT64_MAX` through ysp/device.h on a simulated
trigger box (MSVC, MinGW-w64, WSL2 gcc with ASan and UBSan). The other
sums of a clock and a duration in this header add `uint64_t` microseconds
of an `int` timeout, and cannot overflow.

### Async pulse

`yser_pulse_async(p, on, off, width_ns)` queues the pulse and returns; a
worker thread the library owns writes `on`, then `off` at the deadline
`yser_pulse` would use. A call that writes `on` itself and hands only
`off` to the worker costs the caller a driver write (462 us median on the
Teensy 4.0 under `usbser.sys`). The thread is a `yrt_worker`,
so the ladder, the ready handshake that makes `yser_port.async_policy` final
when `yser_open` returns, the one-pending-job rule, the deadline wait with its
spin tail and the flush on stop are all `ysp/rt.h`'s, and `yser_open` validates
`desc.sched` with `yrt_sched_normalize` before any OS call. What stays here
is the writer mutex and the armed trailing byte; see
[Depends on ysp/rt.h](#depends-on-ysprth). The shape mirrors
`ypar_pulse_async`: the worker starts in `yser_open`, so the policy is final
before the first trial and no trial pays for thread creation.

The design, and why:

- **The call only queues.** It takes a short state lock that no thread
  holds across I/O, puts `on` in a 16-byte queue, and submits a job due now
  when the queue goes from empty to one. No write, no allocation. A full
  queue returns 0 and queues nothing, as a timed-out write does.
- **Two locks.** The writer mutex serializes every write on the
  stream and is held across I/O. If the call took it, it would wait for any
  worker write in progress (up to a write's 0.4 to 0.8 ms on the Teensy),
  which is the cost the queue removes.
- **Order is the order of the calls.** The worker writes queued onsets
  oldest first, in one write. Every other writer-role call takes the writer
  mutex and writes the queued onsets before its own bytes: `yser_write` and
  `yser_pulse` then disarm the trailing byte, `yser_drain` and
  `yser_send_break` keep it, and `yser_purge(YSER_PURGE_TX)` discards the
  queued onsets, which never reached the driver.
- **The deadline is the worker's, not the caller's.** The width runs from
  the start of the worker's onset write, not from the call. The wake comes
  before the onset reaches the device, so counting it would shorten the
  pulse at the device by the wake latency and add the wake's jitter to the
  width. The onset is later than a synchronous write's by that wake; the
  width is not.
- **Failures are reported late.** The call that queued a pulse has already
  returned when the worker's write fails. The next `yser_pulse_async`
  returns the failure, once, and queues nothing: a negative code, or 0 for
  a timed-out write. `ysp/parallel.h` sets a sticky flag instead
  (`async_write_failed`); a return code fits this header's rule that a
  second thread's call reports through its return, not through the handle.

Two arguments against the call were wrong. "A worker buys nothing
measurable over USB" confused a floor with a budget: frame quantization
(1 ms full-speed, 125 us high-speed) is the least jitter the transport can
have, while OS scheduling and driver batching add a tail on top of it, and
on Windows that tail is reported to be much larger than a frame. An
elevated-priority thread removes the part that is ours to remove. The
second argument, that the lock would serialize the trigger thread behind a
user write, is a real cost but not a reason to have no call: the alternative
is `yser_pulse`, which does not serialize the trigger thread behind a write,
it stops it dead for the whole width. The point of the call was never
trailing-edge precision alone; it is that the caller gets its thread back.

What is genuinely different from the parallel port is that the trailing edge
is a stream write, not an `outb`, so it can block. That makes the worker a
second writer rather than an invisible helper, and it is documented as one:
every writer-role write takes the writer mutex (PI `pthread_mutex` where the
platform has one, critical section on Windows), the worker reports failures
through `wr_oserr` like any writer, and if a stalled device blocks one of them
the other waits for up to
`write_timeout_ns`. `ysp/parallel.h` does not pay that because `outb` cannot
block. The alternative, giving the worker its own queue and never blocking a
user write, would reorder bytes on a stream where order is the protocol.

Two behaviors are about correctness, not convenience. A plain `yser_write`
/ `yser_write_byte` / `yser_pulse` while a pulse is pending cancels the
pending trailing byte, because a write means "hold this" and a stale `off`
would undo it a few milliseconds later; the arm token keeps that promise
as well as `yrt_worker_cancel`, because a cancel cannot reach a job the
worker has already dispatched. And
`yser_close` stops the worker before it closes anything, which makes the
worker write a pending `off` at once instead of waiting out the width, so a
latching box is never left holding a trigger code. On Windows the worker
carries its own `OVERLAPPED` and event (`pa_ovl`, `pa_event`): a transfer is
reaped by the thread that started it, so it never borrows the user writer's.

That flush is not free: it runs with the worker's lock held and `yser_close`
is blocked in the join behind it, so "at once" is a statement about the
deadline, not about the call returning. It is bounded by a fixed 50 ms rather
than by `write_timeout_ns`, which a trigger sender may well have set to a
second or to `YSER_TIMEOUT_INFINITE`; a close that hangs forever on a wedged
device is worse than a trailing byte that never lands. A healthy device takes
one byte in microseconds, so the bound only ever fires on a device that is
already lost, and the loopback check of this path measures a few hundred
microseconds. The header states the 50 ms, because a promise of "at once" that
is really "up to `write_timeout_ns`" is the kind of claim this collection must
not make.

The worker's sub-millisecond spin must re-check the quit flag and the job
queue; a private copy of the worker in this header did not, which is one
of the reasons there is one worker for the whole collection. `ysp/rt.h`'s
loop re-evaluates after every spin and documents the race that remains: a
submit or a cancel issued inside the final spin window is seen after the
spin, not during, so a replacement pulse can be late by up to the spin
window. That window is `YRT_DEFAULT_SPIN_NS`, wider on Windows (about
1.2 ms) than on Linux and macOS (200 us), for the reasons `ysp/rt.h`'s
WAITS section gives.

### RTS on Windows

Windows' `usbser.sys` records an RTS change without sending it to a USB
CDC device; it sends the line state, both bits, only with a DTR request
([RTS on usbser.sys](#rts-on-usbsersys)). So on that driver
`yser_set_rts` sets RTS, then sets DTR again to the level
`IOCTL_SERIAL_GET_DTRRTS` reports. `yser_set_dtr` needs nothing: its
request carries RTS too.

The second request goes to `usbser.sys` only. `yser_open` reads the
driver service (`SPDRP_SERVICE`) of the port's device node, found by its
`PortName` in the same `GUID_DEVINTERFACE_COMPORT` walk that
`yser_list_ports` does, once, after `CreateFile` succeeded. The result is
`yser_port.driver` and the flag `yser_port.rts_via_dtr`, so `yser_set_rts`
tests a flag: no enumeration, no allocation and no extra system call per
call. The service name is the driver, not a product: every CDC device that
Windows binds to its in-box class driver reports `usbser`, whatever its
vid and pid. A port that SetupAPI does not list (com0com and other virtual
pairs may not register the COM port interface) gets `driver` `""` and no
second request. On Linux and macOS `driver` is `""` and the flag is
false: `cdc_acm` sends SET_CONTROL_LINE_STATE with both bits for every
modem-line ioctl (`acm_tty_tiocmset` in `drivers/usb/class/cdc-acm.c`), and
`AppleUSBACMData` sends an RTS change by itself.

### Timing statement

The header states the USB latency budget up front so users do not treat a
serial pulse as a parallel-port pulse. Its TIMING section gives the onset
and width measured on each machine ([Pulses: onset and
width](#pulses-onset-and-width), [Pulses on Linux](#pulses-on-linux),
[macOS with the Teensy 4.0 echo
board](#macos-with-the-teensy-40-echo-board)), says which setups are not
measured, and keeps the FTDI latency timer (16 ms by default) for device
to host. An unmeasured "about 1 ms" host to device, and "widths below a
few milliseconds are unreliable", are not in it: the measured numbers are.
"Take your timestamp after the write" is a guess; the header says to
bracket the call with `yrt_now_ns()` and record both sides, and to measure
the offset to the physical edge once with a scope.

### Threading

One reader thread plus one writer thread per handle, with each function's
role stated in the header (purge RX is reader-side because on Windows
`PurgeComm` aborts an in-flight overlapped read). On POSIX the promise is
free. On Windows it requires `FILE_FLAG_OVERLAPPED` with one `OVERLAPPED`
per direction; synchronous handles serialize all I/O and a blocking read
would stall a trigger write.

Nothing in the library writes shared mutable state except the three
`*_oserr` slots, one per role, and each field of the handle has exactly one
writer once `yser_open` has returned. That is the whole reason the reader and
the writer need no lock between them, and it is why the error message belongs
to `yser_open` alone.

The async-pulse worker is the one exception, and it is a writer, not a third
role: it shares the writer's `wr_oserr` and every writer-role write is
serialized under its lock. See [Async pulse](#async-pulse). A reader is
never blocked by it, which is what matters for a listener thread.

### Disconnect mapping

A USB unplug must never look like silence. Windows: `ERROR_ACCESS_DENIED`,
`ERROR_BAD_COMMAND`, `ERROR_DEVICE_NOT_CONNECTED`, `ERROR_GEN_FAILURE`,
`ERROR_NOT_READY`, `ERROR_INVALID_HANDLE` and `ERROR_DEVICE_REMOVED` from a
started or completed overlapped I/O all become `YSER_ERR_DISCONNECTED`.
`ERROR_OPERATION_ABORTED` is ambiguous, because `yser_purge` aborts a pending
transfer with the same code, so the implementation asks `ClearCommError`
whether the port is still there. On a dead port it is a disconnect. On a live
one it was this thread's own purge, because `YSER_PURGE_RX` is a reader-role
call and `YSER_PURGE_TX` a writer-role one: the thread that could have aborted
this transfer is the thread that is in it. A read then resumes its wait rather
than reporting 0, and a write reports what got through, which is the only place
in the write path where a short count is not a timeout. An aborted transfer
still returns any bytes it moved, because `serial.sys` fills in the count even
on a canceled IRP; the interrupted path and the completed-then-aborted path
keep them on the same terms.

One Windows failure mode has no clean mapping: some VCP drivers never complete
a `ReadFile` that was pending when the device was unplugged. The read does not
fail, it simply never returns, and no timeout applies because the total
timeout is only armed while the driver is alive. `yser_interrupt` is the only
thing that ends such a wait, which is another reason the shutdown recipe does
not depend on the listener noticing a disconnect. POSIX: `POLLHUP`, `POLLERR`
and `POLLNVAL` from `poll`, `read() == 0`, and `EIO`, `ENXIO`, `ENODEV`,
`EPIPE`. Readability is examined before the hangup so bytes that arrived before
it are still delivered; a Linux pty discards them at master close anyway, but a
USB-serial driver need not. macOS has no hangup bit at all, because it waits
with `select()`; see [The wait call, per POSIX
platform](#the-wait-call-per-posix-platform).

### Enumeration, per platform

Windows: SetupAPI over `GUID_DEVINTERFACE_COMPORT` (not the Ports device
class, which also holds LPT), the openable name from `PortName` in the
device's registry key, vid/pid parsed out of `SPDRP_HARDWAREID`, and the
serial number out of the device instance id. Instance ids come in three
shapes and only one of them holds a serial number: a tail containing an
ampersand is path-derived (`5&2c7b7f6&0&2`) and is not a serial, and an
`FTDIBUS` id carries the serial plus a trailing port letter, which becomes
`location` because FT2232 and FT4232 channels differ only in that letter.
Otherwise `location` is `SPDRP_LOCATION_INFORMATION`
(`Port_#0003.Hub_#0001`). `driver` is `SPDRP_SERVICE`, the
name of the driver service that runs the port (`usbser`, `FTDIBUS`,
`silabser`, `Serial`); `yser_open` reads the same property for its own port
([RTS on Windows](#rts-on-windows)). Linux and macOS leave it
`""`.

That leaves one gap on Windows: two FTDI cables with blank EEPROMs both report
serial `""` and location `"A"`, because the port letter wins the field, and
nothing in the SetupAPI properties of the COM device says which USB port they
are in. Telling them apart needs the cfgmgr32 parent walk
(`CM_Get_Parent` up to the hub, then that device's location), which is more
machinery than this is worth until a lab hits it. Until then: label the
cables, write serial numbers into the EEPROMs with FT_Prog, or unplug one and
see which port name disappears. Linux has no such gap, because the sysfs walk
reaches the real USB device either way.

Both platforms enumerate into a scratch list, sort it, and only then copy out
the first `max` entries. Filling the caller's array as ports are met and
sorting afterwards would hand a caller with a four-entry array whichever four
ports the directory or SetupAPI happened to yield first, which is neither the
first four in any order the user can predict nor stable between calls. The
sort is a natural compare on digit runs, so `COM3` precedes `COM10` and
`ttyUSB2` precedes `ttyUSB10`.

Linux: `/sys/class/tty/*` entries that have a `device` link, walking toward
the root for `idVendor`, `idProduct`, `serial`, `manufacturer` and `product`,
and taking `location` from the USB interface directory (`1-1.4:1.0`).
Entries whose `type` attribute reads 0 are dropped: the 8250 driver registers
every port the chipset could have, and a stock machine otherwise lists eight
`/dev/ttyS*` that cannot be opened. That is a narrower filter than
pyserial's, which drops everything on the `platform` bus and so also hides a
real ISA UART, and it survives the newer kernels that moved these devices to
the `serial-base` bus.

macOS: `/dev/cu.*` names only, with no USB fields. IOKit
(`kIOSerialBSDServiceValue`, walking up to `IOUSBHostDevice`) is the way to
get them, but it would put `-framework IOKit -framework CoreFoundation` on
every translation unit that defines the implementation, which is a real
dependency in exchange for a setup-time convenience, in a collection whose
rule is nothing beyond the OS. The node names carry the FTDI serial number
anyway, so `yser_port_filter.name` covers the common case. Revisit if a lab
needs vid/pid matching on a Mac.

### Discovery by filter

`yser_find_ports(filter, out, max)` takes a `yser_port_filter` whose zero or
NULL fields match anything. It keeps the out/max/return contract of
`yser_list_ports` instead of returning one match, because two identical boxes
on one rig is a real configuration and the caller should see both.
`yser_port_info.location` exists because FTDI multi-port bridges share one
serial number across ports, serial-less devices get path-derived instance ids
on Windows, and Cedrus ships the FTDI default vid/pid, so vid/pid alone
matches every FTDI cable on the rig. Serial comparison is case-insensitive
because Windows uppercases instance ids.

### Defaults and DTR

115200 8N1, no flow control, 1 s write timeout, DTR and RTS asserted on open.
These are the pyserial defaults, which every device vendor's example code
assumes. `desc.device` is the only required field because there is no sane
default port name on any platform.

`keep_dtr_on_close` (clear `HUPCL`) is the real fix for Arduino-class boxes
that reset on the DTR edge: the next open then sees no edge. `dtr_low_on_open`
cannot do that job on Linux at all, and the header says so rather than
calling it best effort: the kernel raises DTR and RTS inside `open()` itself,
`O_NONBLOCK` included, so by the time any user code runs the edge is already
on the wire and the option only drops the line again afterwards.

`keep_dtr_on_close` is POSIX-only. The Windows serial driver drops DTR
inside `CloseHandle` whatever `DCB.fDtrControl` says, and there is no
supported way to stop it. A Windows user who must not reset the box
between sessions has to keep the handle open. The header says so.

### Low latency

`desc.low_latency` is a request, not a requirement, and `yser_port.low_latency`
reports the outcome. Only Linux can honor it at runtime (`ASYNC_LOW_LATENCY`
through `TIOCSSERIAL`, which `ftdi_sio` maps to a 1 ms latency timer). The
header tells Windows and macOS users where the setting actually lives.

The outcome is read back rather than inferred from the ioctl. `cdc_acm`
implements `TIOCSSERIAL`, accepts the flag and does nothing with it, so a
ttyACM device would otherwise report `low_latency = true` while still holding
bytes: a false claim about timing, which is the one thing this collection must
not do. `yser_open` therefore reads
`/sys/bus/usb-serial/devices/<tty>/latency_timer` afterwards and only reports
success when the timer really is 1 ms. `<tty>` is the basename of the device
after `realpath()`, not of `desc.device`: the header tells experiments to open
the stable `/dev/serial/by-id/usb-..._-if00-port0` symlinks, whose basenames
match nothing in sysfs, so without resolving the name first the attribute
never opens and `low_latency` reads false on exactly the FTDI devices whose
timer `ftdi_sio` has just programmed. A fixed `PATH_MAX` buffer, because `yser_open`
allocates nothing the caller did not ask for. An unreadable attribute still
leaves `low_latency` false, which is the honest answer for `cdc_acm` and for
every non-USB port. That file is also the supported way to
set it for good, from udev, which survives a re-plug and needs no privilege in
the experiment:

```
SUBSYSTEM=="usb-serial", DRIVER=="ftdi_sio", ATTR{latency_timer}="1"
```

### Exclusive on macOS

`TIOCEXCL` alone let a second open of a macOS pseudo-terminal through: the
ioctl succeeds on the slave, and a second `open()` still succeeds. On Linux
the same ioctl refuses the second open. What each macOS serial driver does
is not known here, so on macOS `desc.exclusive` also takes
`flock(fd, LOCK_EX | LOCK_NB)` after `TIOCEXCL`, and `EWOULDBLOCK` fails
`yser_open()` with "`<port>` is open with exclusive in another handle or
process". The lock refuses every opener that also locks (this header,
pyserial's `exclusive=True`, which does the same) on any driver.
`TIOCEXCL` stays for openers that do not lock, where the driver honors it.
Another `flock()` error is ignored, so a device whose file system cannot
lock still opens. The lock belongs to the open file, so the descriptor's
close at `yser_close()` releases it. The TX-to-RX loopback, which opens
one name twice, does so without `exclusive`.

On the Teensy 4.0 over `AppleUSBACMData`, `TIOCEXCL` itself refuses a
second open with `EBUSY`, also an open without `exclusive`, so the lock is
not needed there; it stays for drivers and pseudo-terminals that let the
open through ([Functional checks](#functional-checks)).

### The release of exclusive mode

`TIOCEXCL` sets a flag on the tty, not on the descriptor. Linux clears the
flag only at the tty's last close. When another descriptor keeps the tty
open, the flag stays after the close, and every later `open()` of the port
fails with `EBUSY`. The other descriptor can be a pseudo-terminal's master
or a second process that opened the port before (ModemManager probes USB
CDC devices). CI's Linux runners showed it: `tests/adapt/serial_test.c`
failed "an exclusive open after the close" with `open(/dev/pts/0): Device
or resource busy`. macOS let that reopen through. Root may reopen an
exclusive tty, so the defect does not show as root.

So `yser_close()` calls `ioctl(TIOCNXCL)` before it closes the descriptor,
and a failed `yser_open()` does the same: the handle that set the mode
clears it, and a port that closed is free again, as the `exclusive`
field's comment says. Only a handle that set the mode clears it:
`yser_port.exclusive` is true after `TIOCEXCL` (and on macOS the
`flock()`) succeeded. On macOS a refused `flock()` means that another
handle holds the port, and that handle's mode must stay. Linux's
`TIOCGEXCL` is not used: it reads the tty's flag, so a handle without
`exclusive` would clear the mode of another handle.

### Reopening an open handle

`yser_open` starts by zeroing the handle, which is also what clears the message
buffer. On a handle that still owns a port that zeroing drops the descriptor or
`HANDLE` and orphans the worker thread, with nothing left to close either with.
One test of `is_open` before the `memset` turns that into a message and a
`false`. It is not a general safety net, because the contract is "zeroed or
closed" in both directions and an uninitialized handle has no valid flag to
read; it catches the mistake that is actually made, which is reopening a handle
the caller forgot to close. The repository's own example and loopback test had
to zero their stack handles for this check, which is the argument for the
check rather than against it.

`YSER_API` is on the definitions as well as the declarations, the sokol
convention. With the keyword on the declarations alone, `-DYSER_API=static`
does not give a caller a private copy of the library; it gives a compile error,
because the definitions are still external.

### Handle layout

Hot fields first (`is_open`, descriptor or handle, events, per-direction OS
error, write timeout), effective settings next, the string buffers last
(`driver`, `device`, `error`), so the read and write paths do
not straddle 416 bytes of text. Platform
fields are public, as in `ysp/parallel.h`, for inspection rather than for
writing; the implementation needed no field the specification did not already
declare. The `yrt_worker` handle is not one of them: it sits in the
heap-allocated `yser__async` block that `yser_open` already allocates, not in
`yser_port`, so the public handle the bindings mirror does not grow half a
kilobyte of opaque OS storage and its size does not depend on whether the build
has threads. Nothing allocates on a read, write or pulse path either way.
`yser_port.exclusive` fills former padding: on arm64 the size (528 bytes)
and the offsets of `sched`, `driver` and `error` are those of the layout
without it. `ysp/device.h` embeds `yser_port`.

The Linux feature-test macro is `_DEFAULT_SOURCE`, not `_POSIX_C_SOURCE`:
glibc hides `CRTSCTS`, `CMSPAR` and every `B*` rate above 38400 behind
`__USE_MISC`, and an explicit `_POSIX_C_SOURCE` switches `__USE_MISC` off for
the whole translation unit. Both this header and `ysp/rt.h` ask for the same
macro, on their first include, and both stand down when any of
`_DEFAULT_SOURCE`, `_GNU_SOURCE`, `_POSIX_C_SOURCE` or `_XOPEN_SOURCE` is
already set. The include order between them therefore does not matter. The one
rule that remains is the rule for any system header: an implementation file
that includes other system headers first defines `_DEFAULT_SOURCE` itself.

A translation unit that defines both `YSP_SERIAL_IMPLEMENTATION` and
`YSP_RT_IMPLEMENTATION` compiles and links in either include order, as C11
and as C++17, because `ysp/rt.h`'s implementation block guards itself. The
`ysp/rt.h`-first order needs no `_DEFAULT_SOURCE` of its own: `ysp/rt.h`
sets it on its first include, implementation or not, so `CRTSCTS` and
`realpath` are there when `ysp/serial.h` is compiled afterwards.

## Bindings

- `bindings/python/ysp_serial/`: distribution `ysp-serial`, module
  `ysp.serial` (a PEP 420 namespace package shared with `ysp-parallel`),
  Limited API 0x03080000, one `ysp/serial.abi3.so`. A heap-type `Port` built
  with `PyType_FromSpec`, constructed with keywords that mirror `yser_desc`
  (`device` required; `baud`, `data_bits`, `parity`, `stop_bits`, `flow`,
  `write_timeout`, `exclusive`, `low_latency`, `dtr_low_on_open`,
  `rts_low_on_open`, `keep_dtr_on_close`, `rt_runtime`, `rt_deadline`,
  `rt_period`). Every time is seconds. Methods:
  `read(n, timeout, all=False) -> bytes`, `write(data) -> int`,
  `write_byte(value) -> int`, `pulse(on, off, width)`,
  `pulse_async(on, off, width)`, `available()`, `drain()`,
  `purge(rx=True, tx=False)`, `interrupt()`, `set_dtr(on)`, `set_rts(on)`,
  `get_lines()`, `send_break(duration)`, `close()`, the async reader
  (`async_start()`, `async_read()`, `async_wait()`, `async_stop()`,
  `async_stats`) and the context-manager pair. Read-only properties for
  the effective settings, `sched`, `async_policy`, `driver`,
  `rts_via_dtr` and the three `*_oserr` slots. Module level: `now()`,
  `list_ports()`, `find_ports(vid=0,
  pid=0, serial_number=None, location=None, description=None, name=None)`,
  the classes `Parity`, `Flow` and `Line` (see [Enums](#enums)), and the
  constants `TIMEOUT_INFINITE` and `DEFAULT_*`. Errors are `Error` with
  `Disconnected`, `Interrupted` and `Closed` derived from it, carrying the
  `yser_strerror()` text and the OS error of the failing role. `read`,
  `write`, `drain`, `pulse`, `send_break` and `pulse_async`'s onset release
  the GIL. The one-reader-one-writer rule and the interrupt-join-close
  shutdown recipe are in its README; Python threads can otherwise `close()`
  mid-read.
- `bindings/mex/ysp_serial.c`: command dispatch (`list`, `find`, `open`,
  `write`, `writebyte`, `read`, `available`, `drain`, `purge`, `interrupt`,
  `pulse`, `pulseasync`, `setdtr`, `setrts`, `lines`, `break`, `info`,
  `async_start`, `async_read`, `async_stop`, `version`, `close`), uint64
  handles in a table that `mexAtExit` drains, and negative codes raised as
  `error()` with the identifier `ysp_serial:<code name>`. Picked up by the
  `build.m` of the MEX bindings; no platform gate, because the header
  supports all three.

### The async readers

Both bindings have an async reader, and it is a thread of the binding, not
of the header. MATLAB has one interpreter thread, so a line can be stamped
on arrival only from a thread of the binding's own. A Python thread can
block in `read`, but it stamps a line only when it gets the GIL.

The reader follows ysp/device.h's (an elevated thread, `yser_read`,
`yser_interrupt` to stop): a C thread that blocks in `yser_read` (200 ms
slices; `async_stop()` ends the wait with `yser_interrupt`), stamps each
read with `yrt_now_ns()` when it returns, cuts records at a terminator
byte (or at a fixed size, or one per read) and copies them into a ring of
`(bytes, stamp)` slots. The ring is allocated at `async_start()`, so the
loop allocates nothing. A full ring drops the new record and counts it;
the reader never waits for the interpreter. In Python the thread never
takes the GIL: `async_read()` copies the finished slots out under the GIL,
and `async_wait()` waits on a condition variable with the GIL released.

Writes beside the reader. IOPort's writes stall beside its reader because
its handle is not overlapped ([Audit: is the comparison
fair?](#audit-is-the-comparison-fair), difference 4). `ysp/serial.h` opens
the port with `FILE_FLAG_OVERLAPPED` and keeps one `OVERLAPPED` and one
event per direction (`rd_ovl`, `wr_ovl`), so the reader's pending
`ReadFile` does not hold up a `WriteFile`. On POSIX a read and a write on
one descriptor do not serialize. [Python async
reader](#python-async-reader) has the numbers.

### Enums

Each set has one spelling per binding ([bindings.md](bindings.md), "One way:
enums"). One table in
[ysp_serial_bind.h](../bindings/python/ysp_serial/ysp_serial_bind.h) gives
the names to both.

- Python: each set is a class of `ysp.serial`. `IntEnum`: `Parity`
  (`NONE`, `ODD`, `EVEN`, `MARK`, `SPACE`), `Flow` (`NONE`, `RTSCTS`,
  `XONXOFF`). `IntFlag`: `Line` (`CTS`, `DSR`, `RI`, `DCD`). `Port()`'s
  `parity` and `flow` take a member of their class only: a name, a bare
  int or a member of another class gives `TypeError` that names the class.
  `parity`, `flow` and `get_lines()` give members. `async_policy` and
  `async_stats["policy"]` give `ysp.rt.Policy` members; `ysp.serial` does
  not re-export that class. The wheel ships the stub
  `ysp-stubs/serial.pyi` and depends on `ysp-rt`.
- MEX: `parity`, `flow`, the `purge` direction (`'rx'`, `'tx'`, `'both'`)
  and the modem lines are lower-case names, matched without case. A
  number, a cell or an unknown name gives `ysp_serial:arg`, and the
  message lists the names. `'lines'` gives a cell row of the names that
  are set.
- `stop_bits` stays an int, `1` or `2`, in both bindings: it is a count,
  as `data_bits` is. The header has no 1.5, and `1` and `2` are not names.
  A `bool` gives `TypeError` in Python; another int gives `ValueError`.
- The data bytes (`write`, `write_byte`, the pulse values) stay ints: a
  trigger code is a number.
- No flat constants (`PARITY_*`, `STOP_BITS_*`, `FLOW_*`, `LINE_*`,
  `PURGE_*`, `READ_*`, `ERR_*`, `ASYNC_*`). A `STOP_BITS_1` of 0 reads as a
  count of 0. `purge()` and `read()` take bools, and no call returns a
  code, so `PURGE_*`, `READ_*` and `ERR_*` have no use. The policy is
  `ysp.rt.Policy`.
- Not shared: `ysp.device`, `ysp.rigfile` and `ysp.box` have no parity or
  flow argument, so these classes belong to `ysp.serial` alone.

## Decisions

Each row names the option, what was measured (with the machine) or why
nothing was, and the decision. The Teensy 4.0 echo board is the board of
every measured row. "The Windows laptop" is Windows 11, Intel Core
i7-1360P, with the board on `usbser.sys`; "the Linux desktop" is Debian
12, Intel Core i5-14500, with the board on `cdc_acm`.

### Decisions: the dependency and the API

| Option | Measured | Decision |
|---|---|---|
| Timing code: this header's own copy, or `ysp/rt.h`'s | Not measured: two bugs lived in this copy alone. It busy-spun the whole width in `yser_pulse` on Windows, and its worker spin could not see a replacement pulse or a close | `ysp/rt.h`'s clock, waits, ladder and worker ([Depends on ysp/rt.h](#depends-on-ysprth)) |
| The unit of the OS waits | Not measured: `COMMTIMEOUTS`, `poll()` and `select()` take whole milliseconds | Milliseconds inside; the entry points convert once and round up, so a 0.5 ms timeout waits 1 ms instead of becoming a poll ([Nanoseconds](#nanoseconds)) |
| `YSER_TIMEOUT_INFINITE` and other negative times | Not measured: a timeout computed as a deadline minus now must not block after the deadline | -1 blocks; another negative read timeout polls; another negative `write_timeout_ns` fails `yser_open()`; a negative width or break duration returns `YSER_ERR_ARG` before any write |
| A microsecond clock of the header's own (`yser_now_us()`) | Not measured: a second name for one clock in a second unit mixes units in a log | None; callers bracket a write with `yrt_now_ns()` |
| Return codes, or a message from every call | Not measured: two threads formatting into one 256-byte buffer is a data race under C11 | Every call but `yser_open()` returns a code and never writes the message ([Return codes everywhere, a message only from yser_open](#return-codes-everywhere-a-message-only-from-yser_open)) |

### Decisions: waits and the clock

| Option | Measured | Decision |
|---|---|---|
| macOS waits: `poll()` or `select()` | Not measured as a comparison: Apple's `poll(2)` documents that it does not support devices. With `select()` on the M2 Mac mini, a pseudo-terminal's hangup gave `YSER_ERR_DISCONNECTED` 4 ms after the master's close | `select()`; a descriptor at or above `FD_SETSIZE` refuses the open ([The wait call](#the-wait-call-per-posix-platform)) |
| Timed loops: the clock after the read or write, or before | Linux desktop, `test_wait_stall` on a pseudo-terminal: with the clock after, a caller stalled after a short read returned short, though the rest came in the stall; with the clock first, the read returns all 6 bytes, also at 40 runs in parallel beside 20 CPU-bound processes | Before; a clock past the deadline gets one more call with timeout 0. The Windows read that resumes after a purge keeps the clock after: a rare path that nothing here builds or runs ([The clock before the read](#the-clock-before-the-read)) |
| Where the order mattered: `yser_read()` with `YSER_READ_ALL` | Not measured: found by reading the code, after ysp/eye.h found the order in its waits | A short read, then the clock, returned short though the rest of the frame came in the stall; the loop reads the clock first |
| Where the order mattered: the POSIX timed write (`yser_write()`, the async worker's writes) | Not measured: found by reading the code | A write that the full buffer refused, then the clock, returned short though the stall made room; the loop reads the clock first |
| The rule | Linux desktop, `test_wait_stall` (above) | Read the clock, then read or write. The deadline test uses the clock read before the call. A stall after the call then moves only the next clock read, and the next call sees what came in the stall |
| A clock past the deadline | Not measured: a read or a poll with timeout 0 returns at once | One more read, or one more wait for room, with a timeout of 0. On Windows, a read with timeout 0 is the `YSER_READ_ANY` read with timeout 0: what is buffered |
| The write's clock | Not measured: an older clock can only give one more wait, which returns at once when there is no room | The clock at the start, then after each wait for room. A clock from before some successful writes is older, never newer |
| The cost of the clock order | Not measured: the count of clock reads is that of the clock-after order | `YSER_READ_ALL`: one clock read per read. The write: one clock read per wait for room; a write that the buffer takes at once reads no clock after the start |

### Decisions: pulses

| Option | Measured | Decision |
|---|---|---|
| `yser_pulse_async()`: write the onset on the caller's thread, or queue it | Windows laptop: a driver write cost the caller 462 us median (737 us p99); the queue returns in 20 us median, 48 us p99 ([Async pulse](#async-pulse), [Windows: the width from the write's start](#windows-the-width-from-the-writes-start)) | Queue it; the worker writes both bytes |
| The width: from the onset write's return, or its start | Windows laptop: from the return, every pulse was +0.34 to +0.42 ms long at the device (median), because the byte arrives during the write; from the start, -57 to -22 us. With practically no hold the shortest pulse at the device was 56 us ([Pulse](#pulse), [Windows: the width from the write's start](#windows-the-width-from-the-writes-start)) | From its start, and at least `min_hold_ns` (0.25 ms) after its return |
| `min_hold_ns`: a constant or a desc field, and its default | Windows laptop, widths of 0 to 0.2 ms, 100 pulses per cell: no pulse missed at any hold; the shortest pulse was the hold plus 80 to 160 us; no value was better on this board | A desc field, default 0.25 ms. The right value depends on the receiver's sampling period (a 2048 Hz BioSemi samples every 488 us), which only the caller knows |
| The async width: from the call or from the worker's onset write | Windows laptop: the async onset median was 49 us after the synchronous one (267 against 218 us); the async width error was -44 to -22 us median, the synchronous -57 to -22 us | From the worker's write: the wake is in the onset, not in the width |
| Async write failures: a sticky flag or a return code | Not measured: the header's rule is that a second thread's call reports through its return | The next `yser_pulse_async()` returns the failure once and queues nothing |
| A bracket around a byte write as the onset bound | Windows laptop: the byte arrived before the write returned (0.42 ms median write). Linux desktop: the write returned in 10 us, and the byte arrived 47 us after `t0` ([Pulses on Linux](#pulses-on-linux)) | `t0` plus the measured delay is the estimate; `t1` bounds the onset only where the write waits for the transfer |
| A close with a pending trailing byte: bound by `write_timeout_ns`, or by a fixed time | Not measured: a trigger sender may set `write_timeout_ns` to seconds or infinite; a healthy device takes the byte in microseconds ([Async pulse](#async-pulse)) | A fixed 50 ms |
| A width near `INT64_MAX` | Not measured: the plain sum overflowed and wrote `off` at once (`tests/adapt/device_test.c` on a simulated trigger box) ([A pulse without end](#a-pulse-without-end)) | Saturate: hold `on` until the next write |

### Decisions: RTS and the driver

| Option | Measured | Decision |
|---|---|---|
| RTS on Windows | Windows laptop: 40 of 40 RTS pulses missed for each API without a DTR request (`EscapeCommFunction(SETRTS)`, pyserial); with DTR set again, 0 of 1600 missed, onset 118 us median ([RTS on usbser.sys](#rts-on-usbsersys)) | Set DTR again to its level after an RTS change, on `usbser.sys` only (`rts_via_dtr`); other drivers get no second request ([RTS on Windows](#rts-on-windows)) |
| How to know the driver | Not measured: documented SetupAPI, and `setupapi` is linked already. The DOS device name (`\Device\USBSER000` from `QueryDosDevice`) also names it, but its form is not documented | `SPDRP_SERVICE` of the port's device node, found by its `PortName` in the same `GUID_DEVINTERFACE_COMPORT` walk that `yser_list_ports` does. Every CDC device that Windows binds to its in-box class driver reports `usbser`, whatever its vid and pid |
| When | Windows laptop: `yser_open` 3.92 and 4.04 ms median with the walk, 4.90 and 4.77 ms without it; `yser_list_ports`, a superset of the walk, 0.96 ms median ([The cost of driver detection](#the-cost-of-driver-detection)) | Once, in `yser_open`, after `CreateFile` succeeded; the result is `yser_port.driver` and the flag `yser_port.rts_via_dtr`. `yser_set_rts` tests a flag: no enumeration, no allocation, no extra system call per call. The driver of an open handle cannot change |
| Which drivers get the second request | Not measured on another driver: no FTDI or other bridge here. `usbser.sys` is the one driver measured to drop an RTS change | `usbser` only (case-insensitive). On another driver the request is a second USB or UART transaction for nothing |
| A port SetupAPI does not list | Not measured: com0com and other virtual pairs may not register the COM port interface; they are not `usbser.sys` | `driver` is `""`, no second request |
| Expose it | Not measured: a log of trigger timing must say which driver carried it; the flag says why an RTS call costs a DTR request | `yser_port.driver`, `yser_port.rts_via_dtr`, `yser_port_info.driver`; the bindings' `Port.driver`, `Port.rts_via_dtr` and `'info'` |
| Linux and macOS | M2 Mac mini: `AppleUSBACMData` sent an RTS change by itself, 0 of 1600 RTS pulses missed ([macOS with the Teensy 4.0 echo board](#macos-with-the-teensy-40-echo-board)). Linux not measured: `cdc_acm` sends SET_CONTROL_LINE_STATE with both bits for every modem-line ioctl (`acm_tty_tiocmset` in `drivers/usb/class/cdc-acm.c`) | `""` and false |

### Decisions: exclusive mode

| Option | Measured | Decision |
|---|---|---|
| macOS `exclusive`: `TIOCEXCL` alone, or with `flock()` | M2 Mac mini, a pseudo-terminal: `TIOCEXCL` alone let a second open through ([Exclusive on macOS](#exclusive-on-macos)) | Both |
| Release of exclusive mode | CI's Linux runners, and an Ubuntu 24.04 arm64 container on the M2 Mac mini as an unprivileged user: with another descriptor open, every later open failed with `EBUSY` ([The release of exclusive mode](#the-release-of-exclusive-mode)) | `TIOCNXCL` at `yser_close()` and at a failed open, by the handle that set it |
| The lock | M2 Mac mini, a pseudo-terminal: `TIOCEXCL` let a second open through. What each macOS serial driver does is not known here | On macOS, `desc.exclusive` also takes `flock(fd, LOCK_EX \| LOCK_NB)` after `TIOCEXCL`; `EWOULDBLOCK` fails `yser_open()` with "`<port>` is open with exclusive in another handle or process". The lock refuses every opener that also locks (this header, pyserial's `exclusive=True`) on any driver; `TIOCEXCL` stays for openers that do not lock |
| Another `flock()` error | Not measured: a device whose file system cannot lock should still open | Ignored; `TIOCEXCL` is all there is |
| Linux | Not measured as a choice: `TIOCEXCL` refuses the second open there | `TIOCEXCL` alone |
| The release of the lock | Not measured: a `flock()` lock belongs to the open file | The descriptor's close at `yser_close()` |
| One port twice | Not measured: the TX-to-RX loopback opens one name twice without `exclusive`; with `exclusive` the second open is meant to fail | Unaffected |
| The release of `TIOCEXCL` | As "Release of exclusive mode" | `yser_close()` calls `ioctl(TIOCNXCL)` before it closes the descriptor; a failed `yser_open()` does the same. The handle that set the mode clears it, so a port that closed is free again |
| Which handle clears | Not measured: on macOS a refused `flock()` means that another handle holds the port, and that handle's mode must stay | Only a handle that set the mode: `yser_port.exclusive` is true after `TIOCEXCL` (and on macOS the `flock()`) succeeded |
| Linux `TIOCGEXCL` instead of a field | Not measured: it reads the tty's flag, so a handle without `exclusive` would clear the mode of another handle | Not used |

## Measurements

Every run used the Teensy 4.0 echo board (`firmware/ysp_echo`, native USB
high speed, no bridge chip). Each section gives its machine, conditions
and date.

### Compared with MATLAB serialport and IOPort

`tests/compare/serial_bench/serial_bench.m` runs the same measurements on
three MATLAB APIs: MATLAB's `serialport`, Psychtoolbox's `IOPort` and the
`ysp_serial` MEX binding. Its README tells how to run each part and how to
read the output. This section records what ran and what did not.

#### What the bench measures

1. Call cost: open and close; write of 1, 8, 64 and 512 bytes; read with
   nothing waiting and with bytes waiting; the bytes-available query; the
   cheapest call into each API; port enumeration; open of a port that does
   not exist. Each API is timed with its own clock (`tic`/`toc`, `GetSecs`,
   `ysp_serial('now')`), and the cost of each clock is measured too. The
   Windows MATLAB runs below called the binding's clock in whole
   microseconds (`now_us`); `now` returns seconds from the same C path, so
   the numbers stand.
2. Round trip: a 13-byte command `e <seq>\n` and its answer, with a blocking
   read and with a poll loop. With the echo board
   (`firmware/ysp_echo/ysp_echo.ino`), a clock fit splits the round trip into
   host to board and board to host. The fit keeps the exchange with the
   smallest path time in each 200 ms, as ysp/rt.h's BRACKET mode does, and
   assumes equal one-way delays for those exchanges. The variation of each
   one-way delay is measured; its constant part is known to plus or minus half
   the best path time, which the bench reports as `fit_unc`.
3. Receive stamps: IOPort gives one (`when`, from `Read`). serialport gives
   none from a read, and `evt.AbsTime` (a `datetime`) in a callback. ysp gives
   none from `read`, and a stamp per line from its async reader. Against the
   echo board's send stamp, mapped with the fit, each API's stamp gets a
   latency distribution.
4. Stream: the board sends 1000 lines per second for 10 s. The bench counts
   missed lines and lines that arrive in one read with another line, measures
   the latency of each line against its board stamp and the MATLAB process
   CPU use, for a blocking read per line, a poll loop, and the asynchronous
   mode of each API (`configureCallback`, IOPort's background reader, the
   ysp_serial async reader).
   IOPort runs twice: with its defaults (`ioport`) and with its latency
   options (`ioport_tuned`).
5. The FTDI latency timer: the loopback round trip at 16 ms and at 1 ms.

#### Echo board firmware

`firmware/ysp_echo/ysp_echo.ino` is a separate sketch, not a command in
`firmware/ysp_line/`. ysp_line sends a sync line every 100 ms, and an
unsolicited line in the middle of a timed echo breaks the fixed answer
lengths that the bench reads. The sketch answers `e <seq>` with
`R <seq> <t_rx> <t_tx>`, `q <seq>` with the ysp line v1 answer
`Q <seq> <t_rx>`, and `s <hz> <n>` with n ysp line v1 sample lines
`A <t> 1 <k>`. Every number is zero-padded to 10 digits, so each kind of
line has one length. It compiles without warnings with arduino-cli 1.5.1
for `teensy:avr:teensy40` (Teensy core 1.62.0), `teensy:avr:teensy41` and
`rp2040:rp2040:rpipico` (arduino-pico 6.3.0). It runs on a Teensy 4.0.

Version 2 of the sketch has opt-in reports for the pulse bench: `b <n> <ms>`
stamps each received byte (`B <t> <v>`), `l 1` reports each change of DTR
and RTS (`L <t> <dtr> <rts>`), `g` gives the longest pass of `loop()`, and
`v` answers `V ysp-echo 2 <board> b l g`. They are off by default. Every
version 1 command and answer is the same in version 2, `i` included, so
the bench above runs on either version. The sketch's top comment gives the line formats and
where each stamp sits.

#### Results without hardware

Conditions: 2026-10-08, Windows 11 Enterprise 10.0.26200, Intel Core
i7-1360P, AC power, quiet machine (the shared guard waited for a CPU load of
20 % or less and no compiler). MATLAB R2023a Update 6 in `-batch` mode.
`ysp_serial.mexw64` built from this tree with `bindings/mex/build.m` and
Microsoft Visual C++ 2022. `IOPort.mexw64` and `GetSecs.mexw64` from
Psychtoolbox 3.0.19.16 (see below). No serial port exists on this machine,
so only the `clock` and `noport` parts ran. Two runs; each cell gives run 1,
then run 2. Times in microseconds. With n = 50, p99 is the maximum.

| API | Metric | n | Median | p99 | Max | Mean |
|---|---|---|---|---|---|---|
| serialport | `tic`/`toc` pair | 100000 | 0.3, 0.3 | 0.5, 0.5 | 128, 84 | 0.31, 0.28 |
| IOPort | `GetSecs` pair | 100000 | 4.5, 4.3 | 6.2, 5.7 | 96, 168 | 4.55, 4.42 |
| ysp | `now_us` pair (1 us steps) | 100000 | 1, 0 | 1, 1 | 33, 68 | 0.55, 0.50 |
| IOPort | `IOPort('Verbosity')`, cheapest call | 100000 | | | | 0.83, 0.80 |
| ysp | `ysp_serial('now_us')`, cheapest call | 100000 | | | | 0.57, 0.49 |
| serialport | `serialportlist("all")`, 0 ports | 200 | 1744, 1691 | 19400, 13130 | 181700, 146300 | 2920, 2931 |
| ysp | `ysp_serial('list')`, 0 ports | 200 | 48, 42 | 221, 90 | 293, 193 | 53, 45 |
| serialport | open of an absent port (error) | 50 | 26530, 26800 | 502300, 507800 | | 38530, 39440 |
| IOPort | open of an absent port (returns -1) | 50 | 8.3, 8.2 | 374, 348 | | 22.0, 20.3 |
| ysp | open of an absent port (error) | 50 | 118, 114 | 473, 471 | | 139, 134 |
| MATLAB | `try; error(...); catch; end` alone | 50 | 97, 93 | 306, 295 | | 109, 105 |

The cheapest-call rows are the mean of one batch of 100000 calls, so they
have no distribution. IOPort has no port enumeration. serialport has no call
without a port object.

What the table shows:

- `tic`/`toc` is the cheapest clock. `GetSecs` costs about 4.4 us per call,
  about 15 times a `toc`. The IOPort dispatch costs 0.8 us, so the rest is
  in `GetSecs` itself, not in the MEX call. `ysp_serial('now_us')` costs
  about 0.5 us but counts whole microseconds, so a call shorter than 1 us
  shows as 0 or 1; use the mean for those.
- The MEX dispatch of IOPort and of ysp_serial costs less than 1 us.
- serialport's port enumeration and its failing open cost milliseconds: the
  cost is in MATLAB's object layer, because no port exists.
- A failing open costs ysp_serial about 115 us, and MATLAB's error mechanism
  alone costs about 95 us of that. IOPort, asked for two outputs, returns -1
  and a message instead of raising an error, so its failing open is cheaper.
  Neither number is the cost of a successful open.

Not run, because each part needs a serial port or a board:

| Part | Needs |
|---|---|
| Open, close, write, read, bytes-available call costs | Any serial port (an adapter with nothing attached is enough) |
| Read with bytes waiting, round trip, FTDI latency timer | (a) a USB-serial adapter with TX connected to RX |
| One-way split, receive-stamp quality, stream, CPU use, async modes | (b) a Teensy 4.0 or 4.1, or a Pico, with `ysp_echo` |

Option (b) gives every result of option (a) except the FTDI latency timer,
so (b) is the better choice. Option (a) is only for the latency timer.

#### Results with the Teensy 4.0 echo board

A first run on the same day (one run of every part, one open per API, a
fixed API order, IOPort's defaults) put ysp at half of IOPort's round trip: 186.5 against 395 us median for a blocking
read, IOPort's p99 2050 us. The audit below explains that result, and the
runs after this list replace its round-trip and stream tables. What still
stands from it
(`tests/compare/serial_bench/results/2026-10-11-teensy40/`):

- Call costs, median (p99), microseconds: write of 1 to 512 bytes, ysp 149
  to 205 (321 to 378), IOPort non-blocking 225 to 375 (375 to 647),
  serialport 555 to 684 (1619 to 1739). Read with nothing waiting: ysp 4
  (8), IOPort 36 (98). Bytes-available query: ysp 5 (9), IOPort 19.5
  (50.5), serialport 14.3 (20.4). Open: ysp 3637, IOPort 2277, serialport
  161400.
- The write call is most of the round trip for every API: it returns after
  the board has read the command (write return to board read is negative,
  -45 to -186 us), so a write on this port waits for the USB transfer.
- ysp's open is 1.4 ms slower than IOPort's. Not investigated: an open is
  not on a trial's path.
- serialport is 20 times slower than ysp at the median and has a tail near
  15 ms, in every run.

Conditions: 2026-10-11 07:39 to 07:51, the machine of the run above
(Windows 11 10.0.26200, Intel Core i7-1360P, AC power, the shared guard
waited for a quiet machine), MATLAB R2023a Update 6 in `-batch` mode,
IOPort 3.0.19.16, `ysp_serial.mexw64` from this tree with the async reader,
the Teensy 4.0 echo board on COM3 at 115200 baud. Two full bench runs, the second with the
API order reversed (run 1: serialport, ioport, ioport_tuned, ysp; run 2:
ysp, ioport_tuned, ioport, serialport), and two runs of `raw_win32.exe`
(MinGW-w64 gcc -O2), the second with its mode order reversed. Each cell
gives run 1, run 2. Times in microseconds. `ioport_tuned` adds
`BlockingBackgroundRead=1 PollLatency=0 HardwareBufferSizes=32768,32768`.
The summaries are in
`tests/compare/serial_bench/results/2026-10-11-teensy40-audit/`. These runs
called the binding with times in microseconds and milliseconds (`now_us`).
One ysp-only run with times in seconds on the same C path (`run3-ysp-v2`)
gave round trip 172 / 393 us (blocking, median / p99), per-line 173 / 342 us
and async stamp 170 / 319 us, inside the spread of the table; `now` costs
0.8 us for a back-to-back pair, median. The board's stamps are mapped to
the host clock by a fit; a one-way time is good to the fit's bound.

Round trip, 1000 exchanges per cell, no failures. The one-way times are good
to the fit bound, 51 to 120 us.

| API | Read | RTT median | RTT p99 | Host to board | Board to host, median | Board to host, p99 |
|---|---|---|---|---|---|---|
| raw Win32, 5 modes | blocking | 167 to 229, 170 to 221 | 314 to 366, 303 to 399 | 78 to 104, 86 to 100 | 88 to 128, 71 to 122 | 220 to 258, 182 to 286 |
| ysp | blocking | 176, 288 | 279, 424 | 85, 144 | 92, 137 | 173, 269 |
| ysp | poll | 170, 292 | 339, 536 | 80, 131 | 92, 159 | 229, 362 |
| IOPort tuned | blocking | 367, 203 | 591, 508 | 150, 97 | 209, 107 | 380, 380 |
| IOPort tuned | poll | 242, 260 | 461, 550 | 107, 120 | 134, 139 | 356, 378 |
| IOPort | blocking | 246, 292 | 2156, 2070 | 98, 115 | 146, 178 | 2064, 1958 |
| IOPort | poll | 439, 446 | 601, 689 | 185, 198 | 252, 246 | 376, 480 |
| serialport | blocking | 3846, 3879 | 15160, 14770 | 739, 607 | 3107, 3238 | 14450, 14060 |
| serialport | poll | 4664, 4230 | 15140, 15150 | 575, 633 | 3986, 3509 | 14460, 14570 |

Stream, 10000 lines at 1000 per second, no line missed in any cell. Latency
is the time the API reports the line, minus the board's send stamp: the host
time after the read returns, or for the async readers the reader's own
stamp.

| API | Mode | Latency median | Latency p99 | CPU, % of one core |
|---|---|---|---|---|
| raw Win32, 5 modes | blocking read, own loop | 126 to 153, 121 to 155 | 305 to 394, 269 to 324 | 2.2 to 3.3, 1.1 to 3.4 |
| ysp | blocking read per line | 168, 176 | 331, 378 | 8.6, 7.0 |
| ysp | poll loop | 126, 116 | 300, 294 | 99.5, 100.3 |
| ysp | async reader, its stamp | 152.5, 153.2 | 350, 380 | 3.9, 2.6 |
| IOPort tuned | blocking read per line | 171, 198 (`when`: 112, 142) | 337, 369 (305, 328) | 10.8, 12.5 |
| IOPort tuned | poll loop | 147, 106 | 315, 251 | 100, 100 |
| IOPort tuned | background reader, its stamp | 119, 113 | 283, 305 | 8.7, 11.6 |
| IOPort | blocking read per line | 1082, 987 | 2196, 2111 | 10.6, 11.7 |
| IOPort | poll loop | 120, 105 | 281, 264 | 100, 100 |
| IOPort | background reader, its stamp | 125, 133 | 294, 324 | 8.9, 11.6 |
| serialport | blocking read per line | 4985, 4781 | 14850, 14530 | 106, 105 |
| serialport | poll loop | 3539, 3617 | 14150, 14660 | 103, 103 |
| serialport | callback, `evt.AbsTime` | 1504, 1562 | 6512, 7106 | 82, 79 |

The async CPU is the MATLAB process over the receive phase, with the main
thread in `pause(0.1)`; it includes the reader thread. IOPort's background
reader makes one `ReadFile` per byte.

What the audit shows:

- With its latency options, IOPort is as fast as ysp_serial for a blocking
  read per line (171 and 198 us against 168 and 176 us median, p99 within
  40 us) and within the open-to-open spread for the round trip. The 2 ms
  tail of the first run was IOPort's default `Sleep(1)` loop, not its
  driver use. ysp's lead in that run shrinks to its defaults: a blocking
  read in ysp waits in the kernel without an option.
- What remains in ysp's favor: no option to set; a non-blocking read 4 to 8
  times cheaper (difference 2); and writes that stay at a few hundred
  microseconds while an async reader runs, where IOPort's take seconds.
- What favors IOPort: its background reader stamps a line 20 to 40 us
  earlier than ysp's async reader (113 to 133 against 152.5 and 153.2 us
  median), and its `Read` returns a stamp (`when`) taken before the MEX
  returns. ysp's reader stamps when its overlapped read completes; the raw
  overlapped floor is 128 and 131 us.
- ysp and the tuned IOPort are within about 100 us of the raw floor at the
  median and about 200 us at p99. The default IOPort's polled round trip
  (439 and 446 us) fell in the slow cluster of difference 7 in both runs;
  the alternating opens of difference 7 put the default settings in both
  clusters, so this is not a property of the defaults.
  The floor is the USB transfer: a write returns after the board has read
  the command (write return to board read was -45 to -186 us in the first
  run, above).
- serialport's callback mode is the slowest async reader (1.5 ms median,
  7 ms p99) and uses 80 % of a core.

#### Audit: is the comparison fair?

The first run put ysp at half of IOPort's round trip ([Results with the
Teensy 4.0 echo board](#results-with-the-teensy-40-echo-board)). This
section checks that result against IOPort's source and against a bare
Win32 program; that section has the runs that measured again. Source references
are to Psychtoolbox-3 at tag 3.0.19.16, the release the bench loads:
`glue` is `PsychSourceGL/Source/Windows/IOPort/PsychSerialWindowsGlue.c`,
`IOPort.c` is `PsychSourceGL/Source/Common/IOPort/IOPort.c`, `time` is
`PsychSourceGL/Source/Windows/Base/PsychTimeGlue.c`.

How IOPort uses the port on Windows:

| What | IOPort | ysp/serial.h |
|---|---|---|
| Open | `CreateFile` without `FILE_FLAG_OVERLAPPED` (glue:376) | overlapped (serial.h:1358) |
| Defaults | `PollLatency=0.001 SendTimeout=1.0 ReceiveTimeout=1.0 InputBufferSize=4096` (IOPort.c:425); no `SetupComm` unless `HardwareBufferSizes` is given (glue:944-959) | `SetupComm(4096, 4096)` |
| Comm mask | `EV_TXEMPTY` always (glue:453) | none |
| `Write(h, d, 0)` | `WriteFile`, then `ClearCommError` (glue:1119, 1177) | overlapped `WriteFile`, wait |
| `Write(h, d, 1)`, the default | adds `FlushFileBuffers` and `WaitCommEvent(EV_TXEMPTY)` (glue:1137-1169) | `yser_drain` is separate |
| Blocking `Read(h, 1, n)` | `SetCommTimeouts` per call, per-byte (glue:1272-1279); for n > 1, a loop of `ClearCommError` and `PsychYieldIntervalSeconds(PollLatency)` until the first byte (glue:1281-1303); `ReadFile` of exactly n (glue:1306); `ClearCommError` (glue:1382) | one wait in the kernel for the first byte, timeouts set only when they change (serial.h:1338) |
| Sleep in that loop | `Sleep(max(1 ms, PollLatency))`; zero gives `Sleep(0)` (time:171-190), at a 1 ms timer period (time:609) | none |
| `BlockingBackgroundRead=1` | the first-byte loop is skipped, `ReadFile` waits in the kernel (glue:1282) | |
| Non-blocking `Read` | `SetCommTimeouts`, `ReadFile`, `ClearCommError`: three driver calls (glue:1221-1235, 1382) | one `ReadFile` |
| `BytesAvailable` | `ClearCommError` (glue:1431) | the same |
| Background reader | a thread at raised priority (glue:71); with `ReadFilterFlags=4`, a 1-byte `ReadFile` per byte, the stamp at the first byte of a line (glue:155-171); the ring has no overflow check (glue:290); a `Read` that finds more than `InputBufferSize` bytes pending flushes all of them and fails (glue:1322-1335) | (the MEX async reader, below) |

Differences, and the number each one explains:

1. The `Sleep(1)` loop for the first byte. When the answer is not there at
   the first `ClearCommError`, the read sleeps at least 1 ms. It explains
   IOPort's blocking round-trip p99 of 2050 us and the 1043 us median of
   its read per line in the stream, where the next line is never there yet.
   PsychRTBox's `PollLatency=0.0001` does not help on Windows: the sleep is
   clamped to 1 ms (time:188). `BlockingBackgroundRead=1` removes it; so
   does `PollLatency=0`, at the cost of a spinning core.
2. Three driver calls per non-blocking read. IOPort's empty read costs
   17.8 to 36 us against 3 to 4.5 us for ysp (medians, four runs). In C
   each extra call costs 2.3 to 9.3 us (`raw_win32`, above). It costs a poll
   loop a few microseconds per iteration, not its latency: the poll-loop
   stream latencies are equal.
3. The bench's async set-up. `InputBufferSize` held 4096 lines and the main
   thread waited for all 10000 before it read. The reader wrapped, and the
   first `Read` flushed everything and failed, so the first run's IOPort
   async mode received none of the 10000 lines. PTB's
   `DatarecordingFromSerialPortDemo` sizes the buffer for an hour. In the
   bench the buffer holds the stream and the main thread empties it every
   0.1 s.
4. A write while IOPort's background reader runs takes seconds. The port is
   a non-overlapped handle, and Windows runs the I/O of such a handle one
   call at a time, so `Write` waits until the reader's pending `ReadFile`
   times out (1 s per byte at `ReceiveTimeout=1.0`) and sometimes for more
   than one of them: 2.0 to 4.0 s median, up to 6.0 s, in four runs of 5
   writes. ysp's async reader uses an overlapped handle; a write beside it
   took 292 to 300 us median (814 us p99).
5. Not a difference: IOPort's driver calls themselves. `raw_win32`'s
   `sync_ptb` mode makes every driver call IOPort makes, with its timeouts
   and mask, in C. Its round trip is 183 and 196 us median, within the
   spread of the plain non-overlapped and overlapped modes (167 to 229 us).
6. Bench-side differences. IOPort's `when` is taken inside the MEX before
   it returns; ysp's `now_us` after the MEX returns, so ysp's host latency
   includes the return (IOPort's own `lat_host` minus `lat_stamp`: 15 to 60
   us). The read sizes, timeouts, poll strategy and clock placement are the
   same for each API. The API order was fixed, and each API opened the
   port once per part.
7. The open and the position in the run. The median of one block of
   identical calls depends on the open: in 9 alternating opens of IOPort
   with identical settings (500 polled round trips each), the write-call
   median fell in two clusters, 160 to 197 us and 254 to 349 us, whatever
   the setting. ysp's write-call median was 114 us in one run and 243 us in
   the other. In `raw_win32` the first mode of a run was 40 to 80 us slower
   than the same calls later. A median from one open is good to about
   100 to 150 us, not better. The tails (the 2 ms sleep) are not affected.
8. Unexplained: in one MATLAB process, in 4 alternating blocks of 500, the
   tuned IOPort's write call took 287 us median against ysp's 178 us, and
   its `WriteFile` alone, between IOPort's own pre- and post-write stamps,
   took 204 us. The same driver calls in C (difference 5) do not show it.
   It is inside IOPort's MEX path in MATLAB or in the per-open state of
   difference 7; finding out needs a kernel trace.

#### Psychtoolbox on this machine

The Psychtoolbox on the MATLAB path is a git checkout from January 2026
(`Contents.m`: 3.0.22). Its `IOPort.mexw64` does not load: it links
`LexActivator.dll`, the license manager of Psychtoolbox 3.0.20 and later on
Windows, which is not installed. `GetSecs.mexw64` of that checkout loads.
The bench used `IOPort.mexw64` and `GetSecs.mexw64` of Psychtoolbox
3.0.19.16, the last release without a license check, downloaded from the
Psychtoolbox-3 GitHub repository into `C:\tmp\psy-work\serialbench\ptb-3.0.19.16\`.
No installation and no administrator rights were necessary. To use the
installed Psychtoolbox instead, set up its license (`PsychLicenseHandling`)
and omit `ioport_dir`.

#### Hand procedure for the hardware parts

Use AC power and close other programs. Start MATLAB, then run
`cd <repo>/tests/compare/serial_bench`.

Option (a), the FTDI loopback, about 10 minutes in total (estimated):

1. Take an FTDI FT232R adapter. On the TTL-232R cable, connect TXD (orange)
   to RXD (yellow). On a DB9 RS-232 adapter, connect pin 2 to pin 3.
2. Connect it. In Device Manager, under **Ports (COM & LPT)**, find
   **USB Serial Port (COMn)**.
3. Run
   `serial_bench('port', 'COMn', 'device', 'loopback', 'ioport_dir', 'C:\tmp\psy-work\serialbench\ptb-3.0.19.16', 'label', 'FT232R 16 ms')`.
4. In Device Manager, open the port, select **Port Settings > Advanced**,
   set **Latency Timer (msec)** to 1 and select **OK**. Disconnect the
   adapter and connect it again.
5. Run step 3 again with the label `'FT232R 1 ms'`.

Option (b), the echo board, about 10 minutes in total (estimated):

1. Flash the board. Teensy 4.0: open `teensy.exe` from
   `C:\tmp\psy-work\devices\arduino\data\packages\teensy\tools\teensy-tools\1.62.0\`,
   open the HEX file
   `C:\tmp\psy-work\serialbench\fw-teensy_avr_teensy40\ysp_echo.ino.hex`
   (`fw-teensy_avr_teensy41` for a 4.1), connect the board and push its
   button. A Teensy that runs `ysp_echo` already needs no button:
   `arduino-cli upload --fqbn teensy:avr:teensy40 -p COMn --input-dir <fw-teensy_avr_teensy40>`
   restarts it into the loader through the serial port (add the
   `--config-file` that `tests/compare/serial_bench/README.md` gives). Pico: hold BOOTSEL, connect the board, and copy
   `C:\tmp\psy-work\serialbench\fw-rp2040_rp2040_rpipico\ysp_echo.ino.uf2`
   to the `RPI-RP2` drive.
2. Find its COM port in Device Manager (**USB Serial Device (COMn)**).
3. Run
   `serial_bench('port', 'COMn', 'device', 'echo', 'ioport_dir', 'C:\tmp\psy-work\serialbench\ptb-3.0.19.16', 'label', 'Teensy 4.0 echo')`.

Each run prints its result folder. Send the whole folder: `summary.txt` has
the numbers, the other CSV files have every sample.

#### Results in Python (pyserial, psychtoolbox, ysp.serial)

`tests/compare/serial_bench_py/serial_bench.py` is the Python version of the
MATLAB bench: the same parts, parameters, metrics and board-stamp fit. It
compares pyserial, the `IOPort` of the Psychtoolbox wheel and `ysp.serial`.
Its README tells how to run it and what differs from the MATLAB bench.

The Psychtoolbox wheel. PyPI `psychtoolbox` 3.0.22.2 (2026-06-22) ships
`IOPort`, `GetSecs`, `WaitSecs`, `PsychHID` and `PsychPortAudio` as Python
extension modules. Its `IOPort.pyd` imports no `LexActivator.dll`, so it
needs no license, unlike the MATLAB `IOPort.mexw64` of 3.0.20 and later. Its
`IOPort.c` and `PsychSerialWindowsGlue.c` are identical to those of tag
3.0.19.16 (diff of the sdist against the audit's source), so the audit's line
references hold. The bench ran the wheel in its own isolated environment and
only to measure.

Conditions: 2026-10-12 07:38 to 07:48, the machine of the MATLAB runs
(Windows 11 10.0.26200, Intel Core i7-1360P, AC power; the shared guard
waited for a quiet machine, load 4 % and 8 % at the start). CPython 3.13.7
(uv-managed), one process and one new uv environment per API. pyserial 3.5,
psychtoolbox 3.0.22.2 (IOPort 3.0.22), `ysp-serial` built with MSVC
from this repository. The Teensy 4.0 echo board on
COM3; its identity line was `I ysp-line 1 teensy echo` in every API. Two runs:
run 1 in the order pyserial, ioport, ioport_tuned, ysp; run 2 in the reverse
order. Then `raw_win32.exe` of the audit, twice, the second time with its
modes reversed. Each cell gives run 1, run 2. Times in microseconds. The
summaries are in `tests/compare/serial_bench_py/results/2026-10-12-teensy40/`.

The raw stream rows rest on fits of 2 or 3 points; see [Stream fits of the
raw floors](#stream-fits-of-the-raw-floors).

The floor of the port was higher on this day than on the day of the audit:
the raw stream latency was 227 to 251 and 130 to 243 us median, against 121
to 155 us then. Compare each row with the raw row of the same table, not
with the MATLAB tables.

Round trip, 1000 exchanges per cell, no failures. The one-way times are good
to the fit bound, 36 to 66 us.

| API | Read | RTT median | RTT p99 | Host to board | Board to host, median | Board to host, p99 |
|---|---|---|---|---|---|---|
| raw Win32, 5 modes | blocking | 158 to 195, 162 to 244 | 397 to 548, 273 to 524 | 66 to 76, 64 to 103 | 81 to 119, 85 to 135 | 318 to 472, 171 to 418 |
| ysp | `read(35, 1, all=True)` | 159, 175 | 289, 318 | 74, 87 | 85, 82 | 194, 214 |
| ysp | `read(n, 0)` loop | 157, 146 | 494, 326 | 68, 66 | 86, 82 | 404, 231 |
| pyserial | `read(35)`, `timeout=1` | 166, 190 | 415, 416 | 73, 73 | 91, 114 | 319, 343 |
| pyserial | `in_waiting` loop | 184, 216 | 515, 517 | 75, 73 | 110, 147 | 442, 433 |
| IOPort tuned | blocking | 259, 176 | 544, 418 | 93, 81 | 174, 97 | 449, 294 |
| IOPort tuned | poll | 247, 262 | 692, 943 | 87, 90 | 168, 175 | 610, 741 |
| IOPort | blocking | 293, 289 | 1977, 2365 | 98, 110 | 196, 179 | 1884, 2254 |
| IOPort | poll | 222, 248 | 536, 577 | 91, 95 | 134, 155 | 426, 452 |

Stream, 10000 lines at 1000 per second, no line missed and no bad line in
any cell. Latency is the time the API reports the line minus the board's
send stamp: the host time after the read returned, or for the async readers
the reader's own stamp. The async CPU includes the reader thread; the main
thread is in `time.sleep(0.1)`.

| API | Mode | Latency median | Latency p99 | CPU, % of one core |
|---|---|---|---|---|
| raw Win32, 5 modes | blocking read, own loop | 227 to 251, 130 to 243 | 449 to 466, 302 to 526 | 1.4 to 4.8, 1.7 to 3.6 |
| ysp | `read(26, 0.2, all=True)` per line | 240, 186 | 503, 541 | 4.8, 5.6 |
| ysp | `read(4096, 0)` loop | 164, 183 | 311, 370 | 99.1, 99.2 |
| ysp | async reader, its stamp | 280, 137 | 525, 453 | 2.6, 2.3 |
| pyserial | `read(26)` per line | 244, 240 | 493, 496 | 5.6, 5.9 |
| pyserial | `readline()` | 570, 531 | 1191, 1127 | 35.9, 37.4 |
| pyserial | `in_waiting` loop | 170, 174 | 337, 338 | 99.5, 99.7 |
| pyserial | `ReaderThread`, stamp in `data_received` | 310, 223 | 583, 509 | 10.0, 10.7 |
| IOPort tuned | blocking read per line (`when`) | 307, 266 (273, 234) | 544, 568 (479, 493) | 10.2, 10.0 |
| IOPort tuned | poll loop | 162, 170 | 336, 348 | 98.9, 98.6 |
| IOPort tuned | background reader, its stamp | 264, 227 | 490, 497 | 10.6, 10.0 |
| IOPort | blocking read per line (`when`) | 1108, 1164 (1090, 1139) | 2266, 2299 (2241, 2267) | 8.8, 12.0 |
| IOPort | poll loop | 165, 150 | 321, 275 | 99.2, 99.2 |
| IOPort | background reader, its stamp | 238, 222 | 463, 448 | 9.5, 9.0 |

A one-byte write while the API's async reader waits for a byte, median (max):
ysp 336, 517 (553, 654); pyserial 460, 436 (649, 487); IOPort 3.0 s,
7.0 s (12 s, 10 s); IOPort tuned 10.0 s, 3.0 s (10 s, 7.0 s). Five writes
for IOPort, 20 for the others.

Call costs, median, run 1, run 2:

| Call | pyserial | IOPort (default, tuned) | ysp | MATLAB, audit (ysp, IOPort) |
|---|---|---|---|---|
| Clock pair | 0, 0 (`perf_counter`, mean 0.03 to 0.04) | 3.6 to 3.7 (`GetSecs`) | 0, 0 (`now`, mean 0.03) | 0.8, 4.4 |
| Cheapest call | | 0.47 to 0.63 (`Verbosity`) | 0.037 to 0.039 (`now`) | 0.5, 0.8 |
| Empty Python call | 0.018 to 0.026 | | | |
| Read, nothing waiting | 16.3, 3.1 | 12.6 to 12.8 | 1.2, 1.2 | 3 to 4.5, 17.8 to 36 |
| Bytes available | 12.6, 2.5 | 6.3 to 6.5 | 1.6, 1.7 | 5, 19.5 |
| Read, 35 bytes waiting | 32.9, 8.1 | 15.1 to 15.8 | 2.5, 2.2 | |
| Write, 1 to 512 bytes | 198 to 364 | 166 to 412 | 125 to 155, 211 to 347 | 149 to 205, 225 to 375 |
| Open | 1647, 1631 | 2081 to 2234 | 1818, 2484 | 3637, 2277 |
| Close | 394, 421 | 1524 to 1630 | 465, 687 | |
| Port enumeration, 1 port | 2702, 3054 (`comports()`) | none | 233, 257 | |

How pyserial uses the port on Windows (pyserial 3.5, `serial/serialwin32.py`,
`serial/serialutil.py`, `serial/threaded/__init__.py`):

| What | pyserial |
|---|---|
| Open | `CreateFile` with `FILE_FLAG_OVERLAPPED` (serialwin32.py:54-61), `SetupComm(4096, 4096)` (:74), `SetCommMask(EV_ERR)` (:128) |
| Timeouts | Set when `timeout` is set, never per call. `None`: all zero, a read waits for all n bytes. `0`: `ReadIntervalTimeout = MAXDWORD`. `t > 0`: only `ReadTotalTimeoutConstant = t`, so a read returns when n bytes are in or at `t` (:110-126). Setting `timeout` also calls `SetCommState` (:221) |
| `read(n)` | `ResetEvent`, `ClearCommError`, overlapped `ReadFile`, `GetOverlappedResult(wait=True)`: four calls through ctypes (:262-301). With `timeout=0` and nothing waiting, it stops after `ClearCommError` |
| `in_waiting` | `ClearCommError` (:253-260) |
| `write(d)` | overlapped `WriteFile`, then `GetOverlappedResult(wait=True)` (:303-326). With `write_timeout=0` it does not wait (:327-334), and the next write reuses the same `OVERLAPPED` while the last one may still be pending; not measured |
| `readline()` | `read_until`: `read(1)` per byte (serialutil.py:654-674) |
| `ReaderThread` | a Python thread in `read(in_waiting or 1)` (threaded/__init__.py:198); `data_received` runs on that thread with the GIL |
| Sleeps | none on Windows: every wait is in the kernel. `flush()` polls `out_waiting` every 50 ms (:340-346) |

What explains each difference:

1. pyserial's blocking `read(n)` waits in the kernel, as ysp's does, so its
   round trip and its per-line latency are at the floor of the day:
   166 and 190 us against ysp's 159 and 175 us, 244 and 240 us per line
   against ysp's 240 and 186 us. Its p99 is 100 to 130 us worse in the
   round trip (415 and 416 against 289 and 318 us).
2. Each pyserial read makes four calls through ctypes, `in_waiting` one.
   That is 8.1 to 32.9 us for a read with the bytes waiting, against 2.2 to
   2.5 us for ysp, and 2.5 to 12.6 us for the bytes-available query against
   1.6 us. A poll loop pays it every iteration, but its latency stays at the
   floor (170 and 174 us).
3. `readline()` reads one byte per call, so a 26-byte line costs 26 reads.
   The line is late by 290 to 330 us at the median and by 0.6 to 0.7 ms at
   p99 against `read(26)`,
   and the loop takes 36 to 37 % of a core at 1000 lines per second.
   `read(26)` on the same port took 5.6 to 5.9 %.
4. pyserial's `ReaderThread` is a Python thread. It stamps a line when the
   interpreter runs it: 310 and 223 us, 10 to 11 % of a core. ysp's reader
   is a C thread that does not take the GIL: 280 and 137 us at 2.3 to
   2.6 %. ysp's reader received each line in two reads: its first-byte
   stamp differs from its last-byte stamp on 9996 and 9999 of 10000 lines.
5. IOPort in Python is IOPort in MATLAB. Its default blocking read still
   sleeps 1 ms for the first byte (audit difference 1): 1.1 ms per line,
   2 ms p99 in the round trip. The tuned options remove that; the tuned
   read per line was still 50 to 80 us later than ysp's (307 and 266
   against 240 and 186 us). A
   non-blocking `Read` still makes three driver calls (audit difference 2):
   12.6 us against ysp's 1.2 us.
6. IOPort's writes beside its background reader take 3 to 10 s median, as in
   MATLAB (audit difference 4: a non-overlapped handle). In Python this is
   worse: the wheel's glue never releases the GIL (no
   `Py_BEGIN_ALLOW_THREADS` in `PsychScriptingGluePython.c`), so a blocked
   `IOPort` call stops every Python thread of the process. pyserial and ysp
   open the port overlapped, and a write beside their readers takes 336 to
   517 us.
7. Python adds less per call than MATLAB. A ysp call costs 1.2 to 1.7 us in
   Python against 3 to 5 us through the MEX; IOPort's empty read costs
   12.7 us against 17.8 to 36 us. An empty Python call costs 0.02 us, a
   `ysp.serial.now()` 0.04 us. The wheel's `IOPort` returns every output of
   each call (`PsychScriptingGluePython.c:1133-1143`) and the data of `Read`
   as a 1-by-n `float64` array (`IOPort.c:592-597`); `Write` takes a
   `numpy.uint8` array or a `str` (`IOPort.c:659-676`). The bench converts
   outside the timed calls.
8. The position in the run again. The first API of a run was slower: pyserial
   read 16.3 us with nothing waiting when it ran first and 3.1 us when it
   ran last; ysp's writes took 211 to 347 us when it ran first and 125 to
   155 us when it ran last.
   The round-trip and stream medians moved by up to 140 us between runs
   (ysp async 280 and 137 us). Audit difference 7 applies: a median from one
   open is good to about 100 to 150 us.

Conclusion. In Python, every API has a mode at the floor of the port: a
blocking read of a known length in pyserial, ysp and the tuned IOPort, and
a poll loop in all of them at the cost of a core. The differences are in
the defaults and the idioms. pyserial's `readline()` and IOPort's default
blocking read each add 0.3 to 1 ms per line, and IOPort's background reader
holds up writes for seconds and, through the GIL, the whole interpreter.
A pyserial read or bytes-available call costs 1.5 to 14 times what ysp's
costs, which matters only in a poll loop. ysp's lead is that its defaults are its best settings, its
async reader stamps lines without the interpreter at a quarter of the CPU
of `ReaderThread`, and its reader and writes do not block each other.
pyserial's blocking `read(n)` is a sound choice where none of that matters.

#### Results on Linux

The same board on Linux, with the Linux build of each library and a C
floor, `tests/compare/serial_bench/raw_posix.c` (the counterpart of
`raw_win32.c`: open, termios, `read`, `write` and `poll` only). Its modes:
`block`, a blocking descriptor with VMIN 1 and a `poll()` for the timeout;
`poll`, O_NONBLOCK, `poll()`, then `read()` of what is there, as
ysp/serial.h waits. `raw_posix.c` in the tree differs in `block`: VMIN 0
with VTIME 10. It also has the `select` and `ysp_c` modes of [Round trip
and stream in C: the termios
floor](#round-trip-and-stream-in-c-the-termios-floor).

Conditions: 2026-10-12, Debian 12, kernel 6.11.5-liquorix (PDS
scheduler, HZ=1000), Intel Core i5-14500, governor `performance`, idle
desktop (load average 0.2 to 0.8). The Teensy 4.0 echo board (firmware
version 2) on `cdc_acm` at USB high speed, `/dev/ttyACM0`. CPython 3.13.15,
pyserial 3.5, psychtoolbox 3.0.22.2 (its Linux `IOPort`), `ysp-serial`
built from this tree. Two runs of `serial_bench.py` in opposite API
orders, then `raw_posix` twice in opposite mode orders. Each cell gives
run 1, run 2. Times in microseconds. Summaries:
`tests/compare/serial_bench_py/results/2026-10-12-teensy40-linux/`.

Round trip, 1000 exchanges per cell, no failures. The one-way times are
good to the fit bound, 20 to 35 us (261 us for IOPort's default blocking
read; see below).

| API | Read | RTT median | RTT p99 | Host to board | Board to host, median | Board to host, p99 |
|---|---|---|---|---|---|---|
| raw `block` | blocking `read`, VMIN 1 | 84.7, 80.8 | 109, 107 | 56, 50 | 29, 31 | 41, 41 |
| raw `poll` | `poll`, then `read` | 82.3, 82.4 | 107, 106 | 48, 49 | 35, 32 | 45, 46 |
| ysp | `read(35, 1, all=True)` | 86.1, 87.8 | 113, 113 | 49, 56 | 37, 33 | 50, 45 |
| ysp | `read(n, 0)` loop | 85.0, 87.8 | 110, 116 | 54, 52 | 31, 36 | 43, 46 |
| pyserial | `read(35)`, `timeout=1` | 86.2, 89.4 | 113, 115 | 54, 52 | 33, 38 | 48, 51 |
| pyserial | `in_waiting` loop | 89.7, 87.6 | 115, 115 | 52, 51 | 37, 37 | 50, 48 |
| IOPort tuned | blocking | 86.0, 91.0 | 111, 119 | 51, 53 | 36, 38 | 49, 49 |
| IOPort tuned | poll | 86.5, 96.8 | 114, 122 | 54, 61 | 34, 38 | 48, 49 |
| IOPort | blocking | 529, 529 | 545, 535 | 270, 279 | 259, 250 | 284, 274 |
| IOPort | poll | 96.5, 91.0 | 124, 115 | 57, 53 | 41, 37 | 52, 49 |

Stream, 10000 lines at 1000 per second, no line missed and none coalesced
in any cell:

| API | Mode | Latency median | Latency p99 | CPU, % of one core |
|---|---|---|---|---|
| raw `block` | blocking read, own loop | 26.6, 30.7 | 44.3, 45.7 | 0.6, 0.8 |
| raw `poll` | `poll`, then `read` | 32.6, 28.2 | 48.0, 44.4 | 0.9, 0.8 |
| ysp | `read(26, 0.2, all=True)` per line | 32.4, 29.0 | 53.8, 47.1 | 1.3, 1.1 |
| ysp | `read(4096, 0)` loop | 21.6, 22.1 | 37.2, 34.9 | 99.5, 99.5 |
| ysp | async reader, its stamp | 25.1, 34.3 | 43.9, 49.4 | 0.8, 1.1 |
| pyserial | `read(26)` per line | 38.6, 32.6 | 74.5, 49.1 | 2.1, 1.7 |
| pyserial | `readline()` | 110, 132 | 221, 228 | 9.9, 11.8 |
| pyserial | `in_waiting` loop | 20.0, 23.8 | 33.9, 36.7 | 99.9, 99.9 |
| pyserial | `ReaderThread`, stamp in `data_received` | 51.7, 49.0 | 89.2, 79.1 | 4.6, 3.6 |
| IOPort tuned | blocking read per line | 39.5, 42.3 | 58.5, 75.3 | 3.9, 4.8 |
| IOPort tuned | poll loop | 23.0, 23.8 | 41.8, 38.3 | 99.6, 99.5 |
| IOPort tuned | background reader, its stamp | 25.0, 30.8 | 43.5, 50.8 | 3.9, 4.9 |
| IOPort | blocking read per line | 64.0, 59.8 | 312, 307 | 50.7, 50.6 |
| IOPort | background reader, its stamp | 30.5, 30.5 | 50.8, 47.8 | 5.7, 5.7 |

Call costs, median, both runs: a write of 1 to 512 bytes, ysp 9.2 to 11.1
(raw `write` 8.0), IOPort non-blocking 10.7 to 15.7 and blocking 52.5 to
67.4, pyserial 38 to 60; a read with nothing waiting, ysp 0.54 to 0.56,
pyserial 0.83 and 2.0, IOPort 2.1 to 5.2; with 35 bytes waiting, ysp 1.5
to 1.8, pyserial 2.1 and 4.6, IOPort 3.1 to 7.2. Open: 69 to 86 us for
every API. A one-byte write beside the API's waiting async reader: ysp
9.8, 9.7 (max 16); IOPort 11 to 16 (max 30); pyserial 54, 51.

What the Linux runs show:

- The port's floor is half of Windows': a round trip of 81 to 85 us
  against 158 to 244 us on the Windows laptop. Different machines too, so
  this is the pair, not the OS alone. The stream latencies are not
  compared across machines; see [Stream fits of the raw
  floors](#stream-fits-of-the-raw-floors).
- A write returns before the bytes reach the board on Linux (8 to 11 us;
  the board reads them 48 to 56 us after the call starts). On Windows the
  write returned after the board had read the command. See TIMING in the
  header: a bracket around a write bounds the onset only on Windows.
- Every API is within 10 us of the floor at the median in the round trip
  and the per-line stream, except IOPort's defaults and pyserial's
  `readline()`. IOPort's default blocking read waits in steps of about
  0.5 ms: its round trip is 529 us in both runs, and the fit, which takes
  the two one-way delays as equal, cannot split it (bound 261 us), so its
  poll-loop stream latency came out negative and is left out of the table.
  Its blocking read per line also costs half a core. The tuned options
  remove both, as on Windows.
- IOPort's writes beside its background reader take 11 to 16 us here,
  against seconds on Windows.
- pyserial's write takes 38 to 60 us, 4 to 6 times ysp's and the raw
  `write`, and returns 5.7 to 8.3 us before the board reads the bytes
  (ysp's and IOPort's return 40 to 45 us before). Not investigated.

#### macOS with the Teensy 4.0 echo board

The Windows measurements of this document, repeated on a Mac with the same
board: the functional checks and the round trips here, the pulses in
[Pulses on macOS](#pulses-on-macos). [macOS on a pseudo-terminal
pair](#macos-on-a-pseudo-terminal-pair) has the runs without a device.

Conditions: 2026-11-05, 13:15 to 13:46 EST. An Apple M2 Mac mini (Mac14,3,
4 P-cores and 4 E-cores), macOS 27.0.1 (26A434), AC power. Apple clang 21
(Command Line Tools), `-O2`. MATLAB R2026b Update 1 in `-batch` mode, with
`ysp_serial.mexmaca64` built from this tree. In this session ysp/rt.h's
wait on a normal thread had no critical timer ([The wait on a normal
thread](#the-wait-on-a-normal-thread)); [Pulses on
macOS](#pulses-on-macos) ran again with it, the same afternoon. The
board: the Teensy 4.0 of the Windows runs, `firmware/ysp_echo` version 2 (not flashed again; it
answered `V ysp-echo 2 teensy b l g`), Teensyduino `bcdDevice` 0x0279, on
a USB port of the Mac (not on a hub), high speed, Apple's
`AppleUSBACMData` driver, `/dev/cu.usbmodem75925601`. Every program ran at
normal priority, from a shell, as the Windows runs did. The other work on
the machine was stopped before the run. One command ran everything:

```sh
sh tests/compare/serial_macos.sh
```

That script (30 min 24 s) records the load average and the five busiest
processes before each step. The 1-minute load was 1.07 to 2.27 before
each step, except `pulse_bench` run 1, at 2.75: the bench's own MATLAB
step had held one core at 100 % in its poll loops just before, and no
other process was above 15 % of a core. That run counts as high load
(more than twice the quiet machine's 1.3), so its numbers are not pooled
into the results. The
summaries and conditions are in
`tests/compare/serial_bench/results/2026-11-05-teensy40-macos/` and
`tests/compare/serial_pulse/results/2026-11-05-teensy40-macos/`.

The Windows numbers in the comparisons are from the same board on another
machine (Windows 11, Intel Core i7-1360P laptop; [Results with the
Teensy 4.0 echo board](#results-with-the-teensy-40-echo-board), [Windows:
a session under load](#windows-a-session-under-load)). A difference
between the two can come from the OS and its driver, from the machine, or from the
conditions of the run. The text below says which of these the data can
separate.

##### Functional checks

`tests/compare/serial_pulse/board_check.c` checks the port and every
output path against the board, without timing. All checks passed, also
built with ASan and UBSan and with ThreadSanitizer (no reports):

| Check | Result |
|---|---|
| Enumeration | `yser_list_ports()` lists the port; `yser_find_ports()` with the name finds it. No vid, pid or serial number on macOS, as [Enumeration, per platform](#enumeration-per-platform) says; `driver` is `""` |
| Echo | 500 `e <seq>` exchanges, every answer with the right length, sequence number and stamp order |
| DTR and RTS | `yser_set_dtr()` and `yser_set_rts()`: the board reports every change with both bits right. RTS reaches the board by itself: `AppleUSBACMData` sends the change, so the second request that `usbser.sys` needs ([RTS on usbser.sys](#rts-on-usbsersys)) is not necessary here |
| Bytes and pulses | `yser_write_byte()`, `yser_pulse()` and `yser_pulse_async()` (also with a zero width): the board stamps every byte, in order |
| Exclusive | A second exclusive open fails. On this driver `TIOCEXCL` refuses it already (`open()` gives `EBUSY`), also for an opener without `exclusive`; on a pseudo-terminal it did not ([Exclusive on macOS](#exclusive-on-macos)) |
| A nonstandard rate | `IOSSIOSPEED` accepts 250000 baud on this port (USB CDC ignores the rate) |
| ysp/device.h, its own serial transport | A TriggerBox (`ydev_out_set()`, `ydev_out_pulse()`) reaches the board as bytes; a LINES device's codes 1, 0, 2, 0, 3, 0 and an RTS pulse reach it as DTR and RTS. The transport's read is left out so that the check can read the board on a second handle; open, write, lines and close are the header's |

##### Round trip and stream in C: the termios floor

`tests/compare/serial_bench/raw_posix.c` is the POSIX sibling of
`raw_win32.c`: the same exchanges, metrics and clock fit. It has three
floor modes (a blocking descriptor with `VTIME`, `select()`, `kevent()`)
and one mode through ysp/serial.h (`ysp_c`), plus a `poll()` mode for
Linux. Its stream probes were 0 to 1 ms apart, so every stream fit below
had no slope ([Stream fits of the raw
floors](#stream-fits-of-the-raw-floors)). Two runs, the second in the
reverse mode order; each cell gives run 1, run 2. 1000 round trips per
cell, no failure; 10000 stream lines per cell, none missed. Microseconds.
The one-way times are good to the fit's bound, 36 to 55 us.

| Mode | RTT median | RTT p99 | Write call median | Host to board | Board to host, median / p99 | Stream latency, median / p99 | CPU % |
|---|---|---|---|---|---|---|---|
| block | 122.1, 124.7 | 147.5, 150.8 | 4.3, 6.8 | 61.5, 66.3 | 60.7, 58.2 / 79.9, 81.3 | 83.5, 73.7 / 184.6, 164.3 | 1.2, 1.2 |
| select | 124.1, 124.2 | 148.5, 148.6 | 6.6, 6.6 | 67.2, 64.1 | 57.1, 61.3 / 76.3, 78.8 | 80.4, 81.4 / 172.1, 183.6 | 1.6, 1.6 |
| kqueue | 125.4, 124.3 | 150.8, 154.8 | 6.7, 6.7 | 62.0, 60.6 | 63.1, 63.6 / 82.8, 84.2 | 84.5, 78.9 / 171.3, 168.3 | 1.5, 1.5 |
| ysp_c (ysp/serial.h) | 134.6, 131.5 | 157.9, 156.8 | 13.6, 13.5 | 62.7, 64.3 | 71.5, 67.8 / 86.6, 83.9 | 83.5, 78.3 / 176.4, 169.4 | 1.6, 1.6 |

The bytes-available query (`FIONREAD`, or `yser_available()`) costs 0.8 to
1.0 us median. The largest stream latency was 11.1 ms (block, run 1, one
line); every other cell stayed under 0.51 ms.

- **ysp/serial.h is at the floor.** Its round trip is 7 to 12 us longer at
  the median than the `select()` floor and 7 to 9 us at p99. The write call
  is 7 us longer (13.5 against 6.6 us): with the async worker alive, a
  write takes the worker's lock and cancels a pending trailing byte (see
  [Async pulse](#async-pulse)). The stream latency is the floor's.
- **The three waits are the same** within the run-to-run spread, so
  `select()`, which ysp/serial.h uses, costs nothing against `kevent()`.
- **Against Windows** (the raw Win32 floor: RTT 167 to 229 us median, 303
  to 399 us p99; stream 121 to 155 us median, 269 to 394 us p99): the macOS
  floor is 45 to 105 us shorter at the median and about half at p99. Most
  of it is the write. On `usbser.sys` a write returns after the board has
  read the command (128 to 170 us); on `AppleUSBACMData` it returns when
  the driver has the bytes (4 to 7 us), and the board reads the command
  about 60 us later. That is a property of the driver, not of the run: it
  is the same in every mode and both runs. The rest (host to board 60 to
  67 us against 78 to 104 us; board to host 57 to 64 us against 71 to
  128 us) mixes the driver, the host controller and the machine, which
  this data cannot separate. The spread between opens is not: on Windows
  the median of one open moved by 100 to 150 us ([Audit](#audit-is-the-comparison-fair),
  difference 7). Here the median of a mode moved by at most 3 us between
  the two runs, and the three floor modes agree within 4 us.

##### Round trip and stream in MATLAB

`serial_bench.m` with `ysp_serial` and `serialport`, two runs (run 1:
serialport, then ysp; run 2: the reverse). IOPort did not run: Psychtoolbox
is not installed on this Mac. Each cell gives run 1, run 2. No failure, no
missed line. Microseconds.

| API | Read | RTT median | RTT p99 | Host to board | Board to host, median / p99 |
|---|---|---|---|---|---|
| ysp | blocking | 132.5, 131.8 | 153.7, 159.2 | 64.0, 63.8 | 68.2, 68.2 / 87.9, 87.0 |
| ysp | poll | 109.6, 110.1 | 131.1, 131.4 | 57.3, 56.5 | 52.2, 52.4 / 71.8, 72.0 |
| serialport | blocking | 775.5, 737.2 | 1453, 1499 | 117.3, 125.5 | 653.8, 609.9 / 1289, 1295 |
| serialport | poll | 737.0, 742.1 | 1248, 1247 | 127.5, 125.8 | 611.2, 616.2 / 1125, 1130 |

| API | Stream mode | Latency median | Latency p99 | Max | CPU, % of one core |
|---|---|---|---|---|---|
| ysp | blocking read per line | 93.6, 99.3 | 189.4, 188.9 | 3271, 3353 | 5.3, 5.0 |
| ysp | poll loop | 62.1, 71.9 | 162.1, 160.1 | 235, 188 | 100.3, 100.2 |
| ysp | async reader, its stamp | 90.1, 90.0 | 119.0, 118.5 | 147, 196 | 3.2, 3.3 |
| serialport | blocking read per line | 679.3, 669.7 | 1301, 1300 | 2025, 1976 | 103.9, 104.0 |
| serialport | poll loop | 720.2, 741.5 | 1333, 1352 | 1646, 1705 | 101.6, 101.5 |
| serialport | callback, `evt.AbsTime` | 939.2, 931.5 | 1659, 1658 | 6555, 7434 | 77.7, 75.0 |

Call costs, median (p99): write of 1 to 512 bytes, ysp 9.2 to 9.5 (9.6 to
15.2), serialport 65 to 68 (80 to 682); read with nothing waiting, ysp 1.9
to 2.3 (5.3 to 6.8); bytes available, ysp 1.7 to 2.0, serialport 9.2 to
10.4; a write beside the running async reader, ysp 15.7 to 15.9 (47 to
73); open, ysp 1252 to 1279 us, serialport 12.0 to 12.2 ms; port list, ysp
61 us, serialport 220 to 228 us.

- **The MEX binding adds nothing measurable to the C path:** its blocking
  round trip (132 us) equals `ysp_c`'s (132 to 135 us). Its poll loop is
  shorter (110 us) because the thread never sleeps.
- **serialport is 5.6 to 5.9 times ysp's round trip** (737 to 776 against 132 us
  median) and uses a whole core in every stream mode. On Windows it was 20
  times, with a 15 ms p99; here its p99 is 1.2 to 1.5 ms. Its callback
  mode is again the slowest reader.
- **Against Windows, ysp:** round trip 132 against 172 to 292 us median,
  p99 154 to 159 against 279 to 424 us; async stamp 90 against 152 us
  median, 119 against 350 to 380 us p99. The round-trip part is the write
  of the floor above. A blocking read per line had a single latency of
  3.3 ms in each run, against 1.1 ms on Windows; its p99 stayed under
  0.19 ms.

#### Stream fits of the raw floors

`raw_win32.c` sends the 200 echo probes before and after each stream 0 to
1 ms apart. The fit keeps the best exchange of each 200 ms, so a block of
probes that fits in one 200 ms bucket gives one point, and with fewer
than 3 points the fit has no slope: it maps board stamps with the median
offset alone, and the board's rate error (10 to 18 ppm on these
machines) moves the stamps by up to about 90 us over the 10 s stream.
The Python bench spaces its probes 2 to 3 ms apart for this reason.

On Linux the exchanges are short (82 us), each block fell in one bucket,
and every `raw_posix.c` stream fit had 2 points and 0 ppm; its stream p99
was 111 to 120 us. With the probes 2 to 3 ms apart the fits had a slope
(-17.8 to -18.2 ppm, as every Python cell's) and the p99 was 44 to 48 us.
Only the second runs are in [Results on Linux](#results-on-linux).

On Windows the exchanges took 0.08 to 0.16 ms more, and most blocks crossed
a bucket boundary. Of the 20 committed `raw_win32.c` stream cells
(`tests/compare/serial_bench/results/2026-10-11-teensy40-audit/raw*` and
`tests/compare/serial_bench_py/results/2026-10-12-teensy40/raw*`), 18 had
3 points and a slope of 10.0 to 14.7 ppm, inside the 10.8 to 16.5 ppm of
the Python cells of the same session. Two had 2 points and no slope:
`raw_sync_txmask` in the 2026-10-12 run 2 (median 129.8 us, p99 302) and
`raw_ovl` in the audit's run 2 (131.2, 274). Neither stands out from the
other modes of its run (175.2 and 453; 127.8 and 269). So the Windows raw
stream rows stand, but each rests on 2 or 3 points, two of them from one
block: read their p99 as good to a few tens of microseconds.
`raw_win32.c` spaces its probes 0 to 1 ms apart; space them 2 to 3 ms
apart, as `raw_posix.c` does, before it is run again.

On macOS (2026-11-05, [Round trip and stream in C: the termios
floor](#round-trip-and-stream-in-c-the-termios-floor)) `raw_posix.c`
spaced its probes 0 to 1 ms apart, and the exchanges took 122 to 135 us.
All 8 of its stream fits had 2 points and 0 ppm
(`tests/compare/serial_bench/results/2026-11-05-teensy40-macos/raw*`), as
on Linux; its stream p99 was 164 to 184 us. In the MATLAB runs of the same
session, `ysp`'s `line` and `poll` fits had 2 points too (p99 160 to
189 us); its `async` fits had 3 points and -16.8 and -18.1 ppm (p99 119
us), and `serialport`'s had 4 or 5 points and -15.4 to -21.5 ppm. So the
macOS stream latencies of the 2-point cells carry the board's rate error,
up to about 100 us at the ends of the stream. On Linux the same defect
raised the p99 from 44 to 48 us to 111 to 120 us; on macOS its size is not
measured, because the cells have not been run again with the probes 2 to
3 ms apart. `raw_posix.c` in the tree spaces them so. `serial_bench.m`
spaces them 0 to 1 ms apart
(`sb_ysp.m`, `sb_serialport.m`, `sb_ioport.m`); `serialport`'s round
trips are long (737 to 776 us median), so its probe blocks crossed bucket
boundaries.

#### Python async reader

The reader of [The async readers](#the-async-readers), measured on
Windows.
Conditions: 2026-10-11, the machine of the audit runs (Windows 11
10.0.26200, Intel Core i7-1360P, AC power, the shared guard waited for a
quiet machine), CPython 3.12.11, the `ysp-serial` wheel built with
MSVC 14.51, the Teensy 4.0 echo board on COM3.
`bindings/python/ysp_serial/tests/test_async_device.py`, two runs; each
cell gives run 1, run 2. Each test opens the port again. The latency method
is the bench's: 200 echo exchanges before and after each stream, the best
one in each 200 ms, a line through them. Python sends its probes faster than
MATLAB, so the test spaces them 2 to 3 ms apart; closer, each set fell in
one or two 200 ms buckets and the fit had too few points for a slope. The
fit bound was 59 to 139 us. Times in microseconds. Run 2 fell in the slow
cluster of audit difference 7: its blocking echo round trip was 341 us
median against 170 us in run 1.

Stream, 10000 lines at 1000 per second, no line missed and no overflow in
any cell:

| Mode | Latency median | Latency p99 | CPU, % of one core |
|---|---|---|---|
| blocking `read(26, 0.2, all=True)` per line, `now()` after it | 154.5, 247.3 | 437, 428 | 5.0, 7.5 |
| async reader, its stamp; main thread in `time.sleep(0.1)`, then `async_read()` | 145.9, 213.5 | 364, 406 | 3.1, 5.0 |
| async reader, its stamp; main thread in `async_wait()`, then `async_read()` | 151.2, 157.0 | 383, 338 | 5.8, 6.1 |
| the same, `now()` after `async_read()` returned | 180.0, 185.8 | 420, 375 | |

Every line came in two reads (20000 reads for 10000 lines); the stamp is
the read with the newline. With `time.sleep(0.1)` the ring held at most
103 and 120 lines.

Echo round trip, 1000 exchanges per cell, median / p99, run 1; run 2:

| Read | Run 1 | Run 2 |
|---|---|---|
| blocking `read(35, 1, all=True)`, no reader | 169.6 / 316 | 341.1 / 569 |
| write to the reader's stamp | 168.3 / 337 | 374.0 / 627 |
| write to the return of `async_read()` | 178.4 / 355 | 419.8 / 696 |

A one-byte write, 200 per cell, median / p99:

| Reader | Run 1 | Run 2 |
|---|---|---|
| none | 216.9 / 389 | 219.4 / 451 |
| waiting for a byte | 243.2 / 828 | 230.0 / 457 |
| receiving 1000 lines per second | 250.4 / 384 | 245.1 / 453 |

What it shows:

- The Python reader's stamp is as early as the MEX reader's (152.5 and
  153.2 us median, p99 350 and 380 us, 3.9 and 2.6 % CPU) in run 1: 145.9
  and 151.2 us median, p99 364 and 383 us, 3.1 % CPU with the same
  `sleep(0.1)` consumer. It is the same thread on the same C path. Run 2
  is 6 to 68 us later at the median, inside the 100 to 150 us that a median
  moves from one open to the next (audit difference 7).
- The stamp does not depend on how the program collects the lines. A
  program that collects every 0.1 s gets lines 50 ms old on average, but
  each line keeps the time it arrived.
- With `async_wait()`, a line reaches Python 29 us after the reader's
  stamp (median, both runs), and the process uses 1 to 3 % more of a core
  than with `sleep(0.1)`.
- In the same open, the reader's stamp is within 33 us of a blocking read's
  `now()` at the median, and a blocking read per line uses 5 to 7.5 % of a
  core. The reader gains nothing per line over a dedicated blocking read;
  it gains a stamp that does not wait for the interpreter.
- A write beside the running reader costs what it costs without one: the
  medians differ by 11 to 34 us, the p99 by less than 10 us except one
  cell (828 us, run 1, reader waiting). IOPort's took 2 to 4 s.

### Pulses: onset and width

This section records when a trigger pulse arrives at a USB serial device
and how wide it is there, for each API that can send one. The device is
the echo board, not a trigger box, and the edge is the board's receive
time, not an electrical edge. A trigger box adds its own delay from receipt
to output.

Two rules for the width ran on Windows: from the onset write's return
([Windows: the width from the write's
return](#windows-the-width-from-the-writes-return)) and from its start,
the header's rule ([Windows: the width from the write's
start](#windows-the-width-from-the-writes-start)). The header's TIMING
numbers for Windows come from the second.

#### How the bench measures

`tests/compare/serial_pulse/pulse_bench.c` (C) and `pulse_bench.py`
(Python) send pulses to `firmware/ysp_echo` version 2. A byte pulse is
`0x55`, a wait, then `0x00`; the board stamps each byte (`b` mode). A line
pulse is DTR low-high-low; the board stamps each change of DTR and RTS
(`l` mode). Each stamp is `micros()` at the first pass of `loop()` that sees
the byte or the line state. The longest pass (`g`) was 6 or 7 us in all
1068 reports, so a stamp is at most 7 us after the board's USB interrupt.
`pulse_stats.py` computes the numbers below.

- **Onset latency:** the board's first edge, mapped to the host clock,
  minus the host time before the call. The map is the clock fit of
  [What the bench measures](#what-the-bench-measures): 10 `e` probes before
  each block of 20 pulses, the shortest exchange of each 200 ms, a line
  through those points, symmetric one-way delays assumed. A mapped time is
  good to the largest half path of the points that the fit used: 108 to
  331 us per cell, 39 to 104 us at the best point. All modes share this
  bound, so a difference between two modes is better known than either
  value.
- **Width error:** the board's trailing stamp minus its leading stamp,
  minus the requested width. It does not use the fit.
- **Call cost:** the host time after the call minus the time before it.
  For `yser_pulse` this includes the width; the tables give it minus the
  width.
- **Missed:** a pulse without both board edges.

Conditions: 2026-10-12, Windows 11 Enterprise 10.0.26200, Intel Core
i7-1360P, AC power, each session under the shared timing guard. Teensy 4.0
on COM3 (native USB high speed, Windows' in-box `usbser.sys`), firmware
version 2. C: MSVC 2022 `/O2`, ysp/serial.h with the width timed from the
onset write's return and an async call that writes the onset itself,
normal process priority, async worker at `TIME_CRITICAL`. Python: CPython
3.13.7, pyserial 3.5, ysp-serial built from the same tree. Each cell: its
own open, 200 pulses 50 to 150 ms apart, at 1, 2, 5 and 10 ms. Two runs,
the second in the reverse order, 16 minutes each. The summaries and
conditions are in
`tests/compare/serial_pulse/results/2026-10-12-teensy40/`.

The modes:

| Mode | Calls |
|---|---|
| ysp_pulse | `yser_pulse(p, 0x55, 0x00, w)` |
| ysp_pulse_async | `yser_pulse_async(p, 0x55, 0x00, w)` |
| ysp_dtr | `yser_set_dtr(1)`, `yrt_sleep_until(return + w)`, `yser_set_dtr(0)`. ysp/serial.h has no line pulse call |
| raw_byte | `WriteFile` (non-overlapped handle), the same wait, `WriteFile` |
| raw_dtr | `EscapeCommFunction(SETDTR)`, the same wait, `CLRDTR` |
| ysp_py_pulse, ysp_py_pulse_async | `Port.pulse`, `Port.pulse_async` |
| ysp_py_dtr | `Port.set_dtr(True)`, `time.sleep(w)`, `set_dtr(False)` |
| pyserial_sleep | `Serial.write(b'\x55')`, `time.sleep(w)`, `write(b'\x00')` |
| pyserial_busy | the same with a `perf_counter` busy wait |
| pyserial_dtr | `Serial.dtr = True`, `time.sleep(w)`, `dtr = False` |

#### Windows: the width from the write's return

No byte or DTR pulse was missed: 0 of 19200 (runs 1 to 3).

Onset latency and call cost, 1600 pulses per mode (4 widths, 2 runs).
Times in microseconds.

| Mode | Onset median | Onset p5 / p95 / p99 / max | Cell medians | Call median / p99 / max |
|---|---|---|---|---|
| ysp_dtr | 82.8 | 60.1 / 114 / 140 / 264 | 73 to 105 | 385 / 636 / 5206 |
| raw_dtr | 101.8 | 71.7 / 136 / 157 / 299 | 82 to 110 | 395 / 647 / 1230 |
| ysp_py_dtr | 102.4 | 75.3 / 135 / 161 / 216 | 92 to 114 | 422 / 645 / 804 |
| pyserial_dtr | 148.7 | 108 / 199 / 231 / 1270 | 135 to 168 | 437 / 685 / 1663 |
| ysp_pulse_async | 176.0 | 124 / 232 / 275 / 355 | 158 to 195 | 462 / 737 / 1240 |
| raw_byte | 179.0 | 120 / 241 / 278 / 373 | 159 to 197 | 423 / 712 / 1068 |
| ysp_pulse | 184.7 | 125 / 251 / 311 / 511 | 161 to 201 | 783 / 1354 / 1716 (minus w) |
| ysp_py_pulse | 196.4 | 135 / 275 / 354 / 600 | 173 to 208 | 771 / 1348 / 1842 (minus w) |
| ysp_py_pulse_async | 198.5 | 139 / 264 / 309 / 430 | 187 to 205 | 509 / 812 / 1034 |
| pyserial_sleep | 244.3 | 175 / 328 / 407 / 570 | 215 to 271 | 480 / 830 / 963 |
| pyserial_busy | 248.4 | 181 / 327 / 395 / 714 | 235 to 261 | 495 / 810 / 1115 |

Width error (board width minus requested), 400 pulses per cell (2 runs).
Microseconds.

| Mode | Width | Median | p5 | p95 | p99 | Max | Min |
|---|---|---|---|---|---|---|---|
| ysp_pulse | 1 ms | +362 | +172 | +571 | +688 | +777 | +98 |
| ysp_pulse | 5 ms | +424 | +214 | +600 | +661 | +1063 | +99 |
| ysp_pulse_async | 1 ms | +374 | +192 | +561 | +622 | +1360 | +113 |
| ysp_pulse_async | 5 ms | +377 | +197 | +602 | +676 | +730 | +123 |
| ysp_dtr | 1 ms | +340 | +166 | +517 | +583 | +1677 | +103 |
| ysp_dtr | 5 ms | +357 | +178 | +538 | +608 | +8274 | +121 |
| raw_byte | 1 ms | +372 | +169 | +583 | +669 | +1495 | +117 |
| raw_byte | 5 ms | +375 | +189 | +573 | +682 | +1037 | +121 |
| raw_dtr | 1 ms | +366 | +189 | +545 | +614 | +886 | +110 |
| raw_dtr | 5 ms | +369 | +186 | +527 | +618 | +756 | +103 |
| ysp_py_pulse | 1 ms | +289 | +143 | +516 | +593 | +643 | +107 |
| ysp_py_pulse | 5 ms | +395 | +189 | +592 | +666 | +924 | +109 |
| ysp_py_pulse_async | 1 ms | +396 | +185 | +564 | +596 | +617 | +106 |
| ysp_py_pulse_async | 5 ms | +438 | +208 | +609 | +701 | +754 | +104 |
| ysp_py_dtr | 1 ms | +843 | +452 | +1317 | +1427 | +1804 | +138 |
| ysp_py_dtr | 5 ms | +815 | +391 | +1219 | +1346 | +1426 | +243 |
| pyserial_busy | 1 ms | +443 | +220 | +644 | +750 | +999 | +165 |
| pyserial_busy | 5 ms | +409 | +209 | +620 | +707 | +895 | +146 |
| pyserial_sleep | 1 ms | +875 | +435 | +1380 | +1463 | +1604 | +135 |
| pyserial_sleep | 5 ms | +870 | +482 | +1292 | +1436 | +1743 | +197 |
| pyserial_dtr | 1 ms | +852 | +438 | +1385 | +1458 | +1531 | +154 |
| pyserial_dtr | 5 ms | +825 | +379 | +1230 | +1378 | +1489 | +216 |

The 2 and 10 ms cells are in `summary_runs12_pooled.txt`. Their medians
are +354 to +446 us for the modes without `time.sleep` and +766 to +885 us
for the `time.sleep` modes, the same as at 1 and 5 ms.

RTS: 40 pulses per API at 5 ms (`yser_set_rts` without the DTR request,
`EscapeCommFunction(SETRTS)`, `Port.set_rts`, `Serial.rts`): 40 of 40
missed for each. The board saw no RTS change. The RTS calls cost 32 to
62 us median, which agrees: they make no USB transfer.
[RTS on usbser.sys](#rts-on-usbsersys) finds where the change is lost;
[RTS on Windows](#rts-on-windows) sends it.

Width timed from the call start (run 3, 200 pulses per cell, the same
session as a `ysp_pulse` and `ysp_dtr` control). The `_t0` modes call
`yser_write_byte()` or `yser_set_dtr()`, wait until the call start plus the
width, then write the trailing edge.

| Mode | Width | Median | p5 | p95 | p99 | Max | Min |
|---|---|---|---|---|---|---|---|
| ysp_pulse (control) | 1 ms | +356 | +164 | +563 | +628 | +687 | +110 |
| ysp_bytes_t0 | 1 ms | -50 | -105 | -1 | +24 | +50 | -207 |
| ysp_bytes_t0 | 5 ms | -41 | -106 | +30 | +99 | +651 | -186 |
| ysp_dtr (control) | 1 ms | +399 | +209 | +543 | +602 | +620 | +136 |
| ysp_dtr_t0 | 1 ms | -28 | -51 | -8 | +7 | +13 | -81 |
| ysp_dtr_t0 | 5 ms | -18 | -50 | +4 | +21 | +87 | -87 |

#### Windows: the width from the write's start

ysp/serial.h times the width of `yser_pulse` and `yser_pulse_async`
from the start of the onset write, at least `min_hold_ns` (0.25 ms) after
that write returned; `yser_pulse_async` only queues, and the worker writes
both bytes; `yser_set_rts` sends RTS on `usbser.sys` (in this session on
every driver: driver detection was not in the build). Two runs in
opposite orders, 200 pulses per cell, the same board after a replug (it
may sit on another USB port), so compare modes within this table, not
with the tables of [the width from the write's
return](#windows-the-width-from-the-writes-return). Summaries and conditions:
`tests/compare/serial_pulse/results/2026-10-12-teensy40-v060/`.

Missed: 0 of 8000 (runs 1 and 2, `ysp_rts` included) and 0 of 1800 in the
stall check below.

Width error, 400 pulses per cell. Microseconds.

| Mode | Width | Median | p5 | p95 | p99 | Max | Min |
|---|---|---|---|---|---|---|---|
| ysp_pulse | 1 ms | -57 | -114 | +12 | +84 | +643 | -169 |
| ysp_pulse | 2 ms | -39 | -103 | +26 | +98 | +408 | -216 |
| ysp_pulse | 5 ms | -24 | -92 | +45 | +85 | +238 | -193 |
| ysp_pulse | 10 ms | -22 | -91 | +46 | +104 | +546 | -172 |
| ysp_pulse_async | 1 ms | -44 | -91 | +8 | +46 | +79 | -130 |
| ysp_pulse_async | 2 ms | -26 | -79 | +12 | +34 | +69 | -173 |
| ysp_pulse_async | 5 ms | -23 | -80 | +43 | +73 | +416 | -147 |
| ysp_pulse_async | 10 ms | -22 | -70 | +35 | +79 | +159 | -183 |
| raw_byte (width from the return) | 1 to 10 ms | +352 to +456 | +202 to +265 | +529 to +590 | +630 to +940 | +1708 | +113 |

Onset and call cost, 1600 pulses per mode. Microseconds.

| Mode | Onset median | Onset p5 / p95 / p99 / max | Cell medians | Call median / p99 / max |
|---|---|---|---|---|
| ysp_dtr | 86 | 50 / 124 / 142 / 671 | 57 to 113 | 383 / 2118 / 21849 |
| ysp_rts | 118 | 74 / 172 / 221 / 439 | 102 to 141 | 395 / 2436 / 5370 |
| raw_byte | 211 | 154 / 282 / 353 / 1022 | 187 to 250 | 447 / 723 / 1702 |
| ysp_pulse | 218 | 142 / 300 / 365 / 469 | 162 to 278 | 392 / 778 / 1341 (minus w) |
| ysp_pulse_async | 267 | 136 / 376 / 408 / 529 | 163 to 332 | 20 / 48 / 1988 |

- **The width error is about the difference of the two edges'
  latencies:** -57 to -22 us median, p5 to p95 spread 91 to 137 us, p99 at
  most +104 us. Timed from the return it was +362 to +438 us median with a
  spread of about 400 us, and `raw_byte`, which times from the return,
  keeps that error here (+352 to +456 us). The medians are below 0 because the
  trailing byte arrives sooner after its write starts than the onset byte
  does: for `raw_byte`, 20 to 42 us sooner (cell medians, `off_lat`
  against `onset`).
- **`yser_pulse_async` returns in 20 us median, 48 us p99**, against 462 us
  median for a call that writes the onset itself. One call in 1600 took 1988 us; the bench does not
  show why (the caller runs at normal priority, so a preemption is the
  likely cause, not a lock: the state lock is never held across I/O).
- **The worker's wake makes the async onset later.** Pooled, the async
  onset median is 49 us after the synchronous one (267 against 218 us),
  p99 408 against 365 us. Per width and run, the difference of the cell
  medians is -53 to +116 us, so the wake cost is within the cell-to-cell
  spread of either mode. The width is not affected: it starts at the
  worker's write, not at the call.
- **`yser_set_rts` reaches the board:** 0 of 1600 RTS pulses missed, onset
  118 us median, 32 us after DTR's. The call costs a DTR request (395 us
  median).
- **The DTR and RTS calls had a long tail in this session** (call p99 2.1
  to 2.4 ms, one DTR call 21.8 ms), and their bench-timed widths with it;
  the session of the return rule had a p99 of 0.64 ms. The byte writes did
  not.
  [The DTR call tail](#the-dtr-call-tail) follows it up: it recurred, in
  the raw Win32 call too, and grew with a load on the machine.

min_hold, the stall check: widths below the onset write's duration, 100
pulses per cell, the width at the board (requested plus error). Microseconds.

| min_hold | Mode | 0 ms: median / min | 0.1 ms: median / min | 0.2 ms: median / min |
|---|---|---|---|---|
| 1 ns | ysp_pulse | 430 / 140 | 373 / 151 | 335 / 136 |
| 1 ns | ysp_pulse_async | 376 / 56 | 387 / 130 | 246 / 67 |
| 0.25 ms | ysp_pulse | 515 / 351 | 599 / 411 | 477 / 348 |
| 0.25 ms | ysp_pulse_async | 457 / 341 | 419 / 344 | 422 / 341 |
| 0.5 ms | ysp_pulse | 755 / 602 | 799 / 656 | 808 / 637 |
| 0.5 ms | ysp_pulse_async | 754 / 579 | 738 / 599 | 694 / 602 |

No pulse was missed at any setting, and none collapsed to 0 on this
board: with practically no hold the shortest was 56 us, because the
trailing write itself takes time. `min_hold` sets the floor: the shortest
pulse was the hold plus 80 to 160 us. No value is better on this board;
the right value depends on the receiver's sampling period (a 2048 Hz
BioSemi samples every 488 us), so it stays a desc field with 0.25 ms as
the default, which only acts when the width is shorter than the onset
write plus the hold (about 0.65 ms here).

#### Windows: a session under load

The header's calls with driver detection ([RTS on
Windows](#rts-on-windows)); on this board's `usbser.sys` they send the
requests of the session above. One C run
(forward order, 200 pulses per cell, 1, 2, 5 and 10 ms), 2026-10-12
11:43 to 11:57, the same machine, board and port as
[The DTR call tail](#the-dtr-call-tail); conditions and summaries in
`tests/compare/serial_pulse/results/2026-10-12-teensy40-v061/`.

Missed: 0 of 4800 (6 modes, 24 cells).

| Mode | Width error median | p5 / p95 / p99 | Onset median (p99) | Call median / p99 |
|---|---|---|---|---|
| ysp_pulse | -57 to -4 us | -124 / +83 / +140 at worst | 235 us (347) | 396 / 643 us (minus w) |
| ysp_pulse_async | -46 to 0 us | -106 / +93 / +123 at worst | 294 us (402) | 21 / 83 us |
| raw_byte (from the return) | +375 to +394 us | +190 / +580 / +822 at worst | 216 us (401) | 419 / 719 us |
| ysp_dtr (from the return) | +240 to +414 us | +154 / +1834 / +9254 at worst | 87 us (165) | 343 / 4221 us |
| ysp_rts (from the return) | +320 to +448 us | +171 / +1504 / +5371 at worst | 104 us (232) | 412 / 3172 us |
| raw_dtr (from the return) | +196 to +367 us | +144 / +961 / +5399 at worst | 83 us (173) | 289 / 2720 us |

The pulse calls repeat the numbers of the session above. The DTR and RTS
rows carry the tail of the next section.

Python, ysp-serial built from the same tree (CPython 3.13.7,
pyserial 3.5), `pulse_bench.py`, two runs in opposite orders, 12:06 to
12:26, 200 pulses per cell. Missed: 0 of 11200.

| Mode | Width error median | p99 | Onset median (p99) | Call median / p99 |
|---|---|---|---|---|
| ysp_py_pulse | -53 to -1 us | +254 to +1845 us | 236 us (384) | 392 / 1240 us (minus w) |
| ysp_py_pulse_async | -46 to -1 us | +30 to +126 us | 326 us (504) | 34 / 84 us |
| ysp_py_dtr (`time.sleep`) | +617 to +808 us | +3170 to +5452 us | 103 us (195) | 374 / 2614 us |
| ysp_py_rts (`time.sleep`) | +655 to +767 us | +3657 to +6876 us | 127 us (231) | 394 / 3300 us |
| pyserial_sleep | +647 to +749 us | +1513 to +4000 us | 273 us (443) | 452 / 1688 us |
| pyserial_busy | +398 to +433 us | +936 to +5669 us | 279 us (455) | 448 / 2432 us |
| pyserial_dtr | +672 to +731 us | +1780 to +5948 us | 156 us (272) | 376 / 2425 us |

- `Port.pulse` and `Port.pulse_async` keep the C error (-53 to -1 us
  median); `Port.set_rts` reaches the board (0 of 1600 missed).
- The tails are longer than in the Python session of the return rule,
  for every library: pyserial's byte writes took more than 1 ms in 1.4 to 2.3 % of
  calls, against 0 to 0.06 % then, and `Port.pulse`, which times the
  width on the caller's thread at normal priority, had a p99 of +1845 us
  at 1 ms (+593 us then). `Port.pulse_async`, whose worker runs at
  TIME_CRITICAL, stayed at +126 us p99. The machine carried the load of
  the next section (two `find /` and one `python` at one core each).
  Under a load like this, prefer `pulse_async`.
- `call_tail.py`: DTR and RTS calls over 1 ms in 4.3 to 6.9 % (ysp) and
  3.3 to 4.2 % (pyserial), against 0 to 0.12 % in the Python session of
  the return rule.

#### The DTR call tail

In the session of the start rule the DTR and RTS calls had a p99 of 2.1
to 2.4 ms, against 0.64 ms in the session of the return rule. Rerun and taken apart on
2026-10-12, the same machine and board. Share of calls (onset and
trailing) longer than 1 ms, from the raw CSV files:

| Session (local time) | Load besides the bench | ysp_dtr | ysp_rts | raw_dtr | raw_byte |
|---|---|---|---|---|---|
| Return rule, runs 1 to 3 (07:56 to 08:31) | none found | 0.12 to 0.19 % | (not sent) | 0.00 to 0.12 % | 0.00 to 0.06 % |
| Start rule, runs 1 and 2 (09:58 to 10:21) | one `find /` (from 09:37) | 4.19 to 4.75 % | 4.62 % | (not run) | 0.19 to 0.31 % |
| Start rule again (11:17 to 11:21) | two `find /` | 5.25 % | 2.12 % | 4.75 % | 0.50 % |
| load a (11:25) | two `find /` | 2.50 % | | 5.50 % | 0.00 % |
| load b (11:26) | a + two CPU spinners | 5.75 % | | 7.00 % | 0.50 % |
| load c (11:28) | a + two more `find /` | 17.5 % | | 10.0 % | 0.25 % |
| Under load, the run above (11:43 to 11:57) | two `find /` | 6.25 % | 7.25 % | 3.00 % | 0.25 % |

- **It recurs**, and it is not ysp/serial.h's: `raw_dtr`
  (`EscapeCommFunction` on a handle of its own) has it as much as
  `ysp_dtr`, and `ysp_dtr` makes one request, so the second request of
  `yser_set_rts` is not the cause either. Byte writes on the same port in
  the same sessions stay at 0 to 0.5 %.
- **It came with a load.** Two `find /` processes, started by other
  sessions' shells at 09:37 and 10:45 and orphaned (their parents had
  exited), ran through every session after 09:37 at one core each: 94 %
  of their CPU time in the kernel, and 1.27 million and 0.37 million open
  handles at 11:35. The session of the return rule ended before the first
  one started. From 11:24 a third process of another session (`python`,
  reading stdin) also ran at one core. Two more `find /` of the bench's own raised the DTR share from
  2.5 to 5.5 % to 10 to 17.5 % (load c); two user-mode CPU spinners
  raised it less (load b). The board was also unplugged and plugged in
  again between the sessions of the two rules; the dose step of load c
  is on one plug.
- **Not shown:** which kernel path makes a DTR request wait on that load
  while a bulk write does not. A guess would be the queue in which
  `usbser.sys` handles the line-state request; no trace was taken.
- **Not done:** the run with the two orphaned processes gone. Stopping
  processes of other sessions was refused here; the user can end them
  (`find.exe`, PIDs 19808 and 31020 on 2026-10-12) and rerun
  `pulse_bench COM3 out 200 modes=ysp_dtr,raw_dtr,raw_byte widths=1`.
- For a rig: a DTR or RTS trigger is as good as the machine is quiet. In
  these sessions the guard admitted the run (CPU load at or below 20 %),
  yet 3 to 7 % of the line calls took more than 1 ms. The request still
  reached the board on time (DTR onset p99 165 us); the call returned
  late. So a width timed from the call's return grows by the delay
  (`ysp_dtr` p99 up to +9.3 ms), and a width timed from its start
  (ysp/device.h, [docs/device.md](device.md#outputs))
  only when the onset call returns after the width: p99 +664 us at 1 ms,
  +18 us at 5 ms. A byte pulse was not affected.

#### Pulses on Linux

`pulse_bench.c` has a POSIX raw layer: `raw_byte` writes
to a blocking descriptor in raw termios, `raw_dtr` and `raw_rts` use
`ioctl(TIOCMBIS)` and `TIOCMBIC`. The ysp modes are unchanged. Two runs
in opposite orders, 200 pulses per cell, 1, 2, 5 and 10 ms, 2026-10-12
13:26 to 13:49, on the machine and board of [Results on
Linux](#results-on-linux) (`cdc_acm`, idle desktop). RLIMIT_RTPRIO 50 from
`limits.conf`, so the async worker ran SCHED_FIFO 1 (ysp/rt.h's rule).
Conditions and summary:
`tests/compare/serial_pulse/results/2026-10-12-teensy40-linux/`.

Missed: 0 of 14400 (9 modes, 72 cells).

| Mode | Width error median | p5 / p95 / p99 at worst | Onset median (p99) | Call median / p99 |
|---|---|---|---|---|
| ysp_pulse | 0.0 to +0.2 us | -30 / +18 / +30 | 48 us (67) | 9.9 / 14.9 us (minus w) |
| ysp_pulse_async | 0.0 to +0.2 us | -31 / +20 / +31 | 55 us (85) | 1.2 / 3.0 us |
| ysp_bytes_t0 | 0.0 to +0.2 us | -22 / +19 / +24 | 47 us (66) | 10.5 / 17.6 us |
| raw_byte (from the return) | +1.0 to +3.2 us | -14 / +39 / +39 | 48 us (65) | 9.3 / 15.2 us |
| ysp_dtr (from the return) | +49 to +50 us | +41 / +58 / +68 | 25 us (32) | 50.4 / 66.7 us |
| ysp_rts (from the return) | +49 us | +38 / +57 / +63 | 25 us (31) | 50.3 / 63.9 us |
| ysp_dtr_t0 | -1.0 to -0.8 us | -6 / +3 / +6 | 24 us (31) | 50.2 / 62.9 us |
| raw_dtr (from the return) | +49 to +50 us | +42 / +61 / +67 | 24 us (31) | 50.3 / 66.8 us |
| raw_rts (from the return) | +49 to +50 us | +41 / +58 / +65 | 25 us (31) | 50.3 / 66.2 us |

Onsets are good to the fit bound, 35 to 56 us; widths are not, because
the board stamps both edges.

- A byte write returns in 9 to 10 us, and the byte reaches the board 47
  to 48 us after the call starts. A width from the write's return or
  from its start is the same here (raw_byte +1 to +3 us), because both
  writes wait the same; on Windows the write returned after the byte
  arrived, which is why the width starts at the write's start
  ([Windows: the width from the write's
  start](#windows-the-width-from-the-writes-start)).
- A DTR or RTS call returns after about 50 us, and the edge reaches the
  board 25 us after the call starts, inside the call. A width timed from
  the return is the call's length too long (+49 us); from the call's
  start (ysp_dtr_t0) it is 1 us short. Use `yser_pulse_off_at_ns()` with
  the start time.
- `yser_pulse` and `yser_pulse_async` match within 0.2 us at the median
  (their p99 differ by up to 7 us), so the FIFO worker times the trailing
  edge as well as a caller that blocks; it returns in 1.2 us (20 us on Windows) and adds 7
  us to the onset (its wake).
- The width's p5 to p95 spread is 26 to 51 us, against 91 to 137 us on
  Windows with the same board, and smaller than a high-speed microframe
  (125 us), so the header's TIMING does not call the frame period a
  floor.
- The DTR and RTS call tail of Windows ([The DTR call
  tail](#the-dtr-call-tail)) is not here: the longest DTR or RTS call
  took 90 us in 8000.

#### Pulses on macOS

`pulse_bench.c` and `device_pulse.c` build on POSIX; the raw modes use
`write()` and `ioctl(TIOCMBIS / TIOCMBIC)`. Seven modes, widths 1, 2, 5 and
10 ms, the method of [How the bench measures](#how-the-bench-measures),
with ysp/rt.h's critical timer on macOS ([The wait on a normal
thread](#the-wait-on-a-normal-thread)):
`sh tests/compare/serial_macos.sh skip=raw,matlab`, 2026-11-05
14:21 to 14:45 EST, the Mac, board, port and build flags of [macOS with
the Teensy 4.0 echo board](#macos-with-the-teensy-40-echo-board). The
1-minute load was 1.16 to 1.54 before each step, so both runs are pooled.
Spotlight's `corespotlightd` was at 39 % of a core before the second
device run. 400 pulses per cell (two runs, 200 each, opposite orders).
Missed: 0 of 11200 (and 0 of 2400 in ysp/device.h). The fit's bound was
57 to 82 us. Summaries:
`tests/compare/serial_pulse/results/2026-11-05-teensy40-macos-rt0101/`.

Width error, median (p5 / p99), microseconds. For ysp_pulse, "was"
gives its median in the session's earlier run without the critical timer
(run 2, 13:15 to 13:46):

| Mode | 1 ms | 2 ms | 5 ms | 10 ms | Max |
|---|---|---|---|---|---|
| ysp_pulse | -31 (-102 / +23) | -13 (-92 / +30), was +672 | -7 (-63 / +37), was +2186 | -12 (-74 / +35), was +2242 | +87 |
| ysp_pulse_async | -13 (-85 / +4) | -14 (-98 / +9) | -9 (-63 / +19) | -10 (-69 / +42) | +84 |
| ysp_dtr (from the return) | +148 (+132 / +262) | +148 (+131 / +242) | +150 (+133 / +252) | +149 (+134 / +294) | +415 |
| ysp_rts (from the return) | +150 (+131 / +280) | +150 (+132 / +235) | +150 (+134 / +302) | +149 (+133 / +266) | +4618 |
| raw_byte (from the return) | +10 (-22 / +25) | +10 (-21 / +25) | +10 (-44 / +96) | +12 (-26 / +47) | +189 |
| raw_dtr (from the return) | +152 (+133 / +247) | +151 (+132 / +289) | +152 (+132 / +271) | +147 (+132 / +308) | +6898 |
| raw_rts (from the return) | +150 (+132 / +242) | +148 (+131 / +266) | +152 (+134 / +248) | +149 (+132 / +248) | +564 |

Onset, median (p99): byte 76 us (192) raw and 89 us (208) through
`yser_pulse()`, 104 us (242) through `yser_pulse_async()`; DTR and RTS 83
us (172 to 239). Call, median (p99): `yser_pulse()` 21 us (63) without the
width, `yser_pulse_async()` 6.4 us (63), a DTR or RTS call 157 to 159 us
(312 to 380).

- **No quarter-to-half overshoot.** `yser_pulse()` is -31 to
  -7 us at the median, p99 at most +37 us, and every mode whose wait the
  bench makes on its own thread follows it.
- **What is left in the line modes is the line call.** The bench's own
  DTR and RTS modes time the width from the return of the onset call,
  which takes 157 to 159 us; the board sees each change about 83 us after
  its call starts. So the width is the call's duration too long: +147 to
  +152 us. ysp/device.h times the width from the start of the leading
  write, and its LINES pulses are -10 to -8 us (docs/device.md). The byte
  write returns in 21 us, so raw_byte is +10 to +12 us. Without the
  critical timer the same line modes were +378 to +2433 us.
- **The line call has a rare tail:** 3 of 12,800 DTR and RTS calls took
  more than 1 ms (the longest 2975 and 4191 us), in both runs, in the raw
  and the ysp modes alike. The two largest width errors (+4618 and
  +6898 us) are in the cells of those calls. On Windows, 0.12 to 0.19 %
  of these calls did on a quiet machine ([The DTR call
  tail](#the-dtr-call-tail)); here 0.02 %.
- **A `yser_pulse()` byte arrives 13 us after a raw `write()` byte** (89
  against 76 us median onset). The worker's lock on the write path
  ([Async pulse](#async-pulse)) is a likely part of that; it was not
  traced.

#### The wait on a normal thread

In the session's first pulse run, without a critical timer, every width
timed on the caller's thread was too long by a quarter to a half of its
sleep: `yser_pulse()` +0.7, +2.2 and +2.2 ms at 2, 5 and 10 ms (median,
run 2), +4.7 ms at 10 ms in run 1. It was the same for bytes, DTR and
RTS, and for the raw modes, in which the bench waits itself, so the port
and ysp/serial.h were not the cause. At 1 ms, `yser_pulse()` sleeps about
0.77 ms (its deadline counts from the start of the onset write), and the
excess of that sleep fell mostly inside the 200 us spin window: -18.5 us
median, but +213 and +238 us at p95 and p99. `yser_pulse_async()`, whose
worker runs at `YRT_POLICY_TIME_CONSTRAINT`, was -17 to -14 us median.
The cause is the wait.

`tests/compare/serial_pulse/wait_leeway.c` measures the wait alone,
without a port: 100 waits of each width on the main thread, at its default
scheduling (QoS class `USER_INTERACTIVE`, 0x21). The same session and
conditions, after the bench (1-minute load 1.21 to 1.25). Lateness (wake
minus deadline), median (max), microseconds:

| Wait | 1 ms | 2 ms | 5 ms | 10 ms |
|---|---|---|---|---|
| `yrt_sleep_until()`, no spin | 266 (291) | 516 (539) | 1267 (1295) | 2517 (2548) |
| `yrt_sleep_until()`, 200 us spin (the default) | 15.4 (29) | 266 (302) | 1017 (1040) | 2268 (2293) |
| `mach_wait_until()` | 263 (284) | 514 (542) | 1266 (1289) | 2516 (2605) |
| `nanosleep()` after `QOS_CLASS_USER_INTERACTIVE` | 265 (435) | 514 (522) | 1267 (1306) | 2520 (2568) |
| `kevent()` timer, `NOTE_CRITICAL`, absolute | 33.9 (66) | 35.8 (312) | 35.4 (77) | 37.8 (9281) |

Here a wait of a normal thread wakes a quarter of its length late, with
almost no spread. `nanosleep()` and `mach_wait_until()` agree; the thread's QoS
class does not change it, and neither does the latency tier 0 of
`taskpolicy -l 0` (2516 us at 10 ms). This matches Darwin's timer
coalescing, in which the kernel gives a timer of an unprivileged thread a leeway proportional
to its interval. A spin window covers only its own length, so the default
200 us spin covers a wait up to about 1 ms. A timer flagged
`NOTE_CRITICAL` wakes 34 to 38 us late at the median at every length.
On that normal thread, one wait in 400 was 9.3 ms late. A
`TIME_CONSTRAINT` thread is not coalesced: in [docs/rt.md](rt.md) such a
thread's 2 ms `nanosleep()` woke 10 to 16 us late, and the async worker's
widths above agree. In the bench the excess was half of the sleep in most
cells of 1 to 5 ms and a quarter in most cells of 10 ms. In four cells
the two runs had different levels: raw_dtr and raw_rts at 5 ms, +2391 and
+2384 us in run 1 against +1183 and +1185 us in run 2; ysp_dtr and
ysp_pulse at 10 ms, +4878 and +4682 us in run 1 against +2433 and +2242 us
in run 2. This program saw a quarter at every
length. What sets the level for a given wait is not known.

So on macOS, ysp/rt.h's wait on a caller's thread uses the critical
timer. Without it, `yser_pulse()` and every `yrt_sleep_until()` or
`yrt_sleep_ns()` on a caller's thread were late by a quarter of the wait
or more; docs/rt.md's macOS runs on elevated threads did not show it.
docs/rt.md, "The wait on macOS", has the comparison on three kinds of
thread and the design, and [Pulses on macOS](#pulses-on-macos) the pulses with it.

#### What explains the differences

These explain [the width from the write's
return](#windows-the-width-from-the-writes-return).

- **The width is long by about 0.35 ms, for every API.** The onset call
  returns 200 to 300 us after the board has the edge: a byte write takes
  423 us median and its byte arrives at 179 us. `yser_pulse`,
  `yser_pulse_async` and the bench's own modes start the width when that
  call returns, in that session for the reason "so the width does not
  include that write's own cost". The trailing edge then needs
  its own 60 to 220 us (p5 to p95) to arrive. The two add to the +340 to +440 us
  median. The p5 to p95 spread of about 400 us is mostly the spread of the
  onset call's return (184 to 602 us for `raw_byte`), not of the edges.
- **Timing the width from the call start removes most of it.** With the
  deadline at the call start, the error is the trailing edge's latency
  minus the leading edge's: -50 to -18 us median, a p5 to p95 spread of 43
  to 136 us, against about 400 us. So that reason for taking the deadline
  after the write is wrong. The cost: a width shorter than the onset call
  (0.4 to 0.8 ms here) becomes 0 on the host side. The header times the
  width from the start, with `min_hold_ns` as the floor.
- **DTR arrives 75 to 100 us before a byte.** DTR is a control request on
  endpoint 0; a byte is a bulk OUT transfer. This bench does not separate
  the reasons inside `usbser.sys` and the host controller.
- **ysp/serial.h is at the Win32 floor.** `ysp_pulse_async` and
  `ysp_pulse` match `raw_byte` within the cell-to-cell spread; `ysp_dtr`
  matches `raw_dtr`. The Python binding adds 10 to 25 us to the onset.
- **pyserial adds about 65 us to a byte onset and 45 us to a DTR onset**
  over the Win32 floor. `pyserial_busy` has the floor's width error plus
  35 to 70 us.
- **`time.sleep()` adds about 0.45 ms.** In run 1 the host-side wait of the
  `time.sleep` modes overslept by 347 to 475 us median, p95 669 to 891 us,
  on CPython 3.13.7. That is the difference between `pyserial_sleep` and
  `pyserial_busy`, and between `ysp_py_dtr` and `ysp_dtr`.
- **An async call that writes the onset itself does not return at
  once.** Its onset write is synchronous: 462 us median, 737 us p99. The
  caller gets its thread back for the width, not for the write, so the
  header's `yser_pulse_async` queues instead.
- **Rare stalls.** One `yser_set_dtr()` call took 5.2 ms (a 5 ms pulse
  became 13.3 ms), and one 2 ms async pulse became 4.4 ms. The width
  error p99 is under 0.78 ms for every mode without `time.sleep`; the
  maximum is not.

#### RTS on usbser.sys

Where an RTS change was lost, 2026-10-12, the same machine and board
(Teensyduino 1.62.0, `usbser.sys` of Windows 11 10.0.26200).

The device side keeps both bits. The core's control-request handler
(`cores/teensy4/usb.c`, `case 0x2221: // CDC_SET_CONTROL_LINE_STATE`)
stores `setup.wValue` in `usb_cdc_line_rtsdtr` for the CDC interface, and
`usb_serial.h` reads bit 0x01 for `Serial.dtr()` and bit 0x02 for
`Serial.rts()`. `firmware/ysp_echo` packs both (`read_lines()`) and reports
both (`report_lines()`). So every request that arrives is reported with its
RTS bit, and the RTS changes below that did arrive were all reported.

The host side: `tests/compare/serial_pulse/rts_probe.c` sets RTS through
each Win32 path with DTR held low and held high, reads the driver's own
state back (`IOCTL_SERIAL_GET_DTRRTS`), and records the board's reports
for 60 ms after each call. Four runs:

| Path | Driver's RTS state | Board sees the change | Call |
|---|---|---|---|
| `EscapeCommFunction(SETRTS / CLRRTS)` | changes | never | 7 to 32 us |
| `IOCTL_SERIAL_SET_RTS / CLR_RTS` | changes | never | 2 to 22 us |
| `IOCTL_SERIAL_SET_HANDFLOW`, RTS bits of FlowReplace | does not change | never | 5 to 23 us |
| SET_RTS, then the baud rate, line control or handflow set again | changes | never | 0.02 to 2.6 ms |
| `SetCommState`, `fRtsControl` | changes | every change | 2.4 to 6.6 ms |
| `EscapeCommFunction(SETRTS / CLRRTS)`, then `SETDTR` or `CLRDTR` at the DTR level the driver has | changes | every change, 8 of 8 | 0.20 to 0.53 ms |

`SetCommState` has a side effect: it also sets DTR from the DCB's
`fDtrControl`, and `GetCommState` does not report a DTR that
`EscapeCommFunction(CLRDTR)` lowered, so a get-modify-set raised DTR in
two of four sequences.

To find which request carries the line state, a hook on
`NtDeviceIoControlFile` (`tests/compare/serial_pulse/ioctl_trace.c`, an
import patch in its own process) logged what `SetCommState` sends:
GET_BAUD_RATE, GET_LINE_CONTROL, GET_CHARS, GET_HANDFLOW, SET_BAUD_RATE,
CLR_RTS, SET_DTR, SET_LINE_CONTROL, SET_CHARS, SET_HANDFLOW. Replayed one at
a time after a SET_RTS, only SET_DTR made the board report the RTS change,
with DTR already at that level.

Conclusion: `usbser.sys` records `IOCTL_SERIAL_SET_RTS` and `CLR_RTS`
without a USB request. It sends SET_CONTROL_LINE_STATE, with both bits, on
`IOCTL_SERIAL_SET_DTR` and `CLR_DTR`, also when DTR does not change. The
core and the firmware are not the cause. This is inferred from the board's
reports; no USB capture was made (USBPcap needs administrator rights).
Microsoft's page on the driver ("USB serial driver (Usbser.sys)") does not
describe its serial IOCTLs. A 2022 Cygwin change reports the same:
`EscapeCommFunction` does not set RTS or DTR on `usbser.sys` from
Windows 2000 to Windows 11, and Cygwin switched to `SetCommState`
(sourceware.org, cygwin-cvs 2022q4, "fix TIOCMBIS/TIOCMBIC not working when
using usbser.sys"). DTR did work here with `EscapeCommFunction`.

`yser_set_rts` on Windows sets RTS, then sets DTR again to the level
`IOCTL_SERIAL_GET_DTRRTS` reports ([RTS on Windows](#rts-on-windows)).
With it, 0 of 1600 RTS pulses were missed, onset 118 us median
([Windows: the width from the write's
start](#windows-the-width-from-the-writes-start)). `yser_set_dtr` needs
nothing: its request carries RTS too. On a driver that sends RTS by itself
(FTDI, `serial.sys`), the second request would repeat the state; that was
not measured, and the header sends it only on `usbser.sys`.

#### The cost of driver detection

Measured 2026-10-12 on the Teensy 4.0 (`tests/compare/serial_pulse/`,
the conditions of [Windows: a session under
load](#windows-a-session-under-load)), 100 calls each, two passes in one
session, a build without the driver walk (the second RTS request on every
driver) against the header with it:

| | Without the walk | With the walk |
|---|---|---|
| `yser_open` median (p99) | 4.90 and 4.77 ms (34.6, 9.4) | 3.92 and 4.04 ms (13.6, 12.0) |
| `yser_set_rts` median (p99) | 445 and 384 us (1422, 14576) | 297 and 434 us (3645, 1484) |
| RTS pulses missed | 0 of 400 | 0 of 800 |
| RTS onset median (pulse bench) | 117 us | 104 us |

The walk adds less to the open than the open's own spread:
the open is the driver's `CreateFile` and `SetCommState` (4 to 5 ms
median here). `yser_list_ports`, a superset of the walk, took
0.96 ms median, 1.36 ms p90 and 7.7 ms at most (100 calls, one port
listed). The RTS call does the same two requests in both versions on
`usbser.sys`, so its cost is the same within the session's spread; on
another driver the walk saves one request, which was not measured (no FTDI
or other bridge here).

To capture the requests themselves (administrator rights needed, not done
here): install USBPcap with Wireshark, start a capture on the root hub
that the Teensy is on, filter on `usb.setup.bRequest == 0x22`, and toggle
RTS with pyserial, which calls `EscapeCommFunction`:

```
python -c "import serial,time; s=serial.Serial('COM3'); [setattr(s,'rts',k%2==0) or time.sleep(0.2) for k in range(10)]"
```

With the behavior above, the capture shows the request when the port
opens and none for the ten RTS changes.

#### Recommendations

These hold for a USB CDC device on Windows `usbser.sys`; an FTDI or other
bridge has its own driver and latency timer, and a trigger box adds its own
delay. On macOS, see [Pulses on macOS](#pulses-on-macos): use ysp/rt.h 0.10.1 or
later there. Without its critical timer a width timed on the caller's
thread (`yser_pulse()`) was a quarter to a half of its sleep too long;
with it, -31 to -7 us at the median.

- Expect `yser_pulse` and `yser_pulse_async` to be within -0.22 to
  +0.10 ms of the requested width (min to p99), median -0.06 to -0.02 ms.
  Other host-timed pulses (widths timed from a write's return, the bench's
  own DTR, RTS and byte modes, pyserial) are 0.1 to 0.78 ms wider than
  requested (min to p99, without `time.sleep`), never shorter. A trigger
  input that is sampled (BioSemi's Status channel, devices_spec.md 2.3)
  needs one sample period: request at least that plus 0.25 ms, or set
  `min_hold_ns` to the sample period. A receiver that must see the width
  within a tolerance smaller than 0.2 ms needs a device-timed pulse. The BioSemi cable holds a byte for 8 ms by itself
  ([devices_spec.md](devices_spec.md), 2.3), so its width does not depend
  on the host.
- The onset varies by 0.05 to 0.15 ms (p5 to p95) and up to 0.23 ms (p5
  to p99), around a median of 0.08 to 0.25 ms after the call. The Brain
  Products TriggerBox test that devices_spec.md 2.3 cites gives a maximum
  deviation of 0.46 ms against an LPT port. Here the p5 to p99 spread
  stays under 0.24 ms, but the largest onset was 0.6 ms (C and ysp) and
  1.27 ms (pyserial DTR).
- RTS works on a CDC device under `usbser.sys` through `yser_set_rts`;
  `yser_port.rts_via_dtr` says that the port gets the extra DTR request.
  From pyserial or any other library that calls
  `EscapeCommFunction(SETRTS)`, it does not; there, use DTR or bytes.
- For the lowest onset latency, use DTR (83 to 102 us median in C) rather
  than a byte (176 to 185 us), if the device reads DTR.
- In Python, do not time a width with `time.sleep()`; use `Port.pulse` or
  `Port.pulse_async`.
- `yser_pulse_async` costs the caller 20 us and its onset about 50 us
  (median) more than `yser_pulse`'s. Use it when the caller has a frame to
  draw; use `yser_pulse` when the onset matters more than the thread.
- The header's TIMING gives the numbers of [Windows: the width from the
  write's start](#windows-the-width-from-the-writes-start).

Not run: MATLAB (the `ysp_serial` MEX pulse, IOPort `Write` with
`WaitSecs`) and an FTDI bridge. Linux ran in C ([Pulses on
Linux](#pulses-on-linux)) and macOS in C ([Pulses on
macOS](#pulses-on-macos)).
To run the bench (the
Python half needs pyserial and ysp-serial 0.5.0.2 or later):

```
cl /O2 /I<repo>\include tests\compare\serial_pulse\pulse_bench.c
pulse_bench COM3 out 200
pulse_bench COM3 stall 100 modes=ysp_pulse,ysp_pulse_async widths=0,0.1,0.2 hold=250
python tests\compare\serial_pulse\pulse_bench.py COM3 out 200
python tests\compare\serial_pulse\pulse_stats.py out
```

`device_pulse.c` runs ysp/device.h's host-timed pulses the same way
(docs/device.md), and `call_tail.py out` gives the share of DTR, RTS and
byte calls over 1 and 2 ms ([The DTR call tail](#the-dtr-call-tail)).

### macOS on a pseudo-terminal pair

2026-11-04. An Apple M2 Mac mini, macOS 27.0.1, Apple clang 21, arm64. No
serial device was attached: every result here is from pseudo-terminals,
and none is a claim about a USB-serial driver, FTDI, `IOSSIOSPEED` on a
real port, or RS-232.

macOS has no socat, so `tests/loopback/pty_pair.py` (standard library only)
does what `socat -d -d pty,raw,echo=0 pty,raw,echo=0` does: it opens two
pseudo-terminals, prints its pid and the two slave names, and copies bytes
between the two masters. `device_loopback` kills that pid for its hangup
check. To run the loopback:

```sh
uv run --no-project python tests/loopback/pty_pair.py &    # prints <pid> /dev/ttysN /dev/ttysM
cmake -S . -B build/macos-loopback -G Ninja -DYSP_BUILD_LOOPBACK=ON
cmake --build build/macos-loopback --target serial_loopback device_loopback
build/macos-loopback/serial_loopback /dev/ttysN /dev/ttysM
build/macos-loopback/device_loopback /dev/ttysN /dev/ttysM <pid>
```

| Check | Result |
|---|---|
| `serial_loopback`, Release | All checks passed: the read modes and their deadlines, available, purge, the write timeout (a short count after 67,584 bytes), the interrupt (40 us), `find_ports`, every async pulse case, three threads on one handle. The worker got `YRT_POLICY_TIME_CONSTRAINT` without privilege |
| The same under ThreadSanitizer | All checks passed, no report |
| The same under ASan and UBSan | All checks passed, no report |
| `device_loopback` with the bridge's PID | All checks passed: 132 edges, 20 outputs; after the bridge was killed the device went `LOST` in 0.015 s |
| A hangup on `select()` | A slave opened by `yser_open()`, its master closed 200 ms into a 2 s read: `yser_read()` returned `YSER_ERR_DISCONNECTED` at 204 ms, and the next `yser_write()` returned it too. `select()` reports the hangup as readable, and the read maps it, as [The wait call, per POSIX platform](#the-wait-call-per-posix-platform) says |
| `yser_list_ports()` | `/dev/cu.Bluetooth-Incoming-Port` and `/dev/cu.debug-console`: the `cu.*` nodes only, no `tty.*` |

What a pseudo-terminal does not support, so these ran but prove nothing
about a real port:

- `IOSSIOSPEED`: a nonstandard rate (250000) fails `yser_open()` with
  `IOSSIOSPEED(250000): Inappropriate ioctl for device`. That is the
  documented behavior for a driver that refuses the rate.
- DTR, RTS and the line states: `TIOCMBIS`, `TIOCMBIC` and `TIOCMGET`
  fail with `ENOTTY`, so `yser_set_dtr()`, `yser_set_rts()` and
  `yser_get_lines()` return `YSER_ERR_IO`, with `misc_oserr` set.
- `exclusive` with `TIOCEXCL` alone: the ioctl succeeds on a macOS
  pseudo-terminal slave, but a second `open()` of it still succeeds. On
  Linux the same ioctl refuses the second open ([Exclusive on
  macOS](#exclusive-on-macos)).

## What the tests do not reach

- No CI runner has a port pair, so `tests/loopback/serial_loopback.c`
  (built with `-DYSP_BUILD_LOOPBACK=ON`) is not in ctest. Run it by hand
  with two device names: a virtual pair (`socat -d -d pty,raw,echo=0
  pty,raw,echo=0`, or `tests/loopback/pty_pair.py` where socat is missing,
  as on macOS and the Linux desktop; com0com on Windows) or one port name
  twice with TX tied to RX. `pty_pair.py` keeps both slave sides open: a
  pty master whose slave has no opener reads EIO on Linux and EOF on
  macOS, and the first writes are lost.
- A pty pair does not hang up one slave when the other closes, because
  socat still holds both masters, so the loopback's disconnect check is
  informational there. Closing the master does hang up the slave, and
  `yser_read`, `yser_available` and `yser_write` then all return
  `YSER_ERR_DISCONNECTED`, which is how the POSIX disconnect path was
  verified.
- A phase that fills the transmit path leaves tens of kilobytes inside
  socat, and a `yser_purge` does not stop them arriving, so the loopback
  drains both ends until the transport is quiet for 200 ms before any
  check that expects silence. The interrupt that stops its hammer threads
  can land after the reader has left on its stop flag, leaving the wake
  latched by design, so it consumes the wake with one read before the
  disconnect check.
- The sanitizer runs (`-fsanitize=thread`, and
  `-fsanitize=address,undefined`, on a socat pair, one reader thread and
  one writer thread on one handle) validate the error-code split. They do
  not prove the split is complete, because a function nobody calls
  concurrently in the test cannot race in the test; the argument for
  `misc_oserr` and for the message buffer belonging to `yser_open` is the
  role table, not the sanitizer.
- Pure logic that no loopback can reach (the natural-order name compare,
  the location prefix match, the device-name length limit, and the
  `YSER_ERR_CLOSED` return of every function on a closed handle) was
  covered by a throwaway probe, not by a committed test. Worth promoting
  to `tests/` if that logic grows.
- `tests/adapt/serial_test.c` uses a pseudo-terminal from
  `posix_openpt()`, so no device. On Windows, which has no pseudo-terminal,
  it prints a note and passes. Its clock-stall case has not run on macOS.
- The Windows backend's paths that no device here reaches: a VCP driver
  that never completes a pending `ReadFile` after an unplug, and the read's
  resume after its own purge.
- The compile check (`tests/compile/serial.c`, which `serial.cpp` builds
  as C++17) names all 21 public functions in a typed table, which checks
  each signature, but calls only 9 of them, on a closed handle. It should
  call every public function once, so that `extern "C"` and
  const-correctness are exercised at the call too.

## Deferred

- Custom baud rates on Linux (`termios2`/`BOTHER`) once a target device
  needs one.
- `yser_wait_lines` if a device that signals on CTS/DSR shows up.
