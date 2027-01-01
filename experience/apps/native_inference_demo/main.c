#ifndef BHARAT_NATIVE_AI_DEMO
#define _POSIX_C_SOURCE 200809L /* before the first header, or it has no effect */
#endif
#include "bh_model_demo.h"
#include "bh_model_format.h"
#include "packed_models.h"

#include <inttypes.h>
#include <stdio.h>

#ifdef BHARAT_NATIVE_AI_DEMO
#include <bharat/runtime/runtime.h>

int main(void) {
  (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0);
  puts("BH_AI_RUNTIME_READY");

  static bh_ai_layer_t loaded_layers[3];
  static int32_t loaded_biases[19];
  static _Alignas(int32_t) uint8_t workspace[64];
  bh_ai_model_t model;
  bh_ai_loaded_model_info_t loaded_info;
  bh_ai_load_status_t load_status = bh_ai_model_load_v1(
      bh_ai_equipment_model_image, sizeof(bh_ai_equipment_model_image), &model,
      loaded_layers, sizeof(loaded_layers) / sizeof(loaded_layers[0]),
      loaded_biases, sizeof(loaded_biases) / sizeof(loaded_biases[0]),
      &loaded_info);
  bh_ai_workspace_info_t info;
  if (load_status != BH_AI_LOAD_OK ||
      bh_ai_workspace_query(&model, &info) != BH_AI_OK ||
      info.required_bytes != loaded_info.workspace_bytes) {
    puts("BH_AI_MODEL_VALIDATED=FAIL");
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, -1);
    return 1;
  }

  printf("BH_AI_MODEL_ID=%s\n", model.identity);
  printf("BH_AI_MODEL_BYTES=%zu\n", loaded_info.model_bytes);
  printf("BH_AI_MODEL_WEIGHTS=%zu\n", loaded_info.weight_bytes);
  printf("BH_AI_MODEL_BIASES=%zu\n", loaded_info.bias_bytes);
  printf("BH_AI_MODEL_DESCRIPTORS=%zu\n", loaded_info.descriptor_bytes);
  bh_ai_result_t result = {0};
  int reference_pass = 1;
  for (uint32_t i = 0U; i < 3U; ++i) {
    if (bh_ai_infer(&model, bh_ai_demo_samples[i].input, 8U,
                    workspace, sizeof(workspace), BH_AI_BACKEND_AUTO,
                    &result) != BH_AI_OK) {
      reference_pass = 0;
      break;
    }
    if (result.predicted_class != bh_ai_demo_samples[i].expected_class)
      reference_pass = 0;
  }

  if (reference_pass) {
    uint64_t start_ns = 0U;
    uint64_t finish_ns = 0U;
    bool timed = bharat_runtime_now_ns(&start_ns) == 0;
    for (uint32_t i = 0U; i < 1000U && reference_pass; ++i) {
      if (bh_ai_infer(&model, bh_ai_demo_samples[2].input, 8U, workspace,
                      sizeof(workspace), BH_AI_BACKEND_AUTO, &result) !=
              BH_AI_OK ||
          result.predicted_class != bh_ai_demo_samples[2].expected_class)
        reference_pass = 0;
    }
    if (timed)
      timed = bharat_runtime_now_ns(&finish_ns) == 0 &&
              finish_ns >= start_ns;
    if (timed) {
      uint64_t elapsed_ns = finish_ns - start_ns;
      printf("BH_AI_QEMU_BATCH_INFERENCES=1000\n");
      printf("BH_AI_QEMU_BATCH_TOTAL_NS=%" PRIu64 "\n", elapsed_ns);
      printf("BH_AI_QEMU_AVERAGE_NS=%" PRIu64 "\n",
             elapsed_ns / UINT64_C(1000));
    } else {
      puts("BH_AI_QEMU_TIMING=UNAVAILABLE");
    }
  }

  printf("BH_AI_MODEL_VALIDATED=%s\n",
         reference_pass ? "PASS" : "FAIL");
  printf("BH_AI_BACKEND_SELECTED=%s\n", bh_ai_backend_name(result.backend));
  printf("BH_AI_INFERENCE_WORKSPACE=%zu\n", info.required_bytes);
  printf("BH_AI_INFERENCE_OPERATIONS=%" PRIu64 "\n", result.operations);
  printf("BH_AI_INFERENCE_CLASS=%" PRIu32 "\n", result.predicted_class);
  puts(reference_pass ? "BH_AI_INFERENCE_PASS"
                      : "BH_AI_INFERENCE_FAIL");
  puts(reference_pass ? "BH_AI_DEMO_COMPLETE" : "BH_AI_DEMO_FAIL");
  (void)bharat_bootstrap_report(
      reference_pass ? BH_BOOTSTRAP_EVENT_READY : BH_BOOTSTRAP_EVENT_FAILED,
      reference_pass ? 0 : -1);
  return reference_pass ? 0 : 1;
}

#else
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
  static _Alignas(int32_t) uint8_t workspace[65536];
  if (info.required_bytes > sizeof(workspace))
    return 1;

  int reference_pass = 1;
  bh_ai_result_t scalar_result = {0};
  bh_ai_result_t forced_result = {0};
  bh_ai_result_t auto_result = {0};
  for (uint32_t i = 0U; i < 3U; ++i) {
    bh_ai_result_t result;
    if (bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[i].input, 8U,
                    workspace, sizeof(workspace), BH_AI_BACKEND_AUTO,
                    &result) != BH_AI_OK)
      return 1;
    if (result.predicted_class != bh_ai_demo_samples[i].expected_class)
      reference_pass = 0;
  }

  uint64_t *scalar_ns = (uint64_t *)calloc(iterations, sizeof(uint64_t));
  uint64_t *forced_ns = (uint64_t *)calloc(iterations, sizeof(uint64_t));
  uint64_t *auto_ns = (uint64_t *)calloc(iterations, sizeof(uint64_t));
  if (scalar_ns == NULL || forced_ns == NULL || auto_ns == NULL)
    return 1;

  bh_ai_backend_t forced =
#if defined(__x86_64__) || defined(_M_X64)
      BH_AI_BACKEND_AVX2;
#elif defined(__aarch64__) || defined(_M_ARM64)
      BH_AI_BACKEND_NEON;
#else
      BH_AI_BACKEND_SCALAR;
#endif
  for (uint32_t mode = 0U; mode < 3U; ++mode) {
    bh_ai_backend_t backend =
        mode == 0U ? BH_AI_BACKEND_SCALAR
                   : mode == 1U ? forced
                                : BH_AI_BACKEND_AUTO;
    bh_ai_result_t *result =
        mode == 0U ? &scalar_result
                   : mode == 1U ? &forced_result
                                : &auto_result;
    for (uint32_t warmup = 0U; warmup < 1000U; ++warmup)
      bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[2].input, 8U,
                  workspace, sizeof(workspace), backend, result);
    for (uint32_t i = 0U; i < iterations; ++i) {
      uint64_t start = now_ns();
      bh_ai_status_t status =
          bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[2].input, 8U,
                      workspace, sizeof(workspace), backend, result);
      uint64_t elapsed = now_ns() - start;
      if (status != BH_AI_OK)
        return 1;
      (mode == 0U ? scalar_ns : mode == 1U ? forced_ns : auto_ns)[i] =
          elapsed;
    }
  }

  qsort(scalar_ns, iterations, sizeof(uint64_t), compare_u64);
  qsort(forced_ns, iterations, sizeof(uint64_t), compare_u64);
  qsort(auto_ns, iterations, sizeof(uint64_t), compare_u64);
  uint64_t scalar_median = scalar_ns[iterations / 2U];
  uint64_t forced_median = forced_ns[iterations / 2U];
  uint64_t auto_median = auto_ns[iterations / 2U];
  uint64_t scalar_p95 = scalar_ns[(iterations * 95U) / 100U];
  uint64_t forced_p95 = forced_ns[(iterations * 95U) / 100U];
  uint64_t auto_p95 = auto_ns[(iterations * 95U) / 100U];
  uint64_t scalar_p99 = scalar_ns[(iterations * 99U) / 100U];
  uint64_t forced_p99 = forced_ns[(iterations * 99U) / 100U];
  uint64_t auto_p99 = auto_ns[(iterations * 99U) / 100U];

  int numerical_match =
      scalar_result.predicted_class == forced_result.predicted_class &&
      scalar_result.predicted_class == auto_result.predicted_class &&
      scalar_result.class_count == forced_result.class_count &&
      scalar_result.class_count == auto_result.class_count;
  for (uint32_t i = 0U; i < scalar_result.class_count && numerical_match;
       ++i)
    numerical_match =
        scalar_result.class_score[i] == forced_result.class_score[i] &&
        scalar_result.class_score[i] == auto_result.class_score[i];

  printf("BH_AI_RUNTIME_READY\n");
  printf("BH_AI_MODEL_VALIDATED=%s\n",
         reference_pass ? "PASS" : "FAIL");
  printf("BH_AI_BACKEND_SCALAR_MEDIAN_NS=%" PRIu64 "\n", scalar_median);
  printf("BH_AI_BACKEND_SCALAR_P95_NS=%" PRIu64 "\n", scalar_p95);
  printf("BH_AI_BACKEND_SCALAR_P99_NS=%" PRIu64 "\n", scalar_p99);
  printf("BH_AI_BACKEND_FORCED_MEDIAN_NS=%" PRIu64 "\n", forced_median);
  printf("BH_AI_BACKEND_FORCED_P95_NS=%" PRIu64 "\n", forced_p95);
  printf("BH_AI_BACKEND_FORCED_P99_NS=%" PRIu64 "\n", forced_p99);
  printf("BH_AI_BACKEND_AUTO_MEDIAN_NS=%" PRIu64 "\n", auto_median);
  printf("BH_AI_BACKEND_AUTO_P95_NS=%" PRIu64 "\n", auto_p95);
  printf("BH_AI_BACKEND_AUTO_P99_NS=%" PRIu64 "\n", auto_p99);
  printf("BH_AI_BACKEND_SELECTED=%s\n",
         bh_ai_backend_name(auto_result.backend));
  printf("BH_AI_WORKSPACE=%zu\n", info.required_bytes);
  printf("BH_AI_MODEL_WEIGHTS=%u\n", UINT32_C(152));
  printf("BH_AI_NUMERICAL_MATCH=%s\n",
         numerical_match ? "PASS" : "FAIL");
  puts(numerical_match && reference_pass ? "BH_AI_INFERENCE_PASS"
                                         : "BH_AI_INFERENCE_FAIL");
  puts(numerical_match && reference_pass ? "BH_AI_DEMO_COMPLETE"
                                         : "BH_AI_DEMO_FAIL");

  free(scalar_ns);
  free(forced_ns);
  free(auto_ns);
  return numerical_match && reference_pass ? 0 : 1;
}
#endif
