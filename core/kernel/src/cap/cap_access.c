#include "capability/cap_access.h"
#include "cap_internal.h"

typedef struct cap_access_record {
    cap_access_t access;
    bh_cap_locator_t capability;
    struct cap_access_record *next;
} cap_access_record_t;

/* Each list is used by its own CPU only. The kernel is not preemptible and requests
 * from other CPUs are served between threads, so no lock is needed. */
static cap_access_record_t *g_cap_access[MAX_CPUS];

static bool cap_access_overlaps(const cap_access_t *access, const void *object,
                                uint64_t address, uint64_t length) {
    return access->object == object &&
           access->address <= address + (length - 1U) &&
           address <= access->address + (access->length - 1U);
}

static bool cap_access_is_inside(const cap_access_t *access, uint64_t address,
                                 uint64_t length) {
    return access->address >= address &&
           access->address + (access->length - 1U) <= address + (length - 1U);
}

/* The record leaves the list while its access is being ended, and returns if that
 * fails, so end() never sees the list half changed. */
static kstatus_t cap_access_end_record(cap_access_record_t **link) {
    cap_access_record_t **list = &g_cap_access[hal_cpu_get_id()];
    cap_access_record_t *record = *link;
    *link = record->next;

    kstatus_t status = record->access.end(&record->access);
    if (status != K_OK) {
        record->next = *list;
        *list = record;
        return status;
    }
    kfree(record);
    return K_OK;
}

kstatus_t cap_access_begin(capability_table_t *table, uint32_t pinned_slot,
                           const cap_access_t *access) {
    if (table == NULL || access == NULL || access->end == NULL || access->object == NULL ||
        access->length == 0U || access->address + (access->length - 1U) < access->address ||
        cap_table_entry(table, pinned_slot) == NULL) {
        return K_ERR_INVALID_ARG;
    }
    uint32_t core = hal_cpu_get_id();
    if (core >= MAX_CPUS || table->owner_core != core) {
        return K_ERR_CAP_OWNERSHIP;
    }
    for (const cap_access_record_t *r = g_cap_access[core]; r != NULL; r = r->next) {
        if (cap_access_overlaps(&r->access, access->object, access->address,
                                access->length)) {
            return K_ERR_VM_ALREADY_MAPPED;
        }
    }

    cap_access_record_t *record = kmalloc(sizeof(*record));
    if (record == NULL) {
        return K_ERR_NO_MEMORY;
    }
    record->access = *access;
    record->access.unmapped = false;

    spin_lock(&table->lock);
    const capability_entry_t *entry = cap_table_entry(table, pinned_slot);
    bool usable = entry->in_use != 0U && entry->state == CAP_STATE_LIVE &&
                  entry->active_pins != 0U;
    record->capability = cap_locator_make(table, pinned_slot, entry->generation, 0U);
    spin_unlock(&table->lock);
    if (!usable) {
        kfree(record);
        return K_ERR_CAP_REVOKED;
    }

    record->next = g_cap_access[core];
    g_cap_access[core] = record;
    return K_OK;
}

void cap_access_cancel(const void *object, uint64_t address, uint64_t length) {
    cap_access_record_t **link = &g_cap_access[hal_cpu_get_id()];
    while (*link != NULL) {
        cap_access_record_t *record = *link;
        if (record->access.object == object && record->access.address == address &&
            record->access.length == length) {
            *link = record->next;
            kfree(record);
            return;
        }
        link = &record->next;
    }
}

kstatus_t cap_access_end(const void *object, uint64_t address, uint64_t length) {
    if (object == NULL || length == 0U || address + (length - 1U) < address) {
        return K_ERR_INVALID_ARG;
    }
    cap_access_record_t **list = &g_cap_access[hal_cpu_get_id()];
    kstatus_t result = K_ERR_NOT_FOUND;
    for (const cap_access_record_t *r = *list; r != NULL; r = r->next) {
        if (cap_access_overlaps(&r->access, object, address, length)) {
            if (!cap_access_is_inside(&r->access, address, length)) {
                return K_ERR_BUSY;
            }
            result = K_OK;
        }
    }

    cap_access_record_t **link = list;
    while (*link != NULL) {
        if (!cap_access_overlaps(&(*link)->access, object, address, length)) {
            link = &(*link)->next;
            continue;
        }
        kstatus_t status = cap_access_end_record(link);
        if (status != K_OK) {
            return status;
        }
        link = list;
    }
    return result;
}

kstatus_t cap_access_find(const void *object, uint64_t address, cap_access_end_fn end,
                          const capability_table_t *table, uint32_t *out_cap_id) {
    for (const cap_access_record_t *r = g_cap_access[hal_cpu_get_id()]; r != NULL; r = r->next) {
        if (r->access.end == end && cap_access_overlaps(&r->access, object, address, 1U) &&
            r->capability.cspace_id == table->cspace_id) {
            *out_cap_id = (uint32_t)(r->capability.slot + 1U) |
                          (r->capability.generation << BH_CAP_GEN_SHIFT);
            return K_OK;
        }
    }
    return K_ERR_NOT_FOUND;
}

kstatus_t cap_access_end_object(const void *object) {
    kstatus_t status = cap_access_end(object, 0U, UINT64_MAX);
    return status == K_ERR_NOT_FOUND ? K_OK : status;
}

kstatus_t cap_access_end_capability(const bh_cap_locator_t *capability) {
    cap_access_record_t **list = &g_cap_access[hal_cpu_get_id()];
    cap_access_record_t **link = list;
    while (*link != NULL) {
        if (!cap_locator_same(&(*link)->capability, capability)) {
            link = &(*link)->next;
            continue;
        }
        kstatus_t status = cap_access_end_record(link);
        if (status != K_OK) {
            return status;
        }
        link = list;
    }
    return K_OK;
}
