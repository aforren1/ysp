# The web backend and the web demos

`ysp/screen.h` v0.7.0 has a backend for the browser, `YSCR_BACKEND_WEB`.
A program written as a blocking frame loop compiles with Emscripten and
runs in a page: SDL3's Emscripten port gives the canvas and the input,
the header makes a WebGL2 context, and `requestAnimationFrame` paces the
frames. v0.7.1 stamps key, mouse, touch and pen presses with the DOM
event's own time; v0.7.2 keeps SDL from leaving the page's fullscreen. `ysp/audio.h` v0.4.1 plays sound through Web Audio, with
onset records from the browser's output timestamps. `ysp/eye.h` v0.3.0 runs its
webcam backend in a page, with onnxruntime-web for the models; v0.4.0
overlaps one frame's embedding with the next frame's face models, and the
page runs the embedding on WebGPU where the browser has it, as a float16
model where the GPU computes in float16 (v0.4.1 names that model). `examples/web/` has
six demos and a static site that GitHub Pages serves; each demo works
with a keyboard on a desktop and by touch alone on a phone or a tablet
(the webcam demo ran headless only, in Chrome 159 and Firefox 128).

Browser timing is not rig timing. A browser does not report when the
display showed a frame or when the speaker played a sound, gives a page
no control of the display or the audio device, and runs
other work on the same thread. In a browser, timing is measured and
reported, never controlled (docs/rig_spec.md, section 6).

This page has how-to guides, a reference, and an explanation of what a
browser can and cannot claim.

## How to build and serve the demos

You need [emsdk](https://emscripten.org/docs/getting_started/downloads.html)
6.0.12, the version the Pages workflow pins.

1. Install and activate emsdk:

   ```sh
   git clone https://github.com/emscripten-core/emsdk
   cd emsdk
   ./emsdk install 6.0.12
   ./emsdk activate 6.0.12
   source ./emsdk_env.sh        # emsdk_env.bat on Windows
   ```

2. From the repository root, build the site:

   ```sh
   sh examples/web/build.sh web_site
   ```

   The script copies `examples/web/site/`, writes `favicon.ico` from the
   window icon in ysp/screen.h (`tools/web_favicon.py`, so it needs
   `python3`), fetches `coi-serviceworker.js` at a pinned commit and
   miniaudio 0.11.25 and checks their SHA-256, and compiles each demo to `web_site/<name>.js` and `web_site/<name>.wasm`;
   the sound demo twice, `av_sync` and `av_sync_mt`. The first build also
   compiles SDL3's port, without and with threads (about 40 s each).
   For the webcam demo it also fetches onnxruntime-web 1.31.1 from npm
   (two of its builds: wasm only, and JSEP with WebGPU) and its license
   from GitHub, and runs `tools/vendor_eye_cam.py
   --write --no-runtime --web-fp16 --web-face-gpu --models-dir
   web_site/models`, which fetches and converts the three models, writes
   the embedding as float16 (`eye_embedding_fp16.onnx`) and writes the
   landmark model without PRelu nodes for WebGPU
   (`face_landmarks_webgpu.onnx`). Each download and each written model is
   checked by its SHA-256.
   Nothing that the script downloads is committed.

3. Serve the directory and open <http://localhost:8000/>:

   ```sh
   uv run --no-project python -m http.server -d web_site 8000
   ```

   `localhost` is a secure context, so the service worker registers and the
   page reloads once, isolated. A page opened from `file://` does not run.

To check isolation without the service worker, serve the site with the
headers yourself. This server sets `Cross-Origin-Opener-Policy:
same-origin` and `Cross-Origin-Embedder-Policy: require-corp`:

```python
# coi_server.py: uv run --no-project python coi_server.py web_site 8000
import functools, http.server, sys
class H(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        super().end_headers()
http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[2])),
    functools.partial(H, directory=sys.argv[1])).serve_forever()
```

## How to track your gaze with the webcam demo

`webcam.html` needs a camera, a cross-origin isolated page and about
41 MB of downloads (45 MB where the browser has WebGPU and the float16
model runs, 55 MB with the float32 one). The frames stay in the page.

1. Open `webcam.html`. If the page says that it needs cross-origin
   isolation, open it from the site (the service worker isolates it) or
   from a server that sends the headers ("How to build and serve the
   demos").
2. Click **Download the models**. A bar shows the progress of the four
   files.
3. Click **Start** and let the page use the camera.
4. Move until your face is in the oval and the line at the top of the
   preview says "Face found".
5. Push Space, or tap the canvas. Look at each dot until it moves: 13
   dots, about 20 s. When the fit succeeds, the page keeps it.
6. The dot shows your gaze. Push V for a 9-point validation; the error in
   pixels goes to the log. Push C or Space to calibrate again, and Esc to
   stop a calibration or a validation.
7. Click **Stop**. Download the gaze samples (CSV), the session's numbers
   (JSON) or the session log.

The panel at the top left shows the camera's rate, the frames fed and
dropped, the `inference:` line, each stage's time, each model's
inference calls, the landmarks stage split into its parts, the gaze rate
and the display's frames while the page runs. The `inference:` line,
above the stage times, says where each model runs (`face` for the face
detector and the landmarks, then `embedding`: `webgpu` or `wasm`, and
the GPU), the embedding model (`fp32` or `fp16`), the threads, whether
onnxruntime-web runs in its proxy workers, and how many runtime instances
and `ysp/eye.h` workers run. Quote it, with the stage times, in a report.
The Results table repeats it. The panel grows with its lines; on a phone
in landscape the last lines (gaze, display, state) can go below the
screen.

To check the page with no camera and no person, use Firefox headless with
a fake camera:

1. Make a profile folder with a `user.js` that sets
   `media.navigator.streams.fake`, `media.navigator.permission.disabled`
   and `devtools.console.stdout.content` to `true`.
2. Serve the site with the headers (`coi_server.py` above).
3. Run `firefox --headless --no-remote --profile DIR
   "http://127.0.0.1:8000/webcam.html?auto=8"`. The page downloads,
   starts, calibrates and shows the gaze for 8 s with no input. It writes
   `WG_LIVE` lines (the stats as JSON) every 2 s and one `WG_RESULT` line
   at the end to standard output.
4. To give it a face, put raw RGB frames on the site and add
   `&fakecam=FILE&fw=W&fh=H&fps=F`. The clips of `tools/vendor_eye_cam.py
   --test-data` work (`face768.rgb`: 768 x 576, 25 frames).

## How to find where the face models' time goes

Use this procedure when the landmarks stage is slow on a device, for
example on a phone. Each step is one run of `webcam.html` with a query.
Do the runs one at a time, with no other tab open.

1. Run the page with no query, as in the procedure above, for about one
   minute. Record the panel: the `landmarks` stage, the `landmarks` row of
   the inference calls, and the three lines from `landmarks mean`. These lines split the stage's mean into the time
   outside the ORT call (`ysp/eye.h`'s own C code), the wait for the main
   thread (`queue`), the page's JavaScript around the run (`JS`),
   onnxruntime-web's run (`run`) and the return to the worker (`return`)
   (see [The landmarks stage, split](#the-landmarks-stage-split)).
2. Run the page with `?profile=1`. The page turns on onnxruntime-web's
   profiler for each model. After 300 landmarks runs, 60 s after the
   models load, or at Stop, whichever comes first, the page ends the
   profiles. The models stop for 1 to 10 s while the page reads them. Then
   the panel shows, below the split, the landmarks model's time per run
   in onnxruntime itself (`ORT`), against the page's `run` and the sum of
   its kernels, the profiler's cost per node (`floor`), and the six
   operator types that took the most time: milliseconds per run, the same
   less the floor for each call (`-floor`), the share of `ORT`, and the
   calls per run. A line for the detector and one for the embedding give
   their top three.
   Click **Stop**, then **Download the session (JSON)**: its `profile`
   object has every operator type and every node of each model.
3. Compare the `run` of step 2 with step 1. The profiler adds its own
   time to each node of each run: on the desktop it made the landmarks
   run 2.5 times as long (see [Operator profiles](#operator-profiles)). So
   use step 1 for the totals, and the `-floor` column of step 2 for where
   the time goes.
4. Run the page with `?fep=webgpu`, and then with `?fep=webgpu&profile=1`.
   The face detector and the landmarks then run on WebGPU, the landmarks
   from `face_landmarks_webgpu.onnx` (see
   [The face models on WebGPU](#the-face-models-on-webgpu)). The
   `inference:` line starts with `face webgpu (lm no PRelu)`. In the
   profile, no `MemcpyToHost` or `MemcpyFromHost` row must show. If the
   browser has no WebGPU, or the session fails, the face models run on
   wasm, the line says `fep webgpu failed`, and the log gives the reason.
5. Compare the landmarks `run` of step 1 (wasm) with step 4 (WebGPU). The
   faster one is the execution provider for the face models on that
   device. The page does not choose it for you (see
   [The face models on WebGPU](#the-face-models-on-webgpu), "No automatic
   choice").

On a phone, add the queries to the site's address. For the comparison of
steps 1 and 4, open these four addresses one at a time, each for about one
minute:

- `https://<owner>.github.io/<repository>/webcam.html?fep=wasm`
- `https://<owner>.github.io/<repository>/webcam.html?fep=webgpu`
- `https://<owner>.github.io/<repository>/webcam.html?fep=wasm&profile=1`
- `https://<owner>.github.io/<repository>/webcam.html?fep=webgpu&profile=1`

The threads can be set too: `?fthreads=1`,
`?fthreads=2` and `?fthreads=4` give the face models 1, 2 or 4 threads.
The panel shows the new lines below the `inference:` line, as a phone in
landscape shows only about 22 lines.

## How to publish the demos on GitHub Pages

`.github/workflows/pages.yml` builds the site in the `emscripten/emsdk:6.0.12`
container on each push to `main` and on a manual run, and deploys it with
`actions/upload-pages-artifact` and `actions/deploy-pages`.

1. In the repository on GitHub, open **Settings > Pages**.
2. Under **Build and deployment > Source**, select **GitHub Actions**.
3. Push to `main`, or run the **Pages** workflow from the **Actions** tab.

The site is then at `https://<owner>.github.io/<repository>/`. GitHub Pages
sets no COOP or COEP headers, so `coi-serviceworker.js` isolates the pages
(see [Isolation](#isolation-and-the-service-worker)).

## How to build your own program for the browser

1. Write the program as for a rig: `yscr_open()`, then a loop of
   `yscr_begin()`, drawing, `yscr_flip()`. `YSCR_BACKEND_AUTO` is the web
   backend under Emscripten.
2. Open a window (`desc.windowed = true` and a size in CSS pixels), or set
   `desc.windowed = false` for a canvas the size of the page's viewport.
3. Compile with the flags of `examples/web/build.sh`:

   ```sh
   emcc -O2 -std=c11 -Iinclude -DYRT_NO_THREADS -sUSE_SDL=3 \
        -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 \
        -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536 -sALLOW_MEMORY_GROWTH=1 \
        -sSTACK_SIZE=1MB -sENVIRONMENT=web \
        -sEXPORTED_FUNCTIONS=_main,_yscr_request_abort \
        -sEXPORTED_RUNTIME_METHODS=callMain -o app.js app.c
   ```

4. Give the page a `<canvas id="canvas">`, set `Module.noInitialRun = true`,
   and call `Module.callMain(args)` from a button's click handler, in the
   handler itself, not from a timer: that click is the user gesture that
   fullscreen and Web Audio need, and iOS Safari takes no later one for an
   AudioContext.
5. Hand the data to the page from C with an `EM_JS` function, as
   `examples/web/tutorial.c` does: `ytr_data` writes the rows to a memory
   buffer through `desc.write`, and the page offers them as a download.
6. Make and prime the stimuli (`ygfx_prime()`) before the first trial, then
   tell the page, which shows the canvas then (`web_ready()` in
   `examples/web/web_common.h`; see [Priming](#priming-before-the-page-shows-the-canvas)).

## How to add sound

1. Open `ysp/audio.h` first in `main()`, before the screen, so the
   AudioContext is made inside the Start click (step 4 above). Leave
   `desc.backend` at AUTO.
2. Build twice and let the page pick one by `crossOriginIsolated`:

   ```sh
   # an isolated page: threads, miniaudio's AudioWorklet path
   emcc ... -std=gnu11 -I<miniaudio dir> -pthread -Wno-pthreads-mem-growth \
        -DMA_ENABLE_AUDIO_WORKLETS -sAUDIO_WORKLET=1 -sWASM_WORKERS=1 -o app_mt.js app.c
   # every other page: no threads, miniaudio's ScriptProcessorNode path
   emcc ... -std=gnu11 -I<miniaudio dir> -DYRT_NO_THREADS -o app.js app.c
   ```

   miniaudio's EM_ASM needs `-std=gnu11`. Both builds need ASYNCIFY or
   JSPI. In the page, set `yspPage.builds = { coi: 'app_mt.js', fallback:
   'app.js' }` before `ysp-web.js`; it loads the one the page can run.
3. On the ScriptProcessorNode path, ask for 2048 frames (`desc.period`;
   43 ms at 48 kHz): its callbacks run on the page's main thread, and 512
   frames gave onsets up to 5.6 ms off their plan. After the screen's
   setup, close the sound and open it again: a main-thread stall of
   seconds with a ScriptProcessorNode running left its timing wrong (see
   [Audio](#audio-what-the-records-say)). The second open does not make
   a new AudioContext: `ysp/audio.h` keeps the one the tap started,
   suspends it at `yau_close()` and resumes it at the next `yau_open()`
   at the same rate and channel count, so the reopen needs no second
   tap. This holds on both paths from v0.6.1 (the ScriptProcessorNode
   path from v0.5.2). The describe line says `context=reused` for such an
   open. Do not make an AudioContext of your own after the tap: iOS
   Safari may keep it suspended. A DUPLEX device, a capture and a second
   output open at the same time each make a context of their own
   (`context=own`).
4. Plan each sound at least `yau_lead_ns()` ahead (about 60 ms on the
   AudioWorklet path, 140 to 170 ms on the ScriptProcessorNode path in
   Chrome on the laptop below) with `yau_play_at()`, call `yau_update()`
   each frame, and read the record with `yau_result()`. Do not call
   `yau_wait()` in the frame loop.
5. Record the audio path and the record's tier (5) with the data.
   `examples/web/av_sync.c` and `av.html` do all of this.

## How to take touch responses

1. Open the window at the size of the stage the page gives (`--size WxH`
   from `ysp-web.js`), and size the stimuli in units of the canvas's
   shorter side (`ygfx_size()`): a phone's canvas has 2 to 3 device pixels
   per CSS pixel.
2. Read events with `yscr_poll()` and `yscr_event_input()`. Touch comes as
   `YIN_KIND_TOUCH` presses and releases, x and y 0..1 of the canvas, time
   the DOM event's `timeStamp`.
3. Turn a press into a choice by where it landed: `web_side()` in
   `examples/web/web_common.h` sets `code` to 1 (left half) or 2 (right
   half) for touch and for the primary mouse button. Give
   `ysp/response.h` the choices `{ kind TOUCH, match KEYCODE, code 1 }`
   and the like beside the keys, with the same names. Feed every event;
   the response, its RT and its kind come out of the one collector.
4. Write the response's kind to the data file (`rsp_kind`, from
   `yrsp_result.kind`).
5. Keep anything the participant must not tap off the canvas, or above it
   with `pointer-events: none` (the demos' target labels).

## How to check a demo on a phone or a tablet by hand

Chrome's device emulation checks the layout and the touch path, not a
real device. On each device, open the site over HTTPS (GitHub Pages) and:

1. On the index page, check that the status line says
   `cross-origin isolated: yes` after the one reload.
2. Run `tutorial.html` with touch only: the Start tap enters fullscreen
   (Android Chrome, iPad Safari; not iPhone Safari), the canvas fills the
   screen less the notch, the page does not scroll or zoom on a swipe, a
   pinch or a double tap, and the CSV has `rsp_kind` = `touch`.
3. Turn the device during a run: the canvas keeps its aspect and the
   session log has a `viewport ... during the run` line.
4. Run `av.html` with silent mode off: the status line names the audio
   path, the click is heard, and the summary has 20 trials with tier 5.
   If no sound plays, do the sound check below. Where the device has element
   fullscreen, the run stays fullscreen to the end. Switch to another app
   and back during a run: if the browser left fullscreen, the stage says
   so, and one tap brings it back without a response.
5. During each run with touch targets (tutorial, dot motion, gallery), in
   portrait and landscape, with the browser's toolbar shown and hidden:
   the two labels are whole, above the screen's bottom edge, the home
   indicator and the toolbar, with a gap about the height of a line of
   text.
6. Run `selftest.html` and tap the canvas a few times: the result says how
   many taps had the DOM's time.

## How to check the sound at open

One open shows one outcome, so count many. On a desktop, with node, npm,
uv, Chrome and Firefox installed, build the site and run the probe:

```sh
sh examples/web/build.sh web_site
sh tests/probe/web_audio/run.sh web_site 30
```

It opens `av.html` 30 times in each browser on each audio path, with a
real click on Start, and prints the silent opens, the AudioContexts made
a page (1 from v0.6.1) and the sound's range against its plan (design
notes: [audio.md](audio.md#web-envelope) and
[audio.md](audio.md#one-context)). Add `--headed` to see the
windows. Run nothing else while it counts: the ScriptProcessorNode path
shares the main thread with the page.

By hand, on each phone, tablet or desktop browser:

1. Turn silent mode off and set the volume to about half.
2. Open `av.html` once on each path. The isolated page (the normal
   address, after the one reload) gives `AudioWorklet (threads)` on the
   status line. A private or incognito window, where the service worker is
   usually off, gives `ScriptProcessorNode (no threads)`. If the status
   line does not say the path you want, write down what it says.
3. Tap Start once, then do not touch the page until the results show.
4. Count the open as silent when the summary's first row says `no audio
   opened`, or when you heard no click during the flashes.
5. Reload the page and do steps 3 and 4 again, 10 times for each path.
6. For each silent open, download the session log, and write down the
   browser, its version, the device and the path.

On iOS and iPadOS, WebKit starts audio only from a tap. `av.html` opens
the sound twice on both paths: in the Start tap, and again after the
screen's setup, about 2 s later and outside the tap. The second open
resumes the context of the first (v0.5.2 on the ScriptProcessorNode path,
v0.6.1 on the AudioWorklet path); before v0.6.1 the AudioWorklet path made
a new context at each open. This check is for that rule. Do it on each
iPhone and iPad you have.

Before you start:

1. Set the volume to about half and turn off Low Power Mode.
2. iPhone: turn off Silent mode with the Ring/Silent switch, or on a
   model with an Action button, with that button or Control Center
   ([Apple](https://support.apple.com/105103)). Silent mode mutes Web
   Audio but not `<audio>` or `<video>`: WebKit puts an AudioContext's
   output in the "ambient" audio session by default, which Silent mode
   mutes ([WebKit bug 237322](https://bugs.webkit.org/show_bug.cgi?id=237322),
   [251532](https://bugs.webkit.org/show_bug.cgi?id=251532)). A silent
   run with Silent mode on says nothing about the context.
3. iPad: no source found here says whether the iPad's silent setting
   mutes Web Audio. Turn it off. Safari on iPadOS asks for the desktop
   site by default (Safari's settings, Request Desktop Website), so the
   page sees a Macintosh user agent
   ([MacStories, iPadOS 13](https://www.macstories.net/stories/ios-and-ipados-13-the-macstories-review/8/),
   [Apple Developer Forums](https://developer.apple.com/forums/thread/119186)).
   The session log then names macOS Safari; write down the iPad model and
   the iPadOS version by hand. Leave the setting as it is: it is what a
   participant's iPad does.

Then, on each device:

1. Open `av.html` in a private tab, so that the status line says
   `ScriptProcessorNode (no threads)`.
2. Tap Start once. Do not touch the screen again until the results show.
3. Listen for a click with each flash. After the run, the summary's first
   row must not say `no audio opened`, the trials table must have an
   audio onset for each trial, and the `audio` row must say
   `context=reused`.
4. Do steps 2 and 3 ten times (reload the page each time).
5. Do steps 2 to 4 in a normal tab, where the status line says
   `AudioWorklet (threads)` after the one reload. If it does not, write
   down what it says.
6. If a run is silent, do it once more and tap the page once while it
   says `Preparing...` (the second open waits up to 5 s for its first
   callback). Write down whether the clicks then play. A context that
   waits for a tap is the WebKit rule this check looks for. Download the
   session log and send it with the device, the OS version and the path.

## Reference

### The backend

The header's top comment, BACKENDS, YSCR_BACKEND_WEB, is the complete
reference. In short:

| Item | Behavior |
|---|---|
| Window | SDL3's Emscripten port; the canvas `#canvas` unless SDL's hint or window property names another |
| Context | WebGL2 (GL ES 3.0) made by the header: no alpha, depth, stencil or multisampling; drawing buffer not preserved; `powerPreference: high-performance`. `Module.yscrDesynchronized = true` asks for a desynchronized context (not measured) |
| Pacing | `yscr_begin()` awaits the next `requestAnimationFrame` callback (ASYNCIFY or JSPI). A callback that ran more than half a period ago is skipped |
| Record | onset: the first callback time after both the drawing callback and the present call; `YSCR_PATH_BROWSER`, `YSCR_TIER_WEB` (5, the lowest), `ONSET_PLANNED` |
| Grid | the callback times, correlated to the ysp_rt clock at open; off-grid times give the grid's onset (`GRID_UNSTABLE`) and no warning |
| Capability | `caps.kind = YSCR_CALLBACK`; `caps.period_ns` measured at open; `caps.mode` the drawing buffer in device pixels |
| Settling | at least 0.25 s, at most 2 s: 20 intervals, none over 1.5 times their median, SD at most 0.5 ms. Warns, never fails |
| Holds | none: a later target shows at the next frame and is recorded `EARLY` |
| Fullscreen | never requested by the header; `desc.windowed = false` sizes the canvas to the viewport at open. From v0.7.2 SDL cannot leave the page's fullscreen at open, at close or when the page is shown again (see [Fullscreen](#fullscreen)); SDL sends no `WINDOW_SHOWN` or `WINDOW_HIDDEN` for the page |
| Hidden page | `yscr_begin()` waits until the page is shown; the frame in flight completes `OCCLUDED`; `YSCR_EV_VISIBILITY` records |
| Input | SDL's events, stamped when SDL's handler ran. From v0.7.1 `yscr_event_input()` gives a key, mouse button, touch or pen press or release the DOM event's `timeStamp` where it finds its record; `yscr_poll()`'s time stays SDL's |
| Touch | SDL's finger events from pointer events on the canvas: x, y 0..1 of its CSS box, finger id the `pointerId` + 1; SDL's mouse events made from touch are dropped |
| Threads | the demos without sound build with `YRT_NO_THREADS`; `av_sync_mt` runs the screen with `-pthread` (checked in Chrome 154), and so does `webcam_gaze` (checked in headless Firefox 128); triggers were not tested |
| Describe line | `raf_period`, `raf_settle`, `coi`, `clock_step`, `corr`, `desync`, `skipped`, `late`, `hidden`, `vis_changes`, `canvas`, `dpr`, `dom_stamps` (found/tried) |

### The audio path

`ysp/audio.h`'s top comment, BACKENDS, YAU_BACKEND_WEB, is the complete
reference. In short:

| Item | AudioWorklet (`av_sync_mt`) | ScriptProcessorNode (`av_sync`) |
|---|---|---|
| Page | cross-origin isolated (SharedArrayBuffer) | any |
| Build | `-pthread -sAUDIO_WORKLET=1 -sWASM_WORKERS=1 -DMA_ENABLE_AUDIO_WORKLETS` | `-DYRT_NO_THREADS` |
| Callback | audio thread, 128 frames (a render quantum) | main thread, `desc.period` rounded up to a power of 2 |
| Stream frame 0 in context frames | `currentFrame`, exact | `playbackTime`, late by up to a device chunk |
| Callback clock | `Date.now()`, 1 ms (the worklet has no `performance.now()`) | `performance.now()` |
| Position reports | `getOutputTimestamp()`, read every 10 ms on the main thread | the same, and in each callback |
| Tier | `YAU_TIER_WEB` (5), confirmed or not | the same |
| AudioContext | one a page, made in the Start tap; each later open at the same rate and channel count resumes it and its one AudioWorkletNode (v0.6.1) | one a page, made in the Start tap; each later open at the same rate resumes it with a new ScriptProcessorNode (v0.5.2) |
| Describe line | `path=`, `context=` (`kept`, `reused`, `own`), `reports=`, `base_latency=`, `output_latency=`, `block_moves=` | the same |
| Capture (`yau_capture`, v0.5.0) | compiled, never run; its callback times would read 0 | compiled, never run |

### The demos

| Page | Program | What it does |
|---|---|---|
| `tutorial.html` | `examples/web/tutorial.c` | A Gabor tilted left or right after a fixation cross; F or J, or a tap on a canvas half; 10 trials; RT from the flip record; results and a CSV from `ytr_data` with `rsp_kind` |
| `rdk.html` | `examples/web/rdk_staircase.c` | Random dot motion, left or right (`ysp/rdk.h`); the arrow keys or a tap on a canvas half; a 2-down 1-up staircase on coherence (`ysp/stair.h`); the threshold at the end |
| `av.html` | `examples/web/av_sync.c` | A flash and a click planned for one time, 20 trials; the two records, sound minus light, the browser's latency figures, every audio callback; two builds |
| `gallery.html` | `examples/gfx/gallery.c` | The `ysp/gfx.h` gallery, eight pages; a tap on the right half turns the page, on the left half turns back |
| `selftest.html` | `examples/web/selftest.c` | The measured period, a histogram of callback intervals, the clock step, isolation, drops, and the delay of keys and taps against the DOM's `timeStamp` |
| `webcam.html` | `examples/web/webcam_gaze.c` | `ysp/eye.h`'s webcam backend on onnxruntime-web, the embedding on WebGPU where the browser has an adapter: the camera preview with "Face found", a 13-point calibration, the gaze as a dot, a 9-point validation; the camera's rate, the frames fed and dropped, each stage's mean, p50 and p99, where each model runs (the `inference:` line), each model's inference calls, the gaze rate and the display's frames on the page; the samples (CSV) and the session (JSON). Isolated pages only |

Each page shows, and each CSV or JSON result records, whether the page was
cross-origin isolated (`coi`), the clock step, and the audio path (`none`
on every page but `av.html`). The four programs with `--sim` also build
natively (`web_tutorial`, `web_rdk_staircase`, `web_selftest`,
`web_av_sync`) and CI runs them on the simulated display (`web_av_sync` on
miniaudio's null device).

During a run, `ysp-web.js` and `style.css` give every page:

| Item | Behavior |
|---|---|
| Stage | covers the visual viewport (`visualViewport.height`, so not the part under a phone browser's toolbar; CSS falls back to `100dvh`, then `100vh`) less `env(safe-area-inset-*)`; the canvas opens at its size (`--size`), except the gallery's fixed 1200 x 760 |
| Rotation, fullscreen change | the drawing buffer keeps its size; the canvas's CSS box scales to fit, aspect kept; the session log counts each change (`viewport_changes`) |
| Scroll and zoom | `touch-action: none` and `overscroll-behavior: none` on the stage and the body, `gesturestart` stopped (iOS); the viewport meta has `viewport-fit=cover` |
| Fullscreen | asked from the Start tap when the box is checked; checked by default on a coarse pointer; iPhone Safari has no element fullscreen |
| Fullscreen lost | when the browser leaves fullscreen or refuses it during the run, the stage says so, and the next key or tap (not Esc, not the Stop button) asks again; that key or tap does not reach the program. The session log has a line for each, and `fullscreen_lost` counts them |
| Targets | two labels for the canvas halves with `pointer-events: none`, as wide as the canvas: under it where the stage has room, else inside its bottom edge. Margin 5 % and text 4.5 % (12 to 24 px) of the canvas's shorter side; placed again at each viewport change. The Stop button in the stage's corner |
| Ready | the canvas stays hidden ("Preparing...") until the program calls `web_ready()` after its prime |

### The webcam page

| Item | Behavior |
|---|---|
| Build | one, `-pthread` with `PTHREAD_POOL_SIZE=7` (v0.4.0's second worker), 128 MB initial memory, `FORCE_FILESYSTEM`. A page that is not cross-origin isolated shows a note and loads neither the program nor the models |
| Runtime | onnxruntime-web 1.31.1, SIMD and threads; `env.wasm.proxy = true` (its own worker); graph optimization `all`; spinning off. Where `navigator.gpu` gives an adapter (asked 3 times, 0.5 s apart), the JSEP build (`ort.min.js`): the face models on the wasm execution provider, the embedding on WebGPU, each set on its own instance of the runtime (two lanes). With `?ep=auto` (the default) the page times the embedding on WebGPU and on wasm (the median of 5 runs) and keeps the faster; a WebGPU session that fails falls back to wasm. Else the wasm-only build (`ort.wasm.min.js`), one instance. Threads: the embedding's instance half of `navigator.hardwareConcurrency`, at most 16; the face models' instance at most 4 |
| Models | written to the program's MEMFS at `/models` after the download; `ysp/eye.h` reads, hashes and hands them to `CreateSessionFromArray` as on a rig. The embedding: `eye_embedding_fp16.onnx` (float16 compute, `tools/eye_cam_fp16.py`) with the JSEP build where the adapter has `shader-f16`, else `eye_embedding.onnx` (float32), written under the float32 file's name; only the chosen one is fetched. `ysp/eye.h` names it by its hash: `eye-embedding@1.0.0+fp16` or `eye-embedding@1.0.0` (v0.4.1). The landmarks: `face_landmarks_webgpu.onnx` (no PRelu node, `tools/eye_cam_convert.py --webgpu`) where the face models run on WebGPU (`?fep=webgpu` with the JSEP build), else `face_landmarks.onnx`; only the chosen one is fetched, under the second file's name in MEMFS. The session log's `model` lines give each file's SHA-256 |
| Camera | `getUserMedia` (640 x 480 at 30 fps asked, the user-facing camera); each new frame drawn to a 2D canvas, read with `getImageData`, copied into the program's buffer and fed as RGBA32 |
| New frames | `requestVideoFrameCallback` where the browser has it; else a frame callback that compares the video's frame count (`totalVideoFrames`, else Firefox's `mozPaintedFrames`, else `currentTime`) |
| Capture time | the first of the frame's `captureTime`, `receiveTime` and `presentationTime`, else the callback's time; `performance.now()` mapped to the ysp_rt clock by `yrt_correlate()` at open. The stats name the source (`clock`) |
| Keys | Space or C, or a tap: calibrate; V: validate (gaze phase); Esc: stop a procedure; Shift+Esc or Stop: end |
| Query | `?ep=wasm` or `?ep=webgpu` (WebGPU even where wasm was faster); `?fep=webgpu` the face detector and the landmarks on WebGPU (the JSEP build, the landmarks from `face_landmarks_webgpu.onnx`; on wasm, logged, where it does not run or a session fails), `?fep=wasm` on wasm (the default); `?lm=prelu` or `?lm=webgpu` the landmarks file (`face_landmarks.onnx` or `face_landmarks_webgpu.onnx`), on either execution provider; `?profile=1` onnxruntime-web's profiler on each session, ended after 300 landmarks runs, 60 s after the models load or at the run's end (`?profile=N`: after N runs, at least 20); `?model=fp32` or `?model=fp16` the embedding model, on either execution provider; `?threads=N` the embedding instance's threads; `?fthreads=N` the face models' instance's; `?lanes=0` or `?lanes=1` one instance for all the models, or two; `?workers=1` `ysp/eye.h`'s stages on one worker (`desc.cam.workers`); `?proxy=0` onnxruntime-web on the main thread; `?cam=WxH` the camera size to ask for; `?fakecam=URL&fw=W&fh=H&fps=F` raw RGB frames from URL in place of the camera; `?auto=S` no input: download, start, calibrate when a face shows (or after 3 s), accept, show the gaze for S seconds, end; `?debug=1` errors and the video's counters to the console each second |
| Stats (every 250 ms) | `cam_fps`, `cam_frames`, `clock`, `future_stamps` (clamped), `cam_interval_ms`, `grab_ms` (the copy on the main thread); `ysp/eye.h`'s `fed`, `dropped`, `processed`, `faces`, `stalls`, `latency_ms` and the stages (wait, detector, landmarks, strip, queue, embedding, total: n, mean, p50, p99, max); per model `inference` (`model`, `create_ms`, and the queue, run, back, total, `js` and `pre` times of the newest 1,024 calls; `all`: their means over every call); `landmarks_split` (the landmarks stage's mean, the mean of its calls, `outside` (the difference), and the means of the call's parts; `stage_n` and `call_n`, the counts of each); `gaze_hz`, `gaze_valid_hz`; `display` (frames, intervals over 1.5 periods, dropped, period, interval mean, p50, p99); `lib`, `model` (`yeye_info.model`, also on the panel's last line) |
| CSV | `t_s` (the frame's capture time on the ysp_rt clock), `x_px`, `y_px` (canvas pixels; empty without gaze), `valid`, `weight` (the model's per-frame weight), `phase` (`preview`, `procedure`, `gaze`) |
| JSON | the page's status (isolation, clock step, build, inference and `ep`, the panel's `inference:` line, `model` (the embedding file and why), first load), the final stats, with `?profile=1` `profile` (per session: `runs`, `runs_used`, `model_run_ms`, `kernels_ms_per_run`, `nodes_per_run`, `floor_ms`, `dump_ms`, and `by_op` and `by_node`, each entry with `count`, `count_per_run`, `total_ms`, `mean_ms`, `per_run_ms` and `share`, `by_op` also `less_floor_ms`, `by_node` also `inputs`, the node's input shapes; `webgpu_kernels`, the GPU time per WebGPU kernel type and node, per instance; `window`, the stats just before the profiles ended), the screen's describe line and each calibration and validation (`what`, `result`, `message`; the errors are in pixels in the message, as the page sets no pixels per degree) |

`ysp/eye.h`'s stage percentiles are upper bounds: to 0.1 ms below 51.2 ms
and to 1 ms below 562.2 ms, and never above the stage's max (v0.4.0).
Before v0.4.0 they stopped at 102.4 ms, so on a machine where the
embedding took 88 ms on average its p99 read 102.4 ms, below the mean.
The page's inference times come from a ring of the newest calls, with no
such limit.

### Sizes

emsdk 6.0.12, `-O2`, ASYNCIFY. gzip -9 is what a server that compresses
sends.

| Demo | wasm | wasm, gzip | js | js, gzip |
|---|---|---|---|---|
| tutorial | 1,413,407 | 465,295 | 216,720 | 48,955 |
| rdk_staircase | 1,369,055 | 450,111 | 216,740 | 48,983 |
| gallery | 1,521,496 | 493,965 | 216,553 | 48,774 |
| selftest | 1,075,629 | 323,835 | 215,729 | 48,804 |
| av_sync (no threads) | 1,392,633 | 453,186 | 225,205 | 50,751 |
| av_sync_mt (threads, AudioWorklet) | 1,458,322 | 470,922 | 260,100 | 57,603 |
| webcam_gaze (threads, `ysp/eye.h` 0.4.1; 2026-12-14) | 1,547,104 | 505,250 | 270,138 | 60,489 |

`webcam.html` also loads onnxruntime-web 1.31.1 and the three models.
The page fetches the four large files itself, with a progress bar. Without
WebGPU:

| File | Bytes | gzip -9 |
|---|---|---|
| `ort/ort.wasm.min.js` | 53,796 | 17,119 |
| `ort/ort-wasm-simd-threaded.mjs` | 24,738 | 9,186 |
| `ort/ort-wasm-simd-threaded.wasm` | 14,848,852 | 3,799,585 |
| `models/face_detector.onnx` | 414,708 | 249,841 |
| `models/face_landmarks.onnx` | 4,826,917 | 2,900,794 |
| `models/eye_embedding.onnx` | 20,626,568 | 19,018,512 |
| The four fetched with progress | 40,717,045 | 25,968,732 |

From `ysp/eye.h` v0.5.0 the face models store their weights as float16:
`face_detector.onnx` 215,004 bytes (194,113 gzip -9) and
`face_landmarks.onnx` 2,437,406 (2,270,227), 2.6 MB less to fetch
(0.7 MB gzip). In onnxruntime-web 1.31.1 (wasm, under Node 24) their
outputs equal the float32 files' bit for bit on 4 random inputs. The
page's embedding stays the published file (`build.sh` passes
`--embedding fp32`).

With WebGPU, the JSEP build in place of the wasm-only build:

| File | Bytes | gzip -9 |
|---|---|---|
| `ort/ort.min.js` (evaluated twice, one instance each) | 371,810 | 98,806 |
| `ort/ort-wasm-simd-threaded.jsep.mjs` | 47,250 | 15,768 |
| `ort/ort-wasm-simd-threaded.jsep.wasm` (fetched once, a copy for each instance) | 29,520,971 | 6,877,788 |
| `models/eye_embedding_fp16.onnx` (in place of `eye_embedding.onnx`, where the adapter has `shader-f16`) | 10,362,614 | 9,420,918 |
| `models/face_landmarks_webgpu.onnx` (in place of `face_landmarks.onnx`, with `?fep=webgpu` only) | 2,979,479 | 2,776,806 |
| The four fetched with progress, float16 embedding | 45,125,210 | 19,449,341 |
| The four fetched with progress, float32 embedding | 55,389,164 | 29,046,935 |

Whether GitHub Pages compresses `.onnx` and `.wasm` files was not checked.

Against the same demos built with the same emsdk from the sources of
2026-10-12, which had no input stamps, touch choices or priming, the
demos of 2026-10-13 with those three were 1.7 to 4.1 KB of wasm larger a
demo.

## Explanation

### What a browser can and cannot claim

A browser gives a page the time it began each frame (the
`requestAnimationFrame` timestamp), a clock, and input events with their own
times. It does not say when the display showed a frame, how long its
compositor took, whether the display scaled or converted the colors, or
what else ran on the page's thread. So a web record's onset is a lower
bound: the earliest vsync at which the frame can have shown. The tier is
`YSCR_TIER_WEB`, below tier 3 and below the simulated display, so
`desc.min_tier` flags every web flip and an analysis can never mistake one
for a rig's.

What a page can do is measure and report. The demos log the measured
period, isolation, the clock step, dropped frames as the callbacks show
them, and visibility changes. An experiment on participants' own machines
writes its exclusion rule (for example, more than 2 % of frames dropped, or
a hidden page during a trial) before data collection, and applies it to
those logs.

### Pacing a blocking loop

The examples are written as `for (;;) { yscr_begin(); draw(); yscr_flip(); }`.
A browser's main thread cannot block: a wait stops rendering and input. So
`yscr_begin()` suspends the program until the next frame callback
(`EM_ASYNC_JS` around a `requestAnimationFrame` promise). The program
resumes inside that callback's task, draws, and the browser composites the
drawing with that frame.

Two findings in headless Chrome 154 shaped the rule:

- A frame drawn in a task that ran past a vsync is composited after that
  vsync, but the next callback carries the time of the vsync it missed. The
  first records after a 17 ms setup showed onsets 1.3 ms before their own
  present call. The onset is now the first callback time after both the
  callback and the present call (`yscr__web_shown()`).
- A frame drawn in a callback that ran long after its time (the program set
  up for 17 ms after `yscr_open()` returned) was replaced by the next
  callback's draw before the browser composited it. `yscr_begin()` now
  skips a callback that ran more than half a period ago.

Before these two rules, 2 to 4 runs in 8 had `EARLY` records (1 to 599 of
600); once one frame was planned a vblank late, the core's rule "never the
vblank the last frame was planned for" kept every later frame a vblank
ahead. In a browser the next frame is now planned from `yscr_begin()`'s own
prediction. After the three changes, 0 of 8 runs had an `EARLY` record.

### The context: high-performance, not desynchronized

docs/rig_spec.md (section 6, web backend settings) asks for a
desynchronized WebGL context and the high-performance power preference.
The header takes the power preference. It leaves `desynchronized` off by
default: that hint lets the browser bypass its compositor and draw to the
screen directly, which can tear, and the onset rule above assumes a frame
the compositor shows whole at a vsync. Nothing here measured either case.
A page can ask for it with `Module.yscrDesynchronized = true`; the describe
line then says `desync=1`. A photodiode run decides it.

### ASYNCIFY, not JSPI

Both suspend the program at the await. Measured on the self-test (emsdk
6.0.12, Chrome 154 headed on the laptop of [status](status.md), 60 Hz panel,
isolated page, 3 interleaved rounds of 600 frames each, under the timing
guard):

| | ASYNCIFY | JSPI |
|---|---|---|
| wasm (selftest) | 1,071,703 B (gzip 321,882) | 779,439 B (gzip 245,472) |
| callback to program, p50 | 50 to 55 us | 35 us |
| callback to program, p99 | 600 to 615 us | 460 to 595 us |
| program time per frame, p50 | 35 us | 35 to 40 us |
| dropped frames | 0 of 1,800 | 0 of 1,800 |

JSPI saves 27 % of the wasm and about 15 to 20 us per frame. Chrome 154 and
Firefox 157 have it (`WebAssembly.Suspending` exists); Safari was not
checked. ASYNCIFY runs in every WebGL2 browser, and 20 us is 0.1 % of a
16.7 ms frame, so the demos use ASYNCIFY. A site that serves only browsers
with JSPI can build with `-sJSPI` in place of `-sASYNCIFY`.

### Threads only where sound needs them

The demos without sound build with `YRT_NO_THREADS`: they use no worker,
and one build runs isolated (with the finer clock) and not. A threaded
build needs `SharedArrayBuffer`, so it runs only on an isolated page and
needs a second build as the fallback. The sound demo has both:
miniaudio's AudioWorklet path needs `SharedArrayBuffer`, and its
ScriptProcessorNode path runs anywhere. `ysp-web.js` picks the build by
`crossOriginIsolated` before it loads one. The page's status line says
which. The webcam demo has only the threaded build, because `ysp/eye.h`'s
webcam backend always runs worker threads.

### Inference in the browser

`webcam.html` runs the rig's webcam pipeline, not a port of it.
`ysp/eye.h` compiles to WebAssembly with the rest of the program, and its
backend runs as on Linux: the reader, two worker threads per tracker
(v0.4.0), the feed gate, the stage histograms. Only the runtime differs.

**The route.** The backend asks for ONNX Runtime through
`desc.cam.ort_api_base` (v0.3.0). `examples/web/ort_web.h` fills that
table with 19 functions, the ones the backend calls. Most of them are
bookkeeping in C (session options, memory info, tensors that point at the
backend's own buffers). Three of them need onnxruntime-web:
`CreateSessionFromArray`, `Run` and `ReleaseSession`. Those block the
calling pthread and run on the page's main thread
(`emscripten_proxy_sync_with_ctx`), which calls
`ort.InferenceSession.create()` or `session.run()`. When the promise
settles, the outputs are copied into the program's heap and the calling
thread goes on. onnxruntime-web runs with `env.wasm.proxy = true`, so
the inference itself runs in its own worker, with its own WebAssembly
module and threads. The main thread copies the inputs out and the
outputs in.

Why this route:

- A pthread cannot call onnxruntime-web: its API lives in the page's
  JavaScript, and a worker has none of it. Loading it in each worker
  would load a second 14.8 MB runtime.
- The header stays the same. The table is the one a rig loads from
  `libonnxruntime.so`; the backend cannot tell them apart, and the tests
  of the hook ("How-to: hand in the runtime" in eye.md) hold for both.
- Not tried: ONNX Runtime built with the program's emsdk and linked into
  the program. `desc.cam.ort_api_base` takes such a build too
  (`OrtGetApiBase()`), but the build of ONNX Runtime for WebAssembly was
  not done.

**Rules the program keeps.** The main thread must yield often: a session
is created and every `Run` is answered on it, between frames. So the
program never calls `yeye_wait_running()`, which would block the main
thread while the connect waits for it. It closes the tracker only when no
call is in flight (`wort_busy()` is 0), because the close joins the
worker on the main thread, and a worker that waits for the main thread
would never end.

**The camera.** The page reads frames with `getUserMedia`, a video
element and a 2D canvas, and calls `yeye_cam_feed()` with RGBA32 pixels.
SDL3's Emscripten camera driver (SDL 3.4.2 in emsdk 6.0.12) was not used:
it stamps each frame with `SDL_GetTicksNS()` when it reads it (its comment:
"best we can do here"), it reads on a timer at the camera's rate, which
duplicates or skips frames against the video, and it allocates each frame.
The copy on the main thread (`grab_ms`) took 1.5 ms mean (p99 2.3) for
640 x 480 and 1.7 ms (p99 2.4) for 768 x 576.

**The clock.** Each frame's time is the first of the frame metadata's
`captureTime`, `receiveTime` and `presentationTime`, else the frame
callback's time, mapped from `performance.now()` to the ysp_rt clock at
open. Firefox 128 has no `requestVideoFrameCallback` (Firefox 132 added
it). Headless, its `totalVideoFrames` stayed 0 for a camera stream while
`mozPaintedFrames` counted 30 a second, so on Firefox 128 the page finds a
new frame by `mozPaintedFrames` in each frame callback and stamps it with
the callback's time: late by up to one display frame, plus the camera's
and the browser's delays, which nothing here measures.

**What it costs.** Measured on the Linux desktop (Intel Core i5-14500, 20
logical CPUs, Debian 12, kernel 6.11 Liquorix), Firefox 128.3.1esr
headless, isolated by headers from a local server, onnxruntime-web 1.31.1
in its proxy worker. The input was the clip `face768.rgb` (768 x 576, 25
frames in a loop) drawn to a canvas at 25 fps; the canvas stream gave
14.6 to 14.8 frames a second. Other jobs ran on the machine (load
average 2 to 6). One run of 90 s per row (two at 4 threads), stage times
from `yeye_cam_stats_get()`, p50 in ms:

| onnxruntime-web threads | Detector (once) | Landmarks (p99) | Strip | Embedding (run p99) | A tracked frame | Gaze rate |
|---|---|---|---|---|---|---|
| 1 | 15.1 | 20.5 (83.5) | 0.3 | 211 (972) | over 102.4 (mean 292) | 4.9 Hz |
| 4 | 6.4 to 6.9 | 9.4 (17.7) | 0.3 | 65.0 to 65.3 (142 to 148) | 74.5 to 74.7 | 13.5 Hz |
| 8 | 5.6 to 6.0 | 8.2 to 9.1 (14.2 to 20.1) | 0.3 to 0.4 | 39.8 to 43.3 (75 to 112) | 48.2 to 52.4 | 13.7 to 14.8 Hz |
| 12 | 6.1 | 8.0 (14.3) | 0.4 | 29.8 (74.5) | 37.6 | 14.8 Hz |

The 1-thread embedding is the onnxruntime-web run's p50; the stage's p50
was past the histogram's 102.4 ms. Against the native pipeline
([eye.md](eye.md#webcam-stage-times), ONNX Runtime 1.32.0, the same machine
pinned and quieter): the landmarks cost about the same (7.5 to 9.8 ms
native), the detector 4 times as much (1.5 ms native), and the embedding
4.7 times as much at 4 threads (13.9 ms native) and 5.8 times at 1 thread
(36.1 ms). Why the embedding loses most was not investigated. At 4
threads a tracked frame takes 75 ms, so a 30 fps camera would lose more
than half its frames; at 12 threads, 38 ms, about 1 in 8. ORT's own
default is at most 4 threads, so the page takes half the logical CPUs,
at most 16 (Firefox reported 16 here, so 8 threads). With the clip's
14.7 frames a second, `dropped` (which also counts the frames fed while
the models loaded) was 92 to 197 of 456 to 497 frames fed at 4 to 12
threads, and 396 of 495 at 1 thread.

The forwarding costs little. Per call, the wait for the main thread
(`queue`) was 0.06 to 0.27 ms mean (p99 0.1 to 2.6 ms), and the return
to the worker (`back`) 0.1 ms or less at p99. The first session took 4.1
to 5.9 s to create. That includes the start of onnxruntime-web (its
worker and its 14.8 MB module); the split was not measured. The other two
took 26 to 46 ms and 63 to 93 ms.

**The display during inference.** With the proxy on, the display kept its
frames: 0 or 1 dropped of 1,783 to 2,015 per run, 3 to 5 intervals over
1.5 periods, interval p99 17.1 ms, from the model load to the end. One
run in nine (the first after a rebuild, on Firefox's own fake camera)
had 106 long intervals and 3 drops during the load. With `?proxy=0`
(onnxruntime-web on the main thread, 12 threads), the same run dropped
505 of 1,353 frames, with 313 long intervals and an interval p99 of 83.3
ms, and the camera's rate fell to 11.8 frames a second. The proxy stays
on.

**The execution provider (2026-12-14).** Where the browser gives a WebGPU
adapter, the page loads onnxruntime-web's JSEP build and runs the
embedding on WebGPU; the face models stay on the wasm execution
provider. Else, and where the WebGPU session fails, everything runs on
wasm. The panel's `inference:` line says which.

Measured in headless Chrome for Testing 159.0.8154.59 on the Linux
desktop (Intel Core i5-14500, Debian 12, kernel 6.11 Liquorix), Vulkan
through ANGLE (`--enable-unsafe-webgpu --enable-features=Vulkan
--use-vulkan=native --use-angle=vulkan --ignore-gpu-blocklist
--disable-vulkan-surface`), Mesa 22.3.6 (Vulkan 1.3.230) on two GPUs: an
AMD Radeon RX 6600 (RADV NAVI23; WebGPU says `amd rdna-2`) and the CPU's
Intel UHD Graphics 770 (ADL-S GT1, `intel gen-12lp`, chosen with
`VK_ICD_FILENAMES`). The embedding alone in a timing page, the p50 of 50
to 300 runs on a fixed input after 5 to 20 warm-up runs, in ms:

| Build and execution provider | AMD RX 6600 | Intel UHD 770 |
|---|---|---|
| wasm-only build, wasm, 10 threads | 37.1 | |
| asyncify build (`ort.webgpu.min.js`), native WebGPU | 11.0 to 12.6 | 44.8 |
| JSEP build (`ort.min.js`), WebGPU | 11.1 | 34.4 |

On WebGPU the face models were slower than on wasm (the landmarks 12 to
14 ms on the AMD GPU against 4.7 to 5.2 ms, the detector 6 against 1.5
ms; the landmarks 197 ms on the JSEP build on the Intel GPU), so they
stay on wasm. `?fep=webgpu` runs them on WebGPU; its profile shows why
they were slow there ([Operator profiles](#operator-profiles)). Without
PRelu nodes the landmarks take 13 ms there, still twice the wasm time
([The face models on WebGPU](#the-face-models-on-webgpu)). The WebGPU embedding matched the native float32 one within
1.2e-6 (largest absolute difference, 815 strips of the face clip, both
GPUs). Graph capture (`enableGraphCapture`) needs GPU-resident inputs
and outputs, which the proxy refuses; with the proxy off it ran the
embedding in 5.5 ms in the timing page, but in the demo the main thread
then dropped frames (8 long frames) and the tracker lost the face. Not
used.

**Two instances and two workers.** One instance of onnxruntime-web runs
one model at a time: its proxy matches answers to runs in order of
arrival, and its WebGPU builds yield during a run, so `ort_web.h` queues
the runs of an instance (a lane). With the embedding on the GPU, the face
models could run beside it, so the page evaluates the JSEP bundle twice:
two instances, each with its own proxy worker and WebAssembly module,
the face models on one and the embedding on the other. `ysp/eye.h`
v0.4.0's two workers then overlap a frame's embedding with the next
frame's face models ([eye.md](eye.md#decisions-the-webcam), "Threads"). With
every model on the CPU the overlap measured no faster (below), so the
wasm-only build keeps one instance.

The demo, the face clip as Chrome's fake camera (`face768_30.y4m`,
768 x 576 at 30 fps, delivered at 640 x 480), `?auto=25` (about 45 s:
the load, a 13-point calibration, 25 s of gaze), one run per row, rows
one at a time. "Laptop" is a stand-in for a 4-core laptop: the Intel GPU,
`taskset -c 0-3` and `?threads=2`. Stage times from `yeye_cam_stats_get()`,
p50 and p99 in ms; the gaze rate is the gaze phase's; load average before
and after each run:

| Machine | Configuration | Landmarks | Embedding | Total | Gaze rate | Display: long, dropped of frames | Load average |
|---|---|---|---|---|---|---|---|
| Laptop | wasm, 1 instance, 1 worker | 7.7 / 17.8 | 73.2 / 85.2 | 84.2 / 97.2 | 12.2 Hz | 1, 0 of 2,736 | 3.3 to 3.2 |
| Laptop | wasm, 2 instances, 2 workers | 16.7 / 28.0 | 83.2 / 104.2 | 101.2 / 141.2 | 12.2 Hz | 10, 0 of 2,720 | 3.2 to 3.6 |
| Laptop | WebGPU, 1 instance, 1 worker | 8.1 / 88.2 | 41.8 / 71.2 | 50.5 / 154.2 | 20.6 Hz | 92, 10 of 2,719 | 3.4 to 3.2 |
| Laptop | WebGPU, 2 instances, 2 workers (the default) | 11.5 / 24.5 | 39.1 / 52.2 | 52.2 / 75.2 | 25.3 Hz | 14, 7 of 2,833 | 4.2 to 4.3 |
| Desktop, AMD GPU | wasm, 1 instance, 1 worker | 7.0 / 13.3 | 35.5 / 45.3 | 44.0 / 55.2 | 24.4 Hz | 0, 0 of 2,716 | 2.7 to 7.1 |
| Desktop, AMD GPU | wasm, 2 instances, 2 workers | 10.9 / 19.4 | 39.5 / 54.2 | 54.2 / 72.2 | 20.6 Hz | 5, 0 of 2,720 | 7.1 to 11.2 |
| Desktop, AMD GPU | WebGPU, 1 instance, 1 worker | 7.0 / 11.1 | 14.2 / 17.8 | 21.6 / 29.3 | 30.0 Hz (the camera's) | 4, 4 of 2,762 | 11.3 to 10.3 |
| Desktop, AMD GPU | WebGPU, 2 instances, 2 workers (the default) | 9.1 / 15.4 | 15.1 / 23.3 | 24.7 / 37.4 | 30.0 Hz (the camera's) | 5, 7 of 2,775 | 10.3 to 7.1 |

The load average includes the runs' own threads (10 to 14 of
onnxruntime-web's at 10 threads); nothing else ran. With two workers the
queue (a strip's wait for the embedder) was 0.3 to 0.4 ms p50. Before
this change (the wasm-only build, one worker, `ysp/eye.h` 0.3.0) the
desktop gave 22.5 Hz with the embedding at 36.6 ms p50. On the laptop
stand-in the asyncify build's WebGPU with one instance gave 16.9 Hz
(embedding 49.3 ms p50).

On the laptop stand-in the wasm configurations match the numbers of a
user's Chrome on Windows (landmarks 20 ms mean, embedding 88 ms mean,
10 to 12 Hz). There every model shares 4 CPUs, so a second instance only
moves time from one model to the other. On the GPU the embedding leaves
the CPUs to the face models, and the overlap took the laptop stand-in from
20.6 to 25.3 Hz. The desktop is the camera's 30 Hz either way.

saccade.js 1.0.0 (its page built from the package, onnxruntime-web
1.29.0's JSEP bundle with 1 thread, MediaPipe tasks-vision 0.10.35 on its
GPU delegate, the same clip and browser): 29.9 Hz on the desktop (the
embedding on WebGPU 14.3 ms p50, the landmarks 9.0), 21.9 Hz on the laptop
stand-in (embedding 37.2 ms, landmarks 9.8; load average 3.7 to 2.2). In
Firefox 128 (wasm, 1 thread) saccade.js ran the embedding in 279 ms p50:
3.0 Hz. This page in Firefox 128 (wasm, 8 threads) followed its canvas
clip, which delivered 16.5 frames a second: 16.5 Hz with one instance,
16.0 Hz with two (load average 1.8 to 6.3).

The first load, from a local server: 1.1 to 1.3 s to download 55.4 MB on
the desktop, then 2.1 to 2.3 s from Start to the three sessions made
(with WebGPU; 1.5 to 2.0 s with wasm). On the laptop stand-in, 3.1 to 3.6
s with WebGPU, 1.1 to 1.3 s with wasm. saccade.js loaded in 0.9 s on the
laptop stand-in. The page's status line and the JSON give the first load
(`first_load`).

**The embedding model (v0.4.1, 2026-12-14).** Where the page runs the
embedding on WebGPU (the JSEP build) and the adapter has `shader-f16`, it
fetches `eye_embedding_fp16.onnx`: the same model with float16 weights
and float16 compute, a Cast after the input and before each output, so
`ysp/eye.h` binds the same float32 buffers. Elsewhere it fetches the
float32 file. `?model=fp32` or `?model=fp16` forces one. Only the chosen
file is downloaded, under the float32 file's name in MEMFS, and
`ysp/eye.h` names what it read by its hash (`eye-embedding@1.0.0+fp16`),
so the data and the panel say which model ran. `tools/eye_cam_fp16.py`
writes the file with the Python standard library and `build.sh` gets it
from `tools/vendor_eye_cam.py --web-fp16`, which pins its SHA-256; the
check against the onnx-based converter is in
[eye_cam_models.md](eye_cam_models.md#the-float16-embedding-for-webgpu).

Why float16 compute and not float16 storage: the embedding alone in a
timing page (headless Chrome 159 on the Linux desktop as above, the 815
strips of the size study twice, p50 / p99 in ms, load average 0.9 to 7.4):

| Execution provider | float32 | float16 storage (`fp16w`) | float16 compute (`fp16`) |
|---|---|---|---|
| WebGPU, Intel UHD 770 | 34.08 / 39.09 | 34.11 / 39.06 | 23.66 / 29.80 |
| WebGPU, AMD RX 6600 | 11.10 / 21.09 | 10.20 / 22.77 | 10.27 / 23.03 |
| wasm, 10 threads | 34.36 / 41.99 | 34.19 / 41.03 | 41.31 / 45.52 |
| wasm, 2 threads, laptop stand-in | 61.21 / 67.95 | 61.40 / 68.34 | 68.91 / 74.25 |

ONNX Runtime folds float16 storage's casts into float32 weights when it
makes the session, so `fp16w` runs as float32 everywhere. Float16
compute is 31 % faster on the Intel GPU, the same on the AMD GPU within
the runs' spread, and 12 to 20 % slower on the wasm execution provider,
whose kernels run in float32 between casts: so float32 stays the model
of the wasm-only build. The GPU computes in float16, so it drifts more
than the CPU: against the native float32 model, embedding max 0.012
(0.0019 on the CPU), relative L2 0.0038, `cal_weight` 0.003; on the size
study's synthetic calibrations, gaze 1.3 / 2.9 px median / p95 (`pc`,
own map) and 4.2 to 4.4 / 9.6 to 10.3 px (`time13`), against 3.1 / 8.9
and 4.4 / 14.0 px for one gray level of noise on the strips. Not
accuracy: a camera run with targets must compare the two.

The demo as in "Two instances and two workers" (the face clip as the fake
camera, `?auto=25`, two instances and two workers, the page's default),
one run per row, rows one at a time, 2026-12-14; "Desktop, Intel GPU" is
all 20 CPUs and the default threads with the Intel GPU; float16 rows marked
"auto" gave no `?model`, the page chose it. p50 / p99 in ms; load average
before and after each run (other builds ran during the later
rows, and a remote-desktop streaming server, Sunshine, ran throughout):

| Machine | Model | Landmarks | Embedding | Total | Gaze rate | Frames dropped of fed | Display: long, dropped of frames | Load average |
|---|---|---|---|---|---|---|---|---|
| Laptop | float32 | 9.3 / 19.4 | 35.7 / 45.0 | 47.1 / 66.2 | 25.3 Hz | 227 of 1,416 | 15, 6 of 2,816 | 1.1 to 1.9 |
| Laptop | float32 | 9.4 / 22.3 | 35.8 / 44.8 | 47.6 / 68.2 | 26.2 Hz | 232 of 1,421 | 7, 7 of 2,829 | 5.2 to 4.0 |
| Laptop | float16 | 7.8 / 22.2 | 27.0 / 33.3 | 35.6 / 55.2 | 30.0 Hz (the camera's) | 81 of 1,423 | 9, 5 of 2,837 | 1.7 to 2.0 |
| Laptop | float16 (auto) | 9.0 / 79.2 | 27.0 / 57.2 | 37.1 / 147.2 | 30.0 Hz | 138 of 1,429 | 69, 8 of 2,756 | 6.9 to 5.2 |
| Desktop, AMD GPU | float32 | 8.7 / 15.3 | 24.9 / 30.0 | 34.6 / 44.1 | 30.0 Hz | 50 of 1,394 | 6, 4 of 2,776 | 2.0 to 4.0 |
| Desktop, AMD GPU | float32 | 8.0 / 14.3 | 22.1 / 30.4 | 30.7 / 39.7 | 30.9 Hz | 52 of 1,395 | 6, 5 of 2,777 | 4.4 to 4.8 |
| Desktop, AMD GPU | float16 | 9.3 / 13.9 | 17.9 / 27.7 | 27.7 / 37.9 | 30.1 Hz | 50 of 1,393 | 10, 3 of 2,774 | 4.0 to 3.9 |
| Desktop, AMD GPU | float16 (auto) | 8.5 / 13.4 | 18.3 / 28.9 | 27.4 / 38.5 | 31.0 Hz | 50 of 1,396 | 5, 6 of 2,779 | 4.0 to 4.4 |
| Desktop, Intel GPU | float32: the page chose wasm (32.6 ms against 35.9 on WebGPU) | 13.5 / 31.4 | 34.4 / 54.2 | 53.2 / 79.2 | 21.6 Hz | 254 of 1,395 | 5, 5 of 2,782 | 3.9 to 9.4 |
| Desktop, Intel GPU | float16 (WebGPU) | 10.1 / 32.9 | 27.7 / 63.2 | 37.9 / 99.2 | 30.1 Hz | 135 of 1,423 | 56, 11 of 2,789 | 8.7 to 7.4 |

On the laptop stand-in, whose GPU matches a user's Chrome on Windows
(embedding 40 ms there), float16 took the gaze rate from 25 to 26 Hz to
the camera's 30 Hz. The 50 frames dropped on the desktop are the frames
fed while the models loaded. On the AMD GPU the demo's embedding took 22
to 25 ms with float32 here against 15.1 ms in the table above; why was not
found (the streaming server is one candidate). The gaze rate is the
camera's either way.

The page picks the model before the download, by the adapter alone: the
two models are 30 MB together, and timing both needs both. Where float16
is chosen and the timed runs then find wasm faster, or the WebGPU
session fails, the embedding runs float16 on wasm, 12 to 20 % slower than
float32 there; the `inference:` line shows it (`embedding wasm fp16`), and
`?model=fp32` avoids it. No GPU here needed that.

Int8 convolutions with float16 weights (`qdq8conv_fp16w`,
[eye_cam_models.md](eye_cam_models.md)) ran in 19.6 ms against 37.1 on
wasm at 10 threads (17.8 Hz against 12.2 on the laptop stand-in), within
0.032 (relative L2 0.0059), and in 91 to 93 ms on WebGPU. Its drift equals
one gray level of noise and making it needs Python's `onnxruntime`
quantizer, so it is not served.

**Isolation.** The build needs `SharedArrayBuffer` for its threads, so
the page needs cross-origin isolation. Without it, the page says so and
loads nothing: measured in headless Firefox with service workers off and
a server that sends no headers, the page fetched neither
`webcam_gaze.js` nor a model. There is no build without threads:
`ysp/eye.h`'s backend always runs a worker.

### The landmarks stage, split

`ysp/eye.h`'s `landmarks` stage starts after the detector (or at the
frame, when the face is tracked) and ends when the 478 points are in image
coordinates. It holds three parts:

1. The warp, in `ysp/eye.h`'s C code: the crop of the face's rotated
   rectangle, the resize to 256 x 256 and the scale to 0 to 1.
2. One ORT `Run` call, the landmarks session's, through `ort_web.h`.
3. The projection of the points back to the image, also in C.

`ort_web.h` times each call in parts, on two clocks that it does not mix:

| Part | From, to |
|---|---|
| `queue` | the worker's call, to the main thread's start of it |
| `JS` | the main thread's JavaScript around the run: the copy of the input, the `Tensor`, the wait for the lane (`pre`, before the run) and the copy of the outputs. With one runtime instance (the wasm-only build, `?lanes=0`) the lane wait holds the embedding's runs |
| `run` | onnxruntime-web's `session.run()`, from the call to the settled Promise: its own JavaScript, the message to its proxy worker and back, the copies there, and the model |
| `return` | the main thread's end, to the worker's return |
| `total` | the worker's call, to its return |

`ysp/eye.h` keeps the stage's times only in its histogram (`n`, the sum,
the bins), so the page cannot pair one frame's stage with that frame's
call. It uses the means: each landmarks stage holds exactly one landmarks
call, the stage's mean covers every frame since the start, and
`ort_web.h` now keeps the sum of each part over every call (not only the
newest 1,024). So:

```
outside = mean(landmarks stage) - mean(landmarks call total)
```

is the mean time of the warp and the projection, with any time the
worker's thread waited for a CPU while it ran them. The two counts are on
the panel (`n stage/calls`): they match when no record was lost
(`lost`), and they can differ by one or two while the reader thread has
not yet taken the newest frames. A percentile cannot be split this way
(the p50 of a sum is not the sum of the p50s), so the split is in means
only. The landmarks session is the second session that `ysp/eye.h` makes
(it makes them in the order of its model files), which is how
`webcam_gaze.c` finds it. No header change was needed.

With `?profile=1`, the profiler's own time is in the `run` of each call,
and the dump stalls each lane once. After the dump the panel keeps the
split from just before it (`profiled`).

### Operator profiles

`?profile=1` turns on onnxruntime-web's own profiler for each session
(the session option `enableProfiling`). onnxruntime then records one
event per node per run (`<node>_kernel_time`, with the operator type and
the execution provider) and one per run (`model_run`), on the clock of the
thread that runs the graph. `session.endProfiling()` writes the events as
JSON. onnxruntime-web 1.31.1 has no API that gives them to the page: in
its wasm build the profiler writes to standard output, which is
`console.log` in its proxy worker. So the page makes each proxy worker
itself (it wraps `Worker` for the worker that onnxruntime-web names
`ort-wasm-proxy-worker`): a short prologue that sends the profile's lines
to the page, then the runtime's own script. onnxruntime-web ignores the
extra messages. Its WebGPU kernels report their GPU time the same way
(`env.webgpu.profiling`, one line per kernel), where the adapter has
`timestamp-query`.

The page ends the profiles after 300 landmarks runs, 60 s after the models
load or at the run's end, whichever comes first, one session at a time on
its lane, so that no run of that instance is in flight. It drops the
first 10 runs of each session (the warm-up, and the page's own timed runs
of the embedding), and adds the kernel events inside each remaining run
per operator type and per node. `share` is the part of the summed
`model_run` time. The sum of the kernels is less than `model_run`: the
difference is onnxruntime's executor between the nodes. `run` minus
`model_run` is onnxruntime-web's JavaScript, its proxy worker's messages
and the copies of the input and the outputs.

**The profiler's own cost.** onnxruntime builds each kernel event's
fields (the shapes, the sizes, the thread pool's statistics as JSON)
before it reads the event's end time, so each node's time includes that
work. On the desktop below, a Reshape (no arithmetic) read 35 us, and the
landmarks run took 15.2 ms mean profiled against 6.05 ms without the
profiler. So `floor_ms` is the cheapest node's mean time in the session,
and `less_floor_ms` is an operator's time per run less one floor per call.
That is an estimate, not a measurement, and it errs high (the cheapest
node does some work too): for the landmarks it summed to 7.5 ms against
6.05 ms without the profiler. The shares (`share`) are of the profiled
time, so they favor the operators with many cheap calls. The GPU times of
WebGPU kernels come from GPU timestamps and do not include this cost.

**Measured (2026-12-15).** Linux desktop (Intel Core i5-14500, 20 logical
CPUs, Debian 12, kernel 6.11 Liquorix), headless Chrome for Testing
159.0.8154.59 with the flags of "The execution provider" above, WebGPU on
the AMD Radeon RX 6600 (`amd rdna-2`). The page's own fake camera
(`?fakecam=face768.rgb&fw=768&fh=576&fps=25`, 24.6 frames a second),
`?auto=25`, one run per row, rows one at a time. Another session's tests
ran on the machine during all rows (load average before and after each
row in the table). The page's defaults: the JSEP build, two instances,
the embedding float16 on WebGPU, the face models on wasm with 4 threads.
Stage times from `ysp/eye.h`, run times from `ort_web.h`, in ms:

| Query | Landmarks stage p50 / mean | Landmarks run p50 / mean | Outside the call | Queue | JS | Gaze rate | Load average |
|---|---|---|---|---|---|---|---|
| none | 8.6 / 8.79 | 5.99 / 6.05 | 1.76 | 0.79 | 0.19 | 25.2 Hz | 3.7 to 4.2 |
| none | 8.8 / 9.02 | 6.21 / 6.39 | 1.77 | 0.66 | 0.18 | 25.2 Hz | 8.1 to 5.9 |
| `?fthreads=2` | 13.0 / 13.43 | 10.62 / 10.51 | 2.01 | 0.71 | 0.18 | 25.2 Hz | 8.5 to 5.1 |
| `?fthreads=1` | 19.5 / 18.07 | 17.43 / 15.14 | 1.94 | 0.79 | 0.19 | 24.6 Hz | 14.7 to 8.5 |
| `?profile=1`, the 306 profiled runs | 17.8 mean | 16.64 / 15.18 | 1.70 | 0.69 | 0.17 | 24.5 Hz (the whole run) | 4.2 to 4.0 |
| `?fep=webgpu`, the PRelu file (today `?fep=webgpu&lm=prelu`) | 203.2 / 204.8 | 199.0 / 201.2 | 2.13 | 1.30 | 0.15 | 4.9 Hz | 4.7 to 4.2 |
| `?fep=webgpu&profile=1`, the PRelu file | 225.2 / 257.9 (the dump included) | 222.4 / 226.9 | 1.63 | 0.67 | 28.3 (the dump) | 4.8 Hz | 4.2 to 2.6 |

The profiler's dump stalled the face lane for 2.9 s (landmarks) and the
embedding's lane for 9.1 s. The landmarks profile (`?profile=1`, 296 runs
after the first 10, 188 nodes per run, floor 0.031 ms), ms per run:

| Operator | Calls per run | Profiled | Less the floor | Share of `model_run` |
|---|---|---|---|---|
| Conv | 71 | 6.37 | 4.19 | 45 % |
| PRelu | 69 | 3.16 | 1.03 | 22 % |
| FusedConv | 35 | 3.08 | 2.01 | 22 % |
| MaxPool | 6 | 0.36 | 0.17 | 2.5 % |
| Pad | 3 | 0.19 | 0.09 | 1.3 % |
| Transpose | 3 | 0.10 | 0.01 | 0.7 % |
| Reshape | 1 | 0.035 | 0.004 | 0.2 % |

The model has only these 7 operator types after onnxruntime's graph
optimization. 34 of its 106 convolutions are depthwise (weights of shape
C x 1 x k x k; 2.5 ms per run profiled). `model_run` was 14.17 ms of a
15.18 ms run (kernels 13.30 ms).

What the profiles show, and what they suggest:

- On wasm, each of the 69 PReLU activations is its own node after its
  convolution: onnxruntime made 35 convolutions `FusedConv` (a
  convolution with a fused add or activation), but fused no PReLU. That
  is a full extra pass over each activation tensor. A guess, not measured: MediaPipe's CPU path (TFLite
  with XNNPACK) runs the same graph with fewer passes and with kernels
  tuned for ARM NEON, while onnxruntime-web's wasm kernels use 128-bit
  WebAssembly SIMD with no ARM-specific code, so the gap would be larger
  on a phone than on this x86 desktop. A phone's profile can test that:
  if `Conv` and `FusedConv` hold most of the time there too, the kernels
  are the cost; if `PRelu` grows, the passes are.
- On WebGPU (`?fep=webgpu`), onnxruntime-web 1.31.1 has no WebGPU kernel
  for PRelu, so the 69 PReLU nodes run on the CPU (`provider` CPU in the
  profile), and each needs a copy from the GPU (`MemcpyToHost`, 2.76 ms
  each, 190 ms per run, 84 %) and back (`MemcpyFromHost`, 6.7 ms per run).
  The GPU's own time for the face models' kernels was 1.13 s over 201
  runs, about 5.6 ms per run. That is why the face models are slower on
  WebGPU than on wasm here (199 ms against 6 ms per run). A graph that
  writes PReLU as operators that have WebGPU kernels removes the copies:
  see [The face models on WebGPU](#the-face-models-on-webgpu).
- CPU contention looks like the phone's numbers. While another job's busy
  loops held most CPUs (load average 20 to 30), two runs with
  `?fthreads=1` and `?fthreads=2` gave landmarks runs of 105 and 39 ms
  p50, the time outside the call grew from 1.8 to 13 and 15 ms, and the
  queue from 0.7 to 5.5 and 6.1 ms. Those rows are not in the table.

### The face models on WebGPU

onnxruntime-web 1.31.1's WebGPU execution provider (the JSEP build) has
no kernel for PRelu, and none for Max or Min (its operator list,
`js/web/docs/webgpu-operators.md` at the release's commit 6af1a932). So
the landmark model's 69 PRelu nodes ran on the CPU, each between a copy
from the GPU and a copy back: 185 ms of a 224 ms profiled run (the
`MemcpyToHost` nodes; [Operator profiles](#operator-profiles) had 190 of
227). The detector has no PRelu.

**The rewrite.** `tools/eye_cam_convert.py --webgpu` writes the landmark
model with no PRelu node, from the same TFLite file, with the Python
standard library (as the other converters). `tools/vendor_eye_cam.py
--web-face-gpu` calls it and pins the output's SHA-256 (`c80509a4...14d1`);
`build.sh` serves it as `face_landmarks_webgpu.onnx`. For the detector the
option changes nothing (the same bytes), so the page keeps one detector
file. Of the 69 PRelu nodes:

- 35 read the output of a convolution that nothing else reads. The
  convolution gets 2C outputs, `y` and `-y` interleaved; a Relu follows
  (onnxruntime fuses it into the convolution: the profile has no Relu
  node); then a 1x1
  convolution with C groups and the weights (1, -s) gives
  `relu(y) - s * relu(-y)`, which is `prelu(y)`.
- 34 read the output of an Add (a residual block). Each becomes
  `x + (s - 1) * min(x, 0)`, `min(x, 0)` as a Clip: three elementwise
  kernels.

Each operator used (Conv, FusedConv, Relu, Clip, Mul, Add) is in that
operator list, and the binary operators broadcast the [C, 1, 1] slope.
Verbose logs of onnxruntime-web (session `logSeverityLevel` 0) placed
every node on `JsExecutionProvider`, for both face models: no other
operator falls back to the CPU.

**The forms measured.** The landmarks alone in a timing page: headless
Chrome for Testing 159.0.8154.59 on the Linux desktop (Intel Core
i5-14500, Debian 12, kernel 6.11 Liquorix, Mesa 22.3.6, the flags of "The
execution provider"), the JSEP build on the main thread, the p50 of 300
runs after 30 on the 25 frames of `face768.rgb` (square crops at 256 x 256),
2026-12-15. AMD RX 6600: each form once in each of 3 orders in one browser
session, load average 1.0 to 1.9. Intel UHD 770: each form in its own
session, twice, with the GPU's timestamps on (so all times are higher),
load average 0.8 to 2.6, most of it the runs' own threads. In ms:

| Form | Kernels a run | AMD RX 6600, p50 of each order | Intel UHD 770, p50 | Intel UHD 770, GPU time a run |
|---|---|---|---|---|
| PRelu (on the CPU, 138 copies) | 289, and 69 on the CPU | 182 to 185 (3 sessions) | | |
| Where(x >= 0, x, s * x) | 496 | 18.3, 14.8, 18.7 | 41.9, 43.3 | 23.6, 24.2 |
| Relu(x) + s * (x - Relu(x)) | 426 | 14.0, 12.4, 12.4 | 28.0, 28.1 | 14.8, 14.9 |
| Relu(x) + s * min(x, 0) | 426 | 12.3, 14.6, 14.1 | 30.3, 26.5 | 15.9, 14.7 |
| x + (s - 1) * min(x, 0) | 357 | 13.1, 13.3, 13.8 | 27.2, 23.5 | 13.9, 12.6 |
| The convolution pair, else x + (s - 1) * min(x, 0) (chosen) | 287 | 12.5, 12.8, 12.3 | 23.5, 21.0 | 13.2, 12.2 |

On the AMD GPU the four forms other than Where are within the runs'
spread; on the Intel GPU the convolution pair was the fastest in both
sessions, and its GPU time was not higher, though it doubles the work of
35 convolutions. The kernel count sets the time: the GPU's own time was
about 4.7 ms a run on the AMD GPU, the rest is onnxruntime-web's work for
each kernel and a fixed cost of each run (the detector, 86 kernels, took
6.4 ms for 1.6 ms of GPU time). Not tried: the 34 PRelu nodes after an
Add as part of the convolution pair (the Add and the next convolution
would need 2C channels; about one kernel fewer a block).

Float16 compute (the face models through `tools/eye_cam_fp16.py`, as the
embedding) moved the landmarks by up to 1.43 px (of 256) and the
detector's scores by up to 4.2 on WebGPU, against 2e-4 in float32: not
used.

**The outputs.** On the CPU (onnxruntime 1.32.0, the 25 crops), the
rewritten model's landmarks differ from the PRelu model's by at most
4.6e-5 px of the 256 px input, the face score by 1.7e-5, the third output
by 1.9e-6 (2.8e-4 px on 8 random inputs); `onnx.checker`'s full check
passes. On WebGPU (AMD) against the PRelu model on wasm: 2.1e-4 px,
2.5e-5 and 5.4e-6, the same as the PRelu model on WebGPU gave (2.1e-4 px),
so the GPU's arithmetic, not the rewrite, sets the difference. The
detector on WebGPU: 1.7e-4 (boxes) and 6.4e-4 (scores).
`tests/eye/cam_webgpu_check.py` checks the file in CI: no PRelu node, and
the outputs within 1e-3 of the PRelu model's on the clips and random
inputs.

**The page.** The same machine, AMD RX 6600 unless stated, the page's
fake camera (`?fakecam=face768.rgb&fw=768&fh=576&fps=25`, 25 frames a
second), `?auto=25`, the page's defaults otherwise (two instances, the
embedding float16 on WebGPU, the face models with 4 threads), one run per
row, rows one at a time, each started at a load average below 1.5. The
detector runs once a run (the face stays tracked), so its time is from
the timing page (p50 of 300 runs after 30). In ms:

| Machine | Query | Landmarks stage p50 / mean | Landmarks run p50 / mean | Detector, timing page p50 | MemcpyToHost a run (`?profile=1`) | Gaze rate | Load average |
|---|---|---|---|---|---|---|---|
| Desktop | `?fep=wasm` | 8.7 / 8.99 | 6.62 / 6.70 | 1.82 | (every node on the CPU) | 25.1 Hz | 1.4 to 2.7 |
| Desktop | `?fep=webgpu&lm=prelu` (before) | 195.2 / 197.2 | 191.9 / 194.3 | 6.42 | 69 (and 69 `MemcpyFromHost`) | 4.8 Hz | 1.1 to 2.3 |
| Desktop | `?fep=webgpu` (after) | 15.4 / 15.9 | 13.19 / 13.56 | 6.42 | 0 | 25.1 Hz | 1.5 to 1.4 |
| Laptop stand-in (Intel UHD 770, `taskset -c 0-3`, `?threads=2`) | `?fep=wasm` | 8.2 / 8.92 | 5.82 / 5.99 | | | 24.8 Hz | 1.4 to 1.4 |
| Laptop stand-in | `?fep=webgpu` | 20.0 / 20.98 | 16.03 / 17.44 | | | 25.2 Hz | 1.4 to 1.2 |
| 2 CPUs (`taskset -c 0-1`, `?threads=1`) | `?fep=wasm` | 12.1 / 12.82 | 9.46 / 9.80 | | | 24.8 Hz | 1.1 to 1.9 |
| 2 CPUs | `?fep=webgpu` | 15.9 / 16.51 | 13.13 / 13.42 | | | 25.2 Hz | 1.5 to 1.8 |

With `?profile=1` the rewritten model ran 288 nodes a run, all on
`JsExecutionProvider`, and the face instance's GPU time was 4.6 ms a run
(5.7 ms with PRelu). The gaze rate is the fake camera's 25 Hz in every
row but the PRelu one. On wasm the rewritten file is slower than the PRelu
file (8.2 against 6.0 ms in the timing page, 4 threads): its doubled
convolutions cost the CPU, and wasm runs PRelu as one pass. So the wasm
path keeps `face_landmarks.onnx`.

**No automatic choice.** The page times the embedding on both execution
providers at load and keeps the faster; it does not do so for the face
models. On every configuration here the face models on WebGPU are slower
than on wasm (13 to 16 ms against 6 to 9.5 ms for the landmarks, 6.4
against 1.8 ms for the detector), so no machine here can show that a
choice at load picks WebGPU where WebGPU is faster. A choice at load would
also cost each WebGPU browser the second landmarks file (3.0 MB) and about
28 timed runs, and it times each model alone, while in the demo the face
models on WebGPU share the GPU with the embedding. So `?fep=webgpu` stays
a query. If a phone's landmarks run is faster with `?fep=webgpu` than with
`?fep=wasm` (steps 1 to 5 of
[How to find where the face models' time goes](#how-to-find-where-the-face-models-time-goes)),
that phone is the case to build the choice on.

### Isolation and the service worker

A browser coarsens `performance.now()` on a page that is not cross-origin
isolated. Measured on this laptop with the self-test, the smallest step two
reads show:

| Browser | Not isolated | Isolated |
|---|---|---|
| Chrome 154 (headless and headed) | 100 us | 5 us |
| Edge 155 (headless) | not run | 5 us |
| Firefox 154 to 157 (headless) | 1 ms | 20 us |

Every frame time, onset and key stamp has that resolution. In Firefox, not
isolated, the callback intervals ran from 3.0 to 33.3 ms (p1 12.7, p99
21.7) against 15.0 to 18.1 ms isolated (headless, 600 frames each).

GitHub Pages sets no headers, so the site loads `coi-serviceworker.js`
(gzuidhof/coi-serviceworker, MIT, fetched at a pinned commit and checked by
SHA-256; its license is beside it). The service worker adds COOP and COEP
to every response from the site. Measured: with a server that sends no
headers, Chrome 154, Edge 155 and Firefox 154 pages were isolated after the
service worker's reload, with the same clock step as with real headers.
Limits:

- The first visit reloads the page once, when the service worker takes
  control.
- A browser without service workers (Firefox private windows, some
  managed profiles) runs the pages without isolation; the status line and
  the data say `coi=0`.
- Every resource must come from the site's own origin or send CORP
  headers. The demos load nothing from elsewhere.

### The page log stays off the frame path

Each `printf` of a demo reaches the page through `Module.print`. The first
log rewrote the whole box and read `scrollHeight` on every line: a forced
layout inside the frame, longer as the log grew. Measured with the four
demos in Chrome 154 (headless and headed, isolated, keys pressed by
script, the page's own `requestAnimationFrame` times during the run):

| | One print, max | All prints of a run | Intervals over 1.5 periods |
|---|---|---|---|
| Before | 3.4 to 7.6 ms | 5 to 390 ms (gallery: 167 lines) | 1 to 6 per run |
| After | 0.04 to 0.19 ms | 0.06 to 1.2 ms | 1 to 3 per run |

Now lines wait in a buffer and reach the box at most every 300 ms from
an idle callback, as one appended text node; the box keeps the newest 400
lines, shows the newest by `flex-direction: column-reverse` with no scroll
position read, and has `contain: strict`. The intervals over 1.5 periods
that remain come with the programs' own work, not with the log (next
section). No demo prints once per frame: the gallery prints a page's tile
list when the page changes, the trials one line per trial.

### Priming before the page shows the canvas

The intervals over 1.5 periods left after the log fix were named "a
trial's first frame, a gallery page's setup". The page's own
`requestAnimationFrame` times with each printed line beside them (the
same runs as above: 3 runs a demo, keys by script, isolated, Chrome 154)
place them: in headless Chrome 10 of 11 (9 runs), and in headed Chrome 9
of 14, came 50 to 400 ms after the screen's describe line, so during
setup after `yscr_open()` (making the stimuli, `ygfx_prime()`'s wait for
the GPU) and before the first frame of the loop, while the canvas showed
nothing. The gallery called no `ygfx_prime()`: in 1 of 3 headless runs
the page change that first drew new kinds took a 33 ms frame. The rest,
headed only, came during trials (tutorial: 3 in one run; dot motion: 2 in
one run).

Now each program makes and primes its stimuli (the gallery all eight
pages', the dot motion demo also the dots' first buffer upload), then calls
`web_ready()`; the page keeps the canvas hidden behind "Preparing..." until
then. Counted from the frame the page got the signal (the stage shown):

| Intervals over 1.5 periods, per run | Tutorial | Dot motion | Gallery |
|---|---|---|---|
| Before, headless, from the click | 1, 1, 2 (all setup) | 1, 1, 1 (all setup) | 2, 1, 1 (setup, one page change) |
| After, headless, from ready | 0, 0, 0 | 0, 0, 0 | 0, 0, 0 |
| Before, headed, from the click | 1, 4, 1 | 1, 3, 1 | 1, 1, 1 |
| After, headed, from ready | 0, 0, 1 | 1, 0, 0 | 0, 0, 2 |

The headed "after" ones: one 33 ms interval on the tutorial's first frame
after the signal, one 67 ms frame in a dot motion trial, and two of 32 and
29 ms in the gallery 26 s into a run with no page change; nothing in the
program's own work ran then, so they are not setup. The "after" runs drew
a larger canvas (the stage: 1280 x 860 CSS pixels) than the "before" runs
(720 x 480). Setup still blocks the page as long as before; it now happens
before the participant sees the canvas.

### Audio: what the records say

A browser reports three things about its audio output: the context's
clock (`currentTime`, frames rendered), `getOutputTimestamp()` (the
context time of the frame it says is at the output now, and the
`performance.now()` time of that), and `outputLatency` and `baseLatency`.
None of them is an observation of sound. `getOutputTimestamp()` is the
render position less the browser's own figure for the delay to the
speaker, which comes from the operating system's audio API and covers
neither a Bluetooth link's delay nor the device's own.

`ysp/audio.h` treats each `getOutputTimestamp()` as a WASAPI position
report: the stream frame at the output at a time, fitted against the
ysp_rt clock, which `performance.now()` maps to by a correlation at open.
A sound's onset is the fit's time for its first frame. On the AudioWorklet
path the stream's frame 0 is a known context frame (`currentFrame`); on
the ScriptProcessorNode path it is estimated from `playbackTime`, which
Chrome 154 gives as `currentTime` plus the buffer when the event runs, so
it is late by up to the audio device's chunk (10 ms here) or by however
long the main thread made the event wait. The tier is `YAU_TIER_WEB` (5),
confirmed or not: the browser's estimate, as a web flip record is.

So "sound minus light" on `av.html` is what the two headers believe, both
from the browser: the flip's onset (a frame callback's vsync, before the
compositor) and the click's (the browser's output figure). Its spread
says how well the two plans agree, not when light and sound arrived.
A photodiode and a microphone on an oscilloscope measure that.

Measured on the laptop of [status](status.md) (Windows 11, Realtek
speakers, WASAPI shared at 48 kHz under the browser), Chrome 154 headed,
`av.html`, 20 trials a run, 3 runs a path interleaved, in one session
under the timing guard (load 0 to 19 % at the start):

| | AudioWorklet (isolated) | ScriptProcessorNode, 2048 frames (not isolated) |
|---|---|---|
| Sound minus light, mean per run | -0.01 to +0.07 ms | -0.03 to +0.12 ms |
| Sound minus light, SD per run | 0.06 to 0.10 ms | 0.08 to 0.10 ms |
| Sound minus light, all trials | -0.26 to +0.25 ms | -0.25 to +0.28 ms |
| Render to onset (the browser's figure), median | 52 to 55 ms | 111 to 127 ms |
| `outputLatency`, `baseLatency` | 48 ms, 10 ms | 40 ms, 10 ms |
| Lead at the end (`yau_lead_ns()`) | 56 to 60 ms | 137 to 168 ms |
| Callbacks per run | 11,772 to 11,937, 128 frames each | 711 to 713 |
| Callback rhythm | bursts every 10 ms: gaps of 2 ms or more p50 10, max 11 ms; within a burst 0 or 1 ms (the worklet's clock has 1 ms steps) | p50 40 ms, p99 50 ms, max 52 ms |
| Fit of the reports: residual RMS, drift | 32 and 38 us, +3.1 and +4.8 ppm (2 runs); one run restarted its fit 8 times (7 skipped blocks) | 49 to 323 us, +4.2 to +13.0 ppm |
| Skipped blocks found (`block_moves`) | 0, 7, 0 | 0, 0, 0 |
| Trials with a late or dropped flash, a flagged sound | 0, 1 | 0, 0 |

Earlier the same session's ScriptProcessorNode runs had one callback gap
of 2.2 to 2.7 s each and 51 to 63 skipped blocks: the program opens the
sound first (in the Start tap), then the screen's settling and the shader
compiles hold the main thread for 2 s. The events that waited then ran
back to back, and their `playbackTime` no longer said where their blocks
played. In Firefox 157 the same stall put every onset 7.7 s off. The
ScriptProcessorNode build of `av_sync.c` now closes the sound and opens it
again after its setup; the table is from that build. On the AudioWorklet
path the sound runs on its own thread and the stall did not touch it.

The ScriptProcessorNode's period, 2 runs each after the fix: 1024 frames
gave sound minus light -0.19 to +0.17 ms, no skipped block, a lead of 97
to 110 ms; 512 frames gave 184 and 185 callbacks over 1.5 periods late,
26 and 28 underruns found, and onsets up to 5.6 ms off their plan. The
page asks for 2048, the margin against the frame loop's own work on the
same thread; 1024 also held here.

Firefox 157 headed, the same pages started by script (its own profile,
autoplay allowed): one AudioWorklet run in the guarded session, sound
minus light -1.27 to +0.03 ms (SD 0.32 ms), the browser's render to onset
28 ms (`outputLatency` 32 ms, `baseLatency` 0), residual RMS 517 us; two
more runs of that session never showed the page in front, so its frame
callbacks did not run. Unguarded checks (not timing claims): an
AudioWorklet run with SD 0.41 ms, and a ScriptProcessorNode run with a
mean of -1.9 ms (SD 0.32 ms) and no skipped block.

`getOutputTimestamp()` itself, read every 2 ms for 6 s:

| | Chrome 154 headed | Firefox 157 headed |
|---|---|---|
| A new pair every | 10.0 ms (the device's chunk) | 10.7 ms (512 frames) |
| `performanceTime` against a line through `contextTime`, p1 to p99 | -0.15 to +0.14 ms | -3.0 to +3.1 ms |
| The read minus `performanceTime` | 2 ms | 39 ms: `outputLatency` |
| `contextTime` | the frame at the output | `currentTime` less `outputLatency` |

Headless Chrome's pairs came every 10 ms too, but one was 34 ms off and
the first was 1 s old; the reader drops pairs more than 100 ms old.
Firefox's `contextTime` steps with its callback while `performanceTime`
follows the read, hence the spread; the reader keeps the lower envelope (a
read at most 0.5 ms later than the least late of its last 32 reads). Firefox
also stamps the pair `outputLatency` before the read, though by its own
`contextTime` that frame is at the output at the read; the reader adds
`outputLatency` back where it sees that. Both are readings of one
browser's behavior, not of sound.

### Fullscreen

The page asks for fullscreen on the stage (the canvas's parent) in the
Start tap, then runs the program. Before v0.7.2 the sound demo left
fullscreen soon after it entered it. A listener on `fullscreenchange` and a
wrapper on `document.exitFullscreen` that logged the caller's stack, in
headed Chrome 154 and Firefox 157, showed the cause in every run (Chrome:
not isolated and isolated; Firefox: isolated):

```
_emscripten_exit_fullscreen
Emscripten_SetWindowFullscreen
SDL_UpdateFullscreenMode
SDL_SetWindowFullscreen
ApplyWindowFlags
SDL_SendWindowEvent
SDL_ShowWindow
```

SDL 3.4.2's Emscripten port applies the window's flags when it shows a
new window, and its driver calls `emscripten_exit_fullscreen()` when the
document is fullscreen and the window is not flagged fullscreen. In the
other demos, `yscr_open()` makes the window inside the Start tap, before
the browser enters fullscreen, so the driver saw no fullscreen. The sound
demo opens its sound first, and the sound's open waits for callbacks
(ASYNCIFY), which lets the browser finish entering fullscreen before the
window exists. Fullscreen ended 2.2 to 3.7 s after the tap, when the
screen opened. The same call came from SDL's `visibilitychange` handler in
every demo: with a hidden state faked by script during a fullscreen run of
the tutorial, the page left fullscreen when it was shown again.

`ysp/screen.h` v0.7.2 makes `document.exitFullscreen` a no-op while SDL
makes and destroys the window, and removes SDL's `visibilitychange`
handler (BACKENDS, WEB, in the header). Checked after the change, headed,
with Fullscreen checked, on this laptop:

| Browser, page | Isolated | Not isolated |
|---|---|---|
| Chrome 154, `av.html` (both builds) | fullscreen 33 s, to the end; 20 trials | fullscreen 35 to 36 s, to the end; 20 trials (2 runs) |
| Chrome 154, tutorial, dot motion, gallery, self-test | fullscreen for the whole run (14 to 16 s, or the self-test's end) | the same |
| Firefox 157, `av.html` | fullscreen 33 to 34 s, to the end (2 runs, one after the service worker's reload) | fullscreen to the end in 4 of 4 runs |
| Firefox 157, the other four | the same as Chrome | the same as Chrome |

The faked hidden state no longer ends fullscreen. In each run the only
exit was the page's own, in `ysp.finish()`.

The browser still leaves fullscreen by its own rules: Esc, a switch of tab,
and in Firefox a switch of window. A page may ask again only from a user
gesture, so `ysp-web.js` shows "Fullscreen ended. Press a key or tap to go
back to fullscreen." over the top of the stage and asks again on the next
key down, mouse press or touch release. That key or tap stops at the page:
the program does not see it as a response. Checked by an exit from script
in Chrome 154 (a key, a mouse press, a tap in touch emulation) and Firefox
157 (a key): fullscreen came back, the program's input log did not grow,
and the next key reached the program. An Esc sent by script does not end
fullscreen in Chrome, so the real Esc was not checked.

Some runs of the ScriptProcessorNode build opened no sound ("gave no
steady callbacks within 3 s"): in Firefox 157, 2 of 6 interleaved runs, one
with fullscreen and one without, and one more run in each browser.
Fullscreen is not the cause; the cause is not known.

### Input: touch, the mouse and the DOM's time

SDL's Emscripten port stamps an event in its own handler, which runs when
the page's main thread gets to it: after the frame the program is drawing,
or after a stall. The DOM event's `timeStamp` is when the browser made the
event, for input the time the operating system gave it to the browser,
on the `performance.now()` clock. `yscr_event_input()` now takes that
time. A capture listener on the window records each keydown, keyup and
pointer event with the time its listener ran; SDL's handler for the same
event runs in the same task right after it, so the newest record of the
event's class whose listener ran just before SDL's stamp is the match.

Touch on the canvas reaches SDL as pointer events, and `ysp/input.h`
turns them into `YIN_KIND_TOUCH` presses and releases; the demos make a
press on the left or right half of the canvas a choice, so a tap, a click
and a key go through one `ysp/response.h` collector and the data file
says which (`rsp_kind`). Stamp delays are in the
[measurements](#measurements). What is not known is the delay from the
finger to the browser's event: the touch panel's scan and the operating
system's processing, often 10 to 50 ms on phones by others' reports and
never measured here.

iOS specifics the pages rely on: an AudioContext starts only from a user
gesture (the Start tap, which runs the program's audio open inside it;
a later open resumes that context; miniaudio resumes a suspended context
on the next tap); iPhone Safari has
no element fullscreen (iPad Safari has `webkitRequestFullscreen`), so the
stage covers the viewport less the safe areas instead; `touch-action:
none` and the `gesturestart` handler stop pinch zoom during a run, and the
viewport meta has `viewport-fit=cover` for `env(safe-area-inset-*)`.
None of these was checked on an iOS device here.

### Measurements

All on the laptop of [status](status.md) (Windows 11, Intel Iris Xe,
internal panel at 60 Hz), on AC.

- Chrome 154, headed, isolated, the self-test, 5 runs of 600 frames in two
  sessions: callback intervals mean 16.666 ms, SD 47 to 99 us, p1 16.51
  to 16.55 ms, p99 16.78 to 16.84 ms, max 16.83 to 17.58 ms; no dropped
  frame; period measured at open 16.668 to 16.673 ms.
- Chrome 154, headed, not isolated, 2 runs of 600 frames interleaved with
  2 isolated ones: SD 90 to 100 us, p1 16.4 to 16.5 ms, p99 16.8 to 16.9 ms
  (the 100 us clock step shows in every number); no dropped frame. The
  isolated runs between them: SD 64 to 99 us.
- Chrome 154, headed, isolated, 20 ms of busy time per frame (more than a
  period): the callbacks came 16.7 or 33.4 ms apart (mean 23.2 ms, p50
  16.72, p99 33.44). The records show it as the program's lateness
  (`LATE_TARGET`: 202 of 600 in a headless run), not as frames the browser
  dropped (0). The self-test reports both.
- Headless Chrome 154 (no panel: its frame source is a timer), 600 frames:
  mean 16.667 ms, SD 63 to 70 us; settling took 0.36 to 0.92 s.
- Input stamps (v0.7.1), the self-test, headless Chrome 154, isolated,
  under the timing guard, events sent by script. 30 key taps (60 events)
  on the desktop page: every one got the DOM's time (`dom_stamps=60/60`);
  SDL's stamp was 0.53 ms after the DOM's at the median and 352 ms after
  it at most (a key pressed while setup held the main thread). 29 taps in
  Pixel 7 emulation: `dom_stamps=29/29`; SDL's stamp 11.2 ms after the
  DOM's at the median, 18.0 ms at most. That difference is what the DOM's
  time removes from each response; the delay before the DOM's time
  remains.
- Touch path in Pixel 7 emulation (412 x 839 CSS pixels, device pixel
  ratio 2.625): taps on the canvas halves gave `left` and `right`
  responses with `rsp_kind` = `touch` in the tutorial's CSV and turned the
  gallery's pages both ways; a turn to 839 x 412 during a run scaled the
  canvas's box to 202 x 412, aspect kept, and counted one viewport change.
- Target labels in Chrome 154's device emulation (headless, Fullscreen
  off, safe-area insets set by `Emulation.setSafeAreaInsetsOverride`:
  iPhone 14 Pro 59 top and 34 bottom in portrait, 59 left and right and 21
  bottom in landscape). Distance from the bottom of the label text to the
  visible bottom edge, in CSS px, tutorial and dot motion (the gallery in
  landscape is the same):

  | Device | Before | After |
  |---|---|---|
  | Pixel 7, portrait 412 x 839 | 8 (text 16 px) | 21 (text 19 px) |
  | Pixel 7, landscape 863 x 360 | 8 | 18 (16 px) |
  | iPhone SE, portrait 320 x 568 | 8 | 16 (14 px) |
  | iPhone SE, landscape 568 x 320 | 8 | 16 (14 px) |
  | iPhone 14 Pro, portrait 393 x 660 | 42: 8 above the safe area | 54: 20 above it (18 px) |
  | iPhone 14 Pro, landscape 734 x 343 | 29: 8 above the safe area | 37: 16 above it (14 px) |

  Before, the labels sat at the stage's bottom whatever the canvas did:
  in portrait they were 150 to 280 px under the gallery's canvas, and in
  landscape they spanned the stage, not the canvas. After, they sit 28 to
  31 px under the gallery's canvas in portrait, as wide as it. With the viewport made 56 px shorter during a run (a
  toolbar), the stage, the canvas and the labels followed: 13 to 52 px
  from the new edge. Emulation has no browser toolbar, so the visual
  viewport against `100vh` on a real phone is not measured.

### Not measured

- When light appears. No photodiode has watched a web demo; the
  compositor's delay after the onset in the record is unknown on every
  browser here.
- When sound appears. No microphone or line-in has heard `av.html`; the
  browser's `outputLatency` is in every audio onset and was not checked.
- Capture. `ysp/audio.h` 0.5.0's input compiles under emcc (alone and
  duplex, both builds of `av_sync`) and has `YAU_TIER_WEB`, but no page
  has opened one. On the AudioWorklet path its callback times would come
  from `yrt_now_ns()`, which reads 0 in that scope.
- A desynchronized context, Safari, a real phone or tablet (only Chrome's
  device emulation ran), a display above 60 Hz, a second display.
- Key and touch latency from a physical key or finger. The self-test
  reports SDL's stamp against the DOM event's `timeStamp`; the runs here
  pressed keys and tapped by script only.
- The webcam page with a real camera and a real face. It ran headless
  only, in Chrome 159 and Firefox 128, on fake cameras (no face: the detector on
  each frame, 4.4 to 4.7 ms p50) and on a clip of a face drawn to a
  canvas. No gaze accuracy, no validation and no camera latency were
  measured; the calibrations fitted a still clip, so their errors (about
  440 px mean) say nothing about accuracy.
- The webcam page in Chrome on Windows (D3D12 under WebGPU), Edge,
  Safari or on a phone, and on a GPU other than the two above. The
  laptop stand-in is a desktop with 4 of its CPUs and its integrated GPU,
  not a laptop: its clocks, its power limits and its memory differ. The
  fallback when a WebGPU session fails on a device that has an adapter
  (the code path ran only where WebGPU worked or gave no adapter).
  WebNN.
- The time of the webcam page's keys and taps, and its layout on a
  touch screen. Its runs used `?auto` only.
