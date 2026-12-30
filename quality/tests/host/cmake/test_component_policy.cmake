cmake_minimum_required(VERSION 3.20)

if(NOT DEFINED REPO_ROOT)
    message(FATAL_ERROR "REPO_ROOT is required")
endif()

if(NOT DEFINED WORK_DIR)
    set(WORK_DIR "${CMAKE_CURRENT_BINARY_DIR}/policy_matrix")
endif()

file(MAKE_DIRECTORY "${WORK_DIR}")

function(run_policy_case case_name expected_result)
    set(options)
    set(oneValueArgs EXPECT_WINDOWS EXPECT_LINUX_COMPONENTS)
    set(multiValueArgs CMAKE_ARGS)
    cmake_parse_arguments(RPC "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    set(case_build_dir "${WORK_DIR}/${case_name}")
    file(REMOVE_RECURSE "${case_build_dir}")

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
            if(RPC_EXPECT_WINDOWS STREQUAL "ON" AND
               (NOT EXISTS "${case_build_dir}/core/personalities/abi/windows" OR
                NOT EXISTS "${case_build_dir}/core/personalities/compat/windows"))
                message(FATAL_ERROR
                    "Case '${case_name}' enabled Windows but did not configure its ABI and compatibility targets")
            elseif(RPC_EXPECT_WINDOWS STREQUAL "OFF" AND
                   (EXISTS "${case_build_dir}/core/personalities/abi/windows" OR
                    EXISTS "${case_build_dir}/core/personalities/compat/windows"))
                message(FATAL_ERROR
                    "Case '${case_name}' disabled Windows but configured its ABI or compatibility target")
            endif()
        endif()
        if(DEFINED RPC_EXPECT_LINUX_COMPONENTS)
            if(RPC_EXPECT_LINUX_COMPONENTS STREQUAL "ON" AND
               (NOT EXISTS "${case_build_dir}/core/personalities/abi/linux" OR
                NOT EXISTS "${case_build_dir}/core/personalities/compat/linux"))
                message(FATAL_ERROR
                    "Case '${case_name}' enabled Linux but did not configure its ABI and compatibility targets")
            elseif(RPC_EXPECT_LINUX_COMPONENTS STREQUAL "OFF" AND
                   (EXISTS "${case_build_dir}/core/personalities/abi/linux" OR
                    EXISTS "${case_build_dir}/core/personalities/compat/linux"))
                message(FATAL_ERROR
                    "Case '${case_name}' disabled Linux but configured its ABI or compatibility target")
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
