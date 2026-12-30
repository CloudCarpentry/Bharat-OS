#ifndef BHARAT_INTERNAL_XIP_LAYOUT_H
#define BHARAT_INTERNAL_XIP_LAYOUT_H

/* Internal shared Flash/XIP SRAM layout contract between user_image_loader.c
 * and freestanding native XIP applications (not a permanent syscall/UAPI ABI).
 *
 * MPU private SRAM layout from aspace->user_base upward:
 *   [0 .. sram_span)                  : rebased .sdata / .sbss (4 KiB page-aligned)
 *   [sram_span .. sram_span + 12 KiB) : startup page + guard pages (3 * 4096 B)
 *   [... .. stack_top)                : initial user stack (stack_size bytes)
 */
#define BH_XIP_GUARD_AND_STARTUP_PAGES 3U
#define BH_XIP_PAGE_SIZE 4096U

#define BH_XIP_SRAM_CLAIM_BYTES(sram_span, stack_size) \
    ((size_t)(sram_span) + (BH_XIP_GUARD_AND_STARTUP_PAGES * BH_XIP_PAGE_SIZE) + (size_t)(stack_size))

#endif /* BHARAT_INTERNAL_XIP_LAYOUT_H */
