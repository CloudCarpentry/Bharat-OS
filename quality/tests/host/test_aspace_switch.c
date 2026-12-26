/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <bharat/cpu_local.h>
#include <hal/hal_mpa.h>
#include <mm/mm_aspace_switch.h>
#include <mm/tlb_internal.h>

/*
 * A CPU must be in an address space's active mask whenever its hardware may use
 * that space's page tables, and a kernel thread must not run on tables that can be
 * freed under it.
 */

enum { CPU = 1, KERNEL_ROOT = 0x1000, ROOT_A = 0x2000, ROOT_B = 0x3000 };

cpu_local_t g_cpu_locals[MAX_CPUS];
uint32_t hal_cpu_get_id(void) { return CPU; }
tlb_cpu_state_t g_tlb_cpu_state[MAX_CPUS];

static address_space_t g_a, g_b;
static prot_domain_t g_domain_a, g_domain_b;
static phys_addr_t g_hardware_root;
static uint32_t g_root_loads;

static address_space_t *space_of_root(phys_addr_t root) {
    return root == ROOT_A ? &g_a : (root == ROOT_B ? &g_b : NULL);
}

static void load_root(phys_addr_t root) {
    address_space_t *before = space_of_root(g_hardware_root);
    address_space_t *after = space_of_root(root);
    assert(!before || (before->active_mask & (1ULL << CPU)) != 0);
    assert(!after || (after->active_mask & (1ULL << CPU)) != 0);
    g_hardware_root = root;
    g_root_loads++;
}

static mem_protect_ops_t g_protect = {.cpu_ops = {.set_root = load_root}};
mem_protect_ops_t *active_mem_protect = &g_protect;

phys_addr_t vmm_get_kernel_root(void) { return KERNEL_ROOT; }
static prot_domain_t *g_regions; /* the domain whose regions an MPU holds */
static bool g_mpu;

int prot_domain_activate(prot_domain_t *domain) {
    if (g_mpu) {
        g_regions = domain;
    } else {
        load_root(domain == &g_domain_a ? ROOT_A : ROOT_B);
    }
    return 0;
}
int prot_domain_deactivate(prot_domain_t *domain) {
    assert(g_mpu && g_regions == domain);
    assert((g_a.active_mask & (1ULL << CPU)) != 0);
    g_regions = NULL;
    return 0;
}
kstatus_t aspace_activate_on_cpu(address_space_t *aspace, uint32_t cpu) {
    aspace->active_mask |= 1ULL << cpu;
    return K_OK;
}
kstatus_t aspace_deactivate_on_cpu(address_space_t *aspace, uint32_t cpu) {
    aspace->active_mask &= ~(1ULL << cpu);
    return K_OK;
}
uint64_t aspace_get_active_mask(address_space_t *aspace) { return aspace->active_mask; }
void kernel_panic(const char *message) {
    fprintf(stderr, "%s\n", message);
    assert(0);
}

int main(void) {
    g_a = (address_space_t){.object_id = 1, .prot_domain = &g_domain_a, .root_pt = ROOT_A};
    g_b = (address_space_t){.object_id = 2, .prot_domain = &g_domain_b, .root_pt = ROOT_B};
    g_hardware_root = KERNEL_ROOT;

    mm_switch_active_aspace(CPU, NULL, &g_a);
    assert(g_hardware_root == ROOT_A && g_a.active_mask == 1ULL << CPU);

    mm_switch_active_aspace(CPU, &g_a, &g_b);
    assert(g_hardware_root == ROOT_B);
    assert(g_a.active_mask == 0 && g_b.active_mask == 1ULL << CPU);
    assert(g_cpu_locals[CPU].current_as_id == 2);

    /* To a kernel thread: g_b may be destroyed from now on. */
    mm_switch_active_aspace(CPU, &g_b, NULL);
    assert(g_hardware_root == KERNEL_ROOT && g_b.active_mask == 0);
    assert(g_cpu_locals[CPU].current_as_id == KERNEL_AS_ID);

    /* Between kernel threads there is nothing to load. */
    g_root_loads = 0;
    mm_switch_active_aspace(CPU, NULL, NULL);
    assert(g_root_loads == 0);

    /* An MPU has no tables, and a kernel thread must not leave the regions open. */
    g_mpu = true;
    g_a.root_pt = 0;
    mm_switch_active_aspace(CPU, NULL, &g_a);
    assert(g_regions == &g_domain_a);
    mm_switch_active_aspace(CPU, &g_a, NULL);
    assert(g_regions == NULL && g_a.active_mask == 0);

    /* An idle CPU stays only where tables are costly to load again, and not in a dying space */
    g_b.state = ASPACE_STATE_ACTIVE;
    assert(mm_idle_may_stay_in(&g_b));
    g_b.state = ASPACE_STATE_DYING;
    assert(!mm_idle_may_stay_in(&g_b));
    g_a.state = ASPACE_STATE_ACTIVE;
    assert(!mm_idle_may_stay_in(&g_a) && !mm_idle_may_stay_in(NULL));

    printf("aspace switch: ok\n");
    return 0;
}
