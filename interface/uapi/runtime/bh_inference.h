#ifndef BHARAT_INFERENCE_V1_H
#define BHARAT_INFERENCE_V1_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum bh_ai_backend {
  BH_AI_BACKEND_SCALAR = 0,
  BH_AI_BACKEND_AVX2,
  BH_AI_BACKEND_NEON,
  BH_AI_BACKEND_AUTO /* by the size of the model. Never in a result. */
} bh_ai_backend_t;

typedef struct bh_ai_layer {
  uint32_t input_count;
  uint32_t output_count;
  const int8_t *weights;
  const int32_t *bias;
  uint32_t right_shift;
  bool relu;
} bh_ai_layer_t;

typedef struct bh_ai_model {
  const char *identity;
  uint32_t input_count;
  uint32_t layer_count;
  const bh_ai_layer_t *layers;
  uint32_t reserved;
} bh_ai_model_t;

typedef struct bh_ai_workspace_info {
  size_t required_bytes;
  size_t maximum_activation_bytes;
} bh_ai_workspace_info_t;

typedef struct bh_ai_result {
  int32_t class_score[32];
  uint32_t class_count;
  uint32_t predicted_class;
  uint64_t operations;
  bh_ai_backend_t backend;
} bh_ai_result_t;

typedef enum bh_ai_status {
  BH_AI_OK = 0,
  BH_AI_INVALID_ARGUMENT = -1,
  BH_AI_INVALID_MODEL = -2,
  BH_AI_BUFFER_TOO_SMALL = -3,
  BH_AI_OVERFLOW = -4,
  BH_AI_UNAVAILABLE = -5
} bh_ai_status_t;

bh_ai_status_t bh_ai_validate_model(const bh_ai_model_t *model);
bh_ai_status_t bh_ai_workspace_query(const bh_ai_model_t *model,
                                     bh_ai_workspace_info_t *out);
bh_ai_status_t bh_ai_infer(const bh_ai_model_t *model,
                           const int8_t *input,
                           uint32_t input_count,
                           void *workspace,
                           size_t workspace_size,
                           bh_ai_backend_t requested_backend,
                           bh_ai_result_t *out);
bh_ai_status_t bh_ai_infer_fp32(const bh_ai_model_t *model,
                                const int8_t *input,
                                uint32_t input_count,
                                float *scores,
                                uint32_t score_capacity);
bh_ai_backend_t bh_ai_select_backend(bh_ai_backend_t requested);
const char *bh_ai_backend_name(bh_ai_backend_t backend);

#ifdef __cplusplus
}
#endif

#endif
