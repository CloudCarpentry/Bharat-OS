#!/usr/bin/env python3
"""Independent SD metadata fixtures for the portable SD protocol host test.

This script does not share code with the C implementation. It builds CSD, CID,
OCR and SCR fixtures from first principles and writes sd_fixtures.txt with the
expected decoded values. The C test parses the fixtures and compares.
"""

import os
import struct
import sys


def crc7(data):
    crc = 0
    for b in data:
        for i in range(7, -1, -1):
            bit = (b >> i) & 1
            top = (crc >> 6) & 1
            crc = (crc << 1) & 0x7F
            if top ^ bit:
                crc ^= 0x09
    return crc


def finish(raw):
    raw[15] = ((crc7(raw[:15]) & 0x7F) << 1) | 1
    return bytes(raw)


def csd_v1(c_size, c_size_mult, read_bl_len=9, ccc=0x135, partial=0):
    raw = bytearray(16)
    raw[0] = 0x00
    raw[1] = 0x0E
    raw[2] = 0x00
    raw[3] = 0x32
    raw[4] = (ccc >> 4) & 0xFF
    raw[5] = ((ccc & 0x0F) << 4) | (read_bl_len & 0x0F)
    raw[6] = ((partial & 1) << 7) | ((c_size >> 10) & 0x03)
    raw[7] = (c_size >> 2) & 0xFF
    raw[8] = ((c_size & 0x03) << 6)
    raw[9] = (c_size_mult >> 1) & 0x03
    raw[10] = ((c_size_mult & 1) << 7) | 0x40 | (63 & 0x3F)
    raw[11] = 0x80
    raw[12] = (2 << 2) | ((read_bl_len >> 2) & 0x03)
    raw[13] = (read_bl_len & 0x03) << 6
    raw[14] = 0x00
    capacity = (c_size + 1) * (1 << (c_size_mult + 2)) * (1 << read_bl_len)
    return finish(raw), capacity, 1 << read_bl_len, "byte", 0, ccc, read_bl_len


def csd_v2(c_size, structure=1, read_bl_len=9, ccc=0x135):
    raw = bytearray(16)
    raw[0] = (structure & 0x03) << 6
    raw[1] = 0x0E
    raw[2] = 0x00
    raw[3] = 0x32
    raw[4] = (ccc >> 4) & 0xFF
    raw[5] = ((ccc & 0x0F) << 4) | (read_bl_len & 0x0F)
    raw[6] = (c_size >> 16) & 0x3F
    raw[7] = (c_size >> 8) & 0xFF
    raw[8] = c_size & 0xFF
    raw[9] = 0x00
    raw[10] = 0x7F
    raw[11] = 0x80
    raw[12] = (2 << 2) | 0x02
    raw[13] = 0x40
    raw[14] = 0x00
    capacity = (c_size + 1) * 512 * 1024
    return finish(raw), capacity, 512, "block", structure, ccc, read_bl_len


def cid_bytes(manufacturer, oem, product, revision, serial, year, month):
    raw = bytearray(16)
    raw[0] = manufacturer
    raw[1] = (oem >> 8) & 0xFF
    raw[2] = oem & 0xFF
    raw[3:8] = product.encode("ascii")[:5].ljust(5, b" ")
    raw[8] = revision
    raw[9:13] = struct.pack(">I", serial & 0xFFFFFFFF)
    year_off = year - 2000
    raw[13] = (year_off >> 4) & 0x0F
    raw[14] = ((year_off & 0x0F) << 4) | (month & 0x0F)
    return finish(raw)


def scr_bytes(sd_spec, bus_width, spec3):
    raw = bytearray(8)
    raw[0] = sd_spec & 0x0F
    raw[1] = bus_width & 0x0F
    raw[2] = 0x80 if spec3 else 0x00
    return bytes(raw)


def main():
    if len(sys.argv) < 2:
        print("usage: sd_fixture_gen.py <outdir>")
        return 1
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    lines = []
    csd_cases = [
        csd_v1(255, 7, 9, 0x135, 1),            # 64 MiB SDSC
        csd_v1(4095, 7, 9, 0x1B5, 0),           # 1 GiB SDSC
        csd_v1(4095, 7, 10, 0x1B5, 0),          # 2 GiB SDSC, 1024-byte read block
        csd_v2(8191, 1, 9, 0x1B5),              # 4 GiB SDHC
        csd_v2(65535, 1, 9, 0x1B5),             # 32 GiB SDHC
        csd_v2(131071, 2, 9, 0x1B5),            # 64 GiB SDXC
        csd_v2(4194303, 2, 9, 0x1B5),           # 2 TiB SDXC maximum
    ]
    for raw, cap, bs, mode, struct_, ccc, rbl in csd_cases:
        lines.append("CSD|%s|%d|%d|%s|%d|%d|%d" % (
            raw.hex(), cap, bs, mode, struct_, ccc, rbl))

    cid = cid_bytes(0x1B, 0x4248, "TEST1", 0x21, 0xCAFEBABE, 2026, 7)
    lines.append("CID|%s|%d|%d|%s|%d|%d|%d|%d" % (
        cid.hex(), 0x1B, 0x4248, "TEST1", 0x21, 0xCAFEBABE, 2026, 7))

    ocr_cases = [
        (0x80FF8000, 0x00FF8000, 0, 1, 0),
        (0xC0FF8000, 0x00FF8000, 1, 1, 0),
        (0x00FF8000, 0x00FF8000, 0, 0, 0),
        (0xC1FF8000, 0x00FF8000, 1, 1, 1),
        (0x80200000, 0x00200000, 0, 1, 0),
    ]
    for raw, window, ccs, ready, s18a in ocr_cases:
        lines.append("OCR|%08x|%08x|%d|%d|%d" % (
            raw, window, ccs, ready, s18a))

    scr = scr_bytes(2, 0x05, 1)
    lines.append("SCR|%s|%d|%d|%d|%d" % (scr.hex(), 2, 0x05, 1, 1))

    # Negative fixtures: each must be rejected by the checked parser.
    bad_csd = bytearray(csd_v1(255, 7, 9)[0])
    bad_csd[15] ^= 0x02  # CRC7 damage
    lines.append("BADCSD|%s" % bytes(bad_csd).hex())
    bad_csd2 = bytearray(csd_v1(255, 7, 9)[0])
    bad_csd2[0] = 0xC0  # reserved CSD structure 3
    raw = finish(bad_csd2)
    lines.append("BADCSD|%s" % raw.hex())
    bad_csd3 = bytearray(csd_v1(4095, 7, 11)[0])  # 4 GiB SDSC is invalid
    lines.append("BADCSD|%s" % finish(bad_csd3).hex())
    bad_cid = bytearray(cid)
    bad_cid[14] = (bad_cid[14] & 0xF0) | 13  # month 13
    lines.append("BADCID|%s" % finish(bad_cid).hex())
    bad_scr = bytearray(scr)
    bad_scr[0] = 0x12  # SCR_STRUCTURE != 0
    lines.append("BADSCR|%s" % bytes(bad_scr).hex())

    path = os.path.join(outdir, "sd_fixtures.txt")
    with open(path, "w", encoding="ascii") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote %s (%d fixtures)" % (path, len(lines)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
