#!/usr/bin/env python3
"""Pack or inspect the experimental BHAM v1 quantized model format."""

import argparse
import json
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.bh_ai_reference import MODELS, infer_layers  # noqa: E402

MAGIC = b"BHAM"
VERSION = 1
HEADER_BYTES = 48
LAYER_BYTES = 40
MAX_LAYERS = 64
MAX_BYTES = 1024 * 1024
MAX_DIMENSION = 4096
MAX_WORKSPACE = 64 * 1024


def _validate_model(model):
    layers = model["layers"]
    if not 0 < len(layers) <= MAX_LAYERS:
        raise ValueError("layer count is outside 1..64")
    previous = model["input_count"]
    maximum = previous
    classes = 0
    for index, layer in enumerate(layers):
        weights = layer["weights"]
        outputs = len(weights)
        if not 0 < previous <= MAX_DIMENSION or not 0 < outputs <= MAX_DIMENSION:
            raise ValueError(f"layer {index}: dimensions outside 1..4096")
        if any(len(row) != previous for row in weights):
            raise ValueError(f"layer {index}: non-dense weight shape")
        biases = layer["bias"]
        if len(biases) != outputs:
            raise ValueError(f"layer {index}: bias/output dimension mismatch")
        if type(layer["shift"]) is not int or not 0 <= layer["shift"] <= 31:
            raise ValueError(f"layer {index}: unsupported quantization shift")
        if not isinstance(layer["relu"], bool):
            raise ValueError(f"layer {index}: activation must be boolean")
        bound = previous * 128 * 128
        if any(not -(1 << 31) + bound <= bias <= (1 << 31) - 1 - bound
               for bias in biases):
            raise ValueError(f"layer {index}: bias can overflow accumulation")
        if any(not -128 <= weight <= 127 for row in weights for weight in row):
            raise ValueError(f"layer {index}: weight outside signed INT8")
        maximum = max(maximum, outputs)
        previous = outputs
        classes = outputs
    workspace = maximum * 2 * 4
    if workspace > MAX_WORKSPACE:
        raise ValueError("derived workspace exceeds 64 KiB")
    if classes > 32:
        raise ValueError("output classes exceed runtime result capacity")
    return workspace


def _put_u16(buffer, offset, value):
    struct.pack_into("<H", buffer, offset, value)


def _put_u32(buffer, offset, value):
    struct.pack_into("<I", buffer, offset, value)


def pack_model(model):
    workspace = _validate_model(model)
    layers = model["layers"]
    table_offset = HEADER_BYTES
    data_offset = HEADER_BYTES + len(layers) * LAYER_BYTES
    data = bytearray()
    records = []
    for layer in layers:
        input_count = len(layer["weights"][0])
        output_count = len(layer["weights"])
        weights = bytes((value & 0xFF) for row in layer["weights"] for value in row)
        weights_offset = data_offset + len(data)
        data.extend(weights)
        if layer["bias"]:
            while (data_offset + len(data)) % 4:
                data.append(0)
            bias_offset = data_offset + len(data)
            for value in layer["bias"]:
                data.extend(struct.pack("<i", value))
            bias_bytes = output_count * 4
        else:
            bias_offset = 0
            bias_bytes = 0
        records.append(
            (input_count, output_count, layer, weights_offset, len(weights),
             bias_offset, bias_bytes)
        )

    total_size = data_offset + len(data)
    if total_size > MAX_BYTES:
        raise ValueError("model exceeds 1 MiB format limit")
    image = bytearray(total_size)
    image[0:4] = MAGIC
    _put_u16(image, 4, VERSION)
    _put_u16(image, 6, HEADER_BYTES)
    _put_u32(image, 8, total_size)
    _put_u32(image, 12, model["input_count"])
    _put_u32(image, 16, records[-1][1])
    _put_u16(image, 20, len(records))
    _put_u16(image, 22, 0)
    _put_u32(image, 24, table_offset)
    identity = model["identity"].encode("ascii")
    if not identity or len(identity) >= 16 or any(
        not (byte == 45 or byte == 95 or 48 <= byte <= 57 or
             65 <= byte <= 90 or 97 <= byte <= 122)
        for byte in identity
    ):
        raise ValueError("model identity must be 1..15 ASCII identifier characters")
    image[32:32 + len(identity)] = identity
    for index, (input_count, output_count, layer, weight_offset,
                weight_bytes, bias_offset, bias_bytes) in enumerate(records):
        record_offset = table_offset + index * LAYER_BYTES
        _put_u16(image, record_offset, 1)  # Dense operator.
        _put_u16(image, record_offset + 2, 1 if layer["relu"] else 0)
        _put_u16(image, record_offset + 4, 1)  # Symmetric signed INT8.
        _put_u16(image, record_offset + 6, 0)
        _put_u32(image, record_offset + 8, input_count)
        _put_u32(image, record_offset + 12, output_count)
        _put_u32(image, record_offset + 16, layer["shift"])
        _put_u32(image, record_offset + 20, weight_offset)
        _put_u32(image, record_offset + 24, weight_bytes)
        _put_u32(image, record_offset + 28, bias_offset)
        _put_u32(image, record_offset + 32, bias_bytes)
        _put_u32(image, record_offset + 36, 0)
    image[data_offset:] = data
    _put_u32(image, 28, zlib.crc32(image) & 0xFFFFFFFF)
    return bytes(image), workspace


def inspect_image(image):
    if len(image) < HEADER_BYTES:
        raise ValueError("truncated BHAM header")
    if image[:4] != MAGIC:
        raise ValueError("bad BHAM magic")
    version, header_size = struct.unpack_from("<HH", image, 4)
    total, input_count, output_count = struct.unpack_from("<III", image, 8)
    layer_count, flags = struct.unpack_from("<HH", image, 20)
    table_offset, checksum = struct.unpack_from("<II", image, 24)
    if version != VERSION or header_size != HEADER_BYTES:
        raise ValueError("unsupported BHAM version/header")
    if total != len(image) or total > MAX_BYTES or flags:
        raise ValueError("invalid BHAM total size or flags")
    crc_image = bytearray(image)
    crc_image[28:32] = b"\0\0\0\0"
    if zlib.crc32(crc_image) & 0xFFFFFFFF != checksum:
        raise ValueError("BHAM checksum mismatch")
    if not 0 < layer_count <= MAX_LAYERS:
        raise ValueError("invalid layer count")
    if table_offset < HEADER_BYTES or table_offset % 4 or \
            table_offset + layer_count * LAYER_BYTES > total:
        raise ValueError("layer table outside model")
    identity_raw = image[32:48]
    identity = identity_raw.split(b"\0", 1)[0]
    if not identity or any(identity_raw[len(identity):]) or any(
        not (byte == 45 or byte == 95 or 48 <= byte <= 57 or
             65 <= byte <= 90 or 97 <= byte <= 122)
        for byte in identity
    ):
        raise ValueError("invalid model identity")
    previous = input_count
    data_ranges = []
    layers = []
    for index in range(layer_count):
        offset = table_offset + index * LAYER_BYTES
        op, activation, quant, reserved = struct.unpack_from("<HHHH", image, offset)
        dims = struct.unpack_from("<IIIIIIII", image, offset + 8)
        in_dim, out_dim, shift, woff, wlen, boff, blen, reserved2 = dims
        if op != 1 or activation not in (0, 1) or quant != 1 or reserved or reserved2:
            raise ValueError(f"unsupported or reserved layer field in layer {index}")
        if (in_dim != previous or not 0 < in_dim <= MAX_DIMENSION or
                not 0 < out_dim <= MAX_DIMENSION or shift > 31 or
                wlen != in_dim * out_dim or woff < table_offset + layer_count * LAYER_BYTES or
                woff + wlen > total):
            raise ValueError(f"invalid dimensions or weights in layer {index}")
        data_ranges.append((woff, woff + wlen))
        if blen:
            if (blen != out_dim * 4 or boff % 4 or
                    boff < table_offset + layer_count * LAYER_BYTES or
                    boff + blen > total):
                raise ValueError(f"invalid biases in layer {index}")
            data_ranges.append((boff, boff + blen))
            bound = in_dim * 128 * 128
            biases = struct.unpack_from(f"<{out_dim}i", image, boff)
            if any(value - bound < -(1 << 31) or
                   value + bound > (1 << 31) - 1 for value in biases):
                raise ValueError(f"bias can overflow accumulation in layer {index}")
        elif boff:
            raise ValueError(f"invalid empty bias range in layer {index}")
        if any(start < old_end and old_start < end
               for start, end in [data_ranges[-1]]
               for old_start, old_end in data_ranges[:-1]):
            raise ValueError(f"layer {index} data range outside model")
        previous = out_dim
        layers.append(
            {"operator": "dense", "activation": "relu" if activation else "none",
             "quantization": "symmetric-int8", "input": in_dim, "output": out_dim,
             "right_shift": shift, "weights_bytes": wlen, "bias_bytes": blen}
        )
    if previous != output_count or output_count > 32:
        raise ValueError("invalid model output count")
    max_dim = max([input_count] + [layer["output"] for layer in layers])
    if max_dim * 8 > MAX_WORKSPACE:
        raise ValueError("derived workspace exceeds 64 KiB")
    return {
        "format": "BHAM",
        "version": version,
        "identity": identity.decode("ascii"),
        "model_bytes": total,
        "input_count": input_count,
        "output_count": output_count,
        "layer_count": layer_count,
        "workspace_bytes": max_dim * 8,
        "checksum": f"crc32:{checksum:08x}",
        "layers": layers,
    }


def emit_header(image, symbol):
    guard = "BHARAT_AI_" + "".join(
        character.upper() if character.isalnum() else "_"
        for character in symbol
    ) + "_H"
    lines = [
        "/* Generated by tools/ai/model_pack.py; do not hand-edit. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "#include <stdint.h>",
        f"static const uint8_t {symbol}[{len(image)}] = {{",
    ]
    for offset in range(0, len(image), 12):
        lines.append("  " + ", ".join(f"0x{byte:02x}" for byte in image[offset:offset + 12]) + ",")
    lines.extend(["};", "#endif", ""])
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    pack = commands.add_parser("pack", help="serialize an original deterministic fixture")
    pack.add_argument("model", choices=sorted(MODELS))
    pack.add_argument("--output", required=True, type=Path)
    pack.add_argument("--header", type=Path)
    pack.add_argument("--symbol", default="bh_ai_packed_model")
    inspect = commands.add_parser("inspect", help="validate and report a .bham image")
    inspect.add_argument("model", type=Path)
    args = parser.parse_args()
    if args.command == "pack":
        image, workspace = pack_model(MODELS[args.model])
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(image)
        if args.header:
            args.header.parent.mkdir(parents=True, exist_ok=True)
            args.header.write_text(emit_header(image, args.symbol), encoding="ascii")
        report = inspect_image(image)
        report["fixture"] = args.model
        report["workspace_bytes"] = workspace
    else:
        report = inspect_image(args.model.read_bytes())
    print(json.dumps(report, indent=2, sort_keys=True))


if __name__ == "__main__":
    main()
