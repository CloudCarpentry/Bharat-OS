#include <bharat/kernel/ds/bh_bitmap.h>
#include <bharat/kernel/ds/bh_bitscan.h>
#include <lib/base/string.h>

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
            *out_bit = (i * 8u) + bh_ctz_u32(inv);
            return K_OK;
        }
        i++;
    }

    while (i + sizeof(size_t) <= full_bytes) {
        const size_t word = bh_bitmap_load_word(bits + i);
        if (word != ~(size_t)0u) {
            *out_bit = (i * 8u) + bh_bitmap_word_first(~word);
            return K_OK;
        }
        i += sizeof(size_t);
    }

    while (i < full_bytes) {
        uint8_t inv = (uint8_t)~bits[i];
        if (inv != 0u) {
            *out_bit = (i * 8u) + bh_ctz_u32(inv);
            return K_OK;
        }
        i++;
    }

    if (tail_bits > 0u) {
        uint8_t tail_mask = (uint8_t)((1u << tail_bits) - 1u);
        uint8_t inv = (uint8_t)(~bits[full_bytes]) & tail_mask;
        if (inv != 0u) {
            *out_bit = (full_bytes * 8u) + bh_ctz_u32(inv);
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
            *out_bit = (i * 8u) + bh_ctz_u32(val);
            return K_OK;
        }
        i++;
    }

    while (i + sizeof(size_t) <= full_bytes) {
        const size_t word = bh_bitmap_load_word(bits + i);
        if (word != 0u) {
            *out_bit = (i * 8u) + bh_bitmap_word_first(word);
            return K_OK;
        }
        i += sizeof(size_t);
    }

    while (i < full_bytes) {
        uint8_t val = bits[i];
        if (val != 0u) {
            *out_bit = (i * 8u) + bh_ctz_u32(val);
            return K_OK;
        }
        i++;
    }

    if (tail_bits > 0u) {
        uint8_t tail_mask = (uint8_t)((1u << tail_bits) - 1u);
        uint8_t val = bits[full_bytes] & tail_mask;
        if (val != 0u) {
            *out_bit = (full_bytes * 8u) + bh_ctz_u32(val);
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

/* The first bit in [pos, end) that is set, or clear if flip is 0xFF. end if there is none. */
static size_t next_bit(const uint8_t *bits, size_t pos, size_t end, uint8_t flip) {
    const size_t word_flip = (flip != 0u) ? ~(size_t)0u : 0u;

    while (pos < end) {
        const uint8_t *byte = bits + (pos / 8u);
        size_t found;
        if ((pos % 8u) == 0u && end - pos >= sizeof(size_t) * 8u &&
            ((uintptr_t)byte & (sizeof(size_t) - 1u)) == 0u) {
            const size_t word = bh_bitmap_load_word(byte) ^ word_flip;
            if (word == 0u) {
                pos += sizeof(size_t) * 8u;
                continue;
            }
            found = pos + bh_bitmap_word_first(word);
        } else {
            const uint32_t rest = (uint32_t)(uint8_t)(*byte ^ flip) >> (pos % 8u);
            if (rest == 0u) {
                const size_t step = 8u - (pos % 8u);
                if (step >= end - pos) {
                    return end;
                }
                pos += step;
                continue;
            }
            found = pos + bh_ctz_u32(rest);
        }
        return found < end ? found : end;
    }
    return end;
}

kstatus_t bh_bitmap_find_clear_range(const bh_bitmap_t *bitmap, size_t start, size_t count,
                                     size_t alignment, size_t align_offset, size_t *out_bit) {
    if (!bitmap || !out_bit || count == 0u || alignment == 0u ||
        (alignment & (alignment - 1u)) != 0u || (!bitmap->bits && bitmap->size_bits != 0u)) {
        return K_ERR_INVALID_ARG;
    }

    const size_t size = bitmap->size_bits;
    size_t pos = start;
    while (pos < size) {
        pos = next_bit(bitmap->bits, pos, size, 0xFFu);
        const size_t past = (pos + align_offset) & (alignment - 1u);
        const size_t skip = (past != 0u) ? alignment - past : 0u;
        if (skip >= size - pos) {
            break;
        }
        pos += skip;
        if (count > size - pos) {
            break;
        }
        const size_t taken = next_bit(bitmap->bits, pos, pos + count, 0u);
        if (taken == pos + count) {
            *out_bit = pos;
            return K_OK;
        }
        pos = taken + 1u;
    }
    return K_ERR_NOT_FOUND;
}

static bool range_is(const bh_bitmap_t *bitmap, size_t start, size_t count, uint8_t flip) {
    if (!bitmap || start > bitmap->size_bits || count > bitmap->size_bits - start) {
        return false;
    }
    if (count == 0u) {
        return true;
    }
    return bitmap->bits && next_bit(bitmap->bits, start, start + count, flip) == start + count;
}

bool bh_bitmap_range_is_set(const bh_bitmap_t *bitmap, size_t start, size_t count) {
    return range_is(bitmap, start, count, 0xFFu);
}

bool bh_bitmap_range_is_clear(const bh_bitmap_t *bitmap, size_t start, size_t count) {
    return range_is(bitmap, start, count, 0u);
}
