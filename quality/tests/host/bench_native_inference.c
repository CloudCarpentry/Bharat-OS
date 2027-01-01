#define _POSIX_C_SOURCE 200809L
#include "bh_model_demo.h"
#include "bh_model_format.h"
#include "packed_models.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static _Alignas(int32_t) uint8_t workspace[65536];
static bh_ai_layer_t loaded_layers[3];
static int32_t loaded_biases[19];

static int now_ns(uint64_t *value) {
  struct timespec time;
  if (clock_gettime(CLOCK_MONOTONIC, &time) != 0)
    return -1;
  *value = (uint64_t)time.tv_sec * UINT64_C(1000000000) +
           (uint64_t)time.tv_nsec;
  return 0;
}

static int compare_u64(const void *left, const void *right) {
  uint64_t a = *(const uint64_t *)left;
  uint64_t b = *(const uint64_t *)right;
  return a < b ? -1 : a > b ? 1 : 0;
}

static int same_scores(const bh_ai_result_t *left,
                       const bh_ai_result_t *right) {
  if (left->predicted_class != right->predicted_class ||
      left->class_count != right->class_count)
    return 0;
  for (uint32_t i = 0U; i < left->class_count; ++i)
    if (left->class_score[i] != right->class_score[i])
      return 0;
  return 1;
}

static int report_distribution(const char *label, uint64_t *samples,
                               uint32_t count) {
  qsort(samples, count, sizeof(*samples), compare_u64);
  uint64_t median = samples[count / 2U];
  uint64_t p95 = samples[(uint64_t)(count - 1U) * 95U / 100U];
  uint64_t p99 = samples[(uint64_t)(count - 1U) * 99U / 100U];
  printf("BH_AI_BENCH_%s_MEDIAN_NS=%" PRIu64 "\n", label, median);
  printf("BH_AI_BENCH_%s_P95_NS=%" PRIu64 "\n", label, p95);
  printf("BH_AI_BENCH_%s_P99_NS=%" PRIu64 "\n", label, p99);
  printf("BH_AI_BENCH_%s_INFERENCES_PER_SECOND=%.2f\n", label,
         median == 0U ? 0.0 : 1e9 / (double)median);
  return 0;
}

static int benchmark_inference(const char *model_name,
                               const bh_ai_model_t *model,
                               const int8_t *input, uint32_t iterations,
                               uint64_t *samples) {
  static const char *const labels[] = {"SCALAR", "FORCED", "AUTO"};
  const bh_ai_backend_t backends[] = {
      BH_AI_BACKEND_SCALAR,
#if defined(__x86_64__) || defined(_M_X64)
      BH_AI_BACKEND_AVX2,
#elif defined(__aarch64__) || defined(_M_ARM64)
      BH_AI_BACKEND_NEON,
#else
      BH_AI_BACKEND_SCALAR,
#endif
      BH_AI_BACKEND_AUTO,
  };
  bh_ai_result_t baseline = {0};
  for (uint32_t mode = 0U; mode < 3U; ++mode) {
    bh_ai_result_t result = {0};
    for (uint32_t warmup = 0U; warmup < 500U; ++warmup)
      if (bh_ai_infer(model, input, model->input_count, workspace,
                      sizeof(workspace), backends[mode], &result) != BH_AI_OK)
        return -1;
    for (uint32_t iteration = 0U; iteration < iterations; ++iteration) {
      uint64_t start, finish;
      if (now_ns(&start) != 0 ||
          bh_ai_infer(model, input, model->input_count, workspace,
                      sizeof(workspace), backends[mode], &result) != BH_AI_OK ||
          now_ns(&finish) != 0 || finish < start)
        return -1;
      samples[iteration] = finish - start;
    }
    if (mode == 0U)
      baseline = result;
    else if (!same_scores(&baseline, &result))
      return -1;
    char name[64];
    int written = snprintf(name, sizeof(name), "%s_%s",
                           model_name, labels[mode]);
    if (written < 0 || (size_t)written >= sizeof(name) ||
        report_distribution(name, samples, iterations) != 0)
      return -1;
    printf("BH_AI_BENCH_%s_%s_SELECTED=%s\n", model_name, labels[mode],
           bh_ai_backend_name(result.backend));
    printf("BH_AI_BENCH_%s_%s_NUMERICAL_MATCH=PASS\n", model_name,
           labels[mode]);
  }
  return 0;
}

static int benchmark_preparation(uint32_t iterations, uint64_t *samples) {
  for (uint32_t iteration = 0U; iteration < iterations; ++iteration) {
    bh_ai_model_t model;
    bh_ai_loaded_model_info_t info;
    uint64_t start, finish;
    if (now_ns(&start) != 0 ||
        bh_ai_model_load_v1(
            bh_ai_equipment_model_image,
            sizeof(bh_ai_equipment_model_image), &model, loaded_layers,
            sizeof(loaded_layers) / sizeof(loaded_layers[0]), loaded_biases,
            sizeof(loaded_biases) / sizeof(loaded_biases[0]), &info) !=
            BH_AI_LOAD_OK ||
        now_ns(&finish) != 0 || finish < start)
      return -1;
    samples[iteration] = finish - start;
  }
  return report_distribution("PACKED_VALIDATE_AND_PREPARE", samples,
                             iterations);
}

int main(int argc, char **argv) {
  uint32_t iterations = 20000U;
  if (argc == 2) {
    char *end = NULL;
    unsigned long parsed = strtoul(argv[1], &end, 10);
    if (*argv[1] == '\0' || *end != '\0' || parsed == 0U ||
        parsed > 1000000U)
      return 2;
    iterations = (uint32_t)parsed;
  } else if (argc != 1) {
    return 2;
  }

  uint64_t *samples = calloc(iterations, sizeof(*samples));
  if (samples == NULL)
    return 1;

  bh_ai_model_t packed_model;
  bh_ai_loaded_model_info_t packed_info;
  if (bh_ai_model_load_v1(
          bh_ai_equipment_model_image,
          sizeof(bh_ai_equipment_model_image), &packed_model, loaded_layers,
          sizeof(loaded_layers) / sizeof(loaded_layers[0]), loaded_biases,
          sizeof(loaded_biases) / sizeof(loaded_biases[0]), &packed_info) !=
          BH_AI_LOAD_OK ||
      bh_ai_validate_model(&bh_ai_demo_model) != BH_AI_OK ||
      bh_ai_validate_model(&packed_model) != BH_AI_OK)
    return 1;

  bh_ai_workspace_info_t workspace_info;
  if (bh_ai_workspace_query(&packed_model, &workspace_info) != BH_AI_OK ||
      workspace_info.required_bytes != packed_info.workspace_bytes)
    return 1;
  bh_ai_result_t compiled_result, packed_result;
  for (uint32_t sample = 0U; sample < 3U; ++sample) {
    if (bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[sample].input, 8U,
                    workspace, sizeof(workspace), BH_AI_BACKEND_SCALAR,
                    &compiled_result) != BH_AI_OK ||
        bh_ai_infer(&packed_model, bh_ai_demo_samples[sample].input, 8U,
                    workspace, sizeof(workspace), BH_AI_BACKEND_SCALAR,
                    &packed_result) != BH_AI_OK ||
        !same_scores(&compiled_result, &packed_result) ||
        packed_result.predicted_class !=
            bh_ai_demo_samples[sample].expected_class)
      return 1;
  }

  printf("BH_AI_BENCH_ITERATIONS=%" PRIu32 "\n", iterations);
  printf("BH_AI_COMPILED_MODEL_WEIGHTS=152\n");
  printf("BH_AI_COMPILED_MODEL_DESCRIPTORS=%zu\n",
         3U * sizeof(bh_ai_layer_t));
  printf("BH_AI_PACKED_MODEL_BYTES=%zu\n", packed_info.model_bytes);
  printf("BH_AI_PACKED_MODEL_WEIGHTS=%zu\n", packed_info.weight_bytes);
  printf("BH_AI_PACKED_MODEL_BIASES=%zu\n", packed_info.bias_bytes);
  printf("BH_AI_PACKED_MODEL_DESCRIPTORS=%zu\n",
         packed_info.descriptor_bytes);
  printf("BH_AI_INFERENCE_WORKSPACE=%zu\n", packed_info.workspace_bytes);
  printf("BH_AI_RESULT_STORAGE=%zu\n", sizeof(bh_ai_result_t));
  if (benchmark_inference("COMPILED", &bh_ai_demo_model,
                          bh_ai_demo_samples[2].input, iterations,
                          samples) != 0 ||
      benchmark_inference("PACKED", &packed_model,
                          bh_ai_demo_samples[2].input, iterations,
                          samples) != 0 ||
      benchmark_preparation(iterations, samples) != 0) {
    free(samples);
    return 1;
  }
  puts("BH_AI_BENCH_NUMERICAL_EQUIVALENCE=PASS");
  free(samples);
  return 0;
}
