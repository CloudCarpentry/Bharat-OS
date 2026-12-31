"""Bounded offline qualification runner for real target product evidence (FB-007G).

This tool composes existing interfaces only:

- tools/build.py for real target build and packaging (optional via --build)
- tools/product/manifest.py for target-bound product manifests
- tools/verify/generate_sbom.py for the repository-level SPDX SBOM
- tools/verify/generate_product_sbom.py for product-specific SPDX/evidence
- tools/verify/generate_release_bundle.py for the release evidence bundle
- tools/verify/verify_release_bundle.py for integrity verification

It never claims release readiness, never signs anything and never publishes.
Missing or incomplete evidence stays labelled PARTIAL/BLOCKED/NOT_RUN.
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

REPO_ROOT = Path(__file__).resolve().parents[2]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))


def _resolve_inside_repo(raw_path: str, repo_root: Path, label: str) -> Tuple[Path, str]:
    candidate = Path(raw_path)
    resolved = (candidate if candidate.is_absolute() else repo_root / candidate).resolve()
    try:
        rel = resolved.relative_to(repo_root.resolve()).as_posix()
    except ValueError as exc:
        raise ValueError(f"{label} must be inside repository root: {raw_path}") from exc
    return resolved, rel


def _parse_cache(cache_path: Path) -> Dict[str, Tuple[str, str]]:
    result: Dict[str, Tuple[str, str]] = {}
    if not cache_path.is_file():
        return result
    for line in cache_path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = re.match(r"^([A-Za-z0-9_]+):([A-Za-z0-9_]+)=(.*)$", line)
        if match:
            result[match.group(1)] = (match.group(2), match.group(3).strip())
    return result


def _compile_command_count(compile_commands_path: Path, prefix: str) -> Optional[int]:
    if not compile_commands_path.is_file():
        return None
    try:
        entries = json.loads(compile_commands_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None
    if not isinstance(entries, list):
        return None
    count = 0
    for entry in entries:
        if not isinstance(entry, dict):
            continue
        if not entry.get("command") and not entry.get("arguments"):
            continue
        source = str(entry.get("file") or "").replace("\\", "/")
        if prefix in source:
            count += 1
    return count


def build_supplemental_evidence(
    repo_root: Path,
    manifest: Dict[str, Any],
    build_dir: Path,
) -> Dict[str, Any]:
    """Derive supplemental evidence from real target outputs without inventing claims."""
    repair_root = repo_root.resolve()
    artifacts = manifest.get("artifacts", []) if isinstance(manifest.get("artifacts"), list) else []
    artifact_by_kind: Dict[str, str] = {}
    for artifact in artifacts:
        if isinstance(artifact, dict) and isinstance(artifact.get("kind"), str) and isinstance(artifact.get("path"), str):
            artifact_by_kind.setdefault(artifact["kind"], artifact["path"])

    linker_maps: List[Dict[str, str]] = []
    kernel_elf = artifact_by_kind.get("kernel_elf")
    kernel_map = build_dir / "kernel" / "kernel.map"
    has_declared_map = any(
        isinstance(a, dict)
        and isinstance(a.get("path"), str)
        and a["path"].endswith("/kernel/kernel.map")
        for a in artifacts
    )
    if kernel_elf and kernel_map.is_file() and not has_declared_map:
        try:
            _, map_rel = _resolve_inside_repo(str(kernel_map), repair_root, "kernel map")
        except ValueError:
            map_rel = None
        if map_rel:
            linker_maps.append({"path": map_rel, "artifact": kernel_elf})

    compile_commands_path = build_dir / "compile_commands.json"
    cache = _parse_cache(build_dir / "CMakeCache.txt")
    component_selection: List[Dict[str, Any]] = []

    lvgl_sources = _compile_command_count(compile_commands_path, "third_party/lvgl/")
    lvgl_cache = cache.get("BHARAT_UI_LVGL")
    if lvgl_cache and lvgl_cache[1].upper() in ("OFF", "0", "FALSE") and lvgl_sources == 0:
        component_selection.append(
            {
                "component": "third_party/lvgl",
                "status": "EXCLUDED",
                "switch": "BHARAT_UI_LVGL",
                "value": lvgl_cache[1],
                "evidence": (
                    f"{build_dir.relative_to(repair_root).as_posix()}/CMakeCache.txt declares "
                    f"BHARAT_UI_LVGL={lvgl_cache[1]}; compile_commands.json contains 0 third_party/lvgl sources"
                ),
            }
        )

    tf_psa_sources = _compile_command_count(compile_commands_path, "third_party/tf-psa-crypto/")
    generator_script = repair_root / "third_party" / "tf-psa-crypto" / "upstream" / "scripts" / "generate_driver_wrappers.py"
    if tf_psa_sources == 0 and not generator_script.is_file():
        component_selection.append(
            {
                "component": "third_party/tf-psa-crypto",
                "status": "EXCLUDED",
                "switch": "TF_PSA_CRYPTO_GENERATOR_ABSENT",
                "value": "generate_driver_wrappers.py missing",
                "evidence": (
                    "core/lib/crypto/CMakeLists.txt makes tfpsacrypto an empty INTERFACE target when "
                    "third_party/tf-psa-crypto/upstream/scripts/generate_driver_wrappers.py is absent; "
                    "compile_commands.json contains 0 third_party/tf-psa-crypto sources"
                ),
            }
        )

    return {
        "schema_version": 1,
        "synthetic_fixture": False,
        "note": "Derived by tools/verify/qualify_product_evidence.py from real target build outputs.",
        "linker_maps": linker_maps,
        "component_selection": component_selection,
    }


def classify_qemu_evidence(
    evidence_path: Path,
    repo_root: Path,
) -> Tuple[Dict[str, Any], Optional[Path]]:
    """Classify an existing tools/build.py QEMU smoke evidence JSON as test results."""
    not_run = {
        "schema_version": 1,
        "synthetic_fixture": False,
        "host_testing": {"status": "NOT_RUN", "reason": "host test suite was not run by this qualification pass"},
        "real_hardware_testing": {"status": "NOT_TESTED", "reason": "no real hardware was used"},
    }
    qemu_testing: Dict[str, Any]
    if not evidence_path.is_file():
        qemu_testing = {"status": "NOT_RUN", "reason": "no QEMU evidence JSON was found"}
    else:
        try:
            data = json.loads(evidence_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            qemu_testing = {"status": "BLOCKED", "reason": f"QEMU evidence JSON is unreadable: {exc}"}
            data = {}
        if isinstance(data, dict) and data:
            log_path_raw = data.get("log_artifact_path")
            log_text = ""
            if isinstance(log_path_raw, str) and log_path_raw:
                log_path = Path(log_path_raw)
                if not log_path.is_absolute():
                    log_path = repo_root / log_path
                if log_path.is_file():
                    log_text = log_path.read_text(encoding="utf-8", errors="replace")
            observed = data.get("observed_markers") if isinstance(data.get("observed_markers"), list) else []
            required = data.get("required_markers") if isinstance(data.get("required_markers"), list) else []
            qemu_version = data.get("qemu_version")
            classification = str(data.get("final_classification") or "")
            environment_markers = (
                "Display 'gtk' is not available",
                "could not load module for type",
                "Could not initialize SDL",
                "gtk initialization failed",
            )
            if classification.upper() == "PASS" or str(data.get("runtime_result", "")).upper() == "PASS":
                qemu_testing = {
                    "status": "PASS",
                    "reason": (
                        f"tools/build.py run --smoke observed {len(observed)}/{len(required)} required markers"
                    ),
                    "details": {
                        "evidence": evidence_path.relative_to(repo_root).as_posix()
                        if evidence_path.is_relative_to(repo_root)
                        else str(evidence_path),
                        "qemu_version": qemu_version,
                        "observed_marker_count": len(observed),
                        "required_marker_count": len(required),
                    },
                }
            elif any(marker in log_text for marker in environment_markers):
                qemu_testing = {
                    "status": "BLOCKED",
                    "reason": "QEMU environment lacks the required display backend or runtime module",
                    "details": {
                        "evidence": evidence_path.relative_to(repo_root).as_posix()
                        if evidence_path.is_relative_to(repo_root)
                        else str(evidence_path),
                        "qemu_version": qemu_version,
                        "classification": classification,
                    },
                }
            else:
                qemu_testing = {
                    "status": "FAIL",
                    "reason": classification or "QEMU smoke test did not pass",
                    "details": {
                        "evidence": evidence_path.relative_to(repo_root).as_posix()
                        if evidence_path.is_relative_to(repo_root)
                        else str(evidence_path),
                        "qemu_version": qemu_version,
                    },
                }
    result = dict(not_run)
    result["qemu_testing"] = qemu_testing
    return result, None


def _run(argv: Sequence[str], repo_root: Path, log_path: Path) -> Tuple[int, str]:
    proc = subprocess.run(
        list(argv),
        cwd=repo_root,
        capture_output=True,
        text=True,
    )
    log_path.parent.mkdir(parents=True, exist_ok=True)
    log_path.write_text(
        f"$ {' '.join(argv)}\n--- stdout ---\n{proc.stdout}\n--- stderr ---\n{proc.stderr}\n",
        encoding="utf-8",
    )
    return proc.returncode, (proc.stderr or proc.stdout).strip()


def run_qualification(
    targets: Sequence[str],
    repo_root: Path = REPO_ROOT,
    output_root: str = "build/qualification",
    now: Optional[str] = None,
    build: bool = False,
    compdb: bool = False,
    include_qemu_evidence: bool = False,
    repository_sbom: Optional[str] = None,
    release_version: Optional[str] = None,
) -> Tuple[int, List[Dict[str, Any]]]:
    root = repo_root.resolve()
    out_root, _ = _resolve_inside_repo(output_root, root, "--output-root")
    if out_root.exists() and any(out_root.iterdir()):
        raise ValueError(f"output root must not exist or must be empty: {output_root}")
    out_root.mkdir(parents=True, exist_ok=True)

    py = sys.executable
    sbom_rel: Optional[str] = None
    if repository_sbom:
        sbom_path, sbom_rel = _resolve_inside_repo(repository_sbom, root, "--repository-sbom")
        if not sbom_path.is_file():
            raise ValueError(f"repository SBOM not found: {repository_sbom}")
    else:
        sbom_path = out_root / "repository-sbom.spdx.json"
        argv = [py, "tools/verify/generate_sbom.py", "--repo-root", str(root), "--format", "spdx-json", "--output", str(sbom_path)]
        if now:
            argv.extend(["--timestamp", now])
        rc, detail = _run(argv, root, out_root / "logs" / "repository-sbom.log")
        if rc != 0:
            raise RuntimeError(f"repository SBOM generation failed ({rc}): {detail}")
        sbom_rel = sbom_path.relative_to(root).as_posix()

    summaries: List[Dict[str, Any]] = []
    overall_ok = True
    for raw_target in targets:
        target_path, target_rel = _resolve_inside_repo(raw_target, root, "--target")
        if not target_path.is_file():
            raise ValueError(f"target YAML not found: {raw_target}")
        try:
            import yaml

            target_data = yaml.safe_load(target_path.read_text(encoding="utf-8"))
        except Exception as exc:
            raise ValueError(f"cannot read target YAML {target_rel}: {exc}") from exc
        if not isinstance(target_data, dict) or not isinstance(target_data.get("name"), str):
            raise ValueError(f"target YAML {target_rel} has no name")
        target_name = target_data["name"]
        preset = target_data.get("build", {}).get("cmake_preset")
        if not isinstance(preset, str) or not preset.strip():
            raise ValueError(f"target YAML {target_rel} has no build.cmake_preset")
        build_dir = root / "build" / preset
        target_out = out_root / target_name
        target_out.mkdir(parents=True, exist_ok=True)
        logs = target_out / "logs"

        build_failed = False
        if build:
            for stage in ("build", "package"):
                argv = [py, "tools/build.py", stage, "--target-yaml", target_rel]
                if stage == "build":
                    argv.extend(["--mode", "release"])
                rc, detail = _run(argv, root, logs / f"{stage}.log")
                if rc != 0:
                    summaries.append(
                        {
                            "target": target_name,
                            "target_yaml": target_rel,
                            "passed": False,
                            "stage": stage,
                            "error": detail,
                        }
                    )
                    overall_ok = False
                    build_failed = True
                    break
        if build_failed:
            continue

        if compdb:
            ninja = shutil.which("ninja")
            if not ninja:
                raise RuntimeError("ninja is required for --compdb but was not found in PATH")
            proc = subprocess.run([ninja, "-C", str(build_dir), "-t", "compdb"], cwd=root, capture_output=True, text=True)
            (logs / "compdb.log").write_text(proc.stderr or "", encoding="utf-8")
            if proc.returncode != 0:
                raise RuntimeError(f"ninja compdb failed for {target_name}: {proc.stderr.strip()}")
            (build_dir / "compile_commands.json").write_text(proc.stdout, encoding="utf-8")

        test_results_doc: Optional[Dict[str, Any]] = None
        test_results_rel: Optional[str] = None
        smoke_status: Optional[str] = None
        if include_qemu_evidence:
            qemu_evidence_path = root / "build" / "evidence" / f"{target_name}_evidence.json"
            test_results_doc, _ = classify_qemu_evidence(qemu_evidence_path, root)
            test_results_path = target_out / "test-results.json"
            test_results_path.write_text(json.dumps(test_results_doc, indent=2, sort_keys=True) + "\n", encoding="utf-8")
            test_results_rel = test_results_path.relative_to(root).as_posix()
            smoke_status = test_results_doc["qemu_testing"]["status"]

        try:
            from tools.product.manifest import generate_target_product_manifest

            manifest_path = generate_target_product_manifest(
                target_rel,
                repo_root=root,
                build_mode="release",
                smoke_status=smoke_status,
            )
            manifest_rel = manifest_path.relative_to(root).as_posix()
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except Exception as exc:
            summaries.append(
                {
                    "target": target_name,
                    "target_yaml": target_rel,
                    "passed": False,
                    "stage": "manifest",
                    "error": str(exc),
                }
            )
            overall_ok = False
            continue

        try:
            supplemental = build_supplemental_evidence(root, manifest, build_dir)
        except Exception as exc:
            summaries.append(
                {
                    "target": target_name,
                    "target_yaml": target_rel,
                    "passed": False,
                    "stage": "supplemental_evidence",
                    "error": str(exc),
                }
            )
            overall_ok = False
            continue
        supplemental_path = target_out / "supplemental-evidence.json"
        supplemental_path.write_text(json.dumps(supplemental, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        supplemental_rel = supplemental_path.relative_to(root).as_posix()

        product_spdx = target_out / "product.spdx.json"
        product_evidence = target_out / "product-evidence.json"
        argv = [
            py,
            "tools/verify/generate_product_sbom.py",
            "--repo-root",
            str(root),
            "--manifest",
            manifest_rel,
            "--repository-sbom",
            sbom_rel or "",
            "--evidence-file",
            supplemental_rel,
            "--output",
            product_spdx.relative_to(root).as_posix(),
            "--evidence-output",
            product_evidence.relative_to(root).as_posix(),
            "--quiet",
        ]
        if now:
            argv.extend(["--now", now])
        gps_rc, gps_detail = _run(argv, root, logs / "product-sbom.log")
        if gps_rc != 0:
            summaries.append(
                {
                    "target": target_name,
                    "target_yaml": target_rel,
                    "passed": False,
                    "stage": "product_sbom",
                    "error": gps_detail,
                }
            )
            overall_ok = False
            continue
        gps_doc = json.loads(product_evidence.read_text(encoding="utf-8"))

        bundle_dir = target_out / "release-evidence"
        bundle_zip = target_out / "release-evidence.zip"
        argv = [
            py,
            "tools/verify/generate_release_bundle.py",
            "--repo-root",
            str(root),
            "--manifest",
            manifest_rel,
            "--repository-sbom",
            sbom_rel or "",
            "--evidence-file",
            supplemental_rel,
            "--output-dir",
            bundle_dir.relative_to(root).as_posix(),
            "--zip",
            "--quiet",
        ]
        if now:
            argv.extend(["--now", now])
        if test_results_rel:
            argv.extend(["--test-results", test_results_rel])
        if release_version:
            argv.extend(["--release-version", release_version])
        grb_rc, grb_detail = _run(argv, root, logs / "release-bundle.log")
        if grb_rc != 0:
            summaries.append(
                {
                    "target": target_name,
                    "target_yaml": target_rel,
                    "passed": False,
                    "stage": "release_bundle",
                    "error": grb_detail,
                }
            )
            overall_ok = False
            continue

        verifier_report_path = target_out / "verifier-report.json"
        argv = [
            py,
            "tools/verify/verify_release_bundle.py",
            "--bundle",
            bundle_dir.relative_to(root).as_posix(),
            "--repo-root",
            str(root),
            "--zip",
            bundle_zip.relative_to(root).as_posix(),
            "--output",
            verifier_report_path.relative_to(root).as_posix(),
            "--quiet",
        ]
        vrb_rc, vrb_detail = _run(argv, root, logs / "verifier.log")
        verifier_report = json.loads(verifier_report_path.read_text(encoding="utf-8")) if verifier_report_path.is_file() else {}
        release_manifest = json.loads((bundle_dir / "RELEASE-MANIFEST.json").read_text(encoding="utf-8"))
        readiness = json.loads((bundle_dir / "qualification" / "release-readiness.json").read_text(encoding="utf-8"))

        integrity_ok = bool(verifier_report.get("integrity_verified")) and vrb_rc == 0
        gates = {g["id"]: g["status"] for g in release_manifest.get("qualification", {}).get("gates", [])}
        classifications = [
            {
                "component": c.get("component"),
                "classification": c.get("classification"),
                "reason": c.get("classification_reason"),
            }
            for c in gps_doc.get("component_classifications", [])
        ]
        va = gps_doc.get("vulnerability_assessment", {})
        va_summary = va.get("summary", {}) if isinstance(va.get("summary"), dict) else {}
        focused = va.get("focused_tf_psa_crypto_1_2_0", {}) if isinstance(va.get("focused_tf_psa_crypto_1_2_0"), dict) else {}
        summary = {
            "target": target_name,
            "target_yaml": target_rel,
            "passed": integrity_ok,
            "commit": manifest.get("provenance", {}).get("commit"),
            "dirty_tree": manifest.get("provenance", {}).get("dirty_tree"),
            "product_manifest": manifest_rel,
            "product_identity_sha256": manifest.get("product_identity_sha256"),
            "configuration_sha256": manifest.get("provenance", {}).get("configuration_sha256"),
            "artifacts": [
                {
                    "kind": a.get("kind"),
                    "path": a.get("path"),
                    "size_bytes": a.get("size_bytes"),
                    "sha256": a.get("sha256"),
                }
                for a in manifest.get("artifacts", [])
            ],
            "product_sbom": {
                "inventory_status": gps_doc.get("summary", {}).get("inventory_status"),
                "evidence_status": gps_doc.get("summary", {}).get("evidence_status"),
                "component_classifications": classifications,
                "artifacts_verified": gps_doc.get("verification", {}).get("artifact_verification"),
                "conflict_count": len(gps_doc.get("verification", {}).get("conflicts", [])),
                "missing_evidence_codes": [
                    m.get("code") for m in gps_doc.get("verification", {}).get("missing_evidence", [])
                ],
            },
            "vulnerability_assessment": {
                "status": va.get("status"),
                "advisory_database_status": va_summary.get("advisory_database", {}).get("status"),
                "advisory_database_checksum": va_summary.get("advisory_database", {}).get("checksum"),
                "tf_psa_crypto_1_2_0_assessed": va_summary.get("tf_psa_crypto_1_2_0_assessed"),
                "tf_psa_crypto_1_2_0_suppressed": va_summary.get("tf_psa_crypto_1_2_0_suppressed"),
                "product_suppression_applied": focused.get("product_suppression_applied"),
                "bucket_counts": va_summary.get("bucket_counts"),
            },
            "release_bundle": {
                "overall_status": release_manifest.get("qualification", {}).get("overall_status"),
                "real_product_qualification": release_manifest.get("qualification", {}).get("real_product_qualification"),
                "gates": gates,
                "strict_violation_count": len(readiness.get("strict_violations", [])),
                "synthetic_fixture": release_manifest.get("synthetic_fixture"),
                "release_id": release_manifest.get("release", {}).get("release_id"),
                "release_version": release_manifest.get("release", {}).get("product", {}).get("version"),
            },
            "verifier": {
                "integrity_verified": verifier_report.get("integrity_verified"),
                "integrity_finding_count": verifier_report.get("summary", {}).get("integrity_finding_count"),
                "strict_passed": verifier_report.get("strict_passed"),
                "strict_finding_count": verifier_report.get("summary", {}).get("strict_finding_count"),
                "zip_findings": verifier_report.get("zip", {}).get("findings", []),
                "exit_code": vrb_rc,
            },
            "test_results": test_results_doc,
            "outputs": {
                "product_spdx": product_spdx.relative_to(root).as_posix(),
                "product_evidence": product_evidence.relative_to(root).as_posix(),
                "release_bundle": bundle_dir.relative_to(root).as_posix(),
                "release_bundle_zip": bundle_zip.relative_to(root).as_posix(),
                "verifier_report": verifier_report_path.relative_to(root).as_posix(),
            },
        }
        summaries.append(summary)
        if not integrity_ok:
            overall_ok = False

    summary_path = out_root / "qualification-summary.json"
    summary_path.write_text(
        json.dumps({"schema_version": 1, "targets": summaries}, indent=2, sort_keys=True) + "\n",
        encoding="utf-8",
    )
    return (0 if overall_ok else 1), summaries


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(
        prog="qualify_product_evidence.py",
        description="Generate real product SBOM and release evidence bundles for target profiles.",
    )
    parser.add_argument("--target", action="append", required=True, help="Repository-relative target YAML (repeatable).")
    parser.add_argument("--output-root", default="build/qualification", help="Fresh output directory inside the repository.")
    parser.add_argument("--now", help="Deterministic RFC3339 timestamp passed to the existing verify tools.")
    parser.add_argument("--build", action="store_true", help="Run tools/build.py build and package before evidence generation.")
    parser.add_argument("--compdb", action="store_true", help="Write compile_commands.json with ninja -t compdb.")
    parser.add_argument(
        "--include-qemu-evidence",
        action="store_true",
        help="Convert existing build/evidence/<target>_evidence.json smoke results into test results.",
    )
    parser.add_argument("--repository-sbom", help="Existing repository-level SPDX SBOM inside the repository.")
    parser.add_argument("--release-version", help="Optional release version override passed to the release bundle tool.")
    args = parser.parse_args(argv)
    try:
        rc, summaries = run_qualification(
            targets=args.target,
            repo_root=REPO_ROOT,
            output_root=args.output_root,
            now=args.now,
            build=args.build,
            compdb=args.compdb,
            include_qemu_evidence=args.include_qemu_evidence,
            repository_sbom=args.repository_sbom,
            release_version=args.release_version,
        )
    except (OSError, ValueError, RuntimeError, json.JSONDecodeError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    for summary in summaries:
        if not summary.get("passed"):
            print(f"[FAIL] {summary.get('target')}: {summary.get('error', 'verification failed')}", file=sys.stderr)
            continue
        sbom = summary.get("release_bundle", {})
        print(
            f"[PASS] {summary['target']}: product_sbom={summary['product_sbom']['inventory_status']} "
            f"release_bundle={sbom.get('overall_status')} verifier_integrity=PASS"
        )
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
