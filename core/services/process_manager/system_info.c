/* SPDX-License-Identifier: MIT */
#include "system_info.h"

#include "process_manager.h"

static void copy_text(char *to, size_t size, const char *from) {
    size_t i = 0;
    for (; i + 1U < size && from[i] != '\0'; ++i) to[i] = from[i];
    to[i] = '\0';
}

static uint32_t answer_system(uint32_t number, bharat_system_info_v1_QuerySystemResp_t *out) {
    bh_system_info_t info = {0};
    if (number != 0U) return BH_SYSTEM_INFO_RESULT_INVALID_ARGUMENT;
    if (!bh_pm_query_kernel(BH_BOOTSTRAP_OP_QUERY_SYSTEM, 0U, &info)) return BH_SYSTEM_INFO_RESULT_NOT_FOUND;
    out->cpus = info.cpus;
    out->total_memory = info.total_memory;
    out->free_memory = info.free_memory;
    out->tick_hz = info.tick_hz;
    out->busy_ticks = info.busy_ticks;
    for (uint32_t cpu = 1U; cpu < out->cpus; ++cpu) {
        if (bh_pm_query_kernel(BH_BOOTSTRAP_OP_QUERY_SYSTEM, cpu, &info)) out->busy_ticks += info.busy_ticks;
    }
    return BH_SYSTEM_INFO_RESULT_OK;
}

/* Number 0 is the process manager, and then come the places of its table */
static uint32_t answer_program(uint32_t number, bharat_system_info_v1_QueryProgramResp_t *out) {
    const char *name = "process_manager";
    uint32_t process_cap = 0U;
    if (number != 0U) {
        while (number <= MAX_PROCESSES && !bh_pm_running_program(number - 1U, &name, &process_cap)) ++number;
        if (number > MAX_PROCESSES) return BH_SYSTEM_INFO_RESULT_NOT_FOUND;
    }
    out->next = number + 1U;
    copy_text(out->name, sizeof(out->name), name);
    (void)bh_pm_query_memory(process_cap, &out->memory);
    return BH_SYSTEM_INFO_RESULT_OK;
}

static uint32_t answer_device(uint32_t number, bharat_system_info_v1_QueryDeviceResp_t *out) {
    bh_system_device_t device = {0};
    if (!bh_pm_query_kernel(BH_BOOTSTRAP_OP_QUERY_DEVICE, number, &device)) return BH_SYSTEM_INFO_RESULT_NOT_FOUND;
    out->vendor = device.vendor;
    out->device = device.device;
    out->class_code = (uint32_t)device.class_code << 16 | (uint32_t)device.subclass << 8 | device.interface;
    return BH_SYSTEM_INFO_RESULT_OK;
}

static uint32_t answer_event(uint32_t number, bharat_system_info_v1_QueryBootEventResp_t *out) {
    bh_boot_event_record_t event = {0};
    if (!bh_pm_query_kernel(BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT, number, &event)) return BH_SYSTEM_INFO_RESULT_NOT_FOUND;
    out->stage = (uint32_t)event.stage;
    out->status = (uint32_t)event.status;
    copy_text(out->component, sizeof(out->component), event.component);
    copy_text(out->message, sizeof(out->message), event.message);
    return BH_SYSTEM_INFO_RESULT_OK;
}

uint32_t bh_pm_system_info_answer(const bharat_ipc_msg_header_t *header,
                                  const bharat_system_info_v1_QuerySystemReq_t *request,
                                  bh_system_info_response_t *out) {
    if (header->service_id != BHARAT_SERVICE_SYSTEM_INFO_V1 ||
        header->interface_version != BH_SYSTEM_INFO_VERSION || header->payload_size != sizeof(*request)) return 0U;
    /* The result is the first member of each answer */
    const bool valid = request->reserved == 0U;
    *out = (bh_system_info_response_t){0};
    out->system.result = BH_SYSTEM_INFO_RESULT_INVALID_ARGUMENT;
    switch (header->opcode) {
    case BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM:
        if (valid) out->system.result = answer_system(request->number, &out->system);
        return sizeof(out->system);
    case BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM:
        if (!valid) return sizeof(out->program);
        bh_pm_table_lock();
        out->program.result = answer_program(request->number, &out->program);
        bh_pm_table_unlock();
        return sizeof(out->program);
    case BH_SYSTEM_INFO_V1_OP_QUERY_DEVICE:
        if (valid) out->device.result = answer_device(request->number, &out->device);
        return sizeof(out->device);
    case BH_SYSTEM_INFO_V1_OP_QUERY_BOOT_EVENT:
        if (valid) out->event.result = answer_event(request->number, &out->event);
        return sizeof(out->event);
    default: return 0U;
    }
}
