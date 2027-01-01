# BHAM v1 experimental model format

BHAM is an experimental, internal format for the bounded CPU inference runtime.
It is not a stable file ABI and must not be used as a trust or authenticity
boundary. Its CRC-32 detects accidental corruption only.

All integers are fixed-width little-endian values. There are no serialized
pointers or compiler-dependent structures. A loader receives a byte buffer and
its available length, validates the complete image before initializing caller
storage, references immutable INT8 weight bytes in place, and copies INT32
biases into caller-provided aligned storage. The source buffer must outlive the
loaded model. The buffer itself need not have special alignment; the serialized
bias offsets must be four-byte aligned.

## Header: 48 bytes

| Offset | Size | Meaning |
|---:|---:|---|
| 0 | 4 | ASCII `BHAM` |
| 4 | 2 | Format version (`1`) |
| 6 | 2 | Header size (`48`) |
| 8 | 4 | Total model bytes (may be less than the supplied buffer length) |
| 12 | 4 | Input element count |
| 16 | 4 | Final output count |
| 20 | 2 | Layer count |
| 22 | 2 | Flags (must be zero) |
| 24 | 4 | Layer table offset |
| 28 | 4 | CRC-32/ISO-HDLC over `total_bytes`, treating this field as zero |
| 32 | 16 | NUL-terminated ASCII model identifier, zero padded |

Identifiers contain 1–15 ASCII letters, digits, `_`, or `-`. The layer table
contains `layer_count` records of 40 bytes. Each record is explicitly decoded
as follows:

| Record offset | Size | Meaning |
|---:|---:|---|
| 0 | 2 | Operator (`1`: dense) |
| 2 | 2 | Activation (`0`: none, `1`: ReLU) |
| 4 | 2 | Quantization (`1`: signed symmetric INT8, zero point 0) |
| 6 | 2 | Reserved (zero) |
| 8 | 4 | Input dimension |
| 12 | 4 | Output dimension |
| 16 | 4 | Right shift (`0..31`) |
| 20 | 4 | Weight byte offset |
| 24 | 4 | Weight byte length (`input × output`) |
| 28 | 4 | Bias byte offset (zero when no bias is present) |
| 32 | 4 | Bias byte length (zero or `output × 4`) |
| 36 | 4 | Reserved (zero) |

Weights are row-major by output then input. Bias values are signed little-endian
INT32. Header, table, weights, and biases must be in bounds and non-overlapping;
weights and biases may have padding between them. The loader currently limits
images to 1 MiB, 64 layers, dimensions to 4096, final classes to 32, and derived
workspace to 64 KiB. It rejects operations, activations, quantization metadata,
flags, or reserved values outside this version's defined set.

The deterministic offline packer and original reference fixtures are in
`tools/ai/model_pack.py` and `tools/ai/fixtures/`. For example:

```sh
python3 tools/ai/model_pack.py pack equipment \
  --output /tmp/equipment.bham
python3 tools/ai/model_pack.py inspect /tmp/equipment.bham
```

Changing the layout or extending operator semantics requires a format version
change and review; this experimental format does not create a public ABI.
