#include "console/console_core.h"
#include "hal/hal.h"
#include "lib/base/string.h"
#include "mm/hmem.h"
#include "mm/mem_account.h"
#include "slab.h"
#include "time/ktime.h"

#include <stdint.h>

#define BENCH_SIZE (64U * 1024U)
#define BENCH_ITERATIONS 100U
#define BENCH_HANDOFFS 3U
#define KPRINT(s) console_write_raw((s), string_length(s))

static void print_u64(uint64_t value) {
  char digits[21];
  uint32_t used = 0U;
  do {
    digits[used++] = (char)('0' + value % 10U);
    value /= 10U;
  } while (value != 0U);
  while (used != 0U)
    console_write_raw(&digits[--used], 1U);
}

static uint64_t checksum(const uint8_t *data, uint32_t size) {
  uint64_t hash = UINT64_C(1469598103934665603);
  for (uint32_t i = 0U; i < size; ++i) {
    hash ^= data[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static void emit(const char *key, uint64_t value) {
  KPRINT("BH_BENCH:");
  KPRINT(key);
  KPRINT("=");
  print_u64(value);
  KPRINT("\n");
}

static bool run_hmem_quota_check(void) {
  bharat_hmem_desc_v1_t desc = {
      .version = BH_HMEM_DESC_VERSION_1,
      .struct_size = sizeof(bharat_hmem_desc_v1_t),
      .size = BENCH_SIZE,
      .alignment = 64U,
      .usage_flags = BH_HMEM_USAGE_CPU_READ | BH_HMEM_USAGE_CPU_WRITE,
      .property_flags = BH_HMEM_PROP_CPU_COHERENT,
      .preferred_domain = BH_HMEM_DOMAIN_SYSTEM,
  };
  const size_t metadata = sizeof(bh_hmem_t) + sizeof(vm_object_t);
  const size_t charge = BENCH_SIZE + metadata;
  mem_account_t *first_account = mem_account_create(charge);
  mem_account_t *second_account = mem_account_create(charge);
  bh_hmem_t *first = NULL;
  bh_hmem_t *second = NULL;
  bh_hmem_t *independent = NULL;
  const uint64_t rights =
      BH_HMEM_RIGHT_READ | BH_HMEM_RIGHT_WRITE | BH_HMEM_RIGHT_MAP_CPU;
  bool passed = false;

  if (first_account == NULL || second_account == NULL) goto cleanup;
  emit("HMEM_METADATA_BYTES", metadata);
  emit("QUOTA_LIMIT_BYTES", charge);
  emit("QUOTA_BEFORE_BYTES", first_account->used);
  if (bh_hmem_create_object(&desc, rights, hal_cpu_get_id(), first_account,
                            &first) != K_OK) {
    goto cleanup;
  }
  emit("QUOTA_AFTER_ALLOC_BYTES", first_account->used);
  if (first_account->used != charge ||
      bh_hmem_create_object(&desc, rights, hal_cpu_get_id(), first_account,
                            &second) != K_ERR_QUOTA_EXCEEDED ||
      bh_hmem_create_object(&desc, rights, hal_cpu_get_id(), second_account,
                            &independent) != K_OK) {
    goto cleanup;
  }
  emit("QUOTA_SECOND_ALLOC_REJECTED", second == NULL);
  emit("QUOTA_INDEPENDENT_ACCOUNT", second_account->used == charge);
  if (bh_hmem_destroy_object(first) != K_OK) goto cleanup;
  first = NULL;
  if (bh_hmem_destroy_object(independent) != K_OK) goto cleanup;
  independent = NULL;
  emit("QUOTA_AFTER_RELEASE_BYTES", first_account->used);
  emit("QUOTA_SECOND_ACCOUNT_AFTER_RELEASE_BYTES", second_account->used);
  passed = first_account->used == 0U && second_account->used == 0U;

cleanup:
  if (first != NULL) (void)bh_hmem_destroy_object(first);
  if (second != NULL) (void)bh_hmem_destroy_object(second);
  if (independent != NULL) (void)bh_hmem_destroy_object(independent);
  mem_account_put(first_account);
  mem_account_put(second_account);
  KPRINT(passed ? "BH_BENCH:HMEM_QUOTA=PASS\n"
                : "BH_BENCH:HMEM_QUOTA=FAIL\n");
  return passed;
}

/* Counters are local and deterministic; production HMEM hot paths remain
 * uninstrumented. The benchmark executes on the boot core with no sharing. */
void bh_hmem_benchmark_run(void) {
  uint8_t *buffers[BENCH_HANDOFFS + 1U] = {0};
  uint64_t baseline_hash = 0U;
  uint64_t hmem_hash = 0U;
  bharat_hmem_handle_t handle = 0U;
  uintptr_t mapped = 0U;
  bharat_hmem_desc_v1_t desc = {
      .version = BH_HMEM_DESC_VERSION_1,
      .struct_size = sizeof(bharat_hmem_desc_v1_t),
      .size = BENCH_SIZE,
      .alignment = 64U,
      .usage_flags = BH_HMEM_USAGE_CPU_READ | BH_HMEM_USAGE_CPU_WRITE,
      .property_flags = BH_HMEM_PROP_CPU_COHERENT,
      .preferred_domain = BH_HMEM_DOMAIN_SYSTEM,
  };
  const uint64_t rights =
      BH_HMEM_RIGHT_READ | BH_HMEM_RIGHT_WRITE | BH_HMEM_RIGHT_MAP_CPU;

  KPRINT("BH_BENCH:START\nBH_BENCH:TEST=PIPELINE_64K\n");
  emit("ITERATIONS", BENCH_ITERATIONS);
  if (!run_hmem_quota_check()) goto failed;
  for (uint32_t b = 0U; b <= BENCH_HANDOFFS; ++b) {
    buffers[b] = kmem_aligned_alloc(64U, BENCH_SIZE);
    if (buffers[b] == NULL)
      goto failed;
  }
  for (uint32_t iteration = 0U; iteration < BENCH_ITERATIONS; ++iteration) {
    for (uint32_t i = 0U; i < BENCH_SIZE; ++i)
      buffers[0][i] = (uint8_t)(i + iteration);
    for (uint32_t stage = 0U; stage < BENCH_HANDOFFS; ++stage)
      memcpy(buffers[stage + 1U], buffers[stage], BENCH_SIZE);
    baseline_hash ^= checksum(buffers[BENCH_HANDOFFS], BENCH_SIZE);
  }
  for (uint32_t b = 0U; b <= BENCH_HANDOFFS; ++b) {
    kmem_aligned_free(buffers[b]);
    buffers[b] = NULL;
  }
  uint64_t t0, t1;
  uint64_t create_ns = 0U, map_ns = 0U, unmap_ns = 0U, destroy_ns = 0U;

  t0 = bh_ktime_now();
  if (bh_hmem_create(&desc, rights, &handle) != K_OK)
    goto failed;
  t1 = bh_ktime_now();
  create_ns = (t1 >= t0) ? (t1 - t0) : 0U;

  t0 = bh_ktime_now();
  if (bh_hmem_map_cpu(handle, BH_HMEM_ACCESS_READ | BH_HMEM_ACCESS_WRITE,
                      &mapped) != K_OK)
    goto failed;
  t1 = bh_ktime_now();
  map_ns = (t1 >= t0) ? (t1 - t0) : 0U;

  for (uint32_t iteration = 0U; iteration < BENCH_ITERATIONS; ++iteration) {
    uint8_t *data = (uint8_t *)mapped;
    for (uint32_t i = 0U; i < BENCH_SIZE; ++i)
      data[i] = (uint8_t)(i + iteration);
    hmem_hash ^= checksum(data, BENCH_SIZE);
  }

  t0 = bh_ktime_now();
  if (bh_hmem_unmap_cpu(handle) != K_OK)
    goto failed;
  t1 = bh_ktime_now();
  unmap_ns = (t1 >= t0) ? (t1 - t0) : 0U;

  t0 = bh_ktime_now();
  if (bh_hmem_destroy(handle) != K_OK)
    goto failed;
  t1 = bh_ktime_now();
  destroy_ns = (t1 >= t0) ? (t1 - t0) : 0U;

  emit("BASELINE_COPIES", BENCH_ITERATIONS * BENCH_HANDOFFS);
  emit("HMEM_COPIES", 0U);
  emit("BASELINE_BYTES_COPIED",
       (uint64_t)BENCH_SIZE * BENCH_ITERATIONS * BENCH_HANDOFFS);
  emit("HMEM_BYTES_COPIED", 0U);
  emit("BASELINE_ALLOCS", BENCH_HANDOFFS + 1U);
  emit("HMEM_OBJECTS", 1U);
  emit("HMEM_MAPS", 1U);
  emit("HMEM_UNMAPS", 1U);
  emit("HMEM_CREATE_NS", create_ns);
  emit("HMEM_MAP_NS", map_ns);
  emit("HMEM_UNMAP_NS", unmap_ns);
  emit("HMEM_DESTROY_NS", destroy_ns);
  emit("BASELINE_CHECKSUM", baseline_hash);
  emit("HMEM_CHECKSUM", hmem_hash);
  KPRINT(baseline_hash == hmem_hash ? "BH_BENCH:RESULT=PASS\n"
                                    : "BH_BENCH:RESULT=FAIL\n");
  KPRINT("BH_BENCH:COMPLETE\n");
  return;
failed:
  for (uint32_t b = 0U; b <= BENCH_HANDOFFS; ++b)
    if (buffers[b] != NULL)
      kmem_aligned_free(buffers[b]);
  KPRINT("BH_BENCH:RESULT=FAIL\nBH_BENCH:COMPLETE\n");
}
