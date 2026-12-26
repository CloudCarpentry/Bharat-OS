#ifndef BHARAT_DISPLAY_HANDOFF_H
#define BHARAT_DISPLAY_HANDOFF_H

#include <stdint.h>
#include "capability.h"

/* Serves BH_BOOTSTRAP_OP_TAKE_DISPLAY: gives the memory of the boot screen to the program
 * that owns table, once. result is a user address for a bh_boot_display_t. After that the
 * kernel does not draw any more. */
kstatus_t bh_display_take(capability_table_t *table, uintptr_t result);

#endif
