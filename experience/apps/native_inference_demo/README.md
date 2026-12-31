# Native CPU inference demonstration

This optional app runs the synthetic equipment-condition model from
BH-AI-005A with no filesystem, network, GPU, NPU, or heap access during
inference.

Build the host demo:

```sh
cmake -S experience/apps/native_inference_demo \
  -B build/native-inference-demo -G Ninja
cmake --build build/native-inference-demo
./build/native-inference-demo/native_inference_demo 100000
```

Build and run host checks:

```sh
gcc -std=c11 -O2 -Wall -Wextra \
  -I. -Iinterface -Icore/lib/runtime/inference \
  quality/tests/host/test_native_inference.c \
  core/lib/runtime/inference/bh_inference.c \
  core/lib/runtime/inference/bh_model_demo.c \
  -o build/test_native_inference
./build/test_native_inference
python3 tools/bh_ai_reference.py
```

The demo prints scalar and AVX2 measurements only after all three model
vectors and scalar/optimized outputs pass. AVX2 is selected only after CPUID
and OSXSAVE state checks; unsupported hosts stay on scalar.

## Adaptive and architecture behavior

The runtime caches x86 CPUID/OSXSAVE/AVX2 capability state once. Forced AVX2
is retained for testing, while `BH_AI_BACKEND_AUTO` uses scalar below 4096
dot-product elements and AVX2 or ARM64 NEON above that threshold.

ARM64 NEON is a real 8-wide int32 accumulation path. ARM32 and RISC-V remain
scalar until a separately qualified backend is added.

## Native Bharat-OS target

```sh
cmake --preset x86_64-native-ai-demo
cmake --build --preset x86_64-native-ai-demo --target native_inference_demo
python3 tools/build.py all \
  --target-yaml delivery/targets/qemu/x86_64_native_ai_demo.yaml --smoke
```

The native target is opt-in and does not change default product
configurations. Native launch was added to the init/package graph, but this
environment's process-manager returned `SPAWN_CALL_FAILED` after packaging:
the remaining QEMU blocker is process-manager executable acquisition, not
host inference correctness.

## Host evidence

Recorded on the development Linux host with GCC 13 and 100,000 timed
inferences after 1,000 warm-up iterations:

| Metric | Scalar | AVX2 |
|---|---:|---:|
| Median | 1162 ns | 21552 ns |
| P95 | 1252 ns | 22083 ns |
| P99 | 1282 ns | 42694 ns |

The identical model, scalar/AVX2 dispatch, and three test vectors passed
scalar/optimized numerical equivalence. This demo model is too small for
AVX2 to outperform scalar execution; these timings are host evidence, not a
claim of physical Bharat-OS hardware performance.

Status: host PASS, ASan/UBSan PASS, reference PASS, workspace PASS.
Native Bharat-OS serial/QEMU execution is BLOCKED until a repository-native
QEMU disk image or boot artifact is available. No HMEM/DMA/kernel changes
were made.
