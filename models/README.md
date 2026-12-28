# models/

ONNX (and any future native ML) artifacts consumed by the plugin at
runtime. Files in this directory are produced by tools under `tools/`
and are git-ignored (too large to commit). Regenerate them with:

```
python tools/export_demucs_onnx.py --out models/htdemucs.onnx
python -I tools/convert_fp16_weights.py --in models/htdemucs.onnx --out models/htdemucs_fp16.onnx
```

See `tools/README.md` for setup details.

## What the plugin downloads

`htdemucs_fp16.onnx` (plan 37-04), from the `v5.0.0-models` release:
185 613 583 bytes, SHA-256
`d326162faa76d8b00d9ada21ac622c78854d3f12b9ecbf892382518afc45e243`.

- The weights and the iSTFT bases are stored as float16. Cast nodes restore float32, so the
  graph computes in float32.
- The stems are within -69.8 dB of the fp32 model's (four 30 s excerpts).
- The fp32 file (`htdemucs.onnx`, 370 MB, `v4.0.0-models`) stays published for older versions.

## Provenance

- The weights are the `htdemucs` model of the demucs project (Meta Platforms, Inc. and affiliates).
  They are released in the MIT-licensed repository: <https://github.com/facebookresearch/demucs>.
  That repository was archived on 2025-01-01; the maintained fork is `adefossez/demucs`.
- The repository is MIT. No separate, explicit licence grant for the released weights has been
  identified; they are widely redistributed under the repository's MIT terms. See
  THIRD_PARTY_NOTICES.md and `licenses/htdemucs-MIT.txt`.
- They are exported to ONNX by `tools/export_demucs_onnx.py` (Phase 26-01; fp32 SHA-256
  `83a570fb273a411348a94564fb726d67b483f6c30f09fb95d1d7ef4dacc17c36`), then converted by
  `tools/convert_fp16_weights.py`.
