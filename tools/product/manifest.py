"""Reproducible product manifest generation and artifact verification (BH-DEL-002 / BH-HWP-001C)."""

from __future__ import annotations

import hashlib
import json
import platform
import re
import shutil
import struct
import subprocess
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional

from tools.pack_resolver import image
from tools.pack_resolver.compat import find_pack_path, validate_pack_for_board
from tools.pack_resolver.resolver import RESOLVED
from tools.product.target_selector import STATUS_SELECTED, select_target_for_product
from tools.board.catalogue import load_board_catalogue

ELF_MAGIC = b"\x7fELF"
ELF_ARCH_EXPECTATIONS = {
    "x86_64": (2, 62),    # ELFCLASS64, EM_X86_64
    "arm64": (2, 183),    # ELFCLASS64, EM_AARCH64
    "riscv64": (2, 243),  # ELFCLASS64, EM_RISCV
    "arm32": (1, 40),     # ELFCLASS32, EM_ARM
    "riscv32": (1, 243),  # ELFCLASS32, EM_RISCV
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _sha256_json(value: Any) -> str:
    text = json.dumps(value, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _rel_path(path: Path, repo_root: Path) -> str:
    try:
        return path.resolve().relative_to(repo_root.resolve()).as_posix()
    except ValueError:
        return str(path.resolve())


def _resolve_artifact_path(raw_path: str, repo_root: Path) -> Path:
    p = Path(raw_path)
    if p.is_absolute():
        return p
    return (repo_root / p).resolve()


def _git_provenance(repo_root: Path) -> Dict[str, Any]:
    commit = "unknown"
    dirty = None
    try:
        res = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if res.returncode == 0:
            commit = res.stdout.strip()
        st = subprocess.run(
            ["git", "status", "--porcelain"],
            cwd=repo_root,
            capture_output=True,
            text=True,
            timeout=5,
        )
        if st.returncode == 0:
            dirty = bool(st.stdout.strip())
    except Exception:
        pass
    return {"commit": commit, "dirty_tree": dirty}


def _probe_tool_version(cmd: List[str]) -> Optional[str]:
    if not shutil.which(cmd[0]):
        return None
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=5)
        out = (res.stdout or res.stderr or "").strip().splitlines()
        return out[0].strip() if out else None
    except Exception:
        return None


def _toolchain_versions() -> Dict[str, Optional[str]]:
    return {
        "python": platform.python_version(),
        "cmake": _probe_tool_version(["cmake", "--version"]),
        "ninja": _probe_tool_version(["ninja", "--version"]),
        "clang": _probe_tool_version(["clang", "--version"]),
        "lld": _probe_tool_version(["ld.lld", "--version"]),
    }


def compute_configuration_sha256(build_dir: Path) -> Optional[str]:
    """Hash CMakeCache.txt and generated bharat_config.h if present."""
    cache = build_dir / "CMakeCache.txt"
    header = build_dir / image.CONFIG_HEADER
    if not cache.is_file() and not header.is_file():
        return None
    h = hashlib.sha256()
    if cache.is_file():
        # Filter out volatile lines if needed, or hash canonical sorted cache entries
        entries = sorted(
            re.findall(r"^([A-Za-z0-9_]+:[A-Z]+=.*)$", cache.read_text(encoding="utf-8", errors="replace"), re.MULTILINE)
        )
        h.update("\n".join(entries).encode("utf-8"))
    h.update(b"\x00")
    if header.is_file():
        h.update(header.read_bytes())
    return h.hexdigest()


def _elf_arch_matches(elf_path: Path, expected_arch: str) -> tuple[bool, str]:
    expected = ELF_ARCH_EXPECTATIONS.get(expected_arch)
    if expected is None:
        return True, f"no ELF expectation defined for {expected_arch}"
    data = elf_path.read_bytes()[:20]
    if len(data) < 20 or data[:4] != ELF_MAGIC:
        return False, f"{elf_path.name} is not a valid ELF binary"
    ei_class = data[4]
    ei_data = data[5]
    endian = "<" if ei_data == 1 else ">"
    e_machine = struct.unpack(endian + "H", data[18:20])[0]
    exp_class, exp_machine = expected
    if ei_class != exp_class or e_machine != exp_machine:
        return False, (
            f"{elf_path.name} ELF header (class={ei_class}, machine={e_machine}) "
            f"does not match {expected_arch} (expected class={exp_class}, machine={exp_machine})"
        )
    return True, f"{elf_path.name} matches {expected_arch}"


def _collect_artifacts(build_dir: Path, manifest_dir: Path, repo_root: Path) -> List[Dict[str, Any]]:
    records: List[Dict[str, Any]] = []
    seen_paths: set[str] = set()

    def add_file(kind: str, path: Path) -> None:
        if not path.is_file():
            return
        rel = _rel_path(path, repo_root)
        if rel in seen_paths:
            return
        seen_paths.add(rel)
        records.append({
            "kind": kind,
            "path": rel,
            "size_bytes": path.stat().st_size,
            "sha256": sha256_file(path),
        })

    # Read build-manifest.json
    build_manifest_path = manifest_dir / "build-manifest.json"
    if build_manifest_path.is_file():
        bm = json.loads(build_manifest_path.read_text(encoding="utf-8"))
        for art in bm.get("artifacts", []):
            p = _resolve_artifact_path(art["path"], repo_root)
            add_file(art.get("kind", "build_artifact"), p)

    # Read run-manifest.json
    run_manifest_path = manifest_dir / "run-manifest.json"
    if run_manifest_path.is_file():
        rm = json.loads(run_manifest_path.read_text(encoding="utf-8"))
        arts = rm.get("artifacts", {})
        for key, kind in (
            ("boot_artifact", "run_boot_artifact"),
            ("canonical_elf", "kernel_elf"),
            ("init_module", "init_module"),
            ("dtb_path", "dtb"),
        ):
            val = arts.get(key)
            if val:
                add_file(kind, _resolve_artifact_path(val, repo_root))

    # Packaged directory & manifests
    packaged_dir = build_dir / "packaged"
    add_file("init_module", packaged_dir / "init_module.bin")
    add_file("pack_report", manifest_dir / image.REPORT_NAME)
    add_file("build_manifest", build_manifest_path)
    add_file("run_manifest", run_manifest_path)
    add_file("service_manifest", manifest_dir / "service-manifest.json")
    add_file("footprint_report", manifest_dir / "footprint-report.json")

    return sorted(records, key=lambda r: (r["kind"], r["path"]))


def generate_product_manifest(
    plan: Dict[str, Any],
    build_dir: Path,
    manifest_dir: Path,
    build_mode: str,
    repo_root: Path,
    smoke_executed: bool = False,
    smoke_passed: bool = False,
    output_path: Optional[Path] = None,
    pack_report_required: bool = True,
    emulator_status: Optional[str] = None,
) -> Path:
    """Generate a reproducible product-manifest.json from real build & package outputs."""
    root = repo_root.resolve()
    target_rel = plan["target_selection"]["selected_target"]
    target_path = (root / target_rel).resolve()
    pack_path = find_pack_path(plan["product"]["pack"], root)

    git_info = _git_provenance(root)
    config_sha = compute_configuration_sha256(build_dir)

    artifacts = _collect_artifacts(build_dir, manifest_dir, root)

    pack_report_path = manifest_dir / image.REPORT_NAME
    pack_report_data: Dict[str, Any] = {}
    if pack_report_path.is_file():
        pack_report_data = json.loads(pack_report_path.read_text(encoding="utf-8"))

    footprint_report_path = manifest_dir / "footprint-report.json"
    footprint_report_data: Dict[str, Any] = {}
    if footprint_report_path.is_file():
        footprint_report_data = json.loads(footprint_report_path.read_text(encoding="utf-8"))

    compat_status = "PASS" if plan["compatibility"]["result"] == RESOLVED else plan["compatibility"]["result"]
    build_status = "PASS" if any(a["kind"] == "kernel_elf" for a in artifacts) else "FAIL"
    has_init_module = any(a["kind"] == "init_module" for a in artifacts)
    has_run_manifest = any(a["kind"] == "run_manifest" for a in artifacts)
    if pack_report_required:
        package_status = "PASS" if (
            has_init_module
            and pack_report_data
            and not pack_report_data.get("problems")
        ) else "FAIL"
    else:
        package_status = "PASS" if (
            has_init_module
            and has_run_manifest
            and not pack_report_data.get("problems")
        ) else "FAIL"

    if emulator_status is not None:
        emulator_status_value = emulator_status
    elif smoke_executed:
        sim_status = pack_report_data.get("simulation_status")
        if smoke_passed and (not pack_report_data or sim_status == "PASSED"):
            emulator_status_value = "PASS"
        else:
            emulator_status_value = "FAIL"
    else:
        emulator_status_value = "NOT_RUN"

    simulated = bool(plan["board"].get("simulated", True))
    hardware_status = "NOT_TESTED" if simulated else "NOT_RUN"
    footprint_status = footprint_report_data.get("status", "NOT_VERIFIED")

    included_components = [
        {
            "id": comp_id,
            "section": meta.get("section"),
            "maturity": meta.get("maturity", "REAL"),
        }
        for comp_id, meta in sorted(plan["component_maturity"].items())
    ]
    excluded_components = sorted(plan.get("excluded_components", []))

    product_block = {
        "name": plan["product"]["name"],
        "pack": plan["product"]["pack"],
        "board": plan["board"]["board_id"],
        "architecture": plan["architecture"],
        "memory_model": plan["memory_model"],
        "execution_profile": plan["execution_profile"],
        "personality": plan["personality"],
        "runtime_model": plan["runtime_model"],
        "target_yaml": target_rel,
        "target_name": plan["target_selection"]["target_name"],
        "build_mode": build_mode,
    }
    if plan["product"].get("version"):
        product_block["version"] = str(plan["product"]["version"])

    provenance_block = {
        "commit": git_info["commit"],
        "dirty_tree": git_info["dirty_tree"],
        "target_sha256": sha256_file(target_path),
        "pack_sha256": sha256_file(pack_path),
        "configuration_sha256": config_sha,
        "pack_result_sha256": plan["compatibility"]["result_sha256"],
        "plan_sha256": plan["plan_sha256"],
        "toolchains": _toolchain_versions(),
    }

    identity_payload = {
        "schema_version": 1,
        "product": product_block,
        "target_sha256": provenance_block["target_sha256"],
        "pack_sha256": provenance_block["pack_sha256"],
        "configuration_sha256": provenance_block["configuration_sha256"],
        "pack_result_sha256": provenance_block["pack_result_sha256"],
        "included_components": included_components,
        "excluded_components": excluded_components,
    }

    manifest_data: Dict[str, Any] = {
        "schema_version": 1,
        "product": product_block,
        "provenance": provenance_block,
        "artifacts": artifacts,
        "included_components": included_components,
        "excluded_components": excluded_components,
        "resource_budgets": {
            "allowed": plan["memory_budget"].get("pack_policy", {}),
            "measured": pack_report_data.get("memory", {}),
            "footprint": {
                "status": footprint_status,
                "elf_measurement": footprint_report_data.get("elf_measurement"),
                "top_10_consumers": footprint_report_data.get("top_10_consumers", []),
                "region_validation": footprint_report_data.get("region_validation"),
            },
        },
        "qualification": {
            "compatibility": compat_status,
            "build": build_status,
            "package": package_status,
            "footprint": footprint_status,
            "emulator": emulator_status_value,
            "hardware": hardware_status,
        },
        "product_identity_sha256": _sha256_json(identity_payload),
        "execution": {
            "timestamp_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "host_os": platform.system().lower(),
            "build_dir": _rel_path(build_dir, root),
        },
    }

    dest = output_path or (manifest_dir / "product-manifest.json")
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(json.dumps(manifest_data, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return dest


def _config_define_enabled(header_text: str, name: str) -> bool:
    import re

    values = re.findall(rf"^\s*#\s*define\s+{name}\b[ \t]*(\S*)", header_text, re.MULTILINE)
    return bool(values) and values[-1] != "0"


def _derive_target_memory_model(build_dir: Path, raw_target: Dict[str, Any]) -> str:
    header_path = build_dir / image.CONFIG_HEADER
    header_text = header_path.read_text(encoding="utf-8", errors="replace") if header_path.is_file() else ""
    if header_text:
        if _config_define_enabled(header_text, "BHARAT_PROFILE_MPU_ONLY") or (
            _config_define_enabled(header_text, "BHARAT_ENABLE_MPU")
            and not _config_define_enabled(header_text, "BHARAT_ENABLE_MMU")
        ):
            return "MPU_ONLY"
        if _config_define_enabled(header_text, "BHARAT_PROFILE_MMU_LITE"):
            return "MMU_LITE"
        if _config_define_enabled(header_text, "BHARAT_PROFILE_MMU_FULL") or _config_define_enabled(
            header_text, "BHARAT_ENABLE_MMU"
        ):
            return "MMU_FULL"

    defs = raw_target.get("build", {}).get("cmake_defs", {})
    if isinstance(defs, dict):
        for name, model in (
            ("BHARAT_PROFILE_MPU_ONLY", "MPU_ONLY"),
            ("BHARAT_PROFILE_MMU_LITE", "MMU_LITE"),
            ("BHARAT_PROFILE_MMU_FULL", "MMU_FULL"),
        ):
            if str(defs.get(name, "")).strip().upper() in ("ON", "TRUE", "1"):
                return model
    raise ValueError(f"cannot derive memory model for target from {header_path}")


def _repository_release_version(repo_root: Path) -> Optional[str]:
    release_manifest = repo_root / "delivery" / "release" / "manifest" / "os-release.json"
    if not release_manifest.is_file():
        return None
    try:
        data = json.loads(release_manifest.read_text(encoding="utf-8"))
    except Exception:
        return None
    version = data.get("product", {}).get("version") if isinstance(data, dict) else None
    return str(version) if isinstance(version, str) and version.strip() else None


def generate_target_product_manifest(
    target_yaml: str | Path,
    repo_root: Optional[Path] = None,
    build_mode: str = "release",
    output_path: Optional[Path] = None,
    smoke_status: Optional[str] = None,
) -> Path:
    """Generate a product manifest for a direct target profile that has no industry pack."""
    import yaml

    root = (repo_root or Path(__file__).resolve().parents[2]).resolve()
    target_path = Path(target_yaml)
    if not target_path.is_absolute():
        target_path = (root / target_path).resolve()
    else:
        target_path = target_path.resolve()
    try:
        target_rel = target_path.relative_to(root).as_posix()
    except ValueError as exc:
        raise ValueError(f"target YAML must be inside repository root: {target_yaml}") from exc
    if not target_path.is_file():
        raise FileNotFoundError(f"Target YAML not found: {target_rel}")

    raw = yaml.safe_load(target_path.read_text(encoding="utf-8"))
    if not isinstance(raw, dict):
        raise ValueError(f"invalid target YAML structure: {target_rel}")
    for required in ("name", "arch", "board"):
        if not isinstance(raw.get(required), str) or not raw[required].strip():
            raise ValueError(f"target YAML {target_rel} is missing {required}")
    preset = raw.get("build", {}).get("cmake_preset")
    if not isinstance(preset, str) or not preset.strip():
        raise ValueError(f"target YAML {target_rel} is missing build.cmake_preset")

    build_dir = root / "build" / preset
    manifest_dir = build_dir / "manifests"
    if not build_dir.is_dir():
        raise FileNotFoundError(f"build output directory not found: {build_dir.relative_to(root).as_posix()}")

    build_config_path = build_dir / "generated" / "build-configuration.json"
    build_config: Dict[str, Any] = {}
    if build_config_path.is_file():
        loaded = json.loads(build_config_path.read_text(encoding="utf-8"))
        if isinstance(loaded, dict):
            build_config = loaded
    functional = build_config.get("functional", {}) if isinstance(build_config.get("functional"), dict) else {}

    target_name = raw["name"]
    memory_model = _derive_target_memory_model(build_dir, raw)
    execution_profile = str(raw.get("execution_profile") or functional.get("scheduler_profile") or "gp").upper()
    personality = str(raw.get("personality_profile") or functional.get("personality") or "native").upper()
    runtime_model = str(
        raw.get("userspace", {}).get("runtime_model")
        or functional.get("userspace_runtime_model")
        or "full"
    ).lower()
    simulated = str(raw.get("run", {}).get("backend", "")).lower() == "qemu"

    product: Dict[str, Any] = {
        "name": str(raw.get("display_name") or f"Bharat-OS target profile: {target_name}"),
        "pack": target_rel,
        "board": raw["board"],
        "architecture": raw["arch"],
        "memory_model": memory_model,
        "execution_profile": execution_profile,
        "personality": personality,
        "runtime_model": runtime_model,
        "target_yaml": target_rel,
        "target_name": target_name,
        "build_mode": build_mode,
    }
    version = _repository_release_version(root)
    if version:
        product["version"] = version

    plan: Dict[str, Any] = {
        "product": product,
        "board": {"board_id": raw["board"], "simulated": simulated},
        "architecture": raw["arch"],
        "memory_model": memory_model,
        "execution_profile": execution_profile,
        "personality": personality,
        "runtime_model": runtime_model,
        "target_selection": {"selected_target": target_rel, "target_name": target_name},
        "compatibility": {"result": "NOT_APPLICABLE_TARGET_ONLY", "result_sha256": None},
        "component_maturity": {},
        "excluded_components": [],
        "memory_budget": {"pack_policy": {}},
    }
    plan["plan_sha256"] = _sha256_json(
        {
            "schema_version": 1,
            "product": product,
            "target_sha256": sha256_file(target_path),
        }
    )
    return generate_product_manifest(
        plan=plan,
        build_dir=build_dir,
        manifest_dir=manifest_dir,
        build_mode=build_mode,
        repo_root=root,
        output_path=output_path,
        pack_report_required=False,
        emulator_status=smoke_status,
    )


def verify_product_manifest(
    manifest_path: Path,
    repo_root: Optional[Path] = None,
    require_emulator: bool = False,
) -> Dict[str, Any]:
    """Verify that built artifacts and metadata match the product manifest and product definition."""
    root = (repo_root or Path(__file__).resolve().parents[2]).resolve()
    checks: List[Dict[str, str]] = []
    errors: List[str] = []

    def record(name: str, ok: bool, detail: str) -> None:
        checks.append({"name": name, "status": "PASS" if ok else "FAIL", "detail": detail})
        if not ok:
            errors.append(f"{name}: {detail}")

    if not manifest_path.is_file():
        record("manifest_exists", False, f"manifest not found: {manifest_path}")
        return {
            "passed": False,
            "manifest_path": str(manifest_path),
            "artifact_verification": "FAIL",
            "emulator_qualification": "UNKNOWN",
            "hardware_qualification": "UNKNOWN",
            "checks": checks,
            "errors": errors,
        }

    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except Exception as exc:
        record("manifest_parse", False, f"invalid JSON: {exc}")
        return {
            "passed": False,
            "manifest_path": str(manifest_path),
            "artifact_verification": "FAIL",
            "emulator_qualification": "UNKNOWN",
            "hardware_qualification": "UNKNOWN",
            "checks": checks,
            "errors": errors,
        }

    if data.get("schema_version") != 1:
        record("schema_version", False, f"unsupported schema_version: {data.get('schema_version')}")
    else:
        record("schema_version", True, "schema_version == 1")

    product = data.get("product", {})
    provenance = data.get("provenance", {})
    qual = data.get("qualification", {})

    pack_id = product.get("pack")
    board_id = product.get("board")
    arch = product.get("architecture")
    mem_model = product.get("memory_model")
    target_yaml = product.get("target_yaml")
    target_name = product.get("target_name")

    # 1. Re-validate pack & board compatibility and target selection
    try:
        pack_path = find_pack_path(pack_id, root)
        compat = validate_pack_for_board(pack_id, board_id=board_id, repo_root=root)
        cat = load_board_catalogue(root)
        board_entry = cat.get(board_id)
        compat_ok = compat["result"] == RESOLVED
        record("pack_compatibility", compat_ok, f"result={compat['result']}")

        if compat.get("architecture") != arch:
            record("product_architecture", False, f"manifest arch '{arch}' != pack arch '{compat.get('architecture')}'")
        else:
            record("product_architecture", True, f"architecture == {arch}")

        if compat.get("memory_model") != mem_model:
            record("product_memory_model", False, f"manifest memory_model '{mem_model}' != pack '{compat.get('memory_model')}'")
        else:
            record("product_memory_model", True, f"memory_model == {mem_model}")

        if compat.get("board") != board_id:
            record("product_board", False, f"manifest board '{board_id}' != resolved '{compat.get('board')}'")
        else:
            record("product_board", True, f"board == {board_id}")

        if provenance.get("pack_sha256") != sha256_file(pack_path):
            record("pack_sha256", False, "pack file SHA-256 does not match manifest provenance")
        else:
            record("pack_sha256", True, "pack SHA-256 matches")

        if provenance.get("pack_result_sha256") != compat.get("result_sha256"):
            record("pack_result_sha256", False, "resolved pack compatibility hash does not match manifest")
        else:
            record("pack_result_sha256", True, "pack_result_sha256 matches")

        if board_entry is not None and target_yaml:
            tsel = select_target_for_product(
                compat_report=compat,
                board_available_cpus=board_entry.available_cpus,
                board_ram_kib=board_entry.ram_kib,
                repo_root=root,
                explicit_target=target_yaml,
            )
            record("target_selection", tsel["status"] == STATUS_SELECTED, f"status={tsel['status']}")
            target_file = (root / target_yaml).resolve()
            if target_file.is_file():
                record(
                    "target_sha256",
                    provenance.get("target_sha256") == sha256_file(target_file),
                    "target YAML SHA-256 verified" if provenance.get("target_sha256") == sha256_file(target_file) else "target YAML modified since manifest generation",
                )
            else:
                record("target_sha256", False, f"target YAML missing: {target_yaml}")
        else:
            record("target_selection", False, "missing board or target_yaml in manifest")

        # Component inventory check
        expected_included = sorted(compat.get("resolution", {}).get("included_components", {}).keys())
        manifest_included = sorted(c.get("id") for c in data.get("included_components", []) if isinstance(c, dict))
        record(
            "included_components",
            manifest_included == expected_included,
            f"{len(manifest_included)} included components match pack" if manifest_included == expected_included else "manifest included_components differ from pack resolution",
        )
        expected_excluded = sorted(compat.get("resolution", {}).get("excluded_components", []))
        manifest_excluded = sorted(data.get("excluded_components", []))
        record(
            "excluded_components",
            manifest_excluded == expected_excluded,
            f"{len(manifest_excluded)} excluded components match pack" if manifest_excluded == expected_excluded else "manifest excluded_components differ from pack resolution",
        )
    except Exception as exc:
        record("pack_and_target_validation", False, str(exc))

    # 2. Product identity hash integrity
    identity_payload = {
        "schema_version": 1,
        "product": product,
        "target_sha256": provenance.get("target_sha256"),
        "pack_sha256": provenance.get("pack_sha256"),
        "configuration_sha256": provenance.get("configuration_sha256"),
        "pack_result_sha256": provenance.get("pack_result_sha256"),
        "included_components": data.get("included_components", []),
        "excluded_components": data.get("excluded_components", []),
    }
    expected_identity = _sha256_json(identity_payload)
    record(
        "product_identity_sha256",
        data.get("product_identity_sha256") == expected_identity,
        "product identity digest matches" if data.get("product_identity_sha256") == expected_identity else "product identity digest mismatch",
    )

    # 3. Verify artifacts exist, match size & sha256, and ELF arch
    artifacts = data.get("artifacts", [])
    if not artifacts:
        record("artifacts_present", False, "manifest records no artifacts")
    else:
        record("artifacts_present", True, f"{len(artifacts)} artifact(s) listed")

    has_kernel_elf = False
    for art in artifacts:
        kind = art.get("kind", "unknown")
        raw_p = art.get("path", "")
        art_path = _resolve_artifact_path(raw_p, root)
        if not art_path.is_file():
            record(f"artifact:{kind}", False, f"missing artifact file: {raw_p}")
            continue
        actual_size = art_path.stat().st_size
        if actual_size != art.get("size_bytes"):
            record(f"artifact:{kind}", False, f"size mismatch for {raw_p}: expected {art.get('size_bytes')}, got {actual_size}")
            continue
        actual_sha = sha256_file(art_path)
        if actual_sha != art.get("sha256"):
            record(f"artifact:{kind}", False, f"checksum mismatch for {raw_p} (artifact modified)")
            continue
        if kind == "kernel_elf":
            has_kernel_elf = True
            arch_ok, arch_detail = _elf_arch_matches(art_path, str(arch))
            if not arch_ok:
                record(f"artifact:{kind}:arch", False, arch_detail)
                continue
        record(f"artifact:{kind}", True, f"verified {raw_p} ({actual_size} bytes)")

    if not has_kernel_elf:
        record("kernel_elf_required", False, "manifest is missing a verified kernel_elf artifact")

    # 4. Stale build detection against build_dir / pack-report.json / run-manifest.json
    build_dir_raw = data.get("execution", {}).get("build_dir")
    if build_dir_raw:
        bdir = _resolve_artifact_path(build_dir_raw, root)
        if bdir.is_dir():
            cur_cfg_sha = compute_configuration_sha256(bdir)
            if cur_cfg_sha is not None and provenance.get("configuration_sha256") is not None:
                record(
                    "configuration_freshness",
                    cur_cfg_sha == provenance.get("configuration_sha256"),
                    "build configuration matches manifest" if cur_cfg_sha == provenance.get("configuration_sha256") else "stale build: build directory was reconfigured after manifest generation",
                )

    for art in artifacts:
        if art.get("kind") == "pack_report":
            pr_path = _resolve_artifact_path(art["path"], root)
            if pr_path.is_file():
                pr = json.loads(pr_path.read_text(encoding="utf-8"))
                stale_reasons = []
                if pr.get("target") != target_name:
                    stale_reasons.append(f"pack-report target '{pr.get('target')}' != '{target_name}'")
                if pr.get("pack") != pack_id:
                    stale_reasons.append(f"pack-report pack '{pr.get('pack')}' != '{pack_id}'")
                if pr.get("problems"):
                    stale_reasons.append(f"pack-report has problems: {pr.get('problems')}")
                record(
                    "pack_report_consistency",
                    not stale_reasons,
                    "pack-report matches product" if not stale_reasons else "; ".join(stale_reasons),
                )
        elif art.get("kind") == "run_manifest":
            rm_path = _resolve_artifact_path(art["path"], root)
            if rm_path.is_file():
                rm = json.loads(rm_path.read_text(encoding="utf-8"))
                rm_ok = rm.get("target_name") == target_name and rm.get("arch") == arch
                record(
                    "run_manifest_consistency",
                    rm_ok,
                    "run-manifest matches product" if rm_ok else f"stale run-manifest: target={rm.get('target_name')}, arch={rm.get('arch')}",
                )

    # 5. Qualification honesty: never equate artifact verification with emulator/hardware execution
    fp_qual = qual.get("footprint", "NOT_VERIFIED")
    if fp_qual == "FAIL":
        record("footprint_qualification", False, "footprint qualification is 'FAIL'")
    emu_qual = qual.get("emulator", "NOT_RUN")
    hw_qual = qual.get("hardware", "NOT_TESTED")
    if require_emulator and emu_qual != "PASS":
        record("emulator_qualification", False, f"emulator qualification is '{emu_qual}', expected 'PASS'")

    passed = len(errors) == 0
    return {
        "passed": passed,
        "manifest_path": _rel_path(manifest_path, root),
        "product": product,
        "artifact_verification": "PASS" if passed else "FAIL",
        "emulator_qualification": emu_qual,
        "hardware_qualification": hw_qual,
        "checks": checks,
        "errors": errors,
    }
