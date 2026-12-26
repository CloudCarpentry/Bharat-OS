#include "mm/mem_account.h"

#include "bharat_config.h"
#include "mm.h"

size_t mem_account_default_limit(void) {
#if BHARAT_MPU_USER_SIZE > 0
    /* All programs live in one small window, which holds their images as well */
    return BHARAT_MPU_USER_SIZE / 2U;
#else
    const uint64_t bytes = mm_total_pages() * PAGE_SIZE / 4U;
    return bytes > (size_t)-1 ? (size_t)-1 : (size_t)bytes;
#endif
}
