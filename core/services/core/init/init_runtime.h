#ifndef BHARAT_INIT_RUNTIME_H
#define BHARAT_INIT_RUNTIME_H

#include "init_profile.h"
#include "init_status.h"
#include "init_contract.h"

#define MAX_INIT_SERVICES INIT_SERVICE_ID_MAX

#define INIT_RUNTIME_HANDOFF_COMPLETE 0
#define INIT_RUNTIME_QUIESCENT 1
#define INIT_RUNTIME_RETAINED 2

int init_service_apply_event(init_service_runtime_t *sr, const bh_bootstrap_service_event_t *event);

int init_runtime_run(init_boot_context_t *ctx);

/* Whether vm_manager reported READY in init_runtime_run(). */
bool init_runtime_vm_manager_ready(void);

/* The SEND capability to namesvc that init got when it launched it, or 0. */
uint32_t init_runtime_namesvc_cap(void);

#endif // BHARAT_INIT_RUNTIME_H
