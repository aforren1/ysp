"""Check face_landmarks_webgpu.onnx against face_landmarks.onnx.

    uv run --no-project --python 3.12 --with onnxruntime==1.32.0 --with numpy \
        python -I tests/eye/cam_webgpu_check.py MODELS_DIR [TESTDATA_DIR]

MODELS_DIR holds both files (tools/vendor_eye_cam.py --write --no-runtime
--web-face-gpu --models-dir MODELS_DIR). The WebGPU file
(tools/eye_cam_convert.py --webgpu) must have no PRelu node, as
onnxruntime-web 1.31.1's WebGPU runs PRelu on the CPU, and must give the
same outputs within float32 rounding: on ONNX Runtime's CPU provider, the
square crops of the face clips in TESTDATA_DIR (default
third_party/eye_cam/testdata, from --test-data; skipped where missing) and 8
random inputs. CI runs it in the references' venv (the eye-webcam job).
"""
import os
import sys

import numpy as np
import onnxruntime as ort

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
from eye_cam_fp16 import fields, get  # noqa: E402  (tools/, standard library only)

# landmarks in px of 256: measured at most 4.6e-5 on face crops and 2.8e-4 on
# random inputs (docs/web.md); a wrong rewrite moves them by pixels
TOL = 1e-3


def op_types(path):
    with open(path, "rb") as f:
        g = fields(get(fields(f.read()), 7))
    return [get(fields(v), 4).decode() for f_, _, v in g if f_ == 1]


def inputs(data):
    rng = np.random.default_rng(1)
    out = [rng.random((1, 3, 256, 256), dtype=np.float32) for _ in range(8)]
    for clip in ("face384", "face768"):
        txt = os.path.join(data, clip + ".txt")
        if not os.path.exists(txt):
            print("note: no %s, skipped" % txt)
            continue
        with open(txt, "r", encoding="ascii") as f:
            w, h, n, _ = (int(v) for v in f.read().split())
        raw = np.fromfile(os.path.join(data, clip + ".rgb"), dtype=np.uint8).reshape(n, h, w, 3)
        idx = (np.arange(256) * h // 256).astype(int)
        x0 = (w - h) // 2
        for fr in raw[::2]:
            sq = fr[:, x0:x0 + h][idx][:, idx].astype(np.float32) / 255.0
            out.append(np.ascontiguousarray(sq.transpose(2, 0, 1)[None]))
    return out


def main():
    if len(sys.argv) < 2:
        print(__doc__.strip().splitlines()[2].strip())
        return 2
    models = sys.argv[1]
    data = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "third_party", "eye_cam", "testdata")
    ref_path = os.path.join(models, "face_landmarks.onnx")
    gpu_path = os.path.join(models, "face_landmarks_webgpu.onnx")
    ops = op_types(gpu_path)
    if "PRelu" in ops:
        print("FAIL: %s has %d PRelu nodes" % (gpu_path, ops.count("PRelu")))
        return 1
    if "PRelu" not in op_types(ref_path):
        print("FAIL: %s has no PRelu: not the model this check is for" % ref_path)
        return 1
    so = ort.SessionOptions()
    so.intra_op_num_threads = 2
    a = ort.InferenceSession(ref_path, so, providers=["CPUExecutionProvider"])
    b = ort.InferenceSession(gpu_path, so, providers=["CPUExecutionProvider"])
    xs = inputs(data)
    worst = None
    for x in xs:
        ra = a.run(None, {"input": x})
        rb = b.run(None, {"input": x})
        d = [float(np.abs(p - q).max()) for p, q in zip(ra, rb)]
        worst = d if worst is None else [max(u, v) for u, v in zip(worst, d)]
    names = [o.name for o in a.get_outputs()]
    print("%d inputs, max abs difference: %s" % (len(xs), ", ".join("%s %.3g" % nv for nv in zip(names, worst))))
    if max(worst) > TOL:
        print("FAIL: over %g" % TOL)
        return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
