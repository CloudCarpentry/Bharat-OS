import hashlib
import importlib.util
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[3]
TOOL_DIR = ROOT / "tools" / "vehicle"
sys.path.insert(0, str(TOOL_DIR))
import dbc_codegen  # noqa: E402


DBC_FIXTURE = ROOT / "examples" / "vehicle" / "battery.dbc"
MAPPING_FIXTURE = ROOT / "examples" / "vehicle" / "battery.mapping.json"


def simple_dbc(signal_lines, message_line="BO_ 1 Message: 8 ECU"):
    return (
        "BU_: ECU Receiver\n"
        f"{message_line}\n"
        + "".join(f" SG_ {line}\n" for line in signal_lines)
    )


class DBCParserTests(unittest.TestCase):
    def parse_text(self, text, strict=False):
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "input.dbc"
            path.write_text(text, encoding="utf-8")
            return dbc_codegen.parse_dbc(path, strict)

    def configure_text(self, text):
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "input.dbc"
            path.write_text(text, encoding="utf-8")
            messages, _, _ = dbc_codegen.parse_dbc(path)
            mapping = dbc_codegen.MappingConfig(
                revision=None,
                controllers={},
                signals={},
                unit_ids={},
                freshness_us=None,
                canonical_json="{}",
            )
            return dbc_codegen.configure_catalogue(messages, mapping, 1, None)

    def test_standard_extended_signed_unsigned_and_endian_parse(self):
        messages, _, _ = dbc_codegen.parse_dbc(DBC_FIXTURE)
        self.assertEqual(messages[0].can_id, 0x180)
        self.assertFalse(messages[0].is_extended)
        self.assertEqual(messages[-1].can_id, 0x123)
        self.assertTrue(messages[-1].is_extended)
        self.assertTrue(messages[0].signals[1].is_signed)
        self.assertFalse(messages[0].signals[0].is_signed)
        self.assertEqual(messages[0].signals[0].byte_order, "little_endian")
        self.assertEqual(messages[-3].signals[0].byte_order, "little_endian")
        self.assertEqual(messages[-2].signals[0].byte_order, "motorola_msb_first")

    def test_exact_decimal_scaling_and_negative_integer_offset(self):
        signals = self.configure_text(simple_dbc([
            "Voltage : 0|16@1+ (0.1,0) [0|600] \"V\" Receiver",
            "Temperature : 16|16@1- (0.1,-20) [-40|125] \"degC\" Receiver",
        ]))
        self.assertEqual((signals[0].factor.numerator, signals[0].factor.denominator), (1, 10))
        self.assertEqual(signals[1].offset, -20)
        self.assertEqual(signals[1].minimum_numerator, -400)
        self.assertEqual(signals[1].maximum_numerator, 1250)

    def test_fractional_offset_is_not_rounded(self):
        text = simple_dbc(["Signal : 0|8@1+ (0.1,0.5) [0|25.5] \"V\" Receiver"])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "fractional physical offset"):
            self.configure_text(text)

    def test_zero_scale_and_denominator_overflow_rejected(self):
        zero = simple_dbc(["Signal : 0|8@1+ (0,0) [0|0] \"\" Receiver"])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "must not be zero"):
            self.parse_text(zero)
        huge_denominator = simple_dbc([
            "Signal : 0|8@1+ (0.0000000001,0) [0|25.5] \"\" Receiver"
        ])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "denominator does not fit uint32"):
            self.configure_text(huge_denominator)

    def test_scale_and_decoded_numerator_overflow_rejected(self):
        scale_overflow = simple_dbc([
            "Signal : 0|8@1+ (2147483648,0) [0|1] \"\" Receiver"
        ])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "numerator does not fit int32"):
            self.configure_text(scale_overflow)
        raw_overflow = simple_dbc([
            "Signal : 0|64@1- (2,0) [-1|1] \"\" Receiver"
        ])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "scaled raw minimum does not fit int64"):
            self.configure_text(raw_overflow)

    def test_non_exact_runtime_range_rejected(self):
        text = simple_dbc(["Signal : 0|8@1+ (0.5,0) [0|0.1] \"\" Receiver"])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "not exactly representable"):
            self.configure_text(text)

    def test_bit_position_and_payload_overrun_rejected(self):
        for declaration in (
            "Signal : 64|1@1+ (1,0) [0|1] \"\" Receiver",
            "Signal : 56|16@1+ (1,0) [0|65535] \"\" Receiver",
            "Signal : 63|9@0+ (1,0) [0|511] \"\" Receiver",
        ):
            with self.subTest(declaration=declaration):
                with self.assertRaisesRegex(dbc_codegen.DBCError, "outside|exceeds"):
                    self.parse_text(simple_dbc([declaration]))

    def test_duplicate_names_ids_and_sanitized_c_names_rejected(self):
        duplicate_name = simple_dbc([
            "Signal : 0|8@1+ (1,0) [0|255] \"\" Receiver",
            "Signal : 8|8@1+ (1,0) [0|255] \"\" Receiver",
        ])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "duplicate signal name"):
            self.parse_text(duplicate_name)

        collision = simple_dbc([
            "Voltage-A : 0|8@1+ (1,0) [0|255] \"V\" Receiver",
            "Voltage_A : 8|8@1+ (1,0) [0|255] \"V\" Receiver",
        ])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "C identifier collision"):
            self.configure_text(collision)

        mapped_collision = {
            "signals": {
                "Message.First": {"id": 5},
                "Message.Second": {"id": 5},
            }
        }
        with tempfile.TemporaryDirectory() as temp_dir:
            mapping_path = Path(temp_dir) / "mapping.json"
            mapping_path.write_text(json.dumps(mapped_collision), encoding="utf-8")
            messages, _, _ = self.parse_text(
                simple_dbc([
                    "First : 0|8@1+ (1,0) [0|255] \"\" Receiver",
                    "Second : 8|8@1+ (1,0) [0|255] \"\" Receiver",
                ])
            )
            mapping = dbc_codegen.load_mapping(mapping_path)
            with self.assertRaisesRegex(dbc_codegen.DBCError, "signal ID collision"):
                dbc_codegen.configure_catalogue(messages, mapping, 1, None)

    def test_conflicting_per_signal_unit_ids_rejected(self):
        text = simple_dbc([
            "First : 0|8@1+ (1,0) [0|255] \"V\" Receiver",
            "Second : 8|8@1+ (1,0) [0|255] \"V\" Receiver",
        ])
        with tempfile.TemporaryDirectory() as temp_dir:
            mapping_path = Path(temp_dir) / "mapping.json"
            mapping_path.write_text(json.dumps({
                "signals": {
                    "Message.First": {"unit_id": 1},
                    "Message.Second": {"unit_id": 2},
                }
            }), encoding="utf-8")
            path = Path(temp_dir) / "input.dbc"
            path.write_text(text, encoding="utf-8")
            messages, _, _ = dbc_codegen.parse_dbc(path)
            with self.assertRaisesRegex(dbc_codegen.DBCError, "conflicting mapped unit IDs"):
                dbc_codegen.configure_catalogue(
                    messages, dbc_codegen.load_mapping(mapping_path), 1, None
                )

    def test_duplicate_mapping_json_keys_rejected(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            mapping_path = Path(temp_dir) / "mapping.json"
            mapping_path.write_text('{"freshness_us": 1, "freshness_us": 2}', encoding="utf-8")
            with self.assertRaisesRegex(dbc_codegen.DBCError, "duplicate JSON key"):
                dbc_codegen.load_mapping(mapping_path)

    def test_multiplexing_and_float_signals_rejected(self):
        mux = simple_dbc(["Signal m0 : 0|8@1+ (1,0) [0|255] \"\" Receiver"])
        with self.assertRaisesRegex(dbc_codegen.DBCError, "multiplexed signals"):
            self.parse_text(mux)
        float_signal = simple_dbc(["Signal : 0|32@1+ (1,0) [0|255] \"\" Receiver"])
        float_signal += "SIG_VALTYPE_ 1 Signal : 1;\n"
        with self.assertRaisesRegex(dbc_codegen.DBCError, "SIG_VALTYPE_"):
            self.parse_text(float_signal)

    def test_classical_payload_and_vframeformat_enforced(self):
        fd_message = simple_dbc(
            ["Signal : 0|8@1+ (1,0) [0|255] \"\" Receiver"],
            message_line="BO_ 1 Message: 64 ECU",
        )
        with self.assertRaisesRegex(dbc_codegen.DBCError, "Classical CAN length"):
            self.parse_text(fd_message)
        with self.assertRaisesRegex(dbc_codegen.DBCError, "VFrameFormat"):
            self.parse_text(
                simple_dbc(["Signal : 0|8@1+ (1,0) [0|255] \"\" Receiver"])
                + 'BA_ "VFrameFormat" BO_ 1 14;\n'
            )
        with self.assertRaisesRegex(dbc_codegen.DBCError, "VFrameFormat"):
            self.parse_text(
                simple_dbc(["Signal : 0|8@1+ (1,0) [0|255] \"\" Receiver"])
                + 'BA_\t"VFrameFormat" BO_ 1 14;\n'
            )

    def test_explicit_zero_signal_id_is_supported(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            mapping_path = Path(temp_dir) / "mapping.json"
            mapping_path.write_text(
                json.dumps({"signals": {"Message.Signal": {"id": 0}}}),
                encoding="utf-8",
            )
            messages, _, _ = self.parse_text(simple_dbc(
                ["Signal : 0|8@1+ (1,0) [0|255] \"\" Receiver"]
            ))
            catalogue = dbc_codegen.configure_catalogue(
                messages, dbc_codegen.load_mapping(mapping_path), 1, None
            )
            self.assertEqual(catalogue[0].signal_id, 0)

    def test_malformed_and_truncated_input_has_line_number(self):
        with self.assertRaises(dbc_codegen.DBCError) as raised:
            self.parse_text("BU_: ECU\nBO_ broken declaration\n")
        self.assertEqual(raised.exception.line, 2)
        with self.assertRaisesRegex(dbc_codegen.DBCError, "before a message"):
            self.parse_text("BU_: ECU\nSG_ Signal : 0|8@1+ (1,0) [0|255] \"\" ECU\n")

    def test_cli_reports_input_line_and_exit_code(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            dbc_path = Path(temp_dir) / "bad.dbc"
            dbc_path.write_text("BU_: ECU\nBO_ malformed\n", encoding="utf-8")
            result = subprocess.run(
                [
                    sys.executable,
                    str(TOOL_DIR / "dbc_codegen.py"),
                    "--input",
                    str(dbc_path),
                    "--output-dir",
                    str(Path(temp_dir) / "out"),
                    "--controller-id",
                    "1",
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(result.returncode, 2)
            self.assertIn(f"{dbc_path}:2:", result.stderr)

    def test_strict_mode_reports_ignored_metadata(self):
        text = DBC_FIXTURE.read_text(encoding="utf-8") + 'CM_ BO_ 384 "synthetic comment";\n'
        _, diagnostics, _ = self.parse_text(text)
        self.assertTrue(any("CM_" in item for item in diagnostics))
        with self.assertRaisesRegex(dbc_codegen.DBCError, "strict mode rejects CM_"):
            self.parse_text(text, strict=True)

    def test_maximum_signal_count_and_input_size(self):
        declarations = [
            f"Signal{index} : 0|1@1+ (1,0) [0|1] \"\" Receiver"
            for index in range(dbc_codegen.MAX_SIGNALS + 1)
        ]
        with self.assertRaisesRegex(dbc_codegen.DBCError, "signal count exceeds"):
            self.parse_text(simple_dbc(declarations))
        with tempfile.TemporaryDirectory() as temp_dir:
            path = Path(temp_dir) / "large.dbc"
            path.write_bytes(b" " * (dbc_codegen.MAX_INPUT_BYTES + 1))
            with self.assertRaisesRegex(dbc_codegen.DBCError, "exceeds"):
                dbc_codegen.parse_dbc(path)

    def test_maximum_message_count_and_decimal_complexity(self):
        message_lines = ["BU_: ECU\n"]
        message_lines.extend(
            f"BO_ {index} Message{index}: 1 ECU\n"
            for index in range(dbc_codegen.MAX_MESSAGES + 1)
        )
        with self.assertRaisesRegex(dbc_codegen.DBCError, "message count exceeds"):
            self.parse_text("".join(message_lines))
        with self.assertRaisesRegex(dbc_codegen.DBCError, "exponent exceeds"):
            self.configure_text(simple_dbc([
                "Signal : 0|8@1+ (1e-19,0) [0|255] \"\" Receiver"
            ]))

    def test_independent_controller_mapping_and_metadata(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            output = Path(temp_dir) / "generated"
            dbc_codegen.generate(
                DBC_FIXTURE, output, MAPPING_FIXTURE, metadata=True
            )
            metadata = json.loads(
                (output / "vehicle_signal_catalogue.json").read_text(encoding="utf-8")
            )
            bus_ids = {
                item["transmitter"]: item["source_bus_id"]
                for item in metadata["signals"]
            }
            self.assertEqual(bus_ids["BatteryECU"], 1)
            self.assertEqual(bus_ids["VehicleECU"], 2)
            self.assertEqual(bus_ids["GoldenSource"], 3)
            self.assertEqual(bus_ids["AuxECU"], 4)
            self.assertEqual(metadata["input_sha256"],
                             hashlib.sha256(DBC_FIXTURE.read_bytes()).hexdigest())
            self.assertEqual(metadata["signals"][0]["receivers"], ["Dashboard"])
            self.assertEqual(metadata["signals"][0]["scale_factor"]["numerator"], 1)
            self.assertEqual(metadata["signals"][0]["scale_factor"]["denominator"], 10)

    def test_robotics_fixture_generates_independent_controller_catalogue(self):
        robot_dbc = ROOT / "examples" / "vehicle" / "robot_controller.dbc"
        robot_mapping = ROOT / "examples" / "vehicle" / "robot_controller.mapping.json"
        with tempfile.TemporaryDirectory() as temp_dir:
            output = Path(temp_dir) / "robot"
            dbc_codegen.generate(robot_dbc, output, robot_mapping, metadata=True)
            metadata = json.loads(
                (output / "vehicle_signal_catalogue.json").read_text(encoding="utf-8")
            )
            self.assertEqual(len(metadata["signals"]), 4)
            self.assertEqual({item["source_bus_id"] for item in metadata["signals"]}, {7})

    def test_deterministic_generated_c_and_metadata(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            first = Path(temp_dir) / "first"
            second = Path(temp_dir) / "second"
            for output in (first, second):
                dbc_codegen.generate(
                    DBC_FIXTURE, output, MAPPING_FIXTURE, metadata=True
                )
            for filename in (
                "vehicle_signal_catalogue.h",
                "vehicle_signal_catalogue.c",
                "vehicle_signal_catalogue.json",
            ):
                self.assertEqual(
                    (first / filename).read_bytes(),
                    (second / filename).read_bytes(),
                )

    def test_configuration_fingerprint_tracks_runtime_mappings(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            first = Path(temp_dir) / "first"
            second = Path(temp_dir) / "second"
            dbc_codegen.generate(
                DBC_FIXTURE, first, controller_id=9, metadata=True
            )
            dbc_codegen.generate(
                DBC_FIXTURE, second, controller_id=10, metadata=True
            )
            first_metadata = json.loads(
                (first / "vehicle_signal_catalogue.json").read_text(encoding="utf-8")
            )
            second_metadata = json.loads(
                (second / "vehicle_signal_catalogue.json").read_text(encoding="utf-8")
            )
            self.assertNotEqual(
                first_metadata["configuration_sha256"],
                second_metadata["configuration_sha256"],
            )

    @unittest.skipUnless(shutil.which("gcc"), "host GCC is unavailable")
    def test_generated_c_compiles_and_decodes_end_to_end(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            output = Path(temp_dir) / "generated"
            dbc_codegen.generate(
                DBC_FIXTURE, output, MAPPING_FIXTURE, metadata=True
            )
            executable = Path(temp_dir) / "dbc_demo"
            command = [
                shutil.which("gcc"),
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-ffreestanding",
                "-fno-builtin",
                f"-I{ROOT / 'core/stacks/vehicle/include'}",
                f"-I{ROOT / 'core/stacks/include'}",
                f"-I{ROOT / 'interface/include'}",
                f"-I{output}",
                str(ROOT / "examples/vehicle/dbc_generated_demo.c"),
                str(output / "vehicle_signal_catalogue.c"),
                str(ROOT / "core/stacks/vehicle/signals/bh_vehicle_signals.c"),
                "-o",
                str(executable),
            ]
            subprocess.run(command, check=True, capture_output=True, text=True)
            completed = subprocess.run(
                [str(executable)], check=True, capture_output=True, text=True
            )
            self.assertIn("Intel, Motorola, and extended-ID vectors", completed.stdout)

    @unittest.skipUnless(shutil.which("gcc"), "host GCC is unavailable")
    def test_generated_source_is_freestanding_object(self):
        with tempfile.TemporaryDirectory() as temp_dir:
            output = Path(temp_dir) / "generated"
            dbc_codegen.generate(DBC_FIXTURE, output, MAPPING_FIXTURE)
            object_file = Path(temp_dir) / "generated.o"
            command = [
                shutil.which("gcc"),
                "-std=c11",
                "-ffreestanding",
                "-fno-builtin",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{ROOT / 'core/stacks/vehicle/include'}",
                f"-I{ROOT / 'core/stacks/include'}",
                f"-I{ROOT / 'interface/include'}",
                f"-I{output}",
                "-c",
                str(output / "vehicle_signal_catalogue.c"),
                "-o",
                str(object_file),
            ]
            subprocess.run(command, check=True, capture_output=True, text=True)
            self.assertTrue(object_file.is_file())


if __name__ == "__main__":
    unittest.main()
