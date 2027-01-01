# Native CPU inference demonstration

This optional app loads and executes the synthetic equipment-condition model
from an embedded experimental BHAM v1 image. The freestanding loader is shared
with the host-tested packed-model path. Inference uses caller-provided bounded
workspace and does not allocate from the heap; the demonstration needs no
filesystem, network, GPU, or NPU.

The format contract and limitations are documented in
[`docs/architecture/compute/BHAM-format.md`](../../../docs/architecture/compute/BHAM-format.md).
The deterministic packer and two original model fixtures are in `tools/ai/`.

Build the host demo:

```sh
cmake -S experience/apps/native_inference_demo \
  -B build/native-inference-demo -G Ninja
cmake --build build/native-inference-demo
./build/native-inference-demo/native_inference_demo 100000
```

Build and run host checks and the reproducible compiled-versus-packed benchmark:

```sh
cmake --preset host-test
cmake --build --preset host-test --target test_native_inference bench_native_inference
ctest --preset host-test -R 'host_test_(native_inference|bh_model_pack)' --output-on-failure
build/host-test/bharat_tests/host/bench_native_inference 20000
python3 tools/bh_ai_reference.py
```

The host regression loads both packed fixtures and validates them with the same
runtime. The optional native app is only in the x86_64 AI target image and
executes the packed equipment model.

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

The program is only in the image of this target. init starts it only there
(`BHARAT_INIT_START_NATIVE_AI_DEMO`), once the process manager is ready. The
boot passes in QEMU and prints `BH_AI_INFERENCE_PASS`. The demo model is small,
so it runs on the scalar backend there.

## Host evidence

Recorded on the development x86_64 Linux host with 20,000 timed inferences per
path after 500 warm-up iterations. Every path used the same model and input:

| Model representation / backend | Median | P95 | P99 | Throughput |
|---|---:|---:|---:|---:|
| Compiled scalar | 571 ns | 591 ns | 611 ns | 1,751,313/s |
| Compiled forced AVX2 | 1,352 ns | 1,372 ns | 1,382 ns | 739,645/s |
| Compiled automatic (scalar) | 581 ns | 591 ns | 611 ns | 1,721,170/s |
| Packed scalar | 571 ns | 591 ns | 601 ns | 1,751,313/s |
| Packed forced AVX2 | 1,352 ns | 1,372 ns | 1,392 ns | 739,645/s |
| Packed automatic (scalar) | 581 ns | 591 ns | 611 ns | 1,721,170/s |

Packed validation and preparation measured median 5,238 ns, P95 5,348 ns, and
P99 5,898 ns. The packed image is 396 bytes; loaded descriptors are 96 bytes,
decoded biases 76 bytes, workspace 64 bytes, and result storage 152 bytes.
Compiled and packed outputs matched exactly. AVX2 is slower for this tiny model,
so automatic dispatch correctly selects scalar. These are host values, not a
claim of physical Bharat-OS hardware performance.

The existing x86_64 native QEMU target passed. Its guest-generated serial log
and qualification JSON are retained in the build tree at
`build/x86_64-native-ai-demo/manifests/boot.log` and
`build/evidence/x86_64_native_ai_demo_evidence.json`. The guest selected scalar
and measured a single 1,000-inference batch at 2,720 ns average per inference;
this is QEMU-only timing, without percentiles, and not a physical-hardware
claim. ASan/UBSan, host reference tests, and packed-model tests passed. Other
architectures were not qualified in this change.
