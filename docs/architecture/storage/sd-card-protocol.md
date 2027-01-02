---
title: Portable SD Card Protocol, Initialization and Block Access Engine
status: Implemented (host-verified, read/write subset)
owner: Storage Working Group
last_updated: 2027-01-02
tags:
  - docs
  - architecture
  - storage
  - sd
see_also:
  - README.md
  - partition-and-volume.md
  - fat32-read-only-engine.md
---

# Portable SD card protocol foundation

This document describes the `BH-STORAGE-P0-007A` SD card protocol foundation.
It is controller-independent and contains no board register access, GPIO
control, SDHCI MMIO programming, DMA, interrupts, kernel modifications,
filesystem changes or production service binding.

## Components

| Component | Header | Source | Responsibility |
|---|---|---|---|
| Protocol engine | `core/stacks/include/bharat/stacks/storage/sd_protocol.h` | `core/stacks/storage/sd/sd_protocol.c` | Command framing, CRC7/CRC16, SPI and native response parsing, OCR/CID/CSD/SCR parsing, bounded initialization, checked block reads. |
| Block adapter | `core/stacks/include/bharat/stacks/storage/sd_block.h` | `core/stacks/storage/sd/sd_block.c` | Read-only `bh_block_device_t` view with capacity reporting, overflow-safe translation, removal and generation handling. |
| Virtual card | `core/stacks/include/bharat/stacks/storage/sd_virtual.h` | `core/stacks/storage/sd/sd_virtual.c` | Deterministic SDSC/SDHC/SDXC simulation, sparse sector storage and fault injection. |

Build-time exclusion is provided by `BH_STORAGE_ENABLE_SD` (CMake option
`BH_STORAGE_ENABLE_SD`). When disabled, the library sources compile to stubs
returning `BH_SD_ERR_DISABLED` and the CMake target omits the implementation
sources.

No heap allocation and no floating point are used in the implementation. Buffers
and limits are compile-time configurable (`BH_SD_MAX_RETRIES`,
`BH_SD_MAX_ACMD41_POLLS`, `BH_SD_MAX_INIT_COMMANDS`,
`BH_SD_VCARD_SPARSE_PAGES`). All arithmetic that can overflow is checked.

## Transport boundary

The protocol owns command framing and response decoding. A transport implements
three callbacks only:

- `command(ctx, frame[6], index, rtype, response, cap, len)`: sends a 6-byte
  command frame and returns raw response bytes.
- `read_data(ctx, data, len, token_ok, crc16)`: reads one data block after a
  successful read command or ACMD51.
- `card_present(ctx)`: reports card presence.

Waiting never uses a spin counter. The caller injects a monotonic clock
(`bh_sd_clock_t`) and every timeout or deadline check uses it. Retry loops are
bounded by `max_retries`, `max_acmd41_polls`, `max_init_commands` and the
injected time deadline.

The mandatory simulated transport mode is SPI. Native SD-mode command and
response semantics are kept separate in dedicated parsers
(`bh_sd_parse_native_response`, `bh_sd_parse_native_r1`) and the native
initialization states (`CMD2`, `CMD3`, `CMD7`). Native hardware controller
integration and a native simulated transport remain future work.

## Command subset

Implemented commands: `CMD0`, `CMD8`, `CMD55` + `ACMD41`, `CMD58` (SPI),
`CMD2`, `CMD3`, `CMD7` (native initialization path), `CMD9`, `CMD10`, `CMD16`,
`CMD17`, `CMD18` (optional, with single-block fallback), `CMD12`, `CMD13` and
`CMD55` + `ACMD51` for optional SCR retrieval.

`CMD16(512)` is sent for standard-capacity cards during initialization.
Block-addressed cards skip `CMD16` because their block length is fixed at 512
bytes. Multiple-block reads use `CMD18` only when enabled and supported; the
card is stopped with `CMD12` after the requested blocks or after an error.

## Initialization state machine

States: `RESET -> IF_COND -> ACMD41 -> READ_OCR (SPI) | NATIVE_CID -> ... ->
READ_CSD -> READ_CID -> SET_BLOCKLEN -> CHECK_STATUS -> READY`.

- `CMD0` places the card in idle state.
- `CMD8` probes voltage and check pattern. An illegal-command response selects
  the SD v1 path without CMD8; a mismatched check pattern is rejected.
- `ACMD41` is polled through `CMD55` + `ACMD41` with HCS when CMD8 succeeded.
  Each retry sends a fresh `CMD55` prefix. Busy responses are bounded by poll
  count and the injected deadline.
- OCR voltage windows are intersected with the host window. A mismatch is
  rejected with `BH_SD_ERR_VOLTAGE`.
- `CMD58` reads OCR in SPI mode and confirms power-up and voltage.
- Native mode performs `CMD2`, `CMD3` (RCA allocation) and `CMD7` selection.
- `CMD9` and `CMD10` fetch and parse CSD and CID.
- `CMD16` sets a 512-byte block length on SDSC cards.
- `CMD13` checks card status before READY.

Card removal is reported by the transport or detected by `card_present`. The
card enters a detached failed state and all later operations fail closed with
`BH_SD_ERR_DETACHED`.

## Card metadata

Checked parsers decode OCR, CID, CSD and SCR. Parsing rejects bad CRC7 fields,
reserved structure values, invalid manufacturing months, invalid SCR structure,
out-of-range read block lengths, invalid SDSC capacities and overflow.

CSD structure 0 is a byte-addressed SDSC card. Capacity is computed as
`(C_SIZE + 1) * 2^(C_SIZE_MULT + 2) * 2^READ_BL_LEN` with checked arithmetic;
logical block size comes from `READ_BL_LEN`. CSD structure 1 and 2 are
block-addressed SDHC/SDXC cards with capacity
`(C_SIZE + 1) * 512 KiB` and fixed 512-byte blocks. `CMD58`/ACMD41 CCS selects
block addressing; capacity above 32 GiB or CSD structure 2 selects SDXC.

The CSD parser exposes command classes (read, write, erase, application
command), read/write partial support, write-protect flags and transfer block
lengths. OCR exposes power-up state, CCS, 1.8 V acceptance and the voltage
window. SCR exposes SD specification version, bus widths and spec3.

## Block adapter

`bh_sd_block_t` embeds a `bh_block_device_t` and exposes a read-only device:

- Capacity and block size are taken from the initialized card and range checked.
- Single-block reads use `CMD17`; bounded multi-block reads use `CMD18` in
  configurable chunks.
- Writes return `BH_PARTITION_ERR_READ_ONLY`; flush is acknowledged unless the
  card is detached.
- LBA range checks use subtraction to avoid overflow. Byte addressing for SDSC
  checks that `lba * block_size` fits the 32-bit command argument; block
  addressing checks that the LBA fits the 32-bit block address.
- SD errors map to partition status codes. Removal updates `removed` and the
  generation counter. Reinsertion after re-initialization refreshes metadata and
  increments generation again.

## Virtual card

`bh_sd_vcard_t` simulates SDSC, SDHC and SDXC cards with deterministic CSD, CID
and SCR generation. Sector storage is sparse: only written sectors occupy one of
`BH_SD_VCARD_SPARSE_PAGES` fixed page slots, so multi-gigabyte capacities need no
large allocation and no heap.

Fault injection is deterministic and keyed by command or data-block sequence
number:

- initialization poll delay and minimum initialization time delay;
- command response CRC failure at one command or persistently from a command;
- data block CRC16 failure at one block or persistently from a block;
- malformed/unexpected command response and illegal-command injection;
- no response at one command or persistently (timeout/retry exhaustion);
- data error token at one block or persistently (read error);
- removal during a data block transfer and removal after N commands;
- optional unsupported voltage window and CMD8/CMD16/CMD18 capability removal.

## Verification evidence

Host environment: GCC 13.3.0, Python 3.12, Linux x86_64. CMake 4.5.2 was
installed under `/tmp/tools`; the host tests were compiled directly with GCC
because the full project toolchain is not required for this isolated storage
module. Clang/QEMU/cross-compilers were not installed and were not needed for
the host-only verification. No five-target QEMU matrix run was performed.

| Check | Command / method | Result |
|---|---|---|
| SD host suite (ASan + UBSan) | `gcc -std=c11 -g -Wall -Wextra -fsanitize=address,undefined ... test_sd_protocol.c sd_protocol.c sd_block.c sd_virtual.c fat32.c volume.c partition.c` then `test_sd_asan /tmp/sdfx` | PASS, 394,749 checks, 0 failures, no sanitizer reports |
| SD host suite (optimized) | same sources with `-O2` | PASS, 394,749 checks, 0 failures |
| Malformed fuzz | 50,000 mutated CSD/CID/SCR cases + 50,000 malformed responses (100,000 total) inside `test_sd_protocol` | PASS; 257 valid CSD mutations accepted with invariants, 49,743 rejected; 18,999 responses accepted, 31,001 rejected |
| Randomized operations | 20,000 deterministic init/read/detach sequences inside `test_sd_protocol` | PASS; init ok 17,120, init rejected 2,880, reads ok 19,500, read errors 39,562, detached operations 7,530 |
| Independent fixtures | `python3 quality/tests/host/sd_fixture_gen.py <dir>`; 7 CSD, 1 CID, 5 OCR, 1 SCR and 5 negative fixtures | PASS |
| FAT32 over SD (unchanged FAT32) | Existing `fat32_image_gen.py` image loaded into sparse virtual SD card, mounted through `bh_sd_block_device()` -> `bh_volume_t` -> `bh_fat32_t` | PASS; 4 reference files read byte-for-byte; 16 sparse sectors, 26 backend reads |
| Existing partition/volume regression | `test_storage_partition` with ASan + UBSan | PASS |
| Existing FAT32 regression | `test_fat32 <fixture dir>` with ASan + UBSan | PASS (13 sections) |
| Build-time exclusion | compile `sd_protocol.c`, `sd_block.c`, `sd_virtual.c` with `-DBH_STORAGE_ENABLE_SD=0` | PASS (stub build) |

## Measured resource use and overhead

Measured with the optimized host build (`-O2`, GCC 13.3):

| Metric | Value |
|---|---|
| `sizeof(bh_sd_card_t)` | 304 bytes |
| `sizeof(bh_sd_block_t)` | 136 bytes |
| `sizeof(bh_sd_vcard_t)` | 34,120 bytes (64 sparse pages = 33,792 bytes + state) |
| Sparse storage per written sector | 528 bytes (LBA tag + 512-byte data) |
| Clean SPI SDSC initialization | 9 commands, 1 ACMD41 poll, about 5 us on host |
| Initialization with 16 busy polls | 17 polls, 41 commands |
| Command encode + CRC7 + R1 parse | about 77.6 ns per operation (100,000 ops in 7.76 ms) |
| Single-block read via protocol | about 6.21 us per block (~161,000 blocks/s) |
| Single-block read via block adapter | about 6.23 us per block; adapter overhead about 0.02 us per block |
| Sparse FAT32 image loading | 16 occupied sectors out of 66,597 |

These host timings include the virtual transport and are not a measurement of
physical SD bus throughput.

## Scope and follow-up work

Implemented and tested on host: SD protocol command/response engine, bounded
initialization, metadata parsing, read-only block adapter, virtual SDSC/SDHC/
SDXC card, deterministic fault injection, sanitizer runs and FAT32 read
integration without FAT32 changes.

Future work (not implemented or not validated here):

- eMMC-specific initialization and commands.
- Persistent writes, erase, trim and card lock operations.
- SPI MMIO, SDHCI/native controller drivers, DMA, interrupts and board GPIO.
- A native-mode virtual transport (native parsing and init path are tested with
  a scripted host transport; the mandatory complete virtual transport is SPI).
- Physical SD card validation.
- Cross-compiled target builds and QEMU boot matrix validation.
