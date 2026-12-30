---
title: BH-DEL-003A Dry-Run RAW and SD-Card Image Layout Planner Review
status: Implemented
owner: Build & Delivery Working Group
last_updated: 2026-12-30
tags:
  - docs
  - reviews
  - delivery
  - image
see_also:
  - ../guides/image-layout-planning.md
  - ../roadmap/PRODUCT-DELIVERY-ROADMAP.md
---

# BH-DEL-003A — Dry-Run RAW and SD-Card Image Layout Planner

Issue: https://github.com/CloudCarpentry/Bharat-OS/issues/1353

## Scope

- Added a read-only dry-run planner for `raw` and `sd_card` image layouts in
  `tools/image/layout.py`, with the `nirmaan image plan` wrapper in
  `tools/nirmaan/commands/image.py`.
- Extended the canonical board manifest schema and parser with an optional
  `image_layouts` declaration for board-owned offsets, region sizes, alignment
  and storage bounds.
- Added clearly labelled synthetic fixtures under
  `quality/tests/fixtures/image_layout/` and 25 automated tests in
  `quality/tests/tools/test_image_layout.py`.
- Added the guide `docs/guides/image-layout-planning.md` and SVG diagram
  `docs/assets/delivery/image-layout-planning.svg`.
- Updated `docs/roadmap/PRODUCT-DELIVERY-ROADMAP.md` and `ROADMAP.md`.

No kernel, allocator, scheduler, linker, bootloader, driver, personality,
build system, target resolver, product builder or pack resolver file was
changed. No image file is written and no disk, partition, format or flash
operation exists in this change.

## Behaviour

- Reuses the unified board catalogue, board manifest schema and existing
  `product-manifest.json` artifact records.
- Plans artifacts only at board-declared offsets with declared alignment and
  storage bounds. Boards without a declaration return `BLOCKED`; boot offsets
  are never invented.
- Rejects overlapping regions, missing artifacts, stale hashes or sizes,
  invalid alignment, arithmetic overflow, artifact capacity overflow and
  layouts exceeding the storage bound.
- Produces deterministic JSON (no timestamps, stable ordering, `plan_sha256`)
  and a human-readable dry-run report with artifact names, offsets, lengths,
  alignment, SHA-256 and required image size.
- Reports `qualification: DRY_RUN_ONLY`, `image_generated: false`,
  `flashing: NOT_PERFORMED`, `hardware_boot: NOT_TESTED`.

## Verification results

Run in a Python virtual environment with `pyyaml`, `jsonschema`, `pytest` and
`jinja2` installed.

| Check | Command | Result |
|---|---|---|
| Syntax compile | `python -m py_compile tools/board/manifest.py tools/image/layout.py tools/nirmaan/commands/image.py tools/nirmaan/cli.py quality/tests/tools/test_image_layout.py` | PASS |
| Planner tests | `python -m pytest -q quality/tests/tools/test_image_layout.py` | PASS (25 passed) |
| Board, planner and Nirmaan tests | `python -m pytest -q quality/tests/board quality/tests/tools/test_image_layout.py tools/nirmaan/tests` | PASS (50 passed) |
| Product builder regression | `python -m pytest -q quality/tests/product/test_product_builder.py` | PASS (9 passed) |
| Board manifests | `python tools/board/validate.py --all` | PASS |
| SVG XML parse | `python -c "import xml.etree.ElementTree as ET; ET.parse('docs/assets/delivery/image-layout-planning.svg')"` | PASS |
| Added doc front matter | `python tools/docs/check_front_matter.py` (filtered to `image-layout`) | PASS (no errors for added doc; repository-wide pre-existing violations remain) |
| Synthetic raw plan | `python -m tools.image.layout plan --board-manifest quality/tests/fixtures/image_layout/synthetic_board.yaml --layout raw --artifacts-file quality/tests/fixtures/image_layout/synthetic_artifacts.json --format text` | PASS, exit 0 |
| Real board without declaration | `python -m tools.image.layout plan --board stm32f407_discovery --layout raw --format text` | BLOCKED, exit 1, no placements and no invented offsets |

## Limitations and honest status

- The planner does not generate an image, partition table or filesystem, and it
  does not flash hardware.
- No board in the repository currently declares real production
  `image_layouts`. Real hardware plans therefore return `BLOCKED`. Only the
  labelled synthetic fixture demonstrates a happy path.
- Synthetic tests do not prove a hardware boot or image qualification.
- Actual build artifacts were not available in this environment; planner tests
  use synthetic fixtures only.
- Future image generation (`BH-DEL-003B`) and flashing backends
  (`BH-DEL-005` / `BH-DEL-006`) must consume the deterministic plan without
  moving layout authority out of the board manifest.
