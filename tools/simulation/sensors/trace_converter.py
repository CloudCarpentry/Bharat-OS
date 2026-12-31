"""Conversion helpers between Python sensor traces and the compact native replay format."""

from __future__ import annotations

import json
import struct
import zlib
from pathlib import Path
from typing import Any, Dict, List, Optional, Union

COMPACT_MAGIC = b"BHSENS01"
COMPACT_VERSION = 1
COMPACT_HEADER_SIZE = 24
COMPACT_RECORD_SIZE = 40

BH_SENSOR_MAX_VALUES = 4

NATIVE_TYPES = {
    "imu": 1,
    "gps": 2,
    "temperature": 3,
    "battery": 4,
    "distance": 5,
    "speed": 6,
}

TRACE_FLAG_END_OF_TRACE = 1 << 0
TRACE_FLAG_RESTART = 1 << 1
TRACE_FLAG_MISSING = 1 << 2


def _native_type_id(sample: Dict[str, Any]) -> int:
    t = sample.get("type")
    if isinstance(t, int):
        tid = int(t)
    else:
        st = str(sample.get("sensor_type", "")).lower().strip()
        tid = NATIVE_TYPES.get(st, 0)
    if tid < 1 or tid > 6:
        raise ValueError(f"unsupported native sensor type: {t!r}")
    return tid


def _sensor_id(sample: Dict[str, Any]) -> int:
    raw = sample.get("sensor_id", sample.get("sensor"))
    if isinstance(raw, int):
        return int(raw) & 0xFFFFFFFF
    return zlib.crc32(str(raw).encode("utf-8")) & 0xFFFFFFFF


def _flags(sample: Dict[str, Any]) -> int:
    flags = sample.get("flags")
    if flags is None:
        valid = bool(sample.get("valid", True))
        stale = bool(sample.get("stale", False))
        fault = bool(sample.get("fault", False))
        flags = 0
        if valid:
            flags |= 1
        if stale:
            flags |= 2
        if fault:
            flags |= 4
    return int(flags) & 0xFFFFFFFF


def sample_to_record(sample: Dict[str, Any], trace_flags: int = 0) -> bytes:
    if not isinstance(sample, dict):
        raise ValueError("sample must be an object")
    tid = _native_type_id(sample)
    sid = _sensor_id(sample)
    ts = sample.get("timestamp_ns", sample.get("timestamp"))
    if ts is None:
        raise ValueError("sample missing timestamp_ns")
    ts = int(ts)
    if ts < 0:
        raise ValueError("timestamp_ns must be non-negative")
    vc = sample.get("value_count")
    if vc is None:
        vals = sample.get("values", [])
        vc = len(vals) if isinstance(vals, list) else 0
    vc = int(vc)
    if vc < 0 or vc > BH_SENSOR_MAX_VALUES:
        raise ValueError("value_count out of range")
    vals = sample.get("values", [])
    if not isinstance(vals, list) or len(vals) != vc:
        raise ValueError("values length must equal value_count")
    for v in vals:
        if isinstance(v, bool) or not isinstance(v, (int, float)):
            raise ValueError("values must be numeric")
    # Restart detection from metadata.
    tf = int(trace_flags)
    meta = sample.get("metadata")
    if isinstance(meta, dict):
        faults = meta.get("faults")
        if isinstance(faults, dict):
            if any(str(k).lower() in ("restart", "sensor_restart", "restart_recovery") for k in faults.keys()):
                tf |= TRACE_FLAG_RESTART
    # nan/inf values require fault flag; keep as-is in binary.
    import struct as _s
    parts = [tid, vc]
    # Build record.
    buf = bytearray(COMPACT_RECORD_SIZE)
    buf[0] = tid & 0xFF
    buf[1] = vc & 0xFF
    flags = _flags(sample)
    buf[2] = flags & 0xFF
    buf[3] = (flags >> 8) & 0xFF
    struct.pack_into("<I", buf, 4, sid)
    struct.pack_into("<Q", buf, 8, ts)
    # sequence (not present in native sample; use sample_count if available)
    seq = 0
    if isinstance(meta, dict):
        sc = meta.get("sample_count")
        if isinstance(sc, int):
            seq = sc
    struct.pack_into("<I", buf, 16, seq & 0xFFFFFFFF)
    struct.pack_into("<I", buf, 20, tf & 0xFFFFFFFF)
    off = 24
    for i in range(BH_SENSOR_MAX_VALUES):
        v = float(vals[i]) if i < len(vals) else 0.0
        struct.pack_into("<f", buf, off + i * 4, v)
    return bytes(buf)


def trace_to_compact(trace: Any, *, max_records: Optional[int] = None,
                    end_of_trace: bool = True) -> bytes:
    if isinstance(trace, (str, Path)):
        trace = json.loads(Path(trace).read_text(encoding="utf-8"))
    if not isinstance(trace, dict):
        raise ValueError("trace must be an object")
    samples = trace.get("samples", trace.get("observations", []))
    if not isinstance(samples, list):
        raise ValueError("samples must be a list")
    records = []
    count = 0
    for s in samples:
        if max_records is not None and count >= max_records:
            break
        rec = sample_to_record(s)
        records.append(rec)
        count += 1
    # Mark end-of-trace on last record if requested.
    if end_of_trace and records:
        last = bytearray(records[-1])
        tf = struct.unpack_from("<I", last, 20)[0]
        tf |= TRACE_FLAG_END_OF_TRACE
        struct.pack_into("<I", last, 20, tf)
        records[-1] = bytes(last)
    header = COMPACT_MAGIC + struct.pack(
        "<IIII", COMPACT_VERSION, len(records), COMPACT_RECORD_SIZE, 0
    )
    return header + b"".join(records)


def write_compact(trace: Any, output: Union[str, Path], *,
                  max_records: Optional[int] = None) -> Path:
    data = trace_to_compact(trace, max_records=max_records)
    p = Path(output)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_bytes(data)
    return p


def compact_to_samples(data: bytes) -> List[Dict[str, Any]]:
    """Python-side decoder for tests/debugging."""
    import struct as _s
    if len(data) < COMPACT_HEADER_SIZE:
        raise ValueError("truncated header")
    if data[:8] != COMPACT_MAGIC:
        raise ValueError("bad magic")
    version, count, rsize, flags = _s.unpack_from("<IIII", data, 8)
    if version != COMPACT_VERSION:
        raise ValueError("bad version")
    if rsize != COMPACT_RECORD_SIZE:
        raise ValueError("bad record size")
    off = COMPACT_HEADER_SIZE
    out = []
    for i in range(count):
        if off + rsize > len(data):
            raise ValueError("truncated record")
        rec = data[off:off + rsize]
        tid = rec[0]
        vc = rec[1]
        flags_s = rec[2] | (rec[3] << 8)
        sid = _s.unpack_from("<I", rec, 4)[0]
        ts = _s.unpack_from("<Q", rec, 8)[0]
        seq = _s.unpack_from("<I", rec, 16)[0]
        tf = _s.unpack_from("<I", rec, 20)[0]
        vals = list(_s.unpack_from("<" + "f" * BH_SENSOR_MAX_VALUES, rec, 24))
        vals = vals[:vc]
        out.append({
            "sensor": sid,
            "type": tid,
            "timestamp_ns": ts,
            "flags": flags_s,
            "value_count": vc,
            "values": vals,
            "trace_flags": tf,
            "sequence": seq,
        })
        off += rsize
    if off != len(data):
        raise ValueError("trailing bytes")
    return out
