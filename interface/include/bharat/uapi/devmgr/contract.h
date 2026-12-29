#ifndef BHARAT_UAPI_DEVMGR_CONTRACT_H
#define BHARAT_UAPI_DEVMGR_CONTRACT_H

#include <stddef.h>
#include <stdint.h>
#include <bharat/uapi/services/service_ids.h>
#include <bharat/uapi/ipc/contract.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file contract.h
 * @brief IPC contract for the Device Manager (devmgr) service.
 *
 * Experimental interface revision history:
 * - Rev 1: Initial hotplug/bind/remove scaffold.
 * - Rev 2: Sized all request/response wire structs to fit within the canonical
 *          72-byte non-RTOS BHARAT_IPC_CONTRACT_PAYLOAD_MAX ceiling with
 *          compile-time size assertions; added generation-tagged device
 *          handles, origin/capability/fault metadata, query/reset/unbind/
 *          suspend/resume/fault/recover opcodes, and authenticated envelope
 *          authorization semantics.
 */

#define DEVMGR_SERVICE_ID           BHARAT_SERVICE_DEVMGR
#define DEVMGR_SERVICE_NAME         "bharat.devmgr"
#define DEVMGR_INTERFACE_VERSION_V1 1U
#define DEVMGR_CONTRACT_REVISION    2U

#define DEVMGR_NAME_MAX             24U
#define DEVMGR_COMPAT_MAX           24U
#define DEVMGR_DRIVER_NAME_MAX      24U

/* Opcodes */
enum {
    DEVMGR_OP_HOTPLUG_DEVICE    = 1,
    DEVMGR_OP_BIND_DRIVER       = 2,
    DEVMGR_OP_REMOVE_DEVICE     = 3,
    DEVMGR_OP_RESET_DEVICE      = 4,
    DEVMGR_OP_QUERY_DEVICE      = 5,
    DEVMGR_OP_UNBIND_DRIVER     = 6,
    DEVMGR_OP_SUSPEND_DEVICE    = 7,
    DEVMGR_OP_RESUME_DEVICE     = 8,
    DEVMGR_OP_REPORT_FAULT      = 9,
    DEVMGR_OP_RECOVER_DEVICE    = 10,
};

/* Device lifecycle states */
typedef enum {
    DEVMGR_STATE_DISCOVERED = 0U,
    DEVMGR_STATE_AVAILABLE  = 1U,
    DEVMGR_STATE_BINDING    = 2U,
    DEVMGR_STATE_BOUND      = 3U,
    DEVMGR_STATE_SUSPENDING = 4U,
    DEVMGR_STATE_SUSPENDED  = 5U,
    DEVMGR_STATE_RESUMING   = 6U,
    DEVMGR_STATE_FAILED     = 7U,
    DEVMGR_STATE_REMOVING   = 8U,
    DEVMGR_STATE_REMOVED    = 9U,
} devmgr_device_state_t;

/* Driver binding state */
typedef enum {
    DEVMGR_BINDING_UNBOUND     = 0U,
    DEVMGR_BINDING_IN_PROGRESS = 1U,
    DEVMGR_BINDING_BOUND       = 2U,
    DEVMGR_BINDING_FAILED      = 3U,
} devmgr_binding_state_t;

/* Device origin (physical hardware vs simulated/emulated descriptor) */
typedef enum {
    DEVMGR_ORIGIN_UNKNOWN   = 0U,
    DEVMGR_ORIGIN_PHYSICAL  = 1U,
    DEVMGR_ORIGIN_SIMULATED = 2U,
} devmgr_device_origin_t;

/* Operation flags for devmgr_req_device_op_t */
#define DEVMGR_OP_FLAG_RESET_HW     (1U << 0)

/* Fixed-width wire structs (no pointers, no architecture-dependent types) */

typedef struct {
    uint32_t bus;
    uint32_t device_id;
    uint32_t vendor_id;
    uint32_t class_id;
    uint32_t origin;      /* devmgr_device_origin_t */
    uint32_t flags;       /* device capability / attribute flags */
    char name[DEVMGR_NAME_MAX];
    char compatible[DEVMGR_COMPAT_MAX];
} devmgr_req_hotplug_t;

typedef struct {
    int32_t status;
    uint32_t device_registry_id;
    uint32_t generation;
    uint32_t state;
} devmgr_resp_hotplug_t;

typedef struct {
    uint32_t device_registry_id;
    uint32_t expected_generation; /* 0 = ignore generation check; nonzero = strict match */
    char driver_name[DEVMGR_DRIVER_NAME_MAX];
} devmgr_req_bind_t;

typedef struct {
    uint32_t device_registry_id;
    uint32_t expected_generation;
} devmgr_req_remove_t;

typedef struct {
    uint32_t device_registry_id;
    uint32_t expected_generation;
    uint32_t op_flags;
    int32_t fault_code;
} devmgr_req_device_op_t;

typedef struct {
    int32_t status;
    uint32_t device_registry_id;
    uint32_t generation;
    uint32_t state;
} devmgr_resp_status_t;

typedef struct {
    int32_t status;
    uint32_t device_registry_id;
    uint32_t generation;
    uint32_t state;
    uint32_t bus;
    uint32_t device_id;
    uint32_t vendor_id;
    uint32_t class_id;
    uint32_t origin;
    uint32_t flags;
    int32_t last_fault_code;
    uint32_t fault_count;
    char bound_driver[DEVMGR_DRIVER_NAME_MAX];
} devmgr_resp_query_t;

#ifdef __cplusplus
static_assert(sizeof(devmgr_req_hotplug_t) == 72U, "devmgr_req_hotplug_t wire size");
static_assert(sizeof(devmgr_resp_hotplug_t) == 16U, "devmgr_resp_hotplug_t wire size");
static_assert(sizeof(devmgr_req_bind_t) == 32U, "devmgr_req_bind_t wire size");
static_assert(sizeof(devmgr_req_remove_t) == 8U, "devmgr_req_remove_t wire size");
static_assert(sizeof(devmgr_req_device_op_t) == 16U, "devmgr_req_device_op_t wire size");
static_assert(sizeof(devmgr_resp_status_t) == 16U, "devmgr_resp_status_t wire size");
static_assert(sizeof(devmgr_resp_query_t) == 72U, "devmgr_resp_query_t wire size");
#else
_Static_assert(sizeof(devmgr_req_hotplug_t) == 72U, "devmgr_req_hotplug_t wire size");
_Static_assert(sizeof(devmgr_resp_hotplug_t) == 16U, "devmgr_resp_hotplug_t wire size");
_Static_assert(sizeof(devmgr_req_bind_t) == 32U, "devmgr_req_bind_t wire size");
_Static_assert(sizeof(devmgr_req_remove_t) == 8U, "devmgr_req_remove_t wire size");
_Static_assert(sizeof(devmgr_req_device_op_t) == 16U, "devmgr_req_device_op_t wire size");
_Static_assert(sizeof(devmgr_resp_status_t) == 16U, "devmgr_resp_status_t wire size");
_Static_assert(sizeof(devmgr_resp_query_t) == 72U, "devmgr_resp_query_t wire size");
#endif

#ifdef __cplusplus
}
#endif

#endif // BHARAT_UAPI_DEVMGR_CONTRACT_H
