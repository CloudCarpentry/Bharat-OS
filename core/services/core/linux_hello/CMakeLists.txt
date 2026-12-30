cmake_minimum_required(VERSION 3.20)

# init starts this program to check that Linux programs run. The Linux compiler of the build
# machine makes it, not the compiler and the flags of Bharat-OS.
set(LINUX_CPU ${BHARAT_ARCH_FAMILY}-${BHARAT_ARCH_BITS})
if(LINUX_CPU STREQUAL "X86-64")
    set(LINUX_CC_NAMES x86_64-linux-gnu-gcc gcc)
    set(LINUX_CC_PACKAGE "gcc libc6-dev, on another CPU gcc-x86-64-linux-gnu")
    set(LINUX_CC_FLAGS -m64 -static-pie)
elseif(LINUX_CPU STREQUAL "ARM-64")
    set(LINUX_CC_NAMES aarch64-linux-gnu-gcc)
    set(LINUX_CC_PACKAGE "gcc-aarch64-linux-gnu")
    set(LINUX_CC_FLAGS -static-pie)
elseif(LINUX_CPU STREQUAL "ARM-32")
    set(LINUX_CC_NAMES arm-linux-gnueabihf-gcc)
    set(LINUX_CC_PACKAGE "gcc-arm-linux-gnueabihf")
    set(LINUX_CC_FLAGS -static) # Ubuntu has no static-pie start files for it
elseif(LINUX_CPU STREQUAL "RISCV-64")
    if(DEFINED ENV{BHARAT_RISCV64_LINUX_CC})
        set(BHARAT_RISCV64_LINUX_CC "$ENV{BHARAT_RISCV64_LINUX_CC}" CACHE FILEPATH
            "Explicit riscv64 Linux C compiler; required to be a scalar rv64gc/lp64d toolchain")
    else()
        set(BHARAT_RISCV64_LINUX_CC "" CACHE FILEPATH
            "Explicit riscv64 Linux C compiler; required to be a scalar rv64gc/lp64d toolchain")
    endif()
    if(BHARAT_RISCV64_LINUX_CC)
        set(LINUX_CC_NAMES ${BHARAT_RISCV64_LINUX_CC})
    else()
        set(LINUX_CC_NAMES riscv64-linux-gnu-gcc)
    endif()
    set(LINUX_CC_PACKAGE "gcc-riscv64-linux-gnu")
    set(LINUX_CC_FLAGS -static -march=rv64gc -mabi=lp64d) # Ubuntu 24.04 has no static-pie start files for it
else()
    message(FATAL_ERROR "Linux programs do not run on ${LINUX_CPU} yet")
endif()
find_program(BHARAT_LINUX_PROGRAM_CC NAMES ${LINUX_CC_NAMES}
             DOC "C compiler for Linux programs of the target CPU, with a static C library")
if(NOT BHARAT_LINUX_PROGRAM_CC)
    message(FATAL_ERROR "BHARAT_ENABLE_COMPAT_LINUX needs gcc for ${LINUX_CPU} Linux and its static C library (Ubuntu: ${LINUX_CC_PACKAGE})")
endif()

if(LINUX_CPU STREQUAL "RISCV-64")
    execute_process(COMMAND ${BHARAT_LINUX_PROGRAM_CC} -dM -E -x c /dev/null
                    OUTPUT_VARIABLE LINUX_CC_MACROS)
    if(LINUX_CC_MACROS MATCHES "__riscv_vector")
        message(FATAL_ERROR "${BHARAT_LINUX_PROGRAM_CC} and its C library use vector instructions, which the kernel does not turn on for programs yet. Ubuntu 24.04 has one without them.")
    endif()
    execute_process(COMMAND ${BHARAT_LINUX_PROGRAM_CC} -dumpmachine
                    OUTPUT_VARIABLE LINUX_CC_TARGET
                    OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT LINUX_CC_TARGET STREQUAL "riscv64-linux-gnu")
        message(FATAL_ERROR "${BHARAT_LINUX_PROGRAM_CC} has unexpected target '${LINUX_CC_TARGET}'; expected riscv64-linux-gnu")
    endif()
    find_program(BHARAT_RISCV64_READELF
                 NAMES riscv64-linux-gnu-readelf llvm-readelf readelf)
    find_program(BHARAT_RISCV64_OBJDUMP
                 NAMES riscv64-linux-gnu-objdump llvm-objdump riscv64-linux-gnu-objdump-13 objdump)
    if(NOT BHARAT_RISCV64_READELF OR NOT BHARAT_RISCV64_OBJDUMP)
        message(FATAL_ERROR "RISC-V 64 scalar binary validation needs riscv64-linux-gnu-readelf and riscv64-linux-gnu-objdump")
    endif()
endif()

if(BHARAT_LINUX_BENCHMARK)
    set(LINUX_HELLO_SOURCES ${CMAKE_SOURCE_DIR}/quality/benchmarks/linux/linux_personality_bench.c)
    set(LINUX_HELLO_DEPS ${LINUX_HELLO_SOURCES})
else()
    set(LINUX_HELLO_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/main.c ${CMAKE_CURRENT_SOURCE_DIR}/files.c
        ${CMAKE_CURRENT_SOURCE_DIR}/programs.c ${CMAKE_CURRENT_SOURCE_DIR}/exec.c
        ${CMAKE_CURRENT_SOURCE_DIR}/signals.c ${CMAKE_CURRENT_SOURCE_DIR}/groups.c
        ${CMAKE_CURRENT_SOURCE_DIR}/races.c ${CMAKE_CURRENT_SOURCE_DIR}/locks.c
        ${CMAKE_CURRENT_SOURCE_DIR}/frames.c ${CMAKE_CURRENT_SOURCE_DIR}/code.c
        ${CMAKE_CURRENT_SOURCE_DIR}/pages.c ${CMAKE_CURRENT_SOURCE_DIR}/copies.c
        ${CMAKE_CURRENT_SOURCE_DIR}/threads.c)
    set(LINUX_HELLO_DEPS ${LINUX_HELLO_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/files.h
        ${CMAKE_CURRENT_SOURCE_DIR}/programs.h ${CMAKE_CURRENT_SOURCE_DIR}/threads.h
        ${CMAKE_CURRENT_SOURCE_DIR}/exec.h ${CMAKE_CURRENT_SOURCE_DIR}/signals.h
        ${CMAKE_CURRENT_SOURCE_DIR}/races.h ${CMAKE_CURRENT_SOURCE_DIR}/locks.h ${CMAKE_CURRENT_SOURCE_DIR}/frames.h
        ${CMAKE_CURRENT_SOURCE_DIR}/code.h ${CMAKE_CURRENT_SOURCE_DIR}/pages.h ${CMAKE_CURRENT_SOURCE_DIR}/groups.h
        ${CMAKE_CURRENT_SOURCE_DIR}/copies.h)
endif()
set(LINUX_HELLO ${CMAKE_CURRENT_BINARY_DIR}/linux_hello)
if(LINUX_CPU STREQUAL "RISCV-64")
    add_custom_command(
        OUTPUT ${LINUX_HELLO}
        COMMAND ${BHARAT_LINUX_PROGRAM_CC} ${LINUX_CC_FLAGS} -pthread -O2 -Wall -Wextra -Werror -s
                ${LINUX_HELLO_SOURCES} -o ${LINUX_HELLO}
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tools/bench/riscv_linux_toolchain.py
                inspect
                --binary ${LINUX_HELLO}
                --compiler ${BHARAT_LINUX_PROGRAM_CC}
                --readelf ${BHARAT_RISCV64_READELF}
                --objdump ${BHARAT_RISCV64_OBJDUMP}
        DEPENDS ${LINUX_HELLO_DEPS}
        COMMENT "Building and validating scalar Linux hello"
        VERBATIM)
else()
    add_custom_command(
        OUTPUT ${LINUX_HELLO}
        COMMAND ${BHARAT_LINUX_PROGRAM_CC} ${LINUX_CC_FLAGS} -pthread -O2 -Wall -Wextra -Werror -s
                ${LINUX_HELLO_SOURCES} -o ${LINUX_HELLO}
        DEPENDS ${LINUX_HELLO_DEPS}
        COMMENT "Building the Linux program linux_hello"
        VERBATIM)
endif()
add_custom_target(linux_hello_program ALL DEPENDS ${LINUX_HELLO})
