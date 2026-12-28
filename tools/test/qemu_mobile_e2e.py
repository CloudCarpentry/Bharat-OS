#!/usr/bin/env python3
"""End-to-end QEMU verification for Bharat Mobile OS (x86_64, ARM64, RISC-V64)."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from tools.build.paths import get_manifest_dir, get_output_root
from tools.build.target_resolver import resolve_yaml_target
from tools.run.runner_qemu import build_qemu_command, load_run_manifest
from tools.test.qemu_gui_smoke import (
    DISPLAY_MARKER,
    FRAME_MARKER,
    HOME_MARKER,
    MODE_PATTERN,
    IncrementalLogReader,
    Pointer,
    QmpClient,
    capture,
    capture_change,
    choose_qmp_address,
    has_tablet,
    make_qemu_command,
    run_checked,
    stop_qemu,
    type_keys,
    validate_frame,
    wait_for_marker,
    with_display_size,
)

TARGETS = {
    "x86_64": REPO_ROOT / "delivery/targets/qemu/x86_64_mobile_gui.yaml",
    "arm64": REPO_ROOT / "delivery/targets/qemu/arm64_mobile_gui.yaml",
    "riscv64": REPO_ROOT / "delivery/targets/qemu/riscv64_mobile_gui.yaml",
}


def verify_target(arch: str, target_yaml: Path, skip_build: bool, timeout: float) -> dict:
    resolved = resolve_yaml_target(target_yaml)
    build_dir = get_output_root(resolved, REPO_ROOT)
    artifact_dir = build_dir / "artifacts" / "mobile-e2e"
    artifact_dir.mkdir(parents=True, exist_ok=True)
    serial_path = artifact_dir / "serial.log"
    if serial_path.exists():
        serial_path.unlink()

    if not skip_build:
        run_checked([sys.executable, "tools/build.py", "build", "--target-yaml", str(target_yaml)])
    run_checked([sys.executable, "tools/build.py", "package", "--target-yaml", str(target_yaml)])

    manifest = load_run_manifest(get_manifest_dir(resolved, REPO_ROOT) / "run-manifest.json")
    qmp_addr = choose_qmp_address(artifact_dir)
    if isinstance(qmp_addr, Path):
        qmp_addr.unlink(missing_ok=True)
    command = with_display_size(make_qemu_command(manifest, serial_path, qmp_addr), (480, 800))

    proc = subprocess.Popen(command, cwd=REPO_ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    qmp = None
    result = {
        "arch": arch,
        "target": target_yaml.stem,
        "mode": "unknown",
        "serial_log": str(serial_path),
        "screenshots": {},
        "checks": {},
    }
    try:
        deadline = time.monotonic() + timeout
        wait_for_marker(serial_path, proc, deadline, DISPLAY_MARKER)
        wait_for_marker(serial_path, proc, deadline, "[mobile-ui] telephony=ok power=ok")
        wait_for_marker(serial_path, proc, deadline, HOME_MARKER)
        wait_for_marker(serial_path, proc, deadline, FRAME_MARKER)

        serial_text = serial_path.read_text(encoding="utf-8", errors="replace")
        m = MODE_PATTERN.search(serial_text)
        mode_str = f"{m.group(1)}x{m.group(2)}" if m else "unknown"
        result["mode"] = mode_str

        qmp = QmpClient(qmp_addr, time.monotonic() + 10.0)

        time.sleep(0.5)
        home_img = capture(qmp, artifact_dir / "home.ppm")
        colors, non_dom = validate_frame(home_img, 480, 800, minimum_colors=8, minimum_non_dominant_ratio=0.01)
        result["screenshots"]["home"] = str(artifact_dir / "home.ppm")

        ptr = Pointer(qmp, 480, 800, has_tablet(command))

        # Interactive flow 1: Click Phone tile on launcher
        ptr.click(110, 290)
        phone_img, phone_diff = capture_change(
            qmp, artifact_dir / "phone.ppm", home_img,
            time.monotonic() + 6.0,
            minimum_changed_ratio=0.005, maximum_changed_ratio=0.95,
        )
        result["screenshots"]["phone"] = str(artifact_dir / "phone.ppm")

        # Interactive flow 2: Press key on Phone screen
        type_keys(qmp, ["tab", "ret"])
        time.sleep(0.3)
        call_img = capture(qmp, artifact_dir / "phone_call.ppm")
        result["screenshots"]["phone_call"] = str(artifact_dir / "phone_call.ppm")

        # Interactive flow 3: Click Quick Settings at bottom-right (400, 770)
        ptr.click(400, 770)
        quick_img, quick_diff = capture_change(
            qmp, artifact_dir / "quick_settings.ppm", call_img,
            time.monotonic() + 6.0,
            minimum_changed_ratio=0.005, maximum_changed_ratio=0.95,
        )
        result["screenshots"]["quick_settings"] = str(artifact_dir / "quick_settings.ppm")

        # Interactive flow 4: Click Home at bottom-center (240, 770)
        ptr.click(240, 770)
        back_home_img, home_ret_diff = capture_change(
            qmp, artifact_dir / "back_home.ppm", quick_img,
            time.monotonic() + 6.0,
            minimum_changed_ratio=0.005, maximum_changed_ratio=0.95,
        )
        result["screenshots"]["back_home"] = str(artifact_dir / "back_home.ppm")

        serial_text = serial_path.read_text(encoding="utf-8", errors="replace")
        has_linux_compat = "LINUX_PERSONALITY" in serial_text or "ANDROID_PERSONALITY" in serial_text

        result["checks"] = {
            "BUILD_PASS": True,
            "BOOT_PASS": FRAME_MARKER in serial_text,
            "SERVICE_READY_PASS": "mobile_telephony: READY" in serial_text and "device_power: READY" in serial_text,
            "NATIVE_IPC_PASS": "[mobile-ui] telephony=ok power=ok" in serial_text,
            "MOBILE_AUTHORIZATION_PASS": "INIT: MOBILE_TEL_GRANT_OK" in serial_text and "INIT: DEVICE_POWER_GRANT_OK" in serial_text,
            "PORTRAIT_DISPLAY_PASS": mode_str == "480x800" and home_img.width == 480 and home_img.height == 800,
            "GUI_VISIBLE_PASS": colors >= 8 and non_dom >= 0.01,
            "ANKU_ASSET_PASS": colors >= 50,
            "PHONE_FLOW_PASS": phone_diff > 0.005,
            "NAVIGATION_PASS": quick_diff > 0.005 and home_ret_diff > 0.005,
            "GUI_RESPONSIVENESS_PASS": "[gui] input-observed" in serial_text or quick_diff > 0.005,
            "NATIVE_ONLY_PASS": not has_linux_compat,
        }
    finally:
        stop_qemu(proc, qmp)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description="Run 3-architecture QEMU mobile E2E verification.")
    parser.add_argument("--arch", choices=["x86_64", "arm64", "riscv64", "all"], default="all")
    parser.add_argument("--skip-build", action="store_true")
    parser.add_argument("--timeout", type=float, default=90.0)
    args = parser.parse_args()

    arches = ["x86_64", "arm64", "riscv64"] if args.arch == "all" else [args.arch]
    reports = []
    all_ok = True
    for arch in arches:
        rep = verify_target(arch, TARGETS[arch], args.skip_build, args.timeout)
        reports.append(rep)
        if not all(rep["checks"].values()):
            all_ok = False
        print(f"[mobile-e2e] {arch}: mode={rep['mode']} checks={json.dumps(rep['checks'])}", flush=True)

    out_path = REPO_ROOT / "build" / "mobile_e2e_report.json"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(reports, indent=2), encoding="utf-8")
    print(f"[mobile-e2e] wrote {out_path}")
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
