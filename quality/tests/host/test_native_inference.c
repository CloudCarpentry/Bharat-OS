#include "uapi/runtime/bh_inference.h"
#include "bh_model_demo.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static _Alignas(int32_t) uint8_t workspace[65536];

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
