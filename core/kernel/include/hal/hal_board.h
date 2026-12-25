#ifndef BHARAT_HAL_BOARD_H
#define BHARAT_HAL_BOARD_H

#include "boot/boot_info.h"
#include "hal/hal_discovery.h"

/* A board without a device tree implements these to describe itself. Weak: they are null
 * on other boards. */
__attribute__((weak)) void board_describe_boot(boot_info_t *boot);
__attribute__((weak)) void board_describe_hardware(system_discovery_t *discovery);

#endif
