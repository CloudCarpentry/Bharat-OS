import datetime
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import yaml

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from tools.bench.linux_kernel_image import detect_image_kind, normalize_kernel_image
from tools.bench.run_arch_comparison import (
    ARCHS,
    BHARAT_ONLY_LINUX_METRICS,
    BLOCKED_IMAGE,
    BLOCKED_TOOLCHAIN,
    BootError,
    BootTimeoutError,
    CONFIG_BY_ID,
    CONFIG_IDS,
    EXPECTED_LINUX_METRICS,
    FAIL_BENCHMARK,
    FAIL_BOOT,
    FAIL_BUILD,
    PARTIAL,
    PASS,
    PARTIAL as STATUS_PARTIAL,
    TIMEOUT,
    UNSUPPORTED,
    BlockedImageError,
    BlockedToolchainError,
    build_actual_linux_qemu_cmd,
    build_rtos_qemu_cmd,
    classify_error,
    collect_phase_metadata,
    exit_code_for_mode,
    find_rtos_image,
    format_markdown,
    hardware_alignment,
    markdown_escape,
    merge_reports,
    parse_costs,
    parse_linux_bench,
    parse_linux_runtime,
    parse_memory_kib,
    parse_rtos_bench,
    parse_tails,
    probe_compiler,
    run_qemu_capture,
    select_configs,
    strict_failures,
    summarize_boot_metrics,
    validate_linux_output,
    validate_linux_runtime,
    validate_pinned_kernel,
)
from tools.bench.run_bench_diff import NEEDS_SEVERAL_CPUS, as_table, compare, judge

LOG = """LINUX_BENCH_BOOT: start
LINUX_BENCH_SYS: kernel=6.8.0-163-generic machine=aarch64 cpus_online=4 batches=21 singles=1000 slow_batch_ops=100
LINUX_BENCH_TAIL: thread_start_and_join 1000 130.00 180.50 260.00
LINUX_BENCH_COST: thread_start_and_join 2100 0 4200 21 2100 -1
LINUX_BENCH: thread_start_and_join 138.60
LINUX_BENCH_MEMORY: 17144
LINUX_BENCH: DONE
"""


def complete_linux_log(kernel="6.8.0-163-generic", cpus=4, metrics=None, phase="actual-linux"):
    lines = ["LINUX_BENCH_BOOT: start",
             f"LINUX_BENCH_SYS: kernel={kernel} machine=aarch64 cpus_online={cpus} "
             "batches=21 singles=1000 slow_batch_ops=100"]
    names = list(EXPECTED_LINUX_METRICS)
    if phase == "bharat-linux":
        names += list(BHARAT_ONLY_LINUX_METRICS)
    for name in names:
        lines.append(f"LINUX_BENCH: {name} 1.00")
    lines.append("LINUX_BENCH: DONE")
    return "\n".join(lines) + "\n"


def report_entry(**overrides):
    stages = {name: {"status": PASS, "detail": ""} for name in ("image", "build", "boot", "benchmark")}
    entry = {
        "status": PASS,
        "detail": "",
        "metrics": {name: 1.0 for name in EXPECTED_LINUX_METRICS},
        "stages": stages,
        "runtime": {"kernel": "6.8.0-163-generic", "machine": "aarch64", "cpus_online": 4},
    }
    entry.update(overrides)
    return entry


def write_report(tmp, name, data):
    path = Path(tmp) / name
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def base_report(**overrides):
    now = datetime.datetime.now(datetime.timezone.utc).isoformat().replace("+00:00", "Z")
    data = {
        "schema_version": 2,
        "generated_at": now,
        "commit": "abc123",
        "qemu": "QEMU emulator version 10.2.1",
        "host": "Linux x86_64",
        "environment": {"toolchains": [{"name": "aarch64-linux-gnu-gcc", "version": "13.3.0"}]},
        "bharat_native": {},
        "bharat_linux_personality": {},
        "actual_linux": {},
        "rtos_comparison": {},
    }
    data.update(overrides)
    return data


class LinuxBenchCostTest(unittest.TestCase):
    def test_counts_are_for_one_operation(self):
        self.assertEqual(parse_costs(LOG), {"thread_start_and_join": {
            "faults": 0.0, "waits": 2.0, "preempts": 0.01, "moves": 1.0, "flushes": None}})
        self.assertEqual(parse_memory_kib(LOG), 17144)
        self.assertEqual(parse_linux_bench(LOG), {"thread_start_and_join": 138.6})
        self.assertEqual(parse_tails(LOG), {"thread_start_and_join": {
            "samples": 1000, "p50": 130.0, "p95": 180.5, "p99": 260.0}})
        self.assertEqual(parse_linux_runtime(LOG), {
            "kernel": "6.8.0-163-generic", "machine": "aarch64", "cpus_online": 4,
            "batches": 21, "singles": 1000, "slow_batch_ops": 100})

    def test_old_logs_have_no_counts(self):
        text = "LINUX_BENCH: yield 2.00\n"
        self.assertEqual(parse_costs(text), {})
        self.assertIsNone(parse_memory_kib(text))

    def test_puts_the_three_systems_side_by_side(self):
        entry = {"status": "PASS", "metrics": {**parse_linux_bench(LOG), "signal_to_itself": 37.5},
                 "costs": parse_costs(LOG), "tails": parse_tails(LOG), "most_memory_kib": 17144}
        report = {"host": "x", "commit": "y",
                  "bharat_native": {"x86_64": {"status": "PASS", "operations": {
                      "program_on_cpu0.thread_start_and_join.same_cpu": {"median_ns": 130000}},
                      "tails": {"program_on_cpu0.thread_start_and_join.same_cpu": {
                          "samples": 201, "p50_ns": 131000, "p95_ns": 140000, "p99_ns": 150000}}}},
                  "bharat_linux_personality": {"x86_64": entry},
                  "actual_linux": {"x86_64": {"status": "PASS",
                                              "metrics": {"thread_start_and_join": 681.0}}}}
        text = format_markdown(report)
        self.assertIn("| `thread_start_and_join` | 130.00 | 138.60 | 681.00 | 0.0 / - | 2.0 / - |",
                      text)
        self.assertIn("| `thread_start_and_join` | 131.0 / 140.0 / 150.0 | 130.0 / 180.5 / 260.0 | - |"
                      " 201 / 1000 / - |", text)
        self.assertIn("| `signal_to_itself` | unsupported | 37.50 | - |", text)
        self.assertIn("- `signal_to_itself`: unsupported: the native interface has no notification",
                      text)
        self.assertEqual(text.count("### x86_64"), 1)
        for arch in ARCHS[1:]:
            self.assertNotIn(f"### {arch}\n", text)
        self.assertIn("Native mappings are analogous", text)

    def test_matrix_covers_mmu_full_mmu_lite_and_mpu(self):
        self.assertEqual(
            CONFIG_IDS,
            [
                "x86_64-mmu-full",
                "arm64-mmu-full",
                "riscv64-mmu-full",
                "arm32-mmu-lite",
                "arm32-mpu",
                "riscv32-mmu-lite",
                "riscv32-mpu",
            ],
        )
        self.assertEqual(
            [c.config_id for c in select_configs(archs=["arm32"])],
            ["arm32-mmu-lite", "arm32-mpu"],
        )
        self.assertEqual(
            [c.config_id for c in select_configs(archs=["riscv32"])],
            ["riscv32-mmu-lite", "riscv32-mpu"],
        )
        self.assertEqual(
            [c.config_id for c in select_configs(memory_models=["mpu"])],
            ["arm32-mpu", "riscv32-mpu"],
        )
        self.assertEqual(CONFIG_BY_ID["arm32-mpu"].cpus, 2)
        self.assertEqual(CONFIG_BY_ID["riscv32-mmu-lite"].cpus, 4)

    def test_qemu_command_uses_windows_and_linux_headless_flags(self):
        cfg = CONFIG_BY_ID["x86_64-mmu-full"]
        win_cmd = build_actual_linux_qemu_cmd(
            cfg, Path("vmlinuz-x86_64"), Path("initrd"), "qemu-system-x86_64", windows=True
        )
        linux_cmd = build_actual_linux_qemu_cmd(
            cfg, Path("vmlinuz-x86_64"), Path("initrd"), "qemu-system-x86_64", windows=False
        )
        self.assertIn("-display", win_cmd)
        self.assertIn("none", win_cmd)
        self.assertIn("-serial", win_cmd)
        self.assertNotIn("-nographic", win_cmd)
        self.assertIn("-nographic", linux_cmd)

    def test_format_markdown_supports_config_ids(self):
        report = {
            "host": "Windows AMD64",
            "commit": "abc123",
            "qemu": "QEMU emulator version 11.2.0",
            "bharat_native": {
                "arm32-mpu": {
                    "status": "PASS",
                    "operations": {"kernel.yield": {"median_ns": 2500}},
                },
                "riscv32-mmu-lite": {
                    "status": "PASS",
                    "operations": {"kernel.yield": {"median_ns": 3100}},
                },
            },
            "bharat_linux_personality": {
                "arm32-mpu": {"status": "UNSUPPORTED (no arm32 MPU Linux personality)"},
                "riscv32-mmu-lite": {"status": "UNSUPPORTED (no riscv32 Linux personality)"},
            },
            "actual_linux": {
                "arm32-mpu": {"status": "BLOCKED: missing Linux kernel"},
                "riscv32-mmu-lite": {"status": "BLOCKED: missing Linux kernel"},
            },
        }
        md = format_markdown(report)
        self.assertIn("| `arm32-mpu` | `arm32` | `mpu` | 2 | PASS |", md)
        self.assertIn("| `riscv32-mmu-lite` | `riscv32` | `mmu-lite` | 4 | PASS |", md)
        self.assertIn("| Kernel: yield | 2.50 | 3.10 |", md)
        # Linux is not labelled as using Bharat MMU-Lite.
        self.assertIn("Bharat Memory Model", md)
        self.assertIn("Linux uses its own memory model", md)

    def test_mpu_configs_use_rtos_comparison_peer(self):
        self.assertEqual(CONFIG_BY_ID["arm32-mpu"].comparison_os, "rtos")
        self.assertEqual(CONFIG_BY_ID["riscv32-mpu"].comparison_os, "rtos")
        for cid in ("x86_64-mmu-full", "arm64-mmu-full", "riscv64-mmu-full", "arm32-mmu-lite", "riscv32-mmu-lite"):
            self.assertEqual(CONFIG_BY_ID[cid].comparison_os, "linux")

    def test_rtos_parsing_command_and_markdown_table(self):
        rtos_log = "RTOS_BENCH: yield 1.40\nRTOS_BENCH: thread_run.same_cpu 120.50\nRTOS_BENCH: DONE\n"
        parsed = parse_rtos_bench(rtos_log)
        self.assertEqual(parsed, {"yield": 1.4, "thread_run.same_cpu": 120.5})
        with self.assertRaises(ValueError):
            parse_rtos_bench("RTOS_BENCH: FAILED timeout\n")

        cfg = CONFIG_BY_ID["arm32-mpu"]
        cmd = build_rtos_qemu_cmd(cfg, Path("zephyr-arm32-mpu.elf"), "qemu-system-arm", windows=False)
        self.assertIn("-kernel", cmd)
        self.assertNotIn("-initrd", cmd)
        self.assertIn("mps3-an536", cmd)
        self.assertIn("cortex-r52", cmd)

        with tempfile.TemporaryDirectory() as tmp:
            img = Path(tmp) / "zephyr-arm32-mpu.elf"
            img.write_bytes(b"\x7fELF")
            found = find_rtos_image(Path(tmp), cfg, rtos_kind="auto")
            self.assertEqual(found, ("zephyr", img))

        report = {
            "host": "Linux x86_64",
            "commit": "abc123",
            "qemu": "QEMU emulator version 10.0.0",
            "bharat_native": {
                "arm32-mpu": {
                    "status": "PASS",
                    "operations": {"kernel.yield": {"median_ns": 2000}},
                },
            },
            "bharat_linux_personality": {
                "arm32-mpu": {"status": "UNSUPPORTED (no arm32 MPU Linux personality)"},
            },
            "actual_linux": {
                "arm32-mpu": {"status": "UNSUPPORTED (MPU target: compare against RTOS)"},
            },
            "rtos_comparison": {
                "arm32-mpu": {
                    "status": "PASS",
                    "rtos_kind": "zephyr",
                    "metrics": {"yield": 4.0},
                },
            },
        }
        md = format_markdown(report)
        self.assertIn("## Lower-Hardware MPU Comparison (Bharat-OS Native vs. RTOS)", md)
        self.assertIn("| `yield` | 2.00 | 4.00 | 2.00× |", md)
        self.assertIn("RTOS Peer (QEMU)", md)

    def test_summarize_boot_metrics_and_merge_reports(self):
        medians, stats = summarize_boot_metrics([
            {"syscall.getpid": 1.0, "yield": 2.0},
            {"syscall.getpid": 1.5, "yield": 2.5},
            {"syscall.getpid": 2.0, "yield": 3.0},
        ])
        self.assertEqual(medians["syscall.getpid"], 1.5)
        self.assertEqual(stats["syscall.getpid"]["boots"], 3)
        self.assertEqual(stats["syscall.getpid"]["min"], 1.0)
        self.assertEqual(stats["syscall.getpid"]["max"], 2.0)
        self.assertGreaterEqual(stats["syscall.getpid"]["p95"], 1.5)

        with tempfile.TemporaryDirectory() as tmp:
            p1 = write_report(tmp, "a.json", base_report(
                bharat_native={"x86_64-mmu-full": {"status": "PASS"}},
                kernel_manifest={"x86_64": {"kernel_file": "vmlinuz-x86_64", "package": "linux-image", "version": "6.12", "sha256": "aa", "status": "OK"}},
            ))
            p2 = write_report(tmp, "b.json", base_report(
                bharat_native={"arm32-mpu": {"status": "PASS"}},
                rtos_comparison={"arm32-mpu": {"status": "BLOCKED_IMAGE: missing RTOS image"}},
            ))
            merged = merge_reports([p1, p2])
            self.assertIn("x86_64-mmu-full", merged["bharat_native"])
            self.assertIn("arm32-mpu", merged["bharat_native"])
            self.assertIn("arm32-mpu", merged["rtos_comparison"])
            self.assertIn("x86_64", merged["kernel_manifest"])

    def test_manual_benchmark_ci_workflow_is_valid(self):
        wf_path = REPO / ".github/workflows/benchmark-comparison.yml"
        self.assertTrue(wf_path.is_file(), "missing manual benchmark CI workflow")
        wf = yaml.safe_load(wf_path.read_text(encoding="utf-8"))
        triggers = wf.get("on", wf.get(True, {}))
        self.assertIn("workflow_dispatch", triggers)
        self.assertNotIn("pull_request", triggers)
        self.assertNotIn("push", triggers)
        inputs = triggers["workflow_dispatch"]["inputs"]
        for key in ("phase", "profile", "boots", "timeout", "boot_timeout", "mode",
                    "fetch_linux_kernels", "rtos_kind"):
            self.assertIn(key, inputs)
        for job in ("plan-matrix", "benchmark", "aggregate-report"):
            self.assertIn(job, wf["jobs"])


class KernelImageTest(unittest.TestCase):
    def test_detects_arm64_raw_image_and_gzip_wrapper(self):
        raw = bytearray(0x40)
        raw[0x38:0x3C] = (0x644D5241).to_bytes(4, "little")
        self.assertEqual(detect_image_kind(bytes(raw), "arm64")[0], "arm64-image")
        # A gzip wrapper is normalized, never accepted as raw.
        import gzip
        wrapped = gzip.compress(bytes(raw))
        self.assertIsNone(detect_image_kind(wrapped, "arm64")[0])
        result = normalize_kernel_image(wrapped, "arm64")
        self.assertEqual(result["status"], "OK")
        self.assertEqual(result["format"], "arm64-image")
        self.assertTrue(result["changed"])

    def test_detects_riscv_pe_image_and_rejects_invalid(self):
        raw = bytearray(0x40)
        raw[0:2] = b"MZ"
        raw[0x38:0x3C] = b"RSC\x05"
        kind, detail = detect_image_kind(bytes(raw), "riscv64")
        self.assertEqual(kind, "riscv64-image")
        self.assertIn("PE/COFF", detail)
        result = normalize_kernel_image(b"not a kernel", "riscv64")
        self.assertEqual(result["status"], BLOCKED_IMAGE)
        self.assertIn("RSC05", result["detail"])

    def test_detects_x86_bzimage_and_arm32_zimage(self):
        x86 = bytearray(0x210)
        x86[0x202:0x206] = b"HdrS"
        self.assertEqual(detect_image_kind(bytes(x86), "x86_64")[0], "x86_64-bzimage")
        arm32 = bytearray(0x40)
        arm32[0x24:0x28] = (0x016F2818).to_bytes(4, "little")
        self.assertEqual(detect_image_kind(bytes(arm32), "arm32")[0], "arm32-zimage")
        self.assertEqual(normalize_kernel_image(b"MZ" + b"\0" * 100, "arm64")["status"], BLOCKED_IMAGE)


class ToolchainAndConfigTest(unittest.TestCase):
    def test_vector_toolchain_is_rejected(self):
        class FakeCompleted:
            def __init__(self, rc=0, stdout="", stderr=""):
                self.returncode = rc
                self.stdout = stdout
                self.stderr = stderr

        def fake_run(cmd, **kwargs):
            if "-dM" in cmd:
                return FakeCompleted(stdout="#define __riscv_vector 1\n")
            return FakeCompleted()

        with mock.patch("shutil.which", return_value="/fake/riscv64-linux-gnu-gcc"):
            with mock.patch("subprocess.run", side_effect=fake_run):
                with self.assertRaises(BlockedToolchainError) as ctx:
                    probe_compiler(("riscv64-linux-gnu-gcc",), arch="riscv64",
                                   require_no_vector=True, cache=False)
        self.assertIn("__riscv_vector", str(ctx.exception))
        self.assertEqual(classify_error(ctx.exception), BLOCKED_TOOLCHAIN)

    def test_missing_toolchain_is_blocked(self):
        with mock.patch("shutil.which", return_value=None):
            with self.assertRaises(BlockedToolchainError):
                probe_compiler(("does-not-exist-gcc",), cache=False)

    def test_arm64_configs_are_aligned(self):
        cfg = CONFIG_BY_ID["arm64-mmu-full"]
        self.assertEqual(cfg.actual_linux_machine, "virt,gic-version=2")
        self.assertEqual(cfg.actual_linux_memory, "1024M")
        self.assertEqual(cfg.cpus, 4)
        self.assertEqual(cfg.native_machine, "virt,gic-version=2")
        self.assertTrue(hardware_alignment(cfg)["aligned"])
        for cid in ("x86_64-mmu-full", "riscv64-mmu-full", "arm32-mmu-lite"):
            self.assertTrue(hardware_alignment(CONFIG_BY_ID[cid])["aligned"], cid)
        self.assertEqual(CONFIG_BY_ID["arm32-mpu"].actual_linux_memory, "256M")
        self.assertEqual(CONFIG_BY_ID["arm32-mpu"].cpus, 2)

    def test_peer_linux_is_not_bharat_mmu_lite(self):
        cfg = CONFIG_BY_ID["arm32-mmu-lite"]
        self.assertNotIn("MMU-Lite", cfg.comparison_os_label)
        alignment = hardware_alignment(cfg)
        self.assertIn("not Bharat-OS mmu-lite", alignment["memory_model_note"])

    def test_runtime_evidence_checks_kernel_and_online_cpus(self):
        text = complete_linux_log(kernel="6.8.0-163-generic", cpus=4)
        runtime = validate_linux_runtime(
            text, expected_cpus=4, expected_kernel_version="6.8.0-163.163"
        )
        self.assertEqual(runtime["cpus_online"], 4)
        with self.assertRaises(BootError):
            validate_linux_runtime(text, expected_cpus=2, expected_kernel_version="6.8.0-163.163")
        with self.assertRaises(BootError):
            validate_linux_runtime(text, expected_cpus=4, expected_kernel_version="7.0.0-43.43")
        with self.assertRaises(BootError):
            validate_linux_runtime("no marker\n", expected_cpus=4)


class StatusAndReportingTest(unittest.TestCase):
    def test_completion_and_expected_metrics_are_required(self):
        good = complete_linux_log()
        self.assertEqual(set(validate_linux_output(good, "actual-linux")), set(EXPECTED_LINUX_METRICS))
        with self.assertRaises(Exception) as ctx:
            validate_linux_output(good.replace("LINUX_BENCH: DONE", ""), "actual-linux")
        self.assertEqual(classify_error(ctx.exception), FAIL_BENCHMARK)
        with self.assertRaises(Exception) as ctx:
            validate_linux_output("LINUX_BENCH: yield 1.0\nLINUX_BENCH: DONE\n", "actual-linux")
        self.assertEqual(classify_error(ctx.exception), FAIL_BENCHMARK)
        # Bharat-only metrics are required for the Linux personality phase.
        with self.assertRaises(Exception):
            validate_linux_output(good, "bharat-linux")
        self.assertIn("fork_exit_wait.own_16mib_at_once",
                      validate_linux_output(complete_linux_log(phase="bharat-linux"), "bharat-linux"))

    def test_early_exit_and_timeouts_are_separate(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "qemu.log"
            # Early exit before boot marker -> FAIL_BOOT.
            with self.assertRaises(BootError) as ctx:
                run_qemu_capture(
                    [sys.executable, "-c", "print('qemu error'); raise SystemExit(1)"],
                    log, timeout=5, boot_timeout=2,
                )
            self.assertEqual(classify_error(ctx.exception), FAIL_BOOT)
            # Alive but silent until boot timeout.
            with self.assertRaises(BootTimeoutError) as ctx:
                run_qemu_capture(
                    [sys.executable, "-c", "import time; time.sleep(5)"],
                    log, timeout=1, boot_timeout=0.3,
                )
            self.assertEqual(classify_error(ctx.exception), TIMEOUT)
            # Prints boot marker, never completes -> benchmark timeout.
            script = ("import time,sys; print('LINUX_BENCH_BOOT: start', flush=True); "
                      "time.sleep(5)")
            with self.assertRaises(Exception) as ctx:
                run_qemu_capture(
                    [sys.executable, "-c", script], log, timeout=0.4, boot_timeout=1,
                )
            self.assertEqual(classify_error(ctx.exception), TIMEOUT)
            self.assertTrue(log.is_file())
            self.assertTrue(log.read_text())

    def test_missing_image_and_invalid_format_are_blocked_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            kernel = Path(tmp) / "vmlinuz-riscv64"
            spec = {"kernels": {"riscv64": {"version": "7.0.0-43", "package": "linux-image"}}}
            with self.assertRaises(BlockedImageError):
                validate_pinned_kernel(spec, "riscv64", None)
            kernel.write_text("not a kernel")
            # The runner validates through the same helper used by tests.
            from tools.bench.run_arch_comparison import run_actual_linux
            cfg = CONFIG_BY_ID["riscv64-mmu-full"]
            with mock.patch("shutil.which", side_effect=lambda name: "/usr/bin/" + name):
                with mock.patch("tools.bench.run_arch_comparison.find_emulator", return_value="qemu"):
                    with self.assertRaises(BlockedImageError) as ctx:
                        run_actual_linux(cfg, Path(tmp), Path("bench.c"), 5, Path(tmp) / "x.log",
                                         kernel_manifest_entry={"status": "OK", "version": "7.0.0-43"})
            self.assertEqual(classify_error(ctx.exception), BLOCKED_IMAGE)

    def test_pinned_kernel_rejects_new_version(self):
        spec = {"kernels": {"arm64": {"version": "6.8.0-163.163", "package": "pkg", "sha256": "aa"}}}
        good = {"status": "OK", "version": "6.8.0-163.163", "package": "pkg", "sha256": "aa"}
        self.assertIs(validate_pinned_kernel(spec, "arm64", good), spec["kernels"]["arm64"])
        with self.assertRaises(BlockedImageError) as ctx:
            validate_pinned_kernel(spec, "arm64", {**good, "version": "6.8.0-999.999"})
        self.assertIn("does not match pinned", str(ctx.exception))
        with self.assertRaises(BlockedImageError):
            validate_pinned_kernel(spec, "arm64", {**good, "sha256": "bb"})
        with self.assertRaises(BlockedImageError):
            validate_pinned_kernel(spec, "riscv64", good)

    def test_markdown_escapes_pipes_in_rtos_failures(self):
        report = {
            "host": "Linux x86_64", "commit": "abc", "qemu": "QEMU 10.2.1",
            "actual_linux": {
                "arm32-mpu": {
                    "status": "BLOCKED_IMAGE",
                    "detail": "missing zephyr|freertos|rtems image\nline two",
                    "stages": {"image": {"status": "BLOCKED_IMAGE",
                                         "detail": "expected zephyr|freertos|rtems-arm32-mpu.elf"}},
                }
            },
            "rtos_comparison": {
                "arm32-mpu": {"status": "PARTIAL", "detail": "zephyr|freertos failed"}
            },
        }
        md = format_markdown(report)
        self.assertIn("zephyr\\|freertos\\|rtems", md)
        self.assertNotIn("zephyr|freertos|rtems", md)
        self.assertIn("<br>", md)
        self.assertIn("BLOCK_IMG", md)
        self.assertIn("## Diagnostic Evidence", md)

    def test_merge_rejects_incompatible_duplicate_and_stale_reports(self):
        now = datetime.datetime(2026, 12, 30, 12, 0, tzinfo=datetime.timezone.utc)
        fresh = {
            "schema_version": 2, "generated_at": "2026-12-30T11:00:00Z",
            "commit": "abc", "qemu": "QEMU 10.2.1", "host": "Linux",
            "environment": {"toolchains": [{"name": "gcc", "version": "13"}]},
        }
        with tempfile.TemporaryDirectory() as tmp:
            p1 = write_report(tmp, "a.json", {**fresh, "actual_linux": {"arm64-mmu-full": {"status": "PASS"}}})
            # Duplicate evidence.
            p_dup = write_report(tmp, "b.json", {**fresh, "actual_linux": {"arm64-mmu-full": {"status": "PASS"}}})
            with self.assertRaises(ValueError) as ctx:
                merge_reports([p1, p_dup], now=now)
            self.assertIn("duplicate evidence", str(ctx.exception))
            # Different commit.
            p_commit = write_report(tmp, "c.json", {**fresh, "commit": "other",
                                                    "actual_linux": {"riscv64-mmu-full": {"status": "PASS"}}})
            with self.assertRaises(ValueError) as ctx:
                merge_reports([p1, p_commit], now=now)
            self.assertIn("commit", str(ctx.exception))
            # Different QEMU version.
            p_qemu = write_report(tmp, "d.json", {**fresh, "qemu": "QEMU 9.0",
                                                  "actual_linux": {"riscv64-mmu-full": {"status": "PASS"}}})
            with self.assertRaises(ValueError) as ctx:
                merge_reports([p1, p_qemu], now=now)
            self.assertIn("qemu", str(ctx.exception))
            # Different toolchains.
            p_tc = write_report(tmp, "e.json", {**fresh, "environment": {"toolchains": [{"name": "gcc", "version": "15"}]},
                                                "actual_linux": {"riscv64-mmu-full": {"status": "PASS"}}})
            with self.assertRaises(ValueError) as ctx:
                merge_reports([p1, p_tc], now=now)
            self.assertIn("environment", str(ctx.exception))
            # Stale report.
            p_old = write_report(tmp, "f.json", {**fresh, "generated_at": "2026-12-20T00:00:00Z",
                                                 "actual_linux": {"riscv64-mmu-full": {"status": "PASS"}}})
            with self.assertRaises(ValueError) as ctx:
                merge_reports([p1, p_old], now=now)
            self.assertIn("stale", str(ctx.exception))
            # Missing metadata.
            p_none = write_report(tmp, "g.json", {"actual_linux": {"riscv64-mmu-full": {"status": "PASS"}}})
            with self.assertRaises(ValueError):
                merge_reports([p1, p_none], now=now)
            # Compatible merge succeeds.
            p_ok = write_report(tmp, "h.json", {**fresh, "actual_linux": {"riscv64-mmu-full": {"status": "PASS"}}})
            merged = merge_reports([p1, p_ok], now=now)
            self.assertIn("arm64-mmu-full", merged["actual_linux"])
            self.assertIn("riscv64-mmu-full", merged["actual_linux"])

    def test_merge_allows_none_peer_memory_model_for_bharat_phases(self):
        now = datetime.datetime(2026, 12, 30, 12, 0, tzinfo=datetime.timezone.utc)
        fresh = {
            "schema_version": 2, "generated_at": "2026-12-30T11:00:00Z",
            "commit": "abc", "qemu": "QEMU 10.2.1", "host": "Linux",
            "environment": {"toolchains": []},
        }
        arm32_cfg = CONFIG_BY_ID["arm32-mmu-lite"]
        arm32_mpu_cfg = CONFIG_BY_ID["arm32-mpu"]
        with tempfile.TemporaryDirectory() as tmp:
            p_lite = write_report(tmp, "arm32-mmu-lite.json", {
                **fresh,
                "bharat_native": {
                    "arm32-mmu-lite": {
                        "status": PASS,
                        "metadata": collect_phase_metadata(arm32_cfg, "native", qemu_version="QEMU 10.2.1"),
                    }
                },
                "bharat_linux_personality": {
                    "arm32-mmu-lite": {
                        "status": PASS,
                        "metadata": collect_phase_metadata(arm32_cfg, "bharat-linux", qemu_version="QEMU 10.2.1"),
                    }
                },
                "actual_linux": {
                    "arm32-mmu-lite": {
                        "status": PASS,
                        "metadata": collect_phase_metadata(arm32_cfg, "actual-linux", qemu_version="QEMU 10.2.1"),
                    }
                },
                "rtos_comparison": {
                    "arm32-mmu-lite": {
                        "status": UNSUPPORTED,
                        "metadata": collect_phase_metadata(arm32_cfg, "rtos", qemu_version="QEMU 10.2.1"),
                    }
                },
            })
            p_mpu = write_report(tmp, "arm32-mpu.json", {
                **fresh,
                "bharat_native": {
                    "arm32-mpu": {
                        "status": PASS,
                        "metadata": collect_phase_metadata(arm32_mpu_cfg, "native", qemu_version="QEMU 10.2.1"),
                    }
                },
                "actual_linux": {
                    "arm32-mpu": {
                        "status": UNSUPPORTED,
                        "metadata": collect_phase_metadata(arm32_mpu_cfg, "actual-linux", qemu_version="QEMU 10.2.1"),
                    }
                },
                "rtos_comparison": {
                    "arm32-mpu": {
                        "status": BLOCKED_IMAGE,
                        "metadata": collect_phase_metadata(arm32_mpu_cfg, "rtos", qemu_version="QEMU 10.2.1"),
                    }
                },
            })
            merged = merge_reports([p_lite, p_mpu], now=now)
            self.assertEqual(merged["bharat_native"]["arm32-mmu-lite"]["status"], PASS)
            self.assertEqual(merged["actual_linux"]["arm32-mmu-lite"]["status"], PASS)
            self.assertEqual(merged["rtos_comparison"]["arm32-mpu"]["status"], BLOCKED_IMAGE)

            # Peer memory model mismatch between peer sections is still rejected.
            bad_peer_meta = collect_phase_metadata(arm32_cfg, "rtos", qemu_version="QEMU 10.2.1")
            bad_peer_meta["memory_model"]["peer"] = "rtos-native"
            p_bad_peer = write_report(tmp, "bad-peer.json", {
                **fresh,
                "actual_linux": {
                    "arm32-mmu-lite": {
                        "status": PASS,
                        "metadata": collect_phase_metadata(arm32_cfg, "actual-linux", qemu_version="QEMU 10.2.1"),
                    }
                },
                "rtos_comparison": {
                    "arm32-mmu-lite": {
                        "status": UNSUPPORTED,
                        "metadata": bad_peer_meta,
                    }
                },
            })
            with self.assertRaises(ValueError) as ctx:
                merge_reports([p_bad_peer], now=now)
            self.assertIn("incompatible peer memory model", str(ctx.exception))

    def test_strict_and_report_only_exit_codes(self):
        good = base_report(
            bharat_native={"x86_64-mmu-full": {"status": PASS, "operations": {"kernel.yield": {}},
                                               "stages": {name: {"status": PASS} for name in ("build", "boot", "benchmark")}}},
        )
        good["actual_linux"] = {"arm64-mmu-full": report_entry()}
        self.assertEqual(exit_code_for_mode(good, strict=False, phases=["actual-linux"],
                                            wanted_configs=["arm64-mmu-full"]), 0)
        self.assertEqual(exit_code_for_mode(good, strict=True, phases=["actual-linux"],
                                            wanted_configs=["arm64-mmu-full"]), 0)
        bad = base_report(actual_linux={"arm64-mmu-full": {
            "status": FAIL_BOOT, "detail": "early exit", "stages": {"boot": {"status": FAIL_BOOT}}
        }})
        self.assertEqual(exit_code_for_mode(bad, strict=False, phases=["actual-linux"],
                                            wanted_configs=["arm64-mmu-full"]), 0)
        self.assertEqual(exit_code_for_mode(bad, strict=True, phases=["actual-linux"],
                                            wanted_configs=["arm64-mmu-full"]), 1)
        # Missing entry and incomplete evidence also fail strict.
        missing = base_report()
        self.assertEqual(exit_code_for_mode(missing, strict=True, phases=["actual-linux"],
                                            wanted_configs=["arm64-mmu-full"]), 1)
        incomplete = base_report(actual_linux={"arm64-mmu-full": report_entry(
            metrics={"syscall.getpid": 1.0},
            stages={"image": {"status": PASS}, "build": {"status": PASS},
                    "boot": {"status": PASS}, "benchmark": {"status": PASS}},
        )})
        failures = strict_failures(incomplete, ["actual-linux"], ["arm64-mmu-full"])
        self.assertTrue(failures)
        self.assertIn("missing expected metrics", failures[0]["detail"])
        # By-design UNSUPPORTED is accepted by strict.
        unsupported = base_report(actual_linux={"arm32-mpu": {"status": UNSUPPORTED}})
        self.assertEqual(exit_code_for_mode(unsupported, strict=True, phases=["actual-linux"],
                                            wanted_configs=["arm32-mpu"]), 0)
        # PARTIAL fails strict.
        partial = base_report(actual_linux={"arm64-mmu-full": report_entry(status=PARTIAL)})
        self.assertEqual(exit_code_for_mode(partial, strict=True, phases=["actual-linux"],
                                            wanted_configs=["arm64-mmu-full"]), 1)


class BenchDiffTest(unittest.TestCase):
    def test_a_loss_is_larger_than_the_limit_in_every_boot(self):
        self.assertEqual(judge([125, 130, 128], [644, 671, 650], 1.3), "slower")
        self.assertEqual(judge([644, 671, 650], [125, 130, 128], 1.3), "faster")
        self.assertEqual(judge([100, 100, 100], [120, 121, 122], 1.3), "")
        self.assertEqual(judge([100, 101, 102], [101, 140, 150], 1.3), "")

    def test_compares_only_what_both_measured(self):
        result = compare([{"a": 1.0, "gone": 1.0}], [{"a": 2.0, "new": 1.0}], 1.3)
        self.assertEqual(list(result), ["a"])
        self.assertEqual(result["a"]["verdict"], "slower")
        self.assertIn("| `a` | 1.00 | 2.00 | 2.00 | slower |", as_table("x", result))

    def test_instructions_are_counted_where_one_cpu_is_enough(self):
        for name in ("yield", "syscall.getpid", "program_on_cpu1.ipc_round_trip.at_home",
                     "kernel.thread_run.same_cpu"):
            self.assertIsNone(NEEDS_SEVERAL_CPUS.search(name), name)
        for name in ("kernel.thread_run.other_cpu", "kernel.load.thread_move.cpus_4",
                     "program_on_cpu0.syscall.away", "compute_and_call.threads_4"):
            self.assertIsNotNone(NEEDS_SEVERAL_CPUS.search(name), name)

    def test_nothing_measured_is_no_loss(self):
        self.assertEqual(judge([0.0], [0.0], 1.3), "")


if __name__ == "__main__":
    unittest.main()
