# Installed CMake package consumer and relocation check.
if(NOT DEFINED SDK_BINARY_DIR OR NOT DEFINED TEST_ROOT OR NOT DEFINED CONSUMER_SOURCE
   OR NOT DEFINED C_COMPILER OR NOT DEFINED CONSUMER_EXECUTABLE_NAME)
    message(FATAL_ERROR "check_cmake_consumer requires SDK_BINARY_DIR, TEST_ROOT, CONSUMER_SOURCE, C_COMPILER and CONSUMER_EXECUTABLE_NAME")
endif()
if(NOT DEFINED RUN_CONSUMER)
    set(RUN_CONSUMER TRUE)
endif()

set(_prefix_a "${TEST_ROOT}/prefix-a")
set(_prefix_b "${TEST_ROOT}/prefix-b")
set(_build_a "${TEST_ROOT}/consumer-a")
set(_build_b "${TEST_ROOT}/consumer-b")
set(_build_bad_a "${TEST_ROOT}/consumer-bad-backend")
set(_build_bad_b "${TEST_ROOT}/consumer-bad-env-backend")
set(_build_bad_arch "${TEST_ROOT}/consumer-bad-arch")
file(REMOVE_RECURSE "${TEST_ROOT}")
file(MAKE_DIRECTORY "${TEST_ROOT}")

set(_install_cmd "${CMAKE_COMMAND}" --install "${SDK_BINARY_DIR}" --prefix "${_prefix_a}")
if(DEFINED CONFIG AND NOT "${CONFIG}" STREQUAL "")
    list(APPEND _install_cmd --config "${CONFIG}")
endif()
execute_process(COMMAND ${_install_cmd}
    RESULT_VARIABLE _install_result OUTPUT_VARIABLE _install_out ERROR_VARIABLE _install_err)
if(NOT _install_result EQUAL 0)
    message(FATAL_ERROR "SDK install failed:\n${_install_out}\n${_install_err}")
endif()

file(GLOB_RECURSE _installed_cmake "${_prefix_a}/*.cmake")
foreach(_file IN LISTS _installed_cmake)
    file(READ "${_file}" _content)
    if(DEFINED SDK_SOURCE AND NOT "${SDK_SOURCE}" STREQUAL "")
        string(FIND "${_content}" "${SDK_SOURCE}" _source_pos)
        if(NOT _source_pos EQUAL -1)
            message(FATAL_ERROR "Installed CMake file contains source-tree path: ${_file}")
        endif()
    endif()
    string(FIND "${_content}" "interface/sdk/include" _leak_pos)
    if(NOT _leak_pos EQUAL -1)
        message(FATAL_ERROR "Installed CMake file leaks source-tree include path: ${_file}")
    endif()
endforeach()

function(configure_consumer build_dir prefix)
    set(_cfg_cmd "${CMAKE_COMMAND}" -S "${CONSUMER_SOURCE}" -B "${build_dir}"
        "-DCMAKE_PREFIX_PATH=${prefix}"
        "-DCMAKE_C_COMPILER=${C_COMPILER}")
    if(DEFINED TOOLCHAIN_FILE AND NOT "${TOOLCHAIN_FILE}" STREQUAL "")
        list(APPEND _cfg_cmd "-DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_FILE}")
    endif()
    execute_process(COMMAND ${_cfg_cmd}
        RESULT_VARIABLE _cfg_result OUTPUT_VARIABLE _cfg_out ERROR_VARIABLE _cfg_err)
    if(NOT _cfg_result EQUAL 0)
        message(FATAL_ERROR "Consumer configure failed with prefix ${prefix}:\n${_cfg_out}\n${_cfg_err}")
    endif()
endfunction()

function(run_consumer build_dir prefix)
    configure_consumer("${build_dir}" "${prefix}")
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build_dir}"
        RESULT_VARIABLE _build_result OUTPUT_VARIABLE _build_out ERROR_VARIABLE _build_err)
    if(NOT _build_result EQUAL 0)
        message(FATAL_ERROR "Consumer build failed with prefix ${prefix}:\n${_build_out}\n${_build_err}")
    endif()
    set(_exe "${build_dir}/${CONSUMER_EXECUTABLE_NAME}")
    if(RUN_CONSUMER)
        execute_process(COMMAND "${_exe}"
            WORKING_DIRECTORY "${build_dir}"
            RESULT_VARIABLE _run_result OUTPUT_VARIABLE _run_out ERROR_VARIABLE _run_err)
        if(NOT _run_result EQUAL 0)
            message(FATAL_ERROR "Consumer run failed with prefix ${prefix} (code ${_run_result}):\n${_run_out}\n${_run_err}")
        endif()
    else()
        if(NOT EXISTS "${_exe}")
            message(FATAL_ERROR "Native consumer executable was not produced: ${_exe}")
        endif()
        if(DEFINED EXPECTED_ARCH AND NOT "${EXPECTED_ARCH}" STREQUAL "")
            if(NOT DEFINED PYTHON_EXECUTABLE OR NOT DEFINED REPO_ROOT)
                message(FATAL_ERROR "Native ELF identity check requires PYTHON_EXECUTABLE and REPO_ROOT")
            endif()
            execute_process(COMMAND "${PYTHON_EXECUTABLE}" -c
                "import sys; from pathlib import Path; sys.path.insert(0, sys.argv[1]); from tools.sdk.sdk_checks import inspect_elf_identity_bytes; result = inspect_elf_identity_bytes(Path(sys.argv[2]).read_bytes()); assert result['valid'] and result['architecture'] == sys.argv[3], result"
                "${REPO_ROOT}" "${_exe}" "${EXPECTED_ARCH}"
                RESULT_VARIABLE _elf_result OUTPUT_VARIABLE _elf_out ERROR_VARIABLE _elf_err)
            if(NOT _elf_result EQUAL 0)
                message(FATAL_ERROR "Native consumer ELF identity check failed for ${_exe}:\n${_elf_out}\n${_elf_err}")
            endif()
        endif()
    endif()
endfunction()

run_consumer("${_build_a}" "${_prefix_a}")

# Relocate the installed SDK and remove the original prefix before rebuilding.
file(MAKE_DIRECTORY "${_prefix_b}")
file(COPY "${_prefix_a}/" DESTINATION "${_prefix_b}")
file(REMOVE_RECURSE "${_prefix_a}")
run_consumer("${_build_b}" "${_prefix_b}")

if(DEFINED BACKEND AND "${BACKEND}" STREQUAL "HOST")
    set(_other_backend "NATIVE")
else()
    set(_other_backend "HOST")
endif()
function(expect_configure_failure build_dir prefix expected_message)
    set(_cfg_cmd "${CMAKE_COMMAND}" -S "${CONSUMER_SOURCE}" -B "${build_dir}"
        "-DCMAKE_PREFIX_PATH=${prefix}"
        "-DCMAKE_C_COMPILER=${C_COMPILER}" ${ARGN})
    if(DEFINED TOOLCHAIN_FILE AND NOT "${TOOLCHAIN_FILE}" STREQUAL "")
        list(APPEND _cfg_cmd "-DCMAKE_TOOLCHAIN_FILE=${TOOLCHAIN_FILE}")
    endif()
    execute_process(COMMAND ${_cfg_cmd}
        RESULT_VARIABLE _bad_result OUTPUT_VARIABLE _bad_out ERROR_VARIABLE _bad_err)
    if(_bad_result EQUAL 0)
        message(FATAL_ERROR "Consumer accepted invalid configuration: ${ARGN}")
    endif()
    if(NOT "${_bad_out}${_bad_err}" MATCHES "${expected_message}")
        message(FATAL_ERROR "Invalid configuration failed without a clear '${expected_message}' message:\n${_bad_out}\n${_bad_err}")
    endif()
endfunction()

expect_configure_failure("${_build_bad_a}" "${_prefix_b}" "backend"
    "-DBharatSDK_BACKEND=${_other_backend}")
expect_configure_failure("${_build_bad_b}" "${_prefix_b}" "backend"
    "-DBHARAT_SDK_BACKEND=${_other_backend}")

if(DEFINED BACKEND AND "${BACKEND}" STREQUAL "NATIVE" AND DEFINED EXPECTED_ARCH AND NOT "${EXPECTED_ARCH}" STREQUAL "")
    if("${EXPECTED_ARCH}" STREQUAL "arm64")
        set(_other_arch "x86_64")
    else()
        set(_other_arch "arm64")
    endif()
    expect_configure_failure("${_build_bad_arch}" "${_prefix_b}" "architecture"
        "-DBharatSDK_ARCH=${_other_arch}")
endif()

message(STATUS "BharatSDK consumer and relocation checks passed")
