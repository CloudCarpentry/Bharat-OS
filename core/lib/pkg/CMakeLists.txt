# SPDX-License-Identifier: MIT
add_library(bharat_pkg STATIC
    bh_pkg_manifest.c
    bh_pkg_validate.c
    bh_pkg_sha256.c
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/drivers/builtin/src/sha256.c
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
)
target_include_directories(bharat_pkg PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/core
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/include
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/drivers/builtin/include
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/extras
    ${CMAKE_SOURCE_DIR}/third_party/tf-psa-crypto/upstream/platform
)
target_compile_definitions(bharat_pkg PRIVATE
    BH_PKG_STANDALONE_SHA256
    TF_PSA_CRYPTO_USER_CONFIG_FILE=\"bh_pkg_sha256_config.h\"
)
target_link_libraries(bharat_pkg PUBLIC
    bharat_zip
    bharat_deflate
    bharat_libmsg
    bharat_freestanding
)
target_link_libraries(bharat_pkg PRIVATE
    bharatlibc_headers
)
bharat_configure_userspace_library(bharat_pkg)
