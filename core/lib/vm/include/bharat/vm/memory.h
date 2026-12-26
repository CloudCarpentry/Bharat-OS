#ifndef BHARAT_VM_MEMORY_H
#define BHARAT_VM_MEMORY_H

#include <stdint.h>
#include <ipc_user.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/uapi/system/vmm.h>

/* Memory that a program shares with others, on every memory model and without vm_manager.
 *
 *   sharer:   bh_shared_create(), bh_shared_map(), then for each receiver
 *             bh_shared_derive() and bh_shared_send()
 *   receiver: gets the capability with the message, then bh_shared_map()
 *
 * Closing a derived capability ends the access of its receiver, on whatever CPU that runs,
 * before the call returns 0. An access after that ends the receiver like any other fault.
 * Closing the first capability ends every mapping. What a program shared with one on
 * another CPU ends at the latest with the program that shared it.
 *
 * process_cap is the program's own bootstrap.self_process_cap. All functions return 0 or
 * the kernel's status. */

static inline long bh_shared_invoke(uint32_t cap, uint32_t opcode, const void *arg0, void *arg1) {
    bharat_sys_cap_invoke_args_t args = {.cap_id = cap, .opcode = opcode,
        .arg0 = (uintptr_t)arg0, .arg1 = (uintptr_t)arg1};
    return bh_syscall(SYSCALL_CAPABILITY_INVOKE, (long)(uintptr_t)&args, 0, 0, 0, 0, 0);
}

static inline long bh_shared_create(uint32_t process_cap, uint64_t length, uint32_t *out_cap) {
    const bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
        .struct_size = sizeof(request), .length = length};
    bh_memory_result_t result = {0};
    long status = bh_shared_invoke(process_cap, BH_MEMORY_OP_CREATE, &request, &result);
    if (status == 0) *out_cap = result.memory_cap;
    return status;
}

/* Another capability to the same memory. flags: 0 or BH_MEMORY_DERIVE_READ_ONLY. */
static inline long bh_shared_derive(uint32_t memory_cap, uint32_t flags, uint32_t *out_cap) {
    bh_memory_result_t result = {0};
    long status = bh_shared_invoke(memory_cap, BH_MEMORY_OP_DERIVE,
                                   (const void *)(uintptr_t)flags, &result);
    if (status == 0) *out_cap = result.memory_cap;
    return status;
}

/* Sends the capability along with a message. The receiver may map it and pass it on. */
static inline long bh_shared_send(uint32_t send_cap, uint32_t memory_cap, const void *message,
                                  uint32_t length, uint64_t timeout_ticks) {
    return ipc_endpoint_send(send_cap, message, length, timeout_ticks, memory_cap,
                             (uint32_t)(BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE));
}

static inline long bh_shared_close(uint32_t memory_cap) {
    return bh_shared_invoke(memory_cap, BH_CAP_OP_CLOSE, 0, 0);
}

/* Maps the start of the memory into this program. address: a free place that the program
 * chose. On an MPU build the memory has only its own address, so always use *out_address.
 * protection: BH_VM_PROT_*. */
static inline long bh_shared_map(uint32_t process_cap, uint32_t memory_cap, uint64_t address,
                                 uint64_t length, uint64_t protection, void **out_address) {
    bh_vm_request_t request = {.version = BH_VM_ABI_VERSION, .struct_size = sizeof(request),
        .address = address, .length = length, .protection = protection,
        .backing_cap = memory_cap};
    bh_vm_result_t result = {0};
    long status = bh_shared_invoke(process_cap, BH_VM_OP_PROCESS_MAP, &request, &result);
    if (status != 0 && address != 0U) {
        request.address = 0U; /* accepted only where the memory decides */
        if (bh_shared_invoke(process_cap, BH_VM_OP_PROCESS_MAP, &request, &result) == 0)
            status = 0;
    }
    if (status == 0) *out_address = (void *)(uintptr_t)result.address;
    return status;
}

static inline long bh_shared_change(uint32_t process_cap, uint32_t opcode, const void *address,
                                    uint64_t length, uint64_t protection) {
    const bh_vm_request_t request = {.version = BH_VM_ABI_VERSION,
        .struct_size = sizeof(request), .address = (uintptr_t)address, .length = length,
        .protection = protection};
    return bh_shared_invoke(process_cap, opcode, &request, 0);
}

/* address and length: exactly those of the mapping */
static inline long bh_shared_unmap(uint32_t process_cap, const void *address, uint64_t length) {
    return bh_shared_change(process_cap, BH_VM_OP_PROCESS_UNMAP, address, length, 0U);
}

static inline long bh_shared_protect(uint32_t process_cap, const void *address,
                                     uint64_t length, uint64_t protection) {
    return bh_shared_change(process_cap, BH_VM_OP_PROCESS_PROTECT, address, length, protection);
}

#endif /* BHARAT_VM_MEMORY_H */
