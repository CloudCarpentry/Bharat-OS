# Installed CMake package consumer and relocation check.
if(NOT DEFINED SDK_BINARY_DIR OR NOT DEFINED TEST_ROOT OR NOT DEFINED CONSUMER_SOURCE
   OR NOT DEFINED C_COMPILER OR NOT DEFINED CONSUMER_EXECUTABLE_NAME)
    message(FATAL_ERROR "check_cmake_consumer requires SDK_BINARY_DIR, TEST_ROOT, CONSUMER_SOURCE, C_COMPILER and CONSUMER_EXECUTABLE_NAME")
endif()

set(_prefix_a "${TEST_ROOT}/prefix-a")
set(_prefix_b "${TEST_ROOT}/prefix-b")
set(_build_a "${TEST_ROOT}/consumer-a")
set(_build_b "${TEST_ROOT}/consumer-b")
set(_build_bad_a "${TEST_ROOT}/consumer-bad-backend")
set(_build_bad_b "${TEST_ROOT}/consumer-bad-env-backend")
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

function(run_consumer build_dir prefix)
    execute_process(COMMAND "${CMAKE_COMMAND}" -S "${CONSUMER_SOURCE}" -B "${build_dir}"
        "-DCMAKE_PREFIX_PATH=${prefix}"
        "-DCMAKE_C_COMPILER=${C_COMPILER}"
        RESULT_VARIABLE _cfg_result OUTPUT_VARIABLE _cfg_out ERROR_VARIABLE _cfg_err)
    if(NOT _cfg_result EQUAL 0)
        message(FATAL_ERROR "Consumer configure failed with prefix ${prefix}:\n${_cfg_out}\n${_cfg_err}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build_dir}"
        RESULT_VARIABLE _build_result OUTPUT_VARIABLE _build_out ERROR_VARIABLE _build_err)
    if(NOT _build_result EQUAL 0)
        message(FATAL_ERROR "Consumer build failed with prefix ${prefix}:\n${_build_out}\n${_build_err}")
    endif()
    execute_process(COMMAND "${build_dir}/${CONSUMER_EXECUTABLE_NAME}"
        WORKING_DIRECTORY "${build_dir}"
        RESULT_VARIABLE _run_result OUTPUT_VARIABLE _run_out ERROR_VARIABLE _run_err)
    if(NOT _run_result EQUAL 0)
        message(FATAL_ERROR "Consumer run failed with prefix ${prefix} (code ${_run_result}):\n${_run_out}\n${_run_err}")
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
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${CONSUMER_SOURCE}" -B "${_build_bad_a}"
    "-DCMAKE_PREFIX_PATH=${_prefix_b}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}"
    "-DBharatSDK_BACKEND=${_other_backend}"
    RESULT_VARIABLE _bad_result OUTPUT_VARIABLE _bad_out ERROR_VARIABLE _bad_err)
if(_bad_result EQUAL 0)
    message(FATAL_ERROR "Consumer accepted mismatched BharatSDK_BACKEND=${_other_backend}")
endif()
if(NOT "${_bad_out}${_bad_err}" MATCHES "backend")
    message(FATAL_ERROR "Backend mismatch failed without a clear message:\n${_bad_out}\n${_bad_err}")
endif()

execute_process(COMMAND "${CMAKE_COMMAND}" -S "${CONSUMER_SOURCE}" -B "${_build_bad_b}"
    "-DCMAKE_PREFIX_PATH=${_prefix_b}"
    "-DCMAKE_C_COMPILER=${C_COMPILER}"
    "-DBHARAT_SDK_BACKEND=${_other_backend}"
    RESULT_VARIABLE _bad_env_result OUTPUT_VARIABLE _bad_env_out ERROR_VARIABLE _bad_env_err)
if(_bad_env_result EQUAL 0)
    message(FATAL_ERROR "Consumer accepted mismatched BHARAT_SDK_BACKEND=${_other_backend}")
endif()
if(NOT "${_bad_env_out}${_bad_env_err}" MATCHES "backend")
    message(FATAL_ERROR "BHARAT_SDK_BACKEND mismatch failed without a clear message:\n${_bad_env_out}\n${_bad_env_err}")
endif()

message(STATUS "BharatSDK consumer and relocation checks passed")
