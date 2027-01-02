# SPDX-License-Identifier: MIT
add_library(bharat_deflate STATIC
    deflate.c
)
target_include_directories(bharat_deflate PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/lib/image
)
target_link_libraries(bharat_deflate PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_deflate)