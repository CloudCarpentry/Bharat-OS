# SPDX-License-Identifier: MIT
#
# Host-only deterministic virtual USB host controller for testing
# bh_usb_enumeration without real MMIO, DMA, PCI, or interrupts.

cmake_minimum_required(VERSION 3.20)

get_filename_component(BH_USB_ENUM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../enumeration" ABSOLUTE)
if(NOT TARGET bh_usb_enumeration)
    add_subdirectory("${BH_USB_ENUM_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/bh_usb_enumeration")
endif()

if(NOT TARGET bh_usb_virtual_hcd)
    add_library(bh_usb_virtual_hcd STATIC
        usb_virtual_device.c
        usb_virtual_hcd.c
    )
    target_include_directories(bh_usb_virtual_hcd PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(bh_usb_virtual_hcd PUBLIC bh_usb_enumeration)
    target_compile_features(bh_usb_virtual_hcd PUBLIC c_std_11)
    set_target_properties(bh_usb_virtual_hcd PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(bh_usb_virtual_hcd PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(bh_usb_virtual_hcd PRIVATE -Werror)
        endif()
    endif()
endif()
