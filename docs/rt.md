# ysp/rt.h design notes

This note explains why `ysp/rt.h` has its current form and records the
measurements that decided it. The manual in the header tells you how to
use it. The plan that asked for the event ring, the correlation and the
instrumentation is section 4.1 of [rig_spec.md](rig_spec.md); the plan for
the device clock fit is section 6 of [devices_spec.md](devices_spec.md).

The numbers come from three machines:

- **The Windows laptop**: Windows 11, a 13th Gen Intel Core i7-1360P (4
  P-cores with 2 threads each and 8 E-cores, 16 logical CPUs). Builds:
  MSVC 19.44 and MinGW-w64 gcc 16.1; WSL2 Ubuntu 22.04 with gcc 11.4 on
  the same machine (8 vCPUs); emcc 6.0.10 under node in the
  `emscripten/emsdk` Docker image.
- **The Linux desktop**: Debian 12, kernel 6.11.5 liquorix (PDS
  scheduler, `CONFIG_SCHED_ALT`), an Intel Core i5-14500 (20 logical
  CPUs), an AMD RX 6600, gcc 12.2.
- **The Mac mini**: Apple M2 (4 P-cores and 4 E-cores), macOS 27.0.1,
  Apple clang 21, arm64.

Run the benches on your rig before you trust any of these numbers.

## The event ring

### The push is wait-free, and that takes two counters

The spec asks for a ring that any thread pushes into without a lock. An
audio callback and a present thread are among the producers, so a push must
never wait for another thread. A compare-and-swap loop (Vyukov's bounded
queue, the Disruptor) is lock-free but not wait-free: one producer can lose
the race any number of times.

The push uses fetch-add, which is one instruction on x86-64, on ARMv8.1 and
later, and in WebAssembly. A ticket counter alone is not enough. A producer
that finds the ring full already holds a ticket whose slot it cannot fill,
and the drainer cannot tell that hole from a producer that is still
writing. So a second counter, `used`, admits a push only while a slot is
free. A refused push undoes its increment and leaves without a ticket. Each
push is then two or three fetch-adds, a 60-byte copy and one release store,
whatever the other threads do.

The cost: with P threads inside a push at once, the ring can refuse a push
when it is within P - 1 records of full.

Alternatives we did not use:

- **One lane per producer thread** (Tracy's design) has no shared counter.
  But a thread needs a lane for every ring it pushes to, a table to find
  it, and a way to give the lane back when the thread ends. It stays the
  fallback if the shared counters ever fail their bar. They did not.
- **Overwrite the oldest record.** A producer that laps a descheduled
  producer writes the same slot, and no single-pass scheme stops a torn
  record that the drainer cannot detect. Refusing the newest record keeps
  every record whole and every gap counted.
- **A mutex.** Priority inversion against the audio thread. It is the
  baseline in the benchmark (B3 in [The ring bench](#the-ring-bench)).

### The record is one cache line

A slot is 64 bytes, aligned to 64. Adjacent tickets go to different
producers, so one record per line means two producers never write the same
line at the same moment. The drainer pulls one line per record.

The payload is 40 bytes because the largest planned record, the per-flip
record of `ysp/screen.h`, needs 36: the target time (8), the dropped count
and the mode (two u16), and six phase durations (six u32). Its `t_ns` is the
estimated onset and `aux` is the display index. A 32-byte record leaves 16
bytes of payload, which does not hold it. A 128-byte record doubles memory
and drain traffic for zones, which are most of the records in trace mode.

The publish word, `seq`, comes first, so a push copies bytes 4 to 63 in one
piece and then stores `seq` with release. A copy that included `seq` could
show the drainer a stale value before the release store. The test proves
the order matters: a copy of the header that publishes before it copies
fails the stress test in every run.

The source numbers follow the headers that push: `YRT_SRC_EYE` (13), the
source of `ysp/eye.h`'s records (docs/eye.md), follows `YRT_SRC_DEVICE`
(12).

### `used` and `head` on separate cache lines

A push does both fetch-adds, so one cache line for the two counters looked
cheaper: the second fetch-add would hit in cache. The measurement says
otherwise. With 8 producers and one drainer, the two-line layout was faster
on both builds, and it pushed more records per second at 2, 4 and 8
producers ([The counters on one line or two](#the-counters-on-one-line-or-two)).
The drainer's once-per-batch update of `used` does not take the line the
ticket counter is on. The handle has four groups 128 bytes apart, so no two
share a line from any 8-byte-aligned address.

### Loss is reported in band

A full ring refuses the new record and counts it. The next drain puts a
`YRT_KIND_LOSS` record first in its output with the count since the last
drain and the total. A writer that copies every record out cannot leave the
loss out of its file. A refused push takes no ticket, so `seq` has no gaps
and a gap never means loss. The stress test checks that drained plus
refused equals pushed exactly, for 2, 4 and 8 producers.

### A stalled producer stalls the drain

Records come out in ticket order, so the drain stops at a record whose
producer took a ticket and has not yet written it. The window is a few
dozen instructions, but a normal-priority producer that the OS deschedules
inside it holds the drain until it runs again. The ring then fills, and the
next pushes are refused, from every thread. The audio thread never waits,
but its records can be the ones lost.

This is not hypothetical. In B3 (7 normal-priority producers at 1.1 million
records a second), the drain waited behind an unpublished push for up to
5.2 ms, and the elevated producer had pushes refused
([Drain stalls](#drain-stalls)). With one ticket held unpublished while a
producer pushes at 6000 records a second into 4096 slots, the load of a
full rig, refusals start between 0.6 and 0.8 s, as 4096 / 6000 = 0.68 s
predicts. So the manual tells you to size the ring as capacity / rate = the
longest stall you expect, and to watch the log for LOSS records.

## Instrumentation: one record per zone, a plot for Tracy's clock

In `YRT_TRACE_RING` mode a zone is one record pushed at its end, with the
begin time and the duration. A begin and an end record would cost twice
the pushes and the memory. Nesting is time containment per thread, which is
what a Chrome trace "X" event means. A zone that an early return leaves
open is not recorded, which is safer than a begin with no end.

In `YRT_TRACY` mode the frame mark carries the ysp_rt time so a capture
can be put on the rig's clock. The spec said a message. A plot point does
the same job for less, because Tracy copies a message into its queue and
the text must be formatted first:

A plot point costs 19 to 60 ns, a message 69 to 264 ns
([Tracy: a plot or a message](#tracy-a-plot-or-a-message)). The frame mark
plots `yrt_ns`; the header has no message form.

`yrt_now_ns()` on Windows asks for the QPC frequency on every call. A zone
reads the clock twice, so a build with the frequency cached was measured.
Over five runs it was 27 against 27 ns, 32 against 34, 31 against 29, 36
against 37 and 32 against 43: no consistent gain. The clock asks for the
frequency on each call.

## Correlation: the width is never 0, and edge mode is short

On Windows the ysp_rt clock ticks every 100 ns, so the two reads around the
other clock can return the same value. A width of 0 would claim an exact
match and break a 1 / width^2 weight. The width is therefore at least the
ysp_rt clock's tick. On Windows every plain correlation in B6 reported 100
ns.

Edge mode spins until the other clock changes. GetTickCount64 changes every
15.6 ms at the default Windows tick, so 16 edges would spin for 250 ms. The
default is 4 edges, which measured 62 ms per call.

The edge-mode timeout (100 ms by default) is wall-clock time and spans all
the edges. On a loaded machine it can end the call before the last edge;
`out.tries` then gives the number of edges taken. Under 128 busy
threads, 2 of 10 runs of 4 edges ran out after 3
([Edge mode under load](#edge-mode-under-load)).

`yrt_ticks_to_ns()` exists so that a QPC value from another API (DXGI's
SyncQPCTime) needs no correlation at all. It is the function
`yrt_now_ns()` uses, and the test checks it against a 128-bit reference.

## The device clock fit

A response box, a microcontroller or an eye tracker stamps events with its
own clock. The fit maps such a clock to the ysp_rt clock. It is in
`ysp/rt.h` because three places needed one: `ysp/audio.h` has its own, the
photodiode loopback had an ad hoc line, and the response-box proposal had a
third (`docs/devices_spec.md`, section 6). The estimator a device clock
needs is not ordinary least squares: callback stamps are late and never
early, so the fit wants a lower envelope. `ysp/audio.h` fitted offset and
rate itself and measured the estimators; this fit uses its numbers.
`ysp/audio.h` keeps its own fit until a measurement shows the same results
with this one.

In short (the reasons are in
[Decisions: the device clock fit](#decisions-the-device-clock-fit)):

- Three modes. LATE takes the lower envelope of late stamps. BRACKET takes
  a pair of a request time and a reply time, and its slope is the middle of
  the range of lines that fit between them
  ([Quantized replies](#quantized-replies)). UNBIASED takes bucket means
  and least squares.
- One point per 200 ms bucket of host time, 1024 points in the struct. The
  map is anchored at the newest point.
- The slope is nominal until the points span 5 s.
- A pair more than 50 ms off the map is held. Held pairs that agree with
  each other for 1 s restart the fit.

On synthetic devices, dense pairs give a map within tens of us of the
truth once the window holds a few minutes, and the rate converges within a
ppm in every case
([Measured on synthetic devices](#measured-on-synthetic-devices)). Sparse
pairs behind a coarse timer give millisecond errors for minutes: the
envelope needs many deliveries to find the timer's floor. A box that
reports only presses needs BRACKET probes (XID's `_e5` query) or a 1 ms
latency timer, or both. This is the case `ysp/device.h` must handle.

The synthetic devices bound the estimator on modeled paths. The path's
minimum delay, which LATE cannot see, needs a loopback (devices_spec
section 12). Not measured: a real device.
`tests/loopback/screen_loopback.c` fits its MCU photodiode's `micros()`
stamps with this fit (LATE, 32 bits). For the first hardware runs it also
prints how far a line through the least-late pair of the first and of the
last quarter of the run is from the fit.

### Quantized replies

An EyeLink answers a time request in whole ms of a ns clock, and
`ysp/eye.h` fits these replies BRACKET. A reply that truncates to 1 ms puts
a point up to 1 ms late. LATE's estimator on the bracket ends (the edge of
the lower hull of each bucket's least late end) then gives a slope that can
be far off when the slope turns on at 5 s. In `test_eye` (docs/eye.md,
"The map's error"), that estimator's slope was 45 ppm off and made samples
76 to 111.6 us early from 5.1 s, and an ubuntu-latest run gave p1 -127.8
us.

A bracket gives two bounds, not one. The device read its clock between
the request (t0) and the reply (t1). A reply that truncates to the
quantum q stands for a device time from it to q later. Thus the true line
runs under each point (device time, t1) and over each point (device time,
t0 - q). Per 200 ms bucket, the fit keeps the least late upper point and
the highest lower point, with its own device time (16 KB in the struct).

The slopes of the lines between the two sets of points form a range
[bmin, bmax]. bmax is the least (U_j - L_i) / (x_j - x_i) over the pairs
with x_i < x_j, and bmin is the largest (L_j - U_i) / (x_j - x_i). Two
walks find them in O(h + m) steps, over the lower hull of the upper
points and the upper hull of the lower points: the room between the
hulls at slope b is concave in b, and its breaks are the hull edges'
slopes. `test_fit_range` checks the range, its middle and the line under
it against a brute force over every pair of points.

- After `slope_span_ns`, the slope is the middle of the range. The line
  rests on the hull of the upper points (the least Y - bX over its
  vertices), so the map stays late by 0 to the width of a pair.
- Before `slope_span_ns`, when the range excludes the nominal slope, the
  slope is the range's end nearest the nominal, and the offset comes from
  the last second. The true slope is in the range, so this end is never
  farther from it than the nominal. A device whose range holds the
  nominal keeps the nominal slope.
- An empty range means a point outside its bracket or a declared quantum
  that is too small. The fit then uses LATE's hull edge over the bracket
  ends.

`desc.quantum_ns` declares q. 0 means one tick (`ceil(ns_per_tick)`),
which is correct for a device that reads its counter inside the bracket.
`ysp/eye.h` sets 1 ms for EyeLink and Neon. A quantum that is too small
gives a range that is narrow and wrong, not empty: with 1 ms replies and q
at one tick, the range at 10 s was 33 ppm wide and its middle 40 ppm off.
LATE and UNBIASED do not use the lower points: the simulator gives the same
numbers, bit for bit, for every LATE cell with and without them.

A slope from a span shorter than 5 s is rejected
([Decisions: the device clock fit](#decisions-the-device-clock-fit):
`ysp/audio.h` measured it worse than the drift). The slope before the span
here is not such a slope: it moves from the nominal only as far as the
points force it.

With 1 ms replies the slope after 10 s is within 28 ppm instead of the
hull edge's 81 (all cells), and with a crystal within ±50 ppm an
EyeLink-like map is early by at most 61 us instead of 201
([Quantized replies: the simulator](#quantized-replies-the-simulator)). A
BRACKET refit costs about 7 us more, once per bucket
([Quantized replies: cost](#quantized-replies-cost)).

## Per-user folders

`yrt_user_dir(kind, subdir, out, cap)` gives `<base>/ysp/<subdir>`:
`YRT_DIR_CACHE` for files a program can make again (the GL program
cache), `YRT_DIR_CONFIG` for files to keep (the rig profile of
`docs/devices_spec.md` section 11.2). The rig profile and the program
cache follow one set of rules, and `ygfx_default_cache_dir()` is a
one-line wrapper. The choices and their reasons are in
[Decisions: per-user folders](#decisions-per-user-folders). On the Mac mini
the two bases are `~/Library/Caches/ysp/...` and
`~/Library/Application Support/ysp/...`
([The rest of the macOS path](#the-rest-of-the-macos-path)).

## Signed time, unit macros, return codes, open and close

The header follows the repository conventions (README.md, Conventions):

- **`yrt_now_ns()` is `int64_t`.** Every other time in ysp is signed:
  flip onsets, audio onsets, timeline times, deadlines. With an unsigned
  clock the tree had 123 casts of `yrt_now_ns()` to `int64_t`, and without
  one, `onset - yrt_now_ns()` wraps when the onset is past. A signed count
  of nanoseconds from the OS's zero (boot, on every platform here) lasts
  292 years. The implementation keeps its unsigned arithmetic, where a
  deadline before the clock's zero saturates, and converts at the public
  calls. A negative deadline or spin window counts as 0.
- **The unit macros live here.** `YRT_S()`, `YRT_MS()`, `YRT_US()` and
  `YRT_NS()` are the one spelling for every header. They round to the
  nearest nanosecond, so whole numbers are exact (to 2^53 ns). The headers
  that do not include this one define the same macros under the same
  `#ifndef YRT_S` guard, so one spelling works with or without ysp/rt.h.
- **Requests to the OS return a code.** `yrt_thread_pin()`,
  `yrt_thread_set_timer_slack()`, `yrt_process_lock_memory()` and
  `yrt_timer_resolution_begin()` return `YRT_ERR_UNSUPPORTED` when the
  platform has no such call and `YRT_ERR_REFUSED` when the OS refused, so
  a log can tell the two apart. A false for both could not.

The worker and the pump open and close (`yrt_worker_open()`,
`yrt_pump_close()`): they make a thread from a desc, which is what open
means in every header. `yrt_fit_open()` checks its desc and leaves a
message, and `yrt_ring_close()` exists so that every open has a close.

## Virtual clock

The examples' `--sim` runs compare their records with a script. On the
real clock, a loaded CI runner can make the simulated display drop
whole frames, so a check passes or fails with the runner's load, and a
wider check only hides that (seven examples;
[screen.md](screen.md#sim-on-a-virtual-clock) lists them). A `--sim` run
must be a function of its seed, and the virtual clock makes it one. Decisions:

- **One clock for the process, switched at run time.** The headers read
  the clock through `yrt_now_ns()` and wait through `yrt_sleep_until()`.
  A flag in those calls is the whole seam: ysp/screen.h's 60 clock reads,
  ysp/timeline.h, ysp/response.h and the examples need no change. A
  compile-time macro per header (the test seams `YSCR__NOW` and
  `YAU__NOW`) cannot reach the examples, and it would not put two headers
  on the same virtual clock.
- **One driver thread moves it.** The thread that called
  `yrt_virtual_begin()` moves the clock when it waits, to the wait's
  deadline. A clock that any waiting thread could move would make the
  time depend on which thread the OS ran first. Other threads wait in
  real time until the driver gets there.
- **Virtual timers, not lockstep threads.** What must keep its own time
  (the null audio device's blocks, the simulated audio loop of the
  capture examples) runs as a timer on the driver, inside its waits, in
  time order with ties in slot order (a timer takes the lowest free
  slot). Lockstep with a real thread per device would also be
  deterministic, but each thread would need a handshake per tick and a
  rule for two threads due at once.
  A timer table of 16 entries, scanned per event, needs neither.
- **Real time where real time is the point.** Instrumentation zones,
  `yrt_correlate()` (a bracket around another clock's read) and the
  timeout of `yrt_pump_wait()` read the real counter. So
  `screen_flipstats --sim` still reports the header's CPU cost per frame.
  A header's own thread that paces itself waits on the real counter with
  `yrt_real_sleep_until()` ([below](#a-wait-on-the-real-counter)).
- **Costs read the real clock.** Between waits the virtual clock stands
  still, so a cost read with `yrt_now_ns()` is 0, and one across a wait
  is the jump. `yrt_real_ns()` is the real counter on either clock. A
  time that feeds a plan or a record reads `yrt_now_ns()`; a cost reads
  `yrt_real_ns()`. ysp/screen.h's phases, ysp/gfx.h's program and glyph
  build times, ysp/video.h's decode and upload times and the examples'
  cost lines do. So `gfx_load`, `gfx_filtered_noise`, `gfx_text`,
  `gfx_layout` and `gfx_gallery` run on the virtual clock too and still
  print real costs (`gfx_text --sim`: 171 ms for 1728 CJK glyphs).
  `gfx_capture` stays on the real clock: its writer thread is a real
  thread, and on the virtual clock the frame loop outran it (6 of 21
  chosen frames read, 15 dropped, against 21 of 21 on the real clock), so
  the counts its check compares would depend on the host's load.

Two failure modes remain and are stated in the header: a driver that
polls for a real thread's progress with sleeps sees its timeout pass at
once, and a real thread's own progress is not paced by the clock. Both
came up. ysp/video.h's decode thread fell behind a frame loop that never
waits, so on the virtual clock a movie decodes inline. miniaudio's null
device is a real thread, so ysp/audio.h has a null device of its own on a
virtual timer.

`yrt_now_ns()` and the three waits test one flag first. The flag is one
load of a word that only `yrt_virtual_begin()` and `yrt_virtual_end()`
write, and its cost is inside the run-to-run spread
([Virtual clock: cost on the real clock](#virtual-clock-cost-on-the-real-clock)).

### A wait without end

`yrt_sleep_ns()` on the virtual clock adds `ns` to the virtual now, and
the sum saturates at `INT64_MAX`: a plain `int64_t` sum would overflow
(undefined behavior in C) for `INT64_MAX`, and the wait would return at
once. The driver's wait moves the clock to its end. On the real clock the
sum is `uint64_t` and below 2^64, and `yrt_pump_wait()` saturates too.

### A wait on the real counter

`yrt_real_sleep_until(deadline_ns, spin_ns)` waits until `yrt_real_ns()`
reaches `deadline_ns`, also while the clock is virtual, and returns the
lateness. On the virtual clock it does not wait for the driver, does not
move the clock and runs no timer. On the real clock it is the wait that
`yrt_sleep_until()` makes. The header's manual calls this use PACING.

The user is ysp/eye.h. Its reader, its connect helper and its webcam
workers pace themselves with sleeps that must not wait for the driver: on
the virtual clock a `yeye_close()` on the driver joined a reader that
never woke ([eye.md](eye.md), "Sleeps on the virtual clock"). A call to
rt.h's own static wait would compile only where eye.h's implementation
pulls in rt.h's implementation in the same translation unit, and no other
header calls an internal name of rt.h. So the wait is a public function.

Decisions:

- **The name and the signature.** `yrt_real_` puts it beside
  `yrt_real_ns()`, the counter it reads. The arguments and the return
  value are those of `yrt_sleep_until()`, so a caller changes the clock of
  a wait by its name only. A deadline or a spin below 0 counts as 0, as
  there.
- **No relative form.** eye.h, the one user, writes
  `yrt_real_sleep_until(yrt_real_ns() + ns, 0)`. `yrt_sleep_ns()` exists
  for the frame loop on either clock; a real `_ns` form would have no
  user.
- **The same path.** The function calls the static wait that
  `yrt_sleep_until()` calls on the real clock, with the same argument
  conversions, without the flag test. With gcc 12.2 at -O2 both compile
  to the same instructions, two conditional moves and a jump to the
  static wait; `yrt_sleep_until()` has one load and a branch of the flag
  before them.
- **Not in the bindings.** `ysp.rt` and the MEX `ysp_rt` run on the
  interpreter's thread, which is the driver when the clock is virtual. A
  host script paces itself with its own sleep (`time.sleep()`,
  `WaitSecs`) and has no thread of ysp code to pace.

Its cost is that of `yrt_sleep_until()`, inside the run-to-run spread
([The wait on the real counter: cost](#the-wait-on-the-real-counter-cost)).
The flag test costs less than the spread of a clock read.

## The pump wait's clock before the look

`yrt_pump_wait()` reads the clock first, outside the ring lock, and then
looks at `done_seq` under the lock. The waits of ysp/eye.h, ysp/device.h
and ysp/net.h use the same order, and `yaep_async_wait()` and
`yqst_async_wait()` call `yrt_pump_wait()`. The pump takes the ring lock to
publish `done_seq` after `on_msg` returns. A wait that looks first and then
reads the clock, both under the lock, has two problems when the OS preempts
the caller between the two reads:

- It sees a clock past the deadline and returns `YRT_ERR_TIMEOUT`,
  although its look came before the deadline.
- For the whole stall it holds the ring lock. The pump cannot publish a
  message that finished in the stall, and a submit on another thread
  waits too. This is not special to the clock read: a caller preempted
  at any instruction under the lock holds the pump off the same way.
  The clock read is one more such place, and moving it out narrows the
  window; it does not close it. The order is what matters.

The rules are in [Decisions: the pump wait](#decisions-the-pump-wait).
`test_wait_stall` in `tests/adapt/rt_test.c` replaces the wait's clock
through a test-only macro, `YRT__PUMP_NOW`, and stalls the second clock
read of a wait. In the stall it opens the gate that the pump's `on_msg`
waits at, and holds the caller until the pump has published that seq (1 s
at most) and the wait's end has passed. With the clock after the look the
wait returns TIMEOUT; with the clock under the lock the pump cannot
publish in the stall.

No test kills a look at `done` outside the lock. Such a look can miss
the pump's wake and park for up to a 1 s slice, but the result is the
same; only the time differs, and a check on time would be flaky.

The stall inside the clock read is artificial: it puts a preemption at
the one instruction the test can reach. The park's length on Windows and
macOS was not built or run here.

## macOS

### The clock is mach_absolute_time()

`clock_gettime(CLOCK_MONOTONIC)`, the Linux clock, counts in whole
microseconds on the Mac mini: `clock_getres()` gives 1000 ns, and 100,000
reads in a row were all multiples of 1000 ns. Apple's manual page sets it
against `CLOCK_MONOTONIC_RAW`, which is "unaffected by frequency or time
adjustments", and says it continues while the system sleeps. A correlation
of that clock with itself had a width of 1000 ns.

The header reads `mach_absolute_time()`, which is `CLOCK_UPTIME_RAW`
([Decisions: macOS](#decisions-macos)). `clock_getres()` gives 42 ns for
it. A correlation of `yrt_now_ns()` with itself had a width of 83 ns (two
ticks) in `rt_test` and 42 ns (one tick) at best in the ring bench
([Measured on the Mac](#measured-on-the-mac)). CoreAudio's `mHostTime`,
`CVTimeStamp.hostTime` and the event timestamps count in it, so
`yrt_ticks_to_ns()` maps them with no correlation, as QPC stamps on
Windows.

### The rest of the macOS path

The scheduling ladder, the pump's precedence, the condition waits, the
per-user folders and the thread id work on the M2 Mac mini without
privilege; the core type is unknown, since macOS gives no thread
affinity ([The rest of the macOS path: checks](#the-rest-of-the-macos-path-checks)).

### The wait on macOS

On a thread without a real-time policy, Darwin coalesces timers: a wait
wakes a quarter to a half of its length late. The serial pulse bench found
it ([docs/serial.md](serial.md#the-wait-on-a-normal-thread)): a 5 ms pulse
timed on the caller's thread with `nanosleep()` was 2.2 ms too wide. The
waits on three kinds of thread are in
[The wait on three kinds of thread](#the-wait-on-three-kinds-of-thread).
They show:

- **Darwin coalesces the timers of an unprivileged thread** by a fixed
  share of the wait: half on a new pthread, a quarter on the main thread
  and on a thread whose latency tier was ever set. `nanosleep()`,
  `mach_wait_until()` and a kevent timer behave alike. The latency tier 0
  takes a new thread from a half to a quarter, never lower. `NOTE_LEEWAY`
  with a leeway of 0 is not honored. The QoS class
  (`QOS_CLASS_USER_INTERACTIVE`) and `taskpolicy -l 0` change nothing
  (docs/serial.md).
- **`NOTE_CRITICAL` removes it:** 34 to 42 us late at the median on any
  unprivileged thread, at every length.
- **A TIME_CONSTRAINT thread is not coalesced,** and there `nanosleep()`
  wakes sooner than the critical timer (14 to 16 us against 42 to 45 us).
  So the header uses the critical timer only on threads that
  `yrt_thread_elevate()` did not put on that rung.
- **With the default 200 us spin, every thread ends 0.1 to 0.2 us late
  at the median.** With `nanosleep()` on an unprivileged thread, the spin
  came within 16 us only at 1 ms, where the coalesced share of the 0.8 ms
  sleep stays inside the spin window. The spin and the OS wait combine as
  WAITS in the header says: the OS wait runs to deadline - spin_ns, then
  the clock is spun to the deadline, so the spin covers the OS wait's
  lateness only up to its own length.

The choices are in [Decisions: macOS](#decisions-macos). With the critical
timer, `yser_pulse()`'s width error is -31 to -7 us at the median, p99 at
most +37 us, against +0.7 to +2.2 ms at the median (2 to 10 ms) with
`nanosleep()` (docs/serial.md, [Pulses on macOS](serial.md#pulses-on-macos)).

A rig's process must not run as a background task (`taskpolicy -b`, the
policy of a launchd job with `ProcessType` `Background`): there its
elevated threads are throttled worst, and a TIME_CONSTRAINT thread's
`nanosleep()` was 88 and 94 ms late
([A background process and a VM](#a-background-process-and-a-vm)). The
header does not handle it; `yrt_thread_elevate()` reports TIME_CONSTRAINT
either way. In a VM (the GitHub macOS runner) the critical timer can be
coalesced too. rt_test prints the lateness there and does not check it
(`kern.hv_vmm_present`).

## Format attributes and MEX's printf

`yrt__trace_messagef()`, `yrt__messagef_check()` and the Tracy
`yrt__tracy_messagef()` are declared
`__attribute__((__format__(__printf__, 1, 2)))`. MATLAB's `mex.h` defines
`printf` as `mexPrintf`, so with the spelling `format(printf, 1, 2)` every
MEX build with clang or gcc warned (`-Wignored-attributes`) and dropped the
check. No macro reaches `__printf__`. The MEX builds of `ysp_serial`,
`ysp_rt`, `ysp_device` and `ysp_quest` (MATLAB R2026b, Apple clang 21)
give 0 warnings, against 2 each with `printf`. With `#define printf
mexPrintf` before the header, a wrong `YRT_MESSAGEF` argument still gives
`-Wformat`.

## Linux real-time priority

The runs in this section are on the Linux desktop, as a user in the
`psychtoolbox` group, which `limits.d` grants `rtprio 50` and `nice -20`.
No CAP_SYS_NICE.

### RLIMIT_RTPRIO

`yrt_thread_elevate()` asks for SCHED_FIFO 80 first, to sit above the
kernel's threaded IRQ handlers (50). An `rtprio` grant in `limits.conf` is
the usual lab setup (Psychtoolbox's), and it allows FIFO up to the grant
only; a request above it is refused outright. With only the request for 80
and a fall to NORMAL, every ysp thread on the Linux desktop ran NORMAL. So
the ladder asks again under the grant.

Which priority: with `flipstats` and 20 spinning load threads, FIFO took
out the drop and the 2 ms preemption that NORMAL had, and FIFO 1, 49 and 50
gave the same ([FIFO under an rtprio grant](#fifo-under-an-rtprio-grant)).
A grant of 50 or less cannot put the thread above the IRQ handlers, and at
50 the thread only ties with them. So the second request takes the grant
when it is above 50, else FIFO 1, which is also what Psychtoolbox asks
for. Not measured: network or USB interrupt load, where the IRQ threads'
priority would matter.

### Inherited policy

The first run with FIFO froze the machine: no log, a power cycle. A
thread made with default attributes inherits its creator's policy.
`flipstats` elevated its main thread, then started its 20 load threads
from it: 20 threads at SCHED_FIFO 50 that never sleep, on 20 CPUs.
Mainline Linux keeps 5% of each second for normal threads
(`sched_rt_runtime_us`); the PDS scheduler has no RT throttling, so
nothing else ran again. Shown safely afterwards with 2 load threads: both
at FIFO 50 and 100% CPU (`ps -L -o cls,rtprio`). A second crash the same
morning, after the rt test had finished, has no known cause.

The same inheritance reached ysp's own threads: a `no_elevate` worker or
the pump, started by an elevated thread, ran SCHED_FIFO while it reported
NORMAL or BELOW_NORMAL, and so did ysp/device.h's reader. So they start
with `PTHREAD_EXPLICIT_SCHED` and SCHED_OTHER, and the worker and the
reader elevate themselves when asked. `tests/adapt/rt_test.c` checks it
in a child that lowers its own RLIMIT_RTPRIO to 10 (FIFO 1, the worker
and the pump SCHED_OTHER, an elevating worker FIFO); it skips without a
grant.

Other libraries' threads still inherit. `yscr_open()` after
`yrt_thread_elevate()` left Mesa's command-submission (`cs0`), shader
compiler (`sh0`) and driver (`gdrv0`) threads at the frame thread's FIFO
priority. The runs in [FIFO under an rtprio grant](#fifo-under-an-rtprio-grant)
include that, with no drop. A shader compile at
FIFO keeps its CPU until it ends; with fewer CPUs than compiler threads
that would stall the desktop during open. Not measured.

## Windows 11 power throttling

Windows 11 can throttle a process when all its windows are minimized,
covered or otherwise invisible. Two forms matter to a rig:

- It stops honoring `timeBeginPeriod()`. The documented opt-out is
  `SetProcessInformation(ProcessPowerThrottling)` with
  `PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION`.
- It applies EcoQoS: efficiency cores at a low clock. The opt-out is
  `PROCESS_POWER_THROTTLING_EXECUTION_SPEED` for the process, or
  `THREAD_POWER_THROTTLING_EXECUTION_SPEED` for one thread.

`ysp/rt.h` was measured before it called any of these
([The throttling probe](#the-throttling-probe)).

### Timer resolution

Minimized, `timeBeginPeriod(1)` loses the raised resolution: 1 ms waits
were 14.0 ms late at p50 without the timer opt-out, and 0.54 to 0.65 ms
with it ([Throttling: timer resolution](#throttling-timer-resolution)).
Visible, it gave 0.5 to 0.7 ms with or without the opt-out. The
high-resolution timer is not affected in any state. `yrt_sleep_until()`,
the worker and the pump use the high-resolution timer, so their lateness
does not change. Covering the window throttled the timer in only 1 of 19
runs. We do not know what makes Windows treat our cover as occlusion, so
the covered result is not a claim.

`yrt_timer_resolution_begin()` also sets the timer opt-out. That function
exists for `Sleep()` and for timers without the flag, which are the paths
the throttling breaks.

### EcoQoS

Minimized, with no opt-out, 99 to 100% of the samples on every thread ran
on E-cores. Opted out, a fixed computation is 21 to 24% faster minimized
and 7 to 12% faster visible, and its p99 is lower; on battery the gain was
45% ([Throttling: EcoQoS](#throttling-ecoqos)). The thread and the process
opt-out give the same result. Wake lateness did not change in any
configuration.

`yrt_thread_elevate()` and the pump thread opt their own thread out. The
pump is included because below-normal priority decides who runs first, not
which core runs it, and the pump's work is computation. The thread opt-out
is used, not the process opt-out, because the two measured the same, and
the thread opt-out leaves alone the threads that `ysp/rt.h` does not own,
such as an audio library's callback thread. A worker with `no_elevate` is
left to the OS, as its name says.

`yrt_describe()` reports both settings, as `timer_throttle=off` and
`ecoqos=off`. The values are `on` when Windows may still apply the
throttling, and `n/a` on other platforms.

## P-cores: a preference for elevated threads, not for the pump

A hybrid CPU has performance cores and efficiency cores. Windows 11 steers
threads with Intel Thread Director; Windows 10 does not have it. A program
can find the P-cores by the highest `EfficiencyClass` that
`GetSystemCpuSetInformation()` reports, and steer a thread to them with
`SetThreadSelectedCpuSets()`. We measured whether that helps when the
EcoQoS opt-out is already in place.

What the numbers say ([P-cores with the load](#p-cores-with-the-load),
[P-cores on battery](#p-cores-on-battery)):

- With the P-cores busy, the EcoQoS opt-out does not keep an elevated
  thread on a P-core. Windows woke it on an idle E-core 55 to 90% of the
  time. Steering kept it on P-cores every time.
- For the two elevated threads, (b) made the fixed computation 9 to 25%
  faster at p50. The wake p99 was lower in 7 of 8 pairs, by 3 to 15%, and
  9% higher in the eighth (worker, visible run 1). The maximum is set by
  rare outliers in every setting and shows no pattern.
- (c) measured the same as (b). Splitting the cores gave no benefit, so it
  is not in the header.
- For the pump, (b) made the computation 8 to 20% faster. But in minimized
  run 2 its wake p99 rose from 0.14 ms to 14.5 ms. A normal-priority
  thread confined to busy P-cores waits for a quantum behind the load,
  and an idle E-core would have run it at once. The pump is not steered.

On battery, steering made the computation 35% faster, against 9 to 25% on
AC, and the wake p99 was lower in 3 of 4 pairs.

`yrt_thread_elevate()` prefers the P-cores for the calling thread on a
hybrid CPU, so the frame thread that calls it and every elevated worker
get the preference. A uniform CPU gets nothing. The preference is soft:
Windows still runs the thread elsewhere when no selected core is free.
`yrt_thread_pin()` clears it, because a pin is the explicit choice. The
test pins an elevated worker to an E-core and checks that it runs there.
`yrt_describe()` shows the preference as `cores=P` or `cores=any`.

The preference rests on the Windows 11 numbers. Windows 10 lacks Thread
Director, so the gain could be larger there, but nothing here measured
Windows 10, and that is not a claim.

### Core type of a pinned CPU

On a hybrid CPU the CPU number does not tell you the kind of core. CPU 8 is
an E-core on this machine. `yrt_cpu_core_type(cpu)` reads the kind from
the EfficiencyClass. `yrt_thread_pin()` records the pin, and the report
line shows it as `pin=8/E`.

Linux on Intel hybrid lists the kinds in `/sys/devices/cpu_core/cpus` and
`/sys/devices/cpu_atom/cpus`. WSL2 hides them: it shows 8 identical vCPUs
(4 cores with 2 threads each, every `cpu_capacity` 1024), and neither file
exists. An untested parser would be a claim we cannot check, so on Linux
`yrt_cpu_core_type()` returns `YRT_CORE_UNKNOWN`, and the manual tells
you to read those files yourself.

## Bindings

`ysp-rt` (Python, `import ysp.rt`) and `ysp_rt` (MATLAB and Octave MEX)
give a PsychoPy or Psychtoolbox experiment the clock of the ysp data and
devices, and give analysis code the device clock fit. Times are seconds;
`now_ns()`, `Corr.t_ns`, `Fit.map_ns()` and their MEX equivalents give the
exact ns. The reference is in
[bindings/python/ysp_rt/README.md](../bindings/python/ysp_rt/README.md) and
[bindings/mex/README.md](../bindings/mex/README.md#ysp_rt).

### What is bound

| Part | Python | MEX |
|---|---|---|
| Clock | `now()`, `now_ns()`, `real_now()`, `clock_info()`, `describe()` | `'now'`, `'now_ns'`, `'real_now'`, `'clock_info'`, `'describe'`, `'constants'` |
| Waits | `sleep_until(t, spin)`, `sleep(duration, spin)`, `spin_until(t)`, `thread_cleanup()` | `'sleep_until'`, `'sleep'`, `'spin_until'` |
| Correlation | `correlate(read, edge=, tries=, timeout=)`, `read` a Python callable | `'correlate', fn, opts`, `fn` a function handle |
| Device clock fit | `Fit(mode, tick=, bits=, ...)`: `add()`, `map()`, `map_ns()`, `unwrap()`, `info()` | `'fit_open'`, `'fit_add'`, `'fit_map'`, `'fit_unwrap'`, `'fit_info'`, `'fit_close'`; vectors |
| Virtual clock | `virtual_begin(t0)`, `virtual_end()`, `is_virtual()` | `'virtual_begin'`, `'virtual_end'`, `'is_virtual'` |
| Per-user folders | `user_dir(kind, subdir)` | `'user_dir'` |
| Scheduling rung | `Policy` (an `IntEnum` of `yrt_policy`, for `ysp.quest`, `ysp.aep`, `ysp.serial` and `ysp.parallel`) | none |

### Enums

Python takes and gives the members of these classes only; MEX takes and
gives their lower-case names, matched without case, and refuses a number
with `ysp_rt:arg` (docs/bindings.md, "One way: enums").

| Class | Members | Python | MEX |
|---|---|---|---|
| `DirKind` (`yrt_dir_kind`) | `CACHE`, `CONFIG` | `user_dir(kind)` | `'user_dir'`'s kind |
| `FitMode` (`yrt_fit_mode`) | `LATE`, `BRACKET`, `UNBIASED` | `Fit(mode)` | `'fit_open'`'s `mode` field |
| `FitFlag` (flag, `YRT_FIT_*`) | `POINT`, `REFIT`, `RESTART`, `REJECTED`, `PENDING` | `Fit.add()`'s result | `'fit_add'`'s numbers, one per pair; `'constants'` gives the set |
| `Policy` (`yrt_policy`, shared) | `NONE`, `DEADLINE`, `TIME_CONSTRAINT`, `FIFO`, `TIME_CRITICAL`, `NORMAL`, `BELOW_NORMAL` | the result of other modules' `Async.policy` | their lower-case names |


The tables of the first three are in `bindings/python/ysp_rt/ysp_rt_bind.h`,
which the MEX file reads too. The sets have no flat constants, strings or
numbers: `FIT_POINTS` (1024) is a count and is the one int constant.

### How the bindings behave

- **`ysp.rt` owns `Policy`.** `ysp.quest`
  and `ysp.aep` return a worker's rung as a `ysp.rt.Policy` member, and
  so do `ysp.serial` and `ysp.parallel`: one class for one C
  set, so a member from one module equals and is the member of the other
  (docs/bindings.md, "Shared sets"). The table is
  `bindings/share/ysp_rt_enums.h`; the MEX functions give its lower-case
  names (`'below_normal'`). `ysp.rt` binds no ladder call, so no `ysp.rt`
  function returns a `Policy`. The wheel ships `ysp-stubs/rt.pyi`.
- **MEX `'fit_add'` gives numbers.** It takes a vector of pairs and gives
  one value of bits per pair. A cell of names per pair costs an array per
  pair, and the convention keeps a numeric array as numbers; `'constants'`
  gives `FitFlag` to compare with (`bitand(f, c.FitFlag.RESTART)`).
  Python's `Fit.add()` takes one pair and gives a `FitFlag` member.
- **One counter, separate copies.** Each extension and each MEX file
  compiles its own copy of `ysp/rt.h`. The copies read one counter, so
  `ysp.rt.now()`, `ysp.serial.now()` and `ysp.parallel.now()` agree: the
  tests check that a read of the other module lies between two reads of
  `ysp.rt.now_ns()`, 2000 times (Python) and 500 times (MEX). The virtual
  clock is the exception: it is a flag in one copy, so
  `ysp.rt.virtual_begin()` moves `ysp.rt.now()` and its waits only. The
  tests check that `ysp.serial.now()` stays real.
- **Host clocks are not assumed.** On the Windows development machine,
  `time.perf_counter_ns()` read the same counter as `now_ns()` (no offset)
  in CPython 3.12.11 and 3.14.3, and had a process-start origin in 3.9.25.
  `time.monotonic_ns()` was the same counter in 3.14.3 only; in 3.9 and
  3.12 it was offset by tens of ms. PsychoPy 2026.1.2's `core.getTime()`
  has a process-start origin. Psychtoolbox 3.0.22's `GetSecs` read between
  two reads of `ysp_rt('now')` in every try. In WSL2, `perf_counter_ns()`
  and `monotonic_ns()` both read `CLOCK_MONOTONIC`, as `now_ns()` does. So
  the manuals say: map a host clock with `correlate()`, once, and keep the
  offset. `correlate(core.getTime)` gave a 5.7 us bracket in PsychoPy's
  Python 3.10 (on a `ysp-rt` build whose abi3 extension still loaded
  there; the extension needs CPython 3.11 or later), and `'correlate',
  @GetSecs` a 16 us bracket in MATLAB. The call back into the interpreter
  is most of each.
- **A Python wait releases the GIL**, so other Python threads run while one
  waits. The test proves it on the virtual clock: a second thread's wait
  blocks until the driver moves the clock, so a wait that kept the GIL would
  hang the driver. A wait longer than 200 ms (plus the spin) goes to the OS
  in 100 ms slices with the signal handlers run between them, so Ctrl+C
  ends it. The last 100 to 200 ms are one `yrt_sleep_until()` call with the
  caller's spin, so the lateness is the header's. A MEX wait cannot be
  ended with Ctrl+C: the MEX API has no documented way to see the key.
- **`map()` before the first pair raises** (`ysp.rt.Error`,
  `ysp_rt:state`). The C call returns 0, which a host caller would take
  for a time.
- **`correlate()` takes an int or a float clock.** An int is the clock's
  own counter. A float is seconds, carried as ns, and `other` comes back as
  seconds. An exception in the callable cannot leave the header's loop. It
  is kept, the remaining reads return a changing dummy value so edge mode
  ends at once, and the exception is raised after the call with its own
  type (Python) or identifier (MEX).
- **The MEX dispatch reads the command into a stack buffer**
  (`mxGetString`), not `mxArrayToString`, so `'now'` allocates nothing in
  the binding. It costs 0.38 to 0.40 us against `ysp_serial('now')`'s 0.48
  to 0.49 us
  ([Bindings: the cost of now()](#bindings-the-cost-of-now-and-the-lateness-of-a-wait)).

### What is not bound, and why

| Part | Why |
|---|---|
| Worker (`yrt_worker_*`) | It runs a C callback at a deadline on an elevated thread. A Python or MATLAB callback would have to take the GIL or the MATLAB thread there, and that is what makes a wake late. The transports already use the worker inside `pulse_async`. |
| Pump (`yrt_pump_*`) | Background compute in C. `ysp.quest.Async` and `ysp.aep.Async` use it for their inference. Python has `threading`, and a pump that calls Python holds the GIL against the frame loop. |
| Event ring (`yrt_ring_*`), instrumentation, `yrt_trace_*` | The ring holds 64-byte records that C producers push and a C writer drains. No ysp Python or MEX API takes a ring, so a host-side ring would connect to nothing. A host log is a list. |
| Scheduling ladder (`yrt_thread_elevate`, `_pin`, `_set_timer_slack`, `yrt_process_lock_memory`, `yrt_timer_resolution_*`, `yrt_cpu_core_type`) | Not safe from an interpreter. Elevation is not undone. On Linux the DEADLINE rung caps the thread at its reservation (1 ms in 10 ms by default), which a Python or MATLAB frame loop exceeds, and the kernel then throttles it. A FIFO interpreter thread that busy-waits holds a core. `mlockall(MCL_FUTURE)` makes the interpreter's later allocations fail at the limit. PsychoPy (`core.rush()`) and Psychtoolbox (`Priority()`) have their own controls for the host thread; `describe()` reports what the thread has. |
| `yrt_real_sleep_until` | It paces a thread of ysp code on the real counter while the clock is virtual. A host script runs on the driver thread and has its own sleep (`time.sleep()`, `WaitSecs`); [A wait on the real counter](#a-wait-on-the-real-counter). |
| Virtual timers (`yrt_virtual_timer`) | A host test drives its own events between waits on the virtual clock. A timer would call back into the interpreter from inside a wait. |
| `yrt_ticks_to_ns`, `yrt_interrupt_time_100ns`, `yrt_thread_id`, `yrt_sched_normalize` | For C code that holds a raw QPC value, a window-message time or a desc. A host user gets other clocks through `correlate()`. |

## Decisions

One table, in groups by topic. "Measured" gives the number behind a
decision, with its machine and conditions, or why none was measured. The
Decision column gives the choice and its reason.

### Decisions: the event ring

| Option | Measured | Decision |
|---|---|---|
| The ring's `used` and `head` counters on one cache line | Mean ns a push, 8 producers and one drainer, 3 runs: one line 427 to 573 (MSVC) and 689 to 821 (gcc, WSL2); two lines 405 to 476 and 588 to 627. The Windows laptop ([The counters on one line or two](#the-counters-on-one-line-or-two)) | Deleted. The counters are on separate lines |
| A mutex around the ring | An elevated producer at 1 kHz beside 7 others, p99.9 a push: 116 to 553 us with the mutex, 1.5 to 2.2 us wait-free (MSVC and MinGW, the Windows laptop) ([The ring bench](#the-ring-bench)) | Rejected. The push is wait-free: fetch-add on two counters ([The push is wait-free](#the-push-is-wait-free-and-that-takes-two-counters)) |
| One lane per producer thread (Tracy's design) | Not measured: not built; the shared counters met every bar ([Against the bars](#against-the-bars)) | The fallback only |

### Decisions: instrumentation and correlation

| Option | Measured | Decision |
|---|---|---|
| The Tracy frame mark as a message with the ysp_rt time | 69 to 264 ns a mark, against 19 to 60 ns for a plot point (Tracy v0.14.1, MSVC and gcc in WSL2, on demand and buffering, the Windows laptop) ([Tracy: a plot or a message](#tracy-a-plot-or-a-message)) | Deleted. The frame mark plots `yrt_ns` |
| The QPC frequency cached in `yrt_now_ns()` | 5 runs, cached against not: 27/27, 32/34, 31/29, 36/37, 32/43 ns, no consistent gain (the Windows laptop; [Instrumentation](#instrumentation-one-record-per-zone-a-plot-for-tracys-clock)) | Not kept. The clock asks for the frequency on each call |
| 16 edges in edge-mode correlation | 4 edges of GetTickCount64 took 62 ms a call; 16 spin 250 ms at the default 15.6 ms tick (the Windows laptop; [Correlation](#correlation-the-width-is-never-0-and-edge-mode-is-short)) | 4 edges by default |

### Decisions: the device clock fit

| Option | Measured | Decision |
|---|---|---|
| Least squares for device stamps that are late, never early | `ysp/audio.h`'s callback times (Windows laptop, Realtek, WASAPI shared, a 10-minute run replayed, prediction 1 s ahead, p99): 207 us with the lower envelope, 359 us with least squares ([audio.md](audio.md#the-fit)) | LATE uses the lower envelope |
| A device-clock slope from a span shorter than 5 s | `ysp/audio.h` measured it worse than the drift it corrects (same run) | The nominal slope until the points span `slope_span_ns` (5 s) |
| A refit for every pair under the line, UNBIASED too | 95,576 refits instead of 950 in the fit benchmark (the Windows laptop; [Measured on synthetic devices](#measured-on-synthetic-devices)) | A refit for a LATE or BRACKET pair under the line only. An UNBIASED pair is under the line half the time |
| The estimators | The lower envelope against least squares: 207 against 359 us (the first row) | LATE: the lower envelope. BRACKET: the line between the bracket ends and the starts minus the quantum, with wide brackets refused ([Quantized replies](#quantized-replies)). UNBIASED: bucket means and least squares. A USB report is late, never early: least squares would put the mean delay into the map. BRACKET is PsychDataPixx's minimum-offset filter with Psychtoolbox's 1.3 ms acceptance bound (devices_spec section 2) |
| Which line under the points | Not measured: a published estimator. The test checks it against a brute force over every pair of points, within 2 ns | The hull edge that spans the mean x (Moon, Skelly and Towsley, INFOCOM 1999). It minimizes the summed gap |
| Thinning | The Windows laptop, `ysp/audio.h`'s fit: 200 ms buckets against 50 ms ([audio.md](audio.md#the-fit)) | One point per 200 ms bucket of host time: the least late pair, or the mean. Fixed memory, and the minimum per bucket keeps what the envelope needs |
| Window | Not measured: a layout rule | 1024 points, fixed in the struct (about 54 KB with BRACKET's lower bounds). The struct's size must agree in every translation unit. 205 s at 200 ms |
| Anchor | Not measured: a design rule | The newest point. A recent event maps over a short tick distance, so slope error matters less |
| Slope | `ysp/audio.h` measured a slope from a shorter span worse than the drift (the second row) | Nominal until the points span 5 s; the offset from the last second until then. BRACKET: the end of the range of feasible slopes nearest the nominal, when the range leaves the nominal out |
| Wrap | Not measured: a counter rule | Unwrap by the tick the map expects at the pair's host time. `micros()` wraps every 71.6 minutes of a board's uptime; a run can cross it |
| Restart | Synthetic devices: a counter reset restarted the fit once, 1.0 to 1.3 s after the reset; a 300 ms stall did not ([Measured on synthetic devices](#measured-on-synthetic-devices)) | Hold a pair more than 50 ms off the map; restart when held pairs agree with each other for 1 s. A timer reset (XID's `e5`) is permanent; a burst after an OS stall arrives within milliseconds. A hold that shifts its oldest pair out after eight pairs never spans 1 s at 100 pairs a second, so the hold keeps every pair of the second |
| Refit | A full refit costs 9 to 23 us (the Windows laptop; [Measured on synthetic devices](#measured-on-synthetic-devices)) | At each new bucket, at each pair while 16 points or fewer, and for a LATE or BRACKET pair under the line |
| Records | Not measured: a format rule | `YRT_KIND_CLOCK` per closed bucket (the existing kind, plus the epoch in `u.u64[2]`), `YRT_KIND_FIT` (8) per refit at a new bucket. An offline fit of the whole session sees the points after each event too. Psychtoolbox's PsychRTBox and XDF files keep the raw pairs for the same reason |
| The map's API | Not measured: an API rule | `int64_t yrt_fit_map()`, 0 before the first pair. The spec's draft. 0 is never a ysp_rt time a rig sees |

### Decisions: quantized replies

The simulator is deterministic, so its numbers do not depend on the
machine ([Quantized replies: the simulator](#quantized-replies-the-simulator)).
The numbers are Q = 1 ms cells unless the row says otherwise.

| Option | Measured | Decision |
|---|---|---|
| BRACKET as LATE's hull edge over the bracket ends | Simulated EyeLink-style replies (whole ms, a query every 20 to 30 ms, 30 s, 10 seeds): slope after 10 s within 29 ppm, against 13 with the middle of the range; the map early by at most 201 us, against 61 ([Quantized replies](#quantized-replies)) | Replaced: the middle of the range of slopes between the bracket ends and the starts minus the quantum. The hull edge only when the range is empty |
| The middle of the range, the lower bound from the stored pair only | The simulator: slope after 10 s 46 to 66 ppm off, worse than the hull edge | Dropped. The least late pair's start is not the bucket's highest start |
| The slope with the most room between the hulls | The simulator: worse than the middle in every cell | Dropped |
| The hull edge's slope, the offset from the last second | The simulator: earlier than the hull edge with its own offset | Dropped |
| The middle, the offset from the last second after the span too | The simulator: the least early of all, but the median 2 to 3 times higher (+90 to +357 us) | Dropped. The median is the usual error |
| The line through the highest feasible value at the newest point | The simulator: never early after the slope turns on, but the median doubled (Q = 1 ms: +63 to +249 us; Q = 0: +1 to +19 us) | Dropped: the median is the usual error. Open: a rig that must have no early sample can ask for it |
| No slope while the range's half-width is over 20, 50 or 100 ppm (a span that grows with the spread does the same) | The simulator: the slope came later and the median rose | Dropped. The middle of a wide range is already better than the hull edge |
| Before the span, a clamped slope with the offset from the whole window | The simulator, ±500 ppm: most early -884 to -1489 us | Dropped. The offset needs the last second |
| A refit also at a pair above the line | The simulator: results moved by 0.6 us or less | Dropped. Cost with no gain |

### Decisions: per-user folders

| Option | Measured | Decision |
|---|---|---|
| Home | Not measured: a dependency rule | `ysp/rt.h`, not `ysp/gfx.h`. The rig profile is read by the device layer and the player, which do not include `ysp/gfx.h`; every header has `ysp/rt.h` |
| `ygfx_default_cache_dir()` | Not measured: its test passes unchanged on Windows, WSL2 and under emcc | A one-line wrapper: `yrt_user_dir(YRT_DIR_CACHE, "progcache", ...)`, with the same behavior |
| Bases | Not measured: the platforms' documented per-user locations | CACHE: `%LOCALAPPDATA%`, `$XDG_CACHE_HOME` or `~/.cache`, `~/Library/Caches`. CONFIG: `%APPDATA%`, `$XDG_CONFIG_HOME` or `~/.config`, `~/Library/Application Support`. `%APPDATA%` roams with a domain profile, which a kept profile wants; a cache does not |
| Rules | Not measured: a security rule | The rules of ysp/gfx.h's program cache: absolute only, no fallback, the wide API and UTF-8 on Windows, on POSIX each existing part refused when all users can write it or another user (not root) owns it, nothing on the web, no folder made. A program cache that someone else can write can be given an entry with a correct hash. A rig profile names devices and latencies; a planted one would bind a role to the wrong device or state a false latency |
| `subdir` | Not measured: a path rule | NULL or "" for the ysp folder; names separated by `/`, converted to `\` on Windows; an empty name, `.`, `..`, a backslash, a colon or a control character refused. The result must stay under `ysp`; `c:x` and `\\` name other roots on Windows |

### Decisions: the virtual clock

| Option | Measured | Decision |
|---|---|---|
| A virtual-clock flag tested in `yrt_now_ns()` and the waits | `yrt_now_ns()` 24.3 to 26.3 ns with it, 23.5 to 26.1 without; wait lateness and `screen_flipstats` header cost inside the run-to-run spread (the Windows laptop, MinGW gcc 16.1 -O2, pinned) ([Virtual clock: cost on the real clock](#virtual-clock-cost-on-the-real-clock)) | Kept: one process-wide virtual clock behind one flag |
| `gfx_capture` on the virtual clock | The frame loop outran the writer thread: 6 of 21 chosen frames read, against 21 of 21 on the real clock (the Windows laptop; [Virtual clock](#virtual-clock)) | The example stays on the real clock |
| A separate wait for `yrt_real_sleep_until()` | A past deadline 12.17 to 12.19 ns a call, against 12.10 to 12.34 for `yrt_sleep_until()`; waits inside the spread (Linux desktop, i5-14500, gcc 12.2 -O2, pinned, not elevated) ([The wait on the real counter: cost](#the-wait-on-the-real-counter-cost)) | It calls the real-clock wait of `yrt_sleep_until()` |

### Decisions: the pump wait

| Option | Measured | Decision |
|---|---|---|
| `yrt_pump_wait()` looks at `done_seq`, then reads the clock, both under the ring lock | An injected stall between the look and the clock read returned TIMEOUT for a seq that the pump finished in the stall, and the pump could not publish (`test_wait_stall`, Linux desktop; a test, not a measured preemption) ([The pump wait's clock before the look](#the-pump-waits-clock-before-the-look)) | The clock first, outside the lock, then the look |
| The rule | Not measured: a correctness rule (`test_wait_stall`) | Read the clock, then look. The timeout comes from the clock read before the look. A stall after the look moves only the next clock read, and the next look sees the seq that the pump passed in the stall. The wait can end one look after its deadline; on Windows and macOS also the time between the clock read and the park (see the park row) |
| The lock | Not measured: a correctness rule | Taken after the clock read, for the look, the `exited` check and the park only; released before the next clock read. The look must be under the lock: the pump publishes and broadcasts under it, so a look outside it could miss the wake and park for a whole slice. A clock read needs no lock |
| The park on Windows and macOS | Not measured: the park's length on Windows and macOS was not built or run | Its length comes from the clock read before the lock. Those parks are relative, and they read the clock under the lock to get their length. Linux parks to an absolute time and reads no clock. The cost: the lock's wait and any stall between the clock read and the park add to the park, so a timeout can end that much past the deadline. The lock's wait is sub-microsecond (the pump holds the ring lock for a few instructions), against the 1 ms granularity of a Windows park |
| Close and reopen | Not measured: a correctness rule | The wait stays registered across each unlock and relock, so a close still destroys nothing until it leaves; after a relock it sees `exited` |
| The cost | Not measured: one lock per wake | One more lock and unlock per wake. A wake is a published message, a stop or a one-second slice |

### Decisions: macOS

| Option | Measured | Decision |
|---|---|---|
| `CLOCK_MONOTONIC` as the macOS clock | Whole microseconds (`clock_getres()` 1000 ns, a correlation width of 1000 ns), frequency adjustments, 14.3 ns a call against 12.3 ns for `mach_absolute_time()` and the timebase (M2 Mac mini, Apple clang 21) ([The clock is mach_absolute_time()](#the-clock-is-mach_absolute_time), [Measured on the Mac](#measured-on-the-mac)) | Replaced by `mach_absolute_time()` |
| The counter | `clock_getres()` 42 ns, the smallest step between two reads 41 ns (the Mac mini) | `mach_absolute_time()`. It is `CLOCK_UPTIME_RAW` (Apple's manual page). CoreAudio's `mHostTime`, `CVTimeStamp.hostTime` and the event timestamps count in it, so `yrt_ticks_to_ns()` maps them with no correlation, as QPC stamps on Windows |
| Sleep | Not measured: a trial does not span a sleep | The clock stops while the Mac sleeps. `CLOCK_MONOTONIC` on Linux stops during a suspend too (macOS's `CLOCK_MONOTONIC` does not) |
| The conversion | Not measured: exactness rule; the timebase is 125/3 on the Mac mini | `t / denom * numer + t % denom * numer / denom`, the timebase read once. The split multiply of the QPC path. `yrt_now_ns()` and `yrt_ticks_to_ns()` share it, so they agree to the bit |
| `clock_gettime_nsec_np(CLOCK_UPTIME_RAW)` | 9.22 to 9.43 ns a call against 12.30 to 12.31 for `yrt_now_ns()` (the Mac mini; [Measured on the Mac](#measured-on-the-mac)) | Not used. It converts inside libc, and a mach stamp then needs a second conversion that must agree with libc's to the bit |
| `yrt_ticks_to_ns()` on macOS | Not measured: follows from the counter | Converts mach units, so a stamp from CoreAudio or an event maps with no correlation |
| On an unprivileged macOS thread: `nanosleep()`, latency QoS tier 0, a kevent timer with `NOTE_LEEWAY` 0 | Coalesced: 5 ms waits 2517, 1268 and 2530 us late at the median; a `NOTE_CRITICAL` kevent timer 38.6 us (M2 Mac mini, quiet) ([The wait on three kinds of thread](#the-wait-on-three-kinds-of-thread)) | Rejected. Such a thread waits on a `NOTE_CRITICAL` timer |
| The `NOTE_CRITICAL` timer on a TIME_CONSTRAINT thread | 42 to 45 us late at the median, against 14 to 16 us for `nanosleep()` (same Mac; same table) | TIME_CONSTRAINT threads keep `nanosleep()` |
| The wait | The only wait measured without coalescing on an unprivileged thread (the Mac mini; same table) | A one-shot `EVFILT_TIMER`, `NOTE_CRITICAL \| NOTE_ABSOLUTE \| NOTE_MACHTIME`, the deadline converted back to mach ticks. Absolute, so a signal or an early wake does not shift it; the loop rechecks the clock |
| Which threads | `nanosleep()` on a TIME_CONSTRAINT thread is 27 to 29 us sooner than the critical timer; the critical timer is 42 us late there (the Mac mini; same table) | Every thread except one that `yrt_thread_elevate()` put on TIME_CONSTRAINT (a thread-local flag). A thread put on that rung by other code (CoreAudio's IO thread) gets the critical timer, and the spin covers its lateness |
| Who owns the kqueue | Not measured: a correctness rule | The calling thread: its first wait opens one (`kqueue()`, close on exec) and keeps it in a pthread key. `yrt_thread_cleanup()` or the thread's exit (the key's destructor) closes it. A fork child forgets the forking thread's descriptor (`pthread_atfork`), because a kqueue is not inherited, and opens its own. Allocation-free after the first wait. One descriptor per waiting thread. A process-wide kqueue does not work: kevent() returns any ready event, and another thread's timer would wake this one |
| If `kqueue()` fails | Not measured: a resource rule | That thread keeps the coalesced `nanosleep()` and does not try again. A descriptor limit should cost accuracy, not a syscall on every wait |
| The worker | A close woke the worker's timed wait in 0.68 to 0.77 ms during a 1 s wait (the Mac mini) | A worker without the TIME_CONSTRAINT rung (`no_elevate`, a refused rung) opens its own kqueue on its thread at start: a user event (`EVFILT_USER`, `EV_CLEAR`) for wakes and the critical timer for the deadline. It waits there with the lock released. A submit, a cancel and a close trigger the user event while it waits. `yrt_worker_close()` closes the kqueue after the join. A timed condition wait is coalesced like any timer. A wake between the unlock and the kevent stays pending, so it is not lost. A wake that comes after a timer fire costs one spurious return, which the loop already handles |
| The pump's done-wait, ysp/serial.h's `select()` timeouts | Not measured: timeouts, not deadlines | Their own waits, not the critical timer. They end a wait for something that did not happen, and a late end costs nothing that is timed |
| A wait from inside a TIME_CONSTRAINT worker's job | Not measured: follows from the flag | `nanosleep()`. The flag is per thread, and the worker set it when it elevated itself |

### Decisions: Linux real-time priority

| Option | Measured | Decision |
|---|---|---|
| SCHED_FIFO 80 only, NORMAL when refused | Under an `rtprio 50` grant the request was refused outright and every ysp thread ran NORMAL (Linux desktop) ([RLIMIT_RTPRIO](#rlimit_rtprio)) | A second request under the grant |
| FIFO 1, 49 or 50 under an `rtprio` grant of 50 | `flipstats`, 3600 frames, 20 spinning load threads: NORMAL 1 drop, `yscr_begin()` max 2159 us; FIFO 1, 49 and 50 no drop, max 67 to 85 us, alike (Linux desktop, i5-14500, liquorix PDS kernel) ([FIFO under an rtprio grant](#fifo-under-an-rtprio-grant)) | The grant when it is above 50, else FIFO 1 |
| Worker and pump threads that inherit their creator's policy | 20 inherited FIFO 50 spin threads on 20 CPUs froze the Linux desktop (PDS kernel, no RT throttling) ([Inherited policy](#inherited-policy)) | They start SCHED_OTHER with explicit attributes and elevate only when asked |

### Decisions: Windows power throttling and P-cores

| Option | Measured | Decision |
|---|---|---|
| No Windows timer-resolution opt-out | Minimized, `timeBeginPeriod(1)` 1 ms waits 14.0 ms late at p50 without it, 0.54 to 0.65 ms with `PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION` (Windows 11 laptop, i7-1360P, AC) ([Throttling: timer resolution](#throttling-timer-resolution)) | `yrt_timer_resolution_begin()` sets the opt-out |
| The process EcoQoS opt-out | Minimized, a fixed computation 1.15 to 1.21 ms with the process opt-out, 1.12 to 1.22 ms with the thread opt-out, 1.42 to 1.60 ms with neither (99 to 100% on E-cores; same laptop) ([Throttling: EcoQoS](#throttling-ecoqos)) | The thread opt-out, on elevated threads and the pump only |
| The EcoQoS opt-out alone for elevated threads | With 8 busy threads: elevated threads on E-cores 55 to 90% of the time; steered to the P-cores, 0%, and the work 9 to 25% faster at p50 (same laptop) ([P-cores with the load](#p-cores-with-the-load)) | `yrt_thread_elevate()` also prefers the P-cores on a hybrid CPU |
| The P-cores split by physical core between two elevated threads | The same as both steered to every P-core (same section) | Not in the header |
| The pump steered to the P-cores | Work 8 to 20% faster, but a wake p99 of 14.5 ms in 1 run of 4, against 0.14 ms (same section) | The pump is not steered |
| Core types from `/sys/devices/cpu_core` and `cpu_atom` on Linux | WSL2 on the i7-1360P showed 8 identical vCPUs and neither file, so a parser could not be checked ([Core type of a pinned CPU](#core-type-of-a-pinned-cpu)) | Not read: `YRT_CORE_UNKNOWN` on Linux |

### Decisions: bindings

| Option | Measured | Decision |
|---|---|---|
| A host clock taken as the ysp_rt clock | The Windows laptop: `time.perf_counter_ns()` had no offset in CPython 3.12.11 and 3.14.3 but a process-start origin in 3.9.25; `time.monotonic_ns()` was offset by tens of ms in 3.9 and 3.12; PsychoPy 2026.1.2's `core.getTime()` has a process-start origin ([How the bindings behave](#how-the-bindings-behave)) | Not assumed. The manuals say: map a host clock with `correlate()`, once, and keep the offset |
| `mxArrayToString` for the MEX command | The stack buffer's `'now'`: 0.38 to 0.40 us, against 0.48 to 0.49 us for `ysp_serial('now')`; `mxArrayToString` not timed (the Windows laptop, MATLAB R2023a; [Bindings: the cost of now()](#bindings-the-cost-of-now-and-the-lateness-of-a-wait)) | `mxGetString` into a stack buffer, so `'now'` allocates nothing in the binding |

## Measurements

The runs of the ring bench, the instrumentation and the correlation on the
Windows laptop, WSL2 and node have no date in the record. Git records them on
2026-10-05. They come from
`examples/rt/ring_bench.c`.

### The ring bench

Per push, ns, mean and 99th percentile over blocks of 64:

| Build | Stamps set | t_ns and tid 0 |
|---|---|---|
| MSVC | 15.9, 17.2 | 42.9, 46.9 |
| MinGW gcc | 14.4, 17.2 | 36.6, 53.1 |
| gcc WSL2 | 14 to 37, 45 | 76, 137 |
| emcc, node | 30.5, 92 | 214, 976 |

Under node one clock read costs 190 ns, which is most of the stamped push.

B2, per push with N producers back-to-back and one drainer, mean and p99 ns:

| Build | 2 | 4 | 8 |
|---|---|---|---|
| MSVC | 156, 213 | 239, 559 | 531, 1669 |
| MinGW gcc | 143, 177 | 287, 731 | 552, 1864 |
| gcc WSL2 | 351, 1641 | 762, 4208 | 1469, 7757 |
| emcc, node | 307, 972 | | |

In WSL2, 8 producers and a drainer are 9 busy threads on 8 vCPUs, so the
8-producer row includes preemption.

B3, one producer at the top of the ladder pushing every 1 ms while 7 others
push, per push including two clock reads, ns:

| Build | Policy | Control (no push) p99.9 | Wait-free p99.9 | Mutex p99.9 |
|---|---|---|---|---|
| MSVC, 3 runs | TIME_CRITICAL | 500 to 900 | 1500 to 2200 | 227,600 to 553,400 |
| MinGW gcc | TIME_CRITICAL | 1000 | 2000 | 115,900 |
| gcc WSL2 as root, 2 runs | DEADLINE | 680 to 1009 | 1166 to 27,961 | 10,958,556 to 11,350,073 |

The 28 us in WSL2 is one of two runs; the control run beside it had a 159 us
maximum, which is the virtual machine, not the ring.

Drain, ns per record: 1.4 to 5.7 (MSVC), 2.4 to 3.5 (MinGW), 1.6 to 2.0
(WSL2), 3.0 to 5.1 (node).

A zone pair, mean ns:

| Mode | MSVC | MinGW gcc | gcc WSL2 | emcc, node |
|---|---|---|---|---|
| Default (nothing) | empty loop | | empty loop | |
| Trace ring, attached | 66 to 72 | 95 | 52 to 55 | 471 |
| Trace ring, not attached | under 1 over empty | under 1 | under 1 | 2 |
| Tracy, on demand, not connected | 10 | | 2 | |
| Tracy, buffering | 90 | | 65 | |

One MSVC run measured 149 ns for the attached zone pair right after the
oversubscription section; three runs on their own measured 66 to 72.

B6, `yrt_correlate()` with the default tries:

| Clock | Tightest width | Call |
|---|---|---|
| yrt_now_ns itself (Windows) | 100 ns | 1.3 to 2.1 us |
| QueryInterruptTimePrecise | 100 ns | 1.2 to 1.9 us |
| GetTickCount64, edge mode | 100 to 200 ns | 62 ms |
| CLOCK_MONOTONIC_RAW (WSL2) | 41 ns | 1.1 us |
| yrt_now_ns itself (node) | 256 ns | 8.7 us |

### The counters on one line or two

Mean ns per push with 8 producers back-to-back and one drainer, three runs
each, the Windows laptop:

| Build | One line | Two lines |
|---|---|---|
| MSVC, Windows 11 | 573, 427, 546 | 405, 476, 415 |
| gcc, WSL2 | 689, 821, 785 | 588, 627, 600 |

The two-line layout also pushed more records per second at 2, 4 and 8
producers on both (MSVC 14 to 17 million against 12 to 14 million).

### Drain stalls

In B3 (7 normal-priority producers at 1.1 million records a second), the
drain waited behind an unpublished push for up to 5.2 ms on Windows and
2.6 ms in WSL2 while the drainer polled throughout, and the elevated
producer had 4 to 684 of 5000 pushes refused per run.

B3c holds one ticket unpublished for a set time while a producer pushes at
6000 records a second into 4096 slots, the load of a full rig:

| Stall | Pushes during it | Refused (Windows) | Refused (WSL2) |
|---|---|---|---|
| 100 ms | 600 | 0 | 0 |
| 400 ms | 2400 | 0 | 0 |
| 600 ms | 3600 | 0 | 0 |
| 800 ms | 4800 | 705 | 674 |
| 1200 ms | 7200 | 3105 | 3105 |

B3b put a below-normal producer on a machine with twice as many spinning
threads as CPUs for 10 s (Windows) and 25 s (WSL2). The elevated producer
had no push refused and no stall was seen. The below-normal producer
mostly did not run.

### Tracy: a plot or a message

| Tracy v0.14.1 | Plot, ns | Message, ns |
|---|---|---|
| MSVC, on demand, not connected | 40 | 159 |
| MSVC, buffering | 60 | 264 |
| gcc WSL2, on demand, not connected | 19 | 69 |
| gcc WSL2, buffering | 43 | 119 |

### WebAssembly: clock and waits

emcc 6.0.10, node 24, `-pthread -sPROXY_TO_PTHREAD=1`, on the development
machine, node inside Docker, the machine loaded by other work.

- Clock: Emscripten's `clock_getres()` claims 1 ns. The smallest step
  that two reads show is 0.26 us on a pthread and 0.48 us on the main
  thread; one read costs 0.6 us and 3.4 us.
- Waits (`examples/rt/jitter.c`, five runs of 2 ms waits on a pthread):
  the median wake was 118 to 251 us late with no spin window, 0.1 to 47
  us with the default 200 us, and 0.1 us with 1 ms. The p99 ranged from
  0.1 ms to 20 ms; it is the host's, not wasm's.

In a browser the clock step depends on isolation: 5 us isolated in
Chrome 154 and Edge 155, 20 us in Firefox 154 to 157; 100 us and 1 ms
not isolated ([web.md](web.md#isolation-and-the-service-worker), the
self-test, which calls `yrt_get_clock_info()` and `yrt_correlate()`).
The waits were not timed in a browser.

### Against the bars

The bars were set before the measurements, against a 16.7 ms frame and a
full rig's load of about 100 records a frame.

| Bar | Result |
|---|---|
| Push mean, one thread, at most 100 ns | Met everywhere. Stamped pushes under node (214 ns) miss it, because of the clock read. |
| Push p99, one thread, at most 200 ns | Met natively. Missed under node with stamping (976 ns). |
| Push mean, 8 producers, at most 1 us | Met on Windows (0.53, 0.55 us). Missed in WSL2 (1.47 us), where the threads outnumber the vCPUs. |
| Elevated producer p99.9, at most 10 us and below the mutex | Met on Windows (1.5 to 2.2 us against 116 to 553 us). WSL2 missed it in one of two runs (28 us), with the VM's own stalls visible in the control. |
| Drain, at most 30 ns a record | Met everywhere (6 ns or less). |
| Zone, trace ring attached, at most 150 ns | Met natively (52 to 95 ns; one run 149 ns). Missed under node (471 ns). |
| Default macros cost nothing | Met: the same as an empty loop, and the compile check proves no argument is evaluated. |
| Correlation width at most 1 us, call at most 20 us | Met everywhere. |

### Measured on synthetic devices

Seeded devices with a known offset and rate; the error is the map minus
the true line at each new pair's tick, which is when a reader maps an
event. Four seed sets (the test's, +100, +200, +300). "From 205 s" is with
a full window.

The runs are seeded simulations on a virtual clock, so the numbers do not
depend on the machine. Git records them on
2026-10-08; the BRACKET row is from the current estimator
([Quantized replies: the tests and the users](#quantized-replies-the-tests-and-the-users)).

| Scenario | Path | From 10 s, us | From 205 s, us | Rate error |
|---|---|---|---|---|
| LATE, ms timer, 100 pairs/s, +100 ppm | 1 ms USB frame, 0.1 ms exponential tail, 16 ms bursts (1%), 60 to 200 ms stalls (0.2%) | -75 to +240 | -47 to +91 | 0.3 ppm or less |
| LATE, us counter wrapping at 200 s, -80 ppm | as above | -12 to +46 | -5 to +18 | 0.05 ppm or less |
| LATE, ms timer, counter reset at 300 s | as above, no stalls | -98 to +284 (10 s after the reset excluded) | -98 to +247 | 0.9 ppm or less (the second epoch is short) |
| LATE, 300 ms stall at 200 s | as above | -70 to +214 | +4 to +113 | 0.4 ppm or less |
| LATE, a press every 2 to 4 s | a 16 ms latency timer's phase | -1359 to +8663 (from 2 min) | -1359 to +3201 | 0.6 ppm or less |
| BRACKET, a query every 100 ms | brackets of 0.4 to 3 ms, over 1.3 ms refused | -375 to +263 | -27 to +92 | 0.1 ppm or less |
| UNBIASED, us counter, -50 ppm | symmetric noise, SD 115 us | -23 to +22 | -5 to +7 | 0.02 ppm or less |
| LATE, the first 5 s (0.3 to 4.9 s), +500 ppm | 1 ms frame, 0.1 ms tail | -541 to +160 at the pair; -641 to +60 200 ms ahead | | nominal slope |

Dense pairs give a map within tens of us of the truth once the window
holds a few minutes. The early minutes are worse: the BRACKET case was up
to 375 us early from 10 s, from a slope fitted over a short span. Sparse
pairs behind a coarse timer give millisecond errors for minutes. The rate
converges to the truth within a ppm in every case.

A counter reset restarted the fit once, 1.0 to 1.3 s after the reset (the
1 s hold plus the bucket). A 300 ms stall, whose 30 late pairs arrive
together, did not restart it.

Cost, `fit_bench.c` (a scratch program, not kept): 1000 pairs a second
with a full window, `yrt_thread_elevate()`, under the timing guard, two
runs with MinGW gcc 16.1 -O2 and one with MSVC 19.44 /O2, the Windows
laptop on AC, recorded in git on 2026-10-08. The BRACKET
row is from a build that fitted BRACKET as LATE's hull edge over the
bracket ends; [Quantized replies: cost](#quantized-replies-cost) has the
current estimator's refit on the Linux desktop.

| Mode | Refit, p50 / p99 / max us | Pair without a refit, p99 | Refits per second |
|---|---|---|---|
| LATE | 11.1 to 22.5 / 14.9 to 28.3 / 19.7 to 49.8 | 0.1 us | 5 (one per bucket) |
| BRACKET | 11.0 to 22.2 / 14.1 to 28.0 / 19.8 to 40.1 | 0.1 us | 5 |
| UNBIASED | 9.2 to 9.7 / 13.0 / 13.4 to 36.0 | 0.1 us | 5 |

The clock ticks at 100 ns, so "0.1 us" is one tick. The first gcc run was
about 1.7 times slower than the second for every refit; the cause (a core
type, a clock speed) was not looked for.

### Quantized replies: the simulator

A deterministic simulator (`sim.c`, scratch, not kept): BRACKET, a ns
clock, a query every P to 1.5 P, a round trip drawn from 0.2 to 1 ms and
the device's read drawn inside it, 10 seeds, 30 s, the error at each 1 ms
of host time from the first pair.

Each cell is "hull edge / range middle": the hull edge is LATE's estimator
on the bracket ends, and the range middle is the current BRACKET estimator
([Quantized replies](#quantized-replies)). An error is the map minus the
truth, in us; negative is early. Load "yes" makes 30 % of replies later by
an exponential delay with a 300 us mean (a busy reader). "Slope within 10
ppm from" is the last time, over the seeds, that the slope was more than
10 ppm off. The first seconds count: the early side of the -500 ppm rows
is the nominal slope's drift before a slope is known.

Q = 1 ms, `desc.quantum_ns` = 1 ms:

| Period, ms | ppm | Load | Median | p1 | p99 | Most early | Slope within 10 ppm from, s | Slope error after 10 s, ppm |
|---|---|---|---|---|---|---|---|---|
| 10 | 0 | no | +42 / +36 | -29 / -11 | +250 / +250 | -56 / -16 | 11.2 / 7.2 | 10 / 10 |
| 10 | +50 | no | +32 / +30 | -28 / -21 | +264 / +264 | -49 / -33 | 11.2 / 7.6 | 17 / 6 |
| 10 | -50 | no | +34 / +35 | -53 / -19 | +221 / +221 | -78 / -27 | 19.7 / 7.3 | 13 / 7 |
| 10 | +500 | no | +48 / +39 | -25 / +3 | +402 / +349 | -32 / -6 | 16.4 / 6.6 | 10 / 5 |
| 10 | -500 | no | +28 / +28 | -413 / -197 | +161 / +173 | -520 / -341 | 13.0 / 9.2 | 21 / 7 |
| 20 | 0 | no | +50 / +43 | -116 / -32 | +303 / +303 | -180 / -52 | 17.4 / 12.6 | 27 / 12 |
| 20 | +50 | no | +51 / +42 | -99 / -25 | +347 / +347 | -151 / -41 | 20.9 / 11.0 | 20 / 12 |
| 20 | -50 | no | +40 / +33 | -126 / -25 | +246 / +246 | -161 / -61 | 19.5 / 13.8 | 26 / 14 |
| 20 | +500 | no | +47 / +36 | -62 / -32 | +492 / +426 | -102 / -52 | 17.9 / 12.4 | 29 / 14 |
| 20 | -500 | no | +23 / +28 | -410 / -216 | +218 / +243 | -531 / -387 | 11.9 / 10.2 | 21 / 10 |
| 100 | 0 | no | +89 / +96 | -148 / -14 | +729 / +729 | -207 / -96 | 23.3 / 20.3 | 28 / 19 |
| 100 | +50 | no | +116 / +90 | -263 / -50 | +748 / +748 | -346 / -70 | 27.3 / 15.8 | 38 / 20 |
| 100 | -50 | no | +140 / +96 | -122 / -18 | +726 / +726 | -160 / -35 | 26.1 / 15.5 | 73 / 22 |
| 100 | +500 | no | +121 / +104 | -148 / -1 | +812 / +763 | -254 / -16 | 26.9 / 17.1 | 38 / 28 |
| 100 | -500 | no | +119 / +116 | -282 / -204 | +546 / +548 | -428 / -422 | 25.1 / 20.3 | 29 / 21 |
| 10 | 0 | yes | +52 / +38 | -69 / -4 | +324 / +324 | -91 / -18 | 17.0 / 9.4 | 14 / 8 |
| 10 | +50 | yes | +54 / +40 | -54 / -6 | +255 / +255 | -85 / -18 | 16.4 / 9.2 | 23 / 8 |
| 10 | -50 | yes | +40 / +37 | -60 / -17 | +310 / +310 | -74 / -24 | 13.4 / 7.6 | 20 / 8 |
| 10 | +500 | yes | +51 / +41 | -36 / -10 | +450 / +394 | -75 / -31 | 12.4 / 9.2 | 23 / 9 |
| 10 | -500 | yes | +40 / +34 | -407 / -158 | +193 / +222 | -557 / -300 | 14.7 / 8.2 | 30 / 10 |
| 20 | 0 | yes | +65 / +50 | -44 / -10 | +367 / +367 | -126 / -13 | 17.1 / 7.1 | 32 / 10 |
| 20 | +50 | yes | +59 / +40 | -56 / -10 | +375 / +375 | -80 / -23 | 19.6 / 11.0 | 15 / 12 |
| 20 | -50 | yes | +61 / +56 | -39 / -35 | +348 / +344 | -148 / -47 | 19.3 / 12.9 | 26 / 12 |
| 20 | +500 | yes | +76 / +58 | -62 / -17 | +509 / +469 | -93 / -24 | 20.4 / 8.9 | 15 / 10 |
| 20 | -500 | yes | +36 / +45 | -392 / -174 | +256 / +243 | -520 / -403 | 18.0 / 10.8 | 23 / 12 |
| 100 | 0 | yes | +109 / +102 | -126 / -86 | +738 / +713 | -221 / -103 | 24.2 / 19.3 | 45 / 25 |
| 100 | +50 | yes | +94 / +98 | -134 / -5 | +765 / +765 | -329 / -90 | 27.6 / 17.8 | 34 / 19 |
| 100 | -50 | yes | +149 / +92 | -96 / -40 | +674 / +674 | -448 / -152 | 21.5 / 21.9 | 49 / 24 |
| 100 | +500 | yes | +189 / +133 | -71 / -33 | +948 / +903 | -261 / -63 | 29.5 / 17.7 | 37 / 28 |
| 100 | -500 | yes | +80 / +84 | -307 / -174 | +570 / +571 | -484 / -411 | 29.8 / 17.6 | 81 / 28 |

Q = 0 (ns replies; the quantum is one tick):

| Period, ms | ppm | Load | Median | p1 | p99 | Most early | Slope within 10 ppm from, s | Slope error after 10 s, ppm |
|---|---|---|---|---|---|---|---|---|
| 10 | 0 | no | +1 / +0 | -6 / -1 | +29 / +29 | -13 / -3 | 0.0 / 0.0 | 3 / 1 |
| 10 | +50 | no | +1 / +0 | -6 / -1 | +46 / +44 | -13 / -3 | 5.2 / 2.6 | 3 / 1 |
| 10 | -50 | no | +0 / +0 | -46 / -18 | +18 / +19 | -59 / -48 | 5.2 / 3.6 | 3 / 1 |
| 10 | +500 | no | +1 / +1 | -9 / -2 | +130 / +70 | -13 / -7 | 5.2 / 4.2 | 3 / 1 |
| 10 | -500 | no | +0 / +0 | -538 / -46 | +18 / +18 | -598 / -152 | 5.2 / 3.8 | 3 / 1 |
| 20 | 0 | no | +1 / +1 | -11 / -3 | +44 / +44 | -17 / -5 | 0.0 / 0.0 | 3 / 1 |
| 20 | +50 | no | +1 / +1 | -11 / -3 | +69 / +65 | -17 / -5 | 5.2 / 4.5 | 3 / 1 |
| 20 | -50 | no | +0 / +1 | -43 / -21 | +33 / +40 | -58 / -51 | 5.2 / 4.8 | 3 / 1 |
| 20 | +500 | no | +1 / +1 | -10 / -2 | +184 / +103 | -13 / -11 | 5.2 / 5.2 | 3 / 1 |
| 20 | -500 | no | +0 / +1 | -520 / -74 | +20 / +36 | -593 / -184 | 5.2 / 4.8 | 3 / 1 |
| 100 | 0 | no | +9 / +7 | -31 / -24 | +174 / +167 | -67 / -35 | 9.3 / 5.5 | 6 / 3 |
| 100 | +50 | no | +10 / +9 | -31 / -24 | +192 / +190 | -67 / -35 | 9.3 / 5.5 | 6 / 3 |
| 100 | -50 | no | +7 / +7 | -44 / -28 | +154 / +152 | -67 / -51 | 9.3 / 5.5 | 6 / 3 |
| 100 | +500 | no | +10 / +9 | -30 / -20 | +385 / +261 | -67 / -35 | 9.3 / 7.3 | 7 / 4 |
| 100 | -500 | no | +4 / +6 | -483 / -158 | +102 / +148 | -614 / -386 | 9.3 / 5.5 | 6 / 5 |
| 10 | 0 | yes | +1 / +1 | -2 / -1 | +29 / +29 | -5 / -3 | 0.0 / 0.0 | 1 / 1 |
| 10 | +50 | yes | +1 / +1 | -2 / -1 | +53 / +41 | -5 / -3 | 5.2 / 3.8 | 1 / 1 |
| 10 | -50 | yes | +1 / +1 | -47 / -17 | +23 / +27 | -58 / -49 | 5.2 / 3.4 | 1 / 1 |
| 10 | +500 | yes | +1 / +1 | -7 / -4 | +158 / +75 | -11 / -5 | 5.6 / 5.0 | 2 / 1 |
| 10 | -500 | yes | +1 / +1 | -531 / -54 | +19 / +25 | -591 / -161 | 5.2 / 4.2 | 1 / 1 |
| 20 | 0 | yes | +3 / +1 | -3 / -3 | +74 / +74 | -6 / -7 | 5.3 / 0.0 | 3 / 1 |
| 20 | +50 | yes | +3 / +2 | -3 / -3 | +85 / +78 | -6 / -7 | 5.3 / 4.9 | 3 / 1 |
| 20 | -50 | yes | +1 / +1 | -42 / -23 | +61 / +64 | -57 / -43 | 5.3 / 4.4 | 3 / 1 |
| 20 | +500 | yes | +3 / +2 | -4 / -4 | +215 / +121 | -9 / -6 | 5.3 / 5.2 | 3 / 1 |
| 20 | -500 | yes | +1 / +2 | -514 / -81 | +29 / +44 | -588 / -193 | 5.3 / 4.6 | 6 / 2 |
| 100 | 0 | yes | +6 / +5 | -31 / -17 | +272 / +272 | -68 / -55 | 12.6 / 8.5 | 22 / 6 |
| 100 | +50 | yes | +7 / +5 | -31 / -17 | +291 / +291 | -68 / -55 | 12.6 / 8.5 | 22 / 6 |
| 100 | -50 | yes | +5 / +4 | -38 / -31 | +260 / +260 | -68 / -55 | 12.6 / 8.5 | 22 / 6 |
| 100 | +500 | yes | +6 / +5 | -31 / -17 | +489 / +420 | -68 / -55 | 12.6 / 8.5 | 22 / 6 |
| 100 | -500 | yes | +3 / +3 | -476 / -136 | +134 / +215 | -607 / -378 | 12.6 / 8.5 | 22 / 7 |

EyeLink-like: Q = 1 ms, round trips of 0.15 to 0.45 ms (the fake's), a
query every 20 to 30 ms:

| Period, ms | ppm | Load | Median | p1 | p99 | Most early | Slope within 10 ppm from, s | Slope error after 10 s, ppm |
|---|---|---|---|---|---|---|---|---|
| 20 | 0 | no | +33 / +30 | -30 / -8 | +246 / +245 | -48 / -21 | 12.6 / 9.3 | 21 / 8 |
| 20 | +50 | no | +48 / +33 | -72 / -29 | +240 / +240 | -183 / -61 | 13.9 / 11.4 | 20 / 12 |
| 20 | -50 | no | +32 / +26 | -33 / -29 | +209 / +209 | -78 / -45 | 10.9 / 8.8 | 17 / 7 |
| 20 | +500 | no | +47 / +34 | -44 / -11 | +413 / +348 | -107 / -25 | 12.0 / 10.0 | 24 / 10 |
| 20 | -500 | no | +28 / +25 | -447 / -177 | +165 / +189 | -579 / -436 | 13.9 / 9.4 | 22 / 10 |
| 20 | 0 | yes | +59 / +47 | -16 / -15 | +274 / +274 | -159 / -52 | 11.5 / 10.2 | 12 / 12 |
| 20 | +50 | yes | +40 / +36 | -64 / -19 | +289 / +289 | -84 / -23 | 11.3 / 7.9 | 16 / 8 |
| 20 | -50 | yes | +56 / +35 | -96 / -27 | +279 / +268 | -201 / -58 | 18.3 / 8.2 | 24 / 9 |
| 20 | +500 | yes | +51 / +39 | -80 / -26 | +473 / +416 | -146 / -35 | 15.3 / 10.6 | 29 / 13 |
| 20 | -500 | yes | +33 / +26 | -415 / -175 | +183 / +193 | -561 / -348 | 15.2 / 8.0 | 20 / 8 |

What the tables say:

- With 1 ms replies the slope after 10 s is within 28 ppm instead of 81
  (all cells), and within 13 instead of 29 for the EyeLink-like cells.
  With a crystal within ±50 ppm, the EyeLink-like map is early by at most
  61 us instead of 201.
- With ns replies the early side shrinks most at ±500 ppm (p1 -538 to -46
  us at 10 ms): the slope turns on 0.2 to 0.5 s after the first pair
  (the EyeLink-like runs at Q = 0), not at 5 s.
- The median falls in most cells and rises by at most 9 us (Q = 1 ms,
  20 ms, -500 ppm, load). p99 rises only in -500 ppm cells, by at most
  81 us (Q = 0, 100 ms, load): the slope before the span leaves the map
  later there.
- The time to a slope within 10 ppm is shorter or the same in every cell
  except one (Q = 1 ms, 100 ms, -50 ppm, load: 21.5 to 21.9 s).

### Quantized replies: the tests and the users

`rt_test` (`test_fit_bracket`, the BRACKET row of [Measured on synthetic
devices](#measured-on-synthetic-devices): a us counter, brackets of 0.4 to
3 ms, a query every 100 ms), from 10 s, four seed sets:

| Seed | Hull edge, us | Range middle, us |
|---|---|---|
| 6 | -327 to +349 | -199 to +218 |
| 106 | -172 to +628 | -375 to +263 |
| 206 | -106 to +452 | -299 to +179 |
| 306 | -313 to +298 | -192 to +145 |

From 205 s: -42 to +110 with the hull edge, -27 to +92 with the range
middle. The largest error falls in every seed; the early side grows in
two. `test_fit_quantum` (EyeLink-like, four seed sets, Q declared): at
worst 24.4 us early, the median +6.6 to +37.0 us, the slope within 1.5 ppm
at the end; with Q undeclared 61.7 us early and 5.6 ppm.

On the Linux desktop (gcc 12.2), the hull edge against the range middle:

| User | Result |
|---|---|
| `test_eye` (1 kHz, 100 ms probes, quiet) | p1 of the map's error in 4 runs: -89, +7.5, -68, -130 us with the hull edge; -25.7, +7.1, +6.6, +6.1 us with the range middle |
| `test_eye` on 4 CPUs (`taskset` 12-15) beside 8 busy threads, load average about 8 | 1 of 6 runs early with the hull edge (-91 us); 0 of 6 with the range middle (the least late sample -0.7 us) |
| `net_test`, `device_test` | The same output except timing lines and the instance size in `device_test` (44,992 to 61,392 bytes). Their fits are LATE or UNBIASED. `test_dpx`, `test_dataset`, `test_rigfile_eye`, `test_eye_pupil`, `test_eye_mouse` pass |
| CI's byte checks (`.github/workflows/ci.yml`): `trial_fixation_check --sim` (3 variants), `trial_eeg_triggers --sim`, `eye_mouse_gaze --sim`, `response_lag --sim` | The same CSV bytes and exit codes with either estimator; only the timing lines of the console output differ |

UNBIASED rate error (`net_test`, the `ynet` LSL inlet, -50 ppm, 100
seeds): -16.8 to +11.3 ppm, with the fit's own unit (the spread over the x
spread of the points) 4.6 to 14.7 ppm, at most 1.71 units. The BRACKET
change does not move it.

The lower bounds add 16 KB to each struct that holds a fit: `yrt_fit`
37,408 to 53,808 bytes, `ydev_device` 44,992 to 61,392, `ydpx_dev` 44,656
to 61,056, `ynet_inlet` 160,048 to 192,848 and `yeye_tracker` 351,712 to
384,512.

### Quantized replies: cost

`bench.c` (scratch): gcc 12.2 -O2, the Linux desktop, pinned to CPU 6, a
full window, 1000 pairs a second, load average 1.1. A BRACKET refit: p50
13.1 to 14.0 us with the hull edge, 19.9 to 21.0 us with the range middle;
p99 16.6 to 17.0 against 23.6 to 24.5 us; max 18.0 to 18.6 against 24.2 to
26.8 us. A pair without a refit: p99 0.03 us with either. The refit
happens once per bucket (5 a second), so the cost is about 0.01 % of a
core.

### Virtual clock: cost on the real clock

`yrt_now_ns()` and the three waits test one flag first. Measured on
2026-10-14 on the Windows laptop (Iris Xe, 16 logical CPUs, AC power, under
the shared guard with no build running), a build without the flag against
one with it, interleaved:

| Measure | Without the flag | With the flag |
|---|---|---|
| `yrt_now_ns()`, ns a call: median of 7 runs of 20 M calls, thread pinned to CPU 2, MinGW-w64 gcc 16.1 -O2; 6 rounds | 23.5 to 26.1 | 24.3 to 26.3 |
| `yrt_sleep_until()` lateness, 2000 waits of 1.0 to 2.8 ms, default spin, not pinned; 3 rounds: median / p99 | 0 / 2.4 to 172 us | 0 / 0.2 to 10.9 us |
| `screen_flipstats --sim --frames 1200` (real clock), header cost in `yscr_begin()`, p50 / p99, us, MSVC 19.44 Release; 3 rounds | 6.7 to 7.2 / 14.4 to 15.4 | 6.5 to 6.8 / 13.3 to 14.8 |
| The same, header cost in `yscr_flip()` | 2.0 to 2.5 / 4.3 to 4.5 | 1.8 to 2.0 / 4.3 to 4.5 |

The difference is inside the run-to-run spread on every line. Unpinned,
the clock bench's medians moved by 6 ns between runs of the same binary
(the scheduler moved it between core types), so only the pinned rounds
count.

### The wait on the real counter: cost

Measured on 2026-12-16 on the Linux desktop (i5-14500, Debian 12.7,
kernel 6.11.5 liquorix, gcc 12.2 -O2), the bench thread pinned to CPU 4
and not elevated, nothing else running (load average 0.9 to 1.5 from an
earlier build), real clock, the two calls interleaved. 3 rounds:

| Measure | `yrt_sleep_until()` | `yrt_real_sleep_until()` |
|---|---|---|
| A deadline in the past (one clock read and the return), ns a call, median of 7 runs of 20 M calls | 12.10 to 12.34 | 12.17 to 12.19 |
| Lateness, 2000 waits of 1.0 to 2.8 ms, spin 0 (eye.h's sleep): median / p99, us | 6.31 to 6.45 / 9.11 to 9.64 | 6.31 to 6.44 / 8.90 to 9.37 |
| The same, default spin (200 us): median / p99, us | 0.02 to 0.03 / 0.05 | 0.02 to 0.03 / 0.05 |

The difference is inside the run-to-run spread on every line. The flag
test costs less than the spread of a clock read.

### The rest of the macOS path: checks

The M2 Mac mini, macOS 27.0.1, 2026-11-04:

| Part | Result on the M2 Mac mini |
|---|---|
| Scheduling ladder | An unprivileged thread got `YRT_POLICY_TIME_CONSTRAINT`. `thread_policy_get()` read back what was asked, in mach units: 2 ms of 16.67 ms with a 4 ms constraint gave computation 48,000, period 400,000, constraint 96,000, not preemptible. With a 100 ms computation in a 1 s period the rung was refused and the thread got `YRT_POLICY_FIFO`, also without privilege |
| Pump below normal | `THREAD_PRECEDENCE_POLICY` gave `YRT_POLICY_BELOW_NORMAL` |
| Relative condition waits | The worker and pump tests, including the wait against stop and restart hammer, pass |
| Per-user folders | `~/Library/Caches/ysp/...` and `~/Library/Application Support/ysp/...` with the real `HOME`; `HOME=/tmp` is refused (`/tmp` is a symbolic link to `/private/tmp`, 1777, and `stat()` follows it) |
| Thread id | `pthread_threadid_np()`, truncated to 32 bits |
| Core types | Unknown: no macOS call is read. Apple silicon has P- and E-cores, and macOS gives no thread affinity, so `pin=none` is all the header can do |

### Edge mode under load

The Windows laptop, MSVC Debug, 2026-10-22: 128 busy threads on 16
logical processors. Of 10 runs of 4 edges of a 1 ms clock with a 50 ms
timeout, 2 ran out after 3 edges or took longer than 50 ms.

### Measured on the Mac

2026-11-05, 01:39 to 01:40, the M2 Mac mini (Apple M2, 4 P-cores and
4 E-cores), macOS 27.0.1, AC power, the console locked and the display
asleep. No other build or test ran (`top` showed no process over 7 % CPU;
the 1-minute load average was 1.7 to 2.7, falling from the earlier
builds). The `macos` preset's Release build (Apple clang 21, `-O3`). macOS
gives no thread affinity, so nothing was pinned. One run each unless
stated.

`rt_jitter` (examples/rt/jitter.c): the waiting thread and the worker got
`YRT_POLICY_TIME_CONSTRAINT` without privilege. Lateness of
`yrt_sleep_until()` for 2 ms waits, us, min / median / p99 / max:

| Run | No spin | 200 us spin (default) | 1 ms spin |
|---|---|---|---|
| 200 waits, run 1 | 3.0 / 9.5 / 18.9 / 21.7 | 0.0 / 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 / 0.0 |
| 200 waits, run 2 | 4.0 / 15.6 / 30.9 / 41.6 | 0.0 / 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 / 0.0 |
| 2000 waits | 6.2 / 15.2 / 29.7 / 43.3 | 0.0 / 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 / 0.1 |

The worker's 5 ms job ran 0.2, 0.2 and 0.8 us after its deadline. Without
a spin, `nanosleep()` at `TIME_CONSTRAINT` woke 10 to 16 us late at the
median and at most 43 us late; on the Windows laptop a normal-priority
thread's waitable timer woke about 400 us late at the median
([Bindings: the cost of now()](#bindings-the-cost-of-now-and-the-lateness-of-a-wait)).
With the default spin no wait was a measurable 0.1 us late. These are
elevated threads on an idle machine. A normal thread that waits with
`nanosleep()` is coalesced, a quarter to a half of each wait late: see
[The wait on macOS](#the-wait-on-macos).

The clock, ns a call: median of 7 runs of 20 M calls, the four clocks
interleaved, two rounds (`build/scratch/clockcost.c`, a scratch bench
in the worktree, not kept):

| Call | Round 1 | Round 2 |
|---|---|---|
| `yrt_now_ns()` (`mach_absolute_time()` and the timebase) | 12.30 | 12.31 |
| `mach_absolute_time()` | 5.15 | 5.15 |
| `clock_gettime_nsec_np(CLOCK_UPTIME_RAW)` | 9.22 | 9.43 |
| `clock_gettime_nsec_np(CLOCK_MONOTONIC)`, about the cost of `CLOCK_MONOTONIC` | 14.31 | 14.31 |

The two divisions by the timebase cost about 7 ns over the raw counter.
`yrt_now_ns()` is about 2 ns cheaper than `CLOCK_MONOTONIC`, so no faster
conversion was tried.

`rt_ring_bench` with no arguments (1 M pushes, up to 8 producers, 2 s of
B3), ns, mean / p99 (B3: p99 / p99.9):

| Measure | Result |
|---|---|
| B1 push, stamps set | 13.0 / 14.3 |
| B1 push, stamped (t_ns and tid 0) | 19.5 / 21.5 |
| B2, 2 producers | 96 / 104 |
| B2, 4 producers | 349 / 366 |
| B2, 8 producers (8 CPUs, so 9 busy threads; 21 % refused) | 564 / 787; max 156 ms |
| B3 control (clock reads), `TIME_CONSTRAINT` | 42 / 84 |
| B3 wait-free ring, `TIME_CONSTRAINT`, 0 of 2000 refused | 584 / 667 |
| B3 mutex ring (baseline) | 30,125 / 59,208 |
| B4 drain, ns a record | 1.4 to 1.8 |
| B5 zone pair, trace ring attached / not attached | 29.5 / 0.6 (means) |
| B5 `yrt_now_ns()` | 13.4 / 13.7 |
| B6 correlation width, `yrt_now_ns` itself and `CLOCK_MONOTONIC_RAW` | 42 ns (one tick), 0.6 to 0.7 us a call |

Every bar in [Against the bars](#against-the-bars) is met on the Mac.
The 8-producer run's maximum is one 156 ms stall: 9 busy threads on 8
cores, as in WSL2. The elevated producer's p99.9 (0.67 us) is under the
10 us bar and 88 times below the mutex ring's.

### The wait on three kinds of thread

`tests/compare/serial_pulse/wait_leeway.c` measures the wait alone: 200
waits of each length per cell, the coarse wait only (no spin), deadlines
on `yrt_now_ns()`'s clock. It ran on three threads: the main thread of a
Cocoa app with an SDL3 3.4.0 window open (the case of ysp/screen.h's
presenter), a new pthread at the defaults, and a pthread that
`yrt_thread_elevate()` put on TIME_CONSTRAINT. Conditions: the M2 Mac
mini, macOS 27.0.1, 2026-11-05, AC power, Apple clang 21 `-O2`, nothing else
running. Two runs: the first, at 14:01, with a build that waited
with `nanosleep()` on every thread (1-minute load 1.30 before, 1.08 after;
a VS Code renderer was at 52 % of a core when the run started); the
second, at 14:18, with the critical timer (2.38 before, from the build
just before it, and 1.64 after). Lateness, median (max), microseconds:

| Thread | Wait | 1 ms | 2 ms | 5 ms | 10 ms |
|---|---|---|---|---|---|
| ordinary | `nanosleep()` loop | 516 (553) | 1016 (1066) | 2517 (2545) | 5018 (5046) |
| ordinary | the same after `THREAD_LATENCY_QOS_POLICY` tier 0 | 266 (289) | 516 (544) | 1268 (1290) | 2022 (2050) |
| ordinary | kevent timer, `NOTE_LEEWAY` with 0 (`kevent64`) | 534 (566) | 1034 (1140) | 2530 (2576) | 5030 (5072) |
| ordinary | kevent timer, `NOTE_CRITICAL` | 33.5 (61) | 34.3 (86) | 38.6 (124) | 42.0 (98) |
| ordinary | `yrt_sleep_until(t, 0)`, `nanosleep()` build | 266 (289) | 516 (541) | 1268 (1309) | 2022 (2044) |
| ordinary | `yrt_sleep_until(t, 0)` | 30.0 (71) | 34.5 (69) | 37.9 (128) | 40.5 (90) |
| ordinary | `yrt_sleep_until()` default spin, `nanosleep()` build | 15.7 (42) | 266 (294) | 1018 (1055) | 1823 (1859) |
| ordinary | `yrt_sleep_until()` default spin | 0.1 (0.3) | 0.1 (0.2) | 0.1 (0.3) | 0.2 (0.2) |
| main, SDL window | `nanosleep()` loop | 265 (288) | 516 (539) | 1270 (1305) | 2023 (2055) |
| main, SDL window | kevent timer, `NOTE_CRITICAL` | 33.8 (62) | 34.4 (67) | 36.6 (60) | 35.8 (69) |
| main, SDL window | `yrt_sleep_until(t, 0)` | 33.9 (63) | 34.5 (61) | 36.0 (100) | 35.9 (66) |
| main, SDL window | `yrt_sleep_until()` default spin | 0.1 (0.2) | 0.1 (20.6) | 0.1 (0.2) | 0.1 (3.2) |
| TIME_CONSTRAINT | `nanosleep()` loop | 14.4 (24) | 14.5 (31) | 15.0 (39) | 15.7 (56) |
| TIME_CONSTRAINT | kevent timer, `NOTE_CRITICAL` | 42.0 (73) | 42.3 (63) | 42.7 (72) | 45.0 (78) |
| TIME_CONSTRAINT | `yrt_sleep_until(t, 0)` | 14.3 (24) | 14.5 (29) | 15.4 (44) | 15.8 (39) |
| TIME_CONSTRAINT | `yrt_sleep_until()` default spin | 0.1 (0.2) | 0.1 (0.2) | 0.1 (0.2) | 0.1 (0.2) |

The rows that name no `yrt_sleep_until()` ran in both runs. The table
gives the first run's; the second agreed within 15 us at the median (the
main thread's critical timer was 20 to 28 us there). The TIME_CONSTRAINT
rows of `yrt_sleep_until()` agree between the two builds. The files are
`tests/compare/serial_pulse/results/2026-11-05-teensy40-macos-rt0101/wait_leeway_*.txt`.

Late outliers: in all the wait runs together, 3 waits of about 5000 on
unprivileged threads were more than 1 ms late: 9.3, 5.8 and 5.9 ms. They
came with the critical timer and with `nanosleep()` alike, and never on
the TIME_CONSTRAINT thread. A later run of 3000 waits of 10 ms on an
ordinary thread with each of the two waits, interleaved in blocks of 100,
had none (the critical timer's worst was 163 us). That points at the
unprivileged thread waiting for a core, not at the timer. Not traced.

A close woke a `no_elevate` worker's timed wait in 0.68 to 0.77 ms during
a 1 s wait (rt_test, the same Mac).

### A background process and a VM

A background process (2026-11-06, the Mac mini, rt_test, 15 waits of 5 ms
at the median, no spin). Under `taskpolicy -b` (the policy of a launchd
job with `ProcessType` `Background`), the TIME_CONSTRAINT thread's
`nanosleep()` was 88 and 94 ms late in two runs (16 us without `-b`), and
the critical timer of the ordinary thread, the fork child and the
`no_elevate` worker stayed at 19 to 25 us. Latency tier 5 (`-l 5`) and
throughput tier 5 (`-t 5`) changed nothing (40 to 47 us, 14 to 16 us).

In a VM (the GitHub macOS runner, 2026-11-06), the critical timer's median
was 73 to 100 us in one run and 2522 us, half the wait, in the next; the
TIME_CONSTRAINT `nanosleep()` 918 and 1964 us.

### FIFO under an rtprio grant

The Linux desktop, a user with an `rtprio 50` grant, recorded in git on
2026-10-12. `examples/screen/flipstats.c --backend glx
--patch --load 20`, 3600 frames each, one run at a time, the frame thread
at the priority the soft RLIMIT_RTPRIO allowed (`ulimit -Sr`), 20 spinning
load threads at SCHED_OTHER:

| Frame thread | Dropped | Prediction p99 / max, us | `yscr_begin()` cost p99 / max, us | Frames whose wake came after the vblank |
|---|---|---|---|---|
| NORMAL (`ulimit -Sr 0`) | 1 | 0.83 / 7.83 | 7.4 / 2159 | 30 of 3600 |
| FIFO 1 | 0 | 0.83 / 1.17 | 6.4 / 81 | 1 of 3600 |
| FIFO 49 | 0 | 0.83 / 0.84 | 5.6 / 67 | 1 of 3600 |
| FIFO 50 | 0 | 0.83 / 0.83 | 7.6 / 85 | 1 of 3600 |

`yscr_open()` after `yrt_thread_elevate()` left Mesa's threads at the
frame thread's FIFO priority ([Inherited policy](#inherited-policy)); these
runs include that.

### The throttling probe

The Windows laptop: Windows 11 25H2, build 26200, the Balanced power plan,
on AC power at 99% charge unless a table says battery. Git records the runs
on 2026-10-05.

The probe is a program in the scratchpad, not in the repository. A console
program owns no window, so the probe creates one: a 240 x 180 window in a
corner of the screen that never takes focus. It is built as a GUI-subsystem
program. The probe tests three window states:

- Visible.
- Minimized.
- Covered by a black, topmost window from a second copy of the probe.

The probe touches no other window. After it sets the state, it waits 12 s.
A 2 s wait was too short: no state change took effect in the first
full matrix. Then it times the following:

- 150 waits of 2 ms and 150 of 1 ms on its main thread, on three paths:
  - `std`: a waitable timer without the high-resolution flag.
  - `tbp`: `timeBeginPeriod(1)` and the same timer.
  - `hires`: `yrt_sleep_until(t, 0)`.
- A deadline worker every 2 ms, with no spin and with the default spin. Each
  job does a 40,000-step computation.
- A pump with 300 messages, at normal and below-normal priority. Each
  message does a 400,000-step computation.

For each sample, the probe records whether the thread ran on an efficiency
core: `GetCurrentProcessorNumberEx()` against the `EfficiencyClass` that
`GetSystemCpuSetInformation()` gives. The opt-outs, each applied before the
measurement:

- `none`: no opt-out.
- `itr`: the process timer opt-out.
- `p0`: the process EcoQoS opt-out.
- `t0`: the thread EcoQoS opt-out on every measured thread.
- `itr_p0` and `itr_t0`: the timer opt-out with one of the EcoQoS
  opt-outs.
- `eco_t1`: EcoQoS forced on, as a positive control.

`SetProcessInformation` and `SetThreadInformation` returned success for
every mask. `GetProcessInformation` read back what was set.

### Throttling: timer resolution

Lateness of 1 ms waits in ms, p50, minimized, three runs:

| Path | No opt-out | Timer opt-out |
|---|---|---|
| `timeBeginPeriod(1)` | 14.0, 14.1, 14.0 | 0.56, 0.65, 0.54 |
| High-resolution timer (ysp_rt) | 0.51, 0.44, 0.41 | 0.41 (1 run) |
| Timer without the flag, no `timeBeginPeriod` | 14.1 | 14.2 |

Visible, `timeBeginPeriod(1)` gave 0.5 to 0.7 ms with or without the
opt-out. Worker p50 was 0.27 to 0.45 ms in every state and configuration,
and 0 to 1 us with the default spin.

On battery (Balanced plan, no power-mode overlay, 98% charge), one run
each:

| Path | Visible | Minimized, no opt-out | Minimized, timer opt-out |
|---|---|---|---|
| `timeBeginPeriod(1)` | 0.57 | 14.1 | 0.74 |
| High-resolution timer (ysp_rt) | 0.51 | 0.62 (p99 3.4) | |

The pattern is the same as on AC. The high-resolution timer's p99 while
minimized was 3.4 ms on battery, against 0.8 to 2.2 ms on AC.

### Throttling: EcoQoS

Minimized, 99 to 100% of the samples on every thread ran on E-cores with no
opt-out. A single run per configuration gave a noisy result, so we used a
paired test. One thread does the 400,000-step computation 20 times with the
EcoQoS state at default, 20 times opted out per thread, and 20 times opted
out per process. It repeats this cycle 30 times, so drift on the machine
affects all three states equally. Computation time in ms, p50 / p99, with
the E-core share:

| State, run | Default | Thread opt-out | Process opt-out |
|---|---|---|---|
| Visible, 1 | 1.45 / 3.07, 40% E | 1.34 / 2.37, 4% E | 1.27 / 2.78, 6% E |
| Visible, 2 | 1.46 / 4.53, 43% E | 1.36 / 2.74, 7% E | 1.32 / 3.87, 6% E |
| Minimized, 1 | 1.60 / 3.30, 100% E | 1.22 / 2.67, 6% E | 1.21 / 2.48, 4% E |
| Minimized, 2 | 1.42 / 2.41, 99% E | 1.12 / 1.99, 1% E | 1.15 / 2.27, 2% E |

On battery, minimized, one run of 30 cycles: 2.22 / 2.58 ms at 100% E
by default, and 1.22 / 2.40 ms at 1% E with the thread opt-out.

Opted out, the same computation is 21 to 24% faster minimized and 7 to 12%
faster visible, and the p99 is lower. On battery the gain was 45%. The
thread and the process opt-out give the same result. Wake lateness did not change in any configuration.
Forcing EcoQoS on, the positive control, put 100% of samples on E-cores and
made the worker's job 2 to 4 times as slow as the default.

### The P-core probe

The probe from the throttling section was used again, on the same i7-1360P
with Windows 11 build 26200 on AC power. Its CPU sets show the 8 P-core
logical processors (cores 0, 2, 4 and 6, two threads each) as
EfficiencyClass 1 and the 8 E-cores as class 0.

A second, console process ran 8 spinning threads at normal priority with
no affinity, so that the P-cores were busy. The probe ran three threads:

- A frame thread, elevated with `yrt_thread_elevate()`: a 2 ms wait with
  no spin, then a 100,000-step computation.
- A deadline worker every 2 ms, with no spin, doing a 40,000-step
  computation.
- A pump at normal priority, one message every 5 ms, with a 400,000-step
  computation.

Each thread switched its setting every 200 ms, all at the same moment, for
30 s. So the three settings shared the same load and the same machine
state. The settings:

- **(a)** The EcoQoS opt-out alone.
- **(b)** (a) plus the thread's selected CPU sets set to every P-core.
- **(c)** (b), but the P-cores split by physical core: the frame thread
  got cores 0 and 2, the worker cores 4 and 6, so the two elevated
  threads never share a core. The pump got all P-cores, as in (b).

Each state ran twice with the load, visible and minimized, and once
without the load.

### P-cores with the load

Wake lateness and computation time, in us:

| Run | Thread | Setting | Late p50 / p99 / max | Work p50 / p99 | E-core |
|---|---|---|---|---|---|
| Visible 1 | frame | (a) | 361 / 1123 / 117,967 | 626 / 735 | 83% |
| | | (b) | 346 / 1029 / 3755 | 556 / 790 | 0% |
| | | (c) | 351 / 1052 / 24,569 | 556 / 843 | 0% |
| | worker | (a) | 346 / 1019 / 119,956 | 241 / 313 | 83% |
| | | (b) | 345 / 1111 / 121,117 | 220 / 318 | 0% |
| | | (c) | 336 / 1128 / 6335 | 219 / 276 | 0% |
| | pump | (a) | 47 / 18,812 / 87,868 | 2440 / 3642 | 73% |
| | | (b) | 48 / 5116 / 60,280 | 2255 / 3971 | 0% |
| Visible 2 | frame | (a) | 356 / 1091 / 3294 | 602 / 725 | 82% |
| | | (b) | 344 / 932 / 8208 | 543 / 729 | 0% |
| | | (c) | 347 / 983 / 96,090 | 545 / 775 | 0% |
| | worker | (a) | 344 / 1003 / 16,678 | 241 / 312 | 82% |
| | | (b) | 332 / 928 / 2324 | 218 / 311 | 0% |
| | | (c) | 331 / 833 / 3314 | 218 / 271 | 0% |
| | pump | (a) | 46 / 209 / 5264 | 2428 / 3451 | 67% |
| | | (b) | 41 / 179 / 7742 | 2099 / 2837 | 0% |
| Minimized 1 | frame | (a) | 308 / 583 / 1156 | 286 / 628 | 81% |
| | | (b) | 289 / 567 / 1202 | 216 / 575 | 0% |
| | | (c) | 290 / 556 / 995 | 215 / 576 | 0% |
| | worker | (a) | 290 / 580 / 1050 | 115 / 241 | 90% |
| | | (b) | 270 / 557 / 772 | 86 / 226 | 0% |
| | | (c) | 272 / 551 / 823 | 86 / 223 | 0% |
| | pump | (a) | 24 / 98 / 6816 | 1094 / 2449 | 61% |
| | | (b) | 18 / 177 / 4526 | 875 / 2271 | 0% |
| Minimized 2 | frame | (a) | 286 / 742 / 9333 | 286 / 700 | 55% |
| | | (b) | 294 / 669 / 9304 | 231 / 662 | 0% |
| | | (c) | 297 / 754 / 62,213 | 231 / 692 | 0% |
| | worker | (a) | 327 / 750 / 82,826 | 115 / 294 | 77% |
| | | (b) | 309 / 727 / 16,194 | 92 / 272 | 0% |
| | | (c) | 311 / 696 / 66,268 | 93 / 253 | 0% |
| | pump | (a) | 24 / 141 / 9154 | 1030 / 2770 | 41% |
| | | (b) | 19 / 14,529 / 59,868 | 925 / 6674 | 0% |

The pump rows for (c) are the same setting as (b) and measured the same
(14,401 us p99 in minimized run 2), so they are left out.

Without the load, every thread already ran on P-cores 92 to 100% of the
time with (a). Steering changed the computation by 2 to 12% and the
lateness by no consistent amount.

### P-cores on battery

One run per state of 15 s, not 30, for the elevated threads only. The
load and the method are the same as above. Late p50 / p99 and work p50, in
us:

| State | Thread | (a) | (b) |
|---|---|---|---|
| Visible | frame | 281 / 587; 354; 65% E | 263 / 563; 232; 0% E |
| | worker | 300 / 587; 142; 59% E | 283 / 550; 93; 0% E |
| Minimized | frame | 308 / 573; 354; 71% E | 288 / 592; 232; 0% E |
| | worker | 290 / 565; 142; 74% E | 263 / 560; 93; 0% E |

On battery, steering made the computation 35% faster, against 9 to 25% on
AC. The wake p99 was lower in 3 of 4 pairs, and 3% higher in the fourth.

### Bindings: the cost of now() and the lateness of a wait

2026-10-25, the Windows 11 test laptop (i7-1360P, 16 logical CPUs, build
26200, AC power), under the shared timing guard (no build or test process,
CPU load at most 20 %). Two rounds, each one C, Python, MATLAB and Octave
in turn. Every thread at normal priority, not pinned, nothing elevated:
`describe()` gave `policy=NONE ... timer_throttle=on ecoqos=on cores=any`.
C is MSVC 19.44 `/O2`; the Python extension is MSVC 19.44 for CPython
3.14.3; MATLAB R2023a's MEX is MSVC 2022; Octave 10.1.0's is MinGW gcc.

`now()` per call, the minimum over 7 runs (1e6 calls in Python, 2e5 in
MATLAB and Octave), rounds 1 and 2:

| Call | ns |
|---|---|
| `ysp.rt.now()` | 35.7, 36.7 |
| `ysp.rt.now_ns()` | 40.7, 38.3 |
| `time.perf_counter()` (reference) | 36.9, 37.4 |
| `ysp.serial.now()` (reference) | 37.4, 38.1 |
| `ysp_rt('now')`, MATLAB | 382, 404 |
| `ysp_serial('now')`, MATLAB | 493, 481 |
| `GetSecs`, MATLAB (reference) | 5789, 4737 |
| `ysp_rt('now')`, Octave | 2972, 2854 |
| `ysp_serial('now')`, Octave | 2880, 2571 |

In C, `yrt_now_ns()` is about 25 ns ([Virtual clock: cost on the real
clock](#virtual-clock-cost-on-the-real-clock)). A Python `now()` costs what
`time.perf_counter()` costs.

Lateness of 3000 waits, each to `now() + 1 ms + 4 ms * frac(i * 0.618...)`,
the same schedule in every language (scratch benches, not kept). "Returned"
is the value the wait returns, read in C at the wake. "Observed" is `now()`
read by the host code after the call returns, minus the deadline: what the
experiment's next line sees. Median / p99 / max, us, rounds 1 and 2:

| Language | Spin | Returned | Observed |
|---|---|---|---|
| C | 1.2 ms (default) | 0.1 / 13.0 / 889; 0.1 / 17.5 / 341 | 0.5 / 17.1 / 890; 0.5 / 18.8 / 342 |
| Python | 1.2 ms | 0.1 / 39.3 / 4362; 0.1 / 13.1 / 1374 | 8.0 / 80.0 / 4375; 7.8 / 32.1 / 1383 |
| MATLAB | 1.2 ms | 0.1 / 41.7 / 5573; 0.1 / 12.7 / 1743 | 39.5 / 156 / 5718; 36.9 / 118 / 1795 |
| Octave | 1.2 ms | 0.1 / 38.5 / 2259; 0.1 / 38.4 / 2176 | 65.2 / 195 / 2351; 65.9 / 219 / 2777 |
| C | 0 | 398 / 831 / 1372; 399 / 843 / 3901 | 398 / 832 / 1374; 399 / 843 / 3901 |
| Python | 0 | 383 / 845 / 2316; 424 / 857 / 3514 | 397 / 856 / 2329; 436 / 867 / 3527 |
| MATLAB | 0 | 406 / 858 / 2145; 405 / 881 / 1242 | 452 / 932 / 2781; 455 / 929 / 1361 |
| Octave | 0 | 402 / 803 / 1413; 397 / 836 / 3502 | 479 / 884 / 1483; 484 / 938 / 3594 |

What the numbers say:

- The binding does not change the header's wait. The returned lateness
  has the same median in every language (0.1 us with the default spin,
  about 400 us without). The p99 with the spin was 13 to 18 us in C and
  13 to 42 us in the bindings; it was near 40 us in one Python round, one
  MATLAB round and both Octave rounds. The maxima are single preemptions of
  a normal-priority thread, in C too.
- The host's own return comes on top: about 8 us at the median in Python
  (the GIL taken back, the float made, the next call), 37 to 40 us in
  MATLAB and 65 us in Octave. That is the observed column, and it is the
  number the next line of a script sees. A wait that must be tighter than
  that belongs in C: the transports' pulses, ysp/screen.h's flips.
- Without a spin, the OS timer woke 0.4 ms late at the median and 0.8 to
  0.9 ms at p99, in C as in the bindings. `time.sleep()` and `WaitSecs`
  were not measured here.

Not measured: WSL2 or any Linux host, battery power, an elevated or loaded
machine, Python 3.8 to 3.13.
