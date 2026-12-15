#!/bin/sh
# Builds the web demos into a static site (docs/web.md).
#
#   sh examples/web/build.sh OUTDIR
#
# Run from the repository root with emcc on PATH (emsdk 6.0.12, the
# version .github/workflows/pages.yml pins). Copies examples/web/site,
# fetches coi-serviceworker.js at a pinned commit and checks its hash,
# fetches onnxruntime-web and the eye-tracking models for webcam.html (each
# checked by its SHA-256; none is committed), and compiles each demo to
# OUTDIR/<name>.js and .wasm.
set -eu
out=${1:?usage: sh examples/web/build.sh OUTDIR}
mkdir -p "$out"
cp examples/web/site/*.html examples/web/site/*.css examples/web/site/*.js "$out/"
# The pages' icon: ysp/screen.h's window icon, which SDL gives a demo page
# once its window opens; the index opens none.
python3 tools/web_favicon.py "$out/favicon.ico"

# The service worker that makes a page cross-origin isolated where the host
# sets no headers (GitHub Pages sets none). MIT; its license goes beside it.
coi=https://raw.githubusercontent.com/gzuidhof/coi-serviceworker/7b1d2a092d0d2dd2b7270b6f12f13605de26f214
curl -fsSL -o "$out/coi-serviceworker.js" "$coi/coi-serviceworker.js"
curl -fsSL -o "$out/coi-serviceworker.LICENSE.txt" "$coi/LICENSE"
check() {
    if command -v sha256sum > /dev/null; then got=$(sha256sum "$1" | cut -d' ' -f1)
    else got=$(shasum -a 256 "$1" | cut -d' ' -f1); fi
    if [ "$got" != "$2" ]; then echo "build.sh: $1: sha256 $got, expected $2" >&2; exit 1; fi
}
check "$out/coi-serviceworker.js" e97bbac6017322d48aa54a5bc7ce473c725a4b7376ff245002e0ba71c3dcdd7e
check "$out/coi-serviceworker.LICENSE.txt" 3ee2c88cec9f3036fd4b0cba94e94485bb8b4673be7b8e0f3b1496c5baff75cb

# One build per demo without sound, no threads: those demos use no
# worker, so a threaded build buys them nothing, and the same build runs
# isolated (finer clock) and not. ASYNCIFY, not JSPI: it runs in every
# WebGL2 browser, and measured on Chrome it cost 15 to 20 us more per
# frame (docs/web.md).
common="-O2 -Wall -Wextra -Wpedantic -Wshadow -Wfloat-conversion -Werror -Iinclude
 -sUSE_SDL=3 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sASYNCIFY -sASYNCIFY_STACK_SIZE=65536
 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1MB -sENVIRONMENT=web
 -sEXPORTED_FUNCTIONS=_main,_yscr_request_abort -sEXPORTED_RUNTIME_METHODS=callMain"
flags="$common -std=c11 -DYRT_NO_THREADS"
size() { echo "$1: $(wc -c < "$out/$1.wasm") bytes wasm, $(wc -c < "$out/$1.js") bytes js"; }
for demo in tutorial:examples/web/tutorial.c rdk_staircase:examples/web/rdk_staircase.c \
            gallery:examples/gfx/gallery.c selftest:examples/web/selftest.c; do
    name=${demo%%:*}
    src=${demo#*:}
    # shellcheck disable=SC2086
    emcc $flags -o "$out/$name.js" "$src"
    size "$name"
done

# The sound demo, twice (docs/web.md, "Audio"): av_sync_mt with threads and
# miniaudio's AudioWorklet path, for a cross-origin isolated page (it needs
# SharedArrayBuffer), and av_sync without threads on miniaudio's
# ScriptProcessorNode path for every other page; the page picks one by
# crossOriginIsolated. miniaudio 0.11.25, the version ysp/audio.h pins,
# fetched and checked as CMakeLists.txt does; its EM_ASM needs -std=gnu11.
ma=$(mktemp -d)
curl -fsSL -o "$ma/miniaudio.h" https://raw.githubusercontent.com/mackron/miniaudio/0.11.25/miniaudio.h
check "$ma/miniaudio.h" ac7af4de748b7e26b777f37e01cee313a308a7296a3eb080e2906b320cc55c89
# shellcheck disable=SC2086
emcc $common -std=gnu11 -DYRT_NO_THREADS -I"$ma" -o "$out/av_sync.js" examples/web/av_sync.c
size av_sync
# shellcheck disable=SC2086
emcc $common -std=gnu11 -I"$ma" -pthread -Wno-pthreads-mem-growth -DMA_ENABLE_AUDIO_WORKLETS \
     -sAUDIO_WORKLET=1 -sWASM_WORKERS=1 -o "$out/av_sync_mt.js" examples/web/av_sync.c
size av_sync_mt
rm -rf "$ma"

# The webcam gaze demo (docs/web.md, "Inference in the browser"): one
# threaded build, as ysp/eye.h's backend always runs worker threads; a page
# that is not isolated says so and does not start. onnxruntime-web 1.31.1
# from npm, checked, and of it only the six files of two builds; its license and third-party notices at the release's commit. The
# three models from tools/vendor_eye_cam.py, which checks every download
# and every converted model, and with --web-fp16 the embedding as float16
# for pages that run it on WebGPU (faster there on an Intel GPU,
# docs/web.md), and with --web-face-gpu the landmark model without PRelu
# for pages that run the face models on WebGPU (onnxruntime-web 1.31.1's
# WebGPU runs PRelu on the CPU). --embedding fp32: the page's "fp32" model
# stays the published file that the browser runs measured. The face models have
# float16 storage from ysp/eye.h v0.5.0: in onnxruntime-web 1.31.1 (wasm,
# under Node 24) their outputs equal the float32 files' bit for bit. The
# MediaPipe (Apache-2.0) and saccade.js (MIT) licenses
# beside them. Nothing fetched here is committed.
ow=$(mktemp -d)
curl -fsSL -o "$ow/ort.tgz" https://registry.npmjs.org/onnxruntime-web/-/onnxruntime-web-1.31.1.tgz
check "$ow/ort.tgz" bdccdb9fbb9ab537247c0c734e9b1d2b1b338b4f2a09faa58f0dc1cfa27c312c
# Two of its builds: the wasm execution provider alone (ort.wasm.min.js), and
# the JSEP build (ort.min.js, whose wasm has the WebGPU and the wasm
# execution providers) for a browser with a WebGPU adapter. The JSEP build's
# WebGPU ran the embedding as fast as or faster than the asyncify build's
# (ort.webgpu.min.js) on both GPUs measured (docs/web.md).
ortfiles="ort.wasm.min.js ort-wasm-simd-threaded.mjs ort-wasm-simd-threaded.wasm
 ort.min.js ort-wasm-simd-threaded.jsep.mjs ort-wasm-simd-threaded.jsep.wasm"
# shellcheck disable=SC2086
tar -xzf "$ow/ort.tgz" -C "$ow" $(for f in $ortfiles; do printf 'package/dist/%s ' "$f"; done)
mkdir -p "$out/ort" "$out/models"
for f in $ortfiles; do cp "$ow/package/dist/$f" "$out/ort/"; done
ortgh=https://raw.githubusercontent.com/microsoft/onnxruntime/6af1a932e2286d5c58166085d24c68783033edee
curl -fsSL -o "$out/ort/LICENSE.txt" "$ortgh/LICENSE"
curl -fsSL -o "$out/ort/ThirdPartyNotices.txt" "$ortgh/ThirdPartyNotices.txt"
check "$out/ort/LICENSE.txt" 2f07c72751aed99790b8a4869cf2311df85a860b22ded05fa22803587a48922c
check "$out/ort/ThirdPartyNotices.txt" 143764b952fdb1a7c69ce653bfba74a7744d6a8a573bfb73e235fba356c83de3
python3 tools/vendor_eye_cam.py --write --no-runtime --web-fp16 --web-face-gpu --embedding fp32 --models-dir "$out/models"
curl -fsSL -o "$out/models/LICENSE-MediaPipe.txt" \
     https://raw.githubusercontent.com/google-ai-edge/mediapipe/d94719827cf7103eea9af86968f8112acfba0251/LICENSE
curl -fsSL -o "$out/models/LICENSE-saccadejs.txt" \
     https://raw.githubusercontent.com/jspsych/saccadejs/ab632f9e84177e40612a0b04f120a4396e797879/LICENSE
check "$out/models/LICENSE-MediaPipe.txt" 8707eef0533987efc5b155d64761eeb6e20793f50b9bd1a68dad1cf4719d0ed8
check "$out/models/LICENSE-saccadejs.txt" abd99bee1e55c8a3929d214ee696a0f41b235967533cf29e97e6e5e69a7a1d9f
cat > "$out/models/README.txt" <<'EOF'
The models of webcam.html (ysp/eye.h's webcam backend; docs/eye.md, "How-to:
get the runtime and the models"), written by tools/vendor_eye_cam.py:

face_detector.onnx, face_landmarks.onnx: MediaPipe face_landmarker.task
  (float16, version 1), converted to ONNX by tools/eye_cam_convert.py,
  the float16 weights kept as float16 behind a Cast. Apache-2.0, Google:
  LICENSE-MediaPipe.txt.
face_landmarks_webgpu.onnx: the same landmark model converted by
  tools/eye_cam_convert.py --webgpu, with each PRelu written as other
  operators: a modified copy, Apache-2.0 as above. The page loads it where
  the face models run on WebGPU.
eye_embedding.onnx: saccade.js eye-embedding 1.0.0. MIT, Josh de Leeuw and
  saccade.js contributors (the repository's license, which covers the
  file): LICENSE-saccadejs.txt.
eye_embedding_fp16.onnx: the same model with float16 weights and float16
  compute, written from eye_embedding.onnx (SHA-256 5a1a111e...c73a) by
  tools/eye_cam_fp16.py: a modified copy, MIT as above. The page loads it
  where the embedding runs on WebGPU.
EOF
rm -rf "$ow"
# shellcheck disable=SC2086
emcc $common -std=gnu11 -pthread -Wno-pthreads-mem-growth -sPTHREAD_POOL_SIZE=7 -sINITIAL_MEMORY=128MB \
     -sFORCE_FILESYSTEM=1 -sEXPORTED_FUNCTIONS=_main,_yscr_request_abort,_web_cam_frame,_wort_done \
     -sEXPORTED_RUNTIME_METHODS=callMain,FS -o "$out/webcam_gaze.js" examples/web/webcam_gaze.c
size webcam_gaze
