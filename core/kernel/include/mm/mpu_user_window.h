#ifndef BHARAT_MM_MPU_USER_WINDOW_H
#define BHARAT_MM_MPU_USER_WINDOW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kernel/status.h"
#include "mm/aspace.h"

/*
 * Region protection does not translate addresses, so all programs of an MPU build
 * share one range of RAM that the page allocator never hands out. Each program gets
 * a block of it: a power of two in size and aligned to that size, so that every part
 * of the program needs as few protection regions as at any other address.
 */

/* Gives the address space a block of at least `size` bytes and sets its user range to
 * that block. The account of the address space pays for it. An address space holds one block for its whole life. */
kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size);

/* Gives the block back. The protection domain must be gone already. */
void mpu_user_window_release(address_space_t *aspace);

/* Memory that several programs may use together also has to come from this RAM: the
 * regions of a program must not overlap those of the kernel. The block starts with one
 * reference and goes back with the last. The account pays for it until then. get and put ignore any other address. */
kstatus_t mpu_user_window_alloc_shared(struct mem_account *account, size_t size,
                                       uintptr_t *out_base);
/* True for the start of a block from mpu_user_window_alloc_shared() */
bool mpu_user_window_is_shared(uint64_t base);
void mpu_user_window_get_shared(uint64_t base);
void mpu_user_window_put_shared(uint64_t base);

/* Whether the range is in this RAM. No program may get a region anywhere else. */
bool mpu_user_window_holds(uint64_t base, size_t size);

#endif
