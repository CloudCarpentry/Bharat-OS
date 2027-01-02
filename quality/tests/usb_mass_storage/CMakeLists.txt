# SPDX-License-Identifier: MIT
#
# Standalone host test project for BH-USB-P0-004A (USB mass storage).
# Does not touch the global Bharat-OS CMake tree.

cmake_minimum_required(VERSION 3.20)
project(bh_usb_mass_storage_tests LANGUAGES C)

enable_testing()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(BH_USB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(BH_USB_ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

if(BH_USB_ENABLE_SANITIZERS)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "BH_USB_ENABLE_SANITIZERS requires GCC or Clang")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all
                        -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

get_filename_component(BH_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_subdirectory("${BH_REPO_ROOT}/core/drivers/bus/usb/mass_storage"
                 "${CMAKE_BINARY_DIR}/bh_usb_mass_storage")

add_library(bh_msc_test_fixtures STATIC fixtures/msc_test_fixtures.c)
target_include_directories(bh_msc_test_fixtures PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
target_link_libraries(bh_msc_test_fixtures PUBLIC bh_usb_mass_storage)

set(BH_MSC_TEST_TARGETS
    test_msc_interface
    test_msc_bot
    test_msc_scsi
    test_msc_block
    test_msc_virtual
    test_msc_lifecycle
    test_msc_malformed
)

foreach(t IN LISTS BH_MSC_TEST_TARGETS)
    add_executable(${t} "${t}.c")
    target_link_libraries(${t} PRIVATE bh_msc_test_fixtures)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${t} PRIVATE
            -UNDEBUG -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(${t} PRIVATE -Werror)
        endif()
    endif()
    add_test(NAME ${t} COMMAND ${t})
endforeach()
