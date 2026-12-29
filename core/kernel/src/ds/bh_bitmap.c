#include <bharat/kernel/ds/bh_bitmap.h>
#include <lib/base/string.h>

static inline uint32_t bh_ctz_u8(uint8_t v) {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(BHARAT_BITMAP_PORTABLE_FALLBACK)
    return (uint32_t)__builtin_ctz((unsigned int)v);
#else
    uint32_t n = 0;
    if ((v & 0x0Fu) == 0u) { n += 4u; v >>= 4u; }
    if ((v & 0x03u) == 0u) { n += 2u; v >>= 2u; }
    if ((v & 0x01u) == 0u) { n += 1u; }
    return n;
#endif
}

static inline uint32_t bh_ctz_word(size_t v) {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    for (size_t b = 0; b < sizeof(size_t); b++) {
        uint8_t byte_val = (uint8_t)(v >> ((sizeof(size_t) - 1u - b) * 8u));
        if (byte_val != 0u) {
            return (uint32_t)(b * 8u) + bh_ctz_u8(byte_val);
        }
    }
    return 0;
#elif (defined(__GNUC__) || defined(__clang__)) && !defined(BHARAT_BITMAP_PORTABLE_FALLBACK)
    if (sizeof(size_t) == 8u) {
        return (uint32_t)__builtin_ctzll((unsigned long long)v);
    }
    return (uint32_t)__builtin_ctzl((unsigned long)v);
#else
    uint32_t n = 0;
    if (sizeof(size_t) == 8u) {
        if ((v & (size_t)0xFFFFFFFFu) == 0u) { n += 32u; v >>= 32u; }
    }
    if ((v & (size_t)0xFFFFu) == 0u) { n += 16u; v >>= 16u; }
    if ((v & (size_t)0xFFu) == 0u) { n += 8u; v >>= 8u; }
    return n + bh_ctz_u8((uint8_t)(v & 0xFFu));
#endif
}

kstatus_t bh_bitmap_init(bh_bitmap_t *bitmap, void *storage, size_t size_bits) {
    if (!bitmap || !storage) {
        return K_ERR_INVALID_ARG;
    }
    bitmap->bits = (uint8_t *)storage;
    bitmap->size_bits = size_bits;
    size_t num_bytes = (size_bits / 8u) + ((size_bits % 8u) != 0u ? 1u : 0u);
    if (num_bytes > 0u) {
        memset(storage, 0, num_bytes);
    }
    return K_OK;
}

kstatus_t bh_bitmap_set(bh_bitmap_t *bitmap, size_t bit) {
    if (!bitmap || !bitmap->bits || bit >= bitmap->size_bits) {
        return K_ERR_INVALID_ARG;
    }
    bitmap->bits[bit / 8u] |= (uint8_t)(1u << (bit % 8u));
    return K_OK;
}

kstatus_t bh_bitmap_clear(bh_bitmap_t *bitmap, size_t bit) {
    if (!bitmap || !bitmap->bits || bit >= bitmap->size_bits) {
        return K_ERR_INVALID_ARG;
    }
    bitmap->bits[bit / 8u] &= (uint8_t)~(1u << (bit % 8u));
    return K_OK;
}

bool bh_bitmap_test(const bh_bitmap_t *bitmap, size_t bit) {
    if (!bitmap || !bitmap->bits || bit >= bitmap->size_bits) {
        return false;
    }
    return (bitmap->bits[bit / 8u] & (uint8_t)(1u << (bit % 8u))) != 0u;
}

kstatus_t bh_bitmap_find_first_clear(const bh_bitmap_t *bitmap, size_t *out_bit) {
    if (!bitmap || !out_bit) {
        return K_ERR_INVALID_ARG;
    }
    if (bitmap->size_bits == 0u) {
        return K_ERR_NOT_FOUND;
    }
    if (!bitmap->bits) {
        return K_ERR_INVALID_ARG;
    }

    const uint8_t *bits = bitmap->bits;
    size_t full_bytes = bitmap->size_bits / 8u;
    size_t tail_bits = bitmap->size_bits % 8u;
    size_t i = 0u;

    /* Align pointer to native word boundary without reading past full_bytes */
    while (i < full_bytes && (((uintptr_t)(bits + i) & (sizeof(size_t) - 1u)) != 0u)) {
        uint8_t inv = (uint8_t)~bits[i];
        if (inv != 0u) {
            *out_bit = (i * 8u) + bh_ctz_u8(inv);
            return K_OK;
        }
        i++;
    }

    while (i + sizeof(size_t) <= full_bytes) {
        size_t word;
        memcpy(&word, bits + i, sizeof(word));
        if (word != ~(size_t)0u) {
            *out_bit = (i * 8u) + bh_ctz_word(~word);
            return K_OK;
        }
        i += sizeof(size_t);
    }

    while (i < full_bytes) {
        uint8_t inv = (uint8_t)~bits[i];
        if (inv != 0u) {
            *out_bit = (i * 8u) + bh_ctz_u8(inv);
            return K_OK;
        }
        i++;
    }

    if (tail_bits > 0u) {
        uint8_t tail_mask = (uint8_t)((1u << tail_bits) - 1u);
        uint8_t inv = (uint8_t)(~bits[full_bytes]) & tail_mask;
        if (inv != 0u) {
            *out_bit = (full_bytes * 8u) + bh_ctz_u8(inv);
            return K_OK;
        }
    }

    return K_ERR_NOT_FOUND;
}

kstatus_t bh_bitmap_find_first_set(const bh_bitmap_t *bitmap, size_t *out_bit) {
    if (!bitmap || !out_bit) {
        return K_ERR_INVALID_ARG;
    }
    if (bitmap->size_bits == 0u) {
        return K_ERR_NOT_FOUND;
    }
    if (!bitmap->bits) {
        return K_ERR_INVALID_ARG;
    }

    const uint8_t *bits = bitmap->bits;
    size_t full_bytes = bitmap->size_bits / 8u;
    size_t tail_bits = bitmap->size_bits % 8u;
    size_t i = 0u;

    while (i < full_bytes && (((uintptr_t)(bits + i) & (sizeof(size_t) - 1u)) != 0u)) {
        uint8_t val = bits[i];
        if (val != 0u) {
            *out_bit = (i * 8u) + bh_ctz_u8(val);
            return K_OK;
        }
        i++;
    }

    while (i + sizeof(size_t) <= full_bytes) {
        size_t word;
        memcpy(&word, bits + i, sizeof(word));
        if (word != 0u) {
            *out_bit = (i * 8u) + bh_ctz_word(word);
            return K_OK;
        }
        i += sizeof(size_t);
    }

    while (i < full_bytes) {
        uint8_t val = bits[i];
        if (val != 0u) {
            *out_bit = (i * 8u) + bh_ctz_u8(val);
            return K_OK;
        }
        i++;
    }

    if (tail_bits > 0u) {
        uint8_t tail_mask = (uint8_t)((1u << tail_bits) - 1u);
        uint8_t val = bits[full_bytes] & tail_mask;
        if (val != 0u) {
            *out_bit = (full_bytes * 8u) + bh_ctz_u8(val);
            return K_OK;
        }
    }

    return K_ERR_NOT_FOUND;
}

kstatus_t bh_bitmap_set_range(bh_bitmap_t *bitmap, size_t start, size_t count) {
    if (!bitmap || (!bitmap->bits && count > 0u)) {
        return K_ERR_INVALID_ARG;
    }
    if (start > bitmap->size_bits || count > bitmap->size_bits - start) {
        return K_ERR_INVALID_ARG;
    }
    if (count == 0u) {
        return K_OK;
    }

    size_t end = start + count;
    size_t first_byte = start / 8u;
    size_t last_byte = (end - 1u) / 8u;
    uint8_t start_mask = (uint8_t)(0xFFu << (start % 8u));
    uint8_t end_mask = (uint8_t)(0xFFu >> (7u - ((end - 1u) % 8u)));

    if (first_byte == last_byte) {
        bitmap->bits[first_byte] |= (uint8_t)(start_mask & end_mask);
        return K_OK;
    }

    size_t cur = first_byte;
    if ((start % 8u) != 0u) {
        bitmap->bits[cur] |= start_mask;
        cur++;
    }

    size_t full_end = ((end % 8u) == 0u) ? (last_byte + 1u) : last_byte;
    if (full_end > cur) {
        memset(bitmap->bits + cur, 0xFF, full_end - cur);
    }

    if ((end % 8u) != 0u) {
        bitmap->bits[last_byte] |= end_mask;
    }

    return K_OK;
}

kstatus_t bh_bitmap_clear_range(bh_bitmap_t *bitmap, size_t start, size_t count) {
    if (!bitmap || (!bitmap->bits && count > 0u)) {
        return K_ERR_INVALID_ARG;
    }
    if (start > bitmap->size_bits || count > bitmap->size_bits - start) {
        return K_ERR_INVALID_ARG;
    }
    if (count == 0u) {
        return K_OK;
    }

    size_t end = start + count;
    size_t first_byte = start / 8u;
    size_t last_byte = (end - 1u) / 8u;
    uint8_t start_mask = (uint8_t)(0xFFu << (start % 8u));
    uint8_t end_mask = (uint8_t)(0xFFu >> (7u - ((end - 1u) % 8u)));

    if (first_byte == last_byte) {
        bitmap->bits[first_byte] &= (uint8_t)~(start_mask & end_mask);
        return K_OK;
    }

    size_t cur = first_byte;
    if ((start % 8u) != 0u) {
        bitmap->bits[cur] &= (uint8_t)~start_mask;
        cur++;
    }

    size_t full_end = ((end % 8u) == 0u) ? (last_byte + 1u) : last_byte;
    if (full_end > cur) {
        memset(bitmap->bits + cur, 0x00, full_end - cur);
    }

    if ((end % 8u) != 0u) {
        bitmap->bits[last_byte] &= (uint8_t)~end_mask;
    }

    return K_OK;
}
