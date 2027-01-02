# SPDX-License-Identifier: MIT
#
# Portable xHCI command/transfer/event ring core (BH-USB-P0-005A).
# Opt-in standalone target; not registered in the global Bharat-OS build.
# Products without USB do not build this target.

cmake_minimum_required(VERSION 3.20)

option(BH_USB_ENABLE_XHCI "Build the portable xHCI core" ON)

if(NOT BH_USB_ENABLE_XHCI)
    return()
endif()

if(NOT TARGET bh_usb_xhci)
    add_library(bh_usb_xhci STATIC
        xhci.c
        xhci_trb.c
        xhci_ring.c
        xhci_event.c
        xhci_transaction.c
        xhci_transfer.c
        xhci_sim.c
    )
    target_include_directories(bh_usb_xhci PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../enumeration"
    )
    target_compile_features(bh_usb_xhci PUBLIC c_std_11)
    set_target_properties(bh_usb_xhci PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(bh_usb_xhci PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(bh_usb_xhci PRIVATE -Werror)
        endif()
    endif()
endif()
