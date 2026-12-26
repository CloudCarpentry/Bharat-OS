#ifndef BHARAT_UAPI_SYSTEM_MEMORY_H
#define BHARAT_UAPI_SYSTEM_MEMORY_H

#include <stdint.h>
#include <stddef.h>

/* Object operation on BH_SYS_CAPABILITY_INVOKE, not a new syscall number.
 *
 * CREATE is invoked on the caller's own process capability, with RESOURCE_ALLOC. It
 * allocates zeroed memory and returns a capability to it, which can be mapped into an
 * address space (BH_VM_OP_MAP) and shared with a message. arg0 points to a
 * bh_memory_request_t and arg1 to a bh_memory_result_t.
 *
 * BH_CAP_OP_CLOSE on the memory capability ends every mapping and every shared copy
 * made from it. The memory is freed with the last capability to it.
 *
 * DERIVE is invoked on a memory capability that has DELEGATE. It returns another one to
 * the same memory, which can be sent to one program and closed to end the access of that
 * program alone. arg0 is 0 or BH_MEMORY_DERIVE_READ_ONLY, and arg1 points to a
 * bh_memory_result_t. Nobody can write through a read-only capability, nor through any
 * copy of it. Its mappings cannot become writable.
 *
 * On builds without address translation (MPU) the memory comes from the RAM for programs,
 * in blocks of at least 64 KiB, and can only be mapped at its own address. See
 * BH_VM_OP_PROCESS_MAP. */
#define BH_MEMORY_ABI_VERSION 1U
#define BH_MEMORY_OP_CREATE 16U
#define BH_MEMORY_OP_DERIVE 22U
#define BH_MEMORY_DERIVE_READ_ONLY 1U
#define BH_MEMORY_MAX_LENGTH (256U * 1024U)

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t length; /* whole pages, at most BH_MEMORY_MAX_LENGTH */
} bh_memory_request_t;

typedef struct {
    uint32_t memory_cap;
    uint32_t reserved;
} bh_memory_result_t;

_Static_assert(sizeof(bh_memory_request_t) == 16, "memory request ABI size");
_Static_assert(offsetof(bh_memory_request_t, length) == 8, "memory length offset");
_Static_assert(sizeof(bh_memory_result_t) == 8, "memory result ABI size");

#endif
