#ifndef BHARAT_UAPI_SYSCALL_ARGS_H
#define BHARAT_UAPI_SYSCALL_ARGS_H

#include <bharat/uapi/abi_types.h>
#include <stdint.h>

/*
 * Strict syscall argument carriers for complex syscalls.
 * Userspace passes a pointer to one of these structs in arg0.
 */

typedef struct bharat_sys_vmm_map_page_args {
  uint64_t vaddr;
  uint32_t cap_id;
  uint32_t flags;
} bharat_sys_vmm_map_page_args_t;

typedef struct bharat_sys_vmm_unmap_page_args {
  uint64_t vaddr;
  uint32_t cap_id;
} bharat_sys_vmm_unmap_page_args_t;

typedef struct bharat_sys_cap_invoke_args {
  uint64_t cap_id;
  uint64_t opcode;
  uint64_t arg0;
  uint64_t arg1;
} bharat_sys_cap_invoke_args_t;

typedef struct bharat_sys_endpoint_create_args {
  uint64_t out_send_cap_ptr;
  uint64_t out_recv_cap_ptr;
} bharat_sys_endpoint_create_args_t;

typedef struct bharat_sys_endpoint_send_args {
  uint32_t send_cap;
  uint32_t payload_len;
  uint64_t payload_ptr;
  uint64_t timeout_ticks;
  uint32_t cap_to_send;
  uint32_t cap_send_rights;
  union {
    uint64_t reserved0;
    struct {
      uint32_t reply_cap_to_send;
      uint32_t reply_cap_send_rights;
    };
  };
} bharat_sys_endpoint_send_args_t;

/* Endpoint lifecycle operations invoked via SYSCALL_CAPABILITY_INVOKE on
 * CAP_TYPE_ENDPOINT */
#define BH_ENDPOINT_OP_CLOSE 1U
#define BH_ENDPOINT_OP_CANCEL_WAITER 2U
/* Succeeds while somebody can still receive from the endpoint. On a process capability:
 * while the process exists. */
#define BH_ENDPOINT_OP_PROBE 3U
/* On a process capability: succeeds if it names the process with the identity that the
 * receive envelope reports as sender_process_object_id. arg0 and arg1 are the low and the
 * high 32 bits of it. Tells a service that a capability in a message is to the sender. */
#define BH_PROCESS_OP_IS 21U
/* Gives up an endpoint or memory capability, or one to another process, together with
 * all that was derived from it. After BH_ERR_TIMEOUT a CPU has not confirmed this: the
 * capability cannot be used any more, but still takes its slot. Close it again. */
#define BH_CAP_OP_CLOSE BH_ENDPOINT_OP_CLOSE

#define BH_IPC_RECEIVE_SELECTOR_LEGACY 0U
#define BH_IPC_RECEIVE_SELECTOR_V1 1U

typedef struct bharat_sys_endpoint_receive_args {
  uint32_t recv_cap;
  uint32_t out_payload_capacity;
  uint64_t out_payload_ptr;
  uint64_t out_len_ptr;
  uint64_t timeout_ticks;
  uint64_t out_received_cap_ptr;
} bharat_sys_endpoint_receive_args_t;

typedef struct bharat_sys_endpoint_receive_v1_args {
  uint32_t version;
  uint32_t struct_size;
  uint32_t flags;
  uint32_t recv_cap;
  uint32_t out_payload_capacity;
  uint32_t out_envelope_capacity;
  uint64_t out_payload_ptr;
  uint64_t out_len_ptr;
  uint64_t timeout_ticks;
  uint64_t out_envelope_ptr;
  uint64_t reserved0;
} bharat_sys_endpoint_receive_v1_args_t;

typedef struct bharat_sys_cap_delegate_args {
  uint32_t src_cap;
  uint64_t requested_rights;
  uint64_t out_cap_ptr;
} bharat_sys_cap_delegate_args_t;

typedef struct bharat_sys_thread_create_args {
  uint32_t process_cap;
  uint64_t entry_point;
  uint64_t out_tid_ptr;
} bharat_sys_thread_create_args_t;

typedef struct bharat_sys_sched_attr_args {
  uint32_t thread_cap;
  uint32_t value;
} bharat_sys_sched_attr_args_t;

typedef struct bharat_sys_mem_alloc_args {
  uint32_t resource_cap;
  uint64_t size;
  uint32_t mem_class;
  uint32_t flags;
  uint64_t out_addr_ptr;
} bharat_sys_mem_alloc_args_t;

typedef struct bharat_sys_fault_domain_args {
  uint32_t cap_id;
  uint64_t attr_ptr;
  uint64_t out_domain_ptr;
  uint32_t thread_cap;
} bharat_sys_fault_domain_args_t;

typedef struct bharat_sys_intent_args {
  uint32_t thread_cap;
  uint64_t intent_ptr;
} bharat_sys_intent_args_t;

#endif /* BHARAT_UAPI_SYSCALL_ARGS_H */
// Add args structs if needed, but since we are trying to keep it simple, we
// might just pass args directly if they fit in registers.
