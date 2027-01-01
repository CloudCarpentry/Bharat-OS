/* SPDX-License-Identifier: MIT */
#ifndef BH_PM_SYSTEM_INFO_H
#define BH_PM_SYSTEM_INFO_H

#include <bharat/ipc/ipc.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/boot/boot_events.h>
#include <bharat/uapi/services/service_ids.h>
#include <bharat/uapi/system_info/system_info_v1.h>

typedef union {
    bharat_system_info_v1_QuerySystemResp_t system;
    bharat_system_info_v1_QueryProgramResp_t program;
    bharat_system_info_v1_QueryDeviceResp_t device;
    bharat_system_info_v1_QueryBootEventResp_t event;
} bh_system_info_response_t;

/* Fills the answer and returns its size, or 0 if the request is not one of this service. */
uint32_t bh_pm_system_info_answer(const bharat_ipc_msg_header_t *header,
                                  const bharat_system_info_v1_QuerySystemReq_t *request,
                                  bh_system_info_response_t *out);

/* Offers the service. Without it everything else works. */
void bh_pm_system_info_start(void);
/* A thread of its own answers, so that both endpoints can be waited for without a limit. It
 * holds this lock while it reads the table of programs, and the rest of the process manager while
 * it does anything but wait. */
void bh_pm_table_lock(void);
void bh_pm_table_unlock(void);

/* The rest of the process manager: the program in this place of the table. Under the lock. */
bool bh_pm_running_program(uint32_t place, const char **out_name, uint32_t *out_process_cap);

/* The kernel, in kernel_adapter.c. operation is BH_BOOTSTRAP_OP_QUERY_*. */
bool bh_pm_query_kernel(uint32_t operation, uint32_t number, void *out);
/* process_cap 0 is the process manager itself */
bool bh_pm_query_memory(uint32_t process_cap, uint64_t *out_used);

#endif
