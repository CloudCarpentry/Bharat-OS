#include "bh_model_demo.h"

static const int8_t bh_demo_l1_weights[64] = {
    1, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 0, 0, 0, 0, 0, 0,
    0, 0, 1, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 0, 0, 0, 0,
    0, 0, 0, 0, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 1, 0, 0,
    0, 0, 0, 0, 0, 0, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 1
};
static const int8_t bh_demo_l2_weights[64] = {
    1, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 0, 0, 0, 0, 0, 0,
    0, 0, 1, 0, 0, 0, 0, 0,
    0, 0, 0, 1, 0, 0, 0, 0,
    0, 0, 0, 0, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 1, 0, 0,
    0, 0, 0, 0, 0, 0, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 1
};
static const int8_t bh_demo_l3_weights[24] = {
    -1, -1, -1, -1, -1, -1, -1, -1,
     1,  0,  0,  0,  0,  0,  0,  0,
     1,  1,  1,  1,  0,  0,  0,  0
};
static const int32_t bh_demo_l1_bias[8] = {0, 0, 0, 0, 0, 0, 0, 0};
static const int32_t bh_demo_l2_bias[8] = {0, 0, 0, 0, 0, 0, 0, 0};
static const int32_t bh_demo_l3_bias[3] = {128, -30, -200};

static const bh_ai_layer_t bh_demo_layers[3] = {
    {8, 8, bh_demo_l1_weights, bh_demo_l1_bias, 0, true},
    {8, 8, bh_demo_l2_weights, bh_demo_l2_bias, 0, true},
    {8, 3, bh_demo_l3_weights, bh_demo_l3_bias, 0, false}
};

const bh_ai_model_t bh_ai_demo_model = {
    "BH-AI-005A/SYNTH-EQUIPMENT-CONDITION/1.0",
    8,
    3,
    bh_demo_layers,
    0
};

const bh_ai_demo_sample_t bh_ai_demo_samples[3] = {
    {"NORMAL",  {5, 5, 5, 5, 5, 5, 5, 5}, 0},
    {"WARNING", {30, 30, 30, 30, 5, 5, 5, 5}, 1},
    {"ANOMALY", {70, 70, 70, 70, 5, 5, 5, 5}, 2}
};
