/* SPDX-License-Identifier: MIT */
#include "process/system_query.h"

#include "boot/boot_events.h"
#include "device/pci.h"
#include "hal/hal_boot.h"
#include "mm.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/syscall_status.h"
#include <bharat/uapi/bootstrap/service_launch.h>

_Static_assert(sizeof(bh_boot_event_record_t) == 152, "boot event record ABI size");

static kstatus_t give(uintptr_t result, const void *value, size_t size) {
    return bh_status_to_kstatus(bh_copy_to_user((void *)result, value, size));
}

static uint32_t cpu_runs(uint32_t cpu) {
    return (sched_cpu_runs(cpu, BH_PROCESS_PRIORITY_SYSTEM) ? BH_CPU_RUNS_SYSTEM : 0U) |
           (sched_cpu_runs(cpu, BH_PROCESS_PRIORITY_TASK) ? BH_CPU_RUNS_TASK : 0U) |
           (sched_cpu_runs(cpu, BH_PROCESS_PRIORITY_BACKGROUND) ? BH_CPU_RUNS_BACKGROUND : 0U);
}

static kstatus_t query_system(uintptr_t cpu, uintptr_t result) {
    bh_system_info_t info = {.version = BH_SYSTEM_INFO_ABI_VERSION, .struct_size = sizeof(info),
                             .total_memory = mm_total_pages() * PAGE_SIZE,
                             .free_memory = mm_free_page_count() * PAGE_SIZE,
                             .cpus = bh_smp_get_online_core_count()};
    if (cpu >= info.cpus) return K_ERR_NOT_FOUND;
    sched_read_cpu_time((uint32_t)cpu, &info.busy_ticks, &info.tick_hz);
    info.reserved = cpu_runs((uint32_t)cpu);
    return give(result, &info, sizeof(info));
}

static kstatus_t query_device(uintptr_t number, uintptr_t result) {
#if BHARAT_BOOT_GUI
    /* The list was made before the first program started, and nothing changes it */
    const pci_device_t *device = pci_get_device_list();
    for (; device != NULL && number != 0U; --number) device = device->next;
    if (device != NULL) {
        const bh_system_device_t found = {.version = BH_SYSTEM_INFO_ABI_VERSION, .struct_size = sizeof(found),
                                          .vendor = device->vendor_id, .device = device->device_id,
                                          .class_code = device->class_id, .subclass = device->subclass_id,
                                          .interface = device->prog_if};
        return give(result, &found, sizeof(found));
    }
#else
    (void)number;
    (void)result;
#endif
    return K_ERR_NOT_FOUND;
}

kstatus_t bh_system_query(uint32_t opcode, uintptr_t number, uintptr_t result) {
    if (opcode == BH_BOOTSTRAP_OP_QUERY_SYSTEM) return query_system(number, result);
    if (opcode == BH_BOOTSTRAP_OP_QUERY_DEVICE) return query_device(number, result);
    bh_boot_event_record_t event;
    if (opcode != BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT || number > UINT32_MAX ||
        !boot_events_get((uint32_t)number, &event)) return K_ERR_NOT_FOUND;
    return give(result, &event, sizeof(event));
}
