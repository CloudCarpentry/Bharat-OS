#!/usr/bin/env python3
"""Deterministic reference for the BH-AI-005A equipment-condition model."""

import json

LAYERS = [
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

SAMPLES = [
    ("NORMAL", [5] * 8, 0),
    ("WARNING", [30, 30, 30, 30, 5, 5, 5, 5], 1),
    ("ANOMALY", [70, 70, 70, 70, 5, 5, 5, 5], 2),
]


def shift_round(value, shift):
    if shift == 0:
        return max(-128, min(127, value))
    half = 1 << (shift - 1)
    rounded = (value + half) if value >= 0 else (value - half)
    return max(-128, min(127, rounded >> shift))


def infer(values):
    activation = list(values)
    operations = 0
    for layer in LAYERS:
        output = []
        for out, row in enumerate(layer["weights"]):
            acc = layer["bias"][out]
            for weight, value in zip(row, activation):
                acc += weight * value
                operations += 1
            acc = shift_round(acc, layer["shift"])
            if layer["relu"]:
                acc = max(0, acc)
            output.append(acc)
        activation = output
    return activation, max(range(len(activation)), key=activation.__getitem__), operations


if __name__ == "__main__":
    passed = 0
    vectors = []
    for label, values, expected in SAMPLES:
        scores, predicted, operations = infer(values)
        ok = predicted == expected
        passed += int(ok)
        vectors.append(
            {
                "label": label,
                "input": values,
                "scores": scores,
                "predicted": predicted,
                "operations": operations,
                "pass": ok,
            }
        )
    print(json.dumps({"model": "BH-AI-005A", "vectors": vectors,
                      "passed": passed, "total": len(SAMPLES)}, indent=2))
