#ifndef BHARAT_UAPI_SYSTEM_VMM_H
#define BHARAT_UAPI_SYSTEM_VMM_H

#include <stdint.h>
#include <stddef.h>

/* Object operations on BH_SYS_CAPABILITY_INVOKE, not new syscall numbers.
 * arg0 points to this exact versioned request. arg1 points to a bh_vm_result_t for
 * CREATE, optionally for QUERY and PROCESS_MAP, and must be 0 for every other operation.
 * No operation accepts physical addresses or a claimed caller identity.
 *
 * CREATE is invoked on the caller's own process capability and returns a new, empty
 * address space as a capability that only the caller holds. All other operations are
 * invoked on that capability. The space ends with DESTROY or with its creator.
 * Builds without address translation (MPU) answer UNSUPPORTED to all six. */
#define BH_VM_ABI_VERSION 1U
#define BH_VM_OP_CREATE 1U
#define BH_VM_OP_DESTROY 2U
#define BH_VM_OP_MAP 3U
#define BH_VM_OP_UNMAP 4U
#define BH_VM_OP_PROTECT 5U
#define BH_VM_OP_QUERY 6U

/* The same requests on a process capability: they change the address space that the
 * process runs in. A program may use its own process capability, or send it to a service
 * with only these rights:
 *   MAP      MEMORY_MAP; backing_cap needs MEMORY_MAP and DELEGATE
 *   UNMAP    MEMORY_UNMAP
 *   PROTECT  MEMORY_MAP
 *   QUERY    QUERY
 * UNMAP, PROTECT and QUERY find only what MAP made, never the program's image or stack.
 * MAP uses one capability slot of the process. The mapping ends when backing_cap, or a
 * capability it came from, is closed. If arg1 is not 0, MAP writes a bh_vm_result_t there
 * with the address, length and protection of the mapping.
 *
 * On builds without address translation (MPU) memory can only be mapped at its own address,
 * the same one in every program. request.address must be that address or 0, and the result
 * tells it. One mapping uses one of the few protection regions of the program (at most 16,
 * some of them for its image and stack), and on RISC-V its length must be a power of two
 * and its offset a multiple of that. */
#define BH_VM_OP_PROCESS_MAP 17U
#define BH_VM_OP_PROCESS_UNMAP 18U
#define BH_VM_OP_PROCESS_PROTECT 19U
#define BH_VM_OP_PROCESS_QUERY 20U

/* Gives the process private zeroed memory, without a memory capability. Needs MEMORY_MAP on
 * the process capability. backing_cap and backing_offset must be 0, address a free place,
 * and protection READ or READ and WRITE. If arg1 is not 0, a bh_vm_result_t is written there.
 *
 * A page is allocated, and counts for the memory limit of the process, when the process
 * first touches it. If it cannot be allocated then, the process ends like after any other
 * fault, but a system call that would touch it returns an error instead. A kernel that is
 * built without demand paging allocates all pages now, or fails.
 *
 * UNMAP frees the pages. It, PROTECT and QUERY work as for MAP, with the same protections as
 * here. Builds without address translation (MPU) answer UNSUPPORTED. */
#define BH_VM_OP_PROCESS_RESERVE 25U

/* bh_vm_request_t.profile for CREATE. It must fit the memory model of the kernel. */
#define BH_VM_PROFILE_MPU 0U
#define BH_VM_PROFILE_MMU 1U
#define BH_VM_PROFILE_MMU_MULTI_CPU 2U
#define BH_VM_PROFILE_MMU_DMA_ISOLATED 3U /* not available yet */

#define BH_VM_PROT_READ UINT64_C(1)
#define BH_VM_PROT_WRITE UINT64_C(2)
#define BH_VM_PROT_EXEC UINT64_C(4)

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t address;
    uint64_t length;
    uint64_t backing_offset;
    uint64_t protection;
    uint32_t backing_cap;
    uint32_t profile;
    uint32_t timing_class;
    uint32_t reserved;
} bh_vm_request_t;

typedef struct {
    uint32_t version;
    uint32_t struct_size;
    uint64_t address;    /* QUERY: start of the region that holds request.address */
    uint64_t length;     /* QUERY: length of that region */
    uint64_t protection; /* QUERY: BH_VM_PROT_* */
    uint32_t space_cap;  /* CREATE: capability to the new address space */
    uint32_t reserved;
} bh_vm_result_t;

_Static_assert(sizeof(bh_vm_result_t) == 40, "VM result ABI size");
_Static_assert(sizeof(bh_vm_request_t) == 56, "VM request ABI size");
_Static_assert(offsetof(bh_vm_request_t, backing_cap) == 40, "VM backing cap offset");

#endif
