#include "mm/address_token.h"

int bharat_addr_token_validate(const bharat_addr_token_t* token,
                               uint64_t addr,
                               uint64_t size,
                               uint32_t required_flags) {
    if (!token) {
        return -1;
    }

    if (token->flags & ADDR_TOKEN_FLAG_REVOKED) {
        return -3;
    }

    if (token->flags & ADDR_TOKEN_FLAG_EXPIRED) {
        return -4;
    }

    if (!(token->flags & ADDR_TOKEN_FLAG_VALID)) {
        return -2;
    }

    const uint32_t supported_perms =
        ADDR_TOKEN_FLAG_READ | ADDR_TOKEN_FLAG_WRITE | ADDR_TOKEN_FLAG_EXECUTE;
    if (required_flags == 0U ||
        (required_flags & ~supported_perms) != 0U ||
        (token->flags & required_flags) != required_flags) {
        return -5;
    }

    if (token->resource_size == 0U ||
        token->resource_base > (UINT64_MAX - token->resource_size)) {
        return -6;
    }

    if (size == 0U || addr > (UINT64_MAX - size)) {
        return -6;
    }

    const uint64_t resource_end = token->resource_base + token->resource_size;
    const uint64_t access_end = addr + size;

    if (addr < token->resource_base ||
        access_end > resource_end) {
        return -6;
    }

    return 0;
}

void bharat_addr_token_revoke(bharat_addr_token_t* token) {
    if (token) {
        token->flags |= ADDR_TOKEN_FLAG_REVOKED;
        token->flags &= ~ADDR_TOKEN_FLAG_VALID;
    }
}
