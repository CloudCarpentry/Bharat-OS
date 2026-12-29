#ifndef BHARAT_KERNEL_DS_BH_BITSCAN_H
#define BHARAT_KERNEL_DS_BH_BITSCAN_H

#include <stddef.h>
#include <stdint.h>

/**
 * @file bh_bitscan.h
 * @brief Find the first set bit of a word, for bitmaps that are searched word by word
 *
 * No state and no locking. Bit n of a byte bitmap is bit n % 8 of byte n / 8.
 */

/** The lowest set bit. v must not be 0. */
static inline uint32_t bh_ctz_u32(uint32_t v) {
#if (defined(__GNUC__) || defined(__clang__)) && !defined(BHARAT_BITMAP_PORTABLE_FALLBACK)
    return (uint32_t)__builtin_ctz(v);
#else
    uint32_t n = 0U;
    if ((v & 0xFFFFU) == 0U) { n += 16U; v >>= 16U; }
    if ((v & 0xFFU) == 0U) { n += 8U; v >>= 8U; }
    if ((v & 0x0FU) == 0U) { n += 4U; v >>= 4U; }
    if ((v & 0x03U) == 0U) { n += 2U; v >>= 2U; }
    if ((v & 0x01U) == 0U) { n += 1U; }
    return n;
#endif
}

/**
 * Read a word of a byte bitmap. p must be aligned to sizeof(size_t).
 *
 * The kernel is built with -fno-builtin, so a plain memcpy() here would be a call through the
 * HAL for every word. __builtin_memcpy() is a single load.
 */
static inline size_t bh_bitmap_load_word(const uint8_t *p) {
    size_t word;
#if defined(__GNUC__) || defined(__clang__)
    __builtin_memcpy(&word, __builtin_assume_aligned(p, sizeof(word)), sizeof(word));
#else
    uint8_t *bytes = (uint8_t *)&word;
    for (size_t i = 0U; i < sizeof(word); ++i) {
        bytes[i] = p[i];
    }
#endif
    return word;
}

/** The first set bit of a word from bh_bitmap_load_word(), in the order of the bitmap.
 * word must not be 0. */
static inline uint32_t bh_bitmap_word_first(size_t word) {
#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
    uint32_t bit = 0U;
    for (uint32_t shift = (uint32_t)(sizeof(word) - 1U) * 8U;; shift -= 8U, bit += 8U) {
        const uint32_t byte = (uint32_t)(word >> shift) & 0xFFU;
        if (byte != 0U) {
            return bit + bh_ctz_u32(byte);
        }
    }
#else
    const uint32_t low = (uint32_t)word;
    if (low != 0U) {
        return bh_ctz_u32(low);
    }
    return 32U + bh_ctz_u32((uint32_t)((uint64_t)word >> 32U));
#endif
}

#endif // BHARAT_KERNEL_DS_BH_BITSCAN_H
