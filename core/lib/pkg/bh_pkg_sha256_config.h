/* SPDX-License-Identifier: MIT */
/*
 * Minimal TF-PSA-Crypto configuration for the vendored SHA-256 source built
 * into bharat_pkg. It disables standard I/O, time and self-test code so the
 * same source builds for freestanding targets and host tests.
 */
#ifndef BH_PKG_SHA256_CONFIG_H
#define BH_PKG_SHA256_CONFIG_H

#undef MBEDTLS_SELF_TEST
#undef MBEDTLS_SHA224_C
#undef MBEDTLS_FS_IO
#undef MBEDTLS_HAVE_TIME
#undef MBEDTLS_HAVE_TIME_DATE
#undef MBEDTLS_HAVE_ASM
#define MBEDTLS_PLATFORM_NO_STD_FUNCTIONS

#endif
