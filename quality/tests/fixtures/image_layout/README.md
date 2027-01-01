# SYNTHETIC image layout fixtures (BH-DEL-003A)

These files are **synthetic test fixtures**, not real board definitions, build
outputs or release artifacts.

- `synthetic_board.yaml` is a made-up board with example `image_layouts` for
  `raw` and `sd_card` plans. It must never be used for hardware delivery.
- `artifacts/` contains tiny text files that play the role of a kernel binary
  and an init module.
- `synthetic_artifacts.json` lists those files with their SHA-256 values.

Tests may copy and modify these fixtures under a temporary directory to verify
overlap, alignment, overflow, stale hash and storage-bound rejection.
