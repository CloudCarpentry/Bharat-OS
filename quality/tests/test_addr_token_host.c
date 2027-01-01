#include <assert.h>
#include <stdint.h>
#include <stdlib.h>

#include "mm/address_token.h"

static bharat_addr_token_t make_token(uint64_t base,
                                      uint64_t size,
                                      uint32_t flags) {
    bharat_addr_token_t token;
    token.owner_id = 7U;
    token.iso_class = 0;
    token.resource_base = base;
    token.resource_size = size;
    token.flags = flags;
    token.expiry_ticks = 0U;
    return token;
}

int main(void) {
    const uint32_t valid_perms =
        ADDR_TOKEN_FLAG_VALID |
        ADDR_TOKEN_FLAG_READ |
        ADDR_TOKEN_FLAG_WRITE |
        ADDR_TOKEN_FLAG_EXECUTE;

    bharat_addr_token_t token = make_token(
        0x1000ULL, 0x1000ULL, valid_perms);

    assert(bharat_addr_token_validate(NULL, 0x1000ULL, 1U, ADDR_TOKEN_FLAG_READ) == -1);
    assert(bharat_addr_token_validate(&token, 0x1000ULL, 1U, ADDR_TOKEN_FLAG_READ) == 0);
    assert(bharat_addr_token_validate(&token, 0x1001ULL, 0xFFFULL,
                                      ADDR_TOKEN_FLAG_READ | ADDR_TOKEN_FLAG_WRITE) == 0);
    assert(bharat_addr_token_validate(&token, 0x1000ULL, 0x1000ULL,
                                      ADDR_TOKEN_FLAG_EXECUTE) == 0);

    assert(bharat_addr_token_validate(&token, 0x1FFFULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == 0);
    assert(bharat_addr_token_validate(&token, 0x0FFFULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -6);
    assert(bharat_addr_token_validate(&token, 0x2000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -6);
    assert(bharat_addr_token_validate(&token, 0x1FFFULL, 2U,
                                      ADDR_TOKEN_FLAG_READ) == -6);

    assert(bharat_addr_token_validate(&token, 0x1000ULL, 0U,
                                      ADDR_TOKEN_FLAG_READ) == -6);
    assert(bharat_addr_token_validate(&token, 0x2000ULL, 0U,
                                      ADDR_TOKEN_FLAG_READ) == -6);

    bharat_addr_token_t zero_resource = make_token(
        0x1000ULL, 0U, valid_perms);
    assert(bharat_addr_token_validate(&zero_resource, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -6);

    bharat_addr_token_t overflowing_resource = make_token(
        UINT64_MAX - 0x10ULL, 0x20ULL, valid_perms);
    assert(bharat_addr_token_validate(&overflowing_resource, UINT64_MAX - 0x10ULL,
                                      1U, ADDR_TOKEN_FLAG_READ) == -6);

    assert(bharat_addr_token_validate(&token, UINT64_MAX - 0x10ULL, 0x20ULL,
                                      ADDR_TOKEN_FLAG_READ) == -6);

    assert(bharat_addr_token_validate(&token, 0x1000ULL, 1U, 0U) == -5);
    assert(bharat_addr_token_validate(&token, 0x1000ULL, 1U, 1U << 30) == -5);
    assert(bharat_addr_token_validate(&token, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_WRITE) == 0);

    bharat_addr_token_t read_only = make_token(
        0x1000ULL, 0x1000ULL, ADDR_TOKEN_FLAG_VALID | ADDR_TOKEN_FLAG_READ);
    assert(bharat_addr_token_validate(&read_only, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_WRITE) == -5);
    assert(bharat_addr_token_validate(&read_only, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ | ADDR_TOKEN_FLAG_WRITE) == -5);

    bharat_addr_token_t revoked = make_token(
        0x1000ULL, 0x1000ULL, ADDR_TOKEN_FLAG_VALID | ADDR_TOKEN_FLAG_READ);
    bharat_addr_token_revoke(&revoked);
    assert(revoked.flags & ADDR_TOKEN_FLAG_REVOKED);
    assert(!(revoked.flags & ADDR_TOKEN_FLAG_VALID));
    assert(bharat_addr_token_validate(&revoked, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -3);
    bharat_addr_token_revoke(&revoked);
    assert(bharat_addr_token_validate(&revoked, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -3);

    bharat_addr_token_t expired = make_token(
        0x1000ULL, 0x1000ULL,
        ADDR_TOKEN_FLAG_VALID | ADDR_TOKEN_FLAG_READ | ADDR_TOKEN_FLAG_EXPIRED);
    assert(bharat_addr_token_validate(&expired, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -4);

    bharat_addr_token_t invalid = make_token(
        0x1000ULL, 0x1000ULL, ADDR_TOKEN_FLAG_READ);
    assert(bharat_addr_token_validate(&invalid, 0x1000ULL, 1U,
                                      ADDR_TOKEN_FLAG_READ) == -2);

    bharat_addr_token_t near_top = make_token(
        UINT64_MAX - 0xFEULL, 0xFEULL, valid_perms);
    assert(bharat_addr_token_validate(&near_top, UINT64_MAX - 0xFEULL,
                                      0xFEULL, ADDR_TOKEN_FLAG_READ) == 0);
    assert(bharat_addr_token_validate(&near_top, UINT64_MAX - 0x100ULL,
                                      1U, ADDR_TOKEN_FLAG_READ) == -6);

    uint64_t seed = 0x9e3779b97f4a7c15ULL;
    for (uint32_t i = 0U; i < 10000U; ++i) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        uint64_t base = seed & 0x0000FFFFFFFFFFFFULL;
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        uint64_t size = (seed & 0x3FFFU) + 1U;
        if (base > UINT64_MAX - size) {
            continue;
        }

        bharat_addr_token_t random_token = make_token(base, size, valid_perms);
        assert(bharat_addr_token_validate(&random_token, base, size,
                                          ADDR_TOKEN_FLAG_READ) == 0);
        assert(bharat_addr_token_validate(&random_token, base,
                                          size + 1U, ADDR_TOKEN_FLAG_READ) == -6 ||
               base + size == UINT64_MAX);

        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        uint64_t inside = base + (seed % size);
        assert(bharat_addr_token_validate(&random_token, inside, 1U,
                                          ADDR_TOKEN_FLAG_READ) == 0 ||
               inside == UINT64_MAX);
    }

    bharat_addr_token_revoke(NULL);
    return 0;
}
