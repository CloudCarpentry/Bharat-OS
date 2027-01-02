#!/usr/bin/env python3
"""Generate independent application package fixtures for BH-PKG-P0-001B.

Uses only the Python standard library (json, hashlib, struct, zlib, zipfile).
No project code is used to build packages, so validation results are
independent of the C implementation under test.
"""
import copy
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def raw_deflate(data: bytes) -> bytes:
    c = zlib.compressobj(6, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


def build_zip(entries):
    """Build a standard single-disk ZIP with exact control over entries.

    Each entry is a dict: name (str), data (bytes), method (0 or 8, default 8),
    symlink (bool, optional), dir (bool, optional).
    """
    out = bytearray()
    central = bytearray()
    for e in entries:
        name = e["name"].encode("utf-8")
        data = e.get("data", b"")
        is_dir = e.get("dir", False)
        method = e.get("method", 0 if is_dir else 8)
        flags = 0x0800
        eattr = e.get("eattr", 0)
        if is_dir:
            comp = b""
            uncomp = b""
            eattr = eattr or (0o40755 << 16)
        elif e.get("symlink", False):
            comp = data
            uncomp = data
            method = 0
            eattr = eattr or (0o120777 << 16)
        else:
            uncomp = data
            if method == 8:
                comp = raw_deflate(data)
            elif method in (0, 12):
                comp = data  # method 12 is an unsupported-method fixture
            else:
                raise ValueError("unsupported fixture method")
        crc = zlib.crc32(uncomp) & 0xFFFFFFFF
        lh_off = len(out)
        out += struct.pack(
            "<IHHHHHIIIHH",
            0x04034B50, 20, flags, method, 0, 0, crc,
            len(comp), len(uncomp), len(name), 0,
        )
        out += name + comp
        central += struct.pack(
            "<IHHHHHHIIIHHHHHII",
            0x02014B50, (3 << 8) | 20, 20, flags, method, 0, 0, crc,
            len(comp), len(uncomp), len(name), 0, 0, 0, 0, eattr, lh_off,
        )
        central += name
    cd_off = len(out)
    out += central
    out += struct.pack(
        "<IHHHHIIH",
        0x06054B50, 0, 0, len(entries), len(entries), len(central), cd_off, 0,
    )
    return bytes(out)


def base_manifest(entry_bytes: bytes, assets: dict, **overrides) -> dict:
    m = {
        "schema_version": 1,
        "id": "org.bharat.demo",
        "name": "Bharat Demo",
        "version": "1.2.0",
        "publisher": "Bharat Project",
        "entry_point": "bin/demo",
        "entry_sha256": sha256_hex(entry_bytes),
        "target": {"arch": "x86_64", "personality": "native"},
        "min_os_version": "0.1.0",
        "min_abi_version": 1,
        "assets": [
            {
                "path": path,
                "sha256": sha256_hex(data),
                "size_bytes": len(data),
            }
            for path, data in sorted(assets.items())
        ],
        "dependencies": [
            {"id": "org.bharat.runtime", "version": "0.1.0"},
            {"id": "org.bharat.graphics"},
        ],
        "permissions": ["network", "storage", "crypto"],
        "requirements": {
            "memory_profile": "mmu_lite",
            "memory_bytes": 4 * 1024 * 1024,
            "capabilities": ["console.write", "ipc.call", "time.monotonic", "crypto.sha256"],
        },
    }
    m.update(overrides)
    return m


def json_bytes(obj) -> bytes:
    return json.dumps(obj, separators=(",", ":")).encode("utf-8")


def package_bytes(manifest_bytes: bytes, files: dict, manifest_method: int = 8,
                  extra_entries=None):
    entries = [{"name": "manifest.json", "data": manifest_bytes, "method": manifest_method}]
    for name, data in files.items():
        entries.append({"name": name, "data": data, "method": 8})
    if extra_entries:
        entries.extend(extra_entries)
    return build_zip(entries)


ENTRY = b"\x7fELF" + bytes(range(64)) + b"bharat-native-demo-entry"
ICON = b"\x89PNG\r\n\x1a\n" + bytes((i * 3) & 0xFF for i in range(512))
DATA = b"asset-data-" * 128


def make_valid(root: Path):
    valid = root / "valid"
    valid.mkdir(parents=True, exist_ok=True)
    names = []

    def emit(case: str, manifest: dict, files: dict, manifest_method: int = 8):
        case_dir = valid / case
        case_dir.mkdir(parents=True, exist_ok=True)
        mbytes = json_bytes(manifest)
        (case_dir / "package.zip").write_bytes(
            package_bytes(mbytes, files, manifest_method=manifest_method)
        )
        (case_dir / "manifest.json").write_bytes(mbytes)
        names.append(case)

    assets = {"assets/icon.bin": ICON, "assets/data.bin": DATA}
    emit("native_x86_64", base_manifest(ENTRY, assets),
         {"bin/demo": ENTRY, **assets})

    for arch in ("arm64", "riscv64", "arm32", "riscv32"):
        m = base_manifest(ENTRY, {"assets/data.bin": DATA})
        m["id"] = "org.bharat.demo.%s" % arch
        m["target"] = {"arch": arch, "personality": "native"}
        if arch in ("arm32", "riscv32"):
            m["requirements"]["memory_profile"] = "mpu_only"
        emit("arch_" + arch, m, {"bin/demo": ENTRY, "assets/data.bin": DATA})

    for personality in ("linux", "android"):
        m = base_manifest(ENTRY, {})
        m["id"] = "org.bharat.demo.%s" % personality
        m["target"] = {"arch": "x86_64", "personality": personality}
        m["requirements"] = {}
        del m["permissions"]
        del m["dependencies"]
        emit("personality_" + personality, m, {"bin/demo": ENTRY})

    # Minimal package: only the required fields and the entry point.
    minimal = {
        "schema_version": 1,
        "id": "org.bharat.minimal",
        "name": "Minimal",
        "version": "0",
        "publisher": "Bharat",
        "entry_point": "app",
        "entry_sha256": sha256_hex(ENTRY),
        "target": {"arch": "x86_64", "personality": "native"},
        "min_os_version": "0.1",
    }
    emit("minimal", minimal, {"app": ENTRY})

    # Stored (uncompressed) manifest and entry.
    m = base_manifest(ENTRY, {"assets/data.bin": DATA})
    case_dir = valid / "stored_entries"
    case_dir.mkdir(parents=True, exist_ok=True)
    (case_dir / "package.zip").write_bytes(
        build_zip([
            {"name": "manifest.json", "data": json_bytes(m), "method": 0},
            {"name": "bin/demo", "data": ENTRY, "method": 0},
            {"name": "assets/data.bin", "data": DATA, "method": 0},
        ])
    )
    names.append("stored_entries")

    # UTF-8 metadata and asset path.
    m = base_manifest(ENTRY, {"assets/caf\u00e9.txt": b"utf8 asset"})
    m["id"] = "org.bharat.utf8"
    m["name"] = "Caf\u00e9 \u092d\u093e\u0930\u0924"
    m["publisher"] = "\u00dcber Publisher"
    emit("utf8_metadata", m, {"bin/demo": ENTRY, "assets/caf\u00e9.txt": b"utf8 asset"})

    # Directory entries are allowed alongside declared files.
    m = base_manifest(ENTRY, {"assets/data.bin": DATA})
    case_dir = valid / "with_directory"
    case_dir.mkdir(parents=True, exist_ok=True)
    (case_dir / "package.zip").write_bytes(
        build_zip([
            {"name": "manifest.json", "data": json_bytes(m), "method": 8},
            {"name": "bin/", "dir": True},
            {"name": "bin/demo", "data": ENTRY, "method": 8},
            {"name": "assets/", "dir": True},
            {"name": "assets/data.bin", "data": DATA, "method": 0},
        ])
    )
    names.append("with_directory")

    (root / "valid_cases.txt").write_text("\n".join(names) + "\n", encoding="utf-8")


def make_invalid(root: Path):
    inv = root / "invalid"
    inv.mkdir(parents=True, exist_ok=True)
    cases = []

    def add(name: str, archive: bytes, expected: str):
        (inv / (name + ".zip")).write_bytes(archive)
        cases.append((name + ".zip", expected))

    files = {"bin/demo": ENTRY, "assets/data.bin": DATA}
    assets = {"assets/data.bin": DATA}

    # Missing / malformed manifest.
    add("missing_manifest", build_zip([{"name": "bin/demo", "data": ENTRY}]),
        "BH_PKG_ERR_MANIFEST_MISSING")
    add("manifest_directory", build_zip([
        {"name": "manifest.json/", "dir": True},
        {"name": "bin/demo", "data": ENTRY},
    ]), "BH_PKG_ERR_MANIFEST_MISSING")

    m = base_manifest(ENTRY, assets)
    good = json_bytes(m)
    add("manifest_syntax", package_bytes(good[:-3], files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")
    add("manifest_trailing", package_bytes(good + b" trailing", files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")
    add("manifest_empty", package_bytes(b"", files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")
    add("manifest_not_object", package_bytes(b"[]", files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")
    dup = b'{"schema_version":1,' + good[1:]
    add("duplicate_key_top", package_bytes(dup, files),
        "BH_PKG_ERR_MANIFEST_DUPLICATE_KEY")
    dup_nested = good.replace(
        b'"target":{"arch":"x86_64"',
        b'"target":{"arch":"x86_64","arch":"x86_64"', 1)
    add("duplicate_key_nested", package_bytes(dup_nested, files),
        "BH_PKG_ERR_MANIFEST_DUPLICATE_KEY")
    add("duplicate_key_requirements",
        package_bytes(good.replace(
            b'"memory_bytes":4194304',
            b'"memory_bytes":4194304,"memory_bytes":4194304', 1), files),
        "BH_PKG_ERR_MANIFEST_DUPLICATE_KEY")

    bad_utf8 = good.replace(b'"name":"Bharat Demo"', b'"name":"\xff\xfe"', 1)
    add("manifest_bad_utf8", package_bytes(bad_utf8, files),
        "BH_PKG_ERR_MANIFEST_ENCODING")
    bad_escape = good.replace(b'"name":"Bharat Demo"', b'"name":"bad\\q"', 1)
    add("manifest_bad_escape", package_bytes(bad_escape, files),
        "BH_PKG_ERR_MANIFEST_ENCODING")
    control_escape = good.replace(b'"name":"Bharat Demo"', b'"name":"a\\nb"', 1)
    add("manifest_control_escape", package_bytes(control_escape, files),
        "BH_PKG_ERR_MANIFEST_ENCODING")
    add("manifest_deep_nesting", package_bytes(
        b'{"schema_version":1,"id":"org.bharat.x","name":"X","version":"1",'
        b'"publisher":"P","entry_point":"bin/demo","entry_sha256":"' +
        sha256_hex(ENTRY).encode() + b'","target":{"arch":"x86_64",'
        b'"personality":"native"},"min_os_version":"0.1.0","assets":' +
        b"[" * 64 + b"]" * 64 + b"}", files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")

    # Oversized manifest (> 64 KiB).
    big_manifest = json_bytes(m)
    big_manifest = big_manifest[:-1] + b" " * (70 * 1024) + b"}"
    add("manifest_oversized", package_bytes(big_manifest, files, manifest_method=0),
        "BH_PKG_ERR_LIMIT")

    # Schema version problems.
    for ver, case in ((2, "schema_v2"), (0, "schema_v0")):
        mm = copy.deepcopy(m)
        mm["schema_version"] = ver
        add(case, package_bytes(json_bytes(mm), files),
            "BH_PKG_ERR_MANIFEST_SCHEMA")
    mm = copy.deepcopy(m)
    mm["schema_version"] = "1"
    add("schema_string", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")

    # Missing / unknown fields.
    mm = copy.deepcopy(m)
    del mm["publisher"]
    add("missing_required_field", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")
    mm = copy.deepcopy(m)
    mm["unknown_field"] = "x"
    add("unknown_top_field", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")
    mm = copy.deepcopy(m)
    mm["permissions"] = ["network", "camera"]
    add("unknown_permission", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_PERMISSION")
    mm = copy.deepcopy(m)
    mm["target"] = {"arch": "mips64", "personality": "native"}
    add("unknown_arch", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")
    mm = copy.deepcopy(m)
    mm["target"] = {"arch": "x86_64", "personality": "macos"}
    add("unknown_personality", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")
    mm = copy.deepcopy(m)
    mm["requirements"] = {"memory_profile": "nanokernel"}
    add("unknown_memory_profile", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")
    mm = copy.deepcopy(m)
    mm["requirements"] = {"capabilities": ["quantum.teleport"]}
    add("unknown_capability", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")
    mm = copy.deepcopy(m)
    mm["requirements"] = {"memory_bytes": -1}
    add("negative_memory_bytes", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_SYNTAX")
    mm = copy.deepcopy(m)
    mm["requirements"] = {"memory_bytes": 1.5}
    add("fraction_memory_bytes", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_MANIFEST_FIELD")

    # Field value validation.
    for field, value, case in (
        ("entry_sha256", "deadbeef", "bad_sha_format_short"),
        ("entry_sha256", "zz" * 32, "bad_sha_format_hex"),
        ("id", "Bad App!", "bad_id"),
        ("id", "nodot", "bad_id_no_dot"),
        ("version", "1.2.3.4", "bad_version_components"),
        ("version", "01.2", "bad_version_leading_zero"),
        ("min_os_version", "x.y", "bad_min_os_version"),
        ("entry_point", "../bin/demo", "entry_path_traversal"),
        ("entry_point", "/bin/demo", "entry_path_absolute"),
        ("entry_point", "bin\\demo", "entry_path_backslash"),
        ("entry_point", "bin/./demo", "entry_path_dot"),
        ("entry_point", "bin/demo/", "entry_path_trailing_slash"),
    ):
        mm = copy.deepcopy(m)
        mm[field] = value
        expected = "BH_PKG_ERR_DIGEST_FORMAT" if field == "entry_sha256" else "BH_PKG_ERR_MANIFEST_FIELD"
        add(case, package_bytes(json_bytes(mm), files), expected)

    # Package content validation.
    mm = copy.deepcopy(m)
    mm["entry_point"] = "bin/missing"
    add("entry_point_missing", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_ENTRY_MISSING")
    mm = copy.deepcopy(m)
    mm["entry_point"] = "bin"
    add("entry_point_directory", package_bytes(json_bytes(mm), {
        "assets/data.bin": DATA,
    }, extra_entries=[{"name": "bin/", "dir": True}]),
        "BH_PKG_ERR_ENTRY_MISSING")
    mm = copy.deepcopy(m)
    mm["entry_point"] = "manifest.json"
    add("entry_point_is_manifest", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_PATH_CONFLICT")

    add("asset_missing", package_bytes(json_bytes(m), {"bin/demo": ENTRY}),
        "BH_PKG_ERR_RESOURCE_MISSING")
    mm = copy.deepcopy(m)
    mm["assets"] = [{"path": "bin/demo", "sha256": sha256_hex(ENTRY)}]
    add("asset_conflicts_entry", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_PATH_CONFLICT")
    mm = copy.deepcopy(m)
    mm["assets"] = [
        {"path": "assets/data.bin", "sha256": sha256_hex(DATA)},
        {"path": "assets/data.bin", "sha256": sha256_hex(DATA)},
    ]
    add("duplicate_asset_path", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_PATH_CONFLICT")
    mm = copy.deepcopy(m)
    mm["assets"] = [{"path": "manifest.json", "sha256": sha256_hex(b"x")}]
    add("asset_is_manifest", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_PATH_CONFLICT")

    mm = copy.deepcopy(m)
    mm["dependencies"] = [{"id": "org.bharat.runtime"}, {"id": "org.bharat.runtime"}]
    add("duplicate_dependency", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_DUPLICATE_IDENTITY")
    mm = copy.deepcopy(m)
    mm["dependencies"] = [{"id": "org.bharat.demo"}]
    add("self_dependency", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_DUPLICATE_IDENTITY")

    add("undeclared_file", package_bytes(good, {
        **files, "extras/notes.txt": b"undeclared",
    }), "BH_PKG_ERR_UNDECLARED_CONTENT")

    mm = copy.deepcopy(m)
    mm["entry_point"] = "a"
    mm["entry_sha256"] = sha256_hex(b"A")
    mm["assets"] = [{"path": "a/b", "sha256": sha256_hex(b"B")}]
    add("conflicting_paths", package_bytes(json_bytes(mm), {
        "a": b"A", "a/b": b"B",
    }), "BH_PKG_ERR_PATH_CONFLICT")

    # Integrity mismatches (valid ZIP CRC, wrong declared digest/size).
    mm = copy.deepcopy(m)
    mm["entry_sha256"] = sha256_hex(b"different entry bytes")
    add("entry_digest_mismatch", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_DIGEST_MISMATCH")
    mm = copy.deepcopy(m)
    mm["assets"][0]["sha256"] = sha256_hex(b"different asset bytes")
    add("asset_digest_mismatch", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_DIGEST_MISMATCH")
    mm = copy.deepcopy(m)
    mm["assets"][0]["size_bytes"] = len(DATA) + 1
    add("asset_size_mismatch", package_bytes(json_bytes(mm), files),
        "BH_PKG_ERR_SIZE_MISMATCH")

    # Corrupted content: stored entries with flipped data bytes.
    good_stored_m = json_bytes(m)
    arch = bytearray(package_bytes(good_stored_m, {"bin/demo": ENTRY, "assets/data.bin": DATA},
                                   manifest_method=0))
    # Find entry data of bin/demo via local header search.
    for name, expect in ((b"bin/demo", "BH_PKG_ERR_CONTENT"),
                         (b"assets/data.bin", "BH_PKG_ERR_CONTENT")):
        buf = bytearray(package_bytes(good_stored_m, {"bin/demo": ENTRY, "assets/data.bin": DATA},
                                      manifest_method=0))
        idx = buf.find(b"PK\x03\x04")
        while idx != -1:
            nlen = struct.unpack_from("<H", buf, idx + 26)[0]
            elen = struct.unpack_from("<H", buf, idx + 28)[0]
            ename = bytes(buf[idx + 30:idx + 30 + nlen])
            data_off = idx + 30 + nlen + elen
            if ename == name:
                buf[data_off] ^= 0xFF
                break
            idx = buf.find(b"PK\x03\x04", idx + 1)
        case = "corrupted_entry" if name == b"bin/demo" else "corrupted_asset"
        add(case, bytes(buf), expect)
    buf = bytearray(package_bytes(good_stored_m, {"bin/demo": ENTRY, "assets/data.bin": DATA},
                                  manifest_method=0))
    # Flip a byte inside the stored manifest payload.
    idx = buf.find(b"PK\x03\x04")
    nlen = struct.unpack_from("<H", buf, idx + 26)[0]
    elen = struct.unpack_from("<H", buf, idx + 28)[0]
    buf[idx + 30 + nlen + elen] ^= 0xFF
    add("corrupted_manifest", bytes(buf), "BH_PKG_ERR_CONTENT")

    # Archive type and structure rejections.
    add("symlink_entry", build_zip([
        {"name": "manifest.json", "data": good},
        {"name": "bin/demo", "data": ENTRY},
        {"name": "assets/data.bin", "data": DATA, "symlink": True},
    ]), "BH_PKG_ERR_UNSUPPORTED_ENTRY")
    add("duplicate_zip_entry", build_zip([
        {"name": "manifest.json", "data": good},
        {"name": "bin/demo", "data": ENTRY},
        {"name": "bin/demo", "data": ENTRY},
        {"name": "assets/data.bin", "data": DATA},
    ]), "BH_PKG_ERR_ZIP")
    add("zip_traversal", build_zip([
        {"name": "manifest.json", "data": good},
        {"name": "../evil", "data": b"evil"},
    ]), "BH_PKG_ERR_ZIP")
    add("unsupported_compression", build_zip([
        {"name": "manifest.json", "data": good},
        {"name": "bin/demo", "data": ENTRY, "method": 12},
    ]), "BH_PKG_ERR_UNSUPPORTED_ENTRY")

    (root / "invalid_cases.tsv").write_text(
        "".join("%s\t%s\n" % c for c in cases), encoding="utf-8"
    )


def main():
    if len(sys.argv) != 2:
        print("usage: gen_pkg_fixtures.py <output-dir>", file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    root.mkdir(parents=True, exist_ok=True)
    make_valid(root)
    make_invalid(root)
    print("package fixtures generated in", root)
    return 0


if __name__ == "__main__":
    sys.exit(main())
