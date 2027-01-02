cmake_minimum_required(VERSION 3.20)
project(BharatOS VERSION 0.8.0 LANGUAGES C ASM)

# Build type selects compiler instrumentation only. Product behavior is selected
# independently by the target/profile cache variables recorded below.
string(TOUPPER "${CMAKE_BUILD_TYPE}" BHARAT_BUILD_INSTRUMENTATION)
if(BHARAT_BUILD_INSTRUMENTATION STREQUAL "RELWITHDEBINFO")
    set(BHARAT_BUILD_SYMBOLS ON)
    set(BHARAT_BUILD_OPTIMIZATION "OPTIMIZED")
    set(BHARAT_BUILD_ASSERTIONS OFF)
elseif(BHARAT_BUILD_INSTRUMENTATION STREQUAL "RELEASE")
    set(BHARAT_BUILD_SYMBOLS OFF)
    set(BHARAT_BUILD_OPTIMIZATION "OPTIMIZED")
    set(BHARAT_BUILD_ASSERTIONS OFF)
elseif(BHARAT_BUILD_INSTRUMENTATION STREQUAL "DEBUG")
    set(BHARAT_BUILD_SYMBOLS ON)
    set(BHARAT_BUILD_OPTIMIZATION "UNOPTIMIZED")
    set(BHARAT_BUILD_ASSERTIONS ON)
else()
    message(FATAL_ERROR
        "CMAKE_BUILD_TYPE must select DEBUG, RELWITHDEBINFO, or RELEASE instrumentation")
endif()

enable_testing()

set(BHARAT_CMAKE_ROOT "${CMAKE_SOURCE_DIR}/delivery/cmake")
if(NOT EXISTS "${BHARAT_CMAKE_ROOT}")
    message(FATAL_ERROR "Missing canonical CMake root: ${BHARAT_CMAKE_ROOT}")
endif()

# Make the modules directory visible to CMake
list(APPEND CMAKE_MODULE_PATH "${BHARAT_CMAKE_ROOT}/modules")

# Load Common Build Policies
include(BharatCommon)
include(BharatProfiles)
include(BharatPersonality)
include(BharatComponentPolicy)
option(BHARAT_ENABLE_DMA_MAP "Enable DMA map APIs" ON)
option(BHARAT_BOOT_GUI "Enable boot-time GUI handoff metadata" ON)
include(BharatIOPolicy)
include(${BHARAT_CMAKE_ROOT}/BharatConstraints.cmake)

set(BHARAT_USERSPACE_RUNTIME_MODEL "FULL" CACHE STRING
    "Root userspace lifecycle model (DIRECT, STATIC, LIGHT, FULL)")
set_property(CACHE BHARAT_USERSPACE_RUNTIME_MODEL PROPERTY STRINGS DIRECT STATIC LIGHT FULL)
string(TOUPPER "${BHARAT_USERSPACE_RUNTIME_MODEL}" BHARAT_USERSPACE_RUNTIME_MODEL)
if(NOT BHARAT_USERSPACE_RUNTIME_MODEL MATCHES "^(DIRECT|STATIC|LIGHT|FULL)$")
    message(FATAL_ERROR "Invalid BHARAT_USERSPACE_RUNTIME_MODEL='${BHARAT_USERSPACE_RUNTIME_MODEL}'")
endif()
set(_BHARAT_RUNTIME_MODELS DIRECT STATIC LIGHT FULL)
list(FIND _BHARAT_RUNTIME_MODELS "${BHARAT_USERSPACE_RUNTIME_MODEL}" BHARAT_USERSPACE_RUNTIME_MODEL_ID)

# Versioning Identity System: Generate and load from manifest
set(BHARAT_MANIFEST_CANDIDATES
    "${CMAKE_SOURCE_DIR}/delivery/release/manifest/os-release.json"
    "${CMAKE_SOURCE_DIR}/release/manifest/os-release.json"
)
set(BHARAT_MANIFEST_JSON "")
foreach(_manifest_path IN LISTS BHARAT_MANIFEST_CANDIDATES)
    if(EXISTS "${_manifest_path}")
        set(BHARAT_MANIFEST_JSON "${_manifest_path}")
        if(_manifest_path MATCHES "/release/manifest/os-release.json$"
           AND NOT _manifest_path MATCHES "/delivery/release/manifest/os-release.json$")
            message(WARNING "[migration-warning] Using legacy manifest path: ${_manifest_path}")
        endif()
        break()
    endif()
endforeach()
if(NOT BHARAT_MANIFEST_JSON)
    message(FATAL_ERROR "No os-release manifest found in delivery/release/manifest or release/manifest")
endif()
set(BHARAT_GEN_SCRIPT "${CMAKE_SOURCE_DIR}/tools/gen_manifest.py")
set(BHARAT_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
set(BHARAT_GEN_INCLUDE_DIR "${BHARAT_GEN_DIR}/include")

file(MAKE_DIRECTORY "${BHARAT_GEN_DIR}")
file(MAKE_DIRECTORY "${BHARAT_GEN_INCLUDE_DIR}/bharat")

# Process static IDL generation explicitly early to guarantee header availability
set(BHARAT_IDL_GEN_SCRIPT "${CMAKE_SOURCE_DIR}/tools/bidl/bidlc.py")
set(BHARAT_IDL_ROOT_CANDIDATES
    "${CMAKE_SOURCE_DIR}/interface/idl"
    "${CMAKE_SOURCE_DIR}/idl"
)
set(BHARAT_IDL_ROOT "")
foreach(_idl_root IN LISTS BHARAT_IDL_ROOT_CANDIDATES)
    if(EXISTS "${_idl_root}")
        set(BHARAT_IDL_ROOT "${_idl_root}")
        if(_idl_root MATCHES "/idl$" AND NOT _idl_root MATCHES "/interface/idl$")
            message(WARNING "[migration-warning] Using legacy IDL root: ${_idl_root}")
        endif()
        break()
    endif()
endforeach()
if(NOT BHARAT_IDL_ROOT)
    message(FATAL_ERROR "No IDL root found in interface/idl or idl")
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Generate syscall ABI headers
message(STATUS "Generating Syscall ABI headers...")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/abi/syscall_abi.py"
            "--generate"
            "--output-inc" "${CMAKE_BINARY_DIR}/generated/personalities/native/native_syscall_table.inc"
            "--output-def" "${CMAKE_BINARY_DIR}/generated/include/bharat/uapi/syscall/generated/table.def"
            "--output-numbers" "${CMAKE_BINARY_DIR}/generated/include/bharat/uapi/syscall/generated/numbers.h"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE SYSCALL_GEN_RESULT
)
if(NOT SYSCALL_GEN_RESULT EQUAL 0)
    message(FATAL_ERROR "Failed to generate Syscall ABI headers: ${SYSCALL_GEN_RESULT}")
endif()

# Generate monitor service IDL
execute_process(
    COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=${CMAKE_SOURCE_DIR} "${Python3_EXECUTABLE}" "${BHARAT_IDL_GEN_SCRIPT}"
            "${BHARAT_IDL_ROOT}/monitor_v1.bidl"
            "${BHARAT_GEN_INCLUDE_DIR}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE IDL_MONITOR_RESULT
)
if(NOT IDL_MONITOR_RESULT EQUAL 0)
    message(WARNING "Failed to generate monitor IDL. Build may fail if headers are missing.")
endif()

# Generate cap service IDL
execute_process(
    COMMAND ${CMAKE_COMMAND} -E env PYTHONPATH=${CMAKE_SOURCE_DIR} "${Python3_EXECUTABLE}" "${BHARAT_IDL_GEN_SCRIPT}"
            "${BHARAT_IDL_ROOT}/cap_v1.bidl"
            "${BHARAT_GEN_INCLUDE_DIR}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE IDL_CAP_RESULT
)
if(NOT IDL_CAP_RESULT EQUAL 0)
    message(WARNING "Failed to generate cap IDL. Build may fail if headers are missing.")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)

execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${BHARAT_GEN_SCRIPT}"
            "${BHARAT_MANIFEST_JSON}"
            "${BHARAT_GEN_DIR}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    RESULT_VARIABLE BHARAT_GEN_RESULT
)

if(NOT BHARAT_GEN_RESULT EQUAL 0)
    message(FATAL_ERROR "gen_manifest.py failed with code ${BHARAT_GEN_RESULT}")
endif()

include("${BHARAT_GEN_DIR}/BharatVersion.cmake")

# Provide an interface target so components can inherit generated includes safely
add_library(bharat_generated_includes INTERFACE)
target_include_directories(bharat_generated_includes INTERFACE "${BHARAT_GEN_INCLUDE_DIR}" "${CMAKE_BINARY_DIR}/generated")

# Architecture selection
bharat_set_arch_defaults()
bharat_apply_arch_flags()

# Device Profile
set(BHARAT_DEVICE_PROFILE "DESKTOP" CACHE STRING "Target device profile (DESKTOP, MOBILE, EDGE, DATACENTER, NETWORK_APPLIANCE, DRONE, ROBOT, RTOS, AUTOMOTIVE_ECU, AUTOMOTIVE_INFOTAINMENT)")
set_property(CACHE BHARAT_DEVICE_PROFILE PROPERTY STRINGS DESKTOP MOBILE EDGE DATACENTER NETWORK_APPLIANCE DRONE ROBOT RTOS AUTOMOTIVE_ECU AUTOMOTIVE_INFOTAINMENT)

# Personality Profile
set(BHARAT_PERSONALITY_PROFILE "NATIVE" CACHE STRING "Target personality profile (NATIVE, LINUX, ANDROID, WINDOWS, MAC)")
set_property(CACHE BHARAT_PERSONALITY_PROFILE PROPERTY STRINGS NATIVE LINUX ANDROID WINDOWS MAC)

option(BHARAT_ENABLE_PERSONALITIES "Enable personality framework" ON)
option(BHARAT_ENABLE_COMPAT_LINUX "Enable Linux compatibility personality" OFF)
option(BHARAT_ENABLE_COMPAT_ANDROID "Enable Android compatibility personality" OFF)
option(BHARAT_ENABLE_LEGACY_CAP_TESTS
    "Allow generation-zero capability handles (compatibility tests only)" OFF)

# Staging / Experimental Components
option(BHARAT_BUILD_STAGING "Build staging/ experimental modules" OFF)
option(BHARAT_ENABLE_BENCHMARKS "Enable deterministic benchmark telemetry" OFF)
option(BHARAT_ENABLE_NATIVE_AI_DEMO "Enable optional native Bharat-OS AI inference demo" OFF)

# Default Init Profile
set(BHARAT_DEFAULT_INIT_PROFILE "DESKTOP" CACHE STRING "Target default init profile (TINY, SMALL, EMBEDDED_RICH, MOBILE, DESKTOP, DRONE, AUTOMOTIVE)")
set_property(CACHE BHARAT_DEFAULT_INIT_PROFILE PROPERTY STRINGS TINY SMALL EMBEDDED_RICH MOBILE DESKTOP DRONE AUTOMOTIVE)

# Board selection metadata (provided by build scripts or manual configure)
set(BHARAT_TARGET_BOARD "" CACHE STRING "Target board identifier (e.g., qemu-virt-riscv64, shakti-c)")

# ISA Extensions
set(BHARAT_ISA_BASELINE "" CACHE STRING "Target ISA baseline (e.g., x86_64_v2, rv64gc)")
set(BHARAT_ISA_FEATURES "" CACHE STRING "Target ISA features as a semicolon-separated list (e.g., avx2;fma;aes or v;zba;zbb)")

# Hardware Accelerators
set(BHARAT_ACCELERATOR_CLASSES "" CACHE STRING "Target accelerator classes as a semicolon-separated list (e.g., gpu;npu;dsp;crypto;vpu)")

# Execution Mode Framework Integration
set(BHARAT_EXECUTION_MODE_MODULE "${BHARAT_CMAKE_ROOT}/BharatExecutionMode.cmake")
if(EXISTS "${BHARAT_EXECUTION_MODE_MODULE}")
    include("${BHARAT_EXECUTION_MODE_MODULE}")
else()
    message(WARNING "Optional execution mode module not found: ${BHARAT_EXECUTION_MODE_MODULE}. Continuing with in-tree defaults.")
endif()

# Memory Capability Options
option(BHARAT_ENABLE_MMU "Enable MMU support" ON)
option(BHARAT_ENABLE_MPU "Enable MPU support" OFF)
option(BHARAT_ENABLE_ADVANCED_VM "Enable advanced virtual memory" ON)
option(BHARAT_ENABLE_IOMMU "Enable IOMMU support" OFF)
option(BHARAT_ENABLE_DMA_MAP "Enable DMA map APIs" ON)
option(BHARAT_ENABLE_COW "Enable Copy-On-Write" ON)
option(BHARAT_ENABLE_DEMAND_PAGING "Enable demand paging" ON)
option(BHARAT_ENABLE_SHARED_MEMORY "Enable shared memory" ON)
option(BHARAT_ENABLE_NUMA "Enable NUMA support" OFF)
option(BHARAT_ENABLE_ALLOC_CLASSES "Enable memory allocation classes" ON)
option(BHARAT_ENABLE_MEMORY_STATS "Enable memory statistics" ON)
option(BHARAT_SMP_FAULT_TEST "Stop one CPU on purpose after boot (test images only)" OFF)
option(BHARAT_ENABLE_WATCHDOG "Let the first program arm a watchdog that restarts the machine" OFF)
option(BHARAT_ENABLE_HW_WATCHDOG "Drivers for watchdog devices" OFF)
option(BHARAT_ENABLE_SW_WATCHDOG "Virtual watchdog from a kernel timer, for machines without a device" OFF)
option(BHARAT_ENABLE_SERVICE_SUPERVISION "rt-supervisor watches, restarts and gives up programs" OFF)
option(BHARAT_WATCHDOG_STALL_TEST "Hang on purpose after the watchdog is armed (test images only)" OFF)
if(BHARAT_ENABLE_WATCHDOG AND NOT BHARAT_ENABLE_HW_WATCHDOG AND NOT BHARAT_ENABLE_SW_WATCHDOG)
    message(FATAL_ERROR "BHARAT_ENABLE_WATCHDOG needs BHARAT_ENABLE_HW_WATCHDOG or BHARAT_ENABLE_SW_WATCHDOG")
endif()
if(NOT BHARAT_ENABLE_WATCHDOG AND
   (BHARAT_ENABLE_HW_WATCHDOG OR BHARAT_ENABLE_SW_WATCHDOG OR BHARAT_WATCHDOG_STALL_TEST))
    message(FATAL_ERROR "A watchdog switch is on, but BHARAT_ENABLE_WATCHDOG is off")
endif()
option(BHARAT_SMP_BENCHMARK "Measure operations between CPUs after boot (benchmark images only)" OFF)
option(BHARAT_RESPONSE_BENCHMARK "Measure how soon real-time programs run, and how long the kernel keeps them waiting (benchmark images only)" OFF)
set(BHARAT_RESPONSE_LOAD_CPUS 15 CACHE STRING "Where BHARAT_RESPONSE_BENCHMARK runs ordinary programs: one bit for each CPU")
set(BHARAT_RESPONSE_LOAD_KIB 64 CACHE STRING "How much memory each of them takes and gives back at a time")
if(BHARAT_RESPONSE_BENCHMARK)
    # Everywhere, because every user of spinlock.h has to call the recorder
    add_compile_definitions(BHARAT_RESPONSE_BENCHMARK=1
        BHARAT_RESPONSE_LOAD_CPUS=${BHARAT_RESPONSE_LOAD_CPUS}U
        BHARAT_RESPONSE_LOAD_KIB=${BHARAT_RESPONSE_LOAD_KIB}U)
    include_directories(${CMAKE_SOURCE_DIR}/quality/benchmarks/kernel)
endif()
option(BHARAT_LINUX_BENCHMARK "Run Linux personality syscall benchmark instead of linux_hello (benchmark images only)" OFF)

# Kernel heap backend is an explicit memory capability.  AUTO is only a
# profile resolver; kernel code consumes exactly one generated selector.
set(BHARAT_KMEM_ALLOCATOR "AUTO" CACHE STRING
    "Kernel heap allocator (AUTO, SLAB, SLUB, SLOB, RT_POOL, RT_POOL_STRICT)")
set_property(CACHE BHARAT_KMEM_ALLOCATOR PROPERTY STRINGS AUTO SLAB SLUB SLOB RT_POOL RT_POOL_STRICT)
string(TOUPPER "${BHARAT_KMEM_ALLOCATOR}" BHARAT_KMEM_ALLOCATOR)
if(BHARAT_KMEM_ALLOCATOR STREQUAL "AUTO")
    # Until each advanced backend passes its qualification contract, preserve
    # the existing SLAB implementation for every profile.  In particular, RT
    # must never silently resolve to the latency-unbounded SLOB backend.
    set(BHARAT_KMEM_ALLOCATOR_RESOLVED "SLAB")
elseif(BHARAT_KMEM_ALLOCATOR MATCHES "^(SLUB|SLOB)$")
    message(FATAL_ERROR "BHARAT_KMEM_ALLOCATOR=${BHARAT_KMEM_ALLOCATOR} is not implemented (ADR-023). Use SLAB, RT_POOL or RT_POOL_STRICT.")
elseif(BHARAT_KMEM_ALLOCATOR STREQUAL "RT_POOL_STRICT")
    # The same backend, but a real-time thread gets a reserved object or nothing.
    set(BHARAT_KMEM_ALLOCATOR_RESOLVED "RT_POOL")
    set(BHARAT_KMEM_RT_STRICT 1)
elseif(BHARAT_KMEM_ALLOCATOR MATCHES "^(SLAB|RT_POOL)$")
    set(BHARAT_KMEM_ALLOCATOR_RESOLVED "${BHARAT_KMEM_ALLOCATOR}")
else()
    message(FATAL_ERROR "Invalid BHARAT_KMEM_ALLOCATOR='${BHARAT_KMEM_ALLOCATOR}'")
endif()
message(STATUS "Kernel heap allocator: ${BHARAT_KMEM_ALLOCATOR_RESOLVED} (${BHARAT_KMEM_ALLOCATOR})")

# What each CPU reserves for real-time threads: how many objects of 32, 64, 128, 256, 512, 1024,
# 2048 and 4096 bytes. "/" separates CPUs: the first group is for CPU 0, the next for CPU 1, and
# the last also for all further CPUs. A size gets 1, 2, 4 ... whole pages, and all objects in them.
set(BHARAT_KMEM_RT_OBJECTS "AUTO" CACHE STRING
    "Reserved objects for each CPU (AUTO, or eight numbers 0..256 such as 128,64,32,16,8,8,4,4 with / between CPUs)")
option(BHARAT_KMEM_RT_REPORT "Print how many reserved objects are used (to choose the sizes, not for products)" OFF)
if(NOT BHARAT_KMEM_ALLOCATOR_RESOLVED STREQUAL "RT_POOL"
   AND (BHARAT_KMEM_RT_REPORT OR NOT BHARAT_KMEM_RT_OBJECTS STREQUAL "AUTO"))
    message(FATAL_ERROR "BHARAT_KMEM_RT_OBJECTS and BHARAT_KMEM_RT_REPORT need BHARAT_KMEM_ALLOCATOR=RT_POOL or RT_POOL_STRICT")
endif()
set(_bharat_rt_objects "${BHARAT_KMEM_RT_OBJECTS}")
if(_bharat_rt_objects STREQUAL "AUTO")
    set(_bharat_rt_objects "128,64,32,16,8,8,4,4")
endif()
if(NOT _bharat_rt_objects MATCHES "^[0-9,/]+$" OR _bharat_rt_objects MATCHES "^/|//|/$")
    message(FATAL_ERROR "BHARAT_KMEM_RT_OBJECTS must be AUTO or groups of eight numbers (got '${BHARAT_KMEM_RT_OBJECTS}')")
endif()
string(REPLACE "/" ";" _bharat_rt_groups "${_bharat_rt_objects}")
list(LENGTH _bharat_rt_groups BHARAT_KMEM_RT_GROUPS_RESOLVED)
if(BHARAT_KMEM_RT_GROUPS_RESOLVED GREATER 32)
    message(FATAL_ERROR "BHARAT_KMEM_RT_OBJECTS has groups for more than 32 CPUs")
endif()
set(BHARAT_KMEM_RT_OBJECTS_RESOLVED "")
set(_bharat_rt_most 32)
set(_bharat_rt_kib "")
foreach(_group IN LISTS _bharat_rt_groups)
    if(NOT _group MATCHES "^(0|[1-9][0-9]*)(,(0|[1-9][0-9]*))*$")
        message(FATAL_ERROR "BHARAT_KMEM_RT_OBJECTS: '${_group}' is not a list of numbers")
    endif()
    string(REPLACE "," ";" _counts "${_group}")
    list(LENGTH _counts _count_of_sizes)
    if(NOT _count_of_sizes EQUAL 8)
        message(FATAL_ERROR "BHARAT_KMEM_RT_OBJECTS: '${_group}' must have eight numbers, for 32 to 4096 bytes")
    endif()
    set(_size 32)
    set(_pages_of_cpu 0)
    set(_rounded "")
    foreach(_count IN LISTS _counts)
        if(_count GREATER 256)
            message(FATAL_ERROR "BHARAT_KMEM_RT_OBJECTS: at most 256 objects of a size (got ${_count})")
        endif()
        if(_count GREATER 0)
            set(_pages 1)
            math(EXPR _bytes "${_count} * ${_size}")
            while(_bytes GREATER 4096)
                math(EXPR _pages "${_pages} * 2")
                math(EXPR _bytes "(${_bytes} + 1) / 2")
            endwhile()
            math(EXPR _count "${_pages} * 4096 / ${_size}")
            math(EXPR _pages_of_cpu "${_pages_of_cpu} + ${_pages}")
        endif()
        if(_count GREATER _bharat_rt_most)
            set(_bharat_rt_most ${_count})
        endif()
        list(APPEND _rounded ${_count})
        math(EXPR _size "${_size} * 2")
    endforeach()
    list(JOIN _rounded ", " _rounded)
    string(APPEND BHARAT_KMEM_RT_OBJECTS_RESOLVED "{${_rounded}}, ")
    math(EXPR _kib "${_pages_of_cpu} * 4")
    list(APPEND _bharat_rt_kib ${_kib})
endforeach()
math(EXPR BHARAT_KMEM_RT_WORDS_RESOLVED "(${_bharat_rt_most} + 31) / 32")
if(BHARAT_KMEM_ALLOCATOR_RESOLVED STREQUAL "RT_POOL")
    message(STATUS "Reserved for real-time threads, KiB for each CPU from 0, the last also for further ones: ${_bharat_rt_kib}")
endif()

# Platform Firmware
set(BHARAT_PLATFORM_FIRMWARE "" CACHE STRING "Target platform firmware (e.g., ACPI, FDT)")

# Boot Hardware Profile
set(BHARAT_BOOT_HW_PROFILE "generic" CACHE STRING "Boot hardware profile (generic, desktop, server, vm, laptop, edge, rtos, automotive_ecu, automotive_infotainment)")
set_property(CACHE BHARAT_BOOT_HW_PROFILE PROPERTY STRINGS generic desktop server vm laptop edge rtos automotive_ecu automotive_infotainment)

# Memory Protection Model Validation
if(BHARAT_DEVICE_PROFILE MATCHES "AUTOMOTIVE|SAFETY|MEDICAL")
    if(NOT BHARAT_ENABLE_MMU AND NOT BHARAT_ENABLE_MPU)
        message(FATAL_ERROR "Profile ${BHARAT_DEVICE_PROFILE} requires at least MPU or MMU memory protection.")
    endif()
endif()

# IRQ dispatch profile
set(BHARAT_IRQ_DISPATCH_MODE "AUTO" CACHE STRING "IRQ dispatch mode (AUTO, GENERIC, MIXED, RT)")
set_property(CACHE BHARAT_IRQ_DISPATCH_MODE PROPERTY STRINGS AUTO GENERIC MIXED RT)

# Serial Console Configuration
set(BHARAT_ARCH_SERIAL_BASE "" CACHE STRING "Override default architecture serial base address")
if(BHARAT_ARCH_SERIAL_BASE)
    add_compile_definitions(BHARAT_ARCH_SERIAL_BASE=${BHARAT_ARCH_SERIAL_BASE})
endif()


# Profile-based Memory Capability Overrides
option(BHARAT_PROFILE_NONE "Trusted M-mode RT runtime without MMU/MPU/PMP isolation" OFF)
option(BHARAT_TRUSTED_RT_MODE "Explicit trusted static RT execution mode" OFF)
option(BHARAT_COMPACT_RT_PROFILE "Enable compact static capacities for sub-256K MCUs" OFF)

if(BHARAT_DEVICE_PROFILE STREQUAL "MICRO" OR BHARAT_TARGET_BOARD STREQUAL "aries_v3")
    set(BHARAT_ENABLE_ADVANCED_VM OFF CACHE BOOL "Enable advanced virtual memory" FORCE)
    set(BHARAT_ENABLE_COW OFF CACHE BOOL "Enable Copy-On-Write" FORCE)
    set(BHARAT_ENABLE_DEMAND_PAGING OFF CACHE BOOL "Enable demand paging" FORCE)
    set(BHARAT_ENABLE_SHARED_MEMORY OFF CACHE BOOL "Enable shared memory" FORCE)
    set(BHARAT_ENABLE_NUMA OFF CACHE BOOL "Enable NUMA support" FORCE)
    set(BHARAT_ENABLE_MEMORY_STATS OFF CACHE BOOL "Enable memory statistics" FORCE)
    set(BHARAT_ENABLE_IOMMU OFF CACHE BOOL "Enable IOMMU support" FORCE)
    set(BHARAT_PROFILE_MMU_FULL OFF CACHE BOOL "Full VM" FORCE)
    set(BHARAT_PROFILE_MMU_LITE OFF CACHE BOOL "MMU Lite" FORCE)
    set(BHARAT_PROFILE_MPU_ONLY OFF CACHE BOOL "MPU regions only" FORCE)
    set(BHARAT_PROFILE_NONE ON CACHE BOOL "Trusted M-mode RT runtime without MMU/MPU/PMP isolation" FORCE)
    set(BHARAT_ENABLE_MMU OFF CACHE BOOL "Enable MMU support" FORCE)
    set(BHARAT_ENABLE_MPU OFF CACHE BOOL "Enable MPU support" FORCE)
    set(BHARAT_TRUSTED_RT_MODE ON CACHE BOOL "Explicit trusted static RT execution mode" FORCE)
    set(BHARAT_COMPACT_RT_PROFILE ON CACHE BOOL "Enable compact static capacities for sub-256K MCUs" FORCE)
    set(BHARAT_PROFILE_MICRO ON CACHE BOOL "Micro profile" FORCE)
elseif(BHARAT_DEVICE_PROFILE STREQUAL "RTOS" OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE" OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT")
    # Tiny MPU/MMU-lite default profiles
    set(BHARAT_ENABLE_ADVANCED_VM OFF CACHE BOOL "Enable advanced virtual memory" FORCE)
    set(BHARAT_ENABLE_COW OFF CACHE BOOL "Enable Copy-On-Write" FORCE)
    set(BHARAT_ENABLE_DEMAND_PAGING OFF CACHE BOOL "Enable demand paging" FORCE)
    set(BHARAT_ENABLE_SHARED_MEMORY OFF CACHE BOOL "Enable shared memory" FORCE)
    set(BHARAT_ENABLE_NUMA OFF CACHE BOOL "Enable NUMA support" FORCE)
    set(BHARAT_ENABLE_MEMORY_STATS OFF CACHE BOOL "Enable memory statistics" FORCE)
    set(BHARAT_PROFILE_MMU_FULL OFF CACHE BOOL "Full VM" FORCE)
    if(ARCH STREQUAL "arm32" OR ARCH STREQUAL "riscv32")
        set(BHARAT_ENABLE_MMU OFF CACHE BOOL "Enable MMU support" FORCE)
        set(BHARAT_ENABLE_MPU ON CACHE BOOL "Enable MPU support" FORCE)
        set(BHARAT_PROFILE_MPU_ONLY ON CACHE BOOL "MPU regions only" FORCE)
        set(BHARAT_PROFILE_MMU_LITE OFF CACHE BOOL "MMU Lite" FORCE)
    else()
        set(BHARAT_ENABLE_MMU ON CACHE BOOL "Enable MMU support" FORCE)
        set(BHARAT_ENABLE_MPU OFF CACHE BOOL "Enable MPU support" FORCE)
        set(BHARAT_PROFILE_MMU_LITE ON CACHE BOOL "MMU Lite" FORCE)
        set(BHARAT_PROFILE_MPU_ONLY OFF CACHE BOOL "MPU regions only" FORCE)
    endif()
elseif(BHARAT_DEVICE_PROFILE STREQUAL "DATACENTER" OR BHARAT_DEVICE_PROFILE STREQUAL "CLOUD" OR BHARAT_DEVICE_PROFILE STREQUAL "SERVER")
    set(BHARAT_ENABLE_NUMA ON CACHE BOOL "Enable NUMA support" FORCE)
    set(BHARAT_ENABLE_IOMMU ON CACHE BOOL "Enable IOMMU support" FORCE)
    set(BHARAT_ENABLE_ADVANCED_VM ON CACHE BOOL "Enable advanced virtual memory" FORCE)
elseif(BHARAT_DEVICE_PROFILE STREQUAL "DESKTOP" OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE" OR BHARAT_DEVICE_PROFILE STREQUAL "LAPTOP" OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
    set(BHARAT_ENABLE_IOMMU ON CACHE BOOL "Enable IOMMU support" FORCE)
    set(BHARAT_ENABLE_ADVANCED_VM ON CACHE BOOL "Enable advanced virtual memory" FORCE)
endif()

# Enforce 32-bit architecture memory model guard:
# arm32 and riscv32 only support MMU-Lite or MPU-Only. MMU-Full is not supported.
if(ARCH STREQUAL "arm32" OR ARCH STREQUAL "riscv32")
    if(BHARAT_PROFILE_MMU_FULL)
        message(FATAL_ERROR "Architecture '${ARCH}' does not support BHARAT_PROFILE_MMU_FULL. Only MMU_LITE or MPU_ONLY is supported.")
    endif()
    set(BHARAT_PROFILE_MMU_FULL OFF CACHE BOOL "Full VM" FORCE)
    if(BHARAT_PROFILE_NONE)
        if(NOT (BHARAT_DEVICE_PROFILE STREQUAL "MICRO" OR BHARAT_TARGET_BOARD STREQUAL "aries_v3"))
            message(FATAL_ERROR "BHARAT_PROFILE_NONE is only permitted on MICRO / aries_v3 trusted RT targets.")
        endif()
        set(BHARAT_PROFILE_MMU_LITE OFF CACHE BOOL "MMU Lite" FORCE)
        set(BHARAT_PROFILE_MPU_ONLY OFF CACHE BOOL "MPU regions only" FORCE)
        set(BHARAT_ENABLE_MMU OFF CACHE BOOL "Enable MMU support" FORCE)
        set(BHARAT_ENABLE_MPU OFF CACHE BOOL "Enable MPU support" FORCE)
    elseif(NOT BHARAT_PROFILE_MPU_ONLY)
        set(BHARAT_PROFILE_MMU_LITE ON CACHE BOOL "MMU Lite" FORCE)
        set(BHARAT_ENABLE_MMU ON CACHE BOOL "Enable MMU support" FORCE)
        set(BHARAT_ENABLE_MPU OFF CACHE BOOL "Enable MPU support" FORCE)
    endif()
endif()

# Determine Kernel Execution Profile (RT, GP, MIX) based on Device Profile
if(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
   OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
   OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
   OR BHARAT_DEVICE_PROFILE STREQUAL "MICRO"
   OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
    set(BHARAT_KERNEL_PROFILE_RESOLVED "RT")
elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
    set(BHARAT_KERNEL_PROFILE_RESOLVED "MIX")
else()
    set(BHARAT_KERNEL_PROFILE_RESOLVED "GP")
endif()
message(STATUS "Configuring for Kernel Execution Profile: ${BHARAT_KERNEL_PROFILE_RESOLVED}")

# For products in which no program may take a whole CPU, see ADR-057
option(BHARAT_SCHED_BUDGET_REQUIRED "Real-time priority only for programs with a time budget (RT and MIX)" OFF)
if(BHARAT_SCHED_BUDGET_REQUIRED AND BHARAT_KERNEL_PROFILE_RESOLVED STREQUAL "GP")
    message(FATAL_ERROR "BHARAT_SCHED_BUDGET_REQUIRED needs a kernel with time budgets, so the execution profile RT or MIX")
endif()
# With the option, only these boot modules start with a system priority, which needs no budget
set(BHARAT_SCHED_SYSTEM_MODULES "services/namesvc;services/process_manager" CACHE STRING
    "Boot modules that are trusted system components")
# Time in every period that no program gets as a budget, so that the kernel and the services go on.
# One number for each CPU from CPU 0 on, and the last one also for all others. 0 keeps nothing.
set(BHARAT_SCHED_SYSTEM_BUDGET_US "0" CACHE STRING "Microseconds kept for the system on each CPU (RT and MIX)")
set(BHARAT_SCHED_SYSTEM_PERIOD_US "10000" CACHE STRING "The period of that time in microseconds")
if(NOT BHARAT_SCHED_SYSTEM_PERIOD_US MATCHES "^[1-9][0-9]*$" OR BHARAT_SCHED_SYSTEM_PERIOD_US GREATER 10000000
   OR BHARAT_SCHED_SYSTEM_PERIOD_US LESS 4000)
    message(FATAL_ERROR "BHARAT_SCHED_SYSTEM_PERIOD_US has to be from 4000, the longest tick, to 10000000")
endif()
# Time in the same period for threads that have a lock and no budget left, while a more urgent one waits
set(BHARAT_SCHED_LOCK_BUDGET_US "0" CACHE STRING
    "Microseconds kept for holders of locks on each CPU (with BHARAT_SCHED_BUDGET_REQUIRED)")
set(BHARAT_SCHED_KEEPS_SYSTEM_TIME OFF)
set(BHARAT_SCHED_KEEPS_LOCK_TIME OFF)
foreach(kind SYSTEM LOCK)
    foreach(kept_us IN LISTS BHARAT_SCHED_${kind}_BUDGET_US)
        if(NOT kept_us MATCHES "^[0-9]+$" OR NOT kept_us LESS BHARAT_SCHED_SYSTEM_PERIOD_US)
            message(FATAL_ERROR "BHARAT_SCHED_${kind}_BUDGET_US: ${kept_us} is no number below the period")
        endif()
        if(kept_us GREATER 0)
            set(BHARAT_SCHED_KEEPS_${kind}_TIME ON)
        endif()
    endforeach()
    list(LENGTH BHARAT_SCHED_${kind}_BUDGET_US ${kind}_count)
    if(${kind}_count EQUAL 0)
        message(FATAL_ERROR "BHARAT_SCHED_${kind}_BUDGET_US is empty")
    endif()
endforeach()
# Both together on each CPU
if(SYSTEM_count GREATER LOCK_count)
    set(last_kept ${SYSTEM_count})
else()
    set(last_kept ${LOCK_count})
endif()
foreach(cpu RANGE 1 ${last_kept})
    set(kept_sum 0)
    foreach(kind SYSTEM LOCK)
        set(which ${cpu})
        if(which GREATER ${kind}_count)
            set(which ${${kind}_count})
        endif()
        math(EXPR which "${which} - 1")
        list(GET BHARAT_SCHED_${kind}_BUDGET_US ${which} kept_us)
        math(EXPR kept_sum "${kept_sum} + ${kept_us}")
    endforeach()
    if(NOT kept_sum LESS BHARAT_SCHED_SYSTEM_PERIOD_US)
        message(FATAL_ERROR "BHARAT_SCHED_SYSTEM_BUDGET_US and BHARAT_SCHED_LOCK_BUDGET_US leave no time for programs")
    endif()
endforeach()
if(BHARAT_SCHED_KEEPS_LOCK_TIME AND NOT BHARAT_SCHED_BUDGET_REQUIRED)
    message(FATAL_ERROR "BHARAT_SCHED_LOCK_BUDGET_US needs BHARAT_SCHED_BUDGET_REQUIRED")
endif()
if(BHARAT_SCHED_KEEPS_SYSTEM_TIME AND BHARAT_KERNEL_PROFILE_RESOLVED STREQUAL "GP")
    message(FATAL_ERROR "BHARAT_SCHED_SYSTEM_BUDGET_US needs a kernel with time budgets, so the execution profile RT or MIX")
endif()
# Requests to services go by the priority of who asks, see ADR-062
option(BHARAT_IPC_URGENT_REQUESTS "Urgent programs go first when several ask the same service (RT and MIX)" OFF)
if(BHARAT_IPC_URGENT_REQUESTS AND BHARAT_KERNEL_PROFILE_RESOLVED STREQUAL "GP")
    message(FATAL_ERROR "BHARAT_IPC_URGENT_REQUESTS needs a kernel with time budgets, so the execution profile RT or MIX")
endif()
option(BHARAT_IPC_CALLER_PAYS "While a program waits for a service, that one works with its priority and on its time budget" OFF)
if(BHARAT_IPC_CALLER_PAYS AND NOT BHARAT_IPC_URGENT_REQUESTS)
    message(FATAL_ERROR "BHARAT_IPC_CALLER_PAYS needs BHARAT_IPC_URGENT_REQUESTS")
endif()
list(JOIN BHARAT_SCHED_SYSTEM_BUDGET_US "U, " BHARAT_SCHED_SYSTEM_BUDGET_LIST)
string(APPEND BHARAT_SCHED_SYSTEM_BUDGET_LIST "U")
list(JOIN BHARAT_SCHED_LOCK_BUDGET_US "U, " BHARAT_SCHED_LOCK_BUDGET_LIST)
string(APPEND BHARAT_SCHED_LOCK_BUDGET_LIST "U")
message(STATUS "Configuring for Device Profile: ${BHARAT_DEVICE_PROFILE}")
message(STATUS "Configuring for Personality Profile: ${BHARAT_PERSONALITY_PROFILE}")
message(STATUS "Architecture: ${BHARAT_ARCH_FAMILY}-${BHARAT_ARCH_BITS} (${BHARAT_ARCH_VARIANT})")
if(BHARAT_ARCH_FAMILY STREQUAL "X86")
    set(BHARAT_USER_IMAGE_BASE 0x40000000)
elseif(ARCH STREQUAL "riscv32" AND BHARAT_PROFILE_MPU_ONLY)
    # Region protection does not translate addresses, so every program runs in a block of
    # this RAM, which the kernel keeps free for them. A target with less RAM sets both.
    if(NOT BHARAT_USER_IMAGE_BASE)
        set(BHARAT_USER_IMAGE_BASE 0x84000000)
    endif()
    if(NOT BHARAT_MPU_USER_SIZE)
        set(BHARAT_MPU_USER_SIZE 0x100000)
    endif()
elseif(ARCH STREQUAL "arm32" AND BHARAT_PROFILE_MPU_ONLY AND BHARAT_TARGET_BOARD STREQUAL "mps3-an536")
    set(BHARAT_ARM32_PMSAV8R ON)
    set(BHARAT_USER_IMAGE_BASE 0x24000000)
    set(BHARAT_MPU_USER_SIZE 0x100000)
else()
    set(BHARAT_USER_IMAGE_BASE 0x1000)
endif()
if(NOT DEFINED BHARAT_MPU_USER_SIZE)
    set(BHARAT_MPU_USER_SIZE 0)
endif()

# Normalize user-provided profile/personality selectors
string(TOUPPER "${BHARAT_DEVICE_PROFILE}" BHARAT_DEVICE_PROFILE)
set(BHARAT_DEVICE_PROFILE "${BHARAT_DEVICE_PROFILE}" CACHE STRING "Target device profile (DESKTOP, MOBILE, EDGE, DATACENTER, NETWORK_APPLIANCE, DRONE, ROBOT, RTOS, AUTOMOTIVE_ECU, AUTOMOTIVE_INFOTAINMENT)" FORCE)
string(TOUPPER "${BHARAT_PERSONALITY_PROFILE}" BHARAT_PERSONALITY_PROFILE)
set(BHARAT_PERSONALITY_PROFILE "${BHARAT_PERSONALITY_PROFILE}" CACHE STRING "Target personality profile (NATIVE, LINUX, ANDROID, WINDOWS, MAC)" FORCE)

# Resolve required components for target profile/personality/board
bharat_apply_component_policy()

option(BHARAT_USE_LLD "Prefer LLVM lld linker for Clang builds" ON)

if(CMAKE_C_COMPILER_ID MATCHES "Clang" AND BHARAT_USE_LLD)
    add_link_options(-fuse-ld=lld)
endif()



option(BHARAT_ENABLE_CLANG_TIDY "Enable clang-tidy static analysis for C targets" OFF)
option(BHARAT_BUILD_HOST_TESTS "Build host-side unit tests" OFF)
if(BHARAT_BUILD_HOST_TESTS AND CMAKE_HOST_WIN32)
    message(FATAL_ERROR
        "Host tests need POSIX threads and an ELF toolchain, so they do not build "
        "on native Windows. Run them in WSL2; see 'Host Unit Tests' in BUILD.md.")
endif()
option(BHARAT_HOST_TESTS_TLB_ONLY "Build only focused TLB shootdown host tests" OFF)
include(BharatUiAssets)

set(BHARAT_SCHED_DIAG_COMPILE_LEVEL "0" CACHE STRING
    "Scheduler diagnostics compiled in: 0=none, 1=counters, 2=trace")
set_property(CACHE BHARAT_SCHED_DIAG_COMPILE_LEVEL PROPERTY STRINGS 0 1 2)
if(NOT BHARAT_SCHED_DIAG_COMPILE_LEVEL MATCHES "^[012]$")
    message(FATAL_ERROR "BHARAT_SCHED_DIAG_COMPILE_LEVEL must be 0, 1, or 2")
endif()

# Deterministic, machine-readable evidence for variant-equivalence checks. This
# is generated in the build tree and is never a source-controlled artifact.
configure_file(
    "${CMAKE_SOURCE_DIR}/delivery/cmake/templates/build-configuration.json.in"
    "${CMAKE_BINARY_DIR}/generated/build-configuration.json"
    @ONLY
)

if(BHARAT_ENABLE_CLANG_TIDY)
    find_program(BHARAT_CLANG_TIDY NAMES clang-tidy)
    if(BHARAT_CLANG_TIDY)
        set(CMAKE_C_CLANG_TIDY "${BHARAT_CLANG_TIDY}")
        message(STATUS "clang-tidy enabled: ${BHARAT_CLANG_TIDY}")
    else()
        message(WARNING "BHARAT_ENABLE_CLANG_TIDY=ON but clang-tidy not found")
    endif()
endif()

# --- Helper logic for config header ---

# Architecture Family
bharat_set_profile_flag(BHARAT_ARCH_X86 "X86" "${BHARAT_ARCH_FAMILY}")
bharat_set_profile_flag(BHARAT_ARCH_ARM "ARM" "${BHARAT_ARCH_FAMILY}")
bharat_set_profile_flag(BHARAT_ARCH_RISCV "RISCV" "${BHARAT_ARCH_FAMILY}")

# Architecture Bitness
bharat_set_profile_flag(BHARAT_ARCH_32BIT "32" "${BHARAT_ARCH_BITS}")
bharat_set_profile_flag(BHARAT_ARCH_64BIT "64" "${BHARAT_ARCH_BITS}")

# Architecture Name String
if(BHARAT_ARCH_FAMILY STREQUAL "X86" AND BHARAT_ARCH_BITS EQUAL 64)
    set(BHARAT_ARCH_NAME "x86_64")
elseif(BHARAT_ARCH_FAMILY STREQUAL "ARM" AND BHARAT_ARCH_BITS EQUAL 64)
    set(BHARAT_ARCH_NAME "arm64")
elseif(BHARAT_ARCH_FAMILY STREQUAL "RISCV" AND BHARAT_ARCH_BITS EQUAL 64)
    set(BHARAT_ARCH_NAME "riscv64")
elseif(BHARAT_ARCH_FAMILY STREQUAL "ARM" AND BHARAT_ARCH_BITS EQUAL 32)
    set(BHARAT_ARCH_NAME "arm32")
elseif(BHARAT_ARCH_FAMILY STREQUAL "RISCV" AND BHARAT_ARCH_BITS EQUAL 32)
    set(BHARAT_ARCH_NAME "riscv32")
else()
    set(BHARAT_ARCH_NAME "unknown")
endif()
add_compile_definitions(BHARAT_ARCH_NAME="${BHARAT_ARCH_NAME}")
if(BHARAT_ARCH_NAME MATCHES "^arm(32|64)$" AND CMAKE_CROSSCOMPILING)
    # Shared ELF/boot libraries also execute before the MMU gives RAM Normal
    # attributes. Keep compiler-generated accesses aligned in that phase.
    add_compile_options(-mstrict-align)
endif()

# Architecture Variant
bharat_set_profile_flag(BHARAT_ARCH_VARIANT_GENERIC "GENERIC" "${BHARAT_ARCH_VARIANT}")
bharat_set_profile_flag(BHARAT_ARCH_VARIANT_SHAKTI "SHAKTI" "${BHARAT_ARCH_VARIANT}")

# Device Profile
bharat_set_profile_flag(BHARAT_PROFILE_DESKTOP "DESKTOP" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_MOBILE "MOBILE" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_EDGE "EDGE" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_DATACENTER "DATACENTER" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_NETWORK_APPLIANCE "NETWORK_APPLIANCE" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_DRONE "DRONE" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_ROBOT "ROBOT" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_RTOS "RTOS" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_AUTOMOTIVE_ECU "AUTOMOTIVE_ECU" "${BHARAT_DEVICE_PROFILE}")
bharat_set_profile_flag(BHARAT_PROFILE_AUTOMOTIVE_INFOTAINMENT "AUTOMOTIVE_INFOTAINMENT" "${BHARAT_DEVICE_PROFILE}")


# Kernel Execution Profile (RT, GP, MIX)
bharat_set_profile_flag(BHARAT_KERNEL_PROFILE_RT "RT" "${BHARAT_KERNEL_PROFILE_RESOLVED}")
bharat_set_profile_flag(BHARAT_KERNEL_PROFILE_GP "GP" "${BHARAT_KERNEL_PROFILE_RESOLVED}")
bharat_set_profile_flag(BHARAT_KERNEL_PROFILE_MIX "MIX" "${BHARAT_KERNEL_PROFILE_RESOLVED}")

# Orthogonal kernel heap backend selection.
bharat_set_profile_flag(BHARAT_KMEM_ALLOCATOR_SLAB "SLAB" "${BHARAT_KMEM_ALLOCATOR_RESOLVED}")
bharat_set_profile_flag(BHARAT_KMEM_ALLOCATOR_SLUB "SLUB" "${BHARAT_KMEM_ALLOCATOR_RESOLVED}")
bharat_set_profile_flag(BHARAT_KMEM_ALLOCATOR_SLOB "SLOB" "${BHARAT_KMEM_ALLOCATOR_RESOLVED}")
bharat_set_profile_flag(BHARAT_KMEM_ALLOCATOR_RT_POOL "RT_POOL" "${BHARAT_KMEM_ALLOCATOR_RESOLVED}")

# IRQ dispatch mode (profile-aware default with explicit override)
if(BHARAT_IRQ_DISPATCH_MODE STREQUAL "AUTO")
    if(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
       OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
       OR BHARAT_DEVICE_PROFILE STREQUAL "MICRO"
       OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
        set(BHARAT_IRQ_DISPATCH_RESOLVED "RT")
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_IRQ_DISPATCH_RESOLVED "MIXED")
    else()
        set(BHARAT_IRQ_DISPATCH_RESOLVED "GENERIC")
    endif()
else()
    string(TOUPPER "${BHARAT_IRQ_DISPATCH_MODE}" BHARAT_IRQ_DISPATCH_RESOLVED)
endif()
message(STATUS "IRQ dispatch mode: ${BHARAT_IRQ_DISPATCH_RESOLVED}")
bharat_set_profile_flag(BHARAT_IRQ_DISPATCH_GENERIC "GENERIC" "${BHARAT_IRQ_DISPATCH_RESOLVED}")
bharat_set_profile_flag(BHARAT_IRQ_DISPATCH_MIXED "MIXED" "${BHARAT_IRQ_DISPATCH_RESOLVED}")
bharat_set_profile_flag(BHARAT_IRQ_DISPATCH_RT "RT" "${BHARAT_IRQ_DISPATCH_RESOLVED}")

# Profile-aware diagnostic ring capacities (overrideable, validated at configure time)
set(BHARAT_CONSOLE_RING_CAPACITY "AUTO" CACHE STRING "Console diagnostic ring capacity (AUTO or integer >= 8)")
set(BHARAT_TRACE_BUFFER_SIZE "AUTO" CACHE STRING "Per-CPU kernel trace ring capacity (AUTO or integer >= 8)")
set(BHARAT_FAST_TRACE_BUFFER_SIZE "AUTO" CACHE STRING "Fast trace ring capacity (AUTO or integer >= 32)")

if(BHARAT_CONSOLE_RING_CAPACITY STREQUAL "AUTO")
    if(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
       OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
       OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
        set(BHARAT_CONSOLE_RING_CAPACITY_RESOLVED 64)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_CONSOLE_RING_CAPACITY_RESOLVED 16)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_CONSOLE_RING_CAPACITY_RESOLVED 256)
    else()
        set(BHARAT_CONSOLE_RING_CAPACITY_RESOLVED 1024)
    endif()
else()
    if(NOT BHARAT_CONSOLE_RING_CAPACITY MATCHES "^[0-9]+$" OR BHARAT_CONSOLE_RING_CAPACITY LESS 8)
        message(FATAL_ERROR "BHARAT_CONSOLE_RING_CAPACITY must be AUTO or an integer >= 8 (got '${BHARAT_CONSOLE_RING_CAPACITY}')")
    endif()
    set(BHARAT_CONSOLE_RING_CAPACITY_RESOLVED ${BHARAT_CONSOLE_RING_CAPACITY})
endif()

if(BHARAT_TRACE_BUFFER_SIZE STREQUAL "AUTO")
    if(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
       OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
       OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
        set(BHARAT_TRACE_BUFFER_SIZE_RESOLVED 128)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_TRACE_BUFFER_SIZE_RESOLVED 16)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_TRACE_BUFFER_SIZE_RESOLVED 256)
    else()
        set(BHARAT_TRACE_BUFFER_SIZE_RESOLVED 1024)
    endif()
else()
    if(NOT BHARAT_TRACE_BUFFER_SIZE MATCHES "^[0-9]+$" OR BHARAT_TRACE_BUFFER_SIZE LESS 8)
        message(FATAL_ERROR "BHARAT_TRACE_BUFFER_SIZE must be AUTO or an integer >= 8 (got '${BHARAT_TRACE_BUFFER_SIZE}')")
    endif()
    set(BHARAT_TRACE_BUFFER_SIZE_RESOLVED ${BHARAT_TRACE_BUFFER_SIZE})
endif()

if(BHARAT_FAST_TRACE_BUFFER_SIZE STREQUAL "AUTO")
    if(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
       OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
       OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
        set(BHARAT_FAST_TRACE_BUFFER_SIZE_RESOLVED 256)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_FAST_TRACE_BUFFER_SIZE_RESOLVED 32)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_FAST_TRACE_BUFFER_SIZE_RESOLVED 512)
    else()
        set(BHARAT_FAST_TRACE_BUFFER_SIZE_RESOLVED 2048)
    endif()
else()
    if(NOT BHARAT_FAST_TRACE_BUFFER_SIZE MATCHES "^[0-9]+$" OR BHARAT_FAST_TRACE_BUFFER_SIZE LESS 32)
        message(FATAL_ERROR "BHARAT_FAST_TRACE_BUFFER_SIZE must be AUTO or an integer >= 32 (got '${BHARAT_FAST_TRACE_BUFFER_SIZE}')")
    endif()
    set(BHARAT_FAST_TRACE_BUFFER_SIZE_RESOLVED ${BHARAT_FAST_TRACE_BUFFER_SIZE})
endif()
message(STATUS "Diagnostic capacities: console=${BHARAT_CONSOLE_RING_CAPACITY_RESOLVED}, trace=${BHARAT_TRACE_BUFFER_SIZE_RESOLVED}, fast_trace=${BHARAT_FAST_TRACE_BUFFER_SIZE_RESOLVED}")

set(BHARAT_IPC_ENDPOINTS_PER_CORE "AUTO" CACHE STRING "Per-core IPC endpoint table capacity (AUTO or integer 4..256)")
set(BHARAT_MK_AUX_CHANNELS "AUTO" CACHE STRING "Auxiliary multikernel channel slots (AUTO or integer 1..64)")
set(BHARAT_MK_RING_CAPACITY "AUTO" CACHE STRING "Default multikernel URPC ring capacity (AUTO or integer 2..128)")

if(BHARAT_IPC_ENDPOINTS_PER_CORE STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU") AND BHARAT_PROFILE_MPU_ONLY)
        set(BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED 8)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED 2)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
           OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
        set(BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED 16)
    elseif(BHARAT_PROFILE_MMU_LITE)
        set(BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED 32)
    else()
        set(BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED 64)
    endif()
else()
    if(NOT BHARAT_IPC_ENDPOINTS_PER_CORE MATCHES "^[1-9][0-9]*$"
       OR BHARAT_IPC_ENDPOINTS_PER_CORE LESS 4
       OR BHARAT_IPC_ENDPOINTS_PER_CORE GREATER 256)
        message(FATAL_ERROR "BHARAT_IPC_ENDPOINTS_PER_CORE must be AUTO or an integer in 4..256 without leading zeros (got '${BHARAT_IPC_ENDPOINTS_PER_CORE}')")
    endif()
    set(BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED ${BHARAT_IPC_ENDPOINTS_PER_CORE})
endif()

if(BHARAT_MK_AUX_CHANNELS STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU") AND BHARAT_MAX_CORES EQUAL 1)
        set(BHARAT_MK_AUX_CHANNELS_RESOLVED 2)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO" AND BHARAT_MAX_CORES EQUAL 1)
        set(BHARAT_MK_AUX_CHANNELS_RESOLVED 1)
    elseif((BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
            OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
            OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT") AND BHARAT_MAX_CORES LESS_EQUAL 4)
        set(BHARAT_MK_AUX_CHANNELS_RESOLVED 4)
    else()
        set(BHARAT_MK_AUX_CHANNELS_RESOLVED 8)
    endif()
else()
    if(NOT BHARAT_MK_AUX_CHANNELS MATCHES "^[1-9][0-9]*$"
       OR BHARAT_MK_AUX_CHANNELS LESS 1
       OR BHARAT_MK_AUX_CHANNELS GREATER 64)
        message(FATAL_ERROR "BHARAT_MK_AUX_CHANNELS must be AUTO or an integer in 1..64 without leading zeros (got '${BHARAT_MK_AUX_CHANNELS}')")
    endif()
    set(BHARAT_MK_AUX_CHANNELS_RESOLVED ${BHARAT_MK_AUX_CHANNELS})
endif()

if(BHARAT_MK_RING_CAPACITY STREQUAL "AUTO")
    if(BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
       OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
       OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
       OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
        set(BHARAT_MK_RING_CAPACITY_RESOLVED 8)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_MK_RING_CAPACITY_RESOLVED 2)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_MK_RING_CAPACITY_RESOLVED 16)
    else()
        set(BHARAT_MK_RING_CAPACITY_RESOLVED 32)
    endif()
else()
    if(NOT BHARAT_MK_RING_CAPACITY MATCHES "^[1-9][0-9]*$"
       OR BHARAT_MK_RING_CAPACITY LESS 2
       OR BHARAT_MK_RING_CAPACITY GREATER 128)
        message(FATAL_ERROR "BHARAT_MK_RING_CAPACITY must be AUTO or an integer in 2..128 without leading zeros (got '${BHARAT_MK_RING_CAPACITY}')")
    endif()
    set(BHARAT_MK_RING_CAPACITY_RESOLVED ${BHARAT_MK_RING_CAPACITY})
endif()
message(STATUS "IPC/MK capacities: endpoints_per_core=${BHARAT_IPC_ENDPOINTS_PER_CORE_RESOLVED}, mk_aux_channels=${BHARAT_MK_AUX_CHANNELS_RESOLVED}, mk_ring_capacity=${BHARAT_MK_RING_CAPACITY_RESOLVED}")

set(BHARAT_IRQ_MAX_DESCRIPTORS "AUTO" CACHE STRING "Maximum virtual IRQ descriptors (AUTO or integer 16..1024)")
set(BHARAT_IRQ_MAX_SHARED_ACTIONS "AUTO" CACHE STRING "Maximum shared handlers per IRQ descriptor (AUTO or integer 1..8)")
set(BHARAT_IRQ_MAX_DOMAINS "AUTO" CACHE STRING "Maximum IRQ domains (AUTO or integer 1..64)")
set(BHARAT_IRQ_MAX_MAPPINGS "AUTO" CACHE STRING "Maximum IRQ domain mappings (AUTO or integer 16..2048)")
set(BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY "AUTO" CACHE STRING "Per-CPU IRQ deferred work queue capacity (AUTO or integer 8..512)")

if(BHARAT_IRQ_MAX_DESCRIPTORS STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
       AND BHARAT_PROFILE_MPU_ONLY
       AND BHARAT_MAX_CORES EQUAL 1)
        set(BHARAT_IRQ_MAX_DESCRIPTORS_RESOLVED 128)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_IRQ_MAX_DESCRIPTORS_RESOLVED 32)
    else()
        set(BHARAT_IRQ_MAX_DESCRIPTORS_RESOLVED 256)
    endif()
else()
    if(NOT BHARAT_IRQ_MAX_DESCRIPTORS MATCHES "^[1-9][0-9]*$"
       OR BHARAT_IRQ_MAX_DESCRIPTORS LESS 16
       OR BHARAT_IRQ_MAX_DESCRIPTORS GREATER 1024)
        message(FATAL_ERROR "BHARAT_IRQ_MAX_DESCRIPTORS must be AUTO or an integer in 16..1024 without leading zeros (got '${BHARAT_IRQ_MAX_DESCRIPTORS}')")
    endif()
    set(BHARAT_IRQ_MAX_DESCRIPTORS_RESOLVED ${BHARAT_IRQ_MAX_DESCRIPTORS})
endif()

if(BHARAT_IRQ_MAX_SHARED_ACTIONS STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
       AND BHARAT_PROFILE_MPU_ONLY
       AND BHARAT_MAX_CORES EQUAL 1)
        set(BHARAT_IRQ_MAX_SHARED_ACTIONS_RESOLVED 2)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "MICRO")
        set(BHARAT_IRQ_MAX_SHARED_ACTIONS_RESOLVED 1)
    else()
        set(BHARAT_IRQ_MAX_SHARED_ACTIONS_RESOLVED 4)
    endif()
else()
    if(NOT BHARAT_IRQ_MAX_SHARED_ACTIONS MATCHES "^[1-9][0-9]*$"
       OR BHARAT_IRQ_MAX_SHARED_ACTIONS LESS 1
       OR BHARAT_IRQ_MAX_SHARED_ACTIONS GREATER 8)
        message(FATAL_ERROR "BHARAT_IRQ_MAX_SHARED_ACTIONS must be AUTO or an integer in 1..8 without leading zeros (got '${BHARAT_IRQ_MAX_SHARED_ACTIONS}')")
    endif()
    set(BHARAT_IRQ_MAX_SHARED_ACTIONS_RESOLVED ${BHARAT_IRQ_MAX_SHARED_ACTIONS})
endif()

if(BHARAT_IRQ_MAX_DOMAINS STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU") AND BHARAT_MAX_CORES EQUAL 1)
        set(BHARAT_IRQ_MAX_DOMAINS_RESOLVED 8)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_IRQ_MAX_DOMAINS_RESOLVED 16)
    else()
        set(BHARAT_IRQ_MAX_DOMAINS_RESOLVED 32)
    endif()
else()
    if(NOT BHARAT_IRQ_MAX_DOMAINS MATCHES "^[1-9][0-9]*$"
       OR BHARAT_IRQ_MAX_DOMAINS LESS 1
       OR BHARAT_IRQ_MAX_DOMAINS GREATER 64)
        message(FATAL_ERROR "BHARAT_IRQ_MAX_DOMAINS must be AUTO or an integer in 1..64 without leading zeros (got '${BHARAT_IRQ_MAX_DOMAINS}')")
    endif()
    set(BHARAT_IRQ_MAX_DOMAINS_RESOLVED ${BHARAT_IRQ_MAX_DOMAINS})
endif()

if(BHARAT_IRQ_MAX_MAPPINGS STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU")
       AND BHARAT_PROFILE_MPU_ONLY
       AND BHARAT_MAX_CORES EQUAL 1
       AND ARCH STREQUAL "riscv32")
        set(BHARAT_IRQ_MAX_MAPPINGS_RESOLVED 160)
    elseif(ARCH STREQUAL "arm32" OR ARCH STREQUAL "riscv32")
        set(BHARAT_IRQ_MAX_MAPPINGS_RESOLVED 288)
    else()
        set(BHARAT_IRQ_MAX_MAPPINGS_RESOLVED 512)
    endif()
else()
    if(NOT BHARAT_IRQ_MAX_MAPPINGS MATCHES "^[1-9][0-9]*$"
       OR BHARAT_IRQ_MAX_MAPPINGS LESS 16
       OR BHARAT_IRQ_MAX_MAPPINGS GREATER 2048)
        message(FATAL_ERROR "BHARAT_IRQ_MAX_MAPPINGS must be AUTO or an integer in 16..2048 without leading zeros (got '${BHARAT_IRQ_MAX_MAPPINGS}')")
    endif()
    set(BHARAT_IRQ_MAX_MAPPINGS_RESOLVED ${BHARAT_IRQ_MAX_MAPPINGS})
endif()

if(BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY STREQUAL "AUTO")
    if((BHARAT_DEVICE_PROFILE STREQUAL "RTOS"
        OR BHARAT_DEVICE_PROFILE STREQUAL "DRONE"
        OR BHARAT_DEVICE_PROFILE STREQUAL "ROBOT"
        OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_ECU") AND BHARAT_MAX_CORES EQUAL 1)
        set(BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY_RESOLVED 32)
    elseif(BHARAT_DEVICE_PROFILE STREQUAL "EDGE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "MOBILE"
           OR BHARAT_DEVICE_PROFILE STREQUAL "AUTOMOTIVE_INFOTAINMENT")
        set(BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY_RESOLVED 64)
    else()
        set(BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY_RESOLVED 128)
    endif()
else()
    if(NOT BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY MATCHES "^[1-9][0-9]*$"
       OR BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY LESS 8
       OR BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY GREATER 512)
        message(FATAL_ERROR "BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY must be AUTO or an integer in 8..512 without leading zeros (got '${BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY}')")
    endif()
    set(BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY_RESOLVED ${BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY})
endif()
message(STATUS "IRQ capacities: descriptors=${BHARAT_IRQ_MAX_DESCRIPTORS_RESOLVED}, shared_actions=${BHARAT_IRQ_MAX_SHARED_ACTIONS_RESOLVED}, domains=${BHARAT_IRQ_MAX_DOMAINS_RESOLVED}, mappings=${BHARAT_IRQ_MAX_MAPPINGS_RESOLVED}, deferred=${BHARAT_IRQ_DEFERRED_QUEUE_CAPACITY_RESOLVED}")

# Board-authorized Flash/XIP region (0 = disabled)
set(BHARAT_FLASH_XIP_BASE "0" CACHE STRING "Board-authorized Flash XIP base physical address (0 = disabled)")
set(BHARAT_FLASH_XIP_SIZE "0" CACHE STRING "Board-authorized Flash XIP region size in bytes (0 = disabled)")
if(NOT BHARAT_FLASH_XIP_BASE MATCHES "^(0|0[xX][0-9a-fA-F]+|[1-9][0-9]*)$")
    message(FATAL_ERROR "BHARAT_FLASH_XIP_BASE must be 0 or an integer/hex literal (got '${BHARAT_FLASH_XIP_BASE}')")
endif()
if(NOT BHARAT_FLASH_XIP_SIZE MATCHES "^(0|0[xX][0-9a-fA-F]+|[1-9][0-9]*)$")
    message(FATAL_ERROR "BHARAT_FLASH_XIP_SIZE must be 0 or an integer/hex literal (got '${BHARAT_FLASH_XIP_SIZE}')")
endif()

# Opt-in native embedded initial application stack size (0 = canonical 64 KiB default)
set(BHARAT_NATIVE_EMBEDDED_STACK_SIZE "0" CACHE STRING "Opt-in native embedded user stack size in bytes (0 = 65536 default, or 8192/16384/32768/65536)")
option(BHARAT_ENABLE_STACK_WATERMARK "Enable diagnostic-only user stack high-water mark instrumentation" OFF)
if(BHARAT_NATIVE_EMBEDDED_STACK_SIZE STREQUAL "0")
    set(BHARAT_NATIVE_USER_STACK_SIZE_RESOLVED 65536)
else()
    if(NOT BHARAT_NATIVE_EMBEDDED_STACK_SIZE MATCHES "^(8192|16384|32768|65536)$")
        message(FATAL_ERROR "BHARAT_NATIVE_EMBEDDED_STACK_SIZE must be 0, 8192, 16384, 32768, or 65536 (got '${BHARAT_NATIVE_EMBEDDED_STACK_SIZE}')")
    endif()
    if(NOT BHARAT_PERSONALITY_PROFILE STREQUAL "NATIVE")
        message(FATAL_ERROR "BHARAT_NATIVE_EMBEDDED_STACK_SIZE requires NATIVE personality (got '${BHARAT_PERSONALITY_PROFILE}')")
    endif()
    if(NOT BHARAT_PROFILE_MPU_ONLY AND NOT BHARAT_PROFILE_MMU_LITE AND NOT BHARAT_DEVICE_PROFILE STREQUAL "RTOS")
        message(FATAL_ERROR "BHARAT_NATIVE_EMBEDDED_STACK_SIZE requires MPU, MMU-Lite, or RTOS profile")
    endif()
    set(BHARAT_NATIVE_USER_STACK_SIZE_RESOLVED ${BHARAT_NATIVE_EMBEDDED_STACK_SIZE})
endif()
message(STATUS "Native user initial stack size: ${BHARAT_NATIVE_USER_STACK_SIZE_RESOLVED} bytes (opt-in=${BHARAT_NATIVE_EMBEDDED_STACK_SIZE}, watermark=${BHARAT_ENABLE_STACK_WATERMARK})")

# Personality Profile
bharat_set_profile_flag(BHARAT_PERSONALITY_NATIVE "NATIVE" "${BHARAT_PERSONALITY_PROFILE}")
bharat_set_profile_flag(BHARAT_PERSONALITY_LINUX "LINUX" "${BHARAT_PERSONALITY_PROFILE}")
bharat_set_profile_flag(BHARAT_PERSONALITY_ANDROID "ANDROID" "${BHARAT_PERSONALITY_PROFILE}")
bharat_set_profile_flag(BHARAT_PERSONALITY_WINDOWS "WINDOWS" "${BHARAT_PERSONALITY_PROFILE}")
bharat_set_profile_flag(BHARAT_PERSONALITY_MAC "MAC" "${BHARAT_PERSONALITY_PROFILE}")

# Platform Firmware
bharat_set_profile_flag(BHARAT_PLATFORM_ACPI "ACPI" "${BHARAT_PLATFORM_FIRMWARE}")
bharat_set_profile_flag(BHARAT_PLATFORM_FDT "FDT" "${BHARAT_PLATFORM_FIRMWARE}")

# Process ISA features and pass them as definitions
if(BHARAT_ISA_FEATURES)
    string(TOUPPER "${BHARAT_ISA_FEATURES}" BHARAT_ISA_FEATURES_UPPER)
    # The BHARAT_ISA_FEATURES should be a list like AVX2;FMA;AES
    foreach(FEATURE ${BHARAT_ISA_FEATURES_UPPER})
        add_compile_definitions(BHARAT_ISA_FEATURE_${FEATURE}=1)
    endforeach()
endif()

# Process ISA baseline and pass as definition
if(BHARAT_ISA_BASELINE)
    string(TOUPPER "${BHARAT_ISA_BASELINE}" BHARAT_ISA_BASELINE_UPPER)
    add_compile_definitions(BHARAT_ISA_BASELINE_${BHARAT_ISA_BASELINE_UPPER}=1)
endif()

# Process Accelerators and pass them as definitions
if(BHARAT_ACCELERATOR_CLASSES)
    string(TOUPPER "${BHARAT_ACCELERATOR_CLASSES}" BHARAT_ACCELERATOR_CLASSES_UPPER)
    # The BHARAT_ACCELERATOR_CLASSES should be a list like GPU;NPU
    foreach(ACCEL ${BHARAT_ACCELERATOR_CLASSES_UPPER})
        add_compile_definitions(BHARAT_ACCEL_${ACCEL}=1)
    endforeach()
endif()


# What the personalities of this build keep about each thread, in words of 64 bits. A build that
# runs only native programs gives no memory to it. The whole kernel needs the same value.
if(BHARAT_ENABLE_COMPAT_LINUX OR BHARAT_BUILD_HOST_TESTS)
    add_compile_definitions(BHARAT_THREAD_PERSONALITY_WORDS=13)
elseif(BHARAT_ENABLE_SUBSYS_WINDOWS)
    add_compile_definitions(BHARAT_THREAD_PERSONALITY_WORDS=2)
else()
    add_compile_definitions(BHARAT_THREAD_PERSONALITY_WORDS=0)
endif()

# Programs are copied only by a personality that has fork(). The whole kernel needs the same value.
if(BHARAT_ENABLE_COW AND (BHARAT_ENABLE_COMPAT_LINUX OR BHARAT_BUILD_HOST_TESTS))
    add_compile_definitions(BHARAT_COPY_ON_WRITE=1)
endif()

# Add subdirectories

add_subdirectory(core/arch)
add_subdirectory(core/boot)
add_subdirectory(core/hal)
add_subdirectory(core/platform)
if(NOT EXISTS "${CMAKE_SOURCE_DIR}/core/kernel/CMakeLists.txt")
    message(FATAL_ERROR "Missing canonical kernel CMake root: ${CMAKE_SOURCE_DIR}/core/kernel")
endif()
add_subdirectory(core/kernel kernel)
add_subdirectory(core/lib)
add_subdirectory(core/drivers)
add_subdirectory(core/services)
set(BHARAT_USER_ROOT_CANDIDATES
    "${CMAKE_SOURCE_DIR}/experience/user"
    "${CMAKE_SOURCE_DIR}/core/user"
)
set(BHARAT_USER_ROOT "")
foreach(_user_root IN LISTS BHARAT_USER_ROOT_CANDIDATES)
    if(EXISTS "${_user_root}/CMakeLists.txt")
        set(BHARAT_USER_ROOT "${_user_root}")
        if(_user_root MATCHES "/user$" AND NOT _user_root MATCHES "/experience/user$")
            message(WARNING "[migration-warning] Using legacy user root: ${_user_root}")
        endif()
        break()
    endif()
endforeach()
if(NOT BHARAT_USER_ROOT)
    message(FATAL_ERROR "No user root found in experience/user or user")
endif()
add_subdirectory("${BHARAT_USER_ROOT}" "${CMAKE_BINARY_DIR}/bharat_user")
add_subdirectory(core/stacks)
add_subdirectory(core/personalities)

if(BHARAT_BUILD_HOST_TESTS)
    set(BHARAT_TESTS_ROOT_CANDIDATES
        "${CMAKE_SOURCE_DIR}/quality/tests"
        "${CMAKE_SOURCE_DIR}/core/tests"
    )
    set(BHARAT_TESTS_ROOT "")
    foreach(_tests_root IN LISTS BHARAT_TESTS_ROOT_CANDIDATES)
        if(EXISTS "${_tests_root}/CMakeLists.txt")
            set(BHARAT_TESTS_ROOT "${_tests_root}")
            if(_tests_root MATCHES "/tests$" AND NOT _tests_root MATCHES "/quality/tests$")
                message(WARNING "[migration-warning] Using legacy tests root: ${_tests_root}")
            endif()
            break()
        endif()
    endforeach()

    if(NOT BHARAT_TESTS_ROOT)
        message(FATAL_ERROR "No tests root found in quality/tests or tests")
    endif()

    add_subdirectory("${BHARAT_TESTS_ROOT}" "${CMAKE_BINARY_DIR}/bharat_tests")
endif()

# Host-test compatibility targets:
# keep ad-hoc `--target <host-test>` commands non-failing when host tests are disabled.
function(bharat_add_host_test_compat_target target_name guidance_message)
    if(NOT TARGET ${target_name})
        add_custom_target(${target_name}
            COMMAND ${CMAKE_COMMAND} -E echo "${guidance_message}"
        )
    endif()
endfunction()

# Trap syscall target + typo alias compatibility.
if(TARGET test_trap_syscall)
    if(NOT TARGET test_trap_syscal)
        add_custom_target(test_trap_syscal DEPENDS test_trap_syscall)
    endif()
else()
    bharat_add_host_test_compat_target(
        test_trap_syscall
        "Host tests disabled. Set -DBHARAT_BUILD_HOST_TESTS=ON to build trap syscall tests."
    )
    if(NOT TARGET test_trap_syscal)
        add_custom_target(test_trap_syscal DEPENDS test_trap_syscall)
    endif()
endif()

# VM aspace host-test compatibility.
bharat_add_host_test_compat_target(
    test_vmm_aspace
    "Host tests disabled. Set -DBHARAT_BUILD_HOST_TESTS=ON to build test_vmm_aspace."
)

# Automotive subsystem host-test compatibility.
bharat_add_host_test_compat_target(
    test_automotive_subsys
    "Host tests disabled. Reconfigure with -DBHARAT_BUILD_HOST_TESTS=ON to build test_automotive_subsys."
)

# PMM and scheduler host-test compatibility for targeted correctness suites.
bharat_add_host_test_compat_target(
    test_pmm_zone_alloc
    "Host tests disabled. Set -DBHARAT_BUILD_HOST_TESTS=ON to build test_pmm_zone_alloc."
)
bharat_add_host_test_compat_target(
    test_pmm_refpin
    "Host tests disabled. Set -DBHARAT_BUILD_HOST_TESTS=ON to build test_pmm_refpin."
)
bharat_add_host_test_compat_target(
    test_sched_reap
    "Host tests disabled. Set -DBHARAT_BUILD_HOST_TESTS=ON to build test_sched_reap."
)

# Image generation
include(BharatImage)
add_subdirectory(core/stacks/ui/adapters/lvgl)
add_subdirectory(quality/tests/ui)

# Every target exists now, so this reaches each library that ends up in the kernel.
if(TARGET kernel.elf)
    bharat_limit_kernel_registers(kernel.elf)
endif()
