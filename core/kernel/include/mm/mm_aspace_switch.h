#ifndef BHARAT_MM_ASPACE_SWITCH_H
#define BHARAT_MM_ASPACE_SWITCH_H

#include <stdbool.h>
#include <stdint.h>
#include "aspace.h"

#ifdef __cplusplus
extern "C" {
#endif

void mm_switch_active_aspace(uint32_t core_id, address_space_t *prev_as, address_space_t *next_as);

/* Whether an idle CPU may stay in this address space for a moment, so that it need not load
 * it again if the same program goes on. It counts as active there meanwhile: the space cannot
 * be destroyed, and changes to its mappings reach this CPU as if the program still ran. */
bool mm_idle_may_stay_in(const address_space_t *aspace);

void vm_debug_validate_active_tracking(void);

#ifdef __cplusplus
}
#endif

#endif // BHARAT_MM_ASPACE_SWITCH_H
