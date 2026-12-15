#!/usr/bin/env python3
"""Fetch or verify the run-time files of ysp/eye.h's webcam backend.

    uv run --no-project python tools/vendor_eye_cam.py              # verify (default)
    uv run --no-project python tools/vendor_eye_cam.py --write      # fetch, convert, write
    uv run --no-project python tools/vendor_eye_cam.py --write --test-data   # also the test data
    uv run --no-project python tools/vendor_eye_cam.py --write --cache DIR   # keep downloads (CI)
    uv run --no-project python tools/vendor_eye_cam.py --write --bundle      # also the one-file bundle
    uv run --no-project python tools/vendor_eye_cam.py --write --embedding fp32   # the published embedding
    python3 tools/vendor_eye_cam.py --write --no-runtime --models-dir DIR    # the models only
    python3 tools/vendor_eye_cam.py --write --no-runtime --web-fp16 --models-dir DIR   # and the float16 one (examples/web)
    python3 tools/vendor_eye_cam.py --write --no-runtime --web-face-gpu --models-dir DIR   # and the WebGPU landmarks (examples/web)

ysp/eye.h never links ONNX Runtime and ships no model. YEYE_BACKEND_WEBCAM
loads the runtime at run time and reads three ONNX models from a folder.
This script puts them where the tests and the example look:

  third_party/onnxruntime/<platform>/   the runtime library and its C header
                                        (tests/compile/onnxruntime_abi.cpp checks
                                        the header's table indices against it)
  third_party/eye_cam/models/           face_detector.onnx, face_landmarks.onnx,
                                        eye_embedding.onnx
  third_party/eye_cam/eye_cam_models.zip   with --bundle: the same three in one
                                        file with a manifest and the licenses;
                                        cam.model_dir may name it (eye.h 0.5.0)
  third_party/eye_cam/testdata/         with --test-data: saccade.js's
                                        preprocessing fixtures and sources,
                                        and face frames for tests/adapt

What it fetches, each by its exact URL and compared with the SHA-256 below:

  ONNX Runtime 1.32.0 (MIT, Microsoft), the release archive for the platform
    (https://github.com/microsoft/onnxruntime/releases/tag/v1.32.0). Only the
    shared library and the three C API headers are taken out, by exact path.
  MediaPipe face_landmarker.task, float16, version 1 (Apache-2.0, Google; the
    model card: https://huggingface.co/litert-community/MediaPipe-FaceLandmarker).
    The face detector (BlazeFace short range) and the 478-point face landmark
    model are taken out of it by name and converted to ONNX by
    tools/eye_cam_convert.py (standard library only, deterministic; the
    float16 weights stay float16 behind a Cast, so the outputs are those
    of float32 weights bit for bit at half the size); the outputs are
    compared with their SHA-256 too. The blendshape model and the geometry
    data are not used.
  eye_embedding.onnx 1.0.0 from saccade.js (MIT, Josh de Leeuw and saccade.js
    contributors; https://saccade.jspsych.org/models/eye-embedding/1.0.0/,
    the SHA-256 its releases.json states). The repository's license covers
    the file; the training data is not named. By default the models folder
    gets its float16-storage copy (--embedding fp16w): float16 weights,
    float32 compute, written by tools/eye_cam_fp16.py --storage and
    compared with its SHA-256 below; ysp/eye.h names it
    eye-embedding@1.0.0+fp16w. Half the size; its gaze moves by 0.1 px
    median against the published file (docs/eye_cam_models.md).
    --embedding fp32 writes the published file.

With --bundle, also eye_cam_models.zip (or the path given): one ZIP file of
stored members (no compression, so ysp/eye.h reads it without an
inflater): manifest.json (each file's bytes, SHA-256, source, changes and
license), the three models, the MediaPipe and saccade.js licenses (fetched
by commit and SHA-256) and a README.txt. The bytes depend only on the
inputs and these scripts, so its SHA-256 is pinned too. Without --write,
--bundle checks that file's SHA-256.

With --web-fp16, also eye_embedding_fp16.onnx beside the models: the
embedding as float16 compute, written from the pinned float32 file by
tools/eye_cam_fp16.py (standard library only, deterministic) and compared
with its SHA-256 below. examples/web serves it where the embedding runs on
WebGPU; ysp/eye.h names it eye-embedding@1.0.0+fp16. The default outputs
stay the float32 files rigs use.

With --web-face-gpu, also face_landmarks_webgpu.onnx beside the models:
the landmark model converted by tools/eye_cam_convert.py --webgpu (no
PRelu node, as onnxruntime-web 1.31.1's WebGPU has no PRelu kernel and ran
each one on the CPU between two copies) and compared with its SHA-256
below. examples/web serves it where the face models run on WebGPU. The
detector has no PRelu, so it needs no such file.

With --test-data, also:

  face_landmarker.task itself, for MediaPipe in tests/eye/cam_reference.py.
  eye_embedding_fp16.onnx (as with --web-fp16), eye_embedding_fp32.onnx (the
    published file) and eye_cam_models.zip (the bundle with the default
    models), for test_eye_cam ort.
  saccade.js at commit ab632f9e (MIT): packages/core/src/crop.ts, ridge.ts,
    types.ts and the fixtures of test/fixtures/preproc (OpenCV's output, as
    their crop.test.ts uses them). The PNG fixtures are decoded here and
    written as PGM and PPM, so the C test needs no PNG decoder.
  The first 2,000,000 bytes of "Dmitry Medvedev videoblog 30 November 2008.ogv"
    from Wikimedia Commons (CC BY 4.0, Presidential Press and Information
    Office, kremlin.ru): a face that looks into the camera, 384 x 288, 25
    fps. ffmpeg (on PATH) decodes 12.0 to 15.0 s into raw RGB24 frames,
    once at the source size and once scaled to 768 x 576. Without ffmpeg the
    frames are skipped. The decoded frames are not hashed: another ffmpeg may
    decode a pixel differently, and the tests compare against references
    made from the same frames (tests/eye/cam_reference.py).

Nothing here is redistributed: third_party/ is not committed. Downloaded
files are data; the script parses none of them except the ZIP, TAR and PNG
containers, by exact member names, and with --web-fp16 the embedding's
protobuf, after its SHA-256 matched.
"""
import argparse
import hashlib
import io
import os
import shutil
import struct
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import eye_cam_convert  # noqa: E402  (beside this file)
import eye_cam_fp16  # noqa: E402

ORT_TAG = "v1.32.0"
ORT_URL = "https://github.com/microsoft/onnxruntime/releases/download/%s/%s"
ORT = {
    "linux_x64": {
        "archive": "onnxruntime-linux-x64-1.32.0.tgz",
        "sha256": "bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503",
        "files": {
            "lib/libonnxruntime.so.1.32.0": ("libonnxruntime.so",
                                             "4213d6d8c42ac4754865849cb139d31fc39127db6a326babf90bbc81a6eb52fc"),
            "include/onnxruntime_c_api.h": ("onnxruntime_c_api.h",
                                            "4a8df643e1667147db6a9de16570aac452cc17fb2423984530c964363d6ff5f8"),
            "include/onnxruntime_error_code.h": ("onnxruntime_error_code.h",
                                                 "5ce3b054e798eced8d14f5b86e98692fd33470463f96194ce0700a2d53dd8721"),
            "include/onnxruntime_ep_c_api.h": ("onnxruntime_ep_c_api.h",
                                               "7ca769301114baeb8cb7e0aed901b44a0b3726079fd908daada68fb47bd33bb2"),
        },
    },
    # The archives' own SHA-256 pins them; the members' were not computed here
    # (97 MB and 39 MB downloads). The Windows names were read from the
    # archive's directory; the macOS names follow the Linux layout, unverified.
    "win_x64": {
        "archive": "onnxruntime-win-x64-1.32.0.zip",
        "sha256": "aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127",
        "files": {
            "lib/onnxruntime.dll": ("onnxruntime.dll", None),
            "include/onnxruntime_c_api.h": ("onnxruntime_c_api.h", None),
            "include/onnxruntime_error_code.h": ("onnxruntime_error_code.h", None),
            "include/onnxruntime_ep_c_api.h": ("onnxruntime_ep_c_api.h", None),
        },
    },
    "osx_arm64": {
        "archive": "onnxruntime-osx-arm64-1.32.0.tgz",
        "sha256": "8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043",
        "files": {
            "lib/libonnxruntime.1.32.0.dylib": ("libonnxruntime.dylib", None),
            "include/onnxruntime_c_api.h": ("onnxruntime_c_api.h", None),
            "include/onnxruntime_error_code.h": ("onnxruntime_error_code.h", None),
            "include/onnxruntime_ep_c_api.h": ("onnxruntime_ep_c_api.h", None),
        },
    },
}

TASK_URL = ("https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/"
            "face_landmarker.task")
TASK_SHA = "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff"
# member -> (its SHA-256, the ONNX file written, the ONNX file's SHA-256)
# (before eye.h 0.5.0 the converter wrote float32 weights: 66e24c46...7bba and
# 1735e31c...7a07, as eye_cam_convert.py --fp32 still does)
TASK_MODELS = {
    "face_detector.tflite": ("b4578f35940bf5a1a655214a1cce5cab13eba73c1297cd78e1a04c2380b0152f",
                             "face_detector.onnx",
                             "46dcefebd258a7655c4200f3fd36013159cb4dd1fb56314f59a58f47b57bd469"),
    "face_landmarks_detector.tflite": ("c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5",
                                       "face_landmarks.onnx",
                                       "7ead18a3b1276779f3c4ab469945d9f40da0df79ea682a33cd73a3614f48692f"),
}
# eye_cam_convert.py --webgpu of face_landmarks_detector.tflite (--web-face-gpu)
LM_WEBGPU = "face_landmarks_webgpu.onnx"
LM_WEBGPU_SHA = "c80509a4401d4c5fea68240999aabe3ebd44ec9c9985dcf4b5e5a9262b9214d1"
EMB_URL = "https://saccade.jspsych.org/models/eye-embedding/1.0.0/eye_embedding.onnx"
EMB_SHA = "5a1a111e37f97bd50fcffccbf6498bf377700d27cd4e3ea5bc5d237541a3c73a"
EMB_FP16 = "eye_embedding_fp16.onnx"
EMB_FP16_SHA = "53341c532f61737bbdd331a3ec4e84b0d5a5dfd781a91a809a893e66a43b7b63"
# tools/eye_cam_fp16.py --storage of EMB_SHA's file: the rigs' default
EMB_FP16W_SHA = "46328f2bc953e870d717591876a45776fc4c552cee4cf0c10083f218a7e6518c"
EMB_FP32 = "eye_embedding_fp32.onnx"
EMB_NAMES = {"fp16w": "eye-embedding@1.0.0+fp16w", "fp32": "eye-embedding@1.0.0"}

# The bundle: the licenses at fixed commits (as examples/web/build.sh takes them)
LICENSES = {
    "LICENSE-MediaPipe.txt": ("https://raw.githubusercontent.com/google-ai-edge/mediapipe/"
                              "d94719827cf7103eea9af86968f8112acfba0251/LICENSE",
                              "8707eef0533987efc5b155d64761eeb6e20793f50b9bd1a68dad1cf4719d0ed8"),
    "LICENSE-saccadejs.txt": ("https://raw.githubusercontent.com/jspsych/saccadejs/"
                              "ab632f9e84177e40612a0b04f120a4396e797879/LICENSE",
                              "abd99bee1e55c8a3929d214ee696a0f41b235967533cf29e97e6e5e69a7a1d9f"),
}
BUNDLE = "eye_cam_models.zip"
BUNDLE_FORMAT = "ysp-eye-cam-models 1"   # ysp/eye.h checks it (YEYE__CAM_BUNDLE_FORMAT)
BUNDLE_SHA = {"fp16w": "dcbc665055125bdd2ee7aace410220c8a4f968b05d9e53c2469191a6bb3c7501",
              "fp32": "037887b50b6746b042e398cdfad2e07ec32076a03742126d445bfdf09cb9ace7"}

SAC_COMMIT = "ab632f9e84177e40612a0b04f120a4396e797879"
SAC_URL = "https://raw.githubusercontent.com/jspsych/saccadejs/%s/packages/core/%s"
SAC_FILES = {
    "src/crop.ts": "dffe6ef85a329be7c30a34d08caf9cfec09bbfd31f67192eb79ea3747361d378",
    "src/types.ts": "8968cd550163950a00de30bae84e6a152619c6e50bc72cf2061ff879072282c7",
    "src/ridge.ts": "5996838731c77e3fbf5019b2e6eace6e871bcf25adfd1f3b3a610c0f026b6c01",
    "test/fixtures/preproc/cases.json": "33cb246919dda80a177d2655d5458b84179649d8aa99b965928d4d1250fd2387",
    "test/fixtures/preproc/ridge_case.json": "198f6813d52a687ccb899fd400679196e7c16f06472eb6d645a0014f7da38360",
    "test/fixtures/preproc/clahe_13x29_out.png": "83b663285a533d81cd0d3388d7621294cccbf05d9577281dd838fc2ff37c77c5",
    "test/fixtures/preproc/clahe_13x29_src.png": "48e78c1449db81588257ac6a6b3050d6ec5919e465b768854eb159ce244003e3",
    "test/fixtures/preproc/clahe_37x151_out.png": "edc8475bab180dd96e5890c0efdac8b79e1af6cb47fb316d41ad8784ef933709",
    "test/fixtures/preproc/clahe_37x151_src.png": "f486a3460f4a4041c1e082c131188b1366d3afa3b6f552d649cef03ff65a69a7",
    "test/fixtures/preproc/clahe_40x144_out.png": "9411a9e3fc1904d4767dff65a2fa08ac686703456fcbd609d6b0ac3ea3d3e967",
    "test/fixtures/preproc/clahe_40x144_src.png": "cbcf596c544faa700d1f36a4317614dc62daebd9f1dee240de41b86b6545b97d",
    "test/fixtures/preproc/downscale_clahe.png": "4b279aa27c089d509505e716f9f428343f78046e4f2bf71800bada3e23e87b2b",
    "test/fixtures/preproc/downscale_resized.png": "5a36a26e04e3a7051fe90e31aec25f5fd472388c22c72639e03dee6aec68acdb",
    "test/fixtures/preproc/downscale_src.png": "84270d9888cce88c68a35b1f3e5a2748f15a347b5c2811db1c363f463a282b2a",
    "test/fixtures/preproc/identity_clahe.png": "c50e8d2277cc3fa25e41fba225c8dbf53193d7aec04384ba5b464230a165aebd",
    "test/fixtures/preproc/identity_resized.png": "2bb74f76ba845ea4753f8f71d132592aa1205eadacf13eff1ab00ee7612f19ed",
    "test/fixtures/preproc/identity_src.png": "2bb74f76ba845ea4753f8f71d132592aa1205eadacf13eff1ab00ee7612f19ed",
    "test/fixtures/preproc/odd_small_clahe.png": "c2c268fe06e27a1a1f478df1c9731a3321bd1f08875b96477e4ba57ca136ab2a",
    "test/fixtures/preproc/odd_small_resized.png": "240618ebff6340b66cf8d177e67859840fca1268eb6fb60fdce689e2b06b2745",
    "test/fixtures/preproc/odd_small_src.png": "4585c426f1aed02faa64f1435e37047c86a4352055d06457b76a2976f44f6fdd",
    "test/fixtures/preproc/pipe_clahe.png": "37863430b73d67811706f811e8509b34baf54220a4af48aa8843272879e04777",
    "test/fixtures/preproc/pipe_crop_gray.png": "5c204415db2c57b7b9b71c394b05daa2703d9126da18047e0308b4ebb10dc4c6",
    "test/fixtures/preproc/pipe_frame_gray.png": "6f6faab570f115d98cad549d7a2e06ccb99682d07ffffc3c83a7ecbca9336b3f",
    "test/fixtures/preproc/pipe_frame.png": "a68221fe53a42146c4a70418ed7b4158d86ab95e486a87ddd909fac8d357cc3b",
    "test/fixtures/preproc/pipe_resized.png": "6b1073ed2a7c0e2e6acdd51054a9431791be411c59d4bd3e7cdacbcf8ec10d54",
    "test/fixtures/preproc/tiny_clahe.png": "d9ce2ad0e2946bc4bc1a9a86ab73130543746d83bbb5adb23e32f99084389092",
    "test/fixtures/preproc/tiny_resized.png": "ccacdec1436151c597c113d44a5ac9fa1b8538b303f7561b577e05994fe7870f",
    "test/fixtures/preproc/tiny_src.png": "a34bce79401542569662e37ce17a6fb0bde9e90c5bc62cbde7c15fd652d0aed4",
    "test/fixtures/preproc/upscale_clahe.png": "244928d7b25c43df80d593692014ebbafd67ef92f8baa81ce409773b2fc659a6",
    "test/fixtures/preproc/upscale_resized.png": "8d1409a29c020a28a19e7c302511760ba40f0ee1bed0cfa017cc51c0becb01d0",
    "test/fixtures/preproc/upscale_src.png": "adf840c729c2085841b065d07ad8751a32ff33656a9c0be73957d0e00ab96ef0",
    "test/fixtures/preproc/wide_flat_clahe.png": "93f967b1103e41722b602abb5d25149cb6fd6d50d93db6c41201fe6920837fc9",
    "test/fixtures/preproc/wide_flat_resized.png": "d70c94ed21dda32fb0f60cd1543a95ff6234c3aef3d4336fce26dfe59d63716d",
    "test/fixtures/preproc/wide_flat_src.png": "1ecb4818c03ddb43d5f10a1330c1c7c6cf492f365a94e990fa8c3793b790251a",
}
VIDEO_URL = "https://upload.wikimedia.org/wikipedia/commons/4/48/Dmitry_Medvedev_videoblog_30_November_2008.ogv"
VIDEO_BYTES = 2000000
VIDEO_SHA = "ca6698656966cc0f07451661d8d75dc0033227d0b0b15278c175b173dfccf049"
# name, ffmpeg scale filter (None: the source size), start s, seconds
FRAME_SETS = [("face384", None, 12.0, 3.0), ("face768", "768:576", 12.0, 1.0)]

UA = "ysp-vendor-eye-cam/1 (test data fetch)"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def host_platform():
    if sys.platform == "win32":
        return "win_x64"
    if sys.platform == "darwin":
        return "osx_arm64"
    if sys.platform.startswith("linux"):
        return "linux_x64"
    return None


def fetch(url, want, cache, name, byte_range=None):
    if cache:
        cp = os.path.join(cache, name)
        if os.path.exists(cp):
            with open(cp, "rb") as f:
                data = f.read()
            if sha(data) == want:
                return data
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    if byte_range:
        req.add_header("Range", "bytes=%d-%d" % byte_range)
    with urllib.request.urlopen(req, timeout=300) as r:
        data = r.read()
    if sha(data) != want:
        raise SystemExit("error: %s has SHA-256 %s, expected %s" % (name, sha(data), want))
    if cache:
        os.makedirs(cache, exist_ok=True)
        with open(os.path.join(cache, name), "wb") as f:
            f.write(data)
    return data


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)


def ort_members(p, data):
    top = p["archive"].rsplit(".zip", 1)[0].rsplit(".tgz", 1)[0] + "/"
    out = {}
    if p["archive"].endswith(".zip"):
        z = zipfile.ZipFile(io.BytesIO(data))
        for m in p["files"]:
            out[m] = z.read(top + m)
    else:
        t = tarfile.open(fileobj=io.BytesIO(data), mode="r:gz")
        for m in p["files"]:
            info = t.getmember(top + m)
            if not info.isfile():
                raise SystemExit("error: %s in %s is not a plain file" % (m, p["archive"]))
            out[m] = t.extractfile(info).read()
    return out


def png_decode(data):
    """8-bit gray or RGB, not interlaced: (w, h, channels, bytes)."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise SystemExit("error: not a PNG")
    i, idat, w = 8, b"", None
    while i < len(data):
        n, t = struct.unpack(">I4s", data[i:i + 8])
        body = data[i + 8:i + 8 + n]
        if t == b"IHDR":
            w, h, bd, ct, _, _, il = struct.unpack(">IIBBBBB", body)
            if bd != 8 or ct not in (0, 2) or il != 0:
                raise SystemExit("error: PNG kind %d/%d/%d" % (bd, ct, il))
            ch = 1 if ct == 0 else 3
        elif t == b"IDAT":
            idat += body
        elif t == b"IEND":
            break
        i += 12 + n
    raw = zlib.decompress(idat)
    stride = w * ch
    out = bytearray(stride * h)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        ft = raw[p]
        line = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        for x in range(stride):
            a = line[x - ch] if x >= ch else 0
            b = prev[x]
            c = prev[x - ch] if x >= ch else 0
            if ft == 1:
                line[x] = (line[x] + a) & 255
            elif ft == 2:
                line[x] = (line[x] + b) & 255
            elif ft == 3:
                line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif ft == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if pa <= pb and pa <= pc else (b if pb <= pc else c)
                line[x] = (line[x] + pr) & 255
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return w, h, ch, bytes(out)


def netpbm(w, h, ch, pix):
    return (b"P5" if ch == 1 else b"P6") + b"\n%d %d\n255\n" % (w, h) + pix


def json_numbers_txt(data):
    """ridge_case.json as plain lines a C test reads with strtod: each key
    and its numbers, flattened."""
    import json
    d = json.loads(data.decode("utf-8"))
    lines = []

    def flat(v):
        if isinstance(v, list):
            for x in v:
                yield from flat(x)
        else:
            yield v
    for k in ("lambda", "center", "epsilon", "embeddings", "coords", "weights", "kernel", "probes", "predictions"):
        vals = list(flat(d[k]))
        lines.append("%s %d %s" % (k, len(vals), " ".join(repr(float(x)) for x in vals)))
    return ("\n".join(lines) + "\n").encode("ascii")


def emb_fp16(emb):
    h = eye_cam_fp16.convert(emb)
    if sha(h) != EMB_FP16_SHA:
        raise SystemExit("error: the converted %s has SHA-256 %s, expected %s" % (EMB_FP16, sha(h), EMB_FP16_SHA))
    return h


def emb_variant(emb, which):
    if which == "fp32":
        return emb
    h = eye_cam_fp16.storage(emb)
    if sha(h) != EMB_FP16W_SHA:
        raise SystemExit("error: the float16-storage embedding has SHA-256 %s, expected %s" % (sha(h), EMB_FP16W_SHA))
    return h


def face_models(cache, web_face_gpu=False):
    """{name: bytes} of the two converted face models, and their sources;
    with web_face_gpu also LM_WEBGPU."""
    task = fetch(TASK_URL, TASK_SHA, cache, "face_landmarker.task")
    z = zipfile.ZipFile(io.BytesIO(task))
    out, src = {}, {}
    for member, (msha, outname, osha) in TASK_MODELS.items():
        data = z.read(member)
        if sha(data) != msha:
            raise SystemExit("error: %s in face_landmarker.task has SHA-256 %s, expected %s" % (member, sha(data), msha))
        onnx = eye_cam_convert.convert(data)
        if sha(onnx) != osha:
            raise SystemExit("error: the converted %s has SHA-256 %s, expected %s" % (outname, sha(onnx), osha))
        out[outname] = onnx
        src[outname] = (member, msha)
        if web_face_gpu and outname == "face_landmarks.onnx":
            gpu = eye_cam_convert.convert(data, webgpu=True)
            if sha(gpu) != LM_WEBGPU_SHA:
                raise SystemExit("error: the converted %s has SHA-256 %s, expected %s" % (LM_WEBGPU, sha(gpu), LM_WEBGPU_SHA))
            out[LM_WEBGPU] = gpu
    return out, src


def do_models(dest, cache, which, web_fp16=False, web_face_gpu=False):
    face, _ = face_models(cache, web_face_gpu)
    for name, data in face.items():
        write(os.path.join(dest, name), data)
    emb = fetch(EMB_URL, EMB_SHA, cache, "eye_embedding.onnx")
    write(os.path.join(dest, "eye_embedding.onnx"), emb_variant(emb, which))
    if web_fp16:
        write(os.path.join(dest, EMB_FP16), emb_fp16(emb))
    return emb


def bundle_bytes(cache, which):
    """The bundle: a ZIP of stored members, every field fixed (time, mode,
    order), so the same inputs give the same bytes."""
    import json
    face, src = face_models(cache)
    emb = emb_variant(fetch(EMB_URL, EMB_SHA, cache, "eye_embedding.onnx"), which)
    lic = {n: fetch(u, h, cache, n) for n, (u, h) in LICENSES.items()}
    files = []
    det_lm = {"face_detector.onnx": ("face_detector", "MediaPipe face detector (BlazeFace short range)"),
              "face_landmarks.onnx": ("face_landmarks", "MediaPipe face landmarks (478 points)")}
    for name, (role, what) in det_lm.items():
        files.append({"name": name, "role": role, "bytes": len(face[name]), "sha256": sha(face[name]),
                      "model": what + ", face_landmarker.task float16 version 1",
                      "source": {"url": TASK_URL, "sha256": TASK_SHA, "member": src[name][0],
                                 "member_sha256": src[name][1]},
                      "changes": "converted from TFLite to ONNX by ysp tools/eye_cam_convert.py (output version 2); "
                                 "the float16 weights kept as float16 behind a Cast",
                      "license": "Apache-2.0", "license_file": "LICENSE-MediaPipe.txt"})
    files.append({"name": "eye_embedding.onnx", "role": "eye_embedding", "bytes": len(emb), "sha256": sha(emb),
                  "model": EMB_NAMES[which], "source": {"url": EMB_URL, "sha256": EMB_SHA},
                  "changes": ("none: the published file" if which == "fp32" else
                              "a modified copy: the weights stored as float16 behind a Cast (float32 compute) "
                              "by ysp tools/eye_cam_fp16.py --storage"),
                  "license": "MIT", "license_file": "LICENSE-saccadejs.txt",
                  "notes": "the training data is not named by its source"})
    for n, (u, h) in LICENSES.items():
        files.append({"name": n, "bytes": len(lic[n]), "sha256": h, "source": {"url": u, "sha256": h}})
    readme = README_TXT.encode("ascii")
    files.append({"name": "README.txt", "bytes": len(readme), "sha256": sha(readme)})
    manifest = {"format": BUNDLE_FORMAT, "name": "ysp eye.h webcam models", "embedding": EMB_NAMES[which],
                "made_by": "ysp tools/vendor_eye_cam.py", "files": files}
    mj = (json.dumps(manifest, indent=1, ensure_ascii=True) + "\n").encode("ascii")
    members = [("manifest.json", mj)] + [(n, face[n]) for n in det_lm] + [("eye_embedding.onnx", emb)]
    members += [(n, lic[n]) for n in LICENSES] + [("README.txt", readme)]
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_STORED) as z:
        for n, data in members:
            zi = zipfile.ZipInfo(n, date_time=(1980, 1, 1, 0, 0, 0))
            zi.compress_type = zipfile.ZIP_STORED
            zi.create_system = 3
            zi.external_attr = 0o100644 << 16
            z.writestr(zi, data)
    b = buf.getvalue()
    want = BUNDLE_SHA.get(which)
    if want is not None and sha(b) != want:
        raise SystemExit("error: the bundle has SHA-256 %s, expected %s" % (sha(b), want))
    return b


README_TXT = """ysp/eye.h's webcam models in one file (docs/eye.md, "The model bundle").
Made by ysp's tools/vendor_eye_cam.py --bundle; manifest.json gives each
file's bytes, SHA-256, source and changes. Set cam.model_dir (or
YSP_EYE_CAM_MODELS) to this file; ysp/eye.h checks every hash before it
loads a model.

face_detector.onnx, face_landmarks.onnx: MediaPipe face_landmarker.task
  (float16, version 1), converted from TFLite to ONNX by
  tools/eye_cam_convert.py, the float16 weights kept as float16.
  Apache-2.0, Google: LICENSE-MediaPipe.txt.
eye_embedding.onnx: saccade.js eye-embedding 1.0.0. MIT, Josh de Leeuw and
  saccade.js contributors (the repository's license, which covers the
  file): LICENSE-saccadejs.txt. Unless manifest.json says "none: the
  published file", a modified copy with float16 weights (float32
  compute), written by tools/eye_cam_fp16.py --storage.
"""


def do_test_data(dest, cache, emb):
    # MediaPipe's own task file, for tests/eye/cam_reference.py
    write(os.path.join(dest, "face_landmarker.task"), fetch(TASK_URL, TASK_SHA, cache, "face_landmarker.task"))
    # the float16 embedding and the published float32 one, for test_eye_cam
    # ort's checks against the models folder's
    write(os.path.join(dest, EMB_FP16), emb_fp16(emb))
    write(os.path.join(dest, EMB_FP32), emb)
    # the bundle of the default models, for test_eye_cam ort's bundle check
    write(os.path.join(dest, BUNDLE), bundle_bytes(cache, "fp16w"))
    for rel, want in SAC_FILES.items():
        data = fetch(SAC_URL % (SAC_COMMIT, rel), want, cache, "saccadejs_" + rel.replace("/", "_"))
        base = os.path.basename(rel)
        if base.endswith(".png"):
            w, h, ch, pix = png_decode(data)
            write(os.path.join(dest, "preproc", base[:-4] + (".pgm" if ch == 1 else ".ppm")), netpbm(w, h, ch, pix))
        elif base == "ridge_case.json":
            write(os.path.join(dest, "preproc", "ridge_case.txt"), json_numbers_txt(data))
        elif base == "cases.json":
            write(os.path.join(dest, "preproc", base), data)
        else:
            write(os.path.join(dest, "saccadejs", base), data)
    ffmpeg = shutil.which("ffmpeg")
    if not ffmpeg:
        print("note: no ffmpeg on PATH, so the face frames are skipped")
        return
    video = fetch(VIDEO_URL, VIDEO_SHA, cache, "medvedev_head.ogv", (0, VIDEO_BYTES - 1))
    vdir = os.path.join(dest, "video")
    write(os.path.join(vdir, "medvedev_head.ogv"), video)
    for name, scale, start, secs in FRAME_SETS:
        vf = "scale=%s:flags=bicubic" % scale if scale else "null"
        cmd = [ffmpeg, "-v", "error", "-nostdin", "-ss", "%.3f" % start, "-t", "%.3f" % secs,
               "-i", os.path.join(vdir, "medvedev_head.ogv"), "-vf", vf, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]
        raw = subprocess.run(cmd, check=True, stdout=subprocess.PIPE).stdout
        w, h = (384, 288) if not scale else tuple(int(v) for v in scale.split(":"))
        n = len(raw) // (w * h * 3)
        if n < 1:
            raise SystemExit("error: ffmpeg gave no frames for %s" % name)
        write(os.path.join(dest, name + ".rgb"), raw[:n * w * h * 3])
        # the frames' times: 25 fps, from the decode's start, in ns
        write(os.path.join(dest, name + ".txt"), ("%d %d %d 40000000\n" % (w, h, n)).encode("ascii"))


def verify(paths):
    bad = 0
    for path, want in paths:
        if not os.path.exists(path):
            print("missing: %s (run with --write)" % os.path.relpath(path, ROOT))
            bad += 1
            continue
        if want is None:
            continue
        with open(path, "rb") as f:
            got = sha(f.read())
        if got != want:
            print("differs: %s has SHA-256 %s, expected %s" % (os.path.relpath(path, ROOT), got, want))
            bad += 1
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--write", action="store_true", help="download, convert and write")
    ap.add_argument("--test-data", action="store_true", help="also the test data (third_party/eye_cam/testdata)")
    ap.add_argument("--cache", help="a folder that keeps the downloads between runs")
    ap.add_argument("--platform", choices=sorted(ORT), help="the runtime's platform (default: the host's)")
    ap.add_argument("--no-runtime", action="store_true", help="skip ONNX Runtime (models only)")
    ap.add_argument("--web-fp16", action="store_true",
                    help="also eye_embedding_fp16.onnx, the float16 embedding examples/web serves to WebGPU")
    ap.add_argument("--web-face-gpu", action="store_true",
                    help="also %s, the landmark model without PRelu examples/web serves to WebGPU" % LM_WEBGPU)
    ap.add_argument("--models-dir", help="write and verify the models here (default: third_party/eye_cam/models)")
    ap.add_argument("--embedding", choices=sorted(EMB_NAMES), default="fp16w",
                    help="the models folder's eye_embedding.onnx: fp16w (float16 storage, the default) or fp32 "
                         "(the published file)")
    ap.add_argument("--bundle", nargs="?", const=os.path.join(ROOT, "third_party", "eye_cam", BUNDLE),
                    help="also the one-file bundle (default third_party/eye_cam/%s)" % BUNDLE)
    a = ap.parse_args()
    plat = a.platform or host_platform()
    models = os.path.abspath(a.models_dir) if a.models_dir else os.path.join(ROOT, "third_party", "eye_cam", "models")
    tdata = os.path.join(ROOT, "third_party", "eye_cam", "testdata")
    ort_dir = os.path.join(ROOT, "third_party", "onnxruntime", plat or "none")
    want = [(os.path.join(models, o), s) for (_, o, s) in TASK_MODELS.values()]
    want.append((os.path.join(models, "eye_embedding.onnx"), EMB_FP16W_SHA if a.embedding == "fp16w" else EMB_SHA))
    if a.bundle:
        want.append((os.path.abspath(a.bundle), BUNDLE_SHA[a.embedding]))
    if a.web_fp16:
        want.append((os.path.join(models, EMB_FP16), EMB_FP16_SHA))
    if a.web_face_gpu:
        want.append((os.path.join(models, LM_WEBGPU), LM_WEBGPU_SHA))
    if a.test_data:
        want.append((os.path.join(tdata, EMB_FP16), EMB_FP16_SHA))
        want.append((os.path.join(tdata, EMB_FP32), EMB_SHA))
        want.append((os.path.join(tdata, BUNDLE), BUNDLE_SHA["fp16w"]))
    if not a.no_runtime:
        if plat not in ORT:
            print("no pinned ONNX Runtime for this platform (%s); use --no-runtime" % sys.platform)
            return 1
        p = ORT[plat]
        want += [(os.path.join(ort_dir, o), s) for (o, s) in p["files"].values()]
    if a.write:
        if not a.no_runtime:
            got = ort_members(p, fetch(ORT_URL % (ORT_TAG, p["archive"]), p["sha256"], a.cache, p["archive"]))
            for m, (outname, h) in p["files"].items():
                if h is not None and sha(got[m]) != h:
                    raise SystemExit("error: %s in %s has SHA-256 %s, expected %s" % (m, p["archive"], sha(got[m]), h))
                write(os.path.join(ort_dir, outname), got[m])
        emb = do_models(models, a.cache, a.embedding, a.web_fp16, a.web_face_gpu)
        if a.bundle:
            write(os.path.abspath(a.bundle), bundle_bytes(a.cache, a.embedding))
        if a.test_data:
            do_test_data(tdata, a.cache, emb)
    bad = verify(want)
    if bad:
        return 1
    print("ok: %d files (%s)" % (len(want), ", ".join(sorted(set(os.path.relpath(os.path.dirname(p_), ROOT)
                                                                   for p_, _ in want)))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
