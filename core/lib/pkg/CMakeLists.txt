# SPDX-License-Identifier: MIT
add_library(bharat_pkg STATIC
    bh_pkg_manifest.c
    bh_pkg_validate.c
    bh_pkg_sha256.c
)
target_include_directories(bharat_pkg PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/core/lib/zip
    ${CMAKE_SOURCE_DIR}/core/lib/deflate
    ${CMAKE_SOURCE_DIR}/core/lib/image
    ${CMAKE_SOURCE_DIR}/core/lib/text
    ${CMAKE_SOURCE_DIR}/core/lib/msg
    ${CMAKE_SOURCE_DIR}/interface/include
    ${CMAKE_SOURCE_DIR}/interface
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/include
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/drivers/builtin/include
)
target_link_libraries(bharat_pkg PUBLIC
    bharat_zip
    bharat_deflate
    bharat_libmsg
    bharat_freestanding
    bharat_libcrypto
)
bharat_configure_userspace_library(bharat_pkg)
