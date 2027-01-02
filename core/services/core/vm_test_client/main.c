#include <bharat/runtime/runtime.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/bootstrap/vm_test_client.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#include <bharat/uapi/syscall_args.h>
#include <bharat/vm/client.h>
#include <libc_check.h>
#include <service_identity_check.h>
#if defined(BH_VM_TEST_CLIENT_ASKS)
#include <bharat/namesvc/client.h>
#include <ipc_user.h>
#endif
#include <thread_check.h>
#if defined(BHARAT_RESPONSE_BENCHMARK)
#include "response_bench.h"
#endif

/* Inside the user range of every build with address translation */
#define FIRST_ADDRESS 0x60000000ULL
#define LENGTH 0x4000ULL
#define STEP 0x10000ULL
#define REGIONS 3U
/* More mappings than fit in the first page of a capability table, in this program and in
 * vm_manager, and more than the 64 that there was room for once */
#define MANY 100U
#define RW (BH_VM_PROT_READ | BH_VM_PROT_WRITE)

#if defined(BHARAT_SMP_BENCHMARK)
int32_t run_benchmark(uint32_t mode);
#endif

static volatile uint32_t *words_at(uint64_t address) {
    return (volatile uint32_t *)(uintptr_t)address;
}

/* Holds MANY mappings of one page each at the same time, and gives back every other one. */
static int32_t run_many(void) {
    static bh_vm_region_handle_t regions[MANY];
    static uint32_t memory[MANY];
    const uint64_t page = 0x1000ULL;
    bh_vm_client_t client;
    bh_vm_space_handle_t space = 0;

    if (bh_vm_client_open(&client) != 0) return 21;
    if (bh_vm_space_attach_own(&client, &space) != 0) return 22;
    for (uint32_t i = 0; i < MANY; ++i) {
        const uint64_t address = FIRST_ADDRESS + i * page;
        if (bh_memory_create(page, &memory[i]) != 0) return 23;
        if (bh_vm_region_map(&client, space, address, page, RW, memory[i], &regions[i]) != 0)
            return 24;
        *words_at(address) = 0xB0000000U + i;
    }
    for (uint32_t i = 0; i < MANY; ++i) {
        if (*words_at(FIRST_ADDRESS + i * page) != 0xB0000000U + i) return 25;
    }
    for (uint32_t i = 0; i < MANY; i += 2U) {
        if (bh_vm_region_unmap(&client, space, regions[i]) != 0) return 26;
        if (bh_memory_close(memory[i]) != 0) return 27;
    }
    for (uint32_t i = 1U; i < MANY; i += 2U) {
        if (*words_at(FIRST_ADDRESS + i * page) != 0xB0000000U + i) return 28;
    }
    return bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) == 0 ? 0 : 29;
}

#if defined(BH_VM_TEST_CLIENT_ASKS)
/* Asks the name service without a pause */
static int32_t run_asking(void) {
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return 41;
    for (;;) {
        bharat_service_id_t id = 0;
        bharat_ipc_endpoint_t endpoint = 0;
        uint32_t version = 0;
        if (namesvc_lookup("no.such.service", &id, &endpoint, &version) == NAMESVC_STATUS_OK)
            (void)ipc_endpoint_close((uint32_t)endpoint);
    }
}
#endif

/* Returns 0, or the step that failed. */
static int32_t run(uint32_t mode) {
#if defined(BHARAT_RESPONSE_BENCHMARK)
    if (mode == BH_VM_TEST_CLIENT_RESPONSE) {
        const bharat_bootstrap_info_t *own = &bharat_runtime_get_startup()->bootstrap;
        const bh_share_child_t child = {.process_cap = (uint32_t)own->self_process_cap,
            .receive_cap = (uint32_t)own->service_receive_endpoint,
            .event_cap = (uint32_t)own->system_control_endpoint};
        return response_run_child(&child, own->home_core_id);
    }
#endif
#if defined(BHARAT_SMP_BENCHMARK)
    if (mode >= BH_VM_TEST_CLIENT_BENCHMARK && mode != BH_VM_TEST_CLIENT_MANY &&
        mode != BH_VM_TEST_CLIENT_SHARE && mode != BH_VM_TEST_CLIENT_GREEDY &&
        mode != BH_VM_TEST_CLIENT_PRIVATE && mode != BH_VM_TEST_CLIENT_THREADS &&
        mode != BH_VM_TEST_CLIENT_LIBC && mode != BH_VM_TEST_CLIENT_IDENTITY)
        return run_benchmark(mode);
#endif
#if defined(BH_VM_TEST_CLIENT_ASKS)
    if (mode == BH_VM_TEST_CLIENT_LOAD_ASK) return run_asking();
#endif
    if (mode == BH_VM_TEST_CLIENT_MANY) return run_many();
    if (mode == BH_VM_TEST_CLIENT_SHARE || mode == BH_VM_TEST_CLIENT_GREEDY ||
        mode == BH_VM_TEST_CLIENT_PRIVATE || mode == BH_VM_TEST_CLIENT_THREADS ||
        mode == BH_VM_TEST_CLIENT_LIBC || mode == BH_VM_TEST_CLIENT_IDENTITY) {
        const bharat_bootstrap_info_t *boot = &bharat_runtime_get_startup()->bootstrap;
        const bh_share_child_t self = {.process_cap = (uint32_t)boot->self_process_cap,
            .receive_cap = (uint32_t)boot->service_receive_endpoint,
            .event_cap = (uint32_t)boot->system_control_endpoint};
        if (mode == BH_VM_TEST_CLIENT_SHARE) return bh_share_run_child(&self);
        if (mode == BH_VM_TEST_CLIENT_IDENTITY) return bh_identity_run_child(&self, boot->boot_session_id);
        if (mode == BH_VM_TEST_CLIENT_THREADS)
            return bh_thread_run_child(&self, boot->online_core_mask, boot->home_core_id);
        if (mode == BH_VM_TEST_CLIENT_LIBC)
            return bh_libc_run_child(&self, boot->online_core_mask, boot->home_core_id);
        const bh_limit_starts_t starts = {.bootstrap_cap = (uint32_t)boot->bootstrap_cap,
            .mode = BH_VM_TEST_CLIENT_SHARE, .module = BH_VM_TEST_CLIENT_MODULE};
        return mode == BH_VM_TEST_CLIENT_GREEDY ? bh_limit_run_child(&self, &starts)
                                                : bh_private_run_child(&self);
    }
    bh_vm_client_t client;
    bh_vm_space_handle_t space = 0;
    bh_vm_region_handle_t region = 0;
    uint32_t memory = 0;

    if (bh_vm_client_open(&client) != 0) return 1;
    if (bh_vm_space_attach_own(&client, &space) != 0) return 2;
    for (uint32_t i = 0; i < REGIONS; ++i) {
        const uint64_t address = FIRST_ADDRESS + i * STEP;
        if (bh_memory_create(LENGTH, &memory) != 0) return 3;
        if (bh_vm_region_map(&client, space, address, LENGTH, RW, memory, &region) != 0) return 4;
        /* A new program must not see what an ended one left in the memory */
        if (*words_at(address) != 0U || *words_at(address + LENGTH - 4U) != 0U) return 5;
        *words_at(address) = 0xA5A5A5A5U;
        *words_at(address + LENGTH - 4U) = 0xA5A5A5A5U;
    }
    if (mode == BH_VM_TEST_CLIENT_CRASH &&
        bh_vm_region_protect(&client, space, region, BH_VM_PROT_READ) != 0) return 6;
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return 7;

    const uint64_t last = FIRST_ADDRESS + (REGIONS - 1U) * STEP;
    switch (mode) {
    case BH_VM_TEST_CLIENT_EXIT:
        return 0;
    case BH_VM_TEST_CLIENT_CRASH:
        *words_at(last) = 1U;
        return 8; /* only reached if the write was allowed */
    case BH_VM_TEST_CLIENT_BUSY:
        for (;;) {
            if (bh_vm_region_protect(&client, space, region, BH_VM_PROT_READ) != 0) return 9;
            if (bh_vm_region_unmap(&client, space, region) != 0) return 10;
            if (bh_vm_region_map(&client, space, last, LENGTH, RW, memory, &region) != 0)
                return 11;
        }
    default:
        for (;;) bharat_syscall(BH_SYS_SCHED_SLEEP, 1000, 0, 0, 0, 0, 0);
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    const int32_t step = startup ? run((uint32_t)startup->bootstrap.flags) : 12;
    if (step != 0) (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, step);
    return step;
}
