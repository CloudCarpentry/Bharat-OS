#include "mm/mem_model.h"
#include "mm/tlb.h"
#include "mm/tlb_internal.h"
#include "hal/hal_tlb.h"
#include "hal/hal.h"
#include "panic.h"
#include "bharat/cpu_local.h"

int tlb_invalidate_local(vm_aspace_t *aspace, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    mem_model_t model = mem_model_get_current();
    if (model == MEM_MODEL_MPU || model == MEM_MODEL_NONE) return 0; // truthful no-op for MPU_ONLY
    if (!aspace || !active_hal_tlb) return -1;
    if (model == MEM_MODEL_MMU_LITE && (kind == TLB_INV_PAGE || kind == TLB_INV_RANGE)) {
        kind = TLB_INV_ASPACE;
    }


    uint32_t current_core = hal_cpu_get_id();

    // Check if we are running the target aspace locally
    if (g_cpu_locals[current_core].current_as_id != aspace->object_id) {
        return 0; // No need to local flush if not active
    }

    const hal_tlb_caps_t *caps = hal_tlb_caps();
    const bool can_page = caps && caps->supports_page_flush;
    const bool can_range = caps && caps->supports_range_flush;
    const bool can_aspace = caps && caps->supports_aspace_flush;

    if (kind == TLB_INV_PAGE && can_page && active_hal_tlb->flush_page_local) {
        active_hal_tlb->flush_page_local(va);
        g_tlb_cpu_state[current_core].page_flushes++;
    } else if (kind == TLB_INV_RANGE && can_range && active_hal_tlb->flush_range_local) {
        active_hal_tlb->flush_range_local(va, len);
        g_tlb_cpu_state[current_core].range_flushes++;
    } else if ((kind == TLB_INV_ASPACE || kind == TLB_INV_FULL) && can_aspace && active_hal_tlb->flush_asid_local) {
        active_hal_tlb->flush_asid_local(aspace->object_id & 0xFFFF);
        g_tlb_cpu_state[current_core].aspace_flushes++;
    } else if (active_hal_tlb->flush_all_local) {
        active_hal_tlb->flush_all_local();
        g_tlb_cpu_state[current_core].full_flushes++;
    }

    g_tlb_cpu_state[current_core].local_flushes++;
    return 0;
}

// Ensure the hal_tlb interface also uses the local tracking correctly
void hal_tlb_invalidate_page(address_space_t *aspace, virt_addr_t va) {
    tlb_invalidate_all(aspace, va, PAGE_SIZE, TLB_INV_PAGE);
}

void hal_tlb_invalidate_range(address_space_t *aspace, virt_addr_t start, size_t len) {
    tlb_invalidate_all(aspace, start, len, TLB_INV_RANGE);
}

void hal_tlb_invalidate_aspace(address_space_t *aspace) {
    tlb_invalidate_all(aspace, 0, 0, TLB_INV_ASPACE);
}

void hal_tlb_invalidate_all(void) {
    const hal_tlb_caps_t *caps = hal_tlb_caps();
    if (caps && caps->supports_broadcast_flush && active_hal_tlb->flush_all_broadcast) {
        /* The callers replaced kernel mappings, which every CPU uses, and cannot go back */
        if (active_hal_tlb->flush_all_broadcast(0U) != K_OK) {
            kernel_panic("a CPU did not flush its TLB after a kernel mapping changed");
        }
        return;
    }

    /* Kernel mappings are in use here even when no user address space is. */
    if (active_hal_tlb && active_hal_tlb->flush_all_local) {
        active_hal_tlb->flush_all_local();
    }
    for (uint32_t i = 0; i < MAX_CPUS; i++) {
        if (g_cpu_locals[i].current_as) {
             tlb_invalidate_all(g_cpu_locals[i].current_as, 0, 0, TLB_INV_FULL);
        }
    }
}

void hal_tlb_invalidate_local_page(virt_addr_t va) {
    if (active_hal_tlb && active_hal_tlb->flush_page_local) {
        active_hal_tlb->flush_page_local(va);
    } else if (active_hal_tlb && active_hal_tlb->flush_all_local) {
        active_hal_tlb->flush_all_local();
    }
}

void hal_tlb_invalidate_local_range(virt_addr_t start, size_t len) {
    if (active_hal_tlb && active_hal_tlb->flush_range_local) {
        active_hal_tlb->flush_range_local(start, len);
    } else if (active_hal_tlb && active_hal_tlb->flush_all_local) {
        active_hal_tlb->flush_all_local(); /* never acknowledge a flush not done */
    }
}

void hal_tlb_invalidate_local_aspace(uint64_t aspace_id) {
    if (active_hal_tlb && active_hal_tlb->flush_asid_local) {
        active_hal_tlb->flush_asid_local(aspace_id & 0xFFFF);
    } else if (active_hal_tlb && active_hal_tlb->flush_all_local) {
        active_hal_tlb->flush_all_local();
    }
}
