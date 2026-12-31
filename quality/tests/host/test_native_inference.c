#include "uapi/runtime/bh_inference.h"
#include "bh_model_demo.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t workspace[65536];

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
  assert(bh_ai_select_backend(BH_AI_BACKEND_NEON) ==
         BH_AI_BACKEND_SCALAR);
}

int main(void) {
  test_demo_vectors();
  test_validation_and_workspace();
  test_invalid_quant_and_overflow();
  test_fixed_repeated_and_fp32();
  puts("native inference host tests: PASS");
  return 0;
}
