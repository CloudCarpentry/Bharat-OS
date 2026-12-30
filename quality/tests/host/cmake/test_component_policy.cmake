cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED REPO_ROOT)
    message(FATAL_ERROR "REPO_ROOT is required")
endif()

if(NOT DEFINED WORK_DIR)
    set(WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/policy_matrix")
endif()

file(MAKE_DIRECTORY "${WORK_DIR}")

function(register_codemodel_query build_dir)
    set(query_dir "${build_dir}/.cmake/api/v1/query/client-bhqa015")
    file(MAKE_DIRECTORY "${query_dir}")
    file(WRITE "${query_dir}/query.json"
        "{\"requests\":[{\"kind\":\"codemodel\",\"version\":2}]}\n")
endfunction()

function(get_latest_index build_dir out_index out_hash)
    file(GLOB index_files "${build_dir}/.cmake/api/v1/reply/index-*.json")
    if(index_files)
        list(SORT index_files)
        list(GET index_files -1 latest_index)
        file(SHA256 "${latest_index}" latest_hash)
    else()
        set(latest_index "")
        set(latest_hash "")
    endif()
    set(${out_index} "${latest_index}" PARENT_SCOPE)
    set(${out_hash} "${latest_hash}" PARENT_SCOPE)
endfunction()

function(assert_current_codemodel build_dir case_name expected_windows expected_linux previous_index previous_hash)
    set(reply_dir "${build_dir}/.cmake/api/v1/reply")
    get_latest_index("${build_dir}" current_index current_hash)
    if(NOT current_index)
        message(FATAL_ERROR "Case '${case_name}' has no CMake File API index")
    endif()
    if(current_index STREQUAL previous_index AND current_hash STREQUAL previous_hash)
        message(FATAL_ERROR "Case '${case_name}' did not produce fresh File API evidence")
    endif()

    file(READ "${current_index}" index_json)
    string(JSON response_count ERROR_VARIABLE json_error
        LENGTH "${index_json}" reply client-bhqa015 query.json responses)
    if(json_error OR NOT response_count EQUAL 1)
        message(FATAL_ERROR
            "Case '${case_name}' has invalid current File API responses: ${json_error}")
    endif()
    string(JSON response_kind GET "${index_json}"
        reply client-bhqa015 query.json responses 0 kind)
    string(JSON codemodel_file GET "${index_json}"
        reply client-bhqa015 query.json responses 0 jsonFile)
    string(JSON major_version GET "${index_json}"
        reply client-bhqa015 query.json responses 0 version major)
    if(NOT response_kind STREQUAL "codemodel" OR NOT major_version EQUAL 2)
        message(FATAL_ERROR "Case '${case_name}' did not return a codemodel v2 response")
    endif()
    if(NOT EXISTS "${reply_dir}/${codemodel_file}")
        message(FATAL_ERROR
            "Case '${case_name}' current codemodel file is missing: ${codemodel_file}")
    endif()

    file(READ "${reply_dir}/${codemodel_file}" codemodel_json)
    string(JSON configuration_count ERROR_VARIABLE json_error
        LENGTH "${codemodel_json}" configurations)
    if(json_error OR NOT configuration_count EQUAL 1)
        message(FATAL_ERROR "Case '${case_name}' has invalid codemodel configurations")
    endif()
    string(JSON target_count ERROR_VARIABLE json_error
        LENGTH "${codemodel_json}" configurations 0 targets)
    if(json_error OR target_count LESS 1)
        message(FATAL_ERROR "Case '${case_name}' current codemodel has no targets")
    endif()

    set(target_names)
    math(EXPR last_target "${target_count} - 1")
    foreach(target_index RANGE 0 ${last_target})
        string(JSON target_name GET "${codemodel_json}"
            configurations 0 targets ${target_index} name)
        string(JSON target_id GET "${codemodel_json}"
            configurations 0 targets ${target_index} id)
        string(JSON target_file GET "${codemodel_json}"
            configurations 0 targets ${target_index} jsonFile)
        if(NOT EXISTS "${reply_dir}/${target_file}")
            message(FATAL_ERROR
                "Case '${case_name}' target '${target_name}' has no target detail")
        endif()
        file(READ "${reply_dir}/${target_file}" target_json)
        string(JSON detail_name ERROR_VARIABLE json_error GET "${target_json}" name)
        if(json_error OR NOT detail_name STREQUAL target_name)
            message(FATAL_ERROR "Case '${case_name}' target detail mismatch for '${target_name}'")
        endif()
        string(JSON detail_id ERROR_VARIABLE json_error GET "${target_json}" id)
        if(json_error OR NOT detail_id STREQUAL target_id)
            message(FATAL_ERROR "Case '${case_name}' target ID mismatch for '${target_name}'")
        endif()
        list(APPEND target_names "${target_name}")
    endforeach()

    foreach(required_target kernel.elf bharatos_personality_native bharatos_personality_runtime)
        if(NOT required_target IN_LIST target_names)
            message(FATAL_ERROR
                "Case '${case_name}' current codemodel is missing '${required_target}'")
        endif()
    endforeach()
    foreach(personality linux windows)
        if(personality STREQUAL "linux")
            set(expected_enabled "${expected_linux}")
        else()
            set(expected_enabled "${expected_windows}")
        endif()
        foreach(suffix abi compat)
            if(suffix STREQUAL "abi")
                set(target_name "bharatos_personality_abi_${personality}")
            else()
                set(target_name "bharatos_personality_${personality}")
            endif()
            if(expected_enabled AND NOT target_name IN_LIST target_names)
                message(FATAL_ERROR "Case '${case_name}' expected current target '${target_name}'")
            elseif(NOT expected_enabled AND target_name IN_LIST target_names)
                message(FATAL_ERROR "Case '${case_name}' unexpectedly contains '${target_name}'")
            endif()
        endforeach()
    endforeach()
endfunction()

function(run_policy_case case_name expected_result)
    set(options)
    set(oneValueArgs EXPECT_WINDOWS EXPECT_LINUX_COMPONENTS)
    set(multiValueArgs CMAKE_ARGS)
    cmake_parse_arguments(RPC "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    set(case_build_dir "${WORK_DIR}/${case_name}")
    file(REMOVE_RECURSE "${case_build_dir}")
    register_codemodel_query("${case_build_dir}")

    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -S "${REPO_ROOT}"
            -B "${case_build_dir}"
            -DCMAKE_BUILD_TYPE=Release
            -DBHARAT_BUILD_HOST_TESTS=OFF
            -DBHARAT_ENABLE_DMA_MAP=ON
            ${RPC_CMAKE_ARGS}
        RESULT_VARIABLE case_result
        OUTPUT_VARIABLE case_stdout
        ERROR_VARIABLE case_stderr
    )

    if(expected_result STREQUAL "PASS")
        if(NOT case_result EQUAL 0)
            message(FATAL_ERROR
                "Case '${case_name}' expected PASS but failed.\n"
                "stdout:\n${case_stdout}\n"
                "stderr:\n${case_stderr}\n"
            )
        endif()
        file(STRINGS "${case_build_dir}/CMakeCache.txt" configured_windows
            REGEX "^BHARAT_ENABLE_SUBSYS_WINDOWS:BOOL=")
        file(STRINGS "${case_build_dir}/CMakeCache.txt" configured_linux
            REGEX "^BHARAT_ENABLE_SUBSYS_LINUX:BOOL=")
        file(STRINGS "${case_build_dir}/CMakeCache.txt" configured_linux_compat
            REGEX "^BHARAT_ENABLE_COMPAT_LINUX:BOOL=")
        string(REGEX REPLACE "^[^=]+=" "" configured_windows "${configured_windows}")
        string(REGEX REPLACE "^[^=]+=" "" configured_linux "${configured_linux}")
        string(REGEX REPLACE "^[^=]+=" "" configured_linux_compat "${configured_linux_compat}")
        if(configured_linux STREQUAL "ON" AND configured_linux_compat STREQUAL "ON")
            set(configured_linux_components ON)
        else()
            set(configured_linux_components OFF)
        endif()
        if(DEFINED RPC_EXPECT_LINUX_COMPONENTS AND
           NOT configured_linux_components STREQUAL RPC_EXPECT_LINUX_COMPONENTS)
            message(FATAL_ERROR
                "Case '${case_name}' expected Linux components "
                "${RPC_EXPECT_LINUX_COMPONENTS}, got ${configured_linux_components}")
        endif()
        assert_current_codemodel(
            "${case_build_dir}" "${case_name}"
            "${configured_windows}" "${configured_linux_components}" "" ""
        )
        if(DEFINED RPC_EXPECT_WINDOWS)
            file(STRINGS "${case_build_dir}/CMakeCache.txt" windows_setting
                REGEX "^BHARAT_ENABLE_SUBSYS_WINDOWS:BOOL=")
            if(NOT windows_setting STREQUAL
               "BHARAT_ENABLE_SUBSYS_WINDOWS:BOOL=${RPC_EXPECT_WINDOWS}")
                message(FATAL_ERROR
                    "Case '${case_name}' expected Windows selection "
                    "${RPC_EXPECT_WINDOWS}, got '${windows_setting}'"
                )
            endif()
        endif()
    elseif(expected_result STREQUAL "FAIL")
        if(case_result EQUAL 0)
            message(FATAL_ERROR "Case '${case_name}' expected FAIL but configure succeeded")
        endif()
    else()
        message(FATAL_ERROR "Unknown expected_result='${expected_result}'")
    endif()
endfunction()

function(run_switch_step case_name build_dir expected_windows expected_linux)
    set(options)
    set(multiValueArgs CMAKE_ARGS)
    cmake_parse_arguments(RSS "${options}" "" "${multiValueArgs}" ${ARGN})

    get_latest_index("${build_dir}" previous_index previous_hash)
    register_codemodel_query("${build_dir}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -S "${REPO_ROOT}"
            -B "${build_dir}"
            -DCMAKE_BUILD_TYPE=Release
            -DBHARAT_BUILD_HOST_TESTS=OFF
            -DBHARAT_ENABLE_DMA_MAP=ON
            ${RSS_CMAKE_ARGS}
        RESULT_VARIABLE case_result
        OUTPUT_VARIABLE case_stdout
        ERROR_VARIABLE case_stderr
    )
    if(NOT case_result EQUAL 0)
        message(FATAL_ERROR
            "Switch case '${case_name}' failed to configure.\n"
            "stdout:\n${case_stdout}\n"
            "stderr:\n${case_stderr}\n"
        )
    endif()
    assert_current_codemodel(
        "${build_dir}" "${case_name}"
        "${expected_windows}" "${expected_linux}"
        "${previous_index}" "${previous_hash}"
    )
endfunction()

run_policy_case(lowercase_profile_personality_normalized PASS
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=automotive_ecu
        -DBHARAT_PERSONALITY_PROFILE=linux
        -DBHARAT_TARGET_BOARD=qemu-virt-riscv64
)

run_policy_case(automotive_infotainment_forces_required_network_service PASS
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=AUTOMOTIVE_INFOTAINMENT
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_SERVICE_NETWORK=OFF
)

run_policy_case(invalid_personality_rejected FAIL
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=legacy
)

run_policy_case(native_full_mmu_excludes_windows_by_default PASS
    EXPECT_WINDOWS OFF
    EXPECT_LINUX_COMPONENTS OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

run_policy_case(native_full_mmu_explicitly_disables_windows PASS
    EXPECT_WINDOWS OFF
    EXPECT_LINUX_COMPONENTS OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=OFF
        -DBHARAT_ENABLE_COMPAT_LINUX=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

run_policy_case(native_full_mmu_can_opt_in_to_windows PASS
    EXPECT_WINDOWS ON
    EXPECT_LINUX_COMPONENTS OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=ON
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

run_policy_case(windows_profile_enables_windows PASS
    EXPECT_WINDOWS ON
    EXPECT_LINUX_COMPONENTS OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=WINDOWS
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

run_policy_case(native_mmu_lite_excludes_windows PASS
    EXPECT_WINDOWS OFF
    EXPECT_LINUX_COMPONENTS OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=EDGE
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_PROFILE_MMU_FULL=OFF
        -DBHARAT_PROFILE_MMU_LITE=ON
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

run_policy_case(native_mpu_excludes_windows PASS
    EXPECT_WINDOWS OFF
    EXPECT_LINUX_COMPONENTS OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=RTOS
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_PROFILE_MMU_FULL=OFF
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=ON
)

run_policy_case(linux_profile_selects_linux_abi PASS
    EXPECT_WINDOWS OFF
    EXPECT_LINUX_COMPONENTS ON
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=LINUX
        -DBHARAT_ENABLE_COMPAT_LINUX=ON
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

set(windows_switch_dir "${WORK_DIR}/switch_windows")
file(REMOVE_RECURSE "${windows_switch_dir}")
run_switch_step(windows_enabled "${windows_switch_dir}" ON OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=ON
        -DBHARAT_ENABLE_COMPAT_LINUX=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)
run_switch_step(windows_enabled_to_disabled "${windows_switch_dir}" OFF OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=OFF
        -DBHARAT_ENABLE_COMPAT_LINUX=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

set(linux_switch_dir "${WORK_DIR}/switch_linux_to_native")
file(REMOVE_RECURSE "${linux_switch_dir}")
run_switch_step(linux_enabled "${linux_switch_dir}" OFF ON
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=LINUX
        -DBHARAT_ENABLE_COMPAT_LINUX=ON
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)
run_switch_step(linux_to_native_only "${linux_switch_dir}" OFF OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_COMPAT_LINUX=OFF
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)

set(native_switch_dir "${WORK_DIR}/switch_native_to_windows")
file(REMOVE_RECURSE "${native_switch_dir}")
run_switch_step(native_only "${native_switch_dir}" OFF OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=NATIVE
        -DBHARAT_ENABLE_COMPAT_LINUX=OFF
        -DBHARAT_ENABLE_SUBSYS_WINDOWS=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)
run_switch_step(native_to_windows_profile "${native_switch_dir}" ON OFF
    CMAKE_ARGS
        -DBHARAT_DEVICE_PROFILE=DESKTOP
        -DBHARAT_PERSONALITY_PROFILE=WINDOWS
        -DBHARAT_ENABLE_COMPAT_LINUX=OFF
        -DBHARAT_PROFILE_MMU_FULL=ON
        -DBHARAT_PROFILE_MMU_LITE=OFF
        -DBHARAT_PROFILE_MPU_ONLY=OFF
)
