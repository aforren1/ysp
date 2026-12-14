#!/usr/bin/env python3
"""Smaller variants of ysp/eye.h's webcam models, and their drift.

The measurements of docs/eye_cam_models.md. A tool, not a dependency: the
header never imports any of this.

    uv run --no-project --python 3.12 --with onnx==1.23.2 \\
        --with onnxruntime==1.32.0 --with onnx-ir==1.2.0 \\
        --with numpy==2.5.5 --with brotli==1.2.1 \\
        python -I -W ignore tools/eye_cam_shrink/shrink.py COMMAND ...

Commands:

  inspect MODEL               bytes of weights per operator and per block
  strips REC OUT              the strips of cam_run's frame records (those with
                              a strip), 144 x 36 bytes each, and REC's
                              reference embeddings beside them (OUT.emb)
  variants MODELS STRIPS OUT  writes OUT/<variant>/ model folders (each with
                              the three file names eye.h opens) and
                              OUT/sizes.tsv (bytes, gzip -9, brotli 11)
  drift STRIPS OUT            reads OUT/<variant>/emb.f32 (cam_run strips
                              output) and prints the embedding drift and the
                              gaze drift of the synthetic calibrations
  facedrift MODELS DUMP OUT   the face models' raw outputs on DUMP_det.f32 and
                              DUMP_lm.f32 (cam_run with CAM_RUN_DUMP), each
                              variant against the float32 model
  extra MODELS STRIPS OUT     the combinations with emb_qdq8conv, and the noise
                              yardsticks (OUT/yard_*/strips.u8: run cam_run
                              strips on them with emb_fp32 into emb.f32)
  lmdrift REF.rec VAR.rec...  landmarks, strips and embeddings of whole
                              pipeline runs (cam_run frames) against REF

Every input is data: nothing here executes what it reads. Run with -I.
"""
import gzip
import hashlib
import os
import re
import sys
from collections import Counter, defaultdict

import numpy as np

EMB = "eye_embedding.onnx"
DET = "face_detector.onnx"
LM = "face_landmarks.onnx"
NLM = 478
STRIP = 144 * 36
REC_FLOATS = 2 + 3 * NLM + 4 + 2 + 128
SCREEN = (1920, 1080)
LAMBDA = 3.0
EPS = 1e-7
GRID13 = [(0.05, 0.05), (0.5, 0.05), (0.95, 0.05), (0.05, 0.5), (0.5, 0.5), (0.95, 0.5), (0.05, 0.95), (0.5, 0.95),
          (0.95, 0.95), (0.275, 0.275), (0.725, 0.275), (0.275, 0.725), (0.725, 0.725)]


def onnx_mod():
    import onnx
    return onnx


# --- sizes ---------------------------------------------------------------------------

def sizes_of(path):
    import brotli
    with open(path, "rb") as f:
        b = f.read()
    return len(b), len(gzip.compress(b, 9, mtime=0)), len(brotli.compress(b, quality=11)), hashlib.sha256(b).hexdigest()


# --- inspect -------------------------------------------------------------------------

def block_of(name):
    for pat in (r"stage\d_block\d", r"stem_conv", r"transformer_mha_\d", r"transformer_mlp_\d", r"pool_attention",
                r"Calibration_Weights", r"dense_\d", r"token_\w+?_\d"):
        m = re.search(pat, name)
        if m:
            s = m.group(0)
            s = re.sub(r"stage(\d)_block\d", r"stage\1 convs", s)
            s = re.sub(r"transformer_(mha|mlp)_\d", r"transformer \1 (4 blocks)", s)
            return s
    return "other"


def cmd_inspect(path):
    onnx = onnx_mod()
    from onnx import numpy_helper
    m = onnx.load(path)
    g = m.graph
    inits = {t.name: numpy_helper.to_array(t) for t in g.initializer}
    used = set(i for n in g.node for i in n.input)
    cons = defaultdict(set)
    for n in g.node:
        for i in n.input:
            if i in inits:
                cons[i].add(n.op_type)
    total = sum(a.nbytes for a in inits.values())
    params = sum(a.size for a in inits.values() if a.dtype.kind == "f")
    print("%s: %d bytes on disk, %d in initializers (%d), %d float parameters, %d nodes" %
          (os.path.basename(path), os.path.getsize(path), total, len(inits), params, len(g.node)))
    print("operators:", dict(Counter(n.op_type for n in g.node)))
    print("unused initializers:", sum(1 for k in inits if k not in used))
    byop, byblock = Counter(), Counter()
    for k, a in inits.items():
        byop[",".join(sorted(cons.get(k, {"(unused)"})))] += a.nbytes
        byblock[block_of(k)] += a.nbytes
    print("bytes by consumer:")
    for k, v in byop.most_common():
        print("  %-28s %10d  %5.1f %%" % (k, v, 100.0 * v / total))
    print("bytes by block:")
    for k, v in byblock.most_common():
        print("  %-28s %10d  %5.1f %%" % (k, v, 100.0 * v / total))
    big = sorted(((a.nbytes, k, a.shape) for k, a in inits.items()), reverse=True)[:6]
    print("largest:")
    for b, k, s in big:
        print("  %10d %s %s" % (b, s, k[-70:]))


# --- strips --------------------------------------------------------------------------

def read_rec(path):
    raw = np.fromfile(path, dtype=np.uint8)
    per = REC_FLOATS * 4 + STRIP
    n = raw.size // per
    raw = raw[:n * per].reshape(n, per)
    f = raw[:, :REC_FLOATS * 4].copy().view(np.float32)
    strips = raw[:, REC_FLOATS * 4:]
    k = 2 + 3 * NLM
    return {
        "face": f[:, 0] > 0, "presence": f[:, 1], "lm": f[:, 2:k].reshape(n, NLM, 3), "box": f[:, k:k + 4],
        "ok": f[:, k + 4] > 0, "w": f[:, k + 5], "emb": f[:, k + 6:k + 6 + 128], "strip": strips,
    }


def cmd_strips(rec, out):
    r = read_rec(rec)
    ok = r["ok"]
    r["strip"][ok].tofile(out)
    np.concatenate([r["w"][ok, None], r["emb"][ok]], axis=1).astype(np.float32).tofile(out + ".emb")
    print("%d strips of %d frames to %s" % (ok.sum(), ok.size, out))


def read_strips(path):
    s = np.fromfile(path, dtype=np.uint8)
    return s.reshape(-1, 36, 144, 1).astype(np.float32)


# --- graph edits ---------------------------------------------------------------------

def store_fp16(model, min_elems=16, only_ops=None):
    """Float32 weights stored as float16, each behind a Cast to float32.
    ONNX Runtime folds the Casts when it loads the session (constant folding
    is in every optimization level above 0), so the compute stays float32."""
    onnx = onnx_mod()
    from onnx import helper, numpy_helper
    g = model.graph
    casts, keep = [], []
    lossless = True
    users = set(i for n in g.node if only_ops is None or n.op_type in only_ops for i in n.input)
    for t in g.initializer:
        a = numpy_helper.to_array(t)
        if a.dtype == np.float32 and a.size >= min_elems and t.name in users:
            h = a.astype(np.float16)
            lossless &= bool(np.array_equal(h.astype(np.float32), a))
            keep.append(numpy_helper.from_array(h, t.name + "__f16"))
            casts.append(helper.make_node("Cast", [t.name + "__f16"], [t.name], to=onnx.TensorProto.FLOAT,
                                          name=t.name + "__cast"))
        else:
            keep.append(t)
    del g.initializer[:]
    g.initializer.extend(keep)
    nodes = casts + list(g.node)
    del g.node[:]
    g.node.extend(nodes)
    return model, lossless


def gemm_to_matmul(model):
    """Gemm (alpha 1, beta 1, no transposes) as MatMul then Add, so the
    weight-only quantizers, which take MatMul only, reach those weights."""
    from onnx import helper
    g = model.graph
    nodes = []
    for n in g.node:
        at = {a.name: helper.get_attribute_value(a) for a in n.attribute}
        if n.op_type == "Gemm" and at.get("alpha", 1.0) == 1.0 and at.get("beta", 1.0) == 1.0 and \
                not at.get("transA", 0) and not at.get("transB", 0):
            if len(n.input) == 3 and n.input[2]:
                mid = n.output[0] + "__mm"
                nodes.append(helper.make_node("MatMul", [n.input[0], n.input[1]], [mid], name=n.name + "__mm"))
                nodes.append(helper.make_node("Add", [mid, n.input[2]], [n.output[0]], name=n.name + "__add"))
            else:
                nodes.append(helper.make_node("MatMul", [n.input[0], n.input[1]], [n.output[0]], name=n.name))
        else:
            nodes.append(n)
    del g.node[:]
    g.node.extend(nodes)
    return model


def weight_dq_int8(model, min_elems=1024):
    """Weight-only INT8: each Conv, MatMul and Gemm weight as int8 with a
    symmetric scale per output channel, behind a DequantizeLinear. The
    activations stay float32. ONNX Runtime does not fold DequantizeLinear
    (it keeps it for its QDQ fusions), so the dequantization runs per frame."""
    onnx = onnx_mod()
    from onnx import helper, numpy_helper
    g = model.graph
    inits = {t.name: t for t in g.initializer}
    axis_of = {}
    for n in g.node:
        if n.op_type == "Conv" and n.input[1] in inits:
            axis_of[n.input[1]] = 0          # [out, in, kh, kw]
        elif n.op_type in ("MatMul", "Gemm") and n.input[1] in inits:
            axis_of[n.input[1]] = 1          # [in, out]
    keep, dqs = [], []
    for t in g.initializer:
        a = numpy_helper.to_array(t)
        if t.name in axis_of and a.dtype == np.float32 and a.size >= min_elems:
            ax = axis_of[t.name]
            red = tuple(i for i in range(a.ndim) if i != ax)
            amax = np.abs(a).max(axis=red)
            scale = np.where(amax > 0, amax / 127.0, 1.0).astype(np.float32)
            shp = [1] * a.ndim
            shp[ax] = -1
            q = np.clip(np.rint(a / scale.reshape(shp)), -127, 127).astype(np.int8)
            keep.append(numpy_helper.from_array(q, t.name + "__q"))
            keep.append(numpy_helper.from_array(scale, t.name + "__s"))
            dqs.append(helper.make_node("DequantizeLinear", [t.name + "__q", t.name + "__s"], [t.name], axis=ax,
                                        name=t.name + "__dq"))
        else:
            keep.append(t)
    del g.initializer[:]
    g.initializer.extend(keep)
    nodes = dqs + list(g.node)
    del g.node[:]
    g.node.extend(nodes)
    for o in model.opset_import:
        if o.domain in ("", "ai.onnx") and o.version < 13:
            o.version = 13    # DequantizeLinear's axis
    return model


def fp16_compute(model):
    # onnxruntime's copy of the converter: onnxconverter-common 1.16.0's left
    # the embedding's last Gemm with a float32 and a float16 input
    from onnxruntime.transformers import float16
    return float16.convert_float_to_float16(model, keep_io_types=True)


def nbits(model, bits, block):
    from onnxruntime.quantization.matmul_nbits_quantizer import DefaultWeightOnlyQuantConfig, MatMulNBitsQuantizer
    cfg = DefaultWeightOnlyQuantConfig(block_size=block, is_symmetric=True, bits=bits)
    import logging
    logging.getLogger("onnxruntime.quantization.matmul_nbits_quantizer").setLevel(logging.WARNING)
    q = MatMulNBitsQuantizer(model, algo_config=cfg)
    q.process()
    return q.model.model


class StripReader:
    def __init__(self, x, name="eye_image"):
        self.x, self.i, self.name = x, 0, name

    def get_next(self):
        if self.i >= len(self.x):
            return None
        self.i += 1
        return {self.name: self.x[self.i - 1:self.i]}

    def rewind(self):
        self.i = 0


def save(model, path):
    onnx = onnx_mod()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    onnx.save(model, path)


def link_face(models, d):
    for f in (DET, LM):
        p = os.path.join(d, f)
        if not os.path.exists(p):
            os.symlink(os.path.join(models, f), p)


def link_emb(models, d):
    p = os.path.join(d, EMB)
    if not os.path.exists(p):
        os.symlink(os.path.join(models, EMB), p)


def cmd_variants(models, strips_path, out):
    onnx = onnx_mod()
    from onnxruntime.quantization import (CalibrationMethod, QuantFormat, QuantType, quantize_dynamic,
                                          quantize_static)
    from onnxruntime.quantization.shape_inference import quant_pre_process
    os.makedirs(out, exist_ok=True)
    src = os.path.join(models, EMB)
    x = read_strips(strips_path)
    # calibration on the first 40 % of the clip (time order), drift on all
    cal = x[: int(0.4 * len(x))][::2]
    made = {}

    def emb_dir(name):
        d = os.path.join(out, "emb_" + name)
        os.makedirs(d, exist_ok=True)
        link_face(models, d)
        return d

    d = emb_dir("fp32")
    link_emb(models, d)
    made["emb_fp32"] = os.path.join(d, EMB)

    m, lossless = store_fp16(onnx.load(src))
    save(m, os.path.join(emb_dir("fp16w"), EMB))
    print("emb fp16 storage: lossless %s" % lossless)

    save(fp16_compute(onnx.load(src)), os.path.join(emb_dir("fp16"), EMB))

    pre = os.path.join(out, "emb_pre.onnx")
    quant_pre_process(src, pre, skip_symbolic_shape=True)

    # the pre-processing's fused nodes have no inferred type: say float
    xo = {"DefaultTensorType": onnx.TensorProto.FLOAT}
    # a Gemm after com.microsoft Gelu gets no input scale, so its int32 bias
    # cannot be computed: biases stay float
    xq = dict(xo, QuantizeBias=False)
    quantize_dynamic(pre, os.path.join(emb_dir("dyn8"), EMB), weight_type=QuantType.QInt8, extra_options=xo)
    quantize_dynamic(pre, os.path.join(emb_dir("dyn8mm"), EMB), weight_type=QuantType.QInt8,
                     op_types_to_quantize=["MatMul"], extra_options=xo)

    quantize_static(pre, os.path.join(emb_dir("qdq8"), EMB), StripReader(cal), quant_format=QuantFormat.QDQ,
                    per_channel=True, activation_type=QuantType.QUInt8, weight_type=QuantType.QInt8,
                    calibrate_method=CalibrationMethod.MinMax, extra_options=xq)
    quantize_static(pre, os.path.join(emb_dir("qdq8conv"), EMB), StripReader(cal), quant_format=QuantFormat.QDQ,
                    per_channel=True, activation_type=QuantType.QUInt8, weight_type=QuantType.QInt8,
                    calibrate_method=CalibrationMethod.MinMax, op_types_to_quantize=["Conv"], extra_options=xq)

    save(weight_dq_int8(onnx.load(src)), os.path.join(emb_dir("w8dq"), EMB))

    for bits, block in ((4, 32), (8, 32)):
        m = nbits(gemm_to_matmul(onnx.load(src)), bits, block)
        save(m, os.path.join(emb_dir("nb%d" % bits), EMB))
        m2, _ = store_fp16(m)              # and the Conv weights as float16 on disk
        save(m2, os.path.join(emb_dir("nb%d_fp16w" % bits), EMB))

    # the face models
    for f in (DET, LM):
        tag = "det" if f == DET else "lm"
        base = os.path.join(models, f)
        d = os.path.join(out, "%s_fp32" % tag)
        os.makedirs(d, exist_ok=True)
        m, lossless = store_fp16(onnx.load(base))
        save(m, os.path.join(out, "%s_fp16w" % tag, f))
        print("%s fp16 storage: lossless %s" % (f, lossless))
        save(fp16_compute(onnx.load(base)), os.path.join(out, "%s_fp16" % tag, f))
        os.makedirs(os.path.join(out, "%s_dyn8" % tag), exist_ok=True)
        quantize_dynamic(base, os.path.join(out, "%s_dyn8" % tag, f), weight_type=QuantType.QInt8)
        save(weight_dq_int8(onnx.load(base)), os.path.join(out, "%s_w8dq" % tag, f))
    # folders eye.h can open: each face variant with the other two models
    for name in sorted(os.listdir(out)):
        d = os.path.join(out, name)
        if not os.path.isdir(d) or name.startswith("emb_"):
            continue
        tag, f = (name.split("_")[0], DET if name.startswith("det") else LM)
        for g in (DET, LM, EMB):
            p = os.path.join(d, g)
            if not os.path.exists(p):
                os.symlink(os.path.join(models, g), p)

    write_sizes(out)


def write_sizes(out):
    """OUT/sizes.tsv; a row whose file has the same SHA-256 is reused
    (brotli at quality 11 takes about 20 s for the 20 MB model)."""
    old = {}
    tsv = os.path.join(out, "sizes.tsv")
    if os.path.exists(tsv):
        with open(tsv, "r", encoding="ascii") as f:
            for line in f.read().splitlines()[1:]:
                c = line.split("\t")
                old[c[5]] = (int(c[2]), int(c[3]), int(c[4]))
    rows = []
    for name in sorted(os.listdir(out)):
        d = os.path.join(out, name)
        if not os.path.isdir(d) or not name.startswith(("emb_", "det_", "lm_")):
            continue
        f = EMB if name.startswith("emb_") else (DET if name.startswith("det") else LM)
        p = os.path.join(d, f)
        with open(p, "rb") as fi:
            h = hashlib.sha256(fi.read()).hexdigest()
        b, gz, br = old[h] if h in old else sizes_of(p)[:3]
        rows.append("%s\t%s\t%d\t%d\t%d\t%s\n" % (name, f, b, gz, br, h))
        print("%-16s %-20s %10d gzip %10d brotli %10d" % (name, f, b, gz, br))
    with open(tsv, "w", newline="\n") as fo:
        fo.write("variant\tfile\tbytes\tgzip9\tbrotli11\tsha256\n")
        fo.writelines(rows)


def cmd_extra(models, strips_path, out):
    """Combinations of the first round's best, and the yardsticks: the
    strips with camera-like noise, for the float32 model."""
    onnx = onnx_mod()
    from onnx import numpy_helper
    qdq = os.path.join(out, "emb_qdq8conv", EMB)

    def emb_dir(name):
        d = os.path.join(out, "emb_" + name)
        os.makedirs(d, exist_ok=True)
        link_face(models, d)
        return d

    m, _ = store_fp16(onnx.load(qdq), only_ops=("MatMul", "Gemm"))
    save(m, os.path.join(emb_dir("qdq8conv_fp16w"), EMB))
    m = nbits(gemm_to_matmul(onnx.load(qdq)), 8, 32)
    save(m, os.path.join(emb_dir("qdq8conv_nb8"), EMB))
    m = nbits(gemm_to_matmul(onnx.load(qdq)), 4, 32)
    save(m, os.path.join(emb_dir("qdq8conv_nb4"), EMB))
    s = np.fromfile(strips_path, dtype=np.uint8)
    rng = np.random.default_rng(11)
    for name, noise in (("u1", rng.integers(-1, 2, s.size)), ("g2", np.rint(rng.normal(0, 2, s.size)))):
        d = os.path.join(out, "yard_" + name)
        os.makedirs(d, exist_ok=True)
        np.clip(s.astype(int) + noise.astype(int), 0, 255).astype(np.uint8).tofile(os.path.join(d, "strips.u8"))
    write_sizes(out)


# --- the ridge, as eye.h fits it ---------------------------------------------------

def row_weights(w_raw, point, npoints):
    psum = np.zeros(npoints)
    np.add.at(psum, point, w_raw)
    w = np.where(psum[point] > 1e-6, w_raw.astype(np.float64), 1.0)
    return w / w.mean()


def ridge(e, tx, ty, w, lam=LAMBDA, center=0.5):
    s = np.sqrt(w + EPS)
    x = e.astype(np.float64) * s[:, None]
    y = np.stack([(tx - center) * s, (ty - center) * s], axis=1)
    a = x.T @ x + lam * np.eye(e.shape[1])
    return np.linalg.solve(a, x.T @ y).astype(np.float32)


def predict(e, k, center=0.5):
    return e.astype(np.float64) @ k.astype(np.float64) + center


def px(g):
    return g * np.array(SCREEN, dtype=np.float64)


def calibrations(e_ref, n):
    """Two synthetic target sets for the n frames (not gaze: the clip has
    no gaze labels). time13: the clip cut in 13 runs of frames in time order,
    each run given one of saccade.js's 13 targets, as a calibration orders
    them. pc: the reference embeddings' first two principal components,
    scaled so the frames span 5 to 95 % of the screen."""
    point = np.minimum((np.arange(n) * 13) // n, 12)
    t13 = np.array([GRID13[p] for p in point])
    c = e_ref - e_ref.mean(0)
    _, _, vt = np.linalg.svd(c, full_matrices=False)
    p = c @ vt[:2].T
    p = (p - p.min(0)) / (p.max(0) - p.min(0))
    tpc = 0.05 + 0.9 * p
    return {"time13": (t13, point, 13), "pc": (tpc, np.zeros(n, dtype=int), 1)}


def stats(d):
    d = np.asarray(d)
    return np.median(d), np.percentile(d, 95), d.max()


def cmd_drift(strips_path, out):
    ref = np.fromfile(os.path.join(out, "emb_fp32", "emb.f32"), dtype=np.float32).reshape(-1, 129)
    n = ref.shape[0]
    w_ref, e_ref = ref[:, 0], ref[:, 1:]
    cals = calibrations(e_ref, n)
    even, odd = np.arange(0, n, 2), np.arange(1, n, 2)
    base = {}
    for cname, (t, point, npts) in cals.items():
        w = row_weights(w_ref, point, npts)
        k = ridge(e_ref, t[:, 0], t[:, 1], w)
        g = px(predict(e_ref, k))
        res = np.linalg.norm(g - px(t), axis=1)
        jit = np.linalg.norm(np.diff(g, axis=0), axis=1)
        we = row_weights(w_ref[even], point[even], npts)
        ke = ridge(e_ref[even], t[even, 0], t[even, 1], we)
        base[cname] = (k, ke)
        print("calibration %s: the fit's residual median %.0f px; frame-to-frame gaze change of the float32 model "
              "median %.1f px, p95 %.1f" % (cname, np.median(res), np.median(jit), np.percentile(jit, 95)))
    print()
    print("variant | emb max abs | cosine min | rel L2 mean | cal_weight max abs | "
          "gaze, ref map (time13) med/p95/max px | own map, held out (time13) med/p95/max px | "
          "ref map (pc) med/p95/max | own map (pc) med/p95/max")
    for name in sorted(os.listdir(out)):
        p = os.path.join(out, name, "emb.f32")
        if not name.startswith(("emb_", "yard_")) or not os.path.exists(p):
            continue
        v = np.fromfile(p, dtype=np.float32).reshape(-1, 129)
        w_v, e_v = v[:, 0], v[:, 1:]
        dmax = np.abs(e_v - e_ref).max()
        cos = (e_v * e_ref).sum(1) / (np.linalg.norm(e_v, axis=1) * np.linalg.norm(e_ref, axis=1))
        rel = np.linalg.norm(e_v - e_ref, axis=1) / np.linalg.norm(e_ref, axis=1)
        dw = np.abs(w_v - w_ref).max()
        cols = []
        for cname, (t, point, npts) in cals.items():
            k, ke = base[cname]
            d_ref = np.linalg.norm(px(predict(e_v, k)) - px(predict(e_ref, k)), axis=1)
            wv = row_weights(w_v[even], point[even], npts)
            kv = ridge(e_v[even], t[even, 0], t[even, 1], wv)
            d_own = np.linalg.norm(px(predict(e_v[odd], kv)) - px(predict(e_ref[odd], ke)), axis=1)
            cols.append("%.1f/%.1f/%.1f" % stats(d_ref))
            cols.append("%.1f/%.1f/%.1f" % stats(d_own))
        print("%s | %.3g | %.6f | %.4f | %.3g | %s" % (name, dmax, cos.min(), rel.mean(), dw, " | ".join(cols)))


# --- the face models' raw outputs ------------------------------------------------------

def session(path, threads=2):
    import onnxruntime as ort
    so = ort.SessionOptions()
    so.intra_op_num_threads = threads
    so.inter_op_num_threads = 1
    so.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    so.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
    so.add_session_config_entry("session.intra_op.allow_spinning", "0")
    so.log_severity_level = 3
    return ort.InferenceSession(path, so, providers=["CPUExecutionProvider"])


def run_all(path, x):
    s = session(path)
    name = s.get_inputs()[0].name
    outs = [s.run(None, {name: x[i:i + 1]}) for i in range(len(x))]
    return [np.concatenate([o[j] for o in outs]) for j in range(len(outs[0]))]


def cmd_facedrift(models, dump, out):
    det = np.fromfile(dump + "_det.f32", dtype=np.float32).reshape(-1, 3, 128, 128)
    lm = np.fromfile(dump + "_lm.f32", dtype=np.float32).reshape(-1, 3, 256, 256)
    rng = np.random.default_rng(7)
    lm_rand = rng.random((16, 3, 256, 256), dtype=np.float32)
    print("inputs: %d real crops (and 16 uniform random)" % len(lm))
    r_det = run_all(os.path.join(models, DET), det)
    r_lm = run_all(os.path.join(models, LM), lm)
    r_lmr = run_all(os.path.join(models, LM), lm_rand)
    sig = lambda v: 1.0 / (1.0 + np.exp(-np.clip(v, -100, 100)))  # noqa: E731
    for name in sorted(os.listdir(out)):
        d = os.path.join(out, name)
        if name.startswith("lm_") and name != "lm_fp32":
            o = run_all(os.path.join(d, LM), lm)
            xy = o[0].reshape(-1, NLM, 3)[:, :, :2]
            xy0 = r_lm[0].reshape(-1, NLM, 3)[:, :, :2]
            dist = np.linalg.norm(xy - xy0, axis=2)
            pres = np.abs(sig(o[1]) - sig(r_lm[1])).max()
            orr = run_all(os.path.join(d, LM), lm_rand)
            dr = np.linalg.norm(orr[0].reshape(-1, NLM, 3)[:, :, :2] - r_lmr[0].reshape(-1, NLM, 3)[:, :, :2], axis=2)
            print("%-10s landmarks px of the 256 px input: mean %.4f, p99 %.4f, max %.4f; face score max %.2g; "
                  "random inputs max %.4f px; bit-exact %s" %
                  (name, dist.mean(), np.percentile(dist, 99), dist.max(), pres, dr.max(),
                   bool(np.array_equal(o[0], r_lm[0]))))
        if name.startswith("det_") and name != "det_fp32":
            o = run_all(os.path.join(d, DET), det)
            sc0, sc = sig(r_det[1]), sig(o[1])
            best = sc0.reshape(len(det), -1).argmax(1)
            box0 = r_det[0].reshape(len(det), 896, 16)[np.arange(len(det)), best]
            box = o[0].reshape(len(det), 896, 16)[np.arange(len(det)), best]
            print("%-10s detector: regressors max abs %.4g (best anchor's box and keypoints, px of 128: max %.4f), "
                  "scores max abs %.3g, best anchor kept %d of %d; bit-exact %s" %
                  (name, np.abs(o[0] - r_det[0]).max(), np.abs(box - box0).max(), np.abs(sc - sc0).max(),
                   int((sc.reshape(len(det), -1).argmax(1) == best).sum()), len(det),
                   bool(np.array_equal(o[0], r_det[0]))))


def cmd_lmdrift(refp, *vars_):
    ref = read_rec(refp)
    for vp in vars_:
        v = read_rec(vp)
        both = ref["face"] & v["face"]
        d = np.linalg.norm((v["lm"][both, :, :2] - ref["lm"][both, :, :2]) * np.array([384.0, 288.0]), axis=2)
        ok = ref["ok"] & v["ok"]
        sd = np.abs(v["strip"][ok].astype(int) - ref["strip"][ok].astype(int))
        rel = np.linalg.norm(v["emb"][ok] - ref["emb"][ok], axis=1) / np.linalg.norm(ref["emb"][ok], axis=1)
        print("%s: frames with a face %d/%d; landmarks px of the 384 px frame mean %.4f max %.4f; strips differ in "
              "%.2f %% of pixels (mean |diff| %.3f levels); embedding rel L2 mean %.4f max %.4f" %
              (os.path.relpath(vp), both.sum(), ref["face"].sum(), d.mean(), d.max(), 100.0 * (sd > 0).mean(),
               sd.mean(), rel.mean(), rel.max()))


def main():
    a = sys.argv[1:]
    cmds = {"inspect": cmd_inspect, "strips": cmd_strips, "variants": cmd_variants, "drift": cmd_drift,
            "facedrift": cmd_facedrift, "extra": cmd_extra, "lmdrift": cmd_lmdrift}
    if not a or a[0] not in cmds:
        print(__doc__)
        return 2
    return cmds[a[0]](*a[1:])


if __name__ == "__main__":
    sys.exit(main())
