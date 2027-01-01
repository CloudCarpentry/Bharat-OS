# BH-HWP-001C / BH-DEL-002 Implementation Report: Nirmaan Product Builder & Reproducible Manifests

## 1. Summary

Implemented the product-oriented build, planning, target-selection, and manifest verification workflow in Nirmaan (`tools/product/` and `tools/nirmaan/commands/product.py`), composing the existing Unified Board Catalogue (`tools/board/catalogue.py`), Pack Resolver (`tools/pack_resolver/`), and `tools/build.py` delivery pipeline without introducing a second build system or resolver.

## 2. Supported Commands

### Linux / WSL / macOS
```bash
./nirmaan product plan --pack industrial/monitor --board qemu-virt-arm64
./nirmaan product plan --pack industrial/monitor --board qemu-virt-arm64 --format json
./nirmaan product build --pack industrial/monitor --board qemu-virt-arm64 --mode development
./nirmaan product build --pack industrial/monitor --board qemu-virt-arm64 --mode release --smoke
./nirmaan product verify --manifest build/arm64-edge/manifests/product-manifest.json
./nirmaan product verify --manifest build/arm64-edge/manifests/product-manifest.json --require-emulator
```

### Windows PowerShell
```powershell
.\nirmaan.ps1 product plan --pack industrial/monitor --board qemu-virt-arm64
.\nirmaan.ps1 product build --pack industrial/monitor --board qemu-virt-arm64 --mode development
.\nirmaan.ps1 product build --pack industrial/monitor --board qemu-virt-arm64 --mode release --smoke
.\nirmaan.ps1 product verify --manifest build/arm64-edge/manifests/product-manifest.json --require-emulator
```

## 3. Product Configuration Workflow

1. **Plan (`nirmaan product plan`)**: Deterministic, non-destructive resolution of board-pack compatibility (`RESOLVED` / `BLOCKED` / `REFUSED`), CPU/RAM budgets, kernel facilities, drivers, services, capability grants, component maturity, boot protocol, packaging formats, and qualified target YAML selection (`SELECTED`, `MISSING_TARGET`, `AMBIGUOUS_TARGET`, `TARGET_MISMATCH`, `UNSUPPORTED_PRODUCT`).
2. **Build (`nirmaan product build`)**: Fails closed on `REFUSED` (exit 1), `BLOCKED` (exit 3), or missing/ambiguous target selection (exit 1). Otherwise delegates to `tools/build.py` preserving all build modes, target schema validation, `apply_pack`, maturity gates, `image.check_configuration`, `image.check_image`, and QEMU/Renode smoke runners. Emits `build/<preset>/manifests/product-manifest.json`.
3. **Verify (`nirmaan product verify`)**: Validates manifest schema, re-verifies pack/board compatibility and target selection, checks SHA-256 and byte sizes of every recorded artifact, verifies ELF architecture headers, checks `configuration_sha256`, `pack-report.json`, and `run-manifest.json` against stale build outputs, and keeps artifact verification distinct from emulator and hardware qualification.

## 4. Artifact Output Structure & Manifest Schema

Generated manifests are written to `build/<preset>/manifests/product-manifest.json` (or `--manifest-out <path>`):

```json
{
  "schema_version": 1,
  "product": {
    "name": "Industrial monitor base",
    "pack": "industrial/monitor",
    "board": "qemu-virt-arm64",
    "architecture": "arm64",
    "memory_model": "MMU_LITE",
    "execution_profile": "RT",
    "personality": "NATIVE",
    "runtime_model": "static",
    "target_yaml": "delivery/targets/qemu/arm64_industrial_monitor_headless.yaml",
    "target_name": "arm64_industrial_monitor_headless",
    "build_mode": "release"
  },
  "provenance": {
    "commit": "...",
    "dirty_tree": false,
    "target_sha256": "...",
    "pack_sha256": "...",
    "configuration_sha256": "...",
    "pack_result_sha256": "...",
    "plan_sha256": "...",
    "toolchains": { "python": "...", "cmake": "...", "ninja": "...", "clang": "...", "lld": "..." }
  },
  "artifacts": [
    { "kind": "kernel_elf", "path": "build/arm64-edge/kernel/kernel.elf", "size_bytes": 677056, "sha256": "..." },
    { "kind": "run_boot_artifact", "path": "build/arm64-edge/kernel/kernel.bin", "size_bytes": 476336, "sha256": "..." }
  ],
  "included_components": [...],
  "excluded_components": [...],
  "resource_budgets": { "allowed": {...}, "measured": {...} },
  "qualification": {
    "compatibility": "PASS",
    "build": "PASS",
    "package": "PASS",
    "emulator": "PASS",
    "hardware": "NOT_TESTED"
  },
  "product_identity_sha256": "...",
  "execution": { "timestamp_utc": "...", "host_os": "linux", "build_dir": "build/arm64-edge" }
}
```

## 5. Validation Semantics & Limitations

- `product_identity_sha256` hashes only deterministic product inputs and configuration, separate from `execution.timestamp_utc`. Bit-for-bit reproducibility across independent clean builds is not claimed unless independently verified.
- `artifact_verification: PASS` proves artifact integrity and product provenance on disk; it never implies `emulator: PASS` or `hardware: PASS`.
- Target selection requires pack-backed target YAMLs (`pack:` field declared) and rejects unbacked or ambiguous targets unless explicitly resolved. Currently, `industrial/monitor` and `industrial/conveyor` have qualified `arm64` QEMU targets; 32-bit MCU packs (such as `energy/monitoring`) remain `BLOCKED` until their required drivers/services and pack-backed target YAMLs exist.

## 6. Test Evidence

- `nirmaan product plan --pack industrial/monitor --board qemu-virt-arm64`: `RESOLVED`, `SELECTED` (`arm64_industrial_monitor_headless.yaml`).
- `nirmaan product plan --pack industrial/conveyor --board qemu-virt-arm64`: `RESOLVED`, `SELECTED` (`arm64_industrial_conveyor_headless.yaml`).
- `nirmaan product plan --pack automotive/gateway --board qemu-virt-arm64`: `BLOCKED` (exit 3).
- `nirmaan product plan --pack industrial/monitor --board stm32f407_discovery`: `REFUSED` (exit 1).
- `nirmaan product build --pack industrial/monitor --board qemu-virt-arm64 --mode release --smoke`: `PASS` (17/17 boot contract markers, `pack-report.json` `Simulation status: PASSED`, kernel 459 KiB / 512 KiB, RAM 1790 KiB / 2048 KiB).
- `nirmaan product verify --manifest build/arm64-edge/manifests/product-manifest.json --require-emulator`: `PASS` (26/26 checks, 10 artifacts verified).
- Unit & negative tests (`quality/tests/product/test_product_builder.py`, `quality/tests/board`, `quality/tests/pack_resolver`, `tools/nirmaan/tests`): executed via `pytest`.
