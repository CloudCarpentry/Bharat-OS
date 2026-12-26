# SPDX-License-Identifier: MIT
#
# Standalone host test build for the portable USB descriptor parser.
# It does not use or modify the global Bharat-OS CMake tree.
#
# Example:
#   cmake -S quality/tests/usb_descriptor -B build/usb-descriptor-tests
#   cmake --build build/usb-descriptor-tests
#   ctest --test-dir build/usb-descriptor-tests --output-on-failure

cmake_minimum_required(VERSION 3.20)
project(bh_usb_descriptor_tests LANGUAGES C)

enable_testing()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BH_USB_ENABLE_ASAN "Build with AddressSanitizer" OFF)
option(BH_USB_ENABLE_UBSAN "Build with UndefinedBehaviorSanitizer" OFF)
option(BH_USB_ENABLE_LIBFUZZER "Build fuzz target with libFuzzer (Clang only)" OFF)
option(BH_USB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(BH_USB_ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address)
endif()

if(BH_USB_ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -fno-sanitize-recover=all)
    add_link_options(-fsanitize=undefined)
endif()

set(BH_USB_DESCRIPTOR_DIR
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../core/drivers/bus/usb/descriptor)

add_subdirectory(${BH_USB_DESCRIPTOR_DIR} ${CMAKE_BINARY_DIR}/bh_usb_descriptor)

add_library(bh_usb_test_flags INTERFACE)
target_compile_options(bh_usb_test_flags INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
)
if(BH_USB_WARNINGS_AS_ERRORS)
    target_compile_options(bh_usb_test_flags INTERFACE -Werror)
endif()
target_compile_definitions(bh_usb_test_flags INTERFACE
    BH_USB_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)

function(bh_add_usb_test name source)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE bh_usb_descriptor bh_usb_test_flags)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

find_package(Threads)

bh_add_usb_test(test_usb_device test_usb_device.c)
bh_add_usb_test(test_usb_config test_usb_config.c)
bh_add_usb_test(test_usb_endpoint test_usb_endpoint.c)
if(Threads_FOUND)
    target_link_libraries(test_usb_endpoint PRIVATE Threads::Threads)
    target_compile_definitions(test_usb_endpoint PRIVATE BH_USB_HAVE_PTHREADS=1)
endif()
bh_add_usb_test(test_usb_string test_usb_string.c)
bh_add_usb_test(test_usb_classify test_usb_classify.c)
bh_add_usb_test(test_usb_malformed test_usb_malformed.c)

# Deterministic fuzzing driver (works with GCC and Clang).
add_executable(fuzz_usb_descriptor fuzz_usb_descriptor.c)
target_link_libraries(fuzz_usb_descriptor PRIVATE bh_usb_descriptor bh_usb_test_flags)
add_test(NAME fuzz_usb_descriptor_deterministic COMMAND fuzz_usb_descriptor)

# Optional libFuzzer target (requires Clang).
if(BH_USB_ENABLE_LIBFUZZER)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "BH_USB_ENABLE_LIBFUZZER=ON requires Clang (libFuzzer)")
    endif()
    add_executable(fuzz_usb_descriptor_libfuzzer fuzz_usb_descriptor.c)
    target_compile_definitions(fuzz_usb_descriptor_libfuzzer PRIVATE
        BH_USB_FUZZ_LIBFUZZER=1)
    target_compile_options(fuzz_usb_descriptor_libfuzzer PRIVATE
        -fsanitize=fuzzer,address -fno-omit-frame-pointer)
    target_link_options(fuzz_usb_descriptor_libfuzzer PRIVATE
        -fsanitize=fuzzer,address)
    target_link_libraries(fuzz_usb_descriptor_libfuzzer PRIVATE
        bh_usb_descriptor bh_usb_test_flags)
    add_test(NAME fuzz_usb_descriptor_libfuzzer
        COMMAND fuzz_usb_descriptor_libfuzzer -runs=2000
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/malformed
            ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/random)
endif()
