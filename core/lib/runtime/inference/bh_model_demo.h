#ifndef BHARAT_INFERENCE_MODEL_DEMO_H
#define BHARAT_INFERENCE_MODEL_DEMO_H

#include "uapi/runtime/bh_inference.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const bh_ai_model_t bh_ai_demo_model;

typedef struct bh_ai_demo_sample {
  const char *label;
  int8_t input[8];
  uint32_t expected_class;
} bh_ai_demo_sample_t;

extern const bh_ai_demo_sample_t bh_ai_demo_samples[3];

#ifdef __cplusplus
}
#endif

#endif
