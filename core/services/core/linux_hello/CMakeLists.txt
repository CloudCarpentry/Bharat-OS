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
    # Ubuntu 24.04's GCC 13 cross compiler and static libc avoid RISC-V vector
    # instructions. Newer toolchains can define __riscv_vector and may pull
    # vector routines into static libc even with -march=rv64gc, which the
    # current userspace does not enable. Probe candidates and select the first
    # verified non-vector compiler with a static libc; the mandatory
    # __riscv_vector check below is retained.
    set(LINUX_CC_NAMES
        riscv64-linux-gnu-gcc-13
        riscv64-linux-gnu-gcc-12
        riscv64-linux-gnu-gcc-14
        riscv64-linux-gnu-gcc-11
        riscv64-linux-gnu-gcc)
    set(LINUX_CC_PACKAGE "gcc-13-riscv64-linux-gnu libc6-dev-riscv64-cross (Ubuntu 24.04) or gcc-riscv64-linux-gnu with a compatible non-vector static libc")
    set(LINUX_CC_FLAGS -static -march=rv64gc -mabi=lp64d) # Ubuntu 24.04 has no static-pie start files for it
else()
    message(FATAL_ERROR "Linux programs do not run on ${LINUX_CPU} yet")
endif()

function(_bharat_linux_program_cc_usable cc out_var)
    set(${out_var} FALSE PARENT_SCOPE)
    if(NOT cc)
        return()
    endif()
    # The static C library must exist for this compiler, and a RISC-V toolchain
    # must not define __riscv_vector. The vector check is mandatory.
    execute_process(COMMAND "${cc}" -print-file-name=libc.a
                    OUTPUT_VARIABLE _libc_a OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE _libc_rc ERROR_QUIET)
    if(NOT _libc_rc EQUAL 0 OR NOT EXISTS "${_libc_a}")
        return()
    endif()
    if(LINUX_CPU STREQUAL "RISCV-64")
        execute_process(COMMAND "${cc}" -dM -E -x c /dev/null
                        OUTPUT_VARIABLE _macros RESULT_VARIABLE _macro_rc
                        ERROR_QUIET)
        if(NOT _macro_rc EQUAL 0)
            return()
        endif()
        if(_macros MATCHES "__riscv_vector")
            message(STATUS "${cc} and its static libc define __riscv_vector; skipping it (Ubuntu 24.04 has a compatible compiler)")
            return()
        endif()
    endif()
    set(${out_var} TRUE PARENT_SCOPE)
endfunction()

set(_bharat_explicit_cc "${BHARAT_LINUX_PROGRAM_CC}")
if(LINUX_CPU STREQUAL "RISCV-64" AND NOT _bharat_explicit_cc AND BHARAT_RISCV64_LINUX_CC)
    set(_bharat_explicit_cc "${BHARAT_RISCV64_LINUX_CC}")
endif()
if(_bharat_explicit_cc)
    _bharat_linux_program_cc_usable("${_bharat_explicit_cc}" _usable)
    if(NOT _usable)
        message(FATAL_ERROR "${_bharat_explicit_cc} cannot build ${LINUX_CPU} Linux programs: missing static libc or (for RISC-V 64) it and its C library define __riscv_vector and use vector instructions, which the kernel does not turn on for programs yet. Use the Ubuntu 24.04 non-vector toolchain.")
    endif()
    set(BHARAT_LINUX_PROGRAM_CC "${_bharat_explicit_cc}" CACHE FILEPATH
        "C compiler for Linux programs of the target CPU, with a static C library" FORCE)
else()
    set(_bharat_selected_cc "")
    foreach(_candidate IN LISTS LINUX_CC_NAMES)
        unset(_found_cc CACHE)
        find_program(_found_cc NAMES ${_candidate})
        if(_found_cc)
            _bharat_linux_program_cc_usable("${_found_cc}" _usable)
            if(_usable)
                set(_bharat_selected_cc "${_found_cc}")
                break()
            endif()
        endif()
    endforeach()
    if(NOT _bharat_selected_cc)
        message(FATAL_ERROR "BHARAT_ENABLE_COMPAT_LINUX needs gcc for ${LINUX_CPU} Linux and a compatible static C library (Ubuntu: ${LINUX_CC_PACKAGE}); for RISC-V 64 the compiler and static libc must not define __riscv_vector. Use the Ubuntu 24.04 non-vector toolchain.")
    endif()
    set(BHARAT_LINUX_PROGRAM_CC "${_bharat_selected_cc}" CACHE FILEPATH
        "C compiler for Linux programs of the target CPU, with a static C library" FORCE)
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
        ${CMAKE_CURRENT_SOURCE_DIR}/races.c ${CMAKE_CURRENT_SOURCE_DIR}/locks.c ${CMAKE_CURRENT_SOURCE_DIR}/schedule.c
        ${CMAKE_CURRENT_SOURCE_DIR}/frames.c ${CMAKE_CURRENT_SOURCE_DIR}/code.c
        ${CMAKE_CURRENT_SOURCE_DIR}/pages.c ${CMAKE_CURRENT_SOURCE_DIR}/copies.c
        ${CMAKE_CURRENT_SOURCE_DIR}/threads.c)
    set(LINUX_HELLO_DEPS ${LINUX_HELLO_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/files.h
        ${CMAKE_CURRENT_SOURCE_DIR}/programs.h ${CMAKE_CURRENT_SOURCE_DIR}/threads.h
        ${CMAKE_CURRENT_SOURCE_DIR}/exec.h ${CMAKE_CURRENT_SOURCE_DIR}/signals.h
        ${CMAKE_CURRENT_SOURCE_DIR}/races.h ${CMAKE_CURRENT_SOURCE_DIR}/locks.h ${CMAKE_CURRENT_SOURCE_DIR}/schedule.h ${CMAKE_CURRENT_SOURCE_DIR}/frames.h
        ${CMAKE_CURRENT_SOURCE_DIR}/code.h ${CMAKE_CURRENT_SOURCE_DIR}/pages.h ${CMAKE_CURRENT_SOURCE_DIR}/groups.h
        ${CMAKE_CURRENT_SOURCE_DIR}/copies.h)
endif()
# init gives none of them a time budget, so none may have a real-time priority
if(BHARAT_SCHED_BUDGET_REQUIRED)
    list(APPEND LINUX_CC_FLAGS -DBH_BUDGET_REQUIRED=1)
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
