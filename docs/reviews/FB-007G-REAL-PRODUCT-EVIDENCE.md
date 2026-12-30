---
title: FB-007G Real Product SBOM and Release Evidence Review
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-30
tags:
  - review
  - sbom
  - supply-chain
  - release
  - qualification
see_also:
  - ../guides/product-qualification.md
  - ../guides/product-sbom.md
  - ../guides/release-evidence.md
---

# FB-007G Real Product SBOM and Release Evidence Review

## Scope

FB-007G qualifies the existing FB-007E/F product SBOM and release evidence
pipeline against genuine builds of two direct target profiles:

- `x86_64_desktop_gui` (`delivery/targets/qemu/x86_64_desktop_gui.yaml`)
- `riscv32_rtos_mpu_headless`
  (`delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml`)

The implementation adds only:

- `tools/product/manifest.py`: `generate_target_product_manifest` and an
  optional `pack_report_required` / `emulator_status` path in the existing
  generator;
- `tools/verify/qualify_product_evidence.py`: bounded runner over existing
  build, manifest, SBOM, release bundle and verifier interfaces;
- `quality/tests/product/test_target_product_manifest.py` and
  `quality/tests/tools/test_qualify_product_evidence.py`.

No kernel, allocator, scheduler, linker, bootloader, driver, personality,
crypto, LVGL, build-pipeline, pack-resolver or product-builder behavior was
changed. No generated build artifacts are committed.

## Toolchain and builds

Real release builds and packaging were run with a local LLVM/clang/lld 18.1.3,
CMake 4.5.2, Ninja 1.13.2 and QEMU 8.2.2 toolchain. Both `tools/build.py build`
and `tools/build.py package` returned exit code 0 for both targets.

## Clean-tree qualification results

Run at clean commit `51839957338027e4be6f7bf94e69fc50b781f35b` with:

```bash
python tools/verify/qualify_product_evidence.py \
    --target delivery/targets/qemu/x86_64_desktop_gui.yaml \
    --target delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml \
    --output-root build/qualification \
    --now 2026-12-30T00:00:00Z \
    --build --compdb --include-qemu-evidence
```

The command exited 0. Both manifests report `dirty_tree: false`, and no
qualification output is committed.

| Result | x86_64_desktop_gui | riscv32_rtos_mpu_headless |
|---|---|---|
| Target YAML | `delivery/targets/qemu/x86_64_desktop_gui.yaml` | `delivery/targets/qemu/riscv32_rtos_mpu_headless.yaml` |
| Memory model | `MMU_FULL` | `MPU_ONLY` |
| Product identity SHA-256 | `384ba1d4b9b88412b668e7eaa9254fd00c208a812bcb8eca7fd7dc52a5cf86ef` | `410e08d378b53babc59957ab485e67f87f78db8542aaf99f7ca77f442b523d49` |
| Configuration SHA-256 | `bc2efb36cd4e14e5ff0074f153bd6e791f32dcbe5c17045a878a607e49719e52` | `508ed2b32f373509d44b2f20ebf492ac15f9ef831df1f724d3b2bd06c3a797fb` |
| Build / package | `PASS` / `PASS` | `PASS` / `PASS` |
| Product SBOM | `PARTIAL`, artifacts 7/7 verified `PASS`, conflicts 0 | `PARTIAL`, artifacts 7/7 verified `PASS`, conflicts 0 |
| Missing SBOM evidence | `LINKER_MAP_COVERAGE_INCOMPLETE` x2, `PACK_REPORT_MISSING` | `LINKER_MAP_COVERAGE_INCOMPLETE`, `PACK_REPORT_MISSING` |
| LVGL classification | `COMPILED` | `VERIFIED_EXCLUDED` |
| TF-PSA-Crypto classification | `VERIFIED_EXCLUDED` | `VERIFIED_EXCLUDED` |
| Advisory database | `OK`, SHA-256 `c3740dc5b3b680fdffae613e54b007299c975a8957c4b08bd76af12e82621686` | same |
| TF-PSA-Crypto 1.2.0 | assessed `true`, suppressed `false`, product suppression `false` | same |
| QEMU testing | `BLOCKED` (display backend / runtime module unavailable) | `PASS` (20/20 required markers) |
| Host / hardware testing | `NOT_RUN` / `NOT_RUN` | `NOT_RUN` / `NOT_RUN` |
| Release overall | `BLOCKED` | `PARTIAL` |
| Release ID | `0710e3c9f796b5359ec98d7530e44336` | `02212562b5fdf3a8b444f5711aea7963` |
| Strict violations in readiness report | 13 | 11 |
| Verifier integrity | `true`, integrity findings 0, ZIP findings 0 | `true`, integrity findings 0, ZIP findings 0 |
| Verifier strict mode | `false`, 10 strict findings | `false`, 9 strict findings |

Both bundles have the same gate pattern except QEMU: `packaging` and
`vulnerability_assessment` are `PASS`; `build`, `dependency_provenance`,
`licensing_review`, `memory_and_resource_budgets` and
`product_sbom_completeness` are `PARTIAL`; `host_testing` and
`real_hardware_testing` are `NOT_RUN`. x86_64 has `qemu_testing: BLOCKED`;
RV32 has `qemu_testing: PASS`.

### Real artifact SHA-256 values

```text
x86_64_desktop_gui
  build_manifest       build/x86_64-dev/manifests/build-manifest.json 356 39a3b672517e6291deef821da0fb01c61de083f64425c00c020cceae796ad0d4
  footprint_report     build/x86_64-dev/manifests/footprint-report.json 4737 5886ca026ad23c0832a7344ceb5dfb02074a055ed55a10e192c7e19fce2874bd
  init_module          build/x86_64-dev/packaged/init_module.bin 5492176 89c3f119e6b68553c6248a63ed05051ab9ffff765c84f4427a64367efe6facb3
  kernel_elf           build/x86_64-dev/kernel/kernel.elf 675904 4d3e4ca9b13eaea218ce366aa0a4d17491a67795ec5f57b4470bba9225cf8827
  run_boot_artifact    build/x86_64-dev/kernel/kernel.elf32 650636 589cbc8595ade83873d92b461c65f9caa9e4056a1a2446753e7578c364f73931
  run_manifest         build/x86_64-dev/manifests/run-manifest.json 1097 3d8ab079507e64382b967834df304f2ff977eeff2fb956ef52917b6cc74d0680
  service_manifest     build/x86_64-dev/manifests/service-manifest.json 5802 cbc4807557fe5dbd2462ea9e8096c986c0658881bc46240ab7ce39f51f100e3f

riscv32_rtos_mpu_headless
  build_manifest       build/riscv32-qemu-mmu-lite-headless/manifests/build-manifest.json 640 9932dd78f15468dc2302943d2a3d30a79b32b94bf010507ec18b3d2c21ea0564
  footprint_report     build/riscv32-qemu-mmu-lite-headless/manifests/footprint-report.json 4790 0a9c08d2d48dbb2dcad8b1ec5bbe7de174c6c7e165c42f49cf5d6756becdff5a
  init_module          build/riscv32-qemu-mmu-lite-headless/packaged/init_module.bin 124840 69b69bb7098a409fcc0e5c2708e53781a6988ee1f06e80c2d1c4244b2976cce5
  kernel_elf           build/riscv32-qemu-mmu-lite-headless/kernel/kernel.elf 655372 aa59603a6549702e0e6a7062c1d5763049711417c3b572e4424d8b00d8a1dfd8
  kernel_map           build/riscv32-qemu-mmu-lite-headless/kernel/kernel.map 1109301 34d6ffceb1dc8c027c4748b9431fe5f14e883ac8be8176122c675fe167a58ac6
  run_manifest         build/riscv32-qemu-mmu-lite-headless/manifests/run-manifest.json 1056 10eb37fd3bcc178e65461b54f25e73440caf7dccc2e16e6582655e60ea916aa1
  service_manifest     build/riscv32-qemu-mmu-lite-headless/manifests/service-manifest.json 585 d00ec659d1f87a15333db36a60529a32ea861af71f86e46ef97f4ec0f2501d69
```

Selected output hashes from the clean run:

- `build/qualification/qualification-summary.json`:
  `25d8abc2a3fae0fc7db42d79059faf320744154708519d63119812fada83dbba`
- `build/qualification/repository-sbom.spdx.json`:
  `cf4589418568f762e9d501accb0ce5203cfff3c3c087a4446910c43185257331`
- x86_64 `release-evidence.zip`:
  `ba5063030c3d9fe6629fccebebf215c959d28e551e8dacf7e7e38126ec218dae`
- x86_64 `product.spdx.json`:
  `f31026f368718ea9c70398c5d43c82fa76f84fe37528c77ed60a42caeb361968`
- RV32 `release-evidence.zip`:
  `26390c7fe219844c3035651633c3ae6a271d9ba9b0807293cc532be87e36dfa3`
- RV32 `product.spdx.json`:
  `b755ccfbeba81bc200726905f24a7b63a75d577ada76257704dfa27aba82f9c5`

## Tests

- `python -m pytest -q quality/tests/product/test_target_product_manifest.py
  quality/tests/tools/test_qualify_product_evidence.py
  quality/tests/product/test_product_builder.py` passes.
- `python -m unittest discover -s tools/verify/tests -p 'test_*.py'` passes
  (140 tests, unchanged existing synthetic suite).

## Honest limitations

- Full strict release verification does not pass: licensing review, host and
  real-hardware testing, memory/resource budgets and link-map coverage remain
  incomplete. This PR does not weaken strict checks or relabel missing
  evidence.
- `init_module` and some userspace components have no linker map emitted by
  the existing build system, so product SBOM completeness remains `PARTIAL`.
  No synthetic map was added.
- `third_party/tf-psa-crypto` has no compiled sources because the vendored
  generator script is absent; its exclusion is proven from the compile
  database and the TF-PSA-Crypto 1.2.0 advisory remains tracked without
  product suppression.
- x86_64 GUI QEMU execution is BLOCKED in this environment (no display
  backend and QEMU runtime module path unavailable). RV32 smoke testing passes.
- Real hardware was not tested. No safety certification, legal compliance or
  commercial release claim is made.
