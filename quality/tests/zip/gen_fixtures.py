#!/usr/bin/env python3
"""Generate independent ZIP and DEFLATE test fixtures for BH-PKG-P0-001A.

Uses only the Python standard library (zipfile, zlib, struct). No project code
is used to build the archives, so extraction results are independent.
"""
import os
import random
import struct
import sys
import zlib
import zipfile
from pathlib import Path


def raw_deflate(data: bytes, level: int = 6, strategy: int = 0) -> bytes:
    c = zlib.compressobj(level, zlib.DEFLATED, -15, 8, strategy)
    return c.compress(data) + c.flush()


def zlib_wrap(data: bytes, level: int = 6) -> bytes:
    return zlib.compress(data, level)


def build_zip(entries, comment=b"", eocd=None):
    """Build a raw ZIP archive with full control over header fields.

    Each entry can override any central or local field to create malformed
    archives. Entries normally provide: name (bytes), data (uncompressed),
    method (0 or 8), flags, comp, uncomp, crc, and optional overrides.
    """
    out = bytearray()
    central = bytearray()
    for e in entries:
        name = e["name"]
        method = e.get("cmethod", e.get("method", 0))
        lmethod = e.get("lmethod", e.get("method", 0))
        flags = e.get("cflags", e.get("flags", 0))
        lflags = e.get("lflags", e.get("flags", 0))
        uncomp = e.get("uncomp", e.get("data", b""))
        if method == 8 and "comp" in e:
            comp = e["comp"]
        elif "comp" in e:
            comp = e["comp"]
        elif method == 8:
            comp = raw_deflate(uncomp, e.get("level", 6), e.get("strategy", 0))
        else:
            comp = uncomp
        crc = e.get("ccrc", e.get("crc", zlib.crc32(uncomp) & 0xFFFFFFFF))
        lcrc = e.get("lcrc", crc if not (lflags & 8) else 0)
        ccomp = e.get("ccomp", len(comp))
        luncomp = e.get("luncomp", len(uncomp) if not (lflags & 8) else 0)
        cuncomp = e.get("cuncomp", len(uncomp))
        lcomp = e.get("lcomp", len(comp) if not (lflags & 8) else 0)

        lh_off = e.get("local_offset", len(out))
        lname = e.get("lname", name)
        lextra = e.get("lextra", b"")
        if "local_sig" in e:
            lsig = e["local_sig"]
        else:
            lsig = 0x04034B50

        out += struct.pack(
            "<IHHHHHIIIHH",
            lsig, 20, lflags, lmethod, 0, 0, lcrc, lcomp, luncomp,
            len(lname), len(lextra),
        )
        out += lname + lextra + comp
        if lflags & 8:
            dcrc = e.get("desc_crc", crc)
            dcomp = e.get("desc_comp", len(comp))
            duncomp = e.get("desc_uncomp", len(uncomp))
            if e.get("desc_sig", True):
                out += struct.pack("<IIII", 0x08074B50, dcrc, dcomp, duncomp)
            else:
                out += struct.pack("<III", dcrc, dcomp, duncomp)

        cname = e.get("cname", name)
        cextra = e.get("cextra", b"")
        csig = e.get("central_sig", 0x02014B50)
        vmb = e.get("version_made_by", (3 << 8) | 20)
        cdisk = e.get("cdisk", 0)
        coff = e.get("coff", lh_off)
        eattr = e.get("eattr", 0)
        central += struct.pack(
            "<IHHHHHHIIIHHHHHII",
            csig, vmb, 20, flags, method, 0, 0, crc, ccomp, cuncomp,
            len(cname), len(cextra), 0, cdisk, 0, eattr, coff,
        )
        central += cname + cextra

    cd_off = len(out)
    out += central
    ov = eocd or {}
    count = ov.get("entries", len(entries))
    count_disk = ov.get("entries_disk", count)
    disk_no = ov.get("disk_no", 0)
    cd_disk = ov.get("cd_disk", 0)
    cd_size = ov.get("cd_size", len(central))
    cd_offset = ov.get("cd_offset", cd_off)
    clen = ov.get("comment_len", len(comment))
    out += struct.pack(
        "<IHHHHIIH",
        0x06054B50, disk_no, cd_disk, count_disk, count, cd_size, cd_offset, clen,
    )
    out += comment
    return bytes(out)


def write_valid_case(root: Path, name: str, specs, comment=b""):
    """Create archive with Python zipfile and expected output files."""
    case = root / "valid" / name
    exp = case / "expected"
    case.mkdir(parents=True, exist_ok=True)
    exp.mkdir(parents=True, exist_ok=True)
    meta_lines = []
    with zipfile.ZipFile(case / "archive.zip", "w") as zf:
        zf.comment = comment
        for spec in specs:
            ename = spec["name"]
            if spec.get("dir"):
                zi = zipfile.ZipInfo(ename)
                zi.external_attr = (0o40755 << 16) | 0x10
                zf.writestr(zi, b"", compress_type=zipfile.ZIP_STORED)
                meta_lines.append("D " + ename.encode("utf-8").hex())
            else:
                zi = zipfile.ZipInfo(ename)
                zi.compress_type = spec.get("method", zipfile.ZIP_DEFLATED)
                data = spec["data"]
                zf.writestr(zi, data, compress_type=zi.compress_type)
                p = exp / ename
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(data)
                crc = zlib.crc32(data) & 0xFFFFFFFF
                meta_lines.append(
                    "F %s %d %08x" % (ename.encode("utf-8").hex(), len(data), crc)
                )
    (case / "meta.tsv").write_text("\n".join(meta_lines) + "\n", encoding="utf-8")
    if comment:
        (case / "comment.txt").write_bytes(comment)


def gen_valid(root: Path):
    random.seed(0xB007)
    cases = []

    write_valid_case(root, "empty_archive", [])
    cases.append("empty_archive")

    write_valid_case(root, "empty_file_stored", [
        {"name": "empty.bin", "data": b"", "method": zipfile.ZIP_STORED},
    ])
    cases.append("empty_file_stored")

    write_valid_case(root, "empty_file_deflate", [
        {"name": "empty.bin", "data": b"", "method": zipfile.ZIP_DEFLATED},
    ])
    cases.append("empty_file_deflate")

    stored_data = b"stored content\n" * 20
    deflated_data = (b"deflate repeated line 0123456789\n" * 200) + bytes(range(256))
    write_valid_case(root, "basic_mixed", [
        {"name": "stored.txt", "data": stored_data, "method": zipfile.ZIP_STORED},
        {"name": "deflated.bin", "data": deflated_data, "method": zipfile.ZIP_DEFLATED},
        {"name": "small.bin", "data": b"A", "method": zipfile.ZIP_DEFLATED},
    ])
    cases.append("basic_mixed")

    write_valid_case(root, "directories", [
        {"name": "dir/", "dir": True},
        {"name": "dir/sub/", "dir": True},
        {"name": "dir/sub/file.txt", "data": b"nested", "method": zipfile.ZIP_DEFLATED},
        {"name": "top.bin", "data": bytes(range(64)), "method": zipfile.ZIP_STORED},
    ])
    cases.append("directories")

    utf_names = ["caf\u00e9.txt", "\u65e5\u672c\u8a9e/\u30d5\u30a1\u30a4\u30eb.bin",
                 "emoji-\U0001f600.dat"]
    write_valid_case(root, "utf8_names", [
        {"name": n, "data": ("data-" + n).encode("utf-8") * 4,
         "method": zipfile.ZIP_DEFLATED if i % 2 else zipfile.ZIP_STORED}
        for i, n in enumerate(utf_names)
    ])
    cases.append("utf8_names")

    write_valid_case(root, "archive_comment", [
        {"name": "a.txt", "data": b"hello", "method": zipfile.ZIP_DEFLATED},
    ], comment=b"Bharat-OS archive comment \xc2\xa9 test")
    cases.append("archive_comment")

    # Data descriptor archives (flag bit 3) built directly.
    for cname, method in [("descriptor_stored", 0), ("descriptor_deflate", 8)]:
        data = b"descriptor payload " * 30
        comp = data if method == 0 else raw_deflate(data)
        arch = build_zip([
            {"name": b"desc.bin", "data": data, "method": method,
             "comp": comp, "uncomp": data, "flags": 8},
        ])
        # Verify with Python zipfile as an independent reference.
        with zipfile.ZipFile(__import__("io").BytesIO(arch)) as zf:
            assert zf.read("desc.bin") == data
            assert zf.getinfo("desc.bin").flag_bits & 8
        case = root / "valid" / cname
        (case / "expected").mkdir(parents=True, exist_ok=True)
        (case / "archive.zip").write_bytes(arch)
        (case / "expected" / "desc.bin").write_bytes(data)
        crc = zlib.crc32(data) & 0xFFFFFFFF
        (case / "meta.tsv").write_text(
            "F %s %d %08x\n" % (b"desc.bin".hex(), len(data), crc)
        )
        cases.append(cname)

    # Descriptor without optional signature.
    data = b"no signature descriptor data"
    comp = raw_deflate(data)
    arch = build_zip([
        {"name": b"nosig.bin", "data": data, "method": 8, "comp": comp,
         "uncomp": data, "flags": 8, "desc_sig": False, "lcrc": 0},
    ])
    case = root / "valid" / "descriptor_no_signature"
    (case / "expected").mkdir(parents=True, exist_ok=True)
    (case / "archive.zip").write_bytes(arch)
    (case / "expected" / "nosig.bin").write_bytes(data)
    (case / "meta.tsv").write_text(
        "F %s %d %08x\n" % (b"nosig.bin".hex(), len(data), zlib.crc32(data) & 0xFFFFFFFF)
    )
    cases.append("descriptor_no_signature")

    # APK-like archive with dummy entries. Not executable DEX or installable.
    apk_specs = [
        {"name": "AndroidManifest.xml", "data": b"\x03\x00\x08\x00" + b"dummy-manifest" * 20,
         "method": zipfile.ZIP_DEFLATED},
        {"name": "classes.dex", "data": b"dex\n035\x00" + bytes(range(256)) * 8,
         "method": zipfile.ZIP_DEFLATED},
        {"name": "resources.arsc", "data": b"RES_TABLE" + b"\x00" * 120,
         "method": zipfile.ZIP_STORED},
        {"name": "res/layout/main.xml", "data": b"<layout>dummy</layout>" * 10,
         "method": zipfile.ZIP_DEFLATED},
        {"name": "res/raw/data.bin", "data": bytes((i * 7) & 0xFF for i in range(1024)),
         "method": zipfile.ZIP_STORED},
        {"name": "META-INF/MANIFEST.MF", "data": b"Manifest-Version: 1.0\n\n",
         "method": zipfile.ZIP_DEFLATED},
        {"name": "lib/arm64-v8a/libdummy.so", "data": b"\x7fELF" + b"\x00" * 60,
         "method": zipfile.ZIP_DEFLATED},
        {"name": "assets/", "dir": True},
        {"name": "assets/model.bin", "data": bytes(range(256)) * 16,
         "method": zipfile.ZIP_DEFLATED},
    ]
    write_valid_case(root, "apk_like", apk_specs)
    cases.append("apk_like")

    # Random valid archives.
    safe_chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"
    utf_pool = ["caf\u00e9", "\u00fcber", "\u65e5\u672c", "\U0001f680"]
    for n in range(40):
        specs = []
        count = random.randint(1, 7)
        dirs = set()
        for i in range(count):
            depth = random.randint(1, 3)
            parts = ["".join(random.choice(safe_chars) for _ in range(random.randint(2, 8)))
                     for _ in range(depth)]
            if random.random() < 0.15:
                parts[0] = random.choice(utf_pool)
            base = ("".join(parts)) if depth == 1 else "/".join(parts)
            if random.random() < 0.2:
                name = base + "/"
                specs.append({"name": name, "dir": True})
                continue
            name = base + ".dat"
            size = random.choice([0, 1, 17, 250, 4096, 9000])
            mode = random.random()
            if mode < 0.4:
                data = bytes(random.getrandbits(8) for _ in range(size))
            elif mode < 0.7:
                chunk = b"BharatOS-test-" + bytes([random.getrandbits(8)])
                data = (chunk * (size // len(chunk) + 1))[:size]
            else:
                data = bytes([0]) * size
            method = random.choice([zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED])
            specs.append({"name": name, "data": data, "method": method})
        comment = b"comment-" + str(n).encode() if random.random() < 0.3 else b""
        cname = "random_%02d" % n
        write_valid_case(root, cname, specs, comment=comment)
        cases.append(cname)

    (root / "valid_cases.txt").write_text("\n".join(cases) + "\n")


def gen_malformed(root: Path):
    mroot = root / "malformed"
    mroot.mkdir(parents=True, exist_ok=True)
    manifests = []

    def add(name, data, phase, status):
        (mroot / name).write_bytes(data)
        manifests.append((name, phase, status))

    payload = b"hello malformed world"
    dfl = raw_deflate(payload)

    add("traversal_dotdot.zip",
        build_zip([{"name": b"../evil.txt", "data": payload}]), "validate", "BH_ZIP_ERR_PATH")
    add("traversal_inner.zip",
        build_zip([{"name": b"a/../b.txt", "data": payload}]), "validate", "BH_ZIP_ERR_PATH")
    add("traversal_mixed.zip",
        build_zip([{"name": b"a\\..\\b.txt", "data": payload}]), "validate", "BH_ZIP_ERR_PATH")
    add("absolute.zip",
        build_zip([{"name": b"/etc/passwd", "data": payload}]), "validate", "BH_ZIP_ERR_PATH")
    add("drive.zip",
        build_zip([{"name": b"C:/tmp/x", "data": payload}]), "validate", "BH_ZIP_ERR_PATH")
    add("unc.zip",
        build_zip([{"name": b"\\\\server\\share\\x", "data": payload}]), "validate", "BH_ZIP_ERR_PATH")
    add("nul_name.zip",
        build_zip([{"name": b"ok\x00name", "data": payload}]), "validate", "BH_ZIP_ERR_ENCODING")
    add("duplicate.zip",
        build_zip([{"name": b"a.txt", "data": b"one"},
                   {"name": b"a.txt", "data": b"two"}]), "validate", "BH_ZIP_ERR_DUPLICATE")
    add("duplicate_norm.zip",
        build_zip([{"name": b"dir", "data": b"one"},
                   {"name": b"dir/", "comp": b"", "uncomp": b"", "method": 0,
                    "eattr": 0o40755 << 16}]), "validate", "BH_ZIP_ERR_DUPLICATE")
    add("symlink.zip",
        build_zip([{"name": b"link", "data": payload, "eattr": 0o120777 << 16}]),
        "validate", "BH_ZIP_ERR_UNSUPPORTED")
    add("special_fifo.zip",
        build_zip([{"name": b"fifo", "data": payload, "eattr": 0o010644 << 16}]),
        "validate", "BH_ZIP_ERR_UNSUPPORTED")
    add("encrypted.zip",
        build_zip([{"name": b"a.txt", "data": payload, "flags": 0x0001}]),
        "validate", "BH_ZIP_ERR_ENCRYPTED")
    add("encrypted_central_only.zip",
        build_zip([{"name": b"a.txt", "data": payload, "cflags": 0x0001}]),
        "validate", "BH_ZIP_ERR_ENCRYPTED")
    add("strong_encrypt.zip",
        build_zip([{"name": b"a.txt", "data": payload, "flags": 0x0040}]),
        "validate", "BH_ZIP_ERR_ENCRYPTED")
    add("zip64_sizes.zip",
        build_zip([{"name": b"a.txt", "data": payload, "ccomp": 0xFFFFFFFF}]),
        "validate", "BH_ZIP_ERR_ZIP64")
    add("zip64_local.zip",
        build_zip([{"name": b"a.txt", "data": payload, "lcomp": 0xFFFFFFFF}]),
        "validate", "BH_ZIP_ERR_ZIP64")
    add("zip64_eocd.zip",
        build_zip([{"name": b"a.txt", "data": payload}], eocd={"entries": 0xFFFF}),
        "validate", "BH_ZIP_ERR_ZIP64")
    add("zip64_extra.zip",
        build_zip([{"name": b"a.txt", "data": payload, "cextra": b"\x01\x00\x00\x00"}]),
        "validate", "BH_ZIP_ERR_ZIP64")
    add("multi_disk.zip",
        build_zip([{"name": b"a.txt", "data": payload}], eocd={"disk_no": 1}),
        "validate", "BH_ZIP_ERR_MULTI_DISK")
    add("multi_disk_entry.zip",
        build_zip([{"name": b"a.txt", "data": payload, "cdisk": 1}]),
        "validate", "BH_ZIP_ERR_MULTI_DISK")
    add("unsupported_method.zip",
        build_zip([{"name": b"a.txt", "data": payload, "method": 12, "comp": payload,
                    "uncomp": payload}]), "validate", "BH_ZIP_ERR_UNSUPPORTED")
    add("bad_utf8.zip",
        build_zip([{"name": b"\xff\xfe.txt", "data": payload, "flags": 0x0800}]),
        "validate", "BH_ZIP_ERR_ENCODING")
    add("bad_extra_tlv.zip",
        build_zip([{"name": b"a.txt", "data": payload, "cextra": b"\x01\x02"}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("local_sig.zip",
        build_zip([{"name": b"a.txt", "data": payload, "local_sig": 0x11223344}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("central_sig.zip",
        build_zip([{"name": b"a.txt", "data": payload, "central_sig": 0x11223344}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("local_method_mismatch.zip",
        build_zip([{"name": b"a.txt", "data": payload, "method": 0, "lmethod": 8}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("local_name_mismatch.zip",
        build_zip([{"name": b"a.txt", "data": payload, "lname": b"b.txt"}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("local_crc_mismatch.zip",
        build_zip([{"name": b"a.txt", "data": payload, "lcrc": 0x12345678}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("bad_descriptor_crc.zip",
        build_zip([{"name": b"a.txt", "data": payload, "flags": 8, "desc_crc": 0xDEADBEEF}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("empty_name.zip",
        build_zip([{"name": b"", "data": payload}]), "validate", "BH_ZIP_ERR_MALFORMED")
    add("dir_with_data.zip",
        build_zip([{"name": b"d/", "data": b"x", "method": 0, "eattr": 0o40755 << 16}]),
        "validate", "BH_ZIP_ERR_MALFORMED")
    add("oversized_entry.zip",
        build_zip([{"name": b"big.bin", "data": b"x", "cuncomp": 32 * 1024 * 1024}]),
        "validate", "BH_ZIP_ERR_LIMIT")
    add("cd_offset_range.zip",
        build_zip([{"name": b"a.txt", "data": payload}],
                  eocd={"cd_offset": 0x7FFFFFFF}), "validate", "BH_ZIP_ERR_MALFORMED")
    add("comment_len.zip",
        build_zip([{"name": b"a.txt", "data": payload}],
                  eocd={"comment_len": 5}), "validate", "BH_ZIP_ERR_MALFORMED")

    # Missing/truncated EOCD.
    good = build_zip([{"name": b"a.txt", "data": payload}])
    add("truncated_eocd.zip", good[:-6], "validate", "BH_ZIP_ERR_MALFORMED")
    add("truncated_short.zip", b"PK\x03\x04", "validate", "BH_ZIP_ERR_TRUNCATED")

    # Overlapping records: entry 1 data spans entry 2's local header.
    overlap = build_zip([
        {"name": b"a.txt", "data": b"A" * 10, "method": 0},
        {"name": b"b.txt", "data": b"B" * 10, "method": 0},
    ])
    # Entry 1 data offset = 30 + len("a.txt") = 35; make its size reach into
    # entry 2's local header (offset 45) and still match local and central.
    ov = bytearray(overlap)
    struct.pack_into("<I", ov, 18, 30)  # local comp size
    struct.pack_into("<I", ov, 22, 30)  # local uncomp size
    cd_sig = ov.find(b"PK\x01\x02")
    struct.pack_into("<I", ov, cd_sig + 20, 30)  # central comp
    struct.pack_into("<I", ov, cd_sig + 24, 30)  # central uncomp
    add("overlap.zip", bytes(ov), "validate", "BH_ZIP_ERR_OVERLAP")

    # CRC mismatch: valid structure, corrupted stored data.
    crc_bad = bytearray(build_zip([{"name": b"a.txt", "data": payload}]))
    data_off = 30 + len(b"a.txt")
    crc_bad[data_off] ^= 0xFF
    add("crc_mismatch.zip", bytes(crc_bad), "read", "BH_ZIP_ERR_CRC")

    # Valid descriptor archive used for budget/limit tests via reader limits.
    desc_ok = build_zip([
        {"name": b"desc.bin", "data": payload, "method": 0,
         "comp": payload, "uncomp": payload, "flags": 8},
    ])
    add("descriptor_valid.zip", desc_ok, "validate", "BH_ZIP_OK")

    (root / "malformed_cases.tsv").write_text(
        "".join("%s\t%s\t%s\n" % row for row in manifests)
    )


def gen_deflate_corpus(root: Path):
    random.seed(0xDEF1A7E)
    count = 10000
    with open(root / "deflate_corpus.bin", "wb") as f:
        f.write(struct.pack("<II", 0x44464C54, count))
        for i in range(count):
            size = random.choice([0, 1, 2, 3, 5, 8, 13, 31, 64, 127, 256, 400])
            mode = i % 5
            if mode == 0:
                raw = bytes(random.getrandbits(8) for _ in range(size))
            elif mode == 1:
                pat = bytes([random.getrandbits(8) for _ in range(random.randint(1, 5))])
                raw = (pat * (size // len(pat) + 1))[:size]
            elif mode == 2:
                raw = bytes(size)
            elif mode == 3:
                raw = (b"the quick brown fox jumps over the lazy dog " * 20)[:size]
            else:
                raw = bytes((j * 37 + i) & 0xFF for j in range(size))
            level = random.choice([0, 1, 6, 9])
            strategy = random.choice([
                zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED, zlib.Z_HUFFMAN_ONLY,
                zlib.Z_RLE, zlib.Z_FIXED,
            ])
            comp = raw_deflate(raw, level, strategy)
            f.write(struct.pack("<II", len(raw), len(comp)))
            f.write(raw)
            f.write(comp)

    zcount = 300
    with open(root / "zlib_corpus.bin", "wb") as f:
        f.write(struct.pack("<II", 0x5A4C4942, zcount))
        for i in range(zcount):
            size = random.choice([0, 1, 15, 100, 1000, 4096])
            raw = bytes(random.getrandbits(8) for _ in range(size))
            if i % 2:
                raw = (b"repeat-" * (size // 7 + 1))[:size]
            comp = zlib_wrap(raw, random.choice([1, 6, 9]))
            f.write(struct.pack("<II", len(raw), len(comp)))
            f.write(raw)
            f.write(comp)


def main():
    if len(sys.argv) != 2:
        print("usage: gen_fixtures.py <output-dir>", file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    root.mkdir(parents=True, exist_ok=True)
    gen_valid(root)
    gen_malformed(root)
    gen_deflate_corpus(root)
    print("fixtures generated in", root)
    return 0


if __name__ == "__main__":
    sys.exit(main())
