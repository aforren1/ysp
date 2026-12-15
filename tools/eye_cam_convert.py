#!/usr/bin/env python3
"""Convert MediaPipe's face detector and face landmark TFLite models to ONNX.

    uv run --no-project python tools/eye_cam_convert.py [--fp32] IN.tflite OUT.onnx

tools/vendor_eye_cam.py calls convert() on the two models it takes out of
MediaPipe's face_landmarker.task, so that ysp/eye.h's webcam backend runs
every model in one runtime (ONNX Runtime). Standard library only: the
TFLite flatbuffer is read and the ONNX protobuf is written here, so the
output bytes depend only on the input bytes and this file, and the vendor
script pins their SHA-256.

Only the operators of those two models are converted (CONV_2D,
DEPTHWISE_CONV_2D, ADD, RELU, PRELU, PAD, MAX_POOL_2D, RESHAPE,
CONCATENATION, LOGISTIC, and DEQUANTIZE of float16 constants); any other
operator stops the conversion with its name. Activations stay in NCHW
inside the graph, so the ONNX input is [1, 3, H, W] (planar RGB), not
TFLite's [1, H, W, 3]. Outputs keep the TFLite names and shapes. SAME
padding is written as explicit pads computed from the static shapes, as
TensorFlow pads (the extra row or column at the end).

A constant that MediaPipe stores as float16 (a DEQUANTIZE of a float16
tensor) stays float16 in the ONNX file, behind a Cast to float32, when it
has 16 values or more. ONNX Runtime folds each Cast when it loads the
session, so the kernels and the outputs are those of float32 weights, bit
for bit, and the file is half the size (docs/eye_cam_models.md, "The face
models"). --fp32 writes every constant as float32, as before (output
version 1), for comparisons.
"""
import struct
import sys
from array import array

# --- a flatbuffer reader (only what the TFLite schema needs) ------------------


class Table:
    def __init__(self, buf, pos):
        self.buf = buf
        self.pos = pos
        vt = pos - struct.unpack_from("<i", buf, pos)[0]
        self.vt = vt
        self.vt_len = struct.unpack_from("<H", buf, vt)[0]

    def _off(self, field):
        o = 4 + 2 * field
        if o >= self.vt_len:
            return 0
        return struct.unpack_from("<H", self.buf, self.vt + o)[0]

    def scalar(self, field, fmt, default=0):
        o = self._off(field)
        return struct.unpack_from("<" + fmt, self.buf, self.pos + o)[0] if o else default

    def _ind(self, field):
        o = self._off(field)
        if not o:
            return None
        p = self.pos + o
        return p + struct.unpack_from("<I", self.buf, p)[0]

    def table(self, field):
        p = self._ind(field)
        return Table(self.buf, p) if p is not None else None

    def vector(self, field):
        """(start, length) of a vector, or (0, 0)."""
        p = self._ind(field)
        if p is None:
            return 0, 0
        return p + 4, struct.unpack_from("<I", self.buf, p)[0]

    def vec_scalars(self, field, fmt):
        start, n = self.vector(field)
        size = struct.calcsize("<" + fmt)
        return [struct.unpack_from("<" + fmt, self.buf, start + i * size)[0] for i in range(n)]

    def vec_tables(self, field):
        start, n = self.vector(field)
        out = []
        for i in range(n):
            p = start + 4 * i
            out.append(Table(self.buf, p + struct.unpack_from("<I", self.buf, p)[0]))
        return out

    def vec_bytes(self, field):
        start, n = self.vector(field)
        return self.buf[start:start + n]

    def string(self, field):
        b = self.vec_bytes(field)
        return b.decode("utf-8") if b else ""


# TFLite schema (schema.fbs) operator codes and enums used here
ADD, CONCATENATION, CONV_2D, DEPTHWISE_CONV_2D, DEQUANTIZE = 0, 2, 3, 4, 6
LOGISTIC, MAX_POOL_2D, RELU, RESHAPE, PAD, PRELU = 14, 17, 19, 22, 34, 54
OP_NAMES = {ADD: "ADD", CONCATENATION: "CONCATENATION", CONV_2D: "CONV_2D", DEPTHWISE_CONV_2D: "DEPTHWISE_CONV_2D",
            DEQUANTIZE: "DEQUANTIZE", LOGISTIC: "LOGISTIC", MAX_POOL_2D: "MAX_POOL_2D", RELU: "RELU",
            RESHAPE: "RESHAPE", PAD: "PAD", PRELU: "PRELU"}
T_FLOAT32, T_FLOAT16, T_INT32, T_INT64 = 0, 1, 2, 4
# a smaller float16 constant would cost more in its Cast node than it saves
HALF_MIN = 16
ACT_NONE, ACT_RELU, ACT_RELU6 = 0, 1, 3
PAD_SAME, PAD_VALID = 0, 1

# --- an ONNX protobuf writer ------------------------------------------------------


def _varint(v):
    if v < 0:
        v += 1 << 64
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def f_varint(field, v):
    return _varint(field << 3) + _varint(v)


def f_bytes(field, b):
    if isinstance(b, str):
        b = b.encode("utf-8")
    return _varint((field << 3) | 2) + _varint(len(b)) + b


def f_float(field, v):
    return _varint((field << 3) | 5) + struct.pack("<f", v)


ONNX_FLOAT, ONNX_INT64, ONNX_FLOAT16 = 1, 7, 10


def tensor_proto(name, dims, dtype, raw):
    b = b"".join(f_varint(1, d) for d in dims)
    b += f_varint(2, dtype) + f_bytes(8, name) + f_bytes(9, raw)
    return b


def attr_int(name, v):
    return f_bytes(1, name) + f_varint(3, v) + f_varint(20, 2)


def attr_ints(name, vs):
    return f_bytes(1, name) + b"".join(f_varint(8, v) for v in vs) + f_varint(20, 7)


def node_proto(op, inputs, outputs, name, attrs=()):
    b = b"".join(f_bytes(1, i) for i in inputs) + b"".join(f_bytes(2, o) for o in outputs)
    b += f_bytes(3, name) + f_bytes(4, op)
    b += b"".join(f_bytes(5, a) for a in attrs)
    return b


def value_info(name, dims):
    shape = b"".join(f_bytes(1, f_varint(1, d)) for d in dims)
    tensor_type = f_varint(1, ONNX_FLOAT) + f_bytes(2, shape)
    return f_bytes(1, name) + f_bytes(2, f_bytes(1, tensor_type))


# --- the conversion -----------------------------------------------------------------


class Const:
    """A constant: float values (array('f')) or ints (list), with TFLite's
    shape. half: every value came from a float16 tensor, so float16 holds it
    exactly."""

    def __init__(self, shape, values, half=False):
        self.shape = list(shape)
        self.values = values
        self.half = half


def _prod(xs):
    p = 1
    for x in xs:
        p *= x
    return p


def _transpose(values, shape, perm):
    """values in row-major `shape` -> row-major shape[perm]."""
    n = len(shape)
    out_shape = [shape[p] for p in perm]
    strides = [0] * n
    s = 1
    for i in range(n - 1, -1, -1):
        strides[i] = s
        s *= shape[i]
    src_strides = [strides[p] for p in perm]
    out = array("f", bytes(4 * len(values)))
    idx = [0] * n
    k = 0
    total = len(values)
    off = 0
    while k < total:
        out[k] = values[off]
        k += 1
        # odometer over the output index
        d = n - 1
        while d >= 0:
            idx[d] += 1
            off += src_strides[d]
            if idx[d] < out_shape[d]:
                break
            off -= src_strides[d] * out_shape[d]
            idx[d] = 0
            d -= 1
    return out


def _same_pads(in_size, k, stride, dil):
    out = (in_size + stride - 1) // stride
    total = max((out - 1) * stride + (k - 1) * dil + 1 - in_size, 0)
    return total // 2, total - total // 2


class Converter:
    def __init__(self, buf, half=True):
        self.buf = buf
        self.half = half
        self.model = Table(buf, struct.unpack_from("<I", buf, 0)[0])
        if self.model.vector(2)[1] != 1:
            raise SystemExit("error: the model has more than one subgraph")
        self.g = self.model.vec_tables(2)[0]
        self.tensors = self.g.vec_tables(0)
        self.buffers = self.model.vec_tables(4)
        self.codes = []
        for oc in self.model.vec_tables(1):
            code = max(oc.scalar(0, "b"), oc.scalar(3, "i"))
            self.codes.append(code)
        self.consts = {}      # tensor index -> Const
        self.layout = {}      # tensor index -> "nchw" (a 4D activation) or "plain"
        self.nodes = []
        self.inits = []
        self.n = 0
        self.input_index = -1

    def tshape(self, i):
        return self.tensors[i].vec_scalars(0, "i")

    def tname(self, i):
        return "input" if i == self.input_index else "t%d" % i

    def const_of(self, i):
        if i in self.consts:
            return self.consts[i]
        t = self.tensors[i]
        b = self.buffers[t.scalar(2, "I")]
        data = b.vec_bytes(0)
        if not data:
            return None
        ty = t.scalar(1, "b")
        shape = self.tshape(i)
        n = _prod(shape)
        if ty == T_FLOAT32:
            vals = array("f", struct.unpack_from("<%df" % n, data))
        elif ty == T_FLOAT16:
            vals = array("f", struct.unpack_from("<%de" % n, data))
        elif ty == T_INT32:
            vals = list(struct.unpack_from("<%di" % n, data))
        elif ty == T_INT64:
            vals = list(struct.unpack_from("<%dq" % n, data))
        else:
            raise SystemExit("error: tensor %d has type %d" % (i, ty))
        c = Const(shape, vals)
        self.consts[i] = c
        return c

    def init_f(self, values, dims, half=False):
        name = "c%d" % len(self.inits)
        if half and self.half and len(values) >= HALF_MIN:
            # the Cast goes in now, before the node that reads it, so the
            # nodes stay in topological order
            raw = struct.pack("<%de" % len(values), *values)
            self.inits.append(tensor_proto(name + "_f16", dims, ONNX_FLOAT16, raw))
            self.node("Cast", [name + "_f16"], [name], [attr_int("to", ONNX_FLOAT)])
            return name
        self.inits.append(tensor_proto(name, dims, ONNX_FLOAT, array("f", values).tobytes()))
        return name

    def init_i64(self, ints, dims):
        name = "c%d" % len(self.inits)
        self.inits.append(tensor_proto(name, dims, ONNX_INT64, struct.pack("<%dq" % len(ints), *ints)))
        return name

    def node(self, op, inputs, outputs, attrs=()):
        self.n += 1
        self.nodes.append(node_proto(op, inputs, outputs, "n%d" % self.n, attrs))

    def act(self, src, act, out):
        if act == ACT_NONE:
            return src
        if act == ACT_RELU:
            self.node("Relu", [src], [out])
        elif act == ACT_RELU6:
            lo = self.init_f(array("f", [0.0]), [])
            hi = self.init_f(array("f", [6.0]), [])
            self.node("Clip", [src, lo, hi], [out])
        else:
            raise SystemExit("error: fused activation %d" % act)
        return out

    def activation_input(self, i):
        """The ONNX name of an activation input; a constant input stops."""
        if self.const_of(i) is not None:
            raise SystemExit("error: tensor %d is a constant where an activation was expected" % i)
        return self.tname(i)

    def nchw(self, i):
        """A 4D activation's name in NCHW."""
        if self.layout.get(i) != "nchw":
            raise SystemExit("error: tensor %d is not a 4D activation" % i)
        return self.tname(i)

    def conv(self, op, ins, out, opts, depthwise):
        x, w, b = ins[0], ins[1], ins[2] if len(ins) > 2 else -1
        wc = self.const_of(w)
        xs = self.tshape(x)
        if depthwise:
            pad, sw, sh, mult, act = (opts.scalar(0, "b"), opts.scalar(1, "i"), opts.scalar(2, "i"),
                                      opts.scalar(3, "i", 1), opts.scalar(4, "b"))
            dw, dh = opts.scalar(5, "i", 1), opts.scalar(6, "i", 1)
            _, kh, kw, cm = wc.shape
            wv = _transpose(wc.values, wc.shape, [3, 0, 1, 2])   # [1,H,W,C*M] -> [C*M,1,H,W]
            wdims = [cm, 1, kh, kw]
            group = xs[3]
        else:
            pad, sw, sh, act = opts.scalar(0, "b"), opts.scalar(1, "i"), opts.scalar(2, "i"), opts.scalar(3, "b")
            dw, dh = opts.scalar(4, "i", 1), opts.scalar(5, "i", 1)
            co, kh, kw, ci = wc.shape
            wv = _transpose(wc.values, wc.shape, [0, 3, 1, 2])   # OHWI -> OIHW
            wdims = [co, ci, kh, kw]
            group = 1
        if pad == PAD_SAME:
            t, bo = _same_pads(xs[1], kh, sh, dh)
            le, ri = _same_pads(xs[2], kw, sw, dw)
        else:
            t = bo = le = ri = 0
        inputs = [self.nchw(x), self.init_f(wv, wdims, wc.half)]
        if b >= 0:
            bc = self.const_of(b)
            inputs.append(self.init_f(bc.values, [len(bc.values)], bc.half))
        attrs = [attr_ints("kernel_shape", [kh, kw]), attr_ints("strides", [sh, sw]), attr_ints("pads", [t, le, bo, ri]),
                 attr_ints("dilations", [dh, dw]), attr_int("group", group)]
        dst = self.tname(out)
        mid = dst + "_pre" if act != ACT_NONE else dst
        self.node("Conv", inputs, [mid], attrs)
        self.act(mid, act, dst)
        self.layout[out] = "nchw"

    def convert_op(self, k, op):
        code = self.codes[op.scalar(0, "I")]
        ins = op.vec_scalars(1, "i")
        outs = op.vec_scalars(2, "i")
        opts = op.table(4)
        out = outs[0]
        if code == DEQUANTIZE:
            c = self.const_of(ins[0])
            if c is None or self.tensors[ins[0]].scalar(1, "b") != T_FLOAT16:
                raise SystemExit("error: DEQUANTIZE of something other than a float16 constant")
            self.consts[out] = Const(c.shape, c.values, True)
        elif code == CONV_2D:
            self.conv(code, ins, out, opts, False)
        elif code == DEPTHWISE_CONV_2D:
            self.conv(code, ins, out, opts, True)
        elif code == ADD:
            act = opts.scalar(0, "b") if opts else ACT_NONE
            a, b = ins
            if self.layout.get(a) != "nchw" or self.layout.get(b) != "nchw":
                raise SystemExit("error: ADD of anything but two 4D activations")
            dst = self.tname(out)
            mid = dst + "_pre" if act != ACT_NONE else dst
            self.node("Add", [self.tname(a), self.tname(b)], [mid])
            self.act(mid, act, dst)
            self.layout[out] = "nchw"
        elif code == RELU:
            self.node("Relu", [self.nchw(ins[0])], [self.tname(out)])
            self.layout[out] = "nchw"
        elif code == LOGISTIC:
            self.node("Sigmoid", [self.activation_input(ins[0])], [self.tname(out)])
            self.layout[out] = self.layout[ins[0]]
        elif code == PRELU:
            alpha = self.const_of(ins[1])
            c = self.tshape(ins[0])[3]
            if len(alpha.values) != c:
                raise SystemExit("error: PRELU alpha of %d values for %d channels" % (len(alpha.values), c))
            self.node("PRelu", [self.nchw(ins[0]), self.init_f(alpha.values, [c, 1, 1], alpha.half)], [self.tname(out)])
            self.layout[out] = "nchw"
        elif code == PAD:
            p = self.const_of(ins[1]).values   # [[n0,n1],[h0,h1],[w0,w1],[c0,c1]]
            pads = [p[0], p[6], p[2], p[4], p[1], p[7], p[3], p[5]]
            self.node("Pad", [self.nchw(ins[0]), self.init_i64(pads, [8])], [self.tname(out)], [])
            self.layout[out] = "nchw"
        elif code == MAX_POOL_2D:
            pad, sw, sh, fw, fh, act = (opts.scalar(0, "b"), opts.scalar(1, "i"), opts.scalar(2, "i"),
                                        opts.scalar(3, "i"), opts.scalar(4, "i"), opts.scalar(5, "b"))
            xs = self.tshape(ins[0])
            if pad == PAD_SAME:
                t, bo = _same_pads(xs[1], fh, sh, 1)
                le, ri = _same_pads(xs[2], fw, sw, 1)
            else:
                t = bo = le = ri = 0
            dst = self.tname(out)
            mid = dst + "_pre" if act != ACT_NONE else dst
            self.node("MaxPool", [self.nchw(ins[0])], [mid],
                      [attr_ints("kernel_shape", [fh, fw]), attr_ints("strides", [sh, sw]), attr_ints("pads", [t, le, bo, ri])])
            self.act(mid, act, dst)
            self.layout[out] = "nchw"
        elif code == RESHAPE:
            shape = self.tshape(out)
            src = self.activation_input(ins[0])
            if self.layout.get(ins[0]) == "nchw":
                tr = src + "_nhwc"
                self.node("Transpose", [src], [tr], [attr_ints("perm", [0, 2, 3, 1])])
                src = tr
            self.node("Reshape", [src, self.init_i64(shape, [len(shape)])], [self.tname(out)])
            self.layout[out] = "plain"
        elif code == CONCATENATION:
            axis = opts.scalar(0, "i")
            act = opts.scalar(1, "b")
            lays = set(self.layout.get(i) for i in ins)
            if len(lays) != 1 or None in lays:
                raise SystemExit("error: CONCATENATION of mixed or constant inputs")
            lay = lays.pop()
            rank = len(self.tshape(ins[0]))
            if axis < 0:
                axis += rank
            if lay == "nchw":
                axis = {0: 0, 1: 2, 2: 3, 3: 1}[axis]
            dst = self.tname(out)
            mid = dst + "_pre" if act != ACT_NONE else dst
            self.node("Concat", [self.tname(i) for i in ins], [mid], [attr_int("axis", axis)])
            self.act(mid, act, dst)
            self.layout[out] = lay
        else:
            raise SystemExit("error: operator %s (code %d) is not supported" % (OP_NAMES.get(code, "?"), code))

    def run(self):
        g = self.g
        g_in = g.vec_scalars(1, "i")
        g_out = g.vec_scalars(2, "i")
        if len(g_in) != 1:
            raise SystemExit("error: the model has %d inputs" % len(g_in))
        xs = self.tshape(g_in[0])
        if len(xs) != 4 or xs[3] != 3:
            raise SystemExit("error: the input is not [1, H, W, 3]")
        self.input_index = g_in[0]
        self.layout[g_in[0]] = "nchw"
        for k, op in enumerate(g.vec_tables(3)):
            self.convert_op(k, op)
        outputs = []
        for o in g_out:
            name = self.tensors[o].string(3)
            shape = self.tshape(o)
            if self.layout.get(o) == "nchw":
                self.node("Transpose", [self.tname(o)], [name], [attr_ints("perm", [0, 2, 3, 1])])
            else:
                self.node("Identity", [self.tname(o)], [name])
            outputs.append(value_info(name, shape))
        graph = b"".join(f_bytes(1, n) for n in self.nodes) + f_bytes(2, "ysp_eye_cam")
        graph += b"".join(f_bytes(5, t) for t in self.inits)
        graph += f_bytes(11, value_info("input", [1, 3, xs[1], xs[2]]))
        graph += b"".join(f_bytes(12, v) for v in outputs)
        # producer_version 2: float16 constants stay float16
        model = f_varint(1, 8) + f_bytes(2, "ysp tools/eye_cam_convert.py") + f_bytes(3, "2" if self.half else "1")
        model += f_bytes(7, graph) + f_bytes(8, f_bytes(1, "") + f_varint(2, 13))
        return model


def convert(tflite_bytes, half=True):
    """The ONNX model's bytes for a TFLite model's bytes. half=False: every
    constant as float32 (output version 1)."""
    if sys.byteorder != "little":
        raise SystemExit("error: the converter assumes a little-endian host")
    return Converter(tflite_bytes, half).run()


def main():
    args = sys.argv[1:]
    half = "--fp32" not in args
    args = [a for a in args if a != "--fp32"]
    if len(args) != 2:
        print(__doc__.strip().splitlines()[2].strip())
        return 2
    with open(args[0], "rb") as f:
        data = f.read()
    out = convert(data, half)
    with open(args[1], "wb") as f:
        f.write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
