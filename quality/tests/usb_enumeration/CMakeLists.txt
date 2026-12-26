# SPDX-License-Identifier: MIT
#
# Standalone host test project for BH-USB-002 / BH-USB-002R
# (USB enumeration + virtual HCD). Does not touch the global Bharat-OS tree.

cmake_minimum_required(VERSION 3.20)
project(bh_usb_enumeration_tests C)

option(BH_USB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(BH_USB_ENABLE_SANITIZERS "Enable ASan and UBSan" OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

get_filename_component(BH_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_subdirectory("${BH_REPO_ROOT}/core/drivers/bus/usb/simulation"
                 "${CMAKE_CURRENT_BINARY_DIR}/bh_usb_sim")

add_library(bh_usb_test_fixtures STATIC
    fixtures/usb_test_fixtures.c
)
target_include_directories(bh_usb_test_fixtures PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(bh_usb_test_fixtures PUBLIC bh_usb_virtual_hcd)

set(BH_USB_TEST_TARGETS
    test_control_requests
    test_address_pool
    test_enumeration
    test_timeouts
    test_disconnect
    test_malformed_device
    test_stale_completion
    test_multiple_devices
    test_default_address_lifecycle
    test_cancellation_lifecycle
    test_cleanup_recovery
    test_set_address_recovery
    test_stale_generation
    test_port_faults
    test_quarantine_and_exhaustion
)

enable_testing()

foreach(t IN LISTS BH_USB_TEST_TARGETS)
    add_executable(${t} "${t}.c")
    target_link_libraries(${t} PRIVATE bh_usb_test_fixtures bh_usb_virtual_hcd)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${t} PRIVATE
            -UNDEBUG -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(${t} PRIVATE -Werror)
        endif()
    endif()
    if(BH_USB_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
        target_link_options(${t} PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME ${t} COMMAND ${t})
endforeach()

if(BH_USB_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    foreach(lib bh_usb_descriptor bh_usb_enumeration bh_usb_virtual_hcd bh_usb_test_fixtures)
        target_compile_options(${lib} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
        target_link_options(${lib} INTERFACE -fsanitize=address,undefined)
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Configurable resource profiles (BH-USB-002R Task 1.8).
# Each profile rebuilds the enumeration engine and virtual HCD with the same
# compile-time limits so struct layouts match inside that test executable.
# ---------------------------------------------------------------------------
set(BH_USB_ENUM_DIR "${BH_REPO_ROOT}/core/drivers/bus/usb/enumeration")
set(BH_USB_SIM_DIR "${BH_REPO_ROOT}/core/drivers/bus/usb/simulation")

function(bh_add_profile_test suffix macro max_devices max_ifaces scratch_bytes)
    add_library(bh_usb_enumeration_${suffix} STATIC
        "${BH_USB_ENUM_DIR}/usb_control.c"
        "${BH_USB_ENUM_DIR}/usb_address_pool.c"
        "${BH_USB_ENUM_DIR}/usb_enum.c"
    )
    target_include_directories(bh_usb_enumeration_${suffix} PUBLIC "${BH_USB_ENUM_DIR}")
    target_link_libraries(bh_usb_enumeration_${suffix} PUBLIC bh_usb_descriptor)
    target_compile_features(bh_usb_enumeration_${suffix} PUBLIC c_std_11)
    target_compile_definitions(bh_usb_enumeration_${suffix} PUBLIC ${macro})
    set_target_properties(bh_usb_enumeration_${suffix} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

    add_library(bh_usb_vhcd_${suffix} STATIC
        "${BH_USB_SIM_DIR}/usb_virtual_device.c"
        "${BH_USB_SIM_DIR}/usb_virtual_hcd.c"
    )
    target_include_directories(bh_usb_vhcd_${suffix} PUBLIC "${BH_USB_SIM_DIR}")
    target_link_libraries(bh_usb_vhcd_${suffix} PUBLIC bh_usb_enumeration_${suffix})
    target_compile_features(bh_usb_vhcd_${suffix} PUBLIC c_std_11)
    target_compile_definitions(bh_usb_vhcd_${suffix} PUBLIC ${macro})
    set_target_properties(bh_usb_vhcd_${suffix} PROPERTIES
        C_STANDARD 11 C_STANDARD_REQUIRED ON C_EXTENSIONS OFF)

    add_executable(test_resource_profiles_${suffix} test_resource_profiles.c)
    target_link_libraries(test_resource_profiles_${suffix} PRIVATE bh_usb_vhcd_${suffix})
    target_compile_definitions(test_resource_profiles_${suffix} PRIVATE
        ${macro}
        BH_EXPECT_MAX_DEVICES=${max_devices}u
        BH_EXPECT_MAX_INTERFACES=${max_ifaces}u
        BH_EXPECT_CONFIG_BUF_SIZE=${scratch_bytes}u
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        foreach(tgt bh_usb_enumeration_${suffix} bh_usb_vhcd_${suffix} test_resource_profiles_${suffix})
            target_compile_options(${tgt} PRIVATE
                -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
            )
            if(BH_USB_WARNINGS_AS_ERRORS)
                target_compile_options(${tgt} PRIVATE -Werror)
            endif()
        endforeach()
        if(BH_USB_ENABLE_SANITIZERS)
            foreach(tgt bh_usb_enumeration_${suffix} bh_usb_vhcd_${suffix} test_resource_profiles_${suffix})
                target_compile_options(${tgt} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -g)
                target_link_options(${tgt} PRIVATE -fsanitize=address,undefined)
            endforeach()
        endif()
    endif()
    add_test(NAME test_resource_profiles_${suffix} COMMAND test_resource_profiles_${suffix})
endfunction()

bh_add_profile_test(tiny BH_USB_ENUM_PROFILE_TINY 2 2 256)
bh_add_profile_test(embedded BH_USB_ENUM_PROFILE_EMBEDDED 4 4 1024)
bh_add_profile_test(general BH_USB_ENUM_PROFILE_GENERAL 8 16 1024)
