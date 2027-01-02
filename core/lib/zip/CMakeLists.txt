# SPDX-License-Identifier: MIT
add_library(bharat_zip STATIC
    zip.c
    ${CMAKE_SOURCE_DIR}/core/lib/text/bh_utf8.c
)
target_include_directories(bharat_zip PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/lib/deflate
    ${CMAKE_SOURCE_DIR}/core/lib/image
    ${CMAKE_SOURCE_DIR}/core/lib/text
    ${CMAKE_SOURCE_DIR}/core/lib/msg
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
)
target_link_libraries(bharat_zip PUBLIC bharat_deflate bharat_libmsg bharat_freestanding)
bharat_configure_userspace_library(bharat_zip)
