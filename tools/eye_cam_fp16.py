#!/usr/bin/env python3
"""Write saccade.js's eye embedding as a float16 model for WebGPU.

    uv run --no-project python tools/eye_cam_fp16.py eye_embedding.onnx OUT.onnx

tools/vendor_eye_cam.py --web-fp16 calls convert() on the pinned float32
eye_embedding.onnx and pins the output's SHA-256. examples/web serves the
output to pages that run the embedding on WebGPU, where float16 compute
measured faster on an Intel GPU (docs/web.md). Rigs keep the float32 file.

The result is the graph that onnxruntime.transformers.float16
.convert_float_to_float16(model, keep_io_types=True) makes of this model
(tools/eye_cam_shrink/shrink.py, variant fp16), without its value_info and
with the nodes in topological order. Checked with onnxruntime 1.32.0 and
onnx 1.23.2 (docs/eye_cam_models.md): the same initializers bit for bit,
the same nodes, onnx.checker's full check passes, and ONNX Runtime gives
outputs equal bit for bit on 815 strips. What the output holds:

  - every float32 initializer becomes float16, rounded to nearest even;
    a value that would round to zero becomes the smallest subnormal of its
    sign, and a finite value past 65504 becomes 65504, as that converter does
  - a Cast to float16 after the float32 input, and a Cast to float32 before
    each output, so the caller binds the same float32 buffers

Standard library only, so the Pages and CI jobs need no onnx package: the
protobuf is read here field by field and written back in the same order,
and the output depends only on the input bytes and this file. Anything the
model does not have (another input type, Cast or Constant nodes, tensor or
graph attributes, external or sparse data, float types other than float32)
stops the conversion: a check, not a general converter.
"""
import os
import struct
import sys
from array import array

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eye_cam_convert import _varint, f_bytes, f_varint  # noqa: E402  (beside this file)

FLOAT, INT64, FLOAT16, DOUBLE, BFLOAT16 = 1, 7, 10, 11, 16
ATTR_TENSOR, ATTR_GRAPH, ATTR_TENSORS, ATTR_GRAPHS, ATTR_SPARSE, ATTR_SPARSES, ATTR_TYPE_PROTO = 4, 5, 9, 10, 11, 23, 13

# --- a protobuf reader: (field, wire type, value) in file order ---------------------


def _read_varint(b, i):
    v = s = 0
    while True:
        c = b[i]
        i += 1
        v |= (c & 0x7F) << s
        if c < 0x80:
            return v, i
        s += 7
        if s > 63:
            raise SystemExit("error: a varint longer than 10 bytes")


def fields(b):
    out, i, n = [], 0, len(b)
    while i < n:
        key, i = _read_varint(b, i)
        f, wt = key >> 3, key & 7
        if wt == 0:
            v, i = _read_varint(b, i)
        elif wt == 1:
            v, i = b[i:i + 8], i + 8
        elif wt == 2:
            ln, i = _read_varint(b, i)
            v, i = b[i:i + ln], i + ln
        elif wt == 5:
            v, i = b[i:i + 4], i + 4
        else:
            raise SystemExit("error: protobuf wire type %d" % wt)
        if i > n:
            raise SystemExit("error: a protobuf field runs past its message")
        out.append((f, wt, v))
    return out


def write(fs):
    o = bytearray()
    for f, wt, v in fs:
        o += _varint((f << 3) | wt)
        if wt == 0:
            o += _varint(v)
        elif wt == 2:
            o += _varint(len(v)) + v
        else:
            o += v
    return bytes(o)


def get(fs, f, default=None):
    for g, _, v in fs:
        if g == f:
            return v
    return default


def strs(fs, f):
    return [v.decode("utf-8") for g, _, v in fs if g == f]


# --- the conversion ------------------------------------------------------------------


def to_half(raw):
    """float32 little-endian bytes as float16 bytes, as the converter rounds."""
    x = array("f")
    x.frombytes(raw)
    if sys.byteorder != "little":
        x.byteswap()
    if not len(x):
        return b""
    lo, hi = min(x), max(x)
    if lo != lo or hi != hi:
        raise SystemExit("error: a NaN weight")
    if hi > 65504.0 or lo < -65504.0:
        x = array("f", [65504.0 if 65504.0 < v < float("inf") else -65504.0 if -float("inf") < v < -65504.0 else v
                        for v in x])
    h = array("H", struct.pack("<%de" % len(x), *x))
    if sys.byteorder != "little":
        h.byteswap()
    for i, (hv, v) in enumerate(zip(h, x)):
        if not hv & 0x7FFF and v != 0.0:
            h[i] = 0x8001 if v < 0 else 0x0001
    if sys.byteorder != "little":
        h.byteswap()
    return h.tobytes()


def tensor_fp16(t):
    tf = fields(t)
    if get(tf, 14, 0) or get(tf, 13) is not None:
        raise SystemExit("error: an initializer with external data")
    dt = get(tf, 2, 0)
    if dt in (FLOAT16, DOUBLE, BFLOAT16):
        raise SystemExit("error: an initializer of type %d" % dt)
    if dt != FLOAT:
        return t
    raw = get(tf, 9)
    if raw is None:
        # float_data: packed (wire type 2) or one fixed32 per value
        raw = b"".join(v for f, _, v in tf if f == 4)
    out, put = [], False
    for f, wt, v in tf:
        if f == 2:
            out.append((2, 0, FLOAT16))
        elif f in (4, 9):
            if not put:
                out.append((9, 2, to_half(raw)))
                put = True
        else:
            out.append((f, wt, v))
    return write(out)


def node_fp16(n):
    nf = fields(n)
    if get(nf, 4).decode() in ("Cast", "Constant", "ConstantOfShape", "EyeLike", "RandomNormal", "RandomUniform"):
        raise SystemExit("error: a %s node: not handled here" % get(nf, 4).decode())
    for a in (v for f, _, v in nf if f == 5):
        at = get(fields(a), 20, 0)
        if at in (ATTR_TENSOR, ATTR_GRAPH, ATTR_TENSORS, ATTR_GRAPHS, ATTR_SPARSE, ATTR_SPARSES, ATTR_TYPE_PROTO):
            raise SystemExit("error: node %s has an attribute of type %d" % (get(nf, 3, b"").decode(), at))
    return nf


def elem_type(vi):
    t = get(fields(vi), 2)
    tt = get(fields(t), 1) if t is not None else None
    return get(fields(tt), 1, 0) if tt is not None else 0


def cast_node(src, dst, name, to):
    attr = f_bytes(1, "to") + f_varint(3, to) + f_varint(20, 2)
    return f_bytes(1, src) + f_bytes(2, dst) + f_bytes(3, name) + f_bytes(4, "Cast") + f_bytes(5, attr)


def rename(nf, field, old, new):
    return [(f, wt, new.encode() if f == field and v == old.encode() else v) for f, wt, v in nf]


def convert(onnx_bytes):
    """The float16 model's bytes for the float32 model's bytes."""
    m = fields(onnx_bytes)
    if get(m, 25) is not None or get(m, 20) is not None:
        raise SystemExit("error: the model has functions or training info")
    g = fields(get(m, 7))
    if any(f in (13, 15) for f, _, _ in g):
        raise SystemExit("error: the graph has value_info or sparse initializers")
    inputs = [v for f, _, v in g if f == 11]
    outputs = [v for f, _, v in g if f == 12]
    inits = set(get(fields(v), 8, b"").decode() for f, _, v in g if f == 5)
    nodes = [node_fp16(v) for f, _, v in g if f == 1]
    pre, post = [], []
    k = 0
    for vi in inputs:
        name = get(fields(vi), 1).decode()
        if name in inits:
            continue
        if elem_type(vi) != FLOAT:
            raise SystemExit("error: input %s is not float32" % name)
        new = "graph_input_cast_%d" % k
        nodes = [rename(nf, 1, name, new) for nf in nodes]
        pre.append(cast_node(name, new, "graph_input_cast%d" % k, FLOAT16))
        k += 1
    for k, vi in enumerate(outputs):
        name = get(fields(vi), 1).decode()
        if elem_type(vi) != FLOAT:
            raise SystemExit("error: output %s is not float32" % name)
        new = "graph_output_cast_%d" % k
        nodes = [rename(rename(nf, 2, name, new), 1, name, new) for nf in nodes]
        post.append(cast_node(new, name, "graph_output_cast%d" % k, FLOAT))
    # the input's cast first and the outputs' last, so the nodes stay in
    # topological order (the onnx-based converter appends all three)
    node_bytes = pre + [write(nf) for nf in nodes] + post
    out, put = [], False
    for f, wt, v in g:
        if f == 1:
            if not put:
                out += [(1, 2, n) for n in node_bytes]
                put = True
        elif f == 5:
            out.append((5, 2, tensor_fp16(v)))
        else:
            out.append((f, wt, v))
    return write([(7, 2, write(out)) if f == 7 else (f, wt, v) for f, wt, v in m])


def main():
    if len(sys.argv) != 3:
        print(__doc__.strip().splitlines()[2].strip())
        return 2
    with open(sys.argv[1], "rb") as f:
        data = f.read()
    with open(sys.argv[2], "wb") as f:
        f.write(convert(data))
    return 0


if __name__ == "__main__":
    sys.exit(main())
