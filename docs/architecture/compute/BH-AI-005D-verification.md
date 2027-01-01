# BH-AI-005D verification evidence

The optional native target now loads `equipment-v1` from its embedded BHAM v1
byte image. `pairwise-v1` is a second independent fixture loaded by the same C
loader/runtime in host tests. The loader owns no heap memory: descriptor and
bias storage are caller-provided, weights are referenced from the immutable
image, and inference uses the caller's workspace.

## Reproduction

```sh
python3 tools/ai/model_pack.py pack equipment \
  --output /tmp/equipment.bham
python3 tools/ai/model_pack.py inspect tools/ai/fixtures/equipment.bham
cmake --preset host-test
cmake --build --preset host-test --target test_native_inference bench_native_inference
ctest --preset host-test -R 'host_test_(native_inference|bh_model_pack)' --output-on-failure
build/host-test/bharat_tests/host/bench_native_inference 20000
python3 tools/build.py all \
  --target-yaml delivery/targets/qemu/x86_64_native_ai_demo.yaml --smoke
```

The host run used 20,000 timed samples per backend after 500 warmups. It
benchmarked the same equipment model and input through the original compiled
descriptor and the loaded packed descriptor. Host values are from Linux and
must not be interpreted as physical board results.

| Host path | Median | P95 | P99 | Throughput | Selected backend |
|---|---:|---:|---:|---:|---|
| Compiled scalar | 571 ns | 591 ns | 611 ns | 1,751,313/s | Scalar |
| Compiled forced SIMD | 1,352 ns | 1,372 ns | 1,382 ns | 739,645/s | AVX2 |
| Compiled automatic | 581 ns | 591 ns | 611 ns | 1,721,170/s | Scalar |
| Packed scalar | 571 ns | 591 ns | 601 ns | 1,751,313/s | Scalar |
| Packed forced SIMD | 1,352 ns | 1,372 ns | 1,392 ns | 739,645/s | AVX2 |
| Packed automatic | 581 ns | 591 ns | 611 ns | 1,721,170/s | Scalar |
| Packed validation + preparation | 5,238 ns | 5,348 ns | 5,898 ns | 190,913/s | N/A |

All compiled-versus-packed scores matched exactly for the three checked
equipment inputs. Forced AVX2 remains slower for this tiny model, so automatic
dispatch correctly keeps it on scalar execution.

## Footprint

| Item | Measured size |
|---|---:|
| Equipment `.bham` image (header/table/weights/biases/padding) | 396 bytes |
| Pairwise `.bham` image | 100 bytes |
| Equipment weights / decoded bias storage | 152 / 76 bytes |
| Loaded layer descriptors | 96 bytes |
| Inference workspace | 64 bytes |
| Result buffer (`bh_ai_result_t`) | 152 bytes |
| Native AI demo ELF file | 44,616 bytes |
| Native AI demo text / data / BSS | 37,299 / 46 / 288 bytes |

The packed model is 168 bytes of format/header/table overhead over its 152-byte
weight and 76-byte bias payload. Runtime adds one 96-byte descriptor array and
76-byte decoded-bias array; there is no second weight copy. Native inference
uses fixed static storage and does not allocate. Maximum application stack
usage was not measured.

## Native QEMU serial evidence

Executed with the existing x86_64 native AI target, QEMU 8.2.2, q35, four
virtual CPUs. The target's generated evidence classifies build, package, and
runtime as PASS; all 32 required boot markers were observed, with no forbidden
panic/fault/timeout marker. Full serial log:
`build/x86_64-native-ai-demo/manifests/boot.log`; machine-readable
qualification: `build/evidence/x86_64_native_ai_demo_evidence.json`.

Guest-generated serial excerpt:

```text
BH_AI_RUNTIME_READY
BH_AI_MODEL_ID=equipment-v1
BH_AI_MODEL_BYTES=396
BH_AI_MODEL_WEIGHTS=152
BH_AI_MODEL_BIASES=76
BH_AI_MODEL_DESCRIPTORS=96
BH_AI_QEMU_BATCH_INFERENCES=1000
BH_AI_QEMU_BATCH_TOTAL_NS=2720670
BH_AI_QEMU_AVERAGE_NS=2720
BH_AI_MODEL_VALIDATED=PASS
BH_AI_BACKEND_SELECTED=SCALAR
BH_AI_INFERENCE_WORKSPACE=64
BH_AI_INFERENCE_OPERATIONS=171
BH_AI_INFERENCE_CLASS=2
BH_AI_INFERENCE_PASS
BH_AI_DEMO_COMPLETE
```

The guest's one 1,000-inference batch averaged 2,720 ns per inference through
the native monotonic-time syscall. It is a QEMU measurement only; no
percentiles were sampled, and it is not evidence of physical hardware
performance.

## Validation status

| Check | Result |
|---|---|
| C host loader/inference tests, including malformed and randomized images | PASS |
| Python deterministic packer/reference tests | PASS |
| AddressSanitizer + UndefinedBehaviorSanitizer | PASS |
| x86_64 native application build and QEMU execution | PASS |
| ARM64 GCC compile of inference + loader (NEON path) | PASS |
| ARM32 bare-metal GCC compile of inference + loader (scalar fallback) | PASS |
| RISC-V 64 GCC compile of inference + loader (scalar fallback) | PASS |
| RISC-V 32 GCC compile of inference + loader (scalar fallback) | PASS |
| ARM64, ARM32, and RISC-V native QEMU runtime qualification | NOT RUN |
| Cryptographic model authenticity | NOT PROVIDED (CRC is corruption detection only) |

Cross-compiles used `aarch64-linux-gnu-gcc`, `arm-none-eabi-gcc`,
`riscv64-unknown-elf-gcc` with `-march=rv64imac -mabi=lp64`, and the same
RISC-V compiler with `-march=rv32imac -mabi=ilp32`, respectively. All four
compiled `bh_inference.c` and `bh_model_format.c` with `-ffreestanding
-O2 -Wall -Wextra -Werror`. RISC-V builds used the installed Picolibc include
headers. These compile checks do not substitute for target boot or runtime
qualification.
