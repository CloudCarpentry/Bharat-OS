#include <bharat/kernel/ds/bh_id_allocator.h>
#include <bharat/kernel/ds/bh_bitscan.h>
#include <kernel/status.h>
#include <lib/base/string.h>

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
            *out_id = (first_byte << 3u) + bh_ctz_u32(inv);
            return true;
        }
        return false;
    }

    uint32_t cur = first_byte;
    if ((lo & 7u) != 0u) {
        uint8_t inv = (uint8_t)(~bitmap[cur]) & start_mask;
        if (inv != 0u) {
            *out_id = (cur << 3u) + bh_ctz_u32(inv);
            return true;
        }
        cur++;
    }

    uint32_t full_end = ((hi & 7u) == 0u) ? (last_byte + 1u) : last_byte;

    while (cur < full_end && (((uintptr_t)(bitmap + cur) & (sizeof(size_t) - 1u)) != 0u)) {
        uint8_t inv = (uint8_t)~bitmap[cur];
        if (inv != 0u) {
            *out_id = (cur << 3u) + bh_ctz_u32(inv);
            return true;
        }
        cur++;
    }

    while (cur + (uint32_t)sizeof(size_t) <= full_end) {
        const size_t word = bh_bitmap_load_word(bitmap + cur);
        if (word != ~(size_t)0u) {
            *out_id = (cur << 3u) + bh_bitmap_word_first(~word);
            return true;
        }
        cur += (uint32_t)sizeof(size_t);
    }

    while (cur < full_end) {
        uint8_t inv = (uint8_t)~bitmap[cur];
        if (inv != 0u) {
            *out_id = (cur << 3u) + bh_ctz_u32(inv);
            return true;
        }
        cur++;
    }

    if ((hi & 7u) != 0u) {
        uint8_t inv = (uint8_t)(~bitmap[last_byte]) & end_mask;
        if (inv != 0u) {
            *out_id = (last_byte << 3u) + bh_ctz_u32(inv);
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
