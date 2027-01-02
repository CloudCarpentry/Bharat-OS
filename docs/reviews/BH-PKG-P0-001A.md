---
title: BH-PKG-P0-001A Secure ZIP Archive Reader, Raw DEFLATE and Package Foundation
status: Implemented (host-verified)
owner: Packaging Working Group
last_updated: 2027-01-02
---

# BH-PKG-P0-001A Review

## 1. Summary

Added a portable, freestanding, caller-workspace ZIP archive reader and hardened
the bounded DEFLATE engine with raw (RFC 1951) decoding, exact input-consumption
reporting, deterministic work budgets and concurrency safety. The work only
reads and validates archives. It does not install applications, verify
signatures, resolve dependencies, load executables or activate OTA updates.
CRC32 is used for corruption detection only; it is not cryptographic
authentication.

## 2. Files

- `core/lib/deflate/deflate.h`, `core/lib/deflate/deflate.c` - rewritten
  reentrant DEFLATE/zlib decoder with raw, zlib and streaming-callback entry
  points.
- `core/lib/zip/zip.h`, `core/lib/zip/zip.c`, `core/lib/zip/CMakeLists.txt` -
  secure ZIP reader over a bounded random-access I/O interface.
- `core/lib/CMakeLists.txt` - `BHARAT_ENABLE_ZIP` option (default ON) to compile
  the reader out of products that do not need archives.
- `quality/tests/zip/gen_fixtures.py` - independent fixture generator using only
  Python `zipfile`, `zlib` and `struct`.
- `quality/tests/zip/test_deflate_raw.c` - 10,000 raw DEFLATE cases, 300 zlib
  cases, exact consumption, budgets, malformed streams.
- `quality/tests/zip/test_zip_reader.c` - all valid fixture archives, extraction
  compared byte-for-byte with reference outputs, lookup, type and comment checks.
- `quality/tests/zip/test_zip_malformed.c` - 39 explicit malformed archives,
  configurable-limit tests, 100,000 deterministic malformed-input iterations.
- `quality/tests/zip/test_zip_parallel.c` - 8-thread parallel decompression and
  independent readers.
- `quality/tests/zip/test_image_png_smoke.c` - PNG encode/decode round trip.
- `quality/tests/zip/bench_zip.c` - host performance and memory measurements.
- `quality/tests/zip/run_host_tests.sh` - reproducible standalone GCC runner.
- `docs/reviews/BH-PKG-P0-001A.md` - this document.

## 3. DEFLATE audit and fixes

The previous engine decoded through a zlib-wrapped entry point only and used
three global mutable Huffman tables (`g_lit_table`, `g_dist_table`,
`g_cl_table`, 512 KiB BSS total).

Fixed defects and hardening:

1. **Workspace ownership**: removed all global mutable tables. All scratch state
   is in caller-owned `bh_deflate_workspace_t` (2,484 bytes). Independent
   callers decode concurrently with no shared state.
2. **Premature malformed errors**: the old flat-table decoder returned
   malformed when fewer than 15 bits were loaded and a valid longer code needed
   more bits. Canonical count/symbol decoding reads one bit at a time and pulls
   input only as needed.
3. **Bit/byte alignment**: alignment now discards only the padding bits of the
   current partial byte (`bitcount & 7`) for stored blocks and for the zlib
   Adler-32 trailer; this is covered by mixed stored/Huffman streams and stored
   blocks after Huffman blocks in the generated corpus.
4. **Exact input consumption**: `bh_deflate_result_t.in_consumed` reports the
   byte count consumed by the stream, ignoring trailing bytes.
5. **Resource limits**: `bh_deflate_limits_t` bounds output bytes, work units
   (symbols plus copied/stored bytes) and sliding window size. Work exhaustion
   returns `BH_IMAGE_ERR_BUDGET_EXCEEDED`; size exhaustion returns
   `BH_IMAGE_ERR_BUFFER_TOO_SMALL`.
6. **New entry points**:
   - `bh_deflate_inflate_raw()` - raw DEFLATE over memory.
   - `bh_deflate_inflate_raw_cb()` - raw DEFLATE over a bounded streaming
     callback (used by the ZIP reader, so compressed data is not buffered).
   - `bh_deflate_inflate_zlib_ex()` - zlib-wrapped with limits/workspace/result.
   - Existing `bh_deflate_inflate_zlib()`, `bh_deflate_inflate_zlib_segments()`
     and `bh_deflate_decompress()` keep their signatures and use a fixed stack
     workspace; PNG decode/encode behavior is preserved.

Block support: stored, fixed Huffman and dynamic Huffman. Zlib preset
dictionaries, invalid trees, bad distances, truncated streams, BTYPE=3 and bad
Adler-32 are rejected explicitly.

## 4. ZIP archive reader

Supported: single-disk standard ZIP, End of Central Directory with comments,
Central Directory entries, Local File Headers, entry offsets/lengths, methods 0
(stored) and 8 (DEFLATE), external/internal attributes, CRC32 verification,
extra-field TLV validation, and data descriptors with or without the optional
signature (flags bit 3).

Explicitly rejected: ZIP64 sentinels and ZIP64 extra field (`0x0001`), encrypted
entries (flags bits 0/6, strong-encryption/AES extras), masked headers, multi-disk
archives, unsupported compression methods, symlinks and special file types,
embedded NUL/control bytes, invalid UTF-8 or non-ASCII names without the UTF-8
flag, unsafe paths (`..`, `.`, absolute, drive letters, UNC, backslashes, colon),
duplicate normalized names, directory entries with data, contradictory
local/central metadata, malformed extra fields, CRC mismatches, truncated data,
overlapping local records and offsets outside the archive or central directory.

### Reader interface

```c
bh_zip_io_t io;                 /* read_at(ctx, offset, dst, len) + size */
bh_zip_io_memory_init(&io, &mem_ctx, data, size); /* memory adapter helper */
bh_zip_init(&zip, io, &limits, entries, entry_cap, name_buf, name_buf_cap);
bh_zip_validate(&zip);          /* EOCD, CD, local headers, overlap, names */
bh_zip_entry_count(&zip);
bh_zip_entry_at(&zip, index);
bh_zip_find(&zip, name, name_len);
bh_zip_entry_name(&zip, entry, &len);
bh_zip_entry_type(entry);       /* FILE or DIRECTORY */
bh_zip_read_entry(&zip, entry, dst, dst_cap, &deflate_ws, &out_size);
bh_zip_read_entry_by_name(...);
bh_zip_read_comment(&zip, dst, dst_cap, &len);
bh_zip_close(&zip);
```

The reader performs no heap allocation and never writes to a filesystem. Entry
metadata and names live in caller-owned arrays (`bh_zip_entry_t` is 80 bytes,
`bh_zip_t` is 160 bytes). Compressed bytes are streamed from the bounded I/O
source straight into the DEFLATE decoder; only one caller-owned uncompressed
entry buffer is required at a time.

### Default limits (`bh_zip_limits_t`, all configurable)

- Archive size: 128 MiB.
- Entries: 4,096 (also bounded by caller entry capacity).
- Entry uncompressed size: 16 MiB.
- Total uncompressed size: 64 MiB.
- DEFLATE work budget: 64 M work units.
- Filename length: 1,024 bytes; path depth: 32.
- Comment and extra-field length: 65,535 bytes each.

These defaults keep the maximum supported single entry at 16 MiB. Products can
lower them at compile time with the `BH_ZIP_DEFAULT_*` macros or at runtime
through `bh_zip_limits_t`.

## 5. Security and profile properties

- All arithmetic on offsets and sizes uses checked 64-bit addition; no pointer
  width assumptions.
- Path checks run on the stored name bytes before any consumer sees the name.
- No floating point, no heap allocation, no third-party runtime dependency.
- UTF-8 validation reuses `core/lib/text/bh_utf8.c`; CRC32 reuses
  `bharat_msg_crc32_generic()` from `core/lib/msg/crc_generic.c`.
- `BH_ZIP_ENABLE=0` compiles the reader out (returns unsupported); the CMake
  option `BHARAT_ENABLE_ZIP` excludes the target.
- Portable C11: builds for x86_64, ARM64, RISC-V64, ARM32, RISC-V32, MMU-Lite
  and MPU profiles without architecture-specific code. Cross-target builds were
  not run here because cross-compilers, CMake and QEMU are unavailable in this
  environment (see section 7).

## 6. Verification evidence

Reproduce from the repository root:

```bash
bash quality/tests/zip/run_host_tests.sh
```

Observed results (host x86_64, GCC 13.3.0, Python 3.12.3):

| Check | Command | Status |
|---|---|---|
| Fixture generation (Python zipfile/zlib) | `python3 quality/tests/zip/gen_fixtures.py <dir>` | PASS |
| Raw DEFLATE corpus (10,000 valid cases) | `test_deflate_raw` | PASS (stored=3459, fixed=5964, dynamic=577) |
| Zlib corpus (300 cases, Adler-32, consumption) | `test_deflate_raw` | PASS |
| Valid ZIP fixtures (51 archives, byte-for-byte) | `test_zip_reader` | PASS |
| Malformed ZIP fixtures (39 cases) | `test_zip_malformed` | PASS |
| Configurable limits and work budget | `test_zip_malformed` | PASS |
| Deterministic malformed iterations | `test_zip_malformed` (60,000 ZIP + 40,000 DEFLATE) | PASS (100,000) |
| Parallel decompression (8 threads) | `test_zip_parallel` | PASS |
| ASan + UBSan | `-fsanitize=address,undefined` builds of deflate/reader/malformed tests | PASS |
| ThreadSanitizer | `-fsanitize=thread` build of `test_zip_parallel` | PASS |
| Existing image tests (BMP, PPM, QOI) | `test_image_basic`, `test_image_transforms`, `test_image_malformed` | PASS |
| PNG encode/decode round trip | `test_image_png_smoke` | PASS |
| ZIP disabled build (`-DBH_ZIP_ENABLE=0`) | compile `zip.c` | PASS |
| CMake build / five-target QEMU matrix | `python3 tools/run_qemu_matrix.py ...` | BLOCKED (CMake, cross-compilers and QEMU not installed) |
| `tools/agents/verify.py` | `python3 tools/agents/verify.py --changed-files ...` | NOT_RUN (not run in this pass) |

Fixture categories include: empty archive, stored and deflated entries, empty
files, multiple files and directories, UTF-8 filenames, archive comments,
stored and deflated data descriptors (with and without signature), random-access
lookup, random valid archives, an APK-like archive with dummy manifest,
resources, DEX and native-library entries (no APK installation or DEX execution
is claimed), CRC mismatch, bad local/central headers, truncated archives,
malformed DEFLATE streams, malicious offsets, duplicate names, traversal paths,
oversized entries, budget exhaustion, encryption, ZIP64 and multi-disk markers.

## 7. Measurements (host x86_64, GCC -O2)

Host measurements only; no target-architecture measurements were taken.

| Metric | Value |
|---|---|
| ZIP init + validate (APK-like, 9 entries) | 1.32 us per archive (~758k archives/s) |
| Central Directory enumeration | ~363 million entries/s |
| Entry lookup (`bh_zip_find`) | 0.011 us |
| Stored entry read | 0.321 us per 128-byte entry (~383 MB/s) |
| DEFLATE entry read through ZIP | 12.48 us per 2,053-byte entry (~157 MB/s) |
| Raw DEFLATE corpus throughput | ~57.5 MB/s output |
| `sizeof(bh_zip_t)` | 160 bytes |
| `sizeof(bh_zip_entry_t)` | 80 bytes |
| `sizeof(bh_deflate_workspace_t)` | 2,484 bytes per concurrent decoder |
| Compiled text size (`deflate.o`) | 7,131 bytes |
| Compiled text size (`zip.o`) | 8,268 bytes |
| Compiled text size (`bh_utf8.o`) | 888 bytes |
| Compiled text size (`crc_generic.o`) | 1,171 bytes |
| Data / BSS size of all four objects | 0 / 0 bytes |

Parallel workspace overhead: one `bh_deflate_workspace_t` (2,484 bytes) per
concurrent decoder. Eight-thread parallel test used 19,872 bytes of decoder
workspaces and produced identical output to the reference fixtures.

## 8. Limitations

- ZIP64 is detected and explicitly rejected, not decoded.
- A single uncompressed entry must fit in one caller buffer; default maximum
  entry size is 16 MiB. Streaming output to consumers is not implemented.
- Data descriptors are parsed and cross-checked; local header metadata is
  validated against the central directory. Archives with a prefix (for example
  self-extracting stubs) are accepted only if offsets remain consistent with
  the single disk layout.
- Duplicate-name and overlap detection use bounded O(n^2) comparisons over the
  entry array (n <= `max_entries`, default 4,096).
- Filename comparison is byte-exact on the validated UTF-8 or ASCII bytes; no
  Unicode normalization is performed, so distinct normalization forms are
  treated as distinct names.
- CRC32 detects corruption only. There is no signature verification, trust
  policy, installation, dependency resolution, executable loading or OTA
  activation.
- Cross-compiler builds, CMake-based builds and the five-target QEMU matrix were
  NOT_RUN/BLOCKED in this environment. The code is freestanding C11 with no
  architecture-specific parts, no heap use and zero static data/BSS in the new
  objects, but those target builds remain unverified.

## 9. Scope compliance

No changes were made to the kernel scheduler, CPU reservations, IPC/capability
ABI, ADR-056, HMEM/DMA, Android Binder, FAT32, USB drivers, desktop compositor
or audio processing. No application installation, signature verification,
dependency resolution, executable loading, automatic extraction, OTA activation
or cryptographic trust policy was implemented.
