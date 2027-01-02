# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20)

option(BH_USB_ENABLE_HUB "Build portable USB hub/topology/hotplug core" ON)

if(NOT BH_USB_ENABLE_HUB)
    return()
endif()

if(NOT TARGET bh_usb_hub)
    add_library(bh_usb_hub STATIC
        usb_hub.c
        usb_topology.c
        usb_hotplug.c
    )
    target_include_directories(bh_usb_hub PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../enumeration"
        "${CMAKE_CURRENT_SOURCE_DIR}/../descriptor"
    )
    target_compile_features(bh_usb_hub PUBLIC c_std_11)
    set_target_properties(bh_usb_hub PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(bh_usb_hub PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
    endif()
endif()
