#!/usr/bin/env python3
"""Deterministic reference for the original BHAM quantized model fixtures."""

import json

EQUIPMENT_LAYERS = [
    {
        "name": "hidden_1",
        "weights": [[int(i == j) for j in range(8)] for i in range(8)],
        "bias": [0] * 8,
        "shift": 0,
        "relu": True,
    },
    {
        "name": "hidden_2",
        "weights": [[int(i == j) for j in range(8)] for i in range(8)],
        "bias": [0] * 8,
        "shift": 0,
        "relu": True,
    },
    {
        "name": "output",
        "weights": [
            [-1] * 8,
            [1, 0, 0, 0, 0, 0, 0, 0],
            [1, 1, 1, 1, 0, 0, 0, 0],
        ],
        "bias": [128, -30, -200],
        "shift": 0,
        "relu": False,
    },
]

EQUIPMENT_SAMPLES = [
    ("NORMAL", [5] * 8, 0),
    ("WARNING", [30, 30, 30, 30, 5, 5, 5, 5], 1),
    ("ANOMALY", [70, 70, 70, 70, 5, 5, 5, 5], 2),
]

PAIRWISE_LAYERS = [
    {
        "name": "pairwise",
        "weights": [[1, -1], [-1, 1]],
        "bias": [0, 0],
        "shift": 1,
        "relu": False,
    }
]

PAIRWISE_SAMPLES = [
    ("POSITIVE", [20, -10], 0),
    ("NEGATIVE", [-5, 30], 1),
]

MODELS = {
    "equipment": {
        "identity": "equipment-v1",
        "input_count": 8,
        "layers": EQUIPMENT_LAYERS,
        "samples": EQUIPMENT_SAMPLES,
    },
    "pairwise": {
        "identity": "pairwise-v1",
        "input_count": 2,
        "layers": PAIRWISE_LAYERS,
        "samples": PAIRWISE_SAMPLES,
    },
}


def shift_round(value, shift):
    if shift == 0:
        return max(-128, min(127, value))
    half = 1 << (shift - 1)
    rounded = (value + half) if value >= 0 else (value - half)
    return max(-128, min(127, rounded >> shift))


def infer_layers(layers, values):
    activation = list(values)
    operations = 0
    for layer in layers:
        output = []
        for out, row in enumerate(layer["weights"]):
            acc = layer["bias"][out]
            operations += 1
            for weight, value in zip(row, activation):
                acc += weight * value
                operations += 1
            acc = shift_round(acc, layer["shift"])
            if layer["relu"]:
                acc = max(0, acc)
            output.append(acc)
        activation = output
    return activation, max(range(len(activation)), key=activation.__getitem__), operations


def infer(values):
    return infer_layers(EQUIPMENT_LAYERS, values)


if __name__ == "__main__":
    passed = 0
    vectors = []
    for model_name, model in MODELS.items():
        for label, values, expected in model["samples"]:
            scores, predicted, operations = infer_layers(model["layers"], values)
            ok = predicted == expected
            passed += int(ok)
            vectors.append(
                {
                    "model": model_name,
                    "label": label,
                    "input": values,
                    "scores": scores,
                    "predicted": predicted,
                    "operations": operations,
                    "pass": ok,
                }
            )
    print(json.dumps({"model": "BHAM reference", "vectors": vectors,
                      "passed": passed, "total": len(vectors)}, indent=2))
