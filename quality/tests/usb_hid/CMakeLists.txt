# SPDX-License-Identifier: MIT
#
# Standalone host test project for BH-USB-003 (portable HID parser/decoders).
# Does not use or modify the global Bharat-OS CMake tree.
#
# Commands:
#   cmake -S quality/tests/usb_hid -B build/usb-hid-tests
#   cmake --build build/usb-hid-tests
#   ctest --test-dir build/usb-hid-tests --output-on-failure
#
# Options:
#   -DBH_USB_WARNINGS_AS_ERRORS=ON
#   -DBH_USB_ENABLE_SANITIZERS=ON   (ASan + UBSan with GCC or Clang)
#   -DBH_USB_ENABLE_LIBFUZZER=ON    (Clang only; instruments bh_usb_hid)

cmake_minimum_required(VERSION 3.20)
project(bh_usb_hid_tests LANGUAGES C)

enable_testing()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BH_USB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(BH_USB_ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(BH_USB_ENABLE_LIBFUZZER "Build libFuzzer targets with instrumented library (Clang only)" OFF)

if(BH_USB_ENABLE_SANITIZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "BH_USB_ENABLE_SANITIZERS requires GCC or Clang")
    endif()
    # Apply to every target created below, including the bh_usb_hid library
    # and fixtures, not only the test entry points.
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all
                        -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

get_filename_component(BH_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
set(BH_USB_HID_DIR "${BH_REPO_ROOT}/core/drivers/bus/usb/hid")

add_subdirectory("${BH_USB_HID_DIR}" "${CMAKE_BINARY_DIR}/bh_usb_hid")

add_library(bh_hid_test_flags INTERFACE)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(bh_hid_test_flags INTERFACE
        -UNDEBUG -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    )
    if(BH_USB_WARNINGS_AS_ERRORS)
        target_compile_options(bh_hid_test_flags INTERFACE -Werror)
    endif()
endif()

add_library(bh_hid_test_fixtures STATIC fixtures/hid_test_fixtures.c)
target_include_directories(bh_hid_test_fixtures PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(bh_hid_test_fixtures PUBLIC bh_usb_hid bh_hid_test_flags)

set(BH_HID_TEST_TARGETS
    test_hid_descriptor
    test_hid_collections
    test_hid_reports
    test_hid_keyboard
    test_hid_mouse
    test_hid_malformed
)

foreach(t IN LISTS BH_HID_TEST_TARGETS)
    add_executable(${t} "${t}.c")
    target_link_libraries(${t} PRIVATE bh_hid_test_fixtures)
    add_test(NAME ${t} COMMAND ${t})
endforeach()

# Deterministic fuzz drivers (fixed seeds, GCC and Clang).
add_executable(fuzz_hid_descriptor fuzz_hid_descriptor.c)
target_link_libraries(fuzz_hid_descriptor PRIVATE bh_hid_test_fixtures)
add_test(NAME fuzz_hid_descriptor_deterministic COMMAND fuzz_hid_descriptor)

add_executable(fuzz_hid_report fuzz_hid_report.c)
target_link_libraries(fuzz_hid_report PRIVATE bh_hid_test_fixtures)
add_test(NAME fuzz_hid_report_deterministic COMMAND fuzz_hid_report)

if(BH_USB_ENABLE_LIBFUZZER)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "BH_USB_ENABLE_LIBFUZZER=ON requires Clang (libFuzzer)")
    endif()
    target_compile_options(bh_usb_hid PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer -g)
    target_compile_options(bh_hid_test_fixtures PRIVATE
        -fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer -g)

    add_executable(fuzz_hid_descriptor_libfuzzer fuzz_hid_descriptor.c)
    target_compile_definitions(fuzz_hid_descriptor_libfuzzer PRIVATE
        BH_USB_HID_FUZZ_LIBFUZZER=1)
    target_compile_options(fuzz_hid_descriptor_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer -g)
    target_link_options(fuzz_hid_descriptor_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined)
    target_link_libraries(fuzz_hid_descriptor_libfuzzer PRIVATE bh_hid_test_fixtures)
    add_test(NAME fuzz_hid_descriptor_libfuzzer
        COMMAND fuzz_hid_descriptor_libfuzzer -runs=2000
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/corpus/descriptor"
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/corpus/malformed_descriptor")

    add_executable(fuzz_hid_report_libfuzzer fuzz_hid_report.c)
    target_compile_definitions(fuzz_hid_report_libfuzzer PRIVATE
        BH_USB_HID_FUZZ_LIBFUZZER=1)
    target_compile_options(fuzz_hid_report_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer -g)
    target_link_options(fuzz_hid_report_libfuzzer PRIVATE
        -fsanitize=fuzzer,address,undefined)
    target_link_libraries(fuzz_hid_report_libfuzzer PRIVATE bh_hid_test_fixtures)
    add_test(NAME fuzz_hid_report_libfuzzer
        COMMAND fuzz_hid_report_libfuzzer -runs=2000
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/corpus/report")
endif()
