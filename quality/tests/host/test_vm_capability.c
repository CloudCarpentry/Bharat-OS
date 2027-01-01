#include "cap_policy.h"
#include "capability.h"
#include "capability/cap_access.h"
#include "sched/sched.h"
#include "hal/hal_pt.h"
#include "mm/aspace.h"
#include "mm/demand_region.h"
#include "mm/prot_domain.h"
#include "mm/tlb.h"
#include "mm/vm_cap_dispatch.h"
#include "mm/vm_mapping.h"
#include "syscall/usercopy.h"
#include "mm/aspace_change_stub.h"
#include <assert.h>
#include <bharat/uapi/system/vmm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bh_process_t process;
static capability_table_t table;
static capability_entry_t authority;
static capability_entry_t backing;
static kstatus_t validation_status;
static bool copy_fault;
#define CREATED_CAP 0x30003U
static capability_entry_t created_entry;
static uint32_t active_pin_count;

/* Mock address space and protection domain for positive/negative VM lifecycle
 * tests */
static address_space_t mock_aspace;
static prot_domain_t mock_pd;
static vm_region_t mock_region;
static bool mock_region_in_use;
static uintptr_t mock_pd_vaddr;
static uintptr_t mock_pd_paddr;
static size_t mock_pd_size;
static uint32_t mock_pd_flags;
static bool mock_pd_mapped;
static bool mock_pd_fail_map;

static bh_process_t *current_process = &process;
static uint32_t current_cpu;
bh_process_t *sched_current_process(void) { return current_process; }
uint32_t hal_cpu_get_id(void) { return current_cpu; }
void arch_cpu_relax(void) {}
void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *memory) { free(memory); }

static bool mock_flush_fails;
static uint32_t mock_flush_count;
int tlb_invalidate_all(address_space_t *aspace, uintptr_t va, size_t length,
                       tlb_inv_kind_t kind) {
  (void)kind;
  assert(aspace == &mock_aspace);
  /* Unmap: after the translation is gone, before the range can be reused.
   * Protect: after the new rights are set. */
  assert(mock_region_in_use && (!mock_pd_mapped ||
         (mock_pd_flags & ~HAL_PT_FLAG_NOCACHE) == mock_region.prot));
  ++mock_flush_count;
  assert(va == mock_region.base && length == mock_region.length);
  return mock_flush_fails ? -1 : 0;
}

kstatus_t cap_validate_ex(capability_table_t *cspace,
                          const cap_validation_request_t *req,
                          capability_entry_t *out) {
  assert(cspace == &table && req->requester_pid == process.process_id);
  if (validation_status)
    return validation_status;
  capability_entry_t *target = (req->cap_id == 0x20002U)       ? &backing
                               : (req->cap_id == CREATED_CAP) ? &created_entry
                                                              : &authority;
  if (target->type == CAP_TYPE_NONE)
    return K_ERR_CAP_STALE;
  if (req->expected_object_type != CAP_TYPE_NONE &&
      req->expected_object_type != target->type)
    return K_ERR_CAP_WRONG_TYPE;
  if ((target->rights & req->required_rights) != req->required_rights)
    return K_ERR_CAP_DENIED;
  *out = *target;
  return K_OK;
}

kstatus_t cap_validate_and_pin(capability_table_t *cspace,
                               const cap_validation_request_t *req,
                               capability_entry_t *out_entry,
                               uint32_t *out_pinned_slot) {
  kstatus_t st = cap_validate_ex(cspace, req, out_entry);
  if (st == K_OK) {
    active_pin_count++;
    *out_pinned_slot = (req->cap_id == 0x20002U) ? 2U : 1U;
    cspace->entries[*out_pinned_slot].active_pins++;
  }
  return st;
}

void cap_unpin(capability_table_t *cspace, uint32_t pinned_slot) {
  assert(cspace == &table);
  assert(pinned_slot == 1U || pinned_slot == 2U);
  assert(active_pin_count > 0U);
  active_pin_count--;
  cspace->entries[pinned_slot].active_pins--;
}

int aspace_region_reserve(address_space_t *aspace, uintptr_t base,
                          size_t length, uint32_t prot, uint32_t map_flags,
                          vm_inherit_t inherit, vm_region_t **out_region) {
  (void)map_flags;
  (void)inherit;
  assert(aspace == &mock_aspace);
  if (mock_region_in_use && !(base + length <= mock_region.base ||
                              base >= mock_region.base + mock_region.length)) {
    return K_ERR_VM_ALREADY_MAPPED;
  }
  mock_region.base = base;
  mock_region.length = length;
  mock_region.prot = prot;
  mock_region.region_flags = 0U;
  mock_region_in_use = true;
  if (out_region)
    *out_region = &mock_region;
  return K_OK;
}

int aspace_region_detach(address_space_t *aspace, uintptr_t base) {
  assert(aspace == &mock_aspace);
  if (!mock_region_in_use || mock_region.base != base)
    return K_ERR_NOT_FOUND;
  mock_region_in_use = false;
  return K_OK;
}

vm_region_t *aspace_lookup_region(address_space_t *aspace, uintptr_t va) {
  assert(aspace == &mock_aspace);
  if (mock_region_in_use && va >= mock_region.base &&
      va < mock_region.base + mock_region.length) {
    return &mock_region;
  }
  return NULL;
}

int prot_domain_map_region(prot_domain_t *domain, uintptr_t vaddr,
                           uintptr_t paddr, size_t size, uint32_t flags) {
  assert(domain == &mock_pd);
  if (mock_pd_fail_map)
    return K_ERR_NO_MEMORY;
  mock_pd_vaddr = vaddr;
  mock_pd_paddr = paddr;
  mock_pd_size = size;
  mock_pd_flags = flags;
  mock_pd_mapped = true;
  return K_OK;
}

int prot_domain_unmap_region(prot_domain_t *domain, uintptr_t vaddr,
                             size_t size) {
  assert(domain == &mock_pd);
  if (!mock_pd_mapped || mock_pd_vaddr != vaddr || mock_pd_size != size) {
    return K_ERR_VM_UNMAPPED;
  }
  mock_pd_mapped = false;
  return K_OK;
}

int prot_domain_protect_region(prot_domain_t *domain, uintptr_t vaddr,
                               size_t size, uint32_t flags) {
  assert(domain == &mock_pd);
  if (!mock_pd_mapped || mock_pd_vaddr != vaddr || mock_pd_size != size) {
    return K_ERR_VM_UNMAPPED;
  }
  mock_pd_flags = flags;
  return K_OK;
}

int prot_domain_query_region(prot_domain_t *domain, uintptr_t vaddr,
                             uintptr_t *paddr, uint32_t *flags) {
  assert(domain == &mock_pd);
  if (!mock_pd_mapped || vaddr < mock_pd_vaddr ||
      vaddr >= mock_pd_vaddr + mock_pd_size) {
    return K_ERR_VM_UNMAPPED;
  }
  if (paddr)
    *paddr = mock_pd_paddr + (vaddr - mock_pd_vaddr);
  if (flags)
    *flags = mock_pd_flags;
  return K_OK;
}

/* Private memory. mm/test_demand_region.c tests the real one. */
static kstatus_t private_status;
kstatus_t demand_region_reserve(address_space_t *aspace, uintptr_t base, size_t length,
                                uint32_t prot, uint32_t map_flags, vm_inherit_t inherit,
                                vm_region_t **out_region) {
  assert(current_cpu == 0U && map_flags == VM_MAP_FIXED && inherit == VM_INHERIT_NONE);
  if (private_status != K_OK)
    return private_status;
  int status = aspace_region_reserve(aspace, base, length, prot, map_flags, inherit, out_region);
  if (status == K_OK)
    mock_region.region_flags = VM_REGION_FLAG_DEMAND;
  return status;
}
kstatus_t demand_region_protect(address_space_t *aspace, vm_region_t *region, uint32_t prot) {
  assert(current_cpu == 0U && aspace == &mock_aspace && region == &mock_region);
  region->prot = prot;
  return private_status;
}
kstatus_t demand_region_close(address_space_t *aspace, vm_region_t *region) {
  assert(current_cpu == 0U && aspace == &mock_aspace && region == &mock_region);
  return private_status;
}

bh_status_t bh_copy_from_user(void *dst, const void *src, size_t len) {
  if (copy_fault || !src)
    return BH_ERR_FAULT;
  memcpy(dst, src, len);
  return BH_OK;
}
static bool copy_out_fault;
bh_status_t bh_user_range_validate(const void *ptr, size_t len, bh_user_access_t access) {
  assert(len == sizeof(bh_vm_result_t) && access == BH_USER_ACCESS_WRITE);
  return copy_out_fault || !ptr ? BH_ERR_FAULT : BH_OK;
}
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t len) {
  if (copy_out_fault || !dst)
    return BH_ERR_FAULT;
  memcpy(dst, src, len);
  return BH_OK;
}

/* Spaces made by CREATE */
static uint32_t live_spaces;
static address_space_t created_space;
int aspace_create(address_space_t **out, uint32_t flags) {
  assert(flags == 0U && live_spaces == 0U);
  memset(&created_space, 0, sizeof(created_space));
  created_space.prot_domain = &mock_pd;
  created_space.user_limit = 0x7FFFFFFFULL;
  ++live_spaces;
  *out = &created_space;
  return K_OK;
}
static kstatus_t g_account_result;
kstatus_t aspace_set_account(address_space_t *aspace, struct mem_account *account) {
    (void)aspace;
    (void)account;
    return g_account_result;
}

int aspace_destroy(address_space_t *aspace) {
  assert(aspace == &created_space && live_spaces == 1U);
  assert(created_entry.type == CAP_TYPE_NONE); /* no capability may outlive the space */
  --live_spaces;
  return K_OK;
}
uint64_t aspace_get_active_mask(address_space_t *aspace) {
  return aspace->active_mask;
}
static bool grant_fails;
int cap_table_grant(capability_table_t *cspace, cap_type_t type, uint64_t object_ref,
                    uint64_t rights, uint32_t *out_cap_id) {
  assert(cspace == &table && cap_transfer_rights_valid(type, rights));
  if (grant_fails)
    return -2;
  created_entry.type = type;
  created_entry.object_ref = object_ref;
  created_entry.rights = rights;
  *out_cap_id = CREATED_CAP;
  return 0;
}
int cap_table_revoke(capability_table_t *cspace, uint32_t cap_id) {
  assert(cspace == &table && active_pin_count == 0U);
  /* The copy that a mapping hangs on. The second id is the true one of table.entries[2]. */
  if (cap_id == 0x20002U || cap_id == 0x20003U) {
    const bh_cap_locator_t copy = {.cspace_id = 1U, .slot = 2U, .generation = 2U};
    if (cap_access_end_capability(&copy) != K_OK) return K_ERR_TIMEOUT;
    memset(&backing, 0, sizeof(backing));
    return 0;
  }
  assert(cap_id == CREATED_CAP);
  memset(&created_entry, 0, sizeof(created_entry));
  return 0;
}
kstatus_t bh_status_to_kstatus(bh_status_t status) {
  return status == BH_OK ? K_OK : K_ERR_FAULT;
}
static int invoke(uint32_t opcode, bh_vm_request_t *req) {
  return vm_space_cap_invoke(0x10001, opcode, (uintptr_t)req, 0);
}
/* CREATE and DESTROY on a kernel with address translation */
static void test_space_lifecycle(void) {
  authority = (capability_entry_t){.type = CAP_TYPE_PROCESS,
                                   .object_ref = (uintptr_t)&process,
                                   .rights = CAP_RIGHT_RESOURCE_ALLOC};
  bh_vm_request_t req = {.version = BH_VM_ABI_VERSION, .struct_size = sizeof(req),
                         .profile = BH_VM_PROFILE_MMU};
  bh_vm_result_t result = {0};
  uintptr_t in = (uintptr_t)&req;
  uintptr_t out = (uintptr_t)&result;

  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_CREATE, in, 0) == K_ERR_INVALID_ARG);
  req.profile = BH_VM_PROFILE_MMU_DMA_ISOLATED;
  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_CREATE, in, out) == K_ERR_UNSUPPORTED);
  req.profile = BH_VM_PROFILE_MMU;
  grant_fails = true;
  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_CREATE, in, out) == K_ERR_NO_RESOURCES);
  grant_fails = false;
  copy_out_fault = true;
  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_CREATE, in, out) == K_ERR_FAULT);
  copy_out_fault = false;
  g_account_result = K_ERR_QUOTA_EXCEEDED;
  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_CREATE, in, out) == K_ERR_QUOTA_EXCEEDED);
  g_account_result = K_OK;
  assert(live_spaces == 0U && created_entry.type == CAP_TYPE_NONE);

  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_CREATE, in, out) == K_OK);
  assert(live_spaces == 1U && result.space_cap == CREATED_CAP);
  assert(result.version == BH_VM_ABI_VERSION && result.struct_size == sizeof(result));

  /* Only CREATE and QUERY return data */
  assert(vm_space_cap_invoke(CREATED_CAP, BH_VM_OP_DESTROY, in, out) == K_ERR_INVALID_ARG);
  created_space.active_mask = 1U; /* in use on a CPU */
  assert(vm_space_cap_invoke(CREATED_CAP, BH_VM_OP_DESTROY, in, 0) == K_ERR_BUSY);
  created_space.active_mask = 0U;
  assert(vm_space_cap_invoke(CREATED_CAP, BH_VM_OP_DESTROY, in, 0) == K_OK);
  assert(live_spaces == 0U);
  assert(vm_space_cap_invoke(CREATED_CAP, BH_VM_OP_DESTROY, in, 0) == K_ERR_CAP_STALE);
  assert(active_pin_count == 0U);
}

/* A service on CPU 1 changes the space of `process`, whose home is CPU 0 */
#define SERVICE_MEMORY_CAP 0x50005U
static bh_process_t service;
static capability_table_t service_table;
static cap_rights_mask_t service_memory_rights;
static bool process_reaped;
static bool visit_fails;
static uint32_t lent_memory_flags;
static unsigned visits;

int cap_table_lookup(const capability_table_t *cspace, uint32_t cap_id, cap_type_t type,
                     uint64_t rights, capability_entry_t *out) {
  (void)out;
  assert(cspace == &service_table && current_cpu == 1U && type == CAP_TYPE_MEMORY);
  return cap_id == SERVICE_MEMORY_CAP && (service_memory_rights & rights) == rights ? 0 : -1;
}
kstatus_t bh_cap_transfer_capture(capability_table_t *cspace, uint32_t cap_id,
                                  cap_rights_mask_t rights, bh_cap_locator_t *out) {
  assert(cspace == &service_table && current_cpu == 1U && cap_id == SERVICE_MEMORY_CAP);
  assert(rights == CAP_RIGHT_MEMORY_MAP);
  *out = (bh_cap_locator_t){.cspace_id = 9U, .owner_core = 1U, .slot = 4U, .generation = 5U};
  return K_OK;
}
kstatus_t bh_cap_transfer_install(const bh_cap_locator_t *source, capability_table_t *cspace,
                                  cap_rights_mask_t rights, uint32_t *out) {
  assert(cspace == &table && current_cpu == 0U && source->cspace_id == 9U);
  if (grant_fails) return K_ERR_NO_RESOURCES;
  assert(backing.type == CAP_TYPE_NONE); /* the test has room for one copy */
  backing = (capability_entry_t){.type = CAP_TYPE_MEMORY, .rights = rights,
                                 .flags = lent_memory_flags,
                                 .object_ref = 0x80000000ULL, .scope_id = 8192U};
  *out = 0x20002U;
  return K_OK;
}
void sched_sleep(uint64_t ticks) { (void)ticks; assert(false); } /* nobody else changes anything */
kstatus_t sched_visit_cpu(uint32_t cpu) {
  if (visit_fails) return K_ERR_BUSY;
  ++visits;
  current_cpu = cpu;
  return K_OK;
}
bool process_is_here(const bh_process_t *which, uint64_t id) {
  assert(which == &process && id == process.process_id && current_cpu == 0U);
  return !process_reaped;
}

static kstatus_t lent(capability_entry_t *cap, uint32_t opcode, bh_vm_request_t *req) {
  kstatus_t status = vm_process_space_invoke(cap, opcode, (uintptr_t)req, 0);
  assert(current_cpu == 1U && active_pin_count == 0U); /* always back home */
  return status;
}

static void test_a_lent_space(void) {
  assert(cap_transfer_rights_valid(CAP_TYPE_PROCESS, CAP_RIGHT_MEMORY_MAP |
                                   CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_QUERY));
  assert(!mock_region_in_use && !mock_pd_mapped);
  service.process_id = 8;
  service.security_sandbox_ctx = &service_table;
  current_process = &service;
  current_cpu = 1U;
  process.addr_space = &mock_aspace;
  memset(&backing, 0, sizeof(backing));
  service_memory_rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE;
  capability_entry_t cap = {.type = CAP_TYPE_PROCESS, .object_ref = (uintptr_t)&process,
                            .owner_core = 0U};
  bh_vm_request_t req = {.version = BH_VM_ABI_VERSION, .struct_size = sizeof(req),
      .address = 0x10000U, .length = 0x1000U, .protection = BH_VM_PROT_READ,
      .backing_cap = SERVICE_MEMORY_CAP};
  bh_vm_result_t result = {0};

  /* Each operation needs its own right, and managing a process gives none of them */
  cap.rights = CAP_RIGHT_PROCESS_MANAGE | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_QUERY;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_CAP_DENIED);
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_ERR_CAP_DENIED);
  cap.rights = CAP_RIGHT_PROCESS_MANAGE | CAP_RIGHT_MEMORY_MAP;
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_CAP_DENIED);
  assert(lent(&cap, BH_VM_OP_PROCESS_QUERY, &req) == K_ERR_CAP_DENIED);
  cap.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_QUERY;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE + 1U, &req) == K_ERR_UNSUPPORTED);
  service_memory_rights = CAP_RIGHT_MEMORY_MAP; /* received only to be used, not passed on */
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_CAP_DENIED);
  service_memory_rights |= CAP_RIGHT_DELEGATE;
  req.protection = BH_VM_PROT_WRITE | BH_VM_PROT_EXEC;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_VM_PROT);
  req.protection = BH_VM_PROT_READ;
  assert(visits == 0U);

  visit_fails = true;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_BUSY);
  visit_fails = false;
  process_reaped = true;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_CAP_STALE);
  process_reaped = false;
  grant_fails = true;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_NO_RESOURCES);
  grant_fails = false;
  req.address = 0x7FFFF000U; /* over the end of the user range */
  req.length = 0x2000U;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) != K_OK);
  req.address = 0x10000U;
  req.length = 0x3000U; /* more than the memory has */
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_OVERFLOW);
  req.length = 0x1000U;
  mock_pd_fail_map = true;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_NO_MEMORY);
  mock_pd_fail_map = false;
  assert(backing.type == CAP_TYPE_NONE && !mock_region_in_use); /* no copy left behind */

  /* The program's own image is there, but no capability backs it */
  mock_region = (vm_region_t){.base = 0x10000U, .length = 0x1000U, .prot = VM_PROT_READ};
  mock_region_in_use = mock_pd_mapped = true;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_VM_ALREADY_MAPPED);
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_VM_UNMAPPED);
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_ERR_VM_UNMAPPED);
  assert(lent(&cap, BH_VM_OP_PROCESS_QUERY, &req) == K_ERR_VM_UNMAPPED);
  assert(mock_region_in_use && mock_pd_mapped && backing.type == CAP_TYPE_NONE);
  mock_region_in_use = mock_pd_mapped = false;

  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_OK);
  assert(mock_pd_mapped && backing.rights == CAP_RIGHT_MEMORY_MAP);
  assert(vm_process_space_invoke(&cap, BH_VM_OP_PROCESS_QUERY, (uintptr_t)&req,
                                 (uintptr_t)&result) == K_OK);
  assert(result.address == 0x10000U && result.length == 0x1000U &&
         result.struct_size == sizeof(result) && result.protection == BH_VM_PROT_READ);
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_WRITE;
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_OK);
  assert(mock_pd_flags & VM_PROT_WRITE);
  req.length = 0x2000U;
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_VM_UNMAPPED);
  req.length = 0x1000U;
  mock_flush_fails = true;
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_TIMEOUT);
  mock_flush_fails = false;
  assert(backing.type == CAP_TYPE_MEMORY && mock_region_in_use); /* can be tried again */
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_OK);
  assert(backing.type == CAP_TYPE_NONE && !mock_region_in_use && !mock_pd_mapped);
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_VM_UNMAPPED);

  /* MAP can tell where the mapping is, and maps nothing if it could not */
  copy_out_fault = true;
  assert(vm_process_space_invoke(&cap, BH_VM_OP_PROCESS_MAP, (uintptr_t)&req,
                                 (uintptr_t)&result) == K_ERR_FAULT);
  copy_out_fault = false;
  assert(!mock_region_in_use);
  memset(&result, 0, sizeof(result));
  assert(vm_process_space_invoke(&cap, BH_VM_OP_PROCESS_MAP, (uintptr_t)&req,
                                 (uintptr_t)&result) == K_OK);
  assert(result.address == req.address && result.length == req.length &&
         result.protection == req.protection && result.struct_size == sizeof(result));
  assert(vm_process_space_invoke(&cap, BH_VM_OP_PROCESS_UNMAP, (uintptr_t)&req,
                                 (uintptr_t)&result) == K_ERR_INVALID_ARG);
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_OK);

  /* Memory that was shared for reading never becomes writable */
  lent_memory_flags = CAP_MEMORY_FLAG_READ_ONLY;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_ERR_CAP_DENIED);
  assert(!mock_region_in_use && backing.type == CAP_TYPE_NONE);
  req.protection = BH_VM_PROT_READ;
  assert(lent(&cap, BH_VM_OP_PROCESS_MAP, &req) == K_OK);
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_WRITE;
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_ERR_CAP_DENIED);
  assert((mock_pd_flags & VM_PROT_WRITE) == 0U);
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_EXEC;
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_OK);
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_OK);
  lent_memory_flags = 0U;

  /* Private memory of the program: nothing backs it, and it needs the same rights */
  req = (bh_vm_request_t){.version = BH_VM_ABI_VERSION, .struct_size = sizeof(req),
      .address = 0x10000U, .length = 0x4000U,
      .protection = BH_VM_PROT_READ | BH_VM_PROT_WRITE};
  const unsigned visits_before = visits;
  cap.rights = CAP_RIGHT_MEMORY_UNMAP | CAP_RIGHT_QUERY;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_CAP_DENIED);
  cap.rights |= CAP_RIGHT_MEMORY_MAP;
  req.backing_cap = SERVICE_MEMORY_CAP;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_INVALID_ARG);
  req.backing_cap = 0U;
  req.backing_offset = 0x1000U;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_INVALID_ARG);
  req.backing_offset = 0U;
  req.protection = BH_VM_PROT_WRITE;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_INVALID_ARG);
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_EXEC;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_INVALID_ARG);
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_WRITE;
  assert(visits == visits_before && !mock_region_in_use);
  private_status = K_ERR_QUOTA_EXCEEDED;
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_QUOTA_EXCEEDED);
  private_status = K_OK;

  memset(&result, 0, sizeof(result));
  assert(vm_process_space_invoke(&cap, BH_VM_OP_PROCESS_RESERVE, (uintptr_t)&req,
                                 (uintptr_t)&result) == K_OK);
  assert(result.address == req.address && result.length == req.length &&
         result.protection == req.protection && result.struct_size == sizeof(result));
  assert(backing.type == CAP_TYPE_NONE && mock_region.prot & VM_PROT_USER);
  assert(lent(&cap, BH_VM_OP_PROCESS_RESERVE, &req) == K_ERR_VM_ALREADY_MAPPED);
  req.protection = BH_VM_PROT_READ;
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_OK);
  assert((mock_region.prot & VM_PROT_WRITE) == 0U);
  /* It has no pages yet, but it is there */
  assert(vm_process_space_invoke(&cap, BH_VM_OP_PROCESS_QUERY, (uintptr_t)&req,
                                 (uintptr_t)&result) == K_OK);
  assert(result.length == 0x4000U && result.protection == BH_VM_PROT_READ);
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_EXEC;
  assert(lent(&cap, BH_VM_OP_PROCESS_PROTECT, &req) == K_ERR_VM_PROT);
  req.protection = BH_VM_PROT_READ;
  req.length = 0x1000U; /* only as a whole */
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_VM_UNMAPPED);
  req.length = 0x4000U;
  private_status = K_ERR_TIMEOUT;
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_ERR_TIMEOUT);
  assert(mock_region_in_use);
  private_status = K_OK;
  assert(lent(&cap, BH_VM_OP_PROCESS_UNMAP, &req) == K_OK);
  assert(!mock_region_in_use);

  current_process = &process;
  current_cpu = 0U;
}

int main(void) {
  process.process_id = 7;
  process.security_sandbox_ctx = &table;
  table.owner_pid = 7;
  table.owner_core = 0;
  authority.type = CAP_TYPE_PROCESS;
  authority.object_ref = (uintptr_t)&process;
  authority.rights = CAP_RIGHT_RESOURCE_ALLOC;
  bh_vm_request_t req = {.version = BH_VM_ABI_VERSION,
                         .struct_size = sizeof(req)};
  /* 1. Fail-closed denial and contract tests with unbacked object_ref */
  assert(invoke(BH_VM_OP_CREATE, &req) == K_ERR_UNSUPPORTED);
  assert(active_pin_count == 0U);
  authority.rights = 0;
  assert(invoke(BH_VM_OP_CREATE, &req) == K_ERR_CAP_DENIED);
  authority.rights = CAP_RIGHT_RESOURCE_ALLOC;
  authority.object_ref = 0;
  assert(invoke(BH_VM_OP_CREATE, &req) == K_ERR_CAP_OWNERSHIP);
  authority.type = CAP_TYPE_VM_SPACE;
  authority.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP |
                     CAP_RIGHT_VMM_MANAGE | CAP_RIGHT_QUERY;
  assert(cap_transfer_rights_valid(authority.type, authority.rights));
  assert(!cap_transfer_rights_valid(authority.type, CAP_RIGHT_DELEGATE));
  assert(!cap_transfer_rights_valid(authority.type, CAP_RIGHT_ENDPOINT_SEND));
  req.protection = BH_VM_PROT_WRITE | BH_VM_PROT_EXEC;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_VM_PROT);
  assert(invoke(BH_VM_OP_PROTECT, &req) == K_ERR_VM_PROT);
  req.protection = BH_VM_PROT_READ;
  req.address = UINT64_MAX;
  req.length = 2;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_OVERFLOW);
  req.address = 1;
  req.length = 4096;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_ALIGNMENT);
  req.address = 4096;
  for (uint32_t op = BH_VM_OP_DESTROY; op <= BH_VM_OP_QUERY; ++op)
    assert(invoke(op, &req) == K_ERR_UNSUPPORTED);
  req.profile = 0;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_UNSUPPORTED);
  validation_status = K_ERR_CAP_STALE;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_STALE);
  validation_status = K_ERR_CAP_REVOKED;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_REVOKED);
  validation_status = 0;
  authority.type = CAP_TYPE_ENDPOINT;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_WRONG_TYPE);
  authority.type = CAP_TYPE_VM_SPACE;
  table.owner_pid = 8;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_OWNERSHIP);
  table.owner_pid = 7;
  copy_fault = true;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_FAULT);
  copy_fault = false;
  req.struct_size = 1;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_INVALID_ARG);
  req.struct_size = sizeof(req);
  assert(active_pin_count == 0U);

  /* 2. Positive & negative VM capability lifecycle tests (MAP / PROTECT / QUERY
   * / UNMAP) */
  mock_aspace.owner_core_id = 0U;
  mock_aspace.state = ASPACE_STATE_ACTIVE;
  mock_aspace.prot_domain = &mock_pd;
  mock_aspace.user_base = 0x1000ULL;
  mock_aspace.user_limit = 0x7FFFFFFFULL;
  authority.object_ref = (uintptr_t)&mock_aspace;

  backing.type = CAP_TYPE_MEMORY;
  backing.rights = CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP;
  backing.object_ref = 0x80000000ULL;
  backing.scope_id = 8192U; /* 2 pages backing extent */

  table.cspace_id = 1U;
  table.entries[2].in_use = 1U;
  table.entries[2].state = CAP_STATE_LIVE;
  table.entries[2].generation = 2U;
  const bh_cap_locator_t backing_locator = {
      .cspace_id = 1U, .owner_core = 0U, .slot = 2U, .generation = 2U};

  req.address = 0x10000ULL;
  req.length = 4096ULL;
  req.backing_offset = 0ULL;
  req.protection = BH_VM_PROT_READ;
  req.backing_cap = 0x20002U;

  /* Out-of-bounds backing extent must fail closed with K_ERR_OVERFLOW */
  req.backing_offset = 8192ULL;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_OVERFLOW);
  assert(!mock_region_in_use && !mock_pd_mapped);
  assert(active_pin_count == 0U);

  /* Wrong backing capability type must fail closed */
  req.backing_offset = 0ULL;
  backing.type = CAP_TYPE_ENDPOINT;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_WRONG_TYPE);
  assert(active_pin_count == 0U);

  /* An HMEM object_ref is a kernel pointer: never map it as physical memory */
  backing.type = CAP_TYPE_HMEM;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_WRONG_TYPE);
  assert(!mock_region_in_use && !mock_pd_mapped);
  backing.type = CAP_TYPE_MEMORY;
  assert(active_pin_count == 0U);

  /* Protection domain failure rolls back region reservation cleanly */
  mock_pd_fail_map = true;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_NO_MEMORY);
  assert(!mock_region_in_use && !mock_pd_mapped);
  assert(active_pin_count == 0U);
  mock_pd_fail_map = false;

  /* Valid MAP succeeds and pins/unpins capabilities */
  assert(invoke(BH_VM_OP_MAP, &req) == K_OK);
  assert(mock_region_in_use && mock_pd_mapped);
  assert(mock_pd_vaddr == 0x10000ULL && mock_pd_paddr == 0x80000000ULL);
  assert(active_pin_count == 0U);

  /* Overlapping MAP fails closed */
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_VM_ALREADY_MAPPED);
  assert(active_pin_count == 0U);

  /* QUERY on mapped region succeeds */
  assert(invoke(BH_VM_OP_QUERY, &req) == K_OK);
  bh_vm_result_t found = {0};
  assert(vm_space_cap_invoke(0x10001, BH_VM_OP_QUERY, (uintptr_t)&req,
                             (uintptr_t)&found) == K_OK);
  assert(found.address == req.address && found.length == req.length &&
         found.protection == BH_VM_PROT_READ && found.space_cap == 0U);
  assert(active_pin_count == 0U);

  /* PROTECT updates region and protection domain */
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_WRITE;
  uint32_t flushes = mock_flush_count;
  assert(invoke(BH_VM_OP_PROTECT, &req) == K_OK);
  assert(mock_flush_count == flushes + 1U);
  mock_flush_fails = true;
  assert(invoke(BH_VM_OP_PROTECT, &req) == K_ERR_TIMEOUT);
  mock_flush_fails = false;
  assert((mock_pd_flags & (VM_PROT_READ | VM_PROT_WRITE)) ==
         (VM_PROT_READ | VM_PROT_WRITE));
  assert(active_pin_count == 0U);

  /* UNMAP removes mapping and detaches region */
  assert(invoke(BH_VM_OP_UNMAP, &req) == K_OK);
  assert(!mock_region_in_use && !mock_pd_mapped);
  assert(active_pin_count == 0U);

  /* QUERY after UNMAP returns K_ERR_VM_UNMAPPED */
  assert(invoke(BH_VM_OP_QUERY, &req) == K_ERR_VM_UNMAPPED);
  assert(active_pin_count == 0U);

  /* A revoke that has started stops MAP before anything is reserved for good */
  table.entries[2].state = CAP_STATE_REVOKING;
  assert(invoke(BH_VM_OP_MAP, &req) == K_ERR_CAP_REVOKED);
  assert(!mock_region_in_use && !mock_pd_mapped && active_pin_count == 0U);
  table.entries[2].state = CAP_STATE_LIVE;

  /* Revoking the backing capability removes the mapping. The range stays reserved
   * until every CPU has confirmed the flush. */
  assert(invoke(BH_VM_OP_MAP, &req) == K_OK);
  mock_flush_fails = true;
  assert(cap_access_end_capability(&backing_locator) == K_ERR_TIMEOUT);
  assert(!mock_pd_mapped && mock_region_in_use);
  mock_flush_fails = false;
  assert(cap_access_end_capability(&backing_locator) == K_OK);
  assert(!mock_pd_mapped && !mock_region_in_use);

  /* A region that no capability backs can still be unmapped */
  mock_region_in_use = true;
  mock_pd_mapped = true;
  assert(invoke(BH_VM_OP_UNMAP, &req) == K_OK);
  assert(!mock_region_in_use && !mock_pd_mapped);

  /* What a device reads stays uncached, also after a change of the rights */
  backing.flags = CAP_MEMORY_FLAG_UNCACHED;
  req.protection = BH_VM_PROT_READ | BH_VM_PROT_WRITE;
  assert(invoke(BH_VM_OP_MAP, &req) == K_OK);
  assert((mock_region.prot & VM_PROT_WRITE) != 0U);
  assert(mock_pd_flags == (mock_region.prot | HAL_PT_FLAG_NOCACHE));
  req.protection = BH_VM_PROT_READ;
  assert(invoke(BH_VM_OP_PROTECT, &req) == K_OK);
  assert((mock_region.prot & VM_PROT_WRITE) == 0U);
  assert(mock_pd_flags == (mock_region.prot | HAL_PT_FLAG_NOCACHE));
  assert(invoke(BH_VM_OP_UNMAP, &req) == K_OK);
  backing.flags = CAP_MEMORY_FLAG_DEVICE;
  assert(invoke(BH_VM_OP_MAP, &req) == K_OK);
  assert(mock_pd_flags == (mock_region.prot | HAL_PT_FLAG_DEVICE));
  assert(invoke(BH_VM_OP_UNMAP, &req) == K_OK);
  backing.flags = 0U;
  assert(invoke(BH_VM_OP_MAP, &req) == K_OK && mock_pd_flags == mock_region.prot);
  assert(invoke(BH_VM_OP_UNMAP, &req) == K_OK);

  test_space_lifecycle();
  test_a_lent_space();

  puts("VM capability fail-closed and lifecycle contract passed");
  return 0;
}
