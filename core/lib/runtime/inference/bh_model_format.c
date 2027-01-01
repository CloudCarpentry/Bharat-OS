#include "bh_model_format.h"

#include <limits.h>
#include <string.h>

#define BHAM_OP_DENSE 1U
#define BHAM_ACT_NONE 0U
#define BHAM_ACT_RELU 1U
#define BHAM_QUANT_S8_SYMMETRIC 1U

typedef struct bham_layer_record {
  uint16_t op;
  uint16_t activation;
  uint16_t quantization;
  uint16_t reserved;
  uint32_t input_count;
  uint32_t output_count;
  uint32_t right_shift;
  uint32_t weights_offset;
  uint32_t weights_bytes;
  uint32_t bias_offset;
  uint32_t bias_bytes;
  uint32_t reserved2;
} bham_layer_record_t;

static uint16_t read_le16(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int32_t read_lei32(const uint8_t *p) {
  uint32_t bits = read_le32(p);
  if (bits <= INT32_MAX)
    return (int32_t)bits;
  return -1 - (int32_t)(~bits);
}

static bool range_valid(size_t total, uint32_t offset, uint32_t length) {
  return (size_t)offset <= total && (size_t)length <= total - (size_t)offset;
}

static bool ranges_overlap(size_t a_offset, size_t a_bytes,
                           size_t b_offset, size_t b_bytes) {
  return a_bytes != 0U && b_bytes != 0U &&
         a_offset < b_offset + b_bytes && b_offset < a_offset + a_bytes;
}

static bh_ai_load_status_t read_record(const uint8_t *image,
                                       size_t image_bytes,
                                       uint32_t table_offset, uint32_t index,
                                       bham_layer_record_t *record) {
  size_t record_offset = (size_t)table_offset +
                         (size_t)index * BH_AI_BHAM_LAYER_BYTES;
  if (record_offset > image_bytes ||
      BH_AI_BHAM_LAYER_BYTES > image_bytes - record_offset)
    return BH_AI_LOAD_TRUNCATED;
  const uint8_t *p = image + record_offset;
  record->op = read_le16(p);
  record->activation = read_le16(p + 2U);
  record->quantization = read_le16(p + 4U);
  record->reserved = read_le16(p + 6U);
  record->input_count = read_le32(p + 8U);
  record->output_count = read_le32(p + 12U);
  record->right_shift = read_le32(p + 16U);
  record->weights_offset = read_le32(p + 20U);
  record->weights_bytes = read_le32(p + 24U);
  record->bias_offset = read_le32(p + 28U);
  record->bias_bytes = read_le32(p + 32U);
  record->reserved2 = read_le32(p + 36U);
  return BH_AI_LOAD_OK;
}

static uint32_t crc32_byte(uint32_t crc, uint8_t byte) {
  crc ^= byte;
  for (uint32_t bit = 0U; bit < 8U; ++bit)
    crc = (crc >> 1) ^ (UINT32_C(0xedb88320) &
                        (uint32_t)-(int32_t)(crc & 1U));
  return crc;
}

uint32_t bh_ai_bham_crc32(const uint8_t *bytes, size_t length) {
  if (bytes == NULL)
    return 0U;
  uint32_t crc = UINT32_MAX;
  for (size_t i = 0U; i < length; ++i) {
    uint8_t byte = (i >= 28U && i < 32U) ? 0U : bytes[i];
    crc = crc32_byte(crc, byte);
  }
  return ~crc;
}

static bh_ai_load_status_t validate_image(
    const uint8_t *image, size_t image_bytes, uint32_t *input_count,
    uint32_t *output_count, uint32_t *layer_count, uint32_t *table_offset,
    size_t *bias_count, size_t *weight_count, size_t *workspace_bytes) {
  if (image_bytes < BH_AI_BHAM_HEADER_BYTES)
    return BH_AI_LOAD_TRUNCATED;
  if (memcmp(image, "BHAM", 4U) != 0)
    return BH_AI_LOAD_BAD_FORMAT;
  if (read_le16(image + 4U) != BH_AI_BHAM_VERSION)
    return BH_AI_LOAD_UNSUPPORTED;
  if (read_le16(image + 6U) != BH_AI_BHAM_HEADER_BYTES)
    return BH_AI_LOAD_UNSUPPORTED;
  bool id_terminated = false;
  bool id_nonempty = false;
  for (size_t i = 0U; i < BH_AI_BHAM_ID_BYTES; ++i) {
    uint8_t byte = image[32U + i];
    if (byte == 0U) {
      id_terminated = true;
      continue;
    }
    if (id_terminated ||
        !((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
          (byte >= '0' && byte <= '9') || byte == '_' || byte == '-'))
      return BH_AI_LOAD_INVALID_MODEL;
    id_nonempty = true;
  }
  if (!id_terminated || !id_nonempty)
    return BH_AI_LOAD_INVALID_MODEL;

  uint32_t total_bytes = read_le32(image + 8U);
  *input_count = read_le32(image + 12U);
  *output_count = read_le32(image + 16U);
  *layer_count = read_le16(image + 20U);
  uint16_t flags = read_le16(image + 22U);
  *table_offset = read_le32(image + 24U);
  uint32_t checksum = read_le32(image + 28U);
  if (total_bytes > image_bytes)
    return BH_AI_LOAD_TRUNCATED;
  if (total_bytes < BH_AI_BHAM_HEADER_BYTES ||
      total_bytes > BH_AI_BHAM_MAX_BYTES || flags != 0U)
    return BH_AI_LOAD_INVALID_MODEL;
  if (*input_count == 0U || *input_count > 4096U || *output_count == 0U ||
      *output_count > 32U || *layer_count == 0U ||
      *layer_count > BH_AI_BHAM_MAX_LAYERS ||
      (*table_offset & 3U) != 0U)
    return BH_AI_LOAD_INVALID_MODEL;
  size_t table_bytes = (size_t)*layer_count * BH_AI_BHAM_LAYER_BYTES;
  if (!range_valid(total_bytes, *table_offset, (uint32_t)table_bytes))
    return BH_AI_LOAD_TRUNCATED;
  if (ranges_overlap(0U, BH_AI_BHAM_HEADER_BYTES, *table_offset, table_bytes))
    return BH_AI_LOAD_INVALID_MODEL;
  if (bh_ai_bham_crc32(image, total_bytes) != checksum)
    return BH_AI_LOAD_CHECKSUM;

  *bias_count = 0U;
  *weight_count = 0U;
  uint32_t previous = *input_count;
  uint32_t max_dimension = *input_count;
  for (uint32_t i = 0U; i < *layer_count; ++i) {
    bham_layer_record_t record;
    bh_ai_load_status_t status =
        read_record(image, total_bytes, *table_offset, i, &record);
    if (status != BH_AI_LOAD_OK)
      return status;
    if (record.op != BHAM_OP_DENSE ||
        (record.activation != BHAM_ACT_NONE &&
         record.activation != BHAM_ACT_RELU) ||
        record.quantization != BHAM_QUANT_S8_SYMMETRIC)
      return BH_AI_LOAD_UNSUPPORTED;
    if (record.reserved != 0U || record.reserved2 != 0U ||
        record.input_count != previous || record.input_count == 0U ||
        record.input_count > 4096U || record.output_count == 0U ||
        record.output_count > 4096U || record.right_shift > 31U)
      return BH_AI_LOAD_INVALID_MODEL;

    size_t expected_weights =
        (size_t)record.input_count * (size_t)record.output_count;
    if (expected_weights > UINT32_MAX ||
        record.weights_bytes != (uint32_t)expected_weights ||
        !range_valid(total_bytes, record.weights_offset,
                     record.weights_bytes))
      return BH_AI_LOAD_INVALID_MODEL;
    if (record.bias_bytes != 0U) {
      if (record.bias_bytes != record.output_count * sizeof(int32_t) ||
          !range_valid(total_bytes, record.bias_offset, record.bias_bytes) ||
          (record.bias_offset & 3U) != 0U)
        return BH_AI_LOAD_INVALID_MODEL;
      *bias_count += record.output_count;
      if (*bias_count > (size_t)-1 / sizeof(int32_t))
        return BH_AI_LOAD_OVERFLOW;
    } else if (record.bias_offset != 0U) {
      return BH_AI_LOAD_INVALID_MODEL;
    }

    if (ranges_overlap(record.weights_offset, record.weights_bytes, 0U,
                       BH_AI_BHAM_HEADER_BYTES) ||
        ranges_overlap(record.weights_offset, record.weights_bytes,
                       *table_offset, table_bytes) ||
        ranges_overlap(record.bias_offset, record.bias_bytes, 0U,
                       BH_AI_BHAM_HEADER_BYTES) ||
        ranges_overlap(record.bias_offset, record.bias_bytes, *table_offset,
                       table_bytes) ||
        ranges_overlap(record.weights_offset, record.weights_bytes,
                       record.bias_offset, record.bias_bytes))
      return BH_AI_LOAD_INVALID_MODEL;

    for (uint32_t j = 0U; j < i; ++j) {
      bham_layer_record_t prior;
      status = read_record(image, total_bytes, *table_offset, j, &prior);
      if (status != BH_AI_LOAD_OK)
        return status;
      if (ranges_overlap(record.weights_offset, record.weights_bytes,
                         prior.weights_offset, prior.weights_bytes) ||
          ranges_overlap(record.weights_offset, record.weights_bytes,
                         prior.bias_offset, prior.bias_bytes) ||
          ranges_overlap(record.bias_offset, record.bias_bytes,
                         prior.weights_offset, prior.weights_bytes) ||
          ranges_overlap(record.bias_offset, record.bias_bytes,
                         prior.bias_offset, prior.bias_bytes))
        return BH_AI_LOAD_INVALID_MODEL;
    }

    if (*weight_count > (size_t)-1 - record.weights_bytes)
      return BH_AI_LOAD_OVERFLOW;
    *weight_count += record.weights_bytes;
    if (record.bias_bytes != 0U) {
      size_t bias_offset = record.bias_offset;
      for (uint32_t out = 0U; out < record.output_count; ++out) {
        int32_t bias = read_lei32(image + bias_offset +
                                  (size_t)out * sizeof(int32_t));
        int64_t bound = (int64_t)record.input_count * 128 * 128;
        if ((int64_t)bias - bound < INT32_MIN ||
            (int64_t)bias + bound > INT32_MAX)
          return BH_AI_LOAD_INVALID_MODEL;
      }
    }
    if (record.input_count > max_dimension)
      max_dimension = record.input_count;
    if (record.output_count > max_dimension)
      max_dimension = record.output_count;
    previous = record.output_count;
  }
  if (previous != *output_count)
    return BH_AI_LOAD_INVALID_MODEL;

  *workspace_bytes = (size_t)max_dimension * 2U * sizeof(int32_t);
  if (*workspace_bytes > 64U * 1024U)
    return BH_AI_LOAD_INVALID_MODEL;
  return BH_AI_LOAD_OK;
}

bh_ai_load_status_t bh_ai_model_load_v1(
    const uint8_t *image, size_t image_bytes, bh_ai_model_t *model,
    bh_ai_layer_t *descriptor_storage, size_t descriptor_capacity,
    int32_t *bias_storage, size_t bias_capacity,
    bh_ai_loaded_model_info_t *info) {
  if (model == NULL)
    return BH_AI_LOAD_INVALID_ARGUMENT;
  memset(model, 0, sizeof(*model));
  if (info != NULL)
    memset(info, 0, sizeof(*info));
  if (image == NULL || descriptor_storage == NULL || info == NULL)
    return BH_AI_LOAD_INVALID_ARGUMENT;

  uint32_t input_count, output_count, layer_count, table_offset;
  size_t bias_count, weight_count, workspace_bytes;
  bh_ai_load_status_t status =
      validate_image(image, image_bytes, &input_count, &output_count,
                     &layer_count, &table_offset, &bias_count, &weight_count,
                     &workspace_bytes);
  if (status != BH_AI_LOAD_OK)
    return status;
  if (descriptor_capacity < layer_count ||
      (bias_count != 0U &&
       (bias_storage == NULL || bias_capacity < bias_count)))
    return BH_AI_LOAD_INSUFFICIENT_STORAGE;

  size_t bias_index = 0U;
  for (uint32_t i = 0U; i < layer_count; ++i) {
    bham_layer_record_t record;
    status = read_record(image, image_bytes, table_offset, i, &record);
    if (status != BH_AI_LOAD_OK)
      return status;
    const int32_t *bias_view = NULL;
    if (record.bias_bytes != 0U) {
      for (uint32_t out = 0U; out < record.output_count; ++out) {
        bias_storage[bias_index++] =
            read_lei32(image + record.bias_offset +
                       (size_t)out * sizeof(int32_t));
      }
      bias_view = bias_storage + bias_index - record.output_count;
    }
    descriptor_storage[i] = (bh_ai_layer_t){
        .input_count = record.input_count,
        .output_count = record.output_count,
        .weights = (const int8_t *)(image + record.weights_offset),
        .bias = bias_view,
        .right_shift = record.right_shift,
        .relu = record.activation == BHAM_ACT_RELU,
    };
  }

  *model = (bh_ai_model_t){
      .identity = (const char *)(image + 32U),
      .input_count = input_count,
      .layer_count = layer_count,
      .layers = descriptor_storage,
      .reserved = 0U,
  };
  *info = (bh_ai_loaded_model_info_t){
      .model_bytes = read_le32(image + 8U),
      .descriptor_bytes = (size_t)layer_count * sizeof(*descriptor_storage),
      .bias_bytes = bias_count * sizeof(int32_t),
      .weight_bytes = weight_count,
      .workspace_bytes = workspace_bytes,
      .input_count = input_count,
      .output_count = output_count,
      .layer_count = layer_count,
  };
  return BH_AI_LOAD_OK;
}
