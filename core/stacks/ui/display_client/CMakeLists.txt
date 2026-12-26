# SPDX-License-Identifier: MIT
add_library(bharat_ui_display_client STATIC src/display_client.c)

target_include_directories(bharat_ui_display_client PUBLIC include ${CMAKE_SOURCE_DIR}/interface/include)
target_link_libraries(bharat_ui_display_client
    PUBLIC bharat_user_buildopts
    PRIVATE bharat_freestanding bharat_libruntime bharat_libipc bharat_libnamesvc bharat_libvm)
bharat_configure_userspace_library(bharat_ui_display_client)
