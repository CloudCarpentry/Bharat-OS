#include <bharat/kernel/ds/bh_id_allocator.h>
#include <kernel/status.h>
#include <lib/base/string.h>

static inline uint32_t bh_id_ctz_u8(uint8_t v) {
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

static inline uint32_t bh_id_ctz_word(size_t v) {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    for (size_t b = 0; b < sizeof(size_t); b++) {
        uint8_t byte_val = (uint8_t)(v >> ((sizeof(size_t) - 1u - b) * 8u));
        if (byte_val != 0u) {
            return (uint32_t)(b * 8u) + bh_id_ctz_u8(byte_val);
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
    return n + bh_id_ctz_u8((uint8_t)(v & 0xFFu));
#endif
}

static bool find_clear_in_range(const uint8_t *bitmap, uint32_t lo, uint32_t hi, uint32_t *out_id) {
    if (lo >= hi) {
        return false;
    }

    uint32_t first_byte = lo >> 3u;
    uint32_t last_byte = (hi - 1u) >> 3u;
    uint8_t start_mask = (uint8_t)(0xFFu << (lo & 7u));
    uint8_t end_mask = (uint8_t)(0xFFu >> (7u - ((hi - 1u) & 7u)));

    if (first_byte == last_byte) {
        uint8_t inv = (uint8_t)(~bitmap[first_byte]) & (uint8_t)(start_mask & end_mask);
        if (inv != 0u) {
            *out_id = (first_byte << 3u) + bh_id_ctz_u8(inv);
            return true;
        }
        return false;
    }

    uint32_t cur = first_byte;
    if ((lo & 7u) != 0u) {
        uint8_t inv = (uint8_t)(~bitmap[cur]) & start_mask;
        if (inv != 0u) {
            *out_id = (cur << 3u) + bh_id_ctz_u8(inv);
            return true;
        }
        cur++;
    }

    uint32_t full_end = ((hi & 7u) == 0u) ? (last_byte + 1u) : last_byte;

    while (cur < full_end && (((uintptr_t)(bitmap + cur) & (sizeof(size_t) - 1u)) != 0u)) {
        uint8_t inv = (uint8_t)~bitmap[cur];
        if (inv != 0u) {
            *out_id = (cur << 3u) + bh_id_ctz_u8(inv);
            return true;
        }
        cur++;
    }

    while (cur + (uint32_t)sizeof(size_t) <= full_end) {
        size_t word;
        memcpy(&word, bitmap + cur, sizeof(word));
        if (word != ~(size_t)0u) {
            *out_id = (cur << 3u) + bh_id_ctz_word(~word);
            return true;
        }
        cur += (uint32_t)sizeof(size_t);
    }

    while (cur < full_end) {
        uint8_t inv = (uint8_t)~bitmap[cur];
        if (inv != 0u) {
            *out_id = (cur << 3u) + bh_id_ctz_u8(inv);
            return true;
        }
        cur++;
    }

    if ((hi & 7u) != 0u) {
        uint8_t inv = (uint8_t)(~bitmap[last_byte]) & end_mask;
        if (inv != 0u) {
            *out_id = (last_byte << 3u) + bh_id_ctz_u8(inv);
            return true;
        }
    }

    return false;
}

static void clear_bit_range(uint8_t *bitmap, uint32_t start, uint32_t end) {
    if (start >= end) {
        return;
    }

    uint32_t first_byte = start >> 3u;
    uint32_t last_byte = (end - 1u) >> 3u;
    uint8_t start_mask = (uint8_t)(0xFFu << (start & 7u));
    uint8_t end_mask = (uint8_t)(0xFFu >> (7u - ((end - 1u) & 7u)));

    if (first_byte == last_byte) {
        bitmap[first_byte] &= (uint8_t)~(start_mask & end_mask);
        return;
    }

    uint32_t cur = first_byte;
    if ((start & 7u) != 0u) {
        bitmap[cur] &= (uint8_t)~start_mask;
        cur++;
    }

    uint32_t full_end = ((end & 7u) == 0u) ? (last_byte + 1u) : last_byte;
    if (full_end > cur) {
        memset(bitmap + cur, 0x00, full_end - cur);
    }

    if ((end & 7u) != 0u) {
        bitmap[last_byte] &= (uint8_t)~end_mask;
    }
}

kstatus_t bh_id_allocator_init(bh_id_allocator_t *alloc, uint8_t *bitmap, uint32_t capacity) {
    if (!alloc || !bitmap || capacity == 0u) {
        return K_ERR_INVALID_ARG;
    }

    alloc->capacity = capacity;
    alloc->bitmap = bitmap;
    alloc->next_hint = 0u;
    alloc->allocated_count = 0u;

    size_t num_bytes = ((size_t)capacity / 8u) + (((capacity % 8u) != 0u) ? 1u : 0u);
    memset(bitmap, 0, num_bytes);

    return K_OK;
}

kstatus_t bh_id_allocator_grow(bh_id_allocator_t *alloc, uint32_t new_capacity) {
    if (!alloc || !alloc->bitmap || new_capacity <= alloc->capacity) {
        return K_ERR_INVALID_ARG;
    }

    clear_bit_range(alloc->bitmap, alloc->capacity, new_capacity);
    alloc->next_hint = alloc->capacity;
    alloc->capacity = new_capacity;
    return K_OK;
}

kstatus_t bh_id_allocator_alloc(bh_id_allocator_t *alloc, uint32_t *out_id) {
    if (!alloc || !alloc->bitmap || !out_id) {
        return K_ERR_INVALID_ARG;
    }

    if (alloc->allocated_count >= alloc->capacity) {
        return K_ERR_PMM_EXHAUSTED;
    }

    uint32_t start = (alloc->next_hint < alloc->capacity) ? alloc->next_hint : 0u;
    uint32_t id = 0u;

    if (!find_clear_in_range(alloc->bitmap, start, alloc->capacity, &id)) {
        if (start == 0u || !find_clear_in_range(alloc->bitmap, 0u, start, &id)) {
            return K_ERR_PMM_EXHAUSTED;
        }
    }

    alloc->bitmap[id >> 3u] |= (uint8_t)(1u << (id & 7u));
    alloc->allocated_count++;
    alloc->next_hint = (id + 1u == alloc->capacity) ? 0u : (id + 1u);
    *out_id = id;
    return K_OK;
}

kstatus_t bh_id_allocator_free(bh_id_allocator_t *alloc, uint32_t id) {
    if (!alloc || !alloc->bitmap || id >= alloc->capacity) {
        return K_ERR_INVALID_ARG;
    }

    uint32_t byte_idx = id >> 3u;
    uint8_t bit_mask = (uint8_t)(1u << (id & 7u));

    if (!(alloc->bitmap[byte_idx] & bit_mask)) {
        return K_ERR_ALREADY_EXISTS; /* Actually "already free" */
    }

    alloc->bitmap[byte_idx] &= (uint8_t)~bit_mask;
    alloc->allocated_count--;
    return K_OK;
}

bool bh_id_allocator_is_allocated(const bh_id_allocator_t *alloc, uint32_t id) {
    if (!alloc || !alloc->bitmap || id >= alloc->capacity) {
        return false;
    }

    uint32_t byte_idx = id >> 3u;
    uint8_t bit_mask = (uint8_t)(1u << (id & 7u));

    return (alloc->bitmap[byte_idx] & bit_mask) != 0u;
}

uint32_t bh_id_allocator_capacity(const bh_id_allocator_t *alloc) {
    return alloc ? alloc->capacity : 0u;
}
