#include "mm/vm_memory_cap.h"
#include "capability/cap_access.h"
#include "mm/tlb.h"
#include "hal/hal_pt.h"

static kstatus_t vm_memory_cap_end_page(cap_access_t *access) {
    address_space_t *space = access->object;
    virt_addr_t va = (virt_addr_t)access->address;
    if (!access->unmapped) {
        if (mm_vmm_unmap_page(space, va) != 0) {
            return K_ERR_BAD_STATE;
        }
        access->unmapped = true;
    }
    return tlb_invalidate_all(space, va, PAGE_SIZE, TLB_INV_PAGE) == 0 ? K_OK : K_ERR_TIMEOUT;
}

static kstatus_t vm_memory_cap_pin(capability_table_t *table, uint32_t cap_id,
                                   cap_rights_mask_t rights, capability_entry_t *out_entry,
                                   uint32_t *out_slot) {
    if (table == NULL || !bh_cap_is_valid_encoding(cap_id)) {
        return K_ERR_CAP_INVALID;
    }
    cap_validation_request_t request = {
        .cap_id = cap_id,
        .expected_object_type = CAP_TYPE_MEMORY,
        .required_rights = rights,
        .requester_pid = table->owner_pid,
        .expected_generation = bh_cap_generation(cap_id),
    };
    return cap_validate_and_pin(table, &request, out_entry, out_slot);
}

kstatus_t vm_memory_cap_map_page(capability_table_t *table, uint32_t cap_id,
                                 address_space_t *space, virt_addr_t va, uint32_t flags) {
    capability_entry_t entry;
    uint32_t slot;
    if (space == NULL || (va & (PAGE_SIZE - 1U)) != 0U) {
        return K_ERR_INVALID_ARG;
    }
    kstatus_t status = vm_memory_cap_pin(table, cap_id, CAP_RIGHT_MEMORY_MAP, &entry, &slot);
    if (status != K_OK) {
        return status;
    }
    if (cap_memory_is_read_only(&entry) && (flags & HAL_PT_FLAG_WRITE) != 0U) {
        cap_unpin(table, slot);
        return K_ERR_CAP_DENIED;
    }

    if (cap_memory_is_uncached(&entry)) flags |= HAL_PT_FLAG_NOCACHE;
    if (cap_memory_is_device(&entry)) flags |= HAL_PT_FLAG_DEVICE;

    cap_access_t access = {.end = vm_memory_cap_end_page, .object = space,
                           .address = va, .length = PAGE_SIZE};
    status = cap_access_begin(table, slot, &access);
    if (status == K_OK) {
        status = (kstatus_t)mm_vmm_map_page(space, va, (phys_addr_t)entry.object_ref, flags);
        if (status != K_OK) {
            cap_access_cancel(space, va, PAGE_SIZE);
        }
    }
    cap_unpin(table, slot);
    return status;
}

kstatus_t vm_memory_cap_unmap_page(capability_table_t *table, uint32_t cap_id,
                                   address_space_t *space, virt_addr_t va) {
    capability_entry_t entry;
    uint32_t slot;
    if (space == NULL || (va & (PAGE_SIZE - 1U)) != 0U) {
        return K_ERR_INVALID_ARG;
    }
    kstatus_t status = vm_memory_cap_pin(table, cap_id, CAP_RIGHT_MEMORY_UNMAP, &entry, &slot);
    if (status != K_OK) {
        return status;
    }
    status = cap_access_end(space, va, PAGE_SIZE);
    cap_unpin(table, slot);
    return status == K_ERR_NOT_FOUND ? K_ERR_VM_UNMAPPED : status;
}
