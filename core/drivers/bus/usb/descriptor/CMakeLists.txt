# SPDX-License-Identifier: MIT
#
# Standalone static library target for the portable USB descriptor parser.
# This file does not touch the global Bharat-OS build.

cmake_minimum_required(VERSION 3.20)

if(NOT TARGET bh_usb_descriptor)
    add_library(bh_usb_descriptor STATIC
        usb_descriptor.c
        usb_descriptor_iterator.c
        usb_classify.c
        usb_string.c
    )
    target_include_directories(bh_usb_descriptor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(bh_usb_descriptor PUBLIC c_std_11)
    set_target_properties(bh_usb_descriptor PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(bh_usb_descriptor PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(bh_usb_descriptor PRIVATE -Werror)
        endif()
    endif()
endif()
