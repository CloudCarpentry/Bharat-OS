# BH-QA-016C — Compact RTOS Boot-Image Regression Gate

## Root cause and existing checks

The compact target uses QEMU's RISC-V `-initrd` path for the complete
`packaged/init_module.bin`. The target documents the loader placement at
`0x801E0000`, immediately before the device tree at `0x80200000`; this leaves a
131,072-byte (128 KiB) region. Its nightly smoke test already checks the RT
boot contract, but PR Fast did not build or boot this target.

The repository's `validate_boot_memory_layout()` checks overlaps when callers
supply a complete physical layout, but the canonical packaging and QEMU launch
path did not connect that check to the complete packaged init-module artifact.
ELF section totals are not the right input: the QEMU initrd is a single
container containing the root program and boot services.

## Validation mechanism

The compact target declares its init-module region in `boot.init_module_region`:
origin `0x801E0000`, length `0x20000`, alignment `0x1000`, next region
`device-tree`. The package step measures the actual `init_module.bin`, hashes
it, rounds the occupied size up to the declared alignment, rejects overflow,
and records the evidence in `run-manifest.json`. The runner repeats the
validation immediately before starting QEMU against the recorded size and
SHA-256, so a deleted or replaced image cannot use stale package evidence.

The diagnostic names the target and artifact and reports actual size, aligned
size, available region, headroom/overflow, and the next-region boundary.
Boundary equality is accepted. Missing layout/artifact evidence is BLOCKED;
stale or oversized artifacts fail closed. No general 128 KiB limit is imposed
on other targets.

![Schematic of the compact 3.75 MiB RISC-V MPU memory layout](BH-QA-016C-COMPACT-BOOT-LAYOUT.svg)

The SVG is schematic rather than to scale; addresses and byte counts are
annotated. The before/after image-size values below are supplied task context,
not measurements produced by this change.

## Regression coverage

Synthetic test cases cover:

- A 126,884-byte image occupies 126,976 bytes after 4 KiB alignment and leaves 4,096 bytes.
- An image exactly equal to the slot is accepted.
- A 128 KiB + 1 byte image is rejected and reports the 4 KiB aligned overflow
  and DTB boundary.
- Alignment padding alone can overflow a smaller, non-aligned declared region.
- The reported 132,192-byte regression image is rejected (135,168 aligned,
  4,096 bytes over the slot).
- Missing layout, missing artifact, and stale size/hash fail closed.
- The run-manifest's package-time hash is checked before QEMU is invoked.

These are synthetic checks; they do not represent actual kernel measurement.

## CI and actual verification

The target already appears in `quality/ci/nightly-qualification-targets.yaml`.
It is also added to `quality/ci/pr-fast-targets.yaml`, using the existing
PR-fast QEMU target matrix and its existing 10-minute target timeout. The
normal target smoke command uses the existing boot contract alias, including
`RT_SUPERVISOR: ENTERED`, `RT_PROGRAMS: RUNNING`, and the memory-limit marker;
no separate marker set or weaker success criterion was added.

- Toolchain: Clang 18.1.3; QEMU: 8.2.2 (Debian 1:8.2.2+ds-0ubuntu1.20).
- `python3 -m pytest -q quality/tests/tools/test_boot_image_layout.py quality/tests/tools/test_packager.py quality/tests/tools/test_runner_qemu.py tools/build/tests` — **PASS**, 145 passed, 1 skipped.
- `python3 tools/build.py all --target-yaml delivery/targets/qemu/riscv32_rtos_mpu_small_headless.yaml --smoke` — **PASS**. The authentic packaged `init_module.bin` was 125,692 bytes; 4 KiB aligned occupancy was 126,976 bytes, leaving 4,096 bytes in the 131,072-byte slot.
- The package stage printed `Boot image validation PASS`; the runner checked the manifest hash before QEMU. QEMU emitted `RT_SUPERVISOR: ENTERED`, `RT_PROGRAMS: RUNNING`, and all 21 required boot markers; the existing runner reported `PASS`.
- `python3 tools/run_qemu_matrix.py --headless --smoke --all-arch` — **PASS**, all five canonical architecture targets booted and passed their contracts.
- `python3 tools/agents/verify.py --changed-files ...` — **PASS** for applicable repository checks; ABI validation skipped because no ABI files changed.
- SVG parsed as valid XML; edited target/CI/schema YAML files parsed successfully.
- Regression sizes in the required negative cases are synthetic fixtures. The 125,692-byte result is the actual Clang 18 build here; the task-provided 128,440 / 132,192 / 126,884-byte history is context, not a local before/after comparison.

## Limitations

- The region is explicit target evidence because QEMU's initrd placement is a
  board/target boot-layout choice, not derivable from ELF section accounting.
- The validator checks the complete packaged module and its aligned slot
  occupancy. It does not estimate runtime RAM allocations or prove other
  target memory reservations.
- A real before/after regression comparison is not available from this
  checkout; only synthetic negative tests and the current target build/boot can
  qualify the integration.

## Follow-up: all targets with less than 4 MiB

QEMU puts the boot programs in the middle of a small RAM. On
`riscv32_rtos_mpu_2p5m_headless` the memory of running programs begins right
behind their 128 KiB, and on `riscv32_rtos_mpu_3m_headless` behind 256 KiB.
Both targets now declare that slot, so an image that is too large stops the
build instead of being overwritten later.

- `quality/tests/tools/test_boot_image_layout.py` reads the target files: each
  RISC-V 32 target with less than 4 MiB has to declare a slot that starts in the
  middle of the RAM, stays inside it, does not reach into the memory of running
  programs, and has to be in the nightly list.
- PR Fast starts the 2.5 MiB target as well, and writes the size of the boot
  image and the room that is left into its summary.
