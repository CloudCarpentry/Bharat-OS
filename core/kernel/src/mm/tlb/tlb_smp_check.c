#include "bharat/cpu_local.h"
#include "hal/hal_pt.h"
#include "mm.h"
#include "mm/physmap.h"
#include "mm/tlb.h"
#include "mm/tlb_smp_check.h"
#include "sched/sched.h"

/*
 * Boot-time proof that removing a kernel mapping reaches every online CPU. The
 * CPUs take turns replacing a few pages at one address while all of them hold
 * the old translation. A CPU that still reads the old page has a stale TLB.
 */
#if UINTPTR_MAX > UINT32_MAX

#define TLB_CHECK_PAGES 4U
#define TLB_CHECK_ROUNDS 24U
#define TLB_CHECK_MAX_POLLS 2000U
#define TLB_CHECK_LEN ((size_t)TLB_CHECK_PAGES * PAGE_SIZE)
/* 64 GiB above the start of the kernel half, where nothing else is mapped. */
#define TLB_CHECK_VA (g_kernel_virt_offset + 0x1000000000ULL)

extern address_space_t kernel_space;
extern const virt_addr_t g_kernel_virt_offset;

static phys_addr_t g_frames[2][TLB_CHECK_PAGES];
static uint32_t g_round; /* newest round whose mapping is in place */
static uint32_t g_seen[MAX_CPUS];
static uint32_t g_errors;

static uint32_t tag_for(uint32_t set, uint32_t page) {
  return 0xB4A70000U | (set << 8) | page;
}

static bool wait_for(const uint32_t *value, uint32_t round) {
  for (uint32_t i = 0; i < TLB_CHECK_MAX_POLLS; ++i) {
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

static bool wait_for_all(uint32_t online, uint32_t round) {
  for (uint32_t cpu = 0; cpu < online; ++cpu) {
    if (!wait_for(&g_seen[cpu], round)) {
      return false;
    }
  }
  return true;
}

static bool alloc_frames(void) {
  for (uint32_t set = 0; set < 2U; ++set) {
    for (uint32_t page = 0; page < TLB_CHECK_PAGES; ++page) {
      phys_addr_t frame = mm_alloc_page(NUMA_NODE_ANY);
      if (frame == 0U) {
        return false;
      }
      g_frames[set][page] = frame;
      *(volatile uint32_t *)physmap_phys_to_virt(frame) = tag_for(set, page);
    }
  }
  return true;
}

static bool map_set(uint32_t set) {
  for (uint32_t page = 0; page < TLB_CHECK_PAGES; ++page) {
    if (hal_pt_map_range(kernel_space.root_pt, TLB_CHECK_VA + page * PAGE_SIZE,
                         g_frames[set][page], PAGE_SIZE,
                         HAL_PT_FLAG_READ | HAL_PT_FLAG_WRITE) != 0) {
      return false;
    }
  }
  return true;
}

static bool unmap_all(void) {
  return hal_pt_unmap_range(kernel_space.root_pt, TLB_CHECK_VA, TLB_CHECK_LEN) == 0 &&
         tlb_invalidate_all(&kernel_space, TLB_CHECK_VA, TLB_CHECK_LEN,
                            TLB_INV_RANGE) == 0;
}

static bool start_round(uint32_t round, uint32_t online) {
  if (round == 1U) {
    return alloc_frames() && map_set(round & 1U);
  }
  return wait_for_all(online, round - 1U) && unmap_all() && map_set(round & 1U);
}

static bool reads_current_pages(uint32_t round) {
  for (uint32_t page = 0; page < TLB_CHECK_PAGES; ++page) {
    const volatile uint32_t *va =
        (const volatile uint32_t *)(uintptr_t)(TLB_CHECK_VA + page * PAGE_SIZE);
    if (*va != tag_for(round & 1U, page)) {
      return false;
    }
  }
  return true;
}

bool tlb_smp_check_run(uint32_t core, uint32_t online) {
  for (uint32_t round = 1; round <= TLB_CHECK_ROUNDS; ++round) {
    if (round % online == core) {
      if (!start_round(round, online)) {
        __atomic_fetch_add(&g_errors, 1U, __ATOMIC_RELEASE);
        return false;
      }
      __atomic_store_n(&g_round, round, __ATOMIC_RELEASE);
    }
    if (!wait_for(&g_round, round)) {
      return false;
    }
    if (!reads_current_pages(round)) {
      __atomic_fetch_add(&g_errors, 1U, __ATOMIC_RELEASE);
      return false;
    }
    __atomic_store_n(&g_seen[core], round, __ATOMIC_RELEASE);
  }

  if (core != 0U) {
    return true;
  }
  if (!wait_for_all(online, TLB_CHECK_ROUNDS) || !unmap_all()) {
    return false;
  }
  for (uint32_t set = 0; set < 2U; ++set) {
    for (uint32_t page = 0; page < TLB_CHECK_PAGES; ++page) {
      mm_free_page(g_frames[set][page]);
    }
  }
  return true;
}

#else

bool tlb_smp_check_run(uint32_t core, uint32_t online) {
  (void)core;
  (void)online;
  return false; /* not implemented for 32-bit address layouts, so not proven */
}

#endif
