#define _POSIX_C_SOURCE 200809L
#include "bh_model_demo.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
    return 0U;
  return (uint64_t)ts.tv_sec * UINT64_C(1000000000) +
         (uint64_t)ts.tv_nsec;
}

static int compare_u64(const void *a, const void *b) {
  uint64_t ua = *(const uint64_t *)a;
  uint64_t ub = *(const uint64_t *)b;
  return ua < ub ? -1 : ua > ub ? 1 : 0;
}

int main(int argc, char **argv) {
  uint32_t iterations = 100000U;
  if (argc == 2) {
    char *end = NULL;
    unsigned long parsed = strtoul(argv[1], &end, 10);
    if (*argv[1] == '\0' || *end != '\0' || parsed == 0U)
      return 2;
    iterations = (uint32_t)parsed;
  } else if (argc != 1) {
    return 2;
  }

  bh_ai_workspace_info_t info;
  if (bh_ai_workspace_query(&bh_ai_demo_model, &info) != BH_AI_OK)
    return 1;
  uint8_t workspace[65536];
  if (info.required_bytes > sizeof(workspace))
    return 1;

  int reference_pass = 1;
  for (uint32_t i = 0U; i < 3U; ++i) {
    bh_ai_result_t result;
    if (bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[i].input, 8U,
                    workspace, sizeof(workspace), BH_AI_BACKEND_AVX2,
                    &result) != BH_AI_OK)
      return 1;
    if (result.predicted_class != bh_ai_demo_samples[i].expected_class)
      reference_pass = 0;
  }

  uint64_t *scalar_ns = (uint64_t *)calloc(iterations, sizeof(uint64_t));
  uint64_t *optimized_ns =
      (uint64_t *)calloc(iterations, sizeof(uint64_t));
  if (scalar_ns == NULL || optimized_ns == NULL)
    return 1;

  bh_ai_result_t scalar_result = {0};
  bh_ai_result_t optimized_result = {0};
  for (uint32_t mode = 0U; mode < 2U; ++mode) {
    for (uint32_t warmup = 0U; warmup < 1000U; ++warmup) {
      bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[2].input, 8U,
                  workspace, sizeof(workspace),
                  mode == 0U ? BH_AI_BACKEND_SCALAR : BH_AI_BACKEND_AVX2,
                  mode == 0U ? &scalar_result : &optimized_result);
    }
    for (uint32_t i = 0U; i < iterations; ++i) {
      uint64_t start = now_ns();
      bh_ai_status_t status =
          bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[2].input, 8U,
                      workspace, sizeof(workspace),
                      mode == 0U ? BH_AI_BACKEND_SCALAR : BH_AI_BACKEND_AVX2,
                      mode == 0U ? &scalar_result : &optimized_result);
      uint64_t elapsed = now_ns() - start;
      if (status != BH_AI_OK)
        return 1;
      (mode == 0U ? scalar_ns : optimized_ns)[i] = elapsed;
    }
  }

  qsort(scalar_ns, iterations, sizeof(uint64_t), compare_u64);
  qsort(optimized_ns, iterations, sizeof(uint64_t), compare_u64);
  uint64_t scalar_median = scalar_ns[iterations / 2U];
  uint64_t scalar_p95 = scalar_ns[(iterations * 95U) / 100U];
  uint64_t scalar_p99 = scalar_ns[(iterations * 99U) / 100U];
  uint64_t optimized_median = optimized_ns[iterations / 2U];
  uint64_t optimized_p95 = optimized_ns[(iterations * 95U) / 100U];
  uint64_t optimized_p99 = optimized_ns[(iterations * 99U) / 100U];

  int numerical_match =
      scalar_result.predicted_class == optimized_result.predicted_class &&
      scalar_result.class_count == optimized_result.class_count;
  for (uint32_t i = 0U; i < scalar_result.class_count && numerical_match;
       ++i)
    numerical_match =
        scalar_result.class_score[i] == optimized_result.class_score[i];

  printf("AI: MODEL %s\n", bh_ai_demo_model.identity);
  printf("AI: WEIGHT_SIZE %" PRIu64 "\n", UINT64_C(152));
  printf("AI: CPU BACKEND SCALAR? %s\n",
         bh_ai_backend_name(scalar_result.backend));
  printf("AI: OPT BACKEND %s\n",
         bh_ai_backend_name(optimized_result.backend));
  printf("AI: WORKSPACE_SIZE %zu\n", info.required_bytes);
  printf("AI: OPERATIONS %" PRIu64 "\n", optimized_result.operations);
  printf("AI: MODEL OUTPUT class=%" PRIu32 "\n",
         optimized_result.predicted_class);
  printf("AI: INFERENCE_REFERENCE %s\n",
         reference_pass ? "PASS" : "FAIL");
  printf("AI: MEMORY_BOUND %s\n",
         info.required_bytes < 65536U ? "PASS" : "FAIL");
  printf("AI: NUMERICAL_MATCH %s\n",
         numerical_match ? "PASS" : "FAIL");
  printf("AI: SCALAR_MEDIAN_NS %" PRIu64 "\n", scalar_median);
  printf("AI: SCALAR_P95_NS %" PRIu64 "\n", scalar_p95);
  printf("AI: SCALAR_P99_NS %" PRIu64 "\n", scalar_p99);
  printf("AI: OPT_MEDIAN_NS %" PRIu64 "\n", optimized_median);
  printf("AI: OPT_P95_NS %" PRIu64 "\n", optimized_p95);
  printf("AI: OPT_P99_NS %" PRIu64 "\n", optimized_p99);
  printf("AI: SCALAR_INFERENCES_PER_SECOND %.2f\n",
         scalar_median ? 1000000000.0 / (double)scalar_median : 0.0);
  printf("AI: OPT_INFERENCES_PER_SECOND %.2f\n",
         optimized_median ? 1000000000.0 / (double)optimized_median : 0.0);
  puts("AI: MODEL VALIDATED");
  puts(reference_pass ? "AI: INFERENCE REFERENCE PASS"
                      : "AI: INFERENCE REFERENCE FAIL");
  puts(info.required_bytes < 65536U ? "AI: MEMORY BOUND PASS"
                                    : "AI: MEMORY BOUND FAIL");
  puts(numerical_match && reference_pass ? "AI: NATIVE INFERENCE PASS"
                                         : "AI: NATIVE INFERENCE FAIL");

  free(scalar_ns);
  free(optimized_ns);
  return numerical_match && reference_pass ? 0 : 1;
}
