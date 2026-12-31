# BH-QA-015 — Actual Build Isolation and Configuration Switching

## Previous verification limitations

The BH-QA-014 component-policy regression checked option values and whether
personality subdirectory paths existed. A leftover directory could not prove
that a target remained in the currently configured build graph, especially
after a build directory was reused. That test also removed and recreated its
directory for every case, so it did not cover configuration transitions.

## Verification mechanism

The existing CMake File API codemodel is queried for each configure and the
test inspects the current index response, codemodel configuration, target
references, and each referenced target-detail file. It requires the kernel,
native personality, and runtime targets, then checks the Linux and Windows ABI
and implementation target names against the selected options. Directory
existence is not used as evidence.

Each switching test reuses one build directory. The test snapshots the
previous newest File API index and hash before reconfiguration and fails if
the latest index is unchanged. This catches stale API evidence as well as
stale target details that are no longer referenced by the current codemodel.
The existing dependency verifier and its architecture policy/baseline are
unchanged.

These are configure-time target-graph checks, not binary-linkage checks. A
missing or stripped ELF symbol table is not interpreted as evidence that a
component was excluded. The build remains free of mandatory cross-architecture
builds.

## Profile test matrix

| Case | Expected current graph | Result |
|---|---|---|
| Native Full MMU default | Native/kernel targets; no Linux or Windows ABI/implementation targets | PASS |
| Native Full MMU, Windows explicitly OFF | Native/kernel targets; no Linux or Windows targets | PASS |
| Native Full MMU, Windows explicit opt-in | Windows ABI and implementation targets present; Linux targets absent | PASS |
| Windows Full MMU profile | Windows ABI and implementation targets present; Linux targets absent | PASS |
| Linux Full MMU profile | Linux ABI and implementation targets present; Windows targets absent | PASS |
| Native MMU-Lite | Native/kernel targets; no Linux or Windows targets | PASS |
| Native MPU | Native/kernel targets; no Linux or Windows targets | PASS |

## Configuration-switching results

All transitions reused their respective build directory and used explicit
profile/component cache settings.

| Transition | Expected target-graph change | Result |
|---|---|---|
| Windows ON → Windows OFF | Windows ABI and implementation targets disappear | PASS |
| Linux enabled → native-only | Linux ABI and implementation targets disappear | PASS |
| Native-only → Windows profile | Windows ABI and implementation targets appear | PASS |

## Remaining limitations

- The test verifies configure-time target membership and detail consistency;
  it does not build the six configurations or inspect linked ELF contents.
- The architecture verifier still reports selected final-image personality
  composition edges for enabled Linux/Windows configurations. Those existing
  findings are not altered or suppressed here.
- Configuration coverage uses host-side CMake generation; no multi-architecture
  toolchain or emulator matrix was added to the normal host test.
