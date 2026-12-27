#ifndef BHARAT_KERNEL_WATCHDOG_H
#define BHARAT_KERNEL_WATCHDOG_H

#include <stdbool.h>
#include <stdint.h>
#include "bharat_config.h" /* BHARAT_ENABLE_WATCHDOG and what belongs to it */
#include "kernel/status.h"

/* What a watchdog can do. There is no operation to stop it, on purpose. All calls come from
 * the CPU of the first program, one at a time. */
typedef struct {
    const char *name;
    uint32_t kind;         /* BH_WATCHDOG_KIND_* */
    uint32_t reset_reason; /* BH_RESET_REASON_* */
    uint32_t min_timeout_ms;
    uint32_t max_timeout_ms;
    kstatus_t (*start)(uint32_t timeout_ms);
    void (*kick)(void);
} bh_watchdog_device_t;

/* Chooses the watchdog of this machine, before there are programs. A device goes before
 * the virtual watchdog. */
void bh_system_watchdog_find(void);
/* The BH_BOOTSTRAP_OP_*_WATCHDOG operations, for a caller with the right to use them */
kstatus_t bh_system_watchdog_invoke(uintptr_t opcode, uintptr_t arg0, uintptr_t arg1);

/* Intel 6300ESB, a PCI device. False if the machine has none. */
bool bh_i6300esb_find(bh_watchdog_device_t *out);

extern const bh_watchdog_device_t bh_virtual_watchdog;
/* In every timer interrupt: restarts the machine when the time is over */
void bh_virtual_watchdog_tick(void);
/* UINT64_MAX if this CPU has no watchdog to look after. An idle CPU wakes up for it. */
uint64_t bh_virtual_watchdog_remaining_ns(void);

#endif
