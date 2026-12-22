# Conventions

This page is explanation and reference: the rules that every header
follows.

- **Dependencies.** `ysp/rt.h` is the one header the others use. It holds
  the clock, the deadline waits, the thread elevation, the deadline worker
  and the pump. [Files to copy](status.md#files-to-copy) lists what each header
  includes. The adaptive-method headers (`ysp/stair.h`,
  `ysp/quest.h`, `ysp/aep.h`), `ysp/trials.h`, `ysp/table.h`, `ysp/timeline.h`, `ysp/color.h` and `ysp/outline.h` are pure computation and
  include nothing but the C standard library. The exceptions are the opt-in
  async layer of `ysp/quest.h` and `ysp/aep.h` (`YQST_ASYNC`, `YAEP_ASYNC`),
  which includes `ysp/rt.h` for the pump, and `ysp/trials.h`, which requires
  `ysp/table.h` (v0.2) and compiles its implementation with its own. The rig headers build on each
  other: `ysp/screen.h` on `ysp/rt.h`, `ysp/gfx.h` on `ysp/screen.h` and
  `ysp/color.h`, `ysp/video.h` on `ysp/gfx.h` and `ysp/timeline.h`, and
  `ysp/audio.h` on `ysp/rt.h`. The device headers build on each other
  too (`ysp/box.h` on `ysp/input.h`, `ysp/device.h` on `ysp/serial.h` and
  `ysp/box.h`, `ysp/rigfile.h` on `ysp/device.h` and `ysp/json.h`), and
  `ysp/screen.h`, `ysp/net.h` and `ysp/response.h` include `ysp/input.h`.
  `ysp/dataset.h` builds on `ysp/trials.h` and `ysp/json.h`, and makes
  folders and renames files through the OS.
  A header can have helpers for another header without including it: they
  appear when that header was included first. `ysp/response.h` has them
  for `ysp/screen.h`, `ysp/audio.h`, `ysp/timeline.h` and `ysp/trials.h`;
  `ysp/dataset.h` for `ysp/screen.h`, `ysp/input.h`, `ysp/timeline.h` and
  `ysp/rt.h`;
  `ysp/gfx.h` has its text for `ysp/outline.h`; `ysp/device.h` has its
  parallel-port route for `ysp/parallel.h`. Each header says which.
  Two mechanics
  follow from this. First, the transport's implementation block also
  compiles the implementation of `ysp/rt.h`, unless the same translation unit
  already defined `YSP_RT_IMPLEMENTATION` and included `ysp/rt.h` before it.
  Either order gives exactly one copy of the implementation. Second,
  `Y<X>_NO_THREADS` also sets `YRT_NO_THREADS`. If you include `ysp/rt.h`
  first, it reads its own macro before the transport can set it, so define
  both macros or neither.
- **Names.** `ysp/<name>.h` uses a short, unique function prefix `y<x>_`
  and macro prefix `Y<X>_`, listed in the Prefix column of the [README](../README.md#headers) table. Keep a
  prefix short while it stays unique. The
  implementation macro is `YSP_<NAME>_IMPLEMENTATION`. Private symbols use a
  double underscore (`ypar__set_error`).
- **Handles.** The caller allocates the handle struct and zeroes it. Large
  handles (a timeline, a trial list, a device) belong in static storage. A
  zero field in a desc means "default"; some headers have a required field
  (`yser_desc.device`), and the header says so. Zero a struct with
  `= { 0 }` in C and `= {}` in C++, then set fields:
  `yser_desc d = { 0 }; d.device = "COM3";`. In C, `{ 0 }` zeroes every
  struct, also one whose first member is an enum, and gcc does not warn
  about the fields it leaves out. In C++, `{ 0 }` does not compile when the
  first member is an enum (`ypar_desc`, `ygfx_gabor_desc`), and g++
  `-Wextra` warns about the missing fields; `{}` has neither problem. The
  USAGE blocks are C, so they use `{ 0 }`, and they build as C99 without
  designated initializers, which C++17 does not have. A compile check that
  builds one source as C and as C++ writes both forms under
  `#ifdef __cplusplus`. In C and C++20, designated initializers also zero
  every field they do not name.
- **Lifecycle verbs.** One set of verbs, with one meaning each:

  | Verb | Meaning | Returns |
  |---|---|---|
  | `y<x>_open(h, desc)` | Fills a handle from a desc: acquires memory, a thread, a device or a window, or checks the desc and keeps the result. A variant adds a word (`ygfx_open_start()`, `yqst_open_saved()`, `ytb_open_csv()`). A handle that belongs to another handle takes the owner first (`yau_wav_open(&au, &wav, &d)`). | `bool`, true on success |
  | `y<x>_close(h)` | Releases what open acquired. Safe on a zeroed handle, after a failed open, and a second time. Every open has a close, also when the close has nothing to release. | `void` |
  | `start`, `stop` | Begin and end an activity on an open handle (`yrdk_start()` starts a field's motion, `ytl_stop()` stops a timeline base). They never acquire the handle. | `int` |
  | `init` | Fills a plain struct from arguments, without a desc: a value, a decoder's state, an arena on the caller's memory (`ybox_init()`, `yrig_init()`, `yjs_arena_init()`). No close. A struct that grows into heap memory after init has a `_free` (`yjs_arena_free()`, `yol_path_free()`). | `void`, or `int` when it checks its arguments |
  | `load`, `save`, `view` | Read or write a plain struct as bytes or a file (`yrig_load()`, `ycol_cal_load()`). A view keeps pointers into the caller's bytes (`ypak_cset_view()`, `yol_font_view()`). | `int` |

  An object inside an open handle (a texture, a buffer, a sound) is an id.
  The call that makes one has the object's name, and `_free` releases it.
- **Return values.** `open` returns `bool`. A predicate returns `bool`
  (`y<x>_is_open()`, `ytr_done()`, `yscr_poll()` when an event arrived).
  Every other call that can fail returns `int`: 0 or more is success (a
  count, an id, a sequence number, or 0), and a negative value is a
  `Y<X>_ERR_*` code that `y<x>_strerror(code)` names. Test `rc < 0`; do not
  test `!rc`, because 0 is success. A call that cannot fail returns `void`
  or its value.
- **Errors.** The handle holds the message, and `y<x>_error(h)` reads it.
  `open` clears it on entry. Every other call on the handle that fails
  writes it before it returns, in the frame loop too, so the message
  belongs to the last failure. Three exceptions, each stated in its header:
  - A call that the header lets a second thread make on the same handle
    (`yrt_worker_submit()`, `yser_write()`, `ydev_out_pulse()`) returns the
    code and does not write the message, because the write would race.
    `y<x>_strerror(code)` names the code.
  - A call without a handle (`init`, `load`, `view`, a parser of the
    caller's bytes) writes its message into a caller buffer (`char* err,
    size_t cap`). The buffer may be NULL.
  - `ysp/pack.h`: lookups and reads may run on several threads at once. A
    failure writes the pack's message only if it gets an atomic claim; a
    failure that finds the claim taken returns its code and leaves the
    message alone, so two failures never mix. The message is therefore the
    last failure of some thread, not always the newest, and
    `pk.error_code` carries that failure's code.
- **Units.** Every time in a C API is an `int64_t` count of nanoseconds on
  the `yrt_now_ns()` clock, unless the name says another clock (`_ticks`
  for a device's own counter, `lsl_` for an LSL stamp). A field or a
  parameter whose name does not already say its unit ends in `_ns`. Write a
  literal with `YRT_S()`, `YRT_MS()` or `YRT_US()` (`.duration_ns =
  YRT_MS(500)`); `YRT_TO_S()` gives seconds back for a person to read.
  `ysp/rt.h` defines these macros, and a header that does not include it
  defines the same ones under the same guard. A bare `0.5` where
  nanoseconds go converts to 0: MSVC warns at its default level (C4244 at
  /W3), clang warns about a literal by default (`-Wliteral-conversion`;
  measured with clang 11), and gcc warns with `-Wfloat-conversion`, which
  the CMake build and CI turn on. Seconds stay in files, experiment
  definitions, scripts, data and the Python, MATLAB and Octave bindings.
  A binding never takes or returns milliseconds or microseconds: every
  time in its public API is a `double` in seconds, the clock read included
  (`ysp.serial.now()`, `ysp_parallel('now')`), and a name does not carry
  the unit. The binding converts at the C call, rounded to the nearest
  nanosecond, and refuses a negative or NaN time before the call. "Wait
  forever" is `math.inf` in Python and `Inf` in MATLAB and Octave, never a
  magic number; 0 polls where the C call can poll. Where a result must
  replay exactly, the binding gives the integer ns beside the seconds: a
  `ysp.trials` jitter's `ns` beside `s`, and `ysp.rdk`'s `Step.ns` beside
  `Step.t`.
  Text for a person (describe lines, CSV columns) keeps its units.
  A data-file column that holds a time in seconds ends in `_s` (`rt_s`,
  `onset_residual_s`, a jitter `iti_s`); a column in another unit ends
  in that unit (`onset_ns`, `diff_us`). jsPsych writes `rt` in
  milliseconds and PsychoPy in seconds, so a bare `rt` read with the
  wrong habit is off by 1000 with nothing to flag it (the user's
  decision, 2026-10-20). Experiment definitions have the same rule for
  duration keys ([experiment_format.md](experiment_format.md), D4).
  `ysp/trials.h`'s data writer refuses a time column or a jitter without
  the suffix; a hand-written CSV follows the rule by review.
  Exceptions, each stated in its header:
  - `yin_event.unc_us` (`ysp/input.h`) stays a `uint16_t` in
    microseconds: the 48-byte event has no room for an `int64_t`.
  - `yrdk_out.age_s` (`ysp/rdk.h`) is a per-dot `float` in seconds, an
    attribute a GPU reads.
  - LSL values in `ysp/net.h` keep liblsl's units: the `lsl_` stamps
    (`double` seconds on liblsl's clock) and `desc.lsl_max_buflen`
    (liblsl's `max_buflen`). liblsl's time correction is `int64_t` ns
    (`ynet_stats.lsl_offset_ns`, `lsl_rtt_ns`, v0.3.0), rounded at the
    liblsl call.
  - Calendar dates (`ycol_cal.date`) are Unix seconds.
- **Threads.** Headers that spawn a worker thread honor `Y<X>_NO_THREADS`
  to drop it, and link `-pthread` on POSIX otherwise. `ysp/device.h` and
  `ysp/net.h` have no such macro: their manual mode (`ydev_poll()`,
  `ynet_inlet_poll()`) is the form without a thread.
- **Platforms.** A header `#error`s on platforms it does not support, so an
  unsupported build fails at compile time, not at run time.
- **Documentation.** sokol-style. The header's top comment holds the manual
  in labeled sections: a short overview, USAGE (the smallest complete
  program first), sections by task, LIMITS, BUILDING, LICENSE. Every
  declaration carries its reference comment. `docs/<name>.md` holds the
  design: why the header looks the way it does, in topic order, with a
  "Decisions" table (options measured and kept or reversed, with their
  numbers) and current "Measurements" (machine, conditions, date). Neither
  holds history: no versions, dates, changelogs or fix stories, except a
  dependency floor ("or later"). History goes in
  [CHANGELOG.md](../CHANGELOG.md) and the commit messages. Code comments
  say why, not how, and do not name versions.
- **Parameter tables.** A header whose desc a definition or a designer
  sets exports a table of its fields (`y<x>_params()`; rig_spec.md,
  principle 8). The player's loader checks a definition's keys and values
  against it, and the designer builds its panels from it. Every row has
  one shape, read by field name:

  | Field | Meaning |
  |---|---|
  | `name` | The field, dotted for a nested one (`patch.corner`), with an index for an array element (`white[0]`) |
  | `type` | `bool`, `u8` to `u64`, `i8` to `i64`, `f32`, `f64`, `str` or `enum`, or one of them with `[]` for an array |
  | `min`, `max` | The inclusive range |
  | `def` | The value that a zero field means, with every other field at its default (`key_dedup_ns` 5e7: a zero filters 50 ms) |
  | `unit`, `doc` | The unit (`""` for none) and one line of text |
  | `values` | For `enum` and `enum[]`: "name=value" pairs joined by `,`, in value order (`"auto=0,strict=1,warn=2,off=3"`). NULL for every other type |

  A name in `values` is the C constant's suffix in lower case
  (`YSCR_BACKEND_DXGI_FLIP` is `dxgi_flip`), starts with a letter (so a
  loader can tell a name from a number: ysp/gfx.h's `out_8`), and occurs
  once; the values increase, `def` is one of them, and each is inside
  `min` and `max`. `values` lists every value of the C enum, also a value
  that `open()` refuses on this platform or in this version (a stub
  backend, a Bits# output): min and max cannot show the holes, and the
  doc says what opens. Some tables have more fields (`offset`, `kinds`);
  `values` is then after them, which a reader by field name does not see.
  Each header's test checks its rows against its desc fields and its C
  enums (a `switch` without `default`, so `-Wall -Werror` stops the build
  when an enum gains a value), and `tests/adapt/param_tables_test.c`
  checks every table against this rule.
- **Timing.** Anything that claims a latency number measures it. Each header
  says how.
