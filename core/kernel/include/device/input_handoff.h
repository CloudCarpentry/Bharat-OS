#ifndef BHARAT_INPUT_HANDOFF_H
#define BHARAT_INPUT_HANDOFF_H

#include <stdbool.h>
#include <stdint.h>
#include "capability.h"

/* Looks for input devices and turns them on, once, before the first program starts. The
 * kernel does not read them. Without a screen that is only memory it also looks for a virtio
 * GPU, and returns true if there is one. The kernel does not draw on it. */
bool bh_input_devices_find(bool has_screen);

/* Serves BH_BOOTSTRAP_OP_TAKE_INPUT_DEVICE: gives the next device to the program that owns
 * table. result is a user address for a bh_boot_input_device_t. */
kstatus_t bh_input_device_take(capability_table_t *table, uintptr_t result);

/* Serves BH_BOOTSTRAP_OP_TAKE_GPU in the same way */
kstatus_t bh_gpu_take(capability_table_t *table, uintptr_t result);

/* Serves BH_DEVICE_OP_NOTIFY_INTERRUPT for the input device whose registers are there. endpoint:
 * the object that a capability refers to, or 0. */
kstatus_t bh_input_device_notify(uint64_t registers, uint64_t endpoint);

#endif
