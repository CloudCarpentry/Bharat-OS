# SPDX-License-Identifier: MIT
add_library(bharat_libsysteminfo STATIC src/client.c)
target_include_directories(bharat_libsysteminfo PUBLIC include ${CMAKE_SOURCE_DIR}/interface/include)
target_link_libraries(bharat_libsysteminfo
    PUBLIC bharat_user_buildopts
    PRIVATE bharat_freestanding bharat_libipc bharat_libnamesvc)
bharat_configure_userspace_library(bharat_libsysteminfo)
