/* Changes of an address space in tests without threads, see aspace_begin_change(). Included by
 * one source file of a test. */
#ifndef ASPACE_CHANGE_STUB_H
#define ASPACE_CHANGE_STUB_H

#include <assert.h>
#include <stddef.h>

#include "mm/aspace.h"

static uint32_t g_changes; /* what began and did not end yet */
static uint32_t g_changer; /* something with an address */

uint32_t aspace_begin_change(address_space_t *aspace) {
    assert(aspace);
    aspace->changer = (struct bh_thread *)&g_changer;
    return ++g_changes;
}

void aspace_end_change(address_space_t *aspace, uint32_t begun) {
    assert(aspace && begun == g_changes); /* the last one first */
    if (--g_changes == 0U) aspace->changer = NULL;
}

#endif
