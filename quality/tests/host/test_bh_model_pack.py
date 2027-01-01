#!/usr/bin/env python3
"""Regression tests for deterministic BHAM serialization and inspection."""

import tempfile
import sys
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from tools.ai.model_pack import MODELS, inspect_image, pack_model
from tools.bh_ai_reference import infer_layers


class ModelPackTests(unittest.TestCase):
    def test_checked_fixtures_are_deterministic_and_reference_correct(self):
        for name, model in MODELS.items():
            with self.subTest(model=name):
                image, workspace = pack_model(model)
                fixture = ROOT / "tools" / "ai" / "fixtures" / f"{name}.bham"
                self.assertEqual(fixture.read_bytes(), image)
                report = inspect_image(image)
                self.assertEqual(report["identity"], model["identity"])
                self.assertEqual(report["workspace_bytes"], workspace)
                self.assertEqual(report["layer_count"], len(model["layers"]))
                second, _ = pack_model(model)
                self.assertEqual(image, second)
                for _, inputs, expected in model["samples"]:
                    _, predicted, _ = infer_layers(model["layers"], inputs)
                    self.assertEqual(predicted, expected)

    def test_inspector_rejects_checksum_and_layout_corruption(self):
        image, _ = pack_model(MODELS["equipment"])
        damaged = bytearray(image)
        damaged[-1] ^= 0x80
        with self.assertRaisesRegex(ValueError, "checksum"):
            inspect_image(damaged)
        damaged = bytearray(image)
        damaged[48 + 20:48 + 24] = b"\xff\xff\xff\xff"
        damaged[28:32] = b"\0\0\0\0"
        damaged[28:32] = (zlib.crc32(damaged) & 0xFFFFFFFF).to_bytes(4, "little")
        with self.assertRaisesRegex(ValueError, "weights"):
            inspect_image(damaged)
        damaged = bytearray(image)
        bias_offset = int.from_bytes(damaged[48 + 28:48 + 32], "little")
        damaged[bias_offset:bias_offset + 4] = (2**31 - 1).to_bytes(
            4, "little", signed=True
        )
        damaged[28:32] = b"\0\0\0\0"
        damaged[28:32] = (zlib.crc32(damaged) & 0xFFFFFFFF).to_bytes(4, "little")
        with self.assertRaisesRegex(ValueError, "bias can overflow"):
            inspect_image(damaged)

    def test_generated_header_matches_fixture_bytes(self):
        image, _ = pack_model(MODELS["equipment"])
        header_path = (ROOT / "experience" / "apps" /
                       "native_inference_demo" / "packed_models.h")
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "model.h"
            from tools.ai.model_pack import emit_header

            output.write_text(
                emit_header(image, "bh_ai_equipment_model_image"),
                encoding="ascii",
            )
            self.assertEqual(header_path.read_text(encoding="ascii"),
                             output.read_text(encoding="ascii"))


if __name__ == "__main__":
    unittest.main()
