#ifndef BHARAT_ARM64_TLB_RANGE_H
#define BHARAT_ARM64_TLB_RANGE_H

#include <stdint.h>

#define ARM64_TLB_RANGE_PAGES_MAX 64U /* with one instruction, as it is used here */

/* The operand of "tlbi rvaae1is" (FEAT_TLBIRANGE) for an even number of 4 KiB pages, from 2 to
 * ARM64_TLB_RANGE_PAGES_MAX. Bits 36:0 are the number of the first page, bits 43:39 are half the
 * number of pages less one, and bits 47:46 say that pages have 4 KiB. The scale in bits 45:44, the
 * table level in 38:37 and the ASID above are zero. */
static inline uint64_t arm64_tlb_range_operand(uint64_t first, uint32_t pages) {
    return ((first >> 12) & ((1ULL << 37) - 1U)) | ((uint64_t)(pages / 2U - 1U) << 39) | (1ULL << 46);
}

#endif
