# SPDX-License-Identifier: MIT
option(BHARAT_ENABLE_JPEG "Build the native baseline JPEG decoder" ON)
add_library(bharat_image STATIC
    image.c
)
if(BHARAT_ENABLE_JPEG)
    target_sources(bharat_image PRIVATE jpeg.c)
    target_compile_definitions(bharat_image PUBLIC BH_IMAGE_ENABLE_JPEG=1)
else()
    target_compile_definitions(bharat_image PUBLIC BH_IMAGE_ENABLE_JPEG=0)
endif()
target_include_directories(bharat_image PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/lib/gfx
)
target_link_libraries(bharat_image PUBLIC bharat_freestanding)
bharat_configure_userspace_library(bharat_image)
