#include "../../../../include/mm/mm_aspace_switch.h"
#include "hal/hal.h"
#include "../../../../include/bharat/cpu_local.h"
#include "../../../../include/kernel.h"
#include "../../../../include/panic.h"
#include "console/console_core.h"
#include "../../../../include/mm/tlb_internal.h"
#include "../../../../include/hal/hal_mpa.h"

extern phys_addr_t vmm_get_kernel_root(void);

void mm_switch_active_aspace(uint32_t core_id, address_space_t *prev_as, address_space_t *next_as) {
    if (core_id >= MAX_CPUS) return;

    if (prev_as == next_as) {
        if (next_as) {
            g_cpu_locals[core_id].current_as = next_as;
            g_cpu_locals[core_id].current_as_id = next_as->object_id;
            g_tlb_cpu_state[core_id].active_aspace = next_as;
        } else {
            g_cpu_locals[core_id].current_as = NULL;
            g_cpu_locals[core_id].current_as_id = KERNEL_AS_ID;
            g_tlb_cpu_state[core_id].active_aspace = NULL;
        }
        return;
    }

    /* A CPU is in the active mask for as long as its hardware may use the tables:
     * from before the new root is loaded until after the old one is gone. */
    if (next_as) {
        g_cpu_locals[core_id].current_as = next_as;
        g_cpu_locals[core_id].current_as_id = next_as->object_id;
        g_tlb_cpu_state[core_id].active_aspace = next_as;
        aspace_activate_on_cpu(next_as, core_id);
    } else {
        g_cpu_locals[core_id].current_as = NULL;
        g_cpu_locals[core_id].current_as_id = KERNEL_AS_ID;
        g_tlb_cpu_state[core_id].active_aspace = NULL;
    }

    __asm__ volatile("" ::: "memory");

    if (next_as && next_as->prot_domain) {
        if (prot_domain_activate(next_as->prot_domain) != K_OK) {
            kernel_panic("mm_switch_active_aspace: MPU/PMP protection activation failed");
        }
    } else if (!next_as && prev_as->root_pt && active_mem_protect &&
               active_mem_protect->cpu_ops.set_root) {
        /* A kernel thread can run while prev_as is destroyed and its tables are
         * freed, so it must not keep running on them. */
        active_mem_protect->cpu_ops.set_root(vmm_get_kernel_root());
    } else if (!next_as && prev_as->prot_domain &&
               prot_domain_deactivate(prev_as->prot_domain) != K_OK) {
        kernel_panic("mm_switch_active_aspace: cannot close the previous program's regions");
    }

    if (prev_as) {
        aspace_deactivate_on_cpu(prev_as, core_id);
    }
}

bool mm_idle_may_stay_in(const address_space_t *aspace) {
    /* Without page tables the regions of an MPU are closed at once: loading them is cheap */
    return aspace && aspace->root_pt && aspace->state == ASPACE_STATE_ACTIVE;
}

void vm_debug_validate_active_tracking(void) {
    /* Only this CPU's entry: another CPU may be in the middle of a switch. */
    uint32_t cpu = hal_cpu_get_id();
    address_space_t *as = g_cpu_locals[cpu].current_as;
    if (as && !(aspace_get_active_mask(as) & (1ULL << cpu))) {
        kernel_panic("vm_debug_validate_active_tracking: active_mask out of sync\n");
    }
}
