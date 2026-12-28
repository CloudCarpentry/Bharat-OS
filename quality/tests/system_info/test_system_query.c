/* SPDX-License-Identifier: MIT */
#undef NDEBUG
#include "process/system_query.h"

#include <assert.h>
#include <string.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include "boot/boot_events.h"
#include "device/pci.h"
#include "mm.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"

static bool page_is_missing;

uint64_t mm_total_pages(void) { return 1000; }
uint64_t mm_free_page_count(void) { return 400; }
uint32_t bh_smp_get_online_core_count(void) { return 2; }
void sched_read_cpu_time(uint32_t core, uint32_t *busy_ticks, uint32_t *tick_hz) {
    *busy_ticks = 10U + core;
    *tick_hz = 100;
}
/* CPU 1 takes only background work */
bool sched_cpu_runs(uint32_t cpu, uint32_t priority) {
    return cpu == 0U || priority == BH_PROCESS_PRIORITY_BACKGROUND;
}
bh_status_t bh_copy_to_user(void *to, const void *from, size_t size) {
    if (page_is_missing) return BH_ERR_FAULT;
    memcpy(to, from, size);
    return BH_OK;
}
kstatus_t bh_status_to_kstatus(bh_status_t status) { return status == BH_OK ? K_OK : K_ERR_FAULT; }

static pci_device_t second = {.vendor_id = 3, .device_id = 4, .class_id = 2};
static pci_device_t first = {.vendor_id = 1, .device_id = 2, .class_id = 12, .subclass_id = 3, .prog_if = 48,
                             .next = &second};
pci_device_t *pci_get_device_list(void) { return &first; }

bool boot_events_get(uint32_t number, bh_boot_event_record_t *out) {
    memset(out, 0, sizeof(*out));
    out->stage = BH_BOOT_STAGE_MEMORY;
    return number < 2U;
}

int main(void) {
    bh_system_info_t info;
    bh_system_device_t device;
    bh_boot_event_record_t event;

    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_SYSTEM, 1, (uintptr_t)&info) == K_OK);
    assert(info.version == BH_SYSTEM_INFO_ABI_VERSION && info.struct_size == sizeof(info));
    assert(info.cpus == 2U && info.busy_ticks == 11U && info.tick_hz == 100U);
    assert(info.total_memory == 1000U * PAGE_SIZE && info.free_memory == 400U * PAGE_SIZE);
    assert(bh_system_info_cpu_runs(&info) == BH_CPU_RUNS_BACKGROUND);
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_SYSTEM, 0, (uintptr_t)&info) == K_OK);
    assert(bh_system_info_cpu_runs(&info) == (BH_CPU_RUNS_SYSTEM | BH_CPU_RUNS_TASK | BH_CPU_RUNS_BACKGROUND));
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_SYSTEM, 2, (uintptr_t)&info) == K_ERR_NOT_FOUND);

    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_DEVICE, 0, (uintptr_t)&device) == K_OK);
    assert(device.vendor == 1U && device.class_code == 12U && device.subclass == 3U && device.interface == 48U);
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_DEVICE, 1, (uintptr_t)&device) == K_OK && device.device == 4U);
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_DEVICE, 2, (uintptr_t)&device) == K_ERR_NOT_FOUND);
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_DEVICE, UINTPTR_MAX, (uintptr_t)&device) == K_ERR_NOT_FOUND);

    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT, 1, (uintptr_t)&event) == K_OK);
    assert(event.stage == BH_BOOT_STAGE_MEMORY);
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT, 2, (uintptr_t)&event) == K_ERR_NOT_FOUND);
    if (UINTPTR_MAX > UINT32_MAX) {
        /* A number must not lose its upper half */
        assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT, (uintptr_t)UINT32_MAX + 1U, (uintptr_t)&event) ==
               K_ERR_NOT_FOUND);
    }
    assert(bh_system_query(0, 0, (uintptr_t)&event) == K_ERR_NOT_FOUND);

    page_is_missing = true;
    assert(bh_system_query(BH_BOOTSTRAP_OP_QUERY_SYSTEM, 0, (uintptr_t)&info) != K_OK);
    return 0;
}
