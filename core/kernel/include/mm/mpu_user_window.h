#ifndef BHARAT_MM_MPU_USER_WINDOW_H
#define BHARAT_MM_MPU_USER_WINDOW_H

#include <stddef.h>

#include "kernel/status.h"
#include "mm/aspace.h"

/*
 * Region protection does not translate addresses, so all programs of an MPU build
 * share one range of RAM that the page allocator never hands out. Each program gets
 * a block of it: a power of two in size and aligned to that size, so that every part
 * of the program needs as few protection regions as at any other address.
 */

/* Gives the address space a block of at least `size` bytes and sets its user range to
 * that block. An address space holds one block for its whole life. */
kstatus_t mpu_user_window_claim(address_space_t *aspace, size_t size);

/* Gives the block back. The protection domain must be gone already. */
void mpu_user_window_release(address_space_t *aspace);

#endif
