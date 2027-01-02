/* SPDX-License-Identifier: MIT */
/*
 * Minimal TF-PSA-Crypto configuration for standalone host builds of the
 * vendored SHA-256 implementation (third_party/tf-psa-crypto). The normal
 * CMake build links the existing bharat_libcrypto target instead.
 */
#ifndef BH_PKG_SHA256_CONFIG_H
#define BH_PKG_SHA256_CONFIG_H

#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_SHA224_C
#undef MBEDTLS_FS_IO
#define MBEDTLS_PLATFORM_NO_STD_FUNCTIONS

#endif
