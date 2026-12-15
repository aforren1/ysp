# Webcam models: size, speed and drift

This document is about the files that `ysp/eye.h`'s webcam backend
(`YEYE_BACKEND_WEBCAM`) needs at run time: three ONNX models and ONNX
Runtime. It explains where their bytes are, which smaller variants exist,
what each variant costs in time and in output drift, and how the files can
be shipped. It is explanation and reference (Diataxis). The backend itself
is in [eye.md](eye.md#the-webcam-backend).

`ysp/eye.h` v0.5.0 applies items 1 to 3 of the recommendations and the
bundle of item 4 ("Applied in eye.h v0.5.0"). Two variants are served:
`fp16w` (float16 storage, the default from v0.5.0) and `fp16`, to
browsers that run the embedding on WebGPU ("The float16 embedding for
WebGPU", below). The web demo also serves a landmark model without PRelu
nodes to browsers that run the face models on WebGPU ("The landmarks
without PRelu for WebGPU", below).

## Summary

| Change | Bytes of the three models | gzip | Embedding time | Drift | Risk |
|---|---|---|---|---|---|
| Today | 25,868,193 | 22,187,550 | 19.6 ms | (reference) | |
| Weights stored as float16 (all three models) | 13,053,451 | 11,903,889 | 19.5 ms | face models bit-exact; gaze 0.1 px median | Low |
| Also the embedding's convolutions as static INT8 (QDQ) | 10,430,238 | 9,434,586 | 8.6 ms | gaze 3.7 to 5.6 px median, the same as 1 gray level of noise | Medium: needs a camera run |

The runtime: a minimal ONNX Runtime with only these models' operators
(`Release`) is 7,150,232 bytes against 34,824,680 (Linux x64), as fast,
with outputs equal bit for bit, and eye.h loads it unchanged. It needs
ORT format models and a build per platform and per model set.

Times are the embedding model alone, median per frame, 2 intra-op
threads, on an i5-14500 P-core pair. Gaze drift is on a synthetic
calibration, not gaze accuracy: see "Gaze drift".

## Conditions

- Machine: the Linux desktop, Intel Core i5-14500 (6 P-cores with 2
  threads each, 8 E-cores), Debian 12, kernel 6.11 Liquorix, gcc 12.2.
- Runtime: ONNX Runtime 1.32.0, the release archive's
  `libonnxruntime.so` (the one `tools/vendor_eye_cam.py` vendors).
- Session settings: those of `yeye__ort_session()` in `ysp/eye.h`:
  2 intra-op threads, 1 inter-op thread, sequential execution, graph
  optimization level 99 (all), no spinning. The times come from
  `tools/eye_cam_shrink/cam_run.c`, which calls eye.h's own
  `yeye__cam_net_open()`, `yeye__cam_embed()` and `yeye__cam_frame()`, so
  the time is what the backend's worker sees. Each run is pinned with
  `taskset -c 2,4` (two P-cores, one thread of each).
- Load: other agents ran builds and browser tests on the machine. The
  load average (1 minute) is given for each timed run. The timed process
  itself adds about 2 to it. Runs at a load of 1.1 to 2.2 (3 runs of each
  main variant, interleaved) agree within 0.1 ms in the median; all `fp32`
  runs of the day lie within 19.46 to 19.77 ms.
- Tools: Python 3.12.14; onnx 1.23.2; onnxruntime 1.32.0 (its
  `quantization` and `transformers.float16` modules); onnxconverter-common
  1.16.0; onnx-ir 1.2.0; numpy 2.5.5; brotli 1.2.1; flatbuffers 26.12.11.
  None of these is a dependency of a header.
- Data: no camera and no gaze labels. The input is the Wikimedia clip that
  `tools/vendor_eye_cam.py --test-data` fetches (the first 2,000,000 bytes,
  384 x 288, 25 fps), decoded whole by ffmpeg: 823 frames (32.9 s), not
  only the 3 s the tests use. eye.h's pipeline with the float32 models
  (VIDEO mode) gives a face and a strip in 815 of them. These 815 strips
  (144 x 36 bytes each) are the fixed input of every embedding variant.
  The person speaks to the camera, moves the head and looks around a
  little. The strips do not cover a range of gaze targets.

## The embedding model

### Where the bytes are

`eye_embedding.onnx` (saccade.js 1.0.0, tf2onnx 1.16.1, opset 17) is
20,626,568 bytes. Its initializers are 20,528,756 bytes: 5,132,099 float32
parameters. The graph (289 nodes, names, shapes) is the other 97,812
bytes (0.5 %). No initializer is unused.

The model is a hybrid CNN and transformer: a stem, three convolution
stages (3 x 3 convolutions with 64, 128 and 256 channels, max pooling
between them), then four transformer blocks of width 256 (attention and an
MLP of 512) on the tokens of the last stage, then attention pooling, a
dense layer of 128 (`tanh`), and a 1-unit `sigmoid` head for `cal_weight`.

| Block | Bytes | Share |
|---|---|---|
| Stage 3 convolutions (3 of 256 x 256 x 3 x 3, 1 of 256 x 128 x 3 x 3) | 8,388,608 | 40.9 % |
| Transformer attention (4 blocks, 4 matrices of 256 x 256 each) | 4,210,688 | 20.5 % |
| Transformer MLP (4 blocks, 256 x 512 and 512 x 256) | 4,206,592 | 20.5 % |
| Stage 2 convolutions | 2,097,152 | 10.2 % |
| Attention pooling | 789,504 | 3.8 % |
| Stage 1 convolutions | 589,824 | 2.9 % |
| Dense 128, `cal_weight`, layer norms, others | 246,388 | 1.2 % |

By operator: `Conv` 54.0 %, `Gemm` 27.5 %, `MatMul` 17.9 %. The 128-value
output does not need 20 MB; the backbone does. The input is small (36 x
144), so the last stage's 256-channel convolutions hold many weights but
run on few pixels. A smaller model needs retraining (saccade.js's work,
not ours); everything below keeps the architecture and changes only how
the weights are stored or computed.

### Graph optimization does not reduce the size

| File | Bytes | gzip |
|---|---|---|
| The float32 model | 20,626,568 | 19,034,803 |
| ONNX Runtime's offline optimized model, level basic | 20,626,568 | 19,034,803 |
| The same, level extended | 20,626,418 | 19,034,695 |
| The float16-storage model (below), optimized offline, basic | 20,626,094 | 11,813,157 |

Constant folding has nothing to fold in the float32 model, and there are
no unused initializers to remove. On a float16-storage model it does
harm: it folds each `Cast` into a float32 initializer and doubles the
file again. ONNX Runtime does that folding anyway when it loads the
session. So ship the unoptimized file and let the runtime optimize it.

### Variants

Each variant keeps float32 inputs and outputs, so eye.h binds the same
buffers. Made by `tools/eye_cam_shrink/shrink.py variants` and `extra`.

| Variant | What changes |
|---|---|
| `fp32` | The published model |
| `fp16w` | Every float32 weight stored as float16, behind a `Cast` to float32. ONNX Runtime folds the casts at load; the compute stays float32 |
| `fp16` | Float16 weights and float16 compute (`onnxruntime.transformers.float16`, inputs and outputs kept float32). onnxconverter-common 1.16.0's converter made a graph that does not load (a `Gemm` with a float32 and a float16 input) |
| `dyn8` | Dynamic INT8 (`quantize_dynamic`, int8 weights): `Conv` becomes `ConvInteger`, `MatMul` becomes `MatMulInteger` |
| `dyn8mm` | Dynamic INT8 of `MatMul` only |
| `qdq8` | Static INT8 in QDQ format, every `Conv`, `MatMul` and `Gemm`: per-channel int8 weights, uint8 activations, MinMax calibration on 204 strips (every second strip of the clip's first 40 %), biases left float (with int32 biases the quantizer fails on a `Gemm` after the `com.microsoft` `Gelu`) |
| `qdq8conv` | The same, `Conv` only |
| `w8dq` | Weight-only INT8: every `Conv`, `MatMul` and `Gemm` weight as int8 with a per-channel scale, behind `DequantizeLinear`; activations float32. ONNX Runtime keeps the `DequantizeLinear` nodes (for its QDQ fusions), so the weights are dequantized on every run |
| `nb4`, `nb8` | Weight-only `MatMulNBits` (4 or 8 bits, block 32, symmetric) on every fully connected weight (`Gemm` first rewritten as `MatMul` and `Add`, because the quantizer takes only `MatMul`). Convolutions stay float32: ONNX Runtime has no weight-only path for `Conv` |
| `nb4_fp16w`, `nb8_fp16w` | `nb4` or `nb8`, and the convolution weights stored as float16 |
| `qdq8conv_fp16w` | `qdq8conv`, and the fully connected weights stored as float16 |
| `qdq8conv_nb8`, `qdq8conv_nb4` | `qdq8conv`, and `MatMulNBits` on the fully connected weights |

### Size and time

Time: `cam_run strips`, 815 strips per run, one warm-up run before the
clock. Where 3 runs are given, they are interleaved round-robin with the
other main variants; the medians are per run.

| Variant | Bytes | gzip -9 | brotli 11 | ms median | ms p99 | Runs, load |
|---|---|---|---|---|---|---|
| `fp32` | 20,626,568 | 19,034,803 | 18,776,185 | 19.59, 19.56, 19.60 | 20.4 to 22.0 | 3, 1.1 to 2.1 |
| `fp16w` | 10,398,528 | 9,439,806 | 8,959,486 | 19.48, 19.48, 19.50 | 20.3 to 20.5 | 3, 1.4 to 2.1 |
| `fp16` | 10,388,312 | 9,440,644 | 8,959,995 | 20.80 | 21.4 | 1, 1.3 to 1.5 |
| `dyn8` | 5,469,473 | 4,540,287 | 4,482,642 | 62.62 | 66.7 | 1, 2.5 to 2.9 |
| `dyn8mm` | 13,736,302 | 12,493,627 | 12,319,082 | 18.76 | 19.7 | 1, 1.5 to 1.6 |
| `qdq8` | 5,679,766 | 4,914,835 | 4,848,014 | 8.89 | 15.7 | 1, 2.5 |
| `qdq8conv` | 12,418,702 | 11,317,584 | 11,174,812 | 8.75 | 9.9 | 1, 1.6 |
| `w8dq` | 5,412,491 | 4,967,840 | 4,909,642 | 24.94 | 33.0 | 1, 2.3 to 2.9 |
| `nb4` | 12,786,897 | 11,833,213 | 11,649,884 | 20.11 | 33.1 | 1, 1.6 to 2.4 |
| `nb4_fp16w` | 7,067,114 | 6,443,606 | 6,145,446 | 19.52 | 20.5 | 1, 2.4 to 2.5 |
| `nb8` | 13,950,226 | 12,975,418 | 12,790,616 | 21.51 | 27.7 | 1, 2.4 to 3.9 |
| `nb8_fp16w` | 8,230,443 | 7,584,355 | 7,286,298 | 20.77, 20.71, 20.66 | 21.9 to 24.0 | 3, 1.6 to 2.2 |
| `qdq8conv_fp16w` | 7,775,315 | 6,970,503 | 6,714,209 | 8.60, 8.67, 8.63 | 9.2 to 9.6 | 3, 1.6 to 2.1 |
| `qdq8conv_nb8` | 5,742,360 | 5,255,777 | 5,269,898 | 9.67, 9.73, 9.64 | 10.2 to 11.8 | 3, 1.6 to 2.1 |
| `qdq8conv_nb4` | 4,579,031 | 4,113,315 | 4,048,188 | 8.86 | 9.4 | 1, 2.2 |

With 1 intra-op thread (`taskset -c 2`, load 2.0 to 2.6): `fp32` 35.85 ms
(p99 37.1), `qdq8conv_fp16w` 14.16 ms (p99 15.0). docs/eye.md gives 36.1
ms for `fp32` with 1 thread.

What the times say:

- The convolutions take most of the time. Quantizing them alone
  (`qdq8conv`) gives almost the whole speed-up of `qdq8` (8.75 against
  8.89 ms); quantizing the transformer too adds drift, not speed.
- Dynamic INT8 is 3.2 times slower here (`ConvInteger` and the run-time
  quantization of activations). Weight-only INT8 through
  `DequantizeLinear` is 27 % slower (the dequantization per run).
  `MatMulNBits` neither helps nor hurts the time: the fully connected
  layers are a small part of it.
- Float16 compute is not faster on this CPU (no AVX512-FP16): ONNX
  Runtime inserts casts and runs float32 kernels.
- float32 weights compress poorly (gzip saves 8 %), so storage precision,
  not compression, sets the download size.

### Embedding drift

Against the float32 model on the 815 strips. Max abs: the largest
difference of any of the 128 values over all strips (the values lie in
-1 to 1, the output of `tanh`). Relative L2: |e - e_ref| / |e_ref| per
strip, then the mean; docs/eye.md reports the same measure for strips
from MediaPipe's landmarks against ours (mean 0.002, max 0.089).

| Variant | Embedding max abs | Cosine, min | Relative L2, mean | `cal_weight` max abs |
|---|---|---|---|---|
| `fp16w` | 0.0013 | 1.000000 | 0.0004 | 0.00016 |
| `fp16` | 0.0019 | 1.000000 | 0.0006 | 0.00043 |
| `nb8` | 0.0122 | 0.999975 | 0.0066 | 0.0012 |
| `nb8_fp16w` | 0.0121 | 0.999974 | 0.0067 | 0.0014 |
| `qdq8conv` | 0.0301 | 0.999845 | 0.0059 | 0.0035 |
| `qdq8conv_fp16w` | 0.0303 | 0.999845 | 0.0059 | 0.0035 |
| `qdq8conv_nb8` | 0.0349 | 0.999819 | 0.0087 | 0.0043 |
| `w8dq` | 0.0535 | 0.999778 | 0.0158 | 0.0127 |
| `dyn8mm` | 0.0648 | 0.999606 | 0.0225 | 0.0168 |
| `dyn8` | 0.0594 | 0.999561 | 0.0233 | 0.0122 |
| `qdq8` | 0.121 | 0.998564 | 0.0411 | 0.0267 |
| `nb4`, `nb4_fp16w` | 0.218 | 0.993185 | 0.1107 | 0.013 |
| `qdq8conv_nb4` | 0.221 | 0.993184 | 0.1104 | 0.0126 |
| Yardstick: float32 model, strips + uniform noise of -1, 0 or +1 gray level | 0.0537 | 0.999705 | 0.0038 | 0.0046 |
| Yardstick: float32 model, strips + Gaussian noise, sigma 2 gray levels | 0.115 | 0.997980 | 0.0099 | 0.0091 |

The yardsticks put the drift on the scale of the input: a camera's
frame-to-frame noise is at least a gray level. The noise is added to the
finished strip (after CLAHE), so it is a scale, not a camera model.

### Gaze drift

The clip has no gaze labels. So the ridge is fitted on synthetic targets,
and the result is the difference in gaze between two models, not gaze
error. It says how far a variant moves the output of a calibrated map; it
does not say whether either model is accurate.

The fit is eye.h's: every frame a row, `cal_weight` as the row weight
(rescaled to mean 1 per eye.h's `yeye__cam_row_weights()`), targets
centered on 0.5, lambda 3, solved in double (`shrink.py`, `ridge()`). Gaze
is in pixels of a 1920 x 1080 screen. Two synthetic target sets:

- `time13`: the 815 frames, in time order, cut into 13 runs, each run
  given one of saccade.js's 13 calibration targets, as a calibration
  orders them. The embedding does not follow these targets, so the map has
  a high gain and fits noise (residual median 532 px). It is a worst case
  for the sensitivity to small embedding changes.
- `pc`: the reference embeddings' first two principal components, scaled
  so that the frames span 5 % to 95 % of the screen. The targets are a
  linear function of the embedding (residual median 3 px), so the map's
  gain is the lowest that spans the screen with this data.

Two ways to use the map:

- Reference map: fitted on the float32 embeddings, applied to the
  variant's embeddings. This is the brief's question; it also shows a
  map kept across a model change.
- Own map: each model fitted on its own embeddings of the even frames,
  compared on the odd frames. This is what a deployment does: the same
  model calibrates and tracks.

Median / p95 / max of |gaze_variant - gaze_float32| in px:

| Variant | `pc`, own map | `pc`, reference map | `time13`, own map | `time13`, reference map |
|---|---|---|---|---|
| `fp16w` | 0.1 / 0.2 / 0.4 | 0.3 / 0.5 / 0.7 | 0.1 / 0.3 / 0.5 | 0.5 / 0.8 / 1.1 |
| `fp16` | 0.2 / 0.4 / 0.7 | 0.3 / 0.6 / 1.0 | 0.5 / 1.3 / 2.5 | 0.8 / 1.7 / 3.1 |
| `nb8` | 0.1 / 0.4 / 0.8 | 0.8 / 1.2 / 1.7 | 0.4 / 1.3 / 2.6 | 7.8 / 9.7 / 11.4 |
| `nb8_fp16w` | 0.1 / 0.4 / 1.2 | 1.0 / 1.4 / 1.9 | 0.4 / 1.4 / 2.6 | 7.9 / 9.8 / 12.0 |
| `qdq8conv` | 3.7 / 11.2 / 23.4 | 5.1 / 13.2 / 32.4 | 5.6 / 16.3 / 46.6 | 11.3 / 24.5 / 41.7 |
| `qdq8conv_fp16w` | 3.7 / 11.2 / 23.4 | 5.1 / 13.2 / 32.4 | 5.6 / 16.3 / 46.6 | 10.7 / 24.1 / 42.1 |
| `qdq8conv_nb8` | 3.7 / 11.2 / 23.1 | 4.8 / 13.5 / 32.9 | 5.5 / 16.6 / 46.7 | 16.3 / 30.5 / 46.4 |
| `w8dq` | 4.7 / 9.8 / 18.6 | 5.0 / 10.5 / 20.7 | 17.0 / 41.8 / 70.5 | 19.2 / 45.6 / 68.2 |
| `dyn8mm` | 7.3 / 15.2 / 19.7 | 7.4 / 15.9 / 23.9 | 27.6 / 63.0 / 117.3 | 28.7 / 72.6 / 142.0 |
| `dyn8` | 7.7 / 16.4 / 30.7 | 9.3 / 19.3 / 39.1 | 25.2 / 65.8 / 120.4 | 28.8 / 70.3 / 136.5 |
| `qdq8` | 14.0 / 28.8 / 48.3 | 15.3 / 33.1 / 64.8 | 46.8 / 111.6 / 237.8 | 53.6 / 126.1 / 227.3 |
| `nb4` | 2.0 / 6.3 / 14.1 | 21.7 / 27.5 / 36.8 | 6.5 / 21.4 / 41.1 | 150.4 / 192.0 / 225.2 |
| `qdq8conv_nb4` | 4.4 / 12.9 / 32.1 | 20.3 / 29.4 / 46.1 | 9.2 / 25.6 / 72.0 | 141.3 / 182.7 / 269.5 |
| Yardstick: noise of 1 gray level | 3.1 / 8.9 / 42.0 | 3.0 / 9.3 / 42.7 | 4.4 / 14.0 / 57.2 | 4.5 / 14.3 / 57.3 |
| Yardstick: noise of sigma 2 levels | 7.5 / 25.2 / 67.4 | 7.8 / 25.6 / 81.9 | 12.1 / 30.9 / 90.3 | 13.1 / 39.0 / 101.8 |
| Scale: the float32 model's gaze change from one frame to the next | 81.6 median (`pc`) | | 106.8 median (`time13`) | |

What the drift says:

- Float16 storage moves gaze by 0.1 to 0.5 px median and at most 1.2 px:
  a tenth of what 1 gray level of noise does.
- `qdq8conv` moves gaze about as much as 1 gray level of noise on every
  pixel (median 3.7 against 3.1 px, `pc`), and less than sigma-2 noise.
  Real cameras have more noise than that, and the strip's CLAHE amplifies
  it. Whether this changes accuracy needs a camera run with targets.
- 4-bit weights shift the embedding as a whole (relative L2 0.11): a map
  fitted on float32 embeddings is off by 150 px median. Recalibrating with
  the same model removes most of it (6.5 px), but the shift is too large
  to accept without a camera run. 8 bits do not have this problem.
- Full static INT8 (`qdq8`) and dynamic INT8 drift more than sigma-2
  noise; the transformer does not take 8 bits well with MinMax
  calibration on this data.

## The face models

`tools/eye_cam_convert.py` writes the MediaPipe models (float16 in
`face_landmarker.task`) as float32 initializers: a `DEQUANTIZE` of a
float16 constant becomes the float32 constant. So every float32 weight
holds an exact float16 value, and the file is twice the size it needs. The
same weights stored as float16 behind a `Cast` (`fp16w`) are bit-exact:
`shrink.py` checks that every value converts back unchanged, and the
outputs on 204 real face crops and 16 random inputs are equal bit for bit.

Times: the whole pipeline (`cam_run frames`, 823 frames, one run per
variant; landmark variants in VIDEO mode, detector variants in IMAGE mode
so the detector runs on every frame). The machine's load was 2.7 to 4.9
(another agent's browser tests), so the p99 values are noisy; the medians
of `fp32` and `fp16w` match the reference runs at a load of 0.3 to 1.0
(landmarks 8.4 ms, detector 1.25 to 1.33 ms).

Drift: the raw model outputs on the input tensors of 204 frames (every
fourth frame, IMAGE mode, as eye.h builds them), against the float32
model; landmarks in px of the 256 px input, as docs/eye.md reports the
conversion's error (6.3e-4 px). Then the whole pipeline: landmarks in px
of the 384 px frame, and the embedding's relative L2.

Landmarks (`face_landmarks.onnx`):

| Variant | Bytes | gzip -9 | brotli 11 | ms median (p99) | Landmarks, px of 256: mean / p99 / max | Pipeline: landmarks px of 384, mean / max; embedding rel L2 mean |
|---|---|---|---|---|---|---|
| `fp32` | 4,826,917 | 2,903,086 | 2,375,603 | 8.37 (8.85) | | |
| `fp16w` | 2,439,435 | 2,270,035 | 2,151,517 | 8.44 (10.35) | 0 (bit-exact) | 0 / 0; 0 |
| `fp16` (compute) | 2,433,057 | 2,268,331 | 2,151,511 | 9.12 (11.86) | 0.032 / 0.070 / 0.088 | 0.019 / 0.89; 0.0026 |
| `w8dq` | 1,352,452 | 1,045,231 | 928,735 | 8.75 (14.59) | 0.98 / 2.79 / 12.0 | 0.49 / 3.1; 0.044 |
| `dyn8` | 1,345,546 | 684,831 | 525,529 | 23.18 (27.39) | 11.5 / 36.0 / 105 | 4.8 / 50; 0.30 |

Detector (`face_detector.onnx`):

| Variant | Bytes | gzip -9 | brotli 11 | ms median (p99) | Best anchor's box and keypoints, px of 128: max | Pipeline (IMAGE mode): landmarks px of 384, mean / max |
|---|---|---|---|---|---|---|
| `fp32` | 414,708 | 249,661 | 206,526 | 1.35 (1.86) | | |
| `fp16w` | 215,488 | 194,048 | 183,274 | 1.44 (2.15) | 0 (bit-exact) | 0 / 0 |
| `fp16` (compute) | 215,235 | 193,814 | 183,366 | 1.36 (1.48) | 0.0078 | 0.0064 / 0.10 |
| `w8dq` | 157,987 | 125,029 | 112,727 | 1.48 (1.55) | 0.40 | 0.15 / 2.1 |
| `dyn8` | 146,036 | 87,106 | 78,198 | 6.67 (6.96) | 3.7 (the best anchor changed in 16 of 204 frames) | 0.36 / 3.6 |

The float32 face models compress well (gzip saves 40 %) because their low
13 mantissa bits are zero; float16 storage still saves 22 % after gzip
and 50 % before. Quantizing the face models is not worth it: the
landmarks move by about a pixel (`w8dq`), 1,500 times the conversion's
error, for 1.1 MB, and the strip follows the landmarks. Float16 storage
loses nothing.

## The runtime

### ONNX Runtime 1.32.0 as released

| Platform | File | Bytes | gzip -9 | Source |
|---|---|---|---|---|
| Linux x64 | `libonnxruntime.so.1.32.0` (stripped) | 34,824,680 | 13,108,653 | release archive (13,425,244 bytes) |
| Windows x64 | `onnxruntime.dll` | 20,602,168 | 7,019,906 (deflate, in the zip) | release archive (96,945,131 bytes; 460 MB of it is the `.pdb`) |
| macOS arm64 | `libonnxruntime.1.32.0.dylib` | 47,589,736 | 13,423,841 | release archive (38,721,388 bytes) |
| Linux x64, PyPI | `onnxruntime/capi/libonnxruntime.so.1.32.0` in `onnxruntime-1.32.0-cp312-cp312-manylinux_2_28_x86_64.whl` (27,780,211 bytes) | 34,824,680 | | another build (SHA-256 `6c1585d1...638f`, the archive's is `4213d6d8...52fc`) |

The Windows member sizes come from the archive's central directory (read
with HTTP range requests); the macOS archive was downloaded and listed.
The PyPI wheel's `libonnxruntime.so` loads in eye.h: `cam_run strips` with
it gives embeddings equal bit for bit to the archive's library's on 10
strips. A Python package can therefore depend on `onnxruntime` from PyPI
and pass that file as `lib_path`, instead of shipping or downloading the
library itself. The wheel also holds the Python bindings (36.6 MB
unpacked), which a C program does not need.

### A reduced-operator build

ONNX Runtime can be built with only the kernels that given models use
(`--include_ops_by_config`), only the types they use
(`--enable_reduced_operator_type_support`), and without the ONNX model
loader and the graph optimizers (`--minimal_build`). Such a build loads
only ORT format models (a FlatBuffers file that
`python -m onnxruntime.tools.convert_onnx_models_to_ort` writes from the
ONNX file, with the optimizations applied before it is saved).

This was built and run on the Linux desktop
(`tools/eye_cam_shrink/build_ort_minimal.sh`): ONNX Runtime v1.32.0
(commit `fab30a46`), `--minimal_build --disable_ml_ops --disable_rtti
--include_ops_by_config --enable_reduced_operator_type_support
--build_shared_lib`, cmake 3.31.6 and ninja 1.13.0 from PyPI (the system's
cmake 3.25 is older than the 3.28 the build needs), gcc 12.2. The
operator list came from the float32 models and the `fp16w` and
`qdq8conv_fp16w` variants together (31 operator entries by opset in 3 domains, among them
`QLinearConv` and the NCHWc layout operators that the amd64 conversion
writes). Exceptions stay on: with `--disable_exceptions`, a model that
does not load calls `abort()` instead of returning a status to eye.h.

| Library | Bytes (stripped) | gzip -9 |
|---|---|---|
| Release archive, full | 34,824,680 | 13,108,653 |
| Minimal, reduced operators, `Release` | 7,150,232 | 3,234,236 |
| Minimal, reduced operators, `MinSizeRel` | 4,721,432 | 2,158,798 |

Speed and outputs (embedding: 815 strips, 2 runs each, interleaved,
2 threads on CPUs 2 and 4, load 2.7 to 5.8 and falling after the build):

| Library and models | Embedding ms median | Outputs against the full runtime |
|---|---|---|
| Full, `fp32` ONNX | 19.60, 19.77 | |
| Minimal `Release`, `fp32` as ORT format | 19.73, 19.72 | Equal bit for bit (815 strips) |
| Minimal `MinSizeRel`, `fp32` as ORT format | 23.98, 23.75 (22 % slower) | Equal bit for bit |
| Full, `qdq8conv_fp16w` ONNX | 8.74, 8.68 | |
| Minimal `Release`, the same as ORT format | 8.57, 8.60 | Equal bit for bit |
| Minimal `MinSizeRel`, the same as ORT format | 18.77, 19.12 (2.2 times slower) | (not compared) |

The whole pipeline (823 frames, VIDEO mode) with the minimal `Release`
library and the three float32 models in ORT format: landmarks 8.35 ms,
detector 1.24 ms, embedding 19.60 ms median (full runtime: 8.40, 1.32,
19.77 ms), and landmarks, strips and embeddings equal bit for bit to the
full runtime's on every frame.

What the build means for eye.h:

- **No code change is needed.** The library exports the same
  `OrtGetApiBase` (and `OrtSessionOptionsAppendExecutionProvider_CPU`),
  and the `OrtApi` table has every slot; eye.h's load, session options
  (graph optimization level 99 included), `CreateSessionFromArray`,
  tensors, `Run` and the releases all ran. `CreateSessionFromArray` tells
  the format from the bytes, so ORT format files work under eye.h's
  `.onnx` names. A name change (`.ort`) is cleaner, but it is not needed
  to run.
- An ONNX file is refused with a status, not a crash: "ONNX format model
  is not supported in this build." eye.h reports it as a failed connect.
- The library runs only the listed operators and types. Another model,
  or another variant of these, needs another build, so the library and
  the models must ship together, as one bundle.
- The ORT format conversion applies the optimizations before it saves,
  and constant folding turns float16 storage back into float32: the
  `qdq8conv_fp16w` set is 18,183,624 bytes as ORT format against
  10,430,238 as ONNX. The folded weights hold float16 values, so they
  compress well: 11,359,297 bytes gzip against 9,434,586. Today's float32
  set is 26,348,920 bytes (22,292,205 gzip) as ORT format.
- Use `Release`, not `MinSizeRel`: the 2.4 MB it saves costs 22 % to
  120 % of the embedding's time.
- Build cost on this machine: the source 834 MB (shallow clone), the
  build tree 1.3 GB for both configurations, 564 s (`MinSizeRel`) and
  616 s (`Release`) on the 8 E-cores at `nice 19` while other agents used
  the P-cores. The dependencies (protobuf, abseil, onnx and others) are
  downloaded by CMake at configure time.
- Windows and macOS were not built. Estimate, not measured: if the
  reduced build keeps the same share as on Linux (20.5 % of the full
  library), the Windows DLL would be about 4 MB and the macOS dylib about
  10 MB (the macOS release also carries the CoreML provider, so its share
  can differ). ONNX Runtime's mobile tutorial reports a similar ratio for
  Android (x86_64 `libonnxruntime.so` 18,222,208 to 4,240,864 bytes for
  ResNet50's operators, version 1.18.0).

With the minimal `Release` library, a Linux bundle of runtime and the
`qdq8conv_fp16w` models is 3.2 + 11.4 = 14.6 MB gzip, against 13.1 + 9.4
= 22.5 MB with the full runtime and ONNX files.

### onnxruntime-web (the browser path)

The npm package `onnxruntime-web` has no 1.32.0 release; the latest is
1.31.1 (npm `latest` tag, 2026-12-14). Its tarball is 34,586,352 bytes
(SHA-1 `309e196c...de92`, as the registry states). Not built, not run
here; sizes of the files a page loads:

| File | Bytes | gzip -9 | brotli 11 |
|---|---|---|---|
| `ort-wasm-simd-threaded.wasm` (the CPU backend) | 14,848,852 | 3,799,585 | 2,449,236 |
| `ort-wasm-simd-threaded.jsep.wasm` (WebGPU and WebNN through JSEP) | 29,520,971 | 6,877,788 | 4,113,149 |
| `ort-wasm-simd-threaded.jspi.wasm` | 17,920,659 | 4,416,557 | |
| `ort-wasm-simd-threaded.asyncify.wasm` | 28,747,738 | 7,103,195 | |
| `ort.wasm.min.mjs` (the API, CPU only) | 53,725 | 17,179 | 15,409 |
| `ort-wasm-simd-threaded.mjs` (the wasm's loader) | 24,738 | 9,186 | 8,138 |

A page with the CPU backend loads about 3.8 MB of runtime (gzip) and the
models. With today's models that is 26.0 MB gzip (the models 22.2 MB);
with float16 storage 15.7 MB; with float16 storage and `qdq8conv` 13.2
MB. If the server sends `.onnx` files without compression (a static host
often serves `application/octet-stream` as is), the raw sizes count:
25.9 MB of models today, 13.1 MB with float16 storage. The browser's
speeds of `fp16`, `fp16w` and `fp32` are below; of the INT8 variants,
[web.md](web.md#inference-in-the-browser) has `qdq8conv_fp16w` only.

## The float16 embedding for WebGPU

`examples/web` serves `fp16` beside the float32 model and loads it where
the page runs the embedding on WebGPU and the adapter has `shader-f16`
([web.md](web.md#inference-in-the-browser) has the page's rule and the
demo's numbers). `tools/eye_cam_fp16.py` writes it from the pinned
float32 file with the Python standard library, so the Pages job (the
`emscripten/emsdk` container, no pip packages) and CI need no `onnx`
package. `tools/vendor_eye_cam.py --web-fp16` calls it and checks the
output's SHA-256 (`53341c53...7b63`); `--test-data` writes a copy for
`test_eye_cam ort`.

### Which variant

The embedding alone in a timing page: headless Chrome for Testing
159.0.8154.59 on the Linux desktop, Vulkan through ANGLE, Mesa 22.3.6,
onnxruntime-web 1.31.1's JSEP build for WebGPU and its wasm-only build for
the wasm execution provider (proxy worker on), the 815 strips twice (once
on the laptop stand-in) after 20 warm-up runs, one configuration at a
time, 2026-12-14. Load average (1 minute) 0.9 to 7.4, the higher values
after the wasm runs, whose 10 threads count in it. In ms:

| Execution provider | `fp32` p50 / p99 | `fp16w` p50 / p99 | `fp16` p50 / p99 |
|---|---|---|---|
| WebGPU, Intel UHD Graphics 770 (`intel gen-12lp`) | 34.08 / 39.09 | 34.11 / 39.06 | 23.66 / 29.80 |
| WebGPU, AMD Radeon RX 6600 (`amd rdna-2`) | 11.10 / 21.09 | 10.20 / 22.77 | 10.27 / 23.03 |
| wasm, 10 threads | 34.36 / 41.99 | 34.19 / 41.03 | 41.31 / 45.52 |
| wasm, 2 threads, `taskset -c 0-3` (the laptop stand-in) | 61.21 / 67.95 | 61.40 / 68.34 | 68.91 / 74.25 |

Float16 compute (`fp16`) gives the gain: 31 % on the Intel GPU. Float16
storage (`fp16w`) runs as `fp32` everywhere, because ONNX Runtime folds
its casts into float32 weights when it loads the session. On the AMD GPU
the three are within the runs' spread (`fp16w` computes in float32 and
gave 10.20 ms). On the wasm execution provider `fp16` is 12 to 20 %
slower: the CPU kernels run in float32 between casts.

Drift on the 815 strips against the native float32 model, as in
"Embedding drift" and "Gaze drift" above (gaze median / p95 / max in px):

| Where | Embedding max abs | Relative L2, mean | `cal_weight` max abs | `pc`, own map | `time13`, own map |
|---|---|---|---|---|---|
| `fp16` on WebGPU, Intel | 0.0116 | 0.0038 | 0.0028 | 1.3 / 2.9 / 5.0 | 4.2 / 9.6 / 22.5 |
| `fp16` on WebGPU, AMD | 0.0127 | 0.0038 | 0.0027 | 1.3 / 2.8 / 4.6 | 4.4 / 10.3 / 22.9 |
| `fp16` on wasm, and natively | 0.0019 | 0.0006 | 0.0004 | 0.2 / 0.4 / 0.7 to 0.9 | 0.5 / 1.3 / 2.2 to 2.5 |
| `fp32` on WebGPU, either GPU | 1.2e-6 | 4e-7 | 3e-7 | 0.0 | 0.0 |
| Yardstick: noise of 1 gray level | 0.0537 | 0.0038 | 0.0046 | 3.1 / 8.9 / 42.0 | 4.4 / 14.0 / 57.2 |

A GPU computes `fp16` in float16, so it drifts 6 times as much as the CPU,
which computes in float32 between casts: about as much as one gray level
of noise in the relative L2, less in gaze. It is not accuracy: a camera
run with targets must still compare the two.

### The converter against the onnx-based one

`shrink.py`'s `fp16` is onnxruntime 1.32.0's
`convert_float_to_float16(model, keep_io_types=True)`, saved with onnx
1.23.2. `tools/eye_cam_fp16.py` reads the protobuf field by field, writes
each float32 initializer as float16 (round to nearest even with
`struct`'s `e` format; a value that would round to zero becomes the
smallest subnormal of its sign and a finite value past 65504 becomes
65504, as that converter clamps), adds a Cast after the input and one
before each output, and writes every other field back unchanged in its
order. It stops on what this model does not have (Cast or Constant nodes,
tensor or graph attributes, external or sparse data, other float types).

| Check | Result |
|---|---|
| Initializers | 141 in both, the same names, types, shapes and bytes (125 float16, 16 int64) |
| Nodes | The same 292 (operator, domain, inputs, outputs, name, attributes). The onnx-based converter appends its three casts; ours puts the input's first, so the list stays in topological order |
| `value_info` | 274 in the onnx-based file (its shape inference), none in ours; ONNX Runtime infers them |
| `onnx.checker.check_model(full_check=True)` | Passes |
| Outputs, ONNX Runtime 1.32.0 (`cam_run strips`, 2 threads) | Equal bit for bit on the 815 strips |
| Size | 10,362,614 bytes (9,437,747 gzip -9), against 10,388,312 (9,440,644; the difference is the `value_info`) |
| Time and repeatability | 0.5 s on the i5-14500; the same SHA-256 from Python 3.10 and 3.11 and from two runs |

## The landmarks without PRelu for WebGPU

`examples/web` serves `face_landmarks_webgpu.onnx` in place of
`face_landmarks.onnx` where the page runs the face models on WebGPU
(`?fep=webgpu`). onnxruntime-web 1.31.1's WebGPU has no PRelu kernel, so
each of the 69 PRelu nodes ran on the CPU between two copies.
`tools/eye_cam_convert.py --webgpu` writes the same model with each PRelu
as a pair of convolutions or as Clip, Mul and Add, with the Python
standard library; `tools/vendor_eye_cam.py --web-face-gpu` calls it and
checks the output's SHA-256 (`c80509a4...14d1`). 2,979,479 bytes
(2,776,806 gzip -9), against 2,437,406 for `face_landmarks.onnx`: the
doubled convolutions add weights. Its landmarks differ from the PRelu
model's by at most 4.6e-5 px of the 256 px input on ONNX Runtime 1.32.0's
CPU provider; `tests/eye/cam_webgpu_check.py` checks that in CI. The
detector has no PRelu, so `--webgpu` writes the same bytes for it. Rigs
and the wasm path keep `face_landmarks.onnx`: on the CPU the rewrite is
slower (8.2 against 6.0 ms in onnxruntime-web's wasm at 4 threads). The
forms measured, the times and the reason the page does not choose WebGPU
by itself are in
[web.md](web.md#the-face-models-on-webgpu).

## Deployment

### One bundle or a fetch at first run

`ysp/eye.h` reads three files from `cam.model_dir` (from v0.5.0, or one
bundle file) and loads the runtime from a path. It has no network code
and should get none (a downloader needs TLS: a dependency). The choice is in the tools and the bindings:

| | One bundle file (models and a manifest) | A fetch at first run |
|---|---|---|
| A rig without a network | Works | Fails at the first run, not at install |
| What a run used | The manifest names it; eye.h already logs each model's SHA-256 | The same, if the fetch checks the hash |
| Where it is cached | Where the user put it | Per user, so two accounts fetch twice |
| Size of the package | Grows by the models (11.9 MB gzip with float16 storage) | Small |
| Upstream URLs | Fetched once, by us, when the bundle is made | Every install depends on them (saccade.js's site, Google's bucket) |

Rigs are often offline, and the method should be fixed before a session.
So a bundle is the better default: one file, made by the vendor script,
with the three models and a `manifest.json` that gives, for each file, its
SHA-256, its bytes, its source URL and source SHA-256, the conversion
(tool and version) and its license. The vendor script then fetches one
file from one place (a ysp release asset) and checks one hash. A first-run
fetch can stay as a fallback in the Python binding, with the same
manifest and hashes.

### Shipping our converted files instead of converting at vendor time

Today `tools/vendor_eye_cam.py` downloads `face_landmarker.task` (3.76 MB)
and converts it with `tools/eye_cam_convert.py`. The conversion is
deterministic and its output is pinned by SHA-256, so shipping the output
gives the same bytes.

- MediaPipe's models are Apache-2.0. Section 4 allows redistribution of
  the work and of derivative works in any medium, with a copy of the
  license, a notice of changes ("converted from TFLite to ONNX by
  tools/eye_cam_convert.py; weights stored as float16"), and the NOTICE
  text if the source has one. The model card names Apache-2.0.
- The embedding is MIT by inclusion in the saccade.js repository (see
  docs/eye.md's table): redistribution with the copyright notice and the
  license text. A float16 or INT8 copy is a modified copy, which MIT
  allows; its manifest entry must say it is modified and name the source
  hash. eye.h reports `yeye_info.model` as `eye-embedding@1.0.0` for the
  published hash and, from v0.4.1, `eye-embedding@1.0.0+fp16` for the
  float16 copy below; any other copy reads as `sha256:<12 hex>` until
  eye.h learns its hash.
- The training data of the embedding is not named. That is a question
  about the model, not about redistribution, and it does not change with
  the file format.

Shipping our files removes a conversion step at install, the 3.76 MB
download and the converter from the install path (it stays as the
documented recipe and as the check that remakes the same hash).

### Package sizes with the models inside

A wheel and a MATLAB toolbox (`.mltbx`) are ZIP files, so the models add
about their deflate (gzip) size:

| Package contents | Today's models | Float16 storage | Float16 storage and `qdq8conv` |
|---|---|---|---|
| Models only (added to the wheel) | 22.2 MB | 11.9 MB | 9.4 MB |
| Models and ONNX Runtime, Linux x64 | 35.3 MB | 25.0 MB | 22.5 MB |
| Models and ONNX Runtime, Windows x64 | 29.2 MB | 18.9 MB | 16.5 MB |
| Models and ONNX Runtime, macOS arm64 | 35.6 MB | 25.3 MB | 22.9 MB |
| Models and all three runtimes (one toolbox for every platform) | 55.7 MB | 45.5 MB | 43.0 MB |

These are sums of measured compressed sizes, not built packages. PyPI's
default limit is 100 MB per file. A Python wheel does not need to carry
the runtime (it can depend on `onnxruntime`, see above). A MATLAB toolbox
must carry it. With the minimal `Release` runtime and the
`qdq8conv_fp16w` models as ORT format, the Linux x64 part is 14.6 MB
(3.2 + 11.4); the other platforms' minimal builds were not made.

## Recommendations

Ranked by benefit against risk. Items 1 to 3, and the bundle of item 4,
are applied in eye.h v0.5.0 (next section).

1. **Store the face models' weights as float16 (bit-exact).** In
   `tools/eye_cam_convert.py`, write a `DEQUANTIZE` of a float16 constant
   as a float16 initializer and a `Cast` node, not as a float32
   initializer. The models drop from 5,241,625 to 2,654,923 bytes, the
   outputs do not change, and the time does not change. Update the pinned
   SHA-256s in `tools/vendor_eye_cam.py`. Risk: none measured; the outputs
   are equal bit for bit.
2. **Ship the embedding with float16 storage.** 20.6 MB to 10.4 MB, gaze
   drift 0.1 px median (own map), the same time. Make it in the vendor
   script (or ship it, item 4), keep the published file's hash in the
   manifest, and teach eye.h the new hash so `yeye_info.model` reads, for
   example, `eye-embedding@1.0.0+fp16w`. Risk: low; the drift is a tenth
   of one gray level of noise.
3. **Keep float32 compute and the unoptimized ONNX file.** Do not ship
   ONNX Runtime's offline optimized model: it is not smaller and it
   undoes float16 storage.
4. **One bundle file with a manifest, published as a ysp release asset,
   with our converted and float16-stored models.** The vendor script
   fetches and checks one file; conversion at vendor time becomes the
   recipe that remakes it. The Python binding depends on `onnxruntime`
   from PyPI for the runtime. Risk: low; the licenses allow it with notice.
5. **Offer `qdq8conv_fp16w` as a second, faster embedding, not as the
   default.** 7.8 MB and 8.6 ms against 19.6 ms (2.3 times faster): a
   tracked frame would take about 17.5 ms instead of 28.5 ms with 2 threads,
   so a 60 fps camera (16.7 ms) comes near; with 1 thread a tracked frame
   would take about 24 ms (landmarks 9.8, strip 0.2, embedding 14.2;
   the first two from docs/eye.md), inside a 30 fps camera's 33 ms, so the
   default could drop to 1 thread and free a core.
   It needs a name in `yeye_info.model` and a camera run
   with targets (below) before it can be a default: its drift equals 1
   gray level of noise. Its calibration data (204 strips of one person)
   is thin; recalibrate on strips from several people and cameras before
   release.
6. **Do not use** dynamic INT8 (3.2 times slower), weight-only INT8
   through `DequantizeLinear` (27 % slower, more drift than
   `qdq8conv`), full static INT8 (drift twice sigma-2 noise), or 4-bit
   weights (a shift of the embedding as a whole).
7. **A reduced-operator ONNX Runtime, for a bundle that carries its own
   runtime (the MATLAB toolbox, an offline rig).** The `Release` minimal
   build is 7.2 MB instead of 34.8 MB (3.2 MB gzip instead of 13.1), as
   fast, with outputs equal bit for bit, and eye.h runs it unchanged. The
   costs: the library and the models must be built together (a new
   operator means a new build per platform), the models must be ORT format
   (float16 storage is lost, 1.9 MB more gzip for the fast set), and
   Windows and macOS builds are still to be made and checked. Do not use
   `MinSizeRel`. Not for the Python wheel: PyPI's `onnxruntime` is the
   simpler runtime there.

## Applied in eye.h v0.5.0

`ysp/eye.h` v0.5.0 and its vendor tools apply the recommendations as
follows. The measurements ran on 2026-12-14 on the machine of
"Conditions", with ONNX Runtime 1.32.0 and `cam_run` pinned with
`taskset -c 2,4` (one thread of each of two P-cores), 2 intra-op threads.
Other agents built and tested on the machine during the work; each
timing gives the 1-minute load average.

| Item | Status | What changed |
|---|---|---|
| 1. The face models with float16 storage | Done | `tools/eye_cam_convert.py` keeps each float16 constant of 16 values or more as a float16 initializer behind a `Cast` (output version 2). `--fp32` writes v0.4.3's files, byte for byte |
| 2. The embedding with float16 storage | Done | `tools/eye_cam_fp16.py --storage` (standard library only) writes the same bytes as the `onnx`-based tool of this study. It is the vendor script's default embedding; `--embedding fp32` writes the published file. `yeye_info.model` names it `eye-embedding@1.0.0+fp16w` |
| 3. Float32 compute, no offline-optimized file | Done by items 1 and 2 | Nothing ships an optimized model |
| 4. One bundle with a manifest | The bundle: done. The release asset: not done | `tools/vendor_eye_cam.py --bundle` writes it and `ysp/eye.h` reads it (docs/eye.md, "The model bundle"). It is still made from the upstream files; publishing it as a ysp release asset needs a release |
| 5. `qdq8conv_fp16w` | Not done | It needs `onnxruntime.quantization` at vendor time (not the standard library, and its output was not checked for the same bytes on each run), calibration strips of several people and cameras (only one clip is here), and a camera run with targets |
| 6. The variants not to use | Nothing to do | |
| 7. A reduced-operator runtime | Not built | See "The reduced-operator runtime: the trade" |

### Bytes

| File | v0.4.3 (bytes, gzip -9) | v0.5.0 (bytes, gzip -9) |
|---|---|---|
| `face_detector.onnx` | 414,708, 249,661 | 215,004, 194,113 |
| `face_landmarks.onnx` | 4,826,917, 2,903,086 | 2,437,406, 2,270,227 |
| `eye_embedding.onnx` | 20,626,568, 19,034,803 | 10,398,528, 9,439,806 |
| The three models | 25,868,193, 22,187,550 | 13,050,938, 11,904,146 |
| `eye_cam_models.zip` (the bundle: the models, the manifest, 2 licenses, a README) | | 13,069,430, 11,910,425 |
| The bundle with `--embedding fp32` | | 23,297,365, 21,504,806 |

The face models are 2,513 bytes smaller than this study's (13,053,451):
the converter writes them itself, and its graph differs from the
`onnx`-based rewrite. The embedding is the study's `fp16w` file, byte for
byte (SHA-256 `46328f2b...518c`). Each tool gives the same bytes on each
run, and the bundle the same bytes on Python 3.10, 3.11, 3.12 and 3.13.

### Drift

Against v0.4.3's float32 files, on the 823 frames of the 384 px clip:

- The face models (`cam_run frames`, VIDEO and IMAGE mode): every record
  (landmarks, box, strip) equal bit for bit.
- The embedding on the 815 strips of the float32 pipeline: max 0.0013,
  cosine 1.000000, relative L2 0.0004, `cal_weight` 0.00016. Gaze on the
  synthetic calibration of "Gaze drift" (pixels, median, p95, max):
  13-point map of the reference 0.5, 0.8, 1.1; own map 0.1, 0.3, 0.5;
  the principal-component map of the reference 0.3, 0.5, 0.7; own map
  0.1, 0.2, 0.4. These equal the study's `fp16w` numbers.
- The whole v0.5.0 pipeline against v0.4.3's: landmarks 0 px apart, 0 %
  of strip pixels differ, the embedding's relative L2 mean 0.0004, max
  0.0006.

### Time

Medians. Two quiet rounds, each started at a load average below 1.5
(1.42 and 1.40); the run's own 3 threads raise it during a round, to 2.7
at most. A provisional round at load average 3.0 to 4.4 agrees.

| Measurement | v0.4.3's files | v0.5.0's files |
|---|---|---|
| Load (`cam_run load`, the three sessions, 15 a round) | 114.2, 118.4 ms | folder 92.1, 91.7 ms; bundle 89.0, 90.0 ms |
| Embedding alone (`cam_run strips`, 815 strips) | 19.65, 19.65 ms | 19.58, 19.87 ms |
| VIDEO mode, landmarks | 8.38, 8.37 ms | 8.48, 8.35 ms |
| VIDEO mode, embedding | 19.81, 19.80 ms | 20.00, 19.70 ms |
| VIDEO mode, a tracked frame | 28.35, 28.37 ms | 28.67, 28.25 ms |
| IMAGE mode, detector and landmarks | 1.33 and 8.37, 1.35 and 8.44 ms | 1.34 and 8.37, 1.33 and 8.37 ms |

The connect's model load is 22 % shorter (about 25 ms): fewer bytes to
read, hash and parse. ONNX Runtime folds the casts at load, so the stage
times do not change: the differences change sign between rounds and stay
within 0.3 ms (1 %). The face models alone (v0.4.3's embedding) load in
the same time as before (119.2 and 120.3 ms against 114.2 and 118.4); the
embedding's 10 MB are the saving. The bundle loads 2 ms faster than the
folder: one file read in place of three.

### The reduced-operator runtime: the trade

Not built here, for two reasons:

- The build took 564 to 616 s on 8 cores, with an 834 MB source tree
  and a 1.3 GB build tree ("A reduced-operator build"), per platform.
  Three other agents were building and measuring on this machine.
- The ORT format models are not the same bytes on each run. Two runs of
  `convert_onnx_models_to_ort` with onnxruntime 1.32.0, onnx 1.23.2 and
  flatbuffers 26.12.11 pinned gave a different SHA-256 for each of the
  three files. A vendor script cannot pin them, as it pins every other
  file.

The trade, Linux x64, from this study's sizes and this version's models:

| | Runtime (bytes, gzip) | Models (bytes, gzip) | Sum (bytes, gzip) |
|---|---|---|---|
| The release runtime, ONNX models with float16 storage (v0.5.0) | 34,824,680, 13.1 MB | 13,050,938, 11.9 MB | 47.9 MB, 25.0 MB |
| The minimal `Release` runtime, ORT format models | 7,150,232, 3.2 MB | 26,421,736, 15.1 MB | 33.6 MB, 18.3 MB |

The conversion folds each `Cast`, so the ORT format models hold float32
weights (with float16 values, so they compress better than float32
weights do) and are twice the bytes. The pair is 6.7 MB smaller compressed, at the same speed and with the
same outputs (the study's measurement). That is worth it only for a
package that must carry its runtime: the MATLAB toolbox or an offline
rig's bundle. The Python wheel depends on PyPI's `onnxruntime`.

The plan for a script (`tools/vendor_ort_minimal.py`), if a package needs
it:

1. Fetch the ONNX Runtime source archive of the pinned version and check
   its SHA-256; fetch CMake and Ninja of pinned versions the same way.
2. Write the operator config from a file in the tree (the operators and
   types of the three models), not from a conversion run.
3. Build `Release` per platform as `tools/eye_cam_shrink/build_ort_minimal.sh`
   does (`--minimal_build`, `--disable_ml_ops`, `--disable_rtti`,
   exceptions on, `--include_ops_by_config`), with CMake's dependency
   downloads checked against the archive's own hashes.
4. Convert the three models to ORT format and put them in a bundle under
   the same roles. `ysp/eye.h` needs no change: the bundle reader takes any
   member bytes, and `CreateSessionFromArray` reads both formats.
5. Record the library's and the models' SHA-256 in the bundle's manifest
   per build, since neither can be pinned ahead; check them at load as for
   any bundle.

## What a camera run must settle

None of these numbers is accuracy. On the rig, with a camera:

1. Calibrate and validate (docs/eye.md, "Webcam: what a camera run must
   measure", item 3) with `fp32`, `fp16w` and `qdq8conv_fp16w`, three
   validations each, alternating models in one session. The question:
   does `err_mean` differ between models by more than it differs between
   repeated validations with one model?
2. The frame rate at 1 and 2 intra-op threads with `qdq8conv_fp16w`, at
   30 and 60 fps.
3. In the browser, the same variants' speed in onnxruntime-web's wasm
   backend; its int8 kernels are not the native ones.

## How these numbers were made

The scripts are in `tools/eye_cam_shrink/`:

| File | What it does |
|---|---|
| `cam_run.c` | eye.h's pipeline on raw RGB frames (records per frame: landmarks, box, strip, embedding, `cal_weight`; stage times), or the embedding alone on fixed strips; `CAM_RUN_DUMP` writes the face models' input tensors. `cam_run load MODELS THREADS REPS` (v0.5.0) times the connect's model load from a folder or a bundle |
| `shrink.py` | `inspect`, `strips`, `variants`, `extra`, `drift`, `facedrift`, `lmdrift` (see its docstring) |
| `time_emb.sh`, `time_face.sh` | Time each variant with `cam_run`, with the load average around each run |
| `build_ort_minimal.sh` | The reduced-operator ONNX Runtime build |

The order: decode the clip (`ffmpeg -i medvedev_head.ogv -an -f rawvideo
-pix_fmt rgb24 all384.rgb`); `cam_run frames` with the float32 models in
VIDEO mode (the strips) and in IMAGE mode with `CAM_RUN_DUMP` (the face
crops); `shrink.py strips`; `shrink.py variants`, then `extra`;
`time_emb.sh`; `shrink.py drift`; `time_face.sh`; `shrink.py facedrift`
and `lmdrift`. For the minimal runtime: copy the three float32 models and
the three `qdq8conv_fp16w`, `lm_fp16w` and `det_fp16w` files into one
folder tree, run `python -m onnxruntime.tools.convert_onnx_models_to_ort
--optimization_style Fixed --enable_type_reduction --target_platform
amd64 DIR` (with `--with flatbuffers==26.12.11`), then
`build_ort_minimal.sh` with the `required_operators_and_types.config` it
writes. Every downloaded file is read as data; Python runs with `-I`.
