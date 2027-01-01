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

/* After the boot: starts the programs that the desktop asks for, and notices when they end.
 * Returns after how many milliseconds to call it again. */
uint32_t init_runtime_serve_desktop(void);

/* Whether vm_manager reported READY in init_runtime_run(). */
bool init_runtime_vm_manager_ready(void);

/* The SEND capability to namesvc that init got when it launched it, or 0. */
uint32_t init_runtime_namesvc_cap(void);
/* The same for the process manager */
uint32_t init_runtime_process_manager_cap(void);

#endif // BHARAT_INIT_RUNTIME_H
