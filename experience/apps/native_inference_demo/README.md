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
