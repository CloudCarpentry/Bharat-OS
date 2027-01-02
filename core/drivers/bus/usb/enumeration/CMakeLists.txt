# SPDX-License-Identifier: MIT
#
# Standalone static library target for controller-independent USB enumeration.
# Does not touch the global Bharat-OS build or usb_descriptor/.

cmake_minimum_required(VERSION 3.20)

get_filename_component(BH_USB_DESCRIPTOR_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../descriptor" ABSOLUTE)
if(NOT TARGET bh_usb_descriptor)
    add_subdirectory("${BH_USB_DESCRIPTOR_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/bh_usb_descriptor")
endif()

if(NOT TARGET bh_usb_enumeration)
    add_library(bh_usb_enumeration STATIC
        usb_control.c
        usb_address_pool.c
        usb_enum.c
        usb_interface.c
        usb_class_driver.c
    )
    target_include_directories(bh_usb_enumeration PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(bh_usb_enumeration PUBLIC bh_usb_descriptor)
    target_compile_features(bh_usb_enumeration PUBLIC c_std_11)
    set_target_properties(bh_usb_enumeration PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF
    )
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(bh_usb_enumeration PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        )
        if(BH_USB_WARNINGS_AS_ERRORS)
            target_compile_options(bh_usb_enumeration PRIVATE -Werror)
        endif()
    endif()
endif()
