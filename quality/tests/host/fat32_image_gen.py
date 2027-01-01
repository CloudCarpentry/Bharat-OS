#!/usr/bin/env python3
"""Independent FAT32 reference image and file generator (host-side only).

This generator does not share code with the C engine or the C test builder.
It writes sparse FAT32 images (superfloppy, MBR, GPT) and reference files that
the host test compares byte-for-byte against engine reads.
"""

import binascii
import os
import struct
import sys

BS = 512
SPC = 1
RESERVED = 32
NUM_FATS = 2
FAT_SIZE = 520
CLUSTERS = 65525
DATA_START = RESERVED + NUM_FATS * FAT_SIZE
TOTAL = DATA_START + CLUSTERS * SPC
MEDIA = 0xF8


def le16(v):
    return struct.pack("<H", v & 0xFFFF)


def le32(v):
    return struct.pack("<I", v & 0xFFFFFFFF)


def le64(v):
    return struct.pack("<Q", v & 0xFFFFFFFFFFFFFFFF)


class Disk:
    def __init__(self, bs, capacity):
        self.bs = bs
        self.capacity = capacity
        self.sectors = {}

    def sec(self, lba):
        assert 0 <= lba < self.capacity
        if lba not in self.sectors:
            self.sectors[lba] = bytearray(self.bs)
        return self.sectors[lba]

    def put(self, lba, off, data):
        self.sec(lba)[off:off + len(data)] = data

    def save(self, path):
        with open(path, "wb") as f:
            for lba in sorted(self.sectors):
                f.seek(lba * self.bs)
                f.write(self.sectors[lba])
            f.truncate(self.capacity * self.bs)


def lfn_checksum(short11):
    s = 0
    for b in short11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def utf8_to_utf16(s):
    data = s.encode("utf-8")
    units = []
    i = 0
    while i < len(data):
        b = data[i]
        if b < 0x80:
            cp = b
            i += 1
        elif b & 0xE0 == 0xC0:
            cp = ((b & 0x1F) << 6) | (data[i + 1] & 0x3F)
            i += 2
        elif b & 0xF0 == 0xE0:
            cp = ((b & 0x0F) << 12) | ((data[i + 1] & 0x3F) << 6) | (data[i + 2] & 0x3F)
            i += 3
        else:
            cp = ((b & 0x07) << 18) | ((data[i + 1] & 0x3F) << 12) | ((data[i + 2] & 0x3F) << 6) | (data[i + 3] & 0x3F)
            i += 4
        if cp <= 0xFFFF:
            units.append(cp)
        else:
            cp -= 0x10000
            units.append(0xD800 + (cp >> 10))
            units.append(0xDC00 + (cp & 0x3FF))
    return units


class Volume:
    def __init__(self, disk, base_lba, label="REFVOL"):
        self.d = disk
        self.base = base_lba
        self.label = label
        self.next_cluster = 2
        self.data_start = DATA_START
        self.total = TOTAL
        self.fat_start = [RESERVED + i * FAT_SIZE for i in range(NUM_FATS)]
        self._init_meta()
        self.root_chain = [self.alloc_cluster()]
        self.root = self.root_chain[0]
        self.root_slots = 0

    def _init_meta(self):
        d = self.d
        boot = bytearray(BS)
        boot[0:3] = b"\xEB\x58\x90"
        boot[3:11] = b"BHARAT  "
        boot[11:13] = le16(BS)
        boot[13] = SPC
        boot[14:16] = le16(RESERVED)
        boot[16] = NUM_FATS
        boot[17:19] = le16(0)
        boot[19:21] = le16(0)
        boot[21] = MEDIA
        boot[22:24] = le16(0)
        boot[24:26] = le16(32)
        boot[26:28] = le16(64)
        boot[28:32] = le32(0)
        boot[32:36] = le32(TOTAL)
        boot[36:40] = le32(FAT_SIZE)
        boot[40:42] = le16(0)
        boot[42:44] = le16(0)
        boot[44:48] = le32(2)
        boot[48:50] = le16(1)
        boot[50:52] = le16(6)
        boot[64] = 0x80
        boot[66] = 0x29
        boot[67:71] = le32(0xCAFEBABE)
        lbl = self.label.encode("ascii")[:11].ljust(11, b" ")
        boot[71:82] = lbl
        boot[82:90] = b"FAT32   "
        boot[510:512] = b"\x55\xAA"
        d.put(self.base, 0, boot)
        d.put(self.base + 6, 0, boot)
        fsi = bytearray(BS)
        fsi[0:4] = le32(0x41615252)
        fsi[484:488] = le32(0x61417272)
        fsi[488:492] = le32(CLUSTERS)
        fsi[492:496] = le32(3)
        fsi[508:512] = le32(0xAA550000)
        d.put(self.base + 1, 0, fsi)
        for f in range(NUM_FATS):
            lba = self.base + self.fat_start[f]
            d.put(lba, 0, le32(0x0FFFFF00 | MEDIA))
            d.put(lba, 4, le32(0x0FFFFFFF))

    def set_fat(self, cluster, value):
        for f in range(NUM_FATS):
            byte_off = cluster * 4
            lba = self.base + self.fat_start[f] + byte_off // BS
            off = byte_off % BS
            self.d.put(lba, off, le32(value & 0x0FFFFFFF))

    def alloc_cluster(self):
        c = self.next_cluster
        self.next_cluster += 1
        assert c <= CLUSTERS + 1
        self.set_fat(c, 0x0FFFFFFF)
        return c

    def cluster_lba(self, c):
        return self.base + DATA_START + (c - 2) * SPC

    def write_cluster(self, c, data):
        lba = self.cluster_lba(c)
        buf = bytes(data).ljust(BS * SPC, b"\x00")
        for s in range(SPC):
            self.d.put(lba + s, 0, buf[s * BS:(s + 1) * BS])

    def chain_for(self, data, fragmented=False):
        if not data:
            return 0, []
        per = BS * SPC
        n = (len(data) + per - 1) // per
        chain = []
        prev = 0
        for i in range(n):
            c = self.alloc_cluster()
            if prev:
                self.set_fat(prev, c)
            prev = c
            chain.append(c)
            if fragmented and i + 1 < n:
                self.alloc_cluster()
        self.set_fat(prev, 0x0FFFFFFF)
        for i, c in enumerate(chain):
            self.write_cluster(c, data[i * per:(i + 1) * per])
        return chain[0], chain

    def add_raw_entry(self, lba, slot, entry):
        off = slot * 32
        self.d.put(lba, off, entry)

    def push_root(self, entry):
        lba = self.cluster_lba(self.root)
        self.add_raw_entry(lba, self.root_slots, entry)
        self.root_slots += 1
        assert self.root_slots <= BS // 32

    def make_entry(self, short11, attr, first, size, long_name=None):
        short11 = short11.encode("ascii")[:11].ljust(11, b" ")
        entries = []
        if long_name is not None:
            units = utf8_to_utf16(long_name)
            units.append(0)
            nent = (len(units) + 12) // 13
            assert nent <= 20
            while len(units) < nent * 13:
                units.append(0xFFFF)
            cs = lfn_checksum(short11)
            offsets = [1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 26, 28]
            for seq in range(nent, 0, -1):
                e = bytearray(32)
                e[0] = seq | (0x40 if seq == nent else 0)
                e[11] = 0x0F
                e[13] = cs
                for k, off in enumerate(offsets):
                    u = units[(seq - 1) * 13 + k]
                    e[off:off + 2] = le16(u)
                entries.append(bytes(e))
        e = bytearray(32)
        e[0:11] = short11
        e[11] = attr
        e[20:22] = le16((first >> 16) & 0xFFFF)
        e[26:28] = le16(first & 0xFFFF)
        e[28:32] = le32(size)
        entries.append(bytes(e))
        return entries

    def add_file(self, path_data, short11, long_name, data, fragmented=False):
        first, _ = self.chain_for(data, fragmented)
        ents = self.make_entry(short11, 0x20, first, len(data), long_name)
        for e in ents:
            self.push_root(e)

    def add_dir(self, short11, long_name, nclusters=1):
        chain = []
        for i in range(nclusters):
            c = self.alloc_cluster()
            if i:
                self.set_fat(chain[-1], c)
            chain.append(c)
        self.set_fat(chain[-1], 0x0FFFFFFF)
        ents = self.make_entry(short11, 0x10, chain[0], 0, long_name)
        for e in ents:
            self.push_root(e)
        return chain

    def add_dir_entry(self, chain, slot, entry):
        lba = self.cluster_lba(chain[slot // (BS // 32)])
        self.add_raw_entry(lba, slot % (BS // 32), entry)


def build_volume(disk, base):
    vol = Volume(disk, base)
    # Volume label entry (must be ignored by enumeration).
    lbl = bytearray(32)
    lbl[0:11] = b"REFVOL     "
    lbl[11] = 0x08
    vol.push_root(bytes(lbl))
    deleted = bytearray(32)
    deleted[0] = 0xE5
    deleted[11] = 0x20
    vol.push_root(bytes(deleted))

    ref_text = b"Reference FAT32 file.\n"
    vol.add_file(None, "REF     TXT", None, ref_text)
    data = bytes(((i * 37 + 11) & 0xFF) for i in range(3000))
    vol.add_file(None, "DATA    BIN", None, data, fragmented=True)
    uni_text = b"unicode reference\n"
    vol.add_file(None, "DONNEE~1TXT", "donn\u00e9es-\u03c0.txt", uni_text)
    sub_chain = vol.add_dir("SUB        ", None, 1)
    inner_text = b"inner reference\n"
    first, _ = vol.chain_for(inner_text)
    inner_entries = vol.make_entry("INNER   TXT", 0x20, first, len(inner_text), None)
    vol.add_dir_entry(sub_chain, 0, inner_entries[0])
    return {
        "ref_readme.txt": ref_text,
        "ref_data.bin": data,
        "ref_unicode.txt": uni_text,
        "ref_inner.txt": inner_text,
    }


def put_mbr_entry(sec, idx, ptype, start, count):
    off = 446 + idx * 16
    sec[off:off + 16] = b"\x00" * 16
    sec[off + 4] = ptype
    sec[off + 8:off + 12] = le32(start)
    sec[off + 12:off + 16] = le32(count)


def make_mbr(disk, base):
    sec = disk.sec(0)
    put_mbr_entry(sec, 0, 0x0C, base, TOTAL)
    sec[510:512] = b"\x55\xAA"


def guid(seed):
    return bytes((seed + i * 7) & 0xFF for i in range(16))


def make_gpt(disk, base):
    sec = disk.sec(0)
    put_mbr_entry(sec, 0, 0xEE, 1, disk.capacity - 1)
    sec[510:512] = b"\x55\xAA"
    cap = disk.capacity
    h = bytearray(BS)
    h[0:8] = le64(0x5452415020494645)
    h[8:12] = le32(0x00010000)
    h[12:16] = le32(92)
    h[20:24] = le32(0)
    h[24:32] = le64(1)
    h[32:40] = le64(cap - 1)
    h[40:48] = le64(34)
    h[48:56] = le64(cap - 34)
    h[56:72] = guid(0x11)
    h[72:80] = le64(2)
    h[80:84] = le32(4)
    h[84:88] = le32(128)
    ent = bytearray(4 * 128)
    ent[0:16] = guid(0x21)
    ent[16:32] = guid(0x31)
    ent[32:40] = le64(base)
    ent[40:48] = le64(base + TOTAL - 1)
    name = "fatpart"
    for i, ch in enumerate(name.encode("utf-16-le")):
        ent[56 + i] = ch
    h[88:92] = le32(binascii.crc32(ent) & 0xFFFFFFFF)
    h[16:20] = le32(binascii.crc32(bytes(h[:92])) & 0xFFFFFFFF)
    disk.put(1, 0, h)
    disk.put(2, 0, ent)
    disk.put(cap - 2, 0, ent)
    bh = bytearray(h[:92])
    bh[24:32] = le64(cap - 1)
    bh[32:40] = le64(1)
    bh[16:20] = le32(0)
    bh[16:20] = le32(binascii.crc32(bytes(bh)) & 0xFFFFFFFF)
    disk.put(cap - 1, 0, bh)


def main():
    if len(sys.argv) != 2:
        print("usage: fat32_image_gen.py <out_dir>", file=sys.stderr)
        return 2
    out_dir = sys.argv[1]
    os.makedirs(out_dir, exist_ok=True)

    refs = None

    # Superfloppy image.
    d0 = Disk(BS, TOTAL)
    refs = build_volume(d0, 0)
    d0.save(os.path.join(out_dir, "fat32.img"))

    # MBR partitioned image.
    base = 2048
    d1 = Disk(BS, base + TOTAL + 64)
    build_volume(d1, base)
    make_mbr(d1, base)
    d1.save(os.path.join(out_dir, "mbr_fat32.img"))

    # GPT partitioned image.
    d2 = Disk(BS, base + TOTAL + 128)
    build_volume(d2, base)
    make_gpt(d2, base)
    d2.save(os.path.join(out_dir, "gpt_fat32.img"))

    for name, data in refs.items():
        with open(os.path.join(out_dir, name), "wb") as f:
            f.write(data)
    print(f"generated FAT32 reference fixtures in {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
