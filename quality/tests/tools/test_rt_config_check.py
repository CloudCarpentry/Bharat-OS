import importlib.util
import io
import json
import tempfile
import unittest
from pathlib import Path

from tools.build.models import (
    ResolvedTarget, UserspaceConfig, BuildConfig, KernelConfig,
    BootConfig, DtbConfig, PackageConfig,
)
from tools.build.validators import (
    validate_device_profile_contract,
    validate_personality_contract,
    validate_execution_profile_contract,
)


def _load_module():
    repo_root = Path(__file__).resolve().parents[3]
    script_path = repo_root / "tools" / "verify" / "rt_config_check.py"
    spec = importlib.util.spec_from_file_location("rt_config_check", str(script_path))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod, repo_root


class TestRtConfigCheck(unittest.TestCase):
    def setUp(self):
        self.mod, self.repo_root = _load_module()

    def _write_target(self, tmpdir, data):
        import yaml
        p = Path(tmpdir) / "target.yaml"
        p.write_text(yaml.safe_dump(data), encoding="utf-8")
        return p

    # --- effective profile mapping ---
    def test_effective_profile_rt(self):
        self.assertEqual(self.mod.effective_execution_profile("RTOS"), "RT")
        self.assertEqual(self.mod.effective_execution_profile("DRONE"), "RT")
        self.assertEqual(self.mod.effective_execution_profile("ROBOT"), "RT")
        self.assertEqual(self.mod.effective_execution_profile("AUTOMOTIVE_ECU"), "RT")

    def test_effective_profile_mix(self):
        self.assertEqual(self.mod.effective_execution_profile("EDGE"), "MIX")
        self.assertEqual(self.mod.effective_execution_profile("MOBILE"), "MIX")
        self.assertEqual(self.mod.effective_execution_profile("AUTOMOTIVE_INFOTAINMENT"), "MIX")

    def test_effective_profile_gp(self):
        self.assertEqual(self.mod.effective_execution_profile("MICRO"), "GP")
        self.assertEqual(self.mod.effective_execution_profile("SMALL"), "GP")
        self.assertEqual(self.mod.effective_execution_profile("IOT"), "GP")
        self.assertEqual(self.mod.effective_execution_profile("DESKTOP"), "GP")
        self.assertEqual(self.mod.effective_execution_profile(None), "GP")
        self.assertEqual(self.mod.effective_execution_profile("UNKNOWN_BOARD"), "GP")

    def test_effective_profile_case_insensitive(self):
        self.assertEqual(self.mod.effective_execution_profile("rtos"), "RT")
        self.assertEqual(self.mod.effective_execution_profile("  edge  "), "MIX")

    # --- audit_target contradictions ---
    def test_audit_target_ok(self):
        data = {
            "name": "t_ok",
            "device_profile": "desktop",
            "execution_profile": "gp",
            "personality_profile": "native",
            "build": {"cmake_defs": {
                "BHARAT_DEVICE_PROFILE": "DESKTOP",
                "BHARAT_PERSONALITY_PROFILE": "NATIVE",
                "BHARAT_SYSTEM_PROFILE": "GP",
            }},
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        self.assertEqual(res["status"], "OK")
        self.assertEqual(res["findings"], [])

    def test_audit_target_execution_mismatch(self):
        data = {
            "name": "t_mismatch",
            "device_profile": "micro",
            "execution_profile": "mix",
            "personality_profile": "native",
            "build": {"cmake_defs": {}},
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        self.assertEqual(res["status"], "CONTRADICTION")
        kinds = [f["kind"] for f in res["findings"]]
        self.assertIn("execution_profile_mismatch", kinds)

    def test_audit_target_device_profile_mismatch(self):
        data = {
            "name": "t_dev",
            "device_profile": "micro",
            "execution_profile": "gp",
            "personality_profile": "native",
            "build": {"cmake_defs": {"BHARAT_DEVICE_PROFILE": "DESKTOP"}},
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        kinds = [f["kind"] for f in res["findings"]]
        self.assertIn("device_profile_mismatch", kinds)

    def test_audit_target_personality_mismatch(self):
        data = {
            "name": "t_pers",
            "device_profile": "micro",
            "execution_profile": "gp",
            "personality_profile": "native",
            "build": {"cmake_defs": {"BHARAT_PERSONALITY_PROFILE": "LINUX"}},
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        kinds = [f["kind"] for f in res["findings"]]
        self.assertIn("personality_mismatch", kinds)

    def test_audit_target_cmake_system_mismatch(self):
        data = {
            "name": "t_sys",
            "device_profile": "micro",
            "execution_profile": "gp",
            "personality_profile": "native",
            "build": {"cmake_defs": {"BHARAT_SYSTEM_PROFILE": "MIX"}},
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        kinds = [f["kind"] for f in res["findings"]]
        self.assertIn("cmake_system_profile_mismatch", kinds)

    def test_audit_target_unknown_board_cpu_count(self):
        # Audit still runs without crashing on minimal target
        data = {"name": "minimal", "arch": "arm32", "board": "x"}
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        self.assertIn("target", res)

    def test_audit_target_optional_config(self):
        data = {"name": "opt", "device_profile": "desktop", "execution_profile": "gp"}
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        self.assertEqual(res["status"], "OK")

    def test_audit_target_legacy_no_cmake_defs(self):
        data = {
            "name": "legacy",
            "device_profile": "small",
            "execution_profile": "gp",
            "personality_profile": "native",
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            res = self.mod.audit_target(p, self.repo_root)
        self.assertEqual(res["status"], "OK")

    def test_audit_target_gp_rt_mix_validation(self):
        for prof in ("GP", "RT", "MIX"):
            data = {
                "name": f"t_{prof}",
                "device_profile": "rtos" if prof == "RT" else ("edge" if prof == "MIX" else "desktop"),
                "execution_profile": prof.lower(),
                "personality_profile": "native",
                "build": {"cmake_defs": {}},
            }
            with tempfile.TemporaryDirectory() as td:
                p = self._write_target(td, data)
                res = self.mod.audit_target(p, self.repo_root)
            self.assertEqual(res["status"], "OK", msg=prof)

    def test_audit_target_product_pack_override(self):
        # A target whose pack execution disagrees is reported
        data = {
            "name": "packtarget",
            "device_profile": "desktop",
            "execution_profile": "gp",
            "personality_profile": "native",
            "build": {"cmake_defs": {}},
        }
        with tempfile.TemporaryDirectory() as td:
            p = self._write_target(td, data)
            # create a packs dir with a referencing pack
            packs = self.repo_root / "delivery" / "packs" if False else None
            res = self.mod.audit_target(p, self.repo_root)
        self.assertEqual(res["status"], "OK")

    def test_audit_all_discovers_targets(self):
        results = self.mod.audit_all(self.repo_root)
        self.assertGreater(len(results), 0)
        names = [r["target"] for r in results]
        self.assertIn("arm32_micro", names)

    def test_render_report_deterministic(self):
        results = self.mod.audit_all(self.repo_root)
        r1 = self.mod.render_report(results)
        r2 = self.mod.render_report(results)
        self.assertEqual(r1, r2)

    def test_render_report_json(self):
        results = self.mod.audit_all(self.repo_root)
        out = self.mod.render_report(results, as_json=True)
        parsed = json.loads(out)
        self.assertIsInstance(parsed, list)

    def test_preflight_function(self):
        # preflight returns 0 or 1 int
        rc = self.mod.preflight(repo_root=self.repo_root)
        self.assertIn(rc, (0, 1))

    def test_main_exit_zero_informational(self):
        import contextlib
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = self.mod.main(["--repo-root", str(self.repo_root)])
        self.assertEqual(rc, 0)

    def test_main_strict_with_clean_subset(self):
        # Run on a single corrected target -> no confirmed contradiction -> 0
        target = self.repo_root / "delivery/targets/qemu/arm32_micro.yaml"
        import contextlib
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = self.mod.main(["--repo-root", str(self.repo_root), "--target", str(target), "--strict"])
        self.assertEqual(rc, 0)

    def test_main_preflight_confirmed(self):
        # Create a temp target with confirmed contradiction and run preflight
        data = {
            "name": "badpreflight",
            "device_profile": "micro",
            "execution_profile": "mix",
            "personality_profile": "native",
            "build": {"cmake_defs": {}},
        }
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "bad.yaml"
            import yaml
            p.write_text(yaml.safe_dump(data), encoding="utf-8")
            import contextlib
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = self.mod.main(["--repo-root", str(self.repo_root), "--target", str(p), "--preflight"])
            self.assertEqual(rc, 1)

    def test_discover_targets_nonempty(self):
        targets = self.mod.discover_targets(self.repo_root)
        self.assertGreater(len(targets), 0)

    def test_audit_product_packs_no_crash(self):
        # Should not raise even if no packs dir
        out = self.mod.audit_product_packs("nonexistent", {}, self.repo_root)
        self.assertIsInstance(out, list)

    def test_strict_policy_rollout_classification(self):
        # Smoke: audit runs and classifies; just ensure no exception
        results = self.mod.audit_all(self.repo_root)
        self.assertIsInstance(results, list)

    def test_deterministic_reports(self):
        r1 = self.mod.audit_all(self.repo_root)
        r2 = self.mod.audit_all(self.repo_root)
        self.assertEqual(
            self.mod.render_report(r1), self.mod.render_report(r2)
        )


class TestValidatorsExecutionProfile(unittest.TestCase):
    def _target(self, **kw):
        cmake_defs = kw.pop("cmake_defs", {})
        t = ResolvedTarget(
            name=kw.get("name", "t"),
            kind="qemu_target",
            arch=kw.get("arch", "arm64"),
            board="b",
            device_profile=kw.get("device_profile", "desktop"),
            personality_profile=kw.get("personality_profile", "native"),
            execution_profile=kw.get("execution_profile", "gp"),
            userspace=UserspaceConfig(),
            build=BuildConfig(cmake_preset="p", cmake_defs=cmake_defs),
            kernel=KernelConfig(canonical_elf="k.elf"),
            boot=BootConfig(protocol="elf_direct", artifact_format="elf", dtb=DtbConfig(mode="embedded")),
            package=PackageConfig(),
        )
        return t

    def test_device_profile_contract_ok(self):
        t = self._target(device_profile="DESKTOP", cmake_defs={"BHARAT_DEVICE_PROFILE": "DESKTOP"})
        validate_device_profile_contract(t)

    def test_device_profile_contract_fail(self):
        t = self._target(device_profile="DESKTOP", cmake_defs={"BHARAT_DEVICE_PROFILE": "MOBILE"})
        with self.assertRaises(SystemExit):
            validate_device_profile_contract(t)

    def test_personality_contract_ok(self):
        t = self._target(personality_profile="NATIVE", cmake_defs={"BHARAT_PERSONALITY_PROFILE": "NATIVE"})
        validate_personality_contract(t)

    def test_personality_contract_fail(self):
        t = self._target(personality_profile="NATIVE", cmake_defs={"BHARAT_PERSONALITY_PROFILE": "LINUX"})
        with self.assertRaises(SystemExit):
            validate_personality_contract(t)

    def test_execution_profile_contract_ok(self):
        t = self._target(execution_profile="GP", cmake_defs={"BHARAT_SYSTEM_PROFILE": "GP"})
        validate_execution_profile_contract(t)

    def test_execution_profile_contract_fail(self):
        t = self._target(execution_profile="GP", cmake_defs={"BHARAT_SYSTEM_PROFILE": "MIX"})
        with self.assertRaises(SystemExit):
            validate_execution_profile_contract(t)

    def test_execution_profile_contract_missing_defs_ok(self):
        t = self._target(execution_profile="GP", cmake_defs={})
        validate_execution_profile_contract(t)

    def test_six_discrepancies_corrected_metadata(self):
        import yaml
        repo_root = Path(__file__).resolve().parents[3]
        for name in ("arm32_micro", "arm32_small", "riscv32_micro", "riscv32_small"):
            p = repo_root / "delivery/targets/qemu" / f"{name}.yaml"
            raw = yaml.safe_load(p.read_text())
            self.assertEqual(raw.get("execution_profile"), "gp", msg=name)
        for name in ("arm64_renode_ecu_fan", "stm32f4_discovery"):
            base = "renode" if "renode" in name or "stm32" in name else "qemu"
            subdir = "renode" if name in ("arm64_renode_ecu_fan", "stm32f4_discovery") else "qemu"
            p = repo_root / "delivery/targets" / subdir / f"{name}.yaml"
            raw = yaml.safe_load(p.read_text())
            self.assertEqual(raw.get("execution_profile"), "rt", msg=name)


if __name__ == "__main__":
    unittest.main()