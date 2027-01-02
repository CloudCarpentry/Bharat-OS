# SPDX-License-Identifier: MIT
add_library(bharat_camera STATIC camera.c)
target_include_directories(bharat_camera PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/lib/image
    ${CMAKE_SOURCE_DIR}/core/lib/gfx
)
target_link_libraries(bharat_camera PUBLIC bharat_image bharat_libgfx bharat_freestanding)
bharat_configure_userspace_library(bharat_camera)