cmake_minimum_required(VERSION 3.20)
project(BharatSDK VERSION 0.1.0 LANGUAGES C)

include(GNUInstallDirs)
option(BHARAT_SDK_BUILD_EXAMPLES "Build Bharat SDK examples" ON)
option(BHARAT_SDK_BUILD_TESTS "Build Bharat SDK host tests" ON)
option(BHARAT_SDK_BUILD_BENCHMARKS "Build HMEM/Tensor SDK benchmarks" OFF)
option(BHARAT_SDK_USERSPACE_PIE "Build NATIVE SDK applications as PIE" OFF)

set(BHARAT_SDK_BACKEND "HOST" CACHE STRING "Bharat SDK backend: HOST or NATIVE")
set_property(CACHE BHARAT_SDK_BACKEND PROPERTY STRINGS HOST NATIVE)

if(NOT BHARAT_SDK_BACKEND MATCHES "^(HOST|NATIVE)$")
    message(FATAL_ERROR "Set BHARAT_SDK_BACKEND explicitly to HOST or NATIVE")
endif()

set(BHARAT_SDK_ARCH "" CACHE STRING "NATIVE SDK target architecture (x86_64, arm64, riscv64, arm32, riscv32)")
set(BHARAT_SDK_PROFILE "" CACHE STRING "NATIVE SDK device profile (for example DESKTOP, EDGE, RTOS)")
set(BHARAT_SDK_MEMORY_MODEL "" CACHE STRING "NATIVE SDK memory model (MMU_FULL, MMU_LITE, MPU_ONLY)")
set(BHARAT_SDK_PERSONALITY "NATIVE" CACHE STRING "NATIVE SDK personality (must be NATIVE)")

if(BHARAT_SDK_BACKEND STREQUAL "NATIVE")
    # ------------------------------------------------------------------
    # NATIVE build identity and authoritative source closure
    # ------------------------------------------------------------------
    set(BHARAT_SDK_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    enable_language(ASM)

    if(NOT CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR
            "NATIVE SDK requires an explicit native/cross toolchain file "
            "(CMAKE_TOOLCHAIN_FILE). Refusing to use the host build environment "
            "without a NATIVE toolchain.")
    endif()
    if(NOT DEFINED CMAKE_C_COMPILER OR "${CMAKE_C_COMPILER}" STREQUAL "")
        message(FATAL_ERROR "NATIVE SDK requires a C compiler in the selected toolchain.")
    endif()
    if(NOT BHARAT_SDK_ARCH)
        message(FATAL_ERROR
            "NATIVE SDK requires BHARAT_SDK_ARCH (one of: x86_64, arm64, riscv64, arm32, riscv32).")
    endif()
    string(TOLOWER "${BHARAT_SDK_ARCH}" _sdk_arch_lower)
    if(_sdk_arch_lower MATCHES "^(aarch64|arm64)$")
        set(BHARAT_SDK_ARCH "arm64")
    elseif(_sdk_arch_lower MATCHES "^(amd64|x64|x86_64)$")
        set(BHARAT_SDK_ARCH "x86_64")
    elseif(_sdk_arch_lower MATCHES "^(rv64|riscv64)$")
        set(BHARAT_SDK_ARCH "riscv64")
    elseif(_sdk_arch_lower MATCHES "^(arm|armv7|armv7a|arm32)$")
        set(BHARAT_SDK_ARCH "arm32")
    elseif(_sdk_arch_lower MATCHES "^(rv32|riscv32)$")
        set(BHARAT_SDK_ARCH "riscv32")
    else()
        message(FATAL_ERROR
            "Unsupported BHARAT_SDK_ARCH='${BHARAT_SDK_ARCH}'; supported: x86_64, arm64, riscv64, arm32, riscv32")
    endif()
    set(BHARAT_SDK_ARCH "${BHARAT_SDK_ARCH}" CACHE STRING "NATIVE SDK target architecture" FORCE)

    if(NOT BHARAT_SDK_PROFILE AND DEFINED BHARAT_DEVICE_PROFILE)
        set(BHARAT_SDK_PROFILE "${BHARAT_DEVICE_PROFILE}")
    endif()
    if(NOT BHARAT_SDK_PROFILE)
        message(FATAL_ERROR "NATIVE SDK requires BHARAT_SDK_PROFILE (or BHARAT_DEVICE_PROFILE).")
    endif()
    string(TOUPPER "${BHARAT_SDK_PROFILE}" BHARAT_SDK_PROFILE)
    set(_known_profiles
        DESKTOP SERVER MOBILE EDGE APPLIANCE DATACENTER NETWORK_APPLIANCE CLOUD
        DRONE ROBOT RTOS AUTOMOBILE AUTOMOTIVE_ECU AUTOMOTIVE_INFOTAINMENT
        EV_AUTOMOBILE MEDICAL LAPTOP IOT MICRO SMALL)
    if(NOT BHARAT_SDK_PROFILE IN_LIST _known_profiles)
        message(FATAL_ERROR
            "Unsupported BHARAT_SDK_PROFILE='${BHARAT_SDK_PROFILE}'. "
            "Supported profiles: ${_known_profiles}")
    endif()
    set(BHARAT_SDK_PROFILE "${BHARAT_SDK_PROFILE}" CACHE STRING "NATIVE SDK device profile" FORCE)

    if(DEFINED BHARAT_PERSONALITY_PROFILE AND NOT BHARAT_PERSONALITY_PROFILE STREQUAL ""
       AND NOT BHARAT_PERSONALITY_PROFILE STREQUAL "NATIVE")
        message(FATAL_ERROR
            "NATIVE SDK only supports BHARAT_PERSONALITY_PROFILE=NATIVE, got '${BHARAT_PERSONALITY_PROFILE}'.")
    endif()
    string(TOUPPER "${BHARAT_SDK_PERSONALITY}" BHARAT_SDK_PERSONALITY)
    if(NOT BHARAT_SDK_PERSONALITY STREQUAL "NATIVE")
        message(FATAL_ERROR
            "NATIVE SDK only supports BHARAT_SDK_PERSONALITY=NATIVE, got '${BHARAT_SDK_PERSONALITY}'.")
    endif()

    if(NOT BHARAT_SDK_MEMORY_MODEL)
        if(BHARAT_SDK_ARCH MATCHES "^(arm32|riscv32)$")
            if(BHARAT_SDK_PROFILE MATCHES "^(RTOS|DRONE|ROBOT)$")
                set(BHARAT_SDK_MEMORY_MODEL "MPU_ONLY")
            else()
                set(BHARAT_SDK_MEMORY_MODEL "MMU_LITE")
            endif()
        else()
            set(BHARAT_SDK_MEMORY_MODEL "MMU_FULL")
        endif()
    endif()
    string(TOUPPER "${BHARAT_SDK_MEMORY_MODEL}" BHARAT_SDK_MEMORY_MODEL)
    if(NOT BHARAT_SDK_MEMORY_MODEL MATCHES "^(MMU_FULL|MMU_LITE|MPU_ONLY)$")
        message(FATAL_ERROR
            "Unsupported BHARAT_SDK_MEMORY_MODEL='${BHARAT_SDK_MEMORY_MODEL}'; use MMU_FULL, MMU_LITE or MPU_ONLY.")
    endif()
    if(BHARAT_SDK_ARCH MATCHES "^(arm32|riscv32)$" AND BHARAT_SDK_MEMORY_MODEL STREQUAL "MMU_FULL")
        message(FATAL_ERROR "Architecture '${BHARAT_SDK_ARCH}' does not support BHARAT_SDK_MEMORY_MODEL=MMU_FULL.")
    endif()
    set(BHARAT_SDK_MEMORY_MODEL "${BHARAT_SDK_MEMORY_MODEL}" CACHE STRING "NATIVE SDK memory model" FORCE)

    # Verify that the selected compiler actually targets the requested architecture.
    set(_compiler_machine "")
    if(DEFINED CMAKE_C_COMPILER_TARGET AND NOT CMAKE_C_COMPILER_TARGET STREQUAL "")
        execute_process(
            COMMAND "${CMAKE_C_COMPILER}" "--target=${CMAKE_C_COMPILER_TARGET}" -dumpmachine
            OUTPUT_VARIABLE _compiler_machine
            ERROR_QUIET)
        string(STRIP "${_compiler_machine}" _compiler_machine)
    endif()
    if(_compiler_machine STREQUAL "")
        execute_process(
            COMMAND "${CMAKE_C_COMPILER}" -dumpmachine
            RESULT_VARIABLE _machine_result
            OUTPUT_VARIABLE _compiler_machine
            ERROR_VARIABLE _machine_error)
        if(NOT _machine_result EQUAL 0)
            message(FATAL_ERROR
                "Cannot determine the target of NATIVE C compiler '${CMAKE_C_COMPILER}': ${_machine_error}")
        endif()
        string(STRIP "${_compiler_machine}" _compiler_machine)
    endif()
    string(TOLOWER "${_compiler_machine}" _machine_lower)
    set(_detected_arch "")
    if(_machine_lower MATCHES "^(x86_64|amd64)")
        set(_detected_arch "x86_64")
    elseif(_machine_lower MATCHES "^(aarch64|arm64)")
        set(_detected_arch "arm64")
    elseif(_machine_lower MATCHES "^riscv64")
        set(_detected_arch "riscv64")
    elseif(_machine_lower MATCHES "^riscv32")
        set(_detected_arch "riscv32")
    elseif(_machine_lower MATCHES "^(arm-|armv|arm[0-9])")
        set(_detected_arch "arm32")
    endif()
    if(_detected_arch STREQUAL "")
        message(FATAL_ERROR
            "Cannot determine architecture from NATIVE compiler target '${_compiler_machine}'.")
    endif()
    if(NOT _detected_arch STREQUAL BHARAT_SDK_ARCH)
        message(FATAL_ERROR
            "NATIVE compiler '${CMAKE_C_COMPILER}' targets '${_compiler_machine}' "
            "(${_detected_arch}), but BHARAT_SDK_ARCH=${BHARAT_SDK_ARCH}. Select a matching toolchain.")
    endif()

    # Authoritative syscall ABI generation, shared with the OS build (not a private table).
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(_syscall_generator "${BHARAT_SDK_REPO_ROOT}/tools/abi/syscall_abi.py")
    if(NOT EXISTS "${_syscall_generator}")
        message(FATAL_ERROR "NATIVE SDK requires the authoritative syscall generator: ${_syscall_generator}")
    endif()
    set(_generated_inc_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
    set(_generated_syscall_dir "${_generated_inc_dir}/bharat/uapi/syscall/generated")
    set(_generated_numbers "${_generated_syscall_dir}/numbers.h")
    set(_generated_def "${_generated_syscall_dir}/table.def")
    set(_generated_inc "${CMAKE_CURRENT_BINARY_DIR}/generated/personalities/native/native_syscall_table.inc")
    file(MAKE_DIRECTORY "${_generated_syscall_dir}" "${CMAKE_CURRENT_BINARY_DIR}/generated/personalities/native")
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${_syscall_generator}" --generate
                --output-inc "${_generated_inc}"
                --output-def "${_generated_def}"
                --output-numbers "${_generated_numbers}"
        WORKING_DIRECTORY "${BHARAT_SDK_REPO_ROOT}"
        RESULT_VARIABLE _syscall_gen_result
        OUTPUT_VARIABLE _syscall_gen_out
        ERROR_VARIABLE _syscall_gen_err)
    if(NOT _syscall_gen_result EQUAL 0 OR NOT EXISTS "${_generated_numbers}")
        message(FATAL_ERROR
            "Failed to generate the authoritative syscall ABI header for the NATIVE SDK:\n"
            "${_syscall_gen_out}\n${_syscall_gen_err}")
    endif()

    set(_syscall_asm "${BHARAT_SDK_REPO_ROOT}/experience/user/sdk/lib/syscall/syscall_${BHARAT_SDK_ARCH}.S")
    set(BHARAT_SDK_NATIVE_CORE_SOURCES
        "${BHARAT_SDK_REPO_ROOT}/core/lib/runtime/src/runtime.c"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/runtime/src/freestanding_string.c"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/runtime/src/divide.c"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/runtime/src/crt0.c"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/syscall/common/syscall.c"
        "${_syscall_asm}"
        "${CMAKE_CURRENT_SOURCE_DIR}/lib/runtime/native_backend.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/lib/runtime/native_support.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/lib/runtime/native_syscall_bridge.c")
    foreach(_required_source IN LISTS BHARAT_SDK_NATIVE_CORE_SOURCES)
        if(NOT EXISTS "${_required_source}")
            message(FATAL_ERROR
                "NATIVE SDK requires the authoritative Bharat-OS runtime artifact: ${_required_source}")
        endif()
    endforeach()

    set(BHARAT_SDK_NATIVE_PRIVATE_INCLUDE_DIRS
        "${BHARAT_SDK_REPO_ROOT}/interface/sdk/lib/internal"
        "${BHARAT_SDK_REPO_ROOT}/interface/include"
        "${BHARAT_SDK_REPO_ROOT}/interface/uapi"
        "${BHARAT_SDK_REPO_ROOT}/core/lib"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/include"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/vm/include"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/runtime/include"
        "${BHARAT_SDK_REPO_ROOT}/core/lib/bharatlibc/include/standard"
        "${_generated_inc_dir}")

    set(_native_arch_compile_options "")
    if(BHARAT_SDK_ARCH STREQUAL "x86_64")
        set(_native_arch_compile_options -m64 -mno-red-zone)
    elseif(BHARAT_SDK_ARCH STREQUAL "arm64")
        set(_native_arch_compile_options -mcmodel=small)
    elseif(BHARAT_SDK_ARCH STREQUAL "riscv64")
        set(_native_arch_compile_options -march=rv64gc -mabi=lp64d -mcmodel=medany)
    elseif(BHARAT_SDK_ARCH STREQUAL "arm32")
        set(_native_arch_compile_options -march=armv7-a -mfloat-abi=soft)
    elseif(BHARAT_SDK_ARCH STREQUAL "riscv32")
        set(_native_arch_compile_options -march=rv32g -mabi=ilp32d -mcmodel=medany)
    endif()

    set(_native_definitions __USER__=1 BHARAT_PERSONALITY_NATIVE=1)
    list(APPEND _native_definitions "BHARAT_PROFILE_${BHARAT_SDK_MEMORY_MODEL}=1")
    list(APPEND _native_definitions "BHARAT_SDK_ARCH_NAME=\"${BHARAT_SDK_ARCH}\"")
    if(BHARAT_SDK_ARCH MATCHES "32$")
        list(APPEND _native_definitions BHARAT_ARCH_32BIT=1)
    else()
        list(APPEND _native_definitions BHARAT_ARCH_64BIT=1)
    endif()

    set(_native_pie OFF)
    if(BHARAT_SDK_USERSPACE_PIE OR BHARAT_SDK_MEMORY_MODEL STREQUAL "MPU_ONLY")
        set(_native_pie ON)
    endif()
    if(BHARAT_USERSPACE_PIE)
        set(_native_pie ON)
    endif()

    set(_native_common_compile_options
        -ffreestanding -fno-builtin -fno-stack-protector
        ${_native_arch_compile_options})
    if(_native_pie)
        set(_native_lib_compile_options ${_native_common_compile_options} -fPIC -ftls-model=local-exec)
        set(_native_app_compile_options ${_native_common_compile_options} -fPIE)
    else()
        set(_native_lib_compile_options ${_native_common_compile_options} -fno-pie -fno-PIC)
        set(_native_app_compile_options ${_native_common_compile_options} -fno-pie -fno-PIC)
    endif()

    if(_native_pie)
        list(APPEND BHARAT_SDK_NATIVE_CORE_SOURCES
            "${BHARAT_SDK_REPO_ROOT}/core/lib/runtime/src/pie_start.c")
        set(_native_link_options
            -nostdlib "LINKER:-pie" "LINKER:--no-dynamic-linker" "LINKER:-z,norelro"
            "LINKER:-z,noexecstack" "LINKER:-z,text" "LINKER:-z,max-page-size=4096"
            "LINKER:--entry=bharat_pie_start" "LINKER:-u,bharat_pie_start")
    else()
        set(_native_link_options -nostdlib "LINKER:-no-pie" "LINKER:-z,noexecstack" "LINKER:-u,_start")
        if(BHARAT_SDK_ARCH STREQUAL "x86_64")
            if(CMAKE_C_COMPILER_ID MATCHES "Clang")
                list(APPEND _native_link_options "LINKER:--image-base=0x40000000")
            else()
                list(APPEND _native_link_options "LINKER:-Ttext-segment=0x40000000")
            endif()
        endif()
    endif()
    message(STATUS "Bharat SDK NATIVE identity: arch=${BHARAT_SDK_ARCH} profile=${BHARAT_SDK_PROFILE} memory_model=${BHARAT_SDK_MEMORY_MODEL} pie=${_native_pie}")
else()
    # HOST architecture identity is the build machine, recorded for package checks.
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _host_arch_lower)
    if(_host_arch_lower MATCHES "^(x86_64|amd64)")
        set(BHARAT_SDK_ARCH "x86_64")
    elseif(_host_arch_lower MATCHES "^(aarch64|arm64)")
        set(BHARAT_SDK_ARCH "arm64")
    elseif(_host_arch_lower MATCHES "^riscv64")
        set(BHARAT_SDK_ARCH "riscv64")
    elseif(_host_arch_lower MATCHES "^riscv32")
        set(BHARAT_SDK_ARCH "riscv32")
    elseif(_host_arch_lower MATCHES "^(arm|armv)")
        set(BHARAT_SDK_ARCH "arm32")
    else()
        set(BHARAT_SDK_ARCH "${_host_arch_lower}")
    endif()
    if(NOT BHARAT_SDK_PROFILE)
        set(BHARAT_SDK_PROFILE "HOST")
    endif()
    if(NOT BHARAT_SDK_MEMORY_MODEL)
        set(BHARAT_SDK_MEMORY_MODEL "HOST")
    endif()
endif()

set(BHARAT_HMEM_BACKEND_SOURCE lib/memory/hmem_host.c)
set(BHARAT_CORE_BACKEND_SOURCE lib/runtime/host_backend.c)
set(BHARAT_THREAD_BACKEND_SOURCE lib/process/thread_host.c)
if(BHARAT_SDK_BACKEND STREQUAL "NATIVE")
    set(BHARAT_HMEM_BACKEND_SOURCE lib/memory/hmem_native.c)
    set(BHARAT_CORE_BACKEND_SOURCE lib/runtime/native_backend.c)
    set(BHARAT_THREAD_BACKEND_SOURCE lib/process/thread_native.c)
endif()

message(STATUS "Bharat SDK HMEM backend: ${BHARAT_SDK_BACKEND}")

set(BHARAT_CORE_SOURCES lib/runtime/core.c ${BHARAT_CORE_BACKEND_SOURCE})
if(BHARAT_SDK_BACKEND STREQUAL "NATIVE")
    list(APPEND BHARAT_CORE_SOURCES ${BHARAT_SDK_NATIVE_CORE_SOURCES})
endif()
add_library(bharat_core STATIC ${BHARAT_CORE_SOURCES})
add_library(Bharat::core ALIAS bharat_core)
set_target_properties(bharat_core PROPERTIES EXPORT_NAME core)
target_compile_features(bharat_core PUBLIC c_std_11)
target_compile_definitions(bharat_core PUBLIC BHARAT_SDK_BACKEND_${BHARAT_SDK_BACKEND}=1)
target_include_directories(bharat_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../uapi>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_include_directories(bharat_core PRIVATE lib/internal)

add_library(bharat_process STATIC lib/process/process.c lib/process/thread.c
    ${BHARAT_THREAD_BACKEND_SOURCE})
add_library(Bharat::process ALIAS bharat_process)
set_target_properties(bharat_process PROPERTIES EXPORT_NAME process)
add_library(bharat_ipc STATIC lib/ipc/ipc.c)
add_library(Bharat::ipc ALIAS bharat_ipc)
set_target_properties(bharat_ipc PROPERTIES EXPORT_NAME ipc)
add_library(bharat_device STATIC lib/device/device.c lib/device/sensor.c lib/device/actuator.c)
add_library(Bharat::device ALIAS bharat_device)
set_target_properties(bharat_device PROPERTIES EXPORT_NAME device)
add_library(bharat_cap STATIC lib/capability/capability.c)
add_library(Bharat::cap ALIAS bharat_cap)
set_target_properties(bharat_cap PROPERTIES EXPORT_NAME cap)
foreach(component process ipc device cap)
    target_compile_features(bharat_${component} PUBLIC c_std_11)
    target_include_directories(bharat_${component} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../uapi>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_include_directories(bharat_${component} PRIVATE lib/internal)
    target_link_libraries(bharat_${component} PUBLIC bharat_core)
endforeach()

if(BHARAT_SDK_BACKEND STREQUAL "HOST")
    set(THREADS_PREFER_PTHREAD_FLAG ON)
    find_package(Threads REQUIRED)
    target_link_libraries(bharat_process PRIVATE Threads::Threads)
endif()

add_library(bharat_compute STATIC ${BHARAT_HMEM_BACKEND_SOURCE} lib/compute/tensor.c)
add_library(Bharat::compute ALIAS bharat_compute)
set_target_properties(bharat_compute PROPERTIES EXPORT_NAME compute)
target_compile_features(bharat_compute PUBLIC c_std_11)
target_compile_definitions(bharat_compute PUBLIC BHARAT_SDK_BACKEND_${BHARAT_SDK_BACKEND}=1)
target_include_directories(bharat_compute PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../uapi>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

add_library(bharat_sdk INTERFACE)
add_library(Bharat::sdk ALIAS bharat_sdk)
set_target_properties(bharat_sdk PROPERTIES EXPORT_NAME sdk)
target_compile_definitions(bharat_sdk INTERFACE BHARAT_SDK_BACKEND_${BHARAT_SDK_BACKEND}=1)
if(BHARAT_SDK_BACKEND STREQUAL "NATIVE")
    target_link_libraries(bharat_compute PUBLIC bharat_core)
    target_link_libraries(bharat_sdk INTERFACE
        bharat_compute bharat_process bharat_ipc bharat_device bharat_cap bharat_core)
    foreach(component core process ipc device cap compute)
        target_compile_options(bharat_${component} PRIVATE ${_native_lib_compile_options})
        target_compile_definitions(bharat_${component} PRIVATE ${_native_definitions})
        target_include_directories(bharat_${component} PRIVATE ${BHARAT_SDK_NATIVE_PRIVATE_INCLUDE_DIRS})
    endforeach()
    target_compile_options(bharat_sdk INTERFACE ${_native_app_compile_options})
    target_compile_definitions(bharat_sdk INTERFACE ${_native_definitions})
    target_link_options(bharat_sdk INTERFACE ${_native_link_options})
else()
    target_link_libraries(bharat_sdk INTERFACE
        bharat_core bharat_process bharat_ipc bharat_device bharat_cap bharat_compute)
endif()

if(BHARAT_SDK_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(BHARAT_SDK_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
if(BHARAT_SDK_BUILD_BENCHMARKS)
    add_subdirectory(../../experience/apps/bench_hmem_tensor
                     ${CMAKE_CURRENT_BINARY_DIR}/bench_hmem_tensor)
endif()

install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
# Approved public UAPI dependencies only; do not install the interface tree.
install(FILES ../uapi/bharat/memory/hmem.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/bharat/memory)
install(FILES
    ../include/bharat/uapi/device/sensor.h
    ../include/bharat/uapi/device/actuator.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/bharat/uapi/device)
install(TARGETS bharat_core bharat_process bharat_ipc bharat_device bharat_cap bharat_compute bharat_sdk
    EXPORT BharatSDKTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(EXPORT BharatSDKTargets NAMESPACE Bharat:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/BharatSDK)
include(CMakePackageConfigHelpers)
configure_package_config_file(cmake/BharatSDKConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/BharatSDKConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/BharatSDK)
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/BharatSDKConfigVersion.cmake
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/BharatSDKConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/BharatSDKConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/BharatSDK)
