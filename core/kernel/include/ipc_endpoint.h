#ifndef BHARAT_IPC_ENDPOINT_H
#define BHARAT_IPC_ENDPOINT_H

#include <stdint.h>

#include "capability.h"
#include "profile/profile.h"
#include "sched/sched_loan.h"
#include <bharat/uapi/ipc/contract.h>
#include <bharat/uapi/ipc/envelope.h>

#if defined(Profile_RTOS) || defined(BHARAT_PROFILE_RTOS)
#define BHARAT_IPC_MAX_ENDPOINTS 64U
#define BHARAT_IPC_DEFAULT_ENDPOINTS_PER_CORE 16U
#elif defined(FEATURE_NUMA_AWARE)
#define BHARAT_IPC_MAX_ENDPOINTS 256U
#define BHARAT_IPC_DEFAULT_ENDPOINTS_PER_CORE 64U
#elif defined(CONFIG_MEM_MODEL_MPU) || defined(CONFIG_MEM_MODEL_MMU_LITE)
#define BHARAT_IPC_MAX_ENDPOINTS 64U
#define BHARAT_IPC_DEFAULT_ENDPOINTS_PER_CORE 32U
#else
#define BHARAT_IPC_MAX_ENDPOINTS 128U
#define BHARAT_IPC_DEFAULT_ENDPOINTS_PER_CORE 64U
#endif

#ifdef BHARAT_CONFIG_IPC_ENDPOINTS_PER_CORE
#define BHARAT_IPC_ENDPOINTS_PER_CORE ((uint32_t)BHARAT_CONFIG_IPC_ENDPOINTS_PER_CORE)
#else
#define BHARAT_IPC_ENDPOINTS_PER_CORE BHARAT_IPC_DEFAULT_ENDPOINTS_PER_CORE
#endif

typedef enum {
    IPC_TRAFFIC_UNSPECIFIED = 0,
    IPC_TRAFFIC_CONTROL,
    IPC_TRAFFIC_SERVICE,
    IPC_TRAFFIC_EVENT,
    IPC_TRAFFIC_TELEMETRY,
    IPC_TRAFFIC_BULK,
    IPC_TRAFFIC_DEFERRED,
} ipc_traffic_type_t;

static inline ipc_traffic_type_t ipc_traffic_default(void) {
    return IPC_TRAFFIC_UNSPECIFIED;
}

const char *ipc_traffic_type_name(ipc_traffic_type_t type);

typedef struct {
    uint32_t msg_len;
    uint8_t payload[BHARAT_IPC_ENDPOINT_PAYLOAD_MAX];

    // Capability transfer fields (0 means none attached)
    uint32_t cap_transfer_id;
    uint64_t cap_transfer_rights;
} ipc_message_t;

/*
 * Preserve existing numeric state values 0..3 for full compatibility.
 * Transitional/internal lifecycle states are appended at 4..6.
 */
typedef enum {
    IPC_ENDPOINT_STATE_FREE = 0,
    IPC_ENDPOINT_STATE_READY = 1,
    IPC_ENDPOINT_STATE_CLOSED = 2,
    IPC_ENDPOINT_STATE_REVOKED = 3,
    IPC_ENDPOINT_STATE_ALLOCATING = 4,
    IPC_ENDPOINT_STATE_CLOSING = 5,
    IPC_ENDPOINT_STATE_RECLAIMED = 6,
} ipc_endpoint_state_t;

typedef enum {
    IPC_OK = 0,
    IPC_ERR_INVALID = -1,
    IPC_ERR_NO_SPACE = -2,
    IPC_ERR_WOULD_BLOCK = -3,
    IPC_ERR_PERM = -4,
    IPC_ERR_CAP_TRANSFER_NOT_ALLOWED = -5,
    IPC_ERR_CAP_INSTALL_FAILED = -6,
    IPC_ERR_CLOSED = -7,
    IPC_ERR_TIMEOUT = -8,
    IPC_ERR_CANCELLED = -9,
    IPC_ERR_REVOKED = -10,
    IPC_ERR_QUOTA = -11, /* the program has as many endpoints as it may have */
    IPC_ERR_NOTIFIED = -12, /* there is no message, but something to look at */
} ipc_status_t;

typedef struct {
    uint64_t sender_pid;
    uint64_t sender_process_object_id;
    uint32_t sender_cspace_id;
    uint32_t sender_owner_core;
    uint64_t delivery_generation;
    cap_type_t cap_type;
    uint64_t cap_rights;
    uint8_t has_provenance;
    uint64_t boot_session_id;
    uint64_t service_incarnation_id; /* the sender's object id if it was launched as a service, or 0 */
    uint32_t reply_cap_to_send;
    uint64_t reply_cap_send_rights;
} ipc_provenance_t;

int ipc_endpoint_create(capability_table_t* table, uint32_t* out_send_cap, uint32_t* out_recv_cap);
/* Only the program of this table ever receives from it: the right to receive cannot be passed
 * on, and ends with the program. So who has the other capability knows who gets the message. */
int ipc_endpoint_create_bound(capability_table_t *table, uint32_t *out_send_cap, uint32_t *out_recv_cap);
int ipc_endpoint_send(capability_table_t* table, uint32_t send_cap, const void* payload, uint32_t payload_len, uint64_t timeout_ticks, uint32_t cap_to_send, uint64_t cap_send_rights);
int ipc_endpoint_send_ex(capability_table_t* table, uint32_t send_cap, const void* payload, uint32_t payload_len, uint64_t timeout_ticks, uint32_t cap_to_send, uint64_t cap_send_rights, const ipc_provenance_t* provenance);
int ipc_endpoint_receive(capability_table_t* table, uint32_t recv_cap, void* out_payload, uint32_t out_payload_capacity, uint32_t* out_received_len, uint64_t timeout_ticks, uint32_t* out_received_cap);
int ipc_endpoint_receive_envelope(capability_table_t* table, uint32_t recv_cap, void* out_payload, uint32_t out_payload_capacity, uint32_t* out_received_len, uint64_t timeout_ticks, bh_ipc_receive_envelope_v1_t* out_envelope);

/* Explicit endpoint capability reference and lifecycle operations */
int ipc_endpoint_acquire_send_cap(uint64_t endpoint_obj_ref);
int ipc_endpoint_acquire_recv_cap(uint64_t endpoint_obj_ref);
int ipc_endpoint_release_send_cap(uint64_t endpoint_obj_ref);
int ipc_endpoint_release_recv_cap(uint64_t endpoint_obj_ref);
/* Makes one receive return IPC_ERR_NOTIFIED: the one that waits, or else the next one. Several
 * calls before that count as one. Does nothing if the endpoint is gone. On whichever CPU. */
void ipc_endpoint_notify(uint64_t endpoint_obj_ref);
/* K_OK while a receive capability to it exists, on whichever CPU. */
kstatus_t ipc_endpoint_probe(uint64_t endpoint_obj_ref);
int ipc_endpoint_owner_close(capability_table_t *table, uint32_t cap_id);
int ipc_endpoint_cancel_waiter(uint64_t endpoint_obj_ref, bh_thread_t *thread, int cancel_reason);
void ipc_endpoint_cancel_all_for_thread(bh_thread_t *thread, int cancel_reason);
/* If an endpoint keeps its place for a message for this thread, the next sender gets it. Only with
 * BHARAT_IPC_URGENT_REQUESTS. */
void ipc_endpoint_give_place_on(bh_thread_t *thread);
/* With BHARAT_IPC_CALLER_PAYS: between these two, the running thread sends a request and waits for the
 * answer. Meanwhile it lends its time and its priority to the thread that has the request (sched_loan_t),
 * if its program has a budget and it waits at the endpoint that reply_cap gives a right to send to. The
 * second one also serves a thread that has ended. */
void ipc_endpoint_call_begin(capability_table_t *table, uint32_t reply_cap, uint32_t recv_cap);
void ipc_endpoint_call_end(bh_thread_t *thread);
/* Does the caller still wait for the thread with this loan? On whichever CPU, without a lock */
bool ipc_endpoint_loan_counts(sched_link_t loan);
/* Who lends its time and priority to this thread, and in which order they pay: first who waits for the
 * request that it has, behind up to four services, and then the most urgent one that waits for its turn.
 * On the CPU of the thread, without a lock. Returns how many. */
uint32_t ipc_endpoint_lenders(const bh_thread_t *thread, sched_lender_t out[SCHED_LENDERS_MAX]);
uint32_t ipc_endpoint_active_count_for_core(uint32_t core_id);

#endif // BHARAT_IPC_ENDPOINT_H
