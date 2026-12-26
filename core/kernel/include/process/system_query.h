/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_SYSTEM_QUERY_H
#define BHARAT_SYSTEM_QUERY_H

#include <stdint.h>
#include "kernel.h"

/* Serves BH_BOOTSTRAP_OP_QUERY_SYSTEM, _DEVICE and _BOOT_EVENT, which only read. number says which
 * one, and result is a user address. The caller has checked the authority. */
kstatus_t bh_system_query(uint32_t opcode, uintptr_t number, uintptr_t result);

#endif
