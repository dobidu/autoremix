#!/usr/bin/env python3
"""Store the large weights of an ONNX model as float16 (plan 37-04, ST-01).

Every float32 initializer with at least --min-elements elements is replaced by
a float16 copy plus a Cast back to float32 under the original name, so every
node still reads float32 and the model still computes in float32: only the
file (and the download) shrinks. Small initializers (biases, norm scales) and
the graph inputs and outputs are left as they are.

Large Constant nodes (the exported STFT / iSTFT bases) get the same treatment:
float64 constants (the iSTFT bases) are stored as float16 by default
(--const-double), float32 constants (the forward STFT basis) stay float32
unless --const-fp16 is given; a Cast restores the original type, so the
arithmetic is unchanged.

Measured on htdemucs (plan 37-04, four 30 s excerpts, stems vs the float32
model): the default recipe gives 50 % of the size with every stem within
-69.8 dB; --const-double float32 gives 59 % at -135 dB (practically
lossless); --const-fp16 (the forward STFT basis in float16) costs up to
-51.5 dB, so it stays off.

    python -I tools/convert_fp16_weights.py --in models/htdemucs.onnx \
        --out models/htdemucs_fp16.onnx

Needs only the `onnx` package (tools/requirements.txt). Never overwrites --in.
"""

import argparse
import hashlib
import os
import sys

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper

FP16_MAX = 65504.0


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--in", dest="src", required=True, help="float32 ONNX model")
    ap.add_argument("--out", dest="dst", required=True, help="output model")
    ap.add_argument("--min-elements", type=int, default=1024,
                    help="convert tensors with at least this many elements (default 1024)")
    ap.add_argument("--const-double", choices=["keep", "float32", "float16"], default="float16",
                    help="storage of large float64 Constant nodes (default float16)")
    ap.add_argument("--const-fp16", action="store_true",
                    help="also store large float32 Constant nodes as float16 (measured -51.5 dB on htdemucs)")
    args = ap.parse_args()

    if os.path.abspath(args.src) == os.path.abspath(args.dst):
        sys.exit("--out must differ from --in")

    model = onnx.load(args.src)
    graph = model.graph
    input_names = {i.name for i in graph.input}

    kept, casts, converted = [], [], 0
    worst_rel = 0.0
    for init in graph.initializer:
        if (init.data_type != TensorProto.FLOAT or init.name in input_names):
            kept.append(init)
            continue
        w = numpy_helper.to_array(init)
        if w.size < args.min_elements:
            kept.append(init)
            continue
        peak = float(np.max(np.abs(w))) if w.size else 0.0
        if peak >= FP16_MAX:
            sys.exit(f"{init.name}: |w| max {peak} does not fit float16")
        h = w.astype(np.float16)
        nz = np.abs(w) > 1e-3 * max(peak, 1e-30)
        if np.any(nz):
            rel = float(np.max(np.abs(h.astype(np.float32)[nz] - w[nz]) / np.abs(w[nz])))
            worst_rel = max(worst_rel, rel)
        half_name = init.name + "__fp16"
        kept.append(numpy_helper.from_array(h, half_name))
        casts.append(helper.make_node("Cast", [half_name], [init.name], to=TensorProto.FLOAT,
                                      name=init.name + "__cast"))
        converted += 1

    # Large Constant nodes: store lower, Cast back to the original type.
    np_of = {"float32": np.float32, "float16": np.float16}
    nodes, consts = [], 0
    for node in graph.node:
        t = None
        if node.op_type == "Constant":
            for a in node.attribute:
                if a.name == "value" and a.type == onnx.AttributeProto.TENSOR:
                    t = a.t
        if t is None or int(np.prod(t.dims)) < args.min_elements:
            nodes.append(node)
            continue
        if t.data_type == TensorProto.DOUBLE and args.const_double != "keep":
            target, orig = args.const_double, TensorProto.DOUBLE
        elif t.data_type == TensorProto.FLOAT and args.const_fp16:
            target, orig = "float16", TensorProto.FLOAT
        else:
            nodes.append(node)
            continue
        w = numpy_helper.to_array(t)
        if target == "float16" and float(np.max(np.abs(w))) >= FP16_MAX:
            sys.exit(f"{node.name}: constant does not fit float16")
        low = w.astype(np_of[target])
        out = node.output[0]
        low_name = out + "__low"
        nodes.append(helper.make_node("Constant", [], [low_name],
                                      value=numpy_helper.from_array(low, low_name),
                                      name=(node.name or out) + "__low"))
        nodes.append(helper.make_node("Cast", [low_name], [out], to=orig,
                                      name=(node.name or out) + "__cast"))
        consts += 1
        print(f"constant {node.name or out} {w.dtype} {list(w.shape)} -> {target}")

    del graph.initializer[:]
    graph.initializer.extend(kept)
    del graph.node[:]
    graph.node.extend(casts + nodes)

    onnx.checker.check_model(model)
    onnx.save(model, args.dst)

    a, b = os.path.getsize(args.src), os.path.getsize(args.dst)
    print(f"converted {converted} initializers and {consts} constants (>= {args.min_elements} elements)")
    print(f"largest relative rounding error {worst_rel:.2e}")
    print(f"size {a / 1e6:.1f} MB -> {b / 1e6:.1f} MB ({100.0 * b / a:.1f} %)")
    print(f"sha256 {sha256(args.dst)}")


if __name__ == "__main__":
    main()
