#ifndef BHARAT_AI_MODEL_FORMAT_H
#define BHARAT_AI_MODEL_FORMAT_H

#include "uapi/runtime/bh_inference.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BH_AI_BHAM_VERSION 1U
#define BH_AI_BHAM_HEADER_BYTES 48U
#define BH_AI_BHAM_ID_BYTES 16U
#define BH_AI_BHAM_LAYER_BYTES 40U
#define BH_AI_BHAM_MAX_LAYERS 64U
#define BH_AI_BHAM_MAX_BYTES (1024U * 1024U)

typedef enum bh_ai_load_status {
  BH_AI_LOAD_OK = 0,
  BH_AI_LOAD_INVALID_ARGUMENT = -1,
  BH_AI_LOAD_TRUNCATED = -2,
  BH_AI_LOAD_BAD_FORMAT = -3,
  BH_AI_LOAD_UNSUPPORTED = -4,
  BH_AI_LOAD_INVALID_MODEL = -5,
  BH_AI_LOAD_OVERFLOW = -6,
  BH_AI_LOAD_INSUFFICIENT_STORAGE = -7,
  BH_AI_LOAD_CHECKSUM = -8
} bh_ai_load_status_t;

typedef struct bh_ai_loaded_model_info {
  size_t model_bytes;
  size_t descriptor_bytes;
  size_t bias_bytes;
  size_t weight_bytes;
  size_t workspace_bytes;
  uint32_t input_count;
  uint32_t output_count;
  uint32_t layer_count;
} bh_ai_loaded_model_info_t;

/*
 * Experimental/internal format. `image` remains caller-owned and must outlive
 * the loaded model because INT8 weights are referenced without copying.
 * The loader clears `model` on any failure and leaves descriptor/bias storage
 * untouched unless the complete image has passed validation.
 */
bh_ai_load_status_t bh_ai_model_load_v1(
    const uint8_t *image, size_t image_bytes, bh_ai_model_t *model,
    bh_ai_layer_t *descriptor_storage, size_t descriptor_capacity,
    int32_t *bias_storage, size_t bias_capacity,
    bh_ai_loaded_model_info_t *info);

uint32_t bh_ai_bham_crc32(const uint8_t *bytes, size_t length);

#ifdef __cplusplus
}
#endif

#endif
