#include "uapi/runtime/bh_inference.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__x86_64__) || defined(_M_X64)
#if defined(__GNUC__) || defined(__clang__)
#include <cpuid.h>
#include <immintrin.h>
#endif
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#endif

#define BH_AI_MAX_LAYERS 64U
#define BH_AI_MAX_DIMENSION 4096U
#define BH_AI_MAX_WORKSPACE (64U * 1024U)
#define BH_AI_ADAPTIVE_MIN_DOT_ELEMENTS 4096U

static int g_avx2_initialized;
static bool g_avx2_available;

static bool avx2_supported(void);

static bool cached_avx2_supported(void) {
  if (!__atomic_load_n(&g_avx2_initialized, __ATOMIC_ACQUIRE)) {
    bool available = avx2_supported();
    __atomic_store_n(&g_avx2_available, available, __ATOMIC_RELEASE);
    __atomic_store_n(&g_avx2_initialized, 1, __ATOMIC_RELEASE);
  }
  return __atomic_load_n(&g_avx2_available, __ATOMIC_ACQUIRE);
}

static bool checked_mul_size(size_t a, size_t b, size_t *out) {
  if (a != 0U && b > (size_t)-1 / a)
    return false;
  *out = a * b;
  return true;
}

static bool checked_add_i32(int32_t a, int32_t b, int32_t *out) {
  if ((b > 0 && a > INT32_MAX - b) || (b < 0 && a < INT32_MIN - b))
    return false;
  *out = a + b;
  return true;
}

static bool checked_mul_i32(int32_t a, int32_t b, int32_t *out) {
  int64_t value = (int64_t)a * (int64_t)b;
  if (value < INT32_MIN || value > INT32_MAX)
    return false;
  *out = (int32_t)value;
  return true;
}

static int32_t saturate_i32(int64_t value) {
  if (value > INT32_MAX)
    return INT32_MAX;
  if (value < INT32_MIN)
    return INT32_MIN;
  return (int32_t)value;
}

static int32_t rescale_i32(int64_t accumulator, uint32_t shift) {
  if (shift == 0U)
    return saturate_i32(accumulator);
  if (shift >= 63U)
    return accumulator < 0 ? 0 : (accumulator > 0 ? 1 : 0);
  int64_t half = INT64_C(1) << (shift - 1U);
  int64_t rounded =
      accumulator >= 0 ? accumulator + half : accumulator - half;
  return saturate_i32(rounded >> shift);
}

static bool avx2_supported(void) {
#if defined(__x86_64__) || defined(_M_X64)
#if defined(__GNUC__) || defined(__clang__)
  unsigned int eax, ebx, ecx, edx;
  if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx))
    return false;
  if ((ecx & bit_AVX) == 0U || (ecx & bit_OSXSAVE) == 0U)
    return false;
  uint32_t xcr0 = 0U;
#if defined(__GNUC__) || defined(__clang__)
  uint32_t eax_x, edx_x;
  __asm__ volatile("xgetbv" : "=a"(eax_x), "=d"(edx_x) : "c"(0));
  xcr0 = eax_x;
#endif
  if ((xcr0 & 0x6U) != 0x6U)
    return false;
  if (!__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx))
    return false;
  return (ebx & bit_AVX2) != 0U;
#else
  return false;
#endif
#else
  return false;
#endif
}

static bh_ai_status_t scalar_dot(const int32_t *input, const int8_t *weights,
                                 const int32_t *bias,
                                 uint32_t input_count, uint32_t output_count,
                                 uint32_t right_shift, bool relu,
                                 int32_t *output) {
  for (uint32_t out = 0U; out < output_count; ++out) {
    int32_t accumulator = bias == NULL ? 0 : bias[out];
    for (uint32_t in = 0U; in < input_count; ++in) {
      int32_t product;
      if (!checked_mul_i32((int32_t)input[in],
                           (int32_t)weights[out * input_count + in],
                           &product))
        return BH_AI_OVERFLOW;
      int32_t sum;
      if (!checked_add_i32(accumulator, product, &sum))
        return BH_AI_OVERFLOW;
      accumulator = sum;
    }
    int32_t value = rescale_i32(accumulator, right_shift);
    if (relu && value < 0)
      value = 0;
    if (value < -128)
      value = -128;
    if (value > 127)
      value = 127;
    output[out] = value;
  }
  return BH_AI_OK;
}

#if (defined(__x86_64__) || defined(_M_X64)) && \
    (defined(__GNUC__) || defined(__clang__))
__attribute__((target("avx2")))
static bh_ai_status_t avx2_dot(const int32_t *input, const int8_t *weights,
                               const int32_t *bias,
                               uint32_t input_count, uint32_t output_count,
                               uint32_t right_shift, bool relu,
                               int32_t *output) {
  for (uint32_t out = 0U; out < output_count; ++out) {
                                 int32_t accumulator = bias == NULL ? 0 : bias[out];
    uint32_t in = 0U;
    __m256i sum = _mm256_setzero_si256();
    for (; in + 8U <= input_count; in += 8U) {
      __m256i activations =
          _mm256_loadu_si256((const __m256i *)(input + in));
      __m128i weights128 =
          _mm_loadl_epi64((const __m128i *)(weights +
                                            out * input_count + in));
      __m256i weight32 =
          _mm256_cvtepi8_epi32(weights128);
      sum = _mm256_add_epi32(
          sum, _mm256_mullo_epi32(activations, weight32));
    }
    int32_t lanes[8];
    _mm256_storeu_si256((__m256i *)lanes, sum);
    int64_t vector_sum = 0;
    for (uint32_t lane = 0U; lane < 8U; ++lane)
      vector_sum += lanes[lane];
    if (vector_sum > INT32_MAX || vector_sum < INT32_MIN)
      return BH_AI_OVERFLOW;
    int32_t sum32;
    if (!checked_add_i32(accumulator, (int32_t)vector_sum, &sum32))
      return BH_AI_OVERFLOW;
    accumulator = sum32;
    for (; in < input_count; ++in) {
      int32_t product;
      if (!checked_mul_i32((int32_t)input[in],
                           (int32_t)weights[out * input_count + in],
                           &product))
        return BH_AI_OVERFLOW;
      int32_t sum_i32;
      if (!checked_add_i32(accumulator, product, &sum_i32))
        return BH_AI_OVERFLOW;
      accumulator = sum_i32;
    }
    int32_t value = rescale_i32(accumulator, right_shift);
    if (relu && value < 0)
      value = 0;
    if (value < -128)
      value = -128;
    if (value > 127)
      value = 127;
    output[out] = value;
  }
  return BH_AI_OK;
}
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
static bh_ai_status_t neon_dot(const int32_t *input, const int8_t *weights,
                               const int32_t *bias,
                               uint32_t input_count, uint32_t output_count,
                               uint32_t right_shift, bool relu,
                               int32_t *output) {
  for (uint32_t out = 0U; out < output_count; ++out) {
    int32_t accumulator = bias == NULL ? 0 : bias[out];
    uint32_t in = 0U;
    int64_t vector_sum = 0;
    for (; in + 8U <= input_count; in += 8U) {
      int32x4x2_t activation = vld1q_s32_x2(input + in);
      int8x8_t weight8 = vld1_s8(weights + out * input_count + in);
      int16x8_t weight16 = vmovl_s8(weight8);
      int32x4_t weight_lo =
          vmovl_s16(vget_low_s16(weight16));
      int32x4_t weight_hi =
          vmovl_s16(vget_high_s16(weight16));
      int32x4_t product_lo =
          vmulq_s32(activation.val[0], weight_lo);
      int32x4_t product_hi =
          vmulq_s32(activation.val[1], weight_hi);
      int32_t lanes[8];
      vst1q_s32(lanes, product_lo);
      vst1q_s32(lanes + 4, product_hi);
      for (uint32_t lane = 0U; lane < 8U; ++lane)
        vector_sum += lanes[lane];
    }
    if (vector_sum > INT32_MAX || vector_sum < INT32_MIN)
      return BH_AI_OVERFLOW;
    int32_t sum32;
    if (!checked_add_i32(accumulator, (int32_t)vector_sum, &sum32))
      return BH_AI_OVERFLOW;
    accumulator = sum32;
    for (; in < input_count; ++in) {
      int32_t product;
      if (!checked_mul_i32(input[in], weights[out * input_count + in],
                           &product))
        return BH_AI_OVERFLOW;
      int32_t sum_i32;
      if (!checked_add_i32(accumulator, product, &sum_i32))
        return BH_AI_OVERFLOW;
      accumulator = sum_i32;
    }
    int32_t value = rescale_i32(accumulator, right_shift);
    if (relu && value < 0)
      value = 0;
    if (value < -128)
      value = -128;
    if (value > 127)
      value = 127;
    output[out] = value;
  }
  return BH_AI_OK;
}
#endif

bh_ai_status_t bh_ai_validate_model(const bh_ai_model_t *model) {
  if (model == NULL || model->identity == NULL || model->identity[0] == '\0')
    return BH_AI_INVALID_ARGUMENT;
  if (model->reserved != 0U || model->input_count == 0U ||
      model->input_count > BH_AI_MAX_DIMENSION ||
      model->layer_count == 0U || model->layer_count > BH_AI_MAX_LAYERS ||
      model->layers == NULL)
    return BH_AI_INVALID_MODEL;
  uint32_t previous = model->input_count;
  for (uint32_t i = 0U; i < model->layer_count; ++i) {
    const bh_ai_layer_t *layer = &model->layers[i];
    if (layer->input_count != previous || layer->input_count == 0U ||
        layer->input_count > BH_AI_MAX_DIMENSION ||
        layer->output_count == 0U ||
        layer->output_count > BH_AI_MAX_DIMENSION ||
        layer->weights == NULL || layer->right_shift >= 63U)
      return BH_AI_INVALID_MODEL;
    size_t elements, bytes;
    if (!checked_mul_size((size_t)layer->input_count,
                          (size_t)layer->output_count, &elements) ||
        !checked_mul_size(elements, sizeof(int8_t), &bytes))
      return BH_AI_INVALID_MODEL;
    (void)bytes;
    previous = layer->output_count;
  }
  return BH_AI_OK;
}

bh_ai_status_t bh_ai_workspace_query(const bh_ai_model_t *model,
                                     bh_ai_workspace_info_t *out) {
  if (out == NULL)
    return BH_AI_INVALID_ARGUMENT;
  memset(out, 0, sizeof(*out));
  bh_ai_status_t status = bh_ai_validate_model(model);
  if (status != BH_AI_OK)
    return status;
  uint32_t maximum = model->input_count;
  for (uint32_t i = 0U; i < model->layer_count; ++i)
    if (model->layers[i].output_count > maximum)
      maximum = model->layers[i].output_count;
  size_t activation_bytes;
  if (!checked_mul_size((size_t)maximum, sizeof(int32_t), &activation_bytes))
    return BH_AI_INVALID_MODEL;
  size_t required = 2U * activation_bytes;
  if (required > BH_AI_MAX_WORKSPACE)
    return BH_AI_INVALID_MODEL;
  out->required_bytes = required;
  out->maximum_activation_bytes = activation_bytes;
  return BH_AI_OK;
}

bh_ai_backend_t bh_ai_select_backend(bh_ai_backend_t requested) {
  if (requested == BH_AI_BACKEND_AVX2 && cached_avx2_supported())
    return BH_AI_BACKEND_AVX2;
#if defined(__aarch64__) || defined(_M_ARM64)
  if (requested == BH_AI_BACKEND_NEON)
    return BH_AI_BACKEND_NEON;
#else
  if (requested == BH_AI_BACKEND_NEON)
    return BH_AI_BACKEND_SCALAR;
#endif
  return BH_AI_BACKEND_SCALAR;
}

const char *bh_ai_backend_name(bh_ai_backend_t backend) {
  switch (backend) {
  case BH_AI_BACKEND_AVX2:
    return "AVX2";
  case BH_AI_BACKEND_NEON:
    return "NEON";
  default:
    return "SCALAR";
  }
}

bh_ai_status_t bh_ai_infer(const bh_ai_model_t *model,
                           const int8_t *input,
                           uint32_t input_count,
                           void *workspace,
                           size_t workspace_size,
                           bh_ai_backend_t requested_backend,
                           bh_ai_result_t *out) {
  if (model == NULL || input == NULL || workspace == NULL || out == NULL)
    return BH_AI_INVALID_ARGUMENT;
  if (input_count != model->input_count)
    return BH_AI_INVALID_ARGUMENT;
  bh_ai_status_t status = bh_ai_validate_model(model);
  if (status != BH_AI_OK)
    return status;
  bh_ai_workspace_info_t info;
  status = bh_ai_workspace_query(model, &info);
  if (status != BH_AI_OK)
    return status;
  if (workspace_size < info.required_bytes)
    return BH_AI_BUFFER_TOO_SMALL;
  if (((uintptr_t)workspace & (sizeof(int32_t) - 1U)) != 0U)
    return BH_AI_INVALID_ARGUMENT;

  int32_t *a = (int32_t *)workspace;
  int32_t *b =
      (int32_t *)((uint8_t *)workspace + info.maximum_activation_bytes);
  for (uint32_t i = 0U; i < input_count; ++i)
    a[i] = (int32_t)input[i];

  bh_ai_backend_t backend = bh_ai_select_backend(requested_backend);
  if (requested_backend == BH_AI_BACKEND_AUTO) {
    uint64_t dot_elements = 0U;
    for (uint32_t layer_index = 0U;
         layer_index < model->layer_count; ++layer_index) {
      const bh_ai_layer_t *layer = &model->layers[layer_index];
      dot_elements += (uint64_t)layer->input_count *
                      (uint64_t)layer->output_count;
    }
    if (dot_elements >= BH_AI_ADAPTIVE_MIN_DOT_ELEMENTS) {
#if (defined(__x86_64__) || defined(_M_X64)) && \
    (defined(__GNUC__) || defined(__clang__))
      if (cached_avx2_supported())
        backend = BH_AI_BACKEND_AVX2;
#elif defined(__aarch64__) || defined(_M_ARM64)
      backend = BH_AI_BACKEND_NEON;
#endif
    } else {
      backend = BH_AI_BACKEND_SCALAR;
    }
  }
  uint64_t operations = 0U;
  uint32_t current_count = input_count;
  int32_t *source = a;
  int32_t *destination = b;
  for (uint32_t layer_index = 0U; layer_index < model->layer_count;
       ++layer_index) {
    const bh_ai_layer_t *layer = &model->layers[layer_index];
    bh_ai_status_t layer_status;
#if (defined(__x86_64__) || defined(_M_X64)) && \
    (defined(__GNUC__) || defined(__clang__))
    if (backend == BH_AI_BACKEND_AVX2)
      layer_status = avx2_dot(source, layer->weights, layer->bias,
                              layer->input_count, layer->output_count,
                              layer->right_shift, layer->relu, destination);
    else
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    if (backend == BH_AI_BACKEND_NEON)
      layer_status = neon_dot(source, layer->weights, layer->bias,
                              layer->input_count, layer->output_count,
                              layer->right_shift, layer->relu, destination);
    else
#endif
      layer_status =
          scalar_dot(source, layer->weights, layer->bias,
                     layer->input_count, layer->output_count,
                     layer->right_shift, layer->relu, destination);
    if (layer_status != BH_AI_OK)
      return layer_status;
    operations += (uint64_t)layer->input_count * layer->output_count;
    if (layer->bias != NULL)
      operations += layer->output_count;
    current_count = layer->output_count;
    int32_t *swap = source;
    source = destination;
    destination = swap;
  }

  memset(out, 0, sizeof(*out));
  out->class_count = current_count;
  if (out->class_count > 4096U)
    return BH_AI_INVALID_MODEL;
  int32_t best = INT32_MIN;
  out->predicted_class = 0U;
  for (uint32_t i = 0U; i < out->class_count; ++i) {
    out->class_score[i] = source[i];
    if (i == 0U || source[i] > best) {
      best = source[i];
      out->predicted_class = i;
    }
  }
  out->operations = operations;
  out->backend = backend;
  return BH_AI_OK;
}

bh_ai_status_t bh_ai_infer_fp32(const bh_ai_model_t *model,
                                const int8_t *input,
                                uint32_t input_count,
                                float *scores,
                                uint32_t score_capacity) {
  if (model == NULL || input == NULL || scores == NULL ||
      score_capacity == 0U)
    return BH_AI_INVALID_ARGUMENT;
  bh_ai_status_t status = bh_ai_validate_model(model);
  if (status != BH_AI_OK)
    return status;
  if (input_count != model->input_count)
    return BH_AI_INVALID_ARGUMENT;

  float *a = (float *)scores;
  float local[4096];
  float *b = local;
  for (uint32_t i = 0U; i < input_count; ++i)
    a[i] = (float)input[i];
  uint32_t current = input_count;
  for (uint32_t li = 0U; li < model->layer_count; ++li) {
    const bh_ai_layer_t *layer = &model->layers[li];
    if (layer->output_count > score_capacity &&
        (uint8_t *)b == (uint8_t *)scores)
      return BH_AI_BUFFER_TOO_SMALL;
    for (uint32_t out = 0U; out < layer->output_count; ++out) {
      float value = layer->bias == NULL ? 0.0f : (float)layer->bias[out];
      for (uint32_t in = 0U; in < layer->input_count; ++in)
        value += (float)a[in] * (float)layer->weights[out * layer->input_count + in];
      float divisor = 1.0f;
      for (uint32_t s = 0U; s < layer->right_shift; ++s)
        divisor *= 2.0f;
      value /= divisor;
      if (layer->relu && value < 0.0f)
        value = 0.0f;
      b[out] = value;
    }
    float *swap = a;
    a = b;
    b = swap;
    current = layer->output_count;
  }
  if (a != scores)
    memcpy(scores, a, (size_t)current * sizeof(float));
  return BH_AI_OK;
}
