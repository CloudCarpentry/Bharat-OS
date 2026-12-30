---
title: FB-007F Release Evidence and Attribution Packager Review
status: Draft
owner: Tooling & Verification Working Group
last_updated: 2026-12-29
tags:
  - review
  - sbom
  - supply-chain
  - release
see_also:
  - ../guides/release-evidence.md
  - ../guides/product-sbom.md
---

# FB-007F Release Evidence and Attribution Packager Review

## Scope

FB-007F adds `tools/verify/generate_release_bundle.py` and the standalone
verifier `tools/verify/verify_release_bundle.py`. The generator reuses existing
FB-007, FB-007A, FB-007B/C, FB-007D and FB-007E tooling rather than
duplicating discovery, vulnerability matching or identity logic.

## Implementation summary

- Bundle layout: `RELEASE-MANIFEST.json`, `RELEASE-NOTES.md`,
  `THIRD-PARTY-NOTICES.txt`, `SHA256SUMS`, `LICENSES/`, `sbom/`,
  `provenance/`, `security/`, `qualification/`.
- Consolidated readiness report with qualification gates and strict-mode
  violations.
- Deterministic directory and optional ZIP output using `SOURCE_DATE_EPOCH`.
- Offline, stdlib Python, Windows/WSL/Linux compatible.
- TF-PSA-Crypto 1.2.0 advisory preserved; suppression is a fatal input error.
- Standalone verifier detects modified, missing or mismatched evidence.

## Verification

- `python3 -m py_compile tools/verify/generate_release_bundle.py
  tools/verify/verify_release_bundle.py` passes.
- `python3 -m unittest discover -s tools/verify/tests -p 'test_release_bundle.py'`
  passes (30 tests).
- `python3 -m unittest discover -s tools/verify/tests -p 'test_*.py'` passes
  (140 tests total after adding FB-007F).
- Real product verification remains BLOCKED: no cmake, ninja, clang, lld or
  QEMU toolchains and no genuine product outputs. Synthetic fixtures only.

## Reviewer notes

- No kernel, architecture, scheduler, allocator, network, MQTT, Modbus, CAN,
  personality, crypto, LVGL, build, product builder, pack resolver, global CMake
  or CI files were modified.
- The bundle is factual evidence only and makes no certification or commercial
  compliance conclusion.
