# ysp

Single-header, public-domain C libraries for psychophysics and
neuroscience rigs, in the style of [stb](https://github.com/nothings/stb)
and [sokol](https://github.com/floooh/sokol). Each header compiles as C99,
C11 or C++17, and its top comment is its manual.

## Headers

| Header | Prefix | Purpose | Version | Status |
|---|---|---|---|---|
| [rt](docs/rt.md) | `yrt_` | Clock, deadline waits, worker, pump, event ring, clock fit, virtual clock | 0.12.1 | 3 machines |
| [parallel](docs/parallel.md) | `ypar_` | Parallel port trigger output and line input | 0.6.1 | no device |
| [serial](docs/serial.md) | `yser_` | Serial port byte I/O for trigger and response boxes | 0.7.2 | 3 machines |
| [trials](docs/trials.md) | `ytr_` | Trial orders, blocks, adaptive tracks, jitter, variables per trial, walks, replay, a CSV row per trial | 0.8.1 | tested |
| [dataset](docs/dataset.md) | `yds_` | A session's data set: session.json, trial, frame, event, clock and stream tables, a zip for the web | 0.4.0 | tested |
| [table](docs/table.md) | `ytb_` | Typed tables and a bounded CSV parser | 0.3.1 | tested |
| [pack](docs/pack.md) | `ypak_` | Read and verify ysp packs (store-only zip); pack formats 1 and 2 (color glyphs) | 0.5.0 | tested |
| [json](docs/json.md) | `yjs_` | Strict JSON reader and canonical writer | 0.2.1 | tested |
| [experiment](docs/experiment.md) | `yexp_` | Reads an experiment definition (format versions 1 and 2) into a checked, fully defaulted form; canonical bytes and experiment ID, which the pack tool stores | 0.10.0 | tested |
| [stair](docs/adapt.md) | `yst_` | Adaptive staircases | 0.3.0 | tested |
| [quest](docs/adapt.md) | `yqst_` | QUEST+, QUEST, Psi and Psi-marginal on a grid | 0.7.0 | tested |
| [aep](docs/adapt.md) | `yaep_` | Gaussian-process adaptive estimation (AEPsych features) | 0.17.0 | tested |
| [timeline](docs/timeline.md) | `ytl_` | Events, tracks and keyframes on the clock | 0.9.2 | tested |
| [input](docs/input.md) | `yin_` | The input event that every device shares | 0.7.0 | 3 machines |
| [response](docs/response.md) | `yrsp_` | Trial responses and RT from any input device | 0.9.0 | 1 machine |
| [sig](docs/sig.md) | `ysig_` | Signal path: continuous input to stimulus channels, detectors and records through a fixed graph | 0.8.2 | tested |
| [box](docs/box.md) | `ybox_` | Response and trigger box protocols, bytes to events | 0.3.1 | no device |
| [device](docs/device.md) | `ydev_` | Boxes and boards on the rig clock, with outputs and response rules | 0.9.3 | 3 machines |
| [rigfile](docs/device.md#how-to-keep-a-rigs-devices-and-latencies-in-its-rig-profile) | `yrig_` | Rig profile: devices per role (boxes, LSL streams, eye trackers, the mouse emulation, webcams, VPixx devices), loopback results, viewing geometry, signal adapters (raw mice, gaze from an eye tracker), the sound device and display | 0.13.0 | no device |
| [net](docs/net.md) | `ynet_` | Lab Streaming Layer markers and streams | 0.4.3 | no device |
| [eye](docs/eye.md) | `yeye_` | Eye trackers on the rig clock: EyeLink, Pupil Labs Neon, Pupil Labs Core, a webcam (saccade.js's models on ONNX Runtime), and a mouse emulation for work without a tracker | 0.12.3 | no device |
| [dpx](docs/dpx.md) | `ydpx_` | VPixx devices: the device clock, DIN events, DOUT pulses, Pixel Mode, the PROPixx sequencer and its sub-frames, with libdpx loaded at run time | 0.2.1 | no device |
| [color](docs/color.md) | `ycol_` | Display calibration and color space conversions | 0.4.1 | tested |
| [rdk](docs/rdk.md) | `yrdk_` | Random dot kinematograms, reproducible bit for bit | 0.3.1 | tested |
| [outline](docs/outline.md) | `yol_` | Paths, font glyphs and SVG into curve sets | 0.5.1 | tested |
| [screen](docs/screen.md) | `yscr_` | Stimulus window, flip at a time, flip records, a display by name and bounds; Linux X11, macOS and web backends | 0.24.2 | 3 machines |
| [audio](docs/audio.md) | `yau_` | Sound at a time and its capture on the rig clock, the device by its id; Linux ALSA exclusive, output and input; CoreAudio on macOS; Web Audio in a browser | 0.10.3 | 3 machines |
| [gfx](docs/gfx.md) | `ygfx_` | GL ES 3.0 stimuli: shapes, gratings, gabors, text, color emoji, frame capture, PROPixx sub-frames | 0.23.2 | 3 machines |
| [video](docs/video.md) | `yvid_` | Movies as stimuli, frame by predicted onset; Linux MP4 through FFmpeg, opt-in | 0.8.0 | 3 machines |

Each header is `include/ysp/<name>.h`; macros use the uppercase prefix
(`YRT_`). Status: **tested** is pure computation, checked by tests;
**1 machine** ran on one Windows 11 laptop only; **2 machines** also ran
on one Linux desktop or on one Mac; **3 machines** ran on all three
(docs/status.md); **no device** never ran
on the hardware it drives.
[docs/status.md](docs/status.md) has the platforms, the dependencies and
the hardware for each header; `docs/<name>.md` has its measurements.

Platforms: Windows 11 (Windows 10 where it costs little), Linux,
macOS 14 (Sonoma) and later, and browsers through Emscripten. macOS 14
is the floor: the `macos` CMake presets and the Python wheels target
14.0, and ysp/screen.h refuses to open on an older macOS
([rig_spec.md, section 9](docs/rig_spec.md#9-platform-matrix)).

## Quick start

1. Copy the header and the files in its row of
   [Files to copy](docs/status.md#files-to-copy) into a `ysp/` folder on
   your include path.
2. In exactly one `.c` or `.cpp` file, define the implementation macro
   before the include. Include the header normally everywhere else.

   ```c
   #define YSP_STAIR_IMPLEMENTATION
   #include "ysp/stair.h"

   yst_desc d = { 0 };                 /* zero it, then set fields */
   d.start = 0.5; d.n_up = 1; d.n_down = 3;
   d.steps[0] = 0.05; d.n_steps = 1; d.stop_reversals = 10;
   static yst_stair s;                 /* about 28 KB: not on the stack */
   if (!yst_open(&s, &d)) { fputs(yst_error(&s), stderr); return 1; }
   while (!yst_done(&s)) {
       double level = yst_next(&s);
       yst_update(&s, level, run_trial(level));   /* 1 = correct */
   }
   double threshold = yst_estimate(&s, YST_EST_REVERSALS);
   yst_close(&s);
   ```

3. Read the header's top comment: usage, platform setup, timing, build
   flags and the API.

## Build

To build the examples and tests in this repository:

```sh
cmake --preset msvc          # or msvc-full, mingw, linux, clang, sanitizers, nothreads-cxx
cmake --build --preset msvc
ctest --preset msvc
uv run --no-project python tools/vendor_pack.py --write     # lodepng, stb_image, pl_mpeg, libsamplerate, for -DYSP_BUILD_PACK=ON
uv run --no-project python tools/vendor_layout.py --write   # HarfBuzz, Skribidi, for -DYSP_BUILD_LAYOUT=ON
```

`msvc-full` adds SDL3 and ANGLE. [docs/build.md](docs/build.md) has the
presets, the liblsl fetch, a build without CMake and the CMake groups.

## Start here

1. Tutorial: [run your first trial](docs/response.md#tutorial-a-keyboard-trial-with-rt-from-the-flip-onset)
   (build with `msvc-full` first).
2. How-to: [choose a trigger path](docs/triggers.md), then the how-to
   guides in [response](docs/response.md), [device](docs/device.md),
   [net](docs/net.md) and [json](docs/json.md).
   For the first run of a device header on its hardware, see
   [docs/hardware_runs.md](docs/hardware_runs.md).
3. Reference: the top comment of each header, and
   [docs/status.md](docs/status.md).
4. Explanation: `docs/<name>.md`, the design decisions and measurements of
   each header.
5. Before you rely on a timing number, read
   [Verified on hardware](docs/status.md#verified-on-hardware).

## Conventions

The rules every header follows (dependencies, names, lifecycle verbs,
return values, errors, units, threads) are in
[docs/conventions.md](docs/conventions.md).

## More

- [docs/bindings.md](docs/bindings.md): Python wheels and MATLAB/Octave
  MEX functions. The display, stimuli and movies (`ysp-vis`) run on
  Windows x64, in Python and MATLAB on macOS 14 or later on arm64, and in
  Python, MATLAB and Octave on Linux X11 (a build from source).
- [docs/contributing.md](docs/contributing.md): repository layout, how to
  add a library, how to change a header.
- [examples/README.md](examples/README.md): the example index.
- [docs/web.md](docs/web.md): the demos in a browser (WebAssembly, GitHub
  Pages) and what browser timing can claim.

## License

MIT-0 (public domain equivalent). See [LICENSE](LICENSE) and the end of each
header. One exception: the shortest-double section of `ysp/json.h`
(`yjs_format_double()`) may derive from Ryu and is under the Boost Software
License 1.0; the header marks it and carries the license text.
