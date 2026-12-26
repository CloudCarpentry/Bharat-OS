cmake_minimum_required(VERSION 3.20)

# The C library of native programs. Part of Bharat-OS, or on its own for tests on Linux.
set(BHARATLIBC_IS_TOP_LEVEL OFF)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(BHARATLIBC_IS_TOP_LEVEL ON)
    project(BharatLibC C)
    set(CMAKE_C_STANDARD 11)
endif()

# ---------------------------------------------------------
# Options
# ---------------------------------------------------------
set(BHARATLIBC_BACKEND HOST CACHE STRING "HOST: runs on Linux, for tests. BHARAT: for native programs.")
set(BHARATLIBC_PROFILE host_test CACHE STRING "Name of a file in profiles/")
set(BHARATLIBC_MEMORY_MODEL "" CACHE STRING "MMU_FULL, MMU_LITE or MPU instead of what the profile says")
set(BHARATLIBC_ARCH "" CACHE STRING "x86_64, arm64, riscv64, arm32 or riscv32 instead of the one of the compiler")
set(BHARATLIBC_UAPI_ROOT "" CACHE STRING "Include directories of the Bharat-OS UAPI, for the BHARAT backend")
option(BHARATLIBC_BUILD_TESTS "Build the tests, which run on Linux" OFF)
option(BHARATLIBC_ENABLE_META_TESTS "Also check headers, contracts and whether the library builds elsewhere" ON)

if(NOT BHARATLIBC_BACKEND MATCHES "^(HOST|BHARAT)$")
    message(FATAL_ERROR "BHARATLIBC_BACKEND must be HOST or BHARAT, not '${BHARATLIBC_BACKEND}'")
endif()

# ---------------------------------------------------------
# config.h, from the profile
# ---------------------------------------------------------
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" version)
string(STRIP "${version}" version)

set(profile_file "${CMAKE_CURRENT_SOURCE_DIR}/profiles/${BHARATLIBC_PROFILE}.yaml")
if(NOT EXISTS "${profile_file}")
    message(FATAL_ERROR "BHARATLIBC_PROFILE '${BHARATLIBC_PROFILE}' has no file in profiles/")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${profile_file}")
file(STRINGS "${profile_file}" profile_lines REGEX "^ *[a-z_]+: *[^ ]")
foreach(line IN LISTS profile_lines)
    string(REGEX MATCH "([a-z_]+): *(.*)$" line "${line}")
    set(profile_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
endforeach()
if(BHARATLIBC_MEMORY_MODEL)
    set(profile_memory_model "${BHARATLIBC_MEMORY_MODEL}")
endif()
if(NOT profile_memory_model MATCHES "^(MMU_FULL|MMU_LITE|MPU)$")
    message(FATAL_ERROR "Unknown memory model '${profile_memory_model}' of BharatLibC")
endif()

set(arch "${BHARATLIBC_ARCH}")
if(NOT arch)
    set(arch "${CMAKE_SYSTEM_PROCESSOR}")
    if(arch STREQUAL "aarch64")
        set(arch arm64)
    endif()
endif()

string(TOUPPER "${arch}" arch_upper)
string(TOUPPER "${BHARATLIBC_PROFILE}" profile_upper)
set(BH_LIBC_ARCH_${arch_upper} 1)
set(BH_LIBC_MEMORY_${profile_memory_model} 1)
set(BH_LIBC_EXECUTION_${profile_execution_profile} 1)
set(BH_LIBC_PROFILE_${profile_upper} 1)
set(BH_LIBC_HAS_DYNAMIC_ALLOCATION ${profile_dynamic_allocation})
set(BH_LIBC_HAS_FLOAT_PRINTF ${profile_float_printf})
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
configure_file(include/bharat/libc/config.h.in "${generated}/bharat/libc/config.h")

# ---------------------------------------------------------
# Library
# ---------------------------------------------------------
function(bharatlibc_add_library name backend)
    add_library(${name} STATIC
        src/bsys/backend_dispatch.c
        src/bsys/runtime_caps.c
        src/core/assert.c
        src/core/ctype.c
        src/core/errno.c
        src/core/info.c
        src/core/memory.c
        src/core/memory_arch.c
        src/core/strdup.c
        src/core/strerror.c
        src/core/string.c
        src/heap/fixed_arena.c
        src/heap/heap.c
        src/heap/malloc.c
        src/posix/phase_a.c
        src/stdio/format.c
        src/stdio/stdio.c
        src/stdlib/exit.c
        src/stdlib/number.c
        src/stdlib/sort.c
    )
    # BEFORE: these headers and not those of a system
    target_include_directories(${name} BEFORE PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/standard>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${generated}>
        $<INSTALL_INTERFACE:include/standard>
        $<INSTALL_INTERFACE:include>)
    target_compile_definitions(${name} PRIVATE
        BH_LIBC_VERSION="${version}"
        BH_LIBC_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
        BH_LIBC_TARGET_ARCH="${arch}"
        BH_LIBC_PROFILE_NAME="${BHARATLIBC_PROFILE}"
        BH_LIBC_MEMORY_MODEL="${profile_memory_model}"
        BH_LIBC_EXECUTION_PROFILE="${profile_execution_profile}"
        BH_LIBC_DEVICE_PROFILE="${profile_device_profile}"
        BH_LIBC_PERSONALITY="${profile_personality}")
    # The compiler must not turn the loop in memcpy() into a call of memcpy()
    target_compile_options(${name} PRIVATE -Wall -Wextra -fno-builtin)

    if(backend STREQUAL "HOST")
        # A program on Linux already has a malloc() and a printf()
        target_compile_options(${name} PUBLIC "SHELL:-include bharat/libc/host_names.h")
        add_library(${name}_backend OBJECT src/backends/host/host_backend.c)
        target_include_directories(${name}_backend PRIVATE include)
        target_sources(${name} PRIVATE $<TARGET_OBJECTS:${name}_backend>)
    else()
        target_sources(${name} PRIVATE src/backends/bharat/bharat_backend.c)
        target_include_directories(${name} PRIVATE ${BHARATLIBC_UAPI_ROOT})
    endif()
endfunction()

bharatlibc_add_library(bharatlibc ${BHARATLIBC_BACKEND})
set_target_properties(bharatlibc PROPERTIES EXPORT_NAME C)
add_library(BharatLibC::C ALIAS bharatlibc)

# ---------------------------------------------------------
# Installation
# ---------------------------------------------------------
if(BHARATLIBC_IS_TOP_LEVEL)
    set(package lib/cmake/BharatLibC)
    install(TARGETS bharatlibc EXPORT BharatLibC DESTINATION lib)
    install(DIRECTORY include/ "${generated}/" DESTINATION include FILES_MATCHING PATTERN "*.h")
    install(EXPORT BharatLibC NAMESPACE BharatLibC:: FILE BharatLibCConfig.cmake DESTINATION ${package})
endif()

# ---------------------------------------------------------
# Tests
# ---------------------------------------------------------
if(BHARATLIBC_BUILD_TESTS)
    if(BHARATLIBC_IS_TOP_LEVEL)
        enable_testing()
    endif()
    if(BHARATLIBC_BACKEND STREQUAL "HOST")
        add_library(bharatlibc_host ALIAS bharatlibc)
    else()
        bharatlibc_add_library(bharatlibc_host HOST)
    endif()
    add_subdirectory(tests)
endif()
