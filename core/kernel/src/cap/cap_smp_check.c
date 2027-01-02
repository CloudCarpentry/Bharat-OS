#include "cap_internal.h"
#include "capability/cap_smp_check.h"
#include "hal/hal_pt.h"
#include "ipc_endpoint.h"
#include "mm/physmap.h"
#include "mm/vm_memory_cap.h"
#include "sched/sched.h"

/*
 * Boot-time proof that a capability can be shared with every online CPU and that a
 * revoke takes it away from all of them. The CPUs take turns owning the original.
 * Each of the others shares its copy again, on its own CPU and with the next one,
 * so the owner has to follow shares it did not make. One of them revokes its own
 * copy at the same moment, so two revokes overlap.
 * Every CPU also maps the page it was given. The mappings must work until the revoke
 * and be gone from the kernel page table after it.
 * In more rounds the other CPUs use working copies, as system calls do that run away from
 * the home CPU of their program, and take what the owner offered with a message. They ask all
 * the time if what they took names the same object as a capability that they keep.
 */
#define CAP_CHECK_ROUNDS 24U
#define CAP_CHECK_ALL_ROUNDS (CAP_CHECK_ROUNDS + 16U) /* with those of run_copy_round() */
#define CAP_CHECK_MAX_POLLS 2000U
#define CAP_CHECK_TAG 0xCA900000U
#define CAP_CHECK_RIGHTS (CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_MAP)

static capability_table_t *g_tables[MAX_CPUS];
static phys_addr_t g_page[MAX_CPUS]; /* what this CPU gives away when it is the owner */
static uint32_t g_copy[MAX_CPUS];
static uint32_t g_receive[MAX_CPUS]; /* to the same endpoint, and not derived from the other */
static bh_cap_locator_t g_sent; /* the owner's capability, and its offer to each CPU */
static bh_cap_offer_t g_offer[MAX_CPUS];
static uint32_t g_ready[MAX_CPUS];  /* this CPU's table exists */
static uint32_t g_shared[MAX_CPUS]; /* newest round in which this CPU shared onwards */
static uint32_t g_clean[MAX_CPUS];  /* newest round this CPU found fully revoked */
static uint32_t g_given;            /* newest round whose copies are handed out */
static uint32_t g_revoked;          /* newest round whose original is revoked */
static uint32_t g_errors;

static bool fail(void) {
  __atomic_fetch_add(&g_errors, 1U, __ATOMIC_RELEASE);
  return false;
}

static void publish(uint32_t *value, uint32_t round) {
  __atomic_store_n(value, round, __ATOMIC_RELEASE);
}

static bool wait_for(const uint32_t *value, uint32_t round) {
  for (uint32_t i = 0; i < CAP_CHECK_MAX_POLLS; ++i) {
    if (__atomic_load_n(value, __ATOMIC_ACQUIRE) >= round) {
      return true;
    }
    if (__atomic_load_n(&g_errors, __ATOMIC_ACQUIRE) != 0U) {
      return false;
    }
    sched_sleep(1U);
  }
  return false;
}

static bool wait_for_all(const uint32_t *values, uint32_t online, uint32_t round,
                         uint32_t except) {
  for (uint32_t cpu = 0; cpu < online; ++cpu) {
    if (cpu != except && !wait_for(&values[cpu], round)) {
      return false;
    }
  }
  return true;
}

/* A CPU that stays in kernel code for long answers late, which is not an error here. Nor is
 * it if an emulator does not run that CPU for a while. */
static bool share(capability_table_t *from, capability_table_t *to, uint32_t cap,
                  cap_rights_mask_t rights, uint32_t *out_cap) {
  const uint64_t end = sched_get_ticks() + CAP_CHECK_MAX_POLLS;
  int rc = cap_table_delegate(from, to, cap, rights, out_cap);
  while ((rc == K_ERR_TIMEOUT || rc == K_ERR_NO_RESOURCES) && sched_get_ticks() < end) {
    /* The kernel keeps a few requests without an answer and has no room for more. The
     * monitor thread asks again about them, but it is the one that runs this check. */
    if (rc == K_ERR_NO_RESOURCES) {
      cap_remote_retry();
    }
    sched_sleep(1U);
    rc = cap_table_delegate(from, to, cap, rights, out_cap);
  }
  return rc == 0;
}

static int revoke(capability_table_t *table, uint32_t cap) {
  const uint64_t end = sched_get_ticks() + CAP_CHECK_MAX_POLLS;
  int rc = cap_table_revoke(table, cap);
  while (rc == K_ERR_TIMEOUT && sched_get_ticks() < end) {
    sched_sleep(1U);
    rc = cap_table_revoke(table, cap);
  }
  return rc;
}

static bool usable(capability_table_t *table, uint32_t cap) {
  return cap_table_lookup(table, cap, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP, NULL) == 0;
}

#if UINTPTR_MAX > UINT32_MAX
/* Next to the pages of tlb_smp_check.c, where nothing else is mapped */
#define CAP_CHECK_VA(cpu) (g_kernel_virt_offset + 0x1000200000ULL + (cpu) * PAGE_SIZE)
extern const virt_addr_t g_kernel_virt_offset;

static bool map_copy(uint32_t core, uint32_t cap, uint32_t owner) {
  return vm_memory_cap_map_page(g_tables[core], cap, &kernel_space, CAP_CHECK_VA(core),
                                PAGE_FLAG_KERNEL) == K_OK &&
         *(const volatile uint32_t *)CAP_CHECK_VA(core) == CAP_CHECK_TAG + owner;
}

static bool all_unmapped(uint32_t online) {
  for (uint32_t cpu = 0; cpu < online; ++cpu) {
    phys_addr_t page;
    size_t size;
    uint32_t flags;
    if (hal_pt_query_mapping(kernel_space.root_pt, CAP_CHECK_VA(cpu), &page, &size,
                             &flags) == 0) {
      return false;
    }
  }
  return true;
}
#else
/* No free address range is known for 32-bit layouts: checks the capabilities only */
static bool map_copy(uint32_t core, uint32_t cap, uint32_t owner) {
  (void)core;
  (void)cap;
  (void)owner;
  return true;
}

static bool all_unmapped(uint32_t online) {
  (void)online;
  return true;
}
#endif

static uint32_t entries_in_use(capability_table_t *table) {
  uint32_t count = 0;
  spin_lock(&table->lock);
  for (uint32_t i = 0; i < cap_table_slots(table); ++i) {
    count += cap_table_entry(table, i)->in_use != 0U ? 1U : 0U;
  }
  spin_unlock(&table->lock);
  return count;
}

/* The owner maps first, on its own: that creates the page table which the others then
 * fill at the same time. */
static bool hand_out(uint32_t core, uint32_t online, uint32_t *out_root) {
  if (cap_table_grant(g_tables[core], CAP_TYPE_MEMORY, g_page[core], CAP_CHECK_RIGHTS,
                      out_root) != 0 ||
      !map_copy(core, *out_root, core)) {
    return false;
  }
  for (uint32_t cpu = 0; cpu < online; ++cpu) {
    if (cpu != core && !share(g_tables[core], g_tables[cpu], *out_root, CAP_CHECK_RIGHTS, &g_copy[cpu])) {
      return false;
    }
  }
  return true;
}

static bool share_onwards(uint32_t core, uint32_t online, uint32_t owner,
                          capability_table_t *second) {
  uint32_t local;
  uint32_t remote;
  return usable(g_tables[core], g_copy[core]) && map_copy(core, g_copy[core], owner) &&
         share(g_tables[core], second, g_copy[core], CAP_CHECK_RIGHTS, &local) && usable(second, local) &&
         share(second, g_tables[(core + 1U) % online], local, CAP_CHECK_RIGHTS, &remote);
}

static bool run_round(uint32_t core, uint32_t online, uint32_t round,
                      capability_table_t *second) {
  uint32_t owner = round % online;
  uint32_t root = 0;

  if (core == owner) {
    if (!wait_for_all(g_clean, online, round - 1U, online) ||
        !hand_out(core, online, &root)) {
      return false;
    }
    publish(&g_given, round);
    if (!wait_for_all(g_shared, online, round, core) || revoke(g_tables[core], root) != 0 ||
        !all_unmapped(online)) {
      return false;
    }
    publish(&g_revoked, round);
  } else {
    if (!wait_for(&g_given, round) || !share_onwards(core, online, owner, second)) {
      return false;
    }
    publish(&g_shared[core], round);
    if (core == (owner + 1U) % online) {
      int rc = wait_for_all(g_shared, online, round, owner)
                   ? revoke(g_tables[core], g_copy[core]) : K_ERR_TIMEOUT;
      if (rc != 0 && rc != CAP_REVOKE_NO_ENTRY) { /* the owner's revoke was first */
        return false;
      }
    }
  }
  return wait_for(&g_revoked, round);
}

/* One look at the owner's capability, as a system call on this CPU takes it. */
static bool use_copy(uint32_t owner, uint32_t *copies) {
  capability_table_t *table = g_tables[owner];
  uint32_t cap = g_copy[owner];
  if (cap_use_here(&table, &cap) != K_OK ||
      cap_table_lookup(table, cap, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_SEND, NULL) != 0) {
    return false;
  }
  ++*copies;
  return table != g_tables[owner];
}

/* Receives the owner's capability. False if nothing arrived. Ends it again unless it is to
 * be kept, which may find that the owner's revoke was first. */
static bool take_offer(uint32_t core, uint32_t *keep) {
  uint32_t cap = 0;
  if (bh_cap_transfer_take(&g_sent, &g_offer[core], g_tables[core], CAP_RIGHT_ENDPOINT_SEND,
                           &cap) != K_OK) {
    return false;
  }
  if (keep != NULL) {
    *keep = cap;
  }
  const int rc = keep != NULL ? 0 : cap_table_revoke(g_tables[core], cap);
  if (rc != 0 && rc != CAP_REVOKE_NO_ENTRY) {
    (void)fail();
  }
  return true;
}

/* Whether the capability that this CPU took names the endpoint that it can receive from */
static kstatus_t compare(uint32_t core, uint32_t taken) {
  const cap_same_object_request_t request = {.own_cap = g_receive[core],
      .presented_cap = taken, .required_rights = CAP_RIGHT_ENDPOINT_SEND};
  cap_type_t type;
  uint64_t object;
  return cap_same_object(g_tables[core], &request, &type, &object);
}

/* The other CPUs use working copies of an endpoint capability all the time while its owner
 * revokes it, and receive it from a message. Neither may succeed if it begins after the
 * revoke has returned, and a capability that arrived before must be gone then: the same
 * comparison says yes before the revoke and no after it. */
static bool run_copy_round(uint32_t core, uint32_t online, uint32_t round) {
  uint32_t owner = round % online;
  if (core == owner) {
    uint32_t receive;
    if (!wait_for_all(g_clean, online, round - 1U, online) ||
        ipc_endpoint_create(g_tables[core], &g_copy[core], &receive) != IPC_OK ||
        bh_cap_transfer_capture(g_tables[core], g_copy[core], CAP_RIGHT_ENDPOINT_SEND,
                                &g_sent) != K_OK) {
      return false;
    }
    for (uint32_t cpu = 0; cpu < online; ++cpu) {
      bh_cap_transfer_offer(&g_sent, CAP_RIGHT_ENDPOINT_SEND, cpu, &g_offer[cpu]);
      if (g_offer[cpu].valid != (cpu != core)) {
        return false;
      }
      if (cpu != core && !share(g_tables[core], g_tables[cpu], receive, CAP_RIGHT_ENDPOINT_RECEIVE,
                                &g_receive[cpu])) {
        return false;
      }
    }
    publish(&g_given, round);
    if (!wait_for_all(g_shared, online, round, core) || revoke(g_tables[core], g_copy[core]) != 0) {
      return false;
    }
    publish(&g_revoked, round);
    /* When nothing holds on to the endpoint any more, this ends it */
    return wait_for_all(g_clean, online, round, core) && revoke(g_tables[core], receive) == 0;
  }

  if (!wait_for(&g_given, round)) {
    return false;
  }
  uint32_t copies = 0;
  uint32_t taken = 0;
  uint32_t kept = 0;
  uint32_t matches = 0;
  const uint64_t end = sched_get_ticks() + CAP_CHECK_MAX_POLLS;
  while (sched_get_ticks() < end && __atomic_load_n(&g_errors, __ATOMIC_ACQUIRE) == 0U) {
    for (uint32_t i = 0; i < 16U; ++i) {
      const bool revoked = __atomic_load_n(&g_revoked, __ATOMIC_ACQUIRE) >= round;
      const bool used = use_copy(owner, &copies);
      const bool arrived = take_offer(core, taken == 0U ? &kept : NULL);
      taken += arrived ? 1U : 0U;
      const kstatus_t same = taken != 0U ? compare(core, kept) : K_ERR_DENIED;
      if (revoked) {
        return !used && !arrived && copies != 0U && taken != 0U && same == K_ERR_DENIED &&
               revoke(g_tables[core], g_receive[core]) == 0;
      }
      if (same != K_OK && same != K_ERR_DENIED) {
        return false;
      }
      matches += same == K_OK ? 1U : 0U;
    }
    if (copies != 0U && matches != 0U) {
      publish(&g_shared[core], round);
    }
    sched_reschedule();
  }
  return false;
}

bool cap_smp_check_run(uint32_t core, uint32_t online) {
  capability_table_t *table = cap_table_create();
  capability_table_t *second = cap_table_create();
  uint32_t bystander = 0;
  g_page[core] = mm_alloc_page(NUMA_NODE_ANY);
  if (table == NULL || second == NULL || g_page[core] == 0U ||
      cap_table_grant(table, CAP_TYPE_MEMORY, g_page[core], CAP_CHECK_RIGHTS,
                      &bystander) != 0) {
    return fail();
  }
  *(volatile uint32_t *)physmap_phys_to_virt(g_page[core]) = CAP_CHECK_TAG + core;
  g_tables[core] = table;
  publish(&g_ready[core], 1U);
  if (!wait_for_all(g_ready, online, 1U, online)) {
    return fail();
  }

  for (uint32_t round = 1; round <= CAP_CHECK_ROUNDS; ++round) {
    if (!run_round(core, online, round, second) || entries_in_use(table) != 1U ||
        entries_in_use(second) != 0U || !usable(table, bystander)) {
      return fail();
    }
    publish(&g_clean[core], round);
  }
  for (uint32_t round = CAP_CHECK_ROUNDS + 1U; round <= CAP_CHECK_ALL_ROUNDS; ++round) {
    if (!run_copy_round(core, online, round) || entries_in_use(table) != 1U) {
      return fail();
    }
    publish(&g_clean[core], round);
  }

  /* Nobody names this CPU's tables any more once every CPU has finished */
  if (!wait_for_all(g_clean, online, CAP_CHECK_ALL_ROUNDS, online)) {
    return fail();
  }
  cap_table_destroy(second);
  cap_table_destroy(table);
  mm_free_page(g_page[core]);
  return true;
}
