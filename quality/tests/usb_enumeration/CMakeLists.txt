# SPDX-License-Identifier: MIT
#
# Standalone host test project for BH-USB-002 (USB enumeration + virtual HCD).
# Does not touch the global Bharat-OS CMake tree.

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
    test_integrated_demo
    test_stress_usb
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
