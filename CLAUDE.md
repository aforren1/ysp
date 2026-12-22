# ysp: notes for Claude sessions

Single-header, public-domain C libraries for psychophysics rigs.
`include/ysp/<name>.h` (prefix `y<x>_`, see the Prefix column in
README.md), `pack/` (text layout and the pack tool, not single headers),
`examples/<lib>/`, `tests/` (`adapt/` unit tests, `compile/` C and C++
checks, `fuzz/`, `mutate/` mutation lists, `loopback/` hardware loopbacks),
`docs/<name>.md` (one manual per header, with design notes and
measurements), `firmware/` (Teensy and RP2040 sketches).

Plans: `docs/rig_spec.md` (display, audio, video, pack, player,
designer; section 11 is the order of work, 13 the open questions),
`docs/devices_spec.md` (devices, roles, the rig profile) and
`docs/signal_spec.md` (continuous input to stimuli): drafts, partly
built; each spec's Status paragraph says which steps are. Design notes
in a header's doc win where they disagree with the spec. Read the relevant sections before proposing
anything; some options were measured and reversed, and the specs say why.

## Rules

- No commits, pushes, stashes, resets or other git state changes unless
  the user says so. Read-only git is fine.
  Standing exception (2026-10-10): agents may create git worktrees and
  local branches and commit to those branches. Never commit to, merge
  into or rebase `main`, and never push, without the user's say-so.
- Be terse and critical. US English. No em dashes, no emojis.
- Docs follow ASD-STE100 and the Google developer style guide, with
  Diataxis structure. Code comments say why, not how.
- Don't guess, measure. State numbers with the machine and conditions.
  Delete options that measure no better.
- Minimize allocations in hot loops; be cache-aware. A trial's frame
  work fits in one 16 ms frame, or the knob is named.
- Durations in experiment definitions, scripts and data files are
  seconds. C APIs use int64 ns.
- No Rust dependencies. Headers in `include/ysp` stay dependency-free
  (C99 floor, compile as C++).
- Prefer `uv` for Python (`uv run --no-project python ...`) and `gh`
  for GitHub. Write LF line endings (Python: binary mode or
  `newline='\n'`; CRLF breaks the mutation lists' anchors).
- A platform's timing tier comes from a photodiode or line-in run on
  that platform, never from CI or from a vendor's claim.

## Changing a header

Bump the version in the header's first line and its `*_VERSION` macros
when the API, the behavior or a struct layout changes. A change to
comments or docs only does not bump. A change to a struct's layout or to
a function a bindings/share table carries bumps at least the minor
version (consumers accept another patch). Add one entry to `CHANGELOG.md`:
the date, the header and version, and what changed for a caller in one
to five lines; mark a breaking change. Put the cause, the tests, the
mutants and the run log in the commit message, not in the tree.

The header's top comment is its manual, and `docs/<name>.md` explains
its design (docs/conventions.md, "Documentation"). Both describe the
header as it is now:

- No versions, dates, commit ids, review rounds or "before", "until",
  "now" or "no longer" text. Exception: a dependency floor ("SDL 3.4.18
  or later").
- No section per version: change the section for the topic.
- A decision that a measurement made or reversed gets a row in
  `docs/<name>.md`, "Decisions": the option, the number with machine and
  conditions, the decision. Do not delete these rows.
- New numbers replace old ones in "Measurements"; do not append.
- No test lists, mutant counts or run logs in the docs. A surviving
  mutant's reason goes in its `why`.
- A rule more than one header follows goes once in docs/conventions.md.

Update the README Headers row (version, status word). Change
`docs/status.md` only when a platform, a timing tier or a dependency
changes. Update the tests, the compile checks and the mutation list
(`uv run tests/mutate/mutate.py tests/mutate/<name>.toml --check`, then
run the mutants you add). Parsers of untrusted input get a fuzz target.
Most Python bindings report their header's version as `__version__`, so
a header bump also bumps the binding's `pyproject.toml` version (no
history in its comment; `test_version_matches_pyproject`); run that
binding's tests and regenerate its stub with `tools/gen_stubs.py` (CI
runs `--check`). A binding-only change goes in CHANGELOG.md under the
binding's name. CI is `.github/workflows/ci.yml`.

## Building

`CMakePresets.json`: `msvc`, `msvc-full` (SDL3 and ANGLE), `mingw`,
`linux`, `clang`, `sanitizers`, `nothreads-cxx`. Third-party sources are
fetched and hash-checked, not committed:
`uv run --no-project python tools/vendor_layout.py --write` (Skribidi,
HarfBuzz and others, for `YSP_BUILD_LAYOUT`) and `tools/vendor_pack.py`
(lodepng, for `YSP_BUILD_PACK`).

Timing measurements run one at a time on a quiet machine: a second
measuring job's load once showed up as a false regression. On the
Windows development machine a shared guard script serializes them; on
other machines, run nothing else while measuring.

## Linux X11 work

`ysp/screen.h` v0.17.0 has the GLX backend (`YSCR_BACKEND_GLX_OML`;
design and numbers in `docs/screen.md`, "Linux X11: GLX_OML"; its basis
in `docs/screen_x11_probe.md` section 5). Wayland is a stub. On a new
rig, run the probe first (`sh tests/probe/screen_x11/run.sh` from the
repo root, in the X session) and add its column to section 5; do not
assume what the driver does. Use SDL 3.4.18 or later on X11 (3.4.0 can
end the process on an X error). `test_screen_glx` checks the backend on
a display (not in ctest); the `glx-` mutants need `YSP_SDL3` set to an
SDL3 prefix. The display test changes the CRTC's mode and ramp on X
screen 0 and puts them back; if a run dies, `xrandr --output <out> --mode
1920x1080 --rate 60 --gamma 1:1:1` restores them. Key times, and
`desc.raw_mice` on Linux, come from evdev nodes the user can read
(`tools/linux/70-ysp-input.rules`); `test_screen_glx` part 11 needs that
rule and the `uinput` module, else it skips. No socat on the Linux
desktop: `tests/loopback/pty_pair.py` gives the pty pair. GCC 12's
ThreadSanitizer needs `setarch -R` on this kernel, and so does its
AddressSanitizer (16 of 40 `trial_posner` runs hung without it). Build
the sanitizers tree under `setarch -R` too: its build runs ASan binaries
(`trial_images_assets`), and one build without it looped and wrote a
31.7 GB build log. `ysp/audio.h` reads
PulseAudio's stream timing info as its position (docs/audio.md); the
`pulse-` mutants and `test_audio_pulse` need a running PulseAudio and
`YSP_MINIAUDIO` set to the folder holding miniaudio.h; the `alsa-` ones
and `test_audio_alsa` need `hw:0,0`. AUTO on Linux is ALSA exclusive
and suspends PulseAudio while open; if a run dies, `pactl suspend-sink
0` brings the desktop's sound back. Open: separate X screens in
one process (SDL 3 drives one; `desc.x_display` picks it per process).

## Linux real-time priority

ysp threads elevate to SCHED_FIFO under an `rtprio` grant (docs/rt.md,
"Linux real-time priority"). A thread made by an elevated thread inherits
SCHED_FIFO; on the Linux rig's PDS kernel (no RT throttling) inherited
spin threads froze the machine. Start busy threads before elevating, or
with explicit SCHED_OTHER attributes.
