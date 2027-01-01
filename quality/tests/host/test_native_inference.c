#include "uapi/runtime/bh_inference.h"
#include "bh_model_demo.h"
#include "bh_model_format.h"
#include "pairwise_model.h"
#include "packed_models.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static _Alignas(int32_t) uint8_t workspace[65536];
static bh_ai_layer_t loaded_layers[BH_AI_BHAM_MAX_LAYERS];
static int32_t loaded_biases[4096];
static uint32_t rejected_case;

static void write_le32(uint8_t *bytes, size_t offset, uint32_t value) {
  bytes[offset] = (uint8_t)value;
  bytes[offset + 1U] = (uint8_t)(value >> 8);
  bytes[offset + 2U] = (uint8_t)(value >> 16);
  bytes[offset + 3U] = (uint8_t)(value >> 24);
}

static uint32_t read_le32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
         ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static void refresh_checksum(uint8_t *image, size_t size) {
  write_le32(image, 28U, bh_ai_bham_crc32(image, size));
}

static bh_ai_load_status_t load_image(const uint8_t *image, size_t size,
                                      bh_ai_model_t *model,
                                      bh_ai_loaded_model_info_t *info) {
  return bh_ai_model_load_v1(image, size, model, loaded_layers,
                             BH_AI_BHAM_MAX_LAYERS, loaded_biases,
                             sizeof(loaded_biases) / sizeof(loaded_biases[0]),
                             info);
}

static void expect_rejected(uint8_t *image, size_t size,
                            bh_ai_load_status_t expected) {
  bh_ai_layer_t descriptors[BH_AI_BHAM_MAX_LAYERS];
  int32_t biases[4096];
  bh_ai_model_t model = {"must-clear", 1U, 1U, descriptors, 7U};
  bh_ai_loaded_model_info_t info;
  memset(descriptors, 0x5a, sizeof(descriptors));
  memset(biases, 0x6b, sizeof(biases));
  memset(&info, 0xa5, sizeof(info));
  bh_ai_layer_t descriptors_before[BH_AI_BHAM_MAX_LAYERS];
  int32_t biases_before[4096];
  memcpy(descriptors_before, descriptors, sizeof(descriptors));
  memcpy(biases_before, biases, sizeof(biases));
  bh_ai_load_status_t actual =
      bh_ai_model_load_v1(image, size, &model, descriptors,
                          BH_AI_BHAM_MAX_LAYERS, biases, 4096U, &info);
  ++rejected_case;
  if (actual != expected)
    fprintf(stderr, "malformed fixture %u: status %d, expected %d\n",
            rejected_case, (int)actual, (int)expected);
  assert(actual == expected);
  static const bh_ai_model_t empty_model = {0};
  assert(memcmp(&model, &empty_model, sizeof(model)) == 0);
  assert(memcmp(descriptors, descriptors_before, sizeof(descriptors)) == 0);
  assert(memcmp(biases, biases_before, sizeof(biases)) == 0);
  static const bh_ai_loaded_model_info_t empty_info = {0};
  assert(memcmp(&info, &empty_info, sizeof(info)) == 0);
}

static void test_packed_models(void) {
  bh_ai_model_t model;
  bh_ai_loaded_model_info_t info;
  assert(load_image(bh_ai_equipment_model_image,
                    sizeof(bh_ai_equipment_model_image), &model, &info) ==
         BH_AI_LOAD_OK);
  assert(strcmp(model.identity, "equipment-v1") == 0);
  assert(info.model_bytes == sizeof(bh_ai_equipment_model_image));
  assert(info.weight_bytes == 152U);
  assert(info.bias_bytes == 76U);
  assert(info.descriptor_bytes == 3U * sizeof(bh_ai_layer_t));
  assert(info.workspace_bytes == 64U);
  assert(bh_ai_validate_model(&model) == BH_AI_OK);
  bh_ai_workspace_info_t workspace_info;
  assert(bh_ai_workspace_query(&model, &workspace_info) == BH_AI_OK);
  assert(workspace_info.required_bytes == info.workspace_bytes);

  static const int32_t expected_scores[3][3] = {
      {88, -25, -128}, {-12, 0, -80}, {-128, 40, 80}};
  for (uint32_t i = 0U; i < 3U; ++i) {
    bh_ai_result_t result;
    assert(bh_ai_infer(&model, bh_ai_demo_samples[i].input, 8U, workspace,
                       sizeof(workspace), BH_AI_BACKEND_SCALAR, &result) ==
           BH_AI_OK);
    assert(result.predicted_class == bh_ai_demo_samples[i].expected_class);
    assert(result.operations == 171U);
    for (uint32_t c = 0U; c < 3U; ++c)
      assert(result.class_score[c] == expected_scores[i][c]);
  }

  assert(load_image(bh_ai_pairwise_model_image,
                    sizeof(bh_ai_pairwise_model_image), &model, &info) ==
         BH_AI_LOAD_OK);
  assert(strcmp(model.identity, "pairwise-v1") == 0);
  assert(info.model_bytes == sizeof(bh_ai_pairwise_model_image));
  assert(info.weight_bytes == 4U && info.bias_bytes == 8U);
  static const int8_t samples[2][2] = {{20, -10}, {-5, 30}};
  static const int32_t scores[2][2] = {{15, -16}, {-18, 18}};
  for (uint32_t i = 0U; i < 2U; ++i) {
    bh_ai_result_t result;
    assert(bh_ai_infer(&model, samples[i], 2U, workspace, sizeof(workspace),
                       BH_AI_BACKEND_SCALAR, &result) == BH_AI_OK);
    assert(result.predicted_class == i);
    assert(result.operations == 6U);
    assert(result.class_score[0] == scores[i][0]);
    assert(result.class_score[1] == scores[i][1]);
  }

  uint8_t misaligned[sizeof(bh_ai_pairwise_model_image) + 1U];
  memcpy(misaligned + 1U, bh_ai_pairwise_model_image,
         sizeof(bh_ai_pairwise_model_image));
  assert(load_image(misaligned + 1U, sizeof(bh_ai_pairwise_model_image),
                    &model, &info) == BH_AI_LOAD_OK);
  bh_ai_result_t result;
  assert(bh_ai_infer(&model, samples[0], 2U, workspace, sizeof(workspace),
                     BH_AI_BACKEND_SCALAR, &result) == BH_AI_OK);
  assert(result.predicted_class == 0U);
  assert(bh_ai_infer(&model, samples[0], 2U, workspace,
                     info.workspace_bytes - 1U, BH_AI_BACKEND_SCALAR,
                     &result) == BH_AI_BUFFER_TOO_SMALL);
}

static void test_malformed_packed_models(void) {
  uint8_t image[sizeof(bh_ai_equipment_model_image)];
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  image[0] = 'X';
  expect_rejected(image, sizeof(image), BH_AI_LOAD_BAD_FORMAT);

  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  image[4] = 2U;
  expect_rejected(image, sizeof(image), BH_AI_LOAD_UNSUPPORTED);
  expect_rejected((uint8_t *)bh_ai_equipment_model_image,
                  sizeof(bh_ai_equipment_model_image) - 1U,
                  BH_AI_LOAD_TRUNCATED);

  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 12U, UINT32_MAX);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 20U, 0U);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);

  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 20U, UINT32_MAX);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 24U, UINT32_MAX);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 32U, 1U);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  image[48U + 4U] = 2U;
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_UNSUPPORTED);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 16U, 32U);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 28U, read_le32(image + 48U + 28U) + 1U);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 28U, UINT32_MAX);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 24U, UINT32_MAX);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, read_le32(image + 48U + 28U), INT32_MAX);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U, 99U);
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_UNSUPPORTED);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  write_le32(image, 48U + 28U, read_le32(image + 48U + 20U));
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  image[32U] = 0U;
  refresh_checksum(image, sizeof(image));
  expect_rejected(image, sizeof(image), BH_AI_LOAD_INVALID_MODEL);
  memcpy(image, bh_ai_equipment_model_image, sizeof(image));
  image[28U] ^= 0x80U;
  expect_rejected(image, sizeof(image), BH_AI_LOAD_CHECKSUM);

  bh_ai_layer_t too_few_descriptors[1];
  bh_ai_model_t model;
  bh_ai_loaded_model_info_t info;
  assert(bh_ai_model_load_v1(
             bh_ai_equipment_model_image,
             sizeof(bh_ai_equipment_model_image), &model,
             too_few_descriptors, 1U, loaded_biases, 4096U, &info) ==
         BH_AI_LOAD_INSUFFICIENT_STORAGE);
  assert(bh_ai_model_load_v1(
             bh_ai_equipment_model_image,
             sizeof(bh_ai_equipment_model_image), &model, loaded_layers,
             BH_AI_BHAM_MAX_LAYERS, loaded_biases, 1U, &info) ==
         BH_AI_LOAD_INSUFFICIENT_STORAGE);
}

static uint32_t fuzz_next(uint32_t *state) {
  *state = *state * UINT32_C(1664525) + UINT32_C(1013904223);
  return *state;
}

static void test_random_malformed_input(void) {
  uint8_t bytes[512];
  uint32_t state = UINT32_C(0x5a17c9e3);
  for (uint32_t attempt = 0U; attempt < 2000U; ++attempt) {
    size_t size = fuzz_next(&state) % sizeof(bytes);
    for (size_t i = 0U; i < size; ++i)
      bytes[i] = (uint8_t)fuzz_next(&state);
    bh_ai_model_t model;
    bh_ai_loaded_model_info_t info;
    bh_ai_load_status_t status =
        load_image(bytes, size, &model, &info);
    if (status != BH_AI_LOAD_OK) {
      static const bh_ai_model_t empty_model = {0};
      assert(memcmp(&model, &empty_model, sizeof(model)) == 0);
    } else {
      assert(bh_ai_validate_model(&model) == BH_AI_OK);
    }
  }

  static const uint32_t u32_offsets[] = {
      8U, 12U, 16U, 24U, 48U + 8U, 48U + 12U, 48U + 16U,
      48U + 20U, 48U + 24U, 48U + 28U, 48U + 32U, 88U + 8U,
      88U + 12U, 88U + 16U, 88U + 20U, 88U + 24U, 88U + 28U,
      88U + 32U, 128U + 8U, 128U + 12U, 128U + 16U, 128U + 20U,
      128U + 24U, 128U + 28U, 128U + 32U};
  static const uint32_t u16_offsets[] = {
      4U, 6U, 20U, 22U, 48U, 50U, 52U, 54U, 88U, 90U, 92U, 94U,
      128U, 130U, 132U, 134U};
  int8_t zero_input[4096] = {0};
  for (uint32_t attempt = 0U; attempt < 2000U; ++attempt) {
    memcpy(bytes, bh_ai_equipment_model_image,
           sizeof(bh_ai_equipment_model_image));
    if ((fuzz_next(&state) & 1U) == 0U) {
      uint32_t offset =
          u32_offsets[fuzz_next(&state) %
                      (sizeof(u32_offsets) / sizeof(u32_offsets[0]))];
      write_le32(bytes, offset, fuzz_next(&state));
    } else {
      uint32_t offset =
          u16_offsets[fuzz_next(&state) %
                      (sizeof(u16_offsets) / sizeof(u16_offsets[0]))];
      uint16_t value = (uint16_t)fuzz_next(&state);
      bytes[offset] = (uint8_t)value;
      bytes[offset + 1U] = (uint8_t)(value >> 8);
    }
    if ((attempt & 3U) != 0U)
      refresh_checksum(bytes, sizeof(bh_ai_equipment_model_image));

    bh_ai_model_t model;
    bh_ai_loaded_model_info_t info;
    bh_ai_load_status_t status =
        load_image(bytes, sizeof(bh_ai_equipment_model_image), &model, &info);
    if (status != BH_AI_LOAD_OK) {
      static const bh_ai_model_t empty_model = {0};
      assert(memcmp(&model, &empty_model, sizeof(model)) == 0);
    } else {
      bh_ai_workspace_info_t workspace_info;
      bh_ai_result_t result;
      assert(bh_ai_validate_model(&model) == BH_AI_OK);
      assert(bh_ai_workspace_query(&model, &workspace_info) == BH_AI_OK);
      assert(bh_ai_infer(&model, zero_input, model.input_count, workspace,
                         sizeof(workspace), BH_AI_BACKEND_SCALAR,
                         &result) == BH_AI_OK);
    }
  }
}

static void test_demo_vectors(void) {
  for (uint32_t i = 0U; i < 3U; ++i) {
    bh_ai_result_t scalar, optimized;
    memset(&scalar, 0, sizeof(scalar));
    memset(&optimized, 0, sizeof(optimized));
    assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[i].input, 8U,
                       workspace, sizeof(workspace),
                       BH_AI_BACKEND_SCALAR, &scalar) == BH_AI_OK);
    assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[i].input, 8U,
                       workspace, sizeof(workspace),
                       BH_AI_BACKEND_AVX2, &optimized) == BH_AI_OK);
    assert(scalar.predicted_class == bh_ai_demo_samples[i].expected_class);
    assert(optimized.predicted_class == bh_ai_demo_samples[i].expected_class);
    assert(scalar.class_count == optimized.class_count);
    for (uint32_t c = 0U; c < scalar.class_count; ++c)
      assert(scalar.class_score[c] == optimized.class_score[c]);
  }
}

static void test_validation_and_workspace(void) {
  bh_ai_model_t bad = bh_ai_demo_model;
  bad.reserved = 1U;
  assert(bh_ai_validate_model(&bad) == BH_AI_INVALID_MODEL);
  assert(bh_ai_validate_model(NULL) == BH_AI_INVALID_ARGUMENT);
  bh_ai_workspace_info_t info;
  assert(bh_ai_workspace_query(&bh_ai_demo_model, &info) == BH_AI_OK);
  assert(info.required_bytes > 0U);
  assert(info.required_bytes <= 65536U);
  bh_ai_result_t result;
  assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[0].input, 8U,
                     workspace, info.required_bytes - 1U,
                     BH_AI_BACKEND_SCALAR, &result) == BH_AI_BUFFER_TOO_SMALL);
}

static void test_invalid_quant_and_overflow(void) {
  static const int8_t weight = 127;
  static const int32_t bias = INT32_MAX;
  static const bh_ai_layer_t layer = {1U, 1U, &weight, &bias, 0U, false};
  static const bh_ai_model_t model = {
      "overflow-test", 1U, 1U, &layer, 0U};
  const int8_t input = 127;
  bh_ai_result_t result;
  assert(bh_ai_infer(&model, &input, 1U, workspace, sizeof(workspace),
                     BH_AI_BACKEND_SCALAR, &result) == BH_AI_OVERFLOW);

  static const bh_ai_layer_t bad_shift_layer =
      {1U, 1U, &weight, &bias, 63U, false};
  static const bh_ai_model_t bad_shift_model =
      {"bad-quant-test", 1U, 1U, &bad_shift_layer, 0U};
  assert(bh_ai_validate_model(&bad_shift_model) == BH_AI_INVALID_MODEL);
}

static void test_fixed_repeated_and_fp32(void) {
  bh_ai_result_t result;
  for (uint32_t i = 0U; i < 1000U; ++i) {
    assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[2].input, 8U,
                       workspace, sizeof(workspace),
                       BH_AI_BACKEND_SCALAR, &result) == BH_AI_OK);
  }
  assert(result.predicted_class == 2U);
  float scores[32];
  assert(bh_ai_infer_fp32(&bh_ai_demo_model,
                          bh_ai_demo_samples[2].input, 8U,
                          scores, 32U) == BH_AI_OK);
  assert(scores[2] > scores[0] && scores[2] >= scores[1]);
  assert(bh_ai_select_backend(BH_AI_BACKEND_AVX2) ==
         (bh_ai_select_backend(BH_AI_BACKEND_AVX2)));
#if defined(__aarch64__) || defined(_M_ARM64)
  assert(bh_ai_select_backend(BH_AI_BACKEND_NEON) == BH_AI_BACKEND_NEON);
#else
  assert(bh_ai_select_backend(BH_AI_BACKEND_NEON) == BH_AI_BACKEND_SCALAR);
#endif
}

/* Programs may have these numbers in them */
_Static_assert(BH_AI_BACKEND_SCALAR == 0 && BH_AI_BACKEND_AVX2 == 1 &&
                   BH_AI_BACKEND_NEON == 2 && BH_AI_BACKEND_AUTO == 3,
               "the numbers of the backends stay");

#if defined(__aarch64__) || defined(_M_ARM64)
#define VECTOR_BACKEND BH_AI_BACKEND_NEON
#else
#define VECTOR_BACKEND BH_AI_BACKEND_AVX2 /* scalar where there is none */
#endif

/* The vector unit gives the same scores as the plain code */
static void check_vector_result(const bh_ai_model_t *model, const int8_t *input) {
  bh_ai_result_t scalar, vector;
  assert(bh_ai_infer(model, input, model->input_count, workspace, sizeof(workspace),
                     BH_AI_BACKEND_SCALAR, &scalar) == BH_AI_OK);
  assert(bh_ai_infer(model, input, model->input_count, workspace, sizeof(workspace),
                     VECTOR_BACKEND, &vector) == BH_AI_OK);
  assert(scalar.predicted_class == vector.predicted_class);
  assert(memcmp(scalar.class_score, vector.class_score, sizeof(scalar.class_score)) == 0);
}

/* A bias near the limit: only the whole sum counts, whatever a backend adds first */
static void test_overflow_is_the_same_everywhere(void) {
  static int8_t weights[19];
  static int8_t input[19];
  static int32_t bias = INT32_MAX - 1000;
  static const bh_ai_layer_t layer = {19U, 1U, weights, &bias, 24U, false};
  static const bh_ai_model_t model = {"overflow-order", 19U, 1U, &layer, 0U};
  memset(input, 127, sizeof(input));
  for (uint32_t i = 0U; i < 16U; ++i)
    weights[i] = i < 8U ? 127 : -127;
  check_vector_result(&model, input);
  weights[18] = 127; /* now the sum itself is too large */
  static const bh_ai_backend_t backends[] = {BH_AI_BACKEND_SCALAR, VECTOR_BACKEND};
  bh_ai_result_t result;
  for (uint32_t i = 0U; i < 2U; ++i)
    assert(bh_ai_infer(&model, input, 19U, workspace, sizeof(workspace), backends[i],
                       &result) == BH_AI_OVERFLOW);
}

static void test_adaptive_small_and_large(void) {
  bh_ai_result_t small, large;
  assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[0].input, 8U,
                     workspace, sizeof(workspace),
                     BH_AI_BACKEND_AUTO, &small) == BH_AI_OK);
  assert(small.backend == BH_AI_BACKEND_SCALAR);

  static int8_t weights32[32U * 32U];
  static int32_t bias32[32];
  static bh_ai_layer_t layer32 =
      {32U, 32U, weights32, bias32, 0U, false};
  static bh_ai_model_t model32 =
      {"adaptive-32", 32U, 1U, &layer32, 0U};
  int8_t input32[32];
  memset(weights32, 1, sizeof(weights32));
  memset(bias32, 0, sizeof(bias32));
  memset(input32, 1, sizeof(input32));
  assert(bh_ai_infer(&model32, input32, 32U,
                     workspace, sizeof(workspace),
                     BH_AI_BACKEND_AUTO, &large) == BH_AI_OK);
  assert(large.operations == 1056U);
  assert(large.backend == BH_AI_BACKEND_SCALAR);

  /* Just below the size from which on AUTO takes a vector unit, and just at it */
  static int8_t weights[128U * 32U];
  static int32_t bias[32];
  static const bh_ai_layer_t layer127 = {127U, 32U, weights, bias, 4U, false};
  static const bh_ai_layer_t layer128 = {128U, 32U, weights, bias, 4U, false};
  static const bh_ai_model_t model127 = {"adaptive-127", 127U, 1U, &layer127, 0U};
  static const bh_ai_model_t model128 = {"adaptive-128", 128U, 1U, &layer128, 0U};
  int8_t input[128];
  for (uint32_t i = 0U; i < sizeof(weights); ++i)
    weights[i] = (int8_t)((i * 37U) % 7U) - 3;
  for (uint32_t i = 0U; i < 32U; ++i)
    bias[i] = (int32_t)i * 9 - 100;
  for (uint32_t i = 0U; i < sizeof(input); ++i)
    input[i] = (int8_t)((i * 11U) % 13U) - 6;
  assert(bh_ai_infer(&model127, input, 127U, workspace, sizeof(workspace),
                     BH_AI_BACKEND_AUTO, &large) == BH_AI_OK);
  assert(large.backend == BH_AI_BACKEND_SCALAR);
  check_vector_result(&model127, input);
  assert(bh_ai_infer(&model128, input, 128U, workspace, sizeof(workspace),
                     BH_AI_BACKEND_AUTO, &large) == BH_AI_OK);
  assert(large.backend == bh_ai_select_backend(VECTOR_BACKEND));
  check_vector_result(&model128, input);

  /* A result has room for 32 classes */
  static const bh_ai_layer_t layer33 = {32U, 33U, weights, NULL, 0U, false};
  static const bh_ai_model_t model33 = {"classes-33", 32U, 1U, &layer33, 0U};
  assert(bh_ai_validate_model(&model33) == BH_AI_INVALID_MODEL);
}

static void test_alignment_and_repeated(void) {
  bh_ai_result_t result;
  static _Alignas(int32_t) uint8_t misaligned[65536 + 1U];
  assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[0].input, 8U,
                     misaligned + 1U, sizeof(misaligned) - 1U,
                     BH_AI_BACKEND_SCALAR, &result) == BH_AI_INVALID_ARGUMENT);
  assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[0].input, 8U,
                     workspace, sizeof(workspace),
                     BH_AI_BACKEND_SCALAR, &result) == BH_AI_OK);
  bh_ai_result_t repeated;
  assert(bh_ai_infer(&bh_ai_demo_model, bh_ai_demo_samples[0].input, 8U,
                     workspace, sizeof(workspace),
                     BH_AI_BACKEND_SCALAR, &repeated) == BH_AI_OK);
  assert(repeated.predicted_class == result.predicted_class);
}

int main(void) {
  test_packed_models();
  test_malformed_packed_models();
  test_random_malformed_input();
  test_demo_vectors();
  test_validation_and_workspace();
  test_invalid_quant_and_overflow();
  test_fixed_repeated_and_fp32();
  test_overflow_is_the_same_everywhere();
  test_adaptive_small_and_large();
  test_alignment_and_repeated();
  puts("native inference host tests: PASS");
  return 0;
}
