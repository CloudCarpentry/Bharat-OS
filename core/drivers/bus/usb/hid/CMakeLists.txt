# SPDX-License-Identifier: MIT
#
# Portable, allocation-free USB HID class/report parser and decoders.
# Standalone library target; no global Bharat-OS build registration.

cmake_minimum_required(VERSION 3.20)
project(bh_usb_hid LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(bh_usb_hid STATIC
    hid_descriptor.c
    hid_report.c
    hid_bitfield.c
    hid_keyboard.c
    hid_mouse.c
)

target_include_directories(bh_usb_hid PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(bh_usb_hid PUBLIC c_std_11)

# Optional constrained profile (compile-time limits, see README.md).
set(BH_USB_HID_SMALL_PROFILE OFF CACHE BOOL
    "Build bh_usb_hid with reduced descriptor/report limits")
if(BH_USB_HID_SMALL_PROFILE)
    target_compile_definitions(bh_usb_hid PUBLIC
        HID_MAX_REPORT_DESC_LEN=256u
        HID_MAX_COLLECTION_DEPTH=4u
        HID_MAX_GLOBAL_STACK=4u
        HID_MAX_FIELDS=32u
        HID_MAX_REPORT_IDS=4u
        HID_MAX_REPORT_BYTES=64u
        HID_MAX_FIELD_USAGES=8u
        HID_MAX_COLLECTIONS=8u
        HID_MAX_HELD_CONSUMER_USAGES=4u
        HID_MAX_HELD_KEYS=8u
    )
endif()

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(bh_usb_hid PRIVATE
        -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror
    )
endif()
