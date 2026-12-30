# BH-QA-014 — Kernel and Personality Build Isolation

## Summary

The Full-MMU default enabled the Windows subsystem for every product unless
the product selected MMU-Lite or MPU-only. A native product therefore selected
Windows code and per-thread Windows state without requesting that personality.
The personality CMake file also configured the Linux and Windows ABI targets
unconditionally, even when those compatibility components were disabled.

Windows is now opt-in for generic products, while the `WINDOWS` personality
profile still enables it. Linux and Windows ABI and compatibility targets are
configured only when their corresponding profile switches are enabled. No
architecture-verifier rule or baseline entry was changed.

## Existing architecture and dependency path

`BharatComponentPolicy.cmake` resolves the selected product and personality
profile. The top-level build sets `BHARAT_THREAD_PERSONALITY_WORDS` to 0 for
native-only, 2 for Windows, or 12 for Linux compatibility. In
`sched.h`, the thread's personality storage is sized by that definition.

When enabled, `core/personalities/CMakeLists.txt` adds the ABI and compatibility
subdirectories and exposes their object targets through
`bharatos_personalities`. `core/kernel/CMakeLists.txt` also adds selected
personality object targets directly to `kernel.elf`. The optional registration
and dispatch references are guarded: Linux initialization and syscall lookup
use `BHARAT_ENABLE_COMPAT_LINUX`; Windows initialization and lookup use
`BHARAT_ENABLE_SUBSYS_WINDOWS` (with the Windows profile macro controlling
dispatch selection).

```mermaid
flowchart LR
    P[Product/personality profile] --> C[Component policy]
    C -->|enabled only| A[ABI and compatibility targets]
    C -->|0 / 2 / 12 words| T[Kernel thread layout]
    A -->|selected object targets| K[kernel.elf]
    K -->|guarded init and syscall dispatch| R[Personality runtime]
```

| Dependency kind | Finding |
|---|---|
| Source and compile-time | Kernel boot and syscall dispatch have personality-specific references, guarded by configuration definitions. |
| Header | Kernel and the common personality runtime share personality interfaces and registry declarations. |
| Static-link / final image | Enabled personality objects are intentionally composed into `kernel.elf`; this is the final-image ownership boundary, not a separate kernel implementation. |
| Transitive | Disabled ABI subdirectories no longer create Linux or Windows targets. Enabled object targets remain visible to the File API verifier. |
| Runtime registration | Optional init and syscall-table lookup are selected conditionally; disabled Windows builds have no Windows init or lookup symbols. |

The dependency verifier classifies `kernel.elf` as a `kernel`-layer target and
therefore reports selected personality object targets as kernel-to-personality
edges. That accurately describes the final image's composition but does not
distinguish it from a kernel library depending on a personality library. The
Windows edge already present in the checked-in baseline was not broadened. No
new exception was added. A narrowly scoped future policy improvement could
classify final executables separately from reusable kernel libraries, while
continuing to reject dependencies from kernel implementation libraries.

## Root cause and correction

The Windows default was `ON` for full-MMU products and only set to `OFF` for
MMU-Lite and MPU-only. The `NATIVE` profile did not override that value, so a
native Full-MMU product inherited Windows code and two 64-bit words of
per-thread personality storage. Separately, `abi/linux` and `abi/windows`
were added regardless of compatibility enablement.

The component policy now defaults Windows to `OFF`; the Windows profile still
forces it `ON`, and a product can still explicitly opt in. Linux ABI/compat
targets require both Linux subsystem and Linux compatibility switches. Windows
ABI/compat targets require the Windows subsystem switch. The kernel's existing
conditional object composition and runtime guards remain unchanged.

## Configuration verification matrix

All six requested configurations were configured and built for the available
x86_64 target. `PASS` means configure/build succeeded and the disabled
personality's target/symbol was absent. The dependency-check column uses the
checked-in baseline; enabled personality composition remains visible as a
finding rather than being suppressed.

| Configuration | Windows / Linux selection | Kernel build | Personality evidence | Dependency verifier |
|---|---|---|---|---|
| Native-only Full MMU (default) | Windows OFF; Linux compat OFF; 0 words | PASS | No Windows or Linux ABI targets or symbols | PASS (0 findings) |
| Native + Linux Full MMU | Windows OFF; Linux compat ON; 12 words | PASS | Linux init and syscall-table symbols present | FINDING: 2 Linux final-image composition edges |
| Windows Full MMU | Windows ON by profile; 2 words | PASS | Windows init and lookup symbols present | FINDING: 1 Windows ABI composition edge; Windows implementation edge is in existing baseline |
| Native Full MMU, Windows explicitly disabled | Windows OFF; Linux compat OFF; 0 words | PASS | No Windows or Linux ABI targets or symbols | PASS (0 findings) |
| Native-only MMU-Lite | Windows OFF; Linux compat OFF; 0 words | PASS | No Windows or Linux ABI targets or symbols | PASS (0 findings) |
| Native-only MPU | Windows OFF; Linux compat OFF; 0 words | PASS | No Windows or Linux ABI targets or symbols | PASS (0 findings) |

The enabled-build verifier findings are not unresolved-symbol failures: both
enabled kernel images linked successfully and contain the expected symbols.
They reflect the verifier's existing layer classification of final-image
composition. No disabled Windows symbols were present in the native-only,
MMU-Lite, or MPU ELF images.

## Binary and memory evidence

Measured from the x86_64 `kernel.elf` files with GNU `size -A`. The native
Full-MMU row is the new default. The “Windows opt-in” row is the same source
and build profile with Windows explicitly enabled; this reproduces the old
Full-MMU default's personality selection for comparison, rather than a binary
from an older revision.

| Configuration | ELF bytes | `.text` bytes | `.rodata` bytes | `.data` bytes | `.bss` bytes |
|---|---:|---:|---:|---:|---:|
| Native Full MMU, new default | 664,872 | 481,802 | 45,936 | 1,340 | 6,256,864 |
| Native Full MMU, Windows opt-in | 675,904 | 491,322 | 48,240 | 1,340 | 6,256,864 |
| Windows profile Full MMU | 675,904 | 491,466 | 48,240 | 1,340 | 6,256,864 |
| Native + Linux Full MMU | 765,856 | 543,274 | 76,512 | 1,340 | 6,486,240 |
| Native MMU-Lite | 650,940 | 495,324 | 36,728 | 464 | 3,840,480 |
| Native MPU | 699,348 | 490,000 | 34,216 | 876 | 3,437,924 |

The native Full-MMU image with Windows opted in is 11,032 bytes larger, with
9,520 more `.text` bytes and 2,304 more `.rodata` bytes than the new default.
`.data` and `.bss` did not change in these builds. This is a measured
binary-size difference, not a performance claim. The zero-word native thread layout removes the
personality-specific array from each `bh_thread`; this build did not show a
corresponding static `.bss` delta. No linker map was generated for this
comparison.

## Regression tests and remaining limitations

- `host_test_personality_component_policy`: PASS (1/1). Covers native Full-MMU
  default, explicit Windows opt-in, Windows profile, Linux profile, MMU-Lite,
  and MPU selection, including whether optional ABI target directories exist.
- `test_check_cmake_dependencies.py`: PASS (13 tests).
- CMake File API dependency verifier: PASS for native Full-MMU, Windows-off,
  MMU-Lite, and MPU; enabled Linux and Windows builds produce the composition
  findings listed above.
- All requested configurations were built only for x86_64. Other
  architecture/toolchain combinations were not run for this review.
- The verifier continues to report selected personality composition under its
  current kernel-layer rule; separating final-image ownership from reusable
  kernel-library dependencies is recommended as follow-up policy work.
