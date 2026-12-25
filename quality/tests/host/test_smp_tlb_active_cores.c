/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <arch/arch_caps.h>
#include <bharat/cpu_local.h>
#include <hal/hal.h>
#include <hal/hal_tlb.h>
#include <kernel/status.h>
#include <mm/aspace.h>
#include <mm/mm_remote.h>
#include <mm/tlb.h>
#include <mm/tlb_internal.h>

#include "tlb_pending.h"

/*
 * A shootdown must reach every online core that runs the address space and must
 * never touch an offline one, even when a stale active-mask bit still names it.
 */

/* Mirrors the host-test definition private to tlb_shootdown.c. */
typedef struct {
    uint64_t aspace_id;
    uint64_t va_start;
    uint64_t length;
    uint32_t type;
    uint32_t generation;
} bharat_monitor_v1_TlbInvalidateReq_t;

typedef struct bharat_transport bharat_transport_t;

kstatus_t vmm_send_tlb_invalidate_ex(vm_aspace_t *aspace, uint64_t va, uint64_t len,
                                     uint32_t type, tlb_failure_policy_t failure_policy);

enum { ONLINE_CORES = 2, OFFLINE_CORE = 2, FAKE_STEP_NS = 1000000 };

uint32_t g_active_core_count = ONLINE_CORES;
cpu_local_t g_cpu_locals[MAX_CPUS];
mm_mailbox_slot_t g_mm_mailboxes[64];
tlb_cpu_state_t g_tlb_cpu_state[MAX_CPUS];
hal_tlb_ops_t *active_hal_tlb;

static uint64_t g_fake_ns;
static uint64_t g_sent_mask;
static uint32_t g_send_count;
static uint32_t g_ipi_count;

bool hal_timer_monotonic_ns(uint64_t *out_ns) {
    *out_ns = g_fake_ns;
    return true;
}
void arch_cpu_relax(void) { g_fake_ns += FAKE_STEP_NS; }
arch_caps_t arch_get_caps(void) {
    return (arch_caps_t){ARCH_CAP_BIT(ARCH_CAP_SMP)};
}

bool aspace_is_valid_for_tlb(address_space_t *aspace) { return aspace != NULL; }
uint64_t aspace_get_active_mask(address_space_t *aspace) { return aspace->active_mask; }
uint64_t aspace_next_tlb_generation(address_space_t *aspace) { return ++aspace->tlb_gen; }
void aspace_mark_poisoned(address_space_t *aspace) { aspace->flags |= ASPACE_STATE_POISONED; }

void console_log(int level, const char *fmt, ...) { (void)level; (void)fmt; }
void console_write_raw(const char *s, size_t len) { (void)s; (void)len; }
void hal_ipi_send(uint32_t target_core, uint32_t vector) {
    (void)target_core;
    (void)vector;
    g_ipi_count++;
}

const hal_tlb_caps_t *hal_tlb_caps(void) { return NULL; } /* messages only */
void hal_tlb_invalidate_local_page(virt_addr_t va) { (void)va; }
void hal_tlb_invalidate_local_range(virt_addr_t start, size_t len) { (void)start; (void)len; }
void hal_tlb_invalidate_local_aspace(uint64_t aspace_id) { (void)aspace_id; }
int tlb_invalidate_local(vm_aspace_t *aspace, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    (void)aspace; (void)va; (void)len; (void)kind;
    return 0;
}
int urpc_bootstrap_recv(uint32_t core, uint64_t *msg) { (void)core; (void)msg; return -1; }
void cap_handle_delegate_req(uint64_t payload, uint32_t source) { (void)payload; (void)source; }
void cap_handle_delegate_ack(uint64_t payload) { (void)payload; }
void cap_handle_revoke_req(uint64_t payload, uint32_t source) { (void)payload; (void)source; }
void cap_handle_revoke_ack(uint64_t payload) { (void)payload; }

/* Every core is reachable, so only the shootdown code can filter the targets. */
bharat_transport_t *transport_for_core(int core) {
    static uint8_t channels[MAX_CPUS];
    return (bharat_transport_t *)&channels[core];
}

int bharat_monitor_v1_send_tlb_invalidate(bharat_transport_t *transport, int dst,
                                          const bharat_monitor_v1_TlbInvalidateReq_t *req,
                                          uint64_t reqid, void *ctx) {
    (void)transport;
    (void)ctx;
    assert(dst >= 0 && dst < (int)MAX_CPUS);
    assert(g_cpu_locals[dst].is_online);
    assert(req->aspace_id == 1U && req->va_start == 0x1000U && req->length == 0x1000U);
    g_sent_mask |= 1ULL << dst;
    g_send_count++;
    tlb_pending_ack((uint32_t)reqid, (uint32_t)dst);
    return K_OK;
}

static void test_offline_core_is_not_targeted(void) {
    address_space_t aspace = {0};
    aspace.object_id = 1;
    aspace.active_mask = (1ULL << 0) | (1ULL << 1) | (1ULL << OFFLINE_CORE);

    g_cpu_locals[0].is_online = true;
    g_cpu_locals[1].is_online = true;
    g_cpu_locals[1].current_as = &aspace;
    g_cpu_locals[1].current_as_id = 1;

    /* Dereferencing the offline core's state would fault. */
    g_cpu_locals[OFFLINE_CORE].is_online = false;
    g_cpu_locals[OFFLINE_CORE].current_as = (address_space_t *)(uintptr_t)0xDEADBEEF;
    g_cpu_locals[OFFLINE_CORE].current_as_id = 1;

    assert(vmm_send_tlb_invalidate_ex(&aspace, 0x1000, 0x1000, 0,
                                      TLB_FAIL_RETURN_ERROR) == K_OK);
    assert(g_sent_mask == (1ULL << 1));
    assert(g_send_count == 1U);
    assert(g_ipi_count == 0U);
    assert(aspace.tlb_gen == 1U);
}

static void test_only_offline_core_needs_no_shootdown(void) {
    address_space_t aspace = {0};
    aspace.object_id = 1;
    aspace.active_mask = (1ULL << 0) | (1ULL << OFFLINE_CORE);

    g_send_count = 0U;
    assert(vmm_send_tlb_invalidate_ex(&aspace, 0x1000, 0x1000, 0,
                                      TLB_FAIL_RETURN_ERROR) == K_OK);
    assert(g_send_count == 0U);
}

int main(void) {
    tlb_pending_init();
    test_offline_core_is_not_targeted();
    test_only_offline_core_needs_no_shootdown();
    printf("All host TLB SMP tests passed!\n");
    return 0;
}
