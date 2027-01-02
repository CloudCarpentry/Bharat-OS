/* SPDX-License-Identifier: MIT */
/*
 * SHA-256 adapter for package integrity checks.
 *
 * The hash implementation is the existing audited vendored TF-PSA-Crypto code
 * (third_party/tf-psa-crypto/upstream/drivers/builtin/src/sha256.c). It is
 * built into bharat_pkg with a minimal freestanding configuration. No new
 * cryptographic algorithm is introduced.
 */
#include "pkg.h"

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
