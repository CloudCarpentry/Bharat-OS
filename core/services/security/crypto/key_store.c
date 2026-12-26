#include "bharat/stacks/storage/persistent/keystore.h"
#include <lib/base/string.h>

#define MAX_MOCK_CAPS 32U
#define KEYSTORE_MAX_TEST_PLAINTEXT 1024U

static keystore_key_cap_t g_mock_caps[MAX_MOCK_CAPS];
static uint32_t g_mock_cap_count = 0U;

static void zeroize_buffer(void *buf, size_t len) {
    if (!buf) return;
    volatile uint8_t *p = (volatile uint8_t *)buf;
    while (len--) {
        *p++ = 0U;
    }
}

void key_store_init(void) {
    zeroize_buffer(g_mock_caps, sizeof(g_mock_caps));
    g_mock_cap_count = 0U;
}

void test_keystore_clear(void) {
    key_store_init();
}

void test_keystore_register_cap(const keystore_key_cap_t *cap) {
    if (!cap) return;
    for (uint32_t i = 0; i < MAX_MOCK_CAPS; ++i) {
        if (g_mock_caps[i].cap_handle == cap->cap_handle) {
            g_mock_caps[i] = *cap;
            return;
        }
    }
    if (g_mock_cap_count < MAX_MOCK_CAPS) {
        g_mock_caps[g_mock_cap_count++] = *cap;
    }
}

void test_keystore_revoke_cap(capability_handle_t cap_handle) {
    for (uint32_t i = 0; i < g_mock_cap_count; ++i) {
        if (g_mock_caps[i].cap_handle == cap_handle) {
            g_mock_caps[i].revoked = true;
        }
    }
}

static const keystore_key_cap_t *find_cap(capability_handle_t cap_handle) {
    for (uint32_t i = 0; i < g_mock_cap_count; ++i) {
        if (g_mock_caps[i].cap_handle == cap_handle) {
            return &g_mock_caps[i];
        }
    }
    return NULL;
}

static keystore_status_t validate_cap_and_binding(
    capability_handle_t key_cap,
    uint32_t required_op,
    const keystore_aead_request_t *request,
    const keystore_key_cap_t **out_cap) {
    const keystore_key_cap_t *cap = find_cap(key_cap);
    if (!cap) return KEYSTORE_STATUS_ERR_CAPABILITY;
    if (cap->revoked) return KEYSTORE_STATUS_ERR_REVOKED;

    if (cap->allowed_op != required_op && cap->allowed_op != 3U) {
        return KEYSTORE_STATUS_ERR_CAPABILITY;
    }

    bool uuid_all_zero = true;
    for (int i = 0; i < 16; ++i) {
        if (cap->partition_uuid[i] != 0U) {
            uuid_all_zero = false;
            break;
        }
    }
    if (!uuid_all_zero) {
        if (!request->aad || request->aad_len < sizeof(config_binding_context_t)) {
            return KEYSTORE_STATUS_ERR_CAPABILITY;
        }
        const config_binding_context_t *ctx = (const config_binding_context_t *)request->aad;
        if (memcmp(ctx->partition_uuid, cap->partition_uuid, 16) != 0) {
            return KEYSTORE_STATUS_ERR_CAPABILITY;
        }
    }

    *out_cap = cap;
    return KEYSTORE_STATUS_OK;
}

#ifdef BHARAT_ALLOW_INSECURE_TEST_KEYSTORE
/*
 * Explicit test-only placeholder for legacy storage integration tests.
 * NEVER enable in production or normal builds: provides NO confidentiality
 * or cryptographic authenticity. Replace with TF-PSA-Crypto AES-GCM/ChaCha20-Poly1305
 * once third_party/tf-psa-crypto/upstream/scripts/ and a real CSPRNG are available.
 */
static uint32_t simple_hash(const uint8_t *data, size_t len) {
    uint32_t hash = 5381U;
    for (size_t i = 0; i < len; ++i) {
        hash = ((hash << 5) + hash) + data[i];
    }
    return hash;
}

static uint32_t ct_diff_u8(const uint8_t *a, const uint8_t *b, size_t len) {
    uint8_t diff = 0U;
    for (size_t i = 0; i < len; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff;
}
#endif

keystore_status_t keystore_aead_seal(
    capability_handle_t key_cap,
    const keystore_aead_request_t *request,
    keystore_aead_response_t *response) {

    if (!request || !response || !response->ciphertext) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }
    if (request->plaintext_len > 0U && !request->plaintext) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }
    if (request->aad_len > 0U && !request->aad) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }
    if (request->plaintext_len > KEYSTORE_MAX_TEST_PLAINTEXT) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }

    const keystore_key_cap_t *cap = NULL;
    keystore_status_t st = validate_cap_and_binding(key_cap, 1U, request, &cap);
    if (st != KEYSTORE_STATUS_OK) {
        return st;
    }

#ifdef BHARAT_ALLOW_INSECURE_TEST_KEYSTORE
    uint8_t keystream[256];
    uint32_t seed = simple_hash((const uint8_t *)&cap->key_id, sizeof(cap->key_id));
    seed ^= simple_hash(request->nonce, 16);
    seed ^= simple_hash(request->aad, request->aad_len);

    for (uint32_t i = 0; i < request->plaintext_len; ++i) {
        seed = seed * 1103515245U + 12345U;
        keystream[i % 256] = (uint8_t)(seed >> 16);
        response->ciphertext[i] = request->plaintext[i] ^ keystream[i % 256];
    }
    response->ciphertext_len = request->plaintext_len;

    uint32_t tag_hash = simple_hash(request->aad, request->aad_len);
    tag_hash ^= simple_hash(request->plaintext, request->plaintext_len);
    tag_hash ^= cap->key_id;

    memset(response->tag, 0, 16);
    memcpy(response->tag, &tag_hash, sizeof(tag_hash));

    zeroize_buffer(keystream, sizeof(keystream));
    seed = 0U;
    return KEYSTORE_STATUS_OK;
#else
    /*
     * Fail closed outside explicit BHARAT_ALLOW_INSECURE_TEST_KEYSTORE test builds.
     * TF-PSA-Crypto generator scripts (third_party/tf-psa-crypto/upstream/scripts/)
     * and a real target entropy source are required before enabling AEAD here.
     */
    (void)cap;
    zeroize_buffer(response->tag, sizeof(response->tag));
    response->ciphertext_len = 0U;
    return KEYSTORE_STATUS_ERR_INVALID;
#endif
}

keystore_status_t keystore_aead_open(
    capability_handle_t key_cap,
    const keystore_aead_request_t *request,
    keystore_aead_response_t *response) {

    if (!request || !response || !response->ciphertext) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }
    if (request->plaintext_len > 0U && !request->plaintext) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }
    if (request->aad_len > 0U && !request->aad) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }
    if (request->plaintext_len > KEYSTORE_MAX_TEST_PLAINTEXT) {
        return KEYSTORE_STATUS_ERR_PARAMETER;
    }

    const keystore_key_cap_t *cap = NULL;
    keystore_status_t st = validate_cap_and_binding(key_cap, 2U, request, &cap);
    if (st != KEYSTORE_STATUS_OK) {
        return st;
    }

#ifdef BHARAT_ALLOW_INSECURE_TEST_KEYSTORE
    uint8_t temp_plaintext[KEYSTORE_MAX_TEST_PLAINTEXT];
    uint8_t keystream[256];
    uint8_t expected_tag[16];
    uint32_t seed = simple_hash((const uint8_t *)&cap->key_id, sizeof(cap->key_id));
    seed ^= simple_hash(request->nonce, 16);
    seed ^= simple_hash(request->aad, request->aad_len);

    for (uint32_t i = 0; i < request->plaintext_len; ++i) {
        seed = seed * 1103515245U + 12345U;
        keystream[i % 256] = (uint8_t)(seed >> 16);
        temp_plaintext[i] = request->plaintext[i] ^ keystream[i % 256];
    }

    uint32_t expected_hash = simple_hash(request->aad, request->aad_len);
    expected_hash ^= simple_hash(temp_plaintext, request->plaintext_len);
    expected_hash ^= cap->key_id;

    memset(expected_tag, 0, sizeof(expected_tag));
    memcpy(expected_tag, &expected_hash, sizeof(expected_hash));

    if (ct_diff_u8(expected_tag, response->tag, sizeof(expected_tag)) != 0U) {
        zeroize_buffer(temp_plaintext, sizeof(temp_plaintext));
        zeroize_buffer(keystream, sizeof(keystream));
        zeroize_buffer(expected_tag, sizeof(expected_tag));
        response->ciphertext_len = 0U;
        return KEYSTORE_STATUS_ERR_AUTH;
    }

    if (request->plaintext_len > 0U) {
        memcpy(response->ciphertext, temp_plaintext, request->plaintext_len);
    }
    response->ciphertext_len = request->plaintext_len;

    zeroize_buffer(temp_plaintext, sizeof(temp_plaintext));
    zeroize_buffer(keystream, sizeof(keystream));
    zeroize_buffer(expected_tag, sizeof(expected_tag));
    seed = 0U;
    return KEYSTORE_STATUS_OK;
#else
    (void)cap;
    response->ciphertext_len = 0U;
    return KEYSTORE_STATUS_ERR_INVALID;
#endif
}
