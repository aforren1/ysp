"""Reference outputs for tests/adapt/eye_cam_test.c's "ort" mode.

    uv run --no-project --python 3.12 --with mediapipe==0.10.21 \
        --with onnxruntime==1.32.0 --with numpy python -I tests/eye/cam_reference.py

(CI installs tests/eye/cam_reference_requirements.txt, the same set with
every version and hash pinned.)

Reads third_party/eye_cam/testdata (tools/vendor_eye_cam.py --write
--test-data) and the models in third_party/eye_cam/models, and writes
third_party/eye_cam/testdata/ref:

  <clip>_video.lm, <clip>_image.lm   MediaPipe Tasks FaceLandmarker on the
                                     clip's frames, VIDEO mode (40 ms apart)
                                     and IMAGE mode
  <clip>_legacy.lm                   the legacy FaceMesh (mp.solutions,
                                     refine_landmarks, static images), the
                                     pipeline the embedding was trained on
      float32, per frame: 1 or 0 (a face), then 478 x (x, y, z), frame
      fractions; 0s when no face
  emb.txt                            Python onnxruntime's embedding and
                                     cal_weight of fixed strips: "name w
                                     e0 ... e127" per line

and prints how far legacy FaceMesh's landmarks 0 to 467 lie from the Tasks
model's (the index check docs/eye.md reports). mediapipe 0.10.21 is the
last release here with mp.solutions; it has Python 3.12 wheels.
"""
import argparse
import os
import struct
import sys

import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def frames(data, clip):
    with open(os.path.join(data, clip + ".txt"), "r", encoding="ascii") as f:
        w, h, n, dt = (int(v) for v in f.read().split())
    raw = np.fromfile(os.path.join(data, clip + ".rgb"), dtype=np.uint8)
    return raw.reshape(n, h, w, 3), dt


def pack(lms):
    out = np.zeros((len(lms), 1 + 478 * 3), dtype=np.float32)
    for i, lm in enumerate(lms):
        if lm is not None:
            out[i, 0] = 1.0
            out[i, 1:] = np.asarray([(p.x, p.y, p.z) for p in lm], dtype=np.float32).reshape(-1)
    return out


def strips(data):
    """The strips the C test embeds too: the OpenCV fixture and 6 patterns."""
    out = []
    with open(os.path.join(data, "preproc", "pipe_clahe.pgm"), "rb") as f:
        b = f.read()
    # P5\n144 36\n255\n
    head = b.split(b"\n", 3)
    out.append(("pipe_clahe", np.frombuffer(head[3], dtype=np.uint8)[:144 * 36].reshape(36, 144)))
    y, x = np.mgrid[0:36, 0:144]
    for k in range(6):
        out.append(("pattern%d" % k, ((x * (k + 3) + y * (2 * k + 5) + 37 * k) % 256).astype(np.uint8)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", default=os.path.join(ROOT, "third_party", "eye_cam", "testdata"))
    ap.add_argument("--models", default=os.path.join(ROOT, "third_party", "eye_cam", "models"))
    a = ap.parse_args()
    import mediapipe as mp
    import onnxruntime as ort
    from mediapipe.tasks import python as mpt
    from mediapipe.tasks.python import vision

    ref = os.path.join(a.data, "ref")
    os.makedirs(ref, exist_ok=True)
    task = os.path.join(a.data, "face_landmarker.task")
    print("mediapipe", mp.__version__, "onnxruntime", ort.__version__)
    for clip in ("face384", "face768"):
        fr, dt = frames(a.data, clip)
        res = {}
        for mode in ("video", "image"):
            rm = vision.RunningMode.VIDEO if mode == "video" else vision.RunningMode.IMAGE
            opts = vision.FaceLandmarkerOptions(base_options=mpt.BaseOptions(model_asset_path=task), running_mode=rm,
                                                num_faces=1)
            lms = []
            with vision.FaceLandmarker.create_from_options(opts) as lk:
                for i in range(len(fr)):
                    img = mp.Image(image_format=mp.ImageFormat.SRGB, data=np.ascontiguousarray(fr[i]))
                    r = lk.detect_for_video(img, i * dt // 1000000) if mode == "video" else lk.detect(img)
                    lms.append(r.face_landmarks[0] if r.face_landmarks else None)
            res[mode] = pack(lms)
        lms = []
        with mp.solutions.face_mesh.FaceMesh(static_image_mode=True, max_num_faces=1, refine_landmarks=True) as fm:
            for i in range(len(fr)):
                r = fm.process(np.ascontiguousarray(fr[i]))
                lms.append(r.multi_face_landmarks[0].landmark if r.multi_face_landmarks else None)
        res["legacy"] = pack(lms)
        for mode, arr in res.items():
            with open(os.path.join(ref, "%s_%s.lm" % (clip, mode)), "wb") as f:
                f.write(arr.tobytes())
        # the index check: legacy against Tasks IMAGE, in pixels, landmark by
        # landmark and, as the floor a mismatch would show, against each other
        # landmark's nearest neighbor
        h, w = fr.shape[1:3]
        both = (res["legacy"][:, 0] > 0) & (res["image"][:, 0] > 0)
        L = res["legacy"][both, 1:].reshape(-1, 478, 3)[:, :, :2] * (w, h)
        T = res["image"][both, 1:].reshape(-1, 478, 3)[:, :, :2] * (w, h)
        d = np.linalg.norm(L - T, axis=2)
        nn = np.linalg.norm(T[:, :, None, :] - T[:, None, :, :], axis=3)
        nn[:, np.arange(478), np.arange(478)] = np.inf
        iod = np.linalg.norm(T[:, 33] - T[:, 263], axis=1)
        print("%s: %d frames, faces: video %d, image %d, legacy %d" % (
            clip, len(fr), int(res["video"][:, 0].sum()), int(res["image"][:, 0].sum()), int(res["legacy"][:, 0].sum())))
        print("  legacy vs Tasks, landmarks 0-467: mean %.2f px, median %.2f, p95 %.2f, max %.2f; "
              "nearest other landmark: median %.2f px; outer eye corners %.1f px apart" % (
                  d[:, :468].mean(), np.median(d[:, :468]), np.percentile(d[:, :468], 95), d[:, :468].max(),
                  np.median(nn.min(axis=2)[:, :468]), iod.mean()))
        cross = np.linalg.norm(L[:, :468, None, :] - T[:, None, :468, :], axis=3)
        own = (cross.argmin(axis=2) == np.arange(468)).mean()
        print("  a legacy landmark's nearest Tasks landmark has its index: %.1f%% of landmark-frames" % (100 * own))
        print("  legacy vs Tasks, iris 468-477: mean %.2f px, max %.2f" % (d[:, 468:].mean(), d[:, 468:].max()))
        worst = np.argsort(-d[:, :468].mean(axis=0))[:5]
        print("  worst landmarks:", ", ".join("%d (%.2f px)" % (k, d[:, k].mean()) for k in worst))
    s = ort.InferenceSession(os.path.join(a.models, "eye_embedding.onnx"), providers=["CPUExecutionProvider"])
    with open(os.path.join(ref, "emb.txt"), "w", encoding="ascii", newline="\n") as f:
        for name, st in strips(a.data):
            e, wt = s.run(["embedding", "cal_weight"], {"eye_image": st.astype(np.float32).reshape(1, 36, 144, 1)})
            f.write("%s %.9g %s\n" % (name, float(wt.reshape(-1)[0]), " ".join("%.9g" % v for v in e.reshape(-1))))
    print("wrote", ref)


if __name__ == "__main__":
    sys.exit(main())
