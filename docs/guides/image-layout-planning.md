---
title: Dry-Run RAW and SD-Card Image Layout Planning (BH-DEL-003A)
status: Draft
owner: Build & Delivery Working Group
last_updated: 2026-12-30
tags:
  - docs
  - guides
  - delivery
  - image
  - nirmaan
see_also:
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
  - ../../BUILD.md
---

# Dry-Run RAW and SD-Card Image Layout Planning (BH-DEL-003A)

`tools/image/layout.py` plans where built artifacts go in a RAW or SD-card
image and checks the plan. It is **read-only and dry-run only**. It does not
create an image file, write a disk, create partitions, format storage or flash
hardware.

![Dry-run image layout planner flow](../assets/delivery/image-layout-planning.svg)

> **Qualification statement:** A planner result of `PASS` means only that the
> declared layout is internally consistent and the supplied artifacts fit it.
> It is not evidence of a real hardware boot, a written image or image
> qualification. Synthetic fixtures are clearly labelled and are not release
> evidence.

## What the planner reuses

- Board definitions and schema: `platform/boards/*/board.yaml` and
  `tools/schemas/board.schema.yaml`.
- Board lookup: `tools/board/catalogue.py` (the unified board catalogue).
- Artifact records and hashes: `product-manifest.json` emitted by the existing
  product builder (`BH-DEL-002`).
- The planner does **not** define a second configuration format for board
  offsets. Offsets, region sizes, alignment and storage bounds live only in
  the board manifest under the optional `image_layouts` block.

## Board declaration

A board manifest can declare `raw` and/or `sd_card` layouts. A board without a
declaration has no planner-invented boot offsets. A plan request for such a
board returns `BLOCKED`.

```yaml
image_layouts:
  raw:
    memory_region: flash      # storage bound from board memory region
    alignment: 512            # image-size rounding alignment (optional, default 1)
    regions:
      - name: boot
        artifact: kernel_bin  # logical artifact name
        offset: 0x00000000    # byte offset from the storage bound base
        size: 2M              # maximum region capacity
        alignment: 4096       # region start alignment (optional)
  sd_card:
    size: 64M                 # explicit storage bound for SD-card plans
    alignment: 512
    regions:
      - name: boot
        artifact: kernel_bin
        offset: 0x00100000
        size: 16M
        alignment: 4096
```

Rules enforced by the schema and planner:

- A layout names exactly one storage bound: `memory_region` or `size`.
  `memory_region` must exist in the board `memory` map.
- Every region needs `name`, `artifact`, `offset` and `size`.
- Offsets are relative to the storage bound base (the memory region origin for
  `memory_region`, or byte `0` for an explicit `size`).
- The schema rejects unknown keys. The planner rejects invalid alignment,
  overlapping regions, missing artifacts, stale hashes or sizes, arithmetic
  overflow and layouts outside the storage bound.

No board in the repository currently declares real production offsets.
`stm32f407_discovery` and `hifive1_rev_b` therefore return `BLOCKED` for both
layout types. The synthetic fixture in
`quality/tests/fixtures/image_layout/` shows the accepted structure.

## Commands

Run from the repository root. The same commands work on Linux, WSL, Windows and
macOS with Python 3 and the existing project dependencies (`pyyaml`,
`jsonschema`).

```bash
# Use a board from the unified board catalogue and an existing product manifest
./nirmaan image plan \
  --board stm32f407_discovery \
  --layout raw \
  --product-manifest build/arm64-edge/manifests/product-manifest.json \
  --format json \
  --output build/image-plan.json
```

```powershell
# Windows PowerShell
.\nirmaan.ps1 image plan --board stm32f407_discovery --layout raw `
  --product-manifest build\arm64-edge\manifests\product-manifest.json --format text
```

The module entry point is equivalent:

```bash
python3 -m tools.image.layout plan \
  --board stm32f407_discovery \
  --layout sd_card \
  --artifact kernel_bin=build/arm32-iot-debug/kernel/kernel.bin \
  --artifact init_module=build/arm32-iot-debug/packaged/init_module.bin \
  --artifact-sha256 kernel_bin=<expected-sha256> \
  --format json
```

Synthetic fixture example (not real hardware evidence):

```bash
python3 -m tools.image.layout plan \
  --board-manifest quality/tests/fixtures/image_layout/synthetic_board.yaml \
  --layout raw \
  --artifacts-file quality/tests/fixtures/image_layout/synthetic_artifacts.json \
  --format text
```

### Inputs

| Option | Meaning |
|---|---|
| `--board ID` | Board id or alias from the unified board catalogue. |
| `--board-manifest PATH` | Explicit board manifest YAML path. |
| `--layout raw\|sd_card` | Required layout type. |
| `--product-manifest PATH` | Reuse artifact `kind`, `path`, `size_bytes` and `sha256` from an existing `product-manifest.json`. |
| `--artifacts-file PATH` | JSON descriptor with `schema_version: 1` and an `artifacts` list of `{name, path, sha256?, size_bytes?}`. |
| `--artifact NAME=PATH` | Supply one artifact directly. Repeatable. |
| `--artifact-sha256 NAME=HASH` | Require the supplied artifact to match an expected SHA-256. Repeatable. |
| `--format text\|json` | Output format. Default is `text`. |
| `--output PATH` | Also write the deterministic JSON plan to a file. |

Relative paths are resolved from the repository root.

For a product manifest, layout region `artifact` names match the recorded
`kind` (for example `kernel_elf`, `init_module` or `run_boot_artifact`). If a
kind appears more than once, the planner rejects the ambiguous reference and
asks for an explicit artifact descriptor instead.

## Validation and exit codes

The planner reports `PASS`, `FAIL` or `BLOCKED`. Every validation problem is
listed in `violations`.

| Check | Rejection |
|---|---|
| Board declaration missing | `BLOCKED`; boot offsets are not invented. |
| Region overlap | Two or more declared regions share bytes. |
| Missing artifact | A region names an artifact that was not supplied, or the file does not exist. |
| Stale hash or size | The supplied manifest hash/size differs from the file bytes. |
| Invalid alignment | Alignment is not a positive power of two, or the region offset is not aligned. |
| Arithmetic overflow | Offset + size or required image size exceeds 64 bits. |
| Storage bound | A region end or the required image size exceeds the declared bound. |
| Capacity | An artifact is larger than its declared region size. |
| Ambiguous artifact | More than one supplied artifact matches a region name. |
| Product mismatch | The product manifest board differs from the requested board. |

| Exit code | Meaning |
|---|---|
| `0` | Plan is `PASS`. |
| `1` | Plan is `FAIL` or `BLOCKED`. |
| `2` | Fatal input, schema, JSON or board lookup error. |

## Output

The JSON plan is deterministic: sorted keys, stable placement order, no
timestamps, and a `plan_sha256` over the canonical plan content. Each placement
contains the artifact name, byte offset, length, alignment and SHA-256. The
plan also contains the required image size and storage bound.

Key fields:

| Field | Meaning |
|---|---|
| `status` | `PASS`, `FAIL` or `BLOCKED`. |
| `qualification` | Always `DRY_RUN_ONLY`. |
| `image_generated` | Always `false`. |
| `flashing` | Always `NOT_PERFORMED`. |
| `hardware_boot` | Always `NOT_TESTED`. |
| `storage` | Storage bound kind, base address, size and source. |
| `required_image_size_bytes` | Last placed byte, rounded up to layout alignment. |
| `placements` | Region/artifact placements with offsets, length, alignment, SHA-256 and end. |
| `plan_sha256` | SHA-256 of the canonical plan without this field. |
| `violations` | Rejection reasons, if any. |

The text report shows the same artifact names, offsets, lengths, alignment,
hashes and required image size in a readable table.

## Limitations

- Dry-run planning only: there is no image writer yet, so no RAW or SD-card
  file is produced. Partition tables and filesystems are not planned.
- No board in the tree has real production `image_layouts` declarations yet.
  Real hardware plans are therefore `BLOCKED` until each board owner declares
  and reviews its offsets, sizes, alignment and storage bounds.
- The planner does not validate that an artifact is the correct architecture
  or build; existing product-manifest verification handles that step.
- Synthetic tests and fixtures do not prove a hardware boot or image
  qualification.
- The planner never reads or writes raw disks and has no flashing backend.

## Future integration

1. **Image generation (`BH-DEL-003B`):** an image writer can consume the JSON
   plan and write artifact bytes into a file using the same declared offsets
   and bounds. The planner itself stays read-only.
2. **Flashing dry-run and backends (`BH-DEL-005`, `BH-DEL-006`):** OpenOCD,
   DFU, fastboot and SD imaging backends can consume the planned image and
   verify the `plan_sha256` and artifact hashes before any write.
3. **Release manifests (`BH-DEL-002`, `BH-DEL-010`):** the plan can be recorded
   beside the product manifest and signed as release evidence.
4. **Board catalogue:** as real board layouts are reviewed, the catalogue can
   expose which layout types a board declares.

## Tests

```bash
python3 -m pytest -q quality/tests/tools/test_image_layout.py
```

The synthetic fixtures under `quality/tests/fixtures/image_layout/` are labelled
as synthetic. Tests do not write images or touch hardware.
