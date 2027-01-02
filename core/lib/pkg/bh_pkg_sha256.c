/* SPDX-License-Identifier: MIT */
/*
 * SHA-256 adapter for package integrity checks.
 *
 * The hash implementation is the existing audited vendored TF-PSA-Crypto code
 * (third_party/tf-psa-crypto). No new cryptographic algorithm is introduced.
 *
 * - Normal builds call the public PSA API from bharat_libcrypto.
 * - Standalone host builds (BH_PKG_STANDALONE_SHA256) compile the vendored
 *   mbedtls sha256.c and call its one-shot entry point.
 */
#include "pkg.h"

#ifdef BH_PKG_STANDALONE_SHA256

#include <stddef.h>
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "mbedtls/private_access.h"
#include "mbedtls/private/sha256.h"

/* Same zeroize behavior as core/lib/crypto/src/bharat_entropy.c. */
void mbedtls_platform_zeroize(void *buf, size_t len) {
    if (buf == NULL || len == 0) {
        return;
    }
    volatile unsigned char *p = (volatile unsigned char *)buf;
    while (len--) {
        *p++ = 0;
    }
}

int bh_pkg_sha256(const void *data, size_t len, uint8_t out[BH_PKG_SHA256_BYTES]) {
    static const unsigned char empty = 0;
    if (out == NULL || (data == NULL && len != 0)) {
        return -1;
    }
    const unsigned char *in = (const unsigned char *)(data != NULL ? data : &empty);
    int rc = mbedtls_sha256(in, len, out, 0);
    return rc == 0 ? 0 : -1;
}

#else /* PSA build */

#include "psa/crypto.h"

int bh_pkg_sha256(const void *data, size_t len, uint8_t out[BH_PKG_SHA256_BYTES]) {
    static const uint8_t empty = 0;
    uint8_t digest[BH_PKG_SHA256_BYTES];
    size_t out_len = 0;
    if (out == NULL || (data == NULL && len != 0)) {
        return -1;
    }
    const uint8_t *in = (const uint8_t *)(data != NULL ? data : &empty);
    psa_status_t st = psa_hash_compute(PSA_ALG_SHA_256, in, len,
                                       digest, sizeof(digest), &out_len);
    if (st != PSA_SUCCESS || out_len != BH_PKG_SHA256_BYTES) {
        return -1;
    }
    for (size_t i = 0; i < BH_PKG_SHA256_BYTES; i++) {
        out[i] = digest[i];
    }
    return 0;
}

#endif
