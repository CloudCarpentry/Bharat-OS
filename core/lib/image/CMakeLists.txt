# SPDX-License-Identifier: MIT
add_library(bharat_image STATIC
    image.c
)
target_include_directories(bharat_image PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/lib/gfx
)
target_link_libraries(bharat_image PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_image)
