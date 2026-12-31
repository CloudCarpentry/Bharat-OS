import json
import os
import subprocess
import sys
import platform
import re
import time
import threading
import queue
from pathlib import Path
from shutil import which

from tools.pack_resolver import image
from tools.build.boot_image_layout import validate_run_manifest_boot_image
from tools.run.emulator import find_emulator

# Printed by smp_print_masks() in core/boot/discovery/smp_boot.c.
ONLINE_MASK_RE = re.compile(r"SMP_ONLINE_MASK:\s*([0-9A-Fa-f]{16})")


def check_command(cmd_name: str) -> bool:
    return which(cmd_name) is not None


def load_run_manifest(path: Path) -> dict:
    if not path.exists():
        raise FileNotFoundError(f"Run manifest not found: {path}")
    with open(path, "r") as f:
        return json.load(f)

def build_qemu_command(manifest: dict, mode_override: str = None, display_override: str = None) -> list[str]:
    arch = manifest.get("arch")
    run_config = manifest.get("run_config", {})
    artifacts = manifest.get("artifacts", {})
    boot_contract = manifest.get("boot_contract", {})

    qemu_cmd = 'qemu-system-'
    if arch == 'arm64':
        qemu_cmd += 'aarch64'
    elif arch == 'arm32':
        qemu_cmd += 'arm'
    elif arch == 'riscv64':
        qemu_cmd += 'riscv64'
    elif arch == 'riscv32':
        qemu_cmd += 'riscv32'
    else:
        qemu_cmd += arch

    machine = run_config.get("machine", "")
    emulator = find_emulator(qemu_cmd, machine) if machine else None
    # The name alone finds the first one on PATH, which keeps the command short
    cmd = [qemu_cmd if emulator is None or emulator == which(qemu_cmd) else emulator]

    if machine:
        cmd.extend(['-machine', machine])

    cpu = run_config.get("cpu", "")
    if cpu:
        cmd.extend(['-cpu', cpu])

    memory = run_config.get("memory", "512M")
    cmd.extend(['-m', str(memory)])

    smp = run_config.get("smp", 1)
    if smp > 1:
        cmd.extend(['-smp', str(smp)])

    # QEMU's -kernel follows a boot protocol, such as stopping the other CPUs. A target
    # that starts like the hardware names its own loader devices in extra_args instead.
    raw_start = arch == "arm32" and boot_contract.get("protocol") == "elf_direct"

    boot_artifact = artifacts.get("boot_artifact", "")
    if boot_artifact and not raw_start:
        cmd.extend(['-kernel', boot_artifact])

    init_artifact = artifacts.get("init_module", "")
    if init_artifact and not raw_start:
        if arch == "x86_64":
            module_name = artifacts.get("root_module_name", "")
            cmd.extend(["-initrd", f"{init_artifact} {module_name}".rstrip()])
        else:
            cmd.extend(["-initrd", init_artifact])

    dtb_artifact = artifacts.get("dtb_artifact", "")
    if dtb_artifact:
        cmd.extend(["-dtb", dtb_artifact])

    if arch == "riscv32":
        extra_args_list = run_config.get("extra_args", [])
        has_bios_arg = any("-bios" in str(arg) for arg in extra_args_list)
        if not has_bios_arg:
            rv32_bios_path = Path("/usr/lib/riscv32-linux-gnu/opensbi/generic/fw_dynamic.bin")
            if rv32_bios_path.exists():
                cmd.extend(["-bios", str(rv32_bios_path)])

    # Handle Display Mode
    nographic_manifest = run_config.get("nographic", False)
    display_mode = "headless" if nographic_manifest else "gui"

    if display_override:
        display_mode = display_override

    is_windows = sys.platform.startswith('win')

    extra_args_list = run_config.get("extra_args", [])
    has_display_dev = any(
        "bochs-display" in str(arg) or "virtio-gpu" in str(arg) or "ramfb" in str(arg)
        for arg in extra_args_list
    )
    has_pointer_dev = any(
        "virtio-tablet" in str(arg) or "virtio-multitouch" in str(arg)
        for arg in extra_args_list
    )

    # A GUI target forced headless for CI still needs its emulated display
    # device.  Only the host window is suppressed; the guest framebuffer must
    # remain available so graphical boot contracts cannot pass offscreen.
    added_display_dev = False
    if not nographic_manifest and not has_display_dev:
        cmd.extend(["-device", "virtio-gpu-pci"])
        added_display_dev = True

    has_serial_arg = any(str(arg) == "-serial" for arg in extra_args_list)

    if display_mode == "headless":
        if is_windows:
            cmd.extend(['-display', 'none'])
            if not has_serial_arg:
                cmd.extend(['-serial', 'stdio'])
        elif has_serial_arg:
            # -nographic takes stdio for a serial line of its own, and QEMU then refuses
            # a target that gives stdio to one of its lines
            cmd.extend(['-display', 'none'])
        else:
            cmd.append('-nographic')
    else:
        cmd.extend(['-display', 'gtk'])
        if not has_display_dev and not added_display_dev:
            cmd.extend(["-device", "virtio-gpu-pci"])
        if not has_pointer_dev:
            cmd.extend(["-device", "virtio-tablet-pci"])
        # In GUI mode, keep serial output on stdout for the runner to parse
        # or use vc if preferred, but for headless parsing we need it on stdio
        cmd.extend(["-serial", "stdio"])

    # Reboot Policy
    # With "expect" the guest restarts, and the boot contract of the target has to name a
    # line that only a later start prints.
    reboot_policy = run_config.get("reboot_policy", "stop")
    if reboot_policy == "stop":
        cmd.append("-no-reboot")

    cmdline = boot_contract.get("cmdline", "")
    if cmdline:
        cmd.extend(["-append", cmdline])

    extra_args = run_config.get("extra_args", [])
    if extra_args:
        filtered_extra = []
        for arg in extra_args:
            if arg == "-machine" or arg.startswith("-machine="):
                continue
            if raw_start:
                arg = arg.replace("{boot_artifact}", str(boot_artifact))
                arg = arg.replace("{init_module}", str(init_artifact))
            filtered_extra.append(arg)
        cmd.extend(filtered_extra)

    return cmd

def online_cpus_from_log(log_lines):
    """Return the CPU count the guest reported online, or None if it reported nothing."""
    online = None
    for line in log_lines:
        match = ONLINE_MASK_RE.search(line)
        if match:
            online = bin(int(match.group(1), 16)).count("1")
    return online


def run_qemu(manifest_path: Path, mode_override: str = None, display_override: str = None) -> int:
    manifest = load_run_manifest(manifest_path)
    boot_image_validation = validate_run_manifest_boot_image(manifest)
    if boot_image_validation is not None:
        print(
            f"[Run] Boot image validation {boot_image_validation['status']}: "
            f"target={boot_image_validation.get('target')} "
            f"artifact={boot_image_validation.get('artifact')} "
            f"size={boot_image_validation.get('artifact_size_bytes')} bytes "
            f"available={boot_image_validation.get('available_region_bytes')} bytes "
            f"headroom={boot_image_validation.get('remaining_headroom_bytes')} bytes"
        )
        if boot_image_validation["status"] != "PASS":
            for reason in boot_image_validation.get("violations", []):
                print(f"[Run] BLOCKED: {reason}")
            return 1

    target_name = manifest.get("target_name")
    arch = manifest.get("arch")
    run_config = manifest.get("run_config", {})
    boot_contract = manifest.get("boot_contract", {})

    cmd = build_qemu_command(manifest, mode_override, display_override)
    runner = cmd[0]

    if not check_command(runner):
        print(f"[Run] Error: Missing QEMU executable: {runner}")
        return 1

    print(f"[Run] Executing: {' '.join(cmd)}")

    run_mode = mode_override or "interactive"

    BOOT_MARKER = "BOOT: kernel_main reached"
    TIMEOUT_SEC = 60

    required_markers = []
    forbidden_markers = []

    repo_root = Path(__file__).resolve().parent.parent.parent
    contract_path = repo_root / "quality" / "contracts" / "boot" / "headless_boot_contract.yaml"

    if contract_path.exists():
        try:
            import yaml
            with open(contract_path, "r") as f:
                contract = yaml.safe_load(f)

            targets = contract.get("targets", {})
            target_config = targets.get(target_name)
            if target_config:
                if "alias_of" in target_config:
                    more = target_config.get("also_required", [])
                    # An alias that does more may also take longer
                    TIMEOUT_SEC = max(TIMEOUT_SEC, target_config.get("timeout_seconds", 0))
                    target_config = targets.get(target_config["alias_of"])
                    if target_config:
                        target_config = {**target_config,
                                         "required": target_config.get("required", []) + more}

                if target_config:
                    TIMEOUT_SEC = max(TIMEOUT_SEC, target_config.get("timeout_seconds", 0))
                    required_raw = target_config.get("required", [])
                    forbidden_raw = target_config.get("forbidden", [])

                    required_markers = [m if isinstance(m, str) else m.get("marker") or m.get("pattern") for m in required_raw if m]
                    forbidden_markers = [m if isinstance(m, str) else m.get("marker") or m.get("pattern") for m in forbidden_raw if m]
        except Exception as e:
            print(f"[Run] Warning: Failed to parse boot contract: {e}")

    if not required_markers:
        required_markers = [BOOT_MARKER]
        forbidden_markers = ["PANIC", "ASSERT", "FAULT", "Unhandled exception"]

    # A userspace/bootstrap failure remains fatal even for a target without a
    # named boot contract or one that omits the marker from its own list.
    if "BOOT_FAIL:" not in forbidden_markers:
        forbidden_markers.append("BOOT_FAIL:")

    observed_required = set()
    contract_satisfied = False
    failure_observed = False
    failure_reason = None
    log_lines = []

    popen_kwargs = {}
    is_windows = sys.platform.startswith('win')
    if is_windows and hasattr(subprocess, "CREATE_NEW_PROCESS_GROUP"):
        popen_kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP

    proc = None
    q: queue.Queue = queue.Queue()
    try:
        proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1, **popen_kwargs)
        start_time = time.time()

        def reader(pipe, out_q):
            try:
                for line in pipe:
                    out_q.put(line)
            except OSError:
                pass
            finally:
                pipe.close()

        t = threading.Thread(target=reader, args=(proc.stdout, q))
        t.daemon = True
        t.start()

        while proc.poll() is None:
            try:
                line = q.get_nowait()
                sys.stdout.write(line)
                sys.stdout.flush()
                log_lines.append(line)

                for forbidden in forbidden_markers:
                    if forbidden in line:
                        failure_observed = True
                        failure_reason = f"Forbidden marker '{forbidden}' found in log: {line.strip()}"
                        break

                required_cpus = run_config.get("required_online_cpus")
                line_cpus = online_cpus_from_log([line])
                if required_cpus and line_cpus is not None and line_cpus != required_cpus:
                    failure_observed = True  # the reason is composed from the full log below

                if failure_observed:
                    break

                for req in required_markers:
                    if req not in observed_required and req in line:
                        observed_required.add(req)

                if len(observed_required) == len(required_markers):
                    contract_satisfied = True
                    if run_mode == "smoke":
                        break
            except queue.Empty:
                # Sleep only when idle: sleeping per line caps the reader at 10 lines/s
                # and turns a verbose but healthy boot into a timeout.
                time.sleep(0.05)

            if run_mode == "smoke" and (time.time() - start_time > TIMEOUT_SEC):
                failure_observed = True
                failure_reason = f"Timeout ({TIMEOUT_SEC}s) reached before all required markers were observed."
                break

        if run_mode == "interactive" and not failure_observed:
            while proc.poll() is None:
                try:
                    line = q.get_nowait()
                    sys.stdout.write(line)
                    sys.stdout.flush()
                    log_lines.append(line)

                    for forbidden in forbidden_markers:
                        if forbidden in line:
                            failure_observed = True
                            failure_reason = f"Forbidden marker '{forbidden}' found in log: {line.strip()}"
                            break
                    if failure_observed:
                        break
                except queue.Empty:
                    time.sleep(0.1)

        t.join(timeout=1.0)
        while not q.empty():
            line = q.get_nowait()
            sys.stdout.write(line)
            sys.stdout.flush()
            log_lines.append(line)

            for forbidden in forbidden_markers:
                if forbidden in line:
                    failure_observed = True
                    failure_reason = f"Forbidden marker '{forbidden}' found in log: {line.strip()}"

            for req in required_markers:
                if req not in observed_required and req in line:
                    observed_required.add(req)

        if len(observed_required) == len(required_markers):
            contract_satisfied = True

        if not contract_satisfied and proc.poll() is not None and proc.returncode != 0:
            failure_observed = True
            failure_reason = f"QEMU process exited early with code {proc.returncode} before all required markers were observed."

    except KeyboardInterrupt:
        print("\n[Run] Terminating QEMU (User Interrupted)...")
    finally:
        if proc:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    proc.kill()

            t.join(timeout=1.0)

            while not q.empty():
                line = q.get_nowait()
                sys.stdout.write(line)
                sys.stdout.flush()
                log_lines.append(line)

    # Include output drained during shutdown in the decision. Reaching an
    # early marker must not hide a later bootstrap failure in the same run.
    for line in log_lines:
        for forbidden in forbidden_markers:
            if forbidden in line:
                failure_observed = True
                if failure_reason is None:
                    failure_reason = f"Forbidden marker '{forbidden}' found in log: {line.strip()}"


    log_path = manifest_path.parent / "boot.log"
    try:
        with open(log_path, "w") as lf:
            lf.write("".join(log_lines))

        # Run check_boot_log.py to validate structured events and state transitions
        if contract_path.exists() and run_mode == "smoke":
            check_cmd = [sys.executable, str(repo_root / "tools" / "testing" / "check_boot_log.py"), "--target", target_name, "--log", str(log_path), "--contract", str(contract_path)]
            if os.environ.get("BHARAT_BOOT_LOG_STRICT", "0") == "1":
                check_cmd.append("--strict")
            check_result = subprocess.run(check_cmd, capture_output=True, text=True)
            if check_result.returncode != 0:
                failure_observed = True
                if failure_reason is None:
                    failure_reason = "Structured boot log validation failed: " + check_result.stdout.strip().split("\n")[-1]
                print(f"[Run] Warning: Structured validation failed:\n{check_result.stdout}")
    except Exception as e:
        print(f"[Run] Warning: Failed to write boot.log: {e}")


    online_cpus = online_cpus_from_log(log_lines)
    required_cpus = run_config.get("required_online_cpus")
    if required_cpus and online_cpus != required_cpus:
        failure_observed = True
        observed = "no online mask" if online_cpus is None else f"{online_cpus} online"
        cpu_reason = f"Target requires {required_cpus} online CPUs; guest reported {observed}."
        failure_reason = f"{failure_reason} {cpu_reason}" if failure_reason else cpu_reason

    git_sha = "unknown"
    try:
        git_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    except Exception:
        pass

    qemu_version = "unknown"
    try:
        qemu_version = subprocess.check_output([runner, "--version"], text=True).splitlines()[0].strip()
    except Exception:
        pass

    evidence = {
        "schema_version": "1.0.0",
        "git_sha": git_sha,
        "target_yaml_path": f"delivery/targets/qemu/{target_name}.yaml",
        "target_name": target_name,
        "architecture": arch,
        "device_profile": manifest.get("device_profile", "unknown"),
        "execution_profile": manifest.get("execution_profile", "unknown"),
        "personality": manifest.get("personality_profile", "unknown"),
        "memory_model": "MPU" if "mpu" in target_name else "MMU_LITE" if "mmu_lite" in target_name else "MMU_FULL",
        "boot_handoff_kind": "STATIC_RT" if "mpu" in target_name else "USER_ELF",
        "qemu_executable": runner,
        "qemu_version": qemu_version,
        "requested_cpu_count": run_config.get("smp", 1),
        "online_cpu_count": online_cpus,
        "build_result": "PASS",
        "package_result": "PASS",
        "runtime_result": "PASS" if contract_satisfied and not failure_observed else "FAIL",
        "required_markers": required_markers,
        "observed_markers": list(observed_required),
        "forbidden_markers": forbidden_markers,
        "start_timestamp": start_time,
        "duration": time.time() - start_time,
        "final_classification": "PASS" if contract_satisfied and not failure_observed else failure_reason or "BOOT_CONTRACT_FAIL",
        "log_artifact_path": str(log_path)
    }

    evidence_dir = repo_root / "build" / "evidence"
    try:
        evidence_dir.mkdir(parents=True, exist_ok=True)
        evidence_path = evidence_dir / f"{target_name}_evidence.json"
        with open(evidence_path, "w") as ef:
            json.dump(evidence, ef, indent=2)
        print(f"[Run] Wrote qualification evidence JSON to {evidence_path}")
    except Exception as e:
        print(f"[Run] Warning: Failed to write evidence JSON: {e}")

    pack_report = manifest_path.parent / image.REPORT_NAME
    if run_mode == "smoke" and pack_report.exists():
        passed = contract_satisfied and not failure_observed
        if not image.record_run(pack_report, target_name, passed, observed_required) and passed:
            print("\n[Run] FAIL: the boot passed, but not everything that the pack demands was shown.")
            return 1

    if run_mode == "smoke":
        if contract_satisfied and not failure_observed:
            print(f"\n[Run] PASS: All {len(required_markers)} required boot contract markers observed successfully, and no forbidden markers found.")
            return 0
        else:
            print(f"\n[Run] FAIL: Boot contract was NOT satisfied.")
            if failure_observed:
                print(f"Reason: {failure_reason}")
            else:
                missing = [m for m in required_markers if m not in observed_required]
                print(f"Missing required markers: {missing}")
            return 1
    else:
        if failure_observed:
            print(f"\n[Run] FAILURE DETECTED: {failure_reason}")
            return 1
        return proc.returncode if proc.returncode is not None else 0
