#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/storage/persistent/keystore.h"
#include "crypto_service.h"

static uint8_t g_fake_entropy_val = 0x10;
static int g_fake_entropy_calls = 0;

static int fake_entropy(uint8_t *out, size_t len, void *ctx) {
    (void)ctx;
    g_fake_entropy_calls++;
    for (size_t i = 0; i < len; ++i) {
        out[i] = (uint8_t)(g_fake_entropy_val + (uint8_t)i);
    }
    g_fake_entropy_val++;
    return 0;
}

static void test_drbg_fails_closed_without_entropy(void) {
    uint8_t buf[16];
    memset(buf, 0xAA, sizeof(buf));

    drbg_set_entropy_source(NULL, NULL);
    drbg_init();
    assert(drbg_is_seeded() == 0);
    assert(drbg_random_bytes(buf, sizeof(buf)) == -1);
    assert(drbg_random_bytes(NULL, sizeof(buf)) == -1);
    assert(drbg_random_bytes(buf, 0) == -1);

    /* With entropy source registered, distinct bytes are returned */
    g_fake_entropy_calls = 0;
    g_fake_entropy_val = 0x20;
    drbg_set_entropy_source(fake_entropy, NULL);
    drbg_init();
    assert(drbg_is_seeded() == 1);

    uint8_t n1[16], n2[16];
    assert(drbg_random_bytes(n1, sizeof(n1)) == 0);
    assert(drbg_random_bytes(n2, sizeof(n2)) == 0);
    assert(g_fake_entropy_calls == 2);
    assert(memcmp(n1, n2, sizeof(n1)) != 0);

    drbg_set_entropy_source(NULL, NULL);
    printf("PASS: test_drbg_fails_closed_without_entropy\n");
}

static void test_keystore_fails_closed_by_default(void) {
    test_keystore_clear();

    const uint8_t uuid[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    keystore_key_cap_t cap = {
        .cap_handle = 0xCAFE0001U,
        .allowed_op = 3,
        .caller_id = 7,
        .revoked = false,
        .key_id = 42
    };
    memcpy(cap.partition_uuid, uuid, sizeof(uuid));
    test_keystore_register_cap(&cap);

    config_binding_context_t aad;
    memset(&aad, 0, sizeof(aad));
    aad.format_version = 1;
    memcpy(aad.partition_uuid, uuid, sizeof(uuid));

    const uint8_t pt[] = "secret-config";
    uint8_t ct[32];
    memset(ct, 0xCC, sizeof(ct));

    keystore_aead_request_t req = {
        .plaintext = pt,
        .plaintext_len = (uint32_t)(sizeof(pt) - 1),
        .aad = (const uint8_t *)&aad,
        .aad_len = (uint32_t)sizeof(aad)
    };
    memset(req.nonce, 0x55, sizeof(req.nonce));

    keystore_aead_response_t resp = {
        .ciphertext = ct,
        .ciphertext_len = 99
    };
    memset(resp.tag, 0xEE, sizeof(resp.tag));

    /* Outside BHARAT_ALLOW_INSECURE_TEST_KEYSTORE, seal & open MUST fail closed */
    assert(keystore_aead_seal(0xCAFE0001U, &req, &resp) == KEYSTORE_STATUS_ERR_INVALID);
    assert(resp.ciphertext_len == 0);
    for (size_t i = 0; i < sizeof(resp.tag); ++i) {
        assert(resp.tag[i] == 0);
    }

    assert(keystore_aead_open(0xCAFE0001U, &req, &resp) == KEYSTORE_STATUS_ERR_INVALID);
    assert(resp.ciphertext_len == 0);

    /* Revoked capability is rejected before crypto backend */
    test_keystore_revoke_cap(0xCAFE0001U);
    assert(keystore_aead_seal(0xCAFE0001U, &req, &resp) == KEYSTORE_STATUS_ERR_REVOKED);
    assert(keystore_aead_open(0xCAFE0001U, &req, &resp) == KEYSTORE_STATUS_ERR_REVOKED);

    /* Unknown capability is rejected */
    assert(keystore_aead_seal(9999, &req, &resp) == KEYSTORE_STATUS_ERR_CAPABILITY);

    /* Short AAD when UUID binding is active is rejected */
    test_keystore_register_cap(&cap);
    req.aad_len = 4;
    assert(keystore_aead_seal(0xCAFE0001U, &req, &resp) == KEYSTORE_STATUS_ERR_CAPABILITY);

    /* NULL and oversized inputs are rejected */
    assert(keystore_aead_seal(0xCAFE0001U, NULL, &resp) == KEYSTORE_STATUS_ERR_PARAMETER);
    assert(keystore_aead_seal(0xCAFE0001U, &req, NULL) == KEYSTORE_STATUS_ERR_PARAMETER);
    req.aad_len = (uint32_t)sizeof(aad);
    req.plaintext_len = 2048;
    assert(keystore_aead_seal(0xCAFE0001U, &req, &resp) == KEYSTORE_STATUS_ERR_PARAMETER);

    printf("PASS: test_keystore_fails_closed_by_default\n");
}

int main(void) {
    test_drbg_fails_closed_without_entropy();
    test_keystore_fails_closed_by_default();
    printf("All security keystore & DRBG fail-closed tests passed!\n");
    return 0;
}
