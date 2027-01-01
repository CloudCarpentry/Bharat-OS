/* The operand of the ARM64 instruction that invalidates many pages, read as the processor does */
#include <assert.h>
#include <stdio.h>

#include "tlb_range.h"

int main(void) {
    const uint64_t starts[] = {0U, 0x6C000000U, 0x7FFFFFFFF000U, 0xFFFF800000000000U, 0xFFFFFFFFFFFC0000U};
    for (uint32_t i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        for (uint32_t pages = 2U; pages <= ARM64_TLB_RANGE_PAGES_MAX; pages += 2U) {
            const uint64_t operand = arm64_tlb_range_operand(starts[i], pages);
            const uint64_t scale = (operand >> 44) & 3U;
            const uint64_t number = (operand >> 39) & 0x1FU;
            assert(((number + 1U) << (5U * scale + 1U)) == pages);
            /* The address is 37 bits of the page number, with the last one as the sign */
            const int64_t first = (int64_t)(operand << 27) >> 27;
            assert(((uint64_t)first << 12) == starts[i]);
            assert(((operand >> 46) & 3U) == 1U); /* 4 KiB */
            assert(((operand >> 37) & 3U) == 0U && (operand >> 48) == 0U);
        }
    }
    printf("test_arm64_tlb_range passed\n");
    return 0;
}
