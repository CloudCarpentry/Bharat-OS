#ifndef DEVMGR_CORE_H
#define DEVMGR_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <bharat/uapi/service_status.h>
#include <bharat/uapi/devmgr/contract.h>
#include <bharat/service/service_runtime.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DEVMGR_MAX_DEVICES          64U
#define DEVMGR_MAX_UNRELEASED_CAPS  32U

/* Read-only snapshot of an authoritative device inventory entry */
typedef struct {
    uint32_t registry_id;
    uint32_t generation;
    uint32_t bus;
    uint32_t device_id;
    uint32_t vendor_id;
    uint32_t class_id;
    uint32_t origin;
    uint32_t flags;
    uint32_t state;
    uint32_t binding_state;
    uint64_t owner_process_id;
    uint64_t bound_owner_process_id;
    int32_t last_fault_code;
    uint32_t fault_count;
    char name[DEVMGR_NAME_MAX];
    char compatible[DEVMGR_COMPAT_MAX];
    char bound_driver[DEVMGR_DRIVER_NAME_MAX];
} devmgr_device_view_t;

/* Result of closing a transferred capability */
typedef enum {
    DEVMGR_CAP_RELEASE_DONE = 0,
    DEVMGR_CAP_RELEASE_RETRY = 1,
    DEVMGR_CAP_RELEASE_FAILED = 2,
} devmgr_cap_release_t;

/*
 * Driver backend callbacks.
 * Production builds start with all callbacks NULL (fail closed with
 * BHARAT_IPC_STATUS_ERR_UNSUPPORTED). Device Manager never simulates driver
 * binding, reset, or power transitions without backend confirmation.
 */
typedef struct {
    void *ctx;
    bharat_status_t (*bind)(void *ctx, const devmgr_device_view_t *dev, const char *driver_name);
    bharat_status_t (*unbind)(void *ctx, const devmgr_device_view_t *dev, const char *driver_name);
    bharat_status_t (*reset)(void *ctx, const devmgr_device_view_t *dev);
    bharat_status_t (*suspend)(void *ctx, const devmgr_device_view_t *dev);
    bharat_status_t (*resume)(void *ctx, const devmgr_device_view_t *dev);
} devmgr_driver_backend_ops_t;

/*
 * Authority and capability lifecycle hooks.
 * Defaults validate the kernel-delivered bh_ipc_receive_envelope_v1_t via
 * bharat_cap_validate() and fail closed when no authority resolver confirms
 * the capability.
 */
typedef struct {
    void *ctx;
    bharat_status_t (*authorize)(void *ctx,
                                 const bh_ipc_receive_envelope_v1_t *env,
                                 uint32_t opcode,
                                 uint32_t target_registry_id,
                                 uint64_t required_rights,
                                 uint64_t *out_principal_id);
    void (*revoke_device)(void *ctx, uint32_t registry_id, uint32_t generation);
    devmgr_cap_release_t (*release_cap)(void *ctx, uint32_t cap_handle);
} devmgr_authority_ops_t;

void devmgr_registry_init(void);
void devmgr_set_driver_backend_ops(const devmgr_driver_backend_ops_t *ops);
void devmgr_set_authority_ops(const devmgr_authority_ops_t *ops);

uint32_t devmgr_get_active_device_count(void);
uint32_t devmgr_get_unreleased_caps_count(void);
void devmgr_sweep_unreleased_caps(void);

bool devmgr_lookup_device_view(uint32_t registry_id, devmgr_device_view_t *out_view);

bharat_status_t devmgr_handle_message(bh_service_ctx_t *ctx, const bh_msg_t *msg);
bharat_status_t devmgr_poll_once(bharat_ipc_endpoint_t endpoint);

#ifdef __cplusplus
}
#endif

#endif // DEVMGR_CORE_H