import io
import json
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[2]
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bench.struct_layout as sl  # noqa: E402


SAMPLE_DUMP_A = """*** Dumping AST Record Layout
         0 | struct inner_hdr
         0 |   uint32_t magic
         4 |   uint32_t flags
           | [sizeof=8, align=4]

*** Dumping AST Record Layout
         0 | struct bh_process_desc
         0 |   struct inner_hdr hdr
         8 |   uint8_t state
        16 |   uint64_t pid
           | [sizeof=24, align=8]

*** Dumping AST Record Layout
         0 | struct packed_pkt
         0 |   uint8_t kind
         1 |   uint32_t len
           | [sizeof=5, align=1]

*** Dumping AST Record Layout
         0 | union msg_payload
         0 |   uint32_t u32
         0 |   uint64_t u64
           | [sizeof=8, align=8]

*** Dumping AST Record Layout
         0 | struct bitfield_flags
     0:0-2 |   unsigned int mode
     0:3-7 |   unsigned int priv
           | [sizeof=4, align=4]
"""

SAMPLE_DUMP_B = """*** Dumping AST Record Layout
         0 | struct inner_hdr
         0 |   uint32_t magic
         4 |   uint32_t flags
           | [sizeof=8, align=4]

*** Dumping AST Record Layout
         0 | struct bh_process_desc
         0 |   struct inner_hdr hdr
         8 |   uint8_t state
        16 |   uint64_t pid
        24 |   uint64_t generation
           | [sizeof=32, align=8]

*** Dumping AST Record Layout
         0 | struct packed_pkt
         0 |   uint8_t kind
           | [sizeof=1, align=1]
"""


class StructLayoutTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp = Path(self._tmp.name)

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _write(self, name: str, content: str) -> Path:
        p = self.tmp / name
        p.write_text(content, encoding="utf-8")
        return p

    def _run(self, argv: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = sl.main(argv)
        return rc, out.getvalue(), err.getvalue()

    def test_analyze_natural_nested_packed_union_bitfield_and_estimates(self) -> None:
        p = self._write("a.layout", SAMPLE_DUMP_A)
        rc, out, _ = self._run([
            "analyze", str(p),
            "--count", "bh_process_desc=1000",
            "--format", "json",
        ])
        self.assertEqual(rc, 0)
        data = json.loads(out)
        recs = data["records"]

        self.assertEqual(recs["inner_hdr"]["sizeof_bytes"], 8)
        self.assertEqual(recs["inner_hdr"]["align_bytes"], 4)
        self.assertFalse(recs["inner_hdr"]["packed"])

        # Nested struct size is known (8), so padding after nested hdr -> state is 0
        self.assertEqual(recs["bh_process_desc"]["sizeof_bytes"], 24)
        self.assertEqual(recs["bh_process_desc"]["fields"][0]["size_bytes"], 8)
        self.assertEqual(recs["bh_process_desc"]["fields"][0]["padding_after_bytes"], 0)

        self.assertTrue(recs["packed_pkt"]["packed"])
        self.assertEqual(recs["packed_pkt"]["sizeof_bytes"], 5)

        self.assertEqual(recs["msg_payload"]["kind"], "union")
        self.assertIsNone(recs["msg_payload"]["internal_padding_bytes"])

        self.assertEqual(recs["bitfield_flags"]["fields"][0]["bitfield_range"], "0-2")
        self.assertIsNone(recs["bitfield_flags"]["internal_padding_bytes"])

        est = data["memory_estimates"]["bh_process_desc"]
        self.assertTrue(est["estimate_only"])
        self.assertEqual(est["estimated_total_bytes"], 24000)

    def test_compare_size_increase_reduction_offset_and_abi_risk(self) -> None:
        pa = self._write("a.layout", SAMPLE_DUMP_A)
        pb = self._write("b.layout", SAMPLE_DUMP_B)
        rc, out, _ = self._run([
            "compare", str(pa), str(pb),
            "--count", "bh_process_desc=10000",
            "--max-size-growth-bytes", "4",
            "--fail-on-abi-risk",
            "--format", "json",
        ])
        self.assertEqual(rc, 1)
        diff = json.loads(out)
        by_name = {c["name"]: c for c in diff["changes"]}
        self.assertEqual(by_name["bh_process_desc"]["size_delta_bytes"], 8)
        self.assertEqual(by_name["bh_process_desc"]["estimated_storage_delta_bytes"], 80000)
        self.assertEqual(by_name["bh_process_desc"]["added_members"], ["generation"])
        self.assertEqual(by_name["packed_pkt"]["size_delta_bytes"], -4)
        self.assertEqual(by_name["packed_pkt"]["removed_members"], ["len"])
        self.assertEqual(len(diff["potential_abi_changes"]), 1)
        self.assertEqual(diff["threshold_violations"][0]["name"], "bh_process_desc")

    def test_ambiguous_records_and_missing_invalid_layouts(self) -> None:
        amb = self._write("amb.layout", """
         0 | struct dup_s
         0 |   int a
           | [sizeof=4, align=4]
         0 | struct dup_s
         0 |   long a
           | [sizeof=8, align=8]
""")
        rc, out, _ = self._run(["analyze", str(amb), "--format", "json"])
        self.assertEqual(rc, 2)
        self.assertEqual(json.loads(out)["ambiguous_identities"], ["dup_s"])

        missing = self.tmp / "nope.layout"
        rc_m, _, _ = self._run(["analyze", str(missing)])
        self.assertEqual(rc_m, 2)

        bad = self._write("bad.layout", "no layout records here")
        rc_b, _, _ = self._run(["analyze", str(bad)])
        self.assertEqual(rc_b, 2)

    def test_different_target_metadata_warns(self) -> None:
        pa = self._write("a.json", json.dumps(sl.parse_clang_record_layouts(SAMPLE_DUMP_A, "a", target="x86_64")))
        pb = self._write("b.json", json.dumps(sl.parse_clang_record_layouts(SAMPLE_DUMP_A, "b", target="arm64")))
        rc, out, _ = self._run(["compare", str(pa), str(pb), "--format", "json"])
        self.assertEqual(rc, 0)
        diff = json.loads(out)
        self.assertTrue(any("target" in w for w in diff["warnings"]))

    def test_deterministic_json_output(self) -> None:
        pa = self._write("a.layout", SAMPLE_DUMP_A)
        rc1, out1, _ = self._run(["analyze", str(pa), "--format", "json"])
        rc2, out2, _ = self._run(["analyze", str(pa), "--format", "json"])
        self.assertEqual(rc1, 0)
        self.assertEqual(out1, out2)

    @unittest.skipUnless(shutil.which("clang"), "clang not installed")
    def test_optional_live_clang_probe(self) -> None:
        c_file = self._write("probe.c", """
#include <stdint.h>
struct padded_probe {
    uint8_t a;
    uint64_t b;
    uint8_t c;
};
unsigned long probe_size(void) { return sizeof(struct padded_probe); }
""")
        rc, out, err = self._run(["analyze", str(c_file), "--target", "x86_64-unknown-linux-gnu", "--format", "json"])
        self.assertEqual(rc, 0, msg=err)
        data = json.loads(out)
        self.assertEqual(data["records"]["padded_probe"]["sizeof_bytes"], 24)
        self.assertEqual(data["records"]["padded_probe"]["align_bytes"], 8)


if __name__ == "__main__":
    unittest.main()
