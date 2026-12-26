# Building BharatLibC

BharatLibC supports two distinct build models:

## 1. Standalone Build

The standalone build compiles BharatLibC using a host compiler (or cross-compilation toolchain) without assuming access to the rest of the Bharat-OS monorepo.

To configure and build on the host for testing:
```bash
cmake -S core/lib/bharatlibc -B build/bharatlibc-host \
      -DBHARATLIBC_BACKEND=HOST \
      -DBHARATLIBC_PROFILE=host_test \
      -DBHARATLIBC_BUILD_TESTS=ON

cmake --build build/bharatlibc-host
ctest --test-dir build/bharatlibc-host --output-on-failure
```

## 2. As part of Bharat-OS

`core/lib/CMakeLists.txt` adds this project to every build, with the architecture and memory
model of the target. A program links `bharatc`, which brings `bharatlibc` and its headers:

```cmake
target_link_libraries(my_program PRIVATE bharatc)
```

A host test build uses the C library of the build machine for Bharat-OS code. There,
`bharatlibc` is built only for its own tests, with all names changed to `bhc_*` by
`include/bharat/libc/host_names.h`, so that both libraries fit in one test program.
